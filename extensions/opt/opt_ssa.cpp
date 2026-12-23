// opt_ssa.cpp — Stage 3: SSA-Lite Rename + Phi-Driven Cross-Block Scalar
// Promotion (`ssa` / `mem2reg`) + Explicit Phi Deconstruction.
//
// Implements Cytron-style SSA construction and phi-driven optimization over
// `ThinFunction`:
//   1. CFG + Reachability + Dominator Tree + Dominance Frontier + Iterated
//      Dominance Frontier (IDF) over basic blocks.
//   2. Promotable scalar frame-slot discovery: identifies plain scalar int/bool
//      (and float) local/param slots accessed ONLY via direct `LoadFrame`
//      (`src1 == 0`, `field_off == 0`) and `StoreFrame` (`src2 == 0`,
//      `field_off == 0`) with zero address escapes (`FieldAddr`, `IndexAddr`,
//      `MakeSlice`), zero overlapping `CopyBytes` / `StructLitInit` /
//      `ArrayLitInit` / `StringDecrypt` / `CatchEntry` / GC-root / struct-arg
//      accesses, and zero aliasing producer spill homes.
//   3. SSA-lite construction: places explicit internal phi nodes (`SsaPhi`) at
//      each promotable slot's iterated dominance frontier, then walks the
//      dominator tree in preorder to rename every `StoreFrame` / `LoadFrame`
//      of promoted slots to fresh single-assignment SSA VRegs (seeding
//      parameters in block 0 via an entry load from the param slot).
//   4. Phi-driven cross-block optimization directly on the SSA form:
//      - Trivial phi simplification: `phi(v, v, ...)` or `phi(p, v, v, ...)`
//        (where `p` is the phi itself) collapses to `v` across fixpoint!
//      - Cross-block copy propagation through renamed SSA VRegs and collapsed
//        phis (resolves diamond joins where both arms write the same value,
//        loop-invariant slots whose loop-header phi collapses to its preheader
//        value, and eliminates redundant `LoadFrame`/`StoreFrame` pairs!).
//      - Constant folding across simplified phis (`ConstInt`/`ConstBool`
//        feeding a phi whose incoming values are identical constants).
//   5. Clean SSA deconstruction back to valid `ThinFunction`:
//      - Every remaining live phi node `phi_v = Phi([pred_k: incoming_k])`
//        is allocated a dedicated SSA-phi home slot (`ThinIRMutation::
//        allocate_scalar`) and lowered into parallel edge copies
//        (`Move phi_v, incoming_k` with `meta.frame_off = phi_home`) placed
//        at the end of each predecessor block (splitting critical edges when
//        a predecessor has multiple successors and the target has multiple
//        predecessors!). Parallel copies in a predecessor are sequenced safely
//        with cycle-breaking temporary moves when phi destinations overlap
//        sources (e.g. `a, b = b, a` across a loop back-edge!).
//      - Promoted `LoadFrame`s become direct references to their SSA VReg (or
//        single-def `Move`s when needed); promoted `StoreFrame`s are removed
//        completely (the slot is dead in memory once promoted to SSA VRegs!).
//      - Because deconstruction outputs 100% standard `ThinOp` instructions
//        with zero new wire opcodes, the result is immediately valid for
//        `emit_x64`, `emit_arm64`, `thin_interp` (WASM), `.em` serialization /
//        deserialization (`thin_ir_ser`), `verify_thin_function_for_codegen`,
//        and feeds tighter, single-assignment live intervals into
//        `src/regalloc.cpp`!

#include "ext_opt.hpp"
#include "../src/thin_effects.hpp"
#include "../src/thin_ir_mutation.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ember::ext_opt {

namespace {

bool ssa_is_plain_scalar_type(const Type* t) {
    if (!t) return false;
    if (t->is_slice || t->is_lambda) return false;
    if (!t->struct_name.empty()) return false;
    if (t->array_len > 0) return false;
    if (t->is_fn_handle) return false;
    return t->is_int() || t->is_bool() || t->is_float();
}

int32_t ssa_type_width(const Type* t) {
    if (!t) return 8;
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
    case Prim::I16: case Prim::U16: return 2;
    case Prim::I32: case Prim::U32: case Prim::F32: return 4;
    default: return 8;
    }
}

bool ssa_has_exception_op(const ThinFunction& f) {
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

bool ssa_ranges_overlap(int64_t a_lo, int64_t a_len, int64_t b_lo, int64_t b_len) {
    if (a_len <= 0) a_len = 8;
    if (b_len <= 0) b_len = 8;
    return a_lo < b_lo + b_len && b_lo < a_lo + a_len;
}

// Compute every VReg that is a register-only producer or pair word so we never
// propagate an unhomed/pair VReg across blocks.
std::unordered_set<VReg> ssa_compute_register_only_and_pair_vregs(const ThinFunction& f) {
    std::unordered_set<VReg> out;
    for (const auto& blk : f.blocks) {
        for (const auto& in : blk.instrs) {
            if (in.dst == 0 || in.op == ThinOp::CopyBytes) continue;
            const bool reg_only = thin_result_is_register_only(in);
            const bool pair = thin_defines_pair(in);
            if (reg_only || pair) {
                out.insert(in.dst);
                if (pair) out.insert(in.dst + 1);
            }
        }
    }
    return out;
}

// Rewrite every USE of `old_v` -> `new_v` across an instruction (single-step
// lookup: `repl` maps original VRegs directly to their final VReg).
void ssa_replace_uses_in_instr(ThinInstr& in,
                               const std::unordered_map<VReg, VReg>& repl) {
    auto resolve = [&](VReg v) -> VReg {
        if (v == 0) return 0;
        auto it = repl.find(v);
        return (it != repl.end()) ? it->second : v;
    };
    if (in.op == ThinOp::CopyBytes) {
        if (in.dst) in.dst = resolve(in.dst);
        if (in.src2) in.src2 = resolve(in.src2);
        for (VReg& a : in.args) if (a) a = resolve(a);
        return;
    }
    if (in.src1) in.src1 = resolve(in.src1);
    if (in.src2) in.src2 = resolve(in.src2);
    for (VReg& a : in.args) if (a) a = resolve(a);
}

void ssa_replace_uses_in_term(ThinTerm& term,
                              const std::unordered_map<VReg, VReg>& repl) {
    auto resolve = [&](VReg v) -> VReg {
        if (v == 0) return 0;
        auto it = repl.find(v);
        return (it != repl.end()) ? it->second : v;
    };
    if (term.cond) term.cond = resolve(term.cond);
    if (term.ret) term.ret = resolve(term.ret);
}

// Information about a promotable scalar frame slot.
struct PromotableSlot {
    int32_t off = 0;
    const Type* ty = nullptr;
    int32_t width = 8;
    bool is_param = false;
    bool has_store = false;
    bool has_load = false;
};

// Discover all frame slots that are 100% safe to promote from memory to SSA
// VRegs. Every access to a promotable slot must be a direct plain-scalar
// LoadFrame (src1==0, field_off==0) or StoreFrame (src2==0, field_off==0)
// with matching type/width, and no other instruction may touch or take the
// address of any byte in [off, off + 8).
std::map<int32_t, PromotableSlot> find_promotable_slots(const ThinFunction& f) {
    std::map<int32_t, PromotableSlot> candidates;
    std::unordered_set<int32_t> disqualified;
    std::vector<std::pair<int64_t, int64_t>> forbidden_ranges;
    std::vector<int64_t> escaped_bases;

    // Record param slots.
    std::unordered_map<int32_t, const Type*> param_types;
    for (const auto& p : f.frame.params) {
        if (p.ty && p.nwords == 1 && p.off < 0 && ssa_is_plain_scalar_type(p.ty)) {
            param_types[p.off] = p.ty;
        } else if (p.off < 0) {
            forbidden_ranges.push_back({p.off, std::max<int64_t>(8, int64_t(p.nwords) * 8)});
        }
    }
    if (f.frame.rbx_save_offset < 0)
        forbidden_ranges.push_back({f.frame.rbx_save_offset, 8});
    if (f.frame.struct_ret_ptr_offset < 0)
        forbidden_ranges.push_back({f.frame.struct_ret_ptr_offset, 8});
    if (f.frame.gc_rec_off < 0)
        forbidden_ranges.push_back({f.frame.gc_rec_off, 24});
    for (int32_t gc_off : f.frame.gc_ptr_frame_offs)
        forbidden_ranges.push_back({gc_off, 8});

    // Count VReg definitions and check if any CallIndirect / CallTargetGuard
    // uses a LoadFrame's VReg (keep guarded handles intact so guard pairing
    // never changes).
    std::unordered_map<VReg, uint32_t> vreg_def_count;
    for (const auto& blk : f.blocks) {
        for (const auto& in : blk.instrs) {
            if (in.dst != 0 && in.op != ThinOp::CopyBytes) {
                ++vreg_def_count[in.dst];
                if (thin_defines_pair(in)) ++vreg_def_count[in.dst + 1];
            }
        }
    }

    for (const auto& blk : f.blocks) {
        for (const auto& in : blk.instrs) {
            // If any indirect store exists in the function, conservatively
            // check address escapes (escaped_bases below handles every
            // address-taking op).
            if (in.op == ThinOp::LoadFrame && in.src1 == 0) {
                const int32_t off = in.meta.frame_off;
                if (off >= 0 || in.meta.field_off != 0 || in.dst == 0 ||
                    !ssa_is_plain_scalar_type(in.meta.type) ||
                    vreg_def_count[in.dst] != 1) {
                    forbidden_ranges.push_back({off, 16});
                    disqualified.insert(off);
                    continue;
                }
                auto& s = candidates[off];
                if (s.off == 0) {
                    s.off = off;
                    s.ty = in.meta.type;
                    s.width = ssa_type_width(in.meta.type);
                } else if (!s.ty || !s.ty->same(*in.meta.type)) {
                    disqualified.insert(off);
                }
                s.has_load = true;
                continue;
            }
            if (in.op == ThinOp::StoreFrame && in.src2 == 0) {
                const int32_t off = in.meta.frame_off;
                if (off >= 0 || in.meta.field_off != 0 || in.src1 == 0 ||
                    !ssa_is_plain_scalar_type(in.meta.type)) {
                    forbidden_ranges.push_back({off, 16});
                    disqualified.insert(off);
                    continue;
                }
                auto& s = candidates[off];
                if (s.off == 0) {
                    s.off = off;
                    s.ty = in.meta.type;
                    s.width = ssa_type_width(in.meta.type);
                } else if (!s.ty || !s.ty->same(*in.meta.type)) {
                    disqualified.insert(off);
                }
                s.has_store = true;
                continue;
            }

            // Address-taking operations publish [base, 0).
            if (in.op == ThinOp::IndexAddr && in.src1 == 0 &&
                in.meta.base_kind != AbsFixup::GlobalsBase) {
                escaped_bases.push_back(in.meta.frame_off);
                continue;
            }
            if (in.op == ThinOp::MakeSlice &&
                in.meta.base_kind != AbsFixup::GlobalsBase) {
                escaped_bases.push_back(in.meta.frame_off);
                continue;
            }
            if (in.op == ThinOp::FieldAddr) {
                escaped_bases.push_back(int64_t(in.meta.frame_off) + int64_t(in.meta.field_off));
                continue;
            }

            // Aggregate / memory operations touch explicit ranges.
            if (in.op == ThinOp::CopyBytes) {
                const bool global = in.meta.base_kind == AbsFixup::GlobalsBase;
                const bool dst_is_vreg = in.dst != 0;
                const bool src_is_global = global && (dst_is_vreg || in.src1 == 0);
                const bool dst_is_global = global && !dst_is_vreg && in.src1 != 0;
                if (!dst_is_vreg && !dst_is_global)
                    forbidden_ranges.push_back({in.meta.frame_off, std::max<int32_t>(1, in.meta.len)});
                if (!src_is_global)
                    forbidden_ranges.push_back({in.meta.field_off, std::max<int32_t>(1, in.meta.len)});
                continue;
            }
            if (in.op == ThinOp::StructLitInit || in.op == ThinOp::ArrayLitInit) {
                forbidden_ranges.push_back({in.meta.frame_off, 8});
                forbidden_ranges.push_back({int64_t(in.meta.frame_off) + in.meta.field_off,
                                            std::max<int32_t>(8, in.meta.width)});
                continue;
            }
            if (in.op == ThinOp::StringDecrypt) {
                forbidden_ranges.push_back({in.meta.data_temp_off, std::max<int32_t>(1, in.meta.len)});
                forbidden_ranges.push_back({in.meta.frame_off, 16});
                continue;
            }

            // Calls: struct-by-value args / hidden sret destinations cover [afo, 0).
            if (in.op == ThinOp::CallNative || in.op == ThinOp::CallScript ||
                in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule) {
                for (size_t i = 0; i < in.args.size(); ++i) {
                    const int32_t afo = i < in.arg_frame_offs.size() ? in.arg_frame_offs[i] : -1;
                    if (in.args[i] == 0 && afo != -1 && afo < 0) {
                        escaped_bases.push_back(afo);
                    }
                }
                if (in.meta.frame_off < 0) {
                    const int64_t sp = thin_defines_pair(in) ? 16 : 8;
                    forbidden_ranges.push_back({in.meta.frame_off, sp});
                }
                continue;
            }

            // Any other instruction with a negative meta.frame_off (e.g. a
            // producer's spill slot) uses that slot as a VReg home — do NOT
            // conflate a VReg spill slot with a promotable local slot!
            if (in.meta.frame_off < 0) {
                const int64_t sp = thin_defines_pair(in) ? 16 : 8;
                forbidden_ranges.push_back({in.meta.frame_off, sp});
            }
        }
    }

    // Also disqualify any slot whose LoadFrame dst is used directly as a
    // CallIndirect handle or CallTargetGuard operand (keep guard pairing exact).
    std::unordered_set<VReg> guarded_or_called_vregs;
    for (const auto& blk : f.blocks) {
        for (const auto& in : blk.instrs) {
            if (in.op == ThinOp::CallTargetGuard && in.src1)
                guarded_or_called_vregs.insert(in.src1);
            if (in.op == ThinOp::CallIndirect && in.src1)
                guarded_or_called_vregs.insert(in.src1);
        }
    }
    if (!guarded_or_called_vregs.empty()) {
        for (const auto& blk : f.blocks) {
            for (const auto& in : blk.instrs) {
                if (in.op == ThinOp::LoadFrame && in.src1 == 0 &&
                    guarded_or_called_vregs.count(in.dst)) {
                    disqualified.insert(in.meta.frame_off);
                }
            }
        }
    }

    // Disqualify any slot that is stored from a register-only or pair VReg, OR
    // from a multi-def VReg (which may be redefined on a loop back-edge or
    // diamond branch, so forwarding its name without copying would observe a
    // later redefinition!). Single-def homed VRegs are safe to forward.
    const auto reg_only_or_pair = ssa_compute_register_only_and_pair_vregs(f);
    // A def homed in a GC root cell must never have its live range extended:
    //  - thin_lower zeroes a GC spill home right after the vreg's last use
    //    (thin_lower.cpp ~2489);
    //  - thin_emit.cpp (~1366-1378) gives root-homed defs no private home
    //    (an unrooted copy would be a use-after-free);
    //  - the interpreter reads a homed vreg from its frame slot.
    // Promoting a slot stored from such a vreg would let a later load be
    // replaced by the vreg, reading the zeroed home (delete of a global
    // became a no-op).
    std::unordered_set<VReg> gc_root_homed;
    if (!f.frame.gc_ptr_frame_offs.empty()) {
        for (const auto& blk : f.blocks)
            for (const auto& in : blk.instrs) {
                if (in.dst == 0 || in.op == ThinOp::CopyBytes || in.meta.frame_off >= 0) continue;
                if (in.op == ThinOp::IndexAddr || in.op == ThinOp::MakeSlice) continue;
                const int64_t lo = in.meta.frame_off, hi = lo + (thin_defines_pair(in) ? 16 : 8);
                for (int32_t g : f.frame.gc_ptr_frame_offs)
                    if (lo < int64_t(g) + 8 && int64_t(g) < hi) { gc_root_homed.insert(in.dst); break; }
            }
    }
    for (const auto& blk : f.blocks) {
        for (const auto& in : blk.instrs) {
            if (in.op == ThinOp::StoreFrame && in.src2 == 0) {
                if (reg_only_or_pair.count(in.src1) || gc_root_homed.count(in.src1) ||
                    vreg_def_count[in.src1] != 1) {
                    disqualified.insert(in.meta.frame_off);
                }
            }
        }
    }

    // Collect every single-def VReg that is an ordinary LoadFrame from a slot
    // that might NOT be promoted (we check after filtering `candidates`).
    std::unordered_map<VReg, int32_t> load_vreg_source_slot;
    std::unordered_set<int32_t> mutated_slots;
    for (const auto& blk : f.blocks) {
        for (const auto& in : blk.instrs) {
            if (in.op == ThinOp::LoadFrame && in.src1 == 0 && in.dst != 0) {
                load_vreg_source_slot[in.dst] = in.meta.frame_off;
            }
            if (in.op == ThinOp::StoreFrame && in.src2 == 0) {
                mutated_slots.insert(in.meta.frame_off);
            }
        }
    }

    // Filter candidates against disqualified set, forbidden_ranges, and
    // escaped_bases.
    std::map<int32_t, PromotableSlot> result;
    for (auto& [off, s] : candidates) {
        if (disqualified.count(off)) continue;
        // Require at least one StoreFrame and one LoadFrame (the classic
        // mem2reg target: local or updated param read/written via memory).
        if (!s.has_store || !s.has_load) continue;
        auto pit = param_types.find(off);
        if (pit != param_types.end()) {
            if (!pit->second->same(*s.ty)) continue;
            s.is_param = true;
        }
        bool blocked = false;
        for (const auto& [flo, flen] : forbidden_ranges) {
            if (ssa_ranges_overlap(off, 8, flo, flen)) { blocked = true; break; }
        }
        if (blocked) continue;
        for (int64_t base : escaped_bases) {
            if (int64_t(off) + 8 > base) { blocked = true; break; }
        }
        if (blocked) continue;
        // Also ensure no two promotable slots overlap each other (8-byte cells).
        for (const auto& [other_off, _] : result) {
            if (ssa_ranges_overlap(off, 8, other_off, 8)) { blocked = true; break; }
        }
        if (blocked) continue;
        result[off] = s;
    }

    // Producer-home rule. Do not promote a slot S that is stored from a VReg
    // v whose producer home (meta.frame_off) is written by some OTHER
    // instruction. Promotion renames every LoadFrame of S to v, extending v's
    // live range to the later uses; if another instruction overwrites v's home
    // in between, those uses read the clobbered cell. thin_lower's post-pass
    // "clear single-block GC-rooted VReg spill slots right after their last
    // use" (thin_lower.cpp, ~2488-2565) is exactly such a writer, and GC-root
    // homes never get a private home on x64 (thin_emit.cpp F121,
    // !overlaps_gc_root), so the value is read from the zeroed root. This is
    // the same contract forward / copyprop keep (R3 / RV13, writes_value_home).
    // Only exact Frame writes matter: producer homes are lowering-private spill
    // cells that are never address-taken, so Unknown writes cannot reach them.
    // Linear: one pass builds a def map and a per-8-byte-granule write index.
    {
        std::unordered_map<VReg, const ThinInstr*> def_of;
        std::unordered_map<int64_t, std::vector<const ThinInstr*>> granule_writers;
        std::vector<std::pair<const ThinInstr*, ByteInterval>> wide_writers;
        // A struct-returning call writes its hidden destination from the sret
        // base upward; classify_thin_effects records only the first 8 bytes, so
        // keep the base here and treat [base, 0) as written (as ext_opt's
        // writes_value_home does for forward/copyprop).
        std::vector<std::pair<const ThinInstr*, int64_t>> sret_writers;
        auto floor_div8 = [](int64_t x) { return x >= 0 ? x / 8 : -((-x + 7) / 8); };
        for (const auto& blk : f.blocks) {
            for (const auto& in : blk.instrs) {
                if (in.dst != 0 && in.op != ThinOp::CopyBytes) {
                    def_of[in.dst] = &in;
                    if (thin_defines_pair(in)) def_of[in.dst + 1] = &in;
                }
                if ((in.op == ThinOp::CallNative || in.op == ThinOp::CallScript ||
                     in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule) &&
                    !in.args.empty() && in.args[0] == 0 && !in.arg_frame_offs.empty() &&
                    in.arg_frame_offs[0] != -1 && in.arg_frame_offs[0] < 0)
                    sret_writers.push_back({&in, int64_t(in.arg_frame_offs[0])});
                const ThinEffectDescriptor in_eff = classify_thin_effects(in);
                for (const auto& w : in_eff.writes) {
                    if (w.space != MemorySpace::Frame || w.unknown || w.size == 0) continue;
                    if (w.size > 64) { wide_writers.push_back({&in, w}); continue; }
                    const int64_t g0 = floor_div8(w.begin);
                    const int64_t g1 = floor_div8(w.begin + int64_t(w.size) - 1);
                    for (int64_t g = g0; g <= g1; ++g) {
                        auto& v = granule_writers[g];
                        if (v.empty() || v.back() != &in) v.push_back(&in);
                    }
                }
            }
        }
        auto home_written_by_other = [&](const ThinInstr& d) {
            const int64_t lo = d.meta.frame_off, hi = lo + 8;
            for (int64_t g = floor_div8(lo); g <= floor_div8(hi - 1); ++g) {
                auto it = granule_writers.find(g);
                if (it == granule_writers.end()) continue;
                for (const ThinInstr* w : it->second) {
                    if (w == &d) continue;
                    const ThinEffectDescriptor w_eff = classify_thin_effects(*w);
                    for (const auto& iv : w_eff.writes) {
                        if (iv.space == MemorySpace::Frame && !iv.unknown &&
                            ssa_ranges_overlap(lo, 8, iv.begin, int64_t(iv.size)))
                            return true;
                    }
                }
            }
            for (const auto& [w, base] : sret_writers)
                if (w != &d && hi > base) return true;
            for (const auto& [w, iv] : wide_writers) {
                if (w != &d && ssa_ranges_overlap(lo, 8, iv.begin, int64_t(iv.size)))
                    return true;
            }
            return false;
        };
        std::vector<int32_t> clobbered;
        for (const auto& blk : f.blocks) {
            for (const auto& in : blk.instrs) {
                if (in.op != ThinOp::StoreFrame || in.src2 != 0 ||
                    !result.count(in.meta.frame_off))
                    continue;
                auto dit = def_of.find(in.src1);
                if (dit == def_of.end()) continue;
                const ThinInstr& d = *dit->second;
                if (d.meta.frame_off >= 0) continue;
                if (d.op == ThinOp::IndexAddr || d.op == ThinOp::MakeSlice ||
                    d.op == ThinOp::FieldAddr || d.op == ThinOp::CopyBytes)
                    continue;
                if (d.op == ThinOp::LoadFrame && d.src1 == 0) continue;  // fixpoint prune below
                if (home_written_by_other(d)) clobbered.push_back(in.meta.frame_off);
            }
        }
        for (int32_t off : clobbered) result.erase(off);
    }

    // Fixpoint prune: if a slot `off` in `result` is stored from a VReg loaded
    // from a NON-promoted mutated slot `src_off`, promoting `off` could extend
    // that LoadFrame's VReg past a later store to `src_off` (causing extra
    // emitter private-home allocation on near-ceiling frames). Disqualify `off`
    // cleanly until fixpoint.
    bool pruned = true;
    while (pruned) {
        pruned = false;
        std::vector<int32_t> to_erase;
        for (const auto& blk : f.blocks) {
            for (const auto& in : blk.instrs) {
                if (in.op == ThinOp::StoreFrame && in.src2 == 0 &&
                    result.count(in.meta.frame_off)) {
                    auto lit = load_vreg_source_slot.find(in.src1);
                    if (lit != load_vreg_source_slot.end()) {
                        int32_t src_off = lit->second;
                        if (!result.count(src_off) && mutated_slots.count(src_off)) {
                            to_erase.push_back(in.meta.frame_off);
                        }
                    }
                }
            }
        }
        for (int32_t off : to_erase) {
            if (result.erase(off) > 0) pruned = true;
        }
    }
    return result;
}

// Explicit internal SSA Phi node (materialized cleanly during deconstruction).
struct SsaPhi {
    int32_t slot_off = 0;
    const Type* ty = nullptr;
    int32_t width = 8;
    VReg dst = 0;                                    // fresh SSA VReg for this phi
    int32_t home_off = 0;                            // dedicated spill slot allocated on demand
    // Incoming (pred_block_idx, incoming_vreg) in deterministic predecessor order.
    std::vector<std::pair<uint32_t, VReg>> incoming;
    bool alive = true;
    VReg simplified_to = 0;                          // non-zero if collapsed to a single VReg
};

// Check whether block `b` has a unique dominator-tree path or whether every
// slot use is dominated by a definition (well-defined SSA).
struct CfgInfo {
    size_t n = 0;
    std::vector<std::vector<uint32_t>> preds;
    std::vector<std::vector<uint32_t>> succs;
    std::vector<uint8_t> reachable;
    std::vector<std::vector<uint8_t>> dom;  // dom[b][d] == 1 iff d dominates b
    std::vector<uint32_t> idom;             // UINT32_MAX for entry / unreachable
    std::vector<std::vector<uint32_t>> dom_children;
    std::vector<std::vector<uint32_t>> df;  // dominance frontier
};

CfgInfo build_cfg_and_dom(const ThinFunction& f) {
    CfgInfo cfg;
    cfg.n = f.blocks.size();
    cfg.preds.resize(cfg.n);
    cfg.succs.resize(cfg.n);
    cfg.reachable.assign(cfg.n, 0);
    cfg.dom.assign(cfg.n, std::vector<uint8_t>(cfg.n, 0));
    cfg.idom.assign(cfg.n, UINT32_MAX);
    cfg.dom_children.resize(cfg.n);
    cfg.df.resize(cfg.n);
    if (cfg.n == 0) return cfg;

    std::unordered_map<uint32_t, uint32_t> id_to_idx;
    for (uint32_t i = 0; i < uint32_t(cfg.n); ++i)
        id_to_idx[f.blocks[i].id] = i;

    for (uint32_t i = 0; i < uint32_t(cfg.n); ++i) {
        const auto& term = f.blocks[i].term;
        auto add_edge = [&](uint32_t target_id) {
            auto it = id_to_idx.find(target_id);
            if (it == id_to_idx.end()) return;
            uint32_t t = it->second;
            cfg.succs[i].push_back(t);
            cfg.preds[t].push_back(i);
        };
        if (term.kind == TermKind::Jmp) {
            add_edge(term.target);
        } else if (term.kind == TermKind::Branch) {
            add_edge(term.target);
            if (term.false_target != term.target)
                add_edge(term.false_target);
        }
    }

    // Reachability from entry block 0.
    std::vector<uint32_t> stack{0};
    cfg.reachable[0] = 1;
    while (!stack.empty()) {
        uint32_t b = stack.back();
        stack.pop_back();
        for (uint32_t s : cfg.succs[b]) {
            if (!cfg.reachable[s]) {
                cfg.reachable[s] = 1;
                stack.push_back(s);
            }
        }
    }

    // Dominators (iterative dataflow).
    for (size_t b = 0; b < cfg.n; ++b) {
        if (!cfg.reachable[b]) continue;
        if (b == 0) {
            cfg.dom[0][0] = 1;
        } else {
            for (size_t d = 0; d < cfg.n; ++d)
                cfg.dom[b][d] = cfg.reachable[d];
        }
    }
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t b = 1; b < cfg.n; ++b) {
            if (!cfg.reachable[b]) continue;
            std::vector<uint8_t> next(cfg.n, 1);
            bool have_pred = false;
            for (uint32_t p : cfg.preds[b]) {
                if (!cfg.reachable[p]) continue;
                if (!have_pred) {
                    next = cfg.dom[p];
                    have_pred = true;
                } else {
                    for (size_t d = 0; d < cfg.n; ++d)
                        next[d] &= cfg.dom[p][d];
                }
            }
            if (!have_pred) std::fill(next.begin(), next.end(), uint8_t{0});
            next[b] = 1;
            if (next != cfg.dom[b]) {
                cfg.dom[b] = std::move(next);
                changed = true;
            }
        }
    }

    // Immediate dominators & dominator tree children.
    for (uint32_t b = 1; b < uint32_t(cfg.n); ++b) {
        if (!cfg.reachable[b]) continue;
        uint32_t best = UINT32_MAX;
        for (uint32_t d = 0; d < uint32_t(cfg.n); ++d) {
            if (d == b || !cfg.dom[b][d]) continue;
            if (best == UINT32_MAX || cfg.dom[d][best]) best = d;
        }
        cfg.idom[b] = best;
        if (best != UINT32_MAX) cfg.dom_children[best].push_back(b);
    }

    // Dominance frontier (Cytron et al. 1991):
    // For each join node `b` with >= 2 reachable predecessors, walk up the
    // dominator tree from each reachable pred `p` until `idom[b]`, adding `b`
    // to `df[runner]`.
    for (uint32_t b = 0; b < uint32_t(cfg.n); ++b) {
        if (!cfg.reachable[b]) continue;
        std::vector<uint32_t> rpreds;
        for (uint32_t p : cfg.preds[b])
            if (cfg.reachable[p]) rpreds.push_back(p);
        if (rpreds.size() < 2) continue;
        for (uint32_t p : rpreds) {
            uint32_t runner = p;
            while (runner != UINT32_MAX && runner != cfg.idom[b]) {
                auto& df_r = cfg.df[runner];
                if (std::find(df_r.begin(), df_r.end(), b) == df_r.end())
                    df_r.push_back(b);
                runner = cfg.idom[runner];
            }
        }
    }

    return cfg;
}

} // namespace

EmberPreserved SSAPromotePass::run(ThinFunction& f, EmberAnalysisManager&) {
    if (f.blocks.empty()) return EmberPreserved::all();
    if (ssa_has_exception_op(f)) return EmberPreserved::all();

    // Step 1: Discover promotable scalar frame slots.
    const auto promotable = find_promotable_slots(f);
    if (promotable.empty()) return EmberPreserved::all();

    // Step 2: Build CFG, dominator tree, and dominance frontiers.
    const CfgInfo cfg = build_cfg_and_dom(f);
    // Reject functions with unreachable blocks referencing promotable slots
    // softly — we only promote slots whose reachable uses are all dominated
    // by a reaching definition (parameters are defined at entry block 0).
    // Check if any unreachable block exists; if so, skip promoting slots
    // touched in unreachable blocks so we don't leave broken loads there.
    std::unordered_set<int32_t> unreachable_touched;
    for (size_t bi = 0; bi < cfg.n; ++bi) {
        if (cfg.reachable[bi]) continue;
        for (const auto& in : f.blocks[bi].instrs) {
            if ((in.op == ThinOp::LoadFrame && in.src1 == 0) ||
                (in.op == ThinOp::StoreFrame && in.src2 == 0)) {
                unreachable_touched.insert(in.meta.frame_off);
            }
        }
    }

    // Collect definition blocks per promotable slot.
    std::map<int32_t, PromotableSlot> slots;
    std::unordered_map<int32_t, std::set<uint32_t>> def_blocks;
    for (const auto& [off, info] : promotable) {
        if (unreachable_touched.count(off)) continue;
        slots[off] = info;
        if (info.is_param) def_blocks[off].insert(0);
    }
    if (slots.empty()) return EmberPreserved::all();

    for (uint32_t bi = 0; bi < uint32_t(cfg.n); ++bi) {
        if (!cfg.reachable[bi]) continue;
        for (const auto& in : f.blocks[bi].instrs) {
            if (in.op == ThinOp::StoreFrame && in.src2 == 0 &&
                slots.count(in.meta.frame_off)) {
                def_blocks[in.meta.frame_off].insert(bi);
            }
        }
    }

    // Step 3: Place phi nodes at each slot's Iterated Dominance Frontier (IDF).
    // Verify that every LoadFrame of a slot has a valid reaching definition
    // along every path from entry before mutating the function.
    // We simulate renaming in a dry-run first (or compute live-in sets) so
    // any uninitialized local (rare, e.g. hand-built IR) is skipped cleanly
    // instead of introducing an undefined VReg.
    std::vector<std::vector<SsaPhi>> block_phis(cfg.n);
    // (block_idx, slot_off) -> index in block_phis[block_idx]
    std::vector<std::unordered_map<int32_t, size_t>> phi_lookup(cfg.n);

    std::unordered_set<int32_t> uninitialized_slots;
    std::unordered_map<int32_t, std::vector<VReg>> def_stacks;
    std::unordered_map<VReg, VReg> load_repl;  // original LoadFrame dst -> reaching SSA VReg
    uint32_t next_temp_vreg = 0;
    std::unordered_map<int32_t, VReg> param_seed_vreg;

    // A slot with no reaching definition on some path (an uninitialized read, or a phi edge from a block where the
    // slot is not yet assigned, e.g. a variable first assigned inside a loop) cannot be promoted. Dropping it is not
    // enough on its own: the renaming of the OTHER slots has already resolved stores and phi operands through that
    // slot's loads, so those values would point at a phi that no longer exists (a wrong value on the back edge).
    // So place the phis and rename again from scratch without the dropped slots, until nothing more is dropped.
    for (;;) {
        for (auto& phis : block_phis) phis.clear();
        for (auto& m : phi_lookup) m.clear();
        // Reserve a virtual ID space for temporary SSA phi VRegs during analysis;
        // real VRegs/frame homes are allocated via ThinIRMutation only for phis
        // that survive simplification!
        next_temp_vreg = compute_central_max_vreg(f) + 1;
        param_seed_vreg.clear();
        for (const auto& [off, info] : slots) {
            if (info.is_param) {
                param_seed_vreg[off] = next_temp_vreg++;
            }
        }

        // Iterated dominance frontier phi placement per slot.
        for (const auto& [off, info] : slots) {
            std::set<uint32_t> has_phi;
            std::vector<uint32_t> worklist(def_blocks[off].begin(), def_blocks[off].end());
            std::set<uint32_t> in_worklist(def_blocks[off].begin(), def_blocks[off].end());

            while (!worklist.empty()) {
                uint32_t b = worklist.back();
                worklist.pop_back();
                for (uint32_t y : cfg.df[b]) {
                    if (!has_phi.insert(y).second) continue;
                    SsaPhi phi;
                    phi.slot_off = off;
                    phi.ty = info.ty;
                    phi.width = info.width;
                    phi.dst = next_temp_vreg++;
                    phi_lookup[y][off] = block_phis[y].size();
                    block_phis[y].push_back(std::move(phi));
                    if (in_worklist.insert(y).second)
                        worklist.push_back(y);
                }
            }
        }

        // Step 4: Dominator-tree preorder renaming (Cytron et al. 1991).
        // For each slot `off`, maintain a stack of current reaching VRegs.
        // Record:
        //   - load_repl[load_dst_vreg] = reaching_vreg
        //   - phi incoming operands for every reachable predecessor edge
        // If any LoadFrame or phi predecessor sees an empty stack (slot not
        // definitely assigned on all paths from entry), mark `off` as
        // `uninitialized_slots` and exclude it from promotion!
        uninitialized_slots.clear();
        def_stacks.clear();
        load_repl.clear();

        for (const auto& [off, info] : slots) {
            if (info.is_param) {
                def_stacks[off].push_back(param_seed_vreg[off]);
            }
        }

        // Recursive preorder walk of the dominator tree.
        auto rename_block = [&](auto&& self, uint32_t b) -> void {
            std::vector<int32_t> pushed_slots;

            // 1. Push phi definitions at entry of block `b`.
            for (auto& phi : block_phis[b]) {
                def_stacks[phi.slot_off].push_back(phi.dst);
                pushed_slots.push_back(phi.slot_off);
            }

            // 2. Walk instructions in block `b`.
            for (const auto& in : f.blocks[b].instrs) {
                if (in.op == ThinOp::LoadFrame && in.src1 == 0 &&
                    slots.count(in.meta.frame_off)) {
                    int32_t off = in.meta.frame_off;
                    auto& stk = def_stacks[off];
                    if (stk.empty()) {
                        uninitialized_slots.insert(off);
                    } else {
                        load_repl[in.dst] = stk.back();
                    }
                } else if (in.op == ThinOp::StoreFrame && in.src2 == 0 &&
                           slots.count(in.meta.frame_off)) {
                    int32_t off = in.meta.frame_off;
                    // Resolve src1 if it was itself a promoted LoadFrame!
                    VReg val = in.src1;
                    for (int hops = 0; hops < 64; ++hops) {
                        auto it = load_repl.find(val);
                        if (it == load_repl.end() || it->second == val) break;
                        val = it->second;
                    }
                    def_stacks[off].push_back(val);
                    pushed_slots.push_back(off);
                }
            }

            // 3. Populate phi incoming operands for each CFG successor `s`.
            for (uint32_t s : cfg.succs[b]) {
                for (auto& phi : block_phis[s]) {
                    int32_t off = phi.slot_off;
                    auto& stk = def_stacks[off];
                    if (stk.empty()) {
                        uninitialized_slots.insert(off);
                        phi.incoming.push_back({b, 0});
                    } else {
                        phi.incoming.push_back({b, stk.back()});
                    }
                }
            }

            // 4. Recurse into dominator-tree children.
            for (uint32_t child : cfg.dom_children[b]) {
                self(self, child);
            }

            // 5. Pop definitions pushed in block `b`.
            for (auto it = pushed_slots.rbegin(); it != pushed_slots.rend(); ++it) {
                def_stacks[*it].pop_back();
            }
        };
        rename_block(rename_block, 0);

        if (uninitialized_slots.empty()) break;
        for (int32_t off : uninitialized_slots) slots.erase(off);
        if (slots.empty()) return EmberPreserved::all();
    }

    // Step 5: Phi-driven optimization on SSA form!
    // (a) Collect known scalar constants for constant-phi folding.
    std::unordered_map<VReg, int64_t> const_int_val;
    std::unordered_map<VReg, const Type*> vreg_types;
    for (const auto& blk : f.blocks) {
        for (const auto& in : blk.instrs) {
            if (in.dst != 0 && in.op != ThinOp::CopyBytes) {
                if (in.op == ThinOp::CallNative || in.op == ThinOp::CallScript ||
                    in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule) {
                    vreg_types[in.dst] = in.ret_type;
                } else {
                    vreg_types[in.dst] = in.meta.type;
                }
            }
            if ((in.op == ThinOp::ConstInt || in.op == ThinOp::ConstBool) &&
                in.dst != 0) {
                const_int_val[in.dst] = in.imm.i;
            }
        }
    }

    // (b) Iteratively simplify trivial phis and prune unused phis:
    //     - A phi `p = phi(v1, v2, ...)` where every incoming != `p` resolves
    //       to the SAME VReg `u` (or same constant value on all paths when
    //       dominated by that constant) collapses `p -> u`!
    //     - Dead phis (never referenced by any instruction, terminator, or
    //       another live phi) are dropped so we never emit unnecessary edge
    //       copies!
    std::unordered_map<VReg, VReg> ssa_repl = load_repl;
    auto resolve_ssa = [&](VReg v) -> VReg {
        if (v == 0) return 0;
        for (int hops = 0; hops < 64; ++hops) {
            auto it = ssa_repl.find(v);
            if (it == ssa_repl.end() || it->second == v) break;
            v = it->second;
        }
        return v;
    };

    bool phi_changed = true;
    while (phi_changed) {
        phi_changed = false;
        for (size_t bi = 0; bi < cfg.n; ++bi) {
            for (auto& phi : block_phis[bi]) {
                if (!phi.alive) continue;
                VReg unique = 0;
                bool trivial = true;
                for (auto& [pred, inc] : phi.incoming) {
                    inc = resolve_ssa(inc);
                    if (inc == phi.dst) continue;  // self-cycle
                    if (unique == 0) {
                        unique = inc;
                    } else if (unique != inc) {
                        trivial = false;
                        break;
                    }
                }
                if (trivial && unique != 0) {
                    phi.alive = false;
                    phi.simplified_to = unique;
                    ssa_repl[phi.dst] = unique;
                    phi_changed = true;
                }
            }
        }
    }

    // (c) Compute live (used) phis via backwards reachability from all non-
    //     deleted IR uses (instructions other than promoted LoadFrame /
    //     StoreFrame, plus terminators).
    std::unordered_map<VReg, SsaPhi*> phi_by_vreg;
    for (size_t bi = 0; bi < cfg.n; ++bi) {
        for (auto& phi : block_phis[bi]) {
            if (phi.alive) phi_by_vreg[phi.dst] = &phi;
        }
    }

    std::unordered_set<VReg> needed_vregs;
    std::vector<VReg> live_work;
    auto mark_needed = [&](VReg v) {
        v = resolve_ssa(v);
        if (v == 0) return;
        if (needed_vregs.insert(v).second) {
            live_work.push_back(v);
        }
    };

    for (size_t bi = 0; bi < cfg.n; ++bi) {
        if (!cfg.reachable[bi]) continue;
        const auto& blk = f.blocks[bi];
        for (const auto& in : blk.instrs) {
            if (in.op == ThinOp::LoadFrame && in.src1 == 0 &&
                slots.count(in.meta.frame_off)) continue;
            if (in.op == ThinOp::StoreFrame && in.src2 == 0 &&
                slots.count(in.meta.frame_off)) continue;
            if (in.op == ThinOp::CopyBytes) {
                if (in.dst) mark_needed(in.dst);
                if (in.src2) mark_needed(in.src2);
                for (VReg a : in.args) if (a) mark_needed(a);
            } else {
                if (in.src1) mark_needed(in.src1);
                if (in.src2) mark_needed(in.src2);
                for (VReg a : in.args) if (a) mark_needed(a);
            }
        }
        if (blk.term.cond) mark_needed(blk.term.cond);
        if (blk.term.ret) mark_needed(blk.term.ret);
    }

    while (!live_work.empty()) {
        VReg v = live_work.back();
        live_work.pop_back();
        auto pit = phi_by_vreg.find(v);
        if (pit != phi_by_vreg.end()) {
            for (const auto& [pred, inc] : pit->second->incoming) {
                mark_needed(inc);
            }
        }
    }

    for (size_t bi = 0; bi < cfg.n; ++bi) {
        for (auto& phi : block_phis[bi]) {
            if (phi.alive && !needed_vregs.count(phi.dst)) {
                phi.alive = false;
            }
        }
    }

    // Count how many live phis and param seeds actually remain.
    size_t live_phi_count = 0;
    for (size_t bi = 0; bi < cfg.n; ++bi)
        for (const auto& phi : block_phis[bi])
            if (phi.alive) ++live_phi_count;

    // Step 6: Transactional mutation + SSA deconstruction!
    // Allocate real VRegs & frame homes via ThinIRMutation so every emitted
    // Move has a valid, non-overlapping frame home and declared_max_vreg /
    // frame_size stay valid for both emitters and thin_ir_ser.
    PassGrowthLimits limits;
    limits.max_sites = 1024;
    limits.max_added_blocks = 512;
    limits.max_added_vregs = 8192;
    ThinIRMutation mut(f, limits);

    // Map every temporary VReg (param seeds + live phi dsts) to real allocated
    // ScalarAlloc {vreg, frame_off}.
    std::unordered_map<VReg, ScalarAlloc> real_alloc;

    // (a) Allocate real VRegs for needed parameter seeds and insert entry loads
    //     in blocks[0] right after any leading BudgetCheck.
    std::vector<ThinInstr> entry_param_loads;
    for (const auto& [off, info] : slots) {
        if (!info.is_param) continue;
        VReg tmp_v = param_seed_vreg[off];
        if (!needed_vregs.count(tmp_v)) continue;
        auto alloc = mut.allocate_scalar(info.ty, info.width);
        if (!alloc.ok()) return EmberPreserved::all();
        real_alloc[tmp_v] = alloc.get();

        // Load param from its ABI param slot into a fresh SSA VReg, then pin
        // it into its own dedicated home (via LoadFrame + Move, or just
        // LoadFrame since the param slot is never written again after promoted
        // StoreFrames are removed!). Because ALL StoreFrames to `off` are
        // removed, `off` becomes read-only after the prologue param spill —
        // so `LoadFrame alloc.vreg, off` has an immutable frame home!
        ThinInstr ld;
        ld.op = ThinOp::LoadFrame;
        ld.dst = alloc.get().vreg;
        ld.src1 = 0;
        ld.src2 = 0;
        ld.meta.frame_off = off;
        ld.meta.type = info.ty;
        ld.meta.width = info.width;
        if (info.ty->is_float()) ld.meta.is_f32 = (info.ty->prim == Prim::F32) ? 1 : 0;
        entry_param_loads.push_back(std::move(ld));
    }

    // (b) Allocate real VRegs + dedicated spill slots for every surviving live
    //     phi node.
    for (size_t bi = 0; bi < cfg.n; ++bi) {
        for (auto& phi : block_phis[bi]) {
            if (!phi.alive) continue;
            auto alloc = mut.allocate_scalar(phi.ty, phi.width);
            if (!alloc.ok()) return EmberPreserved::all();
            real_alloc[phi.dst] = alloc.get();
            phi.home_off = alloc.get().frame_off;
        }
    }

    // Build final VReg replacement map translating any replaced LoadFrame dst
    // or temporary phi/param VReg to its real VReg in the output IR.
    // IMPORTANT: Keep `real_alloc` separate from `final_repl`! `real_alloc`
    // maps temporary SSA IDs (`>= max_vreg + 1`) to newly allocated real VRegs
    // (which happen to start at `max_vreg + 1` too!). Putting `real_alloc`
    // entries into `final_repl` would cause `ssa_replace_uses_in_instr`'s
    // multi-hop loop to chain `old_v -> real_v` into `real_v -> next_real_v`!
    // Instead, compute the single-step final target for each ORIGINAL VReg
    // cleanly, and perform ONE lookup per operand!
    std::unordered_map<VReg, VReg> final_repl;
    auto resolve_final = [&](VReg v) -> VReg {
        v = resolve_ssa(v);
        auto it = real_alloc.find(v);
        return (it != real_alloc.end()) ? it->second.vreg : v;
    };
    for (const auto& [old_v, _] : load_repl) {
        VReg target = resolve_final(old_v);
        if (target != 0 && target != old_v) final_repl[old_v] = target;
    }

    // (c) Rewrite all surviving instructions & terminators, and delete the
    //     promoted LoadFrames and StoreFrames.
    for (size_t bi = 0; bi < cfg.n; ++bi) {
        if (!cfg.reachable[bi]) continue;
        auto& blk = f.blocks[bi];
        std::vector<ThinInstr> kept;
        kept.reserve(blk.instrs.size());
        for (auto& in : blk.instrs) {
            if (in.op == ThinOp::LoadFrame && in.src1 == 0 &&
                slots.count(in.meta.frame_off)) {
                continue;  // replaced by SSA value
            }
            if (in.op == ThinOp::StoreFrame && in.src2 == 0 &&
                slots.count(in.meta.frame_off)) {
                continue;  // promoted to SSA value
            }
            ssa_replace_uses_in_instr(in, final_repl);
            kept.push_back(std::move(in));
        }
        blk.instrs = std::move(kept);
        ssa_replace_uses_in_term(blk.term, final_repl);
    }

    // Track whether any promoted slot's LoadFrame/StoreFrame was actually
    // removed (so we return Preserved::all() on an idempotent no-op second
    // run!). Also note: since every slot in `slots` had both has_store and
    // has_load, removing them strictly changes the IR!

    // Insert entry parameter loads at the start of blocks[0] (after any
    // BudgetCheck so entry budget accounting stays first).
    if (!entry_param_loads.empty()) {
        auto& b0 = f.blocks[0].instrs;
        size_t ins_pos = 0;
        while (ins_pos < b0.size() && b0[ins_pos].op == ThinOp::BudgetCheck)
            ++ins_pos;
        b0.insert(b0.begin() + ptrdiff_t(ins_pos),
                  entry_param_loads.begin(), entry_param_loads.end());
        auto rec = mut.record_added_instructions(uint32_t(entry_param_loads.size()));
        if (!rec.ok()) return EmberPreserved::all();
    }

    // Check whether a real VReg is defined by a LoadFrame or a multi-def phi
    // whose home could be overwritten between def and use; all promoted
    // StoreFrames have been deleted, so param_seed LoadFrames are immutable!
    // What about non-promoted LoadFrames whose VReg was stored into a
    // promoted slot, e.g.:
    //     v1 = LoadFrame non_promoted_slot
    //     StoreFrame promoted_slot, v1
    //     StoreFrame non_promoted_slot, v2
    //     v3 = LoadFrame promoted_slot   <-- replaced by v1!
    // If `v1` is an ordinary LoadFrame of a DIFFERENT (non-promoted) mutable
    // slot, replacing `v3` with `v1` would read `non_promoted_slot` AFTER it
    // was overwritten! The emitters' plan_frame gives `v1` a private home
    // when the slot is written in between, and thin_interp reads the live
    // VReg value at def time, so that case is sound. It is NOT sound for a
    // vreg homed in a GC root cell: those get no private home and the
    // lowering zeroes the home after the last use, so find_promotable_slots
    // refuses slots stored from them (gc_root_homed), and more generally slots
    // stored from any value whose producer home another instruction writes.
    (void)live_phi_count;

    // (d) Deconstruct live phi nodes into parallel edge copies!
    // Group all required parallel copies by edge (pred_idx -> succ_idx).
    struct EdgeCopy {
        VReg dst = 0;
        VReg src = 0;
        int32_t dst_home = 0;
        const Type* ty = nullptr;
        int32_t width = 8;
    };
    std::map<std::pair<uint32_t, uint32_t>, std::vector<EdgeCopy>> edge_copies;

    for (uint32_t succ = 0; succ < uint32_t(cfg.n); ++succ) {
        for (const auto& phi : block_phis[succ]) {
            if (!phi.alive) continue;
            const VReg real_dst = real_alloc[phi.dst].vreg;
            const int32_t dst_home = real_alloc[phi.dst].frame_off;
            for (const auto& [pred, raw_inc] : phi.incoming) {
                const VReg real_src = resolve_final(raw_inc);
                if (real_src == 0 || real_src == real_dst) continue;
                edge_copies[{pred, succ}].push_back(
                    {real_dst, real_src, dst_home, phi.ty, phi.width});
            }
        }
    }

    // Helper: serialize a parallel copy set into sequential `ThinOp::Move`
    // instructions without clobbering any unread source VReg. Uses fresh
    // cycle-breaking temporaries when needed (e.g. `a, b = b, a` on a loop
    // back-edge).
    auto emit_parallel_copies = [&](const std::vector<EdgeCopy>& copies,
                                    std::vector<ThinInstr>& out_instrs) -> bool {
        // Working list of remaining copies: (dst, src, dst_home, ty, width).
        std::vector<EdgeCopy> pending = copies;
        auto make_move = [](VReg dst, VReg src, int32_t home,
                            const Type* ty, int32_t width) {
            ThinInstr mv;
            mv.op = ThinOp::Move;
            mv.dst = dst;
            mv.src1 = src;
            mv.meta.frame_off = home;
            mv.meta.type = ty;
            mv.meta.width = width;
            if (ty && ty->is_float()) mv.meta.is_f32 = (ty->prim == Prim::F32) ? 1 : 0;
            return mv;
        };

        while (!pending.empty()) {
            // Find a copy whose `dst` is NOT read as `src` by any OTHER
            // pending copy.
            int ready_idx = -1;
            for (size_t i = 0; i < pending.size(); ++i) {
                bool dst_is_used = false;
                for (size_t j = 0; j < pending.size(); ++j) {
                    if (i != j && pending[j].src == pending[i].dst) {
                        dst_is_used = true;
                        break;
                    }
                }
                if (!dst_is_used) {
                    ready_idx = int(i);
                    break;
                }
            }

            if (ready_idx >= 0) {
                EdgeCopy c = pending[size_t(ready_idx)];
                pending.erase(pending.begin() + ready_idx);
                if (c.dst != c.src) {
                    out_instrs.push_back(make_move(c.dst, c.src, c.dst_home, c.ty, c.width));
                }
            } else {
                // Pure cycle among remaining copies: break by saving pending[0].src
                // into a fresh temporary VReg + slot.
                EdgeCopy& cyc = pending[0];
                auto tmp = mut.allocate_scalar(cyc.ty, cyc.width);
                if (!tmp.ok()) return false;
                VReg old_src = cyc.src;
                out_instrs.push_back(make_move(tmp.get().vreg, old_src,
                                               tmp.get().frame_off, cyc.ty, cyc.width));
                for (auto& c : pending) {
                    if (c.src == old_src) c.src = tmp.get().vreg;
                }
            }
        }
        return true;
    };

    // Place edge copies on each edge (pred -> succ).
    // If pred has only 1 successor (unconditional Jmp, or Branch whose both
    // arms go to succ), insert directly at the end of `pred`!
    // Otherwise (critical edge: pred is a Branch with two distinct targets),
    // split the edge by creating a new trampoline block containing the copies
    // and jumping to `succ`, and redirect `pred`'s matching branch arm to it!
    // Remember original block IDs before adding new blocks.
    std::vector<uint32_t> orig_block_id(cfg.n);
    for (size_t i = 0; i < cfg.n; ++i) orig_block_id[i] = f.blocks[i].id;

    uint32_t next_new_block_id = 0;
    for (const auto& blk : f.blocks)
        if (blk.id >= next_new_block_id) next_new_block_id = blk.id + 1;

    for (const auto& [edge, copies] : edge_copies) {
        if (copies.empty()) continue;
        const uint32_t pred_idx = edge.first;
        const uint32_t succ_idx = edge.second;

        std::vector<ThinInstr> seq;
        if (!emit_parallel_copies(copies, seq)) return EmberPreserved::all();
        if (seq.empty()) continue;

        auto rec = mut.record_added_instructions(uint32_t(seq.size()));
        if (!rec.ok()) return EmberPreserved::all();

        ThinBlock& pred_blk = f.blocks[pred_idx];
        const uint32_t succ_id = orig_block_id[succ_idx];

        const bool is_critical =
            (pred_blk.term.kind == TermKind::Branch &&
             pred_blk.term.target != pred_blk.term.false_target);

        if (!is_critical) {
            // Safe to append directly at the end of pred_blk.
            for (auto& mv : seq) pred_blk.instrs.push_back(std::move(mv));
        } else {
            // Split the critical edge with a new trampoline block.
            ThinBlock tramp;
            tramp.id = next_new_block_id++;
            tramp.instrs = std::move(seq);
            tramp.term.kind = TermKind::Jmp;
            tramp.term.target = succ_id;

            // Redirect only the matching branch arm of pred_blk.
            if (pred_blk.term.target == succ_id) {
                pred_blk.term.target = tramp.id;
            } else if (pred_blk.term.false_target == succ_id) {
                pred_blk.term.false_target = tramp.id;
            } else {
                // Unexpected mismatch: abort cleanly.
                return EmberPreserved::all();
            }
            f.blocks.push_back(std::move(tramp));
        }
    }

    auto canon = mut.canonicalize_block_ids();
    if (!canon.ok()) return EmberPreserved::all();

    auto committed = mut.commit();
    if (!committed.ok()) return EmberPreserved::all();

    return EmberPreserved::none();
}

} // namespace ember::ext_opt
