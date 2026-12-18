// opt_inline.cpp — Stage 2/3 N1: safe small-leaf script-function inlining pass.
//
// Pass name: "inline" (InlinePass, declared in ext_opt.hpp, registered in
// ext_opt.cpp).
//
// Design & Hot-Reload Safety Contract:
//   Inlines small, non-recursive, leaf intra-module script callees at direct
//   `ThinOp::CallScript` sites using the interprocedural hook
//   `EmberAnalysisManager::callee_resolver(int32_t slot)`.
//
//   Hot-reload safety is enforced at the resolver boundary (`codegen.cpp`
//   compile_impl_ / host-provided resolver):
//     - `@noinline` unconditionally prevents inlining (even over `constexpr`,
//       `@inline`, or static-module mode).
//     - By default (`CodeGenCtx::inline_assume_static_module == false`), only
//       `constexpr` functions and explicitly `@inline`-annotated functions are
//       exposed to the inliner, keeping single-function hot reload (`ember live`
//       / `HotReloadDomain`) sound for all other functions.
//     - Static one-shot hosts (e.g. `ember run`) may set
//       `CodeGenCtx::inline_assume_static_module = true` to also inline plain
//       small leaf functions that are not marked `@noinline`.
//
//   IR-level eligibility (defense-in-depth, enforced unconditionally here):
//     - Callee is strictly a LEAF (no CallScript / CallNative / CallIndirect /
//       CallCrossModule, no DepthCheck, no TryCatch/CatchCleanup/CatchEntry/
//       Throw, no indirect/address-taking/aggregate/float/slice/string ops).
//     - Callee slot != caller slot (no self-recursion).
//     - Callee has <= kMaxCalleeInstrs instructions, <= kMaxCalleeBlocks blocks,
//       at least one Return terminator, empty rodata, no GC root slots, no
//       struct-by-ptr return, and only scalar int/bool params + scalar int/bool
//       or void return.
//     - Call site matches callee's exact arity, scalar int/bool param types
//       (all arg_frame_offs == -1), and return type.
//
//   Transformation (via transactional ThinIRMutation):
//     1. Split the caller block immediately after `CallScript` into prefix `B`
//        and continuation `cont`.
//     2. Remove `CallScript` and its immediately preceding `DepthCheck` (if
//        present — a `DepthCheck` increments call depth and would leak without
//        the call's `emit_depth_leave()`; `ember_pass.cpp` whitelists `"inline"`
//        in `pass_may_remove_other_guards`).
//     3. Relocate the callee's frame-slot span `[min_off, max_end)` into a fresh
//        8-byte-aligned region allocated via `ThinIRMutation::allocate_frame_bytes`.
//     4. Emit `StoreFrame` instructions at the end of `B` binding each call
//        argument into its relocated callee param slot, and set `B.term` to
//        `Jmp callee_entry`.
//     5. Clone callee blocks between `B` and `cont`, remapping all callee VRegs
//        (allocated via `ThinIRMutation::allocate_vreg`), frame offsets, and
//        block targets. Keep callee `BudgetCheck`s so instruction-budget
//        accounting stays accurate.
//     6. Rewrite each callee `Return` terminator into an optional `Move` into
//        `call.dst` (reusing `call.meta.frame_off`, or a fresh 8-byte home slot
//        if `call.meta.frame_off == 0`) followed by `Jmp cont`.
//     7. Canonicalize block IDs and commit the mutation.
//
//   Output invariants:
//     - Produces standard, serializer-clean `ThinFunction` IR (no new ThinOp,
//       valid for `emit_x64`, `emit_arm64`, `run_regalloc`, `thin_interp`, and
//       `.em` serialize/deserialize + `validate_thin_function`).
//     - Respects `EmberPassManager`'s hard instruction/growth ceilings so
//       `compile_func_checked` never trips `PassStopReason::GrowthLimit`.

#include "ext_opt.hpp"

#include "../../src/thin_effects.hpp"
#include "../../src/thin_ir_mutation.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ember::ext_opt {

namespace {

constexpr size_t   kMaxCalleeInstrs     = 40;
constexpr size_t   kMaxCalleeBlocks     = 8;
constexpr uint32_t kMaxInlineSitesPerFn = 32;

bool is_inline_scalar_type(const Type* t) {
    if (!t) return false;
    if (t->is_slice || t->is_lambda || t->is_fn_handle) return false;
    if (!t->struct_name.empty()) return false;
    if (t->array_len > 0) return false;
    return t->is_int() || t->is_bool();
}

int32_t scalar_width_bytes(const Type* t) {
    if (!t) return 8;
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8:   return 1;
    case Prim::I16:  case Prim::U16:                 return 2;
    case Prim::I32:  case Prim::U32:                 return 4;
    default:                                         return 8;
    }
}

size_t total_instrs(const ThinFunction& f) {
    size_t n = 0;
    for (const auto& b : f.blocks) n += b.instrs.size();
    return n;
}

struct CalleeInfo {
    bool has_frame_off = false;
    int32_t min_off = 0;       // lowest (most negative) rbp offset used in callee
    int32_t max_end = 0;       // highest end offset (off + 8), <= 0
    uint32_t frame_region_bytes = 0;
    uint32_t total_instrs = 0;
    uint32_t return_count = 0;
    std::unordered_map<uint32_t, size_t> id_to_idx;
    std::vector<VReg> unique_vregs; // deterministic order
};

bool analyze_callee(const ThinFunction& callee, int32_t caller_slot, CalleeInfo& out) {
    out = {};
    if (callee.blocks.empty()) return false;
    if (callee.blocks[0].id != 0) return false;
    if (callee.non_serializable) return false;
    if (callee.slot < 0) return false;
    if (caller_slot >= 0 && callee.slot == caller_slot) return false; // no self-recursion
    if (callee.blocks.size() > kMaxCalleeBlocks) return false;

    // Frame / metadata gates: scalar-only, no rodata, no GC roots, no struct-by-ptr.
    if (callee.frame.frame_size < 0) return false;
    if (callee.frame.returns_struct_by_ptr) return false;
    if (callee.frame.struct_ret_ptr_offset != 0) return false;
    if (callee.frame.gc_rec_off != 0 || !callee.frame.gc_ptr_frame_offs.empty()) return false;
    if (!callee.rodata.empty()) return false;

    // Return type must be void or plain scalar int/bool.
    if (!callee.ret_type) return false;
    const bool ret_void = callee.ret_type->is_void();
    if (!ret_void && !is_inline_scalar_type(callee.ret_type)) return false;

    auto note_frame_off = [&](int32_t off) -> bool {
        if (off >= 0) return false;
        if (int64_t(off) < -int64_t(callee.frame.frame_size)) return false;
        if (int64_t(off) + 8 > 0) return false;
        if (!out.has_frame_off) {
            out.has_frame_off = true;
            out.min_off = off;
            out.max_end = off + 8;
        } else {
            if (off < out.min_off) out.min_off = off;
            if (off + 8 > out.max_end) out.max_end = off + 8;
        }
        return true;
    };

    // Parameters: scalar int/bool single-word slots only.
    for (const auto& p : callee.frame.params) {
        if (!p.ty || p.nwords != 1 || !is_inline_scalar_type(p.ty)) return false;
        if (!note_frame_off(p.off)) return false;
    }

    // Block ID table (reject duplicate IDs).
    for (size_t i = 0; i < callee.blocks.size(); ++i) {
        if (!out.id_to_idx.emplace(callee.blocks[i].id, i).second) return false;
    }

    std::unordered_set<VReg> seen_vregs;
    std::unordered_set<VReg> defined_vregs;
    std::unordered_set<VReg> used_vregs;
    auto note_vreg = [&](VReg v) {
        if (v != 0 && seen_vregs.insert(v).second) out.unique_vregs.push_back(v);
    };

    size_t instr_count = 0;
    for (const auto& blk : callee.blocks) {
        instr_count += blk.instrs.size();
        if (instr_count > kMaxCalleeInstrs) return false;

        for (const auto& in : blk.instrs) {
            if (!in.args.empty()) return false;
            if (in.meta.is_f32 != 0) return false;
            if (in.meta.type && !is_inline_scalar_type(in.meta.type)) return false;
            if (thin_result_is_register_only(in)) return false;

            // Strict leaf-scalar opcode whitelist.
            switch (in.op) {
            case ThinOp::ConstInt:
            case ThinOp::ConstBool:
                if (in.dst == 0) return false;
                break;
            case ThinOp::Move:
                if (in.dst == 0 || in.src1 == 0) return false;
                break;
            case ThinOp::LoadFrame:
                if (in.dst == 0 || in.src1 != 0 || in.src2 != 0) return false;
                if (in.meta.frame_off >= 0 || in.meta.field_off != 0) return false;
                if (!is_inline_scalar_type(in.meta.type)) return false;
                break;
            case ThinOp::StoreFrame:
                if (in.dst != 0 || in.src1 == 0 || in.src2 != 0) return false;
                if (in.meta.frame_off >= 0 || in.meta.field_off != 0) return false;
                if (!is_inline_scalar_type(in.meta.type)) return false;
                break;
            case ThinOp::LoadGlobal:
                if (in.dst == 0 || in.src1 != 0 || in.src2 != 0) return false;
                if (in.meta.base_kind != AbsFixup::GlobalsBase) return false;
                if (!is_inline_scalar_type(in.meta.type)) return false;
                break;
            case ThinOp::StoreGlobal:
                if (in.dst != 0 || in.src1 == 0 || in.src2 != 0) return false;
                if (in.meta.base_kind != AbsFixup::GlobalsBase) return false;
                if (in.meta.frame_off != 0) return false;
                if (!is_inline_scalar_type(in.meta.type)) return false;
                break;
            case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul:
            case ThinOp::Div: case ThinOp::Mod:
            case ThinOp::And: case ThinOp::Or:  case ThinOp::Xor:
            case ThinOp::Shl: case ThinOp::Shr:
            case ThinOp::Cmp: case ThinOp::LAnd: case ThinOp::LOr:
                // src2 == 0 is legal in ThinIR: immediate RHS lives in imm.i.
                if (in.dst == 0 || in.src1 == 0) return false;
                break;
            case ThinOp::Neg: case ThinOp::Not: case ThinOp::BitNot:
                if (in.dst == 0 || in.src1 == 0) return false;
                break;
            case ThinOp::Cast:
                if (in.dst == 0 || in.src1 == 0) return false;
                if (!is_inline_scalar_type(in.meta.type)) return false;
                break;
            case ThinOp::DivOverflowCheck:
            case ThinOp::IntOverflowCheck:
                // src2 == 0 is legal when the divisor is an immediate.
                if (in.src1 == 0) return false;
                break;
            case ThinOp::BudgetCheck:
                break;
            default:
                // Reject calls (non-leaf), floats, slices, aggregates,
                // address-taking ops, guards, try/catch/throw, etc.
                return false;
            }

            if (in.meta.frame_off != 0) {
                if (!note_frame_off(in.meta.frame_off)) return false;
            }

            if (in.src1 != 0) { note_vreg(in.src1); used_vregs.insert(in.src1); }
            if (in.src2 != 0) { note_vreg(in.src2); used_vregs.insert(in.src2); }
            if (in.dst != 0)  { note_vreg(in.dst);  defined_vregs.insert(in.dst); }
        }

        switch (blk.term.kind) {
        case TermKind::Jmp:
            if (!out.id_to_idx.count(blk.term.target)) return false;
            break;
        case TermKind::Branch:
            if (blk.term.cond == 0) return false;
            if (!out.id_to_idx.count(blk.term.target)) return false;
            if (!out.id_to_idx.count(blk.term.false_target)) return false;
            note_vreg(blk.term.cond);
            used_vregs.insert(blk.term.cond);
            break;
        case TermKind::Return:
            ++out.return_count;
            if (ret_void) {
                if (blk.term.ret != 0) return false;
            } else {
                if (blk.term.ret == 0) return false;
                note_vreg(blk.term.ret);
                used_vregs.insert(blk.term.ret);
            }
            break;
        case TermKind::Trap:
            break;
        case TermKind::None:
        default:
            return false;
        }
    }

    if (out.return_count == 0) return false;

    // Every VReg used inside the callee must be defined inside the callee.
    for (VReg v : used_vregs) {
        if (!defined_vregs.count(v)) return false;
    }

    out.total_instrs = static_cast<uint32_t>(instr_count);
    if (out.has_frame_off) {
        const int64_t span = int64_t(out.max_end) - int64_t(out.min_off);
        if (span <= 0 || span > int64_t(64 * 1024)) return false;
        out.frame_region_bytes = static_cast<uint32_t>(span);
    }
    return true;
}

bool call_site_eligible(const ThinInstr& call, const ThinFunction& callee) {
    if (call.op != ThinOp::CallScript) return false;
    if (call.meta.slot < 0 || call.meta.slot != callee.slot) return false;

    const size_t nparams = callee.frame.params.size();
    if (call.args.size() != nparams) return false;
    if (call.arg_frame_offs.size() != nparams) return false;
    if (call.arg_types.size() != nparams) return false;

    for (size_t i = 0; i < nparams; ++i) {
        if (call.args[i] == 0) return false;
        if (call.arg_frame_offs[i] != -1) return false;
        const Type* at = call.arg_types[i];
        const Type* pt = callee.frame.params[i].ty;
        if (!is_inline_scalar_type(at) || !is_inline_scalar_type(pt)) return false;
        if (!at->same(*pt)) return false;
    }

    if (callee.ret_type->is_void()) {
        if (call.dst != 0) return false;
        if (call.ret_type && !call.ret_type->is_void()) return false;
    } else {
        if (!call.ret_type || !is_inline_scalar_type(call.ret_type)) return false;
        if (!call.ret_type->same(*callee.ret_type)) return false;
    }
    return true;
}

// Count how many instructions in `f` define VReg `v`.
size_t count_vreg_defs(const ThinFunction& f, VReg v) {
    size_t n = 0;
    for (const auto& blk : f.blocks)
        for (const auto& in : blk.instrs)
            if (in.op != ThinOp::CopyBytes && in.dst == v) ++n;
    return n;
}

} // namespace

EmberPreserved InlinePass::run(ThinFunction& f, EmberAnalysisManager& am) {
    if (!am.callee_resolver || f.blocks.empty()) {
        return EmberPreserved::all();
    }

    // Quick scan: if the caller has no CallScript instructions, exit fast
    // without taking a ThinIRMutation snapshot.
    bool has_call_script = false;
    for (const auto& blk : f.blocks) {
        for (const auto& in : blk.instrs) {
            if (in.op == ThinOp::CallScript) { has_call_script = true; break; }
        }
        if (has_call_script) break;
    }
    if (!has_call_script) return EmberPreserved::all();

    const size_t initial_instrs = total_instrs(f);
    const size_t hard_growth_cap = std::min<size_t>(
        EmberPassManager::hard_max_ir_instructions,
        std::max<size_t>(initial_instrs,
                         initial_instrs * EmberPassManager::hard_max_ir_growth_factor));

    PassGrowthLimits limits;
    limits.max_sites = kMaxInlineSitesPerFn;
    limits.max_added_instructions = 2048;
    limits.max_added_blocks = 256;
    limits.max_added_vregs = 4096;
    limits.max_added_frame_bytes = 32 * 1024;
    limits.growth_numerator = static_cast<uint32_t>(EmberPassManager::hard_max_ir_growth_factor);
    limits.growth_denominator = 1;

    ThinIRMutation mut(f, limits);

    // Cache per-slot callee eligibility analysis within this pass run.
    struct CachedCallee {
        const ThinFunction* fn = nullptr;
        bool eligible = false;
        CalleeInfo info;
    };
    std::unordered_map<int32_t, CachedCallee> callee_cache;
    auto resolve_callee = [&](int32_t slot) -> const CachedCallee& {
        auto it = callee_cache.find(slot);
        if (it != callee_cache.end()) return it->second;
        CachedCallee cc;
        cc.fn = am.callee_resolver(slot);
        if (cc.fn) {
            cc.eligible = analyze_callee(*cc.fn, f.slot, cc.info);
        }
        return callee_cache.emplace(slot, std::move(cc)).first->second;
    };

    std::vector<std::shared_ptr<Type>> extra_owned_types;
    uint32_t inlined_count = 0;

    for (size_t bi = 0; bi < f.blocks.size() && inlined_count < kMaxInlineSitesPerFn; ++bi) {
        for (size_t ii = 0; ii < f.blocks[bi].instrs.size(); ++ii) {
            const ThinInstr& cand = f.blocks[bi].instrs[ii];
            if (cand.op != ThinOp::CallScript) continue;
            if (cand.meta.slot < 0) continue;

            const CachedCallee& cc = resolve_callee(cand.meta.slot);
            if (!cc.eligible || !cc.fn) continue;
            const ThinFunction& callee = *cc.fn;
            const CalleeInfo& info = cc.info;

            if (!call_site_eligible(cand, callee)) continue;

            const bool ret_void = callee.ret_type->is_void();
            const bool need_ret_move = (!ret_void && cand.dst != 0);
            const bool need_result_home = (need_ret_move && cand.meta.frame_off == 0);
            // If call.dst has no frame home yet (hand-built IR) and is defined
            // elsewhere, skip conservatively rather than inventing a mismatched
            // home for another definition.
            if (need_result_home && count_vreg_defs(f, cand.dst) != 1) continue;

            const bool has_preceding_depth =
                (ii > 0 && f.blocks[bi].instrs[ii - 1].op == ThinOp::DepthCheck);

            const uint32_t param_stores = static_cast<uint32_t>(callee.frame.params.size());
            const uint32_t ret_moves = need_ret_move ? info.return_count : 0u;
            const uint32_t added_instrs = info.total_instrs + param_stores + ret_moves;
            const uint32_t removed_instrs = 1u + (has_preceding_depth ? 1u : 0u);
            const uint32_t added_blocks = 1u + static_cast<uint32_t>(callee.blocks.size());
            const uint32_t vregs_needed = static_cast<uint32_t>(info.unique_vregs.size());

            // Stay strictly inside EmberPassManager's hard growth ceiling so
            // checked compiles never trip PassStopReason::GrowthLimit.
            const size_t cur_instrs = total_instrs(f);
            if (cur_instrs + added_instrs > hard_growth_cap + removed_instrs) continue;

            // Include split_block's private-home frame cost + alignment slack
            // in the preflight frame budget check so we never fail mid-site.
            const int64_t split_home_cost = thin_split_private_home_cost(f, bi, ii + 1);
            const uint64_t frame_preflight64 =
                uint64_t(info.frame_region_bytes) +
                (need_result_home ? 8ull : 0ull) +
                (split_home_cost > 0 ? uint64_t(split_home_cost) : 0ull) +
                16ull;
            if (frame_preflight64 > uint64_t(std::numeric_limits<uint32_t>::max())) continue;
            const uint32_t frame_preflight = static_cast<uint32_t>(frame_preflight64);

            // Preflight all soft/hard resource limits before mutating anything.
            if (!mut.reserve_site(vregs_needed, frame_preflight,
                                  added_instrs, added_blocks)) {
                continue;
            }

            // 1. Split caller block right after CallScript:
            //    f.blocks[bi]     = prefix ending in [DepthCheck?], CallScript
            //    f.blocks[bi + 1] = continuation block `cont`
            //    If split_point_illegal rejects the split, nothing was staged.
            const uint32_t caller_blk_id = f.blocks[bi].id;
            auto split_res = mut.split_block(caller_blk_id, ii + 1);
            if (!split_res) continue;
            const uint32_t cont_id = split_res.get();

            // 2. Allocate relocated frame region for callee's slots (if any)
            //    and optional home for call.dst (if hand-built IR had 0).
            int32_t reloc_base = 0;
            if (info.frame_region_bytes > 0) {
                auto fb_res = mut.allocate_frame_bytes(info.frame_region_bytes, 8);
                if (!fb_res) {
                    // Unexpected post-split failure: abort cleanly and let
                    // ~ThinIRMutation roll back to the pre-pass snapshot.
                    return EmberPreserved::all();
                }
                reloc_base = fb_res.get();
            }

            // Copy the CallScript instruction before popping it.
            ThinInstr call = f.blocks[bi].instrs.back();
            int32_t result_home_off = call.meta.frame_off;
            if (need_result_home) {
                auto rh_res = mut.allocate_frame_bytes(8, 8);
                if (!rh_res) return EmberPreserved::all();
                result_home_off = rh_res.get();
            }

            // 3. Allocate fresh VRegs for every distinct VReg in the callee.
            std::unordered_map<VReg, VReg> vreg_map;
            vreg_map.reserve(info.unique_vregs.size());
            for (VReg old_v : info.unique_vregs) {
                auto vr = mut.allocate_vreg();
                if (!vr) return EmberPreserved::all();
                vreg_map.emplace(old_v, vr.get());
            }

            if (!mut.record_added_blocks(static_cast<uint32_t>(callee.blocks.size()))) {
                return EmberPreserved::all();
            }
            if (!mut.record_added_instructions(added_instrs)) {
                return EmberPreserved::all();
            }

            auto remap_vreg = [&](VReg v) -> VReg {
                if (v == 0) return 0;
                auto it = vreg_map.find(v);
                return it != vreg_map.end() ? it->second : v;
            };
            auto relocate_off = [&](int32_t old_off) -> int32_t {
                return reloc_base + (old_off - info.min_off);
            };

            // 4. Remove CallScript (and its immediately preceding DepthCheck)
            //    from f.blocks[bi], and append param-binding StoreFrames.
            f.blocks[bi].instrs.pop_back();
            if (has_preceding_depth &&
                !f.blocks[bi].instrs.empty() &&
                f.blocks[bi].instrs.back().op == ThinOp::DepthCheck) {
                f.blocks[bi].instrs.pop_back();
            }
            for (size_t pi = 0; pi < callee.frame.params.size(); ++pi) {
                const auto& p = callee.frame.params[pi];
                ThinInstr st;
                st.op = ThinOp::StoreFrame;
                st.dst = 0;
                st.src1 = call.args[pi];
                st.src2 = 0;
                st.meta.frame_off = relocate_off(p.off);
                st.meta.type = p.ty;
                st.meta.width = scalar_width_bytes(p.ty);
                st.meta.field_off = 0;
                st.loc = call.loc;
                f.blocks[bi].instrs.push_back(std::move(st));
            }

            // 5. Mint temporary block IDs for the cloned callee blocks and
            //    point f.blocks[bi] to the cloned callee entry block.
            uint32_t next_blk_id = 0;
            for (const auto& b : f.blocks)
                if (b.id >= next_blk_id) next_blk_id = b.id + 1;

            const size_t num_callee_blks = callee.blocks.size();
            std::vector<uint32_t> callee_blk_ids(num_callee_blks);
            for (size_t k = 0; k < num_callee_blks; ++k)
                callee_blk_ids[k] = next_blk_id + static_cast<uint32_t>(k);

            f.blocks[bi].term = {};
            f.blocks[bi].term.kind = TermKind::Jmp;
            f.blocks[bi].term.target = callee_blk_ids[0];

            // 6. Clone callee blocks, remapping VRegs, frame offsets, and
            //    terminators (converting Return into Move + Jmp cont_id).
            std::vector<ThinBlock> cloned;
            cloned.reserve(num_callee_blks);
            for (size_t k = 0; k < num_callee_blks; ++k) {
                ThinBlock cb = callee.blocks[k];
                cb.id = callee_blk_ids[k];

                for (ThinInstr& in : cb.instrs) {
                    in.dst  = remap_vreg(in.dst);
                    in.src1 = remap_vreg(in.src1);
                    in.src2 = remap_vreg(in.src2);
                    if (in.meta.frame_off != 0) {
                        in.meta.frame_off = relocate_off(in.meta.frame_off);
                    }
                }

                switch (cb.term.kind) {
                case TermKind::Jmp:
                    cb.term.target = callee_blk_ids[info.id_to_idx.at(cb.term.target)];
                    break;
                case TermKind::Branch:
                    cb.term.cond = remap_vreg(cb.term.cond);
                    cb.term.target = callee_blk_ids[info.id_to_idx.at(cb.term.target)];
                    cb.term.false_target = callee_blk_ids[info.id_to_idx.at(cb.term.false_target)];
                    break;
                case TermKind::Return:
                    if (need_ret_move) {
                        ThinInstr mv;
                        mv.op = ThinOp::Move;
                        mv.dst = call.dst;
                        mv.src1 = remap_vreg(cb.term.ret);
                        mv.src2 = 0;
                        mv.meta.frame_off = result_home_off;
                        mv.meta.type = call.ret_type;
                        mv.meta.width = scalar_width_bytes(call.ret_type);
                        mv.loc = call.loc;
                        cb.instrs.push_back(std::move(mv));
                    }
                    cb.term = {};
                    cb.term.kind = TermKind::Jmp;
                    cb.term.target = cont_id;
                    break;
                case TermKind::Trap:
                case TermKind::None:
                    break;
                }
                cloned.push_back(std::move(cb));
            }

            // Preserve ownership of any deserialized callee Type objects.
            for (const auto& sp : callee.owned_types) {
                extra_owned_types.push_back(sp);
            }

            // Insert cloned callee blocks between f.blocks[bi] and cont
            // (f.blocks[bi + 1]). Topological order is preserved so simplifycfg
            // and downstream passes see B -> callee[0..M-1] -> cont.
            f.blocks.insert(
                f.blocks.begin() + static_cast<ptrdiff_t>(bi + 1),
                std::make_move_iterator(cloned.begin()),
                std::make_move_iterator(cloned.end()));

            ++inlined_count;
            // Skip over the newly inserted leaf callee blocks so the outer loop
            // advances directly to `cont` (at bi + num_callee_blks + 1).
            bi += num_callee_blks;
            break; // f.blocks[bi] has no remaining CallScripts after the split
        }
    }

    if (inlined_count == 0) {
        return EmberPreserved::all();
    }

    if (!mut.canonicalize_block_ids()) {
        return EmberPreserved::all();
    }
    if (!mut.commit()) {
        return EmberPreserved::all();
    }

    for (auto& sp : extra_owned_types) {
        f.owned_types.push_back(std::move(sp));
    }
    return EmberPreserved::none();
}

} // namespace ember::ext_opt
