// Hardware denormal flushing guard, shared by the VST3 processor and the filter lab.
// Enables FTZ + DAZ on x86-64 (MXCSR |= 0x8040) and FZ on ARM64 (FPCR |= 1<<24),
// restoring the caller's exact FP control register on scope exit.
#pragma once

#include <cstdint>

#if defined(__x86_64__) || defined(_M_X64) || defined(__SSE__)
#include <xmmintrin.h>
#endif

namespace EmberVst3 {

struct ScopedDenormalDisabler {
#if defined(__x86_64__) || defined(_M_X64) || defined(__SSE__)
    unsigned int saved_mxcsr {0};
    ScopedDenormalDisabler() noexcept {
        saved_mxcsr = _mm_getcsr();
        _mm_setcsr(saved_mxcsr | 0x8040u);
    }
    ~ScopedDenormalDisabler() noexcept {
        _mm_setcsr(saved_mxcsr);
    }
#elif defined(__aarch64__) || defined(_M_ARM64)
    std::uint64_t saved_fpcr {0};
    ScopedDenormalDisabler() noexcept {
        std::uint64_t v = 0;
        __asm__ __volatile__("mrs %0, fpcr" : "=r"(v));
        saved_fpcr = v;
        v |= (1ULL << 24);
        __asm__ __volatile__("msr fpcr, %0" :: "r"(v));
    }
    ~ScopedDenormalDisabler() noexcept {
        __asm__ __volatile__("msr fpcr, %0" :: "r"(saved_fpcr));
    }
#else
    ScopedDenormalDisabler() noexcept = default;
    ~ScopedDenormalDisabler() noexcept = default;
#endif
    ScopedDenormalDisabler(const ScopedDenormalDisabler&) = delete;
    ScopedDenormalDisabler& operator=(const ScopedDenormalDisabler&) = delete;
};

} // namespace EmberVst3
