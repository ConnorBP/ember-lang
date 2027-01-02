// "Did you mean": the nearest known name for a mistyped one (GA-DIAG-03 / GA-DIAG-06).
//
// The search has a bound. A name is only measured against names of about its length, and only inside the band the limit leaves (a few cells a
// letter); and all the searches of one compile share one allowance (NameSearch), after which the messages come without a suggestion. 2,000
// unknown calls once took 6 s, one name of 400,000 letters 40 s.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace ember {

inline char suggest_lower(char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; }

// How many edits still make a typo: none for names of 1 to 3 letters, 1 up to 5 letters, 2 up to 8, 3 beyond.
inline size_t suggest_limit(size_t letters) { return letters <= 3 ? 0 : letters <= 5 ? 1 : letters <= 8 ? 2 : 3; }

// Edit distance with adjacent swaps counted as one edit (`tikc` -> `tick`), capitals ignored. Anything above `limit` comes back as limit + 1:
// only the cells that can hold an answer up to `limit` are worked out.
inline size_t suggest_distance(std::string_view a, std::string_view b, size_t limit) {
    while (!a.empty() && !b.empty() && suggest_lower(a.front()) == suggest_lower(b.front())) { a.remove_prefix(1); b.remove_prefix(1); }
    while (!a.empty() && !b.empty() && suggest_lower(a.back()) == suggest_lower(b.back())) { a.remove_suffix(1); b.remove_suffix(1); }
    const size_t n = a.size(), m = b.size(), over = limit + 1;
    if ((n > m ? n - m : m - n) > limit) return over;
    if (n == 0 || m == 0) return n + m;
    if (limit == 0) return over;
    std::vector<size_t> p2(m + 1, over), p1(m + 1, over), cur(m + 1, over);
    for (size_t j = 0; j <= std::min(m, limit); ++j) p1[j] = j;
    size_t low1 = 0;
    for (size_t i = 1; i <= n; ++i) {
        const size_t from = i > limit ? i - limit : 1, to = std::min(m, i + limit);
        cur[from - 1] = from == 1 ? std::min(i, over) : over;
        size_t low = cur[from - 1];
        for (size_t j = from; j <= to; ++j) {
            const char x = suggest_lower(a[i - 1]), y = suggest_lower(b[j - 1]);
            size_t d = p1[j - 1] + (x == y ? 0 : 1);
            d = std::min({d, (j < i + limit ? p1[j] : over) + 1, cur[j - 1] + 1});
            if (i > 1 && j > 1 && x == suggest_lower(b[j - 2]) && suggest_lower(a[i - 2]) == y) d = std::min(d, p2[j - 2] + 1);
            cur[j] = std::min(d, over);
            low = std::min(low, cur[j]);
        }
        if (low > limit && low1 > limit) return over;
        low1 = low;
        p2.swap(p1); p1.swap(cur);
    }
    return p1[m];
}

// The closest candidate to `name`, or "" when nothing is close enough to be a typo (suggest_limit; a difference in capitals only
// always counts). Ties go to the shorter, then the earlier candidate.
inline std::string suggest_nearest(const std::string& name, const std::vector<std::string>& candidates) {
    if (name.empty()) return std::string();
    const size_t limit = suggest_limit(name.size());
    const std::string* best = nullptr;
    size_t best_d = limit;
    for (const auto& c : candidates) {
        if (c == name || c.empty()) continue;
        const size_t d = suggest_distance(name, c, best_d);
        if (d > best_d) continue;
        if (!best || d < best_d || c.size() < best->size()) { best_d = d; best = &c; }
    }
    return best ? *best : std::string();
}

// The searches of one compile.
struct NameSearch {
    static constexpr int64_t kWork = 40000000;   // about 0.1 to 0.2 s in all; one unknown name among 3,000 known ones costs some 20,000 to 150,000
    int64_t left = kWork;
    // One search: start(), then offer() every known name; names of another length are not even copied.
    std::string name;
    std::vector<std::string> near;
    bool start(const std::string& n) {
        near.clear();
        if (left <= 0) return false;
        left -= 64;
        name = n;
        return true;
    }
    void offer(std::string_view k) {
        --left;
        const size_t limit = suggest_limit(name.size()), n = name.size(), m = k.size();
        if ((n > m ? n - m : m - n) > limit || left <= 0) return;
        left -= 8 + int64_t(m) * 2;
        near.emplace_back(k);
    }
};

} // namespace ember
