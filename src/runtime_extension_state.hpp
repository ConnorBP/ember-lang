// runtime_extension_state.hpp — Red 8
// (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md §6.6, §6.7, §10.3, §14.2):
// the ownership-safe per-runtime extension-state container that replaces the
// Red 5 placeholder `ModuleInstance::future_runtime_state` opaque pointer.
//
// This is the GREEN side of the §10.3 extension-state migration. The §4.10 /
// §10.3-listed hazard is that the lifecycle / thread / coroutine extensions
// store their mutable state in FILE-STATIC globals:
//   - ext_lifecycle.cpp: g_routines / g_free / g_mutex;
//   - ext_thread.cpp:    g_ctx / g_dispatch_base / g_slot_count / g_threads /
//                        g_threads_free / g_setup_mutex;
//   - ext_coroutine.cpp: g_ctx / g_dispatch_base / g_slot_count / g_coros /
//                        g_coros_free / g_main_fiber / g_setup_mutex +
//                        thread_local g_current_coro.
// These are PROCESS-GLOBAL singletons: two ModuleInstances in one process
// share (and clobber) the same routine table, thread registry, and fiber store.
// Keyed dispatch cannot tolerate that (§10.3), because two runtimes may carry
// different dispatch records, providers, and route words, and a file-static
// g_ctx / g_dispatch_base can only record ONE runtime's values.
//
// Red 8 moves each extension's mutable state off the file-scope globals and
// onto a per-runtime container owned by ModuleInstance. This header defines
// that container: `RuntimeExtensionState`, a plain struct with three sub-state
// structs (LifecycleState / ThreadState / CoroutineState) that mirror the
// shapes the file-static globals had, so the migration is a move, not a
// redesign. A ModuleInstance owns a `std::shared_ptr<RuntimeExtensionState>`
// (shared so an extension native running under the keyed host boundary can
// hold a reference to the current runtime's state without a process-global
// lookup, and so a spawned OS thread can capture the state pointer for its
// worker).
//
// CONSTRAINTS (§6.4, §10.3, §14.6): this container holds NO route material. It
// stores NO route word, NO expected key, NO machine fingerprint, NO key
// digest/verifier, and NO predecoded permutation. It stores only the
// extension's mutable OPERATIONAL state: the routine table, the thread
// registry, the fiber store, and the per-runtime context/dispatch-base/slot-
// count handles the keyed init APIs populate. The route word is a per-call
// transient derived at the keyed host boundary (§6.3) from the provider held
// on the ModuleInstance; it is installed in r15 for the call tree and never
// lives here. The provider REFERENCE lives on the ModuleInstance (§10.3), not
// here. A native that needs to re-resolve a logical entry (lifecycle tick,
// thread worker) constructs a DispatchKeyAdapter from the ModuleInstance's
// provider at INVOCATION/EXECUTION time and derives the route word transiently
// — it does not cache a route word here.
//
// TLS (§6.6, §10.3): the keyed host boundary (engine.cpp) sets a thread-local
// `ModuleInstance*` identifying the current keyed runtime on entry and clears
// it on every normal/trapped exit. That TLS identifies a RUNTIME; it carries NO
// route material (a bare pointer). Extension natives consult it to find the
// current runtime's RuntimeExtensionState. The legacy/identity compatibility
// wrappers (thread_init(ctx,base,count) / coroutine_init(...) /
// lifecycle::reset()) explicitly select ONE identity runtime (the file-static
// default store) WITHOUT the keyed paths consulting those singletons — the
// keyed paths use the TLS -> ModuleInstance -> ext_state chain only.
//
// This header is self-contained: it depends only on context.hpp + the stdlib,
// so it lives in the CORE `ember` lib with no ember_frontend dependency
// (one-way link direction), matching hot_reload_domain.hpp.

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "context.hpp"          // context_t, TrapReason
#include "handle_table.hpp"     // generation-tagged handle store (GA-SAFE-03)

namespace ember {

// Forward decl: the host-owned per-runtime container (src/module_instance.hpp)
// holds a shared_ptr to RuntimeExtensionState. The instance is the owner; the
// extensions hold a raw or shared reference for the duration of a call.
struct ModuleInstance;

// ─── Per-side context state across a stack/thread hand-off ────────────────
// The JIT-maintained per-call state that lives in ONE shared context_t but
// belongs to whichever stack is executing: call depth + depth limit, the
// in-language catch stack (catch_depth + catch_bufs/catch_saved_call_depths:
// saved SP/FP/PC of a live try on THAT stack), the host trap checkpoint and
// the precise-GC shadow-stack head. Any code that runs a second stack on a
// shared context (ext_coroutine switches, ext_thread's in-context workers)
// must snapshot ALL of it before handing the context over and restore it when
// control comes back, or the other stack's try/catch, checkpoint or GC chain
// leaks across (a throw unwinding onto a dead stack, a collector walking dead
// frame records). One shared definition so the two extensions cannot drift.
//
// FIXED STORAGE, NEVER ALLOCATES (save cannot fail). Only the live
// [0, catch_depth) entries are copied. The arrays have no initializers on
// purpose: an owning object allocated with default-initialization (`new T`)
// does not touch (commit) the 17 KiB until a switch actually copies entries.
// budget_remaining is deliberately NOT part of it: work done on the other
// stack is charged to the shared budget (restoring it would refund the work).
struct ContextSwitchState {
    int32_t call_depth;
    int32_t max_call_depth;
    uintptr_t stack_limit;   // GA-SAFE-06: the byte limit of the stack this state belongs to
    int32_t catch_depth;
    int32_t catch_pad;
    TrapReason last_trap;
    int64_t thrown_value;
    int64_t thrown_type_id;
    int32_t thrown_payload_len;
    alignas(8) uint8_t thrown_payload[context_t::MAX_THROWN_PAYLOAD_BYTES];
    gc::GcFrameRecord* gc_frame_head;
    bool    has_checkpoint;
    jmp_buf checkpoint;
    int64_t catch_bufs[context_t::MAX_CATCH_DEPTH][context_t::CATCH_BUF_SLOTS];
    int32_t catch_saved_call_depths[context_t::MAX_CATCH_DEPTH];
    static_assert(sizeof(catch_bufs) == sizeof(context_t::catch_bufs),
                  "ContextSwitchState::catch_bufs must match context_t::catch_bufs");

    void save(const context_t* ctx) noexcept {
        call_depth     = ctx->call_depth;
        max_call_depth = ctx->max_call_depth;
        stack_limit    = ctx->stack_limit;
        catch_pad      = ctx->_catch_pad;
        last_trap      = ctx->last_trap;
        thrown_value   = ctx->thrown_value;
        thrown_type_id = ctx->thrown_type_id;
        int32_t pl = ctx->thrown_payload_len;
        if (pl < 0) pl = 0;
        if (pl > context_t::MAX_THROWN_PAYLOAD_BYTES) pl = context_t::MAX_THROWN_PAYLOAD_BYTES;
        thrown_payload_len = pl;
        if (pl > 0) std::memcpy(thrown_payload, ctx->thrown_payload, size_t(pl));
        gc_frame_head  = ctx->gc_frame_head;
        has_checkpoint = ctx->has_checkpoint;
        std::memcpy(checkpoint, ctx->checkpoint, sizeof(jmp_buf));
        int32_t d = ctx->catch_depth;
        if (d < 0) d = 0;
        if (d > context_t::MAX_CATCH_DEPTH) d = context_t::MAX_CATCH_DEPTH;
        catch_depth = d;
        if (d > 0) {
            std::memcpy(catch_bufs, ctx->catch_bufs, size_t(d) * sizeof(ctx->catch_bufs[0]));
            std::memcpy(catch_saved_call_depths, ctx->catch_saved_call_depths,
                        size_t(d) * sizeof(int32_t));
        }
    }
    void restore(context_t* ctx) const noexcept {
        ctx->call_depth     = call_depth;
        ctx->max_call_depth = max_call_depth;
        ctx->stack_limit    = stack_limit;
        ctx->_catch_pad     = catch_pad;
        ctx->last_trap      = last_trap;
        ctx->thrown_value   = thrown_value;
        ctx->thrown_type_id = thrown_type_id;
        if (thrown_payload_len > 0)
            std::memcpy(ctx->thrown_payload, thrown_payload, size_t(thrown_payload_len));
        ctx->thrown_payload_len = thrown_payload_len;
        ctx->gc_frame_head  = gc_frame_head;
        ctx->has_checkpoint = has_checkpoint;
        std::memcpy(ctx->checkpoint, checkpoint, sizeof(jmp_buf));
        if (catch_depth > 0) {
            std::memcpy(ctx->catch_bufs, catch_bufs, size_t(catch_depth) * sizeof(ctx->catch_bufs[0]));
            std::memcpy(ctx->catch_saved_call_depths, catch_saved_call_depths,
                        size_t(catch_depth) * sizeof(int32_t));
        }
        ctx->catch_depth    = catch_depth;
    }
};

// ─── Per-runtime lifecycle state (§10.3, replaces ext_lifecycle g_routines) ──
// Mirrors the file-static g_routines / g_free / g_mutex shape so the migration
// is a move. A 1-based-id routine table with a tombstone free-list, guarded by
// a mutex (registration/unregistration/snapshot/count are serialized so vector
// growth/tombstoning cannot race host readers). The host receives an owned
// snapshot; no lock is held while invoking a routine. Stores NO route material
// — only the routine table (logical handles + opaque data the script passed).
struct LifecycleRuntimeState {
    struct Slot {
        bool active = false;
        int64_t slot = 0;    // the fn handle (a dispatch-table logical slot from &fn)
        int64_t data = 0;    // the opaque data arg the script passed
    };
    // Generation-tagged ids (src/handle_table.hpp): the first id of a fresh
    // table is 1, a stale id (unregistered, or reused) is rejected. The table
    // has its own mutex; `mutex` serializes the init/clear/snapshot paths.
    HandleTable<Slot> routines;
    std::mutex mutex;
};

// ─── Per-runtime thread state (§6.6, replaces ext_thread globals) ──────────
// Mirrors the file-static g_threads / g_threads_free / g_setup_mutex shape,
// PLUS the per-runtime context/dispatch-base/slot-count handles (g_ctx /
// g_dispatch_base / g_slot_count) so two runtimes record their OWN values
// instead of clobbering one process-global triple. A spawned worker captures
// a pointer to THIS state (and to the owning ModuleInstance) so it resolves
// its logical entry at EXECUTION time through the current dispatch record
// (§12.4), never a raw entry cached at spawn.
//
// `instance` is a non-owning pointer back to the owning ModuleInstance (the
// instance owns this state via shared_ptr; the back-pointer is valid for the
// state's lifetime, which is the instance's lifetime). It carries NO route
// material — only the runtime identity the worker needs to reach the
// provider + dispatch record for re-resolution. `instance_wp` is the shared-
// ownership weak back-pointer: a keyed worker locks it to obtain a
// shared_ptr<ModuleInstance> so the instance (and its borrowed dispatch
// record / provider / entry table) stays alive for the worker's whole
// execution (§6.6, §10.3). Set by thread_init_keyed when the host manages the
// instance via make_shared<ModuleInstance> (enable_shared_from_this).
//
// KEYED FAIL-CLOSED (task constraint): `keyed_mode` is set by
// thread_init_keyed. When it is true and the TLS current-keyed-runtime is
// active, the store selector MUST use this per-runtime state and MUST NOT
// fall back to the file-static singleton — even if ext_state is somehow null
// on the TLS runtime. The legacy identity path (keyed_mode == false) targets
// the file-static default store as before.
struct ThreadRuntimeState {
    struct ThreadSlot {
        std::thread        th;            // the OS thread (default-constructed if free)
        int64_t            result   = 0;
        bool               done     = false;
        bool               trapped  = false;
        int                trap_reason = 0;
        std::mutex         done_lock;
        std::condition_variable done_cv;
        bool               in_use = false;
        bool               joined   = false;  // retired: host joined + recycled
        bool               joining  = false;  // a join is in progress (claimed under setup_mutex)
        // The logical handle (bare dispatch slot) the script spawned with,
        // captured at spawn so the worker can RE-RESOLVE at execution time
        // (§12.4) instead of caching a raw entry.
        int64_t            logical_handle = -1;
        int64_t            arg = 0;
    };
    // Generation-tagged handles; slots are shared_ptr so a worker, a joiner
    // blocked outside every lock and the table can all hold a slot alive (a
    // reset while a worker still runs no longer leaves it a dangling slot).
    HandleTable<std::shared_ptr<ThreadSlot>> threads;
    std::recursive_mutex                     setup_mutex;
    // The per-runtime context + dispatch table the spawned threads call into.
    // Set by the LEGACY thread_init(ctx, base, count) writing into THIS
    // runtime's state. The KEYED worker does NOT use these — it owns its own
    // context_t (§6.6: "Each independently entered OS thread owns its own
    // context_t") and derives the entry from the ModuleInstance's dispatch
    // record + provider. These carry NO route material.
    context_t* ctx           = nullptr;
    void*      dispatch_base = nullptr;   // atomic<void*>[] base
    int64_t    slot_count    = 0;
    ModuleInstance* instance = nullptr;   // non-owning back-pointer (legacy + keyed)
    std::weak_ptr<ModuleInstance> instance_wp;  // shared-ownership back-pointer (keyed)
    bool keyed_mode = false;              // set by thread_init_keyed (fail-closed guard)
    // Test gate: when non-null, the keyed worker blocks on this gate before
    // calling ember_call_keyed_i64_by_slot (before resolving its entry). This
    // lets a test deterministically publish a replacement BETWEEN spawn and
    // the worker's execution-time resolution (§12.4). Null = no gate (the
    // worker resolves immediately). The gate is a simple atomic flag + CV.
    struct WorkerGate {
        std::mutex mtx;
        std::condition_variable cv;
        std::atomic<bool> open{false};
        bool enabled = false;
    };
    std::unique_ptr<WorkerGate> worker_gate;
    // Workers spawned but not yet finished (bounded by ext_thread's live cap).
    std::atomic<int64_t> live_workers{0};
    // F94: the execution budget ALL keyed workers of this runtime draw from
    // (previously every worker got a fresh 1e9). A host that wants more
    // worker work tops the pool up explicitly.
    //
    // R6: each worker RESERVES its share atomically when it starts
    // (reserve_worker_budget) and runs with exactly that much; the unused part
    // is refunded when it finishes (refund_worker_budget). Reserving at start
    // (not debiting at finish) is what bounds CONCURRENT workers: N workers
    // spawned back to back used to each start with the full undebited pool
    // (up to 256x the pool in total). Share rule: ceil(half) of what remains,
    // so every reservation comes out of the pool (the sum of all concurrent
    // reservations never exceeds it) and a later concurrent worker still gets
    // a non-zero share while the pool is non-empty. A single worker can
    // therefore use at most half the remaining pool per run.
    std::atomic<int64_t> keyed_worker_budget_pool{1'000'000'000LL};
    int64_t reserve_worker_budget() noexcept {
        int64_t cur = keyed_worker_budget_pool.load(std::memory_order_acquire);
        for (;;) {
            if (cur <= 0) return 0;
            const int64_t take = cur - cur / 2;   // ceil(cur / 2), >= 1
            if (keyed_worker_budget_pool.compare_exchange_weak(
                    cur, cur - take, std::memory_order_acq_rel, std::memory_order_acquire))
                return take;
        }
    }
    // Return the unused part of a reservation (clamped to [0, taken]: a
    // worker can never refund more than it reserved).
    void refund_worker_budget(int64_t taken, int64_t unused) noexcept {
        if (taken <= 0 || unused <= 0) return;
        if (unused > taken) unused = taken;
        keyed_worker_budget_pool.fetch_add(unused, std::memory_order_acq_rel);
    }
    // Depth limit of a keyed worker's own context (further clamped to what
    // the worker's stack can hold).
    int32_t keyed_worker_max_call_depth = 64;
    // ── Deterministic cleanup (§6.6, task: active-worker destruction) ──────
    // A joinable std::thread's destructor calls std::terminate, so destroying
    // a runtime with an active (not-yet-joined) worker would terminate the
    // process. This destructor joins every still-joinable worker that is NOT
    // the current thread (a thread cannot join itself), and detaches the
    // current thread (if we're being destroyed from within a worker's
    // shared_ptr release — the worker holds shared_ptr<ModuleInstance>, not
    // shared_ptr<RuntimeExtensionState>, so this destructor runs from the
    // ModuleInstance's destruction after the worker has released its
    // shared_ptr and returned; the detach path is defensive for the case
    // where destruction is triggered from the worker thread itself). After
    // this, every std::thread in `threads` is non-joinable, so the vector's
    // destruction does not terminate.
    ~ThreadRuntimeState() {
        // Snapshot the slots (shared_ptr copies) under setup_mutex, then
        // release the lock before joining so workers calling thread_* natives
        // cannot deadlock against this destructor.
        std::vector<std::shared_ptr<ThreadSlot>> all;
        {
            std::lock_guard<std::recursive_mutex> guard(setup_mutex);
            threads.for_each([&](int64_t, std::shared_ptr<ThreadSlot>& s) { all.push_back(s); });
        }
        for (auto& s : all) {
            if (s && s->th.joinable() && s->th.get_id() != std::this_thread::get_id())
                s->th.join();
        }
        for (auto& s : all) {
            if (s && s->th.joinable())  // only the current thread remains joinable
                s->th.detach();
        }
    }
};

// ─── Darwin ARM64 coroutine context-switch save area (Phase 8) ────────────
// plan_MACOS_ARM64.md Phase 8: a small hand-written AAPCS64 context switch
// (src/darwin_arm64_ctx_switch.S) replaces Windows fibers on Apple Silicon —
// `ucontext` is deprecated/problematic on Apple and is NOT used. This struct
// is the callee-saved register + SP/LR save area the switch loads/stores.
//
// LAYOUT (must match src/darwin_arm64_ctx_switch.S exactly):
//   regs[0..9]  = x19, x20, x21, x22, x23, x24, x25, x26, x27, x28  (callee-saved)
//   regs[10]    = x29 (FP)
//   regs[11]    = x30 (LR) — also the resume PC (the switch `ret`s to it)
//   sp          = saved SP (kept 16-byte aligned; the switch preserves it)
// x18 is Apple's platform register — it is deliberately NOT saved/restored
// (the coroutine does not own it). The switch passes no arguments; yield/
// resume values flow through Coroutine::yield_value (mirrors the Windows
// fiber path, which also passes the value out-of-band).
#if defined(__APPLE__) || (defined(__linux__) && defined(__aarch64__))
struct CoroCtx {
    int64_t regs[12];   // x19..x28 (10), x29 (FP), x30 (LR)
    int64_t sp;         // saved stack pointer
    int64_t pad;        // keeps fregs at offset 112 (16-aligned for stp/ldp)
    double  fregs[8];   // d8..d15 (AAPCS64 callee-saved FP regs)
};
// Offsets are hard-coded in src/darwin_arm64_ctx_switch.S.
static_assert(offsetof(CoroCtx, sp) == 96, "CoroCtx::sp offset must match ctx_switch.S");
static_assert(offsetof(CoroCtx, fregs) == 112, "CoroCtx::fregs offset must match ctx_switch.S");
static_assert(sizeof(CoroCtx) == 176, "CoroCtx size must match ctx_switch.S");
#elif defined(__linux__) && defined(__x86_64__)
// Linux x86-64 (SysV AMD64) coroutine context-switch save area.
// Offsets are hard-coded in src/linux_x64_ctx_switch.S.
struct CoroCtx {
    uint64_t rbx;   // [0]
    uint64_t rbp;   // [8]
    uint64_t r12;   // [16]
    uint64_t r13;   // [24]
    uint64_t r14;   // [32]
    uint64_t r15;   // [40]
    uint64_t rsp;   // [48]
    uint64_t rip;   // [56]
    uint32_t mxcsr; // [64]
    uint16_t fcw;   // [68]
    uint16_t pad;   // [70]
};
static_assert(offsetof(CoroCtx, rsp)   == 48, "CoroCtx::rsp offset must match linux_x64_ctx_switch.S");
static_assert(offsetof(CoroCtx, rip)   == 56, "CoroCtx::rip offset must match linux_x64_ctx_switch.S");
static_assert(offsetof(CoroCtx, mxcsr) == 64, "CoroCtx::mxcsr offset must match linux_x64_ctx_switch.S");
static_assert(offsetof(CoroCtx, fcw)   == 68, "CoroCtx::fcw offset must match linux_x64_ctx_switch.S");
static_assert(sizeof(CoroCtx) == 72, "CoroCtx size must match linux_x64_ctx_switch.S");
#endif

// ─── Per-runtime coroutine state (§6.7, replaces ext_coroutine globals) ────
// Mirrors the file-static g_coros / g_coros_free / g_setup_mutex +
// g_ctx/g_dispatch_base/g_slot_count/g_main_fiber shape. §6.7: a suspended
// coroutine can retain machine registers in a fiber context; the coroutine
// contract must explicitly save/restore r15, pin the code generation, and
// avoid leaking one runtime's route state into another fiber. Until dedicated
// tests prove those invariants, coroutine_start in KEYED mode returns a TYPED
// unsupported-mode failure (§6.7 fail-closed). This state is the per-runtime
// container the migration targets; the fail-closed gate is in ext_coroutine.
//
// `last_start_status` records the typed outcome of the most recent
// coroutine_start on this runtime: when keyed mode rejects start, it sets
// unsupported_mode=true so the host can assert the typed failure rather than a
// silent wrong-behavior. Stores NO route material.
struct CoroutineRuntimeState {
    struct Coroutine {
        void*     fiber        = nullptr;   // the Windows fiber (owns the stack)
        void*     entry        = nullptr;   // JIT'd fn entry (identity mode)
        context_t* ctx         = nullptr;
        int64_t   arg          = 0;
        int64_t   yield_value  = 0;
        bool      done         = false;
        bool      started      = false;
        bool      trapped      = false;
        int       trap_reason  = 0;
        void*     caller_fiber = nullptr;
        Coroutine* caller_coro = nullptr;
        bool      in_use       = false;
        bool      running      = false;     // between resume and yield/finish
#if defined(__APPLE__) || (defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__)))
        // Cooperative context switch (Darwin ARM64 / Linux x86-64).
        CoroCtx   coro_ctx     {};
        CoroCtx   caller_ctx   {};
        void*     stack        = nullptr;
        size_t    stack_size   = 0;
#endif
        // Depth budget (frames) this coroutine's own stack can hold with the
        // worst-case frame size; the trampoline clamps max_call_depth to
        // entry depth + this, so deep recursion traps StackOverflow before
        // it reaches the guard region.
        int32_t   depth_budget = 0;
        // The OS thread that started this coroutine. Every native refuses to
        // touch it from any other thread (no cross-thread stack migration;
        // Windows: never SwitchToFiber from a non-fiber thread).
        std::thread::id owner{};
        // Hot-reload external pin (hot_reload_domain.hpp): held from start
        // until done/reset so a suspended coroutine's code page is not
        // reclaimed under it. 0 = none.
        uint64_t  reload_pin   = 0;
        // Precise GC (F36/F46/F60/F62): this coroutine's frames form their OWN
        // shadow-stack segment ending at gc_bridge, a map-less record whose
        // prev is the resumer's head while the coroutine runs (so the resumer
        // chain stays reachable from ctx->gc_frame_head) and nullptr while it
        // is suspended. While suspended, the segment is published on the
        // context's parked list through gc_parked.
        gc::GcFrameRecord gc_bridge {nullptr, nullptr, nullptr};
        gc::GcParkedChain gc_parked {};
        bool      gc_parked_linked = false;
        // Fixed, non-allocating per-side snapshots (F187): exactly one active
        // resumer (the `running` guard) and one pending yield per coroutine.
        // Lives in this (heap) object, not on either stack, so a reset that
        // frees the coroutine stack leaks nothing.
        ContextSwitchState resumer_state;
        ContextSwitchState self_state;
    };
    HandleTable<std::shared_ptr<Coroutine>> coros;   // generation-tagged handles
    std::recursive_mutex                     setup_mutex;
    context_t* ctx           = nullptr;
    void*      dispatch_base = nullptr;
    int64_t    slot_count    = 0;
    void*      main_fiber    = nullptr;   // the thread-as-fiber
    // The typed outcome of the most recent coroutine_start on this runtime.
    struct StartStatus {
        bool ok                = false;  // a coroutine was created
        bool unsupported_mode  = false;  // keyed mode rejected start (§6.7 fail-closed)
        std::string reason;              // structured diagnostic
    };
    StartStatus last_start_status;
};

// ─── The per-runtime container owned by ModuleInstance (§10.3) ─────────────
// Plain data. A ModuleInstance holds a shared_ptr to one of these. The three
// sub-state structs are independently mutex-guarded so a lifecycle tick, a
// thread join, and a coroutine next on the SAME runtime do not contend on one
// lock (mirroring the separate file-static mutexes they replace). The
// container stores NO route material (§6.4, §10.3, §14.6): no route word, no
// expected key, no fingerprint, no digest/verifier. The provider reference
// lives on the ModuleInstance; the extensions reach it through the
// back-pointers in ThreadRuntimeState / CoroutineRuntimeState when they need
// to re-derive a route word transiently at invocation/execution.
struct RuntimeExtensionState {
    LifecycleRuntimeState  lifecycle;
    ThreadRuntimeState     thread;
    CoroutineRuntimeState  coroutine;
};

} // namespace ember
