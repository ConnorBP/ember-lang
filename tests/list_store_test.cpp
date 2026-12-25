// list_store_test: the ListStore on its own (no compiler): growth, reuse, shrink, quota, the place check,
// a pair changed by the host, a reset, hot-swap adoption, and the guard-page allocator. Built also with
// EMBER_LIST_STORE_FAULTS in list_store_faults_test (each fault must be seen as a failure here or in list_safety).
#include "list_store.hpp"
#include "context.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace ember;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

struct Pair { uint64_t p; int64_t n; };
static Pair pair_at(const std::vector<uint8_t>& b, size_t off) { Pair r; std::memcpy(&r, b.data() + off, 16); return r; }

int main(int argc, char** argv) {
    if (const char* f = std::getenv("LIST_FAULT")) list_store_set_fault(std::atoi(f));
    const bool guard = argc > 1 && std::strcmp(argv[1], "guard") == 0;
    ListBlockAllocator& A = guard ? list_guard_allocator() : list_default_allocator();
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
    if (!fails) std::printf("PASS list_store_test%s\n", guard ? " (guard pages)" : "");
    return fails ? 1 : 0;
}
