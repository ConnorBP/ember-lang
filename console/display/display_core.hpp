// GL-free, SDL-free core of the native Ember Pocket display pipeline (the shaders themselves are in display_glsl.inc,
// generated from tools/display/display.js). Everything here is a port of tools/display/display.js / web/console/render.js
// that a GL frontend needs and a test can pin: looks, the integer LUT, the blur weights, the cell gap, the quality ladder's
// levels and the pass plan (which passes run and every uniform value). Header-only types, implementation in display_core.cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "display_glsl.inc"
#include "display_presets.inc"

namespace ember::display {

constexpr int kLookOff = -1;       // a look is -1 (screen off: the flat picture) or an index into kPresets
constexpr int kLutBytes = 16 * 256 * 4;

// "off" -> -1, a preset name -> its index; false (look untouched) for anything else. Case-sensitive, like presets.json.
bool parse_look(std::string_view s, int& look);
const char* look_name(int look);   // "off" or the preset name
const char* look_label(int look);  // "Off" or the preset label
int next_look(int look);           // off -> crisp -> soft -> glow -> off (presets.json order)
// The preset a look draws with. For off this is the DEFAULT preset (render.js lookOf('off')): the flat picture reads LUT
// rows 0..100, which are the same for every preset.
const PresetDef& preset_for_look(int look);

uint32_t fnv1a32(const uint8_t* p, size_t n);

// EPD.effLevel: the effective backlight level for a cart level r (0..100) over the player's floor (0..100); both clamped.
int eff_level(int r, int floor);
// EPD.buildLut: the 16 x 256 RGBA8 look-up table (palette index x row), pal64 = 16 RGBA colours. Rows 0..100 hold the shown
// colour at backlight level r (alpha = the self-cut accept value), rows 128 + r the bloom emission (sqrt-coded light).
void build_lut(const uint8_t pal64[64], const PresetDef& P, int floor, uint8_t out[kLutBytes]);
// EPD.gauss9: [w0..w4] of the 9-tap kernel, normalised over -4..4.
void gauss9(double sigma, double out[5]);
// EPD.gapEff: the cell gap scaled so its mean cost is the 6x cost at every scale; off below 3x.
double gap_eff(double gap, int s);

// The quality ladder (render.js ladderK / ladderLevels): 0 full, 1 = k2 dropped (no level-2 halo), 2 = bloom dropped. Only
// the levels that change the look are listed (crisp has k2 = 0: 0, 2).
void ladder_k(const PresetDef& P, int level, double& k1, double& k2);
std::vector<int> ladder_levels(const PresetDef& P);
PresetDef effective_preset(const PresetDef& P, int level);  // P with k1/k2 of the ladder level

struct DrawState {
  int level = 100;       // cart backlight 0..100 (clamped)
  bool plane = false;    // the light() plane is bound and used (u_plane)
  int s = 3;             // integer screen scale
  bool fx = true;        // FX on (bloom, grid, vignette); off is the exact flat picture
  double glow = 1.0;     // Calm scales the bloom gains (0.5)
  double gain = 1.0;     // Calm flash gain
};
struct BlurPass {        // display.js blur(src, dst, ox, oy, w)
  double off_x = 0, off_y = 0;
  int dst_w = 0, dst_h = 0;
  double w0 = 0, w[4] = {0, 0, 0, 0};
};
struct PassPlan {
  bool bloom = false, wide = false;
  // P1 (emit into A 80x72), P2 A->B, P3 B->A, [P4 A->C 40x36, P5 C->D when wide], P6 composite. n_blur = 0, 2 or 4 (P2..P5).
  int n_blur = 0;
  BlurPass blur[4];
  // P1/P6 cell uniforms and the composite's
  double u_level = 0, u_plane = 0, u_s = 0, u_h = 0, u_fx = 0, u_gain = 1, u_gap = 0, u_vig = 0, u_k1 = 0, u_k2 = 0;
};
// display.js draw(): `eff` is the look's preset at the ladder's level (effective_preset), floor is unused by the plan itself
// (the LUT carries it) but kept so a caller passes what it set the look with. bloom_ok = the bloom targets are complete.
PassPlan plan_passes(const DrawState& st, const PresetDef& eff, int floor, bool bloom_ok);

}  // namespace ember::display
