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
    int hidden = 0;
#define X(name, rule) ++hidden; check(natives.insert(name).second, "a hidden native stands twice"); check((rule) >= 0 && (rule) <= 2, "rule of " name); \
    check(std::strncmp(name, "__ember_", 8) == 0, "a hidden native without __ember_: " name);
    EW_HIDDEN_NATIVE_LIST(X)
#undef X
#define L(f) check(kLeastLimits.f <= kDefaultLimits.f && kDefaultLimits.f <= kMostLimits.f, "a default limit outside its range: " #f);
    L(steps) L(log_bytes) L(work_step) L(work_entry) L(depth) L(work_draw) L(work_run)
#undef L
    check(kLeastLimits.log_bytes == kLogHead && kLogHead < 256 && EW_L_PARAMS + 4 == kLogHead, "the head of the log");
    check(uint64_t(kLogHead) + uint64_t(kLogParamBytes) * kMaxParams < kDefaultLimits.log_bytes, "a log of the usual size has no room for the most params");
    check(std::strlen(EW_ENGINE_MARK) == 32, "the mark of the engine hash has 32 letters");
    check(kViewMost * 4 <= 32767, "half the widest view does not fit the mouse's 16 bits in 1/8 units");
    std::printf("%s: %d keys, %d constants, %d natives, %d hidden ones\n", fails ? "FAIL" : "PASS", keys, consts, n, hidden);
    return fails ? 1 : 0;
}
