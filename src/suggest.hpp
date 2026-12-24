// "Did you mean": the nearest known name for a mistyped one (GA-DIAG-03 / GA-DIAG-06).
#pragma once
#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace ember {

// Edit distance with adjacent swaps counted as one edit (`tikc` -> `tick`).
inline size_t suggest_distance(const std::string& a, const std::string& b) {
    const size_t n = a.size(), m = b.size();
    std::vector<size_t> p2(m + 1), p1(m + 1), cur(m + 1);
    for (size_t j = 0; j <= m; ++j) p1[j] = j;
    for (size_t i = 1; i <= n; ++i) {
        cur[0] = i;
        for (size_t j = 1; j <= m; ++j) {
            const size_t sub = p1[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1);
            cur[j] = std::min({p1[j] + 1, cur[j - 1] + 1, sub});
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1])
                cur[j] = std::min(cur[j], p2[j - 2] + 1);
        }
        p2 = p1; p1 = cur;
    }
    return p1[m];
}

// The closest candidate to `name`, or "" when nothing is close enough to be a typo
// (no edit for names of 1 to 3 letters, 1 edit up to 5 letters, 2 up to 8, 3 beyond; a difference
// in capitals only always counts). Ties go to the shorter, then the earlier candidate.
inline std::string suggest_nearest(const std::string& name, const std::vector<std::string>& candidates) {
    if (name.empty()) return std::string();
    std::string lname = name;
    for (auto& c : lname) c = char(std::tolower((unsigned char)c));
    const size_t limit = name.size() <= 3 ? 0 : name.size() <= 5 ? 1 : name.size() <= 8 ? 2 : 3;
    std::string best;
    size_t best_d = limit + 1;
    for (const auto& c : candidates) {
        if (c == name || c.empty()) continue;
        std::string lc = c;
        for (auto& ch : lc) ch = char(std::tolower((unsigned char)ch));
        size_t d = lc == lname ? 0 : suggest_distance(lname, lc);
        if (d < best_d || (d == best_d && !best.empty() && c.size() < best.size())) { best_d = d; best = c; }
    }
    return best_d <= limit ? best : std::string();
}

} // namespace ember
