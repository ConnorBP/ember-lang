#!/usr/bin/env node
// cairnlight_grow_test.cjs <REPO> <module.js> [--quick]
// THE LONG LAND grows for the first time (land 2: caves with signs, light doors, small places). A world of the days before must not change by one block until its player chooses GROW, and GROW must not touch what
// the player made. Sections:
//   keep      a save of every version there ever was (cairnlight_long_save_*.json) is played on by this game: 200 pieces round home, along the ways to the next fires and far away (land nobody has ever seen)
//             have the hashes the game of just before the caves gave them (cairnlight_old_land_pins.json, made by that game: --make-pins with WORLDS_CART)
//   grow      GROW with the buttons in the middle of a game: tracks and a cart, a house, a flooded cellar, things lying about, a bundle, the player and a heap where a mouth opens now
// A control for each. ASCII only. Prints "cairnlight_grow_test: PASS".
'use strict';
const path = require('path');
const fs = require('fs');
const zlib = require('zlib');
const H = require('./cairnlight_worlds_test.cjs');
const { K, BTN, CART, mutate, Host, boot, tk, run, cmd, press, untilMode, flush, worlds, ui, cur, openList, toTitle, leaveToTitle, playWorld, listPlay, listChoose, reboot, blockOf } = H;
const QUICK = process.argv.includes('--quick'), ONLY = process.env.GROW_ONLY ? process.env.GROW_ONLY.split(',') : null;
const TAGS = ['w1', 'w2', 'water', 'glass', 'worlds'], PINS = path.join(__dirname, 'cairnlight_old_land_pins.json');
let M, fails = 0, checks = 0; const t0 = Date.now();
const check = (ok, name) => { checks++; if (ok) console.log('ok ' + name); else { fails++; console.log('FAIL ' + name); } return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
H.setOps(`
    if (op == 970) { let mut h: i64 = 7; let x0: i64 = load(51) * 16; let z0: i64 = load(52) * 16; for (let mut x: i64 = x0; x < x0 + 16; x += 1) { for (let mut z: i64 = z0; z < z0 + 16; z += 1) { for (let mut y: i64 = 0; y < 64; y += 1) { h = (h * 31 + vox_get(x, y, z) + 1) & 0x3fffffff; } } } tracen(h); }
    if (op == 971) { for (let mut k: i64 = 0; k < 4; k += 1) { let mx: i64 = k == 0 ? 1 : (k == 1 ? 0 - 1 : 0); let mz: i64 = k == 2 ? 1 : (k == 3 ? 0 - 1 : 0); tracen(march_x(mx, mz)); tracen(march_z(mx, mz)); } }
    if (op == 972) { let a: i64 = lq_site(load(51), load(52)); tracen(lq_k[a]); tracen(lq_x[a]); tracen(lq_y[a]); tracen(lq_z[a]); tracen(lq_dx[a]); tracen(lq_dz[a]); }
    if (op == 973) { tracen(ct_put(load(51), load(52), load(53), load(54))); }
    if (op == 974) { lk_put_bundle(load(51), load(52), load(53), load(54), load(55)); }
    if (op == 975) { let n975: i64 = thing_near(load(51), load(52), load(53), 0); for (let mut i: i64 = 0; i < n975; i += 1) { let t: i64 = thing_nth(i); for (let mut k: i64 = 0; k < 4; k += 1) { tracen(thing_get(t, k)); } } }
    if (op == 976) { let i976: i64 = item_free(); g_it_id[i976] = load(51); g_it_n[i976] = load(52); g_it_x[i976] = load(53) * 256 + 128; g_it_y[i976] = load(54) * 256 + 100; g_it_z[i976] = load(55) * 256 + 128; g_it_t[i976] = 0; g_it_hold[i976] = 1 << 30; }
    if (op == 977) { for (let mut i: i64 = 0; i < NITEM; i += 1) { if (g_it_id[i] != 0) { tracen(g_it_id[i]); tracen(g_it_n[i]); tracen(g_it_x[i] >> 8); tracen(g_it_y[i] >> 8); tracen(g_it_z[i] >> 8); tracen(kp_solid(g_it_x[i] >> 8, g_it_y[i] >> 8, g_it_z[i] >> 8) ? 1 : 0); } } }
    if (op == 978) { let x: i64 = g_px >> 8; let y: i64 = g_py >> 8; let z: i64 = g_pz >> 8; tracen(x); tracen(y); tracen(z); tracen((kp_solid(x, y, z) && vox_get(x, y, z) != B_HALF) || kp_solid(x, y + 1, z) ? 1 : 0); tracen(kp_solid(x, y - 1, z) ? 1 : 0); tracen(fi_m_t > 0 ? fi_m : 0); tracen(g_warm); tracen(g_deaths); tracen(inv_count(B_SLATE)); tracen(inv_count(B_BOARDS)); tracen(wd_world_ver()); tracen(wd_get(g_wd_cur, WF_FLAGS)); tracen(kp_i); }
    if (op == 980) { let a: i64 = lq_site(load(51), load(52)); tracen(lq_k[a]); tracen(lq_x0[a]); tracen(lq_z0[a]); tracen(lq_x1[a]); tracen(lq_z1[a]); }
    if (op == 981) { g_px = load(51) * 256 + 128; g_pz = load(52) * 256 + 128; g_py = ll_ground(load(51), load(52)) * 256; player_place(); g_fall = 0; g_vy = 0; wd_put(g_wd_cur, WF_FLAGS, WD_GREW); kp_fix = 1; tracen(g_py >> 8); }
    if (op == 982) { g_px = load(51) * 256 + 128; g_pz = load(53) * 256 + 128; g_py = load(52) * 256; player_place(); for (let mut i: i64 = 0; i < NITEM; i += 1) { g_it_x[i] = g_px + 40 * 256; g_it_y[i] = g_py; g_it_z[i] = g_pz; } wd_put(g_wd_cur, WF_FLAGS, WD_GREW); kp_fix = 1; }
    if (op == 979) { let mut y: i64 = 62; while (y > 0 && !kp_solid(load(51), y, load(52))) { y -= 1; } tracen(y + 1); }
`);
const extra = async (s, ...a) => { s.cmd(...a); return (await tk(s, 0)).extra; };

// a save as the store of its day held it
const hostOf = (tag) => {
  const f = JSON.parse(fs.readFileSync(path.join(__dirname, 'cairnlight_long_save_' + tag + '.json'), 'utf8')), host = new Host();
  host.bs.write(3, f.block.counter, new Uint8Array(zlib.gunzipSync(Buffer.from(f.block.gz, 'base64'))), false);
  for (const [k, v] of JSON.parse(zlib.gunzipSync(Buffer.from(f.regions, 'base64')).toString())) host.be.m.set(k, v && v.bytes ? Object.assign({}, v, { bytes: new Uint8Array(Buffer.from(v.bytes, 'base64')) }) : v);
  return host;
};
// two hundred pieces, in the order of a walk: 100 round home, some 45 more along the straight ways to the four next fires, the rest at places that lie thousands of blocks away, four together
async function pieces(s) {
  const out = [], had = new Set(), add = (x, z) => { const k = x + ',' + z; if (out.length < 200 && !had.has(k)) { had.add(k); out.push([x, z]); } };
  for (let x = -5; x < 5; x++) for (let z = -5; z < 5; z++) add(x, (x & 1) ? -1 - z : z);
  const f = await extra(s, 971); for (let k = 0; k < 4; k++) for (let i = 1; i <= 15; i++) add(Math.floor(f[2 * k] * i / 15 / 16), Math.floor(f[2 * k + 1] * i / 15 / 16));
  for (let k = 0; out.length < 200; k++) { const x = Math.round(Math.cos(k * 0.628) * (150 + k * 170)), z = Math.round(Math.sin(k * 0.628) * (150 + k * 170)); for (let i = 0; i < 4; i++) add(x + (i & 1) * 2, z + (i >> 1) * 2); }
  return out;
}
async function hashes(tag, src, take) {
  const host = hostOf(tag), s = await boot(host, src); await toTitle(s); await playWorld(s); const c = await cur(s), all = (await pieces(s)).filter((p, i) => !take || take(i)), h = [];
  let at = null;
  for (const [x, z] of all) {
    const near = at && Math.abs(at[0] - x) <= 2 && Math.abs(at[1] - z) <= 2;          // (from one place several pieces are seen: the camera only goes on when it must)
    if (!near) { at = [x, z]; for (let n = 0; n < 4000; n++) { await cmd(s, 120, x * 16 + 8, 58, z * 16 + 8, 0, 0); await cmd(s, 19); await cmd(s, 21, 600, 0); await cmd(s, 88); if (n > 4 && M._ec_vox_info(9) >= 64) break; } }
    h.push((await extra(s, 970, x, z))[0]);
  }
  host.drv.unbind(); return { seed: c.seed, ver: c.ver, have: c.have, h };
}
async function keepSection() {
  section('keep: worlds of the days before');
  const pins = JSON.parse(fs.readFileSync(PINS, 'utf8')), take = QUICK ? (i) => i % 5 === 0 : null;
  for (const tag of TAGS) {
    const r = await hashes(tag, CART, take), want = pins[tag].h.filter((v, i) => !take || take(i)), bad = r.h.filter((v, i) => v !== want[i]).length;
    check(r.have === 1 && r.ver === 1 && r.seed === pins[tag].seed && r.h.length === want.length && bad === 0, tag + ': the world of that day is land 1 and ' + (r.h.length - bad) + ' of ' + r.h.length + ' pieces are as they were (seed ' + r.seed + ', ' + new Set(r.h).size + ' different ones)');
  }
  const r = await hashes('glass', mutate(CART, '        vox_land(wd_world_ver());', '        vox_land(0);'), take), want = pins.glass.h.filter((v, i) => !take || take(i));
  control(r.h.some((v, i) => v !== want[i]), 'a game that gives the old world the newest land (' + r.h.filter((v, i) => v !== want[i]).length + ' of ' + r.h.length + ' pieces differ)');
}

// GROW in the middle of a game. HOME of the days before is played on: a line with a cart, a house of slate with a lamp, a cellar with running water in it, a bundle, a heap; then the player walks to a place in land
// nobody has changed where a mouth of land 2 will stand, with a heap beside, saves, and grows the world with the buttons
async function grown(src, u) {
  const host = hostOf('worlds'), s = await boot(host, src), R = {}; await toTitle(s); await playWorld(s);
  const top = async (x, z) => (await extra(s, 979, x, z))[0], who = async () => { const e = await extra(s, 978); return { x: e[0], y: e[1], z: e[2], stone: e[3], under: e[4], msg: e[5], warm: e[6], deaths: e[7], slate: e[8], boards: e[9], ver: e[10], flags: e[11], sites: e[12] }; };
  const c = await cur(s), bx = c.bx + 6, bz = c.bz + 6, by = await top(bx, bz); await hop(s, bx, bz);
  for (let i = -6; i <= 6; i++) for (let j = -6; j <= 6; j++) { for (let y = by; y < by + 7; y++) await quick(s, bx + i, y, bz + j, 0); await quick(s, bx + i, by - 1, bz + j, K.B_SLATE); }          // a yard
  for (let i = -5; i <= 5; i++) await quick(s, bx + i, by, bz - 5, K.B_TRACK + 1);
  R.cart = (await extra(s, 973, bx - 2, by, bz - 5, 1))[0];
  for (let y = 0; y < 3; y++) for (let i = 0; i < 5; i++) for (const [a, b] of [[i, 0], [i, 4], [0, i], [4, i]]) await quick(s, bx - 2 + a, by + y, bz - 2 + b, a === 2 && b === 0 && y < 2 ? 0 : K.B_SLATEBRICK);
  await quick(s, bx, by, bz + 1, K.B_LAMP);
  for (let i = 0; i < 3; i++) for (let j = 0; j < 3; j++) for (let y = 1; y < 5; y++) await quick(s, bx + 3 + i, by - y, bz + 3 + j, 0);          // the cellar, and the water that runs into it
  await cmd(s, 16, bx + 4, by - 1, bz + 4, K.B_WATER); await extra(s, 974, K.B_SLATE, 7, bx - 4, by, bz + 4); await extra(s, 976, K.B_BOARDS, 3, bx - 4, by, bz);
  R.grown = +/const FM_GROWN: i64 = (\d+);/.exec(src)[1];
  await run(s, 900, 0);
  const around = async () => { const h = []; for (let x = -4; x < 4; x++) for (let z = -4; z < 4; z++) h.push((await extra(s, 970, (bx >> 4) + x, (bz >> 4) + z))[0]); return h; };
  const things = async () => { const e = await extra(s, 975, bx, bz, 60), o = []; for (let i = 0; i < e.length; i += 4) o.push(e.slice(i, i + 4).join()); return o.sort().join(' '); };
  const wet = async () => { let n = 0; for (let i = 0; i < 3; i++) for (let j = 0; j < 3; j++) for (let y = 1; y < 5; y++) if ((await H.cellAt(s, bx + 3 + i, by - y, bz + 3 + j)) !== 0) n++; return n; };
  const lies = async () => { const e = await extra(s, 40), o = []; for (let i = 0; i < e.length; i += 3) o.push([e[i], e[i + 1], e[i + 2], await H.cellAt(s, e[i], e[i + 1], e[i + 2]), await H.cellAt(s, e[i], e[i + 1] - 1, e[i + 2])]); return o; };
  await hop(s, bx, bz + 3); await run(s, 200, 0); R.home0 = (await lies())[0]; R.h0 = await around(); R.t0 = await things(); R.wet0 = await wet();
  // the nearest mouth in a region (512 blocks) where nothing was ever changed
  let o = null; const reg = (v) => Math.floor(v / 512);
  for (let r = 1; r < 24 && !o; r++) for (let lx = -r; lx <= r && !o; lx++) for (let lz = -r; lz <= r && !o; lz++) { if (Math.max(Math.abs(lx), Math.abs(lz)) !== r || Math.abs(lx * 64 + 32) < 60 + 512 && Math.abs(lz * 64 + 32) < 60 + 512) continue; const e = await extra(s, 972, lx, lz); if (e[0] >= 0 && e[0] < 5) o = { k: e[0], x: e[1], y: e[2], z: e[3], dx: e[4], dz: e[5] }; }
  const at = (a, b) => [o.x + o.dx * a + o.dz * b, o.z + o.dz * a + o.dx * b];
  const p = at(u, 0), q = at(u + 1, 2); await hop(s, p[0], p[1]); const gy = await top(p[0], p[1]); await cmd(s, 120, p[0], gy, p[1], 0, 0); await extra(s, 976, K.B_SLATE, 5, q[0], await top(q[0], q[1]), q[1]); await run(s, 60, 0);
  const b2 = at(2, 1), b8 = at(8, -1); for (const [b, n] of [[b2, 11], [b8, 12]]) await extra(s, 974, K.B_BOARDS, n, b[0], await top(b[0], b[1]), b[1]);          // two bundles: one where the hole will be, one where rock will stand
  R.before = await who(); R.lot0 = (await extra(s, 970, p[0] >> 4, p[1] >> 4))[0]; R.heaps0 = await extra(s, 977);
  await leaveToTitle(s);
  await listChoose(s, 0, 2); R.asks = (await ui(s)).ui; await press(s, BTN.A, 4); await run(s, 8, 0); R.listed = (await worlds(s)).w[0].ver; await toTitle(s); await press(s, BTN.A, 4); await untilMode(s, 2, 4000); await run(s, 3, 0);
  R.first = await who(); await run(s, 60, 0); R.after = await who(); R.lot1 = (await extra(s, 970, p[0] >> 4, p[1] >> 4))[0]; R.heaps1 = await extra(s, 977); R.site = o; for (let i = 0; i < 40; i++) { await cmd(s, 120, R.after.x, R.after.y, R.after.z, 0, 0); await run(s, 16, 0); } R.lies = await lies();
  await leaveToTitle(s); await playWorld(s); R.again = await who();
  await hop(s, bx, bz + 3); await run(s, 200, 0); R.h1 = await around(); R.home = await lies(); R.t1 = await things(); R.wet1 = await wet();
  R.same = R.h0.filter((v, i) => v === R.h1[i]).length; host.drv.unbind(); return R;
}
async function hop(s, x, z) { for (let n = 0; n < 4000; n++) { await cmd(s, 120, x, 58, z, 0, 0); await cmd(s, 19); await cmd(s, 21, 600, 0); await cmd(s, 88); if (n > 4 && M._ec_vox_info(9) >= 64) break; } const y = (await extra(s, 979, x, z))[0]; await cmd(s, 120, x, y, z, 0, 0); await cmd(s, 19); }
const quick = (s, x, y, z, id) => cmd(s, 16, x, y, z, id);
async function growSection() {
  section('grow: a world in the middle of a game');
  for (const u of process.env.GROW_EVERY ? [] : QUICK ? [6] : [6, 3, 12]) {
    const R = await grown(CART, u), n = 'at u ' + u + ' of a mouth of kind ' + R.site.k + ': ';
    if (process.env.GROW_DEBUG) console.log(JSON.stringify(Object.assign({}, R, { h0: 0, h1: 0 })));
    check(R.before.ver === 1 && R.before.stone === 0 && R.asks === 4 && R.listed === 2 && R.after.ver === 2, n + 'GROW is offered for the world of land 1, asks once, and the world is land 2');
    check(R.lot0 !== R.lot1, n + 'where nobody has built, the new mouth stands');
    check(R.first.stone === 0 && R.after.stone === 0 && R.after.under === 1 && Math.abs(R.after.x - R.before.x) <= 20 && Math.abs(R.after.z - R.before.z) <= 20 && Math.abs(R.after.y - R.before.y) <= 12, n + 'one stands beside it, on the ground, in nobody\'s stone (' + JSON.stringify([R.before.x, R.before.y, R.before.z]) + ' ' + JSON.stringify([R.after.x, R.after.y, R.after.z]) + ')');
    check(R.after.deaths === R.before.deaths && R.after.warm >= R.before.warm - 40, n + 'unhurt (' + R.before.warm + ' ' + R.after.warm + ')');
    check(R.first.msg === R.grown && R.again.msg !== R.grown && R.first.flags === 0, n + 'it is told once');
    const slate = (h) => h.reduce((t, v, i) => t + (i % 6 === 0 && v === K.B_SLATE ? h[i + 1] : 0), 0);
    check(R.heaps1.filter((v, i) => i % 6 === 5 && v !== 0).length === 0 && R.before.slate + slate(R.heaps0) === R.after.slate + slate(R.heaps1) && slate(R.heaps0) === 5, n + 'the heap lies in no stone, or one has it (' + JSON.stringify(R.heaps1) + ', ' + R.after.slate + ' in the satchel)');
    check(R.lies.length === 3 && R.lies.slice(1).every((b) => b[3] === 0 && b[4] > 0) && R.home[0][3] === 0 && R.home[0][4] > 0 && R.home[0].join() === R.home0.join(), n + 'three bundles, each on the ground, the one at home where it was (' + JSON.stringify(R.lies.slice(1)) + ' ' + JSON.stringify(R.home[0]) + ')');
    check(R.cart > 0 && R.same === R.h0.length && R.t0 === R.t1 && R.t0.includes('11,') && R.wet0 === R.wet1 && R.wet0 > 4, n + 'at home nothing has changed: ' + R.same + ' of ' + R.h0.length + ' pieces, the cart, the water in the cellar (' + R.wet0 + ' ' + R.wet1 + '; ' + R.t1.slice(0, 80) + ')');
  }
  await everywhere(); if (process.env.GROW_EVERY) return;
  const c = await grown(mutate(CART, 'if (kp_fix == 0 || vox_ready() < 48) { return; }', 'if (kp_fix >= 0) { return; }'), 6);
  control(c.first.stone === 1 || c.after.stone === 1, 'a game that leaves the player where the land put a rock');
}
// wherever one stood on the ground of land 1, at a site of any of the seventeen kinds: the first tick after GROW puts one on firm ground near by, out of the stone and unhurt
async function everywhere() {
  const host = new Host(), s = await boot(host); await toTitle(s); await playWorld(s); await cmd(s, 88); await cmd(s, 33); const of = {}, bad = []; let n = 0, moved = 0, dear = 0;
  for (let q = 0; q < 14; q++) for (let lx = -q; lx <= q; lx++) for (let lz = -q; lz <= q; lz++) { if (Math.max(Math.abs(lx), Math.abs(lz)) !== q) continue; const e = await extra(s, 980, lx, lz); if (e[0] >= 0) (of[e[0]] = of[e[0]] || []).push(e); }
  for (const k of Object.keys(of)) {
    const [, x0, z0, x1, z1] = of[k][0]; await hop(s, (x0 + x1) >> 1, (z0 + z1) >> 1);
    for (let i = 0; i < (QUICK ? 6 : 24); i++) {
      const x = x0 + 2 + (i * 7919 + 3) % (x1 - x0 - 3), z = z0 + 2 + (i * 104729 + 5) % (z1 - z0 - 3); await cmd(s, 21, 600, 0); const y = (await extra(s, 981, x, z))[0], e = await extra(s, 978); dear = Math.max(dear, s.units); await run(s, 20, 0); const f = await extra(s, 978); n++;
      if (Math.abs(e[0] - x) + Math.abs(e[2] - z) + Math.abs(e[1] - y) > 0) moved++;
      if (f[3] !== 0 || (f[4] !== 1 && (await H.cellAt(s, f[0], f[1], f[2])) === 0 && (await H.cellAt(s, f[0], f[1] - 1, f[2])) === 0) || f[7] !== 0 || Math.max(Math.abs(f[0] - x), Math.abs(f[2] - z)) > 20 || f[1] < y - 13 || f[1] > y + 10) bad.push(k + ':' + [x, y, z, '>', f[0], f[1], f[2], 'stone', f[3], 'ground', f[4], 'deaths', f[7]].join(' '));
    }
  }
  // the dearest: one stood deep in a hill, eight heaps with one, and all of it is rock now
  for (let i = 0; i < 8; i++) await extra(s, 976, K.B_SLATE, 2, 0, 9, 0); const here = await extra(s, 978); await extra(s, 982, here[0], 12, here[2]); await extra(s, 978); const deep = s.units; await run(s, 20, 0); const up = await extra(s, 978);
  check(deep < 1500000 && dear < 1500000 && up[3] === 0, 'it never costs a tick more than the game has: ' + dear + ' units on the sites, ' + deep + ' deep in the rock');
  host.drv.unbind(); check(Object.keys(of).length >= 15 && bad.length === 0, 'at ' + n + ' places on sites of ' + Object.keys(of).length + ' kinds one stands on the ground after GROW (' + moved + ' were moved; ' + bad.slice(0, 4).join('; ') + ')');
}
async function makePins() {          // run with WORLDS_CART = the game of just before the caves
  if (+/const LL_NEWEST: i64 = (\d+);/.exec(CART)[1] !== 1) throw new Error('the pins are made by the game before the caves (WORLDS_CART)');
  const out = {}; for (const tag of TAGS) { out[tag] = await hashes(tag); delete out[tag].have; console.log('made ' + tag + ': land ' + out[tag].ver + ', seed ' + out[tag].seed + ', ' + out[tag].h.length + ' pieces, ' + new Set(out[tag].h).size + ' different'); }
  fs.writeFileSync(PINS, JSON.stringify(out) + '\n');
}

async function main() {
  M = await require(H.MODULE)(); H.setModule(M);
  if (process.argv.includes('--make-pins')) return makePins();
  const want = (n) => !ONLY || ONLY.includes(n);
  if (want('keep')) await keepSection();
  if (want('grow')) await growSection();
  console.log('cairnlight_grow_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ' checks)' : 'PASS (' + checks + ' checks)') + ' in ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
  process.exit(fails ? 1 : 0);
}
main().catch((e) => { console.log('FAIL exception: ' + (e && e.stack || e)); process.exit(1); });
