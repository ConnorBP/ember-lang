// ext_gc.cpp - ember extension: tracing GC runtime for lambda/coroutine heap.
// See ext_gc.hpp for the scope statement + design (host-owned GcHeap behind a
// pin layer, auto-collect threshold, natives for JIT'd allocation).
//
// A one-TU extension (extensions/README.md purity rule): depends only on ember
// public headers (sema.hpp/ast.hpp/gc.hpp/binding_builder.hpp) + the stdlib.
// The GcHeap itself is in the core ember lib (src/gc.cpp); this extension
// wraps a thread-local instance of it + exposes the pin/collect API + the
// __ember_gc_* natives the codegen calls.
#include "ext_gc.hpp"
#include "ast.hpp"            // type_i64, NativeSig, NativeTable
#include "binding_builder.hpp" // BindingBuilder
#include "gc.hpp"             // ember::gc::GcHeap, RefMap, refmap_none
#include "store_context.hpp"  // store_context() for GA-SAFE-12 (4) OOM trap

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

using namespace ember;

namespace ember::ext_gc {

// The per-thread GcHeap + its pin layer. Thread-local so each OS thread that
// runs ember code gets its own heap (mirrors context_t's per-thread model +
// ext_coroutine's thread-local current-coroutine pointer). A pinned env is a
// heap-allocated root SLOT (a void* holding the env ptr) registered with the
// GcHeap via add_root; the map keyed by env ptr lets gc_unroot_env find + drop
// it. The slot is separately heap-allocated (not inside a vector) so its
// address is stable across other pin/unpin ops (the GcHeap root API holds the
// slot address raw).
//
// PRECISE ROOT SCANNING: in addition to the legacy pin layer (still used by
// the script-visible gc_new/gc_delete), a context can be ATTACHED via
// gc_attach_context, which registers a trace callback that walks the JIT'd
// active-frame chain (context_t::gc_frame_head) + the context's global-root
// descriptor (context_t::gc_global_roots) and reports each mapped slot's
// value as a root. This is the precise path for lambda environments: they are
// NOT pinned at alloc (see gc_alloc_env) and reach the collector only via the
// frame chain (while the owning frame is live) or the global-root descriptor
// (if stored to a typed global). One attached context per thread at a time
// (mirrors context_t's per-thread model); re-attach on a different context
// detaches the previous one.
struct GcRuntime {
    gc::GcHeap heap;
    std::unordered_map<void*, void**> pinned;  // env_ptr -> root slot (a heap-allocated void* holding env_ptr)
    int64_t threshold = 1024;                  // auto-collect base threshold (0 = off)
    // GEOMETRIC auto-collect trigger: the next auto-collect fires when
    // live_objects reaches next_collect_at, which every collect resets to
    // max(threshold, 2 * live_after). A collect that frees little therefore
    // doubles the trigger, so N allocations cost amortised O(1) collection
    // work each (a fixed trigger made every alloc past `threshold` pinned
    // objects run a full mark/sweep that freed nothing: O(N^2)).
    int64_t next_collect_at = 1024;
    // Precise root scanning: the currently-attached context (its trace callback
    // is registered on `heap`, capturing &ctx as user_data). nullptr = no
    // context attached (legacy pin-only behavior). The token lets detach
    // unregister the callback.
    context_t* attached_ctx = nullptr;
    gc::GcTraceToken frame_cb_token = 0;
    // Set once JIT code allocated an UNPINNED (precisely rooted) lambda env on
    // this heap. While no context is attached such envs have no visible roots,
    // so script-triggered collection is refused from then on (fail-safe).
    bool precise_envs = false;
    // WORKER ATTACH (R5): an in-context thread_spawn worker runs script code
    // on a context its host attached on ANOTHER thread (tls_worker_context).
    // While that host attachment is live, this heap roots precisely through
    // the shared context (worker_roots_trace_cb) instead of pinning every env,
    // so closure-heavy worker loops are reclaimed. Never touches the shared
    // ctx->gc_global_roots (the registry holds the host's descriptor).
    context_t* worker_ctx = nullptr;
    gc::GcTraceToken worker_cb_token = 0;
    // Staging RefMap for __ember_gc_ref_begin / _add / _alloc_staged (used for
    // objects with unaligned or >= 512-byte GC pointer offsets).
    gc::RefMap staged_refmap;
};

// ---- host-attached contexts (worker reclamation registry, R5) ----
// ctx -> the global-root descriptor its host passed to gc_attach_context, for
// every context some thread's heap currently has attached. Such a context's
// root sources are AUTHORITATIVE: the running chain (gc_frame_head), the
// suspended-coroutine and blocked-joiner lists, and the typed globals. A
// context NOT in here (the --tick context, `ember bench`, a keyed worker's
// own context, a host that never attached) is not: workers on it keep the
// pin-everything fail-safe. host_reg_mu() is HELD by a worker collect for its
// whole walk, so a host detach waits for an in-flight walk and every later
// worker walk finds the entry gone and aborts its sweep (frees nothing).
// Intentionally leaked statics (usable from late-exiting threads).
struct HostAttach { gc::GcGlobalRoots* roots = nullptr; int32_t heaps = 0; };
static std::mutex& host_reg_mu() { static auto* m = new std::mutex; return *m; }
static std::unordered_map<const context_t*, HostAttach>& host_reg() {
    static auto* m = new std::unordered_map<const context_t*, HostAttach>;
    return *m;
}
static void host_reg_attach(const context_t* ctx, gc::GcGlobalRoots* roots, bool new_heap) {
    std::lock_guard<std::mutex> g(host_reg_mu());
    try {
        HostAttach& e = host_reg()[ctx];
        e.roots = roots;
        if (new_heap) ++e.heaps;
    } catch (...) {
        // Not registered: workers on this ctx keep pinning (fail-safe).
    }
}
static void host_reg_detach(const context_t* ctx) {
    if (!ctx) return;
    std::lock_guard<std::mutex> g(host_reg_mu());
    auto it = host_reg().find(ctx);
    if (it == host_reg().end()) return;
    if (--it->second.heaps <= 0) host_reg().erase(it);
}
static bool host_reg_contains(const context_t* ctx) {
    std::lock_guard<std::mutex> g(host_reg_mu());
    return host_reg().count(ctx) != 0;
}
static void worker_roots_trace_cb(void* user_data, gc::GcTraceVisitor& visitor);

static void worker_detach(GcRuntime* r) {
    if (r->worker_cb_token) r->heap.unregister_trace_callback(r->worker_cb_token);
    r->worker_cb_token = 0;
    r->worker_ctx = nullptr;
}

// Called at the top of every JIT gc native: (re)derive this thread's worker
// attachment from tls_worker_context (set by ext_thread around a worker's
// script call). Leaving the worker call detaches; envs allocated while
// attached are precise, so collects are then refused (precise_envs fail-safe).
static void sync_worker_attach(GcRuntime* r) {
    context_t* w = tls_worker_context;
    if (r->worker_ctx && r->worker_ctx != w) worker_detach(r);
    if (r->attached_ctx || r->worker_ctx || !w) return;
    if (!host_reg_contains(w)) return;   // not authoritative: keep pinning
    r->worker_cb_token = r->heap.register_trace_callback(w, &worker_roots_trace_cb);
    if (r->worker_cb_token) r->worker_ctx = w;
}

static void after_collect(GcRuntime* r) {
    const int64_t live = int64_t(r->heap.stats().live_objects);
    const int64_t twice = live > (INT64_MAX / 2) ? INT64_MAX : live * 2;
    r->next_collect_at = std::max(r->threshold, twice);
}

// Free a runtime's pin slots, then the runtime (its GcHeap dtor frees objects).
// O(N) in the number of pins (R5): drop the heap's whole root list once, then
// free the slots — never one remove_root per pin (that was O(N^2) and hung
// host teardown for minutes after a worker pinned millions of envs).
static void free_pin_slots(GcRuntime* r) {
    r->heap.clear_roots();
    for (auto& kv : r->pinned) delete kv.second;
    r->pinned.clear();
}

static void destroy_runtime(std::unique_ptr<GcRuntime> r) {
    if (!r) return;
    free_pin_slots(r.get());
    if (r->attached_ctx) host_reg_detach(r->attached_ctx);
    r->attached_ctx = nullptr;
    r->worker_ctx = nullptr;
    r = nullptr;
}

// RETIRED heaps (M5): a GcRuntime is per OS thread. When a thread that ran
// script code (a thread_spawn worker, a --tick thread) exits, its heap may
// still own envs that escaped to a typed global or a host-held lambda; freeing
// them at thread exit would leave those dangling. Instead the thread-exit
// hook moves a runtime that still has live objects onto this process-wide
// list; gc_reset (host teardown) frees the list. Intentionally leaked storage
// (never destroyed during static teardown, so a late-exiting thread can still
// retire into it).
static std::mutex& retired_mu() { static auto* m = new std::mutex; return *m; }
static std::vector<std::unique_ptr<GcRuntime>>& retired_rts() {
    static auto* v = new std::vector<std::unique_ptr<GcRuntime>>;
    return *v;
}

struct RtHolder {
    std::unique_ptr<GcRuntime> p;
    ~RtHolder() {
        if (!p) return;
        worker_detach(p.get());   // never walk a shared context again
        if (p->heap.stats().live_objects == 0) { destroy_runtime(std::move(p)); return; }
        // Detach (this thread will never collect again) but keep every object.
        if (p->attached_ctx) host_reg_detach(p->attached_ctx);
        p->attached_ctx = nullptr;
        try {
            std::lock_guard<std::mutex> g(retired_mu());
            retired_rts().push_back(std::move(p));
        } catch (...) {
            (void)p.release();  // cannot record it: leak (never free live objects)
        }
    }
};
static thread_local RtHolder g_rt;

// Lazily create the thread-local runtime (so a thread that never calls gc_init
// but does call gc_alloc_env still works -- gc_init just pre-creates it + sets
// the threshold). Returns nullptr only on a genuine allocation failure.
static GcRuntime* rt() {
    if (!g_rt.p) g_rt.p = std::make_unique<GcRuntime>();
    return g_rt.p.get();
}

// ---- host setup / reset ----
bool gc_init() {
    return rt() != nullptr;
}

void gc_reset() {
    // Host teardown: free heaps retired by exited script threads (M5) too.
    {
        std::vector<std::unique_ptr<GcRuntime>> drop;
        {
            std::lock_guard<std::mutex> g(retired_mu());
            drop.swap(retired_rts());
        }
        for (auto& r : drop) destroy_runtime(std::move(r));
    }
    if (!g_rt.p) return;
    // Unregister every pin slot from the heap, free the slot, then clear the
    // heap. clear() frees all objects + drops the heap's own root list, but we
    // free the pin slots ourselves first (the heap's root list holds raw
    // pointers into our map's slots; clear() drops the list without freeing
    // them, so a leak here would be real if we did not do it).
    GcRuntime* cur = g_rt.p.get();
    free_pin_slots(cur);   // O(N): one clear_roots, then free every slot
    // If a context is still attached (the host called gc_reset without
    // detaching first), clear its global-roots pointer so it does not dangle
    // after the heap's registrations are dropped. The trace callback is gone
    // after heap.clear() below, so no collect would dereference it anyway, but
    // a clean pointer is safer for a host that inspects the context post-reset.
    if (cur->attached_ctx) {
        host_reg_detach(cur->attached_ctx);
        cur->attached_ctx->gc_global_roots = nullptr;
    }
    cur->attached_ctx = nullptr;
    cur->worker_ctx = nullptr;
    cur->worker_cb_token = 0;
    cur->frame_cb_token = 0;
    cur->precise_envs = false;
    cur->next_collect_at = cur->threshold;
    cur->staged_refmap.ptr_byte_offsets.clear();
    cur->heap.clear();
}

// ---- pin / unpin ----
static bool pin_env(void* env) {
    GcRuntime* r = rt();
    if (!r || !r->heap.is_live(env)) return false;
    if (r->pinned.count(env)) return true;  // already pinned (idempotent)
    // slot is a heap-allocated void* (a void**) holding env; the GcHeap root
    // API takes the slot's address (void**) + reads *slot to find the env.
    void** slot = new (std::nothrow) void*;
    if (!slot) return false;
    *slot = env;
    r->heap.add_root(slot);
    r->pinned[env] = slot;
    return true;
}

static bool unpin_env(void* env) {
    GcRuntime* r = rt();
    if (!r) return false;
    auto it = r->pinned.find(env);
    if (it == r->pinned.end()) return false;
    r->heap.remove_root(it->second);  // it->second is the void** slot
    delete it->second;
    r->pinned.erase(it);
    return true;
}

bool gc_root_env(int64_t ptr) {
    return pin_env(reinterpret_cast<void*>(ptr));
}

bool gc_unroot_env(int64_t ptr) {
    return unpin_env(reinterpret_cast<void*>(ptr));
}

// ---- the managed-allocation API ----
// PRECISE ROOT SCANNING (lambda env path): a freshly-allocated env is NOT
// permanently pinned. Instead, the env reaches the collector via the JIT'd
// active-frame chain (the env_ptr is stored into a frame slot the frame's
// GcFrameMap lists, so while the owning frame is live the collector marks it)
// or, if the lambda escapes to a typed global, via the global-root descriptor.
// The caller's generated code stores the returned ptr into the rooted frame
// slot IMMEDIATELY after the alloc returns, before any other allocation, so the
// env is reachable by the next collect.
//
// AUTO-COLLECT WINDOW: to avoid a collect firing between the alloc and the
// first rooted store (which would reap an unrooted env), the threshold check
// runs BEFORE the alloc (collect-then-alloc), never after. A collect-then-alloc
// means the new env is the newest object and the next collect is at the NEXT
// alloc (or an explicit gc_collect), by which time the env is stored in a frame
// slot and reachable via the chain. This closes the allocation-to-first-store
// window without a pin.
//
// SCRIPT-VISIBLE gc_new keeps the legacy pin path (alloc + pin): a script-held
// raw i64 handle is typed i64 to the compiler, so the frame map cannot track it
// (the slot is not a known GC pointer). gc_delete unpins. This is the user-
// facing new/delete and is separate from the precise lambda-env tracking.
// Script-triggered collection is allowed only when every root of every
// unpinned object is visible: a context is attached on this thread, or no
// precisely-rooted (unpinned) lambda env was ever allocated on this heap (the
// only unpinned objects are then gc_delete'd gc_new blocks the script released).
static bool script_collect_allowed(const GcRuntime* r) {
    return r->attached_ctx != nullptr || r->worker_ctx != nullptr || !r->precise_envs;
}

// The context a script collection is metered against: the attached context,
// else the context this thread declared it is running (tls_worker_context:
// ext_thread sets it around a thread_spawn worker's call, so a worker's
// collect loop is metered too; ember_cli's pipe / live / --load-em set it for
// metering only, without attaching). nullptr = UNMETERED: no context is
// known, so script collections are neither charged nor refused (see below).
static context_t* metered_ctx(const GcRuntime* r) {
    return r->attached_ctx ? r->attached_ctx : tls_worker_context;
}

// RC58 (round 3): the metered context's budget is exhausted. The charge below
// saturates budget_remaining at 0 and the trap only fires at the next budget
// check (function entry or loop back-edge on the JIT backends), so a function
// with K straight-line gc_collect() calls over L live objects used to run K*L
// collector work past the budget. Once the budget is exhausted a script-
// triggered collection is REFUSED (gc_collect returns 0, an auto-collect-
// before-alloc is skipped and the allocation proceeds). With a METERED
// context (metered_ctx() != nullptr), collector work done for a script is
// therefore bounded, per budget refill, by its budget plus the one cycle that
// crossed zero. With NO metered context (no gc_attach_context on this thread
// and no tls_worker_context) nothing is charged and nothing is refused:
// collector work is unmetered, so a host that runs untrusted scripts must
// attach (or declare) the context it calls them with. Script code itself
// never leaves the budget at <= 0 (every check traps on remaining <= cost
// before subtracting), so only collection work gets here. INT64_MAX (= unset)
// is never exhausted. The host API gc_collect() below is never metered.
static bool collect_budget_exhausted(const GcRuntime* r) {
    const context_t* ctx = metered_ctx(r);
    return ctx && ctx->budget_remaining <= 0;
}

// Charge the metered context's execution budget for collection work done on
// behalf of a script native (live objects + root slots + trace candidates —
// e.g. every element of every i64 array store). Saturates at 0; the JIT's
// next budget check then traps BudgetExceeded (the interpreter re-checks
// right after the native returns), and further script collections are
// refused (collect_budget_exhausted). INT64_MAX (= unset) stays huge.
static void charge_collect_work(GcRuntime* r) {
    context_t* ctx = metered_ctx(r);
    if (!ctx) return;
    const int64_t work = int64_t(std::min<size_t>(r->heap.stats().last_collect_work,
                                                  size_t(INT64_MAX)));
    if (work <= 0) return;
    ctx->budget_remaining = ctx->budget_remaining > work ? ctx->budget_remaining - work : 0;
}

// Collect-then-alloc core shared by the host API and the JIT natives.
//   script: called from JIT code (natives) — fail-safe rules apply.
//   pin:    pin the new object (gc_new; or a script env with no visible roots).
static int64_t alloc_impl(GcRuntime* r, int64_t size, bool script, bool pin,
                          const gc::RefMap& rm) {
    // Size cap on the int64 value, BEFORE the size_t conversion (size_t is
    // 32-bit on WASM: 2^32+16 would otherwise truncate to a 16-byte object).
    if (!r || size <= 0 || uint64_t(size) > uint64_t(gc::kMaxGcObjectBytes)) return 0;
    // Collect-then-alloc (see the comment above): close the auto-collect window
    // between alloc and the first rooted store. threshold == 0 disables auto.
    // Include tombstoned zombies so tight `new`/`delete` loops stay O(1) bounded.
    // A script allocation skips the auto-collect once the metered budget is
    // exhausted (RC58): the allocation itself still proceeds.
    const size_t total_objs = r->heap.stats().live_objects + r->heap.zombie_count();
    if (r->threshold > 0 &&
        int64_t(total_objs) >= std::max(r->threshold, r->next_collect_at) &&
        (!script || (script_collect_allowed(r) && !collect_budget_exhausted(r)))) {
        r->heap.collect();
        after_collect(r);
        if (script) charge_collect_work(r);
    }
    void* obj = r->heap.alloc(size_t(size), rm);
    if (!obj && r->heap.last_alloc_oom()) {
        // Quota hit: collect once (reclaiming unreachable objects/zombies) and retry.
        if (!script || (script_collect_allowed(r) && !collect_budget_exhausted(r))) {
            r->heap.collect();
            after_collect(r);
            if (script) charge_collect_work(r);
            obj = r->heap.alloc(size_t(size), rm);
        }
        if (!obj && r->heap.last_alloc_oom()) {
            if (context_t* ctx = store_context()) {
                raise_pending_trap(ctx, TrapReason::OutOfMemory, "gc heap quota exceeded");
            }
            return 0;
        }
    }
    if (!obj) return 0;
    if (pin && !pin_env(obj)) {
        // Cannot pin -> report allocation failure. The obj was never published
        // (no frame/global holds it), so leaving it unrooted is safe: a later
        // collect reclaims it.
        return 0;
    }
    return int64_t(reinterpret_cast<uintptr_t>(obj));
}

static gc::RefMap refmap_from_mask(uint64_t mask) {
    gc::RefMap rm;
    if (mask == 0) return rm;
    for (uint32_t bit = 0; bit < 64; ++bit) {
        if ((mask >> bit) & 1ull) rm.ptr_byte_offsets.push_back(bit * 8u);
    }
    return rm;
}

int64_t gc_alloc_env(int64_t size) {
    // Host API: NOT pinned — reachability is determined by the frame chain /
    // global-root descriptor / explicit pin (gc_root_env). Returning here is
    // safe because the next collect is at the next alloc, by which point the
    // env is stored.
    return alloc_impl(rt(), size, /*script=*/false, /*pin=*/false, gc::refmap_none());
}

int64_t gc_alloc_obj(int64_t size, const gc::RefMap& rm) {
    return alloc_impl(rt(), size, /*script=*/false, /*pin=*/false, rm);
}

bool gc_delete_obj(int64_t ptr) {
    GcRuntime* r = rt();
    if (!r || ptr == 0) return false;
    void* p = reinterpret_cast<void*>(uintptr_t(ptr));
    // Unpin if it was pinned (e.g. unattached fail-safe or explicit pin).
    unpin_env(p);
    return r->heap.delete_object(p);
}

int64_t gc_collect() {
    GcRuntime* r = rt();
    if (!r) return 0;
    size_t before = r->heap.stats().freed_objects;
    r->heap.collect();
    after_collect(r);
    size_t after = r->heap.stats().freed_objects;
    // The freed count for THIS cycle = the delta (cumulative freed grew).
    return int64_t(after - before);
}

int64_t gc_live_count() {
    GcRuntime* r = rt();
    return r ? int64_t(r->heap.stats().live_objects) : 0;
}

void gc_set_threshold(int64_t n) {
    GcRuntime* r = rt();
    if (r) { r->threshold = n; r->next_collect_at = n; }
}

bool gc_is_live(int64_t ptr) {
    GcRuntime* r = rt();
    if (!r) return false;
    return r->heap.is_live(reinterpret_cast<void*>(ptr));
}

int64_t gc_freed_count() {
    GcRuntime* r = rt();
    return r ? int64_t(r->heap.stats().freed_objects) : 0;
}

// Cumulative write-barrier call count (stats().barrier_calls) — the count of
// valid (live owner + live child) barrier events. Test helper for verifying
// generated code emits barrier calls at GC-child-into-GC-object store sites.
int64_t gc_barrier_count() {
    GcRuntime* r = rt();
    return r ? int64_t(r->heap.stats().barrier_calls) : 0;
}

// ---- thread-runtime facade: trace-callback + write-barrier access for ----
// ---- other extensions (operates on the current thread-local heap).    ----
// These forward to r->heap without exposing GcRuntime to the caller (rt() is
// file-static; the header only declares these functions + the gc:: types).
// gc_reset() calls heap.clear(), which invalidates every outstanding token.

gc::GcTraceToken gc_register_trace_callback(void* user_data, gc::GcTraceFn fn) {
    GcRuntime* r = rt();
    if (!r) return 0;
    return r->heap.register_trace_callback(user_data, fn);
}

bool gc_unregister_trace_callback(gc::GcTraceToken token) {
    GcRuntime* r = rt();
    if (!r) return false;
    return r->heap.unregister_trace_callback(token);
}

void gc_write_barrier(void* owner, void* child) {
    GcRuntime* r = rt();
    if (!r) return;  // no thread-local heap yet -> safe no-op
    r->heap.write_barrier(owner, child);
}

gc::GcBarrierToken gc_register_barrier_observer(void* user_data,
                                                 gc::GcBarrierObserver obs) {
    GcRuntime* r = rt();
    if (!r) return 0;
    return r->heap.register_barrier_observer(user_data, obs);
}

bool gc_unregister_barrier_observer(gc::GcBarrierToken token) {
    GcRuntime* r = rt();
    if (!r) return false;
    return r->heap.unregister_barrier_observer(token);
}

// Non-creating existence probe: returns whether the thread-local GC runtime
// exists WITHOUT lazily creating it (unlike rt(), which every other facade
// function calls). Other extensions gate their GC work (trace-callback
// registration + write barriers) on this so a thread that never called gc_init
// stays in pure non-GC mode -- no inert GcHeap is ever materialized there.
bool gc_runtime_initialized() {
    return g_rt.p != nullptr;
}

// ---- precise root scanning: the frame-chain + global-roots trace callback ----
// Registered on the heap by gc_attach_context with user_data = &ctx. On every
// collect() the heap invokes this callback; it walks the JIT'd active-frame
// chain (ctx->gc_frame_head) and the context's global-root descriptor
// (ctx->gc_global_roots) and reports each mapped slot's value as a root
// candidate via the visitor. The GC validates each candidate (live?) and feeds
// valid ones into the mark worklist (the c1 trace-callback contract). Stale
// slots (a freed env still referenced by a not-yet-unlinked frame record after a
// trap longjmp) are safely ignored by the visitor's liveness check.
// Hop cap for one shadow-stack chain walk. A well-formed chain has at most
// one record per active frame (bounded by max_call_depth per stack); a walk
// that exceeds this, or meets a self-linked record, is walking a corrupted /
// dangling chain — fail SAFE (abort the sweep) instead of hanging the host or
// freeing objects whose roots sit in the unwalked part.
static constexpr size_t kMaxChainHops = size_t(1) << 20;
static constexpr size_t kMaxParkedChains = size_t(1) << 21;

// Report every mapped slot of one chain. Map-less records (coroutine bridge
// records) carry no slots; the walk continues through them.
static bool walk_chain(gc::GcFrameRecord* head, gc::GcTraceVisitor& visitor) {
    size_t hops = 0;
    for (gc::GcFrameRecord* rec = head; rec != nullptr; rec = rec->prev) {
        if (++hops > kMaxChainHops || rec->prev == rec) return false;
        if (!rec->map || rec->map->offs.empty()) continue;
        const uintptr_t base = reinterpret_cast<uintptr_t>(rec->frame_base);
        for (int32_t off : rec->map->offs) {
            // The slot address is base + off (off is rbp-relative, negative).
            // Use memcpy so packed-struct fields at arbitrary byte offsets are
            // 100% UBSan-clean.
            void* ptr = nullptr;
            std::memcpy(&ptr, reinterpret_cast<const char*>(base) + intptr_t(off), sizeof(ptr));
            visitor.report(ptr);
        }
    }
    return true;
}

// Walk every chain of an intrusive parked list (suspended coroutines, blocked
// joiners). false = the list itself is corrupt / over-long (abort the sweep).
static bool walk_parked_list(gc::GcParkedChain* first, gc::GcTraceVisitor& visitor) {
    size_t n = 0;
    for (gc::GcParkedChain* p = first; p != nullptr; p = p->next) {
        if (++n > kMaxParkedChains || p->next == p) return false;
        if (!walk_chain(p->head, visitor)) return false;
    }
    return true;
}

static void walk_context_roots(context_t* ctx, const gc::GcGlobalRoots* groots,
                               gc::GcTraceVisitor& visitor) {
    // Walk the shadow stack: each active frame's mapped GC-pointer slots.
    if (!walk_chain(ctx->gc_frame_head, visitor)) { visitor.abort_sweep(); return; }
    // Walk every PARKED chain (suspended coroutine stacks): their frames are
    // live but not on the executing stack's chain.
    if (ctx->gc_parked_chains &&
        !walk_parked_list(*ctx->gc_parked_chains, visitor)) { visitor.abort_sweep(); return; }
    // Walk every BLOCKED JOINER's chain (legacy in-context threads): a thread
    // blocked in thread_join keeps live frames on its own stack while another
    // thread runs on this context; its envs (incl. main-heap envs a worker
    // loaded from a global) must stay rooted.
    if (!walk_parked_list(ctx->gc_blocked_joiners, visitor)) { visitor.abort_sweep(); return; }
    // Walk the typed-global GC-pointer words.
    if (groots && !groots->empty()) {
        const uint64_t gbase = groots->base;
        for (int32_t off : groots->offs) {
            void* ptr = nullptr;
            std::memcpy(&ptr, reinterpret_cast<const char*>(uintptr_t(gbase)) + intptr_t(off), sizeof(ptr));
            visitor.report(ptr);
        }
    }
}

// The host-attached context's own collector (its thread runs under the
// context's call_mutex whenever script code calls a gc native).
static void context_roots_trace_cb(void* user_data, gc::GcTraceVisitor& visitor) {
    auto* ctx = reinterpret_cast<context_t*>(user_data);
    if (!ctx) return;
    walk_context_roots(ctx, ctx->gc_global_roots, visitor);
}

// A WORKER heap's collector (R5): runs on an in-context worker thread that
// holds the shared context's call_mutex, so the running chain is the
// worker's own frames, every other thread with live frames on this context
// is a blocked joiner (ctx->gc_blocked_joiners) and suspended coroutines are
// parked — the same complete root set the host's collector sees. The typed
// globals come from the HOST's registered descriptor (never the shared
// ctx->gc_global_roots field, which the host may rewrite concurrently).
// Holds host_reg_mu() across the walk; if the host detached meanwhile the
// roots are no longer authoritative and the sweep is aborted (fail-safe).
static void worker_roots_trace_cb(void* user_data, gc::GcTraceVisitor& visitor) {
    auto* ctx = reinterpret_cast<context_t*>(user_data);
    std::lock_guard<std::mutex> g(host_reg_mu());
    auto it = host_reg().find(ctx);
    if (!ctx || it == host_reg().end()) { visitor.abort_sweep(); return; }
    walk_context_roots(ctx, it->second.roots, visitor);
}

bool gc_attach_context(context_t* ctx, gc::GcGlobalRoots* global_roots) {
    GcRuntime* r = rt();
    if (!r || !ctx) return false;
    // Re-attach on a DIFFERENT context detaches the previous one first (one
    // attached context per thread). Re-attach on the SAME context just updates
    // the global-roots pointer (idempotent, no double-registration).
    if (r->attached_ctx && r->attached_ctx != ctx && r->frame_cb_token != 0) {
        r->heap.unregister_trace_callback(r->frame_cb_token);
        r->frame_cb_token = 0;
    }
    const bool new_heap = r->attached_ctx != ctx;
    if (new_heap && r->attached_ctx) host_reg_detach(r->attached_ctx);
    worker_detach(r);   // a host attachment supersedes a worker attachment
    if (r->frame_cb_token == 0) {
        r->frame_cb_token = r->heap.register_trace_callback(ctx, &context_roots_trace_cb);
    }
    r->attached_ctx = ctx;
    ctx->gc_global_roots = global_roots;
    host_reg_attach(ctx, global_roots, new_heap);
    return r->frame_cb_token != 0;
}

void gc_detach_context(context_t* ctx) {
    GcRuntime* r = g_rt.p.get();  // no lazy create: detach is a teardown path
    if (!r) return;
    if (r->frame_cb_token != 0) {
        r->heap.unregister_trace_callback(r->frame_cb_token);
        r->frame_cb_token = 0;
    }
    // Leave the registry first: waits for any worker walk in flight; later
    // worker walks on this context abort their sweep.
    if (r->attached_ctx) host_reg_detach(r->attached_ctx);
    if (ctx) ctx->gc_global_roots = nullptr;
    r->attached_ctx = nullptr;
}

// ---- the natives (JIT'd code calls these by name) ----
extern "C" {

// __ember_gc_alloc_env(i64 size) -> i64 ptr
// Allocate + pin a lambda env of `size` user bytes. Returns the env pointer as
// an i64 (0 on failure). codegen's lambda-env case calls this when
// CodeGenCtx::use_gc_env is set, then copies each capture into [ptr + offset]
// and stores ptr as the lambda value's env_ptr half.
static int64_t n_gc_alloc_env(int64_t size) {
    GcRuntime* r = rt();
    if (!r) return 0;
    sync_worker_attach(r);
    const bool attached = r->attached_ctx != nullptr || r->worker_ctx != nullptr;
    int64_t p = alloc_impl(r, size, /*script=*/true, /*pin=*/!attached, gc::refmap_none());
    if (p && attached) r->precise_envs = true;
    return p;
}

// __ember_gc_alloc_obj(i64 size, i64 ref_mask) -> i64 ptr
// Allocate a GC-managed object (`new T`, by-ref shared mutable cell, or
// RefMap-bearing lambda env). Bit k of uint64_t(ref_mask) marks byte offset
// k*8 as a GC pointer field.
static int64_t n_gc_alloc_obj(int64_t size, int64_t ref_mask) {
    GcRuntime* r = rt();
    if (!r) return 0;
    sync_worker_attach(r);
    const bool attached = r->attached_ctx != nullptr || r->worker_ctx != nullptr;
    gc::RefMap rm = refmap_from_mask(uint64_t(ref_mask));
    int64_t p = alloc_impl(r, size, /*script=*/true, /*pin=*/!attached, rm);
    if (p && attached) r->precise_envs = true;
    return p;
}

// General RefMap staging natives for objects with unaligned or >= 512-byte
// GC pointer offsets.
static int64_t n_gc_ref_begin() {
    GcRuntime* r = rt();
    if (r) r->staged_refmap.ptr_byte_offsets.clear();
    return 0;
}

static int64_t n_gc_ref_add(int64_t byte_off) {
    GcRuntime* r = rt();
    if (r && byte_off >= 0 && uint64_t(byte_off) <= uint64_t(gc::kMaxGcObjectBytes) &&
        r->staged_refmap.ptr_byte_offsets.size() < 65536u) {
        try {
            r->staged_refmap.ptr_byte_offsets.push_back(uint32_t(byte_off));
        } catch (const std::bad_alloc&) {}
    }
    return 0;
}

static int64_t n_gc_alloc_staged(int64_t size) {
    GcRuntime* r = rt();
    if (!r) return 0;
    sync_worker_attach(r);
    const bool attached = r->attached_ctx != nullptr || r->worker_ctx != nullptr;
    gc::RefMap rm;
    rm.ptr_byte_offsets.swap(r->staged_refmap.ptr_byte_offsets);
    int64_t p = alloc_impl(r, size, /*script=*/true, /*pin=*/!attached, rm);
    if (p && attached) r->precise_envs = true;
    return p;
}

// __ember_gc_delete_obj(i64 ptr) -> i64 ok
// Explicit early release (`delete p;`). Safe and idempotent on null / double-delete.
static int64_t n_gc_delete_obj(int64_t ptr) {
    return gc_delete_obj(ptr) ? 1 : 0;
}

// __ember_gc_collect() -> i64 freed
// Run a collection cycle. Returns the number of objects freed this cycle.
// Pinned envs survive; unpinned unreachable envs are swept.
static int64_t n_gc_collect() {
    GcRuntime* r = rt();
    if (!r) return 0;
    sync_worker_attach(r);
    // FAIL-SAFE: an unattached heap holding precisely-rooted envs has no
    // visible roots for them; refuse rather than sweep live envs.
    if (!script_collect_allowed(r)) return 0;
    // RC58: no unmetered collector work once the budget is exhausted (see
    // collect_budget_exhausted). Refused -> 0 freed, nothing walked.
    if (collect_budget_exhausted(r)) return 0;
    int64_t freed = gc_collect();
    charge_collect_work(r);
    return freed;
}

// __ember_gc_live() -> i64 count
// Live object count on this thread's heap. Test/diagnostic native.
static int64_t n_gc_live() {
    return gc_live_count();
}

// ---- script-visible new/delete natives (full GC integration task) ----
// These are the user-facing surface for script-visible heap objects: a script
// can `gc_new(size)` to allocate a raw GC heap object (pinned, so it survives
// auto-collects), `gc_delete(ptr)` to unroot it (mark it collectable), and
// `gc_collect()`/`gc_live()` to run a collection cycle + observe the live
// count. This is the v1 new/delete: a raw handle (i64) the script can hold +
// release, with the tracing GC reclaiming unreachable (unpinned) objects.
// `new Type{...}` syntax with typed field access needs a pointer type system
// (ember's structs are value types today) — that is the documented follow-up;
// these natives are the heap-management substrate it would build on.
//
// NOTE: a gc_new'd object is NOT tracked by the precise frame-chain scanner (its
// script-held handle is typed i64 to the compiler, so the frame map does not
// list it as a GC pointer). It uses the LEGACY pin layer: alloc + pin, gc_delete
// unpins. This is separate from the lambda-env precise path (which does NOT pin
// and relies on the frame chain / global roots). gc_alloc_env itself no longer
// pins (the lambda-env path), so gc_new pins explicitly here.
static int64_t n_gc_new(int64_t size) {
    // alloc + legacy pin (script-held i64 handles are invisible to the frame
    // maps). Size-capped (kMaxGcObjectBytes) before any size_t conversion.
    GcRuntime* r = rt();
    if (!r) return 0;
    sync_worker_attach(r);   // its auto-collect may then run precisely
    return alloc_impl(r, size, /*script=*/true, /*pin=*/true, gc::refmap_none());
}

static int64_t n_gc_delete(int64_t ptr) {
    return gc_unroot_env(ptr) ? 1 : 0;  // unpin -> collectable; 1 if it was pinned
}

// __ember_gc_write_barrier(i64 owner, i64 child) -> i64 (0)
// The c1 write barrier, called by generated code whenever it stores a GC child
// into a GC-managed object. Safely ignores null / non-live owner or child (the
// c1 contract), so it is safe to call unconditionally from generated write
// sites. The current non-generational collector does not need a remembered set,
// so the observable effect is only a registered barrier observer +
// stats().barrier_calls — the extension surface a future generational collector
// would build on. Returns 0 (the i64 placeholder so the native has a stable
// i64(i64,i64) Win64 binding the codegen can resolve by name).
static int64_t n_gc_write_barrier(int64_t owner, int64_t child) {
    gc_write_barrier(reinterpret_cast<void*>(owner), reinterpret_cast<void*>(child));
    return 0;
}

} // extern "C"

// ---- registration ----
void register_natives(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    Type T = type_i64();
    // The alloc native takes an i64 size and returns an i64 pointer (the env
    // handle). collect/live take no args and return i64 counts. All three are
    // internal (__ember_ prefix, mirroring __ember_coro_yield) so they do not
    // collide with user fns + are clearly engine-internal.
    b.add("__ember_gc_alloc_env", T, {T}, (void*)&n_gc_alloc_env);
    b.add("__ember_gc_alloc_obj", T, {T, T}, (void*)&n_gc_alloc_obj);
    b.add("__ember_gc_ref_begin", T, {}, (void*)&n_gc_ref_begin);
    b.add("__ember_gc_ref_add",   T, {T}, (void*)&n_gc_ref_add);
    b.add("__ember_gc_alloc_staged", T, {T}, (void*)&n_gc_alloc_staged);
    b.add("__ember_gc_delete_obj", T, {T}, (void*)&n_gc_delete_obj);
    b.add("__ember_gc_collect",    T, {}, (void*)&n_gc_collect);
    b.add("__ember_gc_live",       T, {}, (void*)&n_gc_live);
    // Write barrier native (c1): generated code calls this when storing a GC
    // child into a GC-managed object. i64(i64,i64) Win64 binding.
    b.add("__ember_gc_write_barrier", T, {T, T}, (void*)&n_gc_write_barrier);
    // Script-visible new/delete (full GC integration): gc_new(size)->ptr
    // (alloc+pin), gc_delete(ptr)->i64 (unroot), gc_collect()->freed,
    // gc_live()->count. User-facing names (no __ember_ prefix) so a script
    // calls them directly; they share the same host heap as lambda envs.
    b.add("gc_new",     T, {T},  (void*)&n_gc_new);
    b.add("gc_delete",  T, {T},  (void*)&n_gc_delete);
    b.add("gc_collect", T, {},   (void*)&n_gc_collect);
    b.add("gc_live",    T, {},   (void*)&n_gc_live);
    NativeTable t = b.build();
    for (auto& kv : t.natives) m[kv.first] = std::move(kv.second);
}

} // namespace ember::ext_gc
