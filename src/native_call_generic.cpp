// See native_call_generic.hpp.
#include "native_call_generic.hpp"

#include <cstring>

#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__)) && !defined(__EMSCRIPTEN__) && \
    (defined(__GNUC__) || defined(__clang__))
#define EMBER_GENERIC_CALL 1
#endif

#if defined(EMBER_GENERIC_CALL)

// extern "C" void ember_generic_call_tramp(void* fn, const uint64_t* iregs, const uint64_t* fregs,
//                                          const uint64_t* stk, size_t nstk, uint64_t* out);
// iregs: the integer argument registers (6 on x86-64, 8 on AArch64); fregs: 8 vector registers (the low 64 bits);
// stk: nstk 8-byte words copied to the stack in order; out[0] = integer result, out[1] = vector result (low 64 bits).
extern "C" void ember_generic_call_tramp(void*, const uint64_t*, const uint64_t*, const uint64_t*, size_t, uint64_t*);

#if defined(__x86_64__)
__asm__(
    ".pushsection .text\n"
    ".globl ember_generic_call_tramp\n"
    ".hidden ember_generic_call_tramp\n"
    ".type ember_generic_call_tramp,@function\n"
    "ember_generic_call_tramp:\n"
    "  .cfi_startproc\n"
    "  push %rbp\n"
    "  .cfi_def_cfa_offset 16\n"
    "  .cfi_offset 6, -16\n"
    "  mov %rsp, %rbp\n"
    "  .cfi_def_cfa_register 6\n"
    "  push %rbx\n"
    "  .cfi_offset 3, -24\n"
    "  push %r12\n"
    "  .cfi_offset 12, -32\n"
    "  mov %r9, %rbx\n"          // out
    "  mov %rdi, %r10\n"         // fn
    "  mov %rsi, %r11\n"         // iregs
    "  mov %rdx, %rax\n"         // fregs
    "  mov %rcx, %r12\n"         // stk
    "  mov %r8, %rcx\n"
    "  add $1, %rcx\n"
    "  and $-2, %rcx\n"
    "  shl $3, %rcx\n"
    "  sub %rcx, %rsp\n"         // an even number of words: rsp stays 16-aligned
    "  xor %ecx, %ecx\n"
    "1:\n"
    "  cmp %r8, %rcx\n"
    "  jae 2f\n"
    "  mov (%r12,%rcx,8), %rdx\n"
    "  mov %rdx, (%rsp,%rcx,8)\n"
    "  inc %rcx\n"
    "  jmp 1b\n"
    "2:\n"
    "  movq 0(%rax), %xmm0\n"
    "  movq 8(%rax), %xmm1\n"
    "  movq 16(%rax), %xmm2\n"
    "  movq 24(%rax), %xmm3\n"
    "  movq 32(%rax), %xmm4\n"
    "  movq 40(%rax), %xmm5\n"
    "  movq 48(%rax), %xmm6\n"
    "  movq 56(%rax), %xmm7\n"
    "  mov 0(%r11), %rdi\n"
    "  mov 8(%r11), %rsi\n"
    "  mov 16(%r11), %rdx\n"
    "  mov 24(%r11), %rcx\n"
    "  mov 32(%r11), %r8\n"
    "  mov 40(%r11), %r9\n"
    "  mov $8, %eax\n"           // vector registers used (an upper bound; matters only for a variadic callee)
    "  call *%r10\n"
    "  mov %rax, (%rbx)\n"
    "  movq %xmm0, 8(%rbx)\n"
    "  lea -16(%rbp), %rsp\n"
    "  pop %r12\n"
    "  pop %rbx\n"
    "  pop %rbp\n"
    "  .cfi_def_cfa 7, 8\n"
    "  ret\n"
    "  .cfi_endproc\n"
    ".size ember_generic_call_tramp, .-ember_generic_call_tramp\n"
    ".popsection\n");
namespace { constexpr size_t kIntRegs = 6; }
#else  // __aarch64__
__asm__(
    ".pushsection .text\n"
    ".globl ember_generic_call_tramp\n"
    ".hidden ember_generic_call_tramp\n"
    ".type ember_generic_call_tramp,%function\n"
    "ember_generic_call_tramp:\n"
    "  .cfi_startproc\n"
    "  stp x29, x30, [sp, #-48]!\n"
    "  .cfi_def_cfa_offset 48\n"
    "  .cfi_offset 29, -48\n"
    "  .cfi_offset 30, -40\n"
    "  mov x29, sp\n"
    "  .cfi_def_cfa_register 29\n"
    "  stp x19, x20, [sp, #16]\n"
    "  .cfi_offset 19, -32\n"
    "  .cfi_offset 20, -24\n"
    "  str x21, [sp, #32]\n"
    "  .cfi_offset 21, -16\n"
    "  mov x19, x5\n"            // out
    "  mov x20, x0\n"            // fn
    "  mov x21, x1\n"            // iregs
    "  add x9, x4, #1\n"
    "  bic x9, x9, #1\n"
    "  lsl x9, x9, #3\n"
    "  sub sp, sp, x9\n"         // an even number of words: sp stays 16-aligned
    "  mov x10, #0\n"
    "1:\n"
    "  cmp x10, x4\n"
    "  b.hs 2f\n"
    "  ldr x11, [x3, x10, lsl #3]\n"
    "  str x11, [sp, x10, lsl #3]\n"
    "  add x10, x10, #1\n"
    "  b 1b\n"
    "2:\n"
    "  ldp d0, d1, [x2]\n"
    "  ldp d2, d3, [x2, #16]\n"
    "  ldp d4, d5, [x2, #32]\n"
    "  ldp d6, d7, [x2, #48]\n"
    "  ldp x0, x1, [x21]\n"
    "  ldp x2, x3, [x21, #16]\n"
    "  ldp x4, x5, [x21, #32]\n"
    "  ldp x6, x7, [x21, #48]\n"
    "  blr x20\n"
    "  str x0, [x19]\n"
    "  str d0, [x19, #8]\n"
    "  mov sp, x29\n"
    "  ldp x19, x20, [sp, #16]\n"
    "  ldr x21, [sp, #32]\n"
    "  ldp x29, x30, [sp], #48\n"
    "  .cfi_def_cfa 31, 0\n"
    "  ret\n"
    "  .cfi_endproc\n"
    ".size ember_generic_call_tramp, .-ember_generic_call_tramp\n"
    ".popsection\n");
namespace { constexpr size_t kIntRegs = 8; }
#endif

namespace ember {

bool native_call_generic_available() { return true; }

bool native_call_generic(void* fn, const GenArg* args, size_t n, GenRetK ret, GenRet& out) {
    if (n > kGenericNativeMaxArgs || !fn) return false;
    uint64_t iregs[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    uint64_t fregs[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    uint64_t stk[kGenericNativeMaxArgs];
    size_t ni = 0, nf = 0, ns = 0;
    // Both conventions give each argument the next free register of its class and, when the class is used up, the
    // next 8-byte stack word (a 32-bit float or a pointer takes a whole word on the stack; the value sits in the
    // low bytes). Whole numbers and floats do not share a counter.
    for (size_t i = 0; i < n; ++i) {
        const GenArg& a = args[i];
        if (a.k == GenArgK::Int) {
            if (ni < kIntRegs) iregs[ni++] = a.bits; else stk[ns++] = a.bits;
        } else {
            const uint64_t w = a.k == GenArgK::F32 ? (a.bits & 0xffffffffu) : a.bits;
            if (nf < 8) fregs[nf++] = w; else stk[ns++] = w;
        }
    }
    uint64_t res[2] = {0, 0};
    ember_generic_call_tramp(fn, iregs, fregs, stk, ns, res);
    out = GenRet{};
    switch (ret) {
        case GenRetK::Void: break;
        case GenRetK::Int: out.i = res[0]; break;
        case GenRetK::F32: { uint32_t b = uint32_t(res[1]); float f; std::memcpy(&f, &b, 4); out.f = double(f); break; }
        case GenRetK::F64: std::memcpy(&out.f, &res[1], 8); break;
    }
    return true;
}

}  // namespace ember

#else

namespace ember {
bool native_call_generic_available() { return false; }
bool native_call_generic(void*, const GenArg*, size_t, GenRetK, GenRet&) { return false; }
}  // namespace ember

#endif
