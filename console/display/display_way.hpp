// The way the display's picture is drawn on a chip, and how a start learns from the ones before it (docs/planning/plan_DISPLAY.md 19.2). No GL here.
//
// There are four ways, each dearer or poorer than the one above it and surer:
//   dispatch   the halo in one compute dispatch; what it does not draw, the passes of `three` do
//   three      three small passes and the window
//   seven      the seven passes every handheld drew with until the end of 2026 (display_seven.inc)
//   flat       no programs of ours at all: the picture without a look, as with --display off
// A driver nobody has tried can hang in a new program, in its compiler or in a picture, and then nothing runs any more that could say so. So a start writes down what it is about to do BEFORE
// it does it, in a small file beside the saved programs (one for each device, driver and text of the programs), and the next start reads what became of it:
//   WHATEVER HANGS OR FAILS THE FIRST TIME COSTS THE PLAYER ONE START, AND NEVER A FILE DELETED BY HAND; AND A DRIVER THAT IS WELL LOSES NOTHING FOR GOOD.
//
// What stands in the note (WayNote): the way; `risk`, the way whose programs are in hand just now (the dispatch stands on the three passes); `good`, the ways that have drawn a game here (the seven
// have: every handheld drew with them); `held`, those whose picture was held against a surer one's; and how far the start came that wrote it:
//   build     the programs are built, and the first time the picture is held against the surer way's
//   compare   the seven passes are built only to hold the three against them: what goes wrong here is not the three's fault
//   ready     it is built; no picture is in hand (the cart loads; a game without any light is played)
//   draw      a picture is in hand that is the first of its kind in this start (the first at all; for a way that is new here the first with a halo, too)
//   shown     a picture with a halo came to the screen, and the chip was through with it
//   done      kPictures of them were shown, or kSettleMs went by since the first, or the program was left in good order after it
//   hung, crashed, refused, lost   a fault that was seen: by the watch (console/native/driver_watch.hpp) from a thread of its own, by the handler of a crash, by the driver's own answer, by the
//             second lost context of one start
// and `slow`: a step stands longer than any should. Who switches the handheld off now has switched off a picture that stood still, not a game.
// What the next start makes of it is next():
//   A FAILURE is a fault that was seen, a start that ended in `build` or `draw` without a word, and one that ended while a step stood still. A way that is new here goes one way down with the first. A
//   way that was good goes down with the second in a row, no good start between them (`fails`); a newcomer's failure is not counted against it.
//   A start that ended in `shown` without a word is the player's power switch. It says nothing against a way that was good; three in a row take away one that never was, for a machine that stands
//   still altogether looks the same.
//   The seven go down like the others, but not for a refusal or a lost context, which leave the player a picture anyway.
//   UP AGAIN: a way that was lost is tried once more after kStartsUp good starts on the lower one, kTriesUp times at most, and after an update of the program, which begins the count anew. What was
//   measured (the dispatch is not cheaper, a picture is not the same) is no loss: `top` says how high it goes.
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

#include "program_cache.hpp"
#ifdef EMBER_PC_POSIX
#include <pthread.h>
#include <sys/file.h>
#endif

namespace ember::display {

enum class Way : int { Flat = 0, Seven = 1, Three = 2, Dispatch = 3 };
inline const char* way_name(Way w) { static const char* n[4] = {"flat", "seven", "three", "dispatch"}; return n[int(w)]; }
inline bool way_from(const std::string& s, Way& w) { for (int i = 0; i < 4; ++i) if (s == way_name(Way(i))) { w = Way(i); return true; } return false; }
inline Way below(Way w) { return Way(std::max(0, int(w) - 1)); }
inline Way surer(Way a, Way b) { return Way(std::min(int(a), int(b))); }
inline unsigned bit(Way w) { return 1u << int(w); }

struct WayNote {
  enum At : int { Build, Compare, Ready, Draw, Shown, Done, Hung, Crashed, Refused, Lost };
  static constexpr int kAts = 10;
  static const char* at_name(At a) { static const char* n[kAts] = {"build", "compare", "ready", "draw", "shown", "done", "hung", "crashed", "refused", "lost"}; return n[int(a)]; }
  static constexpr int kFails = 2;           // failures in a row, before a way that was good is given up
  static constexpr int kInARow = 3;          // starts that ended in their first pictures, before a way that never was good is given up
  static constexpr int kStartsUp = 20, kTriesUp = 3;
  Way way = Way::Dispatch, risk = Way::Dispatch, top = Way::Dispatch;
  unsigned good = bit(Way::Seven), held = 0;
  At at = Ready;
  bool slow = false;
  int fails = 0, n = 0;                      // failures in a row; starts in a row that ended in their first pictures
  int starts = 0, up = 0;                    // good starts on this way, and how often a higher one was tried again
  uint32_t build = 0;                        // the program that wrote it (0: it has no number)
  std::string why;                           // in words, for the log: what was measured, or why a surer way is taken than the first

  // Who pays for a failure of `risk`. No memory is asked for: the watch asks while another thread hangs. True: one way down, to `way`.
  static bool failure(Way risk, unsigned good, int& fails, Way& way) {
    const bool was_good = (good & bit(risk)) != 0;
    if (was_good) ++fails;
    if (was_good && fails < kFails) return false;
    way = below(risk);
    return true;
  }

  // What the next start does, when the program `now` is running. The `at` of the result is Ready: nothing is begun yet.
  WayNote next(uint32_t now = 0) const {
    WayNote o = *this;
    o.at = Ready;
    o.slow = false;
    o.risk = way;
    o.build = now;
    if (way == Way::Flat && at == Done) { o.starts = std::min(starts + 1, 999); o.fails = o.n = 0; }
    const std::string because = at >= Hung && !why.empty() ? " (" + why + ")" : "";
    auto down = [&](const std::string& words) {
      o.way = below(risk);
      for (int w = int(risk); w <= int(Way::Dispatch); ++w) { o.good &= ~bit(Way(w)); o.held &= ~bit(Way(w)); }
      o.n = o.starts = 0;
      o.why = std::string(way_name(risk)) + " " + words + because;
    };
    auto failed = [&](const std::string& words) {
      Way w = way;
      if (failure(risk, good, o.fails, w)) { down(words); return; }
      o.why = std::string("once more, after ") + way_name(risk) + " " + words + " once";
    };
    if (way != Way::Flat) switch (at) {
      case Done: o.fails = o.n = 0; o.starts = std::min(starts + 1, 999); break;
      case Hung: failed("hung"); break;
      case Crashed: failed("crashed"); break;
      case Refused: case Lost: {
        const char* words = at == Lost ? "lost its context twice in one start" : "was refused by the driver";
        if (risk == Way::Seven) o.why = std::string("seven ") + words + because;
        else if (at == Lost) down(words);
        else failed(words);
        break;
      }
      case Compare:
        o.way = Way::Three;
        o.held |= bit(Way::Three);
        o.why = "the seven passes, for the comparison, did not come to their end";
        break;
      case Build: case Draw: failed(slow ? "stood still" : "did not come to its end"); break;
      case Ready: case Shown:
        if (slow) { failed("stood still"); break; }
        if (at == Ready || (good & bit(risk))) break;
        o.n = n + 1;
        if (o.n >= kInARow) down("ended in its first pictures three times in a row");
        break;
    }
    if (o.way < top && o.fails == 0 && o.n == 0 && o.way == way) {
      const bool update = now != 0 && build != 0 && now != build;
      if (update || (o.starts >= kStartsUp && o.up < kTriesUp)) {
        o.up = update ? 0 : o.up + 1;
        o.why = std::string(way_name(Way(int(way) + 1))) + " tried again after " + (update ? "an update" : std::to_string(o.starts) + " good starts") + (why.empty() ? "" : "; before: " + why);
        o.way = Way(int(way) + 1);
        o.held &= ~bit(o.way);
        o.starts = 0;
      }
    }
    o.risk = o.way;
    return o;
  }

  // The file: one line of kBytes bytes, always. (No memory is asked for, see failure().)
  static constexpr size_t kBytes = 260;
  void line(char to[kBytes + 1], At as, bool stands, const char* words) const {
    const int k = std::snprintf(to, kBytes, "EMDW0002 way=%s risk=%s at=%s slow=%d good=%u held=%u top=%s fails=%d n=%d starts=%d up=%d build=%08x why=%s", way_name(way), way_name(risk), at_name(as), stands ? 1 : 0, good & 15u,
                                held & 15u, way_name(top), std::clamp(fails, 0, 99), std::clamp(n, 0, 99), std::clamp(starts, 0, 999), std::clamp(up, 0, 99), (unsigned)build, words);
    const size_t end = std::min(size_t(std::max(k, 0)), kBytes - 1);
    for (size_t i = 0; i < end; ++i) if ((unsigned char)to[i] < 32 || (unsigned char)to[i] > 126) to[i] = ' ';
    std::memset(to + end, ' ', kBytes - 1 - end);
    to[kBytes - 1] = '\n';
    to[kBytes] = '\0';
  }
  std::string text() const { char b[kBytes + 1]; line(b, at, slow, why.c_str()); return b; }
  // False for anything text() does not write.
  static bool parse(const std::string& s, WayNote& o) {
    if (s.size() != kBytes) return false;
    char w[16] = {}, r[16] = {}, a[16] = {}, t[16] = {};
    int sl = 0;
    unsigned b = 0;
    WayNote k;
    if (std::sscanf(s.c_str(), "EMDW0002 way=%15s risk=%15s at=%15s slow=%d good=%u held=%u top=%15s fails=%d n=%d starts=%d up=%d build=%8x", w, r, a, &sl, &k.good, &k.held, t, &k.fails, &k.n, &k.starts, &k.up, &b) != 12) return false;
    bool known = way_from(w, k.way) && way_from(r, k.risk) && way_from(t, k.top);
    if (!known) return false;
    known = false;
    for (int i = 0; i < kAts; ++i) if (std::strcmp(a, at_name(At(i))) == 0) { k.at = At(i); known = true; }
    const size_t y = s.find(" why=");
    if (!known || y == std::string::npos) return false;
    k.slow = sl == 1;
    k.build = b;
    k.why = s.substr(y + 5);
    k.why.erase(k.why.find_last_not_of(" \n") + 1);
    if (k.text() != s) return false;
    o = k;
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

// The note on the card and where a start stands. Every call may come from the thread that draws or from the watch's; what only informs is written by the watch's (flush), so that a slow card holds
// up nobody. The file is kept by the rules of ProgramCache (never through a link, this user's own) and is this program's alone while it runs: a second one on the same folder finds it locked,
// draws with what is known to be good, and writes nothing.
class WayKeeper : private ProgramCache {
 public:
  static constexpr int kPictures = 60;       // shown with a halo, and the way is good
  static constexpr int kSettleMs = 5000;     // ... or this long after the first, for a picture that stands still
  ~WayKeeper() { let_go(); }

  // `dir`: the folder of the saved programs; `device`: this machine's own number (the card may go to another one); `driver`, `text`: the driver's strings and the programs' texts; `build`: this
  // program's own number; `anew`: the player asks for a new trial, whatever stands there. Returns what this start does (fresh(): there was no note).
  WayNote open(const std::string& dir, const std::string& device, const std::string& driver, const std::string& text, uint32_t build = 0, bool anew = false) {
    std::lock_guard<std::mutex> io(io_);
    std::lock_guard<std::mutex> g(mu_);
    let_go();
    set_dir(dir);
    const std::string n = name_of(KeyBuilder().add("display way").add(device).add(driver).add(text).done());
    file_ = dir.empty() ? std::string() : dir + "/dw_" + n.substr(3, 32) + ".txt";
    before_.clear();
    now_ = WayNote();
    now_.build = build;
    shown_ = 0;
    owed_ = false;
    others_ = false;
    std::string s;
    std::error_code ec;
    fresh_ = file_.empty() || std::filesystem::symlink_status(file_, ec).type() == std::filesystem::file_type::not_found;
    if (fresh_) return now_;
    others_ = !lock();
    if (read_file(s) && s.compare(0, 9, "EMDW0001 ") == 0) s.clear(), fresh_ = true;   // (a note of the first version, which forgave nothing: from the beginning)
    WayNote old;
    if (WayNote::parse(s, old)) { before_ = s; if (!anew) now_ = old.next(build); else fresh_ = true; }
    else if (!fresh_ && !anew) { now_.way = now_.risk = Way::Seven; now_.why = "the note cannot be read"; }   // what the last start did is not known: the seven, and up again like any other way that was lost
    return now_;
  }
  bool fresh() const { return fresh_; }
  bool others() const { return others_; }    // another program has the note: nothing is tried, noted or watched here
  const std::string& file() const { return file_; }
  WayNote now() const { std::lock_guard<std::mutex> g(mu_); return now_; }

  // What only informs (ready, shown, done) is written when this is called: by the watch's thread, which `later` wakes. Without one it is written at once.
  void set_later(std::function<void()> f) { later_ = std::move(f); }
  void flush() {
    std::lock_guard<std::mutex> io(io_);
    { std::lock_guard<std::mutex> g(mu_); if (!owed_) return; owed_ = false; }
    write();
  }

  // `risk` is in hand from here on, for the way of `n`. True: that is on the card. False: it cannot be written, and nothing may be tried that may hang.
  bool begin(const WayNote& n, Way risk) {
    return set([&] { now_ = n; now_.risk = risk; now_.at = WayNote::Build; });
  }
  bool comparing() { return set([&] { now_.at = WayNote::Compare; }); }
  // The way of this start is settled and built.
  void ready(const WayNote& n) {
    say([&] { now_ = n; now_.risk = n.way; now_.at = WayNote::Ready; shown_ = 0; first_ = true; });
  }
  // The same for a chip and driver that were measured and looked at: nothing is at risk, only the answer is kept.
  void record(Way w, const std::string& why) {
    set([&] { now_ = WayNote(); now_.way = now_.risk = w; now_.good |= bit(w); now_.why = why; now_.at = WayNote::Done; }, false);
    std::lock_guard<std::mutex> io(io_);
    let_go();
  }
  // A start that draws the flat picture: nothing is at risk, and it counts as a good one.
  void flat() { set([&] { now_.at = WayNote::Done; }); }
  // A picture goes to the driver / has come to the screen and the chip is through with it. lit: with a halo.
  bool tells(bool lit) const { std::lock_guard<std::mutex> g(mu_); return now_.at == WayNote::Ready && (first_ || (lit && !(now_.good & bit(now_.way)))); }
  void drawing() { set([&] { now_.at = WayNote::Draw; }); }
  bool in_hand() const { std::lock_guard<std::mutex> g(mu_); return now_.at == WayNote::Draw; }
  void shown(bool lit, int64_t now_ms = 0) {
    { std::lock_guard<std::mutex> g(mu_); any_ = true; first_ = false; if (now_.at != WayNote::Draw && now_.at != WayNote::Shown && now_.at != WayNote::Ready) return; }
    if (!lit) { if (in_hand()) say([&] { now_.at = WayNote::Ready; }); return; }
    bool tell = false;
    { std::lock_guard<std::mutex> g(mu_);
      tell = now_.at != WayNote::Shown;
      if (tell) { now_.at = WayNote::Shown; since_ = now_ms; }
      if (++shown_ >= kPictures) { good_now(); tell = true; } }
    if (tell) say([] {});
  }
  // Time has gone by and no step stands still: a picture that does not change is as good as sixty that do.
  void time(int64_t now_ms) {
    { std::lock_guard<std::mutex> g(mu_); if (now_.at != WayNote::Shown || now_ms - since_ < kSettleMs) return; good_now(); }
    say([] {});
  }
  void picture() { std::lock_guard<std::mutex> g(mu_); any_ = true; }
  bool any_shown() const { std::lock_guard<std::mutex> g(mu_); return any_; }
  bool settled() const { std::lock_guard<std::mutex> g(mu_); return now_.at == WayNote::Done; }
  // The program is left in good order: every call came back. Good is what has shown a picture with a halo; a start that never came so far leaves what it knows, or what there was before.
  void close() {
    WayNote::At at;
    { std::lock_guard<std::mutex> g(mu_); at = now_.at; if (at == WayNote::Shown) good_now(); else if (at == WayNote::Draw) now_.at = WayNote::Ready; }
    std::lock_guard<std::mutex> io(io_);
    if (at == WayNote::Shown || at == WayNote::Draw || owed_) { owed_ = false; write(); }
    else if ((at == WayNote::Build || at == WayNote::Compare) && !file_.empty() && !others_) {
      if (!before_.empty()) put(before_.c_str(), true);
      else if (fresh_) { let_go(); std::error_code ec; std::filesystem::remove(file_, ec); }
    }
    let_go();
    std::lock_guard<std::mutex> g(mu_);
    now_.at = WayNote::Done;
  }
  // A fault that was seen. Returns what is next.
  WayNote fault(WayNote::At what, const std::string& why) {
    set([&] { now_.at = what; now_.why = why; });
    std::lock_guard<std::mutex> g(mu_);
    now_ = now_.next(now_.build);
    return now_;
  }

  // ---- from the watch's thread, while the thread that draws is inside a call that does not come back; `still`: it has not come back meanwhile ----
  // A step stands longer than any should: who switches off now has not switched off a game.
  void stands(const std::function<bool()>& still) {
    std::lock_guard<std::mutex> io(io_);
    char b[WayNote::kBytes + 1];
    { std::lock_guard<std::mutex> g(mu_); if (!still()) return; now_.line(b, now_.at == WayNote::Done ? WayNote::Shown : now_.at, true, now_.why.c_str()); marked_ = true; }
    put(b, true);
  }
  // True: the fault is on the card (or as near to it as the card lets it); `next` and `fails` are what a start from here begins with.
  bool hung(const char* what, const std::function<bool()>& still, Way& next, int& fails) {
    std::lock_guard<std::mutex> io(io_);
    char b[WayNote::kBytes + 1];
    {
      std::lock_guard<std::mutex> g(mu_);
      if (!still()) return false;
      next = now_.way;
      fails = now_.fails;
      if (now_.at == WayNote::Compare) { next = Way::Three; now_.line(b, WayNote::Compare, true, "it hung"); }
      else { WayNote::failure(now_.risk, now_.good, fails, next); now_.line(b, WayNote::Hung, false, what); }
      marked_ = true;
    }
    put(b, true);
    return true;
  }
  void came_back() { bool was; { std::lock_guard<std::mutex> g(mu_); was = marked_; marked_ = false; } if (was) say([] {}); }   // it was only slow: the note says again what it said

  // ---- from the handler of a crash (plain system calls, on what was made ready before) ----
  // The thread that draws says when it is inside a step of the display's; a crash of that thread there is the way's. Any other crash is somebody else's, and the note says that as well, so that the
  // start it ended is not held against the way.
  static void inside(bool on) {
#ifdef EMBER_PC_POSIX
    owner().store(on ? uintptr_t(::pthread_self()) : 0);
#else
    (void)on;
#endif
  }
  // True: it is the way's first in a row, and nobody else need be told. (The second may be a game that spoils the memory the driver works in: then both are told.)
  static bool crashed() {
#ifdef EMBER_PC_POSIX
    Ready& r = made_ready();
    const int fd = r.fd.load();
    if (fd < 0) return false;
    const bool ours = owner().load() == uintptr_t(::pthread_self());
    const ssize_t k = ::pwrite(fd, ours ? r.ours : r.others, WayNote::kBytes, 0);
    (void)k;
    ::fsync(fd);
    return ours && r.first;
#else
    return false;
#endif
  }
  static std::function<void()>& test_card() { static std::function<void()> f; return f; }   // tests: called whenever the card is asked
  static bool& test_no_sync() { static bool v = false; return v; }   // tests: some ten thousand starts on a disk that takes its time

 private:
  struct Ready { std::atomic<int> fd{-1}; bool first = true; char ours[WayNote::kBytes + 1] = {}, others[WayNote::kBytes + 1] = {}; };
  static Ready& made_ready() { static Ready r; return r; }
  static std::atomic<uintptr_t>& owner() { static std::atomic<uintptr_t> v{0}; return v; }
  void good_now() { now_.at = WayNote::Done; now_.good |= bit(now_.way) | (now_.way == Way::Dispatch ? bit(Way::Three) : 0u); }   // (the dispatch stands on the three: they drew with it)
  template <class F> bool set(F f, bool settled = true) {
    std::lock_guard<std::mutex> io(io_);
    { std::lock_guard<std::mutex> g(mu_); f(); owed_ = false; marked_ = false; }
    return write(settled);
  }
  template <class F> void say(F f) {
    { std::lock_guard<std::mutex> g(mu_); f(); owed_ = true; }
    if (later_) later_(); else flush();
  }
  bool write(bool settled = true) {   // (io_ is held: the newest word is always the last on the card)
    char b[WayNote::kBytes + 1];
    { std::lock_guard<std::mutex> g(mu_); now_.line(b, now_.at, false, now_.why.c_str()); }
    return put(b, settled);
  }
  bool read_file(std::string& s) const {
    if (!dir_is_ours(false)) return false;
    Reader r(file_, 4 * WayNote::kBytes);
    if (!r.open() || r.size == 0) return false;
    s.resize(size_t(r.size));
    return r.read(&s[0], s.size());
  }
  // The line over what stands there, in place: it needs no more room than the card gave the first time. settled: wait until the card has it.
  bool put(const char* line, bool settled) {
    if (file_.empty() || others_) return false;
    if (test_card()) test_card()();
#ifdef EMBER_PC_POSIX
    if (fd_ < 0 && !take()) return false;
    bool ok = ::pwrite(fd_, line, WayNote::kBytes, 0) == (ssize_t)WayNote::kBytes && (!settled || test_no_sync() || ::fsync(fd_) == 0);
    if (made_) {   // made just now: the name has to be on the card as well, and a file that could not be filled does not stay
      std::string s;
      ok = ok && settle_dir() && read_file(s) && s == line;
      if (!ok) { let_go(); std::error_code ec; std::filesystem::remove(file_, ec); return false; }
      made_ = false;
    }
    if (ok) {   // what a crash from here on would say
      Ready& r = made_ready();
      std::lock_guard<std::mutex> g(mu_);
      r.fd.store(-1);
      now_.line(r.ours, now_.at == WayNote::Compare ? WayNote::Compare : WayNote::Crashed, false, "");
      now_.line(r.others, now_.at == WayNote::Done ? WayNote::Done : WayNote::Ready, false, now_.why.c_str());
      r.first = now_.fails == 0;
      r.fd.store(fd_);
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
  // This program's alone, as long as it runs (the system lets go of it when the program ends, however it ends). False: another one has it. A file that is none, or a card that knows no locks, holds
  // nobody up.
  bool lock() {
    const int fd = ::open(file_.c_str(), O_WRONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return true;
    struct stat st;
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { ::close(fd); return true; }
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK) { ::close(fd); return false; }
    lock_ = fd;
    return true;
  }
  bool take() {   // the file opened for writing, made when it is not there; a link or a second name in its place is taken away (the name, not what it leads to)
    std::error_code ec;
    std::filesystem::create_directories(dir(), ec);
    if (!dir_is_ours(true)) return false;
    fd_ = ::open(file_.c_str(), O_WRONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd_ >= 0) {
      struct stat st;
      const bool plain = ::fstat(fd_, &st) == 0 && S_ISREG(st.st_mode) && st.st_nlink == 1 && (modeless(file_.c_str()) || st.st_uid == ::geteuid());
      if (plain && (st.st_size <= (off_t)WayNote::kBytes || ::ftruncate(fd_, (off_t)WayNote::kBytes) == 0)) {
        if (lock_ >= 0 || lock()) return true;
        others_ = true;      // (it came first, a moment ago)
        ::close(fd_);
        fd_ = -1;
        return false;
      }
      ::close(fd_);
      fd_ = -1;
      if (plain) return false;
      ::unlink(file_.c_str());
    } else if (errno == ELOOP) ::unlink(file_.c_str());
    if (lock_ >= 0) { ::close(lock_); lock_ = -1; }
    fd_ = ::open(file_.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    made_ = fd_ >= 0;
    if (made_ && !lock()) { others_ = true; ::close(fd_); fd_ = -1; made_ = false; }
    return made_;
  }
  bool settle_dir() const {   // a file system that cannot be asked that (EINVAL) is taken as it is
    const int fd = ::open(dir().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool ok = test_no_sync() || ::fsync(fd) == 0 || errno == EINVAL;
    ::close(fd);
    return ok;
  }
  void let_go() {
    if (fd_ >= 0) { int mine = fd_; made_ready().fd.compare_exchange_strong(mine, -1); ::close(fd_); }
    if (lock_ >= 0) ::close(lock_);
    fd_ = lock_ = -1;
    made_ = false;
  }
  int fd_ = -1, lock_ = -1;
  bool made_ = false;
#else
  bool lock() { return true; }
  void let_go() {}
#endif
  mutable std::mutex mu_;      // where the start stands: never held while the card is asked
  std::mutex io_;              // the file; always taken before mu_
  std::string file_, before_;  // before_: what the note said when this start came
  WayNote now_;
  std::function<void()> later_;
  bool fresh_ = true, others_ = false, owed_ = false, marked_ = false;
  bool any_ = false, first_ = true;   // a picture was shown in this run; the next one is the first since ready()
  int shown_ = 0;
  int64_t since_ = 0;
};

}  // namespace ember::display
