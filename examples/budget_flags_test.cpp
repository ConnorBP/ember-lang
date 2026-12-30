// Standalone unit test for GA-TOOL-01 CLI budget and max-depth flag helpers.
#include "../src/budget_flags.hpp"

#include <cstdio>
#include <string>

static int g_fail = 0;
#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL: %s\n", (msg));                         \
            ++g_fail;                                                          \
        }                                                                      \
    } while (0)

int main() {
    using namespace ember::budget_flags;

    int64_t v = 0;
    std::string err;
    CHECK(parse_budget_value("500000", v, &err) && v == 500000, "parse positive budget");
    CHECK(parse_budget_value("unlimited", v, &err) && v == kUnlimitedBudget, "parse unlimited budget");
    CHECK(!parse_budget_value("0", v, &err), "reject 0 budget");
    CHECK(!parse_budget_value("-10", v, &err), "reject negative budget");
    CHECK(!parse_budget_value("123abc", v, &err), "reject trailing chars");
    CHECK(!parse_budget_value("", v, &err), "reject empty budget");

    CHECK(parse_max_depth_value("1024", v, &err) && v == 1024, "parse max-depth");
    CHECK(!parse_max_depth_value("0", v, &err), "reject 0 max-depth");
    CHECK(!parse_max_depth_value("2000000", v, &err), "reject excessive max-depth");

    BudgetOptions opts;
    CHECK(apply_flag_tokens("--ffi --budget=250000 --max-depth 2048", opts, &err), "parse flag header tokens");
    CHECK(opts.budget_set && opts.budget == 250000, "budget applied");
    CHECK(opts.max_depth_set && opts.max_depth == 2048, "max-depth applied");

    CHECK(!apply_flag_tokens("--budget bad", opts, &err) && !err.empty(), "bad header budget rejected");
    CHECK(budget_trap_hint(500).find("raise with --budget") != std::string::npos, "budget hint mentions --budget");
    CHECK(budget_trap_hint(kUnlimitedBudget).empty(), "no hint for unlimited budget");
    CHECK(depth_trap_hint(512).find("raise with --max-depth") != std::string::npos, "depth hint mentions --max-depth");

    if (g_fail != 0) return 1;
    std::printf("budget_flags_test: PASS\n");
    return 0;
}
