// hub_walk.cjs - scripted walking for the Castle tests: small helpers over a Sess (lib.cjs) that read the state dump and press masks.
// Positions in the dump are sub-pixels (256 per px); the helpers speak px. Nothing here reads the platform's random.
'use strict';
const { L, R, U, D, A, B } = require('./lib.cjs');

function makeWalk(S) {
  const W = { s: null, masks: [] };
  const step = (m) => { W.masks.push(m); W.s = S.st(m); return W.s; };
  const px = () => W.s.x / 256, py = () => W.s.y / 256;
  // press mask m until cond(s) holds (at most max ticks); returns the ticks used (max + 1 if it never held)
  const until = (cond, m, max) => {
    let n = 0;
    while (!cond(W.s)) { if (n >= max) return max + 1; step(typeof m === 'function' ? m(W.s) : m); n++; }
    return n;
  };
  // walk to within half a pixel of x: a coarse run, then one-tick taps (a tap moves 0.16 px)
  const walkTo = (x) => {
    until(() => Math.abs(px() - x) <= 3 || false, () => (px() < x ? R : L), 400);
    let n = 0;
    while (Math.floor(px()) !== Math.floor(x) && n++ < 200) { step(px() < x ? R : L); step(0); }
    until((s) => s.vx === 0, 0, 20);
  };
  // jump straight up from the current spot: hold A (and a direction for `drift` ticks) until Romi stands again; returns the apex in px above the start
  const jumpUp = (drift, dir) => {
    const y0 = py(); let apex = y0, n = 0;
    step(A | (dir || 0));
    while (n++ < 70) {
      step(A | (n < (drift || 0) ? (dir || 0) : 0));
      if (py() < apex) apex = py();
      if (W.s.ground && n > 3) break;
    }
    return y0 - apex;
  };
  const wait = (n) => { for (let i = 0; i < n; i++) step(0); };
  const living = (i) => W.s['e' + i + 'k'] !== 0;
  // fight the Dustlings on Romi's row: wait until the nearest is within 40 px (a bolt reaches 48), face it and cast; returns the casts used
  const killDust = (maxCasts, maxWait) => {
    let casts = 0, waited = 0;
    for (;;) {
      let t = -1, best = 1e9;
      for (let i = 0; i < 6; i++) {
        if (W.s['e' + i + 'k'] !== 1 || Math.abs(W.s['e' + i + 'y'] + 8 - (py() + 10)) > 6) continue;
        const d = Math.abs(W.s['e' + i + 'x'] + 4 - (px() + 3));
        if (d < best) { best = d; t = i; }
      }
      if (t < 0 || casts >= (maxCasts || 12)) break;
      if (best > 40) { if (waited++ > (maxWait || 600)) break; step(0); continue; }
      step(W.s['e' + t + 'x'] < px() ? L : R); step(0);   // turn to face it
      step(B); casts++; wait(19);                        // the cooldown is 18 ticks
    }
    return casts;
  };
  const dustNear = (x0, x1) => { for (let i = 0; i < 6; i++) if (W.s['e' + i + 'k'] === 1 && W.s['e' + i + 'x'] + 8 > x0 && W.s['e' + i + 'x'] < x1) return true; return false; };
  // the opening route (plan 2.2): G0 (sparkle the Dustling across the hedge from its east side, then clear the hedge with a full jump taken in the
  // middle of the takeoff window, x 88..100), G1 (kill the walkway's Dustlings from the floor's rung, climb the plank rungs three tiles at a time),
  // then up through the ceiling gap into H0
  const HEDGE_TAKEOFF = 95;
  const sparkleAcross = () => {
    until((s) => s.x / 256 <= 78, L, 200);
    until((s) => s.vx === 0, 0, 20);
    killDust(12, 900);
  };
  const hedgeJump = () => {
    until((s) => s.x / 256 >= 112, R, 100);   // a full run-up
    until((s) => s.x / 256 <= HEDGE_TAKEOFF, L, 100);
    until((s) => s.ground && s.x / 256 < 62, L | A, 120);
  };
  const crossG0 = () => {
    sparkleAcross();
    hedgeJump();
    until((s) => s.room !== 0, L, 400);
  };
  // G1: from the floor onto rung 11 (the walkway; wait until no Dustling is overhead), then 8, 5 and 2; each is a straight jump up under the next rung
  const FROM_X = [100, 96, 86, 84, 89];
  const FEET = [88, 64, 40, 16];
  const climb = (to, from) => {
    for (let r = from || 0; r < to; r++) {
      walkTo(FROM_X[r]);
      if (r === 0) until(() => !dustNear(FROM_X[0] - 24, FROM_X[0] + 18), 0, 800);
      for (let k = 0; k < 6; k++) {
        jumpUp(0, 0);
        if (W.s.ground && py() + 10 <= FEET[r] + 1) break;
        walkTo(FROM_X[r]);
      }
    }
  };
  // from rung 2 through the ceiling gap into H0, steering east on arrival so Romi lands on the floor beside the gap (the gap is 16 px wide)
  const upToH0 = () => {
    walkTo(FROM_X[4]);
    step(A);
    for (let i = 0; i < 70 && W.s.room === 1; i++) step(A);
    until((s) => s.ground && s.vy === 0, (s) => (s.vy < 0 ? A | R : R), 80);
  };
  // H0's floor has a 16 px gap at x 80..96: hop it from one side to the other with a full jump (dir L or R)
  const hopGap = (dir) => {
    walkTo(dir === L ? 102 : 74);
    until((s) => s.ground === 1 && s.vy === 0, 0, 10);
    step(A | dir);
    until((s) => s.ground === 1 || s.room !== 3, (s) => (s.vy < 0 ? A | dir : dir), 80);
    until((s) => s.vx === 0, 0, 20);
  };
  return Object.assign(W, { hopGap, step, px, py, until, walkTo, jumpUp, wait, living, killDust, crossG0, sparkleAcross, hedgeJump, HEDGE_TAKEOFF, climb, upToH0, dustNear });
}

module.exports = { makeWalk };
