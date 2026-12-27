// safety.hpp — process-wide failsafes against unbounded RAM growth + runaway execution.
//
// BACKGROUND: a benchmark/verification harness caused an unbounded RAM leak +
// CPU runaway that hard-froze the host machine. The root cause was JIT/VM
// execution with no effective memory ceiling and no execution deadline. This
// module provides the hard failsafes that were missing:
//
//   1. process_rss_kb()         — cross-platform resident-set measurement.
//   2. check_memory_limit()     — instant-fail (abort) if RSS GROWTH since a
//                                  baseline exceeds a safe max (process-wide).
//                                  Called from GcHeap::alloc, harness loops, compiler.
//   3. DepthGuard               — RAII recursion-depth cap (throws on overflow).
//                                  Used by compiler recursive walks (codegen/sema/etc).
//   4. deadline_expired()       — wall-clock timeout check for harness loops.
//
// These are deliberately CHEAP and SAFE to call from hot paths. The memory
// check is one OS query (~1us); the depth guard is one int increment. Neither
// changes program semantics — they only stop runaway execution BEFORE it
// freezes the machine. A process that hits a limit fails fast with a clear
// diagnostic instead of consuming all RAM/CPU until a hard freeze.
//
// This is the "safe max failsafe which instant-fails the app" the incident
// post-mortem mandated, present in BOTH the harnesses AND the compiler/VM.
#pragma once
#include <cstdint>
#include <cstddef>
#include <chrono>
#include <stdexcept>

namespace ember::safety {

// ---- Process memory (RSS) failsafe -------------------------------------

// Returns the current process resident-set size in KB, or 0 if unavailable.
// Cross-platform: Windows uses GetProcessMemoryInfo (psapi); Linux reads
// /proc/self/statm; macOS uses mach_task_basic_info (TODO if ever ported).
size_t process_rss_kb();

// Set/get the global hard memory limit in KB. The limit bounds the GROWTH of
// process RSS since a baseline (NOT the absolute RSS, which includes the
// embedding host's own working set): if RSS - baseline exceeds the limit,
// check_memory_limit() prints a diagnostic to stderr and calls std::abort()
// (instant fail — no unwind, no freeze). 0 disables the check.
// The baseline is the RSS at the first check_memory_limit() call, or at the
// most recent set_memory_limit_kb() call (which re-baselines).
// Default: 2 GiB (2097152 KB) of growth — generous for legitimate
// compilation/bench work, but catches unbounded growth before it exhausts
// host RAM.
//
// EMBEDDERS: this is a process-global, harness-oriented failsafe that
// abort()s the WHOLE process (it is NOT a recoverable trap). Library code
// calls it from alloc_executable (finalize / hot reload / call_raw stubs),
// the pass pipeline and GC heap growth. A host that must never be killed by
// it — or whose own memory may legitimately grow by > 2 GiB while ember is
// loaded — should call set_memory_limit_kb(0) (disable) or a host-sized
// value at startup. The limit is shared by every engine in the process.
void   set_memory_limit_kb(size_t kb);
size_t memory_limit_kb();
// The RSS baseline (KB) growth is measured against; 0 = not yet taken.
size_t memory_baseline_kb();

// Check RSS growth against the limit. If exceeded, prints + aborts. No-op if
// the limit is 0 or RSS is unavailable. Safe to call from any thread
// including JIT-native re-entry. This is the HARD failsafe: it never returns
// if the limit is breached.
void   check_memory_limit();

// ---- Host opt-in: turn the RSS failsafe off, or replace what it does ----
// A program that embeds the library inside someone else's process (a plugin in a
// music host, a game engine) must not have its memory judged or its process
// aborted. Both calls are opt-in; the default (abort on > limit growth) is
// unchanged for command-line tools and the console.
//
// disable_memory_failsafe(): permanent for this process. check_memory_limit()
// returns at once without even reading RSS, and set_memory_limit_kb() can no
// longer turn it back on. Safe to call from any thread, any number of times.
void   disable_memory_failsafe();
bool   memory_failsafe_disabled();
// Replace the abort. If a handler is set and the limit is breached,
// check_memory_limit() calls it (growth_kb, baseline_kb, rss_kb, limit_kb) and
// returns normally instead of printing and aborting. Pass nullptr to restore
// the default. Not called when the failsafe is disabled.
using MemoryFailsafeHandler = void (*)(size_t growth_kb, size_t baseline_kb, size_t rss_kb, size_t limit_kb);
void   set_memory_failsafe_handler(MemoryFailsafeHandler h);

// ---- Recursion depth failsafe (compiler) -------------------------------

// Thrown by DepthGuard when a compile-time recursion depth limit is exceeded.
// The compiler top-level catches this and reports a fatal "compilation
// aborted: recursion depth exceeded" error instead of overflowing the C++
// stack. This prevents the deep-left-skewed-AST stack-overflow path the audit
// identified (flat binary/f-string chains bypass the parser depth guard and
// blow the stack in sema/codegen).
struct DepthLimitExceeded : std::runtime_error {
    explicit DepthLimitExceeded(const char* ctx);
};

// ---- Native stack headroom failsafe -------------------------------------
//
// A level count alone is not a stack-overflow guard: the compiler's recursive
// walkers have very different frame sizes (sema's check_expr frame is several
// KB in Release builds), and the host may compile on a thread with a small
// stack (512 KB secondary threads on macOS, 1 MB on Windows). These helpers
// measure the ACTUAL remaining stack of the current thread so recursive
// walkers can bail out with a clean error before the guard page is hit.

// Bytes between the current stack position and the lowest usable address of
// the current thread's stack (SIZE_MAX if the bounds are unknown on this
// platform, or if the current stack pointer is not on the thread's native
// stack, e.g. a coroutine / private mmap'd stack).
size_t stack_headroom_bytes();

// The lowest address a script frame may start at on the current thread's native
// stack (context_t::stack_limit), keeping `frame_slack` bytes for the frame the
// check protects and the natives under it, besides the reserve the frontend's
// guards keep. 0 when the bounds are unknown or the stack pointer is not on the
// thread's stack (a coroutine / private stack): no byte check there. On a small
// stack the slack shrinks to a third of the stack, so the entry frame can run.
uintptr_t script_stack_floor(size_t frame_slack);

// True when stack_headroom_bytes() has fallen below the reserve kept for
// unwinding + non-recursive callees (128 KB, or a quarter of the thread's
// stack when the stack is smaller than 512 KB). Cheap: one thread_local
// read + compare after the first call on a thread.
bool stack_exhausted_slow();

// Set by stack_exhausted_slow() once the bounds of this thread's stack are known: the stack addresses at which it answers no. Empty before.
struct StackFineRange { uintptr_t low, size; };
#if defined(__GNUC__) || defined(__clang__)
extern __thread StackFineRange t_stack_fine;   // (__thread: a plain load; a thread_local of another file is read through a call)
#endif

// This runs at every step of every recursive walk of the frontend: one compare when all is well.
inline bool stack_exhausted() {
#if defined(__GNUC__) || defined(__clang__)
    if (reinterpret_cast<uintptr_t>(__builtin_frame_address(0)) - t_stack_fine.low < t_stack_fine.size) return false;
#endif
    return stack_exhausted_slow();
}

// Throws DepthLimitExceeded(context) if stack_exhausted().
void check_stack(const char* context);

// Clamp a recursion-level limit to what the current target can afford.
// On WebAssembly (Emscripten) the binding limit is the JS engine's NATIVE
// stack, which holds every wasm call frame plus the JS invoke_* trampolines
// Emscripten's exception handling inserts per call. That stack is invisible to
// wasm code (stack_exhausted() only sees Emscripten's linear-memory shadow
// stack), so a level cap is the only guard: under node's default stack the
// sema prepass overflowed between 400 and 800 levels and aborted the whole
// runtime. Native targets return `max_depth` unchanged.
inline int platform_depth_cap(int max_depth) {
#if defined(__EMSCRIPTEN__)
    constexpr int kWasmMaxRecursionDepth = 256;
    return max_depth < kWasmMaxRecursionDepth ? max_depth : kWasmMaxRecursionDepth;
#else
    return max_depth;
#endif
}

[[noreturn]] void throw_depth(const char* context);   // throws DepthLimitExceeded(context)

// RAII recursion-depth guard. Increments `counter` on construction; if it
// then exceeds `max`, OR the thread's native stack headroom is exhausted
// (see stack_exhausted), throws DepthLimitExceeded(context). Decrements on
// destruction. Usage:
//   int depth = 0;
//   void recurse() { safety::DepthGuard g(depth, 4000, "codegen::eval"); ... recurse(); }
struct DepthGuard {
    DepthGuard(int& counter, int max_depth, const char* context) : counter_(counter) {
        if (++counter_ > platform_depth_cap(max_depth) || stack_exhausted()) {
            --counter_;   // first, so that a catch and a retry see a balanced counter
            throw_depth(context);
        }
    }
    ~DepthGuard() { --counter_; }
    DepthGuard(const DepthGuard&) = delete;
    DepthGuard& operator=(const DepthGuard&) = delete;
private:
    int& counter_;
};

// ---- Wall-clock deadline (harness loops) --------------------------------

using Clock     = std::chrono::steady_clock;
using TimePoint = Clock::time_point;

inline TimePoint now() { return Clock::now(); }

// Returns true if `timeout_ms` have elapsed since `start`. timeout_ms == 0
// means no deadline (always false). Used by harness loops to bail out of a
// runaway iteration instead of spinning until CTest's coarse process timeout.
bool deadline_expired(TimePoint start, uint64_t timeout_ms);

} // namespace ember::safety
