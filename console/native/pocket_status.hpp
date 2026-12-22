// Ember Pocket handheld status bar: the readings (battery, charger, Wi-Fi link, temperature, clock) and the one quiet worker thread that
// samples them and draws the row (header-only, no SDL). plan_STATUS_BAR.md sections 3 and 4 are the contract.
//
//   StatusSampler  a pure function of a root directory (and a wall-clock time): reads small files under <root>/sys/class/..., never starts a
//                  process, never reads an interface address or a network name. An empty root means the real system.
//   StatusBar      owns a sampler and a worker thread that keeps a private copy of the window-sized border and redraws only the part of
//                  the row that changed. The main loop does one atomic load per frame and, when something changed, copies a small
//                  rectangle (take()); it never opens a file and never waits for the worker.
//
// Tests (and --dump-window-ppm) set EMBER_POCKET_STATUS_ROOT=DIR: every source is read under DIR, and DIR/clock ("14:32" or "2:32 12") stands
// in for the wall clock. Anything absent is missing; the real system is never consulted.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <dirent.h>
#include <sys/stat.h>
#define EMBER_STATUS_HAVE_SYSFS 1
#endif
#if defined(__GLIBC__)
#include <langinfo.h>
#include <locale.h>
#define EMBER_STATUS_HAVE_NL_LANGINFO_L 1
#endif

#include "status_bar.hpp"

namespace ember::pocket {

using ember::shell::bar::Readings;

// ---- small file helpers (every read is bounded; a missing, empty or odd file is simply "missing") ----
namespace status_detail {

inline bool read_small(const std::string& path, std::string& out) {
  out.clear();
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  char buf[160];
  const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
  std::fclose(f);
  if (n == 0) return false;
  out.assign(buf, n);
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ' || out.back() == '\t' || out.back() == 0)) out.pop_back();
  size_t b = 0;
  while (b < out.size() && (out[b] == ' ' || out[b] == '\t')) ++b;
  out.erase(0, b);
  return !out.empty();
}

inline bool parse_int(const std::string& s, long long& v) {
  if (s.empty() || s.size() > 18) return false;
  size_t i = 0;
  bool neg = false;
  if (s[0] == '-') { neg = true; i = 1; }
  if (i >= s.size()) return false;
  long long x = 0;
  for (; i < s.size(); ++i) {
    if (s[i] < '0' || s[i] > '9') return false;
    x = x * 10 + (s[i] - '0');
  }
  v = neg ? -x : x;
  return true;
}

inline bool read_int(const std::string& path, long long& v) {
  std::string s;
  return read_small(path, s) && parse_int(s, v);
}

inline std::vector<std::string> list_dir(const std::string& path) {
  std::vector<std::string> names;
#ifdef EMBER_STATUS_HAVE_SYSFS
  DIR* d = opendir(path.c_str());
  if (!d) return names;
  while (const dirent* e = readdir(d)) {
    if (e->d_name[0] == '.') continue;
    names.emplace_back(e->d_name);
    if (names.size() >= 64) break;
  }
  closedir(d);
  std::sort(names.begin(), names.end());
#else
  (void)path;
#endif
  return names;
}

inline bool exists(const std::string& path) {
#ifdef EMBER_STATUS_HAVE_SYSFS
  struct stat st;
  return stat(path.c_str(), &st) == 0;
#else
  (void)path;
  return false;
#endif
}

inline bool starts_with_ci(const std::string& s, const char* prefix) {
  for (size_t i = 0; prefix[i]; ++i) {
    if (i >= s.size()) return false;
    char c = s[i];
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    if (c != prefix[i]) return false;
  }
  return true;
}
inline bool contains_ci(const std::string& s, const char* needle) {
  const size_t n = std::strlen(needle);
  for (size_t i = 0; i + n <= s.size(); ++i) {
    size_t j = 0;
    for (; j < n; ++j) {
      char c = s[i + j];
      if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
      if (c != needle[j]) break;
    }
    if (j == n) return true;
  }
  return false;
}

// 12 or 24 hours for the real clock: EMBER_POCKET_CLOCK=12|24, else the locale's time format, else 24.
inline bool clock_is_12h() {
  const char* e = std::getenv("EMBER_POCKET_CLOCK");
  if (e && std::strcmp(e, "12") == 0) return true;
  if (e && std::strcmp(e, "24") == 0) return false;
#ifdef EMBER_STATUS_HAVE_NL_LANGINFO_L
  bool h12 = false;
  locale_t loc = newlocale(LC_TIME_MASK, "", (locale_t)0);
  if (loc) {
    const char* f = nl_langinfo_l(T_FMT, loc);
    // a 12-hour format has one of the conversions I (hour 01..12), l (the same, space padded), r (the whole 12-hour time) or p (AM/PM)
    for (const char* c = f; c && *c; ++c) {
      if (*c != '%' || !c[1]) continue;
      ++c;
      if (*c == 'I' || *c == 'l' || *c == 'r' || *c == 'p') h12 = true;
    }
    freelocale(loc);
  }
  return h12;
#else
  return false;
#endif
}

}  // namespace status_detail

// ---- the sampler ----
class StatusSampler {
 public:
  static constexpr int kHoldReads = 3;   // an unreadable value keeps its last good value for this many reads, then it is missing

  // root: "" = the real system (/sys/class/..., localtime), else a test directory (DIR/sys/class/..., DIR/clock).
  // wifi_always: show the Wi-Fi slot even when no interface was ever seen (the Market is on).
  StatusSampler(std::string root, bool wifi_always) : root_(std::move(root)), fake_(!root_.empty()), wifi_always_(wifi_always) {
    sys_ = (fake_ ? root_ : std::string()) + "/sys/class/";
  }

  bool fake() const { return fake_; }
  const Readings& last() const { return cur_; }

  // Reads whatever is due at monotonic `now_ms` (everything when `force`); `wall` is the wall-clock time (ignored in a test root).
  // The clock is recomputed on every call. Returns the readings (busy and pulse are the caller's).
  const Readings& poll(int64_t now_ms, time_t wall, bool force = false) {
    if (force || now_ms >= next_power_) {
      next_power_ = now_ms + 5000;
      const bool before = power_;
      read_power();
      if (power_ != before) next_batt_ = now_ms;
    }
    if (force || now_ms >= next_batt_) {
      next_batt_ = now_ms + 60000;
      read_battery();
    }
    if (force || now_ms >= next_wifi_) {
      next_wifi_ = now_ms + 5000;
      read_wifi();
    }
    if (force || now_ms >= next_temp_) {
      next_temp_ = now_ms + 15000;
      read_temp();
    }
    read_clock(wall);
    cur_.battery = batt_;
    cur_.power = power_;
    cur_.wifi = wifi_;
    cur_.hot = hot_;
    return cur_;
  }

  // The milliseconds until a reading is next due (for the worker's sleep).
  int64_t due_in(int64_t now_ms) const {
    const int64_t d = std::min(std::min(next_power_, next_batt_), std::min(next_wifi_, next_temp_)) - now_ms;
    return d < 0 ? 0 : d;
  }

 private:
  void read_power() {
    using namespace status_detail;
    bool power = false;
    for (const std::string& n : list_dir(sys_ + "power_supply")) {
      const std::string d = sys_ + "power_supply/" + n + "/";
      std::string type, scope;
      read_small(d + "type", type);
      if (read_small(d + "scope", scope) && contains_ci(scope, "device")) continue;
      if (type == "Mains" || starts_with_ci(type, "usb") || type == "Wireless") {
        long long on = 0;
        if (read_int(d + "online", on) && on == 1) power = true;
      } else if (type == "Battery" || (type.empty() && starts_with_ci(n, "bat"))) {
        std::string st;
        if (read_small(d + "status", st) && st == "Charging") power = true;
      }
    }
    power_ = power;
  }

  void read_battery() {
    using namespace status_detail;
    int fresh = -1;
    for (const std::string& n : list_dir(sys_ + "power_supply")) {
      const std::string d = sys_ + "power_supply/" + n + "/";
      std::string type, scope;
      read_small(d + "type", type);
      if (read_small(d + "scope", scope) && contains_ci(scope, "device")) continue;
      if (!(type == "Battery" || (type.empty() && starts_with_ci(n, "bat")))) continue;
      long long v = 0, a = 0, b = 0;
      if (read_int(d + "capacity", v)) {
        fresh = (int)std::min<long long>(100, std::max<long long>(0, v));
      } else if (read_int(d + "energy_now", a) && read_int(d + "energy_full", b) && b > 0 && a >= 0) {
        fresh = (int)std::min<long long>(100, a * 100 / b);
      } else if (read_int(d + "charge_now", a) && read_int(d + "charge_full", b) && b > 0 && a >= 0) {
        fresh = (int)std::min<long long>(100, a * 100 / b);
      }
      if (fresh >= 0) break;
    }
    batt_ = hold(fresh, held_batt_);
  }

  void read_wifi() {
    using namespace status_detail;
    bool found = false, up = false;
    for (const std::string& n : list_dir(sys_ + "net")) {
      if (n == "lo") continue;
      const std::string d = sys_ + "net/" + n + "/";
      if (!(exists(d + "phy80211") || exists(d + "wireless") || starts_with_ci(n, "wl"))) continue;
      found = true;
      std::string st;
      read_small(d + "operstate", st);
      long long carrier = 0;
      if (st == "up" || (st == "unknown" && read_int(d + "carrier", carrier) && carrier == 1)) up = true;
      if (up) break;
    }
    if (found) wifi_seen_ = true;
    if (!found && !wifi_seen_ && !wifi_always_) wifi_ = -1;
    else wifi_ = up ? 3 : 0;   // stage 2 adds the strength steps; until then connected = all three arcs
  }

  void read_temp() {
    using namespace status_detail;
    long long best = LLONG_MIN, zero = LLONG_MIN;
    bool picked = false;
    for (const std::string& n : list_dir(sys_ + "thermal")) {
      if (n.compare(0, 12, "thermal_zone") != 0) continue;
      const std::string d = sys_ + "thermal/" + n + "/";
      long long t = 0;
      if (!read_int(d + "temp", t)) continue;
      std::string type;
      read_small(d + "type", type);
      if (n == "thermal_zone0") zero = t;
      if (!picked && (contains_ci(type, "cpu") || contains_ci(type, "soc"))) { best = t; picked = true; }
    }
    const long long t = picked ? best : zero;
    if (t == LLONG_MIN) { hot_ = false; return; }
    const long long c = t / 1000;
    if (c >= 80) hot_ = true;
    else if (c < 75) hot_ = false;   // between the two: keep what was shown
  }

  void read_clock(time_t wall) {
    using namespace status_detail;
    cur_.hh = -1; cur_.mm = 0; cur_.h12 = false;
    if (fake_) {
      std::string s;
      if (!read_small(root_ + "/clock", s)) return;
      int h = 0, m = 0, i = 0;
      const char* p = s.c_str();
      if (!(p[i] >= '0' && p[i] <= '9')) return;
      while (p[i] >= '0' && p[i] <= '9' && i < 3) h = h * 10 + (p[i++] - '0');
      if (p[i++] != ':') return;
      if (!(p[i] >= '0' && p[i] <= '9' && p[i + 1] >= '0' && p[i + 1] <= '9')) return;
      m = (p[i] - '0') * 10 + (p[i + 1] - '0');
      i += 2;
      if (h > 23 || m > 59) return;
      cur_.hh = h; cur_.mm = m;
      while (p[i] == ' ') ++i;
      cur_.h12 = std::strncmp(p + i, "12", 2) == 0;
      return;
    }
    struct tm tmv;
    std::memset(&tmv, 0, sizeof tmv);
    if (!tz_ready_) {
#ifdef _WIN32
      _tzset();
#else
      tzset();
#endif
      h12_ = clock_is_12h();
      tz_ready_ = true;
    }
#ifdef _WIN32
    if (localtime_s(&tmv, &wall) != 0) return;
#else
    if (!localtime_r(&wall, &tmv)) return;
#endif
    if (tmv.tm_year + 1900 < 2024) return;   // the clock has not been set
    cur_.hh = tmv.tm_hour; cur_.mm = tmv.tm_min; cur_.h12 = h12_;
  }

  struct Held { int val = -1; int bad = 0; };
  static int hold(int fresh, Held& h) {
    if (fresh >= 0) { h.val = fresh; h.bad = 0; return fresh; }
    if (h.val >= 0 && ++h.bad <= kHoldReads) return h.val;
    h.val = -1;
    return -1;
  }

  std::string root_, sys_;
  bool fake_, wifi_always_;
  Readings cur_;
  int batt_ = -1, wifi_ = -1;
  bool power_ = false, hot_ = false, wifi_seen_ = false, tz_ready_ = false, h12_ = false;
  Held held_batt_;
  int64_t next_power_ = 0, next_batt_ = 0, next_wifi_ = 0, next_temp_ = 0;
};

// The low-battery pulse: a triangle from full to 55% and back over 4 s, in 8 steps a second. Only at 10% or less and not on the charger.
inline int status_pulse_alpha(const Readings& r, int64_t now_ms, bool calm) {
  if (calm || r.power || r.battery < 0 || r.battery > 10) return 255;
  const int64_t phase = (now_ms / 125 * 125) % 4000;
  const int64_t tri = phase < 2000 ? phase : 4000 - phase;   // 0..2000
  return (int)(255 - (255 - 140) * tri / 2000);
}

inline int64_t status_mono_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ---- the bar: sampler + worker + a private copy of the window-sized border ----
class StatusBar {
 public:
  StatusBar(std::string root, bool wifi_always, bool calm) : sh_(std::make_shared<Shared>(std::move(root), wifi_always, calm)) {}
  ~StatusBar() { stop(); }
  StatusBar(const StatusBar&) = delete;
  StatusBar& operator=(const StatusBar&) = delete;

  // Called from the main thread; a market busy flag the worker polls (an atomic read).
  void set_busy_source(std::function<bool()> fn) { std::lock_guard<std::mutex> lk(sh_->m); sh_->market_busy = std::move(fn); }

  void start() {
    if (started_) return;
    started_ = true;
    std::shared_ptr<Shared> s = sh_;
    std::thread([s]() { run(s); }).detach();
  }

  // Wait at most 200 ms for the worker to leave, then let go of it (it owns its state, so a stuck driver cannot touch freed memory).
  void stop() {
    if (!started_) return;
    started_ = false;
    {
      std::lock_guard<std::mutex> lk(sh_->m);
      sh_->stop = true;
      sh_->market_busy = nullptr;
    }
    sh_->cv.notify_all();
    for (int i = 0; i < 40 && !sh_->finished.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }

  void set_title(const std::string& t) {
    {
      std::lock_guard<std::mutex> lk(sh_->m);
      sh_->title = t;
    }
    sh_->cv.notify_all();
  }

  // --dump-window-ppm: the LED never turns amber and the low-battery pulse stays at full strength, so the dump does not depend on when a
  // save or a download happened or on the time of day.
  void freeze_busy() { sh_->no_busy.store(true); }

  // A save happened: the LED turns amber for 1 s, at most once every 10 s.
  void note_save() {
    if (sh_->no_busy.load()) return;
    const int64_t now = status_mono_ms();
    if (now - last_busy_ < 10000 && last_busy_ != 0) return;
    last_busy_ = now;
    sh_->busy_until.store(now + 1000);
    sh_->cv.notify_all();
  }

  // A relayout (start, resize, F11): the worker takes the new layout and redraws the whole row in its copy.
  void configure(const shell::ShellLayout& L, const shell::spec::Palette& pal, int W, int H) {
    {
      std::lock_guard<std::mutex> lk(sh_->m);
      sh_->L = L; sh_->pal = pal; sh_->bw = W; sh_->bh = H;
      sh_->buf.assign((size_t)W * (size_t)H, 0u);
      sh_->need_full = true;
      sh_->dirty = shell::IRect{0, 0, 0, 0};
      seen_ = sh_->gen.load();
    }
    sh_->cv.notify_all();
  }

  // Relayout on the main thread: paint the row into the border canvas with the latest readings (a blocking lock, once per relayout).
  void render_into(shell::Canvas& cv) {
    Readings r;
    std::string title;
    shell::ShellLayout L;
    shell::spec::Palette pal = shell::spec::kPaletteDark;
    bool calm;
    {
      std::lock_guard<std::mutex> lk(sh_->m);
      r = sh_->shown_or_cur(); title = sh_->title; L = sh_->L; pal = sh_->pal; calm = sh_->calm;
    }
    shell::bar::render_row(L, pal, r, title.c_str(), cv, calm);
  }

  // Once per frame: one atomic load; when the worker published something it tries the lock (never waits) and copies the changed
  // rectangle into `dst` (a W x H window-sized border). Returns true with the rect in `out`.
  bool take(uint32_t* dst, int W, int H, shell::IRect& out) {
    const uint64_t g = sh_->gen.load(std::memory_order_acquire);
    if (g == seen_) return false;
    std::unique_lock<std::mutex> lk(sh_->m, std::try_to_lock);
    if (!lk.owns_lock()) return false;
    seen_ = sh_->gen.load();
    const shell::IRect d = sh_->dirty;
    sh_->dirty = shell::IRect{0, 0, 0, 0};
    if (d.x0 >= d.x1 || d.y0 >= d.y1 || sh_->bw != W || sh_->bh != H || sh_->buf.size() != (size_t)W * (size_t)H) return false;
    for (int y = d.y0; y < d.y1; ++y)
      std::memcpy(dst + (size_t)y * W + d.x0, sh_->buf.data() + (size_t)y * W + d.x0, sizeof(uint32_t) * (size_t)(d.x1 - d.x0));
    out = d;
    return true;
  }

  // Before a window dump: wait (at most 1 s) until the worker has drawn the current layout, then copy the whole row rect into `dst`.
  bool sync(uint32_t* dst, int W, int H, shell::IRect& out) {
    for (int i = 0; i < 200; ++i) {
      {
        std::lock_guard<std::mutex> lk(sh_->m);
        if (sh_->have_shown && !sh_->need_full && sh_->shown_title == sh_->title && sh_->bw == W && sh_->bh == H && sh_->buf.size() == (size_t)W * (size_t)H) {
          const shell::IRect d = sh_->L.row;
          for (int y = d.y0; y < d.y1; ++y)
            std::memcpy(dst + (size_t)y * W + d.x0, sh_->buf.data() + (size_t)y * W + d.x0, sizeof(uint32_t) * (size_t)(d.x1 - d.x0));
          seen_ = sh_->gen.load();
          sh_->dirty = shell::IRect{0, 0, 0, 0};
          out = d;
          return true;
        }
      }
      sh_->cv.notify_all();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
  }

  // Test hooks.
  uint64_t generation() const { return sh_->gen.load(); }

 private:
  struct Shared {
    Shared(std::string root, bool wifi_always, bool c) : sampler(std::move(root), wifi_always), calm(c) {}
    std::mutex m;
    std::condition_variable cv;
    bool stop = false;
    std::atomic<bool> finished{false};
    std::atomic<uint64_t> gen{0};
    std::atomic<int64_t> busy_until{0};
    std::atomic<bool> no_busy{false};
    std::function<bool()> market_busy;
    StatusSampler sampler;     // worker only
    bool calm;
    shell::ShellLayout L;
    shell::spec::Palette pal = shell::spec::kPaletteDark;
    int bw = 0, bh = 0;
    std::vector<uint32_t> buf;
    bool need_full = false;
    Readings cur, shown;       // the latest sample; what `buf` shows
    bool have_cur = false, have_shown = false;
    std::string title, shown_title;
    shell::IRect dirty{0, 0, 0, 0};
    Readings shown_or_cur() const { return have_cur ? cur : Readings(); }
  };

  // One pass of the worker: sample what is due, redraw and publish what changed. Returns false when the bar is stopping; `wait_ms` is how
  // long the worker may sleep before the next pass (until a reading is due, the minute turns, a pulse step, the LED's end).
  static bool pass(Shared& sh, bool first, int64_t& wait_ms) {
    Shared* s = &sh;
    const int64_t now = status_mono_ms();
    Readings r = s->sampler.poll(now, std::time(nullptr), first);
    std::function<bool()> mb;
    {
      std::lock_guard<std::mutex> lk(s->m);
      if (s->stop) return false;   // after a stuck read: never touch what the owner may have freed
      mb = s->market_busy;
    }
    r.busy = !s->no_busy.load() && (now < s->busy_until.load() || (mb && mb()));
    r.pulse = s->no_busy.load() ? 255 : status_pulse_alpha(r, now, s->calm);   // a frozen bar (window dump) neither blinks nor pulses
    std::lock_guard<std::mutex> lk(s->m);
    if (s->stop) return false;
    s->cur = r; s->have_cur = true;
    if (s->L.bar && s->bw > 0 && s->buf.size() == (size_t)s->bw * (size_t)s->bh) {
      shell::Canvas cv = shell::make_canvas(s->buf.data(), s->bw, s->bh);
      bool published = false;
      if (s->need_full || !s->have_shown) {
        shell::bar::render_row(s->L, s->pal, r, s->title.c_str(), cv, s->calm);
        s->dirty = s->L.row;
        published = true;
      } else {
        const shell::IRect d = shell::bar::row_dirty(s->L, s->shown, s->shown_title.c_str(), r, s->title.c_str(), s->calm);
        if (d.x0 < d.x1) {
          shell::bar::redraw_rect(s->L, s->pal, r, s->title.c_str(), cv, d, s->calm);
          const shell::IRect& o = s->dirty;
          if (o.x0 >= o.x1) s->dirty = d;
          else s->dirty = shell::IRect{std::min(o.x0, d.x0), std::min(o.y0, d.y0), std::max(o.x1, d.x1), std::max(o.y1, d.y1)};
          published = true;
        }
      }
      if (published) {
        s->shown = r; s->shown_title = s->title; s->have_shown = true; s->need_full = false;
        s->gen.fetch_add(1, std::memory_order_release);
      }
    }
    // Sleep until something can change.
    int64_t wait = std::min<int64_t>(s->sampler.due_in(now), 60000);
    if (!s->sampler.fake()) {
      const time_t w = std::time(nullptr);
      wait = std::min<int64_t>(wait, (int64_t)(60 - w % 60) * 1000 + 20);
    }
    if (mb) wait = std::min<int64_t>(wait, 1000);   // the Market may start a download at any time: look once a second
    if (r.pulse != 255 || (!s->calm && !r.power && r.battery >= 0 && r.battery <= 10)) wait = std::min<int64_t>(wait, 125);
    const int64_t bu = s->busy_until.load();
    if (bu > now) wait = std::min<int64_t>(wait, bu - now + 5);
    else if (r.busy) wait = std::min<int64_t>(wait, 250);
    wait_ms = std::max<int64_t>(wait, 20);
    return true;
  }

  static void run(std::shared_ptr<Shared> s) {
    bool first = true;
    for (;;) {
      int64_t wait = 1000;
      if (!pass(*s, first, wait)) break;
      first = false;
      std::unique_lock<std::mutex> lk(s->m);
      if (s->stop) break;
      s->cv.wait_for(lk, std::chrono::milliseconds(wait));
      if (s->stop) break;
    }
    s->finished.store(true);
  }

 public:
  // Test hook: one pass of the worker on the calling thread (no thread is started).
  bool pump_for_test(bool first) { int64_t w = 0; return pass(*sh_, first, w); }

 private:
  std::shared_ptr<Shared> sh_;
  bool started_ = false;
  uint64_t seen_ = 0;
  int64_t last_busy_ = 0;
};

}  // namespace ember::pocket
