// ext_map.cpp — ember extension: map<K,V> host-store type.
// See ext_map.hpp for the API. Backed by std::unordered_map<int64_t,int64_t>.
// Same host-store pattern as ext_array (generation-tagged handle, see src/handle_table.hpp).

#include "ext_map.hpp"
#include "ast.hpp"
#include "../gc/ext_gc.hpp"     // c1 GC trace-callback + write-barrier facade
#include "handle_table.hpp"     // generation-tagged handles (GA-SAFE-03)

#include <cstdint>
#include <algorithm>
#include <cstring>
#include <mutex>
#include <new>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace ember::ext_map {

namespace {

struct MapSlot {
    std::unordered_map<int64_t, int64_t> entries;
    // Sorted-key snapshot for deterministic iteration (map_key_at). Rebuilt
    // lazily when the key SET changes (insert of a new key / remove / clear);
    // value updates keep it valid. Guarded by the map table lock.
    std::vector<int64_t> sorted_keys;
    bool keys_dirty = true;
};

// Generation-tagged handles (src/handle_table.hpp). The table's own mutex
// serializes every store operation (alloc, lookup, per-slot mutation) so
// concurrent context_t's calling map natives cannot race on growth (Sec-5).
HandleTable<MapSlot> g_maps;
using MLock = HandleTable<MapSlot>::Locked;

constexpr int64_t MAX_MAPS = 100000;
// Quota charge per map entry: a node of the ordered map (key + value + tree
// links) plus its slot in the sorted-key snapshot.
constexpr uint64_t MAP_ENTRY_BYTES = 64;
// Charged payload of a map: the ordered-map nodes plus the REAL capacity of the
// sorted-key snapshot (a vector keeps its capacity after remove/clear, so the
// charge never drops below memory the snapshot still holds). Pass `extra` to
// price a pending insert.
static uint64_t map_bytes(const MapSlot& s, size_t extra_entries = 0) {
    return (uint64_t(s.entries.size()) + extra_entries) * (MAP_ENTRY_BYTES - sizeof(int64_t)) +
           uint64_t(s.entries.bucket_count()) * sizeof(void*) +   // buckets outlive erase/clear
           uint64_t(s.sorted_keys.capacity()) * sizeof(int64_t);
}

// ===========================================================================
// c1 GC trace-callback integration.
//
// A map<K,V> stores {int64_t key, int64_t value} pairs; BOTH halves are i64 and
// can hold a GC object pointer (a script may store a handle as a key or as a
// value). For an UNPINNED GC object stored either way to survive gc_collect,
// the map store must report candidate pointer-bearing keys AND values to the
// collector. We register ONE idempotent trace callback per thread (against that
// thread's thread-local GC runtime via the ext_gc facade) that walks g_maps
// under the map table lock and reports every entry's key and value via
// visitor.report(). The heap visitor validates each candidate (live?) and
// rejects ordinary integers, null, and stale / non-live addresses -- so a
// plain-integer key/value NEVER creates a false root.
//
// The token is THREAD-LOCAL (the GC runtime is thread-local); the callback
// walks the process-wide, mutex-protected store. See ext_array.cpp for the full
// synchronization / deadlock / lifecycle rationale (identical here): the
// callback acquires the map table lock during collect(); mutations acquire it and
// call gc_write_barrier (no mutex, never collects); gc_reset() invalidates
// tokens and the next mutation re-registers; reset() unregisters + clears.
static thread_local ember::gc::GcTraceToken g_trace_token = 0;

// The trace callback: walk every map, report each entry's key + value as root
// candidates. user_data is unused (the callback walks the file-static store).
// ACQUIRES the map table lock so the process-wide store is stable while it is
// walked: collect() is invoked from gc_collect / gc_alloc_env on the owning
// thread OUTSIDE any store-mutex-held mutation (a mutation holds the map table lock
// and calls gc_write_barrier, which acquires NO mutex and never collects), so
// locking here cannot self-deadlock + cannot nest with a mutation's lock.
// Without this lock a concurrent mutation on another thread (g_maps is
// process-wide) would race the callback's read of the entry table.
static void map_trace_cb(void* /*user_data*/, ember::gc::GcTraceVisitor& visitor) {
    g_maps.for_each([&](int64_t, MapSlot& slot) {
        for (const auto& kv : slot.entries) {
            visitor.report(reinterpret_cast<void*>(static_cast<uintptr_t>(kv.first)));
            visitor.report(reinterpret_cast<void*>(static_cast<uintptr_t>(kv.second)));
        }
    });
}

// Ensure exactly one trace callback is registered on this thread's GC runtime,
// re-registering if the previous token was invalidated by gc_reset(). Called
// UNDER the map table lock by n_map_set. No-op when the GC runtime is not
// initialized on this thread (pure non-GC mode).
static void ensure_gc_trace_cb() {
    if (!ember::ext_gc::gc_runtime_initialized()) return;
    if (g_trace_token != 0) {
        ember::ext_gc::gc_unregister_trace_callback(g_trace_token);  // no-op if stale
    }
    g_trace_token = ember::ext_gc::gc_register_trace_callback(nullptr, &map_trace_cb);
}

// Unregister this thread's trace callback (teardown). Called UNDER the map table lock
// by reset(). A no-op if never registered / already invalidated by gc_reset.
static void drop_gc_trace_cb() {
    if (g_trace_token != 0) {
        ember::ext_gc::gc_unregister_trace_callback(g_trace_token);
        g_trace_token = 0;
    }
}


extern "C" {
    static int64_t n_map_new() {
        auto L = g_maps.lock();
        if (int64_t(L.live()) >= MAX_MAPS) {
            store_note_failure("map", store_detail::FailCap);   // flushed when L is destroyed
            return 0;
        }
        try {
            return L.alloc(MapSlot(), 0, "map");
        } catch (...) {
            store_note_failure("map", store_detail::FailAlloc);
            return 0;
        }
    }
    static void n_map_set(int64_t h, int64_t k, int64_t v) {
        try {
            auto L = g_maps.lock();
            auto* s = L.get(h);
            if (s) {
                if (s->entries.find(k) == s->entries.end()) {
                    // Quota: a new key grows the map (node + sorted-key slot);
                    // a refused charge raises OutOfMemory and inserts nothing.
                    if (!L.set_bytes(h, map_bytes(*s, 1))) return;
                    s->keys_dirty = true;
                }
                s->entries[k] = v;
                L.set_bytes(h, map_bytes(*s));   // true up the bucket array after a rehash
                // c1: the key AND value are i64 candidates for a managed pointer
                // (insertion or replacement). Register the trace callback (idempotent)
                // so a future collect sees this entry, and invoke the write barrier for
                // both halves (owner = the external-root slot, a non-GC owner so the
                // barrier is a ceremonial no-op today; children = the key + value,
                // candidate GC pointers the visitor validates). A replacement also
                // fires the barrier for the new value; the OLD value is simply no
                // longer reported by the callback -> collected if otherwise unreachable.
                ensure_gc_trace_cb();
                void* owner = reinterpret_cast<void*>(s);
                ember::ext_gc::gc_write_barrier(owner,
                    reinterpret_cast<void*>(static_cast<uintptr_t>(k)));
                ember::ext_gc::gc_write_barrier(owner,
                    reinterpret_cast<void*>(static_cast<uintptr_t>(v)));
            }
        } catch (const std::bad_alloc&) {
            return;
        } catch (const std::length_error&) {
            return;
        }
    }
    static int64_t n_map_get(int64_t h, int64_t k) {
        auto L = g_maps.lock();
        auto* s = L.get(h);
        if (!s) return 0;
        auto it = s->entries.find(k);
        return it != s->entries.end() ? it->second : 0;
    }
    static int64_t n_map_contains(int64_t h, int64_t k) {
        auto L = g_maps.lock();
        auto* s = L.get(h);
        return (s && s->entries.count(k)) ? 1 : 0;
    }
    static int64_t n_map_length(int64_t h) {
        auto L = g_maps.lock();
        auto* s = L.get(h);
        return s ? int64_t(s->entries.size()) : 0;
    }
    // map_key_at(h, i): the i-th smallest key (ascending signed order), the
    // deterministic iteration primitive behind `for (k in map)`. 0 when h is
    // invalid or i is out of range [0, map_length). Amortized O(1) per call
    // (sorted snapshot rebuilt only after the key set changes).
    static int64_t n_map_key_at(int64_t h, int64_t i) {
        try {
            auto L = g_maps.lock();
            auto* s = L.get(h);
            if (!s) return 0;
            if (s->keys_dirty) {
                s->sorted_keys.clear();
                s->sorted_keys.reserve(s->entries.size());
                for (const auto& kv : s->entries) s->sorted_keys.push_back(kv.first);
                std::sort(s->sorted_keys.begin(), s->sorted_keys.end());
                s->keys_dirty = false;
                // The snapshot's real capacity is part of the charge.
                if (!L.set_bytes(h, map_bytes(*s))) {
                    std::vector<int64_t>().swap(s->sorted_keys);
                    s->keys_dirty = true;
                    return 0;
                }
            }
            if (i < 0 || i >= int64_t(s->sorted_keys.size())) return 0;
            return s->sorted_keys[size_t(i)];
        } catch (const std::bad_alloc&) {
            return 0;
        } catch (const std::length_error&) {
            return 0;
        }
    }
    static void n_map_remove(int64_t h, int64_t k) {
        auto L = g_maps.lock();
        auto* s = L.get(h);
        if (s && s->entries.erase(k)) { s->keys_dirty = true; L.set_bytes(h, map_bytes(*s)); }
    }
    static void n_map_clear(int64_t h) {
        auto L = g_maps.lock();
        auto* s = L.get(h);
        if (s) {
            std::unordered_map<int64_t, int64_t>().swap(s->entries);   // frees the bucket array too
            std::vector<int64_t>().swap(s->sorted_keys);   // release the snapshot's capacity
            s->keys_dirty = true;
            L.set_bytes(h, 0);
        }
    }
}

} // namespace

void register_natives(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    b.add("map_new",      type_i64(),  {},                           (void*)&n_map_new);
    b.add("map_set",      type_void(), {type_i64(),type_i64(),type_i64()}, (void*)&n_map_set);
    b.add("map_get",      type_i64(),  {type_i64(),type_i64()},      (void*)&n_map_get);
    b.add("map_contains", type_i64(),  {type_i64(),type_i64()},      (void*)&n_map_contains);
    b.add("map_length",   type_i64(),  {type_i64()},                 (void*)&n_map_length);
    b.add("map_key_at",   type_i64(),  {type_i64(),type_i64()},      (void*)&n_map_key_at);
    b.add("map_remove",   type_void(), {type_i64(),type_i64()},      (void*)&n_map_remove);
    b.add("map_clear",    type_void(), {type_i64()},                 (void*)&n_map_clear);
    NativeTable t = b.build();
    for (auto& kv : t.natives) m[kv.first] = std::move(kv.second);
    for (const char* nm : {"map_length", "map_get", "map_contains", "map_key_at"}) {
        auto it = m.find(nm); if (it != m.end()) it->second.no_gc = true;
    }
}

void reset() {
    g_maps.reset();
    // c1: drop this thread's trace callback so it does not outlive the store.
    drop_gc_trace_cb();
}

} // namespace ember::ext_map
