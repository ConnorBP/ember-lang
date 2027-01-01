#!/usr/bin/env node
// cairnlight_long_test.cjs <REPO> <module.js>
// CAIRNLIGHT in THE LONG LAND (world 3): an endless world with no edge, saved by the console's regions and by the game's own blob (header version 4).
// A bot plays it from the title: hops out to a place, digs and places with real input, puts down the new blocks (98 to 109), builds a house with a door, a stair,
// a crate and a hearth, sleeps, dies, wakes, leaves to the title, plays an island, comes back and finds all of it. The same game is played at (100, 100), (-100, -100),
// 1,000,000 and 100,000,000 blocks out and must give the same results, also after the save and the load. The region store is attached as region_store_test.cjs
// attaches it (without a host the changes are lost), and a control for each guard shows that the test would catch its loss.
// The fires and the first minutes are played by cairnlight_first_test.cjs; here the ember pot is set down at once (B), so that both hands are free. ASCII only; prints "cairnlight_long_test: PASS".
'use strict';
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const RS = require(path.join(__dirname, '..', '..', 'web', 'console', 'region_store.js'));
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const QUICK = process.argv.includes('--quick');       // one distance only (the gate runs all four)
let M, fails = 0, checks = 0;
const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const tick = () => new Promise((r) => setImmediate(r));
const CART = L.cartSource(REPO);
const K = {};                                          // the cart's constants: B_*, M_*, FK_*
for (const m of CART.matchAll(/^const ([A-Z][A-Z0-9_]*): i64 = (-?\d+);/gm)) K[m[1]] = +m[2];
const mutate = (src, from, to) => { const n = src.split(from).length - 1; if (n !== 1) throw new Error('control: "' + from.slice(0, 60) + '" occurs ' + n + ' times'); return src.replace(from, to); };
const BTN = { A: 4, B: 5, START: 6, SELECT: 7, X: 8, Y: 9, L1: 10, R1: 11, L2: 12, R2: 13, LEFT: 0, RIGHT: 1, UP: 2, DOWN: 3 };
const bit = (b) => 1 << b;

// ---- the host: what a machine keeps between runs of the program: the game's block (two copies of slot 3) and the console's regions (a store in memory) ----
class Mem {
  constructor() { this.m = new Map(); }
  async get(k) { await tick(); return { ok: true, v: this.m.has(k) ? this.m.get(k) : undefined }; }
  async put(k, v) { await tick(); this.m.set(k, v); return 0; }
  async keys(p) { await tick(); return [...this.m.keys()].filter((k) => k.startsWith(p)); }
  async del(k) { await tick(); this.m.delete(k); return true; }
}
class Host {
  constructor(attach) { this.be = new Mem(); this.bs = new L.BlobStore(); this.attach = attach !== false; this.drv = null; }
  regions() { return [...this.be.m.keys()].filter((k) => /:reg:/.test(k)).length; }
}
// a run of the program on a host. src: the cart's text; the run takes over the host's store
async function boot(host, src) {
  if (host.drv) host.drv.unbind();
  const s = new L.Sess(M);
  s.host = host;
  s.start(L.instrument(src || CART, 3), 42, host.bs);
  host.drv = null;
  if (host.attach) { host.drv = new RS.RegionDriver(M, new RS.RegionStore(host.be, 'h:')); host.drv.bind(); }
  return s;
}
const tk = async (s, mask) => { const st = s.tick(mask || 0); if (s.host.drv) s.host.drv.poll(); await tick(); return st; };
const run = async (s, n, mask) => { let st; for (let i = 0; i < n; i++) st = await tk(s, mask); return st; };
const ready = () => M._ec_vox_info(9);
async function toTitle(s) { let st = await tk(s, 0), n = 0; while (st.mode !== 1 && n < 4000) { st = await tk(s, 0); n++; } s.loadTicks = n; return st; }
async function flush(s) {
  const d = s.host.drv; if (!d) return true;
  d.flush(); await tick();
  for (let i = 0; i < 600; i++) { if (d.idle() && !M._ec_reg_busy()) return true; await tk(s, 0); }
  return false;
}
const cmd = async (s, ...a) => { s.cmd(...a); return tk(s, 0); };
const setBlock = (s, x, y, z, id) => cmd(s, 16, x, y, z, id);
const getBlock = async (s, x, y, z) => { s.cmd(14, x, y, z, 0); const st = await tk(s, 0); return st.extra[0]; };
const info = async (s, x, z) => { s.cmd(121, x, z); const e = (await tk(s, 0)).extra; return { ready: e[0], seed: e[1], top: e[2], bx: e[3], py: e[4], bz: e[5], fx: e[6], fz: e[7], saved: e[8], why: e[9], warm: e[10] }; };
const tele = async (s, x, y, z, yawDeg, pitchDeg) => cmd(s, 120, x, y, z, Math.round(((yawDeg || 0) / 360) * 65536) & 65535, Math.round(((pitchDeg || 0) / 88) * 1000) * 16);
const give = async (s, slot, id, n) => cmd(s, 37, slot, id, n);
const invCount = async (s, id) => { s.cmd(14, 0, 0, 0, id); const st = await tk(s, 0); return st.extra[1]; };
const pressOnce = async (s, b, hold) => { await tk(s, bit(b)); return run(s, hold || 1, 0); };
// a player starts with the ember pot in both hands: B sets it down on the ground, and the hands are free
async function freeHands(s) { for (let i = 0; i < 20; i++) await tk(s, 0); await pressOnce(s, BTN.B, 10); }
async function untilMode(s, mode, max) { let st = await tk(s, 0), n = 0; while (st.mode !== mode && n < (max || 3000)) { st = await tk(s, 0); n++; } return st; }

// hop to a place and stand on its ground: the console makes the land round the camera, so the bot waits for it (vox_ready) before it looks for the ground
async function hopTo(s, x, z) {
  let n = 0;
  for (; n < 4000; n++) { s.cmd(120, x, 58, z, 0, 0); await tk(s, 0); s.cmd(19); await tk(s, 0); s.cmd(21, 600, 0); await tk(s, 0); if (n > 4 && ready() >= 64) break; }
  return { ticks: n, ready: ready() };
}
// a spot near (x, z) where the bot can dig: three columns in a row of the same height under soft ground (turf, loam, sand, mud, snow) and air above
async function findSpot(s, x, z) {
  const soft = new Set([K.B_TURF, K.B_LOAM, K.B_SAND, K.B_MUD, K.B_SNOW]);
  for (let r = 0; r < 14; r++) {
    for (let k = 0; k < 8; k++) {
      const px = x + (k & 1 ? r : -r) * (k >> 1 & 1 ? 1 : 0) + (k >> 2) * 2, pz = z + (k >> 1 & 1 ? r : -r) * (k & 1 ? 1 : 0) + (k >> 2);
      const t0 = (await info(s, px, pz)).top, t1 = (await info(s, px, pz + 1)).top, t2 = (await info(s, px, pz + 2)).top;
      if (t0 < 8 || t0 !== t1 || t0 !== t2 || t0 > 55) continue;
      if (!soft.has(await getBlock(s, px, t0, pz)) || !soft.has(await getBlock(s, px, t0, pz + 1))) continue;
      if ((await getBlock(s, px, t0 + 1, pz)) !== 0 || (await getBlock(s, px, t0 + 2, pz)) !== 0 || (await getBlock(s, px, t0 + 3, pz)) !== 0) continue;
      let dry = true;      // no water beside or under the block that will be dug (it would run in)
      for (const [dx, dy, dz] of [[1, 0, 1], [-1, 0, 1], [0, 0, 3], [0, -1, 1], [1, 0, 0], [-1, 0, 0], [0, -1, 0], [1, -1, 1], [-1, -1, 1], [0, -2, 1]]) { if ((await getBlock(s, px + dx, t0 + dy, pz + dz)) === K.B_WATER) dry = false; }
      if (!dry) continue;
      return { x: px, z: pz, top: t0 };
    }
  }
  return null;
}
// stand on the ground at a spot
async function standAt(s, x, top, z) {
  { const m = await tk(s, 0); if (m.mode === 7) await untilMode(s, 2, 3000); }      // the fall from the hop's height may have been the end of it
  for (let i = 0; i < 40; i++) { const t = await tele(s, x, top + 1, z, 0, 0); if (process.env.LL_DEBUG && t.mode !== 2) { console.log('  tele ' + i + ' mode ' + t.mode); break; } }      // held in place while the ground under it is made
  for (let i = 0; i < 30; i++) { s.cmd(19); await tk(s, 0); s.cmd(21, 600, 0); await tk(s, 0); }      // no fall is counted while the land settles
  if (process.env.LL_DEBUG) { const i = await info(s, x, z); console.log('  settled: ' + i.bx + ',' + i.py + ',' + i.bz + ' why ' + i.why); }
  if (process.env.LL_DEBUG) { const i = await info(s, x, z); console.log('  stand: wanted ' + x + ',' + (top + 1) + ',' + z + ' is ' + i.bx + ',' + i.py + ',' + i.bz + ' ready ' + i.ready); }
}

// ---- the bot: one game at a place (X, Z); returns what it saw, as numbers that must not depend on where the place is ----
const WALL = () => K.B_BOARDS, FLOOR = () => K.B_SLATE;
async function bot(host, X, Z, o) {
  o = o || {};
  const R = { ok: {} };
  let s = await boot(host);
  let st = await toTitle(s);
  R.loadTicks = s.loadTicks;
  R.title = st.mode === 1;
  s.cmd(2); st = await tk(s, 0);
  R.playing = st.mode === 2;
  await freeHands(s);
  await cmd(s, 88); await cmd(s, 33);                        // no creatures arrive for now
  // a hop of 3,000 blocks to the north west and back toward the place, in steps of 100 (the walk's streaming: every step waits for the land)
  if (o.far) { for (let i = 1; i <= 30; i++) { await hopTo(s, X - 100 * i, Z - 100 * i); } R.farHops = 30; }
  let spot = null; for (let k = 0; k < 10 && !spot; k++) { await hopTo(s, X + 130 * k, Z); spot = await findSpot(s, X + 130 * k, Z); }      // (ash, slate, a wood or a lake may lie there: another land is never far)
  R.ok.spot = !!spot;
  if (!spot) return R;
  const X0 = X, Z0 = Z;
  X = spot.x; Z = spot.z;
  await standAt(s, X, spot.top, Z);
  const gy = spot.top;                                        // the first solid block's y: the bot stands at gy + 1
  R.ground = gy >= 1 && gy < 62;
  R.spotDx = X - X0; R.spotDz = Z - Z0;
  const at = async (dx, dy, dz) => getBlock(s, X + dx, gy + dy, Z + dz);
  // --- digs the block under its feet with real input (A, looking down), then puts a block back (B)
  const was = await at(0, 0, 1);
  await tele(s, X, gy + 1, Z, 0, -50);
  const mined0 = (await tk(s, 0)).mined;
  let n = 0; st = null;
  while (n < 600 && (await at(0, 0, 1)) === was) { st = await tk(s, bit(BTN.A)); n++; if (process.env.LL_DEBUG && (n % 20 === 0 || n < 14)) { const q = await info(s, X, Z); console.log('   t' + n + ' ' + q.bx + ',' + q.py + ',' + q.bz + ' mode ' + st.mode + ' ready ' + q.ready + ' why ' + q.why + ' warm ' + q.warm); } }
  if (process.env.LL_DEBUG) { const inf0 = await info(s, X, Z); console.log('  dig: spot ' + X + ',' + Z + ' top ' + gy + ' block ahead was ' + was + ' now ' + (await at(0, 0, 1)) + ' ticks ' + n + ' player ' + inf0.bx + ',' + inf0.py + ',' + inf0.bz + ' ready ' + ready()); }
  R.ok.dug = (await at(0, 0, 1)) === 0 && (await tk(s, 0)).mined === mined0 + 1;
  await run(s, 90, 0);
  await give(s, 0, K.B_SLATE, 30); await cmd(s, 6, 0);
  await tk(s, bit(BTN.B)); await run(s, 20, 0);
  R.ok.placed = (await at(0, 0, 1)) === K.B_SLATE;
  if (process.env.LL_DEBUG) console.log('  placed? ' + (await at(0, 0, 1)) + ' was ' + was);
  // --- the new blocks, 98 to 109: put down by the same hands and broken again (a block of the Long Land is not a thing of the satchel)
  const newOk = [];
  for (let id = 98; id <= 109; id++) {
    await tele(s, X, gy + 1, Z, 0, -50);
    await setBlock(s, X, gy, Z + 1, 0);                       // the hole ahead of the feet
    await give(s, 0, id, 4); await cmd(s, 6, 0);
    await tk(s, bit(BTN.B)); await run(s, 20, 0);
    const there = await at(0, 0, 1);
    let broke = true;
    if (there === id) {
      let m = 0; while (m < 400 && (await at(0, 0, 1)) === id) { await tk(s, bit(BTN.A)); m++; }
      broke = (await at(0, 0, 1)) !== id;
      // SLAG (101) and the pot (109) cannot be dug by hand: they stay (the table says 0)
      if (id === 101 || id === 109) broke = !broke;
    }
    newOk.push(there === id && broke);
    await setBlock(s, X, gy, Z + 1, K.B_SLATE);
    await run(s, 5, 0);
  }
  R.ok.newBlocks = newOk.every((v) => v);
  R.newBlocks = newOk.map((v) => (v ? 1 : 0)).join('');
  // --- a house: a floor, four walls and a roof, a door, a stair inside, a crate, a hearth that burns; all beside the bot's place, in whole blocks
  const bx = X + 4, bz = Z + 4;
  const box = async (x, y, z, nx, ny, nz, id) => { s.setSlot(56, ny); s.setSlot(57, nz); s.cmd(99, x, y, z, nx, id); await tk(s, 0); };
  await box(bx, gy, bz, 5, 1, 5, FLOOR());                    // the floor, at the ground's top
  await box(bx, gy + 1, bz, 5, 3, 5, WALL());                 // walls: a solid block of boards, then its inside is cut out
  await box(bx + 1, gy + 1, bz + 1, 3, 3, 3, 0);
  await box(bx, gy + 4, bz, 5, 1, 5, WALL());                 // the roof
  await setBlock(s, bx + 2, gy + 1, bz, K.B_DOOR_1); await setBlock(s, bx + 2, gy + 2, bz, K.B_DOOR_1);   // the doorway in the north wall
  await setBlock(s, bx + 1, gy + 1, bz + 1, K.B_STAIRS_1);     // a stair
  await setBlock(s, bx + 3, gy + 1, bz + 1, K.B_CRATE); await cmd(s, 29, bx + 3, gy + 1, bz + 1, K.B_CRATE);
  await setBlock(s, bx + 2, gy + 1, bz + 3, K.B_HEARTH_LIT); await cmd(s, 45, K.FK_HEARTH, bx + 2, gy + 1, bz + 3, 99999999);
  const keep = [[2, 1, 0, K.B_DOOR_1], [1, 1, 1, K.B_STAIRS_1], [3, 1, 1, K.B_CRATE], [2, 1, 3, K.B_HEARTH_LIT], [0, 1, 2, WALL()], [4, 2, 2, WALL()], [2, 4, 2, WALL()], [2, 0, 2, FLOOR()]];
  const houseOk = async () => { let ok = true; for (const [dx, dy, dz, id] of keep) { const v = await getBlock(s, bx + dx, gy + dy, bz + dz); if (v !== id) { ok = false; if (process.env.LL_DEBUG) console.log('  house: ' + dx + ',' + dy + ',' + dz + ' is ' + v + ', wanted ' + id); } } return ok; };
  R.ok.house = await houseOk();
  // --- a night under the roof, by the hearth: it sleeps; the ember goes out; at dawn it wakes by the hearth
  await tele(s, bx + 2, gy + 1, bz + 2, 0, 0);
  await cmd(s, 3, 30000);
  await run(s, 5, 0);
  await cmd(s, 34, bx + 2, gy + 1, bz + 2);
  st = await tk(s, 0);
  R.ok.sleeps = st.mode === 8 || st.mode === 2;
  st = await untilMode(s, 2, 3000);
  s.cmd(39); const e39 = (await tk(s, 0)).extra;      // g_time, g_home, g_home_x, y, z
  if (process.env.LL_DEBUG) console.log('  home ' + JSON.stringify(e39) + ' hearth at ' + (bx + 2) + ',' + (bz + 3) + ' mode after try_sleep ' + st.mode);
  R.ok.homeSet = e39[1] === 1 && e39[2] === bx + 2 && e39[4] === bz + 3;
  await cmd(s, 3, 6000); await cmd(s, 27, 1);
  st = await tk(s, 0);
  R.ok.died = st.mode === 7;
  st = await untilMode(s, 2, 3000);
  R.ok.woke = st.mode === 2;
  let inf = await info(s, X, Z);
  R.wakeDx = inf.bx - (bx + 2); R.wakeDz = inf.bz - (bz + 3);
  R.ok.wokeAtHearth = Math.abs(R.wakeDx) <= 3 && Math.abs(R.wakeDz) <= 3;
  // --- the player's own: the crate takes one of the sixteen; the caches the rule put down take none (see cachesSection)
  s.cmd(122); const e122 = (await tk(s, 0)).extra;
  R.ok.listCrate = e122[0] === 1;
  // --- the save: the game's block, the regions; then the title
  await cmd(s, 17);
  await run(s, 30, 0);
  R.ok.flushed = await flush(s);
  inf = await info(s, X, Z);
  R.ok.savedAll = inf.saved === 0;
  const before = { bx: inf.bx, bz: inf.bz, fx: inf.fx, fz: inf.fz, py: inf.py, seed: inf.seed };
  // leave: START, B (to the title); the Long Land waits until the card has everything; then an island (right: world 0), a short play, and back (left)
  await pressOnce(s, BTN.START, 3); st = await run(s, 3, 0);
  R.ok.paused = st.mode === 3;
  await pressOnce(s, BTN.B, 3); st = await run(s, 3, 0);
  R.ok.toTitle = st.mode === 1;
  await pressOnce(s, BTN.RIGHT, 3);
  st = await untilMode(s, 1, 4000);
  R.ok.island = st.mode === 1;
  await pressOnce(s, BTN.A, 3); st = await run(s, 120, 0);
  R.ok.islandPlay = st.mode === 2;
  R.ok.islandStill = M._ec_vox_info(13) === 0;               // (no liquid runs in the island worlds: they were built without it)
  await pressOnce(s, BTN.START, 3); await pressOnce(s, BTN.B, 3);
  st = await run(s, 5, 0);
  await pressOnce(s, BTN.LEFT, 3);
  st = await untilMode(s, 1, 4000);
  R.ok.back = st.mode === 1;
  R.ok.flowBack = M._ec_vox_info(13) === 1;                  // (and here it does)
  s.cmd(121, X, Z); inf = (await tk(s, 0)).extra;
  await pressOnce(s, BTN.A, 3); await run(s, 60, 0);
  inf = await info(s, X, Z);
  R.ok.samePlace = inf.bx === before.bx && inf.bz === before.bz && inf.fx === before.fx && inf.fz === before.fz && inf.py === before.py;
  R.ok.sameSeed = inf.seed === before.seed;
  R.ok.houseBack = await houseOk();
  R.ok.placedBack = (await at(0, 0, 1)) === K.B_SLATE;
  s.cmd(122); const e122b = (await tk(s, 0)).extra;
  R.ok.listCrateBack = e122b[0] === 1;
  R.before = before; R.after = { bx: inf.bx, bz: inf.bz, fx: inf.fx, fz: inf.fz };
  R.session = s; R.gy = gy; R.bx = bx; R.bz = bz;
  return R;
}
const verdict = (R) => Object.entries(R.ok).filter(([, v]) => !v).map(([k]) => k);

async function main() {
  M = await L.openModule(MODULE);
  const PLACES = process.env.LL_PLACES ? JSON.parse(process.env.LL_PLACES) : QUICK ? [[100, 100]] : [[100, 100], [-100, -100], [1000000, 1000000], [100000000, 100000000]];
  if (process.env.LL_ONLY === 'persist') { await persistSection(); return; }
  if (process.env.LL_ONLY === 'kill') { await killSection(); return; }
  if (process.env.LL_ONLY === 'far') { await farSection(); return; }
  if (process.env.LL_ONLY === 'caches') { await cachesSection(); return; }
  if (process.env.LL_ONLY === 'leftovers') { await leftoversSection(); return; }
  const results = [];
  section('the bot at four distances');
  for (let i = 0; i < PLACES.length; i++) {
    const [X, Z] = PLACES[i];
    const host = new Host();
    const R = await bot(host, X, Z, { far: i === 0 });
    results.push(R);
    check(R.title && R.playing, 'at ' + X + ',' + Z + ': the land is made, the title shows, play begins (' + R.loadTicks + ' ticks to the title)');
    check(R.loadTicks <= 700, 'at ' + X + ',' + Z + ': to the title in at most 700 ticks (' + R.loadTicks + ')');
    check(verdict(R).length === 0, 'at ' + X + ',' + Z + ': the bot digs, places, builds, sleeps, dies, wakes, leaves, plays an island, returns and finds all of it (failed: ' + verdict(R).join(',') + ')');
    check(R.newBlocks === '111111111111', 'at ' + X + ',' + Z + ': the blocks 98 to 109 are put down and broken (' + R.newBlocks + ')');
  }
  const ref = JSON.stringify(Object.assign({}, results[0].ok, { newBlocks: results[0].newBlocks }));
  results.forEach((R, i) => check(JSON.stringify(Object.assign({}, R.ok, { newBlocks: R.newBlocks })) === ref, 'the same game gives the same results at ' + PLACES[i][0] + ',' + PLACES[i][1]));
  if (!QUICK) await persistSection();
  if (!QUICK) await cachesSection();
  if (!QUICK) await killSection();
  if (!QUICK) await farSection();
  if (!QUICK) await leftoversSection();
  if (!QUICK) {
    check(results[0].farHops === 30, 'the bot hops 3,000 blocks to the north west, 30 steps of 100 blocks, and the land is there at every step');
    // 1,000,000 and 100,000,000 blocks out the places in 1/256 block are two words in the save: the place is the same after the save and the load (also its part of a block)
    check(results[3].after.bx === results[3].before.bx && results[3].after.fx === results[3].before.fx, 'at 100,000,000 blocks out the place is exactly the saved place, with its part of a block');
  }
}


// ---- a short game: dig one block and build one, save, end the run, boot again on the same host; what does the second run find? ----
async function persist(host, src, o) {
  o = o || {};
  const X = 5000, Z = -7000;
  let s = await boot(host, src);
  await toTitle(s);
  if (o.newWorld) {
    await pressOnce(s, BTN.DOWN, 4); await run(s, 6, 0);              // the list of worlds
    if (o.refuse) { await pressOnce(s, BTN.B, 3); await run(s, 4, 0); if (o.refuse === 2) { s.cmd(2); await tk(s, 0); } }          // B leaves the list: the world is kept
    else { await pressOnce(s, BTN.DOWN, 4); await run(s, 6, 0); await pressOnce(s, BTN.A, 4); await run(s, 8, 0); await pressOnce(s, BTN.A, 4); await untilMode(s, 2, 4000); await run(s, 20, 0); }       // NEW WORLD, START: a world of its own
  }
  else { s.cmd(2); await tk(s, 0); }
  let spot = null;
  if (o.at) { await hopTo(s, o.at.x, o.at.z); spot = o.at; }
  else for (let k = 0; k < 6 && !spot; k++) { await hopTo(s, X + 400 * k, Z); spot = await findSpot(s, X + 400 * k, Z); }
  if (process.env.LL_DEBUG) console.log('  persist spot ' + JSON.stringify(spot) + ' ready ' + ready());
  if (!spot) return { spot: false };
  await standAt(s, spot.x, spot.top, spot.z);
  if (!o.second) { await setBlock(s, spot.x + 1, spot.top, spot.z, K.B_BRICKS); await setBlock(s, spot.x + 1, spot.top + 1, spot.z, 0 + 99); await cmd(s, 17); await run(s, 30, 0); await flush(s); }
  if (process.env.LL_DEBUG) console.log('  persist ' + JSON.stringify(o) + ' spot ' + JSON.stringify(spot) + ' got ' + (await getBlock(s, spot.x + 1, spot.top, spot.z)) + ',' + (await getBlock(s, spot.x + 1, spot.top + 1, spot.z)));
  return { spot, got: [await getBlock(s, spot.x + 1, spot.top, spot.z), await getBlock(s, spot.x + 1, spot.top + 1, spot.z)], seed: (await info(s, X, Z)).seed };
}
async function persistSection() {
  section('what a second run finds');
  const host = new Host();
  const a = await persist(host, null, {});
  check(a.spot && a.got[0] === K.B_BRICKS && a.got[1] === 99, 'a block of the old rule (bricks) and one of the new (99) stand after they are put down');
  const hostSeed = a.seed;
  const b = await persist(host, null, { second: true, at: a.spot });
  check(b.spot && b.got[0] === K.B_BRICKS && b.got[1] === 99 && b.seed === hostSeed, 'a second run on the same host finds both and the same seed');
  // control: the store not attached: the second run finds none
  const h2 = new Host(false);
  await persist(h2, null, { at: a.spot });
  const c = await persist(h2, null, { second: true, at: a.spot });
  control(!(c.spot && c.got[0] === K.B_BRICKS), 'the store not attached: a second run does not find the bricks');
  // an answer of NO keeps the world
  const k = await persist(host, null, { second: true, newWorld: true, refuse: 2, at: a.spot });
  check(k.spot && k.got[0] === K.B_BRICKS, 'B at the question keeps the world: the bricks are still there');
  // a NEW WORLD (from the list) shows none of the old one's changes, and has another seed
  const n = await persist(host, null, { second: true, newWorld: true, at: a.spot });
  check(n.spot && n.got[0] !== K.B_BRICKS && n.seed !== hostSeed, 'a new world shows none of the old one\'s changes and has a new seed');
  // control: vox_world_erase left out: the old changes are still there
  const bad = mutate(mutate(CART, 'fn wd_next_id() -> i64 { return get32(g_wd_img[..], 3); }', 'fn wd_next_id() -> i64 { return WD_HOME_ID; }'), 'vox_world_erase(wd_world_id());', '');
  const host3 = new Host();
  const d0 = await persist(host3, bad, { at: a.spot }); void d0;
  const d = await persist(host3, bad, { second: true, newWorld: true, at: a.spot });
  control(d.spot && d.got[0] === K.B_BRICKS, 'a new world that has the old one\'s number and no erase: it still shows the old bricks');
  // the blocks 98 to 109: id < I_FIRST left in placeable: the block cannot be put down
  const placeNew = async (src) => { const h = new Host(); const s2 = await boot(h, src); await toTitle(s2); s2.cmd(2); await tk(s2, 0); await freeHands(s2); await hopTo(s2, 900, 900);
    const sp = await findSpot(s2, 900, 900); await standAt(s2, sp.x, sp.top, sp.z); await tele(s2, sp.x, sp.top + 1, sp.z, 0, -50);
    await setBlock(s2, sp.x, sp.top, sp.z + 1, 0); await give(s2, 0, 98, 3); await cmd(s2, 6, 0); await tk(s2, bit(BTN.B)); await run(s2, 20, 0);
    return getBlock(s2, sp.x, sp.top, sp.z + 1); };
  check((await placeNew(null)) === 98, 'block 98 is put down');
  control((await placeNew(mutate(CART, 'id >= 1 && !is_thing(id)', 'id >= 1 && id < 48'))) !== 98, 'id < 48 left in placeable: block 98 cannot be put down');

}

// ---- caches: crates the rule placed. 40 are opened, none of the 16 of the list is taken; none gives twice after a restart ----
async function cachesSection() {
  section('caches');
  const host = new Host();
  let s = await boot(host); await toTitle(s); s.cmd(2); await tk(s, 0);
  await hopTo(s, 3000, 3000);
  const sp = await findSpot(s, 3000, 3000);
  await standAt(s, sp.x, sp.top, sp.z);
  const use = async (x, y, z) => { s.cmd(123, x, y, z); const e = (await tk(s, 0)).extra; return { r: e[0], found: e[1], list: e[2], room: e[3] }; };
  const spots = [];
  for (let i = 0; i < 40; i++) { const x = sp.x + (i % 8) - 4, z = sp.z - 3 - Math.floor(i / 8); spots.push([x, sp.top + 1, z]); await setBlock(s, x, sp.top + 1, z, K.B_CRATE); }
  let found0 = (await use(spots[0][0], spots[0][1], spots[0][2])).found, gave = 0, ok = true, last = null;
  for (let i = 1; i < 40; i++) { last = await use(...spots[i]); if (last.r !== -1 || last.list !== 0 || !last.room) ok = false; if (last.found > found0) gave++; found0 = last.found; }
  check(ok && gave >= 30, '40 caches are opened: none takes one of the sixteen (list ' + (last && last.list) + ', room ' + (last && last.room) + '), ' + gave + ' of 39 give something');
  const foundAll = last.found;
  const again = await use(...spots[3]);
  check(again.r >= 0 && again.found === foundAll, 'a cache opened is an empty crate: the second press gives nothing and takes one entry');
  await cmd(s, 17); await run(s, 30, 0); await flush(s);
  s = await boot(host);
  await toTitle(s); s.cmd(2); await tk(s, 0); await hopTo(s, 3000, 3000);
  await tele(s, sp.x, sp.top + 1, sp.z, 0, 0); await run(s, 10, 0);
  s.cmd(123, spots[7][0], spots[7][1], spots[7][2]); let e = (await tk(s, 0)).extra;
  const f0 = e[1];
  let twice = false;
  for (let i = 0; i < 40; i++) { s.cmd(123, ...spots[i]); e = (await tk(s, 0)).extra; if (e[1] !== f0) twice = true; }
  check(!twice, 'after a restart none of the 40 gives a second time');
  // control: the store not attached: after the restart the caches give again
  const h2 = new Host(false);
  let s2 = await boot(h2); await toTitle(s2); s2.cmd(2); await tk(s2, 0);
  s = s2; await hopTo(s, 3000, 3000);
  const sp2 = await findSpot(s, 3000, 3000); await standAt(s, sp2.x, sp2.top, sp2.z);
  await setBlock(s, sp2.x, sp2.top + 1, sp2.z - 3, K.B_CRATE);
  await use(sp2.x, sp2.top + 1, sp2.z - 3); await cmd(s, 17); await run(s, 30, 0);
  s = await boot(h2); await toTitle(s); s.cmd(2); await tk(s, 0);
  await hopTo(s, 3000, 3000); await setBlock(s, sp2.x, sp2.top + 1, sp2.z - 3, K.B_CRATE);
  const g1 = await use(sp2.x, sp2.top + 1, sp2.z - 3); const g0 = (await use(sp2.x, sp2.top + 1, sp2.z - 3));
  control(g1.r === -1, 'the store not attached: a cache gives again after a restart');
  void g0;
}

// ---- digging and a kill: a place of the Long Land is dug with real input; a kill at any moment loses at most thirty seconds of play ----
async function digOne(src) {
  const host = new Host(); const s = await boot(host, src); await toTitle(s); s.cmd(2); await tk(s, 0); await freeHands(s);
  let spot = null;
  for (let k = 0; k < 6 && !spot; k++) { await hopTo(s, 7000 + 400 * k, 7000); spot = await findSpot(s, 7000 + 400 * k, 7000); }
  await standAt(s, spot.x, spot.top, spot.z);
  await tele(s, spot.x, spot.top + 1, spot.z, 0, -50);
  const was = await getBlock(s, spot.x, spot.top, spot.z + 1);
  for (let n = 0; n < 500 && (await getBlock(s, spot.x, spot.top, spot.z + 1)) === was; n++) await tk(s, bit(BTN.A));
  return (await getBlock(s, spot.x, spot.top, spot.z + 1)) !== was;
}
async function killSection() {
  section('digging, and a kill');
  check(await digOne(null), 'a place at 7,000 blocks is dug with real input');
  control(!(await digOne(mutate(CART, 'fn mine_cell_id(c: i64) -> i64 { return is_none(c) ? 0 :', 'fn mine_cell_id(c: i64) -> i64 { return c < 0 ? 0 :'))), 'c < 0 left in mine_cell_id: nothing in the Long Land can be dug');
  // a kill while the game is saving: two kills, one at a random moment of the autosave; at most 30 s of play are lost
  for (const wait of [1900, 1000]) {          // (the game saves 30 seconds after the answer to its last save)
    const host = new Host(); let s = await boot(host); await toTitle(s); s.cmd(2); await tk(s, 0);
    let spot = null;
    for (let k = 0; k < 6 && !spot; k++) { await hopTo(s, 9000 + 400 * k, 9000); spot = await findSpot(s, 9000 + 400 * k, 9000); }
    await standAt(s, spot.x, spot.top, spot.z);
    await setBlock(s, spot.x + 1, spot.top, spot.z, K.B_BRICKS);          // played 1 minute ago: kept
    await run(s, 3700, 0);
    await setBlock(s, spot.x + 2, spot.top, spot.z, K.B_BRICKS);          // played a moment ago
    await run(s, wait, 0);
    // the kill: the run ends here; the store keeps what it has finished writing, nothing is flushed
    const s2 = await boot(host); await toTitle(s2); s2.cmd(2); await tk(s2, 0); await hopTo(s2, spot.x, spot.z);
    const old = await getBlock(s2, spot.x + 1, spot.top, spot.z), recent = await getBlock(s2, spot.x + 2, spot.top, spot.z);
    check(old === K.B_BRICKS, 'a kill after ' + wait + ' ticks: what was played a minute before is there');
    if (wait > 1800) check(recent === K.B_BRICKS, 'a kill after ' + wait + ' ticks: what was done 30 s before is there (' + recent + ')');
  }
}

// ---- the header's places: a put32 of a place 100,000,000 blocks out would overflow; the header holds blocks, the FRAC section the rest ----
async function farPlace(src) {
  const host = new Host(); let s = await boot(host, src); await toTitle(s); s.cmd(2); await tk(s, 0);
  const X = 100000000 + 12, Z = -100000000 - 7;
  await hopTo(s, X, Z);
  await tele(s, X, 40, Z, 0, 0); await run(s, 2, 0);
  s.cmd(17); await tk(s, 0); await run(s, 20, 0); await flush(s);
  s = await boot(host, src); await toTitle(s); s.cmd(2); await tk(s, 0);
  const i = await info(s, X, Z);
  return i.bx === X && i.bz === Z;
}
async function farSection() {
  section('the place in the header');
  check(await farPlace(null), 'at 100,000,000 blocks out (and at -100,000,000) the save and the load return the same block');
  control(!(await farPlace(mutate(CART, 'fn pos_out(v: i64) -> i64 { if (g_world == 3) { return v >> 8; } return v; }', 'fn pos_out(v: i64) -> i64 { return v; }'))), 'a header written with put32 of the place: the place is lost 100,000,000 blocks out');
}

// ---- what the islands must not leave in the Long Land, and what the title does when the store cannot take the changes ----
async function playAt(src, hostIn) {
  const host = hostIn || new Host(); const s = await boot(host, src); await toTitle(s); s.cmd(2); await tk(s, 0); await freeHands(s);
  return s;
}
// an emberstone put, with real input, into the cell that is the small isle's bowl: 1 when "the cairn" lit
async function bowlLights(src) {
  const s = await playAt(src); await cmd(s, 88); await cmd(s, 33);
  const CX = K.CX, CZ = K.CZ, BY = K.BOWL_Y;
  await hopTo(s, CX, CZ);
  await setBlock(s, CX, BY - 1, CZ - 1, K.B_SLATE); await setBlock(s, CX, BY - 1, CZ, K.B_SLATE);
  for (let y = BY; y < BY + 4; y++) { await setBlock(s, CX, y, CZ - 1, 0); await setBlock(s, CX, y, CZ, 0); }
  for (let i = 0; i < 10; i++) await tele(s, CX, BY, CZ - 1, 0, -50);
  await give(s, 0, K.B_STONE, 2); await cmd(s, 6, 0);
  await tk(s, bit(BTN.B)); const st = await run(s, 20, 0);
  return { put: (await getBlock(s, CX, BY, CZ)) !== 0, lit: st.lit !== 0 || st.banner !== 0 };
}
// fifteen seconds between the islands' standing stones, knoll and glowing hall (all three are within reach of the home tower): which of their creatures came
async function islandFolk(src) {
  const s = await playAt(src); await cmd(s, 3, 9000);
  const x = K.STONES_X + 4, z = K.STONES_Z;
  await hopTo(s, x, z); const t = (await info(s, x, z)).top; await standAt(s, x, t, z);
  for (let i = 0; i < 900; i++) { await tk(s, 0); if (i % 50 === 0) { s.cmd(21, 600, 0); await tk(s, 0); s.cmd(19); await tk(s, 0); } }
  s.cmd(23); const e = (await tk(s, 0)).extra; const kinds = [];
  for (let i = 0; i + 6 < e.length; i += 7) kinds.push(e[i]);
  return kinds.filter((k) => k === K.K_TOLL || k === K.K_MOSS || k === K.K_SLAG);
}
// the name and the use line of every block from 98 on, as widths in pixels
async function names(src) {
  const s = await playAt(src); let named = 0, used = 0;
  for (let id = 98; id <= 124; id++) { s.cmd(124, id); const e = (await tk(s, 0)).extra; if (e[0] > e[2]) named++; if (e[1] > 0) used++; }
  return { named, used };
}
// the ledger (SELECT): the pixels of its middle that are not the panel's ground (the nine steps of the islands are written there)
async function ledgerInk(src) {
  const s = await playAt(src); await run(s, 30, 0);
  await pressOnce(s, BTN.SELECT, 3); const st = await run(s, 10, 0);
  const fb = s.fb(); const ground = fb[60 * 160 + 80]; let ink = 0;
  for (let y = 44; y < 98; y++) for (let x = 10; x < 150; x++) if (fb[y * 160 + x] !== ground) ink++;
  return { mode: st.mode, ink };
}
// a store that is full: does the title still let one leave the Long Land (0 another world, 1 a new world)?
async function leavesFull(src, how, max) {
  const host = new Host();
  if (how < 2) host.be.put = async function () { await tick(); return 2; };
  const s = await playAt(src, host);
  if (how === 2) host.drv.store.cap = 10;       // the world files have reached their total: a new region is not stored (vox_saved 16)
  let sp = null; for (let k = 0; k < 6 && !sp; k++) { await hopTo(s, 5000 + 400 * k, -7000); sp = await findSpot(s, 5000 + 400 * k, -7000); }
  await standAt(s, sp.x, sp.top, sp.z);
  await setBlock(s, sp.x + 1, sp.top, sp.z, K.B_BRICKS);
  await cmd(s, 17); await run(s, 400, 0);
  if (how === 2) for (let i = 0; i < 20 && ((await info(s, 0, 0)).saved & 16) === 0; i++) await run(s, 100, 0);      // (the console writes changed regions every thirty seconds: the first refusal comes with the next write)
  const owed = (await info(s, 0, 0)).saved;
  await pressOnce(s, BTN.START, 3); await run(s, 3, 0); await pressOnce(s, BTN.B, 3); let st = await run(s, 3, 0);
  if (st.mode !== 1) return { owed, left: false, why: 'no title' };
  if (how !== 1) { await pressOnce(s, BTN.RIGHT, 3); }
  else { await pressOnce(s, BTN.DOWN, 4); await run(s, 6, 0); await pressOnce(s, BTN.DOWN, 4); await run(s, 6, 0); await pressOnce(s, BTN.A, 4); await run(s, 8, 0); await pressOnce(s, BTN.A, 4); }       // the list: NEW WORLD, START
  let left = false;
  for (let i = 0; i < (max || 120) && !left; i++) { st = await tk(s, 0); if (st.mode === 0) left = true; }
  if (left && how !== 1) { await untilMode(s, 1, 4000); await pressOnce(s, BTN.LEFT, 3); await untilMode(s, 1, 4000); }      // back: the title's choice is kept between runs
  return { owed, left };
}
async function leftoversSection() {
  section('the islands leave nothing in the Long Land; a full store');
  const b = await bowlLights(null);
  check(b.put && !b.lit, 'an emberstone in the cell that is the small isle\'s bowl is a block like any other: no cairn lights, no banner');
  control((await bowlLights(mutate(CART, 'if (g_world == 3) { return 0 - 1; }\n    if (g_world != 1) { return (x == CX', 'if (g_world != 1) { return (x == CX'))).lit, 'the islands\' bowl left in the Long Land: the small isle\'s cairn lights there');
  const f = await islandFolk(null);
  check(f.length === 0, 'no Toll, Mossback or Slagling of the islands\' places comes near the home tower (' + f.join(',') + ')');
  control((await islandFolk(mutate(CART, 'if (g_world == 3) { return; }\n    if (c_count_kind(K_MOSS) == 0) {', 'if (c_count_kind(K_MOSS) == 0) {'))).length > 0, 'the islands\' places left in: the Toll or the Mossback stands in the Long Land');
  control((await islandFolk(mutate(CART, 'if (g_world != 3 && g_time >= g_slag_gone', 'if (g_time >= g_slag_gone'))).length > 0, 'the glowing hall left in: Slaglings come out of the ground');
  const n = await names(null);
  check(n.named === 27 && n.used === 0, 'the blocks 98 to 124 have their names (' + n.named + ' of 27), and none shows its name as its use (' + n.used + ')');
  control((await names(mutate(CART, 'if (lt_has(id)) { return lt_name(id); }\n', ''))).named === 0, 'the table\'s names left out of item_name: every new block reads "?"');
  const l = await ledgerInk(null);
  const l9 = await ledgerInk(mutate(CART, 'if (g_world == 3) { fires_ledger(); }', 'if (g_world == 9) { fires_ledger(); }'));
  check(l.mode === 4 && l.ink > 40 && l.ink < 400, 'the ledger of the Long Land shows the fires (none burns yet), not the small isle\'s nine steps (' + l.ink + ' pixels)');
  control(l9.ink > 800, 'the islands\' steps left in the ledger (' + l9.ink + ' pixels)');
  for (const how of [0, 1, 2]) {
    const r = await leavesFull(null, how);
    check(r.owed !== 0 && r.left, (how === 2 ? 'the world files are full' : 'the store is full') + ' (vox_saved ' + r.owed + '): the title still ' + (how === 1 ? 'begins a new world (which is what frees it)' : 'goes to another world'));
  }
  control(!(await leavesFull(mutate(CART, 'if ((s & 1) == 0 || (s & 22) != 0) {', 'if ((s & 1) == 0) {'), 0)).left, 'a full store waited for: the title does not leave the Long Land');
  control(!(await leavesFull(mutate(CART, 'if ((s & 1) == 0 || (s & 22) != 0) {', 'if ((s & 1) == 0 || (s & 6) != 0) {'), 2)).left, 'full world files waited for: every press at the title stands thirty seconds');
}

main().then(() => {
  console.log('cairnlight_long_test: ' + (fails ? 'FAIL (' + fails + ' failures)' : 'PASS') + ' ' + checks + ' checks');
  process.exit(fails ? 1 : 0);
}).catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_long_test: FAIL (exception)'); process.exit(1); });
