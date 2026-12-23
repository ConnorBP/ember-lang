// The reference of console/display/halo_cpu.hpp: the first, plain version of the halo on the processor (display.js P0..P6 step for step, in floats, the
// light added texel by texel in floats). HaloCpu is this made faster; console/tests/halo_cpu_test.cpp compares the two (the cells byte for byte, the halo to
// within 1 of 255). Not part of the product.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "display_core.hpp"

namespace ember::display {

class HaloReference {
 public:
  // The table's colours for every cell, and the light each 80x72 texel gives off. False: nothing glows.
  bool cells(const uint8_t* lut, const uint8_t* fb, int level, const uint8_t* plane, uint32_t* out, bool want_light) {
    const uint32_t* t = reinterpret_cast<const uint32_t*>(lut);
    if (plane) {
      uint16_t row[256];
      for (int l = 0; l < 256; ++l) row[l] = (uint16_t)((l <= 100 ? l : level) * 16);
      for (int i = 0; i < 160 * 144; ++i) { idx_[i] = (uint16_t)(row[plane[i]] + (fb[i] & 15)); out[i] = t[idx_[i]]; }
    } else {
      const uint16_t base = (uint16_t)(level * 16);
      for (int i = 0; i < 160 * 144; ++i) { idx_[i] = (uint16_t)(base + (fb[i] & 15)); out[i] = t[idx_[i]]; }
    }
    if (!want_light) return false;
    if (std::memcmp(seen_, lut + kEmit, sizeof seen_) != 0) {
      std::memcpy(seen_, lut + kEmit, sizeof seen_);
      for (int k = 0; k < 101 * 16; ++k) {
        const uint8_t* e = seen_ + k * 4;
        for (int c = 0; c < 3; ++c) light_[k][c] = e[c] * e[c] * (0.25f / 65025.0f);
        light_[k][3] = (e[0] | e[1] | e[2]) ? 1.0f : 0.0f;
      }
    }
    bool any = false;
    for (int y = 0; y < 72; ++y) {                          // most cells give off nothing
      lit_[y] = false;
      const uint16_t* a = idx_ + y * 320;
      for (int i = 0; i < 320; ++i) {
        const float* p = light_[a[i]];
        if (p[3] == 0.0f) continue;
        if (!lit_[y]) { for (int c = 0; c < 3; ++c) std::memset(e_[c][y], 0, sizeof e_[c][y]); lit_[y] = any = true; }
        const int x = (i < 160 ? i : i - 160) >> 1;
        for (int c = 0; c < 3; ++c) e_[c][y][x] += p[c];
      }
    }
    return any;
  }
  // From the light of cells(): both levels, their strengths k1 and k2, light / (k1 + k2), sqrt-coded.
  void halo(const PresetDef& P, double k1, double k2, uint8_t* out) {
    double w1[5], w2[5];
    gauss9(P.sig1, w1);
    gauss9(P.sig2, w2);
    const float f1 = (float)(k1 / (k1 + k2)), f2 = (float)(k2 / (k1 + k2));
    bool lh[72], la[72];
    for (int y = 0; y < 72; ++y) lh[y] = lit_[y];
    for (int y = 0; y < 72; ++y) { la[y] = false; for (int k = -4; k <= 4; ++k) la[y] = la[y] || lh[std::max(0, std::min(71, y + k))]; }
    for (int c = 0; c < 3; ++c) {
      for (int y = 0; y < 72; ++y) if (lh[y]) across<80>(e_[c][y], h_[y], w1);
      for (int y = 0; y < 72; ++y) {
        if (!la[y]) { std::memset(a_[y], 0, sizeof a_[y]); std::memset(r_[y], 0, sizeof r_[y]); continue; }
        down<80>(h_, lh, 72, y, a_[y], w1);
        for (int x = 0; x < 80; ++x) r_[y][x] = std::sqrt(a_[y][x]);
      }
      if (k2 > 0) {
        bool lc[36];
        for (int y = 0; y < 36; ++y) {
          lc[y] = la[2 * y] || la[2 * y + 1];
          if (!lc[y]) continue;
          float m[40 + 8];
          const float *p = r_[2 * y], *q = r_[2 * y + 1];
          for (int x = 0; x < 40; ++x) { const float s = 0.25f * (p[2 * x] + p[2 * x + 1] + q[2 * x] + q[2 * x + 1]); m[x + 4] = s * s; }
          const float L = 0.5f * (p[0] + q[0]), R = 0.5f * (p[79] + q[79]);      // past the edge the last column of level 1 repeats
          for (int k = 0; k < 4; ++k) { m[k] = L * L; m[44 + k] = R * R; }
          for (int x = 0; x < 40; ++x) c_[y][x] = w(w2, 0) * m[x + 4] + w(w2, 1) * (m[x + 3] + m[x + 5]) + w(w2, 2) * (m[x + 2] + m[x + 6]) + w(w2, 3) * (m[x + 1] + m[x + 7]) + w(w2, 4) * (m[x] + m[x + 8]);
        }
        for (int y = 0; y < 36; ++y) {
          float d[40];
          down<40>(c_, lc, 36, y, d, w2);
          for (int x = 0; x < 40; ++x) d[x] = std::sqrt(d[x]);
          float* o = d_[y];                                                      // between the 40 columns
          for (int x = 0; x < 40; ++x) { const float l = d[std::max(0, x - 1)], r = d[std::min(39, x + 1)]; o[2 * x] = 0.75f * d[x] + 0.25f * l; o[2 * x + 1] = 0.75f * d[x] + 0.25f * r; }
        }
      }
      for (int y = 0; y < 72; ++y) {
        uint8_t* o = out + y * 320 + c;
        float v[80];
        if (k2 > 0) {
          const float *p = d_[y >> 1], *q = d_[std::max(0, std::min(35, (y >> 1) + ((y & 1) ? 1 : -1)))];
          for (int x = 0; x < 80; ++x) { const float s = 0.75f * p[x] + 0.25f * q[x]; v[x] = f1 * a_[y][x] + f2 * s * s; }
        } else {
          for (int x = 0; x < 80; ++x) v[x] = a_[y][x];
        }
        int32_t n[80];
        for (int x = 0; x < 80; ++x) n[x] = (int32_t)(std::sqrt(v[x]) * 255.0f + 0.5f);
        for (int x = 0; x < 80; ++x) o[4 * x] = (uint8_t)n[x];
      }
    }
    for (int i = 0; i < 80 * 72; ++i) out[4 * i + 3] = 255;
  }

 private:
  static constexpr int kEmit = 128 * 16 * 4;
  static float w(const double* k, int i) { return (float)k[i]; }
  template <int N> static void across(const float* in, float* out, const double* k) {
    float m[N + 8];
    std::memcpy(m + 4, in, N * sizeof(float));
    for (int i = 0; i < 4; ++i) { m[i] = in[0]; m[N + 4 + i] = in[N - 1]; }
    const float a = w(k, 0), b = w(k, 1), c = w(k, 2), d = w(k, 3), e = w(k, 4);
    for (int x = 0; x < N; ++x) out[x] = a * m[x + 4] + b * (m[x + 3] + m[x + 5]) + c * (m[x + 2] + m[x + 6]) + d * (m[x + 1] + m[x + 7]) + e * (m[x] + m[x + 8]);
  }
  template <int N> static void down(const float (*in)[N], const bool* lit, int rows, int y, float* out, const double* k) {
    std::memset(out, 0, N * sizeof(float));
    for (int i = -4; i <= 4; ++i) {
      const int r = std::max(0, std::min(rows - 1, y + i));
      if (!lit[r]) continue;
      const float f = w(k, i < 0 ? -i : i);
      const float* p = in[r];
      for (int x = 0; x < N; ++x) out[x] += f * p[x];
    }
  }
  uint16_t idx_[160 * 144];
  uint8_t seen_[101 * 16 * 4] = {};
  float light_[101 * 16][4] = {};
  float e_[3][72][80], h_[72][80], a_[72][80], r_[72][80], c_[36][40], d_[36][80];
  bool lit_[72];
};

}  // namespace ember::display
