#!/usr/bin/env node
// kit_lint.cjs <REPO>: the static checks of Romi's Castle kit (no cart run). A wing builder runs it after every edit of a room file or a table.
//   rooms      all 22 literals exist and are 16 rows of 20 tiles
//   exits      every exit has a reciprocal one, and the doorway cells line up on both sides (rows 13-14 style doorways, floor and ceiling gaps)
//   entities   the wing tables: rows sorted by room, at most 6 a room, the first-row tables agree, nothing inside stone, walkers have floor, doors exist
//   counts     motes 0..HUB_NMOTES-1 and hearts 0..HUB_NHEARTS-1 once each, one shrine per ability, the lantern tables agree with the lantern entities
//   graph      every room can be reached from the start through exits and doors
// ASCII only. Prints "kit_lint: PASS" or the failures; exit code 1 on a failure.
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const DIR = path.join(REPO, 'console', 'carts', 'romis_castle');
const read = (n) => fs.readFileSync(path.join(DIR, n), 'utf8');
let fails = 0;
const check = (ok, msg) => { if (!ok) { fails++; console.log('FAIL ' + msg); } };

const NAMES = ['g0', 'g1', 'g2', 'h0', 'h1', 'h2', 'h3', 'b2', 'l1', 'l3', 'l4', 'u2', 'u1', 'u3', 'u6', 'u5', 'r3', 'r2', 'r1', 'd2', 'f1', 'f2'];
const RN = ['G0', 'G1', 'G2', 'H0', 'H1', 'H2', 'H3', 'B2', 'L1', 'L3', 'L4', 'U2', 'U1', 'U3', 'U6', 'U5', 'R3', 'R2', 'R1', 'D2', 'F1', 'F2'];
const files = fs.readdirSync(DIR).filter((f) => /^hub_rooms.*\.ember$/.test(f));
const all = files.map(read).join('\n');
const consts = {};
for (const m of read('constants.ember').matchAll(/const (\w+): i64 = (-?\d+);/g)) consts[m[1]] = +m[2];
const table = (name) => {
  const m = new RegExp('const ' + name + ': i64\\[(\\d+)\\] = \\[([\\s\\S]*?)\\];').exec(all);
  if (!m) return null;
  const v = m[2].replace(/\/\/.*$/gm, '').split(',').map((x) => x.trim()).filter((x) => x).map((x) => (x in consts ? consts[x] : (/^-?\d+$/.test(x) ? +x : NaN)));
  check(v.length === +m[1] && v.every((x) => !Number.isNaN(x)), name + ' has ' + v.length + ' numbers, declared ' + m[1]);
  return v;
};
const num = (name) => { const m = new RegExp('const ' + name + ': i64 = (\\d+);').exec(all); return m ? +m[1] : NaN; };

// rooms
const rooms = NAMES.map((n, i) => {
  const m = new RegExp('fn hub_room_' + n + '\\(\\) \\{\\s*hub_load\\(r"""([\\s\\S]*?)"""\\);').exec(all);
  check(!!m, 'room ' + RN[i] + ' (hub_room_' + n + ') has a literal');
  if (!m) return null;
  const rows = m[1].split('\n');
  check(rows.length === 16 && rows.every((r) => r.length === 20), RN[i] + ' is 16 rows of 20 tiles');
  return rows;
});
const SOLID = '#=%bx';
const solid = (r, row, col) => SOLID.includes(rooms[r][row][col]);
const open = (r, row, col) => !solid(r, row, col);

// exits
const EX = table('HUB_EXITS');
const NR = 22;
check(EX && EX.length === NR * 4, 'HUB_EXITS has 22 rooms');
const DOORS = table('HUB_DOORS') || [];
if (EX && rooms.every((x) => x)) {
  for (let r = 0; r < NR; r++) for (let d = 0; d < 4; d++) {
    const to = EX[r * 4 + d];
    if (to < 0) continue;
    const back = EX[to * 4 + (d ^ 1)];
    // edge reciprocity: exit d of r leads to `to`, which must lead back through the opposite edge (a one-way hatch would be a door instead)
    check(back === r, RN[r] + ' exit ' + 'WEUD'[d] + ' leads to ' + RN[to] + ', which must lead back (' + (back < 0 ? 'wall' : RN[back]) + ')');
    const cells = [];
    for (let k = 0; k < (d < 2 ? 16 : 20); k++) {
      const a = d === 0 ? open(r, k, 0) : d === 1 ? open(r, k, 19) : d === 2 ? open(r, 0, k) : open(r, 15, k);
      const b = d === 0 ? open(to, k, 19) : d === 1 ? open(to, k, 0) : d === 2 ? open(to, 15, k) : open(to, 0, k);
      cells.push(a && b);
    }
    let run = 0, best = 0;
    for (const c of cells) { run = c ? run + 1 : 0; best = Math.max(best, run); }
    check(best >= 2, RN[r] + ' ' + 'WEUD'[d] + ' to ' + RN[to] + ': the doorway cells open on both sides (' + cells.map((c) => (c ? 1 : 0)).join('') + ') need two in a row');
  }
}

// entities
const EKN = { 0: 'none', 1: 'dust', 2: 'lantern', 3: 'arch', 4: 'chalk', 5: 'snail', 6: 'kite', 7: 'guard', 8: 'pot', 9: 'moth', 10: 'spout', 11: 'mote', 12: 'heart', 13: 'shrine', 14: 'scroll', 15: 'hide', 16: 'key' };
const TABLES = [['HUB_ENTS', 'HUB_ENT0', 0, 11], ['HUB_ENTS_C', 'HUB_ENT0_C', 11, 5], ['HUB_ENTS_D', 'HUB_ENT0_D', 16, 4], ['HUB_ENTS_E', 'HUB_ENT0_E', 20, 2]];
const ents = [];
for (const [tn, fn, base, n] of TABLES) {
  const t = table(tn), f = table(fn);
  check(!!t && !!f, tn + ' and ' + fn + ' exist');
  if (!t || !f) continue;
  check(f.length === n + 1 && t.length === f[n] * 5, fn + ' has ' + n + ' rooms and ends at the row count ' + (t.length / 5));
  for (let i = 0; i < t.length / 5; i++) {
    const [r, k, tx, ty, p] = t.slice(i * 5, i * 5 + 5);
    check(r >= base && r < base + n, tn + ' row ' + i + ' is room ' + r + ', outside ' + base + '..' + (base + n - 1));
    const first = f[r - base], end = f[r - base + 1];
    check(i >= first && i < end, tn + ' row ' + i + ' (room ' + RN[r] + ') is outside its first-row range ' + first + '..' + end);
    ents.push({ r, k, tx, ty, p, tn });
  }
  for (let q = 0; q < n; q++) check(f[q + 1] - f[q] <= 6 && f[q + 1] >= f[q], RN[base + q] + ' holds ' + (f[q + 1] - f[q]) + ' entities (at most 6)');
}
const motes = ents.filter((e) => e.k === 11).map((e) => e.p).sort((a, b) => a - b);
const hearts = ents.filter((e) => e.k === 12).map((e) => e.p).sort((a, b) => a - b);
check(motes.length === num('HUB_NMOTES') && motes.every((v, i) => v === i), 'the motes are 0..' + (num('HUB_NMOTES') - 1) + ' once each (' + motes.join(',') + ')');
check(hearts.length === num('HUB_NHEARTS') && hearts.every((v, i) => v === i), 'the hearts are 0..' + (num('HUB_NHEARTS') - 1) + ' once each (' + hearts.join(',') + ')');
const sh = ents.filter((e) => e.k === 13).map((e) => e.p).sort();
check(sh.join() === '0,1,2,3', 'one shrine per ability: Flutter, Glide, Dash, Hover (' + sh.join(',') + ')');
const LR = table('HUB_LANT_ROOM'), LX = table('HUB_LANT_TX'), LY = table('HUB_LANT_TY');
const lants = ents.filter((e) => e.k === 2);
check(lants.length === 5, 'five lantern entities (' + lants.length + ')');
for (const e of lants) {
  const i = LR.indexOf(e.r);
  check(i >= 0 && LX[i] === e.tx && LY[i] === e.ty, 'the lantern in ' + RN[e.r] + ' at (' + e.tx + ',' + e.ty + ') matches HUB_LANT_ROOM/TX/TY');
}
const door = (id) => { for (let i = 0; i + 3 < DOORS.length; i += 4) if (DOORS[i] === id) return DOORS.slice(i, i + 4); return null; };
for (const e of ents) {
  const row = rooms[e.r];
  if (!row) continue;
  const at = (tx, ty) => (tx < 0 || tx > 19 || ty < 0 || ty > 15 ? '#' : row[ty][tx]);
  const nm = EKN[e.k] + ' in ' + RN[e.r] + ' at (' + e.tx + ',' + e.ty + ')';
  if ([1, 5, 7].includes(e.k)) check('#=%bx-'.includes(at(e.tx, e.ty + 1)), nm + ' stands on floor');
  if ([11, 12, 14, 16].includes(e.k)) check(!SOLID.includes(at(e.tx, e.ty)), nm + ' is not inside stone');
  if (e.k === 3 && e.p >= 20) {
    const dr = door(e.p);
    check(!!dr, nm + ': door ' + e.p + ' has a row in HUB_DOORS');
    if (dr) check(dr[1] >= 0 && dr[1] < NR, 'door ' + e.p + ' leads to a room');
  }
  if (e.k === 15 && e.p >= 100) { const dr = door(e.p); check(!!dr, nm + ': the hidden arch ' + e.p + ' has a row in HUB_DOORS'); }
}
for (let i = 0; i + 3 < DOORS.length; i += 4) {
  const [id, to, x, feet] = DOORS.slice(i, i + 4);
  const row = rooms[to];
  if (!row) continue;
  let clear = true;
  for (let ty = (feet - 10) >> 3; ty <= (feet - 1) >> 3; ty++) for (let tx = x >> 3; tx <= (x + 5) >> 3; tx++) if ('#=%b'.includes(row[ty][tx])) clear = false;      // chalk is broken by the time a door is used
  let floor = false;
  for (let tx = x >> 3; tx <= (x + 5) >> 3; tx++) if ('#=%bx-'.includes(row[feet >> 3][tx])) floor = true;
  check(clear && floor && feet % 8 === 0, 'door ' + id + ' puts Romi at x ' + x + ' feet ' + feet + ' in ' + RN[to] + ': a clear box standing on floor');
}

// graph
if (EX) {
  const seen = new Set([0]); const q = [0];
  while (q.length) {
    const r = q.shift();
    const next = [];
    for (let d = 0; d < 4; d++) if (EX[r * 4 + d] >= 0) next.push(EX[r * 4 + d]);
    for (const e of ents) if (e.r === r && ((e.k === 3 && e.p >= 20) || (e.k === 15 && e.p >= 100))) { const dr = door(e.p); if (dr) next.push(dr[1]); }
    for (const n of next) if (!seen.has(n)) { seen.add(n); q.push(n); }
  }
  check(seen.size === NR, 'every room is reachable from the start through exits and doors (' + seen.size + ' of ' + NR + ': missing ' + RN.filter((_, i) => !seen.has(i)).join(' ') + ')');
}
console.log(fails ? 'kit_lint: FAIL (' + fails + ')' : 'kit_lint: PASS');
process.exit(fails ? 1 : 0);
