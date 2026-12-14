'use strict';
// Model extension for the storm: the tier speed caps and late-game hazards.
// Mirrors TIER_SCORE, TIER_BOOST, K_HAIL, K_WISP, K_ICICLE and K_WAVE in last_ember.ember.
const FP = 256, GY = 120;
const TIER_SCORE = [0, 20000, 30000, 45000, 60000];
const TIER_BOOST = [0, 2, 4, 5, 6];
const SPEED_CAP = 768, RAMP_EVERY = 10;
const K_NONE = 0, K_HAIL = 6, K_WISP = 7, K_ICICLE = 8, K_WAVE = 9;
const HAIL_HOP = 700, WISP_EXTRA = 80, ICICLE_GRAV = 110, WAVE_EXTRA = 160;
function tierOf(score) { let t = 0; while (t < 4 && score >= TIER_SCORE[t + 1]) t++; return t; }
module.exports = {
  tierOf, TIER_TOP: SPEED_CAP + Math.trunc(SPEED_CAP * TIER_BOOST[4] / 12),
  nextSpeed(speed, t, score) {
    const cap = SPEED_CAP + Math.trunc(SPEED_CAP * TIER_BOOST[tierOf(score)] / 12);
    let s = speed;
    if ((t + 1) % RAMP_EVERY === 0 && s < cap) s += 1;
    if (s > cap) s = cap;
    return s;
  },
  step(h) {
    if (h.kind === K_HAIL) {
      h.x -= 64;
      h.vy += 36;
      h.y += h.vy;
      if (h.y >= (GY - 5) * FP) { h.y = (GY - 5) * FP; h.vy = -HAIL_HOP; }
    } else if (h.kind === K_WISP) {
      h.x -= WISP_EXTRA;
      const ph = (h.t + h.w) % 40;
      const wave = ph < 20 ? ph : 40 - ph;
      h.y += (wave - 10) * 64;
    } else if (h.kind === K_ICICLE) {
      if (h.t > h.w) {
        h.vy += ICICLE_GRAV;
        h.y += h.vy;
        if (h.y >= (GY - 9) * FP) { h.kind = K_NONE; }
      }
    } else if (h.kind === K_WAVE) {
      h.x -= WAVE_EXTRA;
    }
  },
  box(h, x, y) {
    if (h.kind === K_HAIL) return [x + 1, y + 1, x + 4, y + 4];
    if (h.kind === K_WISP) return [x + 1, y + 1, x + 7, y + 6];
    if (h.kind === K_ICICLE) return [x + 1, y + 2, x + 4, y + 10];
    if (h.kind === K_WAVE) return [x + 2, GY - 5, x + 10, GY];
    return [x, y, x, y];
  },
  onScreen(h, speed, react) {
    if (h.kind === K_ICICLE) return h.t > react;
    const extra = h.kind === K_HAIL ? 64 : h.kind === K_WISP ? WISP_EXTRA : h.kind === K_WAVE ? WAVE_EXTRA : 0;
    return h.x < 160 * FP - react * (speed + extra);
  },
};
