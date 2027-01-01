// console_vox.cpp - the vox_* block renderer (docs/planning/plan_BLOCK_GAME.md section 1). Integer arithmetic only: the
// picture, the depth row and the unit counts are the same on every platform and backend. The natives that call this are
// in console_device.cpp. See console_vox.hpp for the units and the definition of a cell.
//
// Light (plan_BLOCK_GAME_FULL 6.1): an air cell is 0x80 | lamp << 3 | sky; the face a ray hits is lit by the air cell in front of it
// (blended with its three neighbours in the face's plane for soft corners and smooth light), and the pixel's brightness goes to the
// console's light plane (0..100). Colours are never darkened by the renderer. See console_vox_light.cpp.
//
// How a ray works (the model the tests' plain reference follows):
//   * Pixel (px, py) of 160x72 has the direction d = F * 228 + R * u2 + U * v2 in Q14 integers, u2 = 2 px - 159,
//     v2 = 142 - 4 py, with F, R, U the view axes from the sine table.
//   * The ray's parameter t is in units where the point after t is E + d * t / 2^40 (blocks). The crossing of the next
//     cell boundary on an axis comes at t = fraction * 2^40 / |d_axis| (|d_axis| is at least 1).
//   * A crossing's key is t * 4 + (2 for x, 1 for y, 0 for z). The ray visits crossings in order of key, so ties go z, y, x.
//   * The ray stops before the first crossing whose t is past the view limit, or that would leave the world.
//   * The view limit is the euclid distance: t <= (dist * 256 * 2^42 / lenq) >> 16, lenq = 256 * sqrt(228^2 + u2^2 + v2^2).
#include "console_vox.hpp"
#include "console_vox_sun.hpp"
#include "console_vox_internal.hpp"
#include "console_vox_body.hpp"
#include "console_vox_region.hpp"
#include "console_vox_flow.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace ember::console::vox {

State g_vox_state;

// ---- the shapes made of boxes: the one table (console_vox.hpp) ----
namespace {
struct ShapeTable { Shape s[64]; };
constexpr int kPanelThick = 2;   // sixteenths: one texel
constexpr ShapeBox bx(int x0, int y0, int z0, int x1, int y1, int z1) { return ShapeBox{{uint8_t(x0), uint8_t(y0), uint8_t(z0)}, {uint8_t(x1), uint8_t(y1), uint8_t(z1)}}; }
// the part of the box beside side q (0 +z, 1 +x, 2 -z, 3 -x), `deep` sixteenths deep, from y0 to y1
constexpr ShapeBox at_side(int q, int deep, int y0, int y1) {
    return q == 0 ? bx(0, y0, 16 - deep, 16, y1, 16) : q == 1 ? bx(16 - deep, y0, 0, 16, y1, 16) : q == 2 ? bx(0, y0, 0, 16, y1, deep) : bx(0, y0, 0, deep, y1, 16);
}
constexpr bool covers(const Shape& s, int face, int a, int b) {   // the sixteenth (a, b) of the cell's side `face` is behind a box
    const int ax = face >> 1, ua = ax == 0 ? 1 : 0, ub = ax == 2 ? 1 : 2;
    for (int i = 0; i < s.n; ++i) {
        const ShapeBox& k = s.box[i];
        if (((face & 1) ? k.hi[ax] == 16 : k.lo[ax] == 0) && a >= k.lo[ua] && a < k.hi[ua] && b >= k.lo[ub] && b < k.hi[ub]) return true;
    }
    return false;
}
constexpr Shape shape(bool sun, ShapeBox a) { Shape s{}; s.n = 1; s.box[0] = a; s.sun = sun; return s; }
constexpr ShapeTable make_shapes() {
    ShapeTable t{};
    t.s[kShapeSlabLow] = shape(true, bx(0, 0, 0, 16, 8, 16));
    t.s[kShapeSlabHigh] = shape(true, bx(0, 8, 0, 16, 16, 16));
    for (int q = 0; q < 4; ++q) {
        Shape& st = t.s[kShapeStairs + q];
        st = shape(true, bx(0, 0, 0, 16, 8, 16));
        st.n = 2;
        st.box[1] = at_side(q, 8, 8, 16);
        t.s[kShapePanel + q] = shape(true, at_side(q, kPanelThick, 0, 16));
        t.s[kShapeLeaf + q] = shape(false, at_side(q, kPanelThick, 0, 16));
    }
    t.s[kShapePost] = shape(false, bx(5, 0, 5, 11, 16, 11));
    for (Shape& s : t.s)
        for (int f = 0; f < 6; ++f) {
            bool all = s.n != 0;
            for (int a = 0; a < 16; ++a) for (int b = 0; b < 16; ++b) all = all && covers(s, f, a, b);
            if (all) s.closed = uint8_t(s.closed | 1 << f);
        }
    return t;
}
constexpr ShapeTable kTable = make_shapes();
}  // namespace
const Shape (&kShapes)[64] = kTable.s;

namespace {

const int16_t kQuarter[1025] = {
#include "console_vox_sin.inc"
};

State& g = g_vox_state;

constexpr int64_t kBig = int64_t(1) << 40;
constexpr int kElevHigh = 5200, kElevMid = 3600;   // sin of the elevation, Q14: about 18.5 and 12.7 degrees
constexpr int kEdge = 14;                          // outline width in 1/256 block

bool liquid(int id) { return (g.blk[id].flags & kFlagLiquid) != 0; }
inline int64_t clampi(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
// the cell index of a world place in the endless window (sy is 64 there): the column of (x & 255, z & 255), x-major as in any 256 x 64 x 256 world
inline int64_t widx(int64_t x, int64_t y, int64_t z) { return (((x & 255) * 256 + (z & 255)) << 6) + y; }
constexpr int64_t kNoExit = int64_t(1) << 61;   // the endless window has no wall for a ray to stop at

// ---- ray tables (built once, from integers only) ----
// One set per field of view (kFocals), built the first time it is used.
uint32_t g_lenq_t[3][kRays];   // 256 * sqrt(focal^2 + u2^2 + v2^2)
uint32_t g_inv_t[3][kRays];    // 2^42 / lenq
bool g_tables[3] = {false, false, false};
int focal_index(int focal) { return focal == kFocals[1] ? 1 : (focal == kFocals[2] ? 2 : 0); }
void build_tables(int fi) {
    if (g_tables[fi]) return;
    const int64_t focal = kFocals[fi];
    for (int py = 0; py < kViewRows; ++py)
        for (int px = 0; px < kViewW; ++px) {
            const int64_t u2 = 2 * px - 159, v2 = 142 - 4 * py;
            const uint64_t s = uint64_t(focal * focal + u2 * u2 + v2 * v2);
            const uint32_t l = uint32_t(isqrt(s << 16));
            g_lenq_t[fi][py * kViewW + px] = l;
            g_inv_t[fi][py * kViewW + px] = uint32_t((uint64_t(1) << 42) / l);
        }
    g_tables[fi] = true;
}

void free_world() {
    reg_close_world();   // the changes of an endless world that are not saved yet are handed to the host before the window goes
    far_free();
    win_free();
    std::free(g.cells);
    std::free(g.top);
    std::free(g.cover);
    std::free(g.xl);
    g.cells = g.top = g.cover = g.xl = nullptr;
    g.xl_off = 0;
    light_free();
    pack_reset();
    g.sx = g.sy = g.sz = 0;
}

// Highest non-liquid block at or below `from` in column `col`, as y + 1 (0 for none). Counts the cells it reads.
int rescan(int64_t col, int from, int64_t* scanned) {
    const uint8_t* c = g.cells + col * g.sy;
    for (int y = from; y >= 0; --y) {
        ++*scanned;
        const int m = c[y];
        if (!is_air(m) && !liquid(m)) return y + 1;
    }
    return 0;
}

void rescan_all(int64_t* scanned) {
    if (!g.cells) return;
    for (int64_t col = 0; col < int64_t(g.sx) * g.sz; ++col) g.top[col] = uint8_t(rescan(col, g.sy - 1, scanned));
}

constexpr int kMany = 2;   // fill_region: write raw and note what was there, the caller repairs the light of all of it at once (light_change_many)
std::vector<ManyCell> g_many;
bool g_many_on = true;
bool many_ok(int64_t volume) { return g_many_on && volume <= 32768 && lit(); }

// Fills the region, keeping the column heights and the covers. `inside(x, y, z)` is the shape test (always true for a box).
// A small region goes cell by cell through write_cell (the light is repaired); a big one is written raw and the world is lit again.
template <class Inside>
int64_t fill_region(int x0, int x1, int y0, int y1, int z0, int z1, int id, int over, Inside inside, int64_t* units, int small_mode = -1) {
    int64_t changed = 0, visited = 0, columns = 0, scanned = 0;
    const bool solid_new = id != 0 && !liquid(id);
    const int64_t volume = int64_t(x1 - x0 + 1) * (y1 - y0 + 1) * (z1 - z0 + 1);
    if (small_mode < 0 && volume > 64 && many_ok(volume)) {   // more than a few cells: written raw, then one repair for all of them
        g_many.clear();
        const int64_t n = fill_region(x0, x1, y0, y1, z0, z1, id, over, inside, units, kMany);
        if (n > 0) light_change_many(g_many, units);
        return n;
    }
    const bool small = small_mode >= 0 ? small_mode == 1 : volume <= 64;   // an endless box over several pieces decides once for all of them
    int64_t extra = 0;
    for (int x = x0; x <= x1; ++x)
        for (int z = z0; z <= z1; ++z) {
            const int64_t col = int64_t(x) * g.sz + z;
            uint8_t* c = g.cells + col * g.sy;
            int hi_changed = -1;
            for (int y = y0; y <= y1; ++y) {
                if (!inside(x, y, z)) continue;
                ++visited;
                const int cur = c[y];
                if (over >= 0 && (over == 0 ? !is_air(cur) : cur != over)) continue;
                if (id == 0 ? is_air(cur) : cur == id) continue;
                if (small) {
                    int64_t u = 0;
                    write_cell_phys(x, y, z, id, &u);
                    extra += u;
                } else {
                    if (small_mode == kMany) {   // (the light of a plant's or a shape's cell lies in xl)
                        const int64_t i = col * g.sy + y;
                        const bool was = g.xl_on && !(cur & 0x80) && cur != 0 && g.blk[cur].open, will = id != 0 && g.blk[id].open;
                        g_many.push_back(ManyCell{uint8_t(x), uint8_t(y), uint8_t(z), was ? uint8_t(g.xl[i] | 0x80) : uint8_t(cur)});
                        if (g.xl_on && (was || will)) { g.xl[i] = will ? 0x80 : 0; touch_ptr(&g.xl[i]); }
                    }
                    c[y] = id == 0 ? uint8_t(0x80) : uint8_t(id);
                    touch_ptr(&c[y]);
                    note_change(x, y, z);
                    hi_changed = y;
                }
                ++changed;
            }
            ++columns;
            if (hi_changed < 0) continue;
            const int h = g.top[col];
            if (solid_new) {
                if (hi_changed + 1 > h) g.top[col] = uint8_t(hi_changed + 1);
            } else if (h - 1 >= y0 && h - 1 <= y1) {
                g.top[col] = uint8_t(rescan(col, h - 1 < y1 ? h - 1 : y1, &scanned));
            }
            light_recover(col);
        }
    if (changed > 0 && !small && small_mode != kMany) light_restart();
    if (changed > 0 && !small && flow_on()) extra += flow_box(x0, y0, z0, x1, y1, z1);   // (the running's share of the price)
    *units = 1 + columns + (visited >> 4) + (scanned >> 3) + extra;
    return changed;
}

}  // namespace

void set_many(bool on) { g_many_on = on; }
int rescan_col(int64_t col, int from, int64_t* scanned) { return rescan(col, from, scanned); }

int64_t wide_place(int64_t x, int64_t y, int64_t z) {
    const uint64_t ux = uint64_t(clampi(x, kWideMin, kWideMax)) & 0xFFFFFFFull, uz = uint64_t(clampi(z, kWideMin, kWideMax)) & 0xFFFFFFFull;
    const uint64_t uy = uint64_t(clampi(y, 0, 126));
    return int64_t(ux | (uy << 28) | (uz << 35) | (uint64_t(1) << 63));
}
bool wide_decode(int64_t v, int64_t* x, int64_t* y, int64_t* z) {
    if (v >= 0 || v == -1) return false;
    const uint64_t u = uint64_t(v);
    const int64_t y7 = int64_t((u >> 28) & 127);
    if (y7 > 126) return false;
    const int64_t bx = int64_t(u & 0xFFFFFFFull), bz = int64_t((u >> 35) & 0xFFFFFFFull);
    *x = (bx ^ (int64_t(1) << 27)) - (int64_t(1) << 27);   // sign-extend 28 bits without shifting a negative value
    *z = (bz ^ (int64_t(1) << 27)) - (int64_t(1) << 27);
    *y = y7;
    return true;
}

void rebuild_columns(int64_t* units) {
    int64_t scanned = 0;
    rescan_all(&scanned);
    light_rebuild_covers();
    *units += (scanned >> 3) + (int64_t(g.sx) * g.sz >> 3);
}

// ------------------------------------------------------------------ helpers
int64_t fl_shr(int64_t v, int n) {
    constexpr uint64_t kBias = uint64_t(1) << 62;
    return int64_t((uint64_t(v) + kBias) >> n) - int64_t(kBias >> n);
}

int64_t isqrt(uint64_t n) {
    uint64_t res = 0, bit = uint64_t(1) << 62;
    while (bit > n) bit >>= 2;
    while (bit != 0) {
        if (n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return int64_t(res);
}

int16_t sinq(int64_t a) {
    const int64_t q = (a >> 10) & 3, r = a & 1023;
    switch (q) {
        case 0: return kQuarter[r];
        case 1: return kQuarter[1024 - r];
        case 2: return int16_t(-kQuarter[r]);
        default: return int16_t(-kQuarter[1024 - r]);
    }
}
int16_t cosq(int64_t a) { return sinq(a + 1024); }

// The shade of a colour one step darker, along its own ramp: the greys 7 to 0, the fires 14 to 8 to 0, TIDE to STEEL.
const uint8_t kShade[5][16] = {
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
    {0, 0, 1, 2, 3, 4, 5, 6, 0, 8, 9, 10, 11, 12, 13, 4},
    {0, 0, 0, 1, 2, 3, 4, 5, 0, 0, 8, 9, 10, 11, 12, 3},
    {0, 0, 0, 0, 1, 2, 3, 4, 0, 0, 0, 8, 9, 10, 11, 2},
    {0, 0, 0, 0, 0, 1, 2, 3, 0, 0, 0, 0, 8, 9, 10, 1},
};
// The icon shade table of the current palette (set_base_palette): the console's ramp until a cart sets its own colours.
static uint8_t g_icon_shade[16] = {0, 0, 1, 2, 3, 4, 5, 6, 0, 8, 9, 10, 11, 12, 13, 4};
void set_base_palette(const uint8_t* rgb, const uint8_t* glow) {
    if (!rgb) { std::memcpy(g_icon_shade, kShade[1], 16); return; }
    auto luma = [&](int i) { return 3 * rgb[i * 3] + 6 * rgb[i * 3 + 1] + rgb[i * 3 + 2]; };   // /10
    for (int c = 0; c < 16; ++c) {
        int best = c, bd = 1 << 30;
        const int tr = rgb[c * 3] * 159 >> 8, tg = rgb[c * 3 + 1] * 159 >> 8, tb = rgb[c * 3 + 2] * 159 >> 8;
        for (int j = 0; j < 16; ++j) {
            if (j == c || luma(j) >= luma(c)) continue;
            if (glow && glow[j] && !glow[c]) continue;
            const int dr = rgb[j * 3] - tr, dg = rgb[j * 3 + 1] - tg, db = rgb[j * 3 + 2] - tb;
            const int d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
            if (d < bd) { bd = d; best = j; }
        }
        g_icon_shade[c] = uint8_t(best);
    }
}
int icon_shade(int c) { return g_icon_shade[c & 15]; }
// A fixed order of the 64 texels for the cracks: a stage s breaks the texels with rank < 4 * s.
const uint8_t kCrackRank[64] = {
    34, 9, 57, 20, 1, 44, 28, 62, 15, 50, 3, 38, 23, 59, 11, 47,
    30, 6, 53, 18, 41, 26, 63, 13, 36, 0, 48, 21, 55, 8, 32, 17,
    60, 25, 4, 43, 14, 52, 29, 37, 10, 46, 22, 58, 2, 40, 19, 51,
    27, 35, 12, 61, 5, 45, 31, 16, 54, 24, 7, 39, 49, 33, 56, 42,
};
const uint8_t kBayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

// ------------------------------------------------------------------ state
const State& state() { return g; }
uint8_t* mut_cells_for_test() { touch_all(); return g.cells; }

void reset() {
    body_reset();
    free_world();
    reg_attach(false);
    reg_cold_start();
    path_reset();
    flow_reset();
    g = State();
    unwant_skin();
    for (int t = 0; t < kTextures; ++t) g.texmain[t] = 6;
    touch_all();
    look_changed();
}
void begin_tick() { g.drawn = false; g.shaded = false; }
bool has_world() { return g.cells != nullptr; }
bool take_misuse(Misuse m) {
    if (g.misused[m]) return false;
    g.misused[m] = true;
    return true;
}

int64_t world_hash() {
    if (!g.cells) return 0;
    uint32_t h = 2166136261u;
    auto mix = [&](uint8_t b) { h ^= b; h *= 16777619u; };
    mix(uint8_t(g.sx - 1));
    mix(uint8_t(g.sy));
    mix(uint8_t(g.sz - 1));
    const int64_t n = int64_t(g.sx) * g.sy * g.sz;
    for (int64_t i = 0; i < n; ++i) mix(is_air(g.cells[i]) ? uint8_t(0) : g.cells[i]);
    return int64_t(h & 0x7fffffffu);
}

// ------------------------------------------------------------------ world
int64_t new_world(int64_t sx, int64_t sy, int64_t sz, int64_t* units, bool same) {
    *units = 1;
    if (land_mode()) return 0;   // a land rule makes land; it does not make worlds
    if (sx < 16 || sx > 256 || sz < 16 || sz > 256 || sy < 16 || sy > 64 || sx * sy * sz > kMaxCells) return 0;
    const int64_t n = sx * sy * sz;
    const size_t padded = (size_t(n) + 2047) & ~size_t(2047);   // whole rows of 2,048 for a GPU host (console_vox_gpu.cpp)
    uint8_t* cells = static_cast<uint8_t*>(std::malloc(2 * padded));   // the cells, then the light plane for a GPU host (whole rows)
    uint8_t* top = static_cast<uint8_t*>(std::calloc(size_t(sx * sz), 1));
    uint8_t* cover = static_cast<uint8_t*>(std::calloc(size_t(sx * sz), 1));
    uint8_t* xl = static_cast<uint8_t*>(std::calloc(size_t(n), 1));   // the light of the cross blocks
    if (!cells || !top || !cover || !xl) {
        std::free(xl);
        std::free(cells);
        std::free(top);
        std::free(cover);
        return 0;
    }
    std::memset(cells, 0x87, size_t(n));   // all air, all sky: the light is made when the world is built
    std::memset(cells + n, 0, 2 * padded - size_t(n));
    free_world();
    g.cells = cells;
    g.xl = xl;
    g.xl_off = int64_t(padded);
    g.top = top;
    g.cover = cover;
    g.sx = int(sx);
    g.sy = int(sy);
    g.sz = int(sz);
    g.mark_cell = -1;
    g.mark_abs = false;
    g.endless = false;
    g.drawn = false;
    path_reset();
    light_new_world();
    pack_reset();
    flow_new_world(same);
    touch_all();
    *units = 1 + (n >> 6);
    return n;
}

int64_t endless_new(int64_t seed, int64_t* units, bool same) {
    const int64_t n = new_world(kWinCols, 64, kWinCols, units, same);
    if (n == 0) return 0;
    g.endless = true;
    g.seed = seed;
    reg_open_world(seed);
    g.last_face = 0;
    light_mark_fresh();   // nothing is in the window yet: all air, all sky, nothing to light
    return n;
}

int64_t get(int64_t x, int64_t y, int64_t z) {
    if (!g.cells) return -1;
    if (g.endless) {
        if (land_mode()) return land_get(x, y, z);
        int px, pz;
        if (y < 0 || !win_locate(x, z, &px, &pz)) return -1;
        if (y >= g.sy) return 0;
        const int v = g.cells[(int64_t(px) * g.sz + pz) * g.sy + y];
        return is_air(v) ? 0 : v;
    }
    if (x < 0 || x >= g.sx || z < 0 || z >= g.sz || y < 0) return -1;
    if (y >= g.sy) return 0;
    const int v = g.cells[(x * g.sz + z) * g.sy + y];
    return is_air(v) ? 0 : v;
}

int64_t world_cell(int64_t x, int64_t y, int64_t z) {
    if (!g.cells || y < 0 || y >= g.sy) return -1;
    if (g.endless) {
        int px, pz;
        if (!win_locate(x, z, &px, &pz)) return -1;
        return g.cells[(int64_t(px) * g.sz + pz) * g.sy + y];
    }
    if (x < 0 || x >= g.sx || z < 0 || z >= g.sz) return -1;
    return g.cells[(x * g.sz + z) * g.sy + y];
}

int64_t write_cell_phys(int64_t x, int64_t y, int64_t z, int64_t id, int64_t* units) {
    *units = 1;
    if (!g.cells || x < 0 || x >= g.sx || y < 0 || y >= g.sy || z < 0 || z >= g.sz) return -1;
    const int64_t col = x * g.sz + z;
    const int old = g.cells[col * g.sy + y];
    const int oldid = is_air(old) ? 0 : old;
    if (oldid == id) return oldid;
    note_change(int(x), int(y), int(z));
    *units += 2 * light_change(int(x), int(y), int(z), int(id));
    const int h = g.top[col];
    if (id != 0 && !liquid(int(id))) {
        if (y + 1 > h) g.top[col] = uint8_t(y + 1);
    } else if (y + 1 == h) {
        int64_t scanned = 0;
        g.top[col] = uint8_t(rescan(col, int(y) - 1, &scanned));
        *units += scanned >> 3;
    }
    if (flow_on()) *units += flow_wrote(int(x), int(y), int(z));
    return oldid;
}

int64_t write_cell(int64_t x, int64_t y, int64_t z, int64_t id, int64_t* units) {
    *units = 1;
    if (g.endless) {
        int px, pz;
        if (!g.cells || y < 0 || y >= g.sy || !win_locate(x, z, &px, &pz)) return -1;
        return write_cell_phys(px, y, pz, id, units);
    }
    return write_cell_phys(x, y, z, id, units);
}

int64_t set(int64_t x, int64_t y, int64_t z, int64_t id, int64_t* units, bool* bad) {
    *units = 1;
    *bad = false;
    if (!g.cells) return -1;
    if (g.endless) {
        if (id < 0 || id >= kBlocks) {
            *bad = true;
            return -1;
        }
        if (land_mode()) return land_set(x, y, z, id, bad);
        int px, pz;
        if (y < 0 || y >= g.sy || !win_locate(x, z, &px, &pz)) {
            *bad = true;
            return -1;
        }
        return write_cell_phys(px, y, pz, id, units);
    }
    if (id < 0 || id >= kBlocks || x < 0 || x >= g.sx || y < 0 || y >= g.sy || z < 0 || z >= g.sz) {
        *bad = true;
        return -1;
    }
    return write_cell(x, y, z, id, units);
}

namespace {
// A place of the world there is (see kWideMin): false when it is not one.
bool decode_place(int64_t p, int64_t out[3]) {
    if (g.endless) return wide_decode(p, &out[0], &out[1], &out[2]);
    if (p < 0 || p >= (int64_t(1) << 24)) return false;
    out[0] = p & 255; out[1] = (p >> 8) & 255; out[2] = (p >> 16) & 255;
    return true;
}
}  // namespace

int64_t box(int64_t a, int64_t b, int64_t id, int64_t over, int64_t* units, bool* bad) {
    *units = 1;
    *bad = false;
    if (!g.cells) return 0;
    int64_t pa[3] = {0, 0, 0}, pb[3] = {0, 0, 0};
    if (id < 0 || id >= kBlocks || over < -1 || over >= kBlocks || !decode_place(a, pa) || !decode_place(b, pb)) {
        *bad = true;
        return 0;
    }
    int64_t lo[3], hi[3];
    for (int i = 0; i < 3; ++i) {
        lo[i] = pa[i] < pb[i] ? pa[i] : pb[i];
        hi[i] = pa[i] < pb[i] ? pb[i] : pa[i];
    }
    if (g.endless) {
        if (land_mode()) return land_fill(lo, hi, int(id), int(over), false, nullptr, 0, units);
        if (lo[1] < 0) lo[1] = 0;
        if (hi[1] >= g.sy) hi[1] = g.sy - 1;
        if (lo[1] > hi[1]) return 0;
        // one decision for the whole box: a small one repairs the light cell by cell, a big one writes raw and lights the window again
        auto span = [](int64_t l, int64_t h) { return std::min<int64_t>(h - l + 1, kWinCols); };
        const bool small = span(lo[0], hi[0]) * span(lo[1], hi[1]) * span(lo[2], hi[2]) <= 64;
        int64_t changed = 0, total = 1;
        const bool many = !small && many_ok(span(lo[0], hi[0]) * span(lo[1], hi[1]) * span(lo[2], hi[2]));
        g_many.clear();
        for (int slot = 0; slot < 256; ++slot) {
            int64_t cx, cz;
            if (!win_piece_at(slot, &cx, &cz)) continue;
            const int64_t wx0 = std::max(lo[0], cx * 16), wx1 = std::min(hi[0], cx * 16 + 15);
            const int64_t wz0 = std::max(lo[2], cz * 16), wz1 = std::min(hi[2], cz * 16 + 15);
            if (wx0 > wx1 || wz0 > wz1) continue;
            const int ox = (slot >> 4) * 16 - int(cx * 16), oz = (slot & 15) * 16 - int(cz * 16);   // world -> physical, inside this piece
            int64_t u = 0;
            changed += fill_region(int(wx0 + ox), int(wx1 + ox), int(lo[1]), int(hi[1]), int(wz0 + oz), int(wz1 + oz), int(id), int(over),
                                   [](int, int, int) { return true; }, &u, small ? 1 : many ? kMany : 0);
            total += u;
        }
        if (many && changed > 0) light_change_many(g_many, &total);
        *units = total;
        return changed;
    }
    const int64_t lim[3] = {g.sx, g.sy, g.sz};
    for (int i = 0; i < 3; ++i) {
        if (hi[i] >= lim[i]) hi[i] = lim[i] - 1;
        if (lo[i] > hi[i]) return 0;
    }
    return fill_region(int(lo[0]), int(hi[0]), int(lo[1]), int(hi[1]), int(lo[2]), int(hi[2]), int(id), int(over),
                       [](int, int, int) { return true; }, units);
}

int64_t ball(int64_t c, int64_t r, int64_t id, int64_t over, int64_t* units, bool* bad) {
    *units = 1;
    *bad = false;
    if (!g.cells) return 0;
    int64_t pc[3] = {0, 0, 0};
    if (id < 0 || id >= kBlocks || over < -1 || over >= kBlocks || !decode_place(c, pc) || r < 0) {
        *bad = true;
        return 0;
    }
    if (r > 64) r = 64;
    const int64_t cx = pc[0], cy = pc[1], cz = pc[2];
    const int64_t rb = (r + 3) >> 2;   // the radius in whole blocks, rounded up
    if (g.endless) {
        int64_t lo[3] = {cx - rb, cy - rb, cz - rb}, hi[3] = {cx + rb, cy + rb, cz + rb};
        if (land_mode()) return land_fill(lo, hi, int(id), int(over), true, pc, r, units);
        if (lo[1] < 0) lo[1] = 0;
        if (hi[1] >= g.sy) hi[1] = g.sy - 1;
        if (lo[1] > hi[1]) return 0;
        const bool small = (2 * rb + 1) * (hi[1] - lo[1] + 1) * (2 * rb + 1) <= 64;
        const bool many = !small && many_ok((2 * rb + 1) * (hi[1] - lo[1] + 1) * (2 * rb + 1));
        g_many.clear();
        int64_t changed = 0, total = 1;
        for (int slot = 0; slot < 256; ++slot) {
            int64_t pcx, pcz;
            if (!win_piece_at(slot, &pcx, &pcz)) continue;
            const int64_t wx0 = std::max(lo[0], pcx * 16), wx1 = std::min(hi[0], pcx * 16 + 15);
            const int64_t wz0 = std::max(lo[2], pcz * 16), wz1 = std::min(hi[2], pcz * 16 + 15);
            if (wx0 > wx1 || wz0 > wz1) continue;
            const int64_t ox = (slot >> 4) * 16 - pcx * 16, oz = (slot & 15) * 16 - pcz * 16;
            int64_t u = 0;
            changed += fill_region(int(wx0 + ox), int(wx1 + ox), int(lo[1]), int(hi[1]), int(wz0 + oz), int(wz1 + oz), int(id), int(over),
                                   [&](int x, int y, int z) {
                                       const int64_t dx = x - ox - cx, dy = y - cy, dz = z - oz - cz;
                                       return 16 * (dx * dx + dy * dy + dz * dz) <= r * r;
                                   },
                                   &u, small ? 1 : many ? kMany : 0);
            total += u;
        }
        if (many && changed > 0) light_change_many(g_many, &total);
        *units = total;
        return changed;
    }
    const int64_t x0 = cx - rb < 0 ? 0 : cx - rb, x1 = cx + rb >= g.sx ? g.sx - 1 : cx + rb;
    const int64_t y0 = cy - rb < 0 ? 0 : cy - rb, y1 = cy + rb >= g.sy ? g.sy - 1 : cy + rb;
    const int64_t z0 = cz - rb < 0 ? 0 : cz - rb, z1 = cz + rb >= g.sz ? g.sz - 1 : cz + rb;
    if (x0 > x1 || y0 > y1 || z0 > z1) return 0;
    return fill_region(int(x0), int(x1), int(y0), int(y1), int(z0), int(z1), int(id), int(over),
                       [&](int x, int y, int z) {
                           const int64_t dx = x - cx, dy = y - cy, dz = z - cz;
                           return 16 * (dx * dx + dy * dy + dz * dz) <= r * r;
                       },
                       units);
}

// ------------------------------------------------------------------ looks
bool set_texture(int64_t t, const uint8_t* art) {
    if (t < 0 || t >= kTextures || !art) return false;
    std::memcpy(g.tex[t], art, 64);
    int hist[16] = {};
    for (int i = 0; i < 64; ++i)
        if (art[i] < 16) ++hist[art[i]];
    int best = -1, bn = 0;
    for (int c = 0; c < 16; ++c)
        if (hist[c] > bn) { bn = hist[c]; best = c; }
    g.texmain[t] = uint8_t(best < 0 ? 6 : best);
    int r0 = 8, r1 = -1, c0 = 8, c1 = -1;
    for (int i = 0; i < 64; ++i)
        if (art[i] != 255) { r0 = std::min(r0, i >> 3); r1 = std::max(r1, i >> 3); c0 = std::min(c0, i & 7); c1 = std::max(c1, i & 7); }
    g.texrows[t] = uint8_t(r1 < 0 ? 0 : (128 | r0 | (r1 << 3)));
    g.texcols[t] = uint8_t(r1 < 0 ? 0 : (c0 | (c1 << 3)));
    g.texset[t] = true;
    look_changed();
    return true;
}

bool set_block(int64_t id, int64_t side, int64_t top, int64_t flags, int64_t* units) {
    *units = 1;
    if (id < 1 || id >= kPics || side < 0 || side >= kTextures || top < 0 || top >= kTextures) return false;
    if (id >= kBlocks) {   // a picture alone: no block of the world, so no light, no shadow, no look of the shaders hangs on it
        Block& p = g.pic[id - kBlocks];
        p.side = uint8_t(side);
        p.top = uint8_t(top);
        p.flags = uint16_t(flags & kFlagMask);
        p.set = true;
        return true;
    }
    Block& b = g.blk[id];
    const bool was_liquid = b.set && (b.flags & kFlagLiquid) != 0;
    b.side = uint8_t(side);
    b.top = uint8_t(top);
    const int old_emit = (b.flags >> kFlagEmitShift) & 15;
    const bool was_open = b.open, was_thin = b.thin, was_boxes = b.set && flags_boxes(b.flags), was_clear = b.clear;
    const uint8_t was_closed = b.closed;
    b.flags = uint16_t(flags & kFlagMask);
    const int slide = int((flags >> kFlagSlideShift) & 15);
    b.slide = uint8_t(slide ? slide : kSlideTicks);
    b.set = true;
    b.open = flags_open(b.flags); b.clear = flags_clear(b.flags); b.closed = shape_of(b.flags).closed; b.thin = b.open && !shape_of(b.flags).sun;
    look_changed();
    if (b.open) g.xl_on = true;   // the texture holds the light of the crosses and the shapes from here on; stays on until a new world
    if (b.closed) g.closed_on = true;
    const bool is_boxes = flags_boxes(b.flags);
    if (is_boxes) g.boxes_on = true;
    flow_block_changed(int(id));
    if (b.clear) g.clear_on = true;
    if (g.cells && (was_boxes != is_boxes || was_clear != b.clear)) heights_kinds_changed();
    const bool is_liquid = (b.flags & kFlagLiquid) != 0;
    if (g.cells && (was_liquid != is_liquid || was_thin != b.thin)) sun_flags_changed();   // what throws a shadow: everything but liquids, plants and thin shapes
    if (g.cells && was_liquid != is_liquid) {
        heights_kinds_changed();
        int64_t scanned = 0;
        rescan_all(&scanned);
        *units = 1 + (scanned >> 3);   // every column is read from its top down to its first block
    }
    if (g.cells && (old_emit != int((b.flags >> kFlagEmitShift) & 15) || was_open != b.open || was_closed != b.closed)) light_restart();   // a lamp changed what it gives, or a block became a cross or a shape or stopped being one
    return true;
}

void set_cam(int64_t x, int64_t y, int64_t z) {
    const int64_t lim = g.endless ? kCamLimit : int64_t(1) << 22;   // the window follows the camera as far as a wide place goes
    g.cx = clampi(x, -lim, lim);
    g.cy = clampi(y, -(int64_t(1) << 22), int64_t(1) << 22);
    g.cz = clampi(z, -lim, lim);
}
void set_look(int64_t yaw, int64_t pitch, int64_t dist, int64_t flags) {
    g.yaw = yaw & 4095;
    g.pitch = clampi(pitch, -1000, 1000);
    g.dist = clampi(dist, 4, 32);
    g.sprite_dist = clampi(dist, 4, 128);
    g.look_flags = flags & 1;
    const int fv = int((flags >> 4) & 3);
    g.focal = kFocals[fv > 2 ? 0 : fv];
}
void set_sky(int64_t high, int64_t low, int64_t night, int64_t lamp) {
    g.sky_high = int(high & 15);
    g.sky_low = int(low & 15);
    g.night = int(clampi(night, 0, 15));
    light_set_night(g.night);
    g.lamp = clampi(lamp, 0, 32 * 256);
}
bool set_mark(int64_t cell, int64_t crack, int64_t c) {
    if (cell == -1) {
        g.mark_cell = -1;
        g.mark_abs = false;
        return true;
    }
    if (g.endless) {   // a wide place: kept in world places for the processor's walk, and in the window's own columns for the chip
        int64_t p[3];
        if (!wide_decode(cell, &p[0], &p[1], &p[2])) return false;
        g.mark_x = p[0]; g.mark_y = p[1]; g.mark_z = p[2];
        int px, pz;
        g.mark_cell = (p[1] < g.sy && win_locate(p[0], p[2], &px, &pz)) ? (int64_t(px) | (p[1] << 8) | (int64_t(pz) << 16)) : -1;   // far away: the chip shows no cell
        g.mark_abs = true;
        g.mark_crack = int(clampi(crack, 0, 8));
        g.mark_col = int(c & 15);
        return true;
    }
    if (cell < 0 || cell >= (int64_t(1) << 24)) return false;
    g.mark_cell = cell;
    g.mark_crack = int(clampi(crack, 0, 8));
    g.mark_col = int(c & 15);
    return true;
}
void set_at(int64_t x, int64_t y, int64_t z) {
    const int64_t lim = g.endless ? kCamLimit : int64_t(1) << 22;
    g.at_x = clampi(x, -lim, lim);
    g.at_y = clampi(y, -(int64_t(1) << 22), int64_t(1) << 22);
    g.at_z = clampi(z, -lim, lim);
}

// ------------------------------------------------------------------ drawing
namespace {

inline int fog_level(int64_t dist256, int64_t d256) {
    if (dist256 >= d256 - (d256 >> 4)) return 3;   // 15/16
    if (dist256 >= d256 - (d256 >> 3)) return 2;    // 7/8
    if (dist256 >= d256 - (d256 >> 2)) return 1;    // 3/4
    return 0;
}

// ---- a ray and the boxes of a shape (vox_draw, vox_pick) ----
// The point after q is o + d * q / 2^32 (all in 1/256 block, as for the cross). The nearest box the ray enters at q0 or later and before q1; its face as vox_pick numbers them, and whether
// that face lies inside the cell. `skip(face, q)`: the texel there is clear, the ray goes on.
struct BoxRay { int64_t q = 0; int face = 0; bool inner = false; };
template <class Skip>
bool ray_boxes(const Shape& sh, const int64_t o[3], const int64_t d[3], const int64_t c[3], int64_t q0, int64_t q1, BoxRay* r, Skip skip) {
    bool got = false;
    for (int k = 0; k < sh.n; ++k) {
        const ShapeBox& b = sh.box[k];
        int64_t in = INT64_MIN, out = INT64_MAX;
        int ax = -1;
        bool miss = false;
        for (int i = 0; i < 3; ++i) {   // x first: the first of equal ones is the face
            const int64_t lo = c[i] + b.lo[i] * 16 - o[i], hi = c[i] + b.hi[i] * 16 - o[i];
            if (d[i] == 0) { if (lo > 0 || hi < 0) miss = true; continue; }
            const int64_t a = ((d[i] > 0 ? lo : hi) * (int64_t(1) << 32)) / d[i], e = ((d[i] > 0 ? hi : lo) * (int64_t(1) << 32)) / d[i];
            if (a > in) { in = a; ax = i; }
            if (e < out) out = e;
        }
        if (miss || ax < 0 || in < 0 || in > out || in >= q1 || (got && in >= r->q)) continue;
        const int face = ax * 2 + (d[ax] > 0 ? 0 : 1), w = d[ax] > 0 ? b.lo[ax] : b.hi[ax];
        if (skip(face, std::max(in, q0))) continue;
        r->q = std::max(in, q0); r->face = face; r->inner = w > 0 && w < 16;
        got = true;
    }
    return got;
}

// Light: a face's own darkness in 1/64 steps by the face the ray hit (0 east or west, 2 up-looking is the underside).
constexpr int kFaceDark[6] = {8, 8, 26, 0, 18, 18};   // x faces, underside, top, z faces
constexpr int kCorner = 14;                           // an extra darkness for a solid neighbour (soft corners)
constexpr int64_t kCrossFar = 9 * 256;                 // a cross shows its picture within this (the texels about a pixel and a half; 14 blocks, a plant 8 pixels high, cost 0.6 ms more in a field one stands in on the handheld), beyond it its box in the main colour
constexpr int64_t kApp = 9 * 256;                     // a texture shows while a texel looks bigger than this by distance over the cosine

// The far layer (plan 1.8): the steepest column height seen along 169 directions from the view distance out to 56
// blocks, painted as `high` onto the sky pixels below that line.
template <bool Wr>
void far_layer(uint8_t* cb, int64_t ex, int64_t ey, int64_t ez, int64_t* lookups) {
    const State& S = g;
    const int64_t focal = S.f_focal;
    int hy[kViewW];
    for (int i = 0; i < kViewW; ++i) hy[i] = 1000;
    bool have = false;
    int64_t lpx = 0, lpy = 0;
    for (int a = -84; a <= 84; ++a) {
        const int64_t az = (S.yaw + a * 6) & 4095;
        const int64_t dx = sinq(az), dz = cosq(az);
        int64_t best = 0;
        bool any = false;
        for (int64_t d = S.dist - 1; d <= 56; d += 2) {
            const int64_t x = fl_shr(ex + fl_shr(dx * d, 6), 8), z = fl_shr(ez + fl_shr(dz * d, 6), 8);
            int64_t col = x * S.sz + z;
            if constexpr (Wr) {
                int px, pz;
                if (!win_locate(x, z, &px, &pz)) break;   // the piece is not in the window
                col = col_index(px, pz);
            } else {
                if (x < 0 || x >= S.sx || z < 0 || z >= S.sz) break;
            }
            ++*lookups;
            const int64_t h = S.top[col];
            const int64_t e = ((h * 256 - ey) * 256) / d;
            if (!any || e > best) { best = e; any = true; }
        }
        if (!any) { have = false; continue; }
        const int64_t hv = fl_shr(best, 2);
        const int64_t fw = fl_shr(S.f_fx * dx + S.f_fy * hv + S.f_fz * dz, 14);
        if (fw <= 512) { have = false; continue; }
        const int64_t rt = fl_shr(S.f_rx * dx + S.f_rz * dz, 14);
        const int64_t up = fl_shr(S.f_ux * dx + S.f_uy * hv + S.f_uz * dz, 14);
        const int64_t px = fl_shr((rt * focal) / fw + 159, 1);
        const int64_t py = fl_shr(142 - (up * focal) / fw, 2);
        if (have && px > lpx) {
            for (int64_t q = lpx < 0 ? 0 : lpx; q <= (px > 159 ? 159 : px); ++q) {
                const int64_t yy = lpy + (py - lpy) * (q - lpx) / (px - lpx);
                if (yy < hy[q]) hy[q] = int(yy);
            }
        }
        have = true;
        lpx = px;
        lpy = py;
    }
    for (int px = 0; px < kViewW; ++px) {
        if (hy[px] >= 1000) continue;
        for (int py = hy[px] < 0 ? 0 : hy[px]; py < kViewRows; ++py)
            if (S.depth[py * kViewW + px] == kSky) cb[py * kViewW + px] = uint8_t(S.f_high);
    }
}

}  // namespace

template <bool Wr>
void draw_impl(uint8_t* cb, uint8_t* lv, DrawResult* r) {
    State& S = g;
    r->ok = false;
    r->steps = r->lookups = r->units = 0;
    if (!S.cells) return;
    int64_t relight_units = 0;
    if (!light_fresh()) relight(&relight_units);
    const int fi = focal_index(S.focal);
    build_tables(fi);
    const uint32_t* g_lenq = g_lenq_t[fi];
    const uint32_t* g_inv = g_inv_t[fi];
    const int64_t focal = kFocals[fi];
    const int64_t sxm = S.sx, sym = S.sy, szm = S.sz;
    const int64_t ex = Wr ? S.cx : clampi(S.cx, 0, sxm * 256 - 1), ey = clampi(S.cy, 0, sym * 256 - 1), ez = Wr ? S.cz : clampi(S.cz, 0, szm * 256 - 1);   // the window has no wall: the eye is anywhere
    const int64_t sn_y = sinq(S.yaw), cs_y = cosq(S.yaw), sn_p = sinq(S.pitch), cs_p = cosq(S.pitch);
    const int64_t Fx = fl_shr(sn_y * cs_p, 14), Fy = sn_p, Fz = fl_shr(cs_y * cs_p, 14);
    const int64_t Rx = cs_y, Rz = -sn_y;
    const int64_t Ux = -fl_shr(sn_y * sn_p, 14), Uy = cs_p, Uz = -fl_shr(cs_y * sn_p, 14);
    const int64_t D256 = S.dist * 256;
    S.f_ex = ex; S.f_ey = ey; S.f_ez = ez; S.f_dist256 = D256;
    S.f_fx = Fx; S.f_fy = Fy; S.f_fz = Fz; S.f_rx = Rx; S.f_rz = Rz; S.f_ux = Ux; S.f_uy = Uy; S.f_uz = Uz;
    S.f_night = S.night; S.f_high = S.sky_high; S.f_low = S.sky_low; S.f_lamp = S.lamp; S.f_focal = int(focal);
    const int high = S.sky_high, low = S.sky_low;
    light_set_night(S.night);
    const int sky_level = level_of((kSkyRange * S.night) / 15);
    const int64_t lant_k = S.lamp > 0 ? (int64_t(kRange) << 16) / (S.lamp + (S.lamp >> 1)) : 0;   // darkness a lantern leaves per 1/256 block, Q16

    const int64_t x0 = ex >> 8, y0 = ey >> 8, z0 = ez >> 8;
    const int64_t fx8 = ex & 255, fy8 = ey & 255, fz8 = ez & 255;
    const int64_t strideX = szm * sym, strideZ = sym;
    const int64_t idx0 = Wr ? widx(x0, y0, z0) : x0 * strideX + z0 * strideZ + y0;
    const uint8_t* cells = S.cells;
    const int m0 = cells[idx0];
    const bool eye_wet = !is_air(m0) && liquid(m0), eye_boxes = S.boxes_on && !is_air(m0) && flags_boxes(S.blk[m0].flags);
    const int m0l = cell_lb(idx0);   // a plant's cell has its light as an air cell has
    const int la0 = is_air(m0l) ? m0l : 0x87;   // the light seen from the eye while no air cell has been passed (water: sky)
    int64_t mark_idx = -1;
    if (!Wr && S.mark_cell >= 0) {
        const int64_t mx = S.mark_cell & 255, my = (S.mark_cell >> 8) & 255, mz = (S.mark_cell >> 16) & 255;
        if (mx < sxm && my < sym && mz < szm) mark_idx = mx * strideX + mz * strideZ + my;
    }
    const bool mark_on = Wr && S.mark_abs;
    const int64_t mkx = S.mark_x, mky = S.mark_y, mkz = S.mark_z;   // the endless window marks a world place
    const int64_t crack = S.mark_crack;
    const int mark_col = S.mark_col;
    int64_t steps = 0, hits = 0;
    const bool runs = flow_on();
    // a cut-out block's texel at the place a ray meets a face of one of its boxes is clear, and near enough to be seen (the rule of the cubes below)
    auto holes_at = [&](const Block& B, int face, const int64_t o[3], const int64_t d[3], int64_t q, int64_t dist, uint32_t lenq) {
        const int ti = face == 3 ? B.top : B.side;
        if (!(B.flags & kFlagHoles) || !B.set || ti == kNoTex || !S.texset[ti]) return false;
        const int64_t da = d[face >> 1] >= 0 ? d[face >> 1] : -d[face >> 1];
        if (dist * int64_t(lenq) * 64 >= kApp * da) return false;
        auto at = [&](int i) { const int64_t mag = ((d[i] >= 0 ? d[i] : -d[i]) * q) >> 32; return int(((d[i] >= 0 ? o[i] + mag : o[i] - mag) & 255) >> 5); };
        const int u = face < 2 ? at(2) : at(0), v = (face == 2 || face == 3) ? at(2) : 7 - at(1);
        return S.tex[ti][v * 8 + u] == 255;
    };

    for (int py = 0; py < kViewRows; ++py) {
        const int64_t v2 = 142 - 4 * py;
        const int64_t rx0 = Fx * focal + Ux * v2, ry = Fy * focal + Uy * v2, rz0 = Fz * focal + Uz * v2;
        const int64_t sgny = ry >= 0 ? 1 : -1;
        const int64_t ady = ry >= 0 ? (ry == 0 ? 1 : ry) : -ry;
        const int64_t tdy = kBig / ady;
        const int64_t ty0 = (((sgny > 0 ? 256 - fy8 : fy8)) * tdy) >> 8;
        const int64_t ky0 = (ty0 << 2) | 1;
        const int64_t ky_exit = ((ty0 + (sgny > 0 ? sym - 1 - y0 : y0) * tdy) << 2) | 1;
        const int64_t sty = tdy << 2;
        const int64_t idy = sgny > 0 ? 1 : -1;
        for (int px = 0; px < kViewW; ++px) {
            const int p = py * kViewW + px;
            const int64_t u2 = 2 * px - 159;
            const int64_t dx = rx0 + Rx * u2, dz = rz0 + Rz * u2;
            const int64_t sgnx = dx >= 0 ? 1 : -1, sgnz = dz >= 0 ? 1 : -1;
            const int64_t adx = dx >= 0 ? (dx == 0 ? 1 : dx) : -dx, adz = dz >= 0 ? (dz == 0 ? 1 : dz) : -dz;
            const int64_t tdx = kBig / adx, tdz = kBig / adz;
            const int64_t tx0 = (((sgnx > 0 ? 256 - fx8 : fx8)) * tdx) >> 8;
            const int64_t tz0 = (((sgnz > 0 ? 256 - fz8 : fz8)) * tdz) >> 8;
            int64_t kx = (tx0 << 2) | 2, ky = ky0, kz = (tz0 << 2);
            const int64_t kx_exit = Wr ? kNoExit : ((tx0 + (sgnx > 0 ? sxm - 1 - x0 : x0) * tdx) << 2) | 2;
            const int64_t kz_exit = Wr ? kNoExit : ((tz0 + (sgnz > 0 ? szm - 1 - z0 : z0) * tdz) << 2);
            const int64_t tlim = (D256 * int64_t(g_inv[p])) >> 16;
            int64_t LK = (tlim + 1) << 2;
            if (kx_exit < LK) LK = kx_exit;
            if (ky_exit < LK) LK = ky_exit;
            if (kz_exit < LK) LK = kz_exit;
            const int64_t stx = tdx << 2, stz = tdz << 2;
            const int64_t idxx = sgnx * strideX, idxz = sgnz * strideZ;
            int64_t idx = idx0, last = 0, xx = x0, yy = y0, zz = z0;
            int c = -1, level = 100;
            int la = la0;
            int64_t depth = kSky;
            bool here = eye_boxes;   // the eye stands in the cell of a shape (an open door): the one cell the steps do not reach
            for (;;) {
                int64_t kk;
                int face;
                if (here) {
                    here = false;
                    kk = 0;
                    face = 0;
                } else if (kx < ky && kx < kz) {
                    kk = kx;
                    if (kk >= LK) break;
                    kx += stx;
                    idx += idxx; last = idxx; xx += sgnx;
                    if constexpr (Wr) idx = widx(xx, yy, zz);
                    face = sgnx > 0 ? 0 : 1;
                } else if (ky < kz) {
                    kk = ky;
                    if (kk >= LK) break;
                    ky += sty;
                    idx += idy; last = idy; yy += idy;
                    if constexpr (Wr) idx = widx(xx, yy, zz);
                    face = sgny > 0 ? 2 : 3;
                } else {
                    kk = kz;
                    if (kk >= LK) break;
                    kz += stz;
                    idx += idxz; last = idxz; zz += sgnz;
                    if constexpr (Wr) idx = widx(xx, yy, zz);
                    face = sgnz > 0 ? 4 : 5;
                }
                ++steps;
                const int m = cells[idx];
                if (is_air(m)) { la = m; continue; }
                const Block& B = S.blk[m];
                if (eye_wet && (B.flags & kFlagLiquid)) continue;
                if (flags_cross(B.flags)) {
                    la = cell_lb(idx);   // light passes a plant: the cell is air to the light, and the picture is lit by its own cell
                    // a cross: the ray meets two planes in the cell, x = z and x + z = 1 (in absolute 1/256 block), the nearer first; a clear texel passes it
                    const int64_t t0 = kk >> 2, kexit = std::min(std::min(kx, ky), std::min(kz, LK));
                    const int64_t cxn = xx * 256, czn = zz * 256, cyn = yy * 256;
                    const int64_t den[2] = {dx - dz, dx + dz};
                    const int64_t num[2] = {(cxn - ex) - (czn - ez), 256 + (cxn - ex) + (czn - ez)};   // differences first: the numbers stay small far from home
                    int64_t tq[2];
                    for (int k = 0; k < 2; ++k) {
                        tq[k] = -1;
                        if (den[k] == 0) continue;
                        const int64_t q = (num[k] * (int64_t(1) << 32)) / den[k];
                        if (q >= t0 && (q << 2) < kexit) tq[k] = q;
                    }
                    const int ti = B.side;
                    const bool textured = B.set && ti != kNoTex && S.texset[ti];
                    if (tq[0] < 0 || (tq[1] >= 0 && tq[1] < tq[0])) std::swap(tq[0], tq[1]);   // the nearer plane first, a plane the ray does not reach (-1) last
                    bool shown = false;
                    for (int k = 0; k < 2 && !shown; ++k) {
                        const int64_t q = tq[k];
                        if (q < 0) break;
                        auto at = [&](int64_t e, int64_t d, int64_t cell0) {
                            const int64_t mag = ((d >= 0 ? d : -d) * q) >> 32;
                            return clampi((d >= 0 ? e + mag : e - mag) - cell0, 0, 255);
                        };
                        const int64_t cu = at(ex, dx, cxn), cv = at(ey, ry, cyn);
                        const int64_t cd = (q * int64_t(g_lenq[p])) >> 26;
                        int tc = 6;
                        if (textured) {
                            const int row = 7 - int(cv >> 5);
                            if (cd < kCrossFar) {
                                tc = S.tex[ti][row * 8 + int(cu >> 5)];
                                if (tc == 255) continue;
                            } else {   // far: the plant is its picture's box, solid in the main colour
                                const int rb = S.texrows[ti], cb = S.texcols[ti], col = int(cu >> 5);
                                if ((rb & 128) == 0 || row < (rb & 7) || row > ((rb >> 3) & 7) || col < (cb & 7) || col > ((cb >> 3) & 7)) continue;
                                tc = S.texmain[ti];
                            }
                        }
                        shown = true;
                        ++hits;
                        // lit by its own cell (no corner blend, no face shade)
                        int fv = la;
                        int dk = dark_of(fv);
                        if (lant_k) {
                            const int64_t dl = (cd * lant_k) >> 16;
                            if (dl < dk) dk = int(dl);
                        }
                        c = tc;
                        level = level_of(dk);
                        if ((Wr ? (mark_on && xx == mkx && yy == mky && zz == mkz) : idx == mark_idx) && textured) {
                            const int64_t eu = cu - 51 < 0 ? 51 - cu : cu - 51, ev = cu - 205 < 0 ? 205 - cu : cu - 205;
                            if (eu < 8 || ev < 8 || (cu >= 51 && cu <= 205 && (cv < kEdge || cv > 255 - kEdge))) { c = mark_col; level = 100; }
                            else if (crack > 0 && kCrackRank[(7 - int(cv >> 5)) * 8 + int(cu >> 5)] < crack * 4) { c = 0; }
                        }
                        const int fl = fog_level(cd, D256);
                        if (fl != 0 && kBayer[((py & 3) << 2) | (px & 3)] < fl * 4) { c = (fv & 7) < 4 ? 0 : low; level = sky_level; }
                        depth = (q * focal) >> 18;
                        if (depth > 65534) depth = 65534;
                    }
                    if (!shown) continue;
                    break;
                }
                int64_t t = kk >> 2;
                bool inner = false;
                if (runs && flow_run_id(m)) {   // running liquid: a block as high as it stands, the ray goes on over it
                    const int lv = flow_level(xx, yy, zz) & 15;
                    if (lv < 8) {
                        Shape low;
                        low.n = 1; low.box[0] = ShapeBox{{0, 0, 0}, {16, uint8_t(std::max(1, lv) * 2), 16}};
                        const int64_t o[3] = {ex, ey, ez}, d[3] = {dx, ry, dz}, c0[3] = {xx * 256, yy * 256, zz * 256};
                        BoxRay br;
                        if (!ray_boxes(low, o, d, c0, t, LK >> 2, &br, [](int, int64_t) { return false; })) continue;
                        t = br.q; face = br.face;
                    }
                }
                if (B.open && !B.clear) {   // a shape of boxes: the ray goes on when it passes them; a face inside the cell is lit by the cell's own light
                    const int64_t o[3] = {ex, ey, ez}, d[3] = {dx, ry, dz}, c0[3] = {xx * 256, yy * 256, zz * 256};
                    BoxRay br;
                    if (!ray_boxes(shape_of(B.flags), o, d, c0, t, LK >> 2, &br, [&](int f2, int64_t q) { return holes_at(B, f2, o, d, q, (q * int64_t(g_lenq[p])) >> 26, g_lenq[p]); })) { la = cell_lb(idx); continue; }
                    t = br.q; face = br.face; inner = br.inner;
                    if (inner) la = cell_lb(idx);
                }
                const int64_t dist256 = (t * int64_t(g_lenq[p])) >> 26;
                const int ti = face == 3 ? B.top : B.side;
                const bool textured = B.set && ti != kNoTex && S.texset[ti];
                const int64_t dax = face < 2 ? adx : (face < 4 ? ady : adz);
                const bool near = dist256 * int64_t(g_lenq[p]) * 64 < kApp * dax;   // distance over the cosine of the view angle
                const bool marked = Wr ? (mark_on && xx == mkx && yy == mky && zz == mkz) : idx == mark_idx;
                int tc = 6;
                int64_t fa = 0, fb = 0;   // the hit's place on the face, 0..255 on its two axes
                int u = 0, v = 0;
                if (textured && (near || marked)) {
                    auto coord = [&](int64_t e, int64_t d) {
                        const int64_t mag = ((d >= 0 ? d : -d) * t) >> 32;
                        return d >= 0 ? e + mag : e - mag;
                    };
                    if (face < 2) { fa = coord(ez, dz) & 255; fb = coord(ey, ry) & 255; }
                    else if (face < 4) { fa = coord(ex, dx) & 255; fb = coord(ez, dz) & 255; }
                    else { fa = coord(ex, dx) & 255; fb = coord(ey, ry) & 255; }
                    u = int(fa >> 5);
                    v = (face == 2 || face == 3) ? int(fb >> 5) : 7 - int(fb >> 5);
                    if (near) {
                        tc = S.tex[ti][v * 8 + u];
                        if (tc == 255) {
                            if (B.flags & kFlagHoles) continue;
                            tc = S.texmain[ti];
                        }
                    } else {
                        tc = S.texmain[ti];
                    }
                } else if (textured) {
                    tc = S.texmain[ti];
                }
                ++hits;
                // the light of the air cell in front, blended with its three neighbours in the face's plane when the hit is close
                const int fv = la;
                int64_t pi = idx - last;
                if (inner) pi = idx;
                else if (B.open || Wr) pi = Wr ? widx(face < 2 ? xx - sgnx : xx, (face == 2 || face == 3) ? yy - sgny : yy, face >= 4 ? zz - sgnz : zz) : idx - (face < 2 ? idxx : face < 4 ? idy : idxz);
                int dk = dark_of(fv);
                if (flags_glows(B.flags)) {
                    c = tc;
                    level = 100;
                } else {
                    // the place in front of the face: inside the world first (the eye in a shape on the world's lower face has it outside, and pi is no cell), only then its light
                    // (only for a near textured face, as before: every other pixel pays nothing for it)
                    if (textured && near) {
                        const int64_t fx_ = face < 2 && !inner ? xx - sgnx : xx, fy_ = (face == 2 || face == 3) && !inner ? yy - sgny : yy, fz_ = face >= 4 && !inner ? zz - sgnz : zz;
                        if ((Wr || (fx_ >= 1 && fx_ <= sxm - 2 && fz_ >= 1 && fz_ <= szm - 2)) && fy_ >= 1 && fy_ <= sym - 2 && is_air(cell_lb(pi))) {
                            const int ga = int(fa), gb = int(fb);
                            const int64_t sa = face < 2 ? strideZ : strideX;
                            const int64_t sb = face < 2 ? 1 : (face < 4 ? strideZ : 1);
                            const int64_t da = ga < 128 ? -sa : sa, db = gb < 128 ? -sb : sb;
                            int a, b, d;
                            if constexpr (Wr) {   // the neighbours by place: the physical columns wrap
                                const int64_t sga = ga < 128 ? -1 : 1, sgb = gb < 128 ? -1 : 1;
                                int64_t ao[3] = {0, 0, 0}, bo[3] = {0, 0, 0};
                                if (face < 2) { ao[2] = sga; bo[1] = sgb; } else if (face < 4) { ao[0] = sga; bo[2] = sgb; } else { ao[0] = sga; bo[1] = sgb; }
                                auto at3 = [&](int64_t ox, int64_t oy, int64_t oz) { return cell_lb(widx(fx_ + ox, fy_ + oy, fz_ + oz)); };
                                a = at3(ao[0], ao[1], ao[2]);
                                b = at3(bo[0], bo[1], bo[2]);
                                d = at3(ao[0] + bo[0], ao[1] + bo[1], ao[2] + bo[2]);
                            } else {
                                a = cell_lb(pi + da); b = cell_lb(pi + db); d = cell_lb(pi + da + db);   // a plant is air to the light
                            }
                            if (a != fv || b != fv || d != fv) {
                                const int wa = ga < 128 ? 128 - ga : ga - 127, wb = gb < 128 ? 128 - gb : gb - 127;   // 1..128 of 256
                                auto val = [&](int w) { return is_air(w) ? dark_of(w) : dk + kCorner; };
                                const int dla = val(a), dlb = val(b), dld = (!is_air(a) && !is_air(b)) ? dla : val(d);
                                dk = int((int64_t(dk) * (256 - wa) * (256 - wb) + int64_t(dla) * wa * (256 - wb) +
                                          int64_t(dlb) * (256 - wa) * wb + int64_t(dld) * wa * wb) >> 16);
                            }
                        }
                    }
                    if (lant_k) {
                        const int64_t dl = (dist256 * lant_k) >> 16;
                        if (dl < dk) dk = int(dl);
                    }
                    dk += kFaceDark[face];
                    c = tc;
                    level = level_of(dk);
                }
                if (marked && textured) {
                    if (fa < kEdge || fa > 255 - kEdge || fb < kEdge || fb > 255 - kEdge) { c = mark_col; level = 100; }
                    else if (crack > 0 && kCrackRank[v * 8 + u] < crack * 4) { c = 0; }
                }
                const int fl = fog_level(dist256, D256);
                if (fl != 0 && kBayer[((py & 3) << 2) | (px & 3)] < fl * 4) { c = (fv & 7) < 4 ? 0 : low; level = sky_level; }
                depth = (t * focal) >> 18;
                if (depth > 65534) depth = 65534;
                break;
            }
            if (c < 0) {
                const int64_t e = ry * 256;
                const int64_t l = g_lenq[p];
                c = e >= kElevHigh * l ? high : (e >= kElevMid * l ? (((px + py) & 1) ? high : low) : low);
                level = sky_level;
            }
            cb[p] = uint8_t(c);
            lv[p] = uint8_t(level);
            S.depth[p] = uint16_t(depth);
        }
    }
    int64_t lookups = 0;
    if ((S.look_flags & 1) != 0 && S.pitch <= 600 && S.pitch >= -600) far_layer<Wr>(cb, ex, ey, ez, &lookups);
    S.drawn = true;
    r->steps = steps;
    r->lookups = lookups;
    r->units = ((160 * 144) >> 4) + kRays + (steps >> 1) + (lookups >> 1) + (hits >> 3) + relight_units;
    r->ok = true;
}

void draw(uint8_t* cb, uint8_t* lv, DrawResult* r) {
    if (g.endless) draw_impl<true>(cb, lv, r);
    else draw_impl<false>(cb, lv, r);
}

// ------------------------------------------------------------------ pick
template <bool Wr>
int64_t pick_impl(int64_t reach, int64_t* units) {
    *units = 1;
    State& S = g;
    if (!S.cells) return -1;
    const int64_t focal = S.focal;
    const int64_t sxm = S.sx, sym = S.sy, szm = S.sz;
    const int64_t ex = Wr ? S.cx : clampi(S.cx, 0, sxm * 256 - 1), ey = clampi(S.cy, 0, sym * 256 - 1), ez = Wr ? S.cz : clampi(S.cz, 0, szm * 256 - 1);
    const int64_t sn_y = sinq(S.yaw), cs_y = cosq(S.yaw), sn_p = sinq(S.pitch), cs_p = cosq(S.pitch);
    const int64_t dx = fl_shr(sn_y * cs_p, 14) * focal, dy = sn_p * focal, dz = fl_shr(cs_y * cs_p, 14) * focal;
    reach = clampi(reach, 0, 32 * 256);
    const int64_t lenq = focal * 256;
    const int64_t tlim = (reach * ((int64_t(1) << 42) / lenq)) >> 16;
    const int64_t x0 = ex >> 8, y0 = ey >> 8, z0 = ez >> 8;
    const int64_t fx8 = ex & 255, fy8 = ey & 255, fz8 = ez & 255;
    const int64_t sgnx = dx >= 0 ? 1 : -1, sgny = dy >= 0 ? 1 : -1, sgnz = dz >= 0 ? 1 : -1;
    const int64_t adx = dx >= 0 ? (dx == 0 ? 1 : dx) : -dx, ady = dy >= 0 ? (dy == 0 ? 1 : dy) : -dy, adz = dz >= 0 ? (dz == 0 ? 1 : dz) : -dz;
    const int64_t tdx = kBig / adx, tdy = kBig / ady, tdz = kBig / adz;
    const int64_t tx0 = ((sgnx > 0 ? 256 - fx8 : fx8) * tdx) >> 8;
    const int64_t ty0 = ((sgny > 0 ? 256 - fy8 : fy8) * tdy) >> 8;
    const int64_t tz0 = ((sgnz > 0 ? 256 - fz8 : fz8) * tdz) >> 8;
    int64_t kx = (tx0 << 2) | 2, ky = (ty0 << 2) | 1, kz = tz0 << 2;
    int64_t LK = (tlim + 1) << 2;
    const int64_t ex_k = Wr ? kNoExit : ((tx0 + (sgnx > 0 ? sxm - 1 - x0 : x0) * tdx) << 2) | 2;
    const int64_t ey_k = ((ty0 + (sgny > 0 ? sym - 1 - y0 : y0) * tdy) << 2) | 1;
    const int64_t ez_k = Wr ? kNoExit : (tz0 + (sgnz > 0 ? szm - 1 - z0 : z0) * tdz) << 2;
    if (ex_k < LK) LK = ex_k;
    if (ey_k < LK) LK = ey_k;
    if (ez_k < LK) LK = ez_k;
    int64_t x = x0, y = y0, z = z0, steps = 0;
    bool here = S.boxes_on;   // the eye's own cell is looked at only for a shape (the eye stands in the cell of an open door)
    if (here) {
        const int m = Wr ? S.cells[widx(x, y, z)] : S.cells[(x * szm + z) * sym + y];
        here = !is_air(m) && flags_boxes(S.blk[m].flags);
    }
    for (;;) {
        int face = 0;
        if (here) {
            here = false;
        } else if (kx < ky && kx < kz) {
            if (kx >= LK) break;
            kx += tdx << 2; x += sgnx; face = sgnx > 0 ? 0 : 1;
        } else if (ky < kz) {
            if (ky >= LK) break;
            ky += tdy << 2; y += sgny; face = sgny > 0 ? 2 : 3;
        } else {
            if (kz >= LK) break;
            kz += tdz << 2; z += sgnz; face = sgnz > 0 ? 4 : 5;
        }
        ++steps;
        const int m = Wr ? S.cells[widx(x, y, z)] : S.cells[(x * szm + z) * sym + y];
        if (is_air(m)) continue;
        if (S.blk[m].flags & (kFlagLiquid | kFlagNoTarget)) continue;
        if (flags_cross(S.blk[m].flags)) {
            // a plant is aimed at by the middle part of its cell (0.2 to 0.8 across, the whole height), not by its two planes and not by its empty corners
            const int64_t o[3] = {ex, ey, ez}, dd[3] = {dx, dy, dz}, lo[3] = {x * 256 + 51, y * 256, z * 256 + 51}, hi[3] = {x * 256 + 205, y * 256 + 256, z * 256 + 205};
            int64_t tin = 0, tout = int64_t(1) << 60;
            bool inside = true;
            for (int a = 0; a < 3; ++a) {
                if (dd[a] == 0) { if (o[a] < lo[a] || o[a] > hi[a]) inside = false; continue; }
                int64_t t1 = ((lo[a] - o[a]) * (int64_t(1) << 32)) / dd[a], t2 = ((hi[a] - o[a]) * (int64_t(1) << 32)) / dd[a];
                if (t1 > t2) std::swap(t1, t2);
                if (t1 > tin) tin = t1;
                if (t2 < tout) tout = t2;
            }
            if (!inside || tin > tout || (tin << 2) >= LK) continue;
        } else if (S.blk[m].open && !S.blk[m].clear) {   // a shape of boxes: what is aimed at is the box, not the cell round it (a clear texel of its picture is aimed at, too: a ladder is taken by its gaps)
            const int64_t o[3] = {ex, ey, ez}, dd[3] = {dx, dy, dz}, c0[3] = {x * 256, y * 256, z * 256};
            BoxRay br;
            if (!ray_boxes(shape_of(S.blk[m].flags), o, dd, c0, 0, LK >> 2, &br, [](int, int64_t) { return false; })) continue;
            face = br.face;
        }
        *units = 1 + steps;
        S.last_face = face;
        if (Wr) return wide_place(x, y, z);
        return x | (y << 8) | (z << 16) | (int64_t(face) << 24);
    }
    *units = 1 + steps;
    return -1;
}

int64_t pick(int64_t reach, int64_t* units) { return g.endless ? pick_impl<true>(reach, units) : pick_impl<false>(reach, units); }
int64_t pick_face() { return g.last_face; }

// ------------------------------------------------------------------ sprites
int64_t draw_sprite(const Sprite& s, int64_t w, int64_t h, int64_t flags, const SpriteSink& sink, int64_t* units) {
    *units = 1;
    const State& S = g;
    const bool by_depth = S.drawn;   // else the frame was latched by vox_view: the shader's own depth decides
    if ((!S.drawn && !(S.shaded && sink.put_z)) || !S.cells || s.sw <= 0 || s.sh <= 0) return 0;
    w = clampi(w, 0, 8192);
    h = clampi(h, 0, 8192);
    if (w == 0 || h == 0) return 0;
    const int64_t focal = S.f_focal;
    const int64_t rx = S.at_x - S.f_ex, ry = S.at_y - S.f_ey, rz = S.at_z - S.f_ez;
    if (S.endless && (rx > (int64_t(1) << 30) || rx < -(int64_t(1) << 30) || rz > (int64_t(1) << 30) || rz < -(int64_t(1) << 30) || ry > (int64_t(1) << 30) || ry < -(int64_t(1) << 30))) return 0;   // keeps the squares below inside 64 bits
    const int64_t z = fl_shr(rx * S.f_fx + ry * S.f_fy + rz * S.f_fz, 14);
    if (z < 16) return 0;
    const bool sky_only = (flags & 4) != 0, bright = (flags & 2) != 0, mirror = (flags & 1) != 0;
    const int64_t de = isqrt(uint64_t(rx * rx + ry * ry + rz * rz));
    if (!sky_only && de > S.f_dist256) return 0;
    const int64_t rr = fl_shr(rx * S.f_rx + rz * S.f_rz, 14);
    const int64_t ru = fl_shr(rx * S.f_ux + ry * S.f_uy + rz * S.f_uz, 14);
    const int64_t xc = (rr * focal) / z, hw = (w * focal) / (2 * z);
    const int64_t xl = xc - hw, xr = xc + hw;
    const int64_t yf = (ru * focal) / z, yh = ((ru + fl_shr(h * S.f_uy, 14)) * focal) / z;
    if (xr <= xl || yh <= yf) return 0;
    int64_t xa = fl_shr(xl + 160, 1), xb = fl_shr(xr + 158, 1);
    int64_t ya = fl_shr(143 - yh, 1) + 1, yb = fl_shr(143 - yf, 1);
    if (xa < 0) xa = 0;
    if (xb > 159) xb = 159;
    if (ya < 0) ya = 0;
    if (yb > 143) yb = 143;
    if (xa > xb || ya > yb) return 0;
    // a division a pixel, the depth read and the put: charged a unit for every second pixel, and one a column
    *units = 1 + (xb - xa + 1) + (((xb - xa + 1) * (yb - ya + 1)) >> 1);
    // light on the sprite, like a block standing where it stands: the light of its cell, the lantern, no face
    int level = 100;
    int fog = 0;
    if (!bright && !sky_only) {
        const int64_t ax = fl_shr(S.at_x, 8), ay = fl_shr(S.at_y, 8), az = fl_shr(S.at_z, 8);
        int fv = 0x87;
        int pxc = int(ax), pzc = int(az);
        const bool inside = S.endless ? win_locate(ax, az, &pxc, &pzc) : (ax >= 0 && ax < S.sx && az >= 0 && az < S.sz);
        if (inside && ay >= 0 && ay < S.sy) {
            const int v = cell_lb((int64_t(pxc) * S.sz + pzc) * S.sy + ay);
            if (is_air(v)) fv = v;
        }
        int dk = dark_of(fv);
        if (S.f_lamp > 0) {
            const int64_t dl = (de * ((int64_t(kRange) << 16) / (S.f_lamp + (S.f_lamp >> 1)))) >> 16;
            if (dl < dk) dk = int(dl);
        }
        level = level_of(dk);
    }
    if (!sky_only) fog = fog_level(de, S.f_dist256);
    const int sky_level = level_of((kSkyRange * S.f_night) / 15);
    int64_t drawn = 0;
    for (int64_t Y = ya; Y <= yb; ++Y) {
        const int64_t yhalf = 143 - 2 * Y;
        int64_t ty = ((yh - yhalf) * s.sh) / (yh - yf);
        if (ty > s.sh - 1) ty = s.sh - 1;
        for (int64_t x = xa; x <= xb; ++x) {
            const int64_t xhalf = 2 * x - 159;
            int64_t tx = ((xhalf - xl) * s.sw) / (xr - xl);
            if (tx > s.sw - 1) tx = s.sw - 1;
            if (mirror) tx = s.sw - 1 - tx;
            int col = s.px[ty * s.stride + tx];
            if (col > 15) continue;
            if (by_depth) {
                const int dpx = S.depth[(Y >> 1) * kViewW + x];
                if (sky_only ? dpx != kSky : z >= dpx) continue;
            }
            int lv = (bright || sky_only) ? 100 : level;
            if (fog && kBayer[((Y & 3) << 2) | (x & 3)] < fog * 4) { col = S.f_low; lv = sky_level; }
            if (by_depth) sink.put(sink.ctx, int(x), int(Y), col, lv);
            else sink.put_z(sink.ctx, int(x), int(Y), col, lv, sky_only ? 65534 * 2 : int(z));
            ++drawn;
        }
    }
    return drawn;
}

// ------------------------------------------------------------------ icons
int icon_pixel(int64_t id, int x, int y, bool big) {
    if (id < 1 || id >= kPics) return -1;
    const Block& B = id < kBlocks ? g.blk[id] : g.pic[id - kBlocks];
    if (!B.set) return -1;
    if (big) { x >>= 1; y >>= 1; }
    if (x < 0 || x > 7 || y < 0 || y > 7) return -1;
    const bool top_part = y < 3;
    const int ti = top_part ? B.top : B.side;
    if (ti == kNoTex || !g.texset[ti]) return 6;
    int c = g.tex[ti][(top_part ? y + 2 : y) * 8 + x];
    if (c == 255) c = g.texmain[ti];
    if (!top_part && !flags_glows(B.flags)) c = g_icon_shade[c & 15];
    return c;
}

}  // namespace ember::console::vox
