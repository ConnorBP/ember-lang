// vox_sun_test: the sun map (console_vox_sun.cpp), in the core and without GL.
//   the shade      60 random worlds (a block world with edges, 128 x 48 x 128 and 256 x 64 x 256, hills, lakes, plants, towers, trees, arches), 12 directions of the light: the map's answer
//                  against an exact walk of the light's ray over 200 blocks: at most 3% of the points differ, and all but 1 in 2,000 of the points lie within 0.6 block of an edge of a shadow
//   the reference the exact walk itself against vox_clear in worlds without plants
//   the ticks      the first map and a jump of the light by more than 3 degrees take 2 ticks, a change of land 8, a moved light 16; nothing moved: no work
//   digging        a block put in or taken out shows in the map after at most 17 ticks, also with a change every 5 ticks; a block that becomes a liquid or a plant stops throwing its shadow
//   the sun's day  600 ticks of a light in one upright plane: no flat ground goes light, dark, light
//   the controls   a sweep from the wrong side, a map without bands, lines read one off, no restart for a change of land, a light that turns round: each of them must fail its check
// Prints "vox_sun_test: PASS" on success.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "console_vox.hpp"
#include "console_vox_gpu.hpp"
#include "console_vox_internal.hpp"
#include "console_vox_sun.hpp"
#include "ember_console.hpp"

namespace vox = ember::console::vox;

namespace {
int g_checks = 0, g_fails = 0;
void ok(bool c, const std::string& what) {
  ++g_checks;
  if (!c) { ++g_fails; std::fprintf(stderr, "FAIL %s\n", what.c_str()); }
}
void control(const std::string& name, bool caught) {
  ++g_checks;
  if (!caught) { ++g_fails; std::fprintf(stderr, "FAIL control %s: the check did not notice\n", name.c_str()); }
  else std::printf("control %s: caught\n", name.c_str());
}

uint64_t g_rng = 0x2545F4914F6CDD1Dull;
uint32_t rnd() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return uint32_t(g_rng >> 16); }
int rnd(int n) { return int(rnd() % uint32_t(n)); }
double frnd() { return double(rnd() & 0xFFFFFF) / 16777216.0; }

bool load(const std::string& src) {
  ec_log_clear();
  ec_set_backend(0);
  char* sb = ec_src_buffer(int(src.size()));
  std::memcpy(sb, src.data(), src.size());
  return ec_load(int(src.size()), 1) >= 0;
}
bool g_ref_glass = false;   // the reference lets the sun through block 4 whatever its flags (the control)
int g_glass_in = 3;      // one cell in this many of what stands on the ground is glass
int g_glass_flags = -1;   // >= 0: block 4 is defined with these flags and the world is made with glass in it (33 << 8: clear glass; the control: holes only)
std::string cart(int sx, int sy, int sz) {
  return "@entry\nfn boot() -> i64 {\n    vox_new(" + std::to_string(sx) + ", " + std::to_string(sy) + ", " + std::to_string(sz) + ");\n"
         "    vox_block(1, 0, 0, 0);\n    vox_block(2, 0, 0, 1);\n    vox_block(3, 0, 0, 256);\n" + (g_glass_flags >= 0 ? "    vox_block(4, 0, 0, " + std::to_string(g_glass_flags) + ");\n" : std::string()) + "    return 1;\n}\n@on_tick\nfn tick() { }\n";
}

// ---- the world ----
struct World {
  int sx = 0, sy = 0, sz = 0;
  uint8_t* cells() const { return vox::mut().cells; }
  uint8_t& at(int x, int y, int z) const { return cells()[(size_t(x) * sz + z) * sy + y]; }
  bool solid(int x, int y, int z) const {
    if (x < 0 || z < 0 || x >= sx || z >= sz || y < 0) return y < 0;
    if (y >= sy) return false;
    const int v = at(x, y, z);
    return v != 0 && v < 128 && v != 2 && v != 3 && !(v == 4 && (g_glass_flags == 8448 + 4 || g_ref_glass));   // 2 a liquid, 3 a plant, 4 clear glass (when it is defined so)
  }
};
World g_w;

// a world with edges of sx x sy x sz, filled with hills, lakes, plants, towers, trees and arches; `layers`: a second canopy over some trees (columns with two gaps)
void make_world(int sx, int sy, int sz, bool layers, bool plants) {
  ok(load(cart(sx, sy, sz)), "the cart loads");
  ec_tick(0); ec_tick(0);
  g_w.sx = sx; g_w.sy = sy; g_w.sz = sz;
  std::memset(g_w.cells(), 0, size_t(sx) * sy * sz);
  const double pa = frnd() * 6.0, pb = frnd() * 6.0, f1 = 0.05 + frnd() * 0.08, f2 = 0.04 + frnd() * 0.08;
  std::vector<int> hh(size_t(sx) * sz);
  for (int x = 0; x < sx; ++x)
    for (int z = 0; z < sz; ++z) {
      int h = 8 + int(4.0 * std::sin(x * f1 + pa) + 4.0 * std::cos(z * f2 + pb) + 3.0 * std::sin((x + z) * 0.05));
      h = std::max(2, std::min(h, sy - 18));
      hh[size_t(x) * sz + z] = h;
    }
  for (int p = 0; p < 40; ++p) { const int cx = rnd(sx), cz = rnd(sz), r = 2 + rnd(5), d = rnd(5) - 2; for (int x = std::max(cx - r, 0); x < std::min(cx + r, sx); ++x) for (int z = std::max(cz - r, 0); z < std::min(cz + r, sz); ++z) hh[size_t(x) * sz + z] = std::max(2, std::min(hh[size_t(x) * sz + z] + d, sy - 18)); }
  for (int x = 0; x < sx; ++x)
    for (int z = 0; z < sz; ++z) {
      const int h = hh[size_t(x) * sz + z];
      for (int y = 0; y < h; ++y) g_w.at(x, y, z) = 1;
      for (int y = h; y < 7; ++y) g_w.at(x, y, z) = 2;
      if (plants && h >= 7 && rnd(20) == 0) g_w.at(x, h, z) = 3;
    }
  const int towers = 6 + rnd(6), trees = 8 + rnd(12), arches = 2 + rnd(3);
  for (int t = 0; t < towers; ++t) {
    const int x0 = 4 + rnd(sx - 12), z0 = 4 + rnd(sz - 12), w = 1 + rnd(3), d = 1 + rnd(3), hgt = 4 + rnd(14);
    for (int x = x0; x < x0 + w; ++x) for (int z = z0; z < z0 + d; ++z) for (int y = hh[size_t(x) * sz + z]; y < std::min(hh[size_t(x0) * sz + z0] + hgt, sy - 2); ++y) g_w.at(x, y, z) = 1;
  }
  for (int t = 0; t < trees; ++t) {
    const int x = 4 + rnd(sx - 8), z = 4 + rnd(sz - 8), h = hh[size_t(x) * sz + z], th = 3 + rnd(3);
    if (h < 7 || h + th + 4 >= sy) continue;
    for (int y = h; y < h + th; ++y) g_w.at(x, y, z) = 1;
    for (int dx = -2; dx <= 2; ++dx) for (int dz = -2; dz <= 2; ++dz) for (int y = h + th; y < h + th + 2; ++y) if (std::abs(dx) + std::abs(dz) < 4) g_w.at(x + dx, y, z + dz) = 1;
    if (layers && rnd(2) == 0 && h + th + 8 < sy) for (int dx = -1; dx <= 1; ++dx) for (int dz = -1; dz <= 1; ++dz) g_w.at(x + dx, h + th + 6, z + dz) = 1;   // a second roof over the crown: two gaps
  }
  for (int t = 0; t < arches; ++t) {
    const int x0 = 4 + rnd(sx - 12), z0 = 4 + rnd(sz - 12), len = 5 + rnd(4);
    const bool alongx = rnd(2) == 0;
    for (int i = 0; i < len; ++i) {
      const int x = x0 + (alongx ? i : 0), z = z0 + (alongx ? 0 : i), h = hh[size_t(x0) * sz + z0];
      for (int y = h; y < h + 8 && y < sy - 1; ++y) if (!(i >= 1 && i < len - 1 && y < h + 4)) g_w.at(x, y, z) = 1;
    }
  }
  if (g_glass_flags >= 0)   // a third of what stands on the ground is glass (windows, roofs, a glass tree): the hills themselves stay stone
    for (int x = 0; x < sx; ++x) for (int z = 0; z < sz; ++z) for (int y = hh[size_t(x) * sz + z]; y < sy; ++y) if (g_w.at(x, y, z) == 1 && ((x * 7 + y * 13 + z * 29) % g_glass_in) == 0) g_w.at(x, y, z) = 4;
  vox::touch_all();
}

// ---- the exact light: a walk of the ray through the cells (float64), up to `reach` blocks ----
bool exact_clear(double px, double py, double pz, const double* d, double reach) {
  int x = int(std::floor(px)), y = int(std::floor(py)), z = int(std::floor(pz));
  const double D[3] = {d[0], d[1], d[2]};
  const int st[3] = {D[0] > 0 ? 1 : -1, D[1] > 0 ? 1 : -1, D[2] > 0 ? 1 : -1};
  double tmax[3], td[3];
  const double P[3] = {px, py, pz};
  const int C[3] = {x, y, z};
  for (int i = 0; i < 3; ++i) {
    if (std::fabs(D[i]) < 1e-12) { tmax[i] = 1e30; td[i] = 1e30; continue; }
    td[i] = std::fabs(1.0 / D[i]);
    const double edge = D[i] > 0 ? C[i] + 1 : C[i];
    tmax[i] = (edge - P[i]) / D[i];
  }
  int c[3] = {x, y, z};
  double t = 0;
  while (t < reach) {
    int a = 0;
    if (tmax[1] < tmax[a]) a = 1;
    if (tmax[2] < tmax[a]) a = 2;
    t = tmax[a]; c[a] += st[a]; tmax[a] += td[a];
    if (t >= reach) break;
    if (c[0] < 0 || c[2] < 0 || c[0] >= g_w.sx || c[2] >= g_w.sz) return true;
    if (c[1] >= g_w.sy) return true;
    if (g_w.solid(c[0], c[1], c[2])) return false;
  }
  return true;
}

// the twelve directions: elevations of 24 to 80 degrees (the game keeps y >= 0.4 |x|), every quarter of the compass and the diagonals
void direction(int i, float* d) {
  const double az = (i * 30 + 7) * M_PI / 180.0, el = (i % 4 == 0 ? 24 : i % 4 == 1 ? 38 : i % 4 == 2 ? 55 : 80) * M_PI / 180.0;
  d[0] = float(std::cos(el) * std::cos(az)); d[1] = float(std::sin(el)); d[2] = float(std::cos(el) * std::sin(az));
}
// ticks until the map is the one for the direction (the light is asked for every tick, as a game does)
int sweep_ticks(const float* d, int limit = 64) {
  for (int t = 1; t <= limit; ++t) { vox::sun_want(d[0], d[1], d[2]); if (vox::sun_state(4)) return t; }
  return -1;
}

struct Pt { double at[3]; float n[3]; };
// a point on the top of a column's highest block (kind 0) or on a side of a block with air beside it (kind 1)
bool pick(int kind, Pt& p) {
  for (int tries = 0; tries < 200; ++tries) {
    const int x = 1 + rnd(g_w.sx - 2), z = 1 + rnd(g_w.sz - 2);
    int top = -1;
    for (int y = g_w.sy - 1; y >= 0; --y) if (g_w.solid(x, y, z)) { top = y; break; }
    if (top < 0) continue;
    if (kind == 0) { p.at[0] = x + frnd(); p.at[1] = top + 1; p.at[2] = z + frnd(); p.n[0] = 0; p.n[1] = 1; p.n[2] = 0; return true; }
    const int y = std::max(0, top - rnd(std::min(top + 1, 6)));
    if (!g_w.solid(x, y, z)) continue;
    static const int S[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    const int s = rnd(4);
    if (g_w.solid(x + S[s][0], y, z + S[s][1])) continue;
    p.n[0] = float(S[s][0]); p.n[1] = 0; p.n[2] = float(S[s][1]);
    p.at[0] = x + 0.5 + 0.5 * S[s][0]; p.at[2] = z + 0.5 + 0.5 * S[s][1];
    p.at[1] = y + frnd();
    if (S[s][0] == 0) p.at[0] = x + frnd(); else p.at[2] = z + frnd();
    return true;
  }
  return false;
}
bool exact_at(const Pt& p, const double* d, double du = 0, double dv = 0) {   // the light at the point moved by du, dv along the face (a top: x, z; a side: along it, up)
  double q[3] = {p.at[0], p.at[1], p.at[2]};
  if (p.n[1] > 0.5f) { q[0] += du; q[2] += dv; }
  else { if (p.n[0] != 0.0f) q[2] += du; else q[0] += du; q[1] += dv; }
  return exact_clear(q[0] + p.n[0] * 0.01, q[1] + p.n[1] * 0.01, q[2] + p.n[2] * 0.01, d, 200.0);
}
bool near_edge(const Pt& p, const double* d, bool here) {   // a different answer within 0.6 block along the face
  static const double O[8][2] = {{0.6, 0}, {-0.6, 0}, {0, 0.6}, {0, -0.6}, {0.42, 0.42}, {-0.42, 0.42}, {0.42, -0.42}, {-0.42, -0.42}};
  for (const auto& o : O) if (exact_at(p, d, o[0], o[1]) != here) return true;
  return false;
}

struct Tally { long n = 0, differ = 0, excused = 0; long kn[2][4] = {}, kd[2][4] = {}, ke[2][4] = {}; };
// every world: directions, points. Returns what differed
Tally shade_run(int worlds, int points_per_dir, bool layers) {
  Tally T;
  for (int w = 0; w < worlds; ++w) {
    const bool big = (w % 3) == 2;
    make_world(big ? 256 : 128, big ? 64 : 48, big ? 256 : 128, layers, w % 2 == 0);
    for (int i = 0; i < 12; ++i) {
      float df[3]; direction((i + w) % 12, df);
      const int t = sweep_ticks(df);
      ok(t > 0, "a map of world " + std::to_string(w) + " is made");
      const double d[3] = {df[0], df[1], df[2]}, l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), dn[3] = {d[0] / l, d[1] / l, d[2] / l};
      for (int k = 0; k < points_per_dir; ++k) {
        Pt p;
        if (!pick(k % 3 == 2 ? 1 : 0, p)) continue;
        if (double(p.n[0]) * dn[0] + double(p.n[2]) * dn[2] <= 0.02 && p.n[1] < 0.5f) continue;   // a face that looks away from the light is never asked (the shader's `facing`)
        const bool ex = exact_at(p, dn);
        const float at[3] = {float(p.at[0]), float(p.at[1]), float(p.at[2])};
        const bool mp = vox::sunlit(at, p.n) > 0.5f;
        ++T.n;
        const int kd = p.n[1] > 0.5f ? 0 : 1, el = (i + w) % 12 % 4;
        ++T.kn[kd][el];
        if (ex != mp) { ++T.differ; ++T.kd[kd][el]; if (near_edge(p, dn, ex)) { ++T.excused; ++T.ke[kd][el]; } else if (std::getenv("SUN_TEST_DETAIL")) std::printf("  off-edge: %s point %.2f %.2f %.2f n %.0f %.0f %.0f dir %.2f %.2f %.2f exact %d\n", kd ? "side" : "top", p.at[0], p.at[1], p.at[2], p.n[0], p.n[1], p.n[2], dn[0], dn[1], dn[2], ex ? 1 : 0); }
      }
    }
  }
  return T;
}

// ---- the reference against vox_clear (a world without plants) ----
void reference_test() {
  make_world(128, 48, 128, false, false);
  long n = 0, same = 0;
  for (int k = 0; k < 4000; ++k) {
    Pt p; if (!pick(k % 3 == 2 ? 1 : 0, p)) continue;
    float df[3]; direction(rnd(12), df);
    const double d[3] = {df[0], df[1], df[2]};
    const bool e = exact_at(p, d);
    const float a = vox::clear(float(p.at[0] + p.n[0] * 0.01), float(p.at[1] + p.n[1] * 0.01), float(p.at[2] + p.n[2] * 0.01), df[0], df[1], df[2], 200.0f);
    ++n; same += (a > 0.5f) == e;
  }
  std::printf("SUN_REF %ld rays: %.2f%% equal to vox_clear\n", n, 100.0 * double(same) / double(n));
  ok(same * 1000 >= n * 995, "the exact walk of this test equals vox_clear (in worlds without plants)");
}

void shade_tests() {
  const Tally T = shade_run(60, 280, false);
  std::printf("SUN_SHADE %ld points: %ld differ (%.2f%%), %ld of them within 0.6 block of an edge\n", T.n, T.differ, 100.0 * double(T.differ) / double(T.n), T.excused);
  if (std::getenv("SUN_TEST_DETAIL")) for (int k = 0; k < 2; ++k) for (int e = 0; e < 4; ++e) std::printf("  %s elevation class %d: %ld points, %ld differ (%.1f%%), %ld not at an edge\n", k ? "side" : "top ", e, T.kn[k][e], T.kd[k][e], 100.0 * double(T.kd[k][e]) / double(std::max(T.kn[k][e], 1L)), T.kd[k][e] - T.ke[k][e]);
  ok(T.n > 150000, "enough points were tried (" + std::to_string(T.n) + ")");
  ok(T.differ * 100 <= T.n * 3, "at most 3% of the points have another light than the exact ray's");
  ok((T.differ - T.excused) * 2000 <= T.n, "the points that differ lie within 0.6 block of an edge of a shadow, but for at most 1 in 2,000 (" + std::to_string(T.differ - T.excused) + " do not: a point a hair from a block's face)");
  const Tally L = shade_run(6, 60, true);
  std::printf("SUN_LAYERS %ld points in columns with two gaps: %ld differ (%.2f%%)\n", L.n, L.differ, 100.0 * double(L.differ) / double(L.n));
  ok(L.differ * 100 <= L.n * 6, "with two gaps in a column (the largest counts) at most 6% differ");
  // the controls
  struct K { int knob; const char* name; };
  for (const K& k : {K{1, "a sweep from the wrong side"}, K{2, "a map without bands"}, K{4, "lines read one off"}}) {
    vox::sun_test_knob(k.knob);
    const Tally C = shade_run(6, 60, false);
    vox::sun_test_knob(0);
    const bool bad = C.differ * 100 > C.n * 3 || (C.differ - C.excused) * 2000 > C.n;
    std::printf("SUN_CONTROL %s: %ld of %ld differ, %ld not at an edge\n", k.name, C.differ, C.n, C.differ - C.excused);
    control(k.name, bad);
  }
}

// glass: the sun goes through a clear block (shape 33), against the same exact walk that lets the ray pass glass. The control: the block defined without the shape (holes only, as glass was)
// throws its shadow, and the check must see it.
void glass_tests() {
  g_glass_flags = 8448 + 4; g_glass_in = 3;
  const Tally G = shade_run(18, 160, false);
  std::printf("SUN_GLASS %ld points in worlds with glass: %ld differ (%.2f%%), %ld of them within 0.6 block of an edge\n", G.n, G.differ, 100.0 * double(G.differ) / double(std::max(G.n, 1L)), G.excused);
  ok(G.n > 20000, "enough points were tried in the glass worlds (" + std::to_string(G.n) + ")");
  ok(G.differ * 100 <= G.n * 4, "in worlds with glass at most 4% of the points have another light than the exact ray's");
  ok((G.differ - G.excused) * 1000 <= G.n, "the points that differ lie within 0.6 block of an edge of a shadow, but for at most 1 in 1,000 (" + std::to_string(G.differ - G.excused) + " do not)");
  g_glass_in = 1;   // everything that stands on the ground is glass: the exact ray sees bare hills, so the map must show no shadow of a tower or a tree
  const Tally A = shade_run(18, 160, false);
  std::printf("SUN_GLASS_ALL %ld points, everything on the ground glass: %ld differ (%.2f%%)\n", A.n, A.differ, 100.0 * double(A.differ) / double(std::max(A.n, 1L)));
  ok(A.differ * 100 <= A.n * 4, "with everything on the ground made of glass at most 4% of the points have another light than the bare hills' exact ray");
  // the control's reference lets the sun through glass (as it should be) while the engine, with the shape left out (holes only), does not
  g_glass_flags = 4; g_ref_glass = true;
  const Tally C = shade_run(18, 160, false);
  g_ref_glass = false; g_glass_in = 3;
  std::printf("SUN_GLASS_CONTROL shape 33 left out: %ld of %ld differ\n", C.differ, C.n);
  control("shape 33 left out of glass (the towers' and trees' shadows come back: 1.3 times the differences of the glass)", C.differ * 10 > A.differ * 13);
  g_glass_flags = -1;
}

// ---- how many ticks ----
void tick_tests() {
  make_world(128, 48, 128, false, true);
  vox::sun_reset();
  float a[3] = {0.5f, 0.8f, 0.3f};
  ok(vox::sun_want(a[0], a[1], a[2]) == 0, "vox_sun answers 0 before the first map is ready");
  ok(vox::sun_want(a[0], a[1], a[2]) == 1, "vox_sun answers 1 once the map is ready (the first map took 2 ticks)");
  ok(vox::sun_state(4) == 1, "the first map is the map of the direction asked for");
  const int s0 = vox::sun_state(3);
  for (int i = 0; i < 20; ++i) vox::sun_want(a[0], a[1], a[2]);
  ok(vox::sun_state(3) == s0, "nothing moved: no sweep begins");
  float b[3] = {0.5f, 0.8f, 0.35f};   // a small move of the light
  int t = sweep_ticks(b);
  ok(t == 16, "only the light moved a little: a sweep takes 16 ticks (" + std::to_string(t) + ")");
  float c[3] = {-0.6f, 0.7f, 0.2f};   // a jump
  t = sweep_ticks(c);
  ok(t == 2, "the light jumped by more than 3 degrees: a sweep takes 2 ticks (" + std::to_string(t) + ")");
  g_w.at(40, 30, 40) = 1; vox::touch_all(); vox::sun_reset(); sweep_ticks(c);   // (a new world state for the next two: the land changes in the middle of the world)
  g_w.at(41, 30, 40) = 1; vox::touch_range((size_t(41) * g_w.sz + 40) * g_w.sy + 30, 1);
  t = sweep_ticks(c);
  ok(t == 8, "the land changed: a sweep takes 8 ticks (" + std::to_string(t) + ")");
  // a moved light with a sweep going: a change of land begins it again with 8
  float e[3] = {-0.6f, 0.7f, 0.22f};
  for (int i = 0; i < 4; ++i) vox::sun_want(e[0], e[1], e[2]);   // 16 slices: 4 of them gone
  g_w.at(42, 30, 40) = 1; vox::touch_range((size_t(42) * g_w.sz + 40) * g_w.sy + 30, 1);
  int more = 0;
  while (!vox::sun_state(4) && more < 40) { vox::sun_want(e[0], e[1], e[2]); ++more; }
  ok(vox::sun_state(4) == 1 && more <= 8 + 1, "an idle sweep (16) is begun again for a change of land, which then takes 8 ticks (" + std::to_string(more) + ")");
  // a sweep of 8 is never thrown away: changes every 3 ticks still end in a finished map at most 8 + 8 ticks after the first
  g_w.at(43, 30, 40) = 1; vox::touch_range((size_t(43) * g_w.sz + 40) * g_w.sy + 30, 1);
  int ticks = 0, done_at = -1;
  const int s1 = vox::sun_state(3);
  for (; ticks < 40; ++ticks) {
    vox::sun_want(e[0], e[1], e[2]);
    if (ticks % 3 == 2) { g_w.at(50 + ticks / 3, 30, 40) = 1; vox::touch_range((size_t(50 + ticks / 3) * g_w.sz + 40) * g_w.sy + 30, 1); }
    if (done_at < 0 && vox::sun_state(3) > s1) done_at = ticks + 1;
  }
  ok(done_at > 0 && done_at <= 8, "changes every 3 ticks do not throw a sweep of 8 away: its map came after " + std::to_string(done_at) + " ticks");
  // a stranger's numbers
  vox::sun_want(NAN, INFINITY, -1e30f); vox::sun_want(0, 0, 0); vox::sun_want(1e30f, 1e30f, 1e30f); vox::sun_want(0, -5, 0);
  ok(true, "NaN, infinity, zero and huge directions do not crash");
}

// ---- digging ----
bool shade_at(double x, double y, double z) { const float at[3] = {float(x), float(y), float(z)}, n[3] = {0, 1, 0}; return vox::sunlit(at, n) > 0.5f; }
void flat_world() {   // flat ground 8 blocks thick
  make_world(128, 48, 128, false, false);
  for (int x = 0; x < 128; ++x) for (int z = 0; z < 128; ++z) for (int y = 0; y < 48; ++y) g_w.at(x, y, z) = y < 8 ? 1 : 0;
  vox::touch_all();
}
void put(int x, int y, int z, int id) { g_w.at(x, y, z) = uint8_t(id); vox::touch_range((int64_t(x) * g_w.sz + z) * g_w.sy + y, 1); }
// a pillar of 8 blocks at (px, pz), the light from the east at 45 degrees: the shadow lies 8 blocks to the west of it. Ticks until the ground 4 blocks west of it is dark.
int dig_ticks(int mode, int trial) {
  const float s2[3] = {0.7071f, 0.7071f, 0.02f * float(trial + 1)};
  sweep_ticks(s2);
  const int px = 116 + trial, pz = 50 + trial * 3;
  for (int i = 0; i < 1 + (trial & 3); ++i) { const float m[3] = {s2[0], s2[1], s2[2] + 0.001f * float(i + 1)}; vox::sun_want(m[0], m[1], m[2]); }   // the light moved a very little: a sweep of 16 is under way
  for (int y = 8; y < 16; ++y) put(px, y, pz, 1);
  int first = -1;
  for (int t = 1; t <= 60 && first < 0; ++t) {
    if (mode == 1 && t % 5 == 0) put(100 + t / 5, 8, 20, 1);
    vox::sun_want(s2[0], s2[1], s2[2]);
    if (!shade_at(px - 3.5, 8.0, pz + 0.5 - 4.0 * double(s2[2]) / double(s2[0]))) first = t;   // the middle of the shadow's strip
  }
  if (first < 0 && std::getenv("SUN_TEST_DETAIL")) { std::printf("dig: pillar at %d,%d never shades; state front %d row %d slices %d done %d\n", px, pz, vox::sun_front(), vox::sun_state(1), vox::sun_state(2), vox::sun_state(4)); for (double x = px - 9; x < px + 3; x += 1.0) std::printf("   x %.1f lit %d\n", x, shade_at(x + 0.5, 8.0, pz + 0.5) ? 1 : 0); }
  for (int y = 8; y < 16; ++y) put(px, y, pz, 0);
  sweep_ticks(s2, 80);
  return first < 0 ? 99 : first;
}
void dig_tests() {
  for (int mode = 0; mode < 3; ++mode) {   // 0 a block put in, 1 the same with a change every 5 ticks, 2 the control: no restart of a sweep for a change of land
    vox::sun_test_knob(mode == 2 ? 8 : 0);
    flat_world();
    int worst = 0;
    for (int trial = 0; trial < 6; ++trial) { const int f = dig_ticks(mode, trial); if (std::getenv("SUN_TEST_DETAIL")) std::printf("dig mode %d trial %d: %d ticks\n", mode, trial, f); worst = std::max(worst, f); }
    if (mode < 2) ok(worst <= 17, std::string("a pillar put in shades the ground after at most 17 ticks") + (mode ? ", with a change every 5 ticks" : "") + " (worst " + std::to_string(worst) + ")");
    else control("no restart of a running sweep for a change of land", worst > 17);
    vox::sun_test_knob(0);
  }
  // a block that becomes a liquid or a plant stops throwing its shadow, and throws it again as a solid
  flat_world();
  const float s[3] = {0.7071f, 0.7071f, 0.0f};
  for (int y = 8; y < 16; ++y) put(70, y, 50, 4);
  sweep_ticks(s);
  ok(!shade_at(66.5, 8.0, 50.5), "a pillar of a solid block shades the ground west of it");
  int64_t u = 0;
  vox::set_block(4, 0, 0, 1, &u);   // a liquid
  ok(sweep_ticks(s) > 0 && shade_at(66.5, 8.0, 50.5), "a block redefined as a liquid throws no shadow any more");
  vox::set_block(4, 0, 0, 0, &u);
  ok(sweep_ticks(s) > 0 && !shade_at(66.5, 8.0, 50.5), "and a solid again");
  vox::set_block(4, 0, 0, 256, &u);   // a plant
  ok(sweep_ticks(s) > 0 && shade_at(66.5, 8.0, 50.5), "a block redefined as a plant throws no shadow either");
  vox::set_block(4, 0, 0, 0, &u);
  // a new world: the map is gone until it is made again
  flat_world();
  ok(vox::sun_front() < 0 || vox::sun_state(4) == 0, "a new world has no map until the light is asked for again");
  ok(sweep_ticks(s) > 0 && vox::sun_state(4) == 1, "and a map is made for it");
}

// ---- a day: the light in one upright plane (x to z as 1 to 0.42), over a wall on flat ground ----
int flicker_count(bool turning) {
  flat_world();
  for (int y = 8; y < 20; ++y) for (int z = 40; z < 60; ++z) put(64, y, z, 1);   // a wall across x, 12 high
  const int N = 600;
  std::vector<std::vector<char>> seq;   // for each probe the lit sequence
  std::vector<std::pair<double, double>> probes;
  for (int x = 40; x < 90; x += 2) for (int z = 44; z < 56; z += 4) probes.push_back({x + 0.5, z + 0.5});
  seq.assign(probes.size(), std::vector<char>());
  float d[3] = {0, 1, 0};
  for (int t = 0; t < N; ++t) {
    const double th = (20.0 + 140.0 * t / double(N)) * M_PI / 180.0;   // elevation 20 .. 160 degrees from the east horizon over the zenith to the west
    if (!turning) { d[0] = float(std::cos(th)); d[1] = float(std::sin(th)); d[2] = float(0.42 * std::cos(th)); }
    else { const double az = (t / double(N)) * 2.0 * M_PI * 2.0; d[0] = float(0.8 * std::cos(az)); d[1] = float(0.6); d[2] = float(0.8 * std::sin(az)); }
    d[1] = std::max(d[1], 0.4f * std::fabs(d[0]));
    vox::sun_want(d[0], d[1], d[2]);
    if (t % 4 == 3) for (size_t i = 0; i < probes.size(); ++i) seq[i].push_back(shade_at(probes[i].first, 8.0, probes[i].second) ? 1 : 0);
  }
  int bad = 0;
  for (size_t pi = 0; pi < seq.size(); ++pi) { const auto& q = seq[pi]; int changes = 0; for (size_t i = 1; i < q.size(); ++i) changes += q[i] != q[i - 1]; bad += changes > 2; if (changes > 2 && std::getenv("SUN_TEST_DETAIL")) { std::printf("  flicker probe %.1f %.1f:", probes[pi].first, probes[pi].second); for (char c : q) std::printf("%d", int(c)); std::printf("\n"); } }
  return bad;
}
void zenith_debug() {
  flat_world();
  for (int y = 8; y < 20; ++y) for (int z = 40; z < 60; ++z) put(64, y, z, 1);
  for (double deg : {89.0, 89.5, 89.8, 90.0, 90.1, 90.25, 90.47, 90.7, 90.9, 91.0, 91.2}) {
    const double th = deg * M_PI / 180.0;
    float d[3] = {float(std::cos(th)), float(std::sin(th)), float(0.42 * std::cos(th))};
    d[1] = std::max(d[1], 0.4f * std::fabs(d[0]));
    const int t = sweep_ticks(d, 200);
    { const vox::SunView V = vox::sun_view(); const uint32_t* D = vox::sun_data(V.buf); std::printf("  view axis %.0f st %.0f off %.0f sl %.3f rise %.2f rows %.0f buf %d\n", V.p[1], V.p[2], V.p[3], V.p[4], V.p[5], V.p[6], V.buf);
      for (double x : {62.5, 63.5, 64.5, 65.5, 66.5, 67.5, 68.5, 69.5, 70.5, 75.5, 100.5}) { const double a = V.p[2] * x + V.p[3]; const int k = int(std::floor(a)); const double qc = 50.5 + 0.25, w = (qc - V.p[4] * a) * 2 - 0.5; const int wi = int(std::floor(w)); for (int i = 0; i < 2; ++i) { const int id = wi + i; const uint32_t t = D[size_t(k) * 512 + (((id & 1) << 8) | ((id >> 1) & 255))]; std::printf("    x %.1f a %.2f k %d line %d: shadow %.2f band %.2f..%.2f\n", x, a, k, id, double(t >> 20) / 64.0, double((t >> 10) & 1023) / 16.0, double(t & 1023) / 16.0); } } }
    std::printf("  th %.1f dir %.4f %.4f %.4f ticks %d  probes:", deg, d[0], d[1], d[2], t);
    for (double x : {60.5, 63.5, 64.5, 65.5, 68.5, 72.5}) std::printf(" %d", shade_at(x, 8.0, 50.5) ? 1 : 0);
    std::printf("\n");
  }
}
void zenith_debug2() {
  flat_world();
  for (int y = 8; y < 20; ++y) for (int z = 40; z < 60; ++z) put(64, y, z, 1);
  for (int t = 0; t < 600; ++t) {
    const double th = (20.0 + 140.0 * t / 600.0) * M_PI / 180.0;
    float d[3] = {float(std::cos(th)), float(std::sin(th)), float(0.42 * std::cos(th))};
    d[1] = std::max(d[1], 0.4f * std::fabs(d[0]));
    vox::sun_want(d[0], d[1], d[2]);
    if (t >= 280 && t < 340) std::printf("  t %d th %.2f dir %.4f %.4f %.4f front %d row %d slices %d  p68.5=%d\n", t, th * 180 / M_PI, d[0], d[1], d[2], vox::sun_front(), vox::sun_state(1), vox::sun_state(2), shade_at(68.5, 8.0, 50.5) ? 1 : 0);
  }
}
void day_tests() {
  if (std::getenv("SUN_TEST_ZENITH")) { zenith_debug(); zenith_debug2(); }
  const int calm = flicker_count(false);
  std::printf("SUN_DAY %d probes flicker in a day of the light in one plane\n", calm);
  ok(calm == 0, "the light in one upright plane over 600 ticks: no flat ground goes light, dark, light (" + std::to_string(calm) + " do)");
  const int turned = flicker_count(true);
  std::printf("SUN_DAY_TURN %d probes flicker when the light turns round\n", turned);
  control("a light that turns round (the azimuth)", turned > 0);
}

}  // namespace

// ---- the bytes of the map: the same on every target (x64, AArch64 with the NEON rows of console/kern, AArch64 with EMBER_KERN_PLAIN) ----
// A world made of whole numbers only (no sine), four lights; the whole map of each is hashed (FNV-1a over its words). The numbers below were worked out on x64 with the plain
// twins and on AArch64 under QEMU with NEON; a target that disagrees draws shadows another target does not.
uint64_t map_hash() {
  const uint32_t* d = vox::sun_data(vox::sun_front());
  uint64_t h = 1469598103934665603ull;
  for (size_t i = 0; i < size_t(256) * 512; ++i) { h ^= d[i]; h *= 1099511628211ull; }
  return h;
}
void bytes_test() {
  flat_world();
  for (int i = 0; i < 40; ++i) { const int x = (i * 37) % 120 + 4, z = (i * 53) % 120 + 4, hgt = 3 + (i * 7) % 12; for (int y = 8; y < 8 + hgt; ++y) put(x, y, z, 2); }
  for (int x = 40; x < 60; ++x) { put(x, 14, 90, 2); put(x, 15, 90, 2); }                                   // a wall with an arch under it
  for (int y = 8; y < 14; ++y) { put(40, y, 90, 2); put(59, y, 90, 2); }
  for (int x = 70; x < 78; ++x) for (int z = 20; z < 28; ++z) put(x, 20, z, 2);                              // a roof on nothing
  const float L[4][3] = {{0.8f, 0.5f, 0.3f}, {-0.6f, 0.7f, 0.4f}, {0.2f, 0.9f, -0.7f}, {0.05f, 0.3f, 0.95f}};
  uint64_t hs[4];
  for (int i = 0; i < 4; ++i) { ok(sweep_ticks(L[i]) > 0, "a map is made for the light " + std::to_string(i)); hs[i] = map_hash(); }
  std::printf("SUN_BYTES %016llx %016llx %016llx %016llx\n", (unsigned long long)hs[0], (unsigned long long)hs[1], (unsigned long long)hs[2], (unsigned long long)hs[3]);
  static const uint64_t want[4] = {0x825a62b2b38f4b83ull, 0x3519cfadf90d0383ull, 0x163ff96cc913f383ull, 0x28957688b52b0b83ull};
  for (int i = 0; i < 4; ++i) ok(hs[i] == want[i], "the map of the light " + std::to_string(i) + " is the same on every target");
}

int main(int argc, char** argv) {
  (void)argc; (void)argv;
  ec_set_limits(2000000000, 2000000000, 0);
  bytes_test();   // first: the buffers of the map are still clean (the other tests make worlds with sines, which differ a little between targets)
  reference_test();
  shade_tests();
  glass_tests();
  tick_tests();
  dig_tests();
  day_tests();
  std::printf("vox_sun_test: %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
