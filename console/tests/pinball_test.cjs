#!/usr/bin/env node
// pinball_test.cjs <REPO> <module.js> [<fallback-module.js>]
// EMBER PINBALL's table (console/carts/ember_pinball.ember): the model of drag, friction, varied kicks and a leaning table must
// stop the slingshot loop (plan_PINBALL_PHYSICS). The checks and the controls live in pinball_bots/ (checks.cjs, lib.cjs,
// measure.cjs); this file only states the limits. Every control puts one old fault back into the new cart and the check
// it belongs to must then fail, so a limit that cannot fail is caught here.
//
// The statistics run on the cart translated to JavaScript (pinball_bots/ember_js.cjs, 30 to 150 times faster than the module);
// the translation is first proven exact against the web module (and the fallback module when given): every dumped field of
// every tick of 3 games each. Nothing here writes a file. ASCII only. Prints "pinball_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./pinball_bots/lib.cjs');
const C = require('./pinball_bots/checks.cjs');
const Q = require('./pinball_bots/measure.cjs');

const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const FALLBACK = process.argv[4] ? path.resolve(process.argv[4]) : '';
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();
const section = (name) => console.log('-- ' + name + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const src = L.readCart(REPO);
const pc = (a, p) => (a.length ? (100 * a.filter(p).length) / a.length : 0);
const ctl = (name) => C.CONTROLS[name](src);

// ---- 1. the translation is the module ----
async function parity() {
  section('parity: translated cart against the module(s)');
  let mean = 0, worst = 0, n = 0;
  for (const file of [MODULE, FALLBACK].filter(Boolean)) {
    const Mod = await L.openWeb(file);
    for (const [player, seed] of [['casual', 41], ['practiced', 42], ['mash', 43]]) {
      try {
        C.parity(Mod, src, player, seed, 1500, C.NORENDER);
      } catch (e) { check(false, 'parity ' + path.basename(file) + ': ' + e.message); }
    }
    if (file === MODULE) {   // control: one constant different on one side must be seen
      const Mod2 = Mod, a = L.webCart(Mod2, src, 5, { patches: C.NORENDER }), b = L.jsCart(C.CONTROLS.tooLively(src), 5, { patches: C.NORENDER });
      const bot = new L.Player('casual', 5); let s = a.tick(0), q = b.tick(0), seen = false;
      for (let i = 1; i < 1500 && !seen; i++) { const m = bot.mask(s); s = a.tick(m); q = b.tick(m); for (const k of L.NAMES) if (s[k] !== q[k]) seen = true; }
      check(seen, 'control: a changed constant on one side was not seen by the parity check');
    }
  }
  // the cost of a tick with the picture drawn, playing (the statistics run without it): 12,000 ticks of play
  const Mod = await L.openWeb(MODULE);
  for (const [player, seed] of [['casual', 51], ['practiced', 52]]) {
    const a = L.webCart(Mod, src, seed, { patches: [] }), bot = new L.Player(player, seed); let s = a.tick(0);
    for (let i = 1; i < 7000 && s.mode !== L.M.OVER; i++) s = a.tick(bot.mask(s));
    mean += a.units; n += a.ticks; worst = Math.max(worst, a.maxUnits);
  }
  mean = n ? mean / n : 0;
  console.log('   units a tick on the module: mean ' + Math.round(mean) + ', worst ' + worst);
  check(mean < 215000, 'mean cost of a tick ' + Math.round(mean) + ' (limit 215,000)');
  check(worst < 330000, 'worst tick ' + worst + ' (limit 330,000)');
}

// ---- 2. laps ----
async function laps(source, name) {
  const rows = await Q.runAll(source, ['casual', 'practiced'], 40, 301, { maxTicks: 12000 });
  const balls = rows.flatMap((r) => r.balls), best = balls.map((b) => Math.max(0, ...b.loops.map((l) => l.laps))), rep = balls.map((b) => b.routine.reps);
  const o = { two: pc(best, (x) => x >= 2), three: pc(best, (x) => x >= 3), r4: pc(rep, (x) => x >= 4), n: balls.length };
  console.log('   ' + name + ': ' + o.n + ' balls, a lap twice ' + o.two.toFixed(1) + ' %, three times ' + o.three.toFixed(1) + ' %, routine 4 times ' + o.r4.toFixed(1) + ' %');
  return o;
}

// ---- 3. a save from the old table ----
// Slots 0..4 hold the records of the old table; 5 is the table version, 6 the kept old best (constants.ember). The records
// start again on the new table and the old best is kept to show as OLD TABLE BEST; a later boot keeps what was earned since.
async function oldSave() {
  section('old save: the records start again, the old best is kept');
  for (const file of [MODULE, FALLBACK].filter(Boolean)) {
    const tag = path.basename(file) + ' ';
    const Mod = await L.openWeb(file);
    const slots = () => { const sp = Mod._ec_saves() >> 2; return Array.from({ length: 8 }, (_, i) => Mod.HEAP32[sp + i]); };
    const put = (v) => { const sp = Mod._ec_saves() >> 2; for (let i = 0; i < Mod._ec_save_count(); i++) Mod.HEAP32[sp + i] = i < v.length ? v[i] : 0; Mod._ec_saves_dirty(); };
    const boot = () => { Mod._ec_lb_reset(); Mod._ec_lb_set_enabled(0); Mod._ec_set_limits(50000000, 50000000, 256); Mod._ec_set_seed(7);
      const enc = new TextEncoder().encode(src), p = Mod._ec_src_buffer(enc.length); Mod.HEAPU8.set(enc, p);
      check(Mod._ec_load(enc.length, 1) === 0, tag + 'the cart loads');
      for (let i = 0; i < 3; i++) check(Mod._ec_tick(0) === 0, tag + 'a title tick runs clean'); };
    // an old save: records 91000, 40000, 30000, best multiball 3, best multiplier 5, no version
    put([91000, 40000, 30000, 3, 5]);
    boot();
    let v = slots();
    check(v[0] === 0 && v[1] === 0 && v[2] === 0 && v[3] === 0 && v[4] === 1, tag + 'old records cleared: ' + v.join(','));
    check(v[5] === 2 && v[6] === 91000, tag + 'version stamped and old best kept: ' + v.join(','));
    // the next boot keeps the new records, the old best stays
    put([5000, 0, 0, 1, 2, 2, 91000]);
    boot();
    v = slots();
    check(v[0] === 5000 && v[3] === 1 && v[4] === 2 && v[5] === 2 && v[6] === 91000, tag + 'a migrated save is kept as it is: ' + v.join(','));
    // a first install: nothing to keep
    put([]);
    boot();
    v = slots();
    check(v[0] === 0 && v[5] === 2 && v[6] === 0, tag + 'a fresh install keeps no old best: ' + v.join(','));
    // an old save that never played: the old best must not shrink on a second migration
    put([0, 0, 0, 0, 0, 0, 77000]);
    boot();
    v = slots();
    check(v[6] === 77000 && v[5] === 2, tag + 'an old best already kept survives: ' + v.join(','));
    // a save with a score on the old table and an old best kept earlier: the larger stays
    put([120000, 0, 0, 0, 0, 0, 77000]);
    boot();
    check(slots()[6] === 120000, tag + 'the larger old best is kept');
  }
}

async function main() {
  await parity();

  section('loops: casual and practiced, 40 games each');
  const lp = await laps(src, 'table');
  check(lp.n > 300, 'too few balls ' + lp.n);
  check(lp.two < 4, 'balls flying the same lap twice: ' + lp.two.toFixed(1) + ' % (limit 4)');
  check(lp.three < 0.5, 'balls flying the same lap 3 times: ' + lp.three.toFixed(1) + ' % (limit 0.5)');
  check(lp.r4 < 2, 'the same routine 4 times: ' + lp.r4.toFixed(1) + ' % (limit 2)');
  const old = await laps(ctl('oldLaw'), 'control oldLaw');
  check(old.two >= 4 && old.three >= 0.5, 'control oldLaw (old kicks, no losses) did not loop: ' + old.two.toFixed(1) + ' / ' + old.three.toFixed(1) + ' %');
  check(old.r4 >= 2, 'control oldLaw: routine 4 times only ' + old.r4.toFixed(1) + ' %');

  section('idle: every ball drains, every game ends');
  const idle = await Q.runAll(src, ['idle'], 150, 901, { maxTicks: 30000 });
  const longest = Math.max(...idle.flatMap((r) => r.balls.map((b) => b.ticks))) / 60;
  console.log('   150 idle games: longest ball ' + longest.toFixed(1) + ' s, games not ended ' + idle.filter((r) => r.score === null).length);
  check(longest < 40, 'an idle ball lasted ' + longest.toFixed(1) + ' s (limit 40)');
  check(idle.every((r) => r.score !== null), 'an idle game never ended');

  section('energy and walls on a dead table');
  const en = C.energyAndWalls(src, 400, 5);
  console.log('   rise ' + en.rise + ' px of height, closest ' + en.clear + ' px, escaped ' + en.escaped);
  check(en.rise < 0.6, 'a ball gained ' + en.rise + ' px of height from nowhere (limit 0.6)');
  check(en.clear > -0.4, 'a ball sank ' + (-en.clear) + ' px into a wall (limit 0.4)');
  check(en.escaped === 0, 'balls escaped into the lane: ' + en.escaped);
  for (const [name, bad] of [['tooLively', (e) => e.rise > 0.6], ['frictionReversed', (e) => e.rise > 0.6]]) {
    const e = C.energyAndWalls(ctl(name), 400, 5);
    check(bad(e), 'control ' + name + ' stayed under the limit: rise ' + e.rise);
  }

  section('nothing lies still');
  const dr = C.drainTimes(src, 5, [1, 2], 1500);
  console.log('   ' + dr.n + ' starts, slowest ' + dr.worst.ticks + ' ticks, stuck ' + dr.stuck.length);
  check(dr.stuck.length === 0 && !dr.worst.error, 'balls lie still: ' + JSON.stringify(dr.stuck.slice(0, 4)) + (dr.worst.error || ''));
  check(dr.worst.ticks < 400, 'a ball took ' + dr.worst.ticks + ' ticks to drain from rest (limit 400, about 6.7 s)');
  const tips = C.tipStarts(src, [1, 2, 3, 4, 5, 6, 7, 8], 1500);
  console.log('   ' + tips.n + ' starts on wall tips, slowest ' + tips.worst + ' ticks, held 2 s or more ' + tips.held);
  check(tips.held === 0 && tips.worst < 150, 'a ball rested on a wall tip: ' + tips.held + ' starts held 2 s, slowest ' + tips.worst + ' ticks at ' + JSON.stringify(tips.at) + ' (limit 150)');
  const tc = C.tipStarts(ctl('noCarry'), [1, 2, 3], 1500), dc = C.drainTimes(ctl('noCarry'), 5, [1, 2], 1500);
  check(tc.worst >= 150 && dc.worst.ticks >= 400, 'control noCarry: tips slowest ' + tc.worst + ', drain slowest ' + dc.worst.ticks);
  for (const name of ['oldRails', 'noPosts']) {
    const e = C.drainTimes(ctl(name), name === 'noPosts' ? 3 : 5, name === 'noPosts' ? [1, 2] : [1], 1500);
    check(e.stuck.length > 0, 'control ' + name + ': nothing stuck');
  }
  const bank = C.bankReset(src, 1500), cr = C.cradle(src, 1500);
  console.log('   bank reset ' + bank + ' ticks, cradle ' + cr.worst + ' ticks (held ' + cr.held + ' of ' + cr.of + ')');
  check(bank < 300, 'a ball wedged by the rising drop bank: ' + bank + ' ticks (limit 300)');
  check(cr.worst < 200, 'a ball cradled on a flipper took ' + cr.worst + ' ticks to drain (limit 200)');
  check(C.bankReset(ctl('noBackWall'), 1500) >= 300, 'control noBackWall: no wedge');
  check(C.cradle(ctl('oldRails'), 1500).worst >= 200, 'control oldRails: no cradle trap');

  section('shots: the flippers still reach the table');
  const sm = C.shotMap(src, 2, { speeds: [0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120] });
  const anySet = new Set(sm.flatMap((s) => Object.keys(s.any)));
  const want = ['bump0', 'bump1', 'bump2', 'rune0', 'rune1', 'rune2', 'drop0', 'drop1', 'drop2', 'drop3', 'spin', 'cruc', 'sling', 'lane0', 'lane1', 'lane2'];
  const missing = want.filter((k) => !anySet.has(k));
  for (const s of sm) console.log('   ' + s.side + ': ' + s.shots + ' shots, median speed ' + s.speed50 + ', first hits ' + Object.keys(s.first).length + ' kinds');
  console.log('   never reached: ' + (missing.join(' ') || 'nothing'));
  check(missing.length === 0, 'elements no flip ever reached: ' + missing.join(' '));
  for (const s of sm) check(Object.keys(s.first).length >= 7, 'side ' + s.side + ' reaches only ' + Object.keys(s.first).length + ' kinds first (limit 7)');

  section('launch: the same pull plays out differently');
  const ls = C.launchSpread(src, 60);
  console.log('   median px from the middle at 0.5, 1, 2, 3 s: ' + ls.median.join(', ') + '; places at 1 s: ' + ls.distinct[1]);
  check(ls.median[1] < 6, 'the launch is not repeatable enough at 1 s: ' + ls.median[1] + ' px (limit 6)');
  check(ls.median[3] > 25, 'the same launch is the same at 3 s: ' + ls.median[3] + ' px (limit 25)');
  check(ls.distinct[1] > 30, 'only ' + ls.distinct[1] + ' places at 1 s (limit 30)');
  const same = C.launchSpread(ctl('sameTable'), 60);
  check(same.distinct[1] <= 30, 'control sameTable: ' + same.distinct[1] + ' places at 1 s');

  await oldSave();

  section('ball search');
  const PROBE = [['    g_search_t = SEARCH_TICKS - 90;', '    g_search_t = SEARCH_TICKS - 90;\n    g_probe += 1;'], ['global g_search_t: i64 = 0;', 'global g_search_t: i64 = 0;\nglobal g_probe: i64 = 0;']];
  const probe = (s) => { for (const [a, b] of PROBE) { if (s.split(a).length !== 2) throw new Error('probe anchor missing: ' + a); s = s.replace(a, () => b); } return s; };
  const pushed = (s) => { const c = C.table(probe(s), 1, false), b = c.get('balls')[0]; C.put(c, 72, 140, 0, 0); c.set('g_search_t', 0); let hit = -1;
    for (let i = 0; i < 600; i++) { b.x = 72 * 256; b.y = 140 * 256; b.vx = 0; b.vy = 0; b.spin = 0; c.tick(0); if (c.get('g_probe') > 0 && hit < 0) hit = i; } return hit; };
  const at = pushed(src);
  console.log('   a ball held still is pushed at tick ' + at);
  check(at >= 400 && at < 440, 'ball search did not fire at about 7 s on a still ball: tick ' + at);
  check(pushed(src.replace(/const SEARCH_TICKS: i64 = \d+;/, 'const SEARCH_TICKS: i64 = 1000000000;')) === -1, 'control: with the search off the ball was pushed anyway');
  let fired = 0;
  for (const [player, seed] of [['casual', 1301], ['practiced', 1302]]) {
    for (let k = 0; k < 20; k++) { const c = L.jsCart(probe(src), seed + k * 3, { patches: C.NORENDER }); L.playGame(c, player, seed + k * 3, { maxTicks: 12000 }); fired += c.get('g_probe'); }
  }
  check(fired === 0, 'ball search fired ' + fired + ' times in 40 games of play (it must stay a safety net)');

  console.log('pinball_test: ' + (failures ? 'FAILED (' + failures + ')' : 'PASS') + ' in ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
  process.exit(failures ? 1 : 0);
}
main().catch((e) => { console.log('pinball_test: crashed: ' + (e && e.stack || e)); process.exit(1); });
