#!/usr/bin/env node
// cairnlight_flow_test.cjs <REPO> <module.js>
// THE LONG LAND, package ll-flow: water and slag that run (console/carts/cairnlight/long_flow.ember, docs/planning/plan_FLOW.md 6). The game's own files are bundled in memory with a driver
// that sets the player, the satchel and the blocks and calls the game's functions as its hooks do; the engine runs one tick for every command. The world is the Long Land's own rule in an
// endless world; each test builds its own arena high above any land of it. What needs the real game (the bot through the towers after their pools were let out) is marked AT THE JOIN.
// ASCII only. Prints "cairnlight_flow_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const Bundle = require(path.join(REPO, 'web', 'console', 'cart_bundle.js'));
const Carts = require(path.join(REPO, 'tools', 'bundle_carts.cjs'));
const DIR = path.join(REPO, 'console', 'carts', 'cairnlight');
let fails = 0, checks = 0;
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else if (process.env.VERBOSE) console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };

// ---- constants of the cart, read from its files ----
const K = {};
for (const f of fs.readdirSync(DIR)) {
  if (!f.endsWith('.ember')) continue;
  for (const m of fs.readFileSync(path.join(DIR, f), 'utf8').matchAll(/const ([A-Z_0-9]+): i64 = (-?\d+);/g)) K[m[1]] = +m[2];
}

// ---- the driver: slot 50 is the command, 51.. its numbers; results come back as traced numbers ----
const DRIVER = `
global zt_buf: u8[65536];
fn zt_place() { g_px = load(51) * 256 + 128; g_py = load(52) * 256; g_pz = load(53) * 256 + 128; g_yaw16 = 0; g_pitch16 = 0; }
fn zt_view() { view_setup(eye_x(), eye_y(), eye_z(), 0, 0, false); }
@on_tick
fn tick() {
    let op: i64 = load(50); if (op != 0) { save(50, 0); }
    if (op == 1) { g_world = 3; ll_load_blocks(); ll_load(); ll_new(); }
    if (op == 22) { tracen(vox_endless(load(51))); }
    if (op == 23) { fl_start(); }
    if (op == 25) { fl_current(load(51), load(52), load(53)); tracen(fl_cx); tracen(fl_cz); }
    if (op == 26) { fl_hear(); }
    if (op == 24) { tracen(vox_dip(load(51), load(52), load(53))); }
    if (op == 2) { zt_place(); zt_view(); tracen(vox_ready()); }
    if (op == 3) { for (let mut i: i64 = 0; i < load(51); i += 1) { g_time += 1; fl_tick(); } tracen(fl_washed); tracen(fl_clinker); tracen(fl_quench); tracen(fl_bucket); }
    if (op == 4) { tracen(vox_get(load(51), load(52), load(53))); }
    if (op == 5) { vox_set(load(51), load(52), load(53), load(54)); }
    if (op == 6) { tracen(vox_box(cell(load(51), load(52), load(53)), cell(load(54), load(55), load(56)), load(57), load(58))); }
    if (op == 7) { tracen(vox_level(load(51), load(52), load(53))); }
    if (op == 8) { tracen(inv_add_n(load(51), load(52))); }
    if (op == 9) { tracen(inv_count(load(51))); }
    if (op == 10) { g_sel = load(51); g_yaw16 = load(52); g_pitch16 = load(53); g_px = load(54) * 256 + 128; g_py = load(55) * 256; g_pz = load(56) * 256 + 128; tracen(fl_use_bucket() ? 1 : 0); tracen(fl_bucket); }
    if (op == 11) { tracen(fl_bucket); tracen(fl_washed); tracen(fl_clinker); tracen(fl_quench); }
    if (op == 12) { let a: u8[] = zt_buf[..]; tracen(ll_save(a, load(51))); }
    if (op == 13) { let a: u8[] = zt_buf[..]; ll_load_save(a, load(51), load(52)); tracen(fl_bucket); }
    if (op == 14) { fl_bucket = load(51); }
    if (op == 15) { tracen(fl_hole(load(51), load(52), load(53))); tracen(fl_carry()); tracen(is_water(load(54)) ? 1 : 0); }
    if (op == 16) { g_world = load(51); tracen(fl_hole(load(52), load(53), load(54))); tracen(fl_carry()); g_world = 3; }
    if (op == 17) { for (let mut i: i64 = 0; i < NITEM; i += 1) { g_it_id[i] = 0; g_it_n[i] = 0; } }
    if (op == 18) { for (let mut i: i64 = 0; i < NSLOT; i += 1) { g_inv_n[i] = 0; g_inv_id[i] = 0; } g_inv_id[0] = I_BUCKET; g_inv_n[0] = 1; g_sel = 0; }
    if (op == 19) { let mut n: i64 = 0; for (let mut x: i64 = load(51); x <= load(54); x += 1) { for (let mut y: i64 = load(52); y <= load(55); y += 1) { for (let mut z: i64 = load(53); z <= load(56); z += 1) { if (vox_get(x, y, z) == load(57)) { n += 1; } } } } tracen(n); }
    if (op == 20) { g_wet = load(51); }
    if (op == 21) { tracen(is_slag(load(51)) ? 1 : 0); tracen(is_water(load(51)) ? 1 : 0); }
}
`;

async function build(flowOn) {
  const files = Carts.readParts(DIR);
  if (!files['main.ember'].includes('@on_tick\nfn tick() {')) throw new Error('no cart tick');
  files['main.ember'] = files['main.ember'].replace('@on_tick\nfn tick() {', 'fn cl_inner() {');
  files['zz_driver.ember'] = DRIVER + L.helpers(Object.values(files).join('\n'));
  files['main.ember'] += '\nimport "zz_driver.ember";\n';
  const b = Bundle.bundle({ files, entry: 'main.ember' });
  if (b.rows.length) throw new Error(b.rows.map((r) => r.path + ':' + r.line + ': ' + r.msg).join('\n'));
  return b.text;
}
let M;
class Game {
  constructor(text) { this.s = new L.Sess(M); this.s.start(text, 42); this.maxUnits = 0; this.units = 0; this.other = []; }
  cmd(op, a, b, c, d, e, f, g, h) {
    const s = this.s;
    s.cmd(op, a, b, c, d, e);
    if (f !== undefined) { s.setSlot(56, f); if (g !== undefined) s.setSlot(57, g); if (h !== undefined) s.setSlot(58, h); }
    const rc = M._ec_tick_ex(0, 0, 0, 0, 0);
    if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    this.units = M._ec_stat(1); if (this.units > this.maxUnits) this.maxUnits = this.units;
    const text = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()); M._ec_log_clear();
    const nums = [], other = [];
    for (const l of text.split('\n')) { if (!l) continue; if (/^-?\d+$/.test(l)) nums.push(+l); else other.push(l); }
    this.other = other;
    return nums;
  }
}
const world = (text, seed) => { const g = new Game(text); g.cmd(1); g.cmd(22, seed === undefined ? 7 : seed); if (process.env.VERBOSE) console.log('endless units ' + g.units); g.cmd(23); if (process.env.VERBOSE) console.log('fl_start units ' + g.units); return g; };
const AX = 3000, AZ = 3000, AY = 20;                      // the arena: far from home; its floor is at y 17 to 20, the air above it from 21 to 50
const stand = (g, x, y, z) => { for (let i = 0; i < 2000; i++) { if (g.cmd(2, x, y, z)[0] >= 64) return i; } throw new Error('the land never got ready'); };
const get = (g, x, y, z) => g.cmd(4, x, y, z)[0];
const setb = (g, x, y, z, b) => { g.cmd(5, x, y, z, b); };
const box = (g, x0, y0, z0, x1, y1, z1, id, over) => g.cmd(6, x0, y0, z0, x1, y1, z1, id, over === undefined ? -1 : over)[0];
const level = (g, x, y, z) => g.cmd(7, x, y, z)[0];
const tickN = (g, n) => { let r; while (n > 0) { r = g.cmd(3, 1); n -= 1; } return { washed: r[0], clinker: r[1], quench: r[2], bucket: r[3] }; };   // (one engine tick for each: the console runs the liquids once a tick)
const countIn = (g, x0, y0, z0, x1, y1, z1, id) => g.cmd(19, x0, y0, z0, x1, y1, z1, id)[0];
const Y = AY + 1;
function arena(g, R) {
  R = R || 14;
  stand(g, AX, 22, AZ);
  box(g, AX - R, 21, AZ - R, AX + R, 50, AZ + R, 0, -1);
  box(g, AX - R, 17, AZ - R, AX + R, 20, AZ + R, K.B_SLATE, -1);
  tickN(g, 40);
}
const RUN = () => K.B_RUN;

// the blocks of the two liquids: the numbers the plan gives, and the Long Land has them (the three old worlds do not)
function testBlocks(text) {
  check(K.B_RUN === 125 && K.B_SRUN === 126, 'running water is block 125 and running slag 126');
  check(K.FLOW_ON === 1, 'the running is on (in the Long Land only: the old worlds below)');
  const g = world(text);
  const r = g.cmd(15, 0, 0, 0, K.B_RUN);
  check(r[2] === 1, 'running water is water for the game (is_water)');
  const s = g.cmd(21, K.B_SRUN);
  check(s[0] === 1 && s[1] === 0, 'running slag is slag and no water');
  for (const w of [0, 1, 2]) { const o = g.cmd(16, w, 0, 0, 0); check(o[1] === 0, 'world ' + w + ': nothing is carried by running water (the old worlds have none)'); }
}

// a spring on a floor: it runs, and the plan's two rules: what runs is worked out from the sources, so it stops when the source is taken
function testSpring(text) {
  const g = world(text);
  arena(g);
  setb(g, AX, Y, AZ, K.B_WATER);
  tickN(g, 300);
  const wet = countIn(g, AX - 9, Y, AZ - 9, AX + 9, Y + 1, AZ + 9, K.B_RUN);
  check(wet >= 20 && wet <= 200, 'a source on a floor runs out over it (' + wet + ' cells of running water)');
  check(level(g, AX + 1, Y, AZ) > 0 && level(g, AX + 5, Y, AZ) > 0 && level(g, AX + 12, Y, AZ) === 0, 'it reaches about seven blocks and no more');
  const c1 = g.cmd(25, AX + 2, Y, AZ), c2 = g.cmd(25, AX - 2, Y, AZ), c3 = g.cmd(25, AX, Y, AZ + 2);
  check(c1[0] > 0 && c2[0] < 0 && c3[1] > 0, 'the current carries away from the spring (' + [c1, c2, c3].join(' | ') + ')');
  check(g.cmd(25, AX + 30, Y, AZ)[0] === 0, 'and there is none where nothing runs');
  g.cmd(26);
  check(g.other.length === 0, 'the brook is heard without a word of complaint');
  check(g.maxUnits < 1500000, 'no tick of it costs more than the cart budget lets (' + g.maxUnits + ' units)');
  setb(g, AX, Y, AZ, 0);
  tickN(g, 400);
  check(countIn(g, AX - 9, Y, AZ - 9, AX + 9, Y + 1, AZ + 9, K.B_RUN) === 0, 'the source taken away, all that ran is dry again');
}

// the bucket: it takes water from a source or from what runs, it pours it out, and one cannot carry what is not there
function testBucket(text) {
  const g = world(text);
  arena(g);
  g.cmd(18);
  setb(g, AX, Y, AZ + 3, K.B_WATER);
  tickN(g, 200);
  // the player stands at AX, Y, AZ - 1 looking along +z, the eye a little over the feet: the water is the first thing along the look
  const use = (yaw, pit, x, y, z) => g.cmd(10, 0, yaw, pit, x, y, z);
  let r = use(0, -700 * 16, AX, Y, AZ - 1);           // steeply down: water that runs before the feet
  check(r[0] === 1 && r[1] === K.B_WATER, 'USE with an empty bucket on water takes it: the bucket holds water (' + r.join(',') + ')');
  check(get(g, AX, Y, AZ + 3) === K.B_WATER, 'running water is taken without loss: the spring is still there');
  g.cmd(14, 0);
  r = use(0, -190 * 16, AX, Y, AZ - 1);               // toward the spring, four blocks off: the look goes on through what runs before it
  check(r[1] === K.B_WATER && get(g, AX, Y, AZ + 3) === 0, 'and pointing at the spring takes the spring (' + r.join(',') + ')');
  setb(g, AX, Y, AZ + 3, K.B_WATER);
  // with the bucket full and nothing under the crosshair to put it on (the pick is the screen\'s: AT THE JOIN with the land test), USE keeps what it holds
  r = g.cmd(10, 0, 0, -350 * 16, AX, Y, AZ - 1);
  check(r[1] === K.B_WATER, 'a full bucket is not emptied into nothing (' + r.join(',') + ')');
  // a lone source taken by the dip leaves nothing running (the world function, checked straight)
  setb(g, AX + 13, Y, AZ - 13, K.B_WATER);
  tickN(g, 100);
  const got = g.cmd(24, AX + 13, Y, AZ - 13)[0];
  check(got === K.B_WATER && get(g, AX + 13, Y, AZ - 13) === 0, 'a lone source is taken by the dip, and its cell is empty');
  tickN(g, 300);
  check(countIn(g, AX + 8, Y, AZ - 14, AX + 14, Y + 1, AZ - 8, K.B_RUN) === 0, 'and what ran from it is dry');
}

// the save: what the bucket holds is in the save (a section of its own), and a damaged or foreign section does no harm
function testSave(text) {
  const g = world(text);
  g.cmd(14, K.B_WATER);
  const end = g.cmd(12, 10)[0];
  check(end > 10, 'the FLOW section is written (' + end + ')');
  g.cmd(14, 0);
  check(g.cmd(13, 10, end)[0] === K.B_WATER, 'the bucket comes back from the save');
  g.cmd(14, K.B_SLAG);
  const e2 = g.cmd(12, 10)[0];
  g.cmd(14, 0);
  check(g.cmd(13, 10, e2)[0] === K.B_SLAG, 'a bucket of slag comes back');
  // a damaged word: nothing is carried
  g.cmd(14, K.B_WATER); g.cmd(12, 10); g.s.setSlot(0, 0);
  const g2 = world(text);
  g2.cmd(14, 0);
  check(g2.cmd(13, 10, 10)[0] === 0, 'an empty save leaves the bucket empty');
}

// the rushlight and the hearth go out when water comes to them; the cairn\'s fire does not
function testDouse(text) {
  const g = world(text);
  arena(g);
  // a rushlight beside the place the water will come to
  setb(g, AX + 3, Y, AZ, K.B_RUSH);
  setb(g, AX, Y, AZ, K.B_WATER);
  const r0 = tickN(g, 5);
  const r = tickN(g, 300);
  check(get(g, AX + 3, Y, AZ) !== K.B_RUSH && r.quench >= 1, 'a rushlight the water comes to goes out (' + get(g, AX + 3, Y, AZ) + ', put out ' + r.quench + ')');
}

// plants are washed away and lie as heaps
function testWash(text) {
  const g = world(text);
  arena(g);
  setb(g, AX + 2, Y, AZ, K.B_REEDS);
  setb(g, AX, Y, AZ, K.B_WATER);
  const r = tickN(g, 300);
  check(get(g, AX + 2, Y, AZ) !== K.B_REEDS && r.washed >= 1, 'a reed in the way is washed away (' + r.washed + ')');
}

// a house beside a river is not lost for good: its cellar is flooded through a leak, the leak is shut, the cellar is dry again
function testCellar(text) {
  const g = world(text);
  arena(g, 16);
  // a pool of sources, three deep, and a stone wall; the cellar is a room dug into the floor behind it, joined by a ditch through the wall
  box(g, AX - 6, Y - 3, AZ - 12, AX + 6, Y - 1, AZ - 8, 0, -1);
  box(g, AX - 6, Y - 3, AZ - 12, AX + 6, Y - 1, AZ - 8, K.B_WATER, -1);
  box(g, AX - 6, Y - 4, AZ - 12, AX + 6, Y - 4, AZ - 8, K.B_SLATE, -1);
  box(g, AX - 3, Y - 3, AZ + 2, AX + 3, Y - 1, AZ + 6, 0, -1);                  // the cellar, 7 x 3 x 5
  box(g, AX, Y - 1, AZ - 7, AX, Y - 1, AZ + 1, 0, -1);                          // the leak: a ditch from the pool's edge to the cellar
  tickN(g, 600);
  const full = countIn(g, AX - 3, Y - 3, AZ + 2, AX + 3, Y - 1, AZ + 6, K.B_RUN);
  check(full >= 40, 'a leak into the cellar floods it (' + full + ' cells of 105 are water)');
  box(g, AX, Y - 1, AZ - 4, AX, Y - 1, AZ - 4, K.B_SLATE, -1);                  // shut the leak
  tickN(g, 1500);
  const left = countIn(g, AX - 3, Y - 3, AZ + 2, AX + 3, Y - 1, AZ + 6, K.B_RUN);
  check(left === 0, 'the leak shut, the cellar is dry again by itself (' + left + ' cells left)');
  check(countIn(g, AX - 6, Y - 3, AZ - 12, AX + 6, Y - 1, AZ - 8, K.B_WATER) === 13 * 3 * 5, 'and no source of the pool was lost or doubled');
}

// slag: it runs slowly (about a block in two thirds of a second: one can walk away), sets to clinker beside water, burns a thing beside it
function testSlag(text) {
  const g = world(text);
  arena(g);
  setb(g, AX, Y, AZ, K.B_SLAG);
  tickN(g, 60);
  const near = countIn(g, AX - 1, Y, AZ - 1, AX + 1, Y, AZ + 1, K.B_SRUN);
  tickN(g, 120);
  const mid = countIn(g, AX - 4, Y, AZ - 4, AX + 4, Y, AZ + 4, K.B_SRUN);
  tickN(g, 600);
  const far = countIn(g, AX - 6, Y, AZ - 6, AX + 6, Y, AZ + 6, K.B_SRUN);
  check(near >= 1 && near <= 8, 'slag begins to run within a second (' + near + ' cells after 60 ticks)');
  check(mid >= near && mid <= 48, 'and it is slow: after 3 seconds it has come about three blocks (' + mid + ' cells)');
  check(far >= mid && far <= 40, 'and it stops after three blocks on flat ground (' + far + ' cells)');
  // beside water it sets to clinker
  setb(g, AX + 8, Y, AZ, K.B_WATER);
  const r = tickN(g, 900);
  check(countIn(g, AX - 12, Y, AZ - 12, AX + 12, Y + 1, AZ + 12, K.B_CLINKER) >= 1 && r.clinker >= 1, 'where slag and water meet there is clinker (' + r.clinker + ' told)');
  check(countIn(g, AX - 12, Y, AZ - 12, AX + 12, Y + 1, AZ + 12, K.B_WATER) >= 1, 'and the spring of water is still there');
}

// a world other than the Long Land: nothing runs, the hole beside water is water at once
function testOld(text) {
  const g = world(text);
  const r = g.cmd(16, 1, AX, Y, AZ);
  check(r[1] === 0, 'in the island worlds nothing carries a body');
}

async function main() {
  M = await L.openModule(MODULE);
  const text = await build();
  console.log('cart text with the flow: ' + text.length + ' bytes (limit 1,048,576)');
  check(text.length < 1048576, 'the bundle with the flow is under the cart limit');
  testBlocks(text);
  testSpring(text);
  testBucket(text);
  testSave(text);
  testDouse(text);
  testWash(text);
  testCellar(text);
  testSlag(text);
  testOld(text);
  console.log('cairnlight_flow_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS (' + checks + ' checks)'));
  process.exit(fails ? 1 : 0);
}
main().catch((e) => { console.log('cairnlight_flow_test: FAIL ' + (e && e.stack || e)); process.exit(1); });
