// ext_coroutine.cpp - ember extension: coroutines with yield (#21).
// See ext_coroutine.hpp for the scope statement + correctness model.
//
// Red 8 (§6.7, §10.3): DUAL-HOMED coroutine state. The keyed path targets a
// SPECIFIC ModuleInstance's per-runtime state (inst.ext_state->coroutine) so
// two runtimes carry independent fiber registries (§10.3). §6.7: a suspended
// coroutine can retain machine registers in a fiber context; the keyed
// r15/generation invariant across a fiber yield/resume cannot yet be
// guaranteed, so coroutine_start in KEYED mode returns a TYPED unsupported-mode
// failure (§6.7 fail-closed). Layout-safety: the coroutine slot type is
// CoroutineRuntimeState::Coroutine, shared by both stores — no reinterpret_cast.
#include "ext_coroutine.hpp"
#include "ast.hpp"
#include "binding_builder.hpp"
#include "engine.hpp"
#include "context.hpp"
#include "module_instance.hpp"
#include "runtime_extension_state.hpp"
#include "hot_reload_domain.hpp"   // hot_reload_external_pin (F68)
#include "thin_ir.hpp"             // THIN_MAX_FRAME_BYTES (per-call stack bound)

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <sys/mman.h>       // mmap/munmap for the coroutine stack
#include <unistd.h>         // sysconf
#include <cstddef>
#endif

#include <atomic>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

using namespace ember;

namespace ember::ext_coroutine {

static constexpr int64_t TRAP_SENTINEL = INT64_MIN;

using Coroutine = CoroutineRuntimeState::Coroutine;

static std::recursive_mutex g_setup_mutex;
static context_t*           g_ctx           = nullptr;
static void*                g_dispatch_base = nullptr;
static int64_t              g_slot_count    = 0;
#if defined(_WIN32)
static void*                g_main_fiber    = nullptr;
#elif defined(__APPLE__)
// Phase 8: no fiber conversion on Darwin — the main thread's context is just
// the callee-saved regs saved on the first resume. g_initialized gates the
// natives (coroutine_init sets it).
static bool                 g_initialized   = false;
#endif

// ── Stack sizing (F95/F125) ────────────────────────────────────────────────
// The only runtime stack guard is the call-depth counter, so a coroutine
// stack must hold (depth limit - entry depth) x the largest frame a script
// call can push, plus native headroom, or deep recursion runs off the stack
// (SIGBUS on the guard / STATUS_STACK_OVERFLOW) instead of trapping
// StackOverflow. kFrameBoundBytes is the per-call worst case: ThinIR lowering
// hard-caps a lowered frame at 128 KiB (thin_lower MAX_LOWERED_FRAME_BYTES)
// plus prologue/call overhead. The stack is a lazily-committed VA reservation
// (only touched pages cost memory) and each coroutine's max_call_depth is
// clamped to entry depth + depth_budget (computed from the real stack size),
// so recursion traps StackOverflow with kNativeReserveBytes still free for
// the natives / trap stub / collector running at the deepest frame.
// R4: tied to the emitter-enforced ceiling (thin_ir.hpp); the AArch64
// emitter must enforce it too (cross-group request).
static constexpr size_t   kFrameBoundBytes    = size_t(THIN_MAX_FRAME_BYTES) + (size_t(4) << 10);
static constexpr size_t   kNativeReserveBytes = size_t(256) << 10;
static constexpr size_t   kCoroStackBytes     = size_t(64) << 20;   // VA reservation
// Guard region below each Darwin stack: a backstop only (the depth clamp keeps
// script frames kNativeReserveBytes above it); sized past one bounded frame.
static constexpr size_t   kCoroGuardBytes     = size_t(256) << 10;
// Live (started-or-pending, not finished) coroutines are capped so the VA
// reservations stay bounded (4096 x 64 MiB = 256 GiB of address space).
static constexpr int64_t  kMaxLiveCoroutines  = 4096;
static int64_t            g_live_coros        = 0;

static int32_t depth_budget_for(size_t usable_stack_bytes) {
    if (usable_stack_bytes <= kNativeReserveBytes) return 1;
    size_t frames = (usable_stack_bytes - kNativeReserveBytes) / kFrameBoundBytes;
    if (frames < 1) frames = 1;
    if (frames > size_t(INT32_MAX / 2)) frames = size_t(INT32_MAX / 2);
    return int32_t(frames);
}

// ── Thread confinement (F93/F96) ───────────────────────────────────────────
// Coroutines are confined to the OS thread that initialized the store (the
// host thread that runs g_ctx). Every native checks this BEFORE touching
// g_setup_mutex, so a thread_spawn worker (or the --tick thread) calling a
// coroutine native gets 0 immediately: it can neither block on the mutex the
// owner holds across a switch (a thread_join inside a coroutine body would
// otherwise deadlock the host), nor migrate a coroutine stack to another
// thread (thread_local g_current_coro / per-thread GC heap), nor (Windows)
// SwitchToFiber from a thread that is not a fiber.
static std::atomic<std::thread::id> g_owner_thread{};
static bool on_owner_thread() {
    return g_owner_thread.load(std::memory_order_acquire) == std::this_thread::get_id();
}

// ── Precise GC parked chains (F36/F46/F60/F62) ─────────────────────────────
// Head slot of the intrusive list of suspended coroutines' shadow-stack
// segments. g_ctx->gc_parked_chains points here (static storage, so a reset
// clears the list without touching any context). Only the owner thread links
// or unlinks nodes; only the owner thread's attached collector walks it.
static gc::GcParkedChain* g_parked_head = nullptr;

static void park_chain(Coroutine* co, gc::GcFrameRecord* head) {
    if (co->gc_parked_linked) return;
    co->gc_parked.head = head;
    co->gc_parked.prev = nullptr;
    co->gc_parked.next = g_parked_head;
    if (g_parked_head) g_parked_head->prev = &co->gc_parked;
    g_parked_head = &co->gc_parked;
    co->gc_parked_linked = true;
}
static void unpark_chain(Coroutine* co) {
    if (!co->gc_parked_linked) return;
    if (co->gc_parked.prev) co->gc_parked.prev->next = co->gc_parked.next;
    else g_parked_head = co->gc_parked.next;
    if (co->gc_parked.next) co->gc_parked.next->prev = co->gc_parked.prev;
    co->gc_parked = gc::GcParkedChain{};
    co->gc_parked_linked = false;
}

static thread_local Coroutine* g_current_coro = nullptr;

static void* resolve_entry(int64_t handle) {
    if (handle < 0) return nullptr;
    if (g_slot_count <= 0 || handle >= g_slot_count) return nullptr;
    if (!g_dispatch_base) return nullptr;
    auto* slots = static_cast<std::atomic<void*>*>(g_dispatch_base);
    return slots[size_t(handle)].load(std::memory_order_acquire);
}

static CoroutineRuntimeState* current_keyed_state() {
    ModuleInstance* rt = ember_current_keyed_runtime();
    if (!rt || !rt->ext_state) return nullptr;
    return &rt->ext_state->coroutine;
}

static std::vector<std::unique_ptr<Coroutine>> g_coros;
static std::vector<int64_t>                     g_coros_free;

static Coroutine* raw_slot(int64_t h) {
    if (h < 1 || h > int64_t(g_coros.size())) return nullptr;
    auto& c = g_coros[size_t(h - 1)];
    return (c && c->in_use) ? c.get() : nullptr;
}

struct SavedState {
    int64_t   budget_remaining;
    int32_t   call_depth;
    int32_t   max_call_depth;
    TrapReason last_trap;
    int32_t   catch_depth;
    int32_t   catch_pad;
    int64_t   thrown_value;
    bool      has_checkpoint;
    jmp_buf   checkpoint;
};

static void save_state(context_t* ctx, SavedState& s) {
    s.budget_remaining = ctx->budget_remaining;
    s.call_depth       = ctx->call_depth;
    s.max_call_depth   = ctx->max_call_depth;
    s.last_trap        = ctx->last_trap;
    s.catch_depth      = ctx->catch_depth;
    s.catch_pad        = ctx->_catch_pad;
    s.thrown_value     = ctx->thrown_value;
    s.has_checkpoint   = ctx->has_checkpoint;
    std::memcpy(s.checkpoint, ctx->checkpoint, sizeof(jmp_buf));
}

static void restore_state(context_t* ctx, const SavedState& s) {
    // budget_remaining is deliberately NOT restored: work done inside the
    // coroutine is charged to the shared budget. Restoring the pre-coroutine
    // value refunded it, so a script could run unbounded work by repeatedly
    // starting/finishing coroutines.
    ctx->call_depth       = s.call_depth;
    ctx->max_call_depth   = s.max_call_depth;
    ctx->last_trap        = s.last_trap;
    ctx->catch_depth      = s.catch_depth;
    ctx->_catch_pad       = s.catch_pad;
    ctx->thrown_value     = s.thrown_value;
    ctx->has_checkpoint   = s.has_checkpoint;
    std::memcpy(ctx->checkpoint, s.checkpoint, sizeof(jmp_buf));
}

// ─── per-side state isolation across a switch ─────────────────────────────
// The in-language catch stack (catch_depth + catch_bufs/catch_saved_call_depths),
// the host trap checkpoint, the call depth/limit and the precise-GC shadow-
// stack head live in the ONE shared context_t, but each side of a coroutine
// switch runs on its own stack. Each side therefore snapshots its own state
// (ContextSwitchState, runtime_extension_state.hpp: fixed storage inside the
// Coroutine object, never allocates — F187) before switching away and
// restores it when control comes back: co->resumer_state for whoever resumed
// the coroutine, co->self_state for the coroutine at a yield.

// First-entry setup shared by both trampolines: a fresh coroutine has no
// enclosing try/catch (a throw it does not handle must trap to the
// trampoline's checkpoint, not unwind into a resumer's handler on another
// stack); its shadow-stack segment starts at its bridge record (whose prev
// n_coroutine_next pointed at the resumer's head); and its depth limit is
// clamped to what its own stack can hold (F125).
static void coro_enter_fresh(Coroutine* co, context_t* ctx) {
    ctx->catch_depth = 0;
    ctx->gc_frame_head = &co->gc_bridge;
    const int64_t lim = int64_t(ctx->call_depth) + int64_t(co->depth_budget);
    if (lim < int64_t(ctx->max_call_depth)) ctx->max_call_depth = int32_t(lim);
}

// ─── Phase 8: Darwin ARM64 cooperative context switch (declaration) ────────
// Defined in src/darwin_arm64_ctx_switch.S. Saves `from`'s callee-saved GP
// regs + SP + LR, loads `to`'s, and `ret`s into `to`'s saved LR (the resume
// PC). See CoroCtx in runtime_extension_state.hpp for the layout.
#if defined(__APPLE__)
extern "C" void ember_ctx_switch(CoroCtx* from, CoroCtx* to) noexcept;
#endif

#if defined(__APPLE__)
// The first ember_ctx_switch into a fresh coroutine `ret`s into this C
// trampoline (its LR was set to this address at create time). It runs the
// JIT'd entry on the coroutine's private stack; on return it marks the
// coroutine done and switches back to whoever resumed it. A trap inside the
// entry longjmps to the setjmp checkpoint here (mirrors the Windows fiber
// trampoline). `co` is reached via the thread-local g_current_coro (set by
// n_coroutine_next before the switch) — the switch itself passes no args.
extern "C" void coro_trampoline_darwin() {
    Coroutine* co = g_current_coro;
    context_t* ctx = co->ctx;

    SavedState saved;
    save_state(ctx, saved);
    coro_enter_fresh(co, ctx);

    int64_t result  = 0;
    bool    trapped = false;
    int     reason  = 0;

    ctx->has_checkpoint = true;
    // EMBER_SETJMP resolves to setjmp on Darwin (context.hpp). The JIT'd trap
    // stub longjmps here on a recoverable trap; the checkpoint frame lives on
    // the coroutine's private stack, so the longjmp restores this frame's SP.
    if (EMBER_SETJMP(ctx->checkpoint)) {
        trapped = true;
        reason  = int(ctx->last_trap);
        ctx->has_checkpoint = false;
    } else {
        // Two-word thunk with a zero 2nd word: a body declared with more
        // integer params than the one arg reads 0 / the arg, never the
        // thunk's leftover context_t* (K5 info leak, R7).
        result = ember_call_i64_i64(co->entry, ctx, co->arg, 0);
        ctx->has_checkpoint = false;
    }

    restore_state(ctx, saved);

    co->yield_value  = trapped ? TRAP_SENTINEL : result;
    co->trapped      = trapped;
    co->trap_reason  = reason;
    co->done         = true;

    // Switch back to whoever resumed us (the main thread or an outer coroutine).
    // caller_ctx was saved by the resume's ember_ctx_switch; restoring it lands
    // back in n_coroutine_next right after its switch. After this we never
    // resume the trampoline (co->done), so std::terminate guards the tail.
    g_current_coro = co->caller_coro;
    ember_ctx_switch(&co->coro_ctx, &co->caller_ctx);
    std::terminate();
}
#endif

#if defined(_WIN32)
static void WINAPI coro_trampoline(PVOID lpParameter) {
    Coroutine* co = static_cast<Coroutine*>(lpParameter);
    context_t* ctx = co->ctx;

    SavedState saved;
    save_state(ctx, saved);
    coro_enter_fresh(co, ctx);

    int64_t result  = 0;
    bool    trapped = false;
    int     reason  = 0;

    ctx->has_checkpoint = true;
    // EMBER_SETJMP (not raw setjmp): the JIT'd trap stub longjmps via
    // EMBER_LONGJMP (__builtin_longjmp on MinGW), which expects a
    // __builtin_setjmp-format buffer. Raw setjmp + __builtin_longjmp is UB
    // and corrupts callee-saved state across the trap unwind (segfaults the
    // fiber). The macros in context.hpp resolve to the matching primitive.
    if (EMBER_SETJMP(ctx->checkpoint)) {
        trapped = true;
        reason  = int(ctx->last_trap);
        ctx->has_checkpoint = false;
    } else {
        // Two-word thunk with a zero 2nd word: a body declared with more
        // integer params than the one arg reads 0 / the arg, never the
        // thunk's leftover context_t* (K5 info leak, R7).
        result = ember_call_i64_i64(co->entry, ctx, co->arg, 0);
        ctx->has_checkpoint = false;
    }

    restore_state(ctx, saved);

    co->yield_value  = trapped ? TRAP_SENTINEL : result;
    co->trapped      = trapped;
    co->trap_reason  = reason;
    co->done         = true;

    void* caller = co->caller_fiber;
    g_current_coro = co->caller_coro;
    SwitchToFiber(caller);
    std::terminate();
}
#endif // _WIN32

// Registered (and lowered) as i64(i64); the result is discarded by the
// lowering but must be a defined value, so this returns 0 rather than void.
static int64_t n_coro_yield(int64_t value) {
    Coroutine* co = g_current_coro;   // thread_local: null on any non-coroutine thread
    if (!co) return 0;
    context_t* ctx = co->ctx;
    // Snapshot THIS coroutine's side (fixed storage, cannot fail — F187).
    co->self_state.save(ctx);
    // Detach our shadow-stack segment from the resumer's chain and publish it
    // as a parked chain: our frames stay rooted while suspended, and the
    // resumer's chain (restored by n_coroutine_next) no longer runs through
    // frames that are not on its stack.
    co->gc_bridge.prev = nullptr;
    park_chain(co, ctx->gc_frame_head);
    co->yield_value = value;
    Coroutine* prev = co->caller_coro;
    g_current_coro = prev;
    co->running = false;
#if defined(_WIN32)
    SwitchToFiber(co->caller_fiber);
#elif defined(__APPLE__)
    // Save THIS coroutine's state into coro_ctx and restore whoever resumed us
    // (caller_ctx) — `ret` lands back in the caller's n_coroutine_next. The
    // saved LR in coro_ctx resumes right here on the next coroutine_next.
    ember_ctx_switch(&co->coro_ctx, &co->caller_ctx);
#endif
    // Resumed (n_coroutine_next already unparked us and re-pointed the bridge
    // at the new resumer's head): reinstate our own catch stack, checkpoint,
    // depth limit and shadow-stack head.
    co->self_state.restore(ctx);
    return 0;
}

// Release a finished coroutine's stack + hot-reload pin (called on the
// resumer's stack after the final switch back; never on the coroutine's own).
static void retire_finished(Coroutine* co) {
    unpark_chain(co);
    co->gc_bridge.prev = nullptr;
#if defined(_WIN32)
    if (co->fiber) { DeleteFiber(co->fiber); co->fiber = nullptr; }
#elif defined(__APPLE__)
    if (co->stack && co->stack_size) {
        munmap(co->stack, co->stack_size);
        co->stack = nullptr;
        co->stack_size = 0;
    }
#endif
    if (co->reload_pin) { hot_reload_external_unpin(co->reload_pin); co->reload_pin = 0; }
    if (g_live_coros > 0) --g_live_coros;
}

extern "C" {

static int64_t n_coroutine_start(int64_t handle, int64_t arg) {
    if (CoroutineRuntimeState* ks = current_keyed_state()) {
        std::lock_guard<std::recursive_mutex> g(ks->setup_mutex);
        ks->last_start_status.ok = false;
        ks->last_start_status.unsupported_mode = true;
        ks->last_start_status.reason =
            "keyed coroutine start unsupported: r15/generation invariant across "
            "fiber yield/resume not yet guaranteed (§6.7 fail-closed)";
        return 0;
    }
    if (!on_owner_thread()) return 0;   // F93/F96: before touching the mutex
    std::lock_guard<std::recursive_mutex> guard(g_setup_mutex);
    if (!g_ctx || !g_dispatch_base || g_slot_count <= 0) return 0;
#if defined(_WIN32)
    if (!g_main_fiber || !IsThreadAFiber()) return 0;
#elif defined(__APPLE__)
    if (!g_initialized) return 0;
#endif
    if (g_live_coros >= kMaxLiveCoroutines) return 0;
    // F68: pin BEFORE resolving the entry, so any page this coroutine can ever
    // run is retired after the pin and stays mapped until done/reset.
    const uint64_t pin = hot_reload_external_pin();
    void* entry = resolve_entry(handle);
    if (!entry) { hot_reload_external_unpin(pin); return 0; }

    int64_t idx;
    Coroutine* raw;
    // Default-initialized (`new Coroutine`, not make_unique's value-init): the
    // two ~17 KiB switch snapshots stay untouched (uncommitted) until used.
    std::unique_ptr<Coroutine> fresh(new (std::nothrow) Coroutine);
    if (!fresh) { hot_reload_external_unpin(pin); return 0; }
    if (!g_coros_free.empty()) {
        idx = g_coros_free.back();
        g_coros_free.pop_back();
        g_coros[size_t(idx - 1)] = std::move(fresh);
        raw = g_coros[size_t(idx - 1)].get();
    } else {
        if (g_coros.size() >= (size_t(1) << 20)) { hot_reload_external_unpin(pin); return 0; }
        try {
            g_coros.push_back(std::move(fresh));
        } catch (...) { hot_reload_external_unpin(pin); return 0; }
        idx = int64_t(g_coros.size());
        raw = g_coros.back().get();
    }
    raw->reload_pin = pin;
    raw->owner = std::this_thread::get_id();
    raw->in_use   = true;
    raw->done     = false;
    raw->started  = false;
    raw->trapped  = false;
    raw->trap_reason = 0;
    raw->yield_value = 0;
    raw->entry    = entry;
    raw->ctx      = g_ctx;
    raw->arg      = arg;
    raw->caller_fiber = nullptr;
    raw->caller_coro  = nullptr;
    raw->running      = false;

    auto fail_slot = [&]() -> int64_t {
        raw->in_use = false;
        hot_reload_external_unpin(raw->reload_pin);
        raw->reload_pin = 0;
        g_coros[size_t(idx - 1)].reset();
        g_coros_free.push_back(idx);
        return 0;
    };
#if defined(_WIN32)
    // Reserve (not commit) kCoroStackBytes for the fiber stack: the OS commits
    // pages on touch and keeps its own guard page below.
    raw->fiber = CreateFiberEx(0, kCoroStackBytes, FIBER_FLAG_FLOAT_SWITCH,
                               coro_trampoline, raw);
    if (!raw->fiber) return fail_slot();
    raw->depth_budget = depth_budget_for(kCoroStackBytes);
#elif defined(__APPLE__)
    // Allocate a 16-byte-aligned private stack (mmap; a data stack, NOT MAP_JIT).
    // The initial SP is the 16-aligned TOP (stack grows down). The initial
    // ctx LR (regs[11]) = the trampoline, so the first ember_ctx_switch `ret`s
    // into coro_trampoline_darwin with SP = stack top. All other regs start
    // zero — the trampoline does not read callee-saved regs before it sets its
    // own frame. x18 is intentionally left untouched (Apple platform reg).
    size_t page = size_t(sysconf(_SC_PAGESIZE));
    size_t sz = kCoroStackBytes;
    if (sz % page) sz = (sz / page + 1) * page;   // round up to a page
    // A PROT_NONE guard region below the stack (stack grows down): running
    // off the bottom faults instead of silently writing into the adjacent
    // mapping. A backstop only — the depth clamp keeps script frames above
    // the native reserve (Windows fibers get a guard page from the OS).
    size_t guard_bytes = kCoroGuardBytes;
    if (guard_bytes % page) guard_bytes = (guard_bytes / page + 1) * page;
    const size_t usable = sz;
    sz += guard_bytes;
    void* stk = mmap(nullptr, sz, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANON, -1, 0);
    if (stk == MAP_FAILED || !stk ||
        mprotect(stk, guard_bytes, PROT_NONE) != 0) {
        if (stk != MAP_FAILED && stk) munmap(stk, sz);
        return fail_slot();
    }
    raw->stack      = stk;
    raw->stack_size = sz;
    raw->depth_budget = depth_budget_for(usable);
    int64_t top = int64_t(static_cast<char*>(stk) + sz);
    top &= ~int64_t(15);   // 16-byte align (AAPCS64 SP at the switch point)
    raw->coro_ctx   = CoroCtx{};   // zero every register slot (incl. d8..d15)
    raw->caller_ctx = CoroCtx{};
    raw->coro_ctx.regs[11] = reinterpret_cast<int64_t>(&coro_trampoline_darwin);
    raw->coro_ctx.sp       = top;
#endif
    ++g_live_coros;
    return idx;
}

static int64_t n_coroutine_next(int64_t handle) {
    // F93/F96: refuse from any thread but the owner BEFORE touching the mutex.
    // The owner holds g_setup_mutex across the switch below (so a host reset
    // from another thread cannot unmap a running coroutine stack); with every
    // native confined to the owner thread, no native can block on it.
    if (!on_owner_thread()) return 0;
    std::lock_guard<std::recursive_mutex> guard(g_setup_mutex);
#if defined(_WIN32)
    if (!g_ctx || !g_main_fiber || !IsThreadAFiber()) return 0;
#elif defined(__APPLE__)
    if (!g_ctx || !g_initialized) return 0;
#endif
    Coroutine* co = raw_slot(handle);
    if (!co) return 0;
    if (co->done) return co->yield_value;
    if (co->owner != std::this_thread::get_id()) return 0;
    // A coroutine that is currently executing (itself, or any coroutine in
    // the active resume chain) must not be resumed: switching into its stale
    // saved context would run it over its own live frames (and on Windows
    // SwitchToFiber to the current fiber is undefined behaviour).
    if (co->running) return 0;
    context_t* ctx = co->ctx;

    // Resumer side (fixed storage, cannot fail — F187): call depth/limit,
    // catch stack, checkpoint and shadow-stack head.
    co->resumer_state.save(ctx);
    // Precise GC: the coroutine's segment ends at its bridge record; point the
    // bridge at OUR chain so the resumer's frames stay reachable from
    // ctx->gc_frame_head while the coroutine runs (and collects). A suspended
    // coroutine leaves the parked list while it runs (its frames are then on
    // the live chain). The coroutine side installs its own head: the
    // trampoline on first entry, n_coro_yield's restore afterwards.
    co->gc_bridge.prev = ctx->gc_frame_head;
    unpark_chain(co);

    co->caller_coro  = g_current_coro;
    g_current_coro   = co;
    co->started      = true;
    co->running      = true;

#if defined(_WIN32)
    co->caller_fiber = GetCurrentFiber();
    SwitchToFiber(co->fiber);
#elif defined(__APPLE__)
    // Save the CURRENT context (the main thread or an outer coroutine) into
    // co->caller_ctx and switch into co->coro_ctx. On the first resume this
    // `ret`s into coro_trampoline_darwin (its LR); on a later resume it
    // `ret`s to the instruction right after the matching yield's switch.
    ember_ctx_switch(&co->caller_ctx, &co->coro_ctx);
#endif

    co->running = false;
    g_current_coro = co->caller_coro;
    // Back on the resumer's stack (yield, completion or trap alike): reinstate
    // the resumer's own state, including its shadow-stack head.
    co->resumer_state.restore(ctx);
    co->gc_bridge.prev = nullptr;
    if (co->done) retire_finished(co);   // stack + pin no longer needed
    return co->yield_value;
}

static int64_t n_coroutine_done(int64_t handle) {
    if (!on_owner_thread()) return 0;   // F93: never block on the owner's mutex
    std::lock_guard<std::recursive_mutex> guard(g_setup_mutex);
    Coroutine* co = raw_slot(handle);
    if (!co) return 0;
    return co->done ? 1 : 0;
}

} // extern "C"

void register_natives(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    Type T = type_i64();
    // K5 (R7): coroutine bodies legitimately come in two shapes, fn() -> i64
    // and fn(i64) -> i64 (both used by valid tests), so the param cannot be a
    // single recorded signature; it stays a bare `fn` (sema admits any
    // scalar-safe handle). The trampoline calls the body through
    // ember_call_i64_i64(entry, ctx, arg, 0) so extra integer params read the
    // arg / 0, never a leftover host pointer. An exact "() or (i64) -> i64"
    // rule needs sema support (cross-group request).
    Type fn_param = type_i64();
    fn_param.is_fn_handle = true;
    b.add("coroutine_start", T, {fn_param, type_i64()}, (void*)&n_coroutine_start);
    b.add("coroutine_next",  type_i64(), {T},           (void*)&n_coroutine_next);
    b.add("coroutine_done",  type_bool(), {T},           (void*)&n_coroutine_done);
    b.add("__ember_coro_yield", type_i64(), {type_i64()}, (void*)&n_coro_yield);
    NativeTable t = b.build();
    for (auto& kv : t.natives) m[kv.first] = std::move(kv.second);
}

bool coroutine_init(ember::context_t* ctx, void* dispatch_base, int64_t slot_count) {
    if (!ctx || !dispatch_base || slot_count <= 0) return false;
    std::lock_guard<std::recursive_mutex> guard(g_setup_mutex);
    g_ctx           = ctx;
    g_dispatch_base = dispatch_base;
    g_slot_count    = slot_count;
    // The initializing thread owns the store (see on_owner_thread).
    g_owner_thread.store(std::this_thread::get_id(), std::memory_order_release);
    // Precise GC: the context's collector walks suspended coroutines' chains.
    ctx->gc_parked_chains = &g_parked_head;
#if defined(_WIN32)
    if (!IsThreadAFiber()) {
        g_main_fiber = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
    } else {
        g_main_fiber = GetCurrentFiber();
    }
#elif defined(__APPLE__)
    // Phase 8: no fiber conversion on Darwin. The main thread's context is
    // simply the callee-saved regs saved on the first ember_ctx_switch in
    // n_coroutine_next (into co->caller_ctx). Just mark the store ready.
    g_initialized = true;
#endif
    return true;
}

void coroutine_reset() {
    std::lock_guard<std::recursive_mutex> guard(g_setup_mutex);
    // Drop every parked GC chain BEFORE the stacks holding those records go.
    g_parked_head = nullptr;
    g_live_coros = 0;
    for (auto& c : g_coros) {
        if (c && c->reload_pin) { hot_reload_external_unpin(c->reload_pin); c->reload_pin = 0; }
        if (c && c->in_use) {
#if defined(_WIN32)
            if (c->fiber) {
                DeleteFiber(c->fiber);
                c->fiber = nullptr;
            }
#elif defined(__APPLE__)
            if (c->stack && c->stack_size) {
                munmap(c->stack, c->stack_size);
                c->stack = nullptr;
                c->stack_size = 0;
            }
#endif
        }
    }
    g_coros.clear();
    g_coros_free.clear();
    g_current_coro = nullptr;
}

bool coroutine_init_keyed(ember::ModuleInstance& inst) {
    if (!inst.ext_state) return false;
    auto& s = inst.ext_state->coroutine;
    std::lock_guard<std::recursive_mutex> guard(s.setup_mutex);
    s.ctx           = nullptr;
    s.dispatch_base = const_cast<void*>(static_cast<const void*>(
        inst.entry_table ? inst.entry_table->slots.data() : nullptr));
    s.slot_count    = int64_t(inst.logical_slot_count);
#if defined(_WIN32)
    if (!IsThreadAFiber()) {
        s.main_fiber = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
    } else {
        s.main_fiber = GetCurrentFiber();
    }
#endif
    s.last_start_status.ok = false;
    s.last_start_status.unsupported_mode = false;
    s.last_start_status.reason.clear();
    return true;
}

CoroutineStartStatus coroutine_last_start_status_keyed(ember::ModuleInstance& inst) {
    if (!inst.ext_state) return CoroutineStartStatus{};
    auto& s = inst.ext_state->coroutine;
    std::lock_guard<std::recursive_mutex> guard(s.setup_mutex);
    CoroutineStartStatus out;
    out.ok               = s.last_start_status.ok;
    out.unsupported_mode = s.last_start_status.unsupported_mode;
    out.reason           = s.last_start_status.reason;
    return out;
}

} // namespace ember::ext_coroutine
