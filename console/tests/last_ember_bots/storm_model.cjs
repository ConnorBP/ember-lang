'use strict';
// Model extension for the storm: the tier speed caps and late-game hazards.
// Mirrors TIER_SCORE, TIER_BOOST, K_HAIL, K_WISP, K_ICICLE and K_WAVE in last_ember.ember.
const FP = 256, GY = 120, PX = 24;
const TIER_SCORE = [0, 20000, 30000, 45000, 60000];
const TIER_BOOST = [0, 2, 4, 5, 6];
const SPEED_CAP = 768, RAMP_EVERY = 10;
const JUMP_V = 922, FLARE_V = 742;
const K_NONE = 0, K_DROP = 3, K_FLAKE = 4, K_KINDLE = 5, K_HAIL = 6, K_WISP = 7, K_ICICLE = 8, K_WAVE = 9;
const HAIL_HOP = 700, WISP_EXTRA = 80, ICICLE_GRAV = 110, WAVE_EXTRA = 160;
const PU_NONE = 0, PU_SLOW = 1, PU_SHIELD = 2, PU_SURGE = 3, PU_MAGNET = 4, PU_PULSE = 5;
const SLOW_DUR = 320, SURGE_DUR = 360, MAGNET_DUR = 420;
const div = (a, b) => Math.trunc(a / b);
function flameH(heat) { return heat >= 3 ? 12 : heat === 2 ? 9 : 6; }
function hits(b, px0, py0, px1, py1) { return px0 < b[2] && px1 > b[0] && py0 < b[3] && py1 > b[1]; }
function tierOf(score) { let t = 0; while (t < 4 && score >= TIER_SCORE[t + 1]) t++; return t; }
function slowScale(sl) { if (sl <= 0) return 16; if (sl > 60) return 8; return 16 - div(sl * 8, 60); }
function stepPlayerEx(p, held, down) {
  const pressed = held && !p.prevHeld;
  if (p.ground) {
    if (pressed) {
      p.vy = -JUMP_V; p.ground = false; p.flared = false;
      p.flaresLeft = p.surge ? 2 : 0;
    }
  } else {
    if (pressed && !p.flared) {
      p.vy = -FLARE_V;
      if (p.surge && p.flaresLeft > 1) p.flaresLeft -= 1;
      else { p.flared = true; p.flaresLeft = 0; }
    }
    let grav = 56;
    if (p.vy < 0 && held) grav = p.surge ? 26 : 33;
    if (p.vy < -358 && !held) p.vy = -358;
    if (down) grav = 120;
    p.vy += grav;
    p.py += p.vy;
    if (p.py >= GY * FP) { p.py = GY * FP; p.vy = 0; p.ground = true; p.flaresLeft = 0; }
  }
  p.prevHeld = held;
  if (p.inv > 0) p.inv -= 1;
}
function stepStorm(h) {
  if (h.kind === K_DROP) {
    h.vy += 10;
    h.y += h.vy + 160;
    if (h.y >= (GY - 7) * FP) { h.kind = 1; h.y = GY * FP; h.w = 8; }
  } else if (h.kind === K_FLAKE) {
    h.x -= 96;
    const ph = h.t % 64;
    const bob = ph < 32 ? ph : 64 - ph;
    h.y += (bob - 16) * 3;
  } else if (h.kind === K_KINDLE) {
    h.y += (div(h.t, 8) % 2 === 0) ? 24 : -24;
  } else if (h.kind === K_HAIL) {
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
}
function stepHazEx(h, spd, hazStep, magnet, py, fh) {
  h.x -= spd;
  if (h.kind === K_KINDLE && magnet > 0) {
    const tx = (PX + 4) * FP;
    const ty = py - div(fh * FP, 2);
    const dx = tx - h.x;
    const dy = ty - h.y;
    if (dx > -76 * FP && dx < 20 * FP) {
      h.x += div(dx, 6);
      h.y += div(dy, 5);
    }
  }
  if (hazStep) {
    h.t += 1;
    stepStorm(h);
  }
  if (h.kind === K_NONE || h.x < -32 * FP) { h.kind = K_NONE; return false; }
  return true;
}
function stepPowerup(pu, spd, p, heat, hz) {
  if (!pu || pu.kind === PU_NONE) return;
  pu.x -= spd;
  pu.t += 1;
  pu.y += (div(pu.t, 6) % 2 === 0) ? 20 : -20;
  if (pu.x < -24 * FP) { pu.kind = PU_NONE; return; }
  const x = div(pu.x, FP), y = div(pu.y, FP);
  const top = div(p.py, FP) - flameH(heat) + 2, bot = div(p.py, FP);
  if (hits([x - 1, y - 1, x + 8, y + 8], PX + 1, top, PX + 7, bot)) {
    const k = pu.kind;
    pu.kind = PU_NONE;
    if (k === PU_SLOW) { pu.slow = SLOW_DUR; pu.slowAcc = 0; }
    else if (k === PU_SHIELD) { pu.shield = 1; }
    else if (k === PU_SURGE) { pu.surge = SURGE_DUR; if (!p.ground) { p.flared = false; p.flaresLeft = 2; } }
    else if (k === PU_MAGNET) { pu.magnet = MAGNET_DUR; }
    else if (k === PU_PULSE) {
      for (const h of hz) if (h.kind !== K_NONE && h.kind !== K_KINDLE) h.kind = K_NONE;
    }
  }
}
module.exports = {
  tierOf, TIER_TOP: SPEED_CAP + Math.trunc(SPEED_CAP * TIER_BOOST[4] / 12),
  PU_NONE, PU_SLOW, PU_SHIELD, PU_SURGE, PU_MAGNET, PU_PULSE,
  SLOW_DUR, SURGE_DUR, MAGNET_DUR,
  slowScale, stepPlayerEx, stepHazEx, stepPowerup,
  nextSpeed(speed, t, cap, rampEvery, score) {
    // Support both legacy 3-arg (speed, t, score) and extended calls
    const sc = arguments.length >= 5 ? score : cap;
    const capv = SPEED_CAP + Math.trunc(SPEED_CAP * TIER_BOOST[tierOf(sc)] / 12);
    let s = speed;
    if ((t + 1) % RAMP_EVERY === 0 && s < capv) s += 1;
    if (s > capv) s = capv;
    return s;
  },
  step: stepStorm,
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
