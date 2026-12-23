#include "filter_state.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace fp {

namespace {
void put32(std::vector<std::uint8_t>& v, std::uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back(std::uint8_t(x >> (8 * i))); }
void put64(std::vector<std::uint8_t>& v, double d) { std::uint64_t u; std::memcpy(&u, &d, 8); for (int i = 0; i < 8; ++i) v.push_back(std::uint8_t(u >> (8 * i))); }
std::uint32_t get32(const std::uint8_t* p) { return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24; }
double get64(const std::uint8_t* p) { std::uint64_t u = 0; for (int i = 0; i < 8; ++i) u |= std::uint64_t(p[i]) << (8 * i); double d; std::memcpy(&d, &u, 8); return d; }
}

std::vector<std::uint8_t> saveState(const StateData& s) {
    std::vector<std::uint8_t> v;
    v.insert(v.end(), {'C', 'B', 'X', 'S'});
    put32(v, 1);
    v.insert(v.end(), {'P', 'A', 'R', 'M'});
    put32(v, std::uint32_t(4 + 12 * s.values.size()));
    put32(v, std::uint32_t(s.values.size()));
    for (const auto& [id, val] : s.values) { put32(v, id); put64(v, val); }
    auto chunk = [&](const char* tag, const std::vector<std::uint8_t>& body) {
        v.insert(v.end(), tag, tag + 4);
        put32(v, std::uint32_t(body.size()));
        v.insert(v.end(), body.begin(), body.end());
    };
    if (!s.presetName.empty()) chunk("PRST", std::vector<std::uint8_t>(s.presetName.begin(), s.presetName.begin() + std::min<std::size_t>(s.presetName.size(), 200)));
    if (s.haveWindow) chunk("WIN0", {s.page, s.slot, s.bootOff});
    bool anyScript = false;
    for (const auto& sc : s.scripts) anyScript = anyScript || !sc.path.empty() || !sc.source.empty();
    if (anyScript) {
        std::vector<std::uint8_t> b;
        put32(b, std::uint32_t(s.scripts.size()));
        for (const auto& sc : s.scripts) {
            const std::string src = sc.source.substr(0, kMaxScriptBytes);
            put32(b, std::uint32_t(sc.path.size())); b.insert(b.end(), sc.path.begin(), sc.path.end());
            put32(b, std::uint32_t(src.size())); b.insert(b.end(), src.begin(), src.end());
        }
        chunk("SCRP", b);
    }
    v.insert(v.end(), s.unknown.begin(), s.unknown.end());
    return v;
}

bool loadState(const std::uint8_t* d, std::size_t n, StateData& out) {
    out = StateData();
    if (!d || n < 8 || n > kMaxStateBytes || std::memcmp(d, "CBXS", 4) != 0) return false;
    std::size_t p = 8;
    while (p + 8 <= n) {
        const std::uint8_t* tag = d + p;
        const std::size_t len = get32(d + p + 4);
        if (len > n - p - 8) break;                            // a length that runs past the end: stop here
        const std::uint8_t* body = d + p + 8;
        if (std::memcmp(tag, "PARM", 4) == 0) {
            if (len >= 4) {
                const std::size_t count = get32(body);
                if (count <= (len - 4) / 12 && count <= 4096)
                    for (std::size_t i = 0; i < count; ++i) {
                        const double v = get64(body + 4 + 12 * i + 4);
                        out.values.push_back({get32(body + 4 + 12 * i), std::isfinite(v) ? std::fmin(std::fmax(v, 0.0), 1.0) : 0.0});
                    }
            }
        } else if (std::memcmp(tag, "PRST", 4) == 0) {
            out.presetName.assign(reinterpret_cast<const char*>(body), std::min<std::size_t>(len, 200));
            for (auto& ch : out.presetName) if (ch == 0) ch = ' ';
        } else if (std::memcmp(tag, "WIN0", 4) == 0) {
            if (len >= 3) { out.haveWindow = true; out.page = body[0] <= 2 ? body[0] : 1; out.slot = body[1] <= 1 ? body[1] : 0; out.bootOff = body[2] ? 1 : 0; }
        } else if (std::memcmp(tag, "SCRP", 4) == 0) {
            std::size_t q = 0;
            if (len >= 4) {
                const std::size_t count = std::min<std::size_t>(get32(body), 8);
                q = 4;
                for (std::size_t i = 0; i < count; ++i) {
                    StateData::Script sc;
                    if (q + 4 > len) break;
                    const std::size_t pl = get32(body + q); q += 4;
                    if (pl > len - q || pl > 4096) break;
                    sc.path.assign(reinterpret_cast<const char*>(body + q), pl); q += pl;
                    if (q + 4 > len) break;
                    const std::size_t sl = get32(body + q); q += 4;
                    if (sl > len - q || sl > kMaxScriptBytes) break;
                    sc.source.assign(reinterpret_cast<const char*>(body + q), sl); q += sl;
                    out.scripts.push_back(std::move(sc));
                }
            }
        } else {
            out.unknown.insert(out.unknown.end(), d + p, d + p + 8 + len);
        }
        p += 8 + len;
    }
    return true;
}

} // namespace fp
