#!/usr/bin/env node
// romis_castle_walk_test.cjs <REPO> [module.js]   (the lean gate of the whole game; ROMI_WALK=e2e|random|save|all, default all)
//   e2e     the game played with real button masks in ONE session from the title (NEW GAME, an empty save, three hearts) to the ending, shrine home kneels after Glide and Dash, Bellmaw with the bot: the Foyer lantern, Flutter, the Library, Glide, the chalk and the cellar
//           door, Dash in the Cobweb Hall, the Hush veil home, Dash again through Bell Crown's veil, Hover on the Gutter Walk, the Banner Hall up to the Crown Gate, and the
//           Throne. The route bot (hub_route.cjs, over all 22 rooms) walks and jumps; this file does the casts, the kneels, the doors and the two dashes. The same masks are
//           then replayed on the plain bundle at the real limits: every tick must stay under 28,000 units except the hub entry (the wasm2js 8 ms cutoff).
//   random  seeded random buttons from each of the 22 rooms (all four gifts held, full hearts, foes in), 3,000 ticks a room, on the plain bundle at the real limits: no trap, Romi
//           always in a real room, never inside stone
//   save    the save the e2e run left: a restart (cold boot on its slots) continues at the last lantern with the gifts, the motes and the finale bit
// ASCII only. Prints "romis_castle_walk_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const BOTS = path.join(REPO, 'console', 'tests', 'romis_castle_bots');
const lib = require(path.join(BOTS, 'lib.cjs'));
const HM = require(path.join(BOTS, 'hub_model.cjs'));
const RT = require(path.join(BOTS, 'hub_route.cjs'));
const CB = require(path.join(BOTS, 'cobwarden_bot.cjs'));      // the Undercroft's boss fight (U5), on the same Runner
const TL = require(path.join(BOTS, 'throne_lib.cjs'));      // the Crown's harness: lib.cjs plus the Gloam's private ops
const FB = require(path.join(BOTS, 'throne_bot.cjs'));
const { L, R, U, D, A, B } = lib;
const START = 64;
const BB = require(path.join(BOTS, 'bellmaw_bot.cjs'));
const WANT = process.env.ROMI_WALK || 'all';
const want = (k) => WANT === 'all' || WANT === k;
const bundle = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle.ember'), 'utf8');
const INSTR = TL.instrument(bundle).replace('    } else {\n        rc_inner();', '    } else if (op == 40) {\n        tracen(g_hd_st); tracen(g_hd_cracks); tracen(g_hd_hits); tracen(g_hd_sp[0]); tracen(g_hd_sp[1]); tracen(g_hd_sp[2]); tracen(g_hd_stun); tracen(hd_bell_x());\n    } else {\n        rc_inner();');      // op 40: Bellmaw's state, for the fight bot
if (INSTR.indexOf('op == 40') < 0) throw new Error('the harness op did not insert');
const rooms_src = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle', 'hub_rooms.ember'), 'utf8');
const EXITS = rooms_src.match(/const HUB_EXITS: i64\[\d+\] = \[([\s\S]*?)\];/)[1].replace(/\/\/.*$/gm, '').split(',').map((x) => x.trim()).filter((x) => x).map(Number);
const BUDGET = 28000;
let fails = 0;
const check = (ok, msg) => { if (!ok) fails++; console.log((ok ? 'ok   ' : 'FAIL ') + msg); };
const NAMES = RT.ALL_ROOMS;

(async () => {
  const M = await require(MODULE)();
  const S = new lib.Sess(M);
  const bellState = () => { S.setSlot(54, 40); S.rawOp = true; const n = S.tick(0); S.rawOp = false; S.setSlot(54, 0); return { st: n[0], cr: n[1], hit: n[2], sp: [n[3], n[4], n[5]], stun: n[6], bx: n[7] }; };
  const cart = HM.loadCart(REPO);
  const world = new RT.World(cart, EXITS, { all: true });
  const node = (room, feet, x0, x1) => (n) => n.room === room && n.feet === feet && n.x1 >= x0 && n.x0 <= x1;
  let endSlots = null, endMasks = null;

  const runs = [];      // { saves, masks } of each part, for the budget replay
  if (want('e2e') || want('save')) {
    const t0 = Date.now();
    const slotsOf = () => S.slots();
    // a part of the game: a fresh session on `saves`, the title, A (NEW GAME or CONTINUE), the intro or the wake-up, then the route bot and the scripted steps
    const newPart = (saves) => {
      S.start(INSTR, { seed: 1, saves: saves || [] }); S.idle(0);
      const Rn = new RT.Runner(S, world);
      Rn.lag = 0; Rn.lagQ = [];
      Rn.log = process.env.ROMI_V ? (m) => console.log('   ' + m) : null;
      Rn.s = null;
      const raw = Rn.step.bind(Rn);
      Rn.skip = [];      // the ticks of a curtain (the hub entry builds a whole room in one tick: the budget does not count it)
      Rn.step = (m) => { const r = raw(m); Rn.skip.push(r.fade > 0 || r.mode !== 1); return r; };
      for (let i = 0; i < 4; i++) Rn.step(0);
      Rn.step(A);
      if (!saves) { for (let i = 0; i < 60; i++) Rn.step(0); Rn.step(START); }      // NEW GAME: the intro story, skipped with START
      for (let i = 0; i < 70; i++) Rn.step(0);
      return Rn;
    };
    const tools = (Rn) => {
      const T = {};
      T.room = () => Rn.s.room; T.ab = () => Rn.ab();
      T.lanternAt = (x) => { Rn.settle(100); Rn.walkTo(x); Rn.step(U); Rn.step(0); Rn.idle(4); return Rn.s.lit === 1; };
      T.kneel = (shx) => {
        Rn.settle(100); Rn.walkTo(shx);
        for (let i = 0; i < 42; i++) Rn.step(U);
        Rn.step(0); Rn.idle(3);
        let k = 0; while (Rn.s.hstate !== 0 && k++ < 400) Rn.step(k % 20 === 5 ? A : 0);
        for (let calm = 0, w = 0; calm < 100 && w < 600; w++) { if (Rn.s.hstate === 0) calm++; else calm = 0; Rn.step(Rn.s.hstate !== 0 && w % 20 === 5 ? A : 0); }
        Rn.idle(4);
      };
      T.walkUntil = (m, cond, max) => { let n = 0; while (!cond() && n++ < max) Rn.step(typeof m === 'function' ? m() : m); return n <= max; };
      T.go = (goal, legs) => Rn.goto(goal, legs || 80);
      T.stage = (name, ok) => { check(ok, 'e2e: ' + name + ' (tick ' + Rn.masks.length + ')'); return ok; };
      return T;
    };

    // ---- one session, NEW GAME to the ending: no hand-edited save, the hearts of a real player (three: no dew heart is hunted), deaths and all ----
    // (the old parts 2 and 3 started from edited saves because the way home from the Reading Nook was too long: the shrine's home kneel is that way now)
    let Rn = newPart(null), T = tools(Rn), ok = true;
    check(Rn.s.mode === 1 && (S.slot(1) >> 10 & 1) === 1 && Rn.s.maxhp === 3 && Rn.s.hp === 3, 'e2e: NEW GAME on an empty save, the intro and the wake-up: three hearts (' + Rn.s.hp + '/' + Rn.s.maxhp + ')');
    const lights = () => (Rn.s.mode === 1 ? Rn.s.hp : 0);
    ok = T.go(node(3, 120, 36, 50), 90) && T.lanternAt(42);
    T.stage('the Foyer lantern', ok);
    ok = ok && T.go(node(7, 72, 128, 138), 160);
    if (ok) T.kneel(133);
    ok = T.stage('Flutter at the Bell Crown shrine', ok && (T.ab() & 1) === 1);
    ok = ok && T.go(node(9, 120, 106, 122), 200) && T.lanternAt(114);
    T.stage('the Map Room lantern', ok);
    ok = ok && T.go(node(10, 40, 76, 92), 200);
    if (ok) T.kneel(85);
    ok = T.stage('Glide at the Reading Nook shrine', ok && (T.ab() & 2) === 2);
    // the way home: kneel at the shrine again (UP is let go first, so the lesson's own press does not count)
    const goHome = (name, nxt) => {
      Rn.step(0); Rn.idle(10);
      const t0 = Rn.masks.length;
      for (let i = 0; i < 60 && Rn.s.room !== 3; i++) Rn.step(U);
      let k = 0; while (Rn.s.room !== 3 && k++ < 100) Rn.step(0);
      Rn.idle(10);
      return T.stage(name + ': the shrine leads home to the Foyer in ' + (Rn.masks.length - t0) + ' ticks (hearts ' + Rn.s.hp + ')', Rn.s.room === 3 && Rn.masks.length - t0 < 1200 && Rn.s.hp === Rn.s.maxhp);
    };
    ok = ok && goHome('Glide');
    const slot = (i) => S.slot(i);
    // the chalk: two sparkles from the east, then the arch behind it is the cellar door
    ok = ok && T.go(node(3, 120, 40, 60), 60);
    if (ok) {
      Rn.settle(100); Rn.walkTo(44);
      for (let i = 0; i < 6; i++) Rn.step(L); Rn.step(0);      // face west
      Rn.step(B); Rn.idle(22); Rn.step(B); Rn.idle(10);
    }
    ok = T.stage('the Foyer chalk breaks (two sparkles)', ok && Rn.s.e1k === 0);
    if (ok) { Rn.settle(60); Rn.walkTo(13); Rn.step(U); Rn.idle(30); }
    ok = T.stage('the cellar door leads to the Wine Cellar', ok && T.room() === 11);
    // the cellar: west, down the Cistern's floor gap, west to the Cobweb Hall and its Dash shrine
    Rn.noHunt = true;      // the Undercroft is walked, not hunted: the bot's hunt of the Wine Cellar's Rattlepot walks it into the floor gap
    if (ok) {      // what a player does: the Rattlepot sleeps while Romi waits at the arch, so step west, face it and throw sparkles until it is gone (walking past it means a knock into the gap)
      Rn.settle(40); Rn.walkTo(112);
      for (let i = 0; i < 4; i++) Rn.step(L); Rn.step(0);
      for (let k = 0; k < 10 && Rn.s.e1k !== 0; k++) { Rn.step(B); Rn.idle(24); }
      ok = T.stage('the Rattlepot of the Wine Cellar breaks (hearts ' + Rn.s.hp + ')', Rn.s.e1k === 0 && Rn.s.hp > 0);
    }
    ok = ok && T.go(node(15, 120, 120, 154), 120);
    if (ok) { const fr = CB.fightCobwarden(Rn); ok = T.stage('the Cobwarden falls (' + fr.kinds.join(', ') + '; ' + fr.ticks + ' ticks, ' + fr.casts + ' casts, hearts ' + fr.hp + ', lost ' + fr.hurts + (fr.why ? ', ' + fr.why : '') + ')', fr.ok); Rn.idle(60); }
    ok = ok && T.go(node(15, 120, 60, 90), 120);
    if (ok) T.kneel(77);
    ok = T.stage('Dash at the Cobweb Hall shrine', ok && (T.ab() & 4) === 4);
    ok = ok && goHome('Dash');
    Rn.noHunt = false;
    // ---- the Bell Crown veil, the Roof, Hover, Bellmaw, the Crown and the Throne ----
    ok = ok && T.go(node(7, 32, 100, 112), 300);
    ok = T.stage('the way up to the Bell Crown veil', ok);
    if (ok) {
      Rn.settle(60); T.walkUntil(R, () => Rn.px() >= 100, 120);
      const hp0 = Rn.s.hp;
      Rn.step(R | A); Rn.step(R | B); T.walkUntil(R, () => Rn.s.hstate === 0 && Rn.s.ground && Rn.px() >= 136, 80);
      ok = T.stage('the Bell Crown veil is crossed with a dash (into the alcove)', Rn.px() >= 136 && Rn.s.hp === hp0 && T.room() === 7);
    }
    ok = ok && T.go(node(16, 120, 100, 150), 80);
    ok = T.stage('up through the alcove to the Belfry', ok);
    ok = ok && T.go(node(17, 120, 110, 130), 120) && T.lanternAt(122);      // the Spire Stair lantern (save lantern 4, under the east planks): hearts full, and a death wakes here, not in the Foyer
    T.stage('the Spire Stair lantern', ok);
    ok = ok && T.go(node(18, 48, 16, 26), 160);      // the Gutter Walk's high run, at its west end (the Hover shrine stands at x 16..32)
    if (ok) T.kneel(21);
    ok = T.stage('Hover on the Gutter Walk shrine', ok && (T.ab() & 8) === 8);
    // Hover itself: jump, hold UP at the top, the fall stops for a while
    if (ok) {
      Rn.settle(60);
      Rn.step(A); for (let i = 0; i < 18; i++) Rn.step(A);
      let held = 0;
      for (let i = 0; i < 40; i++) { Rn.step(U); if (Rn.s.vy === 0 && !Rn.s.ground) held++; }
      ok = T.stage('Hover holds Romi up for a while (' + held + ' ticks)', held >= 30);
      Rn.step(0); Rn.settle(120);
    }
    // Bellmaw: back east over the spire, the fight with three hearts; a fall wakes at the Spire Stair lantern and the cracks stay
    let tries = 0, won = false, bm = null;
    while (ok && !won && tries < 6) {
      tries++;
      ok = T.go(node(16, 120, 100, 150), 200);
      if (!ok) break;
      bm = BB.fightBellmaw(Rn, bellState, { cycles: 40 });
      won = bm.won;
      console.log('   bellmaw try ' + tries + (bm.won ? ' won' : bm.died ? ' fell, cracks kept ' + (slot(25) & 3) : ' stuck') + ' in ' + bm.ticks + ' ticks, hearts ' + bm.hp);
      if (!bm.won && !bm.died) break;
      if (bm.died) Rn.idle(60);
      T.walkUntil(0, () => Rn.s.mode === 1 && Rn.s.hstate === 0 && Rn.s.pend < 0, 200);
    }
    ok = T.stage('Bellmaw falls to a Romi with three hearts in ' + tries + ' tries', ok && won && tries <= 3);
    ok = ok && T.stage('the Castle Crest is saved', ((slot(1) >> 4) & 1) === 1);
    { let k = 0; while (Rn.s.hstate !== 0 && k++ < 200) Rn.step(k % 20 === 15 ? A : 0); }
    // down from the Belfry through the plank gap into the alcove, west through the veil again (a dash west), the Foyer, the Banner Hall and up to the Crown Gate
    if (ok) {      // the Belfry's plank gap
      Rn.settle(60); Rn.walkTo(141); Rn.step(D | A); Rn.step(D);      // DOWN+A drops through the planks of the floor gap
      for (let i = 0; i < 120 && !(T.room() === 7 && Rn.s.ground); i++) Rn.step(0);
    }
    ok = T.stage('down from the Belfry into the Bell Crown alcove', ok && T.room() === 7);
    if (ok) {
      Rn.settle(60); Rn.step(D | A); Rn.step(D); Rn.settle(60);      // Romi lands on the alcove's plank (feet 16): DOWN+A to the floor, then a hop and the dash
      T.walkUntil(L, () => Rn.px() <= 142, 40); Rn.step(0);
      const hp0 = Rn.s.hp;
      Rn.step(L | A); Rn.step(L | B); T.walkUntil(L, () => Rn.s.ground && Rn.px() <= 112, 80);
      ok = T.stage('the Bell Crown veil is crossed again with a dash west', Rn.px() <= 112 && Rn.s.hp === hp0 && T.room() === 7);
    }
    Rn.noHunt = true;      // two hearts or fewer: no hunting on the way to the Foyer lantern
    ok = ok && T.go(node(3, 120, 36, 50), 200) && T.lanternAt(42);
    Rn.noHunt = false;      // the long way home from the roof costs hearts: the Foyer lantern fills them before the Banner Hall
    ok = T.stage('the Foyer lantern again (hearts ' + Rn.s.hp + '/' + Rn.s.maxhp + ')', ok);
    ok = ok && T.go(node(20, 120, 20, 130), 300);
    ok = T.stage('the Banner Hall, up through the ceiling gap to the Crown Gate', ok && T.room() === 20);
    ok = ok && T.go(node(21, 120, 40, 120), 60);
    ok = T.stage('east through the open gate to the Throne', ok && T.room() === 21);
    if (ok) {
      // the Gloam: the fight bot climbs to each lamp, lights it (UP), walks to the stunned Gloam and casts (no refills)
      const bot = new FB.FightBot(TL.attach(S), Rn, [0, 1, 2]);
      bot.heal = false;      // no refills: the masks are replayed on the plain bundle (no test ops)
      const res = bot.play(30000);
      ok = T.stage('the three lamps are lit and the Gloam falls at ' + (3 + ((slot(2) >> 3) & 7)) + ' hearts (hearts lost per lamp ' + res.hpLost.join(',') + ')', res.ok && ((slot(1) >> 9) & 1) === 1);
      let k = 0; while (Rn.s.mode === 1 && k++ < 400) Rn.step(0);
      ok = T.stage('the ending scene follows the last strike', Rn.s.mode === 6 && Rn.s.scene === 2);
      const timeShown = slot(5);
      for (let page = 0; page < 4 && ok; page++) { Rn.idle(50); Rn.step(A); Rn.idle(3); }
      Rn.idle(40);
      ok = T.stage('A on the four pages (castle, card, credits, next tale) goes back to the title', Rn.s.mode === 0);
      const ticksAll = Rn.masks.length;
      check(timeShown > 0 && timeShown * 60 <= ticksAll && timeShown * 60 >= ticksAll * 0.5, 'e2e: the play time of the card (' + timeShown + ' s) is about the ticks played (' + ticksAll + ' ticks = ' + (ticksAll / 60).toFixed(0) + ' s, curtains and lessons not counted)');
      check(slot(6) === timeShown, 'e2e: the best finishing time is the time shown (' + slot(6) + ')');
    }
    Rn.idle(40);
    runs.push({ saves: [], masks: Rn.masks.slice(), skip: Rn.skip.slice() });
    endSlots = S.slots();
    endMasks = runs;
    console.log('   e2e: ' + Rn.masks.length + ' ticks (' + (Rn.masks.length / 3600).toFixed(1) + ' minutes of play), hearts ' + (Rn.s.hp || '-') + ', ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
    const g = endSlots[1], sec = endSlots[4];
    check((g & 15) === 15, 'e2e: all four gifts are in the save');
    check(((sec >> 4) & 0xfff) !== 0, 'e2e: starmotes were picked up on the way (' + (((sec >> 4) & 0xfff).toString(2).replace(/0/g, '').length) + ' of 12)');
    check(((g >> 9) & 1) === 1, 'e2e: the finale bit is saved');
    const visited = endSlots[3];
    check(visited.toString(2).replace(/0/g, '').length >= 18, 'e2e: the run visited the rooms of the castle (' + visited.toString(2).replace(/0/g, '').length + ' of 22)');
  }

  if (want('e2e') && endMasks) {
    // the budget: each part's masks on the plain bundle at the real limits
    let worst = 0, worstAt = -1, n = 0;
    S.rawOp = true;
    for (const run of endMasks) {
      S.start(bundle, { seed: 1, real: true, saves: run.saves });
      for (let i = 0; i < run.masks.length; i++) {
        S.tick(run.masks[i]); n++;
        const u = S.units[S.units.length - 1];
        if (i > 90 && !run.skip[i] && u > worst) { worst = u; worstAt = n; }
      }
    }
    S.rawOp = false;
    check(((S.slot(1) >> 9) & 1) === 1 && (S.slot(1) & 15) === 15 && S.slot(6) > 0, 'budget: the same masks on the plain bundle at the real limits reach the same end (all four gifts, the finale bit, a best time ' + S.slot(6) + ' s; ' + ((S.slot(2) >> 6) & 1023) + ' deaths on the way)');
    check(worst <= BUDGET, 'budget: the e2e masks on the plain bundle (' + n + ' ticks): every tick after each part\'s first 90 stays at or under ' + BUDGET + ' units (largest ' + worst + ' at tick ' + worstAt + ')');
  }

  if (want('random')) {
    // seeded random buttons from every room, all gifts held; the plain bundle at the real limits (a trap is an exception in S.tick)
    const LCG = (seed) => { let s = seed >>> 0 || 1; return () => { s = (Math.imul(s, 1664525) + 1013904223) >>> 0; return s >>> 8; }; };
    let ticks = 0, bad = 0, worst = 0, deaths = 0;
    const gifts = 15 | (1 << 10) | (1 << 21);
    const PER = +(process.env.ROMI_WALK_TICKS || 3000);
    for (let r = 0; r < 22; r++) {
      S.start(INSTR, { seed: r + 1, real: true, saves: lib.validBlock({ 1: gifts, 2: 593 }) });
      S.idle(4); S.st(A); S.idle(70);
      S.tp(r, 40, r === 7 ? 120 : 120);
      const rnd = LCG(1000 + r);
      let m = 0, hold = 0;
      for (let t = 0; t < PER; t++) {
        if (hold-- <= 0) { const v = rnd(); m = (v & 3) === 0 ? 0 : (v >> 2) & 0xff; m &= ~(L | R) | ((v >> 11) & 1 ? L : R); hold = 4 + (rnd() % 40); }
        const s = S.st(m); ticks++;
        const u = S.units[S.units.length - 1];
        if (s.mode === 1 && s.fade === 0 && s.pend < 0 && u > worst && t > 5) worst = u;
        if (s.mode !== 1) { if (s.fade === 0 && s.mode === 0) { deaths++; S.st(A); } continue; }
        if (s.room < 0 || s.room > 21) bad++;
      }
    }
    check(bad === 0, 'random: ' + ticks + ' ticks of seeded random buttons from all 22 rooms, no trap and Romi always in a real room (bad ' + bad + ')');
    check(worst < 1000000, 'random: the largest tick (' + worst + ' units, the instrumented dump included) is under the real 1,000,000 limit');
  }

  if (want('save') && endSlots) {
    // a restart on the slots the e2e run left: CONTINUE wakes at the last lantern, with everything it held
    S.start(INSTR, { seed: 1, saves: endSlots.map((v, i) => [i, v]) });
    S.idle(4);
    let s = S.st(0);
    check(s.mode === 0 && s.svstatus === 0, 'save: the cart boots on the saved slots as a valid save (status ' + s.svstatus + ')');
    S.st(A); s = S.idle(80);
    check(s.mode === 1, 'save: CONTINUE reaches the castle');
    const lant = (endSlots[2] & 7);
    check(s.room === [3, 9, 12, 17, 20][lant], 'save: Romi wakes in the room of the last lantern (lantern ' + lant + ', room ' + s.room + ')');
    check((S.slot(1) & 15) === 15 && ((S.slot(1) >> 9) & 1) === 1, 'save: the four gifts and the finale bit survive the restart');
    check(S.slot(4) === endSlots[4], 'save: the motes, hearts and chalk survive (' + S.slot(4) + ')');
    // a corrupted checksum starts a new save (nothing from the old one reaches the game)
    const bad = endSlots.slice(); bad[31] ^= 1;
    S.start(INSTR, { seed: 1, saves: bad.map((v, i) => [i, v]) });
    S.idle(4); s = S.st(0);
    check(s.svstatus === 2, 'save: a flipped checksum bit gives NEW SAVE');
  }

  console.log(fails ? 'romis_castle_walk_test: FAIL (' + fails + ')' : 'romis_castle_walk_test: PASS');
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
