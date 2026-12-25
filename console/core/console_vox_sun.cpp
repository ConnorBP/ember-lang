// console_vox_sun.cpp - the sun map (docs/guide/40-console/20-gpu-shaders.md 5h). What stands between a place and the sun, as a height: for every line towards the sun and every row of
// blocks the height up to which the line lies in shadow where it leaves the row on the sun's side, and one band above it (what hangs over a gap: a crown, an arch).
#include "console_vox_gpu.hpp"
#include "console_vox.hpp"
#include "console_vox_internal.hpp"
#include "console_vox_sun.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace ember::console::vox {
namespace {
constexpr int W = 256;
uint8_t g_col[2][W * W][4];    // the column as the sun sees it: 0 the ground's top, 1 the band's underside (255 none), 2 its top (0 none); [0] row x, [1] row z
uint32_t g_tex[3][W * W * kSunLines];
float g_par[3][8];
int g_front = -1, g_back = 0, g_row = -1;     // g_row: the next row of the sweep, -1 none running
float g_want[3] = {0, 1, 0}, g_prev[3] = {0, 1, 0};
bool g_have_prev = false;
uint32_t g_done_gen = 0, g_gen = 1; float g_done_dir[3] = {9, 9, 9};
uint32_t g_row_gen = 0;
constexpr int16_t kNone0 = 20000, kNone1 = -12000;   // no band: it joins with nothing and is smaller than any
struct St { int16_t s[3 * W], b0[3 * W], b1[3 * W]; } g_st[kSunLines];   // 1/256 block
int g_owed[3][2] = {};   // rows [0] .. [1] - 1 of each buffer that the chip does not have yet
int64_t g_home[3][2] = {};   // the corner of the window (home x, z) each buffer was swept from; 0 in a world with edges
double g_ms = 0; long g_sweeps = 0;
bool g_ever[3] = {};     // the buffer has been swept into (at least begun)
bool g_all = false;      // a block changed what it is (liquid, plant): every column is read again before the next sweep
int g_knob = 0;          // tests only: 1 sweep from the wrong side, 2 no bands, 4 lines read one off, 8 no restart of a sweep for a change
const SunView* g_cur = nullptr;   // the call being worked out on the processor (null: the live map)

struct Sweep { bool ax; int st, N, M; float sl, rise; uint32_t gen; float dir[3]; int slices; int rowh, lineh; int64_t hx, hz; } G;

// one step along one class of lines through a row of occluders. All heights 1/256 block, whole numbers of 16 bits: the loops are made for 8 lanes. d2: how far the light falls over the
// whole row, d1 up to where the line crosses into the next column (dj, 0: it does not). The columns g k t have one more on either side.
void step_row(const int16_t* __restrict g, const int16_t* __restrict k, const int16_t* __restrict t, int dj, int16_t d1, int16_t d2, int M, int16_t* __restrict s, int16_t* __restrict b0, int16_t* __restrict b1) {
    auto one = [&](const int16_t* __restrict G1, const int16_t* __restrict K1, const int16_t* __restrict T1, int16_t up, int16_t low) {   // what stands in a column: the ground up to G - up, a band K - low .. T - up
        for (int j = 0; j < M; ++j) {
            const int16_t c = s[j], p = b0[j], q = b1[j], g2 = int16_t(G1[j] - up), n0 = int16_t(K1[j] - low), n1 = int16_t(T1[j] - up);
            const bool apart = (n0 > q) | (n1 < p), more = int16_t(n1 - n0) > int16_t(q - p);
            const int16_t lo = p < n0 ? p : n0, hi = q > n1 ? q : n1, wp = more ? n0 : p, wq = more ? n1 : q;
            s[j] = c > g2 ? c : g2; b0[j] = apart ? wp : lo; b1[j] = apart ? wq : hi;
        }
    };
    for (int j = 0; j < M; ++j) {
        const int16_t c = int16_t(s[j] - d2), q = int16_t(b1[j] - d2), p = int16_t(b0[j] - d2); const bool no = q <= 0;
        s[j] = c > 0 ? c : int16_t(0); b0[j] = no ? kNone0 : p; b1[j] = no ? kNone1 : q;
    }
    if (dj != 0) one(g + dj, k + dj, t + dj, d1, d2);
    one(g, k, t, 0, dj != 0 ? d1 : d2);
    for (int j = 0; j < M; ++j) {   // a band that has come down to the ground's shadow is part of it
        const int16_t c = s[j], p = b0[j], q = b1[j]; const bool in = p <= c, up = in & (q > c);
        s[j] = up ? q : c; b0[j] = in ? kNone0 : p; b1[j] = in ? kNone1 : q;
    }
}
void out_row(int k, const Sweep& S0) {
    uint32_t* out = &g_tex[g_back][size_t(k) * W * kSunLines];
    for (int r = 0; r < kSunLines; ++r) {
        const float o = (float(r) + 0.5f) / float(kSunLines) + S0.sl * float(k + 1);   // where the line m = 0 stands at the row's sun side
        const int fo = int(std::floor(o));
        const int16_t* __restrict s = g_st[r].s + W - fo; const int16_t* __restrict b0 = g_st[r].b0 + W - fo; const int16_t* __restrict b1 = g_st[r].b1 + W - fo;
        uint32_t line[W];
        for (int j = 0; j < S0.M; ++j) {
            const int a = s[j] >> 2, p = b0[j] >> 4, q = b1[j] >> 4;
            const uint32_t a1 = uint32_t(a > 4095 ? 4095 : a), q1 = uint32_t(q < 0 ? 0 : q > 1023 ? 1023 : q), p1 = uint32_t(p < 0 ? 0 : p > 1023 ? 1023 : p);
            line[j] = (a1 << 20) | (p1 << 10) | q1;
        }
        uint32_t* ro = out + r * W; const int a0 = (0 - fo) & (W - 1), n0 = std::min(S0.M, W - a0);
        std::memcpy(ro + a0, line, size_t(n0) * 4); std::memcpy(ro, line + n0, size_t(S0.M - n0) * 4);
    }
}
void start_sweep(int slices) {
    const State& S = state();
    const float x = g_want[0], y = std::max(g_want[1], 0.02f), z = g_want[2];
    G.ax = std::fabs(x) >= std::fabs(z);
    const float a = std::max(std::fabs(G.ax ? x : z), 0.0001f);
    G.st = (G.ax ? x : z) >= 0.0f ? 1 : -1;
    G.N = G.ax ? S.sx : S.sz; G.M = G.ax ? S.sz : S.sx;
    G.sl = (G.ax ? z : x) / a; G.rise = std::min(y / a, kSunMaxRise); G.gen = g_gen;
    std::memcpy(G.dir, g_want, sizeof G.dir);
    for (St& t : g_st) for (int i = 0; i < 3 * W; ++i) { t.s[i] = 0; t.b0[i] = kNone0; t.b1[i] = kNone1; }
    g_owed[g_back][0] = g_owed[g_back][1] = 0;
    float* p = g_par[g_back];
    p[0] = 1.0f; p[1] = G.ax ? 0.0f : 1.0f; p[2] = float(G.st); p[3] = G.st > 0 ? 0.0f : float(G.N); p[4] = G.sl; p[5] = G.rise; p[6] = float(G.N); p[7] = 0.0f;
    G.slices = slices;
    G.hx = G.hz = 0; if (S.endless) window_home(&G.hx, &G.hz);   // an endless world: rows and lines are counted from home, the sweep keeps the one it began with
    G.rowh = int((G.ax ? G.hx : G.hz) & 255); G.lineh = int((G.ax ? G.hz : G.hx) & 255);
    g_home[g_back][0] = G.hx; g_home[g_back][1] = G.hz; g_ever[g_back] = true;
    g_row = G.N - 1;
}
}  // namespace

namespace {
// the columns of the world as the sun sees them: 0 the ground's top, 1 the underside of the band over the largest gap, 2 its top (0: no band)
void read_column(int x, int z, const uint8_t* c, int sy) {
    const State& S = state();
    int h = 0, g = 0, k = 255, best = 0;
    auto solid = [&](int y) { const int v = c[y]; return v != 0 && v < 128 && (S.blk[v].flags & kFlagLiquid) == 0 && !flags_cross(S.blk[v].flags); };
    for (int y = sy - 1; y >= 0; --y) if (solid(y)) { h = y + 1; break; }
    g = h;
    for (int y = 0; y < h;) { if (solid(y)) { ++y; continue; } int e = y; while (e < h && !solid(e)) ++e; if (e - y > best) { best = e - y; g = y; k = e; } y = e; }
    const uint8_t v[4] = {uint8_t(g), uint8_t(k), uint8_t(k == 255 ? 0 : h), 0};
    if (std::memcmp(g_col[0][x * W + z], v, 4) != 0) { std::memcpy(g_col[0][x * W + z], v, 4); std::memcpy(g_col[1][z * W + x], v, 4); ++g_gen; }
}
float angle_between(const float* a, const float* b) {   // degrees
    const double la = std::sqrt(double(a[0]) * a[0] + double(a[1]) * a[1] + double(a[2]) * a[2]), lb = std::sqrt(double(b[0]) * b[0] + double(b[1]) * b[1] + double(b[2]) * b[2]);
    if (!(la > 0.0) || !(lb > 0.0)) return 180.0f;
    double c = (double(a[0]) * b[0] + double(a[1]) * b[1] + double(a[2]) * b[2]) / (la * lb);
    c = c < -1.0 ? -1.0 : c > 1.0 ? 1.0 : c;
    return float(std::acos(c) * 57.29577951308232);
}
// How many ticks the sweep may take: 2 when the first map is wanted or the light jumped by more than 3 degrees since the last call (a sleep, a load; a slow drift does not count), 8 when the land changed, else 16 (only the sun moved).
int slices_wanted(bool running, bool jump) {
    if ((!running && g_front < 0) || jump) return kSunSlicesJump;
    if ((running ? G.gen : g_done_gen) != g_gen) return kSunSlicesLand;
    return kSunSlicesSun;
}
}  // namespace

void sun_column(int x, int z, const uint8_t* c, int sy) { read_column(x, z, c, sy); }
void sun_flags_changed() { g_all = true; }
void sun_reset() { std::memset(g_col, 0, sizeof g_col); g_have_prev = false; g_front = -1; g_row = -1; g_all = false; ++g_gen; for (int b = 0; b < 3; ++b) { g_owed[b][0] = g_owed[b][1] = 0; g_ever[b] = false; } }
int sun_want(float x, float y, float z) {
    const State& S = state();
    if (!S.cells) return 0;
    heights_sync();
    if (g_all) { g_all = false; for (int cx = 0; cx < S.sx; ++cx) for (int cz = 0; cz < S.sz; ++cz) read_column(cx, cz, S.cells + (size_t(cx) * S.sz + cz) * S.sy, S.sy); }
    for (float v : {x, y, z}) if (!std::isfinite(v)) { x = 0.0f; y = 1.0f; z = 0.0f; break; }   // a stranger's numbers: straight up
    g_want[0] = x; g_want[1] = y; g_want[2] = z;
    const bool jump = !g_have_prev || angle_between(g_want, g_prev) > 3.0f;
    std::memcpy(g_prev, g_want, sizeof g_prev); g_have_prev = true;
    const bool running = g_row >= 0;
    if (!running) {
        if (g_front >= 0 && g_done_gen == g_gen && std::memcmp(g_done_dir, g_want, sizeof g_want) == 0) return 1;   // nothing moved: no work
        start_sweep(slices_wanted(false, jump));
    } else if (const int need = slices_wanted(true, jump); need < G.slices && !(g_knob & 8)) start_sweep(need);   // an idle sweep (16) is begun again for a change of land or a jump; one of 8 or 2 is never thrown away
    const auto t0 = std::chrono::steady_clock::now();
    int n = (G.N + G.slices - 1) / G.slices;
    const int from = g_row;
    int16_t g[W + 2], k[W + 2], t[W + 2];
    while (n-- > 0 && g_row >= 0) {
        const int kr = g_row;   // the row whose sun side is worked out: what stands in row kr + 1 is in the way
        if (kr + 1 < G.N) {
            const int real = (G.st > 0) != ((g_knob & 1) != 0) ? kr + 1 : G.N - 2 - kr;
            const uint8_t(*c)[4] = &g_col[G.ax ? 0 : 1][size_t((real + G.rowh) & 255) * W];
            for (int j = 0; j < G.M; ++j) { const uint8_t* q = c[(j + G.lineh) & 255]; const int16_t a = int16_t(q[0] << 8), b = int16_t(q[1] << 8), d = int16_t(q[2] << 8); const bool no = d == 0 || (g_knob & 2) != 0; g[j + 1] = a; k[j + 1] = no ? kNone0 : b; t[j + 1] = no ? kNone1 : d; }
            g[0] = g[G.M + 1] = 0; k[0] = k[G.M + 1] = kNone0; t[0] = t[G.M + 1] = kNone1;
            const int fall = int(std::floor(G.rise * 256.0f * float(G.N - kr))) - int(std::floor(G.rise * 256.0f * float(G.N - kr - 1)));   // whole steps that add up to the true slope
            for (int r = 0; r < kSunLines; ++r) {
                const float o = (float(r) + 0.5f) / float(kSunLines) + G.sl * float(kr + 1); const int fo = int(std::floor(o)); const float fr = o - float(fo);
                float tc = 1.0f; int dj = 0;
                if (G.sl > 0.0f && fr + G.sl > 1.0f) { tc = (1.0f - fr) / G.sl; dj = 1; } else if (G.sl < 0.0f && fr + G.sl < 0.0f) { tc = fr / -G.sl; dj = -1; }
                step_row(g + 1, k + 1, t + 1, dj, int16_t(float(fall) * tc), int16_t(fall), G.M, g_st[r].s + W - fo, g_st[r].b0 + W - fo, g_st[r].b1 + W - fo);
            }
        }
        out_row(kr, G);
        --g_row;
    }
    if (g_owed[g_back][1] == 0) { g_owed[g_back][0] = g_row + 1; g_owed[g_back][1] = from + 1; } else { g_owed[g_back][0] = std::min(g_owed[g_back][0], g_row + 1); g_owed[g_back][1] = std::max(g_owed[g_back][1], from + 1); }
    if (g_row < 0) { g_front = g_back; g_back = (g_back + 1) % 3; g_done_gen = G.gen; std::memcpy(g_done_dir, G.dir, sizeof G.dir); ++g_sweeps; }
    g_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return g_front >= 0 ? 1 : 0;
}
int sun_front() { return g_front; }
SunView sun_view() {
    SunView v;
    for (float& f : v.p) f = 0.0f;
    v.buf = g_front;
    if (g_front < 0) return v;
    std::memcpy(v.p, g_par[g_front], 7 * sizeof(float));
    const State& S = state();
    if (S.endless) { int64_t hx, hz; window_home(&hx, &hz); v.p[7] = float(hx - g_home[g_front][0]); v.p[8] = float(hz - g_home[g_front][1]); }   // the call counts from its own home, the map from the one it was swept from
    return v;
}
void sun_set_view(const SunView* v) { g_cur = v; }
const uint32_t* sun_data(int buf) { return buf >= 0 && buf < 3 ? g_tex[buf] : nullptr; }
int sun_rows(int buf, int which) { if (buf < 0 || buf > 2) return 0; return which == 0 ? g_owed[buf][0] : std::max(g_owed[buf][1] - g_owed[buf][0], 0); }
void sun_sent(int buf) { if (buf >= 0 && buf < 3) g_owed[buf][0] = g_owed[buf][1] = 0; }
void sun_resend() { for (int b = 0; b < 3; ++b) if (g_ever[b]) { g_owed[b][0] = 0; g_owed[b][1] = kSunRows; } }   // (a cart that never asked for a map owes nothing)
double sun_ms(bool reset) { const double v = g_sweeps ? g_ms / double(g_sweeps) : 0.0; if (reset) { g_ms = 0; g_sweeps = 0; } return v; }
void sun_test_knob(int v) { g_knob = v; }
int sun_state(int which) { switch (which) { case 4: return g_front >= 0 && g_row < 0 && g_done_gen == g_gen && std::memcmp(g_done_dir, g_want, sizeof g_want) == 0 ? 1 : 0; case 0: return g_front; case 1: return g_row; case 2: return G.slices; case 3: return int(g_sweeps); default: return 0; } }

float sunlit(const float* at, const float* n) {   // the GLSL's e_vox_sunlit
    SunView live;
    if (!g_cur) live = sun_view();
    const SunView& V = g_cur ? *g_cur : live;
    const float* P = V.p;
    if (P[0] < 0.5f || V.buf < 0) return 1.0f;
    const bool ax = P[1] < 0.5f;
    const float qx = at[0] + P[7], qz = at[2] + P[8];
    const float qa = (ax ? qx : qz) + (ax ? n[0] : n[2]) * 0.01f, qc = (ax ? qz : qx) + (ax ? n[2] : n[0]) * (0.5f / float(kSunLines));
    const float a = P[2] * qa + P[3], k = std::floor(a), y = at[1] + n[1] * 0.01f + P[5] * (k + 1.0f - a);
    if (!(a >= 0.0f && a < P[6])) return 1.0f;
    if (state().endless && !(qc >= 0.0f && qc < 256.0f)) return 1.0f;   // outside the window the map was swept from
    const float w = (qc - P[4] * a) * float(kSunLines) - 0.5f, wi = std::floor(w) + ((g_knob & 4) ? 1.0f : 0.0f), f = w - std::floor(w);
    const uint32_t* row = &g_tex[V.buf][size_t(k) * W * kSunLines];
    float l[2];
    for (int i = 0; i < 2; ++i) {
        const int id = int(wi) + i;
        const uint32_t t = row[(kSunLines == 2 ? ((id & 1) << 8) | ((id >> 1) & 255) : (id & 255))];
        const float s = float(t >> 20) * 0.015625f, b0 = float((t >> 10) & 1023u) * 0.0625f, b1 = float(t & 1023u) * 0.0625f;
        l[i] = std::min(std::max((y - s) * kSunSoft + 1.0f, 0.0f), 1.0f) * (1.0f - std::min(std::max(std::min(y - b0, b1 - y) * kSunSoft, 0.0f), 1.0f));
    }
    const float m = std::min(std::max((f - 0.5f) * kSunSharp + 0.5f, 0.0f), 1.0f);
    const float o = float(column_over(int64_t(std::floor(at[0] + n[0] * 0.01f)), int64_t(std::floor(at[2] + n[2] * 0.01f))));   // what hangs over this very column
    const float under = at[1] + n[1] * 0.01f < o ? std::min(std::max((y - o) * kSunSoft, 0.0f), 1.0f) : 0.0f;
    return (l[0] * (1.0f - m) + l[1] * m) * (1.0f - under);
}
}  // namespace ember::console::vox
