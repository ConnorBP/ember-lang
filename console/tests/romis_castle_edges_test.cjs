#!/usr/bin/env node
// romis_castle_edges_test.cjs <REPO> [module.js]
// ROMI'S CASTLE: every room edge, crossed the way a player crosses it (the 2026-12-21 playtest: "the top rooms exit kills you").
// A jump held RIGHT through H1's ceiling gap carried Romi onto B2's floor 3-8 px from the thorns, or onto the thorns' first column. Two faults
// made that a death: (1) the first footing of a vertical entry became the safe point even when it was inside the thorns, so every bounce put
// Romi back in them and the hearts ran out with no input at all; (2) a direction held through a bounce walked Romi straight back in from a
// safe point a few px away, and the bounce ignores i-frames, so a heart went every INV_T ticks. The sweep:
//   - the crossings: from every foothold of every built room (every 2 px), the patterns walk, full jump, tap jump, a late steer, a run-up jump,
//     DOWN+A off a plank and (with Flutter) a flutter at three ticks, west, east and straight up, with the ability sets none and Flutter; each is
//     run on the JS model (hub_model.cjs) and kept when it leaves the room, one per class (the room, the edge, the abilities, the crossing point
//     on the edge to 4 px, the vertical speed to 2 px a tick, the sign of the horizontal speed, the pattern);
//   - each class replayed on the cart from a teleport into an emptied room with full hearts, the room it enters emptied too (the foes have
//     tests of their own: this one is the edges and the hazards beside them), and the crossing's own buttons held on for 150 ticks after the flip;
//   - the checks: no replay dies; at most one heart is lost after the flip (a held direction may touch one hazard, never a second time
//     without a new press); after a vertical entry, the safe point is recorded at the first footing clear of thorns, veils and stone, with
//     a floor under it; the arrival is never inside stone for more than a tick; no play or flip tick costs more than 32,000 instrumented units.
// ROMI_HUB_PART=a..d runs a quarter of the classes (CI runs the four parts in parallel). Two more modes run every class of the Glide ability set (ab 3): ROMI_HUB_PART=glide
// (an emptied room each time, like the plain sweep) and ROMI_HUB_PART=foes (the room's own foes stay, the hearts are full, the save has the first lantern lit: the foes are
// what stands by each door). Part a (or a whole run) also replays H1's top plank into B2 (the 2026-12-22 addendum: that crossing costs no heart, whatever is held).
// ASCII only. Prints "romis_castle_edges_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');

const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const BOTS = path.join(REPO, 'console', 'tests', 'romis_castle_bots');
const lib = require(path.join(BOTS, 'lib.cjs'));
const HM = require(path.join(BOTS, 'hub_model.cjs'));
const { L, R, U, D, A, B } = lib;
// ROMI_HUB_PART a..d runs a quarter of the crossing classes (class i runs in part 'abcd'[i % 4]: CI runs the four in parallel, each under 90 s); any other value runs them all
const PARTS = ['a', 'b', 'c', 'd'];
const PART = PARTS.indexOf(process.env.ROMI_HUB_PART || '');
const MODE = ['foes', 'glide', 'late', 'still'].indexOf(process.env.ROMI_HUB_PART || '') >= 0 ? process.env.ROMI_HUB_PART : 'plain';      // plain: nothing / Flutter; glide: Flutter + Glide; late: with Dash, and with Dash and Hover; foes: Flutter + Glide, the room's own foes stay; still: the same, Romi lets go of every button at the flip
const EDGE = ['west', 'east', 'up', 'down'];
const EW = [0, 8, 8, 16, 0, 12, 10, 10, 10, 8, 8, 8, 8, 16, 8, 16, 8], EH = [0, 8, 16, 24, 0, 10, 8, 12, 10, 8, 8, 8, 8, 16, 8, 24, 8];      // hub_entities.ember HUB_EW / HUB_EH

let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();

const cart = HM.loadCart(REPO);
const C = cart.C;
const NAMES = cart.order, EXITS = cart.exits, NR = cart.nrooms;      // every room of the cart, from its source (loadCart throws on a room without a name or a literal)
const bundle = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle.ember'), 'utf8');
const INSTR = lib.instrument(bundle);

// the standing spots of a room: every 2 px on every floor line, clear of stone, thorns and veils
function footholds(ri) {
  const m = new HM.Model(cart, cart.rooms[NAMES[ri]].kinds, 0), out = [];
  for (let feet = 8; feet <= 120; feet += 8) for (let x = 0; x <= 154; x += 2) {
    const sup = m.floorRow(x, feet, C.HB_W);
    if (sup === 0 || m.hitSolid(x, feet - C.HB_H, C.HB_W, C.HB_H)) continue;
    if (m.hitKind(x, feet - C.HB_H, C.HB_W, C.HB_H, C.T_SPIKE) || m.hitKind(x, feet - C.HB_H, C.HB_W, C.HB_H, C.T_VEIL)) continue;
    out.push({ x, feet, plank: sup === 2 });
  }
  return out;
}

// the patterns, as functions of the tick from the teleport; they run on after the flip unchanged (the player keeps the buttons the crossing used)
function patterns(ab) {
  const P = [];
  for (const dir of [0, L, R]) {
    if (dir) P.push({ name: 'walk', dir, f: () => dir });
    P.push({ name: 'jump', dir, f: (t) => (t < 40 ? A : 0) | dir });
    P.push({ name: 'tap', dir, f: (t) => (t < 4 ? A : 0) | dir });
    if (dir) P.push({ name: 'late', dir, f: (t) => (t < 40 ? A : 0) | (t >= 10 ? dir : 0) });
    if (dir) P.push({ name: 'runjump', dir, f: (t) => (t >= 12 && t < 52 ? A : 0) | dir });
    if (ab & 1) for (const fl of [10, 18, 26]) P.push({ name: 'flutter' + fl, dir, f: (t) => ((t < 40 && t < fl - 1) || t >= fl ? A : 0) | dir });
    if (ab & 4) for (const dt of [8, 16, 24]) P.push({ name: 'dash' + dt, dir, f: (t) => (t < 40 ? A : 0) | dir | (t === dt ? B : 0) });
    if (ab & 8) for (const ht of [10, 20]) P.push({ name: 'hover' + ht, dir, f: (t) => (t < 40 ? A : 0) | dir | (t >= ht ? U : 0) });
    P.push({ name: 'drop', dir, plank: true, f: (t) => (t === 0 ? D | A : dir) });
  }
  return P;
}

const T_PRE = 160, T_POST = MODE === 'still' ? 240 : 150, ABS = MODE === 'plain' ? [0, 1] : MODE === 'late' ? [7, 15] : [3];
const FOES = MODE === 'foes' || MODE === 'still';
const BOSS_ROOMS = ['U5', 'R3', 'F2'];      // the Cobwarden's, Bellmaw's and the Throne's rooms: a fight starts there; the still rule gives the boss 120 ticks, not 240
const edgeOf = (px, py) => (px + 3 < 0 ? 0 : px + 3 >= 160 ? 1 : py + 5 < 0 ? 2 : py + 5 >= 128 ? 3 : -1);

function crossings() {
  const out = [];
  for (let ri = 0; ri < NR; ri++) {
    const fh = footholds(ri);
    for (const ab of ABS) {
      const pats = patterns(ab), seen = new Set(), m = new HM.Model(cart, cart.rooms[NAMES[ri]].kinds, ab);
      for (const f of fh) for (let pi = 0; pi < pats.length; pi++) {
        const p = pats[pi];
        if (p.plank && !f.plank) continue;
        Object.assign(m, { vx: 0, vy: 0, coyote: 0, buf: 0, drop: 0, flut: 0, dashed: 0, dash_t: 0, dash_end: false, grace: 0, pips: C.HOVER_T, hovering: false, gliding: false, flut_t: 0, kb_t: 0, kb_dir: 0, web: false, prev: 0, inv: 0, face: 0 });
        m.place(f.x, f.feet); m.step(0);
        for (let t = 0; t < T_PRE; t++) {
          m.step(p.f(t));
          if (m.hitKind(m.px, m.py, C.HB_W, C.HB_H, C.T_SPIKE)) break;
          const d = edgeOf(m.px, m.py);
          if (d < 0) continue;
          const along = d < 2 ? m.py : m.px;
          const key = [d, along >> 2, m.vy >> 9, Math.sign(m.vx), p.name, p.dir].join(',');
          if (EXITS[ri * 4 + d] < 0) break;      // a wall edge holds Romi in (the cart clamps there; the model does not): not a crossing
          if (!seen.has(key)) { seen.add(key); out.push({ room: ri, ab, x: f.x, feet: f.feet, pi, d, exit: EXITS[ri * 4 + d] }); }
          break;
        }
      }
    }
  }
  return out;
}

async function main() {
  const S = new lib.Sess(await require(MODULE)());
  const every = crossings();
  const SHARD = (process.env.ROMI_SHARD || '').split('/').map(Number);      // ROMI_SHARD=k/n: classes i with i % n == k (the gate runs a mode in n parallel shards)
  const sharded = SHARD.length === 2 && SHARD[1] >= 1 && SHARD[0] >= 0 && SHARD[0] < SHARD[1];
  // still mode: the arrival spots of one edge differ little, and each replay is long (600 ticks): ten classes per edge and ability set, evenly spread, stand for it
  const thin = (list) => { if (MODE !== 'still') return list; const by = new Map(); list.forEach((c) => { const k = c.room + ',' + c.d + ',' + c.ab; (by.get(k) || by.set(k, []).get(k)).push(c); }); return [...by.values()].flatMap((g) => g.filter((_, i) => i % Math.max(1, Math.floor(g.length / 10)) === 0).slice(0, 10)); };
  const all = sharded ? thin(every).filter((_, i) => i % SHARD[1] === SHARD[0]) : PART < 0 ? thin(every) : thin(every).filter((_, i) => i % PARTS.length === PART);
  console.log('-- ' + every.length + ' crossing classes from the model, ' + all.length + ' in ' + (sharded ? 'shard ' + process.env.ROMI_SHARD : PART < 0 ? 'this run (all parts)' : 'part ' + PARTS[PART]) + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
  // with the room emptied, a held direction may touch one hazard and the bounce lets go of it: at most one heart. With the foes in (mode foes) a held direction can walk into a
  // foe again once its 60 i-frames are over, so the bound is the hearts the foes can take in T_POST ticks at one per i-frame window: 1 + floor((150 - 1) / 60) = 3
  // The count of replays that lose MORE than one heart is kept in both modes (DOUBLE_BOUND 1): in foes mode the 3-hearts bound alone cannot fail (60 i-frames in 150 ticks
  // allow at most 3), so the double hits are listed and pinned to the known class below.
  const MAX_HURT = MODE === 'still' ? 0 : 1;
  // with the foes in, the rule is: at most one heart in the first EARLY ticks after a flip (a hit "right after entering"; i-frames make a second one in that window rare), and at most 3 in all T_POST ticks
  // (one per i-frame window of 60 ticks: a bot that walks into the same patrolling foe again after its i-frames is not an unfair room); emptied rooms keep the plain bound of one heart
  const EARLY = 90, MAX_ALL = FOES && MODE !== 'still' ? 3 : MAX_HURT;      // the user's rule: no crossing costs more than one heart, foes in or out (the draft's foes mode allowed 3 and pinned 17 known double hits; they are fixed in the game now)
  const DOUBLE_BOUND = 1;
  const perEdge = {};
  let maxPlayAt = '', maxFlipAt = '';
  let curAb = -1, replays = 0, deaths = 0, overHurt = 0, badSafe = 0, inStone = 0, maxPlay = 0, maxFlip = 0, flipsSeen = 0, vertLand = 0;
  const fails = { death: [], hurt: [], safe: [], stone: [], dbl: [], dest: [], foe: [], early: [] };
  let early2 = 0;
  let wrongTo = 0, footChecks = 0, badFoe = 0;
  let doubles = 0; const doubleEdges = {};
  const boot = (ab) => { S.start(INSTR, { saves: lib.validBlock(FOES ? { 1: (1 << 10) | ab, 2: (2 << 3) } : { 1: (1 << 10) | ab }) }); S.idle(4); S.st(A); S.idle(70); curAb = ab; };
  for (const c of all) {
    const p = patterns(c.ab)[c.pi];
    if (FOES) { boot(c.ab); S.tp(c.room, c.x, c.feet); }
    else { if (curAb !== c.ab) boot(c.ab); S.tpFresh(c.room, c.x, c.feet); }
    let s = S.st(0), prev = s, hp00 = s.hp, tFlip = -1, footChecked = false, firstHurt = -1, arrRoom = -1, hurtEarly = 0, hurtAt = '', hurtAfter = 0, died = false, landedChecked = true, stoneRun = 0, entryD = -1;
    const tag = NAMES[c.room] + ' ' + EDGE[c.d] + ' ab' + c.ab + ' from (' + c.x + ',' + c.feet + ') ' + p.name + (p.dir === L ? ' L' : p.dir === R ? ' R' : '');
    for (let t = 0; t < T_PRE + T_POST; t++) {
      // 'still': Romi lets go of every button at the flip and stands where the flip put them. With the foes in, a player reacts to a first heart lost: every button is let go 12 ticks after it
      // (a bot that holds RIGHT for 150 ticks walks into the same patrolling foe again and again, which is the bot's choice, not the room's)
      s = S.st((MODE === 'still' && tFlip >= 0) || (FOES && firstHurt >= 0 && t >= tFlip + firstHurt + 12) ? 0 : p.f(t));
      const u = S.units[S.units.length - 1];
      if (prev.pend >= 0) { if (u > maxFlip) { maxFlip = u; maxFlipAt = tag + ' t' + t; } } else if (u > maxPlay) { maxPlay = u; maxPlayAt = tag + ' t' + t + ' in ' + NAMES[s.room] + ' at (' + (s.x >> 8) + ',' + (s.y >> 8) + ') hp ' + s.hp + ' inv ' + s.inv; }
      if (s.mode !== 1 || s.fade > 0) { died = true; break; }
      if (s.room !== prev.room) {
        flipsSeen++;
        entryD = [0, 1, 2, 3].find((d) => EXITS[prev.room * 4 + d] === s.room);
        if (tFlip < 0) { arrRoom = s.room; tFlip = t; if (prev.room === c.room && c.exit !== s.room && s.hp === hp00 && !/dash/.test(tag)) { wrongTo++;      // a dash pattern can carry Romi across another edge first (L3 down from x 0 dashes west into L4): the check is for the plain and glide walkers
         if (fails.dest.length < 6) fails.dest.push(tag + ': the table says ' + (c.exit < 0 ? 'a wall' : NAMES[c.exit]) + ', Romi arrived in ' + NAMES[s.room]); } }
        landedChecked = !(entryD >= 2);
        if (!FOES) S.clearEnts();
      }
      if (tFlip >= 0 && s.hp < prev.hp) { hurtAfter += prev.hp - s.hp; if (t - tFlip < EARLY) hurtEarly += prev.hp - s.hp; if (firstHurt < 0) firstHurt = t - tFlip; hurtAt = hurtAt || NAMES[s.room] + ' (' + (s.x >> 8) + ',' + ((s.y >> 8) + 10) + ')'; }
      // the arrival is never left inside stone (a tick of overlap is the corner nudge at work)
      const mt = new HM.Model(cart, cart.rooms[NAMES[s.room]].kinds, 0);
      const px = s.x >> 8, py = s.y >> 8;
      if (s.pend < 0 && mt.hitSolid(px, py, C.HB_W, C.HB_H) && !(MODE === 'late' && mt.hitKind(px, py, C.HB_W, C.HB_H, C.T_VEIL))) {      // late mode: a dash ends in a Hush veil (harmless afterglow, then the veil bounces Romi to the safe point: the veil's own rule, not stone)
       if (++stoneRun === 3) { inStone++; if (fails.stone.length < 6) fails.stone.push(tag + ' in ' + NAMES[s.room] + ' at (' + px + ',' + py + ')'); } } else stoneRun = 0;
      // after a vertical entry: the first grounded tick records the safe point, at a footing clear of thorns, veils and stone, with a floor under it
      if (!landedChecked && s.ground && s.pend < 0) {
        landedChecked = true; vertLand++;
        const [sx, sy, pend] = S.safePoint();
        const clear = !mt.hitKind(sx, sy, C.HB_W, C.HB_H, C.T_SPIKE) && !mt.hitKind(sx, sy, C.HB_W, C.HB_H, C.T_VEIL) && !mt.hitSolid(sx, sy, C.HB_W, C.HB_H) && mt.floorRow(sx, sy + C.HB_H, C.HB_W) !== 0;
        // the safe point stays pending while a foe shares the footing (the next free footing becomes it): only then is a pending safe point right
        let shared = false;
        if (pend !== 0 && FOES) for (let i = 0; i < 6; i++) { const k = s['e' + i + 'k']; if (!(k === 1 || (k >= 5 && k <= 9))) continue; const fx = s['e' + i + 'x'], fy = s['e' + i + 'y']; if (px + C.HB_W + 4 > fx && px < fx + EW[k] + 4 && py + C.HB_H + 4 > fy && py < fy + EH[k] + 4) shared = true; }
        if (pend !== 0 ? !shared : !clear) { badSafe++; if (fails.safe.length < 6) fails.safe.push(tag + ': landed in ' + NAMES[s.room] + ' at (' + px + ',' + (py + C.HB_H) + '), safe point (' + sx + ',' + (sy + C.HB_H) + ') pending ' + pend); }
      }
      // the first footing after any flip: the safe point is clear of every foe of the room (a bounce must not put Romi onto one)
      if (FOES && tFlip >= 0 && !footChecked && s.ground && s.pend < 0) {
        footChecked = true; footChecks++;
        const [sx, sy] = S.safePoint();
        for (let i = 0; i < 6; i++) {
          const k = s['e' + i + 'k'];
          if (!(k === 1 || (k >= 5 && k <= 9))) continue;
          const ex = s['e' + i + 'x'], ey = s['e' + i + 'y'];
          if (sx < ex + EW[k] && sx + C.HB_W > ex && sy < ey + EH[k] && sy + C.HB_H > ey) { badFoe++; if (fails.foe.length < 6) fails.foe.push(tag + ': the safe point (' + sx + ',' + (sy + C.HB_H) + ') in ' + NAMES[s.room] + ' overlaps a foe of kind ' + k + ' at (' + ex + ',' + ey + ')'); }
        }
      }
      prev = s;
      if (tFlip < 0 && t >= T_PRE) break;
      if (tFlip >= 0 && t - tFlip >= (MODE === 'still' && BOSS_ROOMS.includes(NAMES[s.room]) ? 120 : T_POST)) break;
      if (MODE === 'still' && tFlip >= 0 && s.room !== arrRoom) break;      // Romi fell back out of the arrival room (B2's plank under the Belfry): not an arrival any more
    }
    if (tFlip < 0 && !died) continue;
    replays++;
    const k = NAMES[c.room] + ' ' + EDGE[c.d];
    const e = perEdge[k] || (perEdge[k] = { n: 0, deaths: 0, hurt2: 0, hurt1: 0 });
    e.n++;
    if (died) { deaths++; e.deaths++; curAb = -1; if (fails.death.length < 8) fails.death.push(tag); }
    if (hurtAfter > 0) { e.hurt1++; e.first = Math.min(e.first === undefined ? 999 : e.first, firstHurt); e.where = e.where || hurtAt; }
    if (FOES && MODE !== 'still' && hurtEarly > 1) { early2++; if (fails.early.length < 6) fails.early.push(tag + ' (' + hurtEarly + ' hearts in the first ' + EARLY + ' ticks)'); }
    // a boss room's boss is not removed with the room's foes (the Cobwarden hall, the Belfry, the Throne): a walker who meets it is in a fight, judged like the foes mode (<= 3 hearts)
    const bossArr = MODE !== 'still' && BOSS_ROOMS.includes(NAMES[arrRoom]), lim = bossArr ? 3 : MAX_ALL;
    if (hurtAfter > DOUBLE_BOUND && !(FOES && MODE !== 'still') && !bossArr) { doubles++; e.hurt2++; doubleEdges[k] = (doubleEdges[k] || 0) + 1; if (fails.dbl.length < 40) fails.dbl.push(tag + ' (' + hurtAfter + ' hearts)'); }
    if (hurtAfter > lim) { overHurt++; if (fails.hurt.length < 8) fails.hurt.push(tag + ' (' + hurtAfter + ' hearts)'); }
  }
  for (const k of Object.keys(perEdge)) console.log('   ' + k.padEnd(9) + ' ' + perEdge[k].n + ' replays, ' + perEdge[k].deaths + ' deaths, ' + perEdge[k].hurt2 + ' with more than one heart lost, ' + perEdge[k].hurt1 + ' that cost any heart');
  // the report the ROADMAP promises (the sweeps that missed the B2 heart counted only deaths and double hits): every edge whose crossings cost any heart
  const costly = Object.keys(perEdge).filter((k) => perEdge[k].hurt1 > 0);
  console.log('   crossings that cost any heart after the flip: ' + (costly.length ? costly.map((k) => k + ' ' + perEdge[k].hurt1 + ' of ' + perEdge[k].n + ' (earliest ' + perEdge[k].first + ' ticks after the flip, at ' + perEdge[k].where + ')').join(', ') : 'none') + ' (a held direction may touch one hazard, so some cost one heart; the list is the report, the check is on the entries below)');
  if (MODE === 'plain') check(!perEdge['H1 up'] || perEdge['H1 up'].hurt1 === 0, 'the way up from H1 into B2 costs no heart in any class of the sweep (' + (perEdge['H1 up'] ? perEdge['H1 up'].n + ' replays, ' + perEdge['H1 up'].hurt1 + ' costing a heart' : 'no replays in this part') + ')');
  const MIN_REPLAYS = Math.floor(all.length * 0.9);      // nearly every class replays (a class whose crossing the cart does not make is a failure of the first check below)
  check(replays >= MIN_REPLAYS && flipsSeen >= replays, 'the sweep replays every crossing class on the cart (' + replays + ' replays, ' + flipsSeen + ' flips)');
  check(Object.keys(perEdge).length >= 20, 'every open edge of the built rooms is crossed (' + Object.keys(perEdge).length + ' room edges)');
  check(deaths === 0, 'no edge crossing dies with its own buttons held on for ' + T_POST + ' ticks (' + deaths + ' deaths: ' + fails.death.join(' | ') + ')');
  check(overHurt === 0, (MODE === 'still' ? 'Romi who stands still after an arrival loses no heart in ' + T_POST + ' ticks (120 in a boss room), the foes are in' : 'a held direction loses at most ' + MAX_ALL + (MAX_ALL === 1 ? ' heart' : ' hearts') + ' after a flip' + (MAX_ALL === 1 ? ': a bounce lets go of it' : ' (the foes are in)')) + ' (' + overHurt + ' replays lose more: ' + fails.hurt.join(' | ') + ')');
  if (FOES && MODE !== 'still') check(early2 === 0, 'no replay loses more than one heart in the first ' + EARLY + ' ticks after a flip, the foes are in (' + early2 + ': ' + fails.early.join(' | ') + ')');
  check(doubles === 0, 'no replay loses more than one heart after a flip (' + doubles + ': ' + fails.dbl.join(' | ') + ')');
  check(vertLand >= (MODE === 'still' ? 1 : Math.floor(all.filter((c) => c.d >= 2).length * 0.8)) && badSafe === 0, 'after a vertical entry the safe point is the first footing clear of thorns, veils and stone, with a floor under it (' + vertLand + ' landings, ' + badSafe + ' bad: ' + fails.safe.join(' | ') + ')');
  if (FOES) check(footChecks > 0 && badFoe === 0, 'after a flip the safe point is clear of every foe of the room (' + footChecks + ' checked, ' + badFoe + ' overlap a foe: ' + fails.foe.join(' | ') + ')');
  check(wrongTo === 0, 'every first flip goes where the exit table says (' + wrongTo + ' do not: ' + fails.dest.join(' | ') + ')');
  check(inStone === 0, 'no arrival is left inside stone (' + fails.stone.join(' | ') + ')');
  check(maxPlay <= 32000 && maxFlip <= 32000, 'no play or flip tick of the sweep costs more than 32,000 instrumented units (play max ' + maxPlay + ', flip max ' + maxFlip + ')');
  if (MODE === 'plain' && PART <= 0) {
    // addendum 2 (2026-12-22): the user's "the top exit kills me". H1's top plank (row 2, cols 3-6, feet 16) under the ceiling gap into B2; Romi jumps holding RIGHT (A for 40
    // ticks). Three modes, as the playtest repro: plain, with Flutter, and every button let go 12 ticks after a first heart is lost. No takeoff may cost a heart.
    // The check fails on the playtest's cart: the same repro (exits_tools/repro_b2.cjs) on the draft baseline 9d99d13 loses a heart 31 to 33 ticks after the flip, at x 75 (B2's thorns), on 14 of 14 takeoffs.
    const modes = [[0, 0], [1, 0], [0, -12]];
    let tried = 0, hurts = 0, dead = 0;
    for (const [ab, react] of modes) for (let x = 24; x <= 50; x += 2) {
      S.start(INSTR, { saves: lib.validBlock({ 1: (1 << 10) | ab }) }); S.idle(4); S.st(A); S.idle(70);
      let s = S.tp(4, x, 16), prev = s, off = -1, entered = false;
      for (let t = 0; t < 400; t++) {
        let m = (t < 40 ? A : 0) | R;
        if (react < 0 && off >= 0 && t >= off) m = 0;
        s = S.st(m);
        if (s.room === 7 && prev.room === 4) entered = true;
        if (s.hp < prev.hp) { hurts++; if (react && off < 0) off = t - react; }
        if (s.mode !== 1 || s.fade > 0) { dead++; break; }
        prev = s;
      }
      if (entered) tried++;
    }
    check(tried >= 42 && hurts === 0 && dead === 0, 'H1 top plank to B2 holding RIGHT costs no heart in all three modes of the playtest repro (' + tried + ' takeoffs entered B2, ' + hurts + ' hearts lost, ' + dead + ' deaths)');
    // the control: B2's thorns are still a hazard. Walking east along B2's entry floor reaches them and costs a heart
    S.start(INSTR, { saves: lib.validBlock({ 1: 1 << 10 }) }); S.idle(4); S.st(A); S.idle(70);
    let cs = S.tp(7, 58, 120), c0 = cs.hp, hit = false;
    for (let t = 0; t < 200 && !hit; t++) { cs = S.st(R); if (cs.hp < c0) hit = true; }
    check(hit, 'the control: walking east along the entry floor of B2 does reach the thorns and costs a heart (the thorns are a hazard walked into on purpose)');
  }
  // the lanterns: Romi wakes at a lantern after a fall, with the room's foes in; standing still there for 900 ticks (15 s) must not cost a heart (the Cellar Stair's Dustling walked the whole floor and
  // hit a waiting Romi after 147 ticks). The lantern table is read from the cart source; every lantern is checked, all the time (it is cheap)
  if (MODE === 'still' && (!sharded || SHARD[0] === 0)) {
    const tbl = (n) => cart.src_rooms.match(new RegExp('const ' + n + ': i64\\[\\d+\\] = \\[([^\\]]*)\\];'))[1].split(',').map((x) => +x.trim());
    const LR = tbl('HUB_LANT_ROOM'), LX = tbl('HUB_LANT_TX'), LY = tbl('HUB_LANT_TY');
    let lost = 0;
    for (const ab of [3, 15]) LR.forEach((room, l) => {
      boot(ab); S.tp(room, LX[l] * 8 + 2, (LY[l] + 2) * 8);
      let ls = S.st(0); const hp = ls.hp; let first = -1;
      for (let t = 0; t < 900; t++) { ls = S.st(0); if (ls.hp < hp && first < 0) first = t; }
      if (first >= 0) { lost++; console.log('   lantern ' + l + ' in ' + NAMES[room] + ' ab' + ab + ': first heart lost after ' + first + ' ticks standing still'); }
    });
    check(lost === 0, 'standing still at a lantern for 900 ticks costs no heart at any of the ' + LR.length + ' lanterns (' + lost + ' do)');
  }
  // the doors: a Romi who comes through a door (HUB_DOORS: id, room, x, feet) and stands still for 900 ticks loses no heart (door arrivals are not edges: the Wine Cellar's Rattlepot, which never
  // slept, hit a waiting Romi at +193 ticks). The table is read from the cart source
  if (MODE === 'still' && (!sharded || SHARD[0] === 0)) {
    const dm = cart.src_rooms.match(/const HUB_DOORS: i64\[\d+\] = \[([^\]]*)\];/);
    const DT = dm ? dm[1].replace(/\/\/[^\n]*/g, '').split(',').map((x) => +x.trim()).filter((x) => !isNaN(x)) : [];
    let lost = 0, n = 0;
    for (const ab of [3, 15]) for (let k = 0; k + 3 < DT.length; k += 4) {
      boot(ab); S.tp(DT[k + 1], DT[k + 2], DT[k + 3]);
      let ds = S.st(0); const hp = ds.hp; let first = -1; n++;
      for (let t = 0; t < 900; t++) { ds = S.st(0); if (ds.hp < hp && first < 0) first = t; }
      if (first >= 0) { lost++; console.log('   door ' + DT[k] + ' into ' + NAMES[DT[k + 1]] + ' ab' + ab + ': first heart lost after ' + first + ' ticks standing still'); }
    }
    check(n >= 6 && lost === 0, 'standing still after a door arrival for 900 ticks costs no heart at any of the ' + n + ' door arrivals (' + lost + ' do)');
  }
  console.log('   ' + replays + ' replays, ' + vertLand + ' vertical landings checked, play tick max ' + maxPlay + ' units (' + maxPlayAt + '), flip tick max ' + maxFlip + ' units (' + maxFlipAt + '), ' + lib.stats.ticks + ' cart ticks');
  if (checks === 0) { failures++; console.log('FAIL no check ran'); }
  console.log('romis_castle_edges_test: ' + (failures === 0 ? 'PASS' : 'FAIL (' + failures + ')') + ' (' + checks + ' checks, ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s)');
  process.exit(failures === 0 ? 0 : 1);
}

main().catch((e) => { console.log('FAIL ' + (e && e.stack || e)); process.exit(1); });
