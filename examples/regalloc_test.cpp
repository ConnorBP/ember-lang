// regalloc_test.cpp — Stage 3: linear-scan register allocation value-preservation +
// register-assignment gate.
//
// Verifies that run_regalloc + emit_x64 produce the SAME i64 return as the
// all-frame-slot path (regalloc off). The test compiles each workload TWO ways:
//   (a) lower_function → emit_x64 (regalloc OFF — the existing all-frame path)
//   (b) lower_function → run_regalloc → emit_x64 (regalloc ON)
// and asserts identical i64 returns. It also checks that the regalloc actually
// assigned SOME VRegs to registers (ra.enabled + at least one in_reg assignment)
// for the register-heavy workloads.
//
// Modeled on ir_passes_test.cpp (the M struct, ck() macro, call0_i64 pattern).

#include "../src/engine.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"
#include "../src/globals.hpp"
#include "../src/binding_builder.hpp"
#include "../src/thin_ir.hpp"
#include "../src/thin_lower.hpp"
#include "../src/thin_emit.hpp"
#include "../src/regalloc.hpp"

#include <cstdio>
#include <memory>
#include <string>
#include <unordered_map>

using namespace ember;

// Architecture detection: both x86-64 (emit_x64, rbx/r12/r13/r15/rsi/rdi) and
// ARM64 (emit_arm64, x20..x24 catch-saved + x25..x28 leaf-only) now run full
// Stage 3 linear-scan register allocation.
static constexpr bool kIsArm64 =
#if defined(__aarch64__) || defined(__arm64__) || defined(_M_ARM64)
    true
#else
    false
#endif
    ;

// ─── Workloads ───
// Each exercises a pattern that benefits from register allocation: multiple
// live values, recursion, loop accumulators, register pressure.

// Register-heavy: many simultaneously-live intermediates (a*b*c*d + e*f*g*h)
static const char* SRC_REG_PRESSURE =
    "fn main() -> i64 {\n"
    "    let a: i64 = 1; let b: i64 = 2; let c: i64 = 3; let d: i64 = 4;\n"
    "    let e: i64 = 5; let f: i64 = 6; let g: i64 = 7; let h: i64 = 8;\n"
    "    let p1: i64 = a * b * c * d;     // 24\n"
    "    let p2: i64 = e * f * g * h;     // 1680\n"
    "    return p1 + p2;                  // 1704\n"
    "}\n";

// Recursion (fibonacci): callee-saved registers must survive calls
static const char* SRC_RECURSION =
    "fn fib(n: i64) -> i64 {\n"
    "    if (n < 2) { return n; }\n"
    "    return fib(n - 1) + fib(n - 2);\n"
    "}\n"
    "fn main() -> i64 { return fib(15); }\n";  // 610

// Loop accumulator: the loop variable + sum stay live across iterations
static const char* SRC_LOOP_ACCUM =
    "fn main() -> i64 {\n"
    "    let mut s: i64 = 0;\n"
    "    let mut i: i64 = 0;\n"
    "    while (i < 100) {\n"
    "        s = s + i * i;\n"
    "        i = i + 1;\n"
    "    }\n"
    "    return s;  // sum of i^2 for i=0..99 = 328350\n"
    "}\n";

// Nested function calls (fact): deeper recursion + multiply across calls
static const char* SRC_FACTORIAL =
    "fn fact(n: i64) -> i64 {\n"
    "    if (n <= 1) { return 1; }\n"
    "    return n * fact(n - 1);\n"
    "}\n"
    "fn main() -> i64 { return fact(10); }\n";  // 3628800

// Multiple returns + branches: values flow through different paths
static const char* SRC_BRANCHES =
    "fn classify(n: i64) -> i64 {\n"
    "    if (n < 0) { return 0 - n; }\n"
    "    if (n == 0) { return 1; }\n"
    "    if (n < 10) { return n * 2; }\n"
    "    if (n < 100) { return n + 100; }\n"
    "    return n;\n"
    "}\n"
    "fn main() -> i64 {\n"
    "    let mut acc: i64 = 0;\n"
    "    let mut i: i64 = 0;\n"
    "    while (i < 50) {\n"
    "        acc = acc + classify(i);\n"
    "        i = i + 1;\n"
    "    }\n"
    "    return acc;\n"
    "}\n";

// Compound assignment + inc/dec (register-heavy mutations)
static const char* SRC_COMPOUND =
    "fn main() -> i64 {\n"
    "    let mut a: i64 = 10;\n"
    "    a += 5;   // 15\n"
    "    a -= 3;   // 12\n"
    "    a *= 2;   // 24\n"
    "    a /= 4;   // 6\n"
    "    a %= 4;   // 2\n"
    "    let mut b: i64 = 5;\n"
    "    let post: i64 = b++;  // post=5, b=6\n"
    "    let pre: i64 = ++b;   // pre=7, b=7\n"
    "    return a + b + post + pre;  // 2+7+5+7 = 21\n"
    "}\n";

// Integer arithmetic edges (div, mod, shifts, bitwise)
static const char* SRC_INT_OPS =
    "fn main() -> i64 {\n"
    "    let a: i64 = 7 / 2;      // 3\n"
    "    let b: i64 = 7 % 3;      // 1\n"
    "    let c: i64 = 1 << 8;     // 256\n"
    "    let d: i64 = 256 >> 2;   // 64\n"
    "    let e: i64 = 0x0F | 0xF0; // 255\n"
    "    let f: i64 = 0xFF & 0x0F; // 15\n"
    "    let g: i64 = 0xFF ^ 0x0F; // 240\n"
    "    return a + b + c + d + e + f + g;  // 3+1+256+64+255+15+240 = 834\n"
    "}\n";

// ─── Test infrastructure (modeled on ir_passes_test.cpp) ───

struct M {
    std::vector<CompiledFn> fns;
    std::unique_ptr<DispatchTable> table;
    std::unordered_map<std::string, int> slots;
    GlobalsBlock gb;
    std::vector<uint8_t> gbs;
    StructLayoutTable layouts;
    Program prog;
    // The execution context. The workloads are compiled with use_context_reg=
    // true + emit_depth_checks=true, so the JIT'd code reads/writes the
    // call-depth counter via [r14 + offset]. A raw `int64_t (*)()` call leaves
    // r14 as whatever garbage the CRT left, so the depth check's `inc [r14+off]`
    // writes a random memory location and its `cmp [r14+max_depth]` reads one —
    // silent corruption that eventually surfaces as a SIGILL in a later,
    // unrelated workload (the call-heavy workloads corrupt memory; the next
    // JIT'd function trips over it). ember_call_void installs ctx into r14
    // (the B1 thunk), so the depth check touches THIS context's real fields
    // and the call-depth guard works as designed. Mirrors the in_context/
    // thread_safety harnesses (which pass a real context_t to ember_call_*).
    ember::context_t ctx{};
    M() : table(std::make_unique<DispatchTable>(0)) {}
};

static int g_fail = 0;
static void ck(bool c, const char* m) {
    std::printf("[%s] %s\n", c ? "PASS" : "FAIL", m);
    if (!c) g_fail = 1;
}

// Compile with optional regalloc (runs between lower_function and emit_x64).
// Returns the module. When regalloc_on is true, also returns whether the
// regalloc assigned any VRegs to registers (via *any_in_reg).
static std::unique_ptr<M> compile_with(bool regalloc_on, const std::string& src,
                                       bool* any_in_reg = nullptr) {
    auto m = std::make_unique<M>();
    auto lr = tokenize(src, "<regalloc_test>");
    if (!lr.ok) { std::printf("FAIL: lex: %s\n", lr.error.c_str()); return nullptr; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("FAIL: parse: %s\n", pr.error.c_str()); return nullptr; }
    m->prog = std::move(pr.program);
    int si = 0;
    for (auto& fn : m->prog.funcs) { m->slots[fn.name] = si++; fn.slot = si - 1; }

    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable overloads;
    m->layouts = build_struct_layouts(m->prog);
    m->prog.string_xor_key = 0;
    auto sr = sema(m->prog, natives, m->slots, 0, &overloads, &m->layouts);
    if (!sr.ok) {
        std::printf("FAIL: sema: %s\n", sr.errors.empty() ? "<unknown>" : sr.errors[0].msg.c_str());
        return nullptr;
    }

    m->gbs.assign(0, 0);
    m->gb.base = 0;
    g_globals_for_codegen = &m->gb;
    m->table = std::make_unique<DispatchTable>(m->prog.funcs.size());

    CodeGenCtx ctx;
    ctx.globals_base = 0;
    ctx.dispatch_base = int64_t(m->table->base());
    ctx.natives = &natives;
    ctx.script_slots = &m->slots;
    ctx.structs = &m->layouts;
    ctx.use_context_reg = true;
    ctx.enable_ir_backend = false;
    ctx.emit_depth_checks = true;

    for (auto& fn : m->prog.funcs) {
        ThinFunction thf = lower_function(fn, ctx);
        if (thf.blocks.empty()) {
            std::printf("FAIL: lower_function gave empty blocks for %s\n", fn.name.c_str());
            return nullptr;
        }
        if (regalloc_on) {
            run_regalloc(thf);
            if (any_in_reg && fn.name == "main") {
                for (const auto& [v, a] : thf.ra.map)
                    if (a.in_reg) { *any_in_reg = true; break; }
            }
        }
        CompiledFn cf = kIsArm64 ? emit_arm64(thf, ctx) : emit_x64(thf, ctx);
        if (cf.bytes.empty()) {
            std::printf("FAIL: emit gave empty bytes for %s\n", fn.name.c_str());
            return nullptr;
        }
        if (!finalize(cf)) {
            std::printf("FAIL: alloc_executable for %s\n", fn.name.c_str());
            return nullptr;
        }
        m->table->set(fn.slot, cf.entry);
        m->fns.push_back(std::move(cf));
    }
    return m;
}

static int64_t call0_i64(M& m, const std::string& fn) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1;
    void* e = m.table->get(it->second);
    // Install a fresh per-call state on the context + enter via the B1 thunk
    // (sets r14 = &m.ctx). The workloads use use_context_reg + depth checks,
    // so r14 MUST point at a real context_t — a raw call leaves it garbage and
    // the depth guard corrupts memory (see the M::ctx note). budget is left
    // high (no false budget traps); depth starts at 0.
    m.ctx.call_depth = 0;
    m.ctx.catch_depth = 0;
    m.ctx.thrown_value = 0;
    m.ctx.budget_remaining = 2'000'000'000LL;
    return ember::ember_call_void(e, &m.ctx);
}

// ─── ARM64 path: frame-only emission via compile_func_checked ───
// On ARM64 the linear-scan regalloc is architecturally N/A (it assigns x86
// callee-saved register IDs emit_arm64 does not consume). compile_func_checked
// skips run_regalloc on ARM64 (a `&& false` guard in codegen.cpp) and uses
// emit_arm64 (frame-only). This helper compiles each workload through
// compile_func_checked with enable_ir_backend=true + enable_regalloc=true +
// request_transformed_ir=true, so the ARM64 branch can assert:
//   (a) frame-only emission is selected (cr.backend == CompileBackend::IRBackend)
//   (b) no x86 register IDs reached emit_arm64 (cr.transformed->ra.enabled ==
//       false + ra.map empty + ra.used_reg_ids empty — regalloc was skipped)
//   (c) the correct value is produced (call0_i64 == expected)
// Returns the module + (via out_cr) the main fn's CompileResult for ra inspection.
static std::unique_ptr<M> compile_arm64(const std::string& src,
                                        CompileResult* out_cr = nullptr) {
    auto m = std::make_unique<M>();
    auto lr = tokenize(src, "<regalloc_test>");
    if (!lr.ok) { std::printf("FAIL: lex: %s\n", lr.error.c_str()); return nullptr; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("FAIL: parse: %s\n", pr.error.c_str()); return nullptr; }
    m->prog = std::move(pr.program);
    int si = 0;
    for (auto& fn : m->prog.funcs) { m->slots[fn.name] = si++; fn.slot = si - 1; }

    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable overloads;
    m->layouts = build_struct_layouts(m->prog);
    m->prog.string_xor_key = 0;
    auto sr = sema(m->prog, natives, m->slots, 0, &overloads, &m->layouts);
    if (!sr.ok) {
        std::printf("FAIL: sema: %s\n", sr.errors.empty() ? "<unknown>" : sr.errors[0].msg.c_str());
        return nullptr;
    }

    m->gbs.assign(0, 0);
    m->gb.base = 0;
    g_globals_for_codegen = &m->gb;
    m->table = std::make_unique<DispatchTable>(m->prog.funcs.size());

    CodeGenCtx ctx;
    ctx.globals_base = 0;
    ctx.dispatch_base = int64_t(m->table->base());
    ctx.natives = &natives;
    ctx.script_slots = &m->slots;
    ctx.structs = &m->layouts;
    ctx.use_context_reg = true;
    ctx.enable_ir_backend = true;   // ARM64: IR backend is the sole codegen path
    ctx.enable_regalloc = true;     // requested — but compile_func_checked skips it on ARM64
    ctx.emit_depth_checks = true;
    ctx.request_transformed_ir = true;  // so cr.transformed has the post-pass IR for ra inspection

    for (auto& fn : m->prog.funcs) {
        CompileResult cr = compile_func_checked(fn, ctx);
        if (fn.name == "main" && out_cr) *out_cr = cr;  // save main's result for ra checks
        CompiledFn cf = std::move(cr.compiled);
        if (cf.bytes.empty()) {
            std::printf("FAIL: compile_func_checked gave empty bytes for %s\n", fn.name.c_str());
            return nullptr;
        }
        if (!finalize(cf)) {
            std::printf("FAIL: alloc_executable for %s\n", fn.name.c_str());
            return nullptr;
        }
        m->table->set(fn.slot, cf.entry);
        m->fns.push_back(std::move(cf));
    }
    return m;
}

int main() {
    std::printf("=== regalloc_test: Stage 3 linear-scan register allocation ===\n\n");
    std::fflush(stdout);

    struct Workload { const char* name; const char* src; int64_t expected; bool expect_regs; };
    Workload workloads[] = {
        {"reg_pressure",  SRC_REG_PRESSURE, 1704,    true},
        {"recursion_fib", SRC_RECURSION,    610,     true},
        {"loop_accum",    SRC_LOOP_ACCUM,   328350,  true},
        {"factorial",     SRC_FACTORIAL,    3628800, true},
        {"branches",      SRC_BRANCHES,     0,       true},  // computed below
        {"compound",      SRC_COMPOUND,     21,      true},
        {"int_ops",       SRC_INT_OPS,      834,     true},
    };
    int NW = int(sizeof(workloads) / sizeof(workloads[0]));

    // ─── Native regalloc execution suite (both x86-64 and ARM64) ───
    {
    // (1) Value-preservation: regalloc ON vs OFF must produce identical results.
    std::printf("(1) Value-preservation (regalloc ON vs OFF)\n"); std::fflush(stdout);
    for (int wi = 0; wi < NW; ++wi) {
        const auto& wl = workloads[wi];
        std::printf("  [%d] %s ...\n", wi, wl.name); std::fflush(stdout);

        // Compile WITHOUT regalloc (baseline)
        auto m_off = compile_with(false, wl.src);
        if (!m_off) { ck(false, wl.name); continue; }
        int64_t rc_off = call0_i64(*m_off, "main");

        // Compile WITH regalloc
        bool any_in_reg = false;
        auto m_on = compile_with(true, wl.src, &any_in_reg);
        if (!m_on) { ck(false, wl.name); continue; }
        int64_t rc_on = call0_i64(*m_on, "main");

        char buf[256];
        std::snprintf(buf, sizeof(buf), "%s: regalloc-off=%lld regalloc-on=%lld %s",
                      wl.name, (long long)rc_off, (long long)rc_on,
                      (rc_off == rc_on) ? "(match)" : "(MISMATCH!)");
        ck(rc_off == rc_on, buf);

        // Also verify against the hardcoded expected value (independent check)
        if (wl.name != std::string("branches")) {
            std::snprintf(buf, sizeof(buf), "%s: expected=%lld got=%lld",
                          wl.name, (long long)wl.expected, (long long)rc_on);
            ck(rc_on == wl.expected, buf);
        }

        // For "branches", store the baseline for the expected check
        if (wl.name == std::string("branches")) {
            workloads[wi].expected = rc_off;  // use the no-regalloc result as expected
        }
    }

    // (2) Register assignment: the regalloc should actually assign VRegs to
    // registers for register-heavy workloads (not spill everything).
    std::printf("\n(2) Register assignment (at least one VReg in a register)\n");
    for (int wi = 0; wi < NW; ++wi) {
        const auto& wl = workloads[wi];
        bool any_in_reg = false;
        auto m = compile_with(true, wl.src, &any_in_reg);
        if (!m) { ck(false, wl.name); continue; }
        char buf[256];
        std::snprintf(buf, sizeof(buf), "%s: regalloc assigned VRegs to registers", wl.name);
        if (wl.expect_regs) {
            ck(any_in_reg, buf);
        } else {
            ck(true, buf);  // don't care
        }
    }

    // (3) Regalloc result sanity: ra.enabled is set, used_reg_ids are valid
    // callee-saved registers (rbx=3, rsi=6, rdi=7, r12=12, r13=13, r15=15).
    std::printf("\n(3) Regalloc result sanity (valid callee-saved registers)\n");
    {
        auto m = compile_with(true, SRC_REG_PRESSURE);
        if (!m) { ck(false, "sanity compile"); }
        else {
            // Re-lower to inspect the regalloc result directly
            auto lr = tokenize(SRC_REG_PRESSURE, "<regalloc_test>");
            auto pr = parse(std::move(lr.toks));
            Program prog = std::move(pr.program);
            int si = 0;
            std::unordered_map<std::string, int> slots;
            for (auto& fn : prog.funcs) { slots[fn.name] = si++; fn.slot = si - 1; }
            std::unordered_map<std::string, NativeSig> natives;
            OpOverloadTable overloads;
            StructLayoutTable layouts = build_struct_layouts(prog);
            prog.string_xor_key = 0;
            sema(prog, natives, slots, 0, &overloads, &layouts);
            GlobalsBlock gb; gb.base = 0; g_globals_for_codegen = &gb;
            DispatchTable table(prog.funcs.size());
            CodeGenCtx ctx;
            ctx.globals_base = 0; ctx.dispatch_base = int64_t(table.base());
            ctx.natives = &natives; ctx.script_slots = &slots; ctx.structs = &layouts;
            ctx.use_context_reg = true; ctx.enable_ir_backend = false;

            for (auto& fn : prog.funcs) {
                ThinFunction thf = lower_function(fn, ctx);
                run_regalloc(thf);
                ck(thf.ra.enabled, "regalloc enabled for each fn");
                // Check all used_reg_ids are valid callee-saved registers for this ISA
                for (int32_t rid : thf.ra.used_reg_ids) {
                    bool valid = kIsArm64
                        ? (rid >= 20 && rid <= 28)
                        : (rid == 3 || rid == 6 || rid == 7 ||
                           rid == 12 || rid == 13 || rid == 15);
                    if (!valid) {
                        char buf[128];
                        std::snprintf(buf, sizeof(buf), "invalid reg_id %d in %s", rid, fn.name.c_str());
                        ck(false, buf);
                    }
                }
                // Check save_offsets are valid (non-zero, rbp-negative)
                for (int32_t off : thf.ra.save_offsets) {
                    if (off >= 0) {
                        char buf[128];
                        std::snprintf(buf, sizeof(buf), "invalid save_offset %d in %s", off, fn.name.c_str());
                        ck(false, buf);
                    }
                }
                // Check frame_size was extended to fit save slots
                int32_t max_save = 0;
                for (int32_t off : thf.ra.save_offsets) {
                    if (-off > max_save) max_save = -off;
                }
                if (thf.frame.frame_size < max_save + 16) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "frame_size %d too small for save slots in %s (need >= %d)",
                                  thf.frame.frame_size, fn.name.c_str(), max_save + 16);
                    ck(false, buf);
                }
            }
            ck(true, "all used_reg_ids are valid callee-saved registers");
        }
    }

    // (4) Regalloc with num_regs=1 (forced spilling): still value-correct
    std::printf("\n(4) Forced spilling (num_regs=1) value-correctness\n");
    {
        auto m_off = compile_with(false, SRC_RECURSION);
        if (!m_off) { ck(false, "spill baseline compile"); }
        else {
            int64_t rc_off = call0_i64(*m_off, "main");

            // Compile with regalloc restricted to 1 register (forces spilling)
            auto lr = tokenize(SRC_RECURSION, "<regalloc_test>");
            auto pr = parse(std::move(lr.toks));
            auto m = std::make_unique<M>();
            m->prog = std::move(pr.program);
            int si = 0;
            for (auto& fn : m->prog.funcs) { m->slots[fn.name] = si++; fn.slot = si - 1; }
            std::unordered_map<std::string, NativeSig> natives;
            OpOverloadTable overloads;
            m->layouts = build_struct_layouts(m->prog);
            m->prog.string_xor_key = 0;
            sema(m->prog, natives, m->slots, 0, &overloads, &m->layouts);
            m->gbs.assign(0, 0); m->gb.base = 0; g_globals_for_codegen = &m->gb;
            m->table = std::make_unique<DispatchTable>(m->prog.funcs.size());
            CodeGenCtx ctx;
            ctx.globals_base = 0; ctx.dispatch_base = int64_t(m->table->base());
            ctx.natives = &natives; ctx.script_slots = &m->slots; ctx.structs = &m->layouts;
            ctx.use_context_reg = true; ctx.enable_ir_backend = false; ctx.emit_depth_checks = true;
            for (auto& fn : m->prog.funcs) {
                ThinFunction thf = lower_function(fn, ctx);
                run_regalloc(thf, 1);  // only 1 register (rbx / x20)
                CompiledFn cf = kIsArm64 ? emit_arm64(thf, ctx) : emit_x64(thf, ctx);
                finalize(cf);
                m->table->set(fn.slot, cf.entry);
                m->fns.push_back(std::move(cf));
            }
            int64_t rc_on = call0_i64(*m, "main");
            char buf[256];
            std::snprintf(buf, sizeof(buf), "forced-spill fib(15): off=%lld on=%lld %s",
                          (long long)rc_off, (long long)rc_on,
                          (rc_off == rc_on) ? "(match)" : "(MISMATCH!)");
            ck(rc_off == rc_on, buf);
        }
    }

    // (5) Regalloc OFF is byte-identical to the existing path (regalloc is
    // a no-op when ra.enabled is false — the emit falls back to all-frame).
    // (x86-only: inspects the lowered ThinFunction's ra field directly.)
    std::printf("\n(5) Regalloc-off is a no-op (ra.enabled stays false)\n");
    {
        auto lr = tokenize(SRC_REG_PRESSURE, "<regalloc_test>");
        auto pr = parse(std::move(lr.toks));
        Program prog = std::move(pr.program);
        int si = 0;
        std::unordered_map<std::string, int> slots;
        for (auto& fn : prog.funcs) { slots[fn.name] = si++; fn.slot = si - 1; }
        std::unordered_map<std::string, NativeSig> natives;
        OpOverloadTable overloads;
        StructLayoutTable layouts = build_struct_layouts(prog);
        prog.string_xor_key = 0;
        sema(prog, natives, slots, 0, &overloads, &layouts);
        GlobalsBlock gb; gb.base = 0; g_globals_for_codegen = &gb;
        DispatchTable table(prog.funcs.size());
        CodeGenCtx ctx;
        ctx.globals_base = 0; ctx.dispatch_base = int64_t(table.base());
        ctx.natives = &natives; ctx.script_slots = &slots; ctx.structs = &layouts;
        ctx.use_context_reg = true; ctx.enable_ir_backend = false;
        for (auto& fn : prog.funcs) {
            ThinFunction thf = lower_function(fn, ctx);
            ck(!thf.ra.enabled, "regalloc off by default (ra.enabled=false)");
        }
    }

    // (6) Unwind preservation (TryCatch + Throw across callee-saved regs) &
    //     F121 promoted-slot live mutation (`x + (x = 5)` semantics).
    std::printf("\n(6) Unwind preservation + promoted-slot mutation (native ISA)\n");
    {
        static const char* SRC_UNWIND_REGALLOC =
            "fn leaf_throw(k: i64) -> i64 {\n"
            "    let a: i64 = k + 1; let b: i64 = k + 2;\n"
            "    let c: i64 = k + 3; let d: i64 = k + 4;\n"
            "    let s: i64 = a + b + c + d;\n"
            "    if (k > 5) { throw s; }\n"
            "    return s;\n"
            "}\n"
            "fn catcher(k: i64) -> i64 {\n"
            "    try { return leaf_throw(k); } catch (e) { return e + 1000; }\n"
            "}\n"
            "fn main() -> i64 {\n"
            "    let x1: i64 = 11; let x2: i64 = 22; let x3: i64 = 33; let x4: i64 = 44;\n"
            "    let r1: i64 = catcher(3);\n"
            "    let r2: i64 = catcher(7);\n"
            "    return x1 + x2 + x3 + x4 + r1 + r2;\n"
            "}\n";
        // r1 = (4+5+6+7) = 22; r2 = (8+9+10+11) + 1000 = 1038; x1..x4 = 110 => 1170
        auto m_off = compile_with(false, SRC_UNWIND_REGALLOC);
        auto m_on  = compile_with(true,  SRC_UNWIND_REGALLOC);
        ck(m_off && m_on, "unwind_regalloc compiles off and on");
        if (m_off && m_on) {
            int64_t rc_off = call0_i64(*m_off, "main");
            int64_t rc_on  = call0_i64(*m_on,  "main");
            ck(rc_off == 1170 && rc_on == 1170, "unwind_regalloc preserves outer callee-saved regs (== 1170)");
        }

        static const char* SRC_PROMOTED_MUT =
            "fn main() -> i64 {\n"
            "    let mut x: i64 = 10;\n"
            "    let mut s: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 20) {\n"
            "        let old: i64 = x;\n"
            "        x = x + i;\n"
            "        s = s + old + x;\n"
            "        i = i + 1;\n"
            "    }\n"
            "    return s;\n"
            "}\n";
        auto mp_off = compile_with(false, SRC_PROMOTED_MUT);
        auto mp_on  = compile_with(true,  SRC_PROMOTED_MUT);
        ck(mp_off && mp_on, "promoted_mut compiles off and on");
        if (mp_off && mp_on) {
            int64_t rc_off = call0_i64(*mp_off, "main");
            int64_t rc_on  = call0_i64(*mp_on,  "main");
            ck(rc_off == rc_on && rc_on > 0, "promoted_mut matches regalloc-off exactly");
        }
    }

    }  // end native regalloc execution suite

    // ─── (7) Cross-target ARM64 regalloc + emit_arm64 verification (all hosts) ───
    std::printf("\n(7) Cross-target ARM64 regalloc pool & emit_arm64 checks (all hosts)\n");
    {
        auto lower_and_check_arm64 = [&](const char* label, const char* src,
                                         bool expect_enabled, bool expect_catch_safe_only,
                                         bool expect_promoted) {
            auto lr = tokenize(src, "<arm64_ra>");
            auto pr = parse(std::move(lr.toks));
            Program prog = std::move(pr.program);
            int si = 0;
            std::unordered_map<std::string, int> slots;
            for (auto& fn : prog.funcs) { slots[fn.name] = si++; fn.slot = si - 1; }
            std::unordered_map<std::string, NativeSig> natives;
            OpOverloadTable overloads;
            StructLayoutTable layouts = build_struct_layouts(prog);
            prog.string_xor_key = 0;
            auto sr = sema(prog, natives, slots, 0, &overloads, &layouts);
            if (!sr.ok && !sr.errors.empty())
                std::printf("  sema error (%s): %s\n", label, sr.errors[0].msg.c_str());
            ck(sr.ok, label);
            if (!sr.ok) return;
            GlobalsBlock gb; gb.base = 0; g_globals_for_codegen = &gb;
            DispatchTable table(prog.funcs.size());
            CodeGenCtx ctx;
            ctx.globals_base = 0; ctx.dispatch_base = int64_t(table.base());
            ctx.natives = &natives; ctx.script_slots = &slots; ctx.structs = &layouts;
            ctx.use_context_reg = true; ctx.enable_ir_backend = true;

            bool any_enabled = false;
            bool any_promoted = false;
            bool all_valid_regs = true;
            bool all_catch_safe = true;
            bool any_bytes_differ = false;
            bool all_emitted = true;
            for (auto& fn : prog.funcs) {
                ThinFunction thf_off = lower_function(fn, ctx);
                ThinFunction thf_on  = thf_off;
                run_regalloc(thf_on, 0, false, RegAllocTarget::Arm64);
                if (thf_on.ra.enabled) {
                    any_enabled = true;
                    if (!thf_on.ra.frame_reg_map.empty()) any_promoted = true;
                    for (int32_t rid : thf_on.ra.used_reg_ids) {
                        if (rid < 20 || rid > 28) all_valid_regs = false;
                        if (rid > 24) all_catch_safe = false;
                    }
                    for (const auto& [v, a] : thf_on.ra.map) {
                        (void)v;
                        if (a.in_reg && (a.reg_id < 20 || a.reg_id > 28)) all_valid_regs = false;
                        if (a.in_reg && a.reg_id > 24) all_catch_safe = false;
                    }
                    for (const auto& [off, rid] : thf_on.ra.frame_reg_map) {
                        (void)off;
                        if (rid < 20 || rid > 28) all_valid_regs = false;
                        if (rid > 24) all_catch_safe = false;
                    }
                }
                CompiledFn cf_off = emit_arm64(thf_off, ctx);
                CompiledFn cf_on  = emit_arm64(thf_on,  ctx);
                if (cf_off.bytes.empty() || cf_on.bytes.empty() ||
                    (cf_on.bytes.size() % 4) != 0) all_emitted = false;
                if (cf_off.bytes != cf_on.bytes) any_bytes_differ = true;
            }
            char buf[256];
            std::snprintf(buf, sizeof(buf), "arm64[%s]: enabled=%d (want %d)", label, any_enabled, expect_enabled);
            ck(any_enabled == expect_enabled, buf);
            std::snprintf(buf, sizeof(buf), "arm64[%s]: all regs in x20..x28", label);
            ck(all_valid_regs, buf);
            if (expect_catch_safe_only) {
                std::snprintf(buf, sizeof(buf), "arm64[%s]: calling/throwing fn restricted to x20..x24", label);
                ck(all_catch_safe, buf);
            }
            if (expect_promoted) {
                std::snprintf(buf, sizeof(buf), "arm64[%s]: promoted hot scalar frame slots", label);
                ck(any_promoted, buf);
            }
            std::snprintf(buf, sizeof(buf), "arm64[%s]: emit_arm64 produced valid 4B-aligned code", label);
            ck(all_emitted, buf);
            if (expect_enabled) {
                std::snprintf(buf, sizeof(buf), "arm64[%s]: regalloc changed emitted ARM64 bytes", label);
                ck(any_bytes_differ, buf);
            }
        };

        lower_and_check_arm64("reg_pressure_leaf", SRC_REG_PRESSURE, true, false, false);
        lower_and_check_arm64("recursion_fib_calls", SRC_RECURSION, true, true, false);
        lower_and_check_arm64("loop_accum_promoted", SRC_LOOP_ACCUM, true, false, true);
        lower_and_check_arm64("try_catch_skipped",
            "fn main() -> i64 { try { throw 42; } catch (e) { return e; } }\n",
            false, false, false);

        // Fail-closed security check: emit_arm64 must reject non-ARM64 register IDs (e.g. x86 rbx=3).
        {
            auto lr = tokenize("fn main() -> i64 { let a: i64 = 1; let b: i64 = 2; return a + b; }\n", "<bad_ra>");
            auto pr = parse(std::move(lr.toks));
            Program prog = std::move(pr.program);
            std::unordered_map<std::string, int> slots{{"main", 0}};
            prog.funcs[0].slot = 0;
            std::unordered_map<std::string, NativeSig> natives;
            OpOverloadTable overloads;
            StructLayoutTable layouts = build_struct_layouts(prog);
            sema(prog, natives, slots, 0, &overloads, &layouts);
            GlobalsBlock gb; gb.base = 0; g_globals_for_codegen = &gb;
            DispatchTable table(1);
            CodeGenCtx ctx;
            ctx.dispatch_base = int64_t(table.base());
            ctx.natives = &natives; ctx.script_slots = &slots; ctx.structs = &layouts;
            ctx.use_context_reg = true;
            ThinFunction thf = lower_function(prog.funcs[0], ctx);
            run_regalloc(thf, 0, false, RegAllocTarget::X64);  // bogus x86 IDs fed to ARM64!
            bool threw = false;
            try { (void)emit_arm64(thf, ctx); } catch (const std::exception&) { threw = true; }
            ck(threw, "arm64 fail-closed: emit_arm64 rejects x86 regalloc register IDs");
        }
    }

    if (kIsArm64) {
    // ─── ARM64 compile_func_checked integration check ───
    std::printf("\n(ARM64) compile_func_checked reaches Regalloc stage with x20..x28\n");
    {
        CompileResult cr;
        auto m = compile_arm64(SRC_REG_PRESSURE, &cr);
        ck(m != nullptr, "ARM64 compile_func_checked regalloc-enabled succeeds");
        if (m) {
            ck(cr.backend == CompileBackend::IRBackend,
               "ARM64: enable_regalloc=true uses IRBackend");
            const CompileStageTrace* rt = cr.stage(CompileStage::Regalloc);
            ck(rt != nullptr && rt->reached,
               "ARM64: Regalloc stage REACHED when enable_regalloc=true");
            if (cr.transformed) {
                ck(cr.transformed->ra.enabled,
                   "ARM64: post-pass ra.enabled == true");
                bool all_arm64 = !cr.transformed->ra.used_reg_ids.empty();
                for (int32_t rid : cr.transformed->ra.used_reg_ids)
                    if (rid < 20 || rid > 28) all_arm64 = false;
                ck(all_arm64, "ARM64: post-pass used_reg_ids are non-empty and in x20..x28");
            }
            int64_t rc = call0_i64(*m, "main");
            char buf[256];
            std::snprintf(buf, sizeof(buf), "ARM64: reg_pressure correct under regalloc (=%lld)", (long long)rc);
            ck(rc == 1704, buf);
        }
    }
    }  // end if (kIsArm64)

    if (g_fail) {
        std::printf("\n*** regalloc_test: FAILURES ***\n");
        return 1;
    }
    std::printf("\n*** regalloc_test: ALL PASS ***\n");
    return 0;
}
