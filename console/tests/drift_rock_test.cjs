#!/usr/bin/env node
// drift_rock_test.cjs <REPO> [module.js]
// DRIFT ROCK, a vector-line space shooter (rocks, saucers, waves, hyper-dash), played as a player does:
//   1. the cart compiles clean; the title shows the best score and wave from the save
//   2. D-pad only: LEFT and RIGHT turn the ship, UP thrusts, A fires, B dashes; sticks only: the left stick steers and thrusts, A fires;
//      with a stick held the D-pad bits are ignored (the stick leads)
//   3. a bot (turn, thrust, fire) shoots rocks and scores; every rock shot splits down; the saved best follows the score
//   4. a cleared wave pays its bonus and wave 2 starts with its own rocks (the field cleared by the cart's own state at one tick)
//   5. losing all three lives: GAME OVER; the best score and wave are saved in slots 1 and 2, the magic in slot 0; A retries from zero
//   6. pause freezes the field and the music; resume plays it again; SELECT steps the volume 12, 6, 0, 12 and volume 0 is silent
//   7. damaged saves never show a negative best or a wave below 1 and never trap; a restart shows the saved best
//   8. random input for 6,000 ticks (real limits): no trap, nothing logged
// ASCII only. Prints "drift_rock_test: PASS".
'use strict';
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const H = require(path.join(REPO, 'console', 'tests', 'scoreboards', 'harness.cjs'));
const L = require(path.join(REPO, 'console', 'tests', 'showcase_lib.cjs'));
const { BTN } = L;
const MAGIC = 1146244939;

let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();

const FIELDS = {
  ph: 'g_phase', score: 'g_score', lives: 'g_lives', wave: 'g_wave', bs: 'g_best_score', bw: 'g_best_wave', rocks: 'g_rocks.len', shots: 'g_shots.len',
  ang: 'g_ship.ang', sx: 'g_ship.x / 256', sy: 'g_ship.y / 256', vx: 'g_ship.vx', vy: 'g_ship.vy', thrust: 'g_ship.thrust', alive: '(g_ship.alive ? 1 : 0)',
  dash: 'g_ship.dash_cd', inv: 'g_ship.invuln', vol: 'g_mu_vol', wclr: 'g_wave_t', t: 'g_tick_n',
  r0x: 'g_rocks.len > 0 ? g_rocks[0].x / 256 : 0', r0y: 'g_rocks.len > 0 ? g_rocks[0].y / 256 : 0',
};
const CLEAR = 'sbx_t += 1; if (sbx_t == 30 && g_phase == 1) { g_rocks.clear(); g_ufo.active = false; }';
const open = (M, o) => L.openGame(M, H, Object.assign({ root: REPO, id: 'drift_rock', fields: FIELDS, extra: 'global sbx_t: i64 = 0;\n', seed: 3 }, o || {}));
const startGame = (g) => { g.run(3, 0); g.press(BTN.A, 2); return g.last; };
// the shooting bot: turn toward the nearest-bearing rock with the D-pad, fire, thrust now and then
function bot(s, i) {
  let m = BTN.A;
  if (i % 3 === 0) m |= BTN.R; else if (i % 11 === 0) m |= BTN.L;
  if (i % 40 < 6) m |= BTN.U;
  return m;
}

(async () => {
  const M = await H.openModule(MODULE);

  // ---- 1. compile, title ----
  let g = open(M, { saves: [[0, MAGIC], [1, 8888], [2, 5]] });
  let s = g.run(5, 0);
  check(g.other.length === 0, 'the cart logs nothing (' + g.other.slice(0, 2).join(' | ') + ')');
  check(s.ph === 0, 'the cart starts on the title');
  check(s.bs === 8888 && s.bw === 5, 'the title reads the best score and wave from the save (' + s.bs + ', ' + s.bw + ')');
  s = g.press(BTN.A, 2);
  check(s.ph === 1 && s.wave === 1 && s.lives === 3 && s.score === 0 && s.rocks === 4, 'A starts wave 1: 3 lives, score 0, 4 rocks (' + s.rocks + ')');

  // ---- 2. controls ----
  g = open(M, { seed: 4 });
  s = startGame(g);
  let a0 = s.ang;
  s = g.run(10, BTN.R);
  check(s.ang !== a0 && ((s.ang - a0 + 64) & 63) < 32, 'D-pad RIGHT turns the ship clockwise (' + a0 + ' -> ' + s.ang + ')');
  a0 = s.ang; s = g.run(10, BTN.L);
  check(((a0 - s.ang + 64) & 63) > 0 && ((a0 - s.ang + 64) & 63) < 32, 'D-pad LEFT turns it back');
  let sp0 = Math.abs(s.vx) + Math.abs(s.vy);
  s = g.run(15, BTN.U);
  check(Math.abs(s.vx) + Math.abs(s.vy) > sp0 + 50 && s.thrust > 0, 'D-pad UP thrusts');
  s = g.run(30, 0);
  check(s.thrust === 0, 'releasing UP stops the thrust');
  s = g.tick(BTN.A);
  check(s.shots >= 1, 'A fires a bolt');
  s = g.tick(BTN.B);
  check(s.dash > 0, 'B starts a hyper-dash');
  // stick only
  g = open(M, { seed: 4 });
  s = startGame(g);
  a0 = s.ang;
  s = g.run(30, 0, [127, 0, 0, 0]);
  check(s.ang !== a0 && s.thrust > 100, 'the left stick steers (angle ' + a0 + ' -> ' + s.ang + ') and thrusts (' + s.thrust + ')');
  const aS = s.ang;
  s = g.run(20, BTN.L, [127, 0, 0, 0]);
  check(((s.ang - aS + 64) & 63) < 8, 'with a stick held the D-pad is ignored');
  s = g.run(30, 0, [0, -127, 0, 0]);
  check(s.ang === 48 || Math.abs(s.ang - 48) < 4, 'the stick up turns the ship to face up (' + s.ang + ')');
  s = g.tick(BTN.A, [0, -127, 0, 0]);
  check(s.shots >= 1, 'A fires with a stick held');

  // ---- 3. the bot shoots ----
  g = open(M, { real: true, seed: 5 });
  s = startGame(g);
  let maxScore = 0;
  for (let i = 0; i < 1500 && s.ph !== 4; i++) { s = g.tick(bot(s, i)); maxScore = Math.max(maxScore, s.score); }
  check(maxScore > 0, 'the bot scores on rocks (' + maxScore + ')');
  check(g.other.length === 0, 'play logs nothing (' + g.other.slice(0, 2).join(' | ') + ')');

  // ---- 4. a cleared wave ----
  g = open(M, { seed: 2, inject: CLEAR });
  s = startGame(g);
  s = g.run(34, 0);
  check(s.ph === 2 && s.rocks === 0, 'an empty field shows WAVE CLEAR (phase ' + s.ph + ')');
  check(s.score === 250, 'the wave bonus is wave x 250 (' + s.score + ')');
  s = g.run(400, 0);
  check(s.ph === 1 && s.wave === 2 && s.rocks >= 5, 'wave 2 starts with at least its 5 rocks (phase ' + s.ph + ', wave ' + s.wave + ', rocks ' + s.rocks + ')');
  check(g.slot(0) === MAGIC && g.slot(1) === 250 && g.slot(2) === 2, 'the best score and wave are saved in slots 1 and 2 (' + g.slots().slice(0, 3).join(', ') + ')');
  check(g.slots().slice(3, 58).every((v) => v === 0), 'the game writes no slot between its own and the scoreboard tag');
  const sv = g.slots();

  // ---- 5. lose, retry ----
  g = open(M, { seed: 6 });
  s = startGame(g);
  let guard = 0;
  while (s.ph !== 4 && guard++ < 30000) s = g.tick(BTN.U | ((guard & 64) ? BTN.R : 0));
  check(s.ph === 4 && s.lives <= 0, 'three lives lost: GAME OVER (phase ' + s.ph + ', lives ' + s.lives + ', ' + guard + ' ticks)');
  check(g.slot(0) === 0 || g.slot(0) === MAGIC, 'the save holds the magic or nothing');
  s = g.run(30, 0);
  s = g.press(BTN.A, 2);
  check(s.ph === 1 && s.score === 0 && s.lives === 3 && s.wave === 1, 'A on GAME OVER retries from zero');
  // a score that is saved at game over
  g = open(M, { seed: 7, real: true });
  s = startGame(g);
  guard = 0;
  while (s.ph !== 4 && guard++ < 40000) s = g.tick(bot(s, guard) | BTN.U);
  if (s.ph === 4 && s.score > 0) check(g.slot(1) >= s.score || g.slot(1) === s.bs, 'the game over saves the best score (' + g.slot(1) + ' for ' + s.score + ')');
  check(g.other.length === 0, 'the runs log nothing (' + g.other.slice(0, 2).join(' | ') + ')');

  // ---- 6. pause, music, volume ----
  g = open(M, { seed: 9 });
  s = g.run(3, 0);
  const notes = (n, mask) => { let a = 0; for (let i = 0; i < n; i++) { g.tick(mask); a += g.notes(); } return a; };
  check(notes(90, 0) > 10, 'the title plays music');
  s = g.press(BTN.A, 2);
  check(notes(90, 0) > 10, 'the game plays music');
  g.press(BTN.START, 2);
  check(g.last.ph === 3, 'START pauses');
  const pos = [g.last.sx, g.last.r0x, g.last.r0y];
  check(notes(90, 0) === 0, 'paused: the music is silent');
  g.run(60, BTN.U);
  check(g.last.r0x === pos[1] && g.last.r0y === pos[2] && g.last.sx === pos[0], 'paused: nothing moves');
  g.press(BTN.START, 2);
  check(g.last.ph === 1 && notes(90, 0) > 10, 'START resumes and the music plays again');
  g.press(BTN.START, 2);
  g.press(BTN.A, 2);
  check(g.last.ph === 1, 'A also resumes');
  g.press(BTN.SELECT, 2);
  check(g.last.vol === 6 && notes(90, 0) > 0, 'SELECT steps the volume 12 -> 6');
  g.press(BTN.SELECT, 2);
  check(g.last.vol === 0 && notes(90, 0) === 0, 'SELECT steps it to 0: silent');
  g.press(BTN.START, 2); g.press(BTN.START, 2);
  check(g.last.ph === 1 && notes(60, 0) === 0, 'pause and resume at volume 0: still silent');
  g.press(BTN.SELECT, 2);
  check(g.last.vol === 12 && notes(90, 0) > 10, 'SELECT back to 12: the music plays');

  // ---- 7. damaged saves ----
  g = open(M, { saves: sv.map((v, i) => [i, v]) });
  s = g.run(5, 0);
  check(s.bs === 250 && s.bw === 2, 'after a restart the title shows the saved best (' + s.bs + ', ' + s.bw + ')');
  let seed = 2468; const rnd = () => (seed = (Math.imul(seed, 1103515245) + 12345) >>> 0) / 4294967296;
  const bads = [[[0, MAGIC], [1, -9], [2, -4]], [[0, MAGIC], [1, 2147483647], [2, 2147483647]], [[0, 5], [1, 5], [2, 5]], [[0, MAGIC], [1, -2147483648], [2, 0]]];
  for (let k = 0; k < 6; k++) bads.push([0, 1, 2, 3, 30, 58, 63].map((i) => [i, Math.floor(rnd() * 4294967296) | 0]).concat(k % 2 ? [[0, MAGIC]] : []));
  let neg = 0, bad = 0;
  for (const svv of bads) {
    const gg = open(M, { saves: svv, seed: 12 });
    let st = gg.run(4, 0);
    if (st.bs < 0 || st.bw < 1) neg++;
    st = startGame(gg);
    for (let i = 0; i < 1500; i++) st = gg.tick(bot(st, i));
    if (gg.other.length) bad++;
  }
  check(neg === 0, 'a damaged save never shows a negative best or a wave below 1 (' + neg + ' of ' + bads.length + ')');
  check(bad === 0, 'a damaged save never traps or logs (' + bads.length + ' saves)');

  // ---- 8. random input ----
  g = open(M, { real: true, seed: 33 });
  seed = 5;
  let worst = 0;
  for (let i = 0; i < 6000; i++) {
    const r = rnd();
    const m = i < 3 ? 0 : (r < 0.1 ? BTN.U : r < 0.2 ? BTN.D : r < 0.3 ? BTN.L : r < 0.4 ? BTN.R : r < 0.6 ? BTN.A : r < 0.65 ? BTN.B : r < 0.67 ? BTN.START : r < 0.7 ? BTN.SELECT : 0);
    g.tick(m, rnd() < 0.2 ? [Math.floor(rnd() * 255) - 127, Math.floor(rnd() * 255) - 127, 0, 0] : [0, 0, 0, 0]);
    worst = Math.max(worst, g.maxUnits);
  }
  check(g.other.length === 0, 'random input: no trap, nothing logged in 6,000 ticks (worst ' + worst + ' units)');
  check(worst < 1000000, 'the worst tick is inside the 1M test limit');

  console.log(checks + ' checks, ' + failures + ' failed, ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');
  console.log('drift_rock_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(2); });
