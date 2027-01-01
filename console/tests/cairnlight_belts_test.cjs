#!/usr/bin/env node
// cairnlight_belts_test.cjs <REPO> <module.js> [--quick]
// THE LONG LAND, package ll-belts: belts and spouts (console/carts/cairnlight/long_belts.ember). What lies on a belt belongs to the player: it is never lost and never doubled. The driver, the host whose writes take time,
// fail and are cut off by a battery that dies, and the books are those of cairnlight_stores_test.cjs; here they also count what is "in work": the crates the belts use, the goods on them, what a kiln was given. Sections:
//   words     names, recipes, looks; the islands have none of it
//   laying    the button, the line that goes on, corners, steps, floors, crates; a belt that turns; the world is marked before the first belt
//   riding    2.5 blocks a second for you, for creatures and for goods; round corners, up and down; what you drop, a bundle; USE takes one off
//   line      crate to crate, a full crate, a second belt joining, an open crate, a cache nobody opened, a spout in between, kilns at both ends
//   sand      it rides, goes into a crate, pours off an open end
//   wreck     a belt dug away under its goods, a block set on them, a spout and a crate broken, a keg
//   limits    64 things on a piece of land, all entries in use, a damaged region: refused or waiting, and nothing lost
//   rests     what finds no room stays where it is: beside a spout in the line, in a satchel, under a pillar, before a kiln, and at the edge of what runs, where the land still sleeps
//   bundles   a line of belts is laid under bundles of the land, with the button held, at each of the 24 ticks
//   kilns     fed by belts; lit, dug, blown up, lit again after a night, at every step of what they were given; the ores of a mixed line; a battery that dies at every moment; random play with the ore, what became of it and the fuel in the books
//   asleep    goods wait where the land fell asleep; nothing is caught up; the land holds them when one is gone
//   quiet     belts that run for minutes ask for no save
//   border    a line over the border of two region files: the battery dies at every moment at which something has reached the store, also while writes fail
//   programs  the game of the day before shows a world with belts and does not play it
//   random    lines and kilns built, opened, lit, dug, blown up, left and come back to, killed at all moments, writes that fail: every item counted after each round, at NORMAL and HARSH
//   units     32 lines, 200 belts
// Each has controls: a game with one wrong line must fail. ASCII only. Prints "cairnlight_belts_test: PASS".
'use strict';
const path = require('path');
const fs = require('fs');
const zlib = require('zlib');
const S = require('./cairnlight_stores_test.cjs');
const { K, CART, FLOOR, mutate, rng, cmd, run, tk, same, show, sum } = S;
const QUICK = process.argv.includes('--quick'), ROUNDS = +(process.env.BELTS_ROUNDS || (QUICK ? 10 : 40));
const ONLY = (process.env.BELTS_ONLY || '').split(',').filter(Boolean), SKIP = (process.env.BELTS_SKIP || '').split(',').filter(Boolean), asked = new Set();
const want = (n) => { asked.add(n); return (ONLY.length === 0 || ONLY.includes(n)) && !SKIP.includes(n); };
let M, fails = 0, checks = 0;
const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else if (process.env.VERBOSE) console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const F1 = FLOOR + 1, BELT = K.B_BELT, SPOUT = K.B_SPOUT, DX = [0, 1, 0, -1], DZ = [1, 0, -1, 0];

// ---- the driver's further commands ----
const OPS = `
fn more_ops(op: i64) {
    if (op == 700) {                 // what is in work: number, kind, step, cell, words
        tracen(wk_n); for (let mut e: i64 = 0; e < WK_N; e += 1) { if (wk_k[e] != 0) { tracen(e); tracen(wk_k[e]); tracen(wk_s[e]); tracen(wk_x[e]); tracen(wk_y[e]); tracen(wk_z[e]); for (let mut j: i64 = 0; j < 4; j += 1) { tracen(wk_w[e * 4 + j] & 0xFFFFFFFF); tracen((wk_w[e * 4 + j] >> 32) & 0xFFFFFFFF); } } }
    }
    if (op == 701) { let q: i64 = load(54); for (let mut k: i64 = 0; k < load(55); k += 1) { vox_set(load(51) + k * sdx(q), load(52), load(53) + k * sdz(q), B_BELT + q); } wd_form(WD_BELTS); }
    if (op == 702) { vox_box(at(load(51), load(52), load(53)), at(load(51) + load(54) - 1, load(52), load(53) + load(54) - 1), load(55), 0 - 1); }
    if (op == 703) { g_msg = 0; tracen(be_use(vox_get(load(51), load(52), load(53)), load(51), load(52), load(53)) ? 1 : 0); tracen(g_msg); }
    if (op == 704) { tracen(g_sv_n); tracen(sp_n); tracen(dr_n); tracen(wd_get(g_wd_cur, WF_VER)); tracen(g_msg); tracen(be_ear); tracen(g_hint_now); tracen((g_hint_seen >> 32) & 0xFFFF); tracen(g_play_t); tracen(g_px); tracen(g_py); tracen(g_pz); }
    if (op == 705) { g_sel = load(51); drop_selected(true); }
    if (op == 706) { for (let mut i: i64 = 0; i < dr_n; i += 1) { tracen(dr_i[i]); } }
    if (op == 707) { for (let mut i: i64 = 0; i < 8; i += 1) { tracen(g_it_id[i]); tracen(g_it_x[i]); tracen(g_it_y[i]); tracen(g_it_z[i]); } }
    if (op == 708) { for (let mut e: i64 = 0; e < load(51); e += 1) { wk_take(K_STOKE, load(52) + e * 16, 1, load(53)); } }          // entries of a land far away
    if (op == 714) { for (let mut i: i64 = 0; i < load(51); i += 1) { let e: i64 = wk_make(K_STOKE, load(52) + i, 40, load(53)); cs_put(e, load(54), 1); } }          // what many kilns there were given
    if (op == 709) { g_it_id[0] = load(51); g_it_n[0] = load(52); g_it_x[0] = load(53) * 256 + 128; g_it_y[0] = load(54) * 256 + 100; g_it_z[0] = load(55) * 256 + 128; g_it_t[0] = 0; g_it_hold[0] = 90; }          // something you let go of over a cell
    if (op == 718) { tracen(be_add(load(51), load(52), load(53), load(54) | (load(55) << 8)) ? 1 : 0); }          // a good on a belt, at once
    if (op == 710) { g_hint_seen = 0; g_set_hints = 1; }
    if (op == 716) { let keep: i64 = g_world; g_world = load(51); tracen(rec_here(load(52)) ? 1 : 0); tracen(rec_here(load(53)) ? 1 : 0); let mut has: i64 = 0; for (let mut i: i64 = 0; i < NBUILD; i += 1) { if (BUILD_IDS[i] >= B_BELT && BUILD_IDS[i] <= B_SPOUT) { has = 1; } } tracen(has); g_world = keep; }
    if (op == 717) { tracen(drop_of(load(51))); tracen(hardness(load(51))); tracen(tool_for(load(51))); }
    if (op == 715) { tracen(g_stk); }
    if (op == 712) { let i: i64 = load(51); let id: i64 = g_inv_id[i]; let n: i64 = g_inv_n[i]; g_inv_n[i] = 0; g_inv_id[i] = 0; lk_put_bundle(id, n, load(52), load(53), load(54)); }          // a stack of the satchel in a bundle, in one tick
    if (op == 713) { let mut c: i64 = 0; for (let mut i: i64 = NSLOT - 1; i >= 0; i -= 1) { if (g_inv_n[i] > 0 && (g_inv_id[i] == B_CRATE || g_inv_id[i] == B_SPOUT || g_inv_id[i] == B_BELT || g_inv_id[i] == B_KILN)) { g_inv_n[i] = 0; } if (g_inv_n[i] == 0) { g_inv_id[i] = 0; c += 1; if (c == 1) { g_inv_id[i] = load(51); g_inv_n[i] = 1; } else if (c == 2 && load(52) != 0) { g_inv_id[i] = load(52); g_inv_n[i] = 1; } } } tracen(c); }          // one of a thing (and of another) into places that are empty (what the test itself puts up is taken out first)
    if (op == 711) { for (let mut e: i64 = 0; e < WK_N; e += 1) { if (wk_k[e] != 0 && wk_x[e] > load(51)) { wk_free(e); } } }
}
`;
S.setMore(OPS);

// ---- what is in work, and the books of everything ----
const words = (e, p) => { const w = []; for (let j = 0; j < 4; j++) w.push((BigInt(e[p + 2 * j + 1] >>> 0) << 32n) | BigInt(e[p + 2 * j] >>> 0)); return w; };
const goodsOf = (w, x, z) => { const r = []; for (let i = 0; i < 8; i++) { const v = Number((w[i >> 1] >> BigInt(30 * (i & 1))) & 0x3fffffffn); if (v) r.push({ i, id: v & 255, n: (v >> 8) & 63, loose: (v >> 14) & 1, x: x + ((v >> 15) & 15), z: z + ((v >> 19) & 15), y: v >>> 23 }); } return r; };
const sixteen = (w) => { const r = []; for (let i = 0; i < 16; i++) { const v = Number((w[i >> 2] >> BigInt(16 * (i & 3))) & 0x7fffn); if (v) r.push([v & 255, v >> 8]); } return r; };
async function workOf(s) {
  const e = await cmd(s, 700), out = [];
  for (let p = 1; p < e.length; p += 14) { const r = { e: e[p], kind: e[p + 1], step: e[p + 2], x: e[p + 3], y: e[p + 4], z: e[p + 5] }, w = words(e, p + 6); if (r.kind === 50) { r.g = goodsOf(w, r.x, r.z); r.st = r.g.map((g) => [g.id, g.n]); } else r.st = sixteen(w); out.push(r); }
  return out;
}
const goods = async (s) => (await workOf(s)).filter((r) => r.kind === 50).flatMap((r) => r.g);
const key = (r) => r.kind + ':' + r.x + ':' + r.y + ':' + r.z;
// Everything within 110 blocks of here, in one moment (the game stands at its pause while it is read): the land, then the lists, then what is in work: each is right where it speaks of a place
async function readInto(s, b) {
  await cmd(s, 5, K.M_PAUSE); const at = await cmd(s, 121, 0, 0), near = (r) => Math.abs(r.x - at[3]) < 110 && Math.abs(r.z - at[5]) < 110, drop = (r) => { for (const k of [...b.keys()]) if (k.startsWith(key(r) + '/')) b.delete(k); };
  await S.landInto(s, b);
  for (const kind of [50, 54]) for (const t of (await S.landOf(s, kind)).filter(near)) { const w = []; for (let j = 0; j < 4; j++) w.push((BigInt(t.w[2 * j + 1]) << 32n) | BigInt(t.w[2 * j])); b.set(key(t) + '/land', kind === 50 ? goodsOf(w, t.x, t.z).map((g) => [g.id, g.n]) : sixteen(w)); }
  const lists = (await S.listsOf(s)).filter((r) => r.u !== 15 && near(r)); for (const r of lists) { drop(r); b.set(key(r) + '/L', r.st); }
  const work = (await workOf(s)).filter(near); for (const r of work) { drop(r); b.set(key(r) + '/W', r.st); }
  const body = await S.bodyOf(s); await cmd(s, 5, K.M_PLAY);
  return { lists, work, body };
}
async function countHere(s) { const b = S.books(), r = await readInto(s, b); return sum([...b.values(), r.body]); }
const IDS = [K.I_RESIN, K.I_TIN, K.I_COPPER, K.I_BRONZE, K.I_SILK, K.I_SHARD];

// ---- building ----
const belt = (s, x, z, q, n, y) => cmd(s, 701, x, y === undefined ? FLOOR : y, z, q, n);
async function crate(s, x, z, ...stacks) {
  await S.give(s, 23, K.B_CRATE, 1); const r = await S.put(s, K.B_CRATE, x, z); await S.give(s, 23, 0, 0);
  if (stacks.length) { const e = await cmd(s, 601, x, F1, z); if (e[0] < 0) throw new Error('the crate at ' + x + ',' + z + ' does not open'); for (const [id, n] of stacks) { await S.give(s, 22, id, n); await cmd(s, 602, 22, 1); } await cmd(s, 603); }
  return r;
}
const spout = async (s, x, z) => { await S.give(s, 23, SPOUT, 1); const r = await S.put(s, SPOUT, x, z); await S.give(s, 23, 0, 0); return r; };
const held = async (s, x, z) => { const w = (await workOf(s)).find((r) => r.kind === 30 && r.x === x && r.z === z); if (w) return w.st; const l = (await S.listsOf(s)).find((r) => r.kind === 30 && r.x === x && r.z === z); if (l) return l.st; const t = (await S.landOf(s, 30)).find((r) => r.x === x && r.z === z); return t ? sixteen([0, 1, 2, 3].map((j) => (BigInt(t.w[2 * j + 1]) << 32n) | BigInt(t.w[2 * j]))) : null; };
const many = (st) => (st || []).reduce((a, [, n]) => a + n, 0);
const stand = async (s, x, z, yaw, y) => { await cmd(s, 120, x, y === undefined ? F1 : y, z, yaw || 0, 0); await run(s, 2, 0); };
const me = async (s) => (await cmd(s, 704)).slice(9, 12);
const stick = async (s, n, mask, lx, ly) => { for (let i = 0; i < n; i++) { s.tick(mask || 0, lx || 0, ly || 0, 0, 0); if (s.host.drv) s.host.drv.poll(); await new Promise((r) => setImmediate(r)); } };
// away to another floor of one's own, a hundred blocks off and less: the land one came from is still there
const off = async (s, x, z) => { for (let i = 0; i < 90; i++) { s.cmd(120, x, F1, z, 0, 0); await tk(s, 0); } await S.floor(s, x - 7, z - 7, 14, 14); await cmd(s, 120, x, F1, z, 0, 0); await cmd(s, 617); };
const bit = (b) => 1 << b;
const end = (g) => { if (g.host.drv) g.host.drv.unbind(); };

// ================================================================ names, recipes, looks
async function wordsSection() {
  section('words');
  const g = await S.fresh(CART), { s } = g;
  const a = await cmd(s, 124, BELT), b = await cmd(s, 124, SPOUT); check(a[0] + 400 === 16 && b[0] + 400 === 20 && a[1] + 400 > 40 && b[1] + 400 > 40, 'BELT and SPOUT have names and a line of use (' + a.concat(b) + ')');
  const r = S.recipe('B_BELT'), p = S.recipe('B_SPOUT'); await S.give(s, 0, K.I_BRONZE, 3); await S.give(s, 1, K.B_BOARDS, 5); await S.give(s, 2, K.B_WORKSTONE, 1); await S.put(s, K.B_WORKSTONE, g.bx + 1, g.bz + 1);
  const m1 = await cmd(s, 613, r), m2 = await cmd(s, 613, p), n = [(await cmd(s, 14, 0, 0, 0, BELT))[1], (await cmd(s, 14, 0, 0, 0, SPOUT))[1], (await cmd(s, 14, 0, 0, 0, K.I_BRONZE))[1], (await cmd(s, 14, 0, 0, 0, K.B_BOARDS))[1]];
  check(m1[0] === 1 && m2[0] === 1 && n.join() === '8,1,0,0', 'eight belts from 1 BRONZE and 2 BOARDS, a spout from 2 BRONZE and 3 BOARDS (' + n + ')'); end(g);
  // the islands and the Builder: no recipe, and not among what the Builder is given; every direction of a belt is the one thing BELT when it is dug
  const isles = async (src) => { const h = await S.fresh(src, { bare: true }), o = []; for (const w of [0, 1, 2, 3]) o.push((await cmd(h.s, 716, w, r, p)).join('')); const same1 = []; for (let q = 0; q < 5; q++) same1.push((await cmd(h.s, 717, BELT + q)).join(':')); end(h); return [o.join(' '), same1.join(' ')]; };
  const q = await isles(CART); check(q[0] === '000 000 000 110', 'only the Long Land makes belts and spouts, and the Builder is not given any (' + q[0] + ')'); check(q[1] === '48:30:2 48:30:2 48:30:2 48:30:2 52:30:2', 'dug with the hatchet, each way of a belt leaves a BELT (' + q[1] + ')');
  const c = await isles(mutate(CART, ' || (o >= B_BELT && o <= B_EYE)) || g_world == 3', ') || g_world == 3')); control(c[0] !== '000 000 000 110', 'recipes that every world has (' + c[0] + ')');
}

// ================================================================ laying
async function layingSection() {
  section('laying');
  const story = async (src) => {
    const g = await S.fresh(src), { s, bx, bz } = g, r = {}; await cmd(s, 702, bx - 20, FLOOR, bz - 20, 41, K.B_TURF); await cmd(s, 46, 0); const L2 = 1 << 12, get = async (x, y, z) => (await cmd(s, 14, x, y, z, 0))[0];
    r.ver0 = (await cmd(s, 704))[3]; await S.give(s, 0, BELT, 50); await cmd(s, 6, 0);
    const row = async (x0, y, z0, q, n) => { const o = []; for (let k = 0; k < n; k++) o.push((await get(x0 + k * DX[q], y, z0 + k * DZ[q])) - BELT); return o.map((v) => (v >= 0 && v < 4 ? v : '.')).join(''); };
    // 1. look down ahead, press: one belt in the ground, the way one looks; hold and walk: the line goes on
    await cmd(s, 120, bx, F1, bz, 0, -5000); await run(s, 3, 0); await stick(s, 1, L2, 0, 0); await stick(s, 1, 0, 0, 0); r.one = await row(bx, FLOOR, bz - 1, 0, 8); r.ver1 = (await cmd(s, 704))[3];
    await cmd(s, 120, bx + 3, F1, bz, 0, -5000); await run(s, 3, 0); await stick(s, 90, L2, 0, -127); await stick(s, 2, 0, 0, 0); r.walk = await row(bx + 3, FLOOR, bz, 0, 12); const p = await me(s); r.walked = (p[2] >> 8) - bz;
    // 2. turned to the right with the button held: a corner, the last piece leads round it
    await cmd(s, 120, bx - 6, F1, bz - 8, 0, -5000); await run(s, 3, 0); await stick(s, 50, L2, 0, -127); s.cmd(9, 16384, -5000); await stick(s, 60, L2, 0, -127); await stick(s, 2, 0);
    const line = []; for (let dx = 0; dx < 6; dx++) for (let dz = 0; dz < 16; dz++) { const v = (await get(bx - 6 + dx, FLOOR, bz - 8 + dz)) - BELT; if (v >= 0 && v < 4) line.push([dx, dz, v]); } r.corner = line;
    // does the line lead from its first piece to its last without a gap?
    const at = new Map(line.map(([x, z, v]) => [x + ',' + z, v])); let [x, z] = line.filter(([, , v]) => v === 0).sort((a, b) => a[1] - b[1])[0], n = 0; while (at.has(x + ',' + z) && n < 50) { const v = at.get(x + ',' + z); x += DX[v]; z += DZ[v]; n++; } r.follows = n === line.length && line.some(([, , v]) => v === 1);
    // 3. up a step and down again, and before a crate it stops
    for (let k = 0; k < 4; k++) for (let w = -1; w < 2; w++) await cmd(s, 16, bx + 10 + w, F1, bz - 10 + 4 + k, K.B_TURF); await S.give(s, 1, K.B_CRATE, 1); await S.put(s, K.B_CRATE, bx + 10, bz + 2);
    await cmd(s, 120, bx + 10, F1, bz - 10, 0, -5000); await cmd(s, 6, 0); await run(s, 3, 0); await stick(s, 260, L2, 0, -127); await stick(s, 2, 0); r.step = [await row(bx + 10, FLOOR, bz - 9, 0, 12), await row(bx + 10, F1, bz - 9, 0, 12)];
    // 4. a belt turns the way one looks; on a floor of boards it lies on top; nothing is taken for a turn
    const before = (await cmd(s, 14, 0, 0, 0, BELT))[1]; for (let k = 0; k < 5; k++) await belt(s, bx - 16, bz - 14 + k, 0, 1), await belt(s, bx - 15, bz - 14 + k, 0, 1), await belt(s, bx - 14, bz - 14 + k, 0, 1); await cmd(s, 120, bx - 17, F1, bz - 12, 16384, -7500); await run(s, 3, 0); await stick(s, 1, L2); await stick(s, 1, 0); r.turned = 0; for (let k = 0; k < 15; k++) r.turned += (await get(bx - 16 + k % 3, FLOOR, bz - 14 + Math.floor(k / 3))) - BELT; r.same = (await cmd(s, 14, 0, 0, 0, BELT))[1] === before;
    await cmd(s, 702, bx - 20, FLOOR, bz + 10, 12, K.B_BOARDS); await cmd(s, 120, bx - 15, F1, bz + 12, 0, -5000); await run(s, 3, 0); await stick(s, 200, L2, 0, -60); await stick(s, 2, 0); r.floor = [await row(bx - 15, FLOOR, bz + 12, 0, 8), await row(bx - 15, F1, bz + 12, 0, 8)];
    r.viol = (await tk(s, 0)).viol; end(g); return r;
  };
  const r = await story(CART);
  check(/^\.*0\.*$/.test(r.one), 'one press lays one belt into the ground one points at (' + r.one + ')');
  check(r.ver0 < 200 && r.ver1 >= 200 && r.ver1 % 100 === r.ver0 % 100, 'the first belt marks the world: ' + r.ver0 + ' becomes ' + r.ver1);
  check(/^\.*0{6,}\.*$/.test(r.walk), 'held and walking the line goes on without a gap (' + r.walk + ', ' + r.walked + ' blocks walked)');
  check(r.follows, 'a turn with the button held makes a corner, and the line leads through it (' + JSON.stringify(r.corner) + ')');
  check(/^0+\.{4}0{4}\.$/.test(r.step[0].replace(/^\.+/, '')) && /0{4}/.test(r.step[1]), 'up a step, over it, down again, and up to the crate (' + r.step + ')');
  check(r.turned === 1 && r.same, 'a belt one points at turns the way one looks, for nothing (' + r.turned + ')');
  check(/^\.+$/.test(r.floor[0]) && /0{2,}/.test(r.floor[1]), 'on a floor that is no ground the belts lie on top (' + r.floor + ')');
  check(r.viol === 0, 'nobody stood inside a block');
  // a pad without sticks: B lays, UP walks; and the one line of help comes with the first belt and the first spout in the hand
  { const g = await S.fresh(CART), { s, bx, bz } = g; await cmd(s, 702, bx - 20, FLOOR, bz - 20, 41, K.B_TURF); await S.give(s, 0, BELT, 50); await S.give(s, 1, SPOUT, 1); await cmd(s, 6, 0); await cmd(s, 710); await run(s, 70, 0); const h1 = (await cmd(s, 704))[6]; await cmd(s, 6, 1); await run(s, 900, 0); const seen = (await cmd(s, 704))[7]; await cmd(s, 6, 0);
    await cmd(s, 120, bx, F1, bz, 0, -5000); await run(s, 3, 0); await run(s, 90, bit(5) | bit(2)); await run(s, 2, 0); let n = 0; for (let k = 0; k < 14; k++) n += (await cmd(s, 14, bx, FLOOR, bz + k, 0))[0] === BELT ? 1 : 0; const gs = (await cmd(s, 715))[0];
    check(gs === 0 && n >= 6, 'on a pad without sticks B lays and UP walks: ' + n + ' belts'); check(h1 === K.H_BELT && ((seen >> (K.H_SPOUT - 32)) & 1) === 1, 'one line of help the first time a belt, and a spout, is in the hand (' + h1 + ')'); end(g); }
  const c = await story(mutate(CART, '    if (is_belt(vox_get(be_x, be_y, be_z))) { vox_set(be_x, be_y, be_z, B_BELT + q); }\n', '')); control(!c.follows, 'a corner whose last piece still leads straight on');
}

// ================================================================ riding
async function ridingSection() {
  section('riding');
  const ride = async (src) => {
    const g = await S.fresh(src), { s, bx, bz } = g, r = {}; await cmd(s, 617);
    // you: along +x for 120 ticks, then round a corner
    await belt(s, bx - 8, bz, 1, 14); await belt(s, bx + 6, bz, 0, 6); await stand(s, bx - 7, bz); const a = await me(s); await run(s, 120, 0); const b = await me(s); r.speed = (b[0] - a[0]) / 256 / 2; await run(s, 480, 0); const c = await me(s); r.round = [(c[0] >> 8) - bx, (c[2] >> 8) - bz];
    // against a wall it pushes and nothing is entered; with the careful button one is not carried over an edge
    r.viol = (await tk(s, 0)).viol;
    // a creature that stands still
    await cmd(s, 33); await belt(s, bx - 8, bz - 6, 1, 14); await cmd(s, 22, K.K_TOLL, bx - 7, F1, bz - 6); await run(s, 4, 0); const q = await cmd(s, 23); await run(s, 120, 0); const w = await cmd(s, 23); r.creature = (w[1] - q[1]) / 256 / 2; await cmd(s, 33);
    // what you let go of over a belt: a good from the moment it lies there, 24 ticks a block
    await stand(s, bx, bz - 10); await belt(s, bx - 8, bz + 8, 1, 10); await cmd(s, 709, K.I_SILK, 7, bx - 8, FLOOR + 2, bz + 8); let first = null, last = null, t = 0;
    for (; t < 400; t++) { await run(s, 1, 0); const l = (await goods(s)).find((x) => x.id === K.I_SILK); if (l && first === null) first = [t, l.x]; if (l && l.x === bx - 2 && last === null) last = [t, l.x]; if (last) break; }          // (the count itself takes a tick, so every pass is two)
    r.good = last ? [(last[0] - first[0]) * 2 / (last[1] - first[1]), last[1] - first[1]] : null; await run(s, 200, 0); r.rests = (await goods(s)).filter((x) => x.id === K.I_SILK).map((x) => [x.x - bx, x.y - FLOOR, x.n]);
    // USE takes it off
    await stand(s, bx + 1, bz + 7); const u = await cmd(s, 703, bx + 1, FLOOR, bz + 8); r.use = [u[0], (await cmd(s, 14, 0, 0, 0, K.I_SILK))[1], (await goods(s)).length];
    // a bundle on a belt gives its stacks to it
    await stand(s, bx + 10, bz - 10); await cmd(s, 609, K.I_TIN, 40, bx - 8, F1, bz + 8); await cmd(s, 609, K.I_RESIN, 9, bx - 8, F1, bz + 8); await run(s, 500, 0); r.bundle = (await goods(s)).map((x) => [x.id, x.n, x.x - bx]).sort(); r.total = show(await countHere(s), IDS);
    // up a block, over, and down
    await belt(s, bx - 10, bz - 10, 1, 4); await belt(s, bx - 6, bz - 10, 1, 4, F1); await belt(s, bx - 2, bz - 10, 1, 4); await cmd(s, 709, K.I_SHARD, 3, bx - 10, FLOOR + 2, bz - 10); const ys = new Set(); let far = -99; for (let i = 0; i < 170; i++) { await run(s, 2, 0); const l = (await goods(s)).find((x) => x.id === K.I_SHARD); if (l) { ys.add((l.x - bx) + ':' + (l.y - FLOOR)); far = Math.max(far, l.x - bx); } }
    r.steps = [far, ys.has('-5:2'), ys.has('0:1')]; end(g); return r;
  };
  const r = await ride(CART);
  check(Math.abs(r.speed - 2.5) < 0.03, 'a belt carries you ' + r.speed.toFixed(3) + ' blocks a second');
  check(r.round[0] === 6 && r.round[1] >= 5, 'round the corner and off its end (' + r.round + ')'); check(r.viol === 0, 'nobody was carried into a block');
  check(Math.abs(r.creature - 2.5) < 0.05, 'a creature goes with it (' + r.creature.toFixed(3) + ' blocks a second)');
  check(r.good && Math.abs(r.good[0] - 24) <= 1, 'what you let go of rides ' + (r.good && r.good[1]) + ' blocks, ' + (r.good && r.good[0].toFixed(1)) + ' ticks each');
  check(JSON.stringify(r.rests) === '[[1,1,7]]', 'and waits on the last belt (' + JSON.stringify(r.rests) + ')'); check(r.use.join() === '1,7,0', 'USE takes it off (' + r.use + ')');
  check(r.bundle.length === 2 && r.bundle.some((x) => x[0] === K.I_TIN && x[1] === 40) && r.bundle.some((x) => x[0] === K.I_RESIN && x[1] === 9), 'a bundle gives its stacks to the belt under it (' + JSON.stringify(r.bundle) + ', ' + r.total + ')');
  check(r.steps.join() === '1,true,true', 'up one block, over it and down again (' + r.steps + ')');
  const c = await ride(mutate(CART, 'body_vel(b, sdx(q) * BE_V, y, sdz(q) * BE_V);', 'body_vel(b, sdx(q) * 100, y, sdz(q) * 100);')); control(Math.abs(c.speed - 2.5) > 0.3, 'a body that rides slower than the slats (' + c.speed.toFixed(2) + ')');
}

// ================================================================ lines
async function lineSection() {
  section('line');
  // crate, spout, ten belts, crate
  const plain = async (src, o) => {
    const g = await S.fresh(src), { s, bx, bz } = g; o = o || {}; await crate(s, bx - 6, bz + 4, [K.I_BRONZE, 50], [K.I_RESIN, 33]); await spout(s, bx - 5, bz + 4); await belt(s, bx - 4, bz + 4, 1, 10); await crate(s, bx + 6, bz + 4, ...(o.full ? Array.from({ length: 16 }, (_, i) => [i === 0 ? K.I_BRONZE : 150 + i, i === 0 ? 42 : 50]) : []));
    const want = await countHere(s); await run(s, o.ticks || 900, 0); const r = { from: await held(s, bx - 6, bz + 4), to: await held(s, bx + 6, bz + 4), on: await goods(s), now: await countHere(s), want }; r.same = same(r.now, want, [...IDS, ...Array.from({ length: 16 }, (_, i) => 150 + i)]); r.g = g; return r;
  };
  const a = await plain(CART); check(a.same && many(a.to) === 83 && many(a.from) === 0 && a.on.length === 0, 'crate to crate: all ' + many(a.to) + ' pieces arrive (' + show(a.now, IDS) + ')'); end(a.g);
  // a full crate at the end: what has room goes in, the line stands, nothing falls anywhere; once there is room it goes on
  const b = await plain(CART, { full: true, ticks: 1200 }); const { s, bx, bz } = b.g; const stood = b.on.map((x) => x.x - bx).sort((p, q) => p - q), loads = Math.ceil(50 / K.BE_LOAD) + Math.ceil(33 / K.BE_LOAD);
  check(b.same && b.to.find((x) => x[0] === K.I_BRONZE)[1] === 50 && stood.length === loads && stood.every((x, i) => x === 6 - loads + i), 'a full crate at the end: 8 more go in, then the belts stand, ' + loads + ' goods one behind the other up to the crate (' + stood + ')');
  const moved = JSON.stringify(b.on); await run(s, 200, 0); check(JSON.stringify(await goods(s)) === moved, 'and nothing moves'); 
  await cmd(s, 617); await S.give(s, 5, 0, 0); await cmd(s, 601, bx + 6, F1, bz + 4); for (let i = 1; i < 16; i++) { await cmd(s, 602, i, 0); } const open = JSON.stringify((await goods(s)).map((x) => [x.id, x.n, x.x]).sort()); await run(s, 300, 0); const still = JSON.stringify((await goods(s)).map((x) => [x.id, x.n, x.x]).sort()); await cmd(s, 603); await run(s, 700, 0);
  check(open === still, 'while the crate is open the belts at it stand'); check((await goods(s)).length === 0 && same(await countHere(s), b.want, IDS), 'it is emptied and shut, and the line goes on to its end (' + show(await countHere(s), IDS) + ')');
  // a cache nobody has opened is nobody's crate: the belt stands before it, a spout takes nothing out of it
  await cmd(s, 16, bx - 2, F1, bz - 4, K.B_CRATE); await belt(s, bx - 6, bz - 4, 1, 4); await cmd(s, 709, K.I_SHARD, 5, bx - 6, FLOOR + 2, bz - 4); await spout(s, bx - 1, bz - 4); await belt(s, bx, bz - 4, 1, 3); await run(s, 400, 0);
  const c = await goods(s); check(c.length === 1 && c[0].x === bx - 3 && (await S.landOf(s, 30)).every((t) => t.x !== bx - 2 || t.z !== bz - 4), 'a crate of the land that nobody has opened takes nothing and gives nothing (' + JSON.stringify(c) + ')'); end(b.g);
  // a belt into a spout: into the crate beside it, and where there is none on to the next belt; two belts that meet; a loop
  { const g = await S.fresh(CART), t = g.s, x = g.bx, z = g.bz; await belt(t, x - 8, z, 1, 4); await spout(t, x - 4, z); await belt(t, x - 3, z, 1, 4); await spout(t, x + 1, z); await crate(t, x + 1, z + 1); await cmd(t, 709, K.I_TIN, 11, x - 8, FLOOR + 2, z); await run(t, 40, 0); await belt(t, x - 6, z - 3, 0, 3); await cmd(t, 709, K.I_SILK, 6, x - 6, FLOOR + 2, z - 3); await run(t, 60, 0); await cmd(t, 709, K.I_SILK, 6, x - 6, FLOOR + 2, z - 3); await run(t, 500, 0);
    check(many(await held(t, x + 1, z + 1)) === 23 && (await goods(t)).length === 0, 'two belts that meet, through a spout on to the next belt, and through a spout into the crate beside it (' + JSON.stringify(await held(t, x + 1, z + 1)) + ')');
    for (let q = 0; q < 4; q++) await belt(t, x + [4, 4, 9, 9][q], z + [-9, -4, -4, -9][q], q, 5); for (const [dx, dz] of [[4, -9], [9, -4], [6, -4]]) await cmd(t, 709, K.I_RESIN, 2, x + dx, FLOOR + 2, z + dz), await run(t, 30, 0); await run(t, 700, 0); const l = await goods(t); check(l.length === 3 && l.every((q) => q.n === 2), 'three goods go round a ring and never meet (' + JSON.stringify(l.map((q) => [q.x - x, q.z - z])) + ')'); end(g); }
  // kilns: a belt brings what it bakes and what it burns, a spout takes out what is finished, and it goes into a crate
  for (const [name, raw, out, n] of [['BRONZE', [[K.I_COPPER, 12], [K.I_TIN, 4]], K.I_BRONZE, 8], ['BRICKS', [[K.I_CLAY, 8]], K.B_BRICKS, 8]]) {
    const g = await S.fresh(CART), t = g.s, x = g.bx, z = g.bz; await S.give(t, 0, K.B_KILN, 1); await S.put(t, K.B_KILN, x, z + 4); await S.give(t, 0, K.I_KINDLING, 1); await S.give(t, 1, K.B_WOOD, 1); await stand(t, x, z + 2); await cmd(t, 622, x, F1, z + 4, K.B_KILN);
    await crate(t, x - 8, z + 4, ...raw, [K.B_BOARDS, 6]); await spout(t, x - 7, z + 4); await belt(t, x - 6, z + 4, 1, 6); await spout(t, x + 1, z + 4); await belt(t, x + 2, z + 4, 1, 4); await crate(t, x + 6, z + 4); await S.give(t, 0, 0, 0); await S.give(t, 1, 0, 0);
    await run(t, 9200, 0); await cmd(t, 617); const got = await held(t, x + 6, z + 4), c2 = await countHere(t); const had = (await cmd(t, 14, 0, 0, 0, out))[1]; check(got.length === 1 && got[0][0] === out && got[0][1] === n && had === 0 && (c2[K.I_COPPER] || 0) + (c2[K.I_TIN] || 0) + (c2[K.I_CLAY] || 0) === 0, 'a kiln fed by a belt makes ' + n + ' ' + name + ', a spout sends them into a crate, and none comes to you (' + JSON.stringify(got) + ')'); end(g);
  }
  const wrong = [
    ['a spout that leaves in the crate what it pours out', 'let n = min(v >> 8, most) << 8; cs_set(e, k, v - n);', 'let n = min(v >> 8, most) << 8; if (k > 0) { cs_set(e, k, v - n); }', {}],
    ['a crate that says it took all when it was full', '    if (left == 0 || hole < 0) { return left; }', '    if (left == 0 || hole < 0) { return 0; }', { full: true, ticks: 900 }],
  ];
  for (const [name, x, y, o] of wrong) { const q = await plain(mutate(CART, x, y), o); control(!q.same, name + ' (' + show(q.now, IDS) + ' of ' + show(q.want, IDS) + ')'); end(q.g); }
}

// ================================================================ loose sand
async function sandSection() {
  section('sand');
  const play = async (src) => {
    const g = await S.fresh(src), { s, bx, bz } = g, r = {}; const get = async (x, y, z) => (await cmd(s, 14, x, y, z, 0))[0];
    await belt(s, bx - 6, bz, 1, 8); await crate(s, bx + 2, bz); for (let k = 0; k < 6; k++) await cmd(s, 16, bx - 6, F1 + k, bz, K.B_SAND); await cmd(s, 18, bx - 6, F1, bz); let blocks = 9; for (let i = 0; i < 60; i++) { await run(s, 20, 0); blocks = 0; for (let k = 0; k < 7; k++) blocks += (await get(bx - 6, F1 + k, bz)) === K.B_SAND ? 1 : 0; if (!blocks) break; } await run(s, 300, 0);
    r.crate = await held(s, bx + 2, bz); r.left = blocks;
    await belt(s, bx - 6, bz + 5, 1, 5); for (let y = F1 - 1; y > F1 - 4; y--) for (let dz = -1; dz < 2; dz++) await cmd(s, 16, bx - 1, y, bz + 5 + dz, y === F1 - 3 ? K.B_BOARDS : 0); await cmd(s, 16, bx - 6, F1, bz + 5, K.B_SAND); await cmd(s, 18, bx - 6, F1, bz + 5); await run(s, 300, 0); r.poured = [await get(bx - 1, F1 - 2, bz + 5), (await goods(s)).length]; end(g); return r;
  };
  const r = await play(CART); check(r.left === 0 && JSON.stringify(r.crate) === '[[' + K.B_SAND + ',6]]', 'a pillar of six blocks of sand over a belt rides into the crate (' + JSON.stringify(r) + ')'); check(r.poured.join() === K.B_SAND + ',0', 'at an open end it pours off and lies below as a block (' + r.poured + ')');
  const c = await play(mutate(CART, ' || be_sand(x, y, z, id)', '')); control(!c.crate || !c.crate.length, 'sand that lies on a belt like on any block');
}

// ================================================================ wreck
async function wreckSection() {
  section('wreck');
  const play = async (src, how) => {
    const g = await S.fresh(src), { s, bx, bz } = g; await crate(s, bx - 6, bz + 4, [K.I_BRONZE, 50], [K.I_RESIN, 50], [K.I_TIN, 50]); await belt(s, bx - 4, bz + 4, 1, 9); await crate(s, bx + 5, bz + 4); await S.settle(s); const want = await countHere(s); await spout(s, bx - 5, bz + 4); await run(s, 420, 0);          // (the land holds the full crate, and the line begins after that)
    await stand(s, bx, bz - 9);
    if (how === 'dig') { for (let k = 0; k < 9; k += 2) await cmd(s, 604, bx - 4 + k, FLOOR, bz + 4); for (let k = 0; k < 9; k++) await cmd(s, 16, bx - 4 + k, FLOOR - 2, bz + 4, K.B_BOARDS); }
    if (how === 'bury') { for (let k = 0; k < 9; k += 2) await cmd(s, 16, bx - 4 + k, F1, bz + 4, K.B_SLATE); }
    if (how === 'spout') { await cmd(s, 604, bx - 5, F1, bz + 4); }
    if (how === 'crate') { await cmd(s, 601, bx + 5, F1, bz + 4); for (let i = 0; i < 16; i++) await cmd(s, 602, i, 0); await cmd(s, 603); await cmd(s, 604, bx + 5, F1, bz + 4); }
    if (how === 'keg') { await cmd(s, 610, bx + 3, F1, bz + 4); await run(s, 20, 0); await cmd(s, 610, bx - 5, F1, bz + 4); await cmd(s, 617); }
    await run(s, 500, 0); await cmd(s, 617); const r = { want }; r.now = await countHere(s); r.things = (await S.landOf(s, 53)).length; await S.settle(s); r.after = await countHere(s); r.on = (await goods(s)).map((x) => [x.x - bx, x.y - FLOOR]); r.same = same(r.now, want, IDS) && same(r.after, want, IDS); r.g = g; return r;
  };
  for (const how of ['dig', 'bury', 'spout', 'crate', 'keg']) { const r = await play(CART, how); check(r.same && (how !== 'spout' || r.things === 0), { dig: 'every second belt dug away under its goods', bury: 'blocks set on the goods', spout: 'the spout dug away', crate: 'the crate at the end broken', keg: 'two kegs in the line' }[how] + ': nothing is lost (' + show(r.now, IDS) + ', ' + JSON.stringify(r.on) + ')'); end(r.g); }
  const g = await S.fresh(CART), { s, bx, bz } = g; await belt(s, bx, bz + 3, 1, 1); await cmd(s, 709, K.I_SILK, 4, bx, FLOOR + 2, bz + 3); await run(s, 60, 0); await cmd(s, 604, bx, FLOOR, bz + 3); await cmd(s, 16, bx, FLOOR, bz + 3, K.B_BOARDS); await run(s, 60, 0); await stand(s, bx, bz + 3); await run(s, 20, 0); check((await cmd(s, 14, 0, 0, 0, K.I_SILK))[1] === 4, 'what lies on the ground where a belt was is picked up like any heap'); end(g);
  const d = await play(mutate(CART, '    if (w >= 0) { return wk_home(w); }', ''), 'keg'); control(!d.same, 'a keg that does not ask what the belts hold of a crate (' + show(d.now, IDS) + ' of ' + show(d.want, IDS) + ')'); end(d.g);
}

// ================================================================ what is refused, and what waits
async function limitsSection() {
  section('limits');
  const line = async (s, bx, bz) => { await crate(s, bx - 6, bz + 4, [K.I_BRONZE, 50], [K.I_RESIN, 33]); await spout(s, bx - 5, bz + 4); await belt(s, bx - 4, bz + 4, 1, 9); await crate(s, bx + 5, bz + 4); };
  // 64 things on the piece of land the line crosses: a spout is refused with a sentence and nothing is taken; the goods ride on, and stay in the block
  { const g = await S.fresh(CART), { s, host, bx, bz } = g; await line(s, bx, bz); const wantIt = await countHere(s), px = bx >> 4 << 4, pz = (bz + 4) >> 4 << 4; for (let i = 0; i < 64; i++) await cmd(s, 615, 200, px + (i & 15), 1, pz + (i >> 4), i); await S.give(s, 0, SPOUT, 2); let x = px + 2; const r = await S.put(s, SPOUT, x, bz + 1);
    const has = (await cmd(s, 14, 0, 0, 0, SPOUT))[1]; check(!r.ok && r.msg === K.M_LAND_FULL && has === 2 && r.v === 0, 'a spout where the land holds 64 things already is refused with a sentence, and nothing is taken (' + JSON.stringify(r) + ')'); await S.give(s, 0, 0, 0);
    await run(s, 250, 0); await S.settle(s); await run(s, 600, 0); await S.settle(s); const c = await countHere(s); check(same(c, wantIt, IDS) && many(await held(s, bx + 5, bz + 4)) === 83, 'the line runs through the full piece to its end (' + show(c, IDS) + ')'); end(g); void host; }
  // all entries in use (by land far away that has not come back): the spout gives nothing out; then it goes on
  { const g = await S.fresh(CART), { s, bx, bz } = g; await line(s, bx, bz); await run(s, 100, 0); const wantIt = await countHere(s); await cmd(s, 708, K.WK_N - (await workOf(s)).length, bx + 4000, bz); await run(s, 600, 0); const a = await countHere(s), from = many(await held(s, bx - 6, bz + 4)); await cmd(s, 711, bx + 3000); await run(s, 900, 0); const b = await countHere(s), to = many(await held(s, bx + 5, bz + 4));
    check(same(a, wantIt, IDS) && from > 40 && same(b, wantIt, IDS) && to === 83, 'with every entry in use the spout waits (' + from + ' stay in the crate), and goes on when there is room again (' + to + ' arrive)'); end(g); }
  // land that cannot be stored: the line works in it, all of it stays in the block, and after a battery that dies all of it is there
  { const g = await S.fresh(CART); let { s } = g; const { host, bx, bz } = g, nx = (bx >> 9) + 1, rz = bz >> 9, x = nx * 512 + 20; await S.settle(s); await S.kill(s, host); const world = /reg:(-?\d+):/.exec([...host.be.m.keys()].find((k) => /reg:/.test(k)))[1];
    for (const c of ['a', 'b']) host.be.m.set('h:reg:' + world + ':' + nx + ':' + rz + ':' + c, { world, rx: nx, rz, counter: 1, crc: 1, bytes: new Uint8Array(40) });
    s = await S.boot(host); await S.toPlay(s); await S.floor(s, x - 12, bz - 12, 24, 24); await S.go(s, x, F1, bz); await S.floor(s, x - 12, bz - 12, 24, 24); await S.go(s, x, F1, bz); await line(s, x, bz); const wantIt = await countHere(s); await run(s, 300, 0); await S.settle(s); const mid = (await goods(s)).length; await S.kill(s, host);
    s = await S.boot(host); await S.toPlay(s); await S.floor(s, x - 12, bz - 12, 24, 24); await S.go(s, x, F1, bz); await S.settle(s); const c = await countHere(s); check(same(c, wantIt, IDS), 'in land whose file is damaged the line works, and when the battery dies everything is in the block (' + show(c, IDS) + ', ' + mid + ' on the belts)');
    // more entries than such land may begin: those that are there come back all the same
    const pic = S.copyOf(host), many100 = async (src) => { const h = S.hostFrom(pic), t = await S.boot(h, src); await S.toPlay(t); await S.go(t, x, F1, bz); await cmd(t, 714, 110, x - 60, bz + 60, K.I_DOWN); await S.save(t); await S.kill(t, h); const u = await S.boot(h, src); await S.toPlay(u); await run(u, 60, 0); const n = (await workOf(u)).filter((r) => r.kind === 54 && r.st.length).length; await S.kill(u, h); return n; };
    const n = await many100(CART); check(n === 110, 'a hundred and ten entries of land that cannot be stored all come back from the block (' + n + ')');
    const n2 = await many100(mutate(CART, 'let e = wk_make(get32(a, p), get32(a, p + 1)', 'let e = wk_take(get32(a, p), get32(a, p + 1)')); control(n2 < 110, 'a load that refuses entries because their land is damaged (' + n2 + ')'); }
}

// ================================================================ what finds no room stays where it is
const PLAIN = [K.I_RESIN, K.I_TIN, K.I_COPPER, K.I_BRONZE, K.I_SILK, K.I_SHARD, K.I_CLAY];
async function restsSection() {
  section('rests');
  // a crate beside a spout in the middle of a line has room for five; the satchel has room for five of what lies on a belt; eleven blocks and more come over a good; a kiln that has a stack of clay but for a few is brought more
  const play = async (src) => {
    const g = await S.fresh(src), { s, bx, bz } = g, r = {}, want = {}, drop = async (id, n, x, z) => { want[id] = (want[id] || 0) + n; await cmd(s, 709, id, n, x, FLOOR + 2, z); await run(s, 40, 0); };
    await crate(s, bx - 4, bz - 7, ...Array.from({ length: 16 }, (_, i) => [i === 0 ? K.I_TIN : 150 + i, i === 0 ? 45 : 50])); await spout(s, bx - 4, bz - 8); await belt(s, bx - 7, bz - 8, 1, 3);
    await S.give(s, 0, K.B_KILN, 1); await S.put(s, K.B_KILN, bx + 2, bz + 6); await crate(s, bx - 5, bz + 6, [K.I_CLAY, 50]); await belt(s, bx - 3, bz + 6, 1, 5); await drop(K.I_CLAY, 7, bx - 1, bz + 6); await run(s, 120, 0);
    await belt(s, bx - 6, bz + 2, 1, 2); await drop(K.I_SILK, 9, bx - 6, bz + 2); await drop(K.I_TIN, 15, bx - 7, bz - 8); await belt(s, bx - 6, bz - 2, 1, 1); await drop(K.I_RESIN, 15, bx - 6, bz - 2); await run(s, 60, 0); await spout(s, bx - 4, bz + 6); want[K.I_TIN] += 45; want[K.I_CLAY] += 50;
    for (let k = 0; k < 13; k++) await cmd(s, 16, bx - 5, F1 + k, bz + 2, K.B_SLATE); await run(s, 300, 0);
    const on = async (id) => (await goods(s)).filter((x) => x.id === id).map((x) => x.n).join(); r.spout = [await on(K.I_TIN), (await held(s, bx - 4, bz - 7)).find((x) => x[0] === K.I_TIN)[1]]; r.deep = await on(K.I_SILK); await run(s, 500, 0);
    const k = (await workOf(s)).find((x) => x.kind === 54); r.kiln = [k ? many(k.st) : 0, await on(K.I_CLAY)];
    for (let i = 0; i < 23; i++) await S.give(s, i, 170 + i, 50); await S.give(s, 23, K.I_RESIN, 45); await stand(s, bx - 6, bz - 3); const u = await cmd(s, 703, bx - 6, FLOOR, bz - 2); r.hand = [u[0], u[1] === K.M_FULL, (await cmd(s, 14, 0, 0, 0, K.I_RESIN))[1], await on(K.I_RESIN)];
    for (let y = 12; y >= 0; y--) await cmd(s, 16, bx - 5, F1 + y, bz + 2, 0); await run(s, 60, 0); r.up = await on(K.I_SILK); const now = await countHere(s); now[K.I_RESIN] -= 45; r.now = show(now, PLAIN); r.same = same(now, want, PLAIN); r.want = show(want, PLAIN); end(g); return r;
  };
  const r = await play(CART);
  check(r.spout.join() === '10,50', 'a spout in the line, and room for five in the crate beside it: five go in, ten stay on the belt (' + r.spout + ')'); check(r.deep === '9' && r.up === '9', 'a good under thirteen blocks lies there until one digs for it (' + r.deep + ', ' + r.up + ')');
  check(r.kiln.join() === '50,2,5', 'a kiln that is brought 15 and has room for 13 fills its stack, and the rest waits before it (' + r.kiln + ')'); check(r.hand.join() === '0,true,50,10' || r.hand.join() === '1,true,50,10', 'USE with room for five: five come, ten stay on the belt, and a sentence says so (' + r.hand + ')'); check(r.same, 'and nothing is lost anywhere (' + r.now + ' of ' + r.want + ')');
  // the line ends 50 blocks east of you, in a piece of land whose middle is more than 56 away: what the land keeps there has not come into work, and the belts bring more of it
  const far = async (src) => {
    const g = await S.fresh(src), { s, bx, bz } = g, X = ((bx + 90) >> 4) << 4, Z = ((bz >> 4) << 4) + 2; await S.floor(s, X - 12, Z - 6, 24, 24); await S.go(s, X - 3, F1, Z + 6); await S.floor(s, X - 12, Z - 6, 24, 24); await S.floor(s, X - 57, Z, 12, 12); await S.go(s, X - 3, F1, Z + 6);
    await S.give(s, 0, K.B_KILN, 1); await S.put(s, K.B_KILN, X, Z); await crate(s, X - 7, Z, [K.I_COPPER, 30]); await belt(s, X - 5, Z, 1, 5); await cmd(s, 709, K.I_COPPER, 20, X - 3, FLOOR + 2, Z); await run(s, 60, 0);          // (the kiln has 20, the crate 30 more, and no spout yet)
    await crate(s, X - 7, Z + 4, [K.I_SILK, 30]); await belt(s, X - 5, Z + 4, 1, 9); for (let k = 0; k < 2; k++) { await belt(s, X + 11, Z + 8 + 2 * k, 1, 1); await cmd(s, 709, K.I_SHARD, 7, X + 11, FLOOR + 2, Z + 8 + 2 * k); await run(s, 30, 0); } await run(s, 200, 0); await S.settle(s);
    const want = await countHere(s), from = X - 50; for (let i = 0; i < 90; i++) { s.cmd(120, X - 95, F1, Z + 5, 0, 0); await tk(s, 0); } await S.floor(s, X - 101, Z, 12, 12); await cmd(s, 120, X - 95, F1, Z + 5, 0, 0); await S.settle(s); const left = (await workOf(s)).length;
    await S.floor(s, from - 6, Z, 12, 12); await cmd(s, 120, from, F1, Z + 5, 0, 0); await run(s, 40, 0); const asleep = (await workOf(s)).length; await spout(s, X - 6, Z); await spout(s, X - 6, Z + 4); await run(s, 420, 0); const mid = (await workOf(s)).length; await cmd(s, 617); await S.go(s, X - 3, F1, Z + 6); await S.settle(s); const now = await countHere(s); const k = (await workOf(s)).find((x) => x.kind === 54) || { st: [] }; end(g);
    return { ok: same(now, want, PLAIN) && left === 0 && asleep === 0 && mid > 2, left, asleep, mid, kiln: many(k.st), now: show(now, PLAIN), want: show(want, PLAIN) };
  };
  const f = await far(CART); check(f.ok && f.kiln === 50, 'a kiln and a tray at the edge of what runs, asleep in the land: what the belts bring comes to what is there (' + JSON.stringify(f) + ')');
  // one comes back from far away: the blocks of a piece of land are there some ticks before its things, and the belts begin at once
  const back = async (src) => {
    const g = await S.fresh(src), { s, bx, bz } = g, X = ((bx + 24) >> 4) << 4, Z = (bz >> 4) << 4, LANES = [...Array(15).keys()]; for (let k = 0; k < 2; k++) { await S.floor(s, X - 12, Z - 1, 24, 24); await S.go(s, X - 6, F1, Z + 19); }
    for (const z of LANES) await belt(s, X - 4, Z + z, 1, z < 9 ? 8 : 4); for (const z of LANES.slice(9)) await kiln(s, X, Z + z); await belt(s, X + 9, Z + 7, 1, 1); await cmd(s, 718, X + 9, F1, Z + 7, K.I_RESIN, 9); const want = { [K.I_RESIN]: 9, [K.I_COPPER]: 0, [K.I_SILK]: 0 }, bad = [];
    for (let i = 0; i < 4 && bad.length < 2; i++) {          // (fifteen lines, whose goods stand at the border of the next piece of land when one leaves, and ask for its first cell at fifteen different ticks)
      for (let k = 0; k < 2; k++) await S.settle(s); await cmd(s, 617); for (const z of LANES) { const id = z < 9 ? K.I_SILK : K.I_COPPER; if ((await cmd(s, 718, X - 2, F1, Z + z, id, 7))[0]) want[id] += 7; }
      for (let k = 0; k < 900 && (k < 30 || M._ec_vox_info(9) < 120); k++) { s.cmd(120, X + 420, 90, Z, 0, 0); await tk(s, 0); } for (let k = 0; k < 200; k++) { s.cmd(120, X - 4 - 6 * i, F1, Z + 19, 0, 0); await tk(s, 0); } await cmd(s, 617); await S.go(s, X - 6, F1, Z + 19); await run(s, 200, 0); const now = await countHere(s); if (!same(now, want, PLAIN)) bad.push(i + ': ' + show(now, PLAIN)); }
    const now = await countHere(s); end(g); return { ok: bad.length === 0, bad, now: show(now, PLAIN), want: show(want, PLAIN) };
  };
  const b = await back(CART); check(b.ok, 'four times back from far away, goods on their way to a tray and to a kiln whose land is just waking (' + JSON.stringify(b) + ')');
  const wrong = [
    ['a tray that is begun before the things of its land are there', 'e = st_cover(px, pz) ? wk_take(K_GOODS, px, k, pz) : e;', 'e = wk_take(K_GOODS, px, k, pz);', back],
    ['a kiln whose store is begun before the things of its land are there', 'if (e < 0 && st_cover(x, z)) { let t = st_at(K_STOKE', 'if (e < 0) { let t = st_at(K_STOKE', back],
    ['a nearly full kiln that destroys what does not fit', '    return n - m + cs_put(e, id, m);', '    return m <= 0 ? n : cs_put(e, id, m);', play],
    ['a spout in the line that destroys the rest when the crate beside it is full', 'sp_pour(id | (left << 8)); return 0; }\n    return left;', 'sp_pour(id | (left << 8)); return 0; }\n    return left < n ? 0 : left;', play],
    ['a good taken with a nearly full satchel, whose rest is gone', 'if (left < n) { gd_left(i, v, left); sfx_pickup();', 'if (left < n) { gd_left(i, v, 0); sfx_pickup();', play],
    ['a good buried deep that vanishes', '    return n < y + 12 && gd_go(i, x, n, z, 0);', '    if (n < y + 12) { return gd_go(i, x, n, z, 0); } gd_del(i); return true;', play],
    ['what the land holds for a kiln is forgotten when a belt brings more', 'e = wk_take(K_STOKE, x, y, z); if (t != 0) { wk_copy(e, t); }', 'e = wk_take(K_STOKE, x, y, z);', far],
    ['a tray that sleeps in the land is begun anew', 'if (st_at(K_GOODS, px, k, pz) != 0) { continue; } ', '', far],
  ];
  for (const [name, a, b, how] of wrong) { const c = await how(mutate(CART, a, b)); control(how === play ? !c.same : !c.ok, name + ' (' + c.now + ' of ' + c.want + ')'); }
}

// ================================================================ a belt laid under a bundle
async function bundlesSection() {
  section('bundles');
  // 24 bundles lie in the land, each in a lane of its own. One walks each lane with the button held and lays a line through the place where it lies; lane i begins at tick i of the 24 at which bundles are looked at
  const lanes = async (src, every) => {
    const g = await S.fresh(src), { s, bx, bz } = g, L2 = 1 << 12, bad = []; await S.settle(s); const row = (k) => [bx + (k % 8) * 4 - 14, bz + 14 * (k >> 3) - 14];
    for (const z of [bz - 21, bz]) for (const x of [bx - 20, bx]) await cmd(s, 702, x, FLOOR, z, 21, K.B_TURF); await S.give(s, 0, BELT, 50); await cmd(s, 6, 0); await stand(s, bx, bz - 8);
    for (let i = 0; i < 24; i += every) { const [x, z] = row(i); await cmd(s, 609, K.I_TIN, 40, x, F1, z); await cmd(s, 609, K.I_RESIN, 9, x, F1, z); if (i % (6 * every) === 5 * every) await S.settle(s); } await S.settle(s); await cmd(s, 617);
    let want = await countHere(s); const land = (await S.landOf(s, 33)).length; let laid = 0;
    for (let i = 0; i < 24; i += every) {
      const [x, z] = row(i); await S.give(s, 0, BELT, 50); await cmd(s, 120, x, F1, z - 5, 0, -10000); await run(s, 3, 0); while ((await cmd(s, 704))[8] % 24 !== i); await stick(s, 90, L2, 0, -127); await stick(s, 2, 0); await run(s, 50, 0); await cmd(s, 617);
      laid += (await cmd(s, 14, x, FLOOR, z, 0))[0] === BELT ? 1 : 0; const now = await countHere(s); if (!same(now, want, PLAIN)) bad.push(i + ': ' + show(now, [K.I_TIN, K.I_RESIN]) + ' of ' + show(want, [K.I_TIN, K.I_RESIN])); want = now;
    }
    await S.settle(s); const e = await countHere(s); if (!same(e, want, PLAIN)) bad.push('at the end ' + show(e, PLAIN)); end(g); return { bad, laid, land, n: Math.ceil(24 / every) };
  };
  const a = await lanes(CART, 1); check(a.bad.length === 0 && a.laid === a.n && a.land === a.n, a.n + ' bundles of the land, a line of belts laid under each with the button held, at every phase: none is there twice (' + JSON.stringify(a) + ')');
  const c = await lanes(mutate(CART, 'let h: i64 = st_find(ST_BD, ST_F, x, y, z); if (h >= 0) { return h; }', ''), 2); control(c.bad.length > 0, 'a bundle that is in hand already and is taken from the land again (' + c.bad.length + ' of ' + c.n + ': ' + (c.bad[0] || 'nothing') + ')');
}

// ================================================================ kilns
// an ore and what becomes of it: three COPPER and one TIN make two BRONZE, two CLAY two BRICKS, two SAND and one SHARD two GLASS
const ORES = ['copper', 'tin', 'clay', 'shard'];
const ores = (c) => ({ copper: 2 * (c[K.I_COPPER] || 0) + 3 * (c[K.I_BRONZE] || 0), tin: 2 * (c[K.I_TIN] || 0) + (c[K.I_BRONZE] || 0), clay: (c[K.I_CLAY] || 0) + (c[K.B_BRICKS] || 0), shard: 2 * (c[K.I_SHARD] || 0) + (c[K.B_GLASS] || 0) });
const sameOres = (a, b) => ORES.every((k) => a[k] === b[k]);
const kiln = async (s, x, z) => { await S.give(s, 23, K.B_KILN, 1); const r = await S.put(s, K.B_KILN, x, z); await S.give(s, 23, 0, 0); return r; };
const light = async (s, x, z, fuel) => { await S.give(s, 22, K.I_KINDLING, 1); await S.give(s, 21, fuel || K.B_WOOD, 1); await cmd(s, 6, 21); await cmd(s, 622, x, F1, z, K.B_KILN); await S.give(s, 22, 0, 0); await S.give(s, 21, 0, 0); return (await cmd(s, 14, x, F1, z, 0))[0] === K.B_KILN_LIT; };
const given = async (s, x, z) => (await workOf(s)).find((r) => r.kind === 54 && r.x === x && r.z === z) || { step: -1, st: [] };
const until = async (s, x, z) => { const l = (await S.listsOf(s)).find((r) => r.kind === 31 && r.x === x && r.z === z); if (l) return l.t; const t = (await S.landOf(s, 31)).find((r) => r.x === x && r.z === z); return t ? t.w[2] : 0; };          // the hour its fire goes out
const hours = async (s, n, by, save) => { for (let k = 0; k < n; k++) { await cmd(s, 621, by || 700); await run(s, 70, 0); if (save && k % save === save - 1) await cmd(s, 17); } await cmd(s, 617); };          // (the game's clock goes on, and the kiln keeps up with it)
async function kilnsSection() {
  section('kilns');
  for (const seed of process.env.BELTS_SEED ? process.env.BELTS_SEED.split(',').map(Number) : [20270102]) { const r = await kilnRun(CART, +(process.env.BELTS_ROUNDS || (QUICK ? 5 : 30)), seed); check(r.bad.length === 0, 'kilns, seed ' + seed + ': ' + r.stat.acts + ' actions, ' + r.stat.kills + ' kills: every ore is there, or what became of it, once (' + r.bad.slice(0, 4).join(' | ') + ')'); console.log('   ' + seed + ' ' + JSON.stringify(r.stat)); }
  if (process.env.BELTS_SEED) return;          // (these seeds alone)
  const made = (st) => many(st.filter((x) => x[0] === K.I_BRONZE));
  // Four kilns are given ore and fuel by belts. At the moment at which what they were given is on a certain step of its way into the land one is lit, one is dug away, one is blown up; the fourth is lit later, goes out in the
  // night, and is lit again
  const steps = async (src, step) => {
    const g = await S.fresh(src); let { s } = g; const { host, bx, bz } = g, zs = [bz - 9, bz - 1, bz + 3, bz + 7], bad = [], r = {}; host.slotDelay = s.slotDelay = () => 25;
    for (const z of zs) { await kiln(s, bx, z); await crate(s, bx - 5, z, [K.I_COPPER, 12], [K.I_TIN, 4], [K.B_BOARDS, 8]); await spout(s, bx - 4, z); await belt(s, bx - 3, z, 1, 3); } await stand(s, bx + 2, bz + 1);
    const all = async () => { const o = []; for (const z of zs) o.push(await given(s, bx, z)); return o; }; for (let k = 0; k < 60 && !(await all()).every((x) => many(x.st) === 24); k++) await run(s, 20, 0);
    const want = ores(await countHere(s)), look = async (when) => { const c = await countHere(s), o = ores(c); if (!sameOres(o, want)) bad.push(when + ' ' + JSON.stringify(o)); return c; }; r.want = want;
    if (step > 0) { await cmd(s, 17); let more = step === 5 || step === 4; for (let k = 0; k < 2600; k++) { const a = (await all()).map((x) => x.step); if (a.every((x) => x === step)) break; if (more && a.every((x) => x === 6)) { more = false; await cmd(s, 17); } if (k % 300 === 299) await cmd(s, 617); } } r.steps = (await all()).map((x) => x.step).join('');
    const t0 = (await cmd(s, 608))[4]; r.lit = await light(s, bx, zs[1]); await cmd(s, 604, bx, F1, zs[2]); await cmd(s, 610, bx + 1, F1, zs[0]); await cmd(s, 617); await run(s, 130, 0); await look('after the blast'); await S.save(s); await look('a save later'); await hours(s, 13, 700, 4);
    // its fuel: every board it used is 2,400 ticks of fire, no more and no less
    const a = await given(s, bx, zs[1]), used = 8 - many(a.st.filter((x) => x[0] === K.B_BOARDS)), fire = await until(s, bx, zs[1]) - t0 - 1500; r.fuel = [used, Math.round(fire / 240) / 10]; if (used < 2 || Math.abs(fire - used * 2400) > 30) bad.push('fuel'); const c = await look('after four works'); r.bronze = made([...Object.entries(c)].map(([i, n]) => [+i, n]));
    await light(s, bx, zs[3]); await run(s, 300, 0); const b0 = JSON.stringify((await given(s, bx, zs[3])).st); await cmd(s, 621, 30000); await run(s, 130, 0); r.night = (await cmd(s, 14, bx, F1, zs[3], 0))[0] === K.B_KILN && JSON.stringify((await given(s, bx, zs[3])).st) === b0; await look('after the night'); r.again = await light(s, bx, zs[3]); await stand(s, bx + 2, bz + 5); await hours(s, 5, 700, 2);
    await S.settle(s); const e = await look('at the end'), none = [zs[0], zs[2]]; if ([...await workOf(s), ...await S.landOf(s, 54)].some((q) => q.kind === 54 && q.x === bx && none.includes(q.z))) bad.push('what was given to a kiln that is gone is still there'); await S.kill(s, host); host.slotDelay = null; s = await S.boot(host, src); await S.toPlay(s); await S.go(s, bx, F1, bz); const q = ores(await countHere(s)); if (!sameOres(q, want)) bad.push('after the battery died ' + JSON.stringify(q)); r.end = e[K.I_BRONZE] || 0; end({ host }); r.bad = bad; return r;
  };
  const ways = QUICK ? [3, 6, 5] : [0, 1, 3, 6, 5, 4], STEP = { 0: 'changed', 1: 'in a block on its way', 3: 'in the land', 6: 'in the land\'s file', 5: 'left out of a block on its way', 4: 'a copy of the land' };
  for (const k of ways) { const r = await steps(CART, k); check(r.bad.length === 0 && r.lit && r.again && r.night && r.bronze === 8 && r.end > 8, 'what kilns were given, ' + STEP[k] + ': lit, dug away, blown up, lit again after a night: the ore, what became of it, and the fuel (' + JSON.stringify(r) + ')'); }
  // a kiln that burns since long begins its work, the land takes it, nobody is there; a day later a spout is set beside it
  const waits = async (src) => {
    const g = await S.fresh(src), { s, bx, bz } = g, x = bx - 2, z = bz + 6, bad = []; await kiln(s, x, z); await light(s, x, z, K.B_STONE); await crate(s, x - 6, z, [K.I_COPPER, 3], [K.I_TIN, 1]); await belt(s, x - 4, z, 1, 4); await stand(s, bx + 8, bz - 9); await S.settle(s); const busy = (await S.listsOf(s)).filter((r) => r.kind === 31).length, want = ores(await countHere(s));
    const look = async (when) => { const o = ores(await countHere(s)); if (!sameOres(o, want)) bad.push(when + ' ' + JSON.stringify(o)); }; await spout(s, x - 5, z); await run(s, 400, 0); await look('at work'); await S.settle(s); await look('in the land'); await cmd(s, 621, 2000); await run(s, 60, 0); await S.settle(s); await look('finished');
    await spout(s, x + 1, z); await belt(s, x + 2, z, 1, 5); await crate(s, x + 7, z); for (let k = 0; k < 4; k++) { await run(s, 200, 0); await cmd(s, 17); } await look('taken out'); const out = made(await held(s, x + 7, z) || []); end(g); return { bad, busy, out, want };
  };
  const w = await waits(CART); check(w.bad.length === 0 && w.busy === 0 && w.out === 2, 'a kiln at work that sleeps in the land, and a spout that takes its work out later: two BRONZE, once (' + JSON.stringify(w) + ')');
  // the ores of one recipe on one line, in an order that is none
  const mixed = async (src, ...stacks) => { const g = await S.fresh(src), { s, bx, bz } = g, x = bx - 2, z = bz + 4; await kiln(s, x, z); await light(s, x, z, K.B_STONE); await crate(s, x - 7, z, ...stacks); await spout(s, x - 6, z); await belt(s, x - 5, z, 1, 5); await spout(s, x + 1, z); await belt(s, x + 2, z, 1, 4); await crate(s, x + 6, z); const want = ores(await countHere(s)); await run(s, 900, 0); await hours(s, 24, 1801, 9); await run(s, 300, 0); const r = { out: made(await held(s, x + 6, z) || []), same: sameOres(ores(await countHere(s)), want), on: many((await goods(s)).map((q) => [q.id, q.n])) }; end(g); return r; };
  const m1 = await mixed(CART, [K.I_COPPER, 50], [K.I_COPPER, 10], [K.I_TIN, 20], [K.B_BOARDS, 6]), m2 = await mixed(CART, [K.B_BOARDS, 50], [K.I_TIN, 50], [K.I_TIN, 8], [K.I_COPPER, 50], [K.I_COPPER, 10]); check(m1.out === 40 && m1.same && m1.on === 0 && m2.out === 40 && m2.same && m2.on === 0, 'sixty COPPER before the first TIN, and 58 TIN before the first COPPER, on one belt: the kiln works them all up (' + JSON.stringify([m1, m2]) + ')');
  // from crate to kiln to crate, with a kiln that is dug away at work, set and lit again, writes that fail, and a battery that dies at every moment
  const over = async (src, faults, every) => {
    const g = await S.fresh(src), { s, host, bx, bz } = g, z = bz + 3, bad = []; await kiln(s, bx, z); await crate(s, bx - 6, z, [K.B_BOARDS, 9], [K.I_COPPER, 18], [K.I_TIN, 6]); await belt(s, bx - 4, z, 1, 4); await spout(s, bx + 1, z); await belt(s, bx + 2, z, 1, 3); await crate(s, bx + 5, z); await S.settle(s);
    const want = ores(await countHere(s)), pics = S.film(host); faults(host); const step = async (n, still) => { await cmd(s, 621, still ? 0 : 600); await cmd(s, 17); await run(s, n, 0); }; await spout(s, bx - 5, z); await light(s, bx, z); for (let k = 0; k < 5; k++) await step(80, true); for (let k = 0; k < 7; k++) await step(70);
    await cmd(s, 604, bx, F1, z); await step(70); await kiln(s, bx, z); await cmd(s, 601, bx + 5, F1, z); await cmd(s, 602, 0, 0); await cmd(s, 603); await step(60); await light(s, bx, z); for (let k = 0; k < 6; k++) await step(60); await cmd(s, 617); host.be.fails = null; host.bs.refuse = null;
    const live = ores(await countHere(s)); host.be.landed = host.bs.landed = null; await S.settle(s); const fin = await countHere(s); await S.kill(s, host); pics.push(S.copyOf(host)); if (!sameOres(live, want) || !sameOres(ores(fin), want)) bad.push('while it ran: ' + JSON.stringify([live, ores(fin)])); let n = 0;
    for (const q of pics.filter((_, i) => i === pics.length - 1 || i % every === every - 1)) { n++; const h = S.hostFrom(q), t = await S.boot(h, src); await S.toPlay(t); await S.go(t, bx, F1, bz - 6); const a = ores(await countHere(t)); await S.settle(t); const b = ores(await countHere(t)); h.drv.unbind(); if (!sameOres(a, want) || !sameOres(b, want)) bad.push('moment ' + n + ': ' + JSON.stringify([a, b])); if (bad.length > 2) break; }
    return { bad, n, want, bronze: fin[K.I_BRONZE] || 0 };
  };
  const plans = [['every write works', () => {}], ['the first write of the land fails', S.nth(0)], ['the second and the fourth fail', S.nth(1, 3)], ['no land is written for a long while', S.stretch(0, 12)], ['the block is refused three times', S.refused(1, 4)], ['both fail for a while', (h) => { S.stretch(1, 6)(h); S.refused(2, 5)(h); }]]; let moments = 0;
  for (const [name, f] of QUICK ? [plans[0], plans[5]] : plans) { const q = await over(CART, f, QUICK ? 5 : 1); moments += q.n; check(q.bad.length === 0 && q.bronze >= 6, name + ': crate, kiln and crate, the battery dies at ' + q.n + ' moments: every ore is there, or what became of it, once (' + JSON.stringify(q) + ')'); }
  console.log('   ' + moments + ' moments at which the battery died');
  const wrong = [
    ['the step of an entry is read before the kiln uses it, and written over afterwards', '    let k = wk_k[e]; let d = wk_off(e); if (k == K_STOKE && d < WK_RUN) { be_stoke(e); }\n    let s = wk_s[e];', '    let s = wk_s[e]; let k = wk_k[e]; let d = wk_off(e); if (k == K_STOKE && d < WK_RUN) { be_stoke(e); }', () => steps, 5],
    ['a kiln dug away that keeps what the belt gave it', 'if (v >= 0 && !be_kiln_is(v)) { be_spill(e); }', 'if (v >= 0 && !be_kiln_is(v)) { wk_free(e); return; }', () => steps, 3],
    ['a kiln that burns and keeps its fuel', '{ cs_use(e, id, 1); g_f_t[f] += fuel_of(id); f_changed(f); }', '{ g_f_t[f] += fuel_of(id); f_changed(f); }', () => steps, 6],
    ['a spout that takes the work of a kiln, which is not told', 'if (g_f_b[f] == 0) { g_f_a[f] = 0; } f_changed(f); g_stat_made += n;', 'if (g_f_b[f] == 0) { g_f_a[f] = 0; } g_stat_made += n;', () => waits],
    ['a kiln that begins its work and is not told', 'g_f_c[f] = g_time + KILN_TICKS; f_changed(f);\n        }', 'g_f_c[f] = g_time + KILN_TICKS;\n        }', () => waits],
  ];
  for (const [name, a, b, how, p] of wrong) { const c = await how()(mutate(CART, a, b), p); control(c.bad.length > 0, name + ' (' + (c.bad[0] || 'nothing') + ' of ' + JSON.stringify(c.want) + ')'); }
  const c = await mixed(mutate(CART, 'return 1; } n = 15; }', 'return 1; } n = 1; }'), [K.I_COPPER, 50], [K.I_COPPER, 10], [K.I_TIN, 20]); control(c.out === 0 && c.same, 'a kiln that takes one stack of an ore and waits for the other, which stands behind (' + JSON.stringify(c) + ')');
}
// Random play round three kilns: lines of crate, kiln and crate, lit, dug, blown up, set again, hours slept, walks, deaths, the title, kills, writes that fail
async function kilnRun(src, rounds, seed) {
  const R = rng(seed), stat = { acts: 0, kills: 0, lit: 0, filled: 0, emptied: 0, open: 0, dug: 0, blasts: 0, slept: 0, away: 0, walks: 0, deaths: 0, titles: 0, byHand: 0, bundles: 0, worked: 0 }, out = { bad: [], stat }, acts = [];
  S.setLevel(1); const g = await S.fresh(src); let s = g.s; const { host, bx, bz } = g; for (let k = 0; k < 2; k++) { await S.floor(s, bx - 20, bz - 20, 40, 40); await S.go(s, bx, F1, bz); }
  const at = (i) => [bx - 8, bz + [-8, -2, 5][i]], look = (x, z) => cmd(s, 120, x, F1, z, 0, 0), get = async (x, y, z) => (await cmd(s, 14, x, y, z, 0))[0];          // a line: crate, spout at 1, belts 2 to 5, kiln 6, spout 7, belts 8 to 10, crate 11
  const set = async (id, x, z) => { if (await get(x, F1, z) !== 0) return; if (await get(x, FLOOR, z) === 0) await cmd(s, 16, x, FLOOR, z, K.B_BOARDS); if ((await cmd(s, 713, id, 0))[0] > 0) await S.put(s, id, x, z); };
  const mend = async (i) => { const [x, z] = at(i); await look(x + 5, z + 2); for (const [id, k] of [[K.B_CRATE, 0], [SPOUT, 1], [K.B_KILN, 6], [SPOUT, 7], [K.B_CRATE, 11]]) await set(id, x + k, z); await belt(s, x + 2, z, 1, 4); await belt(s, x + 8, z, 1, 3); };
  for (let i = 0; i < 3; i++) await mend(i); for (let i = 0; i < 24; i++) await S.give(s, i, 0, 0); let k0 = 0; for (const [id, n] of [[K.I_CLAY, 50], [K.I_CLAY, 50], [K.I_COPPER, 50], [K.I_COPPER, 40], [K.I_TIN, 50], [K.B_SAND, 50], [K.I_SHARD, 30], [K.B_SLAB, 50]]) await S.give(s, k0++, id, n);
  const satchel = async () => { const e = await cmd(s, 606), l = []; for (let i = 0; i < 24; i++) if (e[2 * i + 1] > 0) l.push([i, e[2 * i]]); return l; }, one = (l) => l[R(l.length)], RAW = [K.I_CLAY, K.I_COPPER, K.I_TIN, K.B_SAND, K.I_SHARD, K.B_SLAB];
  const away = async (X, n) => { for (let k = 0; k < 60; k++) { await look(X, bz); } for (let k = 0; k < 2; k++) { await S.floor(s, X - 7, bz - 7, 14, 14); await look(X, bz); } if (await get(X, FLOOR, bz) !== K.B_BOARDS) throw new Error('no floor there'); await cmd(s, 617); await run(s, n, 0); await S.go(s, bx, F1, bz); };
  const act = async () => {
    const a = R(100), i = R(3), [x, z] = at(i); stat.acts++; acts.push(a + ':' + i); await cmd(s, 617);
    if (a < 15) { await look(x + 6, z + 2); if (await get(x + 6, F1, z) === K.B_KILN && (await cmd(s, 713, K.B_WOOD, K.I_KINDLING))[0] > 1) { stat.lit++; await cmd(s, 622, x + 6, F1, z, K.B_KILN); } for (const [q, id] of await satchel()) if (id === K.I_KINDLING || id === K.B_WOOD) await S.give(s, q, 0, 0); }
    else if (a < 27) { await look(x, z + 2); if ((await cmd(s, 601, x, F1, z))[0] < 0) return; stat.filled++; for (let k = 1 + R(4); k > 0; k--) { const l = (await satchel()).filter((q) => RAW.includes(q[1])); if (l.length) await cmd(s, 602, one(l)[0], 1); } if (R(5) === 0) { stat.open++; await run(s, R(700), 0); } await cmd(s, 603); }
    else if (a < 35) { await look(x + 11, z + 2); if ((await cmd(s, 601, x + 11, F1, z))[0] < 0) return; stat.emptied++; for (let k = 0; k < 6; k++) await cmd(s, 602, k, 0); await cmd(s, 603); }
    else if (a < 41) { await look(x + 6, z + 2); stat.dug++; await cmd(s, 604, x + 6, F1, z); await run(s, R(90), 0); if (R(2)) await set(K.B_KILN, x + 6, z); }
    else if (a < 43) { stat.dug++; await cmd(s, 604, x + (R(2) ? 1 : 7), F1, z); await run(s, R(200), 0); }
    else if (a < 51) await mend(i);
    else if (a < 56) { await look(x + 4, z + 1); for (let k = 2; k < 11; k++) if (k !== 6 && k !== 7 && (await cmd(s, 703, x + k, FLOOR, z))[0]) break; }
    else if (a < 58) { stat.away++; await away(bx + 300 + R(200), 20 + R(200)); }
    else if (a < 61) { stat.walks++; await away(bx + 95, R(600)); }
    else if (a < 69) { await cmd(s, 17); await run(s, R(40), 0); }
    else if (a < 74) { stat.slept++; await cmd(s, 621, 600 + R(9000)); await run(s, R(30), 0); }
    else if (a < 76) { stat.blasts++; await look(x + 6, z + 9); await cmd(s, 610, x + 5 + R(3), F1, z + 1); await run(s, 30, 0); for (let dx = -4; dx < 5; dx++) for (let dz = -4; dz < 5; dz++) if (await get(x + 6 + dx, FLOOR, z + 1 + dz) === 0) await cmd(s, 16, x + 6 + dx, FLOOR, z + 1 + dz, K.B_BOARDS); }
    else if (a < 78) { stat.deaths++; await look(x + 4, z); await cmd(s, 618); await S.untilMode(s, 2, 4000); await run(s, 2, 0); await S.go(s, bx, F1, bz); }
    else if (a < 82) { const l = (await S.landOf(s, 33)).filter((t) => Math.abs(t.x - bx) < 20 && Math.abs(t.z - bz) < 20); if (l.length) { const t = one(l); await cmd(s, 120, t.x, t.y, t.z, 0, 0); await run(s, 8 + R(20), 0); } }
    else if (a < 84) { stat.titles++; if ((await S.untilMode(s, 2, 4000)).mode !== 2) return; await S.press(s, S.BTN.START, 3); await S.press(s, S.BTN.B, 3); await run(s, 1 + R(30), 0); await S.press(s, S.BTN.A, 4); await S.untilMode(s, 2, 4000); }
    else if (a < 87) { await look(x + 6, z + 2); stat.byHand++; await cmd(s, 613, S.recipe(one(['B_BRICKS', 'I_BRONZE', 'B_GLASS']))); }
    else if (a < 91) { const l = await satchel(); if (l.length) { stat.bundles++; await cmd(s, 712, one(l)[0], x + 3, F1, z); await run(s, R(60), 0); if (R(2)) await belt(s, x + 3, z, 1, 1); } }          // (a bundle on a belt)
    else await run(s, 1 + R(1200), 0);
  };
  const audit = async () => {          // all of it in one moment; what falls or flies just then is counted again
    await S.go(s, bx, F1, bz); await run(s, 60, 0); let last = null; for (let k = 0; k < 6; k++) { const c = await countHere(s), o = ores(c); o.slabs = c[K.B_SLAB] || 0; o.made = (c[K.B_BRICKS] || 0) + (c[K.I_BRONZE] || 0) + (c[K.B_GLASS] || 0); if (last && sameOres(last, o)) return o; last = o; await run(s, 30, 0); } return last; };
  await S.save(s); let want = await audit();
  for (let r = 1; r <= rounds && out.bad.length < 3; r++) {
    host.be.fails = null; host.bs.refuse = null; const f = R(6), from = R(4), to = from + 1 + R(10); if (f === 0) host.be.fails = () => (R(6) === 0 ? 1 : 0); if (f === 1 || f === 2) S.stretch(from, to)(host); if (f === 2 || f === 3) S.refused(from, to)(host);
    const slow = [1, 3, 12, 40][R(4)], land = [0, 2, 10, 40][R(4)], killIt = R(4) !== 0; host.slotDelay = s.slotDelay = () => slow; host.be.slow = () => land; S.setKill(killIt ? 1 + R(9000) : null); let killed = false;
    try { for (let i = 0; i < (killIt ? 400 : 14); i++) await act(); } catch (e) { if (e !== S.KILLED) throw e; killed = true; stat.kills++; }
    S.setKill(null); host.be.fails = null; host.bs.refuse = null; host.be.slow = () => 0; host.slotDelay = s.slotDelay = null; if (killed) { await S.kill(s, host); s = await S.boot(host, src); await S.toPlay(s); }
    const now = await audit(); stat.worked = Math.max(stat.worked, now.made); if (!sameOres(now, want) || now.slabs > want.slabs) { out.bad.push('round ' + r + (killed ? ' (killed)' : '') + ': ' + JSON.stringify(want) + ' -> ' + JSON.stringify(now)); if (process.env.VERBOSE) console.log('  .. acts ' + acts.slice(-30).join(' ')); } want = now; if (process.env.VERBOSE) console.log('  . round ' + r + (killed ? ' killed' : '') + ' acts ' + stat.acts + ' bad ' + out.bad.length + ' (' + ((Date.now() - t0) / 1000).toFixed(0) + ' s)');
  }
  end({ host }); return out;
}

// ================================================================ the land sleeps with goods on the belt
async function asleepSection() {
  section('asleep');
  const trip = async (src, how) => {
    const g = await S.fresh(src); let { s } = g; const { host, bx, bz } = g, r = {}; const A = (bx >> 4 << 4) + 16, Z = A + 10, clock = async () => (await cmd(s, 704))[8]; await crate(s, A, bz + 4, [K.I_BRONZE, 50], [K.I_RESIN, 50], [K.I_TIN, 50]); await spout(s, A + 1, bz + 4); await belt(s, A + 2, bz + 4, 1, 8); await crate(s, Z, bz + 4); const wantIt = await countHere(s); await run(s, 400, 0);
    let t0 = await clock(); const at = many(await held(s, Z, bz + 4));
    if (how === 'near') { await off(s, A + 95, bz); await S.settle(s); await S.settle(s); r.work = (await workOf(s)).length; }
    const on = await goods(s); await S.go(s, bx + 400, 40, bz); let near = how === 'near' ? 30 : (await clock()) - t0; r.far = how === 'near' ? (await workOf(s)).length : 0; await run(s, 2500, 0); await cmd(s, 617);
    if (how === 'kill') { await S.save(s); await S.kill(s, host); s = await S.boot(host, src); await S.toPlay(s); }
    t0 = await clock(); await S.go(s, bx, F1, bz); const t = many(await held(s, Z, bz + 4)); near += (await clock()) - t0; r.more = t - at; r.may = (Math.floor(near / 48) + 2) * 10; r.same1 = same(await countHere(s), wantIt, IDS); await run(s, 900, 0); await cmd(s, 617); r.all = many(await held(s, Z, bz + 4)); r.same2 = same(await countHere(s), wantIt, IDS); r.on = on.length; end(g); return r;
  };
  for (const [how, name] of [['far', 'one is somewhere else from one moment to the next'], ['near', 'one walks away: the land takes what is on the belts'], ['kill', 'one is far away and the battery dies']]) {
    const r = await trip(CART, how); check(r.same1 && r.same2 && r.all === 150 && r.more <= r.may && (how !== 'near' || (r.work === 0 && r.far === 0 && r.on === 0)), name + ': the goods wait on the belts, nothing is caught up, and then the line goes on to its end (' + JSON.stringify(r) + ')'); }
  const c = await trip(mutate(CART, "wk_copy(wk_take(k, x, y, z), t); }", "if (k == K_GOODS) { thing_del(t); } else { wk_copy(wk_take(k, x, y, z), t); } }"), 'near'); control(!c.same2, 'trays that are forgotten when their land wakes (' + JSON.stringify(c) + ')');
}

// ================================================================ no save because a belt runs
async function quietSection() {
  section('quiet');
  const day = async (src) => {
    const g = await S.fresh(src), { s, bx, bz } = g; for (let k = 0; k < 3; k++) { await crate(s, bx - 6, bz - 6 + 4 * k, ...Array.from({ length: 16 }, () => [K.I_TIN, 50])); await spout(s, bx - 5, bz - 6 + 4 * k); await belt(s, bx - 4, bz - 6 + 4 * k, 1, 9); await crate(s, bx + 5, bz - 6 + 4 * k); }
    await S.save(s); const n0 = (await cmd(s, 704))[0]; for (let i = 0; i < 4; i++) { await cmd(s, 617); await run(s, QUICK ? 700 : 1400, 0); } const n1 = (await cmd(s, 704))[0], c = await countHere(s); end(g); return { saves: n1 - n0, tin: c[K.I_TIN] };
  };
  const a = await day(CART), most = QUICK ? 3 : 5; check(a.saves <= most && a.tin === 2400, 'three lines that run for ' + (QUICK ? 2800 : 5600) + ' ticks: ' + a.saves + ' saves, those of the clock (' + JSON.stringify(a) + ')');
  const c = await day(mutate(mutate(CART, 'if (s < 2 && d > WK_OUT && d < 200', 'if (s < 2 && d < 200'), '(wk_s[wk_i] > 0 || wk_k[wk_i] == K_STOKE || wk_off(wk_i) > WK_OUT)', '(true)')); control(c.saves > a.saves + 4, 'entries that ask for a save wherever they are (' + c.saves + ' saves)');
}

// ================================================================ over the border of two region files, and a battery that dies at every moment
async function borderSection() {
  section('border');
  const over = async (src, faults, every) => {
    const g = await S.fresh(src), { s, host, bz } = g, x = 512; await S.floor(s, x - 12, bz - 12, 24, 24); await S.go(s, x, F1, bz - 6); await S.floor(s, x - 12, bz - 12, 24, 24); await S.go(s, x, F1, bz - 6);
    await crate(s, x - 8, bz + 2, [K.I_BRONZE, 50], [K.I_RESIN, 50], [K.I_TIN, 50]); await belt(s, x - 6, bz + 2, 1, 12); await crate(s, x + 6, bz + 2); await S.settle(s); const wantIt = await countHere(s), pics = S.film(host); faults(host); await spout(s, x - 7, bz + 2);          // (the line begins now: until the first block that says so is safe the land may not know)
    const step = async (n) => { await cmd(s, 17); await run(s, n, 0); }; await step(60); await step(60); await step(190); await step(170);          // (by now the first goods are in the crate at the end)
    // the crate at the end is opened and shut, some of it taken, a heap let go of over the belt, goods taken off it, a belt dug away and laid again
    await cmd(s, 601, x + 6, F1, bz + 2); await cmd(s, 602, 0, 0); await step(40); await cmd(s, 603); await step(50); await stand(s, x - 2, bz + 1); const inv = (await cmd(s, 606)).slice(0, 48), sl = [...Array(24).keys()].find((i) => inv[2 * i + 1] > 0 && inv[2 * i] === K.I_BRONZE); if (sl !== undefined) { await stand(s, x - 3, bz + 1, 0); await cmd(s, 705, sl); } await step(70);
    for (let k = -6; k < 6; k++) if ((await cmd(s, 703, x + k, FLOOR, bz + 2))[0]) break; await step(50); await cmd(s, 604, x + 1, FLOOR, bz + 2); await step(60); await belt(s, x + 1, bz + 2, 1, 1); await cmd(s, 617); await step(200);
    // one walks away, and comes back
    await off(s, x + 98, bz); for (let i = 0; i < 4; i++) await step(90); await cmd(s, 120, x, F1, bz - 6, 0, 0); await step(200); await step(200);
    host.be.fails = null; host.bs.refuse = null; const live = await countHere(s); host.be.landed = host.bs.landed = null; await S.settle(s); const fin = await countHere(s); await S.kill(s, host); pics.push(S.copyOf(host));
    const bad = []; if (!same(live, wantIt, IDS) || !same(fin, wantIt, IDS)) bad.push('while it ran: ' + show(live, IDS) + ' then ' + show(fin, IDS)); let n = 0;
    for (const q of pics.filter((_, i) => i === pics.length - 1 || i % every === every - 1)) {
      n++; const h = S.hostFrom(q), t = await S.boot(h, src); await S.toPlay(t); await S.go(t, x, F1, bz - 6); const a = await countHere(t); await S.settle(t); const b = await countHere(t); h.drv.unbind(); if (!same(a, wantIt, IDS) || !same(b, wantIt, IDS)) bad.push('moment ' + n + ': ' + show(a, IDS) + ' then ' + show(b, IDS)); if (bad.length > 2) break;
    }
    return { bad, n, want: show(wantIt, IDS) };
  };
  const plans = [['every write works', () => {}], ['the second write of the land fails', S.nth(1)], ['the third and the fifth fail', S.nth(2, 4)], ['no land is written for a long while', S.stretch(0, 12)], ['the block is refused three times', S.refused(1, 4)], ['both fail for a while', (h) => { S.stretch(1, 6)(h); S.refused(1, 4)(h); }]]; let moments = 0;
  for (const [name, f] of process.env.BELTS_WRONG ? [] : QUICK ? [plans[0], plans[5]] : plans) { const q = await over(CART, f, QUICK ? 4 : 1); moments += q.n; check(q.bad.length === 0, name + ': a line over the border of two files, the battery dies at ' + q.n + ' moments, and every time everything is there, once (' + q.want + (q.bad.length ? ' | ' + q.bad.join(' | ') : '') + ')'); }
  console.log('   ' + moments + ' moments at which the battery died');
  const wrong = [
    ['an entry that goes into the land before its block is safe', 'if (s == 1 && safe) { wk_s[e] = 2; }', 'if (s < 2) { wk_s[e] = 2; }', S.refused(0, 5), '(wk_s[wk_i] > 0 || wk_k[wk_i] == K_STOKE || wk_off(wk_i) > WK_OUT)', '(true)'],
    ['an entry that leaves the block although the file of its land was not written', 'if (s == 3 && vox_unsaved(wk_x[e], wk_z[e]) <= g_play_t - wk_q[e])', 'if (s == 3)', S.stretch(0, 12)],
    ['a block that forgets what is on the belts', '        if (wk_k[e] == 0 || wk_s[e] == 4 || wk_s[e] == 5) { continue; }', '        if (wk_k[e] == 0 || wk_s[e] == 4 || wk_s[e] == 5 || wk_k[e] == K_GOODS) { continue; }', () => {}],
    ['a crate that is opened while the belts go on with their own copy', '    st_s[u] = wk_s[e]; st_q[u] = wk_q[e]; wk_free(e);', '    st_s[u] = wk_s[e]; st_q[u] = wk_q[e];', () => {}],
  ];
  // (BELTS_WRONG=n: that control alone)
  for (const [name, a, b, f, a2, b2] of process.env.BELTS_WRONG ? [wrong[+process.env.BELTS_WRONG]] : wrong) { const src = mutate(CART, a, b), q = await over(a2 ? mutate(src, a2, b2) : src, f, 1); control(q.bad.length > 0, name + ' (' + (q.bad[0] || 'nothing') + ')'); }
}

// ================================================================ older programs
async function programsSection() {
  section('programs');
  const BEFORE = zlib.brotliDecompressSync(fs.readFileSync(path.join(__dirname, 'cairnlight_before_belts.ember.br'))).toString();          // the game of the day before this package
  const g = await S.fresh(CART); let { s } = g; const { host, bx, bz } = g; await crate(s, bx - 6, bz + 4, [K.I_BRONZE, 50], [K.I_RESIN, 33]); await spout(s, bx - 5, bz + 4); await belt(s, bx - 4, bz + 4, 1, 9); await crate(s, bx + 5, bz + 4); await run(s, 200, 0); await S.save(s); const wantIt = await countHere(s), ver = (await cmd(s, 704))[3];
  check(ver === 200 + K.LL_NEWEST, 'a world with belts is a land ' + ver + ' to every program'); await S.kill(s, host); const snap = S.bytesOf(host), regs = host.be.m.size;
  const meet = async (src) => {
    const q = await S.boot(host, S.older(src), true); await S.untilMode(q, 1); await run(q, 5, 0); await S.press(q, S.BTN.A, 4); await run(q, 60, 0); let st = await tk(q, 0); const first = st.mode; await S.press(q, S.BTN.A, 4); await run(q, 10, 0); await S.press(q, S.BTN.A, 4); await run(q, 2200, 0); st = await tk(q, 0); host.drv.unbind(); return [first, st.mode]; };
  const m = await meet(BEFORE); check(m[0] === 9 && m[1] !== 2 && S.bytesOf(host)[3] === snap[3] && host.be.m.size === regs, 'the game of the day before shows it in its list, does not play it and never writes its block (modes ' + m.join(', ') + ')');
  s = await S.boot(host); await S.toPlay(s); await S.go(s, bx, F1, bz); const c = await countHere(s); check(same(c, wantIt, IDS), 'the new game finds everything (' + show(c, IDS) + ')'); end(g);
  // a world without belts stays what it was: the game of the day before plays it
  const h = await S.fresh(CART); await S.save(h.s); const v2 = (await cmd(h.s, 704))[3]; check(v2 === 100 + K.LL_NEWEST, 'a world without belts keeps its number (' + v2 + ')');
  await spout(h.s, h.bx, h.bz + 4); const v3 = (await cmd(h.s, 704))[3]; check(v3 === 200 + K.LL_NEWEST, 'a spout alone marks the world as a belt does (' + v3 + ')'); end(h);
  { const u = await S.fresh(mutate(CART, 'say(M_LAND_FULL); return false; } wd_form(WD_BELTS); }', 'say(M_LAND_FULL); return false; } }')); await spout(u.s, u.bx, u.bz + 4); const v4 = (await cmd(u.s, 704))[3]; control(v4 < 200, 'a spout that does not mark the world (' + v4 + ')'); end(u); }
  // control: a world that is not marked is played by it
  { const u = await S.fresh(mutate(CART, 'const WD_BELTS: i64 = 2;', 'const WD_BELTS: i64 = 1;')); await belt(u.s, bx, bz + 4, 1, 3); await S.save(u.s); await S.kill(u.s, u.host); const q = await S.boot(u.host, S.older(BEFORE), true); await S.untilMode(q, 1); await run(q, 5, 0); await S.press(q, S.BTN.A, 4); await run(q, 900, 0); const st = await tk(q, 0); u.host.drv.unbind(); control(st.mode === 2, 'a world with belts that is not marked: the old game plays it (mode ' + st.mode + ')'); }
}

// ================================================================ thousands of actions, kills, and the books
// what is counted: things no keg, no kiln and no recipe here makes or uses up; and the ores together with what kilns make of them
const CARRIED = [K.I_RESIN, K.I_TIN, K.I_COPPER, K.I_BRONZE, K.I_SILK, K.I_SHARD, K.I_DOWN, K.I_SKYIRON], COUNTED = [K.I_RESIN, K.I_SILK, K.I_DOWN, K.I_SKYIRON];
const tally = (t) => { const o = ores(t); for (const i of COUNTED) o[i] = t[i] || 0; return o; };
async function randomRun(src, rounds, seed, o) {
  const R = rng(seed), stat = { acts: 0, kills: 0, lines: 0, opened: 0, left: 0, taken: 0, dropped: 0, dug: 0, buried: 0, blasts: 0, deaths: 0, titles: 0, away: 0, closed: 0, faults: 0, harsh: 0, most: 0, crossed: 0, kilns: 0, lit: 0, wrecked: 0, slept: 0, worked: 0 }, out = { bad: [], stat };
  const g = await S.fresh(src, { bare: true }); let s = g.s; const host = g.host; S.setLevel(1);
  const bases = [[g.bx, g.bz], [512 + (g.bx >> 9) * 512, g.bz + 30], [g.bx - 40, g.bz - 330]];          // (the second lies across the border of two region files)
  const kilns = [[], [], []]; let here = 0; const travel = async (i) => { here = i; await S.go(s, bases[i][0], F1, bases[i][1]); };
  const chaos = () => { host.salt = R(97); host.slotDelay = s.slotDelay = (slot) => 1 + ((slot * 7 + host.salt) % 9) * (host.salt % 3); host.be.slow = () => (host.salt % 5 === 0 ? 40 : R(6)); };
  const calm = () => { host.be.slow = () => 0; host.slotDelay = s.slotDelay = null; };
  for (let i = 0; i < 3; i++) { await travel(i); await S.floor(s, bases[i][0] - 12, bases[i][1] - 12, 25, 25); await travel(i); await S.floor(s, bases[i][0] - 12, bases[i][1] - 12, 25, 25); await travel(i); }
  for (let i = 0; i < 24; i++) await S.give(s, i, 0, 0);
  const put = async (id, x, z) => { if ((await cmd(s, 713, id, 0))[0] < 1) return false; return (await S.put(s, id, x, z)).ok; };
  const clear = async (x, z, q, n) => { for (let k = 0; k < n; k++) if ((await cmd(s, 14, x + k * DX[q], F1, z + k * DZ[q], 0))[0] !== 0) return false; return true; };
  const slot = async () => { const e = await cmd(s, 606), l = []; for (let i = 0; i < 24; i++) if (e[2 * i + 1] > 0) l.push(i); return l.length ? l[R(l.length)] : 0; };
  // a line: crate, spout, belts (with a corner now and then), crate. Some end at a kiln, some at nothing, some run into another
  const build = async () => {
    const over = here === 1 && R(2) === 0, q = over ? 1 + 2 * R(2) : R(4), n = 3 + R(7), x = over ? bases[1][0] - DX[q] * (2 + R(n)) : bases[here][0] - 9 + R(18), z = bases[here][1] - 9 + R(18); if (!await clear(x, z, q, n + 4)) return; stat.lines++; if (here === 1 && (x < bases[1][0]) !== (x + DX[q] * (n + 3) < bases[1][0])) stat.crossed++;
    await cmd(s, 120, x + DX[(q + 1) & 3] * 2, F1, z + DZ[(q + 1) & 3] * 2, 0, 0);
    const own = await put(K.B_CRATE, x, z); await put(SPOUT, x + DX[q], z + DZ[q]); await belt(s, x + 2 * DX[q], z + 2 * DZ[q], q, n); const ex = x + (n + 2) * DX[q], ez = z + (n + 2) * DZ[q], kind = R(10);
    if (kind === 0) { const t = (q + 1) & 3; await belt(s, ex - DX[q], ez - DZ[q], t, 3); }
    else if (kind === 1 || kind > 7) { stat.kilns++; kilns[here].push([ex, ez]); if (await put(K.B_KILN, ex, ez) && (await cmd(s, 713, K.B_WOOD, K.I_KINDLING))[0] > 1) await cmd(s, 622, ex, F1, ez, K.B_KILN); await put(SPOUT, ex + DX[q], ez + DZ[q]); await belt(s, ex + 2 * DX[q], ez + 2 * DZ[q], q, 2); }
    else if (kind > 2) await put(K.B_CRATE, ex, ez);
    if (own && (await cmd(s, 601, x, F1, z))[0] >= 0) { for (let k = 1 + R(4); k > 0; k--) await cmd(s, 602, await slot(), 1); await cmd(s, 603); }          // (and something to carry)
  };
  await travel(0); for (let i = 2; i >= 0; i--) { await travel(i); for (let k = 0; k < 4; k++) await build(); }
  let bronze0 = 0; { let k = 0; for (const id of CARRIED) { await S.give(s, k++, id, 50); const n = 10 + R(40); await S.give(s, k++, id, n); if (id === K.I_BRONZE) bronze0 = 50 + n; } await S.give(s, k++, K.I_CLAY, 50); await S.give(s, k++, K.I_CLAY, 50); while (k < 24) await S.give(s, k++, 0, 0); } await S.save(s);
  const audit = async () => {
    for (let again = 0; again < 6; again++) {
      const b = S.books(), body0 = JSON.stringify(tally(sum([await S.bodyOf(s)]))); let stood = true, last;
      for (let i = 0; i < 3; i++) {
        await travel(i); const [x, z] = bases[i]; if ((await cmd(s, 14, x, FLOOR, z, 0))[0] === 0) { await cmd(s, 16, x, FLOOR, z, K.B_BOARDS); await travel(i); }
        await run(s, 60, 0); last = await readInto(s, b); const at = await cmd(s, 121, 0, 0); stood = stood && (await tk(s, 0)).mode === 2 && Math.abs(at[3] - x) < 14 && Math.abs(at[5] - z) < 14; stat.most = Math.max(stat.most, last.work.length);
      }
      const body = await S.bodyOf(s); if (!stood || JSON.stringify(tally(sum([body]))) !== body0) continue;          // (who fell, or picked something up on the way, makes the tour again)
      b.set('body', body); const all = sum([...b.values()]), t = tally(all); stat.worked = Math.max(stat.worked, (all[K.B_BRICKS] || 0) + Math.max(0, (all[K.I_BRONZE] || 0) - bronze0)); t.b = b; return t;
    }
    throw new Error('nobody could stand at the places to count');
  };
  const pick = async (kind) => { const l = (await S.landOf(s, kind)).filter((t) => Math.abs(t.x - bases[here][0]) < 16 && Math.abs(t.z - bases[here][1]) < 16); return l.length ? l[R(l.length)] : null; };
  const beltCell = async () => { for (let k = 0; k < 30; k++) { const x = bases[here][0] - 11 + R(23), z = bases[here][1] - 11 + R(23), v = (await cmd(s, 14, x, FLOOR, z, 0))[0]; if (v >= BELT && v < SPOUT) return [x, z]; } return null; };
  let killing = false, faulty = false; const acts = [];
  const act = async () => {
    if (here < 0) await travel(R(3)); const a = R(100); stat.acts++; acts.push(a); if (process.env.DBG) console.log('    act ' + a + ' base ' + here);
    if (a < 6) await build();
    else if (a < 42 && a > 35 && kilns[here].length) {          // a kiln is lit, dug away or set again, and hours are slept
      const [x, z] = kilns[here][R(kilns[here].length)], v = (await cmd(s, 14, x, F1, z, 0))[0]; await cmd(s, 120, x + 1, F1, z + 1, 0, 0); if (a === 41) { stat.slept++; await cmd(s, 621, 600 + R(6000)); }
      else if (a === 40 && (v === K.B_KILN || v === K.B_KILN_LIT)) { stat.wrecked++; await cmd(s, 604, x, F1, z); } else if (v === 0) await put(K.B_KILN, x, z);
      else if (v === K.B_KILN && (await cmd(s, 713, K.B_WOOD, K.I_KINDLING))[0] > 1) { stat.lit++; await cmd(s, 622, x, F1, z, K.B_KILN); } await run(s, R(90), 0); }
    else if (a < 42) {          // a crate is opened, stacks go in and out, and it may stay open while the belts run
      const c = await pick(30); if (!c) return; await cmd(s, 120, c.x, c.y + 1, c.z, 0, 0); const e = await cmd(s, 601, c.x, c.y, c.z); if (e[0] < 0) return; stat.opened++;
      for (let n = 1 + R(6); n > 0; n--) { const into = R(5) < 3; await cmd(s, 602, into ? await slot() : R(16), into ? 1 : 0); if (!o.calm && R(14) === 0) { stat.left++; await run(s, R(1500), 0); if ((await tk(s, 0)).mode !== 6) return; } } await cmd(s, 603); }
    else if (a < 52) { const c = await beltCell(); if (!c) return; await cmd(s, 120, c[0], F1, c[1], 0, 0); stat.dropped++; await cmd(s, 705, await slot()); await run(s, 20 + R(60), 0); }
    else if (a < 62) { const c = await beltCell(); if (!c) return; await cmd(s, 120, c[0] + 2, F1, c[1], 0, 0); for (let k = 0; k < 6; k++) if ((await cmd(s, 703, c[0], FLOOR, c[1]))[0]) { stat.taken++; break; } else await run(s, 9, 0); }
    else if (a < 65) { const c = await beltCell(); if (!c) return; stat.dug++; await cmd(s, 604, c[0], FLOOR, c[1]); await run(s, R(40), 0); if (R(2)) await belt(s, c[0], c[1], R(4), 1); else await cmd(s, 16, c[0], FLOOR, c[1], K.B_BOARDS); }
    else if (a < 67) { const c = await beltCell(); if (!c) return; stat.buried++; await cmd(s, 16, c[0], F1, c[1], K.B_SLATE); await run(s, R(90), 0); if (R(2)) await cmd(s, 16, c[0], F1, c[1], 0); }
    else if (a < 69) { const c = await pick(R(3) ? 53 : 30); if (c) { await cmd(s, 120, c.x, c.y + 1, c.z, 0, 0); await cmd(s, 604, c.x, c.y, c.z); await run(s, 20, 0); } }
    else if (a < 71 && o.blasts) { const c = await pick(R(2) ? 53 : 30); if (c) { stat.blasts++; await cmd(s, 120, c.x + 7, c.y, c.z, 0, 0); await cmd(s, 610, c.x + R(3) - 1, c.y, c.z + R(3) - 1); await run(s, 10, 0); await cmd(s, 617); for (let dx = -4; dx < 5; dx++) for (let dz = -4; dz < 5; dz++) { const v = (await cmd(s, 14, c.x + dx, FLOOR, c.z + dz, 0))[0]; if (v === 0) await cmd(s, 16, c.x + dx, FLOOR, c.z + dz, K.B_BOARDS); } } }
    else if (a < 73) { stat.deaths++; const c = await beltCell(); if (c) await cmd(s, 120, c[0], F1, c[1], 0, 0); await cmd(s, 618); await S.untilMode(s, 2, 4000); await run(s, 2, 0); await cmd(s, 617); here = -1; }
    else if (a < 76) { const t = await pick(33); if (t) { await cmd(s, 120, t.x, t.y, t.z, 0, 0); await run(s, 8 + R(30), 0); } }
    else if (a < 80) { const c = await beltCell(); if (c) await cmd(s, 712, await slot(), c[0], F1, c[1]); await run(s, 30 + R(60), 0); }          // (a bundle on a belt)
    else if (a < 85) { stat.away++; await travel(R(3)); }
    else if (a < 90) { if (killing && R(3) > 0) { if (R(3) > 0) host.be.landed = () => { S.setKill(R(5)); host.be.landed = null; }; else S.setKill(2 + R(60)); } await cmd(s, 17); await run(s, R(40), 0); }
    else if (a < 92) { stat.titles++; if ((await S.untilMode(s, 2, 4000)).mode !== 2) return; await S.press(s, S.BTN.START, 3); await S.press(s, S.BTN.B, 3); await run(s, 1 + R(30), 0); await S.press(s, S.BTN.A, 4); await S.untilMode(s, 2, 4000); await cmd(s, 617); }
    else await run(s, 1 + R(400), 0);
  };
  const closeGame = async () => { stat.closed++; M._ec_reg_flush(); host.drv.poll(); await run(s, 1 + R(3), 0); M._ec_set_leaving(1); for (let i = 0; i < 30; i++) { await tk(s, 0); M._ec_reg_flush(); host.drv.poll(); } for (let i = 0; i < 200; i++) await new Promise((r) => setImmediate(r)); for (let i = 0; i < 100 && s.queue.length; i++) s.blobPoll(); M._ec_set_leaving(0); await S.kill(s, host); s = await S.boot(host, src); chaos(); await S.toPlay(s); here = -1; };
  const fault = (k) => { faulty = k < 4; host.be.fails = null; host.bs.refuse = null; let n = 0, m = 0; const from = R(4), to = from + 1 + R(12); if (faulty) stat.faults++; if (k === 0) host.be.fails = () => (R(6) === 0 ? 1 : 0); if (k === 1 || k === 3) host.be.fails = () => { n++; return n > from && n <= to ? 2 : 0; }; if (k === 2 || k === 3) host.bs.refuse = (sl) => { if (sl !== 3) return false; m++; return m > from && m <= to; }; };
  const first = await audit(); let wantIt = first; let prev = first.b;
  for (let r = 1; r <= rounds && out.bad.length < (o.stop || 3); r++) {
    chaos(); const killIt = o.kills && r % 4 !== 0, level = r % 3 === 2 ? 2 : 1; stat.harsh += level - 1; S.setLevel(level); await cmd(s, 625, level); if (o.faults) fault(R(7)); S.setKill(killIt ? 1 + R(R(2) ? 2600 : 12000) : null); killing = killIt; let killed = false;
    try { for (let i = 0; i < (killIt ? 1000 : 25); i++) { await act(); if (R(5) === 0) await run(s, R(60), 0); } } catch (e) { if (e !== S.KILLED) throw e; killed = true; stat.kills++; }
    S.setKill(null); host.be.landed = null; if (!killed && o.faults && R(2)) await closeGame(); host.be.fails = null; host.bs.refuse = null;
    if (killed) { await S.kill(s, host); s = await S.boot(host, src); calm(); await S.toPlay(s); here = -1; } else calm();
    const now = await audit(), ids = Object.keys(now).filter((i) => i !== 'b');
    if (ids.some((i) => wantIt[i] !== now[i])) {
      out.bad.push('round ' + r + (killed ? ' (killed)' : '') + ': ' + ids.filter((i) => wantIt[i] !== now[i]).map((i) => i + ' ' + wantIt[i] + ' -> ' + now[i]).join(', '));
      if (process.env.VERBOSE) { const say = (b) => [...b].filter(([, v]) => v.length).map(([k, v]) => k + ' ' + JSON.stringify(v)).join(' | '); console.log('  .. before: ' + say(prev) + '\n  .. now: ' + say(now.b) + '\n  .. acts ' + acts.slice(-40).join(',')); }
    }
    wantIt = now; prev = now.b; if (process.env.VERBOSE) console.log('  . round ' + r + (killed ? ' killed' : '') + ' acts ' + stat.acts + ' bad ' + out.bad.length + ' (' + ((Date.now() - t0) / 1000).toFixed(0) + ' s)');
  }
  end({ host }); return out;
}
async function randomSection() {
  section('random');
  const seeds = process.env.BELTS_SEED ? process.env.BELTS_SEED.split(',').map(Number) : [20270102];
  for (const seed of seeds) { const r = await randomRun(CART, ROUNDS, seed, { kills: true, blasts: true, faults: true }); check(r.bad.length === 0, 'seed ' + seed + ': ' + r.stat.acts + ' actions, ' + r.stat.lines + ' lines built (' + r.stat.crossed + ' over the border of two files), ' + r.stat.kills + ' kills, ' + r.stat.blasts + ' blasts: every item is there, once (' + r.bad.slice(0, 4).join(' | ') + ')'); console.log('   ' + seed + ' ' + JSON.stringify(r.stat)); }
  if (process.env.BELTS_SEED) return;
  const wrong = [
    ['a stack that goes on a belt out of a crate, and the crate that says so a save later', '        if (b == B_CRATE) { let e = wk_crate(sx, sy, sz); if (e >= 0) { w = cs_take(e, BE_LOAD); } }', '        if (b == B_CRATE) { let e = wk_crate(sx, sy, sz); if (e >= 0) { let was = wk_s[e]; w = cs_take(e, BE_LOAD); wk_s[e] = was; } }'],
    ['the crate one opens is taken from the land and not from the belts', '    if (w >= 0) { return wk_home(w); }', ''],
  ];
  for (const [name, a, b] of wrong) { const c = await randomRun(mutate(CART, a, b), 40, +(process.env.BELTS_CSEED || 20270102), { kills: true, blasts: false, faults: false, calm: true, stop: 1 }); control(c.bad.length > 0, name + ' (' + (c.bad[0] || 'nothing') + ')'); }
}

// ================================================================ units
async function unitsSection() {
  section('units');
  // 32 lines of six and seven belts round you, full crates at their beginnings; the same with the work of the belts left out; and a floor without any
  const day = async (src, full) => {
    const g = await S.fresh(src), { s, bx, bz } = g; await S.floor(s, bx - 24, bz - 24, 48, 48); await S.go(s, bx, F1, bz); await S.floor(s, bx - 24, bz - 24, 48, 48); await cmd(s, 46, 0);
    if (full) for (let k = 0; k < 32; k++) { const x = bx - 22 + (k >> 4) * 24, z = bz - 23 + (k & 15) * 3; await crate(s, x, z, ...Array.from({ length: 16 }, () => [K.I_TIN, 50])); await spout(s, x + 1, z); await belt(s, x + 2, z, 1, 6 + (k & 1)); await crate(s, x + 8 + (k & 1), z); if (k % 8 === 7) { await S.save(s); await run(s, 300, 0); await S.save(s); } }
    await S.settle(s); await cmd(s, 617); await stand(s, bx, bz + 1, 0); await run(s, 300, 0); const u = []; let on = 0; for (let i = 0; i < 1200; i++) { await tk(s, 0); u.push(s.units); if (i % 200 === 100) { on = Math.max(on, (await goods(s)).length); await cmd(s, 617); } } u.sort((a, b) => a - b); end(g);
    return { on, mid: u[600], mean: Math.round(u.reduce((a, b) => a + b) / 1200), p99: u[1188], most: u[1199] };
  };
  const off = mutate(mutate(CART, 'fn be_tick() {\n', 'fn be_tick() {\n    if (g_play_t >= 0) { return; }\n'), 'fn be_draw() {\n', 'fn be_draw() {\n    if (g_play_t >= 0) { return; }\n');
  const a = await day(off, true), b = await day(CART, true), c = await day(off, false), d = await day(CART, false);
  console.log('   32 lines: ' + JSON.stringify(b) + '; the same, the belts standing still: ' + JSON.stringify(a) + '\n   no belts: ' + JSON.stringify(d) + '; without this package\'s tick: ' + JSON.stringify(c));
  check(b.on >= 70 && b.mid - a.mid < 16000, '32 lines with ' + b.on + ' goods on 208 belts cost ' + (b.mid - a.mid) + ' units a tick (the middle; the mean ' + (b.mean - a.mean) + ')'); check(d.mid - c.mid < 400, 'who has no belts pays ' + (d.mid - c.mid) + ' units'); check(b.most < 1000000, 'the dearest tick: ' + b.most);
}

module.exports = { OPS, sixteen, goodsOf, off, S, K, belt, crate, spout, held, goods, workOf, countHere, readInto, stand, stick, me, IDS, F1, many };
async function main() {
  M = await S.open();
  if (want('words')) await wordsSection();
  if (want('laying')) await layingSection();
  if (want('riding')) await ridingSection();
  if (want('line')) await lineSection();
  if (want('sand')) await sandSection();
  if (want('wreck')) await wreckSection();
  if (want('limits')) await limitsSection();
  if (want('rests')) await restsSection();
  if (want('bundles')) await bundlesSection();
  if (want('kilns')) await kilnsSection();
  if (want('asleep')) await asleepSection();
  if (want('quiet')) await quietSection();
  if (want('border')) await borderSection();
  if (want('programs')) await programsSection();
  if (want('random')) await randomSection();
  if (want('units')) await unitsSection();
  for (const n of [...ONLY, ...SKIP]) check(asked.has(n), 'there is a section ' + n);
  if (fails) { console.log('cairnlight_belts_test: FAIL (' + fails + ' of ' + checks + ' checks)'); process.exitCode = 1; }
  else console.log('cairnlight_belts_test: PASS (' + checks + ' checks) in ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
}
if (require.main === module) main().catch((e) => { console.log('FAIL exception ' + (e && e.stack || JSON.stringify(e))); console.log('cairnlight_belts_test: FAIL'); process.exitCode = 1; });
