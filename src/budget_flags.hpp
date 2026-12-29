// Header-only parser for CLI budget and recursion-depth controls (GA-TOOL-01).
// Parses `--budget N|unlimited` and `--max-depth N` (and `// flags:` header directives),
// and formats the standard hint appended to budget/depth trap diagnostics.
#pragma once

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>

namespace ember::budget_flags {

inline constexpr int64_t kUnlimitedBudget = INT64_MAX;
inline constexpr int64_t kDefaultBudget = 100000000;
inline constexpr int64_t kDefaultMaxDepth = 512;

struct BudgetOptions {
    int64_t budget = kDefaultBudget;
    int64_t max_depth = kDefaultMaxDepth;
    bool budget_set = false;
    bool max_depth_set = false;
};

inline bool parse_positive_i64(const char* s, int64_t& out) {
    if (!s || !*s) return false;
    // Reject leading whitespace, signs, or trailing garbage.
    if (s[0] < '0' || s[0] > '9') return false;
    errno = 0;
    char* end = nullptr;
    const unsigned long long v = std::strtoull(s, &end, 10);
    if (errno == ERANGE || end == s || *end != '\0') return false;
    if (v == 0 || v > static_cast<unsigned long long>(INT64_MAX)) return false;
    out = static_cast<int64_t>(v);
    return true;
}

inline bool parse_budget_value(const char* s, int64_t& out, std::string* err = nullptr) {
    if (err) err->clear();
    if (!s || !*s) {
        if (err) *err = "missing value for --budget";
        return false;
    }
    if (std::strcmp(s, "unlimited") == 0) {
        out = kUnlimitedBudget;
        return true;
    }
    if (parse_positive_i64(s, out)) return true;
    if (err) *err = std::string("invalid --budget value '") + s + "' (expected positive integer or 'unlimited')";
    return false;
}

inline bool parse_max_depth_value(const char* s, int64_t& out, std::string* err = nullptr) {
    if (err) err->clear();
    if (!s || !*s) {
        if (err) *err = "missing value for --max-depth";
        return false;
    }
    if (parse_positive_i64(s, out) && out <= 1048576) return true;
    if (err) *err = std::string("invalid --max-depth value '") + s + "' (expected 1..1048576)";
    return false;
}

inline bool apply_flag_tokens(const std::string& flags_line, BudgetOptions& opts, std::string* err = nullptr) {
    if (err) err->clear();
    size_t i = 0;
    const size_t n = flags_line.size();
    auto next_tok = [&]() -> std::string {
        while (i < n && (flags_line[i] == ' ' || flags_line[i] == '\t' || flags_line[i] == '\r')) ++i;
        const size_t start = i;
        while (i < n && flags_line[i] != ' ' && flags_line[i] != '\t' && flags_line[i] != '\r') ++i;
        return flags_line.substr(start, i - start);
    };
    while (i < n) {
        const std::string tok = next_tok();
        if (tok.empty()) break;
        if (tok == "--budget") {
            const std::string val = next_tok();
            int64_t v = 0;
            if (!parse_budget_value(val.c_str(), v, err)) return false;
            opts.budget = v;
            opts.budget_set = true;
        } else if (tok.rfind("--budget=", 0) == 0) {
            int64_t v = 0;
            if (!parse_budget_value(tok.c_str() + 9, v, err)) return false;
            opts.budget = v;
            opts.budget_set = true;
        } else if (tok == "--max-depth") {
            const std::string val = next_tok();
            int64_t v = 0;
            if (!parse_max_depth_value(val.c_str(), v, err)) return false;
            opts.max_depth = v;
            opts.max_depth_set = true;
        } else if (tok.rfind("--max-depth=", 0) == 0) {
            int64_t v = 0;
            if (!parse_max_depth_value(tok.c_str() + 12, v, err)) return false;
            opts.max_depth = v;
            opts.max_depth_set = true;
        }
    }
    return true;
}

inline std::string budget_trap_hint(int64_t budget) {
    if (budget >= kUnlimitedBudget) return "";
    return " (budget exhausted at " + std::to_string(budget) + "; raise with --budget N|unlimited)";
}

inline std::string depth_trap_hint(int64_t max_depth) {
    return " (call depth limit " + std::to_string(max_depth) + "; raise with --max-depth N)";
}

}  // namespace ember::budget_flags
