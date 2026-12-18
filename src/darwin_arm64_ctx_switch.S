// src/darwin_arm64_ctx_switch.S — Darwin ARM64 cooperative coroutine context
// switch (plan_MACOS_ARM64.md Phase 8). Replaces Windows fibers
// (CreateFiber/SwitchToFiber) on Apple Silicon. `ucontext` is deprecated /
// problematic on Apple and is deliberately NOT used (plan §8, §5).
//
// ember_ctx_switch(CoroCtx* from x0, CoroCtx* to x1):
//   Save the CURRENT callee-saved GP regs (x19-x28) + FP (x29) + LR (x30) +
//   SP + callee-saved FP regs (d8-d15) into `from`, then load `to`'s saved
//   regs + SP + LR + d8-d15 and `ret` into `to`'s
//   saved LR (the resume PC). This is the standard symmetric cooperative
//   switch: a single function both saves `from` and restores `to`.
//
//   A fresh coroutine is started by giving its CoroCtx an initial LR
//   (regs[11]) = a C trampoline and an initial SP = the 16-aligned top of its
//   private mmap'd stack. The first ember_ctx_switch into it `ret`s to the
//   trampoline, which runs the JIT'd entry and, on completion or yield, calls
//   ember_ctx_switch back to the caller's saved context.
//
// CoroCtx layout (must match src/runtime_extension_state.hpp `struct CoroCtx`):
//   regs[0]  = x19      regs[1]  = x20      ...      regs[9]  = x28
//   regs[10] = x29 (FP) regs[11] = x30 (LR / resume PC)
//   sp       = saved SP (kept 16-byte aligned; the switch preserves alignment)
//   pad      = (offset 104, unused; keeps fregs 16-byte aligned)
//   fregs[0..7] = d8..d15 (offsets 112..168)
//
// AAPCS64 constraints honored:
//   * All callee-saved regs are switched: GP x19-x28, x29, x30 AND the low 64
//     bits of v8-v15 (d8-d15, which AAPCS64 also makes callee-saved). Omitting
//     d8-d15 silently corrupted any FP value a C++/JIT caller kept live in
//     them across coroutine_next / yield. Caller-saved state is managed by
//     the JIT'd entry + the C trampoline per call.
//   * x18 is NOT saved/restored. On Darwin it is Apple's PLATFORM register
//     (restoring a stale x18 would corrupt OS runtime state); on Linux it is
//     an ordinary caller-saved temporary, so AAPCS64 does not require the
//     switch to preserve it across the call either.
//   * SP is read with `mov x9, sp` and written with `add sp, x9, #0` (reg 31 =
//     SP in ADD). The caller arranges a 16-byte-aligned initial SP; every
//     frame pushed by the trampoline / JIT is 16-aligned, so SP stays aligned
//     at every switch.
//   * The switch passes NO arguments and returns NO value in x0; yield/resume
//     values flow out-of-band through Coroutine::yield_value (the same model
//     the Windows fiber path uses). x0/x1 are scratch here and not preserved.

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

    .globl EMBER_SYM(ember_ctx_switch)
    EMBER_TYPE_FUNC(ember_ctx_switch)
EMBER_SYM(ember_ctx_switch):
    EMBER_BTI_C
    // --- save `from` (x0): x19-x28, x29, x30 ---
    stp     x19, x20, [x0, #0]       // regs[0], regs[1]
    stp     x21, x22, [x0, #16]      // regs[2], regs[3]
    stp     x23, x24, [x0, #32]      // regs[4], regs[5]
    stp     x25, x26, [x0, #48]      // regs[6], regs[7]
    stp     x27, x28, [x0, #64]      // regs[8], regs[9]
    stp     x29, x30, [x0, #80]      // regs[10] (FP), regs[11] (LR)
    mov     x9,  sp                  // read current SP
    str     x9,  [x0, #96]           // from->sp
    stp     d8,  d9,  [x0, #112]     // fregs[0], fregs[1]
    stp     d10, d11, [x0, #128]
    stp     d12, d13, [x0, #144]
    stp     d14, d15, [x0, #160]

    // --- load `to` (x1): x19-x28, x29, x30 ---
    ldp     x19, x20, [x1, #0]
    ldp     x21, x22, [x1, #16]
    ldp     x23, x24, [x1, #32]
    ldp     x25, x26, [x1, #48]
    ldp     x27, x28, [x1, #64]
    ldp     x29, x30, [x1, #80]
    ldp     d8,  d9,  [x1, #112]
    ldp     d10, d11, [x1, #128]
    ldp     d12, d13, [x1, #144]
    ldp     d14, d15, [x1, #160]
    ldr     x9,  [x1, #96]           // to->sp
    add     sp,  x9,  #0             // install target SP (reg 31 = SP in ADD)

    ret                             // -> loaded x30 (the resume PC / trampoline)


    EMBER_SIZE(ember_ctx_switch)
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
