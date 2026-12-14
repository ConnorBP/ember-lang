'use strict';
// Model extension for the storm: the tier speed caps and the hail. Mirrors TIER_SCORE, TIER_BOOST and K_HAIL in last_ember.ember.
const FP = 256, GY = 120;
const TIER_SCORE = [0, 20000, 30000, 45000, 60000];
const TIER_BOOST = [0, 2, 4, 5, 6];
const SPEED_CAP = 768, RAMP_EVERY = 10, K_HAIL = 6, HAIL_HOP = 700;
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
    if (h.kind !== K_HAIL) return;
    h.x -= 64;
    h.vy += 36;
    h.y += h.vy;
    if (h.y >= (GY - 5) * FP) { h.y = (GY - 5) * FP; h.vy = -HAIL_HOP; }
  },
  box(h, x, y) { return h.kind === K_HAIL ? [x + 1, y + 1, x + 4, y + 4] : [x, y, x, y]; },
};
