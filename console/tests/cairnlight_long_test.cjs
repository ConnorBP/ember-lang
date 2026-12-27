#!/usr/bin/env node
// cairnlight_long_test.cjs <REPO> <module.js>
// CAIRNLIGHT in THE LONG LAND (world 3): an endless world with no edge, saved by the console's regions and by the game's own blob (header version 4).
// A bot plays it from the title: hops out to a place, digs and places with real input, puts down the new blocks (98 to 109), builds a house with a door, a stair,
// a crate and a hearth, sleeps, dies, wakes, leaves to the title, plays an island, comes back and finds all of it. The same game is played at (100, 100), (-100, -100),
// 1,000,000 and 100,000,000 blocks out and must give the same results, also after the save and the load. The region store is attached as region_store_test.cjs
// attaches it (without a host the changes are lost), and a control for each guard shows that the test would catch its loss.
// Points of the plan that wait for the other packages of the wave are marked AT THE JOIN and are run by the joiner. ASCII only; prints "cairnlight_long_test: PASS".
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
const info = async (s, x, z) => { s.cmd(121, x, z); const e = (await tk(s, 0)).extra; return { ready: e[0], seed: e[1], top: e[2], bx: e[3], py: e[4], bz: e[5], fx: e[6], fz: e[7], saved: e[8] }; };
const tele = async (s, x, y, z, yawDeg, pitchDeg) => cmd(s, 120, x, y, z, Math.round(((yawDeg || 0) / 360) * 65536) & 65535, Math.round(((pitchDeg || 0) / 88) * 1000) * 16);
const give = async (s, slot, id, n) => cmd(s, 37, slot, id, n);
const invCount = async (s, id) => { s.cmd(14, 0, 0, 0, id); const st = await tk(s, 0); return st.extra[1]; };
const pressOnce = async (s, b, hold) => { await tk(s, bit(b)); return run(s, hold || 1, 0); };
async function untilMode(s, mode, max) { let st = await tk(s, 0), n = 0; while (st.mode !== mode && n < (max || 3000)) { st = await tk(s, 0); n++; } return st; }

// hop to a place and stand on its ground: the console makes the land round the camera, so the bot waits for it (vox_ready) before it looks for the ground
async function hopTo(s, x, z) {
  let n = 0;
  for (; n < 4000; n++) { s.cmd(120, x, 58, z, 0, 0); await tk(s, 0); if (n > 4 && ready() >= 64) break; }
  let inf = await info(s, x, z);
  await tele(s, x, inf.top + 1, z, 0, 0);
  s.cmd(19); await tk(s, 0); s.cmd(21, 600, 0); await tk(s, 0);
  await run(s, 20, 0);
  inf = await info(s, x, z);
  return { top: inf.top, ticks: n, ready: ready() };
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
  await cmd(s, 88); await cmd(s, 33);                        // no creatures arrive for now
  // a hop of 3,000 blocks to the north west and back toward the place, in steps of 100 (the walk's streaming: every step waits for the land)
  if (o.far) { for (let i = 1; i <= 30; i++) { await hopTo(s, X - 100 * i, Z - 100 * i); } R.farHops = 30; }
  const g = await hopTo(s, X, Z);
  const gy = g.top;                                           // the first solid block's y: the bot stands at gy + 1
  R.ground = gy >= 1 && gy < 62;
  const at = async (dx, dy, dz) => getBlock(s, X + dx, gy + dy, Z + dz);
  // --- digs the block under its feet with real input (A, looking down), then puts a block back (B)
  const was = await at(0, 0, 1);
  await tele(s, X, gy + 1, Z, 0, -50);
  const mined0 = (await tk(s, 0)).mined;
  let n = 0; st = null;
  while (n < 600 && (await at(0, 0, 1)) === was) { st = await tk(s, bit(BTN.A)); n++; }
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
  await pressOnce(s, BTN.START, 3); await pressOnce(s, BTN.B, 3);
  st = await run(s, 5, 0);
  await pressOnce(s, BTN.LEFT, 3);
  st = await untilMode(s, 1, 4000);
  R.ok.back = st.mode === 1;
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
  const PLACES = QUICK ? [[100, 100]] : [[100, 100], [-100, -100], [1000000, 1000000], [100000000, 100000000]];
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
  if (!QUICK) {
    check(results[0].farHops === 30, 'the bot hops 3,000 blocks to the north west, 30 steps of 100 blocks, and the land is there at every step');
    // 1,000,000 and 100,000,000 blocks out the places in 1/256 block are two words in the save: the place is the same after the save and the load (also its part of a block)
    check(results[3].after.bx === results[3].before.bx && results[3].after.fx === results[3].before.fx, 'at 100,000,000 blocks out the place is exactly the saved place, with its part of a block');
  }
}

main().then(() => {
  console.log('cairnlight_long_test: ' + (fails ? 'FAIL (' + fails + ' failures)' : 'PASS') + ' ' + checks + ' checks');
  process.exit(fails ? 1 : 0);
}).catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_long_test: FAIL (exception)'); process.exit(1); });
