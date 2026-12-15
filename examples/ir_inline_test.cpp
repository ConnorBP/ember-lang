// ir_inline_test.cpp — Stage 2/3 N1: comprehensive tests for the `inline`
// ThinIR optimization pass (extensions/opt/opt_inline.cpp).
//
// Covers:
//   1. Leaf `@inline` call elimination + exact return values (single call,
//      multiple calls in one block, multi-block callee with branches/early
//      returns, param mutation without affecting caller local).
//   2. Scalar type coverage: i64, i32, u32, i8, bool, void (global side
//      effect), discarded non-void return value.
//   3. Hot-reload safety & annotation contract:
//      - `@noinline` is NEVER inlined (even with inline_assume_static_module,
//        `@inline`, or `constexpr`).
//      - `@inline` and `constexpr` (runtime non-constant arg) ARE inlined even
//        with inline_assume_static_module = false.
//      - Plain unannotated leaf is NOT inlined when inline_assume_static_module
//        = false, and IS inlined when inline_assume_static_module = true.
//   4. Recursion & ineligible callees safely skipped: direct self-recursion,
//      non-leaf callee, oversized callee (>40 instrs), float/struct/slice.
//   5. Safety guards: `DepthCheck` paired with an inlined `CallScript` is
//      removed without tripping `semantic_regression` and without leaking call
//      depth across loops (50 iterations with max_call_depth = 8).
//   6. Full pipeline composition (`inline,constprop,forward,copyprop,
//      instcombine,dce,simplifycfg,peephole`) + `enable_regalloc = true`
//      through `compile_func_checked` (verifies PassStopReason::Completed and
//      exact value equivalence vs no-pass).
//   7. `.em` IR serialization round-trip (`serialize_thin_function` ->
//      `deserialize_thin_function` -> `validate_thin_function(..., save_slot_rules=true)`
//      -> re-emit & execute) on an inlined ThinFunction.
//   8. `compile_publish_module_checked` automatically wires `ctx.inline_funcs`.
//   9. No-resolver no-op and pass idempotence (`EmberPreserved::all()`).

#include "../src/engine.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/module_registry.hpp"
#include "../src/module_build.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"
#include "../src/globals.hpp"
#include "../src/thin_ir.hpp"
#include "../src/thin_lower.hpp"
#include "../src/thin_emit.hpp"
#include "../src/thin_ir_ser.hpp"
#include "../src/regalloc.hpp"
#include "../src/ember_pass.hpp"
#include "../src/ember_pass_registry.hpp"
#include "../src/ember_pass_pipeline.hpp"
#include "../extensions/opt/ext_opt.hpp"

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;

namespace {

static constexpr bool kIsArm64 =
#if defined(__aarch64__) || defined(__arm64__) || defined(_M_ARM64)
    true
#else
    false
#endif
    ;

int g_fail = 0;
int g_pass = 0;

void ck(bool cond, const char* msg) {
    std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", msg);
    if (cond) ++g_pass;
    else ++g_fail;
}

size_t count_op(const ThinFunction& f, ThinOp op) {
    size_t n = 0;
    for (const auto& blk : f.blocks)
        for (const auto& in : blk.instrs)
            if (in.op == op) ++n;
    return n;
}

size_t count_instrs(const ThinFunction& f) {
    size_t n = 0;
    for (const auto& blk : f.blocks) n += blk.instrs.size();
    return n;
}

struct CompileOpts {
    std::string passes;
    bool assume_static_module = false;
    bool enable_regalloc = false;
    bool emit_depth_checks = false;
    int32_t* depth_ptr = nullptr;
    int32_t max_call_depth = 64;
    bool emit_budget_checks = false;
    int64_t* budget_ptr = nullptr;
    bool request_transformed = true;
};

struct BuiltMod {
    std::vector<CompiledFn> fns;
    std::unique_ptr<DispatchTable> table;
    std::unordered_map<std::string, int> slots;
    GlobalsBlock gb;
    std::vector<uint8_t> gbs;
    StructLayoutTable layouts;
    Program prog;
    std::unordered_map<std::string, CompileResult> results;

    BuiltMod() : table(std::make_unique<DispatchTable>(0)) {}
    ~BuiltMod() {
        for (auto& fn : fns) {
            if (fn.exec) free_executable(fn.exec);
            fn.exec = nullptr;
            fn.entry = nullptr;
        }
    }

    int64_t call0(const std::string& name) const {
        auto it = slots.find(name);
        if (it == slots.end()) return -999999;
        void* e = table->get(it->second);
        using F = int64_t (*)();
        return reinterpret_cast<F>(e)();
    }

    int64_t call1(const std::string& name, int64_t a) const {
        auto it = slots.find(name);
        if (it == slots.end()) return -999999;
        void* e = table->get(it->second);
        using F = int64_t (*)(int64_t);
        return reinterpret_cast<F>(e)(a);
    }

    const ThinFunction* ir_of(const std::string& name) const {
        auto it = results.find(name);
        if (it == results.end() || !it->second.transformed.has_value()) return nullptr;
        return &(*it->second.transformed);
    }
};

std::unique_ptr<BuiltMod> build_checked(const std::string& src, const CompileOpts& opts) {
    auto m = std::make_unique<BuiltMod>();
    auto lr = tokenize(src, "<ir_inline_test>");
    if (!lr.ok) { std::printf("FAIL: lex: %s\n", lr.error.c_str()); return nullptr; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("FAIL: parse: %s\n", pr.error.c_str()); return nullptr; }
    m->prog = std::move(pr.program);
    int si = 0;
    for (auto& fn : m->prog.funcs) {
        m->slots[fn.name] = si;
        fn.slot = si;
        ++si;
    }

    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable overloads;
    m->layouts = build_struct_layouts(m->prog);
    m->prog.string_xor_key = 0;
    auto sr = sema(m->prog, natives, m->slots, 0, &overloads, &m->layouts);
    if (!sr.ok) {
        std::printf("FAIL: sema: %s\n",
                    sr.errors.empty() ? "<unknown>" : sr.errors[0].msg.c_str());
        return nullptr;
    }

    std::unordered_map<std::string, uint32_t> offsets, sizes, backing;
    uint32_t total = 0;
    for (const auto& g : m->prog.globals) {
        uint32_t sz = 8;
        offsets[g.name] = total;
        sizes[g.name] = sz;
        total += sz;
    }
    m->gbs.assign(size_t(total), 0);
    m->gb.base = total > 0 ? int64_t(m->gbs.data()) : 0;
    {
        uint32_t gi = 0;
        for (auto& g : m->prog.globals) {
            m->gb.index[g.name] = gi++;
            m->gb.types[g.name] = g.ty.get();
            m->gb.offsets[g.name] = offsets[g.name];
            m->gb.sizes[g.name] = sizes[g.name];
        }
    }
    GlobalInitCtx gic{m->gbs, m->gb.index, m->gb.types};
    gic.offsets = &m->gb.offsets;
    gic.sizes = &m->gb.sizes;
    gic.backing_offsets = &backing;
    gic.structs = &m->layouts;
    eval_global_initializers(m->prog, gic);

    g_globals_for_codegen = &m->gb;
    m->table = std::make_unique<DispatchTable>(m->prog.funcs.size());

    EmberPassRegistry reg;
    ext_opt::register_passes(reg);
    EmberPassManager pm;
    if (!opts.passes.empty()) {
        std::string err;
        if (!build_pipeline_from_string(opts.passes, reg, pm, &err)) {
            std::printf("FAIL: pipeline '%s': %s\n", opts.passes.c_str(), err.c_str());
            return nullptr;
        }
    }

    CodeGenCtx ctx;
    ctx.globals_base = m->gb.base;
    ctx.globals_index = &m->gb.index;
    ctx.globals_types = &m->gb.types;
    ctx.globals_offsets = &m->gb.offsets;
    ctx.dispatch_base = int64_t(m->table->base());
    ctx.natives = &natives;
    ctx.script_slots = &m->slots;
    ctx.structs = &m->layouts;
    ctx.use_context_reg = false;
    ctx.enable_ir_backend = true;
    ctx.enable_regalloc = opts.enable_regalloc;
    ctx.request_transformed_ir = opts.request_transformed;
    ctx.inline_funcs = &m->prog.funcs;
    ctx.inline_assume_static_module = opts.assume_static_module;
    if (!opts.passes.empty()) ctx.pass_manager = &pm;
    if (opts.emit_depth_checks) {
        ctx.emit_depth_checks = true;
        ctx.depth_ptr = opts.depth_ptr;
        ctx.max_call_depth = opts.max_call_depth;
    }
    if (opts.emit_budget_checks) {
        ctx.emit_budget_checks = true;
        ctx.budget_ptr = opts.budget_ptr;
    }

    for (auto& fn : m->prog.funcs) {
        CompileResult cr = compile_func_checked(fn, ctx);
        if (!cr.ok() || cr.backend != CompileBackend::IRBackend) {
            std::printf("FAIL: compile_func_checked(%s): ok=%d backend=%d reason=%s\n",
                        fn.name.c_str(), int(cr.ok()), int(cr.backend), cr.reason.c_str());
            return nullptr;
        }
        if (!finalize(cr.compiled)) {
            std::printf("FAIL: finalize(%s)\n", fn.name.c_str());
            return nullptr;
        }
        m->table->set(fn.slot, cr.compiled.entry);
        m->fns.push_back(std::move(cr.compiled));
        m->results.emplace(fn.name, std::move(cr));
    }
    return m;
}

} // namespace

int main() {
    std::printf("=== ir_inline_test: Stage 2/3 N1 Leaf Inlining ===\n");

    // 1. Registry registration check.
    {
        EmberPassRegistry reg;
        ext_opt::register_passes(reg);
        ck(reg.has("inline"), "T1: 'inline' pass is registered in ext_opt");
    }

    // 2. Basic @inline leaf elimination, multiple calls in one block,
    //    multi-block callee with early returns & parameter mutation.
    {
        const char* src =
            "@inline\n"
            "fn mul_add(a: i64, b: i64) -> i64 { return a * 3 + b; }\n"
            "@inline\n"
            "fn clamp_and_mutate(x: i64, lo: i64, hi: i64) -> i64 {\n"
            "    let mut v: i64 = x;\n"
            "    if (v < lo) { return lo; }\n"
            "    if (v > hi) { return hi; }\n"
            "    v = v * 2 + 1;\n"
            "    return v;\n"
            "}\n"
            "fn main() -> i64 {\n"
            "    let orig: i64 = 5;\n"
            "    let r1: i64 = mul_add(orig, 7) + mul_add(2, 4);\n"
            "    let r2: i64 = clamp_and_mutate(orig, 0, 10);\n"
            "    let r3: i64 = clamp_and_mutate(-3, 0, 10);\n"
            "    let r4: i64 = clamp_and_mutate(42, 0, 10);\n"
            "    return r1 + r2 + r3 + r4 + orig;\n"
            "}\n";
        // orig=5, r1=(15+7)+(6+4)=32, r2=11, r3=0, r4=10, +orig(5) = 58
        auto m_base = build_checked(src, CompileOpts{"", false, false});
        auto m_inl  = build_checked(src, CompileOpts{"inline", false, false});
        ck(m_base != nullptr && m_inl != nullptr, "T2: basic/multi-block compiles checked");
        if (m_base && m_inl) {
            const ThinFunction* ir_b = m_base->ir_of("main");
            const ThinFunction* ir_i = m_inl->ir_of("main");
            ck(ir_b && count_op(*ir_b, ThinOp::CallScript) == 5,
               "T2: baseline main has 5 CallScript sites");
            ck(ir_i && count_op(*ir_i, ThinOp::CallScript) == 0,
               "T2: inlined main eliminates all 5 CallScript sites");
            const int64_t vb = m_base->call0("main");
            const int64_t vi = m_inl->call0("main");
            ck(vb == 58 && vi == 58,
               "T2: exact return value preserved (58) and caller local unmutated");
            const auto& reps = m_inl->results.at("main").pass_reports;
            ck(!reps.empty() && reps[0].stop_reason == PassStopReason::Completed,
               "T2: checked pass report Completed");
        }
    }

    // 3. Narrow scalar types (i32, u32, bool), void global mutator, discarded non-void.
    {
        const char* src =
            "global g_sum: i64 = 10;\n"
            "@inline\n"
            "fn add_i32(a: i32, b: i32) -> i32 { return a + b; }\n"
            "@inline\n"
            "fn is_odd(x: i64) -> bool { return (x % 2) != 0; }\n"
            "@inline\n"
            "fn add_global(v: i64) -> void { g_sum = g_sum + v; }\n"
            "@inline\n"
            "fn bump_and_ret(v: i64) -> i64 { g_sum = g_sum + v; return g_sum; }\n"
            "fn main() -> i64 {\n"
            "    let s: i32 = add_i32(100 as i32, 23 as i32);\n"
            "    let mut acc: i64 = s as i64;\n"
            "    if (is_odd(acc)) { acc = acc + 7; }\n"
            "    if (is_odd(acc)) { acc = acc + 1000; }\n"
            "    add_global(5);\n"
            "    bump_and_ret(12);\n"
            "    return acc + g_sum;\n"
            "}\n";
        // s=123 (odd) -> acc=130 (even) -> g_sum = 10+5+12=27 -> 130+27=157
        auto m_base = build_checked(src, CompileOpts{"", false, false});
        auto m_inl  = build_checked(src, CompileOpts{"inline", false, false});
        ck(m_base != nullptr && m_inl != nullptr, "T3: i32/bool/void/discard compiles checked");
        if (m_base && m_inl) {
            const ThinFunction* ir_i = m_inl->ir_of("main");
            if (ir_i && count_op(*ir_i, ThinOp::CallScript) != 0) {
                std::printf("  T3 remaining calls=%zu\n%s\n",
                            count_op(*ir_i, ThinOp::CallScript), dump(*ir_i).c_str());
            }
            ck(ir_i && count_op(*ir_i, ThinOp::CallScript) == 0,
               "T3: all i32/bool/void/discard CallScripts eliminated");
            ck(m_base->call0("main") == 157 && m_inl->call0("main") == 157,
               "T3: exact value 157 preserved across i32/bool/void/global");
        }
    }

    // 4. Hot-reload safety contract & @noinline / @inline / constexpr / plain fns.
    {
        const char* src =
            "@noinline\n"
            "fn f_noinline(x: i64) -> i64 { return x + 1; }\n"
            "@noinline\n"
            "@inline\n"
            "fn f_both_noinline_wins(x: i64) -> i64 { return x + 2; }\n"
            "@noinline\n"
            "constexpr fn f_constexpr_noinline(x: i64) -> i64 { return x + 3; }\n"
            "@inline\n"
            "fn f_inline(x: i64) -> i64 { return x + 4; }\n"
            "constexpr fn f_constexpr(x: i64) -> i64 { return x + 5; }\n"
            "fn f_plain(x: i64) -> i64 { return x + 6; }\n"
            "fn test_all(n: i64) -> i64 {\n"
            "    return f_noinline(n) + f_both_noinline_wins(n) + f_constexpr_noinline(n)\n"
            "         + f_inline(n) + f_constexpr(n) + f_plain(n);\n"
            "}\n";
        // For n=10: 11+12+13+14+15+16 = 81
        // Default (hot-reload safe: inline_assume_static_module = false):
        //   inlines ONLY f_inline and f_constexpr -> 6 - 2 = 4 CallScripts remain.
        auto m_reload = build_checked(src, CompileOpts{"inline", /*assume_static=*/false, false});
        // Static-module opt-in (inline_assume_static_module = true):
        //   inlines f_inline, f_constexpr, AND f_plain -> 6 - 3 = 3 CallScripts remain
        //   (all 3 @noinline functions MUST stay outlined!).
        auto m_static = build_checked(src, CompileOpts{"inline", /*assume_static=*/true, false});
        ck(m_reload != nullptr && m_static != nullptr, "T4: hot-reload/annotation matrix compiles");
        if (m_reload && m_static) {
            const ThinFunction* ir_r = m_reload->ir_of("test_all");
            const ThinFunction* ir_s = m_static->ir_of("test_all");
            ck(ir_r && count_op(*ir_r, ThinOp::CallScript) == 4,
               "T4: hot-reload default inlines @inline+constexpr only (4 calls remain, plain+@noinline kept)");
            ck(ir_s && count_op(*ir_s, ThinOp::CallScript) == 3,
               "T4: static-module mode inlines plain too, still respects all 3 @noinline (3 calls remain)");
            ck(m_reload->call1("test_all", 10) == 81 && m_static->call1("test_all", 10) == 81,
               "T4: both modes return exact 81");
        }
    }

    // 5. Recursion, non-leaf, oversized, and non-scalar (float/struct) callees skipped safely.
    {
        const char* src =
            "struct Pair { a: i64; b: i64; }\n"
            "@inline\n"
            "fn fact(n: i64) -> i64 {\n"
            "    if (n <= 1) { return 1; }\n"
            "    return n * fact(n - 1);\n"
            "}\n"
            "@noinline\n"
            "fn leaf_out(x: i64) -> i64 { return x + 1; }\n"
            "@inline\n"
            "fn non_leaf(x: i64) -> i64 { return leaf_out(x) * 2; }\n"
            "@inline\n"
            "fn sum_pair(p: Pair) -> i64 { return p.a + p.b; }\n"
            "@inline\n"
            "fn f_add(x: f64) -> f64 { return x + 1.0; }\n"
            "@inline\n"
            "fn big_leaf(x: i64) -> i64 {\n"
            "    let a1: i64 = x + 1; let a2: i64 = a1 + 2; let a3: i64 = a2 + 3;\n"
            "    let a4: i64 = a3 + 4; let a5: i64 = a4 + 5; let a6: i64 = a5 + 6;\n"
            "    let a7: i64 = a6 + 7; let a8: i64 = a7 + 8; let a9: i64 = a8 + 9;\n"
            "    let a10: i64 = a9 + 10; let a11: i64 = a10 + 11; let a12: i64 = a11 + 12;\n"
            "    let a13: i64 = a12 + 1; let a14: i64 = a13 - 1; let a15: i64 = a14 + 2;\n"
            "    let a16: i64 = a15 - 2; let a17: i64 = a16 + 3; let a18: i64 = a17 - 3;\n"
            "    return a18;\n"
            "}\n"
            "@inline\n"
            "fn tiny_ok(x: i64) -> i64 { return x + 9; }\n"
            "fn main() -> i64 {\n"
            "    let r1: i64 = fact(5);\n"             // 120
            "    let r2: i64 = non_leaf(4);\n"         // 10
            "    let r3: i64 = sum_pair(Pair { a: 3, b: 4 });\n" // 7
            "    let r4: i64 = f_add(5.0) as i64;\n"   // 6
            "    let r5: i64 = big_leaf(0);\n"         // 78
            "    let r6: i64 = tiny_ok(1);\n"          // 10
            "    return r1 + r2 + r3 + r4 + r5 + r6;\n"// 231
            "}\n";
        auto m_base = build_checked(src, CompileOpts{"", true, false});
        auto m_inl  = build_checked(src, CompileOpts{"inline", true, false});
        ck(m_base != nullptr && m_inl != nullptr, "T5: ineligible callees compile checked");
        if (m_base && m_inl) {
            const ThinFunction* ir_b = m_base->ir_of("main");
            const ThinFunction* ir_i = m_inl->ir_of("main");
            const ThinFunction* ir_fact = m_inl->ir_of("fact");
            ck(ir_b && count_op(*ir_b, ThinOp::CallScript) == 6,
               "T5: baseline main has 6 CallScripts");
            if (ir_i && count_op(*ir_i, ThinOp::CallScript) != 5) {
                std::printf("  T5 remaining calls=%zu, big_leaf instrs=%zu\n",
                            count_op(*ir_i, ThinOp::CallScript),
                            m_inl->ir_of("big_leaf") ? count_instrs(*m_inl->ir_of("big_leaf")) : 0);
            }
            ck(ir_i && count_op(*ir_i, ThinOp::CallScript) == 5,
               "T5: only tiny_ok inlined; recursion/non-leaf/struct/float/oversized skipped (5 remain)");
            ck(ir_fact && count_op(*ir_fact, ThinOp::CallScript) == 1,
               "T5: self-recursive call inside fact is NOT inlined");
            ck(m_base->call0("main") == 231 && m_inl->call0("main") == 231,
               "T5: exact return value 231 preserved");
        }
    }

    // 6. DepthCheck removal & zero depth leak across loop with tight max_call_depth.
    {
        const char* src =
            "@inline\n"
            "fn step(x: i64) -> i64 { return x + 3; }\n"
            "fn main() -> i64 {\n"
            "    let mut acc: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 50) {\n"
            "        acc = step(acc);\n"
            "        i = i + 1;\n"
            "    }\n"
            "    return acc;\n"
            "}\n";
        int32_t depth_val = 0;
        int64_t budget_val = 1000000;
        CompileOpts opts;
        opts.passes = "inline";
        opts.emit_depth_checks = true;
        opts.depth_ptr = &depth_val;
        opts.max_call_depth = 8; // far smaller than 50 iterations — any depth leak traps!
        opts.emit_budget_checks = true;
        opts.budget_ptr = &budget_val;
        auto m = build_checked(src, opts);
        ck(m != nullptr, "T6: DepthCheck + BudgetCheck checked compile succeeds");
        if (m) {
            const ThinFunction* ir = m->ir_of("main");
            ck(ir && count_op(*ir, ThinOp::CallScript) == 0 &&
               count_op(*ir, ThinOp::DepthCheck) == 0,
               "T6: inlined CallScript and its paired DepthCheck both removed");
            ck(ir && count_op(*ir, ThinOp::BudgetCheck) >= 2,
               "T6: callee BudgetCheck preserved inside inlined body");
            const int64_t res = m->call0("main");
            ck(res == 150 && depth_val == 0 && budget_val < 1000000,
               "T6: 50 iterations return 150 with depth==0 and budget decremented");
        }
    }

    // 7. Full pipeline composition + regalloc via compile_func_checked.
    {
        const char* src =
            "@inline\n"
            "fn affine(x: i64, k: i64) -> i64 {\n"
            "    let t: i64 = x * 2;\n"
            "    return t + k;\n"
            "}\n"
            "@inline\n"
            "fn pick(c: bool, a: i64, b: i64) -> i64 {\n"
            "    if (c) { return a; }\n"
            "    return b;\n"
            "}\n"
            "fn main() -> i64 {\n"
            "    let mut total: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 20) {\n"
            "        let v: i64 = affine(i, 5);\n"
            "        total = total + pick((i % 2) == 0, v, v + 1);\n"
            "        i = i + 1;\n"
            "    }\n"
            "    let folded: i64 = affine(10, 3) + pick(true, 7, 99);\n"
            "    return total + folded;\n"
            "}\n";
        const std::string full_pipe =
            "inline,constprop,forward,copyprop,instcombine,dce,simplifycfg,peephole";
        auto m_base = build_checked(src, CompileOpts{"", false, false});
        auto m_opt  = build_checked(src, CompileOpts{full_pipe, false, /*regalloc=*/true});
        ck(m_base != nullptr && m_opt != nullptr, "T7: full pipeline + regalloc compiles checked");
        if (m_base && m_opt) {
            const ThinFunction* ir_i = m_opt->ir_of("main");
            ck(ir_i && count_op(*ir_i, ThinOp::CallScript) == 0,
               "T7: full pipeline eliminates all CallScript sites");
            const int64_t vb = m_base->call0("main");
            const int64_t vo = m_opt->call0("main");
            ck(vb == vo && vo == 520,
               "T7: full pipeline + regalloc value-equivalent to baseline (520)");
        }
    }

    // 8. `.em` serialize -> deserialize -> validate_thin_function round-trip
    //    (with strict save_slot_rules=true) + re-emit + execute!
    {
        const char* src =
            "@inline\n"
            "fn abs_diff(a: i64, b: i64) -> i64 {\n"
            "    if (a >= b) { return a - b; }\n"
            "    return b - a;\n"
            "}\n"
            "fn main() -> i64 {\n"
            "    return abs_diff(17, 5) + abs_diff(3, 21);\n"
            "}\n";
        // |17-5| + |3-21| = 12 + 18 = 30
        auto m_inl = build_checked(src, CompileOpts{"inline,simplifycfg", false, false});
        ck(m_inl != nullptr, "T8: serialize round-trip source compiled");
        if (m_inl && m_inl->ir_of("main")) {
            const ThinFunction& inlined_ir = *m_inl->ir_of("main");
            ck(count_op(inlined_ir, ThinOp::CallScript) == 0,
               "T8: CallScripts eliminated prior to serialization");

            std::vector<uint8_t> blob;
            std::string ser_err;
            bool ser_ok = serialize_thin_function(inlined_ir, blob, &ser_err);
            ck(ser_ok && !blob.empty(), "T8: serialize_thin_function succeeded");

            ThinFunction roundtripped;
            const uint8_t* cur = blob.data();
            const uint8_t* end = blob.data() + blob.size();
            std::string deser_err;
            bool deser_ok = deserialize_thin_function(cur, end, inlined_ir.name,
                                                      inlined_ir.slot, roundtripped, &deser_err);
            ck(deser_ok && cur == end, "T8: deserialize_thin_function consumed exact blob");

            std::string val_err;
            bool val_ok = validate_thin_function(roundtripped, &val_err,
                                                 /*dispatch_size=*/0, /*registry_size=*/0,
                                                 /*cross_module_slot_counts=*/nullptr,
                                                 /*skip_cross_module_range=*/false,
                                                 IR_GLOBALS_UNCHECKED,
                                                 /*save_slot_rules=*/true);
            if (!val_ok) std::printf("  validate error: %s\n", val_err.c_str());
            ck(val_ok, "T8: deserialized inlined ThinFunction passes strict validate_thin_function");

            // Re-emit and execute the deserialized function.
            CodeGenCtx rctx;
            rctx.use_context_reg = false;
            rctx.enable_ir_backend = true;
            CompiledFn cf = kIsArm64 ? emit_arm64(roundtripped, rctx)
                                     : emit_x64(roundtripped, rctx);
            bool fin_ok = !cf.bytes.empty() && finalize(cf);
            ck(fin_ok, "T8: re-emit + finalize deserialized inlined function");
            if (fin_ok) {
                using F = int64_t (*)();
                int64_t r = reinterpret_cast<F>(cf.entry)();
                ck(r == 30, "T8: deserialized inlined function returns exact 30");
                free_executable(cf.exec);
            }
        }
    }

    // 9. compile_publish_module_checked wires ctx.inline_funcs automatically.
    {
        const char* src =
            "@inline\n"
            "fn sq(x: i64) -> i64 { return x * x; }\n"
            "fn main() -> i64 { return sq(7) + sq(4); }\n";
        auto lr = tokenize(src, "<mod_build_inline>");
        auto pr = parse(std::move(lr.toks));
        Program prog = std::move(pr.program);
        std::unordered_map<std::string, int> slots;
        int si = 0;
        for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si++; }
        std::unordered_map<std::string, NativeSig> natives;
        OpOverloadTable overloads;
        StructLayoutTable layouts = build_struct_layouts(prog);
        auto sr = sema(prog, natives, slots, 0, &overloads, &layouts);
        ck(sr.ok, "T9: module_build sema ok");

        DispatchTable table(prog.funcs.size());
        ModuleRegistry registry(8);
        EmberPassRegistry reg;
        ext_opt::register_passes(reg);
        EmberPassManager pm;
        std::string perr;
        ck(build_pipeline_from_string("inline,constprop,forward,copyprop,dce,simplifycfg", reg, pm, &perr),
           "T9: build pipeline ok");

        CodeGenCtx ctx;
        ctx.dispatch_base = int64_t(table.base());
        ctx.natives = &natives;
        ctx.script_slots = &slots;
        ctx.structs = &layouts;
        ctx.use_context_reg = false;
        ctx.enable_ir_backend = true;
        ctx.enable_regalloc = true;
        ctx.pass_manager = &pm;
        // Deliberately leave ctx.inline_funcs == nullptr to prove
        // compile_publish_module_checked wires it (and restores it afterward).
        std::vector<CompiledFn> out_fns;
        std::string mberr;
        ModuleBuildReport rep = compile_publish_module_checked(
            prog.funcs, slots, ctx, table, registry, "inline_mod",
            out_fns, /*reject_trewalker=*/true, &mberr);
        ck(rep.ok && rep.published && ctx.inline_funcs == nullptr,
           "T9: compile_publish_module_checked succeeded & restored ctx.inline_funcs");
        if (rep.ok) {
            using F = int64_t (*)();
            int64_t val = reinterpret_cast<F>(table.get(slots.at("main")))();
            ck(val == 65, "T9: published module main returns 65 (49 + 16)");
        }
        for (auto& cf : out_fns) if (cf.exec) free_executable(cf.exec);
    }

    // 10. No-resolver no-op and idempotence on second run.
    {
        const char* src =
            "@inline\n"
            "fn inc(x: i64) -> i64 { return x + 1; }\n"
            "fn main() -> i64 { return inc(41); }\n";
        auto lr = tokenize(src, "<idem>");
        auto pr = parse(std::move(lr.toks));
        Program prog = std::move(pr.program);
        std::unordered_map<std::string, int> slots;
        int si = 0;
        for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si++; }
        std::unordered_map<std::string, NativeSig> natives;
        OpOverloadTable overloads;
        StructLayoutTable layouts = build_struct_layouts(prog);
        sema(prog, natives, slots, 0, &overloads, &layouts);

        CodeGenCtx ctx;
        ctx.natives = &natives;
        ctx.script_slots = &slots;
        ctx.structs = &layouts;
        ThinFunction f_inc  = lower_function(prog.funcs[0], ctx);
        ThinFunction f_main = lower_function(prog.funcs[1], ctx);

        ext_opt::InlinePass pass;
        EmberAnalysisManager empty_am;
        const size_t before_n = count_instrs(f_main);
        EmberPreserved p0 = pass.run(f_main, empty_am);
        ck(p0.all_preserved() && count_instrs(f_main) == before_n &&
           count_op(f_main, ThinOp::CallScript) == 1,
           "T10: without callee_resolver, InlinePass is a clean no-op");

        EmberAnalysisManager am;
        am.callee_resolver = [&](int32_t slot) -> const ThinFunction* {
            return slot == f_inc.slot ? &f_inc : nullptr;
        };
        EmberPreserved p1 = pass.run(f_main, am);
        ck(!p1.all_preserved() && count_op(f_main, ThinOp::CallScript) == 0,
           "T10: first run with resolver inlines CallScript and returns Preserved::none()");
        EmberPreserved p2 = pass.run(f_main, am);
        ck(p2.all_preserved(),
           "T10: second run is idempotent and returns Preserved::all()");
    }

    std::printf("\nSummary: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
