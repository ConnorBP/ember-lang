// ext_opt.cpp — Stage C: the IR optimization passes.
// See ext_opt.hpp for the design. All passes are value-preserving and
// conservative — when in doubt, do not transform.

#include "ext_opt.hpp"

#include "../src/thin_effects.hpp"   // shared effect classification
#include "../src/thin_ir_mutation.hpp" // fresh frame homes (StoreToLoadForward)
#include "../src/thin_ir_ser.hpp"      // IR_MAX_VREGS

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ember::ext_opt {

namespace {

// ─── Side-effect classification ───
// The reference model lives in src/thin_effects.{hpp,cpp}
// (classify_thin_effects / removable_if_result_dead). These helpers are the
// op-level face the DCE/CSE passes consult: they classify a canonical minimal
// instruction for `op` (no frame_off spill, no args) so the result reflects the
// op's intrinsic side effects, NOT any per-instruction spill or interval. The
// passes' own context-sensitive logic (compute_read_slots, instr_reads_off,
// frame_address_taken, compute_used_vregs, the frame-home read-slot
// protections) stays on top of this op-level gate and is the part that
// actually protects frame storage — keep it in step with thin_effects.cpp
// (e.g. an IndexAddr/MakeSlice/FieldAddr frame base publishes [base, 0)).
//
// A pure instr's dst VReg may be removed by DCE if unused, and the instr may
// be CSE'd. A side-effecting instr must never be removed by DCE or coalesced
// by CSE, even if its dst is unused.

bool op_has_side_effect(ThinOp op) {
    ThinInstr probe;
    probe.op = op;
    // dst=1 (a valid vreg) so producers are classified as producers; no
    // frame_off so no implicit spill write is attributed (the op-level gate
    // must NOT depend on per-instruction spill slots — those are handled by
    // the passes' read-slot logic).
    probe.dst = 1;
    probe.meta.width = 8;
    ThinEffectDescriptor d = classify_thin_effects(probe);
    return d.flags.any() || d.aliases_unknown_memory ||
           !d.reads.empty() || !d.writes.empty();
}

bool is_side_effecting(ThinOp op) {
    return op_has_side_effect(op);
}

bool is_pure(ThinOp op) {
    // StoreFrame is not "pure" in the CSE sense (it's a memory write), but it
    // is removable by DCE if the slot is dead. Handle StoreFrame separately.
    return !is_side_effecting(op) && op != ThinOp::StoreFrame;
}

// Is this a foldable integer binary op?
bool is_foldable_int_binop(ThinOp op) {
    switch (op) {
    case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul:
    case ThinOp::And: case ThinOp::Or:  case ThinOp::Xor:
    case ThinOp::Shl: case ThinOp::Shr:
        return true;
    default:
        return false;
    }
}

// The canonical register form of an integer value of type `t`, exactly as the
// emitters' normalize_x9 / the interpreter's normalize_int produce it: a plain
// bool keeps its low byte, a narrow signed int is sign-extended and a narrow
// unsigned int zero-extended from its type's bit width. A value with no
// integer type falls back to `width` bytes (sign-extended unless
// `is_unsigned`).
int type_int_bits(const Type* t) {
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 8;
    case Prim::I16: case Prim::U16: return 16;
    case Prim::I32: case Prim::U32: return 32;
    default: return 64;
    }
}
bool type_is_plain_bool(const Type* t) {
    return t && t->prim == Prim::Bool && !t->is_slice && !t->is_lambda &&
           t->array_len == 0 && t->struct_name.empty() && !t->is_fn_handle;
}
int64_t extend_bits(int64_t v, int bits, bool zero) {
    if (bits <= 0 || bits >= 64) return v;
    const uint64_t mask = (uint64_t(1) << bits) - 1;
    const uint64_t low = uint64_t(v) & mask;
    if (zero) return int64_t(low);
    const uint64_t sign = uint64_t(1) << (bits - 1);
    return int64_t((low ^ sign) - sign);
}
int64_t normalize_int_value(int64_t v, const Type* t, int32_t width, bool is_unsigned) {
    if (type_is_plain_bool(t)) return int64_t(uint64_t(v) & 0xFF);
    if (t && t->is_int() && !t->is_fn_handle && t->struct_name.empty())
        return extend_bits(v, type_int_bits(t), t->is_uint());
    if (t) return v;  // non-integer typed value (pointer, handle, ...): no-op
    if (width == 1 || width == 2 || width == 4)
        return extend_bits(v, width * 8, is_unsigned);
    return v;
}

// Fold a binary int op on two constant operands. Returns true + sets *result.
// Only handles the safe, well-defined cases. Does NOT fold Div/Mod (division
// by zero / INT64_MIN/-1 UB). Respects meta.width / meta.type (the result is
// put in the canonical form the emitters give that type: narrow signed sign-
// extended, narrow unsigned zero-extended) and meta.is_unsigned (for Shr).
// Shift amounts are masked to 0..63 to match x64 shl/shr semantics (the CPU
// masks CL to 0..63) and try_eval_const_i64's `r & 63` — without the mask,
// `a << b` for b >= 64 is C++ undefined behavior and would let ConstProp fold
// a `7 << 64` to an arbitrary value instead of the `7 << 0 = 7` the
// tree-walker produces.
//
// Shr is the one folded op whose result depends on the operand's bits ABOVE
// the width: the emitters shift the operand in its canonical (extended) form,
// so the fold extends it first. A raw out-of-range narrow constant (the
// frontend emits `ConstInt 2147483648 type=i32` for an i32 enum sum) used to
// fold `>> 24` to 128 where the unoptimized code computes -128 (PASSES-R1).
bool fold_int_binop(ThinOp op, int64_t a, int64_t b, int32_t width,
                    bool is_unsigned, const Type* type, int64_t* result) {
    int64_t r = 0;
    switch (op) {
    case ThinOp::Add: r = int64_t(uint64_t(a) + uint64_t(b)); break;
    case ThinOp::Sub: r = int64_t(uint64_t(a) - uint64_t(b)); break;
    case ThinOp::Mul: r = int64_t(uint64_t(a) * uint64_t(b)); break;
    case ThinOp::And: r = a & b; break;
    case ThinOp::Or:  r = a | b; break;
    case ThinOp::Xor: r = a ^ b; break;
    case ThinOp::Shl: r = static_cast<int64_t>(uint64_t(a) << (uint64_t(b) & 63u)); break;
    case ThinOp::Shr: {
        a = normalize_int_value(a, type, width, is_unsigned);
        int sh = int(uint64_t(b) & 63u);
        if (is_unsigned) r = int64_t(uint64_t(a) >> sh);
        else {
            uint64_t ur = uint64_t(a) >> sh;
            if (sh != 0 && a < 0) ur |= ~((1ULL << (64 - sh)) - 1);
            r = static_cast<int64_t>(ur);
        }
        break;
    }
    default:
        return false;
    }
    *result = normalize_int_value(r, type, width, false);
    return true;
}

// Count total instrs in a function.
size_t count_instrs(const ThinFunction& f) {
    size_t n = 0;
    for (const auto& blk : f.blocks) n += blk.instrs.size();
    return n;
}

// Does the function contain any Tier 4 exception op? A throw (from a Throw or
// from any call inside a try region) longjmps to the catch block named by a
// TryCatch's meta.slot. Those implicit edges are NOT terminator edges, so any
// pass whose soundness depends on the terminator CFG (dominators, natural
// loops, induction proofs, cross-block value numbering) must either model
// them or decline the function. The loop/dominance passes decline.
bool function_has_exception_op(const ThinFunction& f) {
    for (const auto& blk : f.blocks)
        for (const auto& in : blk.instrs)
            if (in.op == ThinOp::TryCatch || in.op == ThinOp::CatchCleanup ||
                in.op == ThinOp::CatchEntry || in.op == ThinOp::Throw)
                return true;
    return false;
}

// Does `in` define a two-word pair (slice {ptr,len} or lambda {slot,env})?
// The pair occupies dst AND dst+1 (dst+1 has no explicit defining instruction).
bool defines_pair(const ThinInstr& in) { return thin_defines_pair(in); }

// For every VReg, the indices of the blocks that USE it (src1/src2/args,
// CopyBytes' dest-pointer dst, terminator cond/ret).
std::unordered_map<VReg, std::vector<size_t>> compute_vreg_use_blocks(const ThinFunction& f) {
    std::unordered_map<VReg, std::vector<size_t>> uses;
    auto add = [&](VReg v, size_t b) {
        if (v == 0) return;
        auto& list = uses[v];
        if (list.empty() || list.back() != b) list.push_back(b);
    };
    for (size_t b = 0; b < f.blocks.size(); ++b) {
        const ThinBlock& blk = f.blocks[b];
        for (const ThinInstr& in : blk.instrs) {
            add(in.src1, b);
            add(in.src2, b);
            for (VReg a : in.args) add(a, b);
            if (in.op == ThinOp::CopyBytes) add(in.dst, b);
        }
        add(blk.term.cond, b);
        add(blk.term.ret, b);
    }
    return uses;
}

// Number of definitions of every VReg across the whole function (non-SSA IR:
// the lowerer defines a ternary result in both arms and an &&/|| result in two
// blocks). A pair-producing instruction also defines dst+1.
std::unordered_map<VReg, unsigned> count_vreg_definitions(const ThinFunction& f) {
    std::unordered_map<VReg, unsigned> defs;
    for (const auto& blk : f.blocks)
        for (const auto& in : blk.instrs) {
            if (in.dst == 0 || in.op == ThinOp::CopyBytes) continue;
            ++defs[in.dst];
            if (defines_pair(in)) ++defs[in.dst + 1];
        }
    return defs;
}

// Compute the set of VRegs that are USED anywhere in the function (as src1,
// src2, args, term.cond, term.ret). CopyBytes is special: its `dst` field holds
// a dest-pointer VReg that is READ (not produced) — copy_frame_vptr /
// copy_global_vptr set in.dst to the runtime dest ptr. Without this, DCE would
// remove the LoadFrame that produces the hidden return pointer, leaving
// CopyBytes reading an undefined VReg (a crash).
//
// Two-word values: a slice {ptr,len} or lambda {slot,env} occupies VRegs v and
// v+1, but most consumers name only v. The emitters read v+1 implicitly for a
// pair operand (see pair_operand_words), so v+1 is USED even with no explicit
// reference — DCE must keep its definition, and CSE/GVN must not replace it.
bool is_pair_type(const Type* t) { return t && (t->is_slice || t->is_lambda); }

// The type the emitters associate with each VReg (vregs[v].type): the
// defining instruction's meta.type, or ret_type for a call.
std::unordered_map<VReg, const Type*> compute_vreg_def_types(const ThinFunction& f) {
    std::unordered_map<VReg, const Type*> types;
    for (const auto& blk : f.blocks)
        for (const auto& in : blk.instrs) {
            if (in.dst == 0 || in.op == ThinOp::CopyBytes) continue;
            const bool call = in.op == ThinOp::CallNative || in.op == ThinOp::CallScript ||
                              in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule;
            const Type* t = call ? in.ret_type : in.meta.type;
            if (in.op == ThinOp::MakeSlice || in.op == ThinOp::ConstStringRef ||
                in.op == ThinOp::StringDecrypt)
                t = t ? t : in.meta.type;
            types[in.dst] = t;
        }
    return types;
}

// ─── Byte spans of direct frame accesses ───
// The lowering writes aggregates with EXACT-WIDTH chunk stores (zero-fill,
// for-each element copies, copy_addr_to_frame: 8/4/2/1-byte StoreFrames with
// field_off == 1) whose offsets need not line up with the field offsets a
// later load uses: `let mut s: S;` (S = {a: u8, b: i64}) zero-fills with an
// 8-byte chunk at s and a 1-byte chunk at s+8, and `s.b` loads 8 bytes at
// s+1. Every frame-slot analysis therefore compares byte RANGES, never bare
// offsets. A store's span is what the emitters write at meta.frame_off
// (thin_emit_arm64 / thin_emit / thin_interp StoreFrame, src2 == 0):
//   float (meta.type, else the source's type)  f32: 4, f64: 8 (any flag)
//   slice / lambda pair                        16
//   exact-width store (field_off != 0)         meta.width
//   ordinary scalar store                      8
// The emitters take the value type from meta.type, else from the source
// VReg's defining instruction; a defined VReg with no type is stored as an
// integer. When the source has no definition in this function the type is
// unknown and the span is bounded: at most 16, at least 4 (or the exact width
// when smaller).
using DefTypes = std::unordered_map<VReg, const Type*>;

// Sets *ty to the stored value's type (nullptr = untyped integer). Returns
// false when it cannot be determined.
bool store_value_type_known(const ThinInstr& in, const DefTypes& def_types,
                            const Type** ty) {
    if (in.meta.type) { *ty = in.meta.type; return true; }
    auto it = def_types.find(in.src1);
    if (it == def_types.end()) { *ty = nullptr; return false; }
    *ty = it->second;
    return true;
}
const Type* store_value_type(const ThinInstr& in, const DefTypes& def_types) {
    const Type* ty = nullptr;
    store_value_type_known(in, def_types, &ty);
    return ty;
}
int32_t int_store_span(const ThinInstr& in, int32_t cap) {
    return in.meta.field_off != 0 ? std::max(1, std::min(cap, in.meta.width)) : 8;
}
// Upper bound of the bytes a direct StoreFrame writes (readers must assume it
// may have written all of them).
int32_t frame_store_span_max(const ThinInstr& in, const DefTypes& def_types) {
    const Type* ty = nullptr;
    if (!store_value_type_known(in, def_types, &ty)) return 16;
    if (ty && ty->is_float()) return ty->prim == Prim::F32 ? 4 : 8;
    if (ty && is_pair_type(ty)) return 16;
    return int_store_span(in, 16);
}
// Lower bound of the bytes a direct StoreFrame certainly writes (a store may
// only make an earlier store dead when it certainly overwrites all of it).
int32_t frame_store_span_min(const ThinInstr& in, const DefTypes& def_types) {
    const Type* ty = nullptr;
    if (!store_value_type_known(in, def_types, &ty))
        return in.meta.field_off != 0 ? std::max(1, std::min(4, in.meta.width)) : 4;
    if (ty && ty->is_float()) return ty->prim == Prim::F32 ? 4 : 8;
    if (ty && is_pair_type(ty)) return 16;
    return int_store_span(in, 8);
}
// Upper bound of the bytes an ORDINARY LoadFrame (src1 == 0) reads at
// meta.frame_off: the emitters load a pair as two words and every scalar as a
// full 8-byte cell (then normalize), an f32 as 4 bytes.
int32_t frame_load_span(const ThinInstr& in) {
    const Type* ty = in.meta.type;
    if (!ty || is_pair_type(ty)) return 16;
    // An aggregate-typed load names the aggregate's base: assume it may read
    // everything from there up to the frame top.
    if (!ty->struct_name.empty() || ty->array_len > 0)
        return std::max<int32_t>(16, in.meta.frame_off < 0 ? -in.meta.frame_off : 16);
    return 8;
}
// Bytes a load of type `ty` needs for its (normalized) value: the low
// int_bits/8 bytes of an integer/bool, 4 for f32, 16 for a pair, else 8.
int32_t frame_value_bytes(const Type* ty) {
    if (!ty) return 16;
    if (is_pair_type(ty)) return 16;
    if (ty->is_float()) return ty->prim == Prim::F32 ? 4 : 8;
    if (type_is_plain_bool(ty)) return 1;
    if (ty->is_int() && !ty->is_fn_handle) return type_int_bits(ty) / 8;
    return 8;
}
bool byte_ranges_overlap(int64_t a, int64_t a_len, int64_t b, int64_t b_len) {
    return a_len > 0 && b_len > 0 && a < b + b_len && b < a + a_len;
}

// Calls fn(base) for every operand of `in` that the emitters read as a PAIR
// {base, base+1}: the source of a slice/lambda Move / StoreFrame / StoreAddr /
// StoreGlobal / aggregate-field init (type = meta.type, else the source's def
// type), a pair-typed call argument, and a slice IndexAddr base.
template <typename Fn>
void pair_operand_words(const ThinInstr& in,
                        const std::unordered_map<VReg, const Type*>& def_types,
                        Fn&& fn) {
    auto def_type = [&](VReg v) -> const Type* {
        auto it = def_types.find(v);
        return it == def_types.end() ? nullptr : it->second;
    };
    switch (in.op) {
    case ThinOp::Move: case ThinOp::StoreFrame: case ThinOp::StoreAddr:
    case ThinOp::StoreGlobal: case ThinOp::StructLitInit: case ThinOp::ArrayLitInit:
        if (in.src1 != 0 &&
            is_pair_type(in.meta.type ? in.meta.type : def_type(in.src1)))
            fn(in.src1);
        break;
    case ThinOp::IndexAddr:
        if (in.src1 != 0 && is_pair_type(def_type(in.src1))) fn(in.src1);
        break;
    case ThinOp::CallNative: case ThinOp::CallScript:
    case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
        for (size_t i = 0; i < in.args.size(); ++i) {
            const Type* t = i < in.arg_types.size() ? in.arg_types[i] : def_type(in.args[i]);
            if (in.args[i] != 0 && is_pair_type(t)) fn(in.args[i]);
        }
        break;
    default:
        break;
    }
}

// Every VReg that participates in a pair operand (as base or as the implicit
// second word), including a pair-typed function return value.
std::unordered_set<VReg> compute_pair_words(const ThinFunction& f) {
    const auto def_types = compute_vreg_def_types(f);
    std::unordered_set<VReg> words;
    auto add = [&](VReg base) { words.insert(base); words.insert(base + 1); };
    for (const auto& blk : f.blocks) {
        for (const auto& in : blk.instrs) pair_operand_words(in, def_types, add);
        if (blk.term.ret != 0 && is_pair_type(f.ret_type)) add(blk.term.ret);
    }
    return words;
}

std::unordered_set<VReg> compute_used_vregs(const ThinFunction& f) {
    std::unordered_set<VReg> used;
    for (const auto& blk : f.blocks) {
        for (const auto& in : blk.instrs) {
            if (in.src1) used.insert(in.src1);
            if (in.src2) used.insert(in.src2);
            for (VReg a : in.args) if (a) used.insert(a);
            // CopyBytes reads its dst VReg as a dest pointer (copy_frame_vptr /
            // copy_global_vptr). The copy_frame_global sentinel lives in src1
            // (not dst), so dst is always a real VReg here when non-zero.
            if (in.op == ThinOp::CopyBytes && in.dst != 0) used.insert(in.dst);
        }
        if (blk.term.cond) used.insert(blk.term.cond);
        if (blk.term.ret)  used.insert(blk.term.ret);
    }
    // Implicit second words of pair operands.
    for (VReg v : compute_pair_words(f)) used.insert(v);
    return used;
}

// VRegs with any REGISTER-ONLY definition: the emitters keep an IndexAddr /
// MakeSlice result (whose frame_off is a lea base, not a home), and a FieldAddr
// or pair result with frame_off == 0, only in scratch registers. Extending such
// a value's live range (forwarding a later load to it, renaming a homed copy
// to it) makes the consumer read a clobbered register. Mirrors
// ThinIRMutation's split legality rule (thin_ir_mutation.cpp).
std::unordered_set<VReg> compute_register_only_vregs(const ThinFunction& f) {
    std::unordered_set<VReg> out;
    for (const auto& blk : f.blocks)
        for (const auto& in : blk.instrs) {
            if (!thin_result_is_register_only(in)) continue;
            out.insert(in.dst);
            if (thin_defines_pair(in)) out.insert(in.dst + 1);
        }
    return out;
}

// A struct-by-value call argument is encoded as a v0 sentinel plus its source
// frame offset. Calls read that storage even though no explicit LoadFrame is
// present in the IR. Struct Type nodes do not carry their layout byte size, so
// conservatively treat stores from the struct base toward rbp as reads. This
// may retain an unrelated earlier local store, but cannot remove a live one.
// args[0] of a struct-returning call is the hidden return DESTINATION and must
// not be treated as an input.
// `span` is the byte length of the stored range starting at `off`: a range
// that ends above the struct base overlaps the copied struct.
bool is_byval_struct_type(const Type* t) {
    return t && t->prim == Prim::Void && !t->struct_name.empty() &&
           !t->is_slice && !t->is_lambda && !t->is_fn_handle && t->array_len == 0;
}

bool call_reads_frame_off(const ThinInstr& in, int32_t off, int32_t span = 8) {
    switch (in.op) {
    case ThinOp::CallNative: case ThinOp::CallScript:
    case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
        break;
    default:
        return false;
    }
    const bool ret_agg = is_byval_struct_type(in.ret_type) ||
                         (in.ret_type && in.ret_type->array_len > 0);
    const size_t first = ret_agg ? 1 : 0;
    for (size_t i = first; i < in.args.size(); ++i) {
        const int32_t arg_off = i < in.arg_frame_offs.size() ? in.arg_frame_offs[i] : -1;
        const Type* arg_ty = i < in.arg_types.size() ? in.arg_types[i] : nullptr;
        if (in.args[i] == 0 && arg_off != -1 &&
            (!arg_ty || is_byval_struct_type(arg_ty) || arg_ty->array_len > 0) &&
            int64_t(off) + int64_t(std::max(span, 1)) > int64_t(arg_off))
            return true;
    }
    return false;
}

bool is_frame_alias_barrier(const ThinInstr& in);

// Does `in` materialize the ADDRESS of frame storage into a VReg? Such an
// address escapes the exact-offset slot model: later computed loads
// (LoadFrame src1 != 0), computed stores, slices and calls reach the storage
// through it. The emitters compute:
//   IndexAddr src1==0, non-global : x29/rbp + frame_off + index*width
//                                   (frame_off = local fixed-array BASE)
//   MakeSlice non-global          : ptr = x29/rbp + frame_off (backing base)
//   FieldAddr                     : x29/rbp + frame_off + field_off (the
//                                   emitters ignore src1; by-ref captures and
//                                   stack lambda envs use frame_off=0 +
//                                   field_off = the local's offset)
// Element/field storage grows UPWARD from the base, so *lowest receives the
// lowest rbp offset the escaped address can reach.
bool frame_address_taken(const ThinInstr& in, int64_t* lowest) {
    switch (in.op) {
    case ThinOp::IndexAddr:
        if (in.src1 != 0 || in.meta.base_kind == AbsFixup::GlobalsBase)
            return false;
        *lowest = in.meta.frame_off;
        return true;
    case ThinOp::MakeSlice:
        if (in.meta.base_kind == AbsFixup::GlobalsBase) return false;
        *lowest = in.meta.frame_off;
        return true;
    case ThinOp::FieldAddr:
        *lowest = int64_t(in.meta.frame_off) + int64_t(in.meta.field_off);
        return true;
    default:
        return false;
    }
}

// Could storage whose address escaped at `lowest` (see frame_address_taken)
// cover the `span`-byte frame range at `off`? Any range that ends above the
// base may be an element/field of the escaped aggregate.
bool escaped_frame_covers(int64_t lowest, int32_t off, int32_t span = 8) {
    return int64_t(off) + int64_t(std::max(span, 1)) > lowest;
}

// Compute the set of frame_off values that are READ by any LoadFrame,
// CopyBytes, FieldAddr, or struct-by-value call argument. CopyBytes reads a byte
// range, and packed struct fields can begin at non-word-aligned offsets (for
// example three i32 fields at base, base+4, base+8). Test the actual StoreFrame
// offsets against that range rather than stepping through it eight bytes at a
// time; the old word-stepping logic missed packed fields and let constprop/DCE
// delete their initializers before a struct return copy.
//
// A frame address taken by IndexAddr/MakeSlice/FieldAddr (frame_address_taken)
// is read later through computed LoadFrames, slices and calls, none of which
// names the element slots. Every stored slot at or above the escaped base is
// therefore a read slot. Without this, DCE and ConstProp's dead sweep deleted
// every element StoreFrame of a call-free `let a: i64[4] = [...]; a[i]`, and
// the in-bounds read returned stale host stack words (pointers included).
//
// The result holds (a) every StoreFrame offset whose stored BYTE RANGE some
// reader overlaps (a StoreFrame at X is live iff X is in the set) and (b)
// every direct LoadFrame / CopyBytes / FieldAddr offset (CSE/GVN's "this
// spill home has an explicit reader" test). Reader and store ranges are
// compared by overlap (frame_store_span_max / frame_load_span), never by
// exact start offset: exact-width chunk stores and field loads need not
// start at the same byte (PASSES R2, R3).
std::unordered_set<int32_t> compute_read_slots(const ThinFunction& f) {
    const DefTypes def_types = compute_vreg_def_types(f);
    // Every direct StoreFrame offset with the LARGEST span stored there (an
    // over-approximation: a larger span only adds readers).
    std::unordered_map<int32_t, int32_t> stored;
    for (const auto& blk : f.blocks)
        for (const auto& in : blk.instrs)
            if (in.op == ThinOp::StoreFrame && in.src2 == 0) {
                int32_t& span = stored[in.meta.frame_off];
                span = std::max(span, frame_store_span_max(in, def_types));
            }

    std::unordered_set<int32_t> read;
    auto read_range = [&](int64_t begin, int64_t len) {
        for (const auto& [off, span] : stored)
            if (byte_ranges_overlap(off, span, begin, len)) read.insert(off);
    };
    for (const auto& blk : f.blocks) {
        for (const auto& in : blk.instrs) {
            // An ordinary load reads [off, off + 8|16): every store whose
            // bytes it covers is read, not only one that starts at `off`
            // (PASSES R2: the zero-fill / for-each chunk at s feeds `s.b` at
            // s+1).
            if (in.op == ThinOp::LoadFrame && in.src1 == 0) {
                read.insert(in.meta.frame_off);
                read_range(in.meta.frame_off, frame_load_span(in));
            }
            if (in.op == ThinOp::CopyBytes || in.op == ThinOp::FieldAddr) {
                read.insert(in.meta.frame_off);
                read_range(in.meta.frame_off, 1);
            }
            if (is_frame_alias_barrier(in))
                for (const auto& entry : stored) read.insert(entry.first);
            int64_t escaped_base = 0;
            if (frame_address_taken(in, &escaped_base)) {
                for (const auto& [off, span] : stored)
                    if (escaped_frame_covers(escaped_base, off, span)) read.insert(off);
            }
            if (in.op == ThinOp::CopyBytes && in.meta.len > 0)
                read_range(in.meta.field_off, in.meta.len);
            for (const auto& [off, span] : stored)
                if (call_reads_frame_off(in, off, span)) read.insert(off);
        }
    }
    return read;
}

// Does `in` READ any byte of the frame range [off, off + span)? Used by DSE's
// intra-block dead-store scan to keep a pending store alive when a reader
// appears between it and a later overwrite. Mirrors compute_read_slots's
// conservative, byte-range reader set: an ordinary LoadFrame reads
// [frame_off, +8|16); CopyBytes reads its SOURCE range (and conservatively its
// destination base); a struct-by-value call reads its source struct; an
// address-taking op (IndexAddr / MakeSlice / FieldAddr) publishes the storage
// at and above its base; a computed load may read any address-taken slot.
bool instr_reads_range(const ThinInstr& in, int32_t off, int32_t span) {
    if (is_frame_alias_barrier(in)) return true;
    // A computed load reads through an address VReg that may point at any
    // address-taken frame slot (an array element, slice backing, env cell).
    if (in.op == ThinOp::LoadFrame && in.src1 != 0) return true;
    // Taking a frame address publishes the storage at and above the base.
    int64_t escaped_base = 0;
    if (frame_address_taken(in, &escaped_base) &&
        escaped_frame_covers(escaped_base, off, span))
        return true;
    if (in.op == ThinOp::LoadFrame)
        return byte_ranges_overlap(off, span, in.meta.frame_off, frame_load_span(in));
    if (in.op == ThinOp::FieldAddr)
        return byte_ranges_overlap(off, span, in.meta.frame_off, 1);
    if (in.op == ThinOp::CopyBytes) {
        // conservative: dest (meta.frame_off, when frame-relative) counts as a read
        if (byte_ranges_overlap(off, span, in.meta.frame_off, 1)) return true;
        // source range [field_off, field_off + len) feeds the copy.
        return byte_ranges_overlap(off, span, in.meta.field_off, in.meta.len);
    }
    return call_reads_frame_off(in, off, span);
}

// Does `in` WRITE frame offset `off` (other than via StoreFrame, which the
// callers handle directly)? Used by StoreToLoadForward to kill a pending
// store-to-load forward when an intervening instruction writes the slot
// (so a later LoadFrame must re-read the slot, not forward the stale
// StoreFrame's value). CopyBytes writes its DEST range
// [meta.frame_off, meta.frame_off + meta.len) when the dest is
// frame-relative (in.dst == 0 and not global-backed). StoreFrame is handled
// by the caller's own tracking. Other instrs don't write frame slots.
//
// The CopyBytes case is the one StoreToLoadForward previously MISSED: a
// StoreFrame to X, then a CopyBytes whose dest range covers X, then a
// LoadFrame of X — the forward wrongly delivered the StoreFrame's value
// instead of the bytes the CopyBytes wrote (hand-built IR repro confirmed
// the LoadFrame was rewritten to a Move of the stale StoreFrame src).
// Operations whose address/range cannot be represented by the exact-offset
// frame-slot maps used by ConstProp, Forward, and DSE. They conservatively may
// read or write every tracked frame slot. A StoreFrame with src2 != 0 is an
// indirect [src2 + frame_off] store, not a write to the local frame offset.
bool is_frame_alias_barrier(const ThinInstr& in) {
    if (in.op == ThinOp::StoreFrame && in.src2 != 0) return true;
    switch (in.op) {
    case ThinOp::CopyBytes:
    case ThinOp::CallNative:
    case ThinOp::CallScript:
    case ThinOp::CallIndirect:
    case ThinOp::CallCrossModule:
    case ThinOp::StoreAddr:
    case ThinOp::StructLitInit:
    case ThinOp::ArrayLitInit:
    // Tier 4 try/catch/throw: opaque control-flow barriers. They read/write
    // the per-context catch stack + may longjmp across frames, so a pass's
    // frame-slot alias map must flush across them (a tracked frame slot may
    // be read by a catch body reached via longjmp with no intervening store).
    case ThinOp::TryCatch:
    case ThinOp::CatchCleanup:
    case ThinOp::CatchEntry:
    case ThinOp::Throw:
        return true;
    default:
        return false;
    }
}

bool instr_writes_off(const ThinInstr& in, int32_t off) {
    auto overlaps = [off](int32_t begin, int32_t bytes) {
        // slot_const tracks scalar slots without a separate width. Treat each
        // tracked slot as the backend's full eight-byte frame cell so partial,
        // packed, or unaligned writes invalidate it too.
        return bytes > 0 && begin < off + 8 && off < begin + bytes;
    };
    if (in.op == ThinOp::CopyBytes) {
        // Dest is frame-relative when in.dst == 0 (no dest vreg) and the dest
        // side is not global-backed. copy_frame_frame / copy_global_frame set
        // meta.frame_off = dst_off; copy_frame_vptr / copy_global_vptr set
        // in.dst to a vreg (dest is [vreg+0], not a frame slot).
        return in.dst == 0 && overlaps(in.meta.frame_off, in.meta.len);
    }
    if (in.op == ThinOp::StoreFrame) {
        if (in.src2 != 0) return false;  // computed store: an alias barrier
        // The emitters write `width` bytes only for an exact-width packed
        // field store (field_off == 1); an ordinary store writes the full
        // 8-byte cell, a pair store 16 bytes (an untyped store is assumed to
        // be a pair, conservatively).
        int32_t span = 8;
        if (in.meta.field_off != 0) span = std::max(in.meta.width, 1);
        else if (!in.meta.type || is_pair_type(in.meta.type)) span = 16;
        return overlaps(in.meta.frame_off, span);
    }
    if (in.op == ThinOp::StructLitInit || in.op == ThinOp::ArrayLitInit)
        return overlaps(in.meta.frame_off + in.meta.field_off,
                        std::max(in.meta.width, 1));
    if (in.op == ThinOp::StringDecrypt)
        return overlaps(in.meta.data_temp_off, in.meta.len) ||
               overlaps(in.meta.frame_off, 16);
    // An indirect store can alias any address-taken frame slot.
    if (in.op == ThinOp::StoreAddr) return true;

    // Most value producers with a frame_off implicitly pin their result to
    // that frame slot. An ordinary LoadFrame instead READS frame_off; only a
    // computed-address load (src1 != 0) uses it as a result spill slot.
    if (in.dst != 0 && in.meta.frame_off != 0 &&
        (in.op != ThinOp::LoadFrame || in.src1 != 0) &&
        in.op != ThinOp::IndexAddr && in.op != ThinOp::MakeSlice) {
        // A pair (slice/lambda) result home is 16 bytes: a slice/lambda call
        // result or a computed pair load (src1 != 0) with frame_off writes
        // [frame_off, frame_off + 16) (RC29). A scalar home is a full 8-byte
        // cell whatever meta.width says (the emitters spill the whole
        // register; an i32/u8 result's width must not shrink the interval).
        // (IndexAddr/MakeSlice frame_off is a lea base, not a home: they
        // write nothing.)
        if (defines_pair(in)) return overlaps(in.meta.frame_off, 16);
        return overlaps(in.meta.frame_off, std::max<int32_t>(8, in.meta.width));
    }
    return false;
}

// R3 / RV13 (F121, RC25): the frame range(s) the emitters home each VReg's
// value at. An ordinary LoadFrame (src1 == 0) leaves its value AT the
// variable's (mutable) slot; every other homed producer pins its result to
// meta.frame_off (an IndexAddr / MakeSlice / FieldAddr frame_off is a lea
// base, a CopyBytes dst a destination pointer: not homes). A pair value's
// home is 16 bytes. Over-approximating (e.g. a struct-returning call's
// frame_off) only makes forward / copyprop skip a site.
//
// Why it matters: when a value is still live after another instruction writes
// its home, the emitters (plan_frame, F121) give it an extra 8/16-byte
// PRIVATE home below the lowered frame. A ThinIRMutation's frame budget
// (thin_max_pass_frame_depth: the cap minus THIN_PASS_BACKEND_FRAME_RESERVE
// and thin_known_emitter_homes, which includes thin_estimated_private_homes)
// counts the private homes that exist when the mutation is constructed, and
// split_block charges the ones a split creates. It does NOT count a home a
// pass creates by extending a value's live range inside the pass: forward
// turning `LoadFrame a` into a Move of the VReg stored to `a` (whose home is
// `x`'s slot) after `x = x + 1`, or copyprop renaming a later use to that root.
// Before RV13 that made a function just under THIN_MAX_FRAME_BYTES fail to
// compile under --passes forward and the light / balanced / heavy profiles
// while it compiles without passes. forward and copyprop therefore never
// extend a value past a write of its home.
struct ValueHome { int32_t off; int32_t span; };
using ValueHomes = std::unordered_map<VReg, std::vector<ValueHome>>;

ValueHomes compute_value_homes(const ThinFunction& f) {
    ValueHomes homes;
    for (const auto& blk : f.blocks)
        for (const auto& in : blk.instrs) {
            if (in.dst == 0 || in.meta.frame_off == 0) continue;
            switch (in.op) {
            case ThinOp::CopyBytes: case ThinOp::IndexAddr:
            case ThinOp::MakeSlice: case ThinOp::FieldAddr:
                continue;
            default: break;
            }
            const bool pair = defines_pair(in) || is_pair_type(in.meta.type);
            homes[in.dst].push_back({in.meta.frame_off, pair ? 16 : 8});
        }
    return homes;
}

bool is_call_instr(const ThinInstr& in) {
    return in.op == ThinOp::CallNative || in.op == ThinOp::CallScript ||
           in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule;
}

// Does `in` write (part of) a frame home of `v`? Direct frame writes as
// instr_writes_off models them (exact stores, CopyBytes / aggregate-init
// destinations, producer homes, StoreAddr conservatively), plus a call's
// hidden struct-return destination (args[0] == 0, arg_frame_offs[0] the
// destination base; its size is not known here, so everything from the base
// up to the frame top counts).
bool writes_value_home(const ThinInstr& in, const ValueHomes& homes, VReg v) {
    if (v == 0) return false;
    auto it = homes.find(v);
    if (it == homes.end()) return false;
    int64_t sret_base = 0;
    if (is_call_instr(in) && !in.args.empty() && in.args[0] == 0 &&
        !in.arg_frame_offs.empty() && in.arg_frame_offs[0] != -1 &&
        in.arg_frame_offs[0] < 0)
        sret_base = in.arg_frame_offs[0];
    for (const ValueHome& h : it->second) {
        if (instr_writes_off(in, h.off)) return true;
        if (h.span > 8 && instr_writes_off(in, h.off + 8)) return true;
        if (sret_base != 0 && int64_t(h.off) + h.span > sret_base) return true;
    }
    return false;
}

// Producer-Home Rule, forward half. Renaming the uses of `old_vreg` (from
// instrs[from] on, up to the first definition of either name, plus the
// terminator when `term_use`) to `new_vreg` makes every renamed use read
// `new_vreg`, whose frame home the emitters read. When an instruction between
// the merge point and a renamed use writes that home (the lowering zeroes a
// GC-rooted spill home right after the value's last use), the use would read
// the cleared cell: the merge must be declined. An instruction that both
// reads and writes (a use and its own home write) reads before it writes.
// Shared by CSE and GVN.
bool rename_reads_cleared_home(const std::vector<ThinInstr>& instrs, size_t from,
                               VReg old_vreg, VReg new_vreg, bool term_use,
                               const ValueHomes& homes) {
    if (homes.find(new_vreg) == homes.end()) return false;
    bool written = false;
    size_t i = from;
    for (; i < instrs.size(); ++i) {
        const ThinInstr& use = instrs[i];
        // replace_uses stops before an instruction defining either name.
        if (use.dst == old_vreg || use.dst == new_vreg) return false;
        bool uses = use.src1 == old_vreg || use.src2 == old_vreg;
        for (VReg arg : use.args)
            if (arg == old_vreg) uses = true;
        if (uses && written) return true;
        if (writes_value_home(use, homes, new_vreg)) written = true;
    }
    return term_use && written;
}

} // namespace

// ═══════════════════════════════════════════════════════════════════════════
// ConstPropPass: constant folding + frame-slot const-prop + dead-constant elim
// ═══════════════════════════════════════════════════════════════════════════

EmberPreserved ConstPropPass::run(ThinFunction& f, EmberAnalysisManager&) {
    size_t before = count_instrs(f);
    bool changed = false;

    // Per-block constant tracking (local — no inter-block propagation, safe
    // for loops since the loop body block starts fresh).
    struct ConstVal { bool valid; int64_t i; };
    // A slot fact also records how many bytes the defining write certainly
    // stored at frame_off: an exact-width (packed field / chunk) store only
    // determines a load that needs no more bytes than that.
    struct SlotVal { bool valid; int64_t i; int32_t span; };
    const DefTypes def_types = compute_vreg_def_types(f);
    for (auto& blk : f.blocks) {
        std::unordered_map<VReg, ConstVal> vreg_const;     // VReg → known constant
        std::unordered_map<int32_t, SlotVal> slot_const;   // frame_off → known constant

        auto get_vreg_const = [&](VReg v) -> ConstVal {
            auto it = vreg_const.find(v);
            if (it != vreg_const.end()) return it->second;
            return {false, 0};
        };

        for (auto& in : blk.instrs) {
            // Kill constants before processing every write, not just explicit
            // StoreFrame. Thin lowering frame-backs many producer results via
            // meta.frame_off, and aggregate/indirect writes can alias a tracked
            // slot. Unknown calls, copies, and computed stores invalidate the
            // complete exact-offset model; known writes invalidate overlaps.
            if (is_frame_alias_barrier(in)) {
                slot_const.clear();
            } else {
                for (auto it = slot_const.begin(); it != slot_const.end(); ) {
                    if (instr_writes_off(in, it->first)) it = slot_const.erase(it);
                    else ++it;
                }
            }
            switch (in.op) {
            case ThinOp::ConstInt:
                vreg_const[in.dst] = {true, in.imm.i};
                // ConstInt also stores to its own frame slot (meta.frame_off),
                // a full 8-byte cell.
                if (in.meta.frame_off != 0)
                    slot_const[in.meta.frame_off] = {true, in.imm.i, 8};
                break;
            case ThinOp::ConstBool:
                vreg_const[in.dst] = {true, in.imm.i};
                if (in.meta.frame_off != 0)
                    slot_const[in.meta.frame_off] = {true, in.imm.i, 8};
                break;
            case ThinOp::StoreFrame: {
                // src2==0 is an exact local slot. A computed store was handled
                // as a full alias barrier above and cannot establish a fact.
                if (in.src2 != 0) break;
                ConstVal v = get_vreg_const(in.src1);
                const Type* ty = store_value_type(in, def_types);
                if (v.valid && !(ty && (ty->is_float() || is_pair_type(ty))))
                    slot_const[in.meta.frame_off] =
                        {true, v.i, frame_store_span_min(in, def_types)};
                else
                    slot_const.erase(in.meta.frame_off);
                break;
            }
            case ThinOp::LoadFrame: {
                // LoadFrame dst=vN off=X: if slot X is constant, mark vN — only
                // when the tracked write covers every byte the load's value
                // needs, and in the canonical form the load's type gives it
                // (an exact-width store wrote only the low bytes). A computed
                // load (src1 != 0) reads through a pointer: never a slot fact.
                const Type* lty = in.meta.type;
                auto it = in.src1 == 0 ? slot_const.find(in.meta.frame_off)
                                       : slot_const.end();
                if (it != slot_const.end() && it->second.valid && lty &&
                    !lty->is_float() && !is_pair_type(lty) &&
                    it->second.span >= frame_value_bytes(lty)) {
                    vreg_const[in.dst] = {true, normalize_int_value(
                        it->second.i, lty, in.meta.width, in.meta.is_unsigned != 0)};
                } else {
                    vreg_const.erase(in.dst);
                }
                break;
            }
            case ThinOp::Move: {
                // Move dst=vN src1=vM: propagate constant.
                ConstVal v = get_vreg_const(in.src1);
                if (v.valid) vreg_const[in.dst] = v;
                else         vreg_const.erase(in.dst);
                break;
            }
            default:
                // Binary int ops: fold if both operands are constant.
                if (is_foldable_int_binop(in.op) && in.meta.width != 0) {
                    ConstVal a = get_vreg_const(in.src1);
                    // Operand b: if src2==0, it's the immediate form (imm.i).
                    ConstVal b = (in.src2 == 0)
                        ? ConstVal{true, in.imm.i}
                        : get_vreg_const(in.src2);
                    if (a.valid && b.valid) {
                        // Full fold: both operands constant → ConstInt.
                        int64_t result;
                        if (fold_int_binop(in.op, a.i, b.i, in.meta.width,
                                           in.meta.is_unsigned != 0, in.meta.type, &result)) {
                            in.op = ThinOp::ConstInt;
                            in.imm.i = result;
                            in.src1 = 0;
                            in.src2 = 0;
                            vreg_const[in.dst] = {true, result};
                            if (in.meta.frame_off != 0)
                                slot_const[in.meta.frame_off] = {true, result};
                            changed = true;
                            break;
                        }
                    }
                    // Partial: if src2 is a constant VReg (not immediate form),
                    // convert to immediate form (src2=0, imm.i=constant). This
                    // makes the LoadFrame of the constant dead → removable.
                    if (in.src2 != 0 && b.valid && b.i >= -0x7FFFFFFFLL && b.i <= 0x7FFFFFFFLL) {
                        in.imm.i = b.i;
                        in.src2 = 0;
                        changed = true;
                    }
                    // The dst is not a known constant (unless we folded above).
                    if (in.op != ThinOp::ConstInt)
                        vreg_const.erase(in.dst);
                } else {
                    // Any other producing instr: the dst is not a known constant.
                    if (in.dst) vreg_const.erase(in.dst);
                }
                break;
            }
        }
    }

    // Dead-constant sweep: remove ConstInt/ConstBool/LoadFrame/Move whose dst
    // has zero uses, and dead StoreFrame (slot never read). Iterate to fixpoint.
    auto used = compute_used_vregs(f);
    auto read_slots = compute_read_slots(f);
    bool sweep_changed = true;
    while (sweep_changed) {
        sweep_changed = false;
        for (auto& blk : f.blocks) {
            auto& instrs = blk.instrs;
            for (auto it = instrs.begin(); it != instrs.end(); ) {
                ThinInstr& in = *it;
                bool remove = false;
                if (in.op == ThinOp::StoreFrame) {
                    // Only an exact local slot participates in slot liveness.
                    // Computed stores are indirect observable writes.
                    if (in.src2 == 0 &&
                        read_slots.find(in.meta.frame_off) == read_slots.end())
                        remove = true;
                } else if (is_pure(in.op) && in.dst != 0) {
                    // Dead pure def: dst VReg has no uses.
                    if (used.find(in.dst) == used.end())
                        remove = true;
                }
                if (remove) {
                    // If we remove a StoreFrame, its src1 may become dead.
                    // If we remove a pure def, nothing else changes.
                    it = instrs.erase(it);
                    sweep_changed = true;
                    changed = true;
                    // Recompute used + read_slots (conservative — could be
                    // incremental, but the functions are small).
                    used = compute_used_vregs(f);
                    read_slots = compute_read_slots(f);
                } else {
                    ++it;
                }
            }
        }
    }

    if (changed && count_instrs(f) != before)
        return EmberPreserved::none();
    if (changed)
        return EmberPreserved::none();
    return EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// DeadCodeElimPass: remove dead pure instrs + dead local stores
// ═══════════════════════════════════════════════════════════════════════════

EmberPreserved DeadCodeElimPass::run(ThinFunction& f, EmberAnalysisManager&) {
    bool changed = false;

    auto read_slots = compute_read_slots(f);

    // Iterate to fixpoint: removing a dead def may make its source dead.
    bool iter_changed = true;
    while (iter_changed) {
        iter_changed = false;
        auto used = compute_used_vregs(f);
        read_slots = compute_read_slots(f);

        for (auto& blk : f.blocks) {
            auto& instrs = blk.instrs;
            for (auto it = instrs.begin(); it != instrs.end(); ) {
                ThinInstr& in = *it;
                bool remove = false;
                if (in.op == ThinOp::StoreFrame) {
                    // Computed StoreFrame is an indirect write and cannot be
                    // removed by exact local-slot liveness.
                    if (in.src2 == 0 &&
                        read_slots.find(in.meta.frame_off) == read_slots.end())
                        remove = true;
                } else if (is_pure(in.op) && in.dst != 0) {
                    // Dead pure def: dst VReg unused.
                    if (used.find(in.dst) == used.end())
                        remove = true;
                }
                // NEVER remove side-effecting instrs.
                if (remove) {
                    it = instrs.erase(it);
                    iter_changed = true;
                    changed = true;
                } else {
                    ++it;
                }
            }
        }
    }

    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// SimplifyCFGPass: constant branches, unreachable blocks, trivial merges
// ═══════════════════════════════════════════════════════════════════════════

EmberPreserved SimplifyCFGPass::run(ThinFunction& f, EmberAnalysisManager&) {
    if (f.blocks.empty()) return EmberPreserved::all();

    bool changed = false;

    // Tier 4 catch edges. A catch block is entered ONLY through the longjmp a
    // Throw performs to block_labels[TryCatch.meta.slot]; no terminator
    // targets it. It must therefore count as a CFG successor of the block
    // holding its TryCatch (reachability + predecessor facts), must never be
    // merged into another block (its label is a distinct entry point), and
    // every renumbering must remap meta.slot. Previously the catch block was
    // treated as unreachable and deleted, and the stale slot made a throw
    // resume inside an unrelated block (a loop body whose bounds check
    // bounds-elim had removed, or a `break`'s CatchCleanup).
    auto for_each_catch_target = [](const ThinBlock& blk, auto&& fn) {
        for (const auto& in : blk.instrs)
            if (in.op == ThinOp::TryCatch && in.meta.slot >= 0)
                fn(static_cast<uint32_t>(in.meta.slot));
    };
    const bool has_exception_ops = function_has_exception_op(f);
    // Fail closed: if any renumbering cannot remap a catch slot, restore the
    // original function rather than emit a TryCatch that names a wrong block.
    ThinFunction original_for_rollback;
    if (has_exception_ops) original_for_rollback = f;
    bool catch_slot_lost = false;

    // Constant branch folding is intentionally local and narrow: only a
    // ConstBool (or a chain of Moves from one) in the branch's own block is a
    // known condition. Thin IR is not SSA, so carrying facts across blocks or
    // treating arbitrary ConstInt values as booleans would be unsound.
    for (auto& blk : f.blocks) {
        std::unordered_map<VReg, bool> bool_constants;
        std::unordered_set<VReg> integer_zero;
        for (const auto& in : blk.instrs) {
            if (in.op == ThinOp::ConstBool) {
                if (in.dst) {
                    bool_constants[in.dst] = in.imm.i != 0;
                    integer_zero.erase(in.dst);
                }
            } else if (in.op == ThinOp::ConstInt && in.imm.i == 0) {
                if (in.dst) {
                    integer_zero.insert(in.dst);
                    bool_constants.erase(in.dst);
                }
            } else if (in.op == ThinOp::Move) {
                auto bool_src = bool_constants.find(in.src1);
                if (in.dst) {
                    if (bool_src != bool_constants.end())
                        bool_constants[in.dst] = bool_src->second;
                    else
                        bool_constants.erase(in.dst);
                    if (integer_zero.count(in.src1))
                        integer_zero.insert(in.dst);
                    else
                        integer_zero.erase(in.dst);
                }
            } else if (in.op == ThinOp::Cmp && in.dst &&
                       (in.meta.cmp == 0 || in.meta.cmp == 1)) {
                // If/while lowering compares its boolean expression with an
                // explicit integer zero before branching. Preserve the narrow
                // ConstBool contract while recognizing that exact wrapper.
                auto lhs_bool = bool_constants.find(in.src1);
                auto rhs_bool = bool_constants.find(in.src2);
                bool known = false;
                bool value = false;
                if (lhs_bool != bool_constants.end() &&
                    integer_zero.count(in.src2)) {
                    known = true;
                    value = lhs_bool->second;
                } else if (rhs_bool != bool_constants.end() &&
                           integer_zero.count(in.src1)) {
                    known = true;
                    value = rhs_bool->second;
                }
                if (known) {
                    bool_constants[in.dst] = in.meta.cmp == 0 ? !value : value;
                } else {
                    bool_constants.erase(in.dst);
                }
                integer_zero.erase(in.dst);
            } else if (in.dst) {
                bool_constants.erase(in.dst);
                integer_zero.erase(in.dst);
            }
        }

        if (blk.term.kind != TermKind::Branch) continue;
        auto cond = bool_constants.find(blk.term.cond);
        if (cond == bool_constants.end() &&
            blk.term.target != blk.term.false_target)
            continue;

        const uint32_t taken = blk.term.target == blk.term.false_target
            ? blk.term.target
            : (cond->second ? blk.term.target : blk.term.false_target);
        ThinTerm jmp;
        jmp.kind = TermKind::Jmp;
        jmp.target = taken;
        blk.term = jmp;
        changed = true;
    }

    // Remove every block not reachable from entry. A graph traversal, rather
    // than repeatedly deleting zero-predecessor blocks, is required for dead
    // cycles and also guarantees that loop headers reached by a backedge are
    // retained whenever their loop is entry-reachable.
    {
        std::unordered_map<uint32_t, size_t> id_to_index;
        id_to_index.reserve(f.blocks.size());
        for (size_t i = 0; i < f.blocks.size(); ++i)
            id_to_index[f.blocks[i].id] = i;

        std::vector<uint8_t> reachable(f.blocks.size(), 0);
        std::vector<size_t> work{0};
        reachable[0] = 1;
        while (!work.empty()) {
            const size_t bi = work.back();
            work.pop_back();
            const ThinTerm& term = f.blocks[bi].term;
            auto visit = [&](uint32_t target) {
                auto found = id_to_index.find(target);
                if (found != id_to_index.end() && !reachable[found->second]) {
                    reachable[found->second] = 1;
                    work.push_back(found->second);
                }
            };
            if (term.kind == TermKind::Jmp) {
                visit(term.target);
            } else if (term.kind == TermKind::Branch) {
                visit(term.target);
                visit(term.false_target);
            }
            // A reachable TryCatch makes its catch block reachable.
            for_each_catch_target(f.blocks[bi], visit);
        }

        if (std::find(reachable.begin(), reachable.end(), uint8_t{0}) !=
            reachable.end()) {
            std::vector<ThinBlock> kept;
            kept.reserve(f.blocks.size());
            for (size_t i = 0; i < f.blocks.size(); ++i)
                if (reachable[i]) kept.push_back(std::move(f.blocks[i]));
            f.blocks = std::move(kept);
            changed = true;
        }
    }

    // The emitter indexes labels by block id, so every removal/merge must be
    // followed by ID and edge compaction.
    auto compact_ids = [&]() {
        std::unordered_map<uint32_t, uint32_t> remap;
        remap.reserve(f.blocks.size());
        for (size_t i = 0; i < f.blocks.size(); ++i)
            remap[f.blocks[i].id] = static_cast<uint32_t>(i);
        for (size_t i = 0; i < f.blocks.size(); ++i) {
            ThinBlock& blk = f.blocks[i];
            if (blk.term.kind == TermKind::Jmp) {
                auto target = remap.find(blk.term.target);
                if (target != remap.end()) {
                    changed |= blk.term.target != target->second;
                    blk.term.target = target->second;
                }
            } else if (blk.term.kind == TermKind::Branch) {
                auto target = remap.find(blk.term.target);
                auto false_target = remap.find(blk.term.false_target);
                if (target != remap.end()) {
                    changed |= blk.term.target != target->second;
                    blk.term.target = target->second;
                }
                if (false_target != remap.end()) {
                    changed |= blk.term.false_target != false_target->second;
                    blk.term.false_target = false_target->second;
                }
            }
            // TryCatch.meta.slot is the only block-id reference outside the
            // terminators (ThinIRMutation::canonicalize_block_ids does the
            // same remap).
            for (ThinInstr& in : blk.instrs) {
                if (in.op != ThinOp::TryCatch || in.meta.slot < 0) continue;
                auto target = remap.find(static_cast<uint32_t>(in.meta.slot));
                if (target == remap.end()) {
                    catch_slot_lost = true;
                    continue;
                }
                changed |= in.meta.slot != static_cast<int32_t>(target->second);
                in.meta.slot = static_cast<int32_t>(target->second);
            }
            changed |= blk.id != static_cast<uint32_t>(i);
            blk.id = static_cast<uint32_t>(i);
        }
    };
    compact_ids();

    // Merge one edge at a time and rebuild graph facts after each merge.
    // In addition to the required "B is not a loop header" rule, this pass is
    // deliberately more conservative and does not merge any block belonging
    // to a natural loop. That prevents moving a latch/backedge (notably its
    // BudgetCheck) into the loop body, the exact value-preservation regression
    // that caused the previous implementation to return 116 instead of 177.
    for (;;) {
        const size_t count = f.blocks.size();
        std::vector<std::unordered_set<uint32_t>> predecessors(count);
        std::vector<uint8_t> loop_header(count, 0);
        std::vector<uint8_t> catch_target(count, 0);

        for (size_t source = 0; source < count; ++source) {
            const ThinTerm& term = f.blocks[source].term;
            auto add_edge = [&](uint32_t target) {
                if (target >= count) return;
                predecessors[target].insert(static_cast<uint32_t>(source));
                if (target <= source) loop_header[target] = 1;
            };
            if (term.kind == TermKind::Jmp) {
                add_edge(term.target);
            } else if (term.kind == TermKind::Branch) {
                add_edge(term.target);
                add_edge(term.false_target);
            }
            // The implicit TryCatch -> catch edge is a real predecessor edge.
            for_each_catch_target(f.blocks[source], [&](uint32_t target) {
                add_edge(target);
                if (target < count) catch_target[target] = 1;
            });
        }

        // Mark every natural-loop member by walking predecessors backwards
        // from each latch to its header. This is conservative for irreducible
        // graphs (it may skip a legal merge) but never changes semantics.
        std::vector<uint8_t> in_loop(count, 0);
        for (size_t latch = 0; latch < count; ++latch) {
            const ThinTerm& term = f.blocks[latch].term;
            auto mark_backedge = [&](uint32_t header) {
                if (header >= count || header > latch) return;
                std::vector<uint8_t> this_loop(count, 0);
                this_loop[header] = 1;
                std::vector<uint32_t> stack;
                if (latch != header) stack.push_back(static_cast<uint32_t>(latch));
                while (!stack.empty()) {
                    const uint32_t block = stack.back();
                    stack.pop_back();
                    if (this_loop[block]) continue;
                    this_loop[block] = 1;
                    for (uint32_t pred : predecessors[block])
                        if (!this_loop[pred]) stack.push_back(pred);
                }
                for (size_t i = 0; i < count; ++i)
                    in_loop[i] |= this_loop[i];
            };
            if (term.kind == TermKind::Jmp) {
                mark_backedge(term.target);
            } else if (term.kind == TermKind::Branch) {
                mark_backedge(term.target);
                mark_backedge(term.false_target);
            }
            for_each_catch_target(f.blocks[latch], mark_backedge);
        }

        bool merged = false;
        for (size_t ai = 0; ai < count; ++ai) {
            ThinBlock& a = f.blocks[ai];
            if (a.term.kind != TermKind::Jmp) continue;
            const uint32_t bi = a.term.target;
            if (bi == ai || bi >= count) continue;
            // A catch block is a longjmp landing pad: it keeps its own label.
            if (catch_target[bi]) continue;
            if (!f.blocks[bi].instrs.empty() &&
                f.blocks[bi].instrs.front().op == ThinOp::CatchEntry)
                continue;
            if (predecessors[bi].size() != 1 ||
                !predecessors[bi].count(static_cast<uint32_t>(ai)))
                continue;
            if (loop_header[bi] || in_loop[ai] || in_loop[bi]) continue;

            ThinBlock& b = f.blocks[bi];
            a.instrs.insert(a.instrs.end(),
                            std::make_move_iterator(b.instrs.begin()),
                            std::make_move_iterator(b.instrs.end()));
            a.term = b.term;
            f.blocks.erase(f.blocks.begin() + static_cast<ptrdiff_t>(bi));
            compact_ids();
            changed = true;
            merged = true;
            break;
        }
        if (!merged) break;
    }

    if (catch_slot_lost) {
        f = std::move(original_for_rollback);
        return EmberPreserved::all();
    }
    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// CSEPass: local global-value-numbering CSE within each basic block
// ═══════════════════════════════════════════════════════════════════════════

EmberPreserved CSEPass::run(ThinFunction& f, EmberAnalysisManager&) {
    bool changed = false;

    // Thin IR is not SSA, so value numbering is deliberately reset at each
    // block and a VReg redefinition receives a fresh number. This still finds
    // equivalent expressions through Move chains without requiring dominance
    // or phi construction.
    const auto read_slots = compute_read_slots(f);
    // Blocks that use each VReg. Elimination rewrites uses only inside the
    // redundant instruction's own block, so a redundant def whose VReg is also
    // read by ANOTHER block must be kept (the lowerer reads e.g. a ConstInt
    // defined in a branch block from the guarded block; erasing it left that
    // use with no definition — the emitter then read a stale register).
    // Uses outside the block being processed never change during this pass.
    const auto use_blocks = compute_vreg_use_blocks(f);
    // A VReg that is half of a pair operand cannot be renamed: the consumer
    // reads {base, base+1} by adjacency, so neither word may be replaced by an
    // equal-valued VReg elsewhere (CSE used to merge a lambda's `ConstInt env
    // = 0` into an earlier `ConstInt 0`, leaving the pair's second word with
    // no definition).
    const auto pair_words = compute_pair_words(f);
    const ValueHomes cse_homes = compute_value_homes(f);
    auto used_in_other_block = [&](VReg v, size_t block_index) -> bool {
        if (pair_words.count(v)) return true;
        auto it = use_blocks.find(v);
        if (it == use_blocks.end()) return false;
        for (size_t b : it->second)
            if (b != block_index) return true;
        return false;
    };
    for (size_t cse_block_index = 0; cse_block_index < f.blocks.size(); ++cse_block_index) {
        auto& blk = f.blocks[cse_block_index];
        struct GVNKey {
            uint16_t op;
            uint64_t lhs, rhs;
            int64_t imm_i;
            uint64_t imm_f_bits;
            int32_t width, frame_off, len, slot, mod_id, field_off, data_temp_off;
            uint8_t cmp, base_kind, is_unsigned, is_f32, trap_reason;
            uint32_t addend;
            const Type* type;
            bool operator==(const GVNKey& o) const {
                return op == o.op && lhs == o.lhs && rhs == o.rhs &&
                       imm_i == o.imm_i && imm_f_bits == o.imm_f_bits &&
                       width == o.width && frame_off == o.frame_off &&
                       len == o.len && slot == o.slot && mod_id == o.mod_id &&
                       field_off == o.field_off && data_temp_off == o.data_temp_off &&
                       cmp == o.cmp && base_kind == o.base_kind &&
                       is_unsigned == o.is_unsigned && is_f32 == o.is_f32 &&
                       trap_reason == o.trap_reason && addend == o.addend &&
                       type == o.type;
            }
        };
        struct GVNKeyHash {
            size_t operator()(const GVNKey& k) const {
                size_t h = k.op;
                auto mix = [&h](size_t value) {
                    h ^= value + 0x9e3779b9u + (h << 6) + (h >> 2);
                };
                mix(std::hash<uint64_t>()(k.lhs));
                mix(std::hash<uint64_t>()(k.rhs));
                mix(std::hash<int64_t>()(k.imm_i));
                mix(std::hash<uint64_t>()(k.imm_f_bits));
                mix(uint32_t(k.width)); mix(uint32_t(k.frame_off)); mix(uint32_t(k.len));
                mix(uint32_t(k.slot)); mix(uint32_t(k.mod_id)); mix(uint32_t(k.field_off));
                mix(uint32_t(k.data_temp_off)); mix(k.cmp); mix(k.base_kind);
                mix(k.is_unsigned); mix(k.is_f32); mix(k.trap_reason); mix(k.addend);
                mix(std::hash<const Type*>()(k.type));
                return h;
            }
        };
        struct Available { uint64_t value_number; VReg representative; };

        std::unordered_map<VReg, uint64_t> vreg_number;
        std::unordered_map<GVNKey, Available, GVNKeyHash> expressions;
        std::unordered_map<uint64_t, VReg> representative;
        uint64_t next_number = 1;

        auto number_of = [&](VReg v) -> uint64_t {
            if (v == 0) return 0;
            auto found = vreg_number.find(v);
            if (found != vreg_number.end()) return found->second;
            // A live-in has a stable identity number for this block.
            const uint64_t number = next_number++;
            vreg_number[v] = number;
            representative[number] = v;
            return number;
        };
        auto erase_memory_entries = [&](int32_t off, bool all) {
            for (auto it = expressions.begin(); it != expressions.end(); ) {
                const bool memory =
                    it->first.op == static_cast<uint16_t>(ThinOp::LoadFrame) ||
                    it->first.op == static_cast<uint16_t>(ThinOp::LoadGlobal);
                if (memory && (all || it->first.op != static_cast<uint16_t>(ThinOp::LoadFrame) ||
                               it->first.frame_off == off))
                    it = expressions.erase(it);
                else
                    ++it;
            }
        };
        // Erase every available direct LoadFrame whose bytes `in` may write:
        // an exact StoreFrame's full span, a packed/chunk store that starts
        // below the loaded cell, a producer's implicit spill-home write, an
        // aggregate initializer (instr_writes_off). A pair load reads two
        // cells. Matching only the load's start offset let a chunk store at
        // s invalidate nothing for a cached `s.b` load at s+1.
        auto erase_written_frame_entries = [&](const ThinInstr& w) {
            for (auto it = expressions.begin(); it != expressions.end(); ) {
                const GVNKey& k = it->first;
                const bool frame_load = k.op == static_cast<uint16_t>(ThinOp::LoadFrame);
                const bool two_cells = !k.type || is_pair_type(k.type);
                if (frame_load &&
                    (instr_writes_off(w, k.frame_off) ||
                     (two_cells && instr_writes_off(w, k.frame_off + 8))))
                    it = expressions.erase(it);
                else
                    ++it;
            }
        };
        auto replace_uses = [&](size_t from, VReg old_vreg, VReg new_vreg) {
            for (size_t i = from; i < blk.instrs.size(); ++i) {
                ThinInstr& use = blk.instrs[i];
                // Stop before either name changes meaning in this non-SSA IR.
                if (use.dst == old_vreg || use.dst == new_vreg) break;
                if (use.src1 == old_vreg) use.src1 = new_vreg;
                if (use.src2 == old_vreg) use.src2 = new_vreg;
                for (VReg& arg : use.args)
                    if (arg == old_vreg) arg = new_vreg;
            }
        };

        for (size_t i = 0; i < blk.instrs.size(); ) {
            ThinInstr& in = blk.instrs[i];

            // An available expression cannot keep a VReg as its physical
            // representative after this instruction redefines that name.
            if (in.dst != 0) {
                for (auto it = expressions.begin(); it != expressions.end(); ) {
                    if (it->second.representative == in.dst)
                        it = expressions.erase(it);
                    else
                        ++it;
                }
            }

            // A representative whose frame home `in` overwrites (the lowering
            // zeroes a GC-rooted spill home right after its last use) is read
            // from that home by the emitters, so a later merge would read the
            // cleared cell: stop offering it (the forward/copyprop rule).
            for (auto it = expressions.begin(); it != expressions.end(); ) {
                if (writes_value_home(in, cse_homes, it->second.representative))
                    it = expressions.erase(it);
                else
                    ++it;
            }

            // Calls may mutate memory reachable through arguments or globals.
            // A computed StoreFrame (src2 != 0) writes through a pointer that
            // may reach any address-taken frame slot: like every other
            // frame alias barrier it flushes all memory facts.
            if (is_frame_alias_barrier(in) ||
                in.op == ThinOp::StoreGlobal || in.op == ThinOp::StringDecrypt)
                erase_memory_entries(0, true);
            else
                erase_written_frame_entries(in);

            if (!is_pure(in.op) || in.dst == 0) {
                if (in.dst != 0) {
                    const uint64_t fresh = next_number++;
                    vreg_number[in.dst] = fresh;
                    representative[fresh] = in.dst;
                }
                ++i;
                continue;
            }

            // Moves carry the source's value number and need no expression key.
            if (in.op == ThinOp::Move && in.src1 != 0) {
                const uint64_t number = number_of(in.src1);
                vreg_number[in.dst] = number;
                auto rep = representative.find(number);
                if (rep == representative.end()) representative[number] = in.dst;
                ++i;
                continue;
            }

            uint64_t float_bits = 0;
            static_assert(sizeof(float_bits) == sizeof(in.imm.f));
            std::memcpy(&float_bits, &in.imm.f, sizeof(float_bits));
            uint64_t lhs_number = number_of(in.src1);
            uint64_t rhs_number = number_of(in.src2);
            switch (in.op) {
            case ThinOp::Add: case ThinOp::Mul: case ThinOp::And:
            case ThinOp::Or: case ThinOp::Xor:
                if (rhs_number != 0 && rhs_number < lhs_number)
                    std::swap(lhs_number, rhs_number);
                break;
            default:
                break;
            }
            // For ordinary value producers frame_off is only the destination
            // spill home, not part of the computed value. Ignore it when that
            // home has no explicit IR reader; retain address/load offsets.
            int32_t value_frame_off = in.meta.frame_off;
            switch (in.op) {
            case ThinOp::ConstInt: case ThinOp::ConstFloat: case ThinOp::ConstBool:
            case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul:
            case ThinOp::Div: case ThinOp::Mod: case ThinOp::And:
            case ThinOp::Or: case ThinOp::Xor: case ThinOp::Shl: case ThinOp::Shr:
            case ThinOp::Neg: case ThinOp::Not: case ThinOp::BitNot:
            case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul:
            case ThinOp::FDiv: case ThinOp::FMod: case ThinOp::Cmp:
            case ThinOp::LAnd: case ThinOp::LOr: case ThinOp::Cast:
                if (!read_slots.count(in.meta.frame_off)) value_frame_off = 0;
                break;
            case ThinOp::LoadFrame:
                // A computed-address LoadFrame uses field_off as its source;
                // frame_off is only its result spill home.
                if (in.src1 != 0 && !read_slots.count(in.meta.frame_off))
                    value_frame_off = 0;
                break;
            default:
                break;
            }
            GVNKey key{
                static_cast<uint16_t>(in.op), lhs_number, rhs_number,
                in.imm.i, float_bits, in.meta.width, value_frame_off,
                in.meta.len, in.meta.slot, in.meta.mod_id, in.meta.field_off,
                in.meta.data_temp_off, in.meta.cmp,
                static_cast<uint8_t>(in.meta.base_kind), in.meta.is_unsigned,
                in.meta.is_f32, in.meta.trap_reason, in.meta.addend, in.meta.type
            };

            auto found = expressions.find(key);
            if (found == expressions.end()) {
                const uint64_t number = next_number++;
                expressions.emplace(key, Available{number, in.dst});
                vreg_number[in.dst] = number;
                representative[number] = in.dst;
                ++i;
                continue;
            }

            // The representative must keep its meaning through every remapped
            // use. If it is redefined later, retain this expression rather than
            // perform a partial substitution in non-SSA IR.
            bool representative_redefined = false;
            for (size_t j = i + 1; j < blk.instrs.size(); ++j) {
                if (blk.instrs[j].dst == found->second.representative) {
                    representative_redefined = true;
                    break;
                }
            }
            if (representative_redefined) {
                const uint64_t number = next_number++;
                vreg_number[in.dst] = number;
                representative[number] = in.dst;
                expressions[key] = {number, in.dst};
                ++i;
                continue;
            }

            const VReg old_dst = in.dst;
            const VReg new_dst = found->second.representative;
            if (used_in_other_block(old_dst, cse_block_index)) {
                const uint64_t number = next_number++;
                vreg_number[in.dst] = number;
                representative[number] = in.dst;
                expressions[key] = {number, in.dst};
                ++i;
                continue;
            }
            bool old_dst_redefined = false;
            for (size_t j = i + 1; j < blk.instrs.size(); ++j) {
                if (blk.instrs[j].dst == old_dst) {
                    old_dst_redefined = true;
                    break;
                }
            }
            if (rename_reads_cleared_home(
                    blk.instrs, i + 1, old_dst, new_dst,
                    !old_dst_redefined &&
                        (blk.term.cond == old_dst || blk.term.ret == old_dst),
                    cse_homes)) {
                const uint64_t number = next_number++;
                vreg_number[in.dst] = number;
                representative[number] = in.dst;
                expressions[key] = {number, in.dst};
                ++i;
                continue;
            }
            replace_uses(i + 1, old_dst, new_dst);
            if (!old_dst_redefined && blk.term.cond == old_dst)
                blk.term.cond = new_dst;
            if (!old_dst_redefined && blk.term.ret == old_dst)
                blk.term.ret = new_dst;
            vreg_number[old_dst] = found->second.value_number;
            blk.instrs.erase(blk.instrs.begin() + static_cast<ptrdiff_t>(i));
            changed = true;
        }
    }

    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// A map whose changes are written to a journal: a scope is left by undoing what was done in it (rollback), not by keeping a whole copy of the map for every
// block of the dominator chain (the copies made the pass's memory grow with the square of the length of the chain).
template <class K, class V, class H = std::hash<K>>
class GvnUndoMap {
public:
    using Map = std::unordered_map<K, V, H>;
    using iterator = typename Map::iterator;
    iterator find(const K& k) { return m_.find(k); }
    iterator begin() { return m_.begin(); }
    iterator end() { return m_.end(); }
    size_t mark() const { return log_.size(); }
    void put(const K& k, const V& v) {
        auto it = m_.find(k);
        if (it == m_.end()) { log_.push_back({k, false, V{}}); m_.emplace(k, v); }
        else { log_.push_back({k, true, it->second}); it->second = v; }
    }
    iterator erase(iterator it) { log_.push_back({it->first, true, it->second}); return m_.erase(it); }
    void rollback(size_t mark) {
        while (log_.size() > mark) {
            Rec& r = log_.back();
            if (r.had) m_[r.k] = r.old; else m_.erase(r.k);
            log_.pop_back();
        }
    }
private:
    struct Rec { K k; bool had; V old; };
    Map m_;
    std::vector<Rec> log_;
};

// ═══════════════════════════════════════════════════════════════════════════
// GVNPass: global value numbering — CSE extended across blocks via dominance
// ═══════════════════════════════════════════════════════════════════════════
//
// GVN extends CSE's block-local value numbering ACROSS blocks using the
// dominator tree. An expression computed in a dominating block is available at
// a dominated use, so a redundant recomputation in the dominated block is
// eliminated and its uses forwarded to the dominating definition's VReg.
//
// The value-number key shape (op + value-numbered operands + full metadata:
// width, signedness, cmp predicate, is_f32, frame/global addrs, etc.) and the
// memory-invalidation model mirror CSE, but availability is scoped by the
// dominator tree instead of reset per block. The pass walks the dominator tree
// in DFS preorder with a shared expression table that is checkpointed on entry
// to each block and restored on exit, so a block sees exactly the expressions
// from its dominators (the ancestor path) — nothing from siblings. This makes
// "available" synonymous with "dominates the use" without a separate query.
//
// Thin IR is explicitly NON-SSA, so cross-block forwarding is conservative:
//   - a VReg redefinition (in a dominating block after the first computation,
//     or in the current block before the redundant use) removes the available
//     expression, so a stale representative is never forwarded;
//   - uses are only ever rewritten within the redundant instruction's own
//     block (instructions after it + the terminator); a VReg used in any other
//     block is left untouched (its meaning may differ along non-dominated
//     paths), so no non-dominated non-SSA use is ever rewritten;
//   - the representative and the eliminated destination must not be redefined
//     between the redundant instruction and a forwarded use (the intra-block
//     scan stops at either redefinition, and the terminator is forwarded only
//     when neither is redefined before it);
//   - a join with no dominating producer simply has no available entry, so its
//     recomputation is retained (ambiguous reaching definitions are rejected
//     by construction — only dominator-scoped entries are visible).
//
// Memory invalidation is byte-range aware (stronger than CSE's exact-offset
// check): a StoreFrame to an exact local slot invalidates LoadFrame entries
// whose 8-byte frame cell overlaps the store's byte span; a StoreGlobal
// invalidates the matching LoadGlobal; and computed stores (StoreFrame src2!=0),
// calls, StoreAddr, CopyBytes, aggregate/string initialization, try/catch/throw,
// and implicit producer frame-home writes (a producer pins its result to
// meta.frame_off) flush aliasing memory conservatively. Those invalidations
// only see writes on the dominator chain, so a write in a sibling arm or in a
// loop body (reaching the header through the back-edge) is invisible to the
// walk. Every block with more than one reachable predecessor (joins and loop
// headers) therefore starts with NO memory expressions and with fresh value
// numbers for every multiply-defined VReg; a single-predecessor block's idom
// is that predecessor, so its inherited state is exact. Functions containing
// try/catch/throw are declined (the throw -> catch edges are not modeled).
//
// An explicitly read spill home (meta.frame_off in the read-slot set) is never
// erased: dropping a redundant producer whose spill home is read could remove
// an observable restoring write (the representative may have written the same
// slot, but if the slot was clobbered between the two computations the second
// write is the one the later read observes). Side-effecting instructions
// (calls, stores, guards, BoundsCheck, DivOverflowCheck, etc.) are never
// coalesced. Trapping arithmetic (Div/Mod/FMod) IS eliminated when the first
// occurrence dominates the redundant one: if the first traps, the redundant
// instruction is unreachable; if it does not, the values are identical.
EmberPreserved GVNPass::run(ThinFunction& f, EmberAnalysisManager&) {
    // Tier 4: the implicit throw -> catch edges are not in this pass's CFG
    // model (dominators / natural loops / induction proofs). Decline.
    if (function_has_exception_op(f)) return EmberPreserved::all();
    bool changed = false;
    const size_t num_blocks = f.blocks.size();
    if (num_blocks == 0) return EmberPreserved::all();
    // The dominator relation and the reach table below are one byte for each pair of blocks: a function of more than this many blocks is left as it
    // is (the pass only loses merges; two such tables of 10,000 blocks are 200 MB).
    constexpr size_t kGvnMaxBlocks = 10000;
    if (num_blocks > kGvnMaxBlocks) return EmberPreserved::all();

    // Build a block-id → index map (block ids may not be sequential).
    std::unordered_map<uint32_t, size_t> id_to_idx;
    for (size_t i = 0; i < num_blocks; ++i)
        id_to_idx[f.blocks[i].id] = i;

    // Build predecessor/successor maps (invalid targets ignored — the
    // validator diagnoses them; an optimization pass must not index past the
    // block vector on malformed hand-built IR).
    std::vector<std::vector<uint32_t>> preds(num_blocks), succs(num_blocks);
    for (size_t i = 0; i < num_blocks; ++i) {
        const auto& blk = f.blocks[i];
        auto add_edge = [&](uint32_t target) {
            auto found = id_to_idx.find(target);
            if (found == id_to_idx.end()) return;
            const uint32_t target_idx = static_cast<uint32_t>(found->second);
            succs[i].push_back(target_idx);
            preds[target_idx].push_back(static_cast<uint32_t>(i));
        };
        if (blk.term.kind == TermKind::Jmp) {
            add_edge(blk.term.target);
        } else if (blk.term.kind == TermKind::Branch) {
            add_edge(blk.term.target);
            add_edge(blk.term.false_target);
        }
    }

    // Entry reachability (blocks[0] is entry) and dominators, mirroring LICM.
    std::vector<uint8_t> reachable(num_blocks, 0);
    std::vector<uint32_t> work{0};
    reachable[0] = 1;
    while (!work.empty()) {
        const uint32_t block = work.back();
        work.pop_back();
        for (uint32_t succ : succs[block]) {
            if (!reachable[succ]) {
                reachable[succ] = 1;
                work.push_back(succ);
            }
        }
    }

    std::vector<std::vector<uint8_t>> dominates(
        num_blocks, std::vector<uint8_t>(num_blocks, 0));
    for (size_t block = 0; block < num_blocks; ++block) {
        if (!reachable[block]) continue;
        if (block == 0) {
            dominates[block][0] = 1;
        } else {
            for (size_t candidate = 0; candidate < num_blocks; ++candidate)
                dominates[block][candidate] = reachable[candidate];
        }
    }
    bool dom_changed = true;
    while (dom_changed) {
        dom_changed = false;
        for (size_t block = 1; block < num_blocks; ++block) {
            if (!reachable[block]) continue;
            std::vector<uint8_t> next(num_blocks, 1);
            bool have_pred = false;
            for (uint32_t pred : preds[block]) {
                if (!reachable[pred]) continue;
                if (!have_pred) {
                    next = dominates[pred];
                    have_pred = true;
                } else {
                    for (size_t candidate = 0; candidate < num_blocks; ++candidate)
                        next[candidate] &= dominates[pred][candidate];
                }
            }
            if (!have_pred) std::fill(next.begin(), next.end(), uint8_t{0});
            next[block] = 1;
            if (next != dominates[block]) {
                dominates[block] = std::move(next);
                dom_changed = true;
            }
        }
    }

    // Immediate dominators → dominator-tree children. dominates[x][y] == 1
    // means y dominates x (y is a dominator of x) — the LICM convention. The
    // immediate dominator of b is the unique dominator d != b that is dominated
    // by every other dominator of b (the one closest to b).
    std::vector<std::vector<uint32_t>> dom_children(num_blocks);
    for (size_t b = 0; b < num_blocks; ++b) {
        if (!reachable[b] || b == 0) continue;
        uint32_t idom = UINT32_MAX;
        for (size_t d = 0; d < num_blocks; ++d) {
            if (d == b || !dominates[b][d]) continue;  // d dominates b
            // idom should be the dominator closest to b: if the current idom
            // dominates d, then d is closer to b, so prefer d.
            if (idom == UINT32_MAX || dominates[d][idom]) idom = static_cast<uint32_t>(d);
        }
        if (idom != UINT32_MAX) dom_children[idom].push_back(static_cast<uint32_t>(b));
    }

    // Joins / loop headers (see process()) and the non-SSA multi-def names.
    std::vector<uint8_t> multi_pred(num_blocks, 0);
    for (size_t b = 0; b < num_blocks; ++b) {
        std::set<uint32_t> reachable_preds;
        for (uint32_t pred : preds[b])
            if (reachable[pred]) reachable_preds.insert(pred);
        multi_pred[b] = reachable_preds.size() > 1 ? 1 : 0;
    }
    std::set<VReg> multi_def;  // ordered: deterministic fresh numbering
    for (const auto& [v, n] : count_vreg_definitions(f))
        if (n > 1) multi_def.insert(v);
    const auto pair_words = compute_pair_words(f);

    const auto read_slots = compute_read_slots(f);

    // ─── Value-numbering state ───
    // (the scoped tables are UndoMaps: see above the function)
    // The expression key mirrors CSE's GVNKey: op + value-numbered operands
    // (lhs/rhs) + every metadata field that affects the computed value
    // (width, signedness, cmp predicate, is_f32, frame/global addrs, len,
    // slot, mod_id, field_off, data_temp_off, base_kind, trap_reason, addend,
    // type). frame_off is masked out for ordinary value producers whose spill
    // home is not an explicit reader (it is only the destination home, not part
    // of the value); load/address offsets are retained.
    struct GVNKey {
        uint16_t op;
        uint64_t lhs, rhs;
        int64_t imm_i;
        uint64_t imm_f_bits;
        int32_t width, frame_off, len, slot, mod_id, field_off, data_temp_off;
        uint8_t cmp, base_kind, is_unsigned, is_f32, trap_reason;
        uint32_t addend;
        const Type* type;
        bool operator==(const GVNKey& o) const {
            return op == o.op && lhs == o.lhs && rhs == o.rhs &&
                   imm_i == o.imm_i && imm_f_bits == o.imm_f_bits &&
                   width == o.width && frame_off == o.frame_off &&
                   len == o.len && slot == o.slot && mod_id == o.mod_id &&
                   field_off == o.field_off && data_temp_off == o.data_temp_off &&
                   cmp == o.cmp && base_kind == o.base_kind &&
                   is_unsigned == o.is_unsigned && is_f32 == o.is_f32 &&
                   trap_reason == o.trap_reason && addend == o.addend &&
                   type == o.type;
        }
    };
    struct GVNKeyHash {
        size_t operator()(const GVNKey& k) const {
            size_t h = k.op;
            auto mix = [&h](size_t value) {
                h ^= value + 0x9e3779b9u + (h << 6) + (h >> 2);
            };
            mix(std::hash<uint64_t>()(k.lhs));
            mix(std::hash<uint64_t>()(k.rhs));
            mix(std::hash<int64_t>()(k.imm_i));
            mix(std::hash<uint64_t>()(k.imm_f_bits));
            mix(uint32_t(k.width)); mix(uint32_t(k.frame_off)); mix(uint32_t(k.len));
            mix(uint32_t(k.slot)); mix(uint32_t(k.mod_id)); mix(uint32_t(k.field_off));
            mix(uint32_t(k.data_temp_off)); mix(k.cmp); mix(k.base_kind);
            mix(k.is_unsigned); mix(k.is_f32); mix(k.trap_reason); mix(k.addend);
            mix(std::hash<const Type*>()(k.type));
            return h;
        }
    };
    struct Available { uint64_t value_number; VReg representative; size_t block_idx; };

    // vreg_number / expressions / representative are scoped per dominator-tree
    // block (checkpointed on entry, restored on exit) so a block sees exactly
    // its dominators' expressions. livein_number is global: a function live-in
    // (a VReg used before any dominating definition) gets one stable number
    // everywhere, and it is never scoped out. next_number is a global counter
    // (uniqueness is all that is required; spent numbers are not reused).
    GvnUndoMap<VReg, uint64_t> vreg_number;
    GvnUndoMap<GVNKey, Available, GVNKeyHash> expressions;
    GvnUndoMap<uint64_t, VReg> representative;
    std::unordered_map<VReg, uint64_t> livein_number;
    uint64_t next_number = 1;

    auto number_of = [&](VReg v) -> uint64_t {
        if (v == 0) return 0;
        auto found = vreg_number.find(v);
        if (found != vreg_number.end()) return found->second;
        auto lf = livein_number.find(v);
        if (lf != livein_number.end()) return lf->second;
        const uint64_t number = next_number++;
        livein_number[v] = number;
        representative.put(number, v);
        return number;
    };

    // Invalidate available MEMORY expressions (LoadFrame/LoadGlobal) for a
    // memory-writing instruction. Pure arithmetic expressions are NEVER
    // invalidated by a memory write — a call is a memory-only barrier, so a
    // pure Add across a call is still equivalent and is eliminated.
    //   - An unknown/aliasing writer (is_frame_alias_barrier: computed StoreFrame
    //     src2!=0, CopyBytes, calls, StoreAddr, aggregate init, try/catch/throw)
    //     flushes ALL memory expressions (frame + global).
    //   - StringDecrypt writes a temp buffer + slice slot through rodata-base
    //     relocation; treat it as a full memory barrier (matches CSE).
    //   - An exact StoreFrame invalidates every LoadFrame entry whose cell(s)
    //     its written byte range overlaps (instr_writes_off).
    //   - A StoreGlobal invalidates every LoadGlobal whose byte range its
    //     written range overlaps (a narrow field store inside a cached wider
    //     load, a pair store over a cached second word).
    //   - An implicit producer frame-home write (a producer dst with
    //     meta.frame_off, excluding a direct LoadFrame which only reads) is a
    //     write to its own spill cell, so it invalidates an overlapping
    //     LoadFrame of that cell — the producer's result is a new value for the
    //     slot, so a prior load of the same cell is stale.
    auto invalidate_memory = [&](const ThinInstr& in) {
        auto flush_all_memory = [&]() {
            for (auto it = expressions.begin(); it != expressions.end(); ) {
                if (it->first.op == static_cast<uint16_t>(ThinOp::LoadFrame) ||
                    it->first.op == static_cast<uint16_t>(ThinOp::LoadGlobal))
                    it = expressions.erase(it);
                else ++it;
            }
        };
        if (is_frame_alias_barrier(in) || in.op == ThinOp::StringDecrypt) {
            flush_all_memory();
            return;
        }
        // A direct LoadFrame fact covers one 8-byte cell, two for a pair
        // (or untyped) load. instr_writes_off knows the bytes each writer
        // really stores: an ordinary StoreFrame writes a full cell whatever
        // its meta.width (only an exact-width field_off == 1 store writes
        // `width` bytes), a pair store 16 (PASSES R2/R3 follow-up: a pair
        // store used to invalidate only [off, off + width)).
        auto erase_written_frame_facts = [&]() {
            for (auto it = expressions.begin(); it != expressions.end(); ) {
                const auto& k = it->first;
                const bool two_cells = !k.type || is_pair_type(k.type);
                if (k.op == static_cast<uint16_t>(ThinOp::LoadFrame) &&
                    (instr_writes_off(in, k.frame_off) ||
                     (two_cells && instr_writes_off(in, k.frame_off + 8))))
                    it = expressions.erase(it);
                else ++it;
            }
        };
        if (in.op == ThinOp::StoreFrame) {
            erase_written_frame_facts();
            return;
        }
        if (in.op == ThinOp::StoreGlobal) {
            auto global_span = [](const Type* t, int32_t width) -> int64_t {
                if (!t || is_pair_type(t) || width <= 0) return 16;
                return std::min<int64_t>(16, std::max<int64_t>(8, width));
            };
            const int64_t wbegin = int64_t(in.meta.addend);
            const int64_t wlen = global_span(store_value_type(in, {}), in.meta.width);
            for (auto it = expressions.begin(); it != expressions.end(); ) {
                const auto& k = it->first;
                if (k.op == static_cast<uint16_t>(ThinOp::LoadGlobal) &&
                    (k.base_kind != static_cast<uint8_t>(in.meta.base_kind) ||
                     byte_ranges_overlap(wbegin, wlen, int64_t(k.addend),
                                         global_span(k.type, k.width))))
                    it = expressions.erase(it);
                else ++it;
            }
            // Fall through: a producer with a frame_off below may also write.
        }
        // Implicit producer frame-home write: a producer (dst != 0) with a
        // meta.frame_off that is not a direct LoadFrame write its result spill
        // cell. Invalidate an overlapping LoadFrame of that cell.
        if (in.dst != 0 && in.meta.frame_off != 0 &&
            (in.op != ThinOp::LoadFrame || in.src1 != 0))
            erase_written_frame_facts();
    };

    // Is `op` a value-numberable expression for GVN? Pure value producers,
    // the trapping-but-dominance-safe arithmetic (Div/Mod/FMod), and the fixed-
    // address memory loads (direct LoadFrame src1==0, LoadGlobal). Computed
    // loads (LoadFrame src1!=0) read through an unknown pointer and are not
    // CSE'd; side-effecting ops (calls, stores, guards, addresses, aggregates)
    // are never coalesced.
    auto is_gvn_expr_op = [](ThinOp op, VReg src1) -> bool {
        switch (op) {
        case ThinOp::ConstInt: case ThinOp::ConstFloat: case ThinOp::ConstBool:
        case ThinOp::Move:
        case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul:
        case ThinOp::Div: case ThinOp::Mod:
        case ThinOp::And: case ThinOp::Or: case ThinOp::Xor:
        case ThinOp::Shl: case ThinOp::Shr:
        case ThinOp::Neg: case ThinOp::Not: case ThinOp::BitNot:
        case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul:
        case ThinOp::FDiv: case ThinOp::FMod:
        case ThinOp::Cmp: case ThinOp::LAnd: case ThinOp::LOr:
        case ThinOp::Cast:
            return true;
        case ThinOp::LoadFrame:
            return src1 == 0;  // direct rbp-relative load only
        case ThinOp::LoadGlobal:
            return true;
        default:
            return false;
        }
    };

    auto is_commutative = [](ThinOp op) -> bool {
        switch (op) {
        case ThinOp::Add: case ThinOp::Mul:
        case ThinOp::And: case ThinOp::Or: case ThinOp::Xor:
        case ThinOp::FAdd: case ThinOp::FMul:
            return true;
        default:
            return false;
        }
    };

    // Erasing this instruction would remove an observable frame-home write when
    // its result is pinned to a spill home that is an explicit reader. Decline
    // in that case — the representative may have written the same slot, but a
    // clobber between the two computations makes the redundant write the one a
    // later read observes (a restoring write). A direct LoadFrame (src1==0)
    // only READS frame_off, so erasing it removes no frame write.
    auto erasing_removes_observable_home = [&](const ThinInstr& in) -> bool {
        if (in.dst == 0 || in.meta.frame_off == 0) return false;
        if (in.op == ThinOp::LoadFrame && in.src1 == 0) return false;
        return read_slots.count(in.meta.frame_off) != 0;
    };

    // Forward uses of old_vreg to new_vreg within blk.instrs[from..end],
    // stopping before either name is redefined (non-SSA: a redefinition changes
    // the name's meaning). Mirrors CSE's replace_uses.
    auto replace_uses = [](std::vector<ThinInstr>& instrs, size_t from,
                           VReg old_vreg, VReg new_vreg) {
        for (size_t i = from; i < instrs.size(); ++i) {
            ThinInstr& use = instrs[i];
            if (use.dst == old_vreg || use.dst == new_vreg) break;
            if (use.src1 == old_vreg) use.src1 = new_vreg;
            if (use.src2 == old_vreg) use.src2 = new_vreg;
            for (VReg& arg : use.args)
                if (arg == old_vreg) arg = new_vreg;
        }
    };

    // Does VReg v have any use (src1/src2/args/term.cond/term.ret) in a block
    // other than exclude_idx? Used to refuse cross-block forwarding in non-SSA
    // IR — a use outside the redundant instruction's own block may see a
    // different reaching definition, so it must not be rewritten.
    auto used_in_other_blocks = [&](size_t exclude_idx, VReg v) -> bool {
        for (size_t bi = 0; bi < num_blocks; ++bi) {
            if (bi == exclude_idx) continue;
            for (const auto& in : f.blocks[bi].instrs) {
                if (in.src1 == v || in.src2 == v) return true;
                for (VReg a : in.args) if (a == v) return true;
                if (in.op == ThinOp::CopyBytes && in.dst == v) return true;
            }
            if (f.blocks[bi].term.cond == v || f.blocks[bi].term.ret == v)
                return true;
        }
        return false;
    };

    // Producer-Home Rule at joins: a write of a representative's home in a
    // sibling arm or a loop body is never seen by the dominator-scoped walk.
    // The home of `v` counts as clobbered at the join J when an instruction
    // other than a producer of `v` writes it in a block X that lies on a path
    // from a block defining `v` to J (X == a defining block counts; X == J
    // only through a cycle: J's own earlier writes are met by the walk).
    // Only GC-rooted homes are considered (see below). Computed lazily, only
    // if a join exists. Over a size budget every rooted value counts, which
    // only loses merges.
    const ValueHomes gvn_homes = compute_value_homes(f);
    struct HomeWriters { std::vector<size_t> writers, defs; };
    std::unordered_map<VReg, HomeWriters> home_writers;
    std::vector<std::vector<uint8_t>> block_reach;   // strict: a path of at least one edge
    bool clobber_ready = false, clobber_all = false;
    auto home_clobbered = [&](VReg v, size_t join) -> bool {
        if (!clobber_ready) {
            clobber_ready = true;
            size_t n = 0;
            for (const auto& b : f.blocks) n += b.instrs.size();
            if (n * gvn_homes.size() > 20000000) { clobber_all = true; }
            else {
                std::vector<std::vector<uint32_t>> next(num_blocks);
                for (size_t b = 0; b < num_blocks; ++b)
                    for (uint32_t pred : preds[b]) next[pred].push_back(uint32_t(b));
                block_reach.assign(num_blocks, std::vector<uint8_t>(num_blocks, 0));
                for (size_t a = 0; a < num_blocks; ++a) {
                    std::vector<uint32_t> stack(next[a].begin(), next[a].end());
                    while (!stack.empty()) {
                        const uint32_t x = stack.back(); stack.pop_back();
                        if (block_reach[a][x]) continue;
                        block_reach[a][x] = 1;
                        for (uint32_t y : next[x]) if (!block_reach[a][y]) stack.push_back(y);
                    }
                }
                for (const auto& kv : gvn_homes) {
                    HomeWriters& hw = home_writers[kv.first];
                    for (size_t b = 0; b < num_blocks; ++b) {
                        bool def = false, wr = false;
                        for (const auto& w : f.blocks[b].instrs) {
                            if (w.dst == kv.first && w.op != ThinOp::CopyBytes) def = true;
                            else if (writes_value_home(w, gvn_homes, kv.first)) wr = true;
                        }
                        if (def) hw.defs.push_back(b);
                        if (wr) hw.writers.push_back(b);
                    }
                }
            }
        }
        auto hv = gvn_homes.find(v);
        if (hv == gvn_homes.end()) return false;
        // Only a GC-rooted home is cleared by the lowering itself; a plain
        // home overwritten in another arm is the pre-existing alias class of
        // every cross-block pass (and costs about a third of the merges of
        // the filter scripts when counted).
        bool rooted = false;
        for (const ValueHome& h : hv->second)
            for (int32_t r : f.frame.gc_ptr_frame_offs)
                if (r == h.off || (h.span > 8 && r == h.off + 8)) rooted = true;
        if (!rooted) return false;
        if (clobber_all) return true;
        const HomeWriters& hw = home_writers[v];
        for (size_t x : hw.writers) {
            if (!block_reach[x][join]) continue;
            if (hw.defs.empty()) return true;
            for (size_t d : hw.defs)
                if (d == x || block_reach[d][x]) return true;
        }
        return false;
    };

    // Process one block's instructions against the inherited (dominator-scoped)
    // expression table, then recurse into dominator-tree children.
    // One block of the dominator-tree walk (an explicit stack below, not recursion: a chain of thousands of blocks must not use the thread's stack).
    struct GvnFrame { size_t bi; size_t next_child; size_t mark_vn, mark_ex, mark_rep; };
    auto enter = [&](size_t bi) -> GvnFrame {
        auto& blk = f.blocks[bi];

        // Checkpoint the scoped state so this block's additions (and its
        // subtree's) are removed when the scope exits — siblings see the
        // pre-block state, so availability == domination.
        const GvnFrame frame{bi, 0, vreg_number.mark(), expressions.mark(), representative.mark()};

        // A join or loop header (more than one reachable predecessor) can be
        // entered along a path that leaves the dominator chain: a store in a
        // sibling arm, or in a loop body reaching the header through the
        // back-edge, is never seen by the dominator-scoped walk. Such a block
        // therefore inherits NO memory facts, and every multiply-defined VReg
        // (non-SSA: ternary results, &&/|| results, loop-carried names) gets a
        // fresh value number and stops representing any available expression.
        // A block with exactly one predecessor has that predecessor as its
        // immediate dominator, so the inherited state is exact there.
        if (multi_pred[bi]) {
            for (auto it = expressions.begin(); it != expressions.end(); ) {
                const bool memory =
                    it->first.op == static_cast<uint16_t>(ThinOp::LoadFrame) ||
                    it->first.op == static_cast<uint16_t>(ThinOp::LoadGlobal);
                if (memory || multi_def.count(it->second.representative) ||
                    home_clobbered(it->second.representative, bi))
                    it = expressions.erase(it);
                else ++it;
            }
            for (VReg v : multi_def) {
                const uint64_t fresh = next_number++;
                vreg_number.put(v, fresh);
                representative.put(fresh, v);
            }
        }

        for (size_t i = 0; i < blk.instrs.size(); ) {
            ThinInstr& in = blk.instrs[i];

            // A VReg redefinition removes available expressions whose
            // representative is that name (the name now holds a new value, so
            // the prior computation cannot stand in for it).
            if (in.dst != 0) {
                for (auto it = expressions.begin(); it != expressions.end(); ) {
                    if (it->second.representative == in.dst)
                        it = expressions.erase(it);
                    else ++it;
                }
            }

            // Producer-Home Rule: a representative whose frame home `in`
            // overwrites (the lowering clears a GC-rooted spill home right
            // after its last use) is read from that home by the emitters, so
            // a later merge would read the cleared cell: stop offering it.
            for (auto it = expressions.begin(); it != expressions.end(); ) {
                if (writes_value_home(in, gvn_homes, it->second.representative))
                    it = expressions.erase(it);
                else ++it;
            }

            // Memory invalidation for this instruction's writes happens BEFORE
            // the instruction is considered as an available expression, so a
            // store between two loads correctly kills the first load.
            invalidate_memory(in);

            if (!is_gvn_expr_op(in.op, in.src1) || in.dst == 0) {
                if (in.dst != 0) {
                    const uint64_t fresh = next_number++;
                    vreg_number.put(in.dst, fresh);
                    representative.put(fresh, in.dst);
                }
                ++i;
                continue;
            }

            // Moves carry the source's value number and need no expression key.
            if (in.op == ThinOp::Move && in.src1 != 0) {
                const uint64_t number = number_of(in.src1);
                vreg_number.put(in.dst, number);
                auto rep = representative.find(number);
                if (rep == representative.end()) representative.put(number, in.dst);
                ++i;
                continue;
            }

            uint64_t float_bits = 0;
            static_assert(sizeof(float_bits) == sizeof(in.imm.f));
            std::memcpy(&float_bits, &in.imm.f, sizeof(float_bits));
            uint64_t lhs_number = number_of(in.src1);
            uint64_t rhs_number = number_of(in.src2);
            if (is_commutative(in.op) && rhs_number != 0 && rhs_number < lhs_number)
                std::swap(lhs_number, rhs_number);

            // frame_off is only the destination spill home for ordinary value
            // producers, not part of the computed value; ignore it when that
            // home has no explicit IR reader. Address/load offsets are retained.
            int32_t value_frame_off = in.meta.frame_off;
            switch (in.op) {
            case ThinOp::ConstInt: case ThinOp::ConstFloat: case ThinOp::ConstBool:
            case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul:
            case ThinOp::Div: case ThinOp::Mod: case ThinOp::And:
            case ThinOp::Or: case ThinOp::Xor: case ThinOp::Shl: case ThinOp::Shr:
            case ThinOp::Neg: case ThinOp::Not: case ThinOp::BitNot:
            case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul:
            case ThinOp::FDiv: case ThinOp::FMod: case ThinOp::Cmp:
            case ThinOp::LAnd: case ThinOp::LOr: case ThinOp::Cast:
                if (!read_slots.count(in.meta.frame_off)) value_frame_off = 0;
                break;
            case ThinOp::LoadFrame:
                // A computed-address LoadFrame uses field_off as its source;
                // frame_off is only its result spill home. (Computed loads are
                // not CSE'd, but keep the masking consistent if reached.)
                if (in.src1 != 0 && !read_slots.count(in.meta.frame_off))
                    value_frame_off = 0;
                break;
            default:
                break;
            }
            GVNKey key{
                static_cast<uint16_t>(in.op), lhs_number, rhs_number,
                in.imm.i, float_bits, in.meta.width, value_frame_off,
                in.meta.len, in.meta.slot, in.meta.mod_id, in.meta.field_off,
                in.meta.data_temp_off, in.meta.cmp,
                static_cast<uint8_t>(in.meta.base_kind), in.meta.is_unsigned,
                in.meta.is_f32, in.meta.trap_reason, in.meta.addend, in.meta.type
            };

            auto found = expressions.find(key);
            if (found == expressions.end()) {
                const uint64_t number = next_number++;
                expressions.put(key, Available{number, in.dst, bi});
                vreg_number.put(in.dst, number);
                representative.put(number, in.dst);
                ++i;
                continue;
            }

            // Found an available equivalent expression. The representative's
            // block dominates this one (availability is dominator-scoped), so
            // the first computation executes before this redundant one. Now
            // apply the non-SSA safety checks before eliminating.
            const VReg old_dst = in.dst;
            const VReg new_dst = found->second.representative;

            // Do not erase a redundant producer whose spill home is an explicit
            // reader — that could remove an observable restoring write.
            if (erasing_removes_observable_home(in)) {
                const uint64_t number = next_number++;
                vreg_number.put(old_dst, number);
                representative.put(number, old_dst);
                expressions.put(key, Available{number, old_dst, bi});
                ++i;
                continue;
            }

            // The representative must keep its meaning through every remapped
            // use. If it is redefined later IN THIS BLOCK, retain this
            // expression rather than perform a partial substitution. (A
            // redefinition in a dominating block after the first computation
            // already removed the available entry, so it cannot reach here.)
            bool representative_redefined = false;
            for (size_t j = i + 1; j < blk.instrs.size(); ++j) {
                if (blk.instrs[j].dst == new_dst) {
                    representative_redefined = true;
                    break;
                }
            }
            if (representative_redefined) {
                const uint64_t number = next_number++;
                vreg_number.put(old_dst, number);
                representative.put(number, old_dst);
                expressions.put(key, Available{number, old_dst, bi});
                ++i;
                continue;
            }

            // Refuse cross-block forwarding: if the eliminated destination is
            // used in any other block, rewriting only this block's uses would
            // leave a non-dominated non-SSA use pointing at a name whose
            // meaning may differ along incoming paths. Retain the computation.
            // A half of a pair operand is read by adjacency ({base, base+1})
            // and can never be renamed either.
            if (pair_words.count(old_dst) || used_in_other_blocks(bi, old_dst)) {
                const uint64_t number = next_number++;
                vreg_number.put(old_dst, number);
                representative.put(number, old_dst);
                expressions.put(key, Available{number, old_dst, bi});
                ++i;
                continue;
            }

            // The eliminated destination must not be redefined later in this
            // block before a forwarded terminator use (a redefinition would
            // mean the terminator sees a different value).
            bool old_dst_redefined = false;
            for (size_t j = i + 1; j < blk.instrs.size(); ++j) {
                if (blk.instrs[j].dst == old_dst) {
                    old_dst_redefined = true;
                    break;
                }
            }

            // Producer-Home Rule: decline when a renamed use would read the
            // representative's home after something cleared it.
            if (rename_reads_cleared_home(
                    blk.instrs, i + 1, old_dst, new_dst,
                    !old_dst_redefined &&
                        (blk.term.cond == old_dst || blk.term.ret == old_dst),
                    gvn_homes)) {
                const uint64_t number = next_number++;
                vreg_number.put(old_dst, number);
                representative.put(number, old_dst);
                expressions.put(key, Available{number, old_dst, bi});
                ++i;
                continue;
            }

            // Eliminate the redundant computation and forward its uses within
            // this block to the dominating representative.
            replace_uses(blk.instrs, i + 1, old_dst, new_dst);
            if (!old_dst_redefined && !representative_redefined &&
                blk.term.cond == old_dst)
                blk.term.cond = new_dst;
            if (!old_dst_redefined && !representative_redefined &&
                blk.term.ret == old_dst)
                blk.term.ret = new_dst;
            vreg_number.put(old_dst, found->second.value_number);
            blk.instrs.erase(blk.instrs.begin() + static_cast<ptrdiff_t>(i));
            changed = true;
            // Do not advance i: the next instruction shifted into position i.
        }

        return frame;
    };

    // The dominator-tree children inherit a block's scoped tables (exactly the dominators' expressions); on the way out of a block its changes are
    // undone, so siblings do not see non-dominating availability.
    std::vector<GvnFrame> walk;
    walk.push_back(enter(0));
    while (!walk.empty()) {
        const size_t top = walk.size() - 1;
        if (walk[top].next_child < dom_children[walk[top].bi].size()) {
            const uint32_t child = dom_children[walk[top].bi][walk[top].next_child++];
            walk.push_back(enter(child));
        } else {
            vreg_number.rollback(walk[top].mark_vn);
            expressions.rollback(walk[top].mark_ex);
            representative.rollback(walk[top].mark_rep);
            walk.pop_back();
        }
    }

    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// LICMPass: loop-invariant code motion
// ═══════════════════════════════════════════════════════════════════════════

EmberPreserved LICMPass::run(ThinFunction& f, EmberAnalysisManager&) {
    // Tier 4: the implicit throw -> catch edges are not in this pass's CFG
    // model (dominators / natural loops / induction proofs). Decline.
    if (function_has_exception_op(f)) return EmberPreserved::all();
    bool changed = false;
    const size_t num_blocks = f.blocks.size();
    if (num_blocks < 3) return EmberPreserved::all();  // no loop possible

    // Build a block-id → index map (block ids may not be sequential).
    std::unordered_map<uint32_t, size_t> id_to_idx;
    for (size_t i = 0; i < num_blocks; ++i)
        id_to_idx[f.blocks[i].id] = i;

    // Build predecessor/successor maps. Invalid targets are ignored here; the
    // validator diagnoses them, while an optimization pass must not index past
    // the block vector on malformed hand-built IR.
    std::vector<std::vector<uint32_t>> preds(num_blocks), succs(num_blocks);
    for (size_t i = 0; i < num_blocks; ++i) {
        const auto& blk = f.blocks[i];
        auto add_edge = [&](uint32_t target) {
            auto found = id_to_idx.find(target);
            if (found == id_to_idx.end()) return;
            const uint32_t target_idx = static_cast<uint32_t>(found->second);
            succs[i].push_back(target_idx);
            preds[target_idx].push_back(static_cast<uint32_t>(i));
        };
        if (blk.term.kind == TermKind::Jmp) {
            add_edge(blk.term.target);
        } else if (blk.term.kind == TermKind::Branch) {
            add_edge(blk.term.target);
            add_edge(blk.term.false_target);
        }
    }

    // Compute entry reachability and dominators. A natural-loop backedge is an
    // edge latch -> header for which header dominates latch; block ordering is
    // not a CFG property and cannot safely identify loops.
    std::vector<uint8_t> reachable(num_blocks, 0);
    std::vector<uint32_t> work{0};
    reachable[0] = 1;
    while (!work.empty()) {
        const uint32_t block = work.back();
        work.pop_back();
        for (uint32_t succ : succs[block]) {
            if (!reachable[succ]) {
                reachable[succ] = 1;
                work.push_back(succ);
            }
        }
    }

    std::vector<std::vector<uint8_t>> dominates(
        num_blocks, std::vector<uint8_t>(num_blocks, 0));
    for (size_t block = 0; block < num_blocks; ++block) {
        if (!reachable[block]) continue;
        if (block == 0) {
            dominates[block][0] = 1;
        } else {
            for (size_t candidate = 0; candidate < num_blocks; ++candidate)
                dominates[block][candidate] = reachable[candidate];
        }
    }
    bool dom_changed = true;
    while (dom_changed) {
        dom_changed = false;
        for (size_t block = 1; block < num_blocks; ++block) {
            if (!reachable[block]) continue;
            std::vector<uint8_t> next(num_blocks, 1);
            bool have_pred = false;
            for (uint32_t pred : preds[block]) {
                if (!reachable[pred]) continue;
                if (!have_pred) {
                    next = dominates[pred];
                    have_pred = true;
                } else {
                    for (size_t candidate = 0; candidate < num_blocks; ++candidate)
                        next[candidate] &= dominates[pred][candidate];
                }
            }
            if (!have_pred) std::fill(next.begin(), next.end(), uint8_t{0});
            next[block] = 1;
            if (next != dominates[block]) {
                dominates[block] = std::move(next);
                dom_changed = true;
            }
        }
    }

    // One loop per header: a `continue` gives a header several back-edges, and
    // the loop body is the UNION of their natural loops (a write that exists
    // only on one latch's path is still a write in the loop).
    struct Loop { uint32_t header_idx; std::set<uint32_t> body; };
    std::vector<Loop> loops;
    for (size_t latch = 0; latch < num_blocks; ++latch) {
        if (!reachable[latch]) continue;
        for (uint32_t header : succs[latch]) {
            if (!dominates[latch][header]) continue;
            Loop* loop = nullptr;
            for (auto& l : loops)
                if (l.header_idx == header) { loop = &l; break; }
            if (!loop) {
                loops.push_back(Loop{header, {header}});
                loop = &loops.back();
            }
            std::vector<uint32_t> stack{static_cast<uint32_t>(latch)};
            while (!stack.empty()) {
                const uint32_t block = stack.back();
                stack.pop_back();
                if (block == header || loop->body.count(block)) continue;
                loop->body.insert(block);
                for (uint32_t pred : preds[block])
                    if (reachable[pred] && !loop->body.count(pred))
                        stack.push_back(pred);
            }
        }
    }

    if (loops.empty()) return EmberPreserved::all();

    // For each loop, find the pre-header (the single non-loop predecessor of
    // the header). If there are 0 or >1 non-loop predecessors, skip (no safe
    // pre-header for hoisting).
    //
    // Then identify loop-invariant instructions in the loop body and hoist
    // them to the pre-header (at the end of its instrs, before the terminator).
    //
    // Only instructions that are unconditionally safe to speculate may move
    // from a conditional/zero-trip loop into its preheader. Keep this whitelist
    // intentionally small: constants and integer Add/Sub/Mul cannot trap and
    // have no language-visible side effects. In particular, Div/Mod, calls,
    // guards, mutable loads, addresses, casts, comparisons, and float ops are
    // not hoisted. A future memory-aware LICM may admit LoadFrame only after
    // proving both non-aliasing writes and must-execute placement.

    // Destination-legality facts (thin IR is not SSA; moving a def is only
    // sound when it is the sole def of its VReg and its frame home is not
    // touched by anything else in the loop). Hoisting never changes them.
    const auto defs = count_vreg_definitions(f);
    const auto pair_words = compute_pair_words(f);
    const auto reg_only = compute_register_only_vregs(f);
    const ValueHomes homes = compute_value_homes(f);
    const auto read_slots = compute_read_slots(f);
    std::vector<int64_t> escaped_bases;
    for (const auto& blk : f.blocks)
        for (const auto& in : blk.instrs) {
            int64_t lowest = 0;
            if (frame_address_taken(in, &lowest)) escaped_bases.push_back(lowest);
        }
    auto home_escaped = [&](VReg v) {
        auto it = homes.find(v);
        if (it == homes.end()) return false;
        for (const ValueHome& h : it->second)
            for (int64_t base : escaped_bases)
                if (escaped_frame_covers(base, h.off, h.span)) return true;
        return false;
    };

    // Innermost first: an instruction hoisted into an inner preheader that sits
    // in the outer body may then leave the outer loop in the same run. The
    // per-loop def tables below are recomputed from the (mutated) function.
    std::stable_sort(loops.begin(), loops.end(),
                     [](const Loop& a, const Loop& b) {
                         return a.body.size() < b.body.size();
                     });

    for (const auto& loop : loops) {
        // Find the pre-header.
        uint32_t pre_header = UINT32_MAX;
        int non_loop_preds = 0;
        for (uint32_t p : preds[loop.header_idx]) {
            if (!loop.body.count(p)) {
                non_loop_preds++;
                pre_header = p;
            }
        }
        if (non_loop_preds != 1 || pre_header == UINT32_MAX)
            continue;  // no safe pre-header
        // Hoisted code is appended to the preheader, so it must flow straight
        // into the header: a Branch-terminated predecessor would run it on the
        // non-loop path too (and after its own condition def).
        {
            const auto& pt = f.blocks[pre_header].term;
            if (pt.kind != TermKind::Jmp ||
                id_to_idx.count(pt.target) == 0 ||
                id_to_idx[pt.target] != loop.header_idx)
                continue;
        }

        // Record all definitions so an operand is accepted only when every
        // possible definition is outside the loop and dominates the preheader.
        // This is conservative for non-SSA VRegs, but never invents a reaching
        // value merely because its numerically named VReg appears elsewhere.
        std::unordered_map<VReg, std::vector<uint32_t>> def_blocks;
        std::set<VReg> loop_def_vregs;
        for (size_t bi = 0; bi < num_blocks; ++bi) {
            for (const auto& in : f.blocks[bi].instrs) {
                if (!in.dst || in.op == ThinOp::CopyBytes) continue;
                const bool in_loop = loop.body.count(static_cast<uint32_t>(bi)) != 0;
                def_blocks[in.dst].push_back(static_cast<uint32_t>(bi));
                if (in_loop) loop_def_vregs.insert(in.dst);
                if (defines_pair(in)) {  // implicit second word
                    def_blocks[in.dst + 1].push_back(static_cast<uint32_t>(bi));
                    if (in_loop) loop_def_vregs.insert(in.dst + 1);
                }
            }
        }

        auto is_invariant_vreg = [&](VReg v) -> bool {
            if (v == 0) return true;
            if (loop_def_vregs.count(v)) return false;
            auto defs = def_blocks.find(v);
            if (defs == def_blocks.end()) return true; // function live-in
            for (uint32_t def_block : defs->second)
                if (!dominates[pre_header][def_block]) return false;
            return true;
        };

        // Defs already chosen for hoisting in this run (discovery order is a
        // topological order of the chain) and where they sit in the body.
        std::unordered_map<VReg, std::pair<uint32_t, size_t>> hoisted_at;
        auto is_hoisted = [&](VReg v) { return hoisted_at.count(v) != 0; };
        // A chained operand must dominate its user inside the loop (defined
        // earlier on every path), else the user could observe a stale value.
        auto chained_ok = [&](VReg v, uint32_t ub, size_t ui) -> bool {
            auto it = hoisted_at.find(v);
            if (it == hoisted_at.end()) return false;
            const auto [db, di] = it->second;
            if (db == ub) return di < ui;
            return dominates[ub][db] != 0;
        };
        // Integer/bool-typed result with a frame home (new ops and anything
        // hoisted because of a chained operand).
        auto homed_int = [&](const ThinInstr& in) -> bool {
            if (in.meta.frame_off == 0) return false;
            if (in.meta.is_f32) return false;
            if (in.meta.type && (in.meta.type->is_float() ||
                                 is_pair_type(in.meta.type)))
                return false;
            return true;
        };
        auto operand_ok = [&](VReg v, uint32_t ub, size_t ui, bool& chained) {
            if (is_invariant_vreg(v)) return true;
            if (chained_ok(v, ub, ui)) { chained = true; return true; }
            return false;
        };
        auto is_invariant_instr = [&](const ThinInstr& in, uint32_t ub,
                                      size_t ui) -> bool {
            bool chained = false;
            switch (in.op) {
            case ThinOp::ConstInt:
            case ThinOp::ConstBool:
            case ThinOp::ConstFloat:
                return true;
            case ThinOp::Add:
            case ThinOp::Sub:
            case ThinOp::Mul:
                if (!operand_ok(in.src1, ub, ui, chained) ||
                    !operand_ok(in.src2, ub, ui, chained))
                    return false;
                return !chained || homed_int(in);
            case ThinOp::And:
            case ThinOp::Or:
            case ThinOp::Xor:
            case ThinOp::Shl:
            case ThinOp::Shr:
            case ThinOp::Neg:
            case ThinOp::Not:
            case ThinOp::BitNot:
                return operand_ok(in.src1, ub, ui, chained) &&
                       operand_ok(in.src2, ub, ui, chained) && homed_int(in);
            default:
                return false;
            }
        };

        // May `in` (a body instruction) move out of the loop? Its destination
        // must be a plain single-def, homed scalar whose frame home no other
        // loop instruction writes and no reader observes.
        auto dst_hoistable = [&](const ThinInstr& in) -> bool {
            if (in.dst == 0) return false;
            auto d = defs.find(in.dst);
            if (d == defs.end() || d->second != 1) return false;
            if (pair_words.count(in.dst) || reg_only.count(in.dst)) return false;
            if (defines_pair(in) || is_pair_type(in.meta.type)) return false;
            if (in.meta.frame_off != 0 && read_slots.count(in.meta.frame_off))
                return false;
            const bool escaped = home_escaped(in.dst);
            for (uint32_t bi : loop.body) {
                for (const auto& j : f.blocks[bi].instrs) {
                    if (&j == &in) continue;
                    bool writes;
                    if (j.op == ThinOp::StoreAddr || is_call_instr(j) ||
                        is_frame_alias_barrier(j)) {
                        // instr_writes_off answers "yes" to every StoreAddr;
                        // only an escaped home can really be reached by one.
                        writes = escaped ||
                                 (is_call_instr(j) &&
                                  writes_value_home(j, homes, in.dst));
                        if (!writes && j.op != ThinOp::StoreAddr &&
                            !is_call_instr(j))
                            writes = writes_value_home(j, homes, in.dst);
                    } else {
                        writes = writes_value_home(j, homes, in.dst);
                    }
                    if (writes) return false;
                }
            }
            return true;
        };

        // Collect hoistable instructions to a fixpoint (excluding the header
        // -- it may execute differently on the first vs later iterations).
        // Fixed scan order (ascending block, instruction order) repeated until
        // nothing new is found; `order` is the discovery order, in which every
        // chained operand precedes its user.
        std::vector<std::pair<uint32_t, size_t>> order;  // (block_idx, instr_idx)
        std::set<std::pair<uint32_t, size_t>> rejected_dst;  // dst_hoistable == false
        for (bool progress = true; progress;) {
            progress = false;
            for (uint32_t bi : loop.body) {
                if (bi == loop.header_idx) continue;  // skip header
                auto& instrs = f.blocks[bi].instrs;
                for (size_t ii = 0; ii < instrs.size(); ++ii) {
                    if (is_hoisted(instrs[ii].dst) && instrs[ii].dst) {
                        // already chosen (single-def: dst identifies it)
                        auto it = hoisted_at.find(instrs[ii].dst);
                        if (it->second == std::make_pair(bi, ii)) continue;
                    }
                    if (rejected_dst.count({bi, ii})) continue;
                    if (!is_invariant_instr(instrs[ii], bi, ii)) continue;
                    if (!dst_hoistable(instrs[ii])) {
                        rejected_dst.insert({bi, ii});
                        continue;
                    }
                    hoisted_at[instrs[ii].dst] = {bi, ii};
                    order.push_back({bi, ii});
                    progress = true;
                }
            }
        }
        std::vector<std::pair<uint32_t, size_t>> to_hoist = order;

        if (to_hoist.empty()) continue;

        // Preserve the original instruction order in the preheader. Collect
        // copies in forward block/instruction order, erase each source block
        // from the back to keep indices valid, then append the copies forward.
        std::vector<ThinInstr> hoisted;  // discovery (topological) order
        hoisted.reserve(to_hoist.size());
        for (const auto& [bi, ii] : to_hoist)
            hoisted.push_back(f.blocks[bi].instrs[ii]);
        std::sort(to_hoist.begin(), to_hoist.end());
        for (auto it = to_hoist.rbegin(); it != to_hoist.rend(); ++it) {
            const auto [bi, ii] = *it;
            f.blocks[bi].instrs.erase(
                f.blocks[bi].instrs.begin() + static_cast<ptrdiff_t>(ii));
        }
        auto& pre_hdr_instrs = f.blocks[pre_header].instrs;
        pre_hdr_instrs.insert(pre_hdr_instrs.end(),
                              std::make_move_iterator(hoisted.begin()),
                              std::make_move_iterator(hoisted.end()));
        changed = true;
    }

    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// StoreToLoadForwardPass: intra-block store-to-load forwarding
// ═══════════════════════════════════════════════════════════════════════════
//
// The IR backend stores every VReg to a frame slot (StoreFrame src1=vN off=X),
// then the next instruction loads it back (LoadFrame dst=vD off=X). This
// round-trip through memory is the #1 reason the IR backend is 1.2-1.9× slower
// than the tree-walker.
//
// This pass replaces LoadFrame dst=vD off=X with Move dst=vD src1=vN when a
// StoreFrame src1=vN off=X is the last writer to slot X (no intervening
// StoreFrame to the same offset). The emit's rax_vreg cache then keeps the
// result in rax (no frame load). Kill rule: a StoreFrame to offset X kills
// any pending forwarding for X. Only forwards within a block (no inter-block).

EmberPreserved StoreToLoadForwardPass::run(ThinFunction& f, EmberAnalysisManager&) {
    bool changed = false;
    // Allocates the forwarded Moves' private frame homes (created at the
    // first forward; its snapshot is the pre-forward function).
    std::optional<ThinIRMutation> mutation;
    // Never forward a register-only value (its StoreFrame is what homes it).
    const auto register_only = compute_register_only_vregs(f);
    const auto def_types = compute_vreg_def_types(f);
    // R3 / RV13: a fact dies when its stored VReg's own home is written (see
    // compute_value_homes): forwarding it after that point would extend the
    // VReg's live range past the rewrite and cost a new emitter-private home
    // that this pass's frame budget does not count.
    ValueHomes homes = compute_value_homes(f);
    auto def_type = [&](VReg v) -> const Type* {
        auto it = def_types.find(v);
        return it == def_types.end() ? nullptr : it->second;
    };
    // Value class of a frame access: 0 = integer word, 1 = float, 2 = pair.
    auto value_class = [](const Type* t) -> uint8_t {
        if (is_pair_type(t)) return 2;
        if (t && t->is_float()) return 1;
        return 0;
    };
    // A forwardable fact: the last exact StoreFrame to a slot. Forwarding a
    // LoadFrame to `Move dst, src` is only value-preserving when the load
    // reads back exactly what the store wrote: same value class, same width,
    // same float width, and a full-cell store (an exact-width packed-field
    // store, field_off == 1, writes only `width` bytes of the cell).
    struct Fact {
        VReg src = 0;
        int32_t span = 8;     // bytes the store wrote
        int32_t width = 8;
        uint8_t cls = 0;
        uint8_t is_f32 = 0;
        bool forwardable = false;
    };
    for (auto& blk : f.blocks) {
        std::unordered_map<int32_t, Fact> facts;  // frame_off -> last store
        // Second-word VRegs (dst + 1) of typed pair LoadFrames in this block.
        std::unordered_set<VReg> pair_word1;
        auto kill_overlapping = [&](int64_t begin, int64_t bytes) {
            for (auto it = facts.begin(); it != facts.end(); ) {
                const int64_t off = it->first;
                if (bytes > 0 && begin < off + it->second.span && off < begin + bytes)
                    it = facts.erase(it);
                else ++it;
            }
        };
        // Drop every fact whose stored VReg's home `in` writes (R3 / RV13).
        auto kill_home_written = [&](const ThinInstr& in) {
            for (auto it = facts.begin(); it != facts.end(); ) {
                if (writes_value_home(in, homes, it->second.src)) it = facts.erase(it);
                else ++it;
            }
        };
        for (auto& in : blk.instrs) {
            // Thin IR is SSA-like but deserialized/hand-built IR and later
            // transforms are not required to preserve strict SSA. Forwarding
            // the VReg name after it is redefined would read the NEW value,
            // not the value captured by the earlier store. CopyBytes is the
            // exception: its dst field is an input destination pointer. A
            // pair fact also depends on src+1.
            if (in.dst != 0 && in.op != ThinOp::CopyBytes) {
                const VReg d0 = in.dst;
                const VReg d1 = defines_pair(in) ? in.dst + 1 : in.dst;
                for (auto it = facts.begin(); it != facts.end(); ) {
                    const VReg s0 = it->second.src;
                    const VReg s1 = it->second.cls == 2 ? s0 + 1 : s0;
                    if (s0 == d0 || s0 == d1 || s1 == d0 || s1 == d1)
                        it = facts.erase(it);
                    else ++it;
                }
            }
            // Unknown calls/copies/addresses and computed stores may overwrite
            // any tracked slot. They are barriers, and a computed StoreFrame
            // must never establish an exact frame_off forwarding fact.
            if (is_frame_alias_barrier(in)) {
                facts.clear();
                continue;
            }
            if (in.op == ThinOp::StoreFrame) {
                // An exact local store overwrites every overlapping tracked
                // cell (a packed i32/u8 field next to a tracked slot), then
                // becomes the slot's fact.
                const Type* ty = in.meta.type ? in.meta.type : def_type(in.src1);
                Fact fact;
                fact.src = in.src1;
                fact.cls = value_class(ty);
                fact.width = in.meta.width;
                fact.is_f32 = (ty && ty->prim == Prim::F32) ? 1 : 0;
                if (fact.cls == 2) fact.span = 16;
                else if (fact.cls == 1) fact.span = fact.is_f32 ? 4 : 8;
                else if (in.meta.field_off != 0)
                    fact.span = std::max(1, std::min(8, in.meta.width));
                else fact.span = 8;
                fact.forwardable = in.src1 != 0 && in.meta.field_off == 0;
                kill_overlapping(in.meta.frame_off, fact.span);
                kill_home_written(in);
                // A store into its own value's home (`x = x`) leaves that
                // value with a rewritten home already: not forwardable.
                if (writes_value_home(in, homes, in.src1)) fact.forwardable = false;
                facts[in.meta.frame_off] = fact;
                continue;
            }
            if (in.op == ThinOp::LoadFrame && in.src1 == 0) {
                // Check if there's a pending store to this slot.
                auto it = facts.find(in.meta.frame_off);
                const Type* lty = in.meta.type;
                const uint8_t lcls = value_class(lty);
                const uint8_t lf32 = (lty && lty->prim == Prim::F32) ? 1 : 0;
                // A lambda pair is lowered as a typed 16-byte LoadFrame plus a
                // plain env-word LoadFrame (dst + 1). The plain env-word
                // StoreFrame's kill_overlapping above replaced the pair fact
                // with a word fact, so forwarding the env word alone would
                // read the old env while the typed body-word load stays live:
                // a later write of the variable then runs the new body on the
                // old env (host SIGSEGV). Never forward a pair's second word.
                if (lcls == 2 && lty && lty->is_lambda) {
                    pair_word1.insert(in.dst + 1);
                } else if (pair_word1.count(in.dst)) {
                    continue;
                }
                if (it != facts.end() && it->second.forwardable &&
                    it->second.cls == lcls && it->second.width == in.meta.width &&
                    it->second.is_f32 == lf32 &&
                    !register_only.count(it->second.src) &&
                    !(lcls == 2 && register_only.count(it->second.src + 1))) {
                    // The Move needs its OWN frame home. A LoadFrame's
                    // frame_off is the variable's mutable slot, not a home:
                    // keeping it made the forwarded VReg's home that slot,
                    // so a later write of the variable changed the value an
                    // already-evaluated read of it holds (PASSES R5 / F121,
                    // `let a = x; x = 5; return a;`). No home available
                    // (growth limit): keep the load.
                    if (!mutation) mutation.emplace(f, PassGrowthLimits{});
                    auto home = mutation->allocate_frame_bytes(lcls == 2 ? 16 : 8, 8);
                    if (home) {
                        // Forward: replace LoadFrame with Move.
                        in.op = ThinOp::Move;
                        in.src1 = it->second.src;
                        in.src2 = 0;
                        in.meta.frame_off = home.get();
                        changed = true;
                        // The Move's value now lives in its fresh home (the
                        // variable slot recorded for this def, its only one
                        // when the list has one entry, no longer is).
                        auto& hv = homes[in.dst];
                        const ValueHome fresh{home.get(), lcls == 2 ? 16 : 8};
                        if (hv.size() == 1) hv[0] = fresh;
                        else hv.push_back(fresh);
                    }
                }
                // A LoadFrame does NOT kill the store (the value is still there).
                continue;
            }
            // An instruction that WRITES a tracked frame slot directly
            // (CopyBytes whose dest range covers the slot, a producer's spill
            // home, a computed load's result home, aggregate initializers)
            // overwrites the stored value, so a later LoadFrame must re-read
            // the slot. A pair fact spans two cells.
            if (!facts.empty()) {
                for (auto it = facts.begin(); it != facts.end(); ) {
                    const bool written =
                        instr_writes_off(in, it->first) ||
                        (it->second.span > 8 && instr_writes_off(in, it->first + 8)) ||
                        writes_value_home(in, homes, it->second.src);
                    if (written) it = facts.erase(it);
                    else ++it;
                }
            }
        }
    }
    // Publish the new homes (next_local_off / frame_size). A failed commit
    // restores the pre-forward function (the destructor would as well).
    if (mutation && !mutation->commit()) return EmberPreserved::all();
    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// CopyPropPass: intra-block copy propagation
// ═══════════════════════════════════════════════════════════════════════════
//
// After store-to-load forwarding creates Move instrs, copy propagation replaces
// uses of the Move's dst with its src. Then DCE removes the dead Move.
//
// Move dst=vD src1=vN → for all subsequent instructions in the same block (until
// vD or vN is redefined), replace any use of vD with vN.

EmberPreserved CopyPropPass::run(ThinFunction& f, EmberAnalysisManager&) {
    bool changed = false;
    // Pair operands ({base, base+1}, see pair_operand_words) are read by
    // adjacency: renaming the base to its copy root is only sound when the
    // second word's root is exactly root+1.
    const auto def_types = compute_vreg_def_types(f);
    // Never rename a use to a register-only root (extends its live range).
    const auto register_only = compute_register_only_vregs(f);
    // R3 / RV13: nor to a root whose own frame home was written since the
    // copy (compute_value_homes): that extends the root past the rewrite and
    // costs a new emitter-private home that nothing charges when it is
    // created (copyprop runs no ThinIRMutation, and the budgets of earlier
    // passes were sized before the home existed).
    const ValueHomes homes = compute_value_homes(f);
    auto has_pair_home = [&](VReg v) {
        auto it = homes.find(v);
        if (it == homes.end()) return false;
        for (const ValueHome& h : it->second) if (h.span > 8) return true;
        return false;
    };
    for (auto& blk : f.blocks) {
        // Map: VReg → the VReg it's a copy of (from a Move).
        std::unordered_map<VReg, VReg> copy_map;
        auto resolve = [&](VReg v) -> VReg {
            // Follow copy chains (v → v2 → v3 ...) to the root. Malformed or
            // transient cyclic maps must not spin forever.
            VReg cur = v;
            std::unordered_set<VReg> visited;
            while (true) {
                auto it = copy_map.find(cur);
                if (it == copy_map.end() || !visited.insert(cur).second) break;
                cur = it->second;
            }
            return cur;
        };
        for (auto& in : blk.instrs) {
            std::vector<VReg> pair_bases;
            pair_operand_words(in, def_types,
                               [&](VReg b) { pair_bases.push_back(b); });
            auto renamable = [&](VReg v) -> bool {
                if (std::find(pair_bases.begin(), pair_bases.end(), v) == pair_bases.end())
                    return true;
                return resolve(v + 1) == resolve(v) + 1;
            };
            // Pair-ness of a Move is decided on its ORIGINAL source operand
            // (the rename below may change in.src1).
            const bool pair_move = in.op == ThinOp::Move && in.src1 != 0 &&
                std::find(pair_bases.begin(), pair_bases.end(), in.src1) != pair_bases.end();
            // First: replace uses of this instr's src1/src2/args with their
            // copy-propagated roots.
            if (in.src1 && copy_map.count(in.src1) && renamable(in.src1)) {
                in.src1 = resolve(in.src1);
                changed = true;
            }
            if (in.src2 && copy_map.count(in.src2)) {
                in.src2 = resolve(in.src2);
                changed = true;
            }
            for (auto& a : in.args) {
                if (a && copy_map.count(a) && renamable(a)) {
                    a = resolve(a);
                    changed = true;
                }
            }
            // Handle the terminator too (cond/ret are in term, but term is
            // separate from instrs — handled after the loop below).

            // Now handle this instr's dst:
            if (in.dst && in.op != ThinOp::CopyBytes) {
                const bool defines_two = defines_pair(in) || pair_move;
                // Kill any copy entry whose VALUE depends on this dst (or on
                // its implicit second word), then (re)record this def.
                for (auto it = copy_map.begin(); it != copy_map.end(); ) {
                    if (it->second == in.dst ||
                        (defines_two && it->second == in.dst + 1))
                        it = copy_map.erase(it);
                    else ++it;
                }
                // If this is a Move, record the copy. A pair Move also copies
                // the second word (dst+1 <- src1+1).
                if (in.op == ThinOp::Move && in.src1) {
                    const VReg root = resolve(in.src1);
                    const VReg root2 = pair_move ? resolve(in.src1 + 1) : 0;
                    if (register_only.count(root) ||
                        (pair_move && register_only.count(root2))) {
                        copy_map.erase(in.dst);
                        if (pair_move) copy_map.erase(in.dst + 1);
                    } else {
                        copy_map[in.dst] = root;
                        if (pair_move) copy_map[in.dst + 1] = root2;
                    }
                } else {
                    // Any other producing instr kills the copy for its dst.
                    copy_map.erase(in.dst);
                    if (defines_two) copy_map.erase(in.dst + 1);
                }
                // Self-copies (a Move whose root is itself) carry no fact.
                if (copy_map.count(in.dst) && copy_map[in.dst] == in.dst)
                    copy_map.erase(in.dst);
                if (defines_two && copy_map.count(in.dst + 1) &&
                    copy_map[in.dst + 1] == in.dst + 1)
                    copy_map.erase(in.dst + 1);
            }
            // R3 / RV13: `in` rewrote (part of) a root's home: later uses of
            // its copies keep reading the copies. A pair's second word r+1
            // has no def of its own; the pair home of r covers it.
            if (!copy_map.empty()) {
                for (auto it = copy_map.begin(); it != copy_map.end(); ) {
                    const VReg r = it->second;
                    const bool written = writes_value_home(in, homes, r) ||
                        (r > 1 && has_pair_home(r - 1) &&
                         writes_value_home(in, homes, r - 1));
                    if (written) it = copy_map.erase(it);
                    else ++it;
                }
            }
        }
        // Handle the terminator's cond/ret.
        if (blk.term.cond && copy_map.count(blk.term.cond)) {
            blk.term.cond = resolve(blk.term.cond);
            changed = true;
        }
        if (blk.term.ret && copy_map.count(blk.term.ret) &&
            (!is_pair_type(f.ret_type) ||
             resolve(blk.term.ret + 1) == resolve(blk.term.ret) + 1)) {
            blk.term.ret = resolve(blk.term.ret);
            changed = true;
        }
    }
    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// InstCombinePass: intra-block identity-fold of binary ops
// ═══════════════════════════════════════════════════════════════════════════
//
// Identity-fold binary ops where one operand is a known constant. Iterate
// within each block, tracking a VReg→constant-value map from ConstInt/
// ConstBool/ConstFloat defs. When a BinOp has a constant operand that makes
// it an identity, replace it with a Move (or ConstInt 0 for self-annihilation).
// Keep meta.frame_off on the replacement Move so emit still treats the dst as
// frame-backed. Kill a constant-map entry when its VReg is redefined by a
// non-ConstInt instr.

EmberPreserved InstCombinePass::run(ThinFunction& f, EmberAnalysisManager&) {
    bool changed = false;
    for (auto& blk : f.blocks) {
        // VReg → known constant int value. Only int constants are tracked
        // (the identity folds below are all integer ops). ConstFloat is not
        // tracked here — float identity folds are a separate concern.
        std::unordered_map<VReg, int64_t> vreg_const;
        auto is_const = [&](VReg v) -> bool {
            return v != 0 && vreg_const.count(v);
        };
        auto get_const = [&](VReg v) -> int64_t {
            auto it = vreg_const.find(v);
            return it != vreg_const.end() ? it->second : 0;
        };

        for (auto& in : blk.instrs) {
            // Record constants from ConstInt / ConstBool defs.
            if (in.op == ThinOp::ConstInt || in.op == ThinOp::ConstBool) {
                if (in.dst) vreg_const[in.dst] = in.imm.i;
                continue;
            }

            // The set of foldable int binops (matches ConstPropPass's set).
            if (!is_foldable_int_binop(in.op)) {
                // Non-foldable producing instr: kill the dst's constant entry.
                if (in.dst) vreg_const.erase(in.dst);
                continue;
            }

            // Resolve the two operands. src2==0 means the immediate form
            // (the constant is in imm.i) — that's a known constant too.
            bool a_const = is_const(in.src1);
            bool b_const = (in.src2 == 0) || is_const(in.src2);
            int64_t a_val = get_const(in.src1);
            int64_t b_val = (in.src2 == 0) ? in.imm.i : get_const(in.src2);

            // Helper: build a Move dst=dst src1=other, keeping meta.frame_off.
            // `other` must be a real VReg: in the immediate form (src2 == 0)
            // the second operand is imm.i, NOT VReg 0, and a `Move dst, v0`
            // makes the emitters read whatever the scratch register holds.
            // Refuse (leave the instruction unchanged) instead.
            auto make_move = [&](VReg other) -> bool {
                if (other == 0) return false;
                in.op = ThinOp::Move;
                in.src1 = other;
                in.src2 = 0;
                // imm is irrelevant for Move; leave meta intact (frame_off,
                // width, etc. — emit still treats the dst as frame-backed).
                return true;
            };
            auto make_const = [&](int64_t value) {
                in.op = ThinOp::ConstInt;
                in.imm.i = value;
                in.src1 = 0;
                in.src2 = 0;
                // Keep meta (frame_off so emit still backs the dst).
            };
            auto make_const0 = [&]() { make_const(0); };

            // The identity constant is src1 and the result is "the other
            // operand" = src2. In the immediate form (src2 == 0) that operand
            // is imm.i, so the result is a constant: fold it width-normalized
            // exactly as ConstProp does (`id OP imm` == imm after
            // normalization). This is the shape `0 + imm`, `1 * imm`,
            // `0 | imm`, `0 ^ imm`, `-1 & imm` takes after forward/copyprop
            // (or after this pass's own x*0 -> 0 fold); it used to become
            // `Move dst, v0`.
            auto make_src2_value = [&]() -> bool {
                if (in.src2 != 0) return make_move(in.src2);
                int64_t result = 0;
                if (!fold_int_binop(in.op, a_val, b_val, in.meta.width,
                                    in.meta.is_unsigned != 0, in.meta.type, &result))
                    return false;
                make_const(result);
                return true;
            };

            bool folded = false;
            switch (in.op) {
            case ThinOp::Add:
                // x+0 → x, 0+x → x
                if (b_const && b_val == 0) { folded = make_move(in.src1); }
                else if (a_const && a_val == 0) { folded = make_src2_value(); }
                break;
            case ThinOp::Sub:
                // x-0 → x
                if (b_const && b_val == 0) { folded = make_move(in.src1); }
                // x-x → 0 (both operands the same VReg)
                else if (in.src1 != 0 && in.src1 == in.src2) { make_const0(); folded = true; }
                break;
            case ThinOp::Mul:
                // x*1 → x, 1*x → x
                if (b_const && b_val == 1) { folded = make_move(in.src1); }
                else if (a_const && a_val == 1) { folded = make_src2_value(); }
                // x*0 → 0, 0*x → 0 (either operand const 0)
                else if ((a_const && a_val == 0) || (b_const && b_val == 0)) {
                    make_const0(); folded = true;
                }
                break;
            case ThinOp::Div:
                // x/1 → x. Do NOT fold x/0.
                if (b_const && b_val == 1) { folded = make_move(in.src1); }
                break;
            case ThinOp::Or:
                // x|0 → x, 0|x → x
                if (b_const && b_val == 0) { folded = make_move(in.src1); }
                else if (a_const && a_val == 0) { folded = make_src2_value(); }
                // x|x → x
                else if (in.src1 != 0 && in.src1 == in.src2) { folded = make_move(in.src1); }
                break;
            case ThinOp::And:
                // x&-1 → x (all-ones), -1&x → x
                if (b_const && b_val == -1) { folded = make_move(in.src1); }
                else if (a_const && a_val == -1) { folded = make_src2_value(); }
                // x&x → x
                else if (in.src1 != 0 && in.src1 == in.src2) { folded = make_move(in.src1); }
                // x&0 → 0, 0&x → 0
                else if ((a_const && a_val == 0) || (b_const && b_val == 0)) {
                    make_const0(); folded = true;
                }
                break;
            case ThinOp::Xor:
                // x^0 → x, 0^x → x
                if (b_const && b_val == 0) { folded = make_move(in.src1); }
                else if (a_const && a_val == 0) { folded = make_src2_value(); }
                // x^x → 0
                else if (in.src1 != 0 && in.src1 == in.src2) { make_const0(); folded = true; }
                break;
            case ThinOp::Shl:
            case ThinOp::Shr:
                // x<<0 → x, x>>0 → x. Do NOT fold shift-by-const-nonzero here.
                if (b_const && b_val == 0) { folded = make_move(in.src1); }
                break;
            default:
                break;
            }

            if (folded) {
                changed = true;
                // The dst is now either a Move of an existing VReg (not a known
                // constant in general) or a ConstInt 0. Update the map.
                if (in.op == ThinOp::ConstInt) {
                    if (in.dst) vreg_const[in.dst] = in.imm.i;
                } else {
                    // Move: propagate the constant if the src is constant.
                    if (in.dst) {
                        if (is_const(in.src1)) vreg_const[in.dst] = get_const(in.src1);
                        else vreg_const.erase(in.dst);
                    }
                }
            } else {
                // Not folded: the BinOp's dst is not a known constant.
                if (in.dst) vreg_const.erase(in.dst);
            }
        }
    }
    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// DeadStoreElimPass: intra-block dead store elimination
// ═══════════════════════════════════════════════════════════════════════════
//
// Within each block, track the pending (not yet read) StoreFrames with the
// byte range each one wrote. A later StoreFrame that CERTAINLY overwrites ALL
// of a pending store's bytes, with no intervening reader of any of them,
// makes that earlier store dead: remove it. Iterate to fixpoint within each
// block.
//
// Ranges, not offsets (PASSES R3 / K3-N3): the lowering writes exact-width
// stores (packed field stores and 8/4/2/1-byte zero-fill / copy chunks,
// field_off == 1). After `let mut s: S; s.a = 5;` (S = {a: u8, b: i64}) the
// 8-byte zero chunk at s and the 1-byte s.a store share an offset, but the
// chunk also initializes s.b's first 7 bytes: it is NOT dead. The killer's
// span is a lower bound (frame_store_span_min), the victim's an upper bound
// (frame_store_span_max), and any reader overlapping a pending range keeps it.

EmberPreserved DeadStoreElimPass::run(ThinFunction& f, EmberAnalysisManager&) {
    bool changed = false;
    const DefTypes def_types = compute_vreg_def_types(f);
    struct Pending { size_t idx; int32_t off; int32_t span; };
    for (auto& blk : f.blocks) {
        bool block_changed = true;
        while (block_changed) {
            block_changed = false;
            std::vector<Pending> pending;
            auto& instrs = blk.instrs;
            for (size_t i = 0; i < instrs.size(); ++i) {
                ThinInstr& in = instrs[i];
                // These operations may read every frame slot, so every pending
                // store is live and cannot be removed as overwritten later.
                if (is_frame_alias_barrier(in)) {
                    pending.clear();
                    continue;
                }
                if (in.op == ThinOp::StoreFrame) {
                    // Alias-barrier handling above excludes computed stores;
                    // only exact local slots reach this tracking path.
                    const int64_t lo = in.meta.frame_off;
                    const int64_t hi = lo + frame_store_span_min(in, def_types);
                    size_t dead_idx = SIZE_MAX;
                    for (const Pending& p : pending)
                        if (p.off >= lo && int64_t(p.off) + p.span <= hi) {
                            dead_idx = p.idx;
                            break;
                        }
                    if (dead_idx != SIZE_MAX) {
                        // A prior StoreFrame whose every byte this store
                        // overwrites, with no reader in between: dead.
                        instrs.erase(instrs.begin() + ptrdiff_t(dead_idx));
                        // Indices shifted; restart this block's scan.
                        block_changed = true;
                        changed = true;
                        break;
                    }
                    pending.push_back({i, in.meta.frame_off,
                                       frame_store_span_max(in, def_types)});
                } else {
                    // Any reader of a pending range keeps that store (it was
                    // read between the two stores). The reader set mirrors
                    // compute_read_slots (LoadFrame overlap, CopyBytes source,
                    // FieldAddr, escaped addresses, computed loads, struct
                    // call args).
                    pending.erase(
                        std::remove_if(pending.begin(), pending.end(),
                                       [&](const Pending& p) {
                                           return instr_reads_range(in, p.off, p.span);
                                       }),
                        pending.end());
                }
            }
        }
    }
    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// BoundsCheckElimPass: canonical fixed-array loop bounds-check elimination
// ═══════════════════════════════════════════════════════════════════════════
//
// This intentionally recognizes only the simple loop shape emitted for
//
//   i = 0; while (i < N) { ... a[i] ...; i = i + 1; }
//
// The pass removes a fixed-array BoundsCheck only after proving all of:
//   * the header's controlling comparison is the signed/unsigned i < N;
//   * i is loaded from one frame slot initialized to zero in the preheader;
//   * the body has one non-wrapping +1 update to that slot, after the access;
//   * the CFG is a single body and latch with no alternate entries/exits;
//   * no call, unknown copy, or indirect write can change the induction slot;
//   * the check length is the same immediate N and its IndexAddr is fixed-base.
//
// This narrow proof is deliberate: a missed optimization costs performance,
// while a false positive turns a recoverable bounds trap into memory unsafety.

namespace {

const ThinInstr* last_def_before(const ThinBlock& blk, VReg v, size_t before,
                                 size_t* index = nullptr) {
    if (v == 0) return nullptr;
    before = std::min(before, blk.instrs.size());
    for (size_t i = before; i-- > 0;) {
        if (blk.instrs[i].dst == v) {
            if (index) *index = i;
            return &blk.instrs[i];
        }
    }
    return nullptr;
}

bool const_before(const ThinBlock& blk, VReg v, size_t before, int64_t* value) {
    // Follow only local Move chains. Thin IR is not SSA, so each lookup is
    // relative to the use and therefore observes the last reaching local def.
    for (unsigned depth = 0; depth < 8 && v != 0; ++depth) {
        size_t def_index = 0;
        const ThinInstr* def = last_def_before(blk, v, before, &def_index);
        if (!def) return false;
        if (def->op == ThinOp::ConstInt || def->op == ThinOp::ConstBool) {
            *value = def->imm.i;
            return true;
        }
        if (def->op != ThinOp::Move || def->src1 == 0) return false;
        v = def->src1;
        before = def_index;
    }
    return false;
}

bool load_of_slot_before(const ThinBlock& blk, VReg v, size_t before,
                         int32_t slot, size_t* load_index = nullptr) {
    size_t def_index = 0;
    const ThinInstr* def = last_def_before(blk, v, before, &def_index);
    if (!def || def->op != ThinOp::LoadFrame || def->src1 != 0 ||
        def->meta.frame_off != slot)
        return false;
    if (load_index) *load_index = def_index;
    return true;
}

bool load_slot_through_moves(const ThinBlock& blk, VReg v, size_t before,
                             int32_t* slot_out, int32_t* width_out = nullptr) {
    for (unsigned depth = 0; depth < 8 && v != 0; ++depth) {
        size_t def_index = 0;
        const ThinInstr* def = last_def_before(blk, v, before, &def_index);
        if (!def) return false;
        if (def->op == ThinOp::LoadFrame && def->src1 == 0 &&
            def->meta.frame_off != 0) {
            if (slot_out) *slot_out = def->meta.frame_off;
            if (width_out) *width_out = def->meta.width;
            return true;
        }
        if (def->op != ThinOp::Move || def->src1 == 0) return false;
        v = def->src1;
        before = def_index;
    }
    return false;
}

bool load_slot_plus_one(const ThinBlock& blk, VReg v, size_t before,
                        int32_t* slot_out, int32_t* width_out = nullptr) {
    for (unsigned depth = 0; depth < 8 && v != 0; ++depth) {
        size_t def_index = 0;
        const ThinInstr* def = last_def_before(blk, v, before, &def_index);
        if (!def) return false;
        if (def->op == ThinOp::Move && def->src1 != 0) {
            v = def->src1;
            before = def_index;
            continue;
        }
        if (def->op != ThinOp::Add || def->meta.width != 8) return false;
        int64_t c = 0;
        if (def->src1 != 0 && def->src2 == 0) {
            if (def->imm.i != 1) return false;
            return load_slot_through_moves(blk, def->src1, def_index, slot_out, width_out);
        }
        if (def->src1 != 0 && def->src2 != 0) {
            if (const_before(blk, def->src2, def_index, &c) && c == 1)
                return load_slot_through_moves(blk, def->src1, def_index, slot_out, width_out);
            if (const_before(blk, def->src1, def_index, &c) && c == 1)
                return load_slot_through_moves(blk, def->src2, def_index, slot_out, width_out);
        }
        return false;
    }
    return false;
}

bool intervals_overlap(int64_t a_begin, int64_t a_size,
                       int64_t b_begin, int64_t b_size) {
    if (a_size <= 0 || b_size <= 0) return true;
    const int64_t a_end = a_begin + a_size;
    const int64_t b_end = b_begin + b_size;
    return a_begin < b_end && b_begin < a_end;
}

int64_t frame_store_bytes(const ThinInstr& in) {
    // A slice or lambda pair writes two words; an untyped store may be one.
    if (!in.meta.type || is_pair_type(in.meta.type)) return 16;
    // Ordinary scalar locals occupy eight-byte homes. field_off is the
    // lowerer's marker for an exact-width packed aggregate-field write.
    return in.meta.field_off != 0 ? std::max<int32_t>(1, in.meta.width) : 8;
}

bool bound_fits_compare(int64_t bound, int32_t width, bool is_unsigned) {
    if (bound <= 0 || (width != 1 && width != 2 && width != 4 && width != 8))
        return false;
    if (width == 8) return true; // positive int64 fits either i64 or u64
    const unsigned bits = static_cast<unsigned>(width * 8);
    const uint64_t max = is_unsigned
        ? ((uint64_t{1} << bits) - 1)
        : ((uint64_t{1} << (bits - 1)) - 1);
    return static_cast<uint64_t>(bound) <= max;
}


// ─── Counted-loop range facts (shared analysis; used by lsr's Mod rewrite) ───
//
// A "counted loop" here is lowering's four-block while shape
//   P -> H -> B -> L -> H       (H exits to X)
// whose header tests `x < N` (wrapped `(x < N) == 0`, direct Lt, or direct Ge
// with the branch sense swapped) for a constant N > 0, whose single induction
// variable starts at a constant >= 0 in P, and whose only in-loop update is
// `iv = iv + c` with a constant c >= 0 that cannot wrap the compare type
// before the bound is reached. Inside B and L (entered only via H's body edge)
// the value read at the top of an iteration therefore lies in [0, N). The
// induction variable is either a VReg (ssa/forward form) or a frame slot.
// v1 is deliberately narrow: when in doubt the loop is rejected.

struct LoopCfg {
    std::unordered_map<uint32_t, size_t> id_to_index;
    std::vector<std::vector<size_t>> preds;
    std::vector<uint8_t> reachable;
    // dominates[b][d] == 1: d dominates b (the LICM convention).
    std::vector<std::vector<uint8_t>> dominates;
};

bool build_loop_cfg(const ThinFunction& f, LoopCfg& cfg) {
    const size_t n = f.blocks.size();
    if (n == 0) return false;
    cfg.id_to_index.reserve(n);
    for (size_t i = 0; i < n; ++i)
        if (!cfg.id_to_index.emplace(f.blocks[i].id, i).second) return false;
    cfg.preds.assign(n, {});
    auto edge = [&](size_t from, uint32_t target) {
        auto it = cfg.id_to_index.find(target);
        if (it == cfg.id_to_index.end()) return false;
        cfg.preds[it->second].push_back(from);
        return true;
    };
    std::vector<std::vector<size_t>> succs(n);
    for (size_t i = 0; i < n; ++i) {
        const ThinTerm& t = f.blocks[i].term;
        if (t.kind == TermKind::Jmp) {
            if (!edge(i, t.target)) return false;
            succs[i].push_back(cfg.id_to_index[t.target]);
        } else if (t.kind == TermKind::Branch) {
            if (!edge(i, t.target) || !edge(i, t.false_target)) return false;
            succs[i].push_back(cfg.id_to_index[t.target]);
            succs[i].push_back(cfg.id_to_index[t.false_target]);
        }
    }
    cfg.reachable.assign(n, 0);
    std::vector<size_t> work{0};
    cfg.reachable[0] = 1;
    while (!work.empty()) {
        const size_t b = work.back();
        work.pop_back();
        for (size_t s : succs[b])
            if (!cfg.reachable[s]) { cfg.reachable[s] = 1; work.push_back(s); }
    }
    cfg.dominates.assign(n, std::vector<uint8_t>(n, 0));
    for (size_t b = 0; b < n; ++b) {
        if (!cfg.reachable[b]) continue;
        if (b == 0) cfg.dominates[b][0] = 1;
        else cfg.dominates[b] = cfg.reachable;
    }
    for (bool again = true; again;) {
        again = false;
        for (size_t b = 1; b < n; ++b) {
            if (!cfg.reachable[b]) continue;
            std::vector<uint8_t> next(n, 1);
            bool have = false;
            for (size_t p : cfg.preds[b]) {
                if (!cfg.reachable[p]) continue;
                if (!have) { next = cfg.dominates[p]; have = true; }
                else for (size_t d = 0; d < n; ++d) next[d] &= cfg.dominates[p][d];
            }
            if (!have) std::fill(next.begin(), next.end(), uint8_t{0});
            next[b] = 1;
            if (next != cfg.dominates[b]) { cfg.dominates[b] = std::move(next); again = true; }
        }
    }
    return true;
}

bool instr_defines_vreg(const ThinInstr& in, VReg v) {
    if (v == 0 || in.dst == 0 || in.op == ThinOp::CopyBytes) return false;
    return in.dst == v || (defines_pair(in) && in.dst + 1 == v);
}

// Pair-aware definition count of v in one block / the whole function.
unsigned block_def_count(const ThinBlock& blk, VReg v) {
    unsigned n = 0;
    for (const ThinInstr& in : blk.instrs) n += instr_defines_vreg(in, v);
    return n;
}

// The unique function-wide definition of v (pair-aware), if there is exactly one.
bool single_def_site(const ThinFunction& f, VReg v, size_t* block, size_t* index) {
    unsigned n = 0;
    for (size_t b = 0; b < f.blocks.size(); ++b)
        for (size_t i = 0; i < f.blocks[b].instrs.size(); ++i)
            if (instr_defines_vreg(f.blocks[b].instrs[i], v)) {
                if (++n > 1) return false;
                *block = b; *index = i;
            }
    if (n != 1) return false;
    return true;
}

// Constant value of v as read at (block bi, before instruction `pos`).
// First the local reaching def (ConstInt/ConstBool or a Move chain); with no
// local def, only a VReg with exactly ONE function-wide definition (a
// ConstInt/ConstBool or a Move of such) whose block strictly dominates bi.
bool const_value(const ThinFunction& f, const LoopCfg& cfg, VReg v, size_t bi,
                 size_t pos, int64_t* out) {
    for (unsigned depth = 0; depth < 8 && v != 0; ++depth) {
        size_t idx = 0;
        const ThinInstr* def = last_def_before(f.blocks[bi], v, pos, &idx);
        if (!def) {
            size_t db = 0, di = 0;
            if (!single_def_site(f, v, &db, &di)) return false;
            if (db == bi || !cfg.dominates[bi][db]) return false;
            bi = db; pos = di + 1; // re-read the single def below
            def = &f.blocks[db].instrs[di];
            idx = di;
        }
        if (defines_pair(*def)) return false;
        if (def->op == ThinOp::ConstInt || def->op == ThinOp::ConstBool) {
            *out = def->imm.i;
            return true;
        }
        if (def->op != ThinOp::Move || def->src1 == 0) return false;
        v = def->src1;
        pos = idx;
    }
    return false;
}

// Follow a local Move chain backwards from (blk, pos). Returns the terminating
// non-Move def (nullptr when the chain ends at a VReg with no local def); v is
// updated to the chain's last VReg (0 on a too-long chain).
const ThinInstr* local_root(const ThinBlock& blk, VReg& v, size_t pos,
                            size_t* idx = nullptr) {
    for (unsigned depth = 0; depth < 16; ++depth) {
        size_t di = 0;
        const ThinInstr* def = last_def_before(blk, v, pos, &di);
        if (!def) return nullptr;
        if (def->op == ThinOp::Move && def->src1 != 0 && !defines_pair(*def)) {
            v = def->src1; pos = di;
            continue;
        }
        if (idx) *idx = di;
        return def;
    }
    v = 0;
    return nullptr;
}

bool plain_int_type(const Type* t) {
    return t && t->is_int() && !t->is_gc_ref && !t->is_fn_handle;
}

// Largest value of the compare type, as an unsigned magnitude.
uint64_t compare_type_max(int32_t width, bool is_unsigned) {
    if (width == 8) return is_unsigned ? UINT64_MAX : uint64_t(INT64_MAX);
    const unsigned bits = static_cast<unsigned>(width * 8);
    return is_unsigned ? ((uint64_t{1} << bits) - 1) : ((uint64_t{1} << (bits - 1)) - 1);
}

struct RangeLoop {
    size_t hi = 0, bi = 0, li = 0, pi = 0;
    int32_t width = 8;
    bool cmp_unsigned = false;
    bool vreg_form = true;
    VReg hv = 0;          // vreg form: the induction VReg
    int32_t slot = 0;     // frame form: the induction slot
    size_t upd_block = 0; // block / index of the sole in-loop update (D / StoreFrame)
    size_t upd_index = 0;
};

// Iteration order of (block, index) inside B -> L.
size_t iteration_order(const RangeLoop& L, size_t block, size_t index) {
    return (block == L.li ? (size_t{1} << 40) : 0) + index;
}

// Does `A` (an Add at (blk, a_idx)) compute `root + c` for the induction root
// (resolved by `is_root`) with a constant c >= 0 and the loop's compare width?
bool match_iv_add(const ThinFunction& f, const LoopCfg& cfg, const ThinBlock& blk,
                  size_t blk_index, const ThinInstr& A, size_t a_idx,
                  int32_t width, const std::function<bool(VReg)>& is_root,
                  int64_t* step) {
    if (A.op != ThinOp::Add || A.meta.width != width || !plain_int_type(A.meta.type))
        return false;
    auto root_operand = [&](VReg v) {
        if (v == 0) return false;
        return is_root(v);
    };
    int64_t c = 0;
    if (root_operand(A.src1)) {
        if (A.src2 == 0) c = A.imm.i;
        else if (!const_value(f, cfg, A.src2, blk_index, a_idx, &c)) return false;
    } else if (A.src2 != 0 && root_operand(A.src2) && A.src1 != 0) {
        if (!const_value(f, cfg, A.src1, blk_index, a_idx, &c)) return false;
    } else {
        return false;
    }
    if (c < 0) return false;
    *step = c;
    return true;
}

// Prove the counted-loop facts for the loop headed by block `hi`.
bool analyze_counted_loop(const ThinFunction& f, const LoopCfg& cfg, size_t hi,
                          const ValueHomes& homes, const DefTypes& types,
                          RangeLoop& L) {
    const ThinBlock& H = f.blocks[hi];
    if (H.term.kind != TermKind::Branch || cfg.preds[hi].size() != 2 ||
        !cfg.reachable[hi])
        return false;

    // --- header predicate ---
    size_t wi = 0;
    const ThinInstr* c0 = last_def_before(H, H.term.cond, H.instrs.size(), &wi);
    if (!c0 || c0->op != ThinOp::Cmp) return false;
    const ThinInstr* cmp = nullptr;
    size_t cmp_idx = 0;
    uint32_t body_id = 0, exit_id = 0;
    if (c0->meta.cmp == 0) {  // wrapped: w = (inner == 0); w ? exit : body
        VReg inner = 0;
        int64_t z = 1;
        if (c0->src1 != 0 && const_value(f, cfg, c0->src1, hi, wi, &z) && z == 0)
            inner = c0->src2;
        else if (c0->src2 != 0 && const_value(f, cfg, c0->src2, hi, wi, &z) && z == 0)
            inner = c0->src1;
        if (inner == 0) return false;
        cmp = last_def_before(H, inner, wi, &cmp_idx);
        if (!cmp || cmp->op != ThinOp::Cmp || cmp->meta.cmp != 2) return false;
        exit_id = H.term.target; body_id = H.term.false_target;
    } else if (c0->meta.cmp == 2) {  // Lt ? body : exit
        cmp = c0; cmp_idx = wi;
        body_id = H.term.target; exit_id = H.term.false_target;
    } else if (c0->meta.cmp == 5) {  // Ge ? exit : body
        cmp = c0; cmp_idx = wi;
        exit_id = H.term.target; body_id = H.term.false_target;
    } else {
        return false;
    }
    if (cmp->src1 == 0) return false;
    L.width = cmp->meta.width;
    L.cmp_unsigned = cmp->meta.is_unsigned != 0;
    int64_t bound = 0;
    if (cmp->src2 == 0) bound = cmp->imm.i;
    else if (!const_value(f, cfg, cmp->src2, hi, cmp_idx, &bound)) return false;
    if (!bound_fits_compare(bound, L.width, L.cmp_unsigned)) return false;
    const uint64_t type_max = compare_type_max(L.width, L.cmp_unsigned);

    // --- four-block shape ---
    auto bf = cfg.id_to_index.find(body_id);
    auto ef = cfg.id_to_index.find(exit_id);
    if (bf == cfg.id_to_index.end() || ef == cfg.id_to_index.end()) return false;
    const size_t bi = bf->second, ei = ef->second;
    if (bi == hi || ei == hi || ei == bi) return false;
    if (cfg.preds[bi].size() != 1 || cfg.preds[bi][0] != hi) return false;
    const ThinBlock& B = f.blocks[bi];
    if (B.term.kind != TermKind::Jmp) return false;
    auto lf = cfg.id_to_index.find(B.term.target);
    if (lf == cfg.id_to_index.end()) return false;
    const size_t li = lf->second;
    if (li == hi || li == bi || cfg.preds[li].size() != 1 || cfg.preds[li][0] != bi)
        return false;
    const ThinBlock& Lb = f.blocks[li];
    if (Lb.term.kind != TermKind::Jmp || Lb.term.target != H.id) return false;
    size_t pi = f.blocks.size();
    bool saw_latch = false;
    for (size_t p : cfg.preds[hi]) {
        if (p == li && !saw_latch) { saw_latch = true; continue; }
        pi = p;
    }
    if (!saw_latch || pi == f.blocks.size() || pi == hi || pi == bi || pi == li)
        return false;
    const ThinBlock& P = f.blocks[pi];
    if (P.term.kind != TermKind::Jmp || P.term.target != H.id) return false;
    if (!cfg.reachable[pi] || !cfg.reachable[bi] || !cfg.reachable[li]) return false;
    L.hi = hi; L.bi = bi; L.li = li; L.pi = pi;

    // --- loop content restrictions ---
    for (size_t b : {hi, bi, li})
        for (const ThinInstr& in : f.blocks[b].instrs)
            if (is_frame_alias_barrier(in) || in.op == ThinOp::StringDecrypt) return false;

    auto init_ok = [&](int64_t v) { return v >= 0 && uint64_t(v) <= type_max; };
    auto step_ok = [&](int64_t c) {
        // N-1 (the largest in-body value) + c must not wrap the compare type.
        return c >= 0 && uint64_t(c) <= type_max - uint64_t(bound - 1);
    };

    // --- frame form: x is `LoadFrame S` ---
    size_t xi = 0;
    const ThinInstr* xdef = last_def_before(H, cmp->src1, cmp_idx, &xi);
    if (xdef && xdef->op == ThinOp::LoadFrame) {
        if (xdef->src1 != 0 || xdef->meta.field_off != 0 || xdef->meta.frame_off == 0 ||
            xdef->meta.width != L.width || !plain_int_type(xdef->meta.type))
            return false;
        const int32_t S = xdef->meta.frame_off;
        for (const ThinInstr& in : H.instrs)
            if (instr_writes_off(in, S)) return false;
        // Preheader: the last write overlapping S is an exact constant store.
        size_t pj = P.instrs.size();
        for (size_t j = P.instrs.size(); j-- > 0;)
            if (instr_writes_off(P.instrs[j], S) || is_frame_alias_barrier(P.instrs[j])) {
                pj = j; break;
            }
        if (pj == P.instrs.size()) return false;
        const ThinInstr& st = P.instrs[pj];
        if (st.op != ThinOp::StoreFrame || st.src2 != 0 || st.meta.frame_off != S ||
            st.meta.field_off != 0 || !plain_int_type(st.meta.type) || st.src1 == 0)
            return false;
        int64_t init = 0;
        if (!const_value(f, cfg, st.src1, pi, pj, &init) || !init_ok(init)) return false;
        // Exactly one in-loop writer of S: an exact `StoreFrame S = t`.
        size_t sblock = 0, sidx = 0;
        unsigned writers = 0;
        for (size_t b : {bi, li})
            for (size_t i = 0; i < f.blocks[b].instrs.size(); ++i)
                if (instr_writes_off(f.blocks[b].instrs[i], S)) {
                    ++writers; sblock = b; sidx = i;
                }
        if (writers != 1) return false;
        const ThinBlock& SB = f.blocks[sblock];
        const ThinInstr& store = SB.instrs[sidx];
        if (store.op != ThinOp::StoreFrame || store.src2 != 0 ||
            store.meta.frame_off != S || store.meta.field_off != 0 ||
            !plain_int_type(store.meta.type) || store.src1 == 0)
            return false;
        size_t ai = 0;
        const ThinInstr* A = last_def_before(SB, store.src1, sidx, &ai);
        if (!A) return false;
        auto is_load_of_S = [&](VReg v) {
            size_t li2 = 0;
            const ThinInstr* d = last_def_before(SB, v, ai, &li2);
            return d && d->op == ThinOp::LoadFrame && d->src1 == 0 &&
                   d->meta.field_off == 0 && d->meta.frame_off == S &&
                   d->meta.width == L.width;
        };
        int64_t c = 0;
        if (!match_iv_add(f, cfg, SB, sblock, *A, ai, L.width, is_load_of_S, &c) ||
            !step_ok(c))
            return false;
        for (size_t j = ai + 1; j < sidx; ++j)
            if (writes_value_home(SB.instrs[j], homes, store.src1)) return false;
        L.vreg_form = false;
        L.slot = S;
        L.upd_block = sblock;
        L.upd_index = sidx;
        return true;
    }

    // --- VReg form ---
    VReg hv = cmp->src1;
    local_root(H, hv, cmp_idx);
    if (hv == 0 || last_def_before(H, hv, cmp_idx) != nullptr) return false;
    if (block_def_count(H, hv) != 0) return false;
    {
        auto ti = types.find(hv);
        if (ti == types.end() || !plain_int_type(ti->second)) return false;
    }
    // Exactly one in-loop definition D (pair-aware), in B or L.
    size_t db = 0, di = 0;
    unsigned defs = 0;
    for (size_t b : {hi, bi, li})
        for (size_t i = 0; i < f.blocks[b].instrs.size(); ++i)
            if (instr_defines_vreg(f.blocks[b].instrs[i], hv)) {
                ++defs; db = b; di = i;
            }
    if (defs != 1 || db == hi) return false;
    const ThinBlock& DB = f.blocks[db];
    const ThinInstr& D = DB.instrs[di];
    if (defines_pair(D) || D.dst != hv || !plain_int_type(D.meta.type)) return false;
    for (size_t b : {hi, bi, li})
        for (size_t i = 0; i < f.blocks[b].instrs.size(); ++i)
            if (!(b == db && i == di) &&
                writes_value_home(f.blocks[b].instrs[i], homes, hv))
                return false;
    int64_t c = 0;
    auto is_hv = [&](VReg v) { return v == hv; };
    if (D.op == ThinOp::Add) {
        if (!match_iv_add(f, cfg, DB, db, D, di, L.width, is_hv, &c)) return false;
    } else if (D.op == ThinOp::Move) {
        const VReg t = D.src1;
        if (t == 0 || t == hv) return false;
        // t's reaching definition: backwards in D's block, then (D in L) B.
        size_t ab = db, ai = 0;
        const ThinInstr* A = last_def_before(DB, t, di, &ai);
        if (!A && db == li) {
            ab = bi;
            A = last_def_before(f.blocks[bi], t, f.blocks[bi].instrs.size(), &ai);
        }
        if (!A || defines_pair(*A)) return false;
        const ThinBlock& AB = f.blocks[ab];
        // x' resolves (local Move chain) to hv; hv has no def before D.
        auto resolves_to_hv = [&](VReg v) {
            VReg r = v;
            const ThinInstr* root = local_root(AB, r, ai);
            return root == nullptr && r == hv;
        };
        if (!match_iv_add(f, cfg, AB, ab, *A, ai, L.width, resolves_to_hv, &c))
            return false;
        // t keeps the Add's value up to D and no store clobbers its home.
        auto between_ok = [&](const ThinBlock& blk, size_t from, size_t to) {
            for (size_t j = from; j < to; ++j)
                if (writes_value_home(blk.instrs[j], homes, t)) return false;
            return true;
        };
        if (ab == db) {
            if (!between_ok(DB, ai + 1, di)) return false;
        } else {
            if (!between_ok(f.blocks[bi], ai + 1, f.blocks[bi].instrs.size()) ||
                !between_ok(DB, 0, di))
                return false;
        }
    } else {
        return false;
    }
    if (!step_ok(c)) return false;

    // Preheader: the last def of hv is a constant >= 0 and nothing after it
    // can change hv or its home.
    size_t pj = P.instrs.size();
    for (size_t j = P.instrs.size(); j-- > 0;)
        if (instr_defines_vreg(P.instrs[j], hv)) { pj = j; break; }
    if (pj == P.instrs.size()) return false;
    if (defines_pair(P.instrs[pj]) || !plain_int_type(P.instrs[pj].meta.type))
        return false;
    int64_t init = 0;
    if (!const_value(f, cfg, hv, pi, P.instrs.size(), &init) || !init_ok(init))
        return false;
    for (size_t j = pj + 1; j < P.instrs.size(); ++j)
        if (is_frame_alias_barrier(P.instrs[j]) ||
            writes_value_home(P.instrs[j], homes, hv))
            return false;
    L.vreg_form = true;
    L.hv = hv;
    L.upd_block = db;
    L.upd_index = di;
    return true;
}

// Is `v`, read by the instruction at (blk, idx) in B or L, provably in [0, N)?
bool range_at(const ThinFunction& f, const RangeLoop& L, VReg v, size_t blk, size_t idx) {
    if (v == 0 || (blk != L.bi && blk != L.li)) return false;
    const ThinBlock& block = f.blocks[blk];
    VReg r = v;
    size_t di = 0;
    const ThinInstr* root = local_root(block, r, idx, &di);
    if (L.vreg_form) {
        return root == nullptr && r == L.hv &&
               iteration_order(L, blk, idx) < iteration_order(L, L.upd_block, L.upd_index);
    }
    return root && root->op == ThinOp::LoadFrame && root->src1 == 0 &&
           root->meta.field_off == 0 && root->meta.frame_off == L.slot &&
           root->meta.width == L.width &&
           iteration_order(L, blk, di) < iteration_order(L, L.upd_block, L.upd_index);
}

bool is_pow2_mod_divisor(int64_t k) { return k >= 2 && k <= (int64_t{1} << 30) && (k & (k - 1)) == 0; }

// Rewrite signed `iv % 2^k` to `iv & (2^k - 1)` for a proven non-negative iv.
// Nothing is moved or hoisted; the preceding DivOverflowCheck stays (lsr may
// not remove guards). Returns whether anything changed.
bool rewrite_pow2_mod_in_counted_loops(ThinFunction& f) {
    if (f.blocks.size() < 4) return false;
    bool any_mod = false;
    for (const ThinBlock& b : f.blocks)
        for (const ThinInstr& in : b.instrs)
            any_mod |= in.op == ThinOp::Mod && in.meta.is_unsigned == 0 && in.dst != 0;
    if (!any_mod) return false;
    LoopCfg cfg;
    if (!build_loop_cfg(f, cfg)) return false;
    const ValueHomes homes = compute_value_homes(f);
    const DefTypes types = compute_vreg_def_types(f);
    bool changed = false;
    for (size_t hi = 0; hi < f.blocks.size(); ++hi) {
        RangeLoop L;
        if (!analyze_counted_loop(f, cfg, hi, homes, types, L)) continue;
        for (size_t blk : {L.bi, L.li}) {
            for (size_t i = 0; i < f.blocks[blk].instrs.size(); ++i) {
                ThinInstr& I = f.blocks[blk].instrs[i];
                if (I.op != ThinOp::Mod || I.meta.is_unsigned != 0 || I.dst == 0) continue;
                if (I.meta.width != L.width) continue;
                int64_t k = 0;
                if (I.src2 == 0) k = I.imm.i;
                else if (!const_value(f, cfg, I.src2, blk, i, &k)) continue;
                if (!is_pow2_mod_divisor(k)) continue;
                if (!range_at(f, L, I.src1, blk, i)) continue;
                I.op = ThinOp::And;
                I.src2 = 0;
                I.imm.i = k - 1;
                changed = true;
            }
        }
    }
    return changed;
}

} // namespace

EmberPreserved BoundsCheckElimPass::run(ThinFunction& f,
                                         EmberAnalysisManager&) {
    // Tier 4: the implicit throw -> catch edges are not in this pass's CFG
    // model (dominators / natural loops / induction proofs). Decline.
    if (function_has_exception_op(f)) return EmberPreserved::all();

    bool changed = false;

    // Eliminate straight-line sub-slice BoundsChecks (`range_check == 1`) whose
    // index and limit are both local constants with 0 <= idx < limit (e.g.,
    // after constprop/forward/inline). `range_check` tests uint64_t(idx) <
    // uint64_t(limit), matching lowering's `0 <= lo <= hi <= len` checks.
    for (ThinBlock& blk : f.blocks) {
        std::vector<size_t> remove_const;
        for (size_t i = 0; i < blk.instrs.size(); ++i) {
            const ThinInstr& check = blk.instrs[i];
            if (check.op != ThinOp::BoundsCheck || check.meta.range_check == 0)
                continue;
            int64_t idx_val = 0;
            if (!const_before(blk, check.src1, i, &idx_val) || idx_val < 0)
                continue;
            int64_t lim_val = 0;
            if (check.src2 == 0) {
                lim_val = check.imm.i;
            } else if (!const_before(blk, check.src2, i, &lim_val)) {
                size_t add_idx = 0;
                const ThinInstr* add = last_def_before(blk, check.src2, i, &add_idx);
                if (!add || add->op != ThinOp::Add || add->meta.width != 8)
                    continue;
                int64_t base = 0, step = 0;
                if (add->src1 != 0 && add->src2 == 0 &&
                    const_before(blk, add->src1, add_idx, &base)) {
                    step = add->imm.i;
                } else if (add->src1 != 0 && add->src2 != 0 &&
                           const_before(blk, add->src1, add_idx, &base) &&
                           const_before(blk, add->src2, add_idx, &step)) {
                } else {
                    continue;
                }
                if (__builtin_add_overflow(base, step, &lim_val))
                    continue;
            }
            if (lim_val > 0 &&
                static_cast<uint64_t>(idx_val) < static_cast<uint64_t>(lim_val))
                remove_const.push_back(i);
        }
        if (!remove_const.empty()) {
            for (auto it = remove_const.rbegin(); it != remove_const.rend(); ++it)
                blk.instrs.erase(blk.instrs.begin() + static_cast<ptrdiff_t>(*it));
            changed = true;
        }
    }

    if (f.blocks.size() < 4)
        return changed ? EmberPreserved::none() : EmberPreserved::all();

    std::unordered_map<uint32_t, size_t> id_to_index;
    id_to_index.reserve(f.blocks.size());
    for (size_t i = 0; i < f.blocks.size(); ++i) {
        if (!id_to_index.emplace(f.blocks[i].id, i).second)
            return changed ? EmberPreserved::none() : EmberPreserved::all(); // malformed/ambiguous CFG: no loop transform
    }

    std::vector<std::vector<size_t>> preds(f.blocks.size());
    auto add_pred = [&](size_t source, uint32_t target) -> bool {
        auto found = id_to_index.find(target);
        if (found == id_to_index.end()) return false;
        preds[found->second].push_back(source);
        return true;
    };
    for (size_t i = 0; i < f.blocks.size(); ++i) {
        const ThinTerm& term = f.blocks[i].term;
        if (term.kind == TermKind::Jmp) {
            if (!add_pred(i, term.target))
                return changed ? EmberPreserved::none() : EmberPreserved::all();
        } else if (term.kind == TermKind::Branch) {
            if (!add_pred(i, term.target) || !add_pred(i, term.false_target))
                return changed ? EmberPreserved::none() : EmberPreserved::all();
        }
    }

    for (size_t hi = 0; hi < f.blocks.size(); ++hi) {
        ThinBlock& header = f.blocks[hi];
        if (header.term.kind != TermKind::Branch || preds[hi].size() != 2)
            continue;

        // Recover lowering's boolean wrapper:
        //   inner = (i < N); wrapped = (inner == 0);
        //   branch wrapped ? exit : body.
        size_t wrapper_index = 0;
        const ThinInstr* wrapper = last_def_before(
            header, header.term.cond, header.instrs.size(), &wrapper_index);
        if (!wrapper || wrapper->op != ThinOp::Cmp || wrapper->meta.cmp != 0)
            continue;

        VReg inner_vreg = 0;
        int64_t zero = 1;
        if (const_before(header, wrapper->src1, wrapper_index, &zero) && zero == 0)
            inner_vreg = wrapper->src2;
        else if (const_before(header, wrapper->src2, wrapper_index, &zero) && zero == 0)
            inner_vreg = wrapper->src1;
        if (inner_vreg == 0) continue;

        size_t compare_index = 0;
        const ThinInstr* compare = last_def_before(
            header, inner_vreg, wrapper_index, &compare_index);
        if (!compare || compare->op != ThinOp::Cmp || compare->meta.cmp != 2)
            continue; // v1 accepts exactly i < N

        const ThinInstr* iv_load = last_def_before(
            header, compare->src1, compare_index);
        if (!iv_load || iv_load->op != ThinOp::LoadFrame || iv_load->src1 != 0)
            continue;
        const int32_t iv_slot = iv_load->meta.frame_off;
        if (iv_slot == 0) continue;

        int64_t bound = 0;
        int32_t bound_slot = 0;
        const bool constant_bound = compare->src2 == 0
            ? (bound = compare->imm.i, true)
            : const_before(header, compare->src2, compare_index, &bound);
        if (constant_bound) {
            if (!bound_fits_compare(bound, compare->meta.width,
                                    compare->meta.is_unsigned != 0))
                continue;
        } else {
            // Also handle canonical `i < s.len` (signed 64-bit compare against
            // a frame-backed length slot unchanged across the loop).
            int32_t bw = 0;
            if (compare->src2 == 0 || compare->meta.width != 8 ||
                compare->meta.is_unsigned != 0 ||
                !load_slot_through_moves(header, compare->src2, compare_index,
                                         &bound_slot, &bw) ||
                bw != 8 || intervals_overlap(bound_slot, 8, iv_slot, 8))
                continue;
        }

        auto body_found = id_to_index.find(header.term.false_target);
        auto exit_found = id_to_index.find(header.term.target);
        if (body_found == id_to_index.end() || exit_found == id_to_index.end())
            continue;
        const size_t bi = body_found->second;
        if (bi == hi || preds[bi].size() != 1 || preds[bi][0] != hi)
            continue;
        ThinBlock& body = f.blocks[bi];
        if (body.term.kind != TermKind::Jmp) continue;

        auto latch_found = id_to_index.find(body.term.target);
        if (latch_found == id_to_index.end()) continue;
        const size_t li = latch_found->second;
        if (li == hi || li == bi || preds[li].size() != 1 || preds[li][0] != bi)
            continue;
        const ThinBlock& latch = f.blocks[li];
        if (latch.term.kind != TermKind::Jmp || latch.term.target != header.id)
            continue;

        // The other header predecessor must be a unique preheader that jumps
        // directly to the header. This excludes alternate loop entries.
        size_t pi = f.blocks.size();
        for (size_t pred : preds[hi]) {
            if (pred == li) continue;
            if (pi != f.blocks.size()) { pi = f.blocks.size(); break; }
            pi = pred;
        }
        if (pi == f.blocks.size()) continue;
        const ThinBlock& preheader = f.blocks[pi];
        if (preheader.term.kind != TermKind::Jmp ||
            preheader.term.target != header.id)
            continue;

        // Require a reaching `StoreFrame slot, 0` in the preheader. The last
        // exact store is the one that reaches the loop; reject unknown writes
        // after it rather than attempting alias analysis here.
        size_t init_index = preheader.instrs.size();
        for (size_t i = preheader.instrs.size(); i-- > 0;) {
            const ThinInstr& in = preheader.instrs[i];
            if (in.op == ThinOp::StoreFrame && in.src2 == 0 &&
                in.meta.frame_off == iv_slot) {
                init_index = i;
                break;
            }
        }
        if (init_index == preheader.instrs.size()) continue;
        int64_t initial = 1;
        if (!const_before(preheader, preheader.instrs[init_index].src1,
                          init_index, &initial) || initial != 0)
            continue;
        bool unsafe_after_init = false;
        for (size_t i = init_index + 1; i < preheader.instrs.size(); ++i) {
            const ThinInstr& in = preheader.instrs[i];
            if ((in.op == ThinOp::StoreFrame &&
                 intervals_overlap(in.meta.frame_off, frame_store_bytes(in),
                                   iv_slot, 8)) ||
                in.op == ThinOp::CopyBytes || in.op == ThinOp::StructLitInit ||
                in.op == ThinOp::ArrayLitInit || in.op == ThinOp::StringDecrypt ||
                in.op == ThinOp::CallNative || in.op == ThinOp::CallScript ||
                in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule ||
                in.op == ThinOp::StoreAddr) {
                unsafe_after_init = true;
                break;
            }
        }
        if (unsafe_after_init) continue;

        // Find the sole IV update (in body for `while`, or in latch for `for`)
        // and prove it is `slot = load(slot) + 1`.
        size_t update_index = body.instrs.size();
        bool update_in_latch = false;
        unsigned iv_stores = 0;
        bool unsafe_loop_write = false;
        auto inspect_writes = [&](const ThinBlock& blk, bool is_body, bool is_latch) {
            for (size_t i = 0; i < blk.instrs.size(); ++i) {
                const ThinInstr& in = blk.instrs[i];
                if (in.op == ThinOp::StoreFrame) {
                    if (in.src2 != 0) { unsafe_loop_write = true; continue; }
                    if (intervals_overlap(in.meta.frame_off, frame_store_bytes(in),
                                          iv_slot, 8)) {
                        ++iv_stores;
                        if ((is_body || is_latch) && in.meta.frame_off == iv_slot) {
                            update_index = i;
                            update_in_latch = is_latch;
                        } else {
                            unsafe_loop_write = true;
                        }
                    }
                    if (bound_slot != 0 &&
                        intervals_overlap(in.meta.frame_off, frame_store_bytes(in),
                                          bound_slot, 8)) {
                        unsafe_loop_write = true;
                    }
                } else if (in.op == ThinOp::StoreAddr) {
                    // For a dynamic bound_slot, conservatively reject any
                    // indirect store in the loop since it could alias the slot.
                    // For a constant bound, body stores are checked below against
                    // their IndexAddr provenance.
                    if (!is_body || bound_slot != 0) unsafe_loop_write = true;
                } else if (in.op == ThinOp::CopyBytes ||
                           in.op == ThinOp::StructLitInit ||
                           in.op == ThinOp::ArrayLitInit ||
                           in.op == ThinOp::StringDecrypt ||
                           in.op == ThinOp::CallNative ||
                           in.op == ThinOp::CallScript ||
                           in.op == ThinOp::CallIndirect ||
                           in.op == ThinOp::CallCrossModule) {
                    unsafe_loop_write = true;
                }
            }
        };
        inspect_writes(header, false, false);
        inspect_writes(body, true, false);
        inspect_writes(latch, false, true);
        const ThinBlock& update_blk = update_in_latch ? latch : body;
        if (unsafe_loop_write || iv_stores != 1 ||
            update_index >= update_blk.instrs.size())
            continue;

        const ThinInstr& update_store = update_blk.instrs[update_index];
        size_t add_index = 0;
        const ThinInstr* add = last_def_before(
            update_blk, update_store.src1, update_index, &add_index);
        if (!add || add->op != ThinOp::Add || add->meta.width != compare->meta.width)
            continue;
        bool update_ok = false;
        if (load_of_slot_before(update_blk, add->src1, add_index, iv_slot)) {
            if (add->src2 == 0)
                update_ok = add->imm.i == 1;
            else {
                int64_t step = 0;
                update_ok = const_before(update_blk, add->src2, add_index, &step) && step == 1;
            }
        } else if (load_of_slot_before(update_blk, add->src2, add_index, iv_slot)) {
            int64_t step = 0;
            update_ok = const_before(update_blk, add->src1, add_index, &step) && step == 1;
        }
        if (!update_ok) continue;

        const size_t body_check_end = update_in_latch ? body.instrs.size() : update_index;

        // Prove every indirect store in the loop targets a fixed-base indexed
        // range disjoint from the IV slot. This permits the common a[i]=...
        // loop while rejecting arbitrary pointers and slice stores.
        for (size_t i = 0; i < body.instrs.size() && !unsafe_loop_write; ++i) {
            const ThinInstr& store = body.instrs[i];
            if (store.op != ThinOp::StoreAddr) continue;
            // The proof ranges i over [0, bound). After the update i may equal
            // bound, so reject indirect stores at/after the update even when a
            // later retained check would make source-lowered code safe.
            if (i >= body_check_end) {
                unsafe_loop_write = true;
                break;
            }
            size_t addr_index = 0;
            const ThinInstr* addr = last_def_before(body, store.src2, i, &addr_index);
            if (!addr || addr->op != ThinOp::IndexAddr || addr->src1 != 0 ||
                addr->meta.width <= 0 ||
                !load_of_slot_before(body, addr->src2, addr_index, iv_slot)) {
                unsafe_loop_write = true;
                break;
            }
            if (addr->meta.base_kind == AbsFixup::GlobalsBase) continue;

            const int64_t first = int64_t(addr->meta.frame_off) +
                                  int64_t(store.meta.frame_off);
            const int64_t write_width = std::max<int32_t>(1, store.meta.width);
            const uint64_t iterations = static_cast<uint64_t>(bound - 1);
            const uint64_t elem_width = static_cast<uint64_t>(addr->meta.width);
            const uint64_t max_span = static_cast<uint64_t>(INT64_MAX - write_width);
            if (iterations > max_span / elem_width) {
                unsafe_loop_write = true;
                break;
            }
            const int64_t span = static_cast<int64_t>(iterations * elem_width) +
                                 write_width;
            if (first > INT64_MAX - span ||
                intervals_overlap(first, span, iv_slot, 8))
                unsafe_loop_write = true;
        }
        if (unsafe_loop_write) continue;

        // Select only checks before the update, with the same immediate bound
        // (or the same immutable frame-backed length slot for `i < s.len`),
        // whose index is a fresh load of the IV slot.
        std::vector<size_t> remove;
        for (size_t i = 0; i < body_check_end; ++i) {
            const ThinInstr& check = body.instrs[i];
            if (check.op != ThinOp::BoundsCheck)
                continue;

            // Sub-slice range checks (`range_check == 1`) encode 0 <= idx <= limit
            // as uint64_t(idx) < uint64_t(limit + 1).
            if (check.meta.range_check != 0) {
                int32_t idx_slot = 0, idx_w = 0;
                if (!load_slot_through_moves(body, check.src1, i, &idx_slot, &idx_w) ||
                    idx_w != 8)
                    continue;
                const bool idx_is_iv = idx_slot == iv_slot;
                const bool idx_is_bound = bound_slot != 0 && idx_slot == bound_slot;
                if (!idx_is_iv && !idx_is_bound) continue;

                if (bound_slot != 0) {
                    // Inside `0 <= i < bound_slot` (signed 64-bit), we know
                    // 1 <= bound_slot <= INT64_MAX, so bound_slot + 1 and i + 1
                    // cannot wrap past UINT64_MAX: i < bound_slot + 1,
                    // i < i + 1, and bound_slot < bound_slot + 1 all hold.
                    int32_t check_bound_slot = 0;
                    int32_t cbw = 0;
                    if (check.src2 != 0 &&
                        load_slot_plus_one(body, check.src2, i,
                                           &check_bound_slot, &cbw) &&
                        cbw == 8 &&
                        ((idx_is_iv && (check_bound_slot == bound_slot ||
                                        check_bound_slot == iv_slot)) ||
                         (idx_is_bound && check_bound_slot == bound_slot))) {
                        remove.push_back(i);
                    }
                    continue;
                }

                if (!idx_is_iv) continue;
                if (check.src2 == 0) {
                    if (check.imm.i > 0 &&
                        static_cast<uint64_t>(bound) <= static_cast<uint64_t>(check.imm.i)) {
                        remove.push_back(i);
                    }
                    continue;
                }
                int32_t check_bound_slot = 0;
                int32_t cbw = 0;
                if (load_slot_plus_one(body, check.src2, i, &check_bound_slot, &cbw) &&
                    cbw == 8 && check_bound_slot == iv_slot &&
                    compare->meta.width == 8) {
                    remove.push_back(i);
                }
                continue;
            }

            if (!load_of_slot_before(body, check.src1, i, iv_slot))
                continue;

            if (bound_slot != 0) {
                int32_t check_bound_slot = 0;
                int32_t cbw = 0;
                if (check.src2 == 0 ||
                    !load_slot_through_moves(body, check.src2, i,
                                             &check_bound_slot, &cbw) ||
                    check_bound_slot != bound_slot || cbw != 8)
                    continue;
                remove.push_back(i);
                continue;
            }

            if (check.src2 != 0 || check.imm.i != bound)
                continue;

            bool matching_index = false;
            for (size_t j = i + 1; j < body_check_end; ++j) {
                const ThinInstr& candidate = body.instrs[j];
                if (candidate.dst == check.src1) break; // index value redefined
                if (candidate.op == ThinOp::IndexAddr && candidate.src1 == 0 &&
                    candidate.src2 == check.src1 && candidate.meta.width > 0) {
                    matching_index = true;
                    break;
                }
            }
            if (matching_index) remove.push_back(i);
        }
        if (remove.empty()) continue;

        for (auto it = remove.rbegin(); it != remove.rend(); ++it)
            body.instrs.erase(body.instrs.begin() + static_cast<ptrdiff_t>(*it));
        changed = true;
    }

    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// LoopStrengthReductionPass: canonical i*K recurrence reduction
// ═══════════════════════════════════════════════════════════════════════════
//
// Phase 1 (run first): in a counted loop (analyze_counted_loop) whose induction
// variable is proven in [0, N) at the top of each iteration, a signed Mod by a
// power-of-two constant 2 <= K <= 2^30 on that value, with the Mod's width equal
// to the header compare's width, is rewritten in place to `And imm K-1`. The
// preceding DivOverflowCheck is kept (lsr may not remove guards). Nothing is
// moved or allocated, so zero-trip loops and trap ordering are untouched.
//
// Phase 2 (below):
// Restrict the transform to lowering's single body/latch loop shape. The
// induction variable must be an exact frame slot, initialized in the unique
// preheader and updated exactly once by i=i+1. For a Mul in the body using the
// load that reaches that update, create a private frame-backed accumulator:
//
//   preheader: t = i_start * K
//   body:      old_result = LoadFrame(t)
//              ... i = i + 1
//              t = t + K
//
// Keeping the original Mul destination preserves all existing VReg and spill-
// home uses. A fresh private frame slot avoids extending a cross-block VReg in
// non-SSA IR. Only one candidate is transformed per loop invocation; repeated
// pass runs can reduce additional independent products.

EmberPreserved LoopStrengthReductionPass::run(ThinFunction& f,
                                               EmberAnalysisManager&) {
    // Tier 4: the implicit throw -> catch edges are not in this pass's CFG
    // model (dominators / natural loops / induction proofs). Decline.
    if (function_has_exception_op(f)) return EmberPreserved::all();
    if (f.blocks.size() < 4) return EmberPreserved::all();

    std::unordered_map<uint32_t, size_t> id_to_index;
    for (size_t i = 0; i < f.blocks.size(); ++i)
        if (!id_to_index.emplace(f.blocks[i].id, i).second)
            return EmberPreserved::all();

    std::vector<std::vector<size_t>> preds(f.blocks.size());
    auto add_pred = [&](size_t source, uint32_t target) {
        auto found = id_to_index.find(target);
        if (found == id_to_index.end()) return false;
        preds[found->second].push_back(source);
        return true;
    };
    for (size_t i = 0; i < f.blocks.size(); ++i) {
        const ThinTerm& term = f.blocks[i].term;
        if (term.kind == TermKind::Jmp) {
            if (!add_pred(i, term.target)) return EmberPreserved::all();
        } else if (term.kind == TermKind::Branch) {
            if (!add_pred(i, term.target) || !add_pred(i, term.false_target))
                return EmberPreserved::all();
        }
    }

    // Phase 1: signed `iv % 2^k` -> `iv & (2^k - 1)` for a proven non-negative
    // counted-loop induction variable. Moves nothing and allocates nothing.
    const bool mod_rewritten = rewrite_pow2_mod_in_counted_loops(f);

    // Next free VReg: above every referenced VReg (pair second words included)
    // and above f.declared_max_vreg, which the validator trusts.
    VReg next_vreg = std::max<VReg>(1, compute_central_max_vreg(f));
    // next_local_off is a positive extent; the frame offsets are negative.
    int32_t min_frame_off = -f.frame.next_local_off;
    // RC25 / R3: the deepest frame depth this run may use, computed once
    // (thin_max_pass_frame_depth scans the whole function, including the
    // emitters' private-home estimate) and lowered by 16 per transformed
    // loop for the private home the accumulator's loaded value can need.
    std::optional<int64_t> lsr_max_depth;
    int64_t lsr_transformed = 0;
    auto inspect_storage = [&](const ThinInstr& in) {
        next_vreg = std::max(next_vreg, in.dst + (in.dst != 0));
        if (defines_pair(in)) next_vreg = std::max(next_vreg, in.dst + 2);
        next_vreg = std::max(next_vreg, in.src1 + (in.src1 != 0));
        next_vreg = std::max(next_vreg, in.src2 + (in.src2 != 0));
        for (VReg arg : in.args)
            next_vreg = std::max(next_vreg, arg + (arg != 0));
        if (in.meta.frame_off < min_frame_off) min_frame_off = in.meta.frame_off;
        if (in.meta.data_temp_off < min_frame_off) min_frame_off = in.meta.data_temp_off;
        for (int32_t off : in.arg_frame_offs)
            if (off < min_frame_off) min_frame_off = off;
    };
    for (const ThinBlock& block : f.blocks) {
        next_vreg = std::max(next_vreg, block.term.cond + (block.term.cond != 0));
        next_vreg = std::max(next_vreg, block.term.ret + (block.term.ret != 0));
        for (const ThinInstr& in : block.instrs) inspect_storage(in);
    }

    for (size_t hi = 0; hi < f.blocks.size(); ++hi) {
        ThinBlock& header = f.blocks[hi];
        if (header.term.kind != TermKind::Branch || preds[hi].size() != 2)
            continue;

        // Recover the header's `i < bound` from lowering's `(i < bound)==0`
        // branch wrapper. The bound itself need not be constant for LSR.
        size_t wrapper_index = 0;
        const ThinInstr* wrapper = last_def_before(
            header, header.term.cond, header.instrs.size(), &wrapper_index);
        if (!wrapper || wrapper->op != ThinOp::Cmp || wrapper->meta.cmp != 0)
            continue;
        VReg inner = 0;
        int64_t zero = 1;
        if (const_before(header, wrapper->src1, wrapper_index, &zero) && zero == 0)
            inner = wrapper->src2;
        else if (const_before(header, wrapper->src2, wrapper_index, &zero) && zero == 0)
            inner = wrapper->src1;
        if (inner == 0) continue;
        size_t compare_index = 0;
        const ThinInstr* compare = last_def_before(
            header, inner, wrapper_index, &compare_index);
        if (!compare || compare->op != ThinOp::Cmp || compare->meta.cmp != 2)
            continue;
        const ThinInstr* header_load = last_def_before(
            header, compare->src1, compare_index);
        if (!header_load || header_load->op != ThinOp::LoadFrame ||
            header_load->src1 != 0 || header_load->meta.frame_off == 0)
            continue;
        const int32_t iv_slot = header_load->meta.frame_off;

        auto body_found = id_to_index.find(header.term.false_target);
        if (body_found == id_to_index.end()) continue;
        const size_t bi = body_found->second;
        if (bi == hi || preds[bi].size() != 1 || preds[bi][0] != hi)
            continue;
        ThinBlock& body = f.blocks[bi];
        if (body.term.kind != TermKind::Jmp) continue;
        auto latch_found = id_to_index.find(body.term.target);
        if (latch_found == id_to_index.end()) continue;
        const size_t li = latch_found->second;
        if (li == hi || li == bi || preds[li].size() != 1 || preds[li][0] != bi)
            continue;
        ThinBlock& latch = f.blocks[li];
        if (latch.term.kind != TermKind::Jmp || latch.term.target != header.id)
            continue;

        size_t pi = f.blocks.size();
        for (size_t pred : preds[hi]) {
            if (pred == li) continue;
            if (pi != f.blocks.size()) { pi = f.blocks.size(); break; }
            pi = pred;
        }
        if (pi == f.blocks.size()) continue;
        ThinBlock& preheader = f.blocks[pi];
        if (preheader.term.kind != TermKind::Jmp ||
            preheader.term.target != header.id)
            continue;

        size_t init_index = preheader.instrs.size();
        for (size_t i = preheader.instrs.size(); i-- > 0;) {
            const ThinInstr& in = preheader.instrs[i];
            if (in.op == ThinOp::StoreFrame && in.src2 == 0 &&
                in.meta.frame_off == iv_slot) {
                init_index = i;
                break;
            }
        }
        if (init_index == preheader.instrs.size()) continue;
        const VReg initial_vreg = preheader.instrs[init_index].src1;
        if (initial_vreg == 0) continue;
        bool preheader_alias_after_init = false;
        for (size_t i = init_index + 1; i < preheader.instrs.size(); ++i) {
            const ThinInstr& in = preheader.instrs[i];
            if (is_frame_alias_barrier(in) || instr_writes_off(in, iv_slot)) {
                preheader_alias_after_init = true;
                break;
            }
        }
        if (preheader_alias_after_init) continue;

        // Prove a sole exact unit increment, allowing it in body or latch.
        ThinBlock* update_block = nullptr;
        size_t update_index = 0;
        const ThinInstr* update_store = nullptr;
        unsigned iv_writes = 0;
        bool unsafe = false;
        auto inspect_loop = [&](ThinBlock& block) {
            for (size_t i = 0; i < block.instrs.size(); ++i) {
                const ThinInstr& in = block.instrs[i];
                if (is_frame_alias_barrier(in)) unsafe = true;
                if (in.op == ThinOp::StoreFrame && in.src2 == 0 &&
                    in.meta.frame_off == iv_slot) {
                    ++iv_writes;
                    update_block = &block;
                    update_index = i;
                    update_store = &in;
                } else if (instr_writes_off(in, iv_slot)) {
                    unsafe = true;
                }
            }
        };
        inspect_loop(header);
        inspect_loop(body);
        inspect_loop(latch);
        if (unsafe || iv_writes != 1 || !update_store || !update_block)
            continue;
        size_t add_index = 0;
        const ThinInstr* increment = last_def_before(
            *update_block, update_store->src1, update_index, &add_index);
        if (!increment || increment->op != ThinOp::Add) continue;
        bool unit_increment = false;
        if (load_of_slot_before(*update_block, increment->src1, add_index, iv_slot)) {
            if (increment->src2 == 0) unit_increment = increment->imm.i == 1;
            else {
                int64_t step = 0;
                unit_increment = const_before(*update_block, increment->src2,
                                              add_index, &step) && step == 1;
            }
        } else if (load_of_slot_before(*update_block, increment->src2,
                                       add_index, iv_slot)) {
            int64_t step = 0;
            unit_increment = const_before(*update_block, increment->src1,
                                          add_index, &step) && step == 1;
        }
        if (!unit_increment) continue;

        // The recurrence update must execute on every path through an
        // iteration. The accepted shape has a single body/latch chain, but an
        // early Return/Trap in either block would bypass the update.
        if (body.term.kind != TermKind::Jmp || latch.term.kind != TermKind::Jmp)
            continue;

        // Select a Mul before the increment that consumes a direct load of i
        // and a loop-invariant integer constant. Require a unique definition of
        // the Mul destination in the loop to avoid non-SSA reaching ambiguity.
        size_t mul_index = body.instrs.size();
        int64_t factor = 0;
        for (size_t i = 0; i < body.instrs.size(); ++i) {
            ThinInstr& candidate = body.instrs[i];
            if (candidate.op != ThinOp::Mul || candidate.dst == 0 ||
                (&body == update_block && i >= add_index))
                continue;
            int64_t k = 0;
            bool left_iv = load_of_slot_before(body, candidate.src1, i, iv_slot);
            bool right_iv = load_of_slot_before(body, candidate.src2, i, iv_slot);
            bool constant = false;
            if (left_iv) {
                constant = candidate.src2 == 0
                    ? (k = candidate.imm.i, true)
                    : const_before(body, candidate.src2, i, &k);
            } else if (right_iv) {
                constant = const_before(body, candidate.src1, i, &k);
            }
            if (!constant) continue;
            unsigned definitions = 0;
            for (const ThinBlock* block : {&header, &body, &latch})
                for (const ThinInstr& in : block->instrs)
                    definitions += in.dst == candidate.dst &&
                                   in.op != ThinOp::CopyBytes;
            if (definitions != 1) continue;
            mul_index = i;
            factor = k;
            break;
        }
        if (mul_index == body.instrs.size()) continue;

        // Reserve three aligned private eight-byte cells and grow the frame:
        //   acc_off       the mutable accumulator slot
        //   acc_off - 8   the spill home of the preheader `init` VReg
        //   acc_off - 16  the spill home of the latch `add_acc` VReg
        // ALL three must lie inside next_local_off: later frame allocators
        // (run_regalloc's callee-saved save slots, ThinIRMutation) start at
        // next_local_off, and a save slot aliasing a spilled LSR home made the
        // x86 epilogue restore a script-chosen value into the host's r13.
        const int64_t low = std::min<int64_t>(min_frame_off, -f.frame.frame_size);
        int64_t acc_off64 = ((low - 8) / 8) * 8;
        if (acc_off64 >= 0) acc_off64 = -8;
        const int64_t deepest64 = acc_off64 - 16;
        if (deepest64 < INT32_MIN) continue;
        // RC25: the grown frame (plus the emitters' known value homes and the
        // backend reserve, thin_max_pass_frame_depth) must stay within
        // THIN_MAX_FRAME_BYTES; otherwise leave this loop alone.
        if (!lsr_max_depth) lsr_max_depth = thin_max_pass_frame_depth(f);
        if (-deepest64 > *lsr_max_depth - 16 * lsr_transformed) continue;
        // Five fresh VRegs are allocated below; decline before any mutation.
        if (uint64_t(next_vreg) + 5 > IR_MAX_VREGS) continue;
        ++lsr_transformed;
        const int32_t acc_off = static_cast<int32_t>(acc_off64);
        min_frame_off = static_cast<int32_t>(deepest64);
        const int64_t needed = -deepest64 + 16;
        if (needed > INT32_MAX - 31) continue;
        // Lowering reserves an additional 16-byte safety area beyond its
        // deepest spill. Preserve that convention for the new cells.
        f.frame.frame_size = std::max<int32_t>(
            f.frame.frame_size,
            static_cast<int32_t>((needed + 15) & ~int64_t{15}));
        f.frame.next_local_off = std::max(
            f.frame.next_local_off, static_cast<int32_t>(-deepest64));

        const ThinInstr original_mul = body.instrs[mul_index];
        // Read the reaching slot value at the end of the preheader instead of
        // extending the initializer's source VReg across possible non-SSA
        // redefinitions in the preheader.
        ThinInstr load_initial;
        load_initial.op = ThinOp::LoadFrame;
        load_initial.dst = next_vreg++;
        load_initial.meta = original_mul.meta;
        load_initial.meta.frame_off = iv_slot;
        preheader.instrs.push_back(std::move(load_initial));

        ThinInstr init = original_mul;
        init.dst = next_vreg++;
        init.src1 = preheader.instrs.back().dst;
        init.src2 = 0;
        init.imm.i = factor;
        // Give the VReg a normal private spill home, then explicitly store the
        // initialized recurrence into acc_off. Reusing acc_off as both a VReg
        // home and mutable slot confuses regalloc's VReg lifetime model.
        init.meta.frame_off = acc_off - 8;
        preheader.instrs.push_back(std::move(init));
        ThinInstr store_initial;
        store_initial.op = ThinOp::StoreFrame;
        store_initial.src1 = preheader.instrs.back().dst;
        store_initial.meta = original_mul.meta;
        store_initial.meta.frame_off = acc_off;
        preheader.instrs.push_back(std::move(store_initial));

        // An ordinary LoadFrame uses frame_off as its source and therefore
        // cannot simultaneously materialize the original Mul spill home.
        // Load the accumulator into a fresh VReg, then retain the Mul's dst and
        // home with a Move so explicit home readers keep observing the result.
        ThinInstr load_result;
        load_result.op = ThinOp::LoadFrame;
        load_result.dst = next_vreg++;
        load_result.meta = original_mul.meta;
        load_result.meta.frame_off = acc_off;
        body.instrs.insert(body.instrs.begin() + static_cast<ptrdiff_t>(mul_index),
                           std::move(load_result));
        if (update_block == &body && update_index >= mul_index) ++update_index;
        ThinInstr replacement = original_mul;
        replacement.op = ThinOp::Move;
        replacement.src1 = body.instrs[mul_index].dst;
        replacement.src2 = 0;
        body.instrs[mul_index + 1] = std::move(replacement);

        ThinInstr load_acc;
        load_acc.op = ThinOp::LoadFrame;
        load_acc.dst = next_vreg++;
        load_acc.meta = original_mul.meta;
        load_acc.meta.frame_off = acc_off;
        ThinInstr add_acc = original_mul;
        add_acc.op = ThinOp::Add;
        add_acc.dst = next_vreg++;
        add_acc.src1 = load_acc.dst;
        add_acc.src2 = 0;
        add_acc.imm.i = factor;
        add_acc.meta.frame_off = acc_off - 16;
        ThinInstr store_acc;
        store_acc.op = ThinOp::StoreFrame;
        store_acc.src1 = add_acc.dst;
        store_acc.meta = original_mul.meta;
        store_acc.meta.frame_off = acc_off;

        // Insert after the induction store. If replacement and update share the
        // body, the replacement does not alter the update index because it is
        // in-place. Append after StoreFrame so t advances with i.
        auto insert_at = update_block->instrs.begin() +
                         static_cast<ptrdiff_t>(update_index + 1);
        insert_at = update_block->instrs.insert(insert_at, std::move(load_acc));
        insert_at = update_block->instrs.insert(insert_at + 1, std::move(add_acc));
        update_block->instrs.insert(insert_at + 1, std::move(store_acc));
        // Publish the grown VReg bound (the validator trusts it) and drop the
        // stale regalloc, mirroring ThinIRMutation::commit.
        f.declared_max_vreg = std::max<uint32_t>(f.declared_max_vreg, next_vreg);
        f.ra = {};
        return EmberPreserved::none();
    }

    return mod_rewritten ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// LoopUnrollPass: conservative full unrolling of canonical constant loops
// ═══════════════════════════════════════════════════════════════════════════
//
// Thin lowering emits a simple while/for loop as
//
//   preheader -> header -> body -> continuation -> header
//                        \-> exit
//
// where continuation is the budget-check latch for while, and the step plus
// budget-check block for for. This pass accepts only that four-edge shape. It
// proves `i` starts at zero, the header tests `i < N` with an immediate N, and
// the loop contains exactly one non-aliasing `i = i + 1` store. The body and
// continuation instructions are then concatenated N times in the body block,
// whose terminator is changed to the exit. Keeping the first header test is
// harmless and preserves the original zero-iteration control edge; its truth
// is already established by the proof for positive N.
//
// Reusing VReg numbers in the copies is intentional: Thin IR is explicitly
// non-SSA, and each copied definition precedes its copied uses. Mutable source
// values continue to flow through their frame slots, including the induction
// value, so each copy observes the value stored by the preceding copy.

EmberPreserved LoopUnrollPass::run(ThinFunction& f, EmberAnalysisManager&) {
    // Tier 4: the implicit throw -> catch edges are not in this pass's CFG
    // model (dominators / natural loops / induction proofs). Decline.
    if (function_has_exception_op(f)) return EmberPreserved::all();
    if (f.blocks.size() < 5) return EmberPreserved::all();

    bool changed = false;

    // Transform one loop at a time and rebuild graph facts. Besides allowing
    // several disjoint loops in one function, this prevents stale predecessor
    // information after a body is redirected around its old latch.
    for (;;) {
        const size_t block_count = f.blocks.size();
        std::unordered_map<uint32_t, size_t> id_to_index;
        id_to_index.reserve(block_count);
        bool valid_ids = true;
        for (size_t i = 0; i < block_count; ++i) {
            if (!id_to_index.emplace(f.blocks[i].id, i).second) {
                valid_ids = false;
                break;
            }
        }
        if (!valid_ids) break;

        std::vector<std::vector<size_t>> preds(block_count);
        auto add_pred = [&](size_t source, uint32_t target) -> bool {
            auto found = id_to_index.find(target);
            if (found == id_to_index.end()) return false;
            preds[found->second].push_back(source);
            return true;
        };
        for (size_t i = 0; i < block_count && valid_ids; ++i) {
            const ThinTerm& term = f.blocks[i].term;
            if (term.kind == TermKind::Jmp) {
                valid_ids = add_pred(i, term.target);
            } else if (term.kind == TermKind::Branch) {
                valid_ids = add_pred(i, term.target) &&
                            add_pred(i, term.false_target);
            }
        }
        if (!valid_ids) break;

        bool transformed = false;
        for (size_t hi = 0; hi < block_count && !transformed; ++hi) {
            const ThinBlock& header = f.blocks[hi];
            if (header.term.kind != TermKind::Branch || preds[hi].size() != 2)
                continue;

            // Recover the lowering's boolean wrapper:
            //   inner = i < N; wrapped = inner == 0;
            //   branch wrapped ? exit : body.
            size_t wrapper_index = 0;
            const ThinInstr* wrapper = last_def_before(
                header, header.term.cond, header.instrs.size(), &wrapper_index);
            if (!wrapper || wrapper->op != ThinOp::Cmp ||
                wrapper->meta.cmp != 0)
                continue;

            VReg inner_vreg = 0;
            int64_t zero = 1;
            if (const_before(header, wrapper->src1, wrapper_index, &zero) &&
                zero == 0)
                inner_vreg = wrapper->src2;
            else if (const_before(header, wrapper->src2, wrapper_index, &zero) &&
                     zero == 0)
                inner_vreg = wrapper->src1;
            if (inner_vreg == 0) continue;

            size_t compare_index = 0;
            const ThinInstr* compare = last_def_before(
                header, inner_vreg, wrapper_index, &compare_index);
            if (!compare || compare->op != ThinOp::Cmp ||
                compare->meta.cmp != 2)
                continue; // exactly i < N

            const ThinInstr* iv_load = last_def_before(
                header, compare->src1, compare_index);
            if (!iv_load || iv_load->op != ThinOp::LoadFrame ||
                iv_load->src1 != 0 || iv_load->meta.frame_off == 0)
                continue;
            const int32_t iv_slot = iv_load->meta.frame_off;

            // Require the bound in the compare's immediate form. This is the
            // unambiguous representation emitted for a source constant and
            // avoids treating a mutable frame load as compile-time constant.
            if (compare->src2 != 0) continue;
            const int64_t trip_count = compare->imm.i;
            if (trip_count <= 0 || trip_count > 8 ||
                !bound_fits_compare(trip_count, compare->meta.width,
                                    compare->meta.is_unsigned != 0))
                continue;

            // Header evaluation is removed after the first successful test.
            // Admit only the lowerer's exact, side-effect-free condition
            // vocabulary and only one frame read, the induction-slot load.
            // This excludes calls, trapping arithmetic, and conditions whose
            // repeated evaluation is observably significant.
            unsigned header_cmps = 0;
            unsigned header_loads = 0;
            bool unsafe_header = false;
            for (const ThinInstr& in : header.instrs) {
                switch (in.op) {
                case ThinOp::ConstInt:
                case ThinOp::ConstBool:
                case ThinOp::Move:
                    break;
                case ThinOp::Cmp:
                    ++header_cmps;
                    break;
                case ThinOp::LoadFrame:
                    ++header_loads;
                    if (in.src1 != 0 || in.meta.frame_off != iv_slot)
                        unsafe_header = true;
                    break;
                default:
                    unsafe_header = true;
                    break;
                }
            }
            if (unsafe_header || header_cmps != 2 || header_loads != 1)
                continue;

            auto body_found = id_to_index.find(header.term.false_target);
            auto exit_found = id_to_index.find(header.term.target);
            if (body_found == id_to_index.end() ||
                exit_found == id_to_index.end())
                continue;
            const size_t bi = body_found->second;
            const size_t ei = exit_found->second;
            if (bi == hi || ei == hi || bi == ei ||
                preds[bi].size() != 1 || preds[bi][0] != hi)
                continue;
            const ThinBlock& body = f.blocks[bi];
            if (body.term.kind != TermKind::Jmp) continue;

            auto continuation_found = id_to_index.find(body.term.target);
            if (continuation_found == id_to_index.end()) continue;
            const size_t ci = continuation_found->second;
            if (ci == hi || ci == bi || ci == ei || ci <= hi ||
                preds[ci].size() != 1 || preds[ci][0] != bi)
                continue;
            const ThinBlock& continuation = f.blocks[ci];
            if (continuation.term.kind != TermKind::Jmp ||
                continuation.term.target != header.id)
                continue; // the required earlier-block backedge

            // The second header predecessor is the unique preheader. Requiring
            // it to occur before the header excludes alternate entries and
            // irreducible arrangements that merely resemble lowering output.
            size_t pi = block_count;
            for (size_t pred : preds[hi]) {
                if (pred == ci) continue;
                if (pi != block_count) {
                    pi = block_count;
                    break;
                }
                pi = pred;
            }
            if (pi == block_count || pi >= hi) continue;
            const ThinBlock& preheader = f.blocks[pi];
            if (preheader.term.kind != TermKind::Jmp ||
                preheader.term.target != header.id)
                continue;

            // Prove the reaching initializer is exactly zero. Reject every
            // possible write/alias after it, rather than guessing whether a
            // call or aggregate operation can touch the induction home.
            size_t init_index = preheader.instrs.size();
            for (size_t i = preheader.instrs.size(); i-- > 0;) {
                const ThinInstr& in = preheader.instrs[i];
                if (in.op == ThinOp::StoreFrame && in.src2 == 0 &&
                    in.meta.frame_off == iv_slot) {
                    init_index = i;
                    break;
                }
            }
            if (init_index == preheader.instrs.size()) continue;
            int64_t initial = 1;
            if (!const_before(preheader, preheader.instrs[init_index].src1,
                              init_index, &initial) || initial != 0)
                continue;

            bool unsafe = false;
            for (size_t i = init_index + 1; i < preheader.instrs.size(); ++i) {
                const ThinInstr& in = preheader.instrs[i];
                if (instr_writes_off(in, iv_slot) ||
                    in.op == ThinOp::CallNative ||
                    in.op == ThinOp::CallScript ||
                    in.op == ThinOp::CallIndirect ||
                    in.op == ThinOp::CallCrossModule ||
                    in.op == ThinOp::CopyBytes ||
                    in.op == ThinOp::StructLitInit ||
                    in.op == ThinOp::ArrayLitInit ||
                    in.op == ThinOp::StringDecrypt ||
                    in.op == ThinOp::StoreAddr ||
                    (in.op == ThinOp::StoreFrame && in.src2 != 0)) {
                    unsafe = true;
                    break;
                }
            }
            if (unsafe) continue;

            // Find and prove the loop's sole induction-slot write. Unknown
            // aliases and calls are rejected even when they do not visibly
            // name the slot: without alias analysis they could change `i`.
            const ThinInstr* update_store = nullptr;
            const ThinBlock* update_block = nullptr;
            size_t update_index = 0;
            unsigned iv_writes = 0;
            auto inspect_loop_block = [&](const ThinBlock& blk) {
                for (size_t i = 0; i < blk.instrs.size(); ++i) {
                    const ThinInstr& in = blk.instrs[i];
                    if (instr_writes_off(in, iv_slot)) {
                        ++iv_writes;
                        if (in.op == ThinOp::StoreFrame && in.src2 == 0 &&
                            in.meta.frame_off == iv_slot) {
                            update_store = &in;
                            update_block = &blk;
                            update_index = i;
                        } else {
                            unsafe = true;
                        }
                    }
                    if (in.op == ThinOp::CallNative ||
                        in.op == ThinOp::CallScript ||
                        in.op == ThinOp::CallIndirect ||
                        in.op == ThinOp::CallCrossModule ||
                        in.op == ThinOp::CopyBytes ||
                        in.op == ThinOp::StructLitInit ||
                        in.op == ThinOp::ArrayLitInit ||
                        in.op == ThinOp::StringDecrypt ||
                        in.op == ThinOp::StoreAddr ||
                        (in.op == ThinOp::StoreFrame && in.src2 != 0))
                        unsafe = true;
                }
            };
            inspect_loop_block(body);
            inspect_loop_block(continuation);
            if (unsafe || iv_writes != 1 || !update_store || !update_block)
                continue;

            size_t add_index = 0;
            const ThinInstr* add = last_def_before(
                *update_block, update_store->src1, update_index, &add_index);
            if (!add || add->op != ThinOp::Add ||
                add->meta.width != compare->meta.width ||
                add->meta.is_unsigned != compare->meta.is_unsigned)
                continue;

            bool unit_increment = false;
            if (load_of_slot_before(*update_block, add->src1, add_index,
                                    iv_slot)) {
                if (add->src2 == 0)
                    unit_increment = add->imm.i == 1;
                else {
                    int64_t step = 0;
                    unit_increment = const_before(*update_block, add->src2,
                                                  add_index, &step) && step == 1;
                }
            } else if (load_of_slot_before(*update_block, add->src2, add_index,
                                           iv_slot)) {
                int64_t step = 0;
                unit_increment = const_before(*update_block, add->src1,
                                              add_index, &step) && step == 1;
            }
            if (!unit_increment) continue;

            // Full unroll. Copy both blocks for every iteration so the for-loop
            // step and every original BudgetCheck retain their exact count and
            // ordering relative to body side effects.
            std::vector<ThinInstr> iteration;
            iteration.reserve(body.instrs.size() + continuation.instrs.size());
            iteration.insert(iteration.end(), body.instrs.begin(),
                             body.instrs.end());
            iteration.insert(iteration.end(), continuation.instrs.begin(),
                             continuation.instrs.end());

            std::vector<ThinInstr> unrolled;
            unrolled.reserve(iteration.size() * static_cast<size_t>(trip_count));
            for (int64_t iteration_number = 0;
                 iteration_number < trip_count; ++iteration_number)
                unrolled.insert(unrolled.end(), iteration.begin(), iteration.end());

            ThinBlock& mutable_body = f.blocks[bi];
            mutable_body.instrs = std::move(unrolled);
            ThinTerm exit_jump;
            exit_jump.kind = TermKind::Jmp;
            exit_jump.target = f.blocks[ei].id;
            mutable_body.term = exit_jump;

            changed = true;
            transformed = true;
        }

        if (!transformed) break;
    }

    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// SCCPPass: sparse conditional constant propagation across blocks
// ═══════════════════════════════════════════════════════════════════════
// Unlike ConstProp (per-block), SCCP tracks constants globally across
// block boundaries using a fixpoint iteration. It ONLY replaces vreg uses
// with constants — NO CFG modification (no block merging, no branch folding).
//
// Thin IR is NOT SSA: the lowerer defines a ternary result with a Move in
// BOTH arms and an &&/|| result with ConstInt 0/1 in two blocks. One
// function-wide VReg->constant map is sound only for single-definition VRegs
// (whose lowerer-placed definition dominates every use); a multiply-defined
// VReg is bottom (never constant). Without that rule the join folded to
// whichever arm was visited last (`((a>5)?10:20)+1` returned 21 for a=100).

EmberPreserved SCCPPass::run(ThinFunction& f, EmberAnalysisManager&) {
    bool ever_changed = false;

    // Global vreg → constant map (persists across blocks)
    struct ConstVal { bool valid; int64_t i; };
    std::unordered_map<VReg, ConstVal> vreg_const;

    // Only a VReg with exactly one definition in the whole function may carry
    // a constant across blocks (see the header comment).
    const auto definitions = count_vreg_definitions(f);
    auto single_definition = [&](VReg v) -> bool {
        auto it = definitions.find(v);
        return v != 0 && it != definitions.end() && it->second == 1;
    };

    auto get_const = [&](VReg v) -> ConstVal {
        if (!single_definition(v)) return {false, 0};
        auto it = vreg_const.find(v);
        if (it != vreg_const.end()) return it->second;
        return {false, 0};
    };

    auto set_const = [&](VReg v, int64_t val) {
        if (!single_definition(v)) {
            vreg_const.erase(v);
            return;
        }
        auto it = vreg_const.find(v);
        if (it != vreg_const.end() && it->second.valid && it->second.i == val)
            return;  // no change
        vreg_const[v] = {true, val};
    };

    // GA-COMP-02: the handle of an indirect call is the operand of a CallTargetGuard and of the CallIndirect it
    // guards, and the checked pipeline (ember_pass.cpp, guard_mismatch / unguarded_calls) pairs the two by their
    // single-definition Move root. A `Move vC = vH` that is the handle of such a pair stays a Move: rewriting it to a
    // ConstInt gives vC a root of its own and the guard (renamed to vH by copyprop) no longer names the handle that is
    // called. The constant itself is still known (set_const below), only the rewrite is skipped.
    std::unordered_set<VReg> handle_operands;
    for (const auto& blk : f.blocks)
        for (const auto& in : blk.instrs)
            if ((in.op == ThinOp::CallIndirect || in.op == ThinOp::CallTargetGuard) && in.src1 != 0)
                handle_operands.insert(in.src1);

    // Fixpoint: iterate until no new constants are discovered. ever_changed
    // tracks IR mutations across ALL iterations; the final converged iteration
    // must not erase the preservation result from an earlier rewrite.
    bool iter_changed = true;
    while (iter_changed) {
        iter_changed = false;

        for (auto& blk : f.blocks) {
            for (auto& in : blk.instrs) {
                switch (in.op) {
                case ThinOp::ConstInt:
                case ThinOp::ConstBool:
                    set_const(in.dst, in.imm.i);
                    break;

                case ThinOp::Move: {
                    // A pair (slice/lambda) Move also copies dst+1; a single
                    // ConstInt cannot express that, so never rewrite it.
                    ConstVal v = defines_pair(in) ? ConstVal{false, 0}
                                                  : get_const(in.src1);
                    if (v.valid && handle_operands.count(in.dst)) {
                        set_const(in.dst, v.i);   // a call-target handle: keep the Move (GA-COMP-02 above)
                    } else if (v.valid) {
                        set_const(in.dst, v.i);
                        // Rewrite: replace Move with ConstInt
                        in.op = ThinOp::ConstInt;
                        in.imm.i = v.i;
                        in.src1 = 0;
                        in.src2 = 0;
                        iter_changed = true;
                        ever_changed = true;
                    } else {
                        vreg_const.erase(in.dst);
                    }
                    break;
                }

                default:
                    if (is_foldable_int_binop(in.op) && in.meta.width != 0) {
                        ConstVal a = get_const(in.src1);
                        ConstVal b = (in.src2 == 0)
                            ? ConstVal{true, in.imm.i}
                            : get_const(in.src2);

                        if (a.valid && b.valid) {
                            // Full fold: both operands constant → ConstInt
                            int64_t result;
                            if (fold_int_binop(in.op, a.i, b.i, in.meta.width,
                                               in.meta.is_unsigned != 0, in.meta.type, &result)) {
                                set_const(in.dst, result);
                                in.op = ThinOp::ConstInt;
                                in.imm.i = result;
                                in.src1 = 0;
                                in.src2 = 0;
                                iter_changed = true;
                                ever_changed = true;
                            }
                        } else if (a.valid && in.src2 != 0 &&
                                   a.i >= -0x7FFFFFFFLL && a.i <= 0x7FFFFFFFLL) {
                            // Partial: src1 is constant, move to immediate form
                            // (swap: make src1 the vreg, imm the constant)
                            // Only safe for commutative ops; for non-commutative,
                            // we'd need to negate. Skip for safety.
                            // Actually, just rewrite src2 to immediate:
                            // The emitter handles src2==0 + imm.i as the second operand.
                            // But we need to swap which is immediate. For now,
                            // only fold when BOTH are constant (safe).
                        } else if (b.valid && in.src2 != 0 &&
                                   b.i >= -0x7FFFFFFFLL && b.i <= 0x7FFFFFFFLL) {
                            // Partial: src2 is constant VReg → convert to immediate
                            in.imm.i = b.i;
                            in.src2 = 0;
                            iter_changed = true;
                            ever_changed = true;
                        }

                        if (in.op != ThinOp::ConstInt)
                            vreg_const.erase(in.dst);
                    } else {
                        // Any other producing instr: dst is not constant
                        if (in.dst) vreg_const.erase(in.dst);
                    }
                    break;
                }
            }
        }
    }

    return ever_changed ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// DeadSpillElimPass: remove provably unobservable frame spills
// ═══════════════════════════════════════════════════════════════════════════

EmberPreserved DeadSpillElimPass::run(ThinFunction& f, EmberAnalysisManager&) {
    bool changed = false;

    // Explicit StoreFrame instructions can be removed only when their target
    // has no observable reader anywhere in the function. This includes the
    // aggregate and by-value readers recognized by DCE, not just LoadFrame.
    const auto read_slots = compute_read_slots(f);
    for (auto& blk : f.blocks) {
        for (size_t i = 0; i < blk.instrs.size(); ) {
            ThinInstr& store = blk.instrs[i];
            if (store.op != ThinOp::StoreFrame || store.src1 == 0 ||
                store.src2 != 0 || store.meta.field_off != 0 ||
                read_slots.count(store.meta.frame_off)) {
                ++i;
                continue;
            }

            // A plain source-local store is semantically dead once its slot is
            // unread. Require the value to be available without this store as
            // well: either regalloc assigned it a register, or the immediately
            // preceding instruction produced it in rax/xmm0. No instruction is
            // allowed between producer and store because it may clobber that
            // result register.
            bool available = false;
            auto assignment = f.ra.map.find(store.src1);
            if (f.ra.enabled && assignment != f.ra.map.end() &&
                assignment->second.in_reg)
                available = true;
            if (!available && i > 0) {
                const ThinInstr& producer = blk.instrs[i - 1];
                available = producer.dst == store.src1;
            }
            if (!available) {
                ++i;
                continue;
            }

            // If the preceding producer's own spill home is exactly this dead
            // slot, clear it too. Otherwise emit_x64 would recreate the same
            // store through pin_int_dst even after StoreFrame is erased.
            if (i > 0) {
                ThinInstr& producer = blk.instrs[i - 1];
                if (producer.dst == store.src1 &&
                    producer.meta.frame_off == store.meta.frame_off)
                    producer.meta.frame_off = 0;
            }
            blk.instrs.erase(blk.instrs.begin() + static_cast<ptrdiff_t>(i));
            changed = true;
        }
    }

    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// PeepholePass: small canonical no-op and adjacent-sequence simplification
// ═══════════════════════════════════════════════════════════════════════════
//
// Arithmetic identities belong to InstCombinePass and are deliberately not
// duplicated here. This pass handles the remaining local patterns:
//   * a storage-free Move(v,v) is a no-op;
//   * Move(a,b); Move(b,a) has a redundant second move, provided both moves
//     have the same type and the second move does not materialize a spill;
//   * a Cast whose locally known source type equals its target type is a Move.
//
// The frame_off checks matter because Thin IR producers may materialize their
// result in a frame home as part of the instruction. Erasing such an
// instruction would erase a storage write even when its VReg value is unchanged.

EmberPreserved PeepholePass::run(ThinFunction& f, EmberAnalysisManager&) {
    bool changed = false;
    for (auto& blk : f.blocks) {
        auto& instrs = blk.instrs;
        std::unordered_map<VReg, const Type*> vreg_types;

        auto remember_type = [&](const ThinInstr& in) {
            if (in.dst == 0 || in.op == ThinOp::CopyBytes) return;

            const Type* type = in.meta.type;
            if (!type && in.op == ThinOp::Move) {
                auto source = vreg_types.find(in.src1);
                if (source != vreg_types.end()) type = source->second;
            }
            if (!type && (in.op == ThinOp::CallNative ||
                          in.op == ThinOp::CallScript ||
                          in.op == ThinOp::CallIndirect ||
                          in.op == ThinOp::CallCrossModule))
                type = in.ret_type;

            if (type) vreg_types[in.dst] = type;
            else vreg_types.erase(in.dst);
        };

        for (size_t i = 0; i < instrs.size(); ) {
            ThinInstr& in = instrs[i];

            // Cast(x, same_type) has exactly Move semantics. Restrict the
            // proof to a source definition seen in this block: Thin IR is not
            // SSA, so guessing a type across a block boundary or redefinition
            // would not be safe.
            if (in.op == ThinOp::Cast && in.src1 != 0 && in.meta.type) {
                auto source = vreg_types.find(in.src1);
                if (source != vreg_types.end() && source->second &&
                    source->second->same(*in.meta.type)) {
                    in.op = ThinOp::Move;
                    in.src2 = 0;
                    changed = true;
                }
            }

            // A frame-backed self-move still performs a spill. Remove only a
            // storage-free Move(v,v), preserving the current type fact for v.
            if (in.op == ThinOp::Move && in.dst != 0 &&
                in.dst == in.src1 && in.meta.frame_off == 0) {
                instrs.erase(instrs.begin() + static_cast<ptrdiff_t>(i));
                changed = true;
                continue;
            }

            // After a=b, the adjacent b=a merely writes b's existing value
            // back to itself. Require nominally equal explicit types and no
            // second spill so neither normalization nor storage is lost.
            if (i > 0 && in.op == ThinOp::Move && in.dst != 0 &&
                in.src1 != 0 && in.meta.frame_off == 0) {
                const ThinInstr& previous = instrs[i - 1];
                if (previous.op == ThinOp::Move &&
                    previous.dst == in.src1 && previous.src1 == in.dst &&
                    previous.meta.type && in.meta.type &&
                    previous.meta.type->same(*in.meta.type) &&
                    previous.meta.width == in.meta.width &&
                    previous.meta.is_f32 == in.meta.is_f32) {
                    instrs.erase(instrs.begin() + static_cast<ptrdiff_t>(i));
                    changed = true;
                    continue;
                }
            }

            remember_type(in);
            ++i;
        }
    }
    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// BranchFoldingPass: identical conditional targets become an unconditional Jmp
// ═══════════════════════════════════════════════════════════════════════════

EmberPreserved BoolBranchPass::run(ThinFunction& f, EmberAnalysisManager&) {
    // reads of each VReg anywhere (operands, call arguments, terminators; CopyBytes reads its dst)
    std::unordered_map<VReg, int> reads;
    for (const auto& blk : f.blocks) {
        for (const auto& in : blk.instrs) {
            if (in.src1) ++reads[in.src1];
            if (in.src2) ++reads[in.src2];
            for (VReg a : in.args) if (a) ++reads[a];
            if (in.op == ThinOp::CopyBytes && in.dst) ++reads[in.dst];
        }
        if (blk.term.cond) ++reads[blk.term.cond];
        if (blk.term.ret) ++reads[blk.term.ret];
    }
    // VRegs with exactly one definition in the function, that definition being the integer/bool constant 0
    std::unordered_map<VReg, int> defs;
    std::unordered_map<VReg, bool> is_zero;
    for (const auto& blk : f.blocks)
        for (const auto& in : blk.instrs) {
            if (in.dst == 0) continue;
            ++defs[in.dst];
            is_zero[in.dst] = (in.op == ThinOp::ConstInt || in.op == ThinOp::ConstBool) && in.imm.i == 0;
            if (defines_pair(in)) defs[in.dst + 1] += 2;     // a pair's second word: never a constant
        }
    auto zero_vreg = [&](VReg v) { return v != 0 && defs[v] == 1 && is_zero[v]; };
    bool changed = false;
    for (auto& blk : f.blocks) {
        if (blk.term.kind != TermKind::Branch || blk.instrs.empty()) continue;
        ThinInstr& cmp = blk.instrs.back();
        if (cmp.op != ThinOp::Cmp || cmp.dst == 0 || cmp.dst != blk.term.cond || reads[cmp.dst] != 1) continue;
        if (cmp.meta.cmp != 0 && cmp.meta.cmp != 1) continue;                 // == or !=
        if (cmp.meta.is_f32 != 0 || (cmp.meta.type && cmp.meta.type->is_float())) continue;
        const bool rhs_zero = cmp.src2 == 0 ? cmp.imm.i == 0 : zero_vreg(cmp.src2);
        if (!rhs_zero || cmp.src1 == 0 || cmp.src1 == cmp.dst) continue;
        if (defines_pair(cmp)) continue;
        // x must not be a float or a pair, and its defining type must be a scalar int/bool: use the operand's own width
        // (the emitter normalizes a narrow value when it loads it, for the branch exactly as for the compare)
        if (defs[cmp.src1] == 0) { /* a parameter or an undefined name: still a plain read */ }
        const VReg x = cmp.src1;
        blk.term.cond = x;
        if (cmp.meta.cmp == 0) std::swap(blk.term.target, blk.term.false_target);   // n = (x == 0): true when x is zero
        blk.instrs.pop_back();                                                      // the compare is dead
        changed = true;
    }
    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

EmberPreserved BranchFoldingPass::run(ThinFunction& f,
                                       EmberAnalysisManager&) {
    bool changed = false;
    for (auto& blk : f.blocks) {
        if (blk.term.kind != TermKind::Branch ||
            blk.term.target != blk.term.false_target)
            continue;

        ThinTerm jump;
        jump.kind = TermKind::Jmp;
        jump.target = blk.term.target;
        blk.term = jump;
        changed = true;
    }
    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// ═══════════════════════════════════════════════════════════════════════════
// TailCallPass: mark direct same-module tail CallScript sites for tail emission
// ═══════════════════════════════════════════════════════════════════════════
//
// The pass does NOT rewrite the call into a JMP at the IR level, and it does
// NOT touch the enclosing Return terminator: the CallScript and its Return
// (ret == the call's dst) stay intact in the IR. It only sets a transient,
// nonserialized is_tail_call codegen annotation on the call. emit_x64 then
// recognizes a marked final CallScript + Return as one tail-emission unit and
// emits an indirect JMP to the script dispatch target (no CALL, no result
// spill, no depth-leave, no RET, no return-value normalization), skipping the
// call's immediately preceding DepthCheck so the tail path does not bump the
// call-depth counter.
//
// Because the IR is left intact, idempotence depends on is_tail_call alone:
// a second run sees the flag already set and reports Preserved::all() without
// touching ret. This is what makes the annotation safe across a serialize /
// deserialize round trip — the serializer never reads is_tail_call, so a
// deserialized ThinFunction has is_tail_call=false and a Return ret that still
// equals the call's dst; re-running the pass re-derives the annotation (dst ==
// ret still holds), and if the host does NOT re-run the pass the ordinary
// CALL + RET path emits unchanged and returns the correct value.
//
// The DepthCheck is intentionally KEPT in the IR: the annotation is not
// serialized, so removing the DepthCheck would lose depth-safety across a
// serialize/deserialize round trip (a reloaded function re-runs this pass to
// re-derive the annotation, and the still-present DepthCheck is re-emitted if
// the host does not re-run the pass). The emit skips it ONLY during tail
// emission.
//
// Eligibility is deliberately narrow and conservative — when in doubt, the
// pass leaves the call as an ordinary CALL + RET (byte-compatible with the
// unmarked path). See ext_opt.hpp for the full rule.

namespace {

// A primitive scalar that travels in a single result register (rax for
// int/bool, xmm0 for float). Excludes slice/lambda/struct/array/fn-handle/void.
bool is_scalar_result(const Type* t) {
    if (!t) return false;
    if (t->is_slice || t->is_lambda) return false;
    if (!t->struct_name.empty()) return false;
    if (t->array_len > 0) return false;
    if (t->is_fn_handle) return false;
    return t->is_int() || t->is_bool() || t->is_float();
}

// The call's return register class must match the enclosing function's so the
// tail JMP delivers the result where the caller's caller expects it. int/bool
// both travel in rax (the call site normalizes width, so any int width matches
// any int width); float travels in xmm0 and the width must match (a call site
// stores xmm0 with the function's float width, so f32 vs f64 would read the
// wrong half of the register). int vs float is always a mismatch.
bool compatible_return(const Type* call_ret, const Type* fn_ret) {
    if (!is_scalar_result(call_ret) || !is_scalar_result(fn_ret)) return false;
    bool call_int = call_ret->is_int() || call_ret->is_bool();
    bool fn_int   = fn_ret->is_int()   || fn_ret->is_bool();
    if (call_int != fn_int) return false;          // rax vs xmm0 mismatch
    if (!call_int) {                               // both float: require same width
        if ((call_ret->prim == Prim::F32) != (fn_ret->prim == Prim::F32))
            return false;
    }
    return true;
}

// A primitive scalar call argument that travels in a single Win64 register
// word (rcx/rdx/r8/r9 for int/bool, xmm0-xmm3 for float). This is the strict,
// conservative gate: it rejects everything that spills to the stack or
// references caller-local memory a tail JMP cannot keep alive.
//   - args[i] == 0      : an invalid vreg (also the struct-by-value sentinel
//     and a hidden-return dest encoding — neither is a register operand).
//   - arg_frame_offs[i] != -1 : a memory/stack operand (a struct-by-value
//     frame slot, or any frame-backed arg). A scalar register word never
//     carries a frame offset.
//   - missing/inconsistent parallel metadata : arg_types/arg_frame_offs
//     shorter than args (treated as malformed, NOT as register-only).
//   - slice/lambda (2 words + caller-frame-backed memory), struct-by-value,
//     array, fn-handle, unknown (null type), and non-int/bool/float types.
bool arg_is_register_word(const ThinInstr& in, size_t i) {
    if (in.args[i] == 0) return false;                 // invalid vreg / sentinel
    const int32_t afo =
        i < in.arg_frame_offs.size() ? in.arg_frame_offs[i] : -1;
    if (afo != -1) return false;                        // memory/stack operand
    const Type* ty = i < in.arg_types.size() ? in.arg_types[i] : nullptr;
    if (!ty) return false;                              // unknown type
    if (ty->is_slice || ty->is_lambda) return false;
    if (!ty->struct_name.empty()) return false;
    if (ty->array_len > 0) return false;
    if (ty->is_fn_handle) return false;
    return ty->is_int() || ty->is_bool() || ty->is_float();
}

// The complete argument ABI must be consistent and register-only: every
// parallel metadata vector must be exactly args.size() (the lowering always
// populates them in lockstep; a mismatch is malformed), and every arg must be
// a single register word with at most four words total (a 5th spills to the
// stack, which a tail JMP cannot preserve).
bool args_are_register_only(const ThinInstr& in) {
    if (in.arg_frame_offs.size() != in.args.size()) return false;
    if (in.arg_types.size() != in.args.size()) return false;
    size_t words = 0;
    for (size_t i = 0; i < in.args.size(); ++i) {
        if (!arg_is_register_word(in, i)) return false;
        ++words;
        if (words > 4) return false;                   // >4 words spills to stack
    }
    return true;
}

} // namespace

EmberPreserved TailCallPass::run(ThinFunction& f, EmberAnalysisManager&) {
    // A function containing any try/catch/throw barrier is wholly ineligible:
    // a tail JMP would skip the catch unwinding / setjmp restore.
    if (function_has_exception_op(f)) return EmberPreserved::all();

    bool changed = false;
    for (auto& blk : f.blocks) {
        if (blk.term.kind != TermKind::Return) continue;
        if (blk.instrs.empty()) continue;
        ThinInstr& last = blk.instrs.back();
        if (last.op != ThinOp::CallScript) continue;       // direct same-module only
        if (last.is_tail_call) continue;                   // already marked -> no-op
        if (last.dst == 0) continue;                       // void / aggregate return
        if (last.dst != blk.term.ret) continue;            // result must flow to Return
        if (!compatible_return(last.ret_type, f.ret_type)) continue;
        // A hidden-return dest only appears on an aggregate-returning call
        // (already excluded by dst==0); defend against it anyway by rejecting
        // a struct ret_type.
        if (last.ret_type && !last.ret_type->struct_name.empty()) continue;
        // The complete argument ABI must use at most the four register words
        // with no slice/lambda/struct/hidden-return/unknown/stack operands and
        // consistent parallel metadata.
        if (!args_are_register_only(last)) continue;

        // Eligible. Mark the call. The Return terminator's ret is left
        // UNCHANGED (ret == dst stays), so the IR remains an ordinary
        // call-of-return-result shape that ordinary emission handles
        // correctly when the annotation is absent (e.g. after a serialize /
        // deserialize round trip without re-running this pass). Idempotence
        // depends on is_tail_call: a subsequent run sees the flag set and
        // skips this block.
        last.is_tail_call = true;
        changed = true;
    }
    return changed ? EmberPreserved::none() : EmberPreserved::all();
}

// register_passes
// ═══════════════════════════════════════════════════════════════════════════

void register_passes(EmberPassRegistry& reg) {
    reg.add<ConstPropPass>("constprop");
    reg.add<DeadCodeElimPass>("dce");
    reg.add<SimplifyCFGPass>("simplifycfg");
    reg.add<CSEPass>("cse");
    reg.add<GVNPass>("gvn");
    reg.add<LICMPass>("licm");
    reg.add<LoopStrengthReductionPass>("lsr");
    reg.add<StoreToLoadForwardPass>("forward");
    reg.add<CopyPropPass>("copyprop");
    reg.add<InstCombinePass>("instcombine");
    reg.add<DeadStoreElimPass>("dse");
    reg.add<BoundsCheckElimPass>("bounds-elim");
    reg.add<SCCPPass>("sccp");
    reg.add<LoopUnrollPass>("unroll");
    reg.add<DeadSpillElimPass>("spill_elim");
    reg.add<PeepholePass>("peephole");
    reg.add<BranchFoldingPass>("branch_folding");
    reg.add<BoolBranchPass>("boolbranch");
    reg.add<TailCallPass>("tailcall");
    reg.add<TailCallOptPass>("tco");
    reg.add<SSAPromotePass>("ssa");
    reg.add<SSAPromotePass>("mem2reg");
    reg.add<InlinePass>("inline");
}

} // namespace ember::ext_opt
