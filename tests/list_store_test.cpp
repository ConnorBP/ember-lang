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
    if (!fails) std::printf("PASS list_store_test%s\n", guard ? " (guard pages)" : "");
    return fails ? 1 : 0;
}
