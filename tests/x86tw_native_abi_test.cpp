// x86tw_native_abi_test — F34 regression for the x86 tree-walker's
// script -> native Win64 marshalling (src/codegen.cpp CG::emit_call).
//
// The natives below are declared with the Win64 convention (ms_abi on a
// non-Windows x86-64 host; the default on Windows), so the host compiler lays
// their parameters out exactly as a real embedder's native would be compiled
// and the test is executable on any x86-64 machine (including Rosetta).
//
// Covered (each was miscompiled before the fix):
//   [1] (Vec3, f32) -> i64   a 12-byte aggregate is passed BY REFERENCE and
//                            the f32 that follows arrives in xmm1 (it used to
//                            be read from the struct's own second word, and
//                            xmm1 was never loaded);
//   [2] (Pair16, u8[])       the slice after a by-reference aggregate keeps
//                            its {ptr,len} (it used to get {p.b, buf.ptr});
//   [3] (Vec3, f32) -> Vec3  struct-returning native: hidden pointer in rcx,
//                            the aggregate argument by reference in rdx, the
//                            f32 in xmm2 (raw field bits used to be passed as
//                            the Vec3* - an arbitrary read);
//   [4] () -> S8             an 8-byte aggregate result comes back in RAX
//                            (the hidden pointer used to shift every arg);
//   [5] (S3) -> i64          a 3-byte aggregate is passed by reference;
//   [6] 7 physical args with a collapsed aggregate: stack args at
//       [rsp+32+(p-4)*8], each reading ITS OWN logical word.
//   [7] F194: with enable_local_regalloc, an operator-overload (a native
//       call) inside an integer BinExpr RHS must not let the LHS live in
//       the volatile r10 across the call (the overload below clobbers r10).
//   [8] F73: every call is made with rsp 16-byte aligned, including while a
//       BinExpr / compound / indexed-store temporary is pushed and after an
//       early `return` (probe natives report their entry parity).
//   [9] F74: a lambda call never takes the cross-module (bit-63) skip in the
//       call-target guard (no `bt rax, 63` in the caller) and still runs.
//  [10] RC41 (round 2): a native declared `-> bool` defines only al; a
//       false result with garbage above al (0x100) must read as false in a
//       condition, a bool local and `!` (it read as true).
//  [11] TC43 (round 2): call frames held across a nested overload operand
//       count toward the 128 KiB per-function stack cap (a 3000-term chain
//       held ~150 KB below the frame, uncounted and unprobed).
//  [12] RV5 (round 3): the same as [10] for a `-> bool` OPERATOR overload
//       (`a == b`, `a != b` desugared to `(a == b) == false`): the BinExpr
//       overload call path normalizes al too (it read as true).
//  [13] RV-x86-1 (round 3b): a NARROW-INT operator overload result is
//       normalized per its declared type too: an i32 overload returning -1
//       with garbage above eax must compare `< 0` (it read as a positive
//       i64), and a u8 overload returning 255 with garbage above al must
//       compare `== 255`.
//
// x86-64 only (the tree-walker is the x86 backend); prints SKIP elsewhere.

#include "../src/engine.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"
#include "../src/binding_builder.hpp"
#include "../src/jit_memory.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)

#if defined(_WIN32)
#define W64
#else
#define W64 __attribute__((ms_abi))
#endif

static int g_fail = 0;
static void record(bool ok, const char* what, long long got) {
    std::printf("[%s] %s (got %lld)\n", ok ? "PASS" : "FAIL", what, got);
    if (!ok) ++g_fail;
}

struct Vec3 { float x, y, z; };
struct Pair16 { int64_t a, b; };
struct S8 { int32_t x, y; };
#pragma pack(push, 1)
struct S3 { uint8_t a, b, c; };
#pragma pack(pop)
static_assert(sizeof(Vec3) == 12 && sizeof(Pair16) == 16 && sizeof(S8) == 8 && sizeof(S3) == 3, "layouts");

extern "C" {
W64 int64_t n_vlen(Vec3 v, float s) {
    return int64_t(v.x) * 100 + int64_t(v.y) * 10 + int64_t(v.z) + int64_t(s) * 1000;
}
W64 int64_t n_pack(Pair16 p, uint8_t* out, int64_t len) {
    if (!out || len != 4) return -1;
    out[0] = uint8_t(p.a); out[1] = uint8_t(p.b);
    return len;
}
W64 Vec3 n_vscale(Vec3 v, float s) { return Vec3{v.x * s, v.y * s, v.z * s}; }
W64 S8 n_mk8(int64_t a) { return S8{int32_t(a), int32_t(a * 2)}; }
W64 int64_t n_take3(S3 v) { return int64_t(v.a) * 100 + int64_t(v.b) * 10 + int64_t(v.c); }
W64 int64_t n_mk_tok(int64_t v) { return v; }
W64 int64_t n_tok_eq(int64_t a, int64_t b) {
#if defined(__GNUC__) || defined(__clang__)
    __asm__ volatile("movq $4096, %%r10" ::: "r10");   // a native may use r10 freely
#endif
    return a == b ? 1 : 0;
}
// Entry-rsp parity probes: with a frame pointer, rbp = entry_rsp - 8, so an
// aligned Win64 call leaves rbp % 16 == 0.
#if defined(__GNUC__) || defined(__clang__)
#define NOINL __attribute__((noinline))
#else
#define NOINL
#endif
W64 NOINL int64_t n_probe() { return int64_t(reinterpret_cast<uintptr_t>(__builtin_frame_address(0)) & 15); }
W64 NOINL double n_probe_f() { return double(reinterpret_cast<uintptr_t>(__builtin_frame_address(0)) & 15); }
W64 int64_t n_tok_add(int64_t a, int64_t b) { return a + b; }
W64 int64_t n_tok_val(int64_t a) { return a; }
// RC41: a native declared `-> bool` defines only al; the upper bytes of rax
// are whatever the callee left. This one returns false in al with bit 8 set.
W64 int64_t n_dirty_false() { return 0x100; }
// RV5 (round 3): the same dirty-false result from a `-> bool` OPERATOR
// overload (the BinExpr overload call path, not the CallExpr path).
W64 int64_t n_dtok_eq_dirty(int64_t, int64_t) { return 0x100; }
// RV-x86-1 (round 3b): narrow-int OPERATOR overloads with garbage above the
// declared width (a C `int32_t` / `uint8_t` function defines only eax / al).
// i32 -1 under positive upper bits; u8 255 under garbage bits 8..63.
W64 int64_t n_ntok_sub_i32_dirty(int64_t, int64_t) { return int64_t(0x5A5A5A5AFFFFFFFFULL); }
W64 int64_t n_ntok_mul_u8_dirty(int64_t, int64_t) { return int64_t(0x5A5A5A5A5A5A01FFULL); }
W64 int64_t n_many(int64_t a, Vec3 v, int64_t b, int64_t c, int64_t d, double e, int64_t f) {
    return a + int64_t(v.x + v.y + v.z) * 10 + b * 100 + c * 1000 + d * 10000 +
           int64_t(e) * 100000 + f * 1000000;
}
}

struct TwProgram {
    std::vector<ember::CompiledFn> fns;
    ember::DispatchTable table{0};
    std::unordered_map<std::string, int> slots;
    std::vector<uint8_t> globals;
};

struct Opts { bool regalloc = false; bool guard = false; std::vector<uint8_t>* main_bytes = nullptr; };
static std::vector<uint8_t> g_allow;
static TwProgram* compile(const std::string& src, const ember::NativeTable& tab, const Opts& o = Opts{}) {
    using namespace ember;
    auto* p = new TwProgram();
    auto lr = tokenize(src, "<x86tw_native_abi>");
    if (!lr.ok) { std::printf("lex: %s\n", lr.error.c_str()); delete p; return nullptr; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("parse: %s\n", pr.error.c_str()); delete p; return nullptr; }
    int si = 0;
    for (auto& fn : pr.program.funcs) { p->slots[fn.name] = si; fn.slot = si; ++si; }
    p->table = DispatchTable(pr.program.funcs.size());
    auto layouts = build_struct_layouts(pr.program);
    pr.program.string_xor_key = 0;
    auto sr = sema(pr.program, tab.natives, p->slots, 0, &tab.overloads, &layouts);
    if (!sr.ok) {
        for (auto& e : sr.errors) std::printf("sema: line %u: %s\n", e.line, e.msg.c_str());
        delete p; return nullptr;
    }
    static GlobalsBlock gb;
    gb = GlobalsBlock{};
    p->globals.assign(64, 0);
    gb.base = int64_t(p->globals.data());
    g_globals_for_codegen = &gb;
    CodeGenCtx ctx;
    ctx.globals_base = gb.base;
    ctx.dispatch_base = int64_t(p->table.base());
    ctx.natives = &tab.natives;
    ctx.script_slots = &p->slots;
    ctx.structs = &layouts;
    ctx.enable_local_regalloc = o.regalloc;
    static int64_t fake_records[8] = {0};
    if (o.guard) {
        g_allow = build_fn_allowlist(p->slots, int(pr.program.funcs.size()));
        ctx.fn_allowlist_base = int64_t(reinterpret_cast<uintptr_t>(g_allow.data()));
        ctx.fn_slot_count = int64_t(pr.program.funcs.size());
        // cross-module records configured (never dereferenced for an
        // in-range intra-module slot)
        ctx.module_handle_records_base = int64_t(reinterpret_cast<uintptr_t>(fake_records));
        ctx.module_handle_records_count = 0;
    }
    for (auto& fn : pr.program.funcs) {
        CompiledFn cf;
#if defined(_WIN32)
        cf = compile_func(fn, ctx);
#else
        std::string tw_err;
        if (!compile_tree_walker_emit_only(fn, ctx, &cf, &tw_err)) {
            std::printf("compile_tree_walker_emit_only failed for %s: %s\n", fn.name.c_str(), tw_err.c_str());
            for (auto& d : p->fns) if (d.exec) free_executable(d.exec);
            delete p; return nullptr;
        }
#endif
        if (o.main_bytes && fn.name == "main") *o.main_bytes = cf.bytes;
        if (!finalize(cf)) {
            std::printf("compile/finalize failed for %s\n", fn.name.c_str());
            for (auto& d : p->fns) if (d.exec) free_executable(d.exec);
            delete p; return nullptr;
        }
        p->table.set(fn.slot, cf.entry);
        p->fns.push_back(std::move(cf));
    }
    return p;
}
static void release(TwProgram* p) {
    if (!p) return;
    for (auto& f : p->fns) if (f.exec) ember::free_executable(f.exec);
    delete p;
}
static int64_t run_main(TwProgram* p) {
    using F = int64_t (W64 *)();
    return reinterpret_cast<F>(p->table.get(p->slots.at("main")))();
}

int main() {
    using namespace ember;
    auto u8_slice = make_slice(std::make_shared<Type>(make_prim(Prim::U8)));
    BindingBuilder b;
    b.add("vlen", make_prim(Prim::I64), {bind_struct("Vec3"), make_prim(Prim::F32)}, (void*)&n_vlen);
    b.add("pack", make_prim(Prim::I64), {bind_struct("Pair16"), u8_slice}, (void*)&n_pack);
    b.add("vscale", bind_struct("Vec3"), {bind_struct("Vec3"), make_prim(Prim::F32)}, (void*)&n_vscale);
    b.add("mk8", bind_struct("S8"), {make_prim(Prim::I64)}, (void*)&n_mk8);
    b.add("take3", make_prim(Prim::I64), {bind_struct("S3")}, (void*)&n_take3);
    b.add("many", make_prim(Prim::I64),
          {make_prim(Prim::I64), bind_struct("Vec3"), make_prim(Prim::I64), make_prim(Prim::I64),
           make_prim(Prim::I64), make_prim(Prim::F64), make_prim(Prim::I64)}, (void*)&n_many);
    b.add("mk_tok", bind_handle("tok"), {make_prim(Prim::I64)}, (void*)&n_mk_tok);
    b.add("probe", make_prim(Prim::I64), {}, (void*)&n_probe);
    b.add("probe_f", make_prim(Prim::F64), {}, (void*)&n_probe_f);
    b.add("dirty_false", make_prim(Prim::Bool), {}, (void*)&n_dirty_false);
    b.add("tok_val", make_prim(Prim::I64), {bind_handle("tok")}, (void*)&n_tok_val);
    b.add_overload("tok", int(BinExpr::Op::Add), bind_handle("tok"), (void*)&n_tok_add);
    b.add_overload("tok", int(BinExpr::Op::Eq), make_prim(Prim::Bool), (void*)&n_tok_eq);
    b.add("mk_dtok", bind_handle("dtok"), {make_prim(Prim::I64)}, (void*)&n_mk_tok);
    b.add_overload("dtok", int(BinExpr::Op::Eq), make_prim(Prim::Bool), (void*)&n_dtok_eq_dirty);
    b.add("mk_ntok", bind_handle("ntok"), {make_prim(Prim::I64)}, (void*)&n_mk_tok);
    b.add_overload("ntok", int(BinExpr::Op::Sub), make_prim(Prim::I32), (void*)&n_ntok_sub_i32_dirty);
    b.add_overload("ntok", int(BinExpr::Op::Mul), make_prim(Prim::U8), (void*)&n_ntok_mul_u8_dirty);
    NativeTable tab = b.build();
    const std::string decls =
        "struct Vec3 { x: f32; y: f32; z: f32; }\n"
        "struct Pair16 { a: i64; b: i64; }\n"
        "struct S8 { x: i32; y: i32; }\n"
        "struct S3 { a: u8; b: u8; c: u8; }\n";
    struct Case { const char* what; const char* body; int64_t want; bool regalloc = false; bool guard = false; };
    const Case cases[] = {
        {"[1] (Vec3, f32): aggregate by reference, f32 in xmm1",
         "fn main() -> i64 { let v: Vec3 = Vec3 { x: 1.0, y: 2.0, z: 3.0 }; return vlen(v, 4.0); }", 4123},
        {"[2] (Pair16, u8[]): slice after a by-reference aggregate",
         "fn main() -> i64 { let p: Pair16 = Pair16 { a: 7, b: 9 }; let mut buf: u8[4] = [0, 0, 0, 0];"
         " let r = pack(p, buf[..]); return r * 100 + (buf[0] as i64) * 10 + (buf[1] as i64); }", 479},
        {"[3] (Vec3, f32) -> Vec3: hidden ptr + by-ref arg + f32 in xmm2",
         "fn main() -> i64 { let v: Vec3 = Vec3 { x: 1.0, y: 2.0, z: 3.0 }; let w: Vec3 = vscale(v, 2.0);"
         " return (w.x as i64) * 100 + (w.y as i64) * 10 + (w.z as i64); }", 246},
        {"[4] () -> S8: 8-byte aggregate returned in RAX",
         "fn main() -> i64 { let s: S8 = mk8(21); return (s.x as i64) * 1000 + (s.y as i64); }", 21042},
        {"[5] (S3): 3-byte aggregate by reference",
         "fn main() -> i64 { let s: S3 = S3 { a: 1, b: 2, c: 3 }; return take3(s); }", 123},
        {"[6] 7 physical args with a collapsed aggregate (stack args)",
         "fn main() -> i64 { let v: Vec3 = Vec3 { x: 1.0, y: 1.0, z: 1.0 };"
         " return many(1, v, 2, 3, 4, 5.0, 6); }", 6543231},
        {"[7] regalloc: overload call in a BinExpr RHS does not reuse a stale r10",
         "fn main() -> i64 { let a = mk_tok(1); let b = mk_tok(1); let k: i64 = 40;"
         " return k + ((a == b) ? 2 : 0); }", 42, true},
        {"[8] calls are 16-byte aligned under live temporaries / after early return",
         "fn helper(k: i64) -> i64 { if (k > 5) { return 1; } return 1 + probe(); }\n"
         "fn main() -> i64 { let a: i64 = 1; let mut x: i64 = 0; let mut arr: i64[16] = [0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0];"
         " let s1 = a + probe(); x += probe(); arr[probe()] = 7; let f: f64 = 1.0 + probe_f();"
         " let h = 1 + helper(0);"
         " return (s1 - 1) * 10000 + x * 1000 + (arr[0] - 7) * 100 + ((f - 1.0) as i64) * 10 + (h - 2); }", 0},
        {"[9] lambda call guard has no cross-module skip and still dispatches",
         "fn main() -> i64 { let k: i64 = 1; let f = fn(x: i64) -> i64 { return x + k; }; return f(41); }", 42, false, true},
        {"[10] RC41: a bool native result is normalized from al (false stays false)",
         "fn main() -> i64 { if (dirty_false()) { return 1; } let b: bool = dirty_false();"
         " if (b) { return 2; } if (!dirty_false()) { return 3; } return 4; }", 3},
        {"[12] RV5: a bool operator-overload result is normalized from al (false stays false)",
         "fn main() -> i64 { let a = mk_dtok(1); let b = mk_dtok(2); if (a == b) { return 1; }"
         " let e: bool = a == b; if (e) { return 2; } if (a != b) { return 3; } return 4; }", 3},
        // Each overload result is compared directly (a let / cast would
        // normalize on its own and hide a missing call-site normalization).
        {"[13] RV-x86-1: narrow-int operator-overload results are normalized (i32 -1 < 0, u8 255 == 255)",
         "fn main() -> i64 { let a = mk_ntok(1); let b = mk_ntok(2); let mut r: i64 = 0;"
         " if ((a - b) < 0) { r = r + 1; } if ((a * b) == 255) { r = r + 10; } return r; }", 11},
    };
    for (const auto& c : cases) {
        std::vector<uint8_t> mb;
        Opts o; o.regalloc = c.regalloc; o.guard = c.guard; o.main_bytes = &mb;
        TwProgram* p = compile(decls + c.body, tab, o);
        if (!p) { record(false, c.what, -1); continue; }
        if (c.guard) {
            static const uint8_t bt63[5] = {0x48, 0x0F, 0xBA, 0xE0, 0x3F};
            int hits = 0;
            for (size_t i = 0; i + 5 <= mb.size(); ++i) if (std::memcmp(&mb[i], bt63, 5) == 0) ++hits;
            record(hits == 0, "[9a] lambda-call guard emits no `bt rax, 63` cross skip", hits);
        }
        int64_t got = run_main(p);
        release(p);
        record(got == c.want, c.what, (long long)got);
    }
    // [11] TC43: a left-nested chain of overloaded `+` holds one Win64 call
    // frame per level while the left operand is evaluated. 100 levels run;
    // 3000 levels (~150 KB below the frame, never counted before) exceed the
    // 128 KiB per-function stack cap and must fail to compile.
    {
        auto chain = [](int n) {
            std::string e = "a";
            for (int i = 1; i < n; ++i) e += " + a";
            return "fn main() -> i64 { let a = mk_tok(1); let t = " + e + "; return tok_val(t); }";
        };
        TwProgram* p = compile(decls + chain(100), tab);
        int64_t got = p ? run_main(p) : -1;
        release(p);
        record(got == 100, "[11a] a 100-term overloaded `+` chain runs", (long long)got);
        TwProgram* q = compile(decls + chain(3000), tab);
        record(q == nullptr, "[11b] a 3000-term overloaded `+` chain exceeds the stack cap (compile error)",
               q ? 1 : 0);
        release(q);
    }
    std::printf("x86tw_native_abi_test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}

#else
int main() {
    std::printf("x86tw_native_abi_test: SKIP (x86-64 tree-walker only)\n");
    return 0;
}
#endif
