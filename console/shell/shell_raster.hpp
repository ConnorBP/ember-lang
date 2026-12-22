// Ember Pocket virtual console border: deterministic integer rasterizer and window compositor (header-only, no SDL, no console core).
// draw_border() paints the shell art described by shell_spec.inc into an ABGR8888 canvas (R | G<<8 | B<<16 | 0xFF<<24);
// compose_window() puts the 160x144 screen into a layout's screen rect (nearest neighbour). Identical output on every CPU.
//
// Rules (keep them when editing; same as shell_layout.hpp):
//   * Integer-only: no <cmath>, no float or double anywhere in this header.
//   * Every product is int64_t (Q3 x Q16 reaches 2^34). No `long` (32-bit on MinGW). No `>>` on signed values; floor division is explicit.
//   * Glyph indexing goes through unsigned char (char is unsigned on AArch64, signed on x64).
//   * FNV is always over R,G,B bytes in that order, never over uint32 memory.
//   * Coverage: 4x4 sub-samples at offsets 1,3,5,7 of 8 inside each pixel; a pixel whose four corners are all inside a convex shape counts 16/16.
//     Blend: out = (src*a + dst*(256-a) + 128) >> 8 on unsigned values with a = cov*16*alpha/255.
#pragma once

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>

#include "shell_layout.hpp"

namespace ember::shell {

struct Canvas {
  uint32_t* px = nullptr;
  int w = 0, h = 0;
  int cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;  // clip rect, x1/y1 exclusive; always inside [0,w) x [0,h)
};

inline Canvas make_canvas(uint32_t* px, int w, int h) {
  Canvas c;
  c.px = px; c.w = std::max(0, w); c.h = std::max(0, h);
  c.cx1 = c.w; c.cy1 = c.h;
  return c;
}

struct State {
  int pressed_bits = 0;     // button bits of the last tick (d-pad 0..3, A 4, B 5, START 6, SELECT 7)
  bool menu_down = false;
  bool hints_on = true;
};

namespace detail {

namespace font {
#include "console_font.inc"
}

inline int64_t fdiv(int64_t a, int64_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }  // b > 0
inline int64_t fdiv8(int64_t a) { return fdiv(a, 8); }
inline int64_t cdiv8(int64_t a) { return -fdiv(-a, 8); }
inline int64_t rdiv(int64_t a, int64_t b) { return a >= 0 ? (a + b / 2) / b : -((-a + b / 2) / b); }
inline int64_t iabs(int64_t v) { return v < 0 ? -v : v; }
inline uint32_t pack(uint32_t rgb) {  // 0xRRGGBB -> canvas pixel
  return ((rgb >> 16) & 0xFFu) | (rgb & 0xFF00u) | ((rgb & 0xFFu) << 16) | 0xFF000000u;
}
inline uint32_t mul_color(uint32_t rgb, int mul) {  // each channel * mul / 256
  uint32_t r = ((rgb >> 16) & 0xFFu) * (uint32_t)mul / 256u, g = ((rgb >> 8) & 0xFFu) * (uint32_t)mul / 256u, b = (rgb & 0xFFu) * (uint32_t)mul / 256u;
  return (r << 16) | (g << 8) | b;
}

// A flat colour, or a vertical gradient c0 -> c1 over [top, top+span) in Q3 evaluated at the pixel row centre.
struct Paint {
  uint32_t c0 = 0, c1 = 0;
  int64_t top = 0, span = 1;
  bool grad = false;
  static Paint flat(uint32_t rgb) { Paint p; p.c0 = p.c1 = rgb; return p; }
  uint32_t at(int64_t y) const {
    if (!grad) return c0;
    int64_t t = std::min<int64_t>(std::max<int64_t>(y * 8 + 4 - top, 0), span);
    uint32_t out = 0;
    for (int sh = 16; sh >= 0; sh -= 8) {
      int64_t a = (c0 >> sh) & 0xFF, b = (c1 >> sh) & 0xFF;
      int64_t v = b >= a ? a + (b - a) * t / span : a - (a - b) * t / span;
      out |= (uint32_t)v << sh;
    }
    return out;
  }
};

inline void blend_px(uint32_t& dst, uint32_t rgb, unsigned a) {  // a in 0..256
  unsigned sr = (rgb >> 16) & 0xFFu, sg = (rgb >> 8) & 0xFFu, sb = rgb & 0xFFu;
  unsigned dr = dst & 0xFFu, dg = (dst >> 8) & 0xFFu, db = (dst >> 16) & 0xFFu;
  unsigned r = (sr * a + dr * (256u - a) + 128u) / 256u;
  unsigned g = (sg * a + dg * (256u - a) + 128u) / 256u;
  unsigned b = (sb * a + db * (256u - a) + 128u) / 256u;
  dst = r | (g << 8) | (b << 16) | 0xFF000000u;
}

// Fill the convex shape `inside(X, Y)` (Q3 window coordinates) within the Q3 bbox, clipped to the canvas clip rect.
template <class F>
inline void fill(Canvas& c, int64_t qx0, int64_t qy0, int64_t qx1, int64_t qy1, const F& inside, const Paint& paint, int alpha) {
  if (alpha <= 0 || !c.px) return;
  if (alpha > 255) alpha = 255;
  int64_t x0 = std::max<int64_t>(fdiv8(qx0), c.cx0), x1 = std::min<int64_t>(cdiv8(qx1), c.cx1);
  int64_t y0 = std::max<int64_t>(fdiv8(qy0), c.cy0), y1 = std::min<int64_t>(cdiv8(qy1), c.cy1);
  for (int64_t y = y0; y < y1; ++y) {
    uint32_t rgb = paint.at(y);
    uint32_t* row = c.px + y * c.w;
    int64_t Y = y * 8;
    for (int64_t x = x0; x < x1; ++x) {
      int64_t X = x * 8;
      int cov;
      if (inside(X, Y) && inside(X + 7, Y) && inside(X, Y + 7) && inside(X + 7, Y + 7)) {
        cov = 16;
      } else {
        cov = 0;
        for (int j = 1; j < 8; j += 2)
          for (int i = 1; i < 8; i += 2) cov += inside(X + i, Y + j) ? 1 : 0;
        if (!cov) continue;
      }
      unsigned a = (unsigned)(cov * 16 * alpha / 255);
      blend_px(row[x], rgb, a);
    }
  }
}

// ---- shapes (Q3 coordinates) ----
struct RRectS {
  int64_t x0, y0, x1, y1, r[4];  // TL TR BR BL
  RRectS(int64_t ax0, int64_t ay0, int64_t ax1, int64_t ay1, const int64_t* rr) : x0(ax0), y0(ay0), x1(ax1), y1(ay1) {
    int64_t m = std::max<int64_t>(0, std::min(ax1 - ax0, ay1 - ay0) / 2);
    for (int i = 0; i < 4; ++i) r[i] = std::min(std::max<int64_t>(rr[i], 0), m);
  }
  bool operator()(int64_t X, int64_t Y) const {
    if (X < x0 || X >= x1 || Y < y0 || Y >= y1) return false;
    int64_t cx, cy, dx, dy;
    cx = x0 + r[0]; cy = y0 + r[0];
    if (X < cx && Y < cy) { dx = X - cx; dy = Y - cy; return dx * dx + dy * dy <= r[0] * r[0]; }
    cx = x1 - r[1]; cy = y0 + r[1];
    if (X > cx && Y < cy) { dx = X - cx; dy = Y - cy; return dx * dx + dy * dy <= r[1] * r[1]; }
    cx = x1 - r[2]; cy = y1 - r[2];
    if (X > cx && Y > cy) { dx = X - cx; dy = Y - cy; return dx * dx + dy * dy <= r[2] * r[2]; }
    cx = x0 + r[3]; cy = y1 - r[3];
    if (X < cx && Y > cy) { dx = X - cx; dy = Y - cy; return dx * dx + dy * dy <= r[3] * r[3]; }
    return true;
  }
};
struct CircleS {
  int64_t cx, cy, r;
  bool operator()(int64_t X, int64_t Y) const { int64_t dx = X - cx, dy = Y - cy; return dx * dx + dy * dy <= r * r; }
};
// dir 0 = apex points left (base to the right), 1 = right, 2 = up, 3 = down.
struct TriS {
  int64_t ax, ay, len, half;
  int dir;
  bool operator()(int64_t X, int64_t Y) const {
    int64_t u, v;
    switch (dir) {
      case 0: u = X - ax; v = iabs(Y - ay); break;
      case 1: u = ax - X; v = iabs(Y - ay); break;
      case 2: u = Y - ay; v = iabs(X - ax); break;
      default: u = ay - Y; v = iabs(X - ax); break;
    }
    return u >= 0 && u <= len && v * len <= u * half;
  }
};
// RotRRect: mandatory order (1) box reject, (2) corner test on the excess values / 256. lx = dx*c + dy*s, ly = -dx*s + dy*c.
struct RotS {
  int64_t cx, cy, hx, hy, r, c, s;
  bool operator()(int64_t X, int64_t Y) const {
    int64_t dx = X - cx, dy = Y - cy;
    int64_t lx = iabs(dx * c + dy * s), ly = iabs(-dx * s + dy * c);
    if (lx > hx * 65536 || ly > hy * 65536) return false;
    int64_t ex = lx - (hx - r) * 65536, ey = ly - (hy - r) * 65536;
    if (ex > 0 && ey > 0) {
      int64_t a = ex / 256, b = ey / 256, rr = r * 256;
      return a * a + b * b <= rr * rr;
    }
    return true;
  }
};
// A string drawn with the 3x5 console font: glyph cell k px, advance 4k+track px, box centred on (cx, cy), optionally rotated.
struct TextS {
  int64_t cx, cy, c, s;
  int n, k, track;
  const char* str;
  int64_t width_px() const { return (int64_t)n * 3 * k + (int64_t)(n - 1) * (k + track); }
  bool operator()(int64_t X, int64_t Y) const {
    int64_t dx = X - cx, dy = Y - cy;
    int64_t lx = fdiv(dx * c + dy * s, 65536), ly = fdiv(-dx * s + dy * c, 65536);
    int64_t W8 = width_px() * 8, H8 = 5LL * k * 8;
    int64_t u = lx + W8 / 2, v = ly + H8 / 2;
    if (u < 0 || u >= W8 || v < 0 || v >= H8) return false;
    int64_t adv8 = (4LL * k + track) * 8, cell8 = 3LL * k * 8, k8 = (int64_t)k * 8;
    int64_t i = u / adv8, w = u - i * adv8;
    if (i >= n || w >= cell8) return false;
    int ch = (unsigned char)str[i];
    if (ch >= 'a' && ch <= 'z') ch -= 32;
    if (ch < 32 || ch > 126) ch = '?';
    int col = (int)(w / k8), row = (int)(v / k8);
    return ((font::kFont3x5[ch - 32] >> (3 * (4 - row) + (2 - col))) & 1) != 0;
  }
};

inline void fill_rrect(Canvas& c, int64_t x0, int64_t y0, int64_t x1, int64_t y1, const int64_t* r, const Paint& p, int alpha) {
  fill(c, x0, y0, x1, y1, RRectS(x0, y0, x1, y1, r), p, alpha);
}
inline void fill_rrect(Canvas& c, int64_t x0, int64_t y0, int64_t x1, int64_t y1, int64_t r, const Paint& p, int alpha) {
  const int64_t rr[4] = {r, r, r, r};
  fill_rrect(c, x0, y0, x1, y1, rr, p, alpha);
}
inline void fill_circle(Canvas& c, int64_t cx, int64_t cy, int64_t r, const Paint& p, int alpha) {
  fill(c, cx - r, cy - r, cx + r, cy + r, CircleS{cx, cy, r}, p, alpha);
}
inline void fill_rot(Canvas& c, const RotS& s, const Paint& p, int alpha) {
  int64_t ex = (iabs(s.c) * s.hx + iabs(s.s) * s.hy) / 65536 + 8, ey = (iabs(s.s) * s.hx + iabs(s.c) * s.hy) / 65536 + 8;
  fill(c, s.cx - ex, s.cy - ey, s.cx + ex, s.cy + ey, s, p, alpha);
}
inline void draw_text(Canvas& c, int64_t cx, int64_t cy, const char* str, int k, int track, uint32_t rgb, int alpha, bool rot, int cs, int sn) {
  int n = (int)std::strlen(str);
  if (n <= 0) return;
  k = std::max(1, k);
  TextS t{cx, cy, rot ? cs : 65536, rot ? sn : 0, n, k, std::max(0, track), str};
  int64_t hw = t.width_px() * 4, hh = 5LL * k * 4;
  if (!rot) {  // snap the box to whole pixels so the glyph cells stay crisp
    t.cx = fdiv8(cx - hw + 4) * 8 + hw;
    t.cy = fdiv8(cy - hh + 4) * 8 + hh;
  }
  int64_t ex = (iabs(t.c) * hw + iabs(t.s) * hh) / 65536 + 8, ey = (iabs(t.s) * hw + iabs(t.c) * hh) / 65536 + 8;
  fill(c, t.cx - ex, t.cy - ey, t.cx + ex, t.cy + ey, t, Paint::flat(rgb), alpha);
}

inline int text_k(int64_t shw, int cap) { return (int)std::max<int64_t>(1, px(shw, cap) / 5); }

}  // namespace detail

// The bezel art of a layout with the status bar: one flat bezel to every window edge, and the dark well as a thin outline around the picture
// (none where the picture touches the window edge). No body, no rounded corners, no page strip, nothing to crop. The row itself is drawn by status_bar.hpp.
inline void draw_bar_base(const ShellLayout& L, const spec::Palette& pal, Canvas& cv) {
  using namespace detail;
  const uint32_t bz = pack(pal.bezel);
  for (int y = cv.cy0; y < cv.cy1; ++y) {
    uint32_t* row = cv.px + (size_t)y * cv.w;
    for (int x = cv.cx0; x < cv.cx1; ++x) row[x] = bz;
  }
  if (L.cells <= 0) return;
  const Rect& s = L.screen;
  const int64_t e = L.frame <= 0 ? 0 : std::min<int64_t>(std::min(L.frame, 2), std::max(1, L.cells / 2));   // a picture on the window's edge has no outline there
  fill_rrect(cv, (s.x - e) * 8, (s.y - (L.corner ? 0 : 2)) * 8, (s.x + s.w + e) * 8, (s.y + s.h + (L.under > 0 ? e : 0)) * 8, (e + 1) * 8,
             Paint::flat(spec::kFixedWell), 255);
}

// Paint the whole border into `canvas` (clipped to canvas.clip). A Bare layout is just the `bare` colour.
inline void draw_border(const ShellLayout& L, const spec::Palette& pal, const State& st, Canvas& cv) {
  using namespace detail;
  using spec::Col;
  if (L.bar) { draw_bar_base(L, pal, cv); return; }
  const uint32_t page = L.mode == Mode::Bare ? spec::kFixedBare : pal.page;
  {
    uint32_t pg = pack(page);
    int64_t y1 = cv.cy1;
    for (int64_t y = cv.cy0; y < y1; ++y) {
      uint32_t* row = cv.px + y * cv.w;
      for (int64_t x = cv.cx0; x < cv.cx1; ++x) row[x] = pg;
    }
  }
  if (L.mode == Mode::Bare) return;
  // Handheld: nothing of the art goes at or below the bezel's bottom edge.
  Canvas c = cv;
  if (L.mode == Mode::Handheld && L.crop_y < c.cy1) c.cy1 = std::max(c.cy0, L.crop_y);

  const int64_t shw = L.shell_w;
  const int64_t ox = int64_t(L.shell_x) * 8, oy = int64_t(L.shell_y) * 8;
  auto QX = [&](int cu) { return ox + q3(shw, cu); };
  auto QY = [&](int cu) { return oy + q3(shw, cu); };
  auto S = [&](int cu) { return q3(shw, cu); };
  auto COL = [&](Col k) { return spec::color(pal, k); };

  // body
  {
    Paint p; p.grad = true; p.c0 = COL(spec::kShellGradient[0]); p.c1 = COL(spec::kShellGradient[1]);
    p.top = oy; p.span = std::max<int64_t>(1, int64_t(L.shell_h) * 8);
    int64_t r[4] = {S(spec::kShellRadii[0]), S(spec::kShellRadii[1]), S(spec::kShellRadii[2]), S(spec::kShellRadii[3])};
    fill_rrect(c, ox, oy, ox + int64_t(L.shell_w) * 8, oy + int64_t(L.shell_h) * 8, r, p, 255);
  }
  // bezel
  {
    int64_t r[4] = {S(spec::kBezelRadii[0]), S(spec::kBezelRadii[1]), S(spec::kBezelRadii[2]), S(spec::kBezelRadii[3])};
    fill_rrect(c, QX(spec::kBezelRect[0]), QY(spec::kBezelRect[1]), QX(spec::kBezelRect[2]), QY(spec::kBezelRect[3]), r,
               Paint::flat(COL(spec::kBezelColor)), 255);
  }
  // well
  fill_rrect(c, QX(spec::kWellRect[0]), QY(spec::kWellRect[1]), QX(spec::kWellRect[2]), QY(spec::kWellRect[3]), S(spec::kWellRadius),
             Paint::flat(COL(spec::kWellColor)), 255);

  // stripe group (all-or-nothing)
  if (L.mode == Mode::Full || L.stripe) {
    int64_t sx0 = L.shell_x + px(shw, spec::kStripeRect[0]), sx1 = L.shell_x + px(shw, spec::kStripeRect[2]);
    int64_t yc = (QY(spec::kStripeRect[1]) + QY(spec::kStripeRect[3])) / 2;
    int64_t gap = px(shw, spec::kStripeGap);
    int64_t x = sx0;
    int64_t d = px(shw, spec::kStripeLedD);
    fill_circle(c, x * 8 + d * 4, yc, d * 4, Paint::flat(COL(spec::kStripeLedColor)), 255);
    x += d + gap;
    for (const auto& it : spec::kStripeName) {
      if (!it.text) { x += px(shw, it.gap); continue; }
      int k = text_k(shw, it.cap), track = (int)px(shw, it.track);
      TextS probe{0, 0, 65536, 0, (int)std::strlen(it.text), k, track, it.text};
      int64_t w = probe.width_px();
      draw_text(c, x * 8 + w * 4, yc, it.text, k, track, COL(it.color), 255, false, 0, 0);
      x += w;
    }
    x += gap;
    int64_t th = px(shw, spec::kStripeLinesThick), lg = px(shw, spec::kStripeLinesGap);
    if (th >= 1 && x < sx1) {
      int64_t top = yc - (2 * th + lg) * 4;
      for (int i = 0; i < 2; ++i) {
        int64_t y0 = top + i * (th + lg) * 8;
        fill_rrect(c, x * 8, y0, sx1 * 8, y0 + th * 8, S(spec::kStripeLinesRadius), Paint::flat(COL(spec::kStripeLinesColors[i])), 255);
      }
    }
  }
  if (L.mode != Mode::Full) return;

  const int pressed = st.pressed_bits;
  const uint32_t kBlack = spec::kFixedBlack;
  const int pdy = (int)S(spec::kPressDy);
  auto pressed_color = [&](uint32_t rgb, bool down) { return down ? mul_color(rgb, spec::kPressMul) : rgb; };

  // d-pad: shadow, bars, hub, pressed arms, arrows
  {
    const int* R = spec::kDpadRect;
    const int lo = spec::kDpadBarLo, hi = spec::kDpadBarHi;
    const int64_t br = S(spec::kDpadBarRadius), ar = S(spec::kDpadArmRadius);
    const int64_t rr[4] = {br, br, br, br};
    const int64_t dy = S(spec::kDpadShadowDy);
    auto bar_h = [&](int64_t d) { return RRectS(QX(R[0]), QY(R[1] + lo) + d, QX(R[2]), QY(R[1] + hi) + d, rr); };
    auto bar_v = [&](int64_t d) { return RRectS(QX(R[0] + lo), QY(R[1]) + d, QX(R[0] + hi), QY(R[3]) + d, rr); };
    for (int pass = 0; pass < 2; ++pass) {  // pass 0: shadow, pass 1: bars
      int64_t d = pass == 0 ? dy : 0;
      RRectS h = bar_h(d), v = bar_v(d);
      auto both = [&](int64_t X, int64_t Y) { return h(X, Y) || v(X, Y); };
      fill(c, QX(R[0]), QY(R[1]) + d, QX(R[2]), QY(R[3]) + d, both, Paint::flat(pass == 0 ? kBlack : COL(spec::kDpadColor)),
           pass == 0 ? spec::kAlphaShadow : 255);
    }
    const int hx = spec::kDpadHub[0], hy = spec::kDpadHub[1], hr = spec::kDpadHub[2];
    fill_circle(c, QX(hx), QY(hy), S(hr), Paint::flat(kBlack), spec::kAlphaHub);
    // arms: left, right, up, down (bits 0..3)
    const int64_t arm[4][4] = {
        {QX(R[0]), QY(R[1] + lo), QX(R[0] + lo), QY(R[1] + hi)},
        {QX(R[2] - lo), QY(R[1] + lo), QX(R[2]), QY(R[1] + hi)},
        {QX(R[0] + lo), QY(R[1]), QX(R[0] + hi), QY(R[1] + lo)},
        {QX(R[0] + lo), QY(R[3] - lo), QX(R[0] + hi), QY(R[3])},
    };
    for (int i = 0; i < 4; ++i)
      if (pressed & (1 << i)) fill_rrect(c, arm[i][0], arm[i][1], arm[i][2], arm[i][3], ar, Paint::flat(spec::kFixedWhite), spec::kAlphaArmDown);
    // arrows: apex shifted outward from each arm centre, base towards the hub
    const int64_t len = S(spec::kDpadArrowLen), half = S(spec::kDpadArrowHalf), sh = S(spec::kDpadArrowShift);
    for (int i = 0; i < 4; ++i) {
      int64_t ax = (arm[i][0] + arm[i][2]) / 2, ay = (arm[i][1] + arm[i][3]) / 2;
      if (i == 0) ax -= sh; else if (i == 1) ax += sh; else if (i == 2) ay -= sh; else ay += sh;
      TriS t{ax, ay, len, half, i};
      fill(c, std::min(ax, ax + (i == 1 ? -len : i == 0 ? len : 0)) - half, std::min(ay, ay + (i == 3 ? -len : i == 2 ? len : 0)) - half,
           std::max(ax, ax + (i == 1 ? -len : i == 0 ? len : 0)) + half, std::max(ay, ay + (i == 3 ? -len : i == 2 ? len : 0)) + half, t,
           Paint::flat(spec::kFixedArrow), spec::kAlphaArrow);
    }
  }

  // B, then A: shadow, fill (pressed: darker and lower), letter
  for (const auto& b : spec::kButtons) {
    bool down = (static_cast<unsigned>(pressed) >> b.bit) & 1u;
    int64_t cx = QX(b.cx), cy = QY(b.cy) + (down ? pdy : 0), r = S(b.r);
    fill_circle(c, cx, QY(b.cy) + S(b.shadow_dy), r, Paint::flat(kBlack), spec::kAlphaShadow);
    fill_circle(c, cx, cy, r, Paint::flat(pressed_color(COL(b.color), down)), 255);
    draw_text(c, cx, cy, b.text, text_k(shw, b.cap), 0, spec::kFixedWhite, spec::kAlphaAbText, false, 0, 0);
  }

  // pills: shadow, stadium, rotated label
  auto pill_shape = [&](const spec::Pill& p, int64_t dy) {
    int64_t hx = S(p.hx), hy = S(p.hy);
    return RotS{QX(p.cx), QY(p.cy) + dy, hx, hy, std::min(hx, hy), p.cos_q16, p.sin_q16};
  };
  auto pill_local = [&](const spec::Pill& p, int lx, int ly, int64_t& wx, int64_t& wy) {  // pill-local cu -> world Q3
    int64_t a = S(lx), b = S(ly);
    wx = QX(p.cx) + rdiv(a * p.cos_q16 - b * p.sin_q16, 65536);
    wy = QY(p.cy) + rdiv(a * p.sin_q16 + b * p.cos_q16, 65536);
  };
  for (const auto& p : spec::kPills) {
    bool down = (static_cast<unsigned>(pressed) >> p.bit) & 1u;
    fill_rot(c, pill_shape(p, S(p.shadow_dy)), Paint::flat(kBlack), spec::kAlphaShadow);
    fill_rot(c, pill_shape(p, down ? pdy : 0), Paint::flat(pressed_color(COL(p.color), down)), 255);
    int64_t wx, wy;
    pill_local(p, p.label_dx, p.label_dy, wx, wy);
    draw_text(c, wx, wy, p.label, text_k(shw, p.label_cap), (int)px(shw, p.label_track), COL(p.label_color), 255, true, p.cos_q16, p.sin_q16);
  }

  // grille
  {
    int64_t hx = S(spec::kGrilleSlotHalf[0]), hy = S(spec::kGrilleSlotHalf[1]);
    for (int i = 0; i < 6; ++i) {
      int64_t a = S(spec::kGrilleSlotX[i]);
      RotS s{QX(spec::kGrilleC[0]) + rdiv(a * spec::kGrilleCosQ16, 65536), QY(spec::kGrilleC[1]) + rdiv(a * spec::kGrilleSinQ16, 65536),
             hx, hy, std::min(hx, hy), spec::kGrilleCosQ16, spec::kGrilleSinQ16};
      fill_rot(c, s, Paint::flat(COL(spec::kGrilleColor)), spec::kGrilleAlpha);
    }
  }

  // MENU (native-only)
  {
    const int* R = spec::kNativeOnlyMenuRect;
    int64_t dy = st.menu_down ? pdy : 0;
    int64_t r = S(spec::kNativeOnlyMenuRadius);
    fill_rrect(c, QX(R[0]), QY(R[1]) + S(spec::kPills[0].shadow_dy), QX(R[2]), QY(R[3]) + S(spec::kPills[0].shadow_dy), r, Paint::flat(kBlack), spec::kAlphaShadow);
    fill_rrect(c, QX(R[0]), QY(R[1]) + dy, QX(R[2]), QY(R[3]) + dy, r,
               Paint::flat(pressed_color(COL(spec::kNativeOnlyMenuColor), st.menu_down)), 255);
    draw_text(c, (QX(R[0]) + QX(R[2])) / 2, (QY(R[1]) + QY(R[3])) / 2 + dy, spec::kNativeOnlyMenuLabel, text_k(shw, spec::kNativeOnlyMenuCap),
              0, COL(spec::kNativeOnlyMenuTextColor), 255, false, 0, 0);
  }
  // ? (native-only)
  {
    const int* C = spec::kNativeOnlyHintsCircle;
    fill_circle(c, QX(C[0]), QY(C[1]) + S(spec::kPills[0].shadow_dy), S(C[2]), Paint::flat(kBlack), spec::kAlphaShadow);
    fill_circle(c, QX(C[0]), QY(C[1]), S(C[2]), Paint::flat(COL(spec::kNativeOnlyHintsColor)), 255);
    draw_text(c, QX(C[0]), QY(C[1]), spec::kNativeOnlyHintsGlyph, text_k(shw, spec::kNativeOnlyHintsCap), 0,
              COL(spec::kNativeOnlyHintsTextColor), 255, false, 0, 0);
  }
  // hint labels
  if (st.hints_on) {
    for (const auto& h : spec::kHintLabels) {
      int64_t wx = QX(h.x), wy = QY(h.y);
      bool rot = false;
      int cs = 0, sn = 0;
      if (h.pill_local) {
        const spec::Pill* pp = nullptr;
        for (const auto& p : spec::kPills) if (std::strcmp(p.id, h.target) == 0) pp = &p;
        if (!pp) continue;
        pill_local(*pp, h.x, h.y, wx, wy);
        rot = true; cs = pp->cos_q16; sn = pp->sin_q16;
      }
      draw_text(c, wx, wy, h.text, text_k(shw, h.cap), 0, COL(h.color), h.alpha, rot, cs, sn);
    }
  }
}

// Paint only the window rect `region` (clipped to the canvas): the same pixels a full draw_border would put there.
inline void draw_border_region(const ShellLayout& L, const spec::Palette& pal, const State& st, Canvas& cv, const IRect& region) {
  Canvas c = cv;
  c.cx0 = std::max(c.cx0, region.x0); c.cy0 = std::max(c.cy0, region.y0);
  c.cx1 = std::min(c.cx1, region.x1); c.cy1 = std::min(c.cy1, region.y1);
  if (c.cx0 >= c.cx1 || c.cy0 >= c.cy1) return;
  draw_border(L, pal, st, c);
}

// Window = border (or the `bare` colour when border is null) with the 160x144 screen nearest-neighbour scaled into L.screen (clipped to the window).
// screen is ABGR8888 (R | G<<8 | B<<16); rgb_out is W*H*3 bytes.
inline void compose_window(const ShellLayout& L, const uint32_t* border, const uint32_t* screen, int W, int H, uint8_t* rgb_out) {
  if (W <= 0 || H <= 0 || !rgb_out) return;
  const size_t n = (size_t)W * (size_t)H;
  for (size_t i = 0; i < n; ++i) {
    uint32_t p = border ? border[i] : detail::pack(spec::kFixedBare);
    rgb_out[i * 3 + 0] = (uint8_t)(p & 0xFF);
    rgb_out[i * 3 + 1] = (uint8_t)((p >> 8) & 0xFF);
    rgb_out[i * 3 + 2] = (uint8_t)((p >> 16) & 0xFF);
  }
  const Rect& s = L.screen;
  if (!screen || s.w <= 0 || s.h <= 0) return;
  int64_t x0 = std::max<int64_t>(0, s.x), x1 = std::min<int64_t>(W, int64_t(s.x) + s.w);
  int64_t y0 = std::max<int64_t>(0, s.y), y1 = std::min<int64_t>(H, int64_t(s.y) + s.h);
  for (int64_t y = y0; y < y1; ++y) {
    int64_t sy = (y - s.y) * kSrcH / s.h;
    for (int64_t x = x0; x < x1; ++x) {
      int64_t sx = (x - s.x) * kSrcW / s.w;
      uint32_t p = screen[sy * kSrcW + sx];
      uint8_t* o = rgb_out + ((size_t)y * (size_t)W + (size_t)x) * 3;
      o[0] = (uint8_t)(p & 0xFF); o[1] = (uint8_t)((p >> 8) & 0xFF); o[2] = (uint8_t)((p >> 16) & 0xFF);
    }
  }
}

// FNV-1a 32 over the R,G,B bytes of a canvas, or over a packed RGB byte buffer.
inline uint32_t fnv_canvas_rgb(const uint32_t* px, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; ++i) {
    h = (h ^ (px[i] & 0xFFu)) * 16777619u;
    h = (h ^ ((px[i] >> 8) & 0xFFu)) * 16777619u;
    h = (h ^ ((px[i] >> 16) & 0xFFu)) * 16777619u;
  }
  return h;
}
inline uint32_t fnv_rgb_bytes(const uint8_t* b, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 16777619u;
  return h;
}

}  // namespace ember::shell
