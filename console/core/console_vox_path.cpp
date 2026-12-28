// console_vox_path.cpp - one shared walk field for the creatures of the block world (plan_BLOCK_GAME_FULL 4.5). path() runs a
// breadth-first search from a cell over the places a body can stand (two free cells over a solid one) within r columns, up one
// block and down three at a step, and keeps the distance of every place it reached. toward() then tells any creature standing in
// the field which neighbouring place is one step closer. Cost does not depend on how many creatures ask. Lit cells can count as
// walls (for creatures that fear light). Integer only and in a fixed order, so the same on every platform.
#include "console_vox_internal.hpp"

#include <cstddef>
#include <vector>

namespace ember::console::vox {

namespace {

constexpr int kYSpan = 48;

struct Field {
    bool valid = false;
    int64_t x0 = 0, z0 = 0;
    int w = 0, ybase = 0, wall = 0;
    std::vector<uint8_t> dist;   // 255 for not reached
};
Field F;

// the cell of a world place: -1 outside the world (or the window), else the raw byte. A place is a whole number that can be huge in an endless world.
inline int cell_of_place(int64_t x, int64_t y, int64_t z) { return int(world_cell(x, y, z)); }

// the shape of what stands in a cell (kShape*), 0 for air, a cube and the outside; an open door or a ladder (a leaf) leaves room to walk through its cell
inline int shape_no(int v) { return v > 0 && !is_air(v) && flags_boxes(mut().blk[v].flags) ? (mut().blk[v].flags >> kFlagShapeShift) & 63 : 0; }
inline bool leaf(int v) { const int s = shape_no(v); return s >= kShapeLeaf && s < kShapeLeaf + 4; }
bool free_cell(int64_t x, int64_t y, int64_t z) {
    const State& S = mut();
    if (y < 0 || cell_of_place(x, 0, z) < 0) return false;   // below the world, or no such column (outside the world, or its piece is not in the window)
    if (y >= S.sy) return true;
    const int v = cell_of_place(x, y, z);
    return is_air(v) || leaf(v);
}
// a low slab holds up a body inside its own cell, not on top of it; a stair does both
bool solid_floor(int64_t x, int64_t y, int64_t z) {
    const int v = cell_of_place(x, y, z);
    return v >= 0 && !is_air(v) && !liquid_id(v) && !leaf(v) && shape_no(v) != kShapeSlabLow;
}
bool half_floor(int64_t x, int64_t y, int64_t z) {
    const int v = cell_of_place(x, y, z), s = shape_no(v);
    return s == kShapeSlabLow || (s >= kShapeStairs && s < kShapeStairs + 4);
}
bool lit_wall(int64_t x, int64_t y, int64_t z, int wall) {
    if (wall == 0) return false;
    const State& S = mut();
    if (y >= S.sy) return false;
    const int v = cell_of_place(x, y, z);
    return v >= 0 && is_air(v) && ((v >> 3) & 15) >= wall;
}
bool standable(int64_t x, int64_t y, int64_t z, int wall) {
    return y >= 1 && ((free_cell(x, y, z) && solid_floor(x, y - 1, z)) || (half_floor(x, y, z) && free_cell(x, y + 2, z))) && free_cell(x, y + 1, z) && !lit_wall(x, y, z, wall) && !lit_wall(x, y + 1, z, wall);
}
// can a body at v walk to u (both standing places, next to each other)?
bool can_walk(int64_t vx, int vy, int64_t vz, int64_t ux, int uy, int64_t uz) {
    const int dy = uy - vy;
    if (dy == 0) return true;
    if (dy == 1) return free_cell(vx, vy + 2, vz);
    if (dy < 0 && dy >= -3) {
        for (int y = uy + 2; y <= vy + 1; ++y)
            if (!free_cell(ux, y, uz)) return false;
        return true;
    }
    return false;
}
inline int node(int64_t x, int y, int64_t z) { return int(((x - F.x0) * F.w + (z - F.z0)) * kYSpan + (y - F.ybase)); }
inline bool in_field(int64_t x, int y, int64_t z) {
    return F.valid && x >= F.x0 && x < F.x0 + F.w && z >= F.z0 && z < F.z0 + F.w && y >= F.ybase && y < F.ybase + kYSpan;
}
const int kDx[4] = {1, -1, 0, 0}, kDz[4] = {0, 0, 1, -1};

// The columns of the field as bits, worked out when the search first comes to one: bit i is the cell y = ybase - 1 + i. The search asks about a place some forty times (the four ways to it, five
// heights each, up to five cells a height), so a question has to be a bit of a word and not a look into the window. free_cell() and standable() above are what the bits say.
struct Col { uint64_t fr, st; };
std::vector<Col> g_cols;
std::vector<uint8_t> g_col_on;
uint8_t g_kind[128];       // of a block: 1 one can be in its cell (a leaf), 2 it holds up a body on top, 4 it holds up a body inside its own cell
const Col& column_bits(int64_t x, int64_t z) {
    const size_t i = size_t((x - F.x0) * F.w + (z - F.z0));
    Col& C = g_cols[i];
    if (g_col_on[i]) return C;
    g_col_on[i] = 1;
    C = {0, 0};
    const State& S = mut();
    int64_t px = x, pz = z;
    if (S.endless) { int a, b; if (!win_locate(x, z, &a, &b)) return C; px = a; pz = b; }
    else if (x < 0 || x >= S.sx || z < 0 || z >= S.sz) return C;
    const uint8_t* c = S.cells + (px * S.sz + pz) * S.sy;
    const int lo = F.ybase - 1;
    uint64_t fr = 0, fl = 0, hf = 0, lt = 0;
    for (int k = 0; k < 64; ++k) {
        const int y = lo + k;
        if (y < 0) continue;
        const uint64_t bit = uint64_t(1) << k;
        if (y >= S.sy) { fr |= bit; continue; }          // over the world: air
        const int v = c[y];
        if (v & 0x80) { fr |= bit; if (F.wall && ((v >> 3) & 15) >= F.wall) lt |= bit; continue; }
        const int q = g_kind[v];
        if (q & 1) fr |= bit;
        if (q & 2) fl |= bit;
        if (q & 4) hf |= bit;
    }
    C.fr = fr;
    C.st = ((fr & (fl << 1)) | (hf & (fr >> 2))) & (fr >> 1) & ~lt & ~(lt >> 1);
    if (lo < 1) C.st &= ~uint64_t(0) << (1 - lo);         // a body stands at y 1 or higher
    return C;
}

}  // namespace

void path_reset() {
    F.valid = false;
    std::vector<uint8_t>().swap(F.dist);
}

int64_t path(int64_t cell, int64_t r, int64_t* units) {
    *units = 1;
    const State& S = mut();
    F.valid = false;
    if (!S.cells) return -1;
    int64_t tx, ty, tz;
    if (S.endless) {
        if (!wide_decode(cell, &tx, &ty, &tz)) return -1;
    } else {
        if (cell < 0 || cell >= (int64_t(1) << 24)) return -1;
        tx = cell & 255; ty = (cell >> 8) & 255; tz = (cell >> 16) & 255;
        if (tx >= S.sx || tz >= S.sz) return -1;
    }
    if (ty >= S.sy) return -1;
    const int wall = int((r >> 8) & 15);
    r &= 255;
    if (r < 1) r = 1;
    if (r > 24) r = 24;
    int sy0 = int(ty);
    {   // the target may be in mid air: find a place to stand within three cells below
        int k = 0;
        while (k <= 3 && !standable(tx, sy0, tz, 0)) { --sy0; ++k; }
        if (k > 3) return 0;
    }
    F.x0 = tx - r;
    F.z0 = tz - r;
    F.w = 2 * int(r) + 1;
    F.ybase = sy0 - 24 < 0 ? 0 : sy0 - 24;
    F.wall = wall;
    F.dist.assign(size_t(F.w) * size_t(F.w) * kYSpan, 255);
    F.valid = true;
    std::vector<uint32_t> q;   // the place relative to the field: x | y << 8 | z << 16 (the field is at most 49 wide)
    q.reserve(4096);
    F.dist[size_t(node(tx, sy0, tz))] = 0;
    q.push_back(uint32_t(tx - F.x0) | uint32_t(sy0 - F.ybase) << 8 | uint32_t(tz - F.z0) << 16);
    g_cols.resize(size_t(F.w) * size_t(F.w));
    g_col_on.assign(size_t(F.w) * size_t(F.w), 0);
    for (int v = 0; v < 128; ++v) {
        const int s = shape_no(v);
        g_kind[v] = uint8_t((leaf(v) ? 1 : 0) | (!liquid_id(v) && !leaf(v) && s != kShapeSlabLow ? 2 : 0) | (s == kShapeSlabLow || (s >= kShapeStairs && s < kShapeStairs + 4) ? 4 : 0));
    }
    const int lo = F.ybase - 1;
    int64_t probes = 0;
    for (size_t h = 0; h < q.size(); ++h) {
        const int64_t ux = F.x0 + int64_t(q[h] & 255), uz = F.z0 + int64_t((q[h] >> 16) & 255);
        const int uy = F.ybase + int((q[h] >> 8) & 255);
        const int d = F.dist[size_t(node(ux, uy, uz))];
        if (d >= 254) continue;
        for (int k = 0; k < 4; ++k) {
            const int64_t vx = ux + kDx[k], vz = uz + kDz[k];
            if (vx < F.x0 || vx >= F.x0 + F.w || vz < F.z0 || vz >= F.z0 + F.w) continue;
            const Col& Cv = column_bits(vx, vz);
            const uint64_t ufree = column_bits(ux, uz).fr;
            for (int vy = uy - 1; vy <= uy + 3; ++vy) {
                if (vy < F.ybase || vy >= F.ybase + kYSpan) continue;
                ++probes;
                uint8_t& dv = F.dist[size_t(node(vx, vy, vz))];
                if (dv != 255) continue;
                if (((Cv.st >> (vy - lo)) & 1) == 0) continue;                                       // standable(vx, vy, vz, wall)
                if (vy == uy - 1) { if (((Cv.fr >> (vy + 2 - lo)) & 1) == 0) continue; }             // can_walk(v to u): one up needs the cell over the head
                else if (vy > uy) {                                                                  // one to three down: the way down is free
                    const uint64_t need = ((uint64_t(1) << (vy - uy)) - 1) << (uy + 2 - lo);
                    if ((ufree & need) != need) continue;
                }
                dv = uint8_t(d + 1);
                q.push_back(uint32_t(vx - F.x0) | uint32_t(vy - F.ybase) << 8 | uint32_t(vz - F.z0) << 16);
            }
        }
    }
    *units += int64_t(q.size()) * 4 + probes + int64_t(F.dist.size() >> 6);
    return int64_t(q.size());
}

int64_t toward(int64_t x, int64_t y, int64_t z, int64_t* units) {
    *units = 4;
    const State& S = mut();
    if (!F.valid || y < 0 || y > 255) return -1;
    if (!S.endless && (x < 0 || z < 0 || x > 255 || z > 255)) return -1;
    if (!in_field(x, int(y), z)) return -1;
    const int d = F.dist[size_t(node(x, int(y), z))];
    if (d == 255 || d == 0) return -1;
    int best = d;
    int64_t bx = 0, bz = 0;
    int by = 0;
    for (int k = 0; k < 4; ++k) {
        const int64_t ux = x + kDx[k], uz = z + kDz[k];
        for (int uy = int(y) + 1; uy >= int(y) - 3; --uy) {
            if (!in_field(ux, uy, uz)) continue;
            const int du = F.dist[size_t(node(ux, uy, uz))];
            if (du >= best) continue;
            if (!can_walk(x, int(y), z, ux, uy, uz)) continue;
            best = du; bx = ux; by = uy; bz = uz;
        }
    }
    if (best == d) return -1;
    if (S.endless) return wide_place(bx, by, bz);
    return bx | (int64_t(by) << 8) | (bz << 16);
}

}  // namespace ember::console::vox
