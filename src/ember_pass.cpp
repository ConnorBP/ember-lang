// ember_pass.cpp — Stage C: the pass manager run() + checked execution.
// See ember_pass.hpp for the design.

#include "ember_pass.hpp"
#include "thin_effects.hpp"  // thin_defines_pair, thin_result_is_register_only
#include "thin_ir_ser.hpp"   // verify_thin_function_for_codegen (Red 5)
#include "safety.hpp"

#include <algorithm>
#include <cstdio>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ember {

// Local helper: total instruction count across all blocks, saturating at
// SIZE_MAX on overflow (so a pathological function cannot wrap the growth
// check).
static std::size_t instruction_count(const ThinFunction& fn) {
    std::size_t total = 0;
    for (const auto& block : fn.blocks) {
        if (block.instrs.size() > std::numeric_limits<std::size_t>::max() - total)
            return std::numeric_limits<std::size_t>::max();
        total += block.instrs.size();
    }
    return total;
}

EmberPreserved EmberPassManager::run(ThinFunction& f, EmberAnalysisManager& am) {
    EmberPreserved overall = EmberPreserved::all();
    // Red 5: enforce the HARD growth ceilings in the ordinary one-shot run as
    // well as fixed-point execution. The ordinary run cannot report a
    // structured stop reason (it returns EmberPreserved), so on a ceiling
    // exceed it simply stops running further passes — no library-only stderr
    // (the host that needs the reason uses run_checked). The absolute cap and
    // the 10x-relative cap are both enforced, mirroring run_to_fixpoint.
    const std::size_t initial_size = instruction_count(f);
    const std::size_t growth_limit =
        initial_size > hard_max_ir_instructions / hard_max_ir_growth_factor
            ? hard_max_ir_instructions
            : initial_size * hard_max_ir_growth_factor;
    const std::size_t size_limit = std::min(
        hard_max_ir_instructions,
        std::max<std::size_t>(initial_size, growth_limit));
    for (auto& p : passes_) {
        safety::check_memory_limit();
        if (instruction_count(f) > size_limit) break;  // hard ceiling: stop
        const char* nm = p->name();
        // Required passes bypass the skip gate; optional passes consult
        // instrumentation (a before_pass callback returning false skips).
        bool should_run = p->is_required() ||
                          instrumentation.run_before_pass(nm, f);
        if (!should_run) continue;
        EmberPreserved preserved = p->run(f, am);
        if (!preserved.all_preserved()) f.invalidate_interp_side();   // an edit in place: the interpreter's tables of an earlier run are not this function's any more
        instrumentation.run_after_pass(nm, f, preserved);
        overall.intersect(preserved);
        // Re-check after the pass: a pass that blew up the IR stops the run.
        if (instruction_count(f) > size_limit) break;
    }
    return overall;
}

EmberPreserved EmberPassManager::run_to_fixpoint(ThinFunction& f,
                                                 EmberAnalysisManager& am,
                                                 unsigned max_rounds) {
    const std::size_t initial_size = instruction_count(f);
    const std::size_t growth_limit =
        initial_size > hard_max_ir_instructions / hard_max_ir_growth_factor
            ? hard_max_ir_instructions
            : initial_size * hard_max_ir_growth_factor;
    // Enforce whichever ceiling is reached first: the absolute cap or 10x
    // growth relative to the function that entered the fixed-point pipeline.
    const std::size_t size_limit = std::min(
        hard_max_ir_instructions,
        std::max<std::size_t>(initial_size, growth_limit));
    const unsigned round_limit = std::min(max_rounds, hard_max_fixpoint_rounds);

    EmberPreserved overall = EmberPreserved::all();
    for (unsigned round = 0; round < round_limit; ++round) {
        safety::check_memory_limit();
        if (instruction_count(f) > size_limit) break;  // no stderr: just stop

        EmberPreserved round_result = run(f, am);
        overall.intersect(round_result);
        if (instruction_count(f) > size_limit) break;  // no stderr: just stop
        // If every pass in this round preserved everything, the pipeline has
        // converged — no pass changed anything.
        if (round_result.all_preserved()) break;
    }
    return overall;
}

// ─── Red 5: checked execution ───

namespace {

// ─── Semantic regression checks (checked execution) ───
//
// verify_thin_function_for_codegen is STRUCTURAL (block/slot/offset ranges,
// VReg upper bounds; VReg 0 passes). A pass can emit structurally valid IR
// that the emitters silently miscompile. The checks below catch the classes
// the pass audit found, and are applied as a REGRESSION test: a pass fails
// checked execution only when its output has MORE violations of a kind than
// its input had (so a pre-existing lowerer quirk is never blamed on a pass).
//
//   missing_operand  an op that reads src1 (Move, unary, Cast, Cmp, int/float
//                    binop, CallIndirect's handle) has src1 == 0, or a Branch
//                    has cond == 0. The native emitters fail closed on a
//                    VReg-0 operand (fail_unhomed), but the ThinIR / WASM
//                    interpreter reads VReg 0 as 0: a zeroed CallIndirect
//                    handle there dispatches slot 0, past the guard that
//                    checked the real handle.
//   undefined_use    a used VReg has no definition anywhere in the function.
//   homeless_escape  a register-only VReg (IndexAddr / MakeSlice result,
//                    FieldAddr or pair result with no frame home) is used
//                    before any definition in the using block while some
//                    block's LAST definition of it is register-only, i.e. it
//                    can reach the use from another block through a clobbered
//                    scratch register (an obf split between an address and
//                    its consumer).
//   bad_catch_slot   a TryCatch.meta.slot does not name a block whose first
//                    instruction is CatchEntry, or a Jmp/Branch targets a
//                    CatchEntry block (a throw would land in arbitrary code).
//   guard_removed    the number of BoundsCheck / DepthCheck / BudgetCheck /
//                    DivOverflowCheck / IntOverflowCheck / CallTargetGuard dropped. Only
//                    bounds-elim (re-proves each removed BoundsCheck) and
//                    simplifycfg (deletes unreachable blocks) may remove
//                    guards.
//   guard_mismatch   a CallTargetGuard that a CallIndirect follows in its
//                    block (before the next guard) validates a VReg that NO
//                    CallIndirect of the function calls through (a rename
//                    that reached only one of the two operands: the guard
//                    would check a value that is never called). Not "the
//                    next CallIndirect": the guard precedes its call's
//                    arguments, so lambda calls in an argument come first
//                    and the call itself is in a later block when an
//                    argument has control flow (R2-1). Both handles are
//                    compared through their single-definition Move roots
//                    (R3-1): forward turns the call's handle reload into
//                    `Move vC = vH` and block-local copyprop renames only
//                    the guard (same block) to vH, which is the same value.
//   unguarded_calls  CallIndirects whose handle's copy root matches NO
//                    CallTargetGuard's copy root (src1 == 0 counts: no guard
//                    validates it). guard_mismatch alone is function-wide on
//                    the call side, so once cse / gvn give a nested
//                    `f(f(x))`'s two guards one VReg, a pass retargeting ONE
//                    of the two calls to an unvalidated value (a script i64
//                    parameter) was masked by the other call and accepted
//                    (RV-passes-7). Lambda calls are unguarded before and
//                    after a pass, so the count does not move for them (no
//                    pass duplicates a CallIndirect: unroll refuses calls).
//
// The frame-cap check (published frame_size above THIN_MAX_FRAME_BYTES while
// the input was not) is applied alongside these (RC25).
struct SemanticCounts {
    std::size_t missing_operand = 0;
    std::size_t undefined_use = 0;
    std::size_t homeless_escape = 0;
    std::size_t bad_catch_slot = 0;
    std::size_t bounds_checks = 0;
    std::size_t other_guards = 0;
    std::size_t guard_mismatch = 0;
    std::size_t unguarded_calls = 0;
};

// The register-only and pair rules are the shared ones in thin_effects.cpp
// (the same rule ThinIRMutation::split_block enforces).
bool sem_produces_pair(const ThinInstr& in) { return thin_defines_pair(in); }
bool sem_producer_is_homeless(const ThinInstr& in) { return thin_result_is_register_only(in); }

bool sem_requires_src1(ThinOp op) {
    switch (op) {
    case ThinOp::Move:
    case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul:
    case ThinOp::Div: case ThinOp::Mod:
    case ThinOp::And: case ThinOp::Or: case ThinOp::Xor:
    case ThinOp::Shl: case ThinOp::Shr:
    case ThinOp::Neg: case ThinOp::Not: case ThinOp::BitNot:
    case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul:
    case ThinOp::FDiv: case ThinOp::FMod:
    case ThinOp::Cmp: case ThinOp::Cast:
    // A CallIndirect's handle (fn handle or lambda slot word) is src1; the
    // lowering never emits it as VReg 0. The native emitters refuse a VReg-0
    // handle, but the interpreter would read it as 0 and dispatch slot 0
    // (round-3b review).
    case ThinOp::CallIndirect:
        return true;
    default:
        return false;
    }
}

template <typename Fn>
void sem_for_each_use(const ThinInstr& in, Fn&& fn) {
    if (const VReg s1 = thin_src1_use(in)) fn(s1);
    if (in.src2) fn(in.src2);
    for (VReg a : in.args) if (a) fn(a);
    if (in.op == ThinOp::CopyBytes && in.dst) fn(in.dst);  // dest-pointer use
}

SemanticCounts semantic_counts(const ThinFunction& f) {
    SemanticCounts c;
    std::unordered_set<VReg> defined;
    // VRegs whose value can LEAVE some block register-only: the LAST
    // definition of the VReg in that block is register-only. A VReg that a
    // register-only producer defines and a later homed instruction of the
    // same block redefines leaves the block homed (the lowering defines a
    // MakeSlice's implicit len word dst+1 and immediately redefines it with a
    // homed ConstInt; a GVN reuse of that ConstInt in a dominated block is
    // sound and must not count as an escape — PASSES R4 / F22).
    std::unordered_set<VReg> homeless;
    std::unordered_set<VReg> pair_base;
    // Guard pairing (R2-1 / R3-1): the copy root of every VReg some
    // CallIndirect calls through. A VReg's copy root follows `v = Move u`
    // while v has exactly ONE definition in the function (pair upper halves
    // count as definitions) and that definition is the Move, so v only ever
    // holds a copy of its root. Like the raw-name rule this is a rename
    // detector, not a dataflow proof (it does not show the root is not
    // redefined between guard and call); comparing roots accepts everything
    // name equality accepted, plus renames through such copies. forward
    // rewrites a guarded call's handle reload into `Move vC = vH` and
    // copyprop (block-local) renames the guard in that block to vH while the
    // call, in a later block after an argument with control flow, keeps vC;
    // comparing raw names rejected that value-correct output under
    // forward,copyprop and every built-in profile. Bounded at 64 steps (a
    // Move cycle has no defined value and just stops somewhere, failing
    // closed).
    std::unordered_map<VReg, std::size_t> def_count;
    std::unordered_map<VReg, VReg> move_src;
    std::vector<VReg> raw_called;
    std::vector<VReg> raw_guarded;
    std::unordered_set<VReg> called_handles;
    std::unordered_set<VReg> guarded_handles;
    std::unordered_map<uint32_t, std::size_t> id_to_index;
    for (std::size_t i = 0; i < f.blocks.size(); ++i) id_to_index[f.blocks[i].id] = i;
    for (const auto& blk : f.blocks) {
        std::unordered_map<VReg, bool> last_def_homeless;
        for (const auto& in : blk.instrs) {
            // RV-passes-7: every CallIndirect, src1 == 0 included (an operand
            // a pass zeroed is validated by no guard).
            if (in.op == ThinOp::CallIndirect) raw_called.push_back(in.src1);
            if (in.op == ThinOp::CallTargetGuard) raw_guarded.push_back(in.src1);
            if (in.dst == 0 || in.op == ThinOp::CopyBytes) continue;
            const bool pair = sem_produces_pair(in);
            const bool reg_only = sem_producer_is_homeless(in);
            defined.insert(in.dst);
            ++def_count[in.dst];
            if (in.op == ThinOp::Move && in.src1 != 0) move_src[in.dst] = in.src1;
            last_def_homeless[in.dst] = reg_only;
            if (pair) {
                defined.insert(in.dst + 1);
                ++def_count[in.dst + 1];
                pair_base.insert(in.dst);
                last_def_homeless[in.dst + 1] = reg_only;
            }
        }
        for (const auto& [v, reg_only] : last_def_homeless)
            if (reg_only) homeless.insert(v);
    }
    auto copy_root = [&](VReg v) {
        for (int step = 0; step < 64; ++step) {
            auto ms = move_src.find(v);
            if (ms == move_src.end()) break;
            auto dc = def_count.find(v);
            if (dc == def_count.end() || dc->second != 1) break;
            v = ms->second;
        }
        return v;
    };
    for (VReg v : raw_called) if (v != 0) called_handles.insert(copy_root(v));
    // RV-passes-7: a CallIndirect is guarded when SOME CallTargetGuard of the
    // function validates its handle's copy root (the same rename detector
    // guard_mismatch uses, from the call's side). Counted, not set-compared:
    // a value-correct rename (cse / gvn / forward + copyprop) moves a lambda
    // call's handle without changing how many calls are unguarded.
    for (VReg v : raw_guarded) if (v != 0) guarded_handles.insert(copy_root(v));
    for (VReg v : raw_called)
        if (v == 0 || !guarded_handles.count(copy_root(v))) ++c.unguarded_calls;
    auto is_catch_block = [&](uint32_t id) -> bool {
        auto it = id_to_index.find(id);
        if (it == id_to_index.end()) return false;
        const auto& instrs = f.blocks[it->second].instrs;
        return !instrs.empty() && instrs.front().op == ThinOp::CatchEntry;
    };
    for (const auto& blk : f.blocks) {
        std::unordered_set<VReg> local_defs;
        auto use = [&](VReg v) {
            if (!defined.count(v)) ++c.undefined_use;
            auto escapes = [&](VReg w) {
                return homeless.count(w) && !local_defs.count(w);
            };
            if (escapes(v) || (pair_base.count(v) && escapes(v + 1)))
                ++c.homeless_escape;
        };
        for (std::size_t ii = 0; ii < blk.instrs.size(); ++ii) {
            const ThinInstr& in = blk.instrs[ii];
            if (sem_requires_src1(in.op) && in.src1 == 0) ++c.missing_operand;
            if (in.op == ThinOp::CallTargetGuard) {
                // R2-1: the lowering emits a fn-handle call's guard BEFORE its
                // arguments, so the CallIndirects that follow the guard in
                // its block can be lambda calls (unguarded CallIndirects
                // through the lambda's slot word, an ordinary i64 LoadFrame
                // that no IR marker distinguishes) inside an argument, and
                // the guarded call itself is in a later block whenever an
                // argument has control flow; simplifycfg merging a folded
                // `true && lam(..)` block into the guard's block used to
                // make that lambda call the guard's "next CallIndirect" and
                // reject a value-correct pass. So: a guard that is followed
                // by a CallIndirect in its block (before the next guard) is
                // mismatched only when NO CallIndirect anywhere in the
                // function calls the VReg it validates. A guard with no
                // CallIndirect after it in its block is not judged (as
                // before: its call may sit in a block a pass legitimately
                // deletes as unreachable). This only ever flags a subset of
                // what the old next-CallIndirect rule flagged. Guard and
                // call handles are compared by copy root (R3-1, above), so
                // a guard on vH pairs with a call on `vC = Move vH`.
                bool saw_call = false;
                for (std::size_t jj = ii + 1; jj < blk.instrs.size(); ++jj) {
                    const ThinOp nop = blk.instrs[jj].op;
                    if (nop == ThinOp::CallTargetGuard) break;
                    if (nop == ThinOp::CallIndirect) { saw_call = true; break; }
                }
                if (saw_call && !called_handles.count(copy_root(in.src1))) ++c.guard_mismatch;
            }
            sem_for_each_use(in, use);
            switch (in.op) {
            case ThinOp::BoundsCheck: ++c.bounds_checks; break;
            case ThinOp::DepthCheck: case ThinOp::BudgetCheck:
            case ThinOp::DivOverflowCheck: case ThinOp::IntOverflowCheck:
            case ThinOp::CallTargetGuard:
                ++c.other_guards; break;
            case ThinOp::TryCatch:
                if (in.meta.slot < 0 || !is_catch_block(uint32_t(in.meta.slot)))
                    ++c.bad_catch_slot;
                break;
            default: break;
            }
            if (in.dst != 0 && in.op != ThinOp::CopyBytes) {
                local_defs.insert(in.dst);
                if (sem_produces_pair(in)) local_defs.insert(in.dst + 1);
            }
        }
        const ThinTerm& t = blk.term;
        if (t.kind == TermKind::Branch) {
            if (t.cond == 0) ++c.missing_operand;
            else use(t.cond);
            if (is_catch_block(t.target)) ++c.bad_catch_slot;
            if (is_catch_block(t.false_target)) ++c.bad_catch_slot;
        } else if (t.kind == TermKind::Jmp) {
            if (is_catch_block(t.target)) ++c.bad_catch_slot;
        }
        if (t.ret) use(t.ret);
    }
    return c;
}

bool pass_may_remove_bounds_checks(const char* name) {
    const std::string n = name ? name : "";
    return n == "bounds-elim" || n == "simplifycfg";
}
bool pass_may_remove_other_guards(const char* name) {
    const std::string n = name ? name : "";
    return n == "simplifycfg" || n == "tco" || n == "inline";
}

// Returns true (and a diagnostic) when `after` regressed relative to `before`.
bool semantic_regression(const ThinFunction& before, const ThinFunction& after,
                         const char* pass_name, std::string* why) {
    const SemanticCounts b = semantic_counts(before);
    const SemanticCounts a = semantic_counts(after);
    auto fail = [&](const char* what, std::size_t was, std::size_t now) {
        if (why) *why = std::string("semantic check: ") + what + " (" +
                        std::to_string(was) + " -> " + std::to_string(now) + ")";
        return true;
    };
    if (a.missing_operand > b.missing_operand)
        return fail("an instruction lost a required operand (VReg 0)",
                    b.missing_operand, a.missing_operand);
    if (a.undefined_use > b.undefined_use)
        return fail("a used VReg has no definition", b.undefined_use, a.undefined_use);
    if (a.homeless_escape > b.homeless_escape)
        return fail("a register-only VReg is used outside its defining block",
                    b.homeless_escape, a.homeless_escape);
    if (a.bad_catch_slot > b.bad_catch_slot)
        return fail("a TryCatch slot / CatchEntry landing block is mis-targeted",
                    b.bad_catch_slot, a.bad_catch_slot);
    if (a.bounds_checks < b.bounds_checks && !pass_may_remove_bounds_checks(pass_name))
        return fail("BoundsCheck guards were removed", b.bounds_checks, a.bounds_checks);
    if (a.other_guards < b.other_guards && !pass_may_remove_other_guards(pass_name))
        return fail("safety guards were removed", b.other_guards, a.other_guards);
    if (a.guard_mismatch > b.guard_mismatch)
        return fail("a CallTargetGuard no longer validates the handle its CallIndirect calls",
                    b.guard_mismatch, a.guard_mismatch);
    if (a.unguarded_calls > b.unguarded_calls)
        return fail("a CallIndirect lost its CallTargetGuard (its handle is validated by no guard)",
                    b.unguarded_calls, a.unguarded_calls);
    // RC25: a pass must not publish a frame above THIN_MAX_FRAME_BYTES (the
    // final-frame cap every emitter enforces and the script-thread /
    // coroutine depth budgets are sized from).
    if (after.frame.frame_size > before.frame.frame_size &&
        int64_t(after.frame.frame_size) > THIN_MAX_FRAME_BYTES)
        return fail("the frame grew above THIN_MAX_FRAME_BYTES",
                    std::size_t(std::max<int32_t>(before.frame.frame_size, 0)),
                    std::size_t(std::max<int32_t>(after.frame.frame_size, 0)));
    return false;
}

} // namespace

void EmberPassManager::resolve_ceilings_(const CheckedRunOptions& opts,
                                         std::size_t initial_count,
                                         std::size_t& abs_cap,
                                         std::size_t& growth_cap) const {
    // Absolute instruction cap: caller may request SMALLER than the hard cap,
    // never larger. opts.max_instructions == 0 means "use the hard cap".
    abs_cap = (opts.max_instructions == 0 ||
               opts.max_instructions > hard_max_ir_instructions)
                  ? hard_max_ir_instructions
                  : opts.max_instructions;
    // Growth factor: caller may request a TIGHTER ratio (smaller numerator or
    // larger denominator), never a looser one than the hard 10x. 0 numerator
    // means "use the hard factor".
    uint32_t num = opts.growth_numerator == 0 ? hard_max_ir_growth_factor
                                              : opts.growth_numerator;
    uint32_t den = opts.growth_denominator == 0 ? 1u : opts.growth_denominator;
    // Clamp the requested ratio to the hard factor: num/den <= hard/1, i.e.
    // num <= hard * den. If the request is looser, fall back to the hard ratio.
    if (uint64_t(num) > uint64_t(hard_max_ir_growth_factor) * uint64_t(den)) {
        num = hard_max_ir_growth_factor;
        den = 1;
    }
    // growth_cap = max(initial, initial*num/den), clamped to abs_cap.
    std::size_t grown = initial_count;
    if (den != 0) {
        uint64_t g = (uint64_t(initial_count) * uint64_t(num)) / uint64_t(den);
        if (g > std::numeric_limits<std::size_t>::max())
            g = std::numeric_limits<std::size_t>::max();
        grown = std::max<std::size_t>(initial_count, std::size_t(g));
    }
    growth_cap = std::min(grown, abs_cap);
}

bool EmberPassManager::checked_round_(ThinFunction& f, EmberAnalysisManager& am,
                                       ThinFunction& snapshot,
                                       const CheckedRunOptions& opts,
                                       PassRunReport& rep) {
    const std::size_t initial_count = rep.initial_count;
    std::size_t abs_cap = 0, growth_cap = 0;
    resolve_ceilings_(opts, initial_count, abs_cap, growth_cap);
    // Input validation: reject an already-malformed function before any pass.
    if (opts.validate_input) {
        std::string verr;
        if (!verify_thin_function_for_codegen(f, &verr)) {
            rep.stop_reason = PassStopReason::ValidationFailure;
            rep.pass_name = passes_.empty() ? "" : passes_.front()->name();
            rep.error = "input validation failed: " + verr;
            rep.final_count = instruction_count(f);
            return false;
        }
    }
    bool round_converged = true;
    for (auto& p : passes_) {
        safety::check_memory_limit();
        const char* nm = p->name();
        rep.pass_name = nm;
        bool should_run = p->is_required() ||
                          instrumentation.run_before_pass(nm, f);
        if (!should_run) continue;
        // Run the pass with the snapshot protecting the pre-pass state. A
        // PassError is a recoverable, expected failure; any other
        // std::exception is unexpected.
        EmberPreserved preserved = EmberPreserved::all();
        try {
            preserved = p->run(f, am);
            if (!preserved.all_preserved()) f.invalidate_interp_side();   // (as in run() above)
        } catch (const PassError& e) {
            f = snapshot;  // rollback
            rep.stop_reason = PassStopReason::PassError;
            rep.pass_name = e.pass_name.empty() ? nm : e.pass_name;
            rep.error = e.message;
            rep.final_count = instruction_count(f);
            return false;
        } catch (const std::exception& e) {
            f = snapshot;  // rollback
            rep.stop_reason = PassStopReason::ExceptionError;
            rep.pass_name = nm;
            rep.error = e.what();
            rep.final_count = instruction_count(f);
            return false;
        }
        instrumentation.run_after_pass(nm, f, preserved);
        if (!preserved.all_preserved()) round_converged = false;
        // Growth ceiling: a pass that exceeded the instruction/growth cap is
        // rolled back and reported. The final_count in the report reflects the
        // blown-up size (pre-rollback) so the host can see how far over.
        const std::size_t post_count = instruction_count(f);
        if (post_count > growth_cap) {
            rep.stop_reason = PassStopReason::GrowthLimit;
            rep.pass_name = nm;
            rep.error = "instruction/growth ceiling exceeded (" +
                        std::to_string(post_count) + " > " +
                        std::to_string(growth_cap) + ")";
            rep.final_count = post_count;   // pre-rollback count
            f = snapshot;                    // rollback the blowup
            return false;
        }
        // Validation after each REPORTED mutation. A pass that returned all()
        // claimed it changed nothing, so re-validating would only re-check the
        // already-valid pre-pass state (skipped for efficiency). A pass that
        // returned none() claimed a mutation — verify the result.
        if (opts.validate_after_each_mutation && !preserved.all_preserved()) {
            std::string verr;
            if (!verify_thin_function_for_codegen(f, &verr)) {
                rep.stop_reason = PassStopReason::ValidationFailure;
                rep.pass_name = nm;
                rep.error = "pass produced invalid IR: " + verr;
                rep.final_count = instruction_count(f);
                f = snapshot;  // rollback
                return false;
            }
            // Semantic regression relative to the last verified state (see
            // semantic_counts): structurally valid output that the emitters
            // would miscompile is rejected and rolled back.
            if (semantic_regression(snapshot, f, nm, &verr)) {
                rep.stop_reason = PassStopReason::ValidationFailure;
                rep.pass_name = nm;
                rep.error = "pass produced invalid IR: " + verr;
                rep.final_count = instruction_count(f);
                f = snapshot;  // rollback
                return false;
            }
        }
        // Refresh the snapshot so a LATER pass failure rolls back only to the
        // last-verified state, not to the round start. (Each pass is validated
        // in isolation against the running snapshot of the prior good state;
        // on a later failure we restore the last verified function, which is
        // the correct “prior good state” for a transactional pipeline.)
        snapshot = f;
    }
    rep.stop_reason = round_converged ? PassStopReason::Converged
                                      : PassStopReason::Completed;
    rep.final_count = instruction_count(f);
    return true;
}

PassRunReport EmberPassManager::run_checked(ThinFunction& f,
                                            EmberAnalysisManager& am,
                                            const CheckedRunOptions& opts) {
    PassRunReport rep;
    rep.initial_count = instruction_count(f);
    ThinFunction snapshot = f;  // deep copy for rollback
    // One shot: a single round. checked_round_ fills stop_reason/pass_name/
    // error/final_count. For a clean one-shot we report Completed (not
    // Converged) so the caller can distinguish a single run from a fixpoint.
    bool more = checked_round_(f, am, snapshot, opts, rep);
    rep.rounds = 1;
    if (more) {
        // A clean one-shot run: override the round driver's Converged/Completed
        // distinction — one-shot completion is always Completed.
        rep.stop_reason = PassStopReason::Completed;
    }
    return rep;
}

PassRunReport EmberPassManager::run_checked_fixpoint(ThinFunction& f,
                                                     EmberAnalysisManager& am,
                                                     const CheckedRunOptions& opts) {
    PassRunReport rep;
    rep.initial_count = instruction_count(f);
    const unsigned round_limit =
        std::min(opts.max_rounds, hard_max_fixpoint_rounds);
    ThinFunction snapshot = f;
    for (unsigned round = 0; round < round_limit; ++round) {
        safety::check_memory_limit();
        rep.rounds = round + 1;
        PassRunReport round_rep = rep;  // carry initial_count into the round
        bool more = checked_round_(f, am, snapshot, opts, round_rep);
        // Promote the round's outcome into the pipeline report.
        rep.stop_reason = round_rep.stop_reason;
        rep.pass_name = round_rep.pass_name;
        rep.error = round_rep.error;
        rep.final_count = round_rep.final_count;
        if (!more) {
            // Failure (ValidationFailure / GrowthLimit / PassError /
            // ExceptionError): snapshot already restored inside the round.
            return rep;
        }
        // A clean round that converged (no pass changed anything) ends the
        // fixpoint cleanly.
        if (round_rep.stop_reason == PassStopReason::Converged) {
            rep.stop_reason = PassStopReason::Converged;
            return rep;
        }
        // Otherwise the round changed something; refresh the round-start
        // snapshot and run another round.
        snapshot = f;
    }
    // Hit the round limit without converging.
    rep.stop_reason = PassStopReason::RoundLimit;
    return rep;
}

} // namespace ember
