#include "hb_state.hpp"

#include <cmath>
#include <cstring>

namespace hb {

namespace {
void put32(std::vector<std::uint8_t>& v, std::uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back(std::uint8_t(x >> (8 * i))); }
void put64(std::vector<std::uint8_t>& v, double d) { std::uint64_t u; std::memcpy(&u, &d, 8); for (int i = 0; i < 8; ++i) v.push_back(std::uint8_t(u >> (8 * i))); }
std::uint32_t get32(const std::uint8_t* p) { return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24; }
double get64(const std::uint8_t* p) { std::uint64_t u = 0; for (int i = 0; i < 8; ++i) u |= std::uint64_t(p[i]) << (8 * i); double d; std::memcpy(&d, &u, 8); return d; }
void chunk(std::vector<std::uint8_t>& v, const char* tag, const std::vector<std::uint8_t>& body) { v.insert(v.end(), tag, tag + 4); put32(v, std::uint32_t(body.size())); v.insert(v.end(), body.begin(), body.end()); }

int clampv(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }
}

void recipeToInts(const Recipe& r, int* f) {
    const int v[kRecipeInts] = {r.mood, r.key, r.mode, r.bars, r.tps, r.seed, r.rolls[0], r.rolls[1], r.rolls[2], r.rolls[3], r.rolls[4], r.slideRoll,
                                r.drums, r.arp, r.slides, r.vary, r.lw, r.lv, r.glide, int(r.locks), r.edited, 0, 0, 0};
    for (int i = 0; i < kRecipeInts; ++i) f[i] = v[i];
}

void recipeFromInts(const int* f, Recipe& r) {
    r.mood = clampv(f[0], 0, 3); r.key = clampv(f[1], 0, 11); r.mode = clampv(f[2], 0, 7);
    r.bars = (f[3] == 1 || f[3] == 2 || f[3] == 4 || f[3] == 8) ? f[3] : 4;
    r.tps = clampv(f[4], 2, 30); r.seed = clampv(f[5], 0, 999999999);
    for (int i = 0; i < 5; ++i) r.rolls[i] = clampv(f[6 + i], 0, 999);
    r.slideRoll = clampv(f[11], 0, 999999);
    r.drums = f[12] != 0; r.arp = f[13] != 0; r.slides = clampv(f[14], 0, 2); r.vary = f[15] != 0;
    r.lw = clampv(f[16], -1, 3); r.lv = clampv(f[17], -1, 15); r.glide = clampv(f[18], 0, 1000);
    r.locks = unsigned(f[19]) & 0x1Fu; r.edited = f[20] != 0;
}

std::vector<std::uint8_t> saveState(const StateData& s) {
    std::vector<std::uint8_t> v;
    v.insert(v.end(), {'H', 'B', 'X', 'S'});
    put32(v, 1);
    std::vector<std::uint8_t> b;
    put32(b, std::uint32_t(s.values.size()));
    for (const auto& [id, val] : s.values) { put32(b, id); put64(b, val); }
    chunk(v, "PARM", b);
    if (s.haveTune) chunk(v, "TUNE", std::vector<std::uint8_t>(s.tune.begin(), s.tune.end()));
    if (s.haveRecipe) {
        const Recipe& r = s.recipe;
        b.clear();
        int f[kRecipeInts];
        recipeToInts(r, f);
        for (int x : f) put32(b, std::uint32_t(x));
        b.insert(b.end(), r.name, r.name + sizeof r.name);
        chunk(v, "MAKE", b);
    }
    b.clear();
    put32(b, s.page); put32(b, s.selected);
    chunk(v, "VIEW", b);
    v.insert(v.end(), s.unknown.begin(), s.unknown.end());
    return v;
}

bool loadState(const std::uint8_t* d, std::size_t n, StateData& out) {
    out = StateData();
    if (!d || n < 8 || n > kMaxStateBytes || std::memcmp(d, "HBXS", 4) != 0) return false;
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
        } else if (std::memcmp(tag, "TUNE", 4) == 0) {
            if (len <= kMaxTuneText) { out.tune.assign(reinterpret_cast<const char*>(body), len); out.haveTune = true; }
        } else if (std::memcmp(tag, "MAKE", 4) == 0) {
            if (len >= kRecipeInts * 4 + sizeof(Recipe::name)) {
                Recipe r;
                int f[kRecipeInts];
                for (int i = 0; i < kRecipeInts; ++i) f[i] = int(get32(body + 4 * i));
                recipeFromInts(f, r);
                std::memcpy(r.name, body + kRecipeInts * 4, sizeof r.name);
                r.name[sizeof r.name - 1] = 0;
                out.recipe = r; out.haveRecipe = true;
            }
        } else if (std::memcmp(tag, "VIEW", 4) == 0) {
            if (len >= 8) { out.page = get32(body); out.selected = get32(body + 4); }
        } else {
            out.unknown.insert(out.unknown.end(), d + p, d + p + 8 + len);
        }
        p += 8 + len;
    }
    return true;
}

} // namespace hb
