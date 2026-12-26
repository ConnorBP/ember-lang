// src/darwin_arm64_thunks.S — AArch64 host->JIT ABI thunks (Darwin Mach-O and
// Linux glibc ELF; the file is dual-format via the EMBER_SYM macros below).
// plan_MACOS_ARM64.md Phase 4. The x86 path uses inline GNU asm in engine.cpp
// (pushq %r14 / shadow space / Win64). On ARM64 there is NO inline-asm thunk
// path in engine.cpp (the #else stubs), so these out-of-line AAPCS64 thunks
// provide the ember_call_* symbols. They install x19 = context_t* (the r14
// role — see plan §2), marshal the script arg into x0, call the JIT entry,
// restore the caller's x19 and x20, and return the i64 result in x0.
//
// ABI (AAPCS64):
//   ember_call_void_thunk(void* entry x0, context_t* ctx x1)            -> x0
//   ember_call_i64_thunk(void* entry x0, context_t* ctx x1, i64 a x2)   -> x0
//   ember_call_i64_i64_thunk(void* entry x0, context_t* ctx x1,
//                            i64 a x2, i64 b x3)                         -> x0
//
// The JIT entry is a standard AAPCS64 function: first script arg in x0 (and
// x1 for the 2-arg form), returns i64 in x0. x19 is callee-saved (the entry
// preserves it across script->script calls). No shadow space (Win64-only);
// AAPCS64 puts ≤8 GP args in registers and the callee saves its own regs.
//
// These deliberately do NOT establish a setjmp checkpoint or reset context
// state — they are the raw B1 helpers (matching the x86 ember_call_*). The
// keyed safe-call wrappers + checkpoint live in the C++ driver (engine.cpp).
//
// Callee-saved containment (RX3 / RC51, round 3): besides x19 (which the
// thunk overwrites with ctx) each thunk saves and restores x20 in the same
// 16-byte slot. x20 is the JIT's "rbx role" register: the entry saves it to
// its frame save slot (rbx_save_offset) and its epilogue reloads it from
// there, so a JIT frame whose save slot was overwritten (malformed loaded
// IR) would otherwise hand a script-chosen x20 back to the host. The JIT
// does use the x21-x28 regalloc pool, but saves/restores those itself in its
// own prologue/epilogue (and never uses d8-d15), so the thunk only has to
// contain x19/x20 + the x29/x30 pair. Stack use is
// unchanged (the x19 slot already reserved 16 bytes).
//
// Defence in depth (F58 / RC12; GP parity with the x86 thunks — the ARM64
// thunks additionally zero v0..v7, while the x86 thunks leave xmm0..xmm3 as
// the host left them, the RV18 gap documented in engine.cpp): every argument
// register the thunk does not pass is zeroed before the blr — the GP argument
// registers x0..x7, the AAPCS64 indirect-result register x8 (a struct-returning
// entry spills it as its hidden result pointer) and the FP/SIMD argument
// registers v0..v7. A callee whose declared shape does not match the thunk
// therefore reads 0, never the entry address, &ctx, a host value left in a
// dead register, or a host pointer as its result destination. The entry is
// kept in x9 (caller-saved scratch, never an argument register).
//
// Stack arguments: the thunk passes at most two words, but a callee declared
// with 9 or more words (x0..x7 then the stack) would read [sp], [sp+8] ... at
// its entry. Without more, those are the thunk's own saved x19/x20 (the host's
// registers) and x29/x30. Each thunk therefore reserves and zeroes eight stack
// words (64 bytes, sp stays 16-aligned) right below its saved registers before
// the call, so such a callee reads 0 (emit_arm64_test 6c-thunk).

#if defined(__aarch64__) && (defined(__APPLE__) || defined(__linux__))
#if defined(__APPLE__)            // Mach-O: C symbols carry a leading '_'; no .type/.size
#  define EMBER_SYM(n) _##n
#  define EMBER_TYPE_FUNC(n)
#  define EMBER_SIZE(n)
#else                             // ELF (Linux glibc)
#  define EMBER_SYM(n) n
#  define EMBER_TYPE_FUNC(n) .type n, %function
#  define EMBER_SIZE(n) .size n, .-n
#endif
#define EMBER_BTI_C hint #34      // BTI c landing pad (NOP before ARMv8.5 / without PROT_BTI)

    .text
    .p2align 4

    .globl EMBER_SYM(ember_call_void_thunk)
    EMBER_TYPE_FUNC(ember_call_void_thunk)
EMBER_SYM(ember_call_void_thunk):
    EMBER_BTI_C
    stp     x29, x30, [sp, #-16]!     // save fp, lr (keep sp 16-aligned)
    stp     x19, x20, [sp, #-16]!     // save caller's x19 (ctx goes there) + x20
    mov     x9,  x0                   // x9 = entry (caller-saved scratch)
    mov     x19, x1                   // x19 = context_t*
    mov     x0,  xzr                  // no script args: zero x0..x8
    mov     x1,  xzr
    mov     x2,  xzr
    mov     x3,  xzr
    mov     x4,  xzr
    mov     x5,  xzr
    mov     x6,  xzr
    mov     x7,  xzr
    mov     x8,  xzr                  // indirect-result register
    movi    v0.2d, #0                 // FP/SIMD argument registers
    movi    v1.2d, #0
    movi    v2.2d, #0
    movi    v3.2d, #0
    movi    v4.2d, #0
    movi    v5.2d, #0
    movi    v6.2d, #0
    movi    v7.2d, #0
    sub     sp, sp, #64               // eight zeroed stack-argument words: a 9+-word callee reads 0
    stp     xzr, xzr, [sp]            // (never the thunk's saved x19/x20/x29/x30 above them)
    stp     xzr, xzr, [sp, #16]
    stp     xzr, xzr, [sp, #32]
    stp     xzr, xzr, [sp, #48]
    blr     x9                        // call entry(void)
    add     sp, sp, #64
    ldp     x19, x20, [sp], #16       // restore caller's x19 + x20
    ldp     x29, x30, [sp], #16       // restore fp, lr
    ret                                 // result in x0

    EMBER_SIZE(ember_call_void_thunk)
    .p2align 4
    .globl EMBER_SYM(ember_call_i64_thunk)
    EMBER_TYPE_FUNC(ember_call_i64_thunk)
EMBER_SYM(ember_call_i64_thunk):
    EMBER_BTI_C
    stp     x29, x30, [sp, #-16]!
    stp     x19, x20, [sp, #-16]!
    mov     x9,  x0                   // x9 = entry (caller-saved scratch)
    mov     x19, x1                   // x19 = context_t*
    mov     x0,  x2                   // x0 = a (first script arg)
    mov     x1,  xzr                  // unused argument registers
    mov     x2,  xzr
    mov     x3,  xzr
    mov     x4,  xzr
    mov     x5,  xzr
    mov     x6,  xzr
    mov     x7,  xzr
    mov     x8,  xzr                  // indirect-result register
    movi    v0.2d, #0                 // FP/SIMD argument registers
    movi    v1.2d, #0
    movi    v2.2d, #0
    movi    v3.2d, #0
    movi    v4.2d, #0
    movi    v5.2d, #0
    movi    v6.2d, #0
    movi    v7.2d, #0
    sub     sp, sp, #64               // eight zeroed stack-argument words: a 9+-word callee reads 0
    stp     xzr, xzr, [sp]            // (never the thunk's saved x19/x20/x29/x30 above them)
    stp     xzr, xzr, [sp, #16]
    stp     xzr, xzr, [sp, #32]
    stp     xzr, xzr, [sp, #48]
    blr     x9                        // call entry(a)
    add     sp, sp, #64
    ldp     x19, x20, [sp], #16
    ldp     x29, x30, [sp], #16
    ret

    EMBER_SIZE(ember_call_i64_thunk)
    .p2align 4
    .globl EMBER_SYM(ember_call_i64_i64_thunk)
    EMBER_TYPE_FUNC(ember_call_i64_i64_thunk)
EMBER_SYM(ember_call_i64_i64_thunk):
    EMBER_BTI_C
    stp     x29, x30, [sp, #-16]!
    stp     x19, x20, [sp, #-16]!
    mov     x9,  x0                   // x9 = entry
    mov     x19, x1                   // x19 = context_t*
    mov     x0,  x2                   // x0 = a (first script arg)
    mov     x1,  x3                   // x1 = b (second script arg)
    mov     x2,  xzr                  // unused argument registers
    mov     x3,  xzr
    mov     x4,  xzr
    mov     x5,  xzr
    mov     x6,  xzr
    mov     x7,  xzr
    mov     x8,  xzr                  // indirect-result register
    movi    v0.2d, #0                 // FP/SIMD argument registers
    movi    v1.2d, #0
    movi    v2.2d, #0
    movi    v3.2d, #0
    movi    v4.2d, #0
    movi    v5.2d, #0
    movi    v6.2d, #0
    movi    v7.2d, #0
    sub     sp, sp, #64               // eight zeroed stack-argument words: a 9+-word callee reads 0
    stp     xzr, xzr, [sp]            // (never the thunk's saved x19/x20/x29/x30 above them)
    stp     xzr, xzr, [sp, #16]
    stp     xzr, xzr, [sp, #32]
    stp     xzr, xzr, [sp, #48]
    blr     x9                        // call entry(a, b)
    add     sp, sp, #64
    ldp     x19, x20, [sp], #16
    ldp     x29, x30, [sp], #16
    ret


    EMBER_SIZE(ember_call_i64_i64_thunk)
#if defined(__linux__)
    .section .note.GNU-stack,"",%progbits
#  if defined(__ARM_FEATURE_BTI_DEFAULT) || defined(__ARM_FEATURE_PAC_DEFAULT)
#    if defined(__ARM_FEATURE_BTI_DEFAULT)
#      define EMBER_GNU_PROP_BTI 1
#    else
#      define EMBER_GNU_PROP_BTI 0
#    endif
#    if defined(__ARM_FEATURE_PAC_DEFAULT)
#      define EMBER_GNU_PROP_PAC 2
#    else
#      define EMBER_GNU_PROP_PAC 0
#    endif
    .pushsection .note.gnu.property, "a"
    .p2align 3
    .word 4
    .word 16
    .word 5
    .asciz "GNU"
    .word 0xc0000000
    .word 4
    .word (EMBER_GNU_PROP_BTI | EMBER_GNU_PROP_PAC)
    .word 0
    .popsection
#  endif
#endif
#endif // __aarch64__ && (__APPLE__ || __linux__)
