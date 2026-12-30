// ext_thread.cpp - ember extension: in-context threads (Tier 4).
// See ext_thread.hpp for the scope statement + correctness model.
//
// Red 8 (§6.6, §10.3, §12.4): DUAL-HOMED thread registry. The keyed path
// targets a SPECIFIC ModuleInstance's per-runtime state; the worker:
//   - captures a shared_ptr<ModuleInstance> (shared lifetime ownership, §6.6,
//     §10.3) so the instance (dispatch record + provider + entry table) stays
//     alive for the worker's whole execution — a host destroying the runtime
//     while a worker is in-flight does not dangle the worker's borrowed refs;
//   - owns its OWN context_t (§6.6: "Each independently entered OS thread owns
//     its own context_t under the normal model") — no shared call_mutex, no
//     host-context contention;
//   - re-resolves its logical entry at EXECUTION time through the guarded
//     core keyed-call API (ember_call_keyed_i64_by_slot, §9.8/§6.5) — NOT a
//     raw ember_keyed_reentry_i64 thunk. The core API establishes the
//     current-runtime TLS, the recoverable checkpoint, the reload/generation
//     guard, and cleans up on every normal AND trapped exit. The raw thunk
//     does NONE of those, so it MUST NOT be used here (task constraint).
//
// KEYED FAIL-CLOSED (task constraint): when the TLS current-keyed-runtime is
// active but ext_state is null, the keyed store selector does NOT fall back to
// the file-static singleton — it fails closed (spawn returns 0). Only when NO
// keyed runtime is active does the legacy identity path target the file-static
// default store.
//
// JOIN LOCKING (task constraint): thread_join_keyed does NOT unconditionally
// unlock a mutex it never locked. The keyed worker owns its own context (no
// shared call_mutex), so join is a simple wait-for-done + thread-join + slot-
// retire. The legacy n_thread_join still uses the shared-context call_mutex
// model (lock/unlock ownership-explicit: it unlocks only what it locked).
//
// Layout-safety: both stores use the SAME ThreadSlot type
// (ThreadRuntimeState::ThreadSlot), no reinterpret_cast aliasing.
#include "ext_thread.hpp"
#include "ast.hpp"
#include "binding_builder.hpp"
#include "engine.hpp"
#include "module_instance.hpp"
#include "key_provider.hpp"
#include "runtime_extension_state.hpp"
#include "hot_reload_domain.hpp"   // hot_reload_external_pin (F68)
#include "safety.hpp"              // stack_headroom_bytes (F95 depth budget)
#include "thin_ir.hpp"             // THIN_MAX_FRAME_BYTES (per-call stack bound)
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX   // keep std::min/std::max/numeric_limits<>::max usable
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

using namespace ember;

namespace ember::ext_thread {

static constexpr int64_t TRAP_SENTINEL = INT64_MIN;

using ThreadSlot = ThreadRuntimeState::ThreadSlot;

static std::recursive_mutex g_setup_mutex;
static context_t*           g_ctx           = nullptr;
static void*                g_dispatch_base = nullptr;
static int64_t              g_slot_count    = 0;
// Generation-tagged handles (src/handle_table.hpp). Slots are shared_ptr: the
// table mutex only guards the entry vector, and a worker, a joiner blocked
// outside every lock and the table can each keep a slot alive. Lock order:
// setup_mutex, then the table's own mutex; no join/wait ever runs under the
// table mutex.
using ThreadTable = HandleTable<std::shared_ptr<ThreadSlot>>;
static ThreadTable g_threads;
static std::atomic<int64_t>                     g_live_workers{0};

// ── Worker stacks (F95) ─────────────────────────────────────────────────────
// The only runtime stack guard is the call-depth counter, so a worker must
// run on a stack that holds its depth limit x the largest frame one script
// call can push, plus native headroom — std::thread's default (512 KiB on
// macOS, 1 MiB on Windows) holds a handful of 32 KiB frames, so ordinary
// recursion inside the depth limit used to SIGBUS the host. Each worker body
// therefore runs on a kWorkerStackBytes VA reservation (lazily committed: a
// nested pthread with an explicit stack size on POSIX, a fiber with that
// reserve on Windows), and its max_call_depth is clamped to what the stack it
// actually got can hold (kFrameBoundBytes per call: ThinIR's 128 KiB lowered-
// frame cap + call overhead), so deep recursion traps StackOverflow first.
// THIN_MAX_FRAME_BYTES is the emitter-enforced per-function frame ceiling
// (thin_ir.hpp); +4 KiB covers the frame record / saved FP+LR / call overhead.
// R3: the AArch64 emitter must enforce it too (cross-group: it capped its
// value homes at 16 MiB, so a >132 KiB frame still overran this budget).
static constexpr size_t  kFrameBoundBytes    = size_t(THIN_MAX_FRAME_BYTES) + (size_t(4) << 10);
static constexpr size_t  kNativeReserveBytes = size_t(256) << 10;
static constexpr size_t  kWorkerStackBytes   = size_t(64) << 20;
// Unfinished workers per store (bounds threads + reserved address space).
static constexpr int64_t kMaxLiveWorkers     = 256;

static int32_t depth_budget_for(size_t usable_stack_bytes) {
    if (usable_stack_bytes == SIZE_MAX) usable_stack_bytes = kWorkerStackBytes;
    if (usable_stack_bytes <= kNativeReserveBytes) return 1;
    size_t frames = (usable_stack_bytes - kNativeReserveBytes) / kFrameBoundBytes;
    if (frames < 1) frames = 1;
    if (frames > size_t(INT32_MAX / 2)) frames = size_t(INT32_MAX / 2);
    return int32_t(frames);
}

// Run fn(arg) on a fresh kWorkerStackBytes stack and wait for it. Falls back
// to the calling thread's own stack (the depth budget is then derived from
// that smaller stack) if the big stack cannot be created.
struct BigStackCall { void (*fn)(void*); void* arg; void* back_fiber; };
#if defined(_WIN32)
static void WINAPI big_stack_fiber_proc(PVOID p) {
    auto* c = static_cast<BigStackCall*>(p);
    c->fn(c->arg);
    SwitchToFiber(c->back_fiber);   // a fiber proc must never return
}
static void run_on_big_stack(void (*fn)(void*), void* arg) {
    BigStackCall c{fn, arg, nullptr};
    bool converted = false;
    if (!IsThreadAFiber()) {
        c.back_fiber = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
        converted = c.back_fiber != nullptr;
    } else {
        c.back_fiber = GetCurrentFiber();
    }
    void* f = c.back_fiber ? CreateFiberEx(0, kWorkerStackBytes, FIBER_FLAG_FLOAT_SWITCH,
                                           big_stack_fiber_proc, &c)
                           : nullptr;
    if (f) {
        SwitchToFiber(f);
        DeleteFiber(f);
    } else {
        fn(arg);
    }
    if (converted) ConvertFiberToThread();
}
#else
static void* big_stack_thread_proc(void* p) {
    auto* c = static_cast<BigStackCall*>(p);
    c->fn(c->arg);
    return nullptr;
}
static void run_on_big_stack(void (*fn)(void*), void* arg) {
    BigStackCall c{fn, arg, nullptr};
    pthread_attr_t attr;
    bool ran = false;
    if (pthread_attr_init(&attr) == 0) {
        pthread_t t;
        if (pthread_attr_setstacksize(&attr, kWorkerStackBytes) == 0 &&
            pthread_create(&t, &attr, big_stack_thread_proc, &c) == 0) {
            pthread_join(t, nullptr);
            ran = true;
        }
        pthread_attr_destroy(&attr);
    }
    if (!ran) fn(arg);
}
#endif

// The slot whose worker body is running on THIS OS thread (self-join check:
// the body runs on the big-stack thread/fiber, not on ThreadSlot::th).
static thread_local ThreadSlot* t_running_slot = nullptr;

// Returns the per-runtime keyed state when a keyed runtime is active on this
// thread. nullptr when no keyed runtime is active (legacy path). A sentinel
// when keyed TLS is active but ext_state is null (fail-closed).
static ThreadRuntimeState* g_fail_closed_sentinel = nullptr;
static ThreadRuntimeState* fail_closed_sentinel() {
    if (!g_fail_closed_sentinel)
        g_fail_closed_sentinel = reinterpret_cast<ThreadRuntimeState*>(uintptr_t(0x1));
    return g_fail_closed_sentinel;
}

static ThreadRuntimeState* current_keyed_state() {
    ModuleInstance* rt = ember_current_keyed_runtime();
    if (!rt) return nullptr;  // no keyed runtime active -> legacy path
    if (!rt->ext_state) return fail_closed_sentinel();  // keyed active, no state -> fail closed
    if (!rt->ext_state->thread.keyed_mode) return fail_closed_sentinel();  // not keyed-init -> fail closed
    return &rt->ext_state->thread;
}

struct StoreView {
    ThreadTable*                              threads;
    std::recursive_mutex*                     setup_mutex;
    context_t**                               ctx_pp;
    void**                                    dispatch_base_pp;
    int64_t*                                  slot_count_p;
    ModuleInstance*                           instance;
    std::atomic<int64_t>*                     live_workers;
    bool keyed;
    bool valid;
};

static StoreView select_store() {
    ThreadRuntimeState* s = current_keyed_state();
    if (s == fail_closed_sentinel()) {
        // Keyed TLS active but ext_state null or keyed_mode off: fail closed.
        return StoreView{nullptr, nullptr, nullptr, nullptr, nullptr,
                         nullptr, nullptr, /*keyed=*/true, /*valid=*/false};
    }
    if (s) {
        return StoreView{&s->threads, &s->setup_mutex,
                         &s->ctx, &s->dispatch_base, &s->slot_count,
                         s->instance, &s->live_workers, /*keyed=*/true, /*valid=*/true};
    }
    // No keyed runtime active: legacy identity path -> file-static default store.
    return StoreView{&g_threads, &g_setup_mutex,
                     &g_ctx, &g_dispatch_base, &g_slot_count,
                     nullptr, &g_live_workers, /*keyed=*/false, /*valid=*/true};
}

static std::shared_ptr<ThreadSlot> raw_slot(StoreView& st, int64_t h) {
    auto o = st.threads->copy_out(h);
    return (o && *o && (*o)->in_use && !(*o)->joined) ? std::move(*o) : nullptr;
}

// Like raw_slot but also allows already-joined slots (for thread_trap_reason,
// which the script calls AFTER thread_join — the trap reason must remain
// accessible after the join retires the slot).
static std::shared_ptr<ThreadSlot> raw_slot_or_joined(StoreView& st, int64_t h) {
    auto o = st.threads->copy_out(h);
    return (o && *o && (*o)->in_use) ? std::move(*o) : nullptr;
}

static void* resolve_entry_legacy(int64_t handle, void* dispatch_base, int64_t slot_count) {
    if (handle < 0) return nullptr;
    if (slot_count <= 0 || handle >= slot_count) return nullptr;
    if (!dispatch_base) return nullptr;
    auto* slots = static_cast<std::atomic<void*>*>(dispatch_base);
    return slots[size_t(handle)].load(std::memory_order_acquire);
}

// The joiner's per-call state on the SHARED context, snapshotted before the
// worker takes the context over and restored after it finishes or traps
// (F55/F61/F35/F44/F59). ContextSwitchState is the same complete, fixed-size
// snapshot ext_coroutine uses for its switches: call depth/limit, the
// in-language catch stack (catch_depth + the live catch_bufs/
// catch_saved_call_depths entries — a worker's try would otherwise overwrite
// the joiner's live handler, and the joiner's next throw would longjmp onto
// the exited worker's stack), the host checkpoint and the precise-GC shadow-
// stack head (reset_for_call nulls it for the worker; without the restore the
// joiner's live frames were unrooted after the join, or — after a worker
// trap — the head pointed into the dead worker stack).
//
// budget_remaining is deliberately NOT restored (F94 / prior M2): the worker
// runs on the shared context, so its work is charged to the shared budget
// exactly as a direct call would be. Restoring it refunded every worker's
// consumption, so spawn+join loops ran unbounded work.
//
// The joiner (n_thread_join) ALSO snapshots and restores its own state around
// its unlock/relock, because call_mutex hand-offs are not LIFO: the worker's
// restore below reinstates whatever state was current when IT took the lock,
// which need not be its joiner's. This worker-side snapshot is kept as defence
// in depth (the context never holds a dead worker's catch stack/checkpoint).
// last_error is moved with swap (noexcept, never allocates).
struct SavedState {
    ContextSwitchState sw;
    std::string        last_error;
};

static void save_state(context_t* ctx, SavedState& s) {
    s.sw.save(ctx);
    s.last_error.swap(ctx->last_error);
}

static void restore_state(context_t* ctx, SavedState& s) {
    s.sw.restore(ctx);
    ctx->last_error.swap(s.last_error);
}

// Blocked-joiner list (ctx->gc_blocked_joiners, context.hpp): touched ONLY
// while holding ctx->call_mutex.
static void link_blocked_joiner(context_t* ctx, gc::GcParkedChain* n) {
    n->prev = nullptr;
    n->next = ctx->gc_blocked_joiners;
    if (n->next) n->next->prev = n;
    ctx->gc_blocked_joiners = n;
}
static void unlink_blocked_joiner(context_t* ctx, gc::GcParkedChain* n) {
    if (n->prev) n->prev->next = n->next;
    else if (ctx->gc_blocked_joiners == n) ctx->gc_blocked_joiners = n->next;
    if (n->next) n->next->prev = n->prev;
    n->next = n->prev = nullptr;
}

struct LegacyWorkerArgs {
    void*       entry;
    context_t*  ctx;
    int64_t     arg;
    std::shared_ptr<ThreadSlot> slot;
    uint64_t    reload_pin;
    std::atomic<int64_t>* live;
};

static void publish_done(ThreadSlot* slot, int64_t result, bool trapped, int reason) {
    {
        std::lock_guard<std::mutex> g(slot->done_lock);
        slot->result      = result;
        slot->trapped     = trapped;
        slot->trap_reason = reason;
        slot->done        = true;
    }
    slot->done_cv.notify_all();
}

// Runs on the worker's big stack (run_on_big_stack). Everything that touches
// the shared context — including call_mutex — happens on THIS OS thread, so
// the script's own thread_join (which unlocks/relocks call_mutex) unlocks a
// mutex this same thread locked.
static void legacy_worker_body(void* p) {
    auto* a = static_cast<LegacyWorkerArgs*>(p);
    context_t* ctx = a->ctx;
    std::shared_ptr<ThreadSlot> slot = a->slot;
    t_running_slot = slot.get();
    // ~17 KiB, on this (big) stack; std::string member allocates nothing yet.
    SavedState saved;
    volatile int64_t result = 0;
    volatile bool trapped = false;
    volatile int  reason  = 0;
    // Measure before taking the context: the bytes this stack can give script
    // frames below this point.
    const int32_t depth_budget = depth_budget_for(safety::stack_headroom_bytes());

    ctx->call_mutex.lock();
    tls_worker_context = ctx;   // natives without a ctx arg (GC metering) charge it
    save_state(ctx, saved);
    // GA-SAFE-03: a pending trap (OutOfMemory) raised before this worker started
    // belongs to the host's call, not to the worker: reset_for_call() would
    // erase it, so carry it across (and the saturated budget stays as-is).
    const TrapReason carried_trap = ctx->pending_trap;
    const int64_t carried_left = ctx->pending_budget_left;
    std::string carried_detail = std::move(ctx->pending_detail);
    ctx->reset_for_call();   // worker starts with depth 0, no try, empty GC chain
    set_pending_trap_carried(ctx, carried_trap, std::move(carried_detail), carried_left);
    // F95: never allow more script frames than this stack can hold.
    if (depth_budget < ctx->max_call_depth) ctx->max_call_depth = depth_budget;
    ctx->has_checkpoint = true;
    // EMBER_SETJMP (not raw setjmp): the JIT'd trap stub longjmps via
    // EMBER_LONGJMP (__builtin_longjmp on MinGW), which expects a
    // __builtin_setjmp-format buffer. Raw setjmp saves fewer registers and
    // uses an incompatible buffer layout, so mixing setjmp + __builtin_longjmp
    // corrupts callee-saved state across the trap unwind and segfaults the
    // worker. The macros in context.hpp resolve to the matching primitive.
    if (EMBER_SETJMP(ctx->checkpoint)) {
        trapped = true;
        reason  = int(ctx->last_trap);
        ctx->has_checkpoint = false;
    } else {
        // Two-word thunk with a zero 2nd word (defence in depth for K5/R7:
        // sema already requires exactly fn(i64) -> i64, but a body with an
        // extra integer param must never read the thunk's leftover ctx).
        result = ember_call_i64_i64(a->entry, ctx, a->arg, 0);
        ctx->has_checkpoint = false;
    }
    // Normal AND trapped exit: hand the joiner back its complete state (catch
    // stack, checkpoint, depth limit, GC chain head). Budget stays charged.
    restore_state(ctx, saved);
    // The worker no longer executes script code: release its hot-reload pin.
    hot_reload_external_unpin(a->reload_pin);
    a->reload_pin = 0;
    t_running_slot = nullptr;
    tls_worker_context = nullptr;
    publish_done(slot.get(), result, trapped, reason);
    a->live->fetch_sub(1, std::memory_order_acq_rel);
    ctx->call_mutex.unlock();
}

static void thread_worker_legacy(LegacyWorkerArgs args) {
    run_on_big_stack(&legacy_worker_body, &args);
}

struct KeyedWorkerArgs {
    std::shared_ptr<ModuleInstance> inst;
    int64_t logical_handle;
    int64_t arg;
    ThreadRuntimeState::WorkerGate* gate;
    std::shared_ptr<ThreadSlot> slot;
    std::atomic<int64_t>* live;
    ThreadRuntimeState* state;   // budget pool reserve/refund (kept alive by inst)
    int32_t max_call_depth;
};

static void keyed_worker_body(void* p) {
    auto* a = static_cast<KeyedWorkerArgs*>(p);
    std::shared_ptr<ThreadSlot> slot = a->slot;
    t_running_slot = slot.get();
    // If a test gate is installed, block here BEFORE resolving the entry — so
    // a test can deterministically publish a replacement between spawn and
    // the worker's execution-time resolution (§12.4).
    if (a->gate && a->gate->enabled) {
        std::unique_lock<std::mutex> lk(a->gate->mtx);
        a->gate->cv.wait(lk, [&] { return a->gate->open.load(); });
    }

    const int32_t depth_budget = depth_budget_for(safety::stack_headroom_bytes());
    // The worker owns its own context (§6.6). No shared call_mutex.
    context_t ctx;
    // F94/R6: no fresh hard-coded budget per worker. Every keyed worker of
    // this runtime draws from ONE shared pool (ThreadRuntimeState::
    // keyed_worker_budget_pool, host-settable). Its share is RESERVED here,
    // atomically, before it runs (so concurrent workers can never together
    // exceed the pool) and the unused part is refunded when it finishes.
    const int64_t reserved = a->state->reserve_worker_budget();
    ctx.budget_remaining = reserved;
    ctx.max_call_depth   = a->max_call_depth < depth_budget ? a->max_call_depth : depth_budget;

    int64_t result  = 0;
    bool    trapped = false;
    int     reason  = 0;

    // Re-resolve + invoke through the guarded core keyed-call API (§9.8, §12.4).
    // The core API sets the TLS current-keyed-runtime on this worker thread
    // (so any keyed native invoked by the worker's script finds THIS runtime's
    // per-runtime state), derives the route word from the provider, resolves
    // the logical slot through the instance's immutable ModuleDispatchRecord,
    // acquires the generation guard, establishes the checkpoint, and cleans
    // everything up on normal AND trapped exit. The raw thunk would skip all
    // of this and let keyed natives select legacy globals (the bug).
    tls_worker_context = &ctx;
    {
        DispatchKeyAdapter adapter(a->inst->provider);
        auto cr = ember_call_keyed_i64_by_slot(*a->inst, uint32_t(a->logical_handle),
                                               ctx, a->arg, adapter);
        if (cr.ok) {
            result = cr.value;
        } else if (cr.trapped) {
            trapped = true;
            // F186 / TC42 (round 3, FX28): the keyed core has already
            // reset_for_call()'d the context (ctx.last_trap is gone); it
            // captures the structured reason in CallResult::trap first. The
            // old code parsed it back out of the human-readable cr.reason
            // text, whose format is not an API.
            reason = int(cr.trap);
        }
        // On a pre-entry failure (provider unavailable, resolve failed), cr.ok
        // is false and cr.trapped is false: result stays 0, trapped stays
        // false. The structured cr.reason carries the diagnostic.
    }
    tls_worker_context = nullptr;
    // Normal, trapped and pre-entry-failure exits alike: refund what is left
    // of the reservation (clamped to [0, reserved]).
    a->state->refund_worker_budget(reserved, ctx.budget_remaining);

    t_running_slot = nullptr;
    publish_done(slot.get(), trapped ? TRAP_SENTINEL : result, trapped, reason);
    a->live->fetch_sub(1, std::memory_order_acq_rel);
}

// ── Keyed worker (§6.5, §6.6, §9.8, §10.3, §12.4) ──────────────────────────
// Captures shared_ptr<ModuleInstance> (shared lifetime ownership) so the
// instance + its borrowed dispatch record / provider / entry table stay alive
// for the worker's whole execution. Owns its OWN context_t (§6.6: each
// independently entered OS thread owns its own context). Re-resolves the
// logical handle at EXECUTION time through the GUARDED CORE keyed-call API
// (ember_call_keyed_i64_by_slot). The body runs on a big stack (F95).
//
// The ThreadSlot* is valid for the worker's lifetime: the shared_ptr<ModuleInstance>
// keeps ext_state (and thus the ThreadRuntimeState + the threads vector + this
// slot) alive. The host retires the slot only AFTER joining (which waits for
// done), so the slot is never reset while the worker is still executing.
static void thread_worker_keyed(KeyedWorkerArgs args) {
    run_on_big_stack(&keyed_worker_body, &args);
    // The shared_ptr<ModuleInstance> in `args` is released when this function
    // returns. If this was the last reference, ModuleInstance is destroyed,
    // which releases ext_state and triggers ThreadRuntimeState's destructor —
    // which detaches this thread (it cannot join itself). The worker has
    // already published done=true.
}

// Wait for a worker, join its OS thread and retire the slot (keyed workers
// own their own context: no call_mutex hand-off). Shared by the script's
// keyed thread_join (F186) and the host's thread_join_keyed.
static int64_t join_slot_no_ctx(std::recursive_mutex& setup_mutex,
                                ThreadTable& threads,
                                int64_t handle) {
    std::shared_ptr<ThreadSlot> slot;
    {
        std::lock_guard<std::recursive_mutex> guard(setup_mutex);
        auto o = threads.copy_out(handle);
        if (!o || !*o) return 0;
        slot = (*o)->in_use && !(*o)->joined ? std::move(*o) : nullptr;
        // One joiner only (claimed under the lock); never join yourself.
        if (!slot || slot->joining || slot.get() == t_running_slot ||
            slot->th.get_id() == std::this_thread::get_id())
            return 0;
        slot->joining = true;
    }
    bool trapped = false;
    int64_t result = 0;
    {
        std::unique_lock<std::mutex> dlk(slot->done_lock);
        slot->done_cv.wait(dlk, [&] { return slot->done; });
        trapped = slot->trapped;
        result  = slot->result;
    }
    if (slot->th.joinable()) slot->th.join();
    {
        std::lock_guard<std::recursive_mutex> guard(setup_mutex);
        slot->joined = true;
    }
    return trapped ? TRAP_SENTINEL : result;
}

extern "C" {

static int64_t n_thread_spawn(int64_t handle, int64_t arg) {
    StoreView st = select_store();
    if (!st.valid) return 0;  // keyed fail-closed

    // For the keyed path, lock the weak_ptr NOW (before acquiring the setup
    // mutex) so the worker's shared_ptr<ModuleInstance> is established before
    // the slot is allocated. The weak_ptr lives on the TLS runtime's
    // ThreadRuntimeState; st does not carry it.
    std::shared_ptr<ModuleInstance> inst_sp;
    void* entry = nullptr;
    uint64_t reload_pin = 0;
    if (st.keyed) {
        ModuleInstance* rt = ember_current_keyed_runtime();
        if (!rt || !rt->ext_state) return 0;
        inst_sp = rt->ext_state->thread.instance_wp.lock();
        if (!inst_sp) return 0;  // fail-closed: no shared ownership available
        if (!inst_sp->provider) return 0;
        if (handle < 0 || handle > int64_t(UINT32_MAX) || uint32_t(handle) >= inst_sp->logical_slot_count) return 0;
    } else {
        // Legacy path: resolve the entry now (the legacy worker caches it).
        if (!*st.ctx_pp || !*st.dispatch_base_pp || *st.slot_count_p <= 0) return 0;
        // F68: the worker may run after the spawning outer call (and its host
        // ExecutionGuard) returned. Pin BEFORE resolving, so the cached entry's
        // page cannot be reclaimed until the worker is done with it.
        reload_pin = hot_reload_external_pin();
        entry = resolve_entry_legacy(handle, *st.dispatch_base_pp, *st.slot_count_p);
        if (!entry) { hot_reload_external_unpin(reload_pin); return 0; }
    }

    std::unique_lock<std::recursive_mutex> guard(*st.setup_mutex);
    if (!st.keyed && (!*st.ctx_pp || !*st.dispatch_base_pp || *st.slot_count_p <= 0)) {
        hot_reload_external_unpin(reload_pin);
        return 0;
    }
    // Bound concurrently-unfinished workers (threads + reserved stacks).
    if (st.live_workers->load(std::memory_order_acquire) >= kMaxLiveWorkers) {
        hot_reload_external_unpin(reload_pin);
        return 0;
    }

    int64_t idx;
    std::shared_ptr<ThreadSlot> raw;
    try {
        raw = std::make_shared<ThreadSlot>();
    } catch (const std::exception&) { hot_reload_external_unpin(reload_pin); return 0; }
    if (st.threads->live() >= (size_t(1) << 20)) { hot_reload_external_unpin(reload_pin); return 0; }
    {
        std::shared_ptr<ThreadSlot> owner = raw;
        idx = st.threads->alloc(std::move(owner), sizeof(ThreadSlot), "thread");
    }
    if (idx == 0) { hot_reload_external_unpin(reload_pin); return 0; }
    raw->in_use  = true;
    raw->joined  = false;
    raw->joining = false;
    raw->done    = false;
    raw->trapped = false;
    raw->trap_reason = 0;
    raw->result  = 0;
    raw->logical_handle = handle;
    raw->arg     = arg;

    st.live_workers->fetch_add(1, std::memory_order_acq_rel);
    try {
        if (st.keyed) {
            // Pass the test gate (if installed) so the worker blocks before
            // resolving — enables deterministic delayed-replacement tests.
            ThreadRuntimeState::WorkerGate* gate = nullptr;
            ModuleInstance* rt = ember_current_keyed_runtime();
            ThreadRuntimeState& ts = rt->ext_state->thread;
            gate = ts.worker_gate.get();
            KeyedWorkerArgs ka{inst_sp, handle, arg, gate, raw, st.live_workers,
                               &ts, ts.keyed_worker_max_call_depth};
            raw->th = std::thread(thread_worker_keyed, std::move(ka));
        } else {
            LegacyWorkerArgs la{entry, *st.ctx_pp, arg, raw, reload_pin, st.live_workers};
            raw->th = std::thread(thread_worker_legacy, la);
        }
    } catch (const std::exception&) {
        st.live_workers->fetch_sub(1, std::memory_order_acq_rel);
        hot_reload_external_unpin(reload_pin);
        raw->in_use = false;
        st.threads->free(idx);
        return 0;
    }
    return idx;
}

static int64_t n_thread_join(int64_t handle) {
    StoreView st = select_store();
    if (!st.valid) return 0;  // keyed fail-closed
    // F186: keyed workers own their own context (s.ctx is always null on the
    // keyed path), so the legacy call_mutex hand-off below does not apply and
    // used to make every keyed script join return 0 without waiting.
    if (st.keyed) return join_slot_no_ctx(*st.setup_mutex, *st.threads, handle);
    std::shared_ptr<ThreadSlot> s;
    {
        std::lock_guard<std::recursive_mutex> guard(*st.setup_mutex);
        if (!*st.ctx_pp) return 0;
        s = raw_slot(st, handle);
        // Claim the join atomically (under setup_mutex): a second concurrent
        // joiner, or a thread joining its own handle (which would wait on
        // itself forever), gets 0 instead of racing on std::thread::join. The
        // worker body runs on its own big-stack thread, so "self" is the slot
        // whose body is running on this OS thread (t_running_slot).
        if (!s || s->joining || s.get() == t_running_slot ||
            s->th.get_id() == std::this_thread::get_id())
            return 0;
        s->joining = true;
    }

    // Legacy in-context-thread model: the worker shares the host's context_t
    // and locks call_mutex around its ember_call. The caller of thread_join
    // (the script function) holds call_mutex (it was locked by the enclosing
    // ember_call). The worker blocks on call_mutex.lock() in
    // thread_worker_legacy. The join path must release call_mutex so the
    // worker can proceed, then re-acquire it after the worker finishes.
    // Ownership-explicit: we unlock what the caller (the enclosing ember_call
    // for the script function calling thread_join) locked, and re-lock before
    // returning so the caller's call_mutex invariant is preserved.
    //
    // JOINER-SIDE ISOLATION (R1/R2): while call_mutex is released, ANY thread
    // on this context may take it next — not necessarily the worker we wait
    // for, and hand-offs are not LIFO (main joins T, worker X takes the lock
    // and joins Y, T finishes, main relocks first). Whatever state the last
    // holder left is therefore not ours, so the joiner snapshots its own
    // complete per-stack state (catch stack, checkpoint, call depth/limit,
    // GC chain head — ContextSwitchState, fixed storage, cannot fail) and
    // last_error before unlocking and reinstates it after relocking. Budget
    // stays shared (not restored). While blocked, its shadow-stack chain is
    // published on ctx->gc_blocked_joiners so the collector of whichever
    // thread runs next still roots this joiner's frames.
    context_t* ctx = *st.ctx_pp;
    ContextSwitchState joiner_state;   // ~17 KiB on this stack; save() fills it
    joiner_state.save(ctx);
    std::string joiner_err;
    joiner_err.swap(ctx->last_error);  // noexcept: no allocation in a native
    gc::GcParkedChain blocked_node;
    blocked_node.head = ctx->gc_frame_head;
    link_blocked_joiner(ctx, &blocked_node);   // under call_mutex
    ctx->call_mutex.unlock();
    bool trapped = false;
    int64_t result = 0;
    {
        std::unique_lock<std::mutex> dlk(s->done_lock);
        s->done_cv.wait(dlk, [&] { return s->done; });
        trapped = s->trapped;
        result  = s->result;
    }
    if (s->th.joinable()) s->th.join();
    ctx->call_mutex.lock();
    unlink_blocked_joiner(ctx, &blocked_node);  // under call_mutex
    joiner_state.restore(ctx);
    ctx->last_error.swap(joiner_err);
    // Mark the slot as joined (the std::thread is now non-joinable). Keep
    // in_use=true so thread_trap_reason (called by the script AFTER join) can
    // still read the slot's trap_reason. The slot is NOT recycled to the free
    // list yet — the trap_reason must remain accessible. The slot is cleaned
    // up by thread_reset or the ThreadRuntimeState destructor.
    {
        std::lock_guard<std::recursive_mutex> guard(*st.setup_mutex);
        s->joined = true;
    }
    return trapped ? TRAP_SENTINEL : result;
}

static int64_t n_thread_trap_reason(int64_t handle) {
    StoreView st = select_store();
    if (!st.valid) return 0;  // keyed fail-closed
    std::lock_guard<std::recursive_mutex> guard(*st.setup_mutex);
    std::shared_ptr<ThreadSlot> s = raw_slot_or_joined(st, handle);
    if (!s) return 0;
    std::lock_guard<std::mutex> dlk(s->done_lock);
    return int64_t(s->trap_reason);
}

} // extern "C"

// K5 (R7): the entry is invoked through the FIXED host thunk
// ember_call_i64(entry, ctx, arg), so the handle parameter carries a RECORDED
// signature: sema then accepts exactly a fn(i64) -> i64 handle. A bare `fn`
// slot also admitted any scalar-safe handle (up to 4 int/float params, float
// or void return), whose extra params / return then read whatever host
// registers the thunk left (e.g. the context_t* in x1) — an info leak and a
// garbage result. Cross-module handles (another module's slot space) are
// rejected by the same rule.
static Type entry_handle_param() {
    Type t = type_i64();
    t.is_fn_handle = true;
    t.has_recorded_sig = true;
    t.recorded_params.push_back(std::make_shared<Type>(type_i64()));
    t.recorded_ret = std::make_shared<Type>(type_i64());
    return t;
}

void register_natives(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    Type T = type_i64();
    const Type fn_param = entry_handle_param();   // exactly fn(i64) -> i64 (K5)
    b.add("thread_spawn",        T, {fn_param, type_i64()},        (void*)&n_thread_spawn);
    b.add("thread_join",         type_i64(), {T},                  (void*)&n_thread_join);
    b.add("thread_trap_reason",  type_i64(), {T},                  (void*)&n_thread_trap_reason);
    NativeTable t = b.build();
    for (auto& kv : t.natives) m[kv.first] = std::move(kv.second);
}

bool thread_init(ember::context_t* ctx, void* dispatch_base, int64_t slot_count) {
    if (!ctx || !dispatch_base || slot_count <= 0) return false;
    std::lock_guard<std::recursive_mutex> guard(g_setup_mutex);
    g_ctx           = ctx;
    g_dispatch_base = dispatch_base;
    g_slot_count    = slot_count;
    return true;
}

void thread_quiesce() {
    const auto self = std::this_thread::get_id();
    std::vector<const ThreadSlot*> waited;
    auto already_waited = [&](const ThreadSlot* p) {
        for (const ThreadSlot* w : waited)
            if (w == p) return true;
        return false;
    };
    for (;;) {
        std::vector<std::shared_ptr<ThreadSlot>> to_join;
        std::vector<std::shared_ptr<ThreadSlot>> in_flight;
        {
            std::lock_guard<std::recursive_mutex> guard(g_setup_mutex);
            g_threads.for_each([&](int64_t /*h*/, std::shared_ptr<ThreadSlot>& s) {
                if (!s || !s->in_use || s->joined) return;
                if (s.get() == t_running_slot || s->th.get_id() == self) return;
                if (!s->joining) {
                    if (s->th.joinable()) {
                        s->joining = true;
                        to_join.push_back(s);
                    }
                } else if (!already_waited(s.get())) {
                    in_flight.push_back(s);
                }
            });
        }
        if (to_join.empty() && in_flight.empty()) return;
        for (auto& s : to_join) {
            if (s->th.joinable()) s->th.join();
        }
        if (!to_join.empty()) {
            std::lock_guard<std::recursive_mutex> guard(g_setup_mutex);
            for (auto& s : to_join) s->joined = true;
        }
        for (auto& s : in_flight) {
            std::unique_lock<std::mutex> dlk(s->done_lock);
            s->done_cv.wait(dlk, [&] { return s->done; });
            waited.push_back(s.get());
        }
    }
}

void thread_reset() {
    std::vector<std::shared_ptr<ThreadSlot>> to_join;
    {
        std::lock_guard<std::recursive_mutex> guard(g_setup_mutex);
        g_threads.reset_with([&](std::shared_ptr<ThreadSlot>& s) {
            if (s && s->in_use && s->th.joinable() && !s->joining) {
                s->joining = true;
                to_join.push_back(s);
            }
        });
        g_ctx           = nullptr;
        g_dispatch_base = nullptr;
        g_slot_count    = 0;
    }
    const auto self = std::this_thread::get_id();
    for (auto& s : to_join) {
        if (s->th.joinable()) {
            if (s->th.get_id() == self) s->th.detach();
            else s->th.join();
        }
    }
}

bool thread_init_keyed(ember::ModuleInstance& inst) {
    if (!inst.ext_state) return false;
    if (!inst.entry_table || inst.logical_slot_count == 0) return false;
    if (!inst.provider) return false;
    // thread_init_keyed requires the instance to be shared_ptr-managed so the
    // keyed worker can capture shared_ptr<ModuleInstance> (shared lifetime
    // ownership). shared_from_this() throws bad_weak_ptr if the instance was
    // not created via make_shared — catch and fail closed.
    std::shared_ptr<ModuleInstance> self;
    try {
        self = inst.shared_from_this();
    } catch (const std::bad_weak_ptr&) {
        return false;  // not make_shared-managed -> keyed threads unavailable
    }
    // TC62: the instance must carry a published dispatch record whose mode is
    // the instance's own BEFORE any keyed state is published (a refused init
    // leaves keyed_mode off, so every keyed thread native keeps failing
    // closed). An Identity instance gets its record assembled here (idempotent,
    // serialized in the engine); a Keyed instance must already carry the
    // host-built keyed record — assemble_identity_dispatch_record refuses to
    // build an identity record over it (F130), and it is a stub returning
    // false on every target without keyed execution (all but GNU x86-64
    // non-Linux, engine.cpp: arm64, Linux x86-64, WASM), so init fails closed
    // there for an instance with no record. The return value used to be
    // ignored, which reported success for a Keyed instance with no record.
    if (__atomic_load_n(&inst.record.physical_slots, __ATOMIC_ACQUIRE) == nullptr &&
        !assemble_identity_dispatch_record(inst))
        return false;
    if (inst.record.mode != inst.mode) return false;
    // Entry shapes (K5/F58): the worker enters its target through
    // ember_call_keyed_i64_by_slot, which refuses (pre-entry, fail closed) any
    // logical slot whose recorded shape is not fn(i64) -> integer — including
    // an UNRECORDED one. The host must therefore call record_entry_shapes (or
    // fill ModuleCallable::host_shape) before the first keyed spawn; it may do
    // so before or after this init (the engine updates an assembled identity
    // record in place). Without recorded shapes every keyed worker is refused
    // and its join returns 0.
    auto& s = inst.ext_state->thread;
    std::lock_guard<std::recursive_mutex> guard(s.setup_mutex);
    s.ctx           = nullptr;  // keyed worker owns its own context
    s.dispatch_base = const_cast<void*>(static_cast<const void*>(inst.entry_table->slots.data()));
    s.slot_count    = int64_t(inst.logical_slot_count);
    s.instance      = &inst;
    s.instance_wp   = std::weak_ptr<ModuleInstance>(self);  // shared-ownership back-pointer
    s.keyed_mode    = true;
    return true;
}

// thread_join_keyed (§6.6, §12.4): the keyed worker owns its own context (no
// shared call_mutex), so join is a simple wait-for-done + thread-join + slot-
// retire. It does NOT unconditionally unlock a mutex it never locked (the bug
// in the previous version: it called ctx.call_mutex.unlock() / .lock() around
// the wait, but the keyed caller never locked call_mutex — UB). The context
// parameter is retained for API compatibility but is NOT used for locking
// (the keyed worker has its own context); the adapter is retained for API
// compatibility (the worker re-derives its own adapter from the instance's
// provider).
int64_t thread_join_keyed(ember::ModuleInstance& inst, int64_t handle,
                          ember::context_t& /*ctx*/,
                          const ember::DispatchKeyAdapter& /*adapter*/) {
    if (!inst.ext_state) return 0;
    auto& s = inst.ext_state->thread;
    // Wait-for-done + thread-join + slot-retire; no call_mutex (the keyed
    // worker owns its own context, §6.6). Shared with the script's keyed
    // thread_join so the two join paths cannot drift.
    return join_slot_no_ctx(s.setup_mutex, s.threads, handle);
}

void install_worker_gate(ember::ModuleInstance& inst) {
    if (!inst.ext_state) return;
    auto& s = inst.ext_state->thread;
    std::lock_guard<std::recursive_mutex> guard(s.setup_mutex);
    if (!s.worker_gate) s.worker_gate = std::make_unique<ThreadRuntimeState::WorkerGate>();
    s.worker_gate->enabled = true;
    s.worker_gate->open.store(false);
}

void open_worker_gate(ember::ModuleInstance& inst) {
    if (!inst.ext_state) return;
    auto& s = inst.ext_state->thread;
    if (!s.worker_gate) return;
    {
        std::lock_guard<std::mutex> g(s.worker_gate->mtx);
        s.worker_gate->open.store(true);
    }
    s.worker_gate->cv.notify_all();
}

} // namespace ember::ext_thread
