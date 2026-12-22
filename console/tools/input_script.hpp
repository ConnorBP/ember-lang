// One parser for the scripted input of console_run and ember_pocket_native (plan_CONSOLE_STICKS 7).
// An entry is `t:mask` or `t:mask:lx:ly:rx:ry`: mask bits 0..13, each axis -127..127, used as is (post-deadzone).
#pragma once
#include <cerrno>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace ember::console {

struct ScriptFrame {
    int mask = 0;
    int axes[4] = {0, 0, 0, 0};
};

// Strict integer: optional '-', then decimal digits or 0x hex; nothing else.
inline bool script_int(const std::string& s, long* out) {
    if (s.empty()) return false;
    size_t i = (s[0] == '-') ? 1 : 0;
    if (i >= s.size()) return false;
    int base = 10;
    if (s.size() > i + 2 && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) { base = 16; i += 2; }
    for (size_t k = i; k < s.size(); ++k) {
        const char c = s[k];
        const bool ok = (c >= '0' && c <= '9') || (base == 16 && ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')));
        if (!ok) return false;
    }
    if (s.size() - i > 9) return false;
    errno = 0;
    const std::string body = (s[0] == '-' ? "-" : "") + s.substr(i);
    *out = std::strtol(body.c_str(), nullptr, base);
    return errno == 0;
}

// Parses one entry. `tick` must be >= 0.
inline bool parse_input_entry(const std::string& item, int* tick, ScriptFrame* out) {
    std::vector<std::string> f;
    size_t i = 0;
    for (;;) {
        const size_t c = item.find(':', i);
        if (c == std::string::npos) { f.push_back(item.substr(i)); break; }
        f.push_back(item.substr(i, c - i));
        i = c + 1;
    }
    if (f.size() != 2 && f.size() != 6) return false;
    long t = 0, m = 0;
    if (!script_int(f[0], &t) || t < 0 || !script_int(f[1], &m) || m < 0 || m > 0xFFFFF) return false;
    ScriptFrame sf;
    sf.mask = int(m);
    for (size_t k = 2; k < f.size(); ++k) {
        long a = 0;
        if (!script_int(f[k], &a) || a < -127 || a > 127) return false;
        sf.axes[k - 2] = int(a);
    }
    *tick = int(t);
    *out = sf;
    return true;
}

// A comma-separated list of entries into a tick -> frame map ("" and "none" are empty).
inline bool parse_input_list(const std::string& s, std::map<int, ScriptFrame>* out) {
    out->clear();
    if (s.empty() || s == "none") return true;
    size_t i = 0;
    while (i < s.size()) {
        size_t e = s.find(',', i);
        if (e == std::string::npos) e = s.size();
        int t = 0;
        ScriptFrame sf;
        if (!parse_input_entry(s.substr(i, e - i), &t, &sf)) return false;
        (*out)[t] = sf;
        i = e + 1;
    }
    return true;
}

}  // namespace ember::console
