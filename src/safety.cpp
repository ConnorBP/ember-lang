// safety.cpp — process-wide failsafes against unbounded RAM + runaway execution.
// See safety.hpp for the incident background + design.
#include "safety.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <atomic>
#include <string>
#if defined(_MSC_VER)
#  include <intrin.h>   // _AddressOfReturnAddress (current_sp)
#endif

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <psapi.h>
#elif defined(__APPLE__)
#  include <mach/mach.h>
#  include <pthread.h>
#  include <unistd.h>
#else
#  include <fstream>
#  include <string>
#  include <unistd.h>
#  if defined(__EMSCRIPTEN__)
#    include <emscripten/stack.h>
#  else
#    include <pthread.h>
#    if defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
#      include <pthread_np.h>
#    endif
#  endif
#endif

namespace ember::safety {

// ---- Process memory (RSS) failsafe -------------------------------------

size_t process_rss_kb() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    // K32GetProcessMemoryInfo is the modern name; GetProcessMemoryInfo is the
    // psapi forwarder. Either resolves to the same function on Win7+.
    if (GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        return static_cast<size_t>(pmc.WorkingSetSize) / 1024;
    }
    return 0;
#elif defined(__APPLE__)
    // macOS: mach_task_basic_info.resident_size is the resident set in bytes.
    // (task_info with TASK_BASIC_INFO is deprecated; MACH_TASK_BASIC_INFO is the
    // modern flavor.) plan_MACOS_ARM64.md Phase 0.
    mach_task_basic_info_data_t info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                  reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS) {
        return static_cast<size_t>(info.resident_size) / 1024;
    }
    return 0;
#else
    // Linux: /proc/self/statm field 1 = resident pages.
    std::ifstream f("/proc/self/statm");
    if (!f) return 0;
    size_t size_pages = 0, resident_pages = 0;
    f >> size_pages >> resident_pages;
    long ps = sysconf(_SC_PAGESIZE);
    if (ps <= 0) ps = 4096;
    return resident_pages * static_cast<size_t>(ps) / 1024;
#endif
}

static std::atomic<size_t> g_memory_limit_kb{ 2ull * 1024 * 1024 };  // 2 GiB default
// F101: the limit bounds RSS GROWTH since a baseline, not the absolute RSS of
// the whole process. The process RSS includes the embedding host's own
// working set (a DAW's sample libraries, a game's assets): measured against
// an absolute 2 GiB, a host already above 2 GiB was abort()ed on its first
// ember compile/finalize although ember itself had allocated almost nothing.
// The baseline is taken on the first check (or re-taken by
// set_memory_limit_kb). For a CLI / bench harness whose first check happens
// early (RSS a few MB) the limit is effectively the old absolute one; a
// harness that wants the reference point pinned at process start calls
// set_memory_limit_kb(...) first thing in main(). Consequence: the very first
// check only records the baseline (it can never fire), so a lone "pre-flight"
// check bounds nothing by itself — later checks bound growth since it.
// SIZE_MAX = no baseline taken yet.
static std::atomic<size_t> g_rss_baseline_kb{ SIZE_MAX };

static std::atomic<bool> g_failsafe_disabled{ false };
static std::atomic<MemoryFailsafeHandler> g_failsafe_handler{ nullptr };
void disable_memory_failsafe() { g_failsafe_disabled.store(true, std::memory_order_relaxed); }
bool memory_failsafe_disabled() { return g_failsafe_disabled.load(std::memory_order_relaxed); }
void set_memory_failsafe_handler(MemoryFailsafeHandler h) { g_failsafe_handler.store(h, std::memory_order_relaxed); }

void set_memory_limit_kb(size_t kb) {
    g_memory_limit_kb.store(kb, std::memory_order_relaxed);
    g_rss_baseline_kb.store(process_rss_kb(), std::memory_order_relaxed);
}
size_t memory_limit_kb()            { return g_memory_limit_kb.load(std::memory_order_relaxed); }

size_t memory_baseline_kb() {
    size_t b = g_rss_baseline_kb.load(std::memory_order_relaxed);
    return b == SIZE_MAX ? 0 : b;
}

void check_memory_limit() {
    if (g_failsafe_disabled.load(std::memory_order_relaxed)) return;  // a host opted out: never judge its memory
    size_t limit = g_memory_limit_kb.load(std::memory_order_relaxed);
    if (limit == 0) return;  // disabled
    size_t rss = process_rss_kb();
    if (rss == 0) return;    // RSS unavailable on this platform: never abort blind
    size_t base = g_rss_baseline_kb.load(std::memory_order_relaxed);
    if (base == SIZE_MAX) {
        // First measurement: this is the baseline (first writer wins).
        size_t expected = SIZE_MAX;
        if (g_rss_baseline_kb.compare_exchange_strong(expected, rss, std::memory_order_relaxed))
            base = rss;
        else
            base = expected;
    }
    const size_t growth = rss > base ? rss - base : 0;
    if (growth > limit) {
        if (MemoryFailsafeHandler h = g_failsafe_handler.load(std::memory_order_relaxed)) {
            h(growth, base, rss, limit);
            return;
        }
        std::fprintf(stderr,
            "\n*** SAFETY FAILSAFE: process RSS grew %zu KB since baseline %zu KB "
            "(now %zu KB), exceeding the limit %zu KB. "
            "Aborting to prevent host freeze (unbounded memory growth). ***\n",
            growth, base, rss, limit);
        std::fflush(stderr);
        std::abort();
    }
}

// ---- Recursion depth failsafe (compiler) -------------------------------

DepthLimitExceeded::DepthLimitExceeded(const char* ctx)
    : std::runtime_error(std::string("compilation aborted: recursion depth exceeded in ") + ctx) {}

// ---- Native stack headroom failsafe -------------------------------------

namespace {

struct StackBounds {
    uintptr_t low = 0;   // lowest usable address (stack grows down)
    uintptr_t high = 0;  // highest address (stack base)
    size_t reserve = 0;  // headroom that must remain
    bool known = false;
};

StackBounds query_stack_bounds() {
    StackBounds b;
#if defined(__EMSCRIPTEN__)
    b.low  = static_cast<uintptr_t>(emscripten_stack_get_end());
    b.high = static_cast<uintptr_t>(emscripten_stack_get_base());
    b.known = b.high > b.low;
#elif defined(_WIN32)
    // The thread's stack is one reserved region: AllocationBase is its lowest
    // address. The guard page(s) just above it are not usable; the reserve
    // covers them.
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(&mbi, &mbi, sizeof(mbi))) {
        b.low = reinterpret_cast<uintptr_t>(mbi.AllocationBase);
        // Upper bound (stack base) from the TIB.
        NT_TIB* tib = reinterpret_cast<NT_TIB*>(NtCurrentTeb());
        b.high = reinterpret_cast<uintptr_t>(tib->StackBase);
        b.known = b.high > b.low;
    }
#elif defined(__APPLE__)
    pthread_t self = pthread_self();
    uintptr_t top = reinterpret_cast<uintptr_t>(pthread_get_stackaddr_np(self));
    size_t sz = pthread_get_stacksize_np(self);
    if (top && sz && top > sz) {
        b.high = top;
        b.low = top - sz;
        b.known = true;
    }
#elif defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
    pthread_attr_t attr;
#  if defined(__linux__)
    int rc = pthread_getattr_np(pthread_self(), &attr);
#  else
    pthread_attr_init(&attr);
    int rc = pthread_attr_get_np(pthread_self(), &attr);
#  endif
    if (rc == 0) {
        void* addr = nullptr; size_t sz = 0;
        if (pthread_attr_getstack(&attr, &addr, &sz) == 0 && addr && sz) {
            b.low = reinterpret_cast<uintptr_t>(addr);
            b.high = b.low + sz;
            b.known = true;
        }
        pthread_attr_destroy(&attr);
    }
#endif
    if (b.known) {
        size_t total = b.high - b.low;
        // ASan and unoptimized builds inflate recursive frontend frames (e.g.
        // Checker::check_expr is 47.5 KB at -O0), so double the unwinding reserve.
#if defined(__SANITIZE_ADDRESS__)
        constexpr size_t kReserve = 256 * 1024;
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer)
        constexpr size_t kReserve = 256 * 1024;
#  elif !defined(__OPTIMIZE__)
        constexpr size_t kReserve = 256 * 1024;
#  else
        constexpr size_t kReserve = 128 * 1024;
#  endif
#elif !defined(__OPTIMIZE__)
        constexpr size_t kReserve = 256 * 1024;
#else
        constexpr size_t kReserve = 128 * 1024;
#endif
        b.reserve = total >= 4 * kReserve ? kReserve : total / 4;
    }
    return b;
}

thread_local bool       t_bounds_init = false;
thread_local StackBounds t_bounds;

inline const StackBounds& stack_bounds() {
    if (!t_bounds_init) { t_bounds = query_stack_bounds(); t_bounds_init = true; }
    return t_bounds;
}

// The CURRENT FRAME's address on the thread's real stack. Not the address of
// a local: under ASan with stack-use-after-return detection (the default on
// Linux clang) locals live on a heap "fake stack", so &local falls outside the
// thread's stack bounds, stack_exhausted() reported "unknown" and the frontend
// recursed until a real stack overflow (fuzz_compile, CI 2026-12-01).
inline uintptr_t current_sp() {
#if defined(__GNUC__) || defined(__clang__)
    return reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
#elif defined(_MSC_VER)
    return reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
#else
    volatile char probe = 0;
    return reinterpret_cast<uintptr_t>(&probe);
#endif
}

} // namespace

size_t stack_headroom_bytes() {
    const StackBounds& b = stack_bounds();
    if (!b.known) return SIZE_MAX;
    uintptr_t sp = current_sp();
    // Not on the thread's native stack (coroutine / private stack): unknown.
    if (sp <= b.low || sp > b.high) return SIZE_MAX;
    return static_cast<size_t>(sp - b.low);
}

uintptr_t script_stack_floor(size_t frame_slack) {
    const StackBounds& b = stack_bounds();
    if (!b.known) return 0;
    uintptr_t sp = current_sp();
    if (sp <= b.low || sp > b.high) return 0;
    const size_t total = b.high - b.low;
    if (frame_slack > total / 3) frame_slack = total / 3;
    const uintptr_t floor = b.low + b.reserve + frame_slack;
    return floor;   // sp may already be below it: the next DepthCheck then traps StackOverflow, cleanly
}

#if defined(__GNUC__) || defined(__clang__)
__thread StackFineRange t_stack_fine;   // zero: nothing is known yet
#endif

bool stack_exhausted_slow() {
    const StackBounds& b = stack_bounds();
    if (!b.known) return false;
#if defined(__GNUC__) || defined(__clang__)
    if (t_stack_fine.size == 0 && b.high - b.low > b.reserve) t_stack_fine = {b.low + b.reserve, b.high - b.low - b.reserve};
#endif
    uintptr_t sp = current_sp();
    if (sp <= b.low || sp > b.high) return false;
    return static_cast<size_t>(sp - b.low) < b.reserve;
}

void check_stack(const char* context) {
    if (stack_exhausted()) throw DepthLimitExceeded(context);
}

void throw_depth(const char* context) { throw DepthLimitExceeded(context); }

// ---- Wall-clock deadline (harness loops) --------------------------------

bool deadline_expired(TimePoint start, uint64_t timeout_ms) {
    if (timeout_ms == 0) return false;
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now() - start).count();
    return static_cast<uint64_t>(elapsed) >= timeout_ms;
}

} // namespace ember::safety
