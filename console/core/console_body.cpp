// console_body.cpp - see console_body.hpp. The rules are the ones the first slice kept in its cart (player.ember), moved here so the
// player, creatures, items and falling blocks all share one: a move is checked on the one plane of cells it enters, a blocked move
// stops flush against the wall, a block one step up is climbed by itself when the body has head room, and the world's sides, bottom
// and top are walls.
#include "console_body.hpp"
#include "console_vox_internal.hpp"
#include "console_vox_flow.hpp"

namespace ember::console::body {

namespace {

namespace vx = ember::console::vox;

constexpr int64_t kGrav = 64;          // 1/4,096 block a tick, each tick: a jump of 816 rises 1.27 blocks
constexpr int64_t kFallMax = 2032;     // the fastest fall, 0.5 block a tick
constexpr int64_t kWaterGrav = 16, kWaterFall = 224;
constexpr int64_t kPush = 110;         // running liquid carries a body 1.6 blocks a second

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
bool liquid_cell(int64_t x, int64_t y, int64_t z);
// is the place (1/4,096 block) in liquid? Running liquid by its height
bool liquid_at(int64_t x, int64_t yv, int64_t z) {
    const int64_t y = cell_of(yv);
    if (!liquid_cell(x, y, z)) return false;
    if (!vx::flow_on()) return true;
    return ((yv - y * 4096) >> 9) < (vx::flow_level(x, y, z) & 15);
}
bool liquid_cell(int64_t x, int64_t y, int64_t z) {
    const vx::State& S = vx::state();
    if (S.endless) {
        const int64_t w = vx::world_cell(x, y, z);
        return w >= 0 && !vx::is_air(int(w)) && (S.blk[w].flags & vx::kFlagLiquid) != 0;
    }
    if (x < 0 || x >= S.sx || z < 0 || z >= S.sz || y < 0 || y >= S.sy) return false;
    const int v = S.cells[(x * S.sz + z) * S.sy + y];
    return !vx::is_air(v) && (S.blk[v].flags & vx::kFlagLiquid) != 0;
}

// ---- the boxes a body meets ----
// Everything solid is a box in 1/4,096 block, lo up to but not with hi: a whole cell for a cube (and for the outside of the world), the one or two boxes of a shape (vox::kShapes) for a
// shaped block. each_box calls f(lo, hi) for every box that has a point in the space from a to b (both ends counted); f returns true to stop.
template <class F>
bool each_box(const int64_t a[3], const int64_t b[3], F f) {
    const vx::State& S = vx::state();
    for (int64_t x = cell_of(a[0]); x <= cell_of(b[0]); ++x)
        for (int64_t y = cell_of(a[1]); y <= cell_of(b[1]); ++y)
            for (int64_t z = cell_of(a[2]); z <= cell_of(b[2]); ++z) {
                if (!solid(x, y, z)) continue;
                const int64_t c[3] = {x * 4096, y * 4096, z * 4096};
                const vx::Shape* sh = nullptr;
                if (S.boxes_on) { const int64_t w = vx::world_cell(x, y, z); if (w > 0 && w < 128 && vx::flags_boxes(S.blk[w].flags)) sh = &vx::shape_of(S.blk[w].flags); }
                for (int k = 0; k < (sh ? sh->n : 1); ++k) {
                    int64_t lo[3], hi[3];
                    bool in = true;
                    for (int i = 0; i < 3; ++i) {
                        lo[i] = c[i] + (sh ? sh->box[k].lo[i] * 256 : 0);
                        hi[i] = c[i] + (sh ? sh->box[k].hi[i] * 256 : 4096);
                        in = in && lo[i] <= b[i] && hi[i] > a[i];
                    }
                    if (in && f(lo, hi)) return true;
                }
            }
    return false;
}
bool free_box(const Body& b, int64_t x, int64_t y, int64_t z) {
    const int64_t lo[3] = {x - b.hw, y, z - b.hw}, hi[3] = {x + b.hw, y + b.hh - 1, z + b.hw};
    return !each_box(lo, hi, [](const int64_t*, const int64_t*) { return true; });
}
// A move of `v` along the axis: the plane of the nearest box the body's front enters on the way, false when the way is free. A box the body stands in already does not hold it: it can always leave.
// `top`: the highest top of the boxes that are in the way of the whole step (what a climb must get over).
bool blocked(const Body& b, int axis, int64_t v, int64_t* plane, int64_t* top) {
    int64_t lo[3] = {b.x - b.hw, b.y, b.z - b.hw}, hi[3] = {b.x + b.hw, b.y + b.hh - 1, b.z + b.hw};
    const int64_t front = v > 0 ? hi[axis] : lo[axis];
    if (!vx::state().boxes_on && cell_of(front) == cell_of(front + v)) return false;   // whole cells only: nothing new is entered
    if (v > 0) { lo[axis] = front + 1; hi[axis] = front + v; } else { hi[axis] = front - 1; lo[axis] = front + v; }
    bool any = false;
    each_box(lo, hi, [&](const int64_t* l, const int64_t* h) {
        const int64_t p = v > 0 ? l[axis] : h[axis];
        if (v > 0 ? p <= front : p > front) return false;   // the front is in this box already
        if (!any || (v > 0 ? p < *plane : p > *plane)) *plane = p;
        if (top && (!any || h[1] > *top)) *top = h[1];
        any = true;
        return false;
    });
    return any;
}
bool supported(const Body& b, int64_t x, int64_t y, int64_t z) {
    for (int k = 0; k < 4; ++k) {   // something under one of the four corners, at most half a block down (the next step of a stair is no edge)
        const int64_t cx = (k & 1) ? x + b.hw : x - b.hw, cz = (k & 2) ? z + b.hw : z - b.hw;
        const int64_t lo[3] = {cx, vx::state().boxes_on ? y - 2048 : y - 1, cz}, hi[3] = {cx, y - 1, cz};
        if (each_box(lo, hi, [](const int64_t*, const int64_t*) { return true; })) return true;
    }
    return false;
}
// up onto what is in the way: at most one block, exactly as high as it stands (half a block for a slab, twice half a block for a stair)
bool try_step(Body& b, int64_t nx, int64_t nz, bool wet, int64_t top) {
    if (!(b.flags & kStepsUp) || !b.ground || wet || top > b.y + 4096) return false;
    const int64_t ny = top;
    if (free_box(b, b.x, ny, b.z) && free_box(b, nx, ny, nz)) {
        b.x = nx; b.z = nz; b.y = ny;
        return true;
    }
    return false;
}

}  // namespace

void reset() {
    for (Body& b : g_b) b = Body();
}

bool set(int64_t i, int64_t x, int64_t y, int64_t z) {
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

bool size(int64_t i, int64_t w, int64_t h, int64_t flags) {
    if (i < 0 || i >= kMax || w < 1 || w > 1024 || h < 1 || h > 2048) return false;
    Body& b = g_b[i];
    b.used = true;
    b.hw = w * 8;
    b.hh = h * 16;
    b.flags = int(flags & 63);
    return true;
}

bool vel(int64_t i, int64_t vx_, int64_t vy_, int64_t vz_) {
    if (i < 0 || i >= kMax) return false;
    Body& b = g_b[i];
    auto cl = [](int64_t v) { return v < -4095 ? int64_t(-4095) : (v > 4095 ? int64_t(4095) : v); };
    b.vx = cl(vx_); b.vy = cl(vy_); b.vz = cl(vz_);
    return true;
}

int64_t step(int64_t i) {
    if (i < 0 || i >= kMax || !vx::state().cells) return -1;
    Body& b = g_b[i];
    int bits = 0;
    const bool was_ground = b.ground;
    const int64_t eye = b.y + (b.hh * 113) / 128;
    const bool wet = liquid_at(cell_of(b.x), b.y + 640, cell_of(b.z));
    const bool eyes = liquid_at(cell_of(b.x), eye, cell_of(b.z));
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
    const int64_t own_x = b.vx, own_z = b.vz;
    if ((b.flags & kCarried) && vx::flow_on()) {   // running liquid at the feet pushes the way it runs
        const int lv = vx::flow_level(cell_of(b.x), cell_of(b.y + 256), cell_of(b.z)), way = (lv >> 8) & 15;
        if (way != 0) {
            static const int8_t dx[9] = {0, 0, 5, 7, 5, 0, -5, -7, -5}, dz[9] = {0, 7, 5, 0, -5, -7, -5, 0, 5};
            b.vx += dx[way] * kPush / 7; b.vz += dz[way] * kPush / 7;
        }
    }
    // x
    if (b.vx != 0) {
        const int64_t nx = b.x + b.vx;
        int64_t plane = 0, top = 0;
        if (blocked(b, 0, b.vx, &plane, &top)) {
            if (try_step(b, nx, b.z, wet, top)) bits |= kSteppedUp;
            else { b.x = b.vx > 0 ? plane - b.hw - 1 : plane + b.hw; b.vx = 0; bits |= kHitX; }
        } else if (!(careful && !supported(b, nx, b.y, b.z))) {
            b.x = nx;
        }
    }
    // z
    if (b.vz != 0) {
        const int64_t nz = b.z + b.vz;
        int64_t plane = 0, top = 0;
        if (blocked(b, 2, b.vz, &plane, &top)) {
            if (try_step(b, b.x, nz, wet, top)) bits |= kSteppedUp;
            else { b.z = b.vz > 0 ? plane - b.hw - 1 : plane + b.hw; b.vz = 0; bits |= kHitZ; }
        } else if (!(careful && !supported(b, b.x, b.y, nz))) {
            b.z = nz;
        }
    }
    if (b.flags & kCarried) { if (b.vx != 0) b.vx = own_x; if (b.vz != 0) b.vz = own_z; }   // (the push is the water's, not the body's)
    // y
    b.ground = false;
    if (b.vy != 0) {
        int64_t plane = 0;
        if (!blocked(b, 1, b.vy, &plane, nullptr)) b.y += b.vy;
        else if (b.vy > 0) { b.y = plane - b.hh; b.vy = 0; bits |= kHitHead; }
        else { b.y = plane; b.vy = 0; b.ground = true; }
    }
    // a body at rest on the floor stays "on ground" (nothing moved it down this tick)
    if (!b.ground && b.vy == 0) {
        const int64_t under[3] = {b.x, b.y - 1, b.z};
        if (each_box(under, under, [&](const int64_t*, const int64_t* h) { return h[1] == b.y; })) b.ground = true;
    }
    if (b.ground) bits |= kOnGround;
    const bool wet2 = liquid_at(cell_of(b.x), b.y + 640, cell_of(b.z));
    if (wet2) bits |= kWet;
    if (liquid_at(cell_of(b.x), b.y + (b.hh * 113) / 128, cell_of(b.z))) bits |= kEyesWet;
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

int64_t get(int64_t i, int64_t what) {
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
