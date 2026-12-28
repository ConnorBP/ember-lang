// x86ir_emit_repair_test — emit-only regression checks for the x86 IR
// emitter (emit_x64) repair pass. Runs on any host (it never executes the
// emitted x86 bytes): thin_emit.cpp is built into ember_frontend everywhere.
//
//   [R3/R4] F121 port: a value read from a mutable local whose slot is
//           rewritten while the value is live gets a PRIVATE emitter home
//           (the prologue's frame grows); a function without such a hazard
//           gets no emitter bytes at all.
//   [R5]    F22: an undefined / unhomed VReg, or VReg 0, is a compile error
//           (no "trust rax / trust xmm0"); a register-only value that is
//           read after another instruction clobbered rax gets an 8-byte home.
//   [R2]    the FINAL frame (lowering frame + emitter homes) is capped at
//           THIN_MAX_FRAME_BYTES (bounds the per-call stack use the conc
//           depth clamps assume).
//   [R6]    F163: a `ud2` follows every trap-stub call (FF D0 0F 0B).
//   [R8]    K3: a plain bool reload is zero-extended from its low byte
//           (a bare `movzx eax, al`, 0F B6 C0, not only setcc's 48 0F B6 C0).
//
// Round 2 (fix2):
//   [TC5]   F32: only a prim=Void registered struct takes the by-value struct
//           convention; a struct-sentinel call operand typed as an opaque
//           handle that NAMES a registered struct is a compile error (it was
//           copied as the whole struct into a one-word stash slot).
//   [TC20]  F14: a block id / branch target / TryCatch catch slot outside
//           the function's blocks is a compile error (was an OOB read of
//           block_labels).
//   [RC39]  parameters are not VRegs 1..N any more (an undefined VReg that
//           matches a parameter number used to read the script argument);
//           an untyped StoreGlobal of a slice/lambda VReg is refused.
//   [TC43]  stack probes: a frame above 2 KiB / an argument stash above
//           1 KiB is allocated one page at a time (`sub rsp,4096; test
//           [rsp],eax` ..., ending with a read of its lowest word).
//   [TC91]  fn_slot_count without an allowlist still range-checks the handle.
//   [RC24]  under gc_env a lambda call result uses the lowering's ROOTED
//           16-byte home (env word in gc_ptr_frame_offs), not an unrooted
//           emitter slot.
//
// Round 3 (fix3):
//   [RX1]   (RC51 mirror) the prologue's rbx save slot and every regalloc
//           save slot must lie inside the allocated frame: a slot reaching
//           [rbp+0] is a compile error, a slot below the lowered frame grows
//           the frame (so frame_size 0 + rbx_save_offset -1 MiB hits the
//           frame cap instead of writing 1 MiB below rsp).
//   [TC5]   (RV7) a REGISTERED empty struct (size 0) passed by value still
//           compiles (0 stash words); only an unregistered name is refused.
//   [TC43]  (RV8) the big-frame / big-stash lang regression's source,
//           lowered by the frontend and emitted by emit_x64 (`ember test`
//           never runs emit_x64 on it).
//
// Round 3b (final):
//   [CX24]  a frameless leaf the loader accepts (frame_size 0, rbx slot -8
//           or -16) that also needs an emitter home: the frame covers the rbx
//           slot and the home lands below it (rbp-24), never on it.
//
//   [RH]    (RV-arm64loader-5 x86 twin, round 3b review) a raw reload must
//           stay inside its home: a bool home at -9 moved as an f64, or used
//           as a pair head, and an i64 home at -8 used as a pair head (its
//           second word would be [rbp+0], the saved rbp), fail the compile;
//           i64 homes at -24 emit. Review follow-up: an i64 pair head at -16
//           with rbx saved at -8 (its second word is the saved rbx) and a
//           bool word of an explicit two-word call operand fail too.
//
// CI (keyed_dispatch_modules xhandle k2k/k2i thin):
//   [XH]    a keyed caller with an intra allowlist AND the module records
//           tables skips the INTRA guard for a bit-63 (`&mod::fn`) handle
//           (`bt rax,63; jb` before `cmp rax, slot_count`), leaving it to the
//           validated cross branch of the keyed indirect resolve; without the
//           records tables, or for a non-keyed caller, no skip is emitted.

#include "../src/engine.hpp"
#include "../src/thin_emit.hpp"
#include "../src/call_layout.hpp"
#include "../src/thin_lower.hpp"
#include "../src/thin_ir.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"
#include "../src/globals.hpp"
#include "../src/ast.hpp"
#include "../src/module_layout.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;

static int g_fail = 0;
static void ck(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_fail;
}

// Lower one script function (no passes, no regalloc).
static bool lower_fn(const char* src, const std::string& name, ThinFunction& out,
                     StructLayoutTable& layouts, bool use_context_reg = false) {
    auto lr = tokenize(src, "<t>");
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("  parse failed\n"); return false; }
    static Program prog;   // FuncDecls / Types must outlive the ThinFunction
    prog = std::move(pr.program);
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si++; }
    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable ov;
    layouts = build_struct_layouts(prog);
    auto sr = sema(prog, natives, slots, 0, &ov, &layouts);
    if (!sr.ok) { std::printf("  sema failed: %s\n", sr.errors[0].msg.c_str()); return false; }
    static GlobalsBlock gb;
    g_globals_for_codegen = &gb;
    CodeGenCtx ctx;
    ctx.natives = &natives; ctx.script_slots = &slots; ctx.structs = &layouts;
    ctx.use_context_reg = use_context_reg;
    for (auto& fn : prog.funcs)
        if (fn.name == name) { out = lower_function(fn, ctx); return true; }
    return false;
}

// The prologue is optional `endbr64` (F3 0F 1E FA) + `push rbp; mov rbp,rsp; sub rsp, imm32` (55 48 89 E5 48 81 EC imm32).
static int64_t prologue_frame(const std::vector<uint8_t>& b) {
    size_t o = 0;
    if (b.size() >= 4 && b[0] == 0xF3 && b[1] == 0x0F && b[2] == 0x1E && b[3] == 0xFA) o = 4;
    if (b.size() < o + 11 || b[o] != 0x55 || b[o + 4] != 0x48 || b[o + 5] != 0x81 || b[o + 6] != 0xEC) return -1;
    return int64_t(uint32_t(b[o + 7]) | (uint32_t(b[o + 8]) << 8) | (uint32_t(b[o + 9]) << 16) | (uint32_t(b[o + 10]) << 24));
}
static bool contains(const std::vector<uint8_t>& b, const std::vector<uint8_t>& pat) {
    if (pat.size() > b.size()) return false;
    for (size_t i = 0; i + pat.size() <= b.size(); ++i) {
        bool m = true;
        for (size_t k = 0; k < pat.size() && m; ++k) m = b[i + k] == pat[k];
        if (m) return true;
    }
    return false;
}
static bool emit_throws(const ThinFunction& f, const CodeGenCtx& ctx, std::string* msg = nullptr) {
    try { (void)emit_x64(f, ctx); } catch (const std::exception& e) { if (msg) *msg = e.what(); return true; }
    return false;
}

static ThinInstr ins(ThinOp op, VReg dst, VReg s1, VReg s2, int32_t off, const Type* ty) {
    ThinInstr in;
    in.op = op; in.dst = dst; in.src1 = s1; in.src2 = s2;
    in.meta.frame_off = off; in.meta.type = ty; in.meta.width = 8;
    return in;
}
static ThinFunction one_block(int32_t frame_size, const Type* ret) {
    ThinFunction f;
    f.name = "t";
    f.ret_type = ret;
    f.frame.frame_size = frame_size;
    f.frame.next_local_off = 8;
    ThinBlock b; b.id = 0;
    f.blocks.push_back(b);
    return f;
}

int main() {
    // ── [R3/R4] private homes ──
    {
        StructLayoutTable lay;
        ThinFunction f;
        const char* src =
            "fn f() -> i64 { let mut a: i64 = 5; let r: i64 = a + (a = 9); return r; }\n"
            "fn g() -> i64 { let a: i64 = 5; let b: i64 = a + 1; return b; }\n";
        ck(lower_fn(src, "f", f, lay), "[R3] lower f");
        CodeGenCtx ctx; ctx.structs = &lay;
        CompiledFn cf = emit_x64(f, ctx);
        const int64_t fr = prologue_frame(cf.bytes);
        ck(fr >= int64_t(f.frame.frame_size) + 16,
           "[R3] `a + (a = 9)`: the read of `a` gets a private home (frame grows past the lowering frame)");
        ThinFunction g;
        ck(lower_fn(src, "g", g, lay), "[R3] lower g");
        CompiledFn cg = emit_x64(g, ctx);
        ck(prologue_frame(cg.bytes) == int64_t(g.frame.frame_size),
           "[R3] no write-while-live hazard: no emitter homes (frame == lowering frame)");
    }
    // ── [R5] fail closed ──
    {
        CodeGenCtx ctx;
        ThinFunction f = one_block(32, &type_i64());
        f.blocks[0].term.kind = TermKind::Return;
        f.blocks[0].term.ret = 9;                       // never defined
        std::string m;
        ck(emit_throws(f, ctx, &m) && m.find("no frame home") != std::string::npos,
           "[R5] returning an undefined int VReg is a compile error (no trust-rax)");
        ThinFunction g = one_block(32, &type_f64());
        g.blocks[0].term.kind = TermKind::Return;
        g.blocks[0].term.ret = 9;
        ck(emit_throws(g, ctx), "[R5] returning an undefined float VReg is a compile error (no trust-xmm0)");
        ThinFunction h = one_block(32, &type_i64());
        ThinInstr a = ins(ThinOp::Add, 1, 0, 0, -16, &type_i64());   // src1 = VReg 0
        h.blocks[0].instrs.push_back(a);
        h.blocks[0].term.kind = TermKind::Return;
        h.blocks[0].term.ret = 1;
        ck(emit_throws(h, ctx), "[R5] reading VReg 0 is a compile error");
        // v1 is register-only (no frame_off); v2's def clobbers rax before the
        // Return reads v1 -> v1 must get an emitter home (frame grows by 16).
        ThinFunction k = one_block(32, &type_i64());
        ThinInstr c1 = ins(ThinOp::ConstInt, 1, 0, 0, 0, &type_i64()); c1.imm.i = 7;
        ThinInstr c2 = ins(ThinOp::ConstInt, 2, 0, 0, -16, &type_i64()); c2.imm.i = 99;
        k.blocks[0].instrs = {c1, c2};
        k.blocks[0].term.kind = TermKind::Return;
        k.blocks[0].term.ret = 1;
        bool threw = emit_throws(k, ctx);
        ck(!threw, "[R5] a register-only value read after a clobber still compiles");
        if (!threw) {
            CompiledFn ck_ = emit_x64(k, ctx);
            ck(prologue_frame(ck_.bytes) == 48, "[R5] ... and is given an 8-byte emitter home (frame 32 -> 48)");
        }
        // A parameter VReg number that an instruction defines must NOT
        // inherit the parameter's frame slot.
        ThinFunction p = one_block(32, &type_i64());
        ThinFramePlan::ParamSpill ps; ps.name = "x"; ps.ty = &type_i64(); ps.off = -16; ps.word0 = 0; ps.nwords = 1;
        p.frame.params.push_back(ps);
        ThinInstr d1 = ins(ThinOp::ConstInt, 1, 0, 0, 0, &type_i64()); d1.imm.i = 5;   // defines v1, register-only
        ThinInstr d2 = ins(ThinOp::ConstInt, 2, 0, 0, -24, &type_i64()); d2.imm.i = 6;
        p.blocks[0].instrs = {d1, d2};
        p.blocks[0].term.kind = TermKind::Return;
        p.blocks[0].term.ret = 1;
        CompiledFn cp = emit_x64(p, ctx);
        ck(prologue_frame(cp.bytes) == 48,
           "[R5] a defined VReg 1 is not seeded with param slot -16 (it gets its own home)");
    }
    // ── [R2] frame ceiling ──
    {
        CodeGenCtx ctx;
        ThinFunction ok = one_block(int32_t(THIN_MAX_FRAME_BYTES), &type_i64());
        ThinInstr c = ins(ThinOp::ConstInt, 1, 0, 0, -16, &type_i64()); c.imm.i = 1;
        ok.blocks[0].instrs = {c};
        ok.blocks[0].term.kind = TermKind::Return; ok.blocks[0].term.ret = 1;
        ck(!emit_throws(ok, ctx), "[R2] a frame of exactly THIN_MAX_FRAME_BYTES compiles");
        ThinFunction over = ok;
        over.frame.frame_size = int32_t(THIN_MAX_FRAME_BYTES) + 16;
        std::string m;
        ck(emit_throws(over, ctx, &m) && m.find("limit") != std::string::npos,
           "[R2] a lowering frame above the cap is refused");
        ThinFunction homes = ok;     // at the cap + one emitter pair home
        ThinInstr ms = ins(ThinOp::MakeSlice, 2, 0, 0, -32, &type_i64());
        ms.meta.len = 1;
        homes.blocks[0].instrs.push_back(ms);
        ck(emit_throws(homes, ctx), "[R2] emitter homes pushing the final frame over the cap are refused");
    }
    // ── [R6] ud2 after the trap-stub call ──
    {
        CodeGenCtx ctx;
        ctx.target_arch = TargetArch::X64_Win64;
        ctx.trap_stub = reinterpret_cast<void*>(uintptr_t(0x1000));
        ctx.trap_ctx = reinterpret_cast<void*>(uintptr_t(0x2000));
        ThinFunction f = one_block(32, &type_i64());
        f.blocks[0].term.kind = TermKind::Trap;
        CompiledFn cf = emit_x64(f, ctx);
        ck(contains(cf.bytes, {0xFF, 0xD0, 0x0F, 0x0B}), "[R6] `call rax; ud2` at the Win64 trap-stub call");
        ctx.target_arch = TargetArch::X64_SysV;
        CompiledFn cfs = emit_x64(f, ctx);
        ck(contains(cfs.bytes, {0x41, 0xFF, 0xD3, 0x0F, 0x0B}), "[R6] `call r11; ud2` at the SysV trap-stub call");
    }
    // ── [R8] bool zero-extension ──
    {
        StructLayoutTable lay;
        ThinFunction f;
        const char* src =
            "struct B { f: bool; pad: i64; }\n"
            "fn p() -> i64 { let s: B = B { f: false, pad: 1 }; if (s.f) { return 1; } return 0; }\n";
        ck(lower_fn(src, "p", f, lay), "[R8] lower p");
        CodeGenCtx ctx; ctx.structs = &lay;
        CompiledFn cf = emit_x64(f, ctx);
        bool bare = false;
        for (size_t i = 1; i + 3 <= cf.bytes.size(); ++i)
            if (cf.bytes[i] == 0x0F && cf.bytes[i + 1] == 0xB6 && cf.bytes[i + 2] == 0xC0 && cf.bytes[i - 1] != 0x48)
                bare = true;
        ck(bare, "[R8] the bool field reload is zero-extended from its low byte (movzx eax, al)");
    }
    // ── [TC5] handle-typed struct sentinel ──
    {
        StructLayoutTable lay;
        StructLayout big; big.size = 24;
        lay["S"] = big;
        static Type handle_s;               // an opaque handle NAMING a registered struct
        handle_s.prim = Prim::I64; handle_s.struct_name = "S";
        static Type value_s;                // the real by-value struct type
        value_s.prim = Prim::Void; value_s.struct_name = "S";
        CodeGenCtx ctx; ctx.structs = &lay;
        auto mk = [&](const Type* argty) {
            ThinFunction f = one_block(64, &type_i64());
            ThinInstr c = ins(ThinOp::CallScript, 0, 0, 0, 0, nullptr);
            c.meta.slot = 0; c.ret_type = nullptr;
            c.args = {0}; c.arg_frame_offs = {-40}; c.arg_types = {argty};
            f.blocks[0].instrs = {c};
            f.blocks[0].term.kind = TermKind::Return; f.blocks[0].term.ret = 0;
            return f;
        };
        std::string m;
        ck(emit_throws(mk(&handle_s), ctx, &m) && m.find("unknown layout") != std::string::npos,
           "[TC5] a struct-sentinel arg typed as a handle naming a registered struct is refused");
        ck(!emit_throws(mk(&value_s), ctx), "[TC5] the same call with the by-value struct type compiles");
        // RV7 (round 3): a REGISTERED empty struct (layout size 0, accepted
        // by sema and run by ARM64 / WASM) takes 0 stash words and must still
        // compile; only an UNREGISTERED struct name is "unknown layout".
        StructLayout empty; empty.size = 0;
        lay["E"] = empty;
        static Type value_e; value_e.prim = Prim::Void; value_e.struct_name = "E";
        static Type value_u; value_u.prim = Prim::Void; value_u.struct_name = "NotRegistered";
        ck(!emit_throws(mk(&value_e), ctx, &m),
           "[TC5] a registered size-0 struct argument compiles (0 stash words)");
        {
            // (e: E, k: i64): k lands in stash word 0 -> rcx; nothing is copied for e
            ThinFunction f = one_block(64, &type_i64());
            ThinInstr k = ins(ThinOp::ConstInt, 1, 0, 0, -16, &type_i64()); k.imm.i = 41;
            ThinInstr c = ins(ThinOp::CallScript, 2, 0, 0, -24, &type_i64());
            c.meta.slot = 0; c.ret_type = &type_i64();
            c.args = {0, 1}; c.arg_frame_offs = {-40, -1}; c.arg_types = {&value_e, &type_i64()};
            f.blocks[0].instrs = {k, c};
            f.blocks[0].term.kind = TermKind::Return; f.blocks[0].term.ret = 2;
            ck(!emit_throws(f, ctx, &m), "[TC5] (empty struct, i64) script call compiles");
        }
        ck(emit_throws(mk(&value_u), ctx, &m) && m.find("unknown layout") != std::string::npos,
           "[TC5] a struct-sentinel arg naming an unregistered struct is still refused");
        // ...and through the real frontend (sema accepts an empty struct by value)
        StructLayoutTable lay2;
        ThinFunction mf;
        ck(lower_fn("struct E { }\nfn f(e: E, k: i64) -> i64 { return k + 1; }\n"
                    "fn main() -> i64 { let e: E = E {}; return f(e, 41); }\n", "main", mf, lay2),
           "[TC5] lower main (empty struct by value)");
        CodeGenCtx ctx2; ctx2.structs = &lay2;
        ck(!emit_throws(mf, ctx2, &m), "[TC5] emit_x64 compiles a lowered empty-struct call");
    }
    // ── [RX1] prologue save slots inside the allocated frame (RC51 mirror) ──
    {
        CodeGenCtx ctx;
        auto fn = [](int32_t fs, int32_t rso) {
            ThinFunction f = one_block(fs, &type_i64());
            f.frame.rbx_save_offset = rso;
            ThinInstr c = ins(ThinOp::ConstInt, 1, 0, 0, -16, &type_i64()); c.imm.i = 1;
            f.blocks[0].instrs = {c};
            f.blocks[0].term.kind = TermKind::Return; f.blocks[0].term.ret = 1;
            return f;
        };
        std::string m;
        CompiledFn d = emit_x64(fn(32, -8), ctx);
        ck(prologue_frame(d.bytes) == 32, "[RX1] default rbx slot -8 in a 32-byte frame: frame unchanged");
        CompiledFn g = emit_x64(fn(32, -64), ctx);
        ck(prologue_frame(g.bytes) == 64 &&
           contains(g.bytes, {0x48, 0x89, 0x9D, 0xC0, 0xFF, 0xFF, 0xFF}),   // mov [rbp-64], rbx
           "[RX1] an rbx slot below the lowered frame grows the frame to cover it (32 -> 64)");
        CompiledFn z = emit_x64(fn(0, -8), ctx);
        ck(prologue_frame(z.bytes) == 16,
           "[RX1] frame_size 0 + rbx slot -8: the slot is allocated (no write below rsp)");
        ck(emit_throws(fn(0, -(1 << 20)), ctx, &m) && m.find("limit") != std::string::npos,
           "[RX1] frame_size 0 + rbx slot -1 MiB (accepted by the pre-RX2 .em validator) is refused by the frame cap");
        // CX-24 (round 3b): a frameless leaf the loader accepts (frame_size 0,
        // rbx_save_offset in [-16, -8]) that ALSO needs an emitter home. The
        // emitter homes are allocated below the folded rbx slot, never on it
        // (before RX1, with rso -8, the frame was 16 and the first 8-byte
        // home was alloc(8) = -8, the rbx save slot itself: the epilogue
        // reloaded rbx from v1). v1 is register-only and v2's def clobbers
        // rax before the Return reads v1, so v1 gets a home.
        for (int32_t rso : {-8, -16}) {
            ThinFunction lf = one_block(0, &type_i64());
            lf.frame.rbx_save_offset = rso;
            ThinInstr c1 = ins(ThinOp::ConstInt, 1, 0, 0, 0, &type_i64()); c1.imm.i = 7;
            ThinInstr c2 = ins(ThinOp::ConstInt, 2, 0, 0, 0, &type_i64()); c2.imm.i = 99;
            lf.blocks[0].instrs = {c1, c2};
            lf.blocks[0].term.kind = TermKind::Return; lf.blocks[0].term.ret = 1;
            std::string lm;
            const bool threw = emit_throws(lf, ctx, &lm);
            ck(!threw, rso == -8 ? "[CX24] frameless leaf, rbx slot -8, one emitter home: compiles"
                                 : "[CX24] frameless leaf, rbx slot -16, one emitter home: compiles");
            if (threw) { std::printf("  %s\n", lm.c_str()); continue; }
            CompiledFn lc = emit_x64(lf, ctx);
            const uint8_t r = uint8_t(rso);   // disp32 low byte (F8 / F0)
            ck(prologue_frame(lc.bytes) == 32 &&
               contains(lc.bytes, {0x48, 0x89, 0x9D, r, 0xFF, 0xFF, 0xFF}) &&      // mov [rbp+rso], rbx
               contains(lc.bytes, {0x48, 0x89, 0x85, 0xE8, 0xFF, 0xFF, 0xFF}) &&   // mov [rbp-24], rax (v1's home)
               !contains(lc.bytes, {0x48, 0x89, 0x85, 0xF8, 0xFF, 0xFF, 0xFF}) &&  // no rax home at -8 ...
               !contains(lc.bytes, {0x48, 0x89, 0x85, 0xF0, 0xFF, 0xFF, 0xFF}),    // ... or at -16
               rso == -8 ? "[CX24] rbx slot -8: frame 32, v1's home at rbp-24 (below the folded rbx slot, not on it)"
                         : "[CX24] rbx slot -16: frame 32, v1's home at rbp-24 (below the folded rbx slot, not on it)");
        }
        ck(emit_throws(fn(32, 0), ctx, &m) && m.find("save slot") != std::string::npos,
           "[RX1] an rbx slot at [rbp+0] (saved rbp) is refused");
        ck(emit_throws(fn(32, -4), ctx, &m) && m.find("save slot") != std::string::npos,
           "[RX1] an rbx slot reaching [rbp+0] (-4..+4) is refused");
        ck(emit_throws(fn(32, 16), ctx, &m), "[RX1] an rbx slot above rbp (return address) is refused");
        // regalloc save slots (thf.ra) get the same treatment
        ThinFunction r = fn(64, -8);
        r.ra.enabled = true;
        r.ra.used_reg_ids = {int32_t(Reg::r12)};
        r.ra.save_offsets = {-200};
        CompiledFn rr = emit_x64(r, ctx);
        ck(prologue_frame(rr.bytes) == 208, "[RX1] a regalloc save slot below the frame grows it (64 -> 208)");
        ThinFunction rb = r; rb.ra.save_offsets = {0};
        ck(emit_throws(rb, ctx, &m) && m.find("save slot") != std::string::npos,
           "[RX1] a regalloc save slot at [rbp+0] is refused");
        ThinFunction rm = r; rm.ra.save_offsets.clear();
        ck(emit_throws(rm, ctx, &m) && m.find("mismatch") != std::string::npos,
           "[RX1] save_offsets not parallel to used_reg_ids is refused (no OOB read)");
    }
    // ── [TC20] out-of-range block ids ──
    {
        CodeGenCtx ctx; ctx.use_context_reg = true;
        ThinFunction f = one_block(32, &type_i64());
        ThinInstr tc = ins(ThinOp::TryCatch, 0, 0, 0, -16, nullptr);
        tc.meta.slot = 7;                      // only block 0 exists
        f.blocks[0].instrs = {tc};
        f.blocks[0].term.kind = TermKind::Trap;
        std::string m;
        ck(emit_throws(f, ctx, &m) && m.find("out-of-range block") != std::string::npos,
           "[TC20] TryCatch naming catch block 7 of a 1-block function is a compile error");
        ThinFunction g = f;
        g.blocks[0].instrs[0].meta.slot = -1;  // negative slot
        ck(emit_throws(g, ctx), "[TC20] a negative TryCatch catch slot is a compile error");
        ThinFunction j = one_block(32, &type_i64());
        j.blocks[0].term.kind = TermKind::Jmp; j.blocks[0].term.target = 3;
        ck(emit_throws(j, ctx, &m) && m.find("out-of-range block") != std::string::npos,
           "[TC20] a jump to block 3 of a 1-block function is a compile error");
        ThinFunction b = one_block(32, &type_i64());
        ThinInstr c1 = ins(ThinOp::ConstInt, 1, 0, 0, -16, &type_i64()); c1.imm.i = 1;
        b.blocks[0].instrs = {c1};
        b.blocks[0].term.kind = TermKind::Branch; b.blocks[0].term.cond = 1;
        b.blocks[0].term.target = 0; b.blocks[0].term.false_target = 9;
        ck(emit_throws(b, ctx), "[TC20] a branch false-target past the last block is a compile error");
    }
    // ── [RC39] no parameter-VReg seeding; untyped pair StoreGlobal ──
    {
        CodeGenCtx ctx;
        ThinFunction f = one_block(32, &type_i64());
        ThinFramePlan::ParamSpill ps; ps.name = "x"; ps.ty = &type_i64(); ps.off = -16; ps.word0 = 0; ps.nwords = 1;
        f.frame.params.push_back(ps);
        f.blocks[0].term.kind = TermKind::Return;
        f.blocks[0].term.ret = 1;               // never defined: NOT the parameter x
        std::string m;
        ck(emit_throws(f, ctx, &m) && m.find("no frame home") != std::string::npos,
           "[RC39] an undefined VReg 1 does not read parameter 1 (compile error)");
        static Type sl; sl.is_slice = true; sl.prim = Prim::Void;
        static Type elem; elem.prim = Prim::I64;
        sl.elem = std::shared_ptr<Type>(&elem, [](Type*) {});
        ThinFunction g = one_block(64, &type_i64());
        ThinInstr ms = ins(ThinOp::MakeSlice, 2, 0, 0, -32, &sl); ms.meta.len = 2;
        ThinInstr st = ins(ThinOp::StoreGlobal, 0, 2, 0, 0, nullptr);  // no meta.type
        st.meta.addend = 0;
        ThinInstr c = ins(ThinOp::ConstInt, 4, 0, 0, -48, &type_i64()); c.imm.i = 0;
        g.blocks[0].instrs = {ms, st, c};
        g.blocks[0].term.kind = TermKind::Return; g.blocks[0].term.ret = 4;
        ck(emit_throws(g, ctx, &m) && m.find("no meta.type") != std::string::npos,
           "[RC39] an untyped StoreGlobal of a slice VReg is refused (ambiguous rebase)");
        g.blocks[0].instrs[1].meta.type = &sl;
        ck(!emit_throws(g, ctx), "[RC39] ... and compiles once the store is typed");
    }
    // ── [TC43] stack probes ──
    {
        CodeGenCtx ctx;
        auto frame_fn = [](int32_t fs) {
            ThinFunction f = one_block(fs, &type_i64());
            ThinInstr c = ins(ThinOp::ConstInt, 1, 0, 0, -16, &type_i64()); c.imm.i = 1;
            f.blocks[0].instrs = {c};
            f.blocks[0].term.kind = TermKind::Return; f.blocks[0].term.ret = 1;
            return f;
        };
        // 20000-byte frame: rsp moves down one page at a time with a read of
        // [rsp] after each step (4 x 4096, then 3616), never reading below rsp.
        CompiledFn cb = emit_x64(frame_fn(20000), ctx);
        ck(contains(cb.bytes, {0x55, 0x48, 0x89, 0xE5,
                               0x48, 0x81, 0xEC, 0x00, 0x10, 0x00, 0x00, 0x85, 0x04, 0x24,   // sub rsp,4096; test [rsp]
                               0x48, 0x81, 0xEC, 0x00, 0x10, 0x00, 0x00, 0x85, 0x04, 0x24,
                               0x48, 0x81, 0xEC, 0x00, 0x10, 0x00, 0x00, 0x85, 0x04, 0x24,
                               0x48, 0x81, 0xEC, 0x00, 0x10, 0x00, 0x00, 0x85, 0x04, 0x24,
                               0x48, 0x81, 0xEC, 0x20, 0x0E, 0x00, 0x00, 0x85, 0x04, 0x24}), // sub rsp,3616; test [rsp]
           "[TC43] a 20000-byte frame is allocated page by page, reading [rsp] after each step");
        // 3008-byte frame (> kFrameProbeMin, < a page): one step + a read of its lowest word.
        CompiledFn cm = emit_x64(frame_fn(3008), ctx);
        ck(contains(cm.bytes, {0x55, 0x48, 0x89, 0xE5, 0x48, 0x81, 0xEC, 0xC0, 0x0B, 0x00, 0x00,
                               0x85, 0x04, 0x24}),
           "[TC43] a 3008-byte frame reads its lowest word (so an unprobed stash below stays within a page)");
        CompiledFn cs = emit_x64(frame_fn(2048), ctx);
        ck(prologue_frame(cs.bytes) == 2048 && !contains(cs.bytes, {0x85, 0x04, 0x24}),
           "[TC43] a 2048-byte frame gets no probes");
        // a 6000-byte struct passed by value: the argument stash is probed too
        StructLayoutTable lay;
        StructLayout huge; huge.size = 6000;
        lay["H"] = huge;
        static Type hv; hv.prim = Prim::Void; hv.struct_name = "H";
        CodeGenCtx sctx; sctx.structs = &lay; sctx.target_arch = TargetArch::X64_Win64;
        ThinFunction f = frame_fn(6016);
        ThinInstr call = ins(ThinOp::CallScript, 0, 0, 0, 0, nullptr);
        call.meta.slot = 0; call.ret_type = nullptr;
        call.args = {0}; call.arg_frame_offs = {-6016}; call.arg_types = {&hv};
        f.blocks[0].instrs.insert(f.blocks[0].instrs.begin(), call);
        CompiledFn cf = emit_x64(f, sctx);
        // 750 stash words (6000) + shadow (32) + 746 outgoing words (5968):
        // total 12000. A bridge read of [rsp] (the frame's lowest word), then
        // page steps 4096, 4096, 3808, each followed by a read of [rsp].
        ck(contains(cf.bytes, {0x85, 0x04, 0x24,                                        // test [rsp]
                               0x48, 0x81, 0xEC, 0x00, 0x10, 0x00, 0x00, 0x85, 0x04, 0x24,
                               0x48, 0x81, 0xEC, 0x00, 0x10, 0x00, 0x00, 0x85, 0x04, 0x24,
                               0x48, 0x81, 0xEC, 0xE0, 0x0E, 0x00, 0x00, 0x85, 0x04, 0x24}),
           "[TC43] a 12000-byte argument stash is allocated page by page from a read of [rsp]");
        // RV8 (round 3): the lang regression valid_fix2_x86ir_big_frame_stash_probe
        // never reaches emit_x64 in `ember test` (no --passes: the x86 tree-walker /
        // emit_arm64 / the interpreter). Its source, lowered by the real frontend
        // and emitted by emit_x64 here, on every host.
        const char* probe_src =
            "struct Big { v: i64[800]; tag: i64; }\n"
            "fn sum_ends(b: Big, k: i64) -> i64 { return b.v[0] + b.v[799] + b.tag + k; }\n"
            "fn deep(n: i64) -> i64 {\n"
            "    let mut buf: i64[3000];\n    buf[0] = n;\n    buf[2999] = n * 2;\n"
            "    if (n == 0) { return buf[0] + buf[2999]; }\n"
            "    let r: i64 = deep(n - 1);\n    return r + buf[2999] - buf[0];\n}\n"
            "fn main() -> i64 {\n    let mut b: Big;\n    b.v[0] = 5;\n    b.v[799] = 7;\n    b.tag = 3;\n"
            "    let s: i64 = sum_ends(b, 1);\n    return deep(8) + s - 10;\n}\n";
        // (lower_fn re-parses into one static Program: emit each function
        //  before lowering the next, its Types live in that Program.)
        StructLayoutTable play;
        ThinFunction pdeep, pmain;
        CodeGenCtx pctx; pctx.structs = &play; pctx.target_arch = TargetArch::X64_Win64;
        ck(lower_fn(probe_src, "deep", pdeep, play), "[TC43] lower the probe program's deep()");
        CompiledFn cdeep = emit_x64(pdeep, pctx);
        ck(contains(cdeep.bytes, {0x55, 0x48, 0x89, 0xE5,
                                  0x48, 0x81, 0xEC, 0x00, 0x10, 0x00, 0x00, 0x85, 0x04, 0x24}),
           "[TC43] probe program: deep's 24 KB frame starts with `sub rsp,4096; test [rsp]`");
        ck(lower_fn(probe_src, "main", pmain, play), "[TC43] lower the probe program's main()");
        CompiledFn cmain = emit_x64(pmain, pctx);
        // 802 stash words (6416) + shadow (32) + 798 outgoing words (6384) =
        // 12832: a bridge read, 3 page steps, then 0x220 and a final read.
        ck(contains(cmain.bytes, {0x85, 0x04, 0x24,
                                  0x48, 0x81, 0xEC, 0x00, 0x10, 0x00, 0x00, 0x85, 0x04, 0x24,
                                  0x48, 0x81, 0xEC, 0x00, 0x10, 0x00, 0x00, 0x85, 0x04, 0x24,
                                  0x48, 0x81, 0xEC, 0x00, 0x10, 0x00, 0x00, 0x85, 0x04, 0x24,
                                  0x48, 0x81, 0xEC, 0x20, 0x02, 0x00, 0x00, 0x85, 0x04, 0x24}),
           "[TC43] probe program: main's 12832-byte sum_ends stash is probed page by page");
    }
    // ── [TC91] slot-count-only range check ──
    {
        auto mk = [] {
            ThinFunction f = one_block(48, &type_i64());
            ThinInstr h = ins(ThinOp::ConstInt, 1, 0, 0, -16, &type_i64()); h.imm.i = 3;
            ThinInstr ci = ins(ThinOp::CallIndirect, 2, 1, 0, -24, &type_i64());
            ci.ret_type = &type_i64();
            f.blocks[0].instrs = {h, ci};
            f.blocks[0].term.kind = TermKind::Return; f.blocks[0].term.ret = 2;
            return f;
        };
        CodeGenCtx ctx; ctx.fn_slot_count = 4; ctx.fn_allowlist_base = 0;
        CompiledFn c1 = emit_x64(mk(), ctx);
        ck(contains(c1.bytes, {0x48, 0x81, 0xF8, 0x04, 0x00, 0x00, 0x00}),
           "[TC91] fn_slot_count=4 without an allowlist: `cmp rax, 4` range check is emitted");
        CodeGenCtx none;
        CompiledFn c0 = emit_x64(mk(), none);
        ck(!contains(c0.bytes, {0x48, 0x81, 0xF8, 0x04, 0x00, 0x00, 0x00}),
           "[TC91] no slot count: no guard (documented fail-open)");
    }
    // ── [RC24] rooted lambda call-result home under gc_env ──
    {
        static Type lam; lam.prim = Prim::I64; lam.is_lambda = true;
        auto mk = [](bool rooted) {
            ThinFunction f = one_block(64, &type_i64());
            if (rooted) f.frame.gc_ptr_frame_offs = {-24};
            ThinInstr call = ins(ThinOp::CallScript, 2, 0, 0, -32, &lam);
            call.meta.slot = 0; call.ret_type = &lam;
            ThinInstr c = ins(ThinOp::ConstInt, 5, 0, 0, -56, &type_i64()); c.imm.i = 7;
            ThinInstr st = ins(ThinOp::StoreFrame, 0, 2, 0, -48, &lam);
            f.blocks[0].instrs = {call, c, st};
            f.blocks[0].term.kind = TermKind::Return; f.blocks[0].term.ret = 5;
            return f;
        };
        CodeGenCtx gctx; gctx.use_gc_env = true;
        CompiledFn cr = emit_x64(mk(true), gctx);
        ck(prologue_frame(cr.bytes) == 64 &&
           contains(cr.bytes, {0x48, 0x89, 0x85, 0xE0, 0xFF, 0xFF, 0xFF}) &&   // mov [rbp-32], rax
           contains(cr.bytes, {0x48, 0x89, 0x95, 0xE8, 0xFF, 0xFF, 0xFF}),     // mov [rbp-24], rdx (rooted env)
           "[RC24] gc_env: a lambda call result is homed at the lowering's rooted slot (no emitter home)");
        CompiledFn cu = emit_x64(mk(false), gctx);
        ck(prologue_frame(cu.bytes) == 80,
           "[RC24] gc_env: an unrooted lambda frame_off is not trusted (16-byte emitter home)");
        CodeGenCtx plain;
        CompiledFn cp = emit_x64(mk(true), plain);
        ck(prologue_frame(cp.bytes) == 80, "[RC24] without gc_env the emitter home is kept");
    }
    // ── [XH] keyed caller: the intra guard lets a bit-63 cross-module handle
    //    through to the keyed indirect resolve's validated cross branch ──
    {
        auto mk = [] {
            ThinFunction f = one_block(48, &type_i64());
            // &lib::double = (1<<63) | (module 0 << 32) | slot 0
            ThinInstr h = ins(ThinOp::ConstInt, 1, 0, 0, -16, &type_i64());
            h.imm.i = int64_t(uint64_t(1) << 63);
            ThinInstr g = ins(ThinOp::CallTargetGuard, 0, 1, 0, 0, &type_i64());
            ThinInstr ci = ins(ThinOp::CallIndirect, 2, 1, 0, -24, &type_i64());
            ci.ret_type = &type_i64();
            f.blocks[0].instrs = {h, g, ci};
            f.blocks[0].term.kind = TermKind::Return; f.blocks[0].term.ret = 2;
            return f;
        };
        // `bt rax, 63; jb rel32` immediately before `cmp rax, 4` (the intra
        // range check), at every guard site; `cmp rax, 4` sites otherwise.
        auto guard_sites = [](const std::vector<uint8_t>& b, int& skipped) {
            const std::vector<uint8_t> cmp = {0x48, 0x81, 0xF8, 0x04, 0x00, 0x00, 0x00};
            const std::vector<uint8_t> skip = {0x48, 0x0F, 0xBA, 0xE0, 0x3F, 0x0F, 0x82};
            int sites = 0; skipped = 0;
            for (size_t i = 0; i + cmp.size() <= b.size(); ++i) {
                if (!std::equal(cmp.begin(), cmp.end(), b.begin() + std::ptrdiff_t(i))) continue;
                ++sites;
                if (i >= 11 && std::equal(skip.begin(), skip.end(), b.begin() + std::ptrdiff_t(i - 11)))
                    ++skipped;
            }
            return sites;
        };
        static uint8_t allow[1] = {0x0F};
        static ModuleDispatchRecord rec{};
        KeyedDispatchCodegen kd; kd.runtime_key = RuntimeKeyLocation::R15; kd.module_record = &rec;
        auto base_ctx = [&] {
            CodeGenCtx c;
            c.target_arch = TargetArch::X64_Win64;
            c.fn_slot_count = 4; c.fn_allowlist_base = int64_t(reinterpret_cast<uintptr_t>(allow));
            c.module_handle_records_base = 0x50000; c.module_handle_records_count = 1;
            c.module_dispatch_records_base = 0x60000;
            return c;
        };
        int skipped = 0;
        CodeGenCtx kc = base_ctx(); kc.keyed_dispatch = &kd;
        CompiledFn ck1 = emit_x64(mk(), kc);
        int sites = guard_sites(ck1.bytes, skipped);
        ck(sites == 2 && skipped == 2,
           "[XH] keyed caller + records tables: both intra guards (CallTargetGuard op and the "
           "CallIndirect site) skip a bit-63 handle (`bt rax,63; jb`) before `cmp rax, 4`");
        ck(contains(ck1.bytes, {0x48, 0x69, 0xC8, 0x18, 0x00, 0x00, 0x00}),
           "[XH] keyed caller + records tables: the cross branch validates the handle record "
           "(`imul rcx, rax, 24`)");
        CodeGenCtx nk = base_ctx();   // non-keyed caller: no x86 IR cross-module dispatch
        CompiledFn ck2 = emit_x64(mk(), nk);
        sites = guard_sites(ck2.bytes, skipped);
        ck(sites == 2 && skipped == 0,
           "[XH] non-keyed caller: no bit-63 skip, the intra range check traps a cross handle");
        CodeGenCtx nr = base_ctx(); nr.keyed_dispatch = &kd;
        nr.module_dispatch_records_base = 0;   // keyed, but no dispatch-records table
        CompiledFn ck3 = emit_x64(mk(), nr);
        sites = guard_sites(ck3.bytes, skipped);
        ck(sites == 2 && skipped == 0,
           "[XH] keyed caller without the records tables: no bit-63 skip");
        // [M4] the call-target layout check (K1) is asked for: the keyed and the cross-handle indirect calls do not have it, so the compile is
        // refused, not made without the check; a plain indirect call (no keyed dispatch, no records) still gets the check
        static FnLayoutTable lay_tab(4);
        auto with_layouts = [&](CodeGenCtx c) { c.fn_layouts = &lay_tab; c.fn_layout_base = 0x7f1000600000LL; return c; };
        std::string m4;
        CodeGenCtx kl = with_layouts(base_ctx()); kl.keyed_dispatch = &kd;
        ck(emit_throws(mk(), kl, &m4) && m4.find("layout check") != std::string::npos,
           "[M4] keyed caller + layout check asked for: the compile is refused");
        CodeGenCtx cl = with_layouts(base_ctx()); cl.target_arch = TargetArch::X64_SysV;
        ck(emit_throws(mk(), cl, &m4) && m4.find("layout check") != std::string::npos,
           "[M4] cross-handle caller + layout check asked for: the compile is refused");
        CodeGenCtx pl = with_layouts(base_ctx()); pl.module_handle_records_base = 0; pl.module_dispatch_records_base = 0;
        ck(!emit_throws(mk(), pl),
           "[M4] control: no keyed dispatch and no records tables: the call is compiled with its layout check");
        // the ARM64 emitter has the same refusal for its cross-module path (emit only: no ARM64 code is run here)
        auto arm_throws = [&](const CodeGenCtx& c, std::string* msg) {
            try { (void)emit_arm64(mk(), c); } catch (const std::exception& e) { if (msg) *msg = e.what(); return true; }
            return false;
        };
        m4.clear();
        ck(arm_throws(with_layouts(base_ctx()), &m4) && m4.find("layout check") != std::string::npos,
           "[M4] arm64: cross-module handles + layout check asked for: the compile is refused");
        m4.clear();
        const bool arm_plain = arm_throws(pl, &m4);
        ck(!arm_plain, ("[M4] arm64 control: no records tables: the call is compiled with its layout check (" + m4 + ")").c_str());
        m4.clear();
        const bool arm_nolay = arm_throws(base_ctx(), &m4);
        ck(!arm_nolay, ("[M4] arm64 control: cross-module handles without the layout check asked for still compile (" + m4 + ")").c_str());
    }
    // ── [RH] raw home reloads (RV-arm64loader-5 x86 twin) ──
    {
        static Type sl_rh = [] {
            Type t; t.is_slice = true; t.elem = std::make_shared<Type>(make_prim(Prim::U8)); return t;
        }();
        static Type bool_rh = make_prim(Prim::Bool);
        static Type f64_rh = make_prim(Prim::F64);
        auto build = [&](const Type* load_ty, int32_t load_off, bool as_pair, int32_t rso = -56) {
            ThinFunction f = one_block(64, &type_i64());
            f.frame.rbx_save_offset = rso;
            ThinInstr lf = ins(ThinOp::LoadFrame, 2, 0, 0, load_off, load_ty);
            lf.meta.width = load_ty == &bool_rh ? 1 : 8;
            f.blocks[0].instrs.push_back(lf);
            f.blocks[0].instrs.push_back(ins(ThinOp::Move, 5, 2, 0, -48, as_pair ? &sl_rh : &f64_rh));
            f.blocks[0].instrs.push_back(ins(ThinOp::LoadFrame, 7, 0, 0, -48, &type_i64()));
            f.blocks[0].term.kind = TermKind::Return; f.blocks[0].term.ret = 7;
            return f;
        };
        StructLayoutTable lay_rh;
        CodeGenCtx c; c.structs = &lay_rh;
        std::string m;
        ck(emit_throws(build(&bool_rh, -9, false), c, &m) && m.find("float reload") != std::string::npos,
           "[RH] bool home at -9 moved raw as an f64 fails the compile");
        ck(emit_throws(build(&bool_rh, -9, true), c, &m) && m.find("pair first-word") != std::string::npos,
           "[RH] bool home at -9 used as a pair head fails the compile");
        ck(emit_throws(build(&type_i64(), -8, true), c, &m) && m.find("saved rbp") != std::string::npos,
           "[RH] i64 home at -8 used as a pair head (second word [rbp+0]) fails the compile");
        ck(!emit_throws(build(&type_i64(), -24, true), c),
           "[RH] control: an i64 home at -24 used as a pair head emits");
        ck(!emit_throws(build(&type_i64(), -24, false), c),
           "[RH] control: an i64 home at -24 moved as an f64 emits");
        // Round-3b review: x86 reads a pair's second word at head + 8, so a
        // full-width i64 head at -16 with rbx saved at -8 read the saved rbx.
        ck(emit_throws(build(&type_i64(), -16, true, -8), c, &m) && m.find("save slot") != std::string::npos,
           "[RH] i64 home at -16 used as a pair head with rbx saved at -8 fails the compile");
        ck(!emit_throws(build(&type_i64(), -32, true, -8), c),
           "[RH] control: an i64 pair head at -32 with rbx saved at -8 emits");
        // An explicit two-word call operand (w1 != w0 + 1) reads both words
        // raw: a bool at -9 with rbx at -8 would hand 7 saved-rbx bytes on.
        auto build_call = [&](const Type* w_ty, int32_t w_off, bool first) {
            ThinFunction f = one_block(64, &type_i64());
            f.frame.rbx_save_offset = -8;
            ThinInstr lf = ins(ThinOp::LoadFrame, 2, 0, 0, w_off, w_ty);
            lf.meta.width = w_ty == &bool_rh ? 1 : 8;
            f.blocks[0].instrs.push_back(lf);
            ThinInstr k = ins(ThinOp::ConstInt, 9, 0, 0, -24, &type_i64()); k.imm.i = 4;
            f.blocks[0].instrs.push_back(k);
            ThinInstr call = ins(ThinOp::CallScript, 10, 0, 0, -48, &type_i64());
            call.meta.slot = 0;
            call.args = first ? std::vector<VReg>{2, 9} : std::vector<VReg>{9, 2};
            call.arg_types = {&sl_rh, &sl_rh};
            call.arg_frame_offs = {-1, -1};
            f.blocks[0].instrs.push_back(call);
            f.blocks[0].term.kind = TermKind::Return; f.blocks[0].term.ret = 10;
            return f;
        };
        CodeGenCtx cc; cc.structs = &lay_rh; cc.dispatch_base = 0x10000;
        std::string mc;
        const bool ctl_throws = emit_throws(build_call(&type_i64(), -32, true), cc, &mc);
        ck(!ctl_throws, "[RH] control: explicit two-word call operand with i64 homes emits");
        if (ctl_throws) std::printf("       (control error: %s)\n", mc.c_str());
        ck(emit_throws(build_call(&bool_rh, -9, true), cc, &m) &&
               m.find("two-word operand") != std::string::npos,
           "[RH] explicit two-word call operand: a bool first word at -9 fails the compile");
        ck(emit_throws(build_call(&bool_rh, -9, false), cc, &m) &&
               m.find("two-word operand") != std::string::npos,
           "[RH] explicit two-word call operand: a bool second word at -9 fails the compile");
    }
    // -- [D7] Win64 catch_bufs widened to 10 slots (80-byte stride), rsi/rdi saved --
    {
        ck(context_offsets::catch_buf_stride() == 80 &&
               sizeof(context_t::catch_bufs[0]) == 80,
           "[D7] context_t::catch_bufs stride is 80 bytes (10 slots)");
        ThinFunction tf;
        StructLayoutTable lay_d7;
        CodeGenCtx cd7; cd7.use_context_reg = true; cd7.structs = &lay_d7;
        const bool lowered = lower_fn(
            "fn main() -> i64 { let mut x: i64 = 0; try { throw 7; } catch (e) { x = e; } return x; }\n",
            "main", tf, lay_d7, true);
        ck(lowered, "[D7] lower try/catch/throw fixture");
        if (lowered) {
            CompiledFn cf = emit_x64(tf, cd7);
            ck(contains(cf.bytes, {0x4C, 0x69, 0xC0, 0x50, 0x00, 0x00, 0x00}),
               "[D7] emit_x64 TryCatch/Throw indexes catch_bufs with 80-byte stride");
            ck(contains(cf.bytes, {0x49, 0x89, 0xB1, 0x40, 0x00, 0x00, 0x00}) &&
                   contains(cf.bytes, {0x49, 0x89, 0xB9, 0x48, 0x00, 0x00, 0x00}),
               "[D7] emit_x64 TryCatch saves rsi ([r9+64]) and rdi ([r9+72])");
            ck(contains(cf.bytes, {0x49, 0x8B, 0xB1, 0x40, 0x00, 0x00, 0x00}) &&
                   contains(cf.bytes, {0x49, 0x8B, 0xB9, 0x48, 0x00, 0x00, 0x00}),
               "[D7] emit_x64 Throw restores rsi ([r9+64]) and rdi ([r9+72])");
        }
    }
    // ── [FZ] finalize refuses a native call whose target cell is 0 (an unbound native would call address 0) ──
    {
        for (int bound = 0; bound < 2; ++bound) {
            ThinFunction f = one_block(32, &type_i64());
            ThinInstr c = ins(ThinOp::CallNative, 1, 0, 0, -16, &type_i64());
            c.meta.native_name = "no_such_native_xyz";
            c.ret_type = &type_i64();
            c.native_fn = bound ? reinterpret_cast<void*>(&ck) : nullptr;   // any non-null address
            f.blocks[0].instrs.push_back(c);
            f.blocks[0].term.kind = TermKind::Return;
            f.blocks[0].term.ret = 1;
            CodeGenCtx ctx;   // ctx.natives is empty: the name is not registered
            CompiledFn cf = emit_x64(f, ctx);
            ck(!cf.bytes.empty() && cf.native_fixups.size() == 1, "[FZ] a CallNative records one native fixup");
            if (cf.bytes.empty() || cf.native_fixups.size() != 1) continue;
            const bool ok = finalize(cf);
            if (bound) {
                ck(ok && cf.exec != nullptr, "[FZ] finalize maps a function whose native target is bound");
                if (cf.exec) free_executable(cf.exec);
            } else {
                ck(!ok && cf.exec == nullptr && cf.entry == nullptr,
                   "[FZ] finalize refuses a native fixup holding target 0 and maps nothing");
            }
        }
    }
    std::printf("%s: %d failure(s)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
