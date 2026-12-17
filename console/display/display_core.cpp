#include "display_core.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ember::display {

bool parse_look(std::string_view s, int& look) {
  if (s == "off") { look = kLookOff; return true; }
  for (int i = 0; i < kPresetCount; ++i)
    if (s == kPresets[i].name) { look = i; return true; }
  return false;
}
const char* look_name(int look) { return look >= 0 && look < kPresetCount ? kPresets[look].name : "off"; }
const char* look_label(int look) { return look >= 0 && look < kPresetCount ? kPresets[look].label : "Off"; }
int next_look(int look) {
  if (look < 0 || look >= kPresetCount) return 0;     // off (or garbage) -> the first preset
  return look + 1 < kPresetCount ? look + 1 : kLookOff;
}
const PresetDef& preset_for_look(int look) {
  return kPresets[look >= 0 && look < kPresetCount ? look : kDefaultPreset];
}

uint32_t fnv1a32(const uint8_t* p, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; }
  return h;
}

int eff_level(int r, int floor) {
  r = std::max(0, std::min(100, r));
  floor = std::max(0, std::min(100, floor));
  return floor + ((100 - floor) * r + 50) / 100;
}

void build_lut(const uint8_t pal64[64], const PresetDef& P, int floor, uint8_t out[kLutBytes]) {
  std::memset(out, 0, kLutBytes);
  for (int i = 3; i < kLutBytes; i += 4) out[i] = 255;
  int E[16][3], A[16];
  const int acc = (int)std::floor(255 * (1 - P.self) + 0.5);
  for (int i = 0; i < 16; ++i) {
    for (int c = 0; c < 3; ++c) {
      const double t = (i >= 8 && i <= 14) ? P.tint[c] : 1.0;
      E[i][c] = (int)std::floor(256 * std::sqrt(P.w[i] * t) + 0.5);
    }
    A[i] = P.w[i] == 0 ? 255 : acc;
  }
  for (int r = 0; r <= 100; ++r) {
    const int L = eff_level(r, floor);
    for (int i = 0; i < 16; ++i) {
      const int o = (r * 16 + i) * 4, e = ((128 + r) * 16 + i) * 4;
      for (int c = 0; c < 3; ++c) {
        const int shown = (pal64[i * 4 + c] * L + 50) / 100;
        out[o + c] = (uint8_t)shown;
        out[e + c] = (uint8_t)std::min(255, (shown * E[i][c] + 128) >> 8);
      }
      out[o + 3] = (uint8_t)A[i];
    }
  }
}

void gauss9(double sigma, double out[5]) {
  double sum = 0;
  for (int k = 0; k < 5; ++k) {
    out[k] = std::exp(-(double)(k * k) / (2 * sigma * sigma));
    sum += k ? 2 * out[k] : out[k];
  }
  for (int k = 0; k < 5; ++k) out[k] /= sum;
}

double gap_eff(double gap, int s) {
  return s < 3 ? 0.0 : gap * std::min(1.0, (11.0 / 36) * s * s / (2 * s - 1));
}

void ladder_k(const PresetDef& P, int level, double& k1, double& k2) {
  k1 = level >= 2 ? 0 : P.k1;
  k2 = level >= 1 ? 0 : P.k2;
}
std::vector<int> ladder_levels(const PresetDef& P) {
  std::vector<int> out{0};
  for (int n = 1; n <= 2; ++n) {
    double a1, a2, b1, b2;
    ladder_k(P, out.back(), a1, a2);
    ladder_k(P, n, b1, b2);
    if (a1 != b1 || a2 != b2) out.push_back(n);
  }
  return out;
}
PresetDef effective_preset(const PresetDef& P, int level) {
  PresetDef e = P;
  ladder_k(P, level, e.k1, e.k2);
  return e;
}

PassPlan plan_passes(const DrawState& st, const PresetDef& eff, int /*floor*/, bool bloom_ok) {
  PassPlan p;
  const int s = st.s;
  const double glow = st.glow;
  const double k1 = eff.k1 * glow, k2 = eff.k2 * glow;
  p.bloom = st.fx && bloom_ok && (k1 > 0 || k2 > 0);
  p.wide = p.bloom && k2 > 0;
  p.u_level = (double)std::max(0, std::min(100, st.level));
  p.u_plane = st.plane ? 1 : 0;
  p.u_s = s;
  p.u_h = 144.0 * s;
  p.u_fx = st.fx ? 1 : 0;
  p.u_gain = st.gain;
  p.u_gap = gap_eff(eff.gap, s);
  p.u_vig = eff.vig;
  p.u_k1 = p.bloom ? k1 : 0;
  p.u_k2 = p.wide ? k2 : 0;
  if (p.bloom) {
    double w1[5], w2[5];
    gauss9(eff.sig1, w1);
    gauss9(eff.sig2, w2);
    auto set = [](BlurPass& b, double ox, double oy, int dw, int dh, const double* w) {
      b.off_x = ox; b.off_y = oy; b.dst_w = dw; b.dst_h = dh;
      b.w0 = w[0];
      for (int i = 0; i < 4; ++i) b.w[i] = w[i + 1];
    };
    set(p.blur[0], 1.0 / 80, 0, 80, 72, w1);   // P2 A -> B
    set(p.blur[1], 0, 1.0 / 72, 80, 72, w1);   // P3 B -> A (level 1 in A)
    p.n_blur = 2;
    if (p.wide) {
      set(p.blur[2], 2.0 / 80, 0, 40, 36, w2); // P4 A -> C: 2x2 block means
      set(p.blur[3], 0, 1.0 / 36, 40, 36, w2); // P5 C -> D (level 2 in D)
      p.n_blur = 4;
    }
  }
  return p;
}

}  // namespace ember::display
