// thin_interp_test.cpp — WASM W0: the ThinIR interpreter end-to-end gate.
//
// Lowers real ember sources to ThinFunction (via lower_function) then runs them
// through interpret_thin (the C++ interpreter, src/thin_interp.cpp) instead of
// emit_arm64, asserting the correct i64/f64/struct/slice/try-catch/GC results.
// Mirrors tests/emit_arm64_test.cpp's probe structure (compile sources + run),
// but the run is the interpreter (no JIT, no executable pages). This validates
// the interpreter produces the SAME results as emit_arm64 for every covered
// ThinOp — the W0 acceptance criterion.
//
// Coverage: int arithmetic, control flow (if/while/for), calls + recursion,
// floats, casts, structs (by-value arg/return), slices, for-each, match,
// try/catch/throw, lambdas + GC (gc_full-style), coroutines (STUB), cross-
// module handles. Safety-ON probes (budget/depth/throw traps) use
// interpret_thin_i64_safe (C++ exception recovery; the WASM build will swap
// to setjmp/longjmp).
//
// Build & run (macOS arm64):
//   cd buildm && ninja thin_interp_test && ./thin_interp_test
#include "../src/thin_interp.hpp"      // interpret_thin_*
#include "../src/thin_lower.hpp"       // lower_function
#include "../src/thin_ir.hpp"          // ThinFunction
#include "../src/engine.hpp"           // CompiledFn (for the dispatch-table type)
#include "../src/dispatch_table.hpp"   // DispatchTable (unused, but consistent)
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"          // CodeGenCtx, g_globals_for_codegen
#include "../src/globals.hpp"          // GlobalsBlock
#include "../src/context.hpp"          // context_t, TrapReason
#include "../src/trap_locs.hpp"        // GA-DIAG-04: format_trap_message
#include "../src/source_map.hpp"
#include "../src/ast.hpp"
#include "../src/gc_roots.hpp"
#include "../src/safety.hpp"          // F101 RSS failsafe probe
#include "../src/lifecycle.hpp"       // compute_host_globals_layout (globals probes)
#include "../extensions/array/ext_array.hpp"
#include "../extensions/string/ext_string.hpp"
#include "../extensions/gc/ext_gc.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <chrono>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

// Wall-clock bounds are for native runs; under a cross-compiling emulator
// CMake sets EMBER_TEST_TIME_SCALE (end of CMakeLists.txt). Native runs use 1.
static double test_time_scale() {
    const char* s = std::getenv("EMBER_TEST_TIME_SCALE");
    double v = s ? std::atof(s) : 1.0;
    return v >= 1.0 ? v : 1.0;
}

using namespace ember;

// ─── test harness (modeled on emit_arm64_test's M) ───
// The interpreter uses a ThinFunction* dispatch table (InterpDispatch), NOT
// native entry ptrs. We lower every fn + keep the ThinFunctions alive (the
// dispatch table holds pointers into them).
struct M {
    std::vector<ThinFunction> thfs;     // owns the lowered ThinFunctions
    InterpDispatch dispatch;            // slot -> ThinFunction*
    std::unordered_map<std::string, int> slots;
    GlobalsBlock gb;
    std::vector<uint8_t> gb_store;      // the globals block (zero-filled; no initializers)
    StructLayoutTable layouts;
    Program prog;
    std::unordered_map<std::string, NativeSig> natives;
    std::vector<uint8_t> allowlist;
    int slot_count = 0;
    CodeGenCtx ctx;
};

static int g_fail = 0;
// When set, compile() reports a sema rejection quietly (a probe that accepts
// either "sema rejects" or "runs safely" checks the nullptr itself).
static bool g_quiet_sema = false;
static bool g_last_sema_rejected = false;  // set by compile(): sema (not lex/parse/lower) failed
static void ck(bool c, const char* m) {
    std::printf("[%s] %s\n", c ? "PASS" : "FAIL", m);
    if (!c) g_fail = 1;
}

// Hand-registered natives for the CallNative probes (same as emit_arm64_test).
static int64_t n_dbl(int64_t x) { return x * 2; }
static int64_t n_addmul(int64_t a, int64_t b) { return a * 3 + b; }
static double n_add_d(double a, double b) { return a + b; }
static float n_add_f(float a, float b) { return a + b; }
// Round 3 (RC58): a native that charges work to the running context's budget,
// like ext_gc's collection metering. When g_burn_ctx is set it saturates that
// context's budget_remaining at 0 (as charge_collect_work does).
static context_t* g_burn_ctx = nullptr;
static int64_t n_burn() {
    if (g_burn_ctx) g_burn_ctx->budget_remaining = 0;
    return 5;
}

// Compile `src` through lex/parse/sema/lower_function. Returns the module
// with all fns lowered + installed in the InterpDispatch (ThinFunction* per
// slot). Safety is OFF by default (no budget/depth checks) — mirrors
// emit_arm64_test's compile(). The interpreter does not touch x19 (it reads
// context_t via the passed context_t*), so safety-off is a no-op for it.
static std::unique_ptr<M> compile(const std::string& src, bool gc_env = false,
                                  bool safety = false, int64_t max_depth = 8) {
    auto m = std::make_unique<M>();
    auto lr = tokenize(src, "<thin_interp_test>");
    if (!lr.ok) { std::printf("FAIL: lex: %s\n", lr.error.c_str()); return nullptr; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("FAIL: parse: %s\n", pr.error.c_str()); return nullptr; }
    m->prog = std::move(pr.program);
    int si = 0;
    for (auto& fn : m->prog.funcs) { m->slots[fn.ns.empty() ? fn.name : fn.ns + "::" + fn.name] = si++; fn.slot = si - 1; }
    m->slot_count = si;

    // natives: hand C fns + the standard string/array/gc extension natives.
    {
        NativeSig s1; s1.name = "dbl"; s1.fn_ptr = (void*)&n_dbl;
        s1.ret = type_i64(); s1.params = {type_i64()};
        m->natives["dbl"] = s1;
        NativeSig s2; s2.name = "addmul"; s2.fn_ptr = (void*)&n_addmul;
        s2.ret = type_i64(); s2.params = {type_i64(), type_i64()};
        m->natives["addmul"] = s2;
        NativeSig s3; s3.name = "add_d"; s3.fn_ptr = (void*)&n_add_d;
        s3.ret = type_f64(); s3.params = {type_f64(), type_f64()};
        m->natives["add_d"] = s3;
        NativeSig s4; s4.name = "add_f"; s4.fn_ptr = (void*)&n_add_f;
        s4.ret = type_f32(); s4.params = {type_f32(), type_f32()};
        m->natives["add_f"] = s4;
        NativeSig s5; s5.name = "burn"; s5.fn_ptr = (void*)&n_burn;
        s5.ret = type_i64(); s5.params = {};
        m->natives["burn"] = s5;
    }
    ext_string::register_natives(m->natives);
    ext_array::register_natives(m->natives);
    if (gc_env) ext_gc::register_natives(m->natives);
    OpOverloadTable overloads;
    ext_string::register_overloads(overloads);
    m->layouts = build_struct_layouts(m->prog);
    m->prog.string_xor_key = 0;  // no string encryption (ConstStringRef path)
    auto sr = sema(m->prog, m->natives, m->slots, 0, &overloads, &m->layouts);
    if (!sr.ok) {
        g_last_sema_rejected = true;
        if (g_quiet_sema) {
            std::printf("  (sema rejected: %s)\n", sr.errors.empty() ? "?" : sr.errors[0].msg.c_str());
            return nullptr;
        }
        std::printf("FAIL: sema (%zu errors):\n", sr.errors.size());
        for (auto& e : sr.errors) std::printf("  line %u: %s\n", e.line, e.msg.c_str());
        return nullptr;
    }

    m->gb.base = 0;
    if (!m->prog.globals.empty()) {
        // A program with globals gets a typed, ZERO-FILLED block (global
        // initializers are not evaluated here; a probe writes before it reads).
        HostGlobalsLayout tgl; std::string lerr;
        if (!compute_host_globals_layout(m->prog, m->layouts, tgl, &lerr)) {
            std::printf("FAIL: globals layout: %s\n", lerr.c_str());
            return nullptr;
        }
        uint32_t gi = 0;
        for (auto& g : m->prog.globals) {
            m->gb.index[g.name] = gi++;
            m->gb.types[g.name] = g.ty.get();
            m->gb.offsets[g.name] = tgl.offsets[g.name];
            m->gb.sizes[g.name] = tgl.sizes[g.name];
        }
        m->gb_store.assign(size_t(tgl.total_size) + 16, 0);
        m->gb.base = int64_t(intptr_t(m->gb_store.data()));
        m->ctx.globals_index = &m->gb.index;
        m->ctx.globals_types = &m->gb.types;
        m->ctx.globals_offsets = &m->gb.offsets;
    }
    g_globals_for_codegen = &m->gb;
    m->thfs.reserve(m->prog.funcs.size());  // stable addresses for the dispatch ptrs
    m->dispatch.resize(m->prog.funcs.size(), nullptr);

    m->ctx.globals_base = m->gb.base;
    m->ctx.dispatch_base = 0;  // the interpreter doesn't use dispatch_base
    m->ctx.natives = &m->natives;
    m->ctx.script_slots = &m->slots;
    m->ctx.structs = &m->layouts;
    m->ctx.use_context_reg = safety;  // try/catch + guards need the context reg
    m->ctx.emit_budget_checks = safety;
    m->ctx.emit_depth_checks = safety;
    m->ctx.max_call_depth = int32_t(max_depth);
    if (safety) {
        // build the fn allowlist (for CallTargetGuard probes)
        m->allowlist = build_fn_allowlist(m->slots, m->slot_count);
        m->ctx.fn_allowlist_base = int64_t(m->allowlist.data());
        m->ctx.fn_slot_count = int64_t(m->slot_count);
    }
    m->ctx.use_gc_env = gc_env;
    m->ctx.gc_frame_head_ptr = nullptr;  // the interpreter addresses ctx directly

    for (auto& fn : m->prog.funcs) {
        ThinFunction thf = lower_function(fn, m->ctx);
        if (thf.blocks.empty()) {
            std::printf("FAIL: lower_function gave empty blocks for %s (nsr='%s')\n",
                        fn.name.c_str(), thf.non_serializable_reason.c_str());
            return nullptr;
        }
        size_t idx = m->thfs.size();
        m->thfs.push_back(std::move(thf));
        m->dispatch[fn.slot] = &m->thfs[idx];
    }
    return m;
}

// Like compile() but with string encryption ON (StringDecrypt path).
static std::unique_ptr<M> compile_enc(const std::string& src) {
    auto m = std::make_unique<M>();
    auto lr = tokenize(src, "<thin_interp_test_enc>");
    if (!lr.ok) { std::printf("FAIL: lex: %s\n", lr.error.c_str()); return nullptr; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("FAIL: parse: %s\n", pr.error.c_str()); return nullptr; }
    m->prog = std::move(pr.program);
    int si = 0;
    for (auto& fn : m->prog.funcs) { m->slots[fn.name] = si++; fn.slot = si - 1; }
    m->slot_count = si;
    ext_string::register_natives(m->natives);
    ext_array::register_natives(m->natives);
    OpOverloadTable overloads;
    ext_string::register_overloads(overloads);
    m->layouts = build_struct_layouts(m->prog);
    m->prog.string_xor_key = 0x5A;  // encryption ON
    auto sr = sema(m->prog, m->natives, m->slots, 0, &overloads, &m->layouts);
    if (!sr.ok) {
        std::printf("FAIL: sema (%zu errors):\n", sr.errors.size());
        for (auto& e : sr.errors) std::printf("  line %u: %s\n", e.line, e.msg.c_str());
        return nullptr;
    }
    m->gb.base = 0;
    g_globals_for_codegen = &m->gb;
    m->thfs.reserve(m->prog.funcs.size());  // stable addresses for the dispatch ptrs
    m->dispatch.resize(m->prog.funcs.size(), nullptr);
    m->ctx.globals_base = 0;
    m->ctx.natives = &m->natives;
    m->ctx.script_slots = &m->slots;
    m->ctx.structs = &m->layouts;
    m->ctx.use_context_reg = false;
    m->ctx.emit_budget_checks = false;
    m->ctx.emit_depth_checks = false;
    for (auto& fn : m->prog.funcs) {
        ThinFunction thf = lower_function(fn, m->ctx);
        if (thf.blocks.empty()) {
            std::printf("FAIL: lower_function gave empty blocks for %s\n", fn.name.c_str());
            return nullptr;
        }
        size_t idx = m->thfs.size();
        m->thfs.push_back(std::move(thf));
        m->dispatch[fn.slot] = &m->thfs[idx];
    }
    return m;
}

// ─── call helpers (the interpreter run) ───
// Call a no-arg script fn returning i64 (main). The interpreter reads context_t
// via the passed ectx (nullptr = no context; safety-off probes pass nullptr).
static int64_t call0(M& m, const std::string& fn, context_t* ectx = nullptr) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end() || it->second >= int(m.dispatch.size())) return -1;
    return interpret_thin_i64(*m.dispatch[it->second], m.dispatch, m.ctx, ectx,
                              nullptr, 0);
}
static int64_t call1(M& m, const std::string& fn, int64_t a, context_t* ectx = nullptr) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1;
    return interpret_thin_i64(*m.dispatch[it->second], m.dispatch, m.ctx, ectx, &a, 1);
}
static int64_t call2(M& m, const std::string& fn, int64_t a, int64_t b, context_t* ectx = nullptr) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1;
    int64_t args[2] = {a, b};
    return interpret_thin_i64(*m.dispatch[it->second], m.dispatch, m.ctx, ectx, args, 2);
}
static double call2_f64(M& m, const std::string& fn, double a, double b) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1.0;
    int64_t args[2]; uint64_t bi;
    std::memcpy(&bi, &a, 8); args[0] = int64_t(bi);
    std::memcpy(&bi, &b, 8); args[1] = int64_t(bi);
    return interpret_thin_f64(*m.dispatch[it->second], m.dispatch, m.ctx, nullptr, args, 2);
}
static float call2_f32(M& m, const std::string& fn, float a, float b) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1.0f;
    int64_t args[2]; uint32_t bi;
    std::memcpy(&bi, &a, 4); args[0] = int64_t(uint64_t(bi));
    std::memcpy(&bi, &b, 4); args[1] = int64_t(uint64_t(bi));
    return float(interpret_thin_f64(*m.dispatch[it->second], m.dispatch, m.ctx, nullptr, args, 2));
}
static int64_t call1_f64_i64(M& m, const std::string& fn, double a) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1;
    int64_t args[1]; uint64_t bi; std::memcpy(&bi, &a, 8); args[0] = int64_t(bi);
    return interpret_thin_i64(*m.dispatch[it->second], m.dispatch, m.ctx, nullptr, args, 1);
}
static double call1_i64_f64(M& m, const std::string& fn, int64_t a) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1.0;
    return interpret_thin_f64(*m.dispatch[it->second], m.dispatch, m.ctx, nullptr, &a, 1);
}
// A safe call (recoverable trap via C++ exception). Returns the i64 result;
// sets *trapped = true if a trap fired. The trap reason is in ectx->last_trap.
static int64_t call0_safe(M& m, const std::string& fn, context_t* ectx, bool* trapped) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) { *trapped = false; return -1; }
    return interpret_thin_i64_safe(*m.dispatch[it->second], m.dispatch, m.ctx, ectx,
                                   nullptr, 0, trapped);
}

// ─── security fix round (interp group) probes ───
// A safe call with an arbitrary word array (+ optional struct-return buffer).
static int64_t callv_safe(M& m, const std::string& fn, const std::vector<int64_t>& args,
                          context_t* ectx, bool* trapped, void* struct_ret_dest = nullptr) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) { *trapped = false; return -1; }
    return interpret_thin_i64_safe(*m.dispatch[it->second], m.dispatch, m.ctx, ectx,
                                   args.data(), args.size(), trapped, struct_ret_dest);
}
static int64_t slot_of(M& m, const std::string& fn) {
    auto it = m.slots.find(fn);
    return it == m.slots.end() ? -1 : int64_t(it->second);
}
// The dispatch slot of the first synthetic lambda body (params[0] == __env).
static int64_t lambda_body_slot(M& m) {
    for (auto& fn : m.prog.funcs)
        if (!fn.params.empty() && fn.params[0].name == "__env" &&
            fn.slot >= 0 && size_t(fn.slot) < m.dispatch.size() && m.dispatch[fn.slot])
            return fn.slot;
    return -1;
}
static void reset_ctx(context_t& c) {
    c.last_trap = TrapReason::None;
    c.call_depth = 0;
    c.catch_depth = 0;
}
static void ck_trap(bool trapped, const context_t& c, TrapReason want, const char* what) {
    char b[256];
    std::snprintf(b, sizeof b, "%s (trapped=%d, last_trap=%d, want=%d)", what,
                  int(trapped), int(c.last_trap), int(want));
    ck(trapped && c.last_trap == want, b);
}

// Reference first-occurrence search (the old O(n*m) behaviour) for the
// string_find differential test.
static int64_t ref_find(const std::string& h, const std::string& n) {
    size_t p = h.find(n);
    return p == std::string::npos ? -1 : int64_t(p);
}

static void run_security_fix_probes() {
    std::printf("\n=== security fix round (interp group) ===\n\n");
    // A host buffer the forged pointers aim at. If the interpreter ever reads
    // it through a script-forged slice / struct pointer, the probe sees the
    // telltale pattern.
    static int64_t host_buf[8];
    const int64_t PAT = 0x1122334455667788LL;
    for (auto& w : host_buf) w = PAT;
    const int64_t buf_addr = int64_t(intptr_t(&host_buf[0]));

    // ── S1. K1 / F27: CallIndirect checks the callee's param word layout ──
    // The sema side forbids laundering a handle into a different signature;
    // this probe simulates a handle that reached a call site anyway (the host
    // passes the handle word directly). Before the fix the interpreter placed
    // the caller's words into the callee's param slots verbatim: two ints
    // became a slice {ptr,len} (arbitrary read), a slice leaked its pointer,
    // and an int became a struct pointer that was memcpy'd from.
    {
        const char* src =
            "struct Big { a: i64; b: i64; c: i64; }\n"
            "fn rd(s: i64[], i: i64) -> i64 { return s[i]; }\n"
            "fn leak(p: i64, l: i64) -> i64 { return p; }\n"
            "fn peek(s: Big) -> i64 { return s.a; }\n"
            "fn three(a: i64, b: i64, c: i64) -> i64 { return a + b + c; }\n"
            "fn sl(s: i64[]) -> i64 { return s[1]; }\n"
            "fn one(a: i64) -> i64 { return a + 1; }\n"
            "fn mkr() -> Big { return Big { a: 1, b: 2, c: 3 }; }\n"
            "fn fsum(a: f64, b: f64) -> f64 { return a + b; }\n"
            "fn call3(f: fn(i64, i64, i64) -> i64, a: i64, b: i64, c: i64) -> i64 { return f(a, b, c); }\n"
            "fn calls(f: fn(i64[]) -> i64, s: i64[]) -> i64 { return f(s); }\n"
            "fn call1(f: fn(i64) -> i64, a: i64) -> i64 { return f(a); }\n"
            "fn call2(f: fn(i64, i64) -> i64, a: i64, b: i64) -> i64 { return f(a, b); }\n"
            "fn callr(f: fn() -> Big) -> i64 { let b: Big = f(); return b.a + b.b + b.c; }\n"
            "fn call0(f: fn() -> i64) -> i64 { return f(); }\n"
            "fn mkl() -> i64 { let cap: i64 = 40; let f = fn(x: i64) -> i64 { return x + cap; }; return f(2); }\n"
            "fn main() -> i64 { return 0; }\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[S1] K1 call-layout probes: compiles");
        if (m) {
            context_t ctx; bool tr = false;
            int64_t r;
            // positive controls: matching layouts still work
            r = callv_safe(*m, "call3", {slot_of(*m, "three"), 1, 2, 3}, &ctx, &tr);
            ck(!tr && r == 6, "[S1] matching handle call (i64,i64,i64) == 6");
            r = callv_safe(*m, "calls", {slot_of(*m, "sl"), buf_addr, 4}, &ctx, &tr);
            ck(!tr && r == PAT, "[S1] matching handle call (i64[]) reads s[1]");
            r = callv_safe(*m, "mkl", {}, &ctx, &tr);
            ck(!tr && r == 42, "[S1] lambda call still works == 42");
            // two ints -> forged slice {ptr,len}: must not read the host buffer
            reset_ctx(ctx);
            r = callv_safe(*m, "call3", {slot_of(*m, "rd"), buf_addr, 1000000, 0}, &ctx, &tr);
            ck(r != PAT, "[S1] ints->slice forge does not read host memory");
            ck_trap(tr, ctx, TrapReason::BadCallTarget, "[S1] ints->slice forge traps BadCallTarget");
            // slice -> two ints: must not leak the slice pointer
            reset_ctx(ctx);
            r = callv_safe(*m, "calls", {slot_of(*m, "leak"), buf_addr, 4}, &ctx, &tr);
            ck(r != buf_addr, "[S1] slice->ints does not leak the pointer");
            ck_trap(tr, ctx, TrapReason::BadCallTarget, "[S1] slice->ints traps BadCallTarget");
            // int -> struct-by-value pointer
            reset_ctx(ctx);
            r = callv_safe(*m, "call1", {slot_of(*m, "peek"), buf_addr}, &ctx, &tr);
            ck(r != PAT, "[S1] int->struct ptr does not read host memory");
            ck_trap(tr, ctx, TrapReason::BadCallTarget, "[S1] int->struct ptr traps BadCallTarget");
            // arity mismatch (1 word for a 3-word callee)
            reset_ctx(ctx);
            r = callv_safe(*m, "call1", {slot_of(*m, "three"), 5}, &ctx, &tr);
            ck_trap(tr, ctx, TrapReason::BadCallTarget, "[S1] arity mismatch traps BadCallTarget");
            // int vs float word class
            reset_ctx(ctx);
            r = callv_safe(*m, "call2", {slot_of(*m, "fsum"), 1, 2}, &ctx, &tr);
            ck_trap(tr, ctx, TrapReason::BadCallTarget, "[S1] int->f64 word class traps BadCallTarget");
            // a lambda body reached through a plain handle with a forged env
            int64_t lslot = lambda_body_slot(*m);
            ck(lslot >= 0, "[S1] found the synthetic lambda body slot");
            if (lslot >= 0) {
                reset_ctx(ctx);
                r = callv_safe(*m, "call2", {lslot, buf_addr, 2}, &ctx, &tr);
                ck(r != PAT + 2, "[S1] lambda body via plain handle does not read a forged env");
                ck_trap(tr, ctx, TrapReason::BadCallTarget,
                        "[S1] lambda body via plain handle traps BadCallTarget");
            }
        }
    }

    // ── S2. Fu@thin_interp.cpp:1807: a trapped top-level call restores ──
    //     call_depth / catch_depth, so a reused context is not poisoned.
    {
        const char* src =
            "fn rec(n: i64) -> i64 {\n"
            "    let mut r: i64 = 0;\n"
            "    try { r = rec(n + 1); } catch (e) { r = 0; }\n"
            "    return r;\n"
            "}\n"
            "fn leaf() -> i64 { return 1; }\n"
            "fn mid() -> i64 { return leaf() + 1; }\n"
            "fn two() -> i64 { return mid() + 1; }\n"
            "fn main() -> i64 { return 0; }\n";
        auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/16);
        ck(m.get() != nullptr, "[S2] context reuse after trap: compiles (safety ON)");
        if (m) {
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 16;
            bool tr = false;
            (void)callv_safe(*m, "rec", {0}, &ctx, &tr);
            ck_trap(tr, ctx, TrapReason::StackOverflow, "[S2] runaway recursion inside try traps");
            char b[160];
            std::snprintf(b, sizeof b, "[S2] call_depth/catch_depth restored (call_depth=%d, catch_depth=%d)",
                          int(ctx.call_depth), int(ctx.catch_depth));
            ck(ctx.call_depth == 0 && ctx.catch_depth == 0, b);
            int64_t r = callv_safe(*m, "two", {}, &ctx, &tr);
            std::snprintf(b, sizeof b, "[S2] reused context: two() == 3 (got %lld, trapped=%d)",
                          (long long)r, int(tr));
            ck(!tr && r == 3, b);
        }
    }

    // ── S3. F110: string_find is linear and matches std::string::find ──
    {
        std::unordered_map<std::string, NativeSig> nat;
        ext_string::register_natives(nat);
        auto it = nat.find("string_find");
        ck(it != nat.end() && it->second.fn_ptr, "[S3] string_find registered");
        if (it != nat.end() && it->second.fn_ptr) {
            using FindFn = int64_t(*)(int64_t, int64_t);
            FindFn find = reinterpret_cast<FindFn>(it->second.fn_ptr);
            // exhaustive differential over every string on {a,b} up to the
            // given lengths (periodic needles are where linear-time searches
            // usually break), plus a 3-letter alphabet.
            std::vector<std::string> hs, ns;
            auto gen = [](const char* alpha, int k, int maxlen, std::vector<std::string>& out) {
                out.push_back("");
                std::vector<std::string> cur{""};
                for (int len = 1; len <= maxlen; ++len) {
                    std::vector<std::string> nxt;
                    for (auto& s : cur) for (int c = 0; c < k; ++c) nxt.push_back(s + alpha[c]);
                    for (auto& s : nxt) out.push_back(s);
                    cur.swap(nxt);
                }
            };
            gen("ab", 2, 9, hs);
            gen("ab", 2, 6, ns);
            std::vector<std::string> hs3, ns3;
            gen("abc", 3, 6, hs3);
            gen("abc", 3, 4, ns3);
            std::vector<int64_t> hh, nh, hh3, nh3;
            for (auto& s : hs) hh.push_back(ext_string::alloc(s));
            for (auto& s : ns) nh.push_back(ext_string::alloc(s));
            for (auto& s : hs3) hh3.push_back(ext_string::alloc(s));
            for (auto& s : ns3) nh3.push_back(ext_string::alloc(s));
            size_t bad = 0, total = 0;
            for (size_t i = 0; i < hs.size(); ++i)
                for (size_t j = 0; j < ns.size(); ++j) {
                    ++total;
                    if (find(hh[i], nh[j]) != ref_find(hs[i], ns[j])) ++bad;
                }
            for (size_t i = 0; i < hs3.size(); ++i)
                for (size_t j = 0; j < ns3.size(); ++j) {
                    ++total;
                    if (find(hh3[i], nh3[j]) != ref_find(hs3[i], ns3[j])) ++bad;
                }
            // randomized longer cases (deterministic LCG): needles up to 40
            // bytes over {a,b}, usually cut from the haystack (periodic runs,
            // near-misses), sometimes mutated by one byte.
            uint64_t seed = 0x9E3779B97F4A7C15ULL;
            auto rnd = [&seed](uint64_t mod) {
                seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
                return (seed >> 33) % mod;
            };
            for (int it2 = 0; it2 < 20000; ++it2) {
                const char* alpha = (it2 & 1) ? "ab" : "aab";  // skewed: long runs
                size_t alen = (it2 & 1) ? 2 : 3;
                std::string hstr;
                size_t hl = rnd(200);
                for (size_t q = 0; q < hl; ++q) hstr += alpha[rnd(alen)];
                std::string nstr;
                size_t nl = 1 + rnd(40);
                if (hl > 0 && rnd(4) != 0) {
                    size_t st = rnd(hl);
                    nstr = hstr.substr(st, nl);
                    if (rnd(3) == 0 && !nstr.empty()) nstr[rnd(nstr.size())] ^= 3;  // a->b / b->a
                } else {
                    for (size_t q = 0; q < nl; ++q) nstr += alpha[rnd(alen)];
                }
                ++total;
                if (find(ext_string::alloc(hstr), ext_string::alloc(nstr)) != ref_find(hstr, nstr)) ++bad;
            }
            char b[160];
            std::snprintf(b, sizeof b, "[S3] string_find differential: %zu mismatches / %zu", bad, total);
            ck(bad == 0, b);
            ck(find(0, nh[1]) == -1 && find(hh[1], 0) == -1, "[S3] invalid handles -> -1");
            // adversarial: 2^20 'a' haystack, needle = 2^19 'a' + 'b'
            // (the libc++/libstdc++ first-char+memcmp scan is ~7 s here).
            std::string hay(size_t(1) << 20, 'a');
            std::string nee(size_t(1) << 19, 'a'); nee += 'b';
            int64_t H = ext_string::alloc(hay), N = ext_string::alloc(nee);
            std::string nee2 = nee; nee2.insert(nee2.begin(), 'b');  // b a^k b
            int64_t N2 = ext_string::alloc(nee2);
            std::string hay2 = hay + "b";
            int64_t H2 = ext_string::alloc(hay2);
            auto t0 = std::chrono::steady_clock::now();
            int64_t r1 = find(H, N);
            int64_t r2 = find(H, N2);
            int64_t r3 = find(H2, N);
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0).count();
            std::snprintf(b, sizeof b, "[S3] adversarial find results (r1=%lld r2=%lld r3=%lld)",
                          (long long)r1, (long long)r2, (long long)r3);
            ck(r1 == -1 && r2 == -1 && r3 == int64_t(hay2.size() - nee.size()), b);
            // unfixed: ~15 s; fixed: ~10 ms. 5 s leaves headroom for
            // sanitizer builds / a loaded machine.
            std::snprintf(b, sizeof b, "[S3] adversarial find is linear (%lld ms < 5000)", (long long)ms);
            ck(ms < (long long)(5000 * test_time_scale()), b);
        }
    }

    // ── S4. F191: int64 -> f32 rounds once (matches scvtf) ──
    {
        const char* src =
            "fn cvt(v: i64) -> f64 { let f: f32 = v as f32; return f as f64; }\n"
            "fn nar(x: f64) -> f64 { let f: f32 = x as f32; return f as f64; }\n"
            "fn main() -> i64 { return 0; }\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[S4] i64->f32 rounding: compiles");
        if (m) {
            double r = call1_i64_f64(*m, "cvt", 1152921573326323713LL);
            char b[160];
            std::snprintf(b, sizeof b, "[S4] (2^60+2^36+1) as f32 == 2^60+2^37 (got %.17g)", r);
            ck(r == 1152921642045800448.0, b);
            double x = 0.1; int64_t xw; std::memcpy(&xw, &x, 8);
            double n = interpret_thin_f64(*m->dispatch[m->slots["nar"]], m->dispatch, m->ctx,
                                          nullptr, &xw, 1);
            std::snprintf(b, sizeof b, "[S4] 0.1 as f32 as f64 == double(float(0.1)) (got %.17g)", n);
            ck(n == double(float(0.1)), b);
        }
    }

    // ── S5. Fu@thin_interp.cpp:801: a string literal is not shared mutable ──
    //     state (each execution sees the literal's original bytes, like the
    //     JIT's StringDecrypt frame copy).
    {
        const char* src =
            "fn lit() -> i64 { let s: u8[] = \"abc\"; let v: i64 = s[0] as i64; s[0] = (v + 1) as u8; return v; }\n"
            "fn loopl() -> i64 {\n"
            "    let mut i: i64 = 0; let mut t: i64 = 0;\n"
            "    while (i < 3) { let s: u8[] = \"abc\"; t = t * 100 + (s[0] as i64); s[0] = 120 as u8; i = i + 1; }\n"
            "    return t;\n"
            "}\n"
            "fn main() -> i64 { return lit() * 10000 + lit() * 100 + lit(); }\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[S5] literal immutability: compiles (key 0 / ConstStringRef)");
        if (m) {
            char b[160];
            int64_t r = call0(*m, "main");
            std::snprintf(b, sizeof b, "[S5] three calls each see \"abc\" == 979797 (got %lld)", (long long)r);
            ck(r == 979797, b);
            r = call0(*m, "loopl");
            std::snprintf(b, sizeof b, "[S5] loop re-reads the literal == 979797 (got %lld)", (long long)r);
            ck(r == 979797, b);
        }
    }

    // ── S6. K2: LoadGlobal / StoreGlobal rebase only slice-TYPED instrs ──
    //     (hand-built IR: lowering writes slice words embedded in a global
    //     aggregate as two plain i64 words, which must stay absolute).
    {
        static int64_t gblock[8];
        for (auto& w : gblock) w = 0;
        const int64_t gbase = int64_t(intptr_t(&gblock[0]));
        static Type u8s = make_slice(std::make_shared<Type>(make_prim(Prim::U8)));
        ThinFunction f;
        f.name = "k2probe";
        f.ret_type = &type_i64();
        f.frame.frame_size = 64;
        ThinFramePlan::ParamSpill ps; ps.name = "s"; ps.ty = &u8s; ps.off = -16; ps.word0 = 0; ps.nwords = 2;
        f.frame.params.push_back(ps);
        ThinBlock blk;
        auto sg = [&](VReg src, const Type* ty, uint32_t addend) {
            ThinInstr in; in.op = ThinOp::StoreGlobal; in.src1 = src;
            in.meta.base_kind = AbsFixup::GlobalsBase; in.meta.addend = addend;
            in.meta.type = ty; in.meta.width = 8;
            blk.instrs.push_back(in);
        };
        // The parameter is read the way the lowering reads it (a LoadFrame
        // of its slot): parameters are no longer pre-seeded as VRegs 1..N
        // (round 2, RC40(3)). v1/v2 = the two words as plain i64s, v4/v5 =
        // the slice-typed pair.
        auto lf = [&](VReg dst, const Type* ty, int32_t off) {
            ThinInstr in; in.op = ThinOp::LoadFrame; in.dst = dst;
            in.meta.frame_off = off; in.meta.type = ty; in.meta.width = 8;
            blk.instrs.push_back(in);
        };
        lf(1, &type_i64(), -16);
        lf(2, &type_i64(), -8);
        lf(4, &u8s, -16);
        sg(1, &type_i64(), 0);    // plain word: absolute ptr
        sg(2, &type_i64(), 8);    // plain word: len
        sg(4, &u8s, 16);          // top-level slice: ptr - gbase
        sg(1, nullptr, 32);       // untyped instr, plain word: never rebased
                                  // (an untyped PAIR store traps: [R2])
        ThinInstr lg; lg.op = ThinOp::LoadGlobal; lg.dst = 3;
        lg.meta.base_kind = AbsFixup::GlobalsBase; lg.meta.addend = 0;
        lg.meta.type = &type_i64(); lg.meta.width = 8; lg.meta.frame_off = -24;
        blk.instrs.push_back(lg);
        blk.term.kind = TermKind::Return; blk.term.ret = 3;
        f.blocks.push_back(blk);
        InterpDispatch d{&f};
        CodeGenCtx c; c.globals_base = gbase;
        static uint8_t bytes[4] = {1, 2, 3, 4};
        int64_t args[2] = {int64_t(intptr_t(bytes)), 4};
        context_t ctx; bool tr = false;
        int64_t r = interpret_thin_i64_safe(f, d, c, &ctx, args, 2, &tr);
        ck(!tr && r == args[0], "[S6] i64-typed LoadGlobal is not rebased");
        ck(gblock[0] == args[0] && gblock[1] == 4, "[S6] i64-typed StoreGlobal words stored verbatim");
        ck(gblock[2] == args[0] - gbase && gblock[3] == 4, "[S6] slice-typed StoreGlobal stores ptr - gbase");
        ck(gblock[4] == args[0], "[S6] untyped StoreGlobal is not rebased");
    }

    // ── S7. K1 / Fu@thin_interp.cpp:604: struct-return without a buffer ──
    //     (both crashed the host before the fix: a write through a null dest)
    {
        const char* src =
            "struct Big { a: i64; b: i64; c: i64; }\n"
            "fn mkr() -> Big { return Big { a: 1, b: 2, c: 3 }; }\n"
            "fn callr(f: fn() -> Big) -> i64 { let b: Big = f(); return b.a + b.b + b.c; }\n"
            "fn call0(f: fn() -> i64) -> i64 { return f(); }\n"
            "fn main() -> i64 { return 0; }\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[S7] struct-return probes: compiles");
        if (m) {
            context_t ctx; bool tr = false;
            int64_t r = callv_safe(*m, "callr", {slot_of(*m, "mkr")}, &ctx, &tr);
            ck(!tr && r == 6, "[S7] struct-returning handle call with a matching type == 6");
            int64_t out[3] = {0, 0, 0};
            reset_ctx(ctx);
            (void)callv_safe(*m, "mkr", {}, &ctx, &tr, out);
            ck(!tr && out[0] == 1 && out[1] == 2 && out[2] == 3,
               "[S7] top-level struct return into a host buffer");
            reset_ctx(ctx);
            (void)callv_safe(*m, "mkr", {}, &ctx, &tr, nullptr);
            ck_trap(tr, ctx, TrapReason::BadCallTarget,
                    "[S7] top-level struct return with no buffer traps (no null write)");
            reset_ctx(ctx);
            (void)callv_safe(*m, "call0", {slot_of(*m, "mkr")}, &ctx, &tr);
            ck_trap(tr, ctx, TrapReason::BadCallTarget,
                    "[S7] struct-returning callee via an i64-returning handle traps");
        }
    }

    // ── S8. F101: the RSS failsafe bounds ember-era GROWTH, not the host's ──
    //     absolute working set. A host whose RSS is already above the limit
    //     when ember first checks must not be abort()ed (before the fix this
    //     probe killed the test process with SIGABRT).
    {
        const size_t rss = safety::process_rss_kb();
        ck(rss > 0, "[S8] process RSS is measurable on this platform");
        if (rss > 0) {
            const size_t saved = safety::memory_limit_kb();
            const size_t lim = rss / 2 > 1024 ? rss / 2 : 1024;  // host already "over" the cap
            safety::set_memory_limit_kb(lim);
            safety::check_memory_limit();
            ck(safety::memory_baseline_kb() > 0, "[S8] host above the cap survives (baseline-relative)");
            safety::set_memory_limit_kb(saved);
        }
    }

    // ── S9. repair pass (Fu@thin_interp.cpp:801 review): a string-literal ──
    //     copy outlives the invocation that made it. A literal slice that
    //     escapes into a global through a lambda call (a sema gap at the time
    //     of writing) pointed at a freed per-invocation buffer / frame: the
    //     later read saw recycled heap and the writes corrupted it. Either
    //     sema rejects the escape, or the run is memory-safe and reads the
    //     literal's bytes. (compile() lowers key-0 literals as StringDecrypt.)
    {
        const char* src =
            "global gsl: u8[] = \"zz\";\n"
            "fn keep(s: u8[]) -> i64 { gsl = s; return 0; }\n"
            "fn lit() -> i64 {\n"
            "    let l = fn(s: u8[]) -> i64 { return keep(s); };\n"
            "    l(\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\");\n"
            "    return 0;\n"
            "}\n"
            "fn other() -> i64 {\n"
            "    let t: u8[] = \"BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB\";\n"
            "    let r: i64 = gsl[0] as i64;\n"
            "    gsl[0] = 67 as u8;\n"
            "    return r * 1000 + (t[0] as i64);\n"
            "}\n"
            "fn churn(n: i64) -> i64 { if (n <= 0) { return 0; } let a: i64[4] = [n, n, n, n]; return a[0] + churn(n - 1); }\n"
            "fn main() -> i64 { lit(); return other(); }\n"
            "fn main2() -> i64 {\n"
            "    lit();\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 64) { gsl[i] = 255 as u8; i = i + 1; }\n"
            "    let x: i64 = churn(50);\n"
            "    lit();\n"
            "    return x + (gsl[0] as i64);\n"
            "}\n";
        g_quiet_sema = true;
        g_last_sema_rejected = false;
        auto m = compile(src);
        g_quiet_sema = false;
        if (!m) {
            // only a SEMA rejection is an acceptable outcome (a lex / parse /
            // lowering / globals-layout failure is a harness or lowering bug)
            ck(g_last_sema_rejected, "[S9] literal escape through a lambda call: rejected by sema");
        } else {
            context_t ctx; bool tr = false;
            int64_t r = callv_safe(*m, "main", {}, &ctx, &tr);
            char b[200];
            std::snprintf(b, sizeof b, "[S9] escaped literal stays live for the run: main == 65066 (got %lld, trapped=%d)",
                          (long long)r, int(tr));
            ck(!tr && r == 65066, b);
            reset_ctx(ctx);
            r = callv_safe(*m, "main2", {}, &ctx, &tr);
            std::snprintf(b, sizeof b, "[S9] writes through the escaped literal stay in its buffer: main2 == 1340 (got %lld, trapped=%d)",
                          (long long)r, int(tr));
            ck(!tr && r == 1275 + 65, b);
        }
    }

    // ── S10. repair pass (K4 / F121): values are fixed when evaluated ──
    //     An ordinary load is a snapshot of the slot, and StoreFrame never
    //     re-homes its source onto the stored local's (mutable) slot.
    {
        const char* src =
            "struct P { s: i64[]; n: i64; }\n"
            "fn take2(a: i64[], b: i64[]) -> i64 { return a[0] * 100 + b[0]; }\n"
            "fn add3(a: i64, b: i64, c: i64) -> i64 { return a * 100 + b * 10 + c; }\n"
            "fn ld_int() -> i64 { let mut y: i64 = 7; return y + (y = 5); }\n"
            "fn ld_slice() -> i64 { let x: i64[2] = [1, 2]; let y: i64[3] = [3, 4, 5];\n"
            "    let mut s: i64[] = x[..]; return take2(s, (s = y[..])); }\n"
            "fn ld_field() -> i64 { let x: i64[2] = [1, 2]; let y: i64[3] = [3, 4, 5];\n"
            "    let mut p: P = P { s: x[..], n: 0 }; return take2(p.s, (p.s = y[..])); }\n"
            "fn st_int() -> i64 { let mut a: i64 = 0; return add3((a = 1), (a = 2), (a = 3)); }\n"
            "fn st_sum() -> i64 { let mut a: i64 = 0; return (a = 5) + (a = 7); }\n"
            "fn st_pre() -> i64 { let mut i: i64 = 1; return (++i) + (++i); }\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[S10] value-snapshot probes: compile");
        if (m) {
            struct Case { const char* fn; int64_t want; };
            const Case cases[] = {
                {"ld_int", 12}, {"ld_slice", 103}, {"ld_field", 103},
                {"st_int", 123}, {"st_sum", 12}, {"st_pre", 5},
            };
            for (const Case& c : cases) {
                int64_t r = call0(*m, c.fn);
                char b[160];
                std::snprintf(b, sizeof b, "[S10] %s == %lld (got %lld)", c.fn,
                              (long long)c.want, (long long)r);
                ck(r == c.want, b);
            }
        }
    }

    // ── S11. repair pass (F22): malformed IR fails closed ──
    //     A read of a never-defined VReg and a frame slot outside the frame
    //     trap IllegalInstruction instead of fabricating 0 / touching the
    //     neighbouring interpreter heap (hand-built IR).
    {
        auto run1 = [](ThinFunction& f, context_t& ctx, bool& tr) {
            InterpDispatch d{&f};
            CodeGenCtx c;
            tr = false;
            return interpret_thin_i64_safe(f, d, c, &ctx, nullptr, 0, &tr);
        };
        {
            ThinFunction f; f.name = "undef"; f.ret_type = &type_i64();
            f.frame.frame_size = 32;
            ThinBlock blk;
            ThinInstr add; add.op = ThinOp::Add; add.dst = 2; add.src1 = 7; add.src2 = 0;
            add.imm.i = 1; add.meta.type = &type_i64(); add.meta.width = 8;
            blk.instrs.push_back(add);
            blk.term.kind = TermKind::Return; blk.term.ret = 2;
            f.blocks.push_back(blk);
            context_t ctx; bool tr = false;
            (void)run1(f, ctx, tr);
            ck_trap(tr, ctx, TrapReason::IllegalInstruction, "[S11] read of an undefined VReg traps");
        }
        for (int32_t off : {8, -40, -36}) {
            ThinFunction f; f.name = "oob"; f.ret_type = &type_i64();
            f.frame.frame_size = 32;
            ThinBlock blk;
            ThinInstr ld; ld.op = ThinOp::LoadFrame; ld.dst = 1;
            ld.meta.frame_off = off; ld.meta.type = &type_i64(); ld.meta.width = 8;
            blk.instrs.push_back(ld);
            blk.term.kind = TermKind::Return; blk.term.ret = 1;
            f.blocks.push_back(blk);
            context_t ctx; bool tr = false;
            (void)run1(f, ctx, tr);
            char b[160];
            std::snprintf(b, sizeof b, "[S11] LoadFrame at off=%d of a 32-byte frame traps", int(off));
            ck_trap(tr, ctx, TrapReason::IllegalInstruction, b);
        }
    }

    // ── S12. repair pass: under precise GC a lambda local's {slot, env} ──
    //     words stay homed at the (rooted) local: reassigning the lambda and
    //     collecting between calls keeps every call's body and env paired.
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let k: i64 = 2; let j: i64 = 5;\n"
            "    let mut l = fn[k](x: i64) -> i64 { return x + k; };\n"
            "    let a: i64 = l(40);\n"
            "    gc_collect();\n"
            "    l = fn[j](x: i64) -> i64 { return x * j; };\n"
            "    gc_collect();\n"
            "    let b: i64 = l(2);\n"
            "    let mut t: i64 = 0; let mut i: i64 = 0;\n"
            "    while (i < 50) { l = fn[i](x: i64) -> i64 { return x + i; }; gc_collect(); t = t + l(1); i = i + 1; }\n"
            "    return a * 10000 + b * 1000 + t;\n"
            "}\n";
        auto m = compile(src, /*gc_env=*/true, /*safety=*/false, /*max_depth=*/256);
        ck(m.get() != nullptr, "[S12] gc_env lambda reassign: compiles");
        if (m) {
            ext_gc::gc_init();
            ext_gc::gc_reset();
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 256;
            gc::GcGlobalRoots global_roots;
            ext_gc::gc_attach_context(&ctx, global_roots.empty() ? nullptr : &global_roots);
            int64_t r = call0(*m, "main", &ctx);
            const int64_t want = 42 * 10000 + 10 * 1000 + (50 + 49 * 50 / 2);
            char b[160];
            std::snprintf(b, sizeof b, "[S12] gc_env lambda reassign + collect == %lld (got %lld)",
                          (long long)want, (long long)r);
            ck(r == want, b);
            ext_gc::gc_detach_context(&ctx);
            ext_gc::gc_reset();
        }
    }
}

// ─── round-2 fix probes (interp group) ───
static ThinFramePlan::ParamSpill r2_param(const char* name, const Type* ty, int32_t off,
                                          int32_t word0, int32_t nwords) {
    ThinFramePlan::ParamSpill ps;
    ps.name = name; ps.ty = ty; ps.off = off; ps.word0 = word0; ps.nwords = nwords;
    return ps;
}
static ThinInstr r2_load_frame(VReg dst, const Type* ty, int32_t off) {
    ThinInstr ld; ld.op = ThinOp::LoadFrame; ld.dst = dst;
    ld.meta.frame_off = off; ld.meta.type = ty; ld.meta.width = 8;
    return ld;
}
static int64_t r2_run(ThinFunction& f, const CodeGenCtx& c, const int64_t* args, size_t n,
                      context_t& ctx, bool& tr) {
    InterpDispatch d{&f};
    tr = false;
    reset_ctx(ctx);
    return interpret_thin_i64_safe(f, d, c, &ctx, args, n, &tr);
}

static void run_round2_probes() {
    std::printf("\n=== round-2 fix probes (interp group) ===\n\n");

    // ── R1. TC5 / F32: an opaque handle type (prim I64 + struct_name) is a ──
    //     one-word scalar, never a by-value struct. Before, a param typed as
    //     a handle whose name matched a registered layout took the struct
    //     convention: its (script-chosen) word was dereferenced as a pointer
    //     and value_bytes(layout) bytes were memcpy'd from it into the frame
    //     (an arbitrary host read; a non-pointer handle crashed the host).
    //     Hand-built IR, as a loaded .em module can carry it.
    {
        static StructLayoutTable lay;
        lay.clear();
        StructLayout sl; sl.size = 16; lay["Pair"] = sl;
        static Type hty = make_prim(Prim::I64);
        hty.struct_name = "Pair";
        ThinFunction f; f.name = "handle_param"; f.ret_type = &type_i64();
        f.frame.frame_size = 32;
        f.frame.params.push_back(r2_param("h", &hty, -24, 0, 1));
        f.frame.params.push_back(r2_param("b", &type_i64(), -8, 1, 1));
        ThinBlock blk;
        blk.instrs.push_back(r2_load_frame(1, &type_i64(), -24));  // h's own slot
        blk.term.kind = TermKind::Return; blk.term.ret = 1;
        f.blocks.push_back(blk);
        CodeGenCtx c; c.structs = &lay;
        static int64_t secret[2] = {777, 888};
        int64_t args[2] = {int64_t(intptr_t(secret)), 42};
        context_t ctx; bool tr = false;
        int64_t r = r2_run(f, c, args, 2, ctx, tr);
        char b[200];
        std::snprintf(b, sizeof b,
                      "[R1] handle-typed param (prim I64, struct_name of a layout) is stored as "
                      "its own word (got %lld, 777 = deref'd as a struct pointer, trapped=%d)",
                      (long long)r, int(tr));
        ck(!tr && r == args[0], b);
        // The by-value form (prim Void) of the same name still takes the
        // struct convention (positive control).
        static Type sty; sty = Type{}; sty.struct_name = "Pair";
        ThinFunction g = f; g.name = "struct_param";
        g.frame.params[0].ty = &sty;
        r = r2_run(g, c, args, 2, ctx, tr);
        std::snprintf(b, sizeof b, "[R1] by-value struct param (prim Void) still copies the bytes "
                      "(got %lld, want 777)", (long long)r);
        ck(!tr && r == 777, b);
        // A by-value struct param whose slot does not fit the frame (16-byte
        // layout at off -8 of a 16-byte frame) is malformed IR: it used to
        // memcpy 8 bytes past the frame buffer (heap overflow); now it traps.
        ThinFunction h = g; h.name = "struct_param_oob";
        h.frame.frame_size = 16;
        h.frame.params[0].off = -8;
        h.frame.params[1].off = -16;
        h.blocks[0].instrs[0] = r2_load_frame(1, &type_i64(), -16);
        (void)r2_run(h, c, args, 2, ctx, tr);
        ck_trap(tr, ctx, TrapReason::IllegalInstruction,
                "[R1] a by-value struct param slot past the frame end traps (no heap overflow)");
    }

    // ── R2. RC40(2) / K2: a StoreGlobal with NO meta.type whose source is a ──
    //     slice / lambda pair is ambiguous (top-level slice globals are base-
    //     relative, embedded words absolute). Fail closed like ARM64 (compile
    //     error) instead of silently storing it absolute.
    {
        static int64_t gblock[4];
        for (auto& w : gblock) w = 0;
        static Type u8s = make_slice(std::make_shared<Type>(make_prim(Prim::U8)));
        for (int lam = 0; lam < 2; ++lam) {
            static Type lty; lty = make_prim(Prim::I64); lty.is_lambda = true;
            const Type* pty = lam ? &lty : &u8s;
            ThinFunction f; f.name = "untyped_pair_store"; f.ret_type = &type_i64();
            f.frame.frame_size = 32;
            f.frame.params.push_back(r2_param("s", pty, -16, 0, 2));
            ThinBlock blk;
            blk.instrs.push_back(r2_load_frame(1, pty, -16));
            ThinInstr sg; sg.op = ThinOp::StoreGlobal; sg.src1 = 1;
            sg.meta.base_kind = AbsFixup::GlobalsBase; sg.meta.addend = 0;
            sg.meta.type = nullptr; sg.meta.width = 8;
            blk.instrs.push_back(sg);
            ThinInstr c0; c0.op = ThinOp::ConstInt; c0.dst = 3; c0.imm.i = 5;
            c0.meta.type = &type_i64(); c0.meta.width = 8;
            blk.instrs.push_back(c0);
            blk.term.kind = TermKind::Return; blk.term.ret = 3;
            f.blocks.push_back(blk);
            CodeGenCtx c; c.globals_base = int64_t(intptr_t(&gblock[0]));
            static uint8_t bytes[4] = {1, 2, 3, 4};
            int64_t args[2] = {int64_t(intptr_t(bytes)), 4};
            context_t ctx; bool tr = false;
            (void)r2_run(f, c, args, 2, ctx, tr);
            ck_trap(tr, ctx, TrapReason::IllegalInstruction,
                    lam ? "[R2] untyped StoreGlobal of a lambda pair traps"
                        : "[R2] untyped StoreGlobal of a slice pair traps (was stored absolute)");
            ck(gblock[0] == 0 && gblock[1] == 0, "[R2] ... and writes nothing to the globals");
        }
    }

    // ── R3. RC40(3) / F21: parameters are NOT pre-seeded as VRegs 1..N. ──
    //     Lowered IR reads a parameter with a LoadFrame of its slot; a use of
    //     an undefined VReg whose number matches a parameter word (a pass /
    //     lowering bug) used to read the script-chosen argument, and a pair
    //     read of it forged a {ptr, len} from two scalar parameters. It now
    //     fails closed (IllegalInstruction), as the ARM64 emitter does.
    {
        auto mk2 = [](const char* name) {
            ThinFunction f; f.name = name; f.ret_type = &type_i64();
            f.frame.frame_size = 32;
            f.frame.params.push_back(r2_param("a", &type_i64(), -16, 0, 1));
            f.frame.params.push_back(r2_param("b", &type_i64(), -8, 1, 1));
            return f;
        };
        CodeGenCtx c;
        int64_t args[2] = {0x1000, 4096};
        context_t ctx; bool tr = false;
        {
            ThinFunction f = mk2("seed_add");
            ThinBlock blk;
            ThinInstr add; add.op = ThinOp::Add; add.dst = 3; add.src1 = 1; add.src2 = 2;
            add.meta.type = &type_i64(); add.meta.width = 8;
            blk.instrs.push_back(add);
            blk.term.kind = TermKind::Return; blk.term.ret = 3;
            f.blocks.push_back(blk);
            int64_t r = r2_run(f, c, args, 2, ctx, tr);
            char b[160];
            std::snprintf(b, sizeof b, "[R3] a use of v1/v2 (param numbers) without a def traps "
                          "(got %lld, trapped=%d)", (long long)r, int(tr));
            ck(tr && ctx.last_trap == TrapReason::IllegalInstruction, b);
        }
        {
            static Type i64s = make_slice(std::make_shared<Type>(make_prim(Prim::I64)));
            ThinFunction f = mk2("seed_forge");
            ThinBlock blk;
            ThinInstr mv; mv.op = ThinOp::Move; mv.dst = 4; mv.src1 = 1;
            mv.meta.type = &i64s; mv.meta.width = 8;
            blk.instrs.push_back(mv);
            blk.term.kind = TermKind::Return; blk.term.ret = 5;   // the forged len word
            f.blocks.push_back(blk);
            int64_t r = r2_run(f, c, args, 2, ctx, tr);
            char b[160];
            std::snprintf(b, sizeof b, "[R3] a slice read of v1 does not forge {a, b} "
                          "(got %lld, 4096 = forged len, trapped=%d)", (long long)r, int(tr));
            ck(tr && ctx.last_trap == TrapReason::IllegalInstruction, b);
        }
        {
            // positive control: the lowering's form (LoadFrame of the slots)
            ThinFunction f = mk2("param_loadframe");
            ThinBlock blk;
            blk.instrs.push_back(r2_load_frame(7, &type_i64(), -16));
            blk.instrs.push_back(r2_load_frame(8, &type_i64(), -8));
            ThinInstr add; add.op = ThinOp::Add; add.dst = 9; add.src1 = 7; add.src2 = 8;
            add.meta.type = &type_i64(); add.meta.width = 8;
            blk.instrs.push_back(add);
            blk.term.kind = TermKind::Return; blk.term.ret = 9;
            f.blocks.push_back(blk);
            int64_t r = r2_run(f, c, args, 2, ctx, tr);
            ck(!tr && r == 0x1000 + 4096, "[R3] parameters read through LoadFrame (lowered form) still work");
        }
    }

    // ── R4. TC22 / F105: out-of-range local-array load / store and slice ──
    //     index with a RUNTIME index (a parameter) trap BoundsCheck, both
    //     bounds (negative, == len, huge), with in-range controls.
    {
        const char* src =
            "fn ld(i: i64) -> i64 { let a: i64[4] = [1, 2, 3, 4]; return a[i]; }\n"
            "fn st(i: i64) -> i64 { let mut a: i64[4] = [1, 2, 3, 4]; a[i] = 9; return a[0] + a[1] + a[2] + a[3]; }\n"
            "fn sl(i: i64) -> i64 { let a: i64[4] = [1, 2, 3, 4]; let s: i64[] = a[..]; return s[i]; }\n"
            "fn sls(i: i64) -> i64 { let mut a: i64[4] = [1, 2, 3, 4]; let s: i64[] = a[..]; s[i] = 9; return a[0] + a[1] + a[2] + a[3]; }\n"
            "fn ld_in() -> i64 { return ld(3); }\n"
            "fn st_in() -> i64 { return st(2); }\n"
            "fn sl_in() -> i64 { return sl(1); }\n"
            "fn sls_in() -> i64 { return sls(0); }\n"
            "fn ld_hi() -> i64 { return ld(4); }\n"
            "fn ld_neg() -> i64 { return ld(0 - 1); }\n"
            "fn st_hi() -> i64 { return st(4); }\n"
            "fn st_neg() -> i64 { return st(0 - 1); }\n"
            "fn sl_hi() -> i64 { return sl(4); }\n"
            "fn sl_huge() -> i64 { return sl(1099511627776); }\n"
            "fn sls_hi() -> i64 { return sls(4); }\n"
            "fn sls_neg() -> i64 { return sls(0 - 4); }\n"
            "fn main() -> i64 { return 0; }\n";
        auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/64);
        ck(m.get() != nullptr, "[R4] bounds probes: compile (safety ON)");
        if (m) {
            struct InCase { const char* fn; int64_t want; };
            for (const InCase& ic : {InCase{"ld_in", 4}, InCase{"st_in", 16},
                                     InCase{"sl_in", 2}, InCase{"sls_in", 18}}) {
                context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
                bool trapped = false;
                int64_t r = call0_safe(*m, ic.fn, &ctx, &trapped);
                char b[160];
                std::snprintf(b, sizeof b, "[R4] in-range %s == %lld (got %lld, trapped=%d)",
                              ic.fn, (long long)ic.want, (long long)r, int(trapped));
                ck(!trapped && r == ic.want, b);
            }
            for (const char* fn : {"ld_hi", "ld_neg", "st_hi", "st_neg", "sl_hi", "sl_huge",
                                   "sls_hi", "sls_neg"}) {
                context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
                ctx.last_trap = TrapReason::None;
                bool trapped = false;
                (void)call0_safe(*m, fn, &ctx, &trapped);
                char b[160];
                std::snprintf(b, sizeof b, "[R4] %s: runtime-index out of range traps BoundsCheck", fn);
                ck_trap(trapped, ctx, TrapReason::BoundsCheck, b);
            }
        }
    }
}

// ─── trap source location (docs/planning/plan_RETRO_CONSOLE.md 2.17) ───
// interp_last_trap_loc() reports the source line of the instruction that raised the last trap: the
// trapping line itself, and the CALLEE's line when the trap is raised two script calls deep.
static void run_trap_loc_probes() {
    std::printf("\n=== trap source location probes ===\n\n");
    const char* src =
        "fn ld(i: i64) -> i64 {\n"              // 1
        "    let a: i64[4] = [1, 2, 3, 4];\n"   // 2
        "    return a[i];\n"                    // 3  <- the bounds trap
        "}\n"                                   // 4
        "fn mid(i: i64) -> i64 {\n"             // 5
        "    let x: i64 = i;\n"                 // 6
        "    return ld(x);\n"                   // 7
        "}\n"                                   // 8
        "fn direct() -> i64 {\n"                // 9
        "    let a: i64[4] = [1, 2, 3, 4];\n"   // 10
        "    let k: i64 = 7;\n"                 // 11
        "    return a[k];\n"                    // 12 <- the bounds trap
        "}\n"                                   // 13
        "fn deep() -> i64 {\n"                  // 14
        "    return mid(9);\n"                  // 15
        "}\n"                                   // 16
        "fn ok() -> i64 { return mid(2); }\n"   // 17
        "fn main() -> i64 { return 0; }\n";
    auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/64);
    ck(m.get() != nullptr, "[TL] trap-location probes: compile (safety ON)");
    if (!m) return;
    {
        context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
        ctx.last_trap = TrapReason::None;
        bool trapped = false;
        (void)call0_safe(*m, "direct", &ctx, &trapped);
        Loc l = interp_last_trap_loc();
        char b[160];
        std::snprintf(b, sizeof b, "[TL] bounds trap on line 12 reports that line (got %u:%u)", l.line, l.col);
        ck(trapped && ctx.last_trap == TrapReason::BoundsCheck && l.line == 12 && l.col > 0, b);
    }
    {
        context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
        ctx.last_trap = TrapReason::None;
        bool trapped = false;
        (void)call0_safe(*m, "deep", &ctx, &trapped);
        Loc l = interp_last_trap_loc();
        char b[160];
        std::snprintf(b, sizeof b, "[TL] the same trap two script calls deep reports the callee's line 3 (got %u:%u)", l.line, l.col);
        ck(trapped && ctx.last_trap == TrapReason::BoundsCheck && l.line == 3, b);
    }
    {
        context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
        bool trapped = false;
        int64_t r = call0_safe(*m, "ok", &ctx, &trapped);
        Loc l = interp_last_trap_loc();
        ck(!trapped && r == 3 && l.line == 0 && l.col == 0,
           "[TL] an in-range call does not trap and resets interp_last_trap_loc");
    }
}


// ─── GA-DIAG-04: context_t::last_trap_loc (debug builds only) ───
// With CodeGenCtx::debug_trap_locs the interpreter fills the same TrapLocation the JIT capture
// builds: the trapping function and line:col, the bounds-check operands and the calling frames.
// Without the flag nothing is filled while interp_last_trap_loc() keeps working.
static void run_trap_location_report_probes() {
    std::printf("\n=== GA-DIAG-04 trap location report probes ===\n\n");
    const char* src =
        "fn ld(i: i64) -> i64 {\n"             // 1
        "    let a: i64[4] = [1, 2, 3, 4];\n"  // 2
        "    return a[i];\n"                   // 3  <- the bounds trap
        "}\n"                                  // 4
        "fn mid(i: i64) -> i64 {\n"            // 5
        "    let x: i64 = ld(i);\n"            // 6  <- caller 1
        "    return x + 1;\n"                  // 7
        "}\n"                                  // 8
        "fn top() -> i64 {\n"                  // 9
        "    let y: i64 = mid(5);\n"           // 10 <- caller 2
        "    return y + 1;\n"                  // 11
        "}\n"                                  // 12
        "fn main() -> i64 { return 0; }\n";
    auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/64);
    ck(m.get() != nullptr, "[TR] trap-location report: compile");
    if (!m) return;
    {
        m->ctx.debug_trap_locs = true;
        auto sm = std::make_shared<SourceMap>();
        sm->files.push_back("t.ember");
        m->ctx.debug_source_map = sm;
        context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
        bool trapped = false;
        (void)call0_safe(*m, "top", &ctx, &trapped);
        const TrapLocation& L = ctx.last_trap_loc;
        ck(trapped && L.known, "[TR] debug: trapped with a known location");
        ck(L.site.fn == "ld" && L.site.file == "t.ember" && L.site.line == 3 && L.site.col > 0,
           "[TR] debug: site is t.ember:3 in ld");
        ck(L.operand_count == 2 && L.operands[0] == 5 && L.operands[1] == 4,
           "[TR] debug: bounds operands are {index 5, length 4}");
        ck(L.callers.size() == 2 && !L.callers_truncated &&
           L.callers[0].fn == "mid" && L.callers[0].line == 6 &&
           L.callers[1].fn == "top" && L.callers[1].line == 10,
           "[TR] debug: callers are mid:6 then top:10 (innermost first)");
        const std::string msg = format_trap_message(ctx.last_error, ctx.last_trap, L);
        ck(msg.rfind("t.ember:3:", 0) == 0 && msg.find(" in ld: ") != std::string::npos &&
           msg.find("[index 5, length 4]") != std::string::npos,
           "[TR] debug: formatted message names t.ember:3:C in ld with the operands");
        ctx.reset_for_call();
        ck(!ctx.last_trap_loc.known, "[TR] reset_for_call clears last_trap_loc");
    }
    {
        m->ctx.debug_trap_locs = false;
        m->ctx.debug_source_map = nullptr;
        context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
        bool trapped = false;
        (void)call0_safe(*m, "top", &ctx, &trapped);
        Loc l = interp_last_trap_loc();
        ck(trapped && !ctx.last_trap_loc.known && l.line == 3,
           "[TR] release: last_trap_loc stays unknown while interp_last_trap_loc() still reports line 3");
    }
}

// ─── round-3 probes (runtime group) ───
// The first CallScript / CallNative instruction of a lowered function, or null.
static ThinInstr* r3_find_call(ThinFunction& f, ThinOp op) {
    for (auto& blk : f.blocks)
        for (auto& in : blk.instrs)
            if (in.op == op) return &in;
    return nullptr;
}

static void run_round3_probes() {
    std::printf("\n=== round-3 probes (runtime group) ===\n\n");

    // ── T1-T3. RV22 (RC40 / TC5 hardening): the three fail-closed paths of ──
    //     the call marshalling that guard the interpreter's frame buffer and
    //     word array against malformed (e.g. loaded .em) IR. Each probe lowers
    //     a real program, checks the unmodified call (positive control), then
    //     corrupts ONE field of the call instruction the way a malformed
    //     module could and expects IllegalInstruction BEFORE anything is
    //     written or read out of bounds.
    {
        const char* src =
            "struct P { a: i64; b: i64; }\n"
            "fn mk(x: i64) -> P { return P { a: x, b: x + 1 }; }\n"
            "fn take(p: P) -> i64 { return p.a * 10 + p.b; }\n"
            "fn ret_main() -> i64 { let p: P = mk(5); return p.a + p.b; }\n"
            "fn arg_main() -> i64 { let p: P = P { a: 3, b: 4 }; return take(p); }\n"
            "fn nat_main() -> i64 { return addmul(2, 3); }\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[T0] RV22 probes: compile");
        if (m) {
            auto run = [&](const char* fn, bool& tr, context_t& ctx) {
                reset_ctx(ctx);
                return call0_safe(*m, fn, &ctx, &tr);
            };
            context_t ctx; bool tr = false; char b[200];
            // positive controls (unmodified IR)
            int64_t r = run("ret_main", tr, ctx);
            std::snprintf(b, sizeof b, "[T0] struct-return call control == 11 (got %lld, trapped=%d)",
                          (long long)r, int(tr));
            ck(!tr && r == 11, b);
            r = run("arg_main", tr, ctx);
            std::snprintf(b, sizeof b, "[T0] struct-arg call control == 34 (got %lld, trapped=%d)",
                          (long long)r, int(tr));
            ck(!tr && r == 34, b);
            r = run("nat_main", tr, ctx);
            std::snprintf(b, sizeof b, "[T0] native addmul(2,3) control == 9 (got %lld, trapped=%d)",
                          (long long)r, int(tr));
            ck(!tr && r == 9, b);

            // T1: struct-return destination slot (args[0] == 0, frame slot in
            // arg_frame_offs[0]) moved to 8 bytes below the frame end: the
            // callee would write the 16-byte P 8 bytes past the frame buffer.
            {
                ThinFunction& f = *const_cast<ThinFunction*>(m->dispatch[size_t(slot_of(*m, "ret_main"))]);
                ThinInstr* call = r3_find_call(f, ThinOp::CallScript);
                const bool shape = call && !call->args.empty() && call->args[0] == 0 &&
                                   !call->arg_frame_offs.empty() && call->arg_frame_offs[0] != -1;
                ck(shape, "[T1] ret_main lowers to a CallScript with a frame-slot struct-return dest");
                if (shape) {
                    const int32_t saved = call->arg_frame_offs[0];
                    call->arg_frame_offs[0] = -8;
                    (void)run("ret_main", tr, ctx);
                    ck_trap(tr, ctx, TrapReason::IllegalInstruction,
                            "[T1] a struct-return dest slot past the frame end traps (no callee write)");
                    call->arg_frame_offs[0] = saved;
                }
            }
            // T2: by-value struct argument (args[i] == 0, frame slot in
            // arg_frame_offs[i]) moved to 8 bytes below the frame end: the
            // callee would copy 16 bytes from it (8 past the frame buffer).
            {
                ThinFunction& f = *const_cast<ThinFunction*>(m->dispatch[size_t(slot_of(*m, "arg_main"))]);
                ThinInstr* call = r3_find_call(f, ThinOp::CallScript);
                size_t ai = SIZE_MAX;
                if (call)
                    for (size_t i = 0; i < call->args.size(); ++i)
                        if (call->args[i] == 0 && i < call->arg_frame_offs.size() &&
                            call->arg_frame_offs[i] != -1) { ai = i; break; }
                ck(ai != SIZE_MAX, "[T2] arg_main lowers to a CallScript with a frame-slot struct argument");
                if (ai != SIZE_MAX) {
                    const int32_t saved = call->arg_frame_offs[ai];
                    call->arg_frame_offs[ai] = -8;
                    (void)run("arg_main", tr, ctx);
                    ck_trap(tr, ctx, TrapReason::IllegalInstruction,
                            "[T2] a struct argument slot past the frame end traps (no over-read)");
                    call->arg_frame_offs[ai] = saved;
                }
            }
            // T3: a CallNative of the 2-parameter native addmul that carries
            // only ONE argument VReg: building the native's arguments must not
            // read past the marshalled word array.
            {
                ThinFunction& f = *const_cast<ThinFunction*>(m->dispatch[size_t(slot_of(*m, "nat_main"))]);
                ThinInstr* call = r3_find_call(f, ThinOp::CallNative);
                const bool shape = call && call->meta.native_name == "addmul" && call->args.size() == 2;
                ck(shape, "[T3] nat_main lowers to a 2-argument CallNative of addmul");
                if (shape) {
                    const ThinInstr saved = *call;
                    call->args.pop_back();
                    if (call->arg_types.size() > 1) call->arg_types.pop_back();
                    if (call->arg_frame_offs.size() > 1) call->arg_frame_offs.pop_back();
                    f.invalidate_interp_side();   // (an edit in place that keeps the number of instructions: the function may have run before)
                    (void)run("nat_main", tr, ctx);
                    ck_trap(tr, ctx, TrapReason::IllegalInstruction,
                            "[T3] a CallNative with too few argument words traps (no word-array over-read)");
                    *call = saved;
                    f.invalidate_interp_side();
                }
            }
            r = run("ret_main", tr, ctx);
            ck(!tr && r == 11, "[T0] restored IR runs again (ret_main == 11)");
        }
    }

    // ── T4. RC58 / RV23: a native that charges work to the budget (ext_gc ──
    //     collection metering) can exhaust it. The interpreter now traps
    //     BudgetExceeded right after such a native returns instead of
    //     running the straight-line code after it until the next entry /
    //     back-edge check. With budget checks OFF it never traps (control),
    //     and a native that leaves the budget alone does not trap either.
    {
        const char* src =
            "fn bm() -> i64 { let a: i64 = burn(); let b: i64 = dbl(a); let c: i64 = dbl(b); return c + 57; }\n";
        for (int safety = 0; safety < 2; ++safety) {
            auto m = compile(src, /*gc_env=*/false, /*safety=*/safety != 0, /*max_depth=*/64);
            ck(m.get() != nullptr, safety ? "[T4] budget probe: compile (safety ON)"
                                          : "[T4] budget probe: compile (safety OFF)");
            if (!m) continue;
            for (int burn = 0; burn < 2; ++burn) {
                context_t ctx; ctx.budget_remaining = 1'000'000; ctx.max_call_depth = 64;
                reset_ctx(ctx);
                g_burn_ctx = burn ? &ctx : nullptr;
                bool tr = false;
                int64_t r = call0_safe(*m, "bm", &ctx, &tr);
                g_burn_ctx = nullptr;
                char b[220];
                if (safety && burn) {
                    std::snprintf(b, sizeof b, "[T4] a native that exhausts the budget traps "
                                  "BudgetExceeded on return (got %lld)", (long long)r);
                    ck_trap(tr, ctx, TrapReason::BudgetExceeded, b);
                } else {
                    std::snprintf(b, sizeof b, "[T4] safety=%d burn=%d: no trap, bm() == 77 "
                                  "(got %lld, trapped=%d)", safety, burn, (long long)r, int(tr));
                    ck(!tr && r == 77, b);
                }
            }
        }
    }
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("=== WASM W0: ThinIR interpreter end-to-end (native validation) ===\n\n");

    // ── 1. arithmetic + params (a*3 + b - 7), 2-arg direct call ──
    {
        const char* src =
            "fn f(a: i64, b: i64) -> i64 { return a * 3 + b - 7; }\n"
            "fn main() -> i64 { return f(10, 20); }\n";  // 43
        auto m = compile(src);
        ck(m.get() != nullptr, "[1] arithmetic+params: compiles");
        if (m) {
            int64_t r0 = call0(*m, "main");
            int64_t r1 = call2(*m, "f", 10, 20);
            int64_t r2 = call2(*m, "f", -4, 100);  // 81
            char b[128];
            std::snprintf(b, sizeof b, "[1] main() == 43 (got %lld)", (long long)r0);
            ck(r0 == 43, b);
            std::snprintf(b, sizeof b, "[1] f(10,20) == 43 (got %lld)", (long long)r1);
            ck(r1 == 43, b);
            std::snprintf(b, sizeof b, "[1] f(-4,100) == 81 (got %lld)", (long long)r2);
            ck(r2 == 81, b);
        }
    }

    // ── 2. while-loop — sum 0..n-1 ──
    {
        const char* src =
            "fn sum(n: i64) -> i64 {\n"
            "    let mut s: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < n) { s = s + i; i = i + 1; }\n"
            "    return s;\n"
            "}\n"
            "fn main() -> i64 { return sum(100); }\n";  // 4950
        auto m = compile(src);
        ck(m.get() != nullptr, "[2] while-loop: compiles");
        if (m) {
            int64_t r0 = call0(*m, "main");
            int64_t r1 = call1(*m, "sum", 10);   // 45
            int64_t r2 = call1(*m, "sum", 0);    // 0
            char b[128];
            std::snprintf(b, sizeof b, "[2] sum(100) == 4950 (got %lld)", (long long)r0);
            ck(r0 == 4950, b);
            std::snprintf(b, sizeof b, "[2] sum(10) == 45 (got %lld)", (long long)r1);
            ck(r1 == 45, b);
            std::snprintf(b, sizeof b, "[2] sum(0) == 0 (got %lld)", (long long)r2);
            ck(r2 == 0, b);
        }
    }

    // ── 3. for-loop + sum of squares ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let mut s: i64 = 0;\n"
            "    for (let mut i: i64 = 0; i < 100; i = i + 1) { s = s + i * i; }\n"
            "    return s;\n"
            "}\n";  // 328350
        auto m = compile(src);
        ck(m.get() != nullptr, "[3] for-loop sum-of-squares: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[3] sum i^2 (0..99) == 328350 (got %lld)", (long long)r);
            ck(r == 328350, b);
        }
    }

    // ── 4. recursion (fib) — CallScript through the dispatch table ──
    {
        const char* src =
            "fn fib(n: i64) -> i64 { if (n <= 1) { return n; } return fib(n - 1) + fib(n - 2); }\n"
            "fn main() -> i64 { return fib(20); }\n";  // 6765
        auto m = compile(src);
        ck(m.get() != nullptr, "[4] recursion fib: compiles");
        if (m) {
            int64_t r0 = call0(*m, "main");
            int64_t r1 = call1(*m, "fib", 10);  // 55
            char b[128];
            std::snprintf(b, sizeof b, "[4] fib(20) == 6765 (got %lld)", (long long)r0);
            ck(r0 == 6765, b);
            std::snprintf(b, sizeof b, "[4] fib(10) == 55 (got %lld)", (long long)r1);
            ck(r1 == 55, b);
        }
    }

    // ── 5. native scalar call (dbl: i64(i64)) ──
    {
        const char* src =
            "fn g(x: i64) -> i64 { return dbl(x); }\n"
            "fn main() -> i64 { return g(21); }\n";  // 42
        auto m = compile(src);
        ck(m.get() != nullptr, "[5] native call dbl: compiles");
        if (m) {
            int64_t r0 = call0(*m, "main");
            int64_t r1 = call1(*m, "g", -5);  // -10
            char b[128];
            std::snprintf(b, sizeof b, "[5] g(21) == 42 (got %lld)", (long long)r0);
            ck(r0 == 42, b);
            std::snprintf(b, sizeof b, "[5] g(-5) == -10 (got %lld)", (long long)r1);
            ck(r1 == -10, b);
        }
    }

    // ── 6. native call with 2 args (addmul) ──
    {
        const char* src =
            "fn h(a: i64, b: i64) -> i64 { return addmul(a, b) + 1; }\n"
            "fn main() -> i64 { return h(10, 20); }\n";  // 51
        auto m = compile(src);
        ck(m.get() != nullptr, "[6] native call addmul (2 args): compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[6] h(10,20) == 51 (got %lld)", (long long)r);
            ck(r == 51, b);
        }
    }

    // ── 7. comparisons + if/else (max) ──
    {
        const char* src =
            "fn max(a: i64, b: i64) -> i64 { if (a > b) { return a; } return b; }\n"
            "fn main() -> i64 { return max(7, 3) + max(3, 7); }\n";  // 14
        auto m = compile(src);
        ck(m.get() != nullptr, "[7] comparisons + if/else (max): compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[7] max(7,3)+max(3,7) == 14 (got %lld)", (long long)r);
            ck(r == 14, b);
        }
    }

    // ── 8. div/mod + bitwise + shifts ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let a: i64 = 7 / 2;      // 3\n"
            "    let b: i64 = 7 % 3;      // 1\n"
            "    let c: i64 = 1 << 8;     // 256\n"
            "    let d: i64 = 256 >> 2;   // 64\n"
            "    let e: i64 = 0x0F | 0xF0; // 255\n"
            "    let f: i64 = 0xFF & 0x0F; // 15\n"
            "    let g: i64 = 0xFF ^ 0x0F; // 240\n"
            "    return a + b + c + d + e + f + g;  // 834\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[8] div/mod/bitwise/shifts: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[8] int-op soup == 834 (got %lld)", (long long)r);
            ck(r == 834, b);
        }
    }

    // ── 9. neg / not / bitnot ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let a: i64 = -5;\n"
            "    let b: bool = !true;     // false\n"
            "    let c: i64 = ~0;          // -1\n"
            "    if (b) { return 1; }\n"
            "    return a + c;  // -6\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[9] neg/not/bitnot: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[9] (-5) + (~0) + !true-branch == -6 (got %lld)", (long long)r);
            ck(r == -6, b);
        }
    }

    // ── 10. f64 arithmetic (add/sub/mul/div) ──
    {
        const char* src =
            "fn fadd(a: f64, b: f64) -> f64 { return a + b; }\n"
            "fn fsub(a: f64, b: f64) -> f64 { return a - b; }\n"
            "fn fmul(a: f64, b: f64) -> f64 { return a * b; }\n"
            "fn fdiv(a: f64, b: f64) -> f64 { return a / b; }\n"
            "fn main() -> i64 {\n"
            "  if (fadd(1.5, 2.5) != 4.0) { return 0; }\n"
            "  if (fsub(10.0, 3.0) != 7.0) { return 0; }\n"
            "  if (fmul(3.0, 4.0) != 12.0) { return 0; }\n"
            "  if (fdiv(20.0, 8.0) != 2.5) { return 0; }\n"
            "  return 42;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[10] f64 arithmetic: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[10] f64 arithmetic == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
            double r0 = call2_f64(*m, "fadd", 1.5, 2.5);
            double r1 = call2_f64(*m, "fdiv", 20.0, 8.0);
            char b0[128], b1[128];
            std::snprintf(b0, sizeof b0, "[10] fadd(1.5,2.5)==4.0 (got %f)", r0);
            std::snprintf(b1, sizeof b1, "[10] fdiv(20,8)==2.5 (got %f)", r1);
            ck(r0 == 4.0, b0);
            ck(r1 == 2.5, b1);
        }
    }

    // ── 11. f32 arithmetic (add/mul) — the is_f32 path ──
    {
        const char* src =
            "fn f32add(a: f32, b: f32) -> f32 { return a + b; }\n"
            "fn f32mul(a: f32, b: f32) -> f32 { return a * b; }\n"
            "fn main() -> i64 {\n"
            "  if (f32add(1.25f, 2.5f) != 3.75f) { return 0; }\n"
            "  if (f32mul(3.0f, 4.0f) != 12.0f) { return 0; }\n"
            "  return 42;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[11] f32 arithmetic: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[11] f32 arithmetic == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
            float r0 = call2_f32(*m, "f32add", 1.25f, 2.5f);
            char b0[128];
            std::snprintf(b0, sizeof b0, "[11] f32add(1.25,2.5)==3.75 (got %f)", r0);
            ck(r0 == 3.75f, b0);
        }
    }

    // ── 12. float compare — all six predicates + NaN ──
    {
        const char* src =
            "fn flt(a: f64, b: f64) -> bool { return a < b; }\n"
            "fn fle(a: f64, b: f64) -> bool { return a <= b; }\n"
            "fn fgt(a: f64, b: f64) -> bool { return a > b; }\n"
            "fn fge(a: f64, b: f64) -> bool { return a >= b; }\n"
            "fn feq(a: f64, b: f64) -> bool { return a == b; }\n"
            "fn fne(a: f64, b: f64) -> bool { return a != b; }\n"
            "fn main() -> i64 {\n"
            "  if (!(1.0 < 2.0)) { return 1; }\n"
            "  if (2.0 < 1.0) { return 2; }\n"
            "  if (!(2.0 <= 2.0)) { return 3; }\n"
            "  if (!(2.0 > 1.0)) { return 4; }\n"
            "  if (!(2.0 >= 2.0)) { return 5; }\n"
            "  if (!(3.0 == 3.0)) { return 6; }\n"
            "  if (3.0 != 3.0) { return 7; }\n"
            "  if (!(3.0 != 4.0)) { return 8; }\n"
            "  return 42;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[12] float compare: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[12] float compare == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 12b. float compare on NaN (mi/ls false on unordered) ──
    {
        const char* src =
            "fn lt_nan(x: f64) -> bool { return x < 1.0; }\n"
            "fn le_nan(x: f64) -> bool { return x <= 1.0; }\n"
            "fn eq_nan(x: f64) -> bool { return x == 1.0; }\n"
            "fn ne_nan(x: f64) -> bool { return x != 1.0; }\n"
            "fn main() -> i64 {\n"
            "  let nan: f64 = 0.0 / 0.0;\n"
            "  if (lt_nan(nan)) { return 1; }\n"
            "  if (le_nan(nan)) { return 2; }\n"
            "  if (eq_nan(nan)) { return 3; }\n"
            "  if (!(ne_nan(nan))) { return 4; }\n"
            "  return 42;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[12b] float compare NaN/unordered: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[12b] float NaN compare == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 13. int<->float + f32<->f64 casts ──
    {
        const char* src =
            "fn i2f(x: i64) -> f64 { return x as f64; }\n"
            "fn f2i(x: f64) -> i64 { return x as i64; }\n"
            "fn f2d(x: f32) -> f64 { return x as f64; }\n"
            "fn d2f(x: f64) -> f32 { return x as f32; }\n"
            "fn main() -> i64 {\n"
            "  if (i2f(42) != 42.0) { return 1; }\n"
            "  if (i2f(-7) != -7.0) { return 2; }\n"
            "  if (f2i(3.9) != 3) { return 3; }\n"
            "  if (f2i(-3.9) != -3) { return 4; }\n"
            "  if (f2d(1.5f) != 1.5) { return 5; }\n"
            "  if (d2f(2.5) != 2.5f) { return 6; }\n"
            "  let neg: i64 = -9223372036854775807 - 1;\n"
            "  if ((neg as f64) as i64 != neg) { return 7; }\n"
            "  return 42;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[13] int<->float + f32<->f64 casts: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[13] casts == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
            double ri = call1_i64_f64(*m, "i2f", 42);
            int64_t rf = call1_f64_i64(*m, "f2i", 3.9);
            char bi[128], bf[128];
            std::snprintf(bi, sizeof bi, "[13] i2f(42)==42.0 (got %f)", ri);
            std::snprintf(bf, sizeof bf, "[13] f2i(3.9)==3 (got %lld)", (long long)rf);
            ck(ri == 42.0, bi);
            ck(rf == 3, bf);
        }
    }

    // ── 14. float native call (add_d: f64(f64,f64)) ──
    {
        const char* src =
            "fn g(a: f64, b: f64) -> f64 { return add_d(a, b); }\n"
            "fn main() -> i64 {\n"
            "  if (g(1.5, 2.5) != 4.0) { return 0; }\n"
            "  return 42;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[14] float native call add_d: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[14] g(1.5,2.5)==4.0 via add_d == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
            double r0 = call2_f64(*m, "g", 1.5, 2.5);
            char b0[128];
            std::snprintf(b0, sizeof b0, "[14] g(1.5,2.5)==4.0 (got %f)", r0);
            ck(r0 == 4.0, b0);
        }
    }

    // ── 15. float param + return (identity + square) ──
    {
        const char* src =
            "fn fid(x: f64) -> f64 { return x; }\n"
            "fn fsq(x: f64) -> f64 { return x * x; }\n"
            "fn main() -> i64 {\n"
            "  if (fid(3.14159) != 3.14159) { return 0; }\n"
            "  if (fsq(9.0) != 81.0) { return 0; }\n"
            "  return 42;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[15] float param + return: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[15] float param+return == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
            double r0 = call1_i64_f64(*m, "fid", 0) == 0.0 ? 0.0 : 0.0; // unused
            (void)r0;
            // call1_i64_f64 takes an i64; for fid (f64->f64) build args directly
            auto it = m->slots.find("fid");
            if (it != m->slots.end()) {
                double a = 3.14159; int64_t arg; uint64_t bi; std::memcpy(&bi, &a, 8); arg = int64_t(bi);
                double rr = interpret_thin_f64(*m->dispatch[it->second], m->dispatch, m->ctx, nullptr, &arg, 1);
                char bb[128];
                std::snprintf(bb, sizeof bb, "[15] fid(3.14159)==3.14159 (got %f)", rr);
                ck(rr == 3.14159, bb);
            }
        }
    }

    std::printf("\n=== slices / structs / strings / for-each / match ===\n\n");

    // ── 16. slice construction + index (fixed array -> slice) ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let a: i64[3];\n"
            "    a[0] = 10; a[1] = 20; a[2] = 30;\n"
            "    let s: i64[] = a[..];\n"
            "    return s[0] + s[1] + s[2];\n"  // 60
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[16] slice construction+index: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[16] slice sum == 60 (got %lld)", (long long)r);
            ck(r == 60, b);
        }
    }

    // ── 17. string literal length + index (ConstStringRef) ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let s: string = \"hello\";\n"
            "    if (string_length(s) != 5) { return 1; }\n"
            "    if (string_char_at(s, 0) != 104) { return 2; }\n"
            "    if (string_char_at(s, 4) != 111) { return 3; }\n"
            "    return 42;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[17] string literal (ConstStringRef): compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[17] string literal len+index == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 18. string literal with encryption (StringDecrypt) ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let s: string = \"world\";\n"
            "    if (string_length(s) != 5) { return 1; }\n"
            "    if (string_char_at(s, 0) != 119) { return 2; }\n"
            "    if (string_char_at(s, 4) != 100) { return 3; }\n"
            "    return 42;\n"
            "}\n";
        auto m = compile_enc(src);
        ck(m.get() != nullptr, "[18] string literal (StringDecrypt): compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[18] encrypted string len+index == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 18b. full string-native chain (mirrors valid_ir_string.ember) ──
    // string_from_slice + string_length + string_find + string_substr across
    // multiple literals + a handle stored in a `string` local. Expected 24
    // (12 + 5 + 7). Exercises the slice→handle→i64 paths the WASM runner hits.
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let a: i64 = string_length(\"hello world!\");\n"
            "    let b: i64 = string_length(\"ember\");\n"
            "    let h: string = \"testing\";\n"
            "    let c: i64 = string_length(h);\n"
            "    return a + b + c;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[18b] string-native chain (valid_ir_string): compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[18b] string-native chain == 24 (got %lld)", (long long)r);
            ck(r == 24, b);
        }
    }

    // ── 18c. string_find missing + positions (valid_string_find_*) ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let h: string = string_from_slice(\"abcabc\");\n"
            "    let p0: i64 = string_find(h, string_from_slice(\"abc\"));\n"
            "    let p1: i64 = string_find(h, string_from_slice(\"bca\"));\n"
            "    let p2: i64 = string_find(h, string_from_slice(\"cab\"));\n"
            "    let pn: i64 = string_find(h, string_from_slice(\"xyz\"));\n"
            "    if (p0 != 0) { return 0; }\n"
            "    if (p1 != 1) { return 0; }\n"
            "    if (p2 != 2) { return 0; }\n"
            "    if (pn != -1) { return 0; }\n"
            "    return 1;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[18c] string_find positions: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[18c] string_find positions == 1 (got %lld)", (long long)r);
            ck(r == 1, b);
        }
    }

    // ── 18d. string_substr negative len + start beyond length ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let h: string = string_from_slice(\"hello world\");\n"
            "    let s1: string = string_substr(h, 6, -1);\n"
            "    let l1: i64 = string_length(s1);\n"
            "    let s2: string = string_substr(h, 0, -1);\n"
            "    let l2: i64 = string_length(s2);\n"
            "    if (l1 != 5) { return 0; }\n"
            "    if (l2 != 11) { return 0; }\n"
            "    return 1;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[18d] string_substr neg-len: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[18d] string_substr neg-len == 1 (got %lld)", (long long)r);
            ck(r == 1, b);
        }
    }

    // ── 19. struct-by-value arg + field access ──
    {
        const char* src =
            "struct P { x: i64; y: i64; }\n"
            "fn add_xy(p: P) -> i64 { return p.x + p.y; }\n"
            "fn main() -> i64 {\n"
            "    let q: P = P{ x: 30, y: 12 };\n"
            "    return add_xy(q);\n"  // 42
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[19] struct-by-value arg + field: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[19] struct arg p.x+p.y == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 20. struct return by ptr (mk returns S, main assigns) ──
    {
        const char* src =
            "struct S { v: i64; }\n"
            "fn mk(x: i64) -> S { return S{ v: x }; }\n"
            "fn main() -> i64 {\n"
            "    let s: S = mk(42);\n"
            "    return s.v;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[20] struct return by ptr: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[20] mk(42).v == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 21. struct field access (FieldAddr) ──
    {
        const char* src =
            "struct P { x: i64; y: i64; }\n"
            "fn main() -> i64 {\n"
            "    let p: P = P{ x: 7, y: 35 };\n"
            "    return p.x + p.y;\n"  // 42
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[21] struct field access (FieldAddr): compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[21] p.x+p.y == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 22. match over a typed enum ──
    {
        const char* src =
            "enum Color : i32 { Red, Green, Blue }\n"
            "fn main() -> i64 {\n"
            "    let c: Color = Color::Green;\n"
            "    let mut r: i64 = 0;\n"
            "    match (c) {\n"
            "        Color::Red => { r = 10; },\n"
            "        Color::Green => { r = 20; },\n"
            "        Color::Blue => { r = 30; },\n"
            "        _ => { r = 99; }\n"
            "    }\n"
            "    return r;\n"  // 20
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[22] match over enum: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[22] match Green == 20 (got %lld)", (long long)r);
            ck(r == 20, b);
        }
    }

    // ── 23. for-each over a slice (sum elements) ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let a: i64[3];\n"
            "    a[0] = 10; a[1] = 20; a[2] = 30;\n"
            "    let mut sum: i64 = 0;\n"
            "    for (x in a[..]) { sum = sum + x; }\n"
            "    return sum;\n"  // 60
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[23] for-each over slice: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[23] for-each slice sum == 60 (got %lld)", (long long)r);
            ck(r == 60, b);
        }
    }

    std::printf("\n=== safety-ON trap probes (budget / depth / throw) ===\n\n");

    // ── 24. budget-exceeded script TRAPS (BudgetExceeded) ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let mut s: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 1000000) { s = s + i; i = i + 1; }\n"
            "    return s;\n"
            "}\n";
        auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/64);
        ck(m.get() != nullptr, "[24] budget-exceeded: compiles (safety ON)");
        if (m) {
            context_t ctx; ctx.budget_remaining = 1000; ctx.max_call_depth = 64;
            ctx.last_trap = TrapReason::None;
            bool trapped = false;
            (void)call0_safe(*m, "main", &ctx, &trapped);
            ck(trapped, "[24] budget-exceeded: TRAPPED (did not return normally)");
            ck(ctx.last_trap == TrapReason::BudgetExceeded,
               "[24] budget-exceeded: last_trap == BudgetExceeded");
            std::printf("[INFO] [24] budget-exceeded: trapped=%d last_trap=%d\n",
                        (int)trapped, (int)ctx.last_trap);
        }
    }

    // ── 25. depth-exceeded recursive call TRAPS (StackOverflow) ──
    {
        const char* src =
            "fn rec(n: i64) -> i64 {\n"
            "    if (n <= 0) { return 1; }\n"
            "    return rec(n - 1) + rec(n - 2);\n"
            "}\n"
            "fn main() -> i64 { return rec(40); }\n";
        auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/4);
        ck(m.get() != nullptr, "[25] depth-exceeded: compiles (safety ON)");
        if (m) {
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 4;
            ctx.last_trap = TrapReason::None;
            bool trapped = false;
            (void)call0_safe(*m, "main", &ctx, &trapped);
            ck(trapped, "[25] depth-exceeded: TRAPPED (did not return normally)");
            ck(ctx.last_trap == TrapReason::StackOverflow,
               "[25] depth-exceeded: last_trap == StackOverflow");
            std::printf("[INFO] [25] depth-exceeded: trapped=%d last_trap=%d\n",
                        (int)trapped, (int)ctx.last_trap);
        }
    }

    // ── 26. throw-without-catch TRAPS (UnhandledThrow) ──
    {
        const char* src =
            "fn throw_uncaught() -> i64 { throw 123; }\n"
            "fn main() -> i64 { return throw_uncaught(); }\n";
        auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/64);
        ck(m.get() != nullptr, "[26] uncaught throw: compiles (safety ON)");
        if (m) {
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
            ctx.last_trap = TrapReason::None;
            bool trapped = false;
            (void)call0_safe(*m, "main", &ctx, &trapped);
            ck(trapped, "[26] uncaught throw: TRAPPED (did not return normally)");
            ck(ctx.last_trap == TrapReason::UnhandledThrow,
               "[26] uncaught throw: last_trap == UnhandledThrow");
            std::printf("[INFO] [26] uncaught throw: trapped=%d last_trap=%d\n",
                        (int)trapped, (int)ctx.last_trap);
        }
    }

    // ── 27. try/catch RECOVERS (in-language catch, pc-restore) ──
    {
        const char* src =
            "fn may_throw(x: i64) -> i64 { if (x > 0) { throw x; } return x + 1; }\n"
            "fn main() -> i64 {\n"
            "    let mut r: i64 = 0;\n"
            "    try { r = may_throw(5); } catch (e) { r = e + 100; }\n"
            "    return r;\n"  // 5 + 100 = 105
            "}\n";
        auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/64);
        ck(m.get() != nullptr, "[27] try/catch recover: compiles (safety ON)");
        if (m) {
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
            ctx.last_trap = TrapReason::None;
            bool trapped = false;
            int64_t r = call0_safe(*m, "main", &ctx, &trapped);
            char b[128];
            std::snprintf(b, sizeof b, "[27] try/catch recover == 105 (got %lld, trapped=%d)",
                          (long long)r, (int)trapped);
            ck(!trapped, "[27] try/catch recover: did NOT trap (catch handled it)");
            ck(r == 105, b);
        }
    }

    std::printf("\n=== lambdas + GC (gc_full-style) ===\n\n");

    // ── 28. lambda by-reference capture (GC env) ──
    //     Mirrors tests/lang/valid_gc_by_ref.ember. The interpreter must link
    //     GcFrameRecords so gc_collect during the run finds the env roots.
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let mut x: i64 = 10;\n"
            "    let f = fn[&x]() -> i64 { return x; };\n"
            "    x = 99;\n"
            "    return f();\n"  // 99
            "}\n";
        auto m = compile(src, /*gc_env=*/true, /*safety=*/false, /*max_depth=*/256);
        ck(m.get() != nullptr, "[28] lambda by-ref capture (GC env): compiles");
        if (m) {
            // GC setup: init + attach the context (the interpreter links frame records).
            ext_gc::gc_init();
            ext_gc::gc_reset();
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 256;
            gc::GcGlobalRoots global_roots;  // no lambda globals here
            ext_gc::gc_attach_context(&ctx, global_roots.empty() ? nullptr : &global_roots);
            int64_t r = call0(*m, "main", &ctx);
            char b[128];
            std::snprintf(b, sizeof b, "[28] lambda by-ref capture == 99 (got %lld)", (long long)r);
            ck(r == 99, b);
            ext_gc::gc_detach_context(&ctx);
            ext_gc::gc_reset();
        }
    }

    // ── 29. lambda by-ref capture write-through ──
    //     Mirrors tests/lang/valid_gc_by_ref_write.ember.
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let mut x: i64 = 10;\n"
            "    let mut y: i64 = 20;\n"
            "    let f = fn[&x, y]() -> i64 { x = x + 5; return x + y; };\n"
            "    let r = f();       // x -> 15, r = 15 + 20 = 35\n"
            "    return r + x;      // 35 + 15 = 50\n"
            "}\n";
        auto m = compile(src, /*gc_env=*/true, /*safety=*/false, /*max_depth=*/256);
        ck(m.get() != nullptr, "[29] lambda by-ref write-through (GC env): compiles");
        if (m) {
            ext_gc::gc_init();
            ext_gc::gc_reset();
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 256;
            gc::GcGlobalRoots global_roots;
            ext_gc::gc_attach_context(&ctx, global_roots.empty() ? nullptr : &global_roots);
            int64_t r = call0(*m, "main", &ctx);
            char b[128];
            std::snprintf(b, sizeof b, "[29] lambda by-ref write-through == 50 (got %lld)", (long long)r);
            ck(r == 50, b);
            ext_gc::gc_detach_context(&ctx);
            ext_gc::gc_reset();
        }
    }

    // ── 30. gc_new / gc_delete / gc_collect (heap stays bounded) ──
    //     Mirrors examples/gc_full_test.cpp's new/delete scenario. Allocates
    //     many objects, releases them, collects — gc_live stays low.
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 100) {\n"
            "        let p: i64 = gc_new(16);\n"
            "        gc_delete(p);\n"
            "        i = i + 1;\n"
            "    }\n"
            "    gc_collect();\n"
            "    return gc_live();\n"  // 0 (all deleted + collected)
            "}\n";
        auto m = compile(src, /*gc_env=*/true, /*safety=*/false, /*max_depth=*/256);
        ck(m.get() != nullptr, "[30] gc_new/gc_delete/gc_collect: compiles");
        if (m) {
            ext_gc::gc_init();
            ext_gc::gc_reset();
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 256;
            gc::GcGlobalRoots global_roots;
            ext_gc::gc_attach_context(&ctx, global_roots.empty() ? nullptr : &global_roots);
            int64_t r = call0(*m, "main", &ctx);
            char b[128];
            std::snprintf(b, sizeof b, "[30] gc_live after new/delete/collect == 0 (got %lld)", (long long)r);
            ck(r == 0, b);
            ext_gc::gc_detach_context(&ctx);
            ext_gc::gc_reset();
        }
    }

    std::printf("\n=== coroutines (STUB — design noted, deferred to a later phase) ===\n\n");

    // ── 31. coroutines: STUB. The interpreter does NOT implement full
    //     coroutine support in W0. The design (per the WASM audit): a
    //     coroutine = a paused interpreter frame {ThinFunction*, pc, frame
    //     copy, call_depth}; yield = save + return to the resumer; resume =
    //     re-enter interpret_thin at the saved pc. This is the standard
    //     interpreter cooperative-coroutine pattern (generators in Python/JS
    //     VMs). Full coroutine support is deferred to a later phase (W2+).
    //     The JIT's fiber/asm-context-switch path is impossible in WASM; the
    //     interpreter-native design IS feasible (~100-200 lines) but not
    //     built in W0. This probe just notes the deferral.
    {
        ck(true, "[31] coroutines: STUB (design noted; deferred to W2+ — no probe)");
        std::printf("[INFO] [31] coroutines: STUB — design = paused interpreter frame\n"
                    "      {ThinFunction*, pc, frame copy, call_depth}; yield = save +\n"
                    "      return; resume = re-enter. Full support deferred (W2+).\n");
    }

    std::printf("\n=== cross-module handles ===\n\n");

    // ── 32. cross-module direct call (CallCrossModule) ──
    //     Two modules: lib provides `double(x)`, main calls `lib::double(21)`.
    //     The interpreter dispatches via the cross_module_tables map.
    {
        // We can't easily run resolve_imports here (needs file I/O), so build
        // the cross-module call by hand: lower a single-module program + rewrite
        // the CallScript into a CallCrossModule to exercise the interpreter's
        // cross-module dispatch without the full import machinery.
        const char* src =
            "fn lib_double(x: i64) -> i64 { return x * 2; }\n"
            "fn main() -> i64 { return lib_double(21); }\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[32] cross-module: base compiles");
        if (m) {
            // Rewrite main's CallScript (slot=lib_double) into a CallCrossModule
            // (mod_id=0, slot=lib_double's slot) + provide cross_module_tables.
            // const_cast: the dispatch holds const ThinFunction* (the interpreter
            // never mutates the IR); this test-only rewrite needs write access.
            ThinFunction& main_thf = const_cast<ThinFunction&>(*m->dispatch[m->slots["main"]]);
            int lib_slot = m->slots["lib_double"];
            bool rewrote = false;
            for (auto& blk : main_thf.blocks) {
                for (auto& in : blk.instrs) {
                    if (in.op == ThinOp::CallScript && in.meta.slot == lib_slot) {
                        in.op = ThinOp::CallCrossModule;
                        in.meta.mod_id = 0;
                        in.meta.slot = lib_slot;
                        rewrote = true;
                        break;
                    }
                }
                if (rewrote) break;
            }
            ck(rewrote, "[32] cross-module: rewrote CallScript -> CallCrossModule");
            if (rewrote) {
                InterpCrossModuleTables cmt;
                cmt.push_back(&m->dispatch);  // mod_id 0 = this module's table
                int64_t r = interpret_thin_i64(*m->dispatch[m->slots["main"]],
                                               m->dispatch, m->ctx, nullptr, nullptr, 0,
                                               nullptr, &cmt);
                char b[128];
                std::snprintf(b, sizeof b, "[32] cross-module lib::double(21) == 42 (got %lld)",
                              (long long)r);
                ck(r == 42, b);
            }
        }
    }

    // ── 33. indirect call (CallIndirect + CallTargetGuard) — intra-module ──
    //     A fn handle (= slot index) validated by the allowlist + dispatched
    //     via the dispatch table. Mirrors emit_arm64's emit_indirect_call.
    {
        const char* src =
            "fn apply(f: fn(i64) -> i64, x: i64) -> i64 { return f(x); }\n"
            "fn inc(x: i64) -> i64 { return x + 1; }\n"
            "fn dbl(x: i64) -> i64 { return x + x; }\n"
            "fn main() -> i64 { return apply(&inc, 10) + apply(&dbl, 20); }\n";  // 11 + 40 = 51
        auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/64);
        ck(m.get() != nullptr, "[33] indirect call (fn handle): compiles (safety ON)");
        if (m) {
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
            ctx.last_trap = TrapReason::None;
            bool trapped = false;
            int64_t r = call0_safe(*m, "main", &ctx, &trapped);
            char b[128];
            std::snprintf(b, sizeof b, "[33] apply(&inc,10)+apply(&dbl,20) == 51 (got %lld, trapped=%d)",
                          (long long)r, (int)trapped);
            ck(!trapped, "[33] indirect call: did NOT trap");
            ck(r == 51, b);
        }
    }

    std::printf("\n=== interpreter vs JIT equivalence spot-check ===\n\n");

    // ── 34. Large-frame probe (~600 i64 locals, frame > 0xFFF) ──
    //     The interpreter allocates a frame_size byte buffer; this exercises
    //     large frames (no split-sub path needed — the interpreter uses a
    //     flat buffer, unlike emit_arm64's SP decrement). Mirrors emit_arm64
    //     probe [33].
    {
        const int N = 600;
        std::string src = "fn main() -> i64 {\n";
        for (int i = 1; i <= N; ++i)
            src += "    let v" + std::to_string(i) + ": i64 = " + std::to_string(i) + ";\n";
        src += "    let mut sum: i64 = 0;\n";
        for (int i = 1; i <= N; ++i)
            src += "    sum = sum + v" + std::to_string(i) + ";\n";
        src += "    return sum;\n";  // 180300
        src += "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[34] large-frame (~600 i64 locals): compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            int64_t expect = int64_t(N) * int64_t(N + 1) / 2;  // 180300
            char b[128];
            std::snprintf(b, sizeof b, "[34] large-frame sum == %lld (got %lld)",
                          (long long)expect, (long long)r);
            ck(r == expect, b);
        }
    }

    std::printf("\n=== sandbox-parity regressions ===\n\n");

    // ── 35. sequential calls do NOT accumulate call_depth ──
    //     Regression: script calls incremented call_depth (DepthCheck) but
    //     never decremented it on return, so N sequential calls to a leaf fn
    //     falsely tripped StackOverflow once N reached max_call_depth.
    {
        const char* src =
            "fn leaf() -> i64 { return 1; }\n"
            "fn main() -> i64 {\n"
            "    let mut s: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 100) { s = s + leaf(); i = i + 1; }\n"
            "    return s;\n"
            "}\n";
        auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/8);
        ck(m.get() != nullptr, "[35] sequential calls: compiles (safety ON)");
        if (m) {
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 8;
            ctx.last_trap = TrapReason::None;
            bool trapped = false;
            int64_t r = call0_safe(*m, "main", &ctx, &trapped);
            char b[128];
            std::snprintf(b, sizeof b, "[35] sequential calls == 100 (got %lld, trapped=%d, trap=%d)",
                          (long long)r, (int)trapped, (int)ctx.last_trap);
            ck(!trapped && r == 100, b);
        }
    }

    // ── 36. a runtime trap in a callee is NOT catchable by script try/catch ──
    //     Regression: the call-site handler caught every InterpTrap, so a
    //     DivByZero / BoundsCheck / StackOverflow in a callee was swallowed by
    //     an enclosing `catch`. In the JIT these go to the host checkpoint.
    {
        const char* src =
            "fn div(x: i64) -> i64 { return 10 / x; }\n"
            "fn main() -> i64 {\n"
            "    let mut r: i64 = 0;\n"
            "    try { r = div(0); } catch (e) { r = 7; }\n"
            "    return r;\n"
            "}\n";
        auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/64);
        ck(m.get() != nullptr, "[36] callee trap vs catch: compiles (safety ON)");
        if (m) {
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
            ctx.last_trap = TrapReason::None;
            bool trapped = false;
            (void)call0_safe(*m, "main", &ctx, &trapped);
            ck(trapped, "[36] callee DivByZero is not swallowed by script catch");
            ck(ctx.last_trap == TrapReason::DivByZero, "[36] last_trap == DivByZero");
        }
    }

    // ── 37. repeated cross-frame catches do not leak catch_depth ──
    //     Regression: catching a callee's throw at the call site popped the
    //     invocation catch stack but not ctx->catch_depth, so 256 iterations
    //     tripped "try/catch nesting exceeded MAX_CATCH_DEPTH".
    {
        const char* src =
            "fn thrower(x: i64) -> i64 { throw x; }\n"
            "fn main() -> i64 {\n"
            "    let mut n: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 300) {\n"
            "        try { n = n + thrower(1); } catch (e) { n = n + e; }\n"
            "        i = i + 1;\n"
            "    }\n"
            "    return n;\n"
            "}\n";
        auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/64);
        ck(m.get() != nullptr, "[37] repeated cross-frame catch: compiles (safety ON)");
        if (m) {
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
            ctx.last_trap = TrapReason::None;
            bool trapped = false;
            int64_t r = call0_safe(*m, "main", &ctx, &trapped);
            char b[160];
            std::snprintf(b, sizeof b,
                          "[37] 300 cross-frame catches == 300 (got %lld, trapped=%d, catch_depth=%d)",
                          (long long)r, (int)trapped, (int)ctx.catch_depth);
            ck(!trapped && r == 300 && ctx.catch_depth == 0, b);
        }
    }

    // [38] GA-LANG-01: `throw` runs pending defers in every unwound frame
    // (interpreter = WASM / console semantics). Same fixtures as the lang suite.
#ifdef EMBER_LANG_FIXTURES
    {
        struct Fx { const char* name; int64_t want; };
        const Fx fxs[] = {{"same_fn", 15}, {"cross_frame", 215}, {"nested", 42},
                          {"loop", 33}, {"defer_throws", 9}, {"depth", 200}};
        for (const Fx& fx : fxs) {
            std::string path = std::string(EMBER_LANG_FIXTURES) + "/valid_defer_on_throw_" + fx.name + ".ember";
            std::string src;
            if (FILE* fp = std::fopen(path.c_str(), "rb")) {
                char buf[4096]; size_t n;
                while ((n = std::fread(buf, 1, sizeof buf, fp)) > 0) src.append(buf, n);
                std::fclose(fp);
            }
            auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/512);
            char b[200];
            std::snprintf(b, sizeof b, "[38] defer-on-throw %s: compiles", fx.name);
            ck(m.get() != nullptr, b);
            if (!m) continue;
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 512;
            ctx.last_trap = TrapReason::None;
            bool trapped = false;
            int64_t r = call0_safe(*m, "main", &ctx, &trapped);
            std::snprintf(b, sizeof b,
                          "[38] defer-on-throw %s == %lld (got %lld, trapped=%d, catch_depth=%d)",
                          fx.name, (long long)fx.want, (long long)r, (int)trapped, (int)ctx.catch_depth);
            ck(!trapped && r == fx.want && ctx.catch_depth == 0, b);
        }
        // a trap inside try bypasses the pending defer and the catch (G stays 0)
        const std::string src =
            "global G: i64 = 0;\n"
            "global Z: i64 = 0;\n"
            "fn get_g() -> i64 { return G; }\n"
            "fn boom(d: i64) -> i64 { defer G = G + 10; return 100 / d; }\n"
            "fn main() -> i64 {\n"
            "    let mut r: i64 = 0;\n"
            "    try { r = boom(Z); } catch (e) { r = 1; }\n"
            "    return r;\n"
            "}\n";
        auto m = compile(src, false, true, 64);
        ck(m.get() != nullptr, "[38] div0-in-try: compiles");
        if (m) {
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
            bool trapped = false;
            (void)call0_safe(*m, "main", &ctx, &trapped);
            ck_trap(trapped, ctx, TrapReason::DivByZero, "[38] div0 inside try traps (not catchable)");
            reset_ctx(ctx);
            bool t2 = false;
            int64_t g = call0_safe(*m, "get_g", &ctx, &t2);
            ck(!t2 && g == 0, "[38] the trap did not run the pending defer (G == 0)");
        }
    }
#else
    std::printf("[SKIP] [38] EMBER_LANG_FIXTURES not defined for this target\n");
#endif

    // [39] GA-LANG-03: namespaced struct/enum types (M::P, bare P inside M);
    // GA-LANG-04: len(x) / .len (valid_len_slices, valid_len_matchdefer).
    // Fixtures with no global initializers (compile() zero-fills globals).
#ifdef EMBER_LANG_FIXTURES
    {
        struct Fx { const char* name; int64_t want; };
        const Fx fxs[] = {{"ns_struct_bare_inside", 71}, {"ns_same_name_two_namespaces", 32},
                          {"len_slices", 216}, {"len_struct_fn_field", 47}, {"len_matchdefer", 73},
                          {"subslice_basic", 0}, {"subslice_const_bounds", 0},
                          {"subslice_matchdefer", 0}, {"subslice_order_leaf", 0},
                          {"zero_local_loop_reentry", 0}, {"repeat_local", 26}, {"repeat_loop_reentry", 0},
                          {"repeat_matchdefer", 33}, {"repeat_const_local", 21}, {"repeat_constexpr_fn", 7},
                          {"zero_global_mutate", 57},
                          {"blist_sizeof", 72}, {"const_capacity", 42}, {"blist_local_reentry", 0}, {"blist_struct_field", 36},
                          {"blist_len_user_fn", 104}, {"blist_index_matchdefer", 29},
                          {"blist_insert_remove", 1}, {"blist_index_types", 66},
                          {"blist_elem_shapes", 59}, {"blist_eval_order", 88},
                          {"blist_pop_struct_positions", 100}, {"blist_handle_field_collisions", 31},
                          {"blist_callee_pops_in_loop", 21}, {"blist_store_from_clearing_call", 7},
                          {"blist_ops_matchdefer", 86},
                          {"foreach_blist_mutate", 61}, {"foreach_defer_continue", 45},
                          {"foreach_matchdefer", 30}};
        for (const Fx& fx : fxs) {
            std::string path = std::string(EMBER_LANG_FIXTURES) + "/valid_" + fx.name + ".ember";
            std::string src;
            if (FILE* fp = std::fopen(path.c_str(), "rb")) {
                char buf[4096]; size_t n;
                while ((n = std::fread(buf, 1, sizeof buf, fp)) > 0) src.append(buf, n);
                std::fclose(fp);
            }
            auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/512);
            char b[200];
            std::snprintf(b, sizeof b, "[39] lang %s: compiles", fx.name);
            ck(m.get() != nullptr, b);
            if (!m) continue;
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 512;
            ctx.last_trap = TrapReason::None;
            bool trapped = false;
            int64_t r = call0_safe(*m, "main", &ctx, &trapped);
            std::snprintf(b, sizeof b, "[39] lang %s == %lld (got %lld, trapped=%d)",
                          fx.name, (long long)fx.want, (long long)r, (int)trapped);
            ck(!trapped && r == fx.want, b);
        }
        // GA-LANG-04 sub-slice: hi > len must trap (BoundsCheck) in the interpreter.
        {
            std::string path = std::string(EMBER_LANG_FIXTURES) + "/runtime_trap_subslice_hi.ember";
            std::string src;
            if (FILE* fp = std::fopen(path.c_str(), "rb")) {
                char buf[4096]; size_t n;
                while ((n = std::fread(buf, 1, sizeof buf, fp)) > 0) src.append(buf, n);
                std::fclose(fp);
            }
            auto m = compile(src, /*gc_env=*/false, /*safety=*/true, /*max_depth=*/512);
            ck(m.get() != nullptr, "[39] lang runtime_trap_subslice_hi: compiles");
            if (m) {
                context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 512;
                ctx.last_trap = TrapReason::None;
                bool trapped = false;
                (void)call0_safe(*m, "main", &ctx, &trapped);
                ck(trapped, "[39] lang runtime_trap_subslice_hi traps");
            }
        }
    }
#else
    std::printf("[SKIP] [39] EMBER_LANG_FIXTURES not defined for this target\n");
#endif

    run_security_fix_probes();
    run_round2_probes();
    run_round3_probes();
    run_trap_loc_probes();
    run_trap_location_report_probes();

    std::printf("\nthin_interp_test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
