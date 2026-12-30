// passes_fix_regression_test.cpp — IR-level regression tests for the
// optimization / obfuscation pass security fixes (audit group `passes`).
//
// Every case builds Thin IR by hand (or lowers a tiny source without emitting
// it), runs one pass, and asserts an IR property. Nothing is executed, so the
// test is arch-neutral and does not depend on seeds or emitter behavior:
//
//   F14   SimplifyCFG keeps try/catch landing blocks and remaps TryCatch slots.
//   F38   DCE / ConstProp keep array-element initializers read through an
//         IndexAddr frame base (F66 is the same root cause).
//   F39   ThinIRMutation::split_block refuses splits a register-only value
//         (IndexAddr / FieldAddr / MakeSlice result) would cross; deadcode and
//         opaque_pred never separate an address producer from its consumer
//         (F127: the by-ref capture FieldAddr -> StoreFrame pair).
//   F84   GVN does not forward a dominating load across a store in a sibling
//         arm (join) or a loop body (header).
//   F85   SCCP never folds a multiply-defined VReg (ternary join).
//   F86   InstCombine never produces `Move dst, v0`.
//   F88   LSR keeps every frame offset it introduces inside next_local_off.
//   F143  Checked execution rejects (and rolls back) a pass that drops an
//         operand, a BoundsCheck, or retargets a TryCatch slot.
//   F144  The effect model records IndexAddr / MakeSlice frame bases as
//         escaped reads and never as implicit spill writes.
//
// Repair pass (review items, PASSES R1..R5):
//   R1    fold_int_binop extends a narrow Shr operand to its type first and
//         puts every result in the type's canonical form (ConstProp, SCCP,
//         InstCombine agree with the emitters on `ConstInt 2147483648 i32 >> 24`).
//   R2    compute_read_slots compares byte RANGES: an exact-width chunk store
//         at s feeds a load of `s.b` at s+1 (zero-fill, for-each element
//         copy), so DCE / ConstProp keep it; CSE / GVN invalidate a cached
//         load that a chunk or pair store overlaps without starting at it.
//   R3    DSE deletes an earlier store only when a later store certainly
//         overwrites all of its bytes (`let mut s: S; s.a = 5;`).
//   R4    The checked-execution homeless-escape check follows the LAST
//         definition of a VReg per block (a MakeSlice's implicit dst+1 that a
//         homed ConstInt redefines is not register-only), so gvn compiles two
//         for-each loops over a reassigned slice.
//   R5    StoreToLoadForward gives every forwarded Move a fresh private frame
//         home instead of the variable's mutable slot (value-checked through
//         the ThinIR interpreter, which reads a homed VReg from its home).
//
// Round 2 (group `passes`):
//   RC25  ThinIRMutation and LSR keep the frame they publish (plus the
//         emitters' known value homes and THIN_PASS_BACKEND_FRAME_RESERVE)
//         within THIN_MAX_FRAME_BYTES: allocation boundaries, alignment
//         padding, a ~102 KiB lowered function under forward (which grew it
//         to ~150 KiB before), LSR near the cap, and checked execution
//         rejecting a pass that grows the frame past the cap.
//   RC29  A slice/lambda call result and a computed pair LoadFrame with a
//         frame home write 16 bytes [frame_off, frame_off + 16) in the effect
//         model and in ext_opt's invalidation (a scalar home is a full
//         8-byte cell whatever meta.width says).
//   RC18  CSE / GVN rename a CallTargetGuard's handle together with its
//         CallIndirect (the IR stays value-correct: the arm64 trap is the
//         emitter's standalone guard ignoring src1), and checked execution
//         rejects a pass that renames only one of the two.
//   R2-1  A lambda call inside a guarded fn-handle call's argument, merged
//         into the guard's block by simplifycfg after constprop / sccp /
//         branch_folding fold a `true && ...`, is not the guard's partner:
//         checked execution accepts the value-correct output (it rejected
//         it as guard_mismatch 0 -> 1) and still rejects a rename of only
//         the guard or only the guarded call on that merged IR.
//
// Round 3 (group `passes`):
//   RV14  ThinIRMutation::commit publishes frame growth only when the
//         mutation allocated frame bytes: a CFG-only mutation on a lowered
//         frame already at THIN_MAX_FRAME_BYTES commits (it failed, and the
//         failed commit's moved-from snapshot was restored a second time by
//         the destructor, wiping the function: 0 blocks, empty name), and a
//         split-only mutation no longer grows every lowered frame by 16 bytes.
//   RV13  StoreToLoadForward and CopyProp never extend a value's live range
//         past a write of its own frame home (which costs an emitter-private
//         F121 home no pass budget counts): a near-cap function that
//         compiles without passes still compiles (emit_arm64 and emit_x64,
//         emit only) under forward, forward+copyprop and the light recipe,
//         and still computes its value. ThinIRMutation::split_block charges
//         the private homes a split creates (a value read across the new
//         block boundary whose home is written elsewhere) to the frame
//         budget, and thin_known_emitter_homes counts existing ones.
//
// Round 3b (group `passes`):
//   RV-passes-7  cse / gvn give the two guards of `f(f(x))` one VReg; a pass
//         retargeting ONE of the two calls to the i64 parameter was masked by
//         the other call (guard_mismatch is function-wide) and accepted.
//         Checked execution now also rejects a new CallIndirect whose handle
//         no CallTargetGuard validates (unguarded_calls), and still accepts
//         cse / gvn / forward,copyprop / the balanced recipe on guarded and
//         fail-open (unguarded, lambda) workloads.

#include "../src/ember_pass.hpp"
#include "../src/ember_pass_registry.hpp"
#include "../src/pipeline_profile.hpp"     // make_profile_options
#include "../src/thin_ir.hpp"
#include "../src/thin_ir_mutation.hpp"
#include "../src/thin_ir_ser.hpp"
#include "../src/thin_effects.hpp"
#include "../src/thin_lower.hpp"
#include "../src/thin_interp.hpp"     // interpret_thin_i64_safe (R2 / R5 value checks)
#include "../src/thin_emit.hpp"       // emit_arm64 / emit_x64 (RV13, emit only)
#include "../src/context.hpp"
#include "../src/codegen.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../extensions/opt/ext_opt.hpp"
#include "../extensions/obf/ext_obf.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace ember;

namespace {

int g_fail = 0;
void ck(bool c, const char* m) {
    std::printf("[%s] %s\n", c ? "PASS" : "FAIL", m);
    if (!c) g_fail = 1;
}

ThinInstr mk(ThinOp op, VReg dst, VReg s1 = 0, VReg s2 = 0, int64_t imm = 0,
             int32_t off = 0) {
    ThinInstr in;
    in.op = op; in.dst = dst; in.src1 = s1; in.src2 = s2; in.imm.i = imm;
    in.meta.frame_off = off; in.meta.width = 8; in.meta.type = &type_i64();
    return in;
}

ThinFunction one_block(std::vector<ThinInstr> instrs, VReg ret) {
    ThinFunction f;
    f.name = "t";
    ThinBlock b; b.id = 0; b.instrs = std::move(instrs);
    b.term.kind = TermKind::Return; b.term.ret = ret;
    f.blocks.push_back(std::move(b));
    f.frame.frame_size = 256; f.frame.rbx_save_offset = -8;
    f.frame.next_local_off = 200; f.frame.arg_temps_base = -200;
    return f;
}

size_t count_op(const ThinFunction& f, ThinOp op) {
    size_t n = 0;
    for (const auto& b : f.blocks)
        for (const auto& in : b.instrs) n += in.op == op;
    return n;
}

const ThinInstr* def_of(const ThinFunction& f, VReg v) {
    for (const auto& b : f.blocks)
        for (const auto& in : b.instrs)
            if (in.dst == v && in.op != ThinOp::CopyBytes) return &in;
    return nullptr;
}

// Is `consumer_op` the instruction right after the unique `producer_op` in the
// same block?
bool adjacent(const ThinFunction& f, ThinOp producer_op, ThinOp consumer_op) {
    for (const auto& b : f.blocks)
        for (size_t i = 0; i < b.instrs.size(); ++i)
            if (b.instrs[i].op == producer_op)
                return i + 1 < b.instrs.size() && b.instrs[i + 1].op == consumer_op;
    return false;
}

template <typename PassT>
EmberPreserved run_pass(PassT p, ThinFunction& f) {
    EmberAnalysisManager am;
    return p.run(f, am);
}

// Lower every function of `src` (lex/parse/sema/lower_function, no emit).
struct Lowered {
    Program prog;
    StructLayoutTable layouts;
    std::unordered_map<std::string, int> slots;
    std::unordered_map<std::string, ThinFunction> fns;
};
// `guard_allowlist` (optional): lower with call-target guards enabled
// (fn_slot_count = number of functions, fn_allowlist_base = that byte array).
std::unique_ptr<Lowered> lower_source(const std::string& src,
                                      const uint8_t* guard_allowlist = nullptr,
                                      bool checked_arith = false) {
    auto out = std::make_unique<Lowered>();
    auto lr = tokenize(src, "<passes_fix>");
    if (!lr.ok) return nullptr;
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) return nullptr;
    out->prog = std::move(pr.program);
    int si = 0;
    for (auto& fn : out->prog.funcs) { out->slots[fn.name] = si; fn.slot = si; ++si; }
    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable overloads;
    out->layouts = build_struct_layouts(out->prog);
    out->prog.string_xor_key = 0;
    auto sr = sema(out->prog, natives, out->slots, 0, &overloads, &out->layouts);
    if (!sr.ok) return nullptr;
    CodeGenCtx ctx;
    ctx.natives = &natives;
    ctx.script_slots = &out->slots;
    ctx.structs = &out->layouts;
    ctx.use_context_reg = true;
    ctx.enable_ir_backend = false;
    ctx.checked_arith = checked_arith;
    if (guard_allowlist) {
        ctx.fn_slot_count = int64_t(out->slots.size());
        ctx.fn_allowlist_base = int64_t(intptr_t(guard_allowlist));
    }
    for (auto& fn : out->prog.funcs) out->fns[fn.name] = lower_function(fn, ctx);
    return out;
}

// Most negative frame offset any instruction touches (0 if none).
int64_t deepest_frame_offset(const ThinFunction& f) {
    int64_t low = 0;
    for (const auto& b : f.blocks)
        for (const auto& in : b.instrs) {
            if (in.op == ThinOp::FieldAddr) continue;  // frame_off may be 0 + field_off
            low = std::min<int64_t>(low, in.meta.frame_off);
            low = std::min<int64_t>(low, in.meta.data_temp_off);
            for (int32_t o : in.arg_frame_offs)
                if (o != -1) low = std::min<int64_t>(low, o);
        }
    return low;
}

// Deliberately broken passes for the F143 checked-execution cases.
struct DropOperand : EmberPassInfoMixin<DropOperand> {
    static constexpr const char* pass_name = "test-drop-operand";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager&) {
        for (auto& b : f.blocks)
            for (auto& in : b.instrs)
                if (in.op == ThinOp::Add) { in.op = ThinOp::Move; in.src1 = 0; in.src2 = 0; }
        return EmberPreserved::none();
    }
};
struct DropBoundsCheck : EmberPassInfoMixin<DropBoundsCheck> {
    static constexpr const char* pass_name = "test-drop-bounds";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager&) {
        for (auto& b : f.blocks)
            for (size_t i = 0; i < b.instrs.size(); ++i)
                if (b.instrs[i].op == ThinOp::BoundsCheck) {
                    b.instrs.erase(b.instrs.begin() + ptrdiff_t(i));
                    return EmberPreserved::none();
                }
        return EmberPreserved::all();
    }
};
struct SplitAddress : EmberPassInfoMixin<SplitAddress> {
    static constexpr const char* pass_name = "test-split-address";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager&) {
        // Hand-split (bypassing ThinIRMutation) between IndexAddr and
        // its computed load.
        ThinBlock& b = f.blocks[0];
        ThinBlock cont; cont.id = 1;
        cont.instrs.assign(b.instrs.begin() + 2, b.instrs.end());
        b.instrs.erase(b.instrs.begin() + 2, b.instrs.end());
        cont.term = b.term;
        b.term = {}; b.term.kind = TermKind::Jmp; b.term.target = 1;
        f.blocks.push_back(cont);
        return EmberPreserved::none();
    }
};
}  // namespace

namespace {

// ─── repair-pass helpers ───

// Run `f` (a lowered, call-free function) in the ThinIR interpreter.
int64_t interp_run(const ThinFunction& f, const Lowered& low, std::vector<int64_t> args,
                   bool* trapped) {
    CodeGenCtx ctx;
    ctx.structs = &low.layouts;
    ctx.script_slots = &low.slots;
    InterpDispatch dispatch(low.slots.size(), nullptr);
    auto it = low.slots.find(f.name);
    if (it != low.slots.end() && size_t(it->second) < dispatch.size())
        dispatch[size_t(it->second)] = &f;
    context_t ectx{};
    *trapped = false;
    return interpret_thin_i64_safe(f, dispatch, ctx, &ectx, args.data(), args.size(), trapped);
}

// Number of direct exact-width (field_off == 1) StoreFrames of `width` bytes.
size_t count_exact_stores(const ThinFunction& f, int32_t width) {
    size_t n = 0;
    for (const auto& b : f.blocks)
        for (const auto& in : b.instrs)
            n += in.op == ThinOp::StoreFrame && in.src2 == 0 &&
                 in.meta.field_off == 1 && in.meta.width == width;
    return n;
}

bool has_store_at(const ThinFunction& f, int32_t off, int32_t width) {
    for (const auto& b : f.blocks)
        for (const auto& in : b.instrs)
            if (in.op == ThinOp::StoreFrame && in.src2 == 0 &&
                in.meta.frame_off == off && in.meta.width == width)
                return true;
    return false;
}

const char* kChunkStruct = "struct S { a: u8; b: i64; }\n";

const Type& prim_type(Prim p) {
    static Type i32 = [] { Type t; t.prim = Prim::I32; return t; }();
    static Type u8 = [] { Type t; t.prim = Prim::U8; return t; }();
    return p == Prim::I32 ? i32 : u8;
}
const Type& type_i32() { return prim_type(Prim::I32); }
const Type& type_u8() { return prim_type(Prim::U8); }

void run_repair_pass_checks() {
    std::printf("\n--- repair pass (PASSES R1..R5) ---\n");

    // ─── R1: Shr folds on the canonical (extended) narrow operand ───
    {
        ThinInstr c = mk(ThinOp::ConstInt, 1, 0, 0, 2147483648LL, -16);
        c.meta.width = 4; c.meta.type = &type_i32();
        ThinInstr sh = mk(ThinOp::Shr, 2, 1, 0, 24, -24);
        sh.meta.width = 4; sh.meta.type = &type_i32();
        for (int which = 0; which < 2; ++which) {
            ThinFunction f = one_block({c, sh}, 2);
            if (which == 0) run_pass(ext_opt::ConstPropPass{}, f);
            else            run_pass(ext_opt::SCCPPass{}, f);
            const ThinInstr* d = def_of(f, 2);
            ck(d && d->op == ThinOp::ConstInt && d->imm.i == -128,
               which == 0 ? "R1: constprop folds (i32)2147483648 >> 24 to -128 like the emitters"
                          : "R1: sccp folds (i32)2147483648 >> 24 to -128 like the emitters");
        }
        // u8: 250 + 0 stays 250 (zero-extended), and 250 >>u 1 == 125.
        ThinInstr u = mk(ThinOp::ConstInt, 1, 0, 0, 250, -16);
        u.meta.width = 1; u.meta.type = &type_u8();
        ThinInstr add = mk(ThinOp::Add, 2, 1, 0, 0, -24);
        add.meta.width = 1; add.meta.type = &type_u8();
        ThinInstr shr = mk(ThinOp::Shr, 3, 2, 0, 1, -32);
        shr.meta.width = 1; shr.meta.type = &type_u8(); shr.meta.is_unsigned = 1;
        ThinFunction f = one_block({u, add, shr}, 3);
        run_pass(ext_opt::ConstPropPass{}, f);
        ThinFunction g = one_block({u, add}, 2);
        run_pass(ext_opt::ConstPropPass{}, g);
        const ThinInstr* a = def_of(g, 2);
        const ThinInstr* r = def_of(f, 3);
        ck(a && a->op == ThinOp::ConstInt && a->imm.i == 250,
           "R1: a u8 fold result is zero-extended (250, not -6)");
        ck(r && r->op == ThinOp::ConstInt && r->imm.i == 125,
           "R1: (u8)250 >>u 1 folds to 125");
    }

    // ─── R2: zero-fill / for-each chunk stores are read by an offset load ───
    {
        auto low = lower_source(std::string(kChunkStruct) +
            "fn probe() -> i64 { let mut s: S; return s.b; }\n"
            "fn each(sl: S[]) -> i64 { let mut t: i64 = 0; for (e in sl) { t = t + e.b; } return t; }\n");
        ck(low != nullptr, "R2: lowered the chunk-store workloads");
        if (low) {
            const ThinFunction& p = low->fns["probe"];
            const size_t chunks = count_exact_stores(p, 8);
            ck(chunks >= 1, "R2: `let mut s: S;` zero-fills with an 8-byte exact chunk");
            for (int which = 0; which < 2; ++which) {
                ThinFunction f = p;
                if (which == 0) run_pass(ext_opt::DeadCodeElimPass{}, f);
                else            run_pass(ext_opt::ConstPropPass{}, f);
                ck(count_exact_stores(f, 8) == chunks,
                   which == 0 ? "R2: dce keeps the zero-fill chunk that s.b (at s+1) reads"
                              : "R2: constprop keeps the zero-fill chunk that s.b (at s+1) reads");
            }
            // for-each element copy: the loop variable's 8-byte chunk feeds e.b.
            const ThinFunction& e = low->fns["each"];
            const size_t ec = count_exact_stores(e, 8);
            uint8_t buf[18] = {};
            const int64_t b0 = 100, b1 = 20;
            buf[0] = 1; std::memcpy(buf + 1, &b0, 8);
            buf[9] = 2; std::memcpy(buf + 10, &b1, 8);
            const std::vector<int64_t> args = {int64_t(intptr_t(buf)), 2};
            bool trapped = false;
            ck(interp_run(e, *low, args, &trapped) == 120 && !trapped,
               "R2: the for-each workload sums 120 unoptimized (interpreter)");
            for (int which = 0; which < 2; ++which) {
                ThinFunction f = e;
                if (which == 0) run_pass(ext_opt::DeadCodeElimPass{}, f);
                else            run_pass(ext_opt::ConstPropPass{}, f);
                const int64_t v = interp_run(f, *low, args, &trapped);
                ck(ec >= 1 && count_exact_stores(f, 8) == ec && v == 120 && !trapped,
                   which == 0 ? "R2: dce keeps the for-each element chunk (sum stays 120)"
                              : "R2: constprop keeps the for-each element chunk (sum stays 120)");
            }
        }
    }

    // ─── R2 follow-up: CSE / GVN drop a cached load an overlapping store hits ───
    {
        // LoadFrame s.b @-15; 8-byte exact chunk store @-16 (covers -16..-9);
        // LoadFrame s.b @-15 again: the second load must stay.
        ThinInstr c = mk(ThinOp::ConstInt, 1, 0, 0, 7, -40);
        ThinInstr l1 = mk(ThinOp::LoadFrame, 2, 0, 0, 0, -15);
        ThinInstr chunk = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -16);
        chunk.meta.field_off = 1;  // exact width (8)
        ThinInstr l2 = mk(ThinOp::LoadFrame, 3, 0, 0, 0, -15);
        ThinInstr add = mk(ThinOp::Add, 4, 2, 3, 0, -48);
        for (int which = 0; which < 2; ++which) {
            ThinFunction f = one_block({c, l1, chunk, l2, add}, 4);
            if (which == 0) run_pass(ext_opt::CSEPass{}, f);
            else            run_pass(ext_opt::GVNPass{}, f);
            const ThinInstr* a = def_of(f, 4);
            ck(count_op(f, ThinOp::LoadFrame) == 2 && a && a->src2 == 3,
               which == 0 ? "R2: cse does not reuse a load across an overlapping chunk store"
                          : "R2: gvn does not reuse a load across an overlapping chunk store");
        }
        // A pair store at -32 rewrites the second word a cached load read at -24.
        ThinInstr ms = mk(ThinOp::MakeSlice, 5, 0, 0, 0, -96);
        ms.meta.type = &type_i64();  // slice element; the pair type is below
        static Type slice_ty = [] { Type t = type_i64(); t.is_slice = true; return t; }();
        ms.meta.type = &slice_ty; ms.meta.len = 2;
        ThinInstr len1 = mk(ThinOp::LoadFrame, 2, 0, 0, 0, -24);
        ThinInstr pst = mk(ThinOp::StoreFrame, 0, 5, 0, 0, -32);
        pst.meta.type = &slice_ty;
        ThinInstr len2 = mk(ThinOp::LoadFrame, 3, 0, 0, 0, -24);
        ThinInstr sum = mk(ThinOp::Add, 4, 2, 3, 0, -48);
        for (int which = 0; which < 2; ++which) {
            ThinFunction f = one_block({ms, len1, pst, len2, sum}, 4);
            if (which == 0) run_pass(ext_opt::CSEPass{}, f);
            else            run_pass(ext_opt::GVNPass{}, f);
            const ThinInstr* a = def_of(f, 4);
            ck(count_op(f, ThinOp::LoadFrame) == 2 && a && a->src2 == 3,
               which == 0 ? "R2: cse does not reuse a slice length across a pair store"
                          : "R2: gvn does not reuse a slice length across a pair store");
        }
    }

    // ─── R3: DSE compares byte ranges ───
    {
        auto low = lower_source(std::string(kChunkStruct) +
            "fn probe() -> i64 { let mut s: S; s.a = 5 as u8; return s.b; }\n");
        ck(low != nullptr, "R3: lowered the partial-overwrite workload");
        if (low) {
            ThinFunction f = low->fns["probe"];
            const size_t before = count_exact_stores(f, 8);
            run_pass(ext_opt::DeadStoreElimPass{}, f);
            ck(before >= 1 && count_exact_stores(f, 8) == before,
               "R3: dse keeps the 8-byte zero chunk a 1-byte s.a store only partly overwrites");
        }
        // A wider later store still kills a narrower earlier one it covers.
        ThinInstr c = mk(ThinOp::ConstInt, 1, 0, 0, 3, -40);
        ThinInstr narrow = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -16);
        narrow.meta.field_off = 1; narrow.meta.width = 1; narrow.meta.type = &type_u8();
        ThinInstr wide = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -16);
        ThinInstr ld = mk(ThinOp::LoadFrame, 2, 0, 0, 0, -16);
        ThinFunction f = one_block({c, narrow, wide, ld}, 2);
        run_pass(ext_opt::DeadStoreElimPass{}, f);
        ck(count_op(f, ThinOp::StoreFrame) == 1 && has_store_at(f, -16, 8),
           "R3: dse removes a 1-byte store an 8-byte store fully overwrites");
        // ... but not a store the overwrite only partly covers from above.
        ThinInstr w2 = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -15);
        w2.meta.field_off = 1;
        ThinFunction g = one_block({c, wide, w2, ld}, 2);
        run_pass(ext_opt::DeadStoreElimPass{}, g);
        ck(count_op(g, ThinOp::StoreFrame) == 2,
           "R3: dse keeps an 8-byte store a later store at +1 only partly overwrites");
    }

    // ─── R4: gvn on two for-each loops over a reassigned slice ───
    {
        auto low = lower_source(
            "fn main() -> i64 { let big: i64[6] = [1, 2, 3, 4, 5, 6]; let small: i64[1] = [100];"
            " let mut s: i64[] = big[..]; let mut sum: i64 = 0;"
            " for (x in s) { s = small[..]; sum = sum + x; }"
            " s = small[..];"
            " for (x in s) { s = big[..]; sum = sum + x; }"
            " return sum - 79; }\n");
        ck(low != nullptr, "R4: lowered the two-loop slice workload");
        if (low) {
            ThinFunction f = low->fns["main"];
            EmberPassManager pm;
            pm.add_pass(ext_opt::GVNPass{});
            EmberAnalysisManager am;
            PassRunReport rep = pm.run_checked(f, am);
            ck(rep.stop_reason == PassStopReason::Completed,
               "R4: checked gvn accepts a reuse of a MakeSlice len word redefined by a homed ConstInt");
            bool trapped = false;
            ck(interp_run(f, *low, {}, &trapped) == 42 && !trapped,
               "R4: the gvn output still computes 42 (interpreter)");
        }
    }

    // ─── R5: forwarded Moves get a private frame home ───
    {
        auto low = lower_source(
            "fn probe(x0: i64) -> i64 { let mut x: i64 = x0; let a: i64 = x; x = 5;"
            " let b: i64 = x; return a + b; }\n");
        ck(low != nullptr, "R5: lowered the forward workload");
        if (low) {
            const ThinFunction& orig = low->fns["probe"];
            std::unordered_map<VReg, int32_t> load_off;  // LoadFrame dst -> slot
            std::unordered_set<int32_t> var_slots;
            for (const auto& b : orig.blocks)
                for (const auto& in : b.instrs) {
                    if (in.op == ThinOp::LoadFrame && in.src1 == 0) {
                        load_off[in.dst] = in.meta.frame_off;
                        var_slots.insert(in.meta.frame_off);
                    }
                    if (in.op == ThinOp::StoreFrame) var_slots.insert(in.meta.frame_off);
                }
            ThinFunction f = orig;
            run_pass(ext_opt::StoreToLoadForwardPass{}, f);
            size_t moves = 0;
            bool fresh = true;
            for (const auto& b : f.blocks)
                for (const auto& in : b.instrs)
                    if (in.op == ThinOp::Move && load_off.count(in.dst)) {
                        ++moves;
                        fresh = fresh && in.meta.frame_off != 0 &&
                                !var_slots.count(in.meta.frame_off) &&
                                -int64_t(in.meta.frame_off) <= f.frame.next_local_off;
                    }
            ck(moves >= 2 && fresh && f.frame.next_local_off <= f.frame.frame_size,
               "R5: every forwarded Move has a fresh home inside next_local_off / frame_size");
            bool trapped = false;
            ck(interp_run(f, *low, {37}, &trapped) == 42 && !trapped,
               "R5: the forwarded function computes 42 (interpreter)");
            // The pre-fix shape (each Move homed in the variable's slot) is a
            // real miscompile: `x = 5` rewrites the home of `a`'s value.
            ThinFunction old = f;
            for (auto& b : old.blocks)
                for (auto& in : b.instrs)
                    if (in.op == ThinOp::Move && load_off.count(in.dst))
                        in.meta.frame_off = load_off[in.dst];
            ck(interp_run(old, *low, {37}, &trapped) != 42,
               "R5: (control) homing the Move in the variable's slot miscomputes");
        }
    }
}


// ─── round-2 helpers (RC25 / RC29 / RC18) ───

struct BloatFrame : EmberPassInfoMixin<BloatFrame> {
    static constexpr const char* pass_name = "test-bloat-frame";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager&) {
        f.frame.frame_size = int32_t(THIN_MAX_FRAME_BYTES + 16);
        return EmberPreserved::none();
    }
};
// Renames only the first CallIndirect's handle (to another defined VReg of its
// block), leaving its CallTargetGuard validating the old one.
struct RetargetCall : EmberPassInfoMixin<RetargetCall> {
    static constexpr const char* pass_name = "test-retarget-call";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager&) {
        for (auto& b : f.blocks)
            for (auto& in : b.instrs) {
                if (in.op != ThinOp::CallIndirect) continue;
                for (const auto& d : b.instrs)
                    if (d.op == ThinOp::LoadFrame && d.dst != 0 && d.dst != in.src1) {
                        in.src1 = d.dst;
                        return EmberPreserved::none();
                    }
            }
        return EmberPreserved::all();
    }
};
// R2-1: the first entry-block LoadFrame other than `avoid` (a VReg defined
// on every path, so a rename to it keeps undefined_use / homeless_escape
// clean and only the guard pairing changes).
VReg entry_load_other_than(const ThinFunction& f, VReg avoid) {
    if (f.blocks.empty()) return 0;
    for (const auto& d : f.blocks.front().instrs)
        if (d.op == ThinOp::LoadFrame && d.dst != 0 && d.dst != avoid &&
            d.meta.frame_off != 0 && d.meta.type && !d.meta.type->is_slice &&
            !d.meta.type->is_lambda)
            return d.dst;
    return 0;
}
// R2-1: renames only the first CallTargetGuard's handle; its CallIndirect
// (wherever it is) keeps calling the old one.
struct RetargetGuard : EmberPassInfoMixin<RetargetGuard> {
    static constexpr const char* pass_name = "test-retarget-guard";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager&) {
        for (auto& b : f.blocks)
            for (auto& in : b.instrs) {
                if (in.op != ThinOp::CallTargetGuard) continue;
                const VReg w = entry_load_other_than(f, in.src1);
                if (w == 0) return EmberPreserved::all();
                in.src1 = w;
                return EmberPreserved::none();
            }
        return EmberPreserved::all();
    }
};
// R2-1: renames only the CallIndirect that calls the first guard's handle
// (in a later block than the guard after an argument with control flow);
// the guard keeps validating the old handle.
struct RetargetGuardedCall : EmberPassInfoMixin<RetargetGuardedCall> {
    static constexpr const char* pass_name = "test-retarget-guarded-call";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager&) {
        VReg h = 0;
        for (const auto& b : f.blocks)
            for (const auto& in : b.instrs)
                if (!h && in.op == ThinOp::CallTargetGuard) h = in.src1;
        if (h == 0) return EmberPreserved::all();
        const VReg w = entry_load_other_than(f, h);
        if (w == 0) return EmberPreserved::all();
        for (auto& b : f.blocks)
            for (auto& in : b.instrs)
                if (in.op == ThinOp::CallIndirect && in.src1 == h) {
                    in.src1 = w;
                    return EmberPreserved::none();
                }
        return EmberPreserved::all();
    }
};

// Interpret `entry` of a lowered multi-function program (no args).
int64_t interp_program(const Lowered& low,
                       const std::unordered_map<std::string, ThinFunction>& fns,
                       const char* entry, const uint8_t* allow, bool* trapped,
                       std::vector<int64_t> args = {}) {
    CodeGenCtx ctx;
    ctx.structs = &low.layouts;
    ctx.script_slots = &low.slots;
    if (allow) {
        ctx.fn_slot_count = int64_t(low.slots.size());
        ctx.fn_allowlist_base = int64_t(intptr_t(allow));
    }
    InterpDispatch dispatch(low.slots.size(), nullptr);
    for (const auto& [name, slot] : low.slots) {
        auto it = fns.find(name);
        if (it != fns.end() && size_t(slot) < dispatch.size()) dispatch[size_t(slot)] = &it->second;
    }
    context_t ectx{};
    *trapped = false;
    return interpret_thin_i64_safe(fns.at(entry), dispatch, ctx, &ectx,
                                   args.empty() ? nullptr : args.data(), args.size(), trapped);
}

// 200 long `s=s+i*k...` lines (a ~102 KiB lowered frame of value homes) and
// 1900 `t=s;s=t;` copies (each load forwardable). Returns big(1)'s value.
std::string big_frame_source(int64_t* expect) {
    std::string s = "fn big(i: i64) -> i64 {\n let mut s: i64 = 0;\n let mut t: i64 = 0;\n";
    int64_t sum = 0;
    for (int k = 0; k < 200; ++k) {
        s += " s=s";
        for (int j = 0; j < 32; ++j) {
            const int term = (k + j) % 9 + 1;
            s += "+i*" + std::to_string(term);
            sum += term;
        }
        s += ";\n";
    }
    for (int k = 0; k < 1900; ++k) s += " t=s;s=t;\n";
    s += " return s;\n}\n";
    *expect = sum;
    return s;
}

// Does `d` record a frame write of exactly [begin, begin + size)?
bool writes_frame(const ThinEffectDescriptor& d, int64_t begin, uint64_t size) {
    for (const auto& iv : d.writes)
        if (iv.space == MemorySpace::Frame && iv.begin == begin && iv.size == size) return true;
    return false;
}

bool cap_ok(const ThinFunction& f) {
    return int64_t(f.frame.frame_size) + thin_known_emitter_homes(f) +
               THIN_PASS_BACKEND_FRAME_RESERVE <= THIN_MAX_FRAME_BYTES &&
           f.frame.next_local_off <= f.frame.frame_size &&
           -deepest_frame_offset(f) <= f.frame.next_local_off;
}

void run_round2_checks() {
    std::printf("\n--- round 2 (RC25 / RC29 / RC18) ---\n");

    // ─── RC25: ThinIRMutation allocation boundaries at the frame cap ───
    {
        auto near_cap = [](int64_t room, bool with_slice) {
            std::vector<ThinInstr> v = {mk(ThinOp::ConstInt, 1, 0, 0, 1, -16)};
            if (with_slice) v.push_back(mk(ThinOp::MakeSlice, 2, 0, 0, 0, -32));
            ThinFunction f = one_block(v, 1);
            f.frame.arg_temps_base = 0;
            ThinFunction probe = f;
            const int64_t maxd = thin_max_pass_frame_depth(probe);
            f.frame.next_local_off = int32_t(maxd - room);
            f.frame.frame_size = int32_t(thin_published_frame_for_depth(maxd - room));
            return f;
        };
        PassGrowthLimits big;
        big.max_added_frame_bytes = 1u << 20;   // the soft limit is not what stops it
        {
            ThinFunction f = near_cap(64, false);
            ThinIRMutation mut(f, big);
            int ok = 0;
            while (ok < 100 && mut.allocate_scalar(&type_i64(), 8).ok()) ++ok;
            ck(ok == 8, "RC25: exactly 64 bytes of scalar homes fit below the cap");
            ck(mut.commit().ok(), "RC25: the commit at the cap succeeds");
            ck(cap_ok(f), "RC25: published frame + known homes + backend reserve <= THIN_MAX_FRAME_BYTES");
        }
        {
            ThinFunction f = near_cap(64, false);
            ThinIRMutation mut(f, big);
            int ok = 0;
            while (ok < 100 && mut.allocate_pair(&type_i64()).ok()) ++ok;
            ck(ok == 4, "RC25: exactly four 16-byte pair homes fit below the cap");
            auto r = mut.reserve_site(0, 72, 0, 0);
            ck(!r.ok() && r.error.status == MutationStatus::LimitExceeded,
               "RC25: reserve_site refuses frame bytes past the cap");
            mut.commit();
            ck(cap_ok(f), "RC25: pair allocations keep the frame under the cap");
        }
        {
            ThinFunction f = near_cap(64, false);
            ThinIRMutation mut(f, big);
            ck(!mut.allocate_frame_bytes(72, 8).ok(), "RC25: a 72-byte buffer past the cap is refused");
            ck(mut.allocate_frame_bytes(64, 8).ok(), "RC25: a 64-byte buffer at the cap is allowed");
            mut.commit();
            ck(cap_ok(f), "RC25: allocate_frame_bytes keeps the frame under the cap");
        }
        {
            // Alignment padding is not counted in the added-byte budget: the
            // hard check still refuses a region whose published frame would
            // cross THIN_MAX_FRAME_BYTES.
            ThinFunction f = near_cap(64, false);
            ThinIRMutation mut(f, big);
            auto r = mut.allocate_frame_bytes(8, 65536);
            ck(!r.ok(), "RC25: alignment padding cannot push the published frame past the cap");
            ck(mut.allocate_frame_bytes(8, 8).ok(), "RC25: the mutation is still usable after the refusal");
            mut.commit();
            ck(int64_t(f.frame.frame_size) <= THIN_MAX_FRAME_BYTES, "RC25: frame_size <= THIN_MAX_FRAME_BYTES");
        }
        {
            // A MakeSlice's 16-byte emitter home is reserved too.
            ThinFunction plain = near_cap(64, false);
            ThinFunction f = plain;
            f.blocks[0].instrs.push_back(mk(ThinOp::MakeSlice, 2, 0, 0, 0, -32));
            ThinIRMutation mut(f, big);
            int ok = 0;
            while (ok < 100 && mut.allocate_scalar(&type_i64(), 8).ok()) ++ok;
            ck(ok == 6, "RC25: a MakeSlice's 16-byte emitter home is reserved below the cap");
            mut.commit();
            ck(cap_ok(f), "RC25: frame + MakeSlice home stays under the cap");
        }
    }

    // ─── RC25: forward on a ~102 KiB lowered frame stops at the cap ───
    {
        int64_t expect = 0;
        auto low = lower_source(big_frame_source(&expect));
        ck(low != nullptr, "RC25: lowered the large-frame workload");
        if (low) {
            ThinFunction f = low->fns["big"];
            const int32_t before = f.frame.frame_size;
            ck(before > 96 * 1024 && cap_ok(f), "RC25: the lowered frame is large but within the cap");
            EmberPassManager pm;
            pm.add_pass(ext_opt::StoreToLoadForwardPass{});
            EmberAnalysisManager am;
            PassRunReport rep = pm.run_checked(f, am);
            ck(rep.stop_reason == PassStopReason::Completed, "RC25: checked forward completes");
            ck(count_op(f, ThinOp::Move) > 0 && f.frame.frame_size > before,
               "RC25: forward still forwards loads (fresh homes grew the frame)");
            ck(cap_ok(f), "RC25: forward keeps frame + homes + backend reserve within THIN_MAX_FRAME_BYTES");
            ck(int64_t(f.frame.frame_size) >= THIN_MAX_FRAME_BYTES - THIN_PASS_BACKEND_FRAME_RESERVE - 64,
               "RC25: the cap is what stopped forward (it grew this frame to ~150 KiB before)");
            bool trapped = false;
            std::unordered_map<std::string, ThinFunction> fns{{"big", f}};
            ck(interp_program(*low, fns, "big", nullptr, &trapped, {1}) == expect && !trapped,
               "RC25: the forwarded function still computes big(1) (interpreter)");

            // The obfuscation passes (balanced recipe, full density) on the
            // forwarded function: every frame allocation fails before the cap.
            auto reg = std::make_unique<EmberPassRegistry>();
            ext_opt::register_passes(*reg);
            ext_obf::register_passes(*reg, make_profile_options(11, 1'000'000, PassGrowthLimits{}, "rc25"));
            ThinFunction g = f;
            EmberPassManager pm2;
            for (const char* nm : {"subst", "mba_expand", "const_encode", "opaque_pred", "deadcode"})
                if (auto pc = reg->create(nm)) pm2.add_pass_concept(std::move(pc));
            EmberAnalysisManager am2;
            PassRunReport rep2 = pm2.run_checked(g, am2);
            ck(rep2.stop_reason == PassStopReason::Completed ||
                   rep2.stop_reason == PassStopReason::Converged,
               "RC25: checked obf passes complete on a frame at the cap");
            if (rep2.stop_reason != PassStopReason::Completed &&
                rep2.stop_reason != PassStopReason::Converged)
                std::printf("       (stop_reason=%d pass=%s error=%s)\n", int(rep2.stop_reason),
                            rep2.pass_name.c_str(), rep2.error.c_str());
            ck(cap_ok(g), "RC25: obf passes keep the frame within THIN_MAX_FRAME_BYTES");
            std::unordered_map<std::string, ThinFunction> gfns{{"big", g}};
            ck(interp_program(*low, gfns, "big", nullptr, &trapped, {1}) == expect && !trapped,
               "RC25: the obfuscated function still computes big(1) (interpreter)");
        }
    }

    // ─── RC25: LSR declines a loop whose private cells would cross the cap ───
    {
        auto low = lower_source(
            "fn main() -> i64 { let mut sum: i64 = 0; let mut i: i64 = 0;"
            " while (i < 5) { let product: i64 = i * 6; sum = sum + product; i = i + 1; }"
            " return sum; }\n");
        ck(low != nullptr, "RC25: lowered the LSR workload");
        if (low) {
            ThinFunction f = low->fns["main"];
            const int64_t maxd = thin_max_pass_frame_depth(f);
            f.frame.next_local_off = int32_t(maxd - 8);
            f.frame.frame_size = int32_t(thin_published_frame_for_depth(maxd - 8));
            const ThinFunction before = f;
            run_pass(ext_opt::LoopStrengthReductionPass{}, f);
            ck(count_op(f, ThinOp::LoadFrame) == count_op(before, ThinOp::LoadFrame) &&
                   f.frame.frame_size == before.frame.frame_size &&
                   f.frame.next_local_off == before.frame.next_local_off,
               "RC25: LSR leaves the loop alone when its cells would cross the cap");
            ThinFunction g = low->fns["main"];
            run_pass(ext_opt::LoopStrengthReductionPass{}, g);
            ck(count_op(g, ThinOp::LoadFrame) > count_op(low->fns["main"], ThinOp::LoadFrame),
               "RC25: (control) LSR transforms the same loop in an ordinary frame");
        }
    }

    // ─── RC25: checked execution rejects a pass that grows the frame past the cap ───
    {
        ThinFunction f = one_block({mk(ThinOp::ConstInt, 1, 0, 0, 2, -16)}, 1);
        const int32_t fs = f.frame.frame_size;
        EmberPassManager pm;
        pm.add_pass(BloatFrame{});
        EmberAnalysisManager am;
        PassRunReport rep = pm.run_checked(f, am);
        ck(rep.stop_reason == PassStopReason::ValidationFailure && f.frame.frame_size == fs,
           "RC25: a frame grown above THIN_MAX_FRAME_BYTES is rejected and rolled back");
    }

    // ─── RC29: 16-byte pair result homes (effect model) ───
    {
        Type slice_t; slice_t.is_slice = true; slice_t.elem = std::make_shared<Type>(type_i64());
        Type lambda_t; lambda_t.is_lambda = true; lambda_t.prim = Prim::I64;
        bool all16 = true;
        for (ThinOp op : {ThinOp::CallNative, ThinOp::CallScript, ThinOp::CallIndirect,
                          ThinOp::CallCrossModule})
            for (const Type* rt : {&slice_t, &lambda_t}) {
                ThinInstr c = mk(op, 4, op == ThinOp::CallIndirect ? 2 : 0, 0, 0, -48);
                c.ret_type = rt;
                const auto d = classify_thin_effects(c);
                all16 = all16 && writes_frame(d, -48, 16) &&
                        d.flags.has(ThinEffectFlag::ImplicitSpillWrite);
            }
        ck(all16, "RC29: a slice/lambda call result home is a 16-byte frame write (all call ops)");
        bool load16 = true;
        for (const Type* t : {&slice_t, &lambda_t}) {
            ThinInstr ld = mk(ThinOp::LoadFrame, 4, 2, 0, 0, -48);
            ld.meta.type = t;
            load16 = load16 && writes_frame(classify_thin_effects(ld), -48, 16);
        }
        ck(load16, "RC29: a computed pair LoadFrame home is a 16-byte frame write");

        // The same shapes as the lowering emits them (S[] call result,
        // S[][2] element load).
        auto low = lower_source(std::string(kChunkStruct) +
            "fn mk(sl: S[]) -> S[] { return sl; }\n"
            "fn main() -> i64 { let arr: S[2] = [S { a: 1, b: 100 }, S { a: 2, b: 20 }];"
            " let sl = mk(arr[..]); let ss: S[][2] = [sl, sl]; let t = ss[1]; return t[1].b; }\n");
        ck(low != nullptr, "RC29: lowered the pair-home workload");
        if (low) {
            bool saw_call = false, saw_load = false, ok = true;
            for (const auto& b : low->fns["main"].blocks)
                for (const auto& in : b.instrs) {
                    if (in.op == ThinOp::CallScript && in.ret_type && in.ret_type->is_slice &&
                        in.meta.frame_off != 0) {
                        saw_call = true;
                        ok = ok && writes_frame(classify_thin_effects(in), in.meta.frame_off, 16);
                    }
                    if (in.op == ThinOp::LoadFrame && in.src1 != 0 && in.meta.type &&
                        in.meta.type->is_slice && in.meta.frame_off != 0) {
                        saw_load = true;
                        ok = ok && writes_frame(classify_thin_effects(in), in.meta.frame_off, 16);
                    }
                }
            ck(saw_call && saw_load && ok,
               "RC29: lowered S[] call result and computed S[] load homes are 16-byte writes");
        }
    }

    // ─── RC29: ext_opt invalidates a slot fact the pair / scalar home overwrites ───
    {
        Type slice_t; slice_t.is_slice = true; slice_t.elem = std::make_shared<Type>(type_i64());
        // StoreFrame [-40] = 7; computed pair load homed at [-48, -32); load [-40].
        auto pair_case = [&] {
            ThinInstr c7 = mk(ThinOp::ConstInt, 1, 0, 0, 7, -16);
            ThinInstr st = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -40);
            ThinInstr ptr = mk(ThinOp::ConstInt, 2, 0, 0, 4096, -24);
            ThinInstr pl = mk(ThinOp::LoadFrame, 4, 2, 0, 0, -48);
            pl.meta.type = &slice_t;
            ThinInstr ld = mk(ThinOp::LoadFrame, 6, 0, 0, 0, -40);
            return one_block({c7, st, ptr, pl, ld}, 6);
        };
        // StoreFrame [-44] = 7; an i32 Add homed at [-48] (a full 8-byte cell); load [-44].
        auto narrow_case = [&] {
            ThinInstr c7 = mk(ThinOp::ConstInt, 1, 0, 0, 7, -16);
            ThinInstr st = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -44);
            ThinInstr add = mk(ThinOp::Add, 3, 1, 0, 1, -48);
            add.meta.width = 4; add.meta.type = &type_i32();
            ThinInstr ld = mk(ThinOp::LoadFrame, 6, 0, 0, 0, -44);
            return one_block({c7, st, add, ld}, 6);
        };
        auto still_loads = [](const ThinFunction& f, int32_t off) {
            const ThinInstr* d = def_of(f, 6);
            return d && d->op == ThinOp::LoadFrame && d->meta.frame_off == off && d->src1 == 0;
        };
        for (int which = 0; which < 2; ++which) {
            ThinFunction a = which == 0 ? pair_case() : narrow_case();
            ThinFunction b = a;
            run_pass(ext_opt::ConstPropPass{}, a);
            run_pass(ext_opt::StoreToLoadForwardPass{}, b);
            const int32_t off = which == 0 ? -40 : -44;
            ck(still_loads(a, off), which == 0
                ? "RC29: constprop does not forward a slot a 16-byte pair home overwrites"
                : "RC29: constprop does not forward a slot an i32 producer's 8-byte home overwrites");
            ck(still_loads(b, off), which == 0
                ? "RC29: forward does not forward a slot a 16-byte pair home overwrites"
                : "RC29: forward does not forward a slot an i32 producer's 8-byte home overwrites");
        }
    }

    // ─── RC18: CSE / GVN keep a CallTargetGuard on the handle its call uses ───
    {
        static const uint8_t allow_inc_only[1] = {0x01};   // slot 0 = inc
        static const uint8_t allow_none[1] = {0x00};
        const char* src =
            "fn inc(x: i64) -> i64 { return x + 1; }\n"
            "fn apply(f: fn(i64) -> i64, x: i64) -> i64 {\n"
            "    let h = f;\n    let k: i64 = 1000;\n    return f(k) + x + h(1);\n}\n"
            "fn main() -> i64 { return apply(&inc, 3); }\n";
        auto low = lower_source(src, allow_inc_only);
        ck(low != nullptr && low->slots["inc"] == 0, "RC18: lowered the copied-handle workload");
        if (low) {
            ck(count_op(low->fns["apply"], ThinOp::CallTargetGuard) == 2,
               "RC18: the lowering guards both indirect calls");
            auto reg = std::make_unique<EmberPassRegistry>();
            ext_opt::register_passes(*reg);
            for (const char* nm : {"cse", "gvn"}) {
                auto fns = low->fns;
                ThinFunction& f = fns["apply"];
                const ThinFunction orig = f;
                EmberPassManager pm;
                pm.add_pass_concept(reg->create(nm));
                EmberAnalysisManager am;
                PassRunReport rep = pm.run_checked(f, am);
                bool changed = false;
                for (size_t bi = 0; bi < f.blocks.size(); ++bi)
                    for (size_t ii = 0; ii < f.blocks[bi].instrs.size(); ++ii)
                        if (bi < orig.blocks.size() && ii < orig.blocks[bi].instrs.size() &&
                            f.blocks[bi].instrs[ii].op == ThinOp::CallIndirect &&
                            f.blocks[bi].instrs[ii].src1 != orig.blocks[bi].instrs[ii].src1)
                            changed = true;
                bool paired = true;
                size_t guards = 0;
                for (const auto& b : f.blocks)
                    for (size_t ii = 0; ii < b.instrs.size(); ++ii) {
                        if (b.instrs[ii].op != ThinOp::CallTargetGuard) continue;
                        ++guards;
                        const ThinInstr& g = b.instrs[ii];
                        const ThinInstr* call = nullptr;
                        for (size_t jj = ii + 1; jj < b.instrs.size() && !call; ++jj)
                            if (b.instrs[jj].op == ThinOp::CallIndirect) call = &b.instrs[jj];
                        paired = paired && call && call->src1 == g.src1 && g.src1 != 0 &&
                                 def_of(f, g.src1) != nullptr;
                    }
                const std::string n(nm);
                ck(rep.stop_reason == PassStopReason::Completed && changed,
                   (("RC18: checked " + n + " completes and renames the copied handle")).c_str());
                ck(guards == 2 && paired,
                   ("RC18: after " + n + " each CallTargetGuard validates the VReg its CallIndirect calls").c_str());
                bool trapped = false;
                ck(interp_program(*low, fns, "main", allow_inc_only, &trapped) == 1006 && !trapped,
                   ("RC18: the " + n + " output computes 1006 with the guard on (interpreter)").c_str());
                interp_program(*low, fns, "main", allow_none, &trapped);
                ck(trapped, ("RC18: (control) after " + n + " the guard still traps an unregistered handle").c_str());
            }
            // A pass that renames the call's handle but not its guard is rejected.
            auto fns = low->fns;
            ThinFunction& f = fns["apply"];
            EmberPassManager pm;
            pm.add_pass(RetargetCall{});
            EmberAnalysisManager am;
            PassRunReport rep = pm.run_checked(f, am);
            ck(rep.stop_reason == PassStopReason::ValidationFailure &&
                   rep.error.find("CallTargetGuard") != std::string::npos,
               "RC18: checked execution rejects a guard / CallIndirect handle mismatch");
        }
    }

    // ─── R2-1: a lambda call merged between a guard and its call ───
    // The lowering emits a fn-handle call's CallTargetGuard BEFORE its
    // arguments, so a lambda call (an unguarded CallIndirect through the
    // lambda's slot word) inside an argument sits between the guard and the
    // guarded call. With control flow in the argument the guarded call is in
    // a later block; simplifycfg merging a folded `true && ...` block into the
    // guard's block made the lambda call the guard's "next CallIndirect" and
    // checked execution rejected a value-correct pass (guard_mismatch 0 -> 1).
    {
        static const uint8_t allow_all[2] = {0xFF, 0xFF};
        static const uint8_t allow_none[2] = {0x00, 0x00};
        struct Case { const char* name; const char* src; int64_t expect; };
        const Case cases[] = {
            {"g3",
             "fn inc(x: i64) -> i64 { return x + 1; }\n"
             "fn apply(f: fn(i64) -> i64, k: i64) -> i64 {\n"
             "    let lam = fn(y: i64) -> i64 { return y * 2 + k; };\n"
             "    return f((true && lam(3) > 0) ? lam(3) : 2);\n}\n"
             "fn main() -> i64 { return apply(&inc, 2); }\n", 9},
            {"loop+straight-line",
             "fn inc(x: i64) -> i64 { return x + 1; }\n"
             "fn apply(f: fn(i64) -> i64, k: i64) -> i64 {\n"
             "    let lam = fn(y: i64) -> i64 { return y * 2 + k; };\n"
             "    let mut s: i64 = 0;\n    let mut i: i64 = 0;\n"
             "    while (i < 3) { s = s + f(lam(i)); i = i + 1; }\n"
             "    return s + f((true && lam(3) > 0) ? lam(3) : 2);\n}\n"
             "fn main() -> i64 { return apply(&inc, 2); }\n", 24},
            {"copied handle",
             "fn inc(x: i64) -> i64 { return x + 1; }\n"
             "fn apply(f: fn(i64) -> i64, k: i64) -> i64 {\n"
             "    let lam = fn(y: i64) -> i64 { return y * 2 + k; };\n"
             "    let h = f;\n"
             "    return f(1) + h((true && k > 0) ? lam(4) : 2) +\n"
             "           f((k > 0 && lam(1) > 0) ? lam(3) : 2);\n}\n"
             "fn main() -> i64 { return apply(&inc, 2); }\n", 22},
            // R3 repair: forward + copyprop leave the guard on the handle and
            // the call (in a later block) on its single-definition Move copy.
            {"copy, guard renamed",
             "fn inc(x: i64) -> i64 { return x + 1; }\n"
             "fn apply(f: fn(i64) -> i64, k: i64) -> i64 {\n"
             "    let lam = fn(y: i64) -> i64 { return y * 2 + k; };\n"
             "    let h = f;\n"
             "    return h(lam(1) > 0 ? lam(3) : 2);\n}\n"
             "fn main() -> i64 { return apply(&inc, 2); }\n", 9},
        };
        auto reg = std::make_unique<EmberPassRegistry>();
        ext_opt::register_passes(*reg);
        ext_obf::register_passes(*reg, make_profile_options(7, kProfileBalancedDensityPpm,
                                                            PassGrowthLimits{}, "balanced"));
        const char* specs[] = {
            "constprop,simplifycfg", "sccp,simplifycfg", "branch_folding,simplifycfg",
            "cse,gvn,simplifycfg", "forward,copyprop", "forward,copyprop,simplifycfg",
            kProfileBalancedRecipe};
        for (const Case& c : cases) {
            auto low = lower_source(c.src, allow_all);
            const std::string cn(c.name);
            ck(low != nullptr && count_op(low->fns["apply"], ThinOp::CallTargetGuard) >= 1,
               ("R2-1 [" + cn + "]: lowered with call-target guards").c_str());
            if (!low) continue;
            bool trapped = false;
            ck(interp_program(*low, low->fns, "main", allow_all, &trapped) == c.expect && !trapped,
               ("R2-1 [" + cn + "]: unoptimized program computes the expected value").c_str());
            for (const char* spec : specs) {
                auto fns = low->fns;
                EmberPassManager pm;
                std::string err;
                const bool built = build_pipeline_from_string(spec, *reg, pm, &err);
                bool all_completed = built;
                std::string why;
                for (auto& [fname, fn] : fns) {
                    EmberAnalysisManager am;
                    PassRunReport rep = pm.run_checked(fn, am);
                    if (rep.stop_reason != PassStopReason::Completed) {
                        all_completed = false;
                        if (why.empty()) why = fname + ": " + rep.error;
                    }
                }
                const std::string sn(spec == kProfileBalancedRecipe ? "balanced recipe" : spec);
                ck(all_completed, ("R2-1 [" + cn + "]: checked " + sn +
                                   " completes" + (why.empty() ? "" : " (" + why + ")")).c_str());
                ck(interp_program(*low, fns, "main", allow_all, &trapped) == c.expect && !trapped,
                   ("R2-1 [" + cn + "]: after " + sn + " the program computes the expected value").c_str());
                interp_program(*low, fns, "main", allow_none, &trapped);
                ck(trapped, ("R2-1 [" + cn + "]: (control) after " + sn +
                             " the guard still traps an unregistered handle").c_str());
            }
        }
        // Mismatches are still rejected on the merged IR (guard + lambda call
        // in the entry block, guarded call in a later block): renaming only
        // the guard, or only the guarded call.
        auto low = lower_source(cases[0].src, allow_all);
        if (low) {
            ThinFunction merged = low->fns["apply"];
            {
                EmberPassManager pm;
                std::string err;
                build_pipeline_from_string("constprop,simplifycfg", *reg, pm, &err);
                EmberAnalysisManager am;
                pm.run_checked(merged, am);
            }
            bool guard_has_inblock_lambda_call = false;
            bool guarded_call_elsewhere = false;
            for (size_t bi = 0; bi < merged.blocks.size(); ++bi) {
                const auto& b = merged.blocks[bi];
                for (size_t ii = 0; ii < b.instrs.size(); ++ii) {
                    if (b.instrs[ii].op != ThinOp::CallTargetGuard) continue;
                    const VReg h = b.instrs[ii].src1;
                    for (size_t jj = ii + 1; jj < b.instrs.size(); ++jj)
                        if (b.instrs[jj].op == ThinOp::CallIndirect && b.instrs[jj].src1 != h)
                            guard_has_inblock_lambda_call = true;
                    for (size_t bj = 0; bj < merged.blocks.size(); ++bj)
                        for (const auto& in : merged.blocks[bj].instrs)
                            if (bj != bi && in.op == ThinOp::CallIndirect && in.src1 == h)
                                guarded_call_elsewhere = true;
                }
            }
            ck(guard_has_inblock_lambda_call && guarded_call_elsewhere,
               "R2-1: constprop,simplifycfg leaves a lambda call after the guard and the guarded call in another block");
            {
                ThinFunction f = merged;
                EmberPassManager pm;
                pm.add_pass(RetargetGuard{});
                EmberAnalysisManager am;
                PassRunReport rep = pm.run_checked(f, am);
                ck(rep.stop_reason == PassStopReason::ValidationFailure &&
                       rep.error.find("CallTargetGuard") != std::string::npos,
                   "R2-1: checked execution rejects a pass that renames only the guard's handle");
            }
            {
                ThinFunction f = merged;
                EmberPassManager pm;
                pm.add_pass(RetargetGuardedCall{});
                EmberAnalysisManager am;
                PassRunReport rep = pm.run_checked(f, am);
                ck(rep.stop_reason == PassStopReason::ValidationFailure &&
                       rep.error.find("CallTargetGuard") != std::string::npos,
                   "R2-1: checked execution rejects a pass that renames only the guarded call's handle");
            }
        }
    }
}

}  // namespace

namespace {

// ─── round-3 helpers (RV14 / RV13) ───

// The round-2 review's harness shape: two blocks on a lowered frame of
// exactly THIN_MAX_FRAME_BYTES (arg-temps area present, so the mutation's
// next_off_ starts AT frame_size).
ThinFunction cap_frame_victim() {
    ThinFunction f;
    f.name = "victim";
    for (int b = 0; b < 2; ++b) {
        ThinBlock blk; blk.id = uint32_t(b);
        blk.instrs.push_back(mk(ThinOp::ConstInt, VReg(1 + b), 0, 0, 7, -16 - 8 * b));
        if (b == 0) { blk.term.kind = TermKind::Jmp; blk.term.target = 1; }
        else { blk.term.kind = TermKind::Return; blk.term.ret = 2; }
        f.blocks.push_back(blk);
    }
    f.frame.frame_size = int32_t(THIN_MAX_FRAME_BYTES);
    f.frame.rbx_save_offset = -8;
    f.frame.next_local_off = 131000;
    f.frame.arg_temps_base = -131000;
    return f;
}

// Values whose own frame home another instruction writes while they are
// still live: what the emitters' plan_frame gives an extra private home
// (F121). A def homed at meta.frame_off (an ordinary LoadFrame's variable
// slot, or a producer's pinned result home) conflicts when a direct frame
// write by another instruction overlaps its home strictly between the def
// and its last same-block use, or anywhere when it is used in another block.
size_t count_home_conflicts(const ThinFunction& f) {
    struct Pos { size_t b, i; };
    struct W { Pos at; int64_t lo, hi; VReg by; };
    struct D { VReg v; Pos at; int64_t lo, hi; };
    std::vector<W> writes;
    std::vector<D> defs;
    std::unordered_map<VReg, std::vector<Pos>> uses;
    auto pair_ty = [](const Type* t) { return t && (t->is_slice || t->is_lambda); };
    for (size_t b = 0; b < f.blocks.size(); ++b) {
        const ThinBlock& blk = f.blocks[b];
        for (size_t i = 0; i < blk.instrs.size(); ++i) {
            const ThinInstr& in = blk.instrs[i];
            const Pos p{b, i};
            const bool two = pair_ty(in.meta.type);
            auto use = [&](VReg v, bool pair) {
                if (!v) return;
                uses[v].push_back(p);
                if (pair) uses[v + 1].push_back(p);
            };
            if (in.op == ThinOp::CopyBytes) use(in.dst, false);
            use(in.src1, two);
            use(in.src2, false);
            for (VReg a : in.args) use(a, false);
            const int64_t off = in.meta.frame_off;
            switch (in.op) {
            case ThinOp::StoreFrame:
                if (in.src2 == 0 && off != 0)
                    writes.push_back({p, off, off + (two ? 16 : in.meta.field_off ? std::max(in.meta.width, 1) : 8), 0});
                continue;
            case ThinOp::CopyBytes:
                if (in.dst == 0 && off != 0) writes.push_back({p, off, off + in.meta.len, 0});
                continue;
            case ThinOp::MakeSlice: case ThinOp::IndexAddr: case ThinOp::FieldAddr:
            case ThinOp::StoreAddr: case ThinOp::StructLitInit: case ThinOp::ArrayLitInit:
                continue;
            default: break;
            }
            if (in.dst == 0 || off == 0) continue;
            const bool ordinary_load = in.op == ThinOp::LoadFrame && in.src1 == 0;
            if (!ordinary_load) writes.push_back({p, off, off + (two ? 16 : 8), in.dst});
            defs.push_back({in.dst, p, off, off + (two ? 16 : 8)});
        }
        const Pos tp{b, blk.instrs.size()};
        if (blk.term.cond) uses[blk.term.cond].push_back(tp);
        if (blk.term.ret) uses[blk.term.ret].push_back(tp);
    }
    // Writes indexed by 8-byte granule (a home is 1-2 granules).
    auto gran = [](int64_t off) { return off >= 0 ? off / 8 : -((-off + 7) / 8); };
    std::unordered_map<int64_t, std::vector<size_t>> by_gran;
    for (size_t k = 0; k < writes.size(); ++k)
        for (int64_t g = gran(writes[k].lo); g <= gran(writes[k].hi - 1); ++g)
            by_gran[g].push_back(k);
    size_t n = 0;
    for (const D& d : defs) {
        bool cross = false, any = false;
        size_t last = 0;
        auto it = uses.find(d.v);
        if (it != uses.end())
            for (const Pos& u : it->second) {
                if (u.b != d.at.b || u.i <= d.at.i) { cross = true; break; }
                last = std::max(last, u.i); any = true;
            }
        if (!cross && !any) continue;
        bool hit = false;
        for (int64_t g = gran(d.lo); g <= gran(d.hi - 1) && !hit; ++g) {
            auto wi = by_gran.find(g);
            if (wi == by_gran.end()) continue;
            for (size_t k : wi->second) {
                const W& w = writes[k];
                if (w.by == d.v || !(w.lo < d.hi && d.lo < w.hi)) continue;
                if (cross || (w.at.b == d.at.b && w.at.i > d.at.i && w.at.i < last)) { hit = true; break; }
            }
        }
        n += hit;
    }
    return n;
}

// The round-2 review's near-cap shape (fixkit gen_f121d.py, also
// tests/lang/valid_fix3_passes_forward_home_budget.ember for K=250, L=232):
// L long `s=s+i*k...` lines (a lowered frame just under the cap), then K
// `z = nop(); let aK: i64 = x; x = x + 1; r = r + aK;` statements. Returns
// big(1)'s value.
std::string forward_home_source(int K, int L, int64_t* expect) {
    std::string src = "fn nop() -> i64 { return 0; }\nfn big(i: i64) -> i64 {\n"
                      " let mut s: i64 = 0;\n let mut x: i64 = i;\n"
                      " let mut r: i64 = 0;\n let mut z: i64 = 0;\n";
    int64_t s = 0;
    for (int k = 0; k < L; ++k) {
        src += " s=s";
        for (int j = 0; j < 32; ++j) {
            const int term = (k + j) % 9 + 1;
            src += "+i*" + std::to_string(term);
            s += term;
        }
        src += ";\n";
    }
    int64_t x = 1, r = 0;
    for (int k = 0; k < K; ++k) {
        const std::string a = "a" + std::to_string(k);
        src += " z = nop(); let " + a + ": i64 = x; x = x + 1; r = r + " + a + ";\n";
        r += x; x += 1;
    }
    src += " return r + z + s;\n}\nfn main() -> i64 { return big(1) % 256; }\n";
    *expect = r + s;
    return src;
}

std::vector<std::string> split_recipe(const char* recipe) {
    std::vector<std::string> out;
    std::string cur;
    for (const char* c = recipe; ; ++c) {
        if (*c == ',' || *c == '\0') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
            if (*c == '\0') break;
        } else {
            cur += *c;
        }
    }
    return out;
}

void run_round3_checks() {
    std::printf("\n--- round 3 (RV14 / RV13) ---\n");

    // ─── RV14: a CFG-only mutation on a frame at the cap ───
    {
        ThinFunction f = cap_frame_victim();
        {
            ThinIRMutation mut(f, PassGrowthLimits{});
            ck(mut.split_block(0, 0).ok(), "RV14: split_block on the at-cap frame succeeds");
            auto rc = mut.commit();
            ck(rc.ok(), "RV14: the split-only commit succeeds (it failed on the frame cap)");
            if (!rc.ok()) std::printf("       (commit error: %s)\n", rc.error.message.c_str());
        }
        ck(f.blocks.size() == 3 && f.name == "victim",
           "RV14: the function survives the mutation (the double restore left 0 blocks, empty name)");
        ck(f.frame.frame_size == int32_t(THIN_MAX_FRAME_BYTES) && f.frame.next_local_off == 131000,
           "RV14: a mutation that allocated no frame bytes leaves frame_size / next_local_off untouched");
    }
    {
        // An abandoned mutation on the same frame restores the original.
        ThinFunction f = cap_frame_victim();
        {
            ThinIRMutation mut(f, PassGrowthLimits{});
            (void)mut.split_block(0, 0);
        }
        ck(f.blocks.size() == 2 && f.name == "victim" &&
               f.frame.frame_size == int32_t(THIN_MAX_FRAME_BYTES),
           "RV14: an abandoned mutation restores the construction-time function");
    }
    {
        // Ten split-only mutations on an ordinary lowered frame (arg temps):
        // each used to grow frame_size by 16 and move next_local_off.
        ThinFunction f = one_block({mk(ThinOp::ConstInt, 1, 0, 0, 1, -16),
                                    mk(ThinOp::ConstInt, 2, 0, 0, 2, -24),
                                    mk(ThinOp::Add, 3, 1, 2, 0, -32)}, 3);
        const ThinFramePlan before = f.frame;
        bool all_ok = true;
        for (int k = 0; k < 10; ++k) {
            ThinIRMutation mut(f, PassGrowthLimits{});
            all_ok &= mut.split_block(uint32_t(f.blocks.size() - 1), 0).ok() && mut.commit().ok();
        }
        ck(all_ok && f.blocks.size() == 11, "RV14: ten split-only mutations commit");
        ck(f.frame.frame_size == before.frame_size && f.frame.next_local_off == before.next_local_off,
           "RV14: split-only mutations never grow the frame (16 bytes each before)");
        // An allocating mutation still publishes its growth.
        ThinIRMutation mut(f, PassGrowthLimits{});
        auto a = mut.allocate_scalar(&type_i64(), 8);
        ck(a.ok() && mut.commit().ok(), "RV14: an allocating mutation commits");
        ck(a.ok() && f.frame.next_local_off == -a.value->frame_off &&
               int64_t(f.frame.frame_size) == thin_published_frame_for_depth(-a.value->frame_off),
           "RV14: an allocating mutation publishes next_local_off and the aligned frame_size");
    }

    // ─── RV13: forward / copyprop never extend a value past a write of its home ───
    {
        // v1 = LoadFrame x; a = v1; x = 5; LoadFrame a. Forwarding `a` would
        // read v1 after `x = 5` rewrote v1's home (x's slot).
        auto shape = [](bool write_x) {
            std::vector<ThinInstr> v = {mk(ThinOp::LoadFrame, 1, 0, 0, 0, -16),
                                        mk(ThinOp::StoreFrame, 0, 1, 0, 0, -24)};
            if (write_x) {
                v.push_back(mk(ThinOp::ConstInt, 2, 0, 0, 5, -56));
                v.push_back(mk(ThinOp::StoreFrame, 0, 2, 0, 0, -16));
            }
            v.push_back(mk(ThinOp::LoadFrame, 3, 0, 0, 0, -24));
            v.push_back(mk(ThinOp::Add, 4, 3, 0, 1, -64));
            return one_block(std::move(v), 4);
        };
        ThinFunction f = shape(true);
        const size_t conflicts_before = count_home_conflicts(f);
        run_pass(ext_opt::StoreToLoadForwardPass{}, f);
        const ThinInstr* d3 = def_of(f, 3);
        ck(d3 && d3->op == ThinOp::LoadFrame,
           "RV13: forward keeps a load whose stored value's home (x) was rewritten since the store");
        ck(count_home_conflicts(f) <= conflicts_before, "RV13: forward added no home conflict");
        ThinFunction g = shape(false);
        run_pass(ext_opt::StoreToLoadForwardPass{}, g);
        const ThinInstr* g3 = def_of(g, 3);
        ck(g3 && g3->op == ThinOp::Move && g3->src1 == 1,
           "RV13: (control) forward still forwards when the home is not rewritten");
        // A store into its own value's home (x = x) is not a forwardable fact.
        ThinFunction h = one_block({mk(ThinOp::LoadFrame, 1, 0, 0, 0, -16),
                                    mk(ThinOp::StoreFrame, 0, 1, 0, 0, -16),
                                    mk(ThinOp::LoadFrame, 3, 0, 0, 0, -16),
                                    mk(ThinOp::Add, 4, 3, 0, 1, -64)}, 4);
        const size_t hc = count_home_conflicts(h);
        run_pass(ext_opt::StoreToLoadForwardPass{}, h);
        ck(count_home_conflicts(h) <= hc, "RV13: forward of `x = x; x` adds no home conflict");
    }
    {
        // CopyProp: v2 = Move v1 (fresh home); x = 5; use v2. Renaming the
        // use to v1 would read v1 after its home (x's slot) was rewritten.
        auto shape = [](bool write_x) {
            std::vector<ThinInstr> v = {mk(ThinOp::LoadFrame, 1, 0, 0, 0, -16),
                                        mk(ThinOp::Move, 2, 1, 0, 0, -48)};
            if (write_x) {
                v.push_back(mk(ThinOp::ConstInt, 5, 0, 0, 5, -56));
                v.push_back(mk(ThinOp::StoreFrame, 0, 5, 0, 0, -16));
            }
            v.push_back(mk(ThinOp::Add, 4, 2, 0, 1, -64));
            return one_block(std::move(v), 4);
        };
        ThinFunction f = shape(true);
        const size_t cb = count_home_conflicts(f);
        run_pass(ext_opt::CopyPropPass{}, f);
        const ThinInstr* add = def_of(f, 4);
        ck(add && add->src1 == 2, "RV13: copyprop keeps a use of the copy after the root's home is rewritten");
        ck(count_home_conflicts(f) <= cb, "RV13: copyprop added no home conflict");
        ThinFunction g = shape(false);
        run_pass(ext_opt::CopyPropPass{}, g);
        const ThinInstr* gadd = def_of(g, 4);
        ck(gadd && gadd->src1 == 1, "RV13: (control) copyprop still renames when the home is intact");
    }
    {
        // Lowered: `let a = x; x = x + 1; r = r + a;` value-checked, and the
        // forwarded IR carries no more home conflicts than the lowered one.
        auto low = lower_source(
            "fn probe(i: i64) -> i64 { let mut x: i64 = i; let mut r: i64 = 0;"
            " let a: i64 = x; x = x + 1; r = r + a;"
            " let b: i64 = x; x = x + 1; r = r + b;"
            " let c: i64 = x; r = r + c; return r * 10 + x; }\n");
        ck(low != nullptr, "RV13: lowered the forward-home workload");
        if (low) {
            const ThinFunction& orig = low->fns["probe"];
            for (int variant = 0; variant < 2; ++variant) {
                ThinFunction f = orig;
                run_pass(ext_opt::StoreToLoadForwardPass{}, f);
                if (variant == 1) {
                    run_pass(ext_opt::CopyPropPass{}, f);
                    run_pass(ext_opt::DeadCodeElimPass{}, f);
                }
                const char* nm = variant ? "forward,copyprop,dce" : "forward";
                ck(count_home_conflicts(f) <= count_home_conflicts(orig),
                   (std::string("RV13: ") + nm + " adds no home conflict on the lowered workload").c_str());
                bool trapped = false;
                // x0 = 5: a = 5, b = 6, c = 7, x = 7 -> 18 * 10 + 7 = 187.
                ck(interp_run(f, *low, {5}, &trapped) == 187 && !trapped,
                   (std::string("RV13: ") + nm + " output still computes 187 (interpreter)").c_str());
            }
            ThinFunction f = orig;
            run_pass(ext_opt::StoreToLoadForwardPass{}, f);
            ck(count_op(f, ThinOp::Move) > 0, "RV13: (control) forward still forwards on the lowered workload");
        }
    }

    // ─── RV13: split_block charges the private homes a split creates ───
    {
        // v1 = LoadFrame x; [split here] v2 = v1 + 1; x = v2. Before the
        // split v1's last read precedes the write of x (no conflict); after
        // it v1 is read in another block and x is written: a private home.
        auto shape = [](bool write_x, bool write_between) {
            std::vector<ThinInstr> v = {mk(ThinOp::LoadFrame, 1, 0, 0, 0, -16)};
            if (write_between) {
                v.push_back(mk(ThinOp::ConstInt, 3, 0, 0, 9, -32));
                v.push_back(mk(ThinOp::StoreFrame, 0, 3, 0, 0, -16));
            }
            v.push_back(mk(ThinOp::Add, 2, 1, 0, 1, -24));
            if (write_x) v.push_back(mk(ThinOp::StoreFrame, 0, 2, 0, 0, -16));
            return one_block(std::move(v), 2);
        };
        ThinFunction f = shape(true, false);
        ck(thin_split_private_home_cost(f, 0, 1) == 8,
           "RV13: a split that makes a value cross-block while its home is written costs 8 bytes");
        ck(thin_split_private_home_cost(shape(false, false), 0, 1) == 0,
           "RV13: (control) no cost when nothing writes the value's home");
        ck(thin_split_private_home_cost(shape(true, true), 0, 3) == 0,
           "RV13: (control) no extra cost when the value already needed a private home");
        ck(thin_split_private_home_cost(f, 0, 0) == 0 && thin_split_private_home_cost(f, 0, 2) == 0,
           "RV13: (control) no cost when no homed value crosses the split point");
        ck(thin_estimated_private_homes(f) == 0, "RV13: the unsplit function needs no private home");
        {
            ThinFunction g = f;
            ThinIRMutation mut(g, PassGrowthLimits{});
            ck(mut.split_block(0, 1).ok() && mut.commit().ok(), "RV13: the split itself is legal");
            ck(thin_estimated_private_homes(g) == 16,
               "RV13: the estimate sees the split's private home (8 bytes, realigned to 16)");
        }
        // At the cap: no room for the 8 bytes, so the split is refused and
        // the function is unchanged.
        ThinFunction h = f;
        h.frame.arg_temps_base = 0;
        const int64_t maxd = thin_max_pass_frame_depth(h);
        h.frame.next_local_off = int32_t(maxd);
        h.frame.frame_size = int32_t(thin_published_frame_for_depth(maxd));
        {
            ThinIRMutation mut(h, PassGrowthLimits{});
            auto sp = mut.split_block(0, 1);
            ck(!sp.ok() && sp.error.status == MutationStatus::LimitExceeded,
               "RV13: at the frame cap a split that would add a private home is refused");
            ck(mut.split_block(0, 2).ok(), "RV13: a cost-free split point is still allowed at the cap");
        }
        ThinFunction k = shape(false, false);
        k.frame.arg_temps_base = 0;
        k.frame.next_local_off = int32_t(thin_max_pass_frame_depth(k));
        k.frame.frame_size = int32_t(thin_published_frame_for_depth(k.frame.next_local_off));
        {
            ThinIRMutation mut(k, PassGrowthLimits{});
            ck(mut.split_block(0, 1).ok(), "RV13: (control) the same split is allowed at the cap when it costs nothing");
        }
        // The estimate also lowers the room every later mutation gets.
        ThinFunction e = f;
        {
            ThinIRMutation mut(e, PassGrowthLimits{});
            (void)mut.split_block(0, 1);
            (void)mut.commit();
        }
        ck(thin_known_emitter_homes(e) == thin_known_emitter_homes(f) + 16,
           "RV13: thin_known_emitter_homes counts the private homes a split created");
    }

    // ─── RV13: the near-cap shape compiles under forward and the profiles ───
    {
        int64_t expect = 0;
        auto low = lower_source(forward_home_source(250, 232, &expect));
        ck(low != nullptr, "RV13: lowered the near-cap forward-home workload");
        if (low) {
            std::unordered_map<std::string, NativeSig> natives;
            CodeGenCtx ectx;
            ectx.natives = &natives;
            ectx.script_slots = &low->slots;
            ectx.structs = &low->layouts;
            ectx.use_context_reg = true;
            auto emits = [&](const ThinFunction& fn, bool x64, std::string* msg) {
                try {
                    if (x64) (void)emit_x64(fn, ectx); else (void)emit_arm64(fn, ectx);
                    return true;
                } catch (const std::exception& e) {
                    if (msg) *msg = e.what();
                    return false;
                }
            };
            const ThinFunction base = low->fns["big"];
            std::string m;
            ck(base.frame.frame_size > 120 * 1024, "RV13: the lowered frame is near the cap");
            const bool arm_base = emits(base, false, &m);
            ck(arm_base, "RV13: (control) emit_arm64 compiles the function without passes");
            if (!arm_base) std::printf("       (%s)\n", m.c_str());
            const bool x64_base = emits(base, true, &m);
            if (!x64_base) std::printf("       (control emit_x64 without passes: %s)\n", m.c_str());
            // The balanced / heavy recipes (block_split and cse on top) take
            // seconds on this function; they run end to end through
            // ember_cli on tests/lang/valid_fix3_passes_*_budget.ember (the
            // split cost itself is unit-tested above).
            struct Cfg { const char* name; const char* recipe; uint32_t ppm; };
            const Cfg cfgs[] = {
                {"forward", "forward", kProfileLightDensityPpm},
                {"forward,copyprop", "forward,copyprop", kProfileLightDensityPpm},
                {"light", kProfileLightRecipe, kProfileLightDensityPpm},
            };
            for (const Cfg& c : cfgs) {
                auto reg = std::make_unique<EmberPassRegistry>();
                ext_opt::register_passes(*reg);
                ext_obf::register_passes(*reg, make_profile_options(
                    0, c.ppm,
                    std::string(c.name) == "heavy" ? heavy_profile_limits() : PassGrowthLimits{},
                    c.name));
                EmberPassManager pm;
                bool made = true;
                for (const std::string& nm : split_recipe(c.recipe)) {
                    auto pc = reg->create(nm.c_str());
                    if (!pc) { made = false; break; }
                    pm.add_pass_concept(std::move(pc));
                }
                ThinFunction f = base;
                EmberAnalysisManager am;
                PassRunReport rep = pm.run_checked(f, am);
                const std::string cn = c.name;
                ck(made && (rep.stop_reason == PassStopReason::Completed ||
                            rep.stop_reason == PassStopReason::Converged),
                   ("RV13 [" + cn + "]: checked pipeline completes").c_str());
                if (rep.stop_reason != PassStopReason::Completed &&
                    rep.stop_reason != PassStopReason::Converged)
                    std::printf("       (stop_reason=%d pass=%s error=%s)\n", int(rep.stop_reason),
                                rep.pass_name.c_str(), rep.error.c_str());
                ck(count_home_conflicts(f) <= count_home_conflicts(base),
                   ("RV13 [" + cn + "]: no value is left live past a rewrite of its home").c_str());
                m.clear();
                const bool arm = emits(f, false, &m);
                ck(arm, ("RV13 [" + cn + "]: emit_arm64 still compiles the near-cap function").c_str());
                if (!arm) std::printf("       (%s)\n", m.c_str());
                if (x64_base) {
                    m.clear();
                    const bool x = emits(f, true, &m);
                    ck(x, ("RV13 [" + cn + "]: emit_x64 still compiles the near-cap function (emit only)").c_str());
                    if (!x) std::printf("       (%s)\n", m.c_str());
                }
                bool trapped = false;
                std::unordered_map<std::string, ThinFunction> fns{{"big", f}, {"nop", low->fns["nop"]}};
                ck(interp_program(*low, fns, "big", nullptr, &trapped, {1}) == expect && !trapped,
                   ("RV13 [" + cn + "]: the optimized function still computes big(1) (interpreter)").c_str());
            }
        }
    }
}

// ─── round-3 repair (R3-1: RV12 / R2-1 guard pairing through copies) ───
//
// forward turns a guarded fn-handle call's handle reload into `Move vC = vH`
// and copyprop (block-local) renames the CallTargetGuard's handle to vH,
// while the CallIndirect (in a later block: its argument has control flow)
// keeps vC. A lambda call in that argument follows the guard in its block,
// so the guard was judged and flagged (guard_mismatch 0 -> 1) under
// forward,copyprop and all three built-in profiles, although vC has exactly
// one definition, a Move of vH. The test passes below break that pairing on
// purpose and must still be rejected.

// Located on a function: the first CallTargetGuard's handle `g` and the
// CallIndirect that calls `g` or a single-definition Move copy of it.
struct GuardedPair {
    VReg g = 0;          // the guard's handle
    VReg c = 0;          // the guarded call's handle
    size_t guard_block = 0, call_block = 0, call_instr = 0;
    bool found = false;
};
size_t def_count(const ThinFunction& f, VReg v) {
    size_t n = 0;
    for (const auto& b : f.blocks)
        for (const auto& in : b.instrs) {
            if (in.dst == 0 || in.op == ThinOp::CopyBytes) continue;
            n += in.dst == v;
            n += thin_defines_pair(in) && in.dst + 1 == v;
        }
    return n;
}
GuardedPair find_guarded_pair(const ThinFunction& f) {
    GuardedPair p;
    for (size_t bi = 0; bi < f.blocks.size() && !p.g; ++bi)
        for (const auto& in : f.blocks[bi].instrs)
            if (in.op == ThinOp::CallTargetGuard) { p.g = in.src1; p.guard_block = bi; break; }
    if (!p.g) return p;
    for (size_t bi = 0; bi < f.blocks.size(); ++bi)
        for (size_t ii = 0; ii < f.blocks[bi].instrs.size(); ++ii) {
            const ThinInstr& in = f.blocks[bi].instrs[ii];
            if (in.op != ThinOp::CallIndirect || in.src1 == 0) continue;
            const ThinInstr* d = def_of(f, in.src1);
            const bool copy = d && d->op == ThinOp::Move && d->src1 == p.g &&
                              def_count(f, in.src1) == 1;
            if (in.src1 == p.g || copy) {
                p.c = in.src1; p.call_block = bi; p.call_instr = ii; p.found = true;
                return p;
            }
        }
    return p;
}
bool g_r3_applied = false;
// Renames the guarded call's handle (found through the copy) to another
// entry-block value; the guard keeps validating the old one.
struct CopyRetargetGuardedCall : EmberPassInfoMixin<CopyRetargetGuardedCall> {
    static constexpr const char* pass_name = "test-copy-retarget-guarded-call";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager&) {
        const GuardedPair p = find_guarded_pair(f);
        const VReg w = p.found ? entry_load_other_than(f, p.g) : 0;
        if (!w || w == p.c) return EmberPreserved::all();
        f.blocks[p.call_block].instrs[p.call_instr].src1 = w;
        g_r3_applied = true;
        return EmberPreserved::none();
    }
};
// Re-points the copy feeding the guarded call (`Move vC = vH` becomes
// `Move vC = w`): vC keeps a single definition, but not of the guarded value.
struct RecopyGuardedHandle : EmberPassInfoMixin<RecopyGuardedHandle> {
    static constexpr const char* pass_name = "test-recopy-guarded-handle";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager&) {
        const GuardedPair p = find_guarded_pair(f);
        const VReg w = p.found ? entry_load_other_than(f, p.g) : 0;
        if (!w || p.c == p.g) return EmberPreserved::all();
        for (auto& b : f.blocks)
            for (auto& in : b.instrs)
                if (in.op == ThinOp::Move && in.dst == p.c) {
                    in.src1 = w;
                    g_r3_applied = true;
                    return EmberPreserved::none();
                }
        return EmberPreserved::all();
    }
};
// Gives the guarded call's handle a second definition (`Move vC = w`, or a
// slice LoadFrame whose upper pair half is vC) at the top of a block other
// than the copy's and the call's: vC is no longer known to equal vH.
struct RedefineGuardedHandle : EmberPassInfoMixin<RedefineGuardedHandle> {
    static constexpr const char* pass_name = "test-redefine-guarded-handle";
    static bool as_pair_half;
    static const Type* slice_type;
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager&) {
        const GuardedPair p = find_guarded_pair(f);
        const VReg w = p.found ? entry_load_other_than(f, p.g) : 0;
        if (!w || p.c == p.g || p.c < 2) return EmberPreserved::all();
        size_t copy_block = f.blocks.size();
        for (size_t bi = 0; bi < f.blocks.size(); ++bi)
            for (const auto& in : f.blocks[bi].instrs)
                if (in.op == ThinOp::Move && in.dst == p.c) copy_block = bi;
        for (size_t bi = 1; bi < f.blocks.size(); ++bi) {
            if (bi == copy_block || bi == p.call_block) continue;
            ThinInstr d;
            if (as_pair_half) {
                d.op = ThinOp::LoadFrame;
                d.dst = p.c - 1;
                d.meta.frame_off = -16;
                d.meta.width = 8;
                d.meta.type = slice_type;
            } else {
                d.op = ThinOp::Move;
                d.dst = p.c;
                d.src1 = w;
                d.meta.width = 8;
                d.meta.type = &type_i64();
            }
            f.blocks[bi].instrs.insert(f.blocks[bi].instrs.begin(), d);
            g_r3_applied = true;
            return EmberPreserved::none();
        }
        return EmberPreserved::all();
    }
};
bool RedefineGuardedHandle::as_pair_half = false;
const Type* RedefineGuardedHandle::slice_type = nullptr;

template <typename PassT>
PassRunReport run_one_checked(const ThinFunction& base, ThinFunction* out = nullptr) {
    ThinFunction f = base;
    EmberPassManager pm;
    pm.add_pass(PassT{});
    EmberAnalysisManager am;
    g_r3_applied = false;
    PassRunReport rep = pm.run_checked(f, am);
    if (out) *out = f;
    return rep;
}
bool rejected_for_guard(const PassRunReport& rep) {
    return rep.stop_reason == PassStopReason::ValidationFailure &&
           rep.error.find("CallTargetGuard") != std::string::npos;
}

void run_round3_repair_checks() {
    std::printf("\n--- round 3 repair (R3-1: guard / call pairing through copies) ---\n");
    static const uint8_t allow_all[2] = {0xFF, 0xFF};
    static const uint8_t allow_none[2] = {0x00, 0x00};
    struct Case { const char* name; const char* src; int64_t expect; };
    const Case cases[] = {
        {"copy of a param",
         "fn inc(x: i64) -> i64 { return x + 1; }\n"
         "fn apply(f: fn(i64) -> i64, k: i64) -> i64 {\n"
         "    let lam = fn(y: i64) -> i64 { return y * 2 + k; };\n"
         "    let h = f;\n"
         "    return h(lam(1) > 0 ? lam(3) : 2);\n}\n"
         "fn main() -> i64 { return apply(&inc, 2); }\n", 9},
        {"constant handle",
         "fn inc(x: i64) -> i64 { return x + 1; }\n"
         "fn apply(k: i64) -> i64 {\n"
         "    let lam = fn(y: i64) -> i64 { return y * 2 + k; };\n"
         "    let h: fn(i64) -> i64 = &inc;\n"
         "    return h(lam(1) > 0 ? lam(3) : 2);\n}\n"
         "fn main() -> i64 { return apply(2); }\n", 9},
        {"folded true &&",
         "fn inc(x: i64) -> i64 { return x + 1; }\n"
         "fn apply(f: fn(i64) -> i64, k: i64) -> i64 {\n"
         "    let lam = fn(y: i64) -> i64 { return y * 2 + k; };\n"
         "    let h = f;\n"
         "    return h((true && lam(1) > 0) ? lam(3) : 2);\n}\n"
         "fn main() -> i64 { return apply(&inc, 2); }\n", 9},
        {"ternary handle (two definitions)",
         "fn inc(x: i64) -> i64 { return x + 1; }\n"
         "fn dbl(x: i64) -> i64 { return x * 2; }\n"
         "fn apply(f: fn(i64) -> i64, g: fn(i64) -> i64, k: i64) -> i64 {\n"
         "    let lam = fn(y: i64) -> i64 { return y * 2 + k; };\n"
         "    let h = k > 0 ? f : g;\n"
         "    return h(lam(1) > 0 ? lam(3) : 2);\n}\n"
         "fn main() -> i64 { return apply(&inc, &dbl, 2); }\n", 9},
        {"loop",
         "fn inc(x: i64) -> i64 { return x + 1; }\n"
         "fn apply(f: fn(i64) -> i64, k: i64) -> i64 {\n"
         "    let lam = fn(y: i64) -> i64 { return y * 2 + k; };\n"
         "    let mut s: i64 = 0;\n    let mut i: i64 = 0;\n"
         "    while (i < 3) {\n"
         "        let h = f;\n"
         "        s = s + h(lam(i) > 0 ? lam(3) : 2);\n"
         "        i = i + 1;\n    }\n"
         "    return s;\n}\n"
         "fn main() -> i64 { return apply(&inc, 2); }\n", 27},
        {"struct field",
         "struct Box { f: fn(i64) -> i64; k: i64; }\n"
         "fn inc(x: i64) -> i64 { return x + 1; }\n"
         "fn apply(b: Box) -> i64 {\n"
         "    let k = b.k;\n"
         "    let lam = fn(y: i64) -> i64 { return y * 2 + k; };\n"
         "    let h = b.f;\n"
         "    return h(lam(1) > 0 ? lam(3) : 2);\n}\n"
         "fn main() -> i64 { let b = Box { f: &inc, k: 2 }; return apply(b); }\n", 9},
        {"call result",
         "fn inc(x: i64) -> i64 { return x + 1; }\n"
         "fn pick(k: i64) -> fn(i64) -> i64 { return &inc; }\n"
         "fn apply(k: i64) -> i64 {\n"
         "    let lam = fn(y: i64) -> i64 { return y * 2 + k; };\n"
         "    let h = pick(k);\n"
         "    return h(lam(1) > 0 ? lam(3) : 2);\n}\n"
         "fn main() -> i64 { return apply(2); }\n", 9},
        {"copy chain, two calls",
         "fn inc(x: i64) -> i64 { return x + 1; }\n"
         "fn apply(f: fn(i64) -> i64, k: i64) -> i64 {\n"
         "    let lam = fn(y: i64) -> i64 { return y * 2 + k; };\n"
         "    let h = f;\n"
         "    let g = h;\n"
         "    return g(lam(1) > 0 ? lam(3) : 2) + h(k > 0 ? lam(0) : 1);\n}\n"
         "fn main() -> i64 { return apply(&inc, 2); }\n", 12},
    };
    struct Recipe { const char* label; const char* spec; uint64_t seed; uint32_t ppm; bool heavy; };
    const Recipe recipes[] = {
        {"forward,copyprop", "forward,copyprop", 0, kProfileBalancedDensityPpm, false},
        {"forward,copyprop,simplifycfg", "forward,copyprop,simplifycfg", 0,
         kProfileBalancedDensityPpm, false},
        {"light", kProfileLightRecipe, 0, kProfileLightDensityPpm, false},
        {"balanced seed 0", kProfileBalancedRecipe, 0, kProfileBalancedDensityPpm, false},
        {"balanced seed 7", kProfileBalancedRecipe, 7, kProfileBalancedDensityPpm, false},
        {"heavy seed 0", kProfileHeavyRecipe, 0, kProfileHeavyDensityPpm, true},
        {"heavy seed 3", kProfileHeavyRecipe, 3, kProfileHeavyDensityPpm, true},
    };
    for (const Case& c : cases) {
        auto low = lower_source(c.src, allow_all);
        const std::string cn(c.name);
        ck(low != nullptr && count_op(low->fns["apply"], ThinOp::CallTargetGuard) >= 1,
           ("R3-1 [" + cn + "]: lowered with call-target guards").c_str());
        if (!low) continue;
        bool trapped = false;
        ck(interp_program(*low, low->fns, "main", allow_all, &trapped) == c.expect && !trapped,
           ("R3-1 [" + cn + "]: unoptimized program computes the expected value").c_str());
        for (const Recipe& r : recipes) {
            auto reg = std::make_unique<EmberPassRegistry>();
            ext_opt::register_passes(*reg);
            ext_obf::register_passes(*reg, make_profile_options(
                r.seed, r.ppm, r.heavy ? heavy_profile_limits() : PassGrowthLimits{}, "r3-1"));
            auto fns = low->fns;
            EmberPassManager pm;
            std::string err;
            bool all_completed = build_pipeline_from_string(r.spec, *reg, pm, &err);
            std::string why = all_completed ? "" : "pipeline: " + err;
            for (auto& [fname, fn] : fns) {
                EmberAnalysisManager am;
                PassRunReport rep = pm.run_checked(fn, am);
                if (rep.stop_reason != PassStopReason::Completed) {
                    all_completed = false;
                    if (why.empty()) why = fname + ": " + rep.error;
                }
            }
            const std::string rn(r.label);
            ck(all_completed, ("R3-1 [" + cn + "]: checked " + rn + " completes" +
                               (why.empty() ? "" : " (" + why + ")")).c_str());
            ck(interp_program(*low, fns, "main", allow_all, &trapped) == c.expect && !trapped,
               ("R3-1 [" + cn + "]: after " + rn + " the program computes the expected value").c_str());
            interp_program(*low, fns, "main", allow_none, &trapped);
            ck(trapped, ("R3-1 [" + cn + "]: (control) after " + rn +
                         " the guard still traps an unregistered handle").c_str());
        }
    }

    // The forward,copyprop IR of the first case: the guard validates vH, the
    // call (a later block) calls vC = Move vH, a lambda call follows the
    // guard in its block. Breaking the pairing is still rejected.
    auto low = lower_source(cases[0].src, allow_all);
    ck(low != nullptr, "R3-1: the copy-of-a-param case lowers");
    if (!low) return;
    ThinFunction fc = low->fns["apply"];
    {
        auto reg = std::make_unique<EmberPassRegistry>();
        ext_opt::register_passes(*reg);
        EmberPassManager pm;
        std::string err;
        build_pipeline_from_string("forward,copyprop", *reg, pm, &err);
        EmberAnalysisManager am;
        pm.run(fc, am);
    }
    const GuardedPair p = find_guarded_pair(fc);
    bool lambda_call_after_guard = false;
    if (p.found) {
        const auto& gb = fc.blocks[p.guard_block].instrs;
        bool after = false;
        for (const auto& in : gb) {
            if (in.op == ThinOp::CallTargetGuard && in.src1 == p.g) after = true;
            else if (after && in.op == ThinOp::CallIndirect && in.src1 != p.g && in.src1 != p.c)
                lambda_call_after_guard = true;
        }
    }
    ck(p.found && p.c != p.g && def_count(fc, p.c) == 1 && p.call_block != p.guard_block &&
           lambda_call_after_guard,
       "R3-1: forward,copyprop leaves the guard on vH, a lambda call after it, and the "
       "guarded call (another block) on vC = Move vH");
    {
        PassRunReport rep = run_one_checked<RetargetGuard>(fc);
        ck(rejected_for_guard(rep),
           "R3-1: checked execution rejects renaming only the guard's handle (copy shape)");
    }
    {
        PassRunReport rep = run_one_checked<CopyRetargetGuardedCall>(fc);
        ck(g_r3_applied && rejected_for_guard(rep),
           "R3-1: checked execution rejects renaming only the guarded call's handle (copy shape)");
    }
    {
        PassRunReport rep = run_one_checked<RecopyGuardedHandle>(fc);
        ck(g_r3_applied && rejected_for_guard(rep),
           "R3-1: checked execution rejects re-pointing the copy the guarded call reads");
    }
    {
        RedefineGuardedHandle::as_pair_half = false;
        PassRunReport rep = run_one_checked<RedefineGuardedHandle>(fc);
        ck(g_r3_applied && rejected_for_guard(rep),
           "R3-1: checked execution rejects a second definition of the guarded call's copy");
    }
    {
        auto slice_ty = std::make_shared<Type>();
        slice_ty->prim = Prim::I64; slice_ty->is_slice = true;
        slice_ty->elem = std::make_shared<Type>(); slice_ty->elem->prim = Prim::I64;
        RedefineGuardedHandle::as_pair_half = true;
        RedefineGuardedHandle::slice_type = slice_ty.get();
        PassRunReport rep = run_one_checked<RedefineGuardedHandle>(fc);
        ck(g_r3_applied && rejected_for_guard(rep),
           "R3-1: checked execution rejects a pair upper half redefining the guarded call's copy");
        RedefineGuardedHandle::as_pair_half = false;
        RedefineGuardedHandle::slice_type = nullptr;
    }
}

// ─── round 3b (RV-passes-7: two calls through one guarded VReg) ───
//
// cse / gvn give the two CallTargetGuards of a nested `f(f(x))` one VReg (the
// handle is loaded twice from the same parameter slot). guard_mismatch only
// asks whether SOME CallIndirect calls a guard's VReg, so a pass retargeting
// ONE of the two calls to an unvalidated value (RetargetCall picks the i64
// parameter `x`'s load) was masked by the other call: checked execution
// accepted a script-chosen integer as a call target (stop = Completed).
// unguarded_calls counts the CallIndirects whose handle no guard validates.

// Zeroes the first CallIndirect's handle (VReg 0 is validated by no guard).
struct ZeroCallHandle : EmberPassInfoMixin<ZeroCallHandle> {
    static constexpr const char* pass_name = "test-zero-call-handle";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager&) {
        for (auto& b : f.blocks)
            for (auto& in : b.instrs)
                if (in.op == ThinOp::CallIndirect && in.src1 != 0) {
                    in.src1 = 0;
                    return EmberPreserved::none();
                }
        return EmberPreserved::all();
    }
};
// CallIndirects whose src1 is no CallTargetGuard's src1 (raw names: the test
// inputs below have no Move copies of a handle).
size_t raw_unguarded_calls(const ThinFunction& f) {
    std::unordered_set<VReg> g;
    for (const auto& b : f.blocks)
        for (const auto& in : b.instrs)
            if (in.op == ThinOp::CallTargetGuard) g.insert(in.src1);
    size_t n = 0;
    for (const auto& b : f.blocks)
        for (const auto& in : b.instrs)
            n += in.op == ThinOp::CallIndirect && (in.src1 == 0 || !g.count(in.src1));
    return n;
}
std::vector<VReg> call_handles(const ThinFunction& f) {
    std::vector<VReg> v;
    for (const auto& b : f.blocks)
        for (const auto& in : b.instrs)
            if (in.op == ThinOp::CallIndirect) v.push_back(in.src1);
    return v;
}
bool rejected_as_missing_operand(const PassRunReport& rep) {
    return rep.stop_reason == PassStopReason::ValidationFailure &&
           rep.error.find("lost a required operand") != std::string::npos;
}

bool rejected_as_unguarded(const PassRunReport& rep) {
    return rep.stop_reason == PassStopReason::ValidationFailure &&
           rep.error.find("lost its CallTargetGuard") != std::string::npos;
}

void run_round3b_checks() {
    std::printf("\n--- round 3b (RV-passes-7: a guarded VReg shared by two calls) ---\n");
    static const uint8_t allow_inc_only[1] = {0x01};   // slot 0 = inc
    static const uint8_t allow_none[1] = {0x00};
    const char* src =
        "fn inc(x: i64) -> i64 { return x + 1; }\n"
        "fn apply(f: fn(i64) -> i64, x: i64) -> i64 { return f(f(x)); }\n"
        "fn main() -> i64 { return apply(&inc, 3); }\n";
    auto low = lower_source(src, allow_inc_only);
    ck(low != nullptr && low->slots["inc"] == 0, "RV-passes-7: lowered the f(f(x)) workload");
    if (!low) return;
    {
        const ThinFunction& f = low->fns["apply"];
        std::unordered_set<VReg> gs;
        for (const auto& b : f.blocks)
            for (const auto& in : b.instrs)
                if (in.op == ThinOp::CallTargetGuard) gs.insert(in.src1);
        ck(count_op(f, ThinOp::CallTargetGuard) == 2 && gs.size() == 2 &&
               count_op(f, ThinOp::CallIndirect) == 2 && raw_unguarded_calls(f) == 0,
           "RV-passes-7: the lowering guards each call on its own handle VReg");
        // Control: on the lowered IR the old guard_mismatch rule already
        // rejects the retarget (each guard has its own VReg).
        PassRunReport rep = run_one_checked<RetargetCall>(f);
        ck(rejected_for_guard(rep),
           "RV-passes-7: (control) RetargetCall on the lowered IR is rejected");
    }
    auto reg = std::make_unique<EmberPassRegistry>();
    ext_opt::register_passes(*reg);
    ext_obf::register_passes(*reg, make_profile_options(7, kProfileBalancedDensityPpm,
                                                        PassGrowthLimits{}, "balanced"));
    for (const char* nm : {"cse", "gvn"}) {
        const std::string n(nm);
        auto fns = low->fns;
        ThinFunction& f = fns["apply"];
        {
            EmberPassManager pm;
            pm.add_pass_concept(reg->create(nm));
            EmberAnalysisManager am;
            PassRunReport rep = pm.run_checked(f, am);
            ck(rep.stop_reason == PassStopReason::Completed,
               ("RV-passes-7: checked " + n + " completes on f(f(x))").c_str());
        }
        // Precondition: both guards and both calls now share ONE VReg.
        std::unordered_set<VReg> gs, cs;
        for (const auto& b : f.blocks)
            for (const auto& in : b.instrs) {
                if (in.op == ThinOp::CallTargetGuard) gs.insert(in.src1);
                if (in.op == ThinOp::CallIndirect) cs.insert(in.src1);
            }
        ck(count_op(f, ThinOp::CallTargetGuard) == 2 && count_op(f, ThinOp::CallIndirect) == 2 &&
               gs.size() == 1 && cs == gs,
           ("RV-passes-7: after " + n + " both guards and both calls use one handle VReg").c_str());
        bool trapped = false;
        ck(interp_program(*low, fns, "main", allow_inc_only, &trapped) == 5 && !trapped,
           ("RV-passes-7: the " + n + " output computes 5 with the guard on (interpreter)").c_str());
        interp_program(*low, fns, "main", allow_none, &trapped);
        ck(trapped, ("RV-passes-7: (control) after " + n +
                     " the guard still traps an unregistered handle").c_str());
        // The retarget itself: one call now calls a VReg no guard validates.
        ThinFunction probe = f;
        {
            EmberPassManager pm;
            pm.add_pass(RetargetCall{});
            EmberAnalysisManager am;
            pm.run(probe, am);
        }
        ck(raw_unguarded_calls(probe) == 1,
           ("RV-passes-7: (precondition) RetargetCall after " + n +
            " leaves one call on an unvalidated VReg").c_str());
        ThinFunction out;
        PassRunReport rep = run_one_checked<RetargetCall>(f, &out);
        ck(rejected_as_unguarded(rep) && call_handles(out) == call_handles(f),
           ("RV-passes-7: checked execution rejects (and rolls back) retargeting one of two "
            "calls sharing a guarded VReg after " + n).c_str());
        if (!rejected_as_unguarded(rep))
            std::printf("       (stop_reason=%d error=%s)\n", int(rep.stop_reason), rep.error.c_str());
        // A zeroed handle is also a missing required operand (CallIndirect is
        // in sem_requires_src1 since the round-3b review), which is checked
        // first; either rejection rolls the pass back.
        rep = run_one_checked<ZeroCallHandle>(f, &out);
        ck((rejected_as_unguarded(rep) || rejected_as_missing_operand(rep)) &&
               call_handles(out) == call_handles(f),
           ("RV-passes-7: checked execution rejects zeroing one call's handle after " + n).c_str());
        if (!(rejected_as_unguarded(rep) || rejected_as_missing_operand(rep)))
            std::printf("       (stop_reason=%d error=%s)\n", int(rep.stop_reason), rep.error.c_str());
    }
    // Value-correct pipelines over the guarded workload still complete.
    const char* specs[] = {"cse", "gvn", "forward,copyprop", "cse,gvn,simplifycfg",
                           kProfileBalancedRecipe};
    for (const char* spec : specs) {
        const std::string sn(spec == kProfileBalancedRecipe ? "balanced recipe" : spec);
        auto fns = low->fns;
        EmberPassManager pm;
        std::string err;
        bool ok = build_pipeline_from_string(spec, *reg, pm, &err);
        std::string why;
        for (auto& [fname, fn] : fns) {
            EmberAnalysisManager am;
            PassRunReport rep = pm.run_checked(fn, am);
            if (rep.stop_reason != PassStopReason::Completed) {
                ok = false;
                if (why.empty()) why = fname + ": " + rep.error;
            }
        }
        bool trapped = false;
        ck(ok && interp_program(*low, fns, "main", allow_inc_only, &trapped) == 5 && !trapped,
           ("RV-passes-7: checked " + sn + " completes on f(f(x)) and computes 5" +
            (why.empty() ? "" : " (" + why + ")")).c_str());
    }
    // Fail-open mode (no allowlist: no guard is lowered). Every CallIndirect,
    // fn-handle and lambda alike, is unguarded before and after each pass, so
    // value-correct renames and the obfuscation recipe never move the count.
    {
        const char* osrc =
            "fn inc(x: i64) -> i64 { return x + 1; }\n"
            "fn apply(f: fn(i64) -> i64, k: i64) -> i64 {\n"
            "    let lam = fn(y: i64) -> i64 { return y * 2 + k; };\n"
            "    let h = f;\n"
            "    return f(f(k)) + h((true && k > 0) ? lam(4) : 2) + lam(lam(1));\n}\n"
            "fn main() -> i64 { return apply(&inc, 2); }\n";
        // f(f(2)) = 4; h(lam(4)) = h(10) = 11; lam(lam(1)) = lam(4) = 10.
        const int64_t expect = 25;
        auto olow = lower_source(osrc);
        ck(olow != nullptr && count_op(olow->fns["apply"], ThinOp::CallTargetGuard) == 0 &&
               count_op(olow->fns["apply"], ThinOp::CallIndirect) >= 5,
           "RV-passes-7: fail-open lowering has unguarded fn-handle and lambda calls");
        if (olow) {
            bool trapped = false;
            ck(interp_program(*olow, olow->fns, "main", nullptr, &trapped) == expect && !trapped,
               "RV-passes-7: (fail-open) the unoptimized program computes the expected value");
            for (const char* spec : specs) {
                const std::string sn(spec == kProfileBalancedRecipe ? "balanced recipe" : spec);
                auto fns = olow->fns;
                EmberPassManager pm;
                std::string err;
                bool ok = build_pipeline_from_string(spec, *reg, pm, &err);
                std::string why;
                for (auto& [fname, fn] : fns) {
                    EmberAnalysisManager am;
                    PassRunReport rep = pm.run_checked(fn, am);
                    if (rep.stop_reason != PassStopReason::Completed) {
                        ok = false;
                        if (why.empty()) why = fname + ": " + rep.error;
                    }
                }
                ck(ok && interp_program(*olow, fns, "main", nullptr, &trapped) == expect && !trapped,
                   ("RV-passes-7: (fail-open) checked " + sn + " completes and computes the "
                    "expected value" + (why.empty() ? "" : " (" + why + ")")).c_str());
            }
        }
    }
}

// ─── Counted-loop range facts: lsr signed `iv % 2^k` -> `iv & (2^k - 1)` ───
//
// Hand-built twins of the slice_bounds hot loop (VReg form as lsr sees it in
// FULL, frame form as it sees it under `lsr` alone) with a knob per proof
// obligation. Every "stays" case must keep its Mod; the "fires" cases must
// become `And imm 63`, keep the DivOverflowCheck, and keep the Mod's home.

constexpr VReg LM_HV = 7;   // the induction VReg (v6 = its pair neighbour)

ThinInstr lm_cmp(VReg dst, VReg a, VReg b, int64_t imm, uint8_t pred, int32_t width,
                 int32_t off) {
    ThinInstr c = mk(ThinOp::Cmp, dst, a, b, imm, off);
    c.meta.cmp = pred; c.meta.width = width; c.meta.type = &type_bool();
    return c;
}

ThinBlock lm_block(uint32_t id) {
    ThinBlock b; b.id = id;
    return b;
}

void lm_jmp(ThinBlock& b, uint32_t target) {
    b.term.kind = TermKind::Jmp; b.term.target = target;
}

// bb0 entry (zero const v5) -> bb1 P (iv = init, acc = 0) -> bb2 H -> bb3 B -> bb4 L
// -> bb2; bb2 exits to bb5 (Return acc). B/L indices used by the cases:
//   B: [0] DivOverflowCheck hv, [1] Mod v20 = hv % 64, [2] Add v21 = hv + 1,
//      [3] Add v22 = v2 + v20     L: [0] Move hv = v21, [1] Move v2 = v22
ThinFunction lm_vreg_loop() {
    ThinFunction f;
    f.name = "lm"; f.frame.frame_size = 256; f.frame.rbx_save_offset = -8;
    f.frame.next_local_off = 200; f.frame.arg_temps_base = -200;
    ThinBlock b0 = lm_block(0), p = lm_block(1), h = lm_block(2), b = lm_block(3),
              l = lm_block(4), x = lm_block(5);
    b0.instrs.push_back(mk(ThinOp::ConstInt, 5, 0, 0, 0, -16));
    lm_jmp(b0, 1);
    p.instrs.push_back(mk(ThinOp::ConstInt, LM_HV, 0, 0, 0, -8));
    p.instrs.push_back(mk(ThinOp::ConstInt, 2, 0, 0, 0, -24));
    lm_jmp(p, 2);
    h.instrs.push_back(lm_cmp(10, LM_HV, 0, 1000, 2, 8, -32));
    h.instrs.push_back(lm_cmp(11, 10, 5, 0, 0, 1, -40));
    h.term.kind = TermKind::Branch; h.term.cond = 11;
    h.term.target = 5; h.term.false_target = 3;
    ThinInstr dc = mk(ThinOp::DivOverflowCheck, 0, LM_HV, 0, 0, 0);
    dc.meta.type = nullptr;
    b.instrs.push_back(dc);
    b.instrs.push_back(mk(ThinOp::Mod, 20, LM_HV, 0, 64, -48));
    b.instrs.push_back(mk(ThinOp::Add, 21, LM_HV, 0, 1, -56));
    b.instrs.push_back(mk(ThinOp::Add, 22, 2, 20, 0, -64));
    lm_jmp(b, 4);
    l.instrs.push_back(mk(ThinOp::Move, LM_HV, 21, 0, 0, -8));
    l.instrs.push_back(mk(ThinOp::Move, 2, 22, 0, 0, -24));
    lm_jmp(l, 2);
    x.term.kind = TermKind::Return; x.term.ret = 2;
    for (ThinBlock* blk : {&b0, &p, &h, &b, &l, &x}) f.blocks.push_back(std::move(*blk));
    return f;
}

// Frame form: P stores 0 to slot -8; H loads it; B loads it for the Mod and for
// the update `slot = slot + 1`. Indices: B [0] Load v19, [1] DivOverflowCheck,
// [2] Mod v20 = v19 % 64, [3] Load v24, [4] Add v25 = v24 + 1, [5] StoreFrame.
ThinFunction lm_frame_loop() {
    ThinFunction f;
    f.name = "lmf"; f.frame.frame_size = 256; f.frame.rbx_save_offset = -8;
    f.frame.next_local_off = 200; f.frame.arg_temps_base = -200;
    ThinBlock b0 = lm_block(0), p = lm_block(1), h = lm_block(2), b = lm_block(3),
              l = lm_block(4), x = lm_block(5);
    b0.instrs.push_back(mk(ThinOp::ConstInt, 5, 0, 0, 0, -16));
    lm_jmp(b0, 1);
    p.instrs.push_back(mk(ThinOp::ConstInt, 13, 0, 0, 0, -88));
    p.instrs.push_back(mk(ThinOp::StoreFrame, 0, 13, 0, 0, -8));
    lm_jmp(p, 2);
    h.instrs.push_back(mk(ThinOp::LoadFrame, 14, 0, 0, 0, -8));
    h.instrs.push_back(lm_cmp(10, 14, 0, 1000, 2, 8, -32));
    h.instrs.push_back(lm_cmp(11, 10, 5, 0, 0, 1, -40));
    h.term.kind = TermKind::Branch; h.term.cond = 11;
    h.term.target = 5; h.term.false_target = 3;
    b.instrs.push_back(mk(ThinOp::LoadFrame, 19, 0, 0, 0, -8));
    ThinInstr dc = mk(ThinOp::DivOverflowCheck, 0, 19, 0, 0, 0);
    dc.meta.type = nullptr;
    b.instrs.push_back(dc);
    b.instrs.push_back(mk(ThinOp::Mod, 20, 19, 0, 64, -48));
    b.instrs.push_back(mk(ThinOp::LoadFrame, 24, 0, 0, 0, -8));
    b.instrs.push_back(mk(ThinOp::Add, 25, 24, 0, 1, -56));
    b.instrs.push_back(mk(ThinOp::StoreFrame, 0, 25, 0, 0, -8));
    lm_jmp(b, 4);
    lm_jmp(l, 2);
    x.instrs.push_back(mk(ThinOp::ConstInt, 30, 0, 0, 7, -96));
    x.term.kind = TermKind::Return; x.term.ret = 30;
    for (ThinBlock* blk : {&b0, &p, &h, &b, &l, &x}) f.blocks.push_back(std::move(*blk));
    return f;
}

// Run lsr on a copy under the checked manager; fills the Mod/And counts.
struct LmResult { bool completed; size_t mods; size_t ands; size_t checks; ThinFunction f; };
LmResult lm_run(ThinFunction f, bool checked = true) {
    LmResult r{true, 0, 0, 0, ThinFunction{}};
    EmberPassManager pm;
    pm.add_pass(ext_opt::LoopStrengthReductionPass{});
    EmberAnalysisManager am;
    if (checked) {
        PassRunReport rep = pm.run_checked(f, am);
        r.completed = rep.stop_reason == PassStopReason::Completed;
    } else {
        pm.run(f, am);
    }
    r.mods = count_op(f, ThinOp::Mod);
    r.ands = count_op(f, ThinOp::And);
    r.checks = count_op(f, ThinOp::DivOverflowCheck);
    r.f = std::move(f);
    return r;
}

// Expect: the loop's Mod becomes `And imm 63` (home kept, check kept).
void lm_fires(const char* name, ThinFunction f, size_t blk, size_t idx) {
    const size_t checks_before = count_op(f, ThinOp::DivOverflowCheck);
    const int32_t home = f.blocks[blk].instrs[idx].meta.frame_off;
    LmResult r = lm_run(std::move(f));
    const ThinInstr& m = r.f.blocks[blk].instrs[idx];
    ck(r.completed && r.mods == 0 && r.ands == 1 && m.op == ThinOp::And &&
           m.src2 == 0 && m.imm.i == 63 && m.meta.frame_off == home &&
           r.checks == checks_before,
       (std::string("LSR-MOD fires: ") + name).c_str());
}

// Expect: nothing changes (Mod stays, no And).
void lm_stays(const char* name, ThinFunction f, bool checked = true) {
    const size_t ops = count_op(f, ThinOp::Mod);
    LmResult r = lm_run(std::move(f), checked);
    ck(r.completed && r.mods == ops && r.ands == 0,
       (std::string("LSR-MOD stays: ") + name).c_str());
}

void run_lsr_mod_checks() {
    std::printf("\n--- lsr counted-loop Mod -> And ---\n");
    // ---- positive: VReg form ----
    lm_fires("vreg form, wrapped Lt, zero const in dominating bb0", lm_vreg_loop(), 3, 1);
    {   // wrapper zero defined locally in the header
        ThinFunction f = lm_vreg_loop();
        f.blocks[0].instrs.clear();
        f.blocks[2].instrs.insert(f.blocks[2].instrs.begin(), mk(ThinOp::ConstInt, 5, 0, 0, 0, -16));
        lm_fires("wrapper zero local to the header", f, 3, 1);
    }
    {   // direct Lt: branch c ? body : exit
        ThinFunction f = lm_vreg_loop();
        f.blocks[2].instrs.pop_back();
        f.blocks[2].term.cond = 10; f.blocks[2].term.target = 3; f.blocks[2].term.false_target = 5;
        lm_fires("direct Lt (branch c ? body : exit)", f, 3, 1);
    }
    {   // direct Ge: branch c ? exit : body
        ThinFunction f = lm_vreg_loop();
        f.blocks[2].instrs.pop_back();
        f.blocks[2].instrs[0].meta.cmp = 5;
        f.blocks[2].term.cond = 10; f.blocks[2].term.target = 5; f.blocks[2].term.false_target = 3;
        lm_fires("direct Ge (branch c ? exit : body)", f, 3, 1);
    }
    {   // bound from a single-def dominating constant VReg
        ThinFunction f = lm_vreg_loop();
        f.blocks[0].instrs.push_back(mk(ThinOp::ConstInt, 8, 0, 0, 1000, -72));
        f.blocks[2].instrs[0].src2 = 8; f.blocks[2].instrs[0].imm.i = 0;
        lm_fires("bound is a single-def dominating const VReg", f, 3, 1);
    }
    {   // init through a Move of a single-def dominating constant; divisor VReg
        ThinFunction f = lm_vreg_loop();
        f.blocks[0].instrs.push_back(mk(ThinOp::ConstInt, 8, 0, 0, 0, -72));
        f.blocks[0].instrs.push_back(mk(ThinOp::ConstInt, 9, 0, 0, 16, -80));
        f.blocks[1].instrs[0] = mk(ThinOp::Move, LM_HV, 8, 0, 0, -8);
        ThinInstr& mod = f.blocks[3].instrs[1];
        mod.src2 = 9; mod.imm.i = 0;
        LmResult r = lm_run(f);
        ck(r.completed && r.mods == 0 && r.ands == 1 && r.f.blocks[3].instrs[1].imm.i == 15,
           "LSR-MOD fires: init Move of a const VReg, divisor from a const VReg (And imm 15)");
    }
    {   // Add-form update `hv = hv + 3` (no latch Move), positive init
        ThinFunction f = lm_vreg_loop();
        f.blocks[1].instrs[0].imm.i = 5;
        f.blocks[3].instrs = {f.blocks[3].instrs[0], f.blocks[3].instrs[1],
                              mk(ThinOp::Add, 22, 2, 20, 0, -64),
                              mk(ThinOp::Add, LM_HV, LM_HV, 0, 3, -8)};
        f.blocks[4].instrs = {mk(ThinOp::Move, 2, 22, 0, 0, -24)};
        lm_fires("Add-form update hv = hv + 3, init 5", f, 3, 1);
    }
    {   // Mod in the latch before the update Move
        ThinFunction f = lm_vreg_loop();
        ThinInstr mod = f.blocks[3].instrs[1];
        f.blocks[3].instrs.erase(f.blocks[3].instrs.begin() + 1);
        f.blocks[4].instrs.insert(f.blocks[4].instrs.begin(), mod);
        lm_fires("Mod in L before the latch Move", f, 4, 0);
    }
    // ---- positive: frame form ----
    lm_fires("frame form (LoadFrame/StoreFrame slot)", lm_frame_loop(), 3, 2);

    // ---- negatives ----
    {   ThinFunction f = lm_vreg_loop(); f.blocks[1].instrs[0].imm.i = -1;
        lm_stays("init -1", f); }
    {   ThinFunction f = lm_vreg_loop(); f.blocks[3].instrs[1].imm.i = 48;
        lm_stays("divisor 48 (not a power of two)", f); }
    {   ThinFunction f = lm_vreg_loop(); f.blocks[3].instrs[1].imm.i = 1;
        lm_stays("divisor 1", f); }
    {   ThinFunction f = lm_vreg_loop(); f.blocks[3].instrs[1].imm.i = int64_t{1} << 31;
        lm_stays("divisor 2^31", f); }
    {   ThinFunction f = lm_vreg_loop(); f.blocks[3].instrs[1].meta.width = 4;
        lm_stays("Mod width 4, Cmp/Add width 8", f); }
    {   ThinFunction f = lm_vreg_loop(); f.blocks[3].instrs[2].meta.width = 4;
        lm_stays("Add width 4, Cmp width 8", f); }
    {   ThinFunction f = lm_vreg_loop(); f.blocks[3].instrs[2].imm.i = -1;
        lm_stays("step -1", f); }
    {   ThinFunction f = lm_vreg_loop();   // i8-style: N=127, step 2 can wrap
        f.blocks[2].instrs[0].meta.width = 1; f.blocks[2].instrs[0].imm.i = 127;
        f.blocks[3].instrs[1].meta.width = 1; f.blocks[3].instrs[2].meta.width = 1;
        f.blocks[3].instrs[2].imm.i = 2;
        lm_stays("no-wrap violation (width 1, N=127, step 2)", f);
        ThinFunction g = lm_vreg_loop();   // same loop with step 1 does not wrap
        g.blocks[2].instrs[0].meta.width = 1; g.blocks[2].instrs[0].imm.i = 127;
        g.blocks[3].instrs[1].meta.width = 1; g.blocks[3].instrs[2].meta.width = 1;
        lm_fires("width 1, N=127, step 1 (no wrap)", g, 3, 1); }
    {   ThinFunction f = lm_vreg_loop();   // second in-loop def before the Mod
        f.blocks[3].instrs.insert(f.blocks[3].instrs.begin() + 1,
                                  mk(ThinOp::Add, LM_HV, LM_HV, 0, 5, -8));
        lm_stays("second in-loop def of the IV before the Mod", f); }
    {   ThinFunction f = lm_vreg_loop();   // pair producer whose second word is hv
        ThinInstr prod = mk(ThinOp::LoadFrame, LM_HV - 1, 0, 0, 0, -72);
        static Type slice_ty = [] { Type t = type_i64(); t.is_slice = true; return t; }();
        prod.meta.type = &slice_ty; prod.src1 = 2;  // computed pair load
        f.blocks[3].instrs.insert(f.blocks[3].instrs.begin() + 1, prod);
        lm_stays("pair producer with dst == hv-1 redefines the IV", f, false); }
    {   ThinFunction f = lm_vreg_loop(); f.blocks[1].instrs.erase(f.blocks[1].instrs.begin());
        lm_stays("preheader has no def of the IV", f, false); }
    {   ThinFunction f = lm_vreg_loop();   // init from a VReg with two defs
        f.blocks[0].instrs.push_back(mk(ThinOp::ConstInt, 8, 0, 0, 0, -72));
        f.blocks[5].instrs.push_back(mk(ThinOp::ConstInt, 8, 0, 0, 0, -72));
        f.blocks[1].instrs[0] = mk(ThinOp::Move, LM_HV, 8, 0, 0, -8);
        lm_stays("init VReg has two defs", f); }
    {   ThinFunction f = lm_vreg_loop();   // init const defined in a non-dominating arm
        ThinBlock arm = lm_block(6); arm.instrs.push_back(mk(ThinOp::ConstInt, 8, 0, 0, 0, -72));
        lm_jmp(arm, 1);
        f.blocks.push_back(std::move(arm));
        f.blocks[0].instrs.push_back(mk(ThinOp::ConstInt, 9, 0, 0, 0, -80));
        f.blocks[0].term.kind = TermKind::Branch; f.blocks[0].term.cond = 9;
        f.blocks[0].term.target = 6; f.blocks[0].term.false_target = 1;
        f.blocks[1].instrs[0] = mk(ThinOp::Move, LM_HV, 8, 0, 0, -8);
        lm_stays("init const in a non-dominating diamond arm", f); }
    {   ThinFunction f = lm_vreg_loop();   // wrapper zero in a non-dominating arm
        ThinBlock arm = lm_block(6); arm.instrs.push_back(mk(ThinOp::ConstInt, 5, 0, 0, 0, -16));
        lm_jmp(arm, 1);
        f.blocks[0].instrs[0] = mk(ThinOp::ConstInt, 9, 0, 0, 0, -80);
        f.blocks.push_back(std::move(arm));
        f.blocks[0].term.kind = TermKind::Branch; f.blocks[0].term.cond = 9;
        f.blocks[0].term.target = 6; f.blocks[0].term.false_target = 1;
        lm_stays("wrapper zero in a non-dominating diamond arm", f); }
    {   ThinFunction f = lm_vreg_loop(); f.blocks[2].instrs[0].meta.cmp = 3;
        lm_stays("header Le", f); }
    {   ThinFunction f = lm_vreg_loop(); f.blocks[3].instrs[1].meta.is_unsigned = 1;
        lm_stays("unsigned Mod", f); }
    {   ThinFunction f = lm_vreg_loop();   // dividend is hv - 100
        f.blocks[3].instrs.insert(f.blocks[3].instrs.begin() + 1,
                                  mk(ThinOp::Add, 9, LM_HV, 0, -100, -80));
        f.blocks[3].instrs[2].src1 = 9;
        lm_stays("dividend is hv - 100", f); }
    {   ThinFunction f = lm_vreg_loop();   // Mod after the latch update
        ThinInstr mod = f.blocks[3].instrs[1];
        f.blocks[3].instrs.erase(f.blocks[3].instrs.begin() + 1);
        f.blocks[4].instrs.push_back(mod);
        lm_stays("Mod in L after the latch Move", f); }
    {   ThinFunction f = lm_vreg_loop();
        ThinInstr call = mk(ThinOp::CallNative, 9, 0, 0, 0, -80);
        call.meta.native_name = "ember_probe";
        f.blocks[3].instrs.insert(f.blocks[3].instrs.begin(), call);
        lm_stays("CallNative in the body", f, false); }
    {   ThinFunction f = lm_vreg_loop();
        f.blocks[3].instrs.insert(f.blocks[3].instrs.begin(), mk(ThinOp::StoreAddr, 0, 2, 2));
        lm_stays("StoreAddr in the body", f, false); }
    {   ThinFunction f = lm_vreg_loop();   // StoreFrame to the IV's home
        f.blocks[3].instrs.insert(f.blocks[3].instrs.begin(), mk(ThinOp::StoreFrame, 0, 2, 0, 0, -8));
        lm_stays("StoreFrame onto the IV's home in the body", f); }
    {   ThinFunction f = lm_vreg_loop();   // computed StoreFrame
        f.blocks[3].instrs.insert(f.blocks[3].instrs.begin(), mk(ThinOp::StoreFrame, 0, 2, 2, 0, -64));
        lm_stays("computed StoreFrame in the body", f, false); }
    {   ThinFunction f = lm_vreg_loop();   // body ends in a branch (break shape)
        f.blocks[3].term.kind = TermKind::Branch; f.blocks[3].term.cond = 5;
        f.blocks[3].term.target = 5; f.blocks[3].term.false_target = 4;
        lm_stays("body ends in a Branch (break shape)", f); }
    {   ThinFunction f = lm_vreg_loop();   // header has three predecessors
        ThinBlock extra = lm_block(6); lm_jmp(extra, 2);
        f.blocks.push_back(std::move(extra));
        f.blocks[5].term.kind = TermKind::Branch; f.blocks[5].term.cond = 5;
        f.blocks[5].term.target = 6; f.blocks[5].term.false_target = 5;
        f.blocks[5].term.false_target = 5;
        lm_stays("header with three predecessors (continue shape)", f, false); }
    {   ThinFunction f = lm_vreg_loop();   // a try/catch op anywhere declines the function
        ThinInstr th = mk(ThinOp::Throw, 0, 5);
        f.blocks[5].instrs.push_back(th);
        lm_stays("function with an exception op", f, false); }
    {   ThinFunction f = lm_vreg_loop();   // Mod outside any loop
        f.blocks[0].instrs.push_back(mk(ThinOp::Mod, 9, 5, 0, 64, -80));
        LmResult r = lm_run(f);
        ck(r.completed && r.mods == 1 && r.ands == 1 &&
               r.f.blocks[0].instrs.back().op == ThinOp::Mod,
           "LSR-MOD stays: Mod outside any loop (the loop's own Mod fires)");
    }
    {   ThinFunction f = lm_vreg_loop();   // init from a non-constant (param-like) VReg
        f.blocks[0].instrs.push_back(mk(ThinOp::LoadFrame, 8, 0, 0, 0, -120));
        f.blocks[1].instrs[0] = mk(ThinOp::Move, LM_HV, 8, 0, 0, -8);
        lm_stays("init from a non-constant VReg", f); }
    // frame-form negatives
    {   ThinFunction f = lm_frame_loop(); f.blocks[1].instrs[0].imm.i = -3;
        lm_stays("frame form: negative init", f); }
    {   ThinFunction f = lm_frame_loop();   // a second writer of the slot
        f.blocks[3].instrs.insert(f.blocks[3].instrs.begin() + 3, mk(ThinOp::StoreFrame, 0, 19, 0, 0, -8));
        lm_stays("frame form: second store to the slot", f); }
    {   // the Mod's load of the slot comes after the update store
        ThinFunction f = lm_frame_loop();
        std::vector<ThinInstr>& bi = f.blocks[3].instrs;
        bi = {bi[3], bi[4], bi[5], bi[0], bi[1], bi[2]};
        lm_stays("frame form: Mod reads the slot after the update store", f);
    }
}
// End-to-end over the real lowering under each lsr-bearing spec: which Mods are
// rewritten (and which must keep their semantics), checked runs complete, and
// the interpreter computes the expected values.
void run_lsr_mod_source_checks() {
    std::printf("\n--- lsr Mod -> And on lowered sources ---\n");
    const char* kFull =
        "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,"
        "lsr,unroll,spill_elim,peephole,tco";
    const char* specs[] = {"lsr", "ssa,lsr",
                           "constprop,forward,copyprop,instcombine,dce,licm,dse,lsr", kFull};
    const char* slice_src =
        "fn main() -> i64 { let mut a: i64[64]; let mut k: i64 = 0;"
        " while (k < 64) { a[k] = k; k = k + 1; } let mut s: i64 = 0; let mut i: i64 = 0;"
        " while (i < 1000) { s = s + a[i % 64]; i = i + 1; } if (s != 31020) { return 1; }"
        " return 42; }\n";
    const char* mod_src =
        "fn neg_mod() -> i64 { let mut s: i64 = 0; let mut i: i64 = 0 - 70;"
        " while (i < 0) { s = s + (i % 64); i = i + 1; } return s; }\n"
        "fn start_mod(start: i64) -> i64 { let mut s: i64 = 0; let mut i: i64 = start;"
        " while (i < 10) { s = s + (i % 64); i = i + 1; } return s; }\n"
        "fn pos_mod() -> i64 { let mut s: i64 = 0; let mut i: i64 = 0;"
        " while (i < 200) { s = s + (i % 64); i = i + 1; } return s; }\n"
        "fn par_mod(x: i64) -> i64 { return x % 64; }\n"
        "fn main() -> i64 { if (neg_mod() != (0 - 2037)) { return 1; }"
        " if (pos_mod() != 6076) { return 2; } if (par_mod(0 - 70) != (0 - 6)) { return 3; }"
        " if (start_mod(0 - 70) != (0 - 1992)) { return 4; } if (start_mod(0) != 45) { return 5; }"
        " return 42; }\n";
    auto reg = std::make_unique<EmberPassRegistry>();
    ext_opt::register_passes(*reg);
    auto lslice = lower_source(slice_src);
    auto lmod = lower_source(mod_src);
    ck(lslice && lmod, "LSR-MOD-1/2: sources lower");
    if (!lslice || !lmod) return;
    for (const char* spec : specs) {
        const std::string sn(spec == kFull ? "FULL" : spec);
        for (int which = 0; which < 2; ++which) {
            const Lowered& low = which == 0 ? *lslice : *lmod;
            auto fns = low.fns;
            bool all_completed = true;
            for (auto& [name, fn] : fns) {
                EmberPassManager pm;
                std::string err;
                all_completed &= build_pipeline_from_string(spec, *reg, pm, &err);
                EmberAnalysisManager am;
                PassRunReport rep = pm.run_checked(fn, am);
                all_completed &= rep.stop_reason == PassStopReason::Completed;
            }
            const std::string tag = std::string(which == 0 ? "slice_bounds" : "lsr_mod_pow2") +
                                    " [" + sn + "]";
            ck(all_completed, ("LSR-MOD: checked run completes: " + tag).c_str());
            bool trapped = false;
            ck(interp_program(low, fns, "main", nullptr, &trapped) == 42 && !trapped,
               ("LSR-MOD: interpreter computes 42: " + tag).c_str());
            if (which == 0) {
                ck(count_op(fns["main"], ThinOp::Mod) == 0 && count_op(fns["main"], ThinOp::And) >= 1,
                   ("LSR-MOD-1: main's Mod became And: " + tag).c_str());
                ck(count_op(fns["main"], ThinOp::DivOverflowCheck) ==
                       count_op(low.fns.at("main"), ThinOp::DivOverflowCheck),
                   ("LSR-MOD-1: DivOverflowCheck count unchanged: " + tag).c_str());
            } else {
                ck(count_op(fns["pos_mod"], ThinOp::Mod) == 0 &&
                       count_op(fns["neg_mod"], ThinOp::Mod) == 1 &&
                       count_op(fns["start_mod"], ThinOp::Mod) == 1 &&
                       count_op(fns["par_mod"], ThinOp::Mod) == 1,
                   ("LSR-MOD-2: only pos_mod loses its Mod: " + tag).c_str());
                ck(interp_program(low, fns, "neg_mod", nullptr, &trapped) == -2037 &&
                       interp_program(low, fns, "pos_mod", nullptr, &trapped) == 6076 &&
                       interp_program(low, fns, "par_mod", nullptr, &trapped, {-70}) == -6 &&
                       interp_program(low, fns, "start_mod", nullptr, &trapped, {-70}) == -1992 &&
                       interp_program(low, fns, "start_mod", nullptr, &trapped, {0}) == 45,
                   ("LSR-MOD-2: per-function values: " + tag).c_str());
            }
        }
    }
}

// ─── D2: IntOverflowCheck (--debug) survives every pass and stays a guard ───
void run_int_overflow_guard_checks() {
    std::printf("\n--- IntOverflowCheck (D2) ---\n");
    // The guard sits immediately before its op and cannot be split from it.
    {
        ThinInstr g = mk(ThinOp::IntOverflowCheck, 0, 1, 1);
        g.meta.width = 4; g.meta.cmp = uint8_t(0);
        ThinFunction f = one_block({mk(ThinOp::ConstInt, 1, 0, 0, 7, -16), g,
                                    mk(ThinOp::Add, 2, 1, 1, 0, -24)}, 2);
        ThinIRMutation mut(f, PassGrowthLimits{});
        ck(!mut.split_block(0, 2).ok(), "D2: IntOverflowCheck/Add pair cannot be split");
        ck(classify_thin_effects(g).flags.has(ThinEffectFlag::MayTrap) &&
               !removable_if_result_dead(g, classify_thin_effects(g)),
           "D2: IntOverflowCheck is a MayTrap, non-removable guard");
    }
    const char* src =
        "fn cond(c: i64, x: i32) -> i32 { if (c != 0) { return x * 2; } return x; }\n"
        "fn lp(x: i32, n: i64) -> i32 {\n"
        "    let mut r: i32 = x; let mut i: i64 = 0;\n"
        "    while (i < n) { r = r + x; i++; }\n"
        "    return r;\n}\n"
        "fn ng(x: i32) -> i32 { return -x; }\n"
        "fn main() -> i64 { return 0; }\n";
    auto low = lower_source(src, nullptr, /*checked_arith=*/true);
    ck(low != nullptr, "D2: checked source lowers");
    if (!low) return;
    ck(count_op(low->fns["cond"], ThinOp::IntOverflowCheck) == 1 &&
           count_op(low->fns["lp"], ThinOp::IntOverflowCheck) >= 1 &&
           count_op(low->fns["ng"], ThinOp::IntOverflowCheck) == 1,
       "D2: user + * neg sites are guarded when checked_arith is on");
    auto rel = lower_source(src, nullptr, /*checked_arith=*/false);
    ck(rel && count_op(rel->fns["cond"], ThinOp::IntOverflowCheck) == 0 &&
           count_op(rel->fns["lp"], ThinOp::IntOverflowCheck) == 0,
       "D2: no guard without checked_arith");
    // The lowering's own i++ / address arithmetic on i64 `i` IS a user site (i++), so
    // lp has guards for r + x and i++.
    auto reg = std::make_unique<EmberPassRegistry>();
    ext_opt::register_passes(*reg);
    const char* specs[] = {
        "ssa", "constprop", "forward", "copyprop", "instcombine", "dce", "licm", "dse",
        "bounds-elim", "simplifycfg", "gvn", "sccp", "lsr", "unroll", "spill_elim", "peephole", "tco",
        "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco",
        "licm,gvn,dce,sccp,simplifycfg"};
    for (const char* spec : specs) {
        auto fns = low->fns;
        EmberPassManager pm;
        std::string err;
        bool ok = build_pipeline_from_string(spec, *reg, pm, &err);
        std::string why;
        std::unordered_map<std::string, size_t> before;
        for (auto& [fname, fn] : fns) before[fname] = count_op(fn, ThinOp::IntOverflowCheck);
        for (auto& [fname, fn] : fns) {
            EmberAnalysisManager am;
            PassRunReport rep = pm.run_checked(fn, am);
            if (rep.stop_reason != PassStopReason::Completed) { ok = false; if (why.empty()) why = fname + ": " + rep.error; }
        }
        const std::string sn(spec);
        bool kept = true;
        for (auto& [fname, fn] : fns)
            if (count_op(fn, ThinOp::IntOverflowCheck) < before[fname]) kept = false;
        ck(ok && kept, ("D2 [" + sn.substr(0, 40) + "]: checked pipeline completes and keeps every IntOverflowCheck" +
                        (why.empty() ? "" : " (" + why + ")")).c_str());
        // Behaviour: the guard is not hoisted out of the conditional / zero-trip loop.
        bool t = false;
        const int64_t MAXI = 2147483647;
        interp_program(*low, fns, "cond", nullptr, &t, {0, MAXI});
        ck(!t, ("D2 [" + sn.substr(0, 40) + "]: guard not hoisted above the untaken conditional").c_str());
        interp_program(*low, fns, "cond", nullptr, &t, {1, 1073741824});
        ck(t, ("D2 [" + sn.substr(0, 40) + "]: guarded x * 2 still traps in the taken branch").c_str());
        interp_program(*low, fns, "lp", nullptr, &t, {MAXI, 0});
        ck(!t, ("D2 [" + sn.substr(0, 40) + "]: zero-trip loop: guard not hoisted out of the body").c_str());
        interp_program(*low, fns, "lp", nullptr, &t, {MAXI, 1});
        ck(t, ("D2 [" + sn.substr(0, 40) + "]: loop body overflow still traps").c_str());
        interp_program(*low, fns, "ng", nullptr, &t, {-2147483647 - 1});
        ck(t, ("D2 [" + sn.substr(0, 40) + "]: neg of i32 MIN still traps").c_str());
        ck(interp_program(*low, fns, "ng", nullptr, &t, {5}) == -5 && !t,
           ("D2 [" + sn.substr(0, 40) + "]: in-range neg does not trap").c_str());
    }
}

// ─── SSA must not extend the live range of a GC-root-homed value ───
// v1 (homed at root cell -16) is stored to the plain slot -24; the lowering then
// zeroes the root home before the reload. Promoting -24 would turn the reload into
// v1, which the emitters/interpreter read from the zeroed home.
void run_ssa_gc_root_home_checks() {
    std::printf("\n--- SSA vs GC-root-homed values ---\n");
    auto build = [](bool rooted, bool clear_home = true) {
        ThinInstr lg = mk(ThinOp::LoadGlobal, 1, 0, 0, 0, -16);
        lg.meta.base_kind = AbsFixup::GlobalsBase; lg.meta.addend = 0;
        ThinInstr keep = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -24);
        ThinInstr z = mk(ThinOp::ConstInt, 2, 0, 0, 0, -32);
        ThinInstr zero = mk(ThinOp::StoreFrame, 0, 2, 0, 0, -16);
        ThinInstr ld = mk(ThinOp::LoadFrame, 3, 0, 0, 0, -24);
        ThinFunction f = clear_home ? one_block({lg, keep, z, zero, ld}, 3)
                                    : one_block({lg, keep, z, ld}, 3);
        if (rooted) f.frame.gc_ptr_frame_offs = {-16};
        return f;
    };
    auto run_ssa = [](ThinFunction& f) {
        auto reg = std::make_unique<EmberPassRegistry>();
        ext_opt::register_passes(*reg);
        EmberPassManager pm; std::string err;
        bool ok = build_pipeline_from_string("ssa", *reg, pm, &err);
        EmberAnalysisManager am;
        if (ok) pm.run_checked(f, am);
        return ok;
    };
    ThinFunction r = build(true);
    ck(run_ssa(r), "SSA-GC: pipeline builds");
    ck(r.blocks[0].term.ret != 1 && r.blocks[0].term.ret != 0,
       "SSA-GC: reload is not replaced by the root-homed value");
    bool kept = false;
    for (const auto& in : r.blocks[0].instrs)
        if (in.op == ThinOp::LoadFrame && in.meta.frame_off == -24) kept = true;
    ck(kept, "SSA-GC: the LoadFrame of the kept slot survives");
    // The general producer-home rule (fix/thinir-gc-crashes) also refuses the
    // promotion when the home is overwritten but is not a root cell.
    ThinFunction u = build(false);
    run_ssa(u);
    ck(u.blocks[0].term.ret != 1, "SSA-GC: an overwritten (unrooted) home also blocks the promotion");
    // Control: nothing writes the home, so the copy is still promoted.
    ThinFunction c = build(false, false);
    run_ssa(c);
    ck(c.blocks[0].term.ret == 1, "SSA-GC control: with the home never written the slot is promoted");
}

// ─── forward must not split a lambda pair ───
// Mirrors the IR of a lambda copy (`let g = f;`): a typed pair LoadFrame (body
// word v1, env word v2 = v1 + 1) and a plain env-word LoadFrame, then a typed
// pair StoreFrame and a plain env-word StoreFrame. The plain store replaces the
// pair fact with a word fact; forwarding the later plain env-word load to a Move
// of the old env, while the typed body-word load stays live, splits the pair
// when the source is reassigned in between (new body on the old env: SIGSEGV).
void run_forward_pair_split_checks() {
    std::printf("\n--- forward vs lambda pairs ---\n");
    static Type lam_ty = [] { Type t = type_i64(); t.is_lambda = true; return t; }();
    auto run_fwd = [](ThinFunction& f) {
        auto reg = std::make_unique<EmberPassRegistry>();
        ext_opt::register_passes(*reg);
        EmberPassManager pm; std::string err;
        bool ok = build_pipeline_from_string("forward", *reg, pm, &err);
        EmberAnalysisManager am;
        if (ok) pm.run_checked(f, am);
        return ok;
    };
    auto kept_load = [](const ThinFunction& f, int32_t off) {
        for (const auto& in : f.blocks[0].instrs)
            if (in.op == ThinOp::LoadFrame && in.meta.frame_off == off) return true;
        return false;
    };
    ThinInstr l1 = mk(ThinOp::LoadFrame, 1, 0, 0, 0, -56); l1.meta.type = &lam_ty;
    ThinInstr l2 = mk(ThinOp::LoadFrame, 2, 0, 0, 0, -48);
    ThinInstr s1 = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -72); s1.meta.type = &lam_ty;
    ThinInstr s2 = mk(ThinOp::StoreFrame, 0, 2, 0, 0, -64);
    ThinInstr l4 = mk(ThinOp::LoadFrame, 4, 0, 0, 0, -72); l4.meta.type = &lam_ty;
    ThinInstr l5 = mk(ThinOp::LoadFrame, 5, 0, 0, 0, -64);
    ThinFunction f = one_block({l1, l2, s1, s2, l4, l5}, 5);
    ck(run_fwd(f), "FWD-PAIR: pipeline builds");
    ck(kept_load(f, -64), "FWD-PAIR: the env-word load of a pair stays a LoadFrame");
    // Control: a plain word store/load pair is still forwarded to a Move.
    ThinInstr c1 = mk(ThinOp::ConstInt, 1, 0, 0, 7, -16);
    ThinInstr cs = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -64);
    ThinInstr cl = mk(ThinOp::LoadFrame, 2, 0, 0, 0, -64);
    ThinFunction c = one_block({c1, cs, cl}, 2);
    run_fwd(c);
    const ThinInstr* d = def_of(c, 2);
    ck(d && d->op == ThinOp::Move, "FWD-PAIR control: a plain store/load pair is still forwarded");
}

// ─── CFG-aware GC root-home verifier (follow-up (i)) ───
void run_gc_roothome_cfg_checks() {
    std::printf("\n--- verify_gc_roothome_cfg ---\n");
    std::string err;

    // 1. Valid: LoadFrame of GC-root slot used BEFORE any write in same block.
    {
        ThinInstr ld = mk(ThinOp::LoadFrame, 1, 0, 0, 0, -24);
        ThinInstr use = mk(ThinOp::Add, 2, 1, 0, 8, -32);
        ThinInstr z = mk(ThinOp::ConstInt, 3, 0, 0, 0, -40);
        ThinInstr clr = mk(ThinOp::StoreFrame, 0, 3, 0, 0, -24);
        ThinFunction f = one_block({ld, use, z, clr}, 2);
        f.frame.gc_ptr_frame_offs = {-24};
        err.clear();
        ck(verify_gc_roothome_cfg(f, &err), "ROOTHOME valid: use before slot clear in same block");
    }

    // 2. Valid: StoreFrame overwriting slot WITH the loaded vreg itself reads before write.
    {
        ThinInstr ld = mk(ThinOp::LoadFrame, 1, 0, 0, 0, -24);
        ThinInstr st = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -24);
        ThinInstr z = mk(ThinOp::ConstInt, 2, 0, 0, 0, -40);
        ThinFunction f = one_block({ld, st, z}, 2);
        f.frame.gc_ptr_frame_offs = {-24};
        err.clear();
        ck(verify_gc_roothome_cfg(f, &err), "ROOTHOME valid: StoreFrame reads vreg before writing its own slot");
    }

    // 3. Valid (CFG-aware!): write on `then` branch, use on disjoint `else` branch.
    //    A linear scanner produces a false positive here.
    {
        ThinFunction f;
        f.name = "disjoint_branches";
        f.frame.frame_size = 256; f.frame.rbx_save_offset = -8;
        f.frame.next_local_off = 200; f.frame.arg_temps_base = -200;
        f.frame.gc_ptr_frame_offs = {-24};
        ThinBlock b0; b0.id = 0;
        b0.instrs = {
            mk(ThinOp::LoadFrame, 1, 0, 0, 0, -24),
            mk(ThinOp::ConstInt, 6, 0, 0, 1, -64)
        };
        b0.term.kind = TermKind::Branch; b0.term.cond = 6; b0.term.target = 1; b0.term.false_target = 2;
        ThinBlock b1; b1.id = 1;
        b1.instrs = {
            mk(ThinOp::ConstInt, 5, 0, 0, 0, -56),
            mk(ThinOp::StoreFrame, 0, 5, 0, 0, -24)
        };
        b1.term.kind = TermKind::Jmp; b1.term.target = 3;
        ThinBlock b2; b2.id = 2;
        b2.instrs = {mk(ThinOp::Add, 2, 1, 0, 8, -48)};
        b2.term.kind = TermKind::Return; b2.term.ret = 2;
        ThinBlock b3; b3.id = 3;
        b3.instrs = {mk(ThinOp::ConstInt, 7, 0, 0, 0, -40)};
        b3.term.kind = TermKind::Return; b3.term.ret = 7;
        f.blocks = {b0, b1, b2, b3};
        err.clear();
        ck(verify_gc_roothome_cfg(f, &err), "ROOTHOME valid: write on then branch, use on disjoint else branch");
    }

    // 4. Valid: vreg redefined after write before subsequent use.
    {
        ThinInstr ld = mk(ThinOp::LoadFrame, 1, 0, 0, 0, -24);
        ThinInstr z = mk(ThinOp::ConstInt, 5, 0, 0, 0, -56);
        ThinInstr clr = mk(ThinOp::StoreFrame, 0, 5, 0, 0, -24);
        ThinInstr redef = mk(ThinOp::ConstInt, 1, 0, 0, 99, -40);
        ThinInstr use = mk(ThinOp::Add, 2, 1, 0, 1, -48);
        ThinFunction f = one_block({ld, z, clr, redef, use}, 2);
        f.frame.gc_ptr_frame_offs = {-24};
        err.clear();
        ck(verify_gc_roothome_cfg(f, &err), "ROOTHOME valid: vreg redefined after slot write before use");
    }

    // 5. Valid: plain LoadFrame adjacent to an unrelated GC-root slot.
    {
        ThinInstr ld = mk(ThinOp::LoadFrame, 1, 0, 0, 0, -32);
        ThinInstr z = mk(ThinOp::ConstInt, 5, 0, 0, 0, -56);
        ThinInstr clr = mk(ThinOp::StoreFrame, 0, 5, 0, 0, -24);
        ThinInstr use = mk(ThinOp::Add, 2, 1, 0, 1, -48);
        ThinFunction f = one_block({ld, z, clr, use}, 2);
        f.frame.gc_ptr_frame_offs = {-24};
        err.clear();
        ck(verify_gc_roothome_cfg(f, &err), "ROOTHOME valid: plain word LoadFrame adjacent to unrelated GC root");
    }

    // 6. Valid: loop that reloads the root slot at the top before clearing it at the bottom.
    {
        ThinFunction f;
        f.name = "loop_reload";
        f.frame.frame_size = 256; f.frame.rbx_save_offset = -8;
        f.frame.next_local_off = 200; f.frame.arg_temps_base = -200;
        f.frame.gc_ptr_frame_offs = {-24};
        ThinBlock b0; b0.id = 0;
        b0.instrs = {mk(ThinOp::ConstInt, 6, 0, 0, 1, -64)};
        b0.term.kind = TermKind::Jmp; b0.term.target = 1;
        ThinBlock b1; b1.id = 1;
        b1.instrs = {
            mk(ThinOp::LoadFrame, 1, 0, 0, 0, -24),
            mk(ThinOp::Add, 2, 1, 0, 8, -48),
            mk(ThinOp::ConstInt, 5, 0, 0, 0, -56),
            mk(ThinOp::StoreFrame, 0, 5, 0, 0, -24)
        };
        b1.term.kind = TermKind::Branch; b1.term.cond = 6; b1.term.target = 1; b1.term.false_target = 2;
        ThinBlock b2; b2.id = 2;
        b2.instrs = {mk(ThinOp::ConstInt, 7, 0, 0, 0, -40)};
        b2.term.kind = TermKind::Return; b2.term.ret = 7;
        f.blocks = {b0, b1, b2};
        err.clear();
        ck(verify_gc_roothome_cfg(f, &err), "ROOTHOME valid: loop reloads root slot before use on each iteration");
    }

    // 7. Invalid: LoadFrame followed by StoreFrame to that slot before use in same block.
    {
        ThinInstr ld = mk(ThinOp::LoadFrame, 1, 0, 0, 0, -24);
        ThinInstr z = mk(ThinOp::ConstInt, 5, 0, 0, 0, -56);
        ThinInstr clr = mk(ThinOp::StoreFrame, 0, 5, 0, 0, -24);
        ThinInstr use = mk(ThinOp::Add, 2, 1, 0, 8, -48);
        ThinFunction f = one_block({ld, z, clr, use}, 2);
        f.frame.gc_ptr_frame_offs = {-24};
        err.clear();
        ck(!verify_gc_roothome_cfg(f, &err) && !err.empty(),
           "ROOTHOME invalid: StoreFrame before use in same block");
    }

    // 8. Invalid: LoadFrame followed by CopyBytes overlapping the GC-root slot before use.
    {
        ThinInstr ld = mk(ThinOp::LoadFrame, 1, 0, 0, 0, -24);
        ThinInstr cb = mk(ThinOp::CopyBytes, 0, 0, 0, 0, -32);
        cb.meta.len = 16; cb.meta.field_off = -80;
        ThinInstr use = mk(ThinOp::Add, 2, 1, 0, 8, -48);
        ThinFunction f = one_block({ld, cb, use}, 2);
        f.frame.gc_ptr_frame_offs = {-24};
        err.clear();
        ck(!verify_gc_roothome_cfg(f, &err) && !err.empty(),
           "ROOTHOME invalid: CopyBytes overlapping GC-root slot before use");
    }

    // 9. Invalid: write in predecessor branch reaching use in join successor.
    {
        ThinFunction f;
        f.name = "pred_write_succ_use";
        f.frame.frame_size = 256; f.frame.rbx_save_offset = -8;
        f.frame.next_local_off = 200; f.frame.arg_temps_base = -200;
        f.frame.gc_ptr_frame_offs = {-24};
        ThinBlock b0; b0.id = 0;
        b0.instrs = {
            mk(ThinOp::LoadFrame, 1, 0, 0, 0, -24),
            mk(ThinOp::ConstInt, 6, 0, 0, 1, -64)
        };
        b0.term.kind = TermKind::Branch; b0.term.cond = 6; b0.term.target = 1; b0.term.false_target = 2;
        ThinBlock b1; b1.id = 1;
        b1.instrs = {
            mk(ThinOp::ConstInt, 5, 0, 0, 0, -56),
            mk(ThinOp::StoreFrame, 0, 5, 0, 0, -24)
        };
        b1.term.kind = TermKind::Jmp; b1.term.target = 3;
        ThinBlock b2; b2.id = 2;
        b2.term.kind = TermKind::Jmp; b2.term.target = 3;
        ThinBlock b3; b3.id = 3;
        b3.instrs = {mk(ThinOp::Add, 2, 1, 0, 8, -48)};
        b3.term.kind = TermKind::Return; b3.term.ret = 2;
        f.blocks = {b0, b1, b2, b3};
        err.clear();
        ck(!verify_gc_roothome_cfg(f, &err) && !err.empty(),
           "ROOTHOME invalid: write in predecessor block reaching use in join successor");
    }

    // 10. Invalid: loop back-edge write reaching use in the loop body.
    {
        ThinFunction f;
        f.name = "loop_backedge_write";
        f.frame.frame_size = 256; f.frame.rbx_save_offset = -8;
        f.frame.next_local_off = 200; f.frame.arg_temps_base = -200;
        f.frame.gc_ptr_frame_offs = {-24};
        ThinBlock b0; b0.id = 0;
        b0.instrs = {
            mk(ThinOp::LoadFrame, 1, 0, 0, 0, -24),
            mk(ThinOp::ConstInt, 6, 0, 0, 1, -64)
        };
        b0.term.kind = TermKind::Jmp; b0.term.target = 1;
        ThinBlock b1; b1.id = 1;
        b1.instrs = {
            mk(ThinOp::Add, 2, 1, 0, 8, -48),
            mk(ThinOp::ConstInt, 5, 0, 0, 0, -56),
            mk(ThinOp::StoreFrame, 0, 5, 0, 0, -24)
        };
        b1.term.kind = TermKind::Branch; b1.term.cond = 6; b1.term.target = 1; b1.term.false_target = 2;
        ThinBlock b2; b2.id = 2;
        b2.term.kind = TermKind::Return; b2.term.ret = 2;
        f.blocks = {b0, b1, b2};
        err.clear();
        ck(!verify_gc_roothome_cfg(f, &err) && !err.empty(),
           "ROOTHOME invalid: loop back-edge write reaching use in loop body");
    }

    // 11. Invalid: return terminator uses a stale vreg.
    {
        ThinInstr ld = mk(ThinOp::LoadFrame, 1, 0, 0, 0, -24);
        ThinInstr z = mk(ThinOp::ConstInt, 5, 0, 0, 0, -56);
        ThinInstr clr = mk(ThinOp::StoreFrame, 0, 5, 0, 0, -24);
        ThinFunction f = one_block({ld, z, clr}, 1);
        f.frame.gc_ptr_frame_offs = {-24};
        err.clear();
        ck(!verify_gc_roothome_cfg(f, &err) && !err.empty(),
           "ROOTHOME invalid: Return terminator uses stale GC-root LoadFrame");
    }

    // 11b. Invalid: lambda pair LoadFrame whose env word (off+8) is overwritten before use of dst+1.
    {
        static Type lam_ty = [] { Type t = type_i64(); t.is_lambda = true; return t; }();
        ThinInstr ld = mk(ThinOp::LoadFrame, 1, 0, 0, 0, -32);
        ld.meta.type = &lam_ty;
        ThinInstr z = mk(ThinOp::ConstInt, 5, 0, 0, 0, -56);
        ThinInstr clr = mk(ThinOp::StoreFrame, 0, 5, 0, 0, -24);
        ThinInstr use = mk(ThinOp::Add, 3, 2, 0, 1, -48);
        ThinFunction f = one_block({ld, z, clr, use}, 3);
        f.frame.gc_ptr_frame_offs = {-24};
        err.clear();
        ck(!verify_gc_roothome_cfg(f, &err) && !err.empty(),
           "ROOTHOME invalid: lambda pair env word used after write to env root slot");
    }

    // 12. Valid: lower every tests/lang/valid_gc_root_*.ember fixture with GC
    //     enabled and confirm zero roothome violations across all lowered fns.
#ifdef EMBER_LANG_FIXTURES
    {
        namespace fs = std::filesystem;
        std::vector<fs::path> fixtures;
        for (const auto& ent : fs::directory_iterator(EMBER_LANG_FIXTURES)) {
            if (!ent.is_regular_file()) continue;
            std::string name = ent.path().filename().string();
            if (name.rfind("valid_gc_root_", 0) == 0 &&
                name.size() > 6 && name.compare(name.size() - 6, 6, ".ember") == 0)
                fixtures.push_back(ent.path());
        }
        std::sort(fixtures.begin(), fixtures.end());
        ck(!fixtures.empty(), "ROOTHOME fixtures: found valid_gc_root_*.ember fixtures");

        auto register_gc_sigs = [](std::unordered_map<std::string, NativeSig>& natives) {
            Type T = type_i64();
            auto add = [&](const char* name, std::vector<Type> params) {
                NativeSig sig; sig.name = name; sig.ret = T; sig.params = std::move(params); sig.fn_ptr = nullptr;
                natives[name] = std::move(sig);
            };
            add("__ember_gc_alloc_env", {T});
            add("__ember_gc_alloc_obj", {T, T});
            add("__ember_gc_ref_begin", {});
            add("__ember_gc_ref_add", {T});
            add("__ember_gc_alloc_staged", {T});
            add("__ember_gc_delete_obj", {T});
            add("__ember_gc_collect", {});
            add("__ember_gc_live", {});
            add("__ember_gc_write_barrier", {T, T});
            add("gc_collect", {});
        };

        size_t checked_fns = 0;
        size_t rooted_fns = 0;
        size_t failed_fixtures = 0;
        for (const auto& p : fixtures) {
            std::ifstream ifs(p);
            std::ostringstream ss;
            ss << ifs.rdbuf();
            std::string src = ss.str();

            std::string fname = p.string();
            auto lr = tokenize(src, fname.c_str());
            if (!lr.ok) {
                std::printf("  tokenize failed: %s\n", p.filename().string().c_str());
                ++failed_fixtures;
                continue;
            }
            auto pr = parse(std::move(lr.toks));
            if (!pr.ok) {
                std::printf("  parse failed: %s\n", p.filename().string().c_str());
                ++failed_fixtures;
                continue;
            }
            Program prog = std::move(pr.program);
            std::unordered_map<std::string, int> slots;
            int si = 0;
            for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si; ++si; }
            std::unordered_map<std::string, NativeSig> natives;
            register_gc_sigs(natives);
            OpOverloadTable overloads;
            StructLayoutTable layouts = build_struct_layouts(prog);
            prog.string_xor_key = 0;
            auto sr = sema(prog, natives, slots, 0, &overloads, &layouts);
            if (!sr.ok) {
                std::string msg = sr.errors.empty() ? "" : sr.errors[0].msg;
                std::printf("  sema failed: %s (%s)\n", p.filename().string().c_str(), msg.c_str());
                ++failed_fixtures;
                continue;
            }
            CodeGenCtx ctx;
            ctx.natives = &natives;
            ctx.script_slots = &slots;
            ctx.structs = &layouts;
            ctx.use_context_reg = true;
            ctx.use_gc_env = true;
            ctx.enable_ir_backend = false;
            for (auto& fn : prog.funcs) {
                ThinFunction tf = lower_function(fn, ctx);
                ++checked_fns;
                if (!tf.frame.gc_ptr_frame_offs.empty()) ++rooted_fns;
                err.clear();
                if (!verify_gc_roothome_cfg(tf, &err)) {
                    std::printf("  VIOLATION in %s: %s\n", p.filename().string().c_str(), err.c_str());
                    ++failed_fixtures;
                }
            }
        }
        std::printf("  checked %zu fixtures (%zu functions, %zu with GC roots), %zu failures\n",
                    fixtures.size(), checked_fns, rooted_fns, failed_fixtures);
        ck(failed_fixtures == 0 && checked_fns > 0 && rooted_fns > 0,
           "ROOTHOME fixtures: all lowered valid_gc_root_*.ember functions pass CFG check");
    }
#endif
}

} // namespace

int main() {
    std::printf("=== passes_fix_regression_test ===\n");

    // ─── F39: split_block legality ───
    {
        // IndexAddr (register-only) -> computed LoadFrame.
        ThinInstr ia = mk(ThinOp::IndexAddr, 2, 0, 1, 0, -48);
        ThinInstr ld = mk(ThinOp::LoadFrame, 3, 2, 0, 0, -56);
        ThinFunction f = one_block({mk(ThinOp::ConstInt, 1, 0, 0, 1, -16), ia, ld}, 3);
        ThinIRMutation mut(f, PassGrowthLimits{});
        auto r = mut.split_block(0, 2);
        ck(!r.ok() && r.error.status == MutationStatus::InvalidArgument,
           "F39: split between IndexAddr and its LoadFrame is refused");
        auto r0 = mut.split_block(0, 1);
        ck(r0.ok(), "F39: a split before the IndexAddr (nothing crosses) is allowed");
    }
    {
        // FieldAddr frame_off=0 (by-ref capture address) -> StoreFrame.
        ThinInstr fa = mk(ThinOp::FieldAddr, 1, 0, 0, 0, 0);
        fa.meta.field_off = -16;
        ThinInstr st = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -24);
        ThinFunction f = one_block({fa, st, mk(ThinOp::LoadFrame, 2, 0, 0, 0, -24)}, 2);
        ThinIRMutation mut(f, PassGrowthLimits{});
        ck(!mut.split_block(0, 1).ok(),
           "F127: split between a homeless FieldAddr and its StoreFrame is refused");
    }
    {
        // MakeSlice -> len ConstInt -> slice StoreFrame (pair use).
        auto slice_ty = std::make_shared<Type>();
        slice_ty->prim = Prim::I64; slice_ty->is_slice = true;
        slice_ty->elem = std::make_shared<Type>(); slice_ty->elem->prim = Prim::I64;
        ThinInstr ms = mk(ThinOp::MakeSlice, 4, 0, 0, 0, -48);
        ms.meta.type = slice_ty.get(); ms.meta.len = 4;
        ThinInstr len = mk(ThinOp::ConstInt, 5, 0, 0, 4, 0);
        ThinInstr st = mk(ThinOp::StoreFrame, 0, 4, 0, 0, -80);
        st.meta.type = slice_ty.get();
        ThinFunction f = one_block({ms, len, st, mk(ThinOp::ConstInt, 6, 0, 0, 0, -16)}, 6);
        f.owned_types.push_back(slice_ty);
        ThinIRMutation mut(f, PassGrowthLimits{});
        ck(!mut.split_block(0, 1).ok() && !mut.split_block(0, 2).ok(),
           "F39: splits between MakeSlice and the slice store are refused");
        ck(mut.split_block(0, 3).ok(), "F39: a split after the slice is homed is allowed");
    }
    {
        // Adjacency pairs + CatchEntry landing pad.
        ThinFunction f = one_block({mk(ThinOp::ConstInt, 1, 0, 0, 7, -16),
                                    mk(ThinOp::DivOverflowCheck, 0, 1, 1),
                                    mk(ThinOp::Div, 2, 1, 1, 0, -24)}, 2);
        ThinIRMutation mut(f, PassGrowthLimits{});
        ck(!mut.split_block(0, 2).ok(), "F39: DivOverflowCheck/Div pair cannot be split");
        ThinFunction g = one_block({mk(ThinOp::CatchEntry, 0, 0, 0, 0, -16)}, 0);
        ThinIRMutation mut2(g, PassGrowthLimits{});
        ck(!mut2.split_block(0, 0).ok(), "F14/F39: CatchEntry stays first in its block");
    }
    // opaque_pred / deadcode / block_split at full density over many seeds:
    // the address producer and its consumer always stay adjacent.
    {
        bool ok_op = true, ok_dc = true, ok_bs = true;
        for (uint64_t seed = 0; seed < 32; ++seed) {
            auto opts = make_profile_options(seed, 1'000'000, PassGrowthLimits{}, "passes_fix");
            {
                ThinInstr fa = mk(ThinOp::FieldAddr, 1, 0, 0, 0, 0);
                fa.meta.field_off = -16;
                ThinFunction f = one_block({fa,
                                            mk(ThinOp::StoreFrame, 0, 1, 0, 0, -24),
                                            mk(ThinOp::LoadFrame, 2, 0, 0, 0, -24)}, 2);
                run_pass(ext_obf::OpaquePredicatesPass{opts}, f);
                ok_op &= adjacent(f, ThinOp::FieldAddr, ThinOp::StoreFrame);
            }
            {
                ThinFunction f = one_block({mk(ThinOp::ConstInt, 1, 0, 0, 1, -16),
                                            mk(ThinOp::IndexAddr, 2, 0, 1, 0, -48),
                                            mk(ThinOp::LoadFrame, 3, 2, 0, 0, -56)}, 3);
                run_pass(ext_obf::DeadCodeInjectionPass{opts}, f);
                ok_dc &= adjacent(f, ThinOp::IndexAddr, ThinOp::LoadFrame);
            }
            {
                std::vector<ThinInstr> v;
                for (int k = 0; k < 6; ++k) v.push_back(mk(ThinOp::ConstInt, VReg(10 + k), 0, 0, k, -16 - 8 * k));
                v.push_back(mk(ThinOp::IndexAddr, 2, 0, 10, 0, -120));
                v.push_back(mk(ThinOp::LoadFrame, 3, 2, 0, 0, -128));
                for (int k = 0; k < 4; ++k) v.push_back(mk(ThinOp::ConstInt, VReg(20 + k), 0, 0, k, -136 - 8 * k));
                ThinFunction f = one_block(std::move(v), 3);
                run_pass(ext_obf::BlockSplittingPass{opts}, f);
                ok_bs &= adjacent(f, ThinOp::IndexAddr, ThinOp::LoadFrame);
            }
        }
        ck(ok_op, "F127: opaque_pred never splits a FieldAddr from its StoreFrame (32 seeds)");
        ck(ok_dc, "F39: deadcode never splits an IndexAddr from its LoadFrame (32 seeds)");
        ck(ok_bs, "F39: block_split never splits an IndexAddr from its LoadFrame (32 seeds)");
    }

    // ─── F14: SimplifyCFG + try/catch ───
    {
        // bb0: TryCatch(slot=3); call; Jmp bb2      bb1: unreachable junk
        // bb2: CatchCleanup; Jmp bb4                bb3: CatchEntry; Jmp bb4
        // bb4: Return
        ThinFunction f;
        f.name = "tc";
        f.frame.frame_size = 64; f.frame.next_local_off = 32; f.frame.rbx_save_offset = -8;
        auto blk = [&](uint32_t id) { ThinBlock b; b.id = id; return b; };
        ThinBlock b0 = blk(0);
        ThinInstr tc = mk(ThinOp::TryCatch, 0, 0, 0, 0, -16); tc.meta.slot = 3;
        b0.instrs.push_back(tc);
        b0.term.kind = TermKind::Jmp; b0.term.target = 2;
        ThinBlock b1 = blk(1);
        b1.instrs.push_back(mk(ThinOp::ConstInt, 1, 0, 0, 5, -24));
        b1.term.kind = TermKind::Jmp; b1.term.target = 4;
        ThinBlock b2 = blk(2);
        ThinInstr cc = mk(ThinOp::CatchCleanup, 0); cc.imm.i = 1;
        b2.instrs.push_back(cc);
        b2.term.kind = TermKind::Jmp; b2.term.target = 4;
        ThinBlock b3 = blk(3);
        b3.instrs.push_back(mk(ThinOp::CatchEntry, 0, 0, 0, 0, -16));
        b3.term.kind = TermKind::Jmp; b3.term.target = 4;
        ThinBlock b4 = blk(4);
        b4.instrs.push_back(mk(ThinOp::LoadFrame, 2, 0, 0, 0, -16));
        b4.term.kind = TermKind::Return; b4.term.ret = 2;
        f.blocks = {b0, b1, b2, b3, b4};
        run_pass(ext_opt::SimplifyCFGPass{}, f);
        bool slot_ok = false;
        for (const auto& b : f.blocks)
            for (const auto& in : b.instrs)
                if (in.op == ThinOp::TryCatch && in.meta.slot >= 0 &&
                    size_t(in.meta.slot) < f.blocks.size()) {
                    const auto& target = f.blocks[size_t(in.meta.slot)];
                    slot_ok = !target.instrs.empty() &&
                              target.instrs.front().op == ThinOp::CatchEntry;
                }
        ck(count_op(f, ThinOp::CatchEntry) == 1, "F14: the catch landing block survives simplifycfg");
        ck(slot_ok, "F14: TryCatch.meta.slot names the CatchEntry block after renumbering");
        ck(count_op(f, ThinOp::ConstInt) == 0, "F14: the genuinely unreachable block is still removed");
    }

    // ─── F38 / F66: array initializers read through IndexAddr ───
    {
        ThinInstr s0 = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -48); s0.meta.field_off = 1;
        ThinInstr s1 = mk(ThinOp::StoreFrame, 0, 2, 0, 0, -40); s1.meta.field_off = 1;
        ThinFunction f = one_block({mk(ThinOp::ConstInt, 1, 0, 0, 11, -64),
                                    s0,
                                    mk(ThinOp::ConstInt, 2, 0, 0, 42, -72),
                                    s1,
                                    mk(ThinOp::LoadFrame, 4, 0, 0, 0, -16),
                                    mk(ThinOp::IndexAddr, 5, 0, 4, 0, -48),
                                    mk(ThinOp::LoadFrame, 6, 5, 0, 0, -80)}, 6);
        ThinFunction g = f;
        run_pass(ext_opt::DeadCodeElimPass{}, f);
        run_pass(ext_opt::ConstPropPass{}, g);
        ck(count_op(f, ThinOp::StoreFrame) == 2, "F38: DCE keeps element stores read via IndexAddr");
        ck(count_op(g, ThinOp::StoreFrame) == 2, "F38: ConstProp sweep keeps element stores read via IndexAddr");
    }

    // ─── F84: GVN across a store in a sibling arm ───
    {
        ThinFunction f;
        f.name = "gvn";
        f.frame.frame_size = 64; f.frame.next_local_off = 48; f.frame.rbx_save_offset = -8;
        ThinBlock b0; b0.id = 0;
        b0.instrs.push_back(mk(ThinOp::LoadFrame, 1, 0, 0, 0, -16));
        b0.instrs.push_back(mk(ThinOp::LoadFrame, 7, 0, 0, 0, -32));
        b0.term.kind = TermKind::Branch; b0.term.cond = 7; b0.term.target = 1; b0.term.false_target = 2;
        ThinBlock b1; b1.id = 1;
        b1.instrs.push_back(mk(ThinOp::ConstInt, 2, 0, 0, 99, -40));
        b1.instrs.push_back(mk(ThinOp::StoreFrame, 0, 2, 0, 0, -16));
        b1.term.kind = TermKind::Jmp; b1.term.target = 3;
        ThinBlock b2; b2.id = 2;
        b2.term.kind = TermKind::Jmp; b2.term.target = 3;
        ThinBlock b3; b3.id = 3;
        b3.instrs.push_back(mk(ThinOp::LoadFrame, 3, 0, 0, 0, -16));
        b3.term.kind = TermKind::Return; b3.term.ret = 3;
        f.blocks = {b0, b1, b2, b3};
        auto reg = std::make_unique<EmberPassRegistry>();
        ext_opt::register_passes(*reg);
        auto gvn = reg->create("gvn");
        EmberAnalysisManager am;
        if (gvn) gvn->run(f, am);
        ck(gvn && f.blocks[3].term.ret == 3 && count_op(f, ThinOp::LoadFrame) == 3,
           "F84: GVN keeps the join load after a store in one arm");
    }

    // ─── F85: SCCP never folds a multiply-defined VReg ───
    {
        ThinFunction f;
        f.name = "sccp";
        f.frame.frame_size = 64; f.frame.next_local_off = 48; f.frame.rbx_save_offset = -8;
        ThinBlock b0; b0.id = 0;
        b0.instrs.push_back(mk(ThinOp::LoadFrame, 1, 0, 0, 0, -16));
        b0.term.kind = TermKind::Branch; b0.term.cond = 1; b0.term.target = 1; b0.term.false_target = 2;
        ThinBlock b1; b1.id = 1;
        b1.instrs.push_back(mk(ThinOp::ConstInt, 5, 0, 0, 10, -24));
        b1.term.kind = TermKind::Jmp; b1.term.target = 3;
        ThinBlock b2; b2.id = 2;
        b2.instrs.push_back(mk(ThinOp::ConstInt, 5, 0, 0, 20, -24));
        b2.term.kind = TermKind::Jmp; b2.term.target = 3;
        ThinBlock b3; b3.id = 3;
        b3.instrs.push_back(mk(ThinOp::Add, 6, 5, 0, 1, -32));
        b3.term.kind = TermKind::Return; b3.term.ret = 6;
        f.blocks = {b0, b1, b2, b3};
        auto reg = std::make_unique<EmberPassRegistry>();
        ext_opt::register_passes(*reg);
        auto sccp = reg->create("sccp");
        EmberAnalysisManager am;
        if (sccp) sccp->run(f, am);
        const ThinInstr* d = def_of(f, 6);
        ck(sccp && d && d->op == ThinOp::Add, "F85: SCCP does not fold an Add of a two-arm VReg");
    }

    // ─── F86: InstCombine never emits Move dst, v0 ───
    {
        const ThinOp ops[] = {ThinOp::Add, ThinOp::Mul, ThinOp::Or, ThinOp::And, ThinOp::Xor};
        const int64_t ident[] = {0, 1, 0, -1, 0};
        bool ok = true;
        for (int k = 0; k < 5; ++k) {
            ThinFunction f = one_block({mk(ThinOp::ConstInt, 1, 0, 0, ident[k], -16),
                                        mk(ops[k], 2, 1, 0, 40, -24)}, 2);
            run_pass(ext_opt::InstCombinePass{}, f);
            const ThinInstr* d = def_of(f, 2);
            ok &= d && !(d->op == ThinOp::Move && d->src1 == 0) &&
                  (d->op != ThinOp::ConstInt || d->imm.i == 40);
        }
        ck(ok, "F86: identity-in-src1 with an immediate folds to ConstInt imm, never Move v0");
    }

    // ─── Pair words: CopyProp / CSE / DCE keep {v, v+1} intact ───
    {
        auto slice_ty = std::make_shared<Type>();
        slice_ty->prim = Prim::I64; slice_ty->is_slice = true;
        slice_ty->elem = std::make_shared<Type>(); slice_ty->elem->prim = Prim::I64;
        auto pair = [&](ThinOp op, VReg d, VReg s1, int32_t off) {
            ThinInstr in = mk(op, d, s1, 0, 0, off);
            in.meta.type = slice_ty.get();
            return in;
        };
        // Two pair Moves redefine {v30,v31}; the len word's copy must follow
        // the second Move, never the first.
        ThinFunction f = one_block({pair(ThinOp::LoadFrame, 10, 0, -32),
                                    pair(ThinOp::LoadFrame, 20, 0, -48),
                                    pair(ThinOp::Move, 30, 10, -64),
                                    pair(ThinOp::Move, 30, 20, -64),
                                    mk(ThinOp::Add, 40, 31, 0, 0, -80)}, 40);
        f.owned_types.push_back(slice_ty);
        run_pass(ext_opt::CopyPropPass{}, f);
        const ThinInstr* add = def_of(f, 40);
        ck(add && add->src1 != 11, "pair: CopyProp never renames a len word to a stale pair copy");
        // CSE must not merge the env word of a lambda-like pair into an equal
        // scalar: {v1,v2} = {ConstInt 0, ConstInt 0}, used as a pair store.
        ThinInstr st = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -96);
        st.meta.type = slice_ty.get();
        ThinFunction g = one_block({mk(ThinOp::ConstInt, 1, 0, 0, 0, -16),
                                    mk(ThinOp::ConstInt, 2, 0, 0, 0, -24),
                                    st,
                                    mk(ThinOp::LoadFrame, 3, 0, 0, 0, -96)}, 3);
        g.owned_types.push_back(slice_ty);
        auto reg = std::make_unique<EmberPassRegistry>();
        ext_opt::register_passes(*reg);
        auto cse = reg->create("cse");
        auto dce = reg->create("dce");
        EmberAnalysisManager am;
        if (cse) cse->run(g, am);
        if (dce) dce->run(g, am);
        ck(def_of(g, 2) != nullptr, "pair: CSE/DCE keep the implicit second word of a pair operand");
    }

    // ─── F88: LSR frame accounting ───
    {
        auto low = lower_source(
            "fn main() -> i64 { let mut sum: i64 = 0; let mut i: i64 = 0;"
            " while (i < 5) { let product: i64 = i * 6; sum = sum + product; i = i + 1; }"
            " return sum; }\n");
        ck(low != nullptr, "F88: lowered the LSR workload");
        if (low) {
            ThinFunction f = low->fns["main"];
            const size_t before = count_op(f, ThinOp::LoadFrame);
            ck(-deepest_frame_offset(f) <= f.frame.next_local_off,
               "F88: lowered IR keeps every frame offset inside next_local_off");
            run_pass(ext_opt::LoopStrengthReductionPass{}, f);
            ck(count_op(f, ThinOp::LoadFrame) > before, "F88: LSR transformed the loop");
            ck(-deepest_frame_offset(f) <= f.frame.next_local_off,
               "F88: LSR's accumulator and both VReg homes lie inside next_local_off");
            ck(f.frame.next_local_off <= f.frame.frame_size, "F88: next_local_off <= frame_size");
        }
    }

    // ─── A1/A2: LSR seeds fresh VRegs above declared_max_vreg and pair words ───
    {
        const char* lsr_src =
            "fn main() -> i64 { let mut sum: i64 = 0; let mut i: i64 = 0;"
            " while (i < 5) { let product: i64 = i * 6; sum = sum + product; i = i + 1; }"
            " return sum; }\n";
        auto low = lower_source(lsr_src);
        ck(low != nullptr, "A1: lowered the LSR workload");
        if (low) {
            // A1: forward (publishes declared_max_vreg) then LSR, checked.
            ThinFunction f = low->fns["main"];
            const size_t before = count_op(f, ThinOp::LoadFrame);
            EmberPassManager pm;
            pm.add_pass(ext_opt::StoreToLoadForwardPass{});
            pm.add_pass(ext_opt::LoopStrengthReductionPass{});
            EmberAnalysisManager am;
            PassRunReport rep = pm.run_checked(f, am);
            ck(rep.stop_reason == PassStopReason::Completed,
               "A1: forward,lsr checked run completes (no VReg-out-of-range)");
            ck(count_op(f, ThinOp::LoadFrame) > before, "A1: LSR fired after forward");
            { std::string verr; ck(validate_thin_function(f, &verr), "A1: forward,lsr result validates"); }
            ck(f.declared_max_vreg >= compute_central_max_vreg(f),
               "A1: declared_max_vreg covers every referenced VReg");

            // A2: a pair producer holds the highest visible VReg vK; no fresh
            // VReg may equal vK+1 (its implicit len word).
            for (int sub = 0; sub < 2; ++sub) {
                ThinFunction g = low->fns["main"];
                static Type slice_ty = [] { Type t = type_i64(); t.is_slice = true; return t; }();
                const VReg vk = compute_central_max_vreg(g) + 4;
                ThinInstr prod = mk(sub == 0 ? ThinOp::LoadFrame : ThinOp::CallNative,
                                    vk, 0, 0, 0, -8);
                if (sub == 0) prod.meta.type = &slice_ty;
                else { prod.meta.type = nullptr; prod.ret_type = &slice_ty; }
                g.blocks[0].instrs.insert(g.blocks[0].instrs.begin(), prod);
                const size_t n_before = count_op(g, ThinOp::LoadFrame);
                run_pass(ext_opt::LoopStrengthReductionPass{}, g);
                ck(count_op(g, ThinOp::LoadFrame) > n_before + (sub == 0 ? 0 : 0),
                   sub == 0 ? "A2(i): LSR fired with a slice LoadFrame as highest VReg"
                            : "A2(ii): LSR fired with a slice-returning call as highest VReg");
                bool clash = false;
                for (const auto& b : g.blocks)
                    for (const auto& in : b.instrs)
                        if (in.dst == vk + 1) clash = true;
                ck(!clash, sub == 0 ? "A2(i): no fresh VReg equals the slice len word"
                                    : "A2(ii): no fresh VReg equals the call's len word");
            }

            // Negative: LSR does not fire (no Mul) -> everything untouched.
            auto neg = lower_source(
                "fn main() -> i64 { let mut s: i64 = 0; let mut i: i64 = 0;"
                " while (i < 5) { s = s + i; i = i + 1; } return s; }\n");
            ck(neg != nullptr, "A1: lowered the no-Mul workload");
            if (neg) {
                ThinFunction h = neg->fns["main"];
                h.declared_max_vreg = 7;
                h.ra.enabled = true;
                const ThinFunction keep = h;
                EmberPreserved pr = run_pass(ext_opt::LoopStrengthReductionPass{}, h);
                ck(h.declared_max_vreg == 7 && h.ra.enabled &&
                       h.frame.frame_size == keep.frame.frame_size &&
                       h.frame.next_local_off == keep.frame.next_local_off &&
                       count_op(h, ThinOp::LoadFrame) == count_op(keep, ThinOp::LoadFrame),
                   "A1: non-firing LSR leaves declared_max_vreg, ra and frame untouched");
                (void)pr;
            }
        }
    }

    // ─── F105: bounds-elim positive case (and the checked-run allowlist) ───
    {
        auto low = lower_source(
            "fn main() -> i64 { let mut a: i64[4] = [0, 0, 0, 0]; let mut i: i64 = 0;"
            " while (i < 4) { a[i] = i; i = i + 1; } return a[3]; }\n"
            "fn over() -> i64 { let mut a: i64[4] = [0, 0, 0, 0]; let mut i: i64 = 0;"
            " while (i < 5) { a[i] = i; i = i + 1; } return a[3]; }\n"
            "fn sum_slice(s: i64[]) -> i64 { let mut acc: i64 = 0; let mut i: i64 = 0;"
            " while (i < s.len) { acc = acc + s[i]; i = i + 1; } return acc; }\n"
            "fn for_slice(s: i64[]) -> i64 { let mut acc: i64 = 0;"
            " for (let mut i: i64 = 0; i < s.len; i++) { acc = acc + s[i]; } return acc; }\n"
            "fn mut_slice(s0: i64[], short_s: i64[]) -> i64 { let mut s: i64[] = s0; let mut acc: i64 = 0; let mut i: i64 = 0;"
            " while (i < s.len) { if (i == 1) { s = short_s; } acc = acc + s[i]; i = i + 1; } return acc; }\n"
            "fn neg_start_slice(s: i64[]) -> i64 { let mut acc: i64 = 0; let mut i: i64 = -1;"
            " while (i < s.len) { acc = acc + s[i]; i = i + 1; } return acc; }\n"
            "fn le_slice(s: i64[]) -> i64 { let mut acc: i64 = 0; let mut i: i64 = 0;"
            " while (i <= s.len) { acc = acc + s[i]; i = i + 1; } return acc; }\n"
            "fn step2_slice(s: i64[]) -> i64 { let mut acc: i64 = 0; let mut i: i64 = 0;"
            " while (i < s.len) { acc = acc + s[i]; i = i + 2; } return acc; }\n"
            "fn sub_arr_lo() -> i64 { let a: i64[5] = [1, 2, 3, 4, 5]; let mut i: i64 = 0; let mut acc: i64 = 0;"
            " while (i < 6) { let t: i64[] = a[i..]; acc = acc + t.len; i = i + 1; } return acc; }\n"
            "fn sub_arr_hi() -> i64 { let a: i64[5] = [1, 2, 3, 4, 5]; let mut i: i64 = 0; let mut acc: i64 = 0;"
            " while (i < 6) { let t: i64[] = a[..i]; acc = acc + t.len; i = i + 1; } return acc; }\n"
            "fn sub_arr_over() -> i64 { let a: i64[5] = [1, 2, 3, 4, 5]; let mut i: i64 = 0; let mut acc: i64 = 0;"
            " while (i < 7) { let t: i64[] = a[i..]; acc = acc + t.len; i = i + 1; } return acc; }\n"
            "fn sub_arr_neg() -> i64 { let a: i64[5] = [1, 2, 3, 4, 5]; let mut i: i64 = -1; let mut acc: i64 = 0;"
            " while (i < 5) { let t: i64[] = a[i..]; acc = acc + t.len; i = i + 1; } return acc; }\n"
            "fn sub_slice_lo(s: i64[]) -> i64 { let mut i: i64 = 0; let mut acc: i64 = 0;"
            " while (i < s.len) { let t: i64[] = s[i..]; acc = acc + t.len; i = i + 1; } return acc; }\n"
            "fn sub_slice_hi(s: i64[]) -> i64 { let mut i: i64 = 0; let mut acc: i64 = 0;"
            " while (i < s.len) { let t: i64[] = s[..i]; acc = acc + t.len; i = i + 1; } return acc; }\n"
            "fn sub_slice_full(s: i64[]) -> i64 { let mut i: i64 = 0; let mut acc: i64 = 0;"
            " while (i < s.len) { let t: i64[] = s[i..s.len]; acc = acc + t.len; i = i + 1; } return acc; }\n"
            "fn sub_slice_self(s: i64[]) -> i64 { let mut i: i64 = 0; let mut acc: i64 = 0;"
            " while (i < s.len) { let t: i64[] = s[i..i]; acc = acc + t.len; i = i + 1; } return acc; }\n"
            "fn sub_slice_mut(s0: i64[], short_s: i64[]) -> i64 { let mut s: i64[] = s0; let mut i: i64 = 0; let mut acc: i64 = 0;"
            " while (i < s.len) { if (i == 1) { s = short_s; } let t: i64[] = s[i..]; acc = acc + t.len; i = i + 1; } return acc; }\n"
            "fn sub_slice_le(s: i64[]) -> i64 { let mut i: i64 = 0; let mut acc: i64 = 0;"
            " while (i <= s.len) { let t: i64[] = s[i..]; acc = acc + t.len; i = i + 1; } return acc; }\n"
            "fn sub_slice_neg(s: i64[]) -> i64 { let mut i: i64 = -1; let mut acc: i64 = 0;"
            " while (i < s.len) { let t: i64[] = s[i..]; acc = acc + t.len; i = i + 1; } return acc; }\n"
            "fn sub_slice_step2(s: i64[]) -> i64 { let mut i: i64 = 0; let mut acc: i64 = 0;"
            " while (i < s.len) { let t: i64[] = s[i..]; acc = acc + t.len; i = i + 2; } return acc; }\n"
            "fn sub_slice_dyn_hi(s: i64[], hi: i64) -> i64 { let mut i: i64 = 0; let mut acc: i64 = 0;"
            " while (i < s.len) { let t: i64[] = s[i..hi]; acc = acc + t.len; i = i + 1; } return acc; }\n");
        ck(low != nullptr, "F105: lowered the bounds-elim workloads");
        if (low) {
            auto reg = std::make_unique<EmberPassRegistry>();
            ext_opt::register_passes(*reg);
            for (const char* fn : {"main", "over", "sum_slice", "for_slice", "mut_slice",
                                   "neg_start_slice", "le_slice", "step2_slice",
                                   "sub_arr_lo", "sub_arr_hi", "sub_arr_over", "sub_arr_neg",
                                   "sub_slice_lo", "sub_slice_hi", "sub_slice_full", "sub_slice_self",
                                   "sub_slice_mut", "sub_slice_le", "sub_slice_neg",
                                   "sub_slice_step2", "sub_slice_dyn_hi"}) {
                ThinFunction f = low->fns[fn];
                const size_t before = count_op(f, ThinOp::BoundsCheck);
                EmberPassManager pm;
                pm.add_pass_concept(reg->create("bounds-elim"));
                EmberAnalysisManager am;
                PassRunReport rep = pm.run_checked(f, am);
                const size_t after = count_op(f, ThinOp::BoundsCheck);
                const std::string name(fn);
                if (name == "main") {
                    ck(before > 0 && after < before && rep.stop_reason == PassStopReason::Completed,
                       "F105: bounds-elim removes the canonical loop's BoundsCheck under checked execution");
                } else if (name == "sum_slice" || name == "for_slice" ||
                           name == "sub_arr_lo" || name == "sub_arr_hi" ||
                           name == "sub_slice_lo" || name == "sub_slice_hi" ||
                           name == "sub_slice_full" || name == "sub_slice_self") {
                    ck(before > 0 && after == 0 && rep.stop_reason == PassStopReason::Completed,
                       ("F105: bounds-elim removes proven BoundsCheck in " + name +
                        " (before=" + std::to_string(before) + " after=" + std::to_string(after) + ")").c_str());
                } else {
                    ck(before > 0 && after == before && rep.stop_reason == PassStopReason::Completed,
                       ("F105: bounds-elim keeps unsafe BoundsCheck in " + name +
                        " (before=" + std::to_string(before) + " after=" + std::to_string(after) + ")").c_str());
                }
            }
        }
        // Straight-line sub-slice range_check == 1 folding (positive & negative controls).
        auto mk_rc = [](VReg idx, VReg lim_vreg, int64_t lim_imm) {
            ThinInstr bc = mk(ThinOp::BoundsCheck, 0, idx, lim_vreg, 0);
            bc.imm.i = lim_imm;
            bc.meta.range_check = 1;
            bc.meta.trap_reason = uint8_t(TrapReason::BoundsCheck);
            return bc;
        };
        auto run_be = [](ThinFunction f) {
            auto reg = std::make_unique<EmberPassRegistry>();
            ext_opt::register_passes(*reg);
            EmberPassManager pm;
            pm.add_pass_concept(reg->create("bounds-elim"));
            EmberAnalysisManager am;
            PassRunReport rep = pm.run_checked(f, am);
            return std::make_pair(rep.stop_reason == PassStopReason::Completed,
                                  count_op(f, ThinOp::BoundsCheck));
        };
        {
            ThinInstr c1 = mk(ThinOp::ConstInt, 1, 0, 0, 2, -16); c1.imm.i = 1;
            auto [ok, left] = run_be(one_block({c1, mk_rc(1, 0, 4)}, 1));
            ck(ok && left == 0, "bounds-elim removes straight-line range_check 0 <= 1 < 4");
        }
        {
            ThinInstr c3 = mk(ThinOp::ConstInt, 1, 0, 0, 2, -16); c3.imm.i = 3;
            ThinInstr ad = mk(ThinOp::Add, 2, 1, 0, 40, -24); ad.imm.i = 1; ad.meta.width = 8;
            auto [ok, left] = run_be(one_block({c3, ad, mk_rc(1, 2, 0)}, 1));
            ck(ok && left == 0, "bounds-elim removes straight-line range_check 0 <= 3 < (3+1)");
        }
        {
            ThinInstr cn = mk(ThinOp::ConstInt, 1, 0, 0, 2, -16); cn.imm.i = -1;
            auto [ok, left] = run_be(one_block({cn, mk_rc(1, 0, 4)}, 1));
            ck(ok && left == 1, "bounds-elim keeps straight-line range_check for negative index");
        }
        {
            ThinInstr c4 = mk(ThinOp::ConstInt, 1, 0, 0, 2, -16); c4.imm.i = 4;
            auto [ok, left] = run_be(one_block({c4, mk_rc(1, 0, 4)}, 1));
            ck(ok && left == 1, "bounds-elim keeps straight-line range_check when index == limit");
        }
        {
            ThinInstr c0 = mk(ThinOp::ConstInt, 1, 0, 0, 2, -16); c0.imm.i = 0;
            ThinInstr cm = mk(ThinOp::ConstInt, 2, 0, 0, 2, -24); cm.imm.i = INT64_MAX;
            ThinInstr ad = mk(ThinOp::Add, 3, 2, 0, 40, -32); ad.imm.i = 1; ad.meta.width = 8;
            auto [ok, left] = run_be(one_block({c0, cm, ad, mk_rc(1, 3, 0)}, 1));
            ck(ok && left == 1, "bounds-elim keeps straight-line range_check on INT64_MAX + 1 overflow");
        }
        {
            ThinInstr c0 = mk(ThinOp::ConstInt, 1, 0, 0, 2, -16); c0.imm.i = 0;
            auto [ok, left] = run_be(one_block({c0, mk_rc(1, 0, 0)}, 1));
            ck(ok && left == 1, "bounds-elim keeps straight-line range_check when limit == 0");
        }
    }

    // ─── F143: checked execution rejects semantic regressions ───
    {
        auto expect_reject = [](auto pass, ThinFunction f, const char* msg) {
            ThinFunction original = f;
            EmberPassManager pm;
            pm.add_pass(pass);
            EmberAnalysisManager am;
            PassRunReport rep = pm.run_checked(f, am);
            const bool rolled_back = f.blocks.size() == original.blocks.size() &&
                count_op(f, ThinOp::BoundsCheck) == count_op(original, ThinOp::BoundsCheck) &&
                count_op(f, ThinOp::Move) == count_op(original, ThinOp::Move);
            ck(rep.stop_reason == PassStopReason::ValidationFailure && rolled_back, msg);
            if (rep.stop_reason != PassStopReason::ValidationFailure)
                std::printf("       (stop_reason=%d error=%s)\n", int(rep.stop_reason), rep.error.c_str());
        };
        expect_reject(DropOperand{},
                      one_block({mk(ThinOp::ConstInt, 1, 0, 0, 2, -16),
                                 mk(ThinOp::Add, 2, 1, 0, 40, -24)}, 2),
                      "F143: a pass producing `Move dst, v0` is rejected and rolled back");
        ThinInstr bc = mk(ThinOp::BoundsCheck, 0, 1, 0, 4);
        expect_reject(DropBoundsCheck{},
                      one_block({mk(ThinOp::ConstInt, 1, 0, 0, 2, -16), bc,
                                 mk(ThinOp::ConstInt, 2, 0, 0, 2, -24)}, 2),
                      "F143: a pass deleting a BoundsCheck is rejected and rolled back");
        expect_reject(SplitAddress{},
                      one_block({mk(ThinOp::ConstInt, 1, 0, 0, 1, -16),
                                 mk(ThinOp::IndexAddr, 2, 0, 1, 0, -48),
                                 mk(ThinOp::LoadFrame, 3, 2, 0, 0, -56)}, 3),
                      "F143: a register-only VReg used across blocks is rejected");
        // A pass that keeps everything valid still completes.
        {
            ThinFunction f = one_block({mk(ThinOp::ConstInt, 1, 0, 0, 2, -16),
                                        mk(ThinOp::Add, 2, 1, 0, 40, -24)}, 2);
            EmberPassManager pm;
            pm.add_pass(ext_opt::ConstPropPass{});
            EmberAnalysisManager am;
            PassRunReport rep = pm.run_checked(f, am);
            ck(rep.stop_reason == PassStopReason::Completed,
               "F143: a value-preserving pass still completes under checked execution");
        }
    }

    // ─── F144: effect model for frame-address producers ───
    {
        ThinInstr ia = mk(ThinOp::IndexAddr, 2, 0, 1, 0, -48);
        auto d = classify_thin_effects(ia);
        ck(!d.flags.has(ThinEffectFlag::ImplicitSpillWrite) && d.writes.empty(),
           "F144: IndexAddr frame base is not an implicit spill write");
        ck(d.flags.has(ThinEffectFlag::ReadsFrame) && !d.reads.empty() &&
               d.reads[0].space == MemorySpace::Frame && d.reads[0].begin == -48 &&
               d.reads[0].size == 48,
           "F144: IndexAddr frame base publishes [base, 0) as a frame read");
        ThinInstr ms = mk(ThinOp::MakeSlice, 4, 0, 0, 0, -64);
        auto dm = classify_thin_effects(ms);
        ck(dm.flags.has(ThinEffectFlag::ReadsFrame) && dm.writes.empty(),
           "F144: MakeSlice frame backing is a frame read, not a write");
        ThinInstr gia = mk(ThinOp::IndexAddr, 2, 0, 1, 0, 0);
        gia.meta.base_kind = AbsFixup::GlobalsBase;
        ck(!classify_thin_effects(gia).flags.has(ThinEffectFlag::ReadsFrame),
           "F144: a global IndexAddr does not read the frame");
    }

    // ─── ssa: never extends a value past a write of its producer home ───
    {
        // v1 homed at the GC-rooted -24; the lowering-style clear writes -24
        // after the copy to -16. Promoting -16 would rename the load to v1,
        // which reads the cleared home.
        ThinInstr c = mk(ThinOp::ConstInt, 1, 0, 0, 7, -24);
        ThinInstr st = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -16);
        ThinInstr z = mk(ThinOp::ConstInt, 2, 0, 0, 0, 0);
        ThinInstr clr = mk(ThinOp::StoreFrame, 0, 2, 0, 0, -24);
        ThinInstr ld = mk(ThinOp::LoadFrame, 3, 0, 0, 0, -16);
        ThinFunction f = one_block({c, st, z, clr, ld}, 3);
        f.frame.gc_ptr_frame_offs = {-24};
        run_pass(ext_opt::SSAPromotePass{}, f);
        bool reads_v1 = f.blocks[0].term.ret == 1;
        for (const auto& in : f.blocks[0].instrs)
            if (in.op != ThinOp::ConstInt && (in.src1 == 1 || in.src2 == 1) &&
                in.op != ThinOp::StoreFrame)
                reads_v1 = true;
        ck(!reads_v1 && count_op(f, ThinOp::LoadFrame) == 1,
           "ssa: a copy of a value whose GC-rooted home is cleared later is not promoted");
    }

    {
        // A struct-returning call writes its hidden destination from the sret
        // base upward (the effects table records only 8 bytes at the base). A
        // value homed at base+8 is therefore written; its copy must not be
        // promoted either.
        Type sty;
        sty.struct_name = "S";
        ThinInstr c = mk(ThinOp::ConstInt, 1, 0, 0, 7, -56);
        ThinInstr st = mk(ThinOp::StoreFrame, 0, 1, 0, 0, -152);
        ThinInstr call = mk(ThinOp::CallScript, 0, 0, 0, 0, 0);
        call.ret_type = &sty;
        call.args = {0};
        call.arg_frame_offs = {-64};
        ThinInstr ld = mk(ThinOp::LoadFrame, 3, 0, 0, 0, -152);
        ThinFunction f = one_block({c, st, call, ld}, 3);
        run_pass(ext_opt::SSAPromotePass{}, f);
        ck(count_op(f, ThinOp::LoadFrame) == 1,
           "ssa: a copy of a value homed inside a struct-return destination is not promoted");
    }

    // ─── Producer-Home Rule: cse / gvn never rename a use to a value whose
    // GC-rooted home is cleared between the duplicate and the use ───
    {
        Lowered none;
        for (int which = 0; which < 4; ++which) {
            // which 0/1: the duplicate comes BEFORE the clear (cse merges it
            // at once); 2/3: AFTER it (gvn has no producer-home check).
            const bool after = which >= 2;
            const bool use_gvn = (which & 1) != 0;
            std::vector<ThinInstr> ins = {
                mk(ThinOp::ConstInt, 1, 0, 0, 5, -16),
                mk(ThinOp::Add, 2, 1, 0, 3, -24)};
            ThinInstr dup = mk(ThinOp::Add, 9, 1, 0, 3, -32);
            ThinInstr use3 = mk(ThinOp::Add, 3, 2, 0, 1, -40);
            ThinInstr zero = mk(ThinOp::ConstInt, 5, 0, 0, 0, -56);
            ThinInstr clr = mk(ThinOp::StoreFrame, 0, 5, 0, 0, -24);
            ThinInstr fin = mk(ThinOp::Add, 4, 9, 3, 0, -48);
            if (!after) ins.push_back(dup);
            ins.push_back(use3); ins.push_back(zero); ins.push_back(clr);
            if (after) ins.push_back(dup);
            ins.push_back(fin);
            ThinFunction f = one_block(ins, 4);
            f.frame.gc_ptr_frame_offs = {-24};
            f.ret_type = &type_i64();
            bool t0 = false, t1 = false;
            const int64_t before = interp_run(f, none, {}, &t0);
            if (use_gvn) run_pass(ext_opt::GVNPass{}, f);
            else         run_pass(ext_opt::CSEPass{}, f);
            const int64_t got = interp_run(f, none, {}, &t1);
            static const char* names[4] = {
                "home rule: cse keeps a value whose home is cleared before a renamed use (dup before clear)",
                "home rule: gvn keeps a value whose home is cleared before a renamed use (dup before clear)",
                "home rule: cse keeps a value whose home is cleared before a renamed use (dup after clear)",
                "home rule: gvn keeps a value whose home is cleared before a renamed use (dup after clear)"};
            std::printf("  home rule %d: before=%lld (trap %d) after=%lld (trap %d)\n", which, (long long)before, int(t0), (long long)got, int(t1));
            ck(!t0 && !t1 && before == 17 && got == before, names[which]);
        }
    }

    // The same rule at a join: the value is defined in the entry block, one arm clears its home, the duplicate is
    // computed in the join. The walk of the dominator tree never sees the arm's clear.
    {
        Lowered none;
        auto build = [&](bool take_clearing_arm) {
            ThinFunction f;
            f.name = "diamond";
            f.frame.frame_size = 256; f.frame.rbx_save_offset = -8;
            f.frame.next_local_off = 200; f.frame.arg_temps_base = -200;
            f.ret_type = &type_i64();
            f.frame.gc_ptr_frame_offs = {-24};
            ThinBlock b0; b0.id = 0;
            b0.instrs = {mk(ThinOp::ConstInt, 1, 0, 0, 5, -16), mk(ThinOp::Add, 2, 1, 0, 3, -24),
                         mk(ThinOp::ConstInt, 6, 0, 0, take_clearing_arm ? 1 : 0, -64)};
            b0.term.kind = TermKind::Branch; b0.term.cond = 6; b0.term.target = 1; b0.term.false_target = 2;
            ThinBlock b1; b1.id = 1;
            b1.instrs = {mk(ThinOp::ConstInt, 5, 0, 0, 0, -56), mk(ThinOp::StoreFrame, 0, 5, 0, 0, -24)};
            b1.term.kind = TermKind::Jmp; b1.term.target = 3;
            ThinBlock b2; b2.id = 2;
            b2.term.kind = TermKind::Jmp; b2.term.target = 3;
            ThinBlock b3; b3.id = 3;
            b3.instrs = {mk(ThinOp::Add, 9, 1, 0, 3, -32), mk(ThinOp::Add, 4, 9, 1, 0, -48)};
            b3.term.kind = TermKind::Return; b3.term.ret = 4;
            f.blocks = {b0, b1, b2, b3};
            return f;
        };
        for (int arm = 0; arm < 2; ++arm) {
            ThinFunction f = build(arm == 1);
            bool t0 = false, t1 = false;
            const int64_t before = interp_run(f, none, {}, &t0);
            run_pass(ext_opt::GVNPass{}, f);
            const int64_t got = interp_run(f, none, {}, &t1);
            std::printf("  diamond arm=%d: before=%lld after=%lld\n", arm, (long long)before, (long long)got);
            ck(!t0 && !t1 && before == 13 && got == 13,
               arm ? "home rule: gvn keeps a value whose home an arm clears (join use, clearing arm taken)"
                   : "home rule: gvn at a join (clearing arm not taken)");
        }
    }

    run_repair_pass_checks();
    run_round2_checks();
    run_round3_checks();
    run_round3_repair_checks();
    run_round3b_checks();
    run_lsr_mod_checks();
    run_lsr_mod_source_checks();
    run_int_overflow_guard_checks();
    run_ssa_gc_root_home_checks();
    run_forward_pair_split_checks();
    run_gc_roothome_cfg_checks();

    std::printf("\n%s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}
