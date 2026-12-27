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
const BLOCK = { AIR: 0, SAND: 4, WATER: 5, CAIRN: 9, CRATE: 18, ICE: 42, SKYIRON: 43, RLEAF: 98, SLAG: 101, ROAD: 103 };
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
  check(s.other.length === 0, 'no log line from the rule while it made the pieces: ' + s.other.slice(0, 2).join(' / '));
  if (failures) { console.log('cairnlight_land_test: FAIL (' + failures + ')'); process.exit(1); }
  console.log('cairnlight_land_test: PASS');
}
main().catch((e) => { console.error(e); process.exit(1); });
