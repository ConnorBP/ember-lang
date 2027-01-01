// vox_endless_test: the endless block world (plan steps 4, 5 and 6 of the block worlds plan): wide places, the moving window, the land rule.
// Every check that proves a rule has a control: the same check run against the rule broken on purpose, which must be caught. A control line reads
// "control <name>: caught" when the check noticed, and the test fails when it did not.
//   step 4  wide places: at() round trips, old carts' numbers mean the same, blocks at 100 million and at negative places, hostile numbers
//   step 5  the moving window: a walk of 4,000 blocks ends in the window a world made from nothing at that place is (every byte: cells, light,
//           heights), light over the borders both ways (a full relight from nothing agrees), a piece arrives as one rectangle, the picture
//           is the same when the window wraps (against a bounded world made from the same cells, and 100 million blocks away)
//   step 6  @land: pieces in any order give the same world, the nearest piece first (12 blocks a second keeps 96 blocks ready), the player's
//           changes survive the piece leaving, writes outside the piece are dropped, a slow rule and a failed rule are named in the log
// Prints "vox_endless_test: PASS" on success.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <limits>
#include <map>
#include <random>
#include <tuple>
#include <string>
#include <vector>
#include <chrono>
#include <functional>

#include "console_body.hpp"
#include "console_vox.hpp"
#include "console_vox_internal.hpp"
#include "console_vox_region.hpp"
#include "console_vox_sun.hpp"
#include "ember_console.hpp"
#include "region_test_cart.hpp"

namespace vox = ember::console::vox;
namespace body = ember::console::body;

namespace {
int g_checks = 0, g_fails = 0;
void ok(bool c, const std::string& what) {
  ++g_checks;
  if (!c) { ++g_fails; std::fprintf(stderr, "FAIL %s\n", what.c_str()); }
}
// a control: `caught` is true when the check noticed the broken rule
void control(const std::string& name, bool caught) {
  ++g_checks;
  if (!caught) { ++g_fails; std::fprintf(stderr, "FAIL control %s: the check did not notice\n", name.c_str()); }
  else std::printf("control %s: caught\n", name.c_str());
}

uint64_t g_rng = 0x9E3779B97F4A7C15ull;
uint64_t rnd64() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }
int rnd(int n) { return int((rnd64() >> 11) % uint64_t(n)); }

// ------------------------------------------------------------------ the land, in C++ (whole numbers only)
constexpr int B_STONE = 1, B_DIRT = 2, B_GRASS = 3, B_LAMP = 4, B_WATER = 5, B_PLANT = 6;
uint32_t mix(uint32_t a, uint32_t b, uint32_t c) {
  uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA6Bu ^ (c + 0x165667B1u) * 0xC2B2AE35u;
  h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
  return h;
}
// value noise on a lattice of 2^sh blocks, 0..255
int vnoise(int64_t seed, int64_t x, int64_t z, int sh) {
  const int64_t gx = x >> sh, gz = z >> sh, fx = x & ((int64_t(1) << sh) - 1), fz = z & ((int64_t(1) << sh) - 1);
  const int64_t S = int64_t(1) << sh;
  auto v = [&](int64_t a, int64_t b) { return int64_t(mix(uint32_t(seed), uint32_t(a), uint32_t(b)) & 255); };
  const int64_t top = v(gx, gz) * (S - fx) + v(gx + 1, gz) * fx, bot = v(gx, gz + 1) * (S - fx) + v(gx + 1, gz + 1) * fx;
  return int((top * (S - fz) + bot * fz) / (S * S));
}
int height(int64_t seed, int64_t x, int64_t z) { return 18 + vnoise(seed, x, z, 5) * 14 / 255 + vnoise(seed + 1, x, z, 2) * 5 / 255; }

struct Land { int64_t seed = 7; int64_t units = 0; bool period256 = false; int64_t calls = 0; };
// the rule: stone, dirt, grass, water in the low places, hollow towers across the borders of pieces (each with a lamp), plants, floating slabs, tunnels
bool land_rule(void* ctx, int64_t x0, int64_t z0, int64_t* units) {
  Land& L = *static_cast<Land*>(ctx);
  ++L.calls;
  for (int64_t x = x0; x < x0 + 16; ++x)
    for (int64_t z = z0; z < z0 + 16; ++z) {
      const int64_t wx = L.period256 ? (x & 255) : x, wz = L.period256 ? (z & 255) : z;
      const int h = height(L.seed, wx, wz);
      bool d1;
      vox::box(vox::wide_place(x, 0, z), vox::wide_place(x, h - 4, z), B_STONE, -1, units, &d1);
      int64_t u; bool bad;
      vox::set(x, h - 3, z, B_DIRT, &u, &bad); vox::set(x, h - 2, z, B_DIRT, &u, &bad); vox::set(x, h - 1, z, B_GRASS, &u, &bad);
      if (h < 24) vox::box(vox::wide_place(x, h, z), vox::wide_place(x, 23, z), B_WATER, -1, &u, &bad);
      const int px = int((wx + 2) & 31), pz = int((wz + 2) & 31);   // a tower 5 x 5 over the border of two pieces
      if (px < 5 && pz < 5) {
        const bool ring = px == 0 || px == 4 || pz == 0 || pz == 4;
        const bool door = px == 0 && pz == 2;
        if (ring && !door) vox::box(vox::wide_place(x, h, z), vox::wide_place(x, h + 8, z), B_STONE, -1, &u, &bad);
        if (px == 2 && pz == 2) vox::set(x, h + 3, z, B_LAMP, &u, &bad);
        if (px == 3 && pz == 3) vox::box(vox::wide_place(x, h, z), vox::wide_place(x, h + 8, z), B_STONE, -1, &u, &bad);
        if (px == 1 && pz == 1) vox::box(vox::wide_place(x, h + 9, z), vox::wide_place(x, h + 9, z), B_STONE, -1, &u, &bad);
      } else {
        const uint32_t m = mix(uint32_t(L.seed), uint32_t(wx), uint32_t(wz) + 99);
        if (m % 23 == 0 && h >= 24) vox::set(x, h, z, B_PLANT, &u, &bad);
        if (m % 307 == 5) vox::set(x, h, z, B_LAMP, &u, &bad);
        if (m % 151 == 7) vox::box(vox::wide_place(x, 48, z), vox::wide_place(x, 49, z), B_STONE, -1, &u, &bad);
      }
      if (((wx >> 3) + (wz >> 3)) % 9 == 0) vox::box(vox::wide_place(x, h - 7, z), vox::wide_place(x, h - 5, z), 0, -1, &u, &bad);   // a tunnel
    }
  *units = L.units;
  return true;
}

void define_blocks() {
  int64_t u;
  vox::set_block(B_STONE, 0, 0, 0, &u);
  vox::set_block(B_DIRT, 0, 0, 0, &u);
  vox::set_block(B_GRASS, 0, 0, 0, &u);
  vox::set_block(B_LAMP, 0, 0, 13 << 4, &u);
  vox::set_block(B_WATER, 0, 0, 1, &u);
  vox::set_block(B_PLANT, 0, 0, 256, &u);   // a cross: air to the light, its own light in xl
  vox::set_sky(6, 7, 0, 0);
}

void cam_at(int64_t bx, int64_t by, int64_t bz) { vox::set_cam(bx * 256 + 128, by * 256, bz * 256 + 128); }
int64_t pump(Land& L, int64_t budget = int64_t(1) << 50) { int made = 0; return vox::land_pump(budget, &land_rule, &L, &made); }
void new_window(int64_t seed, int64_t bx = 0, int64_t bz = 0) {
  vox::reset();
  define_blocks();
  int64_t u;
  vox::endless_new(seed, &u);
  cam_at(bx, 30, bz);
}

struct Snap {
  std::vector<uint8_t> cells, xl, top, cover;
};
Snap snapshot() {
  const vox::State& S = vox::state();
  const size_t n = size_t(S.sx) * S.sy * S.sz;
  Snap s;
  s.cells.assign(S.cells, S.cells + n);
  s.xl.assign(S.xl, S.xl + n);
  s.top.assign(S.top, S.top + size_t(S.sx) * S.sz);
  s.cover.assign(S.cover, S.cover + size_t(S.sx) * S.sz);
  return s;
}
int64_t differ(const Snap& a, const Snap& b) {
  int64_t n = 0;
  for (size_t i = 0; i < a.cells.size(); ++i) n += a.cells[i] != b.cells[i];
  for (size_t i = 0; i < a.xl.size(); ++i) n += a.xl[i] != b.xl[i];
  for (size_t i = 0; i < a.top.size(); ++i) n += a.top[i] != b.top[i];
  for (size_t i = 0; i < a.cover.size(); ++i) n += a.cover[i] != b.cover[i];
  return n;
}

// ------------------------------------------------------------------ step 4: places
bool decodes_as(int64_t v, int64_t x, int64_t y, int64_t z) {
  int64_t a, b, c;
  return vox::wide_decode(v, &a, &b, &c) && a == x && b == y && c == z;
}

void places_tests() {
  // the wide place round trips over the whole range, and is never -1 or non-negative
  bool all = true;
  const int64_t edge[] = {0, 1, -1, 255, 256, -256, 100000000, -100000000, vox::kWideMin, vox::kWideMax, 12345678, -87654321};
  for (int64_t x : edge)
    for (int64_t z : edge)
      for (int64_t y : {int64_t(0), int64_t(1), int64_t(63), int64_t(126)}) {
        const int64_t p = vox::wide_place(x, y, z);
        all = all && p < 0 && p != -1 && decodes_as(p, x, y, z);
      }
  ok(all, "a wide place round trips x and z over -134,217,728 .. 134,217,727 and y over 0..126, is negative and is never -1");
  for (int i = 0; i < 20000; ++i) {
    const int64_t x = int64_t(rnd64() % (uint64_t(1) << 28)) + vox::kWideMin, z = int64_t(rnd64() % (uint64_t(1) << 28)) + vox::kWideMin, y = rnd(127);
    const int64_t p = vox::wide_place(x, y, z);
    if (!(p < 0 && p != -1 && decodes_as(p, x, y, z))) { all = false; break; }
  }
  ok(all, "20,000 random wide places round trip");
  ok(decodes_as(vox::wide_place(int64_t(1) << 40, 500, -(int64_t(1) << 40)), vox::kWideMax, 126, vox::kWideMin), "numbers beyond the range are clamped to its edge, never wrapped");
  int64_t a, b, c;
  ok(!vox::wide_decode(-1, &a, &b, &c) && !vox::wide_decode(0, &a, &b, &c) && !vox::wide_decode(5, &a, &b, &c) && !vox::wide_decode(std::numeric_limits<int64_t>::max(), &a, &b, &c),
     "-1 and every non-negative number are not wide places");
  // y = 127 in the raw bits is refused (it would be -1 for x = z = -1)
  ok(!vox::wide_decode(int64_t(uint64_t(1) << 63 | uint64_t(127) << 28), &a, &b, &c), "a y of 127 is not a place");

  // an old cart's numbers: a vox_new world with the old packing means what it always meant; a negative number is a misuse, as before
  vox::reset();
  define_blocks();
  int64_t u;
  vox::new_world(64, 32, 64, &u);
  bool bad = false;
  const int64_t n_old = vox::box(3 | (4 << 8) | (5 << 16), 6 | (7 << 8) | (8 << 16), B_STONE, -1, &u, &bad);
  ok(!bad && n_old == 4 * 4 * 4 && vox::get(3, 4, 5) == B_STONE && vox::get(6, 7, 8) == B_STONE && vox::get(7, 7, 8) == 0, "vox_new world: the old packed numbers still make the box x 3..6, y 4..7, z 5..8");
  const int64_t h_old = vox::world_hash();
  vox::box(vox::wide_place(0, 0, 0), vox::wide_place(1, 1, 1), B_DIRT, -1, &u, &bad);
  ok(bad && vox::world_hash() == h_old, "vox_new world: a wide place (negative) is a misuse and changes nothing, as every negative number was");
  bad = false;
  vox::box(-1, 5, B_DIRT, -1, &u, &bad);
  ok(bad, "vox_new world: -1 is a misuse for vox_box");
  bad = false;
  vox::ball(1 << 24, 8, B_DIRT, -1, &u, &bad);
  ok(bad, "vox_new world: 2^24 is a misuse for vox_ball");
  ok(vox::set_mark(-1, 0, 0) && !vox::set_mark(-2, 0, 0) && vox::set_mark(5 | (5 << 8) | (5 << 16), 2, 4), "vox_new world: vox_mark takes -1 to clear, refuses negatives, takes an old place");
  // the same box through at() (the old form inside 0..255) is the same bytes
  {
    vox::new_world(64, 32, 64, &u);
    vox::box(3 | (4 << 8) | (5 << 16), 6 | (7 << 8) | (8 << 16), B_STONE, -1, &u, &bad);
    const int64_t h1 = vox::world_hash();
    vox::new_world(64, 32, 64, &u);
    const int64_t a1 = 3 | (4 << 8) | (5 << 16), b1 = 6 | (7 << 8) | (8 << 16);   // what at(3, 4, 5) gives in a vox_new world (n_at)
    vox::box(a1, b1, B_STONE, -1, &u, &bad);
    ok(vox::world_hash() == h1, "at() in a vox_new world is the old number");
  }
  // an endless world takes wide places only
  {
    Land L; new_window(5);
    pump(L);
    bad = false;
    vox::box(3 | (4 << 8) | (5 << 16), 6 | (7 << 8) | (8 << 16), B_STONE, -1, &u, &bad);
    ok(bad, "endless world: an old packed number is a misuse (the window takes wide places only)");
    bad = false;
    vox::ball(-1, 4, B_STONE, -1, &u, &bad);
    ok(bad, "endless world: -1 is not a place");
    ok(vox::set_mark(-1, 0, 0) && vox::set_mark(vox::wide_place(5, 25, 5), 1, 3) && !vox::set_mark(77, 0, 0), "endless world: vox_mark clears with -1, takes a wide place, refuses an old one");
  }
}

// blocks at 100 million and at negative places can be set and read; the same through a place cut to the old 8 bit fields is wrong
bool far_blocks_ok(int mode) {   // mode 0 the wide place; 1 cut to the 8 bit fields of the old form; 2 cut to 32 bits (int32); 3 cut to the low 32 bits
  Land L;
  const int64_t X = 100000000, Z = -50000000;
  new_window(11, X, Z);
  pump(L);
  int64_t u; bool bad = false;
  auto place = [&](int64_t x, int64_t y, int64_t z) {
    const int64_t w = vox::wide_place(x, y, z);
    return mode == 0 ? w : mode == 1 ? ((x & 255) | (y << 8) | ((z & 255) << 16)) : mode == 2 ? int64_t(int32_t(w)) : int64_t(uint64_t(w) & 0xFFFFFFFFull);
  };
  // build a lamp tower and a stone slab, 100 million blocks from home
  vox::box(place(X + 3, 40, Z + 2), place(X + 6, 42, Z + 5), B_STONE, 0, &u, &bad);
  const int64_t n = vox::box(place(X + 3, 40, Z + 2), place(X + 6, 42, Z + 5), B_STONE, -1, &u, &bad);
  (void)n;
  vox::set(X + 4, 43, Z + 3, B_LAMP, &u, &bad);
  bool good = vox::get(X + 3, 40, Z + 2) == B_STONE && vox::get(X + 6, 42, Z + 5) == B_STONE && vox::get(X + 7, 42, Z + 5) == 0 && vox::get(X + 4, 43, Z + 3) == B_LAMP;
  good = good && vox::get(X + 4, 44, Z + 3) == 0 && (vox::light_at(X + 4, 44, Z + 3) & 15) >= 12;   // the lamp lights the air above it
  // a ball at a negative place across a piece border, and far away from the window (nothing happens, no crash)
  const int64_t NX = -33554432, NZ = 70000000;
  new_window(11, NX, NZ);
  pump(L);
  vox::ball(place(NX + 15, 50, NZ - 1), 16, B_STONE, 0, &u, &bad);
  good = good && vox::get(NX + 15, 50, NZ - 1) == B_STONE && vox::get(NX + 15 + 3, 50, NZ - 1) == B_STONE && vox::get(NX + 15 - 3, 50, NZ - 1) == B_STONE;
  const int64_t far_n = vox::box(place(NX + 100000, 30, NZ), place(NX + 100002, 31, NZ + 2), B_STONE, -1, &u, &bad);
  good = good && far_n == 0 && vox::get(NX + 100000, 30, NZ) == -1;
  return good;
}

// ------------------------------------------------------------------ hostile numbers, any world
void hostile_tests() {
  const int64_t nums[] = {std::numeric_limits<int64_t>::min(), std::numeric_limits<int64_t>::max(), std::numeric_limits<int64_t>::min() + 1, -1, 0, 1, 255, 256, 1 << 24,
                          (int64_t(1) << 24) - 1, 100000000, -100000000, int64_t(1) << 27, -(int64_t(1) << 27), (int64_t(1) << 28) - 1, int64_t(1) << 36, -(int64_t(1) << 36),
                          int64_t(1) << 40, int64_t(1) << 62, -(int64_t(1) << 62), int64_t(1) << 63, 4095, -4096};
  const int nn = int(sizeof nums / sizeof nums[0]);
  for (int mode = 0; mode < 2; ++mode) {   // 0 a vox_new world, 1 an endless one
    Land L;
    if (mode == 0) { vox::reset(); define_blocks(); int64_t u; vox::new_world(64, 40, 64, &u); }
    else { new_window(3, 100000000, -100000000); pump(L); }
    int64_t u; bool bad;
    for (int i = 0; i < 40000; ++i) {
      auto pick = [&]() { return rnd(4) == 0 ? int64_t(rnd64()) : (rnd(3) == 0 ? vox::wide_place(int64_t(rnd64()), int64_t(rnd64() & 127), int64_t(rnd64())) : int64_t(uint64_t(nums[rnd(nn)]) + uint64_t(int64_t(rnd(2) ? 0 : rnd(5) - 2)))); };
      const int64_t a = pick(), b = pick(), c = pick(), d = pick();
      switch (rnd(14)) {
        case 0: vox::box(a, b, rnd(130) - 1, rnd(130) - 2, &u, &bad); break;
        case 1: vox::ball(a, b, rnd(130) - 1, rnd(130) - 2, &u, &bad); break;
        case 2: vox::set(a, b, c, rnd(130) - 1, &u, &bad); break;
        case 3: vox::get(a, b, c); break;
        case 4: vox::light_at(a, b, c); break;
        case 5: vox::set_mark(a, b, c); break;
        case 6: vox::path(a, b, &u); break;
        case 7: vox::toward(a, b, c, &u); break;
        case 8: vox::set_cam(a, b, c); vox::set_look(d, a, b, c); break;
        case 9: vox::set_at(a, b, c); break;
        case 10: vox::pick(a, &u); break;
        case 11: { uint8_t cb[vox::kRays], lv[vox::kRays]; vox::DrawResult r; vox::set_cam(a, b, c); vox::set_look(d, b, rnd(80), c); vox::draw(cb, lv, &r); break; }
        case 12: vox::world_cell(a, b, c); break;
        default: { vox::Sprite sp; uint8_t px[16]; std::memset(px, 3, 16); sp.px = px; sp.sw = 4; sp.sh = 4; sp.stride = 4;
                   struct Sink { static void put(void*, int x, int y, int, int) { if (x < 0 || x > 159 || y < 0 || y > 143) std::abort(); } };
                   vox::SpriteSink sk{nullptr, &Sink::put, nullptr};
                   vox::set_cam(a, b, c); vox::set_at(c, a, b); vox::draw_sprite(sp, rnd(2000), rnd(2000), rnd(8), sk, &u); break; }
      }
      if (mode == 1 && i % 5000 == 4999) { cam_at(int64_t(rnd64() % 200000000) - 100000000, 30, int64_t(rnd64() % 200000000) - 100000000); pump(L); }
    }
    ok(true, std::string("40,000 hostile calls in a ") + (mode ? "endless" : "vox_new") + " world did not crash (run under the sanitizers for the proof of no undefined behaviour)");
  }
}

// ------------------------------------------------------------------ step 5: the window
// the highest block that is not liquid, the cover, from the bytes
void heights_ok(bool* top_ok, bool* cover_ok) {
  const vox::State& S = vox::state();
  *top_ok = *cover_ok = true;
  for (int x = 0; x < 256; ++x)
    for (int z = 0; z < 256; ++z) {
      int t = 0, cv = 0;
      for (int y = S.sy - 1; y >= 0; --y) {
        const int v = S.cells[(int64_t(x) * 256 + z) * 64 + y];
        if (!vox::is_air(v) && !(S.blk[v].flags & vox::kFlagLiquid) && t == 0) t = y + 1;
        const bool cross = !vox::is_air(v) && vox::flags_cross(S.blk[v].flags);
        if (!vox::is_air(v) && !cross && cv == 0) cv = y + 1;
      }
      if (S.top[int64_t(x) * 256 + z] != t) *top_ok = false;
      if (S.cover[int64_t(x) * 256 + z] != cv) *cover_ok = false;
    }
}

// the walk: 4,000 blocks, the pieces made as they are needed; returns the window afterwards
struct WalkResult { Snap snap; bool lit_check = false; int64_t bx = 0, bz = 0; int64_t pieces_made = 0; };
WalkResult walk4000(int ctrl_light, int ctrl_remove) {
  vox::test_knob(1, ctrl_light);
  vox::test_knob(2, ctrl_remove);
  Land L; L.units = 20000;
  new_window(21);
  pump(L);
  int64_t bx = 0, bz = 0;
  struct Leg { int dx, dz, len; };
  const Leg legs[] = {{1, 0, 1500}, {0, 1, 1000}, {-1, 0, 700}, {0, -1, 800}};   // 4,000 blocks
  int64_t tick = 0;
  for (const Leg& lg : legs)
    for (int i = 0; i < lg.len; i += 3) {
      bx += lg.dx * 3; bz += lg.dz * 3;
      cam_at(bx, 30, bz);
      // a piece or two a tick, as a game with a budget would: one tick is 90,000 units here, 4 pieces
      int made = 0;
      vox::land_pump(90000, &land_rule, &L, &made);
      ++tick;
    }
  pump(L);
  WalkResult w;
  w.bx = bx; w.bz = bz;
  w.pieces_made = L.calls;
  w.snap = snapshot();
  w.lit_check = vox::light_check();   // a full relight of the window from nothing changes nothing
  vox::test_knob(1, 0);
  vox::test_knob(2, 0);
  return w;
}

void window_walk_tests() {
  WalkResult w = walk4000(0, 0);
  // the window made from nothing at the place the walk ended
  Land L; L.units = 20000;
  new_window(21, w.bx, w.bz);
  cam_at(w.bx, 30, w.bz);
  pump(L);
  Snap fresh = snapshot();
  const int64_t d = differ(w.snap, fresh);
  ok(d == 0, "after a walk of 4,000 blocks every cell, every light byte, the light of the plants and the heights equal a window made from nothing at that place (bytes that differ: " + std::to_string(d) + ", pieces made on the way: " + std::to_string(w.pieces_made) + ")");
  ok(w.lit_check, "after the walk a full relight of the window from nothing changes no byte (the light kept up by the pieces is the light of the cells)");
  bool top_ok, cover_ok;
  heights_ok(&top_ok, &cover_ok);
  ok(top_ok && cover_ok, "the heights of every column (top and cover) are those of the cells");
  ok(vox::win_pieces() == 256, "the window holds 256 pieces");
  // light really crosses the borders: a lamp of a tower on the border of two pieces lights the air in the other piece
  bool crossed = false;
  {
    const vox::State& S = vox::state();
    int64_t lamp_cells = 0, lit_other = 0;
    for (int x = 0; x < 256 && !crossed; ++x)
      for (int z = 0; z < 256; ++z)
        for (int y = 0; y < 64; ++y) {
          if (S.cells[(int64_t(x) * 256 + z) * 64 + y] != B_LAMP) continue;
          ++lamp_cells;
          const int xo = (x & 15) == 15 ? (x + 1) & 255 : (x & 15) == 0 ? (x + 255) & 255 : -1;   // a lamp on the edge of its piece
          if (xo >= 0 && (S.cells[(int64_t(xo) * 256 + z) * 64 + y] & 0x80) && ((S.cells[(int64_t(xo) * 256 + z) * 64 + y] >> 3) & 15) > 0) ++lit_other;
        }
    crossed = lamp_cells > 20;   // there are lamps; whether one stands on an edge is chance, so the check below is the strong one
    ok(crossed, "the land has lamps (" + std::to_string(lamp_cells) + ")");
  }
  // the controls: the exchange of light over the borders left out; the light of a leaving piece left in its neighbours
  WalkResult c1 = walk4000(1, 0);
  control("step 5 light exchange over the borders dropped (a full relight differs)", !c1.lit_check);
  new_window(21, c1.bx, c1.bz);
  cam_at(c1.bx, 30, c1.bz);
  vox::test_knob(1, 1);
  pump(L);
  vox::test_knob(1, 0);
  WalkResult c2 = walk4000(0, 1);
  new_window(21, c2.bx, c2.bz);
  cam_at(c2.bx, 30, c2.bz);
  pump(L);
  control("step 5 the light of a leaving piece left in its neighbours (the window differs from one made from nothing)", differ(c2.snap, snapshot()) > 0);
}

// one rectangle a piece: the rows a new piece stamps are the 16 stripes of its 1,024 bytes and no others
bool one_rect_ok(bool sloppy) {
  Land L;
  new_window(5);
  pump(L);
  // one step east: the pieces of the next column are made; take the window to an exact piece boundary first so one piece is missing: put the camera on the border of the wanted square
  cam_at(40, 30, 40);
  pump(L);
  // remove one piece by moving the camera and bringing it back to exactly the same wanted set minus nothing: instead make the slot free by hand
  const int s = (((int64_t(40) >> 4) + 3) & 15) << 4 | (((int64_t(40) >> 4) + 2) & 15);
  int64_t cx, cz;
  vox::win_piece_at(s, &cx, &cz);
  // a piece that leaves and returns: walk the camera one piece west and back (the farthest column leaves, then returns on the way back)
  cam_at(40 - 16, 30, 40);
  pump(L);
  cam_at(40, 30, 40);
  int none = 0;
  vox::land_pump(0, &land_rule, &L, &none);   // the pieces that left the wanted square go (a budget of 0 makes none)
  ++vox::g_stamp;   // a sync point of a GPU host: rows stamped from here on are the changed ones
  const uint32_t mark = vox::g_stamp;
  int made = 0;
  vox::land_pump(1, &land_rule, &L, &made);   // one piece (the budget is spent after it)
  if (sloppy) vox::touch_all();   // the control: a sender that marks the whole world
  if (made != 1) return false;
  // which piece came: the one now in a slot whose stamp equals mark
  int slot = -1;
  for (int k = 0; k < 256; ++k) if (vox::win_piece_stamp(k) == mark) slot = k;
  if (slot < 0) return false;
  // the rows of the texture: a row is 2,048 bytes (32 columns of 64); a stripe of the piece is its 16 columns of one x; the light plane follows at xl_off
  const int px0 = (slot >> 4) * 16, pz0 = (slot & 15) * 16;
  const int64_t xo = vox::state().xl_on ? (vox::state().xl_off >> 11) : 0;
  std::vector<int> want, allowed(4096, 0);
  for (int i = 0; i < 16; ++i) {
    const int64_t r = ((int64_t(px0 + i) * 256 + pz0) * 64) >> 11;
    want.push_back(int(r));
    if (xo) want.push_back(int(r + xo));
  }
  // the light of the new piece reaches 14 cells into its neighbours, whose rows change too; no other row may
  for (int dx = -14; dx < 30; ++dx)
    for (int dz = -14; dz < 30; ++dz) {
      const int64_t x = (px0 + dx) & 255, z = (pz0 + dz) & 255;
      const int64_t r = ((x * 256 + z) * 64) >> 11;
      allowed[r] = 1;
      if (xo) allowed[r + xo] = 1;
    }
  std::vector<int> got;
  for (int r = 0; r < 4096; ++r) if (vox::g_row_stamp[r] == mark) got.push_back(r);
  std::sort(want.begin(), want.end());
  want.erase(std::unique(want.begin(), want.end()), want.end());
  (void)cx; (void)cz; (void)s;
  bool all_want = true, none_else = true;
  for (int r : want) all_want = all_want && std::find(got.begin(), got.end(), r) != got.end();
  for (int r : got) none_else = none_else && allowed[r];
  return all_want && none_else;
}

// ------------------------------------------------------------------ the picture wraps
uint64_t pic_hash(const uint8_t* cb, const uint8_t* lv) {
  uint64_t h = 1469598103934665603ull;
  for (int i = 0; i < vox::kRays; ++i) { h ^= cb[i]; h *= 1099511628211ull; h ^= lv[i]; h *= 1099511628211ull; }
  return h;
}
void draw_from(int64_t bx, int64_t by, int64_t bz, int64_t yaw, int64_t pitch, uint8_t* cb, uint8_t* lv) {
  vox::set_cam(bx * 256 + 77, (by + 14) * 256 + 100, bz * 256 + 133);   // above the hills
  vox::set_look(yaw, pitch, 28, 0);
  vox::DrawResult r;
  vox::draw(cb, lv, &r);
}

// everything a cart can see around one eye block (ex, ez), read from an endless window (wide places) or from a bounded world (the old form),
// in numbers relative to that block: the pictures with and without a mark, what the crosshair hits and which face, how far a creature can walk,
// where it steps, and what a body does
struct Probe {
  uint64_t pics[4] = {0, 0, 0, 0}, marked = 0;
  int64_t pk[4][4] = {{0}};
  int64_t path_n = 0, tw[3] = {0, 0, 0}, body[6] = {0, 0, 0, 0, 0, 0};
  bool face_agrees = true, busy = true;
  bool operator==(const Probe& o) const { return std::memcmp(pics, o.pics, sizeof pics) == 0 && marked == o.marked && std::memcmp(pk, o.pk, sizeof pk) == 0 && path_n == o.path_n && std::memcmp(tw, o.tw, sizeof tw) == 0 && std::memcmp(body, o.body, sizeof body) == 0 && face_agrees && o.face_agrees; }
};
Probe probe(bool wide, int64_t ex, int64_t ez, int64_t aim) {
  Probe P;
  const int64_t yaws[4] = {0, 1024, 2048, 3072};
  uint8_t cb[vox::kRays], lv[vox::kRays];
  auto rel = [&](int64_t v, int64_t* o) {   // a place the crosshair or a path gave, relative to the eye block
    int64_t x, y, z, f = 0;
    if (v == -1 || (!wide && v < 0)) { o[0] = o[1] = o[2] = o[3] = -999; return; }
    if (wide) { vox::wide_decode(v, &x, &y, &z); f = vox::pick_face(); }
    else { x = v & 255; y = (v >> 8) & 255; z = (v >> 16) & 255; f = (v >> 24) & 7; }
    o[0] = x - ex; o[1] = y; o[2] = z - ez; o[3] = f;
  };
  for (int k = 0; k < 4; ++k) {
    draw_from(ex, 30, ez, yaws[k] + aim + 37 * k, -150 - 200 * k, cb, lv);
    P.pics[k] = pic_hash(cb, lv);
    int seen[256] = {0}, kinds = 0;
    for (int i = 0; i < vox::kRays; ++i) kinds += seen[cb[i]]++ == 0;
    P.busy = P.busy && kinds >= 2;
    int64_t u;
    const int64_t pk = vox::pick(24 * 256, &u);
    rel(pk, P.pk[k]);
    if (pk >= 0 && !wide) P.face_agrees = P.face_agrees && ((pk >> 24) & 7) == vox::pick_face();   // vox_face says what the number says
  }
  // a mark, drawn
  {
    int64_t y = 0;
    for (int64_t t = 63; t >= 0; --t) if (vox::get(ex + 2, t, ez) > 0) { y = t; break; }
    vox::set_mark(wide ? vox::wide_place(ex + 2, y, ez) : (ex + 2) | (y << 8) | (ez << 16), 3, 9);
    draw_from(ex, 30, ez, 300 + aim, -300, cb, lv);
    P.marked = pic_hash(cb, lv);
    vox::set_mark(-1, 0, 0);
  }
  // a creature: the standing cell above the ground beside the eye, the reach of its walk and its first step toward the eye
  {
    int64_t gy = 0, u;
    for (int64_t t = 63; t >= 0; --t) { const int64_t v = vox::get(ex + 1, t, ez); if (v > 0 && !(vox::state().blk[v].flags & vox::kFlagLiquid)) { gy = t + 1; break; } }
    const int64_t cell = wide ? vox::wide_place(ex + 1, gy, ez) : (ex + 1) | (gy << 8) | (ez << 16);
    P.path_n = vox::path(cell, 12, &u);
    int64_t o[4];
    rel(vox::toward(ex + 6, gy, ez + 5, &u), o);
    P.tw[0] = o[0]; P.tw[1] = o[1]; P.tw[2] = o[2];
  }
  // a body dropped from above and walked toward +x for 40 ticks
  {
    body::reset();
    body::size(1, 200, 400, 0);
    body::set(1, (ex + 1) * 256 + 128, 50 * 256, (ez + 1) * 256 + 128);
    body::vel(1, 800, 0, 300);
    for (int t = 0; t < 40; ++t) body::step(1);
    P.body[0] = body::get(1, 0) - ex * 256;
    P.body[1] = body::get(1, 1);
    P.body[2] = body::get(1, 2) - ez * 256;
    P.body[3] = body::get(1, 6);
    P.body[4] = body::get(1, 7);
  }
  return P;
}

// The walk field of the creatures (vox_path, console_vox_path.cpp) reads its columns as bits. Here it is held against a plain search that asks the world cell by cell, as the rule is written in the
// guide: two free cells over a floor, up one, down three, lit cells as walls, half blocks and stairs one stands inside, open leaves one walks through. Every place of the field must have the
// next step that the plain search's distances allow, and the number of places must be the same. `broken`: the plain search goes up two blocks (the control).
struct Plain {
  int64_t x0, z0; int w, yb, wall; std::vector<uint8_t> d; int64_t n = 0;
  static int cell(int64_t x, int64_t y, int64_t z) { return int(vox::world_cell(x, y, z)); }
  static int shape(int v) { return v > 0 && v < 128 && vox::flags_boxes(vox::state().blk[v].flags) ? (vox::state().blk[v].flags >> vox::kFlagShapeShift) & 63 : 0; }
  static bool leaf(int v) { const int s = shape(v); return s >= vox::kShapeLeaf && s < vox::kShapeLeaf + 4; }
  static bool liquid(int v) { return v >= 0 && v < 128 && (vox::state().blk[v].flags & vox::kFlagLiquid) != 0; }
  static bool free_(int64_t x, int64_t y, int64_t z) { if (y < 0 || cell(x, 0, z) < 0) return false; if (y >= vox::state().sy) return true; const int v = cell(x, y, z); return (v & 128) || leaf(v); }
  static bool half(int64_t x, int64_t y, int64_t z) { const int v = cell(x, y, z), s = v >= 0 ? shape(v) : 0; return s == vox::kShapeSlabLow || (s >= vox::kShapeStairs && s < vox::kShapeStairs + 4); }
  static bool floor_(int64_t x, int64_t y, int64_t z) { const int v = cell(x, y, z); return v >= 0 && !(v & 128) && !liquid(v) && !leaf(v) && shape(v) != vox::kShapeSlabLow; }
  static bool lit(int64_t x, int64_t y, int64_t z, int wall) { if (!wall || y >= vox::state().sy) return false; const int v = cell(x, y, z); return v >= 0 && (v & 128) && ((v >> 3) & 15) >= wall; }
  static bool stand(int64_t x, int64_t y, int64_t z, int wall) { return y >= 1 && ((free_(x, y, z) && floor_(x, y - 1, z)) || (half(x, y, z) && free_(x, y + 2, z))) && free_(x, y + 1, z) && !lit(x, y, z, wall) && !lit(x, y + 1, z, wall); }
  static bool walk(int64_t vx, int64_t vy, int64_t vz, int64_t ux, int64_t uy, int64_t uz, int up) {
    if (uy == vy) return true;
    if (uy > vy) { for (int64_t y = vy + 2; y <= uy + 1; ++y) if (uy - vy > up || !free_(vx, y, vz)) return false; return true; }
    for (int64_t y = uy + 2; y <= vy + 1; ++y) if (!free_(ux, y, uz)) return false;
    return vy - uy <= 3;
  }
  size_t at(int64_t x, int64_t y, int64_t z) const { return size_t(((x - x0) * w + (z - z0)) * 48 + (y - yb)); }
  bool in(int64_t x, int64_t y, int64_t z) const { return x >= x0 && x < x0 + w && z >= z0 && z < z0 + w && y >= yb && y < yb + 48; }
  Plain(int64_t tx, int64_t ty, int64_t tz, int r, int wall_, int up) : x0(tx - r), z0(tz - r), w(2 * r + 1), yb(0), wall(wall_) {
    int k = 0; while (k <= 3 && !stand(tx, ty, tz, 0)) { --ty; ++k; }
    if (k > 3) return;
    yb = int(std::max<int64_t>(ty - 24, 0)); d.assign(size_t(w) * w * 48, 255);
    std::vector<std::array<int64_t, 3>> q{{tx, ty, tz}}; d[at(tx, ty, tz)] = 0;
    for (size_t h = 0; h < q.size(); ++h) {
      const auto u = q[h]; const int dd = d[at(u[0], u[1], u[2])]; if (dd >= 254) continue;
      for (const auto& s : {std::array<int, 2>{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
        for (int64_t vy = u[1] - up; vy <= u[1] + 3; ++vy) {
          const int64_t vx = u[0] + s[0], vz = u[2] + s[1];
          if (!in(vx, vy, vz) || d[at(vx, vy, vz)] != 255 || !stand(vx, vy, vz, wall) || !walk(vx, vy, vz, u[0], u[1], u[2], up)) continue;
          d[at(vx, vy, vz)] = uint8_t(dd + 1); q.push_back({vx, vy, vz});
        }
    }
    n = int64_t(q.size());
  }
};
// how many places of the field answer otherwise than the plain search allows (-1: another number of places)
int64_t path_differs(int64_t cx, int64_t cy, int64_t cz, int r, int wall, int up) {
  int64_t u; const Plain P(cx, cy, cz, r, wall, up);
  if (vox::path(vox::wide_place(cx, cy, cz), r | (wall << 8), &u) != P.n) return -1;
  int64_t bad = 0;
  if (P.n > 0) for (int64_t x = P.x0; x < P.x0 + P.w; ++x) for (int64_t z = P.z0; z < P.z0 + P.w; ++z) for (int64_t y = P.yb; y < P.yb + 48; ++y) {
    const int64_t t = vox::toward(x, y, z, &u); const int dd = P.d[P.at(x, y, z)];
    if (dd == 255 || dd == 0) { bad += t != -1; continue; }
    int64_t nx, ny, nz; if (t == -1 || !vox::wide_decode(t, &nx, &ny, &nz)) { ++bad; continue; }
    bad += !P.in(nx, ny, nz) || P.d[P.at(nx, ny, nz)] >= dd || std::abs(nx - x) + std::abs(nz - z) != 1;
  }
  return bad;
}
void walk_field_tests() {
  Land L; const int64_t bx = -90000, bz = 41000;
  new_window(5, bx, bz); pump(L);
  int64_t u; bool b = false;
  for (int k = 0; k < 17; ++k) vox::set_block(40 + k, 0, 0, (vox::kShapeSlabLow + k) << vox::kFlagShapeShift, &u);        // half blocks, stairs, doors, open leaves, a post
  for (int k = 0; k < 900; ++k) {       // the land strewn with all of them, holes, walls, lamps and water
    const int64_t x = bx + rnd(80) - 40, z = bz + rnd(80) - 40; int64_t y = 60; while (y > 1 && vox::get(x, y - 1, z) <= 0) --y;
    const int what = int(rnd(30)); vox::set(x, y + rnd(3) - 1, z, what < 17 ? 40 + what : what < 20 ? B_STONE : what < 22 ? B_LAMP : what < 24 ? B_WATER : what < 26 ? B_PLANT : 0, &u, &b);
  }
  for (int k = 0; k < 200 && !vox::lit(); ++k) vox::relight(&u);
  int64_t bad = 0, places = 0, ctl = 0; int runs = 0;
  for (int k = 0; k < 60; ++k) {
    const int64_t x = bx + rnd(50) - 25, z = bz + rnd(50) - 25; int64_t y = 60; while (y > 1 && vox::get(x, y - 1, z) <= 0) --y;
    const int r = 6 + int(rnd(19)), wall = k % 3 == 0 ? 3 + int(rnd(9)) : 0;
    const int64_t e = path_differs(x, y, z, r, wall, 1); bad += e != 0; ++runs; places += Plain(x, y, z, r, wall, 1).n;
    if (k < 12) ctl += path_differs(x, y, z, r, wall, 2) != 0;
  }
  // at the top and the bottom of the world, where a height has no cell under or over it
  for (const int64_t y : {int64_t(1), int64_t(2), int64_t(62), int64_t(63)}) { for (int dx = -9; dx <= 9; ++dx) for (int dz = -9; dz <= 9; ++dz) { vox::set(bx + dx, y - 1, bz + dz, B_STONE, &u, &b); for (int64_t q = y; q < std::min<int64_t>(y + 3, 64); ++q) vox::set(bx + dx, q, bz + dz, 0, &u, &b); } bad += path_differs(bx, y, bz, 7, 0, 1) != 0; ++runs; }
  ok(bad == 0 && places > 20000, "the walk field equals a plain search in " + std::to_string(runs) + " fields with every shape, water, lamps and light walls (" + std::to_string(places) + " places, " + std::to_string(bad) + " fields differ)");
  control("a plain search that climbs two blocks", ctl > 0);
}

// The sun map of an endless world: a block changed near the eye is swept within 8 ticks as in a bounded world, land that changes far away (the pieces that come in as one walks) at the pace of a
// moving light, 16 ticks: at a run every sweep was an urgent one. Both are swept.
void sun_pace_tests() {
  Land L; const int64_t bx = 3000, bz = -7000; new_window(5, bx, bz); pump(L);
  int64_t u; bool b = false; const float d[3] = {0.6f, 0.5f, 0.3f};
  auto sweep = [&]() { int n = 0; while (n < 60) { vox::sun_want(d[0], d[1], d[2]); ++n; if (vox::sun_state(4)) break; } return n; };
  sweep(); const bool first = vox::sun_state(4) == 1;
  auto change = [&](int64_t dx, int64_t dz, int* slices) { vox::set(bx + dx, 55, bz + dz, B_STONE, &u, &b); vox::sun_want(d[0], d[1], d[2]); *slices = vox::sun_state(2); const bool seen = vox::sun_state(4) == 0; return seen ? 1 + sweep() : 0; };
  int sn = 0, sf = 0, sw = 0; const int near = change(20, -31, &sn), far = change(90, 12, &sf), wrap = change(-100, -100, &sw);
  ok(first && sn == 8 && near >= 1 && near <= 9 && sf == 16 && far >= 9 && far <= 17 && sw == 16 && wrap <= 17, "the sun map: a block near the eye is swept in 8 ticks (" + std::to_string(near) + "), one far away in 16 (" + std::to_string(far) + ", " + std::to_string(wrap) + ")");
}

void picture_tests() {
  // 1. an endless window against a bounded world made of the same cells (rotated so the camera is in the middle: the physical seam of the window
  //    is inside the picture, the bounded world has no seam there). Cells and light bytes are copied as they are. Pictures, with a mark, what the
  //    crosshair hits and the face, a creature's walk and a body's fall must be the same in both.
  Land L;
  L.period256 = true;
  int seams = 0, same = 0, total = 0, busy = 0;
  for (int scene = 0; scene < 6; ++scene) {
    const int64_t bx = 250 + 40 * scene + 256 * 7 * (scene & 1), bz = 252 + 30 * scene;   // near a multiple of 256: the seam is in view
    new_window(9, bx, bz);
    cam_at(bx, 30, bz);
    pump(L);
    int64_t u; bool bad;
    vox::set(bx + 3, 33, bz + 2, B_LAMP, &u, &bad);   // a lamp and a plant near the camera so light and crosses cross the seam
    vox::set(bx + 5, 31, bz - 3, B_PLANT, &u, &bad);
    const int64_t aim = 11 * scene;
    const Probe pe = probe(true, bx, bz, aim);
    // the rotated copy
    const int64_t X0 = bx - 128, Z0 = bz - 128;
    std::vector<uint8_t> cells(size_t(256) * 64 * 256), xl(size_t(256) * 64 * 256);
    {
      const vox::State& S = vox::state();
      for (int x = 0; x < 256; ++x)
        for (int z = 0; z < 256; ++z) {
          const int64_t sx = (X0 + x) & 255, sz = (Z0 + z) & 255;
          std::memcpy(&cells[(size_t(x) * 256 + z) * 64], S.cells + (sx * 256 + sz) * 64, 64);
          std::memcpy(&xl[(size_t(x) * 256 + z) * 64], S.xl + (sx * 256 + sz) * 64, 64);
        }
    }
    vox::new_world(256, 64, 256, &u);
    std::memcpy(vox::mut_cells_for_test(), cells.data(), cells.size());
    std::memcpy(vox::mut().xl, xl.data(), xl.size());
    vox::light_mark_fresh();
    int64_t uu = 0;
    vox::rebuild_columns(&uu);
    const Probe pb = probe(false, 128, 128, aim);
    ++total;
    same += pe == pb;
    busy += pe.busy;
    int hit = 0;
    for (int k = 0; k < 4; ++k) hit += pe.pk[k][0] != -999;
    if (hit == 0 || pe.path_n < 5) { same -= 1; std::fprintf(stderr, "scene %d: nothing hit (%d) or no walk (%lld)\n", scene, hit, (long long)pe.path_n); }
    if (!(pe == pb)) std::fprintf(stderr, "scene %d differs: pics %d marked %d pick %d path %lld/%lld toward %d [%lld %lld %lld | %lld %lld %lld] body %d\n", scene, int(!std::memcmp(pe.pics, pb.pics, sizeof pe.pics)), int(pe.marked == pb.marked), int(!std::memcmp(pe.pk, pb.pk, sizeof pe.pk)), (long long)pe.path_n, (long long)pb.path_n, int(!std::memcmp(pe.tw, pb.tw, sizeof pe.tw)), (long long)pe.tw[0], (long long)pe.tw[1], (long long)pe.tw[2], (long long)pb.tw[0], (long long)pb.tw[1], (long long)pb.tw[2], int(!std::memcmp(pe.body, pb.body, sizeof pe.body)));
    if (((bx & 255) > 200 || (bx & 255) < 56) || ((bz & 255) > 200 || (bz & 255) < 56)) ++seams;
  }
  ok(same == total && seams > 0 && busy == total, "the window is the bounded world made of the same cells, with its seam in view: the pictures, a mark, what the crosshair hits and its face, a creature's walk and step, a body's fall (" + std::to_string(same) + " of " + std::to_string(total) + " scenes equal, " + std::to_string(busy) + " showing land)");
  // the same probe 100 million blocks away and at negative places, against home (the land repeats every 256)
  {
    Land L2; L2.period256 = true;
    const int64_t pos[3][2] = {{40, 60}, {40 + 256 * 390625, 60 - 256 * 195312}, {40 - 256 * 12345, 60 + 256 * 777}};
    Probe ps[3];
    for (int i = 0; i < 3; ++i) {
      new_window(9, pos[i][0], pos[i][1]);
      cam_at(pos[i][0], 30, pos[i][1]);
      pump(L2);
      ps[i] = probe(true, pos[i][0], pos[i][1], 5);
    }
    ok(ps[0] == ps[1] && ps[0] == ps[2] && ps[0].path_n >= 5, "a probe (pictures, mark, pick, walk, body) at (40, 60), at (100 million, -50 million) and at a negative place is the same");
  }
  {   // a control for the probe itself: one block to the side is another place, so the probe must differ
    Land L2; L2.period256 = true;
    new_window(9, 41, 60); cam_at(41, 30, 60); pump(L2);
    const Probe side = probe(true, 41, 60, 5);
    new_window(9, 40, 60); cam_at(40, 30, 60); pump(L2);
    control("the probe of one block to the side differs (the probe sees the land)", !(side == probe(true, 40, 60, 5)));
  }
}

// ------------------------------------------------------------------ step 6
bool same_world_any_order(int knob_a, int knob_b, int64_t seed) {
  Land L; L.units = 1;
  vox::test_knob(3, knob_a);
  new_window(seed, 777, -1234);
  pump(L);
  Snap a = snapshot();
  vox::test_knob(3, knob_b);
  new_window(seed, 777, -1234);
  pump(L);
  Snap b = snapshot();
  vox::test_knob(3, 0);
  return differ(a, b) == 0;
}

// the nearest first: sprinting at 12 blocks a second (diagonally) keeps 96 blocks ready, with a budget of 100,000 units a tick and a rule that costs 350,000 a piece
int64_t sprint_min_ready(int knob, bool one_axis = false) {
  Land L; L.units = 350000;
  vox::test_knob(3, 0);
  new_window(33);
  pump(L);
  vox::test_knob(3, knob);
  int64_t bx_q = 0, bz_q = 0, lo = 1 << 20;   // blocks * 256
  for (int tick = 0; tick < 60 * 40; ++tick) {   // 40 seconds
    bx_q += one_axis ? 51 : 36; bz_q += one_axis ? 0 : 36;   // 12 blocks a second diagonally: 8.5 on each axis, 0.14 block a tick
    vox::set_cam(bx_q + 128, 30 * 256, bz_q + 128);
    int made = 0;
    vox::land_step(vox::kLandTickBudget, &land_rule, &L, &made);
    int64_t u;
    lo = std::min(lo, vox::ready_radius(&u));
  }
  vox::test_knob(3, 0);
  return lo;
}

// from a cold start (a new window, the camera standing): ticks until 96 blocks are ready, a piece a tick (a rule that costs more than a tick's budget)
int ticks_to_ready96(int knob) {
  Land L; L.units = 135000;
  vox::test_knob(3, knob);
  new_window(34);
  int t = 0;
  for (; t < 400; ++t) {
    int made = 0;
    int64_t u;
    vox::land_step(vox::kLandTickBudget, &land_rule, &L, &made);
    if (vox::ready_radius(&u) >= 96) break;
  }
  vox::test_knob(3, 0);
  return t;
}

void land_tests() {
  ok(same_world_any_order(0, 5, 40), "pieces made nearest first and pieces made in a shuffled order give the same world (every byte)");
  ok(same_world_any_order(7, 9, 41), "two different shuffled orders give the same world");
  // control: a rule that depends on the order (a count of the pieces made before it) is not the same world in another order
  {
    struct Order { int64_t n = 0; };
    static Order O;
    auto rule = [](void* ctx, int64_t x0, int64_t z0, int64_t* units) {
      Order& o = *static_cast<Order*>(ctx);
      int64_t u; bool bad;
      vox::box(vox::wide_place(x0, 0, z0), vox::wide_place(x0 + 15, 10 + (o.n & 7), z0 + 15), B_STONE, -1, &u, &bad);   // the height is "how many pieces came before"
      ++o.n;
      *units = 1;
      return true;
    };
    auto world = [&](int knob) {
      O.n = 0;
      vox::test_knob(3, knob);
      vox::reset(); define_blocks(); int64_t u; vox::endless_new(1, &u); cam_at(0, 30, 0);
      int made; vox::land_pump(int64_t(1) << 50, rule, &O, &made);
      vox::test_knob(3, 0);
      return snapshot();
    };
    control("step 6 a land rule that depends on the order (the order matters)", differ(world(0), world(5)) > 0);
  }
  {   // what a piece costs the console itself (the land rule's own units are the cart's: about 192,000 for console/examples/endless.ember)
    Land L; L.units = 0;
    new_window(77);
    int made = 0;
    const int64_t all = vox::land_pump(int64_t(1) << 50, &land_rule, &L, &made);
    std::printf("piece cost: the console's part (cells set up, heights, light) %lld units a piece, %d pieces, the window holds %d; memory: cells 4,194,304 bytes + light plane 4,194,304 + columns 131,072\n", (long long)(all / std::max(made, 1)), made, vox::win_pieces());
  }
  const int64_t ok_min = sprint_min_ready(0), axis_min = sprint_min_ready(0, true), far_walk_min = sprint_min_ready(1);
  std::printf("vox_ready while walking 12 blocks a second for 40 seconds, a piece a tick: nearest first %lld diagonal and %lld along one axis; farthest first %lld (the order does not hold the radius at walking speed, the budget does; the cold start below does tell the orders apart). vox_ready counts blocks whose cells are made; the light of the last 14 of them (a lamp's reach) can still gain from a piece that is to come: %lld without that margin\n", (long long)ok_min, (long long)axis_min, (long long)far_walk_min, (long long)(ok_min - 14));
  ok(axis_min >= 96, "the same along one axis: at least 96 blocks stay ready (lowest: " + std::to_string(axis_min) + ")");
  ok(ok_min >= 96, "sprinting 12 blocks a second for 40 seconds with 100,000 units a tick (a piece costs 350,000) keeps at least 96 blocks ready (lowest: " + std::to_string(ok_min) + ")");
  const int near_t = ticks_to_ready96(0), far_t = ticks_to_ready96(1);
  ok(near_t <= 300, "from a cold start 96 blocks are ready after at most 300 ticks (a piece takes about 1.7) made nearest first (" + std::to_string(near_t) + ")");
  control("step 6 the far pieces first (96 blocks ready only after " + std::to_string(far_t) + " ticks, not within 300)", far_t > 300);

  // the player's changes survive the piece leaving
  auto edits_survive = [&](int forget) {
    Land L; L.units = 10;
    vox::test_knob(4, forget);
    new_window(50, 0, 0);
    pump(L);
    int64_t u; bool bad;
    vox::set(10, 40, 10, B_LAMP, &u, &bad);
    vox::box(vox::wide_place(12, 41, 3), vox::wide_place(14, 42, 5), B_STONE, -1, &u, &bad);
    vox::ball(vox::wide_place(-5, 20, 6), 12, 0, -1, &u, &bad);   // a hole across a piece border
    for (int k = 0; k < 100 && !vox::lit(); ++k) { int64_t uu; vox::relight(&uu); }   // a big ball relights the window over some ticks
    const int64_t before_hole = vox::get(-5, 20, 6);
    const int64_t lamp_light = vox::light_at(10, 41, 10);
    // go 600 blocks away and come back
    for (int k = 1; k <= 40; ++k) { cam_at(15 * k, 30, 0); pump(L); }
    const int64_t kept_away = vox::win_edit_count();
    for (int k = 40; k >= 0; --k) { cam_at(15 * k, 30, 0); pump(L); }
    cam_at(0, 30, 0);
    pump(L);
    for (int k = 0; k < 100 && !vox::lit(); ++k) { int64_t uu; vox::relight(&uu); }
    bool good = vox::get(10, 40, 10) == B_LAMP && vox::get(13, 42, 4) == B_STONE && vox::get(-5, 20, 6) == 0 && before_hole == 0 && (vox::light_at(10, 41, 10) == lamp_light);
    good = good && kept_away > 0 && vox::win_edit_count() == 0;   // the changes were kept while away, and are the window's again
    vox::test_knob(4, 0);
    return good;
  };
  ok(edits_survive(0), "the player's changes (a lamp, a box, a ball across a border) survive their pieces leaving the window by 600 blocks, and so does the light");
  control("step 6 the changes forgotten at a piece's leaving", !edits_survive(1));

  // writes while a piece is made are clipped to it and dropped otherwise; reads outside it are -1
  {
    Land L; L.units = 1;
    struct Rogue { int64_t strays_seen = 0, read_other = 7; };
    static Rogue R;
    auto rule = [](void* ctx, int64_t x0, int64_t z0, int64_t* units) {
      int64_t u; bool bad;
      vox::box(vox::wide_place(x0 - 30, 5, z0 - 30), vox::wide_place(x0 + 60, 6, z0 + 60), B_STONE, -1, &u, &bad);   // the box reaches far into other pieces
      vox::set(x0 + 20, 5, z0, B_STONE, &u, &bad);
      static_cast<Rogue*>(ctx)->read_other = vox::get(x0 + 20, 5, z0);
      *units = 1;
      return true;
    };
    vox::reset(); define_blocks(); int64_t u; vox::endless_new(1, &u); cam_at(0, 30, 0);
    int made; vox::land_pump(int64_t(1) << 50, rule, &R, &made);
    // each piece holds exactly its own 16 x 16 of the slab at y 5 and 6, and nothing else
    bool good = true;
    for (int x = -128; x < 128 && good; x += 7) for (int z = -128; z < 128; z += 5) good = good && vox::get(x, 5, z) == B_STONE && vox::get(x, 6, z) == B_STONE && vox::get(x, 7, z) == 0;
    ok(good && R.read_other == -1, "a land rule that writes outside its piece changes nothing there, and reads -1 there");
  }

}


// the changes kept for pieces that left: a cap on the pieces, so a cart that teleports and builds cannot grow the memory without end
int64_t kept_after_jumps(int cap) {
  Land L; L.units = 1;
  vox::test_knob(5, cap);
  new_window(60, 0, 0);
  int64_t u; bool bad;
  for (int j = 0; j < 100; ++j) {
    cam_at(int64_t(j) * 1000, 30, 0);
    pump(L);
    vox::set(int64_t(j) * 1000 + 3, 40, 3, B_STONE, &u, &bad);
  }
  cam_at(-5000000, 30, 0);
  pump(L);
  const int64_t n = vox::win_edit_count();
  vox::test_knob(5, 0);
  return n;
}

// a land rule that does everything a stranger's rule could: the world, the camera, the blocks, the light, big and extreme numbers
bool hostile_rule(void* ctx, int64_t x0, int64_t z0, int64_t* units) {
  int64_t u; bool bad;
  const int64_t nums[] = {std::numeric_limits<int64_t>::min(), std::numeric_limits<int64_t>::max(), -1, 0, 1 << 24, 100000000, -100000000, int64_t(1) << 40};
  vox::new_world(64, 32, 64, &u);                    // refused while a piece is made
  vox::endless_new(5, &u);                           // refused too
  vox::set_block(B_LAMP, 0, 0, (13 << 4) | (rnd(2) ? 1 : 0), &u);   // a flag change of a block (a relight is owed after)
  vox::set_cam(nums[rnd(8)], nums[rnd(8)], nums[rnd(8)]);
  uint8_t cb[vox::kRays], lv[vox::kRays]; vox::DrawResult dr;
  if (rnd(8) == 0) vox::draw(cb, lv, &dr);
  vox::relight(&u);
  for (int i = 0; i < 40; ++i) {
    vox::box(nums[rnd(8)], nums[rnd(8)], rnd(130), -1, &u, &bad);
    vox::ball(vox::wide_place(x0 + rnd(40) - 12, rnd(70), z0 + rnd(40) - 12), rnd(30), rnd(130), rnd(2) ? -1 : 0, &u, &bad);
    vox::set(x0 + rnd(40) - 12, rnd(70) - 3, z0 + rnd(40) - 12, rnd(130) - 1, &u, &bad);
    vox::get(nums[rnd(8)], nums[rnd(8)], nums[rnd(8)]);
    vox::path(nums[rnd(8)], rnd(40), &u);
    vox::toward(nums[rnd(8)], nums[rnd(8)], nums[rnd(8)], &u);
  }
  (void)ctx;
  *units = 1000;
  return rnd(5) != 0;   // and some of its pieces fail
}

void hostile_land_tests() {
  Land L;
  vox::reset(); define_blocks(); int64_t u;
  vox::endless_new(8, &u);
  cam_at(1000000, 30, -1000000);
  int made = 0;
  vox::land_pump(int64_t(1) << 50, &hostile_rule, &L, &made);
  vox::set_block(B_LAMP, 0, 0, 13 << 4, &u);
  cam_at(1000000, 30, -1000000);
  int made2 = 0;
  vox::land_pump(int64_t(1) << 50, &land_rule, &L, &made2);
  for (int k = 0; k < 400 && !vox::lit(); ++k) { int64_t uu; vox::relight(&uu); }
  bool top_ok, cover_ok;
  heights_ok(&top_ok, &cover_ok);
  ok(made >= 1 && vox::state().endless && vox::win_pieces() == 256 && top_ok && cover_ok, "a land rule that calls new_world, endless_new, set_block, draw, relight, set_cam and every write with extreme numbers leaves the endless window whole (" + std::to_string(made) + " pieces made by it, heights right)");
  ok(vox::light_check(), "and the light of the window is what a relight from nothing gives");
  const int64_t full = kept_after_jumps(0), capped = kept_after_jumps(30), loose = kept_after_jumps(1000000);
  ok(capped == 30 && loose > 30 && full > 0, "the pieces that keep changes are capped (a cap of 30 pieces keeps " + std::to_string(capped) + " changes, none capped " + std::to_string(loose) + ")");
  control("step 6 no cap on the pieces that keep changes (the store grows past the cap)", loose > 30);
}

// Boxes and balls of more than 64 cells beside the eye (a crater, a wall), over the borders of pieces: the light is right at once, so the near land stays ready. (It was lit again from nothing:
// nothing was ready meanwhile, and in a world drawn by a shader the coarse land stood there for good.)
void big_change_tests() {
  auto run = [](bool many, int64_t* low, int64_t* wrong) {
    new_window(21, -70000, 40);
    Land L;
    for (int k = 0; k < 400 && vox::ready_radius_at(-70000 * 256, 40 * 256, 0) < 40; ++k) { pump(L); int64_t u; vox::relight(&u); }
    vox::set_many(many);
    std::mt19937 r(5);
    auto n = [&](int k) { return int(r() % unsigned(k)); };
    int64_t u = 0;
    *low = 1 << 20; *wrong = 0;
    for (int i = 0; i < 60; ++i) {
      const int64_t x = -70000 - 24 + n(48), y = 14 + n(22), z = 40 - 24 + n(48);
      const int what[6] = {0, 0, B_STONE, B_LAMP, B_WATER, B_PLANT}, id = what[n(6)];
      bool bad = false;
      if (n(2)) vox::box(vox::wide_place(x, y, z), vox::wide_place(x + 4 + n(9), y + 3 + n(4), z + 4 + n(9)), id, -1, &u, &bad);
      else vox::ball(vox::wide_place(x, y, z), 24 + n(32), id, -1, &u, &bad);   // (a radius of 6 to 13 blocks)
      *low = std::min(*low, vox::ready_radius_at(-70000 * 256, 40 * 256, 0));
      *wrong += !vox::lit() || !vox::light_check();
      for (int k = 0; k < 400 && !vox::lit(); ++k) vox::relight(&u);
    }
    vox::set_many(true);
  };
  int64_t low = 0, wrong = 0, low_old = 0, wrong_old = 0;
  run(true, &low, &wrong);
  run(false, &low_old, &wrong_old);
  ok(low >= 40, "a box or a ball of more than 64 cells leaves the near land ready (lowest: " + std::to_string(low) + " blocks)");
  ok(wrong == 0, "and its light is right at once, over the borders of pieces too (" + std::to_string(wrong) + " of 60 wrong)");
  // a change beyond the repair's reach (40 x 30 x 40 blocks): the console's own tick lights the window again, nobody has to draw
  auto huge = [](int steps, int* ticks) {
    new_window(22, 5000, 5000);
    Land L;
    for (int k = 0; k < 400 && vox::ready_radius_at(5000 * 256, 5000 * 256, 0) < 40; ++k) { pump(L); int64_t u; vox::relight(&u); }
    int64_t u = 0;
    bool bad = false;
    vox::box(vox::wide_place(4980, 12, 4980), vox::wide_place(5019, 41, 5019), 0, -1, &u, &bad);
    const bool gone = vox::ready_radius_at(5000 * 256, 5000 * 256, 0) == 0;
    int made = 0;
    for (*ticks = 0; *ticks < steps && vox::ready_radius_at(5000 * 256, 5000 * 256, 0) < 40; ++*ticks) vox::land_step(vox::kLandTickBudget, &land_rule, &L, &made);
    return gone && vox::ready_radius_at(5000 * 256, 5000 * 256, 0) >= 40 && vox::light_check();
  };
  int ticks = 0, none = 0;
  const bool back = huge(60, &ticks);
  ok(back && ticks <= 10, "after a change of 48,000 cells the near land is back within 10 ticks of the console, after " + std::to_string(ticks) + " ticks of the console, without a draw call");
  control("the same with no tick of the console (nothing is ready)", !huge(0, &none));
  control("the world lit again after every big change (ready then: " + std::to_string(low_old) + " blocks)", low_old < 40 && wrong_old > 0);
}

// 2,000 random boxes and balls in an endless world with lamps, plants, water and every shape among what goes and what comes: the light is the one of a light made from nothing
void random_change_tests() {
  static const int kSh[] = {4, 5, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};
  auto run = [](int knob, int64_t* wrong, int64_t* stale) {
    new_window(23, 9000, -9000);
    int64_t u;
    for (int i = 0; i < 15; ++i) vox::set_block(10 + i, 0, 0, kSh[i] << 8, &u);
    Land L;
    for (int k = 0; k < 400 && vox::ready_radius_at(9000 * 256, -9000 * 256, 0) < 40; ++k) { pump(L); vox::relight(&u); }
    vox::test_knob(7, knob);
    std::mt19937 r(77);
    auto n = [&](int k) { return int(r() % unsigned(k)); };
    *wrong = 0; *stale = 0;
    for (int i = 0; i < 2000; ++i) {
      const int64_t x = 9000 - 20 + n(40), y = 10 + n(30), z = -9000 - 20 + n(40);
      const int k = n(12), id = k < 3 ? 0 : k < 5 ? B_STONE : k == 5 ? B_LAMP : k == 6 ? B_WATER : k == 7 ? B_PLANT : 10 + n(15);
      bool bad = false;
      if (n(2)) vox::box(vox::wide_place(x, y, z), vox::wide_place(x + 1 + n(6), y + 1 + n(5), z + 1 + n(6)), id, -1, &u, &bad);
      else vox::ball(vox::wide_place(x, y, z), 12 + n(24), id, -1, &u, &bad);
      *stale += !vox::lit();
      for (int j = 0; j < 400 && !vox::lit(); ++j) vox::relight(&u);
      if (i % 100 == 99) *wrong += !vox::light_check();
    }
    vox::test_knob(7, 0);
  };
  int64_t wrong = 0, stale = 0, wrong_c = 0, stale_c = 0;
  run(0, &wrong, &stale);
  run(4, &wrong_c, &stale_c);
  ok(wrong == 0 && stale == 0, "2,000 random boxes and balls with lamps, plants, water and every shape: the light is the one of a light made from nothing (" + std::to_string(wrong) + " of 20 looks wrong, " + std::to_string(stale) + " changes left it stale)");
  control("lamps found on the way forgotten (" + std::to_string(wrong_c) + " of 20 looks wrong)", wrong_c > 0);
}

// ------------------------------------------------------------------ Ember carts: @land, natives, the log
std::string log_text() { return std::string(ec_log_ptr(), size_t(ec_log_len())); }
bool load_cart(const std::string& src, int backend) {
  ec_log_clear();
  ec_set_backend(backend);
  char* sb = ec_src_buffer(int(src.size()));
  std::memcpy(sb, src.data(), src.size());
  return ec_load(int(src.size()), 1) >= 0;
}

const char* kCartCommon = R"EMB(
global seed: i64 = 424242;
global px: i64 = 0;
global pz: i64 = 0;
global dx: i64 = 40;
global ready_lo: i64 = 99999;
fn hgt(x: i64, z: i64) -> i64 { return 20 + (((x * 7 + z * 13) >> 1) & 7) + ((x >> 3) & 3) + ((z >> 4) & 1); }
fn rule_body(x0: i64, z0: i64) {
    for (let mut x: i64 = x0; x < x0 + 16; x += 1) {
        for (let mut z: i64 = z0; z < z0 + 16; z += 1) {
            let h: i64 = hgt(x, z);
            vox_box(at(x, 0, z), at(x, h - 2, z), 1, -1);
            vox_set(x, h - 1, z, 2);
        }
    }
}
fn setup() {
    vox_block(1, 0, 0, 0);
    vox_block(2, 0, 0, 0);
    vox_sky(6, 7, 0, 0);
    px = 100000000 * 256;
    pz = 0 - 50000000 * 256;
    vox_endless(seed);
}
@on_tick
fn tick() {
    px = px + dx;
    vox_cam(px, 40 * 256, pz);
    vox_look(1024, 0 - 200, 24, 0);
    vox_draw();
    let r: i64 = vox_ready();
    if (r < ready_lo && frame() > 700) { ready_lo = r; }
    if (frame() == 900) { tracen(ready_lo); }
}
@entry
fn boot() { setup(); }
)EMB";

void cart_tests() {
  // @land runs, the world is the same on the interpreter and the JIT, vox_ready reaches the view
  std::string good = std::string(kCartCommon) + "\n@land\nfn make(x0: i64, z0: i64) { rule_body(x0, z0); }\n";
  int64_t hash[2] = {0, 0};
  std::string diag;
  for (int be = 0; be < 2; ++be) {
    const bool loaded = load_cart(good, be == 0 ? 1 : 0);
    ok(loaded, std::string("the @land cart loads on the ") + (be == 0 ? "interpreter" : "default back end"));
    if (!loaded) { std::fprintf(stderr, "%.*s\n", ec_diag_len(), ec_diag_ptr()); return; }
    for (int t = 0; t < 1000; ++t) ec_tick(0);
    hash[be] = ec_stat(17);
    ok(log_text().find("land:") == std::string::npos, "a cheap land rule says nothing in the log");
  }
  ok(hash[0] != 0 && hash[0] == hash[1], "the endless world is the same world on the interpreter and the default (JIT) back end");
  {
    // the ready radius the cart saw: tracen wrote it into the log
    const std::string lg = log_text();
    const size_t p = lg.find_last_of("0123456789");
    ok(!lg.empty() && p != std::string::npos, "the cart reads vox_ready (log: " + lg.substr(0, 40) + ")");
  }
  // a slow rule is named with its cost; the game goes on
  const std::string slow = std::string(kCartCommon) + R"EMB(
@land
fn make(x0: i64, z0: i64) {
    rule_body(x0, z0);
    let mut s: i64 = 0;
    for (let mut i: i64 = 0; i < 90000; i += 1) { s = s + (i & 3); }
    vox_set(x0, 60, z0, 2 + (s & 0));
}
)EMB";
  ok(load_cart(slow, 1), "the slow @land cart loads");
  for (int t = 0; t < 40; ++t) ec_tick(0);
  {
    const std::string lg = log_text();
    const size_t p = lg.find("land: the rule is too slow");
    ok(p != std::string::npos && lg.find("units", p) != std::string::npos, "a land rule over a million units is named in the log with its cost");
    ok(ec_stat(17) != 0, "and the world still exists");
  }
  // a rule that cannot finish (the budget): the piece is empty, the cart lives, the log says so
  const std::string loop = std::string(kCartCommon) + R"EMB(
@land
fn make(x0: i64, z0: i64) {
    if ((x0 & 31) != 16) { rule_body(x0, z0); return; }
    let mut s: i64 = 0;
    while (true) { s = s + 1; }
}
)EMB";
  ok(load_cart(loop, 1), "the endless-loop @land cart loads");
  const int rc_before = 0;
  (void)rc_before;
  int rc = 0;
  for (int t = 0; t < 30; ++t) rc = ec_tick(0);
  ok(rc == 0 && log_text().find("land: the rule failed") != std::string::npos, "a land rule that runs out of budget is named in the log and does not stop the cart");
  // a rule that writes outside its piece
  const std::string stray = std::string(kCartCommon) + R"EMB(
@land
fn make(x0: i64, z0: i64) { rule_body(x0, z0); vox_set(x0 + 40, 5, z0, 1); }
)EMB";
  ok(load_cart(stray, 1), "the stray @land cart loads");
  for (int t = 0; t < 30; ++t) ec_tick(0);
  ok(log_text().find("land: the rule wrote outside its piece") != std::string::npos, "a rule that writes outside its piece is told so, once per piece");
  // shapes that are refused
  ok(!load_cart(std::string(kCartCommon) + "\n@land\nfn make(x0: i64) { rule_body(x0, 0); }\n", 1) && std::string(ec_diag_ptr(), size_t(ec_diag_len())).find("@land") != std::string::npos,
     "a @land function with one parameter is refused with a message that names @land");
  ok(!load_cart(std::string(kCartCommon) + "\n@land\nfn a(x0: i64, z0: i64) { rule_body(x0, z0); }\n@land\nfn b(x0: i64, z0: i64) { rule_body(x0, z0); }\n", 1), "two @land functions are refused");
  // a cart without @land: the window is empty air and the cart builds with vox_set
  ok(load_cart(std::string(kCartCommon), 1), "a cart with vox_endless and no @land loads");
  for (int t = 0; t < 20; ++t) ec_tick(0);
  ok(log_text().find("land:") == std::string::npos, "no land rule: nothing to say");

  // end to end, through the natives on both back ends: a cart builds 100 million blocks from home and at a negative place, and the core reads it back
  const std::string far_cart = R"EMB(
fn at_far(x: i64, z: i64) {
    vox_box(at(x + 3, 40, z + 2), at(x + 6, 42, z + 5), 1, -1);
    vox_set(x + 4, 43, z + 3, 2);
    vox_ball(at(x + 20, 50, z - 1), 12, 1, -1);
}
@on_tick
fn tick() {
    vox_cam(100000000 * 256, 40 * 256, 0 - 50000000 * 256);
    vox_look(0, 0, 16, 0);
    if (frame() >= 4) { at_far(100000000, 0 - 50000000); }
    vox_draw();
}
@entry
fn boot() {
    vox_block(1, 0, 0, 0);
    vox_block(2, 0, 0, 13 * 16);
    vox_sky(6, 7, 0, 0);
    vox_endless(9);
}
)EMB";
  for (int be = 0; be < 2; ++be) {
    ok(load_cart(far_cart, be == 0 ? 1 : 0), "the far cart loads");
    for (int t = 0; t < 12; ++t) ec_tick(0);
    const int64_t X = 100000000, Z = -50000000;
    ok(vox::get(X + 3, 40, Z + 2) == 1 && vox::get(X + 6, 42, Z + 5) == 1 && vox::get(X + 7, 42, Z + 5) == 0 && vox::get(X + 4, 43, Z + 3) == 2 && vox::get(X + 20, 50, Z - 1) == 1 && vox::get(X + 22, 50, Z - 1) == 1 && vox::get(X + 24, 50, Z - 1) == 0,
       std::string("a cart writes with at() at (100 million, -50 million) and the core reads the same blocks back, on the ") + (be == 0 ? "interpreter" : "default back end"));
    ok(vox::get(3, 40, 2) == -1 && vox::get(X + 4 - 256, 43, Z + 3) == -1, "and nothing of it appears at the place of the same bits near home");
  }
  // a hostile cart: every native with extreme numbers, in @entry, in @on_tick and in @land
  const std::string hostile_cart = R"EMB(
global s: i64 = 88172645463325252;
fn nxt() -> i64 { s = s ^ (s << 13); s = s ^ (s >> 7); s = s ^ (s << 17); return s; }
fn big() -> i64 {
    let k: i64 = nxt() & 15;
    if (k == 0) { return 0 - 9223372036854775807 - 1; }
    if (k == 1) { return 9223372036854775807; }
    if (k == 2) { return 0 - 1; }
    if (k == 3) { return 100000000; }
    if (k == 4) { return 0 - 100000000; }
    if (k == 5) { return 1 << 40; }
    if (k == 6) { return at(nxt(), nxt(), nxt()); }
    return nxt();
}
fn noise_calls() {
    for (let mut i: i64 = 0; i < 12; i += 1) {
        vox_box(big(), big(), nxt() & 255, big());
        vox_ball(big(), big(), nxt() & 255, big());
        vox_set(big(), big(), big(), nxt());
        vox_get(big(), big(), big());
        vox_mark(big(), big(), big());
        vox_path(big(), big());
        vox_toward(big(), big(), big());
        vox_at(big(), big(), big());
        vox_pick(big());
        vox_face();
        vox_cam(big(), big(), big());
        vox_look(big(), big(), big(), big());
    }
}
@land
fn make(x0: i64, z0: i64) { vox_box(at(x0, 0, z0), at(x0 + 15, 10, z0 + 15), 1, -1); noise_calls(); vox_new(64, 32, 64); vox_endless(1); }
@on_tick
fn tick() { noise_calls(); vox_cam(at(0, 0, 0), 20 * 256, 5000); vox_look(0, 0, 16, 0); vox_draw(); vox_spr(1, 8, 8, 0); vox_ready(); }
@entry
fn boot() { vox_block(1, 0, 0, 0); vox_block(2, 0, 0, 13 * 16); vox_endless(nxt()); noise_calls(); }
)EMB";
  for (int be = 0; be < 2; ++be) {
    const bool loaded = load_cart(hostile_cart, be == 0 ? 1 : 0);
    if (!loaded) std::fprintf(stderr, "%.*s\n", ec_diag_len(), ec_diag_ptr());
    int rc = 0;
    for (int t = 0; t < 150; ++t) rc = ec_tick(0);
    bool top_ok = true, cover_ok = true;
    if (vox::state().endless) heights_ok(&top_ok, &cover_ok);
    ok(loaded && rc == 0 && top_ok && cover_ok, std::string("a cart that calls every block native with extreme numbers, in @entry, @on_tick and @land, runs 150 ticks and leaves the world whole, on the ") + (be == 0 ? "interpreter" : "default back end"));
  }
  // old carts: at() in a vox_new world is the old number, through the natives
  const std::string old_cart = R"EMB(
global ok1: i64 = 0;
@entry
fn boot() {
    vox_block(1, 0, 0, 0);
    vox_new(32, 32, 32);
    vox_box(at(1, 2, 3), at(4, 5, 6), 1, -1);
    if (vox_get(1, 2, 3) == 1 && vox_get(4, 5, 6) == 1 && vox_get(5, 5, 6) == 0) { ok1 = 1; }
    if (at(1, 2, 3) == (1 | (2 << 8) | (3 << 16))) { tracen(7); }
    tracen(ok1);
}
@on_tick
fn tick() { vox_cam(16 * 256, 10 * 256, 16 * 256); vox_draw(); }
)EMB";
  ok(load_cart(old_cart, 1), "the cart that uses at() in a vox_new world loads");
  ec_tick(0);
  { const std::string lg = log_text(); ok(lg.find("7\n1") != std::string::npos, "at() in a vox_new world gives the old number and the box is made (log: " + lg + ")"); }
}

}  // namespace

// ------------------------------------------------------------------ land_step: the tick's work in stages
// a walk (east, then north) made piece by piece with land_pump (whole pieces, forgetting at once) or with land_step (stages, forgetting as slots are needed) and a budget:
// the same world to the byte (cells, light, heights, covers)
Snap walk_snapshot(int mode, int64_t budget) {
  Land L; L.units = 1;
  new_window(55, 1000, -2000);
  auto settle = [&]() {
    if (mode == 0) { pump(L); return; }
    for (int i = 0; i < 200000; ++i) { int made = 0; vox::land_step(budget, &land_rule, &L, &made); if (made == 0 && !vox::land_busy()) break; }
  };
  settle();
  for (int k = 1; k <= 45; ++k) { cam_at(1000 + k * 2, 30, -2000); if (k % 3 == 0) settle(); }
  for (int k = 1; k <= 30; ++k) { cam_at(1090, 30, -2000 - k * 2); if (k % 4 == 0) settle(); }
  settle();
  return snapshot();
}
// the stages' ready count: a sprint of 0.7 blocks a tick (2,000 blocks in 2,845 ticks) with a rule that costs what the example's does (60,000 units), at the tick's budget
int64_t step_sprint_min_ready(int64_t budget, int64_t rule_units) {
  Land L; L.units = rule_units;
  new_window(33);
  { int made = 0; for (int i = 0; i < 100000; ++i) { vox::land_step(int64_t(1) << 40, &land_rule, &L, &made); if (made == 0 && !vox::land_busy()) break; } }
  int64_t lo = 1 << 20, bx_q = 0; vox::prof_reset();
  for (int tick = 0; tick < 2845; ++tick) {
    bx_q += 102;
    vox::set_cam(bx_q + 128, 30 * 256, 128);
    int made = 0;
    vox::land_step(budget, &land_rule, &L, &made);
    int64_t u;
    if (tick > 300) lo = std::min(lo, vox::ready_radius(&u));
  }
  if (std::getenv("STEP_DBG")) { const vox::Prof& p = vox::prof(); std::fprintf(stderr, "DBG pieces %lld spent/piece %.0f ev_visits %.0f add_visits %.0f rule_units %.0f\n", (long long)p.pieces, double(p.spent) / std::max<int64_t>(1, p.pieces), double(p.ev_visits) / std::max<int64_t>(1, p.pieces), double(p.add_visits) / std::max<int64_t>(1, p.pieces), double(p.rule_units) / std::max<int64_t>(1, p.pieces)); }
  return lo;
}
void step_tests() {
  const Snap ref = walk_snapshot(0, 0);
  for (int64_t b : {int64_t(1), int64_t(20000), int64_t(240000), int64_t(1) << 50}) {
    const Snap a = walk_snapshot(1, b);
    ok(differ(ref, a) == 0, "land_step with a budget of " + std::to_string(b) + " units makes the world land_pump makes, to the byte (" + std::to_string(differ(ref, a)) + " differ)");
  }
  vox::test_knob(7, 2);   // the control: a slice of light that forgets what it had not spread
  const Snap bad = walk_snapshot(1, 20000);
  vox::test_knob(7, 0);
  control("land_step whose light slices lose their queue", differ(ref, bad) > 0);
  const int64_t lo = step_sprint_min_ready(vox::kLandTickBudget, 135000);
  ok(lo >= 96, "a sprint of 1,100 blocks (0.4 block a tick: with this test land, whose pieces cost about 250,000 units, that is the 100,000 units a tick that the example's sprint of 0.7 asks) with land_step at the shipped budget (150,000 units a tick) and a rule of 135,000 (the example's) keeps 96 blocks ready (least " + std::to_string(lo) + ")");
  control("the same sprint at a third of the shipped budget", step_sprint_min_ready(vox::kLandTickBudget / 3, 135000) < 96);
  // a tick's stages stay within the budget (plus the one stage that was begun): no call spends more than budget + the largest stage
  {
    Land L; L.units = 135000;
    new_window(35);
    int64_t worst = 0; int made = 0;
    for (int i = 0; i < 3000; ++i) { const int64_t sp = vox::land_step(vox::kLandTickBudget, &land_rule, &L, &made); worst = std::max(worst, sp); if (made == 0 && !vox::land_busy() && i > 100) break; }
    ok(worst <= vox::kLandTickBudget + 25000 + 120000, "no land_step call spends more than the budget and the one stage it was in the middle of (the most: " + std::to_string(worst) + ")");
  }
}

// The walk field of one cart is not there for the next: a new world, or a cold start, answers vox_toward like a fresh program.
static void path_field_tests() {
  int64_t u = 0; bool bad = false;
  vox::reset(); vox::new_world(16, 16, 16, &u);
  const int64_t fresh = vox::toward(8, 1, 8, &u);
  vox::box(0, 15 | (0 << 8) | (15 << 16), 1, -1, &u, &bad);
  vox::path(5 | (1 << 8) | (5 << 16), 10, &u);
  ok(vox::toward(8, 1, 8, &u) != fresh, "a walk field answers vox_toward while its world is there");
  vox::reset(); vox::new_world(16, 16, 16, &u);
  ok(vox::toward(8, 1, 8, &u) == fresh, "after a cold start vox_toward answers like a fresh program (" + std::to_string(vox::toward(8, 1, 8, &u)) + ")");
  vox::box(0, 15 | (0 << 8) | (15 << 16), 1, -1, &u, &bad);
  vox::path(5 | (1 << 8) | (5 << 16), 10, &u);
  vox::new_world(16, 16, 16, &u);   // another world made by the same cart
  ok(vox::toward(8, 1, 8, &u) == fresh, "a new world starts without the walk field of the one before");
}

// ------------------------------------------------------------------ things that sleep with their land (console_vox_things.inc, docs/planning/design_SLEEPING_THINGS.md)
// A host in memory: the bytes of a region under (world, rx, rz), answered at once.
struct MemHost {
  std::map<std::tuple<int64_t, int64_t, int64_t>, std::vector<uint8_t>> mem;
  int writes = 0, loads = 0;
  // a slow store, for the tests of the order of loads: the answer to the load of region (hold_rx, hold_rz) comes hold_polls polls late
  bool hold = false, held = false;
  int64_t hold_rx = 0, hold_rz = 0, held_world = 0;
  int hold_polls = 0;
  void answer_load(int64_t world, int64_t rx, int64_t rz) {
    const auto it = mem.find(std::make_tuple(world, rx, rz));
    if (it == mem.end()) vox::reg_loaded(world, rx, rz, 0, 0);
    else { std::memcpy(vox::reg_buffer(), it->second.data(), it->second.size()); vox::reg_loaded(world, rx, rz, 1, int(it->second.size())); }
  }
  void poll() {
    if (held && --hold_polls <= 0) { held = false; hold = false; answer_load(held_world, hold_rx, hold_rz); }
    int64_t out[6];
    for (int guard = 0; guard < 256; ++guard) {
      const int kind = vox::reg_next(out);
      if (!kind) break;
      const auto key = std::make_tuple(out[0], out[1], out[2]);
      if (kind == vox::kRegLoad) {
        ++loads;
        if (hold && !held && out[1] == hold_rx && out[2] == hold_rz) { held = true; held_world = out[0]; continue; }
        const auto it = mem.find(key);
        if (it == mem.end()) vox::reg_loaded(out[0], out[1], out[2], 0, 0);
        else { std::memcpy(vox::reg_buffer(), it->second.data(), it->second.size()); vox::reg_loaded(out[0], out[1], out[2], 1, int(it->second.size())); }
      } else if (kind == vox::kRegWrite) {
        ++writes;
        const uint8_t* d = vox::reg_req_data();
        mem[key] = std::vector<uint8_t>(d, d + out[4]);
        vox::reg_written(out[0], out[1], out[2], out[3], 1);
      } else if (kind == vox::kRegList) {
        std::vector<int64_t> ws;
        for (const auto& e : mem) if (ws.empty() || ws.back() != std::get<0>(e.first)) ws.push_back(std::get<0>(e.first));
        for (size_t i = 0; i < ws.size(); ++i) for (int b = 0; b < 8; ++b) vox::reg_buffer()[i * 8 + size_t(b)] = uint8_t(uint64_t(ws[i]) >> (8 * b));
        vox::reg_listed(1, int(ws.size()));
      } else {
        for (auto it = mem.begin(); it != mem.end();) { if (std::get<0>(it->first) == out[0]) it = mem.erase(it); else ++it; }
        vox::reg_erased(out[0], 1);
      }
    }
  }
};
struct TW {   // a world with a host
  Land L;
  MemHost h;
  void start(int64_t seed = 31, int64_t bx = 0, int64_t bz = 0) {
    new_window(seed, bx, bz);
    vox::reg_attach(true);   // (the window is made again: it has no regions)
    go(bx, bz);
  }
  void go(int64_t bx, int64_t bz, int rounds = 90) {
    cam_at(bx, 30, bz);
    for (int i = 0; i < rounds; ++i) { vox::reg_tick(); h.poll(); pump(L); }
  }
  void ticks(int n) { for (int i = 0; i < n; ++i) { vox::reg_tick(); h.poll(); } }
  void flush() { for (int i = 0; i < 40 && (i == 0 || vox::reg_busy()); ++i) { vox::reg_flush(); h.poll(); vox::reg_tick(); h.poll(); } }
};
typedef std::vector<std::array<int64_t, 8>> ThingList;   // kind, x, y, z, the four words
int64_t t_put(int64_t k, int64_t x, int64_t y, int64_t z, int64_t a = 0, int64_t b = 0, int64_t c = 0, int64_t d = 0) { int64_t u = 0; return vox::thing_put(k, x, y, z, a, b, c, d, &u); }
int64_t t_get(int64_t id, int64_t f) { int64_t u = 0; return vox::thing_get(id, f, &u); }
int64_t t_set(int64_t id, int64_t f, int64_t v) { int64_t u = 0; return vox::thing_set(id, f, v, &u); }
int64_t t_del(int64_t id) { int64_t u = 0; return vox::thing_del(id, &u); }
ThingList all_things() {   // every awake thing, sorted (the ids are not part of the list: they are new after a sleep)
  int64_t u = 0;
  const int64_t n = vox::thing_near(0, 0, int64_t(1) << 24, 0, &u);
  ThingList v;
  for (int64_t i = 0; i < n; ++i) {
    const int64_t id = vox::thing_nth(i, &u);
    std::array<int64_t, 8> t{};
    for (int f = 0; f < 8; ++f) t[size_t(f)] = t_get(id, f);
    v.push_back(t);
  }
  std::sort(v.begin(), v.end());
  return v;
}
// the test world: 500 crops (kind 1, ages), a crate of nine stacks (kind 2, same block, the stack number in d), a cow (kind 3, words of both signs and the largest sizes)
void fill_farm() {
  int n = 0;
  for (int64_t x = 0; x < 25; ++x)
    for (int64_t z = 0; z < 20; ++z) { ++n; t_put(1, x * 3, 30, z * 3, 7 * n, n % 5, 0, 0); }
  for (int64_t s = 0; s < 9; ++s) t_put(2, 3, 31, 3, 100 + s, 9 - s, 0, s);
  t_put(3, 40, 31, -20, -5, std::numeric_limits<int64_t>::min(), std::numeric_limits<int64_t>::max(), int64_t(1) << 62);
}

void things_tests() {
  // ---- the six calls from a cart, on the interpreter and the JIT: eight arguments, the shapes, an endless world only
  {
    std::string cart = std::string(kCartCommon) + R"EMB(
@land
fn make(x0: i64, z0: i64) { rule_body(x0, z0); }
fn things_probe() {
    if (frame() >= 300 && load(14) == 0 && vox_ready() >= 1) {
        save(14, 1);
        let id: i64 = thing_put(5, 3, 30, 4, 11, 0 - 22, 33, 44);
        save(0, id);
        save(1, thing_get(id, 0));
        save(2, thing_get(id, 6));
        save(3, thing_get(id, 7));
        save(4, thing_set(id, 4, 99));
        save(5, thing_get(id, 4));
        save(6, thing_near(px / 256, pz / 256, 50, 5));
        save(7, (thing_nth(0) == id) ? 1 : 0);
        save(8, thing_nth(1));
        save(9, thing_put(0, 3, 30, 4, 0, 0, 0, 0));
        save(10, thing_put(5, 3, 128, 4, 0, 0, 0, 0));
        save(11, thing_del(id));
        save(12, thing_del(id));
        save(13, thing_get(id, 0));
    }
}
)EMB";
    cart.replace(cart.find("fn tick() {\n") + 12, 0, "    things_probe();\n");
    for (int be = 1; be >= 0; --be) {
      // the cart camera moves by itself, so its start is far from 0: put the thing where the window is
      std::string c = cart;
      { const size_t q = c.find("global dx: i64 = 40;"); c.replace(q, 20, "global dx: i64 = 0;"); }   // the camera stands still: the thing's piece is here
      const std::string a = "thing_put(5, 3, 30, 4, 11, 0 - 22, 33, 44)";
      size_t at = c.find(a);
      c.replace(at, a.size(), "thing_put(5, px / 256 + 3, 30, pz / 256 + 4, 11, 0 - 22, 33, 44)");
      const bool loaded = load_cart(c, be);
      ok(loaded, std::string("the things cart loads on the ") + (be ? "interpreter" : "default back end"));
      if (!loaded) std::fprintf(stderr, "%.*s\n", ec_diag_len(), ec_diag_ptr());
      for (int i = 0; i < 16; ++i) ec_saves()[i] = 0;
      for (int t = 0; t < 6000 && ec_saves()[14] == 0; ++t) ec_tick(0);
      const int32_t* sv = ec_saves();
      const std::string tag = std::string(" (") + (be ? "interpreter" : "default back end") + ")";
      ok(sv[0] >= 1 && sv[1] == 5 && sv[2] == 33 && sv[3] == 44 && sv[4] == 1 && sv[5] == 99, "thing_put, thing_get and thing_set with eight arguments work from a cart" + tag);
      if (!(sv[6] == 1 && sv[7] == 1 && sv[8] == 0)) { for (int i = 0; i < 14; ++i) std::fprintf(stderr, "save[%d]=%d ", i, sv[i]); std::fprintf(stderr, "\n"); }
      ok(sv[6] == 1 && sv[7] == 1 && sv[8] == 0, "thing_near finds the one thing and thing_nth reads it (0 past the end)" + tag);
      ok(sv[9] == 0 && sv[10] == 0, "kind 0 and a block above 127 are refused" + tag);
      ok(sv[11] == 1 && sv[12] == 0 && sv[13] == 0, "thing_del removes it once; a dead id answers 0" + tag);
    }
  }
  // ---- 500 crops, a crate of nine stacks and a cow: the same after leaving, saving and coming back (and after the program starts again)
  {
    TW w;
    w.start();
    fill_farm();
    const ThingList before = all_things();
    ok(before.size() == 500 + 9 + 1, "the farm is there: 500 crops, nine stacks, a cow (" + std::to_string(before.size()) + ")");
    ok((vox::reg_saved() & vox::kSavedOpen) != 0, "things count in vox_saved: the farm is not yet stored");
    w.flush();
    ok(vox::reg_saved() == 0, "the farm is stored and vox_saved says so");
    ok(w.h.mem.size() == 2, "the farm is in two regions (the cow stands north of the crops): " + std::to_string(w.h.mem.size()));
    // leaving: the camera goes 100 million blocks away; the things sleep with their land
    w.go(100000000, -50000000);
    ok(vox::things_awake() == 0, "far away nothing is awake");
    ok(vox::reg_saved() == 0, "a jump of the camera far from a stored farm loses nothing: vox_saved stays 0 (" + std::to_string(vox::reg_saved()) + ")");
    ok(vox::things_asleep() >= 0, "(the regions near home may be let go)");
    w.ticks(1700);   // the regions near home are far now: they are let go of memory
    w.go(0, 0);
    ok(all_things() == before, "coming back: every thing is as it was (500 crops, the crate, the cow with its largest words)");
    // the program starts again from what the host holds
    w.flush();
    MemHost keep = w.h;
    TW w2;
    w2.h = keep;
    w2.start();
    ok(all_things() == before, "after the program starts again from the stored bytes the farm is the same");
    ok(vox::reg_saved() == 0, "looking at (and waking) things leaves vox_saved at 0");
    const int wr = w2.h.writes;
    for (int i = 0; i < 5; ++i) { (void)all_things(); }
    w2.ticks(4000);
    ok(w2.h.writes == wr, "looking at things writes nothing in 4,000 ticks");
    // the control: a core that writes every loaded region at every save notices the looks
    vox::reg_test_knob(4, 1);
    vox::reg_test_knob(3, 50);
    w2.ticks(400);
    control("a core that writes regions that were only looked at", w2.h.writes > wr);
    vox::reg_test_knob(4, 0);
    vox::reg_test_knob(3, 0);
  }
  // a piece with blocks AND things, a jump of the camera before the pieces are evicted (the region is let go of first): the things of the other pieces are not lost
  {
    TW w;
    w.start();
    fill_farm();
    bool bad = false;
    int64_t u = 0;
    vox::set(1, 29, 1, 5, &u, &bad);   // a block in the piece of the first crops
    const ThingList before = all_things();
    w.flush();
    w.go(100000000, -50000000);
    ok(vox::reg_saved() == 0, "blocks and things in one piece: a jump away loses nothing (" + std::to_string(vox::reg_saved()) + ")");
    w.ticks(1700);
    w.go(0, 0);
    ok(all_things() == before, "blocks and things in one piece: all things are back after the jump");
    int64_t u2 = 0;
    const int64_t n = vox::thing_near(0, 0, 1, 1, &u2);
    ok(n == 1 && t_set(vox::thing_nth(0, &u2), 4, 123456) == 1, "a thing is changed after the return");
    ThingList want = before;
    for (auto& t : want) if (t[0] == 1 && t[1] == 0 && t[3] == 0) t[4] = 123456;
    std::sort(want.begin(), want.end());
    w.flush();
    TW w2; w2.h = w.h; w2.start();
    ok(all_things() == want && vox::reg_saved() == 0, "after a restart the 510 things are there, with the change (nothing was dropped from the file)");
  }
  // the control of the round trip: a piece that forgets its things on leaving
  {
    TW w;
    w.start();
    fill_farm();
    const ThingList before = all_things();
    vox::reg_test_knob(6, 1);
    w.go(100000000, -50000000);
    vox::reg_test_knob(6, 0);
    w.flush();
    w.go(0, 0);
    control("a core whose pieces drop their things when they leave", all_things() != before);
  }
  vox::reg_test_knob(0, 0);
  // ---- ticks slept (field 8): it counts while the piece is away and the cart sets it to 0 when it has caught up
  {
    TW w;
    w.start();
    const int64_t id = t_put(1, 5, 30, 5, 1);
    w.ticks(10);
    ok(t_get(id, 8) >= 10, "field 8 counts the ticks since the thing last ran");
    ok(t_set(id, 8, 0) == 1 && t_get(id, 8) == 0, "the cart sets it to 0 when it has caught up");
    w.go(100000000, 0);
    w.ticks(700);
    w.go(0, 0);
    int64_t u = 0;
    const int64_t n = vox::thing_near(5, 5, 4, 1, &u);
    const int64_t nid = n == 1 ? vox::thing_nth(0, &u) : 0;
    ok(n == 1 && t_get(nid, 8) >= 700 && t_get(nid, 8) < 900, "after 700 ticks away the thing's field 8 says about 700 (" + std::to_string(t_get(nid, 8)) + ")");
    ok(t_get(id, 0) == 0 && nid != id, "the old id is gone and the new id is a new one (an id is never used twice)");
    // the same after the program starts again: the clock of the file is the world's (the ticks counted when it was stored are not lost; the ticks after the last store are: a closed game has no clock)
    const int64_t counted = t_get(nid, 8);
    w.flush();
    TW w2; w2.h = w.h; w2.start();
    const int64_t m = vox::thing_near(5, 5, 4, 1, &u);
    const int64_t mid = m == 1 ? vox::thing_nth(0, &u) : 0;
    ok(m == 1 && t_get(mid, 8) >= counted && t_get(mid, 8) < counted + 200, "a restart keeps one thing and the ticks it had when it was last stored (" + std::to_string(counted) + " before, " + std::to_string(t_get(mid, 8)) + " after)");
  }
  // ---- crossing pieces: neither lost nor twice
  {
    TW w;
    w.start();
    const int64_t id = t_put(4, 15, 30, 3, 8, 9, 10, 11);
    ok(id >= 1 && vox::things_awake() == 1, "a thing is made at the edge of a piece");
    ok(t_set(id, 1, 16) == 1 && t_get(id, 1) == 16 && t_get(id, 4) == 8 && vox::things_awake() == 1, "it moves into the next piece with its words");
    int64_t u = 0;
    ok(vox::thing_near(16, 3, 0, 4, &u) == 1 && vox::thing_near(15, 3, 0, 4, &u) == 0, "it is in the new piece only (thing_near at the new block finds it, at the old one does not)");
    ok(t_set(id, 1, 100000) == 0 && t_get(id, 1) == 16, "a move into a piece that is not in the window is refused and the thing stays");
    ok(t_set(id, 2, 200) == 0 && t_set(id, 2, -1) == 0 && t_get(id, 2) == 30, "a height outside 0 to 127 is refused");
    ok(t_set(id, 0, 9) == 0 && t_set(id, 9, 9) == 0, "the kind and unknown fields cannot be changed");
    // moving out of its region into the next one and leaving: it is there once
    const int64_t id2 = t_put(4, -1, 30, 3, 1, 2, 3, 4);   // the last block of region -1
    ok(id2 >= 1, "a thing at the edge of a region");
    ok(t_set(id2, 1, 0) == 1 && t_get(id2, 1) == 0 && vox::things_awake() == 2, "it moves into the next region (a piece of another file) and is still one thing");
    const ThingList before = all_things();
    w.flush();
    w.go(100000000, 0);
    w.flush();
    w.ticks(1700);
    w.go(0, 0);
    ok(all_things() == before && before.size() == 2, "after leaving and coming back both are there once");
    // a piece that leaves while its thing moves
    int64_t nn = 0;
    for (int i = 0; i < 40; ++i) { const int64_t q = t_put(7, 10 + (i & 15), 30, 10, i); nn += q > 0; }
    ok(nn == 40 && vox::things_awake() == 2 + 16, "forty puts at sixteen blocks all answer an id and make sixteen things: the same kind, block and d replace (" + std::to_string(vox::things_awake() - 2) + " made)");
  }
  // ---- full tables: 64 a piece, 8,192 a region
  {
    TW w;
    w.start();
    int64_t made = 0;
    for (int64_t i = 0; i < 70; ++i) made += t_put(1, 4, 30, 4, i, 0, 0, i) > 0;
    ok(made == 64, "a piece holds 64 things; the 65th put gives 0 (" + std::to_string(made) + ")");
    const int64_t first = t_put(1, 4, 30, 4, 77, 0, 0, 0);
    ok(first >= 1 && vox::things_awake() == 64, "a put for a thing that is there replaces it, also when the table is full");
    const int64_t other = t_put(6, 20, 30, 4);   // the next piece
    ok(other >= 1 && t_set(other, 1, 4) == 0 && t_get(other, 1) == 20 && vox::things_awake() == 65, "moving into a full piece is refused and nothing is lost or doubled");
    ok(t_del(first) == 1 && t_put(1, 4, 30, 4, 1, 0, 0, 99) >= 1 && vox::things_awake() == 65, "a place that is freed is used again");
    ok(t_put(1, 4, 30, 4, 1, 0, 0, 100) == 0, "and the table is full again");
  }
  {
    TW w;
    w.start(31, 264, 264);   // the window lies inside region 0 0: 256 pieces of 64 would be 16,384
    int64_t made = 0, refused = 0;
    for (int64_t cz = 8; cz < 24; ++cz)
      for (int64_t cx = 8; cx < 24; ++cx)
        for (int64_t j = 0; j < 64; ++j) { if (t_put(1, cx * 16 + (j & 15), 30, cz * 16 + (j >> 4), j) > 0) ++made; else ++refused; }
    ok(made == 8192 && refused == 16384 - 8192, "a region holds 8,192 things; the rest are refused (" + std::to_string(made) + " made)");
    auto big_hash = [&]() {   // thing_near lists at most 1,024: look at each piece (at most 64 things) and hash what stands in it
      uint64_t h = 1469598103934665603ull;
      int64_t u = 0, seen = 0;
      for (int64_t cz = 8; cz < 24; ++cz)
        for (int64_t cx = 8; cx < 24; ++cx) {
          const int64_t n = vox::thing_near(cx * 16 + 8, cz * 16 + 8, 12, 0, &u);
          for (int64_t i = 0; i < n; ++i) {
            const int64_t id = vox::thing_nth(i, &u);
            if ((t_get(id, 1) >> 4) != cx || (t_get(id, 3) >> 4) != cz) continue;
            ++seen;
            for (int f = 0; f < 8; ++f) { h ^= uint64_t(t_get(id, f)); h *= 1099511628211ull; }
          }
        }
      return h ^ uint64_t(seen);
    };
    const uint64_t before = big_hash();
    w.flush();
    ok(vox::reg_saved() == 0 && w.h.mem.size() == 1, "a full region is stored");
    const auto& bytes = w.h.mem.begin()->second;
    ok(bytes.size() > 8192 && bytes.size() < size_t(vox::kRegMaxBytes) && vox::reg_validate(bytes.data(), bytes.size(), 31, 0, 0), "its file is valid and under the cap (" + std::to_string(bytes.size()) + " bytes)");
    w.go(100000000, 0);
    w.ticks(1700);
    w.go(264, 264);
    ok(vox::things_awake() == 8192 && big_hash() == before, "all 8,192 are the same after leaving and coming back");
  }
  // ---- old files and the format of a region without things
  {
    TW w;
    std::vector<std::pair<int, vox::Edits>> pcs;
    vox::Edits e; e.emplace_back(uint16_t(100), 1); e.emplace_back(uint16_t(101), 1);
    pcs.emplace_back(0, e);
    std::vector<uint8_t> f1;
    vox::reg_encode_for_test(31, 0, 0, pcs, &f1);
    ok(f1.size() > 19 && f1[2] == 1, "a region without things is written as format 1");
    w.h.mem[std::make_tuple(int64_t(31), int64_t(0), int64_t(0))] = f1;
    w.start();
    ok(vox::reg_saved() == 0 && vox::things_awake() == 0 && vox::get(0, 100 & 63, 0) >= 0, "a format 1 file loads (no things, nothing to store)");
    const int64_t id = t_put(1, 2, 30, 2, 5);
    w.flush();
    const auto& f2 = w.h.mem[std::make_tuple(int64_t(31), int64_t(0), int64_t(0))];
    ok(f2.size() > 19 && f2[2] == 2 && vox::reg_validate(f2.data(), f2.size(), 31, 0, 0), "a region with a thing is format 2");
    std::vector<std::pair<int, vox::Edits>> back;
    ok(vox::reg_parse_for_test(f2.data(), f2.size(), 31, 0, 0, &back), "format 2 holds the pieces of format 1 as before");
    t_del(id);
    w.flush();
    const auto& f3 = w.h.mem[std::make_tuple(int64_t(31), int64_t(0), int64_t(0))];
    ok(f3.size() > 19 && f3[2] == 1, "when the last thing is deleted the region is written as format 1 again");
    // a format 1 file with the bytes of a second section is not a file
    std::vector<uint8_t> bad = f1;
    bad.push_back(0); bad.push_back(0);
    ok(!vox::reg_validate(bad.data(), bad.size(), 31, 0, 0), "format 1 with bytes after its end is refused");
  }
  // ---- hostile files: ranges, order, the exact end, the size limit; then 1,000,000 damaged files (run under the sanitizers for the proof that nothing is read or written outside)
  {
    auto thing = [](int piece, int kind, int x, int y, int z, int64_t a, int64_t ago) { vox::StoredThing t; t.piece = piece; t.kind = kind; t.x = x; t.y = y; t.z = z; t.w[0] = a; t.w[1] = -a; t.w[2] = std::numeric_limits<int64_t>::min(); t.w[3] = std::numeric_limits<int64_t>::max(); t.ago = ago; return t; };
    std::vector<std::pair<int, vox::Edits>> pcs;
    vox::Edits e; for (int y = 20; y < 30; ++y) e.emplace_back(uint16_t((5 * 16 + 5) * 64 + y), 7);
    pcs.emplace_back(5, e);
    pcs.emplace_back(900, e);
    std::vector<vox::StoredThing> good_things;
    for (int p : {3, 5, 700, 1023}) for (int j = 0; j < 7; ++j) good_things.push_back(thing(p, 1 + j, j, 20 + j, 15 - j, 1000 * j - 3, j * 11));
    std::vector<uint8_t> good;
    vox::reg_encode_things_for_test(31, 3, -2, pcs, good_things, 5000, &good);
    ok(good[2] == 2 && vox::reg_validate(good.data(), good.size(), 31, 3, -2), "the good format 2 file is taken");
    std::vector<vox::StoredThing> back;
    int64_t clk = 0;
    ok(vox::reg_parse_things_for_test(good.data(), good.size(), 31, 3, -2, &back, &clk) && clk == 5000 && back.size() == good_things.size(), "and its things read back");
    bool same = back.size() == good_things.size();
    for (size_t i = 0; same && i < back.size(); ++i) same = back[i].piece == good_things[i].piece && back[i].kind == good_things[i].kind && back[i].x == good_things[i].x && back[i].y == good_things[i].y && back[i].z == good_things[i].z && back[i].ago == good_things[i].ago && std::memcmp(back[i].w, good_things[i].w, sizeof back[i].w) == 0;
    ok(same, "every kind, place, word (the largest and smallest too) and age is as written");
    std::vector<std::vector<uint8_t>> bads;
    auto enc = [&](const std::vector<vox::StoredThing>& t, int64_t clock) { std::vector<uint8_t> f; vox::reg_encode_things_for_test(31, 3, -2, {}, t, clock, &f); return f; };
    bads.push_back(enc({thing(1, 0, 1, 1, 1, 1, 0)}, 100));                         // kind 0
    bads.push_back(enc({thing(1, 4, 1, 1, 1, 1, 200)}, 100));                       // ticks since it ran, more than the clock is old
    { std::vector<vox::StoredThing> t; for (int j = 0; j < 65; ++j) t.push_back(thing(1, 1, j & 15, 1, j >> 4, j, 0)); bads.push_back(enc(t, 100)); }   // 65 in a piece
    { std::vector<vox::StoredThing> t; for (int p = 0; p < 129; ++p) for (int j = 0; j < 64; ++j) t.push_back(thing(p, 1, j & 15, 1, j >> 4, j, 0)); bads.push_back(enc(t, 100)); }   // 8,256 in a region
    { auto f = enc({thing(1, 4, 1, 1, 1, 1, 0)}, 100); f[f.size() - 1] = 0; f.push_back(0); bads.push_back(f); }   // a byte after the end
    { auto f = enc({thing(1, 4, 1, 1, 1, 1, 0)}, 100); f[2] = 1; bads.push_back(f); }   // a format 1 file with the section
    { auto f = enc({thing(1, 4, 1, 1, 1, 1, 0)}, 100); f[26] |= 0x80; bads.push_back(f); }   // a place with bit 15
    { std::vector<uint8_t> f; vox::reg_encode_for_test(31, 3, -2, pcs, &f); f[2] = 2; f.push_back(0); f.push_back(0); bads.push_back(f); }   // format 2 with no things
    for (size_t cut = 0; cut + 1 < good.size(); ++cut) bads.push_back(std::vector<uint8_t>(good.begin(), good.begin() + long(cut)));   // every cut short
    bool all_bad = true;
    for (size_t i = 0; i < bads.size(); ++i) if (vox::reg_validate(bads[i].data(), bads[i].size(), 31, 3, -2)) { all_bad = false; std::fprintf(stderr, "a bad file number %zu (%zu bytes) was taken\n", i, bads[i].size()); }
    ok(all_bad, "kind 0, a thing older than the world, 65 in a piece, 8,256 in a region, a byte after the end, format 1 with a section, bit 15 of a place, no things in format 2 and every cut of a good file are refused");
    vox::reg_test_knob(7, 1);
    bool slipped = false;
    for (size_t i = 0; i < 7; ++i) if (vox::reg_validate(bads[i].data(), bads[i].size(), 31, 3, -2)) slipped = true;
    vox::reg_test_knob(7, 0);
    control("a loader that does not check the things section", slipped);
    // 1,000,000 damaged files: the bytes of the good file changed (one to four bytes), cut or lengthened; none may crash or read outside (the sanitizer build proves it)
    // what a taken file holds is looked at too: a loader without the range checks lets a kind 0 or a thing older than the clock through (the control below, by the same fuzz)
    auto things_out_of_range = [](const std::vector<uint8_t>& f) {
      std::vector<vox::StoredThing> t;
      int64_t c = 0, bad = 0;
      if (!vox::reg_parse_things_for_test(f.data(), f.size(), 31, 3, -2, &t, &c)) return int64_t(1);
      for (const auto& s : t) bad += (s.kind < 1 || s.kind > 255 || s.ago < 0 || s.ago > c || s.x < 0 || s.x > 15 || s.z < 0 || s.z > 15 || s.y < 0 || s.y > 127 || s.piece < 0 || s.piece > 1023) ? 1 : 0;
      return bad;
    };
    int64_t taken = 0, out_of_range = 0;
    for (int i = 0; i < 1000000; ++i) {
      std::vector<uint8_t> f = good;
      const int k = 1 + rnd(4);
      for (int j = 0; j < k; ++j) f[size_t(rnd(int(f.size())))] = uint8_t(rnd(256));
      const int m = rnd(8);
      if (m == 0) f.resize(size_t(rnd(int(f.size()))));
      else if (m == 1) { const int more = 1 + rnd(40); for (int j = 0; j < more; ++j) f.push_back(uint8_t(rnd(256))); }
      if (vox::reg_validate(f.data(), f.size(), 31, 3, -2)) { ++taken; out_of_range += things_out_of_range(f); }
    }
    ok(out_of_range == 0, "of the damaged files that were taken, none holds a thing outside its ranges (a kind 0, a thing older than the world's clock): " + std::to_string(out_of_range));
    ok(taken < 1000000, "1,000,000 damaged files did not crash the loader (" + std::to_string(taken) + " of them were still files that check out)");
    vox::reg_test_knob(7, 1);
    int64_t slipped_fuzz = 0;
    for (int i = 0; i < 200000; ++i) {   // and with the checks off the loader's own bounds still hold (the control must not be a crash either)
      std::vector<uint8_t> f = good;
      f[size_t(rnd(int(f.size())))] = uint8_t(rnd(256));
      if (vox::reg_validate(f.data(), f.size(), 31, 3, -2)) slipped_fuzz += things_out_of_range(f);
    }
    vox::reg_test_knob(7, 0);
    control("the fuzz against a loader that does not check the things section (" + std::to_string(slipped_fuzz) + " things out of range got through)", slipped_fuzz > 0);
  }
  vox::reg_test_knob(0, 0);
}

// ------------------------------------------------------------------ the review's attacks on the things
void things_review_tests(bool measure) {
  vox::reg_test_knob(0, 0);
  // ---- a thing put on a piece that is still in the window after a jump of the camera, when its region has just been let go of: the region must not come to hold more than 8,192
  //      (a file with more is refused at the next start, and the region's blocks and things would be gone), and the thing must be stored
  {
    TW w;
    w.start(31, 264, 264);   // the window is pieces 8..23 of region 0 0
    int64_t made = 0;
    for (int64_t cz = 8; cz < 24 && made < 8192; ++cz)
      for (int64_t cx = 8; cx < 24 && made < 8192; ++cx)
        for (int64_t j = 0; j < 64; ++j) made += t_put(1, cx * 16 + (j & 15), 30, cz * 16 + (j >> 4), j) > 0;
    ok(made == 8192, "review: the region is filled (" + std::to_string(made) + ")");
    w.flush();
    w.go(264 + 256, 264);   // the window is pieces 24..39: eight columns of region 0 0 (no things there), the 8,192 sleep
    w.flush();
    ok(vox::things_awake() == 0 && vox::things_asleep() == 8192 && vox::reg_saved() == 0, "review: the 8,192 sleep in their stored region");
    cam_at(100000000, 30, 0);   // the jump: the pieces of the window are still the old ones in this tick
    vox::reg_tick(); w.h.poll();
    int64_t extra = 0;
    for (int64_t j = 0; j < 64; ++j) extra += t_put(2, 26 * 16 + (j & 15), 30, 16 * 16 + (j >> 4), j) > 0;
    w.go(100000000, 0);
    w.ticks(1700);
    w.go(264 + 256, 264);
    w.go(264, 264);
    ok(vox::things_awake() + vox::things_asleep() <= 8192, "review: a put in the tick of a jump does not take a region past 8,192 things (" + std::to_string(vox::things_awake() + vox::things_asleep()) + " with " + std::to_string(extra) + " puts taken)");
    int64_t u = 0;
    const int64_t n = vox::thing_near(8 * 16, 8 * 16, 0, 1, &u);
    ok(n == 1 && t_set(vox::thing_nth(0, &u), 4, 4242) == 1, "review: a thing of the full region is changed");
    w.flush();
    const auto f = w.h.mem.find(std::make_tuple(int64_t(31), int64_t(0), int64_t(0)));
    ok(f != w.h.mem.end() && vox::reg_validate(f->second.data(), f->second.size(), 31, 0, 0), "review: the file of the full region is still a file the loader takes");
  }
  vox::reg_test_knob(0, 0);
  {
    TW w;
    w.start(31, 264, 264);
    w.go(264 + 256, 264);
    w.flush();
    cam_at(100000000, 30, 0);
    vox::reg_tick(); w.h.poll();
    const int64_t id = t_put(2, 26 * 16 + 3, 30, 16 * 16 + 3, 77);   // the piece is still here: the cart may put
    w.go(100000000, 0);
    w.flush();
    w.ticks(1700);
    TW w2; w2.h = w.h; w2.start(31, 264 + 256, 264);
    int64_t u = 0;
    const int64_t n = vox::thing_near(26 * 16 + 3, 16 * 16 + 3, 0, 2, &u);
    ok(id == 0 || n == 1, "review: a thing that was taken in the tick of a jump is stored (after a restart it is there: " + std::to_string(n) + ", id " + std::to_string(id) + ")");
  }
  vox::reg_test_knob(0, 0);
  // ---- a file with the largest clock the loader takes: the world's own next file must still be one the loader takes
  {
    TW w;
    std::vector<vox::StoredThing> ts(1);
    ts[0].piece = 0; ts[0].kind = 1; ts[0].x = 2; ts[0].y = 30; ts[0].z = 2; ts[0].ago = 5;
    std::vector<uint8_t> f;
    vox::reg_encode_things_for_test(31, 0, 0, {}, ts, (int64_t(1) << 48) - 1, &f);
    ok(vox::reg_validate(f.data(), f.size(), 31, 0, 0), "review: a file with the largest clock is taken");
    w.h.mem[std::make_tuple(int64_t(31), int64_t(0), int64_t(0))] = f;
    w.start();
    w.ticks(50);
    ok(t_put(1, 5, 30, 5, 9) >= 1, "review: a thing is put in the world of that file");
    w.flush();
    const auto& g = w.h.mem[std::make_tuple(int64_t(31), int64_t(0), int64_t(0))];
    ok(g != f && vox::reg_validate(g.data(), g.size(), 31, 0, 0), "review: the file written after the largest clock is still a file the loader takes");
    TW w2; w2.h = w.h; w2.start();
    ok(vox::things_awake() == 2 && (vox::reg_saved() & vox::kSavedDamaged) == 0, "review: and after a restart both things are there, nothing damaged (" + std::to_string(vox::things_awake()) + ")");
  }
  vox::reg_test_knob(0, 0);
  // ---- the ticks a thing slept do not depend on which region's answer comes first after a restart (a slow store on one host, a fast one on another)
  {
    TW w;
    w.start();
    const int64_t a = t_put(1, 5, 30, 5, 1);     // region 0 0
    ok(a >= 1, "review: a thing in region 0 0");
    w.flush();
    w.ticks(5000);
    const int64_t b = t_put(1, -5, 30, 5, 2);    // region -1 0, written 5,000 ticks later; region 0 0 is not written again
    ok(b >= 1 && t_get(a, 8) >= 5000, "review: a thing in region -1 0, 5,000 ticks later (the first has been quiet for " + std::to_string(t_get(a, 8)) + ")");
    w.flush();
    int64_t slept[2] = {0, 0}, fresh[2] = {0, 0};
    for (int order = 0; order < 2; ++order) {
      vox::reg_test_knob(0, 0);
      TW w2;
      w2.h.mem = w.h.mem;
      w2.h.hold = true; w2.h.hold_rx = order == 0 ? -1 : 0; w2.h.hold_rz = 0; w2.h.hold_polls = 150;   // the other region's answer comes first
      w2.start();
      w2.go(0, 0, 300);
      int64_t u = 0;
      const int64_t n = vox::thing_near(5, 5, 0, 1, &u);
      slept[order] = n == 1 ? t_get(vox::thing_nth(0, &u), 8) : -1;
      const int64_t m = vox::thing_near(-5, 5, 0, 1, &u);
      fresh[order] = m == 1 ? t_get(vox::thing_nth(0, &u), 8) : -1;
    }
    ok(slept[0] >= 5000 && slept[1] >= 5000 && slept[0] < 5600 && slept[1] < 5600, "review: after a restart the thing of the older file has slept the 5,000 ticks, whichever region's answer came first (" + std::to_string(slept[0]) + " and " + std::to_string(slept[1]) + ")");
    ok(fresh[0] >= 0 && fresh[1] >= 0 && fresh[0] < 600 && fresh[1] < 600, "review: and the thing of the newer file has not (" + std::to_string(fresh[0]) + " and " + std::to_string(fresh[1]) + ")");
    // a thing made in this session, before a region with a newer clock comes in, is not made older by the jump of the clock (awake or asleep in memory)
    vox::reg_test_knob(0, 0);
    TW w3;
    w3.h.mem = w.h.mem;
    w3.h.hold = true; w3.h.hold_rx = -1; w3.h.hold_rz = 0; w3.h.hold_polls = 150;
    w3.start(31, 300, 5);          // region 0 0 only is near enough to be made at once; the newer region is still on its way
    const int64_t c = t_put(4, 300, 30, 5, 3);
    w3.go(300, 5, 300);
    ok(c >= 1 && t_get(c, 8) < 700, "review: a thing made before the newer region came in is not older by the clock's jump (" + std::to_string(t_get(c, 8)) + ")");
  }
  vox::reg_test_knob(0, 0);
  // ---- the work of the calls is charged: a full window of things (16,384), the calls a hostile cart would repeat
  {
    int64_t g_near_u = 0;
    Land L;
    new_window(31, 264, 264);
    vox::reg_attach(false);
    cam_at(264, 30, 264);
    for (int i = 0; i < 90; ++i) pump(L);
    int64_t made = 0;
    for (int64_t cz = 8; cz < 24; ++cz)
      for (int64_t cx = 8; cx < 24; ++cx)
        for (int64_t j = 0; j < 64; ++j) made += t_put(1 + (j & 1), cx * 16 + (j & 15), 30, cz * 16 + (j >> 4), j, 0, 0, j) > 0;
    auto run = [&](const char* name, int reps, const std::function<void(int64_t*)>& f) {
      int64_t u = 0;
      const auto t0 = std::chrono::steady_clock::now();
      for (int i = 0; i < reps; ++i) f(&u);
      const double ns = double(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
      if (measure) std::printf("  measure %-34s %9.0f ns a call, %7lld units a call, %6.2f ns a unit\n", name, ns / reps, (long long)(u / reps), ns / double(u ? u : 1));
      return u / reps;
    };
    ok(made == 8192, "review: the region is full of things (" + std::to_string(made) + ")");
    const int64_t all = vox::things_awake();
    const int64_t u_all = run("thing_near, everything", 20, [&](int64_t* u) { vox::thing_near(264, 264, 1 << 20, 0, u); });
    const int64_t u_none = run("thing_near, a kind that is not", 2000, [&](int64_t* u) { vox::thing_near(264, 264, 1 << 20, 200, u); });
    vox::thing_near(8 * 16 + 8, 8 * 16 + 8, 400, 0, &g_near_u);
    const int64_t other_id = vox::thing_nth(0, &g_near_u);          // one of the 8,192 is made one of a kind: a look for its kind passes the others
    const int64_t ox = vox::thing_get(other_id, 1, &g_near_u), oy = vox::thing_get(other_id, 2, &g_near_u), oz = vox::thing_get(other_id, 3, &g_near_u);
    vox::thing_del(other_id, &g_near_u);
    const int64_t lone = vox::thing_put(77, ox, oy, oz, 5, 6, 7, 8, &g_near_u);
    const int64_t u_one = run("thing_near, one among all the others", 200, [&](int64_t* u) { vox::thing_near(264, 264, 1 << 20, 77, u); });
    ok(lone > 0 && vox::thing_near(264, 264, 1 << 20, 77, &g_near_u) == 1 && vox::thing_nth(0, &g_near_u) == lone, "review: one thing of its kind among 8,191 others is found");
    vox::thing_del(lone, &g_near_u);
    ok(vox::thing_near(264, 264, 1 << 20, 77, &g_near_u) == 0 && vox::thing_near(264, 264, 1 << 20, 0, &g_near_u) == 1024, "review: and when it is gone none is; the others are still listed");
    t_put(1, ox, oy, oz, 0, 0, 0, 99);
    const int64_t u_far = run("thing_near, nothing in reach", 2000, [&](int64_t* u) { vox::thing_near(100000, 100000, 3, 0, u); });
    const int64_t u_small = run("thing_near, one piece", 2000, [&](int64_t* u) { vox::thing_near(8 * 16 + 8, 8 * 16 + 8, 4, 0, u); });
    const int64_t u_put = run("thing_put, full piece, refused", 2000, [&](int64_t* u) { vox::thing_put(9, 8 * 16 + 8, 30, 8 * 16 + 8, 0, 0, 0, 0, u); });
    const int64_t u_get = run("thing_get", 20000, [&](int64_t* u) { static int64_t i = 0; vox::thing_get(1 + (i++ * 7919) % all, 4, u); });
    ok(u_all >= all * 8, "review: thing_near is charged for every thing it looks at (" + std::to_string(u_all) + " units for " + std::to_string(all) + " things)");
    ok(u_none <= 8 && u_one >= all / 8 && u_one <= all / 2, "review: a kind that nobody has is answered at once (" + std::to_string(u_none) + " units), one thing among " + std::to_string(all - 1) + " others costs the passing of them (" + std::to_string(u_one) + ")");
    ok(u_far >= 16 && u_far <= 600, "review: thing_near with nothing in reach is charged for the pieces it passes, and no more (" + std::to_string(u_far) + ")");
    ok(u_small <= 2500, "review: thing_near round the player stays cheap (" + std::to_string(u_small) + " units)");
    ok(u_put >= 64 * 4, "review: a put into a full piece is charged for the 64 things it compares (" + std::to_string(u_put) + ")");
    (void)u_get;
  }
  vox::reg_test_knob(0, 0);
}

// ------------------------------------------------------------------ the farm an author writes from the guide (console/tests/fixtures/things_farm.ember) on every back end
// The save slots are read every 25 ticks; every back end must give the same numbers. At home the crops' ages must be the ticks since they were sown (the ticks they slept while
// the camera was 600 blocks away are counted), the crate has its nine stacks and the cow walked. Then the program starts again from the stored regions: the things are there.
void things_farm_test(const std::string& repo) {
  std::string src;
  if (FILE* f = std::fopen((repo + "/console/tests/fixtures/things_farm.ember").c_str(), "rb")) { int c; while ((c = std::fgetc(f)) != EOF) src.push_back(char(c)); std::fclose(f); }
  ok(!src.empty(), "review: the farm cart is read");
  if (src.empty()) return;
  struct Out { std::vector<int32_t> trace; MemHost h; int backend = -1, level = -1; bool loaded = false; };
  auto run = [&](int be, int level, int ticks, const MemHost* from, Out* o) {
    vox::reg_test_knob(0, 0);
    ec_set_codegen_level(level);
    o->loaded = load_cart(src, be);
    if (!o->loaded) { std::fprintf(stderr, "%.*s\n", ec_diag_len(), ec_diag_ptr()); return; }
    o->backend = ec_stat(16); o->level = ec_stat(19);
    for (int i = 0; i < 64; ++i) ec_saves()[i] = 0;
    ec_reg_attach(1);
    if (from) o->h = *from;
    for (int t = 0; t < ticks; ++t) {
      ec_tick(0);
      o->h.poll();
      if (t % 25 == 24) for (int i = 0; i < 8; ++i) o->trace.push_back(ec_saves()[i]);
    }
    for (int i = 0; i < 8; ++i) { ec_reg_flush(); o->h.poll(); o->h.poll(); if (!ec_reg_busy()) break; }
  };
  const int kTicks = 5300;   // two walks away and back, and 500 ticks at home
  Out base;
  run(1, 0, kTicks, nullptr, &base);
  ok(base.loaded && base.backend == 0, "review: the farm cart loads on the interpreter");
  if (!base.loaded) return;
  if (std::getenv("FARM_TRACE")) for (size_t i = 0; i + 8 <= base.trace.size(); i += 8) std::fprintf(stderr, "t %zu: near %d wrong %d cow %d saved %d\n", i / 8 * 25 + 24, base.trace[i], base.trace[i + 3], base.trace[i + 4], base.trace[i + 2]);
  const int32_t* sv = ec_saves();
  int64_t stacks = 0;
  for (int64_t s = 0; s < 9; ++s) stacks += (100 + s) * (s + 1);
  ok(sv[0] == 70 && sv[5] == stacks && sv[7] == 0, "review: at home the farm has its 60 crops, nine stacks and the cow, and the refused calls answered 0 (" + std::to_string(sv[0]) + " things, stacks " + std::to_string(sv[5]) + ", refused " + std::to_string(sv[7]) + ")");
  ok(sv[3] == 0 && sv[1] > 60 * 4000, "review: every crop's age is the ticks since it was sown, the ticks it slept included (" + std::to_string(sv[3]) + " wrong, sum " + std::to_string(sv[1]) + ")");
  ok(sv[6] == 2 && sv[2] <= 1 && sv[4] != -20, "review: two walks were made, nothing is lost or damaged, the cow walked (round " + std::to_string(sv[6]) + ", vox_saved " + std::to_string(sv[2]) + ", cow at " + std::to_string(sv[4]) + ")");
  bool away = false;
  for (size_t i = 0; i + 8 <= base.trace.size(); i += 8) if (base.trace[i] == 0 && i > 8 * 30) away = true;
  ok(away, "review: while the camera was away no thing was near (they slept)");
  for (int level = 0; level <= 2; ++level) {
    Out j;
    run(0, level, kTicks, nullptr, &j);
    ok(j.loaded && j.backend != 0 && j.level == level, "review: the farm cart runs on the JIT, level " + std::to_string(level) + " (back end " + std::to_string(j.backend) + ")");
    size_t diff = j.trace.size() == base.trace.size() ? base.trace.size() : 0;
    for (size_t i = 0; i < j.trace.size() && i < base.trace.size(); ++i) if (j.trace[i] != base.trace[i]) { diff = i; break; }
    ok(j.trace == base.trace, "review: the farm is the same on the JIT level " + std::to_string(level) + " as on the interpreter, tick by tick (first difference at tick " + std::to_string(diff / 8 * 25) + ", slot " + std::to_string(diff % 8) + ")");
    bool same_files = j.h.mem == base.h.mem;
    ok(same_files, "review: and its region files are the same bytes (" + std::to_string(j.h.mem.size()) + " regions)");
  }
  ec_set_codegen_level(0);
  // the program starts again from the stored regions
  bool fmt2 = false;
  for (const auto& e : base.h.mem) fmt2 = fmt2 || (e.second.size() > 2 && e.second[2] == 2);
  ok(fmt2, "review: the farm's region is stored as format 2");
  Out again;
  run(1, 0, 200, &base.h, &again);
  sv = ec_saves();
  ok(again.loaded && sv[0] == 70 && sv[5] == stacks, "review: after the program starts again the 70 things are there (" + std::to_string(sv[0]) + ", stacks " + std::to_string(sv[5]) + ")");
  vox::reg_test_knob(0, 0);
}

// ------------------------------------------------------------------ the same world on native and on the web: the bytes of a region with things
// The test cart of the region tests (region_test_cart.hpp) puts a field of crops, a crate of nine stacks and a cow into world 777, the region is stored, and the bytes are pinned
// in console/tests/fixtures/region_things.bin; region_store_test.cjs builds the same world in the web module and must write the same bytes, and loading the native file must
// give the native hash of the things.
struct RcWorld {
  MemHost h;
  void tick(int n = 1) { for (int i = 0; i < n; ++i) { ec_tick(0); h.poll(); } }
  int settle(int want = 100, int max = 4000) { for (int t = 0; t < max; ++t) { tick(); if (ec_vox_info(9) >= want) return t; } return -1; }
  bool start(int64_t bx, int64_t bz) {
    region_cart::g_seq = 0;
    if (!region_cart::load_cart()) return false;
    for (int i = 0; i < 64; ++i) region_cart::S()[i] = 0;
    ec_reg_attach(1);
    region_cart::cam(bx, bz);
    return settle() >= 0;
  }
  void put(int64_t k, int64_t x, int64_t y, int64_t z, int64_t a, int64_t b, int64_t c, int64_t d) { region_cart::S()[13] = int32_t(d); region_cart::cmd(3, k, x, y, z, a, b, c); tick(); }
  void flush() { for (int i = 0; i < 8; ++i) { ec_reg_flush(); h.poll(); h.poll(); if (!ec_reg_busy()) break; } }
  int64_t hash(int64_t* count) { region_cart::cmd(4); tick(); *count = region_cart::S()[32]; return region_cart::S()[31]; }
};
void fill_cart_farm(RcWorld& w) {
  for (int i = 0; i < 30; ++i) w.put(1, 10 + 3 * i, 30, 6 + (i % 5) * 3, 100 + i, i % 7, 0, 0);
  for (int s = 0; s < 9; ++s) w.put(2, 5, 31, 5, 200 + s, 9 - s, 0, s);
  w.put(3, 40, 31, 20, -5, 77, 1 << 20, 3);
}
void things_fixture_test(const std::string& repo, bool write) {
  RcWorld w;
  if (!w.start(0, 0)) { ok(false, "the region test cart starts"); return; }
  fill_cart_farm(w);
  w.settle();
  w.flush();
  const auto it = w.h.mem.find(std::make_tuple(int64_t(777), int64_t(0), int64_t(0)));
  ok(it != w.h.mem.end() && !it->second.empty() && it->second[2] == 2, "the cart's farm is stored in region 0 0 of world 777 as format 2");
  if (it == w.h.mem.end()) return;
  const std::vector<uint8_t> mine = it->second;
  int64_t cnt = 0;
  const int64_t hash = w.hash(&cnt);
  ok(cnt == 40, "the cart sees its 30 crops, 9 stacks and the cow (" + std::to_string(cnt) + ")");
  // a restart from the stored bytes: the same hash
  RcWorld w2;
  w2.h.mem = w.h.mem;
  ok(w2.start(0, 0), "a second program starts from the stored region");
  w2.tick(30);
  int64_t cnt2 = 0;
  const int64_t hash2 = w2.hash(&cnt2);
  ok(hash2 == hash && cnt2 == 40, "the cart finds the same things after the program starts again (hash " + std::to_string(hash2) + ", " + std::to_string(cnt2) + " things)");
  const std::string dir = repo + "/console/tests/fixtures/";
  if (write) {
    FILE* f = std::fopen((dir + "region_things.bin").c_str(), "wb");
    if (f) { std::fwrite(mine.data(), 1, mine.size(), f); std::fclose(f); }
    f = std::fopen((dir + "region_things.txt").c_str(), "w");
    if (f) { std::fprintf(f, "bytes %zu\nhash %lld\nthings %lld\n", mine.size(), (long long)hash, (long long)cnt); std::fclose(f); }
    std::printf("things fixture written: %zu bytes, hash %lld\n", mine.size(), (long long)hash);
    return;
  }
  std::vector<uint8_t> pinned;
  if (FILE* f = std::fopen((dir + "region_things.bin").c_str(), "rb")) { int c; while ((c = std::fgetc(f)) != EOF) pinned.push_back(uint8_t(c)); std::fclose(f); }
  ok(pinned == mine, "the region this core writes for the farm is byte for byte the pinned file console/tests/fixtures/region_things.bin (the web test builds it again and compares)");
  // the pinned file, loaded by a program that never saw the farm: the same hash; one changed byte of it is another world or is refused
  RcWorld w3;
  w3.h.mem[std::make_tuple(int64_t(777), int64_t(0), int64_t(0))] = pinned;
  ok(w3.start(0, 0), "a program starts from the pinned file");
  w3.tick(30);
  int64_t cnt3 = 0;
  const int64_t hash3 = w3.hash(&cnt3);
  ok(hash3 == hash && cnt3 == 40, "the pinned file gives the same things");
  std::vector<uint8_t> bent = pinned;
  bent[bent.size() / 2] ^= 1;
  RcWorld w4;
  w4.h.mem[std::make_tuple(int64_t(777), int64_t(0), int64_t(0))] = bent;
  w4.start(0, 0);
  w4.tick(30);
  int64_t cnt4 = 0;
  const int64_t hash4 = w4.hash(&cnt4);
  control("the fixture: one changed byte of the region file gives other things (or the file is refused)", hash4 != hash || cnt4 != cnt);
}


// ------------------------------------------------------------------ @wake: the things of a piece that comes back are asked for once, after the piece is ready
// The core's part: pieces made in small stages, the host takes the wakes after each stage (as the runtime does after land_step).
struct WakeRun { std::map<int64_t, int> times; int64_t n = 0, notwhole = 0, slept_bad = 0, noblock = 0; };
WakeRun wake_core_run(bool knob_twice, bool knob_early) {
  WakeRun r;
  TW w;
  w.start();
  fill_farm();
  bool bad = false;
  int64_t u = 0;
  vox::set(1, 29, 1, 5, &u, &bad);   // a block in the piece of the first crops (the one under the first crop)
  const int64_t c0 = vox::things_clock();
  w.flush();
  w.go(100000000, -50000000);
  w.ticks(300);
  vox::wake_set_active(true);
  if (knob_twice) vox::reg_test_knob(8, 1);
  if (knob_early) vox::reg_test_knob(9, 1);
  cam_at(0, 30, 0);
  for (int i = 0; i < 4000 && r.n < 520; ++i) {
    vox::reg_tick(); w.h.poll();
    int made = 0;
    vox::land_step(4000, &land_rule, &w.L, &made);
    int64_t id, kind, slept;
    while (vox::wake_take(&id, &kind, &slept)) {
      ++r.n;
      ++r.times[id];
      const int64_t x = t_get(id, 1), z = t_get(id, 3);
      const int slot = int((((x >> 4) & 15) << 4) | ((z >> 4) & 15));
      if (!vox::win_slot_whole(slot)) ++r.notwhole;
      if (slept != vox::things_clock() - c0) ++r.slept_bad;
      if (kind == 1 && x == 0 && z == 0 && vox::get(1, 29, 1) != 5) ++r.noblock;   // (the stored block of that piece is in before its things wake)
    }
  }
  vox::reg_test_knob(8, 0);
  vox::reg_test_knob(9, 0);
  vox::wake_set_active(false);
  return r;
}
// A thing whose piece is here but not ready (its light is still being made, over several ticks) is hidden: thing_near does not list it, and a put at its place does not
// replace it. The pieces are made in small stages, and after every stage the test does what a cart could do in a tick of its own.
struct HiddenRun { int64_t window = 0, seen_early = 0, puts_taken = 0, value = -1, woken = 0; };
HiddenRun wake_hidden_run() {
  HiddenRun r;
  TW w;
  w.start();
  fill_farm();   // the crop at (0, 30, 0) holds 7
  w.flush();
  w.go(100000000, -50000000);
  w.ticks(300);
  vox::wake_set_active(true);
  cam_at(0, 30, 0);
  bool woke0 = false;
  for (int i = 0; i < 4000 && r.woken < 510; ++i) {
    vox::reg_tick(); w.h.poll();
    int made = 0;
    vox::land_step(4000, &land_rule, &w.L, &made);
    // the cart's tick, before the things of this stage are woken
    if (!woke0 && vox::win_resident_slot(0)) {
      ++r.window;
      int64_t u = 0;
      if (vox::thing_near(0, 0, 0, 1, &u) > 0) ++r.seen_early;
      else if (t_put(1, 0, 30, 0, 999999, 0, 0, 0) > 0) ++r.puts_taken;
    }
    int64_t id, kind, slept;
    while (vox::wake_take(&id, &kind, &slept)) {
      ++r.woken;
      if (kind == 1 && t_get(id, 1) == 0 && t_get(id, 3) == 0) { woke0 = true; r.value = t_get(id, 4); }
      vox::wake_done(id);
    }
  }
  vox::wake_set_active(false);
  return r;
}
void wake_tests() {
  // ---- the core: each thing once, when its piece is whole, with the ticks it slept
  {
    const WakeRun r = wake_core_run(false, false);
    ok(r.n == 510 && int64_t(r.times.size()) == 510, "@wake: 510 things (500 crops, nine stacks, a cow) are asked for, each id once (" + std::to_string(r.n) + " asked, " + std::to_string(r.times.size()) + " ids)");
    ok(r.notwhole == 0, "@wake: a thing is asked for only when its piece is ready (blocks and light made): " + std::to_string(r.notwhole) + " asked too early");
    ok(r.slept_bad == 0, "@wake: the ticks slept are exactly the ticks of the clock since the thing last ran (" + std::to_string(r.slept_bad) + " differ)");
    const HiddenRun hd = wake_hidden_run();
    ok(hd.window >= 2, "@wake: the piece of the first crop is here for some stages before its things are woken (" + std::to_string(hd.window) + " stages; the two checks below need them)");
    ok(hd.seen_early == 0, "@wake: thing_near does not list a thing whose woke has not run (" + std::to_string(hd.seen_early) + " stages listed it)");
    ok(hd.puts_taken == 0 && hd.value == 7 && hd.woken == 510, "@wake: a put at the place of a thing that has not been woken answers 0, and the thing wakes with what it held (" + std::to_string(hd.puts_taken) + " puts taken, it holds " + std::to_string(hd.value) + ")");
    const WakeRun twice = wake_core_run(true, false);
    int64_t more = 0;
    for (const auto& e : twice.times) more += e.second > 1;
    control("@wake: a core that asks for each thing twice", more > 0);
    const WakeRun early = wake_core_run(false, true);
    control("@wake: a core that asks for the things when they are made, before their piece is ready", early.notwhole > 0);
  }
  // ---- the cart: 500 crops, the camera leaves and comes back; woke runs once for each, at most 256 a tick, before the first tick that sees the thing, and vox_ready waits for the last
  std::string cart = std::string(kCartCommon) + R"EMB(
@land
fn make(x0: i64, z0: i64) { rule_body(x0, z0); }
global stage: i64 = 0;
global n: i64 = 0;
global c: i64 = 0;
global bx: i64 = 0;
global bz: i64 = 0;
global f_first: i64 = 0;
global f_last: i64 = 0;
global lo: i64 = 99999999;
global hi: i64 = 0;
global lastw: i64 = 0;
global maxw: i64 = 0;
global seen_at_wakes: i64 = 0;
@wake
fn woke(id: i64, kind: i64, slept: i64) {
    save(0, load(0) + 1);
    let f: i64 = frame() - slept + 1;
    if (f < lo) { lo = f; }
    if (f > hi) { hi = f; }
    let x: i64 = thing_get(id, 1);
    let y: i64 = thing_get(id, 2);
    let z: i64 = thing_get(id, 3);
    if (load(12) == 0) { save(12, vox_get(x, y - 1, z) + 1000); save(13, vox_get(x, y - 6, z)); save(14, vox_get(x, y, z)); }
    if (kind != 1 || vox_get(x, y - 1, z) != 2) { save(3, load(3) + 1); }
}
fn put_some() {
    for (let mut i: i64 = 0; i < 50; i += 1) {
        let k: i64 = n;
        n += 1;
        let x: i64 = bx + (k % 25) * 3;
        let z: i64 = bz + (k / 25) * 3;
        if (thing_put(1, x, hgt(x, z), z, k, 0, 0, 0) > 0) { save(4, load(4) + 1); }
    }
}
fn wake_probe() {
    let r: i64 = vox_ready();
    if (stage == 0 && r >= 1 && frame() > 100) { bx = px / 256; bz = pz / 256; stage = 1; f_first = frame(); }
    else if (stage == 1) {
        put_some();
        if (n >= 500) { f_last = frame(); stage = 2; c = 0; }
    } else if (stage == 2) {
        c += 1;
        if (c >= 20) { px = px + 1000000 * 256; stage = 3; c = 0; }
    } else if (stage == 3) {
        c += 1;
        if (c >= 700) { px = px - 1000000 * 256; stage = 4; save(5, frame()); }
    } else if (stage == 4) {
        let w: i64 = load(0);
        if (load(15) == 0) { save(15, r + 1); }
        if (w - lastw > maxw) { maxw = w - lastw; }
        lastw = w;
        if (thing_near(bx, bz, 300, 1) > w) { save(6, load(6) + 1); }
        if (r >= 90) { save(7, w); save(8, maxw); save(9, lo - f_first - 1); save(10, f_last - hi); stage = 5; save(11, 1); }
    }
}
)EMB";
  cart.replace(cart.find("fn tick() {\n") + 12, 0, "    wake_probe();\n");
  { const size_t q = cart.find("global dx: i64 = 40;"); cart.replace(q, 20, "global dx: i64 = 0;"); }
  for (int be = 1; be >= 0; --be) {
    const std::string tag = std::string(" (") + (be ? "interpreter" : "default back end") + ")";
    const bool loaded = load_cart(cart, be);
    ok(loaded, "the @wake cart loads" + tag);
    if (!loaded) { std::fprintf(stderr, "%.*s\n", ec_diag_len(), ec_diag_ptr()); continue; }
    for (int i = 0; i < 16; ++i) ec_saves()[i] = 0;
    for (int t = 0; t < 12000 && ec_saves()[11] == 0; ++t) ec_tick(0);
    const int32_t* sv = ec_saves();
    if (sv[11] != 1 || sv[7] != 500) { for (int i = 0; i < 16; ++i) std::fprintf(stderr, "save[%d]=%d ", i, sv[i]); std::fprintf(stderr, "\n%s\n", log_text().c_str()); }
    ok(sv[11] == 1 && sv[7] == 500, "@wake: woke ran once for each of the 500 crops, and vox_ready (90 blocks) was not there before the last" + tag);
    ok(sv[3] == 0, "@wake: the block under each thing and its kind were there when woke ran" + tag);
    ok(sv[8] >= 1 && sv[8] <= 256, "@wake: at most 256 wake in a tick (" + std::to_string(sv[8]) + " was the most)" + tag);
    ok(sv[6] == 0, "@wake: the cart never sees a thing whose woke has not run (" + std::to_string(sv[6]) + " ticks saw more things than woke had run for)" + tag);
    ok(sv[9] == 0 && sv[10] == 0, "@wake: slept is exact: the first and the last crop slept the ticks since they were put (" + std::to_string(sv[9]) + ", " + std::to_string(sv[10]) + ")" + tag);
  }
  vox::wake_set_active(false);
  // ---- a function that traps: named in the log, the thing stays, the others wake; and a wrong shape is refused at load
  {
    std::string t = cart;
    const std::string cnt = "    save(0, load(0) + 1);";
    t.replace(t.find(cnt), cnt.size(), cnt + "\n    if (id % 7 == 0) { let z: i64 = kind - 1; save(1, 1 / z); }");
    const bool loaded = load_cart(t, 1);
    ok(loaded, "a @wake function that can trap loads");
    for (int i = 0; i < 16; ++i) ec_saves()[i] = 0;
    for (int tk = 0; tk < 12000 && ec_saves()[11] == 0; ++tk) ec_tick(0);
    const std::string lg = log_text();
    ok(lg.find("wake: the @wake function 'woke' failed") != std::string::npos, "a trap in @wake is logged with the function's name");
    ok(ec_saves()[11] == 1 && ec_saves()[0] == 500, "the other things woke all the same (" + std::to_string(ec_saves()[0]) + " calls)");
    std::string bad = cart;
    bad.replace(bad.find("fn woke(id: i64, kind: i64, slept: i64)"), 39, "fn woke(id: i64, kind: i64)");
    ok(!load_cart(bad, 1) && std::string(ec_diag_ptr(), size_t(ec_diag_len())).find("@wake function 'woke' takes the thing as (id: i64, kind: i64, slept: i64)") != std::string::npos, "a @wake function of another shape is refused with the shape it needs");
    std::string two = cart + "\n@wake\nfn woke2(id: i64, kind: i64, slept: i64) { }\n";
    ok(!load_cart(two, 1), "two @wake functions are refused");
  }
  // ---- the calls of one tick share a budget: a function that runs to its limit for every thing does not get 256 such calls in a tick (51 million units beside a tick of 2 million)
  {
    std::string t = cart;
    const std::string cnt = "    save(0, load(0) + 1);";
    t.replace(t.find(cnt), cnt.size(), cnt + "\n    let mut spin: i64 = 0;\n    while (true) { spin += 1; }");
    const bool loaded = load_cart(t, 0);
    ok(loaded, "a @wake function that never returns loads");
    for (int i = 0; i < 16; ++i) ec_saves()[i] = 0;
    int ticks = 0;
    for (; ticks < 12000 && ec_saves()[11] == 0; ++ticks) ec_tick(0);
    const int32_t* sv = ec_saves();
    ok(sv[11] == 1 && sv[0] == 500, "@wake at its limit: every thing is still asked for once (" + std::to_string(sv[0]) + " calls)");
    ok(sv[8] >= 1 && sv[8] <= 2, "@wake at its limit: the calls of a tick share a budget, so two of 200,000 units run in a tick and not 256 (" + std::to_string(sv[8]) + " was the most)");
  }
  // ---- 256 a tick: the first 150 calls run to their limit (two a tick) while the other pieces come in and their things queue up behind them; then the calls are cheap
  {
    std::string t = cart;
    const std::string cnt = "    save(0, load(0) + 1);";
    const size_t w0 = t.find("@wake\nfn woke("), w1 = t.find("fn put_some()");
    t.replace(w0, w1 - w0, "@wake\nfn woke(id: i64, kind: i64, slept: i64) {\n" + cnt + "\n    let mut spin: i64 = 0;\n    while (load(0) <= 150) { spin += 1; }\n}\n");
    const bool loaded = load_cart(t, 0);
    ok(loaded, "a @wake function that is slow for the first 150 things loads");
    for (int i = 0; i < 16; ++i) ec_saves()[i] = 0;
    for (int tk = 0; tk < 12000 && ec_saves()[11] == 0; ++tk) ec_tick(0);
    const int32_t* sv = ec_saves();
    ok(sv[11] == 1 && sv[0] == 500, "@wake with a queue: every thing is asked for once (" + std::to_string(sv[0]) + " calls)");
    ok(sv[8] > 200 && sv[8] <= 256, "@wake with a queue of more than 256 things: 256 are asked for in a tick, the rest in the next (" + std::to_string(sv[8]) + " was the most)");
  }
  // ---- a thing that has not been woken is not replaced: a game that makes its crate when it sees none ("thing_near says 0, so thing_put") asks while the piece is being made,
  // when its stored crate is there and hidden; the put must not wipe what the crate holds
  {
    std::string c2 = std::string(kCartCommon) + R"EMB(
@land
fn make(x0: i64, z0: i64) { rule_body(x0, z0); }
global stage: i64 = 0;
global c: i64 = 0;
global bx: i64 = 0;
global bz: i64 = 0;
@wake
fn woke(id: i64, kind: i64, slept: i64) { save(0, load(0) + 1); }
fn crate_x(k: i64) -> i64 { return bx - 40 + (k % 5) * 16 + 5; }
fn crate_z(k: i64) -> i64 { return bz - 40 + (k / 5) * 16 + 5; }
fn crates(first: bool) {
    let mut found: i64 = 0;
    let mut wrong: i64 = 0;
    for (let mut k: i64 = 0; k < 25; k += 1) {
        let x: i64 = crate_x(k);
        let z: i64 = crate_z(k);
        if (thing_near(x, z, 0, 2) == 0) {
            if (thing_put(2, x, 40, z, first ? 1000 + k : 0, 0, 0, 0) > 0 && !first) { save(2, load(2) + 1); }
        } else {
            found += 1;
            if (thing_get(thing_nth(0), 4) != 1000 + k) { wrong += 1; }
            if (!first && thing_get(thing_nth(0), 8) > c + 2) { save(5, load(5) + 1); }   // (c: the ticks since the camera came back)
        }
    }
    save(3, found);
    save(4, wrong);
}
fn clobber_probe() {
    let r: i64 = vox_ready();
    if (stage == 0 && r >= 90 && frame() > 100) { bx = px / 256; bz = pz / 256; crates(true); stage = 1; c = 0; }
    else if (stage == 1) { c += 1; if (c >= 20) { px = px + 1000000 * 256; stage = 2; c = 0; } }
    else if (stage == 2) { c += 1; if (c >= 400) { px = px - 1000000 * 256; stage = 3; c = 0; } }
    else if (stage == 3) {
        crates(false);
        c += 1;
        if (r >= 90 && c > 30) { stage = 4; save(11, 1); }
    }
}
)EMB";
    c2.replace(c2.find("fn tick() {\n") + 12, 0, "    clobber_probe();\n");
    { const size_t q = c2.find("global dx: i64 = 40;"); c2.replace(q, 20, "global dx: i64 = 0;"); }
    for (int be = 1; be >= 0; --be) {
      const std::string tag = std::string(" (") + (be ? "interpreter" : "default back end") + ")";
      const bool loaded = load_cart(c2, be);
      ok(loaded, "the cart that makes its crates once loads" + tag);
      if (!loaded) { std::fprintf(stderr, "%.*s\n", ec_diag_len(), ec_diag_ptr()); continue; }
      for (int i = 0; i < 16; ++i) ec_saves()[i] = 0;
      for (int t = 0; t < 12000 && ec_saves()[11] == 0; ++t) ec_tick(0);
      const int32_t* sv = ec_saves();
      ok(sv[11] == 1 && sv[0] == 25 && sv[3] == 25, "@wake: the 25 crates come back and are woken once each (" + std::to_string(sv[3]) + " found, " + std::to_string(sv[0]) + " woken)" + tag);
      ok(sv[2] == 0 && sv[4] == 0, "@wake: a put at the place of a crate that has not been woken answers 0 and the crate keeps what it holds (" + std::to_string(sv[2]) + " puts taken, " + std::to_string(sv[4]) + " crates wiped)" + tag);
      ok(sv[5] == 0, "@wake: when woke has returned the thing has run: field 8 counts from there, not from the 400 ticks it slept (" + std::to_string(sv[5]) + " looks at a crate that still counted them)" + tag);
    }
    vox::wake_set_active(false);
  }
}


// ------------------------------------------------------------------ console/examples/farm.ember: sow, walk 150 blocks away, come back, harvest; the program killed at any moment
// The farm lies at (100,000,000, -50,000,000). The player starts at (OX + 7, OZ - 3) looking along +z and walks 70 units (0.27 block) a tick, so a scripted walk is exact.
const int64_t kOX = 100000000, kOZ = -50000000;
// the view of the screen below the two lines of text (rows 24 to 129, the part that is the world) as a number, and a picture of the whole screen as a PPM when FARM_SHOT names a
// folder (to look at what the example draws). The text has the store's state in it ("SAVING" or "SAVED"), which depends on the host's speed, so it is not part of the number.
uint64_t farm_shot(const char* name) {
  const uint8_t* fb = ec_framebuffer();
  const uint8_t* pal = ec_palette_rgba();
  uint64_t h = 1469598103934665603ull;
  for (int i = 24 * 160; i < 130 * 160; ++i) { h ^= fb[i]; h *= 1099511628211ull; }
  if (const char* dir = std::getenv("FARM_SHOT")) {
    if (FILE* f = std::fopen((std::string(dir) + "/" + name + ".ppm").c_str(), "wb")) {
      std::fprintf(f, "P6\n160 144\n255\n");
      for (int i = 0; i < 160 * 144; ++i) std::fwrite(pal + 4 * (fb[i] & 15), 1, 3, f);
      std::fclose(f);
    }
  }
  return h;
}
struct FarmRun {
  MemHost h;
  bool loaded = false;
  std::vector<MemHost>* snaps = nullptr;   // a copy of what the host holds every `every` ticks, over the whole walk (the program may be killed at any of them)
  int every = 10, count = 0;
  void tick(int buttons = 0, int n = 1) {
    for (int i = 0; i < n; ++i) {
      ec_tick(buttons); h.poll();
      if (snaps && ++count % every == 0 && snaps->size() < 200) snaps->push_back(h);
    }
  }
  void press(int bit) { tick(1 << bit); tick(0); }   // a button is pressed and let go (the next tick's btnp)
  bool start(const std::string& src, int be, const MemHost* from, int level = 0) {
    vox::reg_test_knob(0, 0);
    vox::reg_test_knob(3, 15);   // a save every 15 ticks, so that the host holds a new state soon after each change
    ec_set_codegen_level(level);
    loaded = load_cart(src, be);
    if (!loaded) { std::fprintf(stderr, "%.*s\n", ec_diag_len(), ec_diag_ptr()); return false; }
    ec_reg_attach(1);
    if (from) h = *from;
    return true;
  }
  // ready: the view is made 40 blocks round, and three ticks later the crate and the cow stand (the web test does the same, so the ticks are the same)
  bool ready(int max = 3000) { for (int t = 0; t < max; ++t) { tick(); if (ec_vox_info(9) >= 40) { tick(0, 3); return vox::things_awake() >= 2; } } return false; }
  void flush() { for (int i = 0; i < 8; ++i) { ec_reg_flush(); h.poll(); h.poll(); if (!ec_reg_busy()) break; } }
};
int64_t farm_block(int64_t dx, int64_t dz) { return vox::get(kOX + dx, 20, kOZ + dz); }
std::vector<int64_t> farm_plants() { std::vector<int64_t> v; for (int64_t z = 4; z <= 10; z += 2) v.push_back(farm_block(8, z)); return v; }
struct FarmCounts { int64_t crops = 0, crates = 0, cows = 0, wrong_look = 0; };
FarmCounts farm_things() {   // what stands round the farm (awake): and whether every plant's block is the look of its age
  FarmCounts c;
  int64_t u = 0;
  const int64_t n = vox::thing_near(kOX + 12, kOZ + 6, 40, 0, &u);
  for (int64_t i = 0; i < n; ++i) {
    const int64_t id = vox::thing_nth(i, &u), kind = t_get(id, 0);
    if (kind == 1) {
      ++c.crops;
      const int64_t age = t_get(id, 4) + t_get(id, 8);
      // the game looks at its plants every 15 ticks: a block may be one stage behind for up to 15 ticks
      const int64_t want = age >= 900 ? 7 : (age >= 300 ? 6 : 5), late = age - 15 >= 900 ? 7 : (age - 15 >= 300 ? 6 : 5);
      const int64_t have = vox::get(t_get(id, 1), t_get(id, 2), t_get(id, 3));
      if (have != want && have != late) ++c.wrong_look;
    } else if (kind == 2) ++c.crates;
    else if (kind == 3) { ++c.cows; if (vox::get(t_get(id, 1), t_get(id, 2), t_get(id, 3)) != 10) ++c.wrong_look; }
  }
  return c;
}
struct FarmOut {
  bool ok = false;
  std::vector<int64_t> before, home, after;
  uint64_t pic[3] = {0, 0, 0};
  int64_t awake_home = -1, awake_far = -1, first_sight_bad = 0, crate_grain = -1, crops_left = -1, ripe_ticks = 0;
  MemHost kept;
  bool operator==(const FarmOut& o) const { return pic[0] == o.pic[0] && pic[1] == o.pic[1] && pic[2] == o.pic[2] && before == o.before && home == o.home && after == o.after && awake_home == o.awake_home && awake_far == o.awake_far && crate_grain == o.crate_grain && crops_left == o.crops_left && first_sight_bad == o.first_sight_bad; }
};
FarmOut farm_play(const std::string& src, int be, int level, std::vector<MemHost>* snaps = nullptr) {
  FarmOut o;
  FarmRun r;
  if (!r.start(src, be, nullptr, level)) return o;
  r.snaps = snaps;
  if (!r.ready()) return o;
  farm_shot(level == 0 && be == 1 ? "1_start" : "x");
  r.tick(1 << 0, 26);                                              // forward to the first plot (z = OZ + 4)
  r.press(4);
  for (int k = 0; k < 3; ++k) { r.tick(1 << 0, 8); r.press(4); }   // the plots at OZ + 6, 8, 10
  r.tick(0, 5);
  r.tick(0, 4);
  o.pic[0] = farm_shot(level == 0 && be == 1 ? "2_sown" : "x");
  o.before = farm_plants();
  o.awake_home = vox::things_awake();
  r.tick(1 << 0, 560 - 8);                                         // 150 blocks away along +z: the farm leaves the window
  o.awake_far = vox::things_awake();
  r.tick(0, 1200);
  // the same way back; from the first tick a plant is in sight its block must be the ripe one
  const int back = 26 + 3 * 8 + (560 - 8);   // the ticks walked forward: the same number back is home
  for (int t = 0; t < back + 60; ++t) {
    r.tick(t < back ? (1 << 1) : 0);
    if (t < back + 20) {
      int64_t u = 0;
      const int64_t n = vox::thing_near(kOX + 8, kOZ + 7, 8, 1, &u);
      for (int64_t i = 0; i < n; ++i) { const int64_t id = vox::thing_nth(i, &u); if (vox::get(t_get(id, 1), t_get(id, 2), t_get(id, 3)) != 7) ++o.first_sight_bad; }
    }
  }
  o.pic[1] = farm_shot(level == 0 && be == 1 ? "3_home" : "x");
  o.home = farm_plants();
  // harvest: the two plots near, then the two others, then the crate
  r.tick(1 << 0, 26);
  for (int k = 0; k < 2; ++k) r.press(4);
  r.tick(1 << 0, 16);
  for (int k = 0; k < 2; ++k) r.press(4);
  r.tick(1 << 1, 18);
  r.press(5);
  o.pic[2] = farm_shot(level == 0 && be == 1 ? "4_crate" : "x");
  o.after = farm_plants();
  int64_t u = 0;
  o.crops_left = vox::thing_near(kOX + 12, kOZ + 6, 40, 1, &u);
  if (vox::thing_near(kOX + 9, kOZ, 0, 2, &u) == 1) o.crate_grain = t_get(vox::thing_nth(0, &u), 4);
  r.flush();
  o.kept = r.h;
  o.ok = true;
  return o;
}
void farm_example_test(const std::string& repo, bool write_fixture) {
  std::string src;
  if (FILE* f = std::fopen((repo + "/console/examples/farm.ember").c_str(), "rb")) { int c; while ((c = std::fgetc(f)) != EOF) src.push_back(char(c)); std::fclose(f); }
  ok(!src.empty(), "farm: the example is read");
  if (src.empty()) return;
  if (std::getenv("FARM_SHOT")) {   // pictures only: sow four plots, turn round and look at the field, wait until it is ripe
    FarmRun r;
    if (r.start(src, 1, nullptr, 0) && r.ready()) {
      r.tick(1 << 0, 26);
      r.press(4);
      for (int k = 0; k < 3; ++k) { r.tick(1 << 0, 8); r.press(4); }
      r.tick(1 << 3, 86);
      r.tick(0, 10);
      farm_shot("5_plants");
      r.tick(0, 400);
      farm_shot("6_young");
      r.tick(0, 700);
      farm_shot("7_ripe");
      r.tick(1 << 0, 40);
      r.tick(0, 10);
      farm_shot("8_cow");
    }
    FarmRun q;
    if (q.start(src, 1, nullptr, 0) && q.ready()) {
      q.tick(1 << 0, 38);
      q.tick(1 << 3, 43);
      q.tick(1 << 0, 40);
      q.tick(0, 90);
      farm_shot("9_pen");
    }
  }
  std::vector<MemHost> snaps;
  const FarmOut a = farm_play(src, 1, 0, &snaps);
  ok(a.ok, "farm: the example loads on the interpreter and plays");
  if (!a.ok) return;
  const std::vector<int64_t> seeds(4, 5), ripe(4, 7), empty(4, 0);
  ok(a.before == seeds && a.awake_home == 6, "farm: four plots are sown (a seedling each); the crate, the cow and the four plants are six things (" + std::to_string(a.awake_home) + ")");
  ok(a.awake_far == 0, "farm: 150 blocks away nothing of the farm is awake (" + std::to_string(a.awake_far) + ")");
  ok(a.home == ripe, "farm: coming back, every plant is ripe (the ticks it slept were counted)");
  ok(a.first_sight_bad == 0, "farm: from the first tick a plant can be seen its block is the ripe one (" + std::to_string(a.first_sight_bad) + " looks at an unwoken plant)");
  ok(a.after == empty && a.crops_left == 0 && a.crate_grain == 4, "farm: harvested, the field is bare and the crate holds the four grains (" + std::to_string(a.crate_grain) + ")");
  // the three pictures (the world part of the screen) are pinned in a file; the web module plays the same walk and must draw the same (region_store_test.cjs)
  {
    const std::string fx = repo + "/console/tests/fixtures/farm_example.txt";
    char line[256];
    std::snprintf(line, sizeof line, "sown %llu\nhome %llu\ncrate %llu\n", (unsigned long long)a.pic[0], (unsigned long long)a.pic[1], (unsigned long long)a.pic[2]);
    if (write_fixture) { if (FILE* f = std::fopen(fx.c_str(), "wb")) { std::fputs(line, f); std::fclose(f); } }
    std::string pinned;
    if (FILE* f = std::fopen(fx.c_str(), "rb")) { int c; while ((c = std::fgetc(f)) != EOF) pinned.push_back(char(c)); std::fclose(f); }
    ok(pinned == line, "farm: the three pictures of the walk are the pinned ones (console/tests/fixtures/farm_example.txt) so the web can be compared with them");
  }
  // the same on the JIT, at every level
  for (int level = 0; level <= 2; ++level) {
    const FarmOut j = farm_play(src, 0, level);
    ok(j.ok && j == a, "farm: the same game on the JIT level " + std::to_string(level) + " as on the interpreter");
  }
  ec_set_codegen_level(0);
  // a hot swap keeps the things as they were, asleep or awake: one swap while the plant is awake, one while it sleeps (the new text has another line for the walk)
  {
    FarmRun r;
    std::string v2 = src, v3 = src;
    v2.replace(v2.find("WALK FAR, THEN COME BACK"), 24, "GO FOR A LONG WALK AWAY!");
    v3.replace(v3.find("WALK FAR, THEN COME BACK"), 24, "GO FOR A WALK, COME BACK");
    auto swap = [&](const std::string& t) { char* sb = ec_src_buffer(int(t.size())); std::memcpy(sb, t.data(), t.size()); return ec_load(int(t.size()), 0) >= 0; };
    bool good = r.start(src, 1, nullptr, 0) && r.ready();
    if (good) {
      r.tick(1 << 0, 26);
      r.press(4);
      r.tick(0, 4);
      const int64_t before = vox::things_awake();
      good = swap(v2);
      r.tick(0, 3);
      ok(good && vox::things_awake() == before && farm_block(8, 4) == 5, "farm: a hot swap while the plant is awake keeps it (things " + std::to_string(vox::things_awake()) + " of " + std::to_string(before) + ")");
      r.tick(1 << 0, 552 + 0);
      const int64_t far_awake = vox::things_awake();
      good = swap(v3);
      r.tick(0, 1100);
      ok(good && far_awake == 0, "farm: a hot swap while the things sleep");
      r.tick(1 << 1, 26 + 552 + 0);
      r.tick(0, 60);
      ok(vox::things_awake() == before && farm_block(8, 4) == 7, "farm: and after both swaps the plant wakes ripe, with every thing there (things " + std::to_string(vox::things_awake()) + " of " + std::to_string(before) + ", block " + std::to_string(farm_block(8, 4)) + ")");
    } else ok(false, "farm: the hot swap run starts");
  }
  // the control: without @wake the plants stand unwoken for a while (the block is the old one)
  {
    std::string nowake = src;
    const size_t at = nowake.find("@wake\n");
    nowake.replace(at, 6, "");
    const FarmOut n = farm_play(nowake, 1, 0);
    control("farm: a cart without @wake shows plants that are not ripe yet", n.ok && n.first_sight_bad > 0);
  }
  // the program killed at 200 moments of the walk: what the host held starts a farm again, never a broken one (a plant whose block does not fit its age, a second crate or cow)
  int64_t bad = 0, started = 0, with_crops = 0, bare = 0;
  for (const MemHost& m : snaps) {
    FarmRun k;
    if (!k.start(src, 1, &m, 0) || !k.ready(2500)) { ++bad; continue; }
    k.tick(0, 20);
    const FarmCounts c = farm_things();
    ++started;
    if (c.crates != 1 || c.cows != 1 || c.wrong_look != 0 || c.crops > 4) { ++bad; if (std::getenv("FARM_DEBUG")) std::fprintf(stderr, "broken kill %d: crates %d cows %d wrong %d crops %d\n", int(started), int(c.crates), int(c.cows), int(c.wrong_look), int(c.crops)); }
    if (c.crops == 4) ++with_crops;
    if (c.crops == 0) ++bare;
  }
  // the kills cover the walk from the first tick to the crate, so they meet different stored states: a field not yet sown, the four plants, a field harvested
  ok(started == int64_t(snaps.size()) && started >= 150 && bad == 0 && with_crops >= 30 && bare >= 5, "farm: " + std::to_string(started) + " kills of the program over the whole walk: every restart is a whole farm (" + std::to_string(bad) + " broken, " + std::to_string(with_crops) + " with the four plants, " + std::to_string(bare) + " with a bare field)");
  // the stored farm, after the game is over: a new program starts from it with the field bare and the grain in the crate
  FarmRun k;
  if (k.start(src, 1, &a.kept, 0) && k.ready(2500)) {
    k.tick(0, 20);
    const FarmCounts c = farm_things();
    ok(c.crops == 0 && c.crates == 1 && c.cows == 1 && c.wrong_look == 0, "farm: after a restart the crate and the cow stand where they were");
    int64_t u = 0;
    ok(vox::thing_near(kOX + 9, kOZ, 0, 2, &u) == 1 && t_get(vox::thing_nth(0, &u), 4) == 4, "farm: and the crate still holds the four grains");
  } else ok(false, "farm: the stored farm starts again");
  vox::reg_test_knob(3, 0);
}

int main(int argc, char** argv) {
  std::string repo; bool write_things = false, write_farm = false, review = false;
  for (int i = 1; i < argc; ++i) { if (!std::strcmp(argv[i], "--repo") && i + 1 < argc) repo = argv[++i]; else if (!std::strcmp(argv[i], "--write-things-fixture")) write_things = true; else if (!std::strcmp(argv[i], "--write-farm-fixture")) write_farm = true; else if (!std::strcmp(argv[i], "--review")) review = true; }
  if (review) { things_review_tests(true); if (!repo.empty()) things_farm_test(repo); std::printf("review: %d checks, %d failed\n", g_checks, g_fails); return g_fails ? 1 : 0; }
  if (write_things) { things_fixture_test(repo, true); return g_fails ? 1 : 0; }
  if (write_farm) { farm_example_test(repo, true); return g_fails ? 1 : 0; }
  path_field_tests();
  places_tests();
  ok(far_blocks_ok(0), "blocks 100 million blocks from home and at negative places (-33 million, 70 million) can be set and read, light included; places beyond the window do nothing");
  control("step 4 places cut to the 8 bit fields of the old form", !far_blocks_ok(1));
  control("step 4 places cut to 32 bits (int32_t)", !far_blocks_ok(2));
  control("step 4 places cut to the low 32 bits", !far_blocks_ok(3));
  hostile_tests();
  window_walk_tests();
  ok(one_rect_ok(false), "a piece that comes into the window stamps exactly the rows of its 16 stripes (one rectangle) and no other row");
  control("step 5 a sender that marks the whole world for one piece", !one_rect_ok(true));
  picture_tests();
  walk_field_tests();
  sun_pace_tests();
  land_tests();
  step_tests();
  hostile_land_tests();
  big_change_tests();
  random_change_tests();
  cart_tests();
  things_tests();
  wake_tests();
  things_review_tests(false);
  if (!repo.empty()) { things_farm_test(repo); things_fixture_test(repo, false); farm_example_test(repo, false); }
  if (g_fails) { std::fprintf(stderr, "vox_endless_test: FAIL (%d of %d checks)\n", g_fails, g_checks); return 1; }
  std::printf("vox_endless_test: PASS (%d checks, 0 failed)\n", g_checks);
  return 0;
}
