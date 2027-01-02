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

const uint8_t kDefaultGlow[32] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 32, 48, 64, 80, 96, 0,
                                  0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 255, 255, 255, 0};

// display.js rampWeight: the bloom weight of glow value g (0..96)
static double ramp_weight(const PresetDef& P, int g) {
  g = std::max(0, std::min(96, g));
  const int n = g >> 4, frac = g & 15;
  const double w0 = n == 0 ? 0.0 : P.w[8 + n];
  if (frac == 0) return w0;
  const double w1 = P.w[8 + n + 1];
  return w0 + (w1 - w0) * frac / 16;
}
static double tint_at(const PresetDef& P, int c, int warm) {
  return warm >= 255 ? P.tint[c] : warm <= 0 ? 1.0 : 1.0 + (P.tint[c] - 1.0) * warm / 255;
}

void build_lut(const uint8_t pal64[64], const PresetDef& P, int floor, uint8_t out[kLutBytes], const uint8_t* glow) {
  if (!glow) glow = kDefaultGlow;
  std::memset(out, 0, kLutBytes);
  for (int i = 3; i < kLutBytes; i += 4) out[i] = 255;
  int E[16][3], A[16];
  const int acc = (int)std::floor(255 * (1 - P.self) + 0.5);
  for (int i = 0; i < 16; ++i) {
    const double w = ramp_weight(P, glow[i]);
    for (int c = 0; c < 3; ++c) E[i][c] = (int)std::floor(256 * std::sqrt(w * tint_at(P, c, glow[16 + i])) + 0.5);
    A[i] = w == 0 ? 255 : acc;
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

void halo_table(double sig1, double sig2, uint8_t out[kHaloTableW * kHaloTableH * 4]) {
  constexpr int kTaps = 24;
  double w1[5], w2[5];
  gauss9(sig1, w1);
  gauss9(sig2, w2);
  auto at = [](int i, int n) { return i < 0 ? 0 : i >= n ? n - 1 : i; };
  auto one = [&](double* acc, int i, int n, double w) { for (int k = -4; k <= 4; ++k) acc[at(i + k, n)] += w * w1[std::abs(k)]; };
  auto put = [&](int row, const double* acc, int n, int first) {
    double v[kTaps] = {};
    for (int i = 0; i < n; ++i) v[at(i - first, kTaps)] += acc[i];
    int q[kTaps], sum = 0, big = 0;
    for (int t = 0; t < kTaps; ++t) { q[t] = (int)std::floor(v[t] * 65535 + 0.5); sum += q[t]; if (q[t] > q[big]) big = t; }
    q[big] += 65535 - sum;
    for (int t = 0; t < kTaps; ++t) { uint8_t* o = out + row * kHaloTableW * 4 + t * 2; o[0] = (uint8_t)(q[t] >> 8); o[1] = (uint8_t)(q[t] & 255); }
  };
  for (int X = 0; X < 40; ++X) {
    double acc[80] = {};
    for (int k = -4; k <= 4; ++k) { const int c = 2 * (X + k) + 1; const double w = 0.5 * w2[std::abs(k)]; one(acc, at(c - 1, 80), 80, w); one(acc, at(c, 80), 80, w); }
    put(X, acc, 80, 2 * X - 11);
  }
  for (int y = 0; y < 72; ++y) {
    double acc[72] = {};
    const int m = y >> 1, odd = y & 1;
    const struct { int row; double part; } half[2] = {{at(m, 36), 0.75}, {at(odd ? m + 1 : m - 1, 36), 0.25}};
    for (const auto& h : half)
      for (int k = -4; k <= 4; ++k) { const int r = at(h.row + k, 36); const double w = 0.5 * h.part * w2[std::abs(k)]; one(acc, 2 * r, 72, w); one(acc, 2 * r + 1, 72, w); }
    put(40 + y, acc, 72, y - 12 + odd);
  }
}

double gap_eff(double gap, int s) {
  return s < 3 ? 0.0 : gap * std::min(1.0, (11.0 / 36) * s * s / (2 * s - 1));
}

std::vector<float> vertices() {
  constexpr int T = 8;
  std::vector<float> v = {-1, -1, 0, 0, 1, -1, 0, 0, -1, 1, 0, 0, 1, 1, 0, 0};
  static const int corner[6][2] = {{0, 0}, {1, 0}, {0, 1}, {0, 1}, {1, 0}, {1, 1}};
  for (int y = 0; y < ScreenModel::H; y += T)
    for (int x = 0; x < ScreenModel::W; x += T)
      for (const auto& c : corner) for (int f : {x + c[0] * T, y + c[1] * T, c[0] * T, c[1] * T}) v.push_back((float)f);
  return v;
}
bool glows(const uint8_t lut[kLutBytes], const uint8_t* fb, int level, const uint8_t* plane) {
  uint8_t lit[101 * 16];
  const uint8_t* e = lut + 128 * 16 * 4;
  for (int k = 0; k < 101 * 16; ++k, e += 4) lit[k] = (uint8_t)(e[0] | e[1] | e[2]);
  constexpr int N = ScreenModel::W * ScreenModel::H;
  if (!plane) {
    const uint8_t* row = lit + level * 16;
    for (int i = 0; i < N; ++i) if (row[fb[i] & 15]) return true;
  } else {
    for (int i = 0; i < N; ++i) if (lit[(plane[i] <= 100 ? plane[i] : level) * 16 + (fb[i] & 15)]) return true;
  }
  return false;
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
  if (p.bloom) gauss9(eff.sig1, p.w1);
  if (p.wide) gauss9(eff.sig2, p.w2);
  return p;
}

// ---- the quality ladder: render.js createLadder, statement for statement --------------------------------------------------
double Ladder::threshold() const { return std::max(ladder::MIN_MS, ladder::FLOOR_X * F_); }
void Ladder::go(int level, St state) {
  level_ = level; state_ = state; n_ = 0; at_ = 0; m_ = 0; bn_ = 0; hist_.clear();
}
// a window's statistic: the mean of its N intervals without up to TRIM hitches (the largest, each over HITCH_X x the median)
double Ladder::trimmed(const double* a) {
  const int N = ladder::WINDOW;
  for (int i = 0; i < N; ++i) tmp_[i] = a[i];
  std::sort(tmp_, tmp_ + N);
  const double med = (tmp_[(N - 1) >> 1] + tmp_[N >> 1]) / 2;
  int k = N;
  while (k > N - ladder::TRIM && tmp_[k - 1] > ladder::HITCH_X * med) k--;
  double sum = 0;
  for (int i = 0; i < k; ++i) sum += tmp_[i];
  return sum / k;
}
int Ladder::pick_held(int want) const {
  int pick = levels_[0];
  for (int l : levels_) {
    if (l == want) return l;
    if (l < want) pick = l;
  }
  return pick;
}
void Ladder::hold(int level) {
  holdLevel_ = level < 0 ? -1 : level;
  reset();
}
void Ladder::reset() { reset(levels_); }
void Ladder::reset(const std::vector<int>& lv) {
  levels_ = lv.empty() ? std::vector<int>{0} : lv;
  level_ = holdLevel_ >= 0 ? pick_held(holdLevel_) : levels_[0];
  state_ = (holdLevel_ < 0 && levels_.size() > 1) ? St::Watch : St::Off;
  F_ = 0; n_ = 0; at_ = 0; mean_ = 0; m_ = 0; warm_ = ladder::WARMUP;
  base_ = 0; from_ = level_; trialMean_ = 0; checkMean_ = 0; bn_ = 0; hist_.clear(); refineMean_ = 0; probeBase_ = 0; probeMean_ = 0;
  wait_ = 0; backoff_ = ladder::WAIT; probe_ = 0; probeWait_ = ladder::PROBE;
  failedRun_ = 0; tried_ = 0; kept_ = 0; reverted_ = 0; refined_ = 0; probes_ = 0; raised_ = 0; counted_ = 0;
}
bool Ladder::frame(double d, bool drew) {
  using namespace ladder;
  const int N = WINDOW;
  if (!drew || !(d > 0) || d > STALL_MS) return false;
  counted_++;
  if (state_ == St::Off) return false;
  if (warm_ > 0) { warm_--; return false; }
  const int was = level_, top = levels_[0], low = levels_.back();
  if (wait_ > 0) wait_--;
  if (level_ != top && probe_ > 0) probe_--;
  if (state_ == St::Watch) {
    bw_[bn_++] = d;
    if (bn_ == N) {                                                   // a watch block: F decays when the last DECAY_N all sit below it
      bn_ = 0;
      hist_.push_back(trimmed(bw_));
      if ((int)hist_.size() > DECAY_N) hist_.erase(hist_.begin());
      if (F_ > 0 && (int)hist_.size() == DECAY_N) {
        std::vector<double> h = hist_;
        std::sort(h.begin(), h.end());
        const int D = (int)h.size();
        if (h[D - 1] < F_ / FLOOR_X) F_ = (h[(D - 1) >> 1] + h[D >> 1]) / 2;
      }
    }
    win_[at_] = d;
    at_ = (at_ + 1) % N;
    if (n_ < N) n_++;
    if (n_ < N) return false;
    mean_ = trimmed(win_);
    if (mean_ > threshold() && wait_ == 0 && level_ != low && failedRun_ < GIVEUP) {
      base_ = mean_; from_ = level_; tried_++;
      go(low, St::Trial);
    } else if (level_ != top && probe_ == 0) {
      probeBase_ = mean_; from_ = level_; probes_++;
      int idx = 0;
      for (size_t i = 0; i < levels_.size(); ++i) if (levels_[i] == level_) { idx = (int)i; break; }
      go(levels_[idx - 1], St::Probe);
    }
    return level_ != was;
  }
  tw_[m_] = d;
  if (++m_ < N) return false;
  const double m = trimmed(tw_);
  if (state_ == St::Trial) {
    trialMean_ = m;                                                   // b: the cheapest level's window; now the fresh check
    go(from_, St::Check);
  } else if (state_ == St::Check) {
    checkMean_ = m;
    if (trialMean_ <= m - std::max(MARGIN_MS, MARGIN_X * m)) {        // the GPU was the limit
      kept_++; failedRun_ = 0; probe_ = probeWait_;
      int mid = -1;
      for (int l : levels_) if (l > from_ && l < low) { mid = l; break; }
      if (mid >= 0) go(mid, St::Refine); else go(low, St::Watch);
    } else {                                                          // the display or the page was
      reverted_++; failedRun_++; F_ = std::max(F_, m);
      wait_ = backoff_; backoff_ = std::min(WAIT_MAX, backoff_ * 2);
      go(from_, St::Watch);
    }
  } else if (state_ == St::Refine) {
    refineMean_ = m;
    if (m <= REFINE_X * trialMean_ || m < FAST_MS) { refined_++; go(level_, St::Watch); }
    else go(low, St::Watch);
  } else {                                                            // probe
    probeMean_ = m;
    if (m <= std::max(FAST_MS, PROBE_X * probeBase_)) {
      raised_++;
      if (level_ == top) { probe_ = 0; wait_ = backoff_; } else probe_ = probeWait_;   // back at the top: no trial at once
      go(level_, St::Watch);
    } else {
      probeWait_ = std::min(PROBE_MAX, probeWait_ * 2); probe_ = probeWait_;
      go(from_, St::Watch);
    }
  }
  return level_ != was;
}
bool Ladder::sync(const LadderKey& key) {
  if (has_key_ && key == key_) return false;
  has_key_ = true;
  key_ = key;
  reset(key.levels);
  return true;
}
void Ladder::forgive(const char* reason) { failedRun_ = 0; forgave_ = reason ? reason : ""; }
LadderStatus Ladder::status() const {
  static const char* const names[] = {"off", "watch", "trial", "check", "refine", "probe"};
  LadderStatus t;
  t.level = level_; t.state = names[(int)state_]; t.levels = levels_; t.F = F_; t.T = threshold(); t.mean = mean_; t.n = n_;
  t.base = base_; t.from = from_; t.trialMean = trialMean_; t.checkMean = checkMean_; t.refineMean = refineMean_; t.probeBase = probeBase_;
  t.probeMean = probeMean_; t.m = m_; t.wait = wait_; t.backoff = backoff_; t.probe = probe_; t.probeWait = probeWait_;
  t.tried = tried_; t.kept = kept_; t.reverted = reverted_; t.refined = refined_; t.probes = probes_; t.raised = raised_;
  t.counted = counted_; t.warm = warm_; t.failedRun = failedRun_; t.resting = failedRun_ >= ladder::GIVEUP; t.forgave = forgave_;
  return t;
}

// ---- the screen model: render.js create() in GL mode ----------------------------------------------------------------------
ScreenModel::ScreenModel(Sink& sink) : sink_(sink), lad_({0}) {
  std::memset(pal_, 0, sizeof pal_);
  for (int i = 0; i < 16; ++i) pal_[i * 4 + 3] = 255;
  std::memcpy(glow_, kDefaultGlow, 32);
  std::memcpy(palT_, pal_, 64);
  std::memcpy(glowT_, glow_, 32);
  std::memset(lastFb_, 0, sizeof lastFb_);
  std::memset(lastPlane_, 0, sizeof lastPlane_);
  sync_ladder();
  build_lut(pal_, preset_for_look(look_), floor_, lut_, glow_); ++lutBuilds_;   // render.js: rebuildLut() with no pipe yet, then tryGL():
  sink_.set_palette(pal_, glow_, false);
  sink_.set_look(effective_look(), floor_, lut_);
}
PresetDef ScreenModel::effective_look() const { return effective_preset(preset_for_look(look_), lad_.level()); }
void ScreenModel::rebuild_lut() {                       // one table build per change: the sink takes this one
  build_lut(pal_, preset_for_look(look_), floor_, lut_, glow_); ++lutBuilds_;
  sink_.set_look(effective_look(), floor_, lut_);
}
// The ladder starts over when the look, the scale, the canvas size or the GL context changes; true when that moved the level.
bool ScreenModel::sync_ladder() {
  const int was = lad_.level();
  LadderKey k;
  k.look = look_name(look_);
  k.levels = fx_on() ? ladder_levels(preset_for_look(look_)) : std::vector<int>{0};
  k.s = s_; k.w = cssW_; k.h = cssH_; k.gen = ctxGen_;
  lad_.sync(k);
  return lad_.level() != was;
}
void ScreenModel::resize(int s, double w, double h) {
  s_ = s < 1 ? 1 : s; cssW_ = w; cssH_ = h;
  if (sync_ladder()) rebuild_lut();                     // a new scale or size starts the ladder over
  invalidate();
}
void ScreenModel::invalidate() {
  dirty_ = true;
  if (haveFb_) present(false);
}
void ScreenModel::set_palette(const uint8_t pal64[64], const uint8_t glow32[32]) {
  std::memcpy(pal_, pal64, 64);
  std::memcpy(glow_, glow32 ? glow32 : kDefaultGlow, 32);
  std::memcpy(palT_, pal_, 64);
  std::memcpy(glowT_, glow_, 32);
  sink_.set_palette(pal_, glow_, false);
  rebuild_lut();
  invalidate();
}
bool ScreenModel::palette_moving() const { return std::memcmp(pal_, palT_, 64) != 0 || std::memcmp(glow_, glowT_, 32) != 0; }
bool ScreenModel::sync_palette(const uint8_t pal64[64], const uint8_t glow32[32], bool snap) {
  const uint8_t* g = glow32 ? glow32 : kDefaultGlow;
  if (snap) guard_.reset();                              // a launch, Reset or reboot: no history of the last cart
  if (!std::memcmp(palT_, pal64, 64) && !std::memcmp(glowT_, g, 32) && (!snap || !palette_moving())) return false;
  std::memcpy(palT_, pal64, 64);
  std::memcpy(glowT_, g, 32);
  if (!calm_ || snap) {
    std::memcpy(pal_, palT_, 64);
    std::memcpy(glow_, glowT_, 32);
    sink_.set_palette(pal_, glow_, false);
    rebuild_lut();
  }
  dirty_ = true;
  return true;
}
static void slew_bytes(uint8_t* cur, const uint8_t* tgt, int n, bool skip_alpha, int step) {
  for (int i = 0; i < n; ++i) {
    if (skip_alpha && (i & 3) == 3) continue;
    const int d = (int)tgt[i] - (int)cur[i];
    cur[i] = (uint8_t)(cur[i] + (d > step ? step : d < -step ? -step : d));
  }
}
void ScreenModel::set_screen(int look) {
  look_ = (look == kLookOff || (look >= 0 && look < kPresetCount)) ? look : kDefaultPreset;
  sync_ladder();                                        // a preset change starts the ladder over
  rebuild_lut();
  invalidate();
}
void ScreenModel::set_floor(int n) {
  floor_ = std::max(0, std::min(100, n));
  rebuild_lut();
  invalidate();
}
void ScreenModel::set_level(int n) {
  n = std::max(0, std::min(100, n));
  if (n == target_) return;
  target_ = n;
  if (!calm_) shown_ = n;                               // Calm slews; otherwise hard cuts stay hard
  dirty_ = true;                                        // the next draw() presents (and takes one slew step)
}
void ScreenModel::set_calm(bool on) {
  calm_ = on;
  if (!calm_) {
    shown_ = target_; gain_ = 1;
    if (palette_moving()) {
      std::memcpy(pal_, palT_, 64); std::memcpy(glow_, glowT_, 32);
      sink_.set_palette(pal_, glow_, false);
      rebuild_lut();
    }
  }
  prevY_ = 0; primed_ = false;
  guard_.reset();
  invalidate();
}
void ScreenModel::hold_ladder_level(int level) {
  const int was = lad_.level();
  lad_.hold(level);
  if (lad_.level() != was) { rebuild_lut(); invalidate(); }
}
void ScreenModel::context_restored() {
  ctxGen_++;
  sync_ladder();
  sink_.set_palette(pal_, glow_, false);
  sink_.set_look(effective_look(), floor_, lut_);
  invalidate();
}

// ---- Calm: the colour guard (the twin of createColourGuard in web/console/render.js) ----------------------------------------------
void ColourGuard::reset() {
  primed_ = false; pkOk_ = false; held_ = 0; hAll_ = 0; hRed_ = 0;
  std::memset(fl_, 0, sizeof fl_);
  std::memset(hp_, 0, sizeof hp_); std::memset(hc_, 0, sizeof hc_);
  for (auto& e : evAll_) e = -1000000;
  for (auto& e : evRed_) e = -1000000;
}
static int32_t cg_entry(const uint8_t pal[64], int l, int i) {
  const int o = i * 4;
  return (int32_t)(((((pal[o] * l + 50) / 100) >> 1) << 20) | ((((pal[o + 1] * l + 50) / 100) >> 1) << 10) | (((pal[o + 2] * l + 50) / 100) >> 1));
}
void ColourGuard::sums(const uint8_t* fb, const uint8_t* plane, const uint8_t pal[64], int level) {
  if (plane) {
    if (!pkOk_ || std::memcmp(pkPal_, pal, 64) != 0) {
      for (int l = 0; l <= 100; ++l) for (int i = 0; i < 16; ++i) pk_[l * 16 + i] = cg_entry(pal, l, i);
      std::memcpy(pkPal_, pal, 64); pkOk_ = true;
    }
  } else {
    for (int i = 0; i < 16; ++i) pk_[i] = cg_entry(pal, level, i);
  }
  int lvrow[256];                                       // a plane value's row in pk_: 255 (and anything over 100) is the backlight level
  for (int l = 0; l < 256; ++l) lvrow[l] = (l > 100 ? level : l) * 16;
  std::memset(sr_, 0, sizeof sr_); std::memset(sg_, 0, sizeof sg_); std::memset(sb_, 0, sizeof sb_);
  for (int y = 0; y < 144; ++y) {
    const int row = y * 160, c0 = (y >> 3) * kCellsX;
    for (int cx = 0; cx < kCellsX; ++cx) {
      const uint8_t* p = fb + row + cx * 8;
      int32_t a = 0;
      if (plane) {
        const uint8_t* q = plane + row + cx * 8;
        a = pk_[lvrow[q[0]] + (p[0] & 15)] + pk_[lvrow[q[1]] + (p[1] & 15)] + pk_[lvrow[q[2]] + (p[2] & 15)] + pk_[lvrow[q[3]] + (p[3] & 15)] +
            pk_[lvrow[q[4]] + (p[4] & 15)] + pk_[lvrow[q[5]] + (p[5] & 15)] + pk_[lvrow[q[6]] + (p[6] & 15)] + pk_[lvrow[q[7]] + (p[7] & 15)];
      } else {
        a = pk_[p[0] & 15] + pk_[p[1] & 15] + pk_[p[2] & 15] + pk_[p[3] & 15] + pk_[p[4] & 15] + pk_[p[5] & 15] + pk_[p[6] & 15] + pk_[p[7] & 15];
      }
      const int c = c0 + cx;
      sr_[c] += a >> 20; sg_[c] += (a >> 10) & 1023; sb_[c] += a & 1023;
    }
  }
}
static bool cg_sat_red(int64_t r, int64_t g, int64_t b) { const int64_t R = r * r, S = R + g * g + b * b; return S > 0 && 5 * R >= 4 * S; }
static bool cg_plain_red(int64_t r, int64_t g, int64_t b) { const int64_t R = r * r, S = R + g * g + b * b; return S > 0 && 5 * R < 3 * S; }
bool ColourGuard::check(const uint8_t* fb, const uint8_t* plane, const uint8_t pal[64], int level, bool measure_only) {
  sums(fb, plane, pal, level);
  if (!primed_) {
    std::memcpy(ar_, sr_, sizeof ar_); std::memcpy(ag_, sg_, sizeof ag_); std::memcpy(ab_, sb_, sizeof ab_);
    std::memset(dr_, 0, sizeof dr_); std::memset(dg_, 0, sizeof dg_); std::memset(db_, 0, sizeof db_);
    primed_ = true;
    return true;
  }
  int rev = 0, red_rev = 0;
  for (int c = 0; c < kCells; ++c) {
    const int ex = sr_[c] - ar_[c], ey = sg_[c] - ag_[c], ez = sb_[c] - ab_[c];
    const int m = std::max(std::max(ex < 0 ? -ex : ex, ey < 0 ? -ey : ey), ez < 0 ? -ez : ez);
    uint8_t f = 0;
    if (m >= kStepRed) {
      const bool red = (cg_sat_red(ar_[c], ag_[c], ab_[c]) && cg_plain_red(sr_[c], sg_[c], sb_[c])) ||
                       (cg_sat_red(sr_[c], sg_[c], sb_[c]) && cg_plain_red(ar_[c], ag_[c], ab_[c]));
      if (m >= kStep || red) {
        f = 1;
        bool back = (int64_t)ex * dr_[c] + (int64_t)ey * dg_[c] + (int64_t)ez * db_[c] < 0;
        for (int j = 0, n = hc_[c]; !back && j < n; ++j) {      // a return to one of the earlier colours of this cell: a cycle of three or more
          const int o = c * kHist + j;
          const int a = sr_[c] - hr_[o], b = sg_[c] - hg_[o], d = sb_[c] - hb_[o];
          if (a < kTol && -a < kTol && b < kTol && -b < kTol && d < kTol && -d < kTol) back = true;
        }
        if (back) { f = 2; ++rev; if (red) { f |= 4; ++red_rev; } }
      }
    }
    fl_[c] = f;
  }
  if (rev * kAreaDiv >= kCells && !measure_only) {
    const bool need_red = red_rev * kAreaDiv >= kCells;
    const bool ok_all = frame_ - evAll_[hAll_] >= kWindow;
    const bool ok_red = !need_red || frame_ - evRed_[hRed_] >= kWindow;
    if (!(ok_all && ok_red)) { ++held_; return false; }
    evAll_[hAll_] = frame_; hAll_ = (hAll_ + 1) % kBudget;
    if (need_red) { evRed_[hRed_] = frame_; hRed_ = (hRed_ + 1) % kBudgetRed; }
  }
  for (int c = 0; c < kCells; ++c) {
    if (fl_[c] == 0) continue;
    { const int o = c * kHist + hp_[c]; hr_[o] = ar_[c]; hg_[o] = ag_[c]; hb_[o] = ab_[c]; hp_[c] = (uint8_t)((hp_[c] + 1) % kHist); if (hc_[c] < kHist) ++hc_[c]; }
    dr_[c] = sr_[c] - ar_[c]; dg_[c] = sg_[c] - ag_[c]; db_[c] = sb_[c] - ab_[c];
    ar_[c] = sr_[c]; ag_[c] = sg_[c]; ab_[c] = sb_[c];
  }
  return true;
}
int ColourGuard::last_reversals() const { int n = 0; for (int c = 0; c < kCells; ++c) if (fl_[c] & 2) ++n; return n; }
int ColourGuard::last_red_reversals() const { int n = 0; for (int c = 0; c < kCells; ++c) if (fl_[c] & 4) ++n; return n; }

// Calm: the mean light Y of the frame (16-bin histogram x the shown colours, or each pixel at its own plane level; gamma-2
// light); the gain keeps the shown Y from rising more than kRise per presented frame and recovers at the same rate.
void ScreenModel::limiter() {
  double y = 0;
  const uint8_t* lb = lut_;
  auto lum_at = [lb](int level, int i) {
    const int o = (level * 16 + i) * 4;
    const double r = lb[o] / 255.0, g = lb[o + 1] / 255.0, b = lb[o + 2] / 255.0;
    return 0.2126 * r * r + 0.7152 * g * g + 0.0722 * b * b;
  };
  if (planeOn_) {                                       // each pixel at its own level
    // F4: lum_at() for the 101 levels and 16 colours once (1,616 calls) instead of once for each of 23,040 pixels. The same values, added in the same
    // order, so the sum is the same double.
    static_assert(W * H > 101 * 16, "the table is cheaper than the pixels");
    double tab[101][16];
    for (int l = 0; l <= 100; ++l) for (int i = 0; i < 16; ++i) tab[l][i] = lum_at(l, i);
    for (int i = 0; i < W * H; ++i) { const int l = lastPlane_[i]; y += tab[l > 100 ? shown_ : l][lastFb_[i] & 15]; }
  } else {
    int hist[16] = {};
    double lum[16];
    for (int i = 0; i < W * H; ++i) hist[lastFb_[i] & 15]++;
    for (int i = 0; i < 16; ++i) { lum[i] = lum_at(shown_, i); y += hist[i] * lum[i]; }
  }
  y /= W * H;
  const double cap = prevY_ + kRise;
  gain_ = primed_ && y > cap && y > 0 ? cap / y : 1;    // the first frame after Calm turns on is not a rise
  prevY_ = y * gain_;
  primed_ = true;
}

void ScreenModel::present(bool advance) {               // advance: a draw() frame, the only one that takes a slew step or moves the gain
  dirty_ = false;
  if (calm_ && advance) {
    if (shown_ != target_) shown_ = shown_ < target_ ? std::min(target_, shown_ + kSlew) : std::max(target_, shown_ - kSlew);
    if (palette_moving()) {                              // the colours take their step before the limiter reads them
      slew_bytes(pal_, palT_, 64, true, kPalStep); slew_bytes(glow_, glowT_, 32, false, kPalStep);
      sink_.set_palette(pal_, glow_, false);
      rebuild_lut();
    }
    limiter();
  }
  DrawState st;
  st.level = shown_; st.plane = planeOn_; st.s = s_; st.fx = fx_on(); st.glow = calm_ ? 0.5 : 1; st.gain = gain_;
  sink_.draw(st, lastFb_, planeOn_ ? lastPlane_ : nullptr);
}

// Draws only when something changed (spec 7.4): the framebuffer bytes, the level, the prefs or the size; Calm keeps drawing
// while its slew or gain is moving. Returns true when a frame was presented.
bool ScreenModel::draw(const uint8_t* fb, int level, const uint8_t* plane) {
  if (!clocked_) guard_.tick(1);                        // no clock() since the last draw: this call is one cart frame
  clocked_ = false;
  set_level(level);
  const bool plane_flip = (plane != nullptr) != planeOn_;
  const bool d_plane = plane && plane != lastPlane_ && std::memcmp(lastPlane_, plane, W * H) != 0;   // the C library's compare is far faster than a byte loop
  const bool d_fb = fb != lastFb_ && std::memcmp(lastFb_, fb, W * H) != 0;
  // Calm's colour guard looks at a picture before it is adopted: one that reverses too much colour is held back (the screen keeps the last one).
  if (calm_ && haveFb_ && (plane_flip || d_plane || d_fb) && !guard_.check(fb, plane, pal_, shown_)) return false;
  bool changed = false;
  if (plane_flip) {
    planeOn_ = plane != nullptr;
    changed = true;
    if (!plane) std::memset(lastPlane_, 255, sizeof lastPlane_);
  }
  if (d_plane) { std::memcpy(lastPlane_, plane, W * H); changed = true; }
  if (d_fb) { std::memcpy(lastFb_, fb, W * H); changed = true; }
  const bool first = !haveFb_;
  haveFb_ = true;
  if (!(changed || first || dirty_ || (calm_ && (shown_ != target_ || gain_ < 1 || palette_moving())))) return false;
  present(true);
  return true;
}

// A presented frame's interval is the one that follows it (until this call): the interval after a skipped frame says
// nothing about the GPU, so it is charged to the previous call's `drew` and fed only while a look is on.
void ScreenModel::frame(double now, bool drew) {
  const double d = now - lastRaf_;
  const bool prev = lastDrew_;
  lastRaf_ = now; lastDrew_ = drew;
  if (!fx_on()) return;
  if (lad_.frame(d, prev)) { rebuild_lut(); invalidate(); }
}

void ScreenModel::cpu_lut(int level, double gain, uint8_t out[64]) const {
  level = std::max(0, std::min(100, level));
  const double sg = gain < 1 ? std::sqrt(gain) : 1;     // gain 1: the LUT bytes untouched
  const uint8_t* row = lut_ + level * 16 * 4;
  for (int i = 0; i < 16; ++i) {
    for (int c = 0; c < 3; ++c) {
      const int v = row[i * 4 + c];
      out[i * 4 + c] = sg < 1 ? (uint8_t)std::floor(v * sg + 0.5) : (uint8_t)v;
    }
    out[i * 4 + 3] = 255;
  }
}

}  // namespace ember::display
