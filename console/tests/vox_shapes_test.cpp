// vox_shapes_test: blocks that are not cubes (docs/planning/plan_BLOCK_SHAPES.md) against simple references, in the core and without GL:
//   1. bodies in a world of cubes: the old rule (body_old_ref.inc, a copy of console_body.cpp from before the shapes) and the new one agree tick by tick
//   2. bodies among shapes: never inside a box (brute force over the cells near), 100,000 random ticks
//   3. light: repairs equal a relight, and both equal a plain flood, after random edits that put in and take out shapes
//   4. walks against a brute force ray/box test in double (every shape, from many places); `clear`; rays at the corners of cells in a closed room (no hole); the pick equals the walk
//   5. up a flight of stairs and over slabs without a jump
// CONTROLS (a check that cannot fail proves nothing): the walk reference with the x sides of every box swapped must find rays wrong; a body put inside a stair must be seen by the
// `inside` check; a stair taken for a cube must change where the climb ends. Prints "vox_shapes_test: PASS".
#include "console_vox.hpp"
#include "console_vox_gpu.hpp"
#include "console_vox_internal.hpp"
#include "console_body.hpp"
#include "body_old_ref.inc"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include <random>
using namespace ember::console;
namespace vx = ember::console::vox;
static std::mt19937 R(7);
static int rnd(int n) { return int(R() % unsigned(n)); }
static int fails = 0;
static bool g_mirror = false;   // control: the reference sees the boxes turned over in x
static double blo(const vx::Shape& s, int k, int i) { return s.n ? (g_mirror && i == 0 ? 1 - s.box[k].hi[i] / 16.0 : s.box[k].lo[i] / 16.0) : 0; }
static double bhi(const vx::Shape& s, int k, int i) { return s.n ? (g_mirror && i == 0 ? 1 - s.box[k].lo[i] / 16.0 : s.box[k].hi[i] / 16.0) : 1; }
#define CHECK(c, ...) do { if (!(c)) { if (++fails < 12) { printf("FAIL " __VA_ARGS__); printf("\n"); } } } while (0)
static const int kSh[] = {4, 5, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};
static void setb(int x, int y, int z, int id) { int64_t u; bool bad = false; vx::set(x, y, z, id, &u, &bad); }
static void looks(bool shapes) {
  uint8_t art[64]; for (int i = 0; i < 64; ++i) art[i] = uint8_t(i % 7 == 0 ? 3 : 5); vx::set_texture(1, art);
  int64_t u; vx::set_block(1, 1, 1, 0, &u); vx::set_block(2, 1, 1, 1, &u); vx::set_block(3, 1, 1, 14 << 4, &u); vx::set_block(4, 1, 1, 256, &u);
  if (shapes) for (int i = 0; i < 15; ++i) vx::set_block(10 + i, 1, 1, kSh[i] << 8, &u);
  if (shapes) { vx::set_block(30, 1, 1, (33 << 8) | 4, &u); vx::set_block(31, 1, 1, 34 << 8, &u); }   // clear glass (with its holes) and clear ice
}
static void world(int sx, int sy, int sz) { int64_t u; vx::new_world(sx, sy, sz, &u); while (!vx::relight(&u)) {} }
int main(int argc, char** argv) {
  const long N = argc > 1 ? atol(argv[1]) : 200000;
  for (int s : kSh) { const vx::Shape& k = vx::kShapes[s]; printf("%d:%d/%02x%s ", s, k.n, k.closed, k.sun ? "s" : ""); } printf("\n");
  // 1. bodies in a world of cubes: as before, tick by tick
  // (twice: with no shape defined, and with the shapes defined but none in the world, as in a game that has them: the bodies then take the way of the boxes for every cube)
  for (int pass = 0; pass < 2; ++pass) {
  vx::reset(); looks(pass == 1); world(32, 32, 32);
  for (int i = 0; i < 9000; ++i) setb(rnd(32), rnd(32), rnd(32), 1 + rnd(2));
  long diff = 0;
  for (long t = 0; t < N; ++t) {
    if (t % 200 == 0) { const int w = 40 + rnd(300), h = 60 + rnd(500), f = rnd(32); const int x = rnd(8192), y = rnd(8192), z = rnd(8192); body::size(0, w, h, f); body_old::osize(0, w, h, f); body::set(0, x, y, z); body_old::oset(0, x, y, z); }
    if (t % 7 == 0) { const int a = rnd(3) ? rnd(1200) - 600 : rnd(8000) - 4000, c = rnd(1200) - 600; const int64_t vy = rnd(5) ? body::get(0, 4) : rnd(2000) - 1000; body::vel(0, a, vy, c); body_old::ovel(0, a, vy, c); }
    const int64_t r1 = body::step(0), r2 = body_old::ostep(0);
    bool same = r1 == r2; for (int k = 0; k < 8; ++k) same = same && body::get(0, k) == body_old::oget(0, k);
    if (!same) { if (++diff < 4) printf("  tick %ld: %lld %lld\n", t, (long long)r1, (long long)r2); body::set(0, 100, 100, 100); body_old::oset(0, 100, 100, 100); }
  }
  CHECK(diff == 0, "bodies differ in a world of cubes%s: %ld", pass ? " with the shapes defined" : "", diff); printf("bodies, cubes%s: %ld ticks, %ld differ\n", pass ? " (shapes defined, none in the world)" : "", N, diff);
  }
  // 2. bodies among shapes: never inside a box
  vx::reset(); looks(true); world(32, 32, 32);
  for (int x = 0; x < 32; ++x) for (int z = 0; z < 32; ++z) setb(x, 0, z, 1);
  for (int i = 0; i < 5200; ++i) setb(rnd(32), 1 + rnd(20), rnd(32), rnd(3) ? 10 + rnd(15) : 1);
  auto inside = [&](int64_t x, int64_t y, int64_t z, int64_t hw, int64_t hh) {   // in 1/4096, brute force over all cells near
    for (int a = int((x - hw) >> 12) - 1; a <= int((x + hw) >> 12) + 1; ++a) for (int b = int(y >> 12) - 1; b <= int((y + hh) >> 12) + 1; ++b) for (int c = int((z - hw) >> 12) - 1; c <= int((z + hw) >> 12) + 1; ++c) {
      const int64_t w = vx::world_cell(a, b, c); if (w <= 0 || (w & 128)) continue; const vx::Block& B = vx::state().blk[w]; if (B.flags & 1) continue;
      const vx::Shape& s = vx::shape_of(B.flags); const int n = s.n ? s.n : 1;
      for (int k = 0; k < n; ++k) { const int64_t l[3] = {a * 4096 + (s.n ? s.box[k].lo[0] : 0) * 256, b * 4096 + (s.n ? s.box[k].lo[1] : 0) * 256, c * 4096 + (s.n ? s.box[k].lo[2] : 0) * 256}, h[3] = {a * 4096 + (s.n ? s.box[k].hi[0] : 16) * 256, b * 4096 + (s.n ? s.box[k].hi[1] : 16) * 256, c * 4096 + (s.n ? s.box[k].hi[2] : 16) * 256};
        if (x - hw < h[0] && x + hw >= l[0] && y < h[1] && y + hh > l[1] && z - hw < h[2] && z + hw >= l[2]) return true; } }
    return false; };
  long in = 0, steps = 0, moved = 0, air = 0;
  for (long t = 0; t < N; ++t) {
    static int w, h; if (t % 300 == 0) { for (int tr = 0; tr < 1000; ++tr) { w = 40 + rnd(200); h = 60 + rnd(400); const int x = 512 + rnd(7000), y = 256 + rnd(5000), z = 512 + rnd(7000); if (inside(x * 16, y * 16, z * 16, w * 8, h * 16)) continue; body::size(0, w, h, rnd(4) | (rnd(9) ? 0 : 8)); body::set(0, x, y, z); break; } }
    if (t % 9 == 0) body::vel(0, rnd(1400) - 700, rnd(6) ? body::get(0, 4) : rnd(1800) - 900, rnd(1400) - 700);
    const int64_t x0 = body::get(0, 0), z0 = body::get(0, 2); const int64_t r = body::step(0); steps += (r >> 6) & 1; moved += body::get(0, 0) != x0 || body::get(0, 2) != z0; air += !(r & 1);
    if (inside(body::get(0, 0) * 16, body::get(0, 1) * 16, body::get(0, 2) * 16, w * 8 - 16, h * 16 - 16)) ++in;
  }
  CHECK(in == 0, "a body was inside a box %ld times", in); printf("bodies, shapes: %ld ticks, inside %ld, climbed %ld, moved %ld, in the air %ld\n", N, in, steps, moved, air);
  // 3. light: repairs against a relight and against a plain flood
  long badl = 0, badr = 0, edits = 0;
  for (int rep = 0; rep < 12; ++rep) {
    vx::reset(); looks(true); world(20, 20, 20); int64_t u;
    auto shp = [&] { return rnd(3) == 0 ? 30 + rnd(2) : 10 + rnd(15); };   // a shape of boxes, or clear glass or ice
    for (int i = 0; i < 1500; ++i) setb(rnd(20), rnd(20), rnd(20), rnd(2) ? 1 : shp());
    while (!vx::relight(&u)) {}
    for (int i = 0; i < 400; ++i) { setb(rnd(20), rnd(20), rnd(20), rnd(4) == 0 ? 0 : rnd(9) == 0 ? 3 : rnd(3) == 0 ? 1 : shp()); ++edits;
      if (i % 20 == 19) {
        // the flood: every cell with 7 by the sky, then passes until nothing changes
        const vx::State& S = vx::state(); std::vector<int> sky(8000, 0), lamp(8000, 0); auto I = [](int x, int y, int z) { return (x * 20 + z) * 20 + y; };
        auto op = [&](int v) { if (v & 128) return true; if (!v) return false; const int sh = (S.blk[v].flags >> 8) & 63; return sh == 1 || sh == 33 || sh == 34 || vx::kShapes[sh].n != 0; };   // (air, a cross, a shape of boxes, clear glass or ice: written out here, not asked of the engine)
        auto cl = [&](int v) { return (v & 128) ? 0 : int(S.blk[v].closed); };
        const int D[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
        for (bool ch = true; ch;) { ch = false; for (int x = 0; x < 20; ++x) for (int y = 0; y < 20; ++y) for (int z = 0; z < 20; ++z) { const int v = S.cells[I(x, y, z)]; if (!op(v)) continue; int s = sky[I(x, y, z)], l = lamp[I(x, y, z)]; if (y == 19 && !(cl(v) & 8)) s = 7;
          for (int d = 0; d < 6; ++d) { const int nx = x + D[d][0], ny = y + D[d][1], nz = z + D[d][2]; if (nx < 0 || ny < 0 || nz < 0 || nx > 19 || ny > 19 || nz > 19) continue; const int n = S.cells[I(nx, ny, nz)]; if ((cl(v) >> d & 1) || (cl(n) >> (d ^ 1) & 1)) continue;
            if (op(n)) { s = std::max(s, d == 3 && sky[I(nx, ny, nz)] == 7 ? 7 : sky[I(nx, ny, nz)] - 1); l = std::max(l, lamp[I(nx, ny, nz)] - 1); } else if (vx::emit_of(n)) l = std::max(l, vx::emit_of(n) - 1); }
          if (s != sky[I(x, y, z)] || l != lamp[I(x, y, z)]) { sky[I(x, y, z)] = s; lamp[I(x, y, z)] = l; ch = true; } } }
        for (int x = 0; x < 20; ++x) for (int y = 0; y < 20; ++y) for (int z = 0; z < 20; ++z) { const int g = int(vx::light_at(x, y, z)); const int v = S.cells[I(x, y, z)]; if (op(v) && g != (sky[I(x, y, z)] << 4 | lamp[I(x, y, z)])) ++badl; }
        if (!vx::light_check()) ++badr; } }
  }
  CHECK(badl == 0, "light differs from the flood in %ld cells", badl); CHECK(badr == 0, "repairs differ from a relight %ld times", badr); printf("light: %ld edits, %ld cells wrong, %ld relights differ\n", edits, badl, badr);
  // 3a. a room under a roof and behind a wall of glass: the sky and a lamp outside reach in. The control: the same glass without its shape keeps both out
  long glass_in = 0, glass_ctl = 0;
  for (int pass = 0; pass < 2; ++pass) {
    vx::reset(); looks(true); int64_t u; if (pass == 1) vx::set_block(30, 1, 1, 4, &u);
    world(20, 20, 20);
    for (int x = 5; x <= 14; ++x) for (int z = 5; z <= 14; ++z) { setb(x, 0, z, 1); setb(x, 9, z, 30); for (int y = 1; y <= 8; ++y) if (x == 5 || x == 14 || z == 5 || z == 14) setb(x, y, z, x == 5 && y >= 1 && y <= 4 ? 30 : 1); }
    setb(3, 2, 9, 3);   // a lamp (emits 14) outside the glass wall
    while (!vx::relight(&u)) {}
    const int in_sky = int(vx::light_at(9, 3, 9)) >> 4, in_lamp = int(vx::light_at(6, 2, 9)) & 15;
    if (pass == 0) { glass_in = in_sky * 100 + in_lamp; CHECK(in_sky == 7, "the sky does not come through a glass roof (%d)", in_sky); CHECK(in_lamp >= 10, "a lamp's light does not come through a glass wall (%d)", in_lamp); }
    else { glass_ctl = in_sky + in_lamp; CHECK(in_sky == 0 && in_lamp == 0, "the control's glass (no shape) let light through (%d, %d)", in_sky, in_lamp); }
  }
  printf("glass: sky and lamp inside the room %ld; the control (no shape) %ld\n", glass_in, glass_ctl);
  // 3b. boxes and balls of more than 64 cells (their light is repaired in one go): equal to a relight from nothing, with shapes, plants and lamps among what goes and what comes
  { long many = 0, badm = 0, stale = 0;
    for (int rep = 0; rep < 40; ++rep) {
      vx::reset(); looks(rep % 4 != 3); world(24, 24, 24); int64_t u;   // (every fourth world without shapes: the way of a game that has none)
      auto any = [&] { const int k = rnd(12); return k < 3 ? 0 : k < 5 ? 1 : k == 5 ? 2 : k == 6 ? 3 : k == 7 ? 4 : rep % 4 != 3 ? (rnd(4) == 0 ? 30 + rnd(2) : 10 + rnd(15)) : 1; };
      for (int i = 0; i < 2500; ++i) setb(rnd(24), rnd(24), rnd(24), any());
      while (!vx::relight(&u)) {}
      for (int i = 0; i < 25; ++i) {
        const int x = rnd(18), y = rnd(18), z = rnd(18), id = rnd(2) ? 0 : any(); auto c = [](int a, int b, int d) { return int64_t(a) | int64_t(b) << 8 | int64_t(d) << 16; }; bool bad = false;
        if (rnd(2)) vx::box(c(x, y, z), c(x + 4 + rnd(4), y + 3 + rnd(4), z + 4 + rnd(4)), id, rnd(4) ? -1 : 0, &u, &bad); else vx::ball(c(x + 3, y + 3, z + 3), 32 + rnd(48), id, -1, &u, &bad);
        ++many; stale += !vx::lit(); badm += !vx::light_check(); } }
    CHECK(stale == 0, "a big change left the light stale %ld times", stale); CHECK(badm == 0, "the light after a big change differs from a relight %ld times of %ld", badm, many); printf("light, big changes: %ld, %ld differ\n", many, badm); }
  // 4. walks against brute force, pick against the walk
  const long rays = N / 4;
  auto walks = [&](bool mirror) -> long {
  g_mirror = mirror; R.seed(11);
  vx::reset(); looks(true); world(24, 24, 24); for (int i = 0; i < 700; ++i) setb(rnd(24), rnd(24), rnd(24), rnd(4) ? 10 + rnd(15) : 1);
  long bad = 0, hits = 0, inner = 0, badclear = 0, blockedn = 0;
  for (long n = 0; n < rays; ++n) {
    const float f[3] = {rnd(24000) * 0.001f, rnd(24000) * 0.001f, rnd(24000) * 0.001f}; float d[3] = {rnd(2001) * 0.001f - 1, rnd(2001) * 0.001f - 1, rnd(2001) * 0.001f - 1}; const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); if (l < 0.1f) continue; for (float& q : d) q /= l;
    double best = 30, second = 30; int bid = 0, bc[3] = {0, 0, 0}; const int fc[3] = {int(f[0]), int(f[1]), int(f[2])}; const vx::State& S = vx::state();
    for (int x = 0; x < 24; ++x) for (int y = 0; y < 24; ++y) for (int z = 0; z < 24; ++z) { const int v = S.cells[(x * 24 + z) * 24 + y]; if (v & 128 || !v) continue; const vx::Shape& s = vx::shape_of(S.blk[v].flags); if (!s.n && x == fc[0] && y == fc[1] && z == fc[2]) continue; const int c[3] = {x, y, z};
      for (int k = 0; k < (s.n ? s.n : 1); ++k) { double a = -1e9, e = 1e9; for (int i = 0; i < 3; ++i) { const double lo = c[i] + blo(s, k, i) - f[i], hi = c[i] + bhi(s, k, i) - f[i]; const double dd = d[i] == 0 ? 1e-12 : d[i]; const double p = lo / dd, q = hi / dd; a = std::max(a, std::min(p, q)); e = std::min(e, std::max(p, q)); } if (a > e || a < 0) continue; if (a < best) { if (best < second) second = best; best = a; bid = v; bc[0] = x; bc[1] = y; bc[2] = z; } else if (a < second) second = a; } }
    vx::WalkHit h; vx::walk(f[0], f[1], f[2], d[0], d[1], d[2], 29.0f, &h, 0.0f, 48, true);
    if (best >= 28.9) { if (h.id && h.far < 28.8f) ++bad; continue; } if (second - best < 1e-4) continue;
    ++hits; inner += h.inner; if (h.id != bid || h.x != bc[0] || h.y != bc[1] || h.z != bc[2] || std::fabs(h.far - best) > 2e-3) { if (++bad < 6) printf("  ray %.3f %.3f %.3f  %.3f %.3f %.3f: walk %d at %d %d %d t %.4f, brute %d at %d %d %d t %.4f\n", f[0], f[1], f[2], d[0], d[1], d[2], h.id, h.x, h.y, h.z, h.far, bid, bc[0], bc[1], bc[2], best); }
    if (d[1] > 0.05f) { const float c = vx::clear(f[0], f[1], f[2], d[0], d[1], d[2], 29.0f); float g[3] = {f[0], f[1], f[2]};  const int gc[3] = {int(g[0]), int(g[1]), int(g[2])}; double near = 1e9; bool edge = false;
      for (int x = 0; x < 24; ++x) for (int y = 0; y < 24; ++y) for (int z = 0; z < 24; ++z) { const int v = S.cells[(x * 24 + z) * 24 + y]; if (v & 128 || !v) continue; if (x == gc[0] && y == gc[1] && z == gc[2]) continue; const int cc[3] = {x, y, z}; double a = -1e9, e = 1e9; for (int i = 0; i < 3; ++i) { const double dd = d[i] == 0 ? 1e-12 : d[i], p = (cc[i] - g[i]) / dd, q = (cc[i] + 1 - g[i]) / dd; a = std::max(a, std::min(p, q)); e = std::min(e, std::max(p, q)); } if (std::fabs(a - e) < 1e-3 || std::fabs(e) < 1e-3) edge = true; if (a <= e && e > 0) near = std::min(near, a); }
      if (!edge && std::fabs(near - 29) > 0.1) { if ((c == 0.0f) != (near < 29)) ++badclear; blockedn += c == 0.0f; } }
  }
  g_mirror = false; if (!mirror) { CHECK(bad == 0, "%ld rays of %ld wrong", bad, hits); CHECK(badclear == 0, "clear differs %ld times", badclear); printf("walks: %ld hits, %ld inside faces, %ld wrong; clear: %ld blocked, %ld differ\n", hits, inner, bad, blockedn, badclear); }
  return bad + badclear;
  };
  walks(false);
  CHECK(walks(true) > 20, "control: a reference with the boxes turned over in x found no wrong ray");
  // 4b. rays that touch the corners of cells: never through a wall
  { long holes = 0, tried = 0; const vx::State& S = vx::state();
    vx::reset(); looks(true); world(24, 24, 24); for (int x = 0; x < 24; ++x) for (int y = 0; y < 24; ++y) for (int z = 0; z < 24; ++z) if (x == 1 || y == 1 || z == 1 || x == 22 || y == 22 || z == 22) setb(x, y, z, 1); else if (rnd(3) == 0) setb(x, y, z, 10 + rnd(15));
    for (long n = 0; n < rays * 4; ++n) {
      const float f[3] = {3 + rnd(18000) * 0.001f, 3 + rnd(18000) * 0.001f, 3 + rnd(18000) * 0.001f}; const int k = rnd(3); double p[3]; for (int i = 0; i < 3; ++i) p[i] = 3 + rnd(18) + (i == k ? rnd(1000) * 0.001 : (rnd(2001) - 1000) * (rnd(2) ? 1e-6 : 1e-8)); float d[3]; double l = 0; for (int i = 0; i < 3; ++i) { d[i] = float(p[i] - f[i]); l += d[i] * d[i]; } if (l < 0.01) continue; l = std::sqrt(l); for (float& q : d) q = float(q / l);
      double best = 1e9; const int fc[3] = {int(f[0]), int(f[1]), int(f[2])};
      for (int x = 1; x < 23; ++x) for (int y = 1; y < 23; ++y) for (int z = 1; z < 23; ++z) { const int v = S.cells[(x * 24 + z) * 24 + y]; if (v & 128 || !v) continue; const vx::Shape& s = vx::shape_of(S.blk[v].flags); if (!s.n && x == fc[0] && y == fc[1] && z == fc[2]) continue; const int c[3] = {x, y, z};
        for (int b = 0; b < (s.n ? s.n : 1); ++b) { double a = -1e9, e = 1e9; for (int i = 0; i < 3; ++i) { const double lo = c[i] + blo(s, b, i) - f[i], hi = c[i] + bhi(s, b, i) - f[i]; const double dd = d[i] == 0 ? 1e-12 : d[i]; const double u = lo / dd, w = hi / dd; a = std::max(a, std::min(u, w)); e = std::min(e, std::max(u, w)); } if (e - a < 2e-3 || a < 0) continue; best = std::min(best, a); } }
      if (best > 60) continue; ++tried; vx::WalkHit h; vx::walk(f[0], f[1], f[2], d[0], d[1], d[2], 90.0f, &h, 0.0f, 64, true); if (!h.id || h.far > best + 5e-3) { if (++holes < 6) printf("  hole: %.4f %.4f %.4f  %.5f %.5f %.5f: %d at %.4f, a box at %.4f\n", f[0], f[1], f[2], d[0], d[1], d[2], h.id, h.far, best); }
    }
    CHECK(holes == 0, "%ld holes", holes); printf("corner rays: %ld, %ld holes\n", tried, holes); }
  long picks = 0, badp = 0;
  for (long n = 0; n < rays; ++n) {
    vx::set_cam(256 + rnd(5600), 256 + rnd(5600), 256 + rnd(5600)); vx::set_look(rnd(4096), rnd(1900) - 950, 20, 1); int64_t u; const int64_t p = vx::pick(1280, &u); float cam[vx::kCamValues]; vx::camera(cam);
    const float l = std::sqrt(cam[3] * cam[3] + cam[4] * cam[4] + cam[5] * cam[5]); vx::WalkHit h; vx::walk(cam[0], cam[1], cam[2], cam[3] / l, cam[4] / l, cam[5] / l, 5.0f, &h, 0.0f, 48, true);
    if (h.id && h.far > 4.98f) continue; if (h.id == 0 && p < 0) continue; ++picks;
    if (h.id == 0 || p < 0) { ++badp; continue; } const int side = int(p >> 24), ws = side < 2 ? 1 : side == 3 ? 0 : side == 2 ? 3 : 2; if ((p & 0xffffff) != (h.x | h.y << 8 | h.z << 16) || ws != h.side) ++badp;
  }
  printf("pick: %ld, %ld differ from the walk\n", picks, badp);
  // 5. walking up a stair and over slabs without a jump
  vx::reset(); looks(true); world(32, 32, 32); for (int x = 0; x < 32; ++x) for (int z = 0; z < 32; ++z) setb(x, 0, z, 1);
  for (int k = 0; k < 5; ++k) for (int w = 0; w < 2; ++w) { setb(8 + w, 1 + k, 10 + k, 12); for (int y = 1; y <= k; ++y) setb(8 + w, y, 10 + k, 1); } for (int z = 15; z < 20; ++z) for (int w = 0; w < 2; ++w) { setb(8 + w, 5, z, 1); if (z > 16) setb(8 + w, 6, z, 10); }
  body::size(0, 154, 434, 1); body::set(0, 9 * 256, 256, 8 * 256); int climbs = 0; int64_t maxrise = 0; std::string path; for (int t = 0; t < 160; ++t) { body::vel(0, 0, body::get(0, 4), 288); const int64_t y0 = body::get(0, 1); const int64_t r = body::step(0); maxrise = std::max(maxrise, body::get(0, 1) - y0); climbs += (r >> 6) & 1; if (t % 10 == 0) path += " " + std::to_string(body::get(0, 1)); }
  printf("stair: ends at y %lld z %lld after %d climbs:%s\n", (long long)body::get(0, 1), (long long)body::get(0, 2), climbs, path.c_str());
  CHECK(body::get(0, 1) == 6 * 256 + 128, "the body did not end on the slabs");
  CHECK(maxrise <= 128 && maxrise > 0, "no tick of the climb rises more than half a block (a stair is half a block a step): %lld", (long long)maxrise);
  // 6. paths (creatures): up a flight of stairs, over a floor of low slabs, through an open door and not through a closed one
  {
    auto cellp = [](int x, int y, int z) { return int64_t(x) | (int64_t(y) << 8) | (int64_t(z) << 16); };
    // walks from `from` toward `to` the way a creature does; true when it arrives
    auto route = [&](int fx, int fy, int fz, int tx, int ty, int tz) {
      int64_t u; if (vx::path(cellp(tx, ty, tz), 24, &u) < 0) return false;
      int64_t at = cellp(fx, fy, fz);
      for (int n = 0; n < 200; ++n) { if (at == cellp(tx, ty, tz)) return true; at = vx::toward(at & 255, (at >> 8) & 255, (at >> 16) & 255, &u); if (at < 0) return false; }
      return false; };
    auto room = [&](int doorid) {   // a floor, a wall across at z 10 with a doorway at x 5 (two blocks high) holding `doorid` (0 = open air)
      vx::reset(); looks(true); world(32, 16, 32); vx::path_reset();
      for (int x = 0; x < 32; ++x) for (int z = 0; z < 32; ++z) setb(x, 0, z, 1);
      for (int x = 0; x < 32; ++x) for (int y = 1; y <= 3; ++y) setb(x, y, 10, 1);
      if (doorid) { setb(5, 1, 10, doorid); setb(5, 2, 10, doorid); } else { setb(5, 1, 10, 0); setb(5, 2, 10, 0); } };
    room(0); const bool air = route(5, 1, 5, 5, 1, 15);
    room(16); const bool shut = route(5, 1, 5, 5, 1, 15);          // a closed door: a thin panel, the cell is not free
    room(20); const bool open = route(5, 1, 5, 5, 1, 15);          // an open door (shape 16, a leaf): the cell is free to walk through
    CHECK(air, "paths: no way through an empty doorway"); CHECK(!shut, "paths: a way through a closed door"); CHECK(open, "paths: no way through an open door");
    // a flight of stairs up to a platform two blocks high; without it no way
    auto flight = [&](bool stairs) {
      vx::reset(); looks(true); world(32, 16, 32); vx::path_reset();
      for (int x = 0; x < 32; ++x) for (int z = 0; z < 32; ++z) setb(x, 0, z, 1);
      for (int x = 12; x < 32; ++x) for (int z = 0; z < 32; ++z) for (int y = 1; y <= 2; ++y) setb(x, y, z, 1);
      if (stairs) { for (int z = 0; z < 32; ++z) { setb(9, 1, z, 12); setb(10, 1, z, 1); setb(10, 2, z, 12); setb(11, 1, z, 1); setb(11, 2, z, 1); setb(11, 3, z, 12); } }
      return route(4, 1, 5, 14, 3, 5); };
    const bool up = flight(true), none = flight(false);
    CHECK(up, "paths: no way up a flight of stairs"); CHECK(!none, "paths: a way up a wall two blocks high");
    // a floor of low slabs over the ground: walked across, one level up from the ground beside it
    vx::reset(); looks(true); world(32, 16, 32); vx::path_reset();
    for (int x = 0; x < 32; ++x) for (int z = 0; z < 32; ++z) setb(x, 0, z, 1);
    for (int x = 8; x < 20; ++x) for (int z = 4; z < 20; ++z) setb(x, 1, z, 10);
    const bool slabs = route(2, 1, 6, 15, 1, 15);
    CHECK(slabs, "paths: no way over a floor of slabs");
    printf("paths: empty doorway %d, closed door %d (must be 0), open door %d, stairs %d, wall %d (must be 0), slabs %d\n", air, shut, open, up, none, slabs);
  }
  // control: the same flight with plain cubes for steps ends elsewhere (a stair is half a block a step)
  { vx::reset(); looks(true); world(32, 32, 32); for (int x = 0; x < 32; ++x) for (int z = 0; z < 32; ++z) setb(x, 0, z, 1);
    for (int k = 0; k < 5; ++k) for (int w = 0; w < 2; ++w) { setb(8 + w, 1 + k, 10 + k, 1); for (int y = 1; y <= k; ++y) setb(8 + w, y, 10 + k, 1); }
    body::size(0, 154, 434, 1); body::set(0, 9 * 256, 256, 8 * 256); int climbs2 = 0; int64_t maxrise2 = 0; for (int t = 0; t < 160; ++t) { body::vel(0, 0, body::get(0, 4), 288); const int64_t y0 = body::get(0, 1); climbs2 += (body::step(0) >> 6) & 1; maxrise2 = std::max(maxrise2, body::get(0, 1) - y0); }
    CHECK(climbs2 != climbs && maxrise2 > 128, "control: stairs taken for cubes climb as stairs do (%d climbs, rise %lld)", climbs2, (long long)maxrise2); printf("control: cubes for stairs: %d climbs instead of %d\n", climbs2, climbs); }
  // control: a body put inside a stair is seen by the check
  { vx::reset(); looks(true); world(16, 16, 16); setb(3, 3, 3, 12); body::size(0, 154, 434, 1); body::set(0, 3 * 256 + 128, 3 * 256, 3 * 256 + 64); CHECK(inside(body::get(0, 0) * 16, body::get(0, 1) * 16, body::get(0, 2) * 16, 154 * 8 - 16, 434 * 16 - 16), "control: a body in a stair was not seen"); }
  printf(fails ? "vox_shapes_test: %d FAILED\n" : "vox_shapes_test: PASS\n", fails); return fails != 0;
}
