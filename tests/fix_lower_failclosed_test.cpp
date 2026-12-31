// fix_lower_failclosed_test — lowering-level regression coverage for the
// ThinIR fail-closed contracts (thin_lower.cpp). Every case here is a shape
// sema ACCEPTS but the lowering cannot express soundly; the contract is that
// lower_function() refuses it (non_serializable + EMPTY blocks — a hard
// compile error on arm64 / WASM) instead of emitting VReg-0 reads, dropped
// stores, an index*8 global layout or an unbounded stack frame. These cannot
// be lang tests: `ember test` classifies sema_invalid_* as sema-only, and a
// lowering rejection happens after sema succeeds.
//
//   F57 / K6  aggregate global with no typed globals_offsets (no index*8 fallback)
//   F78       encrypted string-literal decrypt buffers over the 32 KiB budget,
//             and the 128 KiB lowered-frame cap
//   F97       operator overload applied to a by-value script struct named like
//             an overload handle type (also accepted: a sema rejection)
//   K3        fixed-array by-value call argument
// Repair pass (R-items, thin_lower.cpp):
//   R1 / R6   the value of `g = mk()` for a GLOBAL struct is a FRAME temp (no
//             access at a non-negative x29 offset); assignments through a
//             non-addressable base (`(g = mk()).a = v`, `(c ? a : b)[i] = v`,
//             `(p = q).b = v`) are refused, never dropped / misdirected
//   R4        `==` on by-value structs / fixed arrays is refused (was VReg 0)
//   R8        a narrow struct-pattern capture is a typed load stored as a whole word (no CopyBytes)
//   R2        an aggregate copy in a loop is charged its size at the latch
//   R3        lowered frame + known emitter slice homes over 128 KiB is refused
//   R16       a key-0 string literal slice is copied (StringDecrypt, key 0)
//   R12       CallTargetGuard carries the handle VReg in src1
//   R15       a slice-returning call result has a 16-byte lowering home
//   F6        an elided-check constant index uses sema's folded value
// Round 2 (fix2, thin_lower.cpp):
//   RC0       a fn whose lambda capture environment escapes its frame
//             (FuncDecl::lambda_env_escapes) is refused unless use_gc_env
//   RC30      struct value temps are reused: many struct-value sites of a
//             6 KB struct stay far below 128 KiB, and a temp that a view
//             points into is never handed out again
//   RC32      a guard on the `_` arm is evaluated (a conditional branch)
//   TC64      keyed mode: a struct-returning script call writes a private,
//             zero-filled temp that is then copied to the real destination
//             (the keyed padding target returns without writing it)
// Round 2 repair:
//   R2-1      else-if chains are lowered iteratively: two 1024-arm chains
//             joined by a braced `else { if .. }` link (2048 arms) lower; the
//             recursive walkers spent two depth levels per arm and threw
//             "recursion depth exceeded" past MAX_COMPILE_DEPTH (4000)
// plus positive controls that MUST still lower (so the rejections are not
// over-broad).
#include "../src/thin_lower.hpp"
#include "../src/thin_ir.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"
#include "../src/ast.hpp"

#include <cstdio>
#include <cstdint>
#include <memory>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;

static int g_fail = 0;
static void check(bool cond, const std::string& msg) {
    std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", msg.c_str());
    if (!cond) g_fail = 1;
}

static int64_t n_overload_add(int64_t a, int64_t b) { return a + b; }

enum class Outcome { SemaRejected, LowerRejected, Lowered, ParseError };

struct Opts {
    bool typed_offsets = true;   // wire ctx.globals_offsets (ember_cli-style)
    bool budget = false;         // ctx.emit_budget_checks
    bool guard = false;          // ctx.fn_slot_count / fn_allowlist_base (CallTargetGuard)
    uint8_t xor_key = 0;         // string encryption key (0 = off)
    bool vec3_overload = false;  // register a `+` overload (handle ABI) for overload_type
    std::string overload_type = "vec3";
    bool gc_env = false;         // ctx.use_gc_env (GC lambda environments)
    bool keyed = false;          // ctx.keyed_dispatch = a (dummy) keyed descriptor
    bool native_fixed_array = false; // register a native taking i64[4] by value
};

// Lex + parse + sema, then lower EVERY function. Returns LowerRejected when
// any function's lowering is refused; `why` gets that function's reason.
static Outcome lower_all(const std::string& src, const Opts& o, std::string* why = nullptr,
                         std::vector<ThinFunction>* keep = nullptr) {
    auto lr = tokenize(src, "<fix_lower_failclosed>");
    if (!lr.ok) return Outcome::ParseError;
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) return Outcome::ParseError;
    // The checks read Type* of the kept ThinFunctions, which point into the Program and its layouts:
    // both live until the test ends (freed memory looked right on Linux and wrong on macOS).
    static std::deque<Program> programs;
    static std::deque<StructLayoutTable> layout_tables;
    Program& prog = programs.emplace_back(std::move(pr.program));
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si; ++si; }
    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable overloads;
    if (o.vec3_overload) {
        const std::string& tn = o.overload_type;
        OpOverload ov;
        ov.fn_ptr = (void*)&n_overload_add;
        ov.fn_name = tn + "_add";
        ov.ret = type_i64(); ov.ret.struct_name = tn;
        Type h = type_i64(); h.struct_name = tn;
        ov.params = {h, h};
        overloads.register_op(tn, int(BinExpr::Op::Add), ov);
        NativeSig ns; ns.name = ov.fn_name; ns.fn_ptr = ov.fn_ptr; ns.ret = ov.ret; ns.params = ov.params;
        natives[ov.fn_name] = ns;
    }
    if (o.native_fixed_array) {
        NativeSig ns;
        ns.name = "host_take_arr";
        ns.fn_ptr = (void*)&n_overload_add;
        Type arr;
        arr.prim = Prim::Void;
        arr.elem = std::make_shared<Type>(type_i64());
        arr.array_len = 4;
        ns.params.push_back(arr);
        ns.ret = type_i64();
        natives[ns.name] = std::move(ns);
    }
    StructLayoutTable& layouts = layout_tables.emplace_back(build_struct_layouts(prog));
    prog.string_xor_key = o.xor_key;
    auto sr = sema(prog, natives, slots, 0, &overloads, &layouts);
    if (!sr.ok) {
        if (why && !sr.errors.empty()) *why = sr.errors[0].msg;
        return Outcome::SemaRejected;
    }
    // Globals: index + types always; byte offsets only when typed_offsets.
    GlobalsBlock gb;
    std::vector<uint8_t> backing(4096, 0);
    gb.base = int64_t(backing.data());
    uint32_t gi = 0, goff = 0;
    for (auto& g : prog.globals) {
        gb.index[g.name] = gi++;
        gb.types[g.name] = g.ty.get();
        gb.offsets[g.name] = goff;
        goff += 64;  // generous fixed stride: only layout *presence* matters here
    }
    std::unordered_map<std::string, uint32_t> no_offsets;
    CodeGenCtx ctx;
    ctx.globals_base = gb.base;
    ctx.globals_index = &gb.index;
    ctx.globals_types = &gb.types;
    ctx.globals_offsets = o.typed_offsets ? &gb.offsets : &no_offsets;
    ctx.natives = &natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    static uint8_t allow_bits[64] = {0xff, 0xff, 0xff, 0xff};
    if (o.budget) ctx.emit_budget_checks = true;
    if (o.guard) { ctx.fn_slot_count = int64_t(slots.size()); ctx.fn_allowlist_base = int64_t(allow_bits); }
    if (o.gc_env) ctx.use_gc_env = true;
    static const KeyedDispatchCodegen dummy_keyed{};  // lowering only reads non-null-ness
    if (o.keyed) ctx.keyed_dispatch = &dummy_keyed;
    GlobalsBlock* saved = g_globals_for_codegen;
    g_globals_for_codegen = nullptr;  // only ctx's tables may resolve globals
    Outcome out = Outcome::Lowered;
    for (auto& fn : prog.funcs) {
        ThinFunction thf = lower_function(fn, ctx);
        if (thf.blocks.empty()) {
            if (!thf.non_serializable) {
                if (why) *why = "EMPTY blocks without non_serializable";
                out = Outcome::Lowered;  // malformed: surfaced by the caller's check
                g_fail = 1;
                std::printf("[FAIL] %s: empty blocks but not flagged non_serializable\n", fn.name.c_str());
                break;
            }
            if (why) *why = thf.non_serializable_reason;
            out = Outcome::LowerRejected;
            break;
        }
        if (keep) keep->push_back(std::move(thf));
    }
    g_globals_for_codegen = saved;
    return out;
}

static const ThinFunction* find_fn(const std::vector<ThinFunction>& v, const std::string& name) {
    for (const auto& f : v) if (f.name == name) return &f;
    return nullptr;
}
// Every frame-relative access of a lowered function addresses a NEGATIVE
// x29/rbp offset (never the saved FP/LR or the caller's frame).
static bool frame_accesses_negative(const ThinFunction& f) {
    for (const auto& b : f.blocks)
        for (const auto& in : b.instrs) {
            if (in.op == ThinOp::LoadFrame && in.src1 == 0 && in.meta.frame_off >= 0) return false;
            if (in.op == ThinOp::StoreFrame && in.src2 == 0 && in.meta.frame_off >= 0) return false;
            if (in.op == ThinOp::CopyBytes && in.dst == 0 && in.meta.base_kind != AbsFixup::GlobalsBase &&
                (in.meta.frame_off >= 0 || in.meta.field_off >= 0)) return false;
            if (in.op != ThinOp::CopyBytes && in.meta.frame_off > 0) return false;
        }
    return true;
}
static bool is_call_op_for_test(const ThinInstr& in) {
    return in.op == ThinOp::CallScript || in.op == ThinOp::CallIndirect ||
           in.op == ThinOp::CallNative || in.op == ThinOp::CallCrossModule;
}
static int64_t count_op(const ThinFunction& f, ThinOp op) {
    int64_t n = 0;
    for (const auto& b : f.blocks) for (const auto& in : b.instrs) if (in.op == op) ++n;
    return n;
}

static std::string repeat(const std::string& s, int n) {
    std::string r; r.reserve(s.size() * size_t(n));
    for (int i = 0; i < n; ++i) r += s;
    return r;
}

int main() {
    std::printf("=== fix_lower_failclosed_test ===\n");
    std::string why;

    // ── F57 / K6: aggregate global with no typed offsets ──
    {
        const std::string agg =
            "global a : i64[4] = [0, 0, 0, 0];\n"
            "global b : i64 = 5;\n"
            "fn main() -> i64 { a[1] = 42; return a[1] + b; }\n";
        Opts legacy; legacy.typed_offsets = false;
        why.clear();
        Outcome r = lower_all(agg, legacy, &why);
        check(r == Outcome::LowerRejected,
              "F57: aggregate global without typed globals_offsets is refused (" + why + ")");
        check(why.find("globals_offsets") != std::string::npos,
              "F57: the refusal names the missing typed globals_offsets");
        check(lower_all(agg, Opts{}) == Outcome::Lowered,
              "F57 control: the same program lowers with typed offsets wired");
        const std::string scal =
            "global b : i64 = 5;\nglobal c : u8 = 1 as u8;\n"
            "fn main() -> i64 { b = b + 1; return b + (c as i64); }\n";
        check(lower_all(scal, legacy) == Outcome::Lowered,
              "F57 control: one-word globals still use the legacy index*8 layout");
        const std::string sl =
            "global s : i64[] = [1, 2, 3];\n"
            "fn main() -> i64 { return s[1]; }\n";
        Outcome rs = lower_all(sl, legacy, &why);
        check(rs == Outcome::LowerRejected || rs == Outcome::SemaRejected,
              "F57: a slice global (16 bytes) without typed offsets is refused");
    }

    // ── F78: encrypted string-literal decrypt buffers + the frame cap ──
    {
        Opts enc; enc.xor_key = 0xA5;
        std::string lit(20000, 'A');
        std::string two = "fn main() -> i64 {\n"
            "  let mut t: i64 = 0;\n"
            "  { let s0: u8[] = \"" + lit + "\"; t = t + (s0[0] as i64); }\n"
            "  { let s1: u8[] = \"" + lit + "\"; t = t + (s1[1] as i64); }\n"
            "  return t;\n}\n";
        why.clear();
        check(lower_all(two, enc, &why) == Outcome::LowerRejected,
              "F78: 40000 bytes of encrypted-literal decrypt buffers are refused (" + why + ")");
        // R16: with encryption OFF every slice-valued literal is still copied
        // into a frame buffer (a rodata pointer was writable shared / RX
        // memory), so the same 40000 bytes of buffers are refused too.
        why.clear();
        check(lower_all(two, Opts{}, &why) == Outcome::LowerRejected,
              "R16: 40000 bytes of key-0 literal copy buffers are refused too (" + why + ")");
        std::string small = "fn main() -> i64 {\n  let mut t: i64 = 0;\n" +
            repeat("  { let s: u8[] = \"" + std::string(1000, 'C') + "\"; t = t + (s[0] as i64); }\n", 10) +
            "  return t;\n}\n";
        check(lower_all(small, enc) == Outcome::Lowered,
              "F78 control: ten 1000-byte encrypted literals still lower");
        // frame cap: ~20000 spilled intermediates (8 bytes each) > 128 KiB
        std::string big = "fn main() -> i64 {\n  let mut t: i64 = 1;\n" +
            repeat("  t = (t * 3) ^ (t - 2);\n", 9000) + "  return t;\n}\n";
        why.clear();
        check(lower_all(big, Opts{}, &why) == Outcome::LowerRejected,
              "F78: a lowered frame over the 128 KiB cap is refused (" + why + ")");
        std::string ok = "fn main() -> i64 {\n  let mut t: i64 = 1;\n" +
            repeat("  t = (t * 3) ^ (t - 2);\n", 500) + "  return t;\n}\n";
        check(lower_all(ok, Opts{}) == Outcome::Lowered,
              "F78 control: a 500-statement function still lowers");
    }

    // ── F97: overload on a by-value script struct named like a handle type ──
    {
        Opts ov; ov.vec3_overload = true;
        const std::string src =
            "struct vec3 { x: f32; y: f32; z: f32; }\n"
            "fn main() -> i64 {\n"
            "  let a: vec3 = vec3{x: 1.0f, y: 2.0f, z: 3.0f};\n"
            "  let b: vec3 = vec3{x: 1.0f, y: 2.0f, z: 3.0f};\n"
            "  let c = a + b;\n"
            "  return 7;\n}\n";
        why.clear();
        Outcome r = lower_all(src, ov, &why);  // must not crash (use-after-move)
        check(r == Outcome::LowerRejected || r == Outcome::SemaRejected,
              "F97: by-value struct operands never reach a handle-ABI overload native (" + why + ")");
        // same shape with a host-registered (non-built-in) overload type name
        Opts ov2; ov2.vec3_overload = true; ov2.overload_type = "hostv";
        const std::string src2 =
            "struct hostv { x: i64; y: i64; }\n"
            "fn main() -> i64 {\n"
            "  let a: hostv = hostv{x: 1, y: 2};\n"
            "  let b: hostv = hostv{x: 3, y: 4};\n"
            "  let c = a + b;\n"
            "  return 7;\n}\n";
        why.clear();
        Outcome r2 = lower_all(src2, ov2, &why);
        check(r2 == Outcome::LowerRejected || r2 == Outcome::SemaRejected,
              "F97: ...also for a host-registered overload type name (" + why + ")");
    }

    // ── K3 / GA-LANG-10 Slice B: fixed-array by-value call argument + return ──
    {
        const std::string src =
            "fn first(arr: i64[4]) -> i64 { return arr[0] + arr[3]; }\n"
            "fn main() -> i64 { let a: i64[4] = [7, 8, 9, 10]; return first(a); }\n";
        why.clear();
        Outcome r = lower_all(src, Opts{}, &why);
        check(r == Outcome::Lowered,
              "GA-LANG-10B: a fixed-array by-value call argument lowers (" + why + ")");
    }
    {
        const std::string src =
            "fn mk() -> i64[4] { return [7, 8, 9, 10]; }\n"
            "fn take(a: i64[4]) -> i64 { return a[0] + a[3]; }\n"
            "fn main() -> i64 { return take(mk()) + take([1, 2, 3, 4]); }\n";
        why.clear();
        Outcome r = lower_all(src, Opts{}, &why);
        check(r == Outcome::Lowered,
              "GA-LANG-10B: fixed-array return and inline literal call args lower (" + why + ")");
    }
    // ── CallNative still rejects bare T[N] by value (C ABI decays arrays) ──
    {
        Opts o;
        o.native_fixed_array = true;
        const std::string src =
            "fn main() -> i64 { let a: i64[4] = [1, 2, 3, 4]; return host_take_arr(a); }\n";
        why.clear();
        Outcome r = lower_all(src, o, &why);
        check(r == Outcome::SemaRejected,
              "GA-LANG-10B: native function taking fixed array by value is rejected in sema (" + why + ")");
    }

    // ── positive controls: the K3 aggregate / nested-place shapes now lower ──
    {
        const std::string src =
            "struct I { a: i64; b: i64; }\n"
            "struct O { inner: I; arr: i64[4]; }\n"
            "global g : I = I{a: 1, b: 2};\n"
            "global ga : i64[4] = [0, 0, 0, 0];\n"
            "fn main() -> i64 {\n"
            "  let mut o: O;\n"
            "  o.inner = g;\n"
            "  let i: i64 = 2;\n"
            "  o.arr[i] = 5;\n"
            "  o.inner.b = 9;\n"
            "  ga[i] = o.arr[i] + o.inner.b;\n"
            "  let mut m: i64[3][3];\n"
            "  m[i][1] += 4;\n"
            "  let c = o.inner;\n"
            "  g = c;\n"
            "  return c.b + m[i][1] + ga[i] + g.a;\n}\n";
        why.clear();
        check(lower_all(src, Opts{}, &why) == Outcome::Lowered,
              "control: aggregate copies and nested field/element places lower (" + why + ")");
    }

    // ── R1 / R6: struct-assignment values and non-addressable store targets ──
    {
        const std::string pre =
            "struct P { a: i64; b: i64; }\n"
            "struct I { x: i64; }\nstruct O { i: I; }\n"
            "global pad: i64 = 0;\nglobal g: P = P{a: 1, b: 2};\n"
            "fn mk(x: i64) -> P { return P{a: x, b: x + 1}; }\n";
        std::vector<ThinFunction> fns;
        why.clear();
        Outcome r = lower_all(pre +
            "fn read_a() -> i64 { return (g = mk(5)).a; }\n"
            "fn read_b() -> i64 { let r: i64 = (g = mk(7)).b; return r; }\n"
            "fn whole() -> i64 { let r: P = (g = mk(10)); return r.a + r.b; }\n"
            "fn main() -> i64 { return read_a() + read_b() + whole(); }\n", Opts{}, &why, &fns);
        check(r == Outcome::Lowered, "R1 control: reads through `(g = mk()).f` lower (" + why + ")");
        bool sane = !fns.empty();
        for (const auto& f : fns) sane = sane && frame_accesses_negative(f);
        check(sane, "R1: no frame access at a non-negative x29 offset (the global's offset was used as one)");
        const char* bad_targets[] = {
            "fn v() -> i64 { (g = mk(1)).a = 0x414141414140; return 7; }\n",
            "fn v() -> i64 { let mut p: P = P{a: 1, b: 2}; let q: P = P{a: 3, b: 4}; (p = q).b = 50; return p.b; }\n",
            "fn v() -> i64 { let mut a: i64[2] = [1, 2]; let mut b: i64[2] = [3, 4]; let c: bool = true; (c ? a : b)[1] = 50; return a[1]; }\n",
            "fn v() -> i64 { let mut a: i64[2] = [1, 2]; let mut b: i64[2] = [3, 4]; let c: bool = true; (c ? a : b)[1] += 50; return a[1]; }\n",
            "fn v() -> i64 { let mut o: O = O{i: I{x: 1}}; let mut p: O = O{i: I{x: 2}}; let c: bool = true; (c ? o : p).i.x = 50; return o.i.x; }\n",
        };
        for (const char* t : bad_targets) {
            why.clear();
            Outcome rt = lower_all(pre + t + "fn main() -> i64 { return v(); }\n", Opts{}, &why);
            check(rt == Outcome::LowerRejected || rt == Outcome::SemaRejected,
                  std::string("R6: store through a non-addressable base is refused: ") + t + "   (" + why + ")");
        }
        // slice bases alias storage: stores through them stay allowed
        why.clear();
        check(lower_all("fn id(s: i64[]) -> i64[] { return s; }\n"
                        "fn main() -> i64 { let mut a: i64[3] = [1, 2, 3]; id(a[..])[1] = 9; return a[1]; }\n",
                        Opts{}, &why) != Outcome::LowerRejected,
              "R6 control: a store through a slice-valued call result is not refused (" + why + ")");
    }

    // ── R4: aggregate comparisons ──
    {
        const char* cmps[] = {
            "struct P { a: i64; b: i64; }\nfn main() -> i64 { let p: P = P{a: 1, b: 2}; let q: P = P{a: 9, b: 2}; if (p == q) { return 1; } return 2; }\n",
            "fn main() -> i64 { let a: i64[2] = [1, 2]; let b: i64[2] = [9, 2]; if (a != b) { return 1; } return 2; }\n",
        };
        for (const char* c : cmps) {
            why.clear();
            Outcome r = lower_all(c, Opts{}, &why);
            check(r == Outcome::LowerRejected || r == Outcome::SemaRejected,
                  std::string("R4: by-value aggregate comparison is refused (") + why + ")");
        }
    }

    // ── R8: a narrow struct-pattern capture is a typed load stored as a whole word ──
    {
        std::vector<ThinFunction> fns;
        why.clear();
        Outcome r = lower_all(
            "struct M { f: bool; pad: i64; }\n"
            "fn capf(m: M) -> i64 { let mut r: i64 = 0; match (m) { M { f } => { if (f) { r = 1; } else { r = 2; } }, _ => { r = 3; } } return r; }\n"
            "fn main() -> i64 { return capf(M{f: false, pad: 0x0101010101010101}); }\n", Opts{}, &why, &fns);
        check(r == Outcome::Lowered, "R8 control: bool capture lowers (" + why + ")");
        // The capture is now read with a typed 1-byte load of the field and
        // stored back as one whole word (non-exact width), so no stale byte of
        // the 8-byte slot is ever read and the WebAssembly emitter, which takes
        // CopyBytes only inside aggregate locals, accepts it.
        bool typed_load_whole_store = false, byte_copy = false;
        if (const ThinFunction* f = find_fn(fns, "capf")) {
            for (const auto& b : f->blocks)
                for (size_t i = 0; i < b.instrs.size(); ++i) {
                    const ThinInstr& ld = b.instrs[i];
                    if (ld.op == ThinOp::CopyBytes && ld.meta.len == 1) byte_copy = true;
                    if (ld.op != ThinOp::LoadFrame || ld.meta.width != 1 || !ld.meta.type || !ld.meta.type->is_bool())
                        continue;
                    for (size_t j = i + 1; j < b.instrs.size(); ++j) {
                        const ThinInstr& st = b.instrs[j];
                        if (st.op == ThinOp::StoreFrame && st.src1 == ld.dst && st.meta.field_off != 1) {
                            typed_load_whole_store = true;
                            break;
                        }
                    }
                }
        }
        check(typed_load_whole_store && !byte_copy,
              "R8: the bool capture is a typed 1-byte load stored as one whole word (no 1-byte CopyBytes)");
    }

    // ── R2: aggregate copy in a loop is charged its size per iteration ──
    {
        std::vector<ThinFunction> fns;
        Opts b; b.budget = true;
        why.clear();
        const std::string zeros = "[" + repeat("0, ", 14999) + "0]";
        Outcome r = lower_all(
            "global g1: i64[15000] = " + zeros + ";\nglobal g2: i64[15000] = " + zeros + ";\n"
            "fn main() -> i64 { let mut n: i64 = 0; while (n < 10) { g2 = g1; n = n + 1; } return n; }\n",
            b, &why, &fns);
        int64_t max_charge = 0;
        if (const ThinFunction* f = find_fn(fns, "main"))
            for (const auto& blk : f->blocks)
                for (const auto& in : blk.instrs)
                    if (in.op == ThinOp::BudgetCheck && in.imm.i > max_charge) max_charge = in.imm.i;
        check(r == Outcome::Lowered && max_charge >= 30000,
              "R2: a 120 KB global-to-global copy charges >= 2 x 15000 units (charge " +
              std::to_string(max_charge) + ", " + why + ")");
    }

    // ── R3: lowered frame + emitter slice homes over THIN_MAX_FRAME_BYTES ──
    {
        const std::string zeros = "[" + repeat("0, ", 3499) + "0]";
        auto prog = [&](int uses) {
            return "global g1: i64[3500] = " + zeros + ";\nglobal g2: i64[3500] = " + zeros + ";\n" +
                std::string("fn use(s: i64[]) -> i64 { return s[0]; }\n"
                "fn main() -> i64 {\n  let mut a: i64[4];\n  a[0] = 1;\n  let mut t: i64 = 0;\n"
                "  if (t > 1000000) {\n"
                "    t = t + (t > 5 ? g1 : g2)[1]; t = t + (t > 6 ? g1 : g2)[2];\n"
                "    t = t + (t > 7 ? g1 : g2)[3]; t = t + (t > 8 ? g1 : g2)[4];\n") +
                repeat("    t = t + use(a[..]);\n", uses) + "  }\n  return t + 42;\n}\n";
        };
        why.clear();
        // Round 2 (RC30): `g2 = g1;` x4 now reuses ONE pooled 28 KB copy
        // temp, so the 112 KB of aggregate bytes come from three ternary join
        // temps that an index keeps dedicated (never pooled) plus the pooled
        // global-copy temps their arms use.
        check(lower_all(prog(440), Opts{}, &why) == Outcome::LowerRejected,
              "R3: 4 x 28 KB aggregate slots + 440 slice homes (emitted frame > 128 KiB) are refused (" + why + ")");
        why.clear();
        check(lower_all(prog(300), Opts{}, &why) == Outcome::Lowered,
              "R3 control: the same with 300 slice homes (under 128 KiB) lowers (" + why + ")");
    }

    // ── R16: key-0 literal slices are copied (StringDecrypt, key 0) ──
    {
        std::vector<ThinFunction> fns;
        why.clear();
        Outcome r = lower_all(
            "fn main() -> i64 { let s: u8[] = \"abc\"; s[0] = 120 as u8; return s[0] as i64; }\n",
            Opts{}, &why, &fns);
        const ThinFunction* f = find_fn(fns, "main");
        bool ok = r == Outcome::Lowered && f && count_op(*f, ThinOp::ConstStringRef) == 0 &&
                  count_op(*f, ThinOp::StringDecrypt) == 1;
        if (ok)
            for (const auto& blk : f->blocks)
                for (const auto& in : blk.instrs)
                    if (in.op == ThinOp::StringDecrypt)
                        ok = ok && in.imm.i == 0 && in.meta.data_temp_off < 0;
        check(ok, "R16: a key-0 literal slice is a per-use frame copy, never a rodata pointer (" + why + ")");
    }

    // ── R12: CallTargetGuard carries the handle it validates ──
    {
        std::vector<ThinFunction> fns;
        Opts g; g.guard = true;
        why.clear();
        Outcome r = lower_all(
            "fn add1(x: i64) -> i64 { return x + 1; }\n"
            "fn main() -> i64 { let h = &add1; return h(41); }\n", g, &why, &fns);
        bool ok = false;
        if (const ThinFunction* f = find_fn(fns, "main")) {
            VReg guarded = 0, called = 0;
            for (const auto& blk : f->blocks)
                for (const auto& in : blk.instrs) {
                    if (in.op == ThinOp::CallTargetGuard) guarded = in.src1;
                    if (in.op == ThinOp::CallIndirect) called = in.src1;
                }
            ok = guarded != 0 && guarded == called;
        }
        check(r == Outcome::Lowered && ok, "R12: the guard's src1 is the CallIndirect handle (" + why + ")");
    }

    // ── R15: slice-returning call results get a 16-byte lowering home ──
    {
        std::vector<ThinFunction> fns;
        why.clear();
        Outcome r = lower_all(
            "global gs: i64[] = [1, 2, 3];\n"
            "fn get() -> i64[] { return gs; }\n"
            "fn main() -> i64 { let s: i64[] = get(); return s[1]; }\n", Opts{}, &why, &fns);
        bool ok = false;
        if (const ThinFunction* f = find_fn(fns, "main"))
            for (const auto& blk : f->blocks)
                for (const auto& in : blk.instrs)
                    if (in.op == ThinOp::CallScript)   // the only call: get() -> i64[]
                        ok = in.meta.frame_off < 0 && in.dst != 0;
        check(r == Outcome::Lowered && ok, "R15: a slice call result has a lowering frame home (" + why + ")");
    }

    // ── F6 (defence in depth): an elided-check constant index uses sema's value ──
    {
        std::vector<ThinFunction> fns;
        why.clear();
        Outcome r = lower_all(
            "fn main() -> i64 { let mut a: i64[4] = [1, 2, 3, 4]; a[2] = 9; return a[2]; }\n",
            Opts{}, &why, &fns);
        const ThinFunction* f = find_fn(fns, "main");
        check(r == Outcome::Lowered && f && count_op(*f, ThinOp::BoundsCheck) == 0,
              "F6 control: an in-range constant index of a fixed array needs no runtime check (" + why + ")");
    }

    // ── RC0: escaping lambda capture environment (K1-LAMBDA-ENV-UAR) ──
    {
        // check_K1/u06: a capturing lambda stored in a global; its env is a
        // temp in plant()'s frame and reads back attacker-shaped stack data.
        const std::string esc =
            "fn add(a: i64, b: i64) -> i64 { return a + b; }\n"
            "global gl: fn(i64, i64, i64) -> i64 = fn(a: i64, b: i64, c: i64) -> i64 { return 0; };\n"
            "fn plant() -> i64 {\n"
            "    let h = &add;\n"
            "    gl = fn(a: i64, b: i64, c: i64) -> i64 { return h(b, c); };\n"
            "    return 0;\n}\n"
            "fn main() -> i64 { plant(); let l = gl; return l(0, 40, 2); }\n";
        why.clear();
        Outcome r = lower_all(esc, Opts{}, &why);
        check(r == Outcome::LowerRejected && why.find("escapes the frame") != std::string::npos &&
              why.find("plant") != std::string::npos,
              "RC0: an escaping capture environment is refused without GC envs (" + why + ")");
        // u07: the escape through a lambda PARAM stored into a global.
        const std::string esc_param =
            "fn add(a: i64, b: i64) -> i64 { return a + b; }\n"
            "global gl: fn(i64, i64, i64) -> i64 = fn(a: i64, b: i64, c: i64) -> i64 { return 0; };\n"
            "fn store(g: fn(i64, i64, i64) -> i64) -> i64 { gl = g; return 0; }\n"
            "fn plant() -> i64 {\n"
            "    let h = &add;\n"
            "    store(fn(a: i64, b: i64, c: i64) -> i64 { return h(b, c); });\n"
            "    return 0;\n}\n"
            "fn main() -> i64 { plant(); let l = gl; return l(1, 40, 2); }\n";
        why.clear();
        check(lower_all(esc_param, Opts{}, &why) == Outcome::LowerRejected,
              "RC0: storing a lambda param into a global is refused without GC envs (" + why + ")");
        Opts gc; gc.gc_env = true;
        why.clear();
        check(lower_all(esc, gc, &why) == Outcome::Lowered,
              "RC0 control: the same program lowers with GC lambda environments (" + why + ")");
        why.clear();
        check(lower_all("fn main() -> i64 { let k: i64 = 2;\n"
                        "  let f = fn(x: i64) -> i64 { return x + k; };\n  return f(40); }\n",
                        Opts{}, &why) == Outcome::Lowered,
              "RC0 control: a capturing lambda used inside its creating frame lowers (" + why + ")");
    }

    // ── RC30: struct value temps are reused ──
    {
        auto prog = [&](int lines) {
            return std::string(
                "struct S { a: u8[6000]; k: i64; }\n"
                "fn take(s: S) -> i64 { return s.k; }\n"
                "fn mk(k: i64) -> S { let mut s: S; s.k = k; return s; }\n"
                "fn pick(c: bool, x: S, y: S) -> S { if (c) { return x; } return y; }\n"
                "fn main() -> i64 {\n"
                "  let mut p: S; p.k = 1; let mut q: S; q.k = 2; let mut arr: S[2];\n"
                "  arr[0].k = 3; arr[1].k = 4; let mut t: i64 = 0; let mut i: i64 = 1;\n") +
                repeat("  t = t + take(p) + take(mk(5)); q = p; arr[i] = q; q = arr[i]; "
                       "q = pick(true, p, q); t = t + q.k;\n", lines) +
                "  return t;\n}\n";
        };
        std::vector<ThinFunction> one, many;
        why.clear();
        Outcome r1 = lower_all(prog(1), Opts{}, &why, &one);
        Outcome r30 = lower_all(prog(30), Opts{}, &why, &many);
        const ThinFunction* f1 = find_fn(one, "main");
        const ThinFunction* f30 = find_fn(many, "main");
        check(r30 == Outcome::Lowered && f30 && f30->frame.frame_size < 64 * 1024,
              "RC30: 180 struct-value sites of a 6 KB struct lower in a small frame (" +
              (f30 ? std::to_string(f30->frame.frame_size) : why) + " bytes; was 567072)");
        check(r1 == Outcome::Lowered && f1 && f30 &&
              f30->frame.frame_size - f1->frame.frame_size < 4096,
              "RC30: 29 more lines add no per-site temps (" +
              (f1 && f30 ? std::to_string(f1->frame.frame_size) + " -> " +
                           std::to_string(f30->frame.frame_size) : why) + ")");
        // A view keeps its temp: the two ternary join temps viewed by v and z
        // must be distinct slots, and neither is reused by the later copies.
        std::vector<ThinFunction> fns;
        why.clear();
        Outcome rv = lower_all(
            "struct S { a: i64[4]; k: i64; }\n"
            "fn mk(k: i64) -> S { let mut s: S; s.a[0] = k; return s; }\n"
            "fn take(s: S) -> i64 { return s.a[0]; }\n"
            "fn main() -> i64 {\n"
            "  let mut p: S; p.a[0] = 5; let mut q: S; q.a[0] = 6; let mut arr: S[2];\n"
            "  let c: bool = true; let i: i64 = 1;\n"
            "  let v: i64[] = (c ? p : q).a[..];\n"
            "  let w: S = c ? q : p; q = arr[i]; let t1: i64 = take(mk(9));\n"
            "  let z: i64[] = (c ? q : p).a[..];\n"
            "  let w2: S = c ? p : q; q = arr[0];\n"
            "  return v[0] + z[0] + w.a[0] + w2.a[0] + t1;\n}\n", Opts{}, &why, &fns);
        bool ok = false;
        if (const ThinFunction* f = find_fn(fns, "main")) {
            std::vector<int32_t> views;            // MakeSlice bases (the viewed temps)
            for (const auto& b : f->blocks)
                for (const auto& in : b.instrs)
                    if (in.op == ThinOp::MakeSlice) views.push_back(in.meta.frame_off);
            ok = views.size() == 2 && views[0] != views[1];
            // after a view is taken, nothing writes its 40-byte temp again
            bool seen0 = false, seen1 = false;
            for (const auto& b : f->blocks)
                for (const auto& in : b.instrs) {
                    auto hits = [&](int32_t lo, int32_t len, int32_t v) {
                        return lo < v + 40 && v < lo + len;
                    };
                    if (in.op == ThinOp::MakeSlice) {
                        if (in.meta.frame_off == views[0]) seen0 = true;
                        if (ok && in.meta.frame_off == views[1]) seen1 = true;
                        continue;
                    }
                    int32_t lo = 0, len = 0;
                    if (in.op == ThinOp::CopyBytes && in.dst == 0 &&
                        in.meta.base_kind != AbsFixup::GlobalsBase) { lo = in.meta.frame_off; len = in.meta.len; }
                    else if (in.op == ThinOp::StoreFrame && in.src2 == 0) { lo = in.meta.frame_off; len = 8; }
                    else if (is_call_op_for_test(in) && !in.arg_frame_offs.empty() &&
                             in.args.size() > 0 && in.args[0] == 0 && in.ret_type &&
                             in.ret_type->prim == Prim::Void && !in.ret_type->struct_name.empty())
                        { lo = in.arg_frame_offs[0]; len = 40; }
                    if (len == 0) continue;
                    if (seen0 && hits(lo, len, views[0])) ok = false;
                    if (ok && seen1 && hits(lo, len, views[1])) ok = false;
                }
        }
        check(rv == Outcome::Lowered && ok,
              "RC30: a temp a view points into is never written again (" + why + ")");
    }

    // ── RC32: a guard on the `_` arm is evaluated ──
    {
        auto branches = [&](const std::string& src) {
            std::vector<ThinFunction> fns;
            why.clear();
            if (lower_all(src, Opts{}, &why, &fns) != Outcome::Lowered) return int64_t(-1);
            const ThinFunction* f = find_fn(fns, "main");
            int64_t n = 0;
            if (f) for (const auto& b : f->blocks) if (b.term.kind == TermKind::Branch) ++n;
            return n;
        };
        const std::string head = "fn main() -> i64 { let x: i64 = 2; let c: bool = false;\n"
                                 "  let mut r: i64 = 7;\n  match (x) {\n    1 => { r = 10; },\n";
        const int64_t plain = branches(head + "    _ => { r = 20; }\n  }\n  return r;\n}\n");
        const int64_t guarded = branches(head + "    _ if c => { r = 20; }\n  }\n  return r;\n}\n");
        check(plain >= 1 && guarded == plain + 1,
              "RC32: `_ if c` lowers a guard branch (" + std::to_string(plain) + " -> " +
              std::to_string(guarded) + " branches)");
        const std::string lhead = "fn main() -> i64 { let x: i64 = 3; let c: bool = false;\n"
                                  "  let mut r: i64 = 7;\n  match (x) {\n";
        const int64_t lplain = branches(lhead + "    3 => { r = 1; },\n    _ => { r = 2; }\n  }\n  return r;\n}\n");
        const int64_t lguard = branches(lhead + "    3 if c => { r = 1; },\n    _ => { r = 2; }\n  }\n  return r;\n}\n");
        check(lplain >= 1 && lguard == lplain + 1,
              "RC32: `3 if c` lowers a guard branch after the pattern compare (" +
              std::to_string(lplain) + " -> " + std::to_string(lguard) + " branches)");
    }

    // ── TC64: keyed struct-returning calls write a zeroed private temp ──
    {
        const std::string src2 =
            "struct S { a: i64; b: i64; }\n"
            "fn pick(x: S) -> S { return x; }\n"
            "fn fwd(x: S) -> S { return pick(x); }\n"
            "fn main() -> i64 { let mut q: S = S{a: 1, b: 2}; q = pick(q); return q.a; }\n";
        Opts keyed; keyed.keyed = true;
        std::vector<ThinFunction> kf, lf;
        why.clear();
        Outcome rk = lower_all(src2, keyed, &why, &kf);
        std::string why_l;
        Outcome rl = lower_all(src2, Opts{}, &why_l, &lf);
        // main: `q = pick(q)` passes q's slot AND targets q.
        auto shape = [&](const ThinFunction* f, int32_t& dest, int32_t& argsrc,
                         bool& zeroed, bool& copied_out) {
            dest = 0; argsrc = 0; zeroed = false; copied_out = false;
            if (!f) return;
            for (const auto& b : f->blocks) {
                for (size_t k = 0; k < b.instrs.size(); ++k) {
                    const auto& in = b.instrs[k];
                    if (in.op != ThinOp::CallScript || in.args.size() < 2) continue;
                    dest = in.arg_frame_offs[0];
                    argsrc = in.arg_frame_offs[1];
                    // 16 zero bytes stored to the dest before the call
                    int32_t zbytes = 0;
                    for (size_t j = 0; j < k; ++j) {
                        const auto& z = b.instrs[j];
                        if (z.op == ThinOp::StoreFrame && z.src2 == 0 && z.meta.field_off == 1 &&
                            z.meta.frame_off >= dest && z.meta.frame_off < dest + 16)
                            zbytes += z.meta.width;
                    }
                    zeroed = zbytes == 16;
                    for (size_t j = k + 1; j < b.instrs.size(); ++j) {
                        const auto& c = b.instrs[j];
                        if (c.op == ThinOp::CopyBytes && c.dst == 0 && c.meta.field_off == dest &&
                            c.meta.len == 16 && c.meta.frame_off == argsrc)
                            copied_out = true;
                    }
                    return;
                }
            }
        };
        int32_t kd, ka, ld, la; bool kz, kc, lz, lc;
        shape(find_fn(kf, "main"), kd, ka, kz, kc);
        shape(find_fn(lf, "main"), ld, la, lz, lc);
        check(rk == Outcome::Lowered && kd < 0 && kd != ka && kz && kc,
              "TC64: keyed `q = pick(q)` calls into a zeroed private temp, then copies it to q (" + why + ")");
        check(rl == Outcome::Lowered && ld < 0 && ld == la && !lc,
              "TC64 control: the legacy call still writes q directly (" + why_l + ")");
        // fwd: `return pick(x)` forwards the caller's hidden pointer (a VReg).
        bool fwd_ok = false;
        if (const ThinFunction* f = find_fn(kf, "fwd")) {
            bool call_into_temp = false, copy_to_vptr = false;
            for (const auto& b : f->blocks)
                for (const auto& in : b.instrs) {
                    if (in.op == ThinOp::CallScript && !in.args.empty())
                        call_into_temp = in.args[0] == 0 && in.arg_frame_offs[0] < 0;
                    if (call_into_temp && in.op == ThinOp::CopyBytes && in.dst != 0 && in.meta.len == 16)
                        copy_to_vptr = true;
                }
            fwd_ok = call_into_temp && copy_to_vptr;
        }
        check(fwd_ok, "TC64: keyed `return pick(x)` goes through a private temp to the hidden pointer");
    }

    // ── R2-1: a 2048-arm else-if chain lowers (iterative chain walk) ──
    // Two parser-maximum 1024-arm chains, the second the only statement of the
    // first one's braced else block (an else-if link). The recursive walkers
    // needed 2 depth levels per arm (> 4000 here) and threw; the WASM cap
    // (256) refused anything past ~128 arms. With budget checks on, the cost
    // fold (if_chain_cost) runs too. The variant whose first else block holds
    // two statements (so it is not a link and goes through lower_block) must
    // lower as well.
    {
        auto chain = [](bool link) {
            std::string s = "fn main(x: i64) -> i64 {\n    let mut r: i64 = 0;\n";
            int v = 0;
            for (int part = 0; part < 2; ++part) {
                for (int k = 0; k < 1024; ++k, ++v)
                    s += std::string(k == 0 ? "    if" : "    } else if") + " (x == " + std::to_string(v) +
                         ") { r = " + std::to_string(v) + "; ";
                if (part == 0) s += link ? "} else {\n" : "} else {\n    r = 1;\n";
            }
            s += "} else { r = 0 - 1; }\n}\n    return r;\n}\n";
            return s;
        };
        for (bool link : {true, false}) {
            Opts o; o.budget = true;
            std::vector<ThinFunction> kept;
            why.clear();
            Outcome r = Outcome::ParseError;
            std::string thrown;
            try { r = lower_all(chain(link), o, &why, &kept); }
            catch (const std::exception& e) { thrown = e.what(); }
            size_t branches = 0;
            if (const ThinFunction* f = find_fn(kept, "main"))
                for (const auto& b : f->blocks)
                    if (b.term.kind == TermKind::Branch) ++branches;
            check(thrown.empty() && r == Outcome::Lowered && branches >= 2048,
                  std::string("R2-1: a 2048-arm else-if chain ") + (link ? "(braced link)" : "(non-link else)") +
                  " lowers with one Branch per arm (branches=" + std::to_string(branches) +
                  (thrown.empty() ? "" : ", threw: " + thrown) + (why.empty() ? "" : ", " + why) + ")");
        }
    }

    std::printf("fix_lower_failclosed_test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}
