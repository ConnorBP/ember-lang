// sema_guard.hpp - a bound on the dearest thing a source can ask of the compiler: the "did you mean" of every unknown name.
// sema looks for the nearest known name with an edit distance against every known one, for each error. 2,000 unknown calls in 160 KB
// took 6 s, one name of 400,000 letters more than 40 s. src/ stays as it is (it is an input of the console's web modules), so
// window/CMakeLists.txt puts this file in front of the language's own sources (-include), and the one function gets a budget here.
// Up to the budget every message is exactly the language's own. Plan section 2.1.
#pragma once
#ifdef __cplusplus
#include "../../src/suggest.hpp"

namespace ember {

// The work all suggestions of one compile may cost. One unknown name costs 256, one for each known name, and letters * letters / 64
// for each of these that is about as long (0.2 to 0.6 s for the whole budget).
constexpr long long kNameWork = 2000000;
constexpr size_t kNameMost = 64;      // a longer name gets no suggestion

// Thrown out of sema() when the budget is spent. sema keeps no state that this leaves behind.
struct TooManyUnknownNames { std::string name; };   // the one at which it stopped

inline long long g_name_work = -1;    // what is left; below 0: no bound (whoever has not made a NameWorkScope)
struct NameWorkScope {                // around every call of sema()
    NameWorkScope() { g_name_work = kNameWork; }
    ~NameWorkScope() { g_name_work = -1; }
    NameWorkScope(const NameWorkScope&) = delete;
    NameWorkScope& operator=(const NameWorkScope&) = delete;
};

inline std::string suggest_nearest_bounded(const std::string& name, const std::vector<std::string>& known) {
    long long cost = 256 + static_cast<long long>(known.size());
    std::vector<std::string> near;    // a name whose length alone is 4 letters away is never the answer (suggest_nearest allows 3)
    if (name.size() <= kNameMost)
        for (const auto& k : known)
            if (k.size() <= name.size() + 3 && name.size() <= k.size() + 3) { near.push_back(k); cost += static_cast<long long>(name.size() * k.size() / 64); }
    if (g_name_work >= 0) {
        if (cost > g_name_work) throw TooManyUnknownNames{name.substr(0, kNameMost)};
        g_name_work -= cost;
    }
    return near.empty() ? std::string() : suggest_nearest(name, near);
}

}  // namespace ember

#define suggest_nearest suggest_nearest_bounded
#endif
