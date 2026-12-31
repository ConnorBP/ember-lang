// contract_check.cpp - what a compiler can say about ember_window.hpp alone: the numbers are unique and in range, the layouts have no holes.
#include "ember_window.hpp"

#include <cstdio>
#include <cstring>
#include <set>
#include <string>

using namespace ember::window;

static int fails = 0;
static void check(bool ok, const char* what) { if (!ok) { ++fails; std::printf("FAIL %s\n", what); } }

int main() {
    std::set<int> numbers; std::set<std::string> names, codes;
    int keys = 0;
#define X(n, name, code) ++keys; numbers.insert(n); names.insert(name); codes.insert(code); check((n) > 0 && (n) < 128, "a key number outside 1..127");
    EW_KEY_LIST(X)
#undef X
    check(int(numbers.size()) == keys && int(names.size()) == keys && int(codes.size()) == keys, "a key number, constant or code stands twice");
    int consts = 0;
#define X(name, value) ++consts; check(names.insert(name).second, "a constant stands twice");
    EW_CONST_LIST(X)
#undef X
    std::set<std::string> natives; int n = 0;
#define X(name, params, ret, phases) ++n; natives.insert(name); check((phases) >= 1 && (phases) <= 7, "phases of " name); \
    check(std::strlen(params) <= 4 && std::strspn(params, "it") == std::strlen(params) && std::strchr("ibv", (ret)[0]) && std::strlen(ret) == 1, "signature of " name); \
    check(std::strchr(params, 't') == nullptr || (params)[0] == 't', "a text must be the first parameter: " name);
    EW_NATIVE_LIST(X)
#undef X
    check(int(natives.size()) == n, "a native stands twice");
    const uint32_t* least = &kLeastLimits.steps; const uint32_t* usual = &kDefaultLimits.steps; const uint32_t* most = &kMostLimits.steps;
    for (int i = 0; i < 6; ++i) check(least[i] <= usual[i] && usual[i] <= most[i], "a default limit outside its range");
    check(kViewMost * 4 <= 32767, "half the widest view does not fit the mouse's 16 bits in 1/8 units");
    std::printf("%s: %d keys, %d constants, %d natives\n", fails ? "FAIL" : "PASS", keys, consts, n);
    return fails ? 1 : 0;
}
