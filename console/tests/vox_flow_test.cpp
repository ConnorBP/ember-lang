// vox_flow_test: liquids that run (console_vox_flow.cpp) against a plain model of the same rule (docs/planning/plan_FLOW.md section 3), in a bounded and in an endless world.
//   the plain model works the settled state out from nothing (the sources and the solid blocks), sweep by sweep over every cell; the engine gets there by its list, from wherever it was
//   random holes, walls, buckets and dams, some of them in the middle of a flood; after every settling each cell must be equal: block, value, full
//   the light after every settling is the one of a relight from nothing
//   endless: the same over the borders of pieces and regions, pieces that leave in the middle of a flood and come back, a change that runs dry leaves no change
// Prints "vox_flow_test: PASS". `--bench` times the scenes.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "console_vox.hpp"
#include "console_vox_far.hpp"
#include "console_vox_flow.hpp"
#include "console_vox_gpu.hpp"
#include "console_vox_internal.hpp"
#include "console_vox_region.hpp"

using namespace ember::console;
namespace {
int g_checks = 0, g_fails = 0;
void ok(bool c, const std::string& w) { ++g_checks; if (!c) { ++g_fails; if (g_fails < 25) std::printf("FAIL %s\n", w.c_str()); } }
uint32_t g_seed = 1;
int rnd(int n) { g_seed = g_seed * 1103515245u + 12345u; return int(((g_seed >> 8) & 0xffffff) / double(0x1000000) * n); }
constexpr int WATER = 5, RUN = 125, SLAG = 101, SLAGRUN = 126, CLINK = 100, ROCK = 3, REED = 19, STAIR = 20, SLAB = 21, GLOWREED = 22, CLAY = 23;
bool plant(int id) { return id == REED || id == GLOWREED; }

// ---- the plain model: a box of the world, everything outside it is wall ----
struct Model {
    int sx, sy, sz, open, chan, fill;
    std::vector<uint8_t> t, v, f;   // t 0 free 1 wall 2 source; v 0..64; f full
    static constexpr int DX[4] = {1, -1, 0, 0}, DZ[4] = {0, 0, 1, -1};
    int id(int x, int y, int z) const { return (x * sz + z) * sy + y; }
    int nb(int i, int d) const {
        const int y = i % sy, c = i / sy, x = c / sz, z = c % sz;
        if (d == 4) return y == 0 ? -1 : i - 1;
        if (d == 5) return y == sy - 1 ? -1 : i + 1;
        const int a = x + DX[d], b = z + DZ[d];
        return a < 0 || b < 0 || a >= sx || b >= sz ? -1 : id(a, y, b);
    }
    bool wall(int i) const { return i < 0 || t[size_t(i)] == 1; }
    bool src(int i) const { return i >= 0 && t[size_t(i)] == 2; }
    bool free_(int i) const { return i >= 0 && t[size_t(i)] == 0; }
    bool full(int i) const { return free_(i) && f[size_t(i)]; }
    bool rests(int i) const { const int b = nb(i, 4); return wall(b) || full(b) || (src(i) && src(b)); }
    int cost(int i) const { int k = 0; for (int d = 0; d < 4; ++d) k += !wall(nb(i, d)); return !chan ? open : k <= 2 ? chan : k == 3 ? open / 2 : open; }
    // a hollow: all that the water in c could come to, sideways and down, is at most `fill` cells in 32 x 32 blocks (empty: it is none)
    std::vector<int> hollow(int c) const {
        std::vector<int> q{c};
        if (!fill) return {};
        std::set<int> seen{c};
        int x0 = 999, x1 = -999, z0 = 999, z1 = -999;
        for (size_t h = 0; h < q.size(); ++h) {
            const int col = q[h] / sy, x = col / sz, z = col % sz;
            x0 = std::min(x0, x); x1 = std::max(x1, x); z0 = std::min(z0, z); z1 = std::max(z1, z);
            for (int d = 0; d < 5; ++d) { const int e = nb(q[h], d); if (free_(e) && seen.insert(e).second) q.push_back(e); }
            if (int(q.size()) > fill || x1 - x0 >= 32 || z1 - z0 >= 32) return {};
        }
        return q;
    }
    mutable std::vector<int8_t> known;
    bool leads_on(int b) const {   // a source, or a free cell that lies in no hollow
        if (src(b)) return true;
        if (!free_(b)) return false;
        int8_t& k = known[size_t(b)];
        if (k < 0) k = hollow(b).empty() ? 1 : 0;
        return k == 1;
    }
    int ways(int n) const {
        int a[4] = {99, 99, 99, 99}, fr = 0;
        for (int d = 0; d < 4; ++d) {
            const int s = nb(n, d);
            if (!free_(s)) continue;
            fr |= 1 << d;
            std::set<int> seen{n, s};
            std::vector<int> r{s};
            for (int k = 1; k <= 4 && !r.empty() && a[d] == 99; ++k) {
                std::vector<int> nx;
                for (int c : r) {
                    if (leads_on(nb(c, 4))) { a[d] = k; break; }
                    for (int e = 0; e < 4; ++e) { const int q = nb(c, e); if (free_(q) && seen.insert(q).second) nx.push_back(q); }
                }
                r = nx;
            }
        }
        const int m = *std::min_element(a, a + 4);
        if (m == 99) return fr;
        int o = 0;
        for (int d = 0; d < 4; ++d) if (a[d] == m) o |= 1 << d;
        return o;
    }
    int value(int c) const {
        const int up = nb(c, 5);
        if (up >= 0 && (src(up) || v[size_t(up)] > 0)) return 64;
        int best = 0;
        const int k = cost(c);
        for (int d = 0; d < 4; ++d) {
            const int n = nb(c, d);
            if (n < 0) continue;
            const int vn = src(n) ? 64 : free_(n) ? v[size_t(n)] : 0;
            if (vn - k > best && rests(n) && (ways(n) >> (d ^ 1) & 1)) best = vn - k;
        }
        return best;
    }
    bool settle() {
        const int n = sx * sy * sz;
        v.assign(size_t(n), 0); f.assign(size_t(n), 0); known.assign(size_t(n), -1);
        std::vector<std::vector<int>> hol(static_cast<size_t>(n)); std::vector<uint8_t> asked(static_cast<size_t>(n), 0);
        for (int round = 0; round < 5000; ++round) {
            bool ch = false;
            for (int i = 0; i < n; ++i) {
                if (!free_(i)) continue;
                const int w = value(i);
                if (w != v[size_t(i)]) { v[size_t(i)] = uint8_t(w); ch = true; }
                if (w == 0 || !fill) continue;
                if (!asked[size_t(i)]) { asked[size_t(i)] = 1; hol[size_t(i)] = hollow(i); }
                for (int c : hol[size_t(i)]) if (!f[size_t(c)]) { f[size_t(c)] = 1; ch = true; }
            }
            if (!ch) return true;
        }
        return false;
    }
};
constexpr int Model::DX[4];
constexpr int Model::DZ[4];

void blocks() {
    int64_t u = 0;
    vox::set_block(ROCK, 0, 0, 0, &u); vox::set_block(CLINK, 0, 0, 0, &u);
    vox::set_block(WATER, 0, 0, 1, &u); vox::set_block(RUN, 0, 0, 1, &u);
    vox::set_block(SLAG, 0, 0, 1 | 12 * 16, &u); vox::set_block(SLAGRUN, 0, 0, 1 | 12 * 16, &u);
    vox::set_block(REED, 0, 0, 256, &u);
    vox::set_block(9, 0, 0, 14 * 16, &u);
    vox::set_block(STAIR, 0, 0, (vox::kShapeStairs + 1) << 8, &u); vox::set_block(SLAB, 0, 0, vox::kShapeSlabLow << 8 | 11 * 16, &u); vox::set_block(GLOWREED, 0, 0, 256 | 9 * 16, &u);
    vox::set_block(CLAY, 0, 0, 0, &u);
}
int64_t how(int reach, int ticks, int fill, int chan) { return reach | ticks << 4 | int64_t(fill) << 12 | int64_t(chan) << 24; }
int settle(int most) {   // ticks until nothing is to be done
    int quiet = 0, n = 0;
    while (n < most && quiet < 60) { const int64_t l = vox::flow_stat().waves; vox::flow_tick(); ++n; quiet = vox::flow_stat().waves == l ? quiet + 1 : 0; }
    return n;
}
void put(int64_t x, int64_t y, int64_t z, int id) { int64_t u = 0; bool bad = false; vox::set(x, y, z, id, &u, &bad); }

// shapes: walls that let light through (stairs, a slab that glows) and plants, also put into water that runs
void bounded(int runs, int reach, int fill, int chan, bool shapes = false) {
    int settled = 0;
    for (int r = 0; r < runs && g_fails < 5; ++r) {
        vox::reset();
        const int sx = 16 + rnd(5), sy = 16, sz = 16 + rnd(5), kind = rnd(3);
        int64_t u = 0;
        vox::new_world(sx, sy, sz, &u);
        blocks();
        for (int x = 0; x < sx; ++x) for (int z = 0; z < sz; ++z) { const int h = kind == 0 ? 3 + rnd(2) : kind == 1 ? 2 + (x + z) / 6 : 4; for (int y = 0; y < h; ++y) put(x, y, z, ROCK); }
        while (!vox::relight(&u)) {}
        ok(vox::flow_define(WATER, RUN, how(reach, 4, fill, chan), 0), "vox_flow takes the water");
        Model m{sx, sy, sz, 64 / (reach + 1), chan, fill, {}, {}, {}, {}};
        for (int k = 0; k < 24; ++k) {
            const int e = rnd(10), x = rnd(sx), z = rnd(sz), y = rnd(sy);
            if (e < 4) { const int y1 = 1 + rnd(5), a1 = std::min(sx, x + 1 + rnd(3)), b1 = std::min(sz, z + 1 + rnd(3)); for (int a = x; a < a1; ++a) for (int b = z; b < b1; ++b) put(a, y1, b, 0); }
            else if (e < 6 && shapes) { static const int kPut[5] = {STAIR, SLAB, REED, GLOWREED, 9}; for (int n = 1 + rnd(4); n > 0; --n) put(rnd(sx), 1 + rnd(5), rnd(sz), kPut[rnd(5)]); }
            else if (e < 6) put(x, 1 + rnd(5), z, rnd(4) == 0 ? 9 : ROCK);
            else if (e < 8) put(x, y, z, WATER);
            else if (e == 8) { bool bad = false; vox::ball(x | y << 8 | z << 16, 4 + rnd(9), rnd(3) ? 0 : ROCK, -1, &u, &bad); }
            else { std::vector<int> c; for (int i = 0; i < sx * sy * sz; ++i) if (vox::state().cells[i] == WATER) c.push_back(i); if (!c.empty()) { const int i = c[size_t(rnd(int(c.size())))]; put(i / sy / sz, i % sy, i / sy % sz, 0); } }
            if (rnd(3) == 0) { for (int q = rnd(30); q > 0; --q) vox::flow_tick(); if (shapes) ok(vox::light_check(), "in the middle of a flood the light is the one of a relight"); continue; }
            const int n = settle(60000);
            ok(n < 60000, "it settles");
            ++settled;
            m.t.assign(size_t(sx * sy * sz), 0);
            const uint8_t* c = vox::state().cells;
            for (size_t i = 0; i < m.t.size(); ++i) m.t[i] = (c[i] & 0x80) || c[i] == RUN || plant(c[i]) ? 0 : c[i] == WATER ? 2 : 1;
            ok(m.settle(), "the plain model settles");
            int bad = 0, first = -1, thin = 0;
            for (size_t i = 0; i < m.t.size(); ++i) {
                if (m.t[i] != 0) continue;
                const int v = c[i] == RUN ? vox::state().xl[i] & 127 : 0, f = c[i] == RUN ? vox::state().xl[i] >> 7 : 0;
                if (c[i] == RUN && v == 0 && f == 0) ++thin;
                if (v != m.v[i] || f != m.f[i]) { ++bad; if (first < 0) first = int(i); }
            }
            ok(bad == 0, "run " + std::to_string(r) + " edit " + std::to_string(k) + ": " + std::to_string(bad) + " cells differ" + (first < 0 ? "" : ", the first at " + std::to_string(first / sy / sz) + " " + std::to_string(first % sy) + " " + std::to_string(first / sy % sz) + ": model " + std::to_string(m.v[size_t(first)]) + "/" + std::to_string(m.f[size_t(first)]) + " engine " + std::to_string(c[first] == RUN ? vox::state().xl[first] & 127 : -1) + "/" + std::to_string(vox::state().xl[first] >> 7)));
            ok(thin == 0, "no cell is left that runs without water: " + std::to_string(thin));
            ok(vox::light_check(), "the light is the one of a relight");
            if (bad) break;
        }
    }
    std::printf("bounded%s, reach %d, hollows of %d, channel %d: %d worlds, %d settled states equal the plain model\n", shapes ? " with shapes and plants" : "", reach, fill, chan, runs, settled);
}

// the present state against the plain model, in a bounded world
int unlike(int sx, int sy, int sz, int reach, int fill, int chan) {
    Model m{sx, sy, sz, 64 / (reach + 1), chan, fill, {}, {}, {}, {}};
    m.t.assign(size_t(sx * sy * sz), 0);
    const uint8_t* c = vox::state().cells;
    for (size_t i = 0; i < m.t.size(); ++i) m.t[i] = (c[i] & 0x80) || c[i] == RUN ? 0 : c[i] == WATER ? 2 : 1;
    ok(m.settle(), "the plain model settles");
    int bad = 0;
    for (size_t i = 0; i < m.t.size(); ++i) if (m.t[i] == 0) bad += (c[i] == RUN ? vox::state().xl[i] : 0) != (m.v[i] | m.f[i] << 7);
    return bad;
}
// changes that matter far from where they are made
void far_off() {
    int64_t u = 0;
    auto begin = [&](int fill) {
        vox::reset();
        vox::new_world(48, 16, 24, &u);
        blocks();
        for (int x = 0; x < 48; ++x) for (int z = 0; z < 24; ++z) for (int y = 0; y < 6; ++y) put(x, y, z, ROCK);
        while (!vox::relight(&u)) {}
        vox::flow_define(WATER, RUN, how(7, 4, fill, 1), 0);
    };
    begin(0);
    put(20, 6, 12, WATER); settle(5000);
    ok(unlike(48, 16, 24, 7, 0, 1) == 0, "a bucket on level ground");
    put(24, 5, 12, 0); settle(5000);          // a hole four steps away: from now on all of it goes there
    ok(unlike(48, 16, 24, 7, 0, 1) == 0, "a hole four steps from a source turns the water: " + std::to_string(unlike(48, 16, 24, 7, 0, 1)) + " cells differ");
    begin(100);
    for (int x = 4; x < 44; ++x) for (int z = 10; z < 14; ++z) put(x, 5, z, 0);          // a trench of 160 cells: too large to fill
    put(4, 6, 10, WATER); settle(8000);
    ok(unlike(48, 16, 24, 7, 100, 1) == 0, "water runs into a long trench");
    for (int z = 10; z < 14; ++z) put(28, 5, z, ROCK);                                       // a dam where no water has come: 96 cells are left, they fill
    settle(8000);
    ok(unlike(48, 16, 24, 7, 100, 1) == 0, "a dam far from the water makes a hollow that fills: " + std::to_string(unlike(48, 16, 24, 7, 100, 1)) + " cells differ");
    ok((vox::flow_level(20, 5, 12) & 31) == 8, "it is full");
    begin(100);
    for (int x = 4; x < 24; ++x) for (int z = 10; z < 14; ++z) put(x, 5, z, 0);          // a basin of 80 cells with a shaft of three in it: full
    for (int y = 2; y < 5; ++y) put(20, y, 12, 0);
    put(4, 6, 10, WATER); settle(8000);
    ok(unlike(48, 16, 24, 7, 100, 1) == 0 && (vox::flow_level(20, 5, 11) & 31) == 8, "a basin with a shaft is full");
    for (int x = 21; x < 39; ++x) put(x, 2, 12, 0);                                          // at the foot of the shaft a tunnel is dug: 101 cells, too large; the foot itself stays full
    settle(8000);
    ok(unlike(48, 16, 24, 7, 100, 1) == 0, "a hollow that grows at its foot past its limit sinks at its top: " + std::to_string(unlike(48, 16, 24, 7, 100, 1)) + " cells differ");
    begin(300);
    for (int x = 4; x < 24; ++x) for (int z = 10; z < 14; ++z) for (int y = 3; y < 6; ++y) put(x, y, z, 0);   // a basin three deep, full
    put(4, 6, 10, WATER); settle(8000);
    ok(unlike(48, 16, 24, 7, 300, 1) == 0, "a basin three deep is full");
    for (int x = 24; x < 28; ++x) for (int z = 10; z < 14; ++z) put(x, 3, z, 0);             // wider at its foot and, at once, a cell more at its rim: the layer between them stays full and says nothing
    put(24, 5, 12, 0);
    settle(8000);
    ok(unlike(48, 16, 24, 7, 300, 1) == 0, "a hollow dug wider at its foot and at its rim is full in both: " + std::to_string(unlike(48, 16, 24, 7, 300, 1)) + " cells differ");
}

// ---- an endless world ----
constexpr int B = 44;   // the box compared with the plain model: -B .. B - 1 each way
int land_height(int64_t x, int64_t z) { return 9 + int(((x >> 3) * 7 + (z >> 3) * 5) & 1); }
bool river(int64_t x) { return x >= 6 && x < 15; }
bool land(void*, int64_t x0, int64_t z0, int64_t* units) {
    int64_t u = 0; bool bad = false;
    for (int64_t x = x0; x < x0 + 16; ++x) for (int64_t z = z0; z < z0 + 16; ++z) {
        if (x >= -40 && x < -30 && z >= -5 && z < 5) { vox::box(vox::wide_place(x, 0, z), vox::wide_place(x, 5, z), ROCK, -1, &u, &bad); vox::box(vox::wide_place(x, 6, z), vox::wide_place(x, 8, z), WATER, -1, &u, &bad); continue; }   // a pond of 300 cells
        const int h = river(x) ? 6 : river(x - 1) || river(x + 1) ? 10 : land_height(x, z);
        vox::box(vox::wide_place(x, 0, z), vox::wide_place(x, h - 1, z), ROCK, -1, &u, &bad);
        if (river(x)) vox::box(vox::wide_place(x, 6, z), vox::wide_place(x, 8, z), WATER, -1, &u, &bad);
        else if (((x * 5 + z * 3) & 31) == 0 && !river(x - 1) && !river(x + 1)) vox::set(x, h, z, REED, &u, &bad);
    }
    *units = 1000;
    return true;
}
struct Store { std::vector<std::pair<std::pair<int64_t, int64_t>, std::vector<uint8_t>>> files; } g_store;
void host() {   // the host: takes the console's jobs, keeps the files
    int64_t o[6];
    for (int n = 0; n < 40; ++n) {
        const int k = vox::reg_next(o);
        if (!k) return;
        const std::pair<int64_t, int64_t> key{o[1], o[2]};
        if (k == vox::kRegLoad) {
            int st = 0, len = 0;
            for (const auto& f : g_store.files) if (f.first == key) { st = 1; len = int(f.second.size()); std::memcpy(vox::reg_buffer(), f.second.data(), f.second.size()); }
            vox::reg_loaded(o[0], o[1], o[2], st, len);
        } else if (k == vox::kRegWrite) {
            std::vector<uint8_t> b(vox::reg_req_data(), vox::reg_req_data() + o[4]);
            bool had = false;
            for (auto& f : g_store.files) if (f.first == key) { f.second = b; had = true; }
            if (!had) g_store.files.push_back({key, b});
            vox::reg_written(o[0], o[1], o[2], o[3], 1);
        } else if (k == vox::kRegErase) vox::reg_erased(o[0], 1);
        else vox::reg_listed(0, 0);
    }
}
void tick() { int made = 0; vox::reg_tick(); host(); vox::land_step(400000, land, nullptr, &made); vox::flow_tick(); }
void ready(int r) { int64_t u = 0; for (int n = 0; n < 20000 && vox::ready_radius(&u) < r; ++n) tick(); ok(vox::ready_radius(&u) >= r, "the land is there"); }
void open_world() {
    int64_t u = 0;
    vox::reg_attach(true);
    vox::reg_set_world(77);
    vox::endless_new(1, &u);
    blocks();
    ok(vox::flow_define(WATER, RUN, how(7, 4, 200, 1), 0), "vox_flow in an endless world");
    vox::set_cam(0, 12 * 256, 0);
    ready(100);
}
int esettle(int most) { int quiet = 0, n = 0; while (n < most && quiet < 60) { const int64_t l = vox::flow_stat().waves; tick(); ++n; quiet = vox::flow_stat().waves == l ? quiet + 1 : 0; } return n; }
int ecell(int x, int y, int z) { return int(vox::world_cell(x, y, z)); }
int estate(int x, int y, int z) { int px, pz; if (!vox::win_locate(x, z, &px, &pz)) return -1; const vox::State& S = vox::state(); return S.xl[(int64_t(px) * S.sz + pz) * S.sy + y]; }
bool g_edge = false;
void compare(const std::string& what) {
    Model m{2 * B, 24, 2 * B, 8, 1, 200, {}, {}, {}, {}};
    m.t.assign(size_t(m.sx * m.sy * m.sz), 0);
    for (int x = 0; x < 2 * B; ++x) for (int z = 0; z < 2 * B; ++z) for (int y = 0; y < 24; ++y) { const int c = ecell(x - B, y, z - B); m.t[size_t(m.id(x, y, z))] = (c & 0x80) || c == RUN || c == REED ? 0 : c == WATER ? 2 : 1; }
    ok(m.settle(), "the plain model settles");
    int bad = 0; std::string first;
    g_edge = false;
    for (int x = 0; x < 2 * B; ++x) for (int z = 0; z < 2 * B; ++z) for (int y = 0; y < 24; ++y) {
        const size_t i = size_t(m.id(x, y, z));
        if (m.t[i] != 0) continue;
        if ((x < 2 || z < 2 || x > 2 * B - 3 || z > 2 * B - 3) && m.v[i]) g_edge = true;
        const int c = ecell(x - B, y, z - B), st = c == RUN ? estate(x - B, y, z - B) : 0;
        if ((st & 127) != m.v[i] || (st >> 7) != m.f[i]) { if (!bad) first = std::to_string(x - B) + " " + std::to_string(y) + " " + std::to_string(z - B) + ": model " + std::to_string(m.v[i]) + "/" + std::to_string(m.f[i]) + " engine " + std::to_string(st & 127) + "/" + std::to_string(st >> 7) + " cell " + std::to_string(c); ++bad; }
    }
    if (!g_edge) ok(bad == 0, what + ": " + std::to_string(bad) + " cells differ, the first at " + first);
}
void endless(int runs) {
    int settled = 0, edges = 0;
    for (int r = 0; r < runs && g_fails < 5; ++r) {
        vox::reset();
        g_store.files.clear();
        open_world();
        std::set<std::tuple<int, int, int>> mine;   // the cells the player changed
        for (int k = 0; k < 14; ++k) {
            const int e = rnd(13), x = rnd(3) ? 3 + rnd(14) : rnd(34) - 17, z = rnd(34) - 17, y = 6 + rnd(5);
            auto w = [&](int a, int b, int c, int id) { const int now = ecell(a, b, c); if (id == 0 ? now == RUN || (now & 0x80) : now == id) return; put(a, b, c, id); mine.insert({a, b, c}); };
            if (e < 5) { const int nx = 1 + rnd(4), nz = 1 + rnd(4), y1 = 6 + rnd(4); for (int a = x; a < x + nx; ++a) for (int c = z; c < z + nz; ++c) if (ecell(a, y1, c) != WATER) w(a, y1, c, 0); }
            else if (e < 7) w(x, y, z, ROCK);
            else if (e < 9) w(x, 10 + rnd(4), z, WATER);
            else if (e == 9) { std::vector<std::tuple<int, int, int>> c; for (const auto& q : mine) if (ecell(std::get<0>(q), std::get<1>(q), std::get<2>(q)) == WATER) c.push_back(q); if (!c.empty()) { const auto q = c[size_t(rnd(int(c.size())))]; w(std::get<0>(q), std::get<1>(q), std::get<2>(q), 0); } }
            else if (e == 10) {   // the player goes far away in the middle of it, and comes back
                for (int q = rnd(40); q > 0; --q) tick();
                vox::set_cam(3000 * 256, 12 * 256, 0); ready(60);
                vox::set_cam((rnd(200) - 100) * 256, 12 * 256, 0); for (int q = rnd(200); q > 0; --q) tick();
                vox::set_cam(0, 12 * 256, 0); ready(100);
            } else if (e == 12) {   // water runs to the edge of the made land and waits there: the window ends at x -16 or at 15 while one stands to the side
                const int side = rnd(2) ? 1 : -1;
                vox::set_cam((side > 0 ? 120 : -120) * 256, 12 * 256, 0); ready(110);
                const int bx = side > 0 ? -14 + rnd(3) : 1 + rnd(4);
                if (ecell(bx, 11, z) & 0x80) w(bx, 11, z, WATER);
                for (int q = 150; q > 0; --q) tick();
                vox::set_cam(0, 12 * 256, 0); ready(100);
            } else {              // the console is switched off in the middle of it: what the store holds comes back
                for (int q = rnd(40); q > 0; --q) tick();
                vox::reg_flush();
                for (int q = 0; q < 200 && vox::reg_busy(); ++q) { vox::reg_tick(); host(); }
                vox::reset();
                open_world();
            }
            if (rnd(3) == 0) { for (int q = rnd(30); q > 0; --q) tick(); continue; }
            ok(esettle(60000) < 60000, "it settles");
            ++settled;
            compare("endless run " + std::to_string(r) + " step " + std::to_string(k) + " (" + std::to_string(e) + ")");
            if (g_edge) ++edges;
            ok(vox::light_check(), "endless: the light is the one of a relight");
            // what is stored: the player's own changes, the wet cells and what was washed away; nothing else
            int extra = 0, lost = 0;
            for (int s = 0; s < 256; ++s) {
                vox::Edits v; int64_t cx, cz;
                if (!vox::win_piece_at(s, &cx, &cz) || !vox::win_collect_edits(s, &v)) continue;
                for (const auto& c : v) {
                    const int a = int(cx * 16) + (c.first >> 10), b = c.first & 63, d = int(cz * 16) + ((c.first >> 6) & 15);
                    const bool reed = !river(a) && ((a * 5 + d * 3) & 31) == 0 && b == land_height(a, d) && !river(a - 1) && !river(a + 1);
                    if (!mine.count({a, b, d}) && (c.second & 127) != RUN && !reed) ++extra;
                }
            }
            for (const auto& q : mine) { int px, pz; if (vox::win_locate(std::get<0>(q), std::get<2>(q), &px, &pz) && !vox::win_cell_edited(px, std::get<1>(q), pz)) ++lost; }
            ok(extra == 0, "cells that ran dry are no change: " + std::to_string(extra));
            ok(lost == 0, "the player's own changes stay changes: " + std::to_string(lost));
            if (g_fails) break;
        }
        vox::reg_attach(false);
    }
    std::printf("endless: %d worlds, %d settled states equal the plain model (%d of them reached the edge of the box and were not compared)\n", runs, settled, edges);
}
int count(int id, int x0, int x1, int z0, int z1);
// the edge of the made land: water waits there and goes on when the land has come; a hollow that is cut by the edge is not taken for a closed one
void edge_of_land() {
    vox::reset();
    int64_t u = 0; bool bad = false;
    vox::endless_new(1, &u);
    blocks();
    vox::flow_define(WATER, RUN, how(7, 4, 200, 1), 0);
    vox::set_cam(120 * 256, 12 * 256, 0);       // the window begins at x -16
    ready(118);
    ok(ecell(-17, 5, 20) == -1 && ecell(-16, 5, 20) == ROCK, "the land ends at x -16: " + std::to_string(ecell(-17, 5, 20)) + " " + std::to_string(ecell(-16, 5, 20)));
    vox::box(vox::wide_place(-16, 7, 20), vox::wide_place(-8, 7, 22), 0, -1, &u, &bad);    // a trench up to the edge, open over it
    vox::box(vox::wide_place(-16, 8, 20), vox::wide_place(-8, 12, 22), 0, -1, &u, &bad);
    put(-9, 9, 21, WATER);
    esettle(4000);
    ok(estate(-12, 7, 21) >> 7 == 0 && (estate(-12, 7, 21) & 127) > 0, "a hollow that is cut by the edge of the land is not full");
    ok((estate(-16, 7, 21) & 127) > 0, "the water has come to the edge");
    vox::set_cam(0, 12 * 256, 0);
    ready(100);
    esettle(8000);
    compare("the land behind the edge has come");
    ok(estate(-12, 7, 21) >> 7 == 1, "and now it is full");
    // the same without a hollow: a film that waited at the edge
    vox::reset();
    vox::endless_new(1, &u);
    blocks();
    vox::flow_define(WATER, RUN, how(7, 4, 0, 1), 0);
    vox::set_cam(120 * 256, 12 * 256, 0);
    ready(118);
    vox::box(vox::wide_place(-16, 12, 6), vox::wide_place(-8, 12, 18), ROCK, -1, &u, &bad);
    put(-12, 13, 12, WATER);
    esettle(4000);
    vox::set_cam(0, 12 * 256, 0);
    ready(100);
    esettle(8000);
    ok(count(RUN, -30, -17, 0, 30) > 0, "a film goes on over the edge when the land has come");
}
int count(int id, int x0, int x1, int z0, int z1) { int n = 0; for (int x = x0; x <= x1; ++x) for (int z = z0; z <= z1; ++z) for (int y = 0; y < 24; ++y) n += ecell(x, y, z) == id; return n; }
// `busy`: a cart beside it keeps every tick of the running at its budget
void ponds(bool busy = false) {
    vox::reset();
    g_store.files.clear();
    int64_t u = 0; bool bad = false;
    vox::endless_new(1, &u);
    blocks();
    vox::flow_define(WATER, RUN, how(7, 12, 200, 1) | int64_t(1000) << 28, 0);
    vox::set_cam(0, 12 * 256, 0);
    ready(100);
    esettle(500);
    ok(count(WATER, -40, -31, -5, 4) == 300 && vox::flow_stat().wrote == 0, "a pond nobody touched stays as it is");
    auto box = [&](int x0, int y0, int z0, int x1, int y1, int z1, int id) { vox::box(vox::wide_place(x0, y0, z0), vox::wide_place(x1, y1, z1), id, -1, &u, &bad); };
    box(-29, 1, -8, -12, 4, 8, 0);              // a cave
    box(-30, 4, 0, -30, 8, 0, 0);               // a shaft from the pond's edge down into it, as deep as the pond
    int64_t t = 0;
    vox::flow_stat() = vox::FlowStat();
    for (; t < (busy ? 6000 : 40000) && (t % 16 || count(WATER, -40, -31, -5, 4) > 0); ++t) {
        if (busy) for (int i = 0; i < 600; ++i) vox::set(5 - (i % 40), 8, 60 + i / 40, t & 1 ? 0 : ROCK, &u, &bad);
        tick();
    }
    if (busy) { ok(count(WATER, -40, -31, -5, 4) == 0, "a pond beside a cart that never lets the running rest runs out, too: " + std::to_string(count(WATER, -40, -31, -5, 4)) + " sources left after " + std::to_string(t) + " ticks"); return; }
    const vox::FlowStat ps = vox::flow_stat();
    ok(ps.worst_units <= vox::kFlowTickUnits + 1024 * 600 + 300000, "a pond that runs out: no tick of the running goes beyond its budget (" + std::to_string(ps.worst_units) + " units)");
    std::printf("ponds: the dearest tick of the running used %lld units, %.3f ms here (mean %.3f ms, %lld ticks)\n", (long long)ps.worst_units, ps.worst_ns / 1e6, ps.ns / 1e6 / double(std::max<int64_t>(1, ps.ticks)), (long long)ps.ticks);
    esettle(8000);
    ok(count(WATER, -40, -31, -5, 4) == 0, "the pond runs out through a hole at its foot: " + std::to_string(count(WATER, -40, -31, -5, 4)) + " sources left after " + std::to_string(t) + " ticks");
    ok(count(RUN, -44, 5, -20, 20) == 0, "and all that ran is dry: " + std::to_string(count(RUN, -44, 5, -20, 20)));
    std::printf("ponds: 300 cells run out in %lld ticks\n", (long long)t);
    const int r0 = count(WATER, 6, 14, -20, 20);
    box(5, 8, 0, 5, 8, 0, 0); box(-12, 4, 0, 4, 8, 0, 0);
    for (int i = 0; i < 3000; ++i) tick();
    ok(count(WATER, 6, 14, -20, 20) == r0, "a river gives for ever");
    ok(count(RUN, -44, 5, -20, 20) > 5, "and runs into the cave");
}

// ---- what a player or a cart may do that the random worlds above do not ----
double wall_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
constexpr int64_t kItem = 1024 * 1600;                             // the dearest single piece of work: a layer of the largest hollow, written at once
constexpr int64_t kMostUnits = vox::kFlowTickUnits + 2 * kItem;    // a tick starts nothing beyond its budget but for the first piece of work of each liquid
constexpr double kMostMs = 250;                                    // a tick that forgets its budget takes seconds here; one that keeps it well under a millisecond
void fill(int x0, int y0, int z0, int x1, int y1, int z1, int id) { int64_t u = 0; bool bad = false; vox::box(x0 | y0 << 8 | z0 << 16, x1 | y1 << 8 | z1 << 16, id, -1, &u, &bad); }
void slab(int sx, int sy, int sz) {
    int64_t u = 0;
    vox::reset(); vox::new_world(sx, sy, sz, &u); blocks();
    fill(0, 0, 0, sx - 1, 5, sz - 1, ROCK);
    while (!vox::relight(&u)) {}
}
struct Worst { double ms = 0; int64_t units = 0; int n = 0; };
Worst ticks(int n) { Worst w; for (int i = 0; i < n; ++i) { const double a = wall_ms(); const int64_t u = vox::flow_tick(); w.ms = std::max(w.ms, wall_ms() - a); w.units = std::max(w.units, u); } return w; }
Worst rest(int most) {   // until nothing is to be done
    Worst w; int quiet = 0;
    while (w.n < most && quiet < 400) { const int64_t l = vox::flow_stat().waves, b = vox::flow_stat().basin; const Worst t = ticks(1); ++w.n; w.ms = std::max(w.ms, t.ms); w.units = std::max(w.units, t.units); quiet = vox::flow_stat().waves == l && vox::flow_stat().basin == b ? quiet + 1 : 0; }
    return w;
}
int tell(const Worst& w, const char* what) { ok(w.units <= kMostUnits && w.ms < kMostMs, std::string(what) + ": the dearest tick took " + std::to_string(w.ms) + " ms and " + std::to_string(w.units) + " units"); return 0; }

// another world: nothing runs there until the cart says so again (the Long Land's liquids ran in the islands one went to from it)
void another_world() {
    int64_t u = 0; bool bad = false;
    slab(64, 16, 64);
    vox::flow_define(WATER, RUN, how(7, 4, 512, 1), 0);
    put(20, 6, 20, WATER); settle(4000);
    ok(vox::get(22, 6, 20) == RUN, "another world: water runs in the first one");
    vox::new_world(64, 16, 64, &u);
    fill(0, 0, 0, 63, 5, 63, ROCK);
    while (!vox::relight(&u)) {}
    vox::set(20, 6, 20, WATER, &u, &bad);
    ok(u < 100, "another world: a write costs there what it costs without running liquids: " + std::to_string(u));
    ticks(200);
    ok(!vox::flow_on() && vox::get(22, 6, 20) == 0 && vox::get(20, 6, 20) == WATER, "another world: its water stands still");
    // the same world made again under the cart's feet (a store comes, its regions are erased): the liquids stay
    vox::reset();
    vox::reg_attach(true);
    vox::reg_set_world(78);
    vox::endless_new(1, &u); blocks();
    vox::flow_define(WATER, RUN, how(7, 4, 200, 1), 0);
    vox::reg_erase_world(78);
    host();
    vox::set_cam(0, 12 * 256, 0);
    ready(60);
    ok(vox::flow_on(), "the same world, its store erased: its liquids are still there");
    put(-20, 12, 0, WATER);
    for (int i = 0; i < 200; ++i) tick();
    ok(ecell(-21, 11, 0) == RUN || ecell(-20, 11, 0) == RUN || ecell(-21, 12, 0) == RUN, "and its water runs");
    vox::reg_attach(false);
}
// definitions that would make a liquid out of itself, or give one block two parts
void refused() {
    int64_t u = 0; bool bad = false;
    const int64_t w = how(7, 4, 512, 1), g = how(3, 4, 0, 2);
    slab(64, 32, 64);
    fill(0, 6, 0, 63, 24, 63, SLAG);
    ok(vox::flow_define(WATER, RUN, w, 0), "water is taken");
    ok(!vox::flow_define(SLAG, SLAGRUN, g, WATER | WATER << 8), "slag that makes water beside water is refused");
    ok(!vox::flow_define(SLAG, SLAGRUN, g, WATER | RUN << 8) && !vox::flow_define(SLAG, SLAGRUN, g, WATER | SLAG << 8) && !vox::flow_define(SLAG, SLAGRUN, g, WATER | SLAGRUN << 8), "nor what is running or the liquid itself");
    ok(!vox::flow_define(RUN, SLAGRUN, g, 0) && !vox::flow_define(SLAG, WATER, g, 0) && !vox::flow_define(SLAG, RUN, g, 0), "a block has one part");
    ok(!vox::flow_define(WATER, SLAGRUN, w, 0), "a liquid that runs keeps its running block");
    vox::set_block(24, 0, 0, 1 | 256, &u);
    ok(!vox::flow_define(SLAG, 24, g, 0), "a running block is no plant");
    ok(vox::flow_define(SLAG, SLAGRUN, g, WATER | CLINK << 8), "slag that makes clinker is taken");
    ok(!vox::flow_define(WATER, RUN, w, SLAG | SLAG << 8) && !vox::flow_define(WATER, RUN, w, SLAG | SLAGRUN << 8), "and water cannot make slag afterwards");
    vox::set(30, 12, 30, WATER, &u, &bad);   // (refused definitions took a sea of the other liquid for a chain without an end)
    ok(u > 0 && u < 100000 && vox::get(31, 12, 30) == CLINK, "a source put into a sea of the other liquid has a price: " + std::to_string(u));
    tell(ticks(200), "a source in a sea of the other");
    // the same call every tick changes nothing; other numbers count from now on
    slab(64, 16, 64);
    vox::flow_define(WATER, RUN, how(7, 4, 0, 0), 0);
    put(30, 6, 30, WATER);
    for (int i = 0; i < 400; ++i) { ok(vox::flow_define(WATER, RUN, how(7, 4, 0, 0), 0), "the same call again"); vox::flow_tick(); }
    ok(unlike(64, 16, 64, 7, 0, 0) == 0, "a cart that says vox_flow every tick has the same water");
    vox::flow_define(WATER, RUN, how(3, 4, 0, 0), 0); settle(4000);
    ok(unlike(64, 16, 64, 3, 0, 0) == 0, "a shorter reach counts for the water that runs already");
}
// sixty-four hollows filled in one tick, then all of them cut off in one tick; and the list full
void many_hollows() {
    slab(256, 16, 256);
    vox::flow_define(WATER, RUN, how(7, 4, 1024, 1), 0);
    for (int a = 0; a < 8; ++a) for (int b = 0; b < 8; ++b) fill(a * 32, 5, b * 32, a * 32 + 30, 5, b * 32 + 30, 0);
    ticks(300);
    for (int a = 0; a < 8; ++a) for (int b = 0; b < 8; ++b) put(a * 32 + 15, 5, b * 32 + 15, WATER);
    Worst w = rest(60000);
    ok(w.n < 60000, "sixty-four hollows come to rest: " + std::to_string(w.n) + " ticks");
    tell(w, "sixty-four hollows filled at once");
    int full = 0;
    for (int a = 0; a < 8; ++a) for (int b = 0; b < 8; ++b) full += (vox::flow_level(a * 32 + 1, 5, b * 32 + 1) & 31) == 8;
    ok(full == 64, "sixty-four hollows are full: " + std::to_string(full));
    for (int a = 0; a < 8; ++a) for (int b = 0; b < 8; ++b) put(a * 32 + 15, 5, b * 32 + 15, 0);
    w = rest(60000);
    ok(w.n < 60000, "and again when they are cut off: " + std::to_string(w.n) + " ticks");
    tell(w, "sixty-four hollows cut off at once");
    int left = 0;
    for (int x = 0; x < 256; ++x) for (int z = 0; z < 256; ++z) left += vox::get(x, 5, z) == RUN;
    ok(left == 0, "sixty-four hollows are dry again: " + std::to_string(left));
}
// a block put into a hollow that is just filling is not washed away
void kept_blocks() {
    slab(256, 16, 64);
    vox::flow_define(WATER, RUN, how(7, 4, 1024, 1), 0);
    int lost = 0, all = 0;
    for (int r = 0; r < 40; ++r) {
        fill(0, 5, 0, 127, 5, 63, ROCK); fill(0, 6, 0, 127, 15, 63, 0); ticks(40);
        for (int i = 0; i < 6; ++i) fill(i * 21, 5, 0, i * 21 + 19, 5, 19, 0);
        ticks(8);
        for (int i = 0; i < 6; ++i) put(i * 21 + 10, 5, 10, WATER);
        ticks(r);
        for (int i = 0; i < 6; ++i) put(i * 21 + 3, 5, 3, i & 1 ? ROCK : 9);
        ticks(200);
        for (int i = 0; i < 6; ++i) { ++all; lost += vox::get(i * 21 + 3, 5, 3) != (i & 1 ? ROCK : 9); }
    }
    ok(lost == 0, "blocks put into a hollow while it fills stay: " + std::to_string(lost) + " of " + std::to_string(all) + " are gone");
}
// water that comes to plants beside a lamp, and the light after every tick; a running block that becomes something else
void washed() {
    int64_t u = 0;
    slab(48, 16, 48);
    vox::flow_define(WATER, RUN, how(7, 4, 0, 0) | int64_t(1) << 40, 0);
    for (int x = 14; x < 28; ++x) for (int z = 14; z < 28; ++z) put(x, 6, z, (x + z) % 3 ? REED : GLOWREED);
    put(18, 7, 20, 9); put(23, 6, 17, 9);
    put(20, 6, 20, WATER);
    int wrong = 0, plants = 0;
    for (int t = 0; t < 80; ++t) { vox::flow_tick(); wrong += !vox::light_check(); }
    for (int64_t e; (e = vox::flow_next()) != -1;) plants += plant(vox::flow_was());
    ok(plants > 40, "plants are washed away and told: " + std::to_string(plants));
    ok(wrong == 0, "the light beside washed plants is right after every tick: wrong after " + std::to_string(wrong));
    ok(vox::get(22, 6, 20) == RUN, "water stands where they stood");
    vox::set_block(RUN, 0, 0, 256, &u);   // a plant now: nothing runs any more, and nothing is written where its light lies
    while (!vox::relight(&u)) {}
    put(21, 6, 20, 0);
    for (int t = 0; t < 80; ++t) vox::flow_tick();
    ok(!vox::flow_on() && vox::get(21, 6, 20) == 0 && vox::light_check(), "a running block that becomes a plant is one");
}
// a hollow that fills with slag in its floor, where no water runs: the still water of the hollow sets it, too
void slag_in_the_floor() {
    slab(48, 16, 48);
    vox::flow_define(WATER, RUN, how(7, 4, 512, 1), 0);
    vox::flow_define(SLAG, SLAGRUN, how(3, 8, 0, 2), WATER | CLINK << 8);
    fill(10, 3, 10, 17, 5, 17, 0);
    put(15, 2, 15, SLAG);
    settle(2000);
    put(10, 6, 10, WATER); settle(8000);
    int beside = 0;
    for (int x = 8; x < 20; ++x) for (int y = 1; y < 8; ++y) for (int z = 8; z < 20; ++z) {
        const int64_t v = vox::get(x, y, z);
        if (v != SLAG && v != SLAGRUN) continue;
        for (int d = 0; d < 6; ++d) { const int64_t q = vox::get(x + (d == 0) - (d == 1), y + (d == 2) - (d == 3), z + (d == 4) - (d == 5)); beside += q == WATER || q == RUN; }
    }
    ok(beside == 0 && vox::get(15, 2, 15) == CLINK && (vox::flow_level(12, 5, 12) & 31) == 8, "slag in the floor of a hollow that fills has set: " + std::to_string(beside) + " sides where it stands at water");
}
// every place it comes to is told, also those that a hollow takes a layer at a time (a hearth under water goes out by it)
void told() {
    slab(48, 16, 48);
    vox::flow_define(WATER, RUN, how(7, 4, 512, 1) | int64_t(1) << 40, 0);
    fill(10, 3, 10, 19, 5, 19, 0);
    settle(200);
    put(10, 6, 10, WATER); settle(8000);
    std::set<int64_t> places;
    for (int64_t e; (e = vox::flow_next()) != -1;) places.insert(e);
    int wet = 0, missed = 0;
    for (int x = 10; x < 20; ++x) for (int y = 3; y < 6; ++y) for (int z = 10; z < 20; ++z) if (vox::get(x, y, z) == RUN) { ++wet; missed += !places.count(x | y << 8 | z << 16); }
    ok(wet == 300 && missed == 0, "a hollow that fills tells each of its cells: " + std::to_string(missed) + " of " + std::to_string(wet) + " were not told");
}
// two liquids at once: the outcome hangs on time, but nowhere does slag stand beside water, no source of water is lost, and each block they make is told once
void two_liquids(int runs) {
    static const int D[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    int settled = 0, made = 0;
    for (int r = 0; r < runs && g_fails < 5; ++r) {
        slab(24, 16, 24);
        vox::flow_define(WATER, RUN, how(7, 4, 300, 1), 0);
        vox::flow_define(SLAG, SLAGRUN, how(3, 8, 0, 2), WATER | CLINK << 8);
        std::set<int> water;
        int told = 0, twice = 0; std::set<int64_t> places;
        auto step = [&]() { vox::flow_tick(); for (int64_t e; (e = vox::flow_next()) != -1;) { const int x = int(e & 255), y = int(e >> 8 & 255), z = int(e >> 16); if (vox::get(x, y, z) == CLINK) { ++told; twice += !places.insert(e).second; } } };
        for (int k = 0; k < 16; ++k) {
            const int x = rnd(24), z = rnd(24), y = 2 + rnd(6), e = rnd(8), key = x | y << 8 | z << 16;
            if (e < 3) { const int x1 = std::min(23, x + rnd(6)), z1 = std::min(23, z + rnd(6)), y0 = 2 + rnd(4); for (int a = x; a <= x1; ++a) for (int c = z; c <= z1; ++c) for (int h = y0; h < 6; ++h) if (vox::get(a, h, c) != WATER) { put(a, h, c, 0); places.erase(a | h << 8 | c << 16); } }
            else if (e < 5) { put(x, y, z, WATER); water.insert(key); places.erase(key); }
            else if (e < 7) { if (!water.count(key)) { put(x, y, z, SLAG); places.erase(key); } }
            else if (!water.count(key)) { put(x, y, z, ROCK); places.erase(key); }
            if (rnd(2)) { for (int q = rnd(30); q > 0; --q) step(); continue; }
            int quiet = 0, n = 0;
            while (n < 20000 && quiet < 60) { const int64_t l = vox::flow_stat().waves; step(); ++n; quiet = vox::flow_stat().waves == l ? quiet + 1 : 0; }
            ok(n < 20000, "two liquids: it settles");
            ++settled;
            int beside = 0, clinker = 0, lost = 0; std::string first;
            for (int a = 0; a < 24; ++a) for (int h = 0; h < 16; ++h) for (int c = 0; c < 24; ++c) {
                const int64_t v = vox::get(a, h, c);
                clinker += v == CLINK;
                if (v != SLAG && v != SLAGRUN) continue;
                for (const auto& d : D) { const int64_t q = vox::get(a + d[0], h + d[1], c + d[2]); if (q == WATER || q == RUN) { if (!beside++) first = std::to_string(a) + " " + std::to_string(h) + " " + std::to_string(c) + ": " + std::to_string(v) + " beside " + std::to_string(q); } }
            }
            for (const int w : water) lost += vox::get(w & 255, w >> 8 & 255, w >> 16) != WATER;
            ok(beside == 0, "two liquids, run " + std::to_string(r) + " step " + std::to_string(k) + ": " + std::to_string(beside) + " sides where slag stands at water, the first at " + first);
            ok(lost == 0, "two liquids: a source of water is lost: " + std::to_string(lost));
            ok(twice == 0 && int(places.size()) == clinker, "two liquids: each clinker is told once: " + std::to_string(clinker) + " stand, " + std::to_string(places.size()) + " told, " + std::to_string(twice) + " twice");
            ok(vox::light_check(), "two liquids: the light is the one of a relight");
            made = std::max(made, clinker);
        }
        (void)told;
    }
    std::printf("two liquids: %d worlds, %d settled states, up to %d blocks made in one\n", runs, settled, made);
}
// a bounded world out of a pack: the running cells know nothing at first; what the sources in the pack say comes back, what has none runs dry
void packed() {
    int64_t u = 0;
    for (int cut = 0; cut < 2; ++cut) {
        slab(64, 16, 64);
        vox::base();
        vox::flow_define(WATER, RUN, how(7, 4, 512, 1), 0);
        fill(10, 4, 10, 18, 5, 18, 0);
        fill(40, 6, 40, 52, 8, 52, ROCK); fill(41, 6, 41, 51, 8, 51, 0);
        put(9, 6, 14, WATER); put(45, 8, 45, WATER);
        settle(8000);
        ok(unlike(64, 16, 64, 7, 512, 1) == 0, "packed: the flood before");
        if (cut) { put(9, 6, 14, 0); put(45, 8, 45, 0); }   // (packed in the very tick the springs are taken away)
        std::vector<uint8_t> buf(1 << 20);
        int64_t end = vox::pack(buf.data(), int64_t(buf.size()), 0, &u);
        while (end == vox::kPackBusy) { while (vox::tidy(&u) > 0) {} end = vox::pack(buf.data(), int64_t(buf.size()), 0, &u); }
        ok(end > 0, "packed: a pack");
        slab(64, 16, 64);
        vox::base();
        vox::flow_define(WATER, RUN, how(7, 4, 512, 1), 0);
        ok(vox::unpack(buf.data(), end, 0, &u) == end, "packed: it is read");
        while (!vox::relight(&u)) {}
        settle(8000);
        ok(unlike(64, 16, 64, 7, 512, 1) == 0, std::string("packed: ") + (cut ? "without its springs it is dry: " : "the same flood after it: ") + std::to_string(unlike(64, 16, 64, 7, 512, 1)) + " cells differ");
        ok(vox::light_check(), "packed: the light is the one of a relight");
    }
}
// more boxes than a tick looks at, and boxes too big to be looked at cell by cell
void big_boxes() {
    slab(64, 16, 64);
    vox::flow_define(WATER, RUN, how(7, 4, 512, 1), 0);
    for (int i = 0; i < 6; ++i) put(5 + i * 10, 6, 30, WATER);
    settle(4000);
    for (int i = 0; i < 40; ++i) fill((i * 7) % 60, 3 + i % 3, (i * 11) % 60, (i * 7) % 60 + 3, 5, (i * 11) % 60 + 3, 0);
    settle(20000);
    ok(unlike(64, 16, 64, 7, 512, 1) == 0, "forty holes in one tick: " + std::to_string(unlike(64, 16, 64, 7, 512, 1)) + " cells differ");
    fill(0, 6, 0, 63, 15, 63, 0);   // 40,960 cells: all the springs go
    int64_t u = 0;
    while (!vox::relight(&u)) {}
    settle(20000);
    ok(unlike(64, 16, 64, 7, 512, 1) == 0, "a box over all of the world: " + std::to_string(unlike(64, 16, 64, 7, 512, 1)) + " cells differ");
}
// twenty hollows dug in one tick, each beside a spring in the rock where nothing has run yet: the last ones are looked at as whole pieces
void many_springs() {
    slab(256, 16, 64);
    vox::flow_define(WATER, RUN, how(7, 4, 512, 1), 0);
    for (int i = 0; i < 20; ++i) put(6 + i * 12, 4, 30, WATER);
    settle(400);
    for (int i = 0; i < 20; ++i) fill(7 + i * 12, 3, 28, 11 + i * 12, 5, 32, 0);
    settle(20000);
    int wet = 0;
    for (int i = 0; i < 20; ++i) wet += (vox::flow_level(9 + i * 12, 3, 30) & 31) == 8;
    ok(wet == 20, "twenty hollows dug at once beside twenty springs: " + std::to_string(wet) + " are full");
}
// the far map: a brook one block wide leaves its cell of 4 x 4 columns to the land it runs over, a flooded field is water there; narrow slag is a lamp in its cell
void on_the_horizon() {
    int64_t u = 0; bool bad = false;
    vox::reset(); vox::endless_new(1, &u); blocks();
    vox::flow_define(WATER, RUN, how(7, 4, 200, 1), 0); vox::flow_define(SLAG, SLAGRUN, how(3, 4, 0, 2), WATER | CLINK << 8);
    vox::far_set_active(true);
    vox::set_cam(0, 12 * 256, 0);
    ready(60);
    auto box = [&](int x0, int y0, int z0, int x1, int y1, int z1, int id) { vox::box(vox::wide_place(x0, y0, z0), vox::wide_place(x1, y1, z1), id, -1, &u, &bad); };
    box(-28, 0, -32, -9, 13, -9, ROCK); box(-28, 14, -32, -9, 30, -9, 0);
    box(-27, 13, -28, -10, 13, -28, 0); put(-27, 13, -28, WATER);          // a ditch one wide, the first columns of its cells
    box(-24, 13, -20, -14, 13, -13, 0); put(-24, 13, -20, WATER);          // a field of 88 cells under water
    box(-12, 13, -20, -12, 13, -14, 0); put(-12, 13, -20, SLAG);           // slag in a ditch
    esettle(8000);
    for (int i = 0; i < 200; ++i) { tick(); vox::far_step(50000, [](void*, int64_t, int64_t, int64_t* un, int64_t* out) { *un = 10; *out = vox::far_pack(10, ROCK); return true; }, nullptr); }
    auto cell = [](int x, int z, int k) { return int(vox::far_data()[size_t(((x >> 2) & 255) * vox::kFarW + ((z >> 2) & 255)) * 4 + size_t(k)]); };
    ok(ecell(-18, 13, -28) == RUN && ecell(-18, 13, -17) == RUN && ecell(-12, 13, -15) == SLAGRUN, "the horizon: water and slag run in the three places");
    ok(cell(-18, -28, 1) == ROCK && cell(-18, -28, 0) == 14, "the horizon: a cell with a brook one wide is the land it runs through: block " + std::to_string(cell(-18, -28, 1)) + ", height " + std::to_string(cell(-18, -28, 0)));
    ok(cell(-18, -17, 1) == RUN && cell(-18, -17, 0) == 14, "the horizon: a flooded field is water: block " + std::to_string(cell(-18, -17, 1)));
    ok(cell(-12, -15, 1) == ROCK && cell(-12, -15, 3) >= 128, "the horizon: slag one wide is a lamp in the land's cell: block " + std::to_string(cell(-12, -15, 1)) + ", lamp " + std::to_string(cell(-12, -15, 3)));
    vox::far_set_active(false);
}
// pieces full of changed cells that go out and come in, with boxes noted in the same tick: the work is the ticks', not the window's
void heavy_pieces() {
    int64_t u = 0; bool bad = false;
    vox::reset(); vox::endless_new(1, &u); blocks();
    vox::flow_define(WATER, RUN, how(7, 4, 1024, 1), 0); vox::flow_define(SLAG, SLAGRUN, how(3, 4, 0, 2), WATER | CLINK << 8);
    vox::set_cam(0, 12 * 256, 0);
    ready(60);
    for (int a = -3; a < 3; ++a) for (int b = -3; b < 3; ++b) for (int y = 0; y < 60; ++y) for (int c = 0; c < 256; ++c) { const int x = a * 16 + (c >> 4), z = b * 16 + (c & 15); vox::set(x, y, z, (x + y + z) % 3 ? 0 : WATER, &u, &bad); }
    double window = 0, tick_ms = 0;
    for (int dir = 0; dir < 2; ++dir) {
        const int at = dir ? 0 : 1000;
        vox::set_cam(at * 256, 12 * 256, 0);
        for (int i = 0; i < 400; ++i) {
            for (int j = 0; j < 20 && i % 25 == 3; ++j) vox::box(vox::wide_place(at + (j % 5) * 32 - 80, 8, (j / 5) * 32 - 64), vox::wide_place(at + (j % 5) * 32 - 49, 31, (j / 5) * 32 - 33), i & 2 ? 0 : WATER, -1, &u, &bad);
            int made = 0;
            while (!vox::relight(&u)) {}
            const double a = wall_ms();
            vox::land_step(400000, land, nullptr, &made);
            const double c = wall_ms();
            vox::flow_tick();
            window = std::max(window, c - a); tick_ms = std::max(tick_ms, wall_ms() - c);
        }
    }
    ok(window < kMostMs && tick_ms < kMostMs, "pieces full of changes come and go: the dearest step of the window " + std::to_string(window) + " ms, of the running " + std::to_string(tick_ms) + " ms");
}

// ---- what it costs: scenes in an endless world ----
double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void scene(const char* name, void (*make)()) {
    vox::reset();
    int64_t u = 0;
    vox::endless_new(1, &u);
    blocks();
    vox::flow_define(WATER, RUN, how(7, 12, 512, 1), 0);
    vox::flow_define(SLAG, SLAGRUN, how(3, 48, 0, 2), WATER | CLINK << 8);
    vox::set_cam(0, 12 * 256, 0);
    ready(100);
    esettle(2000);
    for (int i = 0; i < 40; ++i) vox::gpu_plan(4 << 20);
    vox::flow_stat() = vox::FlowStat();
    const int64_t b0 = vox::gpu_stat(3), h0 = vox::light_hash();
    (void)h0;
    const double t0 = now_ms();
    make();
    const double t1 = now_ms();
    int quiet = 0, n = 0, busy = 0;
    int64_t first = 0, most = 0;
    while (n < 20000 && quiet < 60) {
        const int64_t l = vox::flow_stat().waves, p0 = vox::gpu_stat(3);
        tick(); ++n;
        vox::gpu_plan(4 << 20);
        const int64_t sent = vox::gpu_stat(3) - p0;
        if (n <= 3) first += sent; else most = std::max(most, sent);
        if (vox::flow_stat().waves == l) ++quiet; else { quiet = 0; busy = n; }
    }
    std::printf("%-34s sent to the chip: the change %lld KB, the running %lld KB in %d ticks (%.1f KB a tick, at most %lld)\n", name, (long long)first / 1024, (long long)(vox::gpu_stat(3) - b0 - first) / 1024, busy, double(vox::gpu_stat(3) - b0 - first) / 1024.0 / std::max(1, busy), (long long)most / 1024);
    const vox::FlowStat s = vox::flow_stat();
    std::printf("%-34s the change itself %.2f ms (its notes %.2f) | looks %lld waves %lld blocks %lld states %lld basin cells %lld ways %lld list %lld | ticks %lld mean %.3f ms worst %.3f | looks %.2f (light %.2f) hollows %.2f map %.2f of %.2f ms\n", name, t1 - t0, s.note_ns / 1e6, (long long)s.looks, (long long)s.waves, (long long)s.wrote, (long long)s.levels,
                (long long)s.basin, (long long)s.ways, (long long)s.list, (long long)s.ticks, s.ns / 1e6 / double(std::max<int64_t>(1, s.ticks)), s.worst_ns / 1e6, s.look_ns / 1e6, s.light_ns / 1e6, s.hollow_ns / 1e6, s.map_ns / 1e6, s.ns / 1e6);
}
void eball(int64_t x, int64_t y, int64_t z, int r, int id, int over) { int64_t u = 0; bool bad = false; vox::ball(vox::wide_place(x, y, z), r, id, over, &u, &bad); }
// a cart that does nothing but trouble the water: many small boxes and cells beside it every tick. Returns the most units one tick of the running used (a tick starts no work beyond its budget)
int64_t hostile(int kind, int ticks, bool report) {
    vox::reset();
    int64_t u = 0; bool bad = false;
    vox::endless_new(1, &u);
    blocks();
    vox::flow_define(WATER, RUN, how(7, 4, 1024, 1), 0);
    vox::flow_define(SLAG, SLAGRUN, how(3, 4, 0, 2), WATER | CLINK << 8);
    vox::set_cam(0, 12 * 256, 0);
    ready(100);
    vox::flow_stat() = vox::FlowStat();
    double worst = 0, all = 0; int64_t units = 0, tick_units = 0, tick_most = 0;
    for (int t = 0; t < ticks; ++t) {
        if (kind == 0) for (int i = 0; i < 1000; ++i) { const int x = 5 - (i % 40), z = (i * 7) % 90 - 45; vox::box(vox::wide_place(x, 7, z), vox::wide_place(x + 3, 10, z + 4), t & 1 ? 0 : ROCK, t & 1 ? ROCK : 0, &u, &bad); units += u; }
        else if (kind == 1) for (int i = 0; i < 4000; ++i) { vox::set(5 - (i % 40), 8, (i / 40) - 50, t & 1 ? 0 : ROCK, &u, &bad); units += u; }
        else for (int i = 0; i < 60; ++i) { vox::set(-(i % 40), 14, i * 3 - 90, (t + i) % 3 == 0 ? 0 : i & 1 ? WATER : SLAG, &u, &bad); units += u; }
        const double a = now_ms();
        const int64_t fu = vox::flow_tick();
        tick_units += fu; tick_most = std::max(tick_most, fu);
        const double d = now_ms() - a;
        worst = std::max(worst, d); all += d;
    }
    if (report) {
        const vox::FlowStat hs = vox::flow_stat();
        std::printf("hostile %d: flow_tick mean %.2f ms worst %.2f ms, the writes cost %lld units a tick (notes %.2f ms a tick); the tick's own units: mean %lld most %lld; of its time (ms a tick) looks %.2f hollows %.2f map %.2f boxes %.2f scan %.2f | a tick: looks %lld ways %lld basin %lld wrote %lld\n", kind, all / ticks, worst, (long long)units / ticks, hs.note_ns / 1e6 / ticks, (long long)tick_units / ticks, (long long)tick_most, hs.look_ns / 1e6 / ticks, hs.hollow_ns / 1e6 / ticks, hs.map_ns / 1e6 / ticks, hs.box_ns / 1e6 / ticks, hs.scan_ns / 1e6 / ticks, (long long)hs.looks / ticks, (long long)hs.ways / ticks, (long long)hs.basin / ticks, (long long)hs.wrote / ticks);
    }
    return tick_most;
}
// the budget of a tick: three hostile carts, and what a tick of the running uses never goes beyond the budget, a basin that has begun and one box
void hostile_budget() {
    const int64_t limit = vox::kFlowTickUnits + 1024 * 600 + 300000;   // the budget, a basin of the largest size that has begun, one box
    for (int kind = 0; kind < 3; ++kind) {
        const int64_t most = hostile(kind, 40, false);
        ok(most <= limit, "hostile cart " + std::to_string(kind) + ": the most one tick of the running used was " + std::to_string(most) + " units, the limit " + std::to_string(limit));
    }
}
// everything beside the random worlds
void corners() { another_world(); refused(); washed(); slag_in_the_floor(); told(); many_hollows(); kept_blocks(); packed(); big_boxes(); many_springs(); on_the_horizon(); heavy_pieces(); ponds(true); }
void bench() {
    scene("a keg at the bank", [] { eball(4, 9, 0, 12, 0, ROCK); });
    scene("the same with a lamp beside it", [] { put(1, 11, 3, 9); eball(4, 9, 0, 12, 0, ROCK); });
    scene("three kegs", [] { eball(4, 9, 0, 12, 0, ROCK); eball(-1, 9, 0, 12, 0, ROCK); eball(-6, 9, 0, 12, 0, ROCK); });
    scene("a bucket on the ground", [] { put(-20, 12, 0, WATER); });
    scene("a bucket of slag on the ground", [] { put(-20, 12, 0, SLAG); });
    scene("one block dug at the bank", [] { put(5, 8, 0, 0); });
    scene("nine streams down a hill", [] {
        int64_t u = 0; bool bad = false;
        for (int k = 0; k < 24; ++k) vox::box(vox::wide_place(-60, 9, -20 + k), vox::wide_place(-20, 11 + k / 2, -20 + k), ROCK, -1, &u, &bad);
        vox::box(vox::wide_place(-60, 9, 4), vox::wide_place(-20, 26, 5), ROCK, -1, &u, &bad);
        for (int k = 0; k < 9; ++k) put(-56 + k * 4, 23, 3, WATER); });
    for (int kind = 0; kind < 3; ++kind) hostile(kind, 120, true);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--bench") == 0) { bench(); return 0; }
    if (argc > 1 && std::strcmp(argv[1], "--two") == 0) { if (argc > 3) g_seed = uint32_t(std::atoi(argv[3])); two_liquids(argc > 2 ? std::atoi(argv[2]) : 10); std::printf("two liquids: %d checks, %d failed\n", g_checks, g_fails); return g_fails ? 1 : 0; }
    if (argc > 1 && std::strcmp(argv[1], "--corners") == 0) { corners(); bounded(6, 7, 512, 1, true); two_liquids(argc > 2 ? std::atoi(argv[2]) : 10); std::printf("corners: %d checks, %d failed\n", g_checks, g_fails); return g_fails ? 1 : 0; }
    if (argc > 1 && std::strcmp(argv[1], "--ponds") == 0) { ponds(); return g_fails; }
    if (argc > 2 && std::strcmp(argv[1], "--knob") == 0) {   // --knob N V [seed]: one thing broken on purpose; the comparison must notice (N 0: the small list, it must not)
        vox::g_flow_knob[std::atoi(argv[2])] = argc > 3 ? std::atoi(argv[3]) : 1;
        if (argc > 4) g_seed = uint32_t(std::atoi(argv[4]));
        if (vox::g_flow_knob[6]) hostile_budget();
        if (vox::g_flow_knob[7]) kept_blocks();
        far_off(); edge_of_land(); bounded(6, 7, 512, 1); endless(8);
        std::printf("knob %s: %d checks, %d failed\n", argv[2], g_checks, g_fails);
        return 0;
    }
    if (argc > 1 && (std::strcmp(argv[1], "--seeds") == 0 || std::strcmp(argv[1], "--quick") == 0)) {
        // --quick: the fixed seeds of ctest (a few seconds). --seeds COUNT [FIRST [WORLDS]]: COUNT seeds in a row, FIRST, FIRST + 1, ..., each WORLDS worlds of every kind (a long run for the night: a state that
        // is found is repaired in the rule, never in the test; the seed and the world number that fail are printed)
        const bool quick = std::strcmp(argv[1], "--quick") == 0;
        const int count = quick ? 3 : argc > 2 ? std::atoi(argv[2]) : 20, first = quick ? 1 : argc > 3 ? std::atoi(argv[3]) : 1, worlds = quick ? 3 : argc > 4 ? std::atoi(argv[4]) : 40;
        far_off(); edge_of_land(); ponds(); hostile_budget(); corners();
        for (int k = 0; k < count; ++k) {
            const int before = g_fails;
            g_seed = uint32_t(first + k) * 2654435761u;
            bounded(worlds, 7, 512, 1); bounded(worlds, 7, 40, 1); bounded(worlds, 7, 0, 0); bounded(worlds / 2, 3, 0, 2); bounded(worlds, 7, 512, 1, true); two_liquids(worlds);
            endless(worlds);
            std::printf("seed %d: %s\n", first + k, g_fails == before ? "ok" : "FAILED");
        }
        std::printf("vox_flow_test: %s (%d seeds from %d, %d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", count, first, g_checks, g_fails);
        return g_fails ? 1 : 0;
    }
    const int n = argc > 1 && argv[1][0] != '-' ? std::atoi(argv[1]) : 40;
    if (argc > 2) g_seed = uint32_t(std::atoi(argv[2]));
    bounded(n, 7, 512, 1);
    bounded(n, 7, 40, 1);
    bounded(n, 7, 0, 0);
    bounded(n / 2, 3, 0, 2);
    far_off();
    edge_of_land();
    ponds();
    hostile_budget();
    corners();
    bounded(n, 7, 512, 1, true);
    two_liquids(n);
    endless(n);
    std::printf("vox_flow_test: %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
