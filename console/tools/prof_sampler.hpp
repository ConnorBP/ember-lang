// prof_sampler.hpp - a SIGPROF program-counter sampler for console_run --prof FILE (Linux only).
// 2 kHz of CPU time; the PCs, /proc/self/maps and the JIT code ranges go to FILE, and
// tools/perf/prof_symbolize.py turns them into a per-function profile (JIT functions by name, host code by
// symbol). The handler only stores a PC into a static array: no allocation, no stdio.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

#if defined(__linux__)
#include <signal.h>
#include <sys/time.h>
#include <ucontext.h>
#define EMBER_PROF_SUPPORTED 1
#endif

namespace prof {

#if defined(EMBER_PROF_SUPPORTED)
constexpr size_t kMaxSamples = size_t(1) << 19;
inline uintptr_t g_pcs[kMaxSamples];
inline volatile size_t g_n = 0;
inline bool g_on = false;

inline void handler(int, siginfo_t*, void* ucv) {
    const ucontext_t* u = static_cast<const ucontext_t*>(ucv);
#if defined(__x86_64__)
    const uintptr_t pc = uintptr_t(u->uc_mcontext.gregs[REG_RIP]);
#elif defined(__aarch64__)
    const uintptr_t pc = uintptr_t(u->uc_mcontext.pc);
#else
    const uintptr_t pc = 0;
#endif
    const size_t n = g_n;
    if (n < kMaxSamples) {
        g_pcs[n] = pc;
        g_n = n + 1;
    }
}
#endif

inline bool supported() {
#if defined(EMBER_PROF_SUPPORTED)
    return true;
#else
    return false;
#endif
}

inline void start() {
#if defined(EMBER_PROF_SUPPORTED)
    if (g_on) return;
    g_on = true;
    struct sigaction sa {};
    sa.sa_sigaction = handler;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGPROF, &sa, nullptr);
    itimerval it{};
    it.it_interval.tv_usec = 500;
    it.it_value.tv_usec = 500;
    setitimer(ITIMER_PROF, &it, nullptr);
#endif
}

// `jit_map` is "ADDR_HEX SIZE NAME" per line (the current module's JIT functions), written between MAPS and PCS.
inline bool stop_and_write(const std::string& path, const std::string& jit_map) {
#if defined(EMBER_PROF_SUPPORTED)
    if (!g_on) return false;
    itimerval it{};
    setitimer(ITIMER_PROF, &it, nullptr);
    g_on = false;
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) return false;
    std::fprintf(f, "MAPS\n");
    if (FILE* m = std::fopen("/proc/self/maps", "r")) {
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, m)) > 0) std::fwrite(buf, 1, n, f);
        std::fclose(m);
    }
    std::fprintf(f, "JIT\n%s", jit_map.c_str());
    std::fprintf(f, "PCS\n");
    for (size_t i = 0; i < g_n; ++i) std::fprintf(f, "%lx\n", static_cast<unsigned long>(g_pcs[i]));
    std::fclose(f);
    return true;
#else
    (void)path;
    (void)jit_map;
    return false;
#endif
}

}  // namespace prof
