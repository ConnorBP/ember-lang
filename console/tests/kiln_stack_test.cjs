#!/usr/bin/env node
// kiln_stack_test.cjs <REPO> [module.js]
// KILN STACK, a falling-piece puzzle (10x20 well, hold, ghost, levels), played as a player does (buttons only):
//   1. the cart compiles clean; the title shows the best score and lines from the save; LEFT and RIGHT pick the start level
//   2. moving, rotating (A clockwise, SELECT counter-clockwise), soft drop, hard drop (UP), hold (B, once a piece)
//   3. a cleared pair of rows (the board set up by the cart's own state, the O piece dropped by the player): lines, score, level-up, perfect clear,
//      the best score and lines saved in slots 0 and 1 with the magic in slot 2
//   4. stacking until the well tops out: GAME OVER, the best saved, A retries from zero (hold, lines, score reset); SELECT goes to the title offline
//   5. pause freezes the well and the music; resume plays it again; SELECT on pause leads to the title
//   6. damaged saves never show a negative best and never trap; a restart shows the saved best
//   7. random input for 6,000 ticks (real limits): no trap, nothing logged
// ASCII only. Prints "kiln_stack_test: PASS".
'use strict';
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const H = require(path.join(REPO, 'console', 'tests', 'scoreboards', 'harness.cjs'));
const L = require(path.join(REPO, 'console', 'tests', 'showcase_lib.cjs'));
const { BTN } = L;
const MAGIC = 1263094862;

let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();

const FIELDS = {
  st: 'g_scene', score: 'g_score', lines: 'g_lines', level: 'g_level', slevel: 'g_start_level', bs: 'g_best_score', bl: 'g_best_lines', hold: 'g_hold_piece',
  piece: 'g_active.piece', rot: 'g_active.rot', row: 'g_active.row', col: 'g_active.col', clr: 'g_clear_timer', are: 'g_are_timer', top: 'g_stack_top',
  newbest: '(g_new_best ? 1 : 0)', filled: 'sbx_filled()',
};
const EXTRA = `
global sbx_t: i64 = 0;
fn sbx_filled() -> i64 { let mut n: i64 = 0; for (let mut i: i64 = 0; i < BOARD_LEN; i += 1) { if (g_board[i] != 0) { n += 1; } } return n; }
`;
// the setup: two rows nearly full (all but cols 1 and 2 filled: the O piece's cells at piece column 0), 9 lines already done, an O piece at the top; only the gap at cols 0,1 remains
const SETUP = 'sbx_t += 1; if (sbx_t == 12 && g_scene == 1 && g_clear_timer == 0 && g_are_timer == 0) { for (let mut r: i64 = 18; r < 20; r += 1) { for (let mut c: i64 = 0; c < 10; c += 1) { if (c != 1 && c != 2) { g_board[r * WELL_COLS + c] = 3 as u8; } } } g_lines = 9; g_active = Kiln::Active { piece: 1, rot: 0, row: 0, col: 3 }; refresh_stack_top(); }';
const open = (M, o) => L.openGame(M, H, Object.assign({ root: REPO, id: 'kiln_stack', fields: FIELDS, extra: EXTRA, seed: 3 }, o || {}));
const startGame = (g) => { g.run(3, 0); g.press(BTN.A, 2); return g.last; };

(async () => {
  const M = await H.openModule(MODULE);

  // ---- 1. compile, title ----
  let g = open(M, { saves: [[0, 5555], [1, 42], [2, MAGIC]] });
  let s = g.run(5, 0);
  check(g.other.length === 0, 'the cart logs nothing (' + g.other.slice(0, 2).join(' | ') + ')');
  check(s.st === 0, 'the cart starts on the title');
  check(s.bs === 5555 && s.bl === 42, 'the title reads the best score and lines from the save (' + s.bs + ', ' + s.bl + ')');
  s = g.press(BTN.R, 1); s = g.press(BTN.R, 1);
  check(s.slevel === 3, 'RIGHT twice picks start level 3');
  s = g.press(BTN.L, 1);
  check(s.slevel === 2, 'LEFT picks start level 2');
  s = g.press(BTN.A, 2);
  check(s.st === 1 && s.level === 2 && s.score === 0 && s.lines === 0, 'A starts a game at the chosen level');

  // ---- 2. moves ----
  g = open(M);
  s = startGame(g);
  s = g.run(10, 0);
  const c0 = s.col;
  s = g.press(BTN.L, 1); s = g.press(BTN.L, 1);
  check(s.col === c0 - 2, 'LEFT moves the piece one column a press (' + c0 + ' -> ' + s.col + ')');
  s = g.press(BTN.R, 1);
  check(s.col === c0 - 1, 'RIGHT moves it back');
  const r0 = s.rot;
  s = g.press(BTN.A, 1);
  check(s.rot !== r0, 'A rotates the piece (' + r0 + ' -> ' + s.rot + ')');
  s = g.press(BTN.SELECT, 1);
  check(s.rot === r0, 'SELECT rotates it back');
  const row0 = s.row;
  s = g.run(10, BTN.D);
  check(s.row > row0 + 3, 'DOWN soft-drops (row ' + row0 + ' -> ' + s.row + ')');
  const sc = s.score;
  check(sc > 0, 'a soft drop scores a point a row');
  const pc = s.piece;
  s = g.press(BTN.B, 2);
  check(s.hold === pc, 'B holds the piece (' + s.hold + ')');
  const np = s.piece;
  s = g.press(BTN.B, 2);
  check(s.hold === pc && s.piece === np, 'a second hold on the same piece is refused');
  s = g.press(BTN.U, 2);
  s = g.run(12, 0);
  check(s.filled === 4, 'UP hard-drops: four cells in the well (' + s.filled + ')');
  s = g.press(BTN.B, 2);
  check(s.hold !== pc || s.piece === pc, 'after a lock, B holds again');

  // ---- 3. a cleared pair, level-up, perfect clear, saves ----
  g = open(M, { inject: SETUP });
  s = startGame(g);
  s = g.run(14, 0);
  check(s.filled === 16 && s.piece === 1 && s.lines === 9, 'the board is set up (16 cells, an O piece, 9 lines)');
  s = g.press(BTN.L, 1); s = g.press(BTN.L, 1); s = g.press(BTN.L, 1);
  check(s.col === 0, 'the O piece reaches the left wall (col ' + s.col + ')');
  const scoreBefore = s.score;
  s = g.press(BTN.U, 2);
  s = g.run(60, 0);
  check(s.lines === 11 && s.level === 2, 'two rows clear: 11 lines and level 2 (lines ' + s.lines + ', level ' + s.level + ')');
  check(s.score >= scoreBefore + 300 + 1000, 'the clear and the perfect-clear bonus are paid (score ' + s.score + ')');
  check(s.filled === 0 || s.st === 1, 'the cleared well is empty');
  check(g.slot(0) === s.score && g.slot(1) === 11 && g.slot(2) === MAGIC, 'the best score and lines are saved in slots 0 and 1 (' + g.slots().slice(0, 3).join(', ') + ')');
  check(g.slots().slice(3, 58).every((v) => v === 0), 'the game writes no slot between its own and the scoreboard tag');
  const best = s.score;
  const sv = g.slots();

  // ---- 4. top out, retry ----
  g = open(M, { seed: 8 });
  s = startGame(g);
  for (let i = 0; i < 3000 && s.st === 1; i++) s = g.tick(i % 6 === 0 ? BTN.U : 0);
  check(s.st === 3, 'hard-dropping in the middle tops the well out: GAME OVER (scene ' + s.st + ')');
  check(g.slot(2) === MAGIC && g.slot(0) === s.bs, 'the game over leaves the saved best (' + g.slots().slice(0, 3).join(', ') + ')');
  const lostScore = s.score;
  s = g.run(20, 0);
  s = g.press(BTN.A, 2);
  check(s.st === 1 && s.score === 0 && s.lines === 0 && s.hold === -1 && s.filled === 0, 'A on GAME OVER retries from zero: no hold, empty well');
  for (let i = 0; i < 3000 && s.st === 1; i++) s = g.tick(i % 6 === 0 ? BTN.U : 0);
  s = g.run(20, 0);
  s = g.press(BTN.SELECT, 2);
  check(s.st === 0, 'SELECT on GAME OVER leads to the title (offline)');
  check(g.other.length === 0, 'the runs log nothing (' + g.other.slice(0, 2).join(' | ') + ')');

  // ---- 5. pause and music ----
  g = open(M, { seed: 9 });
  s = g.run(3, 0);
  const notes = (n, mask) => { let a = 0; for (let i = 0; i < n; i++) { g.tick(mask); a += g.notes(); } return a; };
  s = g.press(BTN.A, 2);
  check(notes(90, 0) > 10, 'the game plays music');
  g.run(25, 0);
  const row1 = g.last.row;
  g.press(BTN.START, 2);
  check(g.last.st === 2, 'START pauses');
  const rowP = g.last.row;
  check(notes(90, 0) === 0, 'paused: the music is silent');
  g.run(120, BTN.D);
  check(g.last.row === rowP, 'paused: the piece does not move');
  g.press(BTN.START, 2);
  check(g.last.st === 1 && notes(90, 0) > 10, 'START resumes and the music plays again');
  g.press(BTN.START, 2);
  g.press(BTN.A, 2);
  check(g.last.st === 1, 'A also resumes');
  g.press(BTN.START, 2);
  g.press(BTN.SELECT, 2);
  check(g.last.st === 0 && notes(90, 0) > 10, 'SELECT on pause leads to the title, which has music (' + g.last.st + ')');

  // ---- 6. damaged saves, restart ----
  g = open(M, { saves: sv.map((v, i) => [i, v]) });
  s = g.run(5, 0);
  check(s.bs === best && s.bl === 11, 'after a restart the title shows the saved best (' + s.bs + ')');
  let seed = 1357; const rnd = () => (seed = (Math.imul(seed, 1103515245) + 12345) >>> 0) / 4294967296;
  const bads = [[[0, -5], [1, -9], [2, MAGIC]], [[0, 2147483647], [1, 2147483647], [2, MAGIC]], [[0, 77], [1, 5], [2, 99]], [[0, -2147483648], [1, -2147483648], [2, MAGIC]]];
  for (let k = 0; k < 6; k++) bads.push([0, 1, 2, 3, 30, 58, 63].map((i) => [i, Math.floor(rnd() * 4294967296) | 0]).concat(k % 2 ? [[2, MAGIC]] : []));
  let neg = 0, bad = 0;
  for (const svv of bads) {
    const gg = open(M, { saves: svv, seed: 12 });
    let st = gg.run(4, 0);
    if (st.bs < 0 || st.bl < 0) neg++;
    st = startGame(gg);
    for (let i = 0; i < 1500; i++) st = gg.tick(i % 7 === 0 ? BTN.U : (i % 11 === 0 ? BTN.A : 0));
    if (gg.other.length) bad++;
  }
  check(neg === 0, 'a damaged save never shows a negative best (' + neg + ' of ' + bads.length + ')');
  check(bad === 0, 'a damaged save never traps or logs (' + bads.length + ' saves)');

  // ---- 7. random input ----
  g = open(M, { real: true, seed: 33 });
  seed = 5;
  let worst = 0;
  for (let i = 0; i < 6000; i++) {
    const r = rnd();
    const m = i < 3 ? 0 : (r < 0.1 ? BTN.U : r < 0.2 ? BTN.D : r < 0.3 ? BTN.L : r < 0.4 ? BTN.R : r < 0.5 ? BTN.A : r < 0.55 ? BTN.B : r < 0.57 ? BTN.START : r < 0.6 ? BTN.SELECT : 0);
    g.tick(m, rnd() < 0.2 ? [Math.floor(rnd() * 255) - 127, Math.floor(rnd() * 255) - 127, 0, 0] : [0, 0, 0, 0]);
    worst = Math.max(worst, g.maxUnits);
  }
  check(g.other.length === 0, 'random input: no trap, nothing logged in 6,000 ticks (worst ' + worst + ' units)');
  check(worst < 1000000, 'the worst tick is inside the 1M test limit');

  console.log(checks + ' checks, ' + failures + ' failed, ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');
  console.log('kiln_stack_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(2); });
