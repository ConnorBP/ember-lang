#!/usr/bin/env node
// cairnlight_places_test.cjs <REPO> <module.js> [--quick]
// THE LONG LAND, package ll-places: rule 2 of the land (caves with signs, keeper's stairs, twelve small places: long_caves2.ember, long_places2.ember) and what the game does with them
// (the light door, the pages, long_keeper.ember). Land checks run on the real files in a mini cart (cairnlight_land_lib.cjs) through the console's @land path; the door and the
// pages run in the whole game (a driver is appended, as the other game tests do). Every check has a control: a mutated rule that must fail it. ASCII only.
// Prints "cairnlight_places_test: PASS". What needs the rail carts (a cart that still rolls at the stub of old track) and the Gnawls and Rimers is marked AT THE JOIN.
'use strict';
const fs = require('fs');
const path = require('path');
const lib = require('./cairnlight_land_lib.cjs');
const L = require('./cairnlight_lib.cjs');
const { Bot, Host, BTN, bit } = require('./cairnlight_bot.cjs');
const Carts = require(path.join(path.resolve(process.argv[2] || '.'), 'tools', 'bundle_carts.cjs'));
const Bundle = require(path.join(path.resolve(process.argv[2] || '.'), 'web', 'console', 'cart_bundle.js'));
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const QUICK = process.argv.includes('--quick');
let fails = 0, checks = 0;
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok   ' + name); return !!ok; };
const control = async (name, mut, fn, seed) => { const s = await lib.session(REPO, MODULE, mut, seed); const passed = await fn(s); check(passed === false, 'control: ' + name + ' is caught'); };
const mutate = (file, from, to) => (t, n) => { if (n !== file) return undefined; if (t.split(from).length !== 2) throw new Error('control text not found exactly once in ' + file + ': ' + from); return t.replace(from, to); };

const B = { AIR: 0, SLATE: 3, WATER: 5, STONE: 8, CRATE: 18, ICE: 42, SKYIRON: 43, SIGN: 39, SLATEBRICK: 38, SNOW: 41, CRUST: 102, SLAG: 101, SHINE: 114, LDOOR: 115, WAYSTONE: 46, BOARDS: 12, SLUICE: 47, KEEL: 11 };
const LADDER = new Set([35, 92, 93, 94]);
const FREE = new Set([0, 5, 16, 19, 22, 23, 44, 45, 114, 20]);          // what one walks through or into: air, water, plants
const SIGNS = ['shine', 'mist', 'drip', 'step', 'gnaw'];
const PLACES = ['track', 'bridge', 'boat', 'charcoal', 'shadow tower', 'well', 'sluice', 'frozen ship', 'salt pan', 'grave', 'nest', 'arch'];
const SEEDS = Array.from({ length: QUICK ? 6 : 20 }, (_, i) => (i * 7919 + 11) % 100003);

// the sites of the lots round home for a seed
function sitesOf(s, R) {
  const out = [];
  for (let lx = -R; lx < R; lx++) for (let lz = -R; lz < R; lz++) { const o = s.site(lx, lz); if (o.k >= 0) out.push({ lx, lz, ...o }); }
  return out;
}
// a box of blocks as an accessor
function grid(s, x0, y0, z0, x1, y1, z1) {
  const v = s.box(x0, y0, z0, x1, y1, z1); const nz = z1 - z0 + 1, ny = y1 - y0 + 1;
  return { x0, y0, z0, x1, y1, z1, get: (x, y, z) => (x < x0 || x > x1 || y < y0 || y > y1 || z < z0 || z > z1) ? -1 : v[((x - x0) * nz + (z - z0)) * ny + (y - y0)],
    count: (id) => v.filter((q) => q === id).length, find: (id) => { for (let x = x0; x <= x1; x++) for (let z = z0; z <= z1; z++) for (let y = y0; y <= y1; y++) if (v[((x - x0) * nz + (z - z0)) * ny + (y - y0)] === id) return [x, y, z]; return null; } };
}
// can one walk from one of some cells to one of others: a step up of one at most, any way down, water is swum, a ladder climbed; `open` are blocks that count as air (the light door)
function walkable(g, starts, goals, open, all) {
  const free = (x, y, z) => { const b = g.get(x, y, z); return b >= 0 && (FREE.has(b) || LADDER.has(b) || (open && open.has(b))); };
  const swim = (x, y, z) => { const b = g.get(x, y, z); return b === B.WATER || LADDER.has(b); };
  const key = (x, y, z) => x + ',' + y + ',' + z; const want = new Set(goals.map((q) => key(...q))), seen = new Set(starts.map((q) => key(...q))), q = starts.slice();
  while (q.length) {
    const [x, y, z] = q.shift(); if (all) all.push([x, y, z]); if (want.has(key(x, y, z))) return true;
    const push = (a, b, c) => { const k = key(a, b, c); if (!seen.has(k) && free(a, b, c) && free(a, b + 1, c)) { seen.add(k); q.push([a, b, c]); } };
    if (free(x, y - 1, z) && !swim(x, y, z)) { push(x, y - 1, z); continue; }
    if (swim(x, y, z)) { push(x, y + 1, z); push(x, y - 1, z); }
    for (const [dx, dz] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) { push(x + dx, y, z + dz); if (free(x, y + 2, z)) push(x + dx, y + 1, z + dz); }
  }
  return false;
}
function reached(g, starts) { const all = []; walkable({ get: g.get }, starts, [], null, all); return all; }
// the frame of a cave site: the cell u along the way and v across it
const cell = (o, u, v) => [o.x + o.dx * u + o.dz * v, o.z + o.dz * u + o.dx * v];
function caveBox(s, o, ym) {
  const a = cell(o, -11, -10), b = cell(o, 29, 10); const F = o.k === 3 ? o.y - 7 : o.y - o.a;
  return grid(s, Math.min(a[0], b[0]), Math.max(0, F - 5), Math.min(a[1], b[1]), Math.max(a[0], b[0]), o.y + 9, Math.max(a[1], b[1]));
}
const surfaceOf = (g, x, z) => { for (let y = g.y1; y >= g.y0; y--) { const b = g.get(x, y, z); if (b > 0 && !FREE.has(b)) return y; } return g.y0; };


// ---- the whole game, for the light door and the pages: the game's own files with a driver (as the kegs test does) ----
const DRIVER = `
@on_tick
fn tick() {
    let op: i64 = load(50); if (op != 0) { save(50, 0); }
    if (op == 1) { g_world = 3; wd_put(g_wd_cur, WF_VER, 2); vox_land(2); ll_load_blocks(); ll_load(); ll_new(); g_ll_seed = load(51); tracen(vox_endless(load(51))); }
    if (op == 2) { g_px = load(51) * 256 + 128; g_py = load(52) * 256; g_pz = load(53) * 256 + 128; g_yaw16 = 0; g_pitch16 = 0; view_setup(eye_x(), eye_y(), eye_z(), 0, 0, false); tracen(vox_ready()); }
    if (op == 3) { for (let mut i: i64 = 0; i < load(51); i += 1) { g_time += 1; kp_tick(); } tracen(kp_i); tracen(kp_open); }
    if (op == 4) { tracen(vox_get(load(51), load(52), load(53))); }
    if (op == 5) { vox_set(load(51), load(52), load(53), load(54)); }
    if (op == 6) { tracen(vox_light(load(51), load(52), load(53))); }
    if (op == 7) { g_time = load(51); }
    if (op == 8) { lamp_moving(load(51) * 256 + 128, load(52) * 256, load(53) * 256 + 128, load(54), load(55)); }
    if (op == 9) { tracen(kp_use(load(51), load(52), load(53), load(54)) ? 1 : 0); tracen(kp_page); tracen(inv_count(I_SKYIRON)); tracen(inv_count(I_BRONZE)); kp_pt = 0; kp_page = 0 - 1; }
    if (op == 10) { kp_new(); }
    if (op == 11) { tracen(inv_add_n(load(51), load(52))); }
    if (op == 12) { g_px = load(51) * 256 + 128; g_py = load(52) * 256; g_pz = load(53) * 256 + 128; g_home = 1; g_home_x = load(51); g_home_y = load(52) - 1; g_home_z = load(53); player_place(); kp_load(); }
    if (op == 14) { tracen(kp_real(4) ? 1 : 0); tracen(kp_k[4]); }
    if (op == 15) { g_ll_cap = load(51); wd_put(g_wd_cur, WF_VER, load(51)); vox_land(load(51)); }
    if (op == 16) { tracen(kp_glow[4]); }
    if (op == 17) { g_inv_id[0] = load(51); g_inv_n[0] = load(51) != 0 ? 1 : 0; g_sel = 0; fi_ps = load(52) != 0 ? FP_HAND : FP_EMPTY; }
    if (op == 18) { g_px = load(51) * 256 + 128; g_py = load(52) * 256; g_pz = load(53) * 256 + 128; }
    if (op == 19) { g_ll_seed = g_ll_seed; kp_crate_extra(load(51), load(52)); tracen(inv_count(I_COPPER)); tracen(inv_count(I_SHARD)); tracen(inv_count(I_CLAY)); tracen(inv_count(I_CHITIN)); }
    if (op == 20) { kp_dug(load(51), load(52), load(53), load(54)); tracen(c_count_kind(K_RIMER)); }
    if (op == 21) { vox_set(load(51), load(52) - 1, load(53), 42); vox_set(load(51), load(52) - 2, load(53), load(54)); g_px = load(51) * 256 + 128; g_py = load(52) * 256; g_pz = load(53) * 256 + 128; g_ground = 1; for (let mut i21: i64 = 0; i21 < 60; i21 += 1) { ice_tick(); } tracen(vox_get(load(51), load(52) - 1, load(53))); }
    if (op == 22) { creatures_clear(false); g_px = load(51) * 256 + 128; g_py = load(52) * 256; g_pz = load(53) * 256 + 1500; let i22: i64 = c_add(K_RIMER, load(51) * 256 + 128, load(52) * 256, load(53) * 256 + 128); think_rimer(i22); tracen(c_count_kind(K_RIMER)); creatures_clear(false); }
    if (op == 13) { tracen(g_py >> 8); tracen(g_home_y); }
}
`;
let M;
async function buildGame(mut) {
  const files = Carts.readParts(path.join(REPO, 'console', 'carts', 'cairnlight'));
  if (!files['main.ember'].includes('@on_tick\nfn tick() {')) throw new Error('no cart tick');
  files['main.ember'] = files['main.ember'].replace('@on_tick\nfn tick() {', 'fn cl_inner() {');
  files['zz_driver.ember'] = DRIVER + L.helpers(Object.values(files).join('\n'));
  files['main.ember'] += '\nimport "zz_driver.ember";\n';
  if (mut) { if (files['long_keeper.ember'].split(mut[0]).length !== 2) throw new Error('control text not found exactly once: ' + mut[0]); files['long_keeper.ember'] = files['long_keeper.ember'].replace(mut[0], mut[1]); }
  const b = Bundle.bundle({ files, entry: 'main.ember' });
  if (b.rows.length) throw new Error(b.rows.map((r) => r.path + ':' + r.line + ': ' + r.msg).join('\n'));
  return b.text;
}
function game(text, seed) {
  const g = { s: new L.Sess(M) }; g.s.start(text, 42);
  g.cmd = (op, ...a) => {
    g.s.cmd(op, a[0], a[1], a[2], a[3], a[4]); if (a[5] !== undefined) g.s.setSlot(56, a[5]);
    const rc = M._ec_tick_ex(0, 0, 0, 0, 0); if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    const txt = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()); M._ec_log_clear();
    return txt.split('\n').filter((l) => /^-?\d+$/.test(l)).map(Number);
  };
  g.cmd(1, seed);
  return g;
}
// a keeper's stair: the cell u along and v across, and the door
async function doorTests(text, o, label) {
  const g = game(text, o.seed); const F = o.y - 7; const c = (u, v) => cell(o, u, v);
  const front = c(-3, 0);
  for (let i = 0; i < 3000 && g.cmd(2, front[0], o.y + 1, front[1])[0] < 64; i++);
  for (let i = 0; i < 400 && g.cmd(3, 1)[0] < 9; i++);          // the nine lots round the player are copied one a tick
  const d = c(16, 0), here = c(15, 0), side = c(15, 1);
  const nine = (id) => { for (let v = -1; v <= 1; v++) for (let y = 0; y < 3; y++) { const q = c(16, v); if (g.cmd(4, q[0], F + y, q[1])[0] !== id) return false; } return true; }; const open = () => nine(0), shut = () => nine(B.LDOOR);
  const tick = (n) => { for (let i = 0; i < n; i += 8) g.cmd(3, 8); };
  const stand = (u) => { const q = c(u, 0); g.cmd(2, q[0], F, q[1]); };
  g.cmd(7, 26000);          // night
  stand(8); tick(64); const out = { dark: shut() };
  const put = (u, v, y, b) => { const q = c(u, v); g.cmd(5, q[0], y, q[1], b); };
  const results = { label, dark: out.dark };
  if (process.env.DBG) console.log('door cell', d, 'F', F, 'blocks', g.cmd(4, d[0], F, d[1]), g.cmd(4, d[0], F + 1, d[1]), g.cmd(4, d[0], F, c(16, 1)[1]), 'kp', g.cmd(3, 1), 'light', g.cmd(6, here[0], F + 1, here[1]));
  put(14, 1, F + 1, 30 /* B_LAMP */); tick(64); results.lamp = open();
  put(14, 1, F + 1, 0); tick(64); results.lampOff = shut();
  put(14, 1, F, 101 /* B_SLAG */); tick(64); results.slag = open(); put(14, 1, F, 3); tick(64);
  put(14, 1, F, 111 /* B_BLAZE */); tick(64); results.blaze = open(); put(14, 1, F, 3); tick(64);
  results.afterAll = shut();
  g.cmd(8, here[0], F + 1, here[1], 12, 11); tick(8); results.boat = open(); tick(120); results.boatOff = shut();
  g.cmd(7, 0);          // day: a shaft to the sun down the corridor
  for (let y = F + 3; y < 63; y++) put(15, 0, y, 0);
  tick(64); results.sun = open();
  g.cmd(7, 26000); tick(64); results.sunDark = shut();
  // what one carries: a lamp in the hand warms the sun step by step down the corridor and opens the door; the pot does it from nearer
  const glow = () => g.cmd(16)[0]; g.cmd(17, 30, 0); stand(4); tick(16); const g1 = glow(); stand(6); tick(16); const g2 = glow(), still = shut(); stand(10); tick(64);
  results.carried = g1 === 1 && g2 === 2 && still && open(); g.cmd(17, 0, 0); tick(64); results.carriedOff = shut();
  g.cmd(17, 0, 1); stand(8); tick(64); const far = shut(); stand(14); tick(64); results.pot = far && open(); g.cmd(17, 0, 0); tick(64); results.potOff = shut();
  // nobody is locked in: with the light gone it stays open while one is in the room, opens for one who is in it (a load), stands open round one who is in the doorway, and shuts when he has left
  g.cmd(17, 30, 0); stand(12); tick(64); stand(20); g.cmd(17, 0, 0); tick(160); results.stays = open(); stand(10); tick(64); results.left = shut();
  stand(20); tick(64); results.inside = open(); const q = c(16, 0); g.cmd(18, q[0], F, q[1]); tick(160); results.doorway = open(); stand(12); tick(64); results.gone = shut();
  return results;
}

// ---- as a player meets it: the whole game with buttons, saved to its store and started again ----
const PLAY_OPS = `
    if (op == 600) { tracen(g_ll_seed); tracen(kp_page); tracen(kp_i); tracen(kp_open); tracen(g_px); tracen(g_py); tracen(g_pz); }
    if (op == 601) { for (let mut i: i64 = 0; i < 24; i += 1) { g_inv_id[i] = 0; g_inv_n[i] = 0; } g_inv_id[0] = load(51); g_inv_n[0] = load(52); g_sel = load(53); fi_ps = FP_EMPTY; }
    if (op == 602) { g_time = load(51); g_warm = 600; }
    if (op == 603) { let mut n603: i64 = 0; for (let mut i: i64 = 0; i < 24; i += 1) { n603 += g_inv_n[i]; } tracen(n603); tracen(inv_count(I_SKYIRON)); tracen(inv_count(I_BRONZE)); tracen(inv_count(B_LAMP)); }
`;
async function playRun() {
  const host = new Host(); const CART = L.cartSource(REPO), K = {}; for (const m of CART.matchAll(/const ([A-Z][A-Z0-9_]*): i64 = (-?\d+);/g)) K[m[1]] = +m[2];
  const boot = async (seed) => { const b = new Bot(M, host, K); await b.boot(CART, { ops: PLAY_OPS, seed }); await b.toTitle(); await b.idle(5); await b.press(BTN.A, 5); return b; };
  const get = async (b, x, y, z) => (await b.cmd(14, x, y, z, 0))[0];
  const stand = async (b, x, y, z, yaw) => { for (let i = 0; i < 3000; i++) { await b.cmd(120, x, y, z, yaw, 0); await b.cmd(21, 600, 0); if (i > 6 && (await b.cmd(121, x, z))[0] >= 64) return; } throw new Error('the land never got ready'); };
  let b = await boot(); const seed = (await b.cmd(600))[0]; const s = await lib.session(REPO, MODULE, undefined, seed); let o = null;
  for (let r = 0; r < 20 && !o; r++) for (let lx = -r; lx <= r && !o; lx++) for (let lz = -r; lz <= r && !o; lz++) if (Math.max(Math.abs(lx), Math.abs(lz)) === r) { const q = s.site(lx, lz); if (q.k === 3) o = q; }
  if (!o) throw new Error('no stair within 20 lots');
  const F = o.y - 7, yaw = o.dx === 1 ? 16384 : (o.dx === -1 ? 49152 : (o.dz === 1 ? 0 : 32768)); const c = (u, v) => cell(o, u, v), out = {};
  const u = async () => { const e = await b.cmd(600); return ((e[4] - o.x * 256 - 128) * o.dx + (e[6] - o.z * 256 - 128) * o.dz) / 256; };
  const door = async () => { const q = c(16, 0); return get(b, q[0], F, q[1]); };
  const ahead = async (to, max, back) => { for (let i = 0; i < max; i++) { await b.raw(0, 0, back ? 127 : -127, 0, 0); if ((i & 7) === 0) { const w = await u(); if (back ? w <= to : w >= to) return true; } } return false; };
  const p0 = c(-5, 0); await stand(b, p0[0], o.y + 1, p0[1], yaw); await b.cmd(602, 27000); for (let i = 0; i < 60 && (await b.cmd(600))[2] < 9; i++) await b.idle(4);
  // empty hands at night: the way ends at the stone
  await b.cmd(601, 0, 0, 0); await ahead(30, 500); out.stops = (await u()) < 15.8 && (await door()) === B.LDOOR;
  // a lamp in the hand: it opens before one touches it, and one walks in
  await ahead(2, 400, true); await b.cmd(601, 30, 1, 0); let opened = false; for (let i = 0; i < 500; i++) { await b.raw(0, 0, -127, 0, 0); if ((i & 3) === 0) { const w = await u(); if (!opened && (await door()) === 0) opened = w < 15; if (w > 21.5) break; } } out.opened = opened; out.inside = (await u()) > 21;
  // the page on the desk with USE, its part once, any button puts it away
  const read = async () => { const q = c(24, 0); await b.lookAt(q[0] + 0.5, F + 0.95, q[1] + 0.5); await b.press(BTN.L2, 3); const pg = (await b.cmd(600))[1]; await b.idle(24); await b.press(BTN.A, 3); return { pg, shut: (await b.cmd(600))[1], bag: await b.cmd(603) }; };
  const near = c(22, 0); const r1 = await read(), r2 = await read(); out.page = r1.pg === (o.h >> 2) % 24 && r1.shut === -1; out.part = r1.bag[1] === 1 && r1.bag[2] === 3 && r2.pg === r1.pg && r2.bag[1] === 1 && r2.bag[2] === 3;
  // the crate: a cache that pays once
  const crate = async () => { const q = c(18, 3), w = c(19, 1); await b.cmd(120, w[0], F, w[1], 0, 0); await b.idle(4); const n0 = (await b.cmd(603))[0]; await b.lookAt(q[0] + 0.5, F + 0.6, q[1] + 0.5); await b.press(BTN.L2, 6); const n1 = (await b.cmd(603))[0]; await b.press(BTN.B, 6); await b.press(BTN.B, 6); return n1 - n0; };
  const c1 = await crate(), c2 = await crate(); out.cache = c1 > 0 && c2 === 0;
  // the lamp is gone: nobody is locked in, and it shuts behind one who leaves
  await b.cmd(601, 0, 0, 0); await b.idle(200); out.stays = (await door()) === 0; await b.cmd(120, near[0], F, near[1], yaw, 0); await b.idle(3); await b.look(yaw, 0); out.leaves = await ahead(12, 600, true); await b.idle(200); out.shuts = (await door()) === B.LDOOR;
  // saved, the program ends, a new start: the part and the cache stay taken, and one who wakes in the room can leave it
  await b.cmd(120, near[0], F, near[1], yaw, 0); await b.idle(120); await b.cmd(17); await b.idle(40); out.saved = await b.flush(); for (let i = 0; i < 16; i++) host.saves.set(i, M.HEAP32[(M._ec_saves() >> 2) + i]);
  b = await boot(77); for (let i = 0; i < 600 && (await b.cmd(121, near[0], near[1]))[0] < 64; i++); await b.idle(60); out.same = (await b.cmd(600))[0] === seed && (await u()) > 20;
  await b.cmd(601, 0, 0, 0); await b.cmd(120, near[0], F, near[1], yaw, 0); await b.idle(40); const r3 = await read(); out.partOnce = r3.pg === r1.pg && r3.bag[1] === 0 && r3.bag[2] === 0; out.cacheOnce = (await crate()) === 0; out.notLocked = (await door()) === 0;
  out.log = b.maxUnits < 2000000;
  return out;
}

async function main() {
  const s0 = await lib.session(REPO, MODULE, undefined, 7);
  // 1. the sites: all five signs and twelve places turn up on 20 seeds; each stands wholly in its lot, in a lot rule 1 left empty, and no place has the kind of one of its eight neighbours
  const seen = new Set(); let outside = 0, onRule1 = 0, twins = 0, total = 0, sites = [];
  for (const seed of SEEDS) {
    const s = await lib.session(REPO, MODULE, undefined, seed);
    const list = sitesOf(s, QUICK ? 5 : 8); total += list.length;
    for (const o of list) {
      seen.add(o.k);
      if (o.x0 < o.lx * 64 || o.x1 >= o.lx * 64 + 64 || o.z0 < o.lz * 64 || o.z1 >= o.lz * 64 + 64) outside++;
      if (s.op(11, o.lx * 64, o.lz * 64)[0] >= 0) onRule1++;
      if (o.k >= 8) for (const [dx, dz] of [[1, 0], [-1, 0], [0, 1], [0, -1], [1, 1], [1, -1], [-1, 1], [-1, -1]]) { if (s.site(o.lx + dx, o.lz + dz).k === o.k) twins++; }
      sites.push({ seed, ...o });
    }
  }
  check([0, 1, 2, 3, 4].every((k) => seen.has(k)), 'all five signs turn up: ' + SIGNS.filter((n, k) => seen.has(k)).join(', '));
  check(PLACES.every((n, k) => seen.has(8 + k)), 'all twelve small places turn up: ' + PLACES.filter((n, k) => seen.has(8 + k)).length + ' of 12, ' + total + ' sites in ' + SEEDS.length + ' lands');
  check(outside === 0, 'every site lies wholly in its lot of 64 x 64 (so in its region of 512): ' + outside + ' outside');
  check(onRule1 === 0, 'no site stands in a lot where rule 1 has a place: ' + onRule1);
  check(twins === 0, 'a place is never the kind of one of its eight neighbours: ' + twins + ' twins');
  // the three huts of home stand outside the lots of rule 1 (the first goal of the game sends you to one): no site comes near them
  { const near = async (s) => { let n = 0; for (let i = 0; i < 3; i++) { const h = s.op(9, 5, i); for (let dx = -1; dx <= 1; dx++) for (let dz = -1; dz <= 1; dz++) { const o = s.site(Math.floor(h[0] / 64) + dx, Math.floor(h[2] / 64) + dz); if (o.k >= 0 && h[0] + 3 >= o.x0 && h[0] - 3 <= o.x1 && h[2] + 3 >= o.z0 && h[2] - 8 <= o.z1) n++; } } return n; };
    const lands = SEEDS.concat([55444, 110877, 126715]); let n = 0, c = 0; const blind = mutate('long_caves2.ember', '    ll_hh_make();\n    for (let mut i: i64 = 0; i < 3; i += 1) { if (max(', '    ll_hh_make();\n    for (let mut i: i64 = 0; i < 0; i += 1) { if (max(');
    for (const seed of lands) { n += await near(await lib.session(REPO, MODULE, undefined, seed)); c += await near(await lib.session(REPO, MODULE, blind, seed)); }
    check(n === 0, 'no site stands on a hut of home: ' + n + ' in ' + lands.length + ' lands'); check(c > 0, 'control: a rule that does not ask for the huts is caught (' + c + ')'); }

  // 2. rule 2 only adds: the pieces of rule 1 and of rule 2 are the same outside the box of the site, in 600 pieces; a piece with a site differs (it is written)
  {
    const a = await lib.session(REPO, MODULE, undefined, 5); a.cap(1);
    const b = await lib.session(REPO, MODULE, undefined, 5);
    const M5 = 5;          // a tree whose foot is in a site is taken away with its crown, which reaches a few blocks beyond it: that margin is looked at below
    const lots = sitesOf(b, 6).slice(0, QUICK ? 10 : 38); let pieces = 0, bad = 0, changed = 0, silent = 0;
    for (const o of lots) {
      a.settle(o.x, o.z, 112); b.settle(o.x, o.z, 112);
      for (let i = 0; i < 4; i++) for (let j = 0; j < 4; j++) {
        const x0 = o.lx * 64 + i * 16, z0 = o.lz * 64 + j * 16; pieces++;
        if (a.hashEx(x0, z0, o.x0 - M5, o.z0 - M5, o.x1 + M5, o.z1 + M5) !== b.hashEx(x0, z0, o.x0 - M5, o.z0 - M5, o.x1 + M5, o.z1 + M5)) bad++;
        const inBox = x0 + 15 >= o.x0 && x0 <= o.x1 && z0 + 15 >= o.z0 && z0 <= o.z1;
        if (inBox) { if (a.hashEx(x0, z0, 1 << 30, 1 << 30, 1 << 30, 1 << 30) !== b.hashEx(x0, z0, 1 << 30, 1 << 30, 1 << 30, 1 << 30)) changed++; else silent++; }
      }
    }
    let wrong = 0, trees = 0;          // in the margin only the leaves, wood and snow of a cleared tree may go (to air); nothing else, and nothing is added
    for (const o of lots.slice(0, QUICK ? 3 : 8)) {
      const ga = grid(a, o.lx * 64, 0, o.lz * 64, o.lx * 64 + 63, 63, o.lz * 64 + 63), gb = grid(b, o.lx * 64, 0, o.lz * 64, o.lx * 64 + 63, 63, o.lz * 64 + 63);
      for (let x = ga.x0; x <= ga.x1; x++) for (let z = ga.z0; z <= ga.z1; z++) {
        if (x >= o.x0 && x <= o.x1 && z >= o.z0 && z <= o.z1) continue;
        for (let y = 0; y < 64; y++) { const p = ga.get(x, y, z), q = gb.get(x, y, z); if (p !== q) { if (q === 0 && (p === 98 || p === 6 || p === 7)) trees++; else wrong++; } }
      }
    }
    check(wrong === 0, 'outside the boxes of the sites rule 2 only takes cleared trees away (' + trees + ' blocks), nothing else: ' + wrong + ' other changes');
    check(bad === 0, 'rule 1 and rule 2 make the same blocks outside the boxes of the sites (and the crowns of the trees it clears, 5 blocks) in ' + pieces + ' pieces (' + bad + ' differ)');
    check(changed > 0 && silent <= changed * 0.6, 'the pieces that hold a site are written by rule 2: ' + changed + ' changed, ' + silent + ' not');
    await control('a rule 2 that writes one block outside its box', mutate('long_places2.ember', '    ll_px0 = x0; ll_pz0 = z0;\n    if (lq_k[s] < 8)', '    ll_px0 = x0; ll_pz0 = z0; ll_s(lq_x1[s] + 9, 30, z0 + 5, B_CRATE); ll_s(lq_x0[s] - 9, 30, z0 + 5, B_CRATE); ll_s(x0 + 5, 30, lq_z1[s] + 9, B_CRATE); ll_s(x0 + 5, 30, lq_z0[s] - 9, B_CRATE);\n    if (lq_k[s] < 8)'), async (c) => {
      const o = lots[0]; const a2 = await lib.session(REPO, MODULE, undefined, 5); a2.cap(1); a2.settle(o.x, o.z, 112); c.settle(o.x, o.z, 112);
      for (let i = 0; i < 4; i++) for (let j = 0; j < 4; j++) { const x0 = o.lx * 64 + i * 16, z0 = o.lz * 64 + j * 16; if (a2.hashEx(x0, z0, o.x0 - M5, o.z0 - M5, o.x1 + M5, o.z1 + M5) !== c.hashEx(x0, z0, o.x0 - M5, o.z0 - M5, o.x1 + M5, o.z1 + M5)) return false; }
      return true;
    }, 5);
  }

  // 3. each sign tells the truth about its hall, and the hall can be reached
  const sx = await lib.session(REPO, MODULE, undefined, 5);
  const caves = sites.filter((q) => q.seed === SEEDS[0] && q.k < 5); void caves;
  const byKind = (k) => sites.filter((q) => q.k === k);
  const world = async (o) => { const s = await lib.session(REPO, MODULE, undefined, o.seed); s.settle(o.x, o.z, 112); s.settle(cell(o, 14, 0)[0], cell(o, 14, 0)[1], 112); return s; };
  const outsideOf = (g, o) => { const r = []; const at = (u, v) => { const p = cell(o, u, v); let y = o.y + 8; while (y > g.y0 && FREE.has(g.get(p[0], y - 1, p[1]))) y--; r.push([p[0], y, p[1]]); }; for (let v = -9; v <= 9; v++) at(-10, v); for (let u = -9; u <= -3; u++) { at(u, -9); at(u, 9); } return r; };
  const CRATE_AT = [[25, 0], [24, 2], [25, 2], [18, 3], [25, 0]], BESIDE = [[24, 0], [23, 2], [24, 2], [18, 2], [23, 0]];
  const promise = async (o) => {
    const s = await world(o); const g = caveBox(s, o); const F = o.y - o.a; const at = (u, v, y) => { const p = cell(o, u, v); return g.get(p[0], y, p[1]); };
    const out = { ok: true, why: '' }; const need = (c, m) => { if (!c) { out.ok = false; out.why += m + '; '; } };
    const n = (id, u0, u1, y0, y1) => { let c = 0; for (let u = u0; u <= u1; u++) for (let v = -7; v <= 7; v++) for (let y = y0; y <= y1; y++) if (at(u, v, y) === id) c++; return c; };
    need(at(CRATE_AT[o.k][0], CRATE_AT[o.k][1], F) === B.CRATE, 'crate');
    // the face: a hole that one looks into, dark behind it because the way goes down at once
    let hole = 0; for (let v = -3; v <= 3; v++) for (let y = o.y; y <= o.y + 5; y++) if (FREE.has(at(1, v, y))) hole++; need(hole >= 9, 'a hole in the face: ' + hole);
    need(!FREE.has(at(7, 0, o.y)) && !FREE.has(at(7, 1, o.y + 1)), 'dark behind it');
    // what one sees from outside, and what is inside: the same word twice
    if (o.k === 0) { need(n(B.STONE, -1, 5, o.y, o.y + 7) >= 6, 'emberstone in the lips'); need(n(B.STONE, 15, 25, F - 1, F + 5) >= 8, 'the pillar'); if (o.b === 7) need(n(B.SLAG, 17, 23, F - 1, F - 1) >= 10, 'slag'); }
    if (o.k === 1) { need(n(42, -1, 1, o.y, o.y + 5) >= 7, 'ice round the hole'); need(n(42, 25, 27, F, F + 4) >= 15 && at(27, -1, F + 2) === B.STONE && at(27, 1, F + 2) === B.STONE && at(27, 0, F + 1) === B.SKYIRON && at(27, 0, F) === B.SKYIRON && at(26, 0, F + 1) === 42, 'the wall of ice and what it holds'); }
    if (o.k === 2) { need(n(7, -2, 1, o.y, o.y + 6) >= 9, 'green in the arch'); need(n(B.WATER, 15, 24, F - 2, F - 1) >= 60, 'the lake'); need(at(20, 0, F + 1) === B.STONE, 'the light on the island'); }
    if (o.k === 4) { need(n(102, -6, 0, o.y - 1, o.y + 6) >= 14, 'ribs before the hole'); need(n(102, 15, 27, F, F + 5) >= 70 && at(25, 1, F + 2) === B.STONE && at(25, -1, F + 2) === B.STONE, 'the ribs, the skull and its eyes'); }
    const starts = outsideOf(g, o), end = [cell(o, ...BESIDE[o.k])[0], F, cell(o, ...BESIDE[o.k])[1]];
    if (o.k === 3) {
      let door = 0; for (let v = -1; v <= 1; v++) for (let y = F; y < F + 3; y++) if (at(16, v, y) === B.LDOOR) door++; need(door === 9, 'the light door: ' + door);
      need(at(24, 0, F) === 97, 'the desk'); need(at(-3, 3, o.y + 3) === 31 && at(-3, -3, o.y + 3) === 31, 'a dead lamp on each post');
      const L1 = new Set([B.LDOOR]); need(!walkable(g, starts, [end], null) && walkable(g, starts, [end], L1) && walkable(g, [end], starts, L1), 'the door is the way in, and the way out');
      // nobody digs round the door: from the corridor through everything that can be dug one does not come into the room
      const hard = new Set([9, B.LDOOR, -1]); const seen = new Set(), q = [[8, 0, F]]; let got = false; const key = (u, v, y) => u + ',' + v + ',' + y; seen.add(key(8, 0, F));
      while (q.length && !got) { const [u, v, y] = q.shift(); if (u >= 17 && u <= 24 && Math.abs(v) <= 3 && y >= F && y <= F + 3) { got = true; break; } for (const [a, b, c] of [[1, 0, 0], [-1, 0, 0], [0, 1, 0], [0, -1, 0], [0, 0, 1], [0, 0, -1]]) { const w = [u + a, v + b, y + c]; if (w[0] < -5 || w[0] > 28 || Math.abs(w[1]) > 7 || w[2] < F - 3 || w[2] > F + 8 || seen.has(key(...w)) || hard.has(at(w[0], w[1], w[2]))) continue; seen.add(key(...w)); q.push(w); } }
      need(!got, 'the room can be dug into');
      return out;
    }
    need(walkable(g, starts, [end], null), 'the hall cannot be reached'); need(walkable(g, [end], starts, null), 'no way out of the hall');
    return out;
  };
  for (let k = 0; k < 5; k++) {
    const list = byKind(k).slice(0, QUICK ? 2 : 20); let allOk = true, why = '';
    for (const o of list) { const r = await promise(o); if (!r.ok) { allOk = false; why += '[' + o.seed + ' ' + o.lx + ',' + o.lz + ': ' + r.why + '] '; } }
    check(list.length > 0 && allOk, 'the sign "' + SIGNS[k] + '" is true for the hall behind it, one walks in and out (' + list.length + ' mouths) ' + why);
  }
  const promised = async (c, k) => { const o = byKind(k)[0]; const w = world; void w; c.settle(o.x, o.z, 112); c.settle(cell(o, 14, 0)[0], cell(o, 14, 0)[1], 112); const old = lib.session; lib.session = async () => c; const r = await promise(o); lib.session = old; return r.ok; };
  await control('a hall whose way ends in rock', mutate('long_caves2.ember', '        if (u > 2) { q_box(u, u, c - 1, c + 1, l, l + (u <= 6 ? 3 : 2), 0); }', '        if (u > 2 && u != 11) { q_box(u, u, c - 1, c + 1, l, l + (u <= 6 ? 3 : 2), 0); }'), (c) => promised(c, 0), byKind(0)[0].seed);
  await control('a keeper\'s room in brick that one digs into', mutate('long_caves2.ember', 'let c: i64 = B_CAIRN;\n    lq_steps();', 'let c: i64 = B_SLATEBRICK;\n    lq_steps();'), (c) => promised(c, 3), byKind(3)[0].seed);
  await control('a lake without its island', mutate('long_caves2.ember', 'q_set(LQ_HU, 0, q_f + 1, B_STONE);', ''), (c) => promised(c, 2), byKind(2)[0].seed);

  // 3b. no cave and no small place lets river or lake run out by itself when it is made: the console's open-water check (op 32 of the driver) over the box of each site
  {
    let n = 0, bad = 0, where = '';
    for (const o of sites.filter((q) => (q.seed === SEEDS[0] || q.seed === SEEDS[1])).slice(0, QUICK ? 30 : 80)) {
      const s = await lib.session(REPO, MODULE, undefined, o.seed); s.settle(o.x, o.z, 112); s.settle(cell(o, 14, 0)[0], cell(o, 14, 0)[1], 112);
      const r = s.op(32, o.x0 - 2, o.z0 - 2, o.x1 + 2, o.z1 + 2); n += r[0]; if (r[1] > 0) { bad += r[1]; where += ' [' + o.seed + ' kind ' + o.k + ' ' + r.slice(2, 5).join(',') + ']'; }
    }
    check(n > 0 && bad === 0, 'no site lets water run out by itself: ' + n + ' water cells looked at, ' + bad + ' open' + where);
    const ponds = sites.filter((q) => q.k === 10).slice(0, 40); let leaks = 0;          // (a way of rule 1 passes under some of them: without the wall of earth they run out)
    for (const seed of new Set(ponds.map((q) => q.seed))) {
      if (leaks > 0) break;
      const c = await lib.session(REPO, MODULE, mutate('long_places2.ember', '    pl_disc(66, 0 - 4, 0 - 2, B_LOAM); pl_disc(50', '    pl_disc(50'), seed);
      for (const o of ponds.filter((q) => q.seed === seed)) { c.settle(o.x, o.z, 112); if (c.op(32, o.x0 - 2, o.z0 - 2, o.x1 + 2, o.z1 + 2)[1] > 0) { leaks++; break; } }
    }
    check(leaks > 0, 'control: a pond without its wall of earth is caught where a way of rule 1 passes it');
  }
  // 4. what each small place holds, and a crate to take
  for (let k = 8; k < 20; k++) {
    const list = byKind(k).slice(0, QUICK ? 1 : 20); let allOk = true, why = '';
    for (const o of list) {
      const s = await lib.session(REPO, MODULE, undefined, o.seed); s.settle(o.x, o.z, 112);
      const g = grid(s, o.x - 12, o.y - 12, o.z - 12, o.x + 12, o.y + 14, o.z + 12);
      const at = (x, y, z) => g.get(o.x + x, o.y + y, o.z + z); const crates = g.count(B.CRATE); let ok = crates === 1 || (k === 8 + 9 && crates === 0) || (k === 8 + 11 && crates === 0);          // (the grave holds a page, the arch nothing)
      if (k === 8) ok = ok && g.count(117) === 18;          // a line of old track
      if (k === 8 + 1) ok = ok && at(2, 0, 1) === B.CRATE && at(-1, -1, 0) === 0 && at(0, -1, 0) === 0 && at(-3, -7, 3) === 94 && g.count(B.WATER) >= 100;          // the crate on the pier beyond the gap, a pool under it, the ladder out of it
      if (k === 8 + 2) ok = ok && at(-3, -2, 0) === B.CRATE && at(-3, -1, 0) === B.WATER && at(0, 5, 0) === 6;
      if (k === 8 + 3) ok = ok && g.count(B.STONE) >= 7 && g.count(100) >= 60;
      if (k === 8 + 4) ok = ok && g.get(o.a, o.y - 2, o.c) === B.CRATE && g.get(o.a, o.y, o.c) === 0 && g.get(o.a, o.y - 1, o.c) > 0 && [0, 1, 2, 3, 4, 5, 6, 7, 8].filter((i) => [-1, 1].every((q) => at(i === 8 ? 0 : (i & 1) * 2 - 1, i === 8 ? 0 : 7 - (i >> 1) * 2, q) === 100)).length === o.e && g.count(100) === 2 * o.e;
      if (k === 8 + 5) ok = ok && g.count(B.WATER) >= 1 && g.count(114) >= 5 && at(-2, -7, -6) === B.CRATE;
      if (k === 8 + 6) ok = ok && at(6, -2, 0) === B.SLUICE && at(7, -2, 0) === B.WATER && at(4, -2, 0) === 0;
      if (k === 8 + 7) ok = ok && g.count(42) >= 40 && at(0, 10, 0) === 6 && at(-4, 3, 0) === B.CRATE && g.count(B.SKYIRON) === 2;
      if (k === 8 + 8) ok = ok && g.count(102) >= 150;
      if (k === 8 + 9) ok = ok && at(2, 0, 0) === B.SIGN;
      if (k === 8 + 10) ok = ok && g.count(106) === 3;
      if (k === 8 + 11) ok = ok && at(0, 5, 0) === 0 && at(0, 9, 0) === B.SLATE && at(0, 10, 0) === 1;
      // nobody is caught: wherever one can come from outside (a fall counts), one comes out again; and what there is to take can be reached, but for what lies under salt, ground or behind the gap
      { const starts = []; for (let i = -12; i <= 12; i++) for (const [x, z] of [[i, -12], [i, 12], [-12, i], [12, i]]) { let y = o.y + 13; while (y > g.y0 && FREE.has(g.get(o.x + x, y - 1, o.z + z))) y--; starts.push([o.x + x, y, o.z + z]); }
        const all = reached(g, starts), low = all.filter((c) => c[1] < o.y).sort((a, b) => a[1] - b[1]); const pick = low.filter((c, i) => i < 4 || i % Math.max(1, Math.floor(low.length / 12)) === 0);
        for (const c of pick) if (!walkable(g, [c], starts, null)) { ok = false; why += 'caught at ' + c + ' '; break; } }
      if (!ok) { allOk = false; why += '[' + o.seed + ' ' + o.lx + ',' + o.lz + '] '; }
    }
    check(list.length > 0 && allOk, 'the ' + PLACES[k - 8] + ' holds what it promises (' + list.length + ' places) ' + why);
  }

  // 5. the shadow tower: at the hour cut into it, the tip of its shadow lies on the cache (the sun of gpu.ember: x : z = 1 : 0.42, over 28,800 ticks of day from tick -1,800)
  {
    const gpu = fs.readFileSync(path.join(REPO, 'console', 'carts', 'cairnlight', 'gpu.ember'), 'utf8');
    check(gpu.includes('(t + 1800) % DAY_TICKS') && gpu.includes('GL_PI * tt as f32 / 28800.0f') && gpu.includes('vec3(sx, sy * 1.1f, sx * 0.42f)'), 'the sun of gpu.ember is the one the tower was worked out for');
    const towers = byKind(12).slice(0, QUICK ? 4 : 30); let worst = 0, hours = new Set();
    for (const o of towers) {
      const hour = o.e; hours.add(hour);
      const tt = 2400 * hour, th = Math.PI * tt / 28800, sx = Math.cos(th), sy = Math.sin(th);          // the sun at tick tt - 1,800 of the day
      const H = 10, k = H / (1.1 * sy);
      const tipx = o.x + 0.5 - k * sx, tipz = o.z + 0.5 - k * sx * 0.42;
      worst = Math.max(worst, Math.hypot(Math.floor(tipx) - o.a, Math.floor(tipz) - o.c), Math.hypot(tipx - (o.a + 0.5), tipz - (o.c + 0.5)) - 0.9);
    }
    check(towers.length >= 3 && worst <= 1.0, 'the shadow of the tower ends within one block of its cache at its hour: ' + towers.length + ' towers, hours ' + [...hours].sort().join(',') + ', worst ' + worst.toFixed(2) + ' blocks');
    await control('a tower with its hours turned round', mutate('long_places2.ember', 'return cx - (LQ_TOWER_H * LQ_COT[hour]) / 1000;', 'return cx + (LQ_TOWER_H * LQ_COT[hour]) / 1000;'), async (c) => {
      let w = 0; for (const o of towers.filter((q) => q.seed === towers[0].seed).slice(0, 6)) { const q = c.site(o.lx, o.lz); const tt = 2400 * q.e, th = Math.PI * tt / 28800, sy = Math.sin(th), sx = Math.cos(th); const k = 10 / (1.1 * sy); w = Math.max(w, Math.abs(q.x + 0.5 - k * sx - (q.a + 0.5))); }
      return w <= 1.0;
    }, towers[0].seed);
  }

  // 6. the road between two fires is never empty: 10 straight walks of 20 minutes at 6 blocks a second meet something within 48 blocks (a cave's mouth, a place of either rule, a hut) or 120 (a fire) at least every 90 seconds, in 9 of 10
  {
    const walks = QUICK ? 6 : 200; let good = 0, worstGap = 0; const gaps = [];
    for (let w = 0; w < walks; w++) {
      const seed = SEEDS[w % SEEDS.length]; const s = await lib.session(REPO, MODULE, undefined, seed);
      const ang = (w * 0.61803) * 2 * Math.PI, dx = Math.cos(ang), dz = Math.sin(ang); const ox = ((w * 977) % 400) - 200, oz = ((w * 541) % 400) - 200;
      const lenBlocks = 7200; const meet = []; const seenLot = new Set();
      for (let d = 0; d <= lenBlocks; d += 32) {
        const x = ox + dx * d, z = oz + dz * d; const lx = Math.floor(x / 64), lz = Math.floor(z / 64);
        for (let i = -1; i <= 1; i++) for (let j = -1; j <= 1; j++) {
          const key = (lx + i) + ',' + (lz + j); if (seenLot.has(key)) continue; seenLot.add(key);
          const o = s.site(lx + i, lz + j); const p = s.op(11, (lx + i) * 64, (lz + j) * 64);
          if (o.k >= 0) meet.push([(o.x0 + o.x1) / 2, (o.z0 + o.z1) / 2, 48]);
          if (p[0] >= 0) meet.push([p[1], p[3], 48]);
        }
        const mx = Math.floor(x / 320), mz = Math.floor(z / 320);
        for (let i = -1; i <= 1; i++) for (let j = -1; j <= 1; j++) { const key = 'm' + (mx + i) + ',' + (mz + j); if (seenLot.has(key)) continue; seenLot.add(key); const m = s.op(4, mx + i, mz + j); meet.push([m[1], m[2], 120]); }
      }
      let last = 0, gap = 0; const along = (d) => { const x = ox + dx * d, z = oz + dz * d; return meet.some(([mx, mz, r]) => Math.hypot(mx - x, mz - z) <= r); };
      for (let d = 0; d <= lenBlocks; d += 16) { if (along(d)) { last = d; } gap = Math.max(gap, d - last); }
      gaps.push(Math.round(gap / 6)); worstGap = Math.max(worstGap, gap / 6); if (gap / 6 <= 90) good++;
    }
    check(good >= Math.ceil(walks * 0.9), 'straight walks of 20 minutes meet something at least every 90 seconds: ' + good + ' of ' + walks + ' (longest gaps in seconds, the ten worst: ' + gaps.sort((a, b) => b - a).slice(0, 10).join(' ') + ')');
  }
  // 7. as a player meets it
  M = await L.openModule(MODULE);
  { const r = await playRun(); check(Object.values(r).every((v) => v === true), 'with buttons: the stone stops empty hands, opens to a lamp that is carried, the page is read, its part and the crate pay once, nobody is locked in, and after a new start all of it is still so: ' + JSON.stringify(r)); }
  // 8. the light door and the pages in the whole game
  {
    const text = await buildGame();
    check(text.length < 1048576, 'the game with the keeper is under the cart limit: ' + text.length + ' bytes');
    const stairs = byKind(3).slice(0, QUICK ? 1 : 3); let r = null;
    for (const o of stairs) {
      r = await doorTests(text, o);
      const ok = Object.values(r).every((v) => v === true || v === undefined);
      check(ok, 'the light door of the stair at ' + o.lx + ',' + o.lz + ' (seed ' + o.seed + ') is shut in the dark, opens to a lamp, slag, a blaze, a boat lamp, the noon sun down a shaft, a lamp in the hand and the pot, shuts again, and locks nobody in: ' + JSON.stringify(r));
    }
    {          // the controls: a door that wants more light than a lamp gives never opens; a door that never shuts stays open in the dark
      const o = stairs[0];
      const r1 = await doorTests(await buildGame(['const KP_T: i64 = 8;', 'const KP_T: i64 = 16;']), o);
      check(!(r1.lamp && r1.slag && r1.boat && r1.sun), 'control: a door that asks for more light than any lamp gives is caught (lamp ' + r1.lamp + ')');
      const r2 = await doorTests(await buildGame(['else if (!want && !shut && kp_loose(vox_get(x, f, z)))', 'else if (false)']), o);
      check(!(r2.lampOff && r2.boatOff && r2.sunDark), 'control: a door that never shuts again is caught');
      const r3 = await doorTests(await buildGame(['return kp_in(i, LQ_DOOR, 25) ? !st_on : g == 3; }', 'return g == 3; }']), o);
      check(!(r3.stays && r3.inside), 'control: a door that shuts on one who is in the room is caught (' + r3.stays + ', ' + r3.inside + ')');
    }
    // the pages: a stair's room gives its part once (also after the game is begun again: a thing of the console remembers), a grave gives its page and no part
    {
      const o = stairs[0], g = game(text, o.seed), F = o.y - 7, q = cell(o, 24, 0), fr = cell(o, -3, 0), DESK = 97;
      for (let i = 0; i < 3000 && g.cmd(2, fr[0], o.y + 1, fr[1])[0] < 64; i++);
      for (let i = 0; i < 400 && g.cmd(3, 1)[0] < 9; i++);
      g.cmd(2, q[0], F, q[1]); for (let i = 0; i < 3000 && g.cmd(2, q[0], F, q[1])[0] < 64; i++);
      const sign = g.cmd(4, q[0], F, q[1])[0];
      const a = g.cmd(9, DESK, q[0], F, q[1]), b = g.cmd(9, DESK, q[0], F, q[1]); g.cmd(10);
      for (let i = 0; i < 12; i++) g.cmd(3, 8);
      const c2 = g.cmd(9, DESK, q[0], F, q[1]);
      check(sign === DESK && a[0] === 1 && a[1] === (o.h >> 2) % 24 && a[2] === 1 && a[3] === 3, 'the page in the keeper\'s room is read, and its part taken: page ' + a[1] + ', skyiron ' + a[2] + ', bronze ' + a[3]);
      check(b[0] === 1 && b[2] === 1 && b[3] === 3 && c2[2] === 1 && c2[3] === 3, 'the part is taken once, also after the game is begun again: ' + b.join(',') + ' / ' + c2.join(','));
      const miss = g.cmd(9, B.SIGN, q[0] + 5, F + 1, q[1]), miss2 = g.cmd(9, DESK, q[0] + 5, F, q[1]);
      check(miss[0] === 0 && miss2[0] === 0, 'a sign or a shelf that holds no page is left to the player');
      const gr = byKind(17)[0], g2 = game(text, gr.seed);
      for (let i = 0; i < 3000 && g2.cmd(2, gr.x, gr.y + 1, gr.z)[0] < 64; i++);
      for (let i = 0; i < 400 && g2.cmd(3, 1)[0] < 9; i++);
      const ga = g2.cmd(9, B.SIGN, gr.x + 2, gr.y, gr.z);
      check(ga[0] === 1 && ga[1] === (gr.h >> 2) % 24 && ga[2] === 0, 'the page of a grave is read and gives no part: page ' + ga[1]);
      const afterLoad = (txt) => {          // after a load: a player put inside stone by the new land stands on the ground again; one on the ground is left where he stands
        const r = cell(o, 12, 0);          // the earth above the corridor
        const g3 = game(txt, o.seed); for (let i = 0; i < 3000 && g3.cmd(2, fr[0], o.y + 1, fr[1])[0] < 64; i++);
        const solid = (y) => { const b = g3.cmd(4, r[0], y, r[1])[0]; return b > 0 && b !== B.WATER; };
        let inY; for (let y = o.y + 6; y > F + 4; y--) if (solid(y) && solid(y + 1)) { inY = y; break; }
        g3.cmd(12, r[0], inY, r[1]); for (let i = 0; i < 40; i++) g3.cmd(3, 1);
        const after = g3.cmd(13); const b0 = g3.cmd(4, r[0], after[0], r[1])[0], b1 = g3.cmd(4, r[0], after[0] + 1, r[1])[0];
        const lifted = inY !== undefined && after[0] > inY && (b0 === 0 || FREE.has(b0)) && (b1 === 0 || FREE.has(b1));
        const on = game(txt, o.seed); for (let i = 0; i < 3000 && on.cmd(2, fr[0], o.y + 1, fr[1])[0] < 64; i++);
        on.cmd(12, fr[0], o.y + 1, fr[1]); for (let i = 0; i < 40; i++) on.cmd(3, 1);
        return { lifted, kept: on.cmd(13)[0] === o.y + 1, inY, to: after[0] };
      };
      const al = afterLoad(text);
      check(al.lifted && al.kept, 'after a load a player inside stone stands on the ground again (' + al.inY + ' -> ' + al.to + '), one on the ground is left where he stands: ' + al.kept);
      const al2 = afterLoad(await buildGame(['if (kp_inside(x, y, z) || (grown && (kp_solid(x, y, z) || kp_solid(x, y + 1, z)))) {', 'if (false) {']));
      check(!al2.lifted, 'control: with no lifting a player in stone stays in it is caught');
      {          // mist and drip are drawn only where the mouth is: on a land of rule 1 (a region made before) the lot may say a cave where there is none
        const mi = byKind(1)[0], real = (cap) => { const g4 = game(text, mi.seed); if (cap) g4.cmd(15, cap); const f4 = cell(mi, -3, 0); for (let i = 0; i < 3000 && g4.cmd(2, f4[0], mi.y + 1, f4[1])[0] < 64; i++); for (let i = 0; i < 400 && g4.cmd(3, 1)[0] < 9; i++); return g4.cmd(14); };
        const r2 = real(0), r1 = real(1);
        check(r2[0] === 1 && r2[1] === 1 && r1[0] === 0, 'a mist mouth is drawn where it stands (' + r2.join(',') + ') and not on a land of rule 1 (' + r1.join(',') + ')');
      }
      {          // the crate of a hall holds something of its sign, one outside of a hall nothing more; who digs the sky-iron out of the ice wakes a Rimer, once, and a stone dug before the wall wakes none
        const gifts = []; let woke = null;
        for (const k of [0, 1, 2, 4]) { const w = byKind(k)[0], g5 = game(text, w.seed), f5 = cell(w, -3, 0); for (let i = 0; i < 3000 && g5.cmd(2, f5[0], w.y + 1, f5[1])[0] < 64; i++); for (let i = 0; i < 400 && g5.cmd(3, 1)[0] < 9; i++);
          const h5 = cell(w, 24, 0), none = g5.cmd(19, f5[0], f5[1]), some = g5.cmd(19, h5[0], h5[1]); gifts.push(none.join('') + '>' + some.join(''));
          if (k === 1) { const q5 = cell(w, 27, 0), p5 = cell(w, 22, 0); woke = [g5.cmd(20, B.STONE, p5[0], w.y - w.a, p5[1])[0], g5.cmd(20, B.SKYIRON, q5[0], w.y - w.a + 1, q5[1])[0], g5.cmd(20, B.SKYIRON, q5[0], w.y - w.a, q5[1])[0]]; } }
        check(gifts.join(' ') === '0000>3000 0000>0300 0000>0030 0000>0003', 'the crate in a hall holds something of its sign: ' + gifts.join(' '));
        { const w = byKind(1)[0], g6 = game(text, w.seed), f6 = cell(w, -3, 0), h6 = cell(w, 15, 0); for (let i = 0; i < 3000 && g6.cmd(2, f6[0], w.y + 1, f6[1])[0] < 64; i++); g6.cmd(7, 9000); for (let i = 0; i < 8; i++) g6.cmd(3, 1);
          const F6 = w.y - w.a, inside = g6.cmd(22, h6[0], F6, h6[1])[0], out = g6.cmd(22, f6[0], w.y + 1, f6[1])[0]; g6.cmd(7, 26000); const night = g6.cmd(22, f6[0], w.y + 1, f6[1])[0];
          check(inside === 1 && out === 0 && night === 1, 'by day a Rimer lives where the day does not reach it, and crumbles under the sky: in the hall ' + inside + ', outside ' + out + ', outside at night ' + night);
          const dry = g6.cmd(21, h6[0], F6 + 1, h6[1], 0)[0], lake = g6.cmd(21, h6[0], F6 + 1, h6[1], B.WATER)[0];
          check(dry === 42 && lake === B.WATER, 'ice that lies on no lake holds one who stands on it (' + dry + '), the ice of a lake breaks (' + lake + ')'); }
        {          // on a land of rule 1 the lot may say a stair where none was made: a board a player lays there is no desk and pays nothing
          const o6 = byKind(3)[0], g7 = game(text, o6.seed), f7 = cell(o6, -3, 0), q7 = cell(o6, 24, 0); g7.cmd(15, 1); for (let i = 0; i < 3000 && g7.cmd(2, f7[0], o6.y + 1, f7[1])[0] < 64; i++); for (let i = 0; i < 400 && g7.cmd(3, 1)[0] < 9; i++);
          g7.cmd(5, q7[0], o6.y - 7, q7[1], 97); const r7 = g7.cmd(9, 97, q7[0], o6.y - 7, q7[1]); check(r7[0] === 0 && r7[2] === 0, 'a board laid where rule 1 has no room pays nothing: ' + r7.join(',')); }
        check(woke && woke.join(',') === '0,1,1', 'who digs the sky-iron out of the ice wakes one Rimer: ' + woke);
      }
      const kp = fs.readFileSync(path.join(REPO, 'console', 'carts', 'cairnlight', 'long_keeper.ember'), 'utf8');
      const rawM = kp.match(/fn kp_page_text\(p: i64\) \{\s*let raw: u8\[\] = r"""\n([\s\S]*?)\n\s*""";/);
      const pageLines = rawM ? rawM[1].split('\n').map((x) => x.trim()) : [];
      const pages = pageLines.length / 4;
      let bad = 0;
      for (let i = 0; i < pageLines.length; i++) if (!pageLines[i] || pageLines[i].length > 26 || !/^[A-Z0-9 ,.:'?!-]+$/.test(pageLines[i])) bad++;
      check(pages === 24 && pageLines.length === 96 && bad === 0, '24 pages of at most 4 lines of 26 letters: ' + pages + ' pages, ' + bad + ' bad');
    }
  }
  check(s0.other.length === 0 && sx.other.length === 0, 'no log line from the land: ' + s0.other.concat(sx.other).slice(0, 2).join(' / '));
  console.log('cairnlight_places_test: ' + (fails ? 'FAIL ' + fails + ' of ' + checks : 'PASS ' + checks));
  process.exit(fails ? 1 : 0);
}
main().catch((e) => { console.log('ERROR ' + (e && e.stack || e)); process.exit(1); });
