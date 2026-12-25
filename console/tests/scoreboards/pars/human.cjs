'use strict';
// The shared part of the par calibration (docs/ROADMAP.md, "Global Scoreboards for Every Game"): the seeded noise of the
// simulated players, the two player models, the nearest-rank percentile and the par rules. Integer arithmetic for the
// noise (no Math.log, sin or cos), so a run is the same on every machine. Nothing here runs as a spec: this directory is
// skipped by scoreboards_test.cjs, which reads only console/tests/scoreboards/*.cjs.

// FNV-1a over a string: the seed of one simulated run, from (cart, model, tier, seed)
function fnvStr(s) {
  let h = 2166136261 >>> 0;
  for (let i = 0; i < s.length; i++) { h ^= s.charCodeAt(i); h = Math.imul(h, 16777619) >>> 0; }
  return h >>> 0;
}
function seedOf(cart, model, tier, seed) { return fnvStr(cart + ':' + model + ':' + tier + ':' + seed); }
// mulberry32: every call returns an unsigned 32-bit integer
function rng(seed) {
  let a = seed >>> 0;
  return () => { a = (a + 0x6D2B79F5) >>> 0; let t = a; t = Math.imul(t ^ (t >>> 15), t | 1); t ^= t + Math.imul(t ^ (t >>> 7), t | 61); return ((t ^ (t >>> 14)) >>> 0); };
}
// Irwin-Hall of four integer uniforms in [0, 1023]: mean 0, sd about 1
function normal(r) { let s = 0; for (let i = 0; i < 4; i++) s += r() & 1023; return (s - 2046) / 591; }
// uniform integer in [lo, hi]
function uniform(r, lo, hi) { return lo + (r() % (hi - lo + 1)); }

// the two player models; every number the bots read comes from here, and pars.json records them
const MODELS = {
  first: {
    lat: 14, latSelf: 4,          // ticks the ball, enemies and boss are seen late; the own paddle or body
    dead: 4, minHold: 3,          // Ember Pong dead zone in px; the walkers use deadWalk
    deadWalk: 2,
    predS0: 6, predK: 0.10, spin: false, blend: 0.5,   // prediction error z*(S0 + K*px to go); blend of current and predicted y
    press: 4, smashP: 0,          // timing error of a press in ticks; chance of a smash per approach
    pauseLo: 30, pauseHi: 150,    // a pause at each step, in ticks
    puzzleLo: 300, puzzleHi: 900, // working out a puzzle element or a new area for the first time
    optional: 'all',
  },
  practiced: {
    lat: 8, latPool: [6, 8, 10], latSelf: 0, latSelfWalk: 2,
    dead: 2, minHold: 1, deadWalk: 1,
    predS0: 3, predK: 0.05, spin: true, blend: 1.0,
    press: 2, smashP: 0.3,
    pauseLo: 6, pauseHi: 24,
    puzzleLo: 0, puzzleHi: 0,
    optional: 'worth',
  },
};

// nearest rank over a sorted list of numbers (Infinity ranks a failed run slowest)
function nearestRank(sorted, q) { return sorted[Math.max(0, Math.ceil(q * sorted.length) - 1)]; }
function ceilTo(x, step) { return Math.ceil(x / step) * step; }
function floorTo(x, step) { return Math.floor(x / step) * step; }

// The par rules, pure functions of the committed rows (so a rule can be switched without measuring again).
//   pong rows: [tier, seed, lat, win, ticks, s0, s1]           (practiced rows only; wins have win = 1)
//   mosskeep and tidewatch rows: [seed, done, secs, ticks, penalty, deaths, splits]   (first-time rows)
// pong: A = plain P75 of the practiced wins, B = A clamped so the fastest win earns under 1000 points, C = A with the speed
// term capped in the cart (lb_match_points: EP_SPEED_CAP 995, owner's choice 2026-12-21; the shipped rule)
function pongTierStats(rows, tier) {
  const wins = rows.filter((x) => x[0] === tier && x[3] === 1).map((x) => Math.floor(x[4] / 60)).sort((a, b) => a - b);
  return { wins, n: wins.length, p75: wins.length ? nearestRank(wins, 0.75) : null, fastest: wins.length ? wins[0] : null };
}
function pongPar(rows, tier, rule) {
  const st = pongTierStats(rows, tier);
  const a = ceilTo(st.p75, 5);
  if (rule === 'A' || rule === 'C') return a;   // C: plain P75; the speed term is capped in the cart, not by the par
  return Math.min(a, floorTo(st.fastest + 199, 5));
}
// completion boards: P90 of all seeds, a failed run ranked slowest; null when P90 lands on a failure
function completionPar(rows) {
  const t = rows.map((x) => (x[1] ? x[2] : Infinity)).sort((a, b) => a - b);
  const p90 = nearestRank(t, 0.9);
  return p90 === Infinity ? null : ceilTo(p90, 60);
}
function parOf(cart, rows, rule) {
  if (cart === 'ember_pong') return [0, 1, 2].map((t) => pongPar(rows, t, rule || 'C'));
  return completionPar(rows);
}

module.exports = { fnvStr, seedOf, rng, normal, uniform, MODELS, nearestRank, ceilTo, floorTo, pongTierStats, pongPar, completionPar, parOf };
