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
  }

  console.log('spire_flight_test: ' + checks + ' checks in ' + Math.round((Date.now() - t0) / 1000) + ' s');
  if (failures) { console.log('spire_flight_test: FAIL (' + failures + ')'); process.exit(1); }
  console.log('spire_flight_test: PASS');
})().catch((e) => { console.log('spire_flight_test: CRASH ' + (e && e.stack || e)); process.exit(1); });
