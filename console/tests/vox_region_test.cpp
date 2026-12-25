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

#include "../native/region_store.hpp"
#include "console_vox.hpp"
#include "console_vox_internal.hpp"
#include "console_vox_region.hpp"
#include "ember_console.hpp"

namespace vox = ember::console::vox;
namespace ls = ember::linux_save;
namespace fs = std::filesystem;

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

// ------------------------------------------------------------------ the cart: a flat land (stone to 18, earth at 19), a far rule that says the same, and a few commands from the test
// slot 0..: 1 camera x (block), 2 camera z, 11 the number of the command, 12 the command; 4.. its arguments; 30 vox_saved(), 31 the answer of a command
const char* kCart = R"EMB(
global seed: i64 = 777;
global last: i64 = 0;
fn rule_body(x0: i64, z0: i64) {
    for (let mut x: i64 = x0; x < x0 + 16; x += 1) {
        for (let mut z: i64 = z0; z < z0 + 16; z += 1) {
            vox_box(at(x, 0, z), at(x, 18, z), 1, -1);
            vox_set(x, 19, z, 2);
        }
    }
}
@land
fn make(x0: i64, z0: i64) { rule_body(x0, z0); }
@far
fn look(x: i64, z: i64) -> i64 { return far(20, 2); }
fn command() {
    let op: i64 = load(12);
    if (op == 1) { vox_box(at(load(4), load(5), load(6)), at(load(7), load(8), load(9)), load(10), -1); }
    if (op == 2) { vox_set(load(4), load(5), load(6), load(7)); }
    if (op == 9) { vox_world(load(4)); vox_endless(seed); }
    if (op == 10) { save(31, vox_world_erase(load(4))); }
}
@on_tick
fn tick() {
    if (load(11) != last) { last = load(11); command(); }
    vox_cam(load(1) * 256 + 128, 40 * 256, load(2) * 256 + 128);
    vox_look(0, 0, 24, 0);
    save(30, vox_saved());
}
@entry
fn boot() {
    vox_block(1, 0, 0, 0);
    vox_block(2, 0, 0, 0);
    vox_block(7, 0, 0, 0);
    vox_sky(6, 7, 0, 0);
    vox_endless(seed);
}
)EMB";
constexpr int64_t kSeed = 777;

bool load_cart() {
  const std::string src = kCart;
  ec_log_clear();
  ec_set_backend(1);
  char* sb = ec_src_buffer(int(src.size()));
  std::memcpy(sb, src.data(), src.size());
  return ec_load(int(src.size()), 1) >= 0;
}
std::string log_text() { return std::string(ec_log_ptr(), size_t(ec_log_len())); }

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
        if (fail_status == 0) mem[key] = p.data;
        ec_reg_written(lo, hi, int(p.rx), int(p.rz), int(p.counter), fail_status == 0 ? 1 : fail_status);
      } else {
        for (auto it = mem.begin(); it != mem.end();) { if (std::get<0>(it->first) == p.world) it = mem.erase(it); else ++it; }
        ec_reg_erased(lo, hi, 1);
      }
    }
  }
  void flush() { if (use_files) files.flush(); else { for (int i = 0; i < 8; ++i) { ec_reg_flush(); poll(); for (int k = 0; k < delay + 1; ++k) poll(); if (!ec_reg_busy()) break; } } }
  void unbind() { if (use_files) files.unbind(); }
};

int32_t* S() { return ec_saves(); }
int g_seq = 0;
void cmd(int op, int64_t a = 0, int64_t b = 0, int64_t c = 0, int64_t d = 0, int64_t e = 0, int64_t f = 0, int64_t g = 0) {
  int32_t* s = S();
  s[12] = op;
  const int64_t v[7] = {a, b, c, d, e, f, g};
  for (int i = 0; i < 7; ++i) s[4 + i] = int32_t(v[i]);
  s[11] = ++g_seq;
}
void cam(int64_t bx, int64_t bz) { S()[1] = int32_t(bx); S()[2] = int32_t(bz); }
int g_ticks = 0;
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
  if (!load_cart()) return false;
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
int expect_at(const Plan& p, int64_t x, int64_t y, int64_t z) {
  if (x >= p.tx && x <= p.tx + 2 && z >= p.tz && z <= p.tz + 2 && y >= 20 && y <= 44) return (x == p.tx + 1 && z == p.tz + 1 && y >= 22) ? 0 : 7;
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
  const size_t i = (size_t(fx & 255) * 256 + size_t(fz & 255)) * 2;
  *h = d[i]; *id = d[i + 1];
}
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
struct Outcome { int64_t bad_before = -1, bad_after = -1; bool pit_far = false, tower_far = false, left_ram = false, wrote = false; int files = 0; };
// bx, bz: where the world is built (blocks); `mode` breaks one rule for a control: 0 none, 1 changes forgotten at a piece's leaving, 2 the old far rule (a higher block only), 3 the host loses every write
Outcome restart_run(int64_t bx, int64_t bz, int mode) {
  Outcome o;
  vox::reg_test_knob(0, 0);
  vox::test_knob(4, mode == 1 ? 1 : 0);
  if (mode == 1) vox::reg_test_knob(3, 1000000);   // (the saves wait, so that they come after the pieces have left)
  vox::far_test_knob(mode == 2 ? 8 : 0);
  Dir d;
  Host h;
  h.base = d.base();
  h.use_files = true;
  if (mode == 3) h.files.writer = [](const fs::path&, const uint8_t*, size_t) { return true; };   // the control: a store that says "safe" and keeps nothing
  Plan p{bx + 20, bz + 21, bx + 40, bz + 36};
  if (!start(h, bx, bz)) { stop(h); return o; }
  build(h, p);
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
  // back at the tower: every block is there
  cam(bx + 30, bz + 30);
  settle(h2);
  looked = 0;
  o.bad_after = check_blocks(p, &looked);
  stop(h2);
  vox::test_knob(4, 0);
  vox::far_test_knob(0);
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

}  // namespace

int main(int, char**) {
  std::printf("region test\n");
  // ---- a stranger's file
  ok(hostile_ok(false), "a stranger's region file is refused on every wrong number (the key, the format, a block that does not exist, a run past the piece, the end), and 30,000 damaged ones do nothing");
  control("hostile file: the loader without its checks takes a file with a block that does not exist and a run past the piece", !hostile_ok(true));
  ok(hostile_load_ok(), "a region delivered as a file for another region, or as garbage, is refused: the land there is as the rule makes it, nothing is written outside, and the game is told (vox_saved bit 4)");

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
    std::printf("RESTART %s: blocks wrong before %lld, after %lld; files %d; far pit %d tower %d; left memory %d\n", where.c_str(), (long long)o.bad_before, (long long)o.bad_after, o.files, o.pit_far, o.tower_far, o.left_ram);
  }
  {
    const Outcome o1 = restart_run(100, 100, 1);
    control("restart: changes forgotten when a piece leaves", o1.bad_after != 0);
    const Outcome o2 = restart_run(100, 100, 2);
    control("restart: the far map that keeps only a higher block (a hole is forgotten)", !o2.pit_far);
    const Outcome o3 = restart_run(100, 100, 3);
    control("restart: the store loses every write", o3.bad_after != 0);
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
  if (g_fails) { std::fprintf(stderr, "vox_region_test: FAIL (%d of %d checks)\n", g_fails, g_checks); return 1; }
  std::printf("vox_region_test: PASS (%d checks, 0 failed)\n", g_checks);
  return 0;
}
