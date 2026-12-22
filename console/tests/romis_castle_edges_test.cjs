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
//     a floor under it; the arrival is never inside stone for more than a tick; no play or flip tick costs more than 28,000 instrumented units.
// ROMI_HUB_PART=a..d runs a quarter of the classes (CI runs the four parts in parallel). ASCII only. Prints "romis_castle_edges_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');

const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const BOTS = path.join(REPO, 'console', 'tests', 'romis_castle_bots');
const lib = require(path.join(BOTS, 'lib.cjs'));
const HM = require(path.join(BOTS, 'hub_model.cjs'));
const { L, R, D, A } = lib;
// ROMI_HUB_PART a..d runs a quarter of the crossing classes (class i runs in part 'abcd'[i % 4]: CI runs the four in parallel, each under 90 s); any other value runs them all
const PARTS = ['a', 'b', 'c', 'd'];
const PART = PARTS.indexOf(process.env.ROMI_HUB_PART || '');
const NAMES = ['G0', 'G1', 'G2', 'H0', 'H1', 'H2', 'H3', 'B2', 'L1', 'L3', 'L4'];
const EDGE = ['west', 'east', 'up', 'down'];

let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();

const cart = HM.loadCart(REPO);
const C = cart.C;
const roomsSrc = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle', 'hub_rooms.ember'), 'utf8');
const EXITS = roomsSrc.match(/const HUB_EXITS: i64\[\d+\] = \[([\s\S]*?)\];/)[1].replace(/\/\/.*$/gm, '').split(',').map((x) => x.trim()).filter((x) => x).map(Number);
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
    P.push({ name: 'drop', dir, plank: true, f: (t) => (t === 0 ? D | A : dir) });
  }
  return P;
}

const T_PRE = 160, T_POST = 150, ABS = [0, 1];
const edgeOf = (px, py) => (px + 3 < 0 ? 0 : px + 3 >= 160 ? 1 : py + 5 < 0 ? 2 : py + 5 >= 128 ? 3 : -1);

function crossings() {
  const out = [];
  for (let ri = 0; ri < NAMES.length; ri++) {
    const fh = footholds(ri);
    for (const ab of ABS) {
      const pats = patterns(ab), seen = new Set(), m = new HM.Model(cart, cart.rooms[NAMES[ri]].kinds, ab);
      for (const f of fh) for (let pi = 0; pi < pats.length; pi++) {
        const p = pats[pi];
        if (p.plank && !f.plank) continue;
        Object.assign(m, { vx: 0, vy: 0, coyote: 0, buf: 0, drop: 0, flut: 0, dashed: 0, dash_t: 0, grace: 0, pips: C.HOVER_T, hovering: false, gliding: false, flut_t: 0, kb_t: 0, kb_dir: 0, web: false, prev: 0, inv: 0, face: 0 });
        m.place(f.x, f.feet); m.step(0);
        for (let t = 0; t < T_PRE; t++) {
          m.step(p.f(t));
          if (m.hitKind(m.px, m.py, C.HB_W, C.HB_H, C.T_SPIKE)) break;
          const d = edgeOf(m.px, m.py);
          if (d < 0) continue;
          const along = d < 2 ? m.py : m.px;
          const key = [d, along >> 2, m.vy >> 9, Math.sign(m.vx), p.name, p.dir].join(',');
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
  const all = PART < 0 ? every : every.filter((_, i) => i % PARTS.length === PART);
  console.log('-- ' + every.length + ' crossing classes from the model, ' + all.length + ' in ' + (PART < 0 ? 'this run (all parts)' : 'part ' + PARTS[PART]) + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
  const perEdge = {};
  let maxPlayAt = '', maxFlipAt = '';
  let curAb = -1, replays = 0, deaths = 0, overHurt = 0, badSafe = 0, inStone = 0, maxPlay = 0, maxFlip = 0, flipsSeen = 0, vertLand = 0;
  const fails = { death: [], hurt: [], safe: [], stone: [] };
  const boot = (ab) => { S.start(INSTR, { saves: lib.validBlock({ 1: (1 << 10) | ab }) }); S.idle(4); S.st(A); S.idle(70); curAb = ab; };
  for (const c of all) {
    const p = patterns(c.ab)[c.pi];
    if (curAb !== c.ab) boot(c.ab);
    S.tpFresh(c.room, c.x, c.feet);
    let s = S.st(0), prev = s, tFlip = -1, hurtAfter = 0, died = false, landedChecked = true, stoneRun = 0, entryD = -1;
    const tag = NAMES[c.room] + ' ' + EDGE[c.d] + ' ab' + c.ab + ' from (' + c.x + ',' + c.feet + ') ' + p.name + (p.dir === L ? ' L' : p.dir === R ? ' R' : '');
    for (let t = 0; t < T_PRE + T_POST; t++) {
      s = S.st(p.f(t));
      const u = S.units[S.units.length - 1];
      if (prev.pend >= 0) { if (u > maxFlip) { maxFlip = u; maxFlipAt = tag + ' t' + t; } } else if (u > maxPlay) { maxPlay = u; maxPlayAt = tag + ' t' + t + ' in ' + NAMES[s.room] + ' at (' + (s.x >> 8) + ',' + (s.y >> 8) + ') hp ' + s.hp + ' inv ' + s.inv; }
      if (s.mode !== 1 || s.fade > 0) { died = true; break; }
      if (s.room !== prev.room) {
        flipsSeen++;
        entryD = [0, 1, 2, 3].find((d) => EXITS[prev.room * 4 + d] === s.room);
        if (tFlip < 0) tFlip = t;
        landedChecked = !(entryD >= 2);
        S.clearEnts();
      }
      if (tFlip >= 0 && s.hp < prev.hp) hurtAfter += prev.hp - s.hp;
      // the arrival is never left inside stone (a tick of overlap is the corner nudge at work)
      const mt = new HM.Model(cart, cart.rooms[NAMES[s.room]].kinds, 0);
      const px = s.x >> 8, py = s.y >> 8;
      if (s.pend < 0 && mt.hitSolid(px, py, C.HB_W, C.HB_H)) { if (++stoneRun === 3) { inStone++; if (fails.stone.length < 6) fails.stone.push(tag + ' in ' + NAMES[s.room] + ' at (' + px + ',' + py + ')'); } } else stoneRun = 0;
      // after a vertical entry: the first grounded tick records the safe point, at a footing clear of thorns, veils and stone, with a floor under it
      if (!landedChecked && s.ground && s.pend < 0) {
        landedChecked = true; vertLand++;
        const [sx, sy, pend] = S.safePoint();
        const clear = !mt.hitKind(sx, sy, C.HB_W, C.HB_H, C.T_SPIKE) && !mt.hitKind(sx, sy, C.HB_W, C.HB_H, C.T_VEIL) && !mt.hitSolid(sx, sy, C.HB_W, C.HB_H) && mt.floorRow(sx, sy + C.HB_H, C.HB_W) !== 0;
        if (pend !== 0 || !clear) { badSafe++; if (fails.safe.length < 6) fails.safe.push(tag + ': landed in ' + NAMES[s.room] + ' at (' + px + ',' + (py + C.HB_H) + '), safe point (' + sx + ',' + (sy + C.HB_H) + ') pending ' + pend); }
      }
      prev = s;
      if (tFlip < 0 && t >= T_PRE) break;
      if (tFlip >= 0 && t - tFlip >= T_POST) break;
    }
    if (tFlip < 0 && !died) continue;
    replays++;
    const k = NAMES[c.room] + ' ' + EDGE[c.d];
    const e = perEdge[k] || (perEdge[k] = { n: 0, deaths: 0, hurt2: 0 });
    e.n++;
    if (died) { deaths++; e.deaths++; curAb = -1; if (fails.death.length < 8) fails.death.push(tag); }
    if (hurtAfter > 1) { overHurt++; e.hurt2++; if (fails.hurt.length < 8) fails.hurt.push(tag + ' (' + hurtAfter + ' hearts)'); }
  }
  for (const k of Object.keys(perEdge)) console.log('   ' + k.padEnd(9) + ' ' + perEdge[k].n + ' replays, ' + perEdge[k].deaths + ' deaths, ' + perEdge[k].hurt2 + ' with more than one heart lost');
  check(replays >= (PART < 0 ? 1200 : 300) && flipsSeen >= replays, 'the sweep replays every crossing class on the cart (' + replays + ' replays, ' + flipsSeen + ' flips)');
  check(Object.keys(perEdge).length >= 20, 'every open edge of the built rooms is crossed (' + Object.keys(perEdge).length + ' room edges)');
  check(deaths === 0, 'no edge crossing dies with its own buttons held on for ' + T_POST + ' ticks (' + deaths + ' deaths: ' + fails.death.join(' | ') + ')');
  check(overHurt === 0, 'a held direction loses at most one heart after a flip: a bounce lets go of it (' + overHurt + ' replays lose more: ' + fails.hurt.join(' | ') + ')');
  check(vertLand >= (PART < 0 ? 1200 : 300) && badSafe === 0, 'after a vertical entry the safe point is the first footing clear of thorns, veils and stone, with a floor under it (' + vertLand + ' landings, ' + badSafe + ' bad: ' + fails.safe.join(' | ') + ')');
  check(inStone === 0, 'no arrival is left inside stone (' + fails.stone.join(' | ') + ')');
  check(maxPlay <= 28000 && maxFlip <= 28000, 'no play or flip tick of the sweep costs more than 28,000 instrumented units (play max ' + maxPlay + ', flip max ' + maxFlip + ')');
  console.log('   ' + replays + ' replays, ' + vertLand + ' vertical landings checked, play tick max ' + maxPlay + ' units (' + maxPlayAt + '), flip tick max ' + maxFlip + ' units (' + maxFlipAt + '), ' + lib.stats.ticks + ' cart ticks');
  if (checks === 0) { failures++; console.log('FAIL no check ran'); }
  console.log('romis_castle_edges_test: ' + (failures === 0 ? 'PASS' : 'FAIL (' + failures + ')') + ' (' + checks + ' checks, ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s)');
  process.exit(failures === 0 ? 0 : 1);
}

main().catch((e) => { console.log('FAIL ' + (e && e.stack || e)); process.exit(1); });
