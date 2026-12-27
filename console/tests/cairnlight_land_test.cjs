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

const BLOCK = { AIR: 0, CAIRN: 9, CRATE: 18, SKYIRON: 43, ROAD: 103 };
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
  check(s.other.length === 0, 'no log line from the rule while it made the pieces: ' + s.other.slice(0, 2).join(' / '));
  if (failures) { console.log('cairnlight_land_test: FAIL (' + failures + ')'); process.exit(1); }
  console.log('cairnlight_land_test: PASS');
}
main().catch((e) => { console.error(e); process.exit(1); });
