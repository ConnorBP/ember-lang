// SDL-free test of the native fresh-seed policy (console/native/cart_seed.hpp).
#include "cart_seed.hpp"

#include <cstdio>
#include <set>

using namespace ember::pocket;

static int g_fail = 0;
#define CHECK(c, ...)                                                   \
    do {                                                                \
        if (!(c)) {                                                     \
            ++g_fail;                                                   \
            std::printf("FAIL %s:%d: %s  ", __FILE__, __LINE__, #c);    \
            std::printf(__VA_ARGS__);                                   \
            std::printf("\n");                                          \
        }                                                               \
    } while (0)

int main() {
    // The policy table: windowed and nothing asking for repeatability is the only "yes".
    for (int m = 0; m < 16; ++m) {
        const bool headless = m & 1, seed = m & 2, ticks = m & 4, input = m & 8;
        const bool want = m == 0;
        CHECK(wants_fresh_seed(headless, seed, ticks, input) == want,
              "headless=%d seed=%d ticks=%d input=%d", headless, seed, ticks, input);
    }
    // 1,000 seeds: positive, odd, 31 bits, and (nearly) all different.
    std::set<uint32_t> seen;
    for (int i = 0; i < 1000; ++i) {
        const uint32_t s = fresh_seed();
        CHECK(s != 0 && s <= 0x7fffffffu, "range %u", s);
        CHECK((s & 1u) == 1u, "odd %u", s);
        seen.insert(s);
    }
    CHECK(seen.size() >= 995, "distinct seeds: %zu of 1000", seen.size());
    if (g_fail == 0) std::printf("PASS cart_seed_test (%zu distinct of 1000)\n", seen.size());
    return g_fail ? 1 : 0;
}
