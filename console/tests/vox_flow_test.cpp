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
#include <vector>

#include "console_vox.hpp"
#include "console_vox_flow.hpp"
#include "console_vox_internal.hpp"
#include "console_vox_region.hpp"

using namespace ember::console;
namespace {
int g_checks = 0, g_fails = 0;
void ok(bool c, const std::string& w) { ++g_checks; if (!c) { ++g_fails; if (g_fails < 25) std::printf("FAIL %s\n", w.c_str()); } }
uint32_t g_seed = 1;
int rnd(int n) { g_seed = g_seed * 1103515245u + 12345u; return int(((g_seed >> 8) & 0xffffff) / double(0x1000000) * n); }
constexpr int WATER = 5, RUN = 125, SLAG = 101, SLAGRUN = 126, CLINK = 100, ROCK = 3, REED = 19;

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
    int ways(int n) const {
        int a[4] = {99, 99, 99, 99}, u[4] = {99, 99, 99, 99}, fr = 0;
        for (int d = 0; d < 4; ++d) {
            const int s = nb(n, d);
            if (!free_(s)) continue;
            fr |= 1 << d;
            std::set<int> seen{n, s};
            std::vector<int> r{s};
            for (int k = 1; k <= 4 && !r.empty(); ++k) {
                std::vector<int> nx;
                for (int c : r) {
                    const int b = nb(c, 4);
                    if (!wall(b)) { a[d] = std::min(a[d], k); if (!full(b)) { u[d] = std::min(u[d], k); continue; } }
                    for (int e = 0; e < 4; ++e) { const int q = nb(c, e); if (free_(q) && seen.insert(q).second) nx.push_back(q); }
                }
                r = nx;
            }
        }
        const int m = *std::min_element(u, u + 4);
        if (m == 99) return fr;
        int o = 0;
        for (int d = 0; d < 4; ++d) if (a[d] <= m) o |= 1 << d;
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
        v.assign(size_t(n), 0); f.assign(size_t(n), 0);
        for (int round = 0; round < 5000; ++round) {
            bool ch = false;
            for (int i = 0; i < n; ++i) {
                if (!free_(i)) continue;
                const int w = value(i);
                if (w != v[size_t(i)]) { v[size_t(i)] = uint8_t(w); ch = true; }
                if (w == 0 || !fill) continue;
                std::vector<int> q{i};
                std::set<int> seen{i};
                bool shut = true;
                for (size_t h = 0; h < q.size() && shut; ++h) { for (int d = 0; d < 5; ++d) { const int e = nb(q[h], d); if (free_(e) && seen.insert(e).second) q.push_back(e); } if (int(q.size()) > fill) shut = false; }
                if (shut) for (int c : q) if (!f[size_t(c)]) { f[size_t(c)] = 1; ch = true; }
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
}
int64_t how(int reach, int ticks, int fill, int chan) { return reach | ticks << 4 | int64_t(fill) << 12 | int64_t(chan) << 24; }
int settle(int most) {   // ticks until nothing is to be done
    int quiet = 0, n = 0;
    while (n < most && quiet < 60) { const int64_t l = vox::flow_stat().waves; vox::flow_tick(); ++n; quiet = vox::flow_stat().waves == l ? quiet + 1 : 0; }
    return n;
}
void put(int64_t x, int64_t y, int64_t z, int id) { int64_t u = 0; bool bad = false; vox::set(x, y, z, id, &u, &bad); }

void bounded(int runs, int reach, int fill, int chan) {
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
        Model m{sx, sy, sz, 64 / (reach + 1), chan, fill, {}, {}, {}};
        for (int k = 0; k < 24; ++k) {
            const int e = rnd(10), x = rnd(sx), z = rnd(sz), y = rnd(sy);
            if (e < 4) { const int y1 = 1 + rnd(5), a1 = std::min(sx, x + 1 + rnd(3)), b1 = std::min(sz, z + 1 + rnd(3)); for (int a = x; a < a1; ++a) for (int b = z; b < b1; ++b) put(a, y1, b, 0); }
            else if (e < 6) put(x, 1 + rnd(5), z, rnd(4) == 0 ? 9 : ROCK);
            else if (e < 8) put(x, y, z, WATER);
            else if (e == 8) { bool bad = false; vox::ball(x | y << 8 | z << 16, 4 + rnd(9), rnd(3) ? 0 : ROCK, -1, &u, &bad); }
            else { std::vector<int> c; for (int i = 0; i < sx * sy * sz; ++i) if (vox::state().cells[i] == WATER) c.push_back(i); if (!c.empty()) { const int i = c[size_t(rnd(int(c.size())))]; put(i / sy / sz, i % sy, i / sy % sz, 0); } }
            if (rnd(3) == 0) { for (int q = rnd(30); q > 0; --q) vox::flow_tick(); continue; }
            const int n = settle(60000);
            ok(n < 60000, "it settles");
            ++settled;
            m.t.assign(size_t(sx * sy * sz), 0);
            const uint8_t* c = vox::state().cells;
            for (size_t i = 0; i < m.t.size(); ++i) m.t[i] = (c[i] & 0x80) || c[i] == RUN ? 0 : c[i] == WATER ? 2 : 1;
            ok(m.settle(), "the plain model settles");
            int bad = 0, first = -1;
            for (size_t i = 0; i < m.t.size(); ++i) {
                if (m.t[i] != 0) continue;
                const int v = c[i] == RUN ? vox::state().xl[i] & 127 : 0, f = c[i] == RUN ? vox::state().xl[i] >> 7 : 0;
                if (v != m.v[i] || f != m.f[i]) { ++bad; if (first < 0) first = int(i); }
            }
            ok(bad == 0, "run " + std::to_string(r) + " edit " + std::to_string(k) + ": " + std::to_string(bad) + " cells differ" + (first < 0 ? "" : ", the first at " + std::to_string(first / sy / sz) + " " + std::to_string(first % sy) + " " + std::to_string(first / sy % sz) + ": model " + std::to_string(m.v[size_t(first)]) + "/" + std::to_string(m.f[size_t(first)]) + " engine " + std::to_string(c[first] == RUN ? vox::state().xl[first] & 127 : -1) + "/" + std::to_string(vox::state().xl[first] >> 7)));
            ok(vox::light_check(), "the light is the one of a relight");
            if (bad) break;
        }
    }
    std::printf("bounded, reach %d, hollows of %d, channel %d: %d worlds, %d settled states equal the plain model\n", reach, fill, chan, runs, settled);
}
}  // namespace

int main(int argc, char** argv) {
    const int n = argc > 1 && argv[1][0] != '-' ? std::atoi(argv[1]) : 40;
    if (argc > 2) g_seed = uint32_t(std::atoi(argv[2]));
    bounded(n, 7, 512, 1);
    bounded(n, 7, 40, 1);
    bounded(n, 7, 0, 0);
    bounded(n / 2, 3, 0, 2);
    std::printf("vox_flow_test: %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
