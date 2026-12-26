#!/usr/bin/env node
// romis_castle_undercroft_test.cjs <REPO> [module.js]   (the Undercroft's own lean checks; ROMI_UC (or ROMI_HUB_PART, as CI gives it)=rooms|pot|hatch|boss|walk|all, default all but walk; CI runs the default and the walk part in two jobs)
//   rooms   seeded random buttons in each of the five rooms (3,000 ticks, all four gifts, foes in): no trap, Romi always in a real room, every tick under the budget
//   pot     the Rattlepot of the Wine Cellar jumps at a Romi who stands west of the pool and sinks in the ink
//   hatch   the Cellar Stair's chalk wall takes two sparkles, the hatch door behind it leads to the Garden Gate
//   boss    the Cobwarden is fought with real masks (cobwarden_bot.cjs): three lantern hits, the Dash shrine appears, the fall is saved and survives a restart; Dash is taught at the shrine
//   walk    the route bot walks the rooms both ways with real masks: Wine Cellar to the Cobweb Hall (Flutter and Glide), and back (the way home over the pool, up the root ladder)
// ASCII only. Prints "romis_castle_undercroft_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const BOTS = path.join(REPO, 'console', 'tests', 'romis_castle_bots');
const lib = require(path.join(BOTS, 'lib.cjs'));
const HM = require(path.join(BOTS, 'hub_model.cjs'));
const RT = require(path.join(BOTS, 'hub_route.cjs'));
const CB = require(path.join(BOTS, 'cobwarden_bot.cjs'));
const { L, R, U, D, A, B } = lib;
const WANT = process.env.ROMI_UC || (['rooms', 'pot', 'hatch', 'boss', 'walk'].includes(process.env.ROMI_HUB_PART) ? process.env.ROMI_HUB_PART : 'default');      // CI passes the part of a name 'undercroft:walk' as ROMI_HUB_PART
const want = (k) => WANT === 'all' || WANT === k || (WANT === 'default' && k !== 'walk');
const bundle = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle.ember'), 'utf8');
const INSTR = lib.instrument(bundle);
const EXITS = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle', 'hub_rooms.ember'), 'utf8').match(/const HUB_EXITS: i64\[\d+\] = \[([\s\S]*?)\];/)[1].replace(/\/\/.*$/gm, '').split(',').map((x) => x.trim()).filter((x) => x).map(Number);
const BUDGET = 28000;
let fails = 0;
const check = (ok, msg) => { if (!ok) fails++; console.log((ok ? 'ok   ' : 'FAIL ') + msg); };
const ROOMS = { U2: 11, U1: 12, U3: 13, U6: 14, U5: 15 };
const SAVE = (extra) => lib.validBlock(Object.assign({ 1: (1 << 10) | 3, 2: 593, notices: false }, extra || {}));

(async () => {
  const M = await require(MODULE)();
  const S = new lib.Sess(M);
  const toHub = () => { S.idle(4); S.st(A); S.idle(70); };
  const boot = (saves, real) => { S.start(INSTR, { seed: 1, real: !!real, saves: saves || SAVE() }); toHub(); };

  if (want('rooms')) {
    const LCG = (seed) => { let s = seed >>> 0 || 1; return () => { s = (Math.imul(s, 1664525) + 1013904223) >>> 0; return s >>> 8; }; };
    let ticks = 0, bad = 0, worst = 0;
    const PER = +(process.env.ROMI_UC_TICKS || 3000);
    for (const [nm, r] of Object.entries(ROOMS)) for (const x0 of [24, 120]) {
      boot(lib.validBlock({ 1: 15 | (1 << 10) | (1 << 21), 2: 593 }), true);
      S.tp(r, x0, 120);
      const rnd = LCG(77 + r * 3 + x0);
      let m = 0, hold = 0;
      for (let t = 0; t < PER; t++) {
        if (hold-- <= 0) { const v = rnd(); m = (v & 3) === 0 ? 0 : (v >> 2) & 0xff; m &= ~(L | R) | ((v >> 11) & 1 ? L : R); hold = 4 + (rnd() % 40); }
        const s = S.st(m); ticks++;
        const u = S.units[S.units.length - 1];
        if (s.mode === 1 && s.fade === 0 && s.pend < 0 && t > 5 && u > worst) worst = u;
        if (s.mode !== 1) { if (s.fade === 0 && s.mode === 0) { S.st(A); } continue; }
        if (s.room < 0 || s.room > 21) bad++;
      }
    }
    check(bad === 0, 'rooms: ' + ticks + ' ticks of seeded random buttons in U2 U1 U3 U6 U5 from both ends, no trap, Romi always in a real room (bad ' + bad + ')');
    check(worst < 1000000, 'rooms: the largest tick (' + worst + ' units, the state dump included) is under the real limit');
  }

  if (want('pot')) {
    boot(); S.tp(11, 4, 120);
    let s = S.st(0), gone = -1;
    for (let t = 0; t < 600 && gone < 0; t++) { s = S.st(0); if (s.room === 11 && ![0, 1, 2, 3, 4, 5].some((i) => s['e' + i + 'k'] === 8)) gone = t; }
    check(gone >= 0, 'pot: a Romi west of the pool is jumped at, and the Rattlepot sinks in the ink (gone after ' + gone + ' ticks, hearts ' + s.hp + ')');
  }

  if (want('hatch')) {
    boot(); S.tp(12, 100, 120);
    let s = S.st(0);
    const chalk = () => [0, 1, 2, 3, 4, 5].some((i) => s['e' + i + 'k'] === 4);
    check(chalk() && ![0, 1, 2, 3, 4, 5].some((i) => s['e' + i + 'k'] === 3), 'hatch: the chalk stands and the arch is hidden before the sparkles');
    for (let k = 0; k < 4; k++) s = S.st(R);
    for (let k = 0; k < 2; k++) { s = S.st(B); for (let i = 0; i < 24; i++) s = S.st(0); }
    check(!chalk() && [0, 1, 2, 3, 4, 5].some((i) => s['e' + i + 'k'] === 3), 'hatch: two sparkles break the chalk and the arch is there');
    // walk to the arch (column 16: x 130 is under it), UP
    for (let i = 0; i < 200 && s.x / 256 < 130; i++) s = S.st(R);
    s = S.st(0); for (let i = 0; i < 6; i++) s = S.st(0);
    s = S.st(U); for (let i = 0; i < 20; i++) s = S.st(0);
    check(s.room === 1, 'hatch: UP at the arch leads to the Garden Gate (room ' + s.room + ')');
  }

  if (want('boss')) {
    const world = new RT.World(HM.loadCart(REPO), EXITS, { all: true });
    S.start(INSTR, { seed: 1, saves: SAVE() }); toHub();
    S.tp(15, 140, 120);
    const Rn = new RT.Runner(S, world); Rn.lag = 0; Rn.lagQ = []; Rn.s = S.st(0);
    check(Rn.s.room === 15 && Rn.s.e5hp === 1 && Rn.s.e0k === 0, 'boss: the Cobwarden stands in the hall and the shrine waits (shrine ' + (Rn.s.e0k === 0 ? 'hidden' : 'shown') + ')');
    const res = CB.fightCobwarden(Rn);
    check(res.ok, 'boss: three lantern hits beat the Cobwarden with real masks (' + res.ticks + ' ticks, ' + res.casts + ' casts, hearts ' + res.hp + ')' + (res.why ? ' ' + res.why : ''));
    check(res.kinds.length >= 3 && res.kinds[0] === 'slam' && res.kinds[1] === 'rubble' && res.kinds.every((k, i) => k === (i % 2 === 0 ? 'slam' : 'rubble')), 'boss: the attacks alternate, slam first then rubble (' + res.kinds.join(', ') + ')');
    check(res.hurts === 0, 'boss: a Romi who answers each tell (jump or plank for the slam, out of the marks for the rubble) loses no heart (lost ' + res.hurts + ')');
    Rn.idle(60);
    check(Rn.s.e0k === 13 && ((S.slot(1) >> 17) & 1) === 1, 'boss: the Dash shrine stands in its place and SAV_PROGRESS bit 17 is saved');
    // a restart: the boss does not come back; kneel at the shrine for Dash
    const slots = S.slots().slice(0, 32);
    S.start(INSTR, { seed: 1, saves: slots.map((v, i) => [i, v]) }); toHub();
    S.tp(15, 140, 120); let s = S.st(0);
    check(s.e5hp === 0 && s.e0k === 13, 'boss: after a restart the hall is empty and the shrine is there');
    S.tp(15, 77, 120); S.idle(2);
    for (let i = 0; i < 50; i++) s = S.st(U);
    for (let i = 0; i < 400 && s.hstate !== 0; i++) s = S.st(i % 20 === 5 ? A : 0);
    check((S.slot(1) & 4) === 4, 'boss: kneeling at the shrine teaches Dash');
    // the control: a Romi who stands still on the east plank is safe from the slam but not from the rubble (the marks are set on where Romi stands, rocks fall through planks)
    {
      S.start(INSTR, { seed: 1, saves: SAVE() }); toHub();
      S.tp(15, 125, 96); const R2 = new RT.Runner(S, world); R2.lag = 0; R2.lagQ = []; R2.s = S.st(0);
      let slamSafe = true, hpAtRubble = -1, hurtByRock = 0, sawRubble = false, prevSt = -1;
      S.st(B);      // one cast: the first slam waits for Romi to move (a Romi who has done nothing at all is not slammed), and then Romi stands still
      for (let t = 0; t < 1500 && !hurtByRock; t++) {
        const s2 = S.st(0);
        if (s2.e5y === 1 && prevSt !== 1 && s2.e5p === 0) hpAtRubble = -2;
        if (s2.e5y === 1 && s2.e5p === 1 && !sawRubble) { sawRubble = true; hpAtRubble = s2.hp; }
        if (!sawRubble && s2.hp < R2.s.hp) slamSafe = false;
        if (sawRubble && s2.hp < hpAtRubble) hurtByRock = hpAtRubble - s2.hp;
        prevSt = s2.e5y;
      }
      check(slamSafe && sawRubble && hurtByRock > 0, 'boss: control: standing still on the plank, the slam misses but the rocks of the rubble hurt (' + hurtByRock + ' heart)');
    }
  }

  if (want('walk')) {
    const world = new RT.World(HM.loadCart(REPO), EXITS, { all: true });
    const node = (room, feet, x0, x1) => (n) => n.room === room && n.feet === feet && n.x1 >= x0 && n.x0 <= x1;
    S.start(INSTR, { seed: 1, saves: SAVE() }); toHub();
    // The first leap is one long flutter from the east floor to the west door. It used to pass over a Rattlepot that was awake from tick 0 and had hopped to the lip of the gap by then; since the pot
    // sleeps while Romi stands at the arch (x >= 120) it wakes when the bot leaves x 120 and is mid-hop under the leap (it hit the bot, which fell into the gap and repeated that until it ran out
    // of hearts). The leap is timed on the pot's wake-up, not a fault of the room: this walk is about the route, so the room starts empty (the pot's own rules are the 'pot' check above).
    S.tpClear(11, 133, 120);
    const Rn = new RT.Runner(S, world); Rn.lag = 0; Rn.lagQ = []; Rn.s = S.st(0);
    Rn.noHunt = true;      // walked, not hunted (the hunt of the Rattlepot walks the bot into the floor gap)
    if (process.env.ROMI_V) Rn.log = (m) => console.log('   ' + m);
    const step = (name, ok) => check(ok, 'walk: ' + name + ' (tick ' + Rn.masks.length + ', hearts ' + Rn.s.hp + ')');
    let ok = Rn.goto(node(13, 120, 131, 154), 80);
    step('Wine Cellar to the Cistern', ok && Rn.s.room === 13);
    ok = ok && Rn.goto(node(14, 120, 0, 79), 80);
    step('across the pool by Glide and down the hole to the Root Tunnel', ok && Rn.s.room === 14);
    ok = ok && Rn.goto(node(15, 120, 8, 154), 80);
    step('west to the Cobweb Hall', ok && Rn.s.room === 15);
    // the way home: up the root ladder to the Cistern, the glide back to the east ledge, the Wine Cellar
    ok = ok && Rn.goto(node(14, 120, 0, 79), 80);
    ok = ok && Rn.goto(node(13, 120, 0, 15), 80);
    step('up the root ladder to the Cistern (west ledge)', ok && Rn.s.room === 13);
    ok = ok && Rn.goto(node(13, 120, 131, 154), 80);
    step('the glide home over the pool', ok && Rn.s.room === 13);
    ok = ok && Rn.goto(node(11, 120, 83, 138), 80);
    step('back in the Wine Cellar', ok && Rn.s.room === 11);
    ok = ok && Rn.goto(node(12, 120, 0, 122), 80);
    step('down the gap to the Cellar Stair', ok && Rn.s.room === 12);
    // the Cellar Stair: the walk shoots the two Candlesnails first (hunt on; it stays off in the Wine Cellar, where the Rattlepot's hunt walks the bot into the gap), so the stair leg is quick and leaves hearts
    const t12 = Rn.masks.length; Rn.noHunt = false;
    ok = ok && Rn.goto(node(11, 120, 83, 138), 120);
    Rn.noHunt = true;
    check(Rn.s.hp >= 2 && Rn.masks.length - t12 < 12000, 'walk: the stair leg ends with at least two hearts and takes under 12,000 ticks (hearts ' + Rn.s.hp + ', ' + (Rn.masks.length - t12) + ' ticks)');
    step('up the stairs (webs burnt, snails fought) to the Wine Cellar', ok && Rn.s.room === 11);
  }

  console.log(fails === 0 ? 'romis_castle_undercroft_test: PASS' : 'romis_castle_undercroft_test: FAIL (' + fails + ')');
  process.exit(fails === 0 ? 0 : 1);
})();
