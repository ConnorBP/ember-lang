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
//
// glow32 = what ec_palette_glow returns: [0..15] the glow of each slot (16 per mark *1..*6, 0..96), [16..31] its warmth
// (0..255). nullptr = kDefaultGlow, the console palette's, which gives the table as it was before cart palettes, byte for byte.
// A mark *n has the bloom weight the look gives slot 8 + n (between two marks: interpolated); warmth 255 takes the look's orange
// halo filter, 0 the slot's own colour, in between a mix.
void build_lut(const uint8_t pal64[64], const PresetDef& P, int floor, uint8_t out[kLutBytes], const uint8_t glow32[32] = nullptr);
extern const uint8_t kDefaultGlow[32];
// EPD.gauss9: [w0..w4] of the 9-tap kernel, normalised over -4..4.
void gauss9(double sigma, double out[5]);
// EPD.haloTable: the weights of the halo's level 2 for P2 and P3, 12 x 112 RGBA, two 16-bit weights a texel (display.js says what stands where).
constexpr int kHaloTableW = 12, kHaloTableH = 112;
constexpr double kHaloLevel2 = 0.96;   // display.js LEVEL2
void halo_table(double sig1, double sig2, uint8_t out[kHaloTableW * kHaloTableH * 4]);
// EPD.gapEff: the cell gap scaled so its mean cost is the 6x cost at every scale; off below 3x.
double gap_eff(double gap, int s);

// EPD.vertices: x, y, a, b for each vertex. 0..3 = a TRIANGLE_STRIP over a whole target; from 4 on TRIANGLES for the window: x, y in
// cells and a, b = the place inside the vertex's 8x8-cell tile.
std::vector<float> vertices();
// EPD.glows: does any cell give off light? lut = build_lut's table, plane = the light plane or nullptr. False: no bloom passes.
bool glows(const uint8_t lut[kLutBytes], const uint8_t* fb, int level, const uint8_t* plane);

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
struct PassPlan {
  // The passes (display.js draw()): P1 first (240x144: the cells, and with a halo the emission beside them), with a halo P2 across (120x72, or its left 80 columns without level 2) and P3 down
  // (the halo), then P4 the window.
  bool bloom = false, wide = false;                  // a halo; a halo with level 2
  double w1[5] = {0, 0, 0, 0, 0}, w2[5] = {0, 0, 0, 0, 0};   // the blurs of both levels (gauss9)
  // the cell uniforms of P1, and what P3 and P4 derive theirs from (DisplayGl::draw)
  double u_level = 0, u_plane = 0, u_s = 0, u_h = 0, u_fx = 0, u_gain = 1, u_gap = 0, u_vig = 0, u_k1 = 0, u_k2 = 0;
};
// display.js draw(): `eff` is the look's preset at the ladder's level (effective_preset), floor is unused by the plan itself
// (the LUT carries it) but kept so a caller passes what it set the look with. bloom_ok = the bloom targets are complete and
// something on the screen glows.
PassPlan plan_passes(const DrawState& st, const PresetDef& eff, int floor, bool bloom_ok);

// ---- the quality ladder (render.js createLadder / LADDER) ----------------------------------------------------------------
// A pure state machine fed one presented frame's interval (ms) at a time. The arithmetic is in the same order as the JS so
// the doubles match (the library is built with -ffp-contract=off). See render.js for the full account of the states.
namespace ladder {
constexpr int WINDOW = 30, TRIM = 3, WARMUP = 60, DECAY_N = 10, GIVEUP = 3;
constexpr double HITCH_X = 2.5, MIN_MS = 20, FLOOR_X = 1.25, MARGIN_MS = 2.5, MARGIN_X = 0.15, FAST_MS = 18, REFINE_X = 1.1,
                 PROBE_X = 1.15, STALL_MS = 250;
constexpr int WAIT = 600, WAIT_MAX = 9600, PROBE = 1800, PROBE_MAX = 14400;
}  // namespace ladder

struct LadderKey {                 // render.js syncLadder's {look, levels, s, w, h, gen}
  std::string look;
  std::vector<int> levels;
  double s = 1, w = 160, h = 144, gen = 0;
  bool operator==(const LadderKey& o) const { return look == o.look && levels == o.levels && s == o.s && w == o.w && h == o.h && gen == o.gen; }
};
struct LadderStatus {              // createLadder().status()
  int level = 0;
  std::string state;
  std::vector<int> levels;
  double F = 0, T = 0, mean = 0;
  int n = 0;
  double base = 0;
  int from = 0;
  double trialMean = 0, checkMean = 0, refineMean = 0, probeBase = 0, probeMean = 0;
  int m = 0, wait = 0, backoff = 0, probe = 0, probeWait = 0, tried = 0, kept = 0, reverted = 0, refined = 0, probes = 0, raised = 0,
      counted = 0, warm = 0, failedRun = 0;
  bool resting = false;
  std::string forgave;
};

class Ladder {
 public:
  explicit Ladder(const std::vector<int>& levels = {0}) { reset(levels); }
  // One frame: d = the interval after it (ms), drew = it was presented. True when the level changed.
  bool frame(double d, bool drew);
  // A change of any key field resets the ladder (returns true); the first call always does.
  bool sync(const LadderKey& key);
  void reset();                                  // keeps the levels
  void reset(const std::vector<int>& levels);
  void forgive(const char* reason);              // zeroes failedRun and nothing else
  void hold(int level);                          // < 0: automatic; >= 0: hold at this level (or closest lower level in levels_)
  int held_level() const { return holdLevel_; }
  LadderStatus status() const;
  int level() const { return level_; }

 private:
  enum class St { Off, Watch, Trial, Check, Refine, Probe };
  int pick_held(int want) const;
  double threshold() const;
  void go(int level, St state);
  double trimmed(const double* a);
  std::vector<int> levels_;
  int level_ = 0;
  int holdLevel_ = -1;
  St state_ = St::Off;
  double F_ = 0, mean_ = 0, base_ = 0, trialMean_ = 0, checkMean_ = 0, refineMean_ = 0, probeBase_ = 0, probeMean_ = 0;
  int n_ = 0, at_ = 0, m_ = 0, bn_ = 0, warm_ = 0, from_ = 0, wait_ = 0, backoff_ = 0, probe_ = 0, probeWait_ = 0;
  int failedRun_ = 0, tried_ = 0, kept_ = 0, reverted_ = 0, refined_ = 0, probes_ = 0, raised_ = 0, counted_ = 0;
  std::vector<double> hist_;
  double win_[ladder::WINDOW] = {}, tw_[ladder::WINDOW] = {}, tmp_[ladder::WINDOW] = {}, bw_[ladder::WINDOW] = {};
  std::string forgave_;
  bool has_key_ = false;
  LadderKey key_;
};

// ---- the screen model (render.js create(), GL mode, without the DOM) -----------------------------------------------------
// What render.js calls on its WebGL pipeline (pipe.setPalette / pipe.setLook / pipe.draw) goes to a Sink.
class Sink {
 public:
  virtual ~Sink() = default;
  // rebuild = false: a set_look() follows at once, so the sink need not rebuild its table for this palette.
  virtual void set_palette(const uint8_t pal64[64], const uint8_t glow32[32], bool rebuild = true) = 0;
  // P_eff = the look's preset at the ladder's level (k1/k2 trimmed); the sink builds its LUT from the palette, glow, P_eff and
  // floor, or takes `lut` (kLutBytes, the same table) when the model has built it already.
  virtual void set_look(const PresetDef& P_eff, int floor, const uint8_t* lut = nullptr) = 0;
  // fb = 160x144 index bytes; plane = the light plane (0..100, 255 ambient) or nullptr when it is not used (st.plane).
  virtual void draw(const DrawState& st, const uint8_t* fb, const uint8_t* plane) = 0;
};

// Calm: the colour guard. The integer twin of createColourGuard in web/console/render.js (docs/planning/plan_CALM_COLOUR.md): the mean colour of each
// 8x8 cell (20 x 18 cells); a picture that reverses the colour of >= 1/8 of the cells more often than kBudget times in kWindow cart frames (kBudgetRed for
// reversals that involve a saturated red) is held back. Same numbers and same order of steps as the JS.
class ColourGuard {
 public:
  static constexpr int kCellsX = 20, kCellsY = 18, kCells = kCellsX * kCellsY;
  static constexpr int kStep = 1536, kStepRed = 768;    // a channel of a cell's 64-pixel sum of 7 bit values (0..8128) must move this far
  static constexpr int kAreaDiv = 8;
  static constexpr int kHist = 8, kTol = 768;           // a cell remembers its last kHist anchors; a move that lands within kTol of one of them on every channel is a RETURN (a cycle of 3 to kHist + 1 colours)
  static constexpr int kWindow = 60, kBudget = 6, kBudgetRed = 4;
  ColourGuard() { reset(); }
  void tick(int n) { frame_ += n; }                     // cart frames (not display refreshes), also those that are not presented
  void reset();                                         // a launch, Reset, reboot or Calm on/off: the next picture is the reference
  // pal = the 16 shown colours (rgba), fb = 23040 index bytes, plane = the light plane or nullptr, level = the backlight 0..100.
  // measure_only: never holds (the tests and the scan tool). True = show the picture, false = hold the last one back.
  bool check(const uint8_t* fb, const uint8_t* plane, const uint8_t pal[64], int level, bool measure_only = false);
  int held() const { return held_; }
  int last_reversals() const;
  int last_red_reversals() const;
 private:
  void sums(const uint8_t* fb, const uint8_t* plane, const uint8_t pal[64], int level);
  int32_t sr_[kCells], sg_[kCells], sb_[kCells];
  int32_t ar_[kCells], ag_[kCells], ab_[kCells];
  int32_t dr_[kCells], dg_[kCells], db_[kCells];
  int32_t hr_[kCells * kHist], hg_[kCells * kHist], hb_[kCells * kHist];   // each cell's earlier anchors (a ring: hp_ the next slot, hc_ how many are valid)
  uint8_t hp_[kCells], hc_[kCells];
  uint8_t fl_[kCells];
  int32_t pk_[101 * 16];
  uint8_t pkPal_[64];
  bool pkOk_ = false, primed_ = false;
  int64_t frame_ = 0;
  int64_t evAll_[kBudget], evRed_[kBudgetRed];
  int hAll_ = 0, hRed_ = 0, held_ = 0;
};

class ScreenModel {
 public:
  static constexpr int W = 160, H = 144;
  static constexpr int kSlew = 8;           // Calm: the shown level moves toward the cart's by at most this per presented frame
  static constexpr double kRise = 0.015;    // Calm: the shown mean light may rise by at most this per presented frame
  static constexpr int kPalStep = 16;       // Calm: each channel of the shown palette (and glow byte) moves by at most this per presented frame
  explicit ScreenModel(Sink& sink);
  // Start-up and reboot: adopt the colours at once and draw the frame now when there is one. glow32 nullptr = the console's.
  void set_palette(const uint8_t pal64[64], const uint8_t glow32[32] = nullptr);
  // The cart's colours (ec_palette_rgba, ec_palette_glow), read every frame just before draw(). A change marks the next frame; it
  // does not draw (one draw and one table build per change). snap (a launch, Reset, reboot): no fade even with Calm on. Calm on:
  // each channel moves at most kPalStep per presented frame. True when the colours differ from the last ones sent.
  bool sync_palette(const uint8_t pal64[64], const uint8_t glow32[32], bool snap);
  bool palette_moving() const;
  const uint8_t* shown_palette() const { return pal_; }
  const uint8_t* shown_glow() const { return glow_; }
  int lut_builds() const { return lutBuilds_; }   // tables built by this model (a test counts them)
  void set_screen(int look);                // -1 off, a preset index; anything else the default preset (render.js setScreen)
  void set_floor(int n);
  void set_level(int n);
  void set_calm(bool on);
  // The cart frames run since the last call (the web loop's `steps`): the clock of the colour guard's budget. Call before draw().
  // A host that never calls it still gets one frame a draw() (see draw()), so the guard cannot hold for ever.
  void clock(int steps) { guard_.tick(steps); clocked_ = true; }
  ColourGuard& colour_guard() { return guard_; }
  // s = the integer scale, w/h = the canvas size the ladder keys on (CSS px in the web; any consistent unit natively)
  void resize(int s, double w, double h);
  void invalidate();
  // The next draw() presents, without presenting now (invalidate() draws the last picture at once; a caller that is about to draw() would pay for two frames).
  void mark_dirty() { dirty_ = true; }
  // F1b: a loop turn without a tick has nothing to look at. True when a picture is there, nothing is marked as changed (a palette, a look, the size, the
  // level, the ladder and a lost context all mark it) and Calm is off (it keeps moving its level, colours and gain between pictures): then draw() with the
  // game's framebuffer, which only a tick changes, would find no difference and draw nothing. A host that changes the picture outside a tick must not use it.
  bool idle_ok() const { return haveFb_ && !dirty_ && !calm_; }
  // The per-frame call: draws only when something changed. level = the cart's backlight, plane = its light plane or nullptr.
  // True when a frame was presented.
  bool draw(const uint8_t* fb, int level, const uint8_t* plane);
  // render.js frame(): now = the loop's time in ms, drew = draw() returned true. The caller decides which iterations call it.
  void frame(double now, bool drew);
  void forgive(const char* reason) { lad_.forgive(reason); guard_.reset(); }
  // < 0: automatic ladder; >= 0: hold the quality ladder at this level (rebuilds the LUT if the level changed).
  void hold_ladder_level(int level);
  // the GL context was recreated: the ladder starts over and the sink gets the palette and look again (webglcontextrestored)
  void context_restored();

  int look() const { return look_; }
  int shown() const { return shown_; }
  int target() const { return target_; }
  bool plane() const { return planeOn_; }
  double gain() const { return gain_; }
  // The picture the model last adopted (a picture the colour guard held back never gets here): a flat presenter paints these, not the
  // live framebuffer. nullptr before the first draw(); the plane is nullptr when the last picture had none.
  const uint8_t* shown_fb() const { return haveFb_ ? lastFb_ : nullptr; }
  const uint8_t* shown_plane() const { return haveFb_ && planeOn_ ? lastPlane_ : nullptr; }
  int ladder_level() const { return lad_.level(); }
  LadderStatus ladder_status() const { return lad_.status(); }
  PresetDef effective_look() const;
  // the CPU copy of the LUT (render.js lutBytes: rows 0..100 shown colours, 128+ bloom emission)
  const uint8_t* lut() const { return lut_; }
  // The 2D path's colours for one backlight level (render.js draw2d fill): 16 RGBA colours of LUT row `level`, each channel
  // floor(c * sqrt(gain) + 0.5) when gain < 1 and the LUT bytes untouched otherwise.
  void cpu_lut(int level, double gain, uint8_t out[64]) const;

 private:
  bool fx_on() const { return look_ != kLookOff; }
  void rebuild_lut();
  bool sync_ladder();
  void present(bool advance);
  void limiter();
  Sink& sink_;
  Ladder lad_;
  ColourGuard guard_;
  bool clocked_ = false;                    // clock() was called since the last draw()
  int look_ = kDefaultPreset, floor_ = 0;
  bool calm_ = false;
  int target_ = 100, shown_ = 100;
  double gain_ = 1, prevY_ = 0;
  bool primed_ = false;
  double lastRaf_ = 0;
  bool lastDrew_ = false;
  int ctxGen_ = 0, s_ = 1;
  double cssW_ = 160, cssH_ = 144;
  uint8_t pal_[64];                         // the colours shown now (a Calm slew moves them toward palT_)
  uint8_t glow_[32];
  uint8_t palT_[64], glowT_[32];            // what the cart asked for
  int lutBuilds_ = 0;
  uint8_t lastFb_[W * H], lastPlane_[W * H];
  bool planeOn_ = false, haveFb_ = false, dirty_ = true;
  uint8_t lut_[kLutBytes];
};

}  // namespace ember::display
