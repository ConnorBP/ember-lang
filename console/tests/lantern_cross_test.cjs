#!/usr/bin/env node
// lantern_cross_test.cjs <REPO> [module.js]
// LANTERN CROSS, a lane-crossing arcade (road, river, five shrines), played as a player does (D-pad and buttons; the sticks only as the D-pad bits):
//   1. the cart compiles clean; the title shows the best score and stage from the save
//   2. hopping: UP, LEFT, RIGHT and DOWN move the frog one cell; the sticks (as D-pad bits) hop too; an idle frog on the start bank loses a life
//      when the stage timer runs out, and the hurry music starts before that
//   3. a frog that hops into the river with no log under it splashes: lives go 3, 2, 1, 0 and the game is over (DUSK FALLS); the best score is saved
//      in slot 0; A retries with 3 lives and score 0
//   4. the last shrine lit clears the stage (the cart's own landing code, the other four lit): stage 2 starts, the best stage is saved in slot 1
//   5. pause freezes the road and the music; SELECT mutes and unmutes the music, also on pause; resume plays it again
//   6. a restart shows the saved best; damaged saves (negative, huge, random) never trap and never show a negative best
//   7. random input for 6,000 ticks (real limits): no trap, nothing logged
// ASCII only. Prints "lantern_cross_test: PASS".
'use strict';
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const H = require(path.join(REPO, 'console', 'tests', 'scoreboards', 'harness.cjs'));
const L = require(path.join(REPO, 'console', 'tests', 'showcase_lib.cjs'));
const { BTN } = L;

let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();

const FIELDS = {
  st: 'g_scene', score: 'g_score', hi: 'g_hi_score', hist: 'g_hi_stage', stage: 'g_stage', lives: 'g_lives', row: 'g_row', fx: 'g_fx / FP', hopt: 'g_hop_t',
  time: 'g_time', hurry: 'g_hurry', muted: 'g_muted', lit: 'count_lit(g_shrines[..])', die: 'g_die_t', tick: 'g_tick_count', max: 'g_max_row',
  e0: 'g_entities.len > 0 ? g_entities[0].x / FP : 0', e1: 'g_entities.len > 1 ? g_entities[1].x / FP : 0', e2: 'g_entities.len > 8 ? g_entities[8].x / FP : 0',
};
const open = (M, o) => L.openGame(M, H, Object.assign({ root: REPO, id: 'lantern_cross', fields: FIELDS, seed: 3 }, o || {}));
const startGame = (g) => { let s = g.run(3, 0); s = g.press(BTN.A, 2); return g.last; };
const hop = (g, m) => { g.tick(m); return g.run(12, 0); };      // a press, then the hop's ticks

(async () => {
  const M = await H.openModule(MODULE);

  // ---- 1. compile, title ----
  let g = open(M, { saves: [[0, 7777], [1, 4]] });
  let s = g.run(5, 0);
  check(g.other.length === 0, 'the cart logs nothing (' + g.other.slice(0, 2).join(' | ') + ')');
  check(s.st === 0, 'the cart starts on the title');
  check(s.hi === 7777 && s.hist === 4, 'the title reads the best score and stage from the save (' + s.hi + ', ' + s.hist + ')');

  // ---- 2. hopping ----
  g = open(M);
  s = startGame(g);
  check(s.st === 1 && s.lives === 3 && s.score === 0 && s.stage === 1 && s.row === 10, 'A starts the game: stage 1, 3 lives, the frog on the start bank (row ' + s.row + ')');
  const x0 = s.fx;
  s = hop(g, BTN.L);
  check(s.fx < x0 && s.row === 10, 'LEFT hops one cell to the left (' + x0 + ' -> ' + s.fx + ')');
  s = hop(g, BTN.R); s = hop(g, BTN.R);
  check(s.fx > x0, 'RIGHT hops to the right (' + s.fx + ')');
  const x1 = s.fx;
  s = hop(g, BTN.L | BTN.D);
  check(s.fx < x1, 'a stick pushed left sets the D-pad bit and hops too');
  g.tick(BTN.U);
  s = g.run(6, 0);
  check(s.row === 9, 'UP hops one row up (row ' + s.row + ')');
  g.tick(BTN.D);
  s = g.run(6, 0);
  check(s.row === 10, 'DOWN hops one row down (row ' + s.row + ')');
  g = open(M);
  s = startGame(g);
  g.tick(BTN.U | BTN.R, [60, -100, 0, 0]);
  s = g.run(12, 0);
  check(s.row === 9, 'the stick up (its D-pad bit UP) hops one row up');
  // the timer: idle on the start bank
  g = open(M, { seed: 4 });
  s = startGame(g);
  let hurryAt = -1, lostAt = -1;
  for (let i = 0; i < 2300 && lostAt < 0; i++) { s = g.tick(0); if (s.hurry === 1 && hurryAt < 0) hurryAt = i; if (s.lives < 3) lostAt = i; }
  check(hurryAt > 0 && hurryAt < lostAt && lostAt > 1500, 'an idle frog hears the hurry music first (' + hurryAt + ') and loses a life when the timer ends (' + lostAt + ')');
  check(s.lives === 2 && s.row === 10, 'the next life starts on the start bank with a full timer');

  // ---- 3. lose all three lives, retry ----
  g = open(M, { seed: 6 });
  s = startGame(g);
  let guard = 0, lifeSeen = [3];
  while (s.st === 1 && guard++ < 40000) {
    // up to the river, one hop in, then wait for the splash
    if (s.die === 0 && s.hopt === 0 && s.row > 4 && (guard % 20 === 0)) s = g.tick(BTN.U); else s = g.tick(0);
    if (lifeSeen[lifeSeen.length - 1] !== s.lives) lifeSeen.push(s.lives);
  }
  check(s.st === 4 && lifeSeen.join(',') === '3,2,1,0', 'three splashes end the game: lives ' + lifeSeen.join(',') + ', scene ' + s.st + ' (DUSK FALLS)');
  const lostScore = s.score;
  check(g.slot(0) >= lostScore && g.slot(0) === s.hi && g.slot(0) > 0, 'the best score is saved in slot 0 (' + g.slot(0) + ', score ' + lostScore + ')');
  s = g.run(20, 0);
  s = g.press(BTN.A, 1);
  check(s.st === 1 && s.lives === 3 && s.score === 0 && s.stage === 1 && s.lit === 0, 'A on DUSK FALLS retries with 3 lives and score 0');
  check(g.other.length === 0, 'the run logs nothing (' + g.other.slice(0, 2).join(' | ') + ')');

  // ---- 4. a stage cleared ----
  // the other four shrines lit and the frog on its last hop into the fifth: the cart's own landing code does the rest
  const INJ = 'sbx_t += 1; if (sbx_t == 30 && g_scene == 1) { for (let mut i: i64 = 0; i < SHRINE_COUNT; i += 1) { g_shrines[i] = (i == 2) ? 0 : 1; } g_sh_lit_mask = build_lit_mask(); g_row = 0; g_fx = alcove_cx(2) * FP; g_hop_t = 1; g_max_row = 0; }';
  g = open(M, { seed: 2, extra: 'global sbx_t: i64 = 0;\n', inject: INJ });
  s = startGame(g);
  s = g.run(40, 0);
  check(s.st === 3 && s.lit === 5, 'the fifth shrine lit clears the stage (scene ' + s.st + ', lit ' + s.lit + ')');
  const clearScore = s.score;
  check(clearScore >= 100 + 500, 'the stage bonus is paid (score ' + clearScore + ')');
  s = g.run(240, 0);
  check(s.st === 1 && s.stage === 2 && s.lit === 0 && s.row === 10, 'the next stage starts: stage 2, no shrine lit, the frog on the start bank (scene ' + s.st + ', stage ' + s.stage + ')');
  check(g.slot(1) === 2 && s.hist === 2, 'the best stage is saved in slot 1 (' + g.slot(1) + ')');
  const sv = g.slots();
  check(sv.slice(2, 58).every((v) => v === 0), 'the game writes no slot between its own two and the scoreboard tag');
  // a restart shows what was saved
  g = open(M, { saves: sv.map((v, i) => [i, v]) });
  s = g.run(5, 0);
  check(s.hi === sv[0] && s.hist === 2, 'after a restart the title shows the saved best and stage (' + s.hi + ', ' + s.hist + ')');

  // ---- 5. pause and mute ----
  g = open(M, { seed: 9 });
  s = g.run(3, 0);
  const notes = (n, mask) => { let a = 0; for (let i = 0; i < n; i++) { g.tick(mask); a += g.notes(); } return a; };
  check(notes(90, 0) > 10, 'the title plays music');
  s = g.press(BTN.A, 2);
  check(notes(90, 0) > 10, 'the game plays music');
  g.run(5, 0);
  g.press(BTN.START, 2);
  check(g.last.st === 2, 'START pauses');
  const e0 = g.last.e0;
  check(notes(90, 0) === 0, 'paused: the music is silent');
  g.run(60, 0);
  check(g.last.e0 === e0, 'paused: the road does not move');
  g.press(BTN.START, 2);
  check(g.last.st === 1 && notes(90, 0) > 10, 'START resumes and the music plays again');
  g.press(BTN.SELECT, 2);
  check(g.last.muted === 1 && notes(60, 0) === 0, 'SELECT mutes the music');
  g.press(BTN.START, 2);
  check(g.last.st === 2 && notes(60, 0) === 0, 'muted and paused: silent');
  g.press(BTN.SELECT, 2);
  check(g.last.muted === 0 && notes(60, 0) === 0, 'SELECT on pause unmutes the setting without waking the paused music');
  g.press(BTN.START, 2);
  check(g.last.st === 1 && notes(90, 0) > 10, 'resume: the music plays');
  g.press(BTN.SELECT, 2);
  g.press(BTN.START, 2); g.press(BTN.START, 2);
  check(g.last.st === 1 && g.last.muted === 1 && notes(60, 0) === 0, 'mute survives a pause and a resume');
  g.press(BTN.SELECT, 2);
  check(notes(90, 0) > 10, 'unmuted again: the music plays');

  // ---- 6. damaged saves ----
  let seed = 777; const rnd = () => (seed = (Math.imul(seed, 1103515245) + 12345) >>> 0) / 4294967296;
  const bads = [[[0, -9000], [1, -4]], [[0, 2147483647], [1, 2147483647]], [[0, -2147483648], [1, 0]]];
  for (let k = 0; k < 6; k++) bads.push([0, 1, 2, 30, 58, 63].map((i) => [i, Math.floor(rnd() * 4294967296) | 0]));
  let neg = 0, bad = 0;
  for (const svv of bads) {
    const gg = open(M, { saves: svv, seed: 12 });
    let st = gg.run(4, 0);
    if (st.hi < 0 || st.hist < 1) neg++;
    st = startGame(gg);
    for (let i = 0; i < 1200; i++) st = gg.tick(i % 25 === 0 ? BTN.U : (i % 60 === 7 ? BTN.L : 0));
    if (gg.other.length) bad++;
  }
  check(neg === 0, 'a damaged save never shows a negative best or a stage below 1 (' + neg + ' of ' + bads.length + ')');
  check(bad === 0, 'a damaged save never traps or logs (' + bads.length + ' saves)');

  // ---- 7. random input ----
  g = open(M, { real: true, seed: 33 });
  seed = 5;
  let worst = 0;
  for (let i = 0; i < 6000; i++) {
    const r = rnd();
    const m = i < 3 ? 0 : (r < 0.12 ? BTN.U : r < 0.2 ? BTN.D : r < 0.28 ? BTN.L : r < 0.36 ? BTN.R : r < 0.40 ? BTN.A : r < 0.41 ? BTN.START : r < 0.43 ? BTN.SELECT : r < 0.44 ? BTN.B : 0);
    g.tick(m, rnd() < 0.2 ? [Math.floor(rnd() * 255) - 127, Math.floor(rnd() * 255) - 127, 0, 0] : [0, 0, 0, 0]);
    worst = Math.max(worst, g.maxUnits);
  }
  check(g.other.length === 0, 'random input: no trap, nothing logged in 6,000 ticks (worst ' + worst + ' units)');
  check(worst < 1000000, 'the worst tick is inside the 1M test limit');

  console.log(checks + ' checks, ' + failures + ' failed, ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');
  console.log('lantern_cross_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(2); });
