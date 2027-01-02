#!/usr/bin/env node
/* display_lut_test: the display look-up table and its page copies, in node (no browser).
   usage: node console/tests/display_lut_test.cjs [REPO_ROOT]
   Checks (docs/planning/plan_DISPLAY.md 11.4):
     - web/console/display.js is byte for byte tools/display/display.js; display_presets.js matches presets.json;
     - EP.Render.buildLut for every preset at floors 0 and 55 equals display_lut_vectors.json (made by ref.py);
     - the plane vector (cells, plane values, backlight -> expected RGB) equals the LUT rows;
     - LUT row 100 at floor 0 equals the palette bytes, so FX off at the default is today's picture;
     - gapEff and gauss9 equal their pinned values;
     - the quality ladder (render.js createLadder) on synthetic traces: 24-48 Hz displays trial once and learn their
       rate, slow GPUs end at the right level, probes recover from a slowdown that was not the GPU's, resets, back-offs;
       the trimmed-mean window, the 60-interval warm-up, the A/B/A trial check (b against a fresh window c, the margin),
       a false floor that decays slowly (DECAY_N blocks), the probe back-off, hitches, the give-up after GIVEUP = 3
       failed trials and its two clears (a cart load, the page visible again; a hot swap does not clear), and the
       recorded cold-load traces of display_ladder_traces.json (no trial);
     - the dev mock's palette is the same palette (so a page on the mock shows the same LUT). */
'use strict';
const fs = require('fs'), path = require('path');
const root = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
let checks = 0, failed = 0;
function ok(cond, msg) { checks++; if (!cond) { failed++; console.log('FAIL ' + msg); } return !!cond; }
const rd = (p) => fs.readFileSync(path.join(root, p));

// the page copies
ok(Buffer.compare(rd('tools/display/display.js'), rd('web/console/display.js')) === 0, 'web/console/display.js differs from tools/display/display.js (run node tools/display/embed_web.cjs)');
const pj = JSON.parse(rd('tools/display/presets.json').toString('utf8'));
delete pj._doc;
global.window = {};
global.location = { hash: '' };
new Function(rd('web/console/display_presets.js').toString('ascii'))();       // sets window.EPD_PRESETS
ok(JSON.stringify(window.EPD_PRESETS) === JSON.stringify(pj), 'display_presets.js differs from presets.json (run node tools/display/embed_web.cjs)');
new Function(rd('web/console/display.js').toString('ascii'))();
new Function(rd('web/console/render.js').toString('ascii'))();
const R = window.EP.Render;
ok(typeof R.buildLut === 'function' && window.EPD && typeof window.EPD.create === 'function', 'EP.Render / EPD are loaded');

const V = JSON.parse(rd('console/tests/display_lut_vectors.json').toString('utf8'));
const pal = new Uint8Array(64);
V.palette.forEach((c, i) => c.forEach((v, k) => { pal[i * 4 + k] = v; }));
function fnv1a(b) { let h = 2166136261; for (let i = 0; i < b.length; i++) { h ^= b[i]; h = Math.imul(h, 16777619) >>> 0; } return h; }
const hex = (b, o, n) => Array.from(b.subarray(o, o + n)).map((x) => ('0' + x.toString(16)).slice(-2)).join('');

for (const name of pj.order) {
  for (const floor of [0, 55]) {
    const key = name + ':' + floor, want = V.luts[key];
    const lut = R.buildLut(pal, pj.presets[name], floor);
    ok(lut.length === 16 * 256 * 4, key + ' LUT size');
    ok(want && fnv1a(lut) === want.fnv, key + ' LUT fnv ' + (want && fnv1a(lut).toString(16)) + ' != ' + (want && want.fnv.toString(16)));
    for (const r of V.rows) ok(want && hex(lut, r * 64, 64) === want.rows[String(r)], key + ' row ' + r);
  }
  // row 100 at floor 0 is the palette, every channel; alpha is the accept value (255 on an index that does not bloom)
  const lut = R.buildLut(pal, pj.presets[name], 0);
  let same = true;
  for (let i = 0; i < 16; i++) for (let c = 0; c < 3; c++) if (lut[(100 * 16 + i) * 4 + c] !== pal[i * 4 + c]) same = false;
  ok(same, name + ': row 100 at floor 0 equals the palette bytes');
  ok(lut[3] === 255, name + ': VOID accepts bloom fully');
  // level 0 at floor 0 is black; the floor lifts it
  ok(hex(lut, 0, 3) === '000000' && hex(lut, 15 * 4, 3) === '000000', name + ': row 0 is black');
  const f55 = R.buildLut(pal, pj.presets[name], 55);
  ok(f55[(0 * 16 + 7) * 4] === Math.floor((pal[7 * 4] * 55 + 50) / 100), name + ': floor 55 lifts row 0');
}

// the light plane: a cell shows at its plane value when that is 0..100, else at the backlight; the expected RGB is the
// vectors' soft:0 row at that level (plan_DISPLAY.md 3). The same case is checked in C++ (lit.hpp) in the headless test.
{
  const P = V.plane, lut = R.buildLut(pal, pj.presets.soft, 0);
  ok(P && P.fb.length === P.plane.length && P.plane.length === P.rgb.length && P.rgb.length > 8, 'the plane vector is well formed');
  let bad = 0;
  P.fb.forEach((idx, i) => {
    const lv = P.plane[i] <= 100 ? P.plane[i] : P.level;
    if (hex(lut, (lv * 16 + idx) * 4, 3) !== P.rgb[i]) bad++;
  });
  ok(bad === 0, 'plane vector: ' + bad + ' cells differ from the LUT row at their level');
  ok(P.plane.includes(255) && P.plane.some((v) => v > 100 && v < 255) && P.plane.includes(0) && P.plane.includes(100), 'the plane vector covers ambient, above-100, 0 and 100');
}

// pins
for (const gap of Object.keys(V.gapEff)) for (const s of Object.keys(V.gapEff[gap])) {
  ok(Math.abs(R.gapEff(+gap, +s) - V.gapEff[gap][s]) < 1e-9, 'gapEff(' + gap + ', ' + s + ')');
}
for (const sg of Object.keys(V.gauss9)) {
  const g = R.gauss9(+sg);
  ok(g.length === 5 && g.every((v, i) => Math.abs(v - V.gauss9[sg][i]) < 1e-9), 'gauss9(' + sg + ')');
  ok(Math.abs(g[0] + 2 * (g[1] + g[2] + g[3] + g[4]) - 1) < 1e-12, 'gauss9(' + sg + ') sums to 1');
}
ok(R.gapEff(0.24, 2) === 0 && R.gapEff(0.24, 6) > 0.06, 'gapEff is off below 3x');

// the quality ladder (render.js createLadder, spec 8): a pure state machine, driven here by synthetic traces of the
// interval after each presented frame. A trace is a cost model: cost(level, i) = that interval (ms) at the ladder's
// current level for the i-th frame fed, so "the GPU" answers each level change the way the model says.
{
  const X = R.LADDER || {};
  ok(typeof R.createLadder === 'function' && typeof R.watchVisibility === 'function' && typeof R.ladderLevels === 'function' && X.WINDOW === 30 && X.MIN_MS === 20 &&
     X.FLOOR_X === 1.25 && X.MARGIN_MS === 2.5 && X.MARGIN_X === 0.15 && X.DECAY_N === 10 && X.GIVEUP === 3 && X.GPU_X === undefined && X.FAST_MS === 18 && X.REFINE_X === 1.1 && X.PROBE_X === 1.15 && X.STALL_MS === 250 &&
     X.WAIT === 600 && X.WAIT_MAX === 9600 && X.PROBE === 1800 && X.PROBE_MAX === 14400 && X.TRIM === 3 && X.HITCH_X === 2.5 && X.WARMUP === 60, 'the ladder is exported with its constants');
  const mk = (look) => R.createLadder(R.ladderLevels(look ? pj.presets[look] : null));
  const lv = (look) => (typeof R.ladderLevels === 'function' ? R.ladderLevels(look ? pj.presets[look] : null) : []).join(',');
  ok(lv('soft') === '0,1,2' && lv('glow') === '0,1,2' && lv('crisp') === '0,2' && lv(null) === '0',
     'levels: Soft and Warm glow 0, 1, 2; Crisp 0, 2 (its level 1 changes nothing); no look: 0 only');
  // feed n frames through cost(level, i); returns the status, the levels seen, and the level changes [counted, from, to]
  const drive = (L, n, cost, at) => {
    const seen = new Set([L.level]), ch = [];
    for (let i = 0; i < n; i++) {
      const was = L.level;
      L.frame(cost(was, (at || 0) + i), true);
      if (L.level !== was) { ch.push([L.status().counted, was, L.level]); seen.add(L.level); }
    }
    return { st: L.status(), seen: [...seen].sort().join(','), ch };
  };
  const flat = (d) => () => d;                                       // the display or the page sets the pace, the GPU is cheap
  const near = (a, b) => Math.abs(a - b) < 1e-6;
  const S = (r) => JSON.stringify(r.st && { level: r.st.level, state: r.st.state, F: r.st.F, tried: r.st.tried, kept: r.st.kept, reverted: r.st.reverted, refined: r.st.refined, probes: r.st.probes, raised: r.st.raised }) + ' changes ' + JSON.stringify(r.ch.slice(0, 6));

  // (1) a steady display slower than 20 ms with cheap GPU work: one trial, reverted, F learns the cadence, no other trial
  for (const d of [33.3, 41.7, 20.8]) {
    const r = drive(mk('soft'), 20000, flat(d));
    ok(r.st.level === 0 && r.st.tried === 1 && r.st.reverted === 1 && near(r.st.F, d) && r.ch.length === 2 && r.ch[0][0] === 90 && r.ch[1][0] === 120,
       (1000 / d).toFixed(0) + ' Hz, cheap GPU: exactly one trial (counted frames 90-120, after the 60 of warm-up), then F = ' + d + ' and no other trial in 20000 frames: ' + S(r));
  }
  // (2) a GPU slow from the first frame whose bloom cost is flat (levels 0 and 1 the same, bloom off fast): level 2
  const FLAT = (l) => [33.3, 33.3, 16.7][l], L1 = (l) => [33.3, 16.7, 16.7][l];
  let r = drive(mk('soft'), 20000, FLAT);
  ok(r.st.level === 2 && r.st.state === 'watch' && r.st.tried === 1 && r.st.kept === 1 && r.st.refined === 0 && r.st.F === 0 &&
     JSON.stringify(r.ch.slice(0, 4)) === '[[90,0,2],[120,2,0],[150,0,1],[180,1,2]]',
     'slow GPU, flat bloom cost: one trial (0 -> 2, back to 0 for the check, kept: 2), refine tries level 1 and goes back to 2, and stays: ' + S(r));
  // (3) a GPU slow from the first frame where level 1 is enough: level 1
  r = drive(mk('soft'), 20000, L1);
  ok(r.st.level === 1 && r.st.state === 'watch' && r.st.tried === 1 && r.st.kept === 1 && r.st.refined === 1 &&
     JSON.stringify(r.ch.slice(0, 3)) === '[[90,0,2],[120,2,0],[150,0,1]]', 'slow GPU, level 1 enough: one trial (0 -> 2, check at 0), refine keeps level 1: ' + S(r));
  // (4) a GPU that turns slow after 5000 fast frames (a heavier scene): the right level, the trial within 30 frames
  for (const [name, m, want] of [['flat bloom cost', FLAT, 2], ['level 1 enough', L1, 1]]) {
    r = drive(mk('soft'), 20000, (l, i) => (i < 5000 ? 16.7 : m(l)));
    ok(r.st.level === want && r.st.state === 'watch' && r.st.tried === 1 && r.ch.length > 0 && r.ch[0][0] > 5000 && r.ch[0][0] <= 5030,
       'slow after 5000 fast frames, ' + name + ': level ' + want + ', the trial within 30 frames (at ' + (r.ch[0] && r.ch[0][0]) + '): ' + S(r));
  }
  // (5) a slowdown that is not the GPU's (the main thread busy, every level 33.3 ms) and ends 10 frames into the trial: the
  // trial's window (10 slow, 20 fast) is no gain against the fresh check window at the start level (all fast), so the look
  // stays at level 0 (the v3.1 rule kept the trial, ran reduced for 1800 frames and needed a step-up probe to come back)
  for (const look of ['soft', 'crisp']) {
    const end = 100;                                                // frames 0..99 slow: 60 of warm-up, the 30-frame window, then 10 of the trial
    r = drive(mk(look), 20000, (l, i) => (i < end ? 33.3 : 16.7));
    ok(r.st.level === 0 && r.st.tried === 1 && r.st.kept === 0 && r.st.reverted === 1 && r.st.probes === 0 && JSON.stringify(r.ch) === '[[90,0,2],[120,2,0]]' && near(r.st.F, 16.7),
       look + ': a slowdown that ends during a trial: the check at level 0 says the trial gained nothing, level 0 for good: ' + S(r));
  }
  // (6) a pipelined GPU at 18-30 ms: intervals alternate 16.7 / 33.3 (no run of slow frames), bloom off is fast
  r = drive(mk('soft'), 3000, (l, i) => (l === 0 ? (i % 2 ? 33.3 : 16.7) : 16.7));
  ok(r.st.tried >= 1 && r.ch.length > 0 && r.ch[0][0] === 90 && r.st.level > 0, 'alternating 16.7 / 33.3 ms (mean 25) starts a trial at counted frame 90 (30 after the warm-up) and drops the look: ' + S(r));
  // (7) fast displays never start a trial (with jitter; and 60 Hz with one frame in 10 dropped, mean 18.3 ms)
  let seed = 12345;
  const rnd = () => { seed = (Math.imul(seed, 1103515245) + 12345) >>> 0; return (seed >>> 8) / 16777216; };
  for (const [name, f] of [['60 Hz', () => 16.7 + (rnd() - 0.5)], ['90 Hz', () => 11.1 + (rnd() - 0.5)], ['120 Hz', () => 8.3 + (rnd() - 0.5) / 2],
                           ['uncapped', () => 2 + 7 * rnd()], ['60 Hz, 1 in 10 dropped', (l, i) => (i % 10 === 9 ? 33.3 : 16.7)]]) {
    r = drive(mk('soft'), 20000, f);
    ok(r.st.tried === 0 && r.st.level === 0 && r.st.counted === 20000, name + ': never a trial in 20000 frames: ' + S(r));
  }
  // (8) Crisp goes 0 -> 2 and never 1 (its probes go 2 -> 0); with no look there is no ladder
  r = drive(mk('crisp'), 20000, FLAT);
  ok(r.st.level === 2 && r.seen === '0,2' && r.st.tried === 1 && r.st.kept === 1 && r.ch[0].join() === '90,0,2' && r.ch.slice(1).every((c) => c[1] + c[2] === 2),
     'Crisp, flat bloom cost: 0 -> 2, never level 1, its probes go 2 -> 0 -> 2: ' + S(r));
  r = drive(mk(null), 5000, flat(50));
  ok(r.st.level === 0 && r.st.tried === 0 && r.ch.length === 0 && r.st.state === 'off', 'no look (screen off): no ladder: ' + S(r));
  // (9) resets: sync() starts over when the look, the scale, the canvas size or the GL context changes, not otherwise (a cart
  // switch changes none of them); frames not presented and stalls are neutral
  {
    const key = { look: 'soft', levels: [0, 1, 2], s: 3, w: 480, h: 432, gen: 0 };
    const learn = (L) => drive(L, 200, flat(33.3)).st;
    const L = mk('soft');
    const first = typeof L.sync === 'function' && L.sync(key);
    const a = learn(L);
    const same = L.sync(Object.assign({}, key)), kept = L.status();
    const res = {};
    for (const [name, k] of [['look', { look: 'glow' }], ['scale', { s: 4, w: 640, h: 576 }], ['size', { w: 320, h: 288 }], ['context', { gen: 1 }]]) {
      L.sync(key); learn(L);
      const before = L.status();
      const did = L.sync(Object.assign({}, key, k));
      res[name] = did && before.F > 0 && L.status().F === 0 && L.status().tried === 0 && L.status().level === 0 && L.status().wait === 0 && L.status().backoff === 600 && L.status().counted === 0;
    }
    ok(first === true && near(a.F, 33.3) && a.tried === 1 && same === false && near(kept.F, 33.3) && kept.tried === 1,
       'sync() with an unchanged look, scale, size and context (a relayout, a cart switch) keeps what the ladder learned');
    ok(res.look && res.scale && res.size && res.context, 'sync() resets on a preset change, a scale change, a canvas size change and a context loss or restore: ' + JSON.stringify(res));
    const L2 = mk('soft'); L2.sync(key); drive(L2, 200, flat(33.3)); L2.reset();
    ok(JSON.stringify(L2.status()) === JSON.stringify(mk('soft').status()), 'reset() is the initial state');
    // the same trace with a frame not presented, a stall over 250 ms and a zero interval after every 7th frame
    const A = mk('soft'), B = mk('soft');
    const ra = drive(A, 4000, FLAT);
    const chB = [];
    for (let i = 0; i < 4000; i++) {
      const was = B.level;
      B.frame(FLAT(was), true);
      if (B.level !== was) chB.push([B.status().counted, was, B.level]);
      if (i % 7 === 6) { B.frame(16.7, false); B.frame(400, true); B.frame(0, true); B.frame(NaN, true); }
    }
    ok(JSON.stringify(ra.st) === JSON.stringify(B.status()) && JSON.stringify(ra.ch) === JSON.stringify(chB),
       'frames not presented, stalls over 250 ms and empty intervals neither count nor break a window');
  }
  // (10) the back-off: a failed trial waits 600 counted frames, doubling (the cap is 9600; a run of GIVEUP = 3 failures ends
  // at 2400 and the next wait is 4800, see (25); the cap is tested in (27)); a trial needs the wait over
  {
    const L = mk('soft'), waits = [], gaps = [];
    let cad = 21, lastRev = 0;
    for (let k = 0; k < 3; k++) {                                   // a page that gets slower: each cadence over 1.25 x the last
      for (let i = 0; i < 20000; i++) {
        const before = L.status();
        L.frame(cad, true);
        const st = L.status();
        if (st.tried > before.tried && lastRev) gaps.push(st.counted - lastRev);
        if (st.reverted > before.reverted) { waits.push(st.wait); lastRev = st.counted; break; }
      }
      cad = Math.ceil(cad * 1.25 + 1);
    }
    ok(waits.join() === '600,1200,2400' && gaps.join() === waits.slice(0, -1).join() && L.status().backoff === 4800,
       'failed trials wait ' + waits.join(',') + ' counted frames (doubling), and the next trial starts exactly when the wait is over: ' + gaps.join(','));
    // the step-up probe of a flat bloom cost: 1800 counted frames after the kept trial, then doubling after each failure up to 14400
    const P = mk('soft'), starts = [], pw = [];
    for (let i = 0; i < 90000; i++) {
      const was = P.level;
      P.frame(FLAT(was), true);
      const st = P.status();
      if (was === 2 && st.level === 1 && st.state === 'probe') starts.push(st.counted);
      if (was === 1 && st.level === 2 && st.state === 'watch' && st.probes > 0) pw.push(st.probeWait);
    }
    const pg = starts.map((v, k) => v - (k ? starts[k - 1] + 30 : 150)).slice(0, 7);
    ok(pg.join() === '1800,3600,7200,14400,14400,14400,14400' && pw.slice(0, 6).join() === '3600,7200,14400,14400,14400,14400' && P.status().level === 2,
       'failed probes: 1800 frames after the kept trial, then 3600, 7200 and 14400 (the cap) frames after each failure: ' + pg.join(','));
    // the GPU fast again: a kept step up restarts the clock (at the current wait, 3600 here), and level 0 stops the probes
    const q = drive(mk('soft'), 40000, (l, i) => (i < 3000 ? FLAT(l) : 16.7));
    ok(q.st.level === 0 && q.st.raised === 2 && q.st.probes === 3 && q.st.probe === 0 && JSON.stringify(q.ch.slice(-2)) === '[[5580,2,1],[9210,1,0]]',
       'the GPU fast again: the probes step 2 -> 1 (kept) and 3600 frames later 1 -> 0, then stop: ' + S(q));
  }
  // ---- v3: the trimmed mean, the warm-up, the false floor that is forgotten (the cases below differ from the v2 rule)
  // (11) the real cold-load traces: every page load has an interval of 133 to 183 ms in its first frames (the module's
  // first draws). The recorded intervals go through the state machine as they were: no trial, level 0 (the v2 rule
  // started one at frame 30 and ran at level 1 for 30 s).
  {
    const T = JSON.parse(rd('console/tests/display_ladder_traces.json').toString('utf8'));
    for (const name of ['quiet_run', 'loaded_run']) {
      const res = T[name].map((tr) => { const L = mk('soft'); for (const d of tr) L.frame(d, true); return L.status(); });
      ok(T[name].length >= 3 && res.every((st) => st.tried === 0 && st.level === 0 && st.counted === 620 && st.state === 'watch'),
         'replay of the recorded cold loads (' + name + ', ' + T[name].length + ' traces x 620 intervals, max ' + T[name].map((tr) => Math.max(...tr)).join('/') + ' ms): no trial: ' + res.map((st) => st.tried).join());
    }
  }
  // (12) hitches at 60 Hz: one of 117, 183 or 250 ms at frame 0, 100 or 5000, and three in one window: no trial
  {
    const res = [];
    for (const h of [117, 183, 250]) for (const at of [0, 100, 5000]) {
      const r2 = drive(mk('soft'), 6000, (l, i) => (i === at ? h : 16.7));
      res.push(r2.st.tried === 0 && r2.st.level === 0);
    }
    ok(res.length === 9 && res.every(Boolean), 'one hitch (117, 183 or 250 ms) at frame 0, 100 or 5000 at 60 Hz: never a trial: ' + res.join());
    for (const h of [183, 250]) {
      const r2 = drive(mk('soft'), 6000, (l, i) => (i === 100 || i === 110 || i === 120 ? h : 16.7));
      ok(r2.st.tried === 0 && r2.st.level === 0, 'three hitches of ' + h + ' ms inside one window: never a trial');
    }
    // the limit of the rule: a fourth hitch in the same window is not trimmed
    const r4 = drive(mk('soft'), 6000, (l, i) => ([100, 110, 120, 125].includes(i) ? 250 : 16.7));
    ok(r4.st.tried >= 1, 'four hitches of 250 ms inside one window do start a trial (TRIM = 3 is the limit): ' + S(r4));
  }
  // (13) a false floor is forgotten, slowly: a page slowdown through a trial (it fails, F = 50) and then a real GPU slowdown.
  // F decays after DECAY_N (10) watch blocks of 30 intervals all below F / 1.25, to the MEDIAN of those blocks, so the fast
  // stretch must be about 300 frames or more (the v3.1 rule followed down at the first fast window)
  {
    const slow = (n, d, q) => (l, i) => (i < n ? d : i < n + q ? 16.7 : [33, 33, 16.7][l]);
    let r2 = drive(mk('soft'), 6000, slow(160, 50, 700));
    ok(r2.st.level === 2 && r2.st.state === 'watch' && r2.st.tried === 2 && r2.st.reverted === 1 && r2.st.kept === 1 && r2.st.F < 17,
       '60 Hz, 160 frames at 50 ms (a trial that fails: F = 50), 700 at 16.7, then a GPU slowdown (33, 33, 16.7): F decays to the fast rate and level 2 is reached: ' + S(r2));
    ok(r2.ch[0][1] === 0 && r2.ch[0][2] === 2 && r2.ch[1][2] === 0 && r2.ch.length >= 4, 'the first trial (the page slowdown) is reverted: ' + JSON.stringify(r2.ch.slice(0, 3)));
    // the literal trace: 60 Hz for 200 frames, 100 at 50 ms, 600 at 16.7, then the GPU slowdown
    r2 = drive(mk('soft'), 6000, (l, i) => (i < 200 ? 16.7 : i < 300 ? 50 : i < 900 ? 16.7 : [33, 33, 16.7][l]));
    ok(r2.st.level === 2 && r2.st.state === 'watch' && r2.st.tried === 2 && r2.st.reverted === 1 && r2.st.kept === 1 && r2.st.F < 17,
       '60 Hz, 100 frames at 50 ms through a failed trial, 600 at 16.7, then a GPU slowdown: F decayed (to the median block, 16.7, not to the one block that held a few slow intervals), level 2: ' + S(r2));
    // (13c) the same false floor, 300 fast frames, then a pipelined GPU (alternating 16.7 / 33.3, bloom off fast): caught. The
    // block that straddles the end of the slowdown (a few 33.3 among 16.7, mean 22.2) is below F / 1.25 = 26.6, so it is one of
    // the ten blocks; the max of them (22.2, T = 27.8) would never trial the 25 ms cadence, the median (16.7) does
    r2 = drive(mk('soft'), 6000, (l, i) => (i < 160 ? 33.3 : i < 460 ? 16.7 : l === 0 ? (i % 2 ? 33.3 : 16.7) : 16.7));
    ok(r2.st.tried === 2 && r2.st.reverted === 1 && r2.st.kept === 1 && r2.st.level > 0 && r2.st.F < 17,
       'after a 33 ms page slowdown through a trial (F = 33.3), 300 fast frames, alternating 16.7 / 33.3 with bloom off fast is caught: ' + S(r2));
    // F decays only after DECAY_N blocks of 30 counted watch intervals, all below F / 1.25, to their median
    const L = mk('soft'); drive(L, 150, flat(33.3));                  // the trial fails at counted 150 (F = 33.3); watch from there
    const F1 = L.status().F;
    drive(L, 299, flat(16.7), 150);                                   // 299 fast watch intervals: nine blocks and 29
    const F2 = L.status().F;
    drive(L, 1, flat(16.7), 449);                                     // the 300th: the tenth block
    ok(near(F1, 33.3) && near(F2, 33.3) && near(L.status().F, 16.7) && L.status().counted === 450,
       'F = 33.3 after a 30 Hz trial: still 33.3 after 299 fast watch intervals, 16.7 at the 300th (the tenth block): ' + F1 + ' ' + F2 + ' -> ' + L.status().F);
    // a block at or above F / 1.25 (26.6) breaks the run: a block of 28, then nine fast ones is not enough, ten is
    const L3 = mk('soft'); drive(L3, 150, flat(33.3)); drive(L3, 30, flat(28), 150); drive(L3, 270, flat(16.7), 180);
    const Fm = L3.status().F;
    drive(L3, 30, flat(16.7), 450);
    ok(near(Fm, 33.3) && L3.status().counted === 480 && near(L3.status().F, 16.7),
       'a block of 28 ms (above F / 1.25) breaks the run: F = 33.3 after it and nine fast blocks, 16.7 after the tenth: ' + Fm + ' -> ' + L3.status().F);
    // F becomes the MEDIAN of the ten blocks, not the largest: one of them at 22 ms (below 26.6) leaves F = 16.7 (the largest gives 22)
    const L5 = mk('soft'); drive(L5, 150, flat(33.3)); drive(L5, 60, flat(16.7), 150); drive(L5, 30, flat(22), 210); drive(L5, 210, flat(16.7), 240);
    ok(near(L5.status().F, 16.7) && L5.status().counted === 450, 'one block at 22 ms among ten: F = 16.7, the median: ' + L5.status().F);
    // four blocks at 22 among ten (the median is the mean of the 5th and 6th smallest): 16.7; six at 22: 22
    const dec = (nSlow) => {
      const D = mk('soft'); drive(D, 150, flat(33.3));
      for (let b = 0; b < 10; b++) drive(D, 30, flat(b < nSlow ? 22 : 16.7), 150 + 30 * b);
      return D.status().F;
    };
    ok(near(dec(4), 16.7) && near(dec(6), 22), 'ten blocks, four at 22 and six at 16.7: F = 16.7; six at 22 and four at 16.7: F = 22 (the median): ' + dec(4) + ' ' + dec(6));
    // jank near F never decays it: a cadence of 28 ms (F = 33.3) for 3000 frames keeps F (the v3.1 rule followed down to 28 and trialled)
    const L4 = mk('soft'); drive(L4, 200, flat(33.3)); drive(L4, 3000, flat(28), 200);
    ok(near(L4.status().F, 33.3) && L4.status().tried === 1, 'a cadence of 28 ms after F = 33.3: F stays 33.3, no second trial in 3000 frames: ' + L4.status().F + ' tried ' + L4.status().tried);
  }
  // (14) a rate that drops mid-session (60 -> 30 Hz): exactly one trial, F about 33.3
  {
    const r2 = drive(mk('soft'), 6000, (l, i) => (i < 1000 ? 16.7 : 33.3));
    ok(r2.st.tried === 1 && r2.st.reverted === 1 && near(r2.st.F, 33.3) && r2.st.level === 0 && r2.ch.length === 2 && r2.ch[0][0] > 1000 && r2.ch[0][0] <= 1030,
       '60 -> 30 Hz at frame 1000: one trial within 30 frames, F = 33.3 at once (v2 learned about 20 and trialled a second time): ' + S(r2));
  }
  // (15) a pipelined GPU about 22 ms (a third of the intervals 33.3, the rest 16.7; bloom off is fast): a trial
  {
    const r2 = drive(mk('soft'), 3000, (l, i) => (l === 0 ? (i % 3 === 0 ? 33.3 : 16.7) : 16.7));
    ok(r2.st.tried >= 1 && r2.st.level > 0 && r2.ch[0][0] === 90, 'a third of the intervals 33.3 ms (mean 22): the trial starts 30 frames after the warm-up and drops the look: ' + S(r2));
  }
  // (16) warm-up: 60 slow intervals right after a reset start nothing, and no window or clock sees them
  {
    const key = { look: 'soft', levels: [0, 1, 2], s: 3, w: 480, h: 432, gen: 0 };
    const L = mk('soft'); L.sync(key);
    drive(L, 60, flat(33.3));
    const w = L.status();
    ok(w.tried === 0 && w.state === 'watch' && w.n === 0 && w.warm === 0 && w.counted === 60 && w.wait === 0 && w.probe === 0 && w.F === 0,
       '60 slow intervals right after a reset: no trial, no window filled: ' + JSON.stringify({ tried: w.tried, n: w.n, warm: w.warm, counted: w.counted }));
    drive(L, 29, flat(33.3), 60);
    ok(L.status().tried === 0, '29 more: still no trial (the window is not full)');
    drive(L, 1, flat(33.3), 89);
    ok(L.status().tried === 1 && L.status().state === 'trial', 'the 30th interval after the warm-up starts the trial');
    // a reset by sync() warms up again
    L.sync(Object.assign({}, key, { gen: 1 }));
    drive(L, 60, flat(33.3));
    ok(L.status().tried === 0 && L.status().counted === 60 && L.status().warm === 0, 'a new reset (context change) warms up again');
  }


  // ---- v3.1: the trim drops only true hitches (each over HITCH_X x the window's median), so double vsyncs count
  // (17) the regular 1-in-4 double vsync at 60 Hz (mean 20.8 ms; bloom off is fast): a trial, kept, level 2 (a plain top-3
  // trim drops three of the 7-8 doubles in a window and never starts one)
  {
    const r2 = drive(mk('soft'), 3000, (l, i) => (l < 2 ? (i % 4 === 3 ? 33.34 : 16.67) : 16.67));
    ok(r2.st.tried === 1 && r2.st.kept === 1 && r2.st.level === 2 && r2.ch[0][0] === 90 && r2.ch[0][2] === 2,
       'a regular 1-in-4 double vsync (mean 20.8): the trial starts 30 frames after the warm-up, is kept, level 2: ' + S(r2));
  }
  // (18) a steady pipelined GPU just over the 60 Hz budget, closed loop: GPU frames back to back (cost ~ N(mean, sd) at levels 0
  // and 1, 8 ms at level 2), each shown at the first vsync after it is done, one per vsync; fixed seeds, 36000 frames
  const VS = 1000 / 60;
  const gauss = (rn) => { let u = 0; for (let i = 0; i < 6; i++) u += rn(); return (u - 3) / Math.sqrt(0.5); };
  const pipe = (L, N, mean, sd, seed0) => {
    let sd1 = seed0, g = 0, lastVs = 0;
    const rn = () => { sd1 = (Math.imul(sd1, 1103515245) + 12345) >>> 0; return (sd1 >>> 8) / 16777216; };
    const changes = [];
    for (let i = 0; i < N; i++) {
      const l = L.level, c = l < 2 ? Math.max(1, mean + sd * gauss(rn)) : 8;
      g = Math.max(g, lastVs - VS) + c;
      let vs = Math.ceil(g / VS) * VS; if (vs <= lastVs) vs = lastVs + VS;
      const d = vs - lastVs; lastVs = vs;
      if (L.frame(d, true)) changes.push(i);
    }
    return { st: L.status(), changes };
  };
  for (const [mean, sd] of [[20.5, 0], [21, 0], [20.5, 0.5], [21, 0.5]]) {
    const res = [101, 202, 303].map((sd0) => pipe(mk('soft'), 36000, mean, sd, sd0));
    ok(res.every((q) => q.st.tried === 1 && q.st.kept === 1 && q.st.level === 2),
       'pipelined GPU ' + mean + ' ms (sd ' + sd + '), bloom off fast, closed loop over 36000 frames x 3 seeds: one trial, kept, ends at level 2: ' + res.map((q) => q.st.level + '/' + q.st.tried).join(' '));
  }
  // (19) a 19 ms bimodal GPU (16.7 / 33.3, probability of a double 0.14; the doubles go away at level 2): it changes level no
  // more often than the v2 rule did (17 times over 36000 frames at seed 777; v3's plain trim: 28, v3.1: 11); a 1.14x gain is
  // under the A/B/A margin (max(2.5 ms, 15%)), so it ends at level 0; at 20 ms (1.2x) the trial is kept and it ends at level 2
  for (const [mean, want] of [[19, 0], [20, 2]]) {
    let sd1 = 777;
    const rn = () => { sd1 = (Math.imul(sd1, 1103515245) + 12345) >>> 0; return (sd1 >>> 8) / 16777216; };
    const p = (mean - 16.67) / 16.67, L = mk('soft');
    let changes = 0;
    for (let i = 0; i < 36000; i++) if (L.frame(L.level < 2 ? (rn() < p ? 33.34 : 16.67) : 16.67, true)) changes++;
    ok(changes <= 17 && L.status().level === want, 'a ' + mean + ' ms bimodal GPU: ' + changes + ' level changes in 36000 frames (v2: 17, a plain top-3 trim: 28), level ' + want + ' at the end');
  }
  // (20) a hitch is still a hitch beside double vsyncs: 3 hitches of 183 ms in a window of 60 Hz with a 1-in-10 double: no trial
  {
    const r2 = drive(mk('soft'), 6000, (l, i) => ([100, 110, 120].includes(i) ? 183 : i % 10 === 9 ? 33.34 : 16.67));
    ok(r2.st.tried === 0 && r2.st.level === 0, 'three 183 ms hitches in a window with a 1-in-10 double vsync: never a trial: ' + S(r2));
  }


  // ---- v4: the trial is checked against a fresh window (A/B/A), F decays slowly, a step up to the top starts the wait
  // (21) the window that starts a trial is slow BECAUSE it was slow: 25 ms, then 17.5 ms at every level. The cheap level looks
  // fast (17.5 < 18) but so does the level it came from, so nothing is gained (the v3.1 rule kept it and ran reduced)
  {
    const r2 = drive(mk('soft'), 6000, (l, i) => (i < 90 ? 25 : 17.5));
    ok(r2.st.level === 0 && r2.st.tried === 1 && r2.st.kept === 0 && r2.st.reverted === 1 && near(r2.st.F, 17.5) &&
       JSON.stringify(r2.ch) === '[[90,0,2],[120,2,0]]', 'a slow window that was selected, 17.5 ms after it at every level: the trial (b = 17.5) is not kept against the check (c = 17.5): ' + S(r2));
  }
  // (22) the margin: kept when b <= c - max(2.5 ms, 15% of c). c = 20.1 ms at levels 0 and 1 (over the 20 ms start): the edge is 17.085
  {
    const res = [[16.9, true], [17.0, true], [17.2, false], [17.6, false]].map(([b, kept]) => {
      const r2 = drive(mk('soft'), 400, (l, i) => (l === 2 ? b : 20.1));
      return [b, (r2.st.kept === 1) === kept && r2.st.tried === 1];
    });
    ok(res.every((x) => x[1]), 'the margin max(2.5, 0.15 c): at c = 20.1 a cheap level of 16.9 or 17.0 is kept, 17.2 and 17.6 are not: ' + JSON.stringify(res));
    // c = 12 (a 120 Hz-ish GPU, 20 ms window selected): the absolute 2.5 ms margin rules: b = 9.4 kept, 9.6 not
    const res2 = [[9.4, true], [9.6, false]].map(([b, kept]) => {
      const L = mk('soft'); const r2 = drive(L, 400, (l, i) => (i < 90 ? 25 : l === 2 ? b : 12));
      return (r2.st.kept === 1) === kept;
    });
    ok(res2.every(Boolean), 'at c = 12 ms the 2.5 ms margin applies: b = 9.4 kept, 9.6 not: ' + res2.join());
  }
  // (23) slow decay of F (see (13)): a 33.3 ms floor stays through 100 fast intervals and is forgotten after the full 300
  {
    const L = mk('soft'); drive(L, 150, flat(33.3));
    ok(near(L.status().F, 33.3), 'F = 33.3 after a 30 Hz trial');
    drive(L, 100, flat(16.7), 150);
    ok(near(L.status().F, 33.3), 'F = 33.3 stays through 100 fast intervals (the v3.1 rule: 16.7 at once): ' + L.status().F);
    drive(L, 200, flat(16.7), 250);
    ok(near(L.status().F, 16.7) && L.status().counted === 450, 'F = 16.7 after the full 300 fast intervals: ' + L.status().F);
  }
  // (24) a step up that returns to level 0 starts the current back-off wait (600, not doubled): the GPU slow again right after
  // the last probe is kept is not trialled for 600 counted frames
  {
    const L = mk('soft'); let top = -1; const ch2 = [];
    for (let i = 0; i < 40000; i++) {
      const was = L.level, raised = L.status().raised;
      L.frame(top >= 0 || i < 3000 ? [33.3, 33.3, 16.7][was] : 16.7, true);
      const st = L.status();
      if (top < 0 && st.raised > raised && L.level === 0) { top = st.counted; ch2.push(['top', st.counted, st.wait, st.backoff]); }
      else if (top >= 0 && was !== L.level) { ch2.push([st.counted, was, L.level]); break; }
    }
    ok(ch2.length === 2 && ch2[0][2] === 600 && ch2[0][3] === 600 && ch2[1][0] === top + 600 && ch2[1][1] === 0 && ch2[1][2] === 2,
       'a probe kept at level 0 starts the wait (600, the back-off unchanged): the next trial starts 600 counted frames later (v3.1: 30): ' + JSON.stringify(ch2));
  }

  // ---- v4.1/v4.2: the decay goes to the median block (13, 13c), and the ladder rests after GIVEUP = 3 failed trials in a row
  // (25) a slow window is offered whenever a trial could start (watch, wait over, level 0) and every trial fails (17.5 ms at
  // every level). The fourth trial never starts: three failed trials, then the ladder rests until a reset or a forgive
  const offer = (L) => { const st = L.status(); return st.state === 'watch' && st.wait === 0 && st.level === 0 ? 25 : 17.5; };
  const run25 = (L, n) => { for (let i = 0; i < n; i++) L.frame(offer(L), true); return L.status(); };
  const key = { look: 'soft', levels: [0, 1, 2], s: 3, w: 480, h: 432, gen: 0 };
  const forgive = (L, why) => { if (typeof L.forgive === 'function') L.forgive(why); };   // a ladder without it fails the checks instead of throwing
  const failTo = (L, k) => { for (let i = 0; i < 60000 && L.status().reverted < k; i++) L.frame(offer(L), true); return L.status(); };
  {
    const L = mk('soft'); L.sync(key);
    let st = failTo(L, 2);                                            // two failed trials: still trying (this fails with GIVEUP 2)
    ok(st.failedRun === 2 && st.resting === false && st.tried === 2, 'two failed trials: not resting: ' + JSON.stringify({ tried: st.tried, failedRun: st.failedRun }));
    st = failTo(L, 3);
    ok(st.failedRun === 3 && st.resting === true && st.tried === 3, 'the third failed trial rests the ladder (GIVEUP 3): ' + JSON.stringify({ tried: st.tried, failedRun: st.failedRun, resting: st.resting }));
    st = run25(L, 46000);
    ok(st.tried === 3 && st.reverted === 3 && st.kept === 0 && st.failedRun === 3 && st.resting === true && st.level === 0,
       'three failed trials, then no fourth in 46000 counted frames of offered slow windows; status says resting: ' + JSON.stringify({ tried: st.tried, reverted: st.reverted, failedRun: st.failedRun, resting: st.resting, level: st.level }));
    // a reset (a preset, scale, size or context change) clears it: the next slow window starts a trial again
    L.sync(Object.assign({}, key, { gen: 1 }));
    ok(L.status().failedRun === 0 && L.status().resting === false, 'sync() with a new context clears the failed run: ' + L.status().failedRun);
    st = run25(L, 400);
    ok(st.tried === 1 && st.failedRun === 1 && st.resting === false, 'and a trial starts again after the reset: ' + JSON.stringify({ tried: st.tried, failedRun: st.failedRun }));
    const L2 = mk('soft'); run25(L2, 40000); L2.reset();
    ok(L2.status().failedRun === 0 && L2.status().resting === false, 'reset() clears the failed run');
  }
  // (26) a kept trial zeroes the count: two failed trials, then a real GPU slowdown (33.3, 33.3, 16.7) is trialled, kept,
  // and the count starts again from 0
  {
    const L = mk('soft');
    failTo(L, 2);
    ok(L.status().failedRun === 2, 'two failed trials: failedRun 2');
    for (let i = 0; i < 20000 && L.status().kept < 1; i++) L.frame([33.3, 33.3, 16.7][L.level], true);
    const st = L.status();
    ok(st.kept === 1 && st.failedRun === 0 && st.resting === false && st.level > 0, 'a real GPU slowdown after two failures is kept, the count is 0 again: ' + JSON.stringify({ kept: st.kept, failedRun: st.failedRun, level: st.level }));
  }
  // (27) the WAIT_MAX clamp: a kept trial (or a forgive) zeroes the failed run but not the back-off, so failures after it
  // double the back-off past 9600 unless it is clamped. Two failures (waits 600 and 1200, back-off 2400), a kept trial at level 1
  // (the GPU's level-1 cost is enough), then a page that is slow at every level: the next three failures (GIVEUP) back off 4800, 9600 and 9600 (19200 unclamped)
  {
    const L = mk('soft'), waits = [];
    failTo(L, 2);
    for (let i = 0; i < 20000 && L.status().refined < 1; i++) L.frame([33.3, 16.7, 16.7][L.level], true);
    ok(L.status().kept === 1 && L.level === 1 && L.status().failedRun === 0 && L.status().backoff === 2400, 'a kept trial at level 1 after two failures: ' + JSON.stringify(L.status()));
    // now slow at every level and 1.25 x slower after each failure, so the watch threshold keeps being passed
    let cad = 40, prev = L.status().reverted;
    for (let i = 0; i < 200000 && waits.length < 3; i++) {
      L.frame(cad, true);
      const st = L.status();
      if (st.reverted > prev) { prev = st.reverted; waits.push(st.wait + ':' + st.backoff); cad = Math.ceil(cad * 1.25 + 1); }
    }
    const bo = waits.map((w) => +w.split(':')[1]);
    ok(waits.length === 3 && bo.every((b) => b <= 9600) && bo[bo.length - 1] === 9600, 'failures after a kept trial: the back-off clamps at 9600 (wait:backoff ' + waits.join(' ') + ')');
  }
  {
    const L = mk('soft'), bo = [];
    for (let r = 0; r < 2; r++) {                                     // 3 failures, a forgive, 3 failures: backoff 600..4800, then 9600, then 9600 (not 19200)
      for (let k = 0; k < 3; k++) { const n = L.status().reverted + 1; failTo(L, n); bo.push(L.status().backoff); }
      forgive(L, 'cart');
    }
    ok(bo.join() === '1200,2400,4800,9600,9600,9600', 'with a forgive between, the back-off doubles to 9600 and stays there: ' + bo.join());
  }
  // (28) forgive(reason): the page's two clears (a cart load, the tab visible again) zero failedRun and nothing else
  {
    const L = mk('soft'); L.sync(key);
    ok(typeof L.forgive === 'function', 'the ladder has forgive()');
    failTo(L, 3);
    const before = L.status();
    ok(before.resting === true && before.wait > 0 && before.F > 0, 'resting after three failures, with a wait running and a floor: ' + JSON.stringify({ wait: before.wait, F: before.F }));
    forgive(L, 'cart');
    const after = L.status();
    const same = (a, b) => Object.keys(a).filter((k) => k !== 'failedRun' && k !== 'resting' && k !== 'forgave').every((k) => JSON.stringify(a[k]) === JSON.stringify(b[k]));
    ok(after.failedRun === 0 && after.resting === false && after.forgave === 'cart' && same(before, after) && after.level === 0 && after.state === 'watch',
       'forgive(cart) zeroes failedRun and changes nothing else (not F, the wait, the back-off, the level, the counters): ' + JSON.stringify({ F: after.F, wait: after.wait, backoff: after.backoff }));
    // the wait still runs: the next trial starts exactly when it is over, then the ladder tries again
    const w = before.wait, c0 = after.counted;
    let startAt = 0;
    for (let i = 0; i < 20000 && !startAt; i++) { L.frame(offer(L), true); if (L.status().tried === 4) startAt = L.status().counted - c0; }
    ok(startAt >= w && startAt <= w + 40, 'the trial after a forgive starts when the back-off wait is over (wait ' + w + ', started after ' + startAt + ' counted frames)');
    // forgive when not resting changes nothing but the reason; after a new cycle it rests again after three
    const L2 = mk('soft'); forgive(L2, 'visible');
    ok(L2.status().failedRun === 0 && L2.status().forgave === 'visible', 'status reports the last forgive reason');
    failTo(L, 6);
    ok(L.status().failedRun === 3 && L.status().resting === true, 'after the forgive, three more failures rest it again: ' + L.status().failedRun);
    // a reset does not make the reason forgotten, it is the last one
    L.sync(Object.assign({}, key, { gen: 2 }));
    ok(L.status().forgave === 'cart', 'the last forgive reason survives a reset');
  }
  // forgive at a reduced level keeps the level (and everything else), and it zeroes a failed run that has not yet
  // reached the give-up (a forgive is not only for a resting ladder)
  {
    const L = mk('soft');
    drive(L, 3000, (l, i) => (l === 0 ? (i % 3 === 0 ? 33.3 : 16.7) : 16.7));
    const before = L.status();
    forgive(L, 'cart');
    const after = L.status();
    const same = Object.keys(before).filter((k) => k !== 'forgave').every((k) => JSON.stringify(before[k]) === JSON.stringify(after[k]));
    ok(before.level > 0 && same && after.forgave === 'cart', 'forgive at level ' + before.level + ' keeps the level and the rest of the state: ' + JSON.stringify({ level: after.level, state: after.state }));
    const L2 = mk('soft'); L2.sync(key);
    failTo(L2, 1);
    const b2 = L2.status();
    forgive(L2, 'visible');
    ok(b2.failedRun === 1 && b2.resting === false && L2.status().failedRun === 0, 'forgive after one failure (not resting) zeroes the run: ' + b2.failedRun + ' -> ' + L2.status().failedRun);
  }
  // the app's cart-load hook: coldLoadCartNow (cold load and a switch of carts, once the game's text is there) forgives, nothing else in app.js does, so a hot
  // swap of edited source does not
  {
    const app = rd('web/console/app.js').toString('utf8');
    const calls = app.match(/\.forgive\(/g) || [];
    const a = app.indexOf('function coldLoadCartNow('), b = app.indexOf('\n  }\n', a);
    ok(calls.length === 1 && a > 0 && app.slice(a, b).indexOf("renderer.forgive('cart')") > 0, 'app.js forgives in exactly one place, coldLoadCartNow (not in the hot swap path): ' + calls.length);
    ok(app.indexOf('function coldLoadCartNow(') > 0 && /coldLoadCart\(id\);\s*\n/.test(app) && /function openCart\(id\) \{[\s\S]{0,260}?pickCart\(id\);/.test(app) && /openGame: function \(id\)[^\n]*openCart\(id\)/.test(app) && /coldLoadCart\(id\);\s*\n\s*showKeptStuck\(id\)/.test(app) && /coldLoadCart\(prefs\.cart\)/.test(app),
       'coldLoadCart is the cart switch, a game of the Open panel and the boot load');
  }
  // the page becoming visible again after being hidden forgives; a visible event without a hide before it does not
  if (typeof R.watchVisibility !== 'function') ok(false, 'EP.Render.watchVisibility exists');
  else {
    const handlers = [], doc = { visibilityState: 'visible', addEventListener: (t, f) => { if (t === 'visibilitychange') handlers.push(f); } };
    const got = [];
    R.watchVisibility(doc, (why) => got.push(why));
    const fire = (v) => { doc.visibilityState = v; handlers.forEach((f) => f()); };
    fire('visible');
    ok(got.length === 0, 'visible without a hide before: no forgive');
    fire('hidden'); ok(got.length === 0, 'hidden: no forgive');
    fire('visible'); ok(got.join() === 'visible', 'visible after hidden: forgive(visible)');
    fire('visible'); ok(got.length === 1, 'a second visible event does not forgive again');
    const L = mk('soft'); failTo(L, 3);
    R.watchVisibility(doc, (why) => forgive(L, why));
    fire('hidden'); fire('visible');
    ok(L.status().failedRun === 0 && L.status().forgave === 'visible', 'the visibility return clears the failed run of a real ladder');
  }
}

// ---- cart palettes (plan_CART_PALETTES 3.2, 3.3): glow bytes, the old table, Calm, one draw per change ----------------------------------
{
  const old = require('./fixtures/display_lut_before_palettes.js');
  // (1) the console glow gives today's table byte for byte: 3 looks x 101 floors = 303 tables, and passing no glow is the same
  let same = 0, n = 0;
  for (const name of pj.order) for (let floor = 0; floor <= 100; floor++) {
    n++;
    const a = old(pal, pj.presets[name], floor), b = R.buildLut(pal, pj.presets[name], floor), c = R.buildLut(pal, pj.presets[name], floor, undefined, R.DEFAULT_GLOW);
    if (Buffer.compare(Buffer.from(a), Buffer.from(b)) === 0 && Buffer.compare(Buffer.from(a), Buffer.from(c)) === 0) same++;
  }
  ok(n === 303 && same === 303, 'the console glow builds the old table for all 303 looks x floors (' + same + ' of ' + n + ')');
  // control: one glow value off (slot 12: 64 -> 65) is a different table, for every look
  let differs = 0;
  for (const name of pj.order) {
    const g = new Uint8Array(R.DEFAULT_GLOW); g[12] = 65;
    if (Buffer.compare(Buffer.from(old(pal, pj.presets[name], 0)), Buffer.from(R.buildLut(pal, pj.presets[name], 0, undefined, g))) !== 0) differs++;
  }
  ok(differs === 3, 'control: one glow value off by one changes the table (' + differs + ' of 3 looks)');
  // (2) the vectors made by ref.py: marks on other slots, warmth between 0 and 255, glow between two marks, a clamp
  const GL = V.glowLuts || {};
  const keys = Object.keys(GL);
  ok(keys.length >= 40, 'glow vectors present (' + keys.length + ')');
  for (const k of keys) {
    const g = GL[k], p = new Uint8Array(64);
    if (g.pal) g.pal.forEach((c, i) => c.forEach((v, j) => { p[i * 4 + j] = v; })); else p.set(pal);
    const lut = R.buildLut(p, pj.presets[g.look], g.floor, undefined, new Uint8Array(g.glow));
    let rows = true;
    for (const r of V.rows) if (hex(lut, r * 64, 64) !== g.rows[String(r)]) rows = false;
    ok(fnv1a(lut) === g.fnv && rows, 'glow vector ' + k);
  }
  // (3) a mark's weight is the look's weight of that mark; a slot with glow 0 does not bloom (accept 255); warmth 0 has no tint
  {
    const P = pj.presets.glow, g = new Uint8Array(32); g[3] = 48; g[16 + 3] = 0;
    const lut = R.buildLut(pal, P, 0, undefined, g), e = ((128 + 100) * 16 + 3) * 4, shown = lut[(100 * 16 + 3) * 4];
    const want = Math.floor(256 * Math.sqrt(P.w[11]) + 0.5);
    ok(lut[e] === Math.min(255, (shown * want + 128) >> 8), 'mark *3 on slot 3 with warmth 0: the weight of the look\'s mark 3, no halo filter');
    ok(lut[(100 * 16 + 3) * 4 + 3] !== 255 && lut[(100 * 16 + 4) * 4 + 3] === 255, 'a marked slot self-cuts, an unmarked one does not');
  }

  // (4) the renderer: Calm slews the palette, a change draws once and builds one table, a cold start snaps
  const calls = [];
  let builds = 0;
  const realBuild = window.EPD.buildLut;
  window.EPD.buildLut = function () { builds++; return realBuild.apply(this, arguments); };
  window.EPD.create = function () {
    return { gl: { isContextLost: () => false },
      setPalette: (p, g) => calls.push(['pal']), setLook: (P, floor, lut) => calls.push(['look', !!lut]),
      draw: (st) => calls.push(['draw', st.gain]), status: () => ({}) };
  };
  const fakeEl = () => ({ parentNode: { insertBefore() {} }, addEventListener() {}, style: { setProperty() {} }, classList: { toggle() {} },
    getAttribute: () => null, setAttribute() {}, className: '', width: 160, height: 144 });
  const fb = new Uint8Array(160 * 144).fill(1);
  const dark = new Uint8Array(64), white = new Uint8Array(64);
  for (let i = 0; i < 16; i++) { dark.set([10, 10, 20, 255], i * 4); white.set([250, 250, 240, 255], i * 4); }
  const count = (k) => calls.filter((c) => c[0] === k).length;
  {  // Calm on: a dark-to-white flash
    const r = R.create(fakeEl(), fakeEl());
    r.setPalette(dark); r.setCalm(true); r.draw(fb, { level: 100, plane: null });
    calls.length = 0; builds = 0;
    r.syncPalette(white, R.DEFAULT_GLOW, false);
    ok(count('draw') === 0, 'syncPalette does not draw');
    let maxStep = 0, frames = 0, prev = Array.from(r.pal), gains = [];
    while (frames < 400 && r.draw(fb, { level: 100, plane: null })) {
      frames++;
      const cur = Array.from(r.pal);
      for (let i = 0; i < 64; i++) if ((i & 3) !== 3) maxStep = Math.max(maxStep, Math.abs(cur[i] - prev[i]));
      prev = cur;
    }
    ok(maxStep === 16 && frames >= 15, 'Calm: a dark-to-white palette change moves each channel at most 16 per frame (max ' + maxStep + ', ' + frames + ' frames)');
    ok(Array.from(r.pal).join() === Array.from(white).join(), 'Calm: the palette arrives at the cart\'s colours');
    ok(count('draw') === frames && builds === 15, 'one draw per presented frame (the limiter keeps drawing after the colours arrive) and one table build per step of the slew: 15 steps of 16 (' + count('draw') + ' draws, ' + builds + ' builds, ' + frames + ' frames)');
    ok(calls.filter((c) => c[0] === 'look').every((c) => c[1]), 'the pipeline is handed the table the renderer built');
    ok(frames < 400 && r.draw(fb, { level: 100, plane: null }) === false, 'once the colours and the limiter settle nothing draws (' + frames + ' frames)');
  }
  {  // Calm off: the colours are adopted at once, one draw
    const r = R.create(fakeEl(), fakeEl());
    r.setPalette(dark); r.draw(fb, { level: 100, plane: null });
    calls.length = 0; builds = 0;
    r.syncPalette(white, R.DEFAULT_GLOW, false);
    ok(r.draw(fb, { level: 100, plane: null }) === true && count('draw') === 1 && builds === 1 && Array.from(r.pal).join() === Array.from(white).join(),
      'Calm off: a palette change shows at once with one draw and one table build');
  }
  {  // the double draw: 60 frames with 60 different palettes make 60 draws and 60 table builds, as they would without the palette
    const r = R.create(fakeEl(), fakeEl());
    r.setPalette(dark); r.draw(fb, { level: 100, plane: null });
    calls.length = 0; builds = 0;
    for (let f = 0; f < 60; f++) {
      const p = new Uint8Array(dark); p[4] = 11 + f;
      r.syncPalette(p, R.DEFAULT_GLOW, false);
      r.draw(fb, { level: 100, plane: null });
    }
    ok(count('draw') === 60 && builds === 60, '60 frames with 60 palettes: 60 draws and 60 table builds (' + count('draw') + ', ' + builds + ')');
  }
  {  // a glow change alone is a change; the same bytes again are not
    const r = R.create(fakeEl(), fakeEl());
    r.setPalette(dark); r.draw(fb, { level: 100, plane: null });
    const g = new Uint8Array(R.DEFAULT_GLOW); g[2] = 48;
    ok(r.syncPalette(dark, g, false) === true && r.draw(fb, { level: 100, plane: null }) === true, 'a glow change alone draws');
    ok(r.syncPalette(dark, g, false) === false && r.draw(fb, { level: 100, plane: null }) === false, 'the same colours and glow again draw nothing');
  }
  {  // a cold start snaps even with Calm on
    const r = R.create(fakeEl(), fakeEl());
    r.setPalette(dark); r.setCalm(true); r.draw(fb, { level: 100, plane: null });
    r.syncPalette(white, R.DEFAULT_GLOW, true);
    ok(Array.from(r.pal).join() === Array.from(white).join(), 'a cold start (launch, Reset, reboot) snaps to the new colours with Calm on');
    // control: the same call without snap does not
    const r2 = R.create(fakeEl(), fakeEl());
    r2.setPalette(dark); r2.setCalm(true); r2.draw(fb, { level: 100, plane: null });
    r2.syncPalette(white, R.DEFAULT_GLOW, false);
    ok(Array.from(r2.pal).join() === Array.from(dark).join(), 'control: without snap Calm keeps the old colours until a frame is drawn');
    // turning Calm off finishes a slew at once
    r2.setCalm(false);
    ok(Array.from(r2.pal).join() === Array.from(white).join(), 'turning Calm off ends a slew');
  }
  {  // Calm's flash limiter still holds while the colours move: the mean light rises by at most 0.015 per frame
    const r = R.create(fakeEl(), fakeEl());
    r.setPalette(dark); r.setCalm(true); r.draw(fb, { level: 100, plane: null });
    r.syncPalette(white, R.DEFAULT_GLOW, false);
    const ys = [];
    const lumOf = () => { const l = r.pal; const o = 1 * 4; const f = (v) => (v / 255) * (v / 255); return 0.2126 * f(l[o]) + 0.7152 * f(l[o + 1]) + 0.0722 * f(l[o + 2]); };
    let prevY = lumOf(), worst = 0, frames = 0;
    while (frames < 80 && r.draw(fb, { level: 100, plane: null })) { frames++; const y = lumOf() * r.gain; worst = Math.max(worst, y - prevY); prevY = y; }
    ok(worst <= 0.015 + 1e-9, 'Calm: the shown light rises at most 0.015 per frame through a palette flash (worst ' + worst.toFixed(4) + ')');
  }
  {  // the Canvas2D fallback (no WebGL): a palette change reaches the pixels, with and without the light plane, with Calm off and on
    const realCreate = window.EPD.create;
    window.EPD.create = function () { return null; };
    let shot = null;
    const canvas = () => Object.assign(fakeEl(), { getContext: () => ({
      createImageData: (w, h) => ({ data: new Uint8ClampedArray(w * h * 4) }),
      putImageData: (im) => { shot = new Uint32Array(im.data.buffer.slice(0)); } }) });
    global.document = { createElement: () => canvas() };       // render.js feature-tests `typeof document`: removed again below
    const px = (c) => (255 << 24 | c[2] << 16 | c[1] << 8 | c[0]) >>> 0;
    for (const withPlane of [false, true]) for (const calmOn of [false, true]) {
      const r = R.create(canvas(), fakeEl());
      const pl = new Uint8Array(160 * 144).fill(100);
      const disp = () => ({ level: 100, plane: withPlane ? pl : null });
      ok(r.isGL === false, '2D fallback is live');
      r.setPalette(dark); if (calmOn) r.setCalm(true);
      r.draw(fb, disp());
      ok(shot && shot[0] === px([10, 10, 20]), '2D ' + (withPlane ? 'plane ' : '') + (calmOn ? 'calm ' : '') + 'start colours reach the pixels');
      r.syncPalette(white, R.DEFAULT_GLOW, false);
      let n = 0;
      while (n < 400 && r.draw(fb, disp())) n++;                 // until the colours and the flash limiter settle
      ok(shot[0] === px([250, 250, 240]) && n < 400 && (calmOn ? n >= 15 : n === 1), '2D ' + (withPlane ? 'plane ' : '') + (calmOn ? 'calm ' : '') + 'a palette change reaches the pixels (' + n + ' frames)');
    }
    window.EPD.create = realCreate;
    delete global.document;
  }
  window.EPD.buildLut = realBuild;
}

// the dev mock's palette is the page palette (the vectors come from the real ec_palette_rgba bytes)
const mock = rd('web/console/dev/mock_console.js').toString('ascii');
const m = mock.match(/const PALETTE = \[([^\]]*)\]/);
const mp = m ? m[1].match(/[0-9a-f]{6}/g) : [];
ok(mp.length === 16 && mp.every((h, i) => [0, 1, 2].every((k) => parseInt(h.slice(k * 2, k * 2 + 2), 16) === pal[i * 4 + k])), 'the mock palette equals the vectors palette');


// ---- Calm's colour guard (render.js createColourGuard; docs/planning/plan_CALM_COLOUR.md): the meaning, not only the numbers ----
{
  const CGd = R.CG, mk = R.createColourGuard;
  const gp = new Uint8Array(64);                           // 1 saturated red, 2 green of the same light, 3 blue, 4 green of the same light, 5 white, 6 black
  [[0, 0, 0], [255, 0, 0], [0, 139, 0], [0, 0, 255], [0, 81, 0], [255, 255, 255], [0, 0, 0]].forEach((c, i) => gp.set([c[0], c[1], c[2], 255], i * 4));
  const pic = (fn) => { const a = new Uint8Array(160 * 144); for (let y = 0; y < 144; y++) for (let x = 0; x < 160; x++) a[y * 160 + x] = fn(x, y); return a; };
  const P = (i) => pic(() => i);
  // runs a flip between pictures a and b, one per cart frame (every = cart frames between pictures); returns { shown, held } counts after n pictures
  function flip(a, b, n, every, plane) {
    const g = mk();
    g.check(a, plane || null, gp, 100);
    let adopted = 0, last = a;
    for (let i = 0; i < n; i++) { g.tick(every || 1); if (g.check(i & 1 ? a : b, plane || null, gp, 100)) adopted++; }
    return { adopted, held: g.held };
  }
  const rg = flip(P(1), P(2), 100), bg = flip(P(3), P(4), 100);
  ok(rg.held >= 40 && rg.held < 60, 'guard: a red and a green of the same light flipped every frame is held back after the red budget (held ' + rg.held + ' of 100: every picture that would reverse)');
  ok(bg.held >= 40 && bg.held < 60 && bg.held < rg.held, 'guard: blue and green (no saturated red) get the larger general budget (held ' + bg.held + ' < ' + rg.held + ')');
  ok(flip(P(1), P(2), 40, 15).held === 0, 'guard: four flips a second (a flip every 15 cart frames) are never held');
  ok(flip(P(3), P(4), 11, 10).held === 0 && flip(P(1), P(2), 4, 1).held === 0, 'guard: six reversals a second (every 10 cart frames; a red burst of four) are not held');
  ok(flip(P(5), P(6), 100).held >= 40, 'guard: white and black flipped every frame is held too');
  ok(flip(pic((x, y) => ((x + y) & 1 ? 1 : 2)), pic((x, y) => ((x + y) & 1 ? 2 : 1)), 100).held === 0, 'guard: a fine dither whose cells keep their mean colour is never held');
  ok(flip(P(1), pic((x) => (x < 16 ? 2 : 1)), 100).held === 0, 'guard: a change over 36 of 360 cells (under 1/8) is never held');
  ok(flip(P(1), pic((x) => (x < 24 ? 2 : 1)), 100).held >= 40, 'guard: a change over 54 of 360 cells (over 1/8) is held');
  ok(flip(P(1), P(2), 100, 1, new Uint8Array(160 * 144).fill(255)).held >= 40, 'guard: the same with a light plane');
  {                                                       // cycles of three or more colours: a cell that comes back to one of its last 8 colours is a reversal
    const rp = new Uint8Array(64); for (let i = 0; i < 16; i++) rp.set([17 * i, 17 * i, 17 * i, 255], i * 4);      // 16 greys
    const cyc = (seq, n, every, pal, area) => {
      const g = mk(); g.check(P(seq[seq.length - 1]), null, pal, 100); let adopted = 0, picked = 0;
      for (let i = 0; i < n; i++) { g.tick(every || 1); const k = seq[i % seq.length]; if (g.check(area ? pic((x) => (x < area ? k : seq[seq.length - 1])) : P(k), null, pal, 100)) adopted++; picked++; }
      return { adopted, held: g.held };
    };
    const ramp16 = Array.from({ length: 16 }, (_, i) => (i + 1) & 15);
    const c3 = cyc([2, 3, 1], 120, 1, gp), c16 = cyc(ramp16, 240, 1, rp);
    ok(c3.held >= 40 && c3.adopted < 70, 'guard: red, green, blue cycled every frame is held (adopted ' + c3.adopted + ' of 120, held ' + c3.held + ')');
    ok(c16.held >= 100 && c16.adopted < 120, 'guard: a 16-step grey ramp cycled every frame (one reversal in 16 pictures, 33 changes a second) is held (adopted ' + c16.adopted + ' of 240, held ' + c16.held + ')');
    const g3 = cyc([2, 8, 14], 120, 1, rp);
    ok(g3.held >= 55, 'guard: three greys cycled upward every frame (one reversal in three pictures) are held (held ' + g3.held + ')');
    ok(cyc([4, 8, 12, 15, 11, 7, 3, 1, 0], 180, 1, rp).held >= 60, 'guard: a cycle of nine colours is held');
    ok(cyc([2, 3, 1], 40, 15, gp).held === 0 && cyc(ramp16, 40, 15, rp).held === 0, 'guard: the same cycles four changes a second are never held');
    ok(cyc([2, 3, 1], 60, 10, gp).held === 0, 'guard: six changes a second of three colours (every 10 cart frames) are not held');
    ok(cyc([2, 3, 1], 120, 1, gp, 16).held === 0, 'guard: a cycle over 36 of 360 cells (under 1/8) is never held');
    ok(R.CG.HIST === 8 && R.CG.TOL === 768, 'guard: the history is 8 anchors and the return tolerance 12/127');
    {                                                     // a walking figure, a scroll that moves a cell once: nothing comes back at the rate of a flash
      const g = mk(); let held = 0; g.check(P(1), null, gp, 100);
      for (let i = 0; i < 300; i++) { g.tick(1); const frame = pic((x, y) => (x >= ((i * 2) % 160) && x < ((i * 2) % 160) + 24 && y > 40 && y < 100 ? 2 : 1)); if (!g.check(frame, null, gp, 100)) held++; }
      ok(held === 0, 'guard: a 24 px block crossing the screen at 2 px a frame (a moving figure) is never held');
    }
  }
  {                                                       // a fade (same direction every frame) is one transition, never a reversal
    const g = mk(); let held = 0;
    g.check(P(6), null, gp, 100);
    for (let k = 0; k <= 100; k++) { const fadePal = new Uint8Array(gp); fadePal.set([k * 2, 0, 0, 255], 6 * 4); g.tick(1); if (!g.check(P(6), null, fadePal, 100)) held++; }
    ok(held === 0, 'guard: a black to red fade over 100 frames is never held');
  }
  {                                                       // a launch or Calm switch forgets the history: the next picture is adopted
    const g = mk(); g.check(P(1), null, gp, 100);
    for (let i = 0; i < 20; i++) { g.tick(1); g.check(i & 1 ? P(1) : P(2), null, gp, 100); }
    ok(g.held > 0, 'guard: (setup) the flip was held');
    g.reset(); ok(g.check(P(2), null, gp, 100) === true, 'guard: the first picture after reset() is adopted');
  }
  {                                                       // the clock counts cart frames: pictures that arrive far apart in cart frames are never held, however many are drawn
    const g = mk(); g.check(P(1), null, gp, 100); let held = 0;
    for (let i = 0; i < 30; i++) { g.tick(30); if (!g.check(i & 1 ? P(1) : P(2), null, gp, 100)) held++; }
    ok(held === 0, 'guard: two flips a second are never held');
  }
  // the Render object: Calm off never holds, and a held draw returns false and keeps the old picture
  const calls = [];
  const savedCreate = window.EPD.create;
  window.EPD.create = function () { return { gl: { isContextLost: () => false }, setPalette() {}, setLook() {}, draw: (st) => calls.push(st.fb.slice(0, 1)[0]), status: () => ({}) }; };
  const fe = () => ({ parentNode: { insertBefore() {} }, addEventListener() {}, style: { setProperty() {} }, classList: { toggle() {} }, getAttribute: () => null, setAttribute() {}, className: '', width: 160, height: 144 });
  for (const calmOn of [false, true]) {
    calls.length = 0;
    const r = R.create(fe(), fe());
    r.setPalette(gp); r.resize(480, 432); r.setCalm(calmOn);
    let shownCount = 0;
    for (let i = 0; i < 100; i++) { r.clock(1); if (r.draw(i & 1 ? P(1) : P(2), { level: 100, plane: null })) shownCount++; }
    ok(calmOn ? (r.held >= 40 && shownCount < 60) : (r.held === 0 && shownCount === 100), 'guard: EP.Render with Calm ' + (calmOn ? 'on holds the flip (' + shownCount + ' shown, ' + r.held + ' held)' : 'off shows every picture (' + shownCount + ')'));
  }
  window.EPD.create = savedCreate;
}

console.log('display_lut_test: ' + checks + ' checks, ' + failed + ' failed');
console.log(failed ? 'display_lut_test: FAIL' : 'display_lut_test: PASS');
process.exit(failed ? 1 : 0);
