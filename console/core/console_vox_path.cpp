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
    int x0 = 0, z0 = 0, w = 0, ybase = 0, wall = 0;
    std::vector<uint8_t> dist;   // 255 for not reached
};
Field F;

bool free_cell(int x, int y, int z) {
    const State& S = mut();
    if (x < 0 || x >= S.sx || z < 0 || z >= S.sz || y < 0) return false;
    if (y >= S.sy) return true;
    return is_air(S.cells[(int64_t(x) * S.sz + z) * S.sy + y]);
}
bool solid_floor(int x, int y, int z) {
    const State& S = mut();
    if (x < 0 || x >= S.sx || z < 0 || z >= S.sz || y < 0 || y >= S.sy) return false;
    const int v = S.cells[(int64_t(x) * S.sz + z) * S.sy + y];
    return !is_air(v) && !liquid_id(v);
}
bool lit_wall(int x, int y, int z, int wall) {
    if (wall == 0) return false;
    const State& S = mut();
    if (y >= S.sy) return false;
    const int v = S.cells[(int64_t(x) * S.sz + z) * S.sy + y];
    return is_air(v) && ((v >> 3) & 15) >= wall;
}
bool standable(int x, int y, int z, int wall) {
    return y >= 1 && free_cell(x, y, z) && free_cell(x, y + 1, z) && solid_floor(x, y - 1, z) && !lit_wall(x, y, z, wall) && !lit_wall(x, y + 1, z, wall);
}
// can a body at v walk to u (both standing places, next to each other)?
bool can_walk(int vx, int vy, int vz, int ux, int uy, int uz) {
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
inline int node(int x, int y, int z) { return ((x - F.x0) * F.w + (z - F.z0)) * kYSpan + (y - F.ybase); }
inline bool in_field(int x, int y, int z) {
    return F.valid && x >= F.x0 && x < F.x0 + F.w && z >= F.z0 && z < F.z0 + F.w && y >= F.ybase && y < F.ybase + kYSpan;
}
const int kDx[4] = {1, -1, 0, 0}, kDz[4] = {0, 0, 1, -1};

}  // namespace

int64_t path(int64_t cell, int64_t r, int64_t* units) {
    *units = 1;
    const State& S = mut();
    F.valid = false;
    if (!S.cells || cell < 0 || cell >= (int64_t(1) << 24)) return -1;
    const int wall = int((r >> 8) & 15);
    r &= 255;
    if (r < 1) r = 1;
    if (r > 24) r = 24;
    const int tx = int(cell & 255), ty = int((cell >> 8) & 255), tz = int((cell >> 16) & 255);
    if (tx >= S.sx || tz >= S.sz || ty >= S.sy) return -1;
    int sy0 = ty;
    {   // the target may be in mid air: find a place to stand within three cells below
        int k = 0;
        while (k <= 3 && !standable(tx, sy0, tz, 0)) { --sy0; ++k; }
        if (k > 3) return 0;
    }
    F.x0 = tx - int(r);
    F.z0 = tz - int(r);
    F.w = 2 * int(r) + 1;
    F.ybase = sy0 - 24 < 0 ? 0 : sy0 - 24;
    F.wall = wall;
    F.dist.assign(size_t(F.w) * size_t(F.w) * kYSpan, 255);
    F.valid = true;
    std::vector<uint32_t> q;   // x | y << 8 | z << 16
    q.reserve(4096);
    F.dist[size_t(node(tx, sy0, tz))] = 0;
    q.push_back(uint32_t(tx) | uint32_t(sy0) << 8 | uint32_t(tz) << 16);
    int64_t probes = 0;
    for (size_t h = 0; h < q.size(); ++h) {
        const int ux = int(q[h] & 255), uy = int((q[h] >> 8) & 255), uz = int((q[h] >> 16) & 255);
        const int d = F.dist[size_t(node(ux, uy, uz))];
        if (d >= 254) continue;
        for (int k = 0; k < 4; ++k) {
            const int vx = ux + kDx[k], vz = uz + kDz[k];
            if (vx < F.x0 || vx >= F.x0 + F.w || vz < F.z0 || vz >= F.z0 + F.w) continue;
            for (int vy = uy - 1; vy <= uy + 3; ++vy) {
                if (vy < F.ybase || vy >= F.ybase + kYSpan) continue;
                ++probes;
                uint8_t& dv = F.dist[size_t(node(vx, vy, vz))];
                if (dv != 255) continue;
                if (!standable(vx, vy, vz, wall) || !can_walk(vx, vy, vz, ux, uy, uz)) continue;
                dv = uint8_t(d + 1);
                q.push_back(uint32_t(vx) | uint32_t(vy) << 8 | uint32_t(vz) << 16);
            }
        }
    }
    *units += int64_t(q.size()) * 4 + probes + int64_t(F.dist.size() >> 6);
    return int64_t(q.size());
}

int64_t toward(int64_t x, int64_t y, int64_t z, int64_t* units) {
    *units = 4;
    if (!F.valid || x < 0 || y < 0 || z < 0 || x > 255 || y > 255 || z > 255) return -1;
    if (!in_field(int(x), int(y), int(z))) return -1;
    const int d = F.dist[size_t(node(int(x), int(y), int(z)))];
    if (d == 255 || d == 0) return -1;
    int best = d, bx = 0, by = 0, bz = 0;
    for (int k = 0; k < 4; ++k) {
        const int ux = int(x) + kDx[k], uz = int(z) + kDz[k];
        for (int uy = int(y) + 1; uy >= int(y) - 3; --uy) {
            if (!in_field(ux, uy, uz)) continue;
            const int du = F.dist[size_t(node(ux, uy, uz))];
            if (du >= best) continue;
            if (!can_walk(int(x), int(y), int(z), ux, uy, uz)) continue;
            best = du; bx = ux; by = uy; bz = uz;
        }
    }
    if (best == d) return -1;
    return bx | (int64_t(by) << 8) | (int64_t(bz) << 16);
}

}  // namespace ember::console::vox
