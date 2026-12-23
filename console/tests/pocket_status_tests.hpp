// The handheld status bar's tests (plan_STATUS_BAR.md section 7), included by pocket_shell_test.cpp so no new test target exists
// (a new target would change CMakeLists.txt, a stamped web input). Uses the helpers defined above the include in that file.
//   layout     the table of plan 1.2, every size around each threshold, invariants over a sweep, "off is today", full and bare unchanged
//   pixels     the row paints only inside L.row; a partial redraw equals a full redraw for every pair of states; long and odd titles stay in
//              bounds; goldens for the states of mock_states_2x.png in both palettes
//   sampler    fake roots under a temp dir: charging, full, low, no battery, gamepad battery, no capacity, empty and garbage files, a vanishing
//              and renamed wlan, a hot zone, an unset clock, 12 hours
//   worker     (check_worker, run from pocket_backend_test: that target links the old-glibc shims std::shared_ptr needs, pocket_shell_test does
//              not) one publish per change, none when nothing changed, a full row after configure, one pass at a time with no thread
// The includer defines report(), g_checks, check_int() and check_true().
#pragma once

#if defined(__unix__)
#include <sys/stat.h>
#include <unistd.h>

#include <time.h>

#include <climits>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "../native/pocket_status.hpp"

namespace status_tests {

using namespace ember::shell;
using ember::shell::bar::Readings;

inline uint32_t pk(uint32_t rgb) { return ((rgb >> 16) & 0xFFu) | (rgb & 0xFF00u) | ((rgb & 0xFFu) << 16) | 0xFF000000u; }

inline Readings rd(int bat, bool pow, int wifi, int hh, int mm, bool h12 = false, bool hot = false, bool busy = false, int pulse = 255) {
  Readings r;
  r.battery = bat; r.power = pow; r.wifi = wifi; r.hh = hh; r.mm = mm; r.h12 = h12; r.hot = hot; r.busy = busy; r.pulse = pulse;
  return r;
}

// ---- layout ----
struct Row { int w, h, sx, sy, bar_y, bar_h, under, cap; bool corner; };
inline void check_layout_table() {
  const Row rows[] = {
      {720, 720, 40, 104, 0, 104, 40, 16, false},   {640, 480, 80, 35, 0, 35, 13, 12, false}, {640, 640, 0, 64, 0, 64, 0, 14, false},
      {854, 480, 187, 35, 0, 35, 13, 12, false},    {960, 544, 240, 80, 0, 80, 32, 12, false}, {1024, 768, 112, 35, 0, 35, 13, 14, false},
      {1280, 800, 240, 58, 0, 58, 22, 16, false},   {1920, 1080, 400, 52, 0, 52, 20, 20, false}, {480, 320, 80, 32, 0, 32, 0, 12, false},
      {720, 1280, 40, 416, 288, 128, 288, 16, false}, {1280, 720, 240, 0, 0, 0, 0, 16, true},
  };
  for (const Row& r : rows) {
    const std::string tag = "status layout " + std::to_string(r.w) + "x" + std::to_string(r.h);
    ShellLayout L = layout_shell(Border::Handheld, r.w, r.h, false, true);
    check_true(tag + " bar", L.bar && L.mode == Mode::Handheld);
    check_int(tag + " corner", L.corner, r.corner);
    check_int(tag + " screen.x", L.screen.x, r.sx);
    check_int(tag + " screen.y", L.screen.y, r.sy);
    check_int(tag + " bar_y", L.bar_y, r.bar_y);
    check_int(tag + " bar_h", L.bar_h, r.bar_h);
    check_int(tag + " under", L.under, r.under);
    check_int(tag + " cap", L.cap, r.cap);
    check_int(tag + " stroke", L.stroke, std::max(2, (r.cap + 4) / 8));
    check_int(tag + " shell_w", L.shell_w, 0);
    check_true(tag + " no crop, no stripe", L.crop_y == INT_MAX && !L.stripe);
    check_int(tag + " picture is whole cells", L.screen.w == 160 * L.cells && L.screen.h == 144 * L.cells, 1);
    if (!r.corner) check_int(tag + " bar sits on the picture", L.screen.y, L.bar_y + L.bar_h);
    if (!r.corner) check_int(tag + " bezel under = window - picture", L.h - (L.screen.y + L.screen.h), r.under);
  }
  // 720x720: an even 40 px on three sides, the row is exactly the picture's width and centred at y = 52
  ShellLayout L = layout_shell(Border::Handheld, 720, 720, false, true);
  check_int("720 row x0", L.row.x0, 40); check_int("720 row x1", L.row.x1, 680);
  check_int("720 row centre", (L.row.y0 + L.row.y1) / 2, 52);
  check_int("720 row height cap+8", L.row.y1 - L.row.y0, 16 + 8);
  // 960x720: no room at all, today's layout
  ShellLayout N = layout_shell(Border::Handheld, 960, 720, false, true);
  ShellLayout O = layout_shell(Border::Handheld, 960, 720, false, false);
  check_true("960x720 has no bar", !N.bar && N.screen.x == O.screen.x && N.screen.y == O.screen.y && N.shell_w == O.shell_w);
}

inline bool same_layout(const ShellLayout& a, const ShellLayout& b) {
  return a.mode == b.mode && a.screen.x == b.screen.x && a.screen.y == b.screen.y && a.screen.w == b.screen.w && a.screen.h == b.screen.h &&
         a.shell_x == b.shell_x && a.shell_y == b.shell_y && a.shell_w == b.shell_w && a.shell_h == b.shell_h && a.crop_y == b.crop_y &&
         a.stripe == b.stripe && a.cells == b.cells && a.bar == b.bar;
}

inline void check_layout_sweep() {
  long bars = 0;
  for (int W = 200; W <= 2000; W += 37) {
    for (int H = 200; H <= 1400; H += 41) {
      const std::string tag = "status sweep " + std::to_string(W) + "x" + std::to_string(H);
      // off is today's layout; a requested full border, --fit and the bare layout never get the bar
      check_true(tag + " off default", same_layout(layout_shell(Border::Handheld, W, H, false), layout_shell(Border::Handheld, W, H, false, false)));
      check_true(tag + " full untouched", same_layout(layout_shell(Border::Full, W, H, false), layout_shell(Border::Full, W, H, false, true)));
      check_true(tag + " fit untouched", same_layout(layout_shell(Border::Handheld, W, H, true), layout_shell(Border::Handheld, W, H, true, true)));
      const ShellLayout L = layout_shell(Border::Handheld, W, H, false, true), T = layout_shell(Border::Handheld, W, H, false, false);
      if (!L.bar) { check_true(tag + " no bar is today", same_layout(L, T)); continue; }
      ++bars;
      const bool in = L.row.x0 >= 0 && L.row.y0 >= 0 && L.row.x1 <= W && L.row.y1 <= H && L.row.x0 < L.row.x1 && L.row.y0 < L.row.y1;
      check_true(tag + " row inside the window", in);
      const Rect& s = L.screen;
      check_true(tag + " picture inside the window", s.x >= 0 && s.y >= 0 && s.x + s.w <= W && s.y + s.h <= H && s.w == 160 * L.cells && s.h == 144 * L.cells);
      const bool apart = L.corner ? L.row.x0 >= s.x + s.w : L.row.y1 <= s.y;
      check_true(tag + " row clear of the picture", apart);
      check_true(tag + " cap even and >= 10", L.cap % 2 == 0 && L.cap >= 10 && L.stroke >= 2);
      if (!L.corner) check_true(tag + " bar fits the row", L.bar_h >= L.cap + 8 && L.bar_y >= 0 && L.bar_y + L.bar_h == s.y);
      check_true(tag + " same picture size as today", s.w == T.screen.w && s.h == T.screen.h);
    }
  }
  check_true("status sweep found bar layouts", bars > 200);
  // a pixel either side of each threshold: the bar needs 28 rows, the corner needs 11 caps of side margin
  for (int H = 440; H <= 460; ++H) {
    ShellLayout L = layout_shell(Border::Handheld, 640, H, false, true), T = layout_shell(Border::Handheld, 640, H, false, false);
    check_true("threshold 640x" + std::to_string(H), L.bar ? L.screen.y + L.screen.h <= H : same_layout(L, T));
  }
}

// ---- pixels ----
inline std::vector<uint32_t> canvas_for(const ShellLayout& L, const spec::Palette& pal, const Readings* r, const char* title, bool calm = false) {
  std::vector<uint32_t> buf((size_t)L.w * (size_t)L.h, 0xDEADBEEFu);
  Canvas cv = make_canvas(buf.data(), L.w, L.h);
  State st;
  draw_border(L, pal, st, cv);
  if (r) bar::render_row(L, pal, *r, title, cv, calm);
  return buf;
}

inline uint32_t row_fnv(const ShellLayout& L, const std::vector<uint32_t>& b) {
  uint32_t h = 2166136261u;
  for (int y = L.row.y0; y < L.row.y1; ++y)
    for (int x = L.row.x0; x < L.row.x1; ++x) {
      const uint32_t p = b[(size_t)y * L.w + x];
      h = (h ^ (p & 0xFFu)) * 16777619u; h = (h ^ ((p >> 8) & 0xFFu)) * 16777619u; h = (h ^ ((p >> 16) & 0xFFu)) * 16777619u;
    }
  return h;
}

inline bool outside_row_equal(const ShellLayout& L, const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
  for (int y = 0; y < L.h; ++y)
    for (int x = 0; x < L.w; ++x) {
      if (x >= L.row.x0 && x < L.row.x1 && y >= L.row.y0 && y < L.row.y1) continue;
      if (a[(size_t)y * L.w + x] != b[(size_t)y * L.w + x]) return false;
    }
  return true;
}

inline std::vector<std::pair<Readings, const char*>> state_list() {
  std::vector<std::pair<Readings, const char*>> v;
  v.push_back({rd(-1, false, -1, -1, 0), nullptr});                       // an empty reading: LED, wordmark, stripe
  v.push_back({rd(100, true, 3, 14, 32), nullptr});                        // full on the charger
  v.push_back({rd(100, false, 3, 14, 32), "MOSSKEEP"});
  v.push_back({rd(55, false, 3, 9, 59), "LAST EMBER"});
  v.push_back({rd(55, false, 3, 9, 59, false, false, true), "LAST EMBER"});   // one change at a time: the LED,
  v.push_back({rd(55, false, 2, 9, 59), "LAST EMBER"});                        // the Wi-Fi arcs,
  v.push_back({rd(55, false, 3, 9, 58), "LAST EMBER"});                        // the minute,
  v.push_back({rd(54, false, 3, 9, 59), "LAST EMBER"});                        // the battery fill
  v.push_back({rd(55, false, 3, 10, 0), "LAST EMBER"});                    // 9:59 -> 10:00 grows to the left only
  v.push_back({rd(35, true, 0, 0, 5, true), "PONG"});                      // 12-hour midnight, charging, Wi-Fi off
  v.push_back({rd(20, false, 3, 12, 0, true), "HOMEFIRE"});               // 20%: amber with the number
  v.push_back({rd(8, false, 0, 23, 59, false, true), "ROMI: THE CASTLE"});  // 10% or less, hot, Wi-Fi off
  v.push_back({rd(8, false, 0, 23, 59, false, true, false, 140), "ROMI: THE CASTLE"});   // the pulse's dimmest step
  v.push_back({rd(5, false, 3, 7, 7, false, false, true), "A VERY LONG GAME NAME THAT CANNOT POSSIBLY FIT BESIDE THE CLOCK AND THE ICONS"});   // saving
  v.push_back({rd(0, false, 2, 1, 1), "\x01\xC3\xA9 odd \t title"});     // empty battery, odd bytes
  v.push_back({rd(100, false, -1, 6, 30), ""});                            // no Wi-Fi slot
  v.push_back({rd(-1, false, 3, 18, 45, true), "x"});                      // no battery
  return v;
}

inline void check_row_pixels() {
  const std::vector<std::pair<Readings, const char*>> states = state_list();
  struct Win { int w, h; };
  for (const Win wn : {Win{720, 720}, Win{640, 480}, Win{480, 320}, Win{1280, 720}, Win{640, 640}, Win{854, 480}, Win{720, 1280}, Win{1920, 1080}}) {
    const ShellLayout L = layout_shell(Border::Handheld, wn.w, wn.h, false, true);
    const std::string wt = std::to_string(wn.w) + "x" + std::to_string(wn.h);
    check_true("row pixels " + wt + " bar", L.bar);
    for (const spec::Palette* pal : {&spec::kPaletteDark, &spec::kPaletteLight}) {
      if (pal == &spec::kPaletteLight && wn.w != 720 && wn.w != 480) continue;   // the light palette: the ANS13 size and the smallest
      const std::string tag = wt + (pal == &spec::kPaletteDark ? " dark" : " light");
      const std::vector<uint32_t> base = canvas_for(L, *pal, nullptr, nullptr);
      std::vector<std::vector<uint32_t>> full;
      for (const auto& s : states) {
        full.push_back(canvas_for(L, *pal, &s.first, s.second));
        check_true(tag + " paints only inside the row", outside_row_equal(L, base, full.back()));
        const Readings& q = s.first;
        if (!L.corner || q.hh >= 0 || q.battery >= 0 || q.wifi >= 0 || q.hot) check_true(tag + " the row is drawn", row_fnv(L, base) != row_fnv(L, full.back()));
      }
      // the base has no row: only the bezel colour in the row rect
      const uint32_t bz = pk(pal->bezel);
      bool flat = true;
      for (int y = L.row.y0; y < L.row.y1; ++y) for (int x = L.row.x0; x < L.row.x1; ++x) if (base[(size_t)y * L.w + x] != bz) flat = false;
      check_true(tag + " the bezel under the row is flat", flat);
      // redrawing a part equals a full redraw, for every ordered pair of states
      if (wn.w == 1920 || wn.w == 854) continue;   // the pair loop: the sizes that differ in cap, stroke or mode
      for (size_t i = 0; i < states.size(); ++i)
        for (size_t j = 0; j < states.size(); ++j) {
          std::vector<uint32_t> b = full[i];
          Canvas cv = make_canvas(b.data(), L.w, L.h);
          const IRect d = bar::row_dirty(L, states[i].first, states[i].second, states[j].first, states[j].second);
          if (d.x0 < d.x1) bar::redraw_rect(L, *pal, states[j].first, states[j].second, cv, d);
          ++g_checks;
          if (b != full[j]) report(tag + " partial redraw " + std::to_string(i) + "->" + std::to_string(j), "differs", "equal to a full redraw");
          if (i == j) check_true(tag + " no change, no redraw", d.x0 >= d.x1);
        }
    }
  }
  // calm: a steady colour, and the dirty rect ignores the pulse
  {
    const ShellLayout L = layout_shell(Border::Handheld, 720, 720, false, true);
    const Readings a = rd(8, false, 3, 12, 0, false, false, false, 255), b = rd(8, false, 3, 12, 0, false, false, false, 140);
    check_true("calm ignores the pulse", row_fnv(L, canvas_for(L, spec::kPaletteDark, &a, nullptr, true)) == row_fnv(L, canvas_for(L, spec::kPaletteDark, &b, nullptr, true)));
    const IRect d = bar::row_dirty(L, a, nullptr, b, nullptr, true);
    check_true("calm: a pulse step is not a change", d.x0 >= d.x1);
    const IRect e = bar::row_dirty(L, a, nullptr, b, nullptr, false);
    const IRect full = L.row;
    check_true("pulse: only the battery and its number are redrawn", e.x0 < e.x1 && e.x0 > full.x0 + 300 && e.x1 <= full.x1);
  }
  // the clock at midnight and noon
  {
    char t[8];
    bar::clock_text(rd(1, false, 0, 0, 0, true), t);   check_true("12h midnight", std::strcmp(t, "12:00") == 0);
    bar::clock_text(rd(1, false, 0, 12, 0, true), t);  check_true("12h noon", std::strcmp(t, "12:00") == 0);
    bar::clock_text(rd(1, false, 0, 13, 5, true), t);  check_true("12h 13:05", std::strcmp(t, "1:05") == 0);
    bar::clock_text(rd(1, false, 0, 0, 0, false), t);  check_true("24h midnight", std::strcmp(t, "00:00") == 0);
    bar::clock_text(rd(1, false, 0, 12, 0, false), t); check_true("24h noon", std::strcmp(t, "12:00") == 0);
    bar::clock_text(rd(1, false, 0, 9, 59, false), t); check_true("24h 09:59", std::strcmp(t, "09:59") == 0);
  }
  // title cuts: a stripe of at least 2 caps remains, "..." ends a cut title, an empty title is the wordmark
  {
    const ShellLayout L = layout_shell(Border::Handheld, 720, 720, false, true);
    const Readings r = rd(8, false, 3, 12, 30, false, true);
    const bar::RowGeom g = bar::make_geom(L, r, "A VERY LONG GAME NAME THAT CANNOT POSSIBLY FIT BESIDE THE CLOCK AND THE ICONS");
    const size_t n = std::strlen(g.title);
    check_true("long title ends with ...", n > 3 && std::strcmp(g.title + n - 3, "...") == 0);
    check_true("long title leaves a stripe of 2 caps", g.stripe_x1 - g.stripe_x0 >= 2 * L.cap);
    const bar::RowGeom e = bar::make_geom(L, r, "");
    check_true("empty title is the wordmark", e.wordmark);
    const bar::RowGeom s = bar::make_geom(L, r, "PONG");
    check_true("short title is kept", !s.wordmark && std::strcmp(s.title, "PONG") == 0);
  }
}

// The states of mock_states_2x.png as goldens: the FNV of the row rect at 720x720, dark and light.
struct RowGolden { const char* name; Readings r; const char* title; uint32_t dark, light; };
inline std::vector<RowGolden> row_goldens() {
  return {
      {"empty", rd(-1, false, -1, -1, 0), nullptr, 0x5b0df619, 0x54fba805},
      {"full charging", rd(100, true, 3, 14, 32), nullptr, 0xacb420db, 0x3cd2b554},
      {"half", rd(55, false, 3, 9, 59), "LAST EMBER", 0xfe285c4a, 0xb6beb0b3},
      {"20 percent 12h", rd(20, false, 3, 12, 0, true), "HOMEFIRE", 0x53f05c55, 0x75537aa7},
      {"low, no Wi-Fi, hot", rd(8, false, 0, 23, 59, false, true), "MOSSKEEP", 0x1046a7e8, 0xa2d81bf5},
      {"saving", rd(70, false, 3, 7, 7, false, false, true), "PONG", 0xd8c541c0, 0xbdd8208c},
  };
}

inline void check_row_goldens(bool print) {
  const ShellLayout L = layout_shell(Border::Handheld, 720, 720, false, true);
  for (const RowGolden& g : row_goldens()) {
    const uint32_t d = row_fnv(L, canvas_for(L, spec::kPaletteDark, &g.r, g.title));
    const uint32_t l = row_fnv(L, canvas_for(L, spec::kPaletteLight, &g.r, g.title));
    if (print) { std::printf("{\"%s\", ... 0x%08x, 0x%08x},\n", g.name, d, l); continue; }
    ++g_checks;
    if (d != g.dark) { char a[16], b[16]; std::snprintf(a, 16, "%08x", d); std::snprintf(b, 16, "%08x", g.dark); report(std::string("row golden dark ") + g.name, a, b); }
    ++g_checks;
    if (l != g.light) { char a[16], b[16]; std::snprintf(a, 16, "%08x", l); std::snprintf(b, 16, "%08x", g.light); report(std::string("row golden light ") + g.name, a, b); }
  }
}

// ---- sampler ----
struct Fs {
  std::string root;
  std::vector<std::string> files, dirs;
  Fs() {
    char tmpl[] = "/tmp/ember_status_test.XXXXXX";
    const char* d = mkdtemp(tmpl);
    root = d ? d : "";
    if (!root.empty()) dirs.push_back(root);
  }
  ~Fs() {   // non-recursive: exactly the files and directories this object made
    for (const std::string& f : files) ::unlink(f.c_str());
    for (auto it = dirs.rbegin(); it != dirs.rend(); ++it) ::rmdir(it->c_str());
  }
  void mk(const std::string& rel) {
    std::string cur = root;
    size_t i = 0;
    while (i < rel.size()) {
      size_t j = rel.find('/', i);
      if (j == std::string::npos) j = rel.size();
      cur += "/" + rel.substr(i, j - i);
      if (::mkdir(cur.c_str(), 0755) == 0) dirs.push_back(cur);
      i = j + 1;
    }
  }
  void put(const std::string& rel, const std::string& text) {
    const size_t slash = rel.rfind('/');
    if (slash != std::string::npos) mk(rel.substr(0, slash));
    const std::string p = root + "/" + rel;
    FILE* f = std::fopen(p.c_str(), "wb");
    if (!f) return;
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    if (std::find(files.begin(), files.end(), p) == files.end()) files.push_back(p);
  }
  void drop(const std::string& rel) {   // remove one file or one empty directory
    const std::string p = root + "/" + rel;
    ::unlink(p.c_str());
    ::rmdir(p.c_str());
  }
};

inline void check_sampler() {
  using ember::pocket::StatusSampler;
  const std::string P = "sys/class/power_supply/", N = "sys/class/net/", T = "sys/class/thermal/";
  const time_t wall = 1800000000;
  {  // charging
    Fs fs; fs.put(P + "battery/type", "Battery\n"); fs.put(P + "battery/capacity", "55\n"); fs.put(P + "battery/status", "Charging\n");
    StatusSampler s(fs.root, false);
    const Readings& r = s.poll(0, wall, true);
    check_int("sampler charging battery", r.battery, 55); check_true("sampler charging power", r.power);
    check_int("sampler no wifi slot", r.wifi, -1);
    check_int("sampler no clock hides it", r.hh, -1);
  }
  {  // the ANS13 today: 100, Full, ac online 1
    Fs fs; fs.put(P + "battery/type", "Battery\n"); fs.put(P + "battery/capacity", "100\n"); fs.put(P + "battery/status", "Full\n");
    fs.put(P + "ac/type", "Mains\n"); fs.put(P + "ac/online", "1\n");
    StatusSampler s(fs.root, false);
    const Readings& r = s.poll(0, wall, true);
    check_int("sampler full battery", r.battery, 100); check_true("sampler full on ac", r.power);
  }
  {  // low, discharging, ac offline
    Fs fs; fs.put(P + "battery/type", "Battery\n"); fs.put(P + "battery/capacity", "8\n"); fs.put(P + "battery/status", "Discharging\n");
    fs.put(P + "ac/type", "Mains\n"); fs.put(P + "ac/online", "0\n");
    StatusSampler s(fs.root, false);
    const Readings& r = s.poll(0, wall, true);
    check_int("sampler low battery", r.battery, 8); check_true("sampler low not charging", !r.power);
  }
  {  // no battery at all (a PC); an empty root
    Fs fs; fs.mk(P + "ac"); fs.put(P + "ac/type", "Mains\n"); fs.put(P + "ac/online", "1\n");
    StatusSampler s(fs.root, false);
    const Readings& r = s.poll(0, wall, true);
    check_int("sampler no battery", r.battery, -1);
    Fs empty; StatusSampler e(empty.root, false);
    const Readings& q = e.poll(0, wall, true);
    check_true("sampler empty root", q.battery == -1 && q.wifi == -1 && !q.power && !q.hot && q.hh == -1);
  }
  {  // a gamepad's battery (scope Device) is skipped; the real one is found
    Fs fs; fs.put(P + "a_gamepad/type", "Battery\n"); fs.put(P + "a_gamepad/scope", "Device\n"); fs.put(P + "a_gamepad/capacity", "12\n");
    fs.put(P + "battery/type", "Battery\n"); fs.put(P + "battery/capacity", "77\n");
    StatusSampler s(fs.root, false);
    check_int("sampler skips a gamepad battery", s.poll(0, wall, true).battery, 77);
    Fs only; only.put(P + "pad/type", "Battery\n"); only.put(P + "pad/scope", "Device\n"); only.put(P + "pad/capacity", "12\n");
    StatusSampler o(only.root, false);
    check_int("sampler gamepad only is no battery", o.poll(0, wall, true).battery, -1);
  }
  {  // no type file: a name starting with bat; no capacity: energy, then charge
    Fs fs; fs.put(P + "BAT0/energy_now", "50\n"); fs.put(P + "BAT0/energy_full", "200\n");
    StatusSampler s(fs.root, false);
    check_int("sampler energy_now/energy_full", s.poll(0, wall, true).battery, 25);
    Fs c; c.put(P + "bat1/charge_now", "3000\n"); c.put(P + "bat1/charge_full", "4000\n");
    StatusSampler s2(c.root, false);
    check_int("sampler charge_now/charge_full", s2.poll(0, wall, true).battery, 75);
    Fs z; z.put(P + "bat1/charge_now", "3000\n"); z.put(P + "bat1/charge_full", "0\n");
    StatusSampler s3(z.root, false);
    check_int("sampler zero full is no value", s3.poll(0, wall, true).battery, -1);
  }
  {  // clamping, empty and garbage files: the last good value is kept for 3 reads, then it is missing
    Fs fs; fs.put(P + "battery/type", "Battery\n"); fs.put(P + "battery/capacity", "150\n");
    StatusSampler s(fs.root, false);
    check_int("sampler clamps high", s.poll(0, wall, true).battery, 100);
    fs.put(P + "battery/capacity", "-5\n");
    check_int("sampler clamps low", s.poll(1, wall, true).battery, 0);
    fs.put(P + "battery/capacity", "42\n");
    check_int("sampler 42", s.poll(2, wall, true).battery, 42);
    fs.put(P + "battery/capacity", "");
    check_int("sampler empty file keeps (1)", s.poll(3, wall, true).battery, 42);
    fs.put(P + "battery/capacity", "abc\n");
    check_int("sampler garbage keeps (2)", s.poll(4, wall, true).battery, 42);
    fs.put(P + "battery/capacity", "4 2\n");
    check_int("sampler odd keeps (3)", s.poll(5, wall, true).battery, 42);
    check_int("sampler then missing", s.poll(6, wall, true).battery, -1);
    fs.put(P + "battery/capacity", "30\n");
    check_int("sampler recovers", s.poll(7, wall, true).battery, 30);
    fs.put(P + "battery/capacity", "99999999999999999999999\n");
    check_int("sampler a huge number is garbage", s.poll(8, wall, true).battery, 30);   // kept: one bad read
  }
  {  // polling at the right rates: nothing is re-read before it is due
    Fs fs; fs.put(P + "battery/type", "Battery\n"); fs.put(P + "battery/capacity", "60\n");
    StatusSampler s(fs.root, false);
    check_int("rate first", s.poll(0, wall).battery, 60);
    fs.put(P + "battery/capacity", "59\n");
    check_int("rate before 60 s", s.poll(59000, wall).battery, 60);
    check_int("rate at 60 s", s.poll(60000, wall).battery, 59);
    // a charger change reads the battery at once
    fs.put(P + "battery/capacity", "58\n"); fs.put(P + "ac/type", "Mains\n"); fs.put(P + "ac/online", "1\n");
    const Readings& r = s.poll(65000, wall);
    check_true("rate: charger change is seen at the next 5 s poll", r.power && r.battery == 58);
  }
  {  // Wi-Fi: up, down, vanishing, renamed, never seen, the Market slot, an unknown state with a carrier
    Fs fs; fs.put(N + "wlan0/operstate", "up\n"); fs.mk(N + "wlan0/phy80211"); fs.put(N + "eth0/operstate", "up\n");
    StatusSampler s(fs.root, false);
    check_int("wifi up", s.poll(0, wall, true).wifi, 3);
    fs.put(N + "wlan0/operstate", "down\n");
    check_int("wifi down", s.poll(1, wall, true).wifi, 0);
    fs.put(N + "wlan0/operstate", "unknown\n");
    check_int("wifi unknown without carrier", s.poll(2, wall, true).wifi, 0);
    fs.put(N + "wlan0/carrier", "1\n");
    check_int("wifi unknown with carrier", s.poll(3, wall, true).wifi, 3);
    fs.drop(N + "wlan0/operstate"); fs.drop(N + "wlan0/carrier"); fs.drop(N + "wlan0/phy80211"); fs.drop(N + "wlan0");
    check_int("wifi vanished dongle shows off", s.poll(4, wall, true).wifi, 0);
    fs.put(N + "wlx00aa/operstate", "up\n"); fs.mk(N + "wlx00aa/wireless");
    check_int("wifi comes back under another name", s.poll(5, wall, true).wifi, 3);
    Fs none; none.put(N + "eth0/operstate", "up\n");
    StatusSampler n(none.root, false);
    check_int("wifi: ethernet is not Wi-Fi, no slot", n.poll(0, wall, true).wifi, -1);
    StatusSampler m(none.root, true);
    check_int("wifi: the Market makes a slot", m.poll(0, wall, true).wifi, 0);
  }
  {  // temperature: cpu zone preferred, hysteresis 80 / 75
    Fs fs; fs.put(T + "thermal_zone0/type", "gpu\n"); fs.put(T + "thermal_zone0/temp", "40000\n");
    fs.put(T + "thermal_zone1/type", "cpu-thermal\n"); fs.put(T + "thermal_zone1/temp", "82000\n");
    StatusSampler s(fs.root, false);
    check_true("hot at 82", s.poll(0, wall, true).hot);
    fs.put(T + "thermal_zone1/temp", "77000\n");
    check_true("hot stays at 77", s.poll(1, wall, true).hot);
    fs.put(T + "thermal_zone1/temp", "74999\n");
    check_true("not hot below 75", !s.poll(2, wall, true).hot);
    fs.put(T + "thermal_zone1/temp", "79999\n");
    check_true("still not hot at 79.9", !s.poll(3, wall, true).hot);
    fs.put(T + "thermal_zone1/temp", "garbage\n");
    check_true("garbage temperature is not hot", !s.poll(4, wall, true).hot);
  }
  {  // the clock: a fake root's DIR/clock
    Fs fs;
    StatusSampler s(fs.root, false);
    check_int("clock unset", s.poll(0, wall, true).hh, -1);
    fs.put("clock", "14:32\n");
    { const Readings& r = s.poll(1, wall, true); check_true("clock 14:32", r.hh == 14 && r.mm == 32 && !r.h12); }
    fs.put("clock", "2:32 12\n");
    { const Readings& r = s.poll(2, wall, true); check_true("clock 2:32 12", r.hh == 2 && r.mm == 32 && r.h12); }
    fs.put("clock", "0:00\n");
    { const Readings& r = s.poll(3, wall, true); check_true("clock midnight", r.hh == 0 && r.mm == 0); }
    fs.put("clock", "25:99\n");
    check_int("clock garbage hidden", s.poll(4, wall, true).hh, -1);
    fs.put("clock", "12:0x\n");
    check_int("clock odd hidden", s.poll(5, wall, true).hh, -1);
  }
  {  // the real clock: an unset system clock (before 2024) hides it; EMBER_POCKET_CLOCK picks 12 or 24 hours
    ::setenv("EMBER_POCKET_CLOCK", "12", 1);
    StatusSampler s("", false);
    check_int("real clock before 2024 is hidden", s.poll(0, (time_t)86400 * 365, true).hh, -1);
    const Readings& r = s.poll(1, wall, true);
    check_true("real clock is set after 2024", r.hh >= 0 && r.hh < 24 && r.mm >= 0 && r.mm < 60);
    check_true("EMBER_POCKET_CLOCK=12", r.h12);
    ::unsetenv("EMBER_POCKET_CLOCK");
  }
  // the pulse
  {
    using ember::pocket::status_pulse_alpha;
    check_int("pulse: above 10% is steady", status_pulse_alpha(rd(11, false, 0, 0, 0), 1000, false), 255);
    check_int("pulse: charging is steady", status_pulse_alpha(rd(5, true, 0, 0, 0), 1000, false), 255);
    check_int("pulse: calm is steady", status_pulse_alpha(rd(5, false, 0, 0, 0), 1000, true), 255);
    check_int("pulse: top", status_pulse_alpha(rd(5, false, 0, 0, 0), 0, false), 255);
    check_int("pulse: bottom (55%)", status_pulse_alpha(rd(5, false, 0, 0, 0), 2000, false), 140);
    check_int("pulse: back at 4 s", status_pulse_alpha(rd(5, false, 0, 0, 0), 4000, false), 255);
    check_int("pulse: 8 steps a second", status_pulse_alpha(rd(5, false, 0, 0, 0), 130, false), status_pulse_alpha(rd(5, false, 0, 0, 0), 249, false));
  }
}

// The code never reads an interface address or a network name: no such path in the sampler.
inline void check_privacy(const std::string& repo) {
  std::ifstream f(repo + "/console/native/pocket_status.hpp", std::ios::binary);
  std::stringstream ss; ss << f.rdbuf();
  const std::string t = ss.str();
  check_true("status header readable", t.size() > 1000);
  for (const char* bad : {"\"address\"", "\"ssid\"", "\"bssid\"", "address\"", "iwconfig", "popen", "system(", "fork("}) {
    ++g_checks;
    if (t.find(bad) != std::string::npos) report(std::string("privacy: pocket_status.hpp mentions ") + bad, "found", "absent");
  }
}

// ---- the worker (one pass at a time on this thread: no std::thread, so this target stays linkable in the old-glibc cross build;
//      the real thread is exercised end to end by test_headless.sh and test_display_gl.sh) ----
inline void sleep_ms(int ms) {
  struct timespec ts;
  ts.tv_sec = ms / 1000; ts.tv_nsec = (long)(ms % 1000) * 1000000L;
  nanosleep(&ts, nullptr);
}

inline void check_worker() {
  const std::string P = "sys/class/power_supply/", N = "sys/class/net/";
  Fs fs;
  fs.put(P + "battery/type", "Battery\n"); fs.put(P + "battery/capacity", "100\n"); fs.put(P + "battery/status", "Full\n");
  fs.put(P + "ac/type", "Mains\n"); fs.put(P + "ac/online", "1\n");
  fs.put(N + "wlan0/operstate", "up\n"); fs.mk(N + "wlan0/phy80211"); fs.put("clock", "14:32\n");
  const ShellLayout L = layout_shell(Border::Handheld, 720, 720, false, true);
  const spec::Palette& pal = spec::kPaletteDark;
  ember::pocket::StatusBar bar(fs.root, false, false);
  bar.configure(L, pal, 720, 720);
  bar.set_title("MOSSKEEP");
  const uint64_t g_start = bar.generation();
  check_true("worker pass 1 runs", bar.pump_for_test(true));
  check_true("worker publishes the first row", bar.generation() > g_start);
  std::vector<uint32_t> win((size_t)720 * 720, pk(pal.bezel));
  IRect d;
  check_true("take returns the whole row first", bar.take(win.data(), 720, 720, d) && d.x0 == L.row.x0 && d.x1 == L.row.x1 && d.y0 == L.row.y0 && d.y1 == L.row.y1);
  const Readings r1 = rd(100, true, 3, 14, 32);
  {
    std::vector<uint32_t> ref = canvas_for(L, pal, &r1, "MOSSKEEP");
    check_true("the worker's copy equals a render of the same state", row_fnv(L, win) == row_fnv(L, ref));
    std::vector<uint32_t> got = canvas_for(L, pal, nullptr, nullptr);
    Canvas cv = make_canvas(got.data(), 720, 720);
    bar.render_into(cv);
    check_true("render_into after the worker = a render of the same state", row_fnv(L, got) == row_fnv(L, ref));
  }
  // nothing changed: no new generation, nothing to take
  const uint64_t g0 = bar.generation();
  for (int i = 0; i < 5; ++i) bar.pump_for_test(false);
  check_int("no redraw when nothing changed", (long long)(bar.generation() - g0), 0);
  check_true("no take when nothing changed", !bar.take(win.data(), 720, 720, d));
  // a new minute and a save: the time and the LED change, and only they are copied
  fs.put("clock", "14:33\n");
  bar.note_save();
  bar.pump_for_test(false);
  check_true("worker publishes the new minute", bar.generation() > g0);
  check_true("the copied rect stops before the Wi-Fi and the battery", bar.take(win.data(), 720, 720, d) && d.x0 >= L.row.x0 && d.x1 < L.row.x1 - 60);
  const Readings r2 = rd(100, true, 3, 14, 33, false, false, true);
  check_true("the copied rect equals a render of the new state", row_fnv(L, win) == row_fnv(L, canvas_for(L, pal, &r2, "MOSSKEEP")));
  // the LED goes back after its second
  sleep_ms(1100);
  const uint64_t g1 = bar.generation();
  bar.pump_for_test(false);
  check_true("the LED returns to ember orange", bar.generation() > g1);
  while (bar.take(win.data(), 720, 720, d)) {}
  const Readings r3 = rd(100, true, 3, 14, 33);
  check_true("the row after the LED returns", row_fnv(L, win) == row_fnv(L, canvas_for(L, pal, &r3, "MOSSKEEP")));
  // a title change
  const uint64_t g2 = bar.generation();
  bar.set_title("PONG");
  bar.pump_for_test(false);
  check_true("title change publishes", bar.generation() > g2);
  while (bar.take(win.data(), 720, 720, d)) {}
  check_true("title change redraws the row", row_fnv(L, win) == row_fnv(L, canvas_for(L, pal, &r3, "PONG")));
  // a frozen LED (the window dump)
  bar.freeze_busy();
  const uint64_t g3 = bar.generation();
  bar.note_save();
  bar.pump_for_test(false);
  check_int("a frozen LED ignores a save", (long long)(bar.generation() - g3), 0);
  // sync copies the whole row
  std::vector<uint32_t> win2((size_t)720 * 720, 0u);
  check_true("sync copies the row rect", bar.sync(win2.data(), 720, 720, d) && row_fnv(L, win2) == row_fnv(L, win));
  // a stopped bar is harmless
  bar.stop();
  bar.note_save();
}

inline void run_all(const std::string& repo, bool print_goldens) {
  if (print_goldens) { check_row_goldens(true); return; }
  check_layout_table();
  check_layout_sweep();
  check_row_pixels();
  check_row_goldens(false);
  check_sampler();
  check_privacy(repo);
}

}  // namespace status_tests
#endif  // __unix__
