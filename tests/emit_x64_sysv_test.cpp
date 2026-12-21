// tests/emit_x64_sysv_test.cpp — End-to-end native execution tests for the
// Linux x86-64 (SysV AMD64) ThinIR emitter (emit_x64 in SysV mode).
#include "lexer.hpp"
#include "parser.hpp"
#include "sema.hpp"
#include "codegen.hpp"
#include "engine.hpp"
#include "context.hpp"
#include "thin_lower.hpp"
#include "thin_emit.hpp"
#include "regalloc.hpp"
#include "trap_detail_intern.hpp"

#include <csetjmp>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;

static int g_pass = 0, g_fail = 0;
static void ck(bool cond, const char* msg) {
    if (cond) { ++g_pass; std::printf("PASS: %s\n", msg); }
    else { ++g_fail; std::printf("FAIL: %s\n", msg); }
    std::fflush(stdout);
}

// ─── Native C++ callees testing every SysV AMD64 ABI class ───

struct Pair8 { int32_t a; int32_t b; };
struct V3 { float x; float y; float z; };
struct Mix1 { int32_t i; float f; };
struct Mix2 { double d; int64_t i; };
struct __attribute__((packed)) Unaligned { uint8_t tag; int32_t val; };
struct Big24 { int64_t a; int64_t b; int64_t c; };
struct Pair16 { int64_t a; int64_t b; };
struct Empty {};

static int64_t n_sum8_gp(int64_t a, int64_t b, int64_t c, int64_t d,
                         int64_t e, int64_t f, int64_t g, int64_t h) {
    // Also verify 16-byte stack alignment via aligned SSE move!
    alignas(16) volatile double tmp[2] = {1.0, 2.0};
    __asm__ volatile("movaps %%xmm0, %0" : "=m"(tmp[0]) :: "memory");
    return a * 1 + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8;
}

static double n_sum10_fp(double a, double b, double c, double d, double e,
                         double f, double g, double h, double i, double j) {
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10;
}

static int64_t n_take_pair8(Pair8 p) { return int64_t(p.a) * 100 + int64_t(p.b); }
static Pair8   n_make_pair8(int32_t a, int32_t b) { return {a, b}; }

static int64_t n_take_v3(V3 v, int64_t scale) {
    return int64_t(v.x * 10.0f + v.y * 100.0f + v.z * 1000.0f) + scale;
}
static V3 n_make_v3(float x, float y, float z) { return {x, y, z}; }

static int64_t n_take_mix1(Mix1 m) { return int64_t(m.i) * 10 + int64_t(m.f); }
static Mix1    n_make_mix1(int32_t i, float f) { return {i, f}; }

static int64_t n_take_mix2(Mix2 m) { return int64_t(m.d) * 10 + m.i; }
static Mix2    n_make_mix2(double d, int64_t i) { return {d, i}; }

static int64_t n_take_unaligned(Unaligned u, int64_t after) {
    return int64_t(u.tag) * 1000 + int64_t(u.val) + after;
}
static Unaligned n_make_unaligned(uint8_t tag, int32_t val) {
    Unaligned u; u.tag = tag; u.val = val; return u;
}

static int64_t n_take_big24(Big24 b, int64_t extra) {
    return b.a + b.b * 10 + b.c * 100 + extra;
}
static Big24 n_make_big24(int64_t a, int64_t b, int64_t c) { return {a, b, c}; }

static int64_t n_take_empty(Empty, int64_t x) { return x + 7; }

static int64_t n_gp_rollback(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e,
                             Pair16 p, int64_t f) {
    return a + b + c + d + e + p.a * 10 + p.b * 100 + f * 1000;
}

static int64_t n_slice_split(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e,
                             const uint8_t* ptr, int64_t len) {
    int64_t s = a + b + c + d + e + len * 100;
    for (int64_t i = 0; i < len; ++i) s += ptr[i];
    return s;
}

// Natives for the native_budget_recheck cases: they reach the context through a file-static pointer.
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

// Trap stub verifying 16B stack alignment with movaps!
static void aligned_trap_stub(context_t* ctx, TrapReason reason, const char* detail) {
    alignas(16) volatile double aligned_buf[2] = {0.0, 0.0};
    __asm__ volatile("movaps %%xmm0, %0" : "=m"(aligned_buf[0]) :: "memory");
    ctx->last_trap = reason;
    ctx->last_error = detail ? detail : "";
    EMBER_LONGJMP(ctx->checkpoint, 1);
}

struct Module {
    Program prog;
    StructLayoutTable layouts;
    std::vector<CompiledFn> fns;
    std::vector<void*> table;
    std::unordered_map<std::string, int> slots;
    std::unordered_map<std::string, NativeSig> natives;
    std::vector<uint8_t> allowlist;
    context_t ctx_rt;
    CodeGenCtx cg;

    bool build_recheck = false;   // CodeGenCtx::native_budget_recheck for the next build()
    bool build(const std::string& src, bool regalloc = false, bool with_trap = false) {
        auto lr = tokenize(src, "<emit_x64_sysv_test>");
        if (!lr.ok) { std::printf("LEX: %s\n", lr.error.c_str()); return false; }
        auto pr = parse(std::move(lr.toks));
        if (!pr.ok) { std::printf("PARSE: %s\n", pr.error.c_str()); return false; }
        prog = std::move(pr.program);
        slots.clear();
        for (size_t i = 0; i < prog.funcs.size(); ++i) {
            slots[prog.funcs[i].name] = int(i);
            prog.funcs[i].slot = int(i);
        }
        layouts = build_struct_layouts(prog);
        prog.string_xor_key = 0;
        auto sr = sema(prog, natives, slots, 0, nullptr, &layouts);
        if (!sr.ok) {
            for (const auto& e : sr.errors) std::printf("SEMA line %u: %s\n", e.line, e.msg.c_str());
            return false;
        }
        table.assign(prog.funcs.size(), nullptr);
        allowlist = build_fn_allowlist(slots, int(prog.funcs.size()));
        cg = CodeGenCtx{};
        cg.dispatch_base = reinterpret_cast<int64_t>(table.data());
        cg.script_slots = &slots;
        cg.natives = &natives;
        cg.structs = &layouts;
        cg.fn_allowlist_base = reinterpret_cast<int64_t>(allowlist.data());
        cg.fn_slot_count = int64_t(prog.funcs.size());
        cg.enable_ir_backend = true;
        cg.enable_regalloc = regalloc;
        cg.use_context_reg = true;
        if (with_trap) {
            cg.trap_stub = reinterpret_cast<void*>(&aligned_trap_stub);
            cg.emit_budget_checks = true;
            cg.emit_depth_checks = true;
            cg.native_budget_recheck = build_recheck;
        }
        fns.clear();
        fns.reserve(prog.funcs.size());
        for (const auto& fn : prog.funcs) {
            auto cr = compile_func_checked(fn, cg);
            if (!cr.ok()) {
                std::printf("COMPILE FAIL (%s): %s\n", fn.name.c_str(), cr.reason.c_str());
                return false;
            }
            if (!finalize(cr.compiled)) return false;
            table[slots[fn.name]] = cr.compiled.entry;
            fns.push_back(std::move(cr.compiled));
        }
        return true;
    }

    int64_t run0(const char* name) {
        ctx_rt.reset_for_call();
        return ember_call_void(table[slots[name]], &ctx_rt);
    }
    int64_t run2(const char* name, int64_t a, int64_t b) {
        ctx_rt.reset_for_call();
        return ember_call_i64_i64(table[slots[name]], &ctx_rt, a, b);
    }
};

static void register_abi_natives(std::unordered_map<std::string, NativeSig>& natives) {
    auto add = [&](const char* name, Type ret, std::vector<Type> params, void* fn) {
        NativeSig sig;
        sig.ret = std::move(ret);
        sig.params = std::move(params);
        sig.fn_ptr = fn;
        natives[name] = std::move(sig);
    };
    auto I64 = make_prim(Prim::I64);
    auto I32 = make_prim(Prim::I32);
    auto U8  = make_prim(Prim::U8);
    auto F32 = make_prim(Prim::F32);
    auto F64 = make_prim(Prim::F64);
    auto U8S = make_slice(std::make_shared<Type>(U8));

    auto S = [](const char* n) { Type t; t.prim = Prim::Void; t.struct_name = n; return t; };

    add("n_sum8_gp", I64, {I64,I64,I64,I64,I64,I64,I64,I64}, (void*)&n_sum8_gp);
    add("n_sum10_fp", F64, {F64,F64,F64,F64,F64,F64,F64,F64,F64,F64}, (void*)&n_sum10_fp);
    add("n_take_pair8", I64, {S("Pair8")}, (void*)&n_take_pair8);
    add("n_make_pair8", S("Pair8"), {I32, I32}, (void*)&n_make_pair8);
    add("n_take_v3", I64, {S("V3"), I64}, (void*)&n_take_v3);
    add("n_make_v3", S("V3"), {F32, F32, F32}, (void*)&n_make_v3);
    add("n_take_mix1", I64, {S("Mix1")}, (void*)&n_take_mix1);
    add("n_make_mix1", S("Mix1"), {I32, F32}, (void*)&n_make_mix1);
    add("n_take_mix2", I64, {S("Mix2")}, (void*)&n_take_mix2);
    add("n_make_mix2", S("Mix2"), {F64, I64}, (void*)&n_make_mix2);
    add("n_take_unaligned", I64, {S("Unaligned"), I64}, (void*)&n_take_unaligned);
    add("n_make_unaligned", S("Unaligned"), {U8, I32}, (void*)&n_make_unaligned);
    add("n_take_big24", I64, {S("Big24"), I64}, (void*)&n_take_big24);
    add("n_make_big24", S("Big24"), {I64, I64, I64}, (void*)&n_make_big24);
    add("n_take_empty", I64, {S("Empty"), I64}, (void*)&n_take_empty);
    add("n_gp_rollback", I64, {I64,I64,I64,I64,I64,S("Pair16"),I64}, (void*)&n_gp_rollback);
    add("n_slice_split", I64, {I64,I64,I64,I64,I64,U8S}, (void*)&n_slice_split);
}

int main() {
    // 1. All SysV ABI classes (scalars, stack spill, structs, unaligned, rollback, slices, fmod)
    {
        const std::string src = R"(
            struct Pair8 { a: i32; b: i32; }
            struct V3 { x: f32; y: f32; z: f32; }
            struct Mix1 { i: i32; f: f32; }
            struct Mix2 { d: f64; i: i64; }
            struct Unaligned { tag: u8; val: i32; }
            struct Big24 { a: i64; b: i64; c: i64; }
            struct Pair16 { a: i64; b: i64; }
            struct Empty {}

            fn script_8gp(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, h: i64) -> i64 {
                return n_sum8_gp(a, b, c, d, e, f, g, h);
            }
            fn script_10fp(a: f64, b: f64, c: f64, d: f64, e: f64,
                           f: f64, g: f64, h: f64, i: f64, j: f64) -> i64 {
                return n_sum10_fp(a, b, c, d, e, f, g, h, i, j) as i64;
            }
            fn script_v3_echo(v: V3, k: i64) -> V3 {
                let mut r: V3 = n_make_v3(v.x + (1.0 as f32), v.y + (2.0 as f32), v.z + (3.0 as f32));
                return r;
            }
            fn test_gp_stack() -> i64 { return script_8gp(1, 2, 3, 4, 5, 6, 7, 8); }
            fn test_fp_stack() -> i64 { return script_10fp(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0); }
            fn test_pair8() -> i64 {
                let p: Pair8 = n_make_pair8(12, 34);
                return n_take_pair8(p);
            }
            fn test_v3() -> i64 {
                let guard_before: i64 = 0x1122334455667788;
                let v: V3 = n_make_v3(1.0 as f32, 2.0 as f32, 3.0 as f32);
                let guard_after: i64 = 0x7766554433221100;
                let v2: V3 = script_v3_echo(v, 5);
                if (guard_before != 0x1122334455667788 || guard_after != 0x7766554433221100) {
                    return -999;
                }
                return n_take_v3(v2, 7);
            }
            fn test_mix1() -> i64 {
                let m: Mix1 = n_make_mix1(15, 6.0 as f32);
                return n_take_mix1(m);
            }
            fn test_mix2() -> i64 {
                let m: Mix2 = n_make_mix2(25.0, 8);
                return n_take_mix2(m);
            }
            fn test_unaligned() -> i64 {
                let u: Unaligned = n_make_unaligned(3 as u8, 456);
                return n_take_unaligned(u, 7);
            }
            fn test_big24() -> i64 {
                let b: Big24 = n_make_big24(4, 5, 6);
                return n_take_big24(b, 7);
            }
            fn test_empty() -> i64 {
                let e: Empty = Empty{};
                return n_take_empty(e, 35);
            }
            fn test_rollback() -> i64 {
                let p: Pair16 = Pair16{ a: 2, b: 3 };
                return n_gp_rollback(1, 2, 3, 4, 5, p, 6);
            }
            fn test_slice_split() -> i64 {
                return n_slice_split(1, 2, 3, 4, 5, "ABC");
            }
            fn test_fmod() -> i64 {
                let a: f64 = 17.5 % 5.0;
                let b: f32 = (11.25 as f32) % (4.0 as f32);
                return ((a * 10.0) as i64) + ((b * (100.0 as f32)) as i64);
            }
            fn bump_defer(x: i64) -> i64 { return x; }
            fn test_control(a: i64, b: i64) -> i64 {
                let sl: i64[] = [10, 20, 30, 40];
                let mut sum: i64 = 0;
                for (x in sl) { sum += x; }
                let mut d: i64 = 0;
                {
                    defer bump_defer(1);
                    d = 5;
                    match (a) {
                        1 => { sum += 100; },
                        2 => { sum += 200; },
                        _ => { sum += b; }
                    }
                }
                return sum + d;
            }
        )";

        for (int ra = 0; ra <= 1; ++ra) {
            Module m;
            register_abi_natives(m.natives);
            bool built = m.build(src, ra == 1);
            ck(built, ra ? "compile SysV ABI suite (regalloc ON)" : "compile SysV ABI suite (regalloc OFF)");
            if (!built) continue;
            // 1*1 + 2*2 + ... + 8*8 = 204
            ck(m.run0("test_gp_stack") == 204, "8 GP args + stack spill + movaps alignment");
            // 1*1 + 2*2 + ... + 10*10 = 385
            ck(m.run0("test_fp_stack") == 385, "10 FP args + stack spill");
            ck(m.run0("test_pair8") == 1234, "Pair8 struct arg/ret (1 GP)");
            // v=(1,2,3) -> v2=(2,4,6) -> 20 + 400 + 6000 + 7 = 6427
            ck(m.run0("test_v3") == 6427, "V3 12B 2xSSE arg/ret + no tail overwrite");
            ck(m.run0("test_mix1") == 156, "Mix1 {i32,f32} -> 1 GP");
            ck(m.run0("test_mix2") == 258, "Mix2 {f64,i64} -> SSE+GP");
            ck(m.run0("test_unaligned") == 3463, "Unaligned packed struct -> stack/IndirectRdi");
            ck(m.run0("test_big24") == 661, "Big24 >16B -> stack/IndirectRdi");
            ck(m.run0("test_empty") == 42, "Empty 0B struct -> ZeroSize");
            // 1+2+3+4+5 + 2*10 + 3*100 + 6*1000 = 15 + 20 + 300 + 6000 = 6335
            ck(m.run0("test_rollback") == 6335, "Pair16 GP all-or-nothing rollback");
            // 1+2+3+4+5 + 3*100 + 65+66+67 = 15 + 300 + 198 = 513
            ck(m.run0("test_slice_split") == 513, "slice split across r9 + stack");
            // 2.5*10 + 3.25*100 = 25 + 325 = 350
            ck(m.run0("test_fmod") == 350, "fmod f64 & f32 on SysV");
            // 10+20+30+40 + 200 + 5 = 305
            ck(m.run2("test_control", 2, 99) == 305, "for-each + match + defer on Linux x64 ThinIR");
        }
    }

    // 2. Trap stub alignment (`movaps` inside trap stub) + budget recovery
    {
        const std::string src = R"(
            fn spin() -> i64 {
                let mut i: i64 = 0;
                while (i < 100000) { i += 1; }
                return i;
            }
        )";
        Module m;
        ck(m.build(src, true, true), "compile trap alignment test");
        m.ctx_rt.reset_for_call();
        m.ctx_rt.budget_remaining = 50;
        volatile bool trapped = false;
        if (EMBER_SETJMP(m.ctx_rt.checkpoint) == 0) {
            (void)ember_call_void(m.table[m.slots["spin"]], &m.ctx_rt);
        } else {
            trapped = m.ctx_rt.last_trap == TrapReason::BudgetExceeded;
        }
        ck(trapped, "SysV trap stub runs with 16B stack alignment (movaps) and recovers");
    }

    // 3. Callee-saved register preservation across ember_call_i64_i64
    {
        const std::string src = R"(
            fn compute(a: i64, b: i64) -> i64 {
                let mut s: i64 = 0;
                let mut i: i64 = 0;
                while (i < 10) {
                    let x1: i64 = a + i;
                    let x2: i64 = b * i;
                    let x3: i64 = x1 ^ x2;
                    let x4: i64 = x3 + x1 - x2;
                    let x5: i64 = x4 * 3 + x1;
                    s += x5;
                    i += 1;
                }
                return s;
            }
        )";
        Module m;
        ck(m.build(src, true), "compile callee-saved preservation test (regalloc ON)");
        struct CallCheck {
            void* entry;
            context_t* ctx;
            uint64_t r12_in, r13_in, r15_in;
            uint64_t r12_out, r13_out, r15_out;
            int64_t ret;
        } cc {
            m.table[m.slots["compute"]], &m.ctx_rt,
            0x1111222233334444ULL, 0x5555666677778888ULL, 0x9999AAAABBBBCCCCULL,
            0, 0, 0, 0
        };
        m.ctx_rt.reset_for_call();
        // Call ember_call_i64_i64_thunk with sentinels in r12, r13, r15 (and keep %rsp 16B aligned).
        __asm__ volatile(
            "pushq %%rbx\n\t"
            "pushq %%r12\n\t"
            "pushq %%r13\n\t"
            "pushq %%r15\n\t"
            "movq %0, %%rbx\n\t"
            "movq 16(%%rbx), %%r12\n\t"
            "movq 24(%%rbx), %%r13\n\t"
            "movq 32(%%rbx), %%r15\n\t"
            "movq 0(%%rbx), %%rdi\n\t"
            "movq 8(%%rbx), %%rsi\n\t"
            "movq $7, %%rdx\n\t"
            "movq $3, %%rcx\n\t"
            "call ember_call_i64_i64_thunk\n\t"
            "movq %%rax, 64(%%rbx)\n\t"
            "movq %%r12, 40(%%rbx)\n\t"
            "movq %%r13, 48(%%rbx)\n\t"
            "movq %%r15, 56(%%rbx)\n\t"
            "popq %%r15\n\t"
            "popq %%r13\n\t"
            "popq %%r12\n\t"
            "popq %%rbx\n\t"
            :
            : "r"(&cc)
            : "rax", "rdi", "rsi", "rdx", "rcx", "r8", "r9", "r10", "r11", "memory", "cc"
        );
        ck(cc.r12_out == cc.r12_in && cc.r13_out == cc.r13_in && cc.r15_out == cc.r15_in,
           "SysV callee-saved registers (r12, r13, r15) preserved across thunk+JIT");
        ck(cc.ret != 0, "callee-saved test returned expected nonzero value");
    }


    // 12. CompiledFn::stack_bytes (docs/planning/plan_CONSOLE_JIT.md 4.6.3): the final frame + the saved rbp and return
    //     address + the largest area the body drops rsp by (the argument stash and stack arguments of a call). The
    //     prologue is `[endbr64] push rbp; mov rbp, rsp; sub rsp, FRAME`, so a function with no calls must report
    //     exactly 16 + FRAME, with FRAME the emitter's frame (the lowered frame plus its private homes), and a
    //     function with a wide call strictly more.
    {
        const std::string src = R"(
            fn leaf(a: i64) -> i64 { return a + 1; }
            fn locals(a: i64) -> i64 {
                let mut buf: i64[64];
                let mut i: i64 = 0;
                while (i < 64) { buf[i] = a + i; i = i + 1; }
                return buf[a % 64];
            }
            fn slices(k: i64) -> i64 {
                let a: i64[8] = [1, 2, 3, 4, 5, 6, 7, 8];
                let s: i64[] = a[1..];
                let t: i64[] = a[2..];
                let u: i64[] = s[1..];
                let v: i64[] = t[1..];
                return s.len + t.len + u.len + v.len + k;
            }
            fn wide(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, h: i64, i: i64, j: i64) -> i64 {
                return a + b + c + d + e + f + g + h + i + j;
            }
            fn caller(x: i64) -> i64 { return wide(x, 2, 3, 4, 5, 6, 7, 8, 9, 10); }
            fn caller_leaf(x: i64) -> i64 { return leaf(x) + leaf(x + 1); }
        )";
        Module m;
        const bool built = m.build(src);
        ck(built, "stack_bytes: the module builds");
        if (built) {
            // The prologue's `sub rsp, FRAME` (imm8 or imm32 form), after an optional endbr64.
            auto prologue_frame = [](const CompiledFn& f) -> int64_t {
                const std::vector<uint8_t>& b = f.bytes;
                size_t i = 0;
                if (b.size() > 4 && b[0] == 0xF3 && b[1] == 0x0F && b[2] == 0x1E && b[3] == 0xFA) i = 4;
                if (b.size() < i + 8 || b[i] != 0x55 || b[i + 1] != 0x48 || b[i + 2] != 0x89 || b[i + 3] != 0xE5) return -1;
                i += 4;
                if (b[i] == 0x48 && b[i + 1] == 0x81 && b[i + 2] == 0xEC && b.size() >= i + 7)
                    return int64_t(b[i + 3]) | (int64_t(b[i + 4]) << 8) | (int64_t(b[i + 5]) << 16) | (int64_t(b[i + 6]) << 24);
                if (b[i] == 0x48 && b[i + 1] == 0x83 && b[i + 2] == 0xEC) return int64_t(b[i + 3]);
                return -1;
            };
            auto find = [&](const char* name) -> const CompiledFn& {
                for (size_t k = 0; k < m.prog.funcs.size(); ++k)
                    if (m.prog.funcs[k].name == name) return m.fns[k];
                return m.fns[0];
            };
            {
                const CompiledFn& f = find("leaf");
                const int64_t fr = prologue_frame(f);
                ck(fr > 0 && int64_t(f.stack_bytes) == 16 + fr,
                   ("stack_bytes of 'leaf' (no call, no temporaries) is exactly 16 + the prologue frame " + std::to_string(fr) +
                    ", got " + std::to_string(f.stack_bytes)).c_str());
            }
            // Bodies with temporaries may `push` a value below the frame (a few bytes, counted by the rsp tracker).
            for (const char* name : {"locals", "slices", "wide"}) {
                const CompiledFn& f = find(name);
                const int64_t fr = prologue_frame(f);
                ck(fr > 0 && int64_t(f.stack_bytes) >= 16 + fr && int64_t(f.stack_bytes) <= 16 + fr + 32,
                   (std::string("stack_bytes of '") + name + "' (no call) is 16 + the prologue frame " + std::to_string(fr) +
                    " plus at most a few pushed words, got " + std::to_string(f.stack_bytes)).c_str());
            }
            // The emitter's private homes can make the final frame larger than the lowered one: never smaller.
            {
                const CompiledFn& f = find("slices");
                ThinFunction thf;
                for (const auto& fn : m.prog.funcs) if (fn.name == "slices") thf = lower_function(fn, m.cg);
                ck(!thf.blocks.empty() && int64_t(f.stack_bytes) >= 16 + int64_t(thf.frame.frame_size),
                   "stack_bytes of a function with slice temporaries covers the lowered frame + 16");
            }
            const CompiledFn& wide_caller = find("caller");
            const int64_t fr = prologue_frame(wide_caller);
            ck(fr > 0 && int64_t(wide_caller.stack_bytes) > 16 + fr + 32,
               ("stack_bytes of a caller with 4 stack arguments exceeds frame + 16 by the stash (got " +
                std::to_string(wide_caller.stack_bytes) + " vs frame " + std::to_string(fr) + ")").c_str());
            const CompiledFn& lc = find("caller_leaf");
            ck(int64_t(lc.stack_bytes) >= 16 + prologue_frame(lc),
               "stack_bytes of a plain caller is at least frame + 16");
        }
    }


    // 13. CodeGenCtx::native_budget_recheck (plan_CONSOLE_JIT.md Stage 2) and the pending-trap flag.
    {
        // 13a. context_t: the flag lives in the padding byte at offset 17 and the writers keep it in step.
        {
            context_t c;
            c.budget_remaining = 1234;
            ck(context_offsets::pending_trap_flag() == 17, "[13a] pending_trap_flag is at offset 17");
            raise_pending_trap(&c, TrapReason::OutOfMemory, "first");
            ck(c.pending_trap_flag == uint8_t(TrapReason::OutOfMemory) && c.pending_trap == TrapReason::OutOfMemory,
               "[13a] raise_pending_trap sets the flag to the reason ordinal");
            ck(c.pending_budget_left == 1234 && c.budget_remaining == 0,
               "[13a] raise_pending_trap records the budget BEFORE saturating it");
            raise_pending_trap(&c, TrapReason::BudgetExceeded, "second");
            ck(c.pending_trap_flag == uint8_t(TrapReason::OutOfMemory) && c.pending_detail == "first" && c.pending_budget_left == 1234,
               "[13a] a second raise changes nothing (first one wins)");
            c.reset_for_call();
            ck(c.pending_trap_flag == 0 && c.pending_trap == TrapReason::None && c.pending_budget_left == 0 && c.pending_detail.empty(),
               "[13a] reset_for_call clears the flag, reason, budget record and detail");
            raise_pending_trap(&c, TrapReason::OutOfMemory, "again");
            clear_pending_trap(&c);
            ck(c.pending_trap_flag == 0 && c.pending_trap == TrapReason::None, "[13a] clear_pending_trap zeroes the flag");
            set_pending_trap_carried(&c, TrapReason::OutOfMemory, "carried", 77);
            ck(c.pending_trap_flag == uint8_t(TrapReason::OutOfMemory) && c.pending_budget_left == 77 && c.pending_detail == "carried",
               "[13a] set_pending_trap_carried installs reason, flag, detail and budget");
        }
        auto reg_recheck_natives = [](std::unordered_map<std::string, NativeSig>& natives) {
            auto add = [&](const char* name, Type ret, std::vector<Type> params, void* fn) {
                NativeSig sig; sig.ret = std::move(ret); sig.params = std::move(params); sig.fn_ptr = fn;
                natives[name] = std::move(sig);
            };
            auto I64 = make_prim(Prim::I64);
            add("n_burn", I64, {I64}, (void*)&n_burn);
            add("n_pend", I64, {}, (void*)&n_pend);
            add("n_ret42", I64, {}, (void*)&n_ret42);
            add("n_retf", make_prim(Prim::F64), {}, (void*)&n_retf);
            add("n_make_pair8", [] { Type t; t.prim = Prim::Void; t.struct_name = "Pair8"; return t; }(),
                {make_prim(Prim::I32), make_prim(Prim::I32)}, (void*)&n_make_pair8);
        };
        const std::string src = R"(
            struct Pair8 { a: i32; b: i32; }
            fn tail_burn() -> i64 { n_burn(1000); return 5; }
            fn two_burn() -> i64 { n_burn(1000); n_ret42(); return 5; }
            fn pend() -> i64 { n_pend(); return 5; }
            fn ret42() -> i64 { return n_ret42(); }
            fn retf() -> i64 { return (n_retf() * 4.0) as i64; }
            fn pair() -> i64 { let p: Pair8 = n_make_pair8(12, 34); return p.a * 100 + p.b; }
        )";
        // Runs `name` on a fresh budget; reports whether it trapped, and fills the result / reason / detail.
        struct Out { bool trapped = false; int64_t r = 0; double f = 0; TrapReason reason = TrapReason::None; std::string detail; };
        auto go = [&](Module& m, const char* name, int64_t budget) {
            Out o;
            m.ctx_rt.reset_for_call();
            m.ctx_rt.budget_remaining = budget;
            g_tctx = &m.ctx_rt;
            if (EMBER_SETJMP(m.ctx_rt.checkpoint) == 0) {
                o.r = ember_call_void(m.table[m.slots[name]], &m.ctx_rt);
            } else {
                o.trapped = true;
            }
            o.reason = effective_trap(m.ctx_rt);
            o.detail = effective_trap_detail(m.ctx_rt);
            return o;
        };
        // 13b. recheck on: the tail-position native that exhausts the budget traps AT the native.
        {
            Module m;
            reg_recheck_natives(m.natives);
            m.build_recheck = true;
            ck(m.build(src, true, true), "[13b] recheck module compiles");
            Out o = go(m, "tail_burn", 100);
            ck(o.trapped && o.reason == TrapReason::BudgetExceeded && o.detail == "budget exceeded (work charged by native 'n_burn')",
               ("[13b] tail-position native exhausting the budget traps with the native's name (detail: " + o.detail + ")").c_str());
            o = go(m, "two_burn", 100);
            ck(o.trapped && o.detail == "budget exceeded (work charged by native 'n_burn')",
               "[13b] the FIRST native that exhausted the budget is named (not the later one)");
            o = go(m, "tail_burn", 100000);
            ck(!o.trapped && o.r == 5, "[13b] a native that leaves the budget positive does not trap");
            o = go(m, "pend", 100000);
            ck(o.trapped && o.reason == TrapReason::OutOfMemory && m.ctx_rt.last_trap == TrapReason::OutOfMemory
               && o.detail == "test pending",
               "[13b] a pending trap is delivered right after the native, with the flag's reason (not BudgetExceeded)");
            o = go(m, "ret42", 100000);
            ck(!o.trapped && o.r == 42, "[13b] the check preserves a native's rax result");
            o = go(m, "retf", 100000);
            ck(!o.trapped && o.r == 10, "[13b] the check preserves a native's xmm0 result (2.5 * 4 == 10)");
            o = go(m, "pair", 100000);
            ck(!o.trapped && o.r == 1234, "[13b] the check preserves a small struct return (rax, rdx)");
            // The interned detail is stable, and survives the module's code being freed.
            const char* d1 = intern_native_budget_detail("n_burn");
            const char* d2 = intern_native_budget_detail("n_burn");
            ck(d1 == d2 && std::string(d1) == "budget exceeded (work charged by native 'n_burn')",
               "[13b] intern_native_budget_detail returns one stable pointer");
        }
        // 13c. the second module traps after the first module's code was freed.
        {
            {
                Module first;
                reg_recheck_natives(first.natives);
                first.build_recheck = true;
                (void)first.build(src, true, true);
            }
            Module second;
            reg_recheck_natives(second.natives);
            second.build_recheck = true;
            ck(second.build(src, true, true), "[13c] second module compiles");
            Out o = go(second, "tail_burn", 100);
            ck(o.trapped && o.detail == "budget exceeded (work charged by native 'n_burn')",
               "[13c] last_error reads correctly after another module's code was freed");
        }
        // 13d. recheck off: the old behaviour (the trap waits for the next budget check; none follows here).
        {
            Module m;
            reg_recheck_natives(m.natives);
            m.build_recheck = false;
            ck(m.build(src, true, true), "[13d] recheck-off module compiles");
            Out o = go(m, "tail_burn", 100);
            ck(!o.trapped && o.r == 5, "[13d] native_budget_recheck = false keeps the old behaviour (returns 5)");
        }
    }

    std::printf("emit_x64_sysv_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
