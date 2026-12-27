// load_workers.hpp - the per-function work of loading a cart (lowering, emission) on a few threads.
//
// for_each_on(threads, n, fn): calls fn(i) once for every i in [0, n), on the calling thread and up to threads - 1 helpers that live only for
// this call; it returns after the last one is done, so everything fn wrote is visible to the caller. Which thread takes which i, and when, is not
// defined: fn(i) must write only what belongs to i, and whoever needs an order reads the results in order afterwards. The result of a load must
// never depend on the number of threads.
//
// fn must not throw across a thread: an exception out of fn ends the run early and the call returns false (some i were never done). The caller
// then does the work again on its own thread, one after the other, and meets the same error there as if there had never been helpers (a helper's
// stack may also be smaller than the caller's, so a refusal of the depth guards on a helper says nothing about the cart).
// When no helper can be started (no thread, no memory for one), the calling thread does everything.
//
// for_each_on(threads, n, fn, own): the same, and `own()` runs once on the CALLING thread, beside the helpers, before the calling thread takes its
// share of the indexes. A helper has the stack the platform gives a new thread (512 KB on macOS, 2 MB on Linux when the limit is "unlimited"),
// the calling thread has the program's: work that is sized for the stack of the loading thread (the shaders of a cart) must be
// `own`, never an index. An exception out of `own` counts like one out of fn.
//
// The web build (EMBER_WASM_INTERP) has no threads: there the calling thread does everything.
#pragma once
#include <atomic>
#include <cstddef>
#include <exception>
#include <vector>

#if !defined(EMBER_WASM_INTERP) && !defined(__EMSCRIPTEN__)
#define EMBER_LOAD_HAS_THREADS 1
#include <thread>
#endif

namespace ember::console {

inline constexpr int kMaxLoadThreads = 8;

template <class F, class Own>
bool for_each_on(int threads, size_t n, F&& fn, Own&& own) {
    std::atomic<size_t> next{0};
    std::atomic<bool> failed{false};
    auto work = [&]() noexcept {
        try {
            for (;;) {
                const size_t i = next.fetch_add(1, std::memory_order_relaxed);
                if (i >= n || failed.load(std::memory_order_relaxed)) return;
                fn(i);
            }
        } catch (...) {
            failed.store(true, std::memory_order_relaxed);
        }
    };
#if defined(EMBER_LOAD_HAS_THREADS)
    if (threads > kMaxLoadThreads) threads = kMaxLoadThreads;
    std::vector<std::thread> helpers;
    if (threads > 1 && n > 1) {
        // No more threads on this machine (std::system_error) or no memory for one (std::bad_alloc): fewer helpers, or none. Nothing may leave
        // this function while a helper runs: a thread that is destroyed before it is joined ends the program. (The room is made first, so a
        // helper that cannot be started leaves the list as it was.)
        try {
            helpers.reserve(size_t(threads - 1));
            for (int t = 1; t < threads && size_t(t) < n; ++t) helpers.emplace_back(work);
        } catch (...) {
        }
    }
    try { own(); } catch (...) { failed.store(true, std::memory_order_relaxed); }
    work();
    for (std::thread& h : helpers) h.join();
#else
    (void)threads;
    try { own(); } catch (...) { failed.store(true, std::memory_order_relaxed); }
    work();
#endif
    return !failed.load(std::memory_order_relaxed);
}

template <class F>
bool for_each_on(int threads, size_t n, F&& fn) {
    return for_each_on(threads, n, static_cast<F&&>(fn), [] {});
}

}  // namespace ember::console
