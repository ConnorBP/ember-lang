// shader_core_vox_test: the block world as a shader sees it, in the core and without GL (docs/planning/plan_GPU_SHADERS.md 7.3).
//   - the map of heights after every kind of change equals one made from nothing, and what the planner sends to three copies makes the
//     same map and the same cells in each (a copy is "ready" only then); controls: one writer that does not stamp, one wrong byte
// Prints "shader_core_vox_test: PASS" on success.
#include <algorithm>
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
    }
  for (int gx = 0; gx < 64; ++gx)
    for (int gz = 0; gz < 64; ++gz) {
      int r = 0, g = 0, k = 255;
      for (int dx = 0; dx < 4; ++dx)
        for (int dz = 0; dz < 4; ++dz) {
          const uint8_t* t = &m[(size_t(gx * 4 + dx) * vox::kMapW + gz * 4 + dz) * 4];
          r = std::max<int>(r, t[0]); g = std::max<int>(g, t[1]); k = std::min<int>(k, t[2]);
        }
      uint8_t* t = &m[(size_t(256 + gx) * vox::kMapW + gz) * 4];
      t[0] = uint8_t(r); t[1] = uint8_t(g); t[2] = uint8_t(k);
    }
  return m;
}

bool map_is_live() {
  const std::vector<uint8_t> ref = reference_map();
  const uint8_t* live = ec_vox_heights();
  const uint8_t* tops = ec_vox_tops();
  for (size_t i = 0; i < size_t(vox::kMapW) * vox::kMapH; ++i)
    if (tops[i] != live[i * 4]) return false;   // u_vt is byte r of u_vh
  return std::memcmp(ref.data(), live, ref.size()) == 0;
}

// A host's three copies, carried out from the planner's ops exactly as a GPU host does.
struct Copies {
  std::vector<uint8_t> cells[3], map[3], tops[3];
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
      if (kind == 0) { cells[c].assign(size_t(len) * 2048, 0); map[c].assign(size_t(vox::kMapW) * vox::kMapH * 4, 0); tops[c].assign(size_t(vox::kMapW) * vox::kMapH, 0); made[c] = true; }
      else if (kind == 1) { ok(made[c] && r + len <= rows, "cell upload inside a made copy"); std::memcpy(&cells[c][size_t(r) * 2048], cp + size_t(r) * 2048, size_t(len) * 2048); bytes += len * 2048; }
      else if (kind == 2) { ok(made[c] && r + len <= vox::kMapH, "map upload inside a made copy"); std::memcpy(&map[c][size_t(r) * 1024], hp + size_t(r) * 1024, size_t(len) * 1024); std::memcpy(&tops[c][size_t(r) * 256], ec_vox_tops() + size_t(r) * 256, size_t(len) * 256); bytes += len * 1280; ++map_calls; map_bytes += len * 1280; }
      else ok(false, "an op of a kind that does not exist");
    }
  }
  // the copy to draw from is complete: its cells and its map are the core's
  bool complete(int c) const {
    if (c < 0 || !made[c]) return false;
    const int rows = ec_vox_info(5);
    return std::memcmp(cells[c].data(), ec_vox_cells(), size_t(rows) * 2048) == 0 && std::memcmp(map[c].data(), ec_vox_heights(), map[c].size()) == 0 && std::memcmp(tops[c].data(), ec_vox_tops(), tops[c].size()) == 0;
  }
};

void settle(Copies& cp, const std::string& what) {   // plan until the planner says a copy is ready
  cp.run(65536);
  for (int i = 0; i < 4000 && !ec_vox_info(8); ++i) cp.run(65536);
  ok(ec_vox_info(8) == 1, "the planner settles: " + what);
  ok(cp.complete(ec_vox_info(7)), "a copy reported ready equals the core cells and map: " + what);
}

int64_t U;
bool B;
void block_setup() {
  int64_t u;
  for (int id = 1; id < 12; ++id) vox::set_block(id, 0, 0, id == 9 ? vox::kFlagLiquid : (id == 10 ? vox::kFlagGlow | (8 << vox::kFlagEmitShift) : 0), &u);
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

  // one dug block: at most two map rows (the column's and its group's) per copy
  ok(vox::new_world(256, 64, 256, &U) > 0, "a full world");
  block_setup();
  vox::box(0, 255 | (9 << 8) | (255 << 16), 2, -1, &U, &B);
  { int64_t u; while (!vox::relight(&u)) {} }
  settle(cp, "a flat full world");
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
}  // namespace

int main() {
  map_tests();
  if (g_fails) { std::fprintf(stderr, "shader_core_vox_test: FAIL (%d of %d checks)\n", g_fails, g_checks); return 1; }
  std::printf("shader_core_vox_test: PASS (%d checks, 0 failed)\n", g_checks);
  return 0;
}
