// hub_walk.cjs - scripted walking for the Castle tests: small helpers over a Sess (lib.cjs) that read the state dump and press masks.
// Positions in the dump are sub-pixels (256 per px); the helpers speak px. Nothing here reads the platform's random.
'use strict';
const path = require('path');
const { L, R, U, D, A, B } = require('./lib.cjs');
const HM = require('./hub_model.cjs');
const RT = require('./hub_route.cjs');
const REPO_DEFAULT = path.resolve(__dirname, '..', '..', '..');
let WORLD = null;   // the route graph (hub_route.cjs) is built once per process: its leaps are searched on the model, which hub_test proves equal to the cart

function makeWalk(S, repo) {
  if (!WORLD) {
    const cart = HM.loadCart(repo || REPO_DEFAULT);
    const src = require('fs').readFileSync(path.join(repo || REPO_DEFAULT, 'console', 'carts', 'romis_castle', 'hub_rooms.ember'), 'utf8');
    const ex = src.match(/const HUB_EXITS: i64\[\d+\] = \[([\s\S]*?)\];/)[1].replace(/\/\/.*$/gm, '').split(',').map((x) => x.trim()).filter((x) => x).map(Number);
    WORLD = new RT.World(cart, ex);
  }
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
  // the opening route (plan 2.2): G0 (clear the hedge with a full jump taken in the middle of the takeoff window, x 105..117, with the Dustling alive:
  // it patrols x 8..30, west of every landing, then fight it from the landing strip), G1 (kill the walkway's Dustlings from the floor's rung, climb
  // the plank rungs three tiles at a time), then up through the ceiling gap into H0
  const HEDGE_TAKEOFF = 111;
  const hedgeJump = () => {
    until((s) => s.x / 256 >= 128, R, 100);   // a full run-up
    until((s) => s.x / 256 <= HEDGE_TAKEOFF, L, 100);
    until((s) => s.ground && s.x / 256 < 78, L | A, 120);
  };
  // the route bot (hub_route.cjs) drives this walker's own step, so the masks land in W.masks like every other press
  const runner = () => {
    if (!W._rn) { W._rn = new RT.Runner(S, WORLD); W._rn.step = function (m) { const s = step(m); this.s = s; return s; }; }
    W._rn.s = W.s;
    return W._rn;
  };
  const gotoNode = (room, feet, legs) => runner().goto((n) => n.room === room && (feet === undefined || n.feet === feet), legs || 40);
  // G0 -> G1 by the route bot: the hedge jumped, the Dustling sparkled
  const crossG0 = () => { gotoNode(1, undefined, 20); };
  // G1: the rungs, by feet row (88 the walkway, 64, 40, 16 the top plank under the ceiling gap); `to` counts rungs from the floor
  const FEET = [88, 64, 40, 16];
  const climb = (to) => { gotoNode(1, FEET[to - 1], 30); };
  // from G1 up through the ceiling gap onto the Foyer floor
  const upToH0 = () => { runner().goto((n) => n.room === 3 && n.feet === 120 && n.x1 >= 36 && n.x0 <= 50, 40); };
  // H0's floor has a 16 px gap at x 80..96: hop it from one side to the other with a full jump (dir L or R)
  const hopGap = (dir) => {
    walkTo(dir === L ? 102 : 74);
    until((s) => s.ground === 1 && s.vy === 0, 0, 10);
    step(A | dir);
    until((s) => s.ground === 1 || s.room !== 3, (s) => (s.vy < 0 ? A | dir : dir), 80);
    until((s) => s.vx === 0, 0, 20);
  };
  return Object.assign(W, { hopGap, step, px, py, until, walkTo, jumpUp, wait, living, killDust, crossG0, hedgeJump, HEDGE_TAKEOFF, climb, upToH0, gotoNode, dustNear });
}

module.exports = { makeWalk };
