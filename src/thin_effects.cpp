// thin_effects.cpp — implementation of the public exhaustive effect model.
// See thin_effects.hpp for the design + the classification contract.

#include "thin_effects.hpp"
#include "context.hpp"

#include <algorithm>
#include <iterator>
#include <limits>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

namespace ember {

namespace {

// Is `ty` a two-word pair type (slice or lambda)? Both occupy 16 bytes and
// use the {ptr, len} / {fn_slot, env_ptr} two-vreg ABI.
bool is_pair_type(const Type* ty) {
    return ty && (ty->is_slice || ty->is_lambda);
}

// The byte span of a producing op's dst spill at [rbp + frame_off], derived
// from the exact emit behavior in src/thin_emit.cpp (mirrors dst_spill_span in
// thin_ir_ser.cpp). Slice/lambda = 16, F32 = 4, F64 = 8, int/bool = 8.
int64_t producer_spill_span(const Type* ty, uint8_t is_f32) {
    if (is_pair_type(ty)) return 16;
    if (ty && ty->is_float()) return (is_f32 != 0) ? 4 : 8;
    return 8;
}

EffectFlags flag(ThinEffectFlag f) { return EffectFlags{f}; }

ByteInterval frame_iv(int64_t begin, uint64_t size) {
    ByteInterval iv; iv.space = MemorySpace::Frame; iv.begin = begin; iv.size = size; return iv;
}
ByteInterval global_iv(int64_t begin, uint64_t size) {
    ByteInterval iv; iv.space = MemorySpace::Global; iv.begin = begin; iv.size = size; return iv;
}
ByteInterval rodata_iv(int64_t begin, uint64_t size) {
    ByteInterval iv; iv.space = MemorySpace::Rodata; iv.begin = begin; iv.size = size; return iv;
}
ByteInterval unknown_iv() {
    ByteInterval iv; iv.space = MemorySpace::Unknown; iv.unknown = true; return iv;
}

} // namespace

ThinEffectDescriptor classify_thin_effects(const ThinInstr& in) {
    ThinEffectDescriptor d;

    // Calls: conservatively effectful (call barrier). A struct-by-value call
    // arg also reads its source frame slot; the hidden struct-return dest is a
    // frame write. We record frame reads for arg_frame_offs entries != -1/0
    // (excluding the hidden return-dest word0 when ret_type is a struct).
    // A call with dst != 0 && frame_off != 0 (not struct-by-ptr) spills its
    // result to frame_off — an implicit frame-home WRITE the callee's
    // result pin performs (emit_call: pin_int_dst / store_xmm0_to_rbp /
    // slice two-word store). This is the effect DCE/const-prop must honor.
    switch (in.op) {
    case ThinOp::CallNative:
    case ThinOp::CallScript:
    case ThinOp::CallIndirect:
    case ThinOp::CallCrossModule: {
        d.flags |= flag(ThinEffectFlag::CallsUnknown);
        d.aliases_unknown_memory = true;  // a callee may touch any memory
        const bool ret_struct = (in.ret_type && !in.ret_type->struct_name.empty());
        const size_t first_arg = ret_struct ? 1 : 0;
        for (size_t i = first_arg; i < in.args.size(); ++i) {
            const int32_t afo = i < in.arg_frame_offs.size() ? in.arg_frame_offs[i] : -1;
            if (afo == -1 || afo == 0) continue;
            const Type* aty = (i < in.arg_types.size()) ? in.arg_types[i] : nullptr;
            uint64_t span = is_pair_type(aty) ? 16 : 8;
            d.flags |= flag(ThinEffectFlag::ReadsFrame);
            d.reads.push_back(frame_iv(int64_t(afo), span));
        }
        // The hidden struct-return dest (args[0]==0 && arg_frame_offs[0] != -1/0
        // when ret_type is a struct) is a frame WRITE the callee performs.
        if (ret_struct && !in.args.empty() &&
            in.args[0] == 0 && !in.arg_frame_offs.empty() &&
            in.arg_frame_offs[0] != -1 && in.arg_frame_offs[0] != 0) {
            d.flags |= flag(ThinEffectFlag::WritesFrame);
            d.writes.push_back(frame_iv(int64_t(in.arg_frame_offs[0]), 8));
        }
        // Implicit result frame-home write: a non-struct-by-ptr call with
        // dst != 0 && frame_off != 0 pins its result to that slot (the
        // emitter's pin_int_dst / store_xmm0_to_rbp / slice two-word store).
        // Slice results span 16 bytes (dst + dst+1).
        if (!ret_struct && in.dst != 0 && in.meta.frame_off != 0) {
            const Type* rt = in.ret_type;
            int64_t sp = producer_spill_span(rt, in.meta.is_f32);
            d.flags |= flag(ThinEffectFlag::WritesFrame);
            d.flags |= flag(ThinEffectFlag::ImplicitSpillWrite);
            d.writes.push_back(frame_iv(int64_t(in.meta.frame_off), uint64_t(sp)));
        }
        return d;
    }
    default:
        break;
    }

    // Trapping guards: may trap, never removable.
    switch (in.op) {
    case ThinOp::BoundsCheck:
    case ThinOp::DivOverflowCheck:
    case ThinOp::IntOverflowCheck:
    case ThinOp::DepthCheck:
    case ThinOp::BudgetCheck:
    case ThinOp::CallTargetGuard:
        d.flags |= flag(ThinEffectFlag::MayTrap);
        // BoundsCheck/DivOverflowCheck do not touch memory themselves; they
        // guard a subsequent access. No frame/global intervals.
        return d;
    default:
        break;
    }

    // Tier 4 try/catch/throw: opaque control-flow barriers. They read/write
    // the per-context catch stack (context_t::catch_bufs / catch_depth /
    // thrown_value / catch_saved_call_depths) via r14, restore callee-saved
    // registers + rsp, and longjmp across frames. They are NEVER removable
    // and are full alias barriers (a pass's frame-slot map must flush across
    // them). TryCatch + Throw may trap (a full catch stack or an unhandled
    // throw); CatchCleanup (a depth pop) + CatchEntry (a thrown_value load
    // into a frame slot) do not trap but are still opaque barriers.
    // src1 of Throw is a use for liveness (the thrown value); the descriptor
    // carries no frame/global intervals for it (the value is in a VReg, not
    // accessed through a classified slot here).
    switch (in.op) {
    case ThinOp::TryCatch:
    case ThinOp::Throw:
        d.flags |= flag(ThinEffectFlag::MayTrap);
        d.flags |= flag(ThinEffectFlag::WritesIndirect);
        d.aliases_unknown_memory = true;
        return d;
    case ThinOp::GcDerefCheck:
        d.flags |= flag(ThinEffectFlag::MayTrap);
        d.flags |= flag(ThinEffectFlag::ReadsIndirect);
        d.aliases_unknown_memory = true;
        return d;
    case ThinOp::CatchCleanup:
    case ThinOp::CatchEntry:
        d.flags |= flag(ThinEffectFlag::WritesIndirect);
        d.aliases_unknown_memory = true;
        return d;
    default:
        break;
    }

    // Trapping arithmetic: integer Div/Mod emit a div-by-zero / signed-
    // overflow trap (emit_integer_divmod); FMod directly emits a trap. These
    // are NOT pure — a dead-result rule must not remove them even if dst is
    // unused, because the trap is an observable effect.
    switch (in.op) {
    case ThinOp::Div:
    case ThinOp::Mod:
    case ThinOp::FMod: {
        d.flags |= flag(ThinEffectFlag::MayTrap);
        // A producer with a frame_off still pins its result to that slot.
        if (in.dst != 0 && in.meta.frame_off != 0) {
            const Type* rt = in.meta.type;
            int64_t sp = producer_spill_span(rt, in.meta.is_f32);
            d.flags |= flag(ThinEffectFlag::WritesFrame);
            d.flags |= flag(ThinEffectFlag::ImplicitSpillWrite);
            d.writes.push_back(frame_iv(int64_t(in.meta.frame_off), uint64_t(sp)));
        }
        return d;
    }
    default:
        break;
    }

    switch (in.op) {
    // ── pure value producers (no memory effect unless frame_off spill) ──
    case ThinOp::ConstInt:
    case ThinOp::ConstFloat:
    case ThinOp::ConstBool:
    case ThinOp::Move:
    case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul:
    case ThinOp::And: case ThinOp::Or:  case ThinOp::Xor:
    case ThinOp::Shl: case ThinOp::Shr:
    case ThinOp::Neg: case ThinOp::Not: case ThinOp::BitNot:
    case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul:
    case ThinOp::FDiv:
    case ThinOp::Cmp:
    case ThinOp::LAnd: case ThinOp::LOr:
    case ThinOp::Cast: {
        // A producer with a frame_off pins its result to that slot: an
        // implicit frame WRITE (the spill). This is the effect DCE/const-prop
        // must honor (a seemingly dead def whose slot is read later is live).
        if (in.dst != 0 && in.meta.frame_off != 0) {
            const Type* rt = in.meta.type;
            int64_t sp = producer_spill_span(rt, in.meta.is_f32);
            d.flags |= flag(ThinEffectFlag::WritesFrame);
            d.flags |= flag(ThinEffectFlag::ImplicitSpillWrite);
            d.writes.push_back(frame_iv(int64_t(in.meta.frame_off), uint64_t(sp)));
        }
        return d;
    }

    // ── explicit frame load/store ──
    case ThinOp::LoadFrame: {
        // Direct load (src1 == 0): reads [rbp + frame_off] — a Frame read.
        // Computed load (src1 != 0): reads [src1 + field_off] — a computed
        // address through a vreg pointer, so it is ReadsIndirect /
        // aliases_unknown_memory, NOT a frame read from frame_off. The
        // field_off is the displacement through the computed pointer, not an
        // rbp-relative offset.
        if (in.src1 != 0) {
            // Computed-address load: indirect read through src1.
            d.flags |= flag(ThinEffectFlag::ReadsIndirect);
            d.aliases_unknown_memory = true;
            d.reads.push_back(unknown_iv());
        } else if (in.meta.frame_off != 0) {
            // Direct rbp-relative load: reads frame_off.
            const Type* rt = in.meta.type;
            int64_t sp = producer_spill_span(rt, in.meta.is_f32);
            d.flags |= flag(ThinEffectFlag::ReadsFrame);
            d.reads.push_back(frame_iv(int64_t(in.meta.frame_off), uint64_t(sp)));
        }
        // A computed-address load (src1 != 0) also produces a result that may
        // be spilled to frame_off (implicit write).
        if (in.dst != 0 && in.src1 != 0 && in.meta.frame_off != 0) {
            const Type* rt = in.meta.type;
            int64_t sp = producer_spill_span(rt, in.meta.is_f32);
            d.flags |= flag(ThinEffectFlag::WritesFrame);
            d.flags |= flag(ThinEffectFlag::ImplicitSpillWrite);
            d.writes.push_back(frame_iv(int64_t(in.meta.frame_off), uint64_t(sp)));
        }
        return d;
    }
    case ThinOp::StoreFrame: {
        if (in.src2 != 0) {
            // [src2(computed) + frame_off]: an indirect/computed store, NOT an
            // rbp-relative local slot write. Aliases unknown memory.
            d.flags |= flag(ThinEffectFlag::WritesIndirect);
            d.aliases_unknown_memory = true;
            d.writes.push_back(unknown_iv());
        } else if (in.meta.frame_off != 0) {
            // Exact local slot write. Span: slice/lambda 16, F32 4, F64 8,
            // narrow packed-field `width`, else 8.
            const Type* rt = in.meta.type;
            int64_t sp;
            if (is_pair_type(rt)) sp = 16;
            else if (rt && rt->is_float()) sp = (in.meta.is_f32 != 0) ? 4 : 8;
            else if (in.meta.field_off != 0 && in.meta.width > 0 && in.meta.width <= 8)
                sp = in.meta.width;
            else sp = 8;
            d.flags |= flag(ThinEffectFlag::WritesFrame);
            d.writes.push_back(frame_iv(int64_t(in.meta.frame_off), uint64_t(sp)));
        }
        return d;
    }

    // ── globals ──
    case ThinOp::LoadGlobal: {
        d.flags |= flag(ThinEffectFlag::ReadsGlobal);
        d.reads.push_back(global_iv(int64_t(in.meta.addend), 8));
        // The result may be spilled to frame_off (implicit write).
        if (in.dst != 0 && in.meta.frame_off != 0) {
            const Type* rt = in.meta.type;
            int64_t sp = producer_spill_span(rt, in.meta.is_f32);
            d.flags |= flag(ThinEffectFlag::WritesFrame);
            d.flags |= flag(ThinEffectFlag::ImplicitSpillWrite);
            d.writes.push_back(frame_iv(int64_t(in.meta.frame_off), uint64_t(sp)));
        }
        return d;
    }
    case ThinOp::StoreGlobal: {
        d.flags |= flag(ThinEffectFlag::WritesGlobal);
        d.writes.push_back(global_iv(int64_t(in.meta.addend), 8));
        return d;
    }

    // ── indirect / computed-address store ──
    case ThinOp::StoreAddr: {
        // [src2(computed) + frame_off] = src1. Computed address -> unknown.
        d.flags |= flag(ThinEffectFlag::WritesIndirect);
        d.aliases_unknown_memory = true;
        d.writes.push_back(unknown_iv());
        return d;
    }

    // ── byte copies ──
    case ThinOp::CopyBytes: {
        // Source range: field_off (rbp-relative) when not globals-backed.
        // Dest range: frame_off (rbp-relative) when dst==0 and not globals.
        const bool global = (in.meta.base_kind == AbsFixup::GlobalsBase);
        const bool dst_is_vreg = (in.dst != 0);
        const bool dst_is_global = global && !dst_is_vreg && in.src1 != 0;
        const bool src_is_global = global && (dst_is_vreg || in.src1 == 0);
        int64_t len = int64_t(in.meta.len);
        if (len < 0) len = 0;
        // Source.
        if (src_is_global) {
            d.flags |= flag(ThinEffectFlag::ReadsGlobal);
            d.reads.push_back(global_iv(int64_t(in.meta.field_off), uint64_t(len)));
        } else if (in.meta.field_off != 0) {
            d.flags |= flag(ThinEffectFlag::ReadsFrame);
            d.reads.push_back(frame_iv(int64_t(in.meta.field_off), uint64_t(len)));
        } else if (in.src1 != 0) {
            // source through a vreg pointer -> unknown
            d.flags |= flag(ThinEffectFlag::ReadsIndirect);
            d.aliases_unknown_memory = true;
            d.reads.push_back(unknown_iv());
        }
        // Dest.
        if (dst_is_vreg) {
            // dst is a dest-pointer VReg that is READ (a pointer use), not a
            // produced scalar. No frame write; the dest is [dst+0].
            d.flags |= flag(ThinEffectFlag::WritesIndirect);
            d.aliases_unknown_memory = true;
            d.writes.push_back(unknown_iv());
        } else if (dst_is_global) {
            d.flags |= flag(ThinEffectFlag::WritesGlobal);
            d.writes.push_back(global_iv(int64_t(in.meta.frame_off), uint64_t(len)));
        } else if (in.meta.frame_off != 0) {
            d.flags |= flag(ThinEffectFlag::WritesFrame);
            d.writes.push_back(frame_iv(int64_t(in.meta.frame_off), uint64_t(len)));
        }
        return d;
    }

    // ── addresses / aggregates ──
    //
    // An address producer whose base is FRAME storage publishes that storage:
    // later computed loads (LoadFrame src1 != 0), slices and calls read it
    // through the address VReg without naming any slot. Element / field
    // storage grows upward from the base toward rbp, so the escaped region is
    // conservatively [base, 0) and is recorded as a Frame READ starting at
    // the address-taking instruction. A dead-store rule driven by `reads`
    // must keep every store into that region (the array-literal initializer
    // deletion was exactly this gap).
    case ThinOp::FieldAddr: {
        // lea [rbp + frame_off + field_off]. The result may be spilled to
        // frame_off (implicit write: the emitters pin_int_dst it there). The
        // lowerer emits FieldAddr with src1 == 0 (a frame base, frame_off = 0,
        // field_off = the captured local / env offset).
        d.flags |= flag(ThinEffectFlag::EscapesAddress);
        if (in.src1 == 0) {
            const int64_t base = int64_t(in.meta.frame_off) + int64_t(in.meta.field_off);
            if (base < 0) {
                d.flags |= flag(ThinEffectFlag::ReadsFrame);
                d.reads.push_back(frame_iv(base, uint64_t(-base)));
            }
        }
        if (in.dst != 0 && in.meta.frame_off != 0) {
            d.flags |= flag(ThinEffectFlag::WritesFrame);
            d.flags |= flag(ThinEffectFlag::ImplicitSpillWrite);
            d.writes.push_back(frame_iv(int64_t(in.meta.frame_off), 8));
        }
        return d;
    }
    case ThinOp::IndexAddr: {
        // addr = base + index*width. The emitters NEVER store the result to
        // meta.frame_off: for a local fixed array (src1 == 0, non-global)
        // frame_off is the ARRAY BASE (the lea base), not a spill home, and
        // the result is pinned register-only (thin_emit*.cpp IndexAddr). So
        // there is no implicit spill write; the frame base escapes instead.
        d.flags |= flag(ThinEffectFlag::EscapesAddress);
        if (in.src1 == 0 && in.meta.base_kind != AbsFixup::GlobalsBase &&
            in.meta.frame_off < 0) {
            const int64_t base = int64_t(in.meta.frame_off);
            d.flags |= flag(ThinEffectFlag::ReadsFrame);
            d.reads.push_back(frame_iv(base, uint64_t(-base)));
        }
        return d;
    }
    case ThinOp::MakeSlice: {
        // Produces a two-word pair {ptr, len} from a backing array. The
        // emitter does NOT spill to meta.frame_off — frame_off is the BACKING
        // ARRAY ADDRESS (the lea base: `lea rax, [rbp+frame_off]`), not a
        // result spill slot. The slice result is kept in registers (rax/rdx)
        // and recorded via record_dst_rax. So there is NO implicit frame
        // write to frame_off. The ptr word may escape -> EscapesAddress; a
        // frame backing array is published (Frame read of [base, 0)).
        d.flags |= flag(ThinEffectFlag::EscapesAddress);  // the ptr word may escape
        if (in.meta.base_kind != AbsFixup::GlobalsBase && in.meta.frame_off < 0) {
            const int64_t base = int64_t(in.meta.frame_off);
            d.flags |= flag(ThinEffectFlag::ReadsFrame);
            d.reads.push_back(frame_iv(base, uint64_t(-base)));
        }
        return d;
    }
    case ThinOp::BoundsCheck:
    case ThinOp::DivOverflowCheck:
    case ThinOp::IntOverflowCheck:
        // Handled above in the trap group; unreachable here but kept for
        // -Wswitch completeness. No memory effect.
        return d;
    case ThinOp::StructLitInit:
    case ThinOp::ArrayLitInit: {
        // Write at [rbp + frame_off + field_off], span = elem width (or 16 for
        // a slice field, 4/8 for float).
        const Type* mt = in.meta.type;
        int64_t addr = int64_t(in.meta.frame_off) + int64_t(in.meta.field_off);
        int64_t sp;
        if (is_pair_type(mt)) sp = 16;
        else if (mt && mt->is_float()) sp = (in.meta.is_f32 != 0) ? 4 : 8;
        else sp = (in.meta.width > 0 && in.meta.width <= 8) ? in.meta.width : 8;
        if (addr != 0) {
            d.flags |= flag(ThinEffectFlag::WritesFrame);
            d.writes.push_back(frame_iv(addr, uint64_t(sp)));
        }
        return d;
    }
    case ThinOp::StringDecrypt: {
        // Reads encrypted rodata [addend, addend+len); writes the decrypted-
        // data temp buffer at data_temp_off (span len); writes the slice
        // result slot at frame_off (span 16).
        int64_t len = int64_t(in.meta.len);
        if (len < 0) len = 0;
        d.flags |= flag(ThinEffectFlag::ReadsGlobal);  // rodata via a rodata-base reloc
        d.reads.push_back(rodata_iv(int64_t(in.meta.addend), uint64_t(len)));
        d.flags |= flag(ThinEffectFlag::WritesTemp);
        int64_t data_off = (in.meta.data_temp_off != 0)
                           ? int64_t(in.meta.data_temp_off) : int64_t(in.meta.frame_off);
        if (data_off != 0) {
            d.flags |= flag(ThinEffectFlag::WritesFrame);
            d.writes.push_back(frame_iv(data_off, uint64_t(len)));
        }
        if (in.meta.data_temp_off != 0 && in.meta.frame_off != 0) {
            d.flags |= flag(ThinEffectFlag::WritesFrame);
            d.writes.push_back(frame_iv(int64_t(in.meta.frame_off), 16));
        }
        return d;
    }
    case ThinOp::ConstStringRef: {
        // Produces a slice {ptr, len} from rodata. Reads rodata [addend,
        // addend+len); result spilled to frame_off (16-byte implicit write).
        int64_t len = int64_t(in.meta.len);
        if (len < 0) len = 0;
        d.flags |= flag(ThinEffectFlag::ReadsGlobal);
        d.reads.push_back(rodata_iv(int64_t(in.meta.addend), uint64_t(len)));
        if (in.dst != 0 && in.meta.frame_off != 0) {
            d.flags |= flag(ThinEffectFlag::WritesFrame);
            d.flags |= flag(ThinEffectFlag::ImplicitSpillWrite);
            d.writes.push_back(frame_iv(int64_t(in.meta.frame_off), 16));
        }
        return d;
    }
    default:
        // Any future op: conservatively effectful + unknown alias.
        d.flags |= flag(ThinEffectFlag::WritesIndirect);
        d.aliases_unknown_memory = true;
        return d;
    }
}

bool removable_if_result_dead(const ThinInstr& in, const ThinEffectDescriptor& desc) {
    // No dst -> never removable by a dead-RESULT rule (StoreFrame, guards,
    // CopyBytes with dst==0 are handled by dead-store / barrier analyses).
    if (in.dst == 0) return false;
    // Any side effect -> not removable.
    if (desc.flags.any()) return false;
    if (desc.aliases_unknown_memory) return false;
    if (!desc.reads.empty() || !desc.writes.empty()) return false;
    // Conservative cross-check: a handful of ops are never removable even
    // with a dst and no recorded effect (they have implicit behavior the
    // descriptor would have caught, but double-check so a future classifier
    // gap cannot silently authorize a removal).
    switch (in.op) {
    case ThinOp::StoreFrame:
    case ThinOp::StoreGlobal:
    case ThinOp::StoreAddr:
    case ThinOp::CopyBytes:
    case ThinOp::StructLitInit:
    case ThinOp::ArrayLitInit:
    case ThinOp::StringDecrypt:
    case ThinOp::BoundsCheck:
    case ThinOp::DivOverflowCheck:
    case ThinOp::IntOverflowCheck:
    case ThinOp::DepthCheck:
    case ThinOp::BudgetCheck:
    case ThinOp::CallTargetGuard:
    case ThinOp::Div:
    case ThinOp::Mod:
    case ThinOp::FMod:
    case ThinOp::CallNative:
    case ThinOp::CallScript:
    case ThinOp::CallIndirect:
    case ThinOp::CallCrossModule:
    case ThinOp::LoadFrame:
    case ThinOp::LoadGlobal:
    case ThinOp::FieldAddr:
    case ThinOp::IndexAddr:
    case ThinOp::MakeSlice:
    case ThinOp::ConstStringRef:
    case ThinOp::TryCatch:
    case ThinOp::CatchCleanup:
    case ThinOp::CatchEntry:
    case ThinOp::Throw:
    case ThinOp::GcDerefCheck:
        return false;
    default:
        break;
    }
    // Pure producing op with no spill and no memory effect: removable.
    return true;
}

bool thin_defines_pair(const ThinInstr& in) {
    if (in.dst == 0 || in.op == ThinOp::CopyBytes) return false;
    switch (in.op) {
    case ThinOp::MakeSlice:
    case ThinOp::ConstStringRef:
    case ThinOp::StringDecrypt:
        return true;
    case ThinOp::CallNative: case ThinOp::CallScript:
    case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
        return is_pair_type(in.ret_type);
    default:
        return is_pair_type(in.meta.type);
    }
}

bool thin_result_is_register_only(const ThinInstr& in) {
    if (in.dst == 0 || in.op == ThinOp::CopyBytes) return false;
    switch (in.op) {
    case ThinOp::IndexAddr:
    case ThinOp::MakeSlice:
        return true;
    case ThinOp::FieldAddr:
        return in.meta.frame_off == 0;
    default:
        return in.meta.frame_off == 0 && thin_defines_pair(in);
    }
}

int64_t thin_published_frame_for_depth(int64_t depth) {
    if (depth < 0) depth = 0;
    return (depth + 16 + 15) & ~int64_t(15);
}

// ─── The emitters' private value homes (plan_frame, F121) ───
//
// A model of emit_arm64's plan_frame (thin_emit_arm64.cpp; emit_x64 follows
// the same rule): which instructions HOME their result at meta.frame_off,
// which DIRECT frame writes exist, and which homed values another
// instruction's write leaves live (those get a private 8/16-byte home below
// the lowered frame). No struct-layout table is available here, so a call
// returning a named struct / fixed array is treated as not pinning its
// frame_off and its hidden destination write as 8 bytes (the effect model's
// convention); the backend reserve and the emitters' own final cap check
// absorb that approximation.
namespace {

bool fe_is_call(ThinOp op) {
    return op == ThinOp::CallNative || op == ThinOp::CallScript ||
           op == ThinOp::CallIndirect || op == ThinOp::CallCrossModule;
}
bool fe_aggregate_ret(const Type* t) {
    return t && (!t->struct_name.empty() || t->array_len > 0);
}
// emit_arm64 pins_to_meta_slot: the result is spilled to meta.frame_off.
bool fe_pins(const ThinInstr& in) {
    switch (in.op) {
    case ThinOp::MakeSlice: case ThinOp::IndexAddr: case ThinOp::CopyBytes:
    case ThinOp::StoreFrame: case ThinOp::StoreAddr: case ThinOp::StoreGlobal:
    case ThinOp::StructLitInit: case ThinOp::ArrayLitInit:
    case ThinOp::CatchEntry: case ThinOp::StringDecrypt:
        return false;
    case ThinOp::LoadFrame:
        return in.src1 != 0;
    default:
        if (fe_is_call(in.op)) return !fe_aggregate_ret(in.ret_type);
        return in.dst != 0;
    }
}
// emit_arm64 defines_slice_result: a 16-byte {ptr,len} / {slot,env} result.
bool fe_two_result(const ThinInstr& in) {
    if (in.dst == 0) return false;
    if (in.op == ThinOp::MakeSlice) return true;
    if (fe_is_call(in.op))
        return !fe_aggregate_ret(in.ret_type) && is_pair_type(in.ret_type);
    switch (in.op) {
    case ThinOp::Move:
        return is_pair_type(in.meta.type) || (!in.meta.type && in.meta.frame_off == 0);
    case ThinOp::LoadFrame: case ThinOp::LoadGlobal:
    case ThinOp::ConstStringRef: case ThinOp::StringDecrypt:
        return is_pair_type(in.meta.type);
    default:
        return false;
    }
}
// Is `in`'s dst a value homed at meta.frame_off (an ordinary LoadFrame reads
// its variable's slot and keeps the value there; a pinning producer spills
// it there)? Sets the home range.
bool fe_value_home(const ThinInstr& in, int64_t* lo, int64_t* hi) {
    if (in.dst == 0 || in.op == ThinOp::CopyBytes || in.meta.frame_off == 0) return false;
    const bool ordinary_load = in.op == ThinOp::LoadFrame && in.src1 == 0;
    if (!ordinary_load && !fe_pins(in)) return false;
    *lo = in.meta.frame_off;
    *hi = *lo + (fe_two_result(in) ? 16 : 8);
    return true;
}
using FeWrite = ThinFrameWrite;
// emit_arm64 frame_writes: the frame bytes `in` writes directly.
void fe_frame_writes(const ThinInstr& in, std::vector<FeWrite>& out) {
    auto add = [&](int64_t lo, int64_t len, VReg by = 0) {
        if (lo != 0 && len > 0) out.push_back({lo, lo + len, by});
    };
    const Type* t = in.meta.type;
    switch (in.op) {
    case ThinOp::StoreFrame:
        if (in.src2 != 0) return;
        add(in.meta.frame_off, is_pair_type(t) ? 16
            : (in.meta.field_off != 0 ? std::max<int64_t>(in.meta.width, 1) : 8));
        return;
    case ThinOp::StructLitInit: case ThinOp::ArrayLitInit:
        add(int64_t(in.meta.frame_off) + in.meta.field_off,
            is_pair_type(t) ? 16 : std::max<int64_t>(in.meta.width, 8));
        return;
    case ThinOp::CopyBytes:
        if (in.dst == 0 && !(in.meta.base_kind == AbsFixup::GlobalsBase && in.src1 != 0))
            add(in.meta.frame_off, in.meta.len);
        return;
    case ThinOp::CatchEntry:
        add(in.meta.frame_off, 8);
        if (in.meta.field_off != 0) add(in.meta.field_off, 8);
        if (in.meta.data_temp_off != 0)
            add(in.meta.data_temp_off, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES);
        return;
    case ThinOp::StringDecrypt:
        add(in.meta.data_temp_off != 0 ? in.meta.data_temp_off : in.meta.frame_off, in.meta.len);
        add(in.meta.frame_off, 16);
        return;
    default: break;
    }
    if (fe_is_call(in.op) && !fe_pins(in)) {
        const int32_t afo0 = in.arg_frame_offs.empty() ? -1 : in.arg_frame_offs[0];
        const VReg a0 = in.args.empty() ? 0 : in.args[0];
        if (a0 == 0 && afo0 != -1) add(afo0, 8);
        return;
    }
    if (in.dst != 0 && fe_pins(in))
        add(in.meta.frame_off, fe_two_result(in) ? 16 : 8, in.dst);
}
// The VRegs `in` reads (with the implicit second word of a pair operand).
template <typename Fn>
void fe_uses(const ThinInstr& in, Fn&& use) {
    const bool two_meta = is_pair_type(in.meta.type);
    if (in.op == ThinOp::CopyBytes) {
        if (in.dst) use(in.dst);
    } else {
        if (in.src1) {
            use(in.src1);
            if (two_meta || in.op == ThinOp::IndexAddr) use(in.src1 + 1);
        }
        if (in.src2) use(in.src2);
    }
    for (size_t a = 0; a < in.args.size(); ++a) {
        if (!in.args[a]) continue;
        use(in.args[a]);
        const Type* at = a < in.arg_types.size() ? in.arg_types[a] : nullptr;
        if (is_pair_type(at)) use(in.args[a] + 1);
    }
}
int64_t fe_gran(int64_t off) { return off >= 0 ? off / 8 : -((-off + 7) / 8); }

} // namespace

void thin_frame_writes(const ThinInstr& in, std::vector<ThinFrameWrite>& out) { fe_frame_writes(in, out); }
bool thin_value_home(const ThinInstr& in, int64_t* lo, int64_t* hi) { return fe_value_home(in, lo, hi); }

int64_t thin_estimated_private_homes(const ThinFunction& f) {
    struct Pos { uint32_t b, i; };
    struct Def { VReg v; Pos at; int64_t lo, hi; bool two; };
    struct WRef { uint32_t b, i; VReg by; int64_t lo, hi; };
    std::vector<Def> defs;
    std::vector<std::pair<VReg, Pos>> reg_only;   // homeless scalars
    std::unordered_map<VReg, std::vector<Pos>> uses;
    constexpr int64_t kWide = 8;   // granules; wider writes go to a range union
    std::unordered_map<int64_t, std::vector<WRef>> by_gran;
    std::vector<std::vector<WRef>> wide_in_block(f.blocks.size());
    std::vector<std::pair<int64_t, int64_t>> wide_union;
    std::vector<FeWrite> wtmp;
    for (uint32_t b = 0; b < f.blocks.size(); ++b) {
        const ThinBlock& blk = f.blocks[b];
        for (uint32_t i = 0; i < blk.instrs.size(); ++i) {
            const ThinInstr& in = blk.instrs[i];
            const Pos p{b, i};
            fe_uses(in, [&](VReg v) { uses[v].push_back(p); });
            wtmp.clear();
            fe_frame_writes(in, wtmp);
            for (const FeWrite& w : wtmp) {
                const WRef r{b, i, w.by, w.lo, w.hi};
                const int64_t g0 = fe_gran(w.lo), g1 = fe_gran(w.hi - 1);
                if (g1 - g0 >= kWide) {
                    wide_in_block[b].push_back(r);
                    wide_union.push_back({w.lo, w.hi});
                } else {
                    for (int64_t g = g0; g <= g1; ++g) by_gran[g].push_back(r);
                }
            }
            if (in.dst == 0 || in.op == ThinOp::CopyBytes) continue;
            const bool two = fe_two_result(in);
            if (!two && (in.op == ThinOp::IndexAddr || (fe_pins(in) && in.meta.frame_off == 0)))
                reg_only.push_back({in.dst, p});
            int64_t lo = 0, hi = 0;
            if (fe_value_home(in, &lo, &hi)) defs.push_back({in.dst, p, lo, hi, two});
        }
        const Pos tp{b, uint32_t(blk.instrs.size())};
        if (blk.term.cond) uses[blk.term.cond].push_back(tp);
        if (blk.term.ret) {
            uses[blk.term.ret].push_back(tp);
            if (is_pair_type(f.ret_type)) uses[blk.term.ret + 1].push_back(tp);
        }
    }
    std::sort(wide_union.begin(), wide_union.end());
    {
        std::vector<std::pair<int64_t, int64_t>> m;
        for (const auto& r : wide_union) {
            if (!m.empty() && r.first <= m.back().second) m.back().second = std::max(m.back().second, r.second);
            else m.push_back(r);
        }
        wide_union.swap(m);
    }
    auto ov = [](const WRef& w, int64_t lo, int64_t hi) { return w.lo < hi && lo < w.hi; };
    auto overlap_in = [&](VReg self, uint32_t b, uint32_t after, uint32_t before, int64_t lo, int64_t hi) {
        for (int64_t g = fe_gran(lo); g <= fe_gran(hi - 1); ++g) {
            auto it = by_gran.find(g);
            if (it == by_gran.end()) continue;
            const auto& v = it->second;   // program order
            auto first = std::lower_bound(v.begin(), v.end(), std::make_pair(b, after + 1),
                [](const WRef& w, const std::pair<uint32_t, uint32_t>& k) {
                    return w.b < k.first || (w.b == k.first && w.i < k.second); });
            for (auto q = first; q != v.end() && q->b == b && q->i < before; ++q)
                if (q->by != self && ov(*q, lo, hi)) return true;
        }
        const auto& wv = wide_in_block[b];
        auto first = std::lower_bound(wv.begin(), wv.end(), after + 1,
            [](const WRef& w, uint32_t k) { return w.i < k; });
        for (auto q = first; q != wv.end() && q->i < before; ++q)
            if (ov(*q, lo, hi)) return true;
        return false;
    };
    auto overlap_anywhere = [&](VReg self, int64_t lo, int64_t hi) {
        for (int64_t g = fe_gran(lo); g <= fe_gran(hi - 1); ++g) {
            auto it = by_gran.find(g);
            if (it == by_gran.end()) continue;
            for (const WRef& w : it->second)
                if (w.by != self && ov(w, lo, hi)) return true;
        }
        auto q = std::upper_bound(wide_union.begin(), wide_union.end(),
                                  std::make_pair(hi, std::numeric_limits<int64_t>::min()));
        return q != wide_union.begin() && std::prev(q)->second > lo;
    };
    int64_t bytes = 0;
    std::unordered_set<VReg> homed;
    for (const Def& d : defs) {
        if (homed.count(d.v)) continue;
        std::vector<Pos> us;
        if (auto ui = uses.find(d.v); ui != uses.end()) us = ui->second;
        if (d.two)
            if (auto u2 = uses.find(d.v + 1); u2 != uses.end())
                us.insert(us.end(), u2->second.begin(), u2->second.end());
        bool cross = false, any = false;
        uint32_t last = 0;
        for (const Pos& u : us) {
            if (u.b != d.at.b || u.i <= d.at.i) { cross = true; break; }
            last = std::max(last, u.i); any = true;
        }
        const bool conflict = cross ? overlap_anywhere(d.v, d.lo, d.hi)
                                    : (any && overlap_in(d.v, d.at.b, d.at.i, last, d.lo, d.hi));
        if (conflict) { homed.insert(d.v); bytes += d.two ? 16 : 8; }
    }
    // Register-only scalars get an 8-byte home unless their only use is the
    // very next instruction (the emitters' rule is stricter about operand
    // order; this is the lenient side of it).
    for (const auto& [v, at] : reg_only) {
        auto ui = uses.find(v);
        if (ui == uses.end()) continue;
        bool next_only = true;
        for (const Pos& u : ui->second)
            if (u.b != at.b || u.i != at.i + 1) { next_only = false; break; }
        if (!next_only) bytes += 8;
    }
    return (bytes + 15) & ~int64_t(15);   // the emitters realign SP to 16
}

int64_t thin_split_private_home_cost(const ThinFunction& f, size_t block_index, size_t at) {
    if (block_index >= f.blocks.size()) return 0;
    const ThinBlock& blk = f.blocks[block_index];
    if (at > blk.instrs.size()) return 0;
    // Homed values defined before `at` and read at or after it in this block
    // (or by its terminator): the split makes those reads cross-block.
    struct Cand { VReg v; uint32_t def; int64_t lo, hi; bool two;
                  bool cross_before = false; uint32_t last = 0;
                  bool any_write = false, write_in_range = false; };
    std::unordered_map<VReg, size_t> suffix_read;   // VReg -> any read at >= at
    for (size_t i = at; i < blk.instrs.size(); ++i)
        fe_uses(blk.instrs[i], [&](VReg v) { suffix_read[v] = 1; });
    if (blk.term.cond) suffix_read[blk.term.cond] = 1;
    if (blk.term.ret) {
        suffix_read[blk.term.ret] = 1;
        if (is_pair_type(f.ret_type)) suffix_read[blk.term.ret + 1] = 1;
    }
    std::vector<Cand> cands;
    for (size_t i = 0; i < at; ++i) {
        const ThinInstr& in = blk.instrs[i];
        int64_t lo = 0, hi = 0;
        if (!fe_value_home(in, &lo, &hi)) continue;
        const bool two = fe_two_result(in);
        if (!suffix_read.count(in.dst) && !(two && suffix_read.count(in.dst + 1))) continue;
        cands.push_back({in.dst, uint32_t(i), lo, hi, two});
    }
    if (cands.empty()) return 0;
    // Each candidate's current status (the emitters' same-block rule): a read
    // outside this block or at/before its def already makes it cross-block.
    std::unordered_map<VReg, std::vector<size_t>> by_v;
    for (size_t c = 0; c < cands.size(); ++c) {
        by_v[cands[c].v].push_back(c);
        if (cands[c].two) by_v[cands[c].v + 1].push_back(c);
    }
    for (size_t b = 0; b < f.blocks.size(); ++b) {
        const ThinBlock& bb = f.blocks[b];
        auto note = [&](VReg v, size_t i) {
            auto it = by_v.find(v);
            if (it == by_v.end()) return;
            for (size_t c : it->second) {
                Cand& k = cands[c];
                if (b != block_index || i <= k.def) k.cross_before = true;
                else k.last = std::max<uint32_t>(k.last, uint32_t(i));
            }
        };
        for (size_t i = 0; i < bb.instrs.size(); ++i)
            fe_uses(bb.instrs[i], [&](VReg v) { note(v, i); });
        if (bb.term.cond) note(bb.term.cond, bb.instrs.size());
        if (bb.term.ret) {
            note(bb.term.ret, bb.instrs.size());
            if (is_pair_type(f.ret_type)) note(bb.term.ret + 1, bb.instrs.size());
        }
    }
    // Writes overlapping each candidate's home (candidates sorted by home).
    std::vector<size_t> order(cands.size());
    for (size_t c = 0; c < order.size(); ++c) order[c] = c;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return cands[a].lo < cands[b].lo; });
    std::vector<FeWrite> wtmp;
    for (size_t b = 0; b < f.blocks.size(); ++b) {
        const ThinBlock& bb = f.blocks[b];
        for (size_t i = 0; i < bb.instrs.size(); ++i) {
            wtmp.clear();
            fe_frame_writes(bb.instrs[i], wtmp);
            for (const FeWrite& w : wtmp) {
                // first candidate whose home could reach w.lo (homes are <= 16 bytes)
                auto it = std::lower_bound(order.begin(), order.end(), w.lo - 16,
                    [&](size_t c, int64_t key) { return cands[c].lo < key; });
                for (; it != order.end() && cands[*it].lo < w.hi; ++it) {
                    Cand& k = cands[*it];
                    if (w.by == k.v || !(w.lo < k.hi && k.lo < w.hi)) continue;
                    k.any_write = true;
                    if (b == block_index && i > k.def && i < k.last) k.write_in_range = true;
                }
            }
        }
    }
    int64_t cost = 0;
    for (const Cand& k : cands) {
        if (k.cross_before) continue;                 // already cross-block
        if (k.any_write && !k.write_in_range) cost += k.two ? 16 : 8;
    }
    return cost;
}

int64_t thin_known_emitter_homes(const ThinFunction& f) {
    int64_t homes = 0;
    for (const auto& blk : f.blocks)
        for (const auto& in : blk.instrs) {
            if (in.dst == 0 || in.op == ThinOp::CopyBytes) continue;
            if (in.op == ThinOp::MakeSlice) { homes += 16; continue; }
            if (in.meta.frame_off == 0 && thin_defines_pair(in)) homes += 16;
        }
    // R3 / RV13: plus the private value homes the emitters will add for the
    // values another write leaves live (F121) — pre-existing ones from the
    // lowering and those earlier passes created (a block split that makes a
    // value cross-block, ThinIRMutation::split_block charges it).
    return homes + thin_estimated_private_homes(f);
}

int64_t thin_max_pass_frame_depth(const ThinFunction& f) {
    // published(depth) = round16(depth + 16) <= cap - reserve
    //   <=> depth <= floor16(cap - reserve) - 16.
    const int64_t room = THIN_MAX_FRAME_BYTES - THIN_PASS_BACKEND_FRAME_RESERVE -
                         thin_known_emitter_homes(f);
    return (room & ~int64_t(15)) - 16;
}

bool verify_gc_roothome_cfg(const ThinFunction& f, std::string* err) {
    if (f.frame.gc_ptr_frame_offs.empty() || f.blocks.empty()) return true;

    auto overlaps_gc_root = [&](int64_t lo, int64_t hi) {
        for (int32_t g : f.frame.gc_ptr_frame_offs) {
            const int64_t glo = int64_t(g), ghi = glo + 8;
            if (lo < ghi && glo < hi) return true;
        }
        return false;
    };

    // Map struct name -> byte size so hidden struct-return destinations use
    // their exact span when struct_layouts is populated.
    std::unordered_map<std::string, int64_t> struct_sizes;
    struct_sizes.reserve(f.struct_layouts.size());
    for (const auto& sl : f.struct_layouts)
        if (!sl.name.empty() && sl.size > 0)
            struct_sizes[sl.name] = sl.size;

    // Collect distinct tracked (vreg, [lo, hi)) entries for ordinary LoadFrames
    // whose loaded range overlaps a GC-root slot.
    struct TrackedKey {
        VReg v = 0;
        int64_t lo = 0;
        int64_t hi = 0;
        uint32_t def_blk = 0;
        uint32_t def_idx = 0;
    };
    std::vector<TrackedKey> keys;
    std::unordered_map<VReg, std::vector<uint32_t>> vreg_to_keys;
    std::unordered_map<int64_t, std::vector<uint32_t>> gran_to_keys;
    // Key identity: (vreg, lo, hi) -> key index.
    struct KeyId {
        VReg v;
        int64_t lo;
        int64_t hi;
        bool operator==(const KeyId& o) const { return v == o.v && lo == o.lo && hi == o.hi; }
    };
    struct KeyIdHash {
        size_t operator()(const KeyId& k) const {
            size_t h = std::hash<VReg>{}(k.v);
            h ^= std::hash<int64_t>{}(k.lo) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            h ^= std::hash<int64_t>{}(k.hi) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            return h;
        }
    };
    std::unordered_map<KeyId, uint32_t, KeyIdHash> key_index;

    auto intern_key = [&](VReg v, int64_t lo, int64_t hi, uint32_t b, uint32_t i) -> uint32_t {
        KeyId id{v, lo, hi};
        auto it = key_index.find(id);
        if (it != key_index.end()) return it->second;
        uint32_t idx = uint32_t(keys.size());
        keys.push_back({v, lo, hi, b, i});
        key_index.emplace(id, idx);
        vreg_to_keys[v].push_back(idx);
        for (int64_t g = fe_gran(lo); g <= fe_gran(hi - 1); ++g)
            gran_to_keys[g].push_back(idx);
        return idx;
    };

    // Per-instruction pre-matched tracked key indices (for ordinary LoadFrame).
    std::vector<std::vector<std::pair<uint32_t, uint32_t>>> load_gens(f.blocks.size());
    for (uint32_t b = 0; b < f.blocks.size(); ++b) {
        const auto& instrs = f.blocks[b].instrs;
        for (uint32_t i = 0; i < instrs.size(); ++i) {
            const ThinInstr& in = instrs[i];
            if (in.op != ThinOp::LoadFrame || in.src1 != 0 || in.dst == 0 || in.meta.frame_off == 0)
                continue;
            const bool two = fe_two_result(in);
            const int64_t lo = int64_t(in.meta.frame_off);
            const int64_t hi = lo + (two ? 16 : 8);
            if (!overlaps_gc_root(lo, hi)) continue;
            uint32_t k0 = intern_key(in.dst, lo, hi, b, i);
            load_gens[b].push_back({i, k0});
            if (two && overlaps_gc_root(lo + 8, lo + 16)) {
                uint32_t k1 = intern_key(in.dst + 1, lo + 8, lo + 16, b, i);
                load_gens[b].push_back({i, k1});
            }
        }
    }
    if (keys.empty()) return true;

    const size_t nblocks = f.blocks.size();
    const size_t nwords = (keys.size() + 63) / 64;
    using Bits = std::vector<uint64_t>;

    // Build block-id -> block-index map for successor resolution.
    std::unordered_map<uint32_t, uint32_t> id_to_idx;
    id_to_idx.reserve(nblocks);
    for (uint32_t b = 0; b < nblocks; ++b) id_to_idx[f.blocks[b].id] = b;

    auto rh_frame_writes = [&](const ThinInstr& in, std::vector<FeWrite>& out) {
        auto add = [&](int64_t lo, int64_t len, VReg by = 0) {
            if (lo != 0 && len > 0) out.push_back({lo, lo + len, by});
        };
        const Type* t = in.meta.type;
        switch (in.op) {
        case ThinOp::StoreFrame: {
            if (in.src2 != 0) return;  // indirect/computed store
            int64_t span = 8;
            if (in.meta.field_off != 0) span = std::max<int64_t>(in.meta.width, 1);
            else if (!t || is_pair_type(t)) span = 16;
            else if (t->is_float()) span = (in.meta.is_f32 != 0) ? 4 : 8;
            add(in.meta.frame_off, span);
            return;
        }
        case ThinOp::StructLitInit:
        case ThinOp::ArrayLitInit:
            add(int64_t(in.meta.frame_off) + in.meta.field_off,
                is_pair_type(t) ? 16 : std::max<int64_t>(in.meta.width, 1));
            return;
        case ThinOp::CopyBytes:
            if (in.dst == 0 && !(in.meta.base_kind == AbsFixup::GlobalsBase && in.src1 != 0))
                add(in.meta.frame_off, in.meta.len);
            return;
        case ThinOp::CatchEntry:
            add(in.meta.frame_off, 8);
            if (in.meta.field_off != 0) add(in.meta.field_off, 8);
            if (in.meta.data_temp_off != 0)
                add(in.meta.data_temp_off, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES);
            return;
        case ThinOp::StringDecrypt:
            if (in.meta.data_temp_off != 0)
                add(in.meta.data_temp_off, in.meta.len);
            add(in.meta.frame_off, 16);
            return;
        default:
            break;
        }
        if (fe_is_call(in.op) && !fe_pins(in)) {
            const int32_t afo0 = in.arg_frame_offs.empty() ? -1 : in.arg_frame_offs[0];
            const VReg a0 = in.args.empty() ? 0 : in.args[0];
            if (a0 == 0 && afo0 != -1 && afo0 < 0) {
                int64_t sz = -int64_t(afo0);  // conservative [afo0, 0) when size unknown
                if (in.ret_type && !in.ret_type->struct_name.empty()) {
                    auto sit = struct_sizes.find(in.ret_type->struct_name);
                    if (sit != struct_sizes.end()) sz = sit->second;
                }
                add(afo0, sz);
            }
            return;
        }
        if (in.dst != 0 && fe_pins(in))
            add(in.meta.frame_off, fe_two_result(in) ? 16 : 8, in.dst);
    };

    auto bit_get = [](const Bits& bs, uint32_t k) {
        return (bs[k >> 6] & (uint64_t(1) << (k & 63))) != 0;
    };
    auto bit_set = [](Bits& bs, uint32_t k) {
        bs[k >> 6] |= (uint64_t(1) << (k & 63));
    };
    auto bit_clr = [](Bits& bs, uint32_t k) {
        bs[k >> 6] &= ~(uint64_t(1) << (k & 63));
    };
    auto union_into = [&](Bits& dst, const Bits& src) {
        bool changed = false;
        for (size_t w = 0; w < nwords; ++w) {
            uint64_t prev = dst[w];
            uint64_t next = prev | src[w];
            if (next != prev) { dst[w] = next; changed = true; }
        }
        return changed;
    };

    auto format_err = [&](uint32_t use_blk, uint32_t use_idx, const char* where,
                          const TrackedKey& tk) {
        if (!err) return;
        *err = "roothome violation in '" + f.name + "': v" + std::to_string(tk.v) +
               " loaded from GC-root slot [" + std::to_string(tk.lo) + ", " +
               std::to_string(tk.hi) + ") at bb" + std::to_string(f.blocks[tk.def_blk].id) +
               ":" + std::to_string(tk.def_idx) + " is used after write at bb" +
               std::to_string(f.blocks[use_blk].id) + ":" + std::to_string(use_idx) +
               " (" + where + ")";
    };

    std::vector<Bits> in_live(nblocks, Bits(nwords, 0));
    std::vector<Bits> in_stale(nblocks, Bits(nwords, 0));
    std::vector<Bits> out_live(nblocks, Bits(nwords, 0));
    std::vector<Bits> out_stale(nblocks, Bits(nwords, 0));
    std::vector<uint8_t> visited(nblocks, 0);
    std::vector<uint8_t> in_queue(nblocks, 0);
    std::vector<uint32_t> worklist;
    worklist.push_back(0);
    visited[0] = 1;
    in_queue[0] = 1;

    Bits live(nwords, 0);
    Bits stale(nwords, 0);
    std::vector<FeWrite> wtmp;
    const bool ret_is_pair = is_pair_type(f.ret_type);

    auto check_use = [&](VReg u, uint32_t b, uint32_t i, const char* where) -> bool {
        auto it = vreg_to_keys.find(u);
        if (it == vreg_to_keys.end()) return true;
        for (uint32_t k : it->second) {
            if (bit_get(stale, k)) {
                format_err(b, i, where, keys[k]);
                return false;
            }
        }
        return true;
    };

    auto kill_vreg = [&](VReg v) {
        auto it = vreg_to_keys.find(v);
        if (it == vreg_to_keys.end()) return;
        for (uint32_t k : it->second) {
            bit_clr(live, k);
            bit_clr(stale, k);
        }
    };

    // Monotone forward dataflow over reachable blocks from entry (block 0).
    for (size_t qhead = 0; qhead < worklist.size(); ++qhead) {
        uint32_t b = worklist[qhead];
        in_queue[b] = 0;
        live = in_live[b];
        stale = in_stale[b];

        const ThinBlock& blk = f.blocks[b];
        const auto& gens = load_gens[b];
        size_t gpos = 0;

        for (uint32_t i = 0; i < blk.instrs.size(); ++i) {
            const ThinInstr& in = blk.instrs[i];
            // 1. Uses happen before defs/writes within one instruction.
            bool ok = true;
            fe_uses(in, [&](VReg u) {
                if (ok && !check_use(u, b, i, "instr")) ok = false;
            });
            if (!ok) return false;

            // 2. Redefinition of dst (and dst+1 for a pair) kills prior facts.
            if (in.dst != 0 && in.op != ThinOp::CopyBytes) {
                kill_vreg(in.dst);
                if (fe_two_result(in)) kill_vreg(in.dst + 1);
            }

            // 3. Direct frame writes mark any overlapping live LoadFrame stale.
            wtmp.clear();
            rh_frame_writes(in, wtmp);
            for (const FeWrite& w : wtmp) {
                if (w.hi <= w.lo) continue;
                const int64_t g0 = fe_gran(w.lo), g1 = fe_gran(w.hi - 1);
                // If a write spans many granules (large aggregate copy), scan
                // the live keys directly to avoid walking thousands of empty granules.
                if (g1 - g0 >= 16) {
                    for (size_t word = 0; word < nwords; ++word) {
                        uint64_t bits = live[word];
                        uint32_t bit = 0;
                        while (bits) {
                            if (bits & 1u) {
                                uint32_t k = uint32_t(word * 64 + bit);
                                if (w.lo < keys[k].hi && keys[k].lo < w.hi)
                                    bit_set(stale, k);
                            }
                            bits >>= 1;
                            ++bit;
                        }
                    }
                } else {
                    for (int64_t g = g0; g <= g1; ++g) {
                        auto git = gran_to_keys.find(g);
                        if (git == gran_to_keys.end()) continue;
                        for (uint32_t k : git->second) {
                            if (bit_get(live, k) && w.lo < keys[k].hi && keys[k].lo < w.hi)
                                bit_set(stale, k);
                        }
                    }
                }
            }

            // 4. Generate facts for tracked ordinary LoadFrames at (b, i).
            while (gpos < gens.size() && gens[gpos].first == i) {
                bit_set(live, gens[gpos].second);
                ++gpos;
            }
        }

        // Terminator uses.
        const uint32_t tidx = uint32_t(blk.instrs.size());
        if (blk.term.kind == TermKind::Branch && blk.term.cond != 0) {
            if (!check_use(blk.term.cond, b, tidx, "term cond")) return false;
        }
        if (blk.term.kind == TermKind::Return && blk.term.ret != 0) {
            if (!check_use(blk.term.ret, b, tidx, "term ret")) return false;
            if (ret_is_pair && !check_use(blk.term.ret + 1, b, tidx, "term ret+1")) return false;
        }

        out_live[b] = live;
        out_stale[b] = stale;

        // Propagate to successors.
        auto push_succ = [&](uint32_t target_id) {
            auto sit = id_to_idx.find(target_id);
            if (sit == id_to_idx.end()) return;
            uint32_t s = sit->second;
            bool ch = union_into(in_live[s], out_live[b]);
            ch |= union_into(in_stale[s], out_stale[b]);
            if (!visited[s] || ch) {
                visited[s] = 1;
                if (!in_queue[s]) {
                    in_queue[s] = 1;
                    worklist.push_back(s);
                }
            }
        };
        if (blk.term.kind == TermKind::Jmp) {
            push_succ(blk.term.target);
        } else if (blk.term.kind == TermKind::Branch) {
            push_succ(blk.term.target);
            push_succ(blk.term.false_target);
        }
    }

    return true;
}

} // namespace ember
