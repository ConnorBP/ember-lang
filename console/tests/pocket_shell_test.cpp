// pocket_shell_test --repo DIR: console/shell/shell_layout.hpp against the JS oracle's vectors
// (console/tests/shell_layout_vectors.json), plus the PointerSet and helper cases, then shell_raster.hpp (art invariants, border FNV goldens).
// --emit-ppm DIR writes border_*.ppm / compose_*.ppm for a visual check. Prints "pocket_shell_test: PASS (<n> checks)".
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "shell_layout.hpp"
#include "shell_raster.hpp"

using namespace ember::shell;

static int g_checks = 0;
static int g_fails = 0;

static void report(const std::string& what, const std::string& got, const std::string& want) {
  ++g_fails;
  if (g_fails <= 40) std::fprintf(stderr, "FAIL %s: got %s, expected %s\n", what.c_str(), got.c_str(), want.c_str());
}
static void check_int(const std::string& what, long long got, long long want) {
  ++g_checks;
  if (got != want) report(what, std::to_string(got), std::to_string(want));
}
static void check_true(const std::string& what, bool ok) {
  ++g_checks;
  if (!ok) report(what, "false", "true");
}

// ---- a small JSON reader: objects, arrays, strings (with simple escapes), integers; tolerates CRLF and any whitespace ----
struct J {
  enum Type { Null, Num, Str, Arr, Obj } type = Null;
  long long num = 0;
  std::string str;
  std::vector<J> arr;
  std::vector<std::pair<std::string, J>> obj;
  const J* get(const char* k) const {
    for (const auto& kv : obj) if (kv.first == k) return &kv.second;
    return nullptr;
  }
};

struct Parser {
  const std::string& s;
  size_t i = 0;
  bool bad = false;
  explicit Parser(const std::string& t) : s(t) {}
  unsigned ch() const { return i < s.size() ? (unsigned char)s[i] : 0u; }
  void ws() { while (i < s.size() && (ch() == ' ' || ch() == '\t' || ch() == '\r' || ch() == '\n')) ++i; }
  std::string str_lit() {
    std::string o;
    ++i;  // opening quote
    while (i < s.size() && ch() != '"') {
      if (ch() == '\\' && i + 1 < s.size()) {
        ++i;
        unsigned c = ch();
        o += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : (char)c;
      } else {
        o += (char)ch();
      }
      ++i;
    }
    if (i >= s.size()) bad = true;
    ++i;
    return o;
  }
  J value() {
    J v;
    ws();
    unsigned c = ch();
    if (c == '{') {
      v.type = J::Obj;
      ++i; ws();
      if (ch() == '}') { ++i; return v; }
      for (;;) {
        ws();
        if (ch() != '"') { bad = true; return v; }
        std::string k = str_lit();
        ws();
        if (ch() != ':') { bad = true; return v; }
        ++i;
        v.obj.emplace_back(k, value());
        ws();
        if (ch() == ',') { ++i; continue; }
        if (ch() == '}') { ++i; return v; }
        bad = true; return v;
      }
    }
    if (c == '[') {
      v.type = J::Arr;
      ++i; ws();
      if (ch() == ']') { ++i; return v; }
      for (;;) {
        v.arr.push_back(value());
        ws();
        if (ch() == ',') { ++i; continue; }
        if (ch() == ']') { ++i; return v; }
        bad = true; return v;
      }
    }
    if (c == '"') { v.type = J::Str; v.str = str_lit(); return v; }
    if (c == '-' || (c >= '0' && c <= '9')) {
      bool neg = c == '-';
      if (neg) ++i;
      long long n = 0;
      while (ch() >= '0' && ch() <= '9') { n = n * 10 + (long long)(ch() - '0'); ++i; }
      v.type = J::Num; v.num = neg ? -n : n;
      return v;
    }
    bad = true;
    return v;
  }
};

static long long num_of(const J& o, const char* k) { const J* v = o.get(k); return v ? v->num : LLONG_MIN; }

static const char* mode_name(Mode m) { return m == Mode::Full ? "full" : m == Mode::Handheld ? "handheld" : "bare"; }

static char hit_char(const ShellLayout& L, int x, int y) {
  Target t = hit_target(L, x, y);
  switch (t) {
    case Target::None: return '.';
    case Target::Dpad: return (char)('a' + target_bits(L, t, x, y));
    case Target::A: return 'A';
    case Target::B: return 'B';
    case Target::X: return 'X';
    case Target::Y: return 'Y';
    case Target::L1: return '1';
    case Target::L2: return '2';
    case Target::R1: return '3';
    case Target::R2: return '4';
    case Target::L3: return '5';
    case Target::R3: return '6';
    case Target::StickL: return 'L';
    case Target::StickR: return 'R';
    case Target::Start: return 'S';
    case Target::Select: return 'E';
    case Target::Menu: return 'M';
    case Target::Hints: return 'H';
  }
  return '?';
}

static void check_layouts(const J& root) {
  const J* rows = root.get("layouts");
  check_true("layouts present", rows && rows->type == J::Arr && !rows->arr.empty());
  if (!rows) return;
  for (const J& r : rows->arr) {
    const J* b = r.get("border");
    Border border = b && b->str == "full" ? Border::Full : Border::Handheld;
    int w = (int)num_of(r, "w"), h = (int)num_of(r, "h"), fit = (int)num_of(r, "fit");
    ShellLayout L = layout_shell(border, w, h, fit != 0);
    std::string tag = std::string("layout ") + (b ? b->str : "?") + " " + std::to_string(w) + "x" + std::to_string(h) + (fit ? " fit" : "");
    const J* m = r.get("mode");
    ++g_checks;
    if (!m || m->str != mode_name(L.mode)) report(tag + " mode", mode_name(L.mode), m ? m->str : "?");
    check_int(tag + " cells", L.cells, num_of(r, "cells"));
    const J* sc = r.get("screen");
    const J* sh = r.get("shell");
    const J* wb = r.get("web");
    const J* ct = r.get("controls");
    if (sc && sc->arr.size() == 4) {
      check_int(tag + " screen.x", L.screen.x, sc->arr[0].num);
      check_int(tag + " screen.y", L.screen.y, sc->arr[1].num);
      check_int(tag + " screen.w", L.screen.w, sc->arr[2].num);
      check_int(tag + " screen.h", L.screen.h, sc->arr[3].num);
    } else check_true(tag + " screen row", false);
    if (sh && sh->arr.size() == 3) {
      check_int(tag + " shell.x", L.shell_x, sh->arr[0].num);
      check_int(tag + " shell.y", L.shell_y, sh->arr[1].num);
      check_int(tag + " shell.w", L.shell_w, sh->arr[2].num);
    } else check_true(tag + " shell row", false);
    long long crop = num_of(r, "crop_y");
    check_int(tag + " crop_y", L.crop_y == INT_MAX ? -1 : L.crop_y, crop);
    check_int(tag + " stripe", L.stripe ? 1 : 0, num_of(r, "stripe"));
    if (wb && wb->arr.size() == 3) {
      check_int(tag + " web.cells", L.web.cells, wb->arr[0].num);
      check_int(tag + " web.screenW", L.web.screen_w, wb->arr[1].num);
      check_int(tag + " web.shellW", L.web.shell_w, wb->arr[2].num);
    } else check_true(tag + " web row", false);
    if (ct && ct->arr.size() == 4) {
      check_int(tag + " controls.x0", L.controls.x0, ct->arr[0].num);
      check_int(tag + " controls.y0", L.controls.y0, ct->arr[1].num);
      check_int(tag + " controls.x1", L.controls.x1, ct->arr[2].num);
      check_int(tag + " controls.y1", L.controls.y1, ct->arr[3].num);
    } else check_true(tag + " controls row", false);
  }
}

static void check_sweeps(const J& root) {
  const J* sw = root.get("sweeps");
  check_true("sweeps present", sw && sw->type == J::Arr && !sw->arr.empty());
  if (!sw) return;
  for (const J& s : sw->arr) {
    const J* cells = s.get("cells");
    if (!cells) { check_true("sweep cells", false); continue; }
    bool fixed_h = s.get("h") != nullptr;
    long long fixed = fixed_h ? num_of(s, "h") : num_of(s, "w");
    long long lo = fixed_h ? num_of(s, "w0") : num_of(s, "h0");
    long long hi = fixed_h ? num_of(s, "w1") : num_of(s, "h1");
    check_int("sweep length", (long long)cells->str.size(), hi - lo + 1);
    for (size_t k = 0; k < cells->str.size(); ++k) {
      int w = fixed_h ? (int)(lo + (long long)k) : (int)fixed;
      int h = fixed_h ? (int)fixed : (int)(lo + (long long)k);
      WebFit f = fit_shell(w - 24, h - 24);
      int want = (unsigned char)cells->str[k] - '0';
      ++g_checks;
      if ((f.ok() ? f.cells : 0) != want) report("sweep " + std::to_string(w) + "x" + std::to_string(h), std::to_string(f.ok() ? f.cells : 0), std::to_string(want));
    }
  }
}

static void check_hits(const J& root) {
  const J* hs = root.get("hits");
  check_true("hits present", hs && hs->type == J::Arr && !hs->arr.empty());
  if (!hs) return;
  for (const J& m : hs->arr) {
    int w = (int)num_of(m, "w"), h = (int)num_of(m, "h"), stride = (int)num_of(m, "stride");
    int x0 = (int)num_of(m, "x0"), y0 = (int)num_of(m, "y0");
    ShellLayout L = layout_shell(Border::Full, w, h, false);
    check_true("hits layout is full", L.mode == Mode::Full);
    const J* rows = m.get("rows");
    if (!rows) { check_true("hits rows", false); continue; }
    for (size_t r = 0; r < rows->arr.size(); ++r) {
      const std::string& row = rows->arr[r].str;
      int y = y0 + (int)r * stride;
      for (size_t c = 0; c < row.size(); ++c) {
        int x = x0 + (int)c * stride;
        char got = hit_char(L, x, y);
        ++g_checks;
        if (got != row[c]) report("hit " + std::to_string(w) + "x" + std::to_string(h) + " at " + std::to_string(x) + "," + std::to_string(y), std::string(1, got), std::string(1, row[c]));
      }
    }
  }
}

static void check_pointers() {
  // full 1080x1920: control centres from the worked table (window px)
  ShellLayout L = layout_shell(Border::Full, 1080, 1920, false);
  check_true("pointer layout full", L.mode == Mode::Full);
  check_true("centre A", hit_target(L, 927, 1363) == Target::A);
  check_true("centre B", hit_target(L, 745, 1454) == Target::B);
  check_true("centre START", hit_target(L, 555, 1346) == Target::Start);
  check_true("centre SELECT", hit_target(L, 510, 1488) == Target::Select);
  check_true("centre MENU", hit_target(L, 894, 1234) == Target::Menu);
  check_true("centre hints", hit_target(L, 145, 1234) == Target::Hints);
  check_true("centre d-pad", hit_target(L, 262, 1436) == Target::Dpad);
  check_int("d-pad centre bits", target_bits(L, Target::Dpad, 262, 1436), 0);
  check_int("d-pad left arm bits", target_bits(L, Target::Dpad, 125, 1436), 1);
  check_int("d-pad right arm bits", target_bits(L, Target::Dpad, 400, 1436), 2);
  check_int("d-pad up arm bits", target_bits(L, Target::Dpad, 262, 1290), 4);
  check_int("d-pad down arm bits", target_bits(L, Target::Dpad, 262, 1585), 8);
  check_int("d-pad up arm, a little to the right: up only", target_bits(L, Target::Dpad, 310, 1320), 4);
  check_int("d-pad up-left bits", target_bits(L, Target::Dpad, 110, 1285), 5);

  {  // a mouse press on A latches 16
    PointerSet ps;
    check_true("down on A is not a hints toggle", !ps.down(L, -1, 927, 1363));
    check_int("mouse A game_bits", ps.game_bits(), 16);
    check_int("mouse A latch", ps.take_latched(), 16);
    check_int("latch cleared", ps.take_latched(), 0);
    check_int("mouse A with key Left", 1 | ps.game_bits(), 17);
    ps.up(-1);
    check_int("up clears", ps.game_bits(), 0);
    check_int("count after up", ps.count(), 0);
  }
  {  // two fingers: A and the d-pad left arm
    PointerSet ps;
    ps.down(L, 1, 927, 1363);
    ps.down(L, 2, 125, 1436);
    check_int("two fingers game_bits", ps.game_bits(), 17);
    check_int("two fingers latch", ps.take_latched(), 17);
    ps.up(1);
    check_int("one finger left", ps.game_bits(), 1);
  }
  {  // d-pad drag latches only the new bits
    PointerSet ps;
    ps.down(L, 7, 262, 1436);
    check_int("drag start bits", ps.game_bits(), 0);
    check_int("drag start latch", ps.take_latched(), 0);
    ps.move(L, 7, 125, 1436);
    check_int("drag left bits", ps.game_bits(), 1);
    check_int("drag left latch", ps.take_latched(), 1);
    ps.move(L, 7, 110, 1285);
    check_int("drag up-left bits", ps.game_bits(), 5);
    check_int("drag up-left latch only up", ps.take_latched(), 4);
    ps.move(L, 7, 125, 1436);
    check_int("drag back bits", ps.game_bits(), 1);
    check_int("drag back latch", ps.take_latched(), 0);
    ps.move(L, 7, -50, 1436);  // off the window, still captured
    check_int("drag off the window keeps left", ps.game_bits(), 1);
    ps.up(7);
    check_int("drag up", ps.game_bits(), 0);
  }
  {  // MENU
    PointerSet ps;
    ps.down(L, -1, 894, 1234);
    check_true("menu_held", ps.menu_held());
    check_int("menu game_bits", ps.game_bits(), 0);
    check_int("menu latch", ps.take_latched(), 0);
    ps.up(-1);
    check_true("menu released", !ps.menu_held());
  }
  {  // hints, clear, duplicates, unknown ids, capacity
    PointerSet ps;
    check_true("down on hints returns true", ps.down(L, -1, 145, 1234));
    check_int("hints stores nothing", ps.count(), 0);
    ps.down(L, 1, 927, 1363);
    ps.down(L, 2, 745, 1454);
    ps.clear();
    check_int("clear empties", ps.count(), 0);
    check_int("clear game_bits", ps.game_bits(), 0);
    check_int("clear latch", ps.take_latched(), 0);

    ps.down(L, 1, 927, 1363);
    ps.down(L, 1, 745, 1454);  // same id: replaces
    check_int("duplicate id keeps one entry", ps.count(), 1);
    check_int("duplicate id now B", ps.game_bits(), 32);
    ps.up(99);
    check_int("up for unknown id is a no-op", ps.count(), 1);
    ps.clear();

    for (int id = 0; id < 11; ++id) ps.down(L, id, 927, 1363);
    check_int("11th pointer ignored", ps.count(), PointerSet::kMax);
    ps.up(10);
    check_int("up for the ignored pointer is a no-op", ps.count(), PointerSet::kMax);
    ps.clear();

    ps.down(L, 5, 20, 20);  // None
    ps.move(L, 5, 927, 1363);
    check_int("down on None then move onto A does not press", ps.game_bits(), 0);
    check_int("no latch either", ps.take_latched(), 0);

    ps.down(L, 6, 927, 1363);
    ps.take_latched();
    ps.move(L, 6, 745, 1454);  // slides off A onto B: A stays
    check_int("pointer captured on A that slides keeps A", ps.game_bits(), 16);
    check_int("sliding latches nothing", ps.take_latched(), 0);
  }

  // hit_target outside the window or the shell
  check_true("hit (-1,-1) none", hit_target(L, -1, -1) == Target::None);
  check_true("hit (W,H) none", hit_target(L, L.w, L.h) == Target::None);
  check_true("hit (INT_MAX/2,0) none", hit_target(L, INT_MAX / 2, 0) == Target::None);
  check_true("hit (INT_MIN/2,INT_MIN/2) none", hit_target(L, INT_MIN / 2, INT_MIN / 2) == Target::None);
  ShellLayout hh = layout_shell(Border::Handheld, 640, 480, false);
  check_true("handheld ignores pointers", hit_target(hh, 320, 240) == Target::None);
}

static void check_full_window() {
  for (int k = 2; k <= 8; ++k) {
    WindowSize ws = full_window_for_scale(k);
    ShellLayout L = layout_shell(Border::Full, ws.w, ws.h, false);
    check_true("full_window k=" + std::to_string(k) + " is full", L.mode == Mode::Full);
    check_int("full_window cells k=" + std::to_string(k), L.cells, k);
    ShellLayout a = layout_shell(Border::Full, ws.w - 1, ws.h, false);
    ShellLayout b = layout_shell(Border::Full, ws.w, ws.h - 1, false);
    if (k == 2) {
      check_true("k=2 one px less in W falls back", a.mode != Mode::Full);
      check_true("k=2 one px less in H falls back", b.mode != Mode::Full);
    } else {
      check_int("k=" + std::to_string(k) + " W-1 cells", a.mode == Mode::Full ? a.cells : -1, k - 1);
      check_int("k=" + std::to_string(k) + " H-1 cells", b.mode == Mode::Full ? b.cells : -1, k - 1);
    }
  }
  WindowSize two = full_window_for_scale(2);
  check_int("k=2 window w", two.w, 430);
  check_int("k=2 window h", two.h, 564);
}

static void check_window_to_output() {
  check_int("w2o identity", window_to_output(300, 640, 640), 300);
  check_int("w2o dpr 2", window_to_output(100, 540, 1080), 200);
  check_int("w2o clamp high", window_to_output(5000, 540, 1080), 1079);
  check_int("w2o clamp low", window_to_output(-30, 540, 1080), 0);
  check_int("w2o win 0", window_to_output(100, 0, 1080), 0);
  check_int("w2o win negative", window_to_output(100, -5, 1080), 0);
  check_int("w2o big no overflow", window_to_output(INT_MAX, INT_MAX, INT_MAX), INT_MAX - 1);
}

// ---------------- rasterizer ----------------
static std::vector<uint32_t> render_border(const ShellLayout& L, int W, int H, const State& st) {
  std::vector<uint32_t> buf((size_t)W * (size_t)H, 0xDEADBEEFu);
  Canvas cv = make_canvas(buf.data(), W, H);
  draw_border(L, spec::kPaletteDark, st, cv);
  return buf;
}
static uint32_t pk(uint32_t rgb) { return ((rgb >> 16) & 0xFFu) | (rgb & 0xFF00u) | ((rgb & 0xFFu) << 16) | 0xFF000000u; }
static const char* border_name(Border b) { return b == Border::Full ? "full" : "handheld"; }

static std::vector<uint32_t> synth_screen() {
  std::vector<uint32_t> s(kSrcW * kSrcH);
  for (int y = 0; y < kSrcH; ++y)
    for (int x = 0; x < kSrcW; ++x) {
      uint32_t v = (uint32_t)((x * 37) ^ (y * 91));
      s[(size_t)y * kSrcW + x] = (v & 0xFFu) | (((v >> 1) & 0xFFu) << 8) | (((v * 3) & 0xFFu) << 16) | 0xFF000000u;
    }
  return s;
}

static void check_art_invariants() {
  const uint32_t page = pk(spec::kPaletteDark.page), bezel = pk(spec::kPaletteDark.bezel);
  State st;
  // handheld: nothing but the page colour at or below the crop row; the stripe only when it fits
  const int hs[][2] = {{640, 480}, {720, 720}, {854, 480}, {1280, 720}, {1920, 1080}};
  for (auto& wh : hs) {
    int W = wh[0], H = wh[1];
    ShellLayout L = layout_shell(Border::Handheld, W, H, false);
    std::string tag = "handheld " + std::to_string(W) + "x" + std::to_string(H);
    check_true(tag + " is handheld", L.mode == Mode::Handheld);
    std::vector<uint32_t> b = render_border(L, W, H, st);
    bool clean = true;
    for (int y = std::max(0, L.crop_y); y < H; ++y)
      for (int x = 0; x < W; ++x) if (b[(size_t)y * W + x] != page) clean = false;
    check_true(tag + " page colour at y >= crop_y", clean);
    int64_t shw = L.shell_w;
    int sx0 = (int)(L.shell_x + px(shw, spec::kStripeRect[0])), sx1 = (int)(L.shell_x + px(shw, spec::kStripeRect[2]));
    int sy0 = (int)(L.shell_y + px(shw, spec::kStripeRect[1])), sy1 = (int)(L.shell_y + px(shw, spec::kStripeRect[3]));
    bool all_bezel = true;
    for (int y = std::max(0, sy0); y < std::min(H, sy1); ++y)
      for (int x = std::max(0, sx0); x < std::min(W, sx1); ++x) if (b[(size_t)y * W + x] != bezel) all_bezel = false;
    check_true(tag + " stripe presence matches L.stripe", all_bezel == !L.stripe);
    if (W == 640) check_true("handheld 640x480 has no stripe", !L.stripe && all_bezel);
    if (W == 720) check_true("handheld 720x720 has the stripe", L.stripe && !all_bezel);
  }
  {  // R36S: the bezel fills the rows above and below the screen
    ShellLayout L = layout_shell(Border::Handheld, 640, 480, false);
    std::vector<uint32_t> b = render_border(L, 640, 480, st);
    check_true("r36s bezel above the screen", b[(size_t)(L.screen.y - 4) * 640 + L.screen.x + 100] == bezel);
    check_true("r36s bezel below the screen", b[(size_t)(L.screen.y + L.screen.h + 4) * 640 + L.screen.x + 100] == bezel);
  }
}

static void check_compose_invariants() {
  std::vector<uint32_t> scr = synth_screen();
  const int sizes[][3] = {{0, 640, 480}, {0, 720, 720}, {1, 1080, 1920}, {1, 632, 833}, {0, 854, 480}, {0, 300, 200}, {0, 161, 145}};
  for (auto& e : sizes) {
    Border bd = e[0] ? Border::Full : Border::Handheld;
    int W = e[1], H = e[2];
    ShellLayout L = layout_shell(bd, W, H, false);
    std::string tag = std::string("compose ") + border_name(bd) + " " + std::to_string(W) + "x" + std::to_string(H);
    std::vector<uint32_t> b = render_border(L, W, H, State{});
    std::vector<uint8_t> out((size_t)W * H * 3);
    compose_window(L, b.data(), scr.data(), W, H, out.data());
    bool ok = true;
    for (int y = 0; y < H && ok; ++y)
      for (int x = 0; x < W; ++x) {
        uint32_t want;
        bool in = x >= L.screen.x && x < L.screen.x + L.screen.w && y >= L.screen.y && y < L.screen.y + L.screen.h;
        if (in) want = scr[(size_t)((y - L.screen.y) * kSrcH / L.screen.h) * kSrcW + (size_t)((x - L.screen.x) * kSrcW / L.screen.w)];
        else want = b[(size_t)y * W + x];
        const uint8_t* o = &out[((size_t)y * W + x) * 3];
        if (o[0] != (want & 0xFF) || o[1] != ((want >> 8) & 0xFF) || o[2] != ((want >> 16) & 0xFF)) { ok = false; break; }
      }
    check_true(tag + " screen is NN source, rest is the border", ok);
  }
}

static void check_region_equals_full() {
  const int sizes[][2] = {{1080, 1920}, {632, 833}, {1179, 2556}};
  State states[] = {{0, false, true}, {0xFF, false, true}, {0, true, true}, {0x5A, true, false}, {0, false, false}};
  for (auto& wh : sizes) {
    int W = wh[0], H = wh[1];
    ShellLayout L = layout_shell(Border::Full, W, H, false);
    check_true("region layout is full", L.mode == Mode::Full);
    for (size_t a = 0; a < sizeof(states) / sizeof(states[0]); ++a)
      for (size_t b = 0; b < sizeof(states) / sizeof(states[0]); ++b) {
        if (a == b) continue;
        std::vector<uint32_t> buf = render_border(L, W, H, states[a]);
        Canvas cv = make_canvas(buf.data(), W, H);
        draw_border_region(L, spec::kPaletteDark, states[b], cv, L.controls);
        std::vector<uint32_t> full = render_border(L, W, H, states[b]);
        check_true("region re-raster == full " + std::to_string(W) + "x" + std::to_string(H) + " " + std::to_string(a) + "->" + std::to_string(b), buf == full);
      }
  }
}

// Buffers with canary words on both sides: nothing may write outside [0, w*h).
static void check_tiny_canvases() {
  struct Case { Border bd; int lw, lh, cw, ch; };
  const Case cases[] = {
      {Border::Full, 1, 1, 1, 1},          {Border::Handheld, 1, 1, 1, 1},      {Border::Full, 100, 50, 100, 50},
      {Border::Handheld, 100, 50, 100, 50}, {Border::Handheld, 159, 143, 159, 143}, {Border::Full, 159, 143, 159, 143},
      {Border::Full, 1080, 1920, 100, 50},  {Border::Handheld, 640, 480, 1, 1},    {Border::Full, 640, 480, 100, 50},
  };
  std::vector<uint32_t> scr = synth_screen();
  for (const Case& c : cases) {
    ShellLayout L = layout_shell(c.bd, c.lw, c.lh, false);
    std::string tag = std::string("tiny ") + border_name(c.bd) + " layout " + std::to_string(c.lw) + "x" + std::to_string(c.lh) +
                      " canvas " + std::to_string(c.cw) + "x" + std::to_string(c.ch);
    const size_t n = (size_t)c.cw * c.ch, pad = 4096;
    std::vector<uint32_t> buf(n + 2 * pad, 0xA5A5A5A5u);
    Canvas cv = make_canvas(buf.data() + pad, c.cw, c.ch);
    State st{0xFF, true, true};
    draw_border(L, spec::kPaletteDark, st, cv);
    draw_border_region(L, spec::kPaletteDark, st, cv, L.controls);
    bool ok = true;
    for (size_t i = 0; i < pad; ++i) if (buf[i] != 0xA5A5A5A5u || buf[pad + n + i] != 0xA5A5A5A5u) ok = false;
    check_true(tag + " draw_border stays in bounds", ok);
    std::vector<uint8_t> out(n * 3 + 2 * pad, 0x5A);
    compose_window(L, buf.data() + pad, scr.data(), c.cw, c.ch, out.data() + pad);
    ok = true;
    for (size_t i = 0; i < pad; ++i) if (out[i] != 0x5A || out[pad + n * 3 + i] != 0x5A) ok = false;
    check_true(tag + " compose_window stays in bounds", ok);
  }
}

struct Golden { Border bd; int w, h; State st; const char* name; uint32_t fnv; };
static const Golden kGoldens[] = {
    {Border::Handheld, 640, 480, {0, false, true}, "handheld 640x480", 0x021fa5a0},
    {Border::Handheld, 720, 720, {0, false, true}, "handheld 720x720", 0x617d2c85},
    {Border::Full, 1080, 1920, {0, false, true}, "full 1080x1920 hints on", 0xa56e7ee3},
    {Border::Full, 1179, 2556, {0, false, true}, "full 1179x2556 hints on", 0x2e687ac9},
    {Border::Full, 1080, 1920, {0, false, false}, "full 1080x1920 hints off", 0x3606b7b5},
    {Border::Full, 1080, 1920, {0xFF, false, true}, "full 1080x1920 pressed=0xFF", 0x5773d9ae},
    {Border::Full, 1080, 1920, {0, true, true}, "full 1080x1920 menu_down", 0x1df9d8ba},
};

static void check_bare_fallback() {
  // Border texture failure: Bare with the integer viewport, not the forced --fit letterbox.
  ShellLayout L = layout_bare(Border::Handheld, 640, 480, false);
  check_true("bare fallback mode", L.mode == Mode::Bare);
  check_true("bare fallback 640x480 is the integer 480x432", L.screen.x == 80 && L.screen.y == 24 && L.screen.w == 480 && L.screen.h == 432 && L.cells == 3);
  ShellLayout F = layout_bare(Border::Full, 640, 480, true);
  check_true("bare fallback keeps an explicit --fit letterbox", F.screen.w == 533 && F.screen.h == 480);
}

static void check_goldens() {
  for (const Golden& g : kGoldens) {
    ShellLayout L = layout_shell(g.bd, g.w, g.h, false);
    std::vector<uint32_t> b = render_border(L, g.w, g.h, g.st);
    uint32_t got = fnv_canvas_rgb(b.data(), b.size());
    ++g_checks;
    char gb[16], wb[16];
    std::snprintf(gb, sizeof gb, "%08x", got);
    std::snprintf(wb, sizeof wb, "%08x", g.fnv);
    if (got != g.fnv) report(std::string("border golden ") + g.name, gb, wb);
  }
}

static void write_ppm(const std::string& path, int W, int H, const uint8_t* rgb) {
  std::ofstream f(path, std::ios::binary);
  f << "P6\n" << W << " " << H << "\n255\n";
  f.write((const char*)rgb, (std::streamsize)((size_t)W * H * 3));
}
static void emit_ppms(const std::string& dir) {
  std::vector<uint32_t> scr = synth_screen();
  for (const Golden& g : kGoldens) {
    ShellLayout L = layout_shell(g.bd, g.w, g.h, false);
    std::vector<uint32_t> b = render_border(L, g.w, g.h, g.st);
    std::vector<uint8_t> rgb(b.size() * 3);
    for (size_t i = 0; i < b.size(); ++i) { rgb[i * 3] = b[i] & 0xFF; rgb[i * 3 + 1] = (b[i] >> 8) & 0xFF; rgb[i * 3 + 2] = (b[i] >> 16) & 0xFF; }
    std::string tag = std::string(border_name(g.bd)) + "_" + std::to_string(g.w) + "x" + std::to_string(g.h);
    std::string extra = g.st.pressed_bits ? "_pressed" : g.st.menu_down ? "_menu" : !g.st.hints_on ? "_nohints" : "";
    write_ppm(dir + "/border_" + tag + extra + ".ppm", g.w, g.h, rgb.data());
    if (!extra.empty()) continue;
    std::vector<uint8_t> out(b.size() * 3);
    compose_window(L, b.data(), scr.data(), g.w, g.h, out.data());
    write_ppm(dir + "/compose_" + tag + ".ppm", g.w, g.h, out.data());
  }
}

static void check_plus_vectors(const std::string& repo) {
  std::string path = repo + "/console/tests/plus_shell_layout_vectors.json";
  std::ifstream f(path, std::ios::binary);
  check_true("plus vectors open", (bool)f);
  if (!f) return;
  std::stringstream ss;
  ss << f.rdbuf();
  std::string text = ss.str();
  Parser p(text);
  J root = p.value();
  check_true("plus vectors valid JSON", !p.bad && root.type == J::Obj);
  if (p.bad || root.type != J::Obj) return;
  check_int("plus vectors version", num_of(root, "version"), spec::kVersion);

  // Layouts
  const J* rows = root.get("layouts");
  check_true("plus layouts present", rows && rows->type == J::Arr && !rows->arr.empty());
  if (rows) {
    for (const J& r : rows->arr) {
      const J* b = r.get("border");
      Border border = b && b->str == "full" ? Border::Full : Border::Handheld;
      int w = (int)num_of(r, "w"), h = (int)num_of(r, "h"), fit = (int)num_of(r, "fit");
      ShellLayout L = layout_shell(border, w, h, fit != 0, false, ShellKind::Plus);
      std::string tag = std::string("plus layout ") + (b ? b->str : "?") + " " + std::to_string(w) + "x" + std::to_string(h) + (fit ? " fit" : "");
      const J* m = r.get("mode");
      ++g_checks;
      if (!m || m->str != mode_name(L.mode)) report(tag + " mode", mode_name(L.mode), m ? m->str : "?");
      check_int(tag + " cells", L.cells, num_of(r, "cells"));
      const J* sc = r.get("screen");
      const J* sh = r.get("shell");
      const J* wb = r.get("web");
      const J* ct = r.get("controls");
      if (sc && sc->arr.size() == 4) {
        check_int(tag + " screen.x", L.screen.x, sc->arr[0].num);
        check_int(tag + " screen.y", L.screen.y, sc->arr[1].num);
        check_int(tag + " screen.w", L.screen.w, sc->arr[2].num);
        check_int(tag + " screen.h", L.screen.h, sc->arr[3].num);
      }
      if (sh && sh->arr.size() == 3) {
        check_int(tag + " shell.x", L.shell_x, sh->arr[0].num);
        check_int(tag + " shell.y", L.shell_y, sh->arr[1].num);
        check_int(tag + " shell.w", L.shell_w, sh->arr[2].num);
      }
      check_int(tag + " crop_y", L.crop_y == INT_MAX ? -1 : L.crop_y, num_of(r, "crop_y"));
      check_int(tag + " stripe", L.stripe ? 1 : 0, num_of(r, "stripe"));
      if (wb && wb->arr.size() == 3) {
        check_int(tag + " web.cells", L.web.cells, wb->arr[0].num);
        check_int(tag + " web.screenW", L.web.screen_w, wb->arr[1].num);
        check_int(tag + " web.shellW", L.web.shell_w, wb->arr[2].num);
      }
      if (ct && ct->arr.size() == 4) {
        check_int(tag + " controls.x0", L.controls.x0, ct->arr[0].num);
        check_int(tag + " controls.y0", L.controls.y0, ct->arr[1].num);
        check_int(tag + " controls.x1", L.controls.x1, ct->arr[2].num);
        check_int(tag + " controls.y1", L.controls.y1, ct->arr[3].num);
      }
    }
  }

  // Hit maps
  const J* hs = root.get("hits");
  check_true("plus hits present", hs && hs->type == J::Arr && !hs->arr.empty());
  if (hs) {
    for (const J& m : hs->arr) {
      int w = (int)num_of(m, "w"), h = (int)num_of(m, "h"), stride = (int)num_of(m, "stride");
      int x0 = (int)num_of(m, "x0"), y0 = (int)num_of(m, "y0");
      ShellLayout L = layout_shell(Border::Full, w, h, false, false, ShellKind::Plus);
      check_true("plus hits layout is full", L.mode == Mode::Full);
      const J* hrows = m.get("rows");
      if (!hrows) continue;
      for (size_t r = 0; r < hrows->arr.size(); ++r) {
        const std::string& row = hrows->arr[r].str;
        int y = y0 + (int)r * stride;
        for (size_t c = 0; c < row.size(); ++c) {
          int x = x0 + (int)c * stride;
          char got = hit_char(L, x, y);
          ++g_checks;
          if (got != row[c]) report("plus hit " + std::to_string(w) + "x" + std::to_string(h) + " at " + std::to_string(x) + "," + std::to_string(y), std::string(1, got), std::string(1, row[c]));
        }
      }
    }
  }

  // Analog stick vectors
  const J* stks = root.get("sticks");
  check_true("plus sticks present", stks && stks->type == J::Arr && !stks->arr.empty());
  if (stks) {
    for (const J& e : stks->arr) {
      int w = (int)num_of(e, "w"), h = (int)num_of(e, "h");
      int x = (int)num_of(e, "x"), y = (int)num_of(e, "y");
      const J* tgt = e.get("target");
      Target t = (tgt && tgt->str == "stick_l") ? Target::StickL : Target::StickR;
      ShellLayout L = layout_shell(Border::Full, w, h, false, false, ShellKind::Plus);
      int ax = 0, ay = 0;
      stick_axes(L, t, x, y, ax, ay);
      std::string tag = "plus stick " + (tgt ? tgt->str : "?") + " " + std::to_string(x) + "," + std::to_string(y);
      check_int(tag + " ax", ax, num_of(e, "ax"));
      check_int(tag + " ay", ay, num_of(e, "ay"));
    }
  }
}

static void check_plus_pointers_and_raster() {
  ShellLayout L = layout_shell(Border::Full, 1080, 1920, false, false, ShellKind::Plus);
  check_true("plus 1080x1920 is full", L.mode == Mode::Full);
  check_true("plus 1080x1920 kind is Plus", L.kind == ShellKind::Plus);
  auto W = [&](int cu) { return L.shell_x + (int)px(L.shell_w, cu); };
  auto H = [&](int cu) { return L.shell_y + (int)px(L.shell_w, cu); };

  // Minimal windows for scales 2..5
  for (int k = 2; k <= 5; ++k) {
    WindowSize ws = full_window_for_scale(k, ShellKind::Plus);
    ShellLayout fk = layout_shell(Border::Full, ws.w, ws.h, false, false, ShellKind::Plus);
    check_true("plus full_window k=" + std::to_string(k), fk.mode == Mode::Full && fk.cells == k);
    ShellLayout sx = layout_shell(Border::Full, ws.w - 1, ws.h, false, false, ShellKind::Plus);
    ShellLayout sy = layout_shell(Border::Full, ws.w, ws.h - 1, false, false, ShellKind::Plus);
    if (k == 2) {
      check_true("plus k=2 W-1 fallback", sx.mode != Mode::Full);
      check_true("plus k=2 H-1 fallback", sy.mode != Mode::Full);
    } else {
      check_int("plus k=" + std::to_string(k) + " W-1 cells", sx.mode == Mode::Full ? sx.cells : -1, k - 1);
      check_int("plus k=" + std::to_string(k) + " H-1 cells", sy.mode == Mode::Full ? sy.cells : -1, k - 1);
    }
  }

  // Every control center hits itself and emits its expected bit
  for (const auto& w : spec::plus::kWings) {
    int cx = W((w.rect[0] + w.rect[2]) / 2), cy = H((w.rect[1] + w.rect[3]) / 2);
    Target t = hit_target(L, cx, cy);
    check_int(std::string("plus wing ") + w.id + " bit", target_bits(L, t, cx, cy), 1 << w.bit);
  }
  for (const auto& sc : spec::plus::kStickClicks) {
    int cx = W((sc.rect[0] + sc.rect[2]) / 2), cy = H((sc.rect[1] + sc.rect[3]) / 2);
    Target t = hit_target(L, cx, cy);
    check_int(std::string("plus click ") + sc.id + " bit", target_bits(L, t, cx, cy), 1 << sc.bit);
  }
  for (const auto& b : spec::plus::kButtons) {
    int cx = W(b.cx), cy = H(b.cy);
    Target t = hit_target(L, cx, cy);
    check_int(std::string("plus button ") + b.id + " bit", target_bits(L, t, cx, cy), 1 << b.bit);
  }
  for (const auto& p : spec::plus::kPills) {
    int cx = W(p.cx), cy = H(p.cy);
    Target t = hit_target(L, cx, cy);
    check_int(std::string("plus pill ") + p.id + " bit", target_bits(L, t, cx, cy), 1 << p.bit);
  }

  // Multi-touch PointerSet: simultaneous L-stick drag + R-stick drag + X + L2 + R3
  {
    PointerSet ps;
    int lx = W(spec::plus::kSticks[0].cx), ly = H(spec::plus::kSticks[0].cy);
    int rx = W(spec::plus::kSticks[1].cx), ry = H(spec::plus::kSticks[1].cy);
    int tr = (int)px(L.shell_w, spec::plus::kSticks[0].travel_r);
    ps.down(L, 1, lx, ly);
    check_int("plus stickL center ax", ps.axis(0), 0);
    check_int("plus stickL center ay", ps.axis(1), 0);
    ps.move(L, 1, lx + tr * 2, ly);  // clamped off-circle right
    check_int("plus stickL clamped right ax", ps.axis(0), 127);
    check_int("plus stickL clamped right ay", ps.axis(1), 0);
    ps.down(L, 2, rx, ry);
    ps.move(L, 2, rx, ry - tr * 2);  // clamped off-circle up
    check_int("plus stickR clamped up ax", ps.axis(2), 0);
    check_int("plus stickR clamped up ay", ps.axis(3), -127);
    // Simultaneous X (bit 8) and L2 (bit 12)
    int bx = W(spec::plus::kButtons[0].cx), by = H(spec::plus::kButtons[0].cy);
    int w2x = W((spec::plus::kWings[0].rect[0] + spec::plus::kWings[0].rect[2]) / 2);
    int w2y = H((spec::plus::kWings[0].rect[1] + spec::plus::kWings[0].rect[3]) / 2);
    ps.down(L, 3, bx, by);
    ps.down(L, 4, w2x, w2y);
    check_int("plus multi-touch bits X+L2", ps.game_bits(), (1 << 8) | (1 << 12));
    check_int("plus multi-touch latch X+L2", ps.take_latched(), (1 << 8) | (1 << 12));
    ps.up(1);
    check_int("plus stickL release resets axes 0..1", ps.axis(0), 0);
    check_int("plus stickL release preserves stickR", ps.axis(3), -127);
    ps.clear();
    check_int("plus clear resets bits", ps.game_bits(), 0);
    check_int("plus clear resets axes", ps.axis(3), 0);
  }

  // Plus raster region == full across idle, pressed, deflected sticks, menu_down, hints off
  State st_idle{0, false, true, {0, 0, 0, 0}};
  State st_active{0x000C3FFF, true, true, {127, -64, -96, 127}};
  State st_nohints{0, false, false, {0, 0, 0, 0}};
  auto full_idle = render_border(L, L.w, L.h, st_idle);
  auto full_active = render_border(L, L.w, L.h, st_active);
  auto full_nohints = render_border(L, L.w, L.h, st_nohints);
  check_true("plus active differs from idle", full_active != full_idle);
  check_true("plus nohints differs from idle", full_nohints != full_idle);
  {
    std::vector<uint32_t> buf = full_idle;
    Canvas cv = make_canvas(buf.data(), L.w, L.h);
    draw_border_region(L, spec::kPaletteDark, st_active, cv, L.controls);
    check_true("plus draw_border_region matches full", buf == full_active);
  }
  // Handheld Plus crop invariant
  {
    const uint32_t page = pk(spec::kPaletteDark.page);
    ShellLayout hh = layout_shell(Border::Handheld, 640, 480, false, false, ShellKind::Plus);
    check_true("plus handheld 640x480 mode", hh.mode == Mode::Handheld);
    auto b = render_border(hh, 640, 480, st_idle);
    bool clean = true;
    for (int y = std::max(0, hh.crop_y); y < 480; ++y)
      for (int x = 0; x < 640; ++x) if (b[(size_t)y * 640 + x] != page) clean = false;
    check_true("plus handheld page colour at y >= crop_y", clean);
  }
  // Tiny canvas bounds safety
  {
    const size_t n = 100 * 50, pad = 2048;
    std::vector<uint32_t> buf(n + 2 * pad, 0xA5A5A5A5u);
    Canvas cv = make_canvas(buf.data() + pad, 100, 50);
    draw_border(L, spec::kPaletteDark, st_active, cv);
    bool ok = true;
    for (size_t i = 0; i < pad; ++i) if (buf[i] != 0xA5A5A5A5u || buf[pad + n + i] != 0xA5A5A5A5u) ok = false;
    check_true("plus tiny canvas stays in bounds", ok);
  }
}

#if defined(__unix__)
#include "pocket_status_tests.hpp"
#endif

int main(int argc, char** argv) {
  std::string repo = ".", emit;
  bool print_status_goldens = false;
  for (int i = 1; i < argc; ++i) if (std::string(argv[i]) == "--print-status-goldens") print_status_goldens = true;
  for (int i = 1; i + 1 < argc; ++i) {
    if (std::string(argv[i]) == "--repo") repo = argv[i + 1];
    if (std::string(argv[i]) == "--emit-ppm") emit = argv[i + 1];
  }
  std::string path = repo + "/console/tests/shell_layout_vectors.json";
  std::ifstream f(path, std::ios::binary);
  if (!f) { std::fprintf(stderr, "pocket_shell_test: cannot open %s\n", path.c_str()); return 2; }
  std::stringstream ss;
  ss << f.rdbuf();
  std::string text = ss.str();
  Parser p(text);
  J root = p.value();
  if (p.bad || root.type != J::Obj) { std::fprintf(stderr, "pocket_shell_test: bad JSON in %s\n", path.c_str()); return 2; }
  check_int("vectors version", num_of(root, "version"), spec::kVersion);
  check_layouts(root);
  check_sweeps(root);
  check_hits(root);
  check_pointers();
  check_full_window();
  check_window_to_output();
  check_art_invariants();
  check_compose_invariants();
  check_region_equals_full();
  check_tiny_canvases();
  check_bare_fallback();
  check_goldens();
  check_plus_vectors(repo);
  check_plus_pointers_and_raster();
#if defined(__unix__)
  status_tests::run_all(repo, print_status_goldens);
  if (print_status_goldens) return 0;
#endif
  if (!emit.empty()) emit_ppms(emit);
  if (g_fails) { std::fprintf(stderr, "pocket_shell_test: FAIL (%d of %d checks)\n", g_fails, g_checks); return 1; }
  std::printf("pocket_shell_test: PASS (%d checks)\n", g_checks);
  return 0;
}
