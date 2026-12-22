// Ember Pocket handheld status bar: the row above the picture (LED, name, stripe, time, Wi-Fi, battery) drawn with the shell rasterizer's
// integer helpers (header-only, no SDL, no console core, no clock or file access). plan_STATUS_BAR.md is the contract.
//
// Same rules as shell_raster.hpp: integer-only (no float, no <cmath>), every product int64_t, identical pixels on x64 and ARM64.
// The row is a pure function of (layout, palette, Readings, title, calm): draw_row() paints one state, row_dirty() says which part of the
// row two states differ in, so a caller can redraw only that rectangle (and the result equals a full redraw).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "shell_raster.hpp"

namespace ember::shell::bar {
using namespace ember::shell::detail;

// ---- type: strokes on a centre-line grid, 14 units high; r = corner radius in units, cut = a box that is not drawn
struct St { char kind; int8_t a, b, c, d; int8_t tl, tr, br, bl; int8_t cx0, cy0, cx1, cy1; };  // half units
// kind 'l': line a,b - c,d.  'r': rounded-rect outline a,b - c,d with corner radii and a cut box.  'o': dot at a,b
struct Gl { char ch; int8_t w; int8_t n; St s[5]; };   // w: centre-line width in half units
#define LN(a,b,c,d) {'l',a,b,c,d,0,0,0,0,0,0,0,0}
#define RR(a,b,c,d,tl,tr,br,bl,x0,y0,x1,y1) {'r',a,b,c,d,tl,tr,br,bl,x0,y0,x1,y1}
#define DT(a,b) {'o',a,b,0,0,0,0,0,0,0,0,0,0}
#define RO(a,b,c,d,tl,tr,br,bl) {'r',a,b,c,d,tl,tr,br,bl,99,99,99,99}
static const Gl kGlyphs[] = {
  {'0',16,1,{RO(0,0,16,28,8,8,8,8)}},
  {'1',16,2,{LN(9,0,9,28),LN(3,6,9,0)}},
  {'2',16,3,{RR(0,0,16,16,8,8,8,8,-9,8,13,40),LN(14,13,0,28),LN(0,28,16,28)}},
  {'3',16,2,{RR(0,0,16,14,7,7,7,7,-9,6,7,40),RR(0,14,16,28,7,7,7,7,-9,-9,7,22)}},
  {'4',16,3,{LN(11,0,0,20),LN(0,20,16,20),LN(11,0,11,28)}},
  {'5',16,3,{LN(15,0,2,0),LN(2,0,1,12),RR(0,11,16,28,8,8,8,8,-9,13,6,22)}},
  {'6',16,2,{RR(0,0,16,28,8,8,8,8,8,6,40,16),RO(0,11,16,28,8,8,8,8)}},
  {'7',16,2,{LN(0,0,16,0),LN(16,0,6,28)}},
  {'8',16,2,{RO(1,0,15,13,6,6,6,6),RO(0,13,16,28,7,7,7,7)}},
  {'9',16,2,{RO(0,0,16,17,8,8,8,8),RR(0,0,16,28,8,8,8,8,-9,12,8,22)}},
  {'A',18,3,{LN(0,28,9,0),LN(9,0,18,28),LN(3,19,15,19)}},
  {'B',16,2,{RO(0,0,15,14,0,7,7,0),RO(0,14,16,28,0,7,7,0)}},
  {'C',16,1,{RR(0,0,16,28,8,8,8,8,9,8,40,20)}},
  {'D',16,1,{RO(0,0,16,28,0,9,9,0)}},
  {'E',13,4,{LN(0,0,0,28),LN(0,0,13,0),LN(0,14,11,14),LN(0,28,13,28)}},
  {'F',13,3,{LN(0,0,0,28),LN(0,0,13,0),LN(0,14,11,14)}},
  {'G',16,3,{RR(0,0,16,28,8,8,8,8,9,8,40,15),LN(9,15,16,15),LN(16,15,16,20)}},
  {'H',16,3,{LN(0,0,0,28),LN(16,0,16,28),LN(0,14,16,14)}},
  {'I',0,1,{LN(0,0,0,28)}},
  {'J',12,2,{RR(0,0,12,28,7,7,7,7,-9,-9,40,20),LN(12,0,12,21)}},
  {'K',16,3,{LN(0,0,0,28),LN(15,0,0,17),LN(6,11,16,28)}},
  {'L',12,2,{LN(0,0,0,28),LN(0,28,12,28)}},
  {'M',20,4,{LN(0,28,0,0),LN(0,0,10,17),LN(10,17,20,0),LN(20,0,20,28)}},
  {'N',16,3,{LN(0,28,0,0),LN(0,0,16,28),LN(16,28,16,0)}},
  {'O',17,1,{RO(0,0,17,28,8,8,8,8)}},
  {'P',15,2,{LN(0,0,0,28),RO(0,0,15,16,0,8,8,0)}},
  {'Q',17,2,{RO(0,0,17,28,8,8,8,8),LN(10,21,18,30)}},
  {'R',16,3,{LN(0,0,0,28),RO(0,0,15,15,0,7,7,0),LN(8,15,16,28)}},
  {'S',16,2,{RR(0,0,16,14,7,7,7,7,8,7,40,40),RR(0,14,16,28,7,7,7,7,-9,-9,8,21)}},
  {'T',16,2,{LN(0,0,16,0),LN(8,0,8,28)}},
  {'U',16,3,{RR(0,0,16,28,8,8,8,8,-9,-9,40,19),LN(0,0,0,20),LN(16,0,16,20)}},
  {'V',18,2,{LN(0,0,9,28),LN(9,28,18,0)}},
  {'W',24,4,{LN(0,0,6,28),LN(6,28,12,4),LN(12,4,18,28),LN(18,28,24,0)}},
  {'X',16,2,{LN(0,0,16,28),LN(16,0,0,28)}},
  {'Y',16,3,{LN(0,0,8,14),LN(16,0,8,14),LN(8,14,8,28)}},
  {'Z',16,3,{LN(0,0,16,0),LN(16,0,0,28),LN(0,28,16,28)}},
  {':',0,2,{DT(0,9),DT(0,21)}},
  {'.',0,1,{DT(0,27)}},
  {',',2,1,{LN(2,26,0,31)}},
  {'?',15,3,{RR(0,0,15,15,7,7,7,7,-9,7,8,40),LN(7,15,7,19),DT(7,27)}},
  {'/',11,1,{LN(11,0,0,28)}},
  {'(',6,1,{RR(0,-2,14,30,7,7,7,7,6,-9,40,40)}},
  {')',6,1,{RR(-8,-2,6,30,7,7,7,7,-20,-9,0,40)}},
  {'\'',0,1,{LN(0,0,0,6)}},
  {'-',9,1,{LN(0,15,9,15)}},
  {'!',0,2,{LN(0,0,0,18),DT(0,27)}},
  {'+',12,2,{LN(0,15,12,15),LN(6,9,6,21)}},
  {'%',18,3,{RO(0,0,7,10,3,3,3,3),RO(11,18,18,28,3,3,3,3),LN(15,1,3,27)}},
  {'&',18,3,{RO(2,0,12,12,5,5,5,5),RO(0,12,13,28,7,7,7,7),LN(9,12,18,28)}},
};
#undef LN
#undef RR
#undef DT
#undef RO
inline const Gl* glyph(char c) {
  if (c >= 'a' && c <= 'z') c = (char)(c - 32);
  for (const Gl& g : kGlyphs) if (g.ch == c) return &g;
  return nullptr;
}

// half unit -> window px (whole), so every horizontal and vertical stroke has crisp edges
inline int64_t uq(int v, int cap, int sw) { return rdiv((int64_t)v * (cap - sw), 28); }

struct LineS {   // a capsule: round caps
  int64_t x0, y0, x1, y1, hs;
  bool operator()(int64_t X, int64_t Y) const {
    int64_t vx = x1 - x0, vy = y1 - y0, px = X - x0, py = Y - y0, L2 = vx * vx + vy * vy, t = px * vx + py * vy;
    if (t <= 0 || L2 == 0) return px * px + py * py <= hs * hs;
    if (t >= L2) { px = X - x1; py = Y - y1; return px * px + py * py <= hs * hs; }
    int64_t cr = px * vy - py * vx;
    return cr * cr <= hs * hs * L2;
  }
};
struct GlyphS {  // the union of a glyph's strokes, so overlapping strokes never double their alpha
  const Gl* g; int64_t ox, oy, hs; int cap, sw;   // ox, oy: Q3 of the centre-line origin
  bool operator()(int64_t X, int64_t Y) const {
    for (int i = 0; i < g->n; ++i) {
      const St& s = g->s[i];
      auto q = [&](int v) { return uq(v, cap, sw) * 8; };
      if (s.kind == 'o') {
        int64_t dx = X - (ox + q(s.a)), dy = Y - (oy + q(s.b)), r = hs + hs / 4;
        if (dx * dx + dy * dy <= r * r) return true;
      } else if (s.kind == 'l') {
        if (LineS{ox + q(s.a), oy + q(s.b), ox + q(s.c), oy + q(s.d), hs}(X, Y)) return true;
      } else {
        int64_t x0 = ox + q(s.a), y0 = oy + q(s.b), x1 = ox + q(s.c), y1 = oy + q(s.d);
        if (s.cx0 != 99 && X > ox + q(s.cx0) && X < ox + q(s.cx1) && Y > oy + q(s.cy0) && Y < oy + q(s.cy1)) continue;
        const int8_t rr[4] = {s.tl, s.tr, s.br, s.bl};
        int64_t ro[4], ri[4];
        for (int c = 0; c < 4; ++c) { int64_t r = (int64_t)rr[c] * (cap - sw) * 8 / 28; ro[c] = r + hs; ri[c] = std::max<int64_t>(0, r - hs); if (!r) ro[c] = hs; }
        if (RRectS(x0 - hs, y0 - hs, x1 + hs, y1 + hs, ro)(X, Y) && !RRectS(x0 + hs, y0 + hs, x1 - hs, y1 - hs, ri)(X, Y)) return true;
      }
    }
    return false;
  }
};
inline int track(int cap) { return std::max(1, (cap + 4) / 8); }                 // with the +1 below: 3 px between strokes at cap 16
inline int glyph_adv(const Gl* g, int cap, int sw) { return (int)uq(g->w, cap, sw) + sw + track(cap) + 1; }
inline int text_w(const char* s, int cap, int sw) {
  int w = 0; const char* p = s;
  for (; *p; ++p) { const Gl* g = glyph(*p); w += g ? glyph_adv(g, cap, sw) : cap / 2; }
  return p == s ? 0 : w - track(cap) - 1;
}
// draws with the cap box's top-left corner at whole pixel (x, y); returns the width
inline int text(Canvas& c, int x, int y, const char* s, int cap, int sw, uint32_t rgb, int alpha) {
  int x0 = x;
  for (const char* p = s; *p; ++p) {
    const Gl* g = glyph(*p);
    if (!g) { x += cap / 2; continue; }
    GlyphS S{g, (int64_t)x * 8 + sw * 4, (int64_t)y * 8 + sw * 4, (int64_t)sw * 4, cap, sw};
    int w = (int)uq(g->w, cap, sw) + sw;
    fill(c, (x - 2) * 8, (y - 2) * 8, (x + w + 3) * 8, (y + cap + 3) * 8, S, Paint::flat(rgb), alpha);
    x += w + track(cap) + 1;
  }
  return x - x0;
}


// ---- readouts ----
struct Readings {
  int battery = -1;          // percent 0..100, -1 = no battery icon
  bool power = false;        // on the charger
  int wifi = -1;             // -1 = no Wi-Fi slot, 0 = off, 1..3 = arcs
  int hh = -1, mm = 0;       // -1 = the clock is hidden (unset)
  bool h12 = false;
  bool hot = false;          // the thermometer
  bool busy = false;         // a save or a download: the LED turns amber
  int pulse = 255;           // low battery: alpha of the slow pulse, 255 = steady
  bool operator==(const Readings& o) const {
    return battery == o.battery && power == o.power && wifi == o.wifi && hh == o.hh && mm == o.mm && h12 == o.h12 && hot == o.hot &&
           busy == o.busy && pulse == o.pulse;
  }
  bool operator!=(const Readings& o) const { return !(*this == o); }
};

struct Tone { uint32_t text, faint, warn, crit; int a_text, a_ghost, a_stripe; };
inline Tone tone(const spec::Palette& p) {   // the dark bezel needs less ink than the light shell's bezel for the same contrast
  const bool light = ((p.bezel >> 8) & 0xFF) > 0x30;
  return {p.label, p.label, spec::kFixedNameHi, p.led_on, light ? 255 : 200, light ? 96 : 70, light ? 200 : 150};
}

inline int wifi_w(int u) { return u * 20 / 16 / 2 * 2; }
inline void wifi(Canvas& c, int x, int cy, int cap, int sw, int bars, const Tone& t, uint32_t bg) {
  // dot and three arcs in a 90 degree fan, centre at the bottom of the cap box
  const int w = wifi_w(cap);
  const int64_t X0 = (int64_t)x * 8 + w * 4, Y0 = (int64_t)(cy + cap / 2) * 8 - 8, step = (int64_t)cap * 8 / 4 + 2;
  const int64_t hs = sw * 4;
  auto arc = [&](int i, int alpha) {
    int64_t r = step * i + 4, ro = r + hs, ri = r - hs;
    auto S = [=](int64_t X, int64_t Y) { int64_t dx = X - X0, dy = Y0 - Y, d = dx * dx + dy * dy; return dy >= iabs(dx) && d <= ro * ro && d >= ri * ri; };
    fill(c, X0 - ro, Y0 - ro, X0 + ro, Y0, S, Paint::flat(t.text), alpha);
  };
  const bool off = bars == 0;
  const int64_t dr = hs + 3;
  fill_circle(c, X0, Y0 - dr + 6, dr, Paint::flat(t.text), off ? t.a_ghost : t.a_text);
  for (int i = 1; i <= 3; ++i) arc(i, !off && i <= bars ? t.a_text : t.a_ghost);
  if (off) {
    int64_t h = (int64_t)cap * 4 - 4;
    int64_t yc = (int64_t)cy * 8;
    LineS k{X0 - h, yc - h, X0 + h, yc + h, hs * 2 + 2}, s{X0 - h, yc - h, X0 + h, yc + h, hs};
    fill(c, X0 - h - 24, yc - h - 24, X0 + h + 24, yc + h + 24, k, Paint::flat(bg), 255);
    fill(c, X0 - h - 24, yc - h - 24, X0 + h + 24, yc + h + 24, s, Paint::flat(t.text), t.a_text * 3 / 4);
  }
}

inline int battery_w(int cap) { return cap * 28 / 16 / 2 * 2 + 3; }
inline void battery(Canvas& c, int x, int cy, int cap, int sw, int pct, bool power, int pulse, const Tone& t, uint32_t bg) {
  const int w = battery_w(cap) - 3, h = cap - 2 + (cap % 2), y = cy - h / 2, gap = 2, line = std::max(1, sw - 1) + (cap >= 14 ? 0 : 0);
  const bool crit = !power && pct <= 10, low = !power && pct <= 20;
  const uint32_t fg = crit ? t.crit : low ? t.warn : t.text;
  const int64_t q = 8, r = (int64_t)h * 8 * 5 / 16;
  const int64_t ro[4] = {r, r, r, r}, rin = std::max<int64_t>(8, r - line * 8), ri[4] = {rin, rin, rin, rin};
  RRectS O(x * q, y * q, (x + w) * q, (y + h) * q, ro), I((x + line) * q, (y + line) * q, (x + w - line) * q, (y + h - line) * q, ri);
  const int a_ink = crit ? 255 : low ? std::max(t.a_text, 220) : t.a_text, a_line = low ? a_ink : t.a_text * 5 / 8;
  fill(c, x * q, y * q, (x + w) * q, (y + h) * q, [&](int64_t X, int64_t Y) { return O(X, Y) && !I(X, Y); }, Paint::flat(fg), a_line * pulse / 255);
  const int nh = h * 6 / 14 / 2 * 2;
  const int64_t nr[4] = {0, 8 + 4, 8 + 4, 0};
  fill_rrect(c, (x + w + 1) * q, (cy - nh / 2) * q, (x + w + 3) * q, (cy + nh / 2) * q, nr, Paint::flat(fg), a_line * pulse / 255);
  const int in = line + gap, iw = w - 2 * in, fw = std::max(pct > 0 ? 2 : 0, (iw * std::min(100, pct) + 50) / 100);
  if (fw > 0) fill_rrect(c, (x + in) * q, (y + in) * q, (x + in + fw) * q, (y + h - in) * q, std::max<int64_t>(4, rin - gap * 8), Paint::flat(fg), a_ink * pulse / 255);
  if (power) {  // the bolt: the text colour (amber means attention, and charging is not), on a keyline of the bezel's colour
    const int64_t bh = (int64_t)(h + 4) * 4, bx = (int64_t)x * 8 + w * 4, by = (int64_t)cy * 8;
    auto bolt = [&](int64_t grow) {
      return [=](int64_t X, int64_t Y) {
        // two triangles mirrored through the centre
        int64_t dx = X - bx, dy = Y - by;
        for (int m = 0; m < 2; ++m) {
          int64_t u = m ? -dx : dx, v = m ? -dy : dy;           // upper half: from (bh*3/8, -bh) down to (-bh*5/8, +bh/8) and (+bh/8, bh/8)
          if (v <= bh / 8 + grow && v >= -bh - grow) {
            int64_t p = v + bh, H = bh + bh / 8;                 // 0 at the tip
            int64_t xl = bh * 3 / 8 - p * bh / H - grow * 3 / 2, xr = bh * 3 / 8 - p * (bh / 4) / H + grow * 3 / 2;
            if (u >= xl && u <= xr) return true;
          }
        }
        return false;
      };
    };
    fill(c, bx - bh * 2, by - bh - 32, bx + bh * 2, by + bh + 32, bolt(12), Paint::flat(bg), 255);
    fill(c, bx - bh * 2, by - bh - 32, bx + bh * 2, by + bh + 32, bolt(0), Paint::flat(t.text), 255);
  }
}

inline int heat_w(int cap) { return cap * 10 / 16 / 2 * 2; }
inline void heat(Canvas& c, int x, int cy, int cap, int sw, const Tone& t, uint32_t bg) {   // a thermometer: bulb, stem, the column three quarters up
  const int w = heat_w(cap), y = cy - cap / 2 - 1, h = cap + 2;
  const int64_t cx = (int64_t)x * 8 + w * 4, r = (int64_t)w * 4, by = (int64_t)(y + h) * 8 - r, tw = (int64_t)(sw + 1) * 8, top = (int64_t)y * 8;
  auto stem = [=](int64_t hw) { return [=](int64_t X, int64_t Y) { return LineS{cx, top + tw, cx, by, hw}(X, Y); }; };
  fill(c, cx - r, top, cx + r, by + r, [&](int64_t X, int64_t Y) { int64_t dx = X - cx, dy = Y - by; return dx * dx + dy * dy <= r * r || stem(tw)(X, Y); }, Paint::flat(t.crit), 235);
  fill(c, cx - r, top, cx + r, (int64_t)cy * 8, stem(tw - (int64_t)sw * 6), Paint::flat(bg), 255);
}


inline void clock_text(const Readings& r, char* out) {   // out: at least 8 bytes
  int h = r.hh;
  if (r.h12) { h = h % 12; if (h == 0) h = 12; }
  int n = 0;
  if (h >= 10) out[n++] = (char)('0' + h / 10); else if (!r.h12) out[n++] = '0';
  out[n++] = (char)('0' + h % 10); out[n++] = ':'; out[n++] = (char)('0' + r.mm / 10 % 10); out[n++] = (char)('0' + r.mm % 10); out[n] = 0;
}

// ---- where everything sits ----
constexpr int kTitleMax = 63;
struct RowGeom {
  int cap = 0, sw = 0, cy = 0, y = 0, gap = 0, wide = 0;
  bool corner = false;
  bool has_bat = false, has_num = false, has_wifi = false, has_time = false, has_heat = false;
  int bat_x = 0, num_x = 0, wifi_x = 0, time_x = 0, heat_x = 0;
  int num_w = 0, time_w = 0;
  char num_s[8] = {}, time_s[8] = {};
  int group_x = 0;            // the left edge of the right group (the row's right edge when it is empty)
  // left part (not in corner mode)
  int led_x = 0, led_d = 0, name_x = 0, name_w = 0, stripe_x0 = 0, stripe_x1 = 0;
  bool wordmark = true;
  char title[kTitleMax + 4] = {};
};

inline void int_text(int v, char* out) {   // v in 0..999
  int n = 0;
  if (v >= 100) out[n++] = (char)('0' + v / 100 % 10);
  if (v >= 10) out[n++] = (char)('0' + v / 10 % 10);
  out[n++] = (char)('0' + v % 10);
  out[n] = 0;
}

inline RowGeom make_geom(const ShellLayout& L, const Readings& r, const char* title_in) {
  RowGeom g;
  const int cap = L.cap, sw = L.stroke;
  g.cap = cap; g.sw = sw; g.corner = L.corner;
  g.gap = cap * 14 / 16; g.wide = cap * 5 / 4;
  g.cy = L.row.y0 + 4 + cap / 2; g.y = g.cy - cap / 2;
  const int rx1 = L.corner ? L.w - cap * 3 / 2 : L.row.x1, rx0 = L.row.x0;
  int x = rx1;
  auto fits = [&](int w) { return !L.corner || x - w >= rx0; };
  if (r.battery >= 0) {
    const int w = battery_w(cap);
    if (fits(w)) {
      g.has_bat = true; x -= w; g.bat_x = x;
      if (!r.power && r.battery <= 20) {
        int_text(r.battery > 100 ? 100 : r.battery, g.num_s);
        g.num_w = text_w(g.num_s, cap, sw);
        if (fits(g.gap / 2 + g.num_w + g.gap)) { g.has_num = true; x -= g.gap / 2 + g.num_w; g.num_x = x; }
      }
      x -= g.gap;
    }
  }
  if (r.wifi >= 0 && fits(wifi_w(cap))) { g.has_wifi = true; x -= wifi_w(cap); g.wifi_x = x; x -= g.gap; }
  if (r.hh >= 0) {
    clock_text(r, g.time_s);
    g.time_w = text_w(g.time_s, cap, sw);
    if (fits(g.time_w)) { g.has_time = true; x -= g.time_w; g.time_x = x; x -= g.gap; }
  }
  if (r.hot && fits(heat_w(cap))) { g.has_heat = true; x -= heat_w(cap); g.heat_x = x; x -= g.gap; }
  g.group_x = (x == rx1) ? rx1 : x + g.gap;
  if (L.corner) return g;
  const int right = g.group_x - (x == rx1 ? 0 : g.wide) ;   // the stripe ends a gap short of the group
  int lx = rx0;
  g.led_x = lx; g.led_d = cap * 3 / 4;
  lx += g.led_d + g.gap;
  g.name_x = lx;
  const bool has_title = title_in && *title_in;
  if (!has_title) {
    g.wordmark = true;
    const int k = std::max(2, (cap + 4) / 5), k2 = std::max(1, k / 2);
    g.name_w = (19 * k) + g.gap * 3 / 4 + (33 * k2);
  } else {
    g.wordmark = false;
    int n = 0;
    for (const char* p = title_in; *p && n < kTitleMax; ++p) g.title[n++] = (unsigned char)*p < 32 || (unsigned char)*p > 126 ? ' ' : *p;
    g.title[n] = 0;
    while (n > 0 && g.title[n - 1] == ' ') g.title[--n] = 0;
    const int maxw = right - lx - g.wide - 2 * cap;
    if (text_w(g.title, cap, sw) > maxw) {
      while (n > 1) {
        g.title[--n] = 0;
        while (n > 0 && g.title[n - 1] == ' ') g.title[--n] = 0;
        char q[kTitleMax + 4];
        std::memcpy(q, g.title, (size_t)n); std::memcpy(q + n, "...", 4);
        if (text_w(q, cap, sw) <= maxw) { std::memcpy(g.title, q, (size_t)n + 4); break; }
      }
    }
    g.name_w = text_w(g.title, cap, sw);
  }
  g.stripe_x0 = lx + g.name_w + g.wide;
  g.stripe_x1 = right;
  return g;
}

// ---- the row ----
inline void draw_wordmark(Canvas& c, const RowGeom& g, const spec::Palette& pal) {
  const int cap = g.cap;
  const int k = std::max(2, (cap + 4) / 5), k2 = std::max(1, k / 2);
  int lx = g.name_x;
  const int w1 = 19 * k, w2 = 33 * k2;
  draw_text(c, (int64_t)lx * 8 + (int64_t)w1 * 4, (int64_t)g.cy * 8, "EMBER", k, 0, spec::kFixedNameHi, 255, false, 0, 0);
  lx += w1 + g.gap * 3 / 4;
  draw_text(c, (int64_t)lx * 8 + (int64_t)w2 * 4, (int64_t)g.cy * 8, "POCKET", k2, k2 * 2, pal.label, 255, false, 0, 0);
}

// Paint one state of the row into `c`, clipped to c's clip rect. The caller has already put the bezel colour under the clip rect.
inline void draw_row(const ShellLayout& L, const spec::Palette& pal, const Readings& r, const char* title, Canvas& c, bool calm = false) {
  if (!L.bar) return;
  const RowGeom g = make_geom(L, r, title);
  Tone t = tone(pal);
  const uint32_t bg = pal.bezel;
  const int cap = g.cap, sw = g.sw, cy = g.cy, y = g.y;
  const int pulse = calm ? 255 : r.pulse;
  if (g.has_bat) {
    battery(c, g.bat_x, cy, cap, sw, r.battery, r.power, pulse, t, bg);
    if (g.has_num) text(c, g.num_x, y, g.num_s, cap, sw, r.battery <= 10 ? t.crit : t.warn, (r.battery <= 10 ? 255 : std::max(t.a_text, 220)) * pulse / 255);
  }
  if (g.has_wifi) wifi(c, g.wifi_x, cy, cap, sw, r.wifi, t, bg);
  if (g.has_time) text(c, g.time_x, y, g.time_s, cap, sw, t.text, t.a_text);
  if (g.has_heat) heat(c, g.heat_x, cy, cap, sw, t, bg);
  if (g.corner) return;
  fill_circle(c, (int64_t)g.led_x * 8 + g.led_d * 4, (int64_t)cy * 8, (int64_t)g.led_d * 4, Paint::flat(r.busy ? spec::kFixedNameHi : pal.led_on), 255);
  if (g.wordmark) draw_wordmark(c, g, pal);
  else text(c, g.name_x, y, g.title, cap, sw, t.text, t.a_text);
  if (g.stripe_x1 - g.stripe_x0 >= cap * 2) {
    const int th = std::max(1, cap / 8), lg = th + th / 2, top = cy - (2 * th + lg) / 2;
    for (int i = 0; i < 2; ++i) {
      const int y0 = top + i * (th + lg);
      fill_rrect(c, (int64_t)g.stripe_x0 * 8, (int64_t)y0 * 8, (int64_t)g.stripe_x1 * 8, (int64_t)(y0 + th) * 8, (int64_t)th * 4,
                 Paint::flat(i ? pal.stripe_2 : pal.stripe_1), t.a_stripe);
    }
  }
}

// The whole row from scratch: bezel colour under the row rect, then the row (never touches pixels outside L.row).
inline void render_row(const ShellLayout& L, const spec::Palette& pal, const Readings& r, const char* title, Canvas& cv, bool calm = false) {
  if (!L.bar) return;
  Canvas c = cv;
  c.cx0 = std::max(c.cx0, L.row.x0); c.cy0 = std::max(c.cy0, L.row.y0);
  c.cx1 = std::min(c.cx1, L.row.x1); c.cy1 = std::min(c.cy1, L.row.y1);
  if (c.cx0 >= c.cx1 || c.cy0 >= c.cy1) return;
  const uint32_t bz = pack(pal.bezel);
  for (int yy = c.cy0; yy < c.cy1; ++yy) for (int xx = c.cx0; xx < c.cx1; ++xx) c.px[(size_t)yy * c.w + xx] = bz;
  draw_row(L, pal, r, title, c, calm);
}

inline bool title_eq(const char* a, const char* b) { return std::strcmp(a ? a : "", b ? b : "") == 0; }

// The window rect in which the rows of two states differ (empty when identical); redrawing exactly that rect (bezel colour first, then
// draw_row clipped to it) gives the same pixels as render_row of the new state. Anything that moves other items gives the whole row.
inline IRect row_dirty(const ShellLayout& L, const Readings& a, const char* ta, const Readings& b, const char* tb, bool calm = false) {
  const IRect none{0, 0, 0, 0};
  if (!L.bar) return none;
  const RowGeom ga = make_geom(L, a, ta), gb = make_geom(L, b, tb);
  const int pa = calm ? 255 : a.pulse, pb = calm ? 255 : b.pulse;
  const bool te = L.corner || title_eq(ta, tb), be = L.corner || a.busy == b.busy;   // the corner row has neither a name nor an LED
  if (a.battery == b.battery && a.power == b.power && a.wifi == b.wifi && a.hh == b.hh && a.mm == b.mm && a.h12 == b.h12 && a.hot == b.hot &&
      be && pa == pb && te) return none;
  const bool same_geo = ga.has_bat == gb.has_bat && ga.has_num == gb.has_num && ga.has_wifi == gb.has_wifi && ga.has_time == gb.has_time &&
                        ga.has_heat == gb.has_heat && ga.group_x == gb.group_x && ga.bat_x == gb.bat_x && ga.num_x == gb.num_x &&
                        ga.wifi_x == gb.wifi_x && ga.time_x == gb.time_x && ga.heat_x == gb.heat_x && ga.stripe_x0 == gb.stripe_x0 &&
                        ga.stripe_x1 == gb.stripe_x1 && ga.name_w == gb.name_w && ga.wordmark == gb.wordmark;
  if (!same_geo || !te) return L.row;
  IRect d{L.row.x1, L.row.y0, L.row.x0, L.row.y1};
  auto add = [&](int x0, int x1) { d.x0 = std::min(d.x0, std::max(L.row.x0, x0 - 3)); d.x1 = std::max(d.x1, std::min(L.row.x1, x1 + 4)); };
  if (a.battery != b.battery || a.power != b.power || pa != pb) {
    add(gb.has_num ? gb.num_x : gb.bat_x, gb.bat_x + battery_w(gb.cap));
  }
  if (a.wifi != b.wifi) add(gb.wifi_x, gb.wifi_x + wifi_w(gb.cap));
  if (a.hh != b.hh || a.mm != b.mm || a.h12 != b.h12) add(gb.time_x, gb.time_x + gb.time_w);
  if (a.hot != b.hot) add(gb.heat_x, gb.heat_x + heat_w(gb.cap));
  if (!be) add(gb.led_x, gb.led_x + gb.led_d);
  if (d.x0 >= d.x1) return none;
  return d;
}

// Redraw `dirty` (a rect from row_dirty, inside L.row) with the new state.
inline void redraw_rect(const ShellLayout& L, const spec::Palette& pal, const Readings& r, const char* title, Canvas& cv, const IRect& dirty, bool calm = false) {
  Canvas c = cv;
  c.cx0 = std::max(c.cx0, std::max(L.row.x0, dirty.x0)); c.cy0 = std::max(c.cy0, std::max(L.row.y0, dirty.y0));
  c.cx1 = std::min(c.cx1, std::min(L.row.x1, dirty.x1)); c.cy1 = std::min(c.cy1, std::min(L.row.y1, dirty.y1));
  if (c.cx0 >= c.cx1 || c.cy0 >= c.cy1) return;
  const uint32_t bz = pack(pal.bezel);
  for (int yy = c.cy0; yy < c.cy1; ++yy) for (int xx = c.cx0; xx < c.cx1; ++xx) c.px[(size_t)yy * c.w + xx] = bz;
  draw_row(L, pal, r, title, c, calm);
}

}  // namespace ember::shell::bar
