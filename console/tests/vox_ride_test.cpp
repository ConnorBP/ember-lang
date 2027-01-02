// vox_ride_test: is the land of the Long Land made as fast as one rides? (docs/planning/plan_LONG_LAND.md 5.4, "Why 10 blocks a second is the limit for everything")
// Cairnlight's own text (the bundle) with a camera that rides over its endless land at a given speed, straight ahead and on the diagonal. Everything is counted in units, so the
// answer is the same on every computer and nothing here looks at a clock:
//   the near land: how many blocks round the eye are ready at the least; the horizon: how many cells of the far map round the eye are exact (and coarse) at the least;
//   the units a far cell and a near piece cost; the bytes the chip is sent a tick (the planner and the far map's rectangles, as a host asks for them).
//   vox_ride_test --repo DIR                the test: 10 blocks a second, two seeds, straight and diagonal, and the controls
//   vox_ride_test --repo DIR --ride BLOCKS_PER_SECOND DX DZ [--ticks N] [--seed S] [--from X Z] [--time]     one ride, its numbers (--time: with milliseconds)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "console_vox.hpp"
#include "console_vox_far.hpp"
#include "console_vox_gpu.hpp"
#include "console_vox_internal.hpp"
#include "ember_console.hpp"

namespace vox = ember::console::vox;

namespace {
int g_checks = 0, g_fails = 0;
void ok(bool c, const std::string& what) {
  ++g_checks;
  if (!c) ++g_fails;
  std::printf("%s %s\n", c ? "ok  " : "FAIL", what.c_str());
}

struct Ride { double speed = 10; int dx = 1, dz = 0; int ticks = 3600, warm = 5000; int64_t x = 2000, z = 1000; int seed = 0; };
struct Seen {
  int ready = 1 << 20, round = 1 << 20, exact = 1 << 20, coarse = 1 << 20;
  double cell = 0, cells_tick = 0, far_tick = 0, piece = 0, land_tick = 0, rule = 0, bytes = 0, far_bytes = 0, sun_bytes = 0, calls = 0, ms = 0, land_ms = 0, far_ms = 0, far_max = 0;
  double worst_ms = 0;
  int64_t sun_looked = 0, sun_bad = 0;   // cells of the far map whose sun's byte was worked out again, and how many were wrong
  bool claimed = true;   // the core never says more cells are exact than are
  int64_t bytes_max = 0, pieces = 0;
};

// A host's three copies of the world, made from the planner's ops alone, as the texture of a chip holds them.
struct Host {
  std::vector<uint8_t> cells[3], map[3];
  int knob = 0;      // the controls: 1 the last column of a part is left out, 2 the last row of a part of the map
  int64_t parts = 0, looked = 0, bad_cells = 0, bad_light = 0, bad_map = 0, ready_bad = 0;
  void run(int n) {
    const uint8_t* src = ec_vox_cells();
    const uint8_t* hp = ec_vox_heights();
    for (int i = 0; i < n; ++i) {
      const int kind = ec_vox_op(i, 0), c = ec_vox_op(i, 1), r = ec_vox_op(i, 2), len = ec_vox_op(i, 3);
      parts += kind == 4 || kind == 5;
      if (kind == 0) { cells[c].assign(size_t(len) * 2048, 0xEE); map[c].assign(size_t(vox::kMapW) * vox::kMapH * 4, 0xEE); }
      else if (kind == 2) std::memcpy(&map[c][size_t(r) * 1024], hp + size_t(r) * 1024, size_t(len) * 1024);
      else if (kind == 5) { const int m = (len & 0xFFFF) - ((knob & 2) ? 1 : 0), k = (len >> 16) & 15, w = (len >> 24) & 31; for (int q = 0; q < m; ++q) std::memcpy(&map[c][(size_t(r + q) * 256 + size_t(k) * 16) * 4], hp + (size_t(r + q) * 256 + size_t(k) * 16) * 4, size_t(w) * 64); }
      else {   // a piece or a part of one: here by the cells' own order, not the texture's
        const int slot = r & 255, plane = kind == 3 ? len : (r >> 8) & 1;
        const int x0 = kind == 3 ? 0 : len & 15, x1 = kind == 3 ? 15 : (len >> 4) & 15, z0 = kind == 3 ? 0 : (len >> 8) & 15;
        int z1 = kind == 3 ? 15 : (len >> 12) & 15;
        if ((knob & 1) && kind == 4 && z1 > z0) --z1;
        for (int x = x0; x <= x1; ++x) { const size_t at = (size_t((slot >> 4) * 16 + x) * 256 + size_t((slot & 15) * 16 + z0)) * 64 + (plane ? size_t(4194304) : 0); std::memcpy(&cells[c][at], src + at, size_t(z1 - z0 + 1) * 64); }
      }
    }
  }
  // What the copy that is drawn from holds of every piece that did not change since it was made is the world: which block each cell holds, and the light in the light's plane.
  void check() {
    const int c = ec_vox_info(7);
    if (c < 0) return;
    const uint32_t gen = vox::gpu_display_gen();
    const uint8_t* src = ec_vox_cells();
    const uint8_t* hp = ec_vox_heights();
    const bool plane = vox::state().xl_on;
    for (int u = 0; u < 256; ++u) {
      if (!vox::win_slot_whole(u) || vox::g_piece_stamp[u] > gen) continue;
      ++looked;
      bool cb = false, lb = false, mb = false;
      for (int x = (u >> 4) * 16; x < (u >> 4) * 16 + 16; ++x) {
        const size_t at = (size_t(x) * 256 + size_t(u & 15) * 16) * 64;
        for (size_t k = at; k < at + 1024; ++k) { const uint8_t a = src[k], b = cells[c][k]; cb = cb || (plane ? ((a & 0x80) ? !(b & 0x80) : a != b) : a != b); }
        if (plane) {
          for (size_t k = at; k < at + 1024; ++k) { const uint8_t a = src[k]; const uint8_t want = !(a & 0x80) && a != 0 && vox::state().blk[a].open ? uint8_t(vox::state().xl[k] | 0x80) : a; lb = lb || cells[c][4194304 + k] != want; }
        }
        mb = mb || std::memcmp(&map[c][(size_t(x) * 256 + size_t(u & 15) * 16) * 4], hp + (size_t(x) * 256 + size_t(u & 15) * 16) * 4, 64) != 0;
      }
      bad_cells += cb; bad_light += lb; bad_map += mb;
    }
  }
};
std::string g_cart, g_cart_file;   // (--cart: another text of the game, to see what a change of its rule costs)
bool load_cart(const std::string& repo) {
  std::ifstream f(g_cart_file.empty() ? repo + "/console/carts/cairnlight.ember" : g_cart_file, std::ios::binary);
  if (!f) { std::fprintf(stderr, "no cart in %s\n", repo.c_str()); return false; }
  g_cart.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  const std::string head = "@on_tick\nfn tick() {";
  const size_t at = g_cart.find(head);
  if (at == std::string::npos) { std::fprintf(stderr, "the cart has no tick()\n"); return false; }
  g_cart.replace(at, head.size(), "fn cl_inner_tick() {");
  // the camera's place is in 1/65,536 block, so that a speed in blocks a second has no rounding worth a name
  g_cart += R"E(
global rd_t: i64 = 0; global rd_x: i64 = 0; global rd_z: i64 = 0; global rd_vx: i64 = 0; global rd_vz: i64 = 0; global rd_seed: i64 = 0; global rd_warm: i64 = 0; global rd_yaw: i64 = 0;
@on_tick
fn tick() {
    gl_force = 1;
    if (rd_t == 0) { ll_load_pictures(); ll_load_blocks(); g_world = 3; g_mode = M_PLAY; g_set_view = 2; g_ll_seed = rd_seed; vox_endless(1); }
    rd_t += 1;
    if (rd_t > rd_warm) { rd_x += rd_vx; rd_z += rd_vz; }
    let x: i64 = rd_x >> 8; let z: i64 = rd_z >> 8; let y: i64 = 40 * 256;
    g_time = 9000 + rd_t; g_px = x; g_py = y; g_pz = z; g_wet = 0; g_mprog = 0;
    view_setup(x, y + EYE, z, rd_yaw, 0 - 60, false); gl_mx = 0 - 1; gl_my = 0 - 1; gl_mz = 0 - 1;
    vox_mark(0 - 1, 0, 0); set_sky(); gl_draw();
}
)E";
  return true;
}
void set(const char* name, int64_t v) {
  if (!ember::console::debug::write_global_i64(name, v)) std::fprintf(stderr, "no global %s\n", name);
}
Seen ride(const Ride& r, bool timed, Host* host = nullptr) {
  Seen s;
  ec_vox_gpu_reset();   // the host begins with nothing
  char* buf = ec_src_buffer(int(g_cart.size()));
  std::memcpy(buf, g_cart.data(), g_cart.size());
  if (ec_load(int(g_cart.size()), 1) < 0) { std::fprintf(stderr, "%s\n", ec_diag_ptr()); std::exit(2); }
  const double len = std::sqrt(double(r.dx * r.dx + r.dz * r.dz));
  const double v = r.speed * 65536.0 / 60.0;
  set("rd_x", r.x * 65536); set("rd_z", r.z * 65536);
  set("rd_vx", int64_t(std::llround(v * r.dx / len))); set("rd_vz", int64_t(std::llround(v * r.dz / len)));
  set("rd_seed", r.seed); set("rd_warm", r.warm);
  uint32_t far_seen = 0;
  std::vector<vox::FarRect> rects(256);
  const int settle = 240;   // the first ticks of the ride are not judged
  int64_t bytes = 0, far_bytes = 0, sun_bytes = 0, calls = 0, n = 0;
  for (int t = 0; t < r.warm + r.ticks; ++t) {
    if (t == r.warm + settle) { vox::prof_reset(); vox::far_prof_reset(); }
    const auto t0 = std::chrono::steady_clock::now();
    ec_tick(0);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const int nops = ec_vox_plan(512 * 1024);
    if (host) { host->run(nops); if (t % 37 == 0) host->check(); }
    const int64_t b = vox::gpu_stat(1), c = vox::gpu_stat(0);
    const int nr = vox::far_rects(far_seen, rects.data(), 256);
    int64_t fb = nr < 0 ? vox::kFarBytes : 0;
    for (int i = 0; i < nr; ++i) fb += int64_t(rects[size_t(i)].w) * rects[size_t(i)].h * 4;
    far_seen = vox::far_stamp();
    int64_t sb = 0;
    for (int i = 0; i < 3; ++i) { sb += int64_t(ec_sun_rows(i, 1)) * 2048; ec_sun_sent(i); }
    if (t < r.warm + settle) continue;
    int64_t u = 0;
    s.ready = std::min(s.ready, int(vox::ready_radius(&u)));
    if (t % 97 == 0) { int n1 = 0; s.sun_bad += vox::far_sun_wrong(&n1); s.sun_looked += n1; }
    if (t % 8 == 0) { const int looked = vox::far_round_looked(); s.round = std::min(s.round, looked); s.claimed = s.claimed && vox::far_ok_round() <= looked; }
    s.exact = std::min(s.exact, vox::far_ok_exact());
    s.coarse = std::min(s.coarse, vox::far_ok_cells());
    bytes += b; far_bytes += fb; sun_bytes += sb; calls += c + std::max(nr, 1); ++n;
    s.bytes_max = std::max(s.bytes_max, b + fb + sb);
    s.ms += ms; s.worst_ms = std::max(s.worst_ms, ms);
  }
  const vox::Prof& p = vox::prof();
  const vox::FarProf& f = vox::far_prof();
  s.pieces = p.pieces;
  s.cell = f.calls ? double(f.units) / double(f.calls) : 0;
  s.cells_tick = double(f.calls) / double(n);
  s.far_tick = double(f.units) / double(n);
  s.piece = p.pieces ? double(p.spent) / double(p.pieces) : 0;
  s.rule = p.pieces ? double(p.rule_units) / double(p.pieces) : 0;
  s.land_tick = double(p.spent) / double(n);
  s.bytes = double(bytes) / double(n); s.far_bytes = double(far_bytes) / double(n); s.sun_bytes = double(sun_bytes) / double(n); s.calls = double(calls) / double(n);
  s.ms /= double(n); s.far_ms = double(f.ns) / 1e6 / double(n); s.land_ms = double(p.ns[0] + p.ns[1] + p.ns[2] + p.ns[3]) / 1e6 / double(n);
  s.far_max = double(f.worst_ns) / 1e6;
  std::printf("RIDE %.1f blocks a second (%d, %d) seed %d from %lld, %lld: ready %d blocks, far map round %d cells, exact %d, coarse %d; a far cell %.0f units, %.1f cells and %.0f units a tick; %lld pieces, %.0f units each (rule %.0f), %.0f a tick; sent %.0f (land) + %.0f (far) + %.0f (sun) bytes a tick in %.1f calls (most %lld)\n",
              r.speed, r.dx, r.dz, r.seed, (long long)r.x, (long long)r.z, s.ready, s.round, s.exact, s.coarse, s.cell, s.cells_tick, s.far_tick, (long long)s.pieces, s.piece, s.rule, s.land_tick, s.bytes, s.far_bytes, s.sun_bytes, s.calls, (long long)s.bytes_max);
  if (timed) std::printf("     TIME a tick %.3f ms (worst %.3f), of it land %.3f, far map %.3f (worst %.3f; the real land's cells %.3f, the sun's sweep %.3f)\n", s.ms, s.worst_ms, s.land_ms, s.far_ms, s.far_max, double(f.sync_ns) / 1e6 / double(n), double(f.sun_ns) / 1e6 / double(n));
  std::fflush(stdout);
  return s;
}
}  // namespace

int main(int argc, char** argv) {
  std::string repo = ".";
  Ride r;
  ec_vox_rects(1);   // as the hosts do
  bool one = false, timed = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--repo" && i + 1 < argc) repo = argv[++i];
    else if (a == "--ride" && i + 3 < argc) { one = true; r.speed = std::atof(argv[i + 1]); r.dx = std::atoi(argv[i + 2]); r.dz = std::atoi(argv[i + 3]); i += 3; }
    else if (a == "--ticks" && i + 1 < argc) r.ticks = std::atoi(argv[++i]);
    else if (a == "--warm" && i + 1 < argc) r.warm = std::atoi(argv[++i]);
    else if (a == "--seed" && i + 1 < argc) r.seed = std::atoi(argv[++i]);
    else if (a == "--from" && i + 2 < argc) { r.x = std::atoll(argv[i + 1]); r.z = std::atoll(argv[i + 2]); i += 2; }
    else if (a == "--time") timed = true;
    else if (a == "--cart" && i + 1 < argc) g_cart_file = argv[++i];
    else if (a == "--knob" && i + 1 < argc) vox::far_test_knob(std::atoi(argv[++i]));   // (console_vox_far.cpp: 32 the exact cells in squares one by one, 64 the pieces looked at again for light)
    else if (a == "--rects" && i + 1 < argc) ec_vox_rects(std::atoi(argv[++i]));
    else { std::fprintf(stderr, "what is %s?\n", a.c_str()); return 2; }
  }
  if (!load_cart(repo)) return 2;
  ec_set_backend(0);
  ec_set_codegen_level(2);
  ec_shade_host(1);
  if (one) { ride(r, timed); return 0; }
  // Ten blocks a second is the carts' top speed (CT_VMAX). What must stand ahead of them: the real blocks as far as the near view goes (96), the exact far cells as far as the view does (120 cells of 4 blocks).
  const auto name = [](const Ride& q) { return std::to_string(int(q.speed)) + " blocks a second, " + std::to_string(q.dx) + " " + std::to_string(q.dz) + ", seed " + std::to_string(q.seed); };
  const auto holds = [](const Seen& s) { return s.ready >= vox::kFarNear && s.round >= 120 && s.coarse >= 120; };
  for (const Ride& q : {Ride{10, 1, 0, 3000, 5000, 2000, 1000, 0}, Ride{10, 1, 1, 3000, 5000, 2000, 1000, 0}, Ride{10, -1, 1, 3000, 5000, -3000, 5000, 47517}, Ride{10, 0, -1, 3000, 5000, 700, -900, 71274}}) {
    Host h;
    const Seen s = ride(q, false, &h);
    ok(holds(s), name(q) + ": the land is made ahead (" + std::to_string(s.ready) + " of 96 blocks ready, " + std::to_string(s.round) + " of 120 far cells exact, " + std::to_string(s.coarse) + " at least coarse)");
    ok(s.claimed, name(q) + ": the core never says more cells are exact than are");
    ok(s.sun_looked > 20000 && s.sun_bad == 0, name(q) + ": the sun's byte of the far cells is the one worked out cell by cell (" + std::to_string(s.sun_looked) + " looked at, " + std::to_string(s.sun_bad) + " wrong)");
    ok(h.looked > 5000 && h.bad_cells == 0 && h.bad_light == 0 && h.bad_map == 0, name(q) + ": what the chip was sent is the land (" + std::to_string(h.looked) + " pieces compared; " + std::to_string(h.bad_cells) + ", " + std::to_string(h.bad_light) + ", " + std::to_string(h.bad_map) + " differ)");
  }
  {   // the controls: the ways of before do not hold, and a host that leaves something out is seen
    const Ride q{10, 1, 1, 3000, 5000, 2000, 1000, 0};
    const Ride fast{12, 1, 1, 3000, 5000, 2000, 1000, 0};   // (faster than any cart, so that the two ways are told apart: the square just holds 10 since a cell costs less)
    vox::far_test_knob(32 | 128);
    const Seen old = ride(fast, false);
    vox::far_test_knob(0);
    const Seen now = ride(fast, false);
    ok(!holds(old) && holds(now), "control: at 12 blocks a second the diagonal does not hold with the square of far cells, one at a time (" + std::to_string(old.round) + " cells), and holds with the round (" + std::to_string(now.round) + ")");
    Host a, b;
    a.knob = 1; b.knob = 2;
    Ride shorter = q;
    shorter.ticks = 600;
    ride(shorter, false, &a);
    ride(shorter, false, &b);
    ok(a.bad_light > 0 && b.bad_map > 0, "control: a column or a row that a host leaves out is seen (" + std::to_string(a.bad_light) + ", " + std::to_string(b.bad_map) + " pieces)");
    // a host of before (an older page with this module) that never said it can carry out the ops of kinds 4 and 5: whole pieces and whole rows, and the same land
    Host o;
    ec_vox_rects(0);
    const Seen whole = ride(shorter, false, &o);
    ec_vox_rects(1);
    const Seen parts = ride(shorter, false);
    ok(o.parts == 0 && o.looked > 5000 && o.bad_cells == 0 && o.bad_light == 0 && o.bad_map == 0, "a host that did not ask gets no parts, and what it was sent is the land (" + std::to_string(o.looked) + " pieces compared)");
    ok(parts.bytes * 3 < whole.bytes, "in parts less than a third is sent (" + std::to_string(int(parts.bytes)) + " of " + std::to_string(int(whole.bytes)) + " bytes a tick)");
  }
  std::printf(g_fails ? "vox_ride_test: FAIL (%d of %d)\n" : "vox_ride_test: PASS (%d failed of %d checks)\n", g_fails, g_checks);
  return g_fails ? 1 : 0;
}
