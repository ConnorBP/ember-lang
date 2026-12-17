// pocket_shell_test --repo DIR: console/shell/shell_layout.hpp against the JS oracle's vectors
// (console/tests/shell_layout_vectors.json), plus the PointerSet and helper cases. Prints "pocket_shell_test: PASS (<n> checks)".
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

int main(int argc, char** argv) {
  std::string repo = ".";
  for (int i = 1; i + 1 < argc; ++i) if (std::string(argv[i]) == "--repo") repo = argv[i + 1];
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
  if (g_fails) { std::fprintf(stderr, "pocket_shell_test: FAIL (%d of %d checks)\n", g_fails, g_checks); return 1; }
  std::printf("pocket_shell_test: PASS (%d checks)\n", g_checks);
  return 0;
}
