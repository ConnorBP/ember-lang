// gc.cpp — tracing mark-sweep garbage collector core implementation.
#include "gc.hpp"
#include "safety.hpp"
#include "store_context.hpp"

#include <cstring>
#include <cstdlib>
#include <unordered_set>
#include <initializer_list>

namespace ember::gc {

RefMap refmap_none() { return {}; }
RefMap refmap_words(std::initializer_list<uint32_t> byte_offsets) {
    RefMap r;
    r.ptr_byte_offsets = byte_offsets;
    return r;
}

// Object header (hidden, immediately before the user bytes).
// user_ptr - sizeof(Header) recovers the header.
// The RefMap is stored as a pointer to a separately-allocated array (NOT
// inline) so the header is trivially destructible + std::free is safe.
struct GcHeap::Header {
    uint32_t size;          // user bytes
    uint32_t mark;          // mark bit (0 = unmarked, 1 = marked)
    uint32_t header_bytes;  // total header size (sizeof(Header) + ref_offset bytes) — for recovery
    uint32_t ref_count;     // number of pointer word offsets
    // ref_offset values follow (ref_count * uint32_t), then user bytes.
    const uint32_t* ref_offsets() const {
        return reinterpret_cast<const uint32_t*>(reinterpret_cast<const char*>(this) + sizeof(Header));
    }
};

GcHeap::GcHeap() {}
GcHeap::~GcHeap() { clear(); }

void GcHeap::release_charge(void* obj) {
    auto it = m_charges.find(obj);
    if (it == m_charges.end()) return;
    if (it->second.quota) store_credit(*it->second.quota, it->second.bytes, 1);
    m_charges.erase(it);
}

void* GcHeap::alloc(size_t size, const RefMap& rm) {
    m_last_alloc_oom = false;
    // SAFETY FAILSAFE: throttled RSS check. If an unbounded allocation loop is
    // filling the heap faster than collection reclaims it, this aborts the
    // process before host RAM is exhausted (the incident root cause). Throttled
    // to every ~64 MiB of live-byte growth so it stays out of the hot path.
    if (m_stats.live_bytes >= m_last_rss_check_bytes + (64ull * 1024 * 1024)) {
        safety::check_memory_limit();
        m_last_rss_check_bytes = m_stats.live_bytes;
    }
    // Size cap BEFORE any arithmetic: Header::size is uint32_t and size_t is
    // 32-bit on WASM, so an unchecked `hdr_total + size` could wrap to a tiny
    // malloc followed by a header/trailer write + memset far past it.
    if (size > kMaxGcObjectBytes) return nullptr;
    if (rm.ptr_byte_offsets.size() > (size_t(1) << 20)) return nullptr;  // absurd RefMap
    size_t ref_bytes = rm.ptr_byte_offsets.size() * sizeof(uint32_t);
    // +8 for two 4-byte trailers right before user:
    //   user - 8: uint32_t deleted_flag (0 = live, 1 = explicitly deleted)
    //   user - 4: uint32_t header_bytes (for O(1) header recovery)
    // Padded to kGcUserAlign (16) so the user pointer keeps malloc's alignment
    // (every lambda env / gc_new / `new T` block is >= 8-aligned; 16 on 64-bit).
    size_t hdr_total = (sizeof(Header) + ref_bytes + 8 + (kGcUserAlign - 1)) & ~(kGcUserAlign - 1);
    if (size > SIZE_MAX - hdr_total) return nullptr;
    size_t total = hdr_total + size;
    // Charge per-context StoreQuota (GA-SAFE-12 (4)) when a context is active.
    std::shared_ptr<StoreQuota> quota;
    const uint64_t charged_bytes = uint64_t(size) + STORE_HANDLE_OVERHEAD;
    if (store_context() != nullptr) {
        if (!store_charge(uint64_t(size), quota)) {
            m_last_alloc_oom = true;
            return nullptr;
        }
    }
    void* raw = std::malloc(total);
    if (!raw) {
        if (quota) store_credit(*quota, charged_bytes, 1);
        return nullptr;
    }
    Header* hdr = static_cast<Header*>(raw);
    hdr->size = uint32_t(size);
    hdr->mark = 0;
    hdr->header_bytes = uint32_t(hdr_total);
    hdr->ref_count = uint32_t(rm.ptr_byte_offsets.size());
    if (ref_bytes) {
        std::memcpy(const_cast<uint32_t*>(hdr->ref_offsets()),
                    rm.ptr_byte_offsets.data(), ref_bytes);
    }
    void* user = static_cast<char*>(raw) + hdr_total;
    // Store deleted_flag (0) at user-8 and header_bytes at user-4.
    const uint32_t zero_deleted = 0;
    const uint32_t hb32 = uint32_t(hdr_total);
    std::memcpy(static_cast<char*>(user) - 8, &zero_deleted, 4);
    std::memcpy(static_cast<char*>(user) - 4, &hb32, 4);
    std::memset(user, 0, size);  // deterministic for tests
    try {
        m_live.insert(user);
        if (quota) m_charges.emplace(user, Charge{quota, charged_bytes});   // a copy: the handler below still needs it
    } catch (...) {
        m_live.erase(user);
        if (quota) store_credit(*quota, charged_bytes, 1);
        std::free(raw);
        return nullptr;
    }
    m_stats.live_objects++;
    m_stats.live_bytes += size;
    m_stats.total_allocated++;
    return user;
}

void GcHeap::add_root(void** addr) {
    ++m_roots[addr];
}

// O(1): the old backward linear scan + vector erase made releasing N pins
// O(N^2) (a worker that pinned 2M envs hung host teardown for minutes).
void GcHeap::remove_root(void** addr) {
    auto it = m_roots.find(addr);
    if (it == m_roots.end()) return;
    if (--it->second == 0) m_roots.erase(it);
}

void GcHeap::clear_roots() {
    m_roots.clear();
}

bool GcHeap::is_live(const void* p) const {
    return m_live.count(const_cast<void*>(p)) > 0;
}

bool GcHeap::delete_object(void* p) {
    if (!p) return false;
    auto it = m_live.find(p);
    if (it == m_live.end()) return false;  // double-delete or non-GC pointer: safe no-op
    uint32_t hb = 0;
    std::memcpy(&hb, static_cast<char*>(p) - 4, 4);
    Header* hdr = reinterpret_cast<Header*>(static_cast<char*>(p) - hb);
    if (hdr->size > 0) std::memset(p, 0, hdr->size);  // break cycles / drop outgoing refs
    const uint32_t one_deleted = 1;
    std::memcpy(static_cast<char*>(p) - 8, &one_deleted, 4);
    hdr->mark = 0;
    m_live.erase(it);
    m_stats.live_bytes -= hdr->size;
    m_stats.live_objects--;
    m_stats.freed_objects++;
    m_zombies.insert(p);
    return true;
}

const GcStats& GcHeap::stats() const { return m_stats; }

// --- Trace-callback registration (external root providers) ---

// Dispatch scope: while any callback/observer loop is running, registration
// vectors are append-only (unregister tombstones). RAII so a throwing callback
// still leaves the depth balanced.
struct GcHeap::DispatchScope {
    GcHeap& h;
    explicit DispatchScope(GcHeap& heap) : h(heap) { ++h.m_dispatch_depth; }
    ~DispatchScope() {
        if (--h.m_dispatch_depth == 0 && h.m_needs_compact) h.compact_registrations();
    }
};

void GcHeap::compact_registrations() {
    m_needs_compact = false;
    for (size_t i = m_trace_cbs.size(); i > 0; --i)
        if (!m_trace_cbs[i - 1].fn) m_trace_cbs.erase(m_trace_cbs.begin() + (i - 1));
    for (size_t i = m_barrier_obs.size(); i > 0; --i)
        if (!m_barrier_obs[i - 1].fn) m_barrier_obs.erase(m_barrier_obs.begin() + (i - 1));
}

GcTraceToken GcHeap::register_trace_callback(void* user_data, GcTraceFn fn) {
    if (!fn) return 0;  // 0 == invalid token
    GcTraceToken tok = m_next_trace_token++;
    // Append-only: a dispatch loop in progress iterates only up to its size
    // snapshot, so a callback added mid-collect is not invoked by that cycle.
    m_trace_cbs.push_back(TraceCb{tok, user_data, fn});
    return tok;
}

bool GcHeap::unregister_trace_callback(GcTraceToken token) {
    if (token == 0) return false;
    for (size_t i = 0; i < m_trace_cbs.size(); ++i) {
        if (m_trace_cbs[i].token == token && m_trace_cbs[i].fn) {
            // We do NOT touch user_data here: the caller owns it, so removing
            // the registration must not dereference or retain it.
            if (m_dispatch_depth > 0) {
                // Mid-collect: tombstone (the walk skips null fns, so this
                // callback is never invoked again — even later in this cycle —
                // and no other entry shifts under the walk's index).
                m_trace_cbs[i] = TraceCb{0, nullptr, nullptr};
                m_needs_compact = true;
            } else {
                m_trace_cbs.erase(m_trace_cbs.begin() + i);
            }
            return true;
        }
    }
    return false;  // invalid / already-removed token
}

// GcTraceVisitor::report: validate `candidate` and, if it is a live GC object
// not yet marked, mark it + push onto the worklist. Safe for null / non-GC /
// freed pointers (is_live() returns false for those, so they are ignored).
void GcTraceVisitor::report(void* candidate) {
    ++reported;
    if (!candidate || !heap) return;
    if (heap->is_live(candidate)) {
        heap->mark_and_push(candidate, *worklist);
        return;
    }
    // If a live root still holds a pointer to an explicitly-deleted zombie,
    // keep its tombstoned header alive for this cycle so any aliased deref
    // reads [ptr - 8] == 1 and traps cleanly (zero UAF under ASan).
    if (!heap->m_zombies.empty() && heap->m_zombies.count(candidate) > 0) {
        uint32_t hb = 0;
        std::memcpy(&hb, static_cast<char*>(candidate) - 4, 4);
        reinterpret_cast<GcHeap::Header*>(static_cast<char*>(candidate) - hb)->mark = 1;
    }
}

// mark_and_push: mark `obj` (a live GC object's user bytes) if not already
// marked, then push it onto the worklist so its RefMap edges get traced.
// Shared by the explicit-root loop and the trace-visitor so both feed the SAME
// worklist (and thus the SAME trace phase) — externally-reported roots and
// explicit roots are indistinguishable to the tracer.
void GcHeap::mark_and_push(void* obj, std::vector<void*>& worklist) {
    uint32_t hb;
    std::memcpy(&hb, static_cast<char*>(obj) - 4, 4);
    Header* hdr = reinterpret_cast<Header*>(static_cast<char*>(obj) - hb);
    if (hdr->mark) return;
    hdr->mark = 1;
    worklist.push_back(obj);
}

// --- Write barrier + barrier observer hook ---

GcBarrierToken GcHeap::register_barrier_observer(void* user_data, GcBarrierObserver obs) {
    if (!obs) return 0;
    GcBarrierToken tok = m_next_barrier_token++;
    m_barrier_obs.push_back(BarrierObs{tok, user_data, obs});
    return tok;
}

bool GcHeap::unregister_barrier_observer(GcBarrierToken token) {
    if (token == 0) return false;
    for (size_t i = 0; i < m_barrier_obs.size(); ++i) {
        if (m_barrier_obs[i].token == token && m_barrier_obs[i].fn) {
            // Same lifetime contract as trace callbacks: do NOT touch user_data.
            if (m_dispatch_depth > 0) {
                m_barrier_obs[i] = BarrierObs{0, nullptr, nullptr};  // tombstone
                m_needs_compact = true;
            } else {
                m_barrier_obs.erase(m_barrier_obs.begin() + i);
            }
            return true;
        }
    }
    return false;
}

void GcHeap::write_barrier(void* owner, void* child) {
    // Safely ignore null / non-live values: a barrier is only meaningful when
    // a live owner writes a live child (a real inter-object edge). For the
    // current non-generational collector this is a behavioural no-op beyond
    // the observability surface; the liveness filter keeps the counter + the
    // observers from firing on noise (null writes, non-GC pointers, writes
    // into dead/freed objects).
    if (!owner || !child) return;
    if (!is_live(owner) || !is_live(child)) return;
    m_stats.barrier_calls++;
    if (m_barrier_obs.empty()) return;
    // Index walk over a size snapshot inside a dispatch scope: the vector is
    // append-only while the scope is open (unregister tombstones), so an
    // observer that (un)registers observers never shifts a live entry out of
    // the walk, a removed observer is never invoked again, and observers added
    // during this barrier (appended past n_obs) are not invoked for it.
    DispatchScope scope(*this);
    const size_t n_obs = m_barrier_obs.size();
    for (size_t i = 0; i < n_obs && i < m_barrier_obs.size(); ++i) {
        const BarrierObs obs = m_barrier_obs[i];  // copy: push_back may reallocate
        if (!obs.fn) continue;                    // tombstoned mid-dispatch
        obs.fn(obs.user_data, owner, child);
    }
}

const GcStats& GcHeap::collect() {
    m_stats.collections++;
    m_stats.last_collect_work = 0;
    // Nothing to free: skip the root walk + every trace callback. (Callbacks
    // such as the array/map stores scan their whole store; running them on an
    // empty heap is pure unmetered work a script could loop on.)
    if (m_live.empty() && m_zombies.empty()) return m_stats;

    // Mark phase: worklist starting from explicit roots AND from every
    // registered trace callback's reported candidates. Both feed the SAME
    // worklist via mark_and_push, so externally-supplied roots are traced
    // identically to explicit root slots.
    std::vector<void*> worklist;

    // (1) Explicit root slots.
    for (const auto& kv : m_roots) {
        void** root = kv.first;
        if (!root) continue;
        void* obj = *root;
        if (!obj) continue;
        if (is_live(obj)) {
            mark_and_push(obj, worklist);
        } else if (!m_zombies.empty() && m_zombies.count(obj) > 0) {
            uint32_t hb = 0;
            std::memcpy(&hb, static_cast<char*>(obj) - 4, 4);
            reinterpret_cast<Header*>(static_cast<char*>(obj) - hb)->mark = 1;
        }
    }

    // (2) Trace-callback-reported roots. Each callback receives a visitor
    // wired to this heap + worklist; it reports candidate pointers via
    // visitor.report(), which validates (live?) + marks + pushes. Invalid /
    // non-live / null candidates are silently filtered by the visitor.
    bool sweep_aborted = false;
    size_t reported = 0;
    if (!m_trace_cbs.empty()) {
        GcTraceVisitor vis;
        vis.heap = this;
        vis.worklist = &worklist;
        // Index walk over a size snapshot inside a dispatch scope (see
        // write_barrier): a callback unregistered mid-cycle — by itself or by
        // another callback — is tombstoned and never invoked again, live
        // callbacks are never skipped, and callbacks registered mid-cycle are
        // not invoked by this cycle. No per-collect vector copy.
        DispatchScope scope(*this);
        const size_t n_cbs = m_trace_cbs.size();
        for (size_t i = 0; i < n_cbs && i < m_trace_cbs.size(); ++i) {
            const TraceCb cb = m_trace_cbs[i];  // copy: push_back may reallocate
            if (!cb.fn) continue;                // tombstoned mid-dispatch
            cb.fn(cb.user_data, vis);
        }
        sweep_aborted = vis.sweep_aborted;
        reported = vis.reported;
    }
    m_stats.last_collect_work = m_live.size() + m_roots.size() + reported;

    // Trace: follow each object's pointer word offsets.
    while (!worklist.empty()) {
        void* obj = worklist.back();
        worklist.pop_back();
        uint32_t hb;
        std::memcpy(&hb, static_cast<char*>(obj) - 4, 4);
        Header* hdr = reinterpret_cast<Header*>(static_cast<char*>(obj) - hb);
        for (uint32_t i = 0; i < hdr->ref_count; ++i) {
            uint32_t off = hdr->ref_offsets()[i];
            if (uint64_t(off) + 8 > uint64_t(hdr->size)) continue;
            uint64_t raw = 0;
            std::memcpy(&raw, static_cast<char*>(obj) + off, sizeof(raw));
            void* child = reinterpret_cast<void*>(static_cast<uintptr_t>(raw));
            if (!child) continue;
            if (is_live(child)) {
                mark_and_push(child, worklist);
            } else if (!m_zombies.empty() && m_zombies.count(child) > 0) {
                uint32_t zhb = 0;
                std::memcpy(&zhb, static_cast<char*>(child) - 4, 4);
                reinterpret_cast<Header*>(static_cast<char*>(child) - zhb)->mark = 1;
            }
        }
    }

    // FAIL-SAFE: a root provider could not walk its roots (corrupted chain).
    // Free nothing this cycle — just clear the marks set so far.
    if (sweep_aborted) {
        m_stats.aborted_sweeps++;
        for (void* obj : m_live) {
            uint32_t hb;
            std::memcpy(&hb, static_cast<char*>(obj) - 4, 4);
            reinterpret_cast<Header*>(static_cast<char*>(obj) - hb)->mark = 0;
        }
        for (void* obj : m_zombies) {
            uint32_t hb;
            std::memcpy(&hb, static_cast<char*>(obj) - 4, 4);
            reinterpret_cast<Header*>(static_cast<char*>(obj) - hb)->mark = 0;
        }
        return m_stats;
    }

    // Sweep phase: free unmarked objects, clear marks on survivors.
    std::vector<void*> to_free;
    for (void* obj : m_live) {
        uint32_t hb;
        std::memcpy(&hb, static_cast<char*>(obj) - 4, 4);
        Header* hdr = reinterpret_cast<Header*>(static_cast<char*>(obj) - hb);
        if (hdr->mark) {
            hdr->mark = 0;  // clear for next cycle
        } else {
            to_free.push_back(obj);
        }
    }
    for (void* obj : to_free) {
        uint32_t hb;
        std::memcpy(&hb, static_cast<char*>(obj) - 4, 4);
        Header* hdr = reinterpret_cast<Header*>(static_cast<char*>(obj) - hb);
        m_stats.live_bytes -= hdr->size;
        m_stats.live_objects--;
        m_stats.freed_objects++;
        m_live.erase(obj);
        release_charge(obj);
        std::free(hdr);
    }

    // Reclaim any explicitly-deleted zombies that no root or live object still
    // references. Keep still-referenced zombies tombstoned (with mark cleared).
    if (!m_zombies.empty()) {
        std::vector<void*> z_free;
        for (void* obj : m_zombies) {
            uint32_t hb;
            std::memcpy(&hb, static_cast<char*>(obj) - 4, 4);
            Header* hdr = reinterpret_cast<Header*>(static_cast<char*>(obj) - hb);
            if (hdr->mark) {
                hdr->mark = 0;
            } else {
                z_free.push_back(obj);
            }
        }
        for (void* obj : z_free) {
            uint32_t hb;
            std::memcpy(&hb, static_cast<char*>(obj) - 4, 4);
            Header* hdr = reinterpret_cast<Header*>(static_cast<char*>(obj) - hb);
            m_zombies.erase(obj);
            release_charge(obj);
            std::free(hdr);
        }
    }

    return m_stats;
}

void GcHeap::clear() {
    for (void* obj : m_live) {
        uint32_t hb;
        std::memcpy(&hb, static_cast<char*>(obj) - 4, 4);
        Header* hdr = reinterpret_cast<Header*>(static_cast<char*>(obj) - hb);
        release_charge(obj);
        std::free(hdr);
    }
    for (void* obj : m_zombies) {
        uint32_t hb;
        std::memcpy(&hb, static_cast<char*>(obj) - 4, 4);
        Header* hdr = reinterpret_cast<Header*>(static_cast<char*>(obj) - hb);
        release_charge(obj);
        std::free(hdr);
    }
    m_live.clear();
    m_zombies.clear();
    m_charges.clear();
    m_roots.clear();
    // Drop all trace-callback and barrier-observer registrations WITHOUT
    // touching any caller user_data: the heap held raw pointers into caller
    // storage only for the lifetime of each registration; clearing the vectors
    // drops those references. No dangling callback user data remains. Every
    // previously-issued token is now invalid.
    m_trace_cbs.clear();
    m_barrier_obs.clear();
    m_stats = GcStats{};
    // Leave the token counters as-is (they are monotonic per-heap). Tokens
    // issued before clear() remain invalid because their entries are gone;
    // new registrations continue from the next monotonic value. This keeps
    // tokens globally unique across a heap's lifetime (a recycled token could
    // otherwise refer to a stale registration a caller forgot to drop).
}

} // namespace ember::gc
