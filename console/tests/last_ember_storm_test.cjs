'use strict';
// last_ember_storm_test.cjs <repo root> <module.js>
// The late game of LAST EMBER, played by bots through the console ABI from node (no page, no emscripten).
// The cart source is read from console/carts, so it does not need the module to be rebuilt.
//   1. below 20,000 points the cart behaves exactly as the cart before the storm (fixtures/last_ember_before_storm.ember):
//      the inputs a bot gave the old cart, replayed on the new one, give the same screen and state on every tick
//   2. every pattern of every tier is cleared with no hit by a solver that sees only what is on screen
//   3. the solver reaches 100,000 points with no hit and no model mismatch, also with a 200 ms reaction time
//   4. a bot that cruises on fixed distances after 20,000 (habit N2), on the cart before the storm and on the storm
//      cart. The seeds are ones where the old cart's N2 coasts: it must reach 60,000 there (the control) and the
//      storm cart's N2 must not. LAST_EMBER_FULL adds habits N1 and N2_scaled and more seeds, as information only.
//      N1 dies about 2,000 points after 20,000 with a speed change alone, so it says nothing about the new hazards.
// The model (last_ember_bots/model.cjs) is checked against the real cart on every tick of every run.
// The default run takes about 50 seconds; LAST_EMBER_FULL=1 plays more seeds and both reaction times everywhere.
const fs = require('fs');
const path = require('path');
const H = require('./last_ember_bots/harness.cjs');
const R = require('./last_ember_bots/play.cjs');
const B = require('./last_ember_bots/bots.cjs');
const Storm = require('./last_ember_bots/storm_model.cjs');

const root = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const modulePath = path.resolve(process.argv[3] || path.join(root, 'web/console/ember_console.js'));
const newCart = fs.readFileSync(path.join(root, 'console/carts/last_ember.ember'), 'utf8');
const oldCart = fs.readFileSync(path.join(__dirname, 'fixtures/last_ember_before_storm.ember'), 'utf8');

const STORM_SCORE = 20000;
const NAIVE_HABITS = {
  N1: { jumpAt: 10, hold: 9, duckAt: 30 },
  N2: { jumpAt: 18, hold: 9, duckAt: 30 },
  N2_scaled: { jumpAt: 18, hold: 9, duckAt: 30, scaleBySpeed: true },
};
const GATED_HABIT = 'N2';
const GATED_CAP = 60000;
const FULL = process.env.LAST_EMBER_FULL === '1';
const failures = [];
const check = (ok, what) => { if (!ok) { failures.push(what); console.log('  FAIL ' + what); } };
const t0 = Date.now();
const lap = (what) => console.log(`  (${what}: ${((Date.now() - t0) / 1000).toFixed(1)} s elapsed)`);

function replayBelowStorm(C, seed, who) {
  const masks = [], fnv = [], dumps = [];
  C.start(oldCart, seed);
  const bot = who === 'naive' ? B.makeNaive(NAIVE_HABITS.N1) : B.makeSolver({});
  let s = null, prevHeld = false, overAt = 0;
  for (let t = 1; t <= 40000; t++) {
    let m = 0;
    if (t === 30) m = 64;
    else if (t > 30 && s.mode === 2) { if (!overAt) overAt = t; m = t - overAt === 60 ? 16 : 0; }
    else if (t > 30) { overAt = 0; s._prevHeld = prevHeld; m = bot.act(s, null); }
    s = C.tick(m);
    prevHeld = (m & 16) !== 0;
    masks.push(m); fnv.push(C.fbHash()); dumps.push(JSON.stringify(s));
    if (s.score >= STORM_SCORE) break;
  }
  C.start(newCart, seed);
  for (let i = 0; i < masks.length; i++) {
    const s2 = C.tick(masks[i]);
    if (C.fbHash() !== fnv[i] || JSON.stringify(s2) !== dumps[i]) return { ticks: masks.length, diverged: i + 1 };
  }
  return { ticks: masks.length, diverged: -1 };
}

function patch(src, from, to) {
  if (src.split(from).length !== 2) throw new Error('patch target not unique: ' + from);
  return src.replace(from, to);
}

(async () => {
  const C = await H.openConsole(modulePath);
  const ext = Storm;

  console.log('1. below 20,000 points: replayed inputs give the same screen and state as the cart before the storm');
  for (const [who, seed] of (FULL ? [['solver', 1], ['solver', 2], ['solver', 3], ['naive', 4], ['naive', 5]] : [['solver', 1]])) {
    const r = replayBelowStorm(C, seed, who);
    console.log(`  ${who} seed ${seed}: ${r.ticks} ticks, ${r.diverged < 0 ? 'identical' : 'DIVERGED at tick ' + r.diverged}`);
    check(r.ticks > 9000, `${who} seed ${seed} reached the storm score (${r.ticks} ticks)`);
    check(r.diverged < 0, `${who} seed ${seed} replay identical below ${STORM_SCORE}`);
  }
  lap('identity');

  console.log('2. every pattern, back to back at the top speed, cleared by the solver');
  const patterns = +/TIER_PATTERNS: i64\[5\] = \[0, \d+, \d+, \d+, (\d+)\]/.exec(newCart)[1];
  check(patterns === 17, `17 late patterns (found ${patterns})`);
  for (let p = 0; p < patterns; p++) {
    let src = patch(newCart, 'let p: i64 = rnd(TIER_PATTERNS[g_tier]);', `let p: i64 = ${p}; rnd(TIER_PATTERNS[g_tier]);`);
    src = patch(src, '    g_score = 0; g_sacc = 0;', '    g_score = 60000; g_sacc = 0;');
    src = patch(src, 'g_speed = SPEED_START; g_dist = 0;', `g_speed = ${Storm.TIER_TOP}; g_dist = 0;`);
    let hits = 0, planned = 0, modelErrors = 0, full = 0;
    for (const react of FULL ? [0, 12] : [12]) {
      const r = R.newResult(1, 'solver');
      const solver = B.makeSolver({ react });
      R.play(C, R.begin(C, src, 1), (x) => solver.act(x, ext), { ext, maxTicks: FULL ? 2500 : 1500 }, r, 1e12);
      hits += r.hits; planned += solver.stats.plannedHits; modelErrors += r.modelErrors; full = Math.max(full, r.full);
    }
    check(hits === 0 && planned === 0, `pattern ${p}: hits ${hits}, planned hits ${planned}`);
    check(modelErrors === 0 && full === 0, `pattern ${p}: model errors ${modelErrors}, full-slot drops ${full}`);
  }
  console.log(`  ${patterns} patterns at speed ${Storm.TIER_TOP}, solver reaction ${FULL ? '0 and 200 ms' : '200 ms'}`);
  lap('patterns');

  console.log('3. solver to 100,000 points');
  for (const [seed, react] of (FULL ? [[1, 0], [2, 0], [3, 0], [4, 12], [5, 12]] : [[1, 12]])) {
    const r = await R.runOne(C, newCart, 'solver', seed, { ext, maxScore: 100000, solver: { react } });
    console.log(`  seed ${seed} reaction ${react * 1000 / 60 | 0} ms: score ${r.score}, hits ${r.hits}, kindling eaten ${r.pickups}, top speed ${r.maxSpeed}, model errors ${r.modelErrors}`);
    check(r.score >= 100000 && !r.died, `solver seed ${seed} reaction ${react}: reached 100000 (score ${r.score})`);
    check(r.hits === 0 && r.modelErrors === 0 && r.full === 0, `solver seed ${seed}: hits ${r.hits}, model errors ${r.modelErrors}, full-slot drops ${r.full}`);
    check(r.maxSpeed === Storm.TIER_TOP, `solver seed ${seed}: top speed ${r.maxSpeed}`);
  }
  lap('solver');

  console.log(`  4. cruising on habit after 20,000 points (gated: N2 reaches ${GATED_CAP} on the cart before the storm and not on the storm cart)`);
  const seeds = FULL ? [510, 513, 515, 524, 526, 528, 543, 544] : [510, 515, 524];
  const habits = FULL ? Object.keys(NAIVE_HABITS) : [GATED_HABIT];
  const cruise = (cart, cartExt) => {
    const scores = {};
    for (const name of habits) scores[name] = [];
    for (const seed of seeds) {
      const snap = R.leadSnapshot(C, cart, seed, { ext: cartExt });
      for (const name of habits) {
        const nv = B.makeNaive(NAIVE_HABITS[name]);
        const cap = name === GATED_HABIT ? GATED_CAP : 100000;
        const r = R.fromSnapshot(C, snap, (x) => nv.act(x, cartExt), { ext: cartExt }, cap, name);
        check(r.modelErrors === 0, `${name} seed ${seed}: model errors ${r.modelErrors}`);
        scores[name].push(r.score);
      }
    }
    return scores;
  };
  const stormScores = cruise(newCart, ext);
  const beforeScores = cruise(oldCart, null);
  for (const name of habits) {
    console.log(`  ${name}: storm cart died at ${stormScores[name].join(', ')}; before the storm ${beforeScores[name].join(', ')}`);
  }
  check(Math.min(...beforeScores[GATED_HABIT]) >= GATED_CAP, `control: ${GATED_HABIT} reaches ${GATED_CAP} on the cart before the storm: worst ${Math.min(...beforeScores[GATED_HABIT])}`);
  check(Math.max(...stormScores[GATED_HABIT]) < GATED_CAP, `${GATED_HABIT} does not reach ${GATED_CAP} on the storm cart: best ${Math.max(...stormScores[GATED_HABIT])}`);
  lap('cruise');

  if (failures.length) { console.log(`last_ember_storm_test: FAIL (${failures.length})`); process.exit(1); }
  console.log('last_ember_storm_test: PASS');
})().catch((e) => { console.error(e); process.exit(1); });
