#!/usr/bin/env node
// cairnlight_cords_test.cjs <REPO> <module.js> [--quick]
'use strict';
const B = require('./cairnlight_belts_test.cjs');
const { S, K, belt, crate, spout, held, goods, workOf, countHere, readInto, stand, stick, me, F1, many, off } = B;
const { CART, FLOOR, mutate, rng, cmd, run, tk, same, show, sum } = S;
const QUICK = process.argv.includes('--quick');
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
    if (op == 801) { tracen(cd_n); tracen(cd_i); tracen(cd_qn); tracen(cd_kn); tracen(cd_hn); tracen(cd_dn); tracen(cd_ln); tracen(cd_plates_n); tracen(cd_night ? 1 : 0); tracen(g_lag); tracen(g_play_t); }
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
function wrongIn(m, night) {          // what is not as its net says
  const seen = new Set(), on = new Map(), bad = []; let nets = 0;
  for (const [k, v] of m) {
    if (!netty(v) || seen.has(k)) continue; nets++; const cells = [k]; seen.add(k); let pulled = false;
    for (let i = 0; i < cells.length; i++) { const [x, y, z] = cells[i].split(',').map(Number), w = m.get(cells[i]); if (w === PLATE + 1 || w === PULL + 1 || (w === EYE && night)) pulled = true; for (const [a, b, c] of D6) { const q = at3(x + a, y + b, z + c); if (!seen.has(q) && netty(m.get(q))) { seen.add(q); cells.push(q); } } }
    if (cells.length > 48) bad.push('a net of ' + cells.length); for (const c of cells) { on.set(c, pulled); const w = m.get(c); if ((w === CORD || w === CORD + 1) && w !== CORD + (pulled ? 1 : 0)) bad.push('cord ' + c + ' is ' + w); }
  }
  for (const [k, v] of m) {
    if (netty(v)) continue; const [x, y, z] = k.split(',').map(Number), near = D6.map(([a, b, c]) => on.get(at3(x + a, y + b, z + c))).filter((o) => o !== undefined); if (!near.length) continue; const pulled = near.some((o) => o);
    if ((v === K.B_LAMP || v === K.B_LAMP_OUT) && (v === K.B_LAMP) !== pulled) bad.push('lamp ' + k + ' is ' + (v === K.B_LAMP ? 'lit' : 'out'));
    if (isDoor(v) && isOpen(v) !== pulled) bad.push('door ' + k + ' is ' + (isOpen(v) ? 'open' : 'shut')); if ((v === K.TK_P0 || v === K.TK_P1) && (v === K.TK_P1) !== pulled) bad.push('point ' + k);
  }
  return { bad, nets };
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
  await cmd(s, 710); const hints = []; for (const id of [CORD, LIFT, EYE]) { await S.give(s, 0, id, 1); await cmd(s, 6, 0); await run(s, 36, 0); hints.push((await cmd(s, 704))[7] >> (id === CORD ? 12 : id === LIFT ? 13 : 14) & 1); } check(hints.join('') === '111', 'the first one in the hand brings its line of help (' + hints + ')'); end(g);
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
  const a2 = await still(mutate(CART, '        if (!hit) { to = facing_id(k, q); }', '        to = facing_id(k, q);')); control(a2 !== '110', 'a door that shuts on whoever stands in it (' + a2 + ')'); const a3 = await still(mutate(CART, '!cd_door(x, y, z, v) && cd_dn < 16', '!cd_door(x, y, z, v) && cd_dn < 0')); control(a3 !== '110', 'a door that is not tried again (' + a3 + ')');
}
async function main() {
  M = await S.open();
  if (want('words')) await wordsSection();
  if (want('net')) await netSection();
  if (want('plates')) await platesSection();
  for (const n of [...ONLY, ...SKIP]) check(asked.has(n), 'there is a section ' + n);
  if (fails) { console.log('cairnlight_cords_test: FAIL (' + fails + ' of ' + checks + ' checks)'); process.exitCode = 1; }
  else console.log('cairnlight_cords_test: PASS (' + checks + ' checks) in ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
}
if (require.main === module) main().catch((e) => { console.log('FAIL exception ' + (e && e.stack || JSON.stringify(e))); console.log('cairnlight_cords_test: FAIL'); process.exitCode = 1; });
