#!/usr/bin/env node
// romis_castle_exits_test.cjs <REPO> [module.js]
// The user's case (playtest 3: "the top exit kills me"): boot with the user's own save slots, CONTINUE, then every vertical crossing class of every built
// room (walk, jump, tap, late steer, run-up, drop and flutter patterns, west, east and straight up, from every foothold), foes in, at ONE heart,
// with the pattern's buttons held 180 ticks after the flip. Checks:
//   1. the grace contract: no heart is lost within ENTRY_AIR ticks of a vertical flip made in the air, nor within ENTRY_T ticks of its first landing;
//   2. H1 up (the climb into B2's thorns): no death in any class;
//   3. control: the same H1-up classes on a bundle with ENTRY_AIR set to 30 and the first-landing grace removed lose a heart in at least 20 classes
//      (42 were measured on the baseline), so the checks above fail on the old behaviour;
//   4. information: every remaining loss by edge, room, cause (thorns or foe kind), ticks after the flip and ticks since landing.
// ASCII only. Prints "romis_castle_exits_test: PASS".
'use strict';
// the user's case (playtest 3): boot with the user's own save slots, CONTINUE, then every vertical edge crossed with jump/flutter/glide patterns
// and held directions, foes in, at 1 heart and at full. Reports deaths, hearts lost after the flip and what hurt.
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const BOTS = path.join(REPO, 'console', 'tests', 'romis_castle_bots');
const lib = require(path.join(BOTS, 'lib.cjs'));
const HM = require(path.join(BOTS, 'hub_model.cjs'));
const { L, R, D, A } = lib;
const NAMES = ['G0', 'G1', 'G2', 'H0', 'H1', 'H2', 'H3', 'B2', 'L1', 'L3', 'L4'];
const EDGE = ['west', 'east', 'up', 'down'];
const cart = HM.loadCart(REPO);
const C = cart.C;
const roomsSrc = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle', 'hub_rooms.ember'), 'utf8');
const EXITS = roomsSrc.match(/const HUB_EXITS: i64\[\d+\] = \[([\s\S]*?)\];/)[1].replace(/\/\/.*$/gm, '').split(',').map((x) => x.trim()).filter((x) => x).map(Number);
const bundle = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle.ember'), 'utf8');
// op 13 sets the hearts (the user's 5 hearts become 1)
const withOp13 = (src) => lib.instrument(src).replace('    } else if (op == 12) {', '    } else if (op == 13) {\n        g_hub_hp = load(55);\n        tracen(g_hub_hp);\n    } else if (op == 12) {');
const INSTR = withOp13(bundle);
// the old behaviour: a 30-tick air entry and no grace at the first landing
const OLD = bundle.replace('const ENTRY_AIR: i64 = 90;', 'const ENTRY_AIR: i64 = 30;').replace('    if (g_hub_inv < ENTRY_T) { g_hub_inv = ENTRY_T; }\n    g_hub_safe_x = sx;', '    g_hub_safe_x = sx;');
if (OLD === bundle || !OLD.includes('const ENTRY_AIR: i64 = 30;') || OLD.split('g_hub_inv = ENTRY_T; }\n    g_hub_safe_x').length !== 1) throw new Error('the control bundle edit did not apply');
const INSTR_OLD = withOp13(OLD);
// the user's device save (shots/now.epsav): the old round-4 slots
const USER = [1380795137, 34051, 593, 2047, 459747, 0, 0, 0, 0, 0, 0, 49152, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 12, 0, 0, 0, 0, 0, 0, 0, 2117716026].map((v, i) => [i, v]);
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
function patterns() {
  const P = [];
  for (const dir of [0, L, R]) {
    if (dir) P.push({ name: 'walk', dir, f: () => dir });
    P.push({ name: 'jump', dir, f: (t) => (t < 40 ? A : 0) | dir });
    P.push({ name: 'holdA', dir, f: () => A | dir });
    P.push({ name: 'tap', dir, f: (t) => (t < 4 ? A : 0) | dir });
    if (dir) P.push({ name: 'late', dir, f: (t) => (t < 40 ? A : 0) | (t >= 10 ? dir : 0) });
    if (dir) P.push({ name: 'runjump', dir, f: (t) => (t >= 12 ? A : 0) | dir });
    for (const fl of [10, 18, 26]) P.push({ name: 'flutter' + fl, dir, f: (t) => ((t < fl - 1) || t >= fl ? A : 0) | dir });
    P.push({ name: 'drop', dir, plank: true, f: (t) => (t === 0 ? D | A : (A | dir)) });
  }
  return P;
}
const T_PRE = 160, T_POST = 180;
const edgeOf = (px, py) => (px + 3 < 0 ? 0 : px + 3 >= 160 ? 1 : py + 5 < 0 ? 2 : py + 5 >= 128 ? 3 : -1);
function crossings() {
  const out = [];
  const pats = patterns();
  for (let ri = 0; ri < NAMES.length; ri++) {
    const fh = footholds(ri), seen = new Set(), m = new HM.Model(cart, cart.rooms[NAMES[ri]].kinds, 3);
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
        if (d < 2) break;
        const key = [d, m.px >> 2, m.vy >> 9, Math.sign(m.vx), p.name, p.dir].join(',');
        if (!seen.has(key)) { seen.add(key); out.push({ room: ri, x: f.x, feet: f.feet, pi, d, exit: EXITS[ri * 4 + d] }); }
        break;
      }
    }
  }
  return out;
}
let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const ENTRY_AIR = 90, ENTRY_T = C.ENTRY_T;

// replay classes at one heart on a session; returns one record per class that flipped
function replay(S, INS, classes) {
  const pats = patterns(), recs = [];
  for (const c of classes) {
    const p = pats[c.pi];
    S.start(INS, { saves: USER }); S.idle(4); S.st(A); S.idle(70);
    S.tp(c.room, c.x, c.feet);
    S.setSlot(54, 13); S.setSlot(55, 1); S.tick(0); S.setSlot(54, 0); S.setSlot(55, 0);
    let s = S.st(0), prev = s, tFlip = -1, tLand = -1, died = false, groundFlip = false;
    const losses = [];
    const tag = NAMES[c.room] + ' ' + EDGE[c.d] + ' from (' + c.x + ',' + c.feet + ') ' + p.name + (p.dir === L ? ' L' : p.dir === R ? ' R' : '');
    for (let t = 0; t < T_PRE + T_POST; t++) {
      s = S.st(p.f(t));
      if (s.mode !== 1 || s.fade > 0) {
        // the death tick: the cause is read from the last live state (thorns under Romi, else the foes in the room)
        const mt = new HM.Model(cart, cart.rooms[NAMES[prev.room]].kinds, 0);
        const px = prev.x >> 8, py = prev.y >> 8, spike = mt.hitKind(px - 2, py - 2, 10, 14, C.T_SPIKE);
        const foes = []; for (let i = 0; i < 6; i++) { const k = prev['e' + i + 'k']; if (k && k !== 3 && k !== 12 && k !== 11) foes.push(k); }
        died = true; losses.push({ t: tFlip < 0 ? -1 : t - tFlip, sinceLand: tLand < 0 ? 'air' : t - tLand, why: 'death by ' + (spike ? 'thorns' : 'foe kinds ' + foes.join('/')), room: NAMES[prev.room] }); break;
      }
      if (s.room !== prev.room && tFlip < 0) { tFlip = t; groundFlip = !!s.ground; }
      if (tFlip >= 0 && tLand < 0 && s.ground && s.pend < 0 && t > tFlip + 1) tLand = t;
      if (tFlip >= 0 && s.hp < prev.hp) {
        const mt = new HM.Model(cart, cart.rooms[NAMES[s.room]].kinds, 0);
        const px = prev.x >> 8, py = prev.y >> 8, spike = mt.hitKind(px - 2, py - 2, 10, 14, C.T_SPIKE);
        const foes = []; for (let i = 0; i < 6; i++) { const k = s['e' + i + 'k']; if (k) foes.push(k); }
        losses.push({ t: t - tFlip, sinceLand: tLand < 0 ? 'air' : t - tLand, why: spike ? 'thorns' : 'foe kinds ' + foes.join('/'), room: NAMES[s.room] });
      }
      prev = s;
      if (tFlip < 0 && t >= T_PRE) break;
      if (tFlip >= 0 && t - tFlip >= T_POST) break;
    }
    if (tFlip < 0 && !died) continue;
    recs.push({ c, tag, tFlip, died: died && tFlip >= 0, losses, groundFlip });
  }
  return recs;
}

async function main() {
  const S = new lib.Sess(await require(MODULE)());
  const all = crossings();
  console.log('-- ' + all.length + ' vertical crossing classes (abilities 3, the user save, 1 heart)');
  S.start(INSTR, { saves: USER }); S.idle(4); S.st(A); let s0 = S.idle(70);
  console.log('   continue: mode ' + s0.mode + ' room ' + NAMES[s0.room] + ' hp ' + s0.hp + '/' + s0.maxhp + ' hstate ' + s0.hstate);
  const recs = replay(S, INSTR, all);
  const per = {};
  for (const r of recs) {
    const k = NAMES[r.c.room] + ' ' + EDGE[r.c.d]; const e = per[k] || (per[k] = { n: 0, deaths: 0, hurt: 0 });
    e.n++; if (r.died) e.deaths++; if (r.losses.length) e.hurt++;
  }
  for (const k of Object.keys(per)) console.log('   ' + k.padEnd(10) + ' ' + String(per[k].n).padStart(3) + ' replays, ' + per[k].deaths + ' deaths, ' + per[k].hurt + ' hurt after the flip');
  // 1. the grace contract
  const bad = [];
  for (const r of recs) for (const l of r.losses) {
    if (l.why.indexOf('death') === 0 && l.t < 0) continue;      // a death before the flip: a test artefact (the replay's teleport)
    if (r.groundFlip) continue;
    const inAir = l.t >= 0 && l.t < ENTRY_AIR && l.sinceLand === 'air';
    const afterLand = l.sinceLand !== 'air' && l.sinceLand < ENTRY_T;
    if (inAir || afterLand) bad.push(r.tag + ' lost at ' + l.t + ' (landing +' + l.sinceLand + ', ' + l.why + ')');
  }
  check(bad.length === 0, 'the grace contract: no heart lost within ' + ENTRY_AIR + ' ticks of an air flip or ' + ENTRY_T + ' ticks of its first landing (' + bad.length + ' violations' + (bad.length ? ', e.g. ' + bad[0] : '') + ')');
  // 2. H1 up
  const h1 = recs.filter((r) => r.c.room === 4 && r.c.d === 2);
  const h1deaths = h1.filter((r) => r.died).length, h1hurt = h1.filter((r) => r.losses.length).length;
  console.log('   H1 up: ' + h1.length + ' classes, ' + h1deaths + ' deaths, ' + h1hurt + ' lose a heart');
  check(h1.length >= 100 && h1deaths === 0, 'H1 up (into B2): no death in all ' + h1.length + ' classes (' + h1deaths + ' died)');
  // 3. control: the old behaviour
  const ctl = replay(S, INSTR_OLD, all.filter((c) => c.room === 4 && c.d === 2));
  const ctlHurt = ctl.filter((r) => r.losses.length).length, ctlDied = ctl.filter((r) => r.died).length;
  console.log('   control (old behaviour, H1 up): ' + ctl.length + ' classes, ' + ctlHurt + ' lose a heart, ' + ctlDied + ' die');
  check(ctlHurt >= 20, 'control: on the old 30-tick grace the same H1-up classes lose a heart in at least 20 classes (' + ctlHurt + ')');
  // 4. information
  console.log('-- remaining losses (information, not a failure)');
  const info = {};
  for (const r of recs) for (const l of r.losses) {
    const k = NAMES[r.c.room] + ' ' + EDGE[r.c.d] + ' | ' + (l.room || '?') + ' | ' + l.why;
    const e = info[k] || (info[k] = { n: 0, tmin: 1e9, tmax: -1, lmin: 1e9, lmax: -1 });
    e.n++; if (l.t >= 0) { e.tmin = Math.min(e.tmin, l.t); e.tmax = Math.max(e.tmax, l.t); }
    if (l.sinceLand !== 'air') { e.lmin = Math.min(e.lmin, l.sinceLand); e.lmax = Math.max(e.lmax, l.sinceLand); }
  }
  for (const k of Object.keys(info)) { const e = info[k]; console.log('   ' + k + ': ' + e.n + ' cases, ' + e.tmin + '..' + e.tmax + ' ticks after the flip, ' + (e.lmax >= 0 ? e.lmin + '..' + e.lmax : 'in the air') + ' since landing'); }
  console.log(checks + ' checks, ' + failures + ' failed');
  console.log(failures ? 'romis_castle_exits_test: FAIL' : 'romis_castle_exits_test: PASS');
  process.exit(failures ? 1 : 0);
}
main().catch((e) => { console.log('FAIL ' + (e && e.stack || e)); process.exit(1); });
