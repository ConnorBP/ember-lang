// src/aapcs64_classify.hpp — AAPCS64 (ARM64 Procedure Call Standard) argument
// + return classification for the ember ARM64 backend.
// plan_MACOS_ARM64.md Phase 6c. A shared, tested classifier INDEPENDENT of the
// emit code: emit_arm64's call marshaling + param spills + return handling
// consume its result. This mirrors the role of Win64's word-class logic but for
// AAPCS64, which diverges radically from Win64 (HFA — Homogeneous Float
// Aggregate — passed in FP registers; ≤16B composites in up to 2 regs;
// >16B by hidden pointer; GP x0-x7 + FP v0-v7 are INDEPENDENT register streams).
//
// STAGING (advisor-guided): this first version supports
//   • scalars: f32/f64 → 1 FP reg (v0-v7); i8..i64/u8..u64/bool/ptr/handle → 1 GP reg (x0-x7)
//   • slices {ptr,len} + lambdas {fn,env}: 2 consecutive GP words
//   • composites ≤ 16 bytes:
//       - HFA: a struct/fixed-array of 1..4 IDENTICAL f32 (or f64) members →
//         that many FP regs (v0-v3 max for an arg)
//       - otherwise (POD int/handle aggregates, packed) → GP regs (up to 2
//         eightbyte-equivalent words; ember structs are alignment-1 packed so
//         they occupy ceil(size/8) GP words)
//   • composites > 16 bytes: INDIRECT (passed/returned by pointer — x8 for the
//     RETURN dest; the caller allocates + passes the pointer for an arg)
//   • STACK ARGUMENTS (GA-PLAT-01, AAPCS64 §6.4.2 stage C, see the stack-state
//     overload of classify_aapcs64_arg below): an argument that does not fit
//     the remaining registers is placed in the outgoing stack area at the
//     NSAA (next stacked argument address), 8-byte slots.
//   • NOT supported (throws): variadics. (Mixed float+int composites are plain
//     GP composites; >4-member float aggregates are not HFAs.)
//
// AAPCS64 register streams are INDEPENDENT: a GP arg consumes an x reg and an
// FP arg consumes a v reg, in parallel (unlike Win64's slot-parallel). The
// classifier tracks both counts so a caller can place args correctly.
#pragma once
#include "ast.hpp"          // Type, Prim
#include "sema.hpp"         // StructLayoutTable, StructLayout
#include <cstdint>
#include <string>
#include <vector>

namespace ember {

// One classified argument/return slot.
struct Aapcs64Slot {
    enum class Kind : uint8_t {
        GpReg,      // in an x register (x0-x7)
        FpReg,      // in a v register (v0-v7) — an HFA member or a scalar float
        Indirect,   // passed/returned by pointer (>16B composite)
        Stack,      // (reserved; a stack-passed argument is described on the
                    // Aapcs64ArgClass instead: on_stack / stack_off / stack_size)
    };
    Kind kind = Kind::GpReg;
    // For GpReg/FpReg: the register INDEX within its stream (0 = x0/v0). For
    // Indirect: unused (the pointer itself occupies a GP reg — the caller
    // allocates + passes it as the next GP arg, or x8 for a return).
    uint8_t reg_index = 0;
    // For an HFA arg spanning multiple FP regs, this is ONE slot per member;
    // the caller emits consecutive v regs starting at reg_index. The number of
    // member slots = hfa_count (below, on the Arg). For a scalar float, 1.
    uint8_t width_bytes = 8;   // the slot's byte width (1/2/4/8) for GP, 4/8 for FP
    bool is_f32 = false;       // FP slot width: true=f32, false=f64
};

// The full classification of one argument (may span multiple slots: a slice =
// 2 GP slots; an HFA = N FP slots). `indirect` means the arg is passed by
// pointer (the pointer is ONE GP slot, recorded separately by the caller).
struct Aapcs64ArgClass {
    std::vector<Aapcs64Slot> slots;
    bool indirect = false;       // >16B composite: pass a pointer
    uint8_t hfa_count = 0;       // # of identical FP members (HFA), 0 if not HFA
    bool is_f32_hfa = false;     // HFA member width (true=f32, false=f64)
    int32_t byte_size = 0;       // the arg's true byte size (for indirect copy)
    const Type* type = nullptr;
    // GA-PLAT-01: the whole argument lives in the outgoing stack area (in the
    // caller: [sp + stack_off]; in the callee: [x29 + 16 + stack_off], because
    // the callee's prologue is `stp x29,x30,[sp,#-16]!; mov x29,sp`).
    // When on_stack, `slots` is EMPTY (nothing is in a register); `indirect`
    // still tells whether the stacked word is a POINTER to the >16B aggregate
    // (stack_size == 8) or the aggregate / scalar's own bytes (byte_size bytes
    // at stack_off, the slot rounded up to stack_size = a multiple of 8).
    bool on_stack = false;
    int32_t stack_off = 0;
    int32_t stack_size = 0;
    // A slice passed to a C NATIVE at NGRN == 7: the callee declares {ptr,len}
    // as two separate integer parameters, so ptr goes in x7 (slots[0]) and len
    // is the first stacked word at stack_off (stack_size == 8). on_stack stays
    // false (part of the argument is in a register).
    bool split_tail = false;
};

// The running AAPCS64 allocation state of one call's argument list:
// NGRN (next general-purpose register number), NSRN (next SIMD/FP register
// number), NSAA (next stacked argument address, as a byte offset from the SP
// at the call / the first stack argument).
struct Aapcs64State {
    uint8_t gp = 0;
    uint8_t fp = 0;
    int32_t stack = 0;
};

// Flags for the stack-state classify overload.
enum : unsigned {
    // The callee is a C native compiled by the host's C compiler (not ember
    // code): a slice's {ptr,len} is then two separate integer C parameters, not
    // one composite, so a slice at NGRN == 7 is split (ptr in x7, len stacked;
    // Aapcs64ArgClass::split_tail) instead of going whole to the stack.
    kAapcs64Native = 1u,
    // Apple arm64 (Darwin) variant of the stack rules: stacked arguments are
    // packed at natural size/alignment, NOT in 8-byte slots. Combined with
    // kAapcs64Native, a stacked sub-8-byte scalar (i32/bool/f32...) or a
    // composite whose size is not a multiple of 8 cannot be placed by this
    // classifier, so it throws (documented refusal; see CODEGEN_SPEC_ARM64.md).
    // Script-to-script calls are unaffected (both sides are ember and agree).
    kAapcs64Apple = 2u,
};

// Classify a single argument type given the running GP + FP register counts
// (so the slot reg_index is correct). Advances gp_used/fp_used by the registers
// this arg consumes (GP regs for GpReg/Indirect-pointer; FP regs for FpReg/HFA).
// Throws std::runtime_error for unsupported cases (mixed HFAs, >4-member HFAs,
// stack args when the arg would exceed the 8-reg streams — the caller decides
// whether to reject the whole call or fall back).
Aapcs64ArgClass classify_aapcs64_arg(const Type* ty, const StructLayoutTable* structs,
                                     uint8_t gp_used, uint8_t fp_used);

// Full AAPCS64 stage-C classification including stack arguments. Advances `st`
// (NGRN/NSRN/NSAA). Rules implemented (AAPCS64 §6.4.2.3-6.4.2.4):
//  * float scalar: v[NSRN++] if NSRN < 8, else stacked (an f32 is widened to an
//    8-byte slot, value in the low bits - C.5).
//  * HFA (1..4 same-type floats): v[NSRN..] if NSRN+n <= 8; else NSRN = 8 and
//    the whole HFA is copied to the stack, size rounded up to 8 (C.3, C.4).
//  * slice/lambda ({ptr,len}, 16 B composite) and <=16 B non-HFA composite:
//    ceil(size/8) consecutive x registers if they all fit; otherwise NGRN = 8
//    and the WHOLE composite goes to the stack, size rounded up to 8
//    (C.10-C.13): a composite is never split between x7 and the stack.
//    Exception (kAapcs64Native only): a slice at NGRN == 7 is two separate C
//    integer parameters, so ptr takes x7 and len the first stack word.
//  * >16 B composite: a pointer to a caller copy is passed as a one-word
//    integer (x[NGRN++] or an 8-byte stack slot).
//  * integer/bool/pointer/handle: x[NGRN++] if NGRN < 8, else an 8-byte stack
//    slot (narrow values are widened to 8 bytes - C.15/C.16).
// Stacked arguments are laid out contiguously at the NSAA, which stays a
// multiple of 8 (every stacked item is rounded up to 8 and aligned to 8, the
// larger of 8 and the natural alignment since ember aggregates are
// alignment-1 packed). The caller reserves round_up(st.stack, 16) bytes.
// Throws only for the documented refusals (flags above, size overflow).
Aapcs64ArgClass classify_aapcs64_arg(const Type* ty, const StructLayoutTable* structs,
                                     Aapcs64State& st, unsigned flags = 0);

// Classify a RETURN type. AAPCS64 return: scalar/ptr → x0; float → v0; HFA →
// v0..v(N-1); ≤16B composite → x0/x1 (or v0/v1 for a 2-float non-HFA? rare);
// >16B composite → INDIRECT via x8 (the caller passes the dest ptr in x8 as a
// hidden first arg, which the classifier accounts for by also classifying the
// caller's arg list with an implicit x8-dest). Returns the return slots +
// `indirect` (caller allocates dest + passes x8). For indirect returns, the
// FUNCTION receives the dest pointer in x8 (not x0).
Aapcs64ArgClass classify_aapcs64_return(const Type* ty, const StructLayoutTable* structs);

// Helper: is `ty` a pure HFA (1..4 identical f32 or f64 members)? Returns the
// member count + width via out-params; false if not a pure HFA.
bool is_hfa(const Type* ty, const StructLayoutTable* structs,
            uint8_t& member_count, bool& is_f32);

} // namespace ember
