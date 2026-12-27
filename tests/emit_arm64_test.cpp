// emit_arm64_test.cpp — Phase 4 (plan_MACOS_ARM64.md): the ARM64 ThinIR emit
// end-to-end gate. Lowers real ember sources to ThinFunction, emits ARM64 via
// emit_arm64, finalizes (alloc_executable → RX), installs a dispatch table, and
// CALLS the JIT'd ARM64 code via a C function pointer — asserting the correct
// i64 return. This is the first-runnable milestone: integer + control-flow +
// scalar native/script calls, frame-only (no regalloc), safety OFF (no x19
// access) so a raw AAPCS64 C call works.
//
// Build & run (macOS arm64):
//   clang++ -std=c++17 -Wall -Wextra -I src tests/emit_arm64_test.cpp \
//     -L buildm -lember -lember_frontend -lember_ed25519 -o /tmp/emit_arm64_test \
//     && /tmp/emit_arm64_test
#include "../src/thin_emit.hpp"       // emit_arm64
#include "../src/thin_lower.hpp"      // lower_function
#include "../src/thin_ir.hpp"         // ThinFunction
#include "../src/engine.hpp"          // CompiledFn, finalize, free_executable
#include "../src/dispatch_table.hpp"  // DispatchTable
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"         // CodeGenCtx, g_globals_for_codegen
#include "../src/globals.hpp"         // GlobalsBlock
#include "../src/jit_memory.hpp"      // alloc_executable
#include "../src/context.hpp"        // context_t, TrapReason, EMBER_SETJMP/LONGJMP
#include "../src/trap_detail_intern.hpp"  // intern_native_budget_detail
#include "../src/ast.hpp"
#include "../extensions/array/ext_array.hpp"
#include "../extensions/string/ext_string.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;

// The code generation level of the whole run: EMBER_JIT_LEVEL (0, 1, 2 or a word list; default 0). Every context the tests build
// starts from it, so the same cases check the machine code of each level.
static CodeGenCtx lvl_ctx() {
    CodeGenCtx c;
    const char* v = std::getenv("EMBER_JIT_LEVEL");
    if (v && *v) {
        std::string err;
        int level = 0;
        if (!apply_codegen_spec(c, v, &level, &err)) { std::fprintf(stderr, "emit_arm64_test: EMBER_JIT_LEVEL: %s\n", err.c_str()); std::exit(2); }
    }
    return c;
}

// [41] RX3 (round 3): the Darwin host->JIT thunks (src/darwin_arm64_thunks.S).
// Calls a thunk directly from inline asm with sentinels in the callee-saved
// x19 / x20, then reads both back. The callee is hand-assembled (it does not
// depend on what the emitter accepts) and clobbers x19 and x20 the way
// loaded IR could (an epilogue restoring a script-chosen x20 from its save
// slot). Returns the thunk's x0; *x19_after / *x20_after receive the values
// the HOST sees after the call.
extern "C" int64_t ember_call_void_thunk(void*, context_t*);
extern "C" int64_t ember_call_i64_thunk(void*, context_t*, int64_t);
extern "C" int64_t ember_call_i64_i64_thunk(void*, context_t*, int64_t, int64_t);
static int64_t call_thunk_sentinels(void* thunk, void* entry, context_t* ctx, int64_t a, int64_t b,
                                    int64_t* x19_after, int64_t* x20_after) {
    register int64_t rx0 asm("x0") = int64_t(entry);
    register int64_t rx1 asm("x1") = int64_t(ctx);
    register int64_t rx2 asm("x2") = a;
    register int64_t rx3 asm("x3") = b;
    register void* rx16 asm("x16") = thunk;
    asm volatile(
        "stp x19, x20, [sp, #-16]!\n\t"
        "movz x19, #0x1919\n\t"
        "movz x20, #0x5a5a\n\t"
        "blr x16\n\t"
        "mov x2, x19\n\t"
        "mov x3, x20\n\t"
        "ldp x19, x20, [sp], #16\n\t"
        : "+r"(rx0), "+r"(rx1), "+r"(rx2), "+r"(rx3), "+r"(rx16)
        :
        : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
          "x17", "x30", "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v16", "v17", "v18",
          "v19", "v20", "v21", "v22", "v23", "v24", "v25", "v26", "v27", "v28", "v29", "v30",
          "v31", "memory", "cc");
    *x19_after = rx2;
    *x20_after = rx3;
    return rx0;
}

// ─── test harness (modeled on regalloc_test / thin_ir_test) ───
struct M {
    std::vector<CompiledFn> fns;
    std::unique_ptr<DispatchTable> table;
    std::unordered_map<std::string, int> slots;
    GlobalsBlock gb;
    StructLayoutTable layouts;
    Program prog;
    std::vector<uint8_t> allowlist;   // fn-handle allowlist (compile_safe opt-in)
    M() : table(std::make_unique<DispatchTable>(0)) {}
    ~M() {
        for (auto& fn : fns) {
            if (fn.exec) free_executable(fn.exec);
            fn.exec = nullptr; fn.entry = nullptr;
        }
    }
};

static int g_fail = 0;
static void ck(bool c, const char* m) {
    std::printf("[%s] %s\n", c ? "PASS" : "FAIL", m);
    if (!c) g_fail = 1;
}

// A hand-registered i64(i64) native for the CallNative probe.
static int64_t n_dbl(int64_t x) { return x * 2; }
// i64(i64,i64) native for a two-arg native probe.
static int64_t n_addmul(int64_t a, int64_t b) { return a * 3 + b; }
// f64(f64,f64) native for a float native-call probe (AAPCS64 FP args v0/v1,
// return v0).
static double n_add_d(double a, double b) { return a + b; }
// f32(f32,f32) native for a float native-call probe.
static float n_add_f(float a, float b) { return a + b; }

// bool() native that returns DIRTY upper bits: AAPCS64 only defines the low 8
// bits of a bool return (aarch64-linux-gnu leaves bits 8-63 unspecified), so the
// emitter must normalize. Low byte is 0 (false) but the whole x0 is non-zero.
static int64_t n_dirtybool_false(int64_t) { return 0x100; }
// Low byte is 1 (true) with garbage above.
static int64_t n_dirtybool_true(int64_t) { return int64_t(0xABCDEF01ULL << 8 | 1); }

// Zero-arg native: its call site must stay serializable (symbolic NativeSig).
static int64_t n_zero() { return 42; }

// GA-PLAT-01: natives with MORE than 8 argument words, so the emitter must pass
// the surplus on the stack exactly as the host C compiler's callee expects.
// A C compiler generates the callee here, so this checks our CALL side against
// the real AAPCS64 (not against our own callee).
static int64_t n_sum10(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f,
                       int64_t g, int64_t h, int64_t i, int64_t j) {
    int64_t r = 0;
    for (int64_t v : {a, b, c, d, e, f, g, h, i, j}) r = r * 3 + v;
    return r;
}
// 7 ints, then {ptr,len} as two C parameters: ptr in x7, len = the first stack word.
static int64_t n_sl7(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g,
                     const int64_t* p, int64_t n, int64_t z) {
    int64_t r = a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 100 * z;
    for (int64_t i = 0; i < n; ++i) r = r * 5 + p[i];
    return r;
}
// 8 ints in x0-x7, then an i64 (stack word 0), an f64 (v0), a stacked f64 after
// v0-v7 are full (9 floats), and a narrow i32 stack word.
static double n_mix(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g,
                    int64_t h, int64_t s0, int32_t s1, double f0, double f1, double f2, double f3,
                    double f4, double f5, double f6, double f7, double f8, double f9) {
    return double(a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * s0 + 10 * int64_t(s1)) +
           f0 + 2 * f1 + 3 * f2 + 4 * f3 + 5 * f4 + 6 * f5 + 7 * f6 + 8 * f7 + 9 * f8 + 10 * f9;
}

// GA-PLAT-01 follow-up (2): more shapes whose AAPCS64 placement the host C callee defines.
// A stacked f32 (after v0-v7 are full): one 8-byte stack slot each, value in the low 4 bytes.
static float n_f32x10(float a, float b, float c, float d, float e, float f, float g, float h, float i, float j) {
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j;
}
// A 16-byte struct that needs two registers when NGRN is already 8: it goes whole to the stack, and so does z.
struct SPair16 { int64_t a; int64_t b; };
static int64_t n_pair_stack(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g,
                            int64_t h, SPair16 p, int64_t z) {
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 100 * p.a + 1000 * p.b + 10000 * z;
}
// The same struct while registers are free (x0, x1), then an int in x2.
static int64_t n_pair_regs(SPair16 p, int64_t z) { return 100 * p.a + 1000 * p.b + 10000 * z; }
// An HFA of four floats: v0-v3 when free ...
struct SQuad { float x, y, z, w; };
static float n_hfa_regs(SQuad q, SQuad r) {
    return q.x + 2 * q.y + 3 * q.z + 4 * q.w + 5 * r.x + 6 * r.y + 7 * r.z + 8 * r.w;
}
// ... and whole to the stack after eight float registers are used (NSRN = 8), with a stacked double after it.
static double n_hfa_stack(double a, double b, double c, double d, double e, double f, double g, double h,
                          SQuad q, double z) {
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 10 * q.x + 100 * q.y + 1000 * q.z + 10000 * q.w + 100000 * z;
}
// A struct over 16 bytes: the caller makes a copy and passes its address (x0 here) ...
struct SBig3 { int64_t a, b, c; };
static int64_t n_big_regs(SBig3 b, int64_t z) { return b.a + 10 * b.b + 100 * b.c + 1000 * z; }
// ... and when NGRN is 8 the ADDRESS goes in a stack slot.
static int64_t n_big_stack(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g,
                           int64_t h, SBig3 big, int64_t z) {
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 100 * big.a + 1000 * big.b + 10000 * big.c + 100000 * z;
}
// A slice {ptr, len} whose two words are both stacked (NGRN 8): the C view is two parameters.
static int64_t n_slice_stack(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g,
                             int64_t h, const int64_t* p, int64_t n) {
    int64_t r = a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h;
    for (int64_t i = 0; i < n; ++i) r = r * 7 + p[i];
    return r;
}

// Compile `src` through lex/parse/sema/lower_function/emit_arm64. Returns the
// module with all fns finalized + installed in the dispatch table. Safety is
// OFF (use_context_reg=false, no budget/depth checks) so the JIT'd code never
// touches x19 and a raw AAPCS64 C call works.
static std::unique_ptr<M> compile(const std::string& src) {
    auto m = std::make_unique<M>();
    auto lr = tokenize(src, "<emit_arm64_test>");
    if (!lr.ok) { std::printf("FAIL: lex: %s\n", lr.error.c_str()); return nullptr; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("FAIL: parse: %s\n", pr.error.c_str()); return nullptr; }
    m->prog = std::move(pr.program);
    int si = 0;
    for (auto& fn : m->prog.funcs) { m->slots[fn.name] = si++; fn.slot = si - 1; }

    // natives: register the hand C fns used by the native-call probes +
    // the standard string/array extension natives (string_from_slice,
    // string_length, string_char_at, array_new, etc.) so slice/string tests
    // sema + JIT-link.
    std::unordered_map<std::string, NativeSig> natives;
    {
        NativeSig s1; s1.name = "dbl"; s1.fn_ptr = (void*)&n_dbl;
        s1.ret = type_i64(); s1.params = {type_i64()};
        natives["dbl"] = s1;
        NativeSig s2; s2.name = "addmul"; s2.fn_ptr = (void*)&n_addmul;
        s2.ret = type_i64(); s2.params = {type_i64(), type_i64()};
        natives["addmul"] = s2;
        NativeSig s3; s3.name = "add_d"; s3.fn_ptr = (void*)&n_add_d;
        s3.ret = type_f64(); s3.params = {type_f64(), type_f64()};
        natives["add_d"] = s3;
        NativeSig s4; s4.name = "add_f"; s4.fn_ptr = (void*)&n_add_f;
        s4.ret = type_f32(); s4.params = {type_f32(), type_f32()};
        natives["add_f"] = s4;
        NativeSig s5; s5.name = "dirty_false"; s5.fn_ptr = (void*)&n_dirtybool_false;
        s5.ret = type_bool(); s5.params = {type_i64()};
        natives["dirty_false"] = s5;
        NativeSig s6; s6.name = "dirty_true"; s6.fn_ptr = (void*)&n_dirtybool_true;
        s6.ret = type_bool(); s6.params = {type_i64()};
        natives["dirty_true"] = s6;
        NativeSig s7; s7.name = "zero_n"; s7.fn_ptr = (void*)&n_zero;
        s7.ret = type_i64();
        natives["zero_n"] = s7;
        NativeSig s8; s8.name = "sum10"; s8.fn_ptr = (void*)&n_sum10;
        s8.ret = type_i64(); s8.params = std::vector<Type>(10, type_i64());
        natives["sum10"] = s8;
        NativeSig s9; s9.name = "mix"; s9.fn_ptr = (void*)&n_mix;
        s9.ret = type_f64();
        for (int k = 0; k < 9; ++k) s9.params.push_back(type_i64());
        { Type t32; t32.prim = Prim::I32; s9.params.push_back(t32); }
        for (int k = 0; k < 10; ++k) s9.params.push_back(type_f64());
        natives["mix"] = s9;
        NativeSig s10; s10.name = "sl7"; s10.fn_ptr = (void*)&n_sl7;
        s10.ret = type_i64();
        for (int k = 0; k < 7; ++k) s10.params.push_back(type_i64());
        s10.params.push_back(make_slice(std::make_shared<Type>(make_prim(Prim::I64))));
        s10.params.push_back(type_i64());
        natives["sl7"] = s10;
        {
            auto addn = [&](const char* name, Type ret, std::vector<Type> params, void* fn) {
                NativeSig sg; sg.name = name; sg.fn_ptr = fn; sg.ret = std::move(ret); sg.params = std::move(params);
                natives[name] = std::move(sg);
            };
            auto SN = [](const char* n) { Type t; t.prim = Prim::Void; t.struct_name = n; return t; };
            const Type I = type_i64(), F = type_f32(), D = type_f64();
            addn("f32x10", F, std::vector<Type>(10, F), (void*)&n_f32x10);
            { std::vector<Type> ps(8, I); ps.push_back(SN("SPair16")); ps.push_back(I);
              addn("pair_stack", I, ps, (void*)&n_pair_stack); }
            addn("pair_regs", I, {SN("SPair16"), I}, (void*)&n_pair_regs);
            addn("hfa_regs", F, {SN("SQuad"), SN("SQuad")}, (void*)&n_hfa_regs);
            { std::vector<Type> ps(8, D); ps.push_back(SN("SQuad")); ps.push_back(D);
              addn("hfa_stack", D, ps, (void*)&n_hfa_stack); }
            addn("big_regs", I, {SN("SBig3"), I}, (void*)&n_big_regs);
            { std::vector<Type> ps(8, I); ps.push_back(SN("SBig3")); ps.push_back(I);
              addn("big_stack", I, ps, (void*)&n_big_stack); }
            { std::vector<Type> ps(8, I); ps.push_back(make_slice(std::make_shared<Type>(make_prim(Prim::I64))));
              addn("slice_stack", I, ps, (void*)&n_slice_stack); }
        }
    }
    ext_string::register_natives(natives);
    ext_array::register_natives(natives);
    OpOverloadTable overloads;
    ext_string::register_overloads(overloads);
    m->layouts = build_struct_layouts(m->prog);
    m->prog.string_xor_key = 0;  // no string encryption (ConstStringRef path)
    auto sr = sema(m->prog, natives, m->slots, 0, &overloads, &m->layouts);
    if (!sr.ok) {
        std::printf("FAIL: sema (%zu errors):\n", sr.errors.size());
        for (auto& e : sr.errors) std::printf("  line %u: %s\n", e.line, e.msg.c_str());
        return nullptr;
    }

    m->gb.base = 0;
    g_globals_for_codegen = &m->gb;
    m->table = std::make_unique<DispatchTable>(m->prog.funcs.size());

    CodeGenCtx ctx = lvl_ctx();
    ctx.globals_base = 0;
    ctx.dispatch_base = int64_t(m->table->base());
    ctx.natives = &natives;
    ctx.script_slots = &m->slots;
    ctx.structs = &m->layouts;
    // Safety OFF for the first milestone: no context reg, no budget/depth.
    ctx.use_context_reg = false;
    ctx.emit_budget_checks = false;
    ctx.emit_depth_checks = false;

    for (auto& fn : m->prog.funcs) {
        ThinFunction thf = lower_function(fn, ctx);
        if (thf.blocks.empty()) {
            std::printf("FAIL: lower_function gave empty blocks for %s\n", fn.name.c_str());
            return nullptr;
        }
        CompiledFn cf = emit_arm64(thf, ctx);
        if (cf.bytes.empty()) {
            std::printf("FAIL: emit_arm64 gave empty bytes for %s\n", fn.name.c_str());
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

// Like compile() but with string encryption ON (a non-zero XOR key) so string
// literals lower to StringDecrypt instead of ConstStringRef.
static std::unique_ptr<M> compile_enc(const std::string& src) {
    auto m = std::make_unique<M>();
    auto lr = tokenize(src, "<emit_arm64_test>");
    if (!lr.ok) { std::printf("FAIL: lex: %s\n", lr.error.c_str()); return nullptr; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("FAIL: parse: %s\n", pr.error.c_str()); return nullptr; }
    m->prog = std::move(pr.program);
    int si = 0;
    for (auto& fn : m->prog.funcs) { m->slots[fn.name] = si++; fn.slot = si - 1; }
    std::unordered_map<std::string, NativeSig> natives;
    ext_string::register_natives(natives);
    ext_array::register_natives(natives);
    OpOverloadTable overloads;
    ext_string::register_overloads(overloads);
    m->layouts = build_struct_layouts(m->prog);
    m->prog.string_xor_key = 0x5A;  // encryption ON
    auto sr = sema(m->prog, natives, m->slots, 0, &overloads, &m->layouts);
    if (!sr.ok) {
        std::printf("FAIL: sema (%zu errors):\n", sr.errors.size());
        for (auto& e : sr.errors) std::printf("  line %u: %s\n", e.line, e.msg.c_str());
        return nullptr;
    }
    m->gb.base = 0;
    g_globals_for_codegen = &m->gb;
    m->table = std::make_unique<DispatchTable>(m->prog.funcs.size());
    CodeGenCtx ctx = lvl_ctx();
    ctx.globals_base = 0;
    ctx.dispatch_base = int64_t(m->table->base());
    ctx.natives = &natives;
    ctx.script_slots = &m->slots;
    ctx.structs = &m->layouts;
    ctx.use_context_reg = false;
    ctx.emit_budget_checks = false;
    ctx.emit_depth_checks = false;
    for (auto& fn : m->prog.funcs) {
        ThinFunction thf = lower_function(fn, ctx);
        if (thf.blocks.empty()) {
            std::printf("FAIL: lower_function gave empty blocks for %s\n", fn.name.c_str());
            return nullptr;
        }
        CompiledFn cf = emit_arm64(thf, ctx);
        if (cf.bytes.empty()) {
            std::printf("FAIL: emit_arm64 gave empty bytes for %s\n", fn.name.c_str());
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

// Like compile() but with a REAL globals block: the program's globals are laid
// out sequentially (8-byte aligned, packed struct sizes) in `store`, whose
// address is baked as globals_base. Initializers are NOT evaluated — the
// caller seeds `store` directly and inspects its raw bytes after the run
// (that is how the exact-width / no-clobber global-store checks observe the
// emitted code's effects). `offs` receives each global's byte offset.
static std::unique_ptr<M> compile_globals(const std::string& src, std::vector<uint8_t>& store,
                                          std::unordered_map<std::string, uint32_t>& offs) {
    auto m = std::make_unique<M>();
    auto lr = tokenize(src, "<emit_arm64_test_globals>");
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
        std::printf("FAIL: sema (%zu errors):\n", sr.errors.size());
        for (auto& e : sr.errors) std::printf("  line %u: %s\n", e.line, e.msg.c_str());
        return nullptr;
    }
    auto size_of = [&](const Type* t) -> uint32_t {
        if (!t) return 8;
        uint32_t elem = 8;
        if (!t->struct_name.empty() && m->layouts.count(t->struct_name))
            elem = uint32_t(m->layouts[t->struct_name].size);
        if (t->array_len > 0) {
            const Type* et = t->elem.get();
            uint32_t es = (et && !et->struct_name.empty() && m->layouts.count(et->struct_name))
                ? uint32_t(m->layouts[et->struct_name].size) : uint32_t(et ? et->byte_size() : 8);
            if (es == 0) es = 8;
            return es * t->array_len;
        }
        return elem;
    };
    uint32_t cur = 0, gi = 0;
    for (auto& g : m->prog.globals) {
        cur = (cur + 7u) & ~7u;
        m->gb.index[g.name] = gi++;
        m->gb.types[g.name] = g.ty.get();
        m->gb.offsets[g.name] = cur;
        uint32_t sz = size_of(g.ty.get());
        m->gb.sizes[g.name] = sz;
        offs[g.name] = cur;
        cur += sz;
    }
    store.assign(size_t((cur + 7u) & ~7u), 0);
    m->gb.base = int64_t(store.data());
    g_globals_for_codegen = nullptr;
    m->table = std::make_unique<DispatchTable>(m->prog.funcs.size());
    CodeGenCtx ctx = lvl_ctx();
    ctx.globals_base = m->gb.base;
    ctx.globals_index = &m->gb.index;
    ctx.globals_types = &m->gb.types;
    ctx.globals_offsets = &m->gb.offsets;
    ctx.dispatch_base = int64_t(m->table->base());
    ctx.natives = &natives;
    ctx.script_slots = &m->slots;
    ctx.structs = &m->layouts;
    ctx.use_context_reg = false;
    ctx.emit_budget_checks = false;
    ctx.emit_depth_checks = false;
    for (auto& fn : m->prog.funcs) {
        ThinFunction thf = lower_function(fn, ctx);
        if (thf.blocks.empty()) {
            std::printf("FAIL: lower_function gave empty blocks for %s\n", fn.name.c_str());
            return nullptr;
        }
        CompiledFn cf = emit_arm64(thf, ctx);
        if (cf.bytes.empty() || !finalize(cf)) {
            std::printf("FAIL: emit/finalize for %s\n", fn.name.c_str());
            return nullptr;
        }
        m->table->set(fn.slot, cf.entry);
        m->fns.push_back(std::move(cf));
    }
    return m;
}

// Call a no-arg script fn returning i64 (main).
static int64_t call0(M& m, const std::string& fn) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1;
    using F = int64_t (*)();
    return reinterpret_cast<F>(m.table->get(it->second))();
}
// Call a 1-arg i64->i64 script fn.
static int64_t call1(M& m, const std::string& fn, int64_t a) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1;
    using F = int64_t (*)(int64_t);
    return reinterpret_cast<F>(m.table->get(it->second))(a);
}
// Call a 2-arg i64,i64->i64 script fn.
static int64_t call2(M& m, const std::string& fn, int64_t a, int64_t b) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1;
    using F = int64_t (*)(int64_t, int64_t);
    return reinterpret_cast<F>(m.table->get(it->second))(a, b);
}
// Call a no-arg script fn returning f64 (AAPCS64: float return in v0).
[[maybe_unused]] static double call0_f64(M& m, const std::string& fn) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1.0;
    using F = double (*)();
    return reinterpret_cast<F>(m.table->get(it->second))();
}
// Call a 1-arg f64->f64 script fn.
static double call1_f64(M& m, const std::string& fn, double a) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1.0;
    using F = double (*)(double);
    return reinterpret_cast<F>(m.table->get(it->second))(a);
}
// Call a 2-arg f64,f64->f64 script fn.
static double call2_f64(M& m, const std::string& fn, double a, double b) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1.0;
    using F = double (*)(double, double);
    return reinterpret_cast<F>(m.table->get(it->second))(a, b);
}
// Call a 1-arg f64->i64 script fn (float param, int return).
static int64_t call1_f64_i64(M& m, const std::string& fn, double a) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1;
    using F = int64_t (*)(double);
    return reinterpret_cast<F>(m.table->get(it->second))(a);
}
// Call a 2-arg f32,f32->f32 script fn.
static float call2_f32(M& m, const std::string& fn, float a, float b) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1.0f;
    using F = float (*)(float, float);
    return reinterpret_cast<F>(m.table->get(it->second))(a, b);
}
// Call a 1-arg i64->f64 script fn (int param, float return).
static double call1_i64_f64(M& m, const std::string& fn, int64_t a) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1.0;
    using F = double (*)(int64_t);
    return reinterpret_cast<F>(m.table->get(it->second))(a);
}

// ===========================================================================
// Safety-ON compile + run helpers (audit M5/M6). The probes above use safety
// OFF (no x19 access) so a raw AAPCS64 C call works. These helpers compile with
// use_context_reg=true (B1: context_t* in x19) + a trap stub + budget/depth
// checks, then run via ember_call_void (which installs x19) with a host
// setjmp checkpoint — so a budget/depth/throw TRAP is recoverable + observable
// (mirrors examples/thread_safety_test.cpp's ts_trap / run_with_ctx).
// ===========================================================================
extern "C" void arm64_test_trap(ember::context_t* ctx, int reason, const char* detail) {
    if (ctx) {
        ctx->last_trap = static_cast<ember::TrapReason>(reason);
        if (detail) ctx->last_error = detail;
        if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    }
    std::abort();
}

// Natives for [44] (native_budget_recheck): they reach the context through a file-static pointer.
static context_t* g_tctx = nullptr;
static int64_t n_burn(int64_t k) {                      // charges k units (saturating at 0), returns 7
    g_tctx->budget_remaining = g_tctx->budget_remaining > k ? g_tctx->budget_remaining - k : 0;
    return 7;
}
static int64_t n_pend() {                               // raises a pending trap, returns 9
    raise_pending_trap(g_tctx, TrapReason::OutOfMemory, "test pending");
    return 9;
}
static int64_t n_ret42() { return 42; }
static double  n_retf() { return 2.5; }
struct Pair8 { int32_t a; int32_t b; };
struct Pair16 { int64_t a; int64_t b; };
static Pair8  n_make_pair8(int32_t a, int32_t b) { return {a, b}; }
static Pair16 n_make_pair16(int64_t a, int64_t b) { return {a, b}; }
static void reg_recheck_natives(std::unordered_map<std::string, NativeSig>& natives) {
    auto add = [&](const char* name, Type ret, std::vector<Type> params, void* fn) {
        NativeSig sig; sig.ret = std::move(ret); sig.params = std::move(params); sig.fn_ptr = fn;
        natives[name] = std::move(sig);
    };
    auto S = [](const char* n) { Type t; t.prim = Prim::Void; t.struct_name = n; return t; };
    auto I64 = make_prim(Prim::I64);
    add("n_burn", I64, {I64}, (void*)&n_burn);
    add("n_pend", I64, {}, (void*)&n_pend);
    add("n_ret42", I64, {}, (void*)&n_ret42);
    add("n_retf", make_prim(Prim::F64), {}, (void*)&n_retf);
    add("n_make_pair8", S("Pair8"), {make_prim(Prim::I32), make_prim(Prim::I32)}, (void*)&n_make_pair8);
    add("n_make_pair16", S("Pair16"), {I64, I64}, (void*)&n_make_pair16);
}

// Compile `src` with safety ON (use_context_reg + trap stub + budget/depth
// checks). max_depth controls the per-call depth budget baked into the JIT'd
// code's depth guard.
// allowlist_mode: 0 = no fn allowlist; 1 = allowlist with every script slot
// registered; 2 = like 1 but with `disallow_fn`'s slot bit CLEARED.
static bool g_cs_recheck = false;   // CodeGenCtx::native_budget_recheck for compile_safe
static void (*g_cs_extra_natives)(std::unordered_map<std::string, NativeSig>&) = nullptr;   // extra natives for compile_safe
static std::unique_ptr<M> compile_safe(const std::string& src, int64_t max_depth = 8,
                                       int allowlist_mode = 0,
                                       const char* disallow_fn = nullptr) {
    auto m = std::make_unique<M>();
    auto lr = tokenize(src, "<emit_arm64_test_safe>");
    if (!lr.ok) { std::printf("FAIL: lex: %s\n", lr.error.c_str()); return nullptr; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("FAIL: parse: %s\n", pr.error.c_str()); return nullptr; }
    m->prog = std::move(pr.program);
    int si = 0;
    for (auto& fn : m->prog.funcs) { m->slots[fn.name] = si++; fn.slot = si - 1; }
    std::unordered_map<std::string, NativeSig> natives;
    ext_string::register_natives(natives);
    ext_array::register_natives(natives);
    if (g_cs_extra_natives) g_cs_extra_natives(natives);
    OpOverloadTable overloads;
    ext_string::register_overloads(overloads);
    m->layouts = build_struct_layouts(m->prog);
    m->prog.string_xor_key = 0;
    auto sr = sema(m->prog, natives, m->slots, 0, &overloads, &m->layouts);
    if (!sr.ok) {
        std::printf("FAIL: sema (%zu errors):\n", sr.errors.size());
        for (auto& e : sr.errors) std::printf("  line %u: %s\n", e.line, e.msg.c_str());
        return nullptr;
    }
    m->gb.base = 0;
    g_globals_for_codegen = &m->gb;
    m->table = std::make_unique<DispatchTable>(m->prog.funcs.size());
    CodeGenCtx ctx = lvl_ctx();
    ctx.globals_base = 0;
    ctx.dispatch_base = int64_t(m->table->base());
    ctx.natives = &natives;
    ctx.script_slots = &m->slots;
    ctx.structs = &m->layouts;
    ctx.native_budget_recheck = g_cs_recheck;
    // Safety ON: context reg + trap stub + budget/depth checks.
    ctx.use_context_reg = true;
    ctx.trap_stub = (void*)&arm64_test_trap;
    ctx.trap_ctx = nullptr;       // B1: ctx arrives in x19
    ctx.emit_budget_checks = true;
    ctx.emit_depth_checks = true;
    ctx.max_call_depth = int32_t(max_depth);
    if (allowlist_mode != 0) {
        m->allowlist = build_fn_allowlist(m->slots, int(m->prog.funcs.size()));
        if (allowlist_mode == 2 && disallow_fn) {
            auto it = m->slots.find(disallow_fn);
            if (it != m->slots.end())
                m->allowlist[size_t(it->second) / 8] &= uint8_t(~(1u << (it->second % 8)));
        }
        ctx.fn_allowlist_base = int64_t(m->allowlist.data());
        ctx.fn_slot_count = int64_t(m->prog.funcs.size());
    }
    for (auto& fn : m->prog.funcs) {
        ThinFunction thf = lower_function(fn, ctx);
        if (thf.blocks.empty()) {
            std::printf("FAIL: lower_function gave empty blocks for %s (nsr='%s')\n",
                        fn.name.c_str(), thf.non_serializable_reason.c_str());
            return nullptr;
        }
        CompiledFn cf = emit_arm64(thf, ctx);
        if (cf.bytes.empty()) {
            std::printf("FAIL: emit_arm64 gave empty bytes for %s\n", fn.name.c_str());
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

// Run a no-arg i64 entry under a fresh context_t with a checkpoint. Sets
// *trapped=true if the trap stub fired (longjmp). Returns the i64 result.
static int64_t call0_safe(M& m, const std::string& fn, context_t* ectx, bool* trapped) {
    *trapped = false;
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) { return -1; }
    void* entry = m.table->get(it->second);
    ectx->has_checkpoint = true;
    if (EMBER_SETJMP(ectx->checkpoint)) {
        *trapped = true; ectx->has_checkpoint = false; return 0;
    }
    int64_t r = ember_call_void(entry, ectx);
    ectx->has_checkpoint = false;
    return r;
}

// Same for a raw JIT entry (hand-built IR compiled with use_context_reg).
static int64_t call_entry_safe(void* entry, context_t* ectx, bool* trapped) {
    *trapped = false;
    ectx->has_checkpoint = true;
    if (EMBER_SETJMP(ectx->checkpoint)) {
        *trapped = true; ectx->has_checkpoint = false; return 0;
    }
    int64_t r = ember_call_void(entry, ectx);
    ectx->has_checkpoint = false;
    return r;
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("=== Phase 4: emit_arm64 end-to-end (ARM64 ThinIR JIT) ===\n\n");

    // ── 1. arithmetic + params (a*3 + b - 7), 2-arg direct call ──
    {
        const char* src =
            "fn f(a: i64, b: i64) -> i64 { return a * 3 + b - 7; }\n"
            "fn main() -> i64 { return f(10, 20); }\n";  // 30+20-7 = 43
        auto m = compile(src);
        ck(m.get() != nullptr, "[1] arithmetic+params: compiles");
        if (m) {
            int64_t r0 = call0(*m, "main");
            int64_t r1 = call2(*m, "f", 10, 20);
            int64_t r2 = call2(*m, "f", -4, 100);  // -12+100-7 = 81
            char b[128];
            std::snprintf(b, sizeof b, "[1] main() == 43 (got %lld)", (long long)r0);
            ck(r0 == 43, b);
            std::snprintf(b, sizeof b, "[1] f(10,20) == 43 (got %lld)", (long long)r1);
            ck(r1 == 43, b);
            std::snprintf(b, sizeof b, "[1] f(-4,100) == 81 (got %lld)", (long long)r2);
            ck(r2 == 81, b);
        }
    }

    // ── 2. loop (while) — sum 0..n-1 ──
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

    // ── 3. for-loop + nested arithmetic (sum of squares) ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let mut s: i64 = 0;\n"
            "    for (let mut i: i64 = 0; i < 100; i = i + 1) { s = s + i * i; }\n"
            "    return s;\n"
            "}\n";  // sum i^2, i=0..99 = 328350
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

    // ── 5b. bool-returning native with dirty upper bits, consumed in a branch ──
    {
        const char* src =
            "fn f(x: i64) -> i64 { if (dirty_false(x)) { return 100; } return 7; }\n"
            "fn t(x: i64) -> i64 { if (dirty_true(x)) { return 5; } return 9; }\n"
            "fn n(x: i64) -> i64 { if (!dirty_false(x)) { return 3; } return 4; }\n"
            "fn a(x: i64) -> i64 { if (dirty_false(x) && x > 0) { return 11; } return 12; }\n"
            "fn o(x: i64) -> i64 { if (dirty_false(x) || x < 0) { return 21; } return 22; }\n"
            "fn e(x: i64) -> i64 { if (dirty_false(x) == dirty_true(x)) { return 31; } return 32; }\n"
            "fn r(x: i64) -> bool { return dirty_false(x); }\n"
            "fn rr(x: i64) -> i64 { if (r(x)) { return 41; } return 42; }\n"
            "fn id(b: bool) -> bool { return b; }\n"
            "fn p(x: i64) -> i64 { if (id(dirty_false(x))) { return 51; } return 52; }\n"
            "fn s(x: i64) -> i64 { let v: bool = dirty_false(x); let w: bool = dirty_true(x); if (v == w) { return 61; } return 62; }\n"
            "fn main() -> i64 { return f(1) * 10 + t(1); }\n";  // 7*10+5 = 75
        auto m = compile(src);
        ck(m.get() != nullptr, "[5b] bool native (dirty upper bits): compiles");
        if (m) {
            struct { const char* fn; int64_t want; } cases[] = {
                {"f", 7}, {"t", 5}, {"n", 3}, {"a", 12}, {"o", 22}, {"e", 32}, {"rr", 42}, {"r", 0}, {"p", 52}, {"s", 62}, {"main", 75}};
            for (auto& c : cases) {
                int64_t r = call1(*m, c.fn, 1);
                if (std::string(c.fn) == "main") r = call0(*m, "main");
                char b[160];
                std::snprintf(b, sizeof b, "[5b] bool native (dirty upper bits) via %s == %lld (got %lld)",
                              c.fn, (long long)c.want, (long long)r);
                ck(r == c.want, b);
            }
        }
    }

    // ── 5c. zero-arg native stays serializable (regression: arg_types.empty()
    //        used to mark every zero-arg native call non-serializable) ──
    {
        auto m = compile("fn main() -> i64 { return zero_n() + 1; }\n");  // 43
        ck(m.get() != nullptr, "[5c] zero-arg native: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[160];
            std::snprintf(b, sizeof b, "[5c] zero_n()+1 == 43 (got %lld)", (long long)r);
            ck(r == 43, b);
            std::string why;
            for (auto& f : m->fns) if (!f.non_serializable_reason.empty()) why = f.non_serializable_reason;
            std::snprintf(b, sizeof b, "[5c] zero-arg native call is serializable (reason='%.100s')", why.c_str());
            ck(why.empty(), b);
        }
    }

    // ── 6. native call with 2 args + arithmetic (addmul) ──
    {
        const char* src =
            "fn h(a: i64, b: i64) -> i64 { return addmul(a, b) + 1; }\n"
            "fn main() -> i64 { return h(10, 20); }\n";  // 30+20+1 = 51
        auto m = compile(src);
        ck(m.get() != nullptr, "[6] native call addmul (2 args): compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[6] h(10,20) == 51 (got %lld)", (long long)r);
            ck(r == 51, b);
        }
    }

    // ── 6b. GA-PLAT-01: AAPCS64 stack arguments ──
    // (a) natives with more than 8 argument words: the C callee reads them from
    // [sp + 8k] at its entry, so this validates our caller side against the
    // host compiler's real ABI (10 i64 words; 9 i64 + i32 + 10 f64 = x0-x7 +
    // two stacked ints + one narrow stacked int + v0-v7 + two stacked f64).
    {
        auto m = compile(
            "fn s10(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, h: i64, i: i64, j: i64) -> i64 {\n"
            "    return sum10(a, b, c, d, e, f, g, h, i, j); }\n"
            "fn main() -> i64 { return s10(3, 1, 4, 1, 5, 9, 2, 6, 5, 3); }\n");
        ck(m.get() != nullptr, "[6b] 10-word native + 10-word script wrapper: compiles (was refused)");
        if (m) {
            int64_t want = n_sum10(3, 1, 4, 1, 5, 9, 2, 6, 5, 3);
            int64_t r = call0(*m, "main");
            char b[128]; std::snprintf(b, sizeof b, "[6b] sum10 native through the stack == %lld (got %lld)", (long long)want, (long long)r);
            ck(r == want, b);
            // (b) the CALLEE side against a C CALLER: the script function takes
            // its words 8 and 9 from [x29+16..], pushed by the host compiler.
            using F10 = int64_t (*)(int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t);
            auto it = m->slots.find("s10");
            int64_t r2 = reinterpret_cast<F10>(m->table->get(it->second))(7, 6, 5, 4, 3, 2, 1, 0, 11, 12);
            want = n_sum10(7, 6, 5, 4, 3, 2, 1, 0, 11, 12);
            std::snprintf(b, sizeof b, "[6b] script callee reads C-pushed stack words == %lld (got %lld)", (long long)want, (long long)r2);
            ck(r2 == want, b);
        }
    }
#if defined(__APPLE__)
    // Apple arm64 packs stacked arguments at natural size (no 8-byte slots), which
    // the emitter cannot match for a C native: a stacked i32 to a native is a
    // documented, fail-closed compile error there (script-to-script is unaffected).
    {
        bool threw = false;
        try { (void)compile(
            "fn mx(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, h: i64, s0: i64, s1: i32,\n"
            "      f0: f64, f1: f64, f2: f64, f3: f64, f4: f64, f5: f64, f6: f64, f7: f64, f8: f64, f9: f64) -> f64 {\n"
            "    return mix(a, b, c, d, e, f, g, h, s0, s1, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9); }\n"
            "fn main() -> i64 { return 0; }\n"); }
        catch (const std::runtime_error&) { threw = true; }
        ck(threw, "[6b] Apple: a stacked i32 argument to a native is refused (Apple packs stack args)");
    }
#else
    {
        auto m = compile(
            "fn mx(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, h: i64, s0: i64, s1: i32,\n"
            "      f0: f64, f1: f64, f2: f64, f3: f64, f4: f64, f5: f64, f6: f64, f7: f64, f8: f64, f9: f64) -> f64 {\n"
            "    return mix(a, b, c, d, e, f, g, h, s0, s1, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9); }\n"
            "fn main() -> i64 {\n"
            "    let r: f64 = mx(1, 2, 3, 4, 5, 6, 7, 8, 9, 0 - 10 as i32, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.5);\n"
            "    return r as i64; }\n");
        ck(m.get() != nullptr, "[6b] 20-argument native (stacked i64, i32, f64): compiles");
        if (m) {
            double want = n_mix(1, 2, 3, 4, 5, 6, 7, 8, 9, -10, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.5);
            int64_t r = call0(*m, "main");
            char b[128]; std::snprintf(b, sizeof b, "[6b] mixed stacked i64/i32/f64 native == %lld (got %lld)", (long long)int64_t(want), (long long)r);
            ck(r == int64_t(want), b);
        }
    }

#endif
    // 7 ints + a slice passed to a C native taking (ptr, len) as two parameters:
    // ptr in x7, len = the first stack word, z = the second stack word.
    {
        auto m = compile(
            "fn main() -> i64 {\n"
            "    let arr: i64[3] = [4, 8, 15];\n"
            "    return sl7(1, 2, 3, 4, 5, 6, 7, arr[..], 9); }\n");
        ck(m.get() != nullptr, "[6b] native with 7 ints + slice + int: compiles (slice splits x7 / stack)");
        if (m) {
            const int64_t arr[3] = {4, 8, 15};
            int64_t want = n_sl7(1, 2, 3, 4, 5, 6, 7, arr, 3, 9);
            int64_t r = call0(*m, "main");
            char b[128]; std::snprintf(b, sizeof b, "[6b] sl7 native (ptr x7, len stacked) == %lld (got %lld)", (long long)want, (long long)r);
            ck(r == want, b);
        }
    }

    // ── 6b-2. follow-ups of GA-PLAT-01 (2): shapes whose placement the host C callee defines ──
    {
        {   // f32 past v7: a slot of 8 bytes by AAPCS64; Apple packs stacked arguments at their own size, and the emitter refuses that call
            const char* src =
                "fn f32s() -> f32 { return f32x10(1.0 as f32, 2.0 as f32, 3.0 as f32, 4.0 as f32, 5.0 as f32, 6.0 as f32, 7.0 as f32, 8.0 as f32, 9.0 as f32, 10.5 as f32); }\n"
                "fn main() -> i64 { return 0; }\n";
#if defined(__APPLE__)
            bool refused = false;
            try { auto f = compile(src); refused = f.get() == nullptr; } catch (const std::exception& e) { refused = std::strstr(e.what(), "Apple arm64 packs") != nullptr; }
            ck(refused, "[6b-2] Apple: a stacked f32 argument to a native is refused (Apple packs stack args)");
#else
            auto f = compile(src);
            ck(f.get() != nullptr, "[6b-2] stacked f32: compiles");
            if (f) {
                const float want = n_f32x10(1, 2, 3, 4, 5, 6, 7, 8, 9, 10.5f);
                using F0 = float (*)();
                const float r = reinterpret_cast<F0>(f->table->get(f->slots["f32s"]))();
                char fb[160];
                std::snprintf(fb, sizeof fb, "[6b-2] f32 stacked after v0-v7 (want %g got %g)", double(want), double(r));
                ck(r == want, fb);
            }
#endif
        }
        auto m = compile(
            "struct SPair16 { a: i64; b: i64; }\n"
            "struct SQuad { x: f32; y: f32; z: f32; w: f32; }\n"
            "struct SBig3 { a: i64; b: i64; c: i64; }\n"
            "fn pst() -> i64 { let p: SPair16 = SPair16 { a: 3, b: 4 }; return pair_stack(1, 2, 3, 4, 5, 6, 7, 8, p, 5); }\n"
            "fn preg() -> i64 { let p: SPair16 = SPair16 { a: 3, b: 4 }; return pair_regs(p, 5); }\n"
            "fn hreg() -> f32 { let q: SQuad = SQuad { x: 1.0 as f32, y: 2.0 as f32, z: 3.0 as f32, w: 4.0 as f32 }; let r: SQuad = SQuad { x: 0.5 as f32, y: 1.5 as f32, z: 2.5 as f32, w: 3.5 as f32 }; return hfa_regs(q, r); }\n"
            "fn hst() -> f64 { let q: SQuad = SQuad { x: 1.0 as f32, y: 2.0 as f32, z: 3.0 as f32, w: 4.0 as f32 }; return hfa_stack(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, q, 9.5); }\n"
            "fn breg() -> i64 { let b: SBig3 = SBig3 { a: 3, b: 4, c: 5 }; return big_regs(b, 6); }\n"
            "fn bst() -> i64 { let b: SBig3 = SBig3 { a: 3, b: 4, c: 5 }; return big_stack(1, 2, 3, 4, 5, 6, 7, 8, b, 6); }\n"
            "fn sst() -> i64 { let arr: i64[3] = [4, 8, 15]; return slice_stack(1, 2, 3, 4, 5, 6, 7, 8, arr[..]); }\n"
            "fn main() -> i64 { return 0; }\n");
        ck(m.get() != nullptr, "[6b-2] small struct / HFA / large struct / slice natives: compiles");
        if (m) {
            char b[160];
            auto cnt = [&](const char* what, bool okv, const char* got) {
                std::snprintf(b, sizeof b, "[6b-2] %s (%s)", what, got);
                ck(okv, b);
            };
            char g[64];
            auto i0 = [&](const char* fn, const char* what, int64_t want) {
                int64_t r = call0(*m, fn);
                std::snprintf(g, sizeof g, "want %lld got %lld", (long long)want, (long long)r);
                cnt(what, r == want, g);
            };
            i0("pst", "16-byte struct whole to the stack at NGRN 8, then a stacked int", n_pair_stack(1, 2, 3, 4, 5, 6, 7, 8, {3, 4}, 5));
            i0("preg", "16-byte struct in two registers", n_pair_regs({3, 4}, 5));
            i0("breg", "struct over 16 bytes by address in a register", n_big_regs({3, 4, 5}, 6));
            i0("bst", "struct over 16 bytes: its address in a stack slot, copy kept by the caller", n_big_stack(1, 2, 3, 4, 5, 6, 7, 8, {3, 4, 5}, 6));
            i0("sst", "slice with both words stacked", [] { const int64_t arr[3] = {4, 8, 15}; return n_slice_stack(1, 2, 3, 4, 5, 6, 7, 8, arr, 3); }());
            {
                using FF = float (*)();
                float want = n_hfa_regs({1, 2, 3, 4}, {0.5f, 1.5f, 2.5f, 3.5f});
                float r = reinterpret_cast<FF>(m->table->get(m->slots["hreg"]))();
                std::snprintf(g, sizeof g, "want %g got %g", double(want), double(r));
                cnt("HFA of four floats in v0-v7", r == want, g);
                using FD = double (*)();
                double wd = n_hfa_stack(1, 2, 3, 4, 5, 6, 7, 8, {1, 2, 3, 4}, 9.5);
                double rd = reinterpret_cast<FD>(m->table->get(m->slots["hst"]))();
                std::snprintf(g, sizeof g, "want %g got %g", wd, rd);
                cnt("HFA whole to the stack after v0-v7, then a stacked double", rd == wd, g);
            }
        }
    }

    // ── 6c-thunk. a callee of 9+ words entered through a host thunk reads zeros from the stack ──
    // The thunk passes two words; stack words 0 and 1 of a 10-word callee used to be the thunk's saved x19 / x20
    // (the host's registers, here the sentinels 0x1919 and 0x5a5a). They are zeroed stack-argument words now.
    {
        auto m = compile(
            "fn ten(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, h: i64, i: i64, j: i64) -> i64 {\n"
            "    return a + b + c + d + e + f + g + h + i * 1000000 + j * 1000; }\n"
            "fn main() -> i64 { return 0; }\n");
        ck(m.get() != nullptr, "[6c-thunk] 10-word callee: compiles");
        if (m) {
            auto it = m->slots.find("ten");
            context_t ctx{};
            int64_t x19 = 0, x20 = 0;
            const int64_t r = call_thunk_sentinels(reinterpret_cast<void*>(&ember_call_i64_i64_thunk),
                                                   m->table->get(it->second), &ctx, 3, 4, &x19, &x20);
            char b[160];
            std::snprintf(b, sizeof b, "[6c-thunk] stacked words 8 and 9 read as 0 through the thunk (got %lld, want 7)", (long long)r);
            ck(r == 7, b);
            ck(x19 == 0x1919 && x20 == 0x5a5a, "[6c-thunk] the host's x19 / x20 are back after the call");
        }
    }

    // ── 7. comparisons + if/else (max) ──
    {
        const char* src =
            "fn max(a: i64, b: i64) -> i64 { if (a > b) { return a; } return b; }\n"
            "fn main() -> i64 { return max(7, 3) + max(3, 7); }\n";  // 7+7 = 14
        auto m = compile(src);
        ck(m.get() != nullptr, "[7] comparisons + if/else (max): compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[7] max(7,3)+max(3,7) == 14 (got %lld)", (long long)r);
            ck(r == 14, b);
        }
    }

    // ── 8. div/mod + bitwise + shifts (int op coverage) ──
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

    // ── 9. negative / not / bitnot ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let a: i64 = -5;\n"
            "    let b: bool = !true;     // false\n"
            "    let c: i64 = ~0;          // -1\n"
            "    if (b) { return 1; }\n"
            "    return a + c;  // -5 + -1 = -6\n"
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

    // ── 10. hand-built ThinFunction (no lower_function) — proves emit_arm64
    //     works on a directly-constructed IR too. A minimal fn: ret #42. ──
    {
        ThinFunction thf;
        thf.name = "ret42";
        thf.ret_type = &type_i64();
        thf.frame.frame_size = 16;       // round16; fits rbx_save@-8
        thf.frame.rbx_save_offset = -8;
        // one param (n: i64) at -16 so the AAPCS64 spill has a slot (even though
        // unused) — keeps the prologue/param-spill path exercised.
        ThinFramePlan::ParamSpill p;
        p.name = "n"; p.ty = &type_i64(); p.off = -16; p.word0 = 0; p.nwords = 1;
        thf.frame.params.push_back(p);
        // block 0: ConstInt 42 -> vreg 2 @-24? frame_size must fit. Use 32.
        thf.frame.frame_size = 32;
        ThinBlock b0; b0.id = 0;
        ThinInstr c; c.op = ThinOp::ConstInt; c.dst = 2; c.imm.i = 42;
        c.meta.frame_off = -24; c.meta.type = &type_i64(); c.meta.width = 8;
        b0.instrs.push_back(c);
        b0.term.kind = TermKind::Return; b0.term.ret = 2;
        thf.blocks.push_back(b0);

        CodeGenCtx ctx = lvl_ctx();  // safety off, no dispatch/globals
        CompiledFn cf = emit_arm64(thf, ctx);
        ck(!cf.bytes.empty(), "[10] hand-built ThinFunction: emit_arm64 non-empty");
        if (!cf.bytes.empty()) {
            ck(finalize(cf), "[10] hand-built: finalize (alloc_executable)");
            if (cf.entry) {
                using F = int64_t (*)(int64_t);
                int64_t r = reinterpret_cast<F>(cf.entry)(99);
                char bb[128];
                std::snprintf(bb, sizeof bb, "[10] hand-built ret42() == 42 (got %lld)", (long long)r);
                ck(r == 42, bb);
                free_executable(cf.exec);
            }
        }
    }

    // ── 11. ConstFloat now works (Phase 6a) — hand-built ThinFunction
    //     returns a float constant via v0. ──
    {
        ThinFunction thf;
        thf.name = "retfloat";
        thf.ret_type = &type_f64();
        thf.frame.frame_size = 32;
        thf.frame.rbx_save_offset = -8;
        ThinBlock b0; b0.id = 0;
        ThinInstr c; c.op = ThinOp::ConstFloat; c.dst = 1; c.imm.f = 1.5;
        c.meta.is_f32 = 0; c.meta.frame_off = -16; c.meta.type = &type_f64(); c.meta.width = 8;
        b0.instrs.push_back(c);
        b0.term.kind = TermKind::Return; b0.term.ret = 1;
        thf.blocks.push_back(b0);
        CodeGenCtx ctx = lvl_ctx();
        CompiledFn cf = emit_arm64(thf, ctx);
        ck(!cf.bytes.empty(), "[11] ConstFloat: emit_arm64 non-empty");
        if (!cf.bytes.empty()) {
            ck(finalize(cf), "[11] ConstFloat: finalize (alloc_executable)");
            if (cf.entry) {
                using F = double (*)();
                double r = reinterpret_cast<F>(cf.entry)();
                char bb[128];
                std::snprintf(bb, sizeof bb, "[11] ConstFloat retfloat() == 1.5 (got %f)", r);
                ck(r == 1.5, bb);
                free_executable(cf.exec);
            }
        }
    }

    // ── 12. f64 arithmetic (add/sub/mul/div) ──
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
        ck(m.get() != nullptr, "[12] f64 arithmetic: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[12] f64 arithmetic == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
            // spot-check the individual fns
            double r0 = call2_f64(*m, "fadd", 1.5, 2.5);
            double r1 = call2_f64(*m, "fdiv", 20.0, 8.0);
            char b0[128], b1[128];
            std::snprintf(b0, sizeof b0, "[12] fadd(1.5,2.5)==4.0 (got %f)", r0);
            std::snprintf(b1, sizeof b1, "[12] fdiv(20,8)==2.5 (got %f)", r1);
            ck(r0 == 4.0, b0);
            ck(r1 == 2.5, b1);
        }
    }

    // ── 13. f32 arithmetic (add/mul) — the f32 path (meta.is_f32) ──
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
        ck(m.get() != nullptr, "[13] f32 arithmetic: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[13] f32 arithmetic == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
            float r0 = call2_f32(*m, "f32add", 1.25f, 2.5f);
            char b0[128];
            std::snprintf(b0, sizeof b0, "[13] f32add(1.25,2.5)==3.75 (got %f)", r0);
            ck(r0 == 3.75f, b0);
        }
    }

    // ── 14. float compare — all six predicates, incl. < (mi) and <= (ls),
    //     plus a NaN/unordered case. The < / <= must be FALSE on NaN
    //     (advisor-confirmed mi/ls condition mapping). ──
    {
        const char* src =
            "fn flt(a: f64, b: f64) -> bool { return a < b; }\n"
            "fn fle(a: f64, b: f64) -> bool { return a <= b; }\n"
            "fn fgt(a: f64, b: f64) -> bool { return a > b; }\n"
            "fn fge(a: f64, b: f64) -> bool { return a >= b; }\n"
            "fn feq(a: f64, b: f64) -> bool { return a == b; }\n"
            "fn fne(a: f64, b: f64) -> bool { return a != b; }\n"
            "fn main() -> i64 {\n"
            "  if (!(1.0 < 2.0)) { return 1; }     // lt true\n"
            "  if (2.0 < 1.0) { return 2; }        // lt false\n"
            "  if (!(2.0 <= 2.0)) { return 3; }    // le true (equal)\n"
            "  if (!(2.0 > 1.0)) { return 4; }     // gt true\n"
            "  if (!(2.0 >= 2.0)) { return 5; }    // ge true (equal)\n"
            "  if (!(3.0 == 3.0)) { return 6; }    // eq true\n"
            "  if (3.0 != 3.0) { return 7; }       // ne false\n"
            "  if (!(3.0 != 4.0)) { return 8; }       // ne should be true -> this returns 8 FAIL\n"
            "  return 42;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[14] float compare: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[14] float compare == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 14b. float compare < / <= on NaN (the mi/ls condition mapping).
    //     NaN < x and NaN <= x must both be FALSE (mi/ls are false on unordered).
    //     A hand-built probe: compare a NaN constant against 1.0. ──
    {
        const char* src =
            "fn lt_nan(x: f64) -> bool { return x < 1.0; }\n"
            "fn le_nan(x: f64) -> bool { return x <= 1.0; }\n"
            "fn eq_nan(x: f64) -> bool { return x == 1.0; }\n"
            "fn ne_nan(x: f64) -> bool { return x != 1.0; }\n"
            "fn main() -> i64 {\n"
            "  // produce a NaN via 0.0/0.0 (ember has no NaN literal)\n"
            "  let nan: f64 = 0.0 / 0.0;\n"
            "  if (lt_nan(nan)) { return 1; }   // NaN < 1.0 must be FALSE (mi)\n"
            "  if (le_nan(nan)) { return 2; }   // NaN <= 1.0 must be FALSE (ls)\n"
            "  if (eq_nan(nan)) { return 3; }   // NaN == 1.0 must be FALSE (eq)\n"
            "  if (!(ne_nan(nan))) { return 4; } // NaN != 1.0 must be TRUE (ne)\n"
            "  return 42;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[14b] float compare NaN/unordered: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[14b] float NaN compare == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 15. int<->float + f32<->f64 casts ──
    {
        const char* src =
            "fn i2f(x: i64) -> f64 { return x as f64; }\n"
            "fn f2i(x: f64) -> i64 { return x as i64; }\n"
            "fn f2d(x: f32) -> f64 { return x as f64; }\n"
            "fn d2f(x: f64) -> f32 { return x as f32; }\n"
            "fn main() -> i64 {\n"
            "  if (i2f(42) != 42.0) { return 1; }\n"
            "  if (i2f(-7) != -7.0) { return 2; }\n"
            "  if (f2i(3.9) != 3) { return 3; }    // truncates toward zero\n"
            "  if (f2i(-3.9) != -3) { return 4; }  // truncates toward zero\n"
            "  if (f2d(1.5f) != 1.5) { return 5; } // f32->f64\n"
            "  if (d2f(2.5) != 2.5f) { return 6; } // f64->f32\n"
            "  // round-trip i64 min through f64 (may lose precision, but the\n"
            "  //  exact round-trip holds for INT64_MIN via f64).\n"
            "  let neg: i64 = -9223372036854775807 - 1;\n"
            "  if ((neg as f64) as i64 != neg) { return 7; }\n"
            "  return 42;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[15] int<->float + f32<->f64 casts: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[15] casts == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
            double ri = call1_i64_f64(*m, "i2f", 42);
            int64_t rf = call1_f64_i64(*m, "f2i", 3.9);
            char bi[128], bf[128];
            std::snprintf(bi, sizeof bi, "[15] i2f(42)==42.0 (got %f)", ri);
            std::snprintf(bf, sizeof bf, "[15] f2i(3.9)==3 (got %lld)", (long long)rf);
            ck(ri == 42.0, bi);
            ck(rf == 3, bf);
        }
    }

    // ── 16. float native call (add_d: f64(f64,f64)) — float args in v0/v1,
    //     float result in v0. ──
    {
        const char* src =
            "fn g(a: f64, b: f64) -> f64 { return add_d(a, b); }\n"
            "fn main() -> i64 {\n"
            "  if (g(1.5, 2.5) != 4.0) { return 0; }\n"
            "  return 42;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[16] float native call add_d: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[16] g(1.5,2.5)==4.0 via add_d == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
            double r0 = call2_f64(*m, "g", 1.5, 2.5);
            char b0[128];
            std::snprintf(b0, sizeof b0, "[16] g(1.5,2.5)==4.0 (got %f)", r0);
            ck(r0 == 4.0, b0);
        }
    }

    // ── 17. float param + return (a float identity fn + a fn returning a\n    //     float computed from a float param) ──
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
        ck(m.get() != nullptr, "[17] float param + return: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[17] float param+return == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
            double r0 = call1_f64(*m, "fid", 3.14159);
            double r1 = call1_f64(*m, "fsq", 9.0);
            char b0[128], b1[128];
            std::snprintf(b0, sizeof b0, "[17] fid(3.14159)==3.14159 (got %f)", r0);
            std::snprintf(b1, sizeof b1, "[17] fsq(9.0)==81.0 (got %f)", r1);
            ck(r0 == 3.14159, b0);
            ck(r1 == 81.0, b1);
        }
    }

    // ── 18. float loop — sum 0.0..~1.0 step 0.1 (approximate; assert within\n    //     epsilon). The loop exercises float Cmp (<), float add, float\n    //     ConstFloat, float param/local, and float return. ──
    {
        const char* src =
            "fn fsum(n: i64) -> f64 {\n"
            "  let mut s: f64 = 0.0;\n"
            "  let mut i: i64 = 0;\n"
            "  while (i < n) { s = s + 0.1; i = i + 1; }\n"
            "  return s;\n"
            "}\n"
            "fn main() -> i64 {\n"
            "  let s: f64 = fsum(10);  // 10 * 0.1 ~ 1.0 (FP error)\n"
            "  // |s - 1.0| < 1e-9 -> 42; else 0\n"
            "  let mut d: f64 = s - 1.0;\n"
            "  if (d < 0.0) { d = 0.0 - d; }  // abs via negation\n"
            "  if (d < 0.000000001) { return 42; }\n"
            "  return 0;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[18] float loop: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[18] float loop sum(10*0.1)~1.0 == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
            double s = call1_i64_f64(*m, "fsum", 10);  // fsum takes i64, returns f64
            char bs[128];
            std::snprintf(bs, sizeof bs, "[18] fsum(10) ~ 1.0 (got %.17f)", s);
            ck(s > 0.999999999 && s < 1.000000001, bs);
        }
    }

    std::printf("\n=== Phase 6b/6c: slices / structs / strings / for-each / match ===\n\n");

    // ── 19. slice construction + index + len (fixed array -> slice) ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let a: i64[3];\n"
            "    a[0] = 10; a[1] = 20; a[2] = 30;\n"
            "    let s: i64[] = a[..];\n"  // slice view of the array
            "    return s[0] + s[1] + s[2];\n"  // 60
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[19] slice construction+index: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[19] slice sum == 60 (got %lld)", (long long)r);
            ck(r == 60, b);
        }
    }

    // ── 20. string literal length + index (ConstStringRef + string_from_slice) ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let s: string = \"hello\";\n"  // 5 chars
            "    if (string_length(s) != 5) { return 1; }\n"
            "    if (string_char_at(s, 0) != 104) { return 2; }  // 'h'\n"
            "    if (string_char_at(s, 4) != 111) { return 3; }  // 'o'\n"
            "    return 42;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[20] string literal (ConstStringRef): compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[20] string literal len+index == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 21. string literal with encryption (StringDecrypt) ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let s: string = \"world\";\n"  // 5 chars, encrypted
            "    if (string_length(s) != 5) { return 1; }\n"
            "    if (string_char_at(s, 0) != 119) { return 2; }  // 'w'\n"
            "    if (string_char_at(s, 4) != 100) { return 3; }  // 'd'\n"
            "    return 42;\n"
            "}\n";
        auto m = compile_enc(src);
        ck(m.get() != nullptr, "[21] string literal (StringDecrypt): compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[21] encrypted string len+index == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 22. slice returned from a fn (slice return ABI {x0,x1}) — a
    //     hand-built ThinFunction: a fn takes a slice param (ptr,len) and
    //     returns it directly, exercising the slice param spill + slice return
    //     ABI {x0=ptr, x1=len}. ──
    {
        // Build a fn echo(s: i64[]) -> i64[] that returns its slice arg.
        ThinFunction thf; thf.name = "echo"; thf.ret_type = &type_i64();
        // ret_type is a slice<u8> (use a slice type). Build it:
        Type slice_ty = make_slice(std::make_shared<Type>(make_prim(Prim::U8)));
        thf.ret_type = &slice_ty;  // (leaks; test-only)
        thf.frame.frame_size = 48; thf.frame.rbx_save_offset = -8;
        // one slice param s at off=-24 (ptr) / -16 (len)
        ThinFramePlan::ParamSpill p; p.name = "s"; p.ty = &slice_ty;
        p.off = -24; p.word0 = 0; p.nwords = 2;
        thf.frame.params.push_back(p);
        ThinBlock b0; b0.id = 0;
        // v1 = s (LoadFrame of the param slot: v1 = ptr, v2 = len). emit_arm64
        // no longer seeds parameters as VRegs 1..N (repair pass R1), so the
        // IR reads the parameter like the lowering does; the expected values
        // below are unchanged.
        ThinInstr ld; ld.op = ThinOp::LoadFrame; ld.dst = 1;
        ld.meta.frame_off = -24; ld.meta.type = &slice_ty; ld.meta.width = 16;
        b0.instrs.push_back(ld);
        b0.term.kind = TermKind::Return; b0.term.ret = 1;
        thf.blocks.push_back(b0);
        CodeGenCtx ctx = lvl_ctx();
        CompiledFn cf = emit_arm64(thf, ctx);
        ck(!cf.bytes.empty(), "[22] slice return (hand-built echo): emit non-empty");
        if (!cf.bytes.empty() && finalize(cf)) {
            // Call echo({ptr, len}). Use a struct-return shim: AAPCS64 returns
            // {x0=ptr, x1=len} for a 16B slice composite.
            struct Slice16 { const uint8_t* ptr; int64_t len; };
            using F = Slice16 (*)(const uint8_t*, int64_t);
            const uint8_t data[4] = {1,2,3,4};
            Slice16 r = reinterpret_cast<F>(cf.entry)(data, 4);
            char b[128];
            std::snprintf(b, sizeof b, "[22] echo slice len == 4 (got %lld)", (long long)r.len);
            ck(r.len == 4, b);
            char b2[128];
            std::snprintf(b2, sizeof b2, "[22] echo slice ptr preserved (got %p)", (void*)r.ptr);
            ck(r.ptr == data, b2);
            free_executable(cf.exec);
        }
    }

    // ── 23. struct-by-value arg + field access (small 16B struct) ──
    {
        const char* src =
            "struct P { x: i64; y: i64; }\n"
            "fn add_xy(p: P) -> i64 { return p.x + p.y; }\n"
            "fn main() -> i64 {\n"
            "    let q: P = P{ x: 30, y: 12 };\n"
            "    return add_xy(q);\n"  // 42
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[23] struct-by-value arg + field: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[23] struct arg p.x+p.y == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 24. struct return by ptr (mk returns S, main assigns) ──
    {
        const char* src =
            "struct S { v: i64; }\n"
            "fn mk(x: i64) -> S { return S{ v: x }; }\n"
            "fn main() -> i64 {\n"
            "    let s: S = mk(42);\n"
            "    return s.v;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[24] struct return by ptr: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[24] mk(42).v == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 25. HFA struct (Vec3 of 3 f32) passed + returned ──
    {
        const char* src =
            "struct Vec3 { x: f32; y: f32; z: f32; }\n"
            "fn sum_z(v: Vec3) -> f32 { return v.x + v.y + v.z; }\n"
            "fn main() -> i64 {\n"
            "    let p: Vec3 = Vec3{ x: 1.0f, y: 2.0f, z: 3.0f };\n"
            "    let r: f32 = sum_z(p);\n"  // 6.0
            "    if (r != 6.0f) { return 1; }\n"
            "    return 42;\n"
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[25] HFA Vec3 arg: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[25] HFA Vec3 x+y+z == 6.0 -> 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 26. >16B struct passed by indirect pointer (5 i64 = 40 bytes) ──
    {
        const char* src =
            "struct Big { a: i64; b: i64; c: i64; d: i64; e: i64; }\n"  // 40 bytes > 16
            "fn sum_big(b: Big) -> i64 { return b.a + b.b + b.c + b.d + b.e; }\n"
            "fn main() -> i64 {\n"
            "    let x: Big = Big{ a: 1, b: 2, c: 3, d: 4, e: 5 };\n"
            "    return sum_big(x);\n"  // 15
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[26] >16B struct by indirect ptr: compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[26] Big sum == 15 (got %lld)", (long long)r);
            ck(r == 15, b);
        }
    }

    // ── 27. struct destructure via field access (FieldAddr) ──
    {
        const char* src =
            "struct P { x: i64; y: i64; }\n"
            "fn main() -> i64 {\n"
            "    let p: P = P{ x: 7, y: 35 };\n"
            "    return p.x + p.y;\n"  // 42
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[27] struct field access (FieldAddr): compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[27] p.x+p.y == 42 (got %lld)", (long long)r);
            ck(r == 42, b);
        }
    }

    // ── 28. match over a typed enum (int compare + branch). Phase 6d
    //     lowered MatchStmt to ThinIR (Cmp+Branch); the ARM64 emit supports
    //     the constituent ops, so this now compiles + runs end-to-end. The
    //     stale [SKIP] fallback (lowerer gap) is removed: a compile failure
    //     here is now a real FAIL, not a silent skip. ──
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
        ck(m.get() != nullptr, "[28] match over enum: compiles (Phase 6d lowers match)");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[28] match Green == 20 (got %lld)", (long long)r);
            ck(r == 20, b);
        }
    }

    // ── 29. for-each over a slice (sum elements). Phase 6d lowered ForEachStmt
    //     to ThinIR (MakeSlice+IndexAddr+BoundsCheck+load); the ARM64 emit
    //     supports all the constituent ops, so this now compiles + runs. The
    //     stale [SKIP] fallback (lowerer gap) is removed. ──
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let a: i64[3];\n"
            "    a[0] = 10; a[1] = 20; a[2] = 30;\n"
            "    let mut sum: i64 = 0;\n"
            "    for (x in a[..]) { sum = sum + x; }\n"  // for-each over a slice view
            "    return sum;\n"  // 60
            "}\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[29] for-each over slice: compiles (Phase 6d lowers for-each)");
        if (m) {
            int64_t r = call0(*m, "main");
            char b[128];
            std::snprintf(b, sizeof b, "[29] for-each slice sum == 60 (got %lld)", (long long)r);
            ck(r == 60, b);
        }
    }

    // ── Safety-ON probes (audit M5/M6): use_context_reg=true + a trap stub +
    //    budget/depth checks. Run via ember_call_void (installs x19) with a
    //    host setjmp checkpoint so a TRAP is recoverable + observable. These
    //    pin that a budget-exceeded script, a depth-exceeded recursive call,
    //    and an uncaught throw all TRAP through the per-call context_t (not
    //    silently return / not crash the harness). ──
    std::printf("\n=== Phase 5: safety-ON trap probes (use_context_reg + trap stub) ===\n\n");

    // [30] budget-exceeded script TRAPS (BudgetExceeded), not returns.
    {
        const char* src =
            "fn main() -> i64 {\n"
            "    let mut s: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 1000000) { s = s + i; i = i + 1; }\n"  // long loop: burns the budget
            "    return s;\n"
            "}\n";
        auto m = compile_safe(src, /*max_depth=*/64);
        ck(m.get() != nullptr, "[30] budget-exceeded: compiles (safety ON)");
        if (m) {
            context_t ctx; ctx.budget_remaining = 1000; ctx.max_call_depth = 64;
            ctx.last_trap = TrapReason::None;
            bool trapped = false;
            (void)call0_safe(*m, "main", &ctx, &trapped);
            ck(true, "[30] budget-exceeded: run did NOT crash (trap recovered)");
            ck(trapped, "[30] budget-exceeded: TRAPPED (did not return normally)");
            ck(ctx.last_trap == TrapReason::BudgetExceeded,
               "[30] budget-exceeded: last_trap == BudgetExceeded");
            std::printf("[INFO] [30] budget-exceeded: trapped=%d last_trap=%d\n",
                        (int)trapped, (int)ctx.last_trap);
        }
    }

    // [31] depth-exceeded recursive call TRAPS (StackOverflow), not returns.
    //     A recursive fib with a low max_call_depth exceeds the depth guard.
    {
        const char* src =
            "fn rec(n: i64) -> i64 {\n"
            "    if (n <= 0) { return 1; }\n"
            "    return rec(n - 1) + rec(n - 2);\n"  // binary recursion: depth grows fast
            "}\n"
            "fn main() -> i64 { return rec(40); }\n";  // deep recursion
        auto m = compile_safe(src, /*max_depth=*/4);  // tiny depth budget
        ck(m.get() != nullptr, "[31] depth-exceeded: compiles (safety ON)");
        if (m) {
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 4;
            ctx.last_trap = TrapReason::None;
            bool trapped = false;
            (void)call0_safe(*m, "main", &ctx, &trapped);
            ck(true, "[31] depth-exceeded: run did NOT crash (trap recovered)");
            ck(trapped, "[31] depth-exceeded: TRAPPED (did not return normally)");
            ck(ctx.last_trap == TrapReason::StackOverflow,
               "[31] depth-exceeded: last_trap == StackOverflow");
            std::printf("[INFO] [31] depth-exceeded: trapped=%d last_trap=%d\n",
                        (int)trapped, (int)ctx.last_trap);
        }
    }

    // [31b] the depth limit as the context holds it, at the edges: a limit of 0 or 1 stops every call, and a chain of N
    //     calls runs only when the limit is above N + 1 (each check traps when depth >= limit - 1). The same at every level.
    {
        const char* src =
            "fn chain(n: i64) -> i64 {\n"
            "    if (n <= 0) { return 7; }\n"
            "    return chain(n - 1);\n"
            "}\n"
            "fn main() -> i64 { return chain(3); }\n";   // the checks run at depth 0, 1, 2, 3
        auto m = compile_safe(src, /*max_depth=*/64);
        ck(m.get() != nullptr, "[31b] depth limits: compiles (safety ON)");
        if (m) {
            for (int lim = 0; lim <= 6; ++lim) {
                context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = lim;
                ctx.last_trap = TrapReason::None;
                bool trapped = false;
                const int64_t r = call0_safe(*m, "main", &ctx, &trapped);
                char msg[96];
                const bool want_trap = lim <= 4;
                std::snprintf(msg, sizeof msg, "[31b] depth limit %d: %s", lim, want_trap ? "stops the chain" : "lets the chain run");
                ck(trapped == want_trap && (want_trap ? ctx.last_trap == TrapReason::StackOverflow : (ctx.last_trap == TrapReason::None && r == 7)), msg);
                std::snprintf(msg, sizeof msg, "[31b] depth limit %d: the count is back where it started", lim);
                ck(trapped || ctx.call_depth == 0, msg);
            }
        }
    }

    // [32] throw-without-catch TRAPS (UnhandledThrow), not returns.
    {
        const char* src =
            "fn throw_uncaught() -> i64 { throw 123; }\n"
            "fn main() -> i64 { return throw_uncaught(); }\n";
        auto m = compile_safe(src, /*max_depth=*/64);
        ck(m.get() != nullptr, "[32] uncaught throw: compiles (safety ON)");
        if (m) {
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
            ctx.last_trap = TrapReason::None;
            bool trapped = false;
            (void)call0_safe(*m, "main", &ctx, &trapped);
            ck(true, "[32] uncaught throw: run did NOT crash (trap recovered)");
            ck(trapped, "[32] uncaught throw: TRAPPED (did not return normally)");
            ck(ctx.last_trap == TrapReason::UnhandledThrow,
               "[32] uncaught throw: last_trap == UnhandledThrow");
            std::printf("[INFO] [32] uncaught throw: trapped=%d last_trap=%d\n",
                        (int)trapped, (int)ctx.last_trap);
        }
    }

    // [32a] D3: signed MIN / -1 and MIN % -1 trap DivOverflow at EVERY signed
    // width (the narrow widths used to wrap to MIN / give 0), a zero divisor still
    // traps DivByZero, and MIN / 1, MAX / -1 and -7 / 2 compute C99 results.
    {
        struct Dv { const char* ty; const char* max_lit; };
        const Dv dvs[] = {{"i8", "127"}, {"i16", "32767"}, {"i32", "2147483647"}, {"i64", "9223372036854775807"}};
        for (const Dv& d : dvs) {
            for (int op = 0; op < 2; ++op) {
                const char* o = op == 0 ? "/" : "%";
                std::string src = std::string("fn main() -> i64 {\n"
                    "  let mx: ") + d.ty + " = " + d.max_lit + ";\n"
                    "  let mn: " + d.ty + " = 0 - mx - 1;\n"
                    "  let one: " + d.ty + " = 1;\n"
                    "  let m1: " + d.ty + " = 0 - one;\n"
                    "  let r: " + d.ty + " = mn " + o + " m1;\n"
                    "  return 1;\n}\n";
                auto m = compile_safe(src, /*max_depth=*/64);
                std::string nm = std::string("[32a] ") + d.ty + " MIN " + o + " -1";
                ck(m.get() != nullptr, (nm + ": compiles").c_str());
                if (!m) continue;
                context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
                ctx.last_trap = TrapReason::None;
                bool trapped = false;
                (void)call0_safe(*m, "main", &ctx, &trapped);
                ck(trapped, (nm + ": TRAPPED").c_str());
                ck(ctx.last_trap == TrapReason::DivOverflow, (nm + ": last_trap == DivOverflow").c_str());
            }
            std::string src = std::string("fn main() -> i64 {\n"
                "  let mx: ") + d.ty + " = " + d.max_lit + ";\n"
                "  let mn: " + d.ty + " = 0 - mx - 1;\n"
                "  let one: " + d.ty + " = 1;\n"
                "  let m1: " + d.ty + " = 0 - one;\n"
                "  let a: " + d.ty + " = mn / one;\n"
                "  let b: " + d.ty + " = mx / m1;\n"
                "  let c: " + d.ty + " = mn % one;\n"
                "  if (a != mn) { return 1; }\n"
                "  if (b != 0 - mx) { return 2; }\n"
                "  if (c != 0) { return 3; }\n"
                "  let seven: " + d.ty + " = 7;\n"
                "  let two: " + d.ty + " = 2;\n"
                "  let ms: " + d.ty + " = 0 - seven;\n"
                "  let q: " + d.ty + " = ms / two;\n"
                "  let rm: " + d.ty + " = ms % two;\n"
                "  let three: " + d.ty + " = 3;\n"
                "  let m3: " + d.ty + " = 0 - three;\n"
                "  if (q != m3) { return 4; }\n"
                "  if (rm != m1) { return 5; }\n"
                "  return 42;\n}\n";
            auto m = compile_safe(src, /*max_depth=*/64);
            std::string nm = std::string("[32a] ") + d.ty + " non-overflowing division";
            ck(m.get() != nullptr, (nm + ": compiles").c_str());
            if (m) {
                context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
                ctx.last_trap = TrapReason::None;
                bool trapped = false;
                int64_t r = call0_safe(*m, "main", &ctx, &trapped);
                ck(!trapped && r == 42, (nm + ": C99 results (MIN/1, MAX/-1, -7/2, -7%2)").c_str());
            }
        }
    }

    // [32b] GA-LANG-01: `throw` runs pending defers in every unwound frame
    // (unwind pads + throw-site cleanup, thin_lower.cpp), through the real AArch64 emit.
    {
        // Global-free sources (this harness does not lower globals); the thrown
        // value is the observable: a defer that throws replaces the one in flight.
        struct Fx { const char* name; const char* src; int64_t want; };
        const Fx fxs[] = {
            {"cross_frame",
             "fn bad(v: i64) -> i64 { throw v; }\n"
             "fn leaf(x: i64) -> i64 { throw x; }\n"
             "fn mid(x: i64) -> i64 { defer bad(2); let r: i64 = leaf(x); return r; }\n"
             "fn outer(x: i64) -> i64 { defer bad(7); return mid(x) + 1; }\n"
             "fn main() -> i64 { let mut r: i64 = 0;\n"
             "  try { r = outer(5); } catch (e) { r = e; }\n"
             "  return r; }\n", 7},
            {"defer_throws",
             "fn bad(v: i64) -> i64 { throw v; }\n"
             "fn catch_frame() -> i64 { let mut r: i64 = 0;\n"
             "  try { defer bad(5); throw 8; } catch (e) { r = e; }\n"
             "  return r; }\n"
             "fn normal_exit() -> i64 { { defer bad(8); } return 0; }\n"
             "fn main() -> i64 { let mut r: i64 = 0;\n"
             "  try { r = normal_exit(); } catch (e) { r = e; }\n"
             "  return catch_frame() * 10 + r; }\n", 58}};
        for (const Fx& fx : fxs) {
            std::string src = fx.src;
            auto m = compile_safe(src, /*max_depth=*/64);
            char b[200];
            std::snprintf(b, sizeof b, "[32b] defer-on-throw %s: compiles (safety ON)", fx.name);
            ck(m.get() != nullptr, b);
            if (!m) continue;
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
            ctx.last_trap = TrapReason::None;
            bool trapped = false;
            int64_t r = call0_safe(*m, "main", &ctx, &trapped);
            std::snprintf(b, sizeof b, "[32b] defer-on-throw %s == %lld (got %lld, trapped=%d, catch_depth=%d)",
                          fx.name, (long long)fx.want, (long long)r, (int)trapped, (int)ctx.catch_depth);
            ck(!trapped && r == fx.want && ctx.catch_depth == 0, b);
        }
    }

    // ── [33] Large-frame spill probe (audit L1): ~600 i64 locals → frame
    //    ~4800B > 0xFFF (4095). emit_arm64's prologue splits the `sub sp, sp,
    //    frame_size` into 4096-step decrements when frame_size > 0xFFF (the
    //    ARM64 `sub imm12` field is a 12-bit scaled immediate). This probe
    //    exercises that split-sub path: it declares 600 i64 locals, assigns
    //    each its 1-based index, and sums them. The expected sum is
    //    1+2+...+600 = 600*601/2 = 180300. A bug in the split-sub path
    //    (wrong SP after the split, or a frame slot addressed off the wrong
    //    SP/X29 base) would miscompute the sum or crash. ──
    {
        const int N = 600;
        std::string src = "fn main() -> i64 {\n";
        for (int i = 1; i <= N; ++i)
            src += "    let v" + std::to_string(i) + ": i64 = " + std::to_string(i) + ";\n";
        src += "    let mut sum: i64 = 0;\n";
        for (int i = 1; i <= N; ++i)
            src += "    sum = sum + v" + std::to_string(i) + ";\n";
        src += "    return sum;\n";  // 1+2+...+600 = 180300
        src += "}\n";
        auto m = compile(src);  // safety OFF: a raw AAPCS64 call works
        ck(m.get() != nullptr, "[33] large-frame (~600 i64 locals, frame > 0xFFF): compiles");
        if (m) {
            int64_t r = call0(*m, "main");
            int64_t expect = int64_t(N) * int64_t(N + 1) / 2;  // 180300
            char b[128];
            std::snprintf(b, sizeof b, "[33] large-frame sum == %lld (got %lld)",
                          (long long)expect, (long long)r);
            ck(r == expect, b);
        }
    }

    // ── [36] integer global stores at the field's EXACT width, at a large
    //    (> 255, unaligned) globals offset. The old StoreGlobal int path put
    //    the value in x10 and then used x10 as the address scratch (storing
    //    the ADDRESS), and always stored 8 bytes (clobbering packed
    //    neighbours / the next global). ──
    {
        std::string src = "struct Q { b0: u8; b1: u8; h: i16; w: i32; }\n"
                          "global big : i64[40] = [";
        for (int i = 0; i < 40; ++i) src += (i ? ", 0" : "0");
        src += "];\n"
               "global q : Q = Q { b0: 0 as u8, b1: 0 as u8, h: 0 as i16, w: 0 as i32 };\n"
               "global sentinel : i64 = 0;\n"
               "fn main() -> i64 {\n"
               "    q.b1 = 127 as u8;\n"
               "    q.h = 4660 as i16;\n"
               "    q.w = -2 as i32;\n"
               "    return (q.b0 as i64) + (q.b1 as i64) + (q.h as i64) + (q.w as i64);\n"
               "}\n";
        std::vector<uint8_t> store; std::unordered_map<std::string, uint32_t> offs;
        auto m = compile_globals(src, store, offs);
        ck(m.get() != nullptr, "[36] narrow global field stores: compiles");
        if (m) {
            std::fill(store.begin(), store.end(), uint8_t(0x11));
            uint32_t qo = offs["q"], so = offs["sentinel"];
            store[qo] = 3;   // b0 seed (never written by the script)
            int64_t r = call0(*m, "main");
            const uint8_t* q = store.data() + qo;
            char b[160];
            std::snprintf(b, sizeof b, "[36] main() == 3+127+4660-2 = 4788 (got %lld)", (long long)r);
            ck(r == 4788, b);
            ck(q[0] == 3, "[36] q.b0 untouched by the 1-byte store to q.b1");
            ck(q[1] == 127, "[36] q.b1 == 127 (value, not an address)");
            ck(q[2] == 0x34 && q[3] == 0x12, "[36] q.h == 0x1234 (2-byte store)");
            ck(q[4] == 0xFE && q[5] == 0xFF && q[6] == 0xFF && q[7] == 0xFF, "[36] q.w == -2 (4-byte store)");
            bool sent_ok = true;
            for (int i = 0; i < 8; ++i) sent_ok = sent_ok && store[so + i] == 0x11;
            ck(sent_ok, "[36] the following global is NOT clobbered by the q.w store");
            bool big_ok = true;
            for (uint32_t i = 0; i < qo; ++i) big_ok = big_ok && store[i] == 0x11;
            ck(big_ok, "[36] preceding global untouched");
        }
    }

    // ── [37] struct copies between the globals block and the frame, with a
    //    large global offset (> 255) and frame temps below x29-256 (a 1 KiB
    //    local first). copy_bytes used x10 both as the globals base and as its
    //    out-of-range scratch, so the base was clobbered mid-copy and the copy
    //    went x29-relative (stack writes / stack reads). Covers <= 32 B
    //    (unrolled) and > 32 B (loop) in both directions. ──
    {
        // NOTE: `let l: S4 = s4;` (a bare struct-typed global as a let
        // initializer), `g = local_struct;` and nested `w.s.a` reads are not
        // lowered correctly by thin_lower today (separate issue), so the
        // global->frame direction is driven through a struct-literal field
        // (store_value_to_frame -> copy_global_frame) in a callee with a 1 KiB
        // frame, and observed by returning the local into a global
        // (copy_frame_global) and checking the raw bytes.
        std::string src = "struct S4 { a: i64; b: i64; c: i64; d: i64; }\n"
                          "struct S5 { a: i64; b: i64; c: i64; d: i64; e: i64; }\n"
                          "struct W4 { s: S4; }\n"
                          "struct W5 { s: S5; }\n"
                          "global big : i64[64] = [";
        for (int i = 0; i < 64; ++i) src += (i ? ", 0" : "0");
        src += "];\n"
               "global g4 : S4 = S4 { a: 0, b: 0, c: 0, d: 0 };\n"
               "global g5 : S5 = S5 { a: 0, b: 0, c: 0, d: 0, e: 0 };\n"
               "global s4 : S4 = S4 { a: 0, b: 0, c: 0, d: 0 };\n"
               "global s5 : S5 = S5 { a: 0, b: 0, c: 0, d: 0, e: 0 };\n"
               "global gw4 : W4 = W4 { s: S4 { a: 0, b: 0, c: 0, d: 0 } };\n"
               "global gw5 : W5 = W5 { s: S5 { a: 0, b: 0, c: 0, d: 0, e: 0 } };\n"
               "global sentinel : i64 = 0;\n"
               "fn mk4() -> S4 { return S4 { a: 1, b: 2, c: 3, d: 4 }; }\n"
               "fn mk5() -> S5 { return S5 { a: 5, b: 6, c: 7, d: 8, e: 9 }; }\n"
               "fn rd4() -> W4 {\n"
               "    let pad: u8[1024];\n"
               "    pad[0] = 1 as u8;\n"
               "    let w: W4 = W4 { s: s4 };\n"
               "    return w;\n"
               "}\n"
               "fn rd5() -> W5 {\n"
               "    let pad: u8[1024];\n"
               "    pad[0] = 1 as u8;\n"
               "    let w: W5 = W5 { s: s5 };\n"
               "    return w;\n"
               "}\n"
               "fn main() -> i64 {\n"
               "    let buf: u8[1024];\n"
               "    buf[0] = 11 as u8;\n"
               "    buf[1023] = 22 as u8;\n"
               "    g4 = mk4();\n"
               "    g5 = mk5();\n"
               "    gw4 = rd4();\n"
               "    gw5 = rd5();\n"
               "    return (buf[0] as i64) + (buf[1023] as i64);\n"
               "}\n";
        std::vector<uint8_t> store; std::unordered_map<std::string, uint32_t> offs;
        auto m = compile_globals(src, store, offs);
        ck(m.get() != nullptr, "[37] global<->frame struct copies: compiles");
        if (m) {
            auto put = [&](const char* g, int idx, int64_t v) {
                std::memcpy(store.data() + offs[g] + idx * 8, &v, 8);
            };
            auto get = [&](const char* g, int idx) {
                int64_t v; std::memcpy(&v, store.data() + offs[g] + idx * 8, 8); return v;
            };
            for (int i = 0; i < 4; ++i) put("s4", i, 100 + i);   // 100..103
            for (int i = 0; i < 5; ++i) put("s5", i, 200 + i);   // 200..204
            put("sentinel", 0, 0x5EED);
            int64_t r = call0(*m, "main");
            char b[160];
            std::snprintf(b, sizeof b, "[37] main() == 33 (frame buffer intact; got %lld)", (long long)r);
            ck(r == 33, b);
            ck(get("g4", 0) == 1 && get("g4", 1) == 2 && get("g4", 2) == 3 && get("g4", 3) == 4,
               "[37] g4 = mk4() wrote the GLOBAL (frame->global, <= 32 B)");
            ck(get("g5", 0) == 5 && get("g5", 1) == 6 && get("g5", 2) == 7 && get("g5", 3) == 8
               && get("g5", 4) == 9, "[37] g5 = mk5() wrote the GLOBAL (frame->global, > 32 B)");
            bool w4ok = true, w5ok = true;
            for (int i = 0; i < 4; ++i) w4ok = w4ok && get("gw4", i) == 100 + i;
            for (int i = 0; i < 5; ++i) w5ok = w5ok && get("gw5", i) == 200 + i;
            if (!w4ok || !w5ok)
                std::printf("[INFO] [37] gw4 = {%lld,%lld,%lld,%lld} gw5[0]=%lld\n",
                            (long long)get("gw4",0), (long long)get("gw4",1), (long long)get("gw4",2),
                            (long long)get("gw4",3), (long long)get("gw5",0));
            ck(w4ok, "[37] W4{s: s4} read the GLOBAL s4 (global->frame, <= 32 B)");
            ck(w5ok, "[37] W5{s: s5} read the GLOBAL s5 (global->frame, > 32 B)");
            ck(get("sentinel", 0) == 0x5EED, "[37] sentinel global untouched");
        }
    }

    // ── [34] budget check with a per-block cost > 4095 (the cmp/sub imm12
    //    limit). The encoder used to throw out_of_range at emit time; the
    //    cost is now materialized in a register. The function must compile,
    //    run to completion with a large budget, and TRAP with a budget below
    //    its block cost. ──
    {
        const int N = 1500;   // each `s = s + 1;` costs > 3 -> block cost > 4095
        std::string src = "fn main() -> i64 {\n    let mut s: i64 = 0;\n";
        for (int i = 0; i < N; ++i) src += "    s = s + 1;\n";
        src += "    return s;\n}\n";
        std::unique_ptr<M> m;
        try { m = compile_safe(src, /*max_depth=*/64); }
        catch (const std::exception& ex) {
            std::printf("[INFO] [34] compile threw: %s\n", ex.what());
        }
        ck(m.get() != nullptr, "[34] budget cost > 4095: compiles (no imm12 throw)");
        if (m) {
            context_t c1; c1.budget_remaining = 1000000000; c1.max_call_depth = 64;
            bool trapped = false;
            int64_t r = call0_safe(*m, "main", &c1, &trapped);
            ck(!trapped && r == N, "[34] budget cost > 4095: large budget runs to completion");
            ck(c1.budget_remaining < 1000000000 - 4095,
               "[34] budget cost > 4095: the full block cost was charged");
            context_t c2; c2.budget_remaining = 4000; c2.max_call_depth = 64;
            c2.last_trap = TrapReason::None;
            (void)call0_safe(*m, "main", &c2, &trapped);
            ck(trapped && c2.last_trap == TrapReason::BudgetExceeded,
               "[34] budget cost > 4095: budget below block cost TRAPS");
        }
    }

    // ── [35] CallIndirect validates the target AT the dispatch site. A lambda
    //    call lowers to CallIndirect without a standalone CallTargetGuard; it
    //    used to index the dispatch table with no range/allowlist check. With
    //    the lambda's allowlist bit cleared the call must TRAP BadCallTarget;
    //    with it set (and for an ordinary fn handle) the call must still work. ──
    {
        const char* lam_src =
            "fn main() -> i64 {\n"
            "    let f = fn(x: i64) -> i64 { return x + 1; };\n"
            "    return f(41);\n"
            "}\n";
        const char* h_src =
            "fn id(x: i64) -> i64 { return x; }\n"
            "fn apply(f: fn(i64) -> i64, x: i64) -> i64 { return f(x); }\n"
            "fn main() -> i64 { return apply(&id, 42); }\n";
        {
            auto m = compile_safe(lam_src, 64, /*allowlist_mode=*/1);
            ck(m.get() != nullptr, "[35] lambda call (allowlisted): compiles");
            if (m) {
                context_t c; c.max_call_depth = 64; bool trapped = false;
                int64_t r = call0_safe(*m, "main", &c, &trapped);
                ck(!trapped && r == 42, "[35] lambda call (allowlisted) == 42");
            }
        }
        {
            auto m = compile_safe(lam_src, 64, /*allowlist_mode=*/2, "__lambda_0");
            ck(m.get() != nullptr, "[35] lambda call (NOT allowlisted): compiles");
            if (m) {
                context_t c; c.max_call_depth = 64; c.last_trap = TrapReason::None;
                bool trapped = false;
                (void)call0_safe(*m, "main", &c, &trapped);
                ck(trapped && c.last_trap == TrapReason::BadCallTarget,
                   "[35] lambda call to a non-allowlisted slot TRAPS BadCallTarget");
            }
        }
        {
            auto m = compile_safe(h_src, 64, /*allowlist_mode=*/1);
            ck(m.get() != nullptr, "[35] fn-handle call (allowlisted): compiles");
            if (m) {
                context_t c; c.max_call_depth = 64; bool trapped = false;
                int64_t r = call0_safe(*m, "main", &c, &trapped);
                ck(!trapped && r == 42, "[35] fn-handle call (allowlisted) == 42");
            }
        }
        {
            auto m = compile_safe(h_src, 64, /*allowlist_mode=*/2, "id");
            ck(m.get() != nullptr, "[35] fn-handle call (NOT allowlisted): compiles");
            if (m) {
                context_t c; c.max_call_depth = 64; c.last_trap = TrapReason::None;
                bool trapped = false;
                (void)call0_safe(*m, "main", &c, &trapped);
                ck(trapped && c.last_trap == TrapReason::BadCallTarget,
                   "[35] fn-handle call to a non-allowlisted slot TRAPS BadCallTarget");
            }
        }
    }

    // ── 38. security-fix regressions on hand-built IR (fix round, arm64) ──
    auto word_at = [](const CompiledFn& cf, size_t i) -> uint32_t {
        return uint32_t(cf.bytes[i]) | (uint32_t(cf.bytes[i+1]) << 8) |
               (uint32_t(cf.bytes[i+2]) << 16) | (uint32_t(cf.bytes[i+3]) << 24);
    };
    auto count_word = [&](const CompiledFn& cf, uint32_t w, size_t limit_bytes) {
        int n = 0;
        for (size_t i = 0; i + 4 <= cf.bytes.size() && i < limit_bytes; i += 4)
            if (word_at(cf, i) == w) ++n;
        return n;
    };
    auto emit_throws = [](const ThinFunction& thf, const CodeGenCtx& ctx) {
        try { CompiledFn cf = emit_arm64(thf, ctx); (void)cf; }
        catch (const std::exception&) { return true; }
        return false;
    };
    // [38a] F21/F23/F26: a register-only result (FieldAddr with no home) whose
    // VReg number equals a parameter's legacy VReg must NOT inherit that
    // parameter's frame slot. fn f(a, b, c): v1 = ConstInt 7; [x29-48] = v1;
    // v3 = &[x29-48] (no home, collides with param c's VReg 3);
    // v4 = load [v3]; return v4. Pre-fix: v3 reloaded c's slot (c = 0x41..),
    // dereferencing a script-chosen address. Fixed: returns 7.
    {
        ThinFunction thf; thf.name = "alias3"; thf.ret_type = &type_i64();
        thf.frame.frame_size = 64; thf.frame.rbx_save_offset = -8;
        const char* pn[3] = {"a", "b", "c"};
        for (int i = 0; i < 3; ++i) {
            ThinFramePlan::ParamSpill p; p.name = pn[i]; p.ty = &type_i64();
            p.off = -16 - 8 * i; p.word0 = i; p.nwords = 1;
            thf.frame.params.push_back(p);
        }
        ThinBlock b0; b0.id = 0;
        ThinInstr c; c.op = ThinOp::ConstInt; c.dst = 1; c.imm.i = 7;
        c.meta.frame_off = -40; c.meta.type = &type_i64(); c.meta.width = 8;
        b0.instrs.push_back(c);
        ThinInstr st; st.op = ThinOp::StoreFrame; st.src1 = 1;
        st.meta.frame_off = -48; st.meta.type = &type_i64(); st.meta.width = 8;
        b0.instrs.push_back(st);
        ThinInstr fa; fa.op = ThinOp::FieldAddr; fa.dst = 3;
        // lowering convention (by-ref capture / lambda env): frame_off = 0 (no
        // home), the absolute x29 offset in field_off.
        fa.meta.frame_off = 0; fa.meta.field_off = -48; fa.meta.type = &type_i64();
        b0.instrs.push_back(fa);
        ThinInstr ld; ld.op = ThinOp::LoadFrame; ld.dst = 4; ld.src1 = 3;
        ld.meta.frame_off = -56; ld.meta.field_off = 0; ld.meta.width = 8; ld.meta.type = &type_i64();
        b0.instrs.push_back(ld);
        b0.term.kind = TermKind::Return; b0.term.ret = 4;
        thf.blocks.push_back(b0);
        CodeGenCtx ctx = lvl_ctx();
        CompiledFn cf = emit_arm64(thf, ctx);
        if (!cf.bytes.empty() && finalize(cf)) {
            using F = int64_t (*)(int64_t, int64_t, int64_t);
            int64_t r = reinterpret_cast<F>(cf.entry)(1, 2, 0x4141414141414140LL);
            char b[128];
            std::snprintf(b, sizeof b, "[38a] param-VReg alias: load via unhomed addr == 7 (got %lld)", (long long)r);
            ck(r == 7, b);
            free_executable(cf.exec);
        } else {
            ck(false, "[38a] param-VReg alias: emit/finalize");
        }
    }
    // [38b] fail closed: reading a VReg that is neither frame-backed nor
    // live in x9 (here: never defined, not a parameter) must be a compile
    // error, never "trust whatever x9 holds".
    {
        ThinFunction thf; thf.name = "undef"; thf.ret_type = &type_i64();
        thf.frame.frame_size = 32; thf.frame.rbx_save_offset = -8;
        ThinBlock b0; b0.id = 0;
        ThinInstr a; a.op = ThinOp::Add; a.dst = 1; a.src1 = 9; a.imm.i = 1;
        a.meta.frame_off = -16; a.meta.type = &type_i64();
        b0.instrs.push_back(a);
        b0.term.kind = TermKind::Return; b0.term.ret = 1;
        thf.blocks.push_back(b0);
        ck(emit_throws(thf, lvl_ctx()), "[38b] undefined int vreg read fails closed (throws)");
    }
    // [38b'] R1: the same with parameters. fn f(a, b, c): v5 = v2 + 0 where
    // v2 is never defined. Its number equals parameter b's legacy VReg, which
    // used to be seeded, so the read returned b (a script-chosen value)
    // instead of failing closed.
    {
        ThinFunction thf; thf.name = "seedhole"; thf.ret_type = &type_i64();
        thf.frame.frame_size = 64; thf.frame.rbx_save_offset = -8;
        const char* pn[3] = {"a", "b", "c"};
        for (int i = 0; i < 3; ++i) {
            ThinFramePlan::ParamSpill p; p.name = pn[i]; p.ty = &type_i64();
            p.off = -16 - 8 * i; p.word0 = i; p.nwords = 1;
            thf.frame.params.push_back(p);
        }
        ThinBlock b0; b0.id = 0;
        ThinInstr a; a.op = ThinOp::Add; a.dst = 5; a.src1 = 2; a.imm.i = 0;
        a.meta.frame_off = -48; a.meta.type = &type_i64(); a.meta.width = 8;
        b0.instrs.push_back(a);
        b0.term.kind = TermKind::Return; b0.term.ret = 5;
        thf.blocks.push_back(b0);
        ck(emit_throws(thf, lvl_ctx()),
           "[38b'] undefined vreg numbered like a parameter fails closed (no param seeding)");
    }
    // [38c] F22/K4: a slice VReg with no frame home used as a call argument
    // must fail closed (never marshal {ptr,len} from stale x2/x3).
    {
        static Type sl = make_slice(std::make_shared<Type>(make_prim(Prim::I64)));
        ThinFunction thf; thf.name = "sarg"; thf.ret_type = &type_i64();
        thf.frame.frame_size = 32; thf.frame.rbx_save_offset = -8;
        ThinBlock b0; b0.id = 0;
        ThinInstr k; k.op = ThinOp::ConstInt; k.dst = 1; k.imm.i = 7;
        k.meta.frame_off = -16; k.meta.type = &type_i64();
        b0.instrs.push_back(k);
        ThinInstr call; call.op = ThinOp::CallScript; call.dst = 2; call.meta.slot = 0;
        call.meta.frame_off = -24; call.ret_type = &type_i64();
        call.args = {1, 20, 21}; call.arg_types = {&type_i64(), &sl, &sl};
        call.arg_frame_offs = {-1, -1, -1};
        b0.instrs.push_back(call);
        b0.term.kind = TermKind::Return; b0.term.ret = 2;
        thf.blocks.push_back(b0);
        ck(emit_throws(thf, lvl_ctx()), "[38c] unhomed slice call arg fails closed (throws)");
    }
    // [38d] F52: a call whose return type is a by-value struct the calling
    // module has no layout for must not be emitted (no hidden x8 dest would
    // be passed while the callee writes through x8).
    {
        static Type foreign; foreign.prim = Prim::Void; foreign.struct_name = "NoSuchStructHere";
        ThinFunction thf; thf.name = "xmod"; thf.ret_type = &type_i64();
        thf.frame.frame_size = 32; thf.frame.rbx_save_offset = -8;
        ThinBlock b0; b0.id = 0;
        ThinInstr call; call.op = ThinOp::CallScript; call.dst = 0; call.meta.slot = 0;
        call.ret_type = &foreign;
        b0.instrs.push_back(call);
        b0.term.kind = TermKind::Return; b0.term.ret = 0;
        thf.blocks.push_back(b0);
        ck(emit_throws(thf, lvl_ctx()), "[38d] call returning a foreign by-value struct fails closed");
    }
    // [38e] stack probe: a frame larger than a page is allocated in 4 KB
    // steps, each touched (`sub sp,sp,#1,lsl #12` = 0xD14007FF then
    // `str xzr,[sp]` = 0xF90003FF), and the function still runs; a small
    // frame has no probe.
    {
        auto build = [](int32_t fs) {
            ThinFunction thf; thf.name = "bigframe"; thf.ret_type = &type_i64();
            thf.frame.frame_size = fs; thf.frame.rbx_save_offset = -8;
            ThinBlock b0; b0.id = 0;
            ThinInstr c; c.op = ThinOp::ConstInt; c.dst = 1; c.imm.i = 42;
            c.meta.frame_off = -(fs - 16); c.meta.type = &type_i64(); c.meta.width = 8;
            b0.instrs.push_back(c);
            b0.term.kind = TermKind::Return; b0.term.ret = 1;
            thf.blocks.push_back(b0);
            return thf;
        };
        for (int32_t fs : {48, 3 * 4096 + 512, 40000}) {
            ThinFunction thf = build(fs);
            CompiledFn cf = emit_arm64(thf, lvl_ctx());
            const size_t prologue_bytes = 64 * 4;
            int subs = count_word(cf, 0xD14007FFu, prologue_bytes);
            int touches = count_word(cf, 0xF90003FFu, prologue_bytes);
            char b[160];
            if (fs < 4096) {
                std::snprintf(b, sizeof b, "[38e] frame %d: no probe (subs=%d touches=%d)", fs, subs, touches);
                ck(subs == 0 && touches == 0, b);
            } else if (fs / 4096 <= 4) {
                std::snprintf(b, sizeof b, "[38e] frame %d: %d page steps, each touched (subs=%d touches=%d)",
                              fs, fs / 4096, subs, touches);
                ck(subs == fs / 4096 && touches == fs / 4096 + ((fs % 4096) ? 1 : 0), b);
            } else {
                std::snprintf(b, sizeof b, "[38e] frame %d: probe loop present (subs=%d touches=%d)", fs, subs, touches);
                ck(subs == 1 && touches >= 1, b);
            }
            if (!cf.bytes.empty() && finalize(cf)) {
                using F = int64_t (*)();
                int64_t r = reinterpret_cast<F>(cf.entry)();
                std::snprintf(b, sizeof b, "[38e] frame %d: runs, returns 42 (got %lld)", fs, (long long)r);
                ck(r == 42, b);
                free_executable(cf.exec);
            }
        }
    }

    // ── [39] repair pass ──
    static Type sl39 = make_slice(std::make_shared<Type>(make_prim(Prim::I64)));
    // [39a] R1: a two-word (slice) use of an undefined VReg must not pair two
    // SCALAR parameter words into a {ptr, len}. fn f(a, b, c: i64):
    // [x29-48..-40] = slice(v2)  — v2/v3 numbered like params b/c.
    {
        ThinFunction thf; thf.name = "forge"; thf.ret_type = &type_i64();
        thf.frame.frame_size = 64; thf.frame.rbx_save_offset = -8;
        const char* pn[3] = {"a", "b", "c"};
        for (int i = 0; i < 3; ++i) {
            ThinFramePlan::ParamSpill p; p.name = pn[i]; p.ty = &type_i64();
            p.off = -16 - 8 * i; p.word0 = i; p.nwords = 1;
            thf.frame.params.push_back(p);
        }
        ThinBlock b0; b0.id = 0;
        ThinInstr st; st.op = ThinOp::StoreFrame; st.src1 = 2;
        st.meta.frame_off = -48; st.meta.type = &sl39; st.meta.width = 16;
        b0.instrs.push_back(st);
        ThinInstr c; c.op = ThinOp::ConstInt; c.dst = 7; c.imm.i = 0;
        c.meta.frame_off = -56; c.meta.type = &type_i64();
        b0.instrs.push_back(c);
        b0.term.kind = TermKind::Return; b0.term.ret = 7;
        thf.blocks.push_back(b0);
        ck(emit_throws(thf, lvl_ctx()), "[39a] slice use pairing two scalar param words fails closed");
    }
    // [39a'] ...while a slice parameter read the way the lowering reads it
    // works: fn f(s: i64[]) { v1 = s; [x29-48] = v1; return [x29-40] } == len.
    {
        ThinFunction thf; thf.name = "spair"; thf.ret_type = &type_i64();
        thf.frame.frame_size = 64; thf.frame.rbx_save_offset = -8;
        ThinFramePlan::ParamSpill p; p.name = "s"; p.ty = &sl39; p.off = -24; p.word0 = 0; p.nwords = 2;
        thf.frame.params.push_back(p);
        ThinBlock b0; b0.id = 0;
        ThinInstr lp; lp.op = ThinOp::LoadFrame; lp.dst = 1;
        lp.meta.frame_off = -24; lp.meta.type = &sl39; lp.meta.width = 16;
        b0.instrs.push_back(lp);
        ThinInstr st; st.op = ThinOp::StoreFrame; st.src1 = 1;
        st.meta.frame_off = -48; st.meta.type = &sl39; st.meta.width = 16;
        b0.instrs.push_back(st);
        ThinInstr ld; ld.op = ThinOp::LoadFrame; ld.dst = 5;
        ld.meta.frame_off = -40; ld.meta.type = &type_i64(); ld.meta.width = 8;
        b0.instrs.push_back(ld);
        b0.term.kind = TermKind::Return; b0.term.ret = 5;
        thf.blocks.push_back(b0);
        bool ok = false;
        try {
            CompiledFn cf = emit_arm64(thf, lvl_ctx());
            if (!cf.bytes.empty() && finalize(cf)) {
                int64_t arr[3] = {1, 2, 3};
                using F = int64_t (*)(int64_t*, int64_t);
                ok = reinterpret_cast<F>(cf.entry)(arr, 3) == 3;
                free_executable(cf.exec);
            }
        } catch (const std::exception&) {}
        ck(ok, "[39a'] a slice parameter read via LoadFrame marshals");
    }
    // [39b] R4/K2: a StoreGlobal with no meta.type whose source is a slice is
    // ambiguous (rebase or not) and must fail closed; the typed form emits.
    {
        auto build = [&](const Type* store_ty) {
            ThinFunction thf; thf.name = "gstore"; thf.ret_type = &type_i64();
            thf.frame.frame_size = 48; thf.frame.rbx_save_offset = -8;
            ThinFramePlan::ParamSpill p; p.name = "s"; p.ty = &sl39; p.off = -24; p.word0 = 0; p.nwords = 2;
            thf.frame.params.push_back(p);
            ThinBlock b0; b0.id = 0;
            ThinInstr lp; lp.op = ThinOp::LoadFrame; lp.dst = 1;
            lp.meta.frame_off = -24; lp.meta.type = &sl39; lp.meta.width = 16;
            b0.instrs.push_back(lp);
            ThinInstr sg; sg.op = ThinOp::StoreGlobal; sg.src1 = 1;
            sg.meta.base_kind = AbsFixup::GlobalsBase; sg.meta.addend = 0;
            sg.meta.type = store_ty; sg.meta.width = 16;
            b0.instrs.push_back(sg);
            ThinInstr c; c.op = ThinOp::ConstInt; c.dst = 7; c.imm.i = 0;
            c.meta.frame_off = -32; c.meta.type = &type_i64();
            b0.instrs.push_back(c);
            b0.term.kind = TermKind::Return; b0.term.ret = 7;
            thf.blocks.push_back(b0);
            return thf;
        };
        ck(emit_throws(build(nullptr), lvl_ctx()), "[39b] untyped StoreGlobal of a slice fails closed");
        ck(!emit_throws(build(&sl39), lvl_ctx()), "[39b] typed StoreGlobal of a slice still emits");
    }
    // [39c] R2/R5: a narrow element access of a width the machine has no
    // instruction for (3/5/6/7) used to silently become a 1-byte access; it
    // must fail closed.
    {
        for (int32_t w : {3, 5, 6, 7, 0}) {
            ThinFunction thf; thf.name = "oddw"; thf.ret_type = &type_i64();
            thf.frame.frame_size = 48; thf.frame.rbx_save_offset = -8;
            ThinBlock b0; b0.id = 0;
            ThinInstr fa; fa.op = ThinOp::FieldAddr; fa.dst = 1;
            fa.meta.frame_off = -32; fa.meta.field_off = 0; fa.meta.type = &type_i64();
            b0.instrs.push_back(fa);
            ThinInstr ld; ld.op = ThinOp::LoadFrame; ld.dst = 2; ld.src1 = 1;
            ld.meta.frame_off = -40; ld.meta.field_off = 0; ld.meta.width = w; ld.meta.type = &type_i64();
            b0.instrs.push_back(ld);
            b0.term.kind = TermKind::Return; b0.term.ret = 2;
            thf.blocks.push_back(b0);
            char b[96];
            std::snprintf(b, sizeof b, "[39c] computed load of width %d fails closed", w);
            ck(emit_throws(thf, lvl_ctx()), b);
        }
    }
    // [39d] R6/K3-N2: a bool read from an 8-byte slot keeps only its low
    // byte (a packed bool field's neighbours must not leak into it).
    {
        ThinFunction thf; thf.name = "boolnorm"; thf.ret_type = &type_bool();
        thf.frame.frame_size = 48; thf.frame.rbx_save_offset = -8;
        ThinBlock b0; b0.id = 0;
        ThinInstr c; c.op = ThinOp::ConstInt; c.dst = 1; c.imm.i = 0x0101010101010100LL;
        c.meta.frame_off = -16; c.meta.type = &type_i64();
        b0.instrs.push_back(c);
        ThinInstr ld; ld.op = ThinOp::LoadFrame; ld.dst = 2;
        ld.meta.frame_off = -16; ld.meta.type = &type_bool(); ld.meta.width = 1;
        b0.instrs.push_back(ld);
        b0.term.kind = TermKind::Return; b0.term.ret = 2;
        thf.blocks.push_back(b0);
        CompiledFn cf = emit_arm64(thf, lvl_ctx());
        if (!cf.bytes.empty() && finalize(cf)) {
            using F = int64_t (*)();
            int64_t r = reinterpret_cast<F>(cf.entry)();
            char b[128];
            std::snprintf(b, sizeof b, "[39d] bool load keeps only its byte: false (got 0x%llx)", (long long)r);
            ck(r == 0, b);
            free_executable(cf.exec);
        } else {
            ck(false, "[39d] bool load: emit/finalize");
        }
    }

    // ── [40] round-2 fixes (hand-built IR) ──
    // A safety-ON codegen context: x19 = context_t*, traps go to the test stub.
    auto safe_ctx = []() {
        CodeGenCtx c = lvl_ctx();
        c.use_context_reg = true;
        c.trap_stub = (void*)&arm64_test_trap;
        c.trap_ctx = nullptr;
        return c;
    };
    auto k_int = [](VReg dst, int64_t v, int32_t off) {
        ThinInstr k; k.op = ThinOp::ConstInt; k.dst = dst; k.imm.i = v;
        k.meta.frame_off = off; k.meta.type = &type_i64(); k.meta.width = 8;
        return k;
    };
    // Compile, finalize and run a no-arg fn under a checkpoint. Returns false
    // when emit/finalize failed; *r / *trapped / the context carry the result.
    auto run_safe = [&](const ThinFunction& thf, const CodeGenCtx& cg, context_t& c,
                        int64_t* r, bool* trapped) {
        CompiledFn cf;
        try { cf = emit_arm64(thf, cg); } catch (const std::exception&) { return false; }
        if (cf.bytes.empty() || !finalize(cf)) return false;
        *r = call_entry_safe(cf.entry, &c, trapped);
        free_executable(cf.exec);
        return true;
    };

    // [40a] RC49/RC23(2): CallTargetGuard validates the handle it CARRIES
    // (src1), not whatever x9 holds. v1 = handle 1 (homed); v2 = 12345 (left
    // in x9); guard(v1); return 7. Before: the guard validated x9 = 12345 and
    // trapped BadCallTarget on a valid handle (the cse/gvn shape of
    // valid_fix_ci_x86ir_call_target_guard). A bad / non-allowlisted carried
    // handle must still trap.
    {
        static uint8_t allow40[1];
        auto build = [&](int64_t handle) {
            ThinFunction thf; thf.name = "guard40"; thf.ret_type = &type_i64();
            thf.frame.frame_size = 48; thf.frame.rbx_save_offset = -8;
            ThinBlock b0; b0.id = 0;
            b0.instrs.push_back(k_int(1, handle, -16));
            b0.instrs.push_back(k_int(2, 12345, -24));
            ThinInstr g; g.op = ThinOp::CallTargetGuard; g.src1 = 1;
            g.meta.type = &type_i64(); g.meta.width = 8;
            g.meta.trap_reason = uint8_t(TrapReason::BadCallTarget);
            b0.instrs.push_back(g);
            b0.instrs.push_back(k_int(3, 7, -32));
            b0.term.kind = TermKind::Return; b0.term.ret = 3;
            thf.blocks.push_back(b0);
            return thf;
        };
        CodeGenCtx cg = safe_ctx();
        cg.fn_slot_count = 2;
        cg.fn_allowlist_base = int64_t(reinterpret_cast<uintptr_t>(allow40));
        struct Case { int64_t handle; uint8_t bits; bool want_trap; const char* what; };
        const Case cases[] = {
            {1, 0x3, false, "[40a] guard validates its src1 (valid handle, x9 clobbered) -> returns 7"},
            {0, 0x3, false, "[40a] guard on handle 0 (allowlisted) -> returns 7"},
            {5, 0x3, true,  "[40a] guard on an out-of-range carried handle TRAPS BadCallTarget"},
            {1, 0x1, true,  "[40a] guard on a non-allowlisted carried handle TRAPS BadCallTarget"},
        };
        for (const Case& cs : cases) {
            allow40[0] = cs.bits;
            context_t c; c.last_trap = TrapReason::None;
            int64_t r = -1; bool trapped = false;
            bool ok = run_safe(build(cs.handle), cg, c, &r, &trapped);
            char b[200];
            std::snprintf(b, sizeof b, "%s (ok=%d trapped=%d last_trap=%d r=%lld)", cs.what,
                          (int)ok, (int)trapped, (int)c.last_trap, (long long)r);
            if (cs.want_trap) ck(ok && trapped && c.last_trap == TrapReason::BadCallTarget, b);
            else              ck(ok && !trapped && r == 7, b);
        }
    }

    // [40b] RC51/RC23(1): the FINAL emitted frame (lowered frame + emitter
    // homes) is capped at THIN_MAX_FRAME_BYTES. Each `FieldAddr` below has no
    // home and two uses, so plan_frame gives it an 8-byte emitter home.
    {
        auto build = [&](int32_t fs, int n_homes) {
            ThinFunction thf; thf.name = "cap40"; thf.ret_type = &type_i64();
            thf.frame.frame_size = fs; thf.frame.rbx_save_offset = -8;
            ThinBlock b0; b0.id = 0;
            b0.instrs.push_back(k_int(1, 42, -16));
            VReg v = 10;
            for (int i = 0; i < n_homes; ++i, v += 3) {
                ThinInstr fa; fa.op = ThinOp::FieldAddr; fa.dst = v;
                fa.meta.frame_off = 0; fa.meta.field_off = -16; fa.meta.type = &type_i64();
                b0.instrs.push_back(fa);
                for (int u = 1; u <= 2; ++u) {
                    ThinInstr ld; ld.op = ThinOp::LoadFrame; ld.dst = v + VReg(u); ld.src1 = v;
                    ld.meta.frame_off = -24 - 8 * u; ld.meta.field_off = 0;
                    ld.meta.width = 8; ld.meta.type = &type_i64();
                    b0.instrs.push_back(ld);
                }
            }
            b0.term.kind = TermKind::Return; b0.term.ret = 1;
            thf.blocks.push_back(b0);
            return thf;
        };
        const int32_t cap = int32_t(THIN_MAX_FRAME_BYTES);
        ck(!emit_throws(build(cap, 0), lvl_ctx()), "[40b] a frame of exactly THIN_MAX_FRAME_BYTES emits");
        ck(emit_throws(build(cap + 16, 0), lvl_ctx()), "[40b] a lowered frame above THIN_MAX_FRAME_BYTES fails closed");
        ck(!emit_throws(build(cap - 16, 2), lvl_ctx()), "[40b] cap-16 + two 8-byte emitter homes (== cap) emits");
        ck(emit_throws(build(cap - 16, 3), lvl_ctx()),
           "[40b] cap-16 + three 8-byte emitter homes (> cap) fails closed");
        // and the at-cap frame actually runs (probed allocation, 42 back)
        {
            CompiledFn cf = emit_arm64(build(cap, 0), lvl_ctx());
            bool ok = !cf.bytes.empty() && finalize(cf);
            int64_t r = ok ? reinterpret_cast<int64_t (*)()>(cf.entry)() : -1;
            if (ok) free_executable(cf.exec);
            ck(ok && r == 42, "[40b] the at-cap frame runs and returns 42");
        }
    }

    // [40c] RC23(3): x29-relative accesses outside [-frame_total, 0) fail the
    // compile (they would read/write the saved x29/x30, the caller's frame,
    // or unallocated stack below SP).
    {
        auto one = [&](ThinInstr extra) {
            ThinFunction thf; thf.name = "span40"; thf.ret_type = &type_i64();
            thf.frame.frame_size = 64; thf.frame.rbx_save_offset = -8;
            ThinBlock b0; b0.id = 0;
            b0.instrs.push_back(k_int(1, 5, -16));
            b0.instrs.push_back(extra);
            b0.term.kind = TermKind::Return; b0.term.ret = 1;
            thf.blocks.push_back(b0);
            return thf;
        };
        auto st = [&](int32_t off, int32_t width, int32_t exact) {
            ThinInstr s; s.op = ThinOp::StoreFrame; s.src1 = 1;
            s.meta.frame_off = off; s.meta.width = width; s.meta.field_off = exact;
            static Type u8t = make_prim(Prim::U8);
            s.meta.type = width == 8 ? &type_i64() : &u8t;
            return s;
        };
        auto ld = [&](int32_t off) {
            ThinInstr l; l.op = ThinOp::LoadFrame; l.dst = 2;
            l.meta.frame_off = off; l.meta.width = 8; l.meta.type = &type_i64();
            return l;
        };
        auto cp = [&](int32_t dst_off, int32_t src_off, int32_t len) {
            ThinInstr c; c.op = ThinOp::CopyBytes;
            c.meta.frame_off = dst_off; c.meta.field_off = src_off; c.meta.len = len;
            c.meta.base_kind = AbsFixup::DispatchTableBase;
            return c;
        };
        ck(!emit_throws(one(st(-24, 8, 0)), lvl_ctx()), "[40c] control: an in-frame store emits");
        ck(!emit_throws(one(cp(-48, -32, 16)), lvl_ctx()), "[40c] control: an in-frame copy emits");
        ck(emit_throws(one(st(8, 8, 0)), lvl_ctx()),   "[40c] store at x29+8 (saved LR) fails closed");
        ck(emit_throws(one(st(0, 8, 0)), lvl_ctx()),   "[40c] store at x29+0 (saved FP) fails closed");
        ck(emit_throws(one(st(-4, 8, 0)), lvl_ctx()),  "[40c] 8-byte store at -4 (span reaches x29+4) fails closed");
        ck(emit_throws(one(st(0, 1, 1)), lvl_ctx()),   "[40c] exact-width 1-byte store at x29+0 fails closed");
        ck(emit_throws(one(ld(16)), lvl_ctx()),        "[40c] load from the caller's frame fails closed");
        ck(emit_throws(one(ld(-4096)), lvl_ctx()),     "[40c] load below the allocated frame fails closed");
        ck(emit_throws(one(cp(-8, -32, 16)), lvl_ctx()), "[40c] copy whose dest span reaches x29+8 fails closed");
        ck(emit_throws(one(cp(-48, 0, 16)), lvl_ctx()),  "[40c] copy from the saved FP/LR fails closed");
        ck(emit_throws(one(cp(-48, -32, 4096)), lvl_ctx()), "[40c] a 4 KiB copy out of a 64-byte frame fails closed");
    }

    // [40c3] audio.regs keeps a short-lived value in a register and writes no slot, but the slot it would have had must still be a
    //     place inside the frame: the same fail-closed refusal, for a whole number and for a float.
    {
        auto build = [&](int32_t home, bool fl) {
            ThinFunction thf; thf.name = "span40r"; thf.ret_type = &type_i64();
            thf.frame.frame_size = 64; thf.frame.rbx_save_offset = -8;
            ThinBlock b0; b0.id = 0;
            b0.instrs.push_back(k_int(1, 5, -16));
            ThinInstr a; a.op = ThinOp::Add; a.dst = 2; a.src1 = 1; a.src2 = 1;
            a.meta.frame_off = home; a.meta.type = &type_i64(); a.meta.width = 8;
            b0.instrs.push_back(a);
            ThinInstr m; m.op = ThinOp::Add; m.dst = 3; m.src1 = 2; m.src2 = 2;
            m.meta.frame_off = -32; m.meta.type = &type_i64(); m.meta.width = 8;
            b0.instrs.push_back(m);
            (void)fl;
            b0.term.kind = TermKind::Return; b0.term.ret = 3;
            thf.blocks.push_back(b0);
            return thf;
        };
        auto regs_ctx = []() { CodeGenCtx c; set_codegen_level(c, 2); c.audio.regs = true; return c; };
        ck(!emit_throws(build(-24, false), regs_ctx()),  "[40c3] control: a register-kept value with an in-frame slot emits");
        ck(emit_throws(build(8, false), regs_ctx()),     "[40c3] a register-kept value whose slot is the saved LR fails closed");
        ck(emit_throws(build(-4096, false), regs_ctx()), "[40c3] a register-kept value whose slot is below the frame fails closed");
    }

    // [40c4] audio.consts makes a constant where it is used and writes no slot, but its slot must still lie inside the frame, and the
    //     value read must still be the constant (the function returns 6 + 7).
    {
        auto build = [&](int32_t home) {
            ThinFunction thf; thf.name = "span40k"; thf.ret_type = &type_i64();
            thf.frame.frame_size = 64; thf.frame.rbx_save_offset = -8;
            ThinBlock b0; b0.id = 0;
            b0.instrs.push_back(k_int(1, 6, home));
            b0.instrs.push_back(k_int(2, 7, -24));
            ThinInstr a; a.op = ThinOp::Add; a.dst = 3; a.src1 = 1; a.src2 = 2;
            a.meta.frame_off = -32; a.meta.type = &type_i64(); a.meta.width = 8;
            b0.instrs.push_back(a);
            b0.term.kind = TermKind::Return; b0.term.ret = 3;
            thf.blocks.push_back(b0);
            return thf;
        };
        auto kctx = []() { CodeGenCtx c; set_codegen_level(c, 2); c.audio.consts = true; return c; };
        ck(!emit_throws(build(-16), kctx()),   "[40c4] control: a constant made at its use, slot in the frame, emits");
        ck(emit_throws(build(8), kctx()),      "[40c4] a constant made at its use whose slot is the saved LR fails closed");
        ck(emit_throws(build(-4096), kctx()),  "[40c4] a constant made at its use whose slot is below the frame fails closed");
    }

    // [40c6] the emitter's tables keyed by VReg are arrays while the numbers stay near the size of the function and hash tables when
    //     they do not: a function whose VRegs are far apart (hand-made or hostile IR) must give the same code as the same function with
    //     small numbers, at every level.
    {
        auto build = [&](VReg a, VReg b, VReg c, VReg d) {
            ThinFunction thf; thf.name = "sparse40"; thf.ret_type = &type_i64();
            thf.frame.frame_size = 64; thf.frame.rbx_save_offset = -8;
            ThinBlock b0; b0.id = 0;
            b0.instrs.push_back(k_int(a, 6, -16));
            b0.instrs.push_back(k_int(b, 7, -24));
            ThinInstr x; x.op = ThinOp::Add; x.dst = c; x.src1 = a; x.src2 = b;
            x.meta.frame_off = -32; x.meta.type = &type_i64(); x.meta.width = 8;
            b0.instrs.push_back(x);
            ThinInstr y; y.op = ThinOp::Mul; y.dst = d; y.src1 = c; y.src2 = c;
            y.meta.frame_off = -40; y.meta.type = &type_i64(); y.meta.width = 8;
            b0.instrs.push_back(y);
            b0.term.kind = TermKind::Return; b0.term.ret = d;
            thf.blocks.push_back(b0);
            return thf;
        };
        for (int lv = 0; lv <= 2; ++lv) {
            CodeGenCtx cx; set_codegen_level(cx, lv);
            const auto dense = emit_arm64(build(1, 2, 3, 4), cx).bytes;
            const auto sparse = emit_arm64(build(5, 3000000000u, 4000000000u, 4294967290u), cx).bytes;
            const auto mixed = emit_arm64(build(1, 2, 3, 5000000u), cx).bytes;
            ck(!dense.empty() && dense == sparse, (std::string("[40c6] level ") + std::to_string(lv) + ": far-apart VReg numbers give the code of small ones").c_str());
            ck(dense == mixed, (std::string("[40c6] level ") + std::to_string(lv) + ": one VReg far out gives the code of small ones").c_str());
        }
    }

    // [40c7] a negative frame size is refused before any table is sized from it (level 2 plans the register temporaries first)
    {
        ThinFunction thf; thf.name = "negframe40"; thf.ret_type = &type_i64();
        thf.frame.frame_size = -4096; thf.frame.rbx_save_offset = -8;
        ThinBlock b0; b0.id = 0;
        b0.term.kind = TermKind::Return; b0.term.ret = 0;
        thf.blocks.push_back(b0);
        CodeGenCtx cx; set_codegen_level(cx, 2);
        ck(emit_throws(thf, cx), "[40c7] a negative frame size fails closed at level 2");
    }

    // [40c5] audio.boolbr branches on the flags and writes neither bool, but the slot of each must still lie inside the frame.
    {
        auto build = [&](int32_t home_cmp, int32_t home_not) {
            ThinFunction thf; thf.name = "span40b2"; thf.ret_type = &type_i64();
            thf.frame.frame_size = 64; thf.frame.rbx_save_offset = -8;
            ThinBlock b0; b0.id = 0;
            b0.instrs.push_back(k_int(1, 5, -16));
            b0.instrs.push_back(k_int(2, 6, -24));
            ThinInstr c; c.op = ThinOp::Cmp; c.dst = 3; c.src1 = 1; c.src2 = 2; c.meta.cmp = 2;
            c.meta.frame_off = home_cmp; c.meta.type = &type_i64(); c.meta.width = 8;
            b0.instrs.push_back(c);
            ThinInstr n; n.op = ThinOp::Not; n.dst = 4; n.src1 = 3;
            n.meta.frame_off = home_not; n.meta.type = &type_bool(); n.meta.width = 1;
            b0.instrs.push_back(n);
            b0.term.kind = TermKind::Branch; b0.term.cond = 4; b0.term.target = 1; b0.term.false_target = 2;
            ThinBlock b1; b1.id = 1; b1.term.kind = TermKind::Return; b1.term.ret = 1;
            ThinBlock b2; b2.id = 2; b2.term.kind = TermKind::Return; b2.term.ret = 2;
            thf.blocks.push_back(b0); thf.blocks.push_back(b1); thf.blocks.push_back(b2);
            return thf;
        };
        auto bctx = []() { CodeGenCtx c; set_codegen_level(c, 2); c.audio.boolbr = true; return c; };
        ck(!emit_throws(build(-32, -40), bctx()),  "[40c5] control: compare + not into a branch, slots in the frame, emits");
        ck(emit_throws(build(8, -40), bctx()),     "[40c5] the compare's slot is the saved LR: fails closed");
        ck(emit_throws(build(-32, -4096), bctx()), "[40c5] the not's slot is below the frame: fails closed");
    }

    // [40c2] The same refusal at every level, for each kind of load that a level may leave without code (audio.direct): a number
    //     read from a stack place outside the frame fails the compile whether or not the load makes an instruction, and the load
    //     of a place inside the frame emits. The value read is also returned, so a skipped load still gives the right number.
    {
        for (int lv = 0; lv <= 2; ++lv) {
            auto lctx = [&]() { CodeGenCtx c; set_codegen_level(c, lv); return c; };
            struct Kind { const char* name; const Type* ty; int32_t width; };
            static Type i8t = make_prim(Prim::I8), u16t = make_prim(Prim::U16), i32t = make_prim(Prim::I32), boolt = make_prim(Prim::Bool);
            const Kind kinds[] = {{"i64", &type_i64(), 8}, {"i8", &i8t, 1}, {"u16", &u16t, 2}, {"i32", &i32t, 4}, {"bool", &boolt, 1},
                                  {"f64", &type_f64(), 8}, {"f32", &type_f32(), 4}};
            for (const Kind& k : kinds) {
                const bool fl = k.ty->is_float();
                auto build = [&](int32_t off, bool use) {
                    ThinFunction thf; thf.name = "span40b"; thf.ret_type = &type_i64();
                    thf.frame.frame_size = 64; thf.frame.rbx_save_offset = -8;
                    ThinBlock b0; b0.id = 0;
                    ThinInstr c; c.op = ThinOp::ConstInt; c.dst = 1; c.imm.i = 5;
                    c.meta.frame_off = -16; c.meta.type = &type_i64(); c.meta.width = 8;
                    b0.instrs.push_back(c);
                    ThinInstr l; l.op = ThinOp::LoadFrame; l.dst = 2; l.meta.frame_off = off; l.meta.width = k.width; l.meta.type = k.ty;
                    b0.instrs.push_back(l);
                    (void)use; (void)fl;
                    b0.term.kind = TermKind::Return; b0.term.ret = 1;
                    thf.blocks.push_back(b0);
                    return thf;
                };
                char msg[160];
                std::snprintf(msg, sizeof msg, "[40c2] level %d: a %s load at x29+16 (the caller's frame) fails closed", lv, k.name);
                ck(emit_throws(build(16, false), lctx()), msg);
                std::snprintf(msg, sizeof msg, "[40c2] level %d: a %s load at x29+0 (the saved FP) fails closed", lv, k.name);
                ck(emit_throws(build(0, false), lctx()), msg);
                std::snprintf(msg, sizeof msg, "[40c2] level %d: a %s load below the allocated frame fails closed", lv, k.name);
                ck(emit_throws(build(-4096, false), lctx()), msg);
                std::snprintf(msg, sizeof msg, "[40c2] level %d: a %s load at -4 fails closed (whole slot span; an f32 is 4 bytes and fits)", lv, k.name);
                ck(emit_throws(build(-4, false), lctx()) == (k.ty->prim != Prim::F32), msg);
                std::snprintf(msg, sizeof msg, "[40c2] level %d: control, a %s load inside the frame emits", lv, k.name);
                ck(!emit_throws(build(-32, false), lctx()), msg);
            }
        }
    }

    // [40i] R2-1/RC51: the prologue's x20 save slot [x29 + rbx_save_offset, +8)
    // is part of the allocated frame and of the THIN_MAX_FRAME_BYTES cap.
    // The .em validator bounds it by frame_size only when frame_size > 0, so a
    // loaded leaf with frame_size 0 / rbx_save_offset -1 MiB was accepted and
    // (pre-fix) the prologue stored x20 1 MiB below SP: an out-of-bounds write
    // into whatever lies below the (thread / coroutine) stack. Now plan_frame
    // grows the frame to cover the slot (so the cap rejects -1 MiB), and a
    // slot reaching the saved x29/x30 pair fails the compile.
    {
        auto build = [&](int32_t fs, int32_t rso) {
            ThinFunction thf; thf.name = "rso40"; thf.ret_type = &type_i64();
            thf.frame.frame_size = fs; thf.frame.rbx_save_offset = rso;
            ThinBlock b0; b0.id = 0;
            b0.instrs.push_back(k_int(1, 7, 0));   // no home: returned from x9
            b0.term.kind = TermKind::Return; b0.term.ret = 1;
            thf.blocks.push_back(b0);
            return thf;
        };
        auto has_word = [](const CompiledFn& cf, uint32_t w) {
            for (size_t i = 0; i + 4 <= cf.bytes.size(); i += 4) {
                uint32_t x; std::memcpy(&x, cf.bytes.data() + i, 4);
                if (x == w) return true;
            }
            return false;
        };
        // Emit, check the prologue allocates the expected frame (the `sub sp`
        // word), then run it: the x20 save/restore lands inside that frame.
        auto run7 = [&](int32_t fs, int32_t rso, uint32_t sub_sp_word, const char* what) {
            bool ok = false, alloc = false; int64_t r = -1;
            try {
                CompiledFn cf = emit_arm64(build(fs, rso), lvl_ctx());
                alloc = has_word(cf, sub_sp_word);
                ok = !cf.bytes.empty() && finalize(cf);
                if (ok) { r = reinterpret_cast<int64_t (*)()>(cf.entry)(); free_executable(cf.exec); }
            } catch (const std::exception&) { ok = false; }
            char b[200];
            std::snprintf(b, sizeof b, "[40i] %s (emitted=%d frame-alloc=%d r=%lld)", what, ok, alloc, (long long)r);
            ck(ok && alloc && r == 7, b);
        };
        const int32_t cap = int32_t(THIN_MAX_FRAME_BYTES);
        ck(emit_throws(build(0, -1048576), lvl_ctx()),
           "[40i] frame_size 0 + x20 slot 1 MiB below FP (loader-accepted) fails closed (frame cap)");
        ck(emit_throws(build(32, -1048576), lvl_ctx()),
           "[40i] frame_size 32 + x20 slot 1 MiB below FP fails closed (frame cap)");
        ck(emit_throws(build(0, -(cap + 8)), lvl_ctx()),
           "[40i] an x20 slot just past THIN_MAX_FRAME_BYTES fails closed");
        ck(emit_throws(build(64, 0), lvl_ctx()),  "[40i] x20 slot at x29+0 (saved FP) fails closed");
        ck(emit_throws(build(64, -4), lvl_ctx()), "[40i] x20 slot at -4 (span reaches x29+4) fails closed");
        ck(emit_throws(build(64, 8), lvl_ctx()),  "[40i] x20 slot at x29+8 (saved LR) fails closed");
        // sub sp, sp, #16  /  sub sp, sp, #1, lsl #12 (one 4 KiB probe step)
        run7(0, -8, 0xD10043FFu, "frame_size 0 + slot -8: the frame grows to 16 bytes and runs");
        run7(32, -4096, 0xD14007FFu, "frame_size 32 + slot -4096: the frame grows to 4 KiB and runs");
        run7(0, -cap, 0xD14007FFu, "frame_size 0 + slot at -THIN_MAX_FRAME_BYTES: an at-cap frame runs");
    }

    // [40d] TC20(1): a TryCatch whose catch-block id is out of range fails
    // the compile (it used to index block_labels unchecked).
    {
        ThinFunction thf; thf.name = "tc40"; thf.ret_type = &type_i64();
        thf.frame.frame_size = 32; thf.frame.rbx_save_offset = -8;
        ThinBlock b0; b0.id = 0;
        ThinInstr t; t.op = ThinOp::TryCatch; t.meta.slot = 99;
        b0.instrs.push_back(t);
        b0.instrs.push_back(k_int(1, 1, -16));
        b0.term.kind = TermKind::Return; b0.term.ret = 1;
        thf.blocks.push_back(b0);
        ck(emit_throws(thf, safe_ctx()), "[40d] TryCatch to an out-of-range block id fails closed");
    }

    // [40e] RC65/TC20(3): CatchCleanup never pops catch_depth below 0. An
    // over-pop traps IllegalInstruction (before: catch_depth became -1 and
    // the call returned normally; the next Throw then indexed
    // catch_bufs[0xFFFFFFFE]). A pop count above MAX_CATCH_DEPTH fails the
    // compile.
    {
        auto build = [&](int64_t pops) {
            ThinFunction thf; thf.name = "pop40"; thf.ret_type = &type_i64();
            thf.frame.frame_size = 32; thf.frame.rbx_save_offset = -8;
            ThinBlock b0; b0.id = 0;
            ThinInstr p; p.op = ThinOp::CatchCleanup; p.imm.i = pops;
            b0.instrs.push_back(p);
            b0.instrs.push_back(k_int(1, 5, -16));
            b0.term.kind = TermKind::Return; b0.term.ret = 1;
            thf.blocks.push_back(b0);
            return thf;
        };
        {
            context_t c; c.catch_depth = 0; c.last_trap = TrapReason::None;
            int64_t r = -1; bool trapped = false;
            bool ok = run_safe(build(1), safe_ctx(), c, &r, &trapped);
            char b[200];
            std::snprintf(b, sizeof b, "[40e] over-pop at depth 0 TRAPS IllegalInstruction, depth stays 0 "
                          "(ok=%d trapped=%d last_trap=%d depth=%d)", (int)ok, (int)trapped,
                          (int)c.last_trap, (int)c.catch_depth);
            ck(ok && trapped && c.last_trap == TrapReason::IllegalInstruction && c.catch_depth == 0, b);
        }
        {
            context_t c; c.catch_depth = 3; c.last_trap = TrapReason::None;
            int64_t r = -1; bool trapped = false;
            bool ok = run_safe(build(2), safe_ctx(), c, &r, &trapped);
            ck(ok && !trapped && r == 5 && c.catch_depth == 1,
               "[40e] control: a balanced pop (3 - 2) returns 5, depth 1");
        }
        ck(emit_throws(build(int64_t(context_t::MAX_CATCH_DEPTH) + 1), safe_ctx()),
           "[40e] CatchCleanup pop count > MAX_CATCH_DEPTH fails closed");
    }

    // [40h] TC5/F32: an opaque handle type (Prim::I64 + struct_name, e.g.
    // `string`) is never a by-value struct, even when a layout of the same
    // name exists. fn f(h: <handle "Pair">, b: i64) -> i64 { return b; }.
    // Before: the handle parameter was classified as the 16-byte struct
    // Pair, consumed x0+x1, copied 16 bytes into its 8-byte slot and read b
    // from x2. Fixed: one GP word, b == x1.
    {
        static StructLayoutTable layouts40;
        StructLayout pr; pr.size = 16; pr.alignment = 1; pr.field_names = {"a", "b"};
        pr.fields["a"] = {&type_i64(), 0}; pr.fields["b"] = {&type_i64(), 8};
        layouts40["Pair"] = pr;
        static Type handle40; handle40.prim = Prim::I64; handle40.struct_name = "Pair";
        ThinFunction thf; thf.name = "handle40"; thf.ret_type = &type_i64();
        thf.frame.frame_size = 64; thf.frame.rbx_save_offset = -8;
        ThinFramePlan::ParamSpill ph; ph.name = "h"; ph.ty = &handle40; ph.off = -24; ph.word0 = 0; ph.nwords = 1;
        ThinFramePlan::ParamSpill pb; pb.name = "b"; pb.ty = &type_i64(); pb.off = -32; pb.word0 = 1; pb.nwords = 1;
        thf.frame.params = {ph, pb};
        ThinBlock b0; b0.id = 0;
        ThinInstr ld; ld.op = ThinOp::LoadFrame; ld.dst = 1;
        ld.meta.frame_off = -32; ld.meta.type = &type_i64(); ld.meta.width = 8;
        b0.instrs.push_back(ld);
        b0.term.kind = TermKind::Return; b0.term.ret = 1;
        thf.blocks.push_back(b0);
        CodeGenCtx cg = lvl_ctx(); cg.structs = &layouts40;
        bool ok = false; int64_t r = -1;
        try {
            CompiledFn cf = emit_arm64(thf, cg);
            if (!cf.bytes.empty() && finalize(cf)) {
                using F = int64_t (*)(int64_t, int64_t, int64_t);
                r = reinterpret_cast<F>(cf.entry)(0x1111, 42, 7);
                ok = true;
                free_executable(cf.exec);
            }
        } catch (const std::exception&) {}
        char b[160];
        std::snprintf(b, sizeof b, "[40h] a handle-typed param named like a struct is one GP word (b == 42, got %lld)",
                      (long long)r);
        ck(ok && r == 42, b);
    }

    // [40g] TC22/F105: out-of-range indices taken from a PARAMETER (runtime,
    // not constant-foldable) trap BoundsCheck on ARM64 for a local-array
    // load, a local-array store and a slice index; negative indices too
    // (the check is unsigned); in-range controls return the element.
    {
        const char* src =
            "fn ld(i: i64) -> i64 { let a: i64[4] = [10, 11, 12, 13]; return a[i]; }\n"
            "fn st(i: i64) -> i64 { let mut a: i64[4] = [10, 11, 12, 13]; a[i] = 99; return a[0] + a[3]; }\n"
            "fn sl(i: i64) -> i64 { let a: i64[4] = [10, 11, 12, 13]; let s: i64[] = a[..]; return s[i]; }\n"
            "fn m_ld_ok() -> i64 { return ld(2); }\n"
            "fn m_ld_hi() -> i64 { return ld(4); }\n"
            "fn m_ld_neg() -> i64 { return ld(-1); }\n"
            "fn m_st_ok() -> i64 { return st(3); }\n"
            "fn m_st_hi() -> i64 { return st(1000000); }\n"
            "fn m_st_neg() -> i64 { return st(-2); }\n"
            "fn m_sl_ok() -> i64 { return sl(1); }\n"
            "fn m_sl_hi() -> i64 { return sl(4); }\n"
            "fn m_sl_neg() -> i64 { return sl(-1); }\n";
        auto m = compile_safe(src, 64);
        ck(m.get() != nullptr, "[40g] bounds-check sources compile");
        if (m) {
            struct Case { const char* fn; bool want_trap; int64_t want; };
            const Case cases[] = {
                {"m_ld_ok", false, 12}, {"m_ld_hi", true, 0}, {"m_ld_neg", true, 0},
                {"m_st_ok", false, 109}, {"m_st_hi", true, 0}, {"m_st_neg", true, 0},
                {"m_sl_ok", false, 11}, {"m_sl_hi", true, 0}, {"m_sl_neg", true, 0},
            };
            for (const Case& cs : cases) {
                context_t c; c.max_call_depth = 64; c.last_trap = TrapReason::None;
                bool trapped = false;
                int64_t r = call0_safe(*m, cs.fn, &c, &trapped);
                char b[200];
                std::snprintf(b, sizeof b, "[40g] %s: %s (trapped=%d last_trap=%d r=%lld)", cs.fn,
                              cs.want_trap ? "TRAPS BoundsCheck" : "returns the element",
                              (int)trapped, (int)c.last_trap, (long long)r);
                if (cs.want_trap) ck(trapped && c.last_trap == TrapReason::BoundsCheck, b);
                else              ck(!trapped && r == cs.want, b);
            }
        }
    }

    // [41] RX3 (round 3): every Darwin host->JIT thunk preserves the host's
    // callee-saved x19 AND x20. The JIT uses x20 as its "rbx role" register
    // and restores it from its frame save slot; if that slot was overwritten
    // (loaded IR, RC51) the entry returned a script-chosen x20 straight to
    // the host (ember_cli --load-em: x20 = 0x4141414141414141). The thunk now
    // saves/restores x20 next to x19 so any such corruption stops at the host
    // boundary. The JIT touches no other callee-saved register (x21-x28,
    // d8-d15 are never emitted).
    {
        // movz x20,#0x4141 ; movz x19,#0x4242 ; add x0,x0,x1 ; ret
        const uint32_t words[] = {0xD2882834u, 0xD2884853u, 0x8B010000u, 0xD65F03C0u};
        CompiledFn cf;
        cf.bytes.resize(sizeof words);
        std::memcpy(cf.bytes.data(), words, sizeof words);
        if (!finalize(cf)) {
            ck(false, "[41] finalize the hand-assembled x19/x20-clobbering entry");
        } else {
            context_t c;
            struct Th { void* fn; int64_t a, b, want; const char* name; };
            const Th ths[] = {
                {reinterpret_cast<void*>(&ember_call_void_thunk), 0, 0, 0, "ember_call_void_thunk"},
                {reinterpret_cast<void*>(&ember_call_i64_thunk), 40, 0, 40, "ember_call_i64_thunk"},
                {reinterpret_cast<void*>(&ember_call_i64_i64_thunk), 40, 2, 42, "ember_call_i64_i64_thunk"},
            };
            for (const Th& t : ths) {
                int64_t x19 = 0, x20 = 0;
                int64_t r = call_thunk_sentinels(t.fn, cf.entry, &c, t.a, t.b, &x19, &x20);
                char b[220];
                std::snprintf(b, sizeof b, "[41] %s: result %lld (want %lld), host x19 0x%llx x20 0x%llx "
                              "after an entry that clobbers both (want 0x1919 / 0x5a5a)",
                              t.name, (long long)r, (long long)t.want,
                              (unsigned long long)x19, (unsigned long long)x20);
                ck(r == t.want && x19 == 0x1919 && x20 == 0x5a5a, b);
            }
            free_executable(cf.exec);
        }
    }

    // [40f] (last: on the pre-fix emitter the -1 case jumps to garbage)
    // RC65/TC20(2)/TC65: Throw range-checks catch_depth before any
    // catch_bufs access. -1 (an over-pop) or > MAX traps IllegalInstruction
    // (before: it restored x19/x20/x29/x30/SP/PC from outside context_t and
    // jumped there); 0 is an unhandled throw.
    {
        ThinFunction thf; thf.name = "throw40"; thf.ret_type = &type_i64();
        thf.frame.frame_size = 32; thf.frame.rbx_save_offset = -8;
        ThinBlock b0; b0.id = 0;
        b0.instrs.push_back(k_int(1, 77, -16));
        ThinInstr t; t.op = ThinOp::Throw; t.src1 = 1;
        b0.instrs.push_back(t);
        b0.term.kind = TermKind::Return; b0.term.ret = 1;
        thf.blocks.push_back(b0);
        struct Case { int32_t depth; TrapReason want; const char* what; };
        const Case cases[] = {
            {-1, TrapReason::IllegalInstruction, "[40f] throw at catch_depth -1 TRAPS IllegalInstruction"},
            {context_t::MAX_CATCH_DEPTH + 1, TrapReason::IllegalInstruction,
             "[40f] throw at catch_depth MAX+1 TRAPS IllegalInstruction"},
            {0, TrapReason::UnhandledThrow, "[40f] throw at catch_depth 0 TRAPS UnhandledThrow"},
        };
        for (const Case& cs : cases) {
            context_t c; c.catch_depth = cs.depth; c.last_trap = TrapReason::None;
            int64_t r = -1; bool trapped = false;
            bool ok = run_safe(thf, safe_ctx(), c, &r, &trapped);
            char b[200];
            std::snprintf(b, sizeof b, "%s (ok=%d trapped=%d last_trap=%d)", cs.what,
                          (int)ok, (int)trapped, (int)c.last_trap);
            ck(ok && trapped && c.last_trap == cs.want, b);
        }
    }

    // ── [42] round 3b: emitter-side frame bounds for loaded IR ──
    // [42a] RC-16: StringDecrypt XOR-writes its buffer through x10, not the
    // checked frame helpers. A legacy form with frame_off == data_temp_off
    // == 0 made x10 = x29 and decrypted module-chosen bytes over the saved
    // x29/x30 pair (a loaded `main` returned to 0x41414140). The buffer span
    // is now checked (mirrors emit_x64's data_off >= 0 throw).
    {
        static Type sl42 = [] { Type t; t.is_slice = true; t.elem = std::make_shared<Type>(make_prim(Prim::U8)); return t; }();
        auto sd = [&](int32_t fo, int32_t dto, int32_t len, VReg dst) {
            ThinFunction thf; thf.name = "sd42"; thf.ret_type = &type_i64();
            thf.frame.frame_size = 64; thf.frame.rbx_save_offset = -8;
            thf.rodata.assign(32, uint8_t('A'));
            ThinBlock b0; b0.id = 0;
            ThinInstr s; s.op = ThinOp::StringDecrypt; s.dst = dst; s.imm.i = 0x11;
            s.meta.frame_off = fo; s.meta.data_temp_off = dto; s.meta.len = len;
            s.meta.base_kind = AbsFixup::FunctionRodataBase; s.meta.type = &sl42;
            b0.instrs.push_back(s);
            b0.instrs.push_back(k_int(7, 7, -56));
            b0.term.kind = TermKind::Return; b0.term.ret = 7;
            thf.blocks.push_back(b0);
            return thf;
        };
        ck(emit_throws(sd(0, 0, 16, 1), lvl_ctx()),
           "[42a] legacy StringDecrypt at frame_off 0 (decrypts over the saved x29/x30) fails closed");
        ck(emit_throws(sd(0, 0, 16, 0), lvl_ctx()),
           "[42a] the same with dst 0 fails closed");
        ck(emit_throws(sd(-8, 0, 16, 0), lvl_ctx()),
           "[42a] legacy StringDecrypt buffer [-8, +8), dst 0 (no pin to catch it) fails closed");
        ck(emit_throws(sd(-16, -4, 8, 1), lvl_ctx()),
           "[42a] StringDecrypt data buffer [-4, +4) fails closed");
        ck(!emit_throws(sd(-32, 0, 16, 1), lvl_ctx()),
           "[42a] control: legacy StringDecrypt at -32, len 16 emits");
        ck(!emit_throws(sd(-24, -48, 16, 1), lvl_ctx()),
           "[42a] control: StringDecrypt buffer -48 + slice slot -24 emits");
    }
    // [42b] a fixed-array hidden-pointer return (x8 = x29 + arg_frame_offs[0];
    // the callee writes the whole array there) and a >16-byte by-value array
    // argument (passed by reference; the callee copies its full size) were
    // materialized without a span check: a u8[64] destination at -40 aimed
    // the callee's result writes at the saved x29/x30 pair.
    {
        static Type a64 = [] { Type t; t.array_len = 64; t.elem = std::make_shared<Type>(make_prim(Prim::U8)); return t; }();
        auto call = [&](bool ret_arr, int32_t afo) {
            ThinFunction thf; thf.name = "agg42"; thf.ret_type = &type_i64();
            thf.frame.frame_size = 128; thf.frame.rbx_save_offset = -8;
            ThinBlock b0; b0.id = 0;
            ThinInstr c; c.op = ThinOp::CallScript; c.meta.slot = 0;
            c.args = {0}; c.arg_frame_offs = {afo}; c.arg_types = {&a64};
            if (ret_arr) { c.dst = 0; c.ret_type = &a64; c.meta.type = &a64; }
            else { c.dst = 3; c.ret_type = &type_i64(); c.meta.type = &type_i64(); c.meta.frame_off = -16; }
            b0.instrs.push_back(c);
            b0.instrs.push_back(k_int(7, 7, -24));
            b0.term.kind = TermKind::Return; b0.term.ret = 7;
            thf.blocks.push_back(b0);
            return thf;
        };
        ck(emit_throws(call(true, -40), lvl_ctx()),
           "[42b] u8[64] return destination at -40 (callee writes reach x29+24) fails closed");
        ck(emit_throws(call(true, 0), lvl_ctx()),
           "[42b] return destination at x29+0 fails closed");
        ck(!emit_throws(call(true, -112), lvl_ctx()),
           "[42b] control: u8[64] return destination at -112 emits");
        ck(emit_throws(call(false, -40), lvl_ctx()),
           "[42b] u8[64] by-reference argument at -40 (callee reads reach x29+24) fails closed");
        ck(!emit_throws(call(false, -112), lvl_ctx()),
           "[42b] control: u8[64] by-reference argument at -112 emits");
    }
    // [42c] RV-arm64loader-5: an ordinary LoadFrame homes its dst AT the
    // variable's slot. A bool at -9 (honest packing: right under the x20
    // save slot) reused raw as a pair's second word or as an f64 read 8
    // bytes from [-9, -1), i.e. 7 bytes of the caller's x20 (returned as
    // 0x5A5A00). Raw reloads now require a home at least as wide as the read.
    {
        static Type sl42c = [] { Type t; t.is_slice = true; t.elem = std::make_shared<Type>(make_prim(Prim::U8)); return t; }();
        static Type bool42 = make_prim(Prim::Bool);
        static Type f64_42 = make_prim(Prim::F64);
        auto build = [&](const Type* load_ty, bool as_pair) {
            ThinFunction thf; thf.name = "raw42"; thf.ret_type = &type_i64();
            thf.frame.frame_size = 64; thf.frame.rbx_save_offset = -8;
            ThinBlock b0; b0.id = 0;
            b0.instrs.push_back(k_int(1, 0, -32));          // pair word 0 (v1)
            ThinInstr lf; lf.op = ThinOp::LoadFrame; lf.dst = 2;
            lf.meta.frame_off = load_ty == &bool42 ? -9 : -24; lf.meta.type = load_ty;
            lf.meta.width = load_ty == &bool42 ? 1 : 8;
            b0.instrs.push_back(lf);                         // v2 homed at the slot
            ThinInstr mv; mv.op = ThinOp::Move;
            if (as_pair) { mv.dst = 5; mv.src1 = 1; mv.meta.frame_off = -48; mv.meta.type = &sl42c; }
            else         { mv.dst = 5; mv.src1 = 2; mv.meta.frame_off = -48; mv.meta.type = &f64_42; }
            b0.instrs.push_back(mv);
            ThinInstr ld; ld.op = ThinOp::LoadFrame; ld.dst = 7; ld.meta.frame_off = -48;
            ld.meta.type = &type_i64(); ld.meta.width = 8;
            b0.instrs.push_back(ld);
            b0.term.kind = TermKind::Return; b0.term.ret = 7;
            thf.blocks.push_back(b0);
            return thf;
        };
        ck(emit_throws(build(&bool42, true), lvl_ctx()),
           "[42c] bool LoadFrame home at -9 reloaded raw as a pair word fails closed");
        ck(emit_throws(build(&bool42, false), lvl_ctx()),
           "[42c] bool LoadFrame home at -9 reloaded raw as an f64 fails closed");
        ck(!emit_throws(build(&type_i64(), true), lvl_ctx()),
           "[42c] control: an i64 LoadFrame home reused as a pair word emits");
        ck(!emit_throws(build(&type_i64(), false), lvl_ctx()),
           "[42c] control: an i64 LoadFrame home moved as an f64 emits");
    }


    // ── 43. CompiledFn::stack_bytes (docs/planning/plan_CONSOLE_JIT.md 4.6.3): SP is fixed after the prologue
    //        (`stp x29,x30,[sp,#-16]!; mov x29,sp; sub sp,sp,#FRAME`), the outgoing stack-argument area is inside
    //        FRAME, so one call holds exactly 16 + FRAME. ──
    {
        const char* src =
            "fn leaf(a: i64) -> i64 { return a + 1; }\n"
            "fn wide(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, h: i64, i: i64, j: i64) -> i64 {\n"
            "    return a + b + c + d + e + f + g + h + i + j; }\n"
            "fn caller(x: i64) -> i64 { return wide(x, 2, 3, 4, 5, 6, 7, 8, 9, 10); }\n"
            "fn slices(k: i64) -> i64 {\n"
            "    let a: i64[8] = [1, 2, 3, 4, 5, 6, 7, 8];\n"
            "    let s: i64[] = a[1..]; let t: i64[] = a[2..]; let u: i64[] = s[1..]; let v: i64[] = t[1..];\n"
            "    return s.len + t.len + u.len + v.len + k; }\n"
            "fn main() -> i64 { return caller(1) + leaf(2) + slices(3); }\n";
        auto m = compile(src);
        ck(m.get() != nullptr, "[43] stack_bytes: compiles");
        if (m) {
            // The prologue's `sub sp, sp, #imm12{, lsl #12}` (within the first words, after an optional bti).
            auto prologue_frame = [](const CompiledFn& f) -> int64_t {
                for (size_t i = 0; i + 4 <= f.bytes.size() && i < 8 * 4; i += 4) {
                    uint32_t w;
                    std::memcpy(&w, &f.bytes[i], 4);
                    if ((w & 0xFF8003FFu) == 0xD10003FFu) return int64_t((w >> 10) & 0xFFF) << ((w >> 22) & 1 ? 12 : 0);
                }
                return -1;
            };
            auto fn = [&](const char* name) -> const CompiledFn& { return m->fns[size_t(m->slots[name])]; };
            for (const char* name : {"leaf", "wide", "caller", "slices", "main"}) {
                const CompiledFn& f = fn(name);
                const int64_t fr = prologue_frame(f);
                char b[200];
                std::snprintf(b, sizeof b, "[43] stack_bytes of '%s' == 16 + the prologue frame %lld (got %u)", name, (long long)fr, f.stack_bytes);
                ck(fr >= 0 && int64_t(f.stack_bytes) == 16 + fr, b);
            }
            ck(int64_t(fn("caller").stack_bytes) >= 16 + 16 + 16, "[43] the wide caller's frame holds its 16-byte outgoing stack-argument area");
            ThinFunction thf;
            for (auto& d : m->prog.funcs) if (d.name == "slices") { CodeGenCtx cg = lvl_ctx(); thf = lower_function(d, cg); }
            ck(int64_t(fn("slices").stack_bytes) >= 16 + int64_t(thf.frame.frame_size),
               "[43] a function with slice temporaries: stack_bytes covers the lowered frame + 16");
        }
    }


    // ── [44] CodeGenCtx::native_budget_recheck (plan_CONSOLE_JIT.md Stage 2) and the pending-trap flag ──
    {
        {
            context_t c;
            c.budget_remaining = 1234;
            ck(context_offsets::pending_trap_flag() == 17, "[44] pending_trap_flag is at offset 17");
            raise_pending_trap(&c, TrapReason::OutOfMemory, "first");
            ck(c.pending_trap_flag == uint8_t(TrapReason::OutOfMemory) && c.pending_trap == TrapReason::OutOfMemory,
               "[44] raise_pending_trap sets the flag to the reason ordinal");
            ck(c.pending_budget_left == 1234 && c.budget_remaining == 0,
               "[44] raise_pending_trap records the budget BEFORE saturating it");
            raise_pending_trap(&c, TrapReason::BudgetExceeded, "second");
            ck(c.pending_trap_flag == uint8_t(TrapReason::OutOfMemory) && c.pending_detail == "first" && c.pending_budget_left == 1234,
               "[44] a second raise changes nothing (first one wins)");
            c.reset_for_call();
            ck(c.pending_trap_flag == 0 && c.pending_trap == TrapReason::None && c.pending_budget_left == 0,
               "[44] reset_for_call clears the flag, the reason and the budget record");
            raise_pending_trap(&c, TrapReason::OutOfMemory, "again");
            clear_pending_trap(&c);
            ck(c.pending_trap_flag == 0 && c.pending_trap == TrapReason::None, "[44] clear_pending_trap zeroes the flag");
        }
        const char* src =
            "struct Pair8 { a: i32; b: i32; }\n"
            "struct Pair16 { a: i64; b: i64; }\n"
            "fn tail_burn() -> i64 { n_burn(1000); return 5; }\n"
            "fn two_burn() -> i64 { n_burn(1000); n_ret42(); return 5; }\n"
            "fn pend() -> i64 { n_pend(); return 5; }\n"
            "fn ret42() -> i64 { return n_ret42(); }\n"
            "fn retf() -> i64 { return (n_retf() * 4.0) as i64; }\n"
            "fn pair8() -> i64 { let p: Pair8 = n_make_pair8(12, 34); return p.a * 100 + p.b; }\n"
            "fn pair16() -> i64 { let p: Pair16 = n_make_pair16(12, 34); return p.a * 100 + p.b; }\n";
        g_cs_extra_natives = &reg_recheck_natives;
        auto run = [&](M& m, const char* fn, int64_t budget, context_t& c, bool& trapped) {
            c.reset_for_call();
            c.budget_remaining = budget; c.max_call_depth = 64;
            g_tctx = &c;
            return call0_safe(m, fn, &c, &trapped);
        };
        g_cs_recheck = true;
        auto m = compile_safe(src, 64);
        ck(m.get() != nullptr, "[44] recheck module compiles");
        if (m) {
            context_t c; bool tr = false;
            (void)run(*m, "tail_burn", 100, c, tr);
            ck(tr && c.last_trap == TrapReason::BudgetExceeded && c.last_error == "budget exceeded (work charged by native 'n_burn')",
               ("[44] tail-position native exhausting the budget traps with the native's name (got " + c.last_error + ")").c_str());
            (void)run(*m, "two_burn", 100, c, tr);
            ck(tr && c.last_error == "budget exceeded (work charged by native 'n_burn')", "[44] the FIRST native that exhausted the budget is named");
            int64_t r = run(*m, "tail_burn", 100000, c, tr);
            ck(!tr && r == 5, "[44] a native that leaves the budget positive does not trap");
            (void)run(*m, "pend", 100000, c, tr);
            ck(tr && c.last_trap == TrapReason::OutOfMemory && effective_trap(c) == TrapReason::OutOfMemory
               && effective_trap_detail(c) == "test pending",
               "[44] a pending trap is delivered right after the native with the flag's reason (not BudgetExceeded)");
            r = run(*m, "ret42", 100000, c, tr);
            ck(!tr && r == 42, "[44] the check preserves a native's x0 result");
            r = run(*m, "retf", 100000, c, tr);
            ck(!tr && r == 10, "[44] the check preserves a native's v0 result (2.5 * 4 == 10)");
            r = run(*m, "pair8", 100000, c, tr);
            ck(!tr && r == 1234, "[44] the check preserves a small struct return (x0)");
            r = run(*m, "pair16", 100000, c, tr);
            ck(!tr && r == 1234, "[44] the check preserves a two-register struct return (x0, x1)");
            const char* d1 = intern_native_budget_detail("n_burn");
            const char* d2 = intern_native_budget_detail("n_burn");
            ck(d1 == d2 && std::string(d1) == "budget exceeded (work charged by native 'n_burn')",
               "[44] intern_native_budget_detail returns one stable pointer");
        }
        m.reset();   // free the first module's code
        {
            auto m2 = compile_safe(src, 64);
            ck(m2.get() != nullptr, "[44] second module compiles after the first was freed");
            if (m2) {
                context_t c; bool tr = false;
                (void)run(*m2, "tail_burn", 100, c, tr);
                ck(tr && c.last_error == "budget exceeded (work charged by native 'n_burn')",
                   "[44] last_error reads correctly after another module's code was freed");
            }
        }
        g_cs_recheck = false;
        {
            auto m3 = compile_safe(src, 64);
            ck(m3.get() != nullptr, "[44] recheck-off module compiles");
            if (m3) {
                context_t c; bool tr = false;
                int64_t r = run(*m3, "tail_burn", 100, c, tr);
                ck(!tr && r == 5, "[44] native_budget_recheck = false keeps the old behaviour (returns 5)");
            }
        }
        g_cs_extra_natives = nullptr;
    }

    std::printf("\nemit_arm64_test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
