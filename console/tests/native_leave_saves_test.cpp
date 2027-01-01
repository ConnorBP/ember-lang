// native_leave_saves_test: a game that is closed (BlobHost::leave, console/native/blob_store.hpp) never takes a stored save away from its player. The rules are in console_blob.hpp:
//   - a game with a menu, closed in its menu with a save stored that it has not loaded: not asked to save, both copies stay byte for byte
//   - the same game after CONTINUE: asked; what it holds is stored, and the copy from before the closing stays whole however often it saves in its last ticks
//   - a game with several slots that has loaded one of them: asked; the slots it has not loaded stay, the empty ones and its own are stored
//   - a new game over a stored save: kept away from it until it has saved once itself; the log says so
//   - a game with nothing stored is asked as before (the new world of native_leave_test)
// The store is played with a program that is killed (SIGKILL) at every point of every write, after every tick, and with writes that fail: a save always loads, and it is the stored one
// or the next one. Controls: the rules from before (every slot counts as loaded; no number of the first save of a closing) lose the save, caught by the same checks.
// Prints "native_leave_saves_test: PASS" on success.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../native/blob_store.hpp"
#include "console_blob.hpp"
#include "region_test_cart.hpp"

namespace ls = ember::linux_save;
namespace blob = ember::console::blob;
namespace fs = std::filesystem;
using namespace region_cart;

namespace {
int g_fails = 0, g_checks = 0;
void ok(bool c, const std::string& what) { ++g_checks; if (!c) { ++g_fails; std::fprintf(stderr, "FAIL %s\n", what.c_str()); } }

// Slot 0: the gold; slot 1: the settings, loaded when the game starts; slot 2: a place of its own that is never stored before. Button 4: CONTINUE, 5: NEW GAME, 1: NEW GAME that saves at
// once. 20 gold a second while it plays. It saves when the console says it is leaving, in every tick of that, as the guide says, whether it plays or not.
const char* const kMenuCart = R"EMB(
global G: u8[64];
global playing: i64 = 0;
global gold: i64 = 0;
global sound: i64 = 0;
global t: i64 = 0;
fn put() { G[0] = (gold & 255) as u8; G[1] = ((gold >> 8) & 255) as u8; save(30, blob_save(G[..], 64 << 4)); }
@on_tick
fn tick() {
    cls(1);
    t += 1;
    if (t == 1 && blob_load(G[..], 1) > 0) { sound = G[0] as i64; }
    if (playing == 0) {
        if (btnp(4) && blob_load(G[..], 0) > 0) { playing = 1; gold = (G[0] as i64) | ((G[1] as i64) << 8); }
        if (btnp(5)) { playing = 1; gold = 1000; }
        if (btnp(1)) { playing = 1; gold = 1000; put(); }
    } else if (t % 3 == 0) { gold += 1; }
    if (leaving() != 0) {
        put();
        G[0] = (sound + 1) as u8; save(31, blob_save(G[..], 1 + (64 << 4)));
        if (playing == 1) { G[0] = 77; save(32, blob_save(G[..], 2 + (64 << 4))); }
    }
    save(20, gold); save(21, playing);
}
)EMB";

// ---- the store's write with points to die at
int g_kill_write = 0, g_kill_stage = 0, g_write_no = 0;
void die_if(int stage) { if (g_kill_write > 0 && g_write_no == g_kill_write && g_kill_stage == stage) raise(SIGKILL); }
bool write_all(int fd, const uint8_t* d, size_t n) {
  while (n > 0) { const ssize_t k = ::write(fd, d, n); if (k < 0) { if (errno == EINTR) continue; return false; } d += k; n -= size_t(k); }
  return true;
}
bool staged_writer(const fs::path& dest, const uint8_t* d, size_t n) {
  ++g_write_no;
  die_if(1);
  const std::string tmp = dest.string() + ".tmp";
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) return false;
  write_all(fd, d, n / 2);
  die_if(2);
  write_all(fd, d + n / 2, n - n / 2);
  die_if(3);
  ::close(fd);
  if (::rename(tmp.c_str(), dest.c_str()) != 0) return false;
  die_if(4);
  return true;
}

struct Dir {
  std::string path;
  Dir() { char t[] = "/tmp/native_leave_saves.XXXXXX"; const char* d = mkdtemp(t); path = d ? d : ""; }
  fs::path base() const { return fs::path(path) / "world.epsav"; }
  void empty() { std::vector<fs::path> v; std::error_code ec; for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) v.push_back(it->path()); for (const fs::path& f : v) { std::error_code e2; fs::remove(f, e2); } }
  ~Dir() { empty(); std::error_code ec; fs::remove(path, ec); }
};
using Bytes = std::vector<uint8_t>;
Bytes raw_of(const Dir& d, int slot, char copy) { Bytes b; ls::read_bounded_bytes(ls::blob_path(d.base(), slot, copy), b, 1 << 20); return b; }
Bytes world(int gold) { Bytes b(64, 0); b[0] = uint8_t(gold & 255); b[1] = uint8_t(gold >> 8); return b; }
int gold_of(const Bytes& b) { return b.size() == 64 ? int(b[0]) | int(b[1]) << 8 : -1; }
// the store as an evening of play leaves it: gold 699 and then 700 in slot 0, settings in slot 1
void fill(Dir& d) {
  d.empty();
  ls::blob_write(d.base(), 0, 1, world(699), nullptr);
  ls::blob_write(d.base(), 0, 2, world(700), nullptr);
  ls::blob_write(d.base(), 1, 1, world(40), nullptr);
}

enum { kMenu = 0, kContinue = 1, kNewBlind = 2, kNewSaved = 3 };
struct Plan {
  int what = kMenu;
  int ticks = 200;
  bool all_loaded = false;        // the control: every slot counts as loaded, so the game is asked and nothing is kept (the rules from before)
  bool fail = false;              // every write fails
  int die_at_tick = -1;           // the program is killed after this many ticks (those of the closing count on)
};
struct End { int asked = 0, gold = 0; std::string log; };
// one evening: the program starts, the player does one thing in the menu, the game runs, the program is closed
End evening(const Dir& d, const Plan& p) {
  End out;
  g_src_override = kMenuCart;
  if (!load_cart()) { std::fprintf(stderr, "cart did not load: %s\n", std::string(ec_diag_ptr(), size_t(ec_diag_len())).c_str()); out.asked = -1; return out; }
  for (int i = 0; i < 64; ++i) S()[i] = 0;
  ls::BlobHost host;
  host.min_gap_ms = 0;
  host.writer = p.fail ? ls::BlobWriter([](const fs::path&, const uint8_t*, size_t) { return false; }) : ls::BlobWriter(staged_writer);
  ls::SaveTarget target;
  target.cart_id = "world";
  target.script_path = (fs::path(d.path) / "world.ember").string();
  host.bind(target, true);
  int ticks = 0;
  auto after = [&] { if (++ticks == p.die_at_tick) { host.wait_idle(8000); raise(SIGKILL); } };
  for (int i = 0; i < p.ticks; ++i) {
    const int b = i == 9 ? (p.what == kContinue ? 1 << 4 : p.what == kNewBlind ? 1 << 5 : p.what == kNewSaved ? 1 << 1 : 0) : 0;
    ec_tick(b);
    host.poll();
    after();
  }
  out.gold = S()[20];
  if (p.all_loaded) { std::vector<uint8_t> t(size_t(blob::kMaxBytes)); int64_t u = 0; for (int s = 0; s < blob::kSlots; ++s) blob::load(t.data(), int64_t(t.size()), s, &u); }
  host.leave([&] { ++out.asked; ec_tick(0); after(); });
  out.log.assign(ec_log_ptr(), size_t(ec_log_len()));
  host.unbind();
  return out;
}
// the same in a program of its own that dies on the way; true when it was killed (false: it reached its end)
bool killed(const Dir& d, const Plan& p, int write_no, int stage) {
  const pid_t pid = fork();
  if (pid == 0) { g_kill_write = write_no; g_kill_stage = stage; g_write_no = 0; const End e = evening(d, p); _exit(e.asked < 0 ? 9 : 0); }
  int st = 0;
  waitpid(pid, &st, 0);
  ok(WIFSIGNALED(st) || WEXITSTATUS(st) == 0, "the program that is to be killed ran");
  return WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL;
}
}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  std::printf("native leave saves test\n");
  Dir d;
  // ---- closed in the menu
  {
    fill(d);
    const Bytes a = raw_of(d, 0, 'a'), b = raw_of(d, 0, 'b');
    Plan p;
    const End e = evening(d, p);
    ok(e.asked > 0, "closed in the menu: the game has loaded its settings, so it is asked");
    ok(raw_of(d, 0, 'a') == a && raw_of(d, 0, 'b') == b, "closed in the menu: both copies of the save it has not loaded are as they were");
    ok(gold_of(ls::blob_read_best(d.base(), 1).data) == 41, "closed in the menu: the settings, which it has loaded, are stored");
    ok(e.log.find("slot 0 holds a save") != std::string::npos, "the log says that slot 0 was kept");
    p.all_loaded = true;
    fill(d);
    evening(d, p);
    ok(gold_of(ls::blob_read_best(d.base(), 0).data) == 0, "control: with the rules from before the save is gone (0 gold), caught by the same look");
  }
  {   // the settings are not there either: nothing was loaded, the game is not asked at all
    d.empty();
    ls::blob_write(d.base(), 0, 1, world(700), nullptr);
    const Bytes a = raw_of(d, 0, 'a');
    Plan p;
    const End e = evening(d, p);
    ok(e.asked == 0 && raw_of(d, 0, 'a') == a && raw_of(d, 0, 'b').empty() && ls::blob_read_best(d.base(), 1).state == 0, "a game that has loaded nothing while a save is stored is not asked");
  }
  {   // nothing is stored: asked (a new world that was never saved)
    d.empty();
    Plan p;
    p.what = kNewBlind;
    const End e = evening(d, p);
    ok(e.asked > 0 && gold_of(ls::blob_read_best(d.base(), 0).data) >= e.gold && e.gold > 1000, "a new game with nothing stored is asked, and stored");
    p.ticks = 30;
    d.empty();
    ok(evening(d, p).asked == 0, "under a second: not asked, as before");
  }
  // ---- CONTINUE
  {
    fill(d);
    Plan p;
    p.what = kContinue;
    const End e = evening(d, p);
    const ls::BlobRead r = ls::blob_read_best(d.base(), 0);
    ok(e.asked >= 2 && r.state == 2 && gold_of(r.data) >= e.gold && e.gold > 700, "after CONTINUE: asked, and what it holds is stored");
    Bytes older;
    uint32_t c = 0;
    const Bytes f = raw_of(d, 0, r.ctr_a > r.ctr_b ? 'b' : 'a');
    ok(r.counter == 2u + uint32_t(e.asked) && ls::blob_decode(f, 0, &c, &older) && c == 2 && gold_of(older) == 700, "after CONTINUE: the game saved in each of its last ticks, and the other copy is still the save from before the closing");
    const ls::BlobRead own = ls::blob_read_best(d.base(), 2);
    ok(own.state == 2 && own.data[0] == 77, "a slot with nothing stored takes its first save at the closing");
    // control: the same saves without the number of the first save of the closing: both copies are of the closing
    fill(d);
    for (uint32_t n = 3; n <= 4; ++n) ls::blob_write(d.base(), 0, n, world(900), nullptr);
    const ls::BlobRead k = ls::blob_read_best(d.base(), 0);
    ok(k.ok_a && k.ok_b && std::min(k.ctr_a, k.ctr_b) == 3, "control: two saves in turn leave no copy from before the closing");
    fill(d);
    for (uint32_t n = 3; n <= 6; ++n) ls::blob_write(d.base(), 0, n, world(900), nullptr, 3);
    const ls::BlobRead q = ls::blob_read_best(d.base(), 0);
    ok(q.counter == 6 && std::min(q.ctr_a, q.ctr_b) == 2, "the same saves with it: the newest is the last of them, the other one is from before");
    ls::blob_write(d.base(), 0, 7, world(901), nullptr);
    const ls::BlobRead n = ls::blob_read_best(d.base(), 0);
    ok(n.counter == 7 && std::min(n.ctr_a, n.ctr_b) == 6, "the next ordinary save goes to the older copy again");
  }
  // ---- a new game over a stored save
  {
    fill(d);
    const Bytes a = raw_of(d, 0, 'a'), b = raw_of(d, 0, 'b');
    Plan p;
    p.what = kNewBlind;
    const End e = evening(d, p);
    ok(raw_of(d, 0, 'a') == a && raw_of(d, 0, 'b') == b && e.log.find("saves once when it begins") != std::string::npos, "a new game that never saved does not take the place of the stored save, and the log says what to do");
    fill(d);
    p.what = kNewSaved;
    const End s = evening(d, p);
    ok(gold_of(ls::blob_read_best(d.base(), 0).data) >= s.gold && s.gold > 1000, "a new game that saved once when it began is stored when it is closed");
  }
  // ---- writes that fail
  {
    fill(d);
    const Bytes a = raw_of(d, 0, 'a'), b = raw_of(d, 0, 'b');
    Plan p;
    p.what = kContinue;
    p.fail = true;
    evening(d, p);
    ok(raw_of(d, 0, 'a') == a && raw_of(d, 0, 'b') == b, "writes that fail change nothing");
  }
  // ---- killed at every moment: at each point of each write, and after each tick from the press on
  {
    int kills = 0, bad = 0, blind_bad = 0, none_kept = 0;
    for (int what : {int(kMenu), int(kContinue), int(kNewSaved)}) {
      for (int control = 0; control < 2; ++control) {
        if (control && what != kMenu) continue;
        auto look = [&] {   // what the next start finds
          const ls::BlobRead r = ls::blob_read_best(d.base(), 0);
          const int g = r.state == 2 ? gold_of(r.data) : -1;
          const bool fine = what == kMenu ? g == 700 && r.counter == 2 : what == kContinue ? g >= 700 && g < 900 : g == 700 || g >= 1000;
          if (!fine) ++(control ? blind_bad : bad);
          // the copy from before the closing is there, too, unless the game itself saved over it while it played
          if (!control && what == kContinue && std::min(r.ctr_a, r.ctr_b) > 2) ++none_kept;
        };
        Plan p;
        p.what = what;
        p.ticks = 70;
        p.all_loaded = control != 0;
        for (int w = 1; w <= 40; ++w) {
          bool any = false;
          for (int stage = 1; stage <= 4; ++stage) { fill(d); if (killed(d, p, w, stage)) { any = true; ++kills; } look(); }
          if (!any) break;   // there is no such write any more: all of them were tried
        }
        for (int t = 9; t <= 80; ++t) { p.die_at_tick = t; fill(d); const bool k = killed(d, p, 0, 0); if (k) ++kills; look(); if (!k) break; }
      }
    }
    std::printf("killed %d times; %d bad looks, %d in the control\n", kills, bad, blind_bad);
    ok(kills > 150, "the program was killed at more than 150 moments");
    ok(bad == 0, "after every one of them a save loads: the stored one or the next one of the same game");
    ok(none_kept == 0, "after every one of them one copy is still from before the closing or is the save before it");
    ok(blind_bad > 0, "control: with the rules from before the same looks find the save gone");
  }
  std::printf("native_leave_saves_test: %s (%d checks, %d failed)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
#else
int main() { std::printf("native_leave_saves_test: skipped (no fork on this platform)\n"); return 0; }
#endif
