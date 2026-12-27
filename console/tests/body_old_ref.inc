// console_body.cpp - see console_body.hpp. The rules are the ones the first slice kept in its cart (player.ember), moved here so the
// player, creatures, items and falling blocks all share one: a move is checked on the one plane of cells it enters, a blocked move
// stops flush against the wall, a block one step up is climbed by itself when the body has head room, and the world's sides, bottom
// and top are walls.
#include "console_body.hpp"
#include "console_vox_internal.hpp"

namespace ember::console::body_old {
using namespace ember::console::body;

namespace {

namespace vx = ember::console::vox;

constexpr int64_t kGrav = 64;          // 1/4,096 block a tick, each tick: a jump of 816 rises 1.27 blocks
constexpr int64_t kFallMax = 2032;     // the fastest fall, 0.5 block a tick
constexpr int64_t kWaterGrav = 16, kWaterFall = 224;

struct Body {
    bool used = false;
    int64_t x = 0, y = 0, z = 0, vx = 0, vy = 0, vz = 0;
    int64_t hw = 1228, hh = 6944;      // half width and height (0.6 x 1.7 blocks)
    int flags = 0;
    bool ground = false;
    int64_t peak = 0;
};
Body g_b[kMax];

inline int64_t cell_of(int64_t v) { return vx::fl_shr(v, 12); }

// a cell the body cannot enter: a block that is not liquid; the sides, bottom and top of the world
bool solid(int64_t x, int64_t y, int64_t z) {
    const vx::State& S = vx::state();
    if (S.endless) {   // a piece that is not in the window is a wall: nobody walks into land that is not made
        const int64_t w = vx::world_cell(x, y, z);
        if (w < 0) return true;
        return !vx::is_air(int(w)) && !(S.blk[w].flags & vx::kFlagLiquid);
    }
    if (x < 0 || x >= S.sx || z < 0 || z >= S.sz || y < 0 || y >= S.sy) return true;
    const int v = S.cells[(x * S.sz + z) * S.sy + y];
    return !vx::is_air(v) && !(S.blk[v].flags & vx::kFlagLiquid);
}
bool liquid_at(int64_t x, int64_t y, int64_t z) {
    const vx::State& S = vx::state();
    if (S.endless) {
        const int64_t w = vx::world_cell(x, y, z);
        return w >= 0 && !vx::is_air(int(w)) && (S.blk[w].flags & vx::kFlagLiquid) != 0;
    }
    if (x < 0 || x >= S.sx || z < 0 || z >= S.sz || y < 0 || y >= S.sy) return false;
    const int v = S.cells[(x * S.sz + z) * S.sy + y];
    return !vx::is_air(v) && (S.blk[v].flags & vx::kFlagLiquid) != 0;
}

bool free_box(const Body& b, int64_t x, int64_t y, int64_t z) {
    for (int64_t a = cell_of(x - b.hw); a <= cell_of(x + b.hw); ++a)
        for (int64_t c = cell_of(y); c <= cell_of(y + b.hh - 1); ++c)
            for (int64_t d = cell_of(z - b.hw); d <= cell_of(z + b.hw); ++d)
                if (solid(a, c, d)) return false;
    return true;
}
bool slab_x(const Body& b, int64_t ex, int64_t y, int64_t z) {
    for (int64_t c = cell_of(y); c <= cell_of(y + b.hh - 1); ++c)
        for (int64_t d = cell_of(z - b.hw); d <= cell_of(z + b.hw); ++d)
            if (solid(ex, c, d)) return true;
    return false;
}
bool slab_z(const Body& b, int64_t ez, int64_t x, int64_t y) {
    for (int64_t c = cell_of(y); c <= cell_of(y + b.hh - 1); ++c)
        for (int64_t a = cell_of(x - b.hw); a <= cell_of(x + b.hw); ++a)
            if (solid(a, c, ez)) return true;
    return false;
}
bool slab_y(const Body& b, int64_t ey, int64_t x, int64_t z) {
    for (int64_t a = cell_of(x - b.hw); a <= cell_of(x + b.hw); ++a)
        for (int64_t d = cell_of(z - b.hw); d <= cell_of(z + b.hw); ++d)
            if (solid(a, ey, d)) return true;
    return false;
}
bool supported(const Body& b, int64_t x, int64_t y, int64_t z) {
    const int64_t cy = cell_of(y - 1);
    return solid(cell_of(x - b.hw), cy, cell_of(z - b.hw)) || solid(cell_of(x + b.hw), cy, cell_of(z - b.hw)) ||
           solid(cell_of(x - b.hw), cy, cell_of(z + b.hw)) || solid(cell_of(x + b.hw), cy, cell_of(z + b.hw));
}
bool try_step(Body& b, int64_t nx, int64_t nz, bool wet) {
    if (!(b.flags & kStepsUp) || !b.ground || wet) return false;
    const int64_t ny = (cell_of(b.y) + 1) * 4096;
    if (free_box(b, b.x, ny, b.z) && free_box(b, nx, ny, nz)) {
        b.x = nx; b.z = nz; b.y = ny;
        return true;
    }
    return false;
}

}  // namespace

void oreset() {
    for (Body& b : g_b) b = Body();
}

bool oset(int64_t i, int64_t x, int64_t y, int64_t z) {
    if (i < 0 || i >= kMax) return false;
    const vx::State& S = vx::state();
    Body& b = g_b[i];
    b.used = true;
    // keep the scaled positions inside int64 (the world clamps them far tighter below)
    constexpr int64_t kLim = int64_t(1) << 56;
    auto cl = [](int64_t v) { return v < -kLim ? -kLim : (v > kLim ? kLim : v); };
    int64_t X = cl(x) * 16, Y = cl(y) * 16, Z = cl(z) * 16;
    if (S.cells) {
        const int64_t lox = b.hw + 1, hix = int64_t(S.sx) * 4096 - b.hw - 2;
        const int64_t loz = b.hw + 1, hiz = int64_t(S.sz) * 4096 - b.hw - 2;
        if (!S.endless) {   // the window has no wall; the numbers stay inside 2^56 above
            X = X < lox ? lox : (X > hix ? hix : X);
            Z = Z < loz ? loz : (Z > hiz ? hiz : Z);
        }
        const int64_t hiy = int64_t(S.sy) * 4096 - b.hh - 1;
        Y = Y < 0 ? 0 : (Y > hiy ? hiy : Y);
    }
    b.x = X; b.y = Y; b.z = Z;
    b.vx = b.vy = b.vz = 0;
    b.ground = false;
    b.peak = Y;
    return true;
}

bool osize(int64_t i, int64_t w, int64_t h, int64_t flags) {
    if (i < 0 || i >= kMax || w < 1 || w > 1024 || h < 1 || h > 2048) return false;
    Body& b = g_b[i];
    b.used = true;
    b.hw = w * 8;
    b.hh = h * 16;
    b.flags = int(flags & 31);
    return true;
}

bool ovel(int64_t i, int64_t vx_, int64_t vy_, int64_t vz_) {
    if (i < 0 || i >= kMax) return false;
    Body& b = g_b[i];
    auto cl = [](int64_t v) { return v < -4095 ? int64_t(-4095) : (v > 4095 ? int64_t(4095) : v); };
    b.vx = cl(vx_); b.vy = cl(vy_); b.vz = cl(vz_);
    return true;
}

int64_t ostep(int64_t i) {
    if (i < 0 || i >= kMax || !vx::state().cells) return -1;
    Body& b = g_b[i];
    int bits = 0;
    const bool was_ground = b.ground;
    const int64_t eye = b.y + (b.hh * 113) / 128;
    const bool wet = liquid_at(cell_of(b.x), cell_of(b.y + 640), cell_of(b.z));
    const bool eyes = liquid_at(cell_of(b.x), cell_of(eye), cell_of(b.z));
    // weight
    if (!(b.flags & kNoWeight)) {
        if (wet) {
            b.vy -= kWaterGrav;
            if (b.vy < -kWaterFall) b.vy = -kWaterFall;
            if ((b.flags & kFloats) && eyes) { b.vy += 48; if (b.vy > 96) b.vy = 96; }
        } else {
            b.vy -= kGrav;
            if (b.vy < -kFallMax) b.vy = -kFallMax;
        }
    }
    const bool careful = (b.flags & kCareful) != 0 && was_ground;
    // x
    if (b.vx != 0) {
        const int64_t nx = b.x + b.vx;
        const int64_t oe = cell_of(b.vx > 0 ? b.x + b.hw : b.x - b.hw), ne = cell_of(b.vx > 0 ? nx + b.hw : nx - b.hw);
        if (ne != oe && slab_x(b, ne, b.y, b.z)) {
            if (try_step(b, nx, b.z, wet)) bits |= kSteppedUp;
            else { b.x = b.vx > 0 ? ne * 4096 - b.hw - 1 : (ne + 1) * 4096 + b.hw; b.vx = 0; bits |= kHitX; }
        } else if (!(careful && !supported(b, nx, b.y, b.z))) {
            b.x = nx;
        }
    }
    // z
    if (b.vz != 0) {
        const int64_t nz = b.z + b.vz;
        const int64_t oe = cell_of(b.vz > 0 ? b.z + b.hw : b.z - b.hw), ne = cell_of(b.vz > 0 ? nz + b.hw : nz - b.hw);
        if (ne != oe && slab_z(b, ne, b.x, b.y)) {
            if (try_step(b, b.x, nz, wet)) bits |= kSteppedUp;
            else { b.z = b.vz > 0 ? ne * 4096 - b.hw - 1 : (ne + 1) * 4096 + b.hw; b.vz = 0; bits |= kHitZ; }
        } else if (!(careful && !supported(b, b.x, b.y, nz))) {
            b.z = nz;
        }
    }
    // y
    b.ground = false;
    if (b.vy != 0) {
        const int64_t ny = b.y + b.vy;
        if (b.vy > 0) {
            const int64_t ne = cell_of(ny + b.hh - 1);
            if (ne != cell_of(b.y + b.hh - 1) && slab_y(b, ne, b.x, b.z)) { b.y = ne * 4096 - b.hh; b.vy = 0; bits |= kHitHead; }
            else b.y = ny;
        } else {
            const int64_t ne = cell_of(ny);
            if (ne != cell_of(b.y) && slab_y(b, ne, b.x, b.z)) { b.y = (ne + 1) * 4096; b.vy = 0; b.ground = true; }
            else b.y = ny;
        }
    }
    // a body at rest on the floor stays "on ground" (nothing moved it down this tick)
    if (!b.ground && b.vy == 0 && solid(cell_of(b.x), cell_of(b.y - 1), cell_of(b.z)) && (b.y & 4095) == 0) b.ground = true;
    if (b.ground) bits |= kOnGround;
    const bool wet2 = liquid_at(cell_of(b.x), cell_of(b.y + 640), cell_of(b.z));
    if (wet2) bits |= kWet;
    if (liquid_at(cell_of(b.x), cell_of(b.y + (b.hh * 113) / 128), cell_of(b.z))) bits |= kEyesWet;
    // falling: the height since the highest point of the flight, on the tick the body lands
    if (b.ground) {
        if (!was_ground && !wet2) {
            const int64_t q = (b.peak - b.y) >> 10;
            if (q > 0) bits |= int(q > 4000 ? 4000 : q) << 8;
        }
        b.peak = b.y;
    } else if (wet2) {
        b.peak = b.y;
    } else if (b.y > b.peak) {
        b.peak = b.y;
    }
    return bits;
}

int64_t oget(int64_t i, int64_t what) {
    if (i < 0 || i >= kMax) return 0;
    const Body& b = g_b[i];
    switch (what) {
        case 0: return b.x >> 4;
        case 1: return b.y >> 4;
        case 2: return b.z >> 4;
        case 3: return b.vx;
        case 4: return b.vy;
        case 5: return b.vz;
        case 6: return vx::state().cells ? vx::get(cell_of(b.x), cell_of(b.y - 1), cell_of(b.z)) : 0;
        case 7: return b.ground ? 1 : 0;
        default: return 0;
    }
}

}  // namespace ember::console::body
