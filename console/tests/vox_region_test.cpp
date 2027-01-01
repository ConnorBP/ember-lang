// vox_region_test: what the player built in an endless block world is kept by region (console/core/console_vox_region.cpp, the files of console/native/region_store.hpp).
// Every check that proves a rule has a control: the same check run against the rule broken on purpose, which must be caught ("control <name>: caught").
//   hostile   a stranger's region file is checked before anything is kept: every number, the key it is for; fuzzed
//   restart   a tower, a pit, 5,000 blocks of walking, the program started again, back: every block there (at home and 100 million blocks out); the far map shows the pit
//   walking   ten minutes of walking over land that was only looked at writes nothing (no file, no request)
//   rate      changes are written at most every 30 seconds, only the regions that changed
//   damage    a damaged copy falls back to the other, a region with no good copy is never overwritten and the game is told
//   full      a store that is full loses nothing that was saved, the game is told, and the changes are written when there is room
//   worlds    several worlds side by side, one erased
//   timing    what a save and a load cost in a tick (printed)
// Prints "vox_region_test: PASS" on success.
#include <algorithm>
#include <fstream>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <vector>
#include <unistd.h>

#include "../native/blob_store.hpp"
#include "../native/region_store.hpp"
#include "region_test_cart.hpp"
#include "console_vox.hpp"
#include "console_vox_internal.hpp"
#include "console_vox_region.hpp"
#include "ember_console.hpp"

namespace vox = ember::console::vox;
namespace ls = ember::linux_save;
namespace fs = std::filesystem;

using namespace region_cart;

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
uint64_t g_rng = 0x9E3779B97F4A7C15ull;
uint64_t rnd64() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }
int rnd(int n) { return int((rnd64() >> 11) % uint64_t(n)); }

double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ------------------------------------------------------------------ a folder for the files (named by mkdtemp; its files are removed one by one)
struct Dir {
  std::string path;
  Dir() {
    char t[] = "/tmp/vox_region_test.XXXXXX";
    const char* d = mkdtemp(t);
    path = d ? d : "";
  }
  fs::path base() const { return fs::path(path) / "world.epsav"; }
  std::vector<fs::path> files() const {
    std::vector<fs::path> v;
    std::error_code ec;
    for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) v.push_back(it->path());
    std::sort(v.begin(), v.end());
    return v;
  }
  int count() const { return int(files().size()); }
  ~Dir() {
    for (const fs::path& f : files()) { std::error_code ec; fs::remove(f, ec); }
    std::error_code ec;
    fs::remove(path, ec);
  }
};

// the host: files through the native RegionHost (the thread waits for its jobs at each tick, so a test is the same every time), or a store in memory with delays
struct Host {
  ls::RegionHost files;
  bool use_files = true;
  fs::path base;
  // the store in memory
  std::map<std::tuple<int64_t, int64_t, int64_t>, std::vector<uint8_t>> mem;
  struct Pend { int kind; int64_t world, rx, rz, counter; std::vector<uint8_t> data; int left; };
  std::deque<Pend> pend;
  int delay = 0;   // ticks a memory host takes to answer
  int writes = 0, loads = 0;
  int fail_status = 0;   // memory host: the answer of every write (0: work)
  int fail_next = 0;     // memory host: so many writes fail (status 1), the ones after them work

  void bind_files(const fs::path& b) { use_files = true; base = b; files.bind(b); }
  void bind_mem() { use_files = false; ec_reg_attach(1); }
  void poll() {
    if (use_files) { files.poll(); files.wait_idle(8000); files.drain_done(); return; }
    int out[6];
    for (int guard = 0; guard < 64; ++guard) {
      const int kind = ec_reg_next(out);
      if (!kind) break;
      Pend p{kind, int64_t(uint64_t(uint32_t(out[0])) | (uint64_t(uint32_t(out[1])) << 32)), out[2], out[3], out[4], {}, delay};
      if (kind == 2) { const uint8_t* d = ec_reg_data(); if (d && out[5] > 0) p.data.assign(d, d + out[5]); }
      pend.push_back(std::move(p));
    }
    for (size_t i = 0; i < pend.size();) {
      if (--pend[i].left > 0) { ++i; continue; }
      Pend p = std::move(pend[i]);
      pend.erase(pend.begin() + long(i));
      const int lo = int(uint32_t(uint64_t(p.world))), hi = int(uint32_t(uint64_t(p.world) >> 32));
      const auto key = std::make_tuple(p.world, p.rx, p.rz);
      if (p.kind == 1) {
        ++loads;
        const auto it = mem.find(key);
        if (it == mem.end()) ec_reg_loaded(lo, hi, int(p.rx), int(p.rz), 0, 0);
        else { std::memcpy(ec_reg_buffer(), it->second.data(), it->second.size()); ec_reg_loaded(lo, hi, int(p.rx), int(p.rz), 1, int(it->second.size())); }
      } else if (p.kind == 2) {
        ++writes;
        const int status = fail_status != 0 ? fail_status : fail_next > 0 ? 0 : 1;
        if (fail_next > 0) --fail_next;
        if (status == 1) mem[key] = p.data;
        ec_reg_written(lo, hi, int(p.rx), int(p.rz), int(p.counter), status);
      } else if (p.kind == 4) {   // the list of the worlds
        std::vector<int64_t> ws;
        for (const auto& e : mem) if (ws.empty() || ws.back() != std::get<0>(e.first)) ws.push_back(std::get<0>(e.first));
        for (size_t i = 0; i < ws.size(); ++i) for (int b = 0; b < 8; ++b) ec_reg_buffer()[i * 8 + size_t(b)] = uint8_t(uint64_t(ws[i]) >> (8 * b));
        ec_reg_listed(1, int(ws.size()));
      } else {
        for (auto it = mem.begin(); it != mem.end();) { if (std::get<0>(it->first) == p.world) it = mem.erase(it); else ++it; }
        ec_reg_erased(lo, hi, 1);
      }
    }
  }
  void flush() { if (use_files) files.flush(); else { for (int i = 0; i < 8; ++i) { ec_reg_flush(); poll(); for (int k = 0; k < delay + 1; ++k) poll(); if (!ec_reg_busy()) break; } } }
  void unbind() { if (use_files) files.unbind(); }
};

void tick(Host& h, int n = 1) { for (int i = 0; i < n; ++i) { ++g_ticks; ec_tick(0); h.poll(); } }
int ready() { return ec_vox_info(9); }
// ticks until the view is ready (at least `want` blocks round the eye), at most `max` ticks; returns the ticks used (-1 not reached)
int settle(Host& h, int want = 100, int max = 4000) {
  for (int t = 0; t < max; ++t) { tick(h); if (ready() >= want) return t; }
  return -1;
}
// begin a session: load the cart, bind the host, wait for the view at the given block
bool start(Host& h, int64_t bx, int64_t bz, int want = 100) {
  g_seq = 0;
  if (!load_cart()) { std::fprintf(stderr, "cart did not load: %s\n", std::string(ec_diag_ptr(), size_t(ec_diag_len())).c_str()); return false; }
  for (int i = 0; i < 64; ++i) S()[i] = 0;   // (the saves outlive a load: the last run's command must not run again)
  if (h.use_files) h.files.bind(h.base);
  else ec_reg_attach(1);
  cam(bx, bz);
  return settle(h, want) >= 0;
}
void stop(Host& h) { h.flush(); if (h.use_files) h.files.unbind(); }

// ------------------------------------------------------------------ the model: flat land, the player's boxes
int expect_land(int64_t y) { return y <= 18 ? 1 : (y == 19 ? 2 : 0); }
// the tower: a 3 x 3 column of block 7 from y 20 to 44, with a hollow 1 x 1 inside from 22; the pit: 8 x 8 blocks (aligned to cells of 4) dug from y 8 to 19
struct Plan { int64_t tx, tz, px, pz; };   // tower corner, pit corner (multiple of 4)
void build(Host& h, const Plan& p) {
  cmd(1, p.tx, 20, p.tz, p.tx + 2, 44, p.tz + 2, 7); tick(h);
  cmd(1, p.tx + 1, 22, p.tz + 1, p.tx + 1, 44, p.tz + 1, 0); tick(h);
  cmd(1, p.px, 8, p.pz, p.px + 7, 19, p.pz + 7, 0); tick(h);
}
bool g_lamp = false;   // the run that has a lamp (light 12) on the ground in a cell of its own, 8 blocks from the tower (the pinned file is written without it)
void build_lamp(Host& h, const Plan& p) {
  cmd(2, p.tx + 8, 20, p.tz + 8, 9, 0, 0, 0); tick(h);
  cmd(2, p.tx + 16, 6, p.tz + 16, 9, 0, 0, 0); tick(h);   // the same block buried in the stone: a vein, not a lamp for the horizon
  g_lamp = true;
}
int expect_at(const Plan& p, int64_t x, int64_t y, int64_t z) {
  if (x >= p.tx && x <= p.tx + 2 && z >= p.tz && z <= p.tz + 2 && y >= 20 && y <= 44) return (x == p.tx + 1 && z == p.tz + 1 && y >= 22) ? 0 : 7;
  if (g_lamp && x == p.tx + 8 && z == p.tz + 8 && y == 20) return 9;
  if (g_lamp && x == p.tx + 16 && z == p.tz + 16 && y == 6) return 9;
  if (x >= p.px && x <= p.px + 7 && z >= p.pz && z <= p.pz + 7 && y >= 8 && y <= 19) return 0;
  return expect_land(y);
}
// every block of the box round the plan that the window holds: how many differ from the model (and how many were looked at)
int64_t check_blocks(const Plan& p, int64_t* looked) {
  int64_t bad = 0, n = 0;
  const int64_t x0 = std::min(p.tx, p.px) - 6, x1 = std::max(p.tx, p.px) + 12, z0 = std::min(p.tz, p.pz) - 6, z1 = std::max(p.tz, p.pz) + 12;
  for (int64_t x = x0; x <= x1; ++x)
    for (int64_t z = z0; z <= z1; ++z)
      for (int64_t y = 0; y < 50; ++y) {
        const int64_t v = vox::get(x, y, z);
        ++n;
        if (v != expect_at(p, x, y, z)) ++bad;
      }
  if (looked) *looked = n;
  return bad;
}
// the far cell (fx, fz) as the map holds it now: height, block
void far_cell(int64_t fx, int64_t fz, int* h, int* id) {
  const uint8_t* d = vox::far_data();
  const size_t i = (size_t(fx & 255) * 256 + size_t(fz & 255)) * 4;
  *h = d[i]; *id = d[i + 1];
}
int far_lamp(int64_t fx, int64_t fz) { return vox::far_data()[(size_t(fx & 255) * 256 + size_t(fz & 255)) * 4 + 3]; }
// the pit seen from far away: a camera 300 blocks off, the far map filled; the cells of the pit hold the lowered land
bool pit_in_far_map(Host& h, const Plan& p, bool* tower_ok) {
  cam(p.px + 300, p.pz);
  for (int t = 0; t < 6000; ++t) { tick(h); if (vox::far_ok_exact() >= 100) break; }
  bool pit = true;
  for (int a = 0; a < 2; ++a)
    for (int b = 0; b < 2; ++b) {
      int hh, ii;
      far_cell((p.px >> 2) + a, (p.pz >> 2) + b, &hh, &ii);
      pit = pit && hh == 8 && ii == 1;
    }
  int ht, it;
  far_cell(p.tx >> 2, p.tz >> 2, &ht, &it);
  *tower_ok = ht == 45 && it == 7;
  return pit;
}

// ------------------------------------------------------------------ hostile files
bool hostile_ok(bool control_mode) {
  vox::reg_test_knob(0, 0);
  vox::reg_test_knob(2, control_mode ? 1 : 0);   // the control: no checks
  const int64_t W = 777, RX = 3, RZ = -2;
  std::vector<uint8_t> good;
  std::vector<std::pair<int, vox::Edits>> pcs;
  vox::Edits e;
  for (int y = 20; y < 30; ++y) e.emplace_back(uint16_t((5 * 16 + 5) * 64 + y), 7);
  pcs.emplace_back(5, e);
  pcs.emplace_back(900, e);
  vox::reg_encode_for_test(W, RX, RZ, pcs, &good);
  bool all_rejected = true;
  if (!vox::reg_validate(good.data(), good.size(), W, RX, RZ)) { vox::reg_test_knob(0, 0); return false; }   // the good file is taken
  auto bad = [&](const std::vector<uint8_t>& f) { if (vox::reg_validate(f.data(), f.size(), W, RX, RZ)) all_rejected = false; };
  bad(std::vector<uint8_t>());
  { auto f = good; f[0] = 'X'; bad(f); }
  { auto f = good; f[2] = 2; bad(f); }                                    // another format
  { auto f = good; f.push_back(0); bad(f); }                              // bytes after the end
  { auto f = good; f.resize(f.size() - 1); bad(f); }                      // cut short
  for (int i = 3; i < 19; ++i) { auto f = good; f[size_t(i)] ^= 1; bad(f); }   // for another world or another region (the key is inside)
  // a block that does not exist: the first run's block is the byte after the gap (1 byte) of the first piece: find it by building one
  {
    std::vector<std::pair<int, vox::Edits>> q;
    vox::Edits e2; e2.emplace_back(uint16_t(100), 200);   // a block of 200 does not exist (the codec packs what it is given)
    q.emplace_back(1, e2);
    std::vector<uint8_t> f;
    vox::reg_encode_for_test(W, RX, RZ, q, &f);
    f[2] = 1;   // (a block of 128 or more is running liquid in format 3: in the older formats it is no block)
    bad(f);
  }
  // a run past the end of the piece
  {
    std::vector<std::pair<int, vox::Edits>> q;
    vox::Edits e2;
    for (int i = 0; i < 16384; ++i) e2.emplace_back(uint16_t(i), 7);
    q.emplace_back(1, e2);
    std::vector<uint8_t> f;
    vox::reg_encode_for_test(W, RX, RZ, q, &f);
    if (!vox::reg_validate(f.data(), f.size(), W, RX, RZ) && !control_mode) all_rejected = false;   // a whole full piece is valid
    // now make the run one longer: the run length is the last varint before the farmask byte (0) and the end: 16384 = 0x80 0x80 0x01 -> 16385
    const size_t n = f.size();
    if (n >= 5 && f[n - 1] == 0 && f[n - 2] == 1 && f[n - 3] == 0x80) { f[n - 4] = 0x81; bad(f); }
    else all_rejected = false;
  }
  // a far height of 200, and a far block of 200 (the rest of the file is the same)
  { auto f = good; f[f.size() - 1] = 1; bad(f); }   // (the mask says a far cell is there and its bytes are missing)
  // 30,000 random changes of one byte of a good file and 30,000 cut short: nothing crashes (a build with the address sanitizer is the strict form of this check)
  for (int i = 0; i < 30000; ++i) {
    auto f = good;
    const int k = 1 + rnd(3);
    for (int j = 0; j < k; ++j) f[size_t(rnd(int(f.size())))] = uint8_t(rnd(256));
    if (rnd(4) == 0) f.resize(size_t(rnd(int(f.size()))));
    (void)vox::reg_validate(f.data(), f.size(), W, RX, RZ);
  }
  vox::reg_test_knob(0, 0);
  return all_rejected;
}

// a hostile file delivered the way a host delivers it: the core's checks come first, the land is made, the world is whole
// a world number that the cart before named (vox_world) and never used does not reach the next cart's world
bool world_number_ok() {
  Host h;
  h.bind_mem();
  vox::reg_set_world(kSeed + 77);
  if (!start(h, 0, 0)) return false;
  build(h, Plan{4, 4, 16, 16});
  stop(h);
  if (h.mem.empty()) return false;
  for (const auto& e : h.mem) if (std::get<0>(e.first) != kSeed) return false;
  return true;
}
bool hostile_load_ok() {
  Host h;
  h.bind_mem();
  g_seq = 0;
  if (!load_cart()) return false;
  ec_reg_attach(1);
  // a region file that checks out for another region (so the key does not match) and some that are garbage, delivered as the stored bytes of the region the camera is in
  std::vector<std::vector<uint8_t>> files;
  {
    std::vector<std::pair<int, vox::Edits>> q;
    vox::Edits e2; e2.emplace_back(uint16_t(100), 7);
    q.emplace_back(1, e2);
    std::vector<uint8_t> f;
    vox::reg_encode_for_test(kSeed, 5, 5, q, &f);   // for region (5, 5)
    files.push_back(f);
  }
  for (int i = 0; i < 6; ++i) { std::vector<uint8_t> f(size_t(40 + rnd(400))); for (auto& b : f) b = uint8_t(rnd(256)); files.push_back(f); }
  int n = 0;
  for (const auto& f : files) {
    h.mem.clear();
    for (int64_t rx = -2; rx <= 2; ++rx) for (int64_t rz = -2; rz <= 2; ++rz) h.mem[std::make_tuple(kSeed, rx, rz)] = f;
    g_seq = 0;
    if (!load_cart()) return false;
    ec_reg_attach(1);
    cam(0, 0);
    if (settle(h, 100, 3000) < 0) return false;
    const int64_t saved = ec_reg_saved();
    bool whole = true;
    for (int64_t x = -40; x < 40 && whole; x += 3) for (int64_t z = -40; z < 40; z += 3) for (int64_t y = 0; y < 22; ++y) if (vox::get(x, y, z) != expect_land(y)) whole = false;
    if (!whole || !(saved & vox::kSavedDamaged)) return false;   // the land is as the rule makes it, and the game is told
    ++n;
  }
  return n == int(files.size());
}

// ------------------------------------------------------------------ the tower, the pit, the walk, the restart
struct Outcome { int64_t bad_before = -1, bad_after = -1; bool pit_far = false, tower_far = false, lamp_far = false, lamp_gone = false, buried_lit = false, left_ram = false, wrote = false; int files = 0; };
// bx, bz: where the world is built (blocks); `mode` breaks one rule for a control: 0 none, 1 changes forgotten at a piece's leaving, 2 the old far rule (a higher block only), 3 the host loses every write
Outcome restart_run(int64_t bx, int64_t bz, int mode) {
  Outcome o;
  vox::reg_test_knob(0, 0);
  vox::test_knob(4, mode == 1 ? 1 : 0);
  if (mode == 1) vox::reg_test_knob(3, 1000000);   // (the saves wait, so that they come after the pieces have left)
  if (mode == 4) vox::reg_test_knob(3, 2);   // a save is begun every 2 ticks: the slices run while the player builds and while the pieces leave the window
  vox::far_test_knob(mode == 2 ? 8 : (mode == 5 ? 16 : 0));
  Dir d;
  Host h;
  h.base = d.base();
  h.use_files = true;
  if (mode == 3) h.files.writer = [](const fs::path&, const uint8_t*, size_t) { return true; };   // the control: a store that says "safe" and keeps nothing
  Plan p{bx + 20, bz + 21, bx + 40, bz + 36};
  if (!start(h, bx, bz)) { stop(h); return o; }
  build(h, p);
  build_lamp(h, p);
  settle(h);
  int64_t looked = 0;
  o.bad_before = check_blocks(p, &looked);
  // 5,000 blocks of walking, east (a camera that jumps a piece at a time keeps the view ready)
  const int64_t step = 40;
  for (int64_t x = bx; x <= bx + 5000; x += step) { cam(x, bz); for (int t = 0; t < 16; ++t) tick(h); }
  cam(bx + 5000, bz);
  settle(h);
  tick(h, 2000);   // the player stands there for half a minute: the changed region is written, then let go
  o.left_ram = !vox::reg_test_has((bx + 20) >> 9, (bz + 21) >> 9);   // the region of the tower is not in memory any more (it was written, then let go)
  stop(h);
  o.files = d.count();
  o.wrote = o.files > 0;
  if (mode == 3) { for (const fs::path& f : d.files()) { std::error_code ec; fs::remove(f, ec); } }   // the control: nothing reached the store
  // the program starts again: the cart is loaded anew (the core forgets everything), the host binds the same folder
  Host h2;
  h2.base = d.base();
  if (!start(h2, bx + 5000, bz)) { stop(h2); return o; }
  // far from the tower, the horizon shows the pit
  bool tower_far = false;
  const bool pit_far = pit_in_far_map(h2, p, &tower_far);
  o.pit_far = pit_far;
  o.tower_far = tower_far;
  { int hh, ii; far_cell((p.tx + 8) >> 2, (p.tz + 8) >> 2, &hh, &ii); o.lamp_far = hh == 21 && ii == 9 && far_lamp((p.tx + 8) >> 2, (p.tz + 8) >> 2) >= 128; far_cell((p.tx + 16) >> 2, (p.tz + 16) >> 2, &hh, &ii); o.buried_lit = far_lamp((p.tx + 16) >> 2, (p.tz + 16) >> 2) != 0 || hh == 0; }
  // back at the tower: every block is there
  cam(bx + 30, bz + 30);
  settle(h2);
  looked = 0;
  o.bad_after = check_blocks(p, &looked);
  stop(h2);
  vox::test_knob(4, 0);
  vox::far_test_knob(0);
  g_lamp = false;
  return o;
}

// ------------------------------------------------------------------ walking alone writes nothing
// ticks of walking at 12 blocks a second (0.2 a tick); returns the requests the core made for writing, and the files in the folder
struct Walk { int64_t writes = 0; int files = 0; int64_t saved_bits = 0; int64_t loads = 0; };
Walk walk_alone(int ticks, int knob) {
  vox::reg_test_knob(0, 0);
  if (knob) vox::reg_test_knob(4, 1);
  Dir d;
  Host h;
  h.base = d.base();
  Walk w;
  if (!start(h, 0, 0)) return w;
  double x = 0;
  const int64_t w0 = vox::reg_stats().writes;
  for (int t = 0; t < ticks; ++t) {
    x += 0.2;
    cam(int64_t(x), int64_t(x) / 3);
    ec_tick(0);
    if ((t & 3) == 0) h.poll();   // (a host that answers once in four ticks)
    w.saved_bits |= ec_reg_saved();
  }
  stop(h);
  w.writes = vox::reg_stats().writes - w0;
  w.loads = vox::reg_stats().loads;
  w.files = d.count();
  vox::reg_test_knob(0, 0);
  return w;
}

// ------------------------------------------------------------------ the rate of saves
int64_t writes_in(int ticks, int interval_knob) {
  vox::reg_test_knob(0, 0);
  if (interval_knob) vox::reg_test_knob(3, interval_knob);
  Host h;
  h.bind_mem();
  if (!start(h, 0, 0)) return -1;
  const int64_t w0 = vox::reg_stats().writes;
  for (int t = 0; t < ticks; ++t) {
    if (t % 10 == 0) cmd(2, 5 + (t / 10) % 16, 20 + (t / 160) % 40, 5, 7);   // the player places a different block every 10 ticks
    tick(h);
  }
  const int64_t w = vox::reg_stats().writes - w0;
  vox::reg_test_knob(0, 0);
  return w;
}

// ------------------------------------------------------------------ damage, a full store, several worlds
std::vector<uint8_t> slurp(const fs::path& p) { std::vector<uint8_t> v; ls::read_bounded_bytes(p, v, 1 << 24); return v; }
void spit(const fs::path& p, const std::vector<uint8_t>& v) { ls::atomic_write_file(p, v.data(), v.size()); }
int64_t blocks_wrong(const Plan& p) { int64_t l = 0; return check_blocks(p, &l); }

// the tower now, the pit later (a second save): returns the files' paths of the region
struct Two { std::vector<fs::path> files; };
void two_saves(Host& h, const Plan& p, int64_t bx, int64_t bz) {
  cmd(1, p.tx, 20, p.tz, p.tx + 2, 44, p.tz + 2, 7); tick(h, 3);
  tick(h, 2000);   // a save (the tower), then half a minute
  cmd(1, p.px, 8, p.pz, p.px + 7, 19, p.pz + 7, 0); tick(h, 3);
  tick(h, 2000);   // the second save (the tower and the pit)
  (void)bx; (void)bz;
}
// mode 0 the newest copy is damaged (the older one is read); 1 the same with a reader that takes the newest copy without its check sum (the control)
bool fall_back_ok(int mode) {
  vox::reg_test_knob(0, 0);
  Dir d;
  Host h;
  h.base = d.base();
  const Plan p{20, 21, 40, 36};
  if (!start(h, 0, 0)) return false;
  two_saves(h, p, 0, 0);
  stop(h);
  // the newest copy: flip a byte in the middle
  const fs::path fa = ls::region_path(d.base(), kSeed, 0, 0, 'a'), fb = ls::region_path(d.base(), kSeed, 0, 0, 'b');
  const auto ra = ls::region_read_best(d.base(), kSeed, 0, 0);
  const fs::path newest = ra.ctr_a >= ra.ctr_b ? fa : fb;
  auto bytes = slurp(newest);
  if (bytes.size() < 60) return false;
  bytes[bytes.size() / 2 + 8] ^= 0x55;
  spit(newest, bytes);
  Host h2;
  h2.base = d.base();
  if (mode == 1) {   // the control: the newest copy by its counter, whatever its content
    h2.files.reader = [](const fs::path& b, int64_t w, int64_t rx, int64_t rz) {
      ls::RegionRead r;
      std::vector<uint8_t> a, c;
      const bool oa = ls::read_bounded_bytes(ls::region_path(b, w, rx, rz, 'a'), a, 1 << 22), ob = ls::read_bounded_bytes(ls::region_path(b, w, rx, rz, 'b'), c, 1 << 22);
      const uint32_t ca = oa && a.size() >= 40 ? ls::read_u32_le(&a[24]) : 0, cb = ob && c.size() >= 40 ? ls::read_u32_le(&c[24]) : 0;
      const std::vector<uint8_t>& f = ca >= cb ? a : c;
      if (f.size() < ls::kRegHeadBytes) return r;
      r.state = 2;
      r.data.assign(f.begin() + ls::kRegHeadBytes, f.end());
      return r;
    };
  }
  if (!start(h2, 0, 0)) return false;
  settle(h2);
  // the older copy is the tower alone: the tower is there, the pit is not
  bool tower = true, pit_gone = true;
  for (int64_t y = 20; y <= 44; ++y) tower = tower && vox::get(p.tx, y, p.tz) == 7;
  for (int64_t y = 8; y <= 19; ++y) pit_gone = pit_gone && vox::get(p.px + 3, y, p.pz + 3) == (y <= 18 ? 1 : 2);
  const int64_t bits = ec_reg_saved();
  stop(h2);
  return tower && pit_gone && (bits & vox::kSavedDamaged) == 0;
}
// both copies damaged: the land is made new there, the game is told, and nothing is ever written over the damaged files
bool damaged_never_overwritten(bool naive) {
  vox::reg_test_knob(0, 0);
  Dir d;
  Host h;
  h.base = d.base();
  const Plan p{20, 21, 40, 36};
  if (!start(h, 0, 0)) return false;
  two_saves(h, p, 0, 0);
  stop(h);
  for (char c : {'a', 'b'}) {
    const fs::path f = ls::region_path(d.base(), kSeed, 0, 0, c);
    auto b = slurp(f);
    if (b.size() < 60) { std::fprintf(stderr, "no copy %c (%d files in the folder)\n", c, d.count()); return false; }
    b[b.size() / 2 + 8] ^= 0x55;
    spit(f, b);
  }
  const auto before_a = slurp(ls::region_path(d.base(), kSeed, 0, 0, 'a')), before_b = slurp(ls::region_path(d.base(), kSeed, 0, 0, 'b'));
  Host h2;
  h2.base = d.base();
  if (naive) h2.files.writer = [](const fs::path& p2, const uint8_t* dd, size_t n) { return ls::atomic_write_file(p2, dd, n); };
  if (!start(h2, 0, 0)) return false;
  settle(h2);
  const int64_t bits0 = ec_reg_saved();
  const bool told = (bits0 & vox::kSavedDamaged) != 0 && log_text().find("damaged") != std::string::npos;
  cmd(2, 5, 30, 5, 7); tick(h2, 3000);   // the player builds on: the changes cannot be written over the damaged region
  const int64_t bits1 = ec_reg_saved();
  cmd(2, -5, 30, 5, 7); tick(h2, 3);   // ... and in the region beside it, which is sound: each region answers for itself
  const int64_t here = vox::reg_unsaved(5, 5), beside = vox::reg_unsaved(-5, 5);
  tick(h2, 3000);
  const bool each = here == vox::kUnsavedEver && beside >= 1 && beside <= 4 && vox::reg_unsaved(-5, 5) == 0;
  stop(h2);
  bool same = slurp(ls::region_path(d.base(), kSeed, 0, 0, 'a')) == before_a && slurp(ls::region_path(d.base(), kSeed, 0, 0, 'b')) == before_b;
  if (naive) {   // the control: a store that overwrites whatever is there
    h2.files.bind(d.base());
    const std::vector<uint8_t> payload(100, 1);
    std::vector<uint8_t> junk;
    ls::region_encode(kSeed, 0, 0, 9, payload.data(), payload.size(), junk);
    spit(ls::region_path(d.base(), kSeed, 0, 0, 'a'), junk);
    h2.files.unbind();
    same = slurp(ls::region_path(d.base(), kSeed, 0, 0, 'a')) == before_a;
  }
  return told && same && each && (bits1 & vox::kSavedDamaged) != 0;
}
// format 3 (running liquid: a block number may be a state too): a good file is taken, every other form of it is refused, a damaged one never crashes, and what comes after the last format
// we know (an older program meeting a newer file) is refused and told as such
bool flow_format_ok() {
  vox::reg_test_knob(0, 0);
  const int64_t W = 777, RX = 3, RZ = -2;
  std::vector<std::pair<int, vox::Edits>> pcs;
  vox::Edits e;
  for (int y = 20; y < 30; ++y) e.emplace_back(uint16_t((5 * 16 + 5) * 64 + y), 125 | (y - 20) << 7 | 1u << 15);   // running liquid with a state, over land air
  for (int y = 30; y < 33; ++y) e.emplace_back(uint16_t((5 * 16 + 5) * 64 + y), 7);
  pcs.emplace_back(5, e);
  vox::Edits e2;
  e2.emplace_back(uint16_t(40), 3);
  pcs.emplace_back(900, e2);
  std::vector<uint8_t> good;
  vox::reg_encode_for_test(W, RX, RZ, pcs, &good);
  bool all = good.size() > 19 && good[2] == 3 && vox::reg_validate(good.data(), good.size(), W, RX, RZ);
  auto bad = [&](const std::vector<uint8_t>& f) { if (vox::reg_validate(f.data(), f.size(), W, RX, RZ)) all = false; };
  { auto f = good; f[2] = 1; bad(f); }   // an older form of it: a running cell is no block there
  { auto f = good; f[2] = 2; bad(f); }
  { auto f = good; f[2] = 5; bad(f); }   // a newer one (4 is the land number's format)
  { auto f = good; f[2] = 255; bad(f); }
  { auto f = good; f.push_back(0); bad(f); }
  for (size_t n = 0; n + 1 < good.size(); ++n) { auto f = good; f.resize(n); bad(f); }   // every cut short
  { // formats 1 and 2 are still taken (a region without running liquid is written as it always was)
    std::vector<std::pair<int, vox::Edits>> q;
    q.emplace_back(5, vox::Edits{{uint16_t(100), 7}});
    std::vector<uint8_t> f;
    vox::reg_encode_for_test(W, RX, RZ, q, &f);
    all = all && f[2] == 1 && vox::reg_validate(f.data(), f.size(), W, RX, RZ);
  }
  for (int i = 0; i < 30000; ++i) {   // damaged in any way: nothing crashes (a build with the address sanitizer is the strict form of this)
    auto f = good;
    const int k = 1 + rnd(3);
    for (int j = 0; j < k; ++j) f[size_t(rnd(int(f.size())))] = uint8_t(rnd(256));
    if (rnd(4) == 0) f.resize(size_t(rnd(int(f.size()))));
    (void)vox::reg_validate(f.data(), f.size(), W, RX, RZ);
  }
  return all;
}
// a region file of a format newer than this program knows: the land there is made new, the game is told what it is (not "damaged"), and the files are never written over
bool newer_format_left_alone() {
  vox::reg_test_knob(0, 0);
  Dir d;
  Host h;
  h.base = d.base();
  std::vector<std::pair<int, vox::Edits>> pcs;
  vox::Edits e;
  for (int y = 20; y < 30; ++y) e.emplace_back(uint16_t((5 * 16 + 5) * 64 + y), 7);
  pcs.emplace_back(5, e);
  std::vector<uint8_t> payload;
  vox::reg_encode_for_test(kSeed, 0, 0, pcs, &payload);
  payload[2] = 5;   // (format 4 is the land rule's: the next is a newer program's)
  for (char c : {'a', 'b'}) {
    std::vector<uint8_t> file;
    ls::region_encode(kSeed, 0, 0, c == 'a' ? 9 : 8, payload.data(), payload.size(), file);
    h.files.bind(d.base());
    spit(ls::region_path(d.base(), kSeed, 0, 0, c), file);
    h.files.unbind();
  }
  const auto before_a = slurp(ls::region_path(d.base(), kSeed, 0, 0, 'a')), before_b = slurp(ls::region_path(d.base(), kSeed, 0, 0, 'b'));
  Host h2;
  h2.base = d.base();
  if (!start(h2, 0, 0)) return false;
  settle(h2);
  const bool told = log_text().find("newer program") != std::string::npos && (ec_reg_saved() & vox::kSavedDamaged) != 0;
  cmd(2, 5, 30, 5, 7); tick(h2, 3000);
  stop(h2);
  bool same = slurp(ls::region_path(d.base(), kSeed, 0, 0, 'a')) == before_a && slurp(ls::region_path(d.base(), kSeed, 0, 0, 'b')) == before_b;
  return told && same;
}

// ------------------------------------------------------------------ the land number of a region (format 4)
// the test cart with a rule 2: the ground is 10 blocks higher (stone to 28, earth at 29, the far map 30); `rule` is the rule the piece or cell is made with
std::string cart_rule2() {
  std::string c = kCart;
  auto sub = [&](const std::string& a, const std::string& b) { const size_t at = c.find(a); if (at != std::string::npos) c.replace(at, a.size(), b); };
  sub("fn rule_body(x0: i64, z0: i64) {", "fn rule_body(x0: i64, z0: i64, top: i64) {");
  sub("vox_box(at(x, 0, z), at(x, 18, z), 1, -1);", "vox_box(at(x, 0, z), at(x, top - 1, z), 1, -1);");
  sub("vox_set(x, 19, z, 2);", "vox_set(x, top, z, 2);");
  sub("@land\nfn make(x0: i64, z0: i64) { rule_body(x0, z0); }", "@land(2)\nfn make(x0: i64, z0: i64, rule: i64) { let mut top: i64 = 19; if (rule >= 2) { top = 29; } rule_body(x0, z0, top); }");
  sub("@far\nfn look(x: i64, z: i64) -> i64 { return far(20, 2); }", "@far(2)\nfn look(x: i64, z: i64, rule: i64) -> i64 { if (rule >= 2) { return far(30, 2); } return far(20, 2); }");
  return c;
}
// the land at a column: 1 = the ground of rule 1 (earth at 19), 2 = of rule 2 (earth at 29), 0 = neither
int ground_of(int64_t x, int64_t z) {
  if (vox::get(x, 19, z) == 2 && vox::get(x, 20, z) == 0) return 1;
  if (vox::get(x, 29, z) == 2 && vox::get(x, 30, z) == 0 && vox::get(x, 25, z) == 1) return 2;
  return 0;
}
void settle_at(Host& h, int64_t bx, int64_t bz) { cam(bx, bz); settle(h, 100); for (int i = 0; i < 40; ++i) tick(h); }
// a world of the first rule with a tower: the program has a second rule; the tower region keeps its ground, a region never touched has the new hills; both after a save and a load; the far map agrees
bool land_numbers_ok(bool control, std::string* why) {
  vox::reg_test_knob(0, 0);
  vox::reg_test_knob(10, control ? 1 : 0);   // the control: the numbers of the regions are not read (every region takes the newest rule)
  bool good = true;
  auto no = [&](const std::string& m) { good = false; if (why && why->empty()) *why = m; };
  Host h;
  h.bind_mem();
  const Plan p{100, 100, 116, 116};
  g_src_override.clear();
  if (!start(h, 100, 100)) { no("the first start"); return false; }
  build(h, p);
  stop(h);
  const auto key0 = std::make_tuple(kSeed, int64_t(0), int64_t(0)), key1 = std::make_tuple(kSeed, int64_t(1), int64_t(0));
  if (!h.mem.count(key0)) { no("no file for the tower"); return false; }
  const std::vector<uint8_t> f0 = h.mem[key0];
  int land = 0;
  if (f0[2] > 3 || !vox::reg_land_of_bytes_for_test(f0.data(), f0.size(), kSeed, 0, 0, &land) || land != 1) no("the file of a program without numbers is not rule 1 as format 1 to 3");
  // the program with the second rule
  g_src_override = cart_rule2();
  h.pend.clear();
  if (!start(h, 480, 0)) { no("the second start (a cart with @land(2))"); if (why) *why += " " + log_text(); g_src_override.clear(); return false; }
  settle_at(h, 480, 0);
  if (ground_of(500, 5) != 1 || ground_of(511, 100) != 1) no("the region of the tower (x 500) is not made with rule 1");
  if (ground_of(512, 5) != 2 || ground_of(520, 100) != 2 || ground_of(600, -30) != 2) no("the region never touched (x 512 on) has not the hills of rule 2");
  // the far map: from 200 blocks west both regions are in it
  settle_at(h, 200, 0);
  for (int t = 0; t < 6000 && vox::far_ok_exact() < 100; ++t) tick(h);
  int fh = 0, fi = 0;
  far_cell(520 >> 2, 8 >> 2, &fh, &fi);
  if (fh != 30 || fi != 2) no("the far map of the new region (x 520) does not use rule 2 (height " + std::to_string(fh) + ")");
  far_cell(400 >> 2, 8 >> 2, &fh, &fi);
  if (fh != 20 || fi != 2) no("the far map of the old region (x 400) does not use rule 1 (height " + std::to_string(fh) + ")");
  // back at the tower: every block as before, the ground round it is rule 1
  settle_at(h, 100, 100);
  { int64_t bad_n = check_blocks(p, nullptr);
    if (bad_n != 0) {
      int64_t shown = 0;
      std::string ex;
      for (int64_t x = 94; x < 130 && shown < 3; ++x) for (int64_t z = 94; z < 130 && shown < 3; ++z) for (int64_t y = 0; y < 50 && shown < 3; ++y) if (vox::get(x, y, z) != expect_at(p, x, y, z)) { ex += " (" + std::to_string(x) + "," + std::to_string(y) + "," + std::to_string(z) + ": " + std::to_string(vox::get(x, y, z)) + " not " + std::to_string(expect_at(p, x, y, z)) + ")"; ++shown; }
      no("the tower and its ground are not as built (rule 1 under it): " + std::to_string(bad_n) + " wrong" + ex);
    } }
  // the player builds in the new region: it gets rule 2 as its number
  settle_at(h, 480, 0);
  cmd(2, 520, 40, 5, 7); tick(h, 3);
  cmd(2, 530, 29, 5, 7); tick(h, 3);
  stop(h);
  if (!h.mem.count(key1)) { no("no file for the new region"); g_src_override.clear(); return false; }
  const std::vector<uint8_t> f1 = h.mem[key1];
  int land1 = 0;
  if (f1[2] != 4 || !vox::reg_land_of_bytes_for_test(f1.data(), f1.size(), kSeed, 1, 0, &land1) || land1 != 2) no("the region built in under rule 2 is not a format 4 file with the number 2");
  if (h.mem[key0] != f0) no("the region of the tower was written again, or differently, though nothing in it changed");
  // saved and loaded: the same
  if (!start(h, 480, 0)) { no("the third start: " + log_text()); g_src_override.clear(); return false; }
  settle_at(h, 480, 0);
  if (vox::get(520, 40, 5) != 7 || ground_of(540, 100) != 2 || ground_of(512, 5) != 0 + (vox::get(512, 29, 5) == 2 ? 2 : 0)) no("after a save and a load the new region lost its block or its rule");
  if (ground_of(500, 5) != 1) no("after a save and a load the tower's region is not rule 1");
  // a program that knows only the first rule meets the number 2: it uses its newest and says so once
  g_src_override.clear();
  ec_log_clear();
  if (!start(h, 480, 0)) { no("the fourth start: " + log_text()); return false; }
  settle_at(h, 480, 0);
  if (ground_of(540, 100) != 1) no("a region numbered above the newest rule is not made with the newest");
  const std::string lg = log_text();
  const size_t at1 = lg.find("newer than this game's newest");
  if (at1 == std::string::npos || lg.find("newer than this game's newest", at1 + 1) != std::string::npos) no("the log does not say once that a region's rule is newer than the game's newest");
  cmd(2, 531, 29, 5, 7); tick(h, 3);
  stop(h);
  {
    const std::vector<uint8_t> f1b = h.mem[key1];
    int l = 0;
    if (f1b[2] != 4 || !vox::reg_land_of_bytes_for_test(f1b.data(), f1b.size(), kSeed, 1, 0, &l) || l != 2) no("a program that does not know the rule changed the number of the region");
  }
  vox::reg_test_knob(10, 0);
  return good;
}

// a world is held at its rule (vox_land): the program knows rule 2, a world made with rule 1 keeps rule 1 in land nobody has changed (near, and the far map), also after a save and a load;
// a first change is stored as rule 1; when the cart lets the world grow, untouched regions take rule 2 and the changed one keeps rule 1; a number above the newest is the newest
bool land_cap_ok(bool control, std::string* why) {
  vox::reg_test_knob(0, 0);
  vox::reg_test_knob(13, control ? 1 : 0);   // the control: the world's rule is not held (every untouched region takes the newest)
  bool good = true;
  auto no = [&](const std::string& m) { good = false; if (why && why->empty()) *why = m; };
  Host h;
  h.bind_mem();
  g_src_override = cart_rule2();
  const int64_t W = 41;
  if (!start(h, 100, 100)) { no("the start: " + log_text()); g_src_override.clear(); return false; }
  cmd(13, 1, W); tick(h, 4);                       // world 41 held at rule 1
  settle_at(h, 480, 0);
  if (ground_of(520, 100) != 1 || ground_of(600, -30) != 1) no("a world held at rule 1 shows rule 2 in land nobody has changed");
  settle_at(h, 200, 0);
  for (int t = 0; t < 6000 && vox::far_ok_exact() < 100; ++t) tick(h);
  int fh = 0, fi = 0;
  far_cell(520 >> 2, 8 >> 2, &fh, &fi);
  if (fh != 20 || fi != 2) no("the far map of a world held at rule 1 is not rule 1 (height " + std::to_string(fh) + ")");
  settle_at(h, 480, 0);
  cmd(2, 520, 40, 5, 7); tick(h, 3);               // the player builds in the region of x 512 to 1023
  stop(h);
  const auto key = std::make_tuple(W, int64_t(1), int64_t(0));
  if (!h.mem.count(key)) { no("no file for the built region"); g_src_override.clear(); return false; }
  { int l = 0; const auto& f = h.mem[key];
    if (!vox::reg_land_of_bytes_for_test(f.data(), f.size(), W, 1, 0, &l) || l != 1) no("a first change in a world held at rule 1 is not stored as rule 1 (it says " + std::to_string(l) + ")"); }
  // the same world again (a restart): still rule 1 everywhere
  if (!start(h, 100, 100)) { no("the second start"); g_src_override.clear(); return false; }
  cmd(13, 1, W); tick(h, 4); settle_at(h, 480, 0);
  if (ground_of(540, 100) != 1) no("after a restart the region that was built in is not rule 1");
  settle_at(h, 1100, 0);
  if (ground_of(1100, 0) != 1) no("after a restart the world is not held at rule 1 in land nobody has changed");
  // GROW: rule 2 for land nobody has changed; what was built keeps rule 1
  cmd(13, 2, W); tick(h, 4); settle_at(h, 1100, 0);
  if (ground_of(1100, 0) != 2) no("after growing, a region nobody changed has not rule 2");
  settle_at(h, 480, 0);
  if (ground_of(540, 100) != 1) no("after growing, the region that was built in lost its rule 1");
  if (vox::get(520, 40, 5) != 7) no("after growing, the block the player built is gone");
  // a number above the newest is the newest
  cmd(13, 7, 42); tick(h, 4); settle_at(h, 1100, 0);
  if (ground_of(1100, 0) != 2) no("a world held above the newest rule is not at the newest");
  // another world asked without the call is not held (the setting is for one world)
  cmd(9, 43); tick(h, 4); settle_at(h, 1100, 0);
  if (ground_of(1100, 0) != 2) no("a world made after one that was held is held too");
  stop(h);
  g_src_override.clear();
  vox::reg_test_knob(13, 0);
  return good;
}
// format 4 in the codec: the bytes, every cut, a number out of range, an older reader (it refuses the file: it reads formats up to 3 only)
bool format4_ok() {
  vox::reg_test_knob(0, 0);
  const int64_t W = 777, RX = 3, RZ = -2;
  std::vector<std::pair<int, vox::Edits>> pcs;
  vox::Edits e;
  for (int y = 20; y < 30; ++y) e.emplace_back(uint16_t((5 * 16 + 5) * 64 + y), 125 | (y - 20) << 7 | 1u << 15);
  for (int y = 30; y < 33; ++y) e.emplace_back(uint16_t((5 * 16 + 5) * 64 + y), 7);
  pcs.emplace_back(5, e);
  std::vector<uint8_t> f1, f2, f3;
  vox::reg_encode_for_test(W, RX, RZ, pcs, &f1, 1);
  vox::reg_encode_for_test(W, RX, RZ, pcs, &f2, 2);
  vox::reg_encode_for_test(W, RX, RZ, pcs, &f3, 300);
  bool all = true;
  auto chk = [&](bool c, const char* m) { if (!c) { all = false; std::fprintf(stderr, "format4: %s\n", m); } };
  chk(f1[2] == 3 , "f1 is 3");
  chk(f2[2] == 4 && f3[2] == 4, "format byte");
  int l = 0;
  chk(vox::reg_land_of_bytes_for_test(f2.data(), f2.size(), W, RX, RZ, &l) && l == 2, "land 2");
  chk(vox::reg_land_of_bytes_for_test(f3.data(), f3.size(), W, RX, RZ, &l) && l == 300, "land 300");
  chk(vox::reg_land_of_bytes_for_test(f1.data(), f1.size(), W, RX, RZ, &l) && l == 1, "land 1");
  // a region of rule 1 is written as it always was: the bytes of format 3 after the header
  chk(f2.size() == f1.size() && std::equal(f1.begin() + 3, f1.begin() + 19, f2.begin() + 3) && std::equal(f1.begin() + 19, f1.end() - 2, f2.begin() + 21), "same body (format 4 leaves out the empty things section: its clock and its count)");
  // what the program of today (format 3) does with the file: its check is "format 1 to 3": it refuses 4 (it reads it as a newer program's and leaves the file alone)
  auto old_reader_takes = [](const std::vector<uint8_t>& f) { return f.size() >= 3 && f[0] == 'E' && f[1] == 'R' && f[2] >= 1 && f[2] <= 3; };
  chk(old_reader_takes(f1) && !old_reader_takes(f2), "old reader");
  int bn = 0;
  auto bad = [&](const std::vector<uint8_t>& f) { ++bn; if (vox::reg_validate(f.data(), f.size(), W, RX, RZ)) { all = false; std::fprintf(stderr, "format4: bad #%d taken (size %zu)\n", bn, f.size()); } };
  for (size_t n = 0; n + 1 < f2.size(); ++n) { auto f = f2; f.resize(n); bad(f); }
  { auto f = f2; f.push_back(0); bad(f); }
  { auto f = f2; f[19] = 1; bad(f); }       // the number 1 is never written as format 4
  { auto f = f2; f[19] = 0; bad(f); }
  { auto f = f2; f[20] = 4; bad(f); }       // a flag that does not exist
  { auto f = f2; f[20] = 2; bad(f); }       // the things section is said to follow and does not
  { auto f = f2; f[20] = 0; bad(f); }       // running liquid in a file that says it has none
  { auto f = f2; f[2] = 3; bad(f); }
  { auto f = f2; f[2] = 5; bad(f); }
  chk(vox::reg_validate(f2.data(), f2.size(), W, RX, RZ), "good taken");
  for (int i = 0; i < 30000; ++i) {
    auto f = f2;
    const int k = 1 + rnd(3);
    for (int j = 0; j < k; ++j) f[size_t(rnd(int(f.size())))] = uint8_t(rnd(256));
    if (rnd(4) == 0) f.resize(size_t(rnd(int(f.size()))));
    (void)vox::reg_validate(f.data(), f.size(), W, RX, RZ);
  }
  // things in a region of rule 2
  {
    std::vector<vox::StoredThing> th(1);
    th[0].piece = 5; th[0].kind = 3; th[0].x = 1; th[0].y = 20; th[0].z = 2; th[0].w[0] = 9; th[0].ago = 4;
    std::vector<uint8_t> f;
    vox::reg_encode_things_for_test(W, RX, RZ, pcs, th, 100, &f);   // (rule 1: format 3)
    chk(f[2] == 2, "things only: format 2 as before");
  }
  return all;
}

// ------------------------------------------------------------------ one moment for the save
// blob_save while an endless world is in play: the blob goes to the host only when the changed regions are safe, and blob_info says 1 (writing) until then
struct Moment { bool held = false, regions_safe_at_release = false, released = false, state_one = false, state_two = false; int waited = 0; int64_t saved_bits = 0; };
Moment moment_run(int knob11, int fail_status, bool with_changes) {
  Moment m;
  vox::reg_test_knob(0, 0);
  vox::reg_test_knob(11, knob11);
  Host h;
  h.bind_mem();
  h.delay = 5;
  g_src_override.clear();
  if (!start(h, 100, 100)) return m;
  if (with_changes) build(h, Plan{100, 100, 116, 116});
  h.fail_status = fail_status;
  cmd(11, 77); tick(h);
  m.held = !ec_blob_pending(3);
  m.state_one = S()[33] == 1;
  for (; m.waited < 400 && !ec_blob_pending(3); ++m.waited) tick(h);
  m.released = ec_blob_pending(3) != 0;
  m.regions_safe_at_release = !with_changes || (h.mem.count(std::make_tuple(kSeed, int64_t(0), int64_t(0))) != 0 && !ec_reg_busy());
  m.saved_bits = ec_reg_saved();
  if (m.released) { ec_blob_taken(3); ec_blob_done(3, ec_blob_counter(3), 1); tick(h); m.state_two = S()[33] == 2; }
  vox::reg_test_knob(11, 0);
  return m;
}
bool moment_ok(std::string* why) {
  bool good = true;
  auto no = [&](const std::string& s) { good = false; if (why && why->empty()) *why = s; };
  const Moment a = moment_run(0, 0, true);
  if (!a.held || !a.state_one) no("the blob is handed to the host at once while the regions are not written");
  if (!a.released || !a.regions_safe_at_release) no("the blob went before the regions were safe, or never");
  if (!a.state_two) no("blob_info does not say stored after the host is done");
  if (a.waited > 100) no("the moment waited " + std::to_string(a.waited) + " ticks (the regions are written in the same tick, in slices)");
  const Moment n = moment_run(0, 0, false);
  if (!n.released || n.waited != 0 || !n.state_two) no("a save with no change in the world waited for regions");
  const Moment f = moment_run(0, 2, true);   // the store is full: the regions cannot be stored
  if (!f.released || (f.saved_bits & vox::kSavedFull) == 0) no("a store that is full holds the blob for ever, or vox_saved does not say it");
  return good;
}

// A cart that saves every 30 seconds and the player who builds all the time: how many writes of a region were begun when no blob_save had been made in the last second (the land would be newer
// than the cart's block). `saving` false: a cart that saved once and never again, whose land must still be written.
int writes_between(int knob14, bool saving, int* writes) {
  vox::reg_test_knob(0, 0);
  vox::reg_test_knob(14, knob14);
  Host h;
  h.bind_mem();
  h.delay = 2;
  g_src_override.clear();
  *writes = 0;
  if (!start(h, 100, 100)) return -1;
  int between = 0, since = 1 << 20;
  for (int t = 0; t < 12000; ++t) {
    if (t % 97 == 5) cmd(2, 100 + t / 97 % 16, 30 + t / 97 % 20, 104, 7, 0, 0, 0);
    if (t == 400 || (saving && t > 400 && (t - 400) % 1830 == 0)) { cmd(11, 77); since = 0; }          // (a little over the 30 seconds: the cart counts from the answer to its last save)
    const auto had = h.writes;
    tick(h); ++since;
    if (ec_blob_pending(3)) { ec_blob_taken(3); ec_blob_done(3, ec_blob_counter(3), 1); }
    if (h.writes != had) { *writes += int(h.writes - had); if (t > 400 && since > 60) ++between; }
  }
  vox::reg_test_knob(14, 0);
  return between;
}

int region_count_7(const std::vector<uint8_t>& f) {   // how many blocks 7 the file of region (0, 0) holds
  std::vector<std::pair<int, vox::Edits>> pcs;
  if (!vox::reg_parse_for_test(f.data(), f.size(), kSeed, 0, 0, &pcs)) return -1;
  int n = 0;
  for (const auto& p : pcs) for (const auto& e : p.second) n += e.second == 7 ? 1 : 0;
  return n;
}
// A cart that saves every 30 seconds, and a store that fails `fails` writes in a row in the second minute: how long until the region is stored again, and do the land and the block go together once it is?
// Each save sets one block more and its blob says how many there are (op 12). `knob15`: the control, a region that failed once is left to the periodic save, which waits while the cart saves.
struct Retry { int behind = -1, blobs = 0, ahead = 0, tries = 0, longest_wait = 0; int64_t unsaved_most = 0, unsaved_end = -1; bool truth = true; };
Retry retry_run(int knob15, int fails) {
  Retry r;
  vox::reg_test_knob(0, 0);
  vox::reg_test_knob(15, knob15);
  Host h;
  h.bind_mem();
  h.delay = 3;
  g_src_override.clear();
  if (!start(h, 100, 100)) return r;
  const auto key = std::make_tuple(kSeed, int64_t(0), int64_t(0));
  int n = 0, asked = -1, w0 = 0;
  std::vector<int> set_at(1, 0);   // the tick each block was set
  for (int t = 0; t < 20000; ++t) {
    if (t == 3600) { h.fail_next = fails; w0 = h.writes; }
    if (t % 1830 == 10) { ++n; cmd(12, n, 60 + n, 30, 60); asked = t; set_at.push_back(t); }
    tick(h);
    const int in_file = h.mem.count(key) ? region_count_7(h.mem[key]) : 0;
    const int64_t un = vox::reg_unsaved(60, 60);
    r.unsaved_most = std::max(r.unsaved_most, un);
    // what the call promises: a block that was set a ticks ago is in the file when the answer is a or less
    for (int b = 1; b <= n; ++b) if (un <= t - set_at[size_t(b)] && in_file < b) r.truth = false;
    if (un == 0 && in_file < n) r.truth = false;
    if (ec_blob_pending(3)) {
      const int m = int(ec_blob_data(3)[0]);
      ++r.blobs;
      r.longest_wait = std::max(r.longest_wait, t - asked);
      if (m > in_file) { if (h.fail_next == 0 && t > 3600 + (fails + 1) * 1830) ++r.ahead; }
      ec_blob_taken(3); ec_blob_done(3, ec_blob_counter(3), 1);
    }
  }
  r.tries = h.writes - w0;
  r.behind = n - (h.mem.count(key) ? region_count_7(h.mem[key]) : 0);
  r.unsaved_end = vox::reg_unsaved(60, 60);
  vox::reg_test_knob(15, 0);
  return r;
}

// a cart that saves in every tick while the player builds in every tick, with a store that takes `delay` ticks: blobs must go on reaching the host (each with its regions first), and
// the regions must not be written at the cart's pace (the card wears by the console's pace, at most a write a second)
struct EveryTick { int taken = 0, region_writes = 0, ahead = 0, last_n = 0, longest_wait = 0; };
EveryTick every_tick_run(int delay, int ticks) {
  EveryTick r;
  vox::reg_test_knob(0, 0);
  Host h;
  h.bind_mem();
  h.delay = delay;
  g_src_override.clear();
  if (!start(h, 100, 100)) return r;
  const auto key = std::make_tuple(kSeed, int64_t(0), int64_t(0));
  const int w0 = h.writes;
  int since = 0;
  for (int n = 1; n <= ticks; ++n) {
    cmd(12, n, 60 + (n % 60), 30 + (n / 3600), 60 + (n / 60) % 60);   // one block more, and the save that says so
    tick(h);
    ++since;
    if (ec_blob_pending(3)) {
      const uint8_t* d = ec_blob_data(3);
      const int m = ec_blob_len(3) >= 8 ? int(d[0]) : -1, ctr = ec_blob_counter(3);
      ec_blob_taken(3);
      int full = r.last_n;                                             // (the blob holds the low byte of the number: the first number at or after the last one with that byte)
      while ((full & 255) != m && full <= n) ++full;
      const int in_file = h.mem.count(key) ? region_count_7(h.mem[key]) : 0;
      if (full > in_file) ++r.ahead;
      r.last_n = full;
      ++r.taken;
      r.longest_wait = std::max(r.longest_wait, since);
      since = 0;
      ec_blob_done(3, ctr, 1);
    }
  }
  r.longest_wait = std::max(r.longest_wait, since);
  r.region_writes = h.writes - w0;
  return r;
}
// a save and in the next tick another world (the cart goes back to its list of worlds): the blob still waits for the regions of the world that was left. `same_tick`: the world closes before the slices have begun
bool closed_world_ok(int delay, std::string* why) {
  vox::reg_test_knob(0, 0);
  Host h;
  h.bind_mem();
  h.delay = delay;
  g_src_override.clear();
  if (!start(h, 100, 100)) { *why = "start"; return false; }
  cmd(12, 9, 100, 40, 100); tick(h);
  cmd(9, 4711); tick(h);
  int waited = 0;
  for (; waited < 600 && !ec_blob_pending(3); ++waited) tick(h);
  const bool there = h.mem.count(std::make_tuple(kSeed, int64_t(0), int64_t(0))) != 0 && region_count_7(h.mem[std::make_tuple(kSeed, int64_t(0), int64_t(0))]) == 1;
  if (!ec_blob_pending(3)) { *why = "the blob never goes"; return false; }
  if (!there) { *why = "the blob went after " + std::to_string(waited) + " ticks, before the region of the world that was left"; return false; }
  return true;
}
// the player opens the pause screen (or the program goes to the background) in the tick of a save: no tick comes any more, and the blob is stored all the same (native/blob_store.hpp save_now)
bool pause_stores_blob() {
  vox::reg_test_knob(0, 0);
  Dir d;
  ls::BlobHost host;
  host.min_gap_ms = 0;
  ls::SaveTarget target;
  target.cart_id = "world";
  target.script_path = (fs::path(d.path) / "world.ember").string();
  g_src_override.clear();
  g_seq = 0;
  if (!load_cart()) return false;
  for (int i = 0; i < 64; ++i) S()[i] = 0;
  host.bind(target);
  cam(100, 100);
  for (int i = 0; i < 4000 && ec_vox_info(9) < 100; ++i) { ec_tick(0); host.poll(); host.regions.wait_idle(8000); host.regions.drain_done(); }
  cmd(12, 77, 100, 40, 100); ec_tick(0);
  host.poll();
  host.save_now();
  host.wait_idle(8000);
  const ls::BlobRead b = ls::blob_read_best(fs::path(d.path) / "world.epsav", 3);
  const ls::RegionRead r = ls::region_read_best(fs::path(d.path) / "world.epsav", kSeed, 0, 0);
  const bool good = b.state == 2 && b.data.size() >= 1 && b.data[0] == 77 && r.state == 2;
  host.unbind();
  return good;
}
// the game is closed (the host's leave(): the cart gets a few more ticks with leaving() set): a block the cart changes in the tick of its last save is in the region file as well, not only in the save
bool leaving_stores_region() {
  vox::reg_test_knob(0, 0);
  Dir d;
  ls::BlobHost host;
  host.min_gap_ms = 0;
  ls::SaveTarget target;
  target.cart_id = "world";
  target.script_path = (fs::path(d.path) / "world.ember").string();
  g_src_override.clear();
  g_seq = 0;
  if (!load_cart()) return false;
  for (int i = 0; i < 64; ++i) S()[i] = 0;
  host.bind(target);
  cam(100, 100);
  auto step = [&] { ec_tick(0); host.poll(); host.regions.wait_idle(8000); host.regions.drain_done(); };
  for (int i = 0; i < 4000 && ec_vox_info(9) < 100; ++i) step();
  cmd(11, 5); step();
  cmd(2, 100, 40, 100, 7); step();
  int n = 0;
  host.leave([&] { if (n++ == 0) cmd(12, 77, 101, 40, 100); ec_tick(0); });
  const ls::BlobRead b = ls::blob_read_best(fs::path(d.path) / "world.epsav", 3);
  const ls::RegionRead r = ls::region_read_best(fs::path(d.path) / "world.epsav", kSeed, 0, 0);
  const bool good = b.state == 2 && b.data.size() >= 1 && b.data[0] == 77 && r.state == 2 && region_count_7(r.data) == 2;
  host.unbind();
  return good;
}
// the host says flush while a write of the region is on its way (a page that goes away: the cart is ticked and flushed in one go, no answer comes in between): what changed since is written, too.
// `back`: the change since is the way back to what the store held before the write (which may not be taken for "nothing differs from the store")
bool flush_twice(bool back) {
  vox::reg_test_knob(0, 0);
  Host h;
  h.bind_mem();
  h.delay = 6;
  g_src_override.clear();
  if (!start(h, 100, 100)) return false;
  if (back) { cmd(2, 90, 40, 100, 7); tick(h); cmd(2, 100, 40, 100, 7); tick(h); h.flush(); for (int i = 0; i < 20; ++i) tick(h); }
  const auto key = std::make_tuple(kSeed, int64_t(0), int64_t(0));
  cmd(2, 100, 40, 100, back ? 0 : 7); ec_tick(0);
  ec_reg_flush(); h.poll();
  cmd(2, back ? 100 : 101, 40, 100, 7); ec_tick(0);
  ec_reg_flush(); h.poll();
  for (int i = 0; i < 40; ++i) h.poll();   // the answers come; no tick any more
  return h.mem.count(key) != 0 && region_count_7(h.mem[key]) == 2 && !ec_reg_busy();
}
// regions of two numbers above the cart's newest, seen in turns: the log names each once, not one a tick
int newer_rules_said() {
  vox::reg_test_knob(0, 0);
  Host h;
  h.bind_mem();
  g_src_override.clear();
  for (int k = 0; k < 3; ++k) {
    std::vector<std::pair<int, vox::Edits>> pcs;
    vox::Edits e; e.emplace_back(uint16_t((5 * 16 + 5) * 64 + 40), 7);
    pcs.emplace_back(5, e);
    std::vector<uint8_t> f;
    vox::reg_encode_for_test(kSeed, k, 0, pcs, &f, 9 - 2 * k);
    h.mem[std::make_tuple(kSeed, int64_t(k), int64_t(0))] = f;
  }
  if (!start(h, 512, 100)) return -1;
  for (int i = 0; i < 1500; ++i) { cam(512 + ((i / 20) % 2) * 600, 100); tick(h); }
  int n = 0;
  const std::string lg = log_text();
  for (size_t at = lg.find("newer than this game's newest"); at != std::string::npos; at = lg.find("newer than this game's newest", at + 1)) ++n;
  return n;
}

// running water at the seam of two rules: a pond of rule 2 (x 512 to 539, a source of the land at y 29) lies beside the open air of rule 1 (the ground there ends at 19): the land's own water beside the land's own air
// does not run when the pieces of the two rules meet; a change of the player beside it does (so the test could see a flood)
std::string cart_rule2_water() {
  std::string c = cart_rule2();
  auto sub = [&](const std::string& a, const std::string& b) { const size_t at = c.find(a); if (at != std::string::npos) c.replace(at, a.size(), b); };
  sub("rule_body(x0, z0, top); }", "rule_body(x0, z0, top); if (rule >= 2) { for (let mut x: i64 = x0; x < x0 + 16; x += 1) { for (let mut z: i64 = z0; z < z0 + 16; z += 1) { if (x >= 512 && x < 540 && z >= 0 && z < 32) { vox_set(x, 29, z, 5); } } } } }");
  sub("    vox_sky(6, 7, 0, 0);\n    vox_endless(seed);\n}", "    vox_sky(6, 7, 0, 0);\n    vox_block(5, 0, 0, 1);\n    vox_block(6, 0, 0, 1);\n    vox_endless(seed);\n}");
  sub("fn tick() {\n", "fn tick() {\n    save(40, vox_flow(5, 6, 7 | (12 << 4) | (512 << 12) | (1 << 24), 0));\n");
  return c;
}
int64_t running_cells(int64_t x0, int64_t x1, int64_t z0, int64_t z1) {
  int64_t n = 0;
  for (int64_t x = x0; x <= x1; ++x) for (int64_t z = z0; z <= z1; ++z) for (int64_t y = 8; y < 40; ++y) if (vox::get(x, y, z) == 6) ++n;
  return n;
}
bool seam_water(bool change, int64_t* wet, int64_t* source_cells) {
  vox::reg_test_knob(0, 0);
  Host h;
  h.bind_mem();
  g_src_override = cart_rule2_water();
  // a world with a region of rule 1 on the west of the seam: one block put there before the pond exists makes region 0 rule 1 ... the program of this cart is rule 2 already,
  // so the number of a region is the newest: the west is made rule 1 by a file of the first program (a block of the player in it)
  {
    std::vector<std::pair<int, vox::Edits>> pcs;
    vox::Edits e; e.emplace_back(uint16_t((5 * 16 + 5) * 64 + 40), 7);
    pcs.emplace_back(5, e);
    std::vector<uint8_t> f;
    vox::reg_encode_for_test(kSeed, 0, 0, pcs, &f, 1);
    h.mem[std::make_tuple(kSeed, int64_t(0), int64_t(0))] = f;
  }
  if (!start(h, 500, 16)) { g_src_override.clear(); return false; }
  settle_at(h, 500, 16);
  *source_cells = 0;
  for (int64_t x = 512; x < 540; ++x) for (int64_t z = 0; z < 32; ++z) if (vox::get(x, 29, z) == 5) ++*source_cells;
  const bool west_air = vox::get(511, 29, 16) == 0 && vox::get(511, 25, 16) == 0 && vox::get(511, 19, 16) == 2;
  if (change) { cmd(2, 511, 29, 16, 5); tick(h, 2); }   // the player pours a source of his own at the seam
  tick(h, 900);
  *wet = running_cells(480, 560, 0, 40);
  if (std::getenv("SEAM_DEBUG")) std::fprintf(stderr, "seam change=%d wet=%lld flow=%d level(511,29,16)=%lld at 511: %d log: %s\n", change ? 1 : 0, (long long)*wet, int(S()[40]), (long long)ec_vox_info(0), int(vox::get(511, 29, 16)), log_text().c_str());
  g_src_override.clear();
  return west_air;
}

// the forms of the land annotation: what loads and what is refused (and says why)
bool land_forms_ok(std::string* why) {
  bool good = true;
  auto no = [&](const std::string& m) { good = false; if (why && why->empty()) *why = m; };
  auto load_text = [&](const std::string& body, std::string* diag) {
    const std::string src = "global seed: i64 = 1;\n@on_tick\nfn tick() { }\n@entry\nfn boot() { vox_endless(seed); }\n" + body;
    char* sb = ec_src_buffer(int(src.size()));
    std::memcpy(sb, src.data(), src.size());
    const bool ok_load = ec_load(int(src.size()), 1) >= 0;
    if (diag) *diag = std::string(ec_diag_ptr(), size_t(ec_diag_len()));
    return ok_load;
  };
  std::string d;
  const std::string two = "@land\nfn make(x0: i64, z0: i64) { }\n", far2 = "@far\nfn look(x: i64, z: i64) -> i64 { return far(1, 1); }\n";
  const std::string t3 = "fn make(x0: i64, z0: i64, rule: i64) { }\n", f3 = "fn look(x: i64, z: i64, rule: i64) -> i64 { return far(1, 1); }\n";
  auto nl = [](const std::string& x) { return x; };
  if (!load_text(nl(two + far2), &d)) no("the old forms (two parameters, no number) are refused: " + d);
  if (!load_text(nl("@land\n" + t3 + "@far\n" + f3), &d)) no("a plain @land with the rule parameter is refused: " + d);
  if (!load_text(nl("@land(1)\n" + t3), &d)) no("@land(1) with the rule parameter is refused: " + d);
  if (!load_text(nl("@land(2)\n" + t3 + "@far(2)\n" + f3), &d)) no("@land(2) with @far(2), both with the rule, is refused: " + d);
  if (!load_text(nl("@far(2)\n" + f3), &d)) no("@far(2) alone with the rule is refused: " + d);
  if (load_text(nl(std::string("@land(2)\n") + "fn make(x0: i64, z0: i64) { }\n"), &d) || d.find("last parameter") == std::string::npos) no("@land(2) with two parameters is taken or does not say the rule is the last parameter: " + d);
  if (load_text(nl("@land(0)\n" + t3), &d) || d.find("1 to 9999") == std::string::npos) no("@land(0) is taken or the message does not name the range: " + d);
  if (load_text(nl("@land(10000)\n" + t3), &d)) no("@land(10000) is taken");
  if (load_text(nl("@land(1, 2)\n" + t3), &d)) no("@land(1, 2) is taken");
  if (load_text(nl("@land(2)\n" + t3 + "@far(3)\n" + f3), &d) || d.find("different newest rules") == std::string::npos) no("@land(2) with @far(3) is taken or the message does not say they differ: " + d);
  if (load_text(nl("@land(2)\n" + t3 + far2), &d) || d.find("different newest rules") == std::string::npos) no("@land(2) with a plain two parameter @far is taken: " + d);
  if (load_text(nl(std::string("@land\n") + "fn make(x0: i64, z0: i64, rule: i64, more: i64) { }\n"), &d)) no("a land function with four parameters is taken");
  if (load_text(nl(std::string("@land(2)\n") + "fn make(x0: i64, z0: i64, rule: f64) { }\n"), &d) || d.find("is an i64") == std::string::npos) no("a rule parameter that is no i64 is taken or the message does not say so: " + d);
  if (load_text(nl(std::string("@far(2)\n") + "fn look(x: i64, z: i64) -> i64 { return far(1, 1); }\n"), &d) || d.find("last parameter") == std::string::npos || d.find("load\t0\t") != std::string::npos) no("@far(2) alone with two parameters is taken or the message names no line: " + d);
  g_src_override.clear();
  return good;
}
// a store that is full: the saved region stays as it was, the game is told, the changes are written when there is room
bool full_store_ok(bool truncating) {
  vox::reg_test_knob(0, 0);
  Dir d;
  Host h;
  h.base = d.base();
  const Plan p{20, 21, 40, 36};
  if (!start(h, 0, 0)) return false;
  cmd(1, p.tx, 20, p.tz, p.tx + 2, 44, p.tz + 2, 7); tick(h, 3);
  tick(h, 2000);
  cmd(2, 3, 30, 3, 7); tick(h, 3);
  tick(h, 2000);   // two saves: both copies hold a region
  h.flush();
  const auto fa = ls::region_path(d.base(), kSeed, 0, 0, 'a'), fb = ls::region_path(d.base(), kSeed, 0, 0, 'b');
  const auto a0 = slurp(fa), b0 = slurp(fb);
  bool full = true;
  h.files.fault = [&](int kind, int64_t, int64_t) { return (kind == 2 && full) ? 2 : 0; };
  if (truncating) h.files.writer = [&](const fs::path& p2, const uint8_t*, size_t) { if (full) { std::vector<uint8_t> none; spit(p2, none); return false; } return false; };
  if (truncating) h.files.fault = nullptr;
  cmd(1, p.px, 8, p.pz, p.px + 7, 19, p.pz + 7, 0); tick(h, 3);
  tick(h, 2500);
  const int64_t bits_full = ec_reg_saved();
  const bool untouched = slurp(fa) == a0 && slurp(fb) == b0;
  const bool told = (bits_full & vox::kSavedOpen) && (bits_full & vox::kSavedFull) && log_text().find("full") != std::string::npos;
  full = false;
  if (truncating) return untouched;
  tick(h, 1200);
  const int64_t bits_ok = ec_reg_saved();
  stop(h);
  // the pit reached the store after room came back
  Host h2;
  h2.base = d.base();
  if (!start(h2, 0, 0)) return false;
  settle(h2);
  bool pit = true;
  for (int64_t y = 8; y <= 19; ++y) pit = pit && vox::get(p.px + 3, y, p.pz + 3) == 0;
  stop(h2);
  return untouched && told && bits_ok == 0 && pit;
}
// the total of a cart's region files: a region that is not stored yet is not stored when the total is reached, what is stored is not touched, the game is told by its own bit
// and the log says it once; when room is made the region is stored. `broken`: the limit is off (the control).
int count_of(const std::string& hay, const std::string& needle) { int n = 0; for (size_t at = hay.find(needle); at != std::string::npos; at = hay.find(needle, at + 1)) ++n; return n; }
bool total_limit_ok(bool broken) {
  vox::reg_test_knob(0, 0);
  Dir d;
  Host h;
  h.base = d.base();
  const Plan p{20, 21, 40, 36};
  if (!start(h, 0, 0)) return false;
  cmd(1, p.tx, 20, p.tz, p.tx + 2, 44, p.tz + 2, 7); tick(h, 3);
  tick(h, 2000);
  cmd(2, 3, 30, 3, 7); tick(h, 3);
  tick(h, 2000);   // two saves: both copies of region (0, 0) are stored
  h.flush();
  const int64_t have = ls::region_total_bytes(d.base());
  const auto fa = ls::region_path(d.base(), kSeed, 0, 0, 'a'), fb = ls::region_path(d.base(), kSeed, 0, 0, 'b');
  const auto a0 = slurp(fa), b0 = slurp(fb);
  if (have <= 0 || a0.empty() || b0.empty()) return false;
  h.files.total_cap = broken ? (int64_t(1) << 40) : have;   // full to the last byte
  cam(600, 0); tick(h, 120);
  cmd(2, 600, 30, 6, 7); tick(h, 3);
  tick(h, 2500);
  const int64_t bits = ec_reg_saved();
  const bool none_new = !fs::exists(ls::region_path(d.base(), kSeed, 1, 0, 'a')) && !fs::exists(ls::region_path(d.base(), kSeed, 1, 0, 'b'));
  const bool untouched = slurp(fa) == a0 && slurp(fb) == b0;
  const bool told = (bits & vox::kSavedOpen) && (bits & vox::kSavedLimit) && !(bits & vox::kSavedFull);
  tick(h, 4000);   // tried again and again: the log says it once
  const int said = count_of(log_text(), "total limit");
  const bool total_ok = ls::region_total_bytes(d.base()) <= have;
  if (broken) return none_new && untouched && told && said == 1 && total_ok;
  h.files.total_cap = int64_t(1) << 40;   // room again
  tick(h, 2500);
  const bool later = fs::exists(ls::region_path(d.base(), kSeed, 1, 0, 'a')) && ec_reg_saved() == 0;
  stop(h);
  return none_new && untouched && told && said == 1 && total_ok && later;
}
bool memory_cap_tells() {
  vox::reg_test_knob(0, 0);
  vox::reg_test_knob(5, 200);   // a few hundred bytes of changes at most are held in memory
  Host h;
  h.bind_mem();
  if (!start(h, 0, 0)) return false;
  for (int i = 0; i < 6; ++i) { cmd(1, 10 + i * 20, 20, 10, 15 + i * 20, 40, 15, 7); tick(h, 3); }
  for (int64_t x = 0; x <= 600; x += 40) { cam(x, 0); tick(h, 16); }   // the pieces leave one after the other
  tick(h, 400);
  const bool told = (ec_reg_saved() & vox::kSavedLost) != 0 && log_text().find("cannot be kept") != std::string::npos;
  vox::reg_test_knob(0, 0);
  return told;
}

// several worlds side by side, one erased; `naive`: the erase that takes every file that starts with the number (world 1 takes world 12 along)
bool worlds_ok(bool naive) {
  vox::reg_test_knob(0, 0);
  Dir d;
  Host h;
  h.base = d.base();
  const Plan p{20, 21, 40, 36};
  if (!start(h, 0, 0)) return false;
  cmd(9, 1); tick(h, 4); settle(h);
  cmd(1, p.tx, 20, p.tz, p.tx + 2, 44, p.tz + 2, 7); tick(h, 3);
  cmd(9, 12); tick(h, 4); settle(h);   // world 12: the land without the tower; the changes of world 1 are written as the window goes
  const bool fresh = vox::get(p.tx, 30, p.tz) == 0;
  cmd(1, p.px, 8, p.pz, p.px + 7, 19, p.pz + 7, 0); tick(h, 3);
  cmd(9, 1); tick(h, 4); settle(h);
  const bool back = vox::get(p.tx, 30, p.tz) == 7 && vox::get(p.px + 3, 12, p.pz + 3) == 1;   // world 1 has its tower and not world 12's pit
  h.flush();
  // the list of the stored worlds: -1 until the host has answered, then the two numbers, ascending
  const int64_t first_ask = vox::reg_world_count();
  int64_t cnt = first_ask;
  for (int t = 0; t < 40 && cnt == -1; ++t) { tick(h); cnt = vox::reg_world_count(); }
  const bool list_ok = first_ask == -1 && cnt == 2 && vox::reg_world_nth(0) == 1 && vox::reg_world_nth(1) == 12 && vox::reg_world_nth(2) == 0;
  int n1 = 0, n12 = 0;
  for (const fs::path& f : d.files()) {
    const std::string nm = f.filename().string();
    if (nm.find(".epr1_") != std::string::npos) ++n1;
    if (nm.find(".epr12_") != std::string::npos) ++n12;
  }
  if (naive) {   // the control: every file that begins with "world.epr1"
    for (const fs::path& f : d.files()) if (f.filename().string().compare(0, 10, "world.epr1") == 0) { std::error_code ec; fs::remove(f, ec); }
  } else { cmd(10, 1); tick(h, 6); h.flush(); settle(h); }
  int m1 = 0, m12 = 0;
  for (const fs::path& f : d.files()) {
    const std::string nm = f.filename().string();
    if (nm.find(".epr1_") != std::string::npos) ++m1;
    if (nm.find(".epr12_") != std::string::npos) ++m12;
  }
  const bool erased_now = !naive ? vox::get(p.tx, 30, p.tz) == 0 : true;   // the window started again from the land rule
  bool list_after = true;
  if (!naive) {   // after the erase the list is asked again and holds world 12 only
    int64_t c2 = vox::reg_world_count();
    for (int t = 0; t < 40 && c2 == -1; ++t) { tick(h); c2 = vox::reg_world_count(); }
    list_after = c2 == 1 && vox::reg_world_nth(0) == 12;
  }
  stop(h);
  if (!naive) std::printf("worlds: fresh %d back %d n1 %d n12 %d m1 %d m12 %d erased_now %d list %d after %d\n", fresh, back, n1, n12, m1, m12, erased_now, list_ok, list_after);
  return fresh && back && n1 > 0 && n12 > 0 && m1 == 0 && m12 == n12 && erased_now && list_ok && list_after;
}

// a list that was asked for before an erase is not taken after it: the game asks for the list, the player erases world 12 in the same tick, the game asks again.
// The first answer was read before the erase and still names world 12; taken, the menu would show a world that is gone until the next erase.
bool list_not_stale() {
  vox::reg_test_knob(0, 0);
  Dir d;
  Host h;
  h.base = d.base();
  const Plan p{20, 21, 40, 36};
  if (!start(h, 0, 0)) return false;
  cmd(9, 12); tick(h, 4); settle(h);
  cmd(1, p.px, 8, p.pz, p.px + 7, 19, p.pz + 7, 0); tick(h, 3);
  cmd(9, 1); tick(h, 4); settle(h);
  cmd(1, p.tx, 20, p.tz, p.tx + 2, 44, p.tz + 2, 7); tick(h, 3);
  h.flush();
  for (int t = 0; t < 40 && (vox::reg_busy() || vox::reg_saved() != 0); ++t) tick(h);
  int64_t c0 = vox::reg_world_count();
  // a question about the worlds is no unsaved change: the game is not "saving" and the console need not wait for it before it closes
  const bool quiet = c0 == -1 && !vox::reg_busy() && vox::reg_saved() == 0;
  for (int t = 0; t < 40 && c0 == -1; ++t) { tick(h); c0 = vox::reg_world_count(); }
  const bool both = c0 == 2;
  vox::reg_erase_world(5);                             // (an erase of a world that is not stored: the list is to be asked again)
  const int64_t a1 = vox::reg_world_count();           // the first list is on its way
  const int64_t e = vox::reg_erase_world(12);
  const int64_t a2 = vox::reg_world_count();           // asked again after the erase
  int64_t c1 = a2;
  for (int t = 0; t < 80 && c1 == -1; ++t) { tick(h); c1 = vox::reg_world_count(); }
  tick(h, 6);                                          // (every answer is in)
  const int64_t c2 = vox::reg_world_count();
  const bool good = quiet && both && a1 == -1 && e == 1 && a2 == -1 && c1 == 1 && c2 == 1 && vox::reg_world_nth(0) == 1 && vox::reg_world_nth(1) == 0;
  stop(h);
  std::printf("list after an erase: quiet %d both %d a1 %d e %d a2 %d c1 %d c2 %d first %d\n", quiet, both, int(a1), int(e), int(a2), int(c1), int(c2), int(vox::reg_world_nth(0)));
  return good;
}

// the names the list of worlds reads: only exact region files; a temporary file, a stranger and a cut name are not worlds
bool list_names_ok(bool lax) {
  Dir d;
  for (const char* n : {"world.epr-5_0_0a", "world.epr7_-1_2b", "world.epr7_0_0a", "world.epr9_0_0a.tmp", "world.epr8_x_0a", "other.epr3_0_0a", "world.epr6_0_0", "world.epr12_3_4a"}) { std::ofstream f(fs::path(d.path) / n); f << "x"; }
  std::error_code ec;
  fs::create_directory(fs::path(d.path) / "world.epr4_0_0a", ec);   // a folder is no region
  std::vector<int64_t> ws;
  ls::region_list_worlds(d.base(), &ws);
  const std::vector<int64_t> want = {-5, 7, 12};
  if (lax) { ws.push_back(9); std::sort(ws.begin(), ws.end()); }   // the control: a listing that takes the temporary file as a world
  const bool same = ws == want;
  { std::error_code e2; fs::remove(fs::path(d.path) / "world.epr4_0_0a", e2); }
  return same;
}

// ------------------------------------------------------------------ what a save and a load cost in a tick
void timing(int64_t edits_box) {
  vox::reg_test_knob(0, 0);
  Host h;
  h.bind_mem();
  if (!start(h, 0, 0)) return;
  if (std::getenv("REGION_NOATTACH")) ec_reg_attach(0);
  // a build of edits_box^3 blocks of varied blocks (a worst kind of region: every column differs)
  const int64_t n = edits_box;
  for (int64_t y = 20; y < 20 + std::min<int64_t>(n, 40); y += 1) { cmd(1, 10, y, 10, 10 + n - 1, y, 10 + n - 1, 1 + int(y % 5) + 1); tick(h, 2); }
  const double t0 = now_ms();
  ec_reg_flush();
  const double t1 = now_ms();
  h.poll();
  int64_t bytes = 0;
  for (const auto& e : h.mem) bytes += int64_t(e.second.size());
  tick(h, 3);
  cam(3000, 0); tick(h, 2000);   // away, let go
  cam(0, 0);
  double worst = 0, sum = 0;
  int cnt = 0;
  for (int t = 0; t < 600; ++t) {
    const double a = now_ms();
    ec_tick(0);
    const double b = now_ms();
    h.poll();
    worst = std::max(worst, b - a); sum += b - a; ++cnt;
    if (std::getenv("REGION_TICKS") && b - a > 1.0) std::printf("  slow tick %d: %.2f ms\n", t, b - a);
  }
  const vox::RegStats rs = vox::reg_stats();
  std::printf("REGION_COST edits %lld cells: region bytes %lld; flush (serialize + queue) %.3f ms; worst save %.3f ms, worst decode (a load) %.3f ms, worst whole reg_tick %.3f ms; a whole tick while the region comes back: worst %.3f ms (the land and the light included), mean %.3f ms\n", (long long)(n * n * std::min<int64_t>(n, 40)), (long long)bytes, t1 - t0, rs.worst_save_ns / 1e6, rs.worst_decode_ns / 1e6, rs.worst_tick_ns / 1e6, worst, sum / cnt);
  vox::reg_test_knob(0, 0);
}

// the periodic save of a very full region: read in slices, so no tick of the save is long (worst whole tick over the ticks of the save, and how many ticks it takes)

// a blob_save with many changes: the regions are read in slices of the same budget as a periodic save: how many ticks it takes, and the worst tick (the limit on the handheld is 6 ms).
// `corner`: the box lies round the corner of four regions, so the moment waits for four. `fat`: the region also holds the changes of its other pieces (a file of about `fat` bytes), which are
// copied and written with it
double moment_cost(int64_t n, bool corner, size_t fat, int* ticks_out) {
  vox::reg_test_knob(0, 0);
  Host h;
  h.bind_mem();
  g_src_override.clear();
  const int64_t at = corner ? -n / 2 : 100;
  if (fat > 0)
    for (int rx = corner ? -1 : 0; rx <= 0; ++rx)
      for (int rz = corner ? -1 : 0; rz <= 0; ++rz) {
        std::vector<std::pair<int, vox::Edits>> pcs;
        const size_t per = fat / 1024 / 3;   // about three bytes a block of its own
        for (int k = 0; k < 1024; ++k) { vox::Edits e; for (size_t c = 0; c < per; ++c) e.emplace_back(uint16_t(c * (16384 / per)), uint16_t(1 + c % 6)); pcs.emplace_back(k, e); }
        std::vector<uint8_t> f;
        vox::reg_encode_for_test(kSeed, rx, rz, pcs, &f);
        h.mem[std::make_tuple(kSeed, int64_t(rx), int64_t(rz))] = f;
      }
  if (!start(h, corner ? 0 : 100, corner ? 0 : 100)) return -1;
  for (int64_t y = 20; y < 20 + std::min<int64_t>(n, 40); y += 1) { cmd(1, at, y, at, at + n - 1, y, at + n - 1, 1 + int(y % 5) + 1); tick(h, 2); }
  tick(h, 2000);   // (the periodic save of the building is over)
  cmd(1, at, 59, at, at + n - 1, 59, at + n - 1, 3); tick(h, 1);   // one more storey: every region of the box has changed
  const int w0 = h.writes;
  double worst = 0;
  int t = 0;
  cmd(11, 5);
  for (; t < 600 && (t == 0 || !ec_blob_pending(3)); ++t) {
    const double a = now_ms();
    ec_tick(0);
    const double b = now_ms();
    h.poll();
    worst = std::max(worst, b - a);
  }
  *ticks_out = t;
  size_t bytes = 0;
  for (const auto& e : h.mem) bytes += e.second.size();
  const vox::RegStats rs = vox::reg_stats();
  std::printf("MOMENT %lld cells changed%s, files of %zu bytes: %d regions written, the blob was handed over after %d ticks; worst tick %.3f ms (of a region: the start %.3f, a slice with the end %.3f, the end %.3f)\n", (long long)(n * n * std::min<int64_t>(n, 40)), corner ? " round the corner of four regions" : "", bytes, h.writes - w0, t, worst, rs.worst_begin_ns / 1e6, rs.worst_save_ns / 1e6, rs.worst_finish_ns / 1e6);
  return worst;
}
void slice_cost(int64_t n) {
  vox::reg_test_knob(0, 0);
  Host h;
  h.bind_mem();
  if (!start(h, 0, 0)) return;
  for (int64_t y = 20; y < 20 + std::min<int64_t>(n, 40); y += 1) { cmd(1, 10, y, 10, 10 + n - 1, y, 10 + n - 1, 1 + int(y % 5) + 1); tick(h, 2); }
  const int w0 = h.writes;
  double worst = 0;
  int ticks_to_write = -1;
  for (int t = 0; t < 2100; ++t) {
    const double a = now_ms();
    ec_tick(0);
    const double b = now_ms();
    h.poll();
    if (t > 0) worst = std::max(worst, b - a);   // (the first ticks of the build are not the save)
    if (ticks_to_write < 0 && h.writes > w0) ticks_to_write = t;
  }
  const vox::RegStats rs = vox::reg_stats();
  std::printf("REGION_SLICE %lld cells: the save was queued after %d ticks; worst save step %.3f ms; worst whole tick after the build %.3f ms\n", (long long)(n * n * std::min<int64_t>(n, 40)), ticks_to_write, rs.worst_save_ns / 1e6, worst);
  vox::reg_test_knob(0, 0);
}

// the endless example itself (a file): the worst tick at its start (1800 ticks) and after a jump of 3,000 blocks (the next 1800 ticks)
bool example_cost(const std::string& file) {
  std::string src;
  { std::vector<uint8_t> v; if (!ls::read_bounded_bytes(file, v, 1 << 20)) { std::printf("no file %s\n", file.c_str()); return false; } src.assign(v.begin(), v.end()); }
  const std::string a = "global yaw: i64 = 1500;";
  const std::string b = "@on_tick\nfn tick() {";
  if (src.find(a) == std::string::npos || src.find(b) == std::string::npos) { std::printf("the example changed\n"); return false; }
  src.replace(src.find(a), a.size(), a + "\nglobal tn: i64 = 0;");
  src.replace(src.find(b), b.size(), b + "\n    tn += 1;\n    if (tn == 1800) { px = px + 3000 * 256; }");
  { const size_t d = src.find("vox_draw();"); if (d != std::string::npos) src.replace(d, 11, "vox_view();"); }   // (the handheld draws on the chip: the engine's own work is what is measured, not the software renderer)
  vox::reg_test_knob(0, 0);
  Host h;
  h.bind_mem();
  ec_log_clear();
  ec_set_backend(std::getenv("REGION_BACKEND") ? std::atoi(std::getenv("REGION_BACKEND")) : 1);
  char* sb = ec_src_buffer(int(src.size()));
  std::memcpy(sb, src.data(), src.size());
  if (ec_load(int(src.size()), 1) < 0) { std::printf("the example does not load: %s\n", log_text().c_str()); return false; }
  ec_reg_attach(1);
  for (int phase = 0; phase < 2; ++phase) {
    double worst = 0, sum = 0; int over3 = 0, worst_at = 0, ready_at = -1;
    for (int t = 0; t < 1800; ++t) {
      const double t0 = now_ms();
      ec_tick(0);
      const double t1 = now_ms();
      h.poll();
      const double d = t1 - t0;
      sum += d;
      if (d > worst) { worst = d; worst_at = t; }
      if (d > 3.0) ++over3;
      if (ready_at < 0 && ec_vox_info(9) >= 100) ready_at = t;
    }
    std::printf("EXAMPLE %s: worst tick %.2f ms (tick %d), mean %.3f ms, ticks over 3 ms: %d, vox_ready reached 100 after %d ticks, at the end %d\n", phase == 0 ? "start" : "after a jump of 3,000 blocks", worst, worst_at, sum / 1800, over3, ready_at, ec_vox_info(9));
  }
  return true;
}


// bytes per region of a busy player in the endless example (a file): walks and runs in circles, builds a tower (B) every 2 seconds and digs a pit (SELECT) every 5 seconds, for `minutes` of play.
// Prints the stored size of every region. The figure behind kRegTotalBytes (console_vox_region.hpp).
bool measure_example(const std::string& file, int minutes) {
  std::string src;
  { std::vector<uint8_t> v; if (!ls::read_bounded_bytes(file, v, 1 << 20)) { std::printf("no file %s\n", file.c_str()); return false; } src.assign(v.begin(), v.end()); }
  vox::reg_test_knob(0, 0);
  Host h;
  h.bind_mem();
  ec_log_clear();
  ec_set_backend(1);
  char* sb = ec_src_buffer(int(src.size()));
  std::memcpy(sb, src.data(), src.size());
  if (ec_load(int(src.size()), 1) < 0) { std::printf("the example does not load: %s\n", log_text().c_str()); return false; }
  ec_reg_attach(1);
  const int ticks = minutes * 3600;
  int towers = 0, pits = 0;
  for (int t = 0; t < ticks; ++t) {
    int b = 1 | 16;                                   // up, run
    if ((t / 90) % 4 == 3) b |= 4;                    // a turn now and then
    if (t % 120 == 60) { b |= 32; ++towers; }         // B: a tower
    if (t % 300 == 150) { b |= 128; ++pits; }         // SELECT: a pit
    ++g_ticks; ec_tick(b); h.poll();
  }
  h.flush();
  int64_t total = 0, worst = 0;
  for (const auto& e : h.mem) { total += int64_t(e.second.size()); worst = std::max<int64_t>(worst, int64_t(e.second.size())); }
  std::printf("MEASURE %d minutes: %d towers, %d pits, %zu regions stored, %lld bytes in all, mean %lld, largest %lld bytes\n", minutes, towers, pits, h.mem.size(),
              (long long)total, h.mem.empty() ? 0LL : (long long)(total / int64_t(h.mem.size())), (long long)worst);
  for (const auto& e : h.mem) std::printf("  region (%lld,%lld): %zu bytes\n", (long long)std::get<1>(e.first), (long long)std::get<2>(e.first), e.second.size());
  return true;
}

// what 100 hours of building cost: a block a second, 360,000 blocks, in 12 regions of 30 pieces each (a player builds near home). `run`: how long the vertical runs are
// (1 = every block alone, the worst case; 6 = walls and towers). The far cells (at most 16 x 2 bytes a piece) are in the figure.
int64_t cost_100h(int run, int64_t* files) {
  int64_t total = 0;
  *files = 12;
  for (int r = 0; r < 12; ++r) {
    std::vector<std::pair<int, vox::Edits>> pcs;
    for (int k = 0; k < 30; ++k) {
      vox::Edits e;
      std::vector<uint8_t> seen(16384, 0);
      int left = 1000;   // 12 x 30 x 1000 = 360,000
      while (left > 0) {
        const int col = rnd(256), y0 = rnd(64 - run), blk = 1 + rnd(6);
        for (int j = 0; j < run && left > 0; ++j) { const int c = (col << 6) | (y0 + j); if (!seen[size_t(c)]) { seen[size_t(c)] = 1; e.emplace_back(uint16_t(c), uint8_t(blk)); } --left; }
      }
      std::sort(e.begin(), e.end());
      pcs.emplace_back(k * 7, e);
    }
    std::vector<uint8_t> bytes;
    vox::reg_encode_for_test(777, r, 0, pcs, &bytes);
    total += int64_t(bytes.size()) + 40 + 30 * 32;   // the container's head, and the far cells of each piece (most cells of a piece with that many changes)
  }
  return total;
}

// ------------------------------------------------------------------ the same bytes on every host (the web test builds the same region and loads this one)
const Plan kFixturePlan{20, 21, 40, 36};
std::vector<uint8_t> fixture_bytes() {
  vox::reg_test_knob(0, 0);
  Host h;
  h.bind_mem();
  if (!start(h, 0, 0)) return {};
  build(h, kFixturePlan);
  settle(h);
  h.flush();
  const auto it = h.mem.find(std::make_tuple(kSeed, int64_t(0), int64_t(0)));
  return it == h.mem.end() ? std::vector<uint8_t>() : it->second;
}
// the world hash (ec_stat 17) of the window round (30, 30) after a program started with `bytes` stored for region (0, 0)
int64_t hash_after_load(const std::vector<uint8_t>& bytes, bool* tower) {
  vox::reg_test_knob(0, 0);
  Host h;
  h.bind_mem();
  h.mem[std::make_tuple(kSeed, int64_t(0), int64_t(0))] = bytes;
  if (!start(h, 30, 30)) return -1;
  tick(h, 30);
  *tower = vox::get(kFixturePlan.tx, 30, kFixturePlan.tz) == 7 && vox::get(kFixturePlan.px + 3, 12, kFixturePlan.pz + 3) == 0 && vox::get(kFixturePlan.px + 3, 7, kFixturePlan.pz + 3) == 1;
  return ec_stat(17);
}
std::string slurp_text(const std::string& path) { std::vector<uint8_t> v; ls::read_bounded_bytes(path, v, 1 << 20); return std::string(v.begin(), v.end()); }
// the same for a region of rule 2 (format 4): the tower and the pit in region 1 (x 512 on) of the cart with the second rule
const Plan kLand2Plan{600, 20, 620, 36};
std::vector<uint8_t> land2_bytes() {
  vox::reg_test_knob(0, 0);
  Host h;
  h.bind_mem();
  g_src_override = cart_rule2();
  if (!start(h, 610, 30)) { g_src_override.clear(); return {}; }
  build(h, kLand2Plan);
  settle(h);
  h.flush();
  g_src_override.clear();
  const auto it = h.mem.find(std::make_tuple(kSeed, int64_t(1), int64_t(0)));
  return it == h.mem.end() ? std::vector<uint8_t>() : it->second;
}
int64_t land2_hash(const std::vector<uint8_t>& bytes, bool* tower) {
  vox::reg_test_knob(0, 0);
  Host h;
  h.bind_mem();
  h.mem[std::make_tuple(kSeed, int64_t(1), int64_t(0))] = bytes;
  g_src_override = cart_rule2();
  if (!start(h, 610, 30)) { g_src_override.clear(); return -1; }
  tick(h, 30);
  g_src_override.clear();
  *tower = vox::get(kLand2Plan.tx, 30, kLand2Plan.tz) == 7 && vox::get(kLand2Plan.px + 3, 12, kLand2Plan.pz + 3) == 0 && vox::get(kLand2Plan.px + 3, 7, kLand2Plan.pz + 3) == 1 && vox::get(kLand2Plan.px + 20, 29, kLand2Plan.pz + 3) == 2;
  return ec_stat(17);
}
void fixture_test(const std::string& repo, bool write) {
  const std::string dir = repo + "/console/tests/fixtures/";
  const std::vector<uint8_t> mine = fixture_bytes();
  bool tower = false;
  const int64_t hash = hash_after_load(mine, &tower);
  ok(!mine.empty() && tower, "a tower and a pit built, saved and loaded again in a fresh program are there");
  const std::vector<uint8_t> l2 = land2_bytes();
  bool l2tower = false;
  const int64_t l2hash = land2_hash(l2, &l2tower);
  ok(!l2.empty() && l2[2] == 4 && l2tower, "a tower and a pit built in a region of rule 2, saved (format 4) and loaded again in a fresh program are there, on the new hills");
  if (write) {
    ls::atomic_write_file(dir + "region_land2.bin", l2.data(), l2.size());
    const std::string t2 = "bytes " + std::to_string(l2.size()) + "\nhash " + std::to_string(l2hash) + "\n";
    ls::atomic_write_file(dir + "region_land2.txt", reinterpret_cast<const uint8_t*>(t2.data()), t2.size());
    ls::atomic_write_file(dir + "region_tower.bin", mine.data(), mine.size());
    const std::string t = "bytes " + std::to_string(mine.size()) + "\nhash " + std::to_string(hash) + "\n";
    ls::atomic_write_file(dir + "region_tower.txt", reinterpret_cast<const uint8_t*>(t.data()), t.size());
    std::printf("fixture written: %zu bytes, hash %lld\n", mine.size(), (long long)hash);
    return;
  }
  std::vector<uint8_t> pinned;
  ls::read_bounded_bytes(dir + "region_tower.bin", pinned, 1 << 20);
  ok(pinned == mine, "the region this core writes for the tower and the pit is byte for byte the pinned file console/tests/fixtures/region_tower.bin (the web test builds it again and compares)");
  bool tower2 = false;
  const int64_t hash2 = hash_after_load(pinned, &tower2);
  char want[64];
  std::snprintf(want, sizeof want, "hash %lld", (long long)hash2);
  ok(tower2 && slurp_text(dir + "region_tower.txt").find(want) != std::string::npos, "loading the pinned file gives the pinned world (hash " + std::to_string(hash2) + "); the web module loads the same file and must give the same hash");
  {
    std::vector<uint8_t> pin2;
    ls::read_bounded_bytes(dir + "region_land2.bin", pin2, 1 << 20);
    ok(pin2 == l2, "the region of rule 2 this core writes is byte for byte the pinned file console/tests/fixtures/region_land2.bin (format 4; the web test builds it again and compares)");
    bool t2 = false;
    const int64_t h2 = land2_hash(pin2, &t2);
    char want2[64];
    std::snprintf(want2, sizeof want2, "hash %lld", (long long)h2);
    ok(t2 && slurp_text(dir + "region_land2.txt").find(want2) != std::string::npos, "loading the pinned region of rule 2 gives the pinned world (hash " + std::to_string(h2) + ")");
  }
  std::vector<uint8_t> bent = pinned;
  bent[bent.size() / 2] ^= 1;
  bool t3 = false;
  const int64_t hash3 = hash_after_load(bent, &t3);
  control("fixture: one changed byte of the region file changes the world (or the file is refused)", hash3 != hash2 || !t3);
  std::printf("FIXTURE region_tower.bin %zu bytes, world hash %lld\n", pinned.size(), (long long)hash2);
}

}  // namespace

// ------------------------------------------------------------------ things through the real files: a farm, the program again, the same things (the store does not look into the bytes)
void things_files_test() {
  vox::reg_test_knob(0, 0);
  Dir d;
  int64_t hash1 = 0, n1 = 0;
  {
    Host h;
    h.base = d.base();
    h.use_files = true;
    if (!start(h, 0, 0)) { ok(false, "things in files: the cart starts"); stop(h); return; }
    for (int i = 0; i < 30; ++i) { S()[13] = 0; cmd(3, 1, 10 + 3 * i, 30, 6 + (i % 5) * 3, 100 + i, i % 7, 0); tick(h); }
    for (int k = 0; k < 9; ++k) { S()[13] = k; cmd(3, 2, 5, 31, 5, 200 + k, 9 - k, 0); tick(h); }
    S()[13] = 3; cmd(3, 3, -40, 31, 20, -5, 77, 1 << 20); tick(h);   // the cow stands in the next region: a second file
    cmd(4); tick(h);
    hash1 = S()[31]; n1 = S()[32];
    stop(h);
  }
  ok(n1 == 40 && d.count() >= 2, "things in files: 40 things are made and their two regions are files on the card (" + std::to_string(n1) + " things, " + std::to_string(d.count()) + " files)");
  {
    Host h2;
    h2.base = d.base();
    h2.use_files = true;
    const bool up = start(h2, 0, 0);
    tick(h2, 30);
    cmd(4); tick(h2);
    ok(up && S()[31] == hash1 && S()[32] == 40 && S()[30] == 0, "things in files: after the program starts again from the card the same 40 things are there and vox_saved is 0 (" + std::to_string(S()[32]) + " things, vox_saved " + std::to_string(S()[30]) + ")");
    stop(h2);
  }
  vox::reg_test_knob(0, 0);
}

int main(int argc, char** argv) {
  std::string repo; bool write_fixture = false, bench = false, moment = false; std::string example, measure; int measure_min = 30;
  for (int i = 1; i < argc; ++i) { if (!std::strcmp(argv[i], "--repo") && i + 1 < argc) repo = argv[++i]; else if (!std::strcmp(argv[i], "--write-fixture")) write_fixture = true; else if (!std::strcmp(argv[i], "--bench")) bench = true; else if (!std::strcmp(argv[i], "--moment")) moment = true; else if (!std::strcmp(argv[i], "--measure") && i + 1 < argc) measure = argv[++i]; else if (!std::strcmp(argv[i], "--minutes") && i + 1 < argc) measure_min = std::atoi(argv[++i]); else if (!std::strcmp(argv[i], "--example") && i + 1 < argc) example = argv[++i]; }
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  std::printf("region test\n");
  if (!measure.empty()) return measure_example(measure, measure_min) ? 0 : 1;
  if (!example.empty()) return example_cost(example) ? 0 : 1;
  if (bench) { timing(8); timing(24); timing(64); slice_cost(24); slice_cost(64); }   // only the costs (the handheld)
  if (bench || moment) { int tk = 0; for (int c = 0; c < 2; ++c) { moment_cost(64, c != 0, 0, &tk); moment_cost(24, c != 0, 200000, &tk); moment_cost(24, c != 0, 1000000, &tk); } return 0; }
  if (write_fixture) { fixture_test(repo, true); return g_fails ? 1 : 0; }
  if (!repo.empty()) fixture_test(repo, false);
  // ---- a stranger's file
  ok(hostile_ok(false), "a stranger's region file is refused on every wrong number (the key, the format, a block that does not exist, a run past the piece, the end), and 30,000 damaged ones do nothing");
  control("hostile file: the loader without its checks takes a file with a block that does not exist and a run past the piece", !hostile_ok(true));
  ok(flow_format_ok(), "region format 3 (running liquid): a good file is taken, every other form of it and every cut is refused, formats 1 and 2 are still taken, 30,000 damaged files do nothing");
  ok(newer_format_left_alone(), "a region file of a newer format than the program knows is refused, the log says it is a newer program's and not damaged, and the files are never written over");
  ok(format4_ok(), "region format 4 (the land rule of a region): a good file is taken, a region of rule 1 is written as it was, every cut and every wrong flag is refused, 30,000 damaged files do nothing, the program of today refuses it");
  {
    std::string why;
    const bool lnok = land_numbers_ok(false, &why);
    ok(lnok, "a world of the first rule with a tower, the program given a second rule: the tower keeps its ground, a region never touched has the new hills, both after a save and a load, and the far map agrees; a number above the newest uses the newest and the log says so once (" + why + ")");
    control("land numbers: the numbers of the regions not read (the tower's region takes the new rule)", !land_numbers_ok(true, nullptr));
  }
  {
    // the sixteen big-save slots: 4 and 15 take a save, a slot that was never written stays empty
    vox::reg_test_knob(0, 0);
    Host h; h.bind_mem(); g_src_override.clear();
    if (!start(h, 0, 0)) ok(false, "slots: the start");
    cmd(14); tick(h, 3);
    ok(S()[31] > 0 && S()[34] > 0, "blob_save takes slots 4 and 15 (the slot is the low four bits of the argument, so 15 is the last)");
    ok(ec_blob_pending(15) && ec_blob_pending(4) && !ec_blob_pending(5) && S()[36] == 0, "slots 4 and 15 are pending for the host, slot 5 is not and says none");
    stop(h);
  }
  {
    std::string why;
    const bool cok = land_cap_ok(false, &why);
    ok(cok, "a world held at rule 1 (vox_land) keeps rule 1 in land nobody has changed, near and far, across a restart; a first change is stored as rule 1; growing gives untouched regions rule 2 and leaves the built one; above the newest is the newest: " + why);
    control("land cap: the world's rule not held (untouched regions take the newest)", !land_cap_ok(true, nullptr));
  }
  {
    std::string why;
    const bool mok = moment_ok(&why);
    ok(mok, "one moment for the save: blob_save makes the changed regions safe first (in the same tick, in slices), the blob goes to the host only then and blob_info says 1 until then; no change in the world, no wait; a full store does not hold the blob (" + why + ")");
    const Moment c = moment_run(1, 0, true);
    control("one moment: a blob that does not wait for the regions goes to the host at once, with the regions unwritten", c.released && c.waited == 0 && !c.regions_safe_at_release);
  }
  {
    int w = 0, wc = 0, wq = 0;
    const int between = writes_between(0, true, &w), control_between = writes_between(1, true, &wc), quiet = writes_between(0, false, &wq);
    ok(between == 0 && w >= 6 && quiet >= 3, "a cart that saves every 30 seconds: its regions are written with its saves (" + std::to_string(w) + " writes, " + std::to_string(between) + " between two saves); a cart that stopped saving has its land written all the same (" + std::to_string(quiet) + " writes in 200 seconds)");
    control("the periodic save at its own pace: the land is newer than the cart's block for up to 30 seconds (" + std::to_string(control_between) + " of " + std::to_string(wc) + " writes)", control_between > 0);
  }
  for (int fails : {1, 4}) {
    const Retry a = retry_run(0, fails), c = retry_run(1, fails);
    const std::string say = std::to_string(fails) + " failed write(s): " + std::to_string(a.behind) + " blocks behind after five minutes, " + std::to_string(a.blobs) + " blobs, " + std::to_string(a.ahead) + " ahead of their land, longest wait " + std::to_string(a.longest_wait) + " ticks";
    ok(a.behind == 0 && a.ahead == 0 && a.blobs >= 10 && a.longest_wait <= 60 && a.tries >= fails + 5, "a region whose write failed is tried again with each save of a cart that saves every 30 seconds, and from then on the land goes with the block again (" + say + ")");
    ok(a.truth && a.unsaved_end == 0 && a.unsaved_most >= fails * 1700, "vox_unsaved: what was set that long ago or longer is in the file, 0 when all is, and it grows while the writes fail (at most " + std::to_string(a.unsaved_most) + ", at the end " + std::to_string(a.unsaved_end) + ")");
    control("a region that failed once is left to the periodic save: " + std::to_string(c.behind) + " blocks are never stored", c.behind > 5);
  }
  for (int delay : {1, 5, 40}) {
    const EveryTick e = every_tick_run(delay, 900);
    std::printf("EVERY TICK, a store that takes %d ticks: %d blobs taken in 900 ticks (last %d), %d ahead of their region, longest wait %d ticks, %d region writes\n", delay, e.taken, e.last_n, e.ahead, e.longest_wait, e.region_writes);
    ok(e.taken >= 8 && e.longest_wait <= 200 && e.last_n >= 700, "a cart that saves in every tick while the player builds in every tick: its blobs go on reaching the host (" + std::to_string(e.taken) + " in 900 ticks, longest wait " + std::to_string(e.longest_wait) + ")");
    ok(e.taken > 0 && e.ahead == 0, "none of these blobs says more was built than the region file holds (" + std::to_string(e.ahead) + " do)");
    ok(e.region_writes <= 17, "and the regions are written at the console's pace, not the cart's: at most one write a second (" + std::to_string(e.region_writes) + " in 15 seconds)");
  }
  for (int delay : {0, 30}) {
    std::string why;
    const bool cw = closed_world_ok(delay, &why);
    ok(cw, "a save, and another world in the next tick: the blob still waits for the regions of the world that was left (" + why + ")");
  }
  ok(pause_stores_blob(), "the pause screen opened in the tick of a save (no tick comes any more): the region and the blob are both stored");
  ok(flush_twice(false) && flush_twice(true), "a flush while a write of the region is on its way writes what changed since, also when that is the way back to the state before it");
  ok(leaving_stores_region(), "the game is closed and the cart changes a block in the tick of its last save: the block is in the region file and the save beside it");
  {
    const int n = newer_rules_said();
    ok(n >= 1 && n <= 3, "three regions of numbers above the cart's newest, seen in turns: the log names them at most once each (" + std::to_string(n) + " lines)");
  }
  {
    int64_t wet0 = -1, src0 = 0, wet1 = -1, src1 = 0;
    const bool a0 = seam_water(false, &wet0, &src0), a1 = seam_water(true, &wet1, &src1);
    ok(a0 && a1 && src0 > 100 && wet0 == 0, "running water at the seam of rule 1 and rule 2: a pond of the land beside the open air of the other rule does not run when the pieces meet (" + std::to_string(src0) + " source cells, " + std::to_string(wet0) + " running)");
    control("seam water: a change of the player beside the pond does set it running (so the quiet above is not a world where nothing can run)", wet1 > 0);
  }
  {
    std::string why;
    const bool lf = land_forms_ok(&why);
    ok(lf, "the forms of the land annotation: the old ones load, the new ones with the rule load, a number above 1 without the rule parameter, a number out of range, and @land and @far naming different numbers are refused with a message (" + why + ")");
  }
  ok(world_number_ok(), "a world number named by the cart before is not the next cart's: its changes are stored under its own world");
  ok(hostile_load_ok(), "a region delivered as a file for another region, or as garbage, is refused: the land there is as the rule makes it, nothing is written outside, and the game is told (vox_saved bit 4)");

  things_files_test();
  // ---- a tower, a pit, 5,000 blocks, the program again
  for (int far_out = 0; far_out < 2; ++far_out) {
    const int64_t bx = far_out ? 100000000 : 100, bz = far_out ? -50000000 : 100;
    const std::string where = far_out ? "100 million blocks out" : "at home";
    const Outcome o = restart_run(bx, bz, 0);
    ok(o.bad_before == 0, "the tower and the pit are built as planned, " + where);
    ok(o.left_ram, "the region of the tower is out of memory after the 5,000 blocks, " + where);
    ok(o.files > 0, "the changes reached the store, " + where);
    ok(o.bad_after == 0, "the program started again and back at the tower: every block is there (tower, hollow, pit), " + where);
    ok(o.pit_far && o.tower_far, "the far map shows the pit and the tower from far away after the restart, " + where);
    ok(!o.buried_lit, "a lamp block buried in the stone is not a lamp of the far map, " + where);
    ok(o.lamp_far, "the far map shows the lamp (the fourth byte, 128 or more) of a piece that left, after the restart, " + where);
    std::printf("RESTART %s: blocks wrong before %lld, after %lld; files %d; far pit %d tower %d; left memory %d\n", where.c_str(), (long long)o.bad_before, (long long)o.bad_after, o.files, o.pit_far, o.tower_far, o.left_ram);
  }
  {
    const Outcome o1 = restart_run(100, 100, 1);
    control("restart: changes forgotten when a piece leaves", o1.bad_after != 0);
    const Outcome o2 = restart_run(100, 100, 2);
    control("restart: the far map that keeps only a higher block (a hole is forgotten)", !o2.pit_far);
    const Outcome o5 = restart_run(100, 100, 5);
    control("restart: the lamp left out of a far cell that a piece keeps", !o5.lamp_far);
    const Outcome o3 = restart_run(100, 100, 3);
    control("restart: the store loses every write", o3.bad_after != 0);
  }

  {
    const Outcome o4 = restart_run(100, 100, 4);
    ok(o4.bad_after == 0 && o4.bad_before == 0 && o4.files > 0, "saves in slices begun every 2 ticks while the player builds and walks away: after the restart every block is there (wrong blocks " + std::to_string(o4.bad_after) + ")");
  }

  // ---- walking alone
  {
    const Walk w = walk_alone(36000, 0);   // ten minutes
    std::printf("WALK 10 minutes: loads %lld, writes %lld, files %d, vox_saved bits %lld\n", (long long)w.loads, (long long)w.writes, w.files, (long long)w.saved_bits);
    ok(w.loads > 0 && w.writes == 0 && w.files == 0 && w.saved_bits == 0, "ten minutes of walking over land that was only looked at asks for no write, leaves no file, and vox_saved stays 0");
    const Walk c = walk_alone(3600, 1);
    control("walking: a core that saves every region it has loaded", c.writes > 0 || c.files > 0);
  }

  // ---- the rate
  {
    const int64_t w = writes_in(5400, 0);   // 90 seconds of building
    std::printf("RATE: 90 seconds of one block every 10 ticks: %lld writes\n", (long long)w);
    ok(w >= 1 && w <= 4, "changes are written at most every 30 seconds (90 seconds of building: 1 to 4 writes)");
    const int64_t c = writes_in(5400, 5);
    control("rate: a save every 5 ticks", c > 20);
  }

  // ---- damage
  ok(fall_back_ok(0), "the newest copy of a region is damaged: the older copy is read (the tower, not the pit), and nothing is called damaged");
  control("damage: a reader that takes the newest copy without its check sum", !fall_back_ok(1));
  ok(damaged_never_overwritten(false), "both copies damaged: the land is made new, the log and vox_saved (bit 4) say so, vox_unsaved says never for that region and 0 for the stored one beside it, and the damaged files are never written over");
  control("damage: a store that overwrites a damaged region", !damaged_never_overwritten(true));

  // ---- a full store
  ok(full_store_ok(false), "a store that is full: the saved region is not touched, vox_saved tells (bits 1 and 2), the log says so, and when there is room again the changes are written");
  control("full: a store that empties the older copy before it fails", !full_store_ok(true));
  ok(total_limit_ok(false), "the total of a cart's region files: a new region is not stored when it is reached, the stored ones are not touched, vox_saved says bit 16 (not 2), the log says it once, and the region is stored when there is room");
  control("limit: with the total limit off a new region is stored past it", !total_limit_ok(true));
  ok(ls::kRegTotalBytes >= int64_t(32) * 1024 * 1024, "the total leaves room for what an honest player builds (about 100 KB in half an hour of building a tower every two seconds)");
  ok(memory_cap_tells(), "changes beyond what memory may hold are told to the game (vox_saved bit 8, a line in the log)");

  // ---- several worlds
  ok(worlds_ok(false), "worlds 1 and 12 side by side: each has its own land and changes, erasing world 1 leaves world 12's files");
  control("worlds: an erase by the start of the name takes world 12 along", !worlds_ok(true));
  ok(list_not_stale(), "worlds: a list asked for before an erase is not taken after it (the erased world is not listed)");
  ok(list_names_ok(false), "the list of the stored worlds reads exact region file names only (a temporary file, a stranger, a cut name and a folder are not worlds; a negative number is)");
  control("worlds: a list that takes a temporary file as a world", !list_names_ok(true));

  // ---- what 100 hours of building cost
  {
    int64_t f1 = 0, f6 = 0;
    const int64_t worst = cost_100h(1, &f1), walls = cost_100h(6, &f6);
    std::printf("COST100H: 360,000 blocks in 12 regions: every block alone %lld bytes (%lld KB), walls and towers of 6 %lld bytes (%lld KB); on a card with 4 KB clusters %lld KB in %lld files of two copies\n",
                (long long)worst, (long long)worst / 1024, (long long)walls, (long long)walls / 1024, (long long)(f1 * 2 * (((worst / f1) + 4095) / 4096 * 4)), (long long)(f1 * 2));
    ok(worst < 2 * 1024 * 1024 && walls < worst && f1 == 12, "100 hours of building (360,000 blocks) cost under 2 MB even when no two blocks touch, and much less for walls");
  }
  // ---- the cost of a save and a load
  {
    int tk = 0, tc = 0;
    double w = 1e9;
    for (int k = 0; k < 3; ++k) { const double one = moment_cost(64, k > 0, 0, k > 0 ? &tc : &tk); w = std::min(w, std::max(one, 0.0)); }   // (the best of three: a busy machine takes a tick away now and then)
    ok(tk >= 4 && tk < 100 && tc >= 4 && tc < 100 && w < 6.0, "a blob_save with 160,000 changed cells in one region, or in four: they are read in slices (" + std::to_string(tk) + " and " + std::to_string(tc) + " ticks until the blob is handed over), no tick of this machine took 6 ms (the handheld is slower: --bench there prints MOMENT)");
    // a region that was built in everywhere: few changes in each of its pieces, and 256 pieces of it in the window. The looking at them is the work, not the number of changes (all in one tick took 30 ms on the handheld)
    int tf = 0, tg = 0;
    moment_cost(24, false, 200000, &tf);
    moment_cost(24, true, 200000, &tg);
    ok(tf >= 10 && tf < 100 && tg >= 10 && tg < 100, "a blob_save in a region with changes in every piece, and in four of them, is spread over ticks by its work (" + std::to_string(tf) + " and " + std::to_string(tg) + " ticks)");
  }
  timing(8);
  timing(24);
  timing(64);
  if (g_fails) { std::fprintf(stderr, "vox_region_test: FAIL (%d of %d checks)\n", g_fails, g_checks); return 1; }
  std::printf("vox_region_test: PASS (%d checks, 0 failed)\n", g_checks);
  return 0;
}
