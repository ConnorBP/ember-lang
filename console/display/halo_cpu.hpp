// The cells and the halo of a picture in memory, worked out on the processor (plan_ARM_SPEED.md P1 and P1n): the passes of display.js and ref.py in floats, so that
// a picture the processor made needs two small uploads and one pass. cells = 160x144 RGBA (the look-up table's colours), halo = 80x72 RGBA.
//
// cells(): the colours through kern::pal_rgba (NEON 16 pixels at a time, with its plain twin), then the light each 80x72 texel gives off, added up in
// whole numbers (the 4 emissions squared, at most 4 x 65025) and turned into a float once. It has a plain twin of its own, cells_plain(), that the other
// targets use and the test compares with cells_neon(): the outputs and the light are equal byte for byte. The halo's loops are plain C++ written so that
// the compiler makes them vector code (build with -fno-math-errno for the square roots, and -ffp-contract=off: no fused operation, so the vector code and
// the scalar code give the same floats). It is not an Ember game's business: no game sees it. The first version is in console/tests/halo_reference.hpp,
// where the test keeps it as the reference.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "../kern/kern.hpp"
#include "display_core.hpp"

namespace ember::display {

class HaloCpu {
 public:
  // The table's colours for every cell, and the light each 80x72 texel gives off. False: nothing glows (or want_light is false).
  // lut = build_lut's table (kLutBytes), level = the backlight 0..100, plane = the light plane or nullptr, out = 160x144 words.
  bool cells(const uint8_t* lut, const uint8_t* fb, int level, const uint8_t* plane, uint32_t* out, bool want_light) {
#ifdef KERN_NEON
    return cells_t<true>(lut, fb, level, plane, out, want_light);
#else
    return cells_t<false>(lut, fb, level, plane, out, want_light);
#endif
  }
  bool cells_plain(const uint8_t* lut, const uint8_t* fb, int level, const uint8_t* plane, uint32_t* out, bool want_light) {
    return cells_t<false>(lut, fb, level, plane, out, want_light);
  }
#ifdef KERN_NEON
  bool cells_neon(const uint8_t* lut, const uint8_t* fb, int level, const uint8_t* plane, uint32_t* out, bool want_light) {
    return cells_t<true>(lut, fb, level, plane, out, want_light);
  }
#endif
  // The light of the last cells() call: 80x72 texels, three channels, and which rows hold any (the test reads them).
  const float* light(int c, int y) const { return e_[c][y]; }
  bool lit_row(int y) const { return lit_[y]; }

  // From the light of cells(): both levels, their strengths k1 and k2, light / (k1 + k2), sqrt-coded. out = 80x72 RGBA bytes, alpha 255.
  void halo(const PresetDef& P, double k1, double k2, uint8_t* out) {
    double w1d[5], w2d[5];
    gauss9(P.sig1, w1d);
    gauss9(P.sig2, w2d);
    float w1[5], w2[5];
    for (int i = 0; i < 5; ++i) { w1[i] = (float)w1d[i]; w2[i] = (float)w2d[i]; }
    const float f1 = (float)(k1 / (k1 + k2)), f2 = (float)(k2 / (k1 + k2));
    static const float zero[80] = {};
    bool la[72], ld[36];                                    // rows that hold light after the first blur (level 1) and the second (level 2)
    for (int y = 0; y < 72; ++y) { la[y] = false; for (int k = -4; k <= 4; ++k) la[y] = la[y] || lit_[std::clamp(y + k, 0, 71)]; }
    std::memset(ld, 0, sizeof ld);
    for (int c = 0; c < 3; ++c) {
      for (int y = 0; y < 72; ++y) if (lit_[y]) across<80>(e_[c][y], h_[y], w1);
      for (int y = 0; y < 72; ++y) {
        if (!la[y]) { std::memset(a_[y], 0, sizeof a_[y]); std::memset(r_[y], 0, sizeof r_[y]); continue; }
        const float* t[9];
        for (int k = 0; k < 9; ++k) { const int r = std::clamp(y + k - 4, 0, 71); t[k] = lit_[r] ? h_[r] : zero; }
        down<80>(t, a_[y], w1);
        root<80>(a_[y], r_[y]);
      }
      if (k2 > 0) {
        bool lc[36];
        for (int y = 0; y < 36; ++y) {
          lc[y] = la[2 * y] || la[2 * y + 1];
          if (!lc[y]) continue;
          float s[40];
          const float *p = r_[2 * y], *q = r_[2 * y + 1];
          for (int x = 0; x < 40; ++x) { const float v = 0.25f * (p[2 * x] + p[2 * x + 1] + q[2 * x] + q[2 * x + 1]); s[x] = v * v; }
          const float L = 0.5f * (p[0] + q[0]), R = 0.5f * (p[79] + q[79]);   // past the edge the last column of level 1 repeats
          across<40>(s, c_[y], w2, L * L, R * R);
        }
        for (int y = 0; y < 36; ++y) {
          bool on = false;
          const float* t[9];
          for (int k = 0; k < 9; ++k) { const int r = std::clamp(y + k - 4, 0, 35); on = on || lc[r]; t[k] = lc[r] ? c_[r] : zero; }
          ld[y] = on;
          if (!on) { std::memset(d_[y], 0, sizeof d_[y]); continue; }
          float d[40], m[42];
          down<40>(t, d, w2);
          root<40>(d, m + 1);
          m[0] = m[1];
          m[41] = m[40];
          float* o = d_[y];                                  // between the 40 columns
          for (int x = 0; x < 40; ++x) { o[2 * x] = 0.75f * m[x + 1] + 0.25f * m[x]; o[2 * x + 1] = 0.75f * m[x + 1] + 0.25f * m[x + 2]; }
        }
      }
      for (int y = 0; y < 72; ++y) {
        const int y2 = std::clamp((y >> 1) + ((y & 1) ? 1 : -1), 0, 35);
        if (!la[y] && !(k2 > 0 && (ld[y >> 1] || ld[y2]))) { std::memset(n_[c], 0, sizeof n_[c]); put(y, c, out); continue; }
        float v[80];
        if (k2 > 0) {
          const float *p = d_[y >> 1], *q = d_[y2], *a = a_[y];
          for (int x = 0; x < 80; ++x) { const float s = 0.75f * p[x] + 0.25f * q[x]; v[x] = f1 * a[x] + f2 * s * s; }
        } else {
          std::memcpy(v, a_[y], sizeof v);
        }
        for (int x = 0; x < 80; ++x) n_[c][x] = (int32_t)(std::sqrt(v[x]) * 255.0f + 0.5f);
        put(y, c, out);
      }
    }
  }

 private:
  static constexpr int kEmit = 128 * 16 * 4;                  // the table's emission rows start here
  static constexpr int kW = 160, kH = 144;
  struct Level {                                              // what one backlight level gives off
    uint8_t lit[16];                                          // 255: the colour's emission is not zero
    uint8_t lo[3][16], hi[3][16];                             // emission squared, 16 bits, as two bytes (for a table look-up)
    bool any;
  };

  // The colour rows and the emission tables follow the table. A compare of the table (6.5 KB twice) is cheaper than doing this again.
  void table(const uint8_t* lut) {
    if (have_ && std::memcmp(seen_, lut, sizeof seen_) == 0) return;
    std::memcpy(seen_, lut, sizeof seen_);
    have_ = true;
    std::memcpy(rows_, lut, sizeof rows_);
    for (int l = 0; l < 101; ++l) {
      Level& t = t_[l];
      t.any = false;
      for (int i = 0; i < 16; ++i) {
        const uint8_t* e = lut + kEmit + (l * 16 + i) * 4;
        t.lit[i] = (e[0] | e[1] | e[2]) ? 255 : 0;
        t.any = t.any || t.lit[i];
        for (int c = 0; c < 3; ++c) {
          const unsigned q = unsigned(e[c]) * e[c];
          t.lo[c][i] = uint8_t(q);
          t.hi[c][i] = uint8_t(q >> 8);
        }
      }
    }
  }

  // n pixels of one row, one at a time: the colour's emission squared goes to the texel (x >> 1)
  void light_px(uint32_t (*acc)[80], const uint8_t* f, const uint8_t* p, int x0, int n, int level, bool& lit) const {
    for (int k = x0; k < x0 + n; ++k) {
      const int i = f[k] & 15;
      const Level& t = t_[p ? (p[k] <= 100 ? p[k] : level) : level];
      if (!t.lit[i]) continue;
      if (!lit) { std::memset(acc, 0, 3 * sizeof acc[0]); lit = true; }
      for (int c = 0; c < 3; ++c) acc[c][k >> 1] += unsigned(t.lo[c][i]) | unsigned(t.hi[c][i]) << 8;
    }
  }

  template <bool Neon>
  bool cells_t(const uint8_t* lut, const uint8_t* fb, int level, const uint8_t* plane, uint32_t* out, bool want_light) {
    level = std::clamp(level, 0, 100);
    table(lut);
    constexpr int N = kW * kH;
#ifdef KERN_NEON
    if constexpr (Neon) {
      if (plane) kern::pal_rgba_plane_neon(fb, plane, out, N, level, rows_);
      else kern::pal_rgba_neon(fb, out, N, rows_[level]);
    } else
#endif
    {
      if (plane) kern::pal_rgba_plane_plain(fb, plane, out, N, level, rows_);
      else kern::pal_rgba_plain(fb, out, N, rows_[level]);
    }
    if (!want_light) return false;
    bool any = false;
    for (int y = 0; y < 72; ++y) {                            // most cells give off nothing: a row is only cleared and filled when one does
      uint32_t acc[3][80];
      bool lit = false;
      for (int r = 0; r < 2; ++r) {
        const uint8_t* f = fb + (2 * y + r) * kW;
        const uint8_t* p = plane ? plane + (2 * y + r) * kW : nullptr;
        int x = 0;
#ifdef KERN_NEON
        if constexpr (Neon) {
          for (; x + 16 <= kW; x += 16) {
            int l = level;
            if (p) {
              const uint8x16_t v = vld1q_u8(p + x);
              if (vminvq_u8(v) != p[x] || vmaxvq_u8(v) != p[x]) { light_px(acc, f, p, x, 16, level, lit); continue; }   // a light that changes inside the 16
              l = p[x] <= 100 ? p[x] : level;
            }
            const Level& t = t_[l];
            const uint8x16_t ix = vandq_u8(vld1q_u8(f + x), vdupq_n_u8(15));
            if (!t.any || !vmaxvq_u8(vqtbl1q_u8(vld1q_u8(t.lit), ix))) continue;
            if (!lit) { std::memset(acc, 0, sizeof acc); lit = true; }
            for (int c = 0; c < 3; ++c) {
              const uint8x16_t lo = vqtbl1q_u8(vld1q_u8(t.lo[c]), ix), hi = vqtbl1q_u8(vld1q_u8(t.hi[c]), ix);
              uint32_t* a = acc[c] + x / 2;
              vst1q_u32(a, vpadalq_u16(vld1q_u32(a), vreinterpretq_u16_u8(vzip1q_u8(lo, hi))));
              vst1q_u32(a + 4, vpadalq_u16(vld1q_u32(a + 4), vreinterpretq_u16_u8(vzip2q_u8(lo, hi))));
            }
          }
        }
#endif
        light_px(acc, f, p, x, kW - x, level, lit);           // the plain twin does all of it; NEON leaves nothing (160 is 10 groups)
      }
      lit_[y] = lit;
      any = any || lit;
      if (lit) {
        static const float K = 0.25f / 65025.0f;
        for (int c = 0; c < 3; ++c) for (int x = 0; x < 80; ++x) e_[c][y][x] = float(int32_t(acc[c][x])) * K;
      }
    }
    return any;
  }

  void put(int y, int c, uint8_t* out) const {
    uint8_t* o = out + y * 320;
    if (c == 0) for (int x = 0; x < 80; ++x) { const uint32_t v = uint32_t(n_[0][x]) | 0xFF000000u; std::memcpy(o + 4 * x, &v, 4); }
    else for (int x = 0; x < 80; ++x) { uint32_t v; std::memcpy(&v, o + 4 * x, 4); v |= uint32_t(n_[c][x]) << (8 * c); std::memcpy(o + 4 * x, &v, 4); }
  }
  template <int N> static void across(const float* in, float* __restrict out, const float* k) { across<N>(in, out, k, in[0], in[N - 1]); }
  template <int N> static void across(const float* in, float* __restrict out, const float* k, float L, float R) {
    float m[N + 8];
    std::memcpy(m + 4, in, N * sizeof(float));
    for (int i = 0; i < 4; ++i) { m[i] = L; m[N + 4 + i] = R; }
    const float a = k[0], b = k[1], c = k[2], d = k[3], e = k[4];
    for (int x = 0; x < N; ++x) out[x] = a * m[x + 4] + b * (m[x + 3] + m[x + 5]) + c * (m[x + 2] + m[x + 6]) + d * (m[x + 1] + m[x + 7]) + e * (m[x] + m[x + 8]);
  }
  template <int N> static void down(const float* const t[9], float* __restrict out, const float* k) {
    const float a = k[0], b = k[1], c = k[2], d = k[3], e = k[4];
    const float *t0 = t[0], *t1 = t[1], *t2 = t[2], *t3 = t[3], *t4 = t[4], *t5 = t[5], *t6 = t[6], *t7 = t[7], *t8 = t[8];
    for (int x = 0; x < N; ++x) out[x] = a * t4[x] + b * (t3[x] + t5[x]) + c * (t2[x] + t6[x]) + d * (t1[x] + t7[x]) + e * (t0[x] + t8[x]);
  }
  template <int N> static void root(const float* in, float* __restrict out) { for (int x = 0; x < N; ++x) out[x] = std::sqrt(in[x]); }

  uint8_t seen_[kLutBytes] = {};
  bool have_ = false;
  uint32_t rows_[101][16];                                    // the colours of each backlight level, from the table
  Level t_[101];
  float e_[3][72][80], h_[72][80], a_[72][80], r_[72][80], c_[36][40], d_[36][80];
  int32_t n_[3][80];
  bool lit_[72] = {};
};

}  // namespace ember::display
