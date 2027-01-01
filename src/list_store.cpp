// list_store.cpp - see list_store.hpp and docs/planning/plan_TYPED_CONTAINERS.md 4.7, 4.10, 4.11.
#include "list_store.hpp"

#include "context.hpp"
#include "globals.hpp"
#include "typed_containers.hpp"

#include <memory>
#include <new>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <sys/mman.h>
#include <unistd.h>
#define EMBER_LIST_HAVE_MMAP 1
#endif

namespace ember {

// ---- faults (tests only) ---------------------------------------------------------------------------
#if defined(EMBER_LIST_STORE_FAULTS)
static std::atomic<int> g_fault{[] { const char* e = std::getenv("EMBER_LIST_FAULT"); return e ? std::atoi(e) : 0; }()};
void list_store_set_fault(int f) { g_fault.store(f); }
bool list_store_faults_compiled() { return true; }
#define LIST_FAULT(F) (g_fault.load(std::memory_order_relaxed) == (F))
#else
void list_store_set_fault(int) {}
bool list_store_faults_compiled() { return false; }
#define LIST_FAULT(F) (false)
#endif

// ---- allocators ------------------------------------------------------------------------------------
namespace {
struct DefaultAlloc : ListBlockAllocator {
    void* alloc(size_t bytes) override { return std::calloc(1, bytes ? bytes : 1); }
    void release(void* p, size_t) override { std::free(p); }
};

#if defined(EMBER_LIST_HAVE_MMAP)
// Every block ends exactly where an unreadable page begins. A freed block is made unreadable and its
// addresses are never handed out again, so any access outside a live block kills the process.
struct GuardAlloc : ListBlockAllocator {
    static size_t page() { static const size_t p = size_t(sysconf(_SC_PAGESIZE)); return p; }
    void* alloc(size_t bytes) override {
        const size_t pg = page();
        const size_t body = ((bytes + pg - 1) / pg) * pg;
        // one extra page ahead (also unreadable) so a block of 0 pages is still a valid mapping
        void* m = mmap(nullptr, body + 2 * pg, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (m == MAP_FAILED) return nullptr;
        if (body && mprotect(static_cast<char*>(m) + pg, body, PROT_READ | PROT_WRITE) != 0) {
            munmap(m, body + 2 * pg);
            return nullptr;
        }
        // the block's end is the end of the readable pages
        return static_cast<char*>(m) + pg + body - bytes;
    }
    void release(void* p, size_t bytes) override {
        const size_t pg = page();
        const size_t body = ((bytes + pg - 1) / pg) * pg;
        char* end = static_cast<char*>(p) + bytes;
        char* start = end - body;
        if (body) mprotect(start, body, PROT_NONE);   // kept mapped: the address is never reused
    }
};
#endif
}  // namespace

ListBlockAllocator& list_default_allocator() { static DefaultAlloc a; return a; }
ListBlockAllocator& list_guard_allocator() {
#if defined(EMBER_LIST_HAVE_MMAP)
    static GuardAlloc a;
    return a;
#else
    return list_default_allocator();
#endif
}

// ---- places ----------------------------------------------------------------------------------------
namespace {
struct PlaceWalk {
    const StructLayoutTable& structs;
    std::vector<ListPlace>& out;
    int budget = 100000;   // places are few; this only stops a cyclic table
    std::unordered_map<std::string, bool> holds;   // struct name -> holds a growable list somewhere inside

    bool holds_list(const Type* t, int depth = 0) {
        if (!t || depth > 32) return false;
        if (t->is_slice || t->is_gc_ref || t->is_lambda || t->is_fn_handle) return false;
        if (t->array_len > 0) return holds_list(t->elem.get(), depth + 1);
        if (t->struct_name.empty() || t->prim != Prim::Void) return false;
        if (tc::is_growable(t)) return true;
        auto m = holds.find(t->struct_name);
        if (m != holds.end()) return m->second;
        holds[t->struct_name] = false;   // a cycle answers false while it is being asked
        auto it = structs.find(t->struct_name);
        bool r = false;
        if (it != structs.end())
            for (const auto& kv : it->second.fields)
                if (holds_list(kv.second.ty, depth + 1)) { r = true; break; }
        holds[t->struct_name] = r;
        return r;
    }

    bool is_growable(const Type* t) const { return tc::is_growable(t); }

    void walk(const Type* t, uint32_t off, const std::string& name, int depth) {
        if (!t || depth > 32 || budget <= 0) return;
        if (t->is_slice || t->is_gc_ref || t->is_lambda || t->is_fn_handle) return;
        if (!holds_list(t)) return;   // no list below: do not visit a single element of a big array
        if (t->array_len > 0) {
            const size_t es = global_value_bytes(t->elem.get(), &structs);
            if (es == 0) return;
            for (uint32_t i = 0; i < t->array_len && budget > 0; ++i)
                walk(t->elem.get(), off + uint32_t(i * es), name + "[" + std::to_string(i) + "]", depth + 1);
            return;
        }
        if (t->struct_name.empty() || t->prim != Prim::Void) return;
        auto it = structs.find(t->struct_name);
        if (it == structs.end()) return;
        if (is_growable(t)) {
            // the struct is { s: Core[1] }; Core is { v: T[] } or { k: K[]; v: V[] }
            auto core = it->second.fields.find("s");
            if (core == it->second.fields.end() || !core->second.ty || !core->second.ty->elem) return;
            auto cit = structs.find(core->second.ty->elem->struct_name);
            if (cit == structs.end()) return;
            ListPlace p;
            p.off = off + uint32_t(core->second.offset);
            p.name = name;
            auto vf = cit->second.fields.find("v");
            if (vf == cit->second.fields.end() || !vf->second.ty || !vf->second.ty->elem) return;
            p.esz = uint32_t(global_value_bytes(vf->second.ty->elem.get(), &structs));
            auto kf = cit->second.fields.find("k");
            if (kf != cit->second.fields.end() && kf->second.ty && kf->second.ty->elem) {
                p.ksz = uint32_t(global_value_bytes(kf->second.ty->elem.get(), &structs));
                if (cit->second.fields.count("b") && kf->second.ty->elem->struct_name == "map$key") p.text |= 1;
            }
            if (cit->second.fields.count("b") && vf->second.ty->elem->struct_name == "map$text") p.text |= 2;
            if (p.esz == 0) return;
            --budget;
            out.push_back(std::move(p));
            return;
        }
        for (const auto& fn : it->second.field_names) {
            auto f = it->second.fields.find(fn);
            if (f == it->second.fields.end() || f->second.offset < 0) continue;
            walk(f->second.ty, off + uint32_t(f->second.offset), name.empty() ? fn : name + "." + fn, depth + 1);
        }
    }
};
}  // namespace

std::vector<ListPlace> list_places(const Program& prog, const std::unordered_map<std::string, uint32_t>& offsets,
                                   const StructLayoutTable& structs) {
    std::vector<ListPlace> out;
    PlaceWalk w{structs, out};
    for (const auto& g : prog.globals) {
        auto o = offsets.find(g.key());
        if (o == offsets.end()) continue;
        // a local list or map is a hidden global `__tc$L<n>$<name>`: the messages of the store show the name the author wrote
        std::string shown = g.name;
        if (shown.rfind("__tc$L", 0) == 0)
            if (const size_t d = shown.find('$', 6); d != std::string::npos) shown.erase(0, d + 1);
        w.walk(g.ty.get(), o->second, shown, 0);
    }
    return out;
}

// ---- the registry (address -> store) --------------------------------------------------------------
namespace {
// The registry outlives every store, also one that a global object (a host's module) destroys at process exit: both are made
// once and never destroyed.
std::mutex& reg_mu() { static std::mutex* m = new std::mutex; return *m; }
std::vector<ListStore*>& reg() { static std::vector<ListStore*>* v = new std::vector<ListStore*>; return *v; }
std::atomic<uint64_t> g_epoch{1};
}  // namespace

// ---- the store ---------------------------------------------------------------------------------------
struct ListStore::Impl {
    struct Place {
        ListPlace p;
        uint8_t* blk = nullptr;
        uint64_t cap = 0;                 // elements the block holds
        int64_t len = 0;                  // length published
        bool started = false;             // the 64 bytes of bookkeeping are charged
        std::vector<std::pair<uint8_t*, uint64_t>> old;   // kept blocks (address, bytes)
        // maps (p.ksz != 0): `blk` holds the values; the keys, and the index table (entry + 1, 0 = free; only natives touch it)
        uint8_t* kblk = nullptr;
        uint32_t* table = nullptr;
        uint64_t tcap = 0;                // slots in the table, a power of two (0 = none)
        // The probes it took to put every key into the table, in order. Rebuilding the table for the same keys with one left out
        // never takes more (the slots taken by fewer keys are a part of the slots taken by all of them), so this is what a
        // remove is charged for its rebuild BEFORE it changes anything.
        uint64_t build_probes = 0;
        // texts (p.text != 0): the letters of the keys (and of text values) lie in `bblk`, `blen` bytes used of `bcap`, `blive` of them
        // belong to entries. `bspare` is the second block of the same size the letters move into when the block is full of dead ones.
        uint8_t* bblk = nullptr;
        uint64_t bcap = 0, blen = 0, blive = 0;
        uint8_t* bspare = nullptr;
        int64_t found = -1;
        bool is_map() const { return p.ksz != 0; }
        bool text_keys() const { return (p.text & 1) != 0; }
        bool text_values() const { return (p.text & 2) != 0; }
        uint64_t pair_bytes() const { return is_map() ? (p.text ? 48 : 32) : 16; }
    };
    uint8_t* base;
    size_t size;
    std::unordered_map<uint32_t, Place> places;
    std::shared_ptr<StoreQuota> quota_cfg;
    std::shared_ptr<StoreQuota> charged_to;
    uint64_t charged = 0;
    uint64_t allocations = 0;
    uint64_t held = 0;
    ListBlockAllocator* alloc;
    std::mutex mu;

    static constexpr int64_t kMaxElems = 2147483647;
    static constexpr uint64_t kPlaceBytes = 64;

    context_t* ctx() const { return store_context(); }

    int64_t refuse(Place* pl, TrapReason r, const std::string& text) {
        (void)pl;
        raise_pending_trap(ctx(), r, text.c_str());
        return LIST_FAULT(LF_QuotaReturnsZero) ? 0 : -1;
    }
    // Work charged to the budget BEFORE anything changes. False: nothing happens, budget exceeded.
    bool charge_work(Place* pl, int64_t units) {
        context_t* c = ctx();
        if (!c || units <= 0 || c->budget_remaining == INT64_MAX) return true;
        if (units > c->budget_remaining) {
            raise_pending_trap(c, TrapReason::BudgetExceeded,
                               (std::string("budget exceeded in the ") + (pl->is_map() ? "map" : "list") + " '" + pl->p.name + "'").c_str());
            return false;
        }
        c->budget_remaining -= units;
        return true;
    }
    StoreQuota& quota_for_charge() {
        if (!charged_to) charged_to = quota_cfg ? quota_cfg : store_current_quota();
        return *charged_to;
    }
    StoreQuota* quota_for_charge_peek() const { return charged_to ? charged_to.get() : (quota_cfg ? quota_cfg.get() : nullptr); }
    bool charge_bytes(Place* pl, uint64_t bytes, bool* oom_text = nullptr) {
        (void)oom_text;
        StoreQuota& q = quota_for_charge();
        if (!store_charge_delta(q, int64_t(bytes))) {
            raise_pending_trap(ctx(), TrapReason::OutOfMemory,
                (std::string("the ") + (pl->is_map() ? "map" : "list") + " '" + pl->p.name + "' needs " + std::to_string(bytes) + " bytes more, and the lists of this "
                 "program may use " + std::to_string(q.bytes_limit) + " bytes").c_str());
            return false;
        }
        charged += bytes;
        return true;
    }

    // Find the place behind an address, check the pair there. Null (and a trap) when refused.
    Place* acquire(const uint8_t* place, int64_t plen, const char* op, int kind = 0) {   // kind: 0 a list, 1 a map of numbers, 2 a map of texts, -1 either
        if (plen != 1 && !LIST_FAULT(LF_NoPlaceCheck)) { refuse(nullptr, TrapReason::BoundsCheck, std::string(op) + ": not a list"); return nullptr; }
        if (place < base || size_t(place - base) >= size) {
            refuse(nullptr, TrapReason::BoundsCheck, std::string(op) + ": not a list"); return nullptr;
        }
        const uint32_t off = uint32_t(place - base);
        auto it = places.find(off);
        if (it == places.end()) {
            if (LIST_FAULT(LF_NoPlaceCheck)) {
                // the control: act on any address in range as if it were a list of 8-byte elements
                Place fake; fake.p.off = off; fake.p.esz = 8; fake.p.name = "?";
                it = places.emplace(off, std::move(fake)).first;
            } else {
                refuse(nullptr, TrapReason::BoundsCheck, std::string(op) + ": not a list"); return nullptr;
            }
        }
        Place& pl = it->second;
        if (kind == 4) {   // any map (found)
            if (!pl.is_map()) {
                refuse(&pl, TrapReason::BoundsCheck, std::string(op) + ": '" + pl.p.name + "' is not a map");
                return nullptr;
            }
        } else
        if (kind == 3) {   // a map whose values are texts (any kind of key)
            if (!pl.is_map() || !pl.text_values()) {
                refuse(&pl, TrapReason::BoundsCheck, std::string(op) + ": '" + pl.p.name + "' is not a map of texts");
                return nullptr;
            }
        } else
        if (kind >= 1 && pl.is_map() && (pl.text_keys() != (kind == 2)) && !LIST_FAULT(LF_NoPlaceCheck)) {
            refuse(&pl, TrapReason::BoundsCheck, std::string(op) + ": the map '" + pl.p.name + "' has " + (pl.text_keys() ? "text keys" : "number keys"));
            return nullptr;
        }
        if (kind != 3 && kind != 4 && kind >= 0 && pl.is_map() != (kind >= 1) && !LIST_FAULT(LF_NoPlaceCheck)) {   // a list native on a map place, or the other way round
            refuse(&pl, TrapReason::BoundsCheck, std::string(op) + ": '" + pl.p.name + "' is " + (pl.is_map() ? "a map" : "a list"));
            return nullptr;
        }
        // the pair(s) in the place must be the ones the store published; all zero = the host reset its globals
        uint64_t got[6] = {0, 0, 0, 0, 0, 0};
        std::memcpy(got, base + off, size_t(pl.pair_bytes()));
        const uint64_t exp_ptr = pl.blk && pl.len >= 0 ? uint64_t(uintptr_t(pl.blk)) : 0;
        const uint64_t exp_len = exp_ptr ? uint64_t(pl.len) : 0;
        bool same, zero;
        if (pl.is_map()) {
            const uint64_t exp_k = exp_ptr ? uint64_t(uintptr_t(pl.kblk)) : 0;
            same = got[0] == exp_k && got[1] == exp_len && got[2] == exp_ptr && got[3] == exp_len;
            zero = !got[0] && !got[1] && !got[2] && !got[3];
            if (pl.p.text) {
                same = same && got[4] == (exp_ptr ? uint64_t(uintptr_t(pl.bblk)) : 0) && got[5] == (exp_ptr ? pl.blen : 0);
                zero = zero && !got[4] && !got[5];
            }
        } else {
            same = got[0] == exp_ptr && got[1] == exp_len;
            zero = !got[0] && !got[1];
        }
        if (!same) {
            if (zero) {
                pl.len = 0;   // the host reset its globals: the list is empty, its block is used again
                pl.blen = 0; pl.blive = 0; pl.found = -1;
                if (pl.table) std::memset(pl.table, 0, size_t(pl.tcap * 4));
                pl.build_probes = 0;
            } else {
                refuse(&pl, TrapReason::BoundsCheck, "the " + std::string(pl.is_map() ? "map" : "list") + " '" + pl.p.name + "' was changed by the host");
                return nullptr;
            }
        }
        return &it->second;
    }
    void publish(Place& pl) {
        uint64_t out[6] = {0, 0, 0, 0, 0, 0};
        const uint64_t pp = pl.blk ? uint64_t(uintptr_t(pl.blk)) : 0;
        const int64_t pn = pl.blk ? pl.len : 0;
        if (pl.is_map()) {
            out[0] = pl.blk ? uint64_t(uintptr_t(pl.kblk)) : 0; out[1] = uint64_t(pn); out[2] = pp; out[3] = uint64_t(pn);
            if (pl.p.text) { out[4] = pl.blk ? uint64_t(uintptr_t(pl.bblk)) : 0; out[5] = pl.blk ? pl.blen : 0; }
        } else {
            out[0] = pp; out[1] = uint64_t(pn);
        }
        std::memcpy(base + pl.p.off, out, size_t(pl.pair_bytes()));
    }
    // Make room for `need` elements (never less capacity than before). `exact`: reserve on a list
    // without memory gives exactly `need`. False: refused (trap raised, nothing changed).
    // Room for the notes about `n` blocks that are about to be replaced, before anything is charged or taken: a block that could not be noted would be lost
    // (and the exception would leave through the script's own code).
    bool note_room(Place& pl, size_t n) {
        try { pl.old.reserve(pl.old.size() + n); return true; }
        catch (const std::bad_alloc&) {
            alloc->none_left();
            raise_pending_trap(ctx(), TrapReason::OutOfMemory, "no memory left for a list or a map");
            return false;
        }
    }
    bool ensure(Place& pl, int64_t need, bool exact) {
        if (need < 0 || need > kMaxElems) {
            refuse(&pl, TrapReason::OutOfMemory, "the list '" + pl.p.name + "' cannot hold " + std::to_string(need) + " elements");
            return false;
        }
        if (uint64_t(need) <= pl.cap) return true;
        uint64_t ncap;
        if (pl.cap == 0) ncap = exact ? uint64_t(need) : std::max<uint64_t>(8, uint64_t(need));
        else ncap = std::max<uint64_t>(uint64_t(need), pl.cap * 2);
        if (ncap > uint64_t(kMaxElems)) ncap = uint64_t(kMaxElems);
        const uint64_t esz = pl.p.esz;
        const uint64_t bytes = ncap * esz;   // ncap <= 2^31, esz < 2^32: fits
        if (bytes > uint64_t(PTRDIFF_MAX)) {   // more than this machine can address (a 32-bit host): refused whatever the quota says
            refuse(&pl, TrapReason::OutOfMemory, "the list '" + pl.p.name + "' cannot hold " + std::to_string(need) + " elements");
            return false;
        }
        if (pl.blk && !note_room(pl, 1)) return false;
        const int64_t moved = int64_t(uint64_t(pl.len) * esz / 16);
        if (!charge_work(&pl, moved)) return false;   // docs: growth charges the bytes moved, bytes / 16
        uint64_t extra = bytes + (pl.started ? 0 : kPlaceBytes);
        if (!charge_bytes(&pl, extra)) return false;
        const uint64_t real = LIST_FAULT(LF_HalfBlock) ? bytes / 2 : bytes;
        void* nb = alloc->alloc(size_t(real));
        if (!nb) {
            store_charge_delta(quota_for_charge(), -int64_t(extra));
            charged -= extra;
            raise_pending_trap(ctx(), TrapReason::OutOfMemory,
                               ("the list '" + pl.p.name + "' needs " + std::to_string(bytes) + " bytes more, and the lists "
                                "of this program may use " + std::to_string(quota_for_charge().bytes_limit) + " bytes").c_str());
            return false;
        }
        pl.started = true;
        ++allocations;
        held += real;
        if (pl.blk && pl.len > 0) std::memcpy(nb, pl.blk, size_t(uint64_t(pl.len) * esz));
        if (pl.blk) {
            const uint64_t old_bytes = pl.cap * esz;
            if (LIST_FAULT(LF_FreeOldBlock)) { alloc->release(pl.blk, size_t(old_bytes)); held -= old_bytes; }
            else pl.old.emplace_back(pl.blk, old_bytes);
        }
        pl.blk = static_cast<uint8_t*>(nb);
        pl.cap = ncap;
        return true;
    }

    // ---- maps -------------------------------------------------------------------------------------------------------
    // Keys and values lie in two dense arrays in insertion order (the script reads them through the published pairs); the index
    // table answers "where is this key" and is never walked, so order and work are the same on every machine. The table has
    // 2^k slots, at least twice the capacity, linear probing, no tombstones: it is rebuilt (in index order) on growth and on remove,
    // so its state is a pure function of the key sequence and the capacity.
    static constexpr int64_t kMaxMapElems = 268435456;   // 2^28 entries; the index table of 2^29 slots stays addressable
    static uint64_t mix(uint64_t z) {   // splitmix64's finalizer: no seed, no address
        z += 0x9E3779B97F4A7C15ull;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    static uint64_t table_slots_for(uint64_t cap) {   // the smallest power of two that is at least 2 * cap (and at least 4)
        uint64_t t = 4;
        while (t < cap * 2) t <<= 1;
        return t;
    }
    static uint64_t canon(const Place& pl, int64_t key) {   // the low ksz bytes of the key, zero-extended
        const uint64_t k = uint64_t(key);
        return pl.p.ksz >= 8 ? k : (k & ((uint64_t(1) << (8 * pl.p.ksz)) - 1));
    }
    static uint64_t key_at(const Place& pl, uint64_t i) {
        uint64_t k = 0;
        std::memcpy(&k, pl.kblk + i * pl.p.ksz, pl.p.ksz);
        return k;
    }
    // The index of `k` or -1. `slot` gets the free slot where it would go (when absent and a table exists). `probes` counts slots looked at.
    int64_t map_lookup(const Place& pl, uint64_t k, uint64_t* probes, uint64_t* slot) {
        if (!pl.table || pl.len == 0) {
            if (slot) *slot = pl.tcap ? (mix(k) & (pl.tcap - 1)) : 0;
            return -1;
        }
        const uint64_t mask = pl.tcap - 1;
        uint64_t s = mix(k) & mask;
        for (;;) {
            ++*probes;
            const uint32_t e = pl.table[s];
            if (e == 0) { if (slot) *slot = s; return -1; }
            if (key_at(pl, e - 1) == k) { if (slot) *slot = s; return int64_t(e - 1); }
            s = (s + 1) & mask;
        }
    }
    // Probes are charged: floor(probes / 4) units, before anything changes.
    bool charge_probes(Place* pl, uint64_t probes) {
        if (LIST_FAULT(LF_ProbesFree)) return true;
        return charge_work(pl, int64_t(probes / 4));
    }
    // Puts the first `n` keys of `keys` into the zeroed table `tab`, in order. `probes` counts every slot looked at (the free one
    // each key ends in included), as a lookup does. False as soon as they pass `limit`: keys chosen to collide make this work
    // grow with the square of their number, so the caller stops it at what the budget can pay.
    static bool build_table(uint32_t* tab, uint64_t tcap, const uint8_t* keys, uint64_t ksz, uint64_t n, uint64_t limit, uint64_t* probes,
                            bool text = false) {
        const uint64_t mask = tcap - 1;
        uint64_t p = 0;
        for (uint64_t i = 0; i < n; ++i) {
            uint64_t k = 0;
            if (text) std::memcpy(&k, keys + i * ksz + 8, 8);   // the stored hash
            else std::memcpy(&k, keys + i * ksz, size_t(ksz));
            uint64_t s = (text ? k : mix(k)) & mask;
            ++p;
            while (tab[s]) { s = (s + 1) & mask; ++p; }
            if (p > limit) { *probes = p; return false; }
            tab[s] = uint32_t(i + 1);
        }
        *probes = p;
        return true;
    }
    void rebuild_table(Place& pl, uint64_t leave_out_last) {
        if (!pl.table) return;
        std::memset(pl.table, 0, size_t(pl.tcap * 4));
        pl.build_probes = 0;
        build_table(pl.table, pl.tcap, pl.kblk, pl.p.ksz, uint64_t(pl.len) - leave_out_last, UINT64_MAX, &pl.build_probes, pl.text_keys());
    }
    // The most probes the budget of the running context can still pay (a quarter unit each); no limit without a budget.
    uint64_t probes_affordable() const {
        if (LIST_FAULT(LF_ProbesFree)) return UINT64_MAX;
        context_t* c = ctx();
        if (!c || c->budget_remaining == INT64_MAX) return UINT64_MAX;
        return c->budget_remaining <= 0 ? 3 : uint64_t(c->budget_remaining) * 4 + 3;
    }
    // Room for `need` entries. All or nothing: the three new blocks are charged and made first, then committed.
    bool ensure_map(Place& pl, int64_t need, bool exact) {
        if (need < 0 || need > kMaxMapElems) {
            refuse(&pl, TrapReason::OutOfMemory, "the map '" + pl.p.name + "' cannot hold " + std::to_string(need) + " entries");
            return false;
        }
        if (uint64_t(need) <= pl.cap) return true;
        uint64_t ncap;
        if (pl.cap == 0) ncap = exact ? uint64_t(need) : std::max<uint64_t>(8, uint64_t(need));
        else ncap = std::max<uint64_t>(uint64_t(need), pl.cap * 2);
        if (ncap > uint64_t(kMaxMapElems)) ncap = uint64_t(kMaxMapElems);
        const uint64_t esz = pl.p.esz, ksz = pl.p.ksz;
        const uint64_t vbytes = ncap * esz, kbytes = ncap * ksz;
        const uint64_t ntab = table_slots_for(ncap), tbytes = ntab * 4;
        if (vbytes > uint64_t(PTRDIFF_MAX) || kbytes > uint64_t(PTRDIFF_MAX) || tbytes > uint64_t(PTRDIFF_MAX)) {   // a 32-bit host
            refuse(&pl, TrapReason::OutOfMemory, "the map '" + pl.p.name + "' cannot hold " + std::to_string(need) + " entries");
            return false;
        }
        if (pl.blk && !note_room(pl, 2)) return false;
        // work: the bytes moved / 16, and half a unit per entry put into the new table
        if (!charge_work(&pl, int64_t(uint64_t(pl.len) * (esz + ksz) / 16 + uint64_t(pl.len) / 2))) return false;
        const uint64_t oldt = pl.tcap * 4;
        const uint64_t extra = vbytes + kbytes + tbytes + (pl.started ? 0 : kPlaceBytes);
        if (!charge_bytes(&pl, extra)) return false;
        const uint64_t real_v = LIST_FAULT(LF_HalfBlock) ? vbytes / 2 : vbytes;
        const uint64_t real_k = LIST_FAULT(LF_HalfBlock) ? kbytes / 2 : kbytes;
        void* nv = alloc->alloc(size_t(real_v));
        void* nk = nv ? alloc->alloc(size_t(real_k)) : nullptr;
        void* nt = nk ? alloc->alloc(size_t(tbytes)) : nullptr;
        if (!nt) {
            if (nk) alloc->release(nk, size_t(real_k));
            if (nv) alloc->release(nv, size_t(real_v));
            store_charge_delta(quota_for_charge(), -int64_t(extra));
            charged -= extra;
            raise_pending_trap(ctx(), TrapReason::OutOfMemory,
                               ("the map '" + pl.p.name + "' needs " + std::to_string(vbytes + kbytes + tbytes) + " bytes more, and the lists "
                                "of this program may use " + std::to_string(quota_for_charge().bytes_limit) + " bytes").c_str());
            return false;
        }
        // The new index table is filled from the old keys before anything is committed, and its probes are charged like those of a
        // lookup. It stops at what the budget can pay, so colliding keys cannot buy work here that nobody is charged for.
        uint64_t bp = 0;
        const uint64_t nkeys = uint64_t(pl.len) - (LIST_FAULT(LF_MapGrowLoses) && pl.len > 0 ? 1 : 0);
        const bool built = !pl.kblk || nkeys == 0 || build_table(static_cast<uint32_t*>(nt), ntab, pl.kblk, ksz, nkeys, probes_affordable(), &bp, pl.text_keys());
        if (!built || !charge_probes(&pl, bp)) {
            if (!built) charge_work(&pl, int64_t(bp / 4));   // more than is left: raises "budget exceeded"
            alloc->release(nt, size_t(tbytes));
            alloc->release(nk, size_t(real_k));
            alloc->release(nv, size_t(real_v));
            store_charge_delta(quota_for_charge(), -int64_t(extra));
            charged -= extra;
            return false;
        }
        // commit
        pl.started = true;
        allocations += 3;
        held += real_v + real_k + tbytes;
        if (pl.blk && pl.len > 0) {
            std::memcpy(nv, pl.blk, size_t(uint64_t(pl.len) * esz));
            std::memcpy(nk, pl.kblk, size_t(uint64_t(pl.len) * ksz));
        }
        if (pl.blk) {
            if (LIST_FAULT(LF_FreeOldBlock)) {
                alloc->release(pl.blk, size_t(pl.cap * esz)); alloc->release(pl.kblk, size_t(pl.cap * ksz));
                held -= pl.cap * (esz + ksz);
            } else {
                pl.old.emplace_back(pl.blk, pl.cap * esz);
                pl.old.emplace_back(pl.kblk, pl.cap * ksz);
            }
        }
        if (pl.table) {   // only natives ever read the table, so the old one is freed at once
            alloc->release(pl.table, size_t(oldt));
            store_charge_delta(quota_for_charge(), -int64_t(oldt));
            charged -= oldt;
            held -= oldt;
        }
        pl.blk = static_cast<uint8_t*>(nv);
        pl.kblk = static_cast<uint8_t*>(nk);
        pl.table = static_cast<uint32_t*>(nt);
        pl.tcap = ntab;
        pl.cap = ncap;
        pl.build_probes = bp;
        return true;
    }

    // ---- text keys ----------------------------------------------------------------------------------------------------
    // Entries are { a: u32; e: u32; h: u64 } (start and end of the letters in `bblk`, the 64-bit hash). The map owns the letters.
    struct TKey { uint32_t a, e; uint64_t h; };
    static constexpr uint64_t kMaxLetters = 2147483647;
    static TKey tkey_at(const Place& pl, uint64_t i) { TKey t; std::memcpy(&t, pl.kblk + i * 16, 16); return t; }
    // A text VALUE is { a: u32; e: u32 }: start and end of its letters in `bblk` ({0, 0} is the empty text; a new entry starts so).
    struct TVal { uint32_t a, e; };
    static TVal tval_at(const Place& pl, uint64_t i) { TVal t; std::memcpy(&t, pl.blk + i * 8, 8); return t; }
    static uint64_t text_hash(const uint8_t* k, uint64_t n) {
        uint64_t h = n;
        for (uint64_t i = 0; i < n; i += 8) {
            uint64_t w = 0;
            std::memcpy(&w, k + i, size_t(std::min<uint64_t>(8, n - i)));   // little end first, the last filled up with zeros
            h = mix(h ^ w);
        }
        if (n == 0) h = mix(h);
        return h;
    }
    // The most sixteenths of a unit the budget can still pay; no limit without a budget.
    uint64_t afford16() const {
        if (LIST_FAULT(LF_TextFree)) return UINT64_MAX;
        context_t* c = ctx();
        if (!c || c->budget_remaining == INT64_MAX) return UINT64_MAX;
        return c->budget_remaining <= 0 ? 15 : uint64_t(c->budget_remaining) * 16 + 15;
    }
    // The index of the key or -1; -2 when the work (sixteenths in *cost16: 4 per slot, one per byte hashed, one per byte compared)
    // passes `afford`. `slot` gets the free slot where the key would go.
    int64_t text_lookup(const Place& pl, const uint8_t* key, uint64_t n, uint64_t h, uint64_t afford, uint64_t* cost16, uint64_t* slot) {
        *cost16 = n;
        if (*cost16 > afford) return -2;
        if (!pl.table || pl.len == 0) { if (slot) *slot = pl.tcap ? (h & (pl.tcap - 1)) : 0; return -1; }
        const uint64_t mask = pl.tcap - 1;
        uint64_t s = h & mask;
        for (;;) {
            *cost16 += 4;
            if (*cost16 > afford) return -2;
            const uint32_t e = pl.table[s];
            if (e == 0) { if (slot) *slot = s; return -1; }
            const TKey t = tkey_at(pl, e - 1);
            if (t.h == h && uint64_t(t.e - t.a) == n) {
                if (LIST_FAULT(LF_TextHashEq)) { if (slot) *slot = s; return int64_t(e - 1); }
                *cost16 += n;
                if (*cost16 > afford) return -2;
                if (n == 0 || std::memcmp(pl.bblk + t.a, key, size_t(n)) == 0) { if (slot) *slot = s; return int64_t(e - 1); }
            }
            s = (s + 1) & mask;
        }
    }
    bool charge16(Place* pl, uint64_t cost16) {
        if (LIST_FAULT(LF_TextFree)) return true;
        return charge_work(pl, int64_t(cost16 / 16));
    }
    // The live letters, in entry order (the key, then the value), into `dst`; the entries point there afterwards. Returns the bytes used.
    uint64_t move_letters(Place& pl, uint8_t* dst) {
        uint64_t pos = 0;
        for (int64_t i = 0; i < pl.len; ++i) {
            if (pl.text_keys()) {
                TKey t = tkey_at(pl, uint64_t(i));
                const uint64_t len = t.e - t.a;
                if (len) std::memcpy(dst + pos, pl.bblk + t.a, size_t(len));
                if (!LIST_FAULT(LF_TextMoveStale)) { t.a = uint32_t(pos); t.e = uint32_t(pos + len); std::memcpy(pl.kblk + uint64_t(i) * 16, &t, 16); }
                pos += len;
            }
            if (pl.text_values()) {
                TVal v = tval_at(pl, uint64_t(i));
                const uint64_t len = v.e - v.a;
                if (len) std::memcpy(dst + pos, pl.bblk + v.a, size_t(len));
                if (!LIST_FAULT(LF_TextValMoveStale)) { v.a = uint32_t(pos); v.e = uint32_t(pos + len); std::memcpy(pl.blk + uint64_t(i) * 8, &v, 8); }
                pos += len;
            }
        }
        return pos;
    }
    // Room for `n` more letters. All or nothing. The live letters move into the second block when they fit into half of the full
    // one (the two blocks take turns); else a block of twice the size is made and the old ones are kept.
    bool ensure_letters(Place& pl, uint64_t n) {
        if (pl.bblk && pl.blen + n <= pl.bcap) return true;
        const uint64_t live = pl.blive;
        const bool compact = pl.bblk && (live + n) * 2 <= pl.bcap && !LIST_FAULT(LF_TextNoSpare);
        uint64_t ncap = pl.bcap;
        if (!compact) {
            ncap = std::max<uint64_t>(64, pl.bcap * 2);
            while (ncap < live + n) ncap *= 2;
            if (ncap > kMaxLetters) ncap = kMaxLetters;
            if (live + n > ncap) {
                refuse(&pl, TrapReason::OutOfMemory, "the map '" + pl.p.name + "' cannot hold " + std::to_string(live + n) + " bytes of text");
                return false;
            }
        }
        if (!compact && pl.bblk && !note_room(pl, 2)) return false;
        if (!LIST_FAULT(LF_TextFree) && !charge_work(&pl, int64_t(live / 16 + uint64_t(pl.len) / 2))) return false;
        const bool need_block = !compact || !pl.bspare;
        if (need_block) {
            if (!charge_bytes(&pl, ncap)) return false;
            void* nb = alloc->alloc(size_t(LIST_FAULT(LF_HalfBlock) ? ncap / 2 : ncap));
            if (!nb) {
                store_charge_delta(quota_for_charge(), -int64_t(ncap));
                charged -= ncap;
                raise_pending_trap(ctx(), TrapReason::OutOfMemory,
                                   ("the map '" + pl.p.name + "' needs " + std::to_string(ncap) + " bytes more, and the lists "
                                    "of this program may use " + std::to_string(quota_for_charge().bytes_limit) + " bytes").c_str());
                return false;
            }
            ++allocations;
            held += ncap;
            if (compact) pl.bspare = static_cast<uint8_t*>(nb);
            else {
                // the old blocks stay (a view of a key may still point into them) and the live letters move into the new one
                const uint64_t pos = move_letters(pl, static_cast<uint8_t*>(nb));
                if (LIST_FAULT(LF_FreeOldBlock)) {   // the control: the old letters are freed at once
                    if (pl.bblk) { alloc->release(pl.bblk, size_t(pl.bcap)); held -= pl.bcap; }
                    if (pl.bspare) { alloc->release(pl.bspare, size_t(pl.bcap)); held -= pl.bcap; }
                    pl.bspare = nullptr;
                } else {
                    if (pl.bblk) pl.old.emplace_back(pl.bblk, pl.bcap);
                    if (pl.bspare) { pl.old.emplace_back(pl.bspare, pl.bcap); pl.bspare = nullptr; }
                }
                pl.bblk = static_cast<uint8_t*>(nb);
                pl.bcap = ncap;
                pl.blen = pos;
                return true;
            }
        }
        // compact: the live letters, in entry order, into the spare block; then the blocks swap
        const uint64_t pos = move_letters(pl, pl.bspare);
        std::swap(pl.bblk, pl.bspare);
        pl.blen = pos;
        return true;
    }
    // The value at `idx` becomes a copy of the text (see ListStore::text_set). All or nothing: what is charged and what can fail comes first.
    int64_t set_value(Place& pl, int64_t idx, const uint8_t* text, int64_t n) {
        if (idx < 0 || idx >= pl.len)
            return refuse(&pl, TrapReason::BoundsCheck, "set: index " + std::to_string(idx) + " is outside the map '" + pl.p.name + "' (" + std::to_string(pl.len) + " entries)");
        if (n < 0 || uint64_t(n) > kMaxLetters)
            return refuse(&pl, TrapReason::OutOfMemory, "the map '" + pl.p.name + "' cannot hold " + std::to_string(n) + " bytes of text");
        if (!charge16(&pl, uint64_t(n))) return -1;
        // A text read one move ago lies in the second block, and a move of the letters writes that block first: when this set has to
        // move them, such a text goes aside before anything changes (it is at most as long as the block, which the place has paid for).
        std::unique_ptr<uint8_t[]> moved_aside;
        if (n && pl.bspare && pl.blen + uint64_t(n) > pl.bcap && !LIST_FAULT(LF_TextValNoAside)) {
            const uintptr_t t0 = uintptr_t(text), s0 = uintptr_t(pl.bspare);
            if (t0 + uint64_t(n) > s0 && t0 < s0 + pl.bcap) {
                moved_aside.reset(new (std::nothrow) uint8_t[size_t(n)]);
                if (!moved_aside) alloc->none_left();
                if (!moved_aside)
                    return refuse(&pl, TrapReason::OutOfMemory, "the map '" + pl.p.name + "' cannot hold " + std::to_string(n) + " bytes of text");
                std::memcpy(moved_aside.get(), text, size_t(n));
                text = moved_aside.get();
            }
        }
        const TVal old = tval_at(pl, uint64_t(idx));
        const uint64_t oldlen = old.e - old.a;
        if (LIST_FAULT(LF_TextValInPlace) && uint64_t(n) <= oldlen) {   // the control: written over the old letters
            if (n) std::memmove(pl.bblk + old.a, text, size_t(n));
            TVal nv{old.a, uint32_t(old.a + uint64_t(n))};
            std::memcpy(pl.blk + uint64_t(idx) * 8, &nv, 8);
            pl.blive -= oldlen - uint64_t(n);
            return 0;
        }
        const TVal none{0, 0};
        if (n == 0) {   // the empty text has no letters and needs no room
            std::memcpy(pl.blk + uint64_t(idx) * 8, &none, 8);
            if (!LIST_FAULT(LF_TextValLive)) pl.blive -= oldlen;
            return 0;
        }
        // the old letters are free from now on (they stay where they lie: a text read before keeps them); a refusal puts them back
        std::memcpy(pl.blk + uint64_t(idx) * 8, &none, 8);
        if (!LIST_FAULT(LF_TextValLive)) pl.blive -= oldlen;
        if (!ensure_letters(pl, uint64_t(n))) {
            std::memcpy(pl.blk + uint64_t(idx) * 8, &old, 8);
            if (!LIST_FAULT(LF_TextValLive)) pl.blive += oldlen;
            publish(pl);
            return LIST_FAULT(LF_QuotaReturnsZero) ? 0 : -1;
        }
        // the text may lie in a block that has just moved (it is still there: a full block is kept or becomes the spare) or in this very block
        // after `clear`: memmove, and the worst a stale view gives is other letters of the same block
        if (n) std::memmove(pl.bblk + pl.blen, text, size_t(n));
        const TVal nv{uint32_t(pl.blen), uint32_t(pl.blen + uint64_t(n))};
        std::memcpy(pl.blk + uint64_t(idx) * 8, &nv, 8);
        pl.blen += uint64_t(n);
        pl.blive += uint64_t(n);
        publish(pl);
        return 0;
    }
    // Key size check shared by the text operations; the key goes aside into `buf` (it may be a view of a block that is about to move).
    const uint8_t* aside(const uint8_t* key, uint64_t n, uint8_t* buf) {
        if (LIST_FAULT(LF_TextNoAside)) return key;
        if (n) std::memcpy(buf, key, size_t(n));
        return buf;
    }
};

ListStore::ListStore(uint8_t* base, size_t size, std::vector<ListPlace> places, std::shared_ptr<StoreQuota> quota,
                     ListBlockAllocator* alloc)
    : impl_(new Impl) {
    impl_->base = base;
    impl_->size = size;
    impl_->quota_cfg = std::move(quota);
    impl_->alloc = alloc ? alloc : &list_default_allocator();
    for (auto& p : places) {
        if (uint64_t(p.off) + (p.ksz ? (p.text ? 48 : 32) : 16) > size) continue;   // a place that does not fit is not a place
        Impl::Place pl; pl.p = p;
        impl_->places.emplace(p.off, std::move(pl));
    }
    std::lock_guard<std::mutex> g(reg_mu());
    reg().push_back(this);
    g_epoch.fetch_add(1);
}

ListStore::~ListStore() {
    {
        std::lock_guard<std::mutex> g(reg_mu());
        auto& v = reg();
        v.erase(std::remove(v.begin(), v.end(), this), v.end());
        g_epoch.fetch_add(1);
    }
    for (auto& kv : impl_->places) {
        auto& pl = kv.second;
        if (pl.blk) impl_->alloc->release(pl.blk, size_t(pl.cap * pl.p.esz));
        if (pl.kblk) impl_->alloc->release(pl.kblk, size_t(pl.cap * pl.p.ksz));
        if (pl.table) impl_->alloc->release(pl.table, size_t(pl.tcap * 4));
        if (pl.bblk) impl_->alloc->release(pl.bblk, size_t(pl.bcap));
        if (pl.bspare) impl_->alloc->release(pl.bspare, size_t(pl.bcap));
        for (auto& o : pl.old) impl_->alloc->release(o.first, size_t(o.second));
    }
    if (impl_->charged_to) store_credit(*impl_->charged_to, impl_->charged, 0);
}

ListStore* ListStore::find(const void* p) {
    thread_local ListStore* cache = nullptr;
    thread_local uint64_t cache_epoch = 0;
    const uint64_t e = g_epoch.load(std::memory_order_acquire);
    auto inside = [&](ListStore* s) {
        const uint8_t* b = s->impl_->base;
        return static_cast<const uint8_t*>(p) >= b && size_t(static_cast<const uint8_t*>(p) - b) < s->impl_->size;
    };
    if (cache && cache_epoch == e && inside(cache)) return cache;
    std::lock_guard<std::mutex> g(reg_mu());
    for (ListStore* s : reg())
        if (inside(s)) { cache = s; cache_epoch = g_epoch.load(); return s; }
    return nullptr;
}

bool ListStore::view(uint32_t off, View* out) const {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto it = impl_->places.find(off);
    if (it == impl_->places.end() || !out) return false;
    const Impl::Place& pl = it->second;
    View v;
    v.esz = pl.p.esz; v.ksz = pl.p.ksz; v.text = pl.p.text;
    uint64_t got[6] = {0, 0, 0, 0, 0, 0};
    std::memcpy(got, impl_->base + off, size_t(pl.pair_bytes()));
    if (!pl.blk || pl.len < 0) {
        if (got[0] || got[1] || got[2] || got[3]) return false;   // not what the store wrote
        *out = v;
        return true;
    }
    const uint64_t exp_ptr = uint64_t(uintptr_t(pl.blk));
    if (pl.is_map()) {
        if (got[0] != uint64_t(uintptr_t(pl.kblk)) || got[1] != uint64_t(pl.len) || got[2] != exp_ptr || got[3] != uint64_t(pl.len)) return false;
        if (pl.p.text && (got[4] != uint64_t(uintptr_t(pl.bblk)) || got[5] != pl.blen)) return false;
        v.keys = pl.kblk;
        v.letters = pl.bblk;
        v.letters_len = int64_t(pl.blen);
    } else if (got[0] != exp_ptr || got[1] != uint64_t(pl.len)) {
        return false;
    }
    v.values = pl.blk;
    v.len = pl.len;
    *out = v;
    return true;
}

uint64_t ListStore::block_allocations() const { std::lock_guard<std::mutex> g(impl_->mu); return impl_->allocations; }
uint64_t ListStore::bytes_held() const { std::lock_guard<std::mutex> g(impl_->mu); return impl_->held; }
size_t ListStore::place_count() const { return impl_->places.size(); }

int64_t ListStore::push(const uint8_t* place, int64_t plen) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "push");
    if (!pl) return -1;
    if (!impl_->ensure(*pl, pl->len + 1, false)) return LIST_FAULT(LF_QuotaReturnsZero) ? 0 : -1;
    const int64_t at = pl->len;
    pl->len += 1;
    if (LIST_FAULT(LF_LenTooLarge) && pl->len == int64_t(pl->cap)) pl->len += 1;   // the push that fills the block publishes one too many
    impl_->publish(*pl);
    return at;
}

int64_t ListStore::insert(const uint8_t* place, int64_t plen, int64_t i) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "insert");
    if (!pl) return -1;
    if (i < 0 || i > pl->len)
        return impl_->refuse(pl, TrapReason::BoundsCheck, "insert: index " + std::to_string(i) + " is outside the list '" +
                             pl->p.name + "' (" + std::to_string(pl->len) + (pl->len == 1 ? " element)" : " elements)"));
    const uint64_t esz = pl->p.esz;
    const int64_t shifted = int64_t(uint64_t(pl->len - i) * esz / 16);
    if (!impl_->charge_work(pl, shifted)) return -1;
    if (!impl_->ensure(*pl, pl->len + 1, false)) return LIST_FAULT(LF_QuotaReturnsZero) ? 0 : -1;
    uint64_t count = uint64_t(pl->len - i);
    if (LIST_FAULT(LF_InsertExtra)) count += 1;
    if (count) std::memmove(pl->blk + uint64_t(i + 1) * esz, pl->blk + uint64_t(i) * esz, size_t(count * esz));
    std::memset(pl->blk + uint64_t(i) * esz, 0, size_t(esz));
    pl->len += 1;
    impl_->publish(*pl);
    return i;
}

int64_t ListStore::pop(const uint8_t* place, int64_t plen) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "pop");
    if (!pl) return -1;
    if (pl->len == 0)
        return impl_->refuse(pl, TrapReason::BoundsCheck, "pop: the list '" + pl->p.name + "' is empty");
    pl->len -= 1;
    impl_->publish(*pl);
    return pl->len;
}

int64_t ListStore::remove(const uint8_t* place, int64_t plen, int64_t i) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "remove");
    if (!pl) return -1;
    if (i < 0 || i >= pl->len)
        return impl_->refuse(pl, TrapReason::BoundsCheck, "remove: index " + std::to_string(i) + " is outside the list '" +
                             pl->p.name + "' (" + std::to_string(pl->len) + (pl->len == 1 ? " element)" : " elements)"));
    const uint64_t esz = pl->p.esz;
    const uint64_t count = uint64_t(pl->len - i - 1);
    if (!impl_->charge_work(pl, int64_t(count * esz / 16))) return -1;
    if (count) std::memmove(pl->blk + uint64_t(i) * esz, pl->blk + uint64_t(i + 1) * esz, size_t(count * esz));
    pl->len -= 1;
    impl_->publish(*pl);
    return 0;
}

int64_t ListStore::remove_swap(const uint8_t* place, int64_t plen, int64_t i) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "remove_swap");
    if (!pl) return -1;
    if (i < 0 || i >= pl->len)
        return impl_->refuse(pl, TrapReason::BoundsCheck, "remove_swap: index " + std::to_string(i) + " is outside the list '" +
                             pl->p.name + "' (" + std::to_string(pl->len) + (pl->len == 1 ? " element)" : " elements)"));
    const uint64_t esz = pl->p.esz;
    if (i != pl->len - 1)
        std::memmove(pl->blk + uint64_t(i) * esz, pl->blk + uint64_t(pl->len - 1) * esz, size_t(esz));
    pl->len -= 1;
    impl_->publish(*pl);
    return 0;
}

int64_t ListStore::set_len(const uint8_t* place, int64_t plen, int64_t n) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "set_len", -1);
    if (!pl) return -1;
    if (n < 0)
        return impl_->refuse(pl, TrapReason::BoundsCheck, "the " + std::string(pl->is_map() ? "map" : "list") + " '" + pl->p.name + "' cannot hold " + std::to_string(n) + " elements");
    if (pl->is_map()) {   // clear is all a map has: its entries and index table go, the memory stays
        if (n != 0) return impl_->refuse(pl, TrapReason::BoundsCheck, "set_len: '" + pl->p.name + "' is a map");
        if (pl->len > 0 && pl->table) {
            if (!impl_->charge_work(pl, int64_t(pl->tcap * 4 / 16))) return -1;
            std::memset(pl->table, 0, size_t(pl->tcap * 4));
        }
        pl->len = 0;
        pl->build_probes = 0;
        // text values: the letters stay where they lie (a copy `ys = xs` of a map into itself reads the texts it is clearing); they count
        // as free, and the next full block moves the live ones. Keys alone start again at 0.
        if (pl->text_values()) pl->blive = 0; else pl->blen = 0, pl->blive = 0;
        pl->found = -1;
        impl_->publish(*pl);
        return 0;
    }
    if (LIST_FAULT(LF_ClearReleases) && n == 0 && pl->blk) {
        // control: clear gives the memory back (every later push allocates again)
        impl_->alloc->release(pl->blk, size_t(pl->cap * pl->p.esz));
        pl->blk = nullptr; pl->cap = 0; pl->len = 0;
        impl_->publish(*pl);
        return 0;
    }
    if (n > pl->len) {
        const int64_t add = n - pl->len;
        if (!impl_->charge_work(pl, int64_t(uint64_t(add) * pl->p.esz / 16))) return -1;
        if (!impl_->ensure(*pl, n, false)) return LIST_FAULT(LF_QuotaReturnsZero) ? 0 : -1;
        std::memset(pl->blk + uint64_t(pl->len) * pl->p.esz, 0, size_t(uint64_t(add) * pl->p.esz));
    }
    pl->len = n;
    impl_->publish(*pl);
    return 0;
}

int64_t ListStore::reserve(const uint8_t* place, int64_t plen, int64_t n) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "reserve", -1);
    if (!pl) return -1;
    if (n < 0)
        return impl_->refuse(pl, TrapReason::BoundsCheck, "reserve: '" + pl->p.name + "' cannot hold " + std::to_string(n) + " elements");
    if (!(pl->is_map() ? impl_->ensure_map(*pl, n, true) : impl_->ensure(*pl, n, true))) return LIST_FAULT(LF_QuotaReturnsZero) ? 0 : -1;
    impl_->publish(*pl);
    return 0;
}

int64_t ListStore::map_find(const uint8_t* place, int64_t plen, int64_t key) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "has", 1);
    if (!pl) return -1;
    uint64_t probes = 0;
    const int64_t at = impl_->map_lookup(*pl, Impl::canon(*pl, key), &probes, nullptr);
    if (!impl_->charge_probes(pl, probes)) return -1;
    pl->found = at;
    return at;
}

int64_t ListStore::map_at(const uint8_t* place, int64_t plen, int64_t key) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "at", 1);
    if (!pl) return -1;
    uint64_t probes = 0;
    const int64_t at = impl_->map_lookup(*pl, Impl::canon(*pl, key), &probes, nullptr);
    if (!impl_->charge_probes(pl, probes)) return -1;
    pl->found = at;
    if (at < 0)
        return impl_->refuse(pl, TrapReason::BoundsCheck, "the map '" + pl->p.name + "' has no key " + std::to_string(key) +
                             ": test with has(" + pl->p.name + ", k) or read with get(" + pl->p.name + ", k, d)");
    return at;
}

int64_t ListStore::map_put(const uint8_t* place, int64_t plen, int64_t key) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "put", 1);
    if (!pl) return -1;
    const uint64_t k = Impl::canon(*pl, key);
    uint64_t probes = 0, slot = 0;
    int64_t at = impl_->map_lookup(*pl, k, &probes, &slot);
    if (!impl_->charge_probes(pl, probes)) return -1;
    if (at >= 0) { pl->found = at; return at; }
    const bool grows = uint64_t(pl->len + 1) > pl->cap;
    if (!impl_->ensure_map(*pl, pl->len + 1, false)) return LIST_FAULT(LF_QuotaReturnsZero) ? 0 : -1;
    if (grows) {   // the table is new: where the key goes is looked up there (once per growth; they count towards the next rebuild)
        probes = 0;
        impl_->map_lookup(*pl, k, &probes, &slot);
    }
    pl->build_probes += probes ? probes : 1;   // what putting this key cost, and will cost again when the table is rebuilt
    const uint64_t esz = pl->p.esz, ksz = pl->p.ksz;
    at = pl->len;
    std::memcpy(pl->kblk + uint64_t(at) * ksz, &k, size_t(ksz));
    std::memset(pl->blk + uint64_t(at) * esz, 0, size_t(esz));   // a slot freed by remove may hold an old value
    pl->table[slot] = uint32_t(at + 1);
    pl->len += 1;
    if (LIST_FAULT(LF_LenTooLarge) && pl->len == int64_t(pl->cap)) pl->len += 1;
    pl->found = at;
    impl_->publish(*pl);
    return at;
}

int64_t ListStore::map_remove(const uint8_t* place, int64_t plen, int64_t key) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "remove", 1);
    if (!pl) return -1;
    uint64_t probes = 0;
    const int64_t at = impl_->map_lookup(*pl, Impl::canon(*pl, key), &probes, nullptr);
    if (!impl_->charge_probes(pl, probes)) return -1;
    if (at < 0) return 0;   // an unknown key is no error
    const uint64_t esz = pl->p.esz, ksz = pl->p.ksz, after = uint64_t(pl->len - at - 1);
    const Impl::TVal gone_v = pl->text_values() ? Impl::tval_at(*pl, uint64_t(at)) : Impl::TVal{0, 0};
    // the entries behind it move up, the index table is cleared and every key is put in again: the bytes moved, the slots cleared,
    // and the probes of the rebuild (at most those of the table as it stands) are all charged before anything changes
    const uint64_t rebuild_units = LIST_FAULT(LF_ProbesFree) ? 0 : pl->build_probes / 4;
    if (!impl_->charge_work(pl, int64_t(after * (esz + ksz) / 16 + pl->tcap / 16 + rebuild_units))) return -1;
    if (LIST_FAULT(LF_MapRemoveSwaps)) {   // the control: the last entry fills the hole (the order is lost)
        if (after) {
            std::memmove(pl->kblk + uint64_t(at) * ksz, pl->kblk + uint64_t(pl->len - 1) * ksz, size_t(ksz));
            std::memmove(pl->blk + uint64_t(at) * esz, pl->blk + uint64_t(pl->len - 1) * esz, size_t(esz));
        }
    } else if (after) {
        std::memmove(pl->kblk + uint64_t(at) * ksz, pl->kblk + uint64_t(at + 1) * ksz, size_t(after * ksz));
        std::memmove(pl->blk + uint64_t(at) * esz, pl->blk + uint64_t(at + 1) * esz, size_t(after * esz));
    }
    if (!LIST_FAULT(LF_TextValLive)) pl->blive -= uint64_t(gone_v.e - gone_v.a);   // the letters of its value stay where they lie, and count as free
    pl->len -= 1;
    pl->found = -1;
    impl_->rebuild_table(*pl, 0);
    impl_->publish(*pl);
    return 0;
}

// ---- text keys: the operations -------------------------------------------------------------------------
int64_t ListStore::text_find(const uint8_t* place, int64_t plen, const uint8_t* key, int64_t n) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "has", 2);
    if (!pl) return -1;
    if (n < 0 || n > kMaxTextKey) { pl->found = -1; return -1; }   // such a key is simply not there
    uint8_t buf[256];
    const uint8_t* k = impl_->aside(key, uint64_t(n), buf);
    uint64_t cost = 0;
    const int64_t at = impl_->text_lookup(*pl, k, uint64_t(n), Impl::text_hash(k, uint64_t(n)), impl_->afford16(), &cost, nullptr);
    if (at == -2) { impl_->charge_work(pl, INT64_MAX); return -1; }   // raises "budget exceeded"
    if (!impl_->charge16(pl, cost)) return -1;
    pl->found = at;
    return at;
}

int64_t ListStore::text_at(const uint8_t* place, int64_t plen, const uint8_t* key, int64_t n) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "at", 2);
    if (!pl) return -1;
    int64_t at = -1;
    if (n >= 0 && n <= kMaxTextKey) {
        uint8_t buf[256];
        const uint8_t* k = impl_->aside(key, uint64_t(n), buf);
        uint64_t cost = 0;
        at = impl_->text_lookup(*pl, k, uint64_t(n), Impl::text_hash(k, uint64_t(n)), impl_->afford16(), &cost, nullptr);
        if (at == -2) { impl_->charge_work(pl, INT64_MAX); return -1; }
        if (!impl_->charge16(pl, cost)) return -1;
    }
    if (at < 0) {
        std::string shown;
        const uint64_t m = n < 0 ? 0 : std::min<uint64_t>(uint64_t(n), 40);
        for (uint64_t i = 0; i < m; ++i) {
            const unsigned char c = key[i];
            shown += (c >= 32 && c < 127 && c != '"' && c != '\\') ? char(c) : '?';
        }
        if (n > 40) shown += "...";
        return impl_->refuse(pl, TrapReason::BoundsCheck, "the map '" + pl->p.name + "' has no key \"" + shown + "\": test with has(" + pl->p.name +
                             ", k) or read with get(" + pl->p.name + ", k, d)");
    }
    pl->found = at;
    return at;
}

int64_t ListStore::text_put(const uint8_t* place, int64_t plen, const uint8_t* key, int64_t n) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "put", 2);
    if (!pl) return -1;
    if (n < 0 || n > kMaxTextKey)
        return impl_->refuse(pl, TrapReason::BoundsCheck, "a key of the map '" + pl->p.name + "' can have " + std::to_string(kMaxTextKey) +
                             " bytes, this one has " + std::to_string(n));
    uint8_t buf[256];
    const uint8_t* k = impl_->aside(key, uint64_t(n), buf);
    const uint64_t h = Impl::text_hash(k, uint64_t(n));
    uint64_t cost = 0, slot = 0;
    int64_t at = impl_->text_lookup(*pl, k, uint64_t(n), h, impl_->afford16(), &cost, &slot);
    if (at == -2) { impl_->charge_work(pl, INT64_MAX); return -1; }
    if (at >= 0) {
        if (!impl_->charge16(pl, cost)) return -1;
        pl->found = at;
        return at;
    }
    if (!impl_->charge16(pl, cost + uint64_t(n))) return -1;   // the lookup and the letters stored
    const bool grows = uint64_t(pl->len + 1) > pl->cap;
    if (!impl_->ensure_map(*pl, pl->len + 1, false)) return LIST_FAULT(LF_QuotaReturnsZero) ? 0 : -1;
    if (!impl_->ensure_letters(*pl, uint64_t(n))) {
        impl_->publish(*pl);   // the entries may have grown already: what the place shows must be what the store holds
        return LIST_FAULT(LF_QuotaReturnsZero) ? 0 : -1;
    }
    if (grows) {   // the table is new: where the key goes is looked up there
        uint64_t c2 = 0;
        impl_->text_lookup(*pl, k, uint64_t(n), h, UINT64_MAX, &c2, &slot);
        pl->build_probes += c2 > uint64_t(n) ? (c2 - uint64_t(n)) / 4 : 1;
    } else {
        pl->build_probes += cost > uint64_t(n) ? (cost - uint64_t(n)) / 4 : 1;
    }
    at = pl->len;
    const uint64_t esz = pl->p.esz;
    Impl::TKey t{uint32_t(pl->blen), uint32_t(pl->blen + uint64_t(n)), h};
    if (n) std::memcpy(pl->bblk + pl->blen, k, size_t(n));
    pl->blen += uint64_t(n);
    pl->blive += uint64_t(n);
    std::memcpy(pl->kblk + uint64_t(at) * 16, &t, 16);
    std::memset(pl->blk + uint64_t(at) * esz, 0, size_t(esz));
    pl->table[slot] = uint32_t(at + 1);
    pl->len += 1;
    if (LIST_FAULT(LF_LenTooLarge) && pl->len == int64_t(pl->cap)) pl->len += 1;
    pl->found = at;
    impl_->publish(*pl);
    return at;
}

int64_t ListStore::text_remove(const uint8_t* place, int64_t plen, const uint8_t* key, int64_t n) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "remove", 2);
    if (!pl) return -1;
    if (n < 0 || n > kMaxTextKey) return 0;
    uint8_t buf[256];
    const uint8_t* k = impl_->aside(key, uint64_t(n), buf);
    uint64_t cost = 0;
    const int64_t at = impl_->text_lookup(*pl, k, uint64_t(n), Impl::text_hash(k, uint64_t(n)), impl_->afford16(), &cost, nullptr);
    if (at == -2) { impl_->charge_work(pl, INT64_MAX); return -1; }
    if (!impl_->charge16(pl, cost)) return -1;
    if (at < 0) return 0;
    const uint64_t esz = pl->p.esz, ksz = pl->p.ksz, after = uint64_t(pl->len - at - 1);
    const uint64_t rebuild_units = LIST_FAULT(LF_ProbesFree) ? 0 : pl->build_probes / 4;
    if (!impl_->charge_work(pl, int64_t(after * (esz + ksz) / 16 + pl->tcap / 16 + rebuild_units))) return -1;
    const Impl::TKey gone = Impl::tkey_at(*pl, uint64_t(at));
    const Impl::TVal gone_v = pl->text_values() ? Impl::tval_at(*pl, uint64_t(at)) : Impl::TVal{0, 0};
    if (LIST_FAULT(LF_MapRemoveSwaps)) {   // the control: the last entry fills the hole (the order is lost)
        if (after) {
            std::memmove(pl->kblk + uint64_t(at) * ksz, pl->kblk + uint64_t(pl->len - 1) * ksz, size_t(ksz));
            std::memmove(pl->blk + uint64_t(at) * esz, pl->blk + uint64_t(pl->len - 1) * esz, size_t(esz));
        }
    } else if (after) {
        std::memmove(pl->kblk + uint64_t(at) * ksz, pl->kblk + uint64_t(at + 1) * ksz, size_t(after * ksz));
        std::memmove(pl->blk + uint64_t(at) * esz, pl->blk + uint64_t(at + 1) * esz, size_t(after * esz));
    }
    pl->blive -= uint64_t(gone.e - gone.a);   // the letters stay where they lie, and count as free
    if (!LIST_FAULT(LF_TextValLive)) pl->blive -= uint64_t(gone_v.e - gone_v.a);
    pl->len -= 1;
    pl->found = -1;
    impl_->rebuild_table(*pl, 0);
    impl_->publish(*pl);
    return 0;
}

// ---- text values: the operation ------------------------------------------------------------------------
int64_t ListStore::text_set(const uint8_t* place, int64_t plen, int64_t idx, const uint8_t* text, int64_t n) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "set", 3);
    if (!pl) return -1;
    return impl_->set_value(*pl, idx, text, n);
}

int64_t ListStore::text_set_found(const uint8_t* place, int64_t plen, const uint8_t* text, int64_t n) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "set", 3);
    if (!pl) return -1;
    if (pl->found < 0 || pl->found >= pl->len) return impl_->refuse(pl, TrapReason::BoundsCheck, "the map '" + pl->p.name + "' has no key found");
    return impl_->set_value(*pl, pl->found, text, n);
}

int64_t ListStore::text_found(const uint8_t* place, int64_t plen) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "found", 4);
    if (!pl) return -1;
    if (pl->found < 0 || pl->found >= pl->len) return impl_->refuse(pl, TrapReason::BoundsCheck, "the map '" + pl->p.name + "' has no key found");
    return pl->found;
}

int64_t ListStore::text_eq(const uint8_t* a, int64_t an, const uint8_t* b, int64_t bn) {
    if (an != bn || an < 0) return 0;
    if (an == 0) return 1;
    context_t* c = store_context();
    if (c && c->budget_remaining != INT64_MAX && !LIST_FAULT(LF_TextFree)) {
        const int64_t units = an / 16;
        if (units > c->budget_remaining) {
            raise_pending_trap(c, TrapReason::BudgetExceeded, "budget exceeded in a comparison of texts");
            return -1;
        }
        c->budget_remaining -= units;
    }
    return std::memcmp(a, b, size_t(an)) == 0 ? 1 : 0;
}

int64_t ListStore::text_cmp(const uint8_t* a, int64_t an, const uint8_t* b, int64_t bn) {
    if (an < 0) an = 0;
    if (bn < 0) bn = 0;
    const int64_t n = std::min(an, bn);
    context_t* c = store_context();
    if (c && c->budget_remaining != INT64_MAX && !LIST_FAULT(LF_TextFree)) {
        const int64_t units = n / 16;
        if (units > c->budget_remaining) {
            raise_pending_trap(c, TrapReason::BudgetExceeded, "budget exceeded in a comparison of texts");
            return -1;
        }
        c->budget_remaining -= units;
    }
    int d = n > 0 ? std::memcmp(a, b, size_t(n)) : 0;   // memcmp compares unsigned bytes on every machine; only its sign is defined
    if (LIST_FAULT(LF_TextSigned))
        for (int64_t i = 0; i < n; ++i) if (a[i] != b[i]) { d = int8_t(a[i]) < int8_t(b[i]) ? -1 : 1; break; }
    if (d != 0) return d < 0 ? -1 : 1;
    return an < bn ? -1 : an > bn ? 1 : 0;
}

bool ListStore::adopt(ListStore& old, uint32_t old_off, uint32_t new_off) {
    if (&old == this) return false;
    std::scoped_lock g(impl_->mu, old.impl_->mu);
    auto a = old.impl_->places.find(old_off);
    auto b = impl_->places.find(new_off);
    if (a == old.impl_->places.end() || b == impl_->places.end()) return false;
    auto& from = a->second;
    auto& to = b->second;
    if (from.p.esz != to.p.esz || from.p.ksz != to.p.ksz || from.p.text != to.p.text) return false;
    if (to.blk || to.kblk || to.table || to.bblk || !to.old.empty()) return false;   // the new place already has memory of its own: it keeps it (nothing is dropped)
    // the old store's pair must be the published one, or the host changed it: then nothing is taken
    uint64_t cur[6] = {0, 0, 0, 0, 0, 0};
    std::memcpy(cur, old.impl_->base + old_off, size_t(from.pair_bytes()));
    const uint64_t exp_ptr = from.blk ? uint64_t(uintptr_t(from.blk)) : 0;
    const uint64_t exp_len = exp_ptr ? uint64_t(from.len) : 0;
    if (from.is_map()) {
        if (cur[0] != (exp_ptr ? uint64_t(uintptr_t(from.kblk)) : 0) || cur[1] != exp_len || cur[2] != exp_ptr || cur[3] != exp_len) return false;
        if (from.p.text && (cur[4] != (exp_ptr ? uint64_t(uintptr_t(from.bblk)) : 0) || cur[5] != (exp_ptr ? from.blen : 0))) return false;
    } else if (cur[0] != exp_ptr || cur[1] != exp_len) return false;
    // quota: the blocks are charged to the old store's quota; the new store takes over the charge
    uint64_t bytes = from.cap * from.p.esz + from.cap * from.p.ksz + from.tcap * 4 + from.bcap + (from.bspare ? from.bcap : 0);
    for (auto& o : from.old) bytes += o.second;
    const bool same_quota = old.impl_->charged_to && impl_->quota_for_charge_peek() == old.impl_->charged_to.get();
    if (bytes) {
        if (same_quota) {
            // one quota for both modules: the charge just changes hands
            const uint64_t give = bytes + (from.started ? Impl::kPlaceBytes : 0);
            old.impl_->charged -= std::min(old.impl_->charged, give);
            impl_->charged_to = old.impl_->charged_to;
            impl_->charged += give;
        } else if (!impl_->charge_bytes(&to, bytes + (from.started ? Impl::kPlaceBytes : 0))) return false;
        if (!same_quota && old.impl_->charged_to) {
            const uint64_t give = bytes + (from.started ? Impl::kPlaceBytes : 0);
            store_credit(*old.impl_->charged_to, give, 0);
            old.impl_->charged -= std::min(old.impl_->charged, give);
        }
    }
    to.blk = from.blk; to.cap = from.cap; to.len = from.len; to.started = from.started;
    to.kblk = from.kblk; to.table = from.table; to.tcap = from.tcap; to.build_probes = from.build_probes;
    if (!LIST_FAULT(LF_TextAdoptForgets)) {
        to.bblk = from.bblk; to.bcap = from.bcap; to.blen = from.blen; to.blive = from.blive; to.bspare = from.bspare;
    } else {
        // control: the letters stay behind with the old store (its entries then point at nothing)
        to.bblk = nullptr; to.bcap = 0; to.blen = 0; to.blive = 0; to.bspare = nullptr;
    }
    to.old = std::move(from.old);
    impl_->held += bytes; impl_->allocations += 0;
    old.impl_->held -= std::min(old.impl_->held, bytes);
    if (!LIST_FAULT(LF_TextAdoptForgets)) { from.bblk = nullptr; from.bspare = nullptr; }
    from.bcap = 0; from.blen = 0; from.blive = 0; from.found = -1;
    from.blk = nullptr; from.kblk = nullptr; from.table = nullptr; from.tcap = 0;
    from.cap = 0; from.len = 0; from.started = false; from.old.clear(); from.build_probes = 0;
    impl_->publish(to);
    // the old store must not free what it gave away; its pair is now zero
    std::memset(old.impl_->base + old_off, 0, size_t(from.pair_bytes()));
    return true;
}

// ---- natives -----------------------------------------------------------------------------------------
namespace {
// The wrappers: find the store, then the operation. A place that no store owns is refused with the
// trap of the calling context.
int64_t no_store(const char* op) {
    raise_pending_trap(store_context(), TrapReason::BoundsCheck, (std::string(op) + ": not a list").c_str());
    return -1;
}
int64_t n_push(uint8_t* p, int64_t pl) { auto* s = ListStore::find(p); return s ? s->push(p, pl) : no_store("push"); }
int64_t n_insert(uint8_t* p, int64_t pl, int64_t i) { auto* s = ListStore::find(p); return s ? s->insert(p, pl, i) : no_store("insert"); }
int64_t n_pop(uint8_t* p, int64_t pl) { auto* s = ListStore::find(p); return s ? s->pop(p, pl) : no_store("pop"); }
int64_t n_remove(uint8_t* p, int64_t pl, int64_t i) { auto* s = ListStore::find(p); return s ? s->remove(p, pl, i) : no_store("remove"); }
int64_t n_remove_swap(uint8_t* p, int64_t pl, int64_t i) { auto* s = ListStore::find(p); return s ? s->remove_swap(p, pl, i) : no_store("remove_swap"); }
int64_t n_set_len(uint8_t* p, int64_t pl, int64_t n) { auto* s = ListStore::find(p); return s ? s->set_len(p, pl, n) : no_store("set_len"); }
int64_t n_reserve(uint8_t* p, int64_t pl, int64_t n) { auto* s = ListStore::find(p); return s ? s->reserve(p, pl, n) : no_store("reserve"); }

int64_t n_map_find(uint8_t* p, int64_t pl, int64_t k) { auto* s = ListStore::find(p); return s ? s->map_find(p, pl, k) : no_store("has"); }
int64_t n_map_at(uint8_t* p, int64_t pl, int64_t k) { auto* s = ListStore::find(p); return s ? s->map_at(p, pl, k) : no_store("at"); }
int64_t n_map_put(uint8_t* p, int64_t pl, int64_t k) { auto* s = ListStore::find(p); return s ? s->map_put(p, pl, k) : no_store("put"); }
int64_t n_map_remove(uint8_t* p, int64_t pl, int64_t k) { auto* s = ListStore::find(p); return s ? s->map_remove(p, pl, k) : no_store("remove"); }

int64_t n_text_find(uint8_t* p, int64_t pl, uint8_t* k, int64_t n) { auto* s = ListStore::find(p); return s ? s->text_find(p, pl, k, n) : no_store("has"); }
int64_t n_text_at(uint8_t* p, int64_t pl, uint8_t* k, int64_t n) { auto* s = ListStore::find(p); return s ? s->text_at(p, pl, k, n) : no_store("at"); }
int64_t n_text_put(uint8_t* p, int64_t pl, uint8_t* k, int64_t n) { auto* s = ListStore::find(p); return s ? s->text_put(p, pl, k, n) : no_store("put"); }
int64_t n_text_remove(uint8_t* p, int64_t pl, uint8_t* k, int64_t n) { auto* s = ListStore::find(p); return s ? s->text_remove(p, pl, k, n) : no_store("remove"); }
int64_t n_text_found(uint8_t* p, int64_t pl) { auto* s = ListStore::find(p); return s ? s->text_found(p, pl) : no_store("found"); }
int64_t n_text_eq(uint8_t* a, int64_t an, uint8_t* b, int64_t bn) { return ListStore::text_eq(a, an, b, bn); }
int64_t n_text_cmp(uint8_t* a, int64_t an, uint8_t* b, int64_t bn) { return ListStore::text_cmp(a, an, b, bn); }
int64_t n_text_set(uint8_t* p, int64_t pl, uint8_t* t, int64_t n) { auto* s = ListStore::find(p); return s ? s->text_set_found(p, pl, t, n) : no_store("set"); }

const char* const kNames[] = {"__ember_map_find_text", "__ember_map_at_text", "__ember_map_put_text", "__ember_map_remove_text",
                              "__ember_map_found", "__ember_map_set_text", "__ember_text_eq", "__ember_text_cmp", "__ember_list_push", "__ember_list_insert", "__ember_list_pop", "__ember_list_remove",
                              "__ember_list_remove_swap", "__ember_list_set_len", "__ember_list_reserve",
                              "__ember_map_find", "__ember_map_at", "__ember_map_put", "__ember_map_remove"};
}  // namespace

bool is_list_native(const std::string& name) {
    for (const char* n : kNames) if (name == n) return true;
    return false;
}

void register_list_natives(std::unordered_map<std::string, NativeSig>& natives) {
    auto u8s = [] { return make_slice(std::make_shared<Type>(make_prim(Prim::U8))); };
    auto add = [&](const char* name, void* fn, bool with_arg) {
        NativeSig s;
        s.name = name;
        s.fn_ptr = fn;
        s.ret = type_i64();
        s.params.push_back(u8s());
        if (with_arg) s.params.push_back(type_i64());
        s.slice_readonly = true;   // the wasm emitter must not copy string literals in functions that use lists
        natives[name] = std::move(s);
    };
    add("__ember_list_push", (void*)&n_push, false);
    add("__ember_list_insert", (void*)&n_insert, true);
    add("__ember_list_pop", (void*)&n_pop, false);
    add("__ember_list_remove", (void*)&n_remove, true);
    add("__ember_list_remove_swap", (void*)&n_remove_swap, true);
    add("__ember_list_set_len", (void*)&n_set_len, true);
    add("__ember_list_reserve", (void*)&n_reserve, true);
    add("__ember_map_find", (void*)&n_map_find, true);
    add("__ember_map_at", (void*)&n_map_at, true);
    add("__ember_map_put", (void*)&n_map_put, true);
    add("__ember_map_remove", (void*)&n_map_remove, true);
    auto add2 = [&](const char* name, void* fn, bool with_key) {
        NativeSig sg;
        sg.name = name;
        sg.fn_ptr = fn;
        sg.ret = type_i64();
        sg.params.push_back(u8s());
        if (with_key) sg.params.push_back(u8s());
        sg.slice_readonly = true;
        natives[name] = std::move(sg);
    };
    add2("__ember_map_find_text", (void*)&n_text_find, true);
    add2("__ember_map_at_text", (void*)&n_text_at, true);
    add2("__ember_map_put_text", (void*)&n_text_put, true);
    add2("__ember_map_remove_text", (void*)&n_text_remove, true);
    add2("__ember_map_found", (void*)&n_text_found, false);
    add2("__ember_map_set_text", (void*)&n_text_set, true);
    add2("__ember_text_eq", (void*)&n_text_eq, true);
    natives["__ember_text_eq"].ret = type_bool();   // 0 or 1, as the call says that sema makes of `a == b` (a .em module is held to it when it is loaded)
    add2("__ember_text_cmp", (void*)&n_text_cmp, true);
}

}  // namespace ember
