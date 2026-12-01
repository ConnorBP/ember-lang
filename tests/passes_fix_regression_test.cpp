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

#include "../src/ember_pass.hpp"
#include "../src/ember_pass_registry.hpp"
#include "../src/pipeline_profile.hpp"     // make_profile_options
#include "../src/thin_ir.hpp"
#include "../src/thin_ir_mutation.hpp"
#include "../src/thin_effects.hpp"
#include "../src/thin_lower.hpp"
#include "../src/thin_interp.hpp"     // interpret_thin_i64_safe (R2 / R5 value checks)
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
#include <memory>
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
                                      const uint8_t* guard_allowlist = nullptr) {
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
        };
        auto reg = std::make_unique<EmberPassRegistry>();
        ext_opt::register_passes(*reg);
        ext_obf::register_passes(*reg, make_profile_options(7, kProfileBalancedDensityPpm,
                                                            PassGrowthLimits{}, "balanced"));
        const char* specs[] = {
            "constprop,simplifycfg", "sccp,simplifycfg", "branch_folding,simplifycfg",
            "cse,gvn,simplifycfg", "forward,copyprop,simplifycfg", kProfileBalancedRecipe};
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

    // ─── F105: bounds-elim positive case (and the checked-run allowlist) ───
    {
        auto low = lower_source(
            "fn main() -> i64 { let mut a: i64[4] = [0, 0, 0, 0]; let mut i: i64 = 0;"
            " while (i < 4) { a[i] = i; i = i + 1; } return a[3]; }\n"
            "fn over() -> i64 { let mut a: i64[4] = [0, 0, 0, 0]; let mut i: i64 = 0;"
            " while (i < 5) { a[i] = i; i = i + 1; } return a[3]; }\n");
        ck(low != nullptr, "F105: lowered the bounds-elim workloads");
        if (low) {
            auto reg = std::make_unique<EmberPassRegistry>();
            ext_opt::register_passes(*reg);
            for (const char* fn : {"main", "over"}) {
                ThinFunction f = low->fns[fn];
                const size_t before = count_op(f, ThinOp::BoundsCheck);
                EmberPassManager pm;
                pm.add_pass_concept(reg->create("bounds-elim"));
                EmberAnalysisManager am;
                PassRunReport rep = pm.run_checked(f, am);
                const size_t after = count_op(f, ThinOp::BoundsCheck);
                if (std::string(fn) == "main") {
                    ck(before > 0 && after < before && rep.stop_reason == PassStopReason::Completed,
                       "F105: bounds-elim removes the canonical loop's BoundsCheck under checked execution");
                } else {
                    ck(before > 0 && after == before,
                       "F105: bounds-elim keeps the BoundsCheck when the bound exceeds the length");
                }
            }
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

    run_repair_pass_checks();
    run_round2_checks();

    std::printf("\n%s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}
