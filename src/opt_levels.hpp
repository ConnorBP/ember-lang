// Header-only speed-only optimization level definitions (GA-COMP-04).
// Defines -O0, -O1, and -O2 separately from obfuscation profiles (light/balanced/heavy).
// Deliberately excludes `ssa` from -O2 until GA-COMP-01 is closed.
#pragma once

#include <cstring>
#include <string>
#include <vector>

namespace ember {

enum class OptLevel : int {
    O0 = 0,
    O1 = 1,
    O2 = 2,
};

struct OptLevelSpec {
    OptLevel level = OptLevel::O0;
    const char* name = "O0";
    bool use_regalloc = false;
    const char* passes_csv = "";
};

inline OptLevelSpec opt_level_spec(OptLevel lvl) {
    switch (lvl) {
        case OptLevel::O0:
            return {OptLevel::O0, "O0", false, ""};
        case OptLevel::O1:
            return {OptLevel::O1, "O1", true,
                    "constprop,copyprop,instcombine,dce,simplifycfg"};
        case OptLevel::O2:
            return {OptLevel::O2, "O2", true,
                    "constprop,copyprop,instcombine,inline,forward,licm,gvn,sccp,lsr,bounds-elim,tco,dce,simplifycfg"};
    }
    return {OptLevel::O0, "O0", false, ""};
}

inline std::vector<std::string> opt_level_pass_list(OptLevel lvl) {
    std::vector<std::string> out;
    const char* csv = opt_level_spec(lvl).passes_csv;
    if (!csv || !*csv) return out;
    const char* p = csv;
    while (*p) {
        const char* comma = std::strchr(p, ',');
        if (!comma) {
            out.emplace_back(p);
            break;
        }
        out.emplace_back(p, size_t(comma - p));
        p = comma + 1;
    }
    return out;
}

// Parses "0"/"1"/"2", "O0"/"O1"/"O2", or "-O0"/"-O1"/"-O2".
inline bool parse_opt_level(const char* s, OptLevel& out) {
    if (!s || !*s) return false;
    if (std::strcmp(s, "0") == 0 || std::strcmp(s, "O0") == 0 || std::strcmp(s, "-O0") == 0) {
        out = OptLevel::O0;
        return true;
    }
    if (std::strcmp(s, "1") == 0 || std::strcmp(s, "O1") == 0 || std::strcmp(s, "-O1") == 0) {
        out = OptLevel::O1;
        return true;
    }
    if (std::strcmp(s, "2") == 0 || std::strcmp(s, "O2") == 0 || std::strcmp(s, "-O2") == 0) {
        out = OptLevel::O2;
        return true;
    }
    return false;
}

// Resolves effective pass spec: explicit `--passes` always overrides `-O<n>`.
inline std::string resolve_effective_passes(OptLevel lvl, const std::string& explicit_passes) {
    if (!explicit_passes.empty()) return explicit_passes;
    return opt_level_spec(lvl).passes_csv;
}

}  // namespace ember
