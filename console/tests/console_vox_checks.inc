// console_vox_checks.inc - section "vox" of console_headless_test (plan_BLOCK_GAME.md 5.1): the block renderer's natives
// against a plain reference renderer, hand-made scenes, the budget trap, hot swap, reset and the bench cart's golden frames.
// Included by console_headless_test.cpp after its harness, so it runs natively on the interpreter and the JIT, under node
// on wasm and wasm2js, and under QEMU. The `--write-vox-golden` flag writes console/tests/vox_golden.txt.
#include "../core/console_vox.hpp"
#include "../core/console_vox_gpu.hpp"
#include "console_vox_ref.hpp"

namespace vx = ember::console::vox;

namespace voxtest {

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed * 2685821657736338717ull + 88172645463325252ull) {}
    uint64_t next() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }
    int64_t range(int64_t lo, int64_t hi) { return lo + int64_t(next() % uint64_t(hi - lo + 1)); }
};

inline int64_t cellv(int64_t x, int64_t y, int64_t z) { return x | (y << 8) | (z << 16); }

struct Api {   // the calls a cart makes, without the budget
    int64_t u = 0;
    bool bad = false;
    int64_t set(int64_t x, int64_t y, int64_t z, int64_t id) { return vx::set(x, y, z, id, &u, &bad); }
    int64_t box(int64_t a, int64_t b, int64_t id, int64_t over) { return vx::box(a, b, id, over, &u, &bad); }
    int64_t ball(int64_t c, int64_t r, int64_t id, int64_t over) { return vx::ball(c, r, id, over, &u, &bad); }
    int64_t world(int64_t sx, int64_t sy, int64_t sz) { return vx::new_world(sx, sy, sz, &u); }
    void block(int64_t id, int64_t side, int64_t top, int64_t flags) { vx::set_block(id, side, top, flags, &u); }
};

static void tex_fill(int t, const uint8_t* art) { vx::set_texture(t, art); }
static void lit_all() { int64_t u = 0; while (!vx::relight(&u)) {} }

// Textures 0..15: 0 plain FROST, 1 two-tone, 2 holes, 3 flat colour 13 (glow), 4 water, 5..: random patterns
static void looks() {
    Api a;
    Rng r(7);
    for (int t = 0; t < 40; ++t) {
        uint8_t art[64];
        for (int i = 0; i < 64; ++i) {
            int c = 1 + int(r.next() % 15);
            if (c == 8 || c == 9) c = 12;       // the main colours the plan allows
            if (t % 5 == 0 && r.next() % 3 == 0) c = 255;   // holes
            art[i] = uint8_t(c);
        }
        if (t == 39) for (int i = 0; i < 64; ++i) art[i] = 7;
        tex_fill(t, art);
    }
    // blocks 1..11: plain, plain, plain, plain, water (liquid), plain, leaves (holes), glow, plain, glow, no-target
    a.block(1, 1, 2, 0);
    a.block(2, 3, 3, 0);
    a.block(3, 6, 7, 0);
    a.block(4, 11, 12, 0);
    a.block(5, 13, 13, vx::kFlagLiquid);
    a.block(6, 16, 17, 0);
    a.block(7, 5, 10, vx::kFlagHoles);
    a.block(8, 20, 21, vx::kFlagGlow);
    a.block(9, 22, 23, 0);
    a.block(10, 25, 26, vx::kFlagGlow | (13 << vx::kFlagEmitShift));   // a lamp: glows and gives light 13
    a.block(11, 27, 28, vx::kFlagNoTarget | vx::kFlagHoles);
    // 12 has no texture at all (draws MIST); 13 uses unset textures
    a.block(13, 90, 91, 0);
}

static void make_world(int which, uint64_t seed) {
    Api a;
    Rng r(seed);
    const int sizes[3][3] = {{128, 48, 128}, {64, 32, 80}, {33, 17, 19}};
    a.world(sizes[which][0], sizes[which][1], sizes[which][2]);
    const int sx = sizes[which][0], sy = sizes[which][1], sz = sizes[which][2];
    const int base = which == 2 ? 4 : 8;
    for (int x = 0; x < sx; ++x)
        for (int z = 0; z < sz; ++z) {
            int h = base + int(r.next() % uint64_t(sy / 3));
            if ((x / 5 + z / 7) % 4 == 0) h += 3;
            if (h > sy - 2) h = sy - 2;
            a.box(cellv(x, 0, z), cellv(x, h - 1, z), 1 + int((x + z) % 3), -1);
            if (h < base + 3) a.box(cellv(x, h, z), cellv(x, base + 3, z), 5, -1);
        }
    for (int i = 0; i < sx * sz / 12; ++i) {   // scatter: every block id, holes, glow, no-target, caves
        const int id = 1 + int(r.next() % 13);
        a.set(r.range(0, sx - 1), r.range(0, sy - 1), r.range(0, sz - 1), id);
    }
    for (int i = 0; i < 12; ++i) a.ball(cellv(r.range(0, sx - 1), r.range(2, sy / 2), r.range(0, sz - 1)), r.range(4, 40), 0, -1);
    for (int i = 0; i < 6; ++i) a.ball(cellv(r.range(0, sx - 1), r.range(2, sy / 2), r.range(0, sz - 1)), r.range(4, 24), 5, 0);
}

static void random_pose(Rng& r, int sx, int sy, int sz) {
    vx::set_cam(r.range(-300, int64_t(sx) * 256 + 300), r.range(-300, int64_t(sy) * 256 + 300), r.range(-300, int64_t(sz) * 256 + 300));
    vx::set_look(r.range(-5000, 9000), r.range(-1200, 1200), (r.next() % 3 == 0) ? 16 : r.range(3, 40), int64_t(r.next() & 1) | (int64_t(r.next() % 3) << 4));
    vx::set_sky(int64_t(r.next() & 15), int64_t(r.next() & 15), r.range(-1, 16), r.range(0, 12 * 256));
    if (r.next() % 3 == 0) vx::set_mark(-1, 0, 7);
    else vx::set_mark(cellv(r.range(0, sx - 1), r.range(0, sy - 1), r.range(0, sz - 1)), r.range(0, 9), int64_t(r.next() & 15));
}

// ---- 1. helpers ----
static void sec_helpers() {
    // floor shifts, with negative values, against floor division
    bool ok = true;
    for (int64_t v : {int64_t(0), int64_t(1), int64_t(-1), int64_t(7), int64_t(-7), int64_t(-8), int64_t(-9), int64_t(16383), int64_t(-16384),
                      int64_t(-16385), int64_t(1) << 40, -(int64_t(1) << 40), -(int64_t(1) << 40) - 1})
        for (int n = 0; n <= 20; ++n) {
            const int64_t d = int64_t(1) << n;
            int64_t q = v / d;
            if (v % d != 0 && v < 0) --q;
            if (vx::fl_shr(v, n) != q) ok = false;
        }
    check(ok, "vox: fl_shr is floor(v / 2^n) for negative values too");
    ok = true;
    for (uint64_t n : {uint64_t(0), uint64_t(1), uint64_t(2), uint64_t(3), uint64_t(4), uint64_t(15), uint64_t(16), uint64_t(17), uint64_t(65535),
                       uint64_t(65536), uint64_t(1) << 40, (uint64_t(1) << 40) - 1, (uint64_t(1) << 62) + 12345, uint64_t(0x7fffffffffffffffull)}) {
        const int64_t r = vx::isqrt(n);
        if (uint64_t(r) * uint64_t(r) > n || (uint64_t(r) + 1) * (uint64_t(r) + 1) <= n) ok = false;
        if (r != refvox::isqrt_ref(n) && n < (uint64_t(1) << 52)) ok = false;
    }
    for (uint64_t n = 0; n < 5000; ++n)
        if (vx::isqrt(n * 977) != refvox::isqrt_ref(n * 977)) ok = false;
    check(ok, "vox: isqrt is floor(sqrt(n))");
    ok = true;
    for (int a = 0; a < 4096; ++a) {
        const double s = std::sin(a * 3.14159265358979323846 / 2048.0);
        if (std::llabs(int64_t(vx::sinq(a)) - std::llround(s * 16384.0)) > 1) ok = false;
        if (vx::sinq(a) != vx::sinq(a + 4096) || vx::sinq(a) != vx::sinq(a - 4096)) ok = false;
        if (vx::cosq(a) != vx::sinq(a + 1024)) ok = false;
        if (vx::sinq(a + 2048) != -vx::sinq(a)) ok = false;
    }
    check(ok && vx::sinq(0) == 0 && vx::sinq(1024) == 16384 && vx::sinq(3072) == -16384 && vx::cosq(0) == 16384, "vox: the sine table (4,096 steps, Q14) agrees with libm within 1 and is exact on the axes");
    // the shade table darkens along its ramps
    ok = true;
    for (int c = 0; c < 16; ++c) {
        if (vx::kShade[0][c] != c) ok = false;
        for (int l = 1; l < 5; ++l) ok = ok && vx::kShade[l][c] == refvox::darken(c, l);
    }
    check(ok, "vox: kShade[l][c] is c darkened l times (greys, fires, TIDE to STEEL)");
    // the crack ranks are a permutation of 0..63
    bool seen[64] = {};
    for (int i = 0; i < 64; ++i) seen[vx::kCrackRank[i] & 63] = true;
    bool perm = true;
    for (bool s : seen) perm = perm && s;
    check(perm, "vox: the crack order is a permutation of the 64 texels");
}

// ---- 2. vox_draw equals the plain reference ----
static void sec_reference() {
#ifdef __EMSCRIPTEN__
    const int poses = 24;
#else
    const int poses = 510;
#endif
    long bad = 0, drawn = 0, steps_total = 0, units_total = 0;
    std::string first;
    static uint8_t cb[vx::kRays], gl[vx::kRays];
    static refvox::Out ro;
    for (int w = 0; w < 3; ++w) {
        looks();
        make_world(w, 100 + uint64_t(w));
        lit_all();
        Rng r(1000 + uint64_t(w));
        const vx::State& S = vx::state();
        for (int i = 0; i < poses / 3; ++i) {
            random_pose(r, S.sx, S.sy, S.sz);
            vx::DrawResult dr;
            vx::draw(cb, gl, &dr);
            refvox::draw_ref(S, &ro);
            ++drawn;
            steps_total += dr.steps;
            units_total += dr.units;
            bool same = dr.ok && dr.steps == ro.steps && dr.lookups == ro.lookups && dr.units == ro.units;
            int where = -1;
            for (int p = 0; p < vx::kRays && same; ++p)
                if (cb[p] != ro.cb[p] || gl[p] != ro.glow[p] || S.depth[p] != ro.depth[p]) { same = false; where = p; }
            if (!same) {
                ++bad;
                if (first.empty()) {
                    char b[200];
                    std::snprintf(b, sizeof b, "world %d pose %d pixel %d: core %d/%d/%d ref %d/%d/%d, steps %lld/%lld", w, i, where,
                                  where >= 0 ? cb[where] : -1, where >= 0 ? gl[where] : -1, where >= 0 ? S.depth[where] : -1,
                                  where >= 0 ? ro.cb[where] : -1, where >= 0 ? ro.glow[where] : -1, where >= 0 ? ro.depth[where] : -1,
                                  (long long)dr.steps, (long long)ro.steps);
                    first = b;
                }
            }
        }
    }
    check(bad == 0, "vox: vox_draw equals the plain reference (colours, glow, depth, steps, lookups, units) on " + std::to_string(drawn) +
                        " random poses in three worlds" + (bad ? ": " + first : std::string()));
    check(steps_total > 0 && units_total / drawn > 15000, "vox: the poses really cast rays (mean units a draw " + std::to_string(units_total / (drawn ? drawn : 1)) + ")");
}

// ---- 3. view distance ----
static void sec_distance() {
    looks();
    Api a;
    a.world(64, 32, 64);
    a.box(cellv(0, 0, 0), cellv(63, 3, 63), 1, -1);   // a floor so the rays do not all see the sky
    // block 14: a glowing block of one colour, so its pixels cannot be mistaken for anything else
    uint8_t art[64];
    for (int i = 0; i < 64; ++i) art[i] = 13;
    vx::set_texture(60, art);
    a.block(14, 60, 60, vx::kFlagGlow);
    static uint8_t cb[vx::kRays], gl[vx::kRays], cb0[vx::kRays], gl0[vx::kRays];
    int seen_near = 0, seen_far = 0, headings = 0, no_cell = 0;
    for (int h = 0; h < 64; ++h) {
        const int64_t yaw = h * 64 + 13;   // 64 headings, none on an axis
        vx::set_cam(32 * 256 + 128, 6 * 256 + 128, 32 * 256 + 128);
        vx::set_look(yaw, 0, 16, 0);
        vx::set_sky(6, 7, 0, 0);
        vx::set_mark(-1, 0, 7);
        const double s = std::sin(yaw * 3.14159265358979323846 / 2048.0), c = std::cos(yaw * 3.14159265358979323846 / 2048.0);
        vx::DrawResult dr;
        vx::draw(cb0, gl0, &dr);
        // the visible cell holds the heading's point at 15.6 blocks; the hidden one is the first cell past 16.9 blocks whose
        // nearest point to the eye is over 16.05 away, so no ray can reach it inside the view distance
        auto cell_near = [&](int64_t x, int64_t z) {
            const double nx = std::max(double(x) - 32.5, std::max(0.0, 32.5 - double(x + 1))), nz = std::max(double(z) - 32.5, std::max(0.0, 32.5 - double(z + 1)));
            return std::sqrt(nx * nx + nz * nz);
        };
        const int64_t x1 = int64_t(std::floor(32.5 + s * 15.6)), z1 = int64_t(std::floor(32.5 + c * 15.6));
        int64_t x2 = 0, z2 = 0;
        bool f2 = false;
        for (double d = 16.9; d < 19.0 && !f2; d += 0.02) {
            x2 = int64_t(std::floor(32.5 + s * d));
            z2 = int64_t(std::floor(32.5 + c * d));
            f2 = x2 >= 0 && x2 < 64 && z2 >= 0 && z2 < 64 && cell_near(x2, z2) >= 16.05;
        }
        if (x1 < 0 || x1 >= 64 || z1 < 0 || z1 >= 64 || !f2) { ++no_cell; continue; }
        ++headings;
        a.set(x1, 6, z1, 14);
        vx::draw(cb, gl, &dr);
        int diff = 0;
        for (int p = 0; p < vx::kRays; ++p) diff += cb[p] != cb0[p];
        seen_near += diff > 0;
        a.set(x1, 6, z1, 0);
        a.set(x2, 6, z2, 14);
        vx::draw(cb, gl, &dr);
        diff = 0;
        for (int p = 0; p < vx::kRays; ++p) diff += cb[p] != cb0[p];
        seen_far += diff > 0;
        a.set(x2, 6, z2, 0);
    }
    // the same turning on the spot with whole rings of blocks: every cell whose centre is 15.3 to 15.9 blocks from the eye, then
    // every cell whose nearest point is 16.05 to 18 blocks away. A block off to the side of the view counts by its real
    // distance too, so a limit measured along the view direction instead would show the far ring at the edges of the view.
    {
        auto ring = [&](double lo, double hi, bool by_centre, int id) {
            int n = 0;
            for (int x = 0; x < 64; ++x)
                for (int z = 0; z < 64; ++z) {
                    const double cx = x + 0.5 - 32.5, cz = z + 0.5 - 32.5;
                    const double nx = std::max(std::fabs(double(x) + 0.5 - 32.5) - 0.5, 0.0), nz = std::max(std::fabs(double(z) + 0.5 - 32.5) - 0.5, 0.0);
                    const double d = by_centre ? std::sqrt(cx * cx + cz * cz) : std::sqrt(nx * nx + nz * nz);
                    if (d >= lo && d <= hi) { a.set(x, 6, z, id); ++n; }
                }
            return n;
        };
        int near_seen = 0, far_seen = 0;
        for (int h = 0; h < 64; ++h) {
            vx::set_cam(32 * 256 + 128, 6 * 256 + 128, 32 * 256 + 128);
            vx::set_look(h * 64 + 13, 0, 16, 0);
            vx::DrawResult dr;
            vx::draw(cb0, gl0, &dr);
            const int nn = ring(15.3, 15.9, true, 14);
            vx::draw(cb, gl, &dr);
            int diff = 0;
            for (int p = 0; p < vx::kRays; ++p) diff += cb[p] != cb0[p];
            near_seen += diff > 0;
            a.box(cellv(0, 6, 0), cellv(63, 6, 63), 0, 14);
            const int nf = ring(16.05, 18.0, false, 14);
            vx::draw(cb, gl, &dr);
            diff = 0;
            for (int p = 0; p < vx::kRays; ++p) diff += cb[p] != cb0[p];
            far_seen += diff > 0;
            a.box(cellv(0, 6, 0), cellv(63, 6, 63), 0, 14);
            if (nn < 40 || nf < 40) ++no_cell;
        }
        check(near_seen == 64, "vox: view distance: a ring of blocks 15.6 blocks away is seen at all 64 headings (" + std::to_string(near_seen) + "/64)");
        check(far_seen == 0, "vox: view distance: a ring of blocks past 16.05 blocks is not seen at any of 64 headings, even at the edges of the view (" + std::to_string(far_seen) + " seen)");
    }
    check(no_cell == 0 && headings == 64, "vox: view distance: 64 headings each found a cell at 15.6 blocks and one past 16.9 blocks");
    check(seen_near == headings, "vox: view distance: turning on the spot, a block at 15.6 blocks is visible at every heading (" + std::to_string(seen_near) + "/" + std::to_string(headings) + ")");
    check(seen_far == 0, "vox: view distance: a block at 17 blocks is invisible at every heading (" + std::to_string(seen_far) + " seen)");
}

// ---- 4. light, night, lantern, glow, faces: exact levels ----
static void sec_scenes() {
    looks();
    Api a;
    uint8_t art[64];
    for (int i = 0; i < 64; ++i) art[i] = 7;
    vx::set_texture(50, art);
    for (int i = 0; i < 64; ++i) art[i] = 13;
    vx::set_texture(51, art);
    a.block(1, 50, 50, 0);                    // FROST everywhere
    a.block(2, 51, 51, vx::kFlagGlow);        // GLOW: full light always
    a.block(3, 50, 50, vx::kFlagGlow | (15 << vx::kFlagEmitShift));   // a fire: glows and gives light 15
    static uint8_t cb[vx::kRays], gl[vx::kRays];
    vx::DrawResult dr;
    const int C = 36 * vx::kViewW + 80;       // a pixel next to the view's centre
    auto shot = [&](int64_t yaw, int64_t pitch, int night, int64_t lamp) {
        vx::set_look(yaw, pitch, 16, 0);
        vx::set_sky(6, 7, night, lamp);
        vx::set_mark(-1, 0, 7);
        vx::draw(cb, gl, &dr);
        return int(gl[C]);
    };
    using refvox::level_ref;
    // looking straight down at a floor in the open, the eye 2 blocks above it
    a.world(32, 32, 32);
    a.box(cellv(0, 0, 0), cellv(31, 9, 31), 1, -1);
    lit_all();
    vx::set_cam(16 * 256 + 128, 12 * 256, 16 * 256 + 128);
    check(shot(0, -1000, 0, 0) == 100 && cb[C] == 7, "vox: a top face under open sky at noon is at full light and in the texture colour");
    check(shot(0, -1000, 15, 0) == level_ref(vx::kRange), "vox: the darkest night leaves a top face under the open sky at the level of an unlit cell (" + std::to_string(shot(0, -1000, 15, 0)) + ")");
    check(shot(0, -1000, 8, 0) == level_ref(vx::kRange * 8 / 15), "vox: the night comes in 16 steps (night 8 is half way)");
    check(shot(0, -1000, 15, 20 * 256) >= 80, "vox: a lantern with a long reach lights the near ground well at night");
    check(shot(0, -1000, 15, 3 * 256) > level_ref(vx::kRange) && shot(0, -1000, 15, 3 * 256) < shot(0, -1000, 15, 20 * 256), "vox: a short lantern lights the near ground less than a long one, and more than none");
    // a roof makes a cave: no sky light under it, so it is as dark as the darkest night even at noon
    a.box(cellv(0, 24, 0), cellv(31, 24, 31), 1, -1);
    lit_all();
    vx::set_cam(16 * 256 + 128, 12 * 256, 16 * 256 + 128);
    check(shot(0, -1000, 0, 0) == level_ref(vx::kRange), "vox: under a roof that closes the sky the light is gone, at noon too");
    a.box(cellv(0, 24, 0), cellv(31, 24, 31), 0, -1);
    lit_all();
    vx::set_cam(16 * 256 + 128, 12 * 256, 16 * 256 + 128);
    check(shot(0, -1000, 0, 0) == 100, "vox: the light comes back when the roof goes");
    // a lamp lights the cave round it: place a fire on the floor under the roof
    a.box(cellv(0, 24, 0), cellv(31, 24, 31), 1, -1);
    a.set(16, 10, 16, 3);
    lit_all();
    vx::set_cam(16 * 256 + 128, 12 * 256, 16 * 256 + 128);
    vx::set_look(0, -1000, 16, 0);
    const int lamp_light = int(vx::light_at(16, 11, 16) & 15);
    check(lamp_light == 14 && int(vx::light_at(16, 12, 19) & 15) == 14 - 4, "vox: a fire gives 14 to the cell above it and loses one a step (" + std::to_string(lamp_light) + ")");
    check(vx::light_at(16, 11, 16) >> 4 == 0, "vox: no sky light reaches a closed cave");
    // glow: never shaded, in the dark and under a roof
    a.box(cellv(10, 17, 10), cellv(22, 17, 22), 2, -1);
    lit_all();
    vx::set_cam(16 * 256 + 128, 12 * 256 + 128, 16 * 256 + 128);
    check(shot(0, 1000, 15, 0) == 100 && cb[C] == 13, "vox: a glowing block keeps its colour and full light at night");
    // the faces: x side, z side, underside, in the open at noon
    a.box(cellv(0, 10, 0), cellv(31, 31, 31), 0, -1);
    a.box(cellv(20, 10, 10), cellv(24, 14, 22), 1, -1);   // a wall of 5 blocks: x 20..24
    lit_all();
    vx::set_cam(16 * 256 + 128, 12 * 256 + 128, 16 * 256 + 128);
    check(shot(1024, 0, 0, 0) == level_ref(8), "vox: an x side face is 8 sixty-fourths darker");
    a.box(cellv(20, 10, 10), cellv(24, 14, 22), 0, -1);
    a.box(cellv(10, 10, 21), cellv(22, 14, 25), 1, -1);   // a wall in +z
    lit_all();
    check(shot(0, 0, 0, 0) == level_ref(18), "vox: a z side face is 18 darker");
    a.box(cellv(10, 10, 21), cellv(22, 14, 25), 0, -1);
    a.box(cellv(10, 17, 10), cellv(22, 17, 22), 1, -1);   // a ceiling in the open sky (its underside is lit by the sky beside it, blended)
    lit_all();
    check(shot(0, 1000, 0, 0) <= level_ref(26), "vox: an underside is at least 26 darker");
    // a block nobody described draws in MIST, so a mistake shows
    a.box(cellv(10, 17, 10), cellv(22, 17, 22), 12, -1);
    lit_all();
    check(shot(0, 1000, 0, 0) <= 100 && cb[C] == 6, "vox: a block with no texture draws in MIST");
    // 16 field-of-view settings: the three views differ, and 55 shows less than 85
    vx::set_look(0, 0, 16, 0);
    vx::draw(cb, gl, &dr);
    std::vector<uint8_t> v70(cb, cb + vx::kRays);
    vx::set_look(0, 0, 16, 1 << 4);
    vx::draw(cb, gl, &dr);
    std::vector<uint8_t> v55(cb, cb + vx::kRays);
    vx::set_look(0, 0, 16, 2 << 4);
    vx::draw(cb, gl, &dr);
    std::vector<uint8_t> v85(cb, cb + vx::kRays);
    check(v70 != v55 && v70 != v85 && v55 != v85 && vx::state().focal == vx::kFocals[2], "vox: vox_look flags bits 4 and 5 choose the field of view (70, 55, 85)");
    vx::set_look(0, 0, 16, 3 << 4);
    check(vx::state().focal == vx::kFocals[0], "vox: field of view 3 is not one: back to 70");
    // a shader frame's sprites reach as far as the game asks, up to 128 blocks (Cairnlight's view of 112 shows a creature at 100); the CPU renderer keeps its own 32
    vx::set_look(0, 0, 112, 0);
    check(vx::state().sprite_dist == 112, "vox: vox_look's distance 112 is kept for the sprites of a shader frame");
    vx::set_look(0, 0, 4000, 0);
    check(vx::state().sprite_dist == 128, "vox: a sprite distance past 128 is cut to 128");
    vx::set_look(0, 0, 1, 0);
    check(vx::state().sprite_dist == 4, "vox: a sprite distance under 4 is raised to 4");
    vx::set_look(0, 0, 16, 0);
}

// ---- 5. vox_pick ----
static void sec_pick() {
    looks();
    Api a;
    a.world(32, 32, 32);
    a.box(cellv(0, 0, 0), cellv(31, 5, 31), 3, -1);
    a.set(20, 8, 16, 3);
    vx::set_cam(16 * 256 + 128, 8 * 256 + 128, 16 * 256 + 128);
    int64_t u = 0;
    vx::set_look(1024, 0, 16, 0);
    const int64_t px = vx::pick(8 * 256, &u);
    check(px == (20 | (8 << 8) | (16 << 16) | (int64_t(0) << 24)), "vox: pick looking +x names the cell and the -x face (0)");
    vx::set_look(3072, 0, 16, 0);
    a.set(10, 8, 16, 3);
    const int64_t nx = vx::pick(8 * 256, &u);
    check(nx == (10 | (8 << 8) | (16 << 16) | (int64_t(1) << 24)), "vox: pick looking -x names the +x face (1)");
    vx::set_look(0, 0, 16, 0);
    a.set(16, 8, 24, 3);
    check(vx::pick(10 * 256, &u) == (16 | (8 << 8) | (24 << 16) | (int64_t(4) << 24)), "vox: pick looking +z names the -z face (4)");
    vx::set_look(2048, 0, 16, 0);
    a.set(16, 8, 8, 3);
    check(vx::pick(10 * 256, &u) == (16 | (8 << 8) | (8 << 16) | (int64_t(5) << 24)), "vox: pick looking -z names the +z face (5)");
    vx::set_look(0, -1000, 16, 0);
    check((vx::pick(10 * 256, &u) >> 24) == 3, "vox: pick looking down names the top face (3)");
    a.box(cellv(0, 12, 0), cellv(31, 12, 31), 3, -1);
    vx::set_look(0, 1000, 16, 0);
    check((vx::pick(10 * 256, &u) >> 24) == 2, "vox: pick looking up names the bottom face (2)");
    check(vx::pick(0, &u) == -1, "vox: a reach of 0 hits nothing");
    // water and no-target blocks are passed through
    a.box(cellv(0, 12, 0), cellv(31, 12, 31), 0, -1);
    a.box(cellv(18, 8, 16), cellv(19, 8, 16), 5, -1);   // water between the eye and the stone at 20
    a.set(20, 8, 16, 3);
    vx::set_look(1024, 0, 16, 0);
    check(vx::pick(8 * 256, &u) == (20 | (8 << 8) | (16 << 16)), "vox: pick passes through water");
    a.box(cellv(18, 8, 16), cellv(19, 8, 16), 11, -1);   // block 11 is not a target
    check(vx::pick(8 * 256, &u) == (20 | (8 << 8) | (16 << 16)), "vox: pick passes through a block flagged not a target");
    // against the reference
#ifdef __EMSCRIPTEN__
    const int n = 150;
#else
    const int n = 1000;
#endif
    long bad = 0, hits = 0;
    int faces[6] = {};
    for (int w = 0; w < 2; ++w) {
        make_world(w, 300 + uint64_t(w));
        Rng r(2000 + uint64_t(w));
        const vx::State& S = vx::state();
        for (int i = 0; i < n / 2; ++i) {
            random_pose(r, S.sx, S.sy, S.sz);
            const int64_t reach = r.range(0, 8 * 256);
            int64_t steps = 0, units = 0;
            const int64_t want = refvox::pick_ref(S, reach, &steps);
            const int64_t got = vx::pick(reach, &units);
            bad += got != want || units != 1 + steps;
            if (want >= 0) { ++hits; ++faces[(want >> 24) & 7]; }
        }
    }
    check(bad == 0, "vox: vox_pick equals the reference on " + std::to_string(n) + " random poses (cell, face and units)");
    int kinds = 0;
    for (int f = 0; f < 6; ++f) kinds += faces[f] > 0;
    check(hits > n / 10 && kinds >= 5, "vox: the random pick poses hit blocks on at least 5 of the 6 faces (" + std::to_string(hits) + " hits)");
}

// ---- 5b. crosses (the shape 1): two planes from corner to corner, drawn and picked ----
static void sec_cross() {
    looks();
    Api a;
    uint8_t art[64], stem[64];
    for (int i = 0; i < 64; ++i) { art[i] = 7; stem[i] = ((i % 8) == 3 || (i % 8) == 4) ? 10 : 255; }
    vx::set_texture(60, art);
    vx::set_texture(61, stem);
    a.block(1, 60, 60, 0);
    a.block(14, 61, 61, vx::kShapeCross << vx::kFlagShapeShift);
    a.world(16, 16, 16);
    a.box(cellv(0, 0, 0), cellv(15, 4, 15), 1, -1);
    a.set(8, 5, 8, 14);
    lit_all();
    static uint8_t cb[vx::kRays], gl[vx::kRays];
    vx::DrawResult dr;
    const int C = 36 * vx::kViewW + 80;
    auto draw_from = [&](double x, double y, double z, int64_t yaw, int64_t pitch) {
        vx::set_cam(int64_t(x * 256), int64_t(y * 256), int64_t(z * 256));
        vx::set_look(yaw, pitch, 16, 0);
        vx::set_sky(6, 7, 0, 0);
        vx::set_mark(-1, 0, 7);
        vx::draw(cb, gl, &dr);
    };
    auto count = [&](int colour) { int n = 0; for (int i = 0; i < vx::kRays; ++i) n += cb[i] == colour; return n; };
    draw_from(8.5, 5.5, 2.5, 0, 0);
    check(cb[C] == 10 && std::abs(int(vx::state().depth[C]) - 6 * 256) <= 12, "vox: a cross is seen where the ray meets its plane (stem colour, depth 6 blocks: " + std::to_string(vx::state().depth[C]) + ")");
    check(cb[C - 14] != 10 && cb[C + 14] != 10 && count(10) > 20 && count(10) < 400, "vox: a clear texel lets the ray through: the plant is a thin picture, not a cube (" + std::to_string(count(10)) + " pixels)");
    check(gl[C] > 20, "vox: the plant is lit (level " + std::to_string(gl[C]) + ")");
    draw_from(8.5, 5.5, 14.5, 2048, 0);
    check(cb[C] == 10, "vox: a cross is seen from its other side too");
    draw_from(8.5, 12.0, 8.5, 0, -1000);
    check(cb[C] == 7 && count(10) < 30, "vox: from straight above one sees the ground and the thin cross at most (" + std::to_string(count(10)) + " pixels)");
    draw_from(2.5, 5.5, 8.5, 1024, 0);
    check(cb[C] == 10, "vox: a ray along x meets the planes too");
    // the pointed-at block: the middle part of the cell, not the empty corners
    int64_t u = 0;
    a.set(8, 5, 12, 1);
    vx::set_cam(8 * 256 + 128, 5 * 256 + 128, 2 * 256 + 128);
    vx::set_look(0, 0, 16, 0);
    check(vx::pick(10 * 256, &u) == (8 | (5 << 8) | (8 << 16) | (int64_t(4) << 24)), "vox: pick aims at a plant by the middle of its cell");
    vx::set_cam(8 * 256 + 12, 5 * 256 + 128, 2 * 256 + 128);
    check(vx::pick(10 * 256, &u) == (8 | (5 << 8) | (12 << 16) | (int64_t(4) << 24)), "vox: pick passes through the empty corner of a plant's cell");
    vx::set_cam(8 * 256 + 60, 5 * 256 + 128, 2 * 256 + 128);
    check(vx::pick(10 * 256, &u) == (8 | (5 << 8) | (8 << 16) | (int64_t(4) << 24)), "vox: pick takes the plant from 0.23 across");
    vx::set_cam(8 * 256 + 128, 12 * 256, 8 * 256 + 128);
    vx::set_look(0, -1000, 16, 0);
    check(vx::pick(10 * 256, &u) == (8 | (5 << 8) | (8 << 16) | (int64_t(3) << 24)), "vox: pick from straight above takes the plant by its box (top face 3)");
    // the marked plant: a thin box round it, not a full cube (a plant with a whole picture: the outline is drawn where a plane is opaque)
    a.block(15, 60, 60, vx::kShapeCross << vx::kFlagShapeShift);
    a.set(8, 5, 8, 15);
    vx::set_cam(int64_t(8.5 * 256), int64_t(5.5 * 256), int64_t(2.5 * 256));
    vx::set_look(0, 0, 16, 0);
    vx::set_sky(6, 7, 0, 0);
    vx::set_mark(cellv(8, 5, 8), 0, 3);
    vx::draw(cb, gl, &dr);
    check(count(3) > 20, "vox: the marked plant shows its outline (" + std::to_string(count(3)) + " pixels)");
    int off = 0;
    for (int y = 0; y < vx::kViewRows; ++y) for (int x = 0; x < vx::kViewW; ++x) if (cb[y * vx::kViewW + x] == 3 && (x < 60 || x > 100)) ++off;
    check(off == 0, "vox: the outline of a plant stays within the plant (no pixel more than 20 columns off the middle: " + std::to_string(off) + ")");
}

// ---- 6. sprites ----
struct Dots {
    std::vector<std::pair<int, int>> px;
    std::vector<uint8_t> col;
    std::vector<uint8_t> lit;   // the light plane level
};
static void dot_put(void* ctx, int x, int y, int c, int level) {
    Dots* d = static_cast<Dots*>(ctx);
    d->px.push_back({x, y});
    d->col.push_back(uint8_t(c));
    d->lit.push_back(uint8_t(level));
}
// A cross block (a plant) is air to the light, and its cell holds the light that is there. Random edits (stone, lamps, plants; single cells and boxes) on a lit world:
// the light kept up to date equals the light made again from nothing (light_check), and equals the light of the same world with every plant air (cell by cell,
// the plants' cells included); and a world whose block 14 is a cross but holds none has the light of the same world where 14 is no cross (old worlds: the same).
static void sec_plant_light() {
    looks();
    const int SX = 24, SY = 20, SZ = 24;
    struct Op { int kind, x, y, z, x1, y1, z1, id; };
    std::vector<Op> ops;
    Rng r(9091);
    for (int i = 0; i < 700; ++i) {
        Op o{};
        o.kind = int(r.next() % 6) == 0 ? 1 : 0;
        const int pick = int(r.next() % 10);
        o.id = pick < 3 ? 0 : (pick < 5 ? 1 : (pick < 6 ? 9 : 14));   // air, stone, a lamp, a plant
        o.x = int(r.range(0, SX - 1)); o.y = int(r.range(0, SY - 1)); o.z = int(r.range(0, SZ - 1));
        o.x1 = std::min(SX - 1, o.x + int(r.range(0, 4))); o.y1 = std::min(SY - 1, o.y + int(r.range(0, 2))); o.z1 = std::min(SZ - 1, o.z + int(r.range(0, 4)));
        ops.push_back(o);
    }
    auto build = [&](bool plants_are_cross, bool plants_are_air, std::vector<int>* light, bool* consistent, int64_t* hash) {
        Api a;
        a.block(1, 60, 60, 0);
        a.block(9, 60, 60, 15 << vx::kFlagEmitShift);
        uint8_t stem[64];
        for (int i = 0; i < 64; ++i) stem[i] = (i % 8) == 3 ? 10 : 255;
        vx::set_texture(61, stem);
        a.block(14, 61, 61, plants_are_cross ? (vx::kShapeCross << vx::kFlagShapeShift) : 0);
        a.world(SX, SY, SZ);
        a.box(cellv(0, 0, 0), cellv(SX - 1, 2, SZ - 1), 1, -1);
        lit_all();
        bool ok = true;
        for (size_t i = 0; i < ops.size(); ++i) {
            const Op& o = ops[i];
            const int id = (plants_are_air && o.id == 14) ? 0 : o.id;
            if (o.kind == 0) a.set(o.x, o.y, o.z, id);
            else a.box(cellv(o.x, o.y, o.z), cellv(o.x1, o.y1, o.z1), id, -1);
            if (i % 100 == 99) { lit_all(); ok = ok && vx::light_check(); }
        }
        lit_all();
        ok = ok && vx::light_check();
        if (light) {
            light->clear();
            for (int x = 0; x < SX; ++x) for (int y = 0; y < SY; ++y) for (int z = 0; z < SZ; ++z) light->push_back(int(vx::light_at(x, y, z)));
        }
        if (consistent) *consistent = ok;
        if (hash) *hash = vx::light_hash();
    };
    std::vector<int> la, lb;
    bool ca = false, cb2 = false;
    int64_t ha = 0, hb = 0;
    build(true, false, &la, &ca, &ha);
    build(true, true, &lb, &cb2, &hb);
    // cells that hold a plant in world A: A's light there is what an air cell has in B
    long diff = 0, plants = 0;
    {
        Api a;
        // rebuild A once more to know where the plants are (the model of the edits)
        std::vector<uint8_t> m(size_t(SX) * SY * SZ, 0);
        auto M = [&](int x, int y, int z) -> uint8_t& { return m[(size_t(x) * SZ + z) * SY + y]; };
        for (int x = 0; x < SX; ++x) for (int z = 0; z < SZ; ++z) for (int y = 0; y <= 2; ++y) M(x, y, z) = 1;
        for (const Op& o : ops) {
            if (o.kind == 0) M(o.x, o.y, o.z) = uint8_t(o.id);
            else for (int x = o.x; x <= o.x1; ++x) for (int y = o.y; y <= o.y1; ++y) for (int z = o.z; z <= o.z1; ++z) M(x, y, z) = uint8_t(o.id);
        }
        for (size_t i = 0; i < la.size(); ++i) {
            const int y = int(i % SY), z = int((i / SY) % SZ), x = int(i / (size_t(SY) * SZ));
            if (M(x, y, z) == 14) ++plants;
            diff += la[i] != lb[i];
        }
    }
    check(ca && cb2, "vox: the light kept up to date equals the light made again from nothing, with plants (700 random edits, a check every 100)");
    check(plants > 40 && diff == 0, "vox: a plant lets light through like air: every cell has the light it has when the plants are air (" + std::to_string(plants) + " plant cells, " + std::to_string(diff) + " differ)");
    {   // control: the same edits with a block 14 that is no cross (solid) give another light
        std::vector<int> lsolid;
        bool cs = false;
        int64_t hs = 0;
        build(false, false, &lsolid, &cs, &hs);
        long d2 = 0;
        for (size_t i = 0; i < la.size(); ++i) d2 += la[i] != lsolid[i];
        check(d2 > 100, "vox: CONTROL a plant that is solid gives another light than air does (" + std::to_string(d2) + " cells differ)");
    }
    // a cross defined but none placed: the light of the same world where 14 is no cross, hash included; and a plant stack under open sky takes the sky
    std::vector<int> lc, ld;
    bool ce = false, cf = false;
    int64_t hc = 0, hd = 0;
    build(true, true, &lc, &ce, &hc);   // 14 is a cross, none placed (14 became air)
    build(false, true, &ld, &cf, &hd);  // 14 is no cross, none placed
    check(lc == ld && hc == hd, "vox: a world with no plant in it has the same light bytes whether a block is defined as a cross or not");
    {
        Api a;
        a.block(1, 60, 60, 0);
        uint8_t stem[64];
        for (int i = 0; i < 64; ++i) stem[i] = 10;
        vx::set_texture(61, stem);
        a.block(14, 61, 61, vx::kShapeCross << vx::kFlagShapeShift);
        a.world(16, 16, 16);
        a.box(cellv(0, 0, 0), cellv(15, 4, 15), 1, -1);
        a.set(8, 5, 8, 14);
        a.set(8, 6, 8, 14);
        a.box(cellv(3, 12, 3), cellv(13, 12, 13), 1, -1);   // a roof over the middle
        a.set(8, 5, 9, 14);
        lit_all();
        a.box(cellv(3, 12, 3), cellv(13, 12, 13), 0, -1);   // the roof goes: the sky comes down through the stack
        lit_all();
        check(int(vx::light_at(8, 5, 8) >> 4) == 7 && int(vx::light_at(8, 6, 8) >> 4) == 7 && int(vx::light_at(8, 5, 9) >> 4) == 7,
              "vox: sky light falls through a stack of plants without loss");
        // a lamp beside a plant: the light goes through the plant to the cell behind it
        a.set(5, 5, 5, 14);
        a.block(9, 60, 60, 15 << vx::kFlagEmitShift);
        a.set(4, 5, 5, 9);
        lit_all();
        check(int(vx::light_at(5, 5, 5) & 15) == 14 && int(vx::light_at(6, 5, 5) & 15) == 13, "vox: lamp light goes through a plant (14 in its cell, 13 behind it)");
        a.set(5, 5, 5, 0);   // the plant goes: nothing changes for the light of that cell
        check(int(vx::light_at(5, 5, 5) & 15) == 14 && vx::light_check(), "vox: taking a plant away leaves its light and the light stays consistent");
    }
}

static void sec_sprites() {
    looks();
    Api a;
    uint8_t art[64];
    for (int i = 0; i < 64; ++i) art[i] = 7;
    vx::set_texture(50, art);
    a.block(1, 50, 50, 0);
    a.world(48, 32, 48);
    a.box(cellv(0, 0, 0), cellv(47, 3, 47), 1, -1);
    lit_all();
    static uint8_t cb[vx::kRays], gl[vx::kRays];
    vx::DrawResult dr;
    uint8_t px[64];
    for (int i = 0; i < 64; ++i) px[i] = 12;
    vx::Sprite sp;
    sp.px = px; sp.sw = sp.sh = sp.stride = 8;
    auto look = [&] {
        vx::set_cam(24 * 256, 6 * 256, 8 * 256);
        vx::set_look(0, 0, 16, 0);
        vx::set_sky(6, 7, 0, 0);
        vx::set_mark(-1, 0, 7);
        vx::draw(cb, gl, &dr);
    };
    auto spr = [&](int64_t x, int64_t y, int64_t z, int64_t w, int64_t h, int64_t flags, Dots* d) {
        vx::set_at(x, y, z);
        const vx::SpriteSink sink{d, &dot_put};
        int64_t u = 0;
        return vx::draw_sprite(sp, w, h, flags, sink, &u);
    };
    Dots d0;
    int64_t u = 0;
    {   // before any vox_draw in the tick
        vx::begin_tick();
        vx::set_at(24 * 256, 4 * 256, 14 * 256);
        const vx::SpriteSink sink{&d0, &dot_put};
        check(vx::draw_sprite(sp, 256, 256, 0, sink, &u) == 0 && d0.px.empty(), "vox: vox_spr before vox_draw in the tick draws nothing");
    }
    look();
    Dots whole;
    const int64_t n_whole = spr(24 * 256, 4 * 256, 14 * 256, 256, 256, 0, &whole);
    check(n_whole > 30 && int64_t(whole.px.size()) == n_whole, "vox: a sprite in the open is drawn whole (" + std::to_string(n_whole) + " pixels)");
    // a wall of stone 4 blocks in front of the sprite
    a.box(cellv(10, 4, 14), cellv(40, 9, 15), 1, -1);
    look();
    Dots hidden;
    const int64_t n_hidden = spr(24 * 256, 4 * 256, 18 * 256, 256, 256, 0, &hidden);
    check(n_hidden == 0, "vox: a sprite behind a wall is hidden");
    Dots front;
    const int64_t n_front = spr(24 * 256, 4 * 256, 11 * 256, 256, 256, 0, &front);
    check(n_front > 0 && n_front >= n_whole / 2, "vox: a sprite in front of the wall is whole");
    // beside: the wall ends at x = 24, the sprite is centred on its edge and behind it
    a.box(cellv(10, 4, 14), cellv(40, 9, 15), 0, -1);
    a.box(cellv(24, 4, 14), cellv(40, 9, 15), 1, -1);
    look();
    Dots base;
    spr(24 * 256, 4 * 256, 18 * 256 - 128, 256, 256, 0, &base);   // free of the wall? it is behind it, half hidden
    a.box(cellv(24, 4, 14), cellv(40, 9, 15), 0, -1);
    look();
    Dots open;
    const int64_t n_open = spr(24 * 256, 4 * 256, 18 * 256 - 128, 256, 256, 0, &open);
    check(n_open > 0 && int64_t(base.px.size()) * 100 >= n_open * 35 && int64_t(base.px.size()) * 100 <= n_open * 65,
          "vox: a sprite beside a wall is half hidden (" + std::to_string(base.px.size()) + " of " + std::to_string(n_open) + " pixels)");
    // flag 4: only where the view shows sky. A wall on the right half of the view, sky on the left
    a.box(cellv(10, 4, 14), cellv(40, 9, 15), 0, -1);
    a.box(cellv(24, 4, 14), cellv(40, 9, 15), 1, -1);
    look();
    Dots sky;
    const int64_t n_sky = spr(21 * 256, 17 * 256, 68 * 256, 3 * 256, 3 * 256, 4, &sky);   // 60 blocks away, left of the wall
    bool all_sky = n_sky > 0;
    for (auto& p : sky.px) all_sky = all_sky && vx::state().depth[(p.second >> 1) * vx::kViewW + p.first] == vx::kSky;
    check(all_sky, "vox: a flag 4 sprite is drawn on sky pixels, beyond the view distance too (" + std::to_string(n_sky) + " pixels)");
    Dots behind;
    const int64_t n_b = spr(30 * 256, 6 * 256, 30 * 256, 2 * 256, 2 * 256, 4, &behind);   // behind the wall's pixels
    check(n_b == 0, "vox: a flag 4 sprite behind a wall is not drawn over the wall (" + std::to_string(n_b) + " pixels)");
    Dots far_plain;
    check(spr(24 * 256, 6 * 256, 40 * 256, 256, 256, 0, &far_plain) == 0, "vox: a plain sprite past the view distance is not drawn");
    Dots behind_cam;
    check(spr(24 * 256, 6 * 256, 6 * 256, 256, 256, 0, &behind_cam) == 0, "vox: a sprite behind the eye is not drawn");
    // mirrored, shaded at night, lit with flag 2
    a.box(cellv(10, 4, 14), cellv(40, 9, 15), 0, -1);
    look();
    for (int i = 0; i < 64; ++i) px[i] = (i % 8) < 4 ? 12 : 7;
    Dots m1, m2;
    spr(24 * 256, 4 * 256, 12 * 256, 256, 256, 0, &m1);
    spr(24 * 256, 4 * 256, 12 * 256, 256, 256, 1, &m2);
    bool mir = m1.px.size() == m2.px.size() && !m1.px.empty();
    bool differs = false;
    for (size_t i = 0; mir && i < m1.px.size(); ++i) differs = differs || m1.col[i] != m2.col[i];
    check(mir && differs, "vox: flag 1 mirrors the sprite");
    vx::set_sky(6, 7, 15, 0);
    vx::draw(cb, gl, &dr);
    Dots dark, bright;
    spr(24 * 256, 4 * 256, 12 * 256, 256, 256, 0, &dark);
    spr(24 * 256, 4 * 256, 12 * 256, 256, 256, 2, &bright);
    bool shaded = !dark.col.empty() && !bright.col.empty();
    for (size_t i = 0; shaded && i < dark.col.size(); ++i) shaded = (dark.col[i] == 12 || dark.col[i] == 7) && dark.lit[i] == refvox::level_ref(vx::kRange);
    check(shaded, "vox: a sprite takes the light of its cell: the darkest night leaves it at the level of an unlit cell, with its own colours");
    bool lit = !bright.lit.empty();
    for (size_t i = 0; i < bright.lit.size(); ++i) lit = lit && bright.lit[i] == 100 && (bright.col[i] == 12 || bright.col[i] == 7);
    check(lit, "vox: flag 2 draws at full light");
}

// ---- 7. box and ball against cell loops; the column heights ----
static void sec_edits() {
    looks();
    Api a;
    const int SX = 40, SY = 36, SZ = 44;
    a.world(SX, SY, SZ);
    std::vector<uint8_t> model(size_t(SX) * SY * SZ, 0);
    auto M = [&](int x, int y, int z) -> uint8_t& { return model[(size_t(x) * SZ + z) * SY + y]; };
    Rng r(555);
    auto liquid = [](int id) { return id == 5; };
    long bad_ret = 0, bad_cells = 0, bad_height = 0, bad_units = 0;
    const int ops = 10000;
    for (int i = 0; i < ops; ++i) {
        const int kind = int(r.next() % 3);
        const int id = int(r.next() % 8) == 0 ? 0 : int(1 + r.next() % 7);   // air, stone kinds, water (5), glow (8 is out of this set)
        const int over = int(r.next() % 3) == 0 ? int(r.next() % 8) : -1;
        if (kind == 0) {
            const int x = int(r.range(0, SX - 1)), y = int(r.range(0, SY - 1)), z = int(r.range(0, SZ - 1));
            const int64_t got = a.set(x, y, z, id);
            bad_ret += got != M(x, y, z);
            M(x, y, z) = uint8_t(id);
        } else if (kind == 1) {
            const int x0 = int(r.range(0, SX + 3)), y0 = int(r.range(0, SY + 3)), z0 = int(r.range(0, SZ + 3));
            const int x1 = int(r.range(0, SX + 3)), y1 = int(r.range(0, SY + 3)), z1 = int(r.range(0, SZ + 3));
            // cells beyond 255 cannot be named; clip to the packing by clamping to 255 first like the packer
            const int64_t got = a.box(cellv(x0, y0, z0), cellv(x1, y1, z1), id, over);
            int64_t want = 0;
            for (int x = std::min(x0, x1); x <= std::max(x0, x1) && x < SX; ++x)
                for (int y = std::min(y0, y1); y <= std::max(y0, y1) && y < SY; ++y)
                    for (int z = std::min(z0, z1); z <= std::max(z0, z1) && z < SZ; ++z) {
                        if (over >= 0 && M(x, y, z) != over) continue;
                        if (M(x, y, z) != id) { M(x, y, z) = uint8_t(id); ++want; }
                    }
            bad_ret += got != want;
        } else {
            const int cx = int(r.range(0, SX - 1)), cy = int(r.range(0, SY - 1)), cz = int(r.range(0, SZ - 1));
            const int rad = int(r.range(0, 70));
            const int rr = std::min(rad, 64);
            const int64_t got = a.ball(cellv(cx, cy, cz), rad, id, over);
            int64_t want = 0;
            for (int x = 0; x < SX; ++x)
                for (int y = 0; y < SY; ++y)
                    for (int z = 0; z < SZ; ++z) {
                        const int dx = x - cx, dy = y - cy, dz = z - cz;
                        if (16 * (dx * dx + dy * dy + dz * dz) > rr * rr) continue;
                        if (over >= 0 && M(x, y, z) != over) continue;
                        if (M(x, y, z) != id) { M(x, y, z) = uint8_t(id); ++want; }
                    }
            bad_ret += got != want;
        }
        bad_units += a.u < 1;
        if (i % 500 == 499 || i == ops - 1) {
            const vx::State& S = vx::state();
            for (int x = 0; x < SX; ++x)
                for (int z = 0; z < SZ; ++z) {
                    int h = 0;
                    for (int y = SY - 1; y >= 0 && h == 0; --y)
                        if (M(x, y, z) != 0 && !liquid(M(x, y, z))) h = y + 1;
                    bad_height += S.top[x * SZ + z] != h;
                    for (int y = 0; y < SY; ++y) { const int cv = S.cells[(size_t(x) * SZ + z) * SY + y]; bad_cells += ((cv & 0x80) ? 0 : cv) != M(x, y, z); }
                }
        }
    }
    check(bad_ret == 0, "vox: vox_set, vox_box and vox_ball return what the cell loops change, over 10,000 random edits");
    check(bad_cells == 0, "vox: the cells equal the model's after 10,000 random edits");
    check(bad_height == 0, "vox: the column heights equal a full rescan (highest block that is not liquid) after 10,000 random edits");
    check(bad_units == 0, "vox: every edit charges at least one unit");
    // vox_get: above 0, beside and below -1
    check(vx::get(1, SY, 1) == 0 && vx::get(1, SY + 50, 1) == 0 && vx::get(-1, 3, 3) == -1 && vx::get(SX, 3, 3) == -1 && vx::get(3, 3, SZ) == -1 &&
              vx::get(3, -1, 3) == -1 && vx::get(3, 3, -1) == -1,
          "vox: vox_get is 0 above the world and -1 beside or below it");
    // a change of a block's liquid flag re-reads the heights
    a.world(SX, SY, SZ);
    a.set(5, 10, 5, 4);
    a.set(5, 11, 5, 5);
    const int h_before = vx::state().top[5 * SZ + 5];
    a.block(5, 13, 13, 0);   // water is no longer liquid
    const int h_dry = vx::state().top[5 * SZ + 5];
    a.block(5, 13, 13, vx::kFlagLiquid);
    check(h_before <= 11 && h_dry >= 12 && vx::state().top[5 * SZ + 5] == h_before, "vox: vox_block re-reads the column heights when a block becomes liquid or stops being one");
}

// ---- cart level: the natives through the ABI ----
static std::string vox_cart(const char* body_entry, const char* body_tick) {
    std::string s = "global g_n: i64 = 0;\nglobal g_a: i64 = 0;\n@entry\nfn boot() -> i64 {\n";
    s += body_entry;
    s += "\nreturn 1;\n}\n@on_tick\nfn tick() {\n";
    s += body_tick;
    s += "\n}\n";
    return s;
}

static std::string dgs() { return std::string(ec_diag_ptr(), size_t(ec_diag_len())); }

static int count_lines(const std::string& log) {
    int n = 0;
    for (char c : log) n += c == '\n';
    return n;
}

static void sec_bad_args() {
    cold_start_defaults();
    const std::string looks_src =
        "vox_tex(r\"\"\"\n11111111\n11111111\n11111111\n11111111\n11111111\n11111111\n11111111\n11111111\n\"\"\", 0);\nvox_block(1, 0, 0, 0);\n";
    // with no world, every world native does nothing and none crashes
    std::string src = vox_cart((looks_src).c_str(),
                               "g_n += 1; g_a = vox_get(1, 1, 1) + vox_set(1, 1, 1, 1) * 3 + vox_box(0, 5, 1, 0 - 1) * 5 + vox_ball(0, 8, 1, 0 - 1) * 7 + vox_draw() * 11 + vox_pick(500) * 13 + vox_spr(1, 100, 100, 0) * 17;\n"
                               "vox_cam(1, 2, 3); vox_look(1, 2, 3, 4); vox_sky(1, 2, 3, 4); vox_mark(5, 1, 1); vox_at(1, 2, 3); vox_icon(1, 4, 4, 0);");
    check(load(src, 1) == 0, "vox: a cart that uses the natives without a world loads: " + dgs());
    check(ec_tick(0) == 0 && gi("g_a") == -1 + (-1) * 3 + 0 * 5 + 0 * 7 + 0 * 11 + (-1) * 13 + 0 * 17, "vox: with no world every world native does nothing and none traps (get -1, set -1, box 0, ball 0, draw 0, pick -1, spr 0)");
    check(ec_stat(17) == 0 && !vx::has_world(), "vox: a cart that never calls vox_new allocates no world");
    check(ec_stat(1) < 1000, "vox: the natives without a world are cheap");
    // bad arguments with a world: no change, one log line each
    const std::string body =
        "g_n += 1;\n"
        "if (g_n == 1) { vox_new(8, 8, 8); vox_new(300, 20, 20); vox_new(16, 65, 16); }\n"         // 3 refusals: one line
        "if (g_n == 2) { vox_set(0 - 1, 0, 0, 1); vox_set(1, 1, 1, 128); vox_set(1, 1, 1, 0 - 3); vox_set(1000, 1, 1, 2); }\n"
        "if (g_n == 3) { vox_box(0, 5, 199, 0 - 1); vox_box(0, 5, 1, 170); vox_box(0 - 5, 5, 1, 0 - 1); vox_box(0, 0 - 4, 1, 0 - 1); }\n"
        "if (g_n == 4) { vox_ball(0, 8, 199, 0 - 1); vox_ball(0 - 1, 8, 1, 0 - 1); vox_ball(0, 8, 1, 170); }\n"
        "if (g_n == 5) { vox_tex(\"1111\", 0); vox_tex(\"1\", 160); vox_tex(\"1\", 0 - 1); }\n"
        "if (g_n == 6) { vox_block(0, 1, 1, 0); vox_block(256, 1, 1, 0); vox_block(1, 160, 1, 0); vox_block(1, 1, 0 - 1, 0); }\n"
        "if (g_n == 7) { vox_mark(0 - 7, 1, 1); vox_mark(1 << 30, 1, 1); }\n"
        "if (g_n == 8) { vox_spr(500, 100, 100, 0); vox_spr(0 - 1, 100, 100, 0); vox_spr(64 + 160, 1, 1, 0); }\n"
        "if (g_n == 9) { vox_icon(0, 1, 1, 0); vox_icon(64, 1, 1, 0); vox_icon(63, 1, 1, 0); }\n"
        "if (g_n == 10) { vox_cam(1 << 60, 0 - (1 << 60), 5); vox_look(1 << 60, 1 << 60, 0 - (1 << 60), 255); vox_sky(0 - 1, 1 << 60, 0 - (1 << 60), 1 << 60); vox_at(1 << 60, 0 - (1 << 60), 5); vox_draw(); vox_pick(1 << 60); vox_pick(0 - 5); vox_spr(1, 1 << 60, 0 - 5, 255); }\n";
    src = vox_cart((looks_src + "vox_new(32, 24, 32); vox_box(0, 31 | (3 << 8) | (31 << 16), 1, 0 - 1);").c_str(), body.c_str());
    check(load(src, 1) == 0, "vox: the bad-arguments cart loads: " + dgs());
    const uint32_t h0 = uint32_t(ec_stat(17));
    check(h0 != 0, "vox: the bad-arguments cart made a world");
    ec_log_clear();
    for (int t = 1; t <= 10; ++t) {
        check(ec_tick(0) == 0, "vox: bad arguments never trap (tick " + std::to_string(t) + ")");
        const std::string log(ec_log_ptr(), size_t(ec_log_len()));
        // ticks 1..9 each misuse one native (several times, some of them): one new line a tick; tick 10 only clamps
        check(count_lines(log) == (t < 9 ? t : 9), "vox: tick " + std::to_string(t) + " wrote one log line for its misuse (total lines " + std::to_string(count_lines(log)) + ")");
    }
    // no change: the world is as it was (the bad calls with valid-looking changes aside, which are checked by hash)
    check(uint32_t(ec_stat(17)) == h0, "vox: bad arguments changed no cell");
    // a second round writes no more lines (once per native)
    const int before = count_lines(std::string(ec_log_ptr(), size_t(ec_log_len())));
    for (int t = 0; t < 12; ++t) ec_tick(0);
    check(count_lines(std::string(ec_log_ptr(), size_t(ec_log_len()))) == before, "vox: the first misuse of each native logs one line and later ones are silent");
}

// ---- the numbers 128 to 255: a picture alone ----
static void sec_pictures() {
    vx::reset();
    Api a;
    looks();
    a.world(32, 32, 32);
    vx::relight(&a.u);
    a.set(3, 3, 3, 1);
    std::vector<int> before;
    for (int id = 0; id < 128; ++id) for (int i = 0; i < 64; ++i) before.push_back(vx::icon_pixel(id, i & 7, i >> 3, false));
    const uint32_t looks0 = vx::look_version();
    const int64_t here = vx::get(3, 3, 3);
    bool made = true, same = true;
    for (int id = 128; id < 256; ++id) made = made && vx::set_block(id, id % 39, (id * 7) % 39, id % 3 == 0 ? vx::kFlagHoles : (id % 3 == 1 ? vx::kFlagGlow : vx::kFlagLiquid | (9 << vx::kFlagEmitShift)), &a.u);
    check(made, "vox: vox_block takes the numbers 128 to 255");
    size_t n = 0;
    for (int id = 0; id < 128; ++id) for (int i = 0; i < 64; ++i) same = same && vx::icon_pixel(id, i & 7, i >> 3, false) == before[n++];
    check(same && vx::look_version() == looks0 && vx::get(3, 3, 3) == here, "vox: they change no picture of a block 1 to 127, no look of the shaders and no cell");
    // each draws what a block with the same pictures and flags draws
    bool equal = true;
    for (int id = 128; id < 256; ++id) {
        a.block(70, id % 39, (id * 7) % 39, id % 3 == 0 ? vx::kFlagHoles : (id % 3 == 1 ? vx::kFlagGlow : 0));
        for (int big = 0; big < 2; ++big) for (int i = 0; i < (big ? 256 : 64); ++i) { const int w = big ? 16 : 8; equal = equal && vx::icon_pixel(id, i % w, i / w, big != 0) == vx::icon_pixel(70, i % w, i / w, big != 0); }
    }
    check(equal, "vox: vox_icon draws the numbers 128 to 255 as it draws a block with the same pictures, small and big");
    check(!vx::set_block(256, 1, 1, 0, &a.u) && vx::icon_pixel(256, 1, 1, false) == -1 && !vx::set_block(200, vx::kTextures, 1, 0, &a.u), "vox: 256 and a picture that is none are refused");
    a.bad = false;
    a.set(4, 4, 4, 200);
    check(a.bad && vx::get(4, 4, 4) == 0, "vox: no cell takes the number 200");
    vx::reset();
    check(vx::icon_pixel(200, 1, 1, false) == -1, "vox: another cart finds none of them described");
}

// ---- the budget ----
static void sec_budget() {
    cold_start_defaults();
    const std::string looks_src =
        "vox_tex(r\"\"\"\n11111111\n11111111\n11111111\n11111111\n11111111\n11111111\n11111111\n11111111\n\"\"\", 0);\nvox_block(1, 0, 0, 0);\nvox_new(64, 32, 64);\nvox_box(0, 63 | (3 << 8) | (63 << 16), 1, 0 - 1);\n";
    // the first tick uses just under the limit with 8 draws; a loop of 400 draws must trap at the draw
    const std::string src = vox_cart(looks_src.c_str(),
                                     "g_n += 1;\nvox_cam(32 * 256, 6 * 256, 32 * 256);\nvox_look(g_n * 100, 0, 16, 1);\n"
                                     "let mut i: i64 = 0;\nwhile (i < 400) {\n    vox_draw();\n    g_a += 1;\n    i += 1;\n}\n");
    check(load(src, 1) == 0, "vox: the budget cart loads: " + dgs());
    const int rc = ec_tick(0);
    check(rc == 1, "vox: too many draws in one tick trap");
    const std::string d = std::string(ec_diag_ptr(), size_t(ec_diag_len()));
    const std::string lg = std::string(ec_log_ptr(), size_t(ec_log_len()));
    check(contains(d, "vox_draw") || contains(lg, "vox_draw"), "vox: the trap names the native vox_draw");
    check(ec_stat(4) == 2 || ec_stat(12) == 3, "vox: the trap is in @on_tick");
    const int draws = int(gi("g_a"));
    // 1,000,000 units / (about 55k to 110k a draw): between 5 and 25 draws fit
    check(draws >= 5 && draws <= 25, "vox: " + std::to_string(draws) + " draws fit in a tick before the budget traps");
    const int line = ec_stat(11);
    check(line == line_of(src, "vox_draw();"), "vox: the trap is at the line of vox_draw (line " + std::to_string(line) + ", wanted " + std::to_string(line_of(src, "vox_draw();")) + ")");
    check(ec_tick(0) == 1, "vox: a trapped cart stays trapped");
}

// ---- hot swap, reset ----
static void sec_lifecycle() {
    cold_start_defaults();
    const std::string looks_src =
        "vox_tex(r\"\"\"\n11111111\n11111111\n11111111\n11111111\n11111111\n11111111\n11111111\n11111111\n\"\"\", 0);\nvox_block(1, 0, 0, 0);\n";
    const std::string a = vox_cart((looks_src + "vox_new(32, 24, 32); vox_box(0, 31 | (3 << 8) | (31 << 16), 1, 0 - 1); vox_set(5, 5, 5, 1);").c_str(),
                                   "g_n += 1; vox_cam(16 * 256, 6 * 256, 16 * 256); vox_draw();");
    check(load(a, 1) == 0, "vox: lifecycle cart loads: " + dgs());
    ec_tick(0);
    const int h = ec_stat(17);
    const int fb0 = ec_stat(3);
    check(h != 0 && vx::has_world(), "vox: the world exists after @entry");
    // the same source plus a comment: a hot swap keeps the world
    check(load(a + "// edited\n", 0) == 1, "vox: hot swap loads: " + dgs());
    check(ec_stat(17) == h && vx::has_world(), "vox: a hot swap keeps the world");
    ec_tick(0);
    check(ec_stat(3) == fb0, "vox: the same frame after the swap");
    // a swap whose @entry is changed does not rerun @entry: the world is not rebuilt
    const std::string b = vox_cart((looks_src + "vox_new(16, 16, 16);").c_str(), "g_n += 1; vox_cam(16 * 256, 6 * 256, 16 * 256); vox_draw();");
    const int rc = load(b, 0);
    check(rc == 1, "vox: a swap with a changed @entry loads: " + dgs());
    check(ec_stat(17) == h, "vox: a hot swap never runs @entry again, so vox_new there does not erase the world");
    // cold start frees it
    check(load(b, 1) == 0, "vox: a cold start loads: " + dgs());
    check(vx::state().sx == 16 && ec_stat(17) != h, "vox: a cold start frees the old world and runs @entry");
    const int rc2 = ec_reset();
    check(rc2 == 0 && vx::state().sx == 16, "vox: a reset runs @entry again (a new world)");
    // a cart with no vox_new after a cart that had one
    const std::string c = vox_cart("g_n = 5;", "g_n += 1;");
    check(load(c, 1) == 0, "vox: a cart without vox_new loads cold");
    check(!vx::has_world() && ec_stat(17) == 0 && vx::state().sx == 0, "vox: a cold start of a cart without vox_new leaves no world and no block look");
    check(!vx::state().blk[1].set && !vx::state().texset[0], "vox: textures and block looks are forgotten on a cold start");
}

// ---- vox_pack with a position outside the buffer: refused, nothing written ----
static void sec_pack_bounds() {
    cold_start_defaults();
    Api a;
    a.world(16, 16, 16);
    vx::base();
    a.set(1, 1, 1, 5);
    a.set(3, 1, 1, 6);
    int64_t u = 0;
    while (vx::tidy(&u) > 0) {}
    // 64 guard bytes before and after a 128 byte window: any stray write shows
    std::vector<uint8_t> raw(256, 0xA5);
    uint8_t* win = raw.data() + 64;
    auto guards_ok = [&]() {
        for (int i = 0; i < 64; ++i)
            if (raw[size_t(i)] != 0xA5 || raw[size_t(192 + i)] != 0xA5) return false;
        return true;
    };
    const int64_t huge[] = {INT64_MAX, INT64_MAX - 3, INT64_MAX - 100, (int64_t(1) << 62), (int64_t(1) << 40), (int64_t(1) << 32) + 1};
    for (const int64_t at : huge) {
        const int64_t r = vx::pack(win, 128, at, &u);
        check(r < 0 && guards_ok(), "vox: vox_pack at " + std::to_string((long long)at) + " is refused and writes nothing");
    }
    // a position past the window but inside 2^32 asks for more room and writes nothing
    const int64_t r2 = vx::pack(win, 128, 4096, &u);
    check(r2 < -4096 && guards_ok(), "vox: vox_pack past the end of the buffer answers minus the bytes needed and writes nothing");
    // an honest call still works: at 0 and at a small offset, the same bytes
    const int64_t e0 = vx::pack(win, 128, 0, &u);
    check(e0 > 0 && e0 <= 128 && guards_ok(), "vox: an honest vox_pack still returns its end");
    std::vector<uint8_t> first(win, win + e0);
    const int64_t e8 = vx::pack(win, 128, 8, &u);
    check(e8 == e0 + 8 && guards_ok() && std::equal(first.begin(), first.end(), win + 8), "vox: vox_pack at an offset writes the same record there");
}

// ---- the bench cart: golden frames ----
struct VoxGold { int tick; uint32_t fb, world; int units; };
static const int kVoxTicks[] = {17, 40, 90, 140, 200, 300, 380, 430, 520, 640};

static void sec_golden(bool write, const std::string& path) {
    cold_start_defaults();
    const std::string src = fixture("vox_bench.ember");
    check(load(src, 1) == 0, "vox: the bench cart loads: " + dgs());
    std::vector<VoxGold> got;
    int frames_ok = 0;
    bool fb_valid = true;
    int cart_t = 0;
    for (int t = 1; t <= kVoxTicks[sizeof kVoxTicks / sizeof *kVoxTicks - 1]; ++t) {
        const int rc = ec_tick(0);
        if (rc != 0) { check(false, "vox: the bench cart traps at tick " + std::to_string(t)); return; }
        cart_t = t;
        for (int k : kVoxTicks)
            if (k == t) {
                VoxGold g;
                g.tick = t;
                g.fb = uint32_t(ec_stat(3));
                g.world = uint32_t(ec_stat(17));
                g.units = ec_stat(1);
                got.push_back(g);
                fb_valid = fb_valid && fb_all_valid();
                if (t >= 140) {   // the golden frames show something (the spike's lap-end hash was an empty sky)
                    int blocks = 0;
                    for (int p = 0; p < vx::kRays; ++p) blocks += vx::state().depth[p] != vx::kSky;
                    if (blocks * 100 >= vx::kRays * 30 && distinct_indices() >= 5) ++frames_ok;
                }
            }
    }
    (void)cart_t;
    check(fb_valid, "vox: every bench frame holds only palette indices");
    check(frames_ok >= 5, "vox: the bench frames show blocks over at least 30% of the view with at least 5 colours (" + std::to_string(frames_ok) + " of 7 flight frames)");
    // the island: a dry spawn column, the cairn
    check(vx::get(64, 20, 78) >= 0 && vx::state().sx == 128 && vx::state().sy == 48 && vx::state().sz == 128, "vox: the bench island is 128 x 48 x 128");
    std::string out = "# Written by console_headless_test --write-vox-golden. The bench cart's frame hash (ec_stat 3), world hash (ec_stat 17) and units (ec_stat 1) at the end of each tick. Do not hand-edit.\n";
    for (const VoxGold& g : got) {
        char b[96];
        std::snprintf(b, sizeof b, "vox_bench tick=%d fb=%08x world=%08x units=%d\n", g.tick, g.fb, g.world, g.units);
        out += b;
    }
    if (write) {
        FILE* f = std::fopen(path.c_str(), "wb");
        if (!f || std::fwrite(out.data(), 1, out.size(), f) != out.size()) fail_hard("cannot write " + path);
        else std::printf("vox golden: written to %s\n", path.c_str());
        if (f) std::fclose(f);
        return;
    }
    std::string want;
    if (!read_file(path, &want)) { fail_hard("vox: the golden file " + path + " is missing: run --write-vox-golden"); return; }
    check(want == out, "vox: the bench cart's frame, world and unit hashes equal the golden at every checked tick");
    if (want != out) {
        std::printf("--- vox golden wanted\n%s--- got\n%s", want.c_str(), out.c_str());
    }
}

static void sec_vox(bool write_golden, const std::string& golden_path) {
    section(60, "vox: the block renderer");
    sec_helpers();
    sec_reference();
    sec_distance();
    sec_scenes();
    sec_pick();
    sec_cross();
    sec_plant_light();
    sec_sprites();
    sec_edits();
    sec_bad_args();
    sec_pictures();
    sec_budget();
    sec_lifecycle();
    sec_pack_bounds();
    sec_golden(write_golden, golden_path);
    cold_start_defaults();
}

}  // namespace voxtest
