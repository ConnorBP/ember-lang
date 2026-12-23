#!/usr/bin/env node
// romis_castle_roof_test.cjs <REPO> [module.js]   (the Roof and the Broken Bridge: R3 Belfry, R2 Spire Stair, R1 Gutter Walk, D2; ROMI_ROOF=route|boss|boss3|veil|bridge|random|all, default all)
//   route    from the Spire Stair lantern (CONTINUE at lantern 4, Flutter Glide Dash): the route bot walks west up the stair, over the spire and along the gutter runs to the Hover shrine, kneels
//            (Hover learned), walks back east over the spire to the Belfry, and the same masks are replayed on the plain bundle: every tick stays under the web budget
//   veil     the Spire Stair's bell turret: a walk into the veil is bounced, a dash through it reaches the mote
//   boss     Bellmaw: asleep without Hover, woken by the rope with it; a scripted fight (socket, clapper) wins in three stuns and saves the Castle Crest (bit 4) and bit 18; a restart keeps it
//   bridge   D2: from the west door by the stair to the bridgehead, a glide over the gap to the far tower and the mote, the vent lifts a gliding Romi, and the way back; flutter alone cannot cross
//   random   seeded random buttons in the four rooms (all gifts), no trap, Romi always in a real room
// ASCII only. Prints "romis_castle_roof_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const BOTS = path.join(REPO, 'console', 'tests', 'romis_castle_bots');
const lib = require(path.join(BOTS, 'lib.cjs'));
const HM = require(path.join(BOTS, 'hub_model.cjs'));
const RT = require(path.join(BOTS, 'hub_route.cjs'));
const { L, R, U, D, A, B } = lib;
const WANT = process.env.ROMI_ROOF || 'all';
const want = (k) => WANT === 'all' || WANT === k;
const bundle = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle.ember'), 'utf8');
// the harness gets two ops of its own (30: Bellmaw's state, 31: the wind vent's) beside the common ones
const INSTR = lib.instrument(bundle).replace('    } else {\n        rc_inner();', '    } else if (op == 31) {\n        g_hub_hp = 1; g_hub_inv = 0; hub_hurt(1);\n    } else if (op == 30) {\n        tracen(g_hd_st); tracen(g_hd_cracks); tracen(g_hd_hits); tracen(g_hd_sp[0]); tracen(g_hd_sp[1]); tracen(g_hd_sp[2]); tracen(g_hd_stun); tracen(hd_bell_x());\n    } else {\n        rc_inner();');
if (INSTR.indexOf('op == 30') < 0) throw new Error('the harness op did not insert');
const rooms_src = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle', 'hub_rooms.ember'), 'utf8');
const EXITS = rooms_src.match(/const HUB_EXITS: i64\[\d+\] = \[([\s\S]*?)\];/)[1].replace(/\/\/.*$/gm, '').split(',').map((x) => x.trim()).filter((x) => x).map(Number);
const BUDGET = 28000;
let fails = 0;
const check = (ok, msg) => { if (!ok) fails++; console.log((ok ? 'ok   ' : 'FAIL ') + msg); };
const GIFTS = 7 | (1 << 10) | (1 << 15) | (1 << 21);      // Flutter Glide Dash; intro seen; the first lantern lit; the gifts notice shown
const POS_R2 = 3 | (2 << 3);                              // last lantern 4 (the Spire Stair), five hearts

(async () => {
  const M = await require(MODULE)();
  const S = new lib.Sess(M);
  const cart = HM.loadCart(REPO);
  const world = new RT.World(cart, EXITS, { all: true });
  const node = (room, feet, x0, x1) => (n) => n.room === room && n.feet === feet && n.x1 >= x0 && n.x0 <= x1;
  const bs = () => { S.setSlot(54, 30); S.rawOp = true; const n = S.tick(0); S.rawOp = false; S.setSlot(54, 0); return { st: n[0], cr: n[1], hit: n[2], sp: [n[3], n[4], n[5]], stun: n[6], bx: n[7] }; };
  const newPart = (saves, startMasks) => {
    S.start(INSTR, { seed: 1, saves }); S.idle(0);
    const Rn = new RT.Runner(S, world);
    Rn.lag = 0; Rn.lagQ = []; Rn.s = null;
    const raw = Rn.step.bind(Rn);
    Rn.skip = [];
    let lastHp = -1;
    Rn.step = (m) => { const r = raw(m); Rn.skip.push(r.fade > 0 || r.mode !== 1); if (process.env.ROMI_V && r.mode === 1 && r.hp < lastHp) { const near = [0, 1, 2, 3, 4, 5].filter((i) => r['e' + i + 'k'] !== 0).map((i) => 'k' + r['e' + i + 'k'] + '@' + r['e' + i + 'x'] + ',' + r['e' + i + 'y']).join(' '); console.log('   hit t=' + Rn.masks.length + ' room ' + r.room + ' x ' + (r.x / 256).toFixed(0) + ' feet ' + (Math.floor(r.y / 256) + 10) + ' hp ' + lastHp + '->' + r.hp + ' | ' + near); } if (r.mode === 1) lastHp = r.hp; return r; };
    for (let i = 0; i < 4; i++) Rn.step(0);
    Rn.step(A); for (let i = 0; i < 70; i++) Rn.step(0);
    return Rn;
  };
  const kneel = (Rn, shx) => {
    Rn.settle(100); Rn.walkTo(shx);
    for (let i = 0; i < 42; i++) Rn.step(U);
    Rn.step(0); Rn.idle(3);
    let k = 0; while (Rn.s.hstate !== 0 && k++ < 400) Rn.step(k % 20 === 5 ? A : 0);
    Rn.idle(4);
  };
  const runs = [];

  // ---------------- route: the Roof end to end and back ----------------
  if (want('route') || want('boss')) {
    const save = lib.validBlock({ 1: GIFTS, 2: POS_R2, 3: 1 << 17 });
    let Rn = newPart(save);
    check(Rn.s.room === 17, 'route: CONTINUE wakes at the Spire Stair lantern (room ' + Rn.s.room + ')');
    // up the west stair, over the spire, down and west along the gutters: the Hover shrine (the high run, feet 48, west end)
    let ok = Rn.goto(node(18, 48, 16, 26), 140);
    check(ok && Rn.s.room === 18, 'route: from the Spire Stair over the spire to the Gutter Walk\'s high run (hearts ' + Rn.s.hp + ')');
    if (ok) kneel(Rn, 21);
    check(ok && (Rn.ab() & 8) === 8, 'route: kneeling at the shrine teaches Hover');
    if (ok) {
      Rn.settle(60);
      Rn.step(A); for (let i = 0; i < 18; i++) Rn.step(A);
      let held = 0;
      for (let i = 0; i < 40; i++) { Rn.step(U); if (Rn.s.vy === 0 && !Rn.s.ground) held++; }
      check(held >= 30, 'route: Hover holds Romi up at the shrine (' + held + ' ticks)');
      Rn.step(0); Rn.settle(120);
    }
    // and back: east along the gutters, over the spire, to the Belfry's floor
    ok = ok && Rn.goto(node(16, 120, 100, 135), 160);
    check(ok && Rn.s.room === 16, 'route: back east over the spire into the Belfry (hearts ' + Rn.s.hp + ')');
    const deaths = (S.slot(2) >> 6) & 1023;
    const hpBy = {}; Rn.roomAt.forEach((r, i) => { if (Rn.hpAt[i] >= 0) hpBy[r] = Math.min(hpBy[r] === undefined ? 99 : hpBy[r], Rn.hpAt[i]); });
    console.log('   route: deaths ' + deaths + ', fewest hearts by room ' + JSON.stringify(hpBy));
    runs.push({ saves: save, masks: Rn.masks.slice(), skip: Rn.skip.slice(), name: 'route' });

    // ---------------- boss: Bellmaw ----------------
    if (want('boss') && ok) {
      // the fight from a fresh save at full hearts (the route above leaves Romi tired): the Belfry floor, all four gifts but the crest
      const bsave = lib.validBlock({ 1: 15 | (1 << 10) | (1 << 21), 2: 4 << 3 });
      Rn = newPart(bsave); Rn.s = S.tp(16, 100, 120); Rn.idle(3);
      const px = () => Rn.s.x / 256, feet = () => Math.floor(Rn.s.y / 256) + 10;
      const until = (c, m, max) => { let n = 0; while (!c() && n < max) { Rn.step(typeof m === 'function' ? m() : m); n++; } return n < max; };
      // asleep: UP under the rope with Hover but ... first without: the tests's save has Hover now, so check the sleeping state first
      check(bs().st === 0, 'boss: the bell sleeps on entry (state ' + bs().st + ')');
      Rn.settle(60); Rn.walkTo(105); Rn.step(U); Rn.idle(2);
      check(bs().st === 1, 'boss: UP under the rope wakes Bellmaw with Hover owned');
      let cycles = 0;
      const steer = (tx) => (px() + 3 < tx - 1 ? R : px() + 3 > tx + 1 ? L : 0);
      while (bs().st !== 3 && cycles++ < 10 && Rn.s.mode === 1) {
        const b0 = bs();
        if (Rn.s.hstate !== 0) { Rn.step(A); continue; }
        if (b0.st === 0) { Rn.settle(120); Rn.walkTo(105); Rn.step(U); Rn.idle(2); continue; }
        if (b0.st === 1) {
          // to the floor under the west ledge, up to the ledge (feet 96, x 16..39), then a jump holding A and UP, steered over socket S1 (x 28): the hover zone
          Rn.settle(150);
          if (feet() === 120) { until(() => Math.abs(px() + 3 - 24) <= 2, () => (px() + 3 > 24 ? L : R), 200); Rn.idle(2); Rn.step(A); until(() => feet() === 96, A, 40); until(() => Rn.s.ground, 0, 40); }
          if (feet() === 96 && px() < 40) {
            Rn.step(A | U); for (let i = 0; i < 24; i++) Rn.step(A | U | steer(28));
            for (let i = 0; i < 70 && bs().st === 1; i++) Rn.step(U | steer(28));
          }
        }
        if (bs().st === 2) {
          const bx = bs().bx;
          until(() => feet() === 120 && Rn.s.ground, R, 120);
          until(() => Math.abs(px() + 3 - bx) <= 1, () => (px() + 3 < bx ? R : L), 120);
          Rn.idle(2);
          for (let k = 0; k < 2; k++) { for (let i = 0; i < 3; i++) Rn.step(U); Rn.step(U | B); for (let i = 0; i < 19; i++) Rn.step(U); }
        }
        if (process.env.ROMI_V) console.log('   boss cycle ' + cycles + ' ' + JSON.stringify(bs()) + ' hp ' + Rn.s.hp + ' at ' + px().toFixed(0) + ',' + feet());
      }
      const b = bs();
      check(b.st === 3, 'boss: three stuns crack Bellmaw (state ' + b.st + ', cracks ' + b.cr + ', hearts ' + Rn.s.hp + ')');
      Rn.idle(2);
      // the crest panel: A closes it
      let k = 0; while (Rn.s.hstate !== 0 && k++ < 200) Rn.step(k % 20 === 15 ? A : 0);
      check(((S.slot(1) >> 4) & 1) === 1 && ((S.slot(1) >> 18) & 1) === 1, 'boss: the Castle Crest (bit 4) and the Bellmaw bit (18) are saved');
      Rn.idle(10);
      // a restart: the bell stays cracked and silent
      const slots = S.slots();
      S.start(INSTR, { seed: 1, saves: slots.map((v, i) => [i, v]) });
      S.idle(4); S.st(A); S.idle(70);
      S.tp(16, 100, 120); S.idle(3);
      check(bs().st === 3, 'boss: after a restart the bell is still cracked (state ' + bs().st + ')');
      S.st(U); S.idle(3);
      check(bs().st === 3 && S.st(0).hstate === 0, 'boss: UP at the rope of a cracked bell wakes nothing');
    }
  }

  // ---------------- boss3: Bellmaw at the hearts of a real player (three), tries until it falls ----------------
  if (want('boss3')) {
    // all four gifts but the crest, three hearts, the Spire Stair lantern (the wake point of a fall in the Belfry), the Belfry and the stair visited
    const save = lib.validBlock({ 1: 15 | (1 << 10) | (1 << 21), 2: 3, 3: (1 << 16) | (1 << 17) });
    let Rn = newPart(save);
    const BB = require(path.join(BOTS, 'bellmaw_bot.cjs'));
    {
      // the cracks are kept: one crack, then a fall back to the stair lantern, a visit to the Belfry again, and a cold restart
      Rn.s = S.tp(16, 100, 120); Rn.idle(3);
      const r1 = BB.fightBellmaw(Rn, bs, { stopAt: 1, cycles: 30 });
      check(!r1.died && bs().cr === 1 && (S.slot(25) & 3) === 1, 'boss3: one crack is cracked and saved (SAV_WING_D bits 0-1 = ' + (S.slot(25) & 3) + ')');
      Rn.s = S.tp(17, 40, 120); Rn.idle(5); Rn.s = S.tp(16, 100, 120); Rn.idle(3);
      check(bs().st === 0 && bs().cr === 1, 'boss3: leaving and coming back: the bell sleeps with its crack (' + JSON.stringify(bs()) + ')');
      // a real fall with the crack saved: the bell awake, Romi at one heart is hit (harness op 31), wakes at the Spire Stair lantern, walks back to the Belfry
      Rn.s = S.tp(16, 105, 120); Rn.settle(60); Rn.step(U); Rn.idle(2);
      check(bs().st === 1, 'boss3: the bell is awake before the fall');
      S.setSlot(54, 31); Rn.step(0); S.setSlot(54, 0);
      let w = 0; while (w++ < 200 && !(Rn.s.mode === 1 && Rn.s.room === 17 && Rn.s.fade === 0)) Rn.step(0);
      check(Rn.s.mode === 1 && Rn.s.room === 17 && (S.slot(2) >> 6 & 1023) >= 1, 'boss3: a real fall wakes Romi at the Spire Stair lantern (room ' + Rn.s.room + ', deaths ' + (S.slot(2) >> 6 & 1023) + ')');
      Rn.idle(30);
      const back = Rn.goto(node(16, 120, 100, 150), 80);
      check(back && Rn.s.room === 16 && bs().st === 0 && bs().cr === 1, 'boss3: walking back into the Belfry after the fall: the bell sleeps with its crack (' + JSON.stringify(bs()) + ')');
      const slots = S.slots();
      S.start(INSTR, { seed: 1, saves: slots.map((v, i) => [i, v]) }); S.idle(4); S.st(A); S.idle(70);
      S.tp(16, 100, 120); S.idle(3);
      check(bs().st === 0 && bs().cr === 1, 'boss3: after a restart the crack is still there (' + JSON.stringify(bs()) + ')');
    }
    Rn = newPart(save);
    let tries = 0, won = false, crackLog = [], persisted = true, asleepAfter = true, firstDied = -1;
    while (!won && tries < 6) {
      tries++;
      Rn.s = S.tp(16, 100, 120); Rn.idle(3);
      const before = bs();
      if (tries > 1) { persisted = persisted && before.cr === crackLog[crackLog.length - 1]; asleepAfter = asleepAfter && before.st === 0; }
      const r = BB.fightBellmaw(Rn, bs, { cycles: 30 });
      crackLog.push(r.died ? ((S.slot(25)) & 3) : r.cracks);
      if (r.died && firstDied < 0) firstDied = Rn.masks.length;
      won = r.won;
      console.log('   boss3: try ' + tries + (r.won ? ' won' : r.died ? ' fell' : ' did not finish') + ' in ' + r.ticks + ' ticks, hearts ' + r.hp + ', cracks kept ' + crackLog[crackLog.length - 1]);
      if (!r.won && !r.died) break;
      if (r.died) { Rn.idle(60); }
    }
    check(won, 'boss3: a Romi with three hearts who knows the fight wins Bellmaw (tries ' + tries + ')');
    check(tries <= 3, 'boss3: and in at most three tries (' + tries + ')');
    check(persisted && asleepAfter, 'boss3: a fall or a leave keeps the cracks (the bell is back asleep, the cracks as they were)');
    check(((S.slot(1) >> 4) & 1) === 1, 'boss3: the Castle Crest is saved after the win');
  }

  // ---------------- veil: the Spire Stair's bell turret ----------------
  if (want('veil')) {
    const save = lib.validBlock({ 1: GIFTS, 2: POS_R2, 3: 1 << 17 });
    S.start(INSTR, { seed: 1, saves: save }); S.idle(4); S.st(A); S.idle(70);
    let s = S.tp(17, 76, 32);                    // the turret's landing planks (feet 32, x 72..90)
    let hp0 = s.hp;
    for (let i = 0; i < 40; i++) s = S.st(R);
    check(s.hp < hp0 || s.x / 256 < 92, 'veil: walking into the veil is stopped or bounced (x ' + (s.x / 256).toFixed(0) + ', hearts ' + hp0 + ' -> ' + s.hp + ')');
    s = S.tp(17, 78, 32); s = S.idle(2);
    hp0 = s.hp;
    s = S.st(R | A); s = S.st(R | B);
    for (let i = 0; i < 40; i++) s = S.st(R);
    check(s.hp === hp0 && s.x / 256 >= 112 && s.room === 17, 'veil: a jump and a dash cross the veil unhurt into the alcove (x ' + (s.x / 256).toFixed(0) + ')');
    let mote = false;
    for (let i = 0; i < 30; i++) { s = S.st(R); if (s.msg === 3 || s.hmsgid === 3 || s.hmsg > 0) mote = true; }
    check(((S.slot(4) >> 14) & 1) === 1, 'veil: the mote of the turret (mote 10) is in the save');
    // the way back: a hop and a dash west
    hp0 = s.hp;
    s = S.st(L | A); s = S.st(L | B);
    for (let i = 0; i < 40; i++) s = S.st(L);
    check(s.hp === hp0 && s.x / 256 < 92, 'veil: a dash west brings Romi back to the landing unhurt (x ' + (s.x / 256).toFixed(0) + ')');
  }

  // ---------------- bridge: D2 ----------------
  if (want('bridge')) {
    const save = lib.validBlock({ 1: GIFTS, 2: 0 });
    S.start(INSTR, { seed: 1, saves: save }); S.idle(4); S.st(A); S.idle(70);
    let s = S.tp(19, 8, 120);
    const Rn = new RT.Runner(S, world); Rn.lag = 0; Rn.lagQ = []; Rn.s = s;
    const raw = Rn.step.bind(Rn); Rn.step = (m) => raw(m);
    let ok = Rn.goto(node(19, 48, 0, 15), 60);
    check(ok, 'bridge: up the stair to the bridgehead (x ' + Rn.px().toFixed(0) + ', hearts ' + Rn.s.hp + ')');
    const hp0 = Rn.s.hp;
    ok = ok && Rn.goto(node(19, 64, 144, 154), 60);
    check(ok && Rn.s.room === 19, 'bridge: a glide over the 16-tile gap lands on the far tower (hearts ' + hp0 + ' -> ' + Rn.s.hp + ')');
    // the mote, then back
    if (ok) { Rn.walkTo(148); Rn.idle(2); }
    check(((S.slot(4) >> 15) & 1) === 1, 'bridge: the far tower holds mote 11');
    ok = ok && Rn.goto(node(19, 48, 0, 15), 60);
    check(ok, 'bridge: the way back over the gap to the bridgehead');
    ok = ok && Rn.goto(node(19, 120, 0, 8), 80);
    check(ok && Rn.s.room === 19, 'bridge: down the stair to the court and the west door');
    // flutter alone cannot cross (the model, from the stair)
    const nFl = world.nodeAt(19, 20, 72);
    const seen = world.reach([nFl], 1, null, null, new Set([19]));
    check(![...seen.values()].some((v) => v.node.room === 19 && v.node.feet === 64 && v.node.x0 >= 139), 'bridge: with Flutter alone the far tower cannot be reached');
    // the vent: jump into the column holding A: it lifts
    s = S.tpClear(19, 76, 120); S.idle(2);
    let top = 120;
    s = S.st(A | U * 0); for (let i = 0; i < 12; i++) s = S.st(A);
    for (let i = 0; i < 100; i++) { s = S.st(A); top = Math.min(top, Math.floor(s.y / 256) + 10); }
    check(top <= 56, 'bridge: the vent carries a gliding Romi up past the bridge level (highest feet ' + top + ')');
    // the Kites and the Dustling: the court's foes exist
    s = S.tp(19, 8, 120); s = S.idle(3);
    check([0, 1, 2, 3, 4, 5].filter((i) => s['e' + i + 'k'] === 6).length === 2, 'bridge: two Paper Kites cross the gap');
  }

  // ---------------- random ----------------
  if (want('random')) {
    const LCG = (seed) => { let s = seed >>> 0 || 1; return () => { s = (Math.imul(s, 1664525) + 1013904223) >>> 0; return s >>> 8; }; };
    let ticks = 0, bad = 0, worst = 0;
    const gifts = 15 | (1 << 10) | (1 << 21);
    const PER = +(process.env.ROMI_ROOF_TICKS || 4000);
    for (const r of [16, 17, 18, 19]) {
      S.start(INSTR, { seed: r, real: true, saves: lib.validBlock({ 1: gifts, 2: 593 }) });
      S.idle(4); S.st(A); S.idle(70);
      S.tp(r, 40, 120);
      const rnd = LCG(2000 + r);
      let m = 0, hold = 0;
      if (r === 16) { S.setSlot(54, 0); }
      for (let t = 0; t < PER; t++) {
        if (hold-- <= 0) { const v = rnd(); m = (v & 3) === 0 ? 0 : (v >> 2) & 0xff; m &= ~(L | R) | ((v >> 11) & 1 ? L : R); hold = 4 + (rnd() % 40); }
        if (r === 16 && t === 60) m = U;
        const s = S.st(m); ticks++;
        const u = S.units[S.units.length - 1];
        if (s.mode === 1 && s.fade === 0 && s.pend < 0 && u > worst && t > 5) worst = u;
        if (s.mode !== 1) { if (s.fade === 0 && s.mode === 0) { S.st(A); } continue; }
        if (s.room < 0 || s.room > 21) bad++;
      }
    }
    check(bad === 0, 'random: ' + ticks + ' ticks of seeded random buttons in the four rooms, no trap (bad ' + bad + ')');
    check(worst < 1000000, 'random: the largest tick (' + worst + ' units, the dump included) is under the real limit');
  }

  // ---------------- budget: the route masks on the plain bundle at the real limits ----------------
  if (runs.length) {
    let worst = 0, worstAt = -1, n = 0;
    S.rawOp = true;
    for (const run of runs) {
      S.start(bundle, { seed: 1, real: true, saves: run.saves });
      for (let i = 0; i < run.masks.length; i++) {
        S.tick(run.masks[i]); n++;
        const u = S.units[S.units.length - 1];
        if (i > 90 && !run.skip[i] && u > worst) { worst = u; worstAt = n; }
      }
    }
    S.rawOp = false;
    check(worst <= BUDGET, 'budget: the route and the fight on the plain bundle (' + n + ' ticks): every tick after the first 90 stays at or under ' + BUDGET + ' units (largest ' + worst + ' at tick ' + worstAt + ')');
  }

  console.log(fails ? 'romis_castle_roof_test: FAIL (' + fails + ')' : 'romis_castle_roof_test: PASS');
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
