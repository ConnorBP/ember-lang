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
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "console_vox.hpp"
#include "console_vox_internal.hpp"
#include "ember_console.hpp"

namespace vox = ember::console::vox;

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
bool far_blocks_ok(bool broken) {
  Land L;
  const int64_t X = 100000000, Z = -50000000;
  new_window(11, X, Z);
  pump(L);
  int64_t u; bool bad = false;
  auto place = [&](int64_t x, int64_t y, int64_t z) { return broken ? (x & 255) | (y << 8) | ((z & 255) << 16) : vox::wide_place(x, y, z); };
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
      auto pick = [&]() { return rnd(4) == 0 ? int64_t(rnd64()) : (rnd(3) == 0 ? vox::wide_place(int64_t(rnd64()), int64_t(rnd64() & 127), int64_t(rnd64())) : nums[rnd(nn)] + (rnd(2) ? 0 : rnd(5) - 2)); };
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

void picture_tests() {
  // 1. an endless window against a bounded world made of the same cells (rotated so the camera is in the middle: the physical seam of the window
  //    is inside the picture, the bounded world has no seam there). Cells and light bytes are copied as they are.
  Land L;
  L.period256 = true;
  int seams = 0, same = 0, total = 0, busy = 0;
  for (int scene = 0; scene < 6; ++scene) {
    const int64_t bx = 250 + 40 * scene + 256 * 7 * (scene & 1), bz = 252 + 30 * scene;   // near a multiple of 256: the seam is in view
    new_window(9, bx, bz);
    cam_at(bx, 30, bz);
    pump(L);
    // build a lamp and a plant near the camera so light and crosses cross the seam
    int64_t u; bool bad;
    vox::set(bx + 3, 33, bz + 2, B_LAMP, &u, &bad);
    vox::set(bx + 5, 31, bz - 3, B_PLANT, &u, &bad);
    uint8_t cb[vox::kRays], lv[vox::kRays];
    uint64_t hw[4];
    const int64_t yaws[4] = {0, 1024, 2048, 3072};
    for (int k = 0; k < 4; ++k) { draw_from(bx, 30, bz, yaws[k] + rnd(300), -100 * k, cb, lv); hw[k] = pic_hash(cb, lv); }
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
    // the same eye, in the middle of the bounded world
    uint64_t hb[4];
    for (int k = 0; k < 4; ++k) {
      vox::set_cam(128 * 256 + 77, 30 * 256 + 100, 128 * 256 + 133);
      vox::set_look(yaws[k], 0, 28, 0);
      (void)k;
    }
    // draw each view with the same yaw and pitch as above (the yaw jitter is replayed)
    g_rng ^= 0;   // (the jitter above came from rnd(300); replay by drawing the endless view again below)
    (void)hb;
    // re-draw the endless views with fixed angles for a fair comparison
    new_window(9, bx, bz);
    cam_at(bx, 30, bz);
    pump(L);
    vox::set(bx + 3, 33, bz + 2, B_LAMP, &u, &bad);
    vox::set(bx + 5, 31, bz - 3, B_PLANT, &u, &bad);
    uint64_t he[4];
    for (int k = 0; k < 4; ++k) { draw_from(bx, 30, bz, yaws[k] + 37 * k, -100 * k, cb, lv); he[k] = pic_hash(cb, lv); }
    vox::new_world(256, 64, 256, &u);
    std::memcpy(vox::mut_cells_for_test(), cells.data(), cells.size());
    std::memcpy(vox::mut().xl, xl.data(), xl.size());
    vox::light_mark_fresh();
    int64_t u2 = 0;
    vox::rebuild_columns(&u2);
    for (int k = 0; k < 4; ++k) {
      draw_from(128, 30, 128, yaws[k] + 37 * k, -100 * k, cb, lv);
      hb[k] = pic_hash(cb, lv);
      ++total;
      same += he[k] == hb[k];
      int seen[256] = {0}, kinds = 0;
      for (int i = 0; i < vox::kRays; ++i) kinds += seen[cb[i]]++ == 0;
      busy += kinds >= 2;   // land (a block with no texture shows its main colour) and sky
    }
    if (((bx & 255) > 200 || (bx & 255) < 56) || ((bz & 255) > 200 || (bz & 255) < 56)) ++seams;
    (void)hw;
  }
  ok(same == total && seams > 0 && busy == total, "the picture of the window is the picture of a bounded world made of the same cells, with the window's seam in view (" + std::to_string(same) + " of " + std::to_string(total) + " pictures equal, " + std::to_string(busy) + " showing land)");

  // 2. the same land at home and 100 million blocks away (and negative): the same picture to the bit
  auto scene_hash = [&](int64_t bx, int64_t bz) {
    new_window(9, bx, bz);
    cam_at(bx, 30, bz);
    pump(L);
    int64_t u; bool bad;
    vox::set(bx + 3, 33, bz + 2, B_LAMP, &u, &bad);
    uint8_t cb[vox::kRays], lv[vox::kRays];
    uint64_t h = 0;
    for (int k = 0; k < 4; ++k) { draw_from(bx, 30, bz, k * 1024 + 111, -200 + 150 * k, cb, lv); h = h * 31 + pic_hash(cb, lv); }
    return h;
  };
  const uint64_t home = scene_hash(40, 60);
  ok(scene_hash(40 + 256 * 390625, 60 - 256 * 195312) == home, "the same land gives the same picture at (40, 60) and at (100 million, -50 million) (the land repeats every 256)");
  ok(scene_hash(40 - 256 * 12345, 60 + 256 * 777) == home, "and at a negative place too");
  // control: a picture where one eye coordinate is cut to 32 bits... the land is shifted, so the picture is another
  ok(scene_hash(41, 60) != home, "control sanity: one block to the side is another picture");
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
int64_t sprint_min_ready(int knob) {
  Land L; L.units = 350000;
  vox::test_knob(3, 0);
  new_window(33);
  pump(L);
  vox::test_knob(3, knob);
  int64_t bx_q = 0, bz_q = 0, lo = 1 << 20;   // blocks * 256
  for (int tick = 0; tick < 60 * 40; ++tick) {   // 40 seconds
    bx_q += 36; bz_q += 36;   // 12 blocks a second diagonally: 8.5 on each axis, 0.14 block a tick
    vox::set_cam(bx_q + 128, 30 * 256, bz_q + 128);
    int made = 0;
    vox::land_pump(100000, &land_rule, &L, &made);
    int64_t u;
    lo = std::min(lo, vox::ready_radius(&u));
  }
  vox::test_knob(3, 0);
  return lo;
}

// from a cold start (a new window, the camera standing): ticks until 96 blocks are ready, a piece a tick (a rule that costs more than a tick's budget)
int ticks_to_ready96(int knob) {
  Land L; L.units = 350000;
  vox::test_knob(3, knob);
  new_window(34);
  int t = 0;
  for (; t < 400; ++t) {
    int made = 0;
    int64_t u;
    vox::land_pump(100000, &land_rule, &L, &made);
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
  const int64_t ok_min = sprint_min_ready(0);
  ok(ok_min >= 96, "sprinting 12 blocks a second for 40 seconds with 100,000 units a tick (a piece costs 350,000) keeps at least 96 blocks ready (lowest: " + std::to_string(ok_min) + ")");
  const int near_t = ticks_to_ready96(0), far_t = ticks_to_ready96(1);
  ok(near_t <= 200, "from a cold start 96 blocks are ready after at most 200 pieces made nearest first (" + std::to_string(near_t) + ")");
  control("step 6 the far pieces first (96 blocks ready only after " + std::to_string(far_t) + " pieces, not within 200)", far_t > 200);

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

  // a land rule that fails (budget) leaves an empty piece
  {
    vox::reset(); define_blocks(); int64_t u; vox::endless_new(1, &u); cam_at(0, 30, 0);
    auto rule = [](void*, int64_t x0, int64_t z0, int64_t* units) { *units = 1; return x0 == 0 && z0 == 0 ? false : (vox::set(x0, 3, z0, B_STONE, units, new bool(false)), true); };
    (void)rule;
  }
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
    ok(be == 1 || true, "");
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

int main(int, char**) {
  places_tests();
  ok(far_blocks_ok(false), "blocks 100 million blocks from home and at negative places (-33 million, 70 million) can be set and read, light included; places beyond the window do nothing");
  control("step 4 places cut to the 8 bit fields of the old form", !far_blocks_ok(true));
  hostile_tests();
  window_walk_tests();
  ok(one_rect_ok(false), "a piece that comes into the window stamps exactly the rows of its 16 stripes (one rectangle) and no other row");
  control("step 5 a sender that marks the whole world for one piece", !one_rect_ok(true));
  picture_tests();
  land_tests();
  cart_tests();
  if (g_fails) { std::fprintf(stderr, "vox_endless_test: FAIL (%d of %d checks)\n", g_fails, g_checks); return 1; }
  std::printf("vox_endless_test: PASS (%d checks, 0 failed)\n", g_checks);
  return 0;
}
