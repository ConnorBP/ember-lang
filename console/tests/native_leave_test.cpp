// native_leave_test: leaving a game on the handheld host (BlobHost::leave, console/native/blob_store.hpp). The blocks of an endless world (region files) and the big save
// (satchel) belong together: a game that is left before it has called blob_save in this run must still be asked to save, once it has run for a second (60 ticks), with its
// changed blocks written first and the big save after them. Else the next start finds the blocks without the satchel.
// The cart places a block and counts it in its satchel; while leaving() is set it saves the satchel. Cases, each read from the files alone and then from a fresh start:
//   - a game that knows blob_save, left after 120 ticks, never having saved: the block and the satchel of the same moment, none of the block's writes after the satchel's, and a
//     fresh start finds both
//   - the same game left in its first ticks (under a second): not asked, nothing of the satchel is written (a game that has not loaded its own save must not save over it)
//   - a game whose text does not name blob_save: not asked
//   - control: the "same moment" check must see the old fault (the block stored, no satchel): the game that is not asked is judged torn
//   - control: a game that saved on its own before is asked as it was, at any tick
// Prints "native_leave_test: PASS" on success.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "../native/blob_store.hpp"
#include "../native/region_store.hpp"
#include "console_vox.hpp"
#include "console_vox_region.hpp"
#include "region_test_cart.hpp"

namespace ls = ember::linux_save;
namespace vox = ember::console::vox;
namespace fs = std::filesystem;
using namespace region_cart;

namespace {
int g_fails = 0, g_checks = 0;
void ok(bool c, const std::string& what) { ++g_checks; if (!c) { ++g_fails; std::fprintf(stderr, "FAIL %s\n", what.c_str()); } }

// slot 1, 2: the camera; 11, 12: a command (12 = 1: put the block at 4, 5, 6 and count it); 33: blob_info of the satchel; 34: ticks seen
const char* const kLeaveCart = R"EMB(
global seed: i64 = 777;
global last: i64 = 0;
global built: i64 = 0;
global parted: i64 = 0;
global bsv: u8[64];
@land
fn make(x0: i64, z0: i64) {
    for (let mut x: i64 = x0; x < x0 + 16; x += 1) {
        for (let mut z: i64 = z0; z < z0 + 16; z += 1) {
            vox_box(at(x, 0, z), at(x, 18, z), 1, -1);
            vox_set(x, 19, z, 2);
        }
    }
}
@far
fn look(x: i64, z: i64) -> i64 { return far(20, 2); }
@on_tick
fn tick() {
    if (load(11) != last) {
        last = load(11);
        if (load(12) == 1) { vox_set(load(4), load(5), load(6), 7); built += 1; }
        if (load(12) == 2) { bsv[0] = built as u8; save(31, blob_save(bsv[..], 3 + 16 * 8)); }   // the game saves on its own
    }
    vox_cam(load(1) * 256 + 128, 40 * 256, load(2) * 256 + 128);
    vox_look(0, 0, 24, 0);
    save(33, blob_info(3, 0));
    if (leaving() != 0) {
        if (parted == 0 && built > 0) { parted = 1; vox_set(load(4) + 1, load(5), load(6), 7); built += 1; }   // the last block, put down in the tick of leaving
        bsv[0] = built as u8;
        blob_save(bsv[..], 3 + 16 * 8);
    }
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

constexpr int kBx = 5, kBz = 5, kBy = 20;

struct Dir {
  std::string path;
  Dir() { char t[] = "/tmp/native_leave_test.XXXXXX"; const char* d = mkdtemp(t); path = d ? d : ""; }
  fs::path base() const { return fs::path(path) / "world.epsav"; }
  ~Dir() {
    std::error_code ec;
    for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) { std::error_code e2; fs::remove(it->path(), e2); }
  }
};

struct Seen {
  int blocks = 0;              // the blocks of the game in the region file
  bool block = false;          // one is
  int blob_state = 0;          // the satchel's slot: 0 none, 2 stored, 4 damaged
  int satchel = -1;            // its first byte
  bool region_after_blob = false;   // a region was written when the satchel was already there
  bool whole() const { return blocks == (blob_state == 2 ? satchel : 0); }   // the blocks and the satchel of the same moment: the satchel counts the blocks built
};

void place_block(int64_t& seq) { S()[12] = 1; S()[4] = kBx; S()[5] = kBy; S()[6] = kBz; S()[11] = int32_t(++seq); }

int blocks_in_files(const fs::path& base) {
  const ls::RegionRead r = ls::region_read_best(base, kSeed, 0, 0);
  if (r.state != 2) return 0;
  std::vector<std::pair<int, vox::Edits>> pcs;
  if (!vox::reg_parse_for_test(r.data.data(), r.data.size(), kSeed, 0, 0, &pcs)) return 0;
  int n = 0;
  for (const auto& p : pcs) for (const auto& e : p.second) if (e.second == 7) ++n;
  return n;
}

// One run: start the game, play `ticks` ticks (the block is placed at tick 5 when `build`), the game saves on its own after that when `own_save`, then leave.
Seen run(const Dir& d, bool knows, int ticks, bool build, bool own_save = false) {
  Seen out;
  g_src_override = kLeaveCart;
  if (!load_cart()) { std::fprintf(stderr, "cart did not load: %s\n", std::string(ec_diag_ptr(), size_t(ec_diag_len())).c_str()); return out; }
  for (int i = 0; i < 64; ++i) S()[i] = 0;
  ls::BlobHost host;
  host.min_gap_ms = 0;
  const fs::path base = d.base();
  bool after = false;
  host.regions.writer = [&](const fs::path& p, const uint8_t* data, size_t n) {
    if (ls::blob_read_best(base, 3).state == 2) after = true;   // a region written behind the satchel is a moment the satchel does not speak of
    return ls::region_default_writer(p, data, n);
  };
  ls::SaveTarget target;
  target.cart_id = "world";
  target.script_path = (fs::path(d.path) / "world.ember").string();
  host.bind(target, knows);
  cam(kBx, kBz);
  auto tick = [&] { ec_tick(0); host.poll(); };
  int64_t seq = 0;
  int t = 0;
  // the view must be ready before the block goes in (or the change has no region yet). The store's thread is waited for: on a busy machine thousands of ticks pass before it runs at all
  if (build) for (; t < 4000 && ec_vox_info(9) < 100; ++t) { tick(); host.regions.wait_idle(8000); }   // (a run that only looks at the first ticks must not spend them)
  if (build) ok(ec_vox_info(9) >= 100, "the land round the player is made before the block is placed");
  if (build) { place_block(seq); tick(); ++t; tick(); ++t; }
  if (own_save) { S()[12] = 2; S()[11] = int32_t(++seq); tick(); ++t; }
  // the count of ticks is the game's (ec_stat(0)): play until it has run for `ticks`
  while (ec_stat(0) < ticks) tick();
  host.leave([] { ec_tick(0); });
  out.blocks = blocks_in_files(base);
  out.block = out.blocks > 0;
  const ls::BlobRead b = ls::blob_read_best(base, 3);
  out.blob_state = b.state;
  out.satchel = b.state == 2 && !b.data.empty() ? int(b.data[0]) : -1;
  out.region_after_blob = after;
  host.unbind();
  return out;
}

// a fresh start over the same files: what the game sees
struct Again { bool block = false; int blob = -1; };
Again start_again(const Dir& d) {
  Again a;
  g_src_override = kLeaveCart;
  if (!load_cart()) return a;
  for (int i = 0; i < 64; ++i) S()[i] = 0;
  ls::BlobHost host;
  host.min_gap_ms = 0;
  ls::SaveTarget target;
  target.cart_id = "world";
  target.script_path = (fs::path(d.path) / "world.ember").string();
  host.bind(target, true);
  cam(kBx, kBz);
  for (int t = 0; t < 4000 && ec_vox_info(9) < 100; ++t) { ec_tick(0); host.poll(); host.regions.wait_idle(8000); }
  for (int t = 0; t < 30; ++t) { ec_tick(0); host.poll(); }
  a.block = vox::get(kBx, kBy, kBz) == 7;
  a.blob = S()[33];
  host.unbind();
  return a;
}
}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  std::printf("native leave test\n");
  {   // the repair: asked after a second, blocks first
    Dir d;
    const Seen s = run(d, true, 120, true);
    ok(s.block, "left after 120 ticks, never having saved: the changed block is stored");
    ok(s.blob_state == 2 && s.satchel == 2, "left after 120 ticks, never having saved: the game was asked and its satchel (2 blocks built, one of them in the tick of leaving) is stored");
    ok(s.blocks == 2, "both blocks are stored, the one put down in the tick of leaving too");
    ok(s.whole(), "the block and the satchel are of the same moment");
    ok(!s.region_after_blob, "no region was written after the satchel was there (the blocks first, then the big save)");
    const Again a = start_again(d);
    ok(a.block, "a fresh start finds the block");
    ok(a.blob == 2, "a fresh start hands the game its satchel (state 2)");
  }
  {   // the first second: not asked
    Dir d;
    const Seen s = run(d, true, 0, false);
    ok(s.blob_state == 0, "left at the start (under 60 ticks): the game is not asked, nothing of its satchel is written");
  }
  {   // a game that does not name blob_save
    Dir d;
    const Seen s = run(d, false, 120, true);
    ok(s.block && s.blob_state == 0, "a game whose text does not name blob_save is not asked: its blocks are written and there is no satchel");
    ok(!s.whole(), "control: the same-moment check sees blocks without a satchel as torn (the fault before the repair)");
  }
  {   // a game that saved on its own: asked as before, at any tick
    Dir d;
    const Seen s = run(d, false, 0, true, true);
    ok(s.blob_state == 2 && s.satchel >= 1 && s.block && s.whole(), "a game that saved on its own is asked when it is left early (as before the repair)");
  }
  std::printf("native_leave_test: %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
