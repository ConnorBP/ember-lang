// handle_table_test.cpp - HandleTable<T>: generation-tagged handles (GA-SAFE-03).
#include "handle_table.hpp"
#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using ember::HandleTable;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_fail; } } while (0)

static void test_first_handle_is_one() {
    HandleTable<std::string> t;
    CHECK(t.alloc("a") == 1);
    CHECK(t.alloc("b") == 2);
    CHECK(t.live() == 2);
}

static void test_reuse_rejects_stale() {
    HandleTable<std::string> t;
    int64_t h1 = t.alloc("one");
    CHECK(t.free(h1));
    CHECK(!t.free(h1));                       // double free rejected
    int64_t h2 = t.alloc("two");
    CHECK((h2 & 0xFFFFFFFF) == (h1 & 0xFFFFFFFF));  // same index
    CHECK(h2 != h1 && h2 > 0);
    CHECK(!t.with(h1, [](std::string&) {}));  // stale rejected
    CHECK(!t.copy_out(h1));
    CHECK(!t.free(h1));                       // must not free h2's object
    auto v = t.copy_out(h2);
    CHECK(v && *v == "two");
    CHECK(t.live() == 1);
}

static void test_forged() {
    HandleTable<int> t;
    int64_t h = t.alloc(7);
    CHECK(h == 1);
    CHECK(!t.copy_out(0));
    CHECK(!t.copy_out(-1));
    CHECK(!t.copy_out(INT64_MIN));
    CHECK(!t.copy_out(2));                              // index out of range
    CHECK(!t.copy_out((int64_t(5) << 32) | 1));         // right index, wrong gen
    CHECK(!t.copy_out((int64_t(0x7FFFFFFF) << 32) | 1));
    CHECK(!t.copy_out(int64_t(0x123456789ABCDEFll)));
    CHECK(!t.copy_out(int64_t(1) << 32));               // index 0 encoded, gen 1
    CHECK(!t.copy_out(h | (int64_t(1) << 62)));         // high garbage bits
    CHECK(t.copy_out(h).value() == 7);
}

static void test_reset() {
    HandleTable<int> t;
    int64_t a = t.alloc(1), b = t.alloc(2);
    t.reset();
    CHECK(t.live() == 0);
    CHECK(!t.copy_out(a) && !t.copy_out(b));
    int64_t c = t.alloc(3);
    CHECK((c & 0xFFFFFFFF) == 1);
    CHECK(c != a);                    // epoch moved
    CHECK(!t.copy_out(a));            // pre-reset handle never aliases the new one
    CHECK(t.copy_out(c).value() == 3);
    // reset of an untouched table keeps the epoch (first handle stays 1)
    HandleTable<int> u;
    u.reset();
    CHECK(u.alloc(1) == 1);
    // freed-then-reset generations are all invalidated
    HandleTable<int> w;
    int64_t x = w.alloc(1);
    w.free(x);
    int64_t y = w.alloc(2);           // gen 1
    w.reset();
    int64_t z = w.alloc(3);
    CHECK(!w.copy_out(x) && !w.copy_out(y));
    CHECK(w.copy_out(z).value() == 3);
}

static void test_retirement() {
    HandleTable<int> t;
    int64_t h = t.alloc(1);
    // Drive one slot to the generation ceiling.
    size_t cycles = 0;
    int64_t cur = h;
    // 2^31 free/alloc cycles is too slow; the retirement path is exercised via
    // the public constant using a manually advanced handle instead: forge the
    // generation by cycling a dedicated table a bounded number of times and
    // check monotonic growth.
    for (int i = 0; i < 1000; ++i) {
        CHECK(t.free(cur));
        int64_t n = t.alloc(int(i));
        CHECK(n > cur);
        CHECK(!t.copy_out(cur));
        cur = n;
        ++cycles;
    }
    CHECK(cycles == 1000);
    CHECK((cur >> 32) == 1000);
    CHECK(t.slots() == 1);
}

static void test_generation_ceiling() {
    using T = HandleTable<int>;
    T t(T::MAX_GEN - 1);
    int64_t a = t.alloc(1);
    CHECK(a > 0 && (a >> 32) == int64_t(T::MAX_GEN - 1));
    CHECK(t.free(a));
    int64_t b = t.alloc(2);                  // gen MAX_GEN: last use of the slot
    CHECK(b > 0 && (b >> 32) == int64_t(T::MAX_GEN) && b != a);
    CHECK(t.free(b));                        // slot retired
    int64_t c = t.alloc(3);
    CHECK(c > 0 && (c & 0xFFFFFFFF) == 2);   // a NEW index, never the retired one
    CHECK(!t.copy_out(b) && !t.copy_out(a));
    CHECK(t.copy_out(c).value() == 3);
    // reset at the ceiling: the table stops issuing rather than reusing a gen.
    t.reset();
    CHECK(t.alloc(4) == 0);
}

static void test_for_each() {
    HandleTable<int> t;
    int64_t a = t.alloc(10), b = t.alloc(20), c = t.alloc(30);
    t.free(b);
    int sum = 0; size_t n = 0;
    t.for_each([&](int64_t h, int& v) { sum += v; ++n; CHECK(h == a || h == c); });
    CHECK(sum == 40 && n == 2);
    int rsum = 0;
    t.reset_with([&](int& v) { rsum += v; });
    CHECK(rsum == 40 && t.live() == 0);
}

static void test_locked() {
    HandleTable<std::string> t;
    auto L = t.lock();
    int64_t a = L.alloc("x");
    int64_t b = L.alloc("y");
    CHECK(L.get(a) && *L.get(a) == "x" && L.get(b) && *L.get(b) == "y");
    CHECK(L.free(a));
    CHECK(!L.get(a));
}

static void test_shared_ptr_slot() {
    HandleTable<std::shared_ptr<int>> t;
    int64_t h = t.alloc(std::make_shared<int>(5));
    auto sp = t.copy_out(h);
    CHECK(sp && **sp == 5);
    t.free(h);
    CHECK(**sp == 5);   // object outlives the table entry
}

static void test_stress() {
    HandleTable<std::string> t;
    std::atomic<int> bad{0};
    auto worker = [&](int id) {
        std::vector<std::pair<int64_t, std::string>> mine;
        for (int i = 0; i < 20000; ++i) {
            std::string s = "t" + std::to_string(id) + "_" + std::to_string(i);
            int64_t h = t.alloc(std::string(s));
            if (h == 0) { ++bad; continue; }
            mine.emplace_back(h, s);
            if (mine.size() > 16 || (i % 5) == 0) {
                auto [fh, fs] = mine.front();
                auto c = t.copy_out(fh);
                if (!c || *c != fs) ++bad;
                bool seen = false;
                t.with(fh, [&](std::string& v) { seen = (v == fs); });
                if (!seen) ++bad;
                if (!t.free(fh)) ++bad;
                if (t.copy_out(fh)) ++bad;    // stale must be rejected
                mine.erase(mine.begin());
            }
        }
        for (auto& [h, s] : mine) { auto c = t.copy_out(h); if (!c || *c != s) ++bad; t.free(h); }
    };
    std::vector<std::thread> th;
    for (int i = 0; i < 4; ++i) th.emplace_back(worker, i);
    for (auto& x : th) x.join();
    CHECK(bad == 0);
    CHECK(t.live() == 0);
}

int main() {
    test_first_handle_is_one();
    test_reuse_rejects_stale();
    test_forged();
    test_reset();
    test_retirement();
    test_generation_ceiling();
    test_for_each();
    test_locked();
    test_shared_ptr_slot();
    test_stress();
    if (g_fail) { std::printf("handle_table_test: %d failure(s)\n", g_fail); return 1; }
    std::printf("handle_table_test: all passed\n");
    return 0;
}
