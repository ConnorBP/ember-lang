// regalloc.hpp — Stage 3: SSA-lite linear-scan register allocation over the
// ThinFunction.
//
// run_regalloc(thf) computes the live interval of each register-candidate VReg
// (scalar int/bool — floats/slices/structs stay in frame slots for v1), sorts
// by start position, and assigns pool registers greedily (linear-scan). When
// all pool registers are in use, the farthest-reaching active interval is
// spilled to its existing frame slot. The result is stored in
// ThinFunction::ra (a RegAllocResult) and consumed by emit_x64.
//
// The IR is NOT SSA (VRegs may be reassigned). For v1 we compute the live
// interval as [first_def, last_use] over the flat block order. That extent
// ignores CFG edges, so it is only used for BLOCK-LOCAL VRegs: every def and
// use in one block, first reference a def. Optimization passes (LICM, GVN,
// copy-prop, ...) can create VRegs that are live across blocks / around loop
// back-edges; those are never register candidates and keep their frame-slot
// home, which is correct across any edge.
//
// Exception safety: functions containing TryCatch/CatchEntry/CatchCleanup are
// not allocated (the inline setjmp/longjmp would roll back register-resident
// values changed inside the try body), and functions that call or throw never
// receive rsi/rdi (the catch buffer does not save them, so a thrower's or an
// unwound frame's rsi/rdi would leak to the catcher's caller).
//
// Promoted frame slots (frame_reg_map) are restricted to loop-carried scalar
// slots that are accessed ONLY by plain scalar LoadFrame/StoreFrame — never by
// an address-taking op (by-ref capture FieldAddr), a producer spilling into it,
// a narrow/pair/float store, or an aggregate copy.
//
// Register pool (Win64 callee-saved, NOT used as scratch by emit_x64):
//   rbx, rsi, rdi, r12, r13, r15  (r14 = context reg, avoided)
// These survive calls (callee-saved). The regalloc records which it used so
// emit_x64 can save/restore them in the prologue/epilogue. rbx is already
// saved by the standard prologue.
//
// The regalloc runs AFTER the optimization passes (it is a final pass before
// emit). It does NOT change the IR instructions — it only produces the
// assignment map + extends the frame (frame_size / next_local_off) to add save
// slots for the callee-saved registers it uses. Value-preservation is
// CRITICAL: the regalloc MUST NOT change the result of any script.
//
// WHAT IT TAKES FOR GRANTED, AND WHO KEEPS IT
//   1. collect_refs names every VReg an instruction reads or makes (the second
//      word of a pair, CopyBytes' target). Kept by: collect_refs itself; a new
//      operation with an operand in another field has to be added there.
//   2. A register of the pool is never a scratch register of the emitter. x64:
//      emit_x64 uses rax, rcx, rdx, r10, r11 and xmm0-xmm2; r9 in a BoundsCheck
//      with a dynamic length (hence crosses_r9) and r8, r9, rsi, rdi in calls
//      and throws (crosses_call). Arm64: results are made in x9, scratch is
//      x9-x15 and v0, v1, v16; the emitter's own short-lived values live in
//      x16, x17, x4-x7 and v17-v31 (plan_temp_regs), never here.
//   3. Host code is called only by the operations op_may_unwind_or_call lists.
//      Kept by: the emitters. One that starts to call a helper (a barrier, a
//      check) has to be listed.
//   4. An operand is read before the result's register is written. An interval
//      that ends where another begins never shares its register, so for VRegs
//      this holds by itself. It does NOT hold for promoted slots: `x = a + x`
//      reads and writes the register of x in one instruction. Kept by: the
//      emitter, which asks int_resident_reg before it loads an operand into
//      the target (emit_int_binop_operands) and goes through xmm1 / xmm2 for
//      floats; emit_arm64 always computes in x9.
//   5. A promoted slot is touched by plain scalar loads and stores only. Kept
//      by: the `foreign` ranges below; an operation that names frame bytes in
//      a new way has to be added there, in the float half, in thin_effects.cpp
//      and in plan_frame of both emitters.
//   6. Registers that a catch does not restore are not held across anything
//      that can throw; functions with handlers are not allocated at all.
//   tools/fuzz/jit_fuzz.py runs all of this at every level.
//
// Design refs:
//   docs/spec/CODEGEN_OPTIMIZATION_DESIGN.md §4.3 (Stage-3 upgrade: SSA-lite
//     rename + linear-scan regalloc, additive on top of the ThinOp spine)
//   ROADMAP Stage 3 (cross-block + register-allocation improvement over the
//     intra-block store-to-load forwarding pass)

#pragma once
#include "thin_ir.hpp"    // ThinFunction, VReg, RegAllocResult

namespace ember {

// Target register-pool selector for run_regalloc.
//   Native: host ISA (Arm64 on AArch64 hosts, X64 otherwise).
//   X64:    x86-64 callee-saved pool (rbx, r12, r13, r15, rsi, rdi; rbx at idx 0).
//   Arm64:  AAPCS64 callee-saved pool (x20..x24 catch-saved + x25..x28 leaf-only;
//           x20 at idx 0, already saved at rbx_save_offset; x19 = ctx avoided).
enum class RegAllocTarget : uint8_t {
    Native = 0,
    X64    = 1,
    Arm64  = 2,
};

// Run linear-scan register allocation over thf. Populates thf.ra (the
// RegAllocResult) and extends thf.frame (frame_size / next_local_off) to add
// save slots for the callee-saved registers used. When thf.ra.enabled is
// already false OR the function has no register candidates, this is a no-op
// (thf.ra.enabled stays false, emitters use the all-frame-slot path).
//
// num_regs: the number of pool registers to allow (0 = use the full pool).
// Defaults to 0 (full pool) — the host may pass a smaller number for testing.
//
// exclude_r15: on X64, removes r15 from the pool (Red 5 keyed mode, §6.4).
// Ignored on Arm64.
//
// enable_caller_saved: when true (JIT level 2 / audio.regs), expands the X64
// pool with caller-saved registers for intervals that cross no call/throw/fmod
// (SysV: rsi, rdi, r8, r9; Win64: r8, r9; r9 excluded across dynamic
// BoundsCheck), enables caller-saved promotion in pure leaf functions, and
// weights spill/promotion choices by loop depth. Caller-saved registers are
// never added to used_reg_ids / save_offsets. Default false preserves the
// exact legacy callee-saved-only allocation. Ignored on Arm64.
void run_regalloc(ThinFunction& thf, int32_t num_regs = 0, bool exclude_r15 = false,
                  RegAllocTarget target = RegAllocTarget::Native,
                  bool enable_caller_saved = false);

} // namespace ember
