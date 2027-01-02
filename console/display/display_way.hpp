// The way the display's picture is drawn on a chip, and how a start learns from the one before it (docs/planning/plan_DISPLAY.md 19.2). No GL here.
//
// There are four ways, each dearer or poorer than the one above it and surer:
//   dispatch   the halo in one compute dispatch; what it does not draw, the passes of `three` do
//   three      three small passes and the window
//   seven      the seven passes every handheld drew with until the end of 2026 (display_seven.inc)
//   flat       no programs of ours at all: the picture without a look, as with --display off
// A driver nobody has tried can hang in a new program, in its compiler or in a picture, and then nothing runs any more that could say so. So a start writes down what it is about to do BEFORE
// it does it, in a small file beside the saved programs (one for each device, driver and text of the programs), and the next start reads what became of it:
//   WHATEVER HANGS OR FAILS COSTS THE PLAYER ONE START, NEVER TWO, AND NEVER A FILE DELETED BY HAND.
//
// What stands in the note (WayNote): the way; `good`, it has drawn a game on this device and driver before; `held`, its picture was held against a surer way's (or cannot be); and how far the
// start came that wrote it:
//   build     the programs of this way are built, and the first time its picture is held against the surer way's
//   compare   the seven passes are built only to hold the three against them: what goes wrong here is not the three's fault
//   ready     it is built; no picture is in hand. Nothing is at risk while this stands (the cart loads; a game without any light is played)
//   draw      a picture is in hand that is the first of its kind in this start (the first at all, the first with a halo)
//   shown     a picture with a halo came to the screen, and the chip was through with it; the next ones count
//   done      kPictures of them were shown, or the program was left in good order after at least one
//   hung, crashed, refused, lost   a fault that was seen: by the watch (console/native/driver_watch.hpp) from a thread of its own, by the handler of a crash, by the driver's own answer, by a
//             lost context
// What the next start makes of it is next():
//   a fault goes one step down. A start that ended without a word in `build` or `draw` does as well: nothing tells the power switch from a machine that stood still altogether, and the
//   safe side is taken; these two stand for some hundredths of a second in a start, so that the player's switch seldom meets them. In `shown` the way has proved itself and the watch would have
//   seen it hang: three such starts in a row go down, one does not.
//   `seven` has no surer way with a look below it: once it has drawn a game here only a fault that was seen, or the third start in a row, takes it away. A refusal and a lost
//   context never do, for they leave the player a picture anyway.
#pragma once
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#if !defined(_WIN32)
#include <pthread.h>
#endif

#include "program_cache.hpp"

namespace ember::display {

enum class Way : int { Flat = 0, Seven = 1, Three = 2, Dispatch = 3 };
inline const char* way_name(Way w) { static const char* n[4] = {"flat", "seven", "three", "dispatch"}; return n[int(w)]; }
inline bool way_from(const std::string& s, Way& w) { for (int i = 0; i < 4; ++i) if (s == way_name(Way(i))) { w = Way(i); return true; } return false; }
inline Way below(Way w) { return Way(std::max(0, int(w) - 1)); }
inline Way surer(Way a, Way b) { return Way(std::min(int(a), int(b))); }

struct WayNote {
  enum At : int { Build, Compare, Ready, Draw, Shown, Done, Hung, Crashed, Refused, Lost };
  static constexpr int kAts = 10;
  static const char* at_name(At a) { static const char* n[kAts] = {"build", "compare", "ready", "draw", "shown", "done", "hung", "crashed", "refused", "lost"}; return n[int(a)]; }
  static constexpr int kInARow = 3;          // starts that ended without a word, before the way is given up
  Way way = Way::Dispatch;
  bool good = false, held = false;
  At at = Ready;
  int n = 0;                                 // starts in a row that ended without a word
  std::string why;                           // in words, for the log: what was measured, or why a surer way is taken than the first

  // What the next start does. The `at` of the result is Ready: nothing is begun yet.
  WayNote next() const {
    WayNote o = *this;
    o.at = Ready;
    const std::string fault = at >= Hung && !why.empty() ? " (" + why + ")" : "";
    auto down = [&](const std::string& because) {
      o.way = below(way);
      o.good = false;
      o.held = true;      // (the three stood their comparison before anything above them was tried)
      o.n = 0;
      o.why = std::string(way_name(way)) + " " + because + fault;
    };
    if (way == Way::Flat) return o;
    switch (at) {
      case Ready: break;
      case Done: o.n = 0; break;
      case Hung: down("hung"); break;
      case Crashed: down("crashed"); break;
      case Refused: case Lost: {
        const char* what = at == Lost ? "lost its context" : "was refused by the driver";
        if (way != Way::Seven) down(what); else o.why = std::string("seven ") + what + fault;
        break;
      }
      case Compare: o.held = true; o.why = "the seven passes, for the comparison, did not come to their end"; break;
      case Build: case Draw:
        if (!(good && way == Way::Seven)) { down("did not come to its end"); break; }
        [[fallthrough]];
      case Shown:
        o.n = n + 1;
        if (o.n >= kInARow) down("did not come to its end three times in a row");
        break;
    }
    return o;
  }

  // The file: one line of kBytes bytes, always. (No memory is asked for: the watch writes it while another thread hangs who knows where.)
  static constexpr size_t kBytes = 220;
  static void line(char to[kBytes + 1], Way way, bool good, bool held, At at, int n, const char* why) {
    const int k = std::snprintf(to, kBytes, "EMDW0001 way=%s good=%d held=%d at=%s n=%d why=%s", way_name(way), good ? 1 : 0, held ? 1 : 0, at_name(at), std::clamp(n, 0, 9), why);
    size_t end = std::min(size_t(std::max(k, 0)), kBytes - 1);
    for (size_t i = 0; i < end; ++i) if ((unsigned char)to[i] < 32 || (unsigned char)to[i] > 126) to[i] = ' ';
    std::memset(to + end, ' ', kBytes - 1 - end);
    to[kBytes - 1] = '\n';
    to[kBytes] = '\0';
  }
  std::string text() const { char b[kBytes + 1]; line(b, way, good, held, at, n, why.c_str()); return b; }
  // False for anything text() does not write.
  static bool parse(const std::string& s, WayNote& o) {
    if (s.size() != kBytes) return false;
    char w[16] = {}, a[16] = {};
    int g = -1, h = -1, k = -1, end = 0;
    if (std::sscanf(s.c_str(), "EMDW0001 way=%15s good=%d held=%d at=%15s n=%d why=%n", w, &g, &h, a, &k, &end) < 5 || end <= 0) return false;
    WayNote r;
    if (!way_from(w, r.way)) return false;
    bool known = false;
    for (int i = 0; i < kAts; ++i) if (std::strcmp(a, at_name(At(i))) == 0) { r.at = At(i); known = true; }
    if (!known) return false;
    r.good = g == 1;
    r.held = h == 1;
    r.n = k;
    r.why = s.substr(s.find(" why=") + 5);
    r.why.erase(r.why.find_last_not_of(" \n") + 1);
    if (r.text() != s) return false;
    o = r;
    return true;
  }
};

// What a picture costs one way: from the first call until the chip is through, and how much of it the thread that draws was at work (what the driver takes of the processor: on a tile chip the
// larger part, and what a game and a battery feel).
struct WayCost { double wall_ms = 0, cpu_ms = 0; };
// The dispatch is taken only when it is clearly cheaper, both numbers together, and keeps nobody waiting for it. Near to equal the passes stay.
inline bool clearly_cheaper(const WayCost& passes, const WayCost& dispatch) {
  const double p = passes.wall_ms + passes.cpu_ms, d = dispatch.wall_ms + dispatch.cpu_ms;
  return passes.wall_ms > 0 && dispatch.wall_ms > 0 && d <= p * 0.8 && dispatch.wall_ms <= passes.wall_ms * 1.25;
}

// The note on the card and where a start stands. Every call may come from the thread that draws or from the watch's. The file is kept by the rules of ProgramCache (never through a link, this
// user's own).
class WayKeeper : private ProgramCache {
 public:
  static constexpr int kPictures = 60;       // shown with a halo, and the way is good
  ~WayKeeper() { let_go(); }

  // `dir`: the folder of the saved programs; `device`: this machine's own number (the card may go to another one); `driver`, `text`: the driver's strings and the programs' texts. Returns
  // what the last start left for this one (fresh(): there was none).
  WayNote open(const std::string& dir, const std::string& device, const std::string& driver, const std::string& text) {
    std::lock_guard<std::mutex> g(mu_);
    let_go();
    set_dir(dir);
    const std::string n = name_of(KeyBuilder().add("display way").add(device).add(driver).add(text).done());
    file_ = dir.empty() ? std::string() : dir + "/dw_" + n.substr(3, 32) + ".txt";
    before_.clear();
    now_ = WayNote();
    shown_ = 0;
    std::string s;
    std::error_code ec;
    fresh_ = file_.empty() || std::filesystem::symlink_status(file_, ec).type() == std::filesystem::file_type::not_found;
    WayNote old;
    if (!fresh_) {
      if (read_file(s) && WayNote::parse(s, old)) { before_ = s; now_ = old.next(); }
      // It cannot be read: what the last start did is not known. The surest way that keeps the looks; with a note of its own again, if one can be written.
      else { now_.way = Way::Seven; now_.held = true; now_.why = "the note cannot be read"; }
    }
    return now_;
  }
  bool fresh() const { return fresh_; }
  const std::string& file() const { return file_; }
  WayNote now() const { std::lock_guard<std::mutex> g(mu_); return now_; }

  // `n`'s way is at risk from here on. True: that is on the card. False: it cannot be written, and nothing may be tried that may hang.
  bool begin(const WayNote& n) {
    std::lock_guard<std::mutex> g(mu_);
    now_ = n;
    now_.at = WayNote::Build;
    return write(true);
  }
  bool comparing() { std::lock_guard<std::mutex> g(mu_); now_.at = WayNote::Compare; return write(true); }
  // The way of this start is settled and built.
  void ready(Way w, const std::string& why) {
    std::lock_guard<std::mutex> g(mu_);
    if (w != now_.way) { now_.way = w; now_.good = false; now_.n = 0; }
    now_.held = true;
    now_.why = why;
    now_.at = WayNote::Ready;
    shown_ = 0;
    first_ = true;
    write(true);
  }
  // The same for a chip and driver that were measured and looked at: nothing is at risk, only the answer is kept.
  void record(Way w, const std::string& why) {
    std::lock_guard<std::mutex> g(mu_);
    now_ = WayNote();
    now_.way = w;
    now_.good = now_.held = true;
    now_.why = why;
    now_.at = WayNote::Done;
    write(false);
    let_go();
  }
  // A picture goes to the driver / has come to the screen and the chip is through with it. lit: with a halo.
  void drawing(bool lit) {
    std::lock_guard<std::mutex> g(mu_);
    if (now_.at == WayNote::Ready && (lit || first_)) { now_.at = WayNote::Draw; write(true); }
  }
  bool in_hand() const { std::lock_guard<std::mutex> g(mu_); return now_.at == WayNote::Draw; }
  void shown(bool lit) {
    std::lock_guard<std::mutex> g(mu_);
    any_ = true;
    first_ = false;
    if (now_.at != WayNote::Draw && now_.at != WayNote::Shown) return;
    if (!lit) { if (now_.at == WayNote::Draw) { now_.at = WayNote::Ready; write(true); } return; }
    if (++shown_ >= kPictures) { finish(); return; }
    if (now_.at == WayNote::Draw) { now_.at = WayNote::Shown; write(true); }
  }
  bool any_shown() const { std::lock_guard<std::mutex> g(mu_); return any_; }
  bool settled() const { std::lock_guard<std::mutex> g(mu_); return now_.at == WayNote::Done; }
  // The program is left in good order: every call came back. Good is what has shown a picture with a halo; a start that never came so far leaves what it knows, or what there was before.
  void close() {
    std::lock_guard<std::mutex> g(mu_);
    if (now_.at == WayNote::Shown) finish();
    else if (now_.at == WayNote::Draw) { now_.at = WayNote::Ready; write(true); }
    else if ((now_.at == WayNote::Build || now_.at == WayNote::Compare) && !file_.empty()) {
      if (!before_.empty()) put(before_.c_str(), true);
      else if (fresh_) { let_go(); std::error_code ec; std::filesystem::remove(file_, ec); }
    }
    let_go();
    now_.at = WayNote::Done;
  }
  // A fault that was seen, one step down. Returns what is next.
  WayNote fault(WayNote::At what, const std::string& why) {
    std::lock_guard<std::mutex> g(mu_);
    now_.at = what;
    now_.why = why;
    write(true);
    now_ = now_.next();
    return now_;
  }

  // ---- from the watch's thread, while the thread that draws is inside a call that does not come back ----
  // True: the fault is on the card (or as near to it as the card lets it), and `next` is the way a start from here takes. False: the call came back meanwhile (`still`).
  bool hung(const char* what, const std::function<bool()>& still, Way& next) {
    std::lock_guard<std::mutex> g(mu_);
    if (!still()) return false;
    char b[WayNote::kBytes + 1];
    if (now_.at == WayNote::Compare) { next = now_.way; WayNote::line(b, now_.way, false, true, WayNote::Ready, 0, "the seven passes, for the comparison, hung"); }
    else { next = below(now_.way); WayNote::line(b, now_.way, false, true, WayNote::Hung, 0, what); }
    put(b, true);
    return true;
  }
  void came_back() { std::lock_guard<std::mutex> g(mu_); write(true); if (now_.at == WayNote::Done) let_go(); }   // it was only slow: the note says again what it said

  // ---- from the handler of a crash (plain system calls, on what was made ready before) ----
  // The thread that draws says when it is inside a step of the display's; a crash of that thread there is held against the way.
  static void inside(bool on) {
#ifdef EMBER_PC_POSIX
    owner().store(on ? uintptr_t(::pthread_self()) : 0);
#else
    (void)on;
#endif
  }
  static void crashed() {
#ifdef EMBER_PC_POSIX
    const int fd = crash_fd().load();
    if (fd < 0 || owner().load() != uintptr_t(::pthread_self())) return;
    const ssize_t r = ::pwrite(fd, crash_text(), WayNote::kBytes, 0);
    (void)r;
    ::fsync(fd);
#endif
  }

  static bool& test_no_sync() { static bool v = false; return v; }   // tests: some ten thousand starts on a disk that takes its time

 private:
  static std::atomic<uintptr_t>& owner() { static std::atomic<uintptr_t> v{0}; return v; }
  static std::atomic<int>& crash_fd() { static std::atomic<int> v{-1}; return v; }
  static char* crash_text() { static char t[WayNote::kBytes + 1]; return t; }
  void finish() { now_.at = WayNote::Done; now_.good = true; now_.n = 0; write(false); let_go(); }
  bool write(bool settled) { char b[WayNote::kBytes + 1]; WayNote::line(b, now_.way, now_.good, now_.held, now_.at, now_.n, now_.why.c_str()); return put(b, settled); }
  bool read_file(std::string& s) const {
    if (!dir_is_ours(false)) return false;
    Reader r(file_, WayNote::kBytes);
    if (!r.open() || r.size != WayNote::kBytes) return false;
    s.resize(WayNote::kBytes);
    return r.read(&s[0], s.size());
  }
  // The line over what stands there, in place: it needs no more room than the card gave the first time. settled: wait until the card has it (not for a good word in a running game: what a flat
  // battery can lose is then the good word and never the warning).
  bool put(const char* line, bool settled) {
    if (file_.empty()) return false;
#ifdef EMBER_PC_POSIX
    if (fd_ < 0 && !take()) return false;
    bool ok = ::pwrite(fd_, line, WayNote::kBytes, 0) == (ssize_t)WayNote::kBytes && (!settled || test_no_sync() || ::fsync(fd_) == 0);
    if (made_) {   // made just now: the name has to be on the card as well, and a file that could not be filled does not stay
      std::string s;
      ok = ok && settle_dir() && read_file(s) && s == line;
      if (!ok) { let_go(); std::error_code ec; std::filesystem::remove(file_, ec); return false; }
      made_ = false;
    }
    if (ok) {   // what a crash inside the next step would say
      crash_fd().store(-1);
      if (now_.at == WayNote::Compare) WayNote::line(crash_text(), now_.way, false, true, WayNote::Ready, 0, "the seven passes, for the comparison, crashed");
      else WayNote::line(crash_text(), now_.way, false, true, WayNote::Crashed, 0, "");
      crash_fd().store(fd_);
    }
    return ok;
#else
    (void)settled;
    std::error_code ec;
    std::filesystem::create_directories(dir(), ec);
    FILE* f = std::fopen(file_.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fwrite(line, 1, WayNote::kBytes, f) == WayNote::kBytes;
    ok = std::fclose(f) == 0 && ok;
    return ok;
#endif
  }
#ifdef EMBER_PC_POSIX
  bool take() {   // the file opened for writing, made when it is not there; a link or a second name in its place is taken away (the name, not what it leads to)
    std::error_code ec;
    std::filesystem::create_directories(dir(), ec);
    if (!dir_is_ours(true)) return false;
    fd_ = ::open(file_.c_str(), O_WRONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd_ >= 0) {
      struct stat st;
      const bool plain = ::fstat(fd_, &st) == 0 && S_ISREG(st.st_mode) && st.st_nlink == 1 && (modeless(file_.c_str()) || st.st_uid == ::geteuid());
      if (plain && (st.st_size <= (off_t)WayNote::kBytes || ::ftruncate(fd_, (off_t)WayNote::kBytes) == 0)) return true;
      ::close(fd_);
      fd_ = -1;
      if (plain) return false;
      ::unlink(file_.c_str());
    } else if (errno == ELOOP) ::unlink(file_.c_str());
    fd_ = ::open(file_.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    made_ = fd_ >= 0;
    return made_;
  }
  bool settle_dir() const {   // a file system that cannot be asked that (EINVAL) is taken as it is
    const int fd = ::open(dir().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool ok = test_no_sync() || ::fsync(fd) == 0 || errno == EINVAL;
    ::close(fd);
    return ok;
  }
  void let_go() { if (fd_ >= 0) { int mine = fd_; crash_fd().compare_exchange_strong(mine, -1); ::close(fd_); } fd_ = -1; made_ = false; }
  int fd_ = -1;
  bool made_ = false;
#else
  void let_go() {}
#endif
  mutable std::mutex mu_;
  std::string file_, before_;   // before_: what the note said when this start came
  WayNote now_;
  bool fresh_ = true;
  bool any_ = false, first_ = true;   // a picture was shown in this run; the next one is the first since ready()
  int shown_ = 0;
};

}  // namespace ember::display
