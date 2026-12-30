// Standalone unit test for GA-COMP-04 speed-only optimization levels (src/opt_levels.hpp).
#include "../src/opt_levels.hpp"

#include <cstdio>
#include <set>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL: %s\n", (msg));                         \
            ++g_fail;                                                          \
        }                                                                      \
    } while (0)

int main() {
    using namespace ember;

    OptLevel lvl = OptLevel::O2;
    CHECK(parse_opt_level("-O0", lvl) && lvl == OptLevel::O0, "parse -O0");
    CHECK(parse_opt_level("O1", lvl) && lvl == OptLevel::O1, "parse O1");
    CHECK(parse_opt_level("2", lvl) && lvl == OptLevel::O2, "parse 2");
    CHECK(!parse_opt_level("-O3", lvl), "reject -O3");
    CHECK(!parse_opt_level("fast", lvl), "reject fast");
    CHECK(!parse_opt_level("", lvl), "reject empty");

    const auto s0 = opt_level_spec(OptLevel::O0);
    const auto s1 = opt_level_spec(OptLevel::O1);
    const auto s2 = opt_level_spec(OptLevel::O2);
    CHECK(!s0.use_regalloc && opt_level_pass_list(OptLevel::O0).empty(), "O0 is empty and no regalloc");
    CHECK(s1.use_regalloc && opt_level_pass_list(OptLevel::O1).size() == 5, "O1 has 5 passes + regalloc");
    CHECK(s2.use_regalloc, "O2 enables regalloc");

    const std::set<std::string> known_passes = {
        "constprop", "dce", "simplifycfg", "cse", "gvn", "licm", "lsr", "forward",
        "copyprop", "instcombine", "dse", "bounds-elim", "sccp", "unroll",
        "spill_elim", "peephole", "branch_folding", "boolbranch", "tailcall",
        "tco", "inline",
    };
    const auto l1 = opt_level_pass_list(OptLevel::O1);
    const auto l2 = opt_level_pass_list(OptLevel::O2);
    std::set<std::string> set2(l2.begin(), l2.end());
    for (const auto& p : l1) {
        CHECK(known_passes.count(p) == 1, "O1 pass registered in ext_opt");
        CHECK(set2.count(p) == 1, "O2 is a superset of O1");
    }
    for (const auto& p : l2) {
        CHECK(known_passes.count(p) == 1, "O2 pass registered in ext_opt");
        CHECK(p != "ssa" && p != "mem2reg", "O2 excludes ssa until GA-COMP-01");
    }

    CHECK(resolve_effective_passes(OptLevel::O2, "dce") == "dce",
          "explicit --passes overrides -O2");
    CHECK(resolve_effective_passes(OptLevel::O1, "") == s1.passes_csv,
          "empty explicit --passes uses -O1");

    if (g_fail != 0) return 1;
    std::printf("opt_levels_test: PASS\n");
    return 0;
}
