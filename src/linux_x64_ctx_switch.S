// src/linux_x64_ctx_switch.S — Linux x86-64 (SysV AMD64) cooperative coroutine
// context switch (mirroring src/darwin_arm64_ctx_switch.S).
//
// void ember_ctx_switch(CoroCtx* from /*%rdi*/, const CoroCtx* to /*%rsi*/) noexcept;
//
// CoroCtx layout (must match src/runtime_extension_state.hpp):
//   [0]  rbx      [8]  rbp      [16] r12      [24] r13
//   [32] r14      [40] r15      [48] rsp      [56] rip
//   [64] mxcsr (u32)            [68] fcw (u16)
//
// Uses `pushq 56(%rsi); retq` rather than `jmpq *56(%rsi)` so resuming back to
// a normal C++ post-call return address works cleanly even on CPUs with Intel
// CET IBT (`-fcf-protection=branch`) where return sites lack `endbr64`.

#if defined(__linux__) && defined(__x86_64__)

    .text
    .p2align 4

    .globl ember_ctx_switch
    .type ember_ctx_switch, @function
ember_ctx_switch:
    endbr64
    # Save `from` (%rdi)
    movq    %rbx, 0(%rdi)
    movq    %rbp, 8(%rdi)
    movq    %r12, 16(%rdi)
    movq    %r13, 24(%rdi)
    movq    %r14, 32(%rdi)
    movq    %r15, 40(%rdi)
    leaq    8(%rsp), %rax           # caller's %rsp after `ret`
    movq    %rax, 48(%rdi)
    movq    (%rsp), %rax            # return address (resume PC)
    movq    %rax, 56(%rdi)
    stmxcsr 64(%rdi)
    fnstcw  68(%rdi)

    # Restore `to` (%rsi)
    movq    0(%rsi), %rbx
    movq    8(%rsi), %rbp
    movq    16(%rsi), %r12
    movq    24(%rsi), %r13
    movq    32(%rsi), %r14
    movq    40(%rsi), %r15
    ldmxcsr 64(%rsi)
    fldcw   68(%rsi)
    movq    48(%rsi), %rsp
    pushq   56(%rsi)
    retq
    .size ember_ctx_switch, .-ember_ctx_switch

    .section .note.GNU-stack,"",@progbits

#endif // __linux__ && __x86_64__
