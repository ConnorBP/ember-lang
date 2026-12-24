// console_vox_light.cpp - the light of the block world (plan_BLOCK_GAME_FULL 2.6, 6.1 A1; the method is the measured prototype
// of docs/planning/block_spike/TEXTURES_AND_LIGHT.md section 4). An air cell is 0x80 | lamp << 3 | sky: sky light 0..7 falls
// straight down without loss at 7 and loses one a step sideways; lamp light 0..15 comes from blocks whose flags carry a light
// (bits 4..7) and loses one a step. A block stops all light. The light is repaired round each change (a lamp under open sky
// visits about 2,700 cells) and made again from nothing by relight(), which works in slices so a 4 MB world never takes a whole
// tick. Integer arithmetic only: the same light on every platform.
#include "console_vox_internal.hpp"

#include <cstring>
#include <vector>

namespace ember::console::vox {

namespace {

constexpr int kSliceUnits = 100000;

struct Light {
    std::vector<uint32_t> add, rem, lamps;   // x | y << 8 | z << 16 | level << 24
    size_t head = 0;                         // spread(): the next queue entry
    int64_t visited = 0;
    bool fresh = false;
    int phase = 0;                           // relight: 0 columns, 1 seeds, 2 sky spread, 3 lamp seeds, 4 lamp spread
    int64_t cursor = 0;
    int night = -1;
    int16_t dark[128];                       // air cell light bits -> darkness
    uint8_t level[256];                      // darkness -> light plane level
    bool level_built = false;
};
Light L;

inline int64_t idx(int x, int y, int z) { return (int64_t(x) * mut().sz + z) * mut().sy + y; }
// A cross block (a plant) is open to light like air; its cell holds the block, so its light is in xl (console_vox.hpp). slot(i) is the byte the light lives in.
inline bool open_byte(uint8_t v) { return (v & 0x80) || (v != 0 && cross_id(v) && mut().xl_on); }
inline uint8_t& slot(int64_t i) {
    State& S = mut();
    uint8_t& v = S.cells[i];
    return (S.xl_on && !(v & 0x80) && v != 0 && flags_cross(S.blk[v].flags)) ? S.xl[i] : v;
}
inline int get(uint8_t v, int ch) { return !(v & 0x80) ? 0 : (ch ? (v >> 3) & 15 : v & 7); }
inline void put(uint8_t& v, int ch, int l) {
    const uint8_t o = v;
    v = uint8_t(ch ? (v & 0x87) | (l << 3) : (v & 0xF8) | l);
    if (v != o) touch_ptr(&v);   // a GPU host only needs the rows whose bytes changed
}
inline uint32_t pack(int x, int y, int z, int l) { return uint32_t(x) | uint32_t(y) << 8 | uint32_t(z) << 16 | uint32_t(l) << 24; }

template <class F>
inline void around(uint32_t e, F f) {   // f(x, y, z, down)
    const State& S = mut();
    const int x = int(e & 255), y = int((e >> 8) & 255), z = int((e >> 16) & 255);
    if (y > 0) f(x, y - 1, z, true);
    if (y + 1 < S.sy) f(x, y + 1, z, false);
    if (x > 0) f(x - 1, y, z, false);
    if (x + 1 < S.sx) f(x + 1, y, z, false);
    if (z > 0) f(x, y, z - 1, false);
    if (z + 1 < S.sz) f(x, y, z + 1, false);
}

void build_levels() {
    // each 1/64 step multiplies the level by 63/64 (0.9844): 16 of them are one shade step of 0.78
    int64_t v = 100 * 4096;
    for (int i = 0; i < 256; ++i) {
        L.level[i] = uint8_t((v + 2048) >> 12);
        v = (v * 4032) >> 12;
    }
    L.level_built = true;
}

void raise(int ch, int x, int y, int z, int l) {
    uint8_t& v = slot(idx(x, y, z));
    if (!(v & 0x80) || get(v, ch) >= l) return;
    put(v, ch, l);
    L.add.push_back(pack(x, y, z, 0));
}

// Spreads the queued cells until it is empty or `*budget` visits are used. Returns true when empty.
bool spread(int ch, int64_t* budget) {
    State& S = mut();
    while (L.head < L.add.size()) {
        if (budget && *budget <= 0) return false;
        const uint32_t e = L.add[L.head++];
        ++L.visited;
        if (budget) --*budget;
        const int l = get(slot(idx(int(e & 255), int((e >> 8) & 255), int((e >> 16) & 255))), ch);
        if (l <= 1) continue;
        around(e, [&](int x, int y, int z, bool down) { raise(ch, x, y, z, ch == 0 && down && l == 7 ? 7 : l - 1); });
    }
    L.add.clear();
    L.head = 0;
    return true;
}

// the light that came from (or through) this cell at level l goes; what is left around it spreads back
void darken(int ch, int x, int y, int z, int l) {
    State& S = mut();
    L.rem.push_back(pack(x, y, z, l));
    std::vector<uint32_t> lamps;
    for (size_t h = 0; h < L.rem.size(); ++h) {
        const uint32_t e = L.rem[h];
        ++L.visited;
        const int el = int(e >> 24);
        around(e, [&](int nx, int ny, int nz, bool down) {
            uint8_t& v = slot(idx(nx, ny, nz));
            if (!(v & 0x80)) {
                if (ch == 1 && emit_of(v & 127)) lamps.push_back(pack(nx, ny, nz, emit_of(v & 127)));
                return;
            }
            const int nl = get(v, ch);
            if (nl == 0) return;
            if (nl < el || (ch == 0 && down && el == 7 && nl == 7)) {
                put(v, ch, 0);
                L.rem.push_back(pack(nx, ny, nz, nl));
            } else {
                L.add.push_back(pack(nx, ny, nz, 0));
            }
        });
    }
    L.rem.clear();
    for (const uint32_t e : lamps)
        around(e, [&](int nx, int ny, int nz, bool) { raise(1, nx, ny, nz, int(e >> 24) - 1); });
    spread(ch, nullptr);
}

void recover_col(int64_t col) {
    State& S = mut();
    const uint8_t* c = S.cells + col * S.sy;
    int h = S.sy - 1;
    while (h >= 0 && open_byte(c[h])) --h;
    S.cover[col] = uint8_t(h + 1);
}

}  // namespace

void light_free() {
    L = Light();
}

bool light_fresh() { return L.fresh; }

void light_restart() {
    L.fresh = false;
    L.phase = 0;
    L.cursor = 0;
    L.add.clear();
    L.rem.clear();
    L.lamps.clear();
    L.head = 0;
}

void light_new_world() {
    L = Light();
    light_restart();
}

void light_recover(int64_t col) { recover_col(col); }

void light_rebuild_covers() {
    State& S = mut();
    for (int64_t col = 0; col < int64_t(S.sx) * S.sz; ++col) recover_col(col);
}

void light_set_night(int night) {
    if (!L.level_built) build_levels();
    night = night < 0 ? 0 : (night > 15 ? 15 : night);
    if (night == L.night) return;
    L.night = night;
    static const uint8_t kSkyL[8] = {0, 14, 24, 33, 41, 48, 54, 60};
    static const uint8_t kLampL[16] = {0, 4, 8, 12, 17, 22, 27, 32, 37, 42, 47, 51, 55, 58, 60, 60};
    for (int i = 0; i < 128; ++i) {
        const int s = (kSkyL[i & 7] * (15 - night)) / 15, t = kLampL[i >> 3];
        L.dark[i] = int16_t(((60 - (s > t ? s : t)) * kRange) / 60);
    }
}

int dark_of(int cellv) {
    if (L.night < 0) light_set_night(0);
    return L.dark[cellv & 127];
}

uint8_t level_of(int darkness) {
    if (!L.level_built) build_levels();
    return L.level[darkness < 0 ? 0 : (darkness > 255 ? 255 : darkness)];
}

namespace {
// light_change for the cell as an air cell or a block: the plant cases are turned into these (see light_change)
int64_t change_plain(int x, int y, int z, int id) {
    State& S = mut();
    uint8_t& v = S.cells[idx(x, y, z)];
    touch_ptr(&v);
    const uint8_t old = v;
    const bool was_air = (old & 0x80) != 0;
    if (id == 0 ? was_air : old == id) return 0;
    if (!L.fresh) {   // a relight is pending or running: it will see this cell, but must begin again
        v = id == 0 ? 0x80 : uint8_t(id);
        recover_col(int64_t(x) * S.sz + z);
        light_restart();
        return 0;
    }
    L.visited = 0;
    if (!was_air) {   // a block goes: its own light first, then light flows in from around it
        v = 0x80;
        const int oe = emit_of(old);
        if (oe) darken(1, x, y, z, oe);
        if (id == 0) {
            int s = y + 1 >= S.sy ? 7 : 0, t = 0;
            around(pack(x, y, z, 0), [&](int nx, int ny, int nz, bool) {
                const uint8_t n = slot(idx(nx, ny, nz));
                const int ns = get(n, 0), nt = (n & 0x80) ? get(n, 1) : emit_of(n & 127);
                s = (ny > y && ns == 7) ? 7 : (s > ns - 1 ? s : ns - 1);
                t = t > nt - 1 ? t : nt - 1;
            });
            if (s > 0) { raise(0, x, y, z, s); spread(0, nullptr); }
            if (t > get(v, 1)) { raise(1, x, y, z, t); spread(1, nullptr); }
        }
    }
    if (id != 0) {
        const uint8_t was = v;
        v = uint8_t(id);
        if (get(was, 0)) darken(0, x, y, z, get(was, 0));
        if (get(was, 1)) darken(1, x, y, z, get(was, 1));
        const int ne = emit_of(id);
        if (ne) {
            around(pack(x, y, z, 0), [&](int nx, int ny, int nz, bool) { raise(1, nx, ny, nz, ne - 1); });
            spread(1, nullptr);
        }
    }
    recover_col(int64_t(x) * S.sz + z);
    return L.visited;
}
}  // namespace

// A plant (a cross block) is air to the light: when the cell holds one it is first made a plain air cell with its own light (the light does not change), the
// change is made as for an air cell or a block, and when the new block is a plant too, the air byte that is left moves into xl.
int64_t light_change(int x, int y, int z, int id) {
    State& S = mut();
    if (!S.xl_on) return change_plain(x, y, z, id);
    const int64_t i = idx(x, y, z);
    uint8_t& v = S.cells[i];
    if (!(v & 0x80) && v != 0 && flags_cross(S.blk[v].flags)) {   // a plant here: back to air with its light
        v = uint8_t(S.xl[i] | 0x80);
        S.xl[i] = 0;
        touch_ptr(&v);
        touch_ptr(&S.xl[i]);
    }
    const bool plant = id != 0 && cross_id(id);
    const int64_t r = change_plain(x, y, z, plant ? 0 : id);
    if (plant) {
        S.xl[i] = uint8_t(v | 0x80);
        v = uint8_t(id);
        touch_ptr(&v);
        touch_ptr(&S.xl[i]);
    }
    return r;
}

bool lit() { return L.fresh; }

bool relight(int64_t* units) {
    State& S = mut();
    *units = 1;
    if (!S.cells) return true;
    if (L.fresh) return true;
    if (!L.level_built) build_levels();
    int64_t budget = kSliceUnits;
    const int64_t ncol = int64_t(S.sx) * S.sz;
    const int sx = S.sx, sy = S.sy, sz = S.sz;
    if (L.phase == 0) {   // per column: reset the air, note the lamps, fill the sky down to the first block
        while (L.cursor < ncol && budget > 0) {
            const int64_t col = L.cursor++;
            uint8_t* c = S.cells + col * sy;
            uint8_t before[256], xbefore[256];   // sy <= 255: the column as it was, to stamp only the cells that change
            std::memcpy(before, c, size_t(sy));
            uint8_t* xc = S.xl_on ? S.xl + col * sy : nullptr;   // the light of the plants of the column
            if (xc) std::memcpy(xbefore, xc, size_t(sy));
            const int x = int(col / sz), z = int(col % sz);
            int h = sy - 1;
            while (h >= 0 && open_byte(c[h])) {
                if (c[h] & 0x80) c[h] = uint8_t(0x80 | 7); else xc[h] = uint8_t(0x80 | 7);   // a plant lets the sky down too
                --h;
            }
            S.cover[col] = uint8_t(h + 1);
            for (int y = 0; y <= h; ++y) {
                const int v = c[y];
                if (v & 0x80) c[y] = 0x80;
                else if (xc && v != 0 && cross_id(v)) xc[y] = 0x80;
                else if (emit_of(v)) L.lamps.push_back(pack(x, y, z, 0));
            }
            for (int y = 0; y < sy; ++y) {
                if (before[y] != c[y]) touch_idx(col * sy + y);
                if (xc && xbefore[y] != xc[y]) touch_idx(S.xl_off + col * sy + y);
            }
            budget -= 2 + (sy >> 4);
        }
        if (L.cursor < ncol) { *units = kSliceUnits - budget; return false; }
        L.phase = 1;
        L.cursor = 0;
    }
    if (L.phase == 1) {   // sky cells beside a covered cell are the seeds
        while (L.cursor < ncol && budget > 0) {
            const int64_t col = L.cursor++;
            const int x = int(col / sz), z = int(col % sz);
            int h = 0;
            if (x > 0) h = h > S.cover[col - sz] ? h : S.cover[col - sz];
            if (x + 1 < sx) h = h > S.cover[col + sz] ? h : S.cover[col + sz];
            if (z > 0) h = h > S.cover[col - 1] ? h : S.cover[col - 1];
            if (z + 1 < sz) h = h > S.cover[col + 1] ? h : S.cover[col + 1];
            for (int y = S.cover[col]; y < h; ++y) L.add.push_back(pack(x, y, z, 0));
            budget -= 2;
        }
        if (L.cursor < ncol) { *units = kSliceUnits - budget; return false; }
        L.phase = 2;
        L.head = 0;
    }
    if (L.phase == 2) {
        int64_t v0 = L.visited;
        const bool done = spread(0, &budget);
        (void)v0;
        if (!done) { *units = kSliceUnits - budget; return false; }
        L.phase = 3;
        L.cursor = 0;
    }
    if (L.phase == 3) {   // lamp seeds
        while (size_t(L.cursor) < L.lamps.size() && budget > 0) {
            const uint32_t e = L.lamps[size_t(L.cursor++)];
            const int e0 = emit_of(S.cells[idx(int(e & 255), int((e >> 8) & 255), int((e >> 16) & 255))]);
            around(e, [&](int nx, int ny, int nz, bool) { raise(1, nx, ny, nz, e0 - 1); });
            budget -= 6;
        }
        if (size_t(L.cursor) < L.lamps.size()) { *units = kSliceUnits - budget; return false; }
        L.phase = 4;
        L.head = 0;
    }
    if (L.phase == 4) {
        if (!spread(1, &budget)) { *units = kSliceUnits - budget; return false; }
        L.lamps.clear();
        L.fresh = true;
    }
    *units = kSliceUnits - budget;
    return true;
}

int64_t light_at(int64_t x, int64_t y, int64_t z) {
    const State& S = mut();
    if (!S.cells || x < 0 || x >= S.sx || z < 0 || z >= S.sz || y < 0) return -1;
    if (y >= S.sy) return 7 << 4;
    const int v = cell_lb(idx(int(x), int(y), int(z)));
    if (!(v & 0x80)) return 0;
    return ((v >> 3) & 15) | ((v & 7) << 4);
}

int64_t light_hash() {
    const State& S = mut();
    if (!S.cells) return 0;
    uint32_t h = 2166136261u;
    const int64_t n = int64_t(S.sx) * S.sy * S.sz;
    for (int64_t i = 0; i < n; ++i) {
        h ^= S.cells[i]; h *= 16777619u;
        if (S.xl_on && S.cells[i] != 0 && !(S.cells[i] & 0x80) && cross_id(S.cells[i])) { h ^= S.xl[i]; h *= 16777619u; }   // a plant's own light counts
    }
    return int64_t(h & 0x7fffffffu);
}

bool light_check() {
    State& S = mut();
    if (!S.cells) return true;
    int64_t u = 0;
    while (!relight(&u)) {}
    const int64_t h1 = light_hash();
    light_restart();
    while (!relight(&u)) {}
    return light_hash() == h1;
}

}  // namespace ember::console::vox
