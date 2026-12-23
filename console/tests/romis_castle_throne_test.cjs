#!/usr/bin/env node
// romis_castle_throne_test.cjs <REPO>   the Crown: F1's gate and checkpoint, the Gloam's rules, the lamps and their save, the ending, the save of a beaten Gloam, the fight played by the fight bot, random buttons in F2
// at every phase, and the tick budget of the fight (ASCII only). Prints "romis_castle_throne_test: PASS".
// Needs the committed web module (it plays the bundle under node; nothing is rebuilt). ROMI_THROUNE=quick skips the long fight and the random runs.
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const BOTS = path.join(REPO, 'console', 'tests', 'romis_castle_bots');
const TL = require(path.join(BOTS, 'throne_lib.cjs'));
const HM = require(path.join(BOTS, 'hub_model.cjs'));
const RT = require(path.join(BOTS, 'hub_route.cjs'));
const FB = require(path.join(BOTS, 'throne_bot.cjs'));
const { L, R, U, D, A, B } = TL.lib;
const QUICK = process.env.ROMI_THRONE === 'quick';
const BUDGET = 28000;
let fails = 0;
const check = (ok, msg) => { if (!ok) fails++; console.log((ok ? 'ok   ' : 'FAIL ') + msg); };
const GIFTS = 15 | (1 << 10) | (1 << 8) | (1 << 21);
const CREST = 16;
const save = (prog, extra) => TL.lib.validBlock(Object.assign({ 1: prog, 2: 4 << 3, 3: (1 << 20) | (1 << 21) }, extra || {}));      // seven hearts, the Crown's rooms visited

(async () => {
  const T = await TL.open(REPO);
  const S = T.S;
  const slot = (i) => S.slot(i);

  // ---- F1: the gate is a wall until the Castle Crest is held; UP at it reads the sign ----
  T.start(save(GIFTS));
  T.tp(20, 100, 120);
  let s = null;
  for (let i = 0; i < 90; i++) s = T.step(R);
  check(s.room === 20 && s.x / 256 <= 131, 'gate: without the crest Romi is stopped by the gate (x ' + (s.x / 256).toFixed(1) + ')');
  check(s.hmsg > 0 && s.hmsgid === 40, 'gate: the toast says NEEDS A CREST (message ' + s.hmsgid + ')');
  T.step(0); s = T.step(U); T.run(0, 2); s = T.step(0);
  check(s.hstate === 3 && s.scroll === 41, 'gate: UP at the gate opens the sign (scroll ' + s.scroll + ')');
  T.start(save(GIFTS | CREST));
  T.tp(20, 100, 120);
  for (let i = 0; i < 120 && s.room === 20; i++) s = T.step(R);
  check(s.room === 21, 'gate: with the crest Romi walks through to the Throne');
  check(((slot(2) & 7) === 4), 'checkpoint: entering the Throne lights the lantern at the gate (lantern ' + (slot(2) & 7) + ')');

  // ---- both ways between the rooms: F2 west to F1, F1 down through the planks to the Banner Hall, the Banner Hall up to F1 ----
  T.start(save(GIFTS | CREST));
  T.tp(21, 20, 120);
  for (let i = 0; i < 100 && s.room === 21; i++) s = T.step(L);
  T.run(0, 20); s = T.step(0);
  check(s.room === 20 && s.hp === s.maxhp, 'exits: west out of the Throne into the Crown Gate (room ' + s.room + ')');
  T.tp(20, 28, 120); T.run(0, 3);
  T.step(D | A); T.run(D, 6);
  for (let i = 0; i < 60 && s.room === 20; i++) s = T.step(0);
  T.run(0, 40); s = T.step(0);
  check(s.room === 6 && s.hp === s.maxhp, 'exits: down through the planks of the Crown Gate into the Banner Hall (room ' + s.room + ')');
  T.tp(6, 24, 16); T.run(0, 3);
  T.step(A); T.run(A, 30);
  for (let i = 0; i < 60 && s.room === 6; i++) s = T.step(0);
  T.run(0, 60); s = T.step(0);
  check(s.room === 20 && s.ground && s.hp === s.maxhp, 'exits: up through the Banner Hall ceiling gap onto the floor of the Crown Gate (room ' + s.room + ', ground ' + s.ground + ')');

  // ---- the checkpoint: a death in F2 wakes in front of the gate, the lit lamps stay ----
  T.start(save(GIFTS | CREST, { 26: 1 }));
  T.tp(21, 6, 120);
  T.run(0, 3);
  let g = T.gl();
  check(g.lamps === 1 && g.st === 0, 'lamps: a save with lamp W lit holds it (lamps ' + g.lamps + ', the Gloam perched)');
  T.op(39); T.run(0, 80); s = T.run(0, 10);
  check(s.room === 20 && s.mode === 1 && s.hp === s.maxhp, 'checkpoint: a death in the Throne wakes at the lantern in the Crown Gate with full hearts (room ' + s.room + ')');
  T.tp(21, 6, 120); T.run(0, 3); g = T.gl();
  check(g.lamps === 1 && g.wingE === 1, 'lamps: back in the Throne the lit lamp is still lit (lamps ' + g.lamps + ')');

  // ---- the rules of the fight ----
  T.start(save(GIFTS | CREST));
  T.tp(21, 76, 96); T.setGl(5, 0, 0); T.op(33, 80, 52);
  T.step(0); T.step(U); T.step(B); T.run(0, 3);
  g = T.gl();
  check(g.hits === 0 && g.st === 5, 'rules: a sparkle at the flying Gloam clinks off (strikes ' + g.hits + ')');
  s = T.step(0);
  check(s.hmsgid === 41, 'rules: and the toast says LIGHT A LAMP (message ' + s.hmsgid + ')');
  // the stun: three sparkles from the floor end it, the lamp stays lit and is saved
  T.start(save(GIFTS | CREST));
  T.tp(21, 44, 120); T.setGl(10, 0, 0, 0); T.op(33, 80, 110);
  T.run(R, 2); T.run(0, 3);
  for (let k = 0; k < 3; k++) { T.step(B); T.run(0, 20); }
  g = T.gl();
  check(g.st === 1 && g.lamps === 1 && (slot(26) & 7) === 1, 'rules: three sparkles end the stun, lamp W stays lit and is saved (state ' + g.st + ', lamps ' + g.lamps + ', slot ' + (slot(26) & 7) + ')');
  // a dash strikes it too
  T.start(save(GIFTS | CREST));
  T.tp(21, 40, 120); T.setGl(10, 0, 0, 1); T.op(33, 80, 110);
  T.run(0, 3); T.step(R | A); T.run(R | A, 4); T.step(R | B); T.run(R, 14); g = T.gl();
  check(g.hits >= 1 || g.lamps === 2, 'rules: a dash into the stunned Gloam strikes it (strikes ' + g.hits + ')');
  // the lamp fades when the strikes are not made
  T.start(save(GIFTS | CREST));
  T.tp(21, 6, 120); T.setGl(10, 598, 0, 2); T.op(33, 80, 110);
  T.run(0, 5); g = T.gl();
  check(g.st === 1 && g.lamps === 0 && (slot(26) & 7) === 0, 'rules: after the stun runs out the lamp fades and nothing is saved (state ' + g.st + ')');
  // the phases: the sequence of attacks of phase 0 starts with the dust rain, a swoop follows
  T.start(save(GIFTS | CREST));
  T.tp(21, 6, 120); T.setGl(2, 1000, 0); T.step(0);
  g = T.gl(); check(g.st === 3, 'phases: phase 0 opens with the dust rain (state ' + g.st + ')');
  T.start(save(GIFTS | CREST));
  T.tp(21, 6, 120); T.setGl(2, 1000, 3); T.step(0); g = T.gl();
  check(g.st === 7, 'phases: phase 2 opens with the ring of dust (state ' + g.st + ')');

  // ---- the ending and a beaten Gloam ----
  T.start(save(GIFTS | CREST | (1 << 9), { 26: 7 }));
  T.tp(21, 130, 104); T.run(0, 3); g = T.gl();
  check(g.st === 13 && g.lamps === 7, 'ending: a beaten Gloam stays gone (state ' + g.st + ', three lamps lit)');
  T.step(0); T.step(U); T.run(0, 60); g = T.gl();
  check(g.mode === 6 && g.scene === 2, 'ending: UP at the throne plays the ending scene again (mode ' + g.mode + ', scene ' + g.scene + ')');
  for (let page = 0; page < 4; page++) {      // the castle, the finished card, the credits, the next tale
    T.run(0, 50); g = T.gl();
    check(g.page === page, 'ending: page ' + page + ' of the scene (' + g.page + ')');
    T.step(A); T.run(0, 3);
  }
  T.run(0, 40); g = T.gl();
  check(g.mode === 0, 'ending: A on the last page goes back to the title (mode ' + g.mode + ')');
  // CONTINUE after the ending wakes in front of the gate
  S.setSlot(54, 0);
  for (let i = 0; i < 4; i++) T.step(0);
  T.step(A); s = T.run(0, 80);
  check(s.mode === 1 && s.room === 20, 'ending: CONTINUE after the ending wakes in the Crown Gate (room ' + s.room + ')');

  // ---- random buttons in F1 and in F2 at every phase, the real limits ----
  if (!QUICK) {
    const LCG = (seed) => { let x = seed >>> 0 || 1; return () => { x = (Math.imul(x, 1664525) + 1013904223) >>> 0; return x >>> 8; }; };
    let ticks = 0, bad = 0, worst = 0;
    for (const [room, lamps] of [[20, 0], [21, 0], [21, 1], [21, 3], [21, 7]]) {
      S.start(T.ins, { seed: room + lamps, real: true, saves: save(GIFTS | CREST | (lamps === 7 ? 1 << 9 : 0), { 26: lamps }) });
      S.idle(4); S.st(A); S.idle(70);
      S.tp(room, 10, 120);
      const rnd = LCG(77 + lamps * 5 + room);
      let m = 0, hold = 0;
      for (let t = 0; t < 9000; t++) {
        if (hold-- <= 0) { const v = rnd(); m = (v & 3) === 0 ? 0 : (v >> 2) & 0xff; m &= ~(L | R) | ((v >> 11) & 1 ? L : R); hold = 4 + (rnd() % 40); }
        s = S.st(m); ticks++;
        const u = S.units[S.units.length - 1];
        if (s.mode === 1 && s.fade === 0 && s.pend < 0 && u > worst && t > 5) worst = u;
        if (s.mode !== 1) { if (s.fade === 0 && s.mode === 0) S.st(A); continue; }
        if (s.room < 0 || s.room > 21) bad++;
      }
    }
    check(bad === 0, 'random: ' + ticks + ' ticks of random buttons in the Crown at every phase: no trap, Romi always in a real room (bad ' + bad + ')');
    check(worst < 1000000, 'random: the largest tick (' + worst + ' units, the dump included) is under the real limit');
  }

  // ---- the fight played by the fight bot with real masks, from CONTINUE at the gate's lantern ----
  if (!QUICK) {
    const rooms_src = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle', 'hub_rooms.ember'), 'utf8');
    const EXITS = rooms_src.match(/const HUB_EXITS: i64\[\d+\] = \[([\s\S]*?)\];/)[1].replace(/\/\/.*$/gm, '').split(',').map((x) => x.trim()).filter((x) => x).map(Number);
    const world = new RT.World(HM.loadCart(REPO), EXITS, { all: true });
    const order = [2, 0, 1];
    const sv = save(GIFTS | CREST, { 2: (4 << 3) | 4 });      // seven hearts, the last lantern the one at the gate (lantern 4), F1 visited
    S.start(T.ins, { seed: 1, saves: sv });
    S.idle(0);
    const Rn = new RT.Runner(S, world);
    Rn.lag = 0; Rn.lagQ = []; Rn.log = null; Rn.s = null; Rn.skip = [];
    const raw = Rn.step.bind(Rn);
    Rn.step = (m) => { const r = raw(m); Rn.skip.push(r.fade > 0 || r.mode !== 1); return r; };
    for (let i = 0; i < 4; i++) Rn.step(0);
    Rn.step(A); for (let i = 0; i < 70; i++) Rn.step(0);
    check(Rn.s.room === 20, 'fight: CONTINUE wakes at the lantern in front of the gate (room ' + Rn.s.room + ')');
    for (let k = 0; k < 200 && Rn.s.room === 20; k++) Rn.step(R);      // east from the lantern, through the open gate (the route bot would climb the planks after the Candlesnail)
    Rn.idle(30);
    check(Rn.s.room === 21 && Rn.s.hp === Rn.s.maxhp, 'fight: Romi walks through the open gate into the Throne with every heart (room ' + Rn.s.room + ', hearts ' + Rn.s.hp + ')');
    const bot = new FB.FightBot(T, Rn, order);
    bot.heal = false;      // no refills: the same masks are replayed on the plain bundle, which has no test ops
    if (process.env.ROMI_V) bot.log = (m) => console.log('   ' + m);
    const res = bot.play(30000);
    check(res.ok, 'fight: the three lamps are lit in the order ' + order.join(',') + ' and the Gloam falls (hearts lost per lamp ' + res.hpLost.join(',') + ', ' + res.ticks + ' ticks)');
    g = T.gl();
    check(((slot(1) >> 9) & 1) === 1 && (slot(26) & 7) === 7, 'fight: the finale bit and the three lamps are in the save');
    let k = 0; while (T.gl().mode === 1 && k++ < 400) Rn.step(0);
    g = T.gl();
    check(g.mode === 6 && g.scene === 2, 'fight: the last strike ends in the ending scene (mode ' + g.mode + ')');
    // the budget: the same masks on the plain bundle at the real limits
    S.rawOp = true;
    S.start(TL.lib.instrument ? fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle.ember'), 'utf8') : '', { seed: 1, real: true, saves: sv });
    let worst = 0, at = -1;
    for (let i = 0; i < Rn.masks.length; i++) {
      S.tick(Rn.masks[i]);
      const u = S.units[S.units.length - 1];
      if (i > 90 && !Rn.skip[i] && u > worst) { worst = u; at = i; }
    }
    S.rawOp = false;
    check(worst <= BUDGET, 'budget: the fight\'s ' + Rn.masks.length + ' ticks on the plain bundle at the real limits: the largest tick is ' + worst + ' units (tick ' + at + '), the bound ' + BUDGET);
  }

  console.log(fails ? 'romis_castle_throne_test: FAIL (' + fails + ')' : 'romis_castle_throne_test: PASS');
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
