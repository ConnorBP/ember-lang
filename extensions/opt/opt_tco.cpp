// opt_tco.cpp — Stage 2/3 T1: Self-Recursive Tail-Call Optimization (`tco`).
//
// Transforms direct self-recursive tail calls (`CallScript` with
// `meta.slot == f.slot`, immediately followed by a `Return` of the call's
// result, with no pending defer cleanups or exception handlers) into an
// in-place parameter update + unconditional `Jmp` to a loop header right
// after function entry.
//
// Why this complements `tailcall`:
//   - `tailcall` sets a non-serialized JIT-only `is_tail_call` hint consumed
//     only by `emit_x64` (it does not help `emit_arm64`, `thin_interp` / WASM,
//     or `.em` round-trips, and is limited to <= 4 register args).
//   - `tco` performs a pure, architecture-neutral, serializable ThinIR CFG
//     transformation: self-tail recursion becomes an explicit O(1)-stack loop
//     that works identically on x86-64, ARM64, `thin_interp`, and across `.em`
//     serialization, with any arity of plain scalar/float/bool parameters.
//   - Keeping `BudgetCheck` in the loop header preserves sandbox instruction-
//     budget enforcement on every iteration (so infinite tail recursion still
//     traps on budget exhaustion rather than hanging), while removing the
//     self-call's immediately preceding `DepthCheck` (since no stack frame is
//     pushed) prevents false `StackOverflow` traps on deep tail recursion.
//
// Safety gates (conservative, value-preserving):
//   - Function must have a valid `f.slot >= 0` and non-empty blocks.
//   - No exception-handling ops (`TryCatch`, `CatchCleanup`, `CatchEntry`,
//     `Throw`) anywhere in the function.
//   - No hidden struct return pointer (`!f.frame.returns_struct_by_ptr`), and
//     return type must be void or scalar (int/bool/float, not slice/lambda/
//     struct/array).
//   - Every declared parameter in `f.frame.params` must be a single-word
//     scalar/float/bool param (`ty != nullptr`, `nwords == 1`, non-aggregate,
//     non-pair, valid negative `off`) whose frame address is NEVER taken
//     (no `FieldAddr`/`IndexAddr`/`MakeSlice` covering the param slot, no
//     `CopyBytes` referencing it, no `StoreAddr` in the function, no GC root
//     in `gc_ptr_frame_offs` on a param slot).
//   - Each transformed call site must be the final instruction of a block
//     whose terminator is `TermKind::Return`:
//       * `in.op == ThinOp::CallScript && in.meta.slot == f.slot`
//       * If non-void return: `in.dst != 0 && in.dst == blk.term.ret`
//       * If void return: `blk.term.ret == 0` (and `in.dst == 0` or unused)
//       * `in.args.size() == f.frame.params.size()` and every `arg != 0` with
//         `arg_frame_offs[i] == -1`.
//       * No intervening instructions between the call and `Return` (which
//         also guarantees no pending `defer` cleanup runs after the call —
//         `thin_lower` emits defer cleanups *before* `Return`, so a function
//         with an active defer has defer-check/branch blocks between the call
//         and `Return`).
//
// Parallel argument evaluation:
//   To avoid clobbering parameter `i` before parameter `j` reads it (e.g.
//   `gcd(b, a % b)` where `arg[0]` is a `LoadFrame` whose home is `b`'s slot
//   or where `arg[k]` aliases a param slot via a `LoadFrame`), we first copy
//   every call argument into a fresh dedicated temporary VReg + spill slot
//   (`Move tmp_i, arg_i`), then store each `tmp_i` into `param_i.off`.
//   Because every `tmp_i` has its own fresh frame slot distinct from every
//   param slot, the stores can never clobber an unread argument. Subsequent
//   passes (`forward`, `copyprop`, `dce`, `ssa`, `regalloc`) fold away any
//   redundant temporaries.

#include "ext_opt.hpp"
#include "../src/thin_effects.hpp"
#include "../src/thin_ir_mutation.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace ember::ext_opt {

namespace {

bool is_tco_scalar_type(const Type* t) {
    if (!t) return false;
    if (t->is_slice || t->is_lambda) return false;
    if (!t->struct_name.empty()) return false;
    if (t->array_len > 0) return false;
    if (t->is_fn_handle) return false;
    return t->is_int() || t->is_bool() || t->is_float();
}

int32_t tco_type_width(const Type* t) {
    if (!t) return 8;
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
    case Prim::I16: case Prim::U16: return 2;
    case Prim::I32: case Prim::U32: case Prim::F32: return 4;
    default: return 8;
    }
}

bool fn_has_exception_op(const ThinFunction& f) {
    for (const auto& blk : f.blocks) {
        for (const auto& in : blk.instrs) {
            switch (in.op) {
            case ThinOp::TryCatch:
            case ThinOp::CatchCleanup:
            case ThinOp::CatchEntry:
            case ThinOp::Throw:
                return true;
            default:
                break;
            }
        }
    }
    return false;
}

// Conservative check: could any instruction in `f` take the address of or
// indirectly alias a parameter slot?
bool param_slots_may_escape(const ThinFunction& f) {
    for (const auto& p : f.frame.params) {
        for (int32_t gc_off : f.frame.gc_ptr_frame_offs) {
            if (gc_off >= p.off && gc_off < p.off + 8) return true;
        }
    }
    for (const auto& blk : f.blocks) {
        for (const auto& in : blk.instrs) {
            if (in.op == ThinOp::StoreAddr) return true;
            if (in.op == ThinOp::StoreFrame && in.src2 != 0) return true;
            // Address-taking ops cover [base, 0). Reject if any param slot
            // ends above base (conservative match with frame_address_taken).
            int64_t base = 0;
            bool takes_addr = false;
            if (in.op == ThinOp::IndexAddr && in.src1 == 0 &&
                in.meta.base_kind != AbsFixup::GlobalsBase) {
                base = in.meta.frame_off;
                takes_addr = true;
            } else if (in.op == ThinOp::MakeSlice &&
                       in.meta.base_kind != AbsFixup::GlobalsBase) {
                base = in.meta.frame_off;
                takes_addr = true;
            } else if (in.op == ThinOp::FieldAddr) {
                base = int64_t(in.meta.frame_off) + int64_t(in.meta.field_off);
                takes_addr = true;
            }
            if (takes_addr) {
                for (const auto& p : f.frame.params) {
                    if (int64_t(p.off) + 8 > base) return true;
                }
            }
            if (in.op == ThinOp::CopyBytes && in.meta.len > 0) {
                for (const auto& p : f.frame.params) {
                    if (int64_t(p.off) < int64_t(in.meta.field_off) + in.meta.len &&
                        int64_t(in.meta.field_off) < int64_t(p.off) + 8)
                        return true;
                    if (in.dst == 0 &&
                        int64_t(p.off) < int64_t(in.meta.frame_off) + in.meta.len &&
                        int64_t(in.meta.frame_off) < int64_t(p.off) + 8)
                        return true;
                }
            }
        }
    }
    return false;
}

bool is_eligible_self_tail_call(const ThinFunction& f, const ThinBlock& blk) {
    if (blk.term.kind != TermKind::Return) return false;
    if (blk.instrs.empty()) return false;
    const ThinInstr& last = blk.instrs.back();
    if (last.op != ThinOp::CallScript) return false;
    if (last.meta.slot != f.slot) return false;

    const bool fn_is_void = (!f.ret_type || f.ret_type->is_void());
    if (fn_is_void) {
        if (blk.term.ret != 0) return false;
        if (last.ret_type && !last.ret_type->is_void()) return false;
    } else {
        if (last.dst == 0 || last.dst != blk.term.ret) return false;
        if (!is_tco_scalar_type(last.ret_type)) return false;
        // Exact register class & float width match with function return type.
        const bool call_f = last.ret_type->is_float();
        const bool fn_f = f.ret_type->is_float();
        if (call_f != fn_f) return false;
        if (call_f && (last.ret_type->prim != f.ret_type->prim)) return false;
    }

    if (last.args.size() != f.frame.params.size()) return false;
    if (!last.arg_frame_offs.empty() && last.arg_frame_offs.size() != last.args.size())
        return false;
    if (!last.arg_types.empty() && last.arg_types.size() != last.args.size())
        return false;

    for (size_t i = 0; i < last.args.size(); ++i) {
        if (last.args[i] == 0) return false;
        if (i < last.arg_frame_offs.size() && last.arg_frame_offs[i] != -1)
            return false;
        const Type* pty = f.frame.params[i].ty;
        const Type* aty = (i < last.arg_types.size()) ? last.arg_types[i] : pty;
        if (!is_tco_scalar_type(aty)) return false;
        if (aty->is_float() != pty->is_float()) return false;
        if (aty->is_float() && aty->prim != pty->prim) return false;
    }
    return true;
}

} // namespace

EmberPreserved TailCallOptPass::run(ThinFunction& f, EmberAnalysisManager&) {
    if (f.blocks.empty() || f.slot < 0) return EmberPreserved::all();
    if (f.frame.returns_struct_by_ptr) return EmberPreserved::all();
    if (f.ret_type && !f.ret_type->is_void() && !is_tco_scalar_type(f.ret_type))
        return EmberPreserved::all();
    if (fn_has_exception_op(f)) return EmberPreserved::all();

    // Every parameter must be a single-word plain scalar/float/bool local with
    // a valid negative frame offset and no address escape.
    for (const auto& p : f.frame.params) {
        if (!p.ty || p.nwords != 1 || p.off >= 0) return EmberPreserved::all();
        if (!is_tco_scalar_type(p.ty)) return EmberPreserved::all();
    }
    if (param_slots_may_escape(f)) return EmberPreserved::all();

    // Locate eligible self-tail-call blocks.
    std::vector<size_t> tail_blocks;
    for (size_t bi = 0; bi < f.blocks.size(); ++bi) {
        if (is_eligible_self_tail_call(f, f.blocks[bi])) {
            tail_blocks.push_back(bi);
        }
    }
    if (tail_blocks.empty()) return EmberPreserved::all();

    // Use ThinIRMutation so block splitting, fresh temp VRegs/slots, frame
    // growth, declared_max_vreg, block-ID canonicalization, and rollback are
    // all transactional and verified against frame ceilings.
    PassGrowthLimits limits;
    limits.max_sites = static_cast<uint32_t>(tail_blocks.size()) + 4;
    ThinIRMutation mut(f, limits);

    // Split blocks[0] at index 0 to create a dedicated loop header block
    // (`loop_header_id`) that holds all of the original entry block's
    // instructions (including any entry `BudgetCheck`, so each tail-recursive
    // iteration continues to pay instruction budget!). Keeping blocks[0] as an
    // empty preheader jumping to `loop_header_id` guarantees that:
    //   1. `blocks[0]` has 0 predecessors (clean entry block invariant for
    //      dominator / SSA / LICM analyses).
    //   2. Any original `Jmp`/`Branch` targeting block 0 (none in lowered IR,
    //      but possible in hand-built IR) stays valid; we only jump tail sites
    //      to `loop_header_id`.
    auto split_res = mut.split_block(f.blocks[0].id, 0);
    if (!split_res.ok()) return EmberPreserved::all();
    const uint32_t loop_header_id = split_res.get();

    // Because split_block inserted the new block right after blocks[0], every
    // tail_block index shifted by +1 (including block 0 itself, whose
    // instructions moved into blocks[1] = loop_header_id!).
    bool any_transformed = false;
    for (size_t orig_bi : tail_blocks) {
        const size_t bi = orig_bi + 1;
        if (bi >= f.blocks.size()) continue;
        ThinBlock& blk = f.blocks[bi];
        if (!is_eligible_self_tail_call(f, blk)) continue;

        const ThinInstr call_copy = blk.instrs.back();
        const size_t nparams = f.frame.params.size();

        // Allocate fresh temporary VRegs + dedicated spill slots so parallel
        // arg copies can never clobber an unread parameter slot.
        std::vector<ScalarAlloc> temps;
        temps.reserve(nparams);
        bool alloc_ok = true;
        for (size_t i = 0; i < nparams; ++i) {
            const Type* pty = f.frame.params[i].ty;
            auto a = mut.allocate_scalar(pty, tco_type_width(pty));
            if (!a.ok()) { alloc_ok = false; break; }
            temps.push_back(a.get());
        }
        if (!alloc_ok) {
            // Abandon entire mutation cleanly (destructor restores snapshot).
            return EmberPreserved::all();
        }

        // Remove the CallScript (and any immediately preceding DepthCheck,
        // which was emitted solely to guard this call's stack push).
        blk.instrs.pop_back();
        if (!blk.instrs.empty() && blk.instrs.back().op == ThinOp::DepthCheck) {
            blk.instrs.pop_back();
        }

        // Phase 1: copy all call argument VRegs into fresh independent temps.
        for (size_t i = 0; i < nparams; ++i) {
            const Type* pty = f.frame.params[i].ty;
            ThinInstr mv;
            mv.op = ThinOp::Move;
            mv.dst = temps[i].vreg;
            mv.src1 = call_copy.args[i];
            mv.meta.frame_off = temps[i].frame_off;
            mv.meta.type = pty;
            mv.meta.width = tco_type_width(pty);
            if (pty->is_float()) mv.meta.is_f32 = (pty->prim == Prim::F32) ? 1 : 0;
            mv.loc = call_copy.loc;
            blk.instrs.push_back(std::move(mv));
        }

        // Phase 2: store each temp into its corresponding parameter frame slot.
        for (size_t i = 0; i < nparams; ++i) {
            const auto& param = f.frame.params[i];
            const Type* pty = param.ty;
            ThinInstr st;
            st.op = ThinOp::StoreFrame;
            st.dst = 0;
            st.src1 = temps[i].vreg;
            st.src2 = 0;
            st.meta.frame_off = param.off;
            st.meta.type = pty;
            st.meta.width = tco_type_width(pty);
            if (pty->is_float()) st.meta.is_f32 = (pty->prim == Prim::F32) ? 1 : 0;
            st.loc = call_copy.loc;
            blk.instrs.push_back(std::move(st));
        }

        if (nparams > 0) {
            auto rec = mut.record_added_instructions(uint32_t(nparams * 2));
            if (!rec.ok()) return EmberPreserved::all();
        }

        // Redirect terminator from Return to Jmp -> loop_header_id.
        blk.term = ThinTerm{};
        blk.term.kind = TermKind::Jmp;
        blk.term.target = loop_header_id;
        any_transformed = true;
    }

    if (!any_transformed) return EmberPreserved::all();

    auto canon = mut.canonicalize_block_ids();
    if (!canon.ok()) return EmberPreserved::all();

    auto committed = mut.commit();
    if (!committed.ok()) return EmberPreserved::all();

    return EmberPreserved::none();
}

} // namespace ember::ext_opt
