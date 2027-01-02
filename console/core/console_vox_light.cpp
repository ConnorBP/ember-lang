// console_vox_light.cpp - the light of the block world (plan_BLOCK_GAME_FULL 2.6, 6.1 A1; the method is the measured prototype
// of docs/planning/block_spike/TEXTURES_AND_LIGHT.md section 4). An air cell is 0x80 | lamp << 3 | sky: sky light 0..7 falls
// straight down without loss at 7 and loses one a step sideways; lamp light 0..15 comes from blocks whose flags carry a light
// (bits 4..7) and loses one a step. A block stops all light. The light is repaired round each change (a lamp under open sky
// visits about 2,700 cells) and made again from nothing by relight(), which works in slices so a 4 MB world never takes a whole
// tick. Integer arithmetic only: the same light on every platform.
#include "console_vox_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <vector>

namespace ember::console::vox {

int64_t g_light_prof_ns[8];   // tests: light_piece_add by phase (nanoseconds)
namespace {

inline int64_t lnow() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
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
std::vector<uint32_t>* g_remq = &L.rem;
std::vector<uint32_t>* g_addq = &L.add;   // the queue raise() and spread() use: the world's own, or a piece's light job's (which may stop and go on)
size_t* g_headp = &L.head;

inline int64_t idx(int x, int y, int z) { return (int64_t(x) * mut().sz + z) * mut().sy + y; }
// A cross block (a plant) and a shape of boxes are open to light like air; the cell holds the block, so its light is in xl (console_vox.hpp). slot(i) is the byte the light lives in.
// A shape closes the sides its boxes cover (Block::closed: a door the side it stands on, a slab its floor): no light crosses there, in either direction.
inline bool open_byte(uint8_t v) { return (v & 0x80) || (v != 0 && open_id(v) && mut().xl_on); }
inline int closed_byte(uint8_t v) { return (v & 0x80) ? 0 : mut().blk[v].closed; }
// may the light go from a cell that holds `a` over its side `face` (0 -x, 1 +x, 2 -y, 3 +y, 4 -z, 5 +z) into the one that holds `b`?
inline bool crosses(uint8_t a, uint8_t b, int face) { return !((closed_byte(a) >> face) & 1) && !((closed_byte(b) >> (face ^ 1)) & 1); }
inline uint8_t& slot(int64_t i) {
    State& S = mut();
    uint8_t& v = S.cells[i];
    return (S.xl_on && !(v & 0x80) && v != 0 && S.blk[v].open) ? S.xl[i] : v;
}
inline int get(uint8_t v, int ch) { return !(v & 0x80) ? 0 : (ch ? (v >> 3) & 15 : v & 7); }
inline void put(uint8_t& v, int ch, int l) {
    const uint8_t o = v;
    v = uint8_t(ch ? (v & 0x87) | (l << 3) : (v & 0xF8) | l);
    if (v != o) touch_light_ptr(&v);   // a GPU host only needs the rows whose bytes changed
}
inline uint32_t pack(int x, int y, int z, int l) { return uint32_t(x) | uint32_t(y) << 8 | uint32_t(z) << 16 | uint32_t(l) << 24; }

template <class F>
inline void around(uint32_t e, F f) {   // f(x, y, z, down)
    const State& S = mut();
    const int x = int(e & 255), y = int((e >> 8) & 255), z = int((e >> 16) & 255);
    if (S.closed_on) {   // some block closes a side of its cell: ask at every step
        const uint8_t a = S.cells[idx(x, y, z)];
        const int nb = S.endless ? g_win_nbr[win_slot(x, z)] : 0;
        for (int d = 0; d < 6; ++d) {   // the order of the plain way below: down, up, then the sides
            static const int kFace[6] = {2, 3, 0, 1, 4, 5}, kFaceEnd[6] = {2, 3, 1, 0, 5, 4};
            const int face = S.endless ? kFaceEnd[d] : kFace[d], ax = face >> 1, s = (face & 1) ? 1 : -1;
            int nx = x + (ax == 0 ? s : 0), ny = y + (ax == 1 ? s : 0), nz = z + (ax == 2 ? s : 0);
            if (ny < 0 || ny >= S.sy) continue;
            if (S.endless) {
                if (ax == 0 && (x & 15) == (s > 0 ? 15 : 0) && !(nb & (s > 0 ? 1 : 2))) continue;
                if (ax == 2 && (z & 15) == (s > 0 ? 15 : 0) && !(nb & (s > 0 ? 4 : 8))) continue;
                nx &= 255; nz &= 255;
            } else if (nx < 0 || nx >= S.sx || nz < 0 || nz >= S.sz) continue;
            if (crosses(a, S.cells[idx(nx, ny, nz)], face)) f(nx, ny, nz, face == 2);
        }
        return;
    }
    if (y > 0) f(x, y - 1, z, true);
    if (y + 1 < S.sy) f(x, y + 1, z, false);
    if (!S.endless) {
        if (x > 0) f(x - 1, y, z, false);
        if (x + 1 < S.sx) f(x + 1, y, z, false);
        if (z > 0) f(x, y, z - 1, false);
        if (z + 1 < S.sz) f(x, y, z + 1, false);
        return;
    }
    // the endless window: the columns wrap, and light crosses a piece's border only into the piece that is the world's neighbour
    const int nb = g_win_nbr[win_slot(x, z)];
    if ((x & 15) != 15 || (nb & 1)) f((x + 1) & 255, y, z, false);
    if ((x & 15) != 0 || (nb & 2)) f((x - 1) & 255, y, z, false);
    if ((z & 15) != 15 || (nb & 4)) f(x, y, (z + 1) & 255, false);
    if ((z & 15) != 0 || (nb & 8)) f(x, y, (z - 1) & 255, false);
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
    g_addq->push_back(pack(x, y, z, 0));
}

// Spreads the queued cells until it is empty or `*budget` visits are used. Returns true when empty.
bool spread(int ch, int64_t* budget) {
    State& S = mut();
    std::vector<uint32_t>& q = *g_addq;
    size_t& head = *g_headp;
    while (head < q.size()) {
        if (budget && *budget <= 0) return false;
        const uint32_t e = q[head++];
        ++L.visited;
        if (budget) --*budget;
        const int l = get(slot(idx(int(e & 255), int((e >> 8) & 255), int((e >> 16) & 255))), ch);
        if (l <= 1) continue;
        around(e, [&](int x, int y, int z, bool down) { raise(ch, x, y, z, ch == 0 && down && l == 7 ? 7 : l - 1); });
    }
    q.clear();
    head = 0;
    return true;
}

// a cell next to one that lost light el: its light goes when it is lower (it came through that cell), else it is a source that spreads back
// seed: the cell that gave the light is in a piece that has left the window, so nothing refills it and a neighbour that keeps its light need not spread back into it
void darken_look(int ch, int nx, int ny, int nz, int el, bool down, std::vector<uint32_t>& lamps, bool seed = false) {
    uint8_t& v = slot(idx(nx, ny, nz));
    if (!(v & 0x80)) {
        if (ch == 1 && emit_of(v & 127)) lamps.push_back(pack(nx, ny, nz, emit_of(v & 127)));
        return;
    }
    const int nl = get(v, ch);
    if (nl == 0) return;
    if (nl < el || (ch == 0 && down && el == 7 && nl == 7)) {
        put(v, ch, 0);
        g_remq->push_back(pack(nx, ny, nz, nl));
    } else if (!seed) {
        g_addq->push_back(pack(nx, ny, nz, 0));
    }
}

// the removal queue is run: what was taken away is looked at from every side, then what is left spreads back
void darken_run(int ch, std::vector<uint32_t>& lamps) {
    for (size_t h = 0; h < g_remq->size(); ++h) {
        const uint32_t e = (*g_remq)[h];
        ++L.visited;
        const int el = int(e >> 24);
        around(e, [&](int nx, int ny, int nz, bool down) { darken_look(ch, nx, ny, nz, el, down, lamps); });
    }
    g_remq->clear();
    for (const uint32_t e : lamps)
        around(e, [&](int nx, int ny, int nz, bool) { raise(1, nx, ny, nz, int(e >> 24) - 1); });
    spread(ch, nullptr);
}

// the light that came from (or through) this cell at level l goes; what is left around it spreads back
void darken(int ch, int x, int y, int z, int l) {
    std::vector<uint32_t> lamps;
    L.rem.push_back(pack(x, y, z, l));
    darken_run(ch, lamps);
}

// the highest cell of a column the open sky does not fall into: a block, the cell under a slab (its floor is closed), a cell whose own top is closed; -1 for none
int sky_floor(const uint8_t* c, int sy) {
    int h = sy - 1;
    while (h >= 0 && open_byte(c[h]) && !(closed_byte(c[h]) & 8) && !(h + 1 < sy && (closed_byte(c[h + 1]) & 4))) --h;
    return h;
}
void recover_col(int64_t col) {
    State& S = mut();
    const uint8_t* c = S.cells + col * S.sy;
    S.cover[col] = uint8_t(sky_floor(c, S.sy) + 1);
}

// The first step of lighting a column from nothing: every air cell is reset (the ones above the first block get the sky), the cover is made, the
// lamps are noted. Only cells whose byte changes are stamped for a GPU host.
void reset_column(int64_t col, int x, int z, std::vector<uint32_t>& lamps, bool stamp = true) {
    State& S = mut();
    const int sy = S.sy;
    uint8_t* c = S.cells + col * sy;
    uint8_t before[256], xbefore[256];   // sy <= 255: the column as it was, to stamp only the cells that change (not when the caller stamps the whole piece)
    uint8_t* xc = S.xl_on ? S.xl + col * sy : nullptr;   // the light of the plants of the column
    if (stamp) { std::memcpy(before, c, size_t(sy)); if (xc) std::memcpy(xbefore, xc, size_t(sy)); }
    const int h = sky_floor(c, sy);
    for (int y = sy - 1; y > h; --y)
        if (c[y] & 0x80) c[y] = uint8_t(0x80 | 7); else xc[y] = uint8_t(0x80 | 7);   // a plant lets the sky down too
    S.cover[col] = uint8_t(h + 1);
    for (int y = 0; y <= h; ++y) {
        const int v = c[y];
        if (v & 0x80) c[y] = 0x80;
        else if (xc && v != 0 && open_id(v)) xc[y] = 0x80;
        else if (emit_of(v)) lamps.push_back(pack(x, y, z, 0));
    }
    if (stamp)
        for (int y = 0; y < sy; ++y) {
            if (before[y] != c[y]) touch_light_idx(col * sy + y);
            if (xc && xbefore[y] != xc[y]) touch_light_idx(col * sy + y);
        }
}

// the highest cover among the four neighbour columns that are in the window and belong to the same world (endless windows)
int neighbour_cover(int x, int z) {
    const State& S = mut();
    const int nb = g_win_nbr[win_slot(x, z)];
    int h = 0;
    auto up = [&](int nx, int nz) { const int c = S.cover[int64_t(nx) * S.sz + nz]; if (c > h) h = c; };
    if ((x & 15) != 15 || (nb & 1)) up((x + 1) & 255, z);
    if ((x & 15) != 0 || (nb & 2)) up((x - 1) & 255, z);
    if ((z & 15) != 15 || (nb & 4)) up(x, (z + 1) & 255);
    if ((z & 15) != 0 || (nb & 8)) up(x, (z - 1) & 255);
    return h;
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
// A cell whose block closes sides, or will: the cell is first shut wholly (the light that came through it goes), then it holds the new block and takes in what its open sides give.
int64_t change_closed(int x, int y, int z, int id) {
    State& S = mut();
    const int64_t i = idx(x, y, z);
    uint8_t& v = S.cells[i];
    if (v == id) return 0;
    L.visited = 0;
    touch_ptr(&v);
    if (!open_byte(v)) {   // a whole block goes first, as ever
        const int oe = emit_of(v);
        v = 0;
        if (oe) darken(1, x, y, z, oe);
    } else {
        const uint8_t was = slot(i);
        S.xl[i] = 0;
        v = 0;   // no block and no air: shut to the light, gives none
        if (get(was, 0)) darken(0, x, y, z, get(was, 0));
        if (get(was, 1)) darken(1, x, y, z, get(was, 1));
    }
    if (id != 0 && !open_id(id)) {
        v = uint8_t(id);
        const int ne = emit_of(id);
        if (ne) { around(pack(x, y, z, 0), [&](int nx, int ny, int nz, bool) { raise(1, nx, ny, nz, ne - 1); }); spread(1, nullptr); }
    } else {
        if (id == 0) v = 0x80; else { v = uint8_t(id); S.xl[i] = 0x80; }
        int s = y + 1 >= S.sy && !(closed_byte(v) & 8) ? 7 : 0, t = 0;
        around(pack(x, y, z, 0), [&](int nx, int ny, int nz, bool) {
            const int64_t k = idx(nx, ny, nz);
            const uint8_t n = slot(k);
            const int ns = get(n, 0), nt = (n & 0x80) ? get(n, 1) : emit_of(n & 127);
            s = (ny > y && ns == 7) ? 7 : std::max(s, ns - 1);
            t = std::max(t, nt - 1);
        });
        if (s > 0) { raise(0, x, y, z, s); spread(0, nullptr); }
        if (t > 0) { raise(1, x, y, z, t); spread(1, nullptr); }
    }
    touch_ptr(&v);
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
    if (S.closed_on && L.fresh && (closed_byte(v) | S.blk[id].closed) != 0) return change_closed(x, y, z, id);
    if (!(v & 0x80) && v != 0 && S.blk[v].open) {   // a plant here: back to air with its light
        v = uint8_t(S.xl[i] | 0x80);
        S.xl[i] = 0;
        touch_ptr(&v);
        touch_ptr(&S.xl[i]);
    }
    const bool plant = id != 0 && open_id(id);
    const int64_t r = change_plain(x, y, z, plant ? 0 : id);
    if (plant) {
        S.xl[i] = uint8_t(v | 0x80);
        v = uint8_t(id);
        touch_ptr(&v);
        touch_ptr(&S.xl[i]);
    }
    return r;
}

// The light after many cells were written at once (a crater, a wall): the cells hold their new blocks already (air as 0x80, a plant or a shape with xl 0x80), `list` says what the light saw in each before.
// One removal queue for all of them, then one spreading, for each of the two kinds of light: the result is the one of a relight from nothing, and only what the cells reached is looked at.
void light_change_many(const std::vector<ManyCell>& list, int64_t* units) {
    State& S = mut();
    L.visited = 0;
    static std::vector<uint32_t> lamps;
    for (int ch = 0; ch < 2; ++ch) {
        lamps.clear();
        for (const ManyCell& m : list) {
            const int l = (m.old & 0x80) ? get(m.old, ch) : (ch == 1 ? emit_of(m.old) : 0);
            if (l) g_remq->push_back(pack(m.x, m.y, m.z, l));
        }
        // The changed cells first, over all six sides: what a new shape closes was open to the light that goes now (a neighbour that was not lit from here gets its light back by the spreading).
        const size_t seeds = g_remq->size();
        const bool closed = S.closed_on;
        for (size_t h = 0; h < g_remq->size(); ++h) {
            const uint32_t e = (*g_remq)[h];
            ++L.visited;
            const int el = int(e >> 24);
            S.closed_on = closed && h >= seeds;
            around(e, [&](int nx, int ny, int nz, bool down) { darken_look(ch, nx, ny, nz, el, down, lamps); });
        }
        S.closed_on = closed;
        g_remq->clear();
        if (g_vox_knob[7] != 4)   // (4: the control of a test, the lamps found on the way are forgotten)
            for (const uint32_t e : lamps)
                around(e, [&](int nx, int ny, int nz, bool) { raise(1, nx, ny, nz, int(e >> 24) - 1); });
        for (const ManyCell& m : list) {
            const uint8_t now = slot(idx(m.x, m.y, m.z));
            if (now & 0x80) {   // open now: what stands round it shines in
                if (ch == 0 && m.y + 1 >= S.sy && !(closed_byte(S.cells[idx(m.x, m.y, m.z)]) & 8)) raise(0, m.x, m.y, m.z, 7);
                around(pack(m.x, m.y, m.z, 0), [&](int nx, int ny, int nz, bool) {
                    const uint8_t n = slot(idx(nx, ny, nz));
                    if (n & 0x80) { if (get(n, ch) > 1) g_addq->push_back(pack(nx, ny, nz, 0)); }
                    else if (ch == 1 && emit_of(n & 127)) raise(1, m.x, m.y, m.z, emit_of(n & 127) - 1);
                });
            } else if (ch == 1 && emit_of(now & 127)) {
                const int ne = emit_of(now & 127);
                around(pack(m.x, m.y, m.z, 0), [&](int nx, int ny, int nz, bool) { raise(1, nx, ny, nz, ne - 1); });
            }
        }
        spread(ch, nullptr);
    }
    *units += 2 * L.visited;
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
            const int x = int(col / sz), z = int(col % sz);
            budget -= 2 + (sy >> 4);
            if (S.endless && !win_resident_slot(win_slot(x, z))) continue;   // no piece here: the column stays empty air with sky
            reset_column(col, x, z, L.lamps);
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
            if (!S.endless) {
                if (x > 0) h = h > S.cover[col - sz] ? h : S.cover[col - sz];
                if (x + 1 < sx) h = h > S.cover[col + sz] ? h : S.cover[col + sz];
                if (z > 0) h = h > S.cover[col - 1] ? h : S.cover[col - 1];
                if (z + 1 < sz) h = h > S.cover[col + 1] ? h : S.cover[col + 1];
            } else if (win_resident_slot(win_slot(x, z))) {
                h = neighbour_cover(x, z);
            }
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
    if (!S.cells || y < 0) return -1;
    int px = int(x), pz = int(z);
    if (S.endless) {
        if (land_mode() || !win_locate(x, z, &px, &pz)) return -1;
    } else if (x < 0 || x >= S.sx || z < 0 || z >= S.sz) {
        return -1;
    }
    if (y >= S.sy) return 7 << 4;
    const int v = cell_lb(idx(px, int(y), pz));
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
        if (S.xl_on && S.cells[i] != 0 && !(S.cells[i] & 0x80) && open_id(S.cells[i])) { h ^= S.xl[i]; h *= 16777619u; }   // a plant's own light counts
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

// ------------------------------------------------------------------ the endless window
// A piece of 16 x 16 columns comes into the window: its cells are written and nothing else is. Its columns get their sky and lamps, and light
// goes both ways over its borders into the pieces that are the world's neighbours: what the new columns give, and what the old ones already
// had (their light at the border, and their lamp blocks). Light only rises here, so the result does not depend on the order the pieces came in.
void light_mark_fresh() {
    L.fresh = true;
    L.phase = 0;
}

void light_column_cover(int64_t col) { recover_col(col); }

void light_piece_add(int sl, int64_t* units) {
    State& S = mut();
    *units = 1;
    if (!L.fresh) {   // a relight is pending: it lights this piece with the rest
        light_restart();
        return;
    }
    const int px0 = (sl >> 4) * 16, pz0 = (sl & 15) * 16, sz = S.sz, sy = S.sy;
    const int nb = g_win_nbr[sl];
    L.visited = 0;
    std::vector<uint32_t> lamps;
    int64_t lt0 = lnow();
    for (int i = 0; i < 16; ++i)
        for (int k = 0; k < 16; ++k) reset_column(int64_t(px0 + i) * sz + pz0 + k, px0 + i, pz0 + k, lamps, false);   // (the piece is stamped as a whole by the caller)
    int64_t lt1 = lnow(); g_light_prof_ns[0] += lt1 - lt0; lt0 = lt1;
    // the sky: open cells beside a higher cover are the sources, from the new columns into the old and (below) from the old into the new
    for (int i = 0; i < 16; ++i)
        for (int k = 0; k < 16; ++k) {
            const int x = px0 + i, z = pz0 + k;
            const int h = neighbour_cover(x, z);
            for (int y = S.cover[int64_t(x) * sz + z]; y < h; ++y) L.add.push_back(pack(x, y, z, 0));
        }
    struct Side { int d, dx, dz; };
    static const Side kSides[4] = {{0, 1, 0}, {1, -1, 0}, {2, 0, 1}, {3, 0, -1}};   // d: bit of g_win_nbr
    auto border = [&](const Side& sd, int i, int* qx, int* qz, int* nx, int* nz) {   // q a column of the new piece on side sd, n the column across
        *qx = sd.dx > 0 ? px0 + 15 : (sd.dx < 0 ? px0 : px0 + i);
        *qz = sd.dz > 0 ? pz0 + 15 : (sd.dz < 0 ? pz0 : pz0 + i);
        *nx = (*qx + sd.dx) & 255;
        *nz = (*qz + sd.dz) & 255;
    };
    for (const Side& sd : kSides) {
        if (!(nb & (1 << sd.d)) || g_vox_knob[1]) continue;
        for (int i = 0; i < 16; ++i) {
            int qx, qz, nx, nz;
            border(sd, i, &qx, &qz, &nx, &nz);
            for (int y = 0; y < sy; ++y) {
                if (S.closed_on && !crosses(S.cells[idx(nx, y, nz)], S.cells[idx(qx, y, qz)], sd.dx > 0 ? 0 : sd.dx < 0 ? 1 : sd.dz > 0 ? 4 : 5)) continue;
                const uint8_t v = slot(idx(nx, y, nz));
                if ((v & 0x80) && (v & 7) > 1) raise(0, qx, y, qz, (v & 7) - 1);   // what a visit of the old cell would do: the new piece's cell beside it
            }
        }
    }
    lt1 = lnow(); g_light_prof_ns[1] += lt1 - lt0; lt0 = lt1;
    spread(0, nullptr);
    lt1 = lnow(); g_light_prof_ns[2] += lt1 - lt0; lt0 = lt1;
    // the lamps: the new lamp blocks, the old ones along the border, and the old lamp light that comes in
    for (const uint32_t e : lamps) {
        const int e0 = emit_of(S.cells[idx(int(e & 255), int((e >> 8) & 255), int((e >> 16) & 255))]);
        around(e, [&](int nx, int ny, int nz, bool) { raise(1, nx, ny, nz, e0 - 1); });
    }
    for (const Side& sd : kSides) {
        if (!(nb & (1 << sd.d)) || g_vox_knob[1]) continue;
        for (int i = 0; i < 16; ++i) {
            int qx, qz, nx, nz;
            border(sd, i, &qx, &qz, &nx, &nz);
            for (int y = 0; y < sy; ++y) {
                if (S.closed_on && !crosses(S.cells[idx(nx, y, nz)], S.cells[idx(qx, y, qz)], sd.dx > 0 ? 0 : sd.dx < 0 ? 1 : sd.dz > 0 ? 4 : 5)) continue;
                const uint8_t v = slot(idx(nx, y, nz));
                if (v & 0x80) {
                    if (((v >> 3) & 15) > 1) raise(1, qx, y, qz, ((v >> 3) & 15) - 1);
                } else if (emit_of(v & 127) > 1) {   // a lamp block of the old piece: its light goes into the new one
                    const int e0 = emit_of(v & 127);
                    raise(1, qx, y, qz, e0 - 1);
                }
            }
        }
    }
    lt1 = lnow(); g_light_prof_ns[3] += lt1 - lt0; lt0 = lt1;
    spread(1, nullptr);
    g_light_prof_ns[4] += lnow() - lt0;
    *units += L.visited;
    g_light_prof_ns[5] += L.visited;
}

// ---- a piece's light, in slices (land_step): the same work as light_piece_add, its queue of its own, so that it can stop after any number of visits and go on in
// the next tick (the cart's own changes in between use the world's queue and never touch it)
namespace {
struct PieceJob { std::vector<uint32_t> add, lamps; size_t head = 0; int stage = 0; int sl = 0; } PJ;
}
bool light_piece_run(int sl, bool first, int64_t visits, int64_t* used) {
    State& S = mut();
    *used = 1;
    if (!L.fresh) { if (first) light_restart(); return true; }   // a relight is pending: it lights this piece with the rest
    if (first) { PJ = PieceJob(); PJ.sl = sl; }
    std::vector<uint32_t>* saved_q = g_addq; size_t* saved_h = g_headp;
    g_addq = &PJ.add; g_headp = &PJ.head;
    L.visited = 0;
    const int px0 = (sl >> 4) * 16, pz0 = (sl & 15) * 16, sz = S.sz, sy = S.sy;
    const int nb = g_win_nbr[sl];
    struct Side { int d, dx, dz; };
    static const Side kSides[4] = {{0, 1, 0}, {1, -1, 0}, {2, 0, 1}, {3, 0, -1}};
    auto border = [&](const Side& sd, int i, int* qx, int* qz, int* nx, int* nz) {
        *qx = sd.dx > 0 ? px0 + 15 : (sd.dx < 0 ? px0 : px0 + i);
        *qz = sd.dz > 0 ? pz0 + 15 : (sd.dz < 0 ? pz0 : pz0 + i);
        *nx = (*qx + sd.dx) & 255;
        *nz = (*qz + sd.dz) & 255;
    };
    bool done = false;
    int64_t budget = visits;
    for (int guard = 0; guard < 8 && !done; ++guard) {
        if (PJ.stage == 0) {   // the columns, the sky's seeds, and the light that comes in over the borders
            for (int i = 0; i < 16; ++i)
                for (int k = 0; k < 16; ++k) reset_column(int64_t(px0 + i) * sz + pz0 + k, px0 + i, pz0 + k, PJ.lamps, false);
            for (int i = 0; i < 16; ++i)
                for (int k = 0; k < 16; ++k) {
                    const int x = px0 + i, z = pz0 + k;
                    const int h = neighbour_cover(x, z);
                    for (int y = S.cover[int64_t(x) * sz + z]; y < h; ++y) PJ.add.push_back(pack(x, y, z, 0));
                }
            for (const Side& sd : kSides) {
                if (!(nb & (1 << sd.d)) || g_vox_knob[1]) continue;
                for (int i = 0; i < 16; ++i) {
                    int qx, qz, nx, nz;
                    border(sd, i, &qx, &qz, &nx, &nz);
                    for (int y = 0; y < sy; ++y) {
                        if (S.closed_on && !crosses(S.cells[idx(nx, y, nz)], S.cells[idx(qx, y, qz)], sd.dx > 0 ? 0 : sd.dx < 0 ? 1 : sd.dz > 0 ? 4 : 5)) continue;
                        const uint8_t v = slot(idx(nx, y, nz));
                        if ((v & 0x80) && (v & 7) > 1) raise(0, qx, y, qz, (v & 7) - 1);
                    }
                }
            }
            PJ.stage = 1;
        } else if (PJ.stage == 1) {
            if (!spread(0, &budget)) break;
            PJ.stage = 2;
        } else if (PJ.stage == 2) {   // the lamps: the new lamp blocks, the old ones along the border, and the old lamp light that comes in
            for (const uint32_t e : PJ.lamps) {
                const int e0 = emit_of(S.cells[idx(int(e & 255), int((e >> 8) & 255), int((e >> 16) & 255))]);
                around(e, [&](int nx, int ny, int nz, bool) { raise(1, nx, ny, nz, e0 - 1); });
            }
            for (const Side& sd : kSides) {
                if (!(nb & (1 << sd.d)) || g_vox_knob[1]) continue;
                for (int i = 0; i < 16; ++i) {
                    int qx, qz, nx, nz;
                    border(sd, i, &qx, &qz, &nx, &nz);
                    for (int y = 0; y < sy; ++y) {
                        if (S.closed_on && !crosses(S.cells[idx(nx, y, nz)], S.cells[idx(qx, y, qz)], sd.dx > 0 ? 0 : sd.dx < 0 ? 1 : sd.dz > 0 ? 4 : 5)) continue;
                        const uint8_t v = slot(idx(nx, y, nz));
                        if (v & 0x80) {
                            if (((v >> 3) & 15) > 1) raise(1, qx, y, qz, ((v >> 3) & 15) - 1);
                        } else if (emit_of(v & 127) > 1) {
                            const int e0 = emit_of(v & 127);
                            raise(1, qx, y, qz, e0 - 1);
                        }
                    }
                }
            }
            PJ.stage = 3;
        } else {
            if (!spread(1, &budget)) break;
            done = true;
        }
    }
    if (!done && g_vox_knob[7] == 2) { PJ.add.clear(); PJ.head = 0; }   // the control of a test: the slice forgets what it had not spread
    g_addq = saved_q; g_headp = saved_h;
    *used += L.visited;
    if (done) PJ = PieceJob();
    return done;
}

struct LightSeeds {
    std::vector<uint32_t> sky, lamp;   // the cells of the neighbours that touch the leaving piece: x | y << 8 | z << 16 | what the piece gave there << 24
};

LightSeeds* light_piece_seeds(int sl) {
    State& S = mut();
    LightSeeds* sd = new LightSeeds;
    if (!L.fresh) return sd;   // a relight is pending: it redoes everything
    const int px0 = (sl >> 4) * 16, pz0 = (sl & 15) * 16, sy = S.sy;
    const int nb = g_win_nbr[sl];
    for (int d = 0; d < 4; ++d) {
        if (!(nb & (1 << d))) continue;
        const int dx = d == 0 ? 1 : (d == 1 ? -1 : 0), dz = d == 2 ? 1 : (d == 3 ? -1 : 0);
        for (int i = 0; i < 16; ++i) {
            const int qx = dx > 0 ? px0 + 15 : (dx < 0 ? px0 : px0 + i), qz = dz > 0 ? pz0 + 15 : (dz < 0 ? pz0 : pz0 + i);
            const int nx = (qx + dx) & 255, nz = (qz + dz) & 255;
            for (int y = 0; y < sy; ++y) {
                const uint8_t v = slot(idx(qx, y, qz));
                const int es = (v & 0x80) ? (v & 7) : 0, el = (v & 0x80) ? (v >> 3) & 15 : emit_of(v & 127);   // a lamp block gives its own light
                if (es > 1) sd->sky.push_back(pack(nx, y, nz, es));
                if (el > 1) sd->lamp.push_back(pack(nx, y, nz, el));
            }
        }
    }
    return sd;
}

void light_piece_drop(LightSeeds* sd) { delete sd; }

void light_piece_remove(LightSeeds* sd, int64_t* units) {
    *units = 1;
    if (!sd || !L.fresh || g_vox_knob[2]) return;
    L.visited = 0;
    for (int ch = 0; ch < 2; ++ch) {
        const std::vector<uint32_t>& list = ch == 0 ? sd->sky : sd->lamp;
        std::vector<uint32_t> lamps;
        for (const uint32_t e : list)
            darken_look(ch, int(e & 255), int((e >> 8) & 255), int((e >> 16) & 255), int(e >> 24), false, lamps, true);
        darken_run(ch, lamps);
    }
    *units += L.visited;
}

// the removal in slices (land_step): what light_piece_remove does, with queues of its own, stopping after `visits` cells and going on in the next call
namespace {
struct RemJob { std::vector<uint32_t> rem, add, lamps; size_t si = 0, rh = 0, ah = 0; int ch = 0, phase = 0; } RJ;
}
bool light_piece_remove_run(LightSeeds* sd, bool first, int64_t visits, int64_t* used) {
    *used = 1;
    if (first) RJ = RemJob();
    if (!sd || !L.fresh || g_vox_knob[2]) return true;
    std::vector<uint32_t>* sq = g_addq; size_t* sh = g_headp; std::vector<uint32_t>* sr = g_remq;
    g_addq = &RJ.add; g_headp = &RJ.ah; g_remq = &RJ.rem;
    L.visited = 0;
    int64_t budget = visits;
    bool done = false;
    while (!done && budget > 0) {
        if (RJ.ch > 1) { done = true; break; }
        const std::vector<uint32_t>& list = RJ.ch == 0 ? sd->sky : sd->lamp;
        if (RJ.phase == 0) {
            for (; RJ.si < list.size() && budget > 0; ++RJ.si, --budget) {
                const uint32_t e = list[RJ.si];
                darken_look(RJ.ch, int(e & 255), int((e >> 8) & 255), int((e >> 16) & 255), int(e >> 24), false, RJ.lamps, true);
            }
            if (RJ.si >= list.size()) RJ.phase = 1;
        } else if (RJ.phase == 1) {
            while (RJ.rh < RJ.rem.size() && budget > 0) {
                const uint32_t e = RJ.rem[RJ.rh++];
                ++L.visited; --budget;
                const int el = int(e >> 24);
                around(e, [&](int nx, int ny, int nz, bool down) { darken_look(RJ.ch, nx, ny, nz, el, down, RJ.lamps); });
            }
            if (RJ.rh >= RJ.rem.size()) { RJ.rem.clear(); RJ.rh = 0; g_remq->clear(); RJ.phase = 2; }
        } else if (RJ.phase == 2) {
            for (const uint32_t e : RJ.lamps)
                around(e, [&](int nx, int ny, int nz, bool) { raise(1, nx, ny, nz, int(e >> 24) - 1); });
            RJ.lamps.clear();
            RJ.phase = 3;
        } else {
            if (!spread(RJ.ch, &budget)) break;
            RJ.ch++; RJ.phase = 0; RJ.si = 0;
        }
    }
    if (RJ.ch > 1) done = true;
    g_addq = sq; g_headp = sh; g_remq = sr;
    *used += L.visited;
    if (done) RJ = RemJob();
    return done;
}

}  // namespace ember::console::vox
