#!/usr/bin/env node
// prism_break_test.cjs <REPO> [module.js]
// PRISM BREAK, a brick breaker with six stages and a boss, played as a player does (buttons and sticks only):
//   1. the cart compiles clean and starts on the title with its best score from the save
//   2. a paddle-following bot plays NEW GAME through all six stages and beats the boss (Victory), at the real tick limit; the stages
//      advance one by one, the best score and the best stage are saved, and a restart shows them on the title
//   3. a ball caught dead centre does not bounce straight up and down for ever (the bot that tracks the ball exactly still clears stage 1)
//   4. lose a life, lose the game, retry: the score and lives start over
//   5. pause freezes the field and the music, resume starts the music again; SELECT mutes and unmutes the music
//   6. damaged saves (wrong magic, negative or huge numbers, random slots) start a clean game and never trap
//   7. controls: the D-pad alone, the left stick alone, A and B launch the ball, START pauses
//   8. random input for 6,000 ticks: no trap, no log output
// ASCII only. Prints "prism_break_test: PASS".
'use strict';
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const H = require(path.join(REPO, 'console', 'tests', 'scoreboards', 'harness.cjs'));
const L = require(path.join(REPO, 'console', 'tests', 'showcase_lib.cjs'));
const { BTN } = L;
const MAGIC = 0x5052534D;

let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();

const FIELDS = {
  mode: 'g_mode', stage: 'g_stage', lives: 'g_lives', score: 'g_score', left: 'g_bricks_left', pad: 'g_pad_x / 256', best: 'g_best', bstage: 'g_best_stage',
  nb: 'g_balls.len', bx: 'g_balls.len > 0 ? g_balls[0].x / 256 : 0', by: 'g_balls.len > 0 ? g_balls[0].y / 256 : 0',
  stuck: 'g_balls.len > 0 ? (g_balls[0].stuck as i64) : 0', boss: 'g_boss.active as i64', bhp: 'g_boss.hp as i64', muted: 'g_music_muted', combo: 'g_combo',
};
const open = (M, o) => L.openGame(M, H, Object.assign({ root: REPO, id: 'prism_break', fields: FIELDS, seed: 3 }, o || {}));

// the bot: follow the ball (the first, which is the lowest while it falls), aiming a little to one side so the angle changes
function botMask(s, i, offset) {
  let m = 0;
  if (s.mode === 1) {
    const tx = (s.nb > 0 ? s.bx : 80) + offset(i);
    const d = tx - s.pad;
    if (d > 2) m |= BTN.R; else if (d < -2) m |= BTN.L;
    if (s.stuck) m |= (i & 1) ? BTN.A : 0;
  } else if (s.mode === 2) m = (i % 20 === 0) ? BTN.A : 0;
  return m;
}

(async () => {
  const M = await H.openModule(MODULE);

  // ---- 1. compile, title ----
  let g = open(M, { saves: [[0, 12345], [1, 4], [2, MAGIC]] });
  let s = g.run(5, 0);
  check(g.other.length === 0, 'the cart logs nothing (' + g.other.slice(0, 2).join(' | ') + ')');
  check(s.mode === 0, 'the cart starts on the title');
  check(s.best === 12345 && s.bstage === 4, 'the title reads the best score and stage from the save (' + s.best + ', ' + s.bstage + ')');

  // ---- 2. the whole game by the bot ----
  g = open(M, { real: true });
  s = g.run(3, 0);
  s = g.press(BTN.A, 2);
  check(s.mode === 1 && s.stage === 1 && s.lives === 3 && s.score === 0, 'A on the title starts stage 1 with 3 lives');
  const stagesSeen = [];
  let victoryAt = -1, bossSeen = false, bossHpMax = 0, minLives = 9;
  for (let i = 0; i < 90000; i++) {
    s = g.tick(botMask(s, i, (k) => 9 * Math.sin(k / 37)));
    if (stagesSeen[stagesSeen.length - 1] !== s.stage) stagesSeen.push(s.stage);
    if (s.boss) { bossSeen = true; bossHpMax = Math.max(bossHpMax, s.bhp); }
    minLives = Math.min(minLives, s.lives);
    if (s.mode === 5) { victoryAt = i; break; }
    if (s.mode === 4) break;
  }
  check(victoryAt > 0, 'the bot reaches Victory (stages seen ' + stagesSeen.join(',') + ', ' + victoryAt + ' ticks)');
  check(stagesSeen.join(',') === '1,2,3,4,5,6', 'the stages advance one by one');
  check(bossSeen && bossHpMax > 6, 'stage 6 holds the boss (hp ' + bossHpMax + ')');
  check(s.boss === 0 && s.left === 0, 'the boss is down and the field is clear at Victory');
  check(g.maxUnits < 1000000, 'the worst tick is inside the 1M test limit (' + g.maxUnits + ' units)');
  check(g.other.length === 0, 'the whole run logs nothing (' + g.other.slice(0, 3).join(' | ') + ')');
  const sl = g.slots();
  check(sl[0] === s.best && sl[0] >= s.score && sl[1] === 6 && sl[2] === MAGIC, 'the best score and stage 6 are saved (' + sl.slice(0, 3).join(', ') + ')');
  check(sl.slice(3, 58).every((v) => v === 0), 'the game writes no other slot below the scoreboard tag');
  const best = sl[0];
  console.log('run: Victory after ' + victoryAt + ' ticks, score ' + s.score + ', lives left ' + s.lives + ' (fewest ' + minLives + ')');
  // victory screen: A starts a new game, the score restarts, the best is kept
  s = g.run(20, 0);
  s = g.press(BTN.A, 2);
  check(s.mode === 1 && s.stage === 1 && s.score === 0 && s.best === best, 'A on the Victory screen starts a new game; the best stays');
  // restart: a new session with the saved slots
  const saved = g.slots();
  g = open(M, { saves: saved.map((v, i) => [i, v]) });
  s = g.run(5, 0);
  check(s.best === best && s.bstage === 6, 'after a restart the title shows the saved best (' + s.best + ') and stage');

  // ---- 3. a ball caught dead centre ----
  g = open(M, { seed: 5 });
  s = g.run(3, 0); s = g.press(BTN.A, 2);
  let cleared = -1;
  for (let i = 0; i < 40000; i++) {
    s = g.tick(botMask(s, i, () => 0));
    if (s.stage === 2) { cleared = i; break; }
    if (s.mode === 4) break;
  }
  check(cleared > 0, 'a bot that keeps the ball dead centre on the paddle still clears stage 1 (' + cleared + ' ticks, mode ' + s.mode + ')');

  // ---- 4. lose, retry ----
  // the paddle held in the corner: the ball falls past it, three times
  g = open(M, { seed: 7 });
  s = g.run(3, 0); s = g.press(BTN.A, 2);
  for (let i = 0; i < 6000 && s.mode === 1; i++) s = g.tick((i % 2 ? BTN.A : 0) | BTN.R);
  check(s.mode === 4 && s.lives <= 0, 'a paddle held in the corner loses all three lives: GAME OVER (mode ' + s.mode + ', lives ' + s.lives + ')');
  const lostScore = s.score;
  const slotsAfterLoss = g.slots();
  check(slotsAfterLoss[0] === Math.max(lostScore, s.best) && slotsAfterLoss[2] === MAGIC, 'the game over saves the best score (' + slotsAfterLoss[0] + ')');
  s = g.run(30, 0);
  s = g.press(BTN.A, 2);
  check(s.mode === 1 && s.score === 0 && s.lives === 3 && s.stage === 1, 'A on GAME OVER retries with 3 lives and score 0');

  // ---- 5. pause and mute ----
  g = open(M, { seed: 9 });
  s = g.run(3, 0);
  const sumNotes = (n, mask) => { let a = 0; for (let i = 0; i < n; i++) { g.tick(mask); a += g.notes(); } return a; };
  check(sumNotes(90, 0) > 10, 'the title plays music');
  s = g.press(BTN.A, 2);
  check(sumNotes(90, 0) > 10, 'the game plays music');
  s = g.run(30, BTN.R);
  s = g.tick(BTN.START); g.tick(0);
  check(g.last.mode === 3, 'START pauses (mode ' + g.last.mode + ')');
  g.run(5, 0);
  const p0 = g.last.pad, b0 = g.last.by;
  g.run(60, BTN.L);
  check(g.last.pad === p0 && g.last.by === b0, 'paused: neither the paddle nor the ball moves (' + p0 + ', ' + b0 + ')');
  check(sumNotes(60, 0) === 0, 'paused: the music is silent');
  s = g.tick(BTN.START); g.tick(0);
  check(g.last.mode === 1, 'START resumes');
  check(sumNotes(90, 0) > 10, 'resumed: the music plays again');
  s = g.tick(BTN.SELECT); g.tick(0);
  check(g.last.muted === 1 && sumNotes(60, 0) === 0, 'SELECT mutes the music');
  s = g.tick(BTN.START); g.tick(0);
  check(g.last.mode === 3 && sumNotes(60, 0) === 0, 'muted and paused: silent');
  s = g.tick(BTN.START); g.tick(0);
  check(g.last.mode === 1 && sumNotes(60, 0) === 0, 'resumed while muted: still silent');
  s = g.tick(BTN.SELECT); g.tick(0);
  check(g.last.muted === 0 && sumNotes(90, 0) > 10, 'SELECT unmutes: the music plays again');
  s = g.tick(BTN.START); g.tick(0);
  s = g.tick(BTN.SELECT); g.tick(0);
  const pausedMuted = sumNotes(40, 0);
  s = g.tick(BTN.SELECT); g.tick(0);
  check(pausedMuted === 0 && sumNotes(60, 0) === 0, 'paused: SELECT mutes and unmutes without waking the music');
  g.tick(BTN.START); g.tick(0);
  check(sumNotes(90, 0) > 10, 'resume after the mute toggles on pause: the music plays');
  // pause can start a new game by B
  s = g.tick(BTN.START); g.tick(0);
  s = g.tick(BTN.B); g.tick(0);
  check(g.last.mode === 1 && g.last.score === 0 && g.last.stage === 1, 'paused: B restarts the game');

  // ---- 6. damaged saves ----
  const bads = [
    [[0, -5000], [1, -3], [2, MAGIC]], [[0, 2147483647], [1, 2147483647], [2, MAGIC]], [[0, 77], [1, 5], [2, 12345]],
    [[0, 5], [1, 0], [2, MAGIC]], [[0, 7], [1, 99], [2, MAGIC]],
  ];
  let seed = 12345; const rnd = () => (seed = (Math.imul(seed, 1103515245) + 12345) >>> 0) / 4294967296;
  for (let k = 0; k < 6; k++) bads.push([0, 1, 2, 3, 20, 40, 58, 63].map((i) => [i, Math.floor(rnd() * 4294967296) | 0]).concat([[2, rnd() < 0.5 ? MAGIC : 0]]));
  let bad = 0, neg = 0;
  for (const sv of bads) {
    const gg = open(M, { saves: sv, seed: 21 });
    let st = gg.run(4, 0);
    if (st.best < 0 || st.bstage < 1) neg++;
    st = gg.press(BTN.A, 2);
    for (let i = 0; i < 900; i++) st = gg.tick(botMask(st, i, (k) => 9 * Math.sin(k / 37)));
    if (gg.other.length) bad++;
  }
  check(neg === 0, 'a damaged save never shows a negative best score or a stage below 1 (' + neg + ' of ' + bads.length + ')');
  check(bad === 0, 'a damaged save never traps or logs (' + bads.length + ' saves, 900 ticks each)');
  // a wrong magic number starts from zero
  g = open(M, { saves: [[0, 777], [1, 5], [2, 1]] });
  s = g.run(4, 0);
  check(s.best === 0 && s.bstage === 1, 'a save with the wrong magic number is ignored');

  // ---- 7. controls ----
  g = open(M, { seed: 4 });
  s = g.run(3, 0); s = g.press(BTN.A, 2);
  s = g.tick(BTN.START); g.tick(0); s = g.tick(BTN.START); g.tick(0);
  s = g.run(5, 0);
  let p = s.pad;
  s = g.run(30, BTN.L);
  check(s.pad < p - 20, 'the D-pad LEFT moves the paddle (' + p + ' -> ' + s.pad + ')');
  p = s.pad; s = g.run(30, BTN.R);
  check(s.pad > p + 20, 'the D-pad RIGHT moves the paddle');
  p = s.pad; s = g.run(30, 0, [100, 0, 0, 0]);
  check(s.pad > p + 20, 'the left stick right moves the paddle (' + p + ' -> ' + s.pad + ')');
  p = s.pad; s = g.run(30, 0, [-100, 0, 0, 0]);
  check(s.pad < p - 20, 'the left stick left moves the paddle');
  p = s.pad; s = g.run(30, BTN.L, [60, 0, 0, 0]);
  check(s.pad > p, 'with a stick on, the stick leads (the D-pad is the fallback)');
  s = g.run(60, 0);
  g = open(M, { seed: 4 });
  s = g.run(3, 0); s = g.press(BTN.A, 2);
  check(s.stuck === 1, 'a new ball sits on the paddle');
  s = g.press(BTN.B, 1);
  check(s.stuck === 0, 'B launches the ball');
  g = open(M, { seed: 4 });
  s = g.run(3, 0); s = g.press(BTN.START, 2);
  check(s.mode === 1, 'START on the title starts the game');

  // ---- 8. random input ----
  g = open(M, { real: true, seed: 31 });
  seed = 99;
  let worst = 0;
  for (let i = 0; i < 6000; i++) {
    const r = rnd();
    const mask = i < 3 ? 0 : (r < 0.2 ? (BTN.L | BTN.A) : r < 0.4 ? BTN.R : r < 0.45 ? BTN.B : r < 0.46 ? BTN.START : r < 0.47 ? BTN.SELECT : r < 0.6 ? BTN.A : 0);
    const ax = rnd() < 0.3 ? [Math.floor(rnd() * 255) - 127, Math.floor(rnd() * 255) - 127, 0, 0] : [0, 0, 0, 0];
    g.tick(mask, ax);
    worst = Math.max(worst, g.maxUnits);
  }
  check(g.other.length === 0, 'random input: nothing logged, no trap in 6,000 ticks (worst ' + worst + ' units)');

  console.log(checks + ' checks, ' + failures + ' failed, ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');
  console.log('prism_break_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(2); });
