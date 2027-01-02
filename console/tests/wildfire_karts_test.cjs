#!/usr/bin/env node
// wildfire_karts_test.cjs <REPO> [module.js]
// WILDFIRE KARTS, the test set:
//   1. the cart compiles clean, the entry is cheap, the title shows, the cart never writes the harness slots
//   2. a bot drives a whole cup by buttons (title, driver, four races, result and cup tables, podium, why, title) on fixed seeds; the save holds the cup
//   3. the same driver alone on each track, once drifting amber and red boards, once braking instead: drifting wins by at least 15 s over the four tracks,
//      and the times are the model's (docs/planning/wildfire_karts/race_model.cjs) to the tick. CONTROL: with the drift's push set to 0 the lead is only
//      about 6 s, so the same check must fail (it is run and must fail)
//   4. the cart's step equals the model's: 2,000 ticks of one fixed list of inputs on every track, every field the same at every tick
//   5. every hit had its warning: a fireball of a rival never reaches the player with fewer than 90 ticks of warning; fire never burns without its
//      45 ticks of glow
//   6. leave and go on: a cup broken off in a race keeps its points, the next race and the ticks already driven; the new cup asks first
//   7. random buttons for a long time from a fresh and a damaged save: no trap, an empty log
//   8. a save with a right checksum and wrong fields (a cup under way with race 0 or driver 8, an order that names a driver twice) never traps
//      and never leaves a kart standing; a cup time past 99999 ticks stays 99999 (it does not become 0, the best time there is)
//   9. the best lap is the best of all three laps, the last one too
// WK_SRC=<file> runs the set against another copy of the cart (a control: the checks of 8 and 9 fail on the cart before its repair).
// ASCII only. Prints "wildfire_karts_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const lib = require(path.join(__dirname, 'wildfire_karts_bots', 'lib.cjs'));
const model = require(path.join(REPO, 'docs', 'planning', 'wildfire_karts', 'race_model.cjs'));
const { A, B, L, R, U, D, ST } = lib;

const WANT = (process.env.WK_ONLY || '').split(',').filter(Boolean);
const want = (n) => WANT.length === 0 || WANT.includes(n);   // WK_ONLY=leave,warn runs only those sections (for a quick look at one repair)
let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();
const RAW = require('./cart_text.cjs').readCartFile(process.env.WK_SRC || path.join(REPO, 'console', 'carts', 'wildfire_karts.ember'));
const SRC = lib.instrument(RAW);
const M_TITLE = 0, M_DRIVER = 1, M_NEXT = 2, M_RACE = 3, M_RESULT = 4, M_FLAMES = 5, M_CUP = 6, M_PODIUM = 7, M_WHY = 8, M_ENDING = 9, M_RECORDS = 10, M_HOW = 11, M_ASK = 12;
const maskOf = (inp) => (inp.dir < 0 ? L : inp.dir > 0 ? R : 0) | (inp.drift ? B : 0) | (inp.brake ? D : 0);
const sumCheck = (v) => { let h = 7771n; for (let i = 0; i < 44; i++) h = ((h ^ BigInt(v[i] & 0x7fffffff)) * 16777619n) & 0x7fffffffn; return Number(h); };
// the model's driver as the player's hands: from the state dump to the buttons
function brainMask(brain, trk, s, tick) {
  const inp = brain({ x: s.me.x, z: s.me.z, spd: s.me.spd, dr: s.me.dr, boost: s.me.boost }, trk, model.N.TOP);
  return maskOf(inp) | (s.me.item > 0 && tick % 20 === 5 ? A : 0);
}

(async () => {
  const M = await require(MODULE)();
  const S = new lib.Sess(M);

  // ---- 1. compile, entry, title
  S.start(SRC, { saves: [] });
  check(S.other.length === 0, 'the cart loads and the log is empty (' + S.other.slice(0, 2).join(' | ') + ')');
  check(S.entryUnits < 200000, 'the entry costs ' + S.entryUnits + ' units');
  let s = S.st(0);
  check(s.mode === M_TITLE, 'the cart starts on the title');
  for (let i = 0; i < 30; i++) s = S.st(0);
  check(S.slot(54) === 0 && S.slot(55) === 0 && S.slot(56) === 0 && S.slot(57) === 0, 'the cart never writes the harness slots');
  check(S.slot(44) === 0, 'a fresh cart writes nothing until something happens');

  // the rules of the package: tracks.ember is the model's output, nothing lights a plane in a race, colour 15 is Romi's alone
  const gen = require('child_process').execFileSync(process.execPath, [path.join(REPO, 'docs', 'planning', 'wildfire_karts', 'race_model.cjs'), 'data'], { encoding: 'utf8' });
  check(gen === fs.readFileSync(path.join(REPO, 'console', 'carts', 'wildfire_karts', 'tracks.ember'), 'utf8'), 'tracks.ember is exactly the output of race_model.cjs data');
  check(!/\blight\(/.test(RAW) && !/\bshader\b/.test(RAW.replace(/\/\/[^\n]*/g, '')), 'no light plane and no shader in the game');
  check(!/\bcolor\(15\)|\bcls\(15\)|pal\([0-9]+, 15\)/.test(RAW.replace(/\/\/[^\n]*/g, '')), 'colour 15 is never set by hand (it is Romi\'s, through the driver table)');

  if (want('cup')) {
  // ---- 2. a whole cup by buttons
  S.start(SRC, { saves: [] });
  S.op(12, 1);                                          // from here the races run without drawing (the screens between them are drawn)
  const seen = new Set();
  let ticks = 0, rtick = 0, lastMode = -1, worstUnits = 0;
  s = S.st(0);
  while (ticks < 150000) {
    ticks++;
    let mask = 0;
    if (s.mode === M_RACE) {
      if (s.rs === 0) mask = s.pre >= 168 ? B : 0;       // the push at the start: B as the lamps go green
      else mask = brainMask(model.STYLES['drift 2+3, brake zigzag'], model.BUILT[s.cupRace >= 0 && s.cup ? s.cupRace : 0], s, rtick++);
    } else if (ticks % 12 === 0) mask = A;
    s = S.st(mask);
    worstUnits = Math.max(worstUnits, S.units[S.units.length - 1]);
    seen.add(s.mode);
    if (s.mode === M_TITLE && seen.has(M_PODIUM) && seen.has(M_WHY)) break;
  }
  const sl = S.slots();
  check(s.mode === M_TITLE && [M_DRIVER, M_NEXT, M_RACE, M_RESULT, M_CUP, M_PODIUM, M_WHY].every((m) => seen.has(m)), 'the bot goes from the title to the podium, the page that says why and back (' + [...seen].join(',') + ' in ' + ticks + ' ticks)');
  check(S.other.length === 0, 'the cup logged nothing (' + S.other.slice(0, 2).join(' | ') + ')');
  check(worstUnits < 1000000, 'the worst tick of the cup, screens and race logic (races not drawn, see below) is ' + worstUnits + ' units, inside the limit of one million');
  check(sl[0] === 0x574B31 && sl[44] === sumCheck(sl), 'the save has its magic and its checksum');
  check(sl[5] === 0, 'no cup is under way when the fourth race is done');
  let pts = 0; for (let d = 0; d < 8; d++) pts += sl[6 + d];
  check(pts === 4 * 39, 'the cup gave out 4 x 39 points (' + pts + ')');
  for (let t = 0; t < 4; t++) check(sl[28 + t] > 3000 && sl[28 + t] < 20000 && sl[32 + t] > 1000 && sl[32 + t] < sl[28 + t], 'track ' + (t + 1) + ' has a best race and a best lap (' + sl[28 + t] + ', ' + sl[32 + t] + ')');
  check(sl[40] > 12000 && sl[42] >= 1 && sl[42] <= 8, 'the cup has its best time and place (' + sl[40] + ', ' + sl[42] + ')');
  for (let t = 0; t < 4; t++) check(sl[24 + t] !== 0, 'race ' + (t + 1) + ' of the cup is in the page that says why');
  console.log('cup: ' + ticks + ' ticks, place ' + sl[42] + ', best cup ' + (sl[40] / 60).toFixed(1) + ' s, flames ' + [36, 37, 38, 39].map((i) => sl[i]).join('/'));

  }
  if (want('drift')) {
  // ---- 3. drift against brake, alone on each track, and the control
  const solo = (style, ti, src) => {
    S.start(src || SRC, { saves: [] });
    let st = S.race(ti, 0, 1 | 8);
    const brain = model.STYLES[style], trk = model.BUILT[ti];
    for (let i = 0; i < 9000 && st.me.fin === 0; i++) st = S.st(maskOf(brain({ x: st.me.x, z: st.me.z, spd: st.me.spd, dr: st.me.dr, boost: st.me.boost }, trk, model.N.TOP)));
    return st.me.fin;
  };
  const CTL = lib.instrument(RAW.replace('const BOOST_T: i64[4] = [0, 32, 58, 92];', 'const BOOST_T: i64[4] = [0, 0, 0, 0];'));
  check(CTL !== SRC, 'the control source differs from the real one');
  const sum = { drift: 0, brake: 0, ctl: 0 };
  for (let ti = 0; ti < 4; ti++) {
    const d = solo('drift 2+3, brake zigzag', ti), b = solo('brake, good line', ti), c = solo('drift 2+3, brake zigzag', ti, CTL);
    check(d === model.solo(model.BUILT[ti], 'drift 2+3, brake zigzag').t, 'track ' + (ti + 1) + ': the cart drives the model\'s ' + d + ' ticks');
    sum.drift += d; sum.brake += b; sum.ctl += c;
  }
  const lead = (sum.brake - sum.drift) / 60, leadCtl = (sum.brake - sum.ctl) / 60;
  check(lead >= 15, 'drifting wins by at least 15 s over the four tracks (' + lead.toFixed(1) + ' s)');
  check(!(leadCtl >= 15), 'CONTROL: with the drift\'s push at 0 the lead is ' + leadCtl.toFixed(1) + ' s and the 15 s check fails, as it must');
  console.log('control: the check "drifting wins by at least 15 s" ' + (leadCtl >= 15 ? 'passed (it must not)' : 'FAILS on the control (lead ' + leadCtl.toFixed(1) + ' s), as it must'));
  console.log('drift ' + (sum.drift / 60).toFixed(1) + ' s, brakes ' + (sum.brake / 60).toFixed(1) + ' s, lead ' + lead.toFixed(1) + ' s; without the push ' + leadCtl.toFixed(1) + ' s');

  }
  if (want('step')) {
  // ---- 4. step equality
  let diffs = 0, tiersSeen = new Set(), stutters = 0;
  for (let ti = 0; ti < 4; ti++) {
    S.start(SRC, { saves: [] });
    let st = S.race(ti, 0, 1 | 8);
    const trk = model.BUILT[ti], k = model.newKart(0), brain = model.STYLES['drift everything'];
    let seed = 777 + ti; const rnd = () => { seed = (Math.imul(seed, 1103515245) + 12345) >>> 0; return seed >>> 8; };
    let inp = { dir: 0, drift: false, brake: false }, hold = 0;
    for (let i = 0; i < 2000; i++) {
      if (hold-- <= 0) { hold = 5 + rnd() % 35; }
      // half of the time the model's own driver steers (so sparks and pushes happen), half of the time a fixed list of random buttons
      inp = (i % 600) < 300 ? brain(k, trk, model.N.TOP) : (hold === 0 || i % 40 === 0 ? { dir: [-1, 0, 1][rnd() % 3], drift: rnd() % 10 < 4, brake: rnd() % 10 === 9 } : inp);
      model.step(k, inp, trk, model.N.TOP);
      st = S.st(maskOf(inp));
      const c = st.me;
      if (c.x !== k.x || c.z !== k.z || c.spd !== k.spd || c.dr !== k.dr || c.tier !== k.tier || c.ch !== k.ch || c.boost !== k.boost || c.lap !== k.lap || c.st !== k.st || c.sw !== k.sw) diffs++;
      tiersSeen.add(c.tier);
    }
    stutters += k.stutter;
  }
  check(diffs === 0, 'the cart\'s step equals the model\'s on every track at every tick (' + diffs + ' differences in 8,000 ticks)');
  check(tiersSeen.has(1) && tiersSeen.has(2) && tiersSeen.has(3) && stutters > 0, 'the run reached all three colours of sparks and a stumble');

  }
  if (want('drawn')) {
  // a race that is drawn, at the real limits (one million units a tick): the opening tick that loads the art, and 1,500 ticks of every track
  let drawnWorst = 0;
  for (let ti = 0; ti < 4; ti++) {
    S.start(SRC, { saves: [], real: true });
    let st = S.race(ti, ti * 2, 4);
    drawnWorst = Math.max(drawnWorst, S.units[S.units.length - 1]);
    let rt = 0;
    for (let i = 0; i < 1500; i++) { st = S.st(st.rs === 0 ? (st.pre >= 168 ? B : 0) : brainMask(model.STYLES['brake, good line'], model.BUILT[ti], st, rt++)); drawnWorst = Math.max(drawnWorst, S.units[S.units.length - 1]); }
    check(S.other.length === 0, 'a drawn race on track ' + (ti + 1) + ' logged nothing');
  }
  check(drawnWorst < 1000000, 'the worst tick of the drawn races, art loads and race logic included (' + drawnWorst + ' units) is inside the limit of one million');

  }
  if (want('warn')) {
  // ---- 5. warnings
  let hitsOnMe = 0, minWarn = 9999, balls = 0;
  for (const [ti, drv, seed] of [[0, 0, 1], [1, 3, 2], [2, 5, 3], [3, 7, 4], [0, 2, 5], [3, 4, 6], [1, 6, 7], [2, 1, 8]]) {
    S.start(SRC, { saves: [] });
    let st = S.race(ti, drv, 2 | 8);                    // WILD: the rivals throw more
    S.op(2, seed);
    const brain = model.STYLES['brake, good line'], trk = model.BUILT[ti];
    for (let i = 0; i < 6500 && st.me.fin === 0; i++) { if (i % 150 === 149) S.op(13, (i / 150) & 1); st = S.st(brainMask(brain, trk, st, i)); balls = Math.max(balls, st.nb); }   // every 150 ticks the rivals are handed fireballs, so the check is not empty
    hitsOnMe += st.penBall; minWarn = Math.min(minWarn, st.warnMin);
  }
  check(hitsOnMe > 0, 'fireballs of rivals did reach the player in the eight races (' + hitsOnMe + '), so the check below is not empty');
  check(minWarn >= 90, 'every fireball of a rival gave at least 90 ticks of warning (the least was ' + (minWarn === 9999 ? 'none hit' : minWarn) + ')');
  S.start(SRC, { saves: [] });
  let burn = true;
  for (const ph of [0, 45, 90, 135, 179]) {
    const n = S.op(9, ph);
    for (let q = 0; q < 180; q++) if (n[q] === 2 && ![1].includes(n[(q + 179 - 0) % 180 === q ? q : (q + 179) % 180]) && n[(q + 179) % 180] !== 2) burn = false;
    for (let q = 0; q < 180; q++) if (n[q] === 2 && n[(q + 179) % 180] !== 2) { for (let j = 1; j <= 45; j++) if (n[(q - j + 180) % 180] !== 1) burn = false; }
  }
  check(burn, 'fire always glows for 45 ticks before it burns');
  console.log('warnings: ' + hitsOnMe + ' fireball hits on the player, the least warning ' + minWarn + ' ticks');

  }
  if (want('leave')) {
  // ---- 6. leave and go on
  S.start(SRC, { saves: [] });
  S.op(12, 1);
  let tk = 0;
  const press = (mask, n) => { for (let i = 0; i < n; i++) s = S.st(i === 0 ? mask : 0); };
  press(A, 3); press(0, 5); check(s.mode === M_DRIVER, 'A on THE CUP opens the driver card');
  press(R, 3); press(0, 3); press(A, 3); press(0, 3); check(s.mode === M_NEXT, 'A on the driver card opens the card of the next race');
  press(A, 3); press(0, 2); check(s.mode === M_RACE && s.rs === 0, 'A starts the race at the lamps');
  for (let i = 0; i < 220; i++) s = S.st(i === 170 ? B : 0);
  check(s.rs === 1, 'the race runs after the lamps (' + s.rs + ')');
  for (let i = 0; i < 600; i++) s = S.st(maskOf(model.STYLES['brake, good line']({ x: s.me.x, z: s.me.z, spd: s.me.spd, dr: s.me.dr, boost: s.me.boost }, model.BUILT[0], model.N.TOP)));
  const t600 = s.t;
  press(ST, 2); press(0, 2); check(s.rs === 3, 'START pauses');
  press(D, 2); press(0, 2); press(D, 2); press(0, 2); press(A, 2); press(0, 3);
  check(s.mode === M_TITLE, 'LEAVE THE CUP returns to the title');
  const keep = S.slots().map((v, i) => [i, v]);
  check(S.slot(5) === 1 + 16 * 1, 'the cup under way is saved: race 1 next, driver 1 (' + S.slot(5) + ')');
  check(S.slot(23) >= t600 && S.slot(23) < t600 + 20, 'the ticks already driven are kept (' + S.slot(23) + ' of ' + t600 + ')');
  S.start(SRC, { saves: keep });
  press(0, 3);
  s = S.st(0); check(s.mode === M_TITLE, 'a restart lands on the title');
  press(A, 3); press(0, 3); check(s.mode === M_NEXT && s.cup === 1 && s.cupRace === 0 && s.me0 === 1 && s.carry === S.slot(23), 'GO ON returns to the card of the race, with the driver and the ticks driven');
  // one race while the cup waits leaves the cup and its saved ticks alone, and the ticks count into the cup time of the race that was broken off
  const carryBefore = S.slot(23);
  const bot = model.STYLES['brake, good line'];
  const finishRace = (track, st) => { let rt = 0; for (let i = 0; i < 9000 && st.mode === M_RACE; i++) st = S.st(st.rs === 0 ? (st.pre >= 168 ? B : 0) : brainMask(bot, model.BUILT[track], st, rt++)); for (let i = 0; i < 700 && st.mode === M_RACE; i++) st = S.st(0); return st; };
  S.start(SRC, { saves: keep });
  S.op(12, 1);
  press(0, 3); press(D, 2); press(0, 2); press(A, 2); press(0, 3); press(A, 2); press(0, 3); press(A, 2); press(0, 2);
  check(s.mode === M_RACE && s.cup === 0, 'ONE RACE starts a race outside the cup');
  s = finishRace(0, s);
  check(s.mode !== M_RACE && S.slot(23) === carryBefore && S.slot(5) === 1 + 16 * 1, 'one race changes neither the cup under way nor its saved ticks (' + S.slot(23) + ' of ' + carryBefore + ')');
  S.start(SRC, { saves: keep });
  S.op(12, 1);
  press(0, 3); press(A, 3); press(0, 3); press(A, 2); press(0, 2);
  check(s.mode === M_RACE && s.cup === 1, 'GO ON and A start the race of the cup');
  s = finishRace(0, s);
  check(S.slot(28) > 3000 && S.slot(14 + 1) === S.slot(28) + carryBefore, 'the cup time holds the race and the ticks driven before it was broken off (' + S.slot(15) + ' = ' + S.slot(28) + ' + ' + carryBefore + '), the race time itself does not');
  check(S.slot(23) === 0, 'the saved ticks are used up by that race');
  // a new cup over one under way asks first, NO preselected
  S.start(SRC, { saves: keep });
  press(0, 3); press(R, 2); press(0, 2); press(A, 2); press(0, 3);
  check(s.mode === M_ASK, 'a new cup over one under way asks first');
  press(A, 2); press(0, 3); check(s.mode === M_TITLE && S.slot(5) !== 0, 'A on the preselected NO keeps the cup');
  // the points survive a finished race
  S.start(SRC, { saves: [] });
  S.op(12, 1);
  press(A, 3); press(0, 3); press(A, 3); press(0, 3); press(A, 3); press(0, 3);
  let rt = 0;
  for (let i = 0; i < 9000 && s.mode === M_RACE; i++) s = S.st(s.rs === 0 ? (s.pre >= 168 ? B : 0) : brainMask(model.STYLES['brake, good line'], model.BUILT[0], s, rt++));
  for (let i = 0; i < 700 && s.mode === M_RACE; i++) s = S.st(0);
  const p1 = []; for (let d = 0; d < 8; d++) p1.push(S.slot(6 + d));
  check(p1.reduce((a, b) => a + b, 0) === 39 && S.slot(5) === 2 + 16 * 0 && S.slot(24) !== 0, 'after race 1: 39 points handed out, race 2 next, the race noted (' + p1.join(',') + ')');
  const keep2 = S.slots().map((v, i) => [i, v]);
  S.start(SRC, { saves: keep2 });
  press(0, 3); press(A, 3); press(0, 3);
  check(s.mode === M_NEXT && s.cupRace === 1, 'GO ON after a finished race opens race 2');

  }
  if (want('random')) {
  // ---- 7. random buttons
  const randomRun = (saves, seed, N) => {
    S.start(SRC, { saves, real: true, seed });
    let st = seed >>> 0, mask = 0, hold = 0, mx = 0;
    const rnd = () => { st = (Math.imul(st, 1103515245) + 12345) >>> 0; return st >>> 8; };
    for (let i = 0; i < N; i++) {
      if (hold-- <= 0) { hold = 1 + rnd() % 40; mask = rnd() % 10 < 2 ? 0 : (rnd() & 0xFF); if (rnd() % 3 === 0) mask |= A; }
      S.tick(mask, rnd() % 4 === 0 ? [(rnd() % 255) - 127, (rnd() % 255) - 127, 0, 0] : [0, 0, 0, 0]);
      mx = Math.max(mx, S.units[S.units.length - 1]);
    }
    return mx;
  };
  // a damaged save is a new save: garbage in the slots, a checksum that is wrong
  const garbage = []; for (let i = 0; i < 45; i++) garbage.push([i, (i * 2654435761) | 0]);
  const m1 = randomRun([], 7, 15000);
  check(S.other.length === 0, 'random buttons from a fresh save: no trap, an empty log (worst tick ' + m1 + ')');
  const m2 = randomRun(garbage, 11, 8000);
  check(S.other.length === 0, 'random buttons from a damaged save: no trap, an empty log (worst tick ' + m2 + ')');
  const bad = [[0, 0x574B31], [1, 1], [5, 99999], [2, 77], [44, 5]];
  const m3 = randomRun(bad, 13, 3000);
  check(S.other.length === 0 && m3 < 1000000, 'random buttons from a save with a wrong checksum: no trap (worst tick ' + m3 + ')');

  }
  if (want('save')) {
  // ---- 8. a save whose checksum is right and whose fields are not
  const mk = (o) => { const v = new Array(45).fill(0); v[0] = 0x574B31; v[1] = 1; for (const k in o) v[k] = o[k]; v[44] = sumCheck(v); return v.map((x, i) => [i, x]); };
  const press = (mask, n) => { for (let i = 0; i < n; i++) s = S.st(i === 0 ? mask : 0); };
  for (const c of [8, 16, 24, 120, 128, 129, 132]) {
    let ok = true, why = '';
    try { S.start(SRC, { saves: mk({ 5: c }), real: true }); press(0, 3); press(A, 3); press(0, 3); } catch (e) { ok = false; why = String(e.message).split('\n')[0]; }
    check(ok && s.mode === M_DRIVER && S.other.length === 0, 'a saved cup with the impossible number ' + c + ' is no cup: A on the title opens the driver card, no trap (' + why + ')');
  }
  let ok = true, why = '';
  try {
    S.start(SRC, { saves: mk({ 5: 2, 22: 0 }), real: true }); S.op(12, 1);
    press(0, 3); press(A, 3); press(0, 3); press(A, 3); press(0, 900);
  } catch (e) { ok = false; why = String(e.message).split('\n')[0]; }
  check(ok && s.mode === M_RACE && s.k.every((k) => k.spd > 0 && k.z > 256 * 1000), 'a saved order that names one driver eight times still puts eight karts on the road (' + why + ' speeds ' + (ok ? s.k.map((k) => k.spd).join(',') : '') + ')');
  S.start(SRC, { saves: mk({ 5: 1, 23: 99999 }), real: true }); S.op(12, 1);
  press(0, 3); press(A, 3); press(0, 3); check(s.mode === M_NEXT && s.carry === 99999, 'GO ON with 99999 ticks already driven');
  press(A, 3);
  { let rt = 0; for (let i = 0; i < 9000 && s.mode === M_RACE; i++) s = S.st(s.rs === 0 ? (s.pre >= 168 ? B : 0) : brainMask(model.STYLES['drift 2+3, brake zigzag'], model.BUILT[0], s, rt++)); for (let i = 0; i < 700 && s.mode === M_RACE; i++) s = S.st(0); }
  check(S.slot(28) > 3000 && S.slot(14) === 99999, 'a cup time past 99999 ticks is saved as 99999, never as 0 (' + S.slot(14) + ', race ' + S.slot(28) + ')');
  check(S.slot(23) === 0 && S.slot(5) === 2, 'and the cup goes on to race 2');
  }
  if (want('lap')) {
  // ---- 9. the best lap: two slow laps, then a fast one
  S.start(SRC, { saves: [], real: true }); S.op(12, 1);
  const press = (mask, n) => { for (let i = 0; i < n; i++) s = S.st(i === 0 ? mask : 0); };
  press(0, 3); press(D, 2); press(0, 2); press(A, 3); press(0, 3); press(A, 3); press(0, 3); press(A, 3);
  const cross = []; let last = -1;
  for (let i = 0; i < 12000 && s.mode === M_RACE; i++) {
    const st = s.me.lap >= 2 ? 'drift 2+3, brake zigzag' : 'brake only';
    s = S.st(s.rs === 0 ? 0 : maskOf(model.STYLES[st]({ x: s.me.x, z: s.me.z, spd: s.me.spd, dr: s.me.dr, boost: s.me.boost }, model.BUILT[0], model.N.TOP)));
    if (s.rs >= 1 && s.me.lap !== last) { last = s.me.lap; cross.push(s.t); }
  }
  for (let i = 0; i < 700 && s.mode === M_RACE; i++) s = S.st(0);
  const laps = [cross[1], cross[2] - cross[1], cross[3] - cross[2]];
  check(cross.length === 4 && laps[2] < laps[0] && laps[2] < laps[1], 'the third lap was the fastest of the run (' + laps.join(', ') + ')');
  check(S.slot(28) === laps[0] + laps[1] + laps[2] && S.slot(28) >= 3 * S.slot(32), 'the race is its three laps, so it is never under three best laps (' + S.slot(28) + '): the rule by which an old LAST CALL time is told from a real one');
  check(S.slot(32) === laps[2], 'the best lap saved is the third lap (' + S.slot(32) + ' of ' + laps.join(', ') + ')');
  }
  console.log('wildfire_karts_test: ' + checks + ' checks, ' + failures + ' failures, ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
  console.log(failures ? 'wildfire_karts_test: FAIL' : 'wildfire_karts_test: PASS');
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.log('FAIL ' + (e && e.stack || e)); process.exit(1); });
