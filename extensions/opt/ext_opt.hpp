// ext_opt.hpp — Stage C: the IR optimization passes extension.
//
// Eighteen IR→IR optimization passes over ThinFunction, registered by name via
// register_passes (the extension-style discovery pattern, mirroring
// register_natives). The host wires it:
//   EmberPassRegistry reg;
//   ext_opt::register_passes(reg);
//   EmberPassManager pm;
//   pm.add_pass_concept(reg.create("constprop"));
//
// Passes (docs/spec/PASS_SYSTEM_DESIGN.md §8):
// - ConstPropPass ("constprop"): constant folding + frame-slot const-prop +
//   dead-constant elimination. Folds both-constant binary ops to ConstInt;
//   substitutes single-constant operands with the immediate form; then sweeps
//   dead ConstInt/LoadFrame defs and dead StoreFrame (slot never read).
// - DeadCodeElimPass ("dce"): removes dead pure instrs (dst VReg unused) +
//   dead local stores (StoreFrame to a slot never read). Iterates to fixpoint.
// - SimplifyCFGPass ("simplifycfg"): folds locally known constant branches,
//   removes blocks unreachable from entry, compacts block IDs/targets, and
//   merges single-predecessor unconditional-jump chains outside loops. Loop
//   headers and loop members are deliberately never merged.
// - CSEPass ("cse"): value-numbering common-subexpression elimination within
//   each block. Equivalent operands share value numbers, so expressions remain
//   recognizable through copies. Frame stores invalidate aliasing LoadFrame
//   entries and calls invalidate every memory-derived entry.
// - GVNPass ("gvn"): global value numbering — CSE extended across blocks via
//   dominance. Equivalent expressions share a value number, so a redundant
//   recomputation in a block dominated by an earlier computation is removed
//   and its uses forwarded to the dominating definition's VReg. Availability
//   follows the dominator tree: an expression computed in a dominating block
//   is available at a dominated use, and a join with no dominating producer is
//   left unchanged. Thin IR is non-SSA, so cross-block forwarding is
//   conservative — it rejects ambiguous reaching definitions, representative
//   or destination redefinitions, uses outside the dominated region, and any
//   case where a VReg's meaning may differ along incoming paths. Memory
//   invalidation is byte-range aware: a StoreFrame invalidates overlapping
//   LoadFrame entries, a StoreGlobal invalidates the matching LoadGlobal, and
//   computed stores (StoreFrame src2!=0), calls, StoreAddr, CopyBytes,
//   aggregate/string initialization, and implicit producer frame-home writes
//   flush aliasing memory conservatively. An explicitly read spill home
//   (meta.frame_off in the read-slot set) is never erased, so an observable
//   restoring write is preserved. Trapping arithmetic (Div/Mod/FMod) IS
//   eliminated when the first occurrence dominates the redundant one (if it
//   traps the second is unreachable; if not the values are identical).
// - LICMPass ("licm"): conservative loop-invariant code motion. Detects
//   natural loops with dominance-qualified backedges and hoists only safe-to-
//   speculate constants and integer Add/Sub/Mul with invariant operands.
//   Trapping operations and mutable loads remain in the loop.
// - LoopStrengthReductionPass ("lsr"): replaces a canonical loop's i*K with
//   a preheader accumulator initialized from i_start*K and incremented by K
//   beside the sole proven i=i+1 update. Ambiguous/non-SSA loops are skipped.
//   First, in a counted loop whose induction variable is proven non-negative
//   (constant init >= 0, header `i < N`, sole in-loop `i += c`, c >= 0, no
//   wrap), a signed `i % 2^k` becomes `i & (2^k - 1)`; the DivOverflowCheck
//   stays and nothing is moved.
// - StoreToLoadForwardPass ("forward"): intra-block store-to-load forwarding.
//   Replaces LoadFrame dst=vD off=X with Move dst=vD src1=vN when a
//   StoreFrame src1=vN off=X is the last writer to slot X (no intervening
//   store). Eliminates the frame-slot round-trip that makes the IR backend
//   1.2-1.9× slower than the tree-walker.
// - CopyPropPass ("copyprop"): intra-block copy propagation. After forwarding
//   creates Move instrs, replaces uses of the Move's dst with its src.
//   Pairs with forward + dce in the pipeline: constprop,forward,copyprop,dce.
// - InstCombinePass ("instcombine"): intra-block identity-fold of binary ops
//   where one operand is a known constant (x+0→x, x*1→x, x*0→0, x-x→0, x|x→x,
//   x&-1→x, x^x→0, x<<0→x, etc.). Replaces the BinOp with a Move (or ConstInt 0
//   for the self-annihilating cases), keeping meta.frame_off so emit still
//   treats the dst as frame-backed. Pairs with dce to remove the resulting
//   dead Moves.
// - DeadStoreElimPass ("dse"): intra-block dead store elimination. When a
//   second StoreFrame to the same frame_off appears with NO intervening
//   LoadFrame of that off, the FIRST StoreFrame was overwritten before being
//   read → remove it. Iterates to fixpoint within each block.
// - BoundsCheckElimPass ("bounds-elim"): removes fixed-array BoundsCheck ops
//   in a canonical while loop only when the controlling edge proves i < N,
//   the preheader proves i starts nonnegative, and the sole loop update is
//   the non-wrapping i = i + 1 after the access. Ambiguous CFG, aliases,
//   dynamic lengths, and non-canonical loops are conservatively unchanged.
// - LoopUnrollPass ("unroll"): fully unrolls canonical while/for loops whose
//   induction slot is provably initialized to zero, compared with a positive
//   compile-time constant using i < N, and updated exactly once by i = i + 1.
//   Only trip counts up to eight are accepted; aliases, alternate entries,
//   early exits, and non-canonical CFG are left unchanged.
// - DeadSpillElimPass ("spill_elim"): removes regular StoreFrame instructions
//   whose slots have no observable reader when their source is still in the
//   immediately preceding result register (or a regalloc register). It also
//   clears redundant producer spill homes immediately materialized by a
//   following StoreFrame.
// - PeepholePass ("peephole"): removes genuinely storage-free Move(v,v),
//   removes a redundant reverse Move in an adjacent same-typed move pair, and
//   turns same-type Casts into Moves (then removes them when self-targeted and
//   storage-free). Arithmetic identities remain handled by instcombine.
// - BranchFoldingPass ("branch_folding"): replaces a conditional Branch whose
//   true and false targets are identical with an unconditional Jmp.
// - TailCallPass ("tailcall"): marks a direct same-module tail CallScript
//   (a CallScript that is a block's final instr whose nonzero dst is the
//   enclosing Return's ret, with a register-only argument ABI of at most the
//   four Win64 register words, no slice/lambda/struct/hidden-return/unknown/
//   stack operands, compatible primitive scalar return types between the call
//   and the enclosing function, and no TryCatch/CatchCleanup/CatchEntry/Throw
//   anywhere in the function) with a transient, nonserialized is_tail_call
//   codegen annotation. It does NOT rewrite the call or the Return: the
//   CallScript and its enclosing Return (ret == the call's dst) stay intact,
//   so idempotence depends on is_tail_call alone (a second run is a no-op).
//   emit_x64 recognizes the marked final call + Return as one tail-emission
//   unit: it marshals the register-only args with the existing ABI machinery,
//   skips the call's immediately preceding DepthCheck (a tail JMP must not
//   bump call depth), restores every regalloc-used callee-saved register plus
//   rbx, tears down rsp/rbp, and emits an indirect JMP to the script dispatch
//   target with no CALL, no result spill, no depth-leave, no RET, and no
//   return-value normalization. Native, indirect, cross-module, aggregate-
//   return, void/non-direct, mismatched-type, and otherwise uncertain calls
//   are left unchanged. The annotation is NOT serialized (a deserialized
//   function re-derives it by re-running the pass; if the host does not, the
//   ordinary CALL + RET path emits unchanged and returns the correct value),
//   and stable ThinOp numeric IDs / the .em format are untouched. Returns
//   Preserved::none() when a new annotation is made, Preserved::all() on a
//   no-op.
//
// All eighteen are VALUE-PRESERVING: after the pass, emit_x64 produces the same
// i64 result. They return EmberPreserved::none() if they changed the IR,
// Preserved::all() if they did nothing.
#pragma once

#include "../src/ember_pass.hpp"
#include "../src/ember_pass_registry.hpp"
#include "../src/thin_ir.hpp"

namespace ember::ext_opt {

struct ConstPropPass : EmberPassInfoMixin<ConstPropPass> {
    static constexpr const char* pass_name = "constprop";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct DeadCodeElimPass : EmberPassInfoMixin<DeadCodeElimPass> {
    static constexpr const char* pass_name = "dce";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct SimplifyCFGPass : EmberPassInfoMixin<SimplifyCFGPass> {
    static constexpr const char* pass_name = "simplifycfg";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct CSEPass : EmberPassInfoMixin<CSEPass> {
    static constexpr const char* pass_name = "cse";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct GVNPass : EmberPassInfoMixin<GVNPass> {
    static constexpr const char* pass_name = "gvn";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct LICMPass : EmberPassInfoMixin<LICMPass> {
    static constexpr const char* pass_name = "licm";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct LoopStrengthReductionPass : EmberPassInfoMixin<LoopStrengthReductionPass> {
    static constexpr const char* pass_name = "lsr";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct StoreToLoadForwardPass : EmberPassInfoMixin<StoreToLoadForwardPass> {
    static constexpr const char* pass_name = "forward";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct CopyPropPass : EmberPassInfoMixin<CopyPropPass> {
    static constexpr const char* pass_name = "copyprop";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct InstCombinePass : EmberPassInfoMixin<InstCombinePass> {
    static constexpr const char* pass_name = "instcombine";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct DeadStoreElimPass : EmberPassInfoMixin<DeadStoreElimPass> {
    static constexpr const char* pass_name = "dse";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct BoundsCheckElimPass : EmberPassInfoMixin<BoundsCheckElimPass> {
    static constexpr const char* pass_name = "bounds-elim";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct SCCPPass : EmberPassInfoMixin<SCCPPass> {
    static constexpr const char* pass_name = "sccp";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct LoopUnrollPass : EmberPassInfoMixin<LoopUnrollPass> {
    static constexpr const char* pass_name = "unroll";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct DeadSpillElimPass : EmberPassInfoMixin<DeadSpillElimPass> {
    static constexpr const char* pass_name = "spill_elim";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct PeepholePass : EmberPassInfoMixin<PeepholePass> {
    static constexpr const char* pass_name = "peephole";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

// "boolbranch": `n = x == 0; branch n ? A : B` becomes `branch x ? B : A` (and `n = x != 0` becomes `branch x`), when n has no
// other reader and x is not redefined between the compare and the end of the block. The source form is what `while (c)` and
// `if (c)` lower to when c is itself a comparison, so every loop test used to pay for two compares and a materialized false.
struct BoolBranchPass : EmberPassInfoMixin<BoolBranchPass> {
    static constexpr const char* pass_name = "boolbranch";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct BranchFoldingPass : EmberPassInfoMixin<BranchFoldingPass> {
    static constexpr const char* pass_name = "branch_folding";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

struct TailCallPass : EmberPassInfoMixin<TailCallPass> {
    static constexpr const char* pass_name = "tailcall";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

// Stage 2/3 T1: Self-recursive tail-call optimization ("tco"). Rewrites
// direct self-recursive tail CallScript + Return sites into parallel parameter
// updates + an unconditional Jmp to a loop header right after function entry
// (O(1) stack across x86-64, ARM64, thin_interp/WASM, and .em round-trips).
struct TailCallOptPass : EmberPassInfoMixin<TailCallOptPass> {
    static constexpr const char* pass_name = "tco";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

// Stage 3: SSA-lite rename + phi-driven cross-block scalar promotion ("ssa" /
// "mem2reg"). Computes dominator tree + iterated dominance frontiers over
// ThinFunction basic blocks, promotes non-escaping scalar frame slots into
// SSA-renamed VRegs with explicit internal phi nodes, simplifies trivial phis
// & propagates cross-block copies, and cleanly deconstructs live phis into
// parallel edge copies (with critical-edge splitting & cycle breaking) so the
// output remains 100% standard ThinIR for x64/ARM64/thin_interp/.em and feeds
// tighter cross-block live intervals into run_regalloc().
struct SSAPromotePass : EmberPassInfoMixin<SSAPromotePass> {
    static constexpr const char* pass_name = "ssa";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

// Stage 2/3 N1: Safe small-leaf script-fn inlining ("inline"). Inlines small,
// non-recursive leaf scalar script callees at intra-module CallScript sites
// while honoring @noinline and hot-reload safety (@inline / constexpr /
// inline_assume_static_module).
struct InlinePass : EmberPassInfoMixin<InlinePass> {
    static constexpr const char* pass_name = "inline";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager& am);
};

// Register all passes by name. Mirrors register_natives(NativeTable&).
void register_passes(EmberPassRegistry& reg);

} // namespace ember::ext_opt
