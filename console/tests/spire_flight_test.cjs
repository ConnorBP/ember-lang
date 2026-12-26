#!/usr/bin/env node
// spire_flight_test.cjs <REPO> [module.js]
// SPIRE FLIGHT (a Romi tale), the lean test set:
//   1. the cart compiles clean on the module, all eight tunes parse, the log is empty
//   2. the scripted run: a planner (bot.cjs: a 16-tick lookahead over the state dump, button masks only) plays NEW GAME to the ending through
//      the three stages and their bosses (continues allowed); the ending is reached, the save says so, no enemy-bullet spawn was dropped, the
//      live bullet count stayed inside the pool, and the three stages show different enemy-kind sets
//   3. the un-instrumented budget replay: the same masks on the plain bundle at the real limits (1M a tick, 10M for the entry): no trap, the
//      worst tick is reported, and the last frame hash equals the instrumented run's (the harness changes nothing)
//   4. random input: two long runs (60,000 ticks, buttons and sticks, from a fresh save and from a save with stages cleared) with no trap and
//      an empty log; plus random flying inside every stage and the boss doors from the harness, again with no trap and no dropped spawn
//   5. the save survives a restart (CONTINUE appears with the cleared stages), and a corrupted save starts a new one without a trap
//   6. the left stick flies Romi, the D-pad adds to it and the speed is capped
//   7. a sit-still control loses (it does not reach the boss in three credits)
//   8. the polish rules: a held A fires from the gift pick, foes tell before they fire, pick-ups name what they did, a won stage lights its spire,
//      unused blooms pay 500, the last boss is shorter and the Kitebinder punishes standing in its line, the stage 2 shots and warning are readable
// ASCII only. Prints "spire_flight_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');

const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const BOTS = path.join(REPO, 'console', 'tests', 'spire_flight_bots');
const lib = require(path.join(BOTS, 'lib.cjs'));
const play = require(path.join(BOTS, 'play.cjs'));
const { A, B, L, R, U, D, ST, SE } = lib;

let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();
const SRC = fs.readFileSync(path.join(REPO, 'console', 'carts', 'spire_flight.ember'), 'utf8');
const INSTR = lib.instrument(SRC);

(async () => {
  const factory = require(MODULE);
  const M = await factory();
  const S = new lib.Sess(M);

  // ---- 1. compile, tunes ----
  S.start(INSTR, { saves: [] });
  for (let i = 0; i < 8; i++) { S.op(2, i); S.tick(0); }
  check(S.other.length === 0, 'the eight tunes parse and the log is empty (' + S.other.slice(0, 2).join(' | ') + ')');
  check(S.entryUnits < 200000, 'the entry costs ' + S.entryUnits + ' units');
  const s0 = S.idle(5);
  check(s0.mode === 0 && s0.scr === 0, 'the cart starts on the title');
  check(S.slot(54) === 0 && S.slot(55) === 0, 'the cart never writes the harness slots');

  // ---- 2. the scripted run, NEW GAME to the ending ----
  S.start(INSTR, { saves: [] });
  const rep = play.driveGame(S, {});
  const fin = rep.state;
  check(rep.ending, 'the planner reaches the ending (ticks ' + rep.ticks + ', ' + Math.round(rep.ticks / 60) + ' s of play)');
  check(fin.mode === 0, 'the ending returns to the title');
  const slots = S.slots();
  check(slots[0] === 0x53464C01, 'the save has its magic');
  check((slots[1] & 3) === 3 && ((slots[1] >> 3) & 1) === 1, 'the save: three stages cleared and the ending seen (slot 1 = ' + slots[1] + ')');
  check(slots[31] === lib.jsChecksum(slots), 'the save checksum matches the JS copy');
  for (let st = 0; st < 3; st++) {
    check(slots[3 + st] > 0, 'stage ' + (st + 1) + ' has a best score (' + slots[3 + st] + ')');
    check(((slots[2] >> (st * 2)) & 3) >= 1, 'stage ' + (st + 1) + ' has stars');
  }
  check(rep.lostScreens ? (slots[8] === 1 && slots[9] === 0 && slots[10] === 0) : (slots[8] === 1 && slots[9] === 1 && slots[10] === 1),
    'the save proves the finish and whether it was without a continue (finished ' + slots[8] + ', clean ' + slots[9] + ', run flag ' + slots[10] + ', lost screens ' + (rep.lostScreens || 0) + ')');
  check(rep.dropped === 0, 'no enemy-bullet spawn was dropped (' + rep.dropped + ')');
  check(rep.maxBullets <= 112, 'at most 112 live enemy bullets (' + rep.maxBullets + ')');
  check(S.other.length === 0, 'the run logged nothing but the dump');
  const ks = rep.kinds.map((k) => Array.from(k).sort().join(','));
  check(new Set(ks).size === 3, 'the three stages show different enemy kinds (' + ks.join(' | ') + ')');
  const bossKinds = [0, 1, 2];
  console.log('run: ' + rep.ticks + ' ticks, lost ' + rep.lost + ' lives, lost screens ' + (rep.lostScreens ? 'yes' : 'no') + ', blooms ' + rep.blooms + ', stage ticks ' + rep.stages.map((s) => s.ticks).join('/') + ', peak bullets ' + rep.maxBullets + ', saved bests ' + slots.slice(3, 6).join('/'));

  // ---- 3. the un-instrumented replay at the real limits ----
  const hashInstr = S.fbHash();
  S.start(SRC, { saves: [], real: true });
  let worst = 0, worstAt = 0;
  for (let i = 0; i < rep.masks.length; i++) {
    S.tick(rep.masks[i]);
    const u = S.units[S.units.length - 1];
    if (u > worst) { worst = u; worstAt = i; }
  }
  check(worst < 1000000, 'every tick of the replay is inside 1M units (worst ' + worst + ' at tick ' + worstAt + ')');
  check(S.M._ec_stat(3) === hashInstr, 'the plain replay ends on the instrumented run\'s frame hash');
  check(S.other.length === 0, 'the plain replay logged nothing');
  console.log('budget: worst tick ' + worst + ' units of 1,000,000; the entry ' + S.entryUnits + ' of 10,000,000');

  // ---- 4. random input ----
  const randomRun = (saves, seed, N) => {
    S.start(SRC, { saves, real: true, seed });
    let st = seed >>> 0, mask = 0, hold = 0, axes = [0, 0, 0, 0], mx = 0;
    const rnd = () => { st = (Math.imul(st, 1103515245) + 12345) >>> 0; return st >>> 8; };
    for (let i = 0; i < N; i++) {
      if (hold-- <= 0) {
        hold = 1 + rnd() % 30;
        mask = rnd() % 10 < 2 ? 0 : (rnd() & 0xFF);
        if (rnd() % 3 === 0) mask |= A;
        mask &= ~(rnd() % 4 ? SE : 0);
        axes = rnd() % 4 === 0 ? [(rnd() % 255) - 127, (rnd() % 255) - 127, 0, 0] : [0, 0, 0, 0];
      }
      S.tick(mask, axes);
      mx = Math.max(mx, S.units[S.units.length - 1]);
    }
    return mx;
  };
  const m1 = randomRun([], 7, 60000);
  check(S.other.length === 0, 'random input from a fresh save: no trap, empty log (worst tick ' + m1 + ')');
  const m2 = randomRun(lib.validBlock({ 1: 2 | 4, 3: 4000, 4: 3000, 2: 5 }), 11, 60000);
  check(S.other.length === 0, 'random input with two stages cleared: no trap, empty log (worst tick ' + m2 + ')');
  // random flying inside every stage and boss door, on the instrumented bundle (the dump is on, so the pools are checked too)
  S.start(INSTR, { saves: [] });
  let rs = 91;
  const rnd2 = () => { rs = (Math.imul(rs, 1103515245) + 12345) >>> 0; return rs >>> 8; };
  let rdrop = 0, rmax = 0;
  for (let st = 0; st < 3; st++) for (const cp of [0, 1, 2]) {
    let s = S.into(st, cp, 0), hold = 0, mask = 0;
    for (let i = 0; i < 2400; i++) {
      if (hold-- <= 0) { hold = 3 + rnd2() % 25; mask = (rnd2() & 15) | (rnd2() % 3 ? A : 0) | (rnd2() % 40 === 0 ? B : 0); }
      s = S.st(i < 4 ? 0 : mask);
      rdrop = Math.max(rdrop, s.dropped);
      rmax = Math.max(rmax, s.bullets.length);
      if (s.fs === 4 || s.fs === 5) break;
    }
  }
  check(S.other.length === 0 && rdrop === 0 && rmax <= 112, 'random flying in every stage and boss door: no trap, no dropped spawn (peak ' + rmax + ' bullets)');

  // ---- 5. the save across a restart ----
  S.start(INSTR, { saves: S.slots().map((v, i) => [i, v]).slice(0, 0) });
  S.start(INSTR, { saves: slots.map((v, i) => [i, v]).filter(([i]) => i < 32) });
  let ts = S.idle(30);
  check(ts.mode === 0 && ts.row === 1, 'after a restart the title offers CONTINUE with the progress (row ' + ts.row + ')');
  S.st(A); S.st(0); S.st(0); ts = S.idle(40);
  check(ts.mode === 2 && ts.sel === 2, 'CONTINUE opens the stage select on the last stage (mode ' + ts.mode + ', sel ' + ts.sel + ')');
  // a corrupted slot: the cart starts a new save in memory and never traps
  const bad = slots.map((v, i) => [i, v]).filter(([i]) => i < 32);
  bad[3][1] ^= 0x155;
  S.start(INSTR, { saves: bad });
  ts = S.idle(30);
  check(ts.mode === 0 && ts.row === 0 && S.other.length === 0, 'a corrupted save starts a new one (row ' + ts.row + ')');
  check(S.slot(3) === bad[3][1], 'a bad save is not overwritten at boot');

  // ---- 6. the stick ----
  S.start(INSTR, { saves: [] });
  let st6 = S.into(0, 0, 0);
  for (let i = 0; i < 6; i++) st6 = S.st(0);
  const x0 = st6.hx;
  for (let i = 0; i < 30; i++) st6 = S.st(0, [127, 0, 0, 0]);
  check(st6.hx - x0 > 40 && st6.hx - x0 < 47, 'a full right stick flies 1.5 px a tick (' + (st6.hx - x0).toFixed(1) + ' px in 30)');
  const y0 = st6.hy;
  for (let i = 0; i < 20; i++) st6 = S.st(0, [0, -64, 0, 0]);
  check(y0 - st6.hy > 8 && y0 - st6.hy < 20, 'a half stick flies about half speed (' + (y0 - st6.hy).toFixed(1) + ' px in 20)');
  const x1 = st6.hx, y1 = st6.hy;
  for (let i = 0; i < 20; i++) st6 = S.st(R, [127, 127, 0, 0]);
  const dist = Math.hypot(st6.hx - x1, st6.hy - y1);
  check(dist < 20 * 1.6, 'the stick and the D-pad together are capped at 1.5 px a tick (' + dist.toFixed(1) + ' px in 20)');
  const x2 = st6.hx;
  for (let i = 0; i < 10; i++) st6 = S.st(L, [0, 0, 0, 0]);
  check(x2 - st6.hx > 12, 'the D-pad flies Romi with the stick idle');

  // ---- 7. a control: sitting still with autofire does not reach a stage's boss ----
  let best = 0;
  for (let st = 0; st < 3; st++) {
    let reach = 0;
    for (let credit = 0; credit < 3; credit++) {
      let s = S.into(st, 0, 0);
      for (let i = 0; i < 6000; i++) { s = S.st(A); if (s.fs === 4 || s.fs === 5) break; }
      reach = Math.max(reach, s.st_t);
      if (s.fs === 5) reach = 1e9;
    }
    best = Math.max(best, reach);
    check(reach < 3600, 'stage ' + (st + 1) + ': sitting still reached tick ' + reach + ' of 3600 in three credits (it must not reach the boss)');
  }

  // ---- 7b. every boss is winnable from the midway checkpoint (Thistle 1 on the way in): the boss entry gives level 2, and it dies before the timeout ----
  for (let st = 0; st < 3; st++) {
    let lvlAtBoss = -1, killT = -1;
    const r = play.runStage(S, st, { cp: 1, max: 20000, cont: false, onTick: (s) => {
      if (s.bo_on && s.bo_st === 1 && lvlAtBoss < 0) lvlAtBoss = s.lvl;
      if (s.bo_on && s.bo_st === 1) killT = s.bo_t;
    } });
    check(lvlAtBoss >= 2, 'stage ' + (st + 1) + ': the boss fight starts with a level 2 shot or better (level ' + lvlAtBoss + ')');
    check(r.cleared && killT < 7200, 'stage ' + (st + 1) + ': the boss dies before the timeout from the midway checkpoint (cleared ' + r.cleared + ', boss clock ' + killT + ')');
    if (st === 2) check(killT < 3300, 'the last boss is no grind: the planner (never hit) beats it in under 55 s (boss clock ' + killT + ')');
  }

  // ---- 8. the polish rules ----
  // 8a. A held from the gift pick on fires: real menus, A pressed on the gift and never released
  S.start(INSTR, { saves: [] });
  {
    let s = S.idle(30), pulse = 0, held = false, shots = 0, playTicks = 0;
    for (let i = 0; i < 3000 && playTicks < 60; i++) {
      let mask = 0;
      pulse = (pulse + 1) & 3;
      if (s.fade > 0 && !held) mask = 0;
      else if (s.mode === 0 || s.mode === 2) mask = pulse === 0 ? A : 0;
      else if (s.mode === 1) mask = pulse === 0 ? ST : 0;
      else if (s.mode === 3) { mask = A; held = true; }
      else if (s.mode === 4) mask = A;
      s = S.st(mask);
      if (s.mode === 4 && s.fs === 1) {
        playTicks++;
        const n = S.op(40);       // live bolts: [count*(x,y)..., n, pcd, arm, now, pbt] read from the end
        shots = Math.max(shots, n[n.length - 5]);
      }
    }
    check(held && playTicks >= 60, 'the gift was taken with A and A stayed down into flight');
    check(shots > 0, 'A held since the gift pick fires at once (' + shots + ' bolts in the first 60 ticks of flight)');
  }
  // 8b. fl_tell: windows 16 ticks long ending at the fire tick, with the same x window as the update (static grid)
  const WIN = { 3: [90, 44, 59, 10, 150], 6: [110, 54, 69, 10, 150], 9: [120, 64, 79, 10, 150], 8: [80, 24, 39, 20, 150], 10: [120, 44, 59, 30, 140] };
  S.start(INSTR, { saves: [] });
  S.into(0, 0, 0);
  let tellBad = 0, tellOn = 0;
  for (const k of Object.keys(WIN)) {
    const [per, lo, hi, xl, xh] = WIN[k];
    for (let t = 0; t < 2 * per; t++) for (const x of [xl - 1, xl + 1, 80, xh - 1, xh + 1]) {
      const want = (t % per >= lo && t % per <= hi && x > xl && x < xh) ? 1 : 0;
      const got = S.op(41, +k, t, x)[0];
      if (got !== want) tellBad++;
      tellOn += got;
    }
  }
  check(tellBad === 0 && tellOn > 0, 'fl_tell is true exactly in the 16 ticks before each fire tick, inside the x window (' + tellBad + ' mismatches, ' + tellOn + ' true)');
  check(S.op(41, 1, 50, 80)[0] === 0 && S.op(41, 2, 50, 80)[0] === 0, 'kites and dust never tell (they never fire)');
  // 8c. in real stage runs every turret volley was told: the foe's tell was on the tick before its fire tick, and it is drawn
  {
    const FIRE = { 3: [90, 60, 10, 150], 6: [110, 70, 10, 150], 9: [120, 80, 10, 150], 8: [80, 40, 20, 150], 10: [120, 60, 30, 140] };
    const fired = {}, told = {}; let drawn = 0, drawnTried = 0;
    for (let st = 0; st < 3; st++) {
      S.into(st, 0, 0);
      const prev = {};
      for (let i = 0; i < 2400; i++) {
        if (i % 100 === 0) S.op(3);
        const sx = S.st(i % 40 < 20 ? U : D);
        if (sx.mode !== 4) break;
        const n = S.op(42); let p = 1; const cnt = n[0];
        for (let e = 0; e < cnt; e++, p += 6) {
          const [slot, k, et, x16, y16, tl] = n.slice(p, p + 6);
          const x = x16 / 16;
          const f = FIRE[k];
          if (f && et % f[0] === f[1] && x > f[2] + 15 && x < f[3] - 15 && prev[slot] && prev[slot].k === k && prev[slot].et === et - 1) {
            fired[k] = (fired[k] || 0) + 1;
            if (prev[slot].tl === 1) told[k] = (told[k] || 0) + 1;
          }
          prev[slot] = { k, et, tl };
          if (tl === 1 && (k === 3 || k === 8 || k === 10) && drawnTried < 40) {
            // the mouth spot is drawn: its centre pixel is FLAME (index 10)
            S.op(20);
            const fb = S.fb(); const W = { 3: 11, 8: 9, 10: 9 }[k];
            const px = Math.floor(x) - (W >> 1) - 2, py = Math.floor(y16 / 16);
            drawnTried++;
            if (fb[py * 160 + px] === 10) drawn++;
          }
        }
      }
    }
    const kinds = Object.keys(fired);
    check(kinds.length >= 3, 'volleys of at least three turret kinds were observed (' + kinds.map((k) => k + ':' + fired[k]).join(' ') + ')');
    check(kinds.every((k) => told[k] === fired[k]), 'every observed volley was told one tick before (' + kinds.map((k) => k + ':' + (told[k] || 0) + '/' + fired[k]).join(' ') + ')');
    check(drawn > 0 && drawn >= drawnTried / 2, 'the tell is drawn at the mouth (' + drawn + ' of ' + drawnTried + ' checked frames)');
  }
  // 8d. pick-ups say what they did
  S.start(INSTR, { saves: [] });
  S.into(2, 0, 0);
  {
    let r = S.op(43, 1); check(r[0] === 20 && r[1] === 0 && r[2] === 70 && r[3] === 0 && r[4] === 2, 'a second Thistle: banner THISTLE, level 2 (' + r.join(',') + ')');
    r = S.op(43, 2); check(r[0] === 21 && r[1] === 1 && r[2] === 70 && r[3] === 1 && r[4] === 2, 'Moonbeam swaps the weapon and keeps the level, banner says SWAPPED (' + r.join(',') + ')');
    r = S.op(43, 2); check(r[0] === 21 && r[1] === 0 && r[4] === 3, 'a second Moonbeam raises the level to 3 (' + r.join(',') + ')');
    r = S.op(43, 2); check(r[0] === 21 && r[1] === 2 && r[4] === 3, 'at level 3 the banner says MAX (' + r.join(',') + ')');
    r = S.op(43, 3); check(r[0] === 22 && r[2] === 70, 'a firefly says FIREFLY');
    r = S.op(43, 4); check(r[0] === 23, 'a dew says +1 LIFE');
    r = S.op(43, 5); check(r[0] === 24, 'a star says +1 BLOOM');
    r = S.op(44, 3); check(r[0] === 25 && r[1] === 70 && r[2] === 2, 'a hit that takes a level says SHOT WEAKER (' + r.join(',') + ')');
    S.into(2, 0, 0);
    r = S.op(44, 1); check(r[1] === 0 && r[2] === 1, 'a hit at level 1 takes no level and says nothing about the shot');
  }
  // 8e. a won stage raises a spire and lights its lantern; unused blooms pay 500 each
  S.start(INSTR, { saves: [] });
  {
    S.into(0, 2, 0);
    let s = S.idle(1); S.op(3);
    const bl0 = 5; let clearAt = -1, score0 = 0, flashAt80 = null, lanternBefore = null, lanternAfter = null, sawResult = false, res = null;
    for (let i = 0; i < 6000; i++) {
      if (s.bo_on && s.bo_st === 1 && s.bo_hp > 4) S.op(4, 4);
      s = S.st(s.fs === 5 ? 0 : (s.bo_on ? (i % 8 < 4 ? A | U : A | D) : A));
      if (s.fs === 5 && clearAt < 0) { clearAt = i; score0 = s.score; }
      if (s.fs === 5) {
        if (s.fs_t === 40) { S.op(20); lanternBefore = S.fb()[53 * 160 + 129]; }
        if (s.fs_t === 90) { S.op(20); lanternAfter = S.fb()[53 * 160 + 129]; flashAt80 = s.fs_t; }
      }
      if (s.mode === 5 && !sawResult) { sawResult = true; res = s; break; }
    }
    check(clearAt >= 0 && sawResult, 'the boss falls and the result screen follows');
    check(lanternBefore !== 14 && lanternAfter === 14, 'the spire lantern core is lit (SPARK) at clear tick 90, not at 40 (' + lanternBefore + ' then ' + lanternAfter + ')');
    check(res && res.bloom > 0 && res.score - score0 === res.bloom * 500, 'unused blooms pay 500 each (' + (res ? res.score - score0 : '?') + ')');
  }
  // 8f. bosses: strength and phase thresholds, the Kitebinder's aimed trio, and "stay at its height and hold A" no longer wins
  S.start(INSTR, { saves: [] });
  {
    const bossAt = (st) => { let s = S.into(st, 2, 0); for (let i = 0; i < 700 && !(s.bo_on && s.bo_st === 1); i++) s = S.st(0); return s; };
    const maxes = [300, 500, 520];
    for (let st = 0; st < 3; st++) {
      let s = S.into(st, 2, 0), mx = 0;
      for (let i = 0; i < 700 && !(s.bo_on && s.bo_st === 1); i++) { s = S.st(0); mx = Math.max(mx, s.bo_hp); }
      check(mx === maxes[st], 'boss ' + (st + 1) + ' has ' + maxes[st] + ' strength (' + mx + ')');
    }
    const phaseAt = (hp) => { bossAt(2); S.op(4, hp); S.op(3); const s = S.st(0); return s.bo_ph; };
    check(phaseAt(365) === 0 && phaseAt(364) === 1 && phaseAt(157) === 1 && phaseAt(156) === 2, 'the last boss changes phase at 364 and 156');
    // the trio: every aimed volley of the Kitebinder (phase 0) has a middle bullet that flies at Romi
    let s = bossAt(1); let seen = 0, mid = 0, prevNear = 0;
    for (let i = 0; i < 900 && s.fs === 1; i++) {
      s = S.st(0); if (i % 50 === 0) S.op(3);
      const ox = s.bo_x / 256 - 10, oy = s.bo_y / 256;
      const near = s.bullets.filter((b) => Math.hypot(b.x - ox, b.y - oy) < 14 && b.vx < -0.9);
      if (near.length >= 3 && prevNear < 3) {
        seen++;
        const aim = Math.atan2(s.hy - oy, s.hx - ox);
        if (near.some((b) => Math.abs(Math.atan2(b.vy, b.vx) - aim) < 0.11)) mid++;
      }
      prevNear = near.length;
    }
    check(seen >= 2 && mid === seen, 'the Kitebinder fires a trio with one shot along the line to Romi (' + mid + ' of ' + seen + ' volleys)');
    // "track its height and hold A" from its door loses with three continues
    let cleared = false, conts = 0;
    let t = S.into(1, 2, 0);
    for (let i = 0; i < 16000 && t.mode === 4; i++) {
      if (t.fs === 4) { if (conts >= 3) break; for (let k = 0; k < 70; k++) t = S.st(0); t = S.st(A); t = S.st(0); conts++; continue; }
      if (t.fs === 5) { cleared = true; break; }
      const by = t.bo_on ? t.bo_y / 256 : 77;
      t = S.st(t.fs === 0 ? (i % 4 === 0 ? A : 0) : (A | (t.hy < by - 2 ? D : (t.hy > by + 2 ? U : 0))));
    }
    check(!cleared, 'stage 2: "hold A at the boss\'s height" does not win from the boss door in three continues');
  }
  // 8f2. a boss that is about to fly off says so 20 s before; the first gust lane names itself
  S.start(INSTR, { saves: [] });
  {
    let s = S.into(0, 2, 0);
    for (let i = 0; i < 700 && !(s.bo_on && s.bo_st === 1); i++) s = S.st(0);
    const ink = (col, y0, y1) => { const f = S.fb(); let n = 0; for (let y = y0; y < y1; y++) for (let x = 0; x < 160; x++) if (f[y * 160 + x] === col) n++; return n; };
    let before = -1, after = -1;
    for (let i = 0; i < 7000 && s.bo_on && s.fs === 1; i++) {
      s = S.st(0); if (i % 40 === 0) S.op(3);
      if (s.bo_t === 5990) { S.op(20); before = ink(12, 24, 31); }
      if (s.bo_t === 6010) { S.op(20); after = ink(12, 24, 31); break; }
    }
    check(before === 0 && after > 0, 'the boss warns at tick 6000 that it will fly off (amber banner pixels ' + before + ' then ' + after + ')');
    let gust = -1;
    for (let st = 0; st < 3 && gust < 0; st++) {
      s = S.into(st, 0, 0);
      for (let i = 0; i < 3600 && gust < 0; i++) {
        s = S.st(A | (i % 60 < 30 ? U : D)); if (i % 80 === 0) S.op(3);
        if (s.wind !== 0 && s.fs === 1) { S.op(20); gust = ink(7, 34, 43); }
      }
    }
    check(gust > 10, 'the first gust lane shows its banner (' + gust + ' FROST pixels in the banner row)');
  }
  // 8g. the look: the stage 2 warning box stays while the word blinks; stage 3 has a wall and no amber town windows; stage 2's sky has no bright lanterns
  S.start(INSTR, { saves: [] });
  {
    let s = S.into(1, 2, 0);
    S.op(20); const f0 = Array.from(S.fb());
    for (let i = 0; i < 10; i++) s = S.st(0);
    S.op(20); const f10 = Array.from(S.fb());
    const boxOk = (f) => f[58 * 160 + 16] === 0 && f[82 * 160 + 140] === 0 && f[56 * 160 + 14] === 10;
    check(s.fs === 2 && boxOk(f0) && boxOk(f10), 'the boss warning box is drawn on both blink phases');
    const word = (f) => { let n = 0; for (let y = 60; y < 67; y++) for (let x = 50; x < 110; x++) if (f[y * 160 + x] === 10) n++; return n; };
    check(word(f0) > 0 && word(f10) === 0, 'only the word WARNING blinks (' + word(f0) + ' / ' + word(f10) + ' pixels)');
    // stage 3 sky: a battlement row at the bottom, no amber window pixel anywhere in the sky
    S.into(2, 0, 0); S.op(22); const sky3 = Array.from(S.fb());
    S.into(0, 0, 0); S.op(22); const sky1 = Array.from(S.fb());
    let amber3 = 0, wall3 = 0; for (let i = 0; i < 160 * 144; i++) if (sky3[i] === 12) amber3++;
    for (let x = 0; x < 160; x++) if (sky3[133 * 160 + x] === 3) wall3++;
    check(amber3 === 0 && wall3 === 160, 'stage 3: no amber windows and a full battlement wall (amber ' + amber3 + ', wall ' + wall3 + ')');
    let diff = 0; for (let i = 0; i < 160 * 144; i++) if (sky3[i] !== sky1[i]) diff++;
    check(diff > 160 * 144 / 3, 'stage 3 does not look like stage 1 (' + diff + ' of ' + 160 * 144 + ' pixels differ)');
  }

  // ---- 9. clarity: the finished mark and goal line, the Bellfly lane warning, the Hush Cloud hint, the boss flash ----
  // 9a. the Bellfly's lane is marked at the screen edge at least 30 ticks before it appears and fires (stage 2, first bellfly at tick 60)
  S.start(INSTR, { saves: [] });
  {
    const mark = () => { const f = S.fb(); let n = 0; for (let y = 30; y < 50; y++) for (let x = 120; x < 160; x++) if (f[y * 160 + x] === 14) n++; return n; };
    let s = S.into(1, 0, 0), base = -1, firstWarn = -1, appear = -1, gone = false;
    for (let i = 0; i < 90; i++) {
      s = S.st(0); S.op(3);
      if (i === 3) { S.op(20); base = mark(); }
      if (firstWarn < 0 && i > 3) { S.op(20); if (mark() > 0) firstWarn = s.st_t; }
      if (appear < 0 && s.enemies.some((e) => e.k === 5)) { appear = s.st_t; }
    }
    check(base === 0, 'stage 2 before the warning: no white pixels in the Bellfly lane corner (' + base + ')');
    check(firstWarn > 0 && appear > 0 && appear - firstWarn >= 30, 'the Bellfly lane is marked at least 30 ticks before the Bellfly appears (marked at ' + firstWarn + ', appears at ' + appear + ')');
    S.into(1, 0, 0); S.idle(75); S.op(20); gone = mark() === 0;
    check(gone, 'the lane mark is gone once the Bellfly has come (and nothing else is due in that lane)');
  }
  // 9b. the Hush Cloud shows the ring of its burst when it is hurt to half
  S.start(INSTR, { saves: [] });
  {
    const ink = () => { const f = S.fb(); let n = 0; for (let y = 55; y < 90; y++) for (let x = 85; x < 118; x++) if (f[y * 160 + x] === 14 || f[y * 160 + x] === 12) n++; return n; };
    S.into(1, 0, 0); S.op(46, 7, 70, 12); S.op(20); const full = ink();
    S.into(1, 0, 0); S.op(46, 7, 70, 5); S.op(20); const hurt = ink();
    check(hurt - full >= 6, 'a Hush Cloud at half strength orbits the six dots of its burst (' + full + ' then ' + hurt + ' lit pixels)');
  }
  // 9c. the boss hit flash keeps the boss's shapes: a lighter step of its own colours, not a flat white fill
  S.start(INSTR, { saves: [] });
  for (let st = 0; st < 3; st++) {
    let s = S.into(st, 2, 0); S.op(3);
    for (let i = 0; i < 900 && !(s.bo_on && s.bo_st === 1); i++) s = S.st(0);
    const bx = Math.floor(s.bo_x / 256), by = Math.floor(s.bo_y / 256);
    const box = () => { const f = S.fb(), o = []; for (let y = Math.max(0, by - 20); y < by + 20; y++) for (let x = Math.max(0, bx - 22); x < Math.min(160, bx + 22); x++) o.push(f[y * 160 + x] & 15); return o; };
    S.op(45, 0); S.op(20); const calm = box();
    S.op(45, 1); S.op(20); const lit = box();
    let changed = 0, white = 0;
    for (let i = 0; i < calm.length; i++) if (calm[i] !== lit[i]) { changed++; if (lit[i] === 14) white++; }
    check(changed >= 30 && white * 2 < changed, 'boss ' + (st + 1) + ' hit flash: the lit pixels step to lighter colours of their own, the white is a minority (' + changed + ' pixels change, ' + white + ' of them to white)');
  }
  // 9d. the title after the ending: a mark on each side and a goal line that says what the save proves
  {
    const goalInk = () => { const f = S.fb(), h = new Array(16).fill(0); for (let y = 131; y < 141; y++) for (let x = 0; x < 160; x++) h[f[y * 160 + x] & 15]++; return h; };
    const titleOf = (over) => { S.start(INSTR, { saves: over ? lib.validBlock(over) : [] }); S.idle(40); return { h: goalInk(), star: S.fb()[66 * 160 + 14], star2: S.fb()[66 * 160 + 146] }; };
    const fresh = titleOf(null), done = titleOf({ 1: 15, 8: 1, 10: 0 }), clean = titleOf({ 1: 15, 8: 1, 9: 1, 10: 1 });
    check(fresh.star !== 14 && fresh.star2 !== 14 && done.star === 14 && done.star2 === 14 && clean.star === 14, 'the finished mark shows on both sides after the ending only (' + [fresh.star, done.star, clean.star].join(',') + ')');
    check(done.h[12] > 40 && fresh.h[12] < 10, 'after the ending the goal line is the amber "ALL STAGES WITHOUT A CONTINUE" (amber ' + done.h[12] + ' vs ' + fresh.h[12] + ')');
    check(clean.h[13] > 40 && done.h[13] < 10, 'a finish without a continue turns the line into a lit "DONE" (' + clean.h[13] + ' vs ' + done.h[13] + ')');
    // the goal line says how the goal can still be reached: a run that used a continue (or a save older than the mark) needs NEW GAME
    const line = () => { const f = S.fb(), o = []; for (let y = 131; y < 141; y++) for (let x = 0; x < 160; x++) o.push((f[y * 160 + x] & 15) === 12 ? 1 : 0); return o.join(''); };
    titleOf({ 1: 15, 8: 1, 10: 0 }); const used = line();
    titleOf({ 1: 15, 8: 1, 10: 1 }); const open = line();
    const amber = (l) => l.split('1').length - 1;
    check(used !== open && amber(used) > 40 && amber(open) > 40 && /GOAL: A NEW GAME WITH NO CONTINUE/.test(SRC), 'after a continue the goal line names NEW GAME; while the run is still clean it reads ALL STAGES WITHOUT A CONTINUE (amber ' + amber(used) + ' and ' + amber(open) + ')');
  }
  // 9e. the save: NEW GAME keeps the finished marks and opens a clean run; a lost screen ends the clean run at once
  {
    S.start(INSTR, { saves: lib.validBlock({ 1: 15, 8: 2, 9: 1, 10: 0 }) });
    let s = S.idle(40);
    s = S.st(U); s = S.st(0); s = S.st(A); s = S.st(0);
    for (let i = 0; i < 100; i++) s = S.st(A);
    S.st(0); S.idle(3);
    check(S.slot(8) === 2 && S.slot(9) === 1 && S.slot(10) === 1 && (S.slot(1) & 3) === 0, 'NEW GAME keeps the finished marks and starts a clean run (finished ' + S.slot(8) + ', clean ' + S.slot(9) + ', run flag ' + S.slot(10) + ', cleared ' + (S.slot(1) & 3) + ')');
    check(S.slot(31) === lib.jsChecksum(S.slots()), 'the save checksum still matches after the new fields');
    S.start(INSTR, { saves: lib.validBlock({ 1: 4, 10: 1 }) });
    s = S.into(0, 0, 0);
    for (let i = 0; i < 6000 && s.fs !== 4; i++) s = S.st(0);
    check(s.fs === 4 && S.slot(10) === 0 && S.slot(31) === lib.jsChecksum(S.slots()), 'reaching a lost screen ends the clean run in the save (fs ' + s.fs + ', run flag ' + S.slot(10) + ')');
    // RESTART CHECKPOINT in the pause menu hands out fresh lives like a continue (the stage counts it as one), so it ends the clean run too;
    // RESUME does not
    S.start(INSTR, { saves: lib.validBlock({ 1: 4, 10: 1 }) });
    S.into(0, 0, 0); S.idle(30);
    S.st(ST); S.st(0); S.st(A); S.st(0);
    const resumed = S.slot(10);
    S.idle(5); S.st(ST); S.st(0); S.st(D); S.st(0); s = S.st(A); S.st(0);
    check(resumed === 1 && s.fs !== 3 && S.slot(10) === 0 && S.slot(31) === lib.jsChecksum(S.slots()), 'RESTART CHECKPOINT from the pause menu ends the clean run in the save, RESUME does not (run flag ' + resumed + ' then ' + S.slot(10) + ', fs ' + s.fs + ')');
  }

  console.log('spire_flight_test: ' + checks + ' checks in ' + Math.round((Date.now() - t0) / 1000) + ' s');
  if (failures) { console.log('spire_flight_test: FAIL (' + failures + ')'); process.exit(1); }
  console.log('spire_flight_test: PASS');
})().catch((e) => { console.log('spire_flight_test: CRASH ' + (e && e.stack || e)); process.exit(1); });
