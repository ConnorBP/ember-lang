// Ember Pocket virtual console border: pure layout, hit test and multi-pointer state (header-only, no SDL, no console core).
// The numbers come from shell_spec.inc (generated from shell_spec.json). tools/shell/shell_layout.cjs is the JS oracle and
// console/tests/shell_layout_vectors.json is generated from it; pocket_shell_test checks this header against those vectors.
//
// Rules (keep them when editing):
//   * Every product is int64_t (Q3 x Q16 reaches 2^32). No `long` (32-bit on MinGW). No `>>` on signed values.
//   * <cmath> (double ceil/lround) is used only inside fit_shell, viewport_rect's letterbox branch, shell_width_for and
//     full_window_for_scale (one divide each, deterministic across x64/aarch64); everything else is integer math.
//   * fit_shell mirrors web/console/embed.js fitShell expression for expression, in double, with no a*b+c forms
//     (so FMA contraction on AArch64 cannot change a result).
//   * hit_target returns None for any point outside the window or the shell, including negative coordinates.
//   * Units: cu = 1/100 of the shell width at u = 1; px(shw, cu) is whole pixels of a shell shw px wide; Q3 = 1/8 px.
#pragma once

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "shell_spec.inc"

namespace ember::shell {

enum class Border { Handheld, Full };
enum class Mode { Bare, Handheld, Full };
enum class ShellKind : uint8_t { Pocket = 0, Plus = 1 };

constexpr int kSrcW = 160;
constexpr int kSrcH = 144;

struct Rect { int x = 0, y = 0, w = 0, h = 0; };
struct IRect { int x0 = 0, y0 = 0, x1 = 0, y1 = 0; };

// Whole pixels of a shell `shw` px wide for `cu` spec units; all operands are non-negative.
inline int64_t px(int64_t shw, int64_t cu) { return (shw * cu + 5000) / 10000; }
// The same in 1/8 px.
inline int64_t q3(int64_t shw, int64_t cu) { return (shw * cu * 8 + 5000) / 10000; }

// A byte-for-byte copy of compute_viewport (console/native/pocket_sdl.cpp) for a 160x144 source.
// cells = the integer scale when that branch was taken, else 0.
struct Viewport { int x = 0, y = 0, w = 0, h = 0, cells = 0; };
inline Viewport viewport_rect(int win_w, int win_h, bool fit_scale) {
  if (win_w <= 0 || win_h <= 0) return {0, 0, kSrcW, kSrcH, 0};
  if (!fit_scale) {
    int scale = std::min(win_w / kSrcW, win_h / kSrcH);
    if (scale >= 1) {
      int dst_w = kSrcW * scale;
      int dst_h = kSrcH * scale;
      bool good_fill = (dst_w * 4 >= win_w * 3) || (dst_h * 4 >= win_h * 3);
      if (good_fill) return {(win_w - dst_w) / 2, (win_h - dst_h) / 2, dst_w, dst_h, scale};
    }
  }
  double sx = double(win_w) / double(kSrcW);
  double sy = double(win_h) / double(kSrcH);
  double s = std::min(sx, sy);
  int dst_w = std::max(1, int(std::lround(double(kSrcW) * s)));
  int dst_h = std::max(1, int(std::lround(double(kSrcH) * s)));
  return {(win_w - dst_w) / 2, (win_h - dst_h) / 2, dst_w, dst_h, 0};
}

// The result of fit_shell; cells == 0 means "no shell fits".
struct WebFit {
  int cells = 0, screen_w = 0, shell_w = 0;
  bool ok() const { return cells > 0; }
};

// embed.js fitShell(availW, availH, dpr = 1): the largest shell inside availW x availH with a whole number of device px per screen cell.
inline WebFit fit_shell(int avail_w, int avail_h, ShellKind kind = ShellKind::Pocket) {
  const double share = kind == ShellKind::Plus ? spec::plus::kScreenShare : spec::kScreenShare;
  const double aspect = kind == ShellKind::Plus ? spec::plus::kFitAspect : spec::kFitAspect;
  const int min_w = kind == ShellKind::Plus ? spec::plus::kMinScreenW : spec::kMinScreenW;
  int cells = (int)std::floor(std::min(avail_w * share, avail_h * share / aspect) * 1.0 / 160.0);
  while (cells >= 1) {
    int screen_w = (int)std::ceil(160.0 * cells / 1.0);
    int shell_w = (int)std::ceil(screen_w / share) + 1;
    if (shell_w <= avail_w && shell_w * aspect <= avail_h) {
      if (screen_w >= min_w) return {cells, screen_w, shell_w};
      return {};
    }
    --cells;
  }
  return {};
}

// The shell width that surrounds a screen rect `screen_w` px wide (the same double expression as fit_shell).
inline int shell_width_for(int screen_w, ShellKind kind = ShellKind::Pocket) {
  const double share = kind == ShellKind::Plus ? spec::plus::kScreenShare : spec::kScreenShare;
  return (int)std::ceil(screen_w / share) + 1;
}

struct ShellLayout {
  ShellKind kind = ShellKind::Pocket;
  Mode mode = Mode::Bare;
  Border border = Border::Handheld;
  int w = 0, h = 0;
  bool fit = false;
  int cells = 0;
  Rect screen;
  int shell_x = 0, shell_y = 0, shell_w = 0, shell_h = 0;
  int crop_y = INT_MAX;   // handheld: the window row where the bezel art stops; INT_MAX = none
  bool stripe = false;    // handheld: the top stripe rect is fully inside the window, so it is drawn
  WebFit web;             // raw fit_shell(W-24, H-24) of a full request, for parity with the web page
  IRect controls;         // full: window rect that holds every control, shadow and hint label (clipped to the window)
  // The handheld status bar (layout_shell with status = true; plan_STATUS_BAR.md 1.2). With it, shell_* = 0, crop_y = none, stripe = false:
  // the whole window is flat bezel and the row (LED, name, stripe, time, Wi-Fi, battery) sits above the picture.
  bool bar = false;       // the bar is on (also in corner mode)
  bool corner = false;    // no room above the picture: only the right group (time, Wi-Fi, battery) in the right margin's top corner
  int cap = 0, stroke = 0;  // height of the bar's capitals and the stroke width of its type and icons
  int bar_y = 0, bar_h = 0; // the bar's window rows (0 in corner mode)
  int under = 0;          // bezel rows under the picture
  int frame = 0;          // bezel columns left and right of the picture
  IRect row;              // everything the row ever paints (window pixels)
};

// Where the screen sits inside a shell `shw` px wide (centred in the well, floor).
inline void place_screen(int64_t shw, int screen_w, int screen_h, int& off_x, int& off_y, ShellKind kind = ShellKind::Pocket) {
  const int* wr = kind == ShellKind::Plus ? spec::plus::kWellRect : spec::kWellRect;
  int64_t wx0 = px(shw, wr[0]), wx1 = px(shw, wr[2]);
  int64_t wy0 = px(shw, wr[1]), wy1 = px(shw, wr[3]);
  int64_t sx = (wx1 - wx0) - screen_w, sy = (wy1 - wy0) - screen_h;
  off_x = (int)(wx0 + (sx >= 0 ? sx / 2 : -((-sx + 1) / 2)));
  off_y = (int)(wy0 + (sy >= 0 ? sy / 2 : -((-sy + 1) / 2)));
}

// The status bar's geometry for the handheld layout of a window (plan_STATUS_BAR.md 1.2). Integer division throughout.
struct StatusGeo {
  bool ok = false, corner = false;
  int bar_y = 0, bar_h = 0, screen_y = 0, under = 0, cap = 0, stroke = 0;
};
inline StatusGeo status_geometry(int W, int H, const Viewport& v) {
  StatusGeo g;
  if (v.cells <= 0) return g;
  const int side = v.x, free_rows = H - v.h, s = std::min(W, H);
  int bottom = std::min(side, free_rows * 2 / 7);
  if (free_rows - bottom < 32) bottom = std::max(0, free_rows - 32);
  const int bar = free_rows - bottom;
  int cap = std::max(12, s / 45 / 2 * 2);
  if (bar >= 28) {
    while (cap > 10 && cap * 5 > bar * 2) cap -= 2;
    g.bar_h = std::min(bar, 8 * cap);
    g.bar_y = g.bar_h == bar ? 0 : (free_rows - g.bar_h) / 2;
    g.screen_y = g.bar_y + g.bar_h;
    g.under = H - g.screen_y - v.h;
    g.ok = true;
  } else if (side >= 11 * cap) {
    g.corner = true; g.screen_y = v.y; g.under = 0; g.ok = true;
  }
  g.cap = cap; g.stroke = std::max(2, (cap + 4) / 8);
  return g;
}

// full -> handheld (below 2 cells) -> bare. `fit` forces bare in every mode (an explicit request for a letterboxed screen).
// `status` (default off) asks for the handheld status bar; it only applies to a requested Handheld border whose layout is not bare.
inline ShellLayout layout_shell(Border requested, int W, int H, bool fit, bool status = false, ShellKind kind = ShellKind::Pocket) {
  ShellLayout L;
  L.kind = kind; L.border = requested; L.w = W; L.h = H; L.fit = fit;
  const bool is_plus = kind == ShellKind::Plus;
  const int margin = is_plus ? spec::plus::kMarginPx : spec::kMarginPx;
  const int shell_h_cu = is_plus ? spec::plus::kShellH : spec::kShellH;
  const int crop_cu = is_plus ? spec::plus::kHandheldCropY : spec::kHandheldCropY;
  const int* stripe_rect = is_plus ? spec::plus::kStripeRect : spec::kStripeRect;
  if (requested == Border::Full && !fit) {
    L.web = fit_shell(W - 2 * margin, H - 2 * margin, kind);
    if (L.web.ok() && L.web.cells >= 2) {
      int shw = L.web.shell_w, cells = L.web.cells;
      int shell_h = (int)px(shw, shell_h_cu);
      int sx = (W - shw) / 2, sy = (H - shell_h) / 2;
      int ox = 0, oy = 0;
      place_screen(shw, kSrcW * cells, kSrcH * cells, ox, oy, kind);
      L.mode = Mode::Full; L.cells = cells;
      L.screen = {sx + ox, sy + oy, kSrcW * cells, kSrcH * cells};
      L.shell_x = sx; L.shell_y = sy; L.shell_w = shw; L.shell_h = shell_h;
      if (is_plus) {
        // Plus has wings flanking the screen, so dynamic pressed regions cover the full shell box.
        L.controls = {std::max(0, sx), std::max(0, sy), std::min(W, sx + shw), std::min(H, sy + shell_h)};
      } else {
        L.controls = {std::max(0, sx), std::max(0, (int)(sy + px(shw, spec::kControlsRect[1]) - 2)),
                      std::min(W, sx + shw), std::min(H, sy + shell_h)};
      }
      return L;
    }
  }
  Viewport hh = viewport_rect(W, H, fit);
  int m[4] = {hh.x, hh.y, W - (hh.x + hh.w), H - (hh.y + hh.h)};
  bool margins_small = m[0] < 2 && m[1] < 2 && m[2] < 2 && m[3] < 2;
  if (fit || hh.cells == 0 || margins_small) {
    L.screen = {hh.x, hh.y, hh.w, hh.h};
    L.cells = hh.cells;
    return L;
  }
  if (status && requested == Border::Handheld) {
    const StatusGeo g = status_geometry(W, H, hh);
    if (g.ok) {
      L.mode = Mode::Handheld; L.cells = hh.cells;
      L.screen = {hh.x, g.screen_y, hh.w, hh.h};
      L.bar = true; L.corner = g.corner; L.cap = g.cap; L.stroke = g.stroke;
      L.bar_y = g.bar_y; L.bar_h = g.bar_h; L.under = g.under; L.frame = hh.x;
      if (g.corner) {
        const int m = g.cap * 3 / 2, y = m, x0 = hh.x + hh.w + 4;
        L.row = {x0, y - 4, W, y + g.cap + 4};
      } else {
        const int m = std::max(g.cap, hh.x), cy = g.bar_y + g.bar_h / 2, y = cy - g.cap / 2;
        L.row = {m, y - 4, W - m, y + g.cap + 4};
      }
      return L;
    }
  }
  int shw = shell_width_for(hh.w, kind);
  int ox = 0, oy = 0;
  place_screen(shw, hh.w, hh.h, ox, oy, kind);
  int sx = hh.x - ox, sy = hh.y - oy;
  L.mode = Mode::Handheld; L.cells = hh.cells;
  L.screen = {hh.x, hh.y, hh.w, hh.h};
  L.shell_x = sx; L.shell_y = sy; L.shell_w = shw; L.shell_h = (int)px(shw, shell_h_cu);
  L.crop_y = sy + (int)px(shw, crop_cu);
  int64_t x0 = sx + px(shw, stripe_rect[0]), y0 = sy + px(shw, stripe_rect[1]);
  int64_t x1 = sx + px(shw, stripe_rect[2]), y1 = sy + px(shw, stripe_rect[3]);
  L.stripe = x0 >= 0 && y0 >= 0 && x1 <= W && y1 <= H;
  return L;
}

// The bare layout (no border art) for a window, keeping the same viewport as before borders existed: used when the border
// texture cannot be created. `fit` is the --fit letterbox request only; it is NOT forced here.
inline ShellLayout layout_bare(Border requested, int W, int H, bool fit, ShellKind kind = ShellKind::Pocket) {
  ShellLayout L;
  L.kind = kind; L.border = requested; L.w = W; L.h = H; L.fit = fit;
  Viewport v = viewport_rect(W, H, fit);
  L.screen = {v.x, v.y, v.w, v.h};
  L.cells = v.cells;
  return L;
}

// The smallest window that gets a full-mode border at k cells per screen pixel (dpr 1).
struct WindowSize { int w = 0, h = 0; };
inline WindowSize full_window_for_scale(int k, ShellKind kind = ShellKind::Pocket) {
  const double aspect = kind == ShellKind::Plus ? spec::plus::kFitAspect : spec::kFitAspect;
  const int margin = kind == ShellKind::Plus ? spec::plus::kMarginPx : spec::kMarginPx;
  int shw = shell_width_for(kSrcW * k, kind);
  return {shw + 2 * margin, (int)std::ceil(shw * aspect) + 2 * margin};
}

// ---- hit test (full mode only), in Q3 window coordinates; the pointer pixel (x, y) is sampled at its centre (x*8+4, y*8+4) ----
enum class Target { None, Dpad, A, B, Start, Select, Menu, Hints, X, Y, L1, R1, L2, R2, L3, R3, StickL, StickR };

namespace detail {

struct Circle { int64_t cx, cy, r; };
struct Box { int64_t x0, y0, x1, y1; };
struct Pill { int64_t cx, cy, hx, hy, r, cos, sin; };

inline bool in_circle(const Circle& c, int64_t pX, int64_t pY) {
  int64_t dx = pX - c.cx, dy = pY - c.cy;
  return dx * dx + dy * dy <= c.r * c.r;
}
inline bool in_box(const Box& b, int64_t pX, int64_t pY) { return pX >= b.x0 && pX < b.x1 && pY >= b.y0 && pY < b.y1; }
inline int64_t abs64(int64_t v) { return v < 0 ? -v : v; }
// RotRRect (a stadium, r = hy): local coords are Q3*Q16. (1) box reject, then (2) the corner test on the values divided by 256.
inline bool in_pill(const Pill& p, int64_t pX, int64_t pY) {
  int64_t dx = pX - p.cx, dy = pY - p.cy;
  int64_t lx = abs64(dx * p.cos + dy * p.sin), ly = abs64(-dx * p.sin + dy * p.cos);
  if (lx > p.hx * 65536 || ly > p.hy * 65536) return false;
  int64_t ex = lx - (p.hx - p.r) * 65536, ey = ly - (p.hy - p.r) * 65536;
  if (ex > 0 && ey > 0) {
    int64_t a = ex / 256, b = ey / 256, r = p.r * 256;
    return a * a + b * b <= r * r;
  }
  return true;
}

inline Box shell_box(const ShellLayout& L, const int* r) {
  int64_t shw = L.shell_w, bx = int64_t(L.shell_x) * 8, by = int64_t(L.shell_y) * 8;
  return {bx + q3(shw, r[0]), by + q3(shw, r[1]), bx + q3(shw, r[2]), by + q3(shw, r[3])};
}
inline Circle shell_circle(const ShellLayout& L, int cx, int cy, int r) {
  int64_t shw = L.shell_w;
  return {int64_t(L.shell_x) * 8 + q3(shw, cx), int64_t(L.shell_y) * 8 + q3(shw, cy), q3(shw, r)};
}
inline Pill shell_pill(const ShellLayout& L, const spec::Pill& p) {
  int64_t shw = L.shell_w;
  Pill g;
  g.cx = int64_t(L.shell_x) * 8 + q3(shw, p.cx);
  g.cy = int64_t(L.shell_y) * 8 + q3(shw, p.cy);
  g.hx = q3(shw, p.hx + p.hit_pad_x);
  g.hy = q3(shw, p.hy + p.hit_pad_y);
  g.r = g.hy;
  g.cos = p.cos_q16;
  g.sin = p.sin_q16;
  return g;
}
inline const spec::Button& button_by_id(const char* id) {
  return std::strcmp(spec::kButtons[0].id, id) == 0 ? spec::kButtons[0] : spec::kButtons[1];
}
inline const spec::Pill& pill_by_id(const char* id) {
  return std::strcmp(spec::kPills[0].id, id) == 0 ? spec::kPills[0] : spec::kPills[1];
}
inline Box menu_box(const ShellLayout& L) {
  const int pad = spec::kNativeOnlyMenuHitPad;
  const int r[4] = {spec::kNativeOnlyMenuRect[0] - pad, spec::kNativeOnlyMenuRect[1] - pad,
                    spec::kNativeOnlyMenuRect[2] + pad, spec::kNativeOnlyMenuRect[3] + pad};
  return shell_box(L, r);
}
inline Circle hints_circle(const ShellLayout& L) {
  return shell_circle(L, spec::kNativeOnlyHintsCircle[0], spec::kNativeOnlyHintsCircle[1],
                      spec::kNativeOnlyHintsCircle[2] + spec::kNativeOnlyHintsHitPad);
}
inline Circle button_circle(const ShellLayout& L, const char* id) {
  const spec::Button& b = button_by_id(id);
  return shell_circle(L, b.cx, b.cy, b.r);
}

inline uint64_t isqrt64(uint64_t n) {
  if (n <= 1) return n;
  uint64_t x = n, r = 1;
  while (x > r) { r <<= 1; x >>= 1; }
  for (;;) {
    uint64_t nr = (r + n / r) >> 1;
    if (nr >= r) return r;
    r = nr;
  }
}

inline int stick_axis_value(int raw, int dz) {
  int a = raw < 0 ? -raw : raw;
  if (a > 32767) a = 32767;
  if (a <= dz) return 0;
  int v = ((a - dz) * 127 + (32767 - dz) / 2) / (32767 - dz);
  return raw < 0 ? -v : v;
}

inline const spec::plus::Wing* plus_wing_by_id(const char* id) {
  for (const auto& w : spec::plus::kWings) if (std::strcmp(w.id, id) == 0) return &w;
  return nullptr;
}
inline const spec::plus::Stick* plus_stick_by_id(const char* id) {
  for (const auto& s : spec::plus::kSticks) if (std::strcmp(s.id, id) == 0) return &s;
  return nullptr;
}
inline const spec::plus::StickClick* plus_click_by_id(const char* id) {
  for (const auto& c : spec::plus::kStickClicks) if (std::strcmp(c.id, id) == 0) return &c;
  return nullptr;
}
inline const spec::plus::Button* plus_button_by_id(const char* id) {
  for (const auto& b : spec::plus::kButtons) if (std::strcmp(b.id, id) == 0) return &b;
  return nullptr;
}
inline const spec::Pill* plus_pill_by_id(const char* id) {
  for (const auto& p : spec::plus::kPills) if (std::strcmp(p.id, id) == 0) return &p;
  return nullptr;
}
inline Box plus_click_box(const ShellLayout& L, const spec::plus::StickClick& c) {
  const int r[4] = {c.rect[0] - c.hit_pad_x, c.rect[1] - c.hit_pad_y, c.rect[2] + c.hit_pad_x, c.rect[3] + c.hit_pad_y};
  return shell_box(L, r);
}
inline Box plus_menu_box(const ShellLayout& L) {
  const int pad = spec::plus::kNativeOnlyMenuHitPad;
  const int r[4] = {spec::plus::kNativeOnlyMenuRect[0] - pad, spec::plus::kNativeOnlyMenuRect[1] - pad,
                    spec::plus::kNativeOnlyMenuRect[2] + pad, spec::plus::kNativeOnlyMenuRect[3] + pad};
  return shell_box(L, r);
}
inline Circle plus_hints_circle(const ShellLayout& L) {
  return shell_circle(L, spec::plus::kNativeOnlyHintsCircle[0], spec::plus::kNativeOnlyHintsCircle[1],
                      spec::plus::kNativeOnlyHintsCircle[2] + spec::plus::kNativeOnlyHintsHitPad);
}

inline Target hit_target_plus(const ShellLayout& L, int64_t pX, int64_t pY) {
  for (const char* t : spec::plus::kHitOrder) {
    if (std::strcmp(t, "dpad") == 0) {
      if (in_box(shell_box(L, spec::plus::kDpadRect), pX, pY)) return Target::Dpad;
    } else if (std::strcmp(t, "stick_l") == 0) {
      const auto& s = spec::plus::kSticks[0];
      if (in_circle(shell_circle(L, s.cx, s.cy, s.r), pX, pY)) return Target::StickL;
    } else if (std::strcmp(t, "stick_r") == 0) {
      const auto& s = spec::plus::kSticks[1];
      if (in_circle(shell_circle(L, s.cx, s.cy, s.r), pX, pY)) return Target::StickR;
    } else if (std::strcmp(t, "a") == 0 || std::strcmp(t, "b") == 0 || std::strcmp(t, "x") == 0 || std::strcmp(t, "y") == 0) {
      const auto* b = plus_button_by_id(t);
      if (b && in_circle(shell_circle(L, b->cx, b->cy, b->r), pX, pY)) {
        return t[0] == 'a' ? Target::A : t[0] == 'b' ? Target::B : t[0] == 'x' ? Target::X : Target::Y;
      }
    } else if (std::strcmp(t, "l3") == 0 || std::strcmp(t, "r3") == 0) {
      const auto* c = plus_click_by_id(t);
      if (c && in_box(plus_click_box(L, *c), pX, pY)) return t[0] == 'l' ? Target::L3 : Target::R3;
    } else if (std::strcmp(t, "l1") == 0 || std::strcmp(t, "l2") == 0 || std::strcmp(t, "r1") == 0 || std::strcmp(t, "r2") == 0) {
      const auto* w = plus_wing_by_id(t);
      if (w && in_box(shell_box(L, w->hit_rect), pX, pY)) {
        if (t[0] == 'l') return t[1] == '1' ? Target::L1 : Target::L2;
        return t[1] == '1' ? Target::R1 : Target::R2;
      }
    } else if (std::strcmp(t, "start") == 0) {
      const auto* p = plus_pill_by_id("start");
      if (p && in_pill(shell_pill(L, *p), pX, pY)) return Target::Start;
    } else if (std::strcmp(t, "select") == 0) {
      const auto* p = plus_pill_by_id("select");
      if (p && in_pill(shell_pill(L, *p), pX, pY)) return Target::Select;
    } else if (std::strcmp(t, "menu") == 0) {
      if (in_box(plus_menu_box(L), pX, pY)) return Target::Menu;
    } else if (std::strcmp(t, "hints") == 0) {
      if (in_circle(plus_hints_circle(L), pX, pY)) return Target::Hints;
    }
  }
  return Target::None;
}

}  // namespace detail

// The target under window pixel (x, y), evaluated in spec::kHitOrder (or spec::plus::kHitOrder for Plus).
// None outside the window or the shell, and in non-full modes.
inline Target hit_target(const ShellLayout& L, int x, int y) {
  if (L.mode != Mode::Full) return Target::None;
  if (!(x >= 0 && y >= 0 && x < L.w && y < L.h)) return Target::None;
  if (x < L.shell_x || y < L.shell_y || int64_t(x) >= int64_t(L.shell_x) + L.shell_w || int64_t(y) >= int64_t(L.shell_y) + L.shell_h)
    return Target::None;
  int64_t pX = int64_t(x) * 8 + 4, pY = int64_t(y) * 8 + 4;
  if (L.kind == ShellKind::Plus) return detail::hit_target_plus(L, pX, pY);
  for (const char* t : spec::kHitOrder) {
    if (std::strcmp(t, "dpad") == 0) {
      if (detail::in_box(detail::shell_box(L, spec::kDpadRect), pX, pY)) return Target::Dpad;
    } else if (std::strcmp(t, "a") == 0) {
      if (detail::in_circle(detail::button_circle(L, "a"), pX, pY)) return Target::A;
    } else if (std::strcmp(t, "b") == 0) {
      if (detail::in_circle(detail::button_circle(L, "b"), pX, pY)) return Target::B;
    } else if (std::strcmp(t, "start") == 0) {
      if (detail::in_pill(detail::shell_pill(L, detail::pill_by_id("start")), pX, pY)) return Target::Start;
    } else if (std::strcmp(t, "select") == 0) {
      if (detail::in_pill(detail::shell_pill(L, detail::pill_by_id("select")), pX, pY)) return Target::Select;
    } else if (std::strcmp(t, "menu") == 0) {
      if (detail::in_box(detail::menu_box(L), pX, pY)) return Target::Menu;
    } else if (std::strcmp(t, "hints") == 0) {
      if (detail::in_circle(detail::hints_circle(L), pX, pY)) return Target::Hints;
    }
  }
  return Target::None;
}

// The button bits (d-pad 0..3, a 4, b 5, start 6, select 7; plus: x 8, y 9, l1 10, r1 11, l2 12, r2 13, l3 18, r3 19; menu 192).
// The d-pad rule is the web padBits: past a quarter of the half width, and the weaker axis only past three fifths of the stronger one.
inline int target_bits(const ShellLayout& L, Target t, int x, int y) {
  const bool is_plus = L.kind == ShellKind::Plus;
  switch (t) {
    case Target::Dpad: {
      const int* dr = is_plus ? spec::plus::kDpadRect : spec::kDpadRect;
      const int dz_den = is_plus ? spec::plus::kDpadDeadzoneDen : spec::kDpadDeadzoneDen;
      detail::Box r = detail::shell_box(L, dr);
      int64_t pX = int64_t(x) * 8 + 4, pY = int64_t(y) * 8 + 4;
      int64_t dx2 = 2 * pX - (r.x0 + r.x1), dy2 = 2 * pY - (r.y0 + r.y1), w = r.x1 - r.x0, h = r.y1 - r.y0;
      const int64_t ax = dx2 < 0 ? -dx2 : dx2, ay = dy2 < 0 ? -dy2 : dy2;
      if (ax * 5 <= ay * 3) dx2 = 0;
      if (ay * 5 <= ax * 3) dy2 = 0;
      int bits = 0;
      if (dx2 * dz_den < -w) bits |= 1 << (is_plus ? spec::plus::kDpadBitL : spec::kDpadBitL);
      if (dx2 * dz_den > w) bits |= 1 << (is_plus ? spec::plus::kDpadBitR : spec::kDpadBitR);
      if (dy2 * dz_den < -h) bits |= 1 << (is_plus ? spec::plus::kDpadBitU : spec::kDpadBitU);
      if (dy2 * dz_den > h) bits |= 1 << (is_plus ? spec::plus::kDpadBitD : spec::kDpadBitD);
      return bits;
    }
    case Target::A: return 1 << (is_plus ? detail::plus_button_by_id("a")->bit : detail::button_by_id("a").bit);
    case Target::B: return 1 << (is_plus ? detail::plus_button_by_id("b")->bit : detail::button_by_id("b").bit);
    case Target::X: return is_plus ? (1 << detail::plus_button_by_id("x")->bit) : 0;
    case Target::Y: return is_plus ? (1 << detail::plus_button_by_id("y")->bit) : 0;
    case Target::L1: return is_plus ? (1 << detail::plus_wing_by_id("l1")->bit) : 0;
    case Target::R1: return is_plus ? (1 << detail::plus_wing_by_id("r1")->bit) : 0;
    case Target::L2: return is_plus ? (1 << detail::plus_wing_by_id("l2")->bit) : 0;
    case Target::R2: return is_plus ? (1 << detail::plus_wing_by_id("r2")->bit) : 0;
    case Target::L3: return is_plus ? (1 << detail::plus_click_by_id("l3")->bit) : 0;
    case Target::R3: return is_plus ? (1 << detail::plus_click_by_id("r3")->bit) : 0;
    case Target::Start: return 1 << (is_plus ? detail::plus_pill_by_id("start")->bit : detail::pill_by_id("start").bit);
    case Target::Select: return 1 << (is_plus ? detail::plus_pill_by_id("select")->bit : detail::pill_by_id("select").bit);
    case Target::Menu: return is_plus ? spec::plus::kNativeOnlyMenuBits : spec::kNativeOnlyMenuBits;
    case Target::StickL:
    case Target::StickR:
    case Target::Hints:
    case Target::None: break;
  }
  return 0;
}

// Integer analog stick deflection (-127..127) for a pointer at window pixel (x, y) on StickL or StickR (Plus only).
inline void stick_axes(const ShellLayout& L, Target t, int x, int y, int& out_x, int& out_y) {
  out_x = 0; out_y = 0;
  if (L.kind != ShellKind::Plus || L.mode != Mode::Full) return;
  if (t != Target::StickL && t != Target::StickR) return;
  const spec::plus::Stick& s = spec::plus::kSticks[t == Target::StickL ? 0 : 1];
  const int64_t shw = L.shell_w;
  const int64_t cx = int64_t(L.shell_x) * 8 + q3(shw, s.cx);
  const int64_t cy = int64_t(L.shell_y) * 8 + q3(shw, s.cy);
  const int64_t travel = std::max<int64_t>(1, q3(shw, s.travel_r));
  const int64_t lim = travel * 64;
  int64_t dx = int64_t(x) * 8 + 4 - cx;
  int64_t dy = int64_t(y) * 8 + 4 - cy;
  if (dx > lim) dx = lim; else if (dx < -lim) dx = -lim;
  if (dy > lim) dy = lim; else if (dy < -lim) dy = -lim;
  const int64_t d2 = dx * dx + dy * dy;
  const int64_t t2 = travel * travel;
  int64_t rx, ry;
  if (d2 > t2) {
    const int64_t d = (int64_t)detail::isqrt64((uint64_t)d2);
    rx = dx * 32767 / d;
    ry = dy * 32767 / d;
  } else {
    rx = dx * 32767 / travel;
    ry = dy * 32767 / travel;
  }
  if (rx > 32767) rx = 32767; else if (rx < -32767) rx = -32767;
  if (ry > 32767) ry = 32767; else if (ry < -32767) ry = -32767;
  out_x = detail::stick_axis_value((int)rx, s.deadzone_raw);
  out_y = detail::stick_axis_value((int)ry, s.deadzone_raw);
}

// Up to 10 simultaneous pointers (mouse id -1, touch ids = finger ids). Pure state; the SDL frontend feeds it window pixels.
//   down   hit-tests; a down on Hints returns true (the caller toggles the hint labels) and is not stored. A down on None stores nothing.
//          A Menu pointer is stored with no bits (menu_held reports it). StickL/StickR pointers capture analog axes (-127..127).
//          Other pointers add their bits to the one-shot latch.
//   move   a pointer captured on the d-pad recomputes its bits (even off the rect) and latches only new bits;
//          a pointer captured on StickL or StickR recomputes its clamped analog axes (even off the circle).
//   game_bits  the OR of the non-Menu pointers; take_latched  returns and clears the latch, so a press shorter than a tick still lands.
class PointerSet {
 public:
  static constexpr int kMax = 10;

  bool down(const ShellLayout& L, int64_t id, int x, int y) {
    up(id);
    Target t = hit_target(L, x, y);
    if (t == Target::Hints) return true;
    if (t == Target::None || n_ >= kMax) return false;
    int bits = (t == Target::Menu || t == Target::StickL || t == Target::StickR) ? 0 : target_bits(L, t, x, y);
    e_[n_++] = {id, t, bits};
    latched_ |= bits;
    if (t == Target::StickL) stick_axes(L, t, x, y, axes_[0], axes_[1]);
    else if (t == Target::StickR) stick_axes(L, t, x, y, axes_[2], axes_[3]);
    return false;
  }
  void move(const ShellLayout& L, int64_t id, int x, int y) {
    for (int i = 0; i < n_; ++i) {
      if (e_[i].id != id) continue;
      if (e_[i].t == Target::Dpad) {
        int nb = target_bits(L, Target::Dpad, x, y);
        latched_ |= nb & ~e_[i].bits;
        e_[i].bits = nb;
      } else if (e_[i].t == Target::StickL) {
        stick_axes(L, Target::StickL, x, y, axes_[0], axes_[1]);
      } else if (e_[i].t == Target::StickR) {
        stick_axes(L, Target::StickR, x, y, axes_[2], axes_[3]);
      }
      return;
    }
  }
  void up(int64_t id) {
    for (int i = 0; i < n_; ++i) {
      if (e_[i].id != id) continue;
      const Target t = e_[i].t;
      for (int j = i + 1; j < n_; ++j) e_[j - 1] = e_[j];
      --n_;
      if (t == Target::StickL) {
        bool other = false;
        for (int j = 0; j < n_; ++j) if (e_[j].t == Target::StickL) other = true;
        if (!other) { axes_[0] = 0; axes_[1] = 0; }
      } else if (t == Target::StickR) {
        bool other = false;
        for (int j = 0; j < n_; ++j) if (e_[j].t == Target::StickR) other = true;
        if (!other) { axes_[2] = 0; axes_[3] = 0; }
      }
      return;
    }
  }
  void clear() { n_ = 0; latched_ = 0; axes_[0] = axes_[1] = axes_[2] = axes_[3] = 0; }
  int game_bits() const {
    int b = 0;
    for (int i = 0; i < n_; ++i) if (e_[i].t != Target::Menu) b |= e_[i].bits;
    return b;
  }
  void stick_axes_out(int out[4]) const {
    for (int i = 0; i < 4; ++i) out[i] = axes_[i];
  }
  int axis(int i) const { return (i >= 0 && i < 4) ? axes_[i] : 0; }
  bool menu_held() const {
    for (int i = 0; i < n_; ++i) if (e_[i].t == Target::Menu) return true;
    return false;
  }
  int take_latched() { int b = latched_; latched_ = 0; return b; }
  int count() const { return n_; }

 private:
  struct Entry { int64_t id; Target t; int bits; };
  Entry e_[kMax] = {};
  int n_ = 0;
  int latched_ = 0;
  int axes_[4] = {0, 0, 0, 0};
};

// Window pixel -> output pixel (HiDPI-safe): x*out/win in int64, clamped to [0, out-1]; win <= 0 gives 0.
inline int window_to_output(int x, int win, int out) {
  if (win <= 0 || out <= 0) return 0;
  int64_t v = int64_t(x) * out / win;
  if (v < 0) v = 0;
  if (v > out - 1) v = out - 1;
  return (int)v;
}

}  // namespace ember::shell
