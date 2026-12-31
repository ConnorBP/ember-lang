// src/linux_x64_thunks.S — Linux x86-64 (SysV AMD64) host->JIT ABI thunks.
//
// Out-of-line SysV AMD64 assembly providing the host->JIT ember_call_* entry
// points (mirroring src/darwin_arm64_thunks.S). Each thunk:
//   - starts with `endbr64` for Intel CET IBT (`-fcf-protection=branch`),
//   - saves all SysV callee-saved GP registers (`rbp, r14, rbx, r12, r13, r15`)
//     for RX3 callee-saved containment,
//   - aligns `%rsp` to 16 bytes before `callq *%r11` (6 pushes + 8B pad + 8B
//     caller return address = 64B),
//   - installs `%r14 = context_t*`,
//   - marshals script arguments into SysV GP arg registers (`%rdi`, `%rsi`),
//   - zeroes all unused GP arg registers (`%rdi..%r9`), `%eax`, and all FP arg
//     registers (`%xmm0..%xmm7`) for defence-in-depth (F58 / RV18),
//   - calls the JIT entry via `%r11`, restores callee-saved registers, and
//     returns the script's i64 result in `%rax`.
//
// ABI (SysV AMD64):
//   ember_call_void_thunk(void* entry %rdi, context_t* ctx %rsi) -> %rax
//   ember_call_i64_thunk(void* entry %rdi, context_t* ctx %rsi, int64_t a %rdx) -> %rax
//   ember_call_i64_i64_thunk(void* entry %rdi, context_t* ctx %rsi,
//                            int64_t a %rdx, int64_t b %rcx) -> %rax

#if defined(__linux__) && defined(__x86_64__)

    .text
    .p2align 4

    .globl ember_call_void_thunk
    .type ember_call_void_thunk, @function
ember_call_void_thunk:
    endbr64
    pushq   %rbp
    movq    %rsp, %rbp
    pushq   %r14
    pushq   %rbx
    pushq   %r12
    pushq   %r13
    pushq   %r15
    subq    $8, %rsp                # 6 pushes + 8B pad + 8B retaddr = 64B (%rsp % 16 == 0)
    movq    %rdi, %r11              # %r11 = JIT entry (caller-saved scratch)
    movq    %rsi, %r14              # %r14 = context_t*
    xorl    %edi, %edi              # scrub unused GP arg regs
    xorl    %esi, %esi
    xorl    %edx, %edx
    xorl    %ecx, %ecx
    xorl    %r8d, %r8d
    xorl    %r9d, %r9d
    pxor    %xmm0, %xmm0            # scrub FP arg regs
    pxor    %xmm1, %xmm1
    pxor    %xmm2, %xmm2
    pxor    %xmm3, %xmm3
    pxor    %xmm4, %xmm4
    pxor    %xmm5, %xmm5
    pxor    %xmm6, %xmm6
    pxor    %xmm7, %xmm7
    xorl    %eax, %eax              # %al = 0 (no FP vector args)
    callq   *%r11
    addq    $8, %rsp
    popq    %r15
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %r14
    popq    %rbp
    retq
    .size ember_call_void_thunk, .-ember_call_void_thunk

    .p2align 4
    .globl ember_call_i64_thunk
    .type ember_call_i64_thunk, @function
ember_call_i64_thunk:
    endbr64
    pushq   %rbp
    movq    %rsp, %rbp
    pushq   %r14
    pushq   %rbx
    pushq   %r12
    pushq   %r13
    pushq   %r15
    subq    $8, %rsp                # %rsp % 16 == 0
    movq    %rdi, %r11              # %r11 = JIT entry
    movq    %rsi, %r14              # %r14 = context_t*
    movq    %rdx, %rdi              # script arg0 = a
    xorl    %esi, %esi              # scrub unused GP arg regs
    xorl    %edx, %edx
    xorl    %ecx, %ecx
    xorl    %r8d, %r8d
    xorl    %r9d, %r9d
    pxor    %xmm0, %xmm0            # scrub FP arg regs
    pxor    %xmm1, %xmm1
    pxor    %xmm2, %xmm2
    pxor    %xmm3, %xmm3
    pxor    %xmm4, %xmm4
    pxor    %xmm5, %xmm5
    pxor    %xmm6, %xmm6
    pxor    %xmm7, %xmm7
    xorl    %eax, %eax
    callq   *%r11
    addq    $8, %rsp
    popq    %r15
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %r14
    popq    %rbp
    retq
    .size ember_call_i64_thunk, .-ember_call_i64_thunk

    .p2align 4
    .globl ember_call_i64_i64_thunk
    .type ember_call_i64_i64_thunk, @function
ember_call_i64_i64_thunk:
    endbr64
    pushq   %rbp
    movq    %rsp, %rbp
    pushq   %r14
    pushq   %rbx
    pushq   %r12
    pushq   %r13
    pushq   %r15
    subq    $8, %rsp                # %rsp % 16 == 0
    movq    %rdi, %r11              # %r11 = JIT entry
    movq    %rsi, %r14              # %r14 = context_t*
    movq    %rdx, %rdi              # script arg0 = a
    movq    %rcx, %rsi              # script arg1 = b
    xorl    %edx, %edx              # scrub unused GP arg regs
    xorl    %ecx, %ecx
    xorl    %r8d, %r8d
    xorl    %r9d, %r9d
    pxor    %xmm0, %xmm0            # scrub FP arg regs
    pxor    %xmm1, %xmm1
    pxor    %xmm2, %xmm2
    pxor    %xmm3, %xmm3
    pxor    %xmm4, %xmm4
    pxor    %xmm5, %xmm5
    pxor    %xmm6, %xmm6
    pxor    %xmm7, %xmm7
    xorl    %eax, %eax
    callq   *%r11
    addq    $8, %rsp
    popq    %r15
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %r14
    popq    %rbp
    retq
    .size ember_call_i64_i64_thunk, .-ember_call_i64_i64_thunk

    // ─── Keyed outer thunks (SysV AMD64) ────────────────────────────────────
    // Install %r14 = context_t* and %r15 = transient route word, call entry,
    // clear %r15 (xorq %r15, %r15) BEFORE restoring the caller's %r15/%r14.
    // All 5 parameters fit in SysV GP argument registers:
    //   ember_keyed_void_thunk(entry %rdi, ctx %rsi, rw %rdx) -> %rax
    //   ember_keyed_i64_thunk(entry %rdi, ctx %rsi, a %rdx, rw %rcx) -> %rax
    //   ember_keyed_i64_i64_thunk(entry %rdi, ctx %rsi, a %rdx, b %rcx, rw %r8) -> %rax
    .p2align 4
    .globl ember_keyed_void_thunk
    .type ember_keyed_void_thunk, @function
ember_keyed_void_thunk:
    endbr64
    pushq   %rbp
    movq    %rsp, %rbp
    pushq   %r14
    pushq   %rbx
    pushq   %r12
    pushq   %r13
    pushq   %r15
    subq    $8, %rsp                # 6 pushes + 8B pad + 8B retaddr = 64B (%rsp % 16 == 0)
    movq    $0, (%rsp)              # zero align pad
    movq    %rdi, %r11              # %r11 = JIT entry
    movq    %rsi, %r14              # %r14 = context_t*
    movq    %rdx, %r15              # %r15 = transient route word
    xorl    %edi, %edi              # scrub unused GP arg regs
    xorl    %esi, %esi
    xorl    %edx, %edx
    xorl    %ecx, %ecx
    xorl    %r8d, %r8d
    xorl    %r9d, %r9d
    pxor    %xmm0, %xmm0            # scrub FP arg regs
    pxor    %xmm1, %xmm1
    pxor    %xmm2, %xmm2
    pxor    %xmm3, %xmm3
    pxor    %xmm4, %xmm4
    pxor    %xmm5, %xmm5
    pxor    %xmm6, %xmm6
    pxor    %xmm7, %xmm7
    xorl    %eax, %eax
    callq   *%r11
    xorq    %r15, %r15              # clear transient route word BEFORE restore
    addq    $8, %rsp
    popq    %r15
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %r14
    popq    %rbp
    retq
    .size ember_keyed_void_thunk, .-ember_keyed_void_thunk

    .p2align 4
    .globl ember_keyed_i64_thunk
    .type ember_keyed_i64_thunk, @function
ember_keyed_i64_thunk:
    endbr64
    pushq   %rbp
    movq    %rsp, %rbp
    pushq   %r14
    pushq   %rbx
    pushq   %r12
    pushq   %r13
    pushq   %r15
    subq    $8, %rsp
    movq    $0, (%rsp)
    movq    %rdi, %r11              # %r11 = JIT entry
    movq    %rsi, %r14              # %r14 = context_t*
    movq    %rcx, %r15              # %r15 = transient route word
    movq    %rdx, %rdi              # script arg0 = a
    xorl    %esi, %esi
    xorl    %edx, %edx
    xorl    %ecx, %ecx
    xorl    %r8d, %r8d
    xorl    %r9d, %r9d
    pxor    %xmm0, %xmm0
    pxor    %xmm1, %xmm1
    pxor    %xmm2, %xmm2
    pxor    %xmm3, %xmm3
    pxor    %xmm4, %xmm4
    pxor    %xmm5, %xmm5
    pxor    %xmm6, %xmm6
    pxor    %xmm7, %xmm7
    xorl    %eax, %eax
    callq   *%r11
    xorq    %r15, %r15
    addq    $8, %rsp
    popq    %r15
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %r14
    popq    %rbp
    retq
    .size ember_keyed_i64_thunk, .-ember_keyed_i64_thunk

    .p2align 4
    .globl ember_keyed_i64_i64_thunk
    .type ember_keyed_i64_i64_thunk, @function
ember_keyed_i64_i64_thunk:
    endbr64
    pushq   %rbp
    movq    %rsp, %rbp
    pushq   %r14
    pushq   %rbx
    pushq   %r12
    pushq   %r13
    pushq   %r15
    subq    $8, %rsp
    movq    $0, (%rsp)
    movq    %rdi, %r11              # %r11 = JIT entry
    movq    %rsi, %r14              # %r14 = context_t*
    movq    %r8, %r15               # %r15 = transient route word
    movq    %rdx, %rdi              # script arg0 = a
    movq    %rcx, %rsi              # script arg1 = b
    xorl    %edx, %edx
    xorl    %ecx, %ecx
    xorl    %r8d, %r8d
    xorl    %r9d, %r9d
    pxor    %xmm0, %xmm0
    pxor    %xmm1, %xmm1
    pxor    %xmm2, %xmm2
    pxor    %xmm3, %xmm3
    pxor    %xmm4, %xmm4
    pxor    %xmm5, %xmm5
    pxor    %xmm6, %xmm6
    pxor    %xmm7, %xmm7
    xorl    %eax, %eax
    callq   *%r11
    xorq    %r15, %r15
    addq    $8, %rsp
    popq    %r15
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %r14
    popq    %rbp
    retq
    .size ember_keyed_i64_i64_thunk, .-ember_keyed_i64_i64_thunk

    // ─── Keyed re-entry thunks (SysV AMD64) ─────────────────────────────────
    .p2align 4
    .globl ember_keyed_reentry_void_thunk
    .type ember_keyed_reentry_void_thunk, @function
ember_keyed_reentry_void_thunk:
    endbr64
    pushq   %rbp
    movq    %rsp, %rbp
    pushq   %r14
    pushq   %rbx
    pushq   %r12
    pushq   %r13
    pushq   %r15
    subq    $8, %rsp
    movq    $0, (%rsp)
    movq    %rdi, %r11
    movq    %rsi, %r14
    movq    %rdx, %r15
    xorl    %edi, %edi
    xorl    %esi, %esi
    xorl    %edx, %edx
    xorl    %ecx, %ecx
    xorl    %r8d, %r8d
    xorl    %r9d, %r9d
    pxor    %xmm0, %xmm0
    pxor    %xmm1, %xmm1
    pxor    %xmm2, %xmm2
    pxor    %xmm3, %xmm3
    pxor    %xmm4, %xmm4
    pxor    %xmm5, %xmm5
    pxor    %xmm6, %xmm6
    pxor    %xmm7, %xmm7
    xorl    %eax, %eax
    callq   *%r11
    xorq    %r15, %r15
    addq    $8, %rsp
    popq    %r15
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %r14
    popq    %rbp
    retq
    .size ember_keyed_reentry_void_thunk, .-ember_keyed_reentry_void_thunk

    .p2align 4
    .globl ember_keyed_reentry_i64_thunk
    .type ember_keyed_reentry_i64_thunk, @function
ember_keyed_reentry_i64_thunk:
    endbr64
    pushq   %rbp
    movq    %rsp, %rbp
    pushq   %r14
    pushq   %rbx
    pushq   %r12
    pushq   %r13
    pushq   %r15
    subq    $8, %rsp
    movq    $0, (%rsp)
    movq    %rdi, %r11
    movq    %rsi, %r14
    movq    %rcx, %r15
    movq    %rdx, %rdi
    xorl    %esi, %esi
    xorl    %edx, %edx
    xorl    %ecx, %ecx
    xorl    %r8d, %r8d
    xorl    %r9d, %r9d
    pxor    %xmm0, %xmm0
    pxor    %xmm1, %xmm1
    pxor    %xmm2, %xmm2
    pxor    %xmm3, %xmm3
    pxor    %xmm4, %xmm4
    pxor    %xmm5, %xmm5
    pxor    %xmm6, %xmm6
    pxor    %xmm7, %xmm7
    xorl    %eax, %eax
    callq   *%r11
    xorq    %r15, %r15
    addq    $8, %rsp
    popq    %r15
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %r14
    popq    %rbp
    retq
    .size ember_keyed_reentry_i64_thunk, .-ember_keyed_reentry_i64_thunk

    .p2align 4
    .globl ember_keyed_reentry_i64_i64_thunk
    .type ember_keyed_reentry_i64_i64_thunk, @function
ember_keyed_reentry_i64_i64_thunk:
    endbr64
    pushq   %rbp
    movq    %rsp, %rbp
    pushq   %r14
    pushq   %rbx
    pushq   %r12
    pushq   %r13
    pushq   %r15
    subq    $8, %rsp
    movq    $0, (%rsp)
    movq    %rdi, %r11
    movq    %rsi, %r14
    movq    %r8, %r15
    movq    %rdx, %rdi
    movq    %rcx, %rsi
    xorl    %edx, %edx
    xorl    %ecx, %ecx
    xorl    %r8d, %r8d
    xorl    %r9d, %r9d
    pxor    %xmm0, %xmm0
    pxor    %xmm1, %xmm1
    pxor    %xmm2, %xmm2
    pxor    %xmm3, %xmm3
    pxor    %xmm4, %xmm4
    pxor    %xmm5, %xmm5
    pxor    %xmm6, %xmm6
    pxor    %xmm7, %xmm7
    xorl    %eax, %eax
    callq   *%r11
    xorq    %r15, %r15
    addq    $8, %rsp
    popq    %r15
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %r14
    popq    %rbp
    retq
    .size ember_keyed_reentry_i64_i64_thunk, .-ember_keyed_reentry_i64_i64_thunk

    .section .note.GNU-stack,"",@progbits

#endif // __linux__ && __x86_64__
