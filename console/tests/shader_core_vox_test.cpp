// shader_core_vox_test: the block world as a shader sees it, in the core and without GL (docs/planning/plan_GPU_SHADERS.md 7.3).
//   - the walk by heights against the old cell by cell walk on random worlds and rays (whole-number starts, rays along an axis, water, cut-outs,
//     caves), a stranger's numbers (NaN, infinity, huge, tiny), vox_clear against walk(...).id == 0, vox_light against light() and the cart's
//     gl_corner; controls: one wrong map byte, a map one too low
//   - the map of heights after every kind of change equals one made from nothing, and what the planner sends to three copies makes the
//     same map and the same cells in each (a copy is "ready" only then); controls: one writer that does not stamp, one wrong byte
// Prints "shader_core_vox_test: PASS" on success.
#include <set>
#include <chrono>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "console_vox.hpp"
#include "console_vox_gpu.hpp"
#include "ember_console.hpp"

namespace vox = ember::console::vox;

namespace {
int g_checks = 0, g_fails = 0;
void ok(bool c, const std::string& what) {
  ++g_checks;
  if (!c) { ++g_fails; std::fprintf(stderr, "FAIL %s\n", what.c_str()); }
}

uint64_t g_rng = 0x9E3779B97F4A7C15ull;
uint32_t rnd() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return uint32_t(g_rng >> 16); }
int rnd(int n) { return int(rnd() % uint32_t(n)); }

bool is_free(int raw) { return raw == 0 || (raw & 0x80) != 0; }

// the map of the contract made from nothing, from the cells as the shader reads them (vox::cell_raw)
std::vector<uint8_t> reference_map() {
  std::vector<uint8_t> m(size_t(vox::kMapW) * vox::kMapH * 4, 0);
  for (size_t i = 0; i < size_t(vox::kMapW) * vox::kMapH; ++i) m[i * 4 + 2] = 255;
  const vox::State& S = vox::state();
  if (!S.cells) return m;
  for (int x = 0; x < S.sx; ++x)
    for (int z = 0; z < S.sz; ++z) {
      int h = 0;
      for (int y = S.sy - 1; y >= 0; --y)
        if (!is_free(vox::cell_raw(x, y, z))) { h = y + 1; break; }
      int bestlen = 0, g = h, k = 255, y = 0;
      while (y < h) {
        if (!is_free(vox::cell_raw(x, y, z))) { ++y; continue; }
        int e = y;
        while (e < h && is_free(vox::cell_raw(x, e, z))) ++e;
        if (e - y > bestlen) { bestlen = e - y; g = y; k = e; }
        y = e;
      }
      uint8_t* t = &m[(size_t(x) * vox::kMapW + z) * 4];
      t[0] = uint8_t(h); t[1] = uint8_t(g); t[2] = uint8_t(k);
      for (int q = 0; q < h; ++q) { const int v = vox::cell_raw(x, q, z); if (!is_free(v) && (vox::block_flags(v) & 1) == 0) t[3] = uint8_t(q + 1); }   // the highest block that is not a liquid
    }
  for (int gx = 0; gx < 64; ++gx)
    for (int gz = 0; gz < 64; ++gz) {
      int r = 0, g = 0, k = 255, d = 0;
      for (int dx = 0; dx < 4; ++dx)
        for (int dz = 0; dz < 4; ++dz) {
          const uint8_t* t = &m[(size_t(gx * 4 + dx) * vox::kMapW + gz * 4 + dz) * 4];
          r = std::max<int>(r, t[0]); g = std::max<int>(g, t[1]); k = std::min<int>(k, t[2]); d = std::max<int>(d, t[3]);
        }
      uint8_t* t = &m[(size_t(256 + gx) * vox::kMapW + gz) * 4];
      t[0] = uint8_t(r); t[1] = uint8_t(g); t[2] = uint8_t(k); t[3] = uint8_t(d);
    }
  return m;
}

bool map_is_live() {
  const std::vector<uint8_t> ref = reference_map();
  const uint8_t* live = ec_vox_heights();
  return std::memcmp(ref.data(), live, ref.size()) == 0;
}

// A host's three copies, carried out from the planner's ops exactly as a GPU host does.
struct Copies {
  std::vector<uint8_t> cells[3], map[3];
  bool made[3] = {false, false, false};
  int calls = 0, bytes = 0, map_calls = 0, map_bytes = 0;
  void run(int budget) {
    const int n = ec_vox_plan(budget);
    const uint8_t* cp = ec_vox_cells();
    const uint8_t* hp = ec_vox_heights();
    const int rows = ec_vox_info(5);
    for (int i = 0; i < n; ++i) {
      const int kind = ec_vox_op(i, 0), c = ec_vox_op(i, 1), r = ec_vox_op(i, 2), len = ec_vox_op(i, 3);
      ++calls;
      if (kind == 0) { cells[c].assign(size_t(len) * 2048, 0); map[c].assign(size_t(vox::kMapW) * vox::kMapH * 4, 0); made[c] = true; }
      else if (kind == 1) { ok(made[c] && r + len <= rows, "cell upload inside a made copy"); std::memcpy(&cells[c][size_t(r) * 2048], cp + size_t(r) * 2048, size_t(len) * 2048); bytes += len * 2048; }
      else if (kind == 2) { ok(made[c] && r + len <= vox::kMapH, "map upload inside a made copy"); std::memcpy(&map[c][size_t(r) * 1024], hp + size_t(r) * 1024, size_t(len) * 1024); bytes += len * 1024; ++map_calls; map_bytes += len * 1024; }
      else ok(false, "an op of a kind that does not exist");
    }
  }
  // the copy to draw from is complete: its cells and its map are the core's
  bool complete(int c) const {
    if (c < 0 || !made[c]) return false;
    const int rows = ec_vox_info(5);
    if (std::memcmp(cells[c].data(), ec_vox_cells(), size_t(rows) * 2048) != 0) return false;
    const int gnx = (ec_vox_info(1) + 3) / 4;   // only the rows a walk can read are owed: the columns' rows up to whole groups, and the group rows
    for (int r = 0; r < vox::kMapH; ++r) {
      if (!(r < gnx * 4 || (r >= 256 && r < 256 + gnx))) continue;
      if (std::memcmp(&map[c][size_t(r) * 1024], ec_vox_heights() + size_t(r) * 1024, 1024) != 0) return false;
    }
    return true;
  }
};

void settle(Copies& cp, const std::string& what) {   // plan until the planner says a copy is ready
  cp.run(65536);
  for (int i = 0; i < 4000 && !ec_vox_info(8); ++i) cp.run(65536);
  ok(ec_vox_info(8) == 1, "the planner settles: " + what);
  ok(cp.complete(ec_vox_info(7)), "a copy reported ready equals the core cells and map: " + what);
}

// ---- the old cell by cell walk, kept here as the reference (it was console_vox_gpu.cpp's walk) ----
struct RefHit { int id = 0, x = 0, y = 0, z = 0, side = 0; float far = 0, u = 0, v = 0; };
int ref_tex_of(int id, int side) {
  const vox::State& S = vox::state();
  if (id < 1 || id >= vox::kBlocks) return 255;
  const vox::Block& B = S.blk[id];
  const int ti = side == 0 ? B.top : B.side;
  return (B.set && ti != vox::kNoTex && ti < vox::kTextures && S.texset[ti]) ? ti : 255;
}
inline float fract_f(float v) { return v - std::floor(v); }
bool g_ref_tie = false;   // the last ref_walk passed two planes at (nearly) the same t: it and the new walk may choose either neighbour
int g_ref_prio = -1;   // -1: the old order (z, y, x); 0..5: another order among planes reached at the same time, to tell a graze from a squeeze
void ref_walk(float fx, float fy, float fz, float dx, float dy, float dz, float reach, RefHit* h) {
  g_ref_tie = false;
  *h = RefHit();
  h->far = reach;
  const vox::State& S = vox::state();
  int x = int(std::floor(fx)), y = int(std::floor(fy)), z = int(std::floor(fz));
  const float ix = 1.0f / std::max(std::fabs(dx), 0.000001f), iy = 1.0f / std::max(std::fabs(dy), 0.000001f), iz = 1.0f / std::max(std::fabs(dz), 0.000001f);
  float tx = (dx >= 0.0f ? 1.0f - fract_f(fx) : fract_f(fx)) * ix;
  float ty = (dy >= 0.0f ? 1.0f - fract_f(fy) : fract_f(fy)) * iy;
  float tz = (dz >= 0.0f ? 1.0f - fract_f(fz) : fract_f(fz)) * iz;
  const int sxm = S.sx, szm = S.sz, top = S.sy;
  const bool wet = (vox::block_flags(vox::cell_id(x, y, z)) & vox::kFlagLiquid) != 0;
  float far = 0.0f;
  int side = 0, id = 0;
  for (int i = 0; i < 400; ++i) {
    if (std::fabs(tx - ty) < 2e-4f || std::fabs(tx - tz) < 2e-4f || std::fabs(ty - tz) < 2e-4f) g_ref_tie = true;
    int axis;
    if (g_ref_prio < 0) axis = (tx < ty && tx < tz) ? 0 : (ty < tz ? 1 : 2);
    else {   // the axes reached first, among them the one the order puts first
      static const int order[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
      const float t3[3] = {tx, ty, tz}, m = std::min(tx, std::min(ty, tz));
      axis = 2;
      for (int k = 0; k < 3; ++k) if (t3[order[g_ref_prio][k]] <= m) { axis = order[g_ref_prio][k]; break; }
    }
    if (axis == 0) { far = tx; tx += ix; x += dx >= 0.0f ? 1 : -1; side = 1; }
    else if (axis == 1) { far = ty; ty += iy; y += dy >= 0.0f ? 1 : -1; side = dy >= 0.0f ? 3 : 0; }
    else { far = tz; tz += iz; z += dz >= 0.0f ? 1 : -1; side = 2; }
    if (far > reach) break;
    if ((dx >= 0.0f ? x >= sxm : x < 0) || (dz >= 0.0f ? z >= szm : z < 0) || (dy >= 0.0f ? y >= top : y < 0)) break;
    id = vox::cell_id(x, y, z);
    if (id == 0) continue;
    const int kind = vox::block_flags(id);
    if (wet && (kind & vox::kFlagLiquid)) { id = 0; continue; }
    const float hx = fx + dx * far - float(x), hy = fy + dy * far - float(y), hz = fz + dz * far - float(z);
    const float u = std::min(std::max(side == 1 ? hz : hx, 0.0f), 0.999f);
    const float v = std::min(std::max((side == 1 || side == 2) ? 0.999f - hy : hz, 0.0f), 0.999f);
    if ((kind & vox::kFlagHoles) && far < 9.0f * std::fabs(side == 1 ? dx : (side == 2 ? dz : dy))) {   // the near rule of the new walk (a unit direction); the old one scaled by |d|^2
      const int ti = ref_tex_of(id, side);
      if (ti < vox::kTextures) {
        const int uu = std::min(std::max(int(u * 8.0f), 0), 7), vv = std::min(std::max(int(v * 8.0f), 0), 7);
        if (S.tex[ti][vv * 8 + uu] == 255) { id = 0; continue; }
      }
    }
    h->id = id; h->x = x; h->y = y; h->z = z; h->side = side; h->far = far; h->u = u; h->v = v;
    return;
  }
}

int64_t U;
bool B;
void block_setup() {   // 1..4 plain, 5 and 6 cut-outs (a texture with holes), 7 reeds-like cut-out, 9 water, 10 a lamp
  int64_t u;
  uint8_t full[64], holes[64];
  for (int i = 0; i < 64; ++i) { full[i] = uint8_t(1 + i % 7); holes[i] = ((i * 7 + i / 8) % 3 == 0) ? 255 : uint8_t(2 + i % 5); }
  vox::set_texture(0, full);
  vox::set_texture(1, holes);
  for (int id = 1; id < 12; ++id) {
    const bool cut = id == 5 || id == 6 || id == 7;
    vox::set_block(id, cut ? 1 : 0, cut ? 1 : 0, id == 9 ? vox::kFlagLiquid : (id == 10 ? vox::kFlagGlow | (8 << vox::kFlagEmitShift) : (cut ? vox::kFlagHoles : 0)), &u);
  }
}
void mutate(int n) {
  const vox::State& S = vox::state();
  for (int i = 0; i < n; ++i) {
    const int kind = rnd(10);
    const int x = rnd(S.sx), y = rnd(S.sy), z = rnd(S.sz), id = rnd(4) == 0 ? 0 : 1 + rnd(11);
    if (kind < 6) vox::set(x, y, z, id, &U, &B);
    else if (kind < 8) vox::box(x | (y << 8) | (z << 16), std::min(S.sx - 1, x + rnd(6)) | (std::min(S.sy - 1, y + rnd(6)) << 8) | (std::min(S.sz - 1, z + rnd(6)) << 16), id, rnd(3) == 0 ? -1 : 0, &U, &B);
    else vox::ball(x | (y << 8) | (z << 16), 4 + rnd(24), id, rnd(2) ? -1 : 0, &U, &B);
  }
}

// ---- worlds and rays ----
void relight_all() { int64_t u; while (!vox::relight(&u)) {} }

// An island-like world: a slab, hills, caves under them, water in the low places, trees with cut-out leaves, arches, lamps.
void gen_world(int sx, int sy, int sz, int variant) {
  ok(vox::new_world(sx, sy, sz, &U) > 0, "a test world");
  block_setup();
  const int sea = sy / 4 + 2;
  vox::box(0, (sx - 1) | ((sea - 3) << 8) | ((sz - 1) << 16), 2, -1, &U, &B);
  const int hills = 6 + sx * sz / 1500;
  for (int i = 0; i < hills; ++i) vox::ball(rnd(sx) | ((sea - 2 + rnd(sy / 4)) << 8) | (rnd(sz) << 16), 20 + rnd(44), 1 + rnd(4), -1, &U, &B);
  if (variant & 1) for (int i = 0; i < hills / 2; ++i) vox::ball(rnd(sx) | ((2 + rnd(sy / 3)) << 8) | (rnd(sz) << 16), 8 + rnd(30), 0, -1, &U, &B);   // caves
  vox::box(0, (sx - 1) | ((sea - 1) << 8) | ((sz - 1) << 16), 9, 0, &U, &B);   // water in the air below the sea level
  for (int i = 0; i < hills; ++i) {   // trees: a trunk and cut-out leaves
    const int x = 2 + rnd(std::max(1, sx - 4)), z = 2 + rnd(std::max(1, sz - 4)), y = sea + rnd(sy / 5), h = 3 + rnd(5);
    vox::box(x | (y << 8) | (z << 16), x | (std::min(sy - 1, y + h) << 8) | (z << 16), 3, -1, &U, &B);
    vox::ball(x | (std::min(sy - 1, y + h) << 8) | (z << 16), 12 + rnd(12), 5 + rnd(3), 0, &U, &B);
  }
  if (variant & 2) for (int i = 0; i < hills; ++i) {   // arches and floating slabs
    const int x = rnd(std::max(1, sx - 8)), z = rnd(std::max(1, sz - 8)), y = 3 + rnd(std::max(1, sy - 8));
    vox::box(x | (y << 8) | (z << 16), std::min(sx - 1, x + 2 + rnd(6)) | (std::min(sy - 1, y + rnd(2)) << 8) | (std::min(sz - 1, z + 2 + rnd(6)) << 16), 4, -1, &U, &B);
  }
  if (variant & 4) for (int i = 0; i < hills; ++i) {   // shafts down to the world's floor: columns without a block
    const int x = rnd(sx), z = rnd(sz);
    vox::box(x | (0 << 8) | (z << 16), std::min(sx - 1, x + rnd(3)) | ((sy - 1) << 8) | (std::min(sz - 1, z + rnd(3)) << 16), 0, -1, &U, &B);
  }
  for (int i = 0; i < 6; ++i) vox::set(rnd(sx), 1 + rnd(sy - 1), rnd(sz), 10, &U, &B);   // lamps
  relight_all();
}

struct Ray { float f[3], d[3], reach; };
float rf(float lo, float hi) { return lo + (hi - lo) * (float(rnd(1 << 20)) / float(1 << 20)); }
Ray make_ray(int sx, int sy, int sz, bool inside_only) {
  Ray r;
  const int kind = rnd(10);
  r.f[0] = rf(0.0f, float(sx)); r.f[1] = rf(-1.5f, float(sy) + 2.0f); r.f[2] = rf(0.0f, float(sz));
  if (kind == 0) { r.f[0] = std::floor(r.f[0]); r.f[1] = std::floor(r.f[1]); r.f[2] = std::floor(r.f[2]); }   // whole numbers
  if (kind == 1) { r.f[0] = std::floor(r.f[0]) + 0.5f; r.f[1] = std::floor(r.f[1]) + 0.5f; r.f[2] = std::floor(r.f[2]) + 0.5f; }
  if (!inside_only && kind == 2) { r.f[0] = rf(-6.0f, float(sx) + 6.0f); r.f[2] = rf(-6.0f, float(sz) + 6.0f); }   // maybe beside the world
  float x = rf(-1.0f, 1.0f), y = rf(-1.0f, 1.0f), z = rf(-1.0f, 1.0f);
  const int dk = rnd(12);
  if (dk == 0) { y = z = 0.0f; x = rnd(2) ? 1.0f : -1.0f; }          // along an axis
  else if (dk == 1) { x = z = 0.0f; y = rnd(2) ? 1.0f : -1.0f; }
  else if (dk == 2) { x = y = 0.0f; z = rnd(2) ? 1.0f : -1.0f; }
  else if (dk == 3) { x = std::floor(x * 2.0f) / 2.0f; z = std::floor(z * 2.0f) / 2.0f; y = std::floor(y * 2.0f) / 2.0f; }   // along edges and diagonals
  else if (dk == 4) { x = 1.0f; y = 1.0f; z = 1.0f; if (rnd(2)) x = -x; if (rnd(2)) y = -y; if (rnd(2)) z = -z; }
  else if (dk == 5) { y = std::fabs(y) * 0.2f + 0.7f; }             // steep and climbing, like a sun ray
  float l = std::sqrt(x * x + y * y + z * z);
  if (l < 1e-3f) { x = 0.3f; y = 0.8f; z = 0.5f; l = std::sqrt(x * x + y * y + z * z); }
  if (dk != 3 && dk != 4 && rnd(8) != 0) { x /= l; y /= l; z /= l; }   // most are unit, some are not
  r.d[0] = x; r.d[1] = y; r.d[2] = z;
  r.reach = rnd(6) == 0 ? rf(1.0f, 8.0f) : rf(16.0f, 56.0f);
  return r;
}

struct Counts { long rays = 0, diff = 0, ties = 0, outside = 0, outside_hit = 0, hits = 0, clear_diff = 0, clear_rays = 0, tie_lost = 0, squeeze = 0, squeeze_vertex = 0; long long turns_max = 0; };
// the new walk against the old one on n rays in the current world
void walk_vs_ref(int n, Counts& c, const char* tag, bool show = true) {
  const vox::State& S = vox::state();
  for (int i = 0; i < n; ++i) {
    const Ray r = make_ray(S.sx, S.sy, S.sz, false);
    vox::WalkHit h;
    const int64_t t0 = vox::walk_turns();
    vox::walk(r.f[0], r.f[1], r.f[2], r.d[0], r.d[1], r.d[2], r.reach, &h);
    c.turns_max = std::max<long long>(c.turns_max, vox::walk_turns() - t0);
    ++c.rays;
    const int cx = int(std::floor(r.f[0])), cz = int(std::floor(r.f[2]));
    if (cx < 0 || cz < 0 || cx >= S.sx || cz >= S.sz || r.f[1] < 0.0f) { ++c.outside; if (h.id != 0) ++c.outside_hit; continue; }   // beside the columns or under the floor: finds nothing, by design
    RefHit o;
    ref_walk(r.f[0], r.f[1], r.f[2], r.d[0], r.d[1], r.d[2], r.reach, &o);
    if (o.id) ++c.hits;
    const bool same = o.id == h.id && (o.id == 0 || (o.x == h.x && o.y == h.y && o.z == h.z && o.side == h.side && std::fabs(o.far - h.far) < 2e-3f));
    if (!same && g_ref_tie) {   // a run through an edge: either neighbour is right, or a graze of one corner
      ++c.ties;
      if (o.id != 0 && h.id == 0) {
        ++c.tie_lost;
        bool all = true;   // a squeeze: whichever plane the ray crosses first, it runs into a block; then 'nothing' is a hole
        for (int pr = 0; pr < 6 && all; ++pr) { g_ref_prio = pr; RefHit q; ref_walk(r.f[0], r.f[1], r.f[2], r.d[0], r.d[1], r.d[2], r.reach, &q); if (!q.id) all = false; }
        g_ref_prio = -1;
        const bool whole = r.f[0] == std::floor(r.f[0]) && r.f[1] == std::floor(r.f[1]) && r.f[2] == std::floor(r.f[2]);   // a start on a lattice vertex
        if (all && whole) ++c.squeeze_vertex;
        if (all && !whole) { ++c.squeeze; if (show && c.squeeze <= 3) std::fprintf(stderr, "%s: SQUEEZE ray (%.9g %.9g %.9g) dir (%.9g %.9g %.9g) reach %g: every order hits, the walk finds nothing\n", tag, r.f[0], r.f[1], r.f[2], r.d[0], r.d[1], r.d[2], r.reach); }
      }   // the new walk found nothing: right when the ray only grazes a convex corner; room_tests demands a hit where the ray squeezes between two blocks
    }
    else if (!same) {
      ++c.diff;
      if (show && c.diff <= 3)
        std::fprintf(stderr, "%s: ray (%g %g %g) dir (%g %g %g) reach %g: old id %d at %d %d %d side %d far %g, new id %d at %d %d %d side %d far %g\n", tag, r.f[0], r.f[1], r.f[2], r.d[0], r.d[1], r.d[2],
                     r.reach, o.id, o.x, o.y, o.z, o.side, o.far, h.id, h.x, h.y, h.z, h.side, h.far);
    }
    if (r.d[1] > 0.0f && !(r.f[1] < 0.0f)) {   // vox_clear is walk(...).id == 0 for a climbing ray
      ++c.clear_rays;
      const float cl = vox::clear(r.f[0], r.f[1], r.f[2], r.d[0], r.d[1], r.d[2], r.reach);
      if ((cl == 1.0f) != (h.id == 0)) ++c.clear_diff;
    }
  }
}

// Cairnlight's own island: the cart is loaded and run until its world is made and lit
bool load_island(const std::string& repo) {
  std::string path = repo + "/console/carts/cairnlight.ember", src;
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) { std::fprintf(stderr, "cannot read %s\n", path.c_str()); return false; }
  char buf[65536]; size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) src.append(buf, n);
  std::fclose(f);
  // the island (world 1), whatever world a first start shows
  const std::string gw = "global g_world: i64 = ";
  const size_t at = src.find(gw);
  if (at == std::string::npos) { std::fprintf(stderr, "cairnlight has no g_world\n"); return false; }
  src[at + gw.size()] = '1';
  ec_set_backend(1);
  char* sb = ec_src_buffer(int(src.size()));
  std::memcpy(sb, src.data(), src.size());
  if (ec_load(int(src.size()), 1) < 0) { std::fprintf(stderr, "cairnlight does not load: %.*s\n", ec_diag_len(), ec_diag_ptr()); return false; }
  for (int t = 0; t < 3000; ++t) {
    ec_tick(0);
    if (vox::state().cells && vox::lit() && t > 60) return true;
  }
  std::fprintf(stderr, "cairnlight made no lit world in 3000 ticks\n");
  return false;
}

// the cell in front of the face a hit says it found (the ray's side of it): a face whose front cell is solid is buried, and the light read there is dark
bool buried_face(const vox::WalkHit& h, float dx, float dy, float dz) {
  int x = h.x, y = h.y, z = h.z;
  if (h.side == 0) ++y; else if (h.side == 3) --y; else if (h.side == 1) x += dx >= 0.0f ? -1 : 1; else z += dz >= 0.0f ? -1 : 1;
  const int id = vox::cell_id(x, y, z);
  return id != 0 && !(vox::block_flags(id) & vox::kFlagLiquid);
}

// ---- sealed rooms: no ray from inside may leave, also one through the edge where a wall meets a roof (ties between the planes) ----
// A hollow box of stone whose roof covers the room only (kind 0: the wall tops lie one under the roof's edge, so wall and roof meet at an edge and nowhere else),
// or the walls and the roof as one shell (kind 1), or a corridor with a step (kind 2). Rays start at half blocks and whole numbers and run along axes,
// diagonals and halves (exact ties) and in random directions; each one must hit the shell.
void room_tests() {
  long rays = 0, leaks = 0, shown = 0, buried_r = 0;
  const float dirs[][3] = {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {1, 1, 1}, {1, 1, -1}, {-1, 1, 1}, {-1, 1, -1}, {1, -1, 1}, {-1, -1, -1}, {1, 1, 0}, {0, 1, 1}, {-1, 1, 0}, {0, 1, -1},
                           {1, 0, 1}, {-1, 0, -1}, {0.5f, 1, 1}, {1, 0.5f, 1}, {1, 1, 0.5f}, {-0.5f, 1, -1}, {2, 1, 1}, {1, 2, 1}, {1, 1, 2}, {-1, 0.5f, 2}, {0, 0.5f, 1}, {0.25f, 0.25f, 1}};
  const int nd = int(sizeof dirs / sizeof dirs[0]);
  for (int kind = 0; kind < 3; ++kind)
    for (int rep = 0; rep < 100; ++rep) {
      const int sx = 40 + rnd(40), sy = 36, sz = 40 + rnd(40);
      ok(vox::new_world(sx, sy, sz, &U) > 0, "a room world");
      block_setup();
      const int wx = 2 + rnd(6), wz = 2 + rnd(9), wh = 2 + rnd(4);   // the room's inside
      const int x0 = 4 + rnd(sx - wx - 10), z0 = 4 + rnd(sz - wz - 10), y0 = 6 + rnd(6);   // the first air cell
      const int x1 = x0 + wx - 1, z1 = z0 + wz - 1, y1 = y0 + wh - 1;
      auto B3 = [](int x, int y, int z) { return int64_t(x) | (int64_t(y) << 8) | (int64_t(z) << 16); };
      vox::box(B3(0, 0, 0), B3(sx - 1, y0 - 1, sz - 1), 2, -1, &U, &B);   // the ground
      if (kind == 1) vox::box(B3(x0 - 1, y0, z0 - 1), B3(x1 + 1, y1 + 1, z1 + 1), 1, -1, &U, &B);   // a shell with the inside carved
      else {
        vox::box(B3(x0 - 1, y0, z0 - 1), B3(x1 + 1, y1, z1 + 1), 1, -1, &U, &B);                      // the walls' block (carved below)
        vox::box(B3(x0, y1 + 1, z0), B3(x1, y1 + 1, z1), 4, -1, &U, &B);                                  // the roof over the inside only
      }
      vox::box(B3(x0, y0, z0), B3(x1, y1, z1), 0, -1, &U, &B);                                          // the inside
      if (kind == 2) {   // a step in the floor and a lower roof piece in one end
        vox::box(B3(x0, y0, z0), B3(x0 + wx / 2, y0, z0 + wz / 2), 3, -1, &U, &B);
      }
      relight_all();
      const vox::State& S = vox::state();
      for (int i = 0; i < 400; ++i) {
        const int cx = x0 + rnd(wx), cy = y0 + rnd(wh), cz = z0 + rnd(wz);
        if (vox::cell_id(cx, cy, cz) != 0) continue;
        const bool whole = rnd(5) == 0;
        const float fx = float(cx) + (whole ? 0.0f : 0.5f), fy = float(cy) + (whole ? 0.0f : 0.5f), fz = float(cz) + (whole ? 0.0f : 0.5f);
        const float* d = dirs[rnd(nd)];
        float dx = d[0], dy = d[1], dz = d[2];
        if (rnd(3) == 0) { const float l = std::sqrt(dx * dx + dy * dy + dz * dz); dx /= l; dy /= l; dz /= l; }
        if (rnd(2)) dx = -dx;
        if (rnd(2)) dz = -dz;
        vox::WalkHit h;
        vox::walk(fx, fy, fz, dx, dy, dz, 90.0f, &h);
        ++rays;
        if (h.id != 0 && buried_face(h, dx, dy, dz)) { ++buried_r; }
        if (h.id == 0) {
          ++leaks;
          if (++shown <= 4) std::fprintf(stderr, "room kind %d: ray (%g %g %g) dir (%.9g %.9g %.9g) left the room; inside x %d..%d y %d..%d z %d..%d, world %dx%dx%d\n", kind, fx, fy, fz, dx, dy, dz, x0, x1, y0, y1, z0, z1, S.sx, S.sy, S.sz);
        }
        if (dy > 0.0f) {   // the same ray as a sun test: the room has a roof, so it is never clear
          if (vox::clear(fx, fy, fz, dx, dy, dz, 90.0f) == 1.0f) { ++leaks; if (++shown <= 4) std::fprintf(stderr, "room kind %d: vox_clear lets ray (%g %g %g) dir (%.9g %.9g %.9g) out\n", kind, fx, fy, fz, dx, dy, dz); }
        }
      }
    }
  ok(rays > 10000, "the room test made its rays");
  std::printf("  rooms: %ld of the hits are on a buried face (the dark dots; open, see TODO.md), not asserted\n", buried_r);
  ok(leaks == 0, "no ray from inside a sealed room leaves it, also through an edge between wall and roof (" + std::to_string(leaks) + " of " + std::to_string(rays) + " leaked)");
  std::printf("  rooms: %ld rays from inside sealed rooms, %ld left\n", rays, leaks);
}

// ---- the roofed corridor of the game's start place: eye at a half block, looking along z; rays within a few ulps of every wall/roof edge tie ----
void corridor_tests() {
  long rays = 0, leaks = 0, shown = 0, buried = 0, buried_old = 0;
  auto B3 = [](int x, int y, int z) { return int64_t(x) | (int64_t(y) << 8) | (int64_t(z) << 16); };
  ok(vox::new_world(128, 40, 128, &U) > 0, "a corridor world");
  block_setup();
  vox::box(B3(0, 0, 0), B3(127, 16, 127), 2, -1, &U, &B);
  vox::box(B3(58, 17, 69), B3(58, 19, 79), 1, -1, &U, &B);
  vox::box(B3(63, 17, 69), B3(63, 19, 79), 1, -1, &U, &B);
  vox::box(B3(59, 20, 69), B3(62, 20, 79), 4, -1, &U, &B);
  vox::box(B3(58, 17, 79), B3(63, 20, 79), 1, -1, &U, &B);   // the far end is shut
  relight_all();
  for (int ey = 0; ey < 3; ++ey) {
    const float fx = 60.5f, fy = 18.5f - 0.5f * float(ey), fz = 68.5f + float(ey);
    for (int a = 1; a <= 24; ++a)
      for (int b = 1; b <= 24; ++b)
        for (int sx = -1; sx <= 1; sx += 2)
          for (int ulps = -3; ulps <= 3; ++ulps) {
            float dx = sx * float(a) * 0.05f, dy = float(b) * 0.05f - 0.4f, dz = 1.0f;
            for (int u = 0; u < std::abs(ulps); ++u) dx = std::nextafter(dx, ulps < 0 ? -1e9f : 1e9f);
            const float l = std::sqrt(dx * dx + dy * dy + dz * dz);
            dx /= l; dy /= l; dz /= l;
            vox::WalkHit h;
            vox::walk(fx, fy, fz, dx, dy, dz, 90.0f, &h);
            ++rays;
            if (h.id == 0) { ++leaks; if (++shown <= 4) std::fprintf(stderr, "corridor: ray (%g %g %g) dir (%.9g %.9g %.9g) left\n", fx, fy, fz, dx, dy, dz); }
          }
  }
  {   // the game's own pixel rays: the start pose, yaw 0 pitch 0, every pixel of the 160 x 144 picture, over a few focal lengths
    const float focals[] = {float(vox::kFocals[0]), float(vox::kFocals[1]), float(vox::kFocals[2]), 60, 64, 70, 72, 80, 90, 96, 100, 110, 120, 128};   // the game's three, and others
    for (float eyey : {17.5f, 18.0f, 18.5f, 19.0f, 19.5f})
    for (float foc : focals) {
      long fl = 0;
      const float z = 2.0f / foc;
      for (int py = 0; py < 144; ++py)
        for (int px = 0; px < 160; ++px) {
          float dx = (float(px) + 0.5f - 80.0f) * z, dy = (71.5f - float(py)) * z, dz = 1.0f;
          const float l = std::sqrt(dx * dx + dy * dy + dz * dz); dx /= l; dy /= l; dz /= l;
          vox::WalkHit h;
          vox::walk(60.5f, eyey, 68.5f, dx, dy, dz, 90.0f, &h);
          ++rays;
          { RefHit o; ref_walk(60.5f, eyey, 68.5f, dx, dy, dz, 90.0f, &o); if (o.id) { vox::WalkHit q; q.x = o.x; q.y = o.y; q.z = o.z; q.side = o.side; if (buried_face(q, dx, dy, dz)) ++buried_old; } }
          if (h.id != 0 && buried_face(h, dx, dy, dz)) { ++buried; if (shown++ < 10) { RefHit o; ref_walk(60.5f, eyey, 68.5f, dx, dy, dz, 90.0f, &o); std::fprintf(stderr, "pixel %d %d focal %g eye %g: a buried face: dir (%.9g %.9g %.9g) new at %d %d %d side %d far %.9g, old at %d %d %d side %d far %.9g\n", px, py, foc, eyey, dx, dy, dz, h.x, h.y, h.z, h.side, h.far, o.x, o.y, o.z, o.side, o.far); } }
          if (h.id == 0 && !(dz < 0.5f)) { ++fl; if (shown++ < 4) std::fprintf(stderr, "pixel %d %d focal %g leaves\n", px, py, foc); }
        }
      std::fprintf(stderr, "eye %g focal %g: %ld pixels leave\n", eyey, foc, fl);
      leaks += fl;
    }
  }
  std::printf("  corridor: %ld of %ld hits are on a buried face (the old walk: %ld); same cell as the old walk, another face at a float-noise edge; open, see TODO.md, not asserted\n", buried, rays, buried_old);
  ok(leaks == 0, "no ray into the roofed corridor leaves it (" + std::to_string(leaks) + " of " + std::to_string(rays) + ")");
}

void island_tests(const std::string& repo) {
  if (repo.empty()) { std::printf("  (no --repo: the island is skipped)\n"); return; }
  ok(load_island(repo), "Cairnlight's island is made");
  const vox::State& S = vox::state();
  if (!S.cells) return;
  ok(map_is_live(), "the map of Cairnlight's island");
  Counts c;
  walk_vs_ref(400000, c, "island");
  std::printf("  island %dx%dx%d: %ld rays, %ld hit, %ld differ (and %ld through an edge, %ld of them grazing), %ld climbing rays with %ld clear differences\n", S.sx, S.sy, S.sz, c.rays, c.hits, c.diff, c.ties, c.tie_lost, c.clear_rays, c.clear_diff);
  ok(c.diff == 0, "the island: the new walk equals the old one");
  ok(c.clear_diff == 0, "the island: vox_clear equals walk(...).id == 0");
  ok(c.hits > c.rays / 20, "the island: the rays hit things");
}

void walk_tests(const std::string& repo) {
  (void)repo;
  struct W { int sx, sy, sz, variant, rays; };
  const W worlds[] = {{50, 30, 70, 7, 30000}, {70, 40, 40, 5, 30000}, {100, 37, 33, 1, 30000}, {33, 61, 17, 2, 30000}, {64, 64, 64, 3, 30000}, {16, 16, 16, 1, 20000}, {61, 48, 83, 3, 30000},
                      {200, 20, 120, 2, 20000}, {256, 64, 256, 3, 30000}, {127, 64, 129, 1, 30000}, {48, 64, 48, 3, 30000}};
  Counts all;
  const int64_t oob0 = vox::walk_oob_reads();
  for (const W& w : worlds) {
    gen_world(w.sx, w.sy, w.sz, w.variant);
    ok(map_is_live(), "the map of a generated world");
    Counts c;
    char tag[64]; std::snprintf(tag, sizeof tag, "world %dx%dx%d", w.sx, w.sy, w.sz);
    walk_vs_ref(w.rays, c, tag);
    ok(c.hits > c.rays / 10, std::string("the rays hit things: ") + tag);
    ok(c.diff == 0, std::string("the new walk equals the old one (a run through an edge may choose the other neighbour): ") + tag);
    ok(c.clear_diff == 0, std::string("vox_clear equals walk(...).id == 0 for climbing rays: ") + tag);
    ok(c.outside_hit == 0, std::string("a start beside the columns or under the floor finds nothing: ") + tag);
    std::printf("  %s: %ld rays, %ld hit, %ld differ (and %ld through an edge, %ld of them grazing), %ld climbing rays with %ld clear differences, %ld started outside, most turns %lld\n", tag, c.rays, c.hits, c.diff, c.ties, c.tie_lost, c.clear_rays, c.clear_diff, c.outside, c.turns_max);
    all.rays += c.rays; all.diff += c.diff; all.ties += c.ties; all.tie_lost += c.tie_lost; all.squeeze += c.squeeze; all.squeeze_vertex += c.squeeze_vertex; all.clear_diff += c.clear_diff; all.hits += c.hits; all.turns_max = std::max(all.turns_max, c.turns_max);
  }
  ok(vox::walk_oob_reads() == oob0, "no walk read a cell outside its column");
  std::printf("  walks: %ld rays, %ld hit, %ld differ from the old walk (and %ld went through an edge and chose the other neighbour, %ld of them found nothing: grazes; room_tests below is the strict test), %ld clear differences, most turns in one walk %lld, reads outside %lld\n", all.rays, all.hits, all.diff, all.ties, all.tie_lost, all.clear_diff, all.turns_max, (long long)(vox::walk_oob_reads() - oob0));
  ok(all.squeeze == 0, "a ray the old walk hits whichever plane it crosses first (a squeeze between blocks) is never lost (" + std::to_string(all.squeeze) + " of " + std::to_string(all.tie_lost) + " lost ties; " + std::to_string(all.squeeze_vertex) + " more start on a lattice vertex and are not counted: open, see TODO.md)");
  ok(all.turns_max <= 260, "the most turns of one walk stays under the bound the declared cost was set for");

  // ---- controls: a wrong map must be seen ----
  gen_world(64, 48, 64, 3);
  uint8_t* map = const_cast<uint8_t*>(vox::heights_data());
  {
    Counts c0; walk_vs_ref(20000, c0, "control base", false);
    ok(c0.diff == 0 && c0.clear_diff == 0, "control base: the right map agrees");
    // one column's top one too low in every column: hits are missing
    std::vector<uint8_t> save_map(map, map + vox::kMapW * vox::kMapH * 4);
    for (int x = 0; x < 64; ++x) for (int z = 0; z < 64; ++z) { uint8_t& r = map[(x * 256 + z) * 4]; if (r) --r; }
    Counts c1; walk_vs_ref(20000, c1, "control low", false);
    ok(c1.diff > 0 || c1.clear_diff > 0, "control: a map with every height one too low gives different walks");
    std::memcpy(map, save_map.data(), save_map.size());
    // one wrong byte in a column that a ray crosses: find a column with a block and blank its top; a ray straight down onto it must miss
    int bx = -1, bz = -1;
    for (int x = 0; x < 64 && bx < 0; ++x) for (int z = 0; z < 64; ++z) if (map[(x * 256 + z) * 4] > 3) { bx = x; bz = z; break; }
    ok(bx >= 0, "control: a column with a block");
    vox::WalkHit h;
    vox::walk(bx + 0.5f, 47.5f, bz + 0.5f, 0.0f, -1.0f, 0.0f, 60.0f, &h);
    ok(h.id != 0, "control: a ray straight down onto a column hits");
    for (int dx = -1; dx <= 1; ++dx) for (int dz = -1; dz <= 1; ++dz) { int x = bx + dx, z = bz + dz; if (x < 0 || z < 0 || x >= 64 || z >= 64) continue; map[(x * 256 + z) * 4] = 0; }
    vox::WalkHit h2;
    vox::walk(bx + 0.5f, 47.5f, bz + 0.5f, 0.0f, -1.0f, 0.0f, 60.0f, &h2);
    ok(h2.id == 0 || h2.y != h.y, "control: one wrong byte (a top of 0) makes the walk miss the column");
    std::memcpy(map, save_map.data(), save_map.size());
    ok(map_is_live(), "control: restored");
  }

  // ---- a stranger's numbers: NaN, infinity, huge, tiny; nothing hangs, nothing reads outside ----
  {
    const float vals[] = {0.0f, -0.0f, 1e-30f, -1e-30f, 1e-6f, 0.5f, -3.5f, 100.25f, 255.999f, 1e5f, 999999.0f, 1e6f, 1e7f, 1e30f, -1e30f, 3.4e38f, -3.4e38f,
                          std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(), 32.0f, 31.999999f, 63.9999f};
    const int nv = int(sizeof vals / sizeof vals[0]);
    const int64_t o0 = vox::walk_oob_reads();
    long long worst = 0; long n = 0, bad = 0;
    for (int i = 0; i < 300000; ++i) {
      float a[7];
      for (float& v : a) v = vals[rnd(nv)];
      if (rnd(3) == 0) { a[0] = rf(0.0f, 64.0f); a[2] = rf(0.0f, 64.0f); a[1] = rf(0.0f, 48.0f); }   // a start inside, the rest nasty
      vox::WalkHit h;
      const int64_t t0 = vox::walk_turns();
      vox::walk(a[0], a[1], a[2], a[3], a[4], a[5], a[6], &h);
      const float cl = vox::clear(a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
      worst = std::max<long long>(worst, vox::walk_turns() - t0);
      ++n;
      if (h.id < 0 || h.id > 127 || (h.id && (h.x < 0 || h.x >= 64 || h.y < 0 || h.y >= 48 || h.z < 0 || h.z >= 64))) ++bad;
      if (!(cl == 0.0f || cl == 1.0f)) ++bad;
    }
    ok(bad == 0, "nasty numbers: every answer is a block of the world or nothing");
    ok(vox::walk_oob_reads() == o0, "nasty numbers: no cell is read outside its column");
    ok(worst <= 2 * 260, "nasty numbers: a walk and a clear stay under the turn bound");
    std::printf("  nasty numbers: %ld walks and clears, most turns for the pair %lld, reads outside %lld\n", n, worst, (long long)(vox::walk_oob_reads() - o0));
  }
}

// ---- vox_light against light() and the cart's gl_corner ----
float ref_corner(int px, int py, int pz, int side, float u, float v) {   // the cart's gl_corner, with gl_solid: no block, water (9), reeds (6), sprout (7) = 0
  auto solid = [&](int x, int y, int z) { const int id = vox::cell_id(x, y, z); return (id == 0 || id == 9 || id == 6 || id == 7) ? 0.0f : 1.0f; };
  int ax = 1, ay = 0, az = 0, bx = 0, by = 0, bz = 1;
  float fa = u, fb = v;
  if (side == 1) { ax = 0; az = 1; bz = 0; by = 1; fb = 1.0f - v; }
  else if (side == 2) { by = 1; bz = 0; fb = 1.0f - v; }
  const int da = fa < 0.5f ? -1 : 1, db = fb < 0.5f ? -1 : 1;
  const float a = solid(px + da * ax, py + da * ay, pz + da * az), b = solid(px + db * bx, py + db * by, pz + db * bz);
  float c = solid(px + da * ax + db * bx, py + da * ay + db * by, pz + da * az + db * bz);
  if (a > 0.5f && b > 0.5f) c = 1.0f;
  const float wa = std::fabs(fa - 0.5f), wb = std::fabs(fb - 0.5f);
  return a * wa * (1.0f - wb) + b * (1.0f - wa) * wb + c * wa * wb;
}
void light_tests() {
  long n = 0, bad_sky = 0, bad_lamp = 0, bad_corner = 0, nonzero = 0, wall = 0;
  for (const auto& sz : {std::array<int, 3>{48, 40, 36}, std::array<int, 3>{256, 64, 256}, std::array<int, 3>{17, 16, 33}}) {
    gen_world(sz[0], sz[1], sz[2], 3);
    for (int i = 0; i < 60000; ++i) {
      int x = rnd(sz[0] + 2) - 1, y = rnd(sz[1] + 2) - 1, z = rnd(sz[2] + 2) - 1;
      if (rnd(4) == 0) { x = rnd(2) ? 0 : sz[0] - 1; }                  // the world's walls
      if (rnd(4) == 0) { z = rnd(2) ? 0 : sz[2] - 1; }
      if (rnd(8) == 0) { y = rnd(2) ? 0 : sz[1] - 1; }
      const int side = rnd(4), cs = vox::light_cs(x, y, z, side);
      const float u = rf(0.0f, 0.999f), v = rf(0.0f, 0.999f);
      float o[3];
      vox::light3(cs, 6, 7, u, v, o);
      const float sky = vox::light(x, y, z, side, u, v, 0), lamp = vox::light(x, y, z, side, u, v, 1), cor = ref_corner(x, y, z, side, u, v);
      ++n;
      if (std::memcmp(&o[0], &sky, 4) != 0) ++bad_sky;
      if (std::memcmp(&o[1], &lamp, 4) != 0) ++bad_lamp;
      if (std::memcmp(&o[2], &cor, 4) != 0) ++bad_corner;
      if (o[2] != 0.0f) ++nonzero;
      if (x == 0 || z == 0 || x == sz[0] - 1 || z == sz[2] - 1) ++wall;
    }
  }
  ok(bad_sky == 0 && bad_lamp == 0, "vox_light's sky and lamp light are light()'s, bit for bit, also at the walls");
  ok(bad_corner == 0, "vox_light's corner shade is the cart's gl_corner, bit for bit (liquid, reeds and sprout cast none), also at the walls");
  ok(nonzero > n / 20 && wall > n / 20, "the light test sees corner shade and the walls");
  // control: swapping the two axes of one side must be seen
  gen_world(48, 40, 36, 3);
  long swapped = 0;
  for (int i = 0; i < 20000; ++i) {
    const int x = 1 + rnd(46), y = 1 + rnd(38), z = 1 + rnd(34), cs = vox::light_cs(x, y, z, 1);
    const float u = rf(0.0f, 0.999f), v = rf(0.0f, 0.999f);
    float o[3];
    vox::light3(cs, 6, 7, u, v, o);
    const float sw = ref_corner(x, y, z, 1, v, u);   // the axes of side 1 swapped
    if (std::memcmp(&o[2], &sw, 4) != 0) ++swapped;
  }
  ok(swapped > 0, "control: swapping the two axes of a side is seen");
  std::printf("  light: %ld faces compared, %ld with corner shade, %ld at a wall\n", n, nonzero, wall);
}

// ---- the packing of the face's cell in ember_voxcs: the last row and column of a 256 wide world (x + 1 was 8 bits and wrapped to 0) ----
void packing_test() {
  const char* src = R"EMB(
@shader
fn land(x: f32, y: f32) -> i64 {
    let z: i64 = (x as i64) + 96;
    let h: Hit = Hit { id: 2, x: 255, y: 3, z: z, far: 1.0, side: 0, u: 0.5, v: 0.5, at: vec3(255.5, 4.0, z as f32 + 0.5), out: vec3(0.0, 1.0, 0.0) };
    let g: Hit = Hit { id: 2, x: z, y: 3, z: 255, far: 1.0, side: 0, u: 0.5, v: 0.5, at: vec3(z as f32 + 0.5, 4.0, 255.5), out: vec3(0.0, 1.0, 0.0) };
    if (y < 36.0) { return lit(1, (100.0 * vox_glow_sky(h)) as i64); }
    if (y < 72.0) { return lit(1, (100.0 * vox_light3(h, 0, 0).x) as i64); }
    if (y < 108.0) { return lit(1, (100.0 * vox_glow_sky(g)) as i64); }
    return lit(1, (100.0 * vox_light3(g, 0, 0).x) as i64);
}
@entry
fn boot() -> i64 {
    vox_new(256, 16, 256);
    vox_block(1, 0, 0, 0);
    vox_block(2, 0, 0, 0);
    vox_box(0 | (0 << 8) | (0 << 16), 255 | (3 << 8) | (255 << 16), 2, 0 - 1);
    vox_sky(1, 2, 0, 0);
    return 1;
}
@on_tick
fn tick() {
    vox_relight();
    vox_cam(128 * 256, 8 * 256, 128 * 256);
    vox_look(0, 0, 16, 0);
    vox_view();
    shade(land);
}
)EMB";
  ec_set_backend(1);
  char* sb = ec_src_buffer(int(std::strlen(src)));
  std::memcpy(sb, src, std::strlen(src));
  const bool loaded = ec_load(int(std::strlen(src)), 1) >= 0;
  ok(loaded, "the packing cart loads");
  if (!loaded) std::fprintf(stderr, "%.*s\n", ec_diag_len(), ec_diag_ptr());
  ec_shade_host(0);
  for (int t = 0; t < 40; ++t) ec_tick(0);
  const uint8_t* lp = ec_light_plane();
  long full = 0, total = 0;
  if (lp) for (int y = 0; y < 144; ++y) for (int x = 0; x < 160; ++x) { ++total; if (lp[y * 160 + x] == 100) ++full; }
  ok(total > 0 && full == total, "light on the last row and the last column of a 256 wide world is full sky by day (" + std::to_string(full) + " of " + std::to_string(total) + " pixels at 100)");
  // control: the 8-bit packing the old text had reads the wrong cell for x = 255
  const int old_cs = int((255 + 1) | ((3 + 1) << 8) | ((100 + 1) << 16));   // (255 + 1) does not fit in 8 bits: its bit 8 is y's bit 0
  ok(((old_cs & 255) - 1) == -1 && (((old_cs >> 8) & 255) - 1) == 4, "control: with 8 bits the cell x = 255 reads as x = -1 and y = 3 as y = 4");
  ok(((vox::light_cs(255, 4, 100, 0) & 511) - 1) == 255 && ((vox::light_cs(255, 4, 100, 0) >> 9) & 511) - 1 == 4, "the 9 bit packing keeps x = 255");
}

// ---- the writer's savings: a const is a number, the dither has no loop ----
bool load_src(const std::string& src) {
  ec_set_backend(1);
  char* sb = ec_src_buffer(int(src.size()));
  std::memcpy(sb, src.data(), src.size());
  return ec_load(int(src.size()), 1) >= 0;
}
std::string glsl_of(int k) { return std::string(ec_shader_glsl(k), size_t(ec_shader_glsl_len(k))); }
int uniform_count(int k) { int n = 0; while (ec_shader_uniform_name(k, n) && ec_shader_uniform_name(k, n)[0]) ++n; return n; }

void prelude_tests(const std::string& repo) {
  const std::string src = R"EMB(
const K_HALF: f32 = 0.5f;
const K_NEG: f32 = -2.25f;
const K_INT: f32 = 3.0f;
const K_N: i64 = 7;
const K_NN: i64 = -4;
global g_live: f32 = 0.25f;
@shader
fn f(x: f32, y: f32) -> i64 {
    let a: f32 = K_HALF * x + K_NEG * y + K_INT + g_live;
    let b: i64 = K_N + K_NN + (x as i64);
    return lit((b + (a as i64)) & 15, 100);
}
@on_tick
fn tick() { shade(f); }
)EMB";
  const bool cl = load_src(src);
  ok(cl, "the const cart loads");
  if (!cl) std::fprintf(stderr, "%.*s\n", ec_diag_len(), ec_diag_ptr());
  const std::string g = glsl_of(0);
  ok(g.find("e_K_HALF") == std::string::npos && g.find("e_K_NEG") == std::string::npos && g.find("e_K_INT") == std::string::npos && g.find("e_K_N") == std::string::npos,
     "a const with a number is not a uniform in the GLSL");
  ok(g.find("0.5") != std::string::npos && g.find("(-2.25)") != std::string::npos && g.find("3.0") != std::string::npos && g.find("(-4)") != std::string::npos, "a const is its number in the text");
  ok(g.find("e_g_live") != std::string::npos, "a global that changes stays a uniform");
  ok(uniform_count(0) == 1, "one uniform is left for the one global (got " + std::to_string(uniform_count(0)) + ")");
  ok(g.find("for (int i = 2; i >= 0; i--) v = v * 4") == std::string::npos, "the dither has no loop in the prelude");
  // the dither's number: the closed form is the console's loop, for every pixel position and a few outside the screen
  long bad = 0;
  for (int y = -40; y < 300; ++y) for (int x = -40; x < 400; ++x) {
    const int xi = x & 7, yi = y & 7, xx = xi ^ yi;
    int v = 0;
    for (int i = 2; i >= 0; --i) v = v * 4 + (((yi >> i) & 1) << 1) + ((xx >> i) & 1);
    const int yi2 = y, xx2 = x ^ yi2;
    const int w = ((yi2 & 4) << 3) | ((xx2 & 4) << 2) | ((yi2 & 2) << 2) | ((xx2 & 2) << 1) | ((yi2 & 1) << 1) | (xx2 & 1);
    if (v != w) ++bad;
  }
  ok(bad == 0, "the dither without a loop gives the loop's number at every position");
  if (!repo.empty()) {
    std::string path = repo + "/console/carts/cairnlight.ember", cart;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (f) {
      char buf[65536]; size_t n;
      while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) cart.append(buf, n);
      std::fclose(f);
      ok(load_src(cart), "Cairnlight loads");
      for (int k = 0; k < ec_shader_count(); ++k) {
        const std::string gl = glsl_of(k);
        ok(gl.find("for (int i = 2; i >= 0; i--) v = v * 4") == std::string::npos, "Cairnlight: no dither loop");
        std::printf("  Cairnlight shader %d: %d uniforms, %zu bytes of GLSL\n", k, uniform_count(k), gl.size());
      }
    }
  }
}

void map_tests() {
  const int sizes[][3] = {{256, 64, 256}, {256, 48, 256}, {64, 64, 64}, {100, 37, 33}, {16, 16, 16}, {250, 64, 250}, {200, 20, 256}, {33, 61, 17}};
  Copies cp;
  for (const auto& sz : sizes) {
    char nm[64];
    std::snprintf(nm, sizeof nm, "world %dx%dx%d", sz[0], sz[1], sz[2]);
    ok(vox::new_world(sz[0], sz[1], sz[2], &U) > 0, std::string("new ") + nm);
    block_setup();
    ok(map_is_live(), std::string("an empty world: ") + nm);
    ok(vox::world_top() == 0, std::string("an empty world has no highest block: ") + nm);
    // a floor, hills, and a cave roof
    vox::box(0, (sz[0] - 1) | (3 << 8) | ((sz[2] - 1) << 16), 2, -1, &U, &B);
    mutate(300);
    ok(map_is_live(), std::string("after sets, boxes and balls: ") + nm);
    for (int round = 0; round < 6; ++round) {
      mutate(1 + rnd(8));   // a few blocks: falling sand, a tunnel dug
      if (round & 1) { int64_t u; for (int k = 0; k < 4; ++k) vox::relight(&u); }
      ok(map_is_live(), std::string("after a few changes (and light): ") + nm);
      cp.run(round == 5 ? 100000000 : 4096);
    }
    int64_t u;
    while (!vox::relight(&u)) {}   // light changes alone never change the map
    ok(map_is_live(), std::string("after the light settles: ") + nm);
    ok(vox::world_top() >= 1, std::string("world_top is the highest block: ") + nm);
    {   // the highest block by hand
      int top = 0;
      for (int x = 0; x < sz[0]; ++x) for (int z = 0; z < sz[2]; ++z) for (int y = sz[1] - 1; y >= top; --y) if (!is_free(vox::cell_raw(x, y, z))) { top = y + 1; break; }
      ok(vox::world_top() == top, std::string("world_top equals the highest block: ") + nm);
    }
    settle(cp, nm);
    // pack and unpack: what a save carries is written back into a new world of the same size
    vox::base();
    mutate(60);
    int64_t un;
    for (int k = 0; k < 64 && vox::tidy(&un) > 0; ++k) {}
    std::vector<uint8_t> buf(1 << 20);
    const int64_t end = vox::pack(buf.data(), int64_t(buf.size()), 0, &un);
    if (end > 0) {
      const std::vector<uint8_t> before = reference_map();
      vox::new_world(sz[0], sz[1], sz[2], &U);
      ok(map_is_live(), std::string("a new world again: ") + nm);
      block_setup();
      vox::box(0, (sz[0] - 1) | (3 << 8) | ((sz[2] - 1) << 16), 2, -1, &U, &B);
      const int64_t applied = vox::unpack(buf.data(), end, 0, &un);
      ok(applied >= 0, std::string("unpack works: ") + nm);
      ok(map_is_live(), std::string("after unpacking a save: ") + nm);
    }
    settle(cp, std::string("after a new world and a save: ") + nm);
    // sync after nothing changed leaves the stamps alone
    const uint32_t s0 = vox::heights_row_stamp(0), s1 = vox::heights_row_stamp(300);
    vox::heights_sync(); vox::heights_sync();
    ok(s0 == vox::heights_row_stamp(0) && s1 == vox::heights_row_stamp(300), std::string("a sync with no change stamps nothing: ") + nm);
  }

  {   // a small world owes only its own rows
    ok(vox::new_world(64, 32, 64, &U) > 0, "a small world");
    block_setup();
    vox::box(0, 63 | (5 << 8) | (63 << 16), 2, -1, &U, &B);
    relight_all();
    Copies sm;
    settle(sm, "a small world");
    ok(sm.map_bytes > 0 && sm.map_bytes <= (64 + 16 + 4) * 1024, "a 64 wide world owes 80 map rows to a copy, not 320 (sent " + std::to_string(sm.map_bytes) + " bytes of map to make one copy)");
  }

  // one dug block: at most two map rows (the column's and its group's) per copy
  ok(vox::new_world(256, 64, 256, &U) > 0, "a full world");
  block_setup();
  vox::box(0, 255 | (9 << 8) | (255 << 16), 2, -1, &U, &B);
  { int64_t u; while (!vox::relight(&u)) {} }
  settle(cp, "a flat full world");
  {   // the first start sends the world three times (one copy to draw from, two behind it): gpu() answers 2 until all three are complete, so the two refills do not fall into the first seconds of play
    ec_vox_gpu_reset();
    Copies fs;
    int ready_at = -1, settled_at = -1;
    for (int i = 0; i < 4000 && settled_at < 0; ++i) {
      fs.run(65536);
      if (ready_at < 0 && ec_vox_info(8) == 1) { ready_at = i; ok(ec_vox_info(11) == 0, "first start: the drawn copy is ready before the world is settled"); }
      if (ec_vox_info(11) == 1) settled_at = i;
    }
    ok(ready_at >= 0 && settled_at > ready_at + 10, "first start: settled (" + std::to_string(settled_at) + ") comes long after the drawn copy is ready (" + std::to_string(ready_at) + " plans of 64 KB)");
    ok(fs.complete(0) && fs.complete(1) && fs.complete(2), "first start: when it is settled all three copies equal the core's world");
    vox::set(100, 9, 100, 0, &U, &B);
    fs.run(65536);
    ok(ec_vox_info(11) == 0 || ec_vox_info(8) == 1, "settled never says yes while the drawn copy is behind");
    settle(fs, "after the first start");
    ec_vox_gpu_reset();   // the planner forgets its copies: the harness's own start again
    cp = Copies();
    settle(cp, "a flat full world, again");
  }
  for (int c = 0; c < 3; ++c) { cp.run(65536); }
  vox::set(100, 9, 100, 0, &U, &B);   // dig the top of a flat field: its column loses 1 of h
  cp.map_calls = cp.map_bytes = 0;
  cp.run(1 << 20);
  ok(cp.map_calls <= 2 && cp.map_bytes <= 2560, "one dug block owes at most 2 map ops and 2,560 bytes to a copy");
  settle(cp, "after one dug block");
  for (int i = 0; i < 3; ++i) cp.run(65536);
  vox::set(100, 3, 100, 3, &U, &B);   // inside the ground: the column's h stays
  cp.map_calls = 0;
  cp.run(1 << 20);
  ok(cp.map_calls == 0, "a block under the surface sends no map row");
  settle(cp, "after a block under the surface");

  // controls: each of these must be caught
  {
    std::vector<uint8_t> ref = reference_map();
    const uint8_t* live = ec_vox_heights();
    ok(std::memcmp(ref.data(), live, ref.size()) == 0, "control base: the live map equals the reference");
    for (int pick : {0, 1, 2, 400 * 0 + (50 * 256 + 77) * 4, (260 * 256 + 5) * 4 + 1, (300 * 256 + 63) * 4 + 2}) {
      std::vector<uint8_t> bad = ref;
      bad[size_t(pick)] ^= 1;
      ok(std::memcmp(bad.data(), live, bad.size()) != 0, "control: a map with one wrong byte differs");
    }
    // a writer that does not stamp: cells written behind the core's back after the touch
    uint8_t* raw = vox::mut_cells_for_test();   // stamps everything once
    vox::heights_sync();
    ok(map_is_live(), "control: synced after the test hook");
    raw[(100 * 256 + 100) * 64 + 20] = 5;       // a block at y 20 in column (100, 100) with no stamp
    vox::heights_sync();
    ok(!map_is_live(), "control: a cell written without a stamp leaves the map stale, and the test sees it");
    vox::mut_cells_for_test();
    vox::heights_sync();
    ok(map_is_live(), "control: stamped, the map follows");
  }
}

// ---- crosses (vox_block shape 1): two planes from corner to corner, against a slow exact reference in double ----
// The reference walks the ray cell by cell in double and works the planes out from the equations; a ray that comes within 5e-4 of anything the answer depends on (a cell edge,
// the border of a plane, a texel border, the 9 block limit, the end of reach, two walls reached together, a plane nearly parallel) is "delicate" and is not compared.
struct XRef { int id = 0, x = 0, y = 0, z = 0, side = 0; double far = 0, u = 0, v = 0; bool delicate = false; };
bool g_wrong_plane = false;   // control: the second plane is x + z = 0.9
void ref_cross(const Ray& r, XRef* o) {
  const vox::State& S = vox::state();
  *o = XRef();
  o->far = r.reach;
  const double f[3] = {r.f[0], r.f[1], r.f[2]}, d[3] = {r.d[0], r.d[1], r.d[2]}, reach = r.reach, eps = 5e-4;
  int c[3] = {int(std::floor(f[0])), int(std::floor(f[1])), int(std::floor(f[2]))};
  double tmax[3], dt[3];
  int st[3];
  for (int a = 0; a < 3; ++a) {
    st[a] = d[a] >= 0 ? 1 : -1;
    dt[a] = d[a] == 0 ? 1e30 : std::fabs(1.0 / d[a]);
    tmax[a] = d[a] == 0 ? 1e30 : ((d[a] > 0 ? c[a] + 1 - f[a] : f[a] - c[a]) / std::fabs(d[a]));
  }
  const int dims[3] = {S.sx, S.sy, S.sz};
  double tcur = 0;
  for (int it = 0; it < 600; ++it) {
    int ax = 0;
    for (int a = 1; a < 3; ++a) if (tmax[a] < tmax[ax]) ax = a;
    for (int a = 0; a < 3; ++a) if (a != ax && std::fabs(tmax[a] - tmax[ax]) < eps) o->delicate = true;
    tcur = tmax[ax];
    if (tcur > reach) break;
    c[ax] += st[ax];
    tmax[ax] += dt[ax];
    if (c[0] < 0 || c[1] < 0 || c[2] < 0 || c[0] >= dims[0] || c[1] >= dims[1] || c[2] >= dims[2]) continue;   // outside the world: air (a ray from above comes in)
    const int id = vox::cell_id(c[0], c[1], c[2]);
    if (id == 0) continue;
    const int kind = vox::block_flags(id);
    if (!(kind & vox::kKindCross)) {   // a plain cube: its face at the entry
      o->id = id; o->x = c[0]; o->y = c[1]; o->z = c[2]; o->far = tcur;
      o->side = ax == 0 ? 1 : (ax == 2 ? 2 : (d[1] >= 0 ? 3 : 0));
      if (std::fabs(tcur - reach) < eps) o->delicate = true;
      return;
    }
    const double ox = f[0] - c[0], oy = f[1] - c[1], oz = f[2] - c[2];
    const double b1 = d[0] - d[2], b2 = d[0] + d[2];
    double tq[2] = {1e30, 1e30};
    if (std::fabs(b1) > 1e-9) tq[0] = (oz - ox) / b1;
    if (std::fabs(b2) > 1e-9) tq[1] = ((g_wrong_plane ? 0.9 : 1.0) - ox - oz) / b2;
    if ((std::fabs(b1) < 2e-3 && std::fabs(b1) > 0) || (std::fabs(b2) < 2e-3 && std::fabs(b2) > 0)) o->delicate = true;
    int ord[2] = {0, 1};
    if (tq[1] < tq[0]) { ord[0] = 1; ord[1] = 0; }
    const int ti = ref_tex_of(id, 1);
    for (int k = 0; k < 2; ++k) {
      const double tp = tq[ord[k]];
      if (tp > 1e29 || tp < tcur - 2 * eps || tp > reach + 2 * eps) continue;
      const double px = ox + d[0] * tp, py = oy + d[1] * tp;
      const double mg = std::min(std::min(px, 1.0 - px), std::min(py, 1.0 - py));
      if (std::fabs(mg) < eps || std::fabs(tp - tcur) < eps || std::fabs(tp - reach) < eps) { o->delicate = true; continue; }
      if (mg < 0) continue;
      if (tp >= tcur - 2 * eps && tp <= tcur + 2 * eps) o->delicate = true;
      const double u = std::min(std::max(px, 0.0), 0.999), v = std::min(std::max(0.999 - py, 0.0), 0.999);
      if (ti < vox::kTextures) {
        if (std::fabs(tp - 9.0) < eps) o->delicate = true;
        const double fu = u * 8 - std::floor(u * 8), fv = v * 8 - std::floor(v * 8);
        if ((fu < eps * 8 || fu > 1 - eps * 8 || fv < eps * 8 || fv > 1 - eps * 8)) o->delicate = true;
        bool clear;
        if (tp < 9.0) clear = S.tex[ti][int(v * 8) * 8 + int(u * 8)] == 255;
        else { const int rb = S.texrows[ti], cb = S.texcols[ti], vr = int(v * 8), uc = int(u * 8); clear = (rb & 128) == 0 || vr < (rb & 7) || vr > ((rb >> 3) & 7) || uc < (cb & 7) || uc > ((cb >> 3) & 7); }
        if (clear) continue;
      }
      o->id = id; o->x = c[0]; o->y = c[1]; o->z = c[2]; o->side = vox::kSideCross; o->far = tp; o->u = u; o->v = v;
      return;
    }
  }
}

void cross_world(int density_pct, bool cubes) {
  ok(vox::new_world(40, 24, 40, &U) > 0, "a world of crosses");
  uint8_t full[64], reedy[64], seed[64];
  for (int i = 0; i < 64; ++i) {
    full[i] = uint8_t(1 + i % 7);
    reedy[i] = ((i % 8) == 3 || (i % 8) == 4 || (i / 8) > 4 || (i * 5 % 9) == 0) ? uint8_t(2 + i % 5) : 255;
    seed[i] = ((i % 8) == 3 && (i / 8) > 2) || ((i / 8) == 4 && (i % 8) > 1 && (i % 8) < 6) ? 7 : 255;
  }
  vox::set_texture(0, full); vox::set_texture(1, reedy); vox::set_texture(2, seed);
  vox::set_block(1, 0, 0, 0, &U);
  vox::set_block(12, 1, 1, vox::kShapeCross << vox::kFlagShapeShift, &U);
  vox::set_block(13, 2, 2, vox::kShapeCross << vox::kFlagShapeShift, &U);
  vox::box(0, 39 | (6 << 8) | (39 << 16), 1, -1, &U, &B);
  for (int x = 0; x < 40; ++x) for (int z = 0; z < 40; ++z) for (int y = 7; y < 12; ++y) {
    const int r = rnd(100);
    if (r < density_pct) vox::set(x, y, z, rnd(2) ? 12 : 13, &U, &B);
    else if (cubes && r < density_pct + 4) vox::set(x, y, z, 1, &U, &B);
  }
  relight_all();
}

void cross_tests() {
  std::printf("crosses\n");
  long total = 0, delicate = 0, differ = 0, hits = 0, cross_hits = 0, far_hits = 0, shown = 0;
  for (int pass = 0; pass < 4; ++pass) {
    const int dens[4] = {60, 25, 8, 40};
    cross_world(dens[pass], pass != 1);
    vox::WalkHit h;
    for (int i = 0; i < 40000; ++i) {
      Ray r = make_ray(40, 24, 40, true);
      if (rnd(3) == 0) r.f[1] = rf(7.0f, 13.0f);
      if (r.f[1] < 0.0f) continue;
      vox::walk(r.f[0], r.f[1], r.f[2], r.d[0], r.d[1], r.d[2], r.reach, &h);
      XRef o;
      ref_cross(r, &o);
      ++total;
      if (o.delicate) { ++delicate; continue; }
      if (o.id) { ++hits; if (o.side == vox::kSideCross) { ++cross_hits; if (o.far >= 9.0) ++far_hits; } }
      const bool same = o.id == h.id && (o.id == 0 || (o.x == h.x && o.y == h.y && o.z == h.z && o.side == h.side && std::fabs(o.far - h.far) < 2e-3 && (o.side != vox::kSideCross || (std::fabs(o.u - h.u) < 2e-3 && std::fabs(o.v - h.v) < 2e-3))));
      if (!same) {
        ++differ;
        if (shown++ < 5) std::fprintf(stderr, "cross: ray (%g %g %g) dir (%g %g %g) reach %g: reference id %d at %d %d %d side %d far %.6g u %.4g v %.4g, walk id %d at %d %d %d side %d far %.6g u %.4g v %.4g\n", r.f[0], r.f[1], r.f[2], r.d[0], r.d[1], r.d[2], r.reach, o.id, o.x, o.y, o.z, o.side, o.far, o.u, o.v, h.id, h.x, h.y, h.z, h.side, h.far, h.u, h.v);
      }
      // a cross is no shadow: a climbing ray's clear is walk(...) without crosses; here only checked on the world's crosses-only variant below
    }
  }
  std::printf("  %ld rays, %ld delicate (not compared), %ld hits (%ld on a cross, %ld of them beyond 9 blocks, shown as the picture's box), %ld differ from the exact reference\n", total, delicate, hits, cross_hits, far_hits, differ);
  ok(differ == 0, "crosses: the walk equals the exact reference (" + std::to_string(differ) + " differ)");
  ok(cross_hits > 5000 && far_hits > 500 && delicate * 10 < total, "crosses: the test sees enough cross hits and few delicate rays");
  // control: a reference with another second plane must be caught
  {
    g_wrong_plane = true;
    long bad = 0;
    cross_world(40, false);
    for (int i = 0; i < 4000; ++i) {
      Ray r = make_ray(40, 24, 40, true);
      if (r.f[1] < 0.0f) continue;
      vox::WalkHit h; vox::walk(r.f[0], r.f[1], r.f[2], r.d[0], r.d[1], r.d[2], r.reach, &h);
      XRef o; ref_cross(r, &o);
      if (!o.delicate && !(o.id == h.id && (o.id == 0 || std::fabs(o.far - h.far) < 2e-3))) ++bad;
    }
    g_wrong_plane = false;
    ok(bad > 200, "crosses control: a reference with the second plane moved is seen (" + std::to_string(bad) + " of 4000 differ)");
  }
  // sun rays go through plants: only crosses above the ground, every climbing ray from the ground is clear
  {
    cross_world(70, false);
    long climbing = 0, blocked = 0, hit_cross = 0;
    for (int i = 0; i < 20000; ++i) {
      Ray r = make_ray(40, 24, 40, true);
      if (r.d[1] <= 0.05f || r.f[1] < 7.0f || r.f[1] > 11.0f) continue;
      ++climbing;
      vox::WalkHit h; vox::walk(r.f[0], r.f[1], r.f[2], r.d[0], r.d[1], r.d[2], r.reach, &h);
      if (h.id && h.side == vox::kSideCross) ++hit_cross;
      if (vox::clear(r.f[0], r.f[1], r.f[2], r.d[0], r.d[1], r.d[2], r.reach) != 1.0f) ++blocked;
    }
    ok(climbing > 800 && hit_cross > 300 && blocked == 0, "crosses: a climbing ray hits plants with walk and is clear with vox_clear (" + std::to_string(climbing) + " rays, " + std::to_string(hit_cross) + " hit a plant, " + std::to_string(blocked) + " blocked)");
  }
  // one cell in the open: both sides show it, the top and the bottom do not, from straight above one sees nothing but the ground
  {
    ok(vox::new_world(16, 16, 16, &U) > 0, "a small world for one plant");
    uint8_t full[64];
    for (int i = 0; i < 64; ++i) full[i] = uint8_t(3);
    vox::set_texture(0, full);
    vox::set_block(12, 0, 0, vox::kShapeCross << vox::kFlagShapeShift, &U);
    vox::set_block(1, 0, 0, 0, &U);
    vox::box(0, 15 | (0 << 8) | (15 << 16), 1, -1, &U, &B);
    vox::set(4, 1, 4, 12, &U, &B);
    vox::WalkHit h;
    vox::walk(2.5f, 1.5f, 4.3f, 1.0f, 0.0f, 0.0f, 20.0f, &h);
    ok(h.id == 12 && h.x == 4 && h.y == 1 && h.z == 4 && h.side == vox::kSideCross, "crosses: a ray along x meets the plant from one side");
    vox::walk(7.5f, 1.5f, 4.3f, -1.0f, 0.0f, 0.0f, 20.0f, &h);
    ok(h.id == 12 && h.x == 4 && h.side == vox::kSideCross, "crosses: a ray along -x meets it from the other side");
    vox::walk(4.5f, 6.5f, 4.5f, 0.0f, -1.0f, 0.0f, 20.0f, &h);
    ok(h.id == 1 && h.y == 0 && h.side == 0, "crosses: a ray straight down through the plant's axis finds the ground, not the plant");
    vox::walk(4.3f, 6.5f, 4.45f, 0.0f, -1.0f, 0.0f, 20.0f, &h);
    ok(h.id == 1 && h.y == 0, "crosses: nothing on the top face: a ray straight down beside the axis finds the ground");
    vox::walk(4.5f, 3.0f, 4.1f, 0.0f, -0.98f, 0.2f, 20.0f, &h);
    ok(h.id == 12 && h.side == vox::kSideCross, "crosses: a slightly slanted ray from above sees the thin cross");
    vox::walk(4.5f, 1.5f, 1.5f, 0.0f, 0.0f, 1.0f, 20.0f, &h);
    ok(h.id == 12 && h.side == vox::kSideCross, "crosses: a ray along z through the cell's middle hits the planes' crossing");
    vox::walk(4.5f, 1.5f, 1.5f, 0.0f, 0.0f, -1.0f, 20.0f, &h);
    ok(h.id == 0, "crosses: a ray away from it finds nothing");
    vox::walk(4.02f, 1.5f, 0.5f, 0.0f, 0.0f, 1.0f, 20.0f, &h);
    ok(h.id == 12 && h.side == vox::kSideCross && h.z == 4, "crosses: a ray through the corner region meets a plane before the cell's far side");
  }
}
}  // namespace


// ---- vox_skin: the smaller pictures of a texture and the pick of one of them ----
// The sheet of a built thing (a 15 x 15 patch in rows of 16: size s starts at 16 - 2 s, along u and along v) is checked against rules written here once more: size 8 is the texture itself (255 a hole); in size 4
// and 2 a cell covers the texels from half a cell before it; a row of one colour that is not the picture's own is a line and fills a whole row of cells, as many as hold one but at most half of them;
// in size 2 lines that both halves of the block hold (courses) are not shown at all: they are in the light of the cells; a frame (all four edges of one colour) is the first row and the first column of size 4 and nothing else; no cell has a colour the texture has not. `shift` reads the cells one row down (the control).
double lum_of(int c) { const uint8_t* p = ec_palette_rgba(); return 77.0 * p[c * 4] + 150.0 * p[c * 4 + 1] + 29.0 * p[c * 4 + 2] + 256.0; }
double skin_gain(int n) { return double((8 + (n & 7)) << (n >> 3)) / 16.0; }
struct Sheets { int pictures = 0, lines = 0, frames = 0, off = 0, melted = 0, hard = 0; };   // hard: rows of line cells whose light is not lowered toward the picture's mean by as much as the cells are wider than the lines   // pictures looked at, those with a line, sizes 4 x 4 of a framed texture, pictures more than 20 % off in brightness (none at a light limit)
int check_sheets(const uint8_t* look, int shift, Sheets* seen) {
  int bad = 0;
  *seen = Sheets();
  const vox::State& S = vox::state();
  for (int t = 0; t < 160; ++t) {
    if (!look[165 * 256 + t]) continue;
    const uint8_t* sh = look + size_t(176 + t) * 256;
    auto tex = [&](int x, int y) { return int(S.tex[t][(y & 7) * 8 + (x & 7)]); };
    auto cell = [&](int w, int h, int x, int y) { return int(sh[(16 - 2 * h + (y + shift) % h) * 16 + 16 - 2 * w + x]); };
    // the picture's own colour: the most frequent outside the rows of one colour (a tie: the more frequent in the whole, then the smaller number)
    int own[256] = {}, all[256] = {}, uni[8], field = -1;
    for (int y = 0; y < 8; ++y) {
      uni[y] = tex(0, y);
      for (int x = 0; x < 8; ++x) { ++all[tex(x, y)]; if (tex(x, y) != uni[y]) uni[y] = -1; }
      if (uni[y] < 0) for (int x = 0; x < 8; ++x) ++own[tex(x, y)];
    }
    for (int c = 0; c < 256; ++c) if (c < 16 || c == 255) if (field < 0 || own[c] > own[field] || (own[c] == own[field] && all[c] > all[field])) field = c;
    auto is_line = [&](int y) { return uni[y & 7] >= 0 && uni[y & 7] != field && uni[y & 7] != 255; };
    bool frame = true;
    for (int k = 0; k < 8; ++k) frame = frame && tex(k, 0) == tex(0, 0) && tex(k, 7) == tex(0, 0) && tex(0, k) == tex(0, 0) && tex(7, k) == tex(0, 0);
    frame = frame && tex(0, 0) != 255 && field != tex(0, 0) && own[tex(0, 0)] <= 12;   // (the six rows between the edges give two texels each)
    for (int y = 1; y < 7; ++y) frame = frame && !is_line(y);
    double mean = 0;
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) mean += (tex(x, y) == 255 ? 0.75 * lum_of(S.texmain[t]) : lum_of(tex(x, y))) / 64.0;
    for (int h = 8; h; h >>= 1) for (int w = 8; w; w >>= 1) {
      ++seen->pictures;
      bool wrong = false, limit = false;
      double got = 0;
      for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const int b = cell(w, h, x, y);
        if (w * h == 64 && b != (tex(x, y) == 255 ? 255 : (tex(x, y) | 128))) wrong = true;
        if (b != 255 && !all[b & 15]) wrong = true;
        const double g = skin_gain(b >> 4);
        limit = limit || (b != 255 && (g >= 1.8 || g <= 0.55));
        got += (b == 255 ? 0.75 * lum_of(S.texmain[t]) : lum_of(b & 15) * g) / double(w * h);
      }
      if (h == 4 || h == 2) {
        int hold = 0, full = 0;
        for (int y = 0; y < h; ++y) {
          int line = -1;
          for (int k = 0; k < 8 / h; ++k) if (is_line(y * 8 / h - 4 / h + k + 8)) line = uni[(y * 8 / h - 4 / h + k + 8) & 7];
          hold += line >= 0;
          bool whole = true;   // a row of cells in one line colour, on a row that holds a line
          for (int x = 0; x < w; ++x) { const int b = cell(w, h, x, y); bool one = false; for (int k = 0; k < 8 / h; ++k) { const int yy = (y * 8 / h - 4 / h + k + 8) & 7; one = one || (is_line(yy) && b != 255 && (b & 15) == uni[yy]); } whole = whole && one; }
          full += whole;
        }
        if (h == 2 && hold == 2) { ++seen->melted; if (full > 0) wrong = true; }   // courses: no row of cells is a line
        else if (hold > 0) { ++seen->lines; if (full < std::min(hold, h / 2)) wrong = true; }
        if (full > 0 && !(h == 2 && hold == 2)) {   // the light of a line cell: the mean plus the line's difference times (0.1 + 0.9 x lines' width / cells' width), eight tenths of it in size 2
          int nlines = 0;
          for (int y = 0; y < 8; ++y) nlines += is_line(y);
          const double soft = (0.1 + 0.9 * std::min(double(nlines * h) / double(full * 8), 1.0)) * (h == 2 ? 0.8 : 1.0);
          for (int y = 0; y < h; ++y) {
            const int b = cell(w, h, 0, y); int line = -1;
            for (int k = 0; k < 8 / h; ++k) { const int yy = (y * 8 / h - 4 / h + k + 8) & 7; if (is_line(yy) && b != 255 && (b & 15) == uni[yy]) line = uni[yy]; }
            if (line < 0 || shift) continue;
            const double want = (mean + (lum_of(line) - mean) * soft) / lum_of(line), g = skin_gain(b >> 4);
            if (std::fabs(g - want) > 0.09 * want && want < 1.8 && want > 0.55) ++seen->hard;
          }
        }
      }
      if (frame && w == 4 && h == 4) {
        ++seen->frames;
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) { const int b = cell(4, 4, x, y); if ((b != 255 && (b & 15) == tex(0, 0)) != (x == 0 || y == 0)) wrong = true; }
      }
      if (wrong) ++bad;
      if (std::fabs(got - mean) > 0.2 * mean && !limit) ++seen->off;
    }
  }
  return bad;
}

// The sheets of loose stuff and plants (rows 336 and on, four pictures of 8 x 8 for each texture): the first is the texture itself, farther sheets have less difference in light, keep every colour that is
// not rare, and show the second colour in a few of the main colour's texels. Returns the texels that break a rule; `dark` counts sheets whose mean brightness is more than 8 % off the texture's.
int check_loose(const uint8_t* look, int shift, int* sheets, int* off) {
  int bad = 0;
  *sheets = *off = 0;
  const vox::State& S = vox::state();
  bool plant[160] = {};
  for (int id = 1; id < 128; ++id) if (S.blk[id].set && vox::flags_cross(S.blk[id].flags) && S.blk[id].side < 160) plant[S.blk[id].side] = true;
  const double calm[4] = {1.0, 0.8, 0.5, 0.3};
  for (int t = 0; t < 160; ++t) {
    if (!look[165 * 256 + t]) continue;
    const int home = S.texmain[t];
    int f[64], n[16] = {}, second = -1;
    double mean = 0;
    for (int i = 0; i < 64; ++i) {
      f[i] = S.tex[t][i] < 16 ? S.tex[t][i] : home;
      if (S.tex[t][i] >= 16 && plant[t]) {   // a hole in a plant: the first colour to reach the highest count in the rows at most two away, counted from the top left; the main colour if that is as frequent
        int seen[16] = {}, best = home;
        for (int j = 0; j < 64; ++j) if (S.tex[t][j] < 16 && std::abs(j / 8 - i / 8) <= 2) { ++seen[S.tex[t][j]]; if (seen[S.tex[t][j]] > seen[best]) best = S.tex[t][j]; }
        f[i] = best;
      }
      mean += lum_of(f[i]) / 64.0; ++n[f[i]];
    }
    for (int c = 0; c < 16; ++c) if (n[c] > 0 && c != home && lum_of(c) >= mean && (second < 0 || n[c] > n[second])) second = c;
    for (int q = 0; q < 4; ++q) {
      ++*sheets;
      double got = 0; int seconds = 0; bool limit = false;
      for (int i = 0; i < 64; ++i) {
        const int b = look[size_t(336 + t) * 256 + size_t(q * 64 + (i + shift * 8) % 64)], c = b & 15;
        const bool rare = n[f[i]] <= 6 && f[i] != home && (q == 3 || (q == 2 && lum_of(f[i]) < mean * 0.6));
        const double g = skin_gain(b >> 4), want = (mean + (lum_of(f[i]) - mean) * calm[q]) / lum_of(c);
        if (f[i] == home && c == second && q > 0) ++seconds;
        else if (c != (rare ? home : f[i])) ++bad;
        if (!(g >= want * 0.82 && g <= want * 1.2) && g < 1.8 && g > 0.55) ++bad;   // (a grain of light on the main colour, and the steps of the light)
        limit = limit || g >= 1.8 || g <= 0.55;
        got += lum_of(c) * g / 64.0;
      }
      if (seconds > 6 || (q == 0 && seconds > 0)) ++bad;   // (at most 3 of 32 texels take the second colour: more is camouflage)
      if (std::fabs(got - mean) > 0.08 * mean && !limit) ++*off;
    }
  }
  return bad;
}

// the pick, written plainly from the rules (the console's vox::skin is the engine's version): sizes by the width of a texel in pixels, a number of the block's place, loose blocks and plants by one texel for a spot
int plain_skin(const uint8_t* look, int id, int side, int x, int y, int z, float u, float v, float far, const float* d, float focal, float calm, bool swap_uv, int size_of = -1) {   // size_of: the sixteenth that jitters the size, when it is another place's
  const vox::State& S = vox::state();
  const bool wall = side == 1 || side == 2, plant = side == vox::kSideCross;
  const int tex = side == 0 ? S.blk[id].top : S.blk[id].side;
  const float a[3] = {plant ? 1.0f : std::fabs(d[0]), plant ? 1.0f : std::fabs(d[1]), plant ? 1.0f : std::fabs(d[2])};
  const int axis = side == 1 ? 0 : (side == 2 ? 2 : 1);
  const float c = std::max(a[axis], 0.0001f);
  const int ua = side == 1 ? 2 : 0, va = wall ? 1 : 2;
  const int shape = S.blk[id].flags >> vox::kFlagShapeShift;   // 2 loose, 40 to 43 what glows and flows (a liquid has no look)
  const bool loose = plant || shape == 2 || (shape >= 40 && shape < 44 && !(S.blk[id].flags & 1)), holes = (S.blk[id].flags & 4) != 0;
  const float jitter = 0.8f + 0.025f * float(size_of >= 0 ? size_of : (x * 7 ^ y * 5 ^ z * 13) & 15);
  const float k = far * 16.0f / focal * calm * jitter / c;
  auto level = [&](float w) { float q = std::max(w, c) * k; if (loose && q > 1.0f) q = q * 2.0f - 1.0f; int l = 0; while (l < 24 && q >= float(1 << l)) ++l; return l; };
  int lu = level(a[ua]), lv = level(a[va]);
  int uu = std::min(std::max(int(u * 8.0f), 0), 7), vv = std::min(std::max(int(v * 8.0f), 0), 7);
  if (swap_uv) { std::swap(uu, vv); std::swap(lu, lv); }
  const int patch = (loose ? look[size_t(496) * 256 + size_t(wall ? ((y * 5) & 127) * 128 + (((x + z) >> 1) & 127) : (z & 127) * 128 + (x & 127))] : 128) << 8;   // (built things have none: the middle)
  if (!loose) {
    // a cell is 1, 2, 4 texels wide, then a block of a pair, then everything; it begins half a cell before the block's (or the pair's) edge
    auto pick = [&](float w, long texel, int* size) {
      const float q0 = std::max(w, c) * k, q = q0 > 1.0f ? q0 * 1.5f - 0.5f : q0;
      const long wide = q < 1.0f ? 1 : (q < 4.0f ? 2 : (q < 8.0f ? 4 : (q < 16.0f ? 8 : 16)));
      *size = wide == 1 ? 8 : (wide == 2 ? 4 : (wide <= 8 ? 2 : 1));
      long at = texel + wide / 2, cellno = at >= 0 ? at / wide : -((-at + wide - 1) / wide);
      cellno %= *size; return int(cellno < 0 ? cellno + *size : cellno);
    };
    const int bu = side == 1 ? z : x, bv = wall ? -y : z;
    int su, sv;
    const int cu = pick(swap_uv ? a[va] : a[ua], long(bu) * 8 + uu, &su), cv = pick(swap_uv ? a[ua] : a[va], long(bv) * 8 + vv, &sv);
    const int b = look[size_t(176 + tex) * 256 + size_t(16 - 2 * sv + cv) * 16 + 16 - 2 * su + cu];
    return patch | (b == 255 ? S.texmain[tex] | 64 : b);   // (a hole the walk did not go through: the main colour at three quarters)
  }
  // the sheet: 0 the picture itself, 1 as soon as anything is made coarser, 2 from half a block, 3 from two blocks (never for what has holes)
  const int fine = std::min(lu, lv), coarse = std::min(std::max(lu, lv), 8);
  const int sheet = coarse == 0 ? 0 : (fine < 2 ? 1 : (fine < 4 || plant || holes ? 2 : 3));
  auto ground = [&](int l) { int r = std::min(l, 8); if (l > fine + 1) --r; r = std::max(r, coarse - 3); if (sheet == 3) ++r; return std::min(r, plant ? 2 : 8); };
  lu = ground(lu); lv = ground(lv);
  // the spot: 2^l texels, from the block and texel in its corner
  auto corner = [](int block, int l) { const int blocks = l > 3 ? 1 << (l - 3) : 1; int r = block % blocks; if (r < 0) r += blocks; return block - r; };
  if (side == 1) z = corner(z, lu); else x = corner(x, lu);
  if (wall) y = corner(y, lv); else z = corner(z, lv);
  const int gu = 1 << std::min(lu, 3), gv = 1 << std::min(lv, 3);
  uu -= uu % gu; vv -= vv % gv;
  uint32_t r = uint32_t(x) * 73856093u ^ uint32_t(y) * 19349663u ^ uint32_t(z) * 83492791u;
  r ^= r >> 13; r *= 625341585u; r >>= 16;
  if (holes && coarse == 0) r = 0;
  const int su = int(r >> 4) & 7, sv = int(r >> 8) & 7;
  uu = plant ? uu + su % gu : (uu + su) % 8;
  vv = plant || wall ? vv + sv % gv : (vv + sv) % 8;
  return patch | look[size_t(336 + tex) * 256 + size_t(sheet * 64 + vv * 8 + uu)];
}

// ---- the looks of the cubes (plan_LONG_LAND 5.8): shape numbers 32, 36 + q and 40 + q are plain cubes to every walk, body, path and light, and a look to vox_kind and vox_skin ----
void look_tests() {
  vox::reset();
  ec_vox_gpu_reset();
  int64_t u;
  uint8_t art[64];
  for (int i = 0; i < 64; ++i) art[i] = uint8_t(1 + (i % 8) + 3 * (i / 8 % 2));   // every column and every row differ, so a slide is seen in the colour
  vox::set_texture(0, art);
  vox::want_skin();
  const int plain = 1, glow = 2, flags_of[8] = {0, vox::kShapeGlowTex << 8, (vox::kShapeSlide + 0) << 8, (vox::kShapeSlide + 1) << 8, (vox::kShapeSlide + 2) << 8, (vox::kShapeSlide + 3) << 8, (vox::kShapeBoth + 1) << 8, 33 << 8};
  vox::set_block(plain, 0, 0, 0, &u);
  for (int k = 1; k < 8; ++k) vox::set_block(glow + k - 1, 0, 0, flags_of[k] | (5 << vox::kFlagEmitShift), &u);
  const uint8_t* look = ec_vox_look();
  // the kind byte and the look row, from the flags
  int bad_kind = 0, bad_row = 0;
  const int want_glow[8] = {0, 1, 0, 0, 0, 0, 1, 0};
  const int want_slide[8] = {0, 0, 1, 1, 1, 1, 1, 0};
  for (int k = 0; k < 8; ++k) {
    const int id = k == 0 ? plain : glow + k - 1;
    if (k == 7) {   // clear glass (wave 3): the light passes, the walks take it as a cube they bend the ray in, and its kind byte is the clear marker (boxes and glow by texel together, which no other look has)
      ok(vox::state().blk[id].open && vox::state().blk[id].clear && vox::block_flags(id) == vox::kKindClear, "looks: shape 33 is clear: open to the light, kind byte 192");
      ok(look[size_t(vox::kLookFx) * vox::kLookW + id] == 16, "looks: row 173 marks the glass clear (16)");
      continue;
    }
    bad_kind += ((vox::block_flags(id) & vox::kKindGlowTex) != 0) != (want_glow[k] != 0);
    const int row = look[size_t(vox::kLookFx) * vox::kLookW + id];
    bad_row += ((row & 8) != 0) != (want_glow[k] != 0) || (row & 1) != want_slide[k] || (want_slide[k] && ((row >> 1) & 3) != (k == 6 ? 1 : k - 2));
    ok(!vox::flags_boxes(vox::state().blk[id].flags) && !vox::flags_cross(vox::state().blk[id].flags) && !vox::shape_of(vox::state().blk[id].flags).n, "looks: shape " + std::to_string(flags_of[k] >> 8) + " is a plain cube to the walks");
    ok(!vox::state().blk[id].open && vox::state().blk[id].closed == 0, "looks: shape " + std::to_string(flags_of[k] >> 8) + " is no open cell to the light");
  }
  ok(bad_kind == 0, "looks: the kind byte says glow by texel for 32 and 40 + q only (" + std::to_string(bad_kind) + " wrong)");
  ok(bad_row == 0, "looks: row 173 holds slide, side and glow of every look (" + std::to_string(bad_row) + " wrong)");
  ok(vox::flags_glows(flags_of[1]) && vox::flags_glows(flags_of[6]) && !vox::flags_glows(flags_of[2]), "looks: vox_draw lights 32 and 40 + q as the glow it was");
  // the slide: at the frame f the top picture's texel (u, v) is the plain block's texel moved by f / 12 texels toward the side (0 +z, 1 +x, 2 -z, 3 -x), whole numbers
  const float d[3] = {0.3f, -0.8f, 0.4f};
  auto at = [&](int id, int fr, int tu, int tv) { return vox::skin(id, 0, 3, 4, 5, (float(tu) + 0.5f) / 8.0f, (float(tv) + 0.5f) / 8.0f, 1.0f, d, 90.0f, 1.0f, fr); };
  int slide_bad = 0, slide_ctl = 0, moved = 0, n = 0;
  for (int q = 0; q < 4; ++q) {
    const int id = glow + 1 + q;   // shapes 36 + q
    for (int fr : {0, 11, 12, 30, 95, 96, 300, 1000})
      for (int tu = 0; tu < 8; ++tu) for (int tv = 0; tv < 8; ++tv) {
        const int sl = (fr / 12) & 7;
        const int su = q == 1 ? tu - sl : (q == 3 ? tu + sl : tu), sv = q == 0 ? tv - sl : (q == 2 ? tv + sl : tv);
        const int got = at(id, fr, tu, tv), want = at(plain, 0, su & 7, sv & 7);
        const int wrong = at(plain, 0, (q == 1 ? tu + sl : (q == 3 ? tu - sl : tu)) & 7, (q == 0 ? tv + sl : (q == 2 ? tv - sl : tv)) & 7);   // control: the other way
        slide_bad += got != want; slide_ctl += got != wrong; moved += got != at(id, 0, tu, tv); ++n;
      }
  }
  ok(slide_bad == 0, "looks: the top picture slides toward its side by the clock, a texel every 12 frames (" + std::to_string(slide_bad) + " of " + std::to_string(n) + " wrong)");
  ok(slide_ctl > n / 8, "looks control: a slide the other way is seen by the comparison (" + std::to_string(slide_ctl) + " differ)");
  ok(moved > n / 4, "looks: the picture moves with the frame (" + std::to_string(moved) + " of " + std::to_string(n) + ")");
  // ... and at every distance: whatever the size of the picture, it is the still pattern of the ground moved as one piece, over two blocks (the largest cells: 16 texels) and on through the 16th step, so
  // nothing jumps and nothing stands still until the block is one colour. Control: a slide that wraps inside the block (as a picture of 8 x 8 alone could) breaks the large cells.
  {
    int far_bad = 0, far_n = 0, far_ctl = 0; int went[5] = {}, seen[5] = {};
    const float dirs[2][3] = {{0.0f, -1.0f, 0.0f}, {0.5f, -0.5f, 0.707f}};
    for (const auto& dv : dirs) for (float far : {1.0f, 8.0f, 12.0f, 18.0f, 26.0f, 40.0f, 60.0f, 90.0f, 200.0f}) for (int q = 0; q < 4; ++q) {
      const int id = glow + 1 + q;
      for (int bx = 0; bx < 2; ++bx) for (int bz = 0; bz < 2; ++bz) for (int t = 0; t < 64; t += 5) {
        const int tu = t & 7, tv = t >> 3;
        float ku, kv; vox::skin_wide(0, dv, far, 150.0f, 1.3f, bx, 4, bz, &ku, &kv);
        auto still = [&](int pu, int pv) { return vox::built_texel(0, (pu >> 3) & 1, (pv >> 3) & 1, pu & 7, pv & 7, ku, kv); };
        const float k = (q & 1) != 0 ? ku : kv; const int size = k < 1.0f ? 0 : (k < 3.0f ? 1 : (k < 5.66f ? 2 : (k < 11.0f ? 3 : 4)));   // 8, 4, 2, 2 over two blocks, 1
        int first = -1; bool moves = false;
        for (int fr = 0; fr < 12 * 17; fr += 12) {
          const int sl = fr / 12, du = q == 1 ? -sl : (q == 3 ? sl : 0), dv2 = q == 0 ? -sl : (q == 2 ? sl : 0);
          const int got = vox::skin(id, 0, bx, 4, bz, (float(tu) + 0.5f) / 8.0f, (float(tv) + 0.5f) / 8.0f, far, dv, 150.0f, 1.3f, fr) & 255;
          far_bad += got != still(bx * 8 + tu + du, bz * 8 + tv + dv2); ++far_n;
          far_ctl += got != still(bx * 8 + ((tu + du) & 7), bz * 8 + ((tv + dv2) & 7));
          if (first < 0) first = got;
          moves = moves || got != first;
        }
        ++seen[size]; went[size] += moves;
      }
    }
    ok(far_bad == 0, "looks: a sliding picture moves as one piece at every distance (" + std::to_string(far_bad) + " of " + std::to_string(far_n) + " wrong)");
    ok(far_ctl > 100, "looks control: a slide that wraps inside the block is seen by the comparison (" + std::to_string(far_ctl) + " differ)");
    for (int k = 0; k < 4; ++k) ok(seen[k] > 50 && went[k] * 10 > seen[k] * 4, "looks: size " + std::to_string(k) + " of a sliding picture does not stand still (" + std::to_string(went[k]) + " of " + std::to_string(seen[k]) + " places change within 17 steps)");
    ok(seen[4] > 50 && went[4] == 0, "looks: the block that is one colour stays calm (" + std::to_string(went[4]) + " of " + std::to_string(seen[4]) + ")");
  }
  // what glows and flows (40 + q) is loose stuff: the pattern of loose ground moved as one piece, block and texel, near and far, so it is never one still colour. Control: the texel moved, but not the block
  {
    const int molten = 40, sandy = 44;   // blocks 40 to 43 shapes 40 + q, 44 the same picture as loose ground that does not flow
    for (int q = 0; q < 4; ++q) vox::set_block(molten + q, 0, 0, ((vox::kShapeBoth + q) << 8) | (5 << vox::kFlagEmitShift), &u);
    vox::set_block(sandy, 0, 0, 512, &u);
    const uint8_t* now = ec_vox_look();
    ok((vox::block_flags(molten) & vox::kKindLoose) != 0 && (vox::block_flags(sandy) & vox::kKindLoose) != 0 && (vox::block_flags(glow + 1) & vox::kKindLoose) == 0 && (vox::block_flags(glow) & vox::kKindLoose) == 0,
       "looks: loose are shape 2 and 40 + q, not 32 and 36 + q");
    int bad = 0, ctl = 0, all = 0; long went[6] = {}, seen[6] = {};
    const float dirs[2][3] = {{0.0f, -1.0f, 0.0f}, {0.5f, -0.5f, 0.707f}}, fars[6] = {1.0f, 8.0f, 18.0f, 40.0f, 90.0f, 200.0f};
    for (const auto& dv : dirs) for (int fi = 0; fi < 6; ++fi) for (int q = 0; q < 4; ++q)
      for (int bx = -3; bx < 40; bx += 7) for (int bz = -5; bz < 40; bz += 9) for (int t = 0; t < 64; t += 11) {
        int first = -1; bool moves = false;
        for (int sl = 0; sl < 260; sl += 13) {
          int pu = bx * 8 + (t & 7), pv = bz * 8 + (t >> 3);
          (q & 1 ? pu : pv) -= q < 2 ? sl : -sl;
          const int size_of = (bx * 7 ^ 4 * 5 ^ bz * 13) & 15;
          const int got = vox::skin(molten + q, 0, bx, 4, bz, (float(t & 7) + 0.5f) / 8.0f, (float(t >> 3) + 0.5f) / 8.0f, fars[fi], dv, 150.0f, 1.3f, sl * 12 + 5);
          const float mu = (float(pu & 7) + 0.5f) / 8.0f, mv = (float(pv & 7) + 0.5f) / 8.0f;
          bad += got != plain_skin(now, sandy, 0, pu >> 3, 4, pv >> 3, mu, mv, fars[fi], dv, 150.0f, 1.3f, false, size_of);
          ctl += got != plain_skin(now, sandy, 0, bx, 4, bz, mu, mv, fars[fi], dv, 150.0f, 1.3f, false, size_of);
          ++all;
          if (first < 0) first = got & 15;
          moves = moves || (got & 15) != first;
        }
        ++seen[fi]; went[fi] += moves;
      }
    ok(bad == 0, "looks: molten stuff flows as one piece at every distance (" + std::to_string(bad) + " of " + std::to_string(all) + " wrong)");
    ok(ctl > all / 8, "looks control: the texel moved without its block is seen by the comparison (" + std::to_string(ctl) + " differ)");
    for (int fi = 0; fi < 6; ++fi) ok(went[fi] * 2 > seen[fi], "looks: at " + std::to_string(int(fars[fi])) + " blocks molten stuff does not stand still (" + std::to_string(went[fi]) + " of " + std::to_string(seen[fi]) + " places change colour)");
  }
  // only the top slides
  int side_bad = 0;
  for (int fr : {0, 40, 100}) for (int tu = 0; tu < 8; ++tu) for (int tv = 0; tv < 8; ++tv)
    side_bad += vox::skin(glow + 1, 1, 3, 4, 5, (float(tu) + 0.5f) / 8.0f, (float(tv) + 0.5f) / 8.0f, 1.0f, d, 90.0f, 1.0f, fr) != vox::skin(glow + 1, 1, 3, 4, 5, (float(tu) + 0.5f) / 8.0f, (float(tv) + 0.5f) / 8.0f, 1.0f, d, 90.0f, 1.0f, 0);
  ok(side_bad == 0, "looks: a side face does not slide");
}

void skin_tests(const std::string& repo) {
  // a cart whose own Hit has the field `land` but neither `at` nor `out` may call vox_skin (the far map's true blocks need both; without them it takes the cell's own place)
  {
    const std::string cart = "struct Hit { id: i64; x: i64; y: i64; z: i64; far: f32; side: i64; u: f32; v: f32; land: i64; }\n"
                             "@shader\nfn view(x: f32, y: f32) -> i64 { let h: Hit = walk(vox, vox_pos(), vox_ray(x, y), 40.0); let s: i64 = vox_skin(h, 1.2); return lit(s & 15, (vox_skin_light(s) * 50.0) as i64); }\n"
                             "@entry\nfn boot() -> i64 { return 1; }\n"
                             "@on_tick\nfn tick() { if (frame() == 0) { vox_new(16, 16, 16); vox_block(1, 0, 0, 512); vox_set(8, 1, 8, 1); } vox_cam(8 * 256, 3 * 256, 2 * 256); vox_look(0, 0, 20, 0); vox_view(); shade(view); }\n";
    ok(load_src(cart), "vox_skin: a cart whose own Hit has land, but no at and no out, compiles");
  }
  // 200 random textures (with holes) and the sheets
  {
    vox::reset();
    ec_vox_gpu_reset();
    vox::want_skin();
    for (int t = 0; t < 160; ++t) {
      uint8_t art[64];
      const int kind = t % 4, ncol = 1 + rnd(6);
      for (int i = 0; i < 64; ++i) art[i] = kind == 3 && rnd(8) == 0 ? 255 : (kind == 0 ? uint8_t(1 + rnd(ncol)) : (kind == 1 ? uint8_t(1 + ((i / 8 + i % 8) & 1) * 3 + (rnd(9) == 0)) : uint8_t((i % 8 == 3 || i / 8 == 5) ? 7 : 2 + rnd(ncol))));
      vox::set_texture(t, art);
    }
    const uint8_t* look = ec_vox_look();
    Sheets n;
    const int bad = check_sheets(look, 0, &n);
    ok(bad == 0 && n.pictures == 160 * 16 && n.lines > 100, "vox_skin sheets: size 8 is the texture, lines keep their rows of cells, no new colours (160 random textures, " + std::to_string(bad) + " wrong, " + std::to_string(n.lines) + " with a line)");
    const int bad_ctl = check_sheets(look, 1, &n);
    ok(bad_ctl > 100, "vox_skin sheets control: cells read one row down are seen (" + std::to_string(bad_ctl) + " wrong)");
    int sheets, off;
    const int loose = check_loose(look, 0, &sheets, &off);
    ok(loose == 0 && sheets == 640, "vox_skin loose sheets: every texel follows the rules (" + std::to_string(loose) + " wrong in " + std::to_string(sheets) + " sheets)");
    ok(off == 0, "vox_skin loose sheets: as bright as the texture (" + std::to_string(off) + " more than 8 % off)");
    ok(check_loose(look, 1, &sheets, &off) > 1000, "vox_skin loose sheets control: texels read one row down are seen");
    // the large patches: smooth (also over the seam), and of some height
    const uint8_t* P = look + size_t(496) * 256;
    int step = 0, lo = 255, hi = 0;
    for (int z = 0; z < 128; ++z) for (int x = 0; x < 128; ++x) {
      const int p = P[z * 128 + x];
      step = std::max({step, std::abs(p - P[z * 128 + ((x + 1) & 127)]), std::abs(p - P[((z + 1) & 127) * 128 + x])});
      lo = std::min(lo, p); hi = std::max(hi, p);
    }
    ok(step <= 48 && lo < 40 && hi > 215, "vox_skin patches: neighbours differ little, also over the seam (" + std::to_string(step) + " of 255), and they reach from " + std::to_string(lo) + " to " + std::to_string(hi));
  }
  // all of Cairnlight's textures
  if (!repo.empty()) {
    std::string cart;
    FILE* f = std::fopen((repo + "/console/carts/cairnlight.ember").c_str(), "rb");
    if (f) {
      char buf[65536]; size_t n;
      while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) cart.append(buf, n);
      std::fclose(f);
      ok(load_src(cart), "vox_skin: Cairnlight loads");
      for (int t = 0; t < 4; ++t) ec_tick(0);
      vox::want_skin();   // the cart's shade call does this once it draws; the core is asked here
      const uint8_t* look = ec_vox_look();
      Sheets sn;
      const int bad = check_sheets(look, 0, &sn);
      std::printf("  vox_skin: Cairnlight's %d small pictures, %d wrong, %d with a line, %d of a framed texture in size 4, %d more than 20 %% off in brightness\n", sn.pictures, bad, sn.lines, sn.frames, sn.off);
      ok(sn.pictures > 1000 && bad == 0 && sn.lines > 100 && sn.frames >= 4, "vox_skin sheets: all of Cairnlight's textures keep their lines and frames");
      ok(sn.off < sn.pictures / 20, "vox_skin sheets: Cairnlight's pictures keep their brightness");
      ok(sn.hard <= 8 && sn.melted > 20, "vox_skin sheets: Cairnlight's lines are as soft as their cells are wide (the plain rule here does not know every tie: 8 rows may differ), courses melt in size 2 (" + std::to_string(sn.hard) + " rows too hard, " + std::to_string(sn.melted) + " pictures melted)");
      for (int k = 0; k < ec_shader_count(); ++k) std::printf("  Cairnlight shader %d: %d bytes of GLSL, %d steps\n", k, ec_shader_glsl_len(k), ec_shader_info(k, 5));
      ok(check_sheets(look, 1, &sn) > 50, "vox_skin sheets control: Cairnlight's cells read one row down are seen");
      // a wall of glass, looked at from 2 to 45 blocks: along a line through the middle of the panes every joint of two blocks shows, and the clear part never goes (its frame is one texel of eight)
      {
        const vox::State& S = vox::state();
        int glass = 0;
        for (int id = 1; id < 128 && !glass; ++id) {
          if (!S.blk[id].set || (S.blk[id].flags != 4 && S.blk[id].flags != (4 | 33 << 8)) || S.blk[id].side >= 160) continue;   // (33: clear glass)
          const uint8_t* a = S.tex[S.blk[id].side];
          bool edge = true; int clear = 0;
          for (int k = 0; k < 8; ++k) edge = edge && a[k] == a[0] && a[56 + k] == a[0] && a[k * 8] == a[0] && a[k * 8 + 7] == a[0] && a[0] < 16;
          for (int k = 0; k < 64; ++k) clear += a[k] == 255;
          if (edge && clear > 24) glass = id;
        }
        ok(glass > 0, "vox_skin glass: Cairnlight's glass is found by its picture");
        const float ahead[3] = {0.0f, 0.0f, 1.0f};
        const int hole = S.texmain[S.blk[glass].side] | 64;
        int missing = 0, thick = 0, rounds = 0;
        for (float far = 2.0f; far <= 34.0f; far += 0.5f) {
          const float px = far / 150.0f;   // a pixel's width in blocks
          int frame = 0, dots = 0;
          for (int b = 4; b < 24; ++b) {   // the joint between block b - 1 and b: a pixel of the frame lies within a sixth of a block of it
            bool there = false;
            for (int i = int((float(b) - 0.17f) / px); float(i) * px < float(b) + 0.17f; ++i) { const float at = (float(i) + 0.5f) * px; there = there || (vox::skin(glass, 2, int(at), 20, 7, at - std::floor(at), 0.45f, far, ahead, 150.0f, 1.3f) & 255) != hole; }
            missing += !there; ++rounds;
          }
          for (float at = 4.0f; at < 24.0f; at += px) { frame += (vox::skin(glass, 2, int(at), 20, 7, at - std::floor(at), 0.45f, far, ahead, 150.0f, 1.3f) & 255) != hole; ++dots; }
          thick += frame > dots * 6 / 10 || frame < dots / 8;
        }
        ok(missing == 0, "vox_skin glass: every joint of a wall of glass shows from 2 to 34 blocks (" + std::to_string(missing) + " of " + std::to_string(rounds) + " missing)");
        ok(thick == 0, "vox_skin glass: the frame is an eighth to six tenths of the wall at every distance (" + std::to_string(thick) + " distances outside)");
      }
      // a tower of cairnstone (two courses a block) far away is a wall of one colour, not stripes a block high; its rows of blocks do not differ in light either (built things have no patches).
      // Control: near by its courses show.
      {
        const vox::State& S = vox::state();
        int cairn = 0;
        for (int id = 1; id < 128 && !cairn; ++id) {
          if (!S.blk[id].set || S.blk[id].flags != 0 || S.blk[id].side >= 160) continue;
          const uint8_t* a = S.tex[S.blk[id].side];
          bool r3 = true, r7 = true, r1 = true;
          for (int k = 0; k < 8; ++k) { r3 = r3 && a[24 + k] == a[24]; r7 = r7 && a[56 + k] == a[56]; r1 = r1 && a[8 + k] == a[8]; }
          if (r3 && r7 && !r1 && a[24] == a[56] && a[24] != a[8]) cairn = id;
        }
        ok(cairn > 0, "vox_skin tower: a block with two courses is found by its picture");
        const float ahead[3] = {0.0f, 0.0f, 1.0f};
        auto wall = [&](float far, int* colours, double* ratio, int* patches) {
          const float px = far / 150.0f; std::set<int> c, p; double lo = 9.0, hi = 0.0;
          for (int bx = 10; bx < 14; ++bx) for (float at = 4.0f; at < 18.0f; at += px) {
            const int yb = int(at), s = vox::skin(cairn, 2, bx, yb, 7, 0.45f, 1.0f - (at - float(yb)), far, ahead, 150.0f, 1.3f);
            c.insert(s & 15); p.insert(s >> 8); lo = std::min(lo, skin_gain((s >> 4) & 15)); hi = std::max(hi, skin_gain((s >> 4) & 15));
          }
          *colours = int(c.size()); *ratio = hi / lo; *patches = int(p.size());
        };
        int striped = 0, patched = 0, n = 0, colours, patches; double ratio;
        for (float far = 45.0f; far <= 170.0f; far += 2.5f) { wall(far, &colours, &ratio, &patches); striped += colours != 1 || ratio > 1.15; patched += patches != 1; ++n; }
        ok(striped == 0, "vox_skin tower: from 45 to 170 blocks a wall of coursed stone has one colour and one light (" + std::to_string(striped) + " of " + std::to_string(n) + " distances striped)");
        ok(patched == 0, "vox_skin tower: a built wall has no patches of light (" + std::to_string(patched) + " distances with more than one)");
        wall(6.0f, &colours, &ratio, &patches);
        ok(colours >= 2, "vox_skin tower control: at 6 blocks the courses show");
        const float down[3] = {0.0f, -1.0f, 0.0f};
        std::set<int> turf;
        for (int bx = 0; bx < 64; bx += 4) for (int bz = 0; bz < 64; bz += 4) turf.insert(vox::skin(1, 0, bx, 20, bz, 0.3f, 0.3f, 30.0f, down, 150.0f, 1.3f) >> 8);
        ok(turf.size() > 8, "vox_skin tower control: loose ground has its patches (" + std::to_string(turf.size()) + " values)");
      }
      int sheets, off;
      const int loose = check_loose(look, 0, &sheets, &off);
      ok(loose == 0 && sheets > 300, "vox_skin loose sheets: Cairnlight's follow the rules (" + std::to_string(loose) + " wrong in " + std::to_string(sheets) + " sheets)");
      ok(check_loose(look, 1, &sheets, &off) > 100, "vox_skin loose sheets control: Cairnlight's texels read one row down are seen");
      // the pick against the plain version
      long diff = 0, diff_swapped = 0, total = 0;
      const vox::State& S = vox::state();
      std::vector<int> ids;
      for (int id = 1; id < 128; ++id) if (S.blk[id].set && !(S.blk[id].flags & (vox::kFlagLiquid))) ids.push_back(id);
      for (int i = 0; i < 20000; ++i) {
        const int id = ids[size_t(rnd(int(ids.size())))], side = vox::flags_cross(S.blk[id].flags) ? vox::kSideCross : rnd(4);
        float d[3]; for (float& q : d) q = float(rnd(2001)) / 1000.0f - 1.0f;
        const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (len < 0.05f) continue;
        for (float& q : d) q /= len;
        const int px = rnd(400) - 100, py = rnd(40), pz = rnd(400) - 100;
        const float u = float(rnd(4096)) / 4096.0f, v = float(rnd(4096)) / 4096.0f, far = 1.0f + float(rnd(8000)) / 100.0f, focal = 60.0f + float(rnd(60)), calm = 0.3f + float(rnd(250)) / 100.0f;
        const int a = vox::skin(id, side, px, py, pz, u, v, far, d, focal, calm);
        ++total;
        diff += a != plain_skin(look, id, side, px, py, pz, u, v, far, d, focal, calm, false);
        diff_swapped += a != plain_skin(look, id, side, px, py, pz, u, v, far, d, focal, calm, true);
      }
      ok(diff == 0, "vox_skin: the engine's pick equals the plain version on 20,000 random hits (" + std::to_string(diff) + " differ)");
      ok(diff_swapped > total / 40, "vox_skin control: u and v swapped in the plain version are seen (" + std::to_string(diff_swapped) + " differ)");
      // a calm of zero or less, or a hit behind the eye, is the picture itself (the chip's shift of a signed word gives size 0 there: the processor must agree)
      {
        long differ = 0, same_as_far = 0;
        for (int i = 0; i < 4000; ++i) {
          const int id = ids[size_t(rnd(int(ids.size())))], side = vox::flags_cross(S.blk[id].flags) ? vox::kSideCross : rnd(4);
          float d[3] = {float(rnd(2001)) / 1000.0f - 1.0f, float(rnd(2001)) / 1000.0f - 1.0f, 0.3f};
          const int px = rnd(400) - 100, py = rnd(40), pz = rnd(400) - 100;
          const float u = float(rnd(4096)) / 4096.0f, v = float(rnd(4096)) / 4096.0f, far = 20.0f + float(rnd(8000)) / 100.0f;
          const int zero = vox::skin(id, side, px, py, pz, u, v, far, d, 150.0f, 0.0f);
          differ += vox::skin(id, side, px, py, pz, u, v, far, d, 150.0f, -1.3f) != zero;
          differ += vox::skin(id, side, px, py, pz, u, v, -far, d, 150.0f, 1.3f) != zero;
          differ += vox::skin(id, side, px, py, pz, u, v, -far, d, 150.0f, 0.0f) != zero;   // (minus nought)
          same_as_far += vox::skin(id, side, px, py, pz, u, v, far, d, 150.0f, 1.3f) == zero;
        }
        ok(differ == 0, "vox_skin: a calm of zero or less and a hit behind the eye give the picture itself (" + std::to_string(differ) + " differ)");
        ok(same_as_far < 3000, "vox_skin control: far away the pick is another");
      }
      // wild numbers (a cart's own Hit, a cart's own calm): every answer is a patch and a skin byte, nothing is read outside a table
      {
        const float wild[] = {0.0f, -0.0f, 1.0f, -1.0f, 1e-30f, 1e30f, -1e30f, 3.4e38f, std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(), 0.5f, 7.999f, 2147483648.0f};
        const int places[] = {0, 1, -1, 15, 16, 65535, -65536, 2147483647, -2147483647 - 1, 1000003, -77777};
        auto w = [&]() { return wild[rnd(int(sizeof wild / sizeof wild[0]))]; };
        auto pl = [&]() { return places[rnd(int(sizeof places / sizeof places[0]))]; };
        long outside = 0;
        for (int i = 0; i < 300000; ++i) {
          const float d[3] = {w(), w(), w()};
          const int s = vox::skin(rnd(128), rnd(8), pl(), rnd(4) ? rnd(65536) : 65535, pl(), w(), w(), w(), d, w(), w());
          outside += s < 0 || s > 65535;
        }
        ok(outside == 0, "vox_skin: 300,000 hits of wild numbers (NaN, infinite, huge places, ids and sides of every value) all give a patch and a byte");
      }
      // a cart that changes a picture in every tick: the sheets of all 160 textures are made again each time
      {
        uint8_t art[64];
        const auto t0 = std::chrono::steady_clock::now();
        for (int r = 0; r < 50; ++r) { for (int i = 0; i < 64; ++i) art[i] = uint8_t(1 + rnd(9)); vox::set_texture(158, art); (void)ec_vox_look(); }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 50.0;
        std::printf("  vox_skin: the look table after a changed texture is made in %.3f ms\n", ms);
        ok(ms < 250.0, "vox_skin: the look table of a cart that changes a picture is made in a time one can play with (about 1 ms on a desk machine; the bound is loose for a loaded one)");
        // and both sides follow: the processor's pick from its own sheets equals the plain pick from the table the chip gets, for a built and a loose block with the new picture
        int64_t units = 0;
        vox::set_block(121, 158, 158, 0, &units); vox::set_block(122, 158, 158, 512, &units);
        const uint8_t* now = ec_vox_look();
        long differ = 0;
        for (int i = 0; i < 4000; ++i) {
          float d[3] = {float(rnd(2001)) / 1000.0f - 1.0f, float(rnd(2001)) / 1000.0f - 1.0f, 0.4f};
          const int id = 121 + rnd(2), side = rnd(4), px = rnd(400) - 100, py = rnd(40), pz = rnd(400) - 100;
          const float u = float(rnd(4096)) / 4096.0f, v = float(rnd(4096)) / 4096.0f, far = 1.0f + float(rnd(8000)) / 100.0f;
          differ += vox::skin(id, side, px, py, pz, u, v, far, d, 150.0f, 1.3f) != plain_skin(now, id, side, px, py, pz, u, v, far, d, 150.0f, 1.3f, false);
        }
        ok(differ == 0, "vox_skin: after a picture and its blocks were made anew, the processor's sheets and the chip's table agree (" + std::to_string(differ) + " of 4,000 differ)");
      }
      // far away a field has the shares of the picture's colours, and no direction in which neighbours look alike (specks in a row would point at the horizon). The picture here has a colour for each row.
      {
        uint8_t rows[64];
        for (int i = 0; i < 64; ++i) rows[i] = uint8_t(4 + i / 8);
        vox::set_texture(159, rows);
        int64_t units = 0;
        vox::set_block(120, 159, 159, 512, &units);
        const float down[3] = {0.0f, -1.0f, 0.0f};
        auto at = [&](int bx, int by, int bz) { return vox::skin(120, 0, bx, by, bz, 0.01f, 0.01f, 50.0f, down, 150.0f, 1.2f) & 15; };   // (50 blocks above: a spot is a block or two)
        int count[16] = {}, same_x = 0, same_z = 0, m = 0;
        for (int bz = 0; bz < 512; bz += 4) for (int bx = 0; bx < 512; bx += 4) { const int c = at(bx, 20, bz); ++count[c]; same_x += c == at(bx + 4, 20, bz); same_z += c == at(bx, 20, bz + 4); ++m; }
        bool shares = true;
        for (int c = 4; c < 12; ++c) shares = shares && std::fabs(double(count[c]) / m - 0.125) < 0.04;   // (the second colour takes a few of the main colour's texels far away)
        std::printf("  vox_skin far field: neighbours of one colour %.3f along x, %.3f along z (chance 0.125)\n", double(same_x) / m, double(same_z) / m);
        ok(shares, "vox_skin far field: every colour has its share");
        ok(double(same_x) / m < 0.16 && double(same_z) / m < 0.16, "vox_skin far field: neighbours are alike only by chance, along x and along z");
        // a spot that is cut in four when one comes nearer stays where it was: its corner keeps its colour in every size
        int moved = 0;
        for (int bz = -320; bz < 320; bz += 32) for (int bx = -320; bx < 320; bx += 32) {
          int first = -1;
          for (float up = 12.0f; up < 90.0f; up += 3.0f) { const int c = vox::skin(120, 0, bx, 20, bz, 0.01f, 0.01f, up, down, 150.0f, 1.2f) & 15; if (first < 0) first = c; moved += c != first; }
        }
        ok(moved == 0, "vox_skin far field: a spot stays where it is while its size changes (" + std::to_string(moved) + " moved)");
      }
    }
  }
}

// ---- the map's fourth byte (the top of the ground without liquid, read by the walk passes that start in liquid) ----
// A block that becomes a liquid, or stops being one, changes the fourth byte of every column that holds it: the map must follow (heights_kinds_changed).
void liquid_flip_tests() {
  ok(vox::new_world(96, 40, 96, &U) > 0, "a world for the liquid flip");
  block_setup();
  vox::box(0, 95 | (3 << 8) | (95 << 16), 2, -1, &U, &B);
  for (int i = 0; i < 40; ++i) vox::ball(rnd(96) | ((4 + rnd(12)) << 8) | (rnd(96) << 16), 4 + rnd(10), 4, -1, &U, &B);   // hills of block 4
  vox::box(0, 95 | (9 << 8) | (95 << 16), 9, 0, &U, &B);   // water over the low ground
  relight_all();
  int64_t u;
  vox::heights_sync();
  ok(map_is_live(), "the map before the flip");
  // block 4 turns into a liquid: the hills are water now, the fourth byte of their columns drops to the ground under them
  vox::set_block(4, 0, 0, vox::kFlagLiquid, &u);
  while (!vox::relight(&u)) {}
  vox::heights_sync();
  ok(map_is_live(), "the map follows a block that becomes a liquid (the fourth byte)");
  vox::set_block(4, 0, 0, 0, &u);
  while (!vox::relight(&u)) {}
  vox::heights_sync();
  ok(map_is_live(), "the map follows a block that stops being a liquid");
}

// ---- 160 blocks along the diagonal: a see crosses 64 groups, so a column 100 blocks away on both axes (a Manhattan reach of 200 blocks, past what 48 groups cross) is found ----
void far_diagonal_tests() {
  ok(vox::new_world(256, 24, 256, &U) > 0, "a world for the diagonal look");
  block_setup();
  vox::box(0, 255 | (2 << 8) | (255 << 16), 2, -1, &U, &B);
  const int sg[4][2] = {{1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
  for (const auto& d : sg) vox::box((128 + 100 * d[0] - 1) | (3 << 8) | ((128 + 100 * d[1] - 1) << 16), (128 + 100 * d[0] + 1) | (20 << 8) | ((128 + 100 * d[1] + 1) << 16), 3, -1, &U, &B);
  relight_all();
  vox::heights_sync();
  for (const auto& d : sg) {
    vox::WalkHit h;
    vox::see_far(128.5f, 10.5f, 128.5f, float(d[0]) * 0.70710678f, 0.0f, float(d[1]) * 0.70710678f, 160.0f, 0.0f, &h);
    char nm[96];
    std::snprintf(nm, sizeof nm, "a look of 160 blocks along the diagonal (%d, %d) finds the column 141 blocks away (id %d, far %g)", d[0], d[1], h.id, h.far);
    ok(h.id == 3 && h.far > 138.0f && h.far < 143.0f, nm);
  }
}

// ---- glass and ice (plan_LONG_LAND 5.7) ----
// The processor's second pass (seek) against an exact reference in double: a ray from the air of a world of stone, glass (index 1.5) and ice (1.31) cubes goes cell by cell. The first block it meets
// that is glass, within 10 blocks, bends it at the face it enters and at the face it leaves (Snell: the part along the face grows by the ratio, the part across the face is what is left of a unit
// direction) and throws it back where it cannot get out; farther off, and in every pane after the first, it goes straight on. It ends 48 blocks behind the first pane, at a first block of ice (one
// block deep in it, for the light behind), and on the first cube that is not glass. The cell, the side, the number of blocks entered and the place must be the reference's (float against double: a ray
// along an edge may differ, 1.5% allowed).
struct GRef { bool ice = false; int id = 0, x = 0, y = 0, z = 0, side = 0, panes = 0; double at[3] = {0, 0, 0}, dir[3] = {0, 0, 0}; };
GRef glass_ref(const double f0[3], const double d0[3], double reach, bool throw_back, bool straight_place) {
  GRef g;
  double f[3] = {f0[0], f0[1], f0[2]}, d[3] = {d0[0], d0[1], d0[2]};
  const double l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  for (double& v : d) v /= l;
  const vox::State& S = vox::state();
  int c[3] = {int(std::floor(f[0])), int(std::floor(f[1])), int(std::floor(f[2]))};
  int gin = 0, side = 0, entered = 0;
  bool bent = false;
  double total = 0.0;
  auto hit = [&](int id, const int n[3]) { g.id = id; g.x = n[0]; g.y = n[1]; g.z = n[2]; g.side = side; g.panes = entered; for (int a = 0; a < 3; ++a) { g.at[a] = straight_place ? f0[a] + d0[a] / l * total : f[a]; g.dir[a] = d[a]; } };
  for (int it = 0; it < 400; ++it) {
    // the next face along the ray
    double tn = 1e30; int ax = -1;
    for (int a = 0; a < 3; ++a) {
      if (std::fabs(d[a]) < 1e-12) continue;
      const double edge = double(c[a]) + (d[a] > 0 ? 1.0 : 0.0), t = (edge - f[a]) / d[a];
      if (t < tn) { tn = t; ax = a; }
    }
    if (ax < 0 || total + tn > reach) { g.panes = entered; return g; }
    for (int a = 0; a < 3; ++a) f[a] += d[a] * tn;
    total += tn;
    f[ax] = double(c[ax]) + (d[ax] > 0 ? 1.0 : 0.0);
    const int step = d[ax] > 0 ? 1 : -1;
    int n[3] = {c[0], c[1], c[2]}; n[ax] += step;
    side = ax == 0 ? 1 : (ax == 2 ? 2 : (step > 0 ? 3 : 0));
    if (n[0] < 0 || n[2] < 0 || n[0] >= S.sx || n[2] >= S.sz || n[1] < 0 || n[1] >= S.sy) { g.panes = entered; return g; }
    const int id = vox::cell_id(n[0], n[1], n[2]);
    auto bend = [&](double nn, bool* out) {
      double w[3]; for (int a = 0; a < 3; ++a) w[a] = a == ax ? 0.0 : d[a] * nn;
      const double r = 1.0 - (w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
      if (r <= 0.0) { *out = false; return; }
      *out = true;
      for (int a = 0; a < 3; ++a) d[a] = a == ax ? (d[a] > 0 ? 1.0 : -1.0) * std::sqrt(r) : w[a];
    };
    if (id == gin || (gin != 0 && !bent)) { c[ax] = n[ax]; if (id == gin) continue; gin = 0; }   // on through the air or the block, or out of a pane that did not bend it
    if (gin == 0) {
      if (id == 0) { c[ax] = n[ax]; continue; }
      if (id == 13 && entered == 0) {   // ice first: the look ends a block deep in it
        double keep[3] = {d[0], d[1], d[2]}; bool o; bend(1.0 / 1.31, &o);
        for (int a = 0; a < 3; ++a) { g.at[a] = f[a] + d[a]; g.dir[a] = keep[a]; }
        g.ice = true; g.panes = 1; return g;
      }
      if (id != 12) { hit(id, n); return g; }
      ++entered; gin = id; c[ax] = n[ax]; bent = false;
      if (entered == 1) { reach = std::min(reach, total + 48.0); if (total < 10.0) { bool o; bend(1.0 / 1.5, &o); bent = true; } }
    } else {   // out of the pane that bends
      if (id != 0) { hit(id, n); return g; }
      double keep[3] = {d[0], d[1], d[2]};
      bool out; bend(1.5, &out);
      if (out) { gin = 0; c[ax] = n[ax]; }
      else { for (int a = 0; a < 3; ++a) d[a] = keep[a]; if (throw_back) d[ax] = -d[ax]; else { gin = 0; c[ax] = n[ax]; } }   // control: no throwing back: the ray leaves unbent
    }
  }
  return g;
}
void glass_tests() {
  ok(vox::new_world(40, 28, 40, &U) > 0, "a glass world");
  block_setup();
  vox::set_block(12, 0, 0, 33 << 8, &U);
  vox::set_block(13, 0, 0, 34 << 8, &U);
  vox::box(0, 39 | (3 << 8) | (39 << 16), 2, -1, &U, &B);
  for (int i = 0; i < 260; ++i) {
    const int x = 2 + rnd(34), y = 4 + rnd(14), z = 2 + rnd(34), k = rnd(10);
    const int id = k < 4 ? 12 : (k < 7 ? 13 : 1 + rnd(3));
    vox::box(x | (y << 8) | (z << 16), (x + rnd(4)) | ((y + rnd(3)) << 8) | ((z + rnd(4)) << 16), id, -1, &U, &B);
  }
  relight_all();
  long frozen = 0, ice_bad = 0, more = 0, uv_bad = 0, looks = 0, diff = 0, nohit = 0, through = 0, thrown = 0, place_bad = 0, ctl_back = 0, ctl_place = 0, hit_both = 0;
  for (int i = 0; i < 5000; ++i) {
    float fx, fy, fz;
    do { fx = rf(1.0f, 39.0f); fy = rf(4.0f, 24.0f); fz = rf(1.0f, 39.0f); } while (vox::cell_id(int(fx), int(fy), int(fz)) != 0);
    float dx = rf(-1.0f, 1.0f), dy = rf(-1.0f, 0.6f), dz = rf(-1.0f, 1.0f);
    if (i % 7 == 0) dx = 0.0f; if (i % 11 == 0) dz = 0.0f;
    const float ln = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (ln < 0.1f) continue;
    dx /= ln; dy /= ln; dz /= ln;
    ++looks;
    vox::WalkHit h;
    vox::walk(fx, fy, fz, dx, dy, dz, 200.0f, &h, 0.0f, 48, true);
    const double fd[3] = {fx, fy, fz}, dd[3] = {dx, dy, dz};
    const GRef g = glass_ref(fd, dd, 200.0, true, false);
    const bool same = h.id == g.id && int((h.pane >> 10) & 3u) == std::min(g.panes, 3) && (h.id == 0 || (h.x == g.x && h.y == g.y && h.z == g.z && h.side == g.side));
    if (same && g.ice) { ++frozen; bool okp = (h.pane & 127u) == 13u; for (int a = 0; a < 3; ++a) okp = okp && std::fabs(double(h.at[a]) - g.at[a]) < 2e-3 && std::fabs(double(h.dir[a]) - g.dir[a]) < 1e-5; if (!okp) ++ice_bad; }
    if (!same) { ++diff; if (diff <= 6) std::fprintf(stderr, "glass: ray (%g %g %g) dir (%g %g %g): twin id %d cell %d %d %d side %d panes %u; reference id %d cell %d %d %d side %d panes %d\n", fx, fy, fz, dx, dy, dz, h.id, h.x, h.y, h.z, h.side, (h.pane >> 10) & 3u, g.id, g.x, g.y, g.z, g.side, g.panes); }
    if (g.id == 0) ++nohit; else if (g.panes > 0) ++through;
    if (g.panes > 1) ++more;
    if (same && h.id != 0 && g.panes > 0) {   // u and v are the place's, in the cell (side 1: along z and up; 2: along x and up; else along x and z), as for a hit without panes
      const double qx = g.at[0] - h.x, qy = g.at[1] - h.y, qz = g.at[2] - h.z;
      const double eu = h.side == 1 ? qz : qx, ev = (h.side == 1 || h.side == 2) ? 0.999 - qy : qz;
      if (std::fabs(double(h.u) - std::min(std::max(eu, 0.0), 0.999)) > 0.02 || std::fabs(double(h.v) - std::min(std::max(ev, 0.0), 0.999)) > 0.02) { ++uv_bad; if (uv_bad <= 3) std::fprintf(stderr, "glass: u v %g %g, expected %g %g (side %d)\n", h.u, h.v, eu, ev, h.side); }
    }
    if (same && h.id != 0 && g.panes > 0) { ++hit_both; for (int a = 0; a < 3; ++a) if (std::fabs(double(h.at[a]) - g.at[a]) > 2e-2) { ++place_bad; break; } }
    const GRef nb = glass_ref(fd, dd, 200.0, false, false);
    if (nb.id != g.id || nb.x != g.x || nb.y != g.y || nb.z != g.z || nb.side != g.side) ++ctl_back;
    if (g.id != 0 && g.panes > 0) { const GRef sp = glass_ref(fd, dd, 200.0, true, true); for (int a = 0; a < 3; ++a) if (std::fabs(sp.at[a] - g.at[a]) > 2e-2) { ++ctl_place; break; } }
    (void)thrown;
  }
  std::printf("GLASS_REF %ld looks, %ld through a pane, %ld missed, %ld differ from the exact reference; place off in %ld of %ld; %ld end in ice (%ld wrong), %ld go through more than one pane; controls: thrown-back left out changes %ld looks, place from the look changes %ld\n", looks, through, nohit, diff, place_bad, hit_both, frozen, ice_bad, more, ctl_back, ctl_place);
  ok(frozen > 300 && ice_bad * 1000 <= frozen * 15, "glass: a look at ice ends a block deep in it, with the look's own direction (" + std::to_string(ice_bad) + " of " + std::to_string(frozen) + " wrong)");
  ok(more > 100, "glass: looks through more than one pane (" + std::to_string(more) + ")");
  ok(uv_bad == 0, "glass: the u and v of a hit behind a pane are the place's (" + std::to_string(uv_bad) + " wrong)");
  ok(through > 400, "glass: a tenth of 5,000 looks went through a pane and met something (" + std::to_string(through) + ")");
  ok(diff * 1000 <= looks * 15, "glass: the cell, side and panes equal the exact double reference in 5,000 looks (" + std::to_string(diff) + " differ, at most 1.5%)");
  ok(place_bad * 1000 <= hit_both * 15, "glass: the place of the hit is the reference's (" + std::to_string(place_bad) + " of " + std::to_string(hit_both) + " off by more than 0.02)");
  ok(ctl_back * 100 >= looks, "glass control: a reference without the throwing back differs (" + std::to_string(ctl_back) + " looks)");
  ok(ctl_place * 20 >= through, "glass control: the place worked out from the look (the straight line) differs from the place the pass hands over (" + std::to_string(ctl_place) + " looks)");
  // a flat window: straight on, the look through it is the view without it; slanted, the way out has the direction the way in had
  long flat = 0, same_view = 0, slant = 0, slant_ok = 0;
  ok(vox::new_world(40, 28, 40, &U) > 0, "a window world");
  block_setup();
  vox::set_block(12, 0, 0, 33 << 8, &U);
  vox::set_block(13, 0, 0, 34 << 8, &U);
  vox::box(0, 39 | (3 << 8) | (39 << 16), 2, -1, &U, &B);
  for (int i = 0; i < 40; ++i) vox::set(rnd(38) + 1, 4 + rnd(10), 30 + rnd(8), 1 + rnd(3), &U, &B);   // things behind the window
  vox::box(0 | (4 << 8) | (20 << 16), 39 | (18 << 8) | (20 << 16), 12, -1, &U, &B);   // the window: a wall of glass one block thick, across z
  relight_all();
  for (int i = 0; i < 2000; ++i) {
    const float fx = rf(1.0f, 39.0f), fy = rf(5.0f, 17.0f), fz = rf(2.0f, 18.0f);
    vox::WalkHit a, b;
    vox::walk(fx, fy, fz, 0.0f, 0.0f, 1.0f, 100.0f, &a, 0.0f, 48, true);   // straight on, through the glass
    vox::set(int(fx), 0, 0, 0, &U, &B);   // (nothing: keeps the world as it is)
    // the same ray starting just behind the window, which has no glass in its way
    vox::walk(fx, fy, 21.5f, 0.0f, 0.0f, 1.0f, 100.0f - (21.5f - fz), &b, 0.0f, 48, true);
    ++flat;
    if (a.id == b.id && a.x == b.x && a.y == b.y && a.z == b.z && a.side == b.side && ((a.pane >> 10) & 3u) == 1u) ++same_view;
  }
  for (int i = 0; i < 4000; ++i) {
    const float fx = rf(8.0f, 32.0f), fy = rf(6.0f, 16.0f), fz = rf(2.0f, 18.0f);
    float dx = rf(-0.5f, 0.5f), dy = rf(-0.3f, 0.3f), dz = 1.0f;
    const float ln = std::sqrt(dx * dx + dy * dy + dz * dz); dx /= ln; dy /= ln; dz /= ln;
    vox::WalkHit a;
    vox::walk(fx, fy, fz, dx, dy, dz, 100.0f, &a, 0.0f, 48, true);
    if (a.id == 0 || ((a.pane >> 10) & 3u) != 1u) continue;
    ++slant;
    if (std::fabs(a.dir[0] - dx) < 1e-3f && std::fabs(a.dir[1] - dy) < 1e-3f && std::fabs(a.dir[2] - dz) < 1e-3f) ++slant_ok;
  }
  std::printf("GLASS_WINDOW straight on: %ld of %ld looks equal the view without the window; slanted: %ld of %ld leave with the direction they came in\n", same_view, flat, slant_ok, slant);
  ok(same_view * 100 >= flat * 97, "glass: a look straight through a flat window equals the view without it (" + std::to_string(same_view) + " of " + std::to_string(flat) + ")");
  ok(slant > 500 && slant_ok * 100 >= slant * 98, "glass: slanted through a flat window the way out has the direction of the way in (" + std::to_string(slant_ok) + " of " + std::to_string(slant) + ")");
}

// The frame of a pane must not vanish with distance (it is the rule of built things: e_vox_built / built_texel, asked by the walk and by vox_skin): a wall of framed glass looked at from 3 to 45 blocks, pixel by pixel as the screen does (160 wide, the default
// focal length). Near, the picture's own texels are the frame. Farther off the pixel that holds a block's edge is frame as long as a block is three or more pixels wide, and the panes between stay
// clear; beyond that the lines lie round 2 x 2 blocks. Before the rule the frame was tested only while a texel was a pixel wide: from 12 blocks on a wall of glass had no frame at all.
// And the pane word of ice: an outer edge is marked, an edge between two blocks of ice is not; the top row; the texel's colour near by.
void glass_frame_tests() {
  ok(vox::new_world(48, 28, 80, &U) > 0, "a frame world");
  block_setup();
  uint8_t pane[64];
  for (int i = 0; i < 64; ++i) pane[i] = (i < 8 || i >= 56 || i % 8 == 0 || i % 8 == 7) ? 6 : 255;
  vox::set_texture(2, pane);
  vox::set_block(14, 2, 2, vox::kFlagHoles | (33 << 8), &U);
  vox::set_block(13, 0, 0, 34 << 8, &U);
  vox::box(0, 47 | (3 << 8) | (79 << 16), 2, -1, &U, &B);
  vox::box(4 | (4 << 8) | (60 << 16), 43 | (23 << 8) | (60 << 16), 14, -1, &U, &B);   // the wall of glass across z = 60
  vox::box(0 | (4 << 8) | (66 << 16), 47 | (27 << 8) | (66 << 16), 1, -1, &U, &B);    // a wall of stone behind it
  relight_all();
  const float pix = 2.0f / float(vox::kFocal);
  for (const int D : {3, 6, 12, 25, 34, 45}) {   // (the camera is the default one: it looks along +z, as these rays do)
    const float ex = 24.37f, ey = 14.41f, ez = 60.0f - float(D);
    long glass = 0, frame = 0, edges = 0, edge_frame = 0, bad_hit = 0;
    for (int py = 40; py < 104; py += 3) {
      std::vector<int> isf(160, -1); std::vector<float> wx(160, 0.0f);
      for (int pxl = 0; pxl < 160; ++pxl) {
        float dx = (float(pxl) + 0.5f - 80.0f) * pix, dy = (71.5f - float(py)) * pix, dz = 1.0f;
        const float ln = std::sqrt(dx * dx + dy * dy + dz * dz); dx /= ln; dy /= ln; dz /= ln;
        const float t = float(D) / dz, hx = ex + dx * t, hy = ey + dy * t;
        if (hx < 4.6f || hx > 43.4f || hy < 4.6f || hy > 23.4f) continue;   // (the wall's own rim is left out)
        vox::WalkHit h;
        vox::walk(ex, ey, ez, dx, dy, dz, 200.0f, &h, 0.0f, 48, true);
        ++glass; wx[pxl] = hx;
        const bool f = h.id == 14 && h.z == 60;
        if (!f && !((h.id == 1 || h.id == 2) && ((h.pane >> 10) & 3u) == 1u)) { ++bad_hit; if (bad_hit <= 4) std::fprintf(stderr, "frame: odd hit at %d blocks, pixel %d %d: id %d cell %d %d %d side %d far %g pane %x\n", D, pxl, py, h.id, h.x, h.y, h.z, h.side, h.far, h.pane); }
        isf[pxl] = f ? 1 : 0; frame += f;
      }
      for (int pxl = 0; pxl + 1 < 160; ++pxl) {   // a block's edge between two pixels' places: one of the two is frame
        if (isf[pxl] < 0 || isf[pxl + 1] < 0 || std::floor(wx[pxl]) == std::floor(wx[pxl + 1])) continue;
        ++edges; edge_frame += (isf[pxl] == 1 || isf[pxl + 1] == 1);
      }
    }
    const float bpx = 1.0f / (float(D) * pix);   // how many pixels wide a block is
    std::printf("GLASS_FRAME at %d blocks (a block is %.1f px): %ld of %ld pixels of the wall are frame; %ld of %ld edges of blocks have a frame pixel; %ld odd hits\n", D, bpx, frame, glass, edge_frame, edges, bad_hit);
    ok(glass > 300 && bad_hit == 0, "frame at " + std::to_string(D) + " blocks: every look at the wall ends on the frame or, through one pane, on the stone or the ground behind (" + std::to_string(bad_hit) + " odd of " + std::to_string(glass) + ")");
    if (bpx >= 3.0f) ok(edges > 20 && edge_frame * 100 >= edges * 97, "frame at " + std::to_string(D) + " blocks: the edges of the blocks have a line (" + std::to_string(edge_frame) + " of " + std::to_string(edges) + ")");
    else ok(edge_frame * 10 >= edges * 3, "frame at " + std::to_string(D) + " blocks (a block under three pixels): lines lie round groups of blocks (" + std::to_string(edge_frame) + " of " + std::to_string(edges) + " edges)");
    ok(frame * 100 >= glass * 12 && frame * 100 <= glass * 80, "frame at " + std::to_string(D) + " blocks: lines, not a closed wall and not nothing (" + std::to_string(frame) + " of " + std::to_string(glass) + " pixels)");
  }
  // ice: four blocks in a row, two high, at z = 50
  vox::box(10 | (4 << 8) | (50 << 16), 13 | (5 << 8) | (50 << 16), 13, -1, &U, &B);
  relight_all();
  auto word = [&](float x, float y, float z) { vox::WalkHit h; vox::walk(x, y, z, 0.0f, 0.0f, 1.0f, 100.0f, &h, 0.0f, 48, true); return h.pane; };
  for (const float z : {47.0f, 20.0f}) {
    const std::string at = z > 40.0f ? "near" : "far off";
    const unsigned inner = word(12.03f, 4.5f, z), outer = word(10.03f, 4.5f, z), upper = word(11.5f, 5.97f, z), lower = word(11.5f, 4.5f, z);
    ok((inner & 127u) == 13u && ((inner >> 10) & 3u) == 1u, "ice " + at + ": the look goes through one block of ice");
    ok((inner >> 21 & 1u) == 0u, "ice " + at + ": an edge between two blocks of ice is no outer edge");
    ok((outer >> 21 & 1u) == 1u, "ice " + at + ": the edge beside the air is an outer edge");
    ok((upper >> 21 & 1u) == 1u && (upper >> 27 & 1u) == 1u, "ice " + at + ": the upper edge of the top row is an outer edge of the top row");
    ok((lower >> 21 & 1u) == 0u && (lower >> 27 & 1u) == 0u, "ice " + at + ": the middle of the lower row is neither");
    ok(((inner >> 26) & 1u) == (z > 40.0f ? 1u : 0u), "ice " + at + ": the word says whether a texel is at least a pixel wide");
    if (z > 40.0f) ok(((inner >> 22) & 15u) == unsigned(vox::state().tex[0][(7 - 4) * 8 + 0] & 15), "ice near: the word holds the colour of the picture's texel (" + std::to_string((inner >> 22) & 15u) + ")");
  }
}

int main(int argc, char** argv) {
  std::string repo;
  for (int i = 1; i + 1 < argc; ++i) if (std::string(argv[i]) == "--repo") repo = argv[i + 1];
  prelude_tests(repo);
  packing_test();
  walk_tests(repo);
  room_tests();
  corridor_tests();
  island_tests(repo);
  light_tests();
  map_tests();
  cross_tests();
  skin_tests(repo);
  look_tests();
  liquid_flip_tests();   // (last: the earlier tests draw their random numbers in the same order as before)
  far_diagonal_tests();
  glass_tests();
  glass_frame_tests();
  if (g_fails) { std::fprintf(stderr, "shader_core_vox_test: FAIL (%d of %d checks)\n", g_fails, g_checks); return 1; }
  std::printf("shader_core_vox_test: PASS (%d checks, 0 failed)\n", g_checks);
  return 0;
}
