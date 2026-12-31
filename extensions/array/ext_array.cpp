// ext_array.cpp - ember extension: array<T> host-store type.
// Relocated from prism/src/prism/prism_script_host.cpp (array block) during
// the restructure Section 6 audit. The host keeps a thin prism::GetArrayBytes
// wrapper (in prism_script_host.cpp) that forwards to get_bytes(), so
// shader_api.cpp's custom draw calls and the host's read_bulk native are
// unchanged. The store, handle ABI, bounds-check convention, and get/set
// natives are unchanged.
#include "ext_array.hpp"
#include "ast.hpp"
#include "binding_builder.hpp"  // BindingBuilder: deduped I/H/add registration
#include "../gc/ext_gc.hpp"     // c1 GC trace-callback + write-barrier facade
#include "handle_table.hpp"     // generation-tagged handles (GA-SAFE-03)
#include <algorithm>
#include <cstring>
#include <functional>
#include <limits>
#include <mutex>
#include <new>
#include <stdexcept>
#include <vector>

using namespace ember;  // bind_handle, BindingBuilder, type_* singletons

namespace ember::ext_array {

// --- array<T> host store (opaque i64 handle; host owns the byte vector + elem_size) ---
struct ArraySlot { std::vector<uint8_t> bytes; int64_t elem_size = 1; };
// Generation-tagged handles (src/handle_table.hpp). The table's own mutex
// serializes every store operation (alloc, lookup, per-slot byte mutation) so
// concurrent context_t's calling array natives cannot race on growth (Sec-5).
static HandleTable<ArraySlot> g_arrays;
using ALock = HandleTable<ArraySlot>::Locked;
// A single extension container is limited to 1 GiB.  This is checked before
// every allocation/growth so script sizes cannot wrap size_t or exhaust the
// host through one array.
static constexpr size_t MAX_CONTAINER_BYTES = size_t(1) << 30;
static bool checked_bytes(int64_t elem_size, int64_t count, size_t* out) {
    if (elem_size < 1 || count < 0) return false;
    const uint64_t es = uint64_t(elem_size), n = uint64_t(count);
    if (n != 0 && es > uint64_t(MAX_CONTAINER_BYTES) / n) return false;
    *out = size_t(es * n);
    return *out <= MAX_CONTAINER_BYTES;
}

// ===========================================================================
// c1 GC trace-callback integration.
//
// An array<i64> (elem_size == 8) can hold a GC object pointer in any of its
// aligned 8-byte elements. For an UNPINNED GC object stored there to survive
// gc_collect, the array store must report those element values as root
// candidates to the collector. We register ONE idempotent trace callback per
// thread (against that thread's thread-local GC runtime via the ext_gc facade)
// that walks g_arrays under the array table lock and, for every slot whose
// elem_size == 8, reports each aligned 8-byte element via visitor.report().
// The heap visitor validates each candidate (live?) and rejects ordinary
// integers, null, and stale / non-live addresses -- so a u8 / f32 array
// (elem_size != 8) and a plain-integer i64 slot NEVER create a false root.
//
// The token is THREAD-LOCAL because the GC runtime is thread-local: each OS
// thread registers its own callback on its own heap, and the callback walks the
// (process-wide, mutex-protected) store. A pointer from thread B's heap stored
// into an array is reported during thread A's collect, but the visitor rejects
// it (not live on A's heap), so cross-thread pointers do not false-root.
//
// Lifecycle: the callback is registered lazily on the first GC-pointer-capable
// mutation (set_i64 / push_i64) and only when the GC runtime is already
// initialized on this thread (gc_runtime_initialized), so a thread that never
// uses the GC stays in pure non-GC mode (no inert heap is materialized).
// gc_reset() (ext_gc) clears the heap's registrations, invalidating outstanding
// tokens; the next mutation detects this (the stale unregister is a no-op) and
// re-registers fresh -- so the callback cannot outlive reset / runtime teardown
// and is always reattached when needed. reset() (this extension) unregisters
// the current thread's token + clears the store, so the callback does not
// outlive the store either.
//
// Synchronization / deadlock: the trace callback acquires the array table lock during
// collect() (the store must be stable while it is walked). Mutations acquire
// the array table lock and call gc_write_barrier (which acquires NO mutex and never
// calls collect), so there is no nested lock across the two and no path holds
// the array table lock while triggering a collect -> no deadlock. collect is invoked
// only from gc_collect / gc_alloc_env (never from within a store-mutex-held
// mutation), and the callback's visitor.report() does mark_and_push (no mutex).
static thread_local ember::gc::GcTraceToken g_trace_token = 0;

// The trace callback: walk every array slot, report aligned i64 elements of
// elem_size==8 arrays as root candidates. user_data is unused (the callback
// walks the file-static store). ACQUIRES the array table lock so the process-wide
// store is stable while it is walked: collect() is invoked from gc_collect /
// gc_alloc_env on the owning thread OUTSIDE any store-mutex-held mutation (a
// mutation holds the array table lock and calls gc_write_barrier, which acquires NO
// mutex and never collects), so locking here cannot self-deadlock + cannot
// nest with a mutation's lock. Without this lock a concurrent mutation on
// another thread (g_arrays is process-wide) would race the callback's read.
static void array_trace_cb(void* /*user_data*/, ember::gc::GcTraceVisitor& visitor) {
    g_arrays.for_each([&](int64_t, ArraySlot& slot) {
        if (slot.elem_size != 8) return;  // only i64 elements can hold a ptr
        const size_t n = slot.bytes.size() / 8;
        for (size_t i = 0; i < n; ++i) {
            int64_t v;
            std::memcpy(&v, slot.bytes.data() + i * 8, 8);
            visitor.report(reinterpret_cast<void*>(static_cast<uintptr_t>(v)));
        }
    });
}

// Ensure exactly one trace callback is registered on this thread's GC runtime,
// re-registering if the previous token was invalidated by gc_reset(). Called
// UNDER the array table lock by the pointer-capable mutations. No-op when the GC
// runtime is not initialized on this thread (pure non-GC mode). Idempotent in
// steady state: unregister of a still-valid token removes it, register mints a
// fresh one, so the heap's callback list stays at exactly one array entry.
static void ensure_gc_trace_cb() {
    if (!ember::ext_gc::gc_runtime_initialized()) return;
    if (g_trace_token != 0) {
        ember::ext_gc::gc_unregister_trace_callback(g_trace_token);  // no-op if stale
    }
    g_trace_token = ember::ext_gc::gc_register_trace_callback(nullptr, &array_trace_cb);
}

// Unregister this thread's trace callback (teardown). Called UNDER the array table lock
// by reset(). A no-op if never registered / already invalidated by gc_reset.
static void drop_gc_trace_cb() {
    if (g_trace_token != 0) {
        ember::ext_gc::gc_unregister_trace_callback(g_trace_token);
        g_trace_token = 0;
    }
}
// Every refused or failed allocation is NOTED (store_note_failure) and raised as
// OutOfMemory after the table lock is released (Locked's destructor / the flush
// at the end of a lock-free path); a null handle is never returned silently.
static int64_t arr_fail(store_detail::FailKind k) noexcept {
    store_note_failure("array", k);
    return 0;
}

// Charge-then-allocate: the quota is charged for `bytes` BEFORE the vector is
// built, so a request the context cannot afford allocates nothing (a 769 MB
// zero-fill under --mem-limit=1M used to happen before the refusal).
static int64_t arr_new(ALock& L, int64_t elem_size, int64_t count) noexcept {
    size_t bytes = 0;
    if (!checked_bytes(elem_size, count, &bytes))
        return (elem_size >= 1 && count > 0) ? arr_fail(store_detail::FailCap) : 0;   // bad args: plain 0
    ArraySlot slot;
    slot.elem_size = elem_size;
    const int64_t h = L.alloc(std::move(slot), bytes, "array");   // charges; notes + returns 0 if refused
    if (h == 0) return 0;
    ArraySlot* s = L.get(h);
    try {
        s->bytes.assign(bytes, 0);   // capacity == bytes exactly
        return h;
    } catch (const std::bad_alloc&) {
    } catch (const std::length_error&) {
    }
    L.free(h);                       // credits the charge back
    return arr_fail(store_detail::FailAlloc);
}

// Charged bytes track REAL memory: the entry is charged for the vector's
// capacity, and capacity is only released (clear / shrinking resize) before the
// credit is taken. Growth reserves the new capacity after charging it.
// Returns false (failure noted) if the quota refuses or the allocation fails.
static bool grow_charged(ALock& L, int64_t h, ArraySlot& s, size_t need, bool amortize) {
    if (need <= s.bytes.capacity()) return true;
    size_t cap = need;
    if (amortize) {
        const size_t dbl = s.bytes.capacity() > MAX_CONTAINER_BYTES / 2 ? MAX_CONTAINER_BYTES
                                                                       : s.bytes.capacity() * 2;
        cap = std::min<size_t>(MAX_CONTAINER_BYTES, std::max(need, dbl));
    }
    if (!L.set_bytes(h, cap)) return false;            // quota refused: noted, nothing allocated
    try {
        s.bytes.reserve(cap);
        return true;
    } catch (const std::bad_alloc&) {
    } catch (const std::length_error&) {
    }
    L.set_bytes(h, s.bytes.capacity());                 // roll the charge back to what is really held
    store_note_failure("array", store_detail::FailAlloc);
    return false;
}

// Release spare capacity, then credit the charge down to what remains.
static void shrink_charged(ALock& L, int64_t h, ArraySlot& s) {
    s.bytes.shrink_to_fit();
    L.set_bytes(h, s.bytes.capacity());
}

extern "C" {
    static int64_t n_array_new(int64_t esz, int64_t n) { auto L = g_arrays.lock(); return arr_new(L, esz, n); }
    static int64_t n_array_length(int64_t h) { auto L = g_arrays.lock(); auto* s = L.get(h); return s ? int64_t(s->bytes.size() / s->elem_size) : 0; }
    static void n_array_resize(int64_t h, int64_t n) {
        auto L = g_arrays.lock();
        auto* s = L.get(h); size_t bytes = 0;
        if (!s) return;
        if (!checked_bytes(s->elem_size, n, &bytes)) { if (n > 0) arr_fail(store_detail::FailCap); return; }
        if (bytes <= s->bytes.size()) {
            s->bytes.resize(bytes);
            shrink_charged(L, h, *s);
            return;
        }
        if (!grow_charged(L, h, *s, bytes, false)) return;
        try { s->bytes.resize(bytes, 0); }
        catch (const std::bad_alloc&) { arr_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { arr_fail(store_detail::FailAlloc); }
    }
    static void n_array_set_u8(int64_t h, int64_t i, int64_t v) { auto L = g_arrays.lock(); auto* s = L.get(h); if (s && i>=0 && i<int64_t(s->bytes.size())) s->bytes[size_t(i)] = uint8_t(v); }
    static int64_t n_array_get_u8(int64_t h, int64_t i) { auto L = g_arrays.lock(); auto* s = L.get(h); return (s && i>=0 && i<int64_t(s->bytes.size())) ? int64_t(s->bytes[size_t(i)]) : 0; }
    // F134: every index check below compares in 64 bits (uint64_t) BEFORE any
    // size_t narrowing — on wasm32 size_t(i) reduces i mod 2^32, so an index
    // >= 2^32 used to alias an in-bounds element instead of being a no-op.
    static void n_array_set_f32(int64_t h, int64_t i, float v) { auto L = g_arrays.lock(); auto* s = L.get(h); if (s && i>=0 && s->elem_size==4 && uint64_t(i) < uint64_t(s->bytes.size()/s->elem_size)) std::memcpy(&s->bytes[size_t(i)*4], &v, 4); }
    static float n_array_get_f32(int64_t h, int64_t i) { auto L = g_arrays.lock(); auto* s = L.get(h); float v=0; if (s && i>=0 && s->elem_size==4 && uint64_t(i) < uint64_t(s->bytes.size()/s->elem_size)) std::memcpy(&v, &s->bytes[size_t(i)*4], 4); return v; }
    static void n_array_set_i64(int64_t h, int64_t i, int64_t v) {
        auto L = g_arrays.lock();
        auto* s = L.get(h);
        if (s && i>=0 && s->elem_size==8 && uint64_t(i) < uint64_t(s->bytes.size()/s->elem_size)) {
            std::memcpy(&s->bytes[size_t(i)*8], &v, 8);
            // c1: an i64 slot can hold a managed pointer. Register the trace
            // callback (idempotent) so a future collect sees this slot, and
            // invoke the write barrier (owner = the external-root slot, a non-
            // GC owner so the barrier is a ceremonial no-op today; child = the
            // stored value, a candidate GC pointer the visitor validates).
            ensure_gc_trace_cb();
            ember::ext_gc::gc_write_barrier(reinterpret_cast<void*>(s),
                                            reinterpret_cast<void*>(static_cast<uintptr_t>(v)));
        }
    }
    static int64_t n_array_get_i64(int64_t h, int64_t i) { auto L = g_arrays.lock(); auto* s = L.get(h); int64_t v=0; if (s && i>=0 && s->elem_size==8 && uint64_t(i) < uint64_t(s->bytes.size()/s->elem_size)) std::memcpy(&v, &s->bytes[size_t(i)*8], 8); return v; }
    static void n_array_push_u8(int64_t h, int64_t v) {
        auto L = g_arrays.lock();
        auto* s = L.get(h);
        if (!s || s->elem_size != 1 || s->bytes.size() >= MAX_CONTAINER_BYTES) return;
        if (!grow_charged(L, h, *s, s->bytes.size() + 1, true)) return;
        try { s->bytes.push_back(uint8_t(v)); }
        catch (const std::bad_alloc&) { arr_fail(store_detail::FailAlloc); } catch (const std::length_error&) { arr_fail(store_detail::FailAlloc); }
    }
    static void n_array_push_f32(int64_t h, float v) {
        auto L = g_arrays.lock();
        auto* s = L.get(h);
        if (!s || s->elem_size != 4 || s->bytes.size() + 4 > MAX_CONTAINER_BYTES) return;
        if (!grow_charged(L, h, *s, s->bytes.size() + 4, true)) return;
        try { size_t off = s->bytes.size(); s->bytes.resize(off + 4); std::memcpy(&s->bytes[off], &v, 4); }
        catch (const std::bad_alloc&) { arr_fail(store_detail::FailAlloc); } catch (const std::length_error&) { arr_fail(store_detail::FailAlloc); }
    }
    static void n_array_push_i64(int64_t h, int64_t v) {
        auto L = g_arrays.lock();
        auto* s = L.get(h);
        if (!s || s->elem_size != 8 || s->bytes.size() + 8 > MAX_CONTAINER_BYTES) return;
        if (!grow_charged(L, h, *s, s->bytes.size() + 8, true)) return;
        try { size_t off = s->bytes.size(); s->bytes.resize(off + 8); std::memcpy(&s->bytes[off], &v, 8);
              // c1: same as set_i64 -- a pushed i64 may be a managed pointer.
              ensure_gc_trace_cb();
              ember::ext_gc::gc_write_barrier(reinterpret_cast<void*>(s),
                                              reinterpret_cast<void*>(static_cast<uintptr_t>(v)));
        }
        catch (const std::bad_alloc&) { arr_fail(store_detail::FailAlloc); } catch (const std::length_error&) { arr_fail(store_detail::FailAlloc); }
    }
    static int64_t n_array_pop_u8(int64_t h) {
        auto L = g_arrays.lock();
        auto* s = L.get(h);
        if (!s || s->elem_size != 1 || s->bytes.empty()) return 0;
        uint8_t v = s->bytes.back(); s->bytes.pop_back(); return int64_t(v);   // capacity (and so the charge) is unchanged: O(1)
    }
    static float n_array_pop_f32(int64_t h) {
        auto L = g_arrays.lock();
        auto* s = L.get(h);
        if (!s || s->elem_size != 4 || s->bytes.size() < 4) return 0;
        float v; std::memcpy(&v, &s->bytes[s->bytes.size() - 4], 4);
        s->bytes.resize(s->bytes.size() - 4); return v;   // capacity (and the charge) unchanged
    }
    static int64_t n_array_pop_i64(int64_t h) {
        auto L = g_arrays.lock();
        auto* s = L.get(h);
        if (!s || s->elem_size != 8 || s->bytes.size() < 8) return 0;
        int64_t v; std::memcpy(&v, &s->bytes[s->bytes.size() - 8], 8);
        s->bytes.resize(s->bytes.size() - 8); return v;   // capacity (and the charge) unchanged
    }
    static void n_array_clear(int64_t h) {
        auto L = g_arrays.lock();
        auto* s = L.get(h);
        if (s) {
            std::vector<uint8_t>().swap(s->bytes);   // release the capacity, then credit it
            L.set_bytes(h, 0);
        }
    }
    static void n_array_remove(int64_t h, int64_t i) {
        auto L = g_arrays.lock();
        auto* s = L.get(h);
        if (!s || i < 0 || s->elem_size == 0) return;
        size_t count = s->bytes.size() / s->elem_size;
        // F134: compare in 64 bits before narrowing (wasm32: size_t(i) wraps
        // an index >= 2^32 onto an in-range element).
        if (uint64_t(i) >= uint64_t(count)) return;
        size_t off = size_t(i) * size_t(s->elem_size);
        s->bytes.erase(s->bytes.begin() + ptrdiff_t(off),
                       s->bytes.begin() + ptrdiff_t(off + size_t(s->elem_size)));
        // erase keeps the capacity, so the charge stays at capacity (never below).
    }
}

// Exposed so a host native that receives an array<u8> handle (process
// read-into-array, custom shader draw calls) can read the backing bytes
// without going through a registered accessor native. The host keeps its
// own thin wrapper (prism::GetArrayBytes) that forwards here.
//
// Re-implemented here (not forwarding to arr_slot) to keep the symbol
// self-contained; the bounds/invalid-handle semantics match the original.
// NOT safe with concurrent contexts: the returned pointer is used after the
// store lock is released, so another thread growing, resizing or resetting the
// store can invalidate it. Kept for external hosts; in-tree callers use
// copy_bytes() / with_bytes().
bool get_bytes(int64_t handle, uint8_t** out_data, int64_t* out_len) {
    auto L = g_arrays.lock();
    auto* s = L.get(handle);
    if (!s) return false;
    *out_data = s->bytes.data();
    *out_len = int64_t(s->bytes.size());
    return true;
}

bool copy_bytes(int64_t handle, std::vector<uint8_t>& out) {
    bool ok = g_arrays.with(handle, [&](ArraySlot& s) { out = s.bytes; });
    if (!ok) out.clear();
    return ok;
}

bool with_bytes(int64_t handle, const std::function<void(uint8_t*, int64_t)>& f) {
    return g_arrays.with(handle, [&](ArraySlot& s) { f(s.bytes.data(), int64_t(s.bytes.size())); });
}

// Host-side alloc: mint an array<u8> handle owning a copy of [data, data+len).
// Mirrors ext_string::alloc -- a host native that produces a byte buffer (e.g.
// ext_io::file_read_bytes) calls this to hand the script an owned, persistent
// array handle the script then reads via array_get_u8 / passes to other
// natives. elem_size is fixed at 1 (u8); 0 = failure.
// A null data with len 0 returns a valid empty array (0-byte file -> empty
// array, not failure); a null data with len > 0 returns 0 (nothing to copy).
int64_t alloc_bytes(const uint8_t* data, int64_t len) {
    if (len < 0) return 0;
    if (!data && len > 0) return 0;
    size_t bytes = 0;
    ALock L = g_arrays.lock();   // note: failures are flushed (OutOfMemory) when L is destroyed
    if (!checked_bytes(1, len, &bytes)) return arr_fail(store_detail::FailCap);   // len > 0 here
    ArraySlot slot;
    slot.elem_size = 1;
    const int64_t h = L.alloc(std::move(slot), bytes, "array");   // charge first
    if (h == 0) return 0;
    try {
        ArraySlot* s = L.get(h);
        s->bytes.assign(bytes, 0);
        if (data && len > 0)
            std::memcpy(s->bytes.data(), data, size_t(len));
        return h;
    } catch (const std::bad_alloc&) {
    } catch (const std::length_error&) {
    }
    L.free(h);
    return arr_fail(store_detail::FailAlloc);
}

// Registered surface is byte-identical to the old I/H/add lambda form
// (ext_registration_test asserts array_new -> i64 2 params; array_length
//  -> i64 1 param; array_get_u8 -> u8; array_push_u8 -> void 2 params).
void register_natives(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    b.add("array_new",   type_i64(), {type_i64(),type_i64()}, (void*)&n_array_new);
    b.add("array_length",type_i64(), {type_i64()},             (void*)&n_array_length);
    b.add("array_resize",type_void(), {type_i64(),type_i64()}, (void*)&n_array_resize);
    b.add("array_set_u8",type_void(), {type_i64(),type_i64(),type_i64()}, (void*)&n_array_set_u8);
    b.add("array_get_u8",bind_prim(Prim::U8),  {type_i64(),type_i64()}, (void*)&n_array_get_u8);
    b.add("array_set_f32",type_void(), {type_i64(),type_i64(),type_f32()}, (void*)&n_array_set_f32);
    b.add("array_get_f32",type_f32(), {type_i64(),type_i64()}, (void*)&n_array_get_f32);
    b.add("array_set_i64",type_void(), {type_i64(),type_i64(),type_i64()}, (void*)&n_array_set_i64);
    b.add("array_get_i64",type_i64(), {type_i64(),type_i64()}, (void*)&n_array_get_i64);
    b.add("array_push_u8",type_void(), {type_i64(),type_i64()}, (void*)&n_array_push_u8);
    b.add("array_push_f32",type_void(), {type_i64(),type_f32()}, (void*)&n_array_push_f32);
    b.add("array_push_i64",type_void(), {type_i64(),type_i64()}, (void*)&n_array_push_i64);
    b.add("array_pop_u8", bind_prim(Prim::U8), {type_i64()}, (void*)&n_array_pop_u8);
    b.add("array_pop_f32",type_f32(), {type_i64()}, (void*)&n_array_pop_f32);
    b.add("array_pop_i64",type_i64(), {type_i64()}, (void*)&n_array_pop_i64);
    b.add("array_clear", type_void(), {type_i64()}, (void*)&n_array_clear);
    b.add("array_remove",type_void(), {type_i64(),type_i64()}, (void*)&n_array_remove);
    NativeTable t = b.build();
    for (auto& kv : t.natives) m[kv.first] = std::move(kv.second);
    for (const char* nm : {"array_length", "array_get_u8", "array_get_f32", "array_get_i64"}) {
        auto it = m.find(nm); if (it != m.end()) it->second.no_gc = true;
    }
}

void reset() {
    g_arrays.reset();
    // c1: drop this thread's trace callback so it does not outlive the store.
    // After this, a collect on this thread reports no array roots (the store is
    // empty + the callback is unregistered); any GC object that was rooted only
    // via an array entry is reclaimed on the next collect.
    drop_gc_trace_cb();
}

} // namespace ember::ext_array
