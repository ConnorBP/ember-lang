#!/usr/bin/env node
// stick_steps_test.cjs <REPO> [module.js]
// One push of the left stick is one step, in games that move on a grid and in the launcher's menu. The pushes are a person's: up to 30 degrees
// askew, 3 % of noise on both axes, and they go through the page's own folding of the stick (app.js foldDirs, the native host has the same
// integers: pocket_pad_test and stick_input_test share the vectors). Each game counts what the player did not want:
//   kiln_stack  a push to a side that also is UP drops the piece to the floor
//   wyrm_grid   a turn UP that also is a side turns the serpent twice
//   launcher    a step to a side that also is UP or DOWN moves the choice to another row
// Control: the rule before (each axis for itself past 37 %) spoils far more of the same pushes. And a push within 12 degrees of the diagonal
// still is the diagonal, for the games that want one.
// ASCII only. Prints "stick_steps_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const H = require(path.join(REPO, 'console', 'tests', 'scoreboards', 'harness.cjs'));
const L = require(path.join(REPO, 'console', 'tests', 'showcase_lib.cjs'));
const P = require(path.join(REPO, 'console', 'tests', 'lantern_cross_bots', 'player.cjs'));
const { BTN } = L;

let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const { fold, foldBefore } = P.folds(REPO);
const N = 60;

const GAMES = [
  { id: 'kiln_stack', dirs: ['L', 'R'], fields: { st: 'g_scene', piece: 'sbx_n' }, each: 6,
    extra: 'global sbx_n: i64 = 0;\n', patch: [['fn do_hard_drop() {', 'fn do_hard_drop() {\n    sbx_n += 1;']],
    start: (g) => { g.run(3, 0); g.press(BTN.A, 8); },
    spoiled: (g, before) => g.last.piece !== before.piece, what: 'a push to a side dropped the piece' },
  { id: 'wyrm_grid', dirs: ['U'], fields: { dir: 'g_dir', st: '(g_state as i64)' }, each: 1,
    start: (g) => { g.run(3, 0); g.press(BTN.A, 2); let k = 0; while (g.last.dir !== 1 && k++ < 200) g.tick(0); g.run(20, 0); },
    spoiled: (g, before, seen) => { let n = 0; for (let i = 1; i < seen.length; i++) if (seen[i].dir !== seen[i - 1].dir) n++; return n !== 1; }, what: 'a turn UP turned twice' },
  { id: 'launcher', dirs: ['L', 'R'], fields: { sel: 'g_sel', dead: '0' }, each: 1000, bootloader: true, inject: 'if (frame() < 3) { g_sel = 9; }',
    start: (g) => { g.run(40, 0); },
    spoiled: (g, before, seen) => { let n = 0; for (let i = 1; i < seen.length; i++) if (Math.abs(seen[i].sel - seen[i - 1].sel) > 1) n++; return n > 0; }, what: 'a step to a side changed the row' },
];

function count(M, spec, f) {
  const R = P.rng(4711);
  let bad = 0, g = null, left = 0;
  for (let i = 0; i < N; i++) {
    if (left-- <= 0) {
      let src = H.readCart(REPO, spec.id);
      for (const [a, b] of spec.patch || []) { if (src.split(a).length !== 2) throw new Error(spec.id + ' has no single "' + a + '"'); src = src.replace(a, b); }
      g = L.openGame(M, H, { root: REPO, id: spec.id, src, fields: spec.fields, extra: spec.extra, inject: spec.inject, seed: 3, bootloader: spec.bootloader });
      M._ec_shade_host(1);
      spec.start(g);
      left = spec.each - 1;
    }
    const before = g.last, seen = [before];
    for (const k of P.press('stick', spec.dirs[i % spec.dirs.length], R, { fold: f })) seen.push(g.tick(k.bits, k.axes));
    for (let k = 0; k < 24; k++) seen.push(g.tick(0));
    if (spec.spoiled(g, before, seen)) bad++;
  }
  return bad;
}

(async () => {
  const t0 = Date.now();
  const M = await H.openModule(MODULE);
  for (const spec of GAMES) {
    const now = count(M, spec, fold), old = count(M, spec, foldBefore);
    console.log(spec.id + ': ' + spec.what + ' in ' + now + ' of ' + N + ' askew pushes (by the rule before ' + old + ')');
    check(now <= N * 0.1, spec.id + ': an askew push is one step (' + now + ' of ' + N + ' spoiled)');
    check(old >= N * 0.15 && old >= now * 2, 'control: ' + spec.id + ' by the rule before (' + old + ' of ' + N + ' spoiled)');
  }
  // the diagonals stay: a push toward down and right, up to 12 degrees off, gives both within three ticks of the first and holds them
  const R = P.rng(99);
  let good = 0;
  for (let i = 0; i < 400; i++) {
    const a = (45 + R.range(-12, 12)) * Math.PI / 180, st = {}, amp = R.range(0.75, 1.05), up = R.int(2, 5);
    let first = -1, both = -1, held = 0;
    for (let t = 1; t <= up + 8; t++) {
      const raw = [Math.cos(a), Math.sin(a)].map((d) => Math.min(32767, Math.round((d * amp * Math.min(1, t / up) + 0.03 * R.gauss()) * 32767)));
      const b = fold(raw[0], raw[1], st);
      if (b && first < 0) first = t;
      if (b === (2 | 8)) { if (both < 0) both = t; held++; }
    }
    if (both > 0 && both - first <= 3 && held >= 7) good++;
  }
  check(good >= 392, 'a push toward the diagonal is the diagonal (' + good + ' of 400)');
  console.log(checks + ' checks, ' + failures + ' failed, ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');
  console.log('stick_steps_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(2); });
