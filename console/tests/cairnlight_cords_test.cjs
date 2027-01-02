#!/usr/bin/env node
// cairnlight_cords_test.cjs <REPO> <module.js> [--quick]
// THE LONG LAND, package ll-cords: cords, pulls, plates, the lift and the dusk eye (console/carts/cairnlight/long_cords.ember). Driver, host and books are those of cairnlight_stores_test.cjs and cairnlight_belts_test.cjs. Sections:
//   words     names, recipes, what each leaves; the islands have none of it; one line of help
//   net       48 parts and no more, 12 cells a tick, lamps, cut and mended, a pull at each end, nothing in work at rest
//   between   a lamp between two nets
//   telling   a cord that is dug and a block that comes while a net is told; a pull while the list of what is to be looked at is full
//   plates    you, a creature, a heap, a bundle, a load, a good of the belts; a block is no weight; the door between two plates shuts on nobody
//   hears     belts, spouts and who rides on them, points, stops, kegs, bells, a sluice plug
//   dusk      the dusk eye by day, by night, and when one was away at nightfall
//   into      ground, floor and wall; the line that is drawn with the button held
//   lift      you, a heap, a bundle, a good, a load, a creature up and down; no room over a head, somebody under it, on its edge, its cord cut; a ceiling, a spring, a boat in its way; goods on one while another waits; twenty at once; it does not pull itself for ever
//   riding    a battery that dies at every moment of a ride
//   border    a net, a lift with a bundle and a line of belts over the border of two region files: a battery that dies at every moment at which something has reached the store, also while writes fail
//   asleep    a net of which the far end is not made yet; cords and a lift that nobody is left to tell
//   programs  the game of the day before shows such a world and does not play it
//   random    nets built, pulled, dug, blown up, ridden, left and come back to, killed at all moments, writes that fail: after each round every net is as its pulls say, every lift is there, every item is there once
//   units     twelve nets at rest and busy
// Each has controls: a game with one wrong line must fail. ASCII only. Prints "cairnlight_cords_test: PASS".
'use strict';
const path = require('path');
const fs = require('fs');
const zlib = require('zlib');
const v8 = require('v8');
const B = require('./cairnlight_belts_test.cjs');
const { S, K, belt, crate, spout, held, goods, workOf, countHere, readInto, stand, stick, me, F1, many, off } = B;
const { CART, FLOOR, mutate, rng, cmd, run, tk, same, show, sum } = S;
const QUICK = process.argv.includes('--quick'), EVERY = +(process.env.CORDS_EVERY || 0);          // (CORDS_EVERY=n: of the moments at which the battery dies every n-th)
const ONLY = (process.env.CORDS_ONLY || '').split(',').filter(Boolean), SKIP = (process.env.CORDS_SKIP || '').split(',').filter(Boolean), asked = new Set();
const want = (n) => { asked.add(n); return (ONLY.length === 0 || ONLY.includes(n)) && !SKIP.includes(n); };
let M, fails = 0, checks = 0;
const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else if (process.env.VERBOSE) console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const CORD = K.B_CORD, PLATE = K.B_PLATE, PULL = K.B_PULL, LIFT = K.B_LIFT, EYE = K.B_EYE;

S.setMore(B.OPS.replace('fn more_ops(op: i64) {', 'fn more_ops(op: i64) {\n    cd_ops(op);') + `
fn cd_ops(op: i64) {
    if (op == 800) { g_inv_id[23] = load(51); g_inv_n[23] = 1; g_sel = 23; g_force_place = false; let was: i64 = vox_get(load(52), load(53), load(54)); g_msg = 0;          // a block where the test wants it, by the game's own steps
        let ok: bool = place_ok(load(51), load(52), load(53), load(54)); if (ok) { vox_set(load(52), load(53), load(54), load(51)); ll_put(load(51), load(52), load(53), load(54)); on_placed(load(51), load(52), load(53), load(54)); } g_inv_n[23] = 0; g_inv_id[23] = 0; g_sel = 0; tracen(ok ? 1 : 0); tracen(g_msg); }
    if (op == 801) { tracen(cd_n); tracen(cd_i); tracen(cd_qn); tracen(cd_kn); tracen(cd_hn); { let mut n: i64 = 0; for (let mut i: i64 = 0; i < cd_qn; i += 1) { if (cd_qf[i] >= 4) { n += 1; } } tracen(n); } tracen(cd_ln); tracen(cd_pn); tracen(cd_night ? 1 : 0); tracen(g_lag); tracen(g_play_t); }
    if (op == 802) { let d: i64 = load(55); for (let mut k: i64 = 0; k < load(54); k += 1) { tracen(vox_get(load(51) + (d == 0 ? k : 0), load(52) + (d == 1 ? k : 0), load(53) + (d == 2 ? k : 0))); } }          // a row of blocks along x, y or z
    if (op == 807) { for (let mut x: i64 = load(51); x < load(51) + load(53); x += 1) { for (let mut z: i64 = load(52); z < load(52) + load(53); z += 1) { for (let mut y: i64 = load(54); y < load(54) + load(55); y += 1) { let v: i64 = vox_get(x, y, z); if (v > 0 && v < 128) { if (cd_is(v) || cd_hears(v)) { tracen(x); tracen(y); tracen(z); tracen(v); } } } } } }          // what belongs to a net and what hears one, in a box
    if (op == 808) { let mut n: i64 = 0; for (let mut i: i64 = 0; i < lk_pn; i += 1) { n += 1; } tracen(lk_lit_n()); tracen(n); tracen(lk_blasts); tracen(cd_bt); tracen(cd_bk == 0 ? 0 : 1); }
    if (op == 809) { let n: i64 = ct_nearest(30); tracen(n); if (n != 0) { tracen(thing_get(n, 1)); tracen(thing_get(n, 2)); tracen(thing_get(n, 3)); tracen(thing_get(n, 4) >> 20); tracen(thing_get(n, 5)); } }
    if (op == 810) { tracen(ct_put(load(51), load(52), load(53), load(54))); }
    if (op == 811) { tracen(ld_put(load(51), load(52), load(53), 1, LD_FULL)); }
    if (op == 812) { let o: i64 = ld_at(load(51), load(52), load(53)); tracen(o); }
    if (op == 813) { g_it_id[load(51)] = load(52); g_it_n[load(51)] = 7; g_it_x[load(51)] = load(53); g_it_y[load(51)] = load(54); g_it_z[load(51)] = load(55); g_it_t[load(51)] = 1; g_it_hold[load(51)] = 1 << 30; body_size(16 + load(51), 100, 100, 0); body_set(16 + load(51), load(53), load(54), load(55)); }          // a heap that lies where the test wants it and does not fly to you
    if (op == 814) { for (let mut i: i64 = 0; i < NITEM; i += 1) { if (g_it_id[i] != 0) { tracen(g_it_id[i]); tracen(g_it_x[i]); tracen(g_it_y[i]); tracen(g_it_z[i]); } } }
    if (op == 815) { g_py = load(51); g_px = load(52); g_pz = load(53); player_place(); }
    if (op == 817) { tracen(g_px); tracen(g_py); tracen(g_pz); tracen(vox_get(load(51), load(52), load(53))); tracen(vox_get(load(51), load(52) + 1, load(53))); }
    if (op == 818) { let mut n: i64 = 0; let mut y0: i64 = 0; for (let mut k: i64 = 0; k < load(54); k += 1) { if (vox_get(load(51), load(52) + k, load(53)) == B_LIFT) { n += 1; y0 = load(52) + k; } } tracen(eye_y()); tracen(n); tracen(y0); }
    if (op == 1617) { g_warm = WARM_MAX; }
    if (op == 819) { for (let mut h: i64 = H_CORD; h <= H_EYE; h += 1) { tracen((g_hint_seen >> h) & 1); } }
    if (op == 820) { tracen(g_mode); tracen(vox_ready()); tracen(cd_fix ? 1 : 0); tracen(g_py); tracen(st_vx); tracen(st_vz); let mut y0: i64 = 0; for (let mut y: i64 = 40; y < 70; y += 1) { if (vox_get(load(51), y, load(52)) == B_LIFT) { y0 = y; } } tracen(y0); tracen(vox_get(g_px >> 8, g_py >> 8, g_pz >> 8)); tracen(g_play_t); }
    if (op == 821) { for (let mut x: i64 = load(51); x < load(51) + load(53); x += 1) { for (let mut z: i64 = load(52); z < load(52) + load(53); z += 1) { for (let mut y: i64 = load(54); y < load(54) + load(55); y += 1) { let v: i64 = vox_get(x, y, z); if ((v == B_LAMP || v == B_LAMP_OUT) && st_at(K_LIT, x, y, z) == 0) { tracen(x); tracen(y); tracen(z); tracen(v); } } } } }          // lamps that are no thing of the land
    if (op == 822) { let k: i64 = gd_key(load(51), load(52), load(53)); tracen(cd_v(k)); for (let mut d: i64 = 0; d < 6; d += 1) { let e: i64 = cd_at(k, d); tracen(cd_v(e)); tracen(st_at(K_PULL, gd_kx(e), e & 127, gd_kz(e)) != 0 ? 1 : 0); let mut has: i64 = 0; for (let mut i: i64 = 0; i < cd_kn; i += 1) { if (cd_k[i] == e) { has = 1; } } tracen(has); } tracen(cd_night ? 1 : 0); tracen(night_level()); tracen(g_time - g_t0); }          // what lies round a cell, is it a thing, is it among the sources near
    if (op == 823) { cd_blown(load(51), load(52), load(53)); tracen(cd_qn); let x: i64 = load(51) + load(54); let y: i64 = load(52) - 4; let z: i64 = load(53) + load(55); tracen(cd_use(vox_get(x, y, z), x, y, z) ? 1 : 0); }          // a blast asks for every cord round it, and in the same tick somebody pulls
    if (op == 824) { if (load(54) != 0) { tracen(bt_put(load(51), load(52), load(53), 0)); } else { thing_del(st_at(BT_KIND, load(51), load(52), load(53))); } }          // a boat lies there, or is gone
    if (op == 825) { for (let mut h: i64 = H_CORD; h <= H_EYE; h += 1) { cursor(0 - 400, 0); tracen(hint_l1(h)); cursor(0 - 400, 0); tracen(hint_l2(h)); } }          // how wide the lines of help are
    if (op == 816) { tracen(st_hands(ST_BD, ST_F)); tracen(st_pn); }
    if (op == 803) { tracen(cd_use(vox_get(load(51), load(52), load(53)), load(51), load(52), load(53)) ? 1 : 0); }
    if (op == 804) { tracen(g_px); tracen(g_py); tracen(g_pz); tracen(g_ground); tracen(g_warm); tracen(eye_y()); }
    if (op == 805) { for (let mut i: i64 = 0; i < NC; i += 1) { if (c_k[i] != 0) { tracen(c_k[i]); tracen(c_x(i)); tracen(c_y(i)); tracen(c_z(i)); } } }
    if (op == 806) { let c: i64 = at(load(51), load(52), load(53)); g_face = load(54); g_hit = c; g_force_place = load(55) != 0; tracen(place_block() ? 1 : 0); tracen(g_msg); g_force_place = false; }
}
`);
const place = async (s, id, x, y, z) => { const e = await cmd(s, 800, id, x, y, z); return { ok: e[0] === 1, msg: e[1] }; };
const row = (s, x, y, z, n, dx, dy, dz) => cmd(s, 802, x, y, z, n, dx, dy, dz);
const get = async (s, x, y, z) => (await cmd(s, 14, x, y, z, 0))[0];
const info = async (s) => { const e = await cmd(s, 801); return { n: e[0], i: e[1], q: e[2], src: e[3], held: e[4], doors: e[5], lifts: e[6], plates: e[7], night: e[8], lag: e[9], t: e[10] }; };
const use = (s, x, y, z) => cmd(s, 803, x, y, z);
const seen = async (s, op, args, ly, mask) => { s.cmd(op, ...args); const st = s.tick(mask || 0, 0, ly || 0, 0, 0); if (s.host.drv) s.host.drv.poll(); await new Promise((f) => setImmediate(f)); return st; };          // a look in the very tick in which the stick is pushed
const end = (g) => { if (g.host.drv) g.host.drv.unbind(); };

// ---- a picture of the nets round a place, and whether everybody was told what is true ----
const D6 = [[1, 0, 0], [-1, 0, 0], [0, 1, 0], [0, -1, 0], [0, 0, 1], [0, 0, -1]], at3 = (x, y, z) => x + ',' + y + ',' + z;
const netty = (v) => v >= CORD && v <= EYE && v !== LIFT, isDoor = (v) => v === K.B_DOOR || (v >= K.B_DOOR_1 && v < K.B_DOOR_O + 8), isOpen = (v) => v >= K.B_DOOR_O && v < K.B_DOOR_O + 8;
async function netsOf(s, x0, z0, size, y0, rows) { const e = await cmd(s, 807, x0, z0, size, y0 === undefined ? FLOOR - 1 : y0, rows || 13), m = new Map(); for (let i = 0; i < e.length; i += 4) m.set(at3(e[i], e[i + 1], e[i + 2]), e[i + 3]); return m; }
function wrongIn(m, night, still) {          // what is not as its net says (still: no lift is on its way, so each stands at its end)
  const seen = new Set(), on = new Map(), bad = [], lost = []; let nets = 0;          // (lost: pulled cords of a net that has no source at all: the file of its other half is older. The slow look round you finds them)
  for (const [k, v] of m) {
    if (!netty(v) || seen.has(k)) continue; nets++; const cells = [k]; seen.add(k); let pulled = false, source = false;
    for (let i = 0; i < cells.length; i++) { const [x, y, z] = cells[i].split(',').map(Number), w = m.get(cells[i]); if (w > CORD + 1) source = true; if (w === PLATE + 1 || w === PULL + 1 || (w === EYE && night)) pulled = true; for (const [a, b, c] of D6) { const q = at3(x + a, y + b, z + c); if (!seen.has(q) && netty(m.get(q))) { seen.add(q); cells.push(q); } } }
    if (!source && cells.some((c) => m.get(c) === CORD + 1)) { lost.push(...cells); for (const c of cells) on.set(c, true); continue; }
    if (cells.length > 48) bad.push('a net of ' + cells.length); for (const c of cells) { on.set(c, pulled); const w = m.get(c); if ((w === CORD || w === CORD + 1) && w !== CORD + (pulled ? 1 : 0)) bad.push('cord ' + c + ' is ' + w); }
  }
  for (const [k, v] of m) {
    if (netty(v)) continue; const [x, y, z] = k.split(',').map(Number), near = D6.map(([a, b, c]) => on.get(at3(x + a, y + b, z + c))).filter((o) => o !== undefined); if (!near.length) continue; const pulled = near.some((o) => o);
    if ((v === K.B_LAMP || v === K.B_LAMP_OUT) && (v === K.B_LAMP) !== pulled) bad.push('lamp ' + k + ' is ' + (v === K.B_LAMP ? 'lit' : 'out'));
    if (still && v === LIFT) for (const [a, , c] of D6) { const o = on.get(at3(x + a, y, z + c)), d = pulled ? 1 : -1; if ((a || c) && o !== undefined && on.get(at3(x + a, y + d, z + c)) !== undefined) bad.push('lift ' + k + ' is not at its end'); }
    if (isDoor(v) && isOpen(v) !== pulled) bad.push('door ' + k + ' is ' + (isOpen(v) ? 'open' : 'shut')); if ((v === K.TK_P0 || v === K.TK_P1) && (v === K.TK_P1) !== pulled) bad.push('point ' + k);
  }
  return { bad, nets, lost };
}
const cords = async (s, x, y, z, n, dir) => { let ok = true; for (let k = 0; k < n; k++) ok = (await place(s, CORD, x + (dir === 0 ? k : 0), y + (dir === 1 ? k : 0), z + (dir === 2 ? k : 0))).ok && ok; return ok; };
const body = async (s) => { const e = await cmd(s, 804); return { x: e[0], y: e[1], z: e[2], ground: e[3], warm: e[4], eye: e[5] }; };
const liftAt = async (s, x, z, y0, n) => { const r = await row(s, x, y0 === undefined ? FLOOR - 1 : y0, z, n || 13, 1); return r.map((v, i) => (v === LIFT ? (y0 === undefined ? FLOOR - 1 : y0) + i : 0)).filter(Boolean); };

// ================================================================ names, recipes, looks
async function wordsSection() {
  section('words');
  const g = await S.fresh(CART), { s, bx, bz } = g, said = []; for (const id of [CORD, PLATE, PULL, LIFT, EYE]) said.push((await cmd(s, 124, id)).slice(0, 2).map((v) => v + 400)); check(said.every(([a, b]) => a >= 16 && a < 60 && b > 40 && b <= 104) && new Set(said.map((x) => x[1])).size >= 4, 'each has a name and a line of use (' + JSON.stringify(said) + ')');
  await S.give(s, 2, K.B_WORKSTONE, 1); await S.put(s, K.B_WORKSTONE, bx + 1, bz + 1); const made = [];
  for (const [id, n, ...w] of [['B_CORD', 8, ['B_REEDS', 4], ['I_RESIN', 1]], ['B_PULL', 1, ['B_BOARDS', 1], ['B_CORD', 1]], ['B_PLATE', 1, ['B_SLATE', 2], ['B_CORD', 1]], ['B_LIFT', 1, ['I_BRONZE', 4], ['B_BOARDS', 2], ['B_CORD', 4]], ['B_EYE', 1, ['B_GLASS', 1], ['B_STONE', 1], ['I_BRONZE', 1]], ['B_BELL', 1, ['I_BRONZE', 2], ['B_BOARDS', 1]]]) {
    for (let i = 0; i < 24; i++) await S.give(s, i, 0, 0); for (let i = 0; i < w.length; i++) await S.give(s, i, K[w[i][0]], w[i][1]); const e = await cmd(s, 613, S.recipe(id)), left = []; for (const [q] of w) left.push((await cmd(s, 14, 0, 0, 0, K[q]))[1]); made.push(e[0] === 1 && (await cmd(s, 14, 0, 0, 0, K[id]))[1] === n && left.every((c) => c === 0)); }
  check(made.every(Boolean), 'made at the workstone as the plan has them (' + made + ')');
  const leaves = []; for (let id = CORD; id <= EYE; id++) leaves.push((await cmd(s, 717, id)).join(':')); check(leaves.join(' ') === '53:30:2 53:30:2 55:30:2 55:30:2 57:30:2 57:30:2 59:30:2 60:30:2', 'dug with the hatchet each leaves its own thing, pulled or not (' + leaves + ')');
  const isles = async (src) => { const h = await S.fresh(src, { bare: true }), o = []; for (const w of [0, 1, 2, 3]) o.push((await cmd(h.s, 716, w, S.recipe('B_CORD'), S.recipe('B_LIFT'))).slice(0, 2).join('')); end(h); return o.join(' '); };
  const q = await isles(CART); check(q === '00 00 00 11', 'only the Long Land makes them (' + q + ')'); const c = await isles(mutate(CART, '(o >= B_BELT && o <= B_EYE)) || g_world == 3', '(o >= B_BELT && o <= B_SPOUT)) || g_world == 3')); control(c !== '00 00 00 11', 'recipes that every world has (' + c + ')');
  // one line of help the first time
  await cmd(s, 710); const hints = []; for (const id of [CORD, LIFT, EYE]) { await S.give(s, 0, id, 1); await cmd(s, 6, 0); await run(s, 36, 0); hints.push((await cmd(s, 819))[id === CORD ? 0 : id === LIFT ? 1 : 2]); } check(hints.join('') === '111', 'the first one in the hand brings its line of help (' + hints + ')');
  const wide = (await cmd(s, 825)).map((v) => v + 400); check(wide.length === 6 && wide.every((v) => v > 40 && v <= 146), 'and both lines stand on their plate (' + wide + ')'); end(g);
}

// ================================================================ the net
async function netSection() {
  section('net');
  { const g = await S.fresh(CART), { s, bx, bz } = g, v0 = (await cmd(s, 704))[3]; await cords(s, bx - 11, F1, bz + 2, 23, 0); await cords(s, bx + 11, F1 + 1, bz + 2, 1, 1); const v1 = (await cmd(s, 704))[3]; check(v0 < 200 && v1 >= 300 && v1 % 100 === v0 % 100, 'the first cord marks the world: ' + v0 + ' becomes ' + v1);
    await cords(s, bx - 11, F1 + 1, bz + 2, 22, 0); await place(s, PULL, bx - 11, F1 + 2, bz + 2); const e = await place(s, CORD, bx - 10, F1 + 2, bz + 2); await run(s, 20, 0); let m = await netsOf(s, bx - 12, bz - 12, 24); check([...m.values()].filter(netty).length === 48 && e.ok, 'a net of 48 parts (' + [...m.values()].filter(netty).length + ')');
    const no = await place(s, CORD, bx - 9, F1 + 2, bz + 2), no2 = await place(s, PLATE, bx - 9, F1 + 2, bz + 2); await run(s, 10, 0); check(!no.ok && !no2.ok && no.msg === K.M_CORD_LONG && await get(s, bx - 9, F1 + 2, bz + 2) === 0, 'one more is refused with a sentence (' + JSON.stringify([no, no2]) + ')');
    const far = [[bx + 11, F1 + 2, bz + 2], [bx + 12, F1, bz + 2]]; for (const [x, y, z] of far) await cmd(s, 16, x, y, z, 0); await place(s, K.B_LAMP, bx - 11, F1, bz + 3); await place(s, K.B_LAMP, bx + 11, F1, bz + 3); await run(s, 30, 0); m = await netsOf(s, bx - 12, bz - 12, 24); check(wrongIn(m, 0).bad.length === 0 && m.get(at3(bx + 11, F1, bz + 3)) === K.B_LAMP_OUT, 'lamps beside a cord that is not pulled are out (' + wrongIn(m, 0).bad + ')');
    await use(s, bx - 11, F1 + 2, bz + 2); const n = []; for (let i = 0; i < 9; i++) { n.push([...(await netsOf(s, bx - 12, bz - 12, 24)).values()].filter((v) => v === CORD + 1).length); } await run(s, 10, 0); m = await netsOf(s, bx - 12, bz - 12, 24);
    const steps = n.map((v, i) => v - (i ? n[i - 1] : 0)).filter((v) => v > 0); check(n.at(-1) === 47 && steps.length >= 4 && steps.every((v) => v <= 12), 'the pull runs, at most 12 cells a tick: one sees it (' + n + ')'); check(wrongIn(m, 0).bad.length === 0 && m.get(at3(bx + 11, F1, bz + 3)) === K.B_LAMP, 'and lights the lamp at its end (' + wrongIn(m, 0).bad + ')');
    // cut in the middle: the part without the pull goes out; mended: lit again
    await cmd(s, 604, bx, F1, bz + 2); await cmd(s, 604, bx, F1 + 1, bz + 2); await run(s, 30, 0); m = await netsOf(s, bx - 12, bz - 12, 24); check(wrongIn(m, 0).bad.length === 0 && wrongIn(m, 0).nets === 2 && m.get(at3(bx + 11, F1, bz + 3)) === K.B_LAMP_OUT && m.get(at3(bx - 11, F1, bz + 3)) === K.B_LAMP, 'cut in two, the part without the pull is let go (' + wrongIn(m, 0).bad + ')');
    await place(s, CORD, bx, F1, bz + 2); await run(s, 30, 0); m = await netsOf(s, bx - 12, bz - 12, 24); check(wrongIn(m, 0).bad.length === 0 && m.get(at3(bx + 11, F1, bz + 3)) === K.B_LAMP, 'mended it is pulled again (' + wrongIn(m, 0).bad + ')');
    // nothing at rest
    const a = await info(s); await run(s, 200, 0); const b = await info(s); check(a.i >= a.n && b.q === 0 && b.lifts === 0 && b.doors === 0, 'at rest nothing is in work (' + JSON.stringify(b) + ')'); end(g); }
  // two pulls on one cord, and two sources
  { const g = await S.fresh(CART), { s, bx, bz } = g; await place(s, PULL, bx - 4, F1, bz + 2); await cords(s, bx - 3, F1, bz + 2, 6, 0); await place(s, PULL, bx + 3, F1, bz + 2); await place(s, PLATE, bx, F1, bz + 3); await place(s, K.B_LAMP, bx, F1 + 1, bz + 2); await run(s, 40, 0);
    const look = async () => [await get(s, bx - 4, F1, bz + 2), await get(s, bx + 3, F1, bz + 2), await get(s, bx, F1, bz + 3), await get(s, bx, F1 + 1, bz + 2)], L1 = K.B_LAMP, L0 = K.B_LAMP_OUT, o = []; o.push(await look());
    await use(s, bx - 4, F1, bz + 2); await run(s, 12, 0); o.push(await look()); await use(s, bx + 3, F1, bz + 2); await run(s, 12, 0); o.push(await look()); await cmd(s, 120, bx, F1 + 1, bz + 3, 0, 0); await run(s, 12, 0); o.push(await look()); await use(s, bx - 4, F1, bz + 2); await run(s, 12, 0); await cmd(s, 120, bx, F1, bz - 3, 0, 0); await run(s, 60, 0); o.push(await look()); await use(s, bx + 3, F1, bz + 2); await run(s, 12, 0); o.push(await look());
    check(JSON.stringify(o) === JSON.stringify([[PULL, PULL, PLATE, L0], [PULL + 1, PULL + 1, PLATE, L1], [PULL, PULL, PLATE, L0], [PULL, PULL, PLATE + 1, L1], [PULL + 1, PULL + 1, PLATE, L1], [PULL, PULL, PLATE, L0]]), 'a pull at each end of a cord: what one does the other does; and it is pulled as long as the pulls or the plate are (' + JSON.stringify(o) + ')'); end(g); }
}

// a cord that is dug, or a block that comes, while the net is being told (three lamps a tick: it takes a while); and a pull while sixty-four cells wait to be looked at
async function tellingSection() {
  section('telling');
  const dug = async (src) => { const g = await S.fresh(src), { s, bx, bz } = g, z = bz + 3, n = 20, o = []; await place(s, PULL, bx - 10, F1, z); await cords(s, bx - 9, F1, z, n, 0); for (let k = 0; k < n; k++) await place(s, K.B_LAMP, bx - 9 + k, F1, z + 1); await run(s, 60, 0);
    for (const block of [0, K.B_SLATE]) { const x = bx - 10 + n - (block ? 1 : 0); await use(s, bx - 10, F1, z); await run(s, 2, 0); const q = await info(s); await cmd(s, 604, x, F1, z); if (block) await cmd(s, 16, x, F1, z, block); await run(s, 60, 0); o.push((q.i < q.n ? 1 : 0) + ':' + await get(s, x, F1, z)); } o.push(wrongIn(await netsOf(s, bx - 12, bz - 12, 24), 0).bad.length); end(g); return o.join(' '); };
  const a = await dug(CART), A = '1:0 1:' + K.B_SLATE + ' 0'; check(a === A, 'a cord that is dug while its net is told stays dug, and a block that comes into its cell stays there (' + a + ')'); const b = await dug(mutate(CART, 'if ((v == B_CORD || v == B_CORD + 1) && v != to) {', 'if (v < B_PLATE && v != to) {')); control(b !== A, 'a net that writes its cords over whatever is there by now (' + b + ')');
  const full = async (src) => { const g = await S.fresh(src), { s, bx, bz } = g, x = bx - 6, y = F1 + 4, z = bz + 6; let n = 0; for (let i = -4; i < 5; i += 2) for (let j = -4; j < 5; j += 2) for (let k = -4; k < 5; k += 2) { await cmd(s, 16, x + i, y + j, z + k, CORD); n++; } await place(s, PULL, bx + 4, F1, bz - 4); await place(s, K.B_LAMP, bx + 5, F1, bz - 4); await run(s, 200, 0); const e = await cmd(s, 823, x, y, z, 10, -10); await run(s, 200, 0); const o = [n > 64 ? 1 : 0, e[0], e[1], await get(s, bx + 5, F1, bz - 4) === K.B_LAMP ? 1 : 0].join(' '); end(g); return o; };
  const c = await full(CART); check(c === '1 64 1 1', 'a pull in the tick in which a blast asks for more than sixty-four cords is heard (' + c + ')'); const d = await full(mutate(CART, '    cd_qn = min(cd_qn + 1, 64); cd_q[', '    if (cd_qn == 64) { return; } cd_qn += 1; cd_q[')); control(d !== '1 64 1 1', 'a pull that is forgotten because the list is full (' + d + ')');
}

// a lamp between two nets: one is pulled, and only a plate of it, which nobody stands on, touches the lamp; the other is pulled and let go
async function betweenSection() {
  section('between');
  const two = async (src) => { const g = await S.fresh(src), { s, bx, bz } = g, z = bz + 3, o = []; await place(s, PULL, bx - 4, F1, z); await cords(s, bx - 3, F1, z, 2, 0); await place(s, PLATE, bx - 1, F1, z); await place(s, K.B_LAMP, bx, F1, z); await cords(s, bx + 1, F1, z, 3, 0); await place(s, PULL, bx + 4, F1, z); await run(s, 40, 0); const lit = async () => { await run(s, 24, 0); o.push(await get(s, bx, F1, z) === K.B_LAMP ? 1 : 0); }; await lit(); await use(s, bx - 4, F1, z); await lit(); await use(s, bx + 4, F1, z); await lit(); await use(s, bx + 4, F1, z); await lit(); await use(s, bx - 4, F1, z); await lit(); end(g); return o.join(''); };
  const a = await two(CART); check(a === '01110', 'of two nets beside one lamp the one that is pulled counts, also where only a plate of it that nobody stands on touches the lamp (' + a + ')'); const b = await two(mutate(CART, 'if (cd_k[i] == e && cd_kp[i] != 0) { return true; }', '')); control(b !== '01110', 'a net that is judged by the plate beside the lamp (' + b + ')');
}

// ================================================================ plates, and the door between two of them
async function platesSection() {
  section('plates');
  const g = await S.fresh(CART), { s, bx, bz } = g, x = bx + 4, z = bz + 4; await place(s, PLATE, x, FLOOR, z); await place(s, K.B_LAMP, x, FLOOR - 1, z); await run(s, 40, 0); const lit = async () => (await get(s, x, FLOOR, z)) - PLATE + ((await get(s, x, FLOOR - 1, z)) === K.B_LAMP ? 10 : 0), r = {};
  r.free = await lit(); await cmd(s, 120, x, F1, z, 0, 0); await run(s, 8, 0); r.you = await lit(); await cmd(s, 120, bx, F1, bz, 0, 0); await run(s, 30, 0); r.still = await lit(); await run(s, 30, 0); r.left = await lit();
  await cmd(s, 22, K.K_TUFT, x, F1, z); await run(s, 6, 0); r.creature = await lit(); await cmd(s, 33); await run(s, 60, 0); r.gone = await lit();
  await cmd(s, 813, 2, K.I_TIN, x * 256 + 128, F1 * 256, z * 256 + 128); await run(s, 12, 0); r.heap = await lit(); await cmd(s, 813, 2, 0, 0, 0, 0); await run(s, 60, 0); r.taken = await lit();
  await cmd(s, 609, K.I_TIN, 20, x, F1, z); await run(s, 30, 0); r.bundle = await lit(); await S.settle(s); await cmd(s, 617); r.land = await lit(); r.list = (await S.listsOf(s)).filter((q) => q.kind === 33).length; await cmd(s, 120, x + 1, F1, z, 0, 0); await cmd(s, 120, x, F1, z, 0, 0); await run(s, 20, 0); await cmd(s, 120, bx, F1, bz, 0, 0); await run(s, 70, 0); r.up = await lit();
  await cmd(s, 811, x, F1, z); await run(s, 30, 0); r.load = await lit(); await cmd(s, 16, x, F1, z, 0); { const t = (await cmd(s, 812, x, F1, z))[0]; check(t > 0, 'a load lies there'); }
  check(r.free === 0 && r.you === 11 && r.still === 11 && r.left === 0 && r.creature === 11 && r.gone === 0 && r.heap === 11 && r.taken === 0 && r.bundle === 11 && r.land === 11 && r.list === 0 && r.up === 0 && r.load === 11, 'a plate is pulled by you, a creature, a heap, a bundle (also when it is a thing of the land) and a load, and two thirds of a second longer (' + JSON.stringify(r) + ')'); end(g);
  // a block is no weight: a crate, a lift
  { const h = await S.fresh(CART); await place(h.s, PLATE, h.bx + 4, FLOOR, h.bz); await S.give(h.s, 23, K.B_CRATE, 1); await S.put(h.s, K.B_CRATE, h.bx + 4, h.bz); await run(h.s, 40, 0); check(await get(h.s, h.bx + 4, FLOOR, h.bz) === PLATE, 'a block that stands on it does not press it'); end(h); }
  // goods from a belt come to lie on the plate and ring; a belt that leads away takes them on
  { const h = await S.fresh(CART), t = h.s, a = h.bx, b = h.bz + 3; await crate(t, a - 6, b, [K.I_TIN, 45]); await spout(t, a - 5, b); await belt(t, a - 4, b, 1, 4); await place(t, PLATE, a, FLOOR, b); await place(t, K.B_LAMP, a, FLOOR - 1, b); await cmd(t, 120, a, F1, b - 8, 0, 0); await run(t, 400, 0); const on = await goods(t), want = await countHere(t); const one = on.filter((q) => q.x === a && q.y === F1).length, p = await get(t, a, FLOOR, b), L0 = await get(t, a, FLOOR - 1, b);
    check(one === 1 && p === PLATE + 1 && L0 === K.B_LAMP, 'a belt that ends at a plate lays its good there, and the plate is pulled (' + JSON.stringify([one, p, L0]) + ')'); await belt(t, a + 1, b, 1, 3); await crate(t, a + 4, b); await run(t, 1500, 0); await cmd(t, 617); const c = await countHere(t), st = await held(t, a + 4, b); check(many(st) === 45 && c[K.I_TIN] === want[K.I_TIN] && await get(t, a, FLOOR, b) === PLATE, 'a belt that leads away takes them on, all of them (' + JSON.stringify([st, c[K.I_TIN]]) + ')'); end(h); }
  // the door between two plates, nobody is shut in it
  const door = async (src) => {
    const h = await S.fresh(src), t = h.s, a = h.bx, b = h.bz + 2, q = []; for (let k = -3; k <= 3; k++) for (let y = 0; y < 3; y++) await cmd(t, 16, a + k, F1 + y, b, K.B_SLATE); for (let y = 0; y < 2; y++) { await cmd(t, 16, a, F1 + y, b, 0); await cmd(t, 9, 0, 0); await place(t, K.B_DOOR, a, F1 + y, b); } await place(t, PLATE, a, FLOOR, b - 1); await place(t, PLATE, a, FLOOR, b + 1); await place(t, CORD, a, FLOOR, b); await cmd(t, 120, a, F1, b - 4, 0, 0); await run(t, 50, 0); const shut = isOpen(await get(t, a, F1, b)), m0 = wrongIn(await netsOf(t, a - 8, b - 8, 16), 0).bad; let jam = 0, opened = 0, viol = 0;
    for (let i = 0; i < 420; i++) { const st = await seen(t, 817, [a, F1, b], i < 130 || (i > 220 && i < 350) ? -127 : 0), e = st.extra; q.push(e[2]); const o = isOpen(e[3]) && isOpen(e[4]); opened += o ? 1 : 0; if (e[2] + K.HW > b * 256 + 224 && e[2] - K.HW < b * 256 + 256 && !o) jam++; if (i === 200) await cmd(t, 9, 32768, 0); viol = Math.max(viol, st.viol || 0); }
    const e = await body(t), fin = isOpen(await get(t, a, F1, b)); await run(t, 60, 0); const m1 = wrongIn(await netsOf(t, a - 8, b - 8, 16), 0).bad; end(h); return { shut, through: Math.max(...q) > (b + 1) * 256, back: e.z < b * 256, jam, opened, fin, m0, m1, viol };
  };
  const d = await door(CART); check(!d.shut && d.through && d.back && d.jam === 0 && !d.fin && d.opened > 20 && d.viol === 0 && d.m0.length + d.m1.length === 0, 'a door with a plate on each side opens before you and shuts behind you, there and back, never on you (' + JSON.stringify(d) + ')');
  const still = async (src) => { const h = await S.fresh(src), t = h.s, a = h.bx, b = h.bz + 2; for (let k = -3; k <= 3; k++) for (let y = 0; y < 3; y++) await cmd(t, 16, a + k, F1 + y, b, K.B_SLATE); for (let y = 0; y < 2; y++) { await cmd(t, 16, a, F1 + y, b, 0); await cmd(t, 9, 0, 0); await place(t, K.B_DOOR, a, F1 + y, b); } await place(t, PULL, a + 1, FLOOR, b); await place(t, CORD, a, FLOOR, b); await use(t, a + 1, FLOOR, b); await run(t, 12, 0); const o = isOpen(await get(t, a, F1, b)); await cmd(t, 120, a, F1, b, 0, 0); await cmd(t, 815, F1 * 256, a * 256 + 128, b * 256 + 200); await run(t, 5, 0); await use(t, a + 1, FLOOR, b); await run(t, 90, 0); const stays = isOpen(await get(t, a, F1, b)); await cmd(t, 120, a, F1, b - 3, 0, 0); await run(t, 20, 0); const now = isOpen(await get(t, a, F1, b)); end(h); return [o, stays, now].map(Number).join(''); };
  const a1 = await still(CART); check(a1 === '110', 'who stands in the doorway keeps it open, and it shuts when he has gone (' + a1 + ')');
  const a2 = await still(mutate(CART, '        if (!hit) { to = facing_id(k, q); }', '        to = facing_id(k, q);')); control(a2 !== '110', 'a door that shuts on whoever stands in it (' + a2 + ')'); const a3 = await still(mutate(CART, ' } else { cd_ask(k, 4); } }', ' } }')); control(a3 !== '110', 'a door that is not tried again (' + a3 + ')');
}
// ================================================================ what else hears it
async function hearsSection() {
  section('hears');
  // a line of belts stands while it is pulled, and the spout; whoever rides on it stands, too; then it goes on, and everything arrives
  const line = async (src, what) => {
    const g = await S.fresh(src), { s, bx, bz } = g, z = bz + 4, r = {}; await crate(s, bx - 6, z, [K.I_TIN, 50], [K.I_TIN, 50]); await spout(s, bx - 5, z); await belt(s, bx - 4, z, 1, 8); await crate(s, bx + 4, z); const X = what === 'spout' ? bx - 5 : bx; await place(s, PULL, X, what === 'spout' ? F1 : FLOOR, z - 1); await cmd(s, 120, bx, F1, bz - 6, 0, 0); await run(s, 300, 0);
    const n = async () => many(await held(s, bx + 4, z)); r.before = await n(); await use(s, X, what === 'spout' ? F1 : FLOOR, z - 1); await run(s, 260, 0); const a = await n(); await run(s, 400, 0); r.stands = (await n()) === a; r.lie = (await goods(s)).length; await cmd(s, 120, bx, F1, z, 0, 0); const p = await body(s); await run(s, 60, 0); r.rides = (await body(s)).x - p.x; await cmd(s, 120, bx, F1, bz - 6, 0, 0);
    await use(s, X, what === 'spout' ? F1 : FLOOR, z - 1); await run(s, 30, 0); const d0 = await goods(s); await cmd(s, 120, bx, F1, z, 0, 0); const p1 = await body(s); await run(s, 40, 0); r.goes = (await body(s)).x - p1.x; await cmd(s, 120, bx, F1, bz - 6, 0, 0); await run(s, 900, 0); await cmd(s, 617); r.all = await n(); r.tin = (await countHere(s))[K.I_TIN]; end(g); return r;
  };
  const a = await line(CART, 'belt'); check(a.before > 0 && a.stands && a.lie >= 2 && a.rides === 0 && a.goes > 300 && a.all === 100 && a.tin === 100, 'a belt beside a pulled cord stands, and what is behind it and whoever is on it; let go it runs on, and all of it arrives (' + JSON.stringify(a) + ')');
  const b = await line(CART, 'spout'); check(b.stands && b.lie === 0 && b.rides > 300 && b.all === 100 && b.tin === 100, 'a spout beside one stops pouring, the belts run on (' + JSON.stringify(b) + ')');
  const c = await line(mutate(CART, ' || (cd_hn > 0 && cd_held(x, y - 1, z))) {', ') {'), 'belt'); control(!c.stands, 'goods that do not ask whether their belt stands (' + JSON.stringify(c) + ')');
  // a belt dug away while it stands, its cord after it, and a belt laid there again
  const again = async (src) => { const g = await S.fresh(src), { s, bx, bz } = g; await belt(s, bx, bz + 4, 1, 1); await place(s, PULL, bx, FLOOR, bz + 3); await use(s, bx, FLOOR, bz + 3); await run(s, 10, 0); const h1 = (await info(s)).held; await cmd(s, 604, bx, FLOOR, bz + 4); await run(s, 4, 0); await cmd(s, 604, bx, FLOOR, bz + 3); await run(s, 10, 0); const h2 = (await info(s)).held; end(g); return [h1, h2].join(''); };
  const q = await again(CART); check(q === '10', 'a belt that is dug away and its cord after it: the next one laid there runs (' + q + ')'); const q2 = await again(mutate(CART, '{ cd_hold(e, false); if (cd_hears(w))', '{ if (cd_hears(w))')); control(q2 !== '10', 'a belt that is remembered as standing for ever (' + q2 + ')');
  // track: a point is thrown, a stop lets the cart go and holds the next
  { const g = await S.fresh(CART), { s, bx, bz } = g, z = bz + 5; await cmd(s, 120, bx, F1, bz - 6, 0, 0); for (let k = -8; k <= 10; k++) await cmd(s, 16, bx + k, FLOOR, z, k === 0 ? K.TK_STOP : K.B_TRACK + 1); await cmd(s, 16, bx + 8, FLOOR, z + 1, K.B_TRACK); await cmd(s, 16, bx + 8, FLOOR, z, K.TK_P0);
    await place(s, CORD, bx, FLOOR, z - 1); await cords(s, bx + 1, FLOOR, z - 1, 8, 0); await place(s, PULL, bx, FLOOR, z - 2); await cmd(s, 810, bx, FLOOR, z, 1); await run(s, 60, 0); const c0 = await cmd(s, 809), p0 = await get(s, bx + 8, FLOOR, z); await use(s, bx, FLOOR, z - 2); await run(s, 12, 0); const p1 = await get(s, bx + 8, FLOOR, z); await run(s, 60, 0); const c1 = await cmd(s, 809); await use(s, bx, FLOOR, z - 2); await run(s, 12, 0); const p2 = await get(s, bx + 8, FLOOR, z);
    check(p0 === K.TK_P0 && p1 === K.TK_P1 && p2 === K.TK_P0 && c0[1] === bx && c1[1] > bx, 'a point is thrown and set back, a stop lets its cart go (' + JSON.stringify([p0, p1, p2, c0.slice(1, 4), c1.slice(1, 4)]) + ')'); end(g); }
  // a keg in the moment of the pull, not when it is put beside a pulled cord; and what it tears apart is not lost
  { const g = await S.fresh(CART), { s, bx, bz } = g; await place(s, PULL, bx - 9, F1, bz); await cords(s, bx - 8, F1, bz, 14, 0); await use(s, bx - 9, F1, bz); await run(s, 12, 0); await crate(s, bx + 7, bz + 1, [K.I_TIN, 50], [K.I_SILK, 31]); await belt(s, bx + 6, bz - 1, 1, 3); await cmd(s, 718, bx + 7, F1, bz - 1, K.I_BRONZE, 9); await S.give(s, 20, K.I_RESIN, 1); const want = await countHere(s); await place(s, K.B_KEG, bx + 6, F1, bz); await run(s, 30, 0); const n0 = (await cmd(s, 808))[0];
    await use(s, bx - 9, F1, bz); await run(s, 12, 0); const n1 = (await cmd(s, 808))[0]; await use(s, bx - 9, F1, bz); await run(s, 12, 0); const n2 = (await cmd(s, 808))[0], b0 = (await cmd(s, 808))[2]; await cmd(s, 120, bx - 10, F1, bz - 8, 0, 0); await run(s, 260, 0); const b1 = (await cmd(s, 808))[2], m = await netsOf(s, bx - 12, bz - 12, 24); await S.settle(s); const now = await countHere(s);
    check(n0 === 0 && n1 === 0 && n2 === 1 && b1 === b0 + 1 && same(now, want, [K.I_TIN, K.I_SILK, K.I_BRONZE]) && wrongIn(m, 0).bad.length === 0, 'a keg is lit in the moment of a pull, not by being set beside a cord; crate, belt and cords go with it, and no thing in them (' + JSON.stringify([n0, n1, n2, b1 - b0]) + ' ' + show(now, [K.I_TIN, K.I_SILK, K.I_BRONZE]) + ' ' + wrongIn(m, 0).bad + ')'); end(g); }
  { const g = await S.fresh(mutate(CART, 'else if (!cd_s || !cd_fr) { return; }', 'else if (!cd_s) { return; }')), { s, bx, bz } = g; await place(s, PULL, bx - 9, F1, bz); await use(s, bx - 9, F1, bz); await run(s, 12, 0); await place(s, K.B_KEG, bx - 8, F1, bz); await run(s, 30, 0); const n = (await cmd(s, 808))[0]; control(n === 1, 'a keg that is lit by being set down beside a pulled cord (' + n + ')'); end(g); }
  // a bell rings once for a pull; a sluice plug is drawn
  { const g = await S.fresh(CART), { s, bx, bz } = g; await place(s, PULL, bx - 3, F1, bz + 2); await cords(s, bx - 2, F1, bz + 2, 4, 0); await place(s, K.B_BELL, bx + 2, F1, bz + 2); await cmd(s, 16, bx - 2, F1, bz + 3, K.B_SLUICE); await run(s, 40, 0); const t0 = (await cmd(s, 808))[3]; await use(s, bx - 3, F1, bz + 2); await run(s, 12, 0); const t1 = (await cmd(s, 808))[3], v = await get(s, bx - 2, F1, bz + 3); await use(s, bx - 3, F1, bz + 2); await run(s, 30, 0); const t2 = (await cmd(s, 808))[3];
    check(t1 > t0 && t2 === t1 && v === 0, 'a bell rings when it is pulled, not when it is let go, and a sluice plug is drawn (' + [t0, t1, t2, v] + ')'); end(g); }
}

// ================================================================ dusk
async function duskSection() {
  section('dusk');
  const day = async (src) => { const g = await S.fresh(src), { s, bx, bz } = g, o = []; await place(s, EYE, bx - 3, F1, bz + 2); await cords(s, bx - 2, F1, bz + 2, 6, 0); for (let k = 0; k < 3; k++) await place(s, K.B_LAMP, bx - 2 + 2 * k, F1, bz + 3); await cmd(s, 16, bx, 30, bz, K.B_SLATE); const n = async () => { await cmd(s, 617); await run(s, 60, 0); return [...(await netsOf(s, bx - 12, bz - 12, 24)).values()].filter((v) => v === K.B_LAMP).length; };
    await cmd(s, 3, 12000); o.push(await n()); await cmd(s, 3, 26900); o.push(await n()); await cmd(s, 3, 33000); o.push(await n()); await cmd(s, 3, 42600); o.push(await n()); await cmd(s, 3, 12000); o.push(await n());
    // one is away when the night falls
    await S.go(s, bx + 400, 40, bz); await cmd(s, 3, 33000); await run(s, 30, 0); await S.go(s, bx, F1, bz); o.push(await n()); end(g); return o.join(''); };
  const a = await day(CART); check(a === '033003', 'the lamps on a dusk eye: by day, at nightfall, by night, in the morning, by day, and when one comes back by night (' + a + ')');
  const b = await day(mutate(CART, 'else if (dusk && v == B_EYE) {', 'else if (false) {')); control(b !== '033003', 'a dusk eye that nobody asks at nightfall (' + b + ')');
}

// ================================================================ the lift
// a lift in the floor at (x, z), a cord n high beside it (+x), a pull at its foot one farther
async function shaft(s, x, z, n) { await cmd(s, 16, x, FLOOR - 1, z, K.B_SLATE); await cmd(s, 16, x, FLOOR, z, 0); await cords(s, x + 1, FLOOR, z, n, 1); await place(s, PULL, x + 2, FLOOR, z); await place(s, LIFT, x, FLOOR, z); await run(s, 20, 0); }
const ride = (s, x, z) => use(s, x + 2, FLOOR, z);
const PART = process.env.CORDS_PART || '', part = (n) => !PART || PART.split(',').includes(n);          // (a part of the section alone, for whoever looks for a fault)
async function liftSection() {
  section('lift');
  // you, up eight and down again: softly, without harm, and the lift is there once in every tick
  if (part('you')) { const g = await S.fresh(CART), { s, bx, bz } = g, x = bx + 3, z = bz + 3; await shaft(s, x, z, 9); await cmd(s, 120, x, F1, z, 0, 0); await run(s, 20, 0); const w0 = (await body(s)).warm, eye = [], n = []; let viol = 0; const go = async (t) => { await ride(s, x, z); for (let i = 0; i < t; i++) { const e = await cmd(s, 818, x, FLOOR, z, 12); eye.push(e[0]); n.push(e[1]); viol = Math.max(viol, (await tk(s, 0)).viol || 0); } };
    await go(45); const up = await body(s), at = await liftAt(s, x, z); await go(45); const dn = await body(s), at2 = await liftAt(s, x, z); const jump = eye.map((v, i) => Math.abs(v - (i ? eye[i - 1] : v))).reduce((a, b) => Math.max(a, b), 0);
    check(up.y === (FLOOR + 9) * 256 && at[0] === FLOOR + 8 && dn.y === F1 * 256 && at2[0] === FLOOR && n.every((v) => v === 1) && up.warm >= w0 - 1 && dn.warm >= w0 - 1 && viol === 0, 'it takes you up eight blocks and down again, unharmed; in every tick there is one lift (' + JSON.stringify([up.y / 256, at, dn.y / 256, at2, viol]) + ')'); check(jump <= 80, 'the eye goes evenly: ' + jump + ' of 256 in two ticks at most'); end(g); }
  // what is on it: a heap, a bundle, a good of the belts, a load, a creature; six ways up and down, the last ones with a save in the middle
  for (const what of ['heap', 'bundle', 'good', 'load', 'creature'].filter(part)) {
    const trip = async (src) => {
      const g = await S.fresh(src), { s, bx, bz } = g, x = bx + 3, z = bz + 3, o = []; await shaft(s, x, z, 7); await cmd(s, 120, bx - 6, F1, bz - 6, 0, 0); if (what === 'heap') await cmd(s, 813, 2, K.I_TIN, x * 256 + 128, F1 * 256, z * 256 + 128); if (what === 'bundle') { for (let i = 0; i < 14; i++) await cmd(s, 609, K.I_TIN, 50, x, F1, z); await S.settle(s); await cmd(s, 617); } if (what === 'good') await cmd(s, 718, x, F1, z, K.I_TIN, 11); if (what === 'load') await cmd(s, 811, x, F1, z); if (what === 'creature') { for (let y = F1; y < F1 + 11; y++) for (const [a, b] of [[-1, 0], [0, 1], [0, -1], [1, 0]]) if (await get(s, x + a, y, z + b) === 0) await cmd(s, 16, x + a, y, z + b, K.B_SLATE); await cmd(s, 22, K.K_TUFT, x, F1, z); } await run(s, 10, 0);
      const where = async () => { if (what === 'heap') { const e = await cmd(s, 814); return e.length === 4 ? e[2] / 256 : -1; } if (what === 'bundle') { const l = (await S.listsOf(s)).filter((q) => q.kind === 33 && q.st.length), t = l.length ? l : (await S.landOf(s, 33)); return t.length && new Set(t.map((q) => q.y)).size === 1 && t[0].x === x && t[0].z === z ? t[0].y : -1; } if (what === 'good') { const l = await goods(s); return l.length === 1 && l[0].x === x ? l[0].y : -1; } if (what === 'load') { for (let y = F1; y < F1 + 9; y++) if ((await cmd(s, 812, x, y, z))[0]) return y; return -1; } const e = await cmd(s, 805); return e.length ? Math.round(e[2] / 256) : -1; };
      const want = await countHere(s); for (let i = 0; i < 6; i++) { await ride(s, x, z); if (i > 3) { await run(s, 20, 0); await cmd(s, 17); } await run(s, 66, 0); await cmd(s, 617 + (what === 'creature' ? 1000 : 0)); if (what === 'bundle' && i < 4) { const y = (await liftAt(s, x, z))[0]; o.push([y + 1 - F1, await where() - F1].join('/')); } else o.push([(await liftAt(s, x, z))[0] + 1 - F1, await where() - F1].join('/')); }
      if (what === 'bundle') await run(s, 2600, 0); await S.settle(s); const now = await countHere(s); const t = what === 'load' ? 1 : now[K.I_TIN] || 0; end(g); return { o, ok: same(now, want, [K.I_TIN]), t };
    };
    const r = await trip(CART), pair = r.o.filter((v) => { const [a, b] = v.split('/'); return a === b; }).length; check(r.ok && pair === r.o.length && r.o.length === 6 && r.o.some((v) => v === '6/6'), 'a ' + what + ' goes with it, and is there once (' + JSON.stringify(r) + ')');
    if (what === 'bundle') { const c = await trip(mutate(CART, '    if (e < 0) { if (st_at(K_BUNDLE, x, to, z) != 0) { return false; } st_move(', '    if (true) { st_move(')); control(!c.ok || c.o.join() !== r.o.join(), 'a bundle that does not ask for the entry it left in a cell (' + JSON.stringify(c) + ')'); }
  }
  // no room over your head; somebody under it; half on its edge; a crate on it; the cord cut on the way
  if (part('narrow')) {
  const narrow = async (src) => { const g = await S.fresh(src), { s, bx, bz } = g, x = bx + 3, z = bz + 3, r = {}; await shaft(s, x, z, 9); await cmd(s, 16, x, F1 + 5, z, K.B_SLATE); await cmd(s, 120, x, F1, z, 0, 0); await run(s, 5, 0); await ride(s, x, z); let viol = 0; const go = async (n) => { for (let i = 0; i < n; i++) viol = Math.max(viol, (await tk(s, 0)).viol || 0); }; await go(160); r.under = [(await liftAt(s, x, z))[0] - FLOOR, ((await body(s)).y - F1 * 256) / 256]; await cmd(s, 16, x, F1 + 5, z, 0); await go(140); r.top = (await liftAt(s, x, z))[0] - FLOOR;
    await cmd(s, 120, x, F1 - 1, z, 0, 0); await ride(s, x, z); await go(200); r.over = (await liftAt(s, x, z))[0] - FLOOR; r.alive = (await body(s)).y === FLOOR * 256 || (await body(s)).y; await cmd(s, 120, bx - 5, F1, bz - 5, 0, 0); await go(140); r.down = (await liftAt(s, x, z))[0] - FLOOR; r.viol = viol; end(g); return r; };
  const a = await narrow(CART); check(a.under.join() === '3,3' && a.top === 8 && a.over >= 2 && a.over <= 3 && a.down === 0 && a.viol === 0, 'it stands before a ceiling your head would touch, and over whoever stands under it, and goes on when the way is free (' + JSON.stringify(a) + ')');
  const a2 = await narrow(mutate(CART, 'if (!free_cell(a, e, c)) { return false; } } } }', 'if (!free_cell(a, e, c) && go && dx != 0) { return false; } } } }')); control(a2.viol > 0 || a2.under.join() !== '3,3', 'a lift that does not ask whether your head has room (' + JSON.stringify(a2) + ')');
  const a3 = await narrow(mutate(CART, 'let n = cd_bodies(k, (y + d) * 256, (y + d + 1) * 256);', 'let n = d < 0 ? 0 : cd_bodies(k, (y + d) * 256, (y + d + 1) * 256);')); control(a3.viol > 0 || a3.over < 2, 'a lift that comes down on whoever is under it (' + JSON.stringify(a3) + ')'); }
  if (part('edge')) { const g = await S.fresh(CART), { s, bx, bz } = g, x = bx + 3, z = bz + 3, r = {}; await shaft(s, x, z, 6); const edge = async (d) => { await cmd(s, 120, x, F1, z, 0, 0); await cmd(s, 815, F1 * 256, x * 256 + 128, z * 256 + 128 + d); await run(s, 3, 0); await ride(s, x, z); await run(s, 70, 0); const b = await body(s), q = [(await liftAt(s, x, z))[0] - FLOOR, (b.y - F1 * 256) / 256, b.z - z * 256 - 128]; await ride(s, x, z); await cmd(s, 120, bx - 5, F1, bz - 5, 0, 0); await run(s, 80, 0); return q; }; r.in = await edge(110); r.out = await edge(170); const down = (await liftAt(s, x, z))[0];
    check(r.in[0] === 5 && r.in[1] === 5 && Math.abs(r.in[2]) <= 51 && r.out[0] === 5 && r.out[1] === 0 && r.out[2] >= 200 && down === FLOOR, 'who stands on its edge is taken to its middle, or put off it where he is rather beside it (' + JSON.stringify(r) + ')');
    await S.give(s, 23, K.B_CRATE, 1); await S.put(s, K.B_CRATE, x, z); await ride(s, x, z); await run(s, 60, 0); const c = [(await liftAt(s, x, z))[0] - FLOOR, await get(s, x, F1, z)]; await ride(s, x, z); await cmd(s, 604, x, F1, z); await run(s, 80, 0); check(c[0] === 0 && c[1] === K.B_CRATE, 'a block on it holds it (' + c + ')');
    await ride(s, x, z); await run(s, 26, 0); const mid = (await liftAt(s, x, z))[0] - FLOOR; await cmd(s, 604, x + 1, FLOOR + 1, z); await run(s, 90, 0); const q = await liftAt(s, x, z), m = await netsOf(s, bx - 12, bz - 12, 24); check(mid > 0 && mid < 5 && q.length === 1 && q[0] - FLOOR === 2 && wrongIn(m, 0).bad.length === 0, 'the cord cut on its way: it goes down as far as the cord beside it goes, and stands (' + JSON.stringify([mid, q.map((v) => v - FLOOR), wrongIn(m, 0).bad]) + ')');
    await cmd(s, 604, x, q[0], z); await run(s, 20, 0); check((await liftAt(s, x, z)).length === 0 && (await info(s)).lifts === 0, 'dug it is gone'); end(g); }
  // a line of belts up a cliff: it ends at the lift, and another one leads away from its upper end
  if (part('goods')) { const g = await S.fresh(CART), { s, bx, bz } = g, x = bx, z = bz + 3, up = FLOOR + 6; await cmd(s, 16, x, FLOOR - 1, z, K.B_SLATE); await cmd(s, 16, x, FLOOR, z, 0); await cords(s, x, FLOOR, z + 1, 7, 1); await place(s, PULL, x, FLOOR, z + 2); await place(s, LIFT, x, FLOOR, z); await crate(s, x - 6, z, [K.I_TIN, 45]); await spout(s, x - 5, z); await belt(s, x - 4, z, 1, 4); await belt(s, x + 1, z, 1, 3, up); await cmd(s, 16, x + 4, up, z, K.B_BOARDS); await S.give(s, 23, K.B_CRATE, 1); await cmd(s, 800, K.B_CRATE, x + 4, up + 1, z); await cmd(s, 120, bx, F1, bz - 8, 0, 0); await run(s, 200, 0);
    const top = async () => { const w = (await workOf(s)).find((r) => r.kind === 30 && r.y === up + 1), t = (await S.landOf(s, 30)).find((r) => r.y === up + 1); return w ? many(w.st) : t && t.w[0] ? -1 : 0; }, o = [await top()]; for (let i = 0; i < 4; i++) { await use(s, x, FLOOR, z + 2); await run(s, 260, 0); o.push(await top()); await use(s, x, FLOOR, z + 2); await run(s, 200, 0); await cmd(s, 617); } const c = (await countHere(s))[K.I_TIN]; end(g); check(o.slice(0, 4).join() === '0,15,30,45' && c === 45, 'goods come up a cliff on a lift, a stack a ride (' + o + ', ' + c + ')'); }
  // two lifts side by side, each with its cord, and a creature wider than one: they go together
  if (part('two')) { const g = await S.fresh(CART), { s, bx, bz } = g, x = bx + 3, z = bz + 3; for (const k of [0, 1]) { await cmd(s, 16, x + k, FLOOR - 1, z, K.B_SLATE); await cmd(s, 16, x + k, FLOOR, z, 0); } await cords(s, x - 1, FLOOR, z + 1, 4, 0); await cords(s, x - 1, FLOOR, z, 7, 1); await cords(s, x + 2, FLOOR, z, 7, 1); await place(s, PULL, x - 2, FLOOR, z + 1); for (const k of [0, 1]) await place(s, LIFT, x + k, FLOOR, z); await run(s, 20, 0); await cmd(s, 120, x, F1, z, 0, 0); await cmd(s, 815, F1 * 256, x * 256 + 256, z * 256 + 128); await run(s, 2, 0); await cmd(s, 22, K.K_MOSS, x, F1, z - 4); let viol = 0; const o = [], go = async () => { await use(s, x - 2, FLOOR, z + 1); for (let i = 0; i < 90; i++) viol = Math.max(viol, (await tk(s, 0)).viol || 0); o.push([(await liftAt(s, x, z))[0] - FLOOR, (await liftAt(s, x + 1, z))[0] - FLOOR, (await body(s)).y / 256 - F1]); }; for (let i = 0; i < 4; i++) await go(); end(g);
    check(o.map((v) => v.join()).join(' ') === '6,6,6 0,0,0 6,6,6 0,0,0' && viol === 0, 'two lifts side by side go together with whoever stands on both (' + JSON.stringify(o) + ', ' + viol + ')'); }
  // what lies on it has no room either: it waits under a ceiling, and goes on when that is gone
  for (const what of ['good', 'bundle', 'load'].filter(() => part('ceiling'))) {
    const roof = async (src) => { const g = await S.fresh(src), { s, bx, bz } = g, x = bx + 3, z = bz + 3, o = []; await shaft(s, x, z, 7); await cmd(s, 120, bx - 6, F1, bz - 6, 0, 0); await cmd(s, 16, x, F1 + 4, z, K.B_SLATE); if (what === 'good') await cmd(s, 718, x, F1, z, K.I_TIN, 11); if (what === 'load') await cmd(s, 811, x, F1, z); if (what === 'bundle') { await cmd(s, 609, K.I_TIN, 50, x, F1, z); await S.settle(s); await cmd(s, 617); }
      const look = async () => { let y = -1; if (what === 'good') { const l = await goods(s); y = l.length === 1 && l[0].x === x && l[0].z === z ? l[0].y : -1; } if (what === 'bundle') { const l = (await S.listsOf(s)).filter((q) => q.kind === 33 && q.st.length); y = l.length === 1 ? l[0].y : -1; } if (what === 'load') for (let k = F1; k < F1 + 9; k++) if ((await cmd(s, 812, x, k, z))[0]) y = k; o.push([(await liftAt(s, x, z))[0] - FLOOR, y - F1].join('/')); };
      await ride(s, x, z); await run(s, 200, 0); await look(); await cmd(s, 16, x, F1 + 4, z, 0); await run(s, 120, 0); await look(); await ride(s, x, z); await run(s, 90, 0); await look(); end(g); return o.join(' '); };
    const a = await roof(CART); check(a === '3/3 6/6 0/0', 'a ' + what + ' on it comes up to a ceiling and no farther, and on when that is gone (' + a + ')'); if (what === 'load' && QUICK) continue; const b = await roof(mutate(CART, '(d > 0 && cd_lies(x, y + 1, z) && !cd_free(x, y + 2, z))', 'false')); control(b !== '3/3 6/6 0/0', 'a lift that takes a ' + what + ' through the ceiling (' + b + ')'); }
  // a spring in its shaft: it waits before it, from below and from above, with something on it and without; running water gives way and comes again
  if (part('water')) {
    const spring = async (src) => { const g = await S.fresh(src), { s, bx, bz } = g, x = bx + 3, z = bz + 3, o = [], W = K.B_WATER; await shaft(s, x, z, 8); for (let y = F1; y < F1 + 9; y++) for (const [a, c] of [[-1, 0], [0, 1], [0, -1]]) await cmd(s, 16, x + a, y, z + c, K.B_SLATE); await cmd(s, 120, bx - 6, F1, bz - 6, 0, 0);
      const look = async () => { const c = await row(s, x, FLOOR, z, 9, 1); o.push(c.map((v) => (v === LIFT ? 'L' : v === W ? 'S' : v === 125 ? 'w' : v === 0 ? '.' : '?')).join('')); }, go = async (n) => { await ride(s, x, z); await run(s, n || 160, 0); await look(); }, on = async () => (await goods(s)).map((q) => [q.x - x, q.y - FLOOR, q.z - z].join()).join(' ');
      await cmd(s, 16, x, F1 + 4, z, W); await run(s, 120, 0); await look(); await go(); await go(); await cmd(s, 718, x, F1, z, K.I_COPPER, 11); await cmd(s, 617); await go(); o.push(await on()); await go(); const c = (await countHere(s))[K.I_COPPER];          // (up and down: alone, and with a good on it. A bundle does not stay where water runs)
      await cmd(s, 16, x, F1 + 4, z, 0); await run(s, 200, 0); await go(); await cmd(s, 16, x, FLOOR + 3, z, W); await run(s, 60, 0); await go(); await cmd(s, 16, x, FLOOR + 3, z, 0); await run(s, 300, 0); await look(); end(g); return o.join(' ') + ' ' + c; };          // (and a spring under it on the way down)
    const a = await spring(CART), A = 'LwwwwS... ....LS... LwwwwS... ...LwS... 0,4,0 LwwwwS... .......L. wwwSL.... L........ 11'; check(a === A, 'a lift waits before a spring, and one step sooner with a good on it; the spring stays, its water gives way and runs again (' + a + ')');
    const b = await spring(mutate(CART, 'return v == B_AIR || v == B_RUN; }', 'return v == B_AIR || is_water(v); }')); control(!/S/.test(b.split(' ')[2]), 'a lift that goes up through a spring (' + b + ')');
  }
  // an empty boat under it (a boat that nobody sits in is a thing without a body)
  if (part('water')) {
    const moored = async (src) => { const g = await S.fresh(src), { s, bx, bz } = g, x = bx + 3, z = bz + 3, o = []; await shaft(s, x, z, 7); await cmd(s, 120, bx - 6, F1, bz - 6, 0, 0); await ride(s, x, z); await run(s, 100, 0); await cmd(s, 824, x, FLOOR + 2, z + 1, 1); await ride(s, x, z); await run(s, 160, 0); o.push((await liftAt(s, x, z))[0] - FLOOR); await cmd(s, 824, x, FLOOR + 2, z + 1, 0); await run(s, 120, 0); o.push((await liftAt(s, x, z))[0] - FLOOR); end(g); return o.join(' '); };
    const a = await moored(CART); check(a === '3 0', 'it stands over an empty boat, and comes down when that is gone (' + a + ')'); const b = await moored(mutate(CART, ' || cd_boat(x, y + d, z)) {', ') {')); control(b !== '3 0', 'a lift that comes down into a boat (' + b + ')');
  }
  // one that waits keeps nobody else's goods; and what rides past a belt half way up stays on it
  if (part('others')) {
    const wait = async (src) => { const g = await S.fresh(src), { s, bx, bz } = g, x = bx - 2, z = bz + 3, a = bx + 6, o = []; await shaft(s, x, z, 7); await shaft(s, a, z, 5); await belt(s, x - 1, z, 3, 3); await cmd(s, 120, bx, F1, bz - 8, 0, 0); await cmd(s, 16, a, F1, z, K.B_SLATE); await ride(s, a, z); await run(s, 120, 0); o.push((await info(s)).lifts); await cmd(s, 718, x, F1, z, K.I_TIN, 11); await run(s, 160, 0); const l = await goods(s); o.push(l.length === 1 && l[0].x < x ? 'off' : 'on'); end(g); return o.join(' '); };
    const a = await wait(CART); check(a === '1 off', 'a lift that waits under a block keeps no goods on another one (' + a + ')'); const b = await wait(mutate(CART, '(u == B_LIFT || u == B_PLATE ||', '(u == B_LIFT && cd_ln == 0 || u == B_PLATE ||')); control(b !== '1 off', 'goods that wait until no lift at all is on its way (' + b + ')');
    const past = async (src) => { const g = await S.fresh(src), { s, bx, bz } = g, x = bx, z = bz + 3; await shaft(s, x, z, 7); for (let k = 1; k < 6; k++) await belt(s, x - 1, z, 3, 2, FLOOR + k); await cmd(s, 120, bx, F1, bz - 8, 0, 0); await cmd(s, 718, x, F1, z, K.I_TIN, 11); await ride(s, x, z); await run(s, 58, 0); const l = await goods(s); end(g); return l.map((v) => [v.x - x, v.y - F1].join()).join(' '); };
    const c = await past(CART); check(c === '0,6', 'what rides past belts half way up stays on the lift (' + c + ')'); const d = await past(mutate(CART, 'gd_off(g); gd_t[g] = g_play_t;', 'gd_off(g); gd_t[g] = g_play_t - BE_GO;')); control(d !== '0,6', 'goods that leave a lift on its way (' + d + ')');
  }
  // twenty lifts pulled at once (sixteen are on their way at a time), and two that are pulled while eighteen wait under a block
  if (part('many')) {
    const many20 = async (src) => { const g = await S.fresh(src), { s, bx, bz } = g, L = [], o = []; for (let i = 0; i < 20; i++) { const x = bx - 11 + (i % 5) * 4, z = bz - 6 + 4 * Math.floor(i / 5); await shaft(s, x, z, 7); L.push([x, z]); } await cmd(s, 120, bx + 11, F1, bz + 11, 0, 0); const at = async () => { const c = {}; for (const [x, z] of L) { const y = (await liftAt(s, x, z))[0] - FLOOR; c[y] = (c[y] || 0) + 1; } o.push(Object.entries(c).map((e) => e.join(':')).join('+')); };
      for (const [x, z] of L) await ride(s, x, z); let most = 0; for (let i = 0; i < 60; i++) { await run(s, 5, 0); most = Math.max(most, (await info(s)).lifts); } await at(); for (const [x, z] of L) await ride(s, x, z); await run(s, 300, 0); await at(); for (const [x, z] of L.slice(0, 18)) await cmd(s, 16, x, F1, z, K.B_SLATE); for (const [x, z] of L.slice(0, 18)) await ride(s, x, z); await run(s, 300, 0); for (const [x, z] of L.slice(18)) await ride(s, x, z); await run(s, 200, 0); await at(); end(g); return most + ' ' + o.join(' '); };
    const a = await many20(CART); check(a === '16 6:20 0:20 0:18+6:2', 'twenty lifts pulled at once all arrive, up and down, and one that is pulled while eighteen wait under a block goes (' + a + ')');
    const b = await many20(mutate(CART, 'if (j < 0) { cd_again(k); return; }', 'if (j < 0) { return; }')); control(b !== a, 'the seventeenth lift is forgotten (' + b + ')'); const c = await many20(mutate(CART, ' || (j < 0 && cd_lw[i] > 4)) { j = i; }', ') { j = i; }')); control(c !== a, 'lifts that wait keep their places (' + c + ')');
  }
  // a lift whose own plate it could pull: a heap and you on the edge between the plate and the lift. It comes to rest
  if (part('own')) {
  const own = async (src, who) => { const g = await S.fresh(src), { s, bx, bz } = g, x = bx + 3, z = bz + 3; await shaft(s, x, z, 5); await place(s, PLATE, x, FLOOR, z + 1); await place(s, CORD, x + 1, FLOOR, z + 1); await run(s, 20, 0); await cmd(s, 120, bx - 5, F1, bz - 5, 0, 0); const d = 128 + 20; if (who === 'heap') await cmd(s, 813, 2, K.I_TIN, x * 256 + 128, F1 * 256, z * 256 + 128 + d); else { await cmd(s, 120, x, F1, z, 0, 0); await cmd(s, 815, F1 * 256, x * 256 + 128, z * 256 + 128 + d); } let steps = 0, last = FLOOR, late = 0; for (let i = 0; i < 1500; i++) { const y = (await cmd(s, 818, x, FLOOR, z, 9))[2]; if (y !== last) { steps++; if (i > 700) late++; } last = y; if (i % 400 === 0) await cmd(s, 617); } end(g); return { steps, late }; };
  for (const who of ['heap', 'you']) { const q = await own(CART, who); check(q.late === 0 && q.steps > 0, (who === 'you' ? 'you' : 'a heap') + ' half on a plate and half on the lift it pulls: it comes to rest (' + JSON.stringify(q) + ')'); }
  const q = await own(mutate(CART, 'if (cd_lw[i] > 0 && cd_lt[i] - g_play_t <= 8) {', 'if (false) {'), 'heap'); control(q.late > 0, 'a lift that takes whoever is on its edge as he stands goes up and down for ever (' + JSON.stringify(q) + ')'); }
}

// ================================================================ a battery that dies while one rides
async function ridingSection() {          // (in the first tick or two after a start the lift may still stand where one's feet are: the land there is asked for when the eye has come)
  section('riding');
  const trip = async (src) => {
    const g = await S.fresh(src), { host, bx, bz } = g; let { s } = g; const x = bx + 3, z = bz + 3, H = 10, out = []; for (let y = 1; y <= H + 3; y++) for (const [a, b] of [[-1, 0], [0, 1], [0, -1]]) if (y > 2 || a !== -1) await cmd(s, 16, x + a, FLOOR + y, z + b, K.B_SLATE); await shaft(s, x, z, H); await cmd(s, 120, x, F1, z, 0, 0); await run(s, 10, 0); await S.settle(s); await cmd(s, 617);
    const pics = S.film(host), on = []; for (let q = 0; q < (EVERY ? 2 : 4); q++) { await ride(s, x, z); for (let i = 0; i < 10; i++) { await run(s, 6 + q, 0); await cmd(s, 17); } await run(s, 90, 0); on.push((await body(s)).y / 256 - 1 - (await liftAt(s, x, z, FLOOR - 1, H + 4))[0]); } if (on.some((v) => v !== 0)) return { n: 0, mid: 0, worst: 'nobody rode ' + on }; host.be.landed = host.bs.landed = null; await S.kill(s, host); let worst = null, n = 0, mid = 0;
    for (const p of pics.filter((_, i) => i % (EVERY || (QUICK ? 3 : 1)) === 0)) { n++; const h = S.hostFrom(p), t = await S.boot(h, src); await S.toPlay(t); let viol = 0; const b0 = await body(t), l0 = await liftAt(t, x, z, FLOOR - 1, H + 4); for (let i = 0; i < 40; i++) viol = Math.max(viol, (await tk(t, 0)).viol || 0); const b = await body(t), l = await liftAt(t, x, z, FLOOR - 1, H + 4), on = l.length === 1 && Math.round(b.y / 256) === l[0] + 1; if (l.length && l[0] > FLOOR && l[0] < FLOOR + H - 1) mid++; await run(t, 260, 0); const e = await body(t), l2 = await liftAt(t, x, z, FLOOR - 1, H + 4); if (l.length !== 1 || l2.length !== 1 || viol > 2 || e.warm < 590 || Math.round(e.y / 256) !== l2[0] + 1) worst = { n, b0, l0, l, l2, viol, y: b.y / 256, y2: e.y / 256, warm: e.warm, on }; h.drv.unbind(); }
    return { n, mid, worst };
  };
  const r = await trip(CART); check(!r.worst && r.mid > (EVERY ? 0 : 2), 'the battery dies at ' + r.n + ' moments of a ride up and down (' + r.mid + ' with the lift on its way): each time one stands on the lift, unharmed, and there is one lift (' + JSON.stringify(r.worst) + ')');
  if (EVERY) return; const c = await trip(mutate(CART, '{ cd_fix = false; cd_lands(); }', '{ }')); control(c.worst, 'a ride that is not put right after a load (' + JSON.stringify(c.worst) + ')');
}

// ================================================================ into the ground, the floor, the wall
async function intoSection() {
  section('into');
  const g = await S.fresh(CART), { s, bx, bz } = g, put = async (id, x, y, z, face, force) => { const e = await cmd(s, 806, x, y, z, face, force ? 1 : 0); return e[0] === 1; }, have = async (id) => (await cmd(s, 14, 0, 0, 0, id))[1], r = {}; await S.give(s, 0, CORD, 9); await cmd(s, 6, 0); await cmd(s, 16, bx + 2, FLOOR, bz + 2, K.B_TURF); await cmd(s, 16, bx + 4, F1, bz + 2, K.B_BRICKS);
  r.turf = [await put(CORD, bx + 2, FLOOR, bz + 2, 3), await get(s, bx + 2, FLOOR, bz + 2), await have(K.B_LOAM) + await have(K.B_TURF)]; r.floor = [await put(CORD, bx + 3, FLOOR, bz + 2, 3), await get(s, bx + 3, FLOOR, bz + 2), await have(K.B_BOARDS)]; r.wall = [await put(CORD, bx + 4, F1, bz + 2, 4), await get(s, bx + 4, F1, bz + 2), await have(K.B_BRICKS)];
  r.front = [await put(CORD, bx + 6, FLOOR, bz + 2, 3, true), await get(s, bx + 6, FLOOR, bz + 2), await get(s, bx + 6, F1, bz + 2)]; r.stone = [await cmd(s, 16, bx + 7, FLOOR, bz + 2, K.B_CAIRN), await put(CORD, bx + 7, FLOOR, bz + 2, 3), await get(s, bx + 7, FLOOR, bz + 2), await get(s, bx + 7, F1, bz + 2)].slice(1); r.left = await have(CORD);
  check(r.turf.join() === 'true,53,0' && r.floor.join() === 'true,53,1' && r.wall.join() === 'true,53,1' && r.front.join() === 'true,' + K.B_BOARDS + ',53' && r.stone.join() === 'true,' + K.B_CAIRN + ',53' && r.left === 4, 'a cord goes into ground, boards and bricks (what was built comes back), before cairnstone and with the careful button in front (' + JSON.stringify(r) + ')');
  // with the button held it is drawn along what one looks at, and nothing is piled up
  await S.give(s, 0, CORD, 50); await cmd(s, 702, bx - 12, FLOOR, bz - 12, 24, K.B_TURF); for (let x = -12; x < 12; x++) await cmd(s, 802, bx + x, F1, bz - 12, 24, 2); await cmd(s, 46, 0); await cmd(s, 120, bx - 4, F1, bz - 9, 0, -5000); await run(s, 3, 0); await stick(s, 230, 1 << 12, 0, -70); await stick(s, 2, 0, 0, 0); const on = [], over = []; for (let z = -11; z < 11; z++) { if (netty(await get(s, bx - 4, FLOOR, bz + z))) on.push(z); if (netty(await get(s, bx - 4, F1, bz + z))) over.push(z); } const run1 = on.length && on.at(-1) - on[0] + 1 === on.length;
  check(on.length >= 8 && run1 && over.length === 0, 'held and walking it is one line in the ground (' + on + ' | ' + over + ')'); end(g);
}

// ================================================================ over the border of two region files, far away, and a battery that dies at every moment
async function borderSection() {
  section('border');
  const ids = [K.I_TIN, K.I_SILK, K.I_BRONZE, K.I_RESIN];
  const over = async (src, faults, every) => {
    const g = await S.fresh(src), { s, host, bz } = g, x = 512, z = bz + 3; await S.floor(s, x - 14, bz - 12, 28, 24); await S.go(s, x, F1, bz - 6); await S.floor(s, x - 14, bz - 12, 28, 24); await S.go(s, x, F1, bz - 6);
    await cords(s, x - 9, FLOOR, z, 18, 0); await place(s, PULL, x - 10, FLOOR, z); await place(s, PULL, x + 9, FLOOR, z); for (const k of [-8, -3, 2, 7]) await place(s, K.B_LAMP, x + k, FLOOR, z - 1); await place(s, K.B_DOOR, x + 5, F1, z);
    await cmd(s, 16, x + 3, FLOOR - 1, z + 1, K.B_SLATE); await cords(s, x + 3, F1, z, 6, 1); await place(s, LIFT, x + 3, FLOOR, z + 1); for (let i = 0; i < 14; i++) await cmd(s, 609, K.I_TIN, 50, x + 3, F1, z + 1); await cmd(s, 609, K.I_SILK, 7, x + 3, F1, z + 1);
    await crate(s, x - 10, z + 2, [K.I_BRONZE, 50], [K.I_RESIN, 50]); await spout(s, x - 9, z + 2); await belt(s, x - 8, z + 2, 1, 2); await belt(s, x - 6, z + 2, 2, 1); await belt(s, x - 6, z + 1, 1, 4); await belt(s, x - 2, z + 1, 0, 1); await belt(s, x - 2, z + 2, 1, 6); await crate(s, x + 4, z + 2); await S.settle(s); await cmd(s, 617); const want = await countHere(s), pics = S.film(host); faults(host);
    const step = async (n) => { await cmd(s, 17); await run(s, n, 0); }; await use(s, x - 10, FLOOR, z); await step(7); await step(30); await step(40); await use(s, x + 9, FLOOR, z); await step(3); await step(50); await cmd(s, 604, x, FLOOR, z); await step(60); await use(s, x - 10, FLOOR, z); await step(25); await place(s, CORD, x, FLOOR, z); await step(2); await step(60); await use(s, x - 10, FLOOR, z); await step(100);
    await S.go(s, x + 300, 40, bz); await step(60); await step(60); await S.go(s, x, F1, bz - 6); await use(s, x + 9, FLOOR, z); await step(50); await step(200);
    host.be.fails = null; host.bs.refuse = null; const look = async (t) => { await run(t, 400, 0); await cmd(t, 617); const m = await netsOf(t, x - 14, bz - 12, 28), w = wrongIn(m, 0); return [w.bad.slice(0, 3).join(', '), [...m.values()].filter((v) => v === LIFT).length, w.nets]; }; const w0 = await look(s), live = await countHere(s); host.be.landed = host.bs.landed = null; await S.settle(s); const fin = await countHere(s); await S.kill(s, host); pics.push(S.copyOf(host));
    const bad = []; if (!same(live, want, ids) || !same(fin, want, ids) || w0[0] || w0[1] !== 1) bad.push('while it ran: ' + show(live, ids) + ' then ' + show(fin, ids) + ' ' + w0); let n = 0, apart = 0;
    for (const q of pics.filter((_, i) => i === pics.length - 1 || i % every === every - 1)) {
      n++; const h = S.hostFrom(q), t = await S.boot(h, src); await S.toPlay(t); await S.go(t, x, F1, bz - 6); const w = await look(t), a = await countHere(t); await S.settle(t); const b = await countHere(t); h.drv.unbind(); if (w[2] === 2) apart++; if (!same(a, want, ids) || !same(b, want, ids) || w[0] || w[1] !== 1) bad.push('moment ' + n + ': ' + show(a, ids) + ' then ' + show(b, ids) + ' ' + JSON.stringify(w)); if (bad.length > 2) break;
    }
    return { bad, n, apart, want: show(want, ids) };
  };
  const plans = [['every write works', () => {}], ['the second write of the land fails', S.nth(1)], ['the third and the fifth fail', S.nth(2, 4)], ['no land is written for a long while', S.stretch(0, 12)], ['the block is refused three times', S.refused(1, 4)], ['both fail for a while', (h) => { S.stretch(1, 6)(h); S.refused(1, 4)(h); }]]; let moments = 0;
  for (const [name, f] of process.env.CORDS_WRONG ? [] : process.env.CORDS_PLAN ? [plans[+process.env.CORDS_PLAN]] : QUICK ? [plans[0], plans[5]] : plans) { const q = await over(CART, f, EVERY || (QUICK ? 4 : 1)); moments += q.n; check(q.bad.length === 0, name + ': a net over the border of two files, the battery dies at ' + q.n + ' moments (' + q.apart + ' with the net in two): every time lamps, door and cords are as their pulls say, there is one lift, and everything is there, once (' + q.want + (q.bad.length ? ' | ' + q.bad.join(' | ') : '') + ')'); }
  console.log('   ' + moments + ' moments at which the battery died');
  if (EVERY || process.env.CORDS_PLAN) return;
  const wrong = [['a net that is only looked at when somebody pulls', 'if (j == cd_kn) { cd_ask(k, 0); }', 'if (j == cd_kn) { }', S.nth(1)], ['a bundle on a lift that leaves nothing behind in the block where it lay', 'if (((st_ld >> u) & 1) != 0) {\n        if (!st_cover', 'if (false) {\n        if (!st_cover', () => {}]];
  for (const [name, a, b, f] of process.env.CORDS_WRONG ? [wrong[+process.env.CORDS_WRONG]] : wrong) { const q = await over(mutate(CART, a, b), f, 1); control(q.bad.length > 0, name + ' (' + (q.bad[0] || 'nothing') + ')'); }
}

// ================================================================ a net of which a part is not made yet
async function asleepSection() {
  section('asleep');
  const far = async (src) => {
    const g = await S.fresh(src), { s, host, bx, bz } = g, x = bx + 48; await S.go(s, x + 20, 40, bz); await S.floor(s, x - 2, bz - 4, 24, 24); await S.floor(s, x + 22, bz - 4, 27, 24); await S.go(s, x + 20, F1, bz); await S.floor(s, x - 2, bz - 4, 24, 24); await S.floor(s, x + 22, bz - 4, 27, 24); await S.go(s, x + 20, F1, bz);
    await place(s, PULL, x, FLOOR, bz + 2); await cords(s, x + 1, FLOOR, bz + 2, 46, 0); await place(s, K.B_LAMP, x + 46, F1, bz + 2); await run(s, 40, 0); const o = [await get(s, x + 46, F1, bz + 2)]; await use(s, x, FLOOR, bz + 2); await run(s, 30, 0); o.push(await get(s, x + 46, F1, bz + 2));
    // pulled and let go here; then the lamp's end is dug up by another world's hand, one stands at the pull's far side and comes in from a fresh start
    await S.go(s, bx, 40, bz); await S.save(s); await run(s, 140, 0); await S.save(s); await S.kill(s, host); const t = await S.boot(host, src); await S.toPlay(t); const e = []; for (let i = 0; i < 200; i++) { const q = await info(t); e.push(q.held + q.q); if (i === 3) { await use(t, x, FLOOR, bz + 2); } } await run(t, 200, 0); await S.go(t, x + 20, F1, bz); await run(t, 60, 0); const m = await netsOf(t, x - 2, bz - 4, 26), m2 = await netsOf(t, x + 22, bz - 4, 27), w = wrongIn(new Map([...m, ...m2]), 0); o.push(await get(t, x + 46, F1, bz + 2)); end({ host }); return [o.map((v) => (v === K.B_LAMP ? 1 : 0)).join(''), w.bad.length, w.nets].join(' ');
  };
  // pulled cords whose pull is in another file, which is older: nobody tells them, the slow look round you does
  const lost = async (src) => { const g = await S.fresh(src), { s, bx, bz } = g; for (let k = 0; k < 3; k++) await cmd(s, 16, bx + 4 + k, F1, bz + 3, CORD + 1); await cmd(s, 16, bx + 7, F1, bz + 3, K.B_LAMP); const o = [[...(await netsOf(s, bx - 12, bz - 12, 24)).values()].join()]; for (let i = 0; i < 3; i++) { await cmd(s, 617); await run(s, 1400, 0); } o.push([...(await netsOf(s, bx - 12, bz - 12, 24)).values()].join()); end(g); return o.join(' '); };
  const l = await lost(CART), L0 = '54,54,54,' + K.B_LAMP + ' 53,53,53,' + K.B_LAMP_OUT; check(l === L0, 'pulled cords without a pull are found within a minute or so, and let go (' + l + ')'); const l2 = await lost(mutate(CART, 'if (v == B_CORD + 1) { cd_ask(gd_key(x, y, z), 0); }', 'if (v == B_CORD + 1) { }')); control(l2 !== L0, 'pulled cords that nobody looks for (' + l2 + ')');
  // a lift on its way down because its pull was dug; one goes away, and nobody is left that would tell it
  const half = async (src) => { const g = await S.fresh(src), { s, bx, bz } = g, x = bx + 3, z = bz + 3, o = [], at = async () => o.push((await liftAt(s, x, z, FLOOR - 1, 20))[0] - FLOOR); await shaft(s, x, z, 14); await cmd(s, 120, bx - 6, F1, bz - 6, 0, 0); await ride(s, x, z); await run(s, 170, 0); await at(); await cmd(s, 604, x + 2, FLOOR, z); await run(s, 10, 0); await S.go(s, bx + 300, 40, bz); await run(s, 60, 0); await S.go(s, bx - 6, F1, bz - 6); await run(s, 60, 0); await at(); for (let i = 0; i < 3; i++) { await cmd(s, 617); await run(s, 1400, 0); } await at(); end(g); return o; };
  const h = await half(CART); check(h[0] === 13 && h[2] === 0, 'a lift that was left half way when its net had lost its pull comes down within a minute or so (' + h + ')'); const h2 = await half(mutate(CART, ' else if (v == B_LIFT) { cd_again(gd_key(x, y, z)); }', '')); control(h2[2] > 2 && h2[2] < 12, 'a lift that nobody looks for (' + h2 + ')');
  const a = await far(CART); check(a === '010 0 1', 'a cord 47 long is pulled and let go while its far end is not made yet: when it is, the lamp there is told (' + a + ')');
}

// ================================================================ older programs
async function programsSection() {
  section('programs');
  const BEFORE = zlib.brotliDecompressSync(fs.readFileSync(path.join(__dirname, 'cairnlight_before_cords.ember.br'))).toString();          // the game of the day before this package
  const meet = async (host, src) => { const q = await S.boot(host, S.older(src), true); await S.untilMode(q, 1); await run(q, 5, 0); await S.press(q, S.BTN.A, 4); await run(q, 60, 0); let st = await tk(q, 0); const first = st.mode; await S.press(q, S.BTN.A, 4); await run(q, 10, 0); await S.press(q, S.BTN.A, 4); await run(q, 2200, 0); st = await tk(q, 0); host.drv.unbind(); return [first, st.mode]; };
  for (const [id, name] of [[CORD, 'a cord'], [PLATE, 'a plate'], [LIFT, 'a lift'], [EYE, 'a dusk eye']]) { const h = await S.fresh(CART); await place(h.s, id, h.bx, F1, h.bz + 4); const v = (await cmd(h.s, 704))[3]; check(v === 300 + K.LL_NEWEST, name + ' marks the world (' + v + ')'); end(h); }
  const g = await S.fresh(CART), { s, host, bx, bz } = g; await crate(s, bx - 6, bz + 4, [K.I_BRONZE, 50], [K.I_RESIN, 33]); await cords(s, bx, F1, bz + 4, 5, 0); await S.save(s); const want = await countHere(s); await S.kill(s, host); const snap = S.bytesOf(host), regs = host.be.m.size, m = await meet(host, BEFORE);
  check(m[0] === 9 && m[1] !== 2 && S.bytesOf(host)[3] === snap[3] && host.be.m.size === regs, 'the game of the day before shows it in its list, does not play it and never writes its block (modes ' + m.join(', ') + ')'); const t = await S.boot(host); await S.toPlay(t); await S.go(t, bx, F1, bz); const c = await countHere(t); check(same(c, want, [K.I_BRONZE, K.I_RESIN]), 'the new game finds everything'); end(g);
  const u = await S.fresh(mutate(CART, 'const WD_CORDS: i64 = 3;', 'const WD_CORDS: i64 = 2;')); await place(u.s, CORD, u.bx, F1, u.bz + 4); await S.save(u.s); await S.kill(u.s, u.host); const q = await meet(u.host, BEFORE); control(q[1] === 2 || q[0] === 2, 'a world with cords that is not marked: the old game plays it (modes ' + q + ')');
}

// ================================================================ thousands of actions, kills, and the books
async function randomRun(src, rounds, seed, o) {          // (o.lifts: one place, across the border of two region files, and little else but lifts, bundles, saves and kills)
  const kept = o.keep && fs.existsSync(o.keep) ? v8.deserialize(fs.readFileSync(o.keep)) : null;          // (o.keep: a file in which the world is laid down at the end; the next run goes on in it, so that one world is played for 60 rounds in parts)
  const R = rng(seed + (kept ? 1000 * kept.rounds : 0)), IDS = B.IDS, stat = { acts: 0, kills: 0, nets: 0, pulls: 0, rides: 0, stood: 0, bundles: 0, heaps: 0, dug: 0, blasts: 0, told: 0, deaths: 0, away: 0, nights: 0, faults: 0, cords: 0, most: 0, moved: 0, worst: 0 }, out = { bad: [], stat };
  const g = kept ? { host: S.hostFrom(kept.copy), bx: kept.bx, bz: kept.bz } : await S.fresh(src, { bare: true }); if (kept) { g.s = await S.boot(g.host, src); await S.toPlay(g.s); } let s = g.s; const host = g.host; S.setLevel(1); await cmd(s, 625, 1);
  const bases = [[g.bx, g.bz], [512 + (g.bx >> 9) * 512, g.bz + 30]].slice(o.lifts ? 1 : 0), NB = bases.length, lifts = kept ? kept.lifts : [[], []]; let here = 0; const travel = async (i) => { here = i; await S.go(s, bases[i][0] - 12, F1, bases[i][1] - 12); };
  const chaos = () => { const salt = R(97); host.slotDelay = s.slotDelay = (slot) => 1 + ((slot * 7 + salt) % 9) * (salt % 3); host.be.slow = () => (salt % 5 === 0 ? 40 : R(6)); }, calm = () => { host.be.slow = () => 0; host.slotDelay = s.slotDelay = null; };
  const ground = async (i) => { await S.floor(s, bases[i][0] - 14, bases[i][1] - 14, 29, 29); await travel(i); }, at = (k) => k.split(',').map(Number), one = (l) => l[R(l.length)], spare = async () => cmd(s, 120, bases[here][0] - 12, F1, bases[here][1] - 12, 0, 0);
  const box = () => netsOf(s, bases[here][0] - 14, bases[here][1] - 14, 29, FLOOR - 2, 14), find = async (f) => [...(await box())].filter(([, v]) => f(v)).map(([k]) => at(k));
  const put = async (id, x, y, z) => { if (Math.abs(x - bases[here][0]) > 13 || Math.abs(z - bases[here][1]) > 13 || y < FLOOR || y > FLOOR + 8 || lifts[here].some(([a, b]) => a === x && b === z) || (x < bases[here][0] - 10 && z < bases[here][1] - 10)) return false; const v = await get(s, x, y, z); if (v !== 0 && v !== K.B_BOARDS) return false; const e = await place(s, id, x, y, z); if (e.ok) stat.cords++; return e.ok; };
  // a cord that wanders about, with pulls, plates and dusk eyes on it, and lamps, doors and belts beside it
  const net = async () => {
    let x = bases[here][0] - 9 + R(20), y = FLOOR + R(2), z = bases[here][1] - 9 + R(20), q = R(4); stat.nets++;
    for (let n = 4 + R(16); n > 0; n--) { await put(n % 7 === 3 ? one([PULL, PLATE, PLATE, EYE]) : CORD, x, y, z); if (R(4) === 0) { const d = one(D6), f = R(6); await put(f < 3 ? K.B_LAMP : f < 5 ? K.B_DOOR : SPOUT1, x + d[0], y + d[1], z + d[2]); } if (R(5) === 0) q = R(4); if (R(9) === 0) y = Math.min(FLOOR + 6, y + 1); else if (R(9) === 0) y = Math.max(FLOOR, y - 1); else { x += [0, 1, 0, -1][q]; z += [1, 0, -1, 0][q]; } }
  }, SPOUT1 = K.B_LAMP;
  const shafts = async () => { for (const [dx, dz] of [[4, 4], [9, -6], [-3, 9]]) { const x = bases[here][0] + dx, z = bases[here][1] + dz; await shaft(s, x, z, 4 + R(4)); await S.give(s, 23, 0, 0); lifts[here].push([x, z]); } };
  const line = async () => { const x = bases[here][0] - 8, z = bases[here][1] - 4; await crate(s, x, z); await spout(s, x + 1, z); await belt(s, x + 2, z, 1, 6); await crate(s, x + 8, z); await place(s, CORD, x + 4, FLOOR, z + 1); await place(s, PULL, x + 4, FLOOR, z + 2); };
  if (!kept) {
  for (let i = 0; i < NB; i++) { await travel(i); await ground(i); await ground(i); await shafts(); await line(); for (let k = 0; k < (o.lifts ? 1 : 5); k++) await net(); } for (let i = 0; i < 24; i++) await S.give(s, i, 0, 0); { let k = 0; for (const id of IDS) { await S.give(s, k++, id, 50); await S.give(s, k++, id, 10 + R(40)); } } await travel(0);
  for (let i = 0; i < NB; i++) { await travel(i); await cmd(s, 601, bases[i][0] - 8, F1, bases[i][1] - 4); await cmd(s, 602, i, 1); await cmd(s, 602, 3 + i, 1); await cmd(s, 603); }
  }
  const clean = async () => { const e = await cmd(s, 606); for (let i = 0; i < 24; i++) if (e[2 * i + 1] > 0 && !IDS.includes(e[2 * i])) await S.give(s, i, 0, 0); }, slot = async () => { const e = await cmd(s, 606), l = []; for (let i = 0; i < 24; i++) if (e[2 * i + 1] > 0 && IDS.includes(e[2 * i])) l.push(i); return l.length ? one(l) : -1; };
  const acts = []; let killing = false;
  // the parts of the nets themselves: how many stand here, lie in heaps, on belts and in crates and are in the satchel. And a pull, in whose telling a cord of that net is dug: none is doubled, none is lost
  const NET = [CORD, PLATE, PULL, EYE, K.B_LAMP], plain = (v) => (v === CORD + 1 || v === PLATE + 1 || v === PULL + 1 ? v - 1 : v === K.B_LAMP_OUT ? K.B_LAMP : v), parts = async () => { const c = {}; for (const v of (await box()).values()) c[plain(v)] = (c[plain(v)] || 0) + 1; for (const [i, n] of Object.entries(await countHere(s))) c[plain(+i)] = (c[plain(+i)] || 0) + n; return NET.map((i) => c[i] || 0).join(); };
  const digTold = async (p, q, wait) => { const c0 = await parts(); await use(s, ...p); if (wait) await run(s, wait, 0); await cmd(s, 604, ...q); await run(s, 30, 0); const c1 = await parts(); stat.told++; if (c0 !== c1) out.bad.push('a cord dug while its net is told, at ' + q + ': ' + c0 + ' -> ' + c1); };
  const told = async () => {
    const m = await box(), l = [...m].filter(([, v]) => v === PULL || v === PULL + 1).map(([k]) => k); if (!l.length) return; const cells = [one(l)], had = new Set(cells); for (let i = 0; i < cells.length; i++) { const [x, y, z] = at(cells[i]); for (const [a, b, c] of D6) { const q = at3(x + a, y + b, z + c); if (!had.has(q) && netty(m.get(q))) { had.add(q); cells.push(q); } } }
    const c = cells.slice(cells.length >> 1).filter((q) => plain(m.get(q)) === CORD && !lifts[here].some(([a, b]) => Math.abs(at(q)[0] - a) < 3 && at(q)[2] === b)); if (c.length) { await digTold(at(cells[0]), at(one(c)), R(3)); await clean(); }
  };
  // before the rounds, always the same: a cord is dug while its net is told, another one while it is pulled and at rest; a bundle goes up one block and no farther (a lid is on the shaft), is saved there, and comes back. So what the controls break is seen whatever a seed does
  const scene = async () => {
    await travel(NB - 1); await cmd(s, 3, 12000); const X = bases[here][0] - 14, Z = bases[here][1] - 14, [x, z] = lifts[here][0]; let ok = (await place(s, PULL, X, F1, Z)).ok && await cords(s, X + 1, F1, Z, 3, 0) && await cords(s, X + 3, F1 + 1, Z, 6, 1); for (let k = 1; k < 7; k++) for (const [a, c] of [[2, 0], [3, 1]]) ok = (await place(s, K.B_LAMP, X + a, F1 + k, Z + c)).ok && ok; await run(s, 100, 0); await clean();
    await digTold([X, F1, Z], [X + 3, F1 + 6, Z], 1); await cmd(s, 604, X + 3, F1 + 3, Z); await run(s, 40, 0); const w = wrongIn(await box(), 0); if (w.bad.length + w.lost.length) out.bad.push('a cord is dug, and the rest of its net is not told: ' + [...w.bad, ...w.lost].slice(0, 3)); for (const k of [3, 6]) ok = (await place(s, CORD, X + 3, F1 + k, Z)).ok && ok; await use(s, X, F1, Z); await clean();
    const e = await cmd(s, 606); let k = 0; while (k < 24 && !(e[2 * k + 1] > 0 && IDS.includes(e[2 * k]))) k++; if (!ok || k === 24 || (await liftAt(s, x, z))[0] !== FLOOR || await get(s, x, F1, z) || await get(s, x, F1 + 2, z)) throw new Error('the scene before the rounds cannot be played');
    await cmd(s, 712, k, x, F1, z); await S.settle(s); await cmd(s, 617); await cmd(s, 16, x, F1 + 2, z, K.B_SLATE); const up = []; for (let i = 0; i < 4; i++) { await use(s, x + 2, FLOOR, z); await run(s, 40, 0); await cmd(s, 17); await run(s, 100, 0); up.push((await liftAt(s, x, z))[0] - FLOOR); } await cmd(s, 16, x, F1 + 2, z, 0); if (up.join() !== '1,0,1,0') out.bad.push('the lift under a lid: ' + up); stat.bundles++;
  };
  const audit = async () => {
    for (let again = 0; again < 6; again++) {
      const b = S.books(), body0 = JSON.stringify(sum([await S.bodyOf(s)])), bad = []; let stood = true; const night = R(2); await cmd(s, 3, night ? 33000 : 12000);
      for (let i = 0; i < NB; i++) {
        await travel(i); await run(s, 330, 0); await cmd(s, 617); const inn = await info(s); for (let k = 0; k < 20 && (await info(s)).q + (await info(s)).lifts > 0; k++) await run(s, 40, 0); let m = await box(), w = wrongIn(m, night, (await info(s)).lifts === 0); if (w.lost.length) { const [x, y, z] = at(w.lost[0]); stat.lost = (stat.lost || 0) + 1; for (let k = 0; k < 3 && w.lost.length; k++) { await cmd(s, 617); await run(s, 2100, 0); m = await box(); w = wrongIn(m, night, true); } if (w.lost.length) bad.push('base ' + i + ': pulled cords without a pull are not found: ' + w.lost); } stat.most = Math.max(stat.most, w.nets); if (process.env.DBGLAMP) { const e = await cmd(s, 821, bases[i][0] - 14, bases[i][1] - 14, 29, FLOOR - 2, 14); if (e.length) console.log('    lamps without a thing at ' + i + ': ' + e.join(' ') + ', acts ' + acts.slice(-40).join(',')); } const l = [...m].filter(([, v]) => v === LIFT).map(([k]) => at(k)); if (w.bad.length) { const q = /(-?\d+),(-?\d+),(-?\d+)/.exec(w.bad[0]); bad.push('base ' + i + ' (night ' + night + '): ' + w.bad.slice(0, 4).join(', ') + ' ' + JSON.stringify(inn) + ' round it ' + (q ? (await cmd(s, 822, +q[1], +q[2], +q[3])).join(' ') : '')); } if (l.length !== lifts[i].length || l.some(([x, , z]) => !lifts[i].some(([a, c]) => a === x && c === z))) bad.push('base ' + i + ': lifts ' + JSON.stringify(l));
        await readInto(s, b); const p = await cmd(s, 121, 0, 0); stood = stood && (await tk(s, 0)).mode === 2 && Math.abs(p[3] - bases[i][0]) < 16 && Math.abs(p[5] - bases[i][1]) < 16;
      }
      const body = await S.bodyOf(s), c = sum([body]); if (!stood || IDS.some((i) => (c[i] || 0) !== (JSON.parse(body0)[i] || 0))) continue;
      b.set('body', body); return { t: sum([...b.values()]), bad, b };
    }
    throw new Error('nobody could stand at the places to count');
  };
  const act = async () => {
    if (here < 0) await travel(R(NB)); const a = o.lifts ? [30, 30, 30, 45, 45, 45, 45, 69, 69, 69, 75, 78, 85, 85, 85, 85, 95, 95][R(18)] : R(100); stat.acts++; acts.push(a + '@' + here); if (process.env.DBG) console.log('    act ' + a + ' base ' + here);
    if (a < 8) { await net(); await clean(); }
    else if (a < 12) await told();
    else if (a < 26) { const l = await find((v) => v === PULL || v === PULL + 1); if (l.length) { stat.pulls++; await use(s, ...one(l)); await run(s, R(60), 0); } }
    else if (a < 42) { const [x, z] = one(lifts[here]), y = (await liftAt(s, x, z, FLOOR - 2, 14))[0]; if (y === undefined || await get(s, x, y + 1, z) || await get(s, x, y + 2, z)) return; stat.rides++; await cmd(s, 120, x, y + 1, z, 0, 0); await cmd(s, 815, (y + 1) * 256, x * 256 + 60 + R(118), z * 256 + 60 + R(136)); let v0 = (await tk(s, 0)).viol; if ((await tk(s, 0)).viol > v0) await cmd(s, 815, (y + 1) * 256, x * 256 + 128, z * 256 + 128); v0 = (await tk(s, 0)).viol; if ((await tk(s, 0)).viol > v0) return; if (R(4)) await use(s, x + 2, FLOOR, z); const y0 = (await body(s)).y; await run(s, R(90), 0); const y1 = (await body(s)).y; if (Math.abs(y1 - y0) > 200) stat.moved++; const v1 = (await tk(s, 0)).viol; if (v1 > v0 + 1) { stat.worst += v1 - v0; out.bad.push('in a block on a lift at ' + [x, y, z, y0 / 256, y1 / 256, v1 - v0]); } }
    else if (a < 50) { const [x, z] = one(lifts[here]), y = (await liftAt(s, x, z, FLOOR - 2, 14))[0], k = await slot(); if (y === undefined || k < 0 || await get(s, x, y + 1, z)) return; stat.bundles++; await cmd(s, 712, k, x, y + 1, z); await run(s, R(40), 0); await use(s, x + 2, FLOOR, z); await run(s, R(90), 0); }
    else if (a < 58) { const l = await find((v) => v === PLATE); if (!l.length) return; const [x, y, z] = one(l); if (await get(s, x, y + 1, z) || await get(s, x, y + 2, z)) return; stat.stood++; await cmd(s, 120, x, y + 1, z, 0, 0); await run(s, 6 + R(20), 0); if (R(3) === 0) { const k = await slot(); if (k >= 0) { stat.heaps++; await cmd(s, 705, k); } } if (R(2)) await spare(); await run(s, R(50), 0); }
    else if (a < 66) { const l = (await find((v) => netty(v) || v === K.B_LAMP || v === K.B_LAMP_OUT || isDoor(v))).filter(([x, , z]) => !lifts[here].some(([c, d]) => Math.abs(x - c) < 3 && z === d)); if (!l.length) return; stat.dug++; const [x, y, z] = one(l); await cmd(s, 604, x, y, z); if (y === FLOOR && R(2)) await cmd(s, 16, x, y, z, K.B_BOARDS); await run(s, 30, 0); await clean(); }
    else if (a < 72) { const l = (await S.landOf(s, 33)).filter((t) => Math.abs(t.x - bases[here][0]) < 16 && Math.abs(t.z - bases[here][1]) < 16); if (l.length) { const t = one(l); await cmd(s, 120, t.x, t.y, t.z, 0, 0); await run(s, 8 + R(20), 0); } }
    else if (a < 74 && o.blasts) { stat.blasts++; const x = bases[here][0] - 9 + R(6), z = bases[here][1] + 1 + R(4); await cmd(s, 120, x + 9, F1, z, 0, 0); await cmd(s, 610, x, F1, z); await run(s, 20, 0); await cmd(s, 617); for (let dx = -4; dx < 5; dx++) for (let dz = -4; dz < 5; dz++) if (await get(s, x + dx, FLOOR, z + dz) === 0) await cmd(s, 16, x + dx, FLOOR, z + dz, K.B_BOARDS); await clean(); }
    else if (a < 76) { stat.deaths++; await cmd(s, 618); await S.untilMode(s, 2, 4000); await run(s, 2, 0); await cmd(s, 617); here = -1; }
    else if (a < 79) { stat.away++; await travel(R(NB)); if (o.lifts) { await S.go(s, bases[0][0] + 300, 40, bases[0][1]); await run(s, R(300), 0); await travel(0); } }
    else if (a < 82) { stat.nights++; await cmd(s, 3, one([12000, 24800, 26900, 33000, 41000, 42700])); await cmd(s, 617); await run(s, R(120), 0); }
    else if (a < 90) { if (killing && R(3) > 0) { if (R(3) > 0) host.be.landed = () => { S.setKill(R(5)); host.be.landed = null; }; else S.setKill(2 + R(60)); } await cmd(s, 17); await run(s, R(40), 0); }
    else if (a < 92) { const f = await find(netty); if (f.length > 10) { const i = await info(s); if (i.held > 128 || i.lifts > 6) out.bad.push('too much in work ' + JSON.stringify(i)); } }
    else { if (R(2)) await spare(); await run(s, 1 + R(300), 0); await cmd(s, 617); }
  };
  await S.save(s); let want = await audit(); if (want.bad.length) out.bad.push('at the beginning: ' + want.bad.join(' | '));
  const judge = async (what) => {
    const now = await audit(), diff = IDS.filter((i) => (want.t[i] || 0) !== (now.t[i] || 0)); if (diff.length || now.bad.length) { out.bad.push(what + ': ' + diff.map((i) => i + ' ' + want.t[i] + ' -> ' + now.t[i]).join(', ') + ' ' + now.bad.join(' | ')); if (process.env.VERBOSE) { const say = (b) => [...b].filter(([, v]) => v.length).map(([k, v]) => k + ' ' + JSON.stringify(v)).join(' | '); console.log('  .. before: ' + say(want.b) + '\n  .. now: ' + say(now.b) + '\n  .. acts ' + acts.slice(-40).join(',')); } }
    want = now;
  };
  if (!kept) { await scene(); await judge('the scene before the rounds'); }
  for (let r = 1; r <= rounds && out.bad.length < (o.stop || 3); r++) {
    chaos(); const level = r % 3 === 2 ? 2 : 1, killIt = o.kills && r % 4 !== 0; S.setLevel(level); await cmd(s, 625, level); if (o.faults && R(3) === 0) { stat.faults++; const from = R(4), to = from + 1 + R(10), f = R(3); if (f !== 1) S.stretch(from, to)(host); if (f !== 0) S.refused(from, to)(host); }
    S.setKill(killIt ? 1 + R(R(2) ? 2600 : 9000) : null); killing = killIt; let killed = false; try { for (let i = 0; i < (killIt ? 600 : 25); i++) await act(); } catch (e) { if (e !== S.KILLED) throw e; killed = true; stat.kills++; }
    S.setKill(null); host.be.landed = null; host.be.fails = null; host.bs.refuse = null; calm(); if (killed) { await S.kill(s, host); s = await S.boot(host, src); await S.toPlay(s); here = -1; }
    await judge('round ' + r + (killed ? ' (killed)' : ''));
    if (process.env.VERBOSE) console.log('  . round ' + r + (killed ? ' killed' : '') + ' acts ' + stat.acts + ' bad ' + out.bad.length + ' (' + ((Date.now() - t0) / 1000).toFixed(0) + ' s)');
  }
  if (o.keep) { await S.settle(s); await S.settle(s); await S.kill(s, host); fs.writeFileSync(o.keep, v8.serialize({ copy: S.copyOf(host), bx: g.bx, bz: g.bz, lifts, rounds: (kept ? kept.rounds : 0) + rounds })); return out; }
  end({ host }); return out;
}
async function randomSection() {
  section('random');
  const seeds = process.env.CORDS_LIFTS ? [] : process.env.CORDS_SEED ? process.env.CORDS_SEED.split(',').map(Number) : [20270103];
  for (const seed of seeds) { const r = await randomRun(CART, +(process.env.CORDS_ROUNDS || (QUICK ? 8 : 30)), seed, { kills: true, blasts: true, faults: true, keep: process.env.CORDS_KEEP }); check(r.bad.length === 0, 'seed ' + seed + ': ' + r.stat.acts + ' actions, ' + r.stat.kills + ' kills: every net is as its pulls say, the lifts are there, nobody stood in a block, every item is there, once (' + r.bad.slice(0, 4).join(' | ') + ')'); console.log('   ' + seed + ' ' + JSON.stringify(r.stat)); }
  for (const seed of process.env.CORDS_LIFTS ? process.env.CORDS_LIFTS.split(',').map(Number) : process.env.CORDS_SEED ? [] : [20270104]) { const r = await randomRun(CART, +(process.env.CORDS_ROUNDS || (QUICK ? 8 : 30)), seed, { kills: true, blasts: false, faults: true, lifts: true }); check(r.bad.length === 0, 'lifts and bundles, seed ' + seed + ': ' + r.stat.acts + ' actions, ' + r.stat.rides + ' rides, ' + r.stat.bundles + ' bundles on a lift, ' + r.stat.kills + ' kills: every item is there, once (' + r.bad.slice(0, 4).join(' | ') + ')'); console.log('   ' + seed + ' ' + JSON.stringify(r.stat)); }
  if (process.env.CORDS_SEED || process.env.CORDS_LIFTS) return;
  const wrong = [['a cord that is dug away and nobody is told', '    if (cd_is(id)) { cd_gone(x, y, z); }\n', ''], ['a bundle that goes with a lift and stays where it was, too', "if (g_bd_n[i] > 0) { st_bput(v, g_bd_id[i], g_bd_n[i]); g_bd_n[i] = 0; }", "if (g_bd_n[i] > 0) { st_bput(v, g_bd_id[i], g_bd_n[i]); }"],
    ['a net that writes its cords over whatever is there by now', 'if ((v == B_CORD || v == B_CORD + 1) && v != to) {', 'if (v < B_PLATE && v != to) {']];          // (each is caught by the scene before the rounds, whatever the seed does)
  for (const [i, [name, a, b]] of wrong.entries()) { const c = await randomRun(mutate(CART, a, b), 1, +(process.env.CORDS_CSEED || 20270103), { kills: true, blasts: false, faults: false, stop: 1, lifts: i === 1 }); control(c.bad.length > 0, name + ' (' + (c.bad[0] || 'nothing') + ')'); }
}

// ================================================================ units
async function unitsSection() {
  section('units');
  const day = async (src, how) => {
    const g = await S.fresh(src), { s, bx, bz } = g; await S.floor(s, bx - 24, bz - 24, 48, 48); await S.go(s, bx, F1, bz); await S.floor(s, bx - 24, bz - 24, 48, 48); await cmd(s, 46, 0); const pulls = [];
    if (how !== 'none') for (let k = 0; k < 12; k++) { const x = bx - 23, z = bz - 22 + k * 4; await place(s, PULL, x, FLOOR, z); pulls.push([x, FLOOR, z]); await cords(s, x + 1, FLOOR, z, 38, 0); for (let q = 0; q < 6; q++) await place(s, K.B_LAMP, x + 2 + 6 * q, FLOOR, z + 1); await cords(s, x + 38, F1, z, 6, 1); await cmd(s, 16, x + 39, FLOOR - 1, z, K.B_SLATE); await place(s, LIFT, x + 39, FLOOR, z); await place(s, PLATE, x + 20, FLOOR, z + 1); await place(s, K.B_DOOR, x + 10, F1, z); if (k % 4 === 3) { await S.save(s); await run(s, 100, 0); } }
    await cmd(s, 120, bx, F1, bz + 1, 0, 0); await S.save(s); await run(s, 300, 0); await cmd(s, 617); const u = []; for (let i = 0; i < 900; i++) { if (how === 'busy' && i % 40 === 0) { for (const p of pulls) await use(s, ...p); } await tk(s, 0); u.push(s.units); if (i % 300 === 0) await cmd(s, 617); } u.sort((a, b) => a - b); end(g); return { mid: u[450], mean: Math.round(u.reduce((a, b) => a + b, 0) / 900), high: u[890], most: u[899] };
  };
  const off = mutate(CART, 'fn cd_tick() {\n', 'fn cd_tick() {\n    if (g_play_t >= 0) { return; }\n'), a = await day(off, 'rest'), b = await day(CART, 'rest'), c = await day(CART, 'busy'), d = await day(off, 'none'), e = await day(CART, 'none');
  console.log('   twelve nets of 47 at rest: ' + JSON.stringify(b) + '; the same without this package\'s tick: ' + JSON.stringify(a) + '\n   all of them pulled and let go again and again, with 72 lamps, doors and lifts: ' + JSON.stringify(c) + '\n   no cords: ' + JSON.stringify(e) + '; without this package\'s tick: ' + JSON.stringify(d));
  check(b.mid - a.mid < 3000 && e.mid - d.mid < 400, 'at rest twelve nets with their plates cost ' + (b.mid - a.mid) + ' units a tick, and who has none pays ' + (e.mid - d.mid)); check(c.most < 1000000, 'the dearest tick: ' + c.most);
}

async function main() {
  M = await S.open();
  if (want('words')) await wordsSection();
  if (want('net')) await netSection();
  if (want('between')) await betweenSection();
  if (want('telling')) await tellingSection();
  if (want('plates')) await platesSection();
  if (want('hears')) await hearsSection();
  if (want('dusk')) await duskSection();
  if (want('into')) await intoSection();
  if (want('lift')) await liftSection();
  if (want('riding')) await ridingSection();
  if (want('border')) await borderSection();
  if (want('asleep')) await asleepSection();
  if (want('programs')) await programsSection();
  if (want('random')) await randomSection();
  if (want('units')) await unitsSection();
  for (const n of [...ONLY, ...SKIP]) check(asked.has(n), 'there is a section ' + n);
  if (fails) { console.log('cairnlight_cords_test: FAIL (' + fails + ' of ' + checks + ' checks)'); process.exitCode = 1; }
  else console.log('cairnlight_cords_test: PASS (' + checks + ' checks) in ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
}
if (require.main === module) main().catch((e) => { console.log('FAIL exception ' + (e && e.stack || JSON.stringify(e))); console.log('cairnlight_cords_test: FAIL'); process.exitCode = 1; });
