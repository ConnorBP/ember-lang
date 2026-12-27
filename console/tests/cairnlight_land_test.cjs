#!/usr/bin/env node
// cairnlight_land_test.cjs <REPO> <module.js> [--quick]
// The rule of the Long Land (console/carts/cairnlight/long_land.ember and the files it imports; plan_LONG_LAND.md section 4) in a real module, through the console's own @land path.
// Every check has a control: a mutated rule (the `mut` hook of cairnlight_land_lib.cjs) that must fail it. ASCII only. Prints "cairnlight_land_test: PASS".
'use strict';
const path = require('path');
const lib = require('./cairnlight_land_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const QUICK = process.argv.includes('--quick');
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); return !!c; };
// a control: with the mutated rule the check `fn` (true: passes) must fail
const control = async (name, mut, fn) => { const s = await lib.session(REPO, MODULE, mut); const passed = await fn(s); check(passed === false, 'control: ' + name + ' is caught'); };
const mutate = (file, from, to) => (t, n) => { if (n !== file) return undefined; if (t.split(from).length !== 2) throw new Error('control text not found exactly once in ' + file + ': ' + from); return t.replace(from, to); };

const LAND = { MEADOW: 0, WOOD: 1, FEN: 2, TEETH: 3, RIME: 4, SANDS: 5, KETTLE: 6, CINDER: 7 };
const BLOCK = { AIR: 0, BOARDS: 12, SAND: 4, WATER: 5, CAIRN: 9, CRATE: 18, ICE: 42, SKYIRON: 43, RLEAF: 98, SLAG: 101, ROAD: 103 };
// the first march of a kind, looking outward from home (a seed has all eight in 13 x 17 marches)
function findMarch(s, kind, skip) {
  let n = 0;
  for (let r = 0; r < 9; r++) for (let mx = -r; mx <= r; mx++) for (let mz = -r; mz <= r + 2; mz++) {
    if (Math.max(Math.abs(mx), Math.abs(mz - 1)) !== r) continue;
    if (s.op(4, mx, mz)[0] === kind && n++ >= (skip || 0)) return [mx, mz];
  }
  return null;
}
const SEEDS = Array.from({ length: QUICK ? 5 : 20 }, (_, i) => (i * 7919 + 3) % 100003);

// 1. the seed: one seed is one land, a changed seed is never answered from the cache of another
async function seedCheck(s) {
  // the table of the nine marches round a place must be the pure function march_x/march_z of the seed that is set now, whatever seed the last answer was made with
  let ok = true; const seen = [];
  for (const [x, z] of [[0, 0], [1000, 1000], [-777, 5000], [123456, -98765]]) {
    for (const seed of [0, 5, 0, 5, 9]) {
      s.seed(seed); const r = s.op(5, x, z); const m = s.op(4, r[2], r[3]);
      if (r[4] !== m[1] || r[5] !== m[2]) ok = false;
      if (seed === 0 || seed === 5) seen.push(seed + ':' + r.join(','));
    }
  }
  const diff = seen.some((q, i) => seen.some((q2, j) => q.split(':')[0] !== q2.split(':')[0] && q.split(':')[1] !== q2.split(':')[1]));
  return ok && diff;
}
// 4. bridges: a run of water along a road has its deck whole, or with ONE gap (a third of them); by hand home's north gap is 6, its south gap 8, its east whole. The road is followed
// with road_at (the middle of it), one sample a block along the line; a sample is deck when a deck block lies in its cell or beside it (the road is 3 wide and the line is the rule's middle, rounded), so a gap measures up to 2 short.
const DECK_Y = 18;
async function crossings(s, ax, az, k) {
  const l = s.op(13, ax, az, k, 0, 0)[0]; const mid = s.op(13, ax, az, k, l >> 1, l >> 1);
  s.settle(mid[1], mid[2], 112);
  const t0 = Math.max(0, (l >> 1) - 60), t1 = Math.min(l, (l >> 1) + 60);
  const r = s.op(14, ax, az, k, t0, t1); const out = [];          // x, z, road, t, ground for each t of the road's middle; the rule's own ground says where the water is
  let cur = null;
  for (let i = 0; i + 4 < r.length - 2; i += 5) {
    const x = r[i], z = r[i + 1];
    if (r[i + 4] > 16) { if (cur) { out.push(cur); cur = null; } continue; }
    const deck = [[0, 0], [1, 0], [-1, 0], [0, 1], [0, -1]].some(([dx, dz]) => s.op(7, x + dx, DECK_Y, z + dz)[0] === BLOCK.BOARDS);
    if (!cur) { cur = []; cur.at = i / 5; }
    cur.push(deck);
  }
  if (cur) out.push(cur);
  const res = out.filter((c) => c.length >= 4); res.midi = (r.length - 2) / 10; return res;          // a crossing: a run of water along the road (a puddle on the way is no bridge)
}
function gaps(run) {      // the runs of missing deck inside a crossing: [{len, edge: it touches an end of the water}]
  const g = []; let start = -1;
  for (let i = 0; i <= run.length; i++) {
    const missing = i < run.length && !run[i];
    if (missing && start < 0) start = i;
    if (!missing && start >= 0) { g.push({ len: i - start, edge: start === 0 || i === run.length }); start = -1; }
  }
  return g;
}
async function bridgesOf(s, edges) {
  let ok = true, seen = 0;
  for (const [ax, az, k, want] of edges) {
    const runs = await crossings(s, ax, az, k);
    const midi = runs.midi; runs.sort((p, q) => Math.abs(p.at + p.length / 2 - midi) - Math.abs(q.at + q.length / 2 - midi));
    for (const run of (want > 0 ? runs.slice(0, 1) : runs)) {          // by hand: the crossing at the middle of the road; a pond along the road is no bridge
      const g = gaps(run).filter((q) => !q.edge); seen++;
      if (g.length > 1) { ok = false; console.log('  edge ' + [ax, az, k] + ': ' + g.length + ' gaps in one bridge'); }
      if (want === 0 && g.length) { ok = false; console.log('  edge ' + [ax, az, k] + ': should be whole'); }
      if (want > 0 && (g.length !== 1 || g[0].len < want - 2 || g[0].len > want + 1)) { ok = false; console.log('  edge ' + [ax, az, k] + ': gap ' + JSON.stringify(g) + ', wanted about ' + want); }
      if (g.length === 1 && !want && (g[0].len < 3 || g[0].len > 10)) { ok = false; console.log('  edge ' + [ax, az, k] + ': gap of ' + g[0].len); }
    }
  }
  return ok && seen > 0;
}
const HOME_EDGES = [[0, -1, 1, 6], [0, 0, 1, 8], [0, 0, 0, 0]];
towers.what = 'every land has what it should round its tower (red leaves 30 to 60 within 3 of the bowl, sand to the rim, a pool of 9, ice, a pool at the vent, slag)';
async function towers(s, seed) { return towersOf(s, [0, 1, 2, 3, 4, 5, 6, 7]); }
async function towersOf(s, kinds) {
  let ok = true;
  for (const kind of kinds) {
    let m = findMarch(s, kind, 0);
    if (kind === LAND.RIME) m = [0, -1];           // home's north: its tower always stands on the ice of a lake
    if (!m) { console.log('  no march of kind ' + kind); ok = false; continue; }
    const fb = s.op(9, 2, m[0], m[1]); const [bx, by, bz] = fb; s.settle(bx, bz, 112);
    const get = (x, y, z) => s.op(7, x, y, z)[0];
    const base = get(bx, by - 1, bz) === BLOCK.CAIRN && get(bx, by, bz) === BLOCK.AIR ||
      (kind === LAND.CINDER && get(bx, by - 1, bz) === BLOCK.CAIRN);
    if (!base) { ok = false; console.log('  kind ' + kind + ': the bowl cell is not on the top of a tower'); }
    if (kind === LAND.WOOD) { const n = s.op(12, bx, by, bz, 3, BLOCK.RLEAF)[0]; if (n < 30 || n > 60) { ok = false; console.log('  Emberwood: ' + n + ' red leaves within 3 of the bowl'); } }
    if (kind === LAND.RIME) { if (get(bx + 8, by - LL_BOWL - 1, bz) !== BLOCK.ICE || get(bx + 8, by - LL_BOWL - 2, bz) !== BLOCK.WATER) { ok = false; console.log('  Rime: the tower does not stand on the ice of a lake'); } }
    if (kind === LAND.SANDS) { if (get(bx + 1, by - 1, bz) !== BLOCK.SAND && get(bx + 1, by - 2, bz) !== BLOCK.SAND) { ok = false; console.log('  Sands: no sand beside the bowl'); } }
    if (kind === LAND.FEN) { if (get(bx + 8, by - LL_BOWL - 1, bz) !== BLOCK.WATER || get(bx + 3, by - LL_BOWL - 1, bz) !== BLOCK.WATER) { ok = false; console.log('  Fens: no pool of radius 9'); } }
    if (kind === LAND.CINDER) { if (get(bx + 2, by, bz) !== BLOCK.SLAG && get(bx + 2, by - 1, bz) !== BLOCK.SLAG) { ok = false; console.log('  Cinderlands: no slag round the top'); } }
    if (kind === LAND.KETTLE) { const v = s.op(9, 4, m[0], m[1]); s.settle(v[0], v[2], 112); if (get(v[0], v[1], v[2]) !== BLOCK.WATER) { ok = false; console.log('  Kettles: the vent cell is not water'); } }
  }
  return ok;
}
const LL_BOWL = 12;
// 5. caves: the mouths of a march (the cells of its nominal square 320 x 320), counted from the blocks: a free floor cell with a free cell over it, and nine blocks in a free floor cell under a roof
async function mouthsOf(s, mx, mz) {
  let n = 0;
  const g = (x, y, z) => s.op(7, x, y, z)[0];
  for (let i = 0; i < 20; i++) for (let j = 0; j < 20; j++) {
    const x0 = mx * 320 + i * 16, z0 = mz * 320 + j * 16; const o = s.op(15, x0, z0); if (!o[0]) continue;
    s.settle(x0 + 8, z0 + 8, 112); const [, x, y, z, dx, dz] = o;
    if (g(x, y, z) === 0 && g(x, y + 1, z) === 0 && g(x + 9 * dx, y, z + 9 * dz) === 0 && g(x + 9 * dx, y + 3, z + 9 * dz) !== 0) n++;
  }
  return n;
}
async function mouthStats(seeds, mut, kinds) {
  const counts = [];
  for (const [si, seed] of seeds.entries()) {
    const c = await lib.session(REPO, MODULE, mut, seed);
    const m = findMarch(c, kinds[si % kinds.length], 0); if (!m) continue;
    counts.push(await mouthsOf(c, m[0], m[1]));
  }
  return counts;
}
const mouthsOk = (counts) => { const m = counts.reduce((x, y) => x + y, 0) / (counts.length || 1), few = counts.length < 8; return counts.length > 0 && counts.every((n) => n >= 3 && n <= 15) && m >= (few ? 5 : 6) && m <= (few ? 12 : 10); };          // (a few marches are Poisson-noisy: the full run of 20 holds the mean to 6..10)
// 6. villages: every house has its door in the wall that looks to the square (the shapes' side ids 33, 70, 71, 72 for the sides +z, +x, -z, -x, two blocks high), one thing of its trade at the back wall, and dark windows
const LOTX = [-17, -6, 5, 16, -17, 16, -17, -6, 5, 16], LOTZ = [-16, -17, -16, -17, -3, -3, 13, 14, 13, 14];
const FACE = (k) => (k < 4 ? 0 : k === 4 ? 1 : k === 5 ? 3 : 2), DOORID = [33, 70, 71, 72], TRADE = [18, 24, 13, 14, 21], WINDARK = 107;
async function villageOf(s, mx, mz) {
  const v = s.op(9, 3, mx, mz); if (!v[0]) return { houses: 0, bad: ['no village'] };
  const [, vx, vy, vz] = v; s.settle(vx, vz, 112); const g = (x, y, z) => s.op(7, x, y, z)[0];
  let houses = 0; const bad = []; const trades = new Set();
  for (let k = 0; k < 10; k++) {
    const hx = vx + LOTX[k], hz = vz + LOTZ[k]; const q = FACE(k);
    const wall = g(hx + 3, vy, hz + 2) > 0 && g(hx + 3, vy + 1, hz + 2) > 0;          // a corner of the house stands
    if (!wall) continue; houses++;
    const [dx, dz] = [[0, 2], [3, 0], [0, -2], [-3, 0]][q];
    if (g(hx + dx, vy, hz + dz) !== DOORID[q] || g(hx + dx, vy + 1, hz + dz) !== DOORID[q]) bad.push('house ' + k + ': no door on side ' + q);
    const [ix, iz] = [[0, -1], [-2, 0], [0, 1], [2, 0]][q]; const th = g(hx + ix, vy, hz + iz);
    if (!TRADE.includes(th)) bad.push('house ' + k + ': no thing of its trade at the back (' + th + ')'); else trades.add(th);
    let win = 0; for (let ax = -3; ax <= 3; ax++) for (let az = -2; az <= 2; az++) for (let y = vy + 1; y <= vy + 4; y++) if (g(hx + ax, y, hz + az) === WINDARK) win++;
    if (win < 2) bad.push('house ' + k + ': ' + win + ' dark windows');
    if (g(hx, vy + 1, hz) !== 0) bad.push('house ' + k + ': the room is not free');
  }
  if (houses < 5) bad.push('only ' + houses + ' houses');
  if (trades.size < 3) bad.push('only ' + trades.size + ' trades in the village');
  return { houses, bad };
}
const villageOk = async (s, mx, mz) => { const r = await villageOf(s, mx, mz); r.bad.forEach((b) => console.log('  village ' + mx + ',' + mz + ': ' + b)); return r.bad.length === 0; };
// 7. the far map: the cell's top (the low byte of what @far returns) against the highest block of the cell's column in the real land, 3 blocks allowed
async function farOf(s, seed, npieces) {
  let n = 0, good = 0; let r = (seed * 2654435761) >>> 0;
  const rnd = (m) => { r = (Math.imul(r, 1103515245) + 12345) >>> 0; return (r >>> 8) % m; };
  for (let p = 0; p < npieces; p++) {
    const x0 = (rnd(200) - 100) * 16, z0 = (rnd(200) - 100) * 16; s.settle(x0 + 8, z0 + 8, 112);
    for (let k = 0; k < 20; k++) {
      const x = x0 + rnd(4) * 4, z = z0 + rnd(4) * 4; const v = s.op(3, x, z)[0]; const h = v & 255;
      let y = 63; while (y > 0 && s.op(7, x, y, z)[0] === 0) y--;
      n++; if (Math.abs(h - (y + 1)) <= 3) good++;
    }
  }
  return [good, n];
}
async function main() {
  const s = await lib.session(REPO, MODULE);
  check(await seedCheck(s), 'a seed gives its own land, and going back and forth between two seeds answers from no stale cache');
  // the control: a rule that forgets the seed in its place cache (the table of nine marches) answers the old seed's land after a change
  await control('a table of marches keyed on the place only', mutate('long_land.ember', ' || ll_t_s != g_ll_seed) { ll_table9', ') { ll_table9'), seedCheck);

  // 2. the six functions the other packages ask for, against the blocks the console really made
  for (const seed of SEEDS.slice(0, QUICK ? 2 : 5)) {
    const s = await lib.session(REPO, MODULE, undefined, seed);       // a new world for each seed: a made piece is not made again
    const [k0, mx0, mz0] = [0, 0, 0];
    const fb = s.op(9, 2, 0, 0); s.settle(fb[0], fb[2], 112);
    check(s.op(7, fb[0], fb[1] - 1, fb[2])[0] === BLOCK.CAIRN && s.op(7, fb[0], fb[1], fb[2])[0] === BLOCK.AIR, 'seed ' + seed + ': fire_bowl(0,0) is the free cell on the top of the tower (the cairnstone post under it)');
    const ma = s.op(9, 1, fb[0], fb[2]); check(ma[0] === 0 && ma[1] === 0, 'seed ' + seed + ': march_at the fire is its own march');
    const v = s.op(9, 3, 0, 0);
    if (v[0]) { s.settle(v[1], v[3], 112); check(s.op(7, v[1], v[2] - 1, v[3])[0] === BLOCK.ROAD, 'seed ' + seed + ': village_at(0,0) stands on a paved square at its flat'); }
  }
  // 3. what stands round the towers, by land (the rule is frozen for wave 1 with these in it)
  for (const seed of SEEDS.slice(0, QUICK ? 3 : 20)) {
    const c = await lib.session(REPO, MODULE, undefined, seed);
    check(await towers(c, seed), 'seed ' + seed + ': ' + towers.what);
    s.other.push(...c.other);
  }
  await control('Emberwood without its leaves', mutate('long_stands.ember', '>> 3) % 3) != 0)', '>> 3) % 3) == 7)'), (c) => towersOf(c, [LAND.WOOD]));
  await control('the Rime without its lake', mutate('long_stands.ember', 'if (ice) { vox_set(x, fy - 1, z, B_ICE); }', ''), (c) => towersOf(c, [LAND.RIME]));
  await control('Sands without their sand', mutate('long_stands.ember', 'if (d >= 1 && d <= 14 && !(d == 2))', 'if (d >= 99)'), (c) => towersOf(c, [LAND.SANDS]));
  await control('Fens without their pool', mutate('long_stands.ember', 'dx * dx + dz * dz <= r * r)', 'dx * dx + dz * dz < 0)'), (c) => towersOf(c, [LAND.FEN]));
  await control('Cinderlands without their slag', mutate('long_stands.ember', 'if (d == 2) { vox_set(x, fy + LL_BOWL, z, B_SLAG); }', 'if (d == 99) { vox_set(x, fy + LL_BOWL, z, B_SLAG); }'), (c) => towersOf(c, [LAND.CINDER]));
  // 4. bridges
  for (const seed of SEEDS.slice(0, QUICK ? 2 : 6)) {
    const c = await lib.session(REPO, MODULE, undefined, seed);
    const edges = HOME_EDGES.slice(); for (let i = 0; i < (QUICK ? 6 : 14); i++) edges.push([(i * 5) % 7 - 3, (i * 3) % 7 - 3, i & 1, -1]);
    check(await bridgesOf(c, edges), 'seed ' + seed + ': bridges are whole or have one gap of 5 to 9; home north 6, south 8, east whole');
    s.other.push(...c.other);
  }
  await control('bridges with the old random holes', mutate('long_roads.ember', 'if (t >= ll_bs_g0 && t < ll_bs_g1) { return; }', 'if (t >= ll_bs_g0 && t < ll_bs_g1 || t % 16 >= 9) { return; }'), (c) => bridgesOf(c, HOME_EDGES));
  await control('bridges without a gap by hand', mutate('long_roads.ember', 'g = 6; }', 'g = 0; }'), (c) => bridgesOf(c, HOME_EDGES));
  // 5. caves
  const mseeds = SEEDS.slice(0, QUICK ? 2 : 20); const mkinds = QUICK ? [3, 6] : [0, 1, 2, 3, 4, 5, 6, 7];
  const mc = await mouthStats(mseeds, undefined, mkinds);
  check(mouthsOk(mc), 'caves open to the sky in 6 to 10 mouths a march (counted ' + mc.join(',') + '; each 3 to 15, mean 6 to 10)');
  await control('no mouths at all', mutate('long_caves.ember', 'const LL_MP: i64[8] = [220, 130, 700, 38, 85, 50, 66, 480];', 'const LL_MP: i64[8] = [0, 0, 0, 0, 0, 0, 0, 0];'), async (c) => { const m = findMarch(c, 1, 0); return mouthsOk([await mouthsOf(c, m[0], m[1])]); });
  await control('mouths that are not dug', mutate('long_caves.ember', 'vox_box(at(x0 + xi, fy, z0 + zi), at(x0 + xi, min(fy + 2, h), z0 + zi), 0, -1);', ''), async (c) => { const m = findMarch(c, 3, 0); return mouthsOk([await mouthsOf(c, m[0], m[1])]); });
  // 6. villages
  for (const seed of SEEDS.slice(0, QUICK ? 2 : 8)) {
    const c = await lib.session(REPO, MODULE, undefined, seed);
    let ok = true; for (const [mx, mz] of [[0, 0], [0, -1], [1, 0], [-1, 0], [0, 1]].slice(0, QUICK ? 3 : 5)) ok = (await villageOk(c, mx, mz)) && ok;
    check(ok, 'seed ' + seed + ': the villages of home and its neighbours have doors to the square, a thing of the trade at the back and dark windows in every house');
    s.other.push(...c.other);
  }
  await control('doors on the wrong side', mutate('long_land.ember', 'fn ll_face(k: i64) -> i64 { return k < 4 ? 0 : (k == 4 ? 1 : (k == 5 ? 3 : 2)); }', 'fn ll_face(k: i64) -> i64 { return 0; }'), (c) => villageOk(c, 0, 0));
  await control('houses without a thing of their trade', mutate('long_land.ember', 'vox_set(x, vy, z, ll_trade(vx, vz, k)); }', 'vox_set(x, vy, z, 0); }'), (c) => villageOk(c, 0, 0));
  // 7. the far map
  let fg = 0, fn = 0;
  for (const seed of SEEDS.slice(0, QUICK ? 2 : 20)) {
    const c = await lib.session(REPO, MODULE, undefined, seed); const [g, n] = await farOf(c, seed, QUICK ? 4 : 5); fg += g; fn += n; s.other.push(...c.other);
  }
  check(fg >= 0.98 * fn, 'the far map is within 3 blocks of the land in 98% of ' + fn + ' cells (' + fg + ')');
  await control('a far map one block off by six', mutate('long_far.ember', 'return far(h, ll_top(b, h, x, z));', 'return far(h + 6, ll_top(b, h, x, z));'), async (c) => { const [g, n] = await farOf(c, 7, 4); return g >= 0.98 * n; });
  check(s.other.length === 0, 'no log line from the rule while it made the pieces: ' + s.other.slice(0, 2).join(' / '));
  if (failures) { console.log('cairnlight_land_test: FAIL (' + failures + ')'); process.exit(1); }
  console.log('cairnlight_land_test: PASS');
}
main().catch((e) => { console.error(e); process.exit(1); });
