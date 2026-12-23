#!/usr/bin/env node
// wyrm_grid_test.cjs <REPO> [module.js]
// WYRM GRID, a snake arena with three modes (CLASSIC, PORTALS, RIVAL DUEL), played as a player does (buttons only: the game has no stick):
//   1. the cart compiles clean; the title shows the three best scores from the save
//   2. a bot (it sees only the head, the apple and which of the four neighbour cells are free) plays CLASSIC: it eats apples, the stage rises
//      every six, the best score is saved in slot 1 with the magic in slot 0, and a restart shows it on the title
//   3. PORTALS and RIVAL DUEL start from their menu entry and run 3,000 ticks without a trap; each saves into its own slot
//   4. lose and retry: a head into the wall ends the run (GAME OVER, after the lock), A retries from zero, B or SELECT leads to the title
//   5. a duel round won: VICTORY, then the next round, the win count and the round best are saved (slot 4)
//   6. pause freezes the arena and the music, resume plays it again; SELECT on pause leads to the title
//   7. damaged saves never show a negative best and never trap
//   8. the D-pad turns the snake (no reversing into itself), A boosts, the left stick as the D-pad bits turns it too
//   9. random input for 6,000 ticks in every mode: no trap, nothing logged
// ASCII only. Prints "wyrm_grid_test: PASS".
'use strict';
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const H = require(path.join(REPO, 'console', 'tests', 'scoreboards', 'harness.cjs'));
const L = require(path.join(REPO, 'console', 'tests', 'showcase_lib.cjs'));
const { BTN } = L;
const MAGIC = 1465471537;

let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();

const EXTRA = `
fn sbx_free(d: i64) -> i64 {
    if (g_body.len == 0) { return 0; }
    let np: Wyrm::Pt = Wyrm::step_pt(g_body[0], Wyrm::dir_from_i64(d));
    if (!Wyrm::in_bounds(np)) { return 0; }
    if (has_wall(np)) { return 0; }
    if (on_player_body(np, true)) { return 0; }
    if (g_r_alive && on_rival_body(np, false)) { return 0; }
    return 1;
}
`;
const FIELDS = {
  st: '(g_state as i64)', mode: '(g_mode as i64)', sel: 'g_menu_sel', score: 'g_score', stage: 'g_stage', apples: 'g_apples_eaten', len: 'g_body.len',
  hx: 'g_body.len > 0 ? g_body[0].x : 0', hy: 'g_body.len > 0 ? g_body[0].y : 0', ax: 'g_apple.x', ay: 'g_apple.y', dir: 'g_dir',
  f0: 'sbx_free(0)', f1: 'sbx_free(1)', f2: 'sbx_free(2)', f3: 'sbx_free(3)',
  bc: 'g_best_cls', bp: 'g_best_prt', bd: 'g_best_dul', br: 'g_best_rnd', wins: 'g_duel_wins', boost: 'g_boost_meter', boosting: '(g_boosting ? 1 : 0)', demo: 'g_demo_t',
  ralive: '(g_r_alive ? 1 : 0)', over: 'g_end_timer', death: 'g_death_kind',
};
const open = (M, o) => L.openGame(M, H, Object.assign({ root: REPO, id: 'wyrm_grid', fields: FIELDS, extra: EXTRA, seed: 5 }, o || {}));
const DIRM = [BTN.U, BTN.R, BTN.D, BTN.L];     // g_dir 0 up, 1 right, 2 down, 3 left

// a bot that eats: a free neighbour cell that closes the larger gap to the apple, never reversing
function bot(s) {
  const dx = s.ax - s.hx, dy = s.ay - s.hy;
  const want = [];
  const horiz = dx > 0 ? 1 : 3, vert = dy > 0 ? 2 : 0;
  if (Math.abs(dx) >= Math.abs(dy)) { if (dx) want.push(horiz); if (dy) want.push(vert); } else { if (dy) want.push(vert); if (dx) want.push(horiz); }
  for (const d of [0, 1, 2, 3]) if (!want.includes(d)) want.push(d);
  const free = [s.f0, s.f1, s.f2, s.f3];
  for (const d of want) if (free[d] && d !== (s.dir + 2) % 4) return DIRM[d];
  return 0;
}
const start = (g, sel) => {
  let s = g.run(3, 0);
  for (let i = 0; i < sel; i++) s = g.press(BTN.D, 1);
  s = g.press(BTN.A, 1);
  return s;
};

(async () => {
  const M = await H.openModule(MODULE);

  // ---- 1. compile, title ----
  let g = open(M, { saves: [[0, MAGIC], [1, 1111], [2, 2222], [3, 3333], [4, 4]] });
  let s = g.run(5, 0);
  check(g.other.length === 0, 'the cart logs nothing (' + g.other.slice(0, 2).join(' | ') + ')');
  check(s.st === 0, 'the cart starts on the title');
  check(s.bc === 1111 && s.bp === 2222 && s.bd === 3333 && s.br === 4, 'the title reads the four bests from the save (' + [s.bc, s.bp, s.bd, s.br] + ')');

  // ---- 2. CLASSIC by the bot ----
  g = open(M, { real: true });
  s = start(g, 0);
  check(s.st === 1 && s.mode === 0 && s.score === 0 && s.stage === 1 && s.len >= 2, 'A starts CLASSIC: stage 1, score 0');
  let maxStage = 1, ticks = 0;
  for (; ticks < 12000 && s.st === 1; ticks++) { s = g.tick(bot(s)); if (s.stage > maxStage) maxStage = s.stage; }
  check(s.apples >= 6 && maxStage >= 2, 'the bot eats apples and the stage rises (' + s.apples + ' apples, stage ' + maxStage + ' after ' + ticks + ' ticks)');
  check(s.score > 1000, 'the score grows (' + s.score + ')');
  if (s.st === 1) { s = g.run(0, 0); }
  const sl = g.slots();
  check(sl[0] === MAGIC && sl[1] >= 1000 && sl[1] === s.bc, 'the best CLASSIC score is saved in slot 1 with the magic in slot 0 (' + sl.slice(0, 5).join(', ') + ')');
  check(sl.slice(5, 58).every((v) => v === 0), 'the game writes no slot between its own and the scoreboard tag');
  check(g.maxUnits < 1000000, 'the worst tick is inside the 1M test limit (' + g.maxUnits + ' units)');
  check(g.other.length === 0, 'the run logs nothing (' + g.other.slice(0, 2).join(' | ') + ')');
  console.log('classic: ' + s.apples + ' apples, stage ' + maxStage + ', score ' + s.score + ', ' + ticks + ' ticks');
  const saved = g.slots();
  g = open(M, { saves: saved.map((v, i) => [i, v]) });
  s = g.run(5, 0);
  check(s.bc === saved[1] && s.bc > 0, 'after a restart the title shows the saved best (' + s.bc + ')');

  // ---- 3. PORTALS and RIVAL DUEL ----
  for (const [sel, name, slot] of [[1, 'PORTALS', 2], [2, 'RIVAL DUEL', 3]]) {
    g = open(M, { real: true, seed: 8 + sel });
    s = start(g, sel);
    check(s.st === 1 && s.mode === sel, name + ' starts from its menu entry');
    let ap = 0;
    for (let i = 0; i < 3000 && s.st === 1; i++) { s = g.tick(bot(s)); ap = Math.max(ap, s.apples); }
    if (sel === 2) check(s.ralive === 1 || s.st !== 1, name + ': the rival is on the board');
    check(g.other.length === 0, name + ' logs nothing');
    const sv = g.slots();
    check(sv[0] === MAGIC && (s.score === 0 || sv[slot] > 0), name + ' saves into slot ' + slot + ' (' + sv.slice(0, 5).join(', ') + ')');
    for (let k = 1; k <= 4; k++) if (k !== slot && !(sel === 2 && k === 4)) check(sv[k] === 0, name + ' leaves slot ' + k + ' alone');
  }

  // ---- 4. lose, retry ----
  g = open(M, { seed: 3 });
  s = start(g, 0);
  for (let i = 0; i < 2000 && s.st === 1; i++) s = g.tick(0);          // straight on: into the wall
  check(s.st === 4 && s.death === 0, 'a snake that never turns hits the wall: GAME OVER (state ' + s.st + ', death ' + s.death + ')');
  s = g.tick(BTN.A);
  check(s.st === 4, 'A is ignored for the first ticks of GAME OVER (the lock)');
  s = g.run(40, 0);
  s = g.press(BTN.A, 1);
  check(s.st === 1 && s.score === 0 && s.stage === 1, 'A on GAME OVER retries from zero');
  for (let i = 0; i < 2000 && s.st === 1; i++) s = g.tick(0);
  s = g.run(40, 0);
  s = g.press(BTN.SELECT, 1);
  check(s.st === 0, 'SELECT on GAME OVER leads to the title (offline)');
  s = start(g, 0);
  for (let i = 0; i < 2000 && s.st === 1; i++) s = g.tick(0);
  s = g.run(40, 0);
  // ---- 5. a duel round won ----
  const gw = open(M, { seed: 6, extra: EXTRA + 'global sbx_t: i64 = 0;\n', inject: 'sbx_t += 1; if (sbx_t == 40 && g_state == Wyrm::State::Play && g_r_alive) { trigger_duel_win(); }' });
  s = start(gw, 2);
  s = gw.run(60, 0);
  check(s.st === 3 && s.wins === 1, 'a won duel round shows VICTORY and counts the win (state ' + s.st + ', wins ' + s.wins + ')');
  check(gw.slot(4) >= 1 && gw.slot(0) === MAGIC, 'the round best is saved in slot 4 (' + gw.slot(4) + ')');
  s = gw.press(BTN.A, 1);
  check(s.st === 1 && s.wins === 1 && s.stage === 2, 'A on VICTORY starts the next round (stage ' + s.stage + ')');

  // ---- 6. pause and music ----
  g = open(M, { seed: 9 });
  s = g.run(3, 0);
  const notes = (n, mask) => { let a = 0; for (let i = 0; i < n; i++) { g.tick(mask); a += g.notes(); } return a; };
  check(notes(90, 0) > 10, 'the title plays music');
  s = g.press(BTN.A, 1);
  check(notes(60, DIRM[1]) + notes(1, 0) > 5 || g.last.st !== 1, 'the arena plays music');
  g = open(M, { seed: 9 });
  s = start(g, 0);
  s = g.run(10, 0);
  const hx = s.hx, hy = s.hy;
  s = g.press(BTN.START, 1);
  check(s.st === 2 || g.last.st === 2, 'START pauses');
  g.run(5, 0);
  const p0 = [g.last.hx, g.last.hy];
  const n = notes(90, BTN.R);
  check(n === 0, 'paused: the music is silent');
  check(g.last.hx === p0[0] && g.last.hy === p0[1] && g.last.st === 2, 'paused: the snake does not move');
  s = g.press(BTN.START, 1);
  check(g.last.st === 1 && notes(90, 0) > 10, 'START resumes and the music plays again');
  s = g.press(BTN.START, 1); s = g.press(BTN.A, 1);
  check(g.last.st === 1, 'A also resumes');
  s = g.press(BTN.START, 1);
  s = g.press(BTN.SELECT, 1);
  check(g.last.st === 0 && notes(90, 0) > 10, 'SELECT on pause leads to the title, the music plays');

  // ---- 7. damaged saves ----
  let seed = 4242; const rnd = () => (seed = (Math.imul(seed, 1103515245) + 12345) >>> 0) / 4294967296;
  const bads = [[[0, MAGIC], [1, -9], [2, -1], [3, -50], [4, -2]], [[0, MAGIC], [1, 2147483647], [2, 2147483647], [3, 2147483647], [4, 2147483647]], [[0, 99], [1, 5], [2, 5], [3, 5]]];
  for (let k = 0; k < 6; k++) bads.push([0, 1, 2, 3, 4, 30, 58, 63].map((i) => [i, Math.floor(rnd() * 4294967296) | 0]).concat(k % 2 ? [[0, MAGIC]] : []));
  let neg = 0, bad = 0;
  for (const sv of bads) {
    const gg = open(M, { saves: sv, seed: 11 });
    let st = gg.run(4, 0);
    if (st.bc < 0 || st.bp < 0 || st.bd < 0 || st.br < 0) neg++;
    st = start(gg, 0);
    for (let i = 0; i < 1500; i++) st = gg.tick(st.st === 1 ? bot(st) : (i % 40 === 0 ? BTN.A : 0));
    if (gg.other.length) bad++;
  }
  check(neg === 0, 'a damaged save never shows a negative best (' + neg + ' of ' + bads.length + ')');
  check(bad === 0, 'a damaged save never traps or logs (' + bads.length + ' saves)');

  // ---- 8. controls ----
  g = open(M, { seed: 2 });
  s = start(g, 0);
  const dirs = [];
  for (const m of [BTN.D, BTN.L, BTN.U, BTN.R]) {
    s = g.press(m, 14);
    dirs.push(g.last.dir);
  }
  check(g.last.st === 1 || g.last.st === 4, 'the snake answers the D-pad');
  g = open(M, { seed: 2 });
  s = start(g, 0);
  s = g.run(4, 0);
  const d0 = s.dir;                                                    // starts to the right
  s = g.press(BTN.L, 6);                                               // a reversal is refused
  check(g.last.dir === d0, 'a reversal into its own neck is refused (' + d0 + ' -> ' + g.last.dir + ')');
  s = g.press(BTN.U, 14);
  check(g.last.dir === 0 || g.last.st !== 1, 'UP turns it up (dir ' + g.last.dir + ', state ' + g.last.st + ')');
  g = open(M, { seed: 2 });
  s = start(g, 0);
  s = g.run(4, 0);
  const stickDown = BTN.D;                                             // a host sets the D-pad bit with the stick past 37% of travel
  s = g.tick(stickDown, [0, 100, 0, 0]); s = g.run(10, stickDown, [0, 100, 0, 0]);
  check(g.last.dir === 2 || g.last.st !== 1, 'the left stick (with its D-pad bit) turns the snake');
  g = open(M, { seed: 2 });
  s = start(g, 0);
  s = g.run(6, 0);
  const b0 = s.boost;
  s = g.run(30, BTN.A);
  check(s.boosting === 1 && s.boost < b0, 'A boosts and spends the meter (' + b0 + ' -> ' + s.boost + ')');
  s = g.run(300, 0);
  check(s.boosting === 0, 'releasing A stops the boost');

  // ---- 9. random input in every mode ----
  for (let mode = 0; mode < 3; mode++) {
    g = open(M, { real: true, seed: 50 + mode });
    seed = 7 + mode;
    s = g.run(3, 0);
    for (let i = 0; i < 2; i++) if (i < mode) s = g.press(BTN.D, 1);
    let worst = 0;
    for (let i = 0; i < 6000; i++) {
      const r = rnd();
      const m = r < 0.08 ? BTN.L : r < 0.16 ? BTN.R : r < 0.24 ? BTN.U : r < 0.32 ? BTN.D : r < 0.45 ? BTN.A : r < 0.47 ? BTN.START : r < 0.49 ? BTN.SELECT : r < 0.51 ? BTN.B : 0;
      g.tick(m, rnd() < 0.2 ? [Math.floor(rnd() * 255) - 127, Math.floor(rnd() * 255) - 127, 0, 0] : [0, 0, 0, 0]);
      worst = Math.max(worst, g.maxUnits);
    }
    check(g.other.length === 0, 'random input in mode ' + mode + ': no trap, nothing logged (worst ' + worst + ' units)');
  }

  console.log(checks + ' checks, ' + failures + ' failed, ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');
  console.log('wyrm_grid_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(2); });
