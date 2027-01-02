// list_store_test: the ListStore on its own (no compiler): growth, reuse, shrink, quota, the place check,
// a pair changed by the host, a reset, hot-swap adoption, and the guard-page allocator. Built also with
// EMBER_LIST_STORE_FAULTS in list_store_faults_test (each fault must be seen as a failure here or in list_safety).
#include "list_store.hpp"
#include "context.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <string>
#include <utility>
#include <vector>

using namespace ember;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

struct Pair { uint64_t p; int64_t n; };
static Pair pair_at(const std::vector<uint8_t>& b, size_t off) { Pair r; std::memcpy(&r, b.data() + off, 16); return r; }

// The default allocator, but a block that is given back is overwritten and kept until the test ends: reading a block after its release gives wrong
// values on every system, instead of the old ones where the system happens to leave them alone (Windows did). And behind every block stand 16 bytes of
// our own: a write past the end is seen where there are no guard pages (Windows, WebAssembly).
struct SpoilingAllocator : ListBlockAllocator {
    static constexpr size_t kEdge = 16;
    struct Block { uint8_t* p; size_t n; bool released; };
    std::vector<Block> blocks;
    int torn = 0;
    void edge(const Block& b) { for (size_t i = 0; i < kEdge; ++i) if (b.p[b.n + i] != uint8_t(0xC7 - i)) { ++torn; break; } }
    void* alloc(size_t n) override {
        uint8_t* p = static_cast<uint8_t*>(list_default_allocator().alloc(n + kEdge));
        if (!p) return nullptr;
        for (size_t i = 0; i < kEdge; ++i) p[n + i] = uint8_t(0xC7 - i);
        blocks.push_back({p, n, false});
        return p;
    }
    void release(void* p, size_t n) override {
        if (!p) return;
        for (Block& b : blocks) if (b.p == p && !b.released) { edge(b); b.released = true; }
        std::memset(p, 0xDD, n);
    }
    void edges() { for (const Block& b : blocks) if (!b.released) edge(b); }      // the blocks that are still in use
    ~SpoilingAllocator() override { for (Block& b : blocks) list_default_allocator().release(b.p, b.n + kEdge); }
};

int main(int argc, char** argv) {
    if (const char* f = std::getenv("LIST_FAULT")) list_store_set_fault(std::atoi(f));
    const bool guard = argc > 1 && std::strcmp(argv[1], "guard") == 0;
    static SpoilingAllocator spoiling;
    // without guard pages (Windows) the guard allocator is the default one: the spoiling one stands in for it, so the controls below it stay reliable
    const bool have_guard = &list_guard_allocator() != &list_default_allocator();
    ListBlockAllocator& A = guard && have_guard ? list_guard_allocator() : static_cast<ListBlockAllocator&>(spoiling);
    std::vector<uint8_t> g(256, 0);
    // two places: a list of 8-byte elements at 16 and a list of 12-byte elements at 64
    {
        ListStore s(g.data(), g.size(), {{16, 8, 0, "xs"}, {64, 12, 0, "ys"}}, std::make_shared<StoreQuota>(), &A);
        CHECK(s.place_count() == 2);
        uint8_t* X = g.data() + 16;
        // push grows 0 -> 8 -> 16 and keeps the elements
        for (int64_t i = 0; i < 20; ++i) {
            int64_t at = s.push(X, 1);
            CHECK(at == i);
            Pair p = pair_at(g, 16);
            CHECK(p.n == i + 1);
            reinterpret_cast<int64_t*>(p.p)[at] = i * 3;
        }
        Pair p = pair_at(g, 16);
        for (int64_t i = 0; i < 20; ++i) CHECK(reinterpret_cast<int64_t*>(p.p)[i] == i * 3);
        {   // a view taken before a growth still reads (old blocks are kept): grow once more, then read the old block
            Pair old = p;
            for (int i = 0; i < 20; ++i) CHECK(s.push(X, 1) >= 0);
            CHECK(pair_at(g, 16).p != old.p);
            for (int64_t i = 0; i < 20; ++i) CHECK(reinterpret_cast<int64_t*>(old.p)[i] == i * 3);
            CHECK(s.set_len(X, 1, 20) == 0);
            p = pair_at(g, 16);
        }
        CHECK(s.block_allocations() == 4);   // 8, 16, 32, then 64 after the extra pushes below
        // pop returns the new length; empty pop refuses
        CHECK(s.pop(X, 1) == 19);
        CHECK(pair_at(g, 16).n == 19);
        // remove keeps the order, remove_swap moves the last one in
        CHECK(s.remove(X, 1, 2) == 0);
        p = pair_at(g, 16);
        CHECK(p.n == 18 && reinterpret_cast<int64_t*>(p.p)[2] == 9);
        CHECK(s.remove_swap(X, 1, 0) == 0);
        p = pair_at(g, 16);
        CHECK(p.n == 17 && reinterpret_cast<int64_t*>(p.p)[0] == 54);
        CHECK(s.remove(X, 1, 17) == -1);
        CHECK(s.remove(X, 1, -1) == -1);
        // insert shifts up
        CHECK(s.insert(X, 1, 1) == 1);
        p = pair_at(g, 16);
        CHECK(p.n == 18 && reinterpret_cast<int64_t*>(p.p)[1] == 0);
        CHECK(s.insert(X, 1, 19) == -1);
        // clear keeps the memory: no new allocation for 30 pushes after a clear
        CHECK(s.set_len(X, 1, 0) == 0);
        const uint64_t before = s.block_allocations();
        for (int i = 0; i < 30; ++i) CHECK(s.push(X, 1) == i);
        CHECK(s.block_allocations() == before);
        // set_len up zeroes
        CHECK(s.set_len(X, 1, 5) == 0);
        CHECK(s.set_len(X, 1, 40) == 0);
        p = pair_at(g, 16);
        for (int i = 5; i < 40; ++i) CHECK(reinterpret_cast<int64_t*>(p.p)[i] == 0);
        // reserve on an empty list gives exactly n
        uint8_t* Y = g.data() + 64;
        CHECK(s.reserve(Y, 1, 5) == 0);
        const uint64_t a1 = s.block_allocations();
        for (int i = 0; i < 5; ++i) CHECK(s.push(Y, 1) == i);
        CHECK(s.block_allocations() == a1);
        CHECK(s.reserve(Y, 1, -1) == -1);
        {   // a full block, then insert at 0: moves exactly len elements (one more reads past the block)
            CHECK(s.set_len(Y, 1, 0) == 0);
            CHECK(s.reserve(Y, 1, 5) == 0);
            for (int i = 0; i < 5; ++i) CHECK(s.push(Y, 1) == i);
            Pair yp = pair_at(g, 64);
            CHECK(yp.n == 5);
            for (int i = 0; i < 60; ++i) reinterpret_cast<uint8_t*>(yp.p)[i] = uint8_t(i);
            CHECK(s.insert(Y, 1, 0) == 0);   // grows first (cap 5 is full), so test the full case on the new block next
            yp = pair_at(g, 64);
            CHECK(yp.n == 6 && reinterpret_cast<uint8_t*>(yp.p)[12] == 0 && reinterpret_cast<uint8_t*>(yp.p)[13] == 1);
            while (s.push(Y, 1) >= 0 && pair_at(g, 64).n < 10) {}
            CHECK(s.insert(Y, 1, 0) == 0);   // cap is 10, len 10: grows again (to 20); insert shifts 10 elements
            CHECK(s.set_len(Y, 1, 19) == 0);
            CHECK(s.insert(Y, 1, 0) == 0);   // fills the block of 20 exactly: one element moved too many would leave it
            CHECK(pair_at(g, 64).n == 20);
        }
        // the place check: a wrong address, one byte off, the wrong length of view, outside the block
        CHECK(s.push(g.data() + 17, 1) == -1);
        CHECK(s.push(g.data() + 32, 1) == -1);
        CHECK(s.push(X, 2) == -1);
        CHECK(s.push(X, 0) == -1);
        uint8_t other[16] = {0};
        CHECK(ListStore::find(other) == nullptr);
        CHECK(ListStore::find(X) == &s);
        // a pair changed by the host is refused
        Pair saved = pair_at(g, 16);
        Pair forged = saved; forged.n += 1;
        std::memcpy(g.data() + 16, &forged, 16);
        CHECK(s.push(X, 1) == -1);
        std::memcpy(g.data() + 16, &saved, 16);
        CHECK(s.push(X, 1) >= 0);
        // a host reset (zero) empties the list and reuses its block
        const uint64_t a2 = s.block_allocations();
        std::memset(g.data(), 0, g.size());
        CHECK(s.push(X, 1) == 0);
        CHECK(s.block_allocations() == a2);
        // size limits: more than 2^31-1 elements are refused
        CHECK(s.set_len(X, 1, 3000000000ll) == -1);
    }
    // quota: a limit of 1 KiB refuses growth and changes nothing
    {
        std::fill(g.begin(), g.end(), 0);
        auto q = std::make_shared<StoreQuota>();
        q->bytes_limit = 1024;
        ListStore s(g.data(), g.size(), {{16, 8, 0, "xs"}}, q, &A);
        uint8_t* X = g.data() + 16;
        int64_t ok = 0;
        while (ok < 100000 && s.push(X, 1) >= 0) ++ok;
        CHECK(ok == 64 + 0 || ok == 56 || ok > 0);
        Pair p = pair_at(g, 16);
        CHECK(p.n == ok);   // the failed push changed nothing
        CHECK(q->bytes_used.load() <= 1024);
    }
    // hot swap: adopt moves blocks and the pair; the old store frees nothing it gave away
    {
        std::fill(g.begin(), g.end(), 0);
        std::vector<uint8_t> g2(256, 0);
        ListStore a(g.data(), g.size(), {{16, 8, 0, "xs"}}, std::make_shared<StoreQuota>(), &A);
        for (int i = 0; i < 10; ++i) a.push(g.data() + 16, 1);
        {
            ListStore b(g2.data(), g2.size(), {{32, 8, 0, "xs"}, {64, 4, 0, "other"}}, std::make_shared<StoreQuota>(), &A);
            CHECK(!b.adopt(a, 16, 64));   // element size differs
            CHECK(b.adopt(a, 16, 32));
            CHECK(pair_at(g2, 32).n == 10);
            CHECK(b.push(g2.data() + 32, 1) == 10);
            CHECK(a.push(g.data() + 16, 1) == 0);   // the old store has an empty list again
        }
    }

    // ---- maps (a place with a key size holds two pairs: keys, then values) ----
    {
        struct MPair { uint64_t kp; int64_t kn; uint64_t vp; int64_t vn; };
        auto mp = [&](const std::vector<uint8_t>& b, size_t off) { MPair r; std::memcpy(&r, b.data() + off, 32); return r; };
        std::vector<uint8_t> mg(512, 0);
        auto q = std::make_shared<StoreQuota>();
        ListStore s(mg.data(), mg.size(), {{32, 8, 4, "m"}, {96, 1, 8, "w"}, {160, 8, 0, "xs"}}, q, &A);
        uint8_t* M = mg.data() + 32;
        uint8_t* W = mg.data() + 96;
        uint8_t* X = mg.data() + 160;
        // insertion order, growth 8 -> 16 -> 32 -> 64, values zeroed, an old key updates in place
        std::vector<int64_t> model;   // keys in order
        for (int64_t i = 0; i < 50; ++i) {
            const int64_t key = (i * 7919) % 1000 - 200;   // some negative: a u32 key keeps its low 4 bytes
            const int64_t at = s.map_put(M, 1, key);
            CHECK(at == i);
            MPair p = mp(mg, 32);
            CHECK(p.kn == i + 1 && p.vn == i + 1);
            CHECK(reinterpret_cast<int64_t*>(p.vp)[at] == 0);
            reinterpret_cast<int64_t*>(p.vp)[at] = key * 3;
            model.push_back(key);
        }
        {
            MPair p = mp(mg, 32);
            for (int64_t i = 0; i < 50; ++i) {
                CHECK(int64_t(reinterpret_cast<uint32_t*>(p.kp)[i]) == int64_t(uint32_t(model[size_t(i)])));
                CHECK(s.map_find(M, 1, model[size_t(i)]) == i);
                CHECK(s.map_at(M, 1, model[size_t(i)]) == i);
                CHECK(reinterpret_cast<int64_t*>(p.vp)[i] == model[size_t(i)] * 3);
                CHECK(s.map_put(M, 1, model[size_t(i)]) == i);   // known key: the same index, nothing added
            }
            CHECK(mp(mg, 32).kn == 50);
            CHECK(s.map_find(M, 1, 123456) == -1);
            CHECK(s.map_find(M, 1, int64_t(uint32_t(model[0])) + (int64_t(1) << 32)) == 0);   // only the low 4 bytes count
        }
        CHECK(s.map_at(M, 1, 123456) == -1);          // the trap text is raised without a context: only the result is checked here
        // remove keeps the order of the others; an unknown key does nothing
        CHECK(s.map_remove(M, 1, 123456) == 0 && mp(mg, 32).kn == 50);
        CHECK(s.map_remove(M, 1, model[3]) == 0);
        model.erase(model.begin() + 3);
        {
            MPair p = mp(mg, 32);
            CHECK(p.kn == 49);
            for (int64_t i = 0; i < 49; ++i) {
                CHECK(int64_t(reinterpret_cast<uint32_t*>(p.kp)[i]) == int64_t(uint32_t(model[size_t(i)])));
                CHECK(s.map_find(M, 1, model[size_t(i)]) == i);
                CHECK(reinterpret_cast<int64_t*>(p.vp)[i] == model[size_t(i)] * 3);
            }
            CHECK(s.map_find(M, 1, (7919 * 3) % 1000 - 200) == -1);
        }
        // a removed key put in again goes to the end, with a zeroed value (the slot may hold the old value)
        {
            const int64_t gone = (3 * 7919) % 1000 - 200;
            CHECK(s.map_put(M, 1, gone) == 49);
            CHECK(reinterpret_cast<int64_t*>(mp(mg, 32).vp)[49] == 0);
        }
        // clear (set_len 0) keeps the memory: no allocation for 60 new keys, the index is empty
        CHECK(s.set_len(M, 1, 0) == 0);
        {
            const uint64_t before = s.block_allocations();
            CHECK(s.map_find(M, 1, model[0]) == -1);
            for (int64_t i = 0; i < 60; ++i) CHECK(s.map_put(M, 1, i * 5) == i);
            CHECK(s.block_allocations() == before);
        }
        CHECK(s.set_len(M, 1, 3) == -1);              // a map can only be cleared
        CHECK(s.set_len(M, 1, -1) == -1);
        // a one-byte key table and 8-byte keys of the other place; a value size of 1
        for (int64_t i = 0; i < 40; ++i) CHECK(s.map_put(W, 1, int64_t(0x9e3779b97f4a7c15ull * uint64_t(i + 1))) == i);
        CHECK(s.map_find(W, 1, int64_t(0x9e3779b97f4a7c15ull * 40)) == 39);
        CHECK(s.reserve(W, 1, 500) == 0);
        {
            const uint64_t before = s.block_allocations();
            for (int64_t i = 40; i < 500; ++i) CHECK(s.map_put(W, 1, int64_t(0x9e3779b97f4a7c15ull * uint64_t(i + 1))) == i);
            CHECK(s.block_allocations() == before);   // reserve made room for all of them
            for (int64_t i = 0; i < 500; ++i) CHECK(s.map_find(W, 1, int64_t(0x9e3779b97f4a7c15ull * uint64_t(i + 1))) == i);
        }
        {   // old blocks of a map stay readable after growth (a pair a script copied before a growth never points to freed memory)
            const uint64_t reserve_to = 4000;
            MPair old = mp(mg, 96);
            const int64_t n0 = old.kn;
            std::vector<int64_t> oldkeys(static_cast<size_t>(n0));
            for (int64_t i = 0; i < n0; ++i) oldkeys[size_t(i)] = int64_t(reinterpret_cast<uint64_t*>(old.kp)[i]);
            CHECK(s.reserve(W, 1, int64_t(reserve_to)) == 0);
            CHECK(mp(mg, 96).kp != old.kp);
            for (int64_t i = 0; i < n0; ++i) CHECK(int64_t(reinterpret_cast<uint64_t*>(old.kp)[i]) == oldkeys[size_t(i)]);
            for (int64_t i = 0; i < n0; ++i) (void)reinterpret_cast<volatile uint8_t*>(old.vp)[i];
        }
        // the wrong kind of native for a place is refused, and so are wrong places and wrong view lengths
        CHECK(s.push(M, 1) == -1);
        CHECK(s.pop(M, 1) == -1);
        CHECK(s.insert(M, 1, 0) == -1);
        CHECK(s.remove(M, 1, 0) == -1);
        CHECK(s.remove_swap(M, 1, 0) == -1);
        CHECK(s.map_put(X, 1, 1) == -1);
        CHECK(s.map_find(X, 1, 1) == -1);
        CHECK(s.map_remove(X, 1, 1) == -1);
        CHECK(s.map_put(M + 1, 1, 1) == -1);
        CHECK(s.map_put(M + 16, 1, 1) == -1);      // the middle of the place
        CHECK(s.map_put(M, 2, 1) == -1);
        CHECK(s.map_find(M, 0, 1) == -1);
        CHECK(s.push(X, 1) == 0);                    // the list place next door still works
        // a pair changed by the host is refused: either of the two
        {
            MPair saved = mp(mg, 32);
            for (int which = 0; which < 4; ++which) {
                MPair f = saved;
                if (which == 0) f.kn += 1; else if (which == 1) f.vn += 1; else if (which == 2) f.kp += 8; else f.vp += 8;
                std::memcpy(mg.data() + 32, &f, 32);
                CHECK(s.map_put(M, 1, 7) == -1);
                CHECK(s.map_find(M, 1, 5) == -1);
            }
            std::memcpy(mg.data() + 32, &saved, 32);
            CHECK(s.map_find(M, 1, 5) == 1);
        }
        // a host reset (all 32 bytes zero) empties the map and reuses its blocks
        {
            const uint64_t a2 = s.block_allocations();
            std::memset(mg.data() + 32, 0, 32);
            CHECK(s.map_find(M, 1, 5) == -1);
            CHECK(s.map_put(M, 1, 5) == 0);
            CHECK(s.map_find(M, 1, 5) == 0);
            CHECK(s.block_allocations() == a2);
        }
        // too many entries
        CHECK(s.reserve(M, 1, 400000000) == -1);
    }
    // a map under a quota: a growth that does not fit changes nothing (all three blocks or none)
    {
        std::vector<uint8_t> mg(256, 0);
        auto q = std::make_shared<StoreQuota>();
        q->bytes_limit = 4096;
        ListStore s(mg.data(), mg.size(), {{32, 8, 8, "m"}}, q, &A);
        uint8_t* M = mg.data() + 32;
        int64_t ok = 0;
        while (ok < 100000 && s.map_put(M, 1, ok * 31 + 1) >= 0) ++ok;
        CHECK(ok > 8 && ok < 1000);
        uint64_t used = q->bytes_used.load();
        CHECK(used <= 4096);
        CHECK(s.map_put(M, 1, ok * 31 + 1) == -1);      // still refused; nothing leaked
        CHECK(q->bytes_used.load() == used);
        for (int64_t i = 0; i < ok; ++i) CHECK(s.map_find(M, 1, i * 31 + 1) == i);   // every earlier entry is still there
        CHECK(s.map_put(M, 1, 32) == 1);                // an existing key still works
    }
    // hot swap of a map: the kept blocks follow, both pairs are rewritten, the old store gives nothing back twice
    {
        std::vector<uint8_t> g1(256, 0), g2(256, 0);
        ListStore a(g1.data(), g1.size(), {{32, 8, 4, "m"}}, std::make_shared<StoreQuota>(), &A);
        for (int64_t i = 0; i < 30; ++i) a.map_put(g1.data() + 32, 1, i + 100);
        {
            ListStore b(g2.data(), g2.size(), {{64, 8, 4, "m"}, {128, 8, 8, "k8"}, {192, 4, 4, "v4"}}, std::make_shared<StoreQuota>(), &A);
            CHECK(!b.adopt(a, 32, 128));   // key size differs
            CHECK(!b.adopt(a, 32, 192));   // value size differs
            CHECK(b.adopt(a, 32, 64));
            CHECK(b.map_find(g2.data() + 64, 1, 129) == 29);
            CHECK(b.map_put(g2.data() + 64, 1, 7) == 30);
            CHECK(a.map_put(g1.data() + 32, 1, 7) == 0);   // the old store has an empty map again
        }
    }
    // keys chosen to collide cost what they take: 1000 keys whose hash has the same low 11 bits are put into a table of 2048 slots; the
    // probes (about half a million) are charged to the budget, a quarter unit each (fault 7: they are not)
    {
        auto unmix = [](uint64_t z) {   // the inverse of the store's hash, so that the colliding keys can be computed
            z ^= (z >> 31) ^ (z >> 62);
            z *= 0x319642b2d24d8ec3ull;
            z ^= (z >> 27) ^ (z >> 54);
            z *= 0x96de1b173f119089ull;
            z ^= (z >> 30) ^ (z >> 60);
            return z - 0x9E3779B97F4A7C15ull;
        };
        std::vector<uint8_t> mg(64, 0);
        context_t ctx;
        ctx.budget_remaining = int64_t(1) << 40;
        StoreContextScope scope(&ctx);
        ListStore s(mg.data(), mg.size(), {{16, 8, 8, "m"}}, std::make_shared<StoreQuota>(), &A);
        uint8_t* M = mg.data() + 16;
        CHECK(s.reserve(M, 1, 1000) == 0);
        const int64_t after_reserve = ctx.budget_remaining;
        uint64_t expect = 0;
        for (uint64_t j = 0; j < 1000; ++j) {
            const uint64_t key = unmix((j << 11) | 5);   // every one of them starts at slot 5 of 2048
            CHECK(s.map_put(M, 1, int64_t(key)) == int64_t(j));
            expect += (j + 1) / 4;   // the miss walks j occupied slots and one free one: j + 1 probes, floor((j + 1) / 4) units
        }
        const int64_t used = after_reserve - ctx.budget_remaining;
        CHECK(uint64_t(used) == expect);
        CHECK(used > 100000);
        // Rebuilding the index table for these keys takes as many probes again (1 + 2 + ... + 1000 = 500500). A remove rebuilds it,
        // so it is charged for that before it changes anything: with too little budget nothing happens, with enough it costs it.
        const uint64_t last = unmix((uint64_t(999) << 11) | 5), first = unmix(5);
        ctx.budget_remaining = 100000;   // less than the 125125 units of the rebuild
        const uint64_t held = s.bytes_held();
        CHECK(s.map_remove(M, 1, int64_t(last)) == -1);
        CHECK(ctx.pending_trap == TrapReason::BudgetExceeded && ctx.pending_budget_left == 100000 - 1000 / 4);   // only the lookup was paid
        clear_pending_trap(&ctx);
        ctx.budget_remaining = int64_t(1) << 40;
        CHECK(s.map_find(M, 1, int64_t(last)) == 999 && s.map_find(M, 1, int64_t(first)) == 0);
        int64_t before = ctx.budget_remaining;
        CHECK(s.map_remove(M, 1, int64_t(last)) == 0);
        CHECK(before - ctx.budget_remaining >= 125125);
        CHECK(s.map_find(M, 1, int64_t(last)) == -1 && s.map_find(M, 1, int64_t(first)) == 0);
        // after the remove the table costs 499500 probes; removing the first key shifts 998 entries and is charged the same way
        before = ctx.budget_remaining;
        CHECK(s.map_remove(M, 1, int64_t(first)) == 0);
        CHECK(before - ctx.budget_remaining >= 499500 / 4);
        CHECK(s.map_put(M, 1, int64_t(first)) == 998 && s.map_put(M, 1, int64_t(last)) == 999);
        // Growth fills a new table from the old keys: the same charge, stopped at what the budget can pay, and nothing changes
        // when it cannot (the blocks made for it are given back, the quota too).
        CHECK(s.bytes_held() == held);
        ctx.budget_remaining = 2000;
        CHECK(s.reserve(M, 1, 3000) == -1);
        CHECK(ctx.pending_trap == TrapReason::BudgetExceeded);
        clear_pending_trap(&ctx);
        CHECK(s.bytes_held() == held);
        ctx.budget_remaining = int64_t(1) << 40;
        CHECK(s.map_find(M, 1, int64_t(last)) == 999 && s.map_find(M, 1, int64_t(first)) == 998);
        before = ctx.budget_remaining;
        CHECK(s.reserve(M, 1, 3000) == 0);
        CHECK(before - ctx.budget_remaining > 20000);   // four runs of 250 keys in 8192 slots: about 125000 probes
        CHECK(s.map_find(M, 1, int64_t(last)) == 999 && s.map_find(M, 1, int64_t(first)) == 998);
        CHECK(s.map_put(M, 1, 12345) == 1000);
    }

    // ---- maps with text keys: a place of 48 bytes (keys, values, letters; the entries are {start, end, hash}) ----
    {
        struct TPair { uint64_t kp; int64_t kn; uint64_t vp; int64_t vn; uint64_t bp; int64_t bn; };
        struct TKeyE { uint32_t a, e; uint64_t h; };
        auto tp = [&](const std::vector<uint8_t>& b, size_t off) { TPair r; std::memcpy(&r, b.data() + off, 48); return r; };
        auto mixf = [](uint64_t z) { z += 0x9E3779B97F4A7C15ull; z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); };
        auto unmix = [](uint64_t z) {
            z ^= (z >> 31) ^ (z >> 62); z *= 0x319642b2d24d8ec3ull; z ^= (z >> 27) ^ (z >> 54); z *= 0x96de1b173f119089ull; z ^= (z >> 30) ^ (z >> 60);
            return z - 0x9E3779B97F4A7C15ull;
        };
        context_t tctx;
        StoreContextScope tscope(&tctx);
        auto clr = [&] { clear_pending_trap(&tctx); tctx.budget_remaining = INT64_MAX; };
        auto K = [](const std::string& k) { return reinterpret_cast<const uint8_t*>(k.data()); };
        auto put = [&](ListStore& s, uint8_t* M, const std::string& k) { return s.text_put(M, 1, K(k), int64_t(k.size())); };
        auto find = [&](ListStore& s, uint8_t* M, const std::string& k) { return s.text_find(M, 1, K(k), int64_t(k.size())); };
        auto letters = [&](const std::vector<uint8_t>& b, size_t off, int64_t i) {
            TPair p = tp(b, off);
            TKeyE e; std::memcpy(&e, reinterpret_cast<const uint8_t*>(p.kp) + i * 16, 16);
            return std::string(reinterpret_cast<const char*>(p.bp) + e.a, e.e - e.a);
        };
        // 1. the basics, boundary lengths, order, values
        {
            std::vector<uint8_t> g(256, 0);
            ListStore s(g.data(), g.size(), {{16, 8, 16, "ages", 1}, {80, 8, 16, "nums", 0}, {144, 8, 0, "xs"}}, std::make_shared<StoreQuota>(), &A);
            uint8_t* M = g.data() + 16;
            CHECK(find(s, M, "Romi") == -1);
            std::vector<std::string> keys = {"", "a", "Romi", "romi", std::string("ab\0cd", 5), std::string(8, 'x'), std::string(9, 'y'), std::string(255, 'z')};
            for (size_t i = 0; i < keys.size(); ++i) {
                CHECK(put(s, M, keys[i]) == int64_t(i));
                reinterpret_cast<int64_t*>(tp(g, 16).vp)[i] = int64_t(i) * 11;
            }
            for (size_t i = 0; i < keys.size(); ++i) {
                CHECK(find(s, M, keys[i]) == int64_t(i));
                CHECK(s.text_found(M, 1) == int64_t(i));
                CHECK(letters(g, 16, int64_t(i)) == keys[i]);
                CHECK(put(s, M, keys[i]) == int64_t(i));   // a known key: the same index
            }
            CHECK(find(s, M, "Rom") == -1 && find(s, M, "Romii") == -1 && find(s, M, "ROMI") == -1);
            CHECK(put(s, M, std::string(256, 'q')) == -1);          // too long: refused with a message
            clr();
            CHECK(find(s, M, std::string(256, 'z')) == -1);         // too long: simply not there
            CHECK(s.text_at(M, 1, K(keys[2]), 4) == 2);
            CHECK(s.text_at(M, 1, K(std::string("Romy")), 4) == -1);
            clr();
            // remove keeps the order and the letters of the others
            CHECK(s.text_remove(M, 1, K(keys[2]), 4) == 0);
            CHECK(s.text_remove(M, 1, K(keys[2]), 4) == 0);        // unknown: no error
            CHECK(tp(g, 16).kn == int64_t(keys.size()) - 1 && tp(g, 16).bn > 0);
            for (size_t i = 0; i < keys.size(); ++i) {
                const int64_t at = find(s, M, keys[i]);
                if (i == 2) CHECK(at == -1);
                else { CHECK(at == (i < 2 ? int64_t(i) : int64_t(i) - 1)); CHECK(reinterpret_cast<int64_t*>(tp(g, 16).vp)[at] == int64_t(i) * 11); }
            }
            // the wrong kind of place and the wrong native
            CHECK(s.text_find(g.data() + 80, 1, K(keys[1]), 1) == -1); clr();
            CHECK(s.map_find(M, 1, 5) == -1); clr();
            CHECK(s.text_find(g.data() + 144, 1, K(keys[1]), 1) == -1); clr();
            CHECK(s.text_find(M, 2, K(keys[1]), 1) == -1); clr();
            CHECK(s.text_find(M + 1, 1, K(keys[1]), 1) == -1); clr();
            // a pair changed by the host
            uint64_t save; std::memcpy(&save, g.data() + 16 + 32, 8);
            const uint64_t other = save + 8;
            std::memcpy(g.data() + 16 + 32, &other, 8);
            CHECK(find(s, M, keys[1]) == -1); clr();
            std::memcpy(g.data() + 16 + 32, &save, 8);
            CHECK(find(s, M, keys[1]) == 1);
            // clear: empty again, the letters start at 0, and the key may be re-put
            CHECK(s.set_len(M, 1, 0) == 0);
            CHECK(tp(g, 16).kn == 0 && tp(g, 16).bn == 0);
            CHECK(find(s, M, keys[1]) == -1 && put(s, M, "n") == 0 && letters(g, 16, 0) == "n");
            // a reset of the globals: all zero
            std::memset(g.data() + 16, 0, 48);
            CHECK(find(s, M, "n") == -1 && put(s, M, "m") == 0);
        }
        // 2. a key that is a view of the same map, also while the letters move (two blocks take turns)
        {
            std::vector<uint8_t> g(64, 0);
            ListStore s(g.data(), g.size(), {{16, 8, 16, "m", 1}}, std::make_shared<StoreQuota>(), &A);
            uint8_t* M = g.data() + 16;
            auto key = [](int i) { char b[17]; std::snprintf(b, sizeof b, "key-%012d", i); return std::string(b, 16); };
            for (int i = 1; i <= 4; ++i) CHECK(put(s, M, key(i)) == i - 1);
            const TPair p0 = tp(g, 16);
            const uint8_t* v = reinterpret_cast<const uint8_t*>(p0.bp);   // the view of key(1) in the first block
            for (int i = 1; i <= 3; ++i) CHECK(s.text_remove(M, 1, K(key(i)), 16) == 0);
            CHECK(put(s, M, key(5)) == 1);                                // move 1: the live letters go to the second block
            CHECK(tp(g, 16).bp != p0.bp);
            CHECK(put(s, M, key(6)) == 2 && put(s, M, key(7)) == 3);
            for (int i = 4; i <= 6; ++i) CHECK(s.text_remove(M, 1, K(key(i)), 16) == 0);
            // move 2 overwrites the first block while the key is a view of it: the key must be taken aside first
            CHECK(s.text_put(M, 1, v, 16) >= 0);
            CHECK(find(s, M, key(1)) >= 0 && find(s, M, key(7)) >= 0 && find(s, M, key(4)) == -1);
            CHECK(tp(g, 16).kn == 2);
            CHECK(letters(g, 16, 0) == key(7) && letters(g, 16, 1) == key(1));
        }
        // 3. a long run of put and remove: memory stays flat (the control never uses the second block)
        {
            std::vector<uint8_t> g(64, 0);
            ListStore s(g.data(), g.size(), {{16, 8, 16, "m", 1}}, std::make_shared<StoreQuota>(), &A);
            uint8_t* M = g.data() + 16;
            auto key = [](int i) { char b[24]; std::snprintf(b, sizeof b, "name%07d", i); return std::string(b); };
            for (int i = 0; i < 20; ++i) put(s, M, key(i));
            uint64_t blocks = 0;
            for (int i = 20; i < 100000; ++i) {
                CHECK(put(s, M, key(i)) >= 0);
                CHECK(s.text_remove(M, 1, K(key(i - 20)), int64_t(key(i - 20).size())) == 0);
                if (i == 1000) blocks = s.block_allocations();
            }
            CHECK(tp(g, 16).kn == 20);
            CHECK(s.block_allocations() == blocks);
            CHECK(s.bytes_held() < 20000);
            for (int i = 99980; i < 100000; ++i) CHECK(find(s, M, key(i)) >= 0);
        }
        // 4. a random run against a model, with keys that share one 64-bit hash and keys that are empty
        {
            std::vector<uint8_t> g(64, 0);
            ListStore s(g.data(), g.size(), {{16, 8, 16, "m", 1}}, std::make_shared<StoreQuota>(), &A);
            uint8_t* M = g.data() + 16;
            auto coll = [&](uint64_t j) {   // 16 bytes, always the same hash
                const uint64_t w1 = j, w2 = unmix(0x1234567ull) ^ mixf(16 ^ w1);
                std::string k(16, 0); std::memcpy(&k[0], &w1, 8); std::memcpy(&k[8], &w2, 8); return k;
            };
            std::vector<std::string> model;
            uint64_t rng = 88172645463325252ull;
            auto next = [&] { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; };
            auto pick = [&]() -> std::string {
                const uint64_t r = next() % 40;
                if (r < 10) return coll(r);
                if (r == 10) return "";
                return std::string(size_t(next() % 30), char('a' + int(r % 5)));
            };
            for (int step = 0; step < 6000; ++step) {
                const std::string k = pick();
                auto it = std::find(model.begin(), model.end(), k);
                const int op = int(next() % 3);
                if (op == 0) {
                    const int64_t at = put(s, M, k);
                    const int64_t want = it == model.end() ? int64_t(model.size()) : int64_t(it - model.begin());
                    if (it == model.end()) model.push_back(k);
                    CHECK(at == want);
                } else if (op == 1) {
                    CHECK(s.text_remove(M, 1, K(k), int64_t(k.size())) == 0);
                    if (it != model.end()) model.erase(it);
                } else {
                    CHECK(find(s, M, k) == (it == model.end() ? -1 : int64_t(it - model.begin())));
                }
            }
            CHECK(tp(g, 16).kn == int64_t(model.size()));
            for (size_t i = 0; i < model.size(); ++i) CHECK(letters(g, 16, int64_t(i)) == model[i]);
        }
        // 5. the work is charged before anything changes: long keys, keys with one hash, a comparison of texts
        {
            std::vector<uint8_t> g(64, 0);
            context_t ctx;
            ctx.budget_remaining = int64_t(1) << 40;
            StoreContextScope scope(&ctx);
            ListStore s(g.data(), g.size(), {{16, 8, 16, "m", 1}}, std::make_shared<StoreQuota>(), &A);
            uint8_t* M = g.data() + 16;
            const std::string lng(255, 'L');
            CHECK(put(s, M, "x") == 0);
            ctx.budget_remaining = 3;
            CHECK(find(s, M, lng) == -1);   // 255 bytes hashed are 15 units
            CHECK(ctx.pending_trap == TrapReason::BudgetExceeded);
            clear_pending_trap(&ctx);
            CHECK(put(s, M, lng) == -1);
            CHECK(ctx.pending_trap == TrapReason::BudgetExceeded);
            clear_pending_trap(&ctx);
            CHECK(tp(g, 16).kn == 1);   // nothing changed
            ctx.budget_remaining = int64_t(1) << 40;
            const std::string ab(40, 'a'), ac = std::string(39, 'a') + "b";
            CHECK(ListStore::text_eq(K(ab), 40, K(ab), 40) == 1 && ListStore::text_eq(K(ab), 40, K(ac), 40) == 0);
            CHECK(ListStore::text_eq(K(ab), 40, K(ab), 39) == 0);
            // the order: the first byte that differs (0 to 255), then the length; min(an, bn) / 16 units
            const std::string hi("a\xC8", 2), lo("a\x64", 2), nul("a\0", 2);
            CHECK(ListStore::text_cmp(K(ab), 40, K(ab), 40) == 0 && ListStore::text_cmp(K(ab), 40, K(ac), 40) == -1 && ListStore::text_cmp(K(ac), 40, K(ab), 40) == 1);
            CHECK(ListStore::text_cmp(K(ab), 39, K(ab), 40) == -1 && ListStore::text_cmp(K(ab), 40, K(ab), 39) == 1 && ListStore::text_cmp(K(ac), 40, K(ab), 1) == 1);
            CHECK(ListStore::text_cmp(K(lo), 2, K(hi), 2) == -1 && ListStore::text_cmp(K(hi), 2, K(lo), 2) == 1 && ListStore::text_cmp(K(hi), 1, K(nul), 2) == -1);
            CHECK(ListStore::text_cmp(nullptr, 0, K(ab), 1) == -1 && ListStore::text_cmp(nullptr, 0, nullptr, 0) == 0);
            const int64_t before_cmp = ctx.budget_remaining;
            CHECK(ListStore::text_cmp(K(ab), 40, K(ab), 33) == 1 && before_cmp - ctx.budget_remaining == 2);
            ctx.budget_remaining = 1;
            CHECK(ListStore::text_eq(K(ab), 40, K(ab), 40) == -1 && ctx.pending_trap == TrapReason::BudgetExceeded);   // 40 / 16 = 2 units
            clear_pending_trap(&ctx);
            ctx.budget_remaining = 1;
            CHECK(ListStore::text_cmp(K(ab), 40, K(ac), 40) == -1 && ctx.pending_trap == TrapReason::BudgetExceeded);
            clear_pending_trap(&ctx);
            // 1000 keys with the same 64-bit hash: every lookup walks the whole chain and compares 16 bytes at each step
            ctx.budget_remaining = int64_t(1) << 40;
            for (int j = 0; j < 1000; ++j) {
                const uint64_t w1 = uint64_t(j) + 1000, w2 = unmix(0x7777ull) ^ mixf(16 ^ w1);
                std::string k(16, 0); std::memcpy(&k[0], &w1, 8); std::memcpy(&k[8], &w2, 8);
                CHECK(put(s, M, k) == j + 1);
            }
            const int64_t used = (int64_t(1) << 40) - ctx.budget_remaining;
            CHECK(used > 500000);
            // the control: a find of a key with that hash and an unknown tail cannot be had for free
            ctx.budget_remaining = 100;
            const uint64_t w1 = 5000, w2 = unmix(0x7777ull) ^ mixf(16 ^ w1);
            std::string k(16, 0); std::memcpy(&k[0], &w1, 8); std::memcpy(&k[8], &w2, 8);
            CHECK(find(s, M, k) == -1 && ctx.pending_trap == TrapReason::BudgetExceeded);
            clear_pending_trap(&ctx);
            // two different keys with the same hash and length are two keys (fault 12 takes them for one)
            ctx.budget_remaining = int64_t(1) << 40;
            const uint64_t v1 = 1000, v2 = unmix(0x7777ull) ^ mixf(16 ^ v1);
            std::string kk(16, 0); std::memcpy(&kk[0], &v1, 8); std::memcpy(&kk[8], &v2, 8);
            const uint64_t u1 = 777777, u2 = unmix(0x7777ull) ^ mixf(16 ^ u1);
            std::string uu(16, 0); std::memcpy(&uu[0], &u1, 8); std::memcpy(&uu[8], &u2, 8);
            CHECK(find(s, M, kk) >= 0 && find(s, M, uu) == -1);
        }
        // 6. the memory limit ends in a refusal and leaves the map whole
        {
            std::vector<uint8_t> g(64, 0);
            auto q = std::make_shared<StoreQuota>();
            q->bytes_limit = 3000;
            ListStore s(g.data(), g.size(), {{16, 8, 16, "m", 1}}, q, &A);
            uint8_t* M = g.data() + 16;
            int ok = 0;
            while (ok < 100000 && put(s, M, "key" + std::to_string(ok)) >= 0) ++ok;
            CHECK(ok > 5 && ok < 100000);
            clr();
            for (int i = 0; i < ok; ++i) CHECK(find(s, M, "key" + std::to_string(i)) == i);
            CHECK(find(s, M, "key" + std::to_string(ok)) == -1);
        }
        // 6b. a put that grows the entries and then cannot make room for the letters leaves the map whole and usable
        {
            std::vector<uint8_t> g(64, 0);
            auto q = std::make_shared<StoreQuota>();
            ListStore probe(g.data(), g.size(), {{16, 8, 16, "m", 1}}, q, &A);
            uint8_t* M = g.data() + 16;
            // 255-byte keys: the 9th put grows the entries (8 to 16) and the letters (2048 to 4096)
            auto key = [](int i) { std::string k(255, 'a'); k[0] = char('A' + i); return k; };
            for (int i = 0; i < 8; ++i) CHECK(put(probe, M, key(i)) == i);
            q->bytes_limit = q->bytes_used.load() + 1000;   // room for the grown entries (512 bytes), not for 4096 bytes of letters
            CHECK(put(probe, M, key(8)) == -1);
            clr();
            CHECK(tp(g, 16).kn == 8);
            for (int i = 0; i < 8; ++i) CHECK(find(probe, M, key(i)) == i);   // the place and the store agree
            CHECK(probe.text_remove(M, 1, K(key(0)), 255) == 0 && find(probe, M, key(1)) == 0);
            CHECK(put(probe, M, key(0)) == -1);   // still no room for 4096 bytes of letters: refused again, nothing is lost
            clr();
            CHECK(tp(g, 16).kn == 7 && find(probe, M, key(1)) == 0 && find(probe, M, key(7)) == 6);
        }
        // 7. hot swap: the letters follow (fault 15 leaves them behind)
        {
            std::vector<uint8_t> g1(64, 0), g2(64, 0);
            ListStore a(g1.data(), g1.size(), {{16, 8, 16, "m", 1}}, std::make_shared<StoreQuota>(), &A);
            for (int i = 0; i < 30; ++i) put(a, g1.data() + 16, "word" + std::to_string(i));
            {
                ListStore b(g2.data(), g2.size(), {{16, 8, 16, "m", 1}, {32, 8, 16, "n", 0}}, std::make_shared<StoreQuota>(), &A);
                CHECK(b.adopt(a, 16, 16));
                for (int i = 0; i < 30; ++i) CHECK(find(b, g2.data() + 16, "word" + std::to_string(i)) == i);
                CHECK(letters(g2, 16, 29) == "word29");
                CHECK(put(b, g2.data() + 16, "more") == 30);
                CHECK(find(a, g1.data() + 16, "word1") == -1);
            }
        }
    }
    // ---- maps with text values (place text bit 2): the value is {start, end} of letters in the place's own block ----
    {
        struct TPair { uint64_t kp; int64_t kn; uint64_t vp; int64_t vn; uint64_t bp; int64_t bn; };
        struct TVal { uint32_t a, e; };
        auto tp = [&](const std::vector<uint8_t>& b, size_t off) { TPair r; std::memcpy(&r, b.data() + off, 48); return r; };
        context_t vctx;
        StoreContextScope vscope(&vctx);
        auto clr = [&] { clear_pending_trap(&vctx); vctx.budget_remaining = INT64_MAX; };
        auto K = [](const std::string& k) { return reinterpret_cast<const uint8_t*>(k.data()); };
        auto val = [&](const std::vector<uint8_t>& b, size_t off, int64_t i) {
            TPair p = tp(b, off);
            TVal v; std::memcpy(&v, reinterpret_cast<const uint8_t*>(p.vp) + i * 8, 8);
            return std::string(reinterpret_cast<const char*>(p.bp) + v.a, v.e - v.a);
        };
        // 1. number keys, text values: set, replace (shorter, longer, empty), remove, clear
        {
            std::vector<uint8_t> g(128, 0);
            ListStore s(g.data(), g.size(), {{16, 8, 8, "lines", 2}, {80, 8, 8, "nums", 0}, {144, 8, 0, "xs"}}, std::make_shared<StoreQuota>(), &A);
            uint8_t* M = g.data() + 16;
            CHECK(s.map_put(M, 1, 7) == 0);
            CHECK(val(g, 16, 0) == "");                               // a new entry holds the empty text
            const std::string a = "hello world", b = "yo", c(300, 'z');
            CHECK(s.text_set_found(M, 1, K(a), int64_t(a.size())) == 0 && val(g, 16, 0) == a);
            const TPair p0 = tp(g, 16);
            const std::string seen(reinterpret_cast<const char*>(p0.bp) + 0, a.size());   // a text read before (a view)
            CHECK(s.text_set(M, 1, 0, K(b), 2) == 0 && val(g, 16, 0) == b);
            CHECK(std::string(reinterpret_cast<const char*>(p0.bp), a.size()) == seen);   // the old letters stayed where they were
            CHECK(s.text_set(M, 1, 0, K(c), int64_t(c.size())) == 0 && val(g, 16, 0) == c);
            CHECK(s.text_set(M, 1, 0, K(a), 0) == 0 && val(g, 16, 0) == "");
            CHECK(s.map_put(M, 1, 8) == 1 && s.text_set_found(M, 1, K(a), int64_t(a.size())) == 0 && val(g, 16, 1) == a && val(g, 16, 0) == "");
            // the same text as a view of the map's own letters
            const TPair p1 = tp(g, 16);
            TVal v1; std::memcpy(&v1, reinterpret_cast<const uint8_t*>(p1.vp) + 8, 8);
            CHECK(s.text_set(M, 1, 0, reinterpret_cast<const uint8_t*>(p1.bp) + v1.a, int64_t(v1.e - v1.a)) == 0 && val(g, 16, 0) == a && val(g, 16, 1) == a);
            // wrong index, wrong place, wrong length
            CHECK(s.text_set(M, 1, 2, K(a), 1) == -1); clr();
            CHECK(s.text_set(M, 1, -1, K(a), 1) == -1); clr();
            CHECK(s.text_set(M, 1, 0, K(a), -1) == -1); clr();
            CHECK(s.text_set(g.data() + 80, 1, 0, K(a), 1) == -1); clr();   // a map of numbers
            CHECK(s.text_set(g.data() + 144, 1, 0, K(a), 1) == -1); clr();  // a list
            CHECK(s.text_set_found(M, 1, K(a), 1) == 0);                    // found is the last put: entry 1
            CHECK(val(g, 16, 1) == "h");
            // remove keeps the others' texts (the entries behind move up)
            CHECK(s.text_set(M, 1, 0, K(b), 2) == 0);
            CHECK(s.map_remove(M, 1, 7) == 0 && tp(g, 16).kn == 1 && val(g, 16, 0) == "h");
            // clear: the letters stay where they lie (they count as free); a text read before still reads
            const int64_t bn_before = tp(g, 16).bn;
            CHECK(s.set_len(M, 1, 0) == 0 && tp(g, 16).bn == bn_before && tp(g, 16).kn == 0);
            CHECK(s.map_put(M, 1, 1) == 0 && val(g, 16, 0) == "" && s.text_set_found(M, 1, K(b), 2) == 0 && val(g, 16, 0) == b);
            // a pair changed by the host
            uint64_t save; std::memcpy(&save, g.data() + 16 + 32, 8);
            const uint64_t other = save + 8;
            std::memcpy(g.data() + 16 + 32, &other, 8);
            CHECK(s.text_set(M, 1, 0, K(a), 1) == -1); clr();
            std::memcpy(g.data() + 16 + 32, &save, 8);
            CHECK(s.text_set(M, 1, 0, K(a), 1) == 0);
        }
        // 2. many replacements: the letters are reused (the block does not grow), every value stays what it was set to, in a text-key map too
        {
            std::vector<uint8_t> g(64, 0);
            ListStore s(g.data(), g.size(), {{16, 8, 16, "m", 3}}, std::make_shared<StoreQuota>(), &A);
            uint8_t* M = g.data() + 16;
            auto key = [](int i) { return "k" + std::to_string(i); };
            auto text = [](int i, int round) { return std::string(size_t(5 + (i * 7 + round * 3) % 40), char('a' + (i + round) % 26)); };
            for (int i = 0; i < 20; ++i) CHECK(s.text_put(M, 1, K(key(i)), int64_t(key(i).size())) == i);
            uint64_t blocks = 0;
            for (int round = 0; round < 200; ++round) {
                for (int i = 0; i < 20; ++i) {
                    const std::string t = text(i, round);
                    CHECK(s.text_find(M, 1, K(key(i)), int64_t(key(i).size())) == i);
                    CHECK(s.text_set_found(M, 1, K(t), int64_t(t.size())) == 0);
                    for (int j = 0; j <= i; ++j) CHECK(val(g, 16, j) == text(j, round));   // the letters may have moved: all follow
                }
                if (round == 20) blocks = s.block_allocations();
            }
            CHECK(s.block_allocations() == blocks);   // 3800 replacements later: no block more
            for (int i = 0; i < 20; ++i) CHECK(val(g, 16, i) == text(i, 199));
            for (int i = 0; i < 20; ++i) CHECK(s.text_find(M, 1, K(key(i)), int64_t(key(i).size())) == i);
            // remove frees the value letters too: removing and putting all keys again does not grow the block
            for (int rep = 0; rep < 100; ++rep) {
                for (int i = 0; i < 20; ++i) CHECK(s.text_remove(M, 1, K(key(i)), int64_t(key(i).size())) == 0);
                for (int i = 0; i < 20; ++i) {
                    CHECK(s.text_put(M, 1, K(key(i)), int64_t(key(i).size())) == i);
                    const std::string t = text(i, rep);
                    CHECK(s.text_set_found(M, 1, K(t), int64_t(t.size())) == 0);
                }
            }
            CHECK(s.block_allocations() == blocks);
            for (int i = 0; i < 20; ++i) CHECK(val(g, 16, i) == text(i, 99));
        }
        // 2b. 100,000 rewrites of ONE entry (and 1,000 of a 5,000-byte text): the free letters are reused, the memory stays where it was
        {
            std::vector<uint8_t> g(64, 0);
            auto q = std::make_shared<StoreQuota>();
            q->bytes_limit = 1 << 20;   // a leak of the free letters would stop at this limit
            ListStore s(g.data(), g.size(), {{16, 8, 8, "m", 2}}, q, &A);
            uint8_t* M = g.data() + 16;
            CHECK(s.map_put(M, 1, 1) == 0);
            uint64_t held = 0;
            for (int i = 0; i < 100000; ++i) {
                const std::string t(size_t(1 + (i * 37) % 90), char('a' + i % 26));
                CHECK(s.text_set(M, 1, 0, K(t), int64_t(t.size())) == 0);
                if (i == 1000) held = s.bytes_held();
                if (i % 9973 == 0) CHECK(val(g, 16, 0) == t);
            }
            CHECK(held > 0 && s.bytes_held() == held);
            const std::string big(5000, 'B');
            for (int i = 0; i < 1000; ++i) CHECK(s.text_set(M, 1, 0, K(big), 5000) == 0);
            CHECK(val(g, 16, 0) == big && s.bytes_held() < (1 << 18));
        }
        // 3. work and memory: the letters are charged, a text over the allowance is refused and leaves the map whole
        {
            std::vector<uint8_t> g(64, 0);
            auto q = std::make_shared<StoreQuota>();
            ListStore s(g.data(), g.size(), {{16, 8, 8, "m", 2}}, q, &A);
            uint8_t* M = g.data() + 16;
            vctx.budget_remaining = int64_t(1) << 40;
            CHECK(s.map_put(M, 1, 1) == 0);
            const std::string big(4096, 'q');
            int64_t before = vctx.budget_remaining;
            CHECK(s.text_set_found(M, 1, K(big), 4096) == 0);
            CHECK(before - vctx.budget_remaining >= 4096 / 16);        // the copy is charged
            vctx.budget_remaining = 100;
            CHECK(s.text_set_found(M, 1, K(big), 4096) == -1 && vctx.pending_trap == TrapReason::BudgetExceeded);
            clr();
            CHECK(val(g, 16, 0) == big);                                // nothing changed
            q->bytes_limit = q->bytes_used.load() + 100;
            const std::string big2(8192, 'r');
            CHECK(s.text_set_found(M, 1, K(big2), 8192) == -1);
            clr();
            CHECK(val(g, 16, 0) == big);                                // the refusal put the old value back
            q->bytes_limit = int64_t(1) << 30;
            CHECK(s.text_set_found(M, 1, K(big2), 8192) == 0 && val(g, 16, 0) == big2);   // with room again it works
            clr();
        }
        // 4. hot swap: the values follow
        {
            std::vector<uint8_t> g1(64, 0), g2(64, 0);
            ListStore a(g1.data(), g1.size(), {{16, 8, 8, "m", 2}}, std::make_shared<StoreQuota>(), &A);
            for (int i = 0; i < 30; ++i) { CHECK(a.map_put(g1.data() + 16, 1, i) == i); const std::string t = "value" + std::to_string(i); CHECK(a.text_set_found(g1.data() + 16, 1, K(t), int64_t(t.size())) == 0); }
            ListStore b(g2.data(), g2.size(), {{16, 8, 8, "m", 2}}, std::make_shared<StoreQuota>(), &A);
            CHECK(b.adopt(a, 16, 16));
            for (int i = 0; i < 30; ++i) CHECK(val(g2, 16, i) == "value" + std::to_string(i));
            const std::string t = "after";
            CHECK(b.text_set(g2.data() + 16, 1, 3, K(t), 5) == 0 && val(g2, 16, 3) == "after" && val(g2, 16, 4) == "value4");
        }
        // 5. a text read before (a view of the map's own letters) as the new value, when the view is one move old and this very set
        //    moves the letters again: the value must be the letters the view showed
        {
            int moved_by_set = 0;
            // One scenario, run twice with the same steps: the first run counts the one-letter fills until the letters move a second
            // time, the second run stops one fill short and sets the view, so that set is the one that moves them.
            auto scenario = [&](int round, int stop_at) -> int {
                std::vector<uint8_t> g(64, 0);
                ListStore s(g.data(), g.size(), {{16, 8, 8, "m", 2}}, std::make_shared<StoreQuota>(), &A);
                uint8_t* M = g.data() + 16;
                for (int i = 0; i < 4; ++i) CHECK(s.map_put(M, 1, i) == i);
                // history first: one long text, then short ones until the letters have moved into the second block, so the block is
                // large, nearly empty, and has its twin (the moves from here on go to and fro between the two)
                {
                    const std::string big(size_t(150 + round * 3), 'h');
                    CHECK(s.text_set(M, 1, 1, K(big), int64_t(big.size())) == 0);
                    const uint64_t b0 = tp(g, 16).bp;
                    for (int k = 0; k < 4000 && tp(g, 16).bp == b0; ++k) CHECK(s.text_set(M, 1, 1, K(big), 1 + round % 3) == 0);
                }
                const std::string want(40, char('A' + round % 26));
                CHECK(s.text_set(M, 1, 0, K(want), 40) == 0);
                const TPair p0 = tp(g, 16);
                TVal v0; std::memcpy(&v0, reinterpret_cast<const uint8_t*>(p0.vp), 8);
                const uint8_t* view = reinterpret_cast<const uint8_t*>(p0.bp) + v0.a;
                const std::string other(40, char('a' + round % 26));   // the entry itself gets another text: the view is all that is left of `want`
                CHECK(s.text_set(M, 1, 0, K(other), 40) == 0);
                uint64_t blk = tp(g, 16).bp;
                if (blk != p0.bp) return 0;   // (that set moved the letters already: not this round's case)
                int moves = 0, fills = 0;
                for (int k = 0; k < 4000 && moves < 2; ++k) {
                    if (moves == 1 && stop_at >= 0 && fills == stop_at) break;
                    const std::string fill(moves == 0 ? size_t(1 + (round * 7 + k * 5) % 23) : size_t(1), char('a' + k % 26));
                    CHECK(s.text_set(M, 1, 1 + k % 2, K(fill), int64_t(fill.size())) == 0);
                    if (moves == 1) ++fills;
                    if (tp(g, 16).bp != blk) { ++moves; blk = tp(g, 16).bp; }
                }
                if (stop_at < 0) { CHECK(moves == 2); return fills; }
                CHECK(moves == 1);
                CHECK(std::string(reinterpret_cast<const char*>(view), 40) == want);   // one move: the view still shows its letters
                CHECK(s.text_set(M, 1, 3, view, 40) == 0);
                if (tp(g, 16).bp != blk) ++moved_by_set;
                CHECK(val(g, 16, 3) == want);
                CHECK(val(g, 16, 0) == other);
                return 0;
            };
            for (int round = 0; round < 120 && !fails; ++round) {
                const int fills = scenario(round, -1);
                if (fills >= 1) scenario(round, fills - 1);
            }
            CHECK(moved_by_set > 50);   // the case this is about took place
        }
        // 6. a random run against a model, with every view ever taken read after every operation: a view shows its letters until the
        //    letters have moved twice or the map was cleared, and after that it is still memory of the store (under guard pages a
        //    freed block kills the test). The memory held stays within a few times the letters alive.
        for (uint32_t text_bits = 2; text_bits <= 3; ++text_bits) {
            std::vector<uint8_t> g(64, 0);
            auto q = std::make_shared<StoreQuota>();
            ListStore s(g.data(), g.size(), {{16, 8, text_bits == 3 ? 16u : 8u, "m", text_bits}}, q, &A);
            uint8_t* M = g.data() + 16;
            uint64_t rs = 88172645463325252ull + text_bits;
            auto rnd = [&](uint64_t n) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return n ? rs % n : rs; };
            struct MV { const uint8_t* p; int64_t n; std::string want; int moves; };
            std::vector<MV> views;
            std::vector<std::pair<int, std::string>> model;   // key number, value
            auto keytext = [](int k) { return "key-" + std::to_string(k); };
            auto find = [&](int k) {
                const std::string kt = keytext(k);
                return text_bits == 3 ? s.text_find(M, 1, K(kt), int64_t(kt.size())) : s.map_find(M, 1, k);
            };
            uint64_t blk = 0, peak_live = 0;
            for (int step = 0; step < 30000 && !fails; ++step) {
                const uint64_t op = rnd(100);
                const int k = int(rnd(12));
                int64_t at = -1;
                for (size_t i = 0; i < model.size(); ++i) if (model[i].first == k) at = int64_t(i);
                CHECK(find(k) == at);
                if (op < 55) {   // put and set: a fresh text, or a view taken before that is still promised
                    std::string t(size_t(rnd(4) == 0 ? rnd(300) : rnd(24)), char('a' + rnd(26)));
                    const uint8_t* src = K(t);
                    if (!views.empty() && rnd(3) == 0) {
                        const MV& v = views[rnd(views.size())];
                        if (v.moves <= 1) { t = v.want; src = v.p; }
                    }
                    const std::string kt = keytext(k);
                    const int64_t i = text_bits == 3 ? s.text_put(M, 1, K(kt), int64_t(kt.size())) : s.map_put(M, 1, k);
                    CHECK(i == (at >= 0 ? at : int64_t(model.size())));
                    if (at < 0) { model.push_back({k, ""}); at = i; }
                    CHECK(s.text_set_found(M, 1, src, int64_t(t.size())) == 0);
                    model[size_t(at)].second = t;
                } else if (op < 70 && at >= 0) {
                    const std::string kt = keytext(k);
                    CHECK((text_bits == 3 ? s.text_remove(M, 1, K(kt), int64_t(kt.size())) : s.map_remove(M, 1, k)) == 0);
                    model.erase(model.begin() + at);
                } else if (op < 72) {
                    CHECK(s.set_len(M, 1, 0) == 0);
                    model.clear();
                    for (auto& v : views) v.moves = 9;
                } else if (op < 90 && at >= 0 && !model[size_t(at)].second.empty()) {   // take a view
                    const TPair p = tp(g, 16);
                    TVal tv; std::memcpy(&tv, reinterpret_cast<const uint8_t*>(p.vp) + at * 8, 8);
                    if (views.size() < 400) views.push_back({reinterpret_cast<const uint8_t*>(p.bp) + tv.a, int64_t(tv.e - tv.a), model[size_t(at)].second, 0});
                }
                const TPair p = tp(g, 16);
                if (p.bp != blk) { if (blk) for (auto& v : views) ++v.moves; blk = p.bp; }
                CHECK(p.kn == int64_t(model.size()) && p.vn == int64_t(model.size()));
                uint64_t live = 0;
                for (size_t i = 0; i < model.size(); ++i) {
                    CHECK(val(g, 16, int64_t(i)) == model[i].second);
                    live += model[i].second.size() + (text_bits == 3 ? keytext(model[i].first).size() : 0);
                }
                peak_live = std::max(peak_live, live);
                for (const MV& v : views) {
                    uint64_t sum = 0;
                    for (int64_t i = 0; i < v.n; ++i) sum += v.p[i];   // every byte is read: a freed block ends the test here
                    (void)sum;
                    if (v.moves <= 1) CHECK(std::string(reinterpret_cast<const char*>(v.p), size_t(v.n)) == v.want);
                }
            }
            CHECK(peak_live > 500);
            CHECK(s.bytes_held() < 16 * peak_live + 4096);   // rewriting does not pile up dead letters
            CHECK(uint64_t(q->bytes_used.load()) >= s.bytes_held());
        }
    }
    // bounds message grammar: singular "(1 element)" vs plural "(N elements)"
    {
        std::vector<uint8_t> bg(64, 0);
        context_t ctx;
        ctx.budget_remaining = int64_t(1) << 40;
        StoreContextScope scope(&ctx);
        ListStore s(bg.data(), bg.size(), {{16, 8, 0, "xs"}}, std::make_shared<StoreQuota>(), &A);
        uint8_t* X = bg.data() + 16;
        CHECK(s.remove_swap(X, 1, 0) == -1 && ctx.pending_detail == "remove_swap: index 0 is outside the list 'xs' (0 elements)");
        clear_pending_trap(&ctx);
        CHECK(s.push(X, 1) == 0);
        CHECK(s.insert(X, 1, 2) == -1 && ctx.pending_detail == "insert: index 2 is outside the list 'xs' (1 element)");
        clear_pending_trap(&ctx);
        CHECK(s.remove(X, 1, 1) == -1 && ctx.pending_detail == "remove: index 1 is outside the list 'xs' (1 element)");
        clear_pending_trap(&ctx);
        CHECK(s.remove_swap(X, 1, 1) == -1 && ctx.pending_detail == "remove_swap: index 1 is outside the list 'xs' (1 element)");
        clear_pending_trap(&ctx);
        CHECK(s.push(X, 1) == 1);
        CHECK(s.insert(X, 1, 3) == -1 && ctx.pending_detail == "insert: index 3 is outside the list 'xs' (2 elements)");
        clear_pending_trap(&ctx);
    }
    spoiling.edges();
    CHECK(spoiling.torn == 0);      // nothing was written past the end of a block
    if (!fails) std::printf("PASS list_store_test%s\n", !guard ? "" : have_guard ? " (guard pages)" : " (no guard pages here: an edge behind every block)");
    return fails ? 1 : 0;
}
