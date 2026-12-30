// vox_region_kill_test: a program that is killed (SIGKILL) at 200 moments of a run of saves of an endless block world loses at most the save it was making.
// A child process builds a world step by step (step n: block n of two columns, in two pieces of one region, so a region that is half of one save and half of another is
// seen), writes each step as a save of its region through the native store and says "ack n" once the store has it. The parent kills the child at a random time, or the child
// kills itself at a point INSIDE the store's write (before the temporary file exists, half written, whole but not renamed, just renamed), and then checks, from the files alone
// and from a fresh start of the core: the region holds step n for an n between the last step acknowledged and the next one, with exactly the blocks of step n (never a mixture,
// never a damaged file). The next child goes on from what it finds, so the 200 kills run in one chain. Control: a store that writes its single copy in place (no temporary
// file, no second copy) must be caught by the same check. POSIX only (fork, SIGKILL).
// The save is one moment: the player also keeps a satchel (100 blocks, one less for each block built), saved as a blob (blob_save, slot 3) after every step. The blob goes to the
// host only when the regions of that step are safe (console_vox_region.cpp moment_*), so after any kill the files hold regions at least as new as the blob (no block is eaten:
// the blocks of the world are never fewer than the satchel says were built) and the blob is at most one save behind what was acknowledged. Control: the blob goes first and the
// regions are written after it (the gate off): a kill between them is caught.
// Prints "vox_region_kill_test: PASS" on success.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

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

constexpr int kAx = 5, kAz = 5, kBx = 100, kBz = 100, kMaxStep = 40;

// ---- the child
int g_kill_at = 0, g_kill_stage = 0, g_write_no = 0;   // die in the store's `g_kill_at`th write, at stage 1..4
bool g_naive = false;
bool g_dig = false;     // the player digs: both columns are built whole first (a save of its own), then a block of each is taken away with a step and the satchel gains one
bool g_later = false;   // the control of the moment: the blob goes first, the regions are written after it
void die_if(int stage) {
  if (g_kill_at > 0 && g_write_no == g_kill_at && g_kill_stage == stage) { std::fflush(stdout); raise(SIGKILL); }
}
bool write_all(int fd, const uint8_t* d, size_t n) {
  while (n > 0) { const ssize_t k = ::write(fd, d, n); if (k < 0) { if (errno == EINTR) continue; return false; } d += k; n -= size_t(k); }
  return true;
}
// the store's write with the kill points; `naive`: the control (one file, in place)
bool staged_writer(const fs::path& dest, const uint8_t* d, size_t n) {
  ++g_write_no;
  if (g_naive) {
    const fs::path a = ls::region_path(dest.parent_path() / "world.epsav", kSeed, 0, 0, 'a');
    die_if(1);
    const int fd = ::open(a.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return false;
    write_all(fd, d, n / 2);
    die_if(2);
    write_all(fd, d + n / 2, n - n / 2);
    ::fsync(fd);
    die_if(3);
    ::close(fd);
    die_if(4);
    return true;
  }
  die_if(1);
  const std::string tmp = dest.string() + ".tmp";
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) return false;
  write_all(fd, d, n / 2);
  die_if(2);
  write_all(fd, d + n / 2, n - n / 2);
  ::fsync(fd);
  die_if(3);
  ::close(fd);
  if (::rename(tmp.c_str(), dest.c_str()) != 0) return false;
  die_if(4);
  return true;
}
int column_height(int x, int z) { int h = 0; for (int y = 20; y < 20 + kMaxStep + 2; ++y) if (vox::get(x, y, z) == 7) h = y - 19; return h; }

int child(const std::string& dir, int out_fd) {
  FILE* o = fdopen(out_fd, "w");
  setvbuf(o, nullptr, _IOLBF, 0);
  if (!std::freopen("/dev/null", "w", stdout)) return 7;   // (the cart's own prints stay out of the pipe)
  if (!load_cart()) return 5;
  for (int i = 0; i < 64; ++i) S()[i] = 0;
  ls::BlobHost host;
  host.min_gap_ms = 0;
  host.regions.writer = staged_writer;
  ls::SaveTarget target;
  target.cart_id = "world";
  target.script_path = (fs::path(dir) / "world.ember").string();
  host.bind(target);
  if (g_later) vox::reg_test_knob(11, 1);
  cam(kAx, kAz);
  S()[11] = 0;
  auto tick = [&] { ec_tick(0); host.poll(); host.regions.wait_idle(8000); host.regions.drain_done(); host.wait_idle(8000); host.drain_done(); };
  auto settle = [&](int bx, int bz) { cam(bx, bz); for (int t = 0; t < 4000; ++t) { tick(); if (ec_vox_info(9) >= 100) return true; } return false; };
  if (!settle(kAx, kAz)) return 6;
  const int ha = column_height(kAx, kAz);
  if (!settle(kBx, kBz)) return 6;
  const int hb = column_height(kBx, kBz);
  int seq = 0;
  int first = std::min(ha, hb) + 1;
  if (g_dig) {
    // the satchel says whether the columns were built whole: a blob of the world means they were (the first step is a save of its own: the columns, then a satchel of 0)
    if (S()[33] != 2) {
      std::fprintf(o, "start 0 0\n");
      for (int k = 0; k < 2; ++k) {
        const int bx = k ? kBx : kAx, bz = k ? kBz : kAz;
        S()[12] = 1; S()[4] = bx; S()[5] = 20; S()[6] = bz; S()[7] = bx; S()[8] = 19 + kMaxStep; S()[9] = bz; S()[10] = 7; S()[11] = ++seq;
        cam(bx, bz);
        tick(); tick();
      }
      S()[12] = 11; S()[4] = 0; S()[11] = ++seq;
      tick();
      for (int t = 0; t < 3000 && S()[33] != 2; ++t) tick();
      if (g_later) host.regions.flush();
      std::fprintf(o, "ack 0\n");
    }
    if (!settle(kAx, kAz)) return 6;
    const int ra = column_height(kAx, kAz);
    if (!settle(kBx, kBz)) return 6;
    const int rb = column_height(kBx, kBz);
    std::fprintf(o, "start %d %d\n", kMaxStep - ra, kMaxStep - rb);
    first = kMaxStep - std::max(ra, rb) + 1;
  } else {
    std::fprintf(o, "start %d %d\n", ha, hb);
  }
  for (int n = first; n <= kMaxStep; ++n) {
    std::fprintf(o, "begin %d\n", n);
    for (int k = 0; k < 2; ++k) {
      const int bx = k ? kBx : kAx, bz = k ? kBz : kAz;
      S()[12] = 2; S()[4] = bx; S()[5] = g_dig ? 19 + (kMaxStep - n + 1) : 19 + n; S()[6] = bz; S()[7] = g_dig ? 0 : 7; S()[11] = ++seq;
      cam(bx, bz);
      tick(); tick();
    }
    std::fprintf(o, "flush %d\n", n);
    S()[12] = 11; S()[4] = g_dig ? n : 100 - 2 * n; S()[11] = ++seq;   // the satchel after this step: blob_save (the cart does it)
    tick();
    for (int t = 0; t < 3000 && S()[33] != 2; ++t) tick();   // the blob is stored (and so, in the real store, are the regions of this step)
    if (g_later) { host.regions.flush(); }                     // (the control: the regions go after the blob)
    if (S()[33] == 2 && !ec_reg_busy()) std::fprintf(o, "ack %d\n", n);
  }
  host.regions.flush();
  std::fprintf(o, "done\n");
  host.unbind();
  return 0;
}

// ---- the parent's check: the region as the files hold it
struct Seen { bool ok = false; int n = -1; int state = 0; int na = 0, nb = 0, m = 0; bool blob_ok = true; };
Seen look(const fs::path& base, int max_expected, bool dig = false) {
  Seen s;
  const ls::RegionRead r = ls::region_read_best(base, kSeed, 0, 0);
  s.state = r.state;
  if (r.state == 0) { s.ok = true; s.n = 0; const ls::BlobRead b0 = ls::blob_read_best(base, 3); s.blob_ok = b0.state == 0; return s; }   // nothing was stored yet (and no satchel without it)
  if (r.state != 2) return s;
  std::vector<std::pair<int, vox::Edits>> pcs;
  if (!vox::reg_parse_for_test(r.data.data(), r.data.size(), kSeed, 0, 0, &pcs)) return s;
  // the pieces of the two columns: A is piece (0, 0) = index 0, B is piece (6, 6) = index 198
  int na = 0, nb = 0;
  bool exact = true;
  for (const auto& p : pcs) {
    const bool a = p.first == 0, b = p.first == 198;
    if (!a && !b) { exact = false; continue; }
    const int col = a ? (kAx * 16 + kAz) : ((kBx & 15) * 16 + (kBz & 15));
    int cnt = 0, at = 0;
    bool air = false;
    for (const auto& e : p.second) {
      if (e.first != uint16_t((col << 6) | (20 + at))) exact = false;
      if (dig && e.second == 0) air = true;   // a dug cell stays in the file as air: the blocks that are left come first, the air above them
      else if (e.second != 7 || air) exact = false;
      else ++cnt;
      ++at;
    }
    (a ? na : nb) = cnt;
  }
  // a save may come between the two columns of a step (the first change after a pause is saved at once): A one block ahead of B is a whole save of a step half done
  s.n = nb;
  s.na = na;
  s.nb = nb;
  s.ok = exact && (na == nb || na == nb + 1) && na <= max_expected;
  if (dig) {
    // the columns hold what is left of 40 blocks: A is dug first, so B has the same or one more; before the first blob the columns are being built (any height)
    const ls::BlobRead bd = ls::blob_read_best(base, 3);
    s.n = bd.state == 2 ? kMaxStep - nb : 0;
    s.ok = exact && nb <= kMaxStep && na <= kMaxStep && (bd.state != 2 || nb == na || nb == na + 1);
    if (bd.state == 4) s.blob_ok = false;
    else if (bd.state == 2) {
      if (bd.data.size() < 4) s.blob_ok = false;
      else {
        s.m = int(bd.data[0]) | int(bd.data[1]) << 8 | int(bd.data[2]) << 16;
        if (s.m > kMaxStep - nb || s.m > kMaxStep - na) s.blob_ok = false;   // a satchel that holds more than was dug from the world: a block that is in two places
      }
    }
    return s;
  }
  // the satchel: the blob of slot 3 holds 100 minus twice the step; what it says was built must be in the world (no block eaten)
  const ls::BlobRead b = ls::blob_read_best(base, 3);
  if (b.state == 4) s.blob_ok = false;
  else if (b.state == 2) {
    if (b.data.size() < 4) s.blob_ok = false;
    else {
      const int sat = int(b.data[0]) | int(b.data[1]) << 8 | int(b.data[2]) << 16;
      s.m = (100 - sat) / 2;
      if (sat > 100 || (100 - sat) % 2 != 0 || s.m > na || s.m > nb) s.blob_ok = false;   // a satchel that says more was built than the regions hold
    }
  }
  return s;
}

// the game is being closed (the host's leave(): the cart saves once more while leaving() is 1): a change made in those ticks must not hold the blob back, or the last save never reaches the file.
// Control: the gate held while leaving (knob 12): the host sees no pending blob, is idle after its second tick and leaves without the bytes.
bool leaving_ok(bool hold) {
  char t[] = "/tmp/vox_region_leave.XXXXXX";
  const char* d0 = mkdtemp(t);
  if (!d0) return false;
  const std::string dir = d0;
  bool good = false;
  {
    vox::reg_test_knob(0, 0);
    vox::reg_test_knob(12, hold ? 1 : 0);
    std::mutex gate_m;
    std::condition_variable gate_cv;
    bool block_wr = false;
    ls::BlobHost host;
    host.min_gap_ms = 0;
    host.regions.writer = [&](const fs::path& dest, const uint8_t* d, size_t n) {
      {
        std::unique_lock<std::mutex> lk(gate_m);
        gate_cv.wait(lk, [&] { return !block_wr; });
      }
      return staged_writer(dest, d, n);
    };
    ls::SaveTarget target;
    target.cart_id = "world";
    target.script_path = (fs::path(dir) / "world.ember").string();
    g_src_override.clear();
    if (load_cart()) {
      for (int i = 0; i < 64; ++i) S()[i] = 0;
      host.bind(target);
      auto tick = [&] { ec_tick(0); host.poll(); host.regions.wait_idle(8000); host.regions.drain_done(); host.wait_idle(8000); host.drain_done(); };
      cam(100, 100);
      for (int i = 0; i < 4000; ++i) { tick(); if (ec_vox_info(9) >= 100) break; }
      cmd(11, 5); tick();                          // the cart has saved a blob: the host will wait for blobs when it leaves
      for (int i = 0; i < 20; ++i) tick();
      cmd(2, 100, 40, 100, 7); tick();             // a change that is not flushed yet
      int n = 0;
      host.leave([&] {
        if (n++ == 0) {
          if (hold) { std::lock_guard<std::mutex> lk(gate_m); block_wr = true; }   // keep the region write in flight so the control cannot race ahead and release the blob
          cmd(12, 77, 101, 40, 100);
        }
        ec_tick(0);
      });   // the cart's last save, with another change, in the first tick of leaving
      const ls::BlobRead b = ls::blob_read_best(fs::path(dir) / "world.epsav", 3);
      good = b.state == 2 && b.data.size() >= 1 && b.data[0] == 77;
      {
        std::lock_guard<std::mutex> lk(gate_m);
        block_wr = false;
      }
      gate_cv.notify_all();
      host.unbind();
    }
    {
      std::lock_guard<std::mutex> lk(gate_m);
      block_wr = false;
    }
    gate_cv.notify_all();
    vox::reg_test_knob(12, 0);
  }
  for (const char* n : {"world.epsav.b3a", "world.epsav.b3b"}) { std::error_code ec; fs::remove(fs::path(dir) / n, ec); }
  std::vector<fs::path> v;
  { std::error_code ec; for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) v.push_back(it->path()); }
  for (const fs::path& f : v) { std::error_code ec; fs::remove(f, ec); }
  { std::error_code ec; fs::remove(dir, ec); }
  return good;
}
}  // namespace

int main(int, char**) {
  std::srand(1234567);
  char t[] = "/tmp/vox_region_kill.XXXXXX";
  const char* dir0 = mkdtemp(t);
  if (!dir0) { std::fprintf(stderr, "no temp dir\n"); return 2; }
  const std::string root = dir0;
  int total_bad = 0, total_mid = 0, by_hook = 0, by_time = 0, naive_bad = 0;
  bool started_ok = true;
  std::vector<std::string> made;
  int later_bad = 0, dig_bad = 0, dig_mid = 0, dig_done = 0, dig_later_bad = 0;
  for (int pass = 0; pass < 5; ++pass) {   // pass 0 the store as it is (a player who builds), 1 the control (the single copy written in place), 2 the control of the moment (the regions after the blob), 3 a player who digs, 4 the control of the moment for digging
    const bool naive = pass == 1, later = pass == 2 || pass == 4, dig = pass >= 3;
    const int kills = pass == 0 || pass == 3 ? 200 : 60;
    const std::string dir = root + "/p" + std::to_string(pass);
    ::mkdir(dir.c_str(), 0755);
    int last_ack = 0, prev_n = 0, bad = 0, harness_bad = 0, started_runs = 0, mid = 0, hook_kills = 0, time_kills = 0, reached_max = 0;
    for (int it = 0; it < kills * 3 && hook_kills + time_kills < kills; ++it) {
      // a kill point inside a write (half the runs), or a random time
      const bool hook = it % 2 == 1;
      int pfd[2];
      if (pipe(pfd) != 0) return 2;
      const int kill_at = hook ? 1 + std::rand() % 6 : 0, stage = 1 + std::rand() % 4;
      const pid_t pid = fork();
      if (pid == 0) {
        close(pfd[0]);
        g_kill_at = kill_at; g_kill_stage = stage; g_naive = naive; g_later = later; g_dig = dig;
        _exit(child(dir, pfd[1]));
      }
      close(pfd[1]);
      std::string text;
      const long usec = hook ? 8000000 : 20000 + std::rand() % 400000;   // (a hook kill comes from inside; the long timer is only a net)
      long waited = 0;
      bool killed_by_us = false;
      for (;;) {
        pollfd p{pfd[0], POLLIN, 0};
        const int r = ::poll(&p, 1, 2);
        if (r > 0) {
          char buf[512];
          const ssize_t k = ::read(pfd[0], buf, sizeof buf);
          if (k <= 0) break;   // the child is gone
          text.append(buf, size_t(k));
        }
        waited += 2000;
        if (!killed_by_us && waited >= usec) { kill(pid, SIGKILL); killed_by_us = true; }
      }
      int st = 0;
      waitpid(pid, &st, 0);
      close(pfd[0]);
      // what the child said
      int started = 0, acked = last_ack, begun = 0;
      bool saw_start = false, in_flush = false, done = false;
      size_t at = 0;
      while (at < text.size()) {
        size_t e = text.find('\n', at);
        if (e == std::string::npos) break;   // a line cut by the kill
        const std::string line = text.substr(at, e - at);
        at = e + 1;
        int a = 0, b = 0;
        if (std::sscanf(line.c_str(), "start %d %d", &a, &b) == 2) { saw_start = true; started = a; if (std::abs(a - b) > 1 || std::min(a, b) < std::max(last_ack, prev_n)) { ++bad; if (!naive) std::fprintf(stderr, "start %d %d but the store held %d\n", a, b, std::max(last_ack, prev_n)); } }
        else if (std::sscanf(line.c_str(), "begin %d", &a) == 1) { begun = a; in_flush = false; }
        else if (std::sscanf(line.c_str(), "flush %d", &a) == 1) in_flush = true;
        else if (std::sscanf(line.c_str(), "ack %d", &a) == 1) { acked = std::max(acked, a); in_flush = false; }
        else if (line == "done") done = true;
      }
      (void)started;
      const bool by_signal = WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL;
      if (!by_signal && !done) ++harness_bad;   // the child failed in some other way (it did not start, or stopped): that is the test's fault, never a catch
      if (saw_start) ++started_runs;
      if (done) ++reached_max;
      if (by_signal && (in_flush || (hook && kill_at > 0))) ++mid;
      if (by_signal) (hook ? hook_kills : time_kills)++;
      // the oracle: the store holds step n with acked <= n <= begun (the step being saved may or may not have got in), the exact blocks of step n
      const Seen s = look(fs::path(dir) / "world.epsav", kMaxStep, dig);
      // the store never goes back below what was acknowledged or what an earlier look found (a save that landed is durable), and never beyond the step begun
      const int floor_n = std::max(acked, prev_n), hi = std::max(begun, floor_n);
      const bool fine = s.ok && s.n >= floor_n && s.n <= hi && s.blob_ok && s.m >= acked && s.m <= hi;
      if (!fine) ++bad;
      if (!fine && !naive) std::fprintf(stderr, "kill %d (%s, write %d stage %d): store n=%d state=%d ok=%d, acked %d begun %d earlier %d\n", it, hook ? "hook" : "time", kill_at, stage, s.n, s.state, s.ok, acked, begun, prev_n);
      if (fine) prev_n = s.n;
      last_ack = std::max(last_ack, acked);
      if (done || last_ack >= kMaxStep - 2) {   // the world is complete: start a fresh one (a new chain)
        for (const fs::path& f : [&] { std::vector<fs::path> v; std::error_code ec; for (fs::directory_iterator d(dir, ec), end; !ec && d != end; d.increment(ec)) v.push_back(d->path()); return v; }()) { std::error_code ec; fs::remove(f, ec); }
        last_ack = 0;
        prev_n = 0;
      }
    }
    std::printf("KILLS %s: %d kills wanted, %d done (%d by a point inside the store's write, %d by the clock), %d of them while a save was being made, %d runs reached the end, %d checks failed, %d children began their work, %d children failed to run\n",
                naive ? "control (one copy written in place)" : pass == 2 ? "control (the regions written after the blob)" : pass == 4 ? "digging control (the regions written after the blob)" : dig ? "store, digging" : "store", kills, hook_kills + time_kills, hook_kills, time_kills, mid, reached_max, bad, started_runs, harness_bad);
    std::fflush(stdout);   // (a child forked later must not print this again)
    started_ok = started_ok && started_runs >= kills / 3 && harness_bad == 0;
    if (pass == 0) { total_bad = bad; total_mid = mid; by_hook = hook_kills; by_time = time_kills; made.push_back("real"); }
    else if (pass == 1) naive_bad = bad;
    else if (pass == 2) later_bad = bad;
    else if (pass == 3) { dig_bad = bad; dig_mid = mid; dig_done = hook_kills + time_kills; }
    else dig_later_bad = bad;
  }
  (void)by_hook; (void)by_time;
  ok(leaving_ok(false), "the game is closed while the cart saves once more with another change: the blob is not held for the regions, and the file holds the last save");
  ok(!leaving_ok(true), "control: a blob held for the regions while the game is being closed never reaches the file (caught by the same check)");
  ok(total_bad == 0, "200 kills at random moments of a run of saves: the region always holds the last acknowledged step or the one being saved, with exactly its blocks, and the satchel (a blob) never says more was built than the regions hold, and is at most one save behind");
  ok(by_hook + by_time >= 200 && total_mid >= 60, "at least 60 of the 200 kills came while a save was being made (inside or around the store's write)");
  ok(started_ok, "every child program started and did its work (at least a third of the runs of each pass printed their first line, and none stopped in another way): a catch can never be a program that failed to run");
  ok(naive_bad > 0 && started_ok, "control: a store with one copy written in place is caught by the same check");
  ok(dig_bad == 0 && dig_done >= 200 && dig_mid >= 60, "200 kills while the player digs (a block of each column taken away and the satchel one more, each step a save): the satchel never holds more than was dug from the world (no block in two places), and it is at most one save behind what was acknowledged");
  ok(dig_later_bad > 0 && started_ok, "control: digging with the blob written before the regions is caught by the same check (a satchel with a block that is still in the world)");
  ok(later_bad > 0 && started_ok, "control: a blob that goes before the regions (the regions written after it) is caught by the same check: the satchel says more was built than the world holds");
  // clean up the folders by name (no wildcard, no recursion)
  for (const char* sub : {"/p0", "/p1", "/p2", "/p3", "/p4"}) {
    const std::string d = root + sub;
    std::error_code ec;
    std::vector<fs::path> v;
    for (fs::directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec)) v.push_back(it->path());
    for (const fs::path& f : v) { std::error_code e2; fs::remove(f, e2); }
    fs::remove(d, ec);
  }
  { std::error_code ec; fs::remove(root, ec); }
  if (g_fails) { std::fprintf(stderr, "vox_region_kill_test: FAIL (%d of %d checks)\n", g_fails, g_checks); return 1; }
  std::printf("vox_region_kill_test: PASS (%d checks, 0 failed)\n", g_checks);
  return 0;
}
#else
int main() { std::printf("vox_region_kill_test: skipped (no fork on this platform)\n"); return 0; }
#endif
