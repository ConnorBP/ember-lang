// list_store.cpp - see list_store.hpp and docs/planning/plan_TYPED_CONTAINERS.md 4.7, 4.10, 4.11.
#include "list_store.hpp"

#include "context.hpp"
#include "globals.hpp"
#include "typed_containers.hpp"

#include <algorithm>
#include <atomic>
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
            if (kf != cit->second.fields.end() && kf->second.ty && kf->second.ty->elem)
                p.ksz = uint32_t(global_value_bytes(kf->second.ty->elem.get(), &structs));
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
        w.walk(g.ty.get(), o->second, g.name, 0);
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
                               ("budget exceeded in the list '" + pl->p.name + "'").c_str());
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
                ("the list '" + pl->p.name + "' needs " + std::to_string(bytes) + " bytes more, and the lists of this "
                 "program may use " + std::to_string(q.bytes_limit) + " bytes").c_str());
            return false;
        }
        charged += bytes;
        return true;
    }

    // Find the place behind an address, check the pair there. Null (and a trap) when refused.
    Place* acquire(const uint8_t* place, int64_t plen, const char* op) {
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
        uint64_t pp; int64_t plen_now;
        std::memcpy(&pp, base + off, 8);
        std::memcpy(&plen_now, base + off + 8, 8);
        const uint64_t exp_ptr = pl.blk && pl.len >= 0 ? uint64_t(uintptr_t(pl.blk)) : 0;
        const bool same = pp == exp_ptr && plen_now == (exp_ptr ? pl.len : 0);
        if (!same) {
            if (pp == 0 && plen_now == 0) {
                pl.len = 0;   // the host reset its globals: the list is empty, its block is used again
            } else {
                refuse(&pl, TrapReason::BoundsCheck, "the list '" + pl.p.name + "' was changed by the host");
                return nullptr;
            }
        }
        return &pl;
    }
    void publish(Place& pl) {
        const uint64_t pp = pl.blk ? uint64_t(uintptr_t(pl.blk)) : 0;
        int64_t pn = pl.blk ? pl.len : 0;
        std::memcpy(base + pl.p.off, &pp, 8);
        std::memcpy(base + pl.p.off + 8, &pn, 8);
    }
    // Make room for `need` elements (never less capacity than before). `exact`: reserve on a list
    // without memory gives exactly `need`. False: refused (trap raised, nothing changed).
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
};

ListStore::ListStore(uint8_t* base, size_t size, std::vector<ListPlace> places, std::shared_ptr<StoreQuota> quota,
                     ListBlockAllocator* alloc)
    : impl_(new Impl) {
    impl_->base = base;
    impl_->size = size;
    impl_->quota_cfg = std::move(quota);
    impl_->alloc = alloc ? alloc : &list_default_allocator();
    for (auto& p : places) {
        if (uint64_t(p.off) + 16 > size) continue;   // a place that does not fit is not a place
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
                             pl->p.name + "' (" + std::to_string(pl->len) + " elements)");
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
                             pl->p.name + "' (" + std::to_string(pl->len) + " elements)");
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
                             pl->p.name + "' (" + std::to_string(pl->len) + " elements)");
    const uint64_t esz = pl->p.esz;
    if (i != pl->len - 1)
        std::memmove(pl->blk + uint64_t(i) * esz, pl->blk + uint64_t(pl->len - 1) * esz, size_t(esz));
    pl->len -= 1;
    impl_->publish(*pl);
    return 0;
}

int64_t ListStore::set_len(const uint8_t* place, int64_t plen, int64_t n) {
    std::lock_guard<std::mutex> g(impl_->mu);
    auto* pl = impl_->acquire(place, plen, "set_len");
    if (!pl) return -1;
    if (n < 0)
        return impl_->refuse(pl, TrapReason::BoundsCheck, "the list '" + pl->p.name + "' cannot hold " + std::to_string(n) + " elements");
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
    auto* pl = impl_->acquire(place, plen, "reserve");
    if (!pl) return -1;
    if (n < 0)
        return impl_->refuse(pl, TrapReason::BoundsCheck, "reserve: '" + pl->p.name + "' cannot hold " + std::to_string(n) + " elements");
    if (!impl_->ensure(*pl, n, true)) return LIST_FAULT(LF_QuotaReturnsZero) ? 0 : -1;
    impl_->publish(*pl);
    return 0;
}

bool ListStore::adopt(ListStore& old, uint32_t old_off, uint32_t new_off) {
    if (&old == this) return false;
    std::scoped_lock g(impl_->mu, old.impl_->mu);
    auto a = old.impl_->places.find(old_off);
    auto b = impl_->places.find(new_off);
    if (a == old.impl_->places.end() || b == impl_->places.end()) return false;
    auto& from = a->second;
    auto& to = b->second;
    if (from.p.esz != to.p.esz || from.p.ksz != to.p.ksz) return false;
    // the old store's pair must be the published one, or the host changed it: then nothing is taken
    uint64_t pp; int64_t pn;
    std::memcpy(&pp, old.impl_->base + old_off, 8);
    std::memcpy(&pn, old.impl_->base + old_off + 8, 8);
    const uint64_t exp_ptr = from.blk ? uint64_t(uintptr_t(from.blk)) : 0;
    if (pp != exp_ptr || pn != (exp_ptr ? from.len : 0)) return false;
    // quota: the blocks are charged to the old store's quota; the new store takes over the charge
    uint64_t bytes = from.cap * from.p.esz;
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
    to.old = std::move(from.old);
    impl_->held += bytes; impl_->allocations += 0;
    old.impl_->held -= std::min(old.impl_->held, bytes);
    from.blk = nullptr; from.cap = 0; from.len = 0; from.started = false; from.old.clear();
    impl_->publish(to);
    // the old store must not free what it gave away; its pair is now zero
    std::memset(old.impl_->base + old_off, 0, 16);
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

const char* const kNames[] = {"__ember_list_push", "__ember_list_insert", "__ember_list_pop", "__ember_list_remove",
                              "__ember_list_remove_swap", "__ember_list_set_len", "__ember_list_reserve"};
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
}

}  // namespace ember
