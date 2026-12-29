#!/usr/bin/env node
// cairnlight_land_test.cjs <REPO> <module.js> [--quick]
// The rule of the Long Land (console/carts/cairnlight/long_land.ember and the files it imports; plan_LONG_LAND.md section 4) in a real module, through the console's own @land path.
// Every check has a control: a mutated rule (the `mut` hook of cairnlight_land_lib.cjs) that must fail it. ASCII only. Prints "cairnlight_land_test: PASS".
'use strict';
const path = require('path');
const fs = require('fs');
const lib = require('./cairnlight_land_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const QUICK = process.argv.includes('--quick');
const UPDATE_PINS = process.argv.includes('--update-pins');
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
const mouthsOk = (counts) => { const n = counts.length, m = counts.reduce((x, y) => x + y, 0) / (n || 1), few = n < 8; return n > 0 && Math.max(...counts) <= 20 && (few || counts.filter((c) => c >= 3 && c <= 15).length >= 0.7 * n) && m >= (few ? 5 : 6) && m <= (few ? 12 : 10); };          // about 8 a march (plan 4.6: the rule is noise, so a march has 1 to 16): the mean of the run is held to 6..10, seven in ten marches to 3..15, none over 20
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
      const o = s.site(Math.floor(x / 64), Math.floor(z / 64)); if (o.k >= 0 && x >= o.x0 && x <= o.x1 && z >= o.z0 && z <= o.z1) continue;          // (the far map of rule 2 is that of rule 1: it knows no outcrop, no mast and no tower of a small place)
      let y = 63; while (y > 0 && s.op(7, x, y, z)[0] === 0) y--;
      n++; if (Math.abs(h - (y + 1)) <= 3) good++;
    }
  }
  return [good, n];
}
// 8. order: a piece is the same whatever was made before it, and a call of the rule over a made piece writes the same (so nothing in it reads a neighbour: vox_get outside the piece gives -1 to @land and the world's block to the call)
async function orderOf(c, c2, seed) {
  const spots = []; let r = (seed * 40503 + 17) >>> 0; const rnd = (m) => { r = (Math.imul(r, 1103515245) + 12345) >>> 0; return (r >>> 8) % m; };
  for (let i = 0; i < 6; i++) spots.push([(rnd(120) - 60) * 16, (rnd(120) - 60) * 16]);
  const hashes = (s, list) => list.map(([x, z]) => { s.settle(x + 8, z + 8, 112); const h = s.op(6, x, z)[0]; s.op(3, x + 4, z + 4); s.op(5, x + 9, z + 9); return h; });
  const a = hashes(c, spots), b = hashes(c2, spots.slice().reverse()).reverse();
  let ok = a.every((v, i) => v === b[i]);
  const [x, z] = spots[0]; c.settle(x + 8, z + 8, 112); const h1 = c.op(6, x, z)[0]; c.op(2, x, z); c.op(2, x + 16, z); c.op(2, x - 16, z); c.op(2, x, z + 16); c.op(2, x, z - 16); const h2 = c.op(6, x, z)[0];
  if (h1 !== h2) ok = false;
  return ok;
}
async function sidesOf(a, b) {          // the 25 pieces round a place are the same whether one comes there at once or from the side (what a piece knows of its neighbours' water, pools and roads is asked in another order)
  let ok = true; const places = [LAND.KETTLE, LAND.FEN, LAND.CINDER].map((k) => { const m = findMarch(a, k, 0), f = a.op(4, m[0], m[1]); return [f[1] - 100, f[2] + 40]; }); for (const k of [0, 1]) { const m = a.op(13, 0, 0, k, 150, 150); places.push([m[1], m[2]]); }
  for (const [x, z] of places) {
    const px = x >> 4 << 4, pz = z >> 4 << 4; a.settle(x, z, 112); b.settle(x + 90, z + 70, 112); b.settle(x, z, 112);
    for (let i = -2; i <= 2; i++) for (let j = -2; j <= 2; j++) if (a.op(6, px + i * 16, pz + j * 16)[0] !== b.op(6, px + i * 16, pz + j * 16)[0]) { if (ok) console.log('  the piece at ' + [px + i * 16, pz + j * 16] + ' is another one when one comes from the side'); ok = false; }
  }
  return ok;
}
// 9. the pins (rule 1): the hashes of 200 pieces near home, 200 at 100,000 and 200 at 130 million blocks out, from the file cairnlight_land_pins.json (renew: --update-pins)
const PINS_FILE = path.join(__dirname, 'cairnlight_land_pins.json');
const PINS2_FILE = path.join(__dirname, 'cairnlight_land_pins2.json');          // rule 2 (the land of ll-places): its own file, frozen once the rule is
const PIN_SPOTS = { near: [0, 0], far100k: [100000, -100000], far130m: [130000000, 130000000] };
async function pinHashes(s, base) {
  const out = [];
  for (let c = 0; c < 8; c++) {
    const cx = base[0] + (c * 7 % 5 - 2) * 320 + (c % 3) * 96, cz = base[1] + (((c * 3) % 5) - 2) * 320 + (c % 2) * 48; const px = Math.floor(cx / 16) * 16, pz = Math.floor(cz / 16) * 16;
    s.settle(px + 40, pz + 40, 112);
    for (let i = 0; i < 5; i++) for (let j = 0; j < 5; j++) if (out.length < 200) out.push(s.op(6, px + i * 16, pz + j * 16)[0]);
  }
  return out.slice(0, 200);
}
const sameList = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);
// 10. the marches: one Great Cairn beside every ordinary march, 3 of 4 neighbours' smokes in sight, the rivers one net
async function greatOf(s) {
  let ok = true;
  for (let mx = -8; mx <= 8; mx++) for (let mz = -8; mz <= 8; mz++) {
    if (s.op(4, mx, mz)[3]) continue;
    let n = 0; for (const [dx, dz] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) n += s.op(4, mx + dx, mz + dz)[3];
    if (n !== 1) ok = false;
  }
  return ok;
}
async function smokeOf(s, half) {
  let ok = 0, n = 0;
  for (let mx = -half; mx <= half; mx++) for (let mz = -half; mz <= half; mz++) { n++; if (s.op(29, mx, mz)[0] >= 3) ok++; }
  return [ok, n];
}
async function riverOf(s, half) {          // the river borders between the marches of a square; two borders that touch one march are one river; the largest river's marches
  const id = (x, z) => (x + half) * (2 * half + 1) + z + half, N = (2 * half + 1) ** 2, par = Array.from({ length: N }, (_, i) => i);
  const find = (a) => { while (par[a] !== a) { par[a] = par[par[a]]; a = par[a]; } return a; };
  const touch = new Set();
  for (let x = -half; x <= half; x++) for (let z = -half; z <= half; z++) {
    if (x < half && s.op(30, x, z, x + 1, z)[0]) { par[find(id(x, z))] = find(id(x + 1, z)); touch.add(id(x, z)); touch.add(id(x + 1, z)); }
    if (z < half && s.op(30, x, z, x, z + 1)[0]) { par[find(id(x, z))] = find(id(x, z + 1)); touch.add(id(x, z)); touch.add(id(x, z + 1)); }
  }
  const cnt = new Map(); for (const m of touch) cnt.set(find(m), (cnt.get(find(m)) || 0) + 1);
  return Math.max(0, ...cnt.values()) / N;
}
// 11. the colours of the lands (plan 4.3): the mean colour of what @far says for 480 places a land; no two under 11 (CIE 1976)
function palette(repo) {
  const looks = fs.readFileSync(path.join(repo, 'console', 'carts', 'cairnlight', 'looks.ember'), 'utf8');
  const m = looks.match(/palette\(r"""([\s\S]*?)"""\)/); return [...m[1].matchAll(/([0-9a-f]{6})\*?\d*:[A-Z]+/g)].map((x) => [0, 2, 4].map((i) => parseInt(x[1].slice(i, i + 2), 16)));
}
function blockColours(repo) {          // block id -> mean colour of its top texture
  const dir = path.join(repo, 'console', 'carts', 'cairnlight'); const src = fs.readdirSync(dir).filter((n) => /^(looks|long_blocks)\d*\.ember$/.test(n)).map((n) => fs.readFileSync(path.join(dir, n), 'utf8')).join('\n');
  const consts = {}; for (const m of src.matchAll(/const ([A-Z_0-9]+): i64 = (\d+);/g)) consts[m[1]] = +m[2];
  const val = (e) => e.split('+').map((p) => { p = p.trim(); return /^\d+$/.test(p) ? +p : consts[p]; }).reduce((a, b) => a + b, 0);
  const pal = palette(repo); const tex = {};
  const mean = (g) => { let r = 0, gg = 0, b = 0, n = 0; for (const ch of g.replace(/\s/g, '')) { const i = parseInt(ch, 16); if (i >= 0 && i < 16) { r += pal[i][0]; gg += pal[i][1]; b += pal[i][2]; n++; } } return n ? [r / n, gg / n, b / n] : null; };
  for (const m of src.matchAll(/\bvox_tex\(r"""([\s\S]*?)""",\s*([^)]*)\)/g)) { const c = mean(m[1]); if (c) tex[val(m[2])] = c; }
  for (const m of src.matchAll(/\bll_tex\(r"""([\s\S]*?)""",\s*(\d+)\)/g)) { const c = mean(m[1]); if (c) tex[consts.T_LL + +m[2]] = c; }
  for (const m of src.matchAll(/\btx\(r"""([\s\S]*?)""",\s*([^)]*)\)/g)) { const c = mean(m[1]); if (c) tex[2 + val(m[2])] = c; }
  for (const m of src.matchAll(/\btt\(r"""([\s\S]*?)""",\s*([^)]*)\)/g)) { const c = mean(m[1]); if (c) tex[consts.T_TOP0 + val(m[2])] = c; }
  const out = {};
  for (const m of src.matchAll(/\bvox_block\((B_[A-Z_0-9]+),\s*([^,]+),/g)) { const t = tex[val(m[2])]; if (t) out[consts[m[1]]] = t; }
  for (const m of src.matchAll(/\bblk\((B_[A-Z_0-9]+),\s*(true|false)/g)) { const id = consts[m[1]]; const t = tex[m[2] === 'true' ? consts.T_TOP0 + id : 2 + id]; if (t) out[id] = t; }
  return out;
}
function lab([r, g, b]) {
  const f = (c) => { c /= 255; return c <= 0.04045 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4); }; const R = f(r), G = f(g), B = f(b);
  const X = (0.4124 * R + 0.3576 * G + 0.1805 * B) / 0.95047, Y = 0.2126 * R + 0.7152 * G + 0.0722 * B, Z = (0.0193 * R + 0.1192 * G + 0.9505 * B) / 1.08883;
  const g2 = (v) => (v > 0.008856 ? Math.cbrt(v) : 7.787 * v + 16 / 116); return [116 * g2(Y) - 16, 500 * (g2(X) - g2(Y)), 200 * (g2(Y) - g2(Z))];
}
async function colours(s, repo, seed) {          // the mean Lab colour of 480 far cells in each land of a seed
  const cols = blockColours(repo), out = [];
  for (let kind = 0; kind < 8; kind++) {
    const m = findMarch(s, kind, 0); let r = (seed * 31 + kind * 977 + 5) >>> 0; const rnd = (n) => { r = (Math.imul(r, 1103515245) + 12345) >>> 0; return (r >>> 8) % n; };
    let L = 0, A = 0, B = 0, n = 0; const x1 = s.op(4, m[0], m[1]), cx = x1[1], cz = x1[2];
    for (let i = 0; i < 480; i++) { const v = s.op(3, cx + rnd(240) - 120, cz + rnd(240) - 120)[0]; const c = cols[v >> 8]; if (!c) continue; const [l, a, b] = lab(c); L += l; A += a; B += b; n++; }
    out.push([L / n, A / n, B / n]);
  }
  return out;
}
const minDist = (labs) => { let m = 1e9; for (let i = 0; i < labs.length; i++) for (let j = i + 1; j < labs.length; j++) m = Math.min(m, Math.hypot(...labs[i].map((v, k) => v - labs[j][k]))); return m; };
// 12. units and time: pieces, far cells (16 of a piece in a row), the web module's milliseconds a piece
async function idle(s) { s.settle(160, 160, 112); for (let i = 0; i < 400; i++) s.op(0); }
function unitsOf(s, seed, n) {
  let r = (seed * 7907 + 3) >>> 0; const rnd = (m) => { r = (Math.imul(r, 1103515245) + 12345) >>> 0; return (r >>> 8) % m; };
  const us = []; const t0 = []; 
  for (let i = 0; i < n; i++) { const x = (rnd(600) - 300) * 16, z = (rnd(600) - 300) * 16; s.op(0); const b = s.units; const w = process.hrtime.bigint(); s.op(2, x, z); t0.push(Number(process.hrtime.bigint() - w) / 1e6); us.push(s.units - b); }
  return { mean: us.reduce((a, b) => a + b, 0) / n, max: Math.max(...us), ms: t0.sort((a, b) => a - b)[n >> 1] };
}
function farUnits(s, seed) {
  const out = []; let r = (seed * 977 + 11) >>> 0; const rnd = (m) => { r = (Math.imul(r, 1103515245) + 12345) >>> 0; return (r >>> 8) % m; };
  const bx = (rnd(40) - 20) * 16, bz = (rnd(40) - 20) * 16;          // 12 pieces of one march: the table of the marches is made once
  for (let i = 0; i < 12; i++) { const x = bx + (rnd(20) - 10) * 16, z = bz + (rnd(20) - 10) * 16; let a = 0, b = 0; for (let k = 0; k < 4; k++) { s.op(28, x, z); b += s.units; s.op(27, x, z); a += s.units; } out.push((a - b) / 4 / 16); }
  return out.reduce((a, b) => a + b, 0) / out.length;
}
// 13. the places: three huts by home (a crate in each) and the four small places of the lots (hut with a crate, ring of stones, star crater with sky-iron, watch post)
async function placesOf(s) {
  let ok = true; const g = (x, y, z) => s.op(7, x, y, z)[0]; const kinds = new Set();
  for (let i = 0; i < 3; i++) {
    const [x, y, z] = s.op(9, 5, i); s.settle(x, z, 112);
    let boards = 0; for (let dx = -2; dx <= 2; dx++) for (let dz = -2; dz <= 2; dz++) for (let dy = 0; dy <= 2; dy++) if (g(x + dx, y + dy, z + dz) === 12) boards++;
    if (g(x, y, z) !== 18 || boards < 12) { ok = false; console.log('  home hut ' + i + ': crate ' + g(x, y, z) + ', boards ' + boards); }
  }
  for (let lx = -6; lx <= 6 && kinds.size < 4; lx++) for (let lz = -6; lz <= 6 && kinds.size < 4; lz++) {
    const [k, x, y, z] = s.op(11, lx * 64 + 32, lz * 64 + 32); if (k < 0 || kinds.has(k)) continue; s.settle(x, z, 112); kinds.add(k);
    if (k === 0 && !(g(x, y, z) === 18 && g(x - 2, y, z) === 12)) { ok = false; console.log('  hut at ' + [x, y, z] + ' has no crate or boards'); }
    if (k === 1 && !(g(x, y, z) === 18 && g(x + 4, y, z + 4) === 3 && g(x - 4, y, z - 4) === 3)) { ok = false; console.log('  ring at ' + [x, y, z] + ' has no crate or stones'); }
    if (k === 2 && !(g(x, y - 3, z + 1) === 43)) { ok = false; console.log('  crater at ' + [x, y, z] + ' has no sky-iron'); }
    if (k === 3 && !(g(x + 7, y, z) === 12 && g(x - 1, y, z - 1) === 6)) { ok = false; console.log('  watch post at ' + [x, y, z] + ' has no stair'); }
  }
  if (kinds.size < 4) { ok = false; console.log('  only the kinds ' + [...kinds].join(',') + ' of the small places found'); }
  return ok;
}
// 14. the huts of home stand where the first minutes need them: dry, on home's own land (before the river of their way), for every seed
const ALL_SEEDS = Array.from({ length: 20 }, (_, i) => (i * 7919 + 3) % 100003);
async function hutsDry(s) {
  let ok = true;
  for (const seed of ALL_SEEDS) {
    s.seed(seed);
    for (let i = 0; i < 3; i++) {
      const [x, y, z] = s.op(9, 5, i); const m = s.op(9, 1, x, z); let lo = y; for (const [dx, dz] of [[2, 2], [2, -2], [-2, 2], [-2, -2]]) lo = Math.min(lo, s.op(5, x + dx, z + dz)[0]);
      if (lo <= 17 || m[0] !== 0 || m[1] !== 0) { ok = false; console.log('  seed ' + seed + ': home hut ' + i + ' at ' + [x, y, z] + ' stands in water (ground ' + lo + ') or in the land of march ' + m); }
    }
  }
  return ok;
}
// 15. no road runs into a house: the road to the east fire passes the village (which lies east of its fire) on the other side
const VILLAGE_MARCHES = [[0, 0], [1, 0], [-1, 0], [0, 1], [0, -1], [3, 2], [-4, 5], [2, -6], [5, 1], [-2, -3], [6, -4], [-7, 2]];
async function villageRoads(s) {
  let hits = 0, n = 0;
  for (const seed of ALL_SEEDS) { s.seed(seed); for (const [mx, mz] of VILLAGE_MARCHES) { const r = s.op(31, mx, mz)[0]; if (r < 0) continue; n++; if (r > 0) { hits++; console.log('  seed ' + seed + ': the east road of march ' + [mx, mz] + ' runs through a house (' + r + ' places)'); } } }
  return n >= 100 && hits === 0;
}
// 16. the far map says the things of the land, each against the blocks: the tower, the roofs, the trees, the decks and the gap of a bridge, the sand round the Sands' tower, the ice of a Rime lake only where one is
const farAt = (s, x, z) => { const v = s.op(3, x, z)[0]; return [v & 255, v >> 8]; };          // [the first free cell, the block]
const topAt = (s, x, z) => { const col = s.op(10, x, z); let y = 63; while (y > 0 && col[y] === 0) y--; return [y + 1, col[y]]; };
const FB = { LEAF: 7, RLEAF: 98, ROOFS: [104, 105, 102, 41, 107] };
async function farTower(s) {
  let ok = true;
  for (const kind of [LAND.MEADOW, LAND.WOOD]) {
    const m = findMarch(s, kind, 0); const [bx, by, bz] = s.op(9, 2, m[0], m[1]); s.settle(bx, bz, 112); const f = farAt(s, bx, bz), r = s.op(33, bx >> 2 << 2, bz >> 2 << 2);          // (r: the highest block of the cell in the land)
    if (kind === LAND.MEADOW && !(f[1] === BLOCK.CAIRN && r[1] === BLOCK.CAIRN && Math.abs(f[0] - r[0]) <= 1)) { ok = false; console.log('  far: the tower of march ' + m + ' is ' + f + ', the bowl is at ' + by); }
    if (kind === LAND.WOOD && !(f[1] === BLOCK.RLEAF && f[0] >= by)) { ok = false; console.log('  far: the Emberwood tower of march ' + m + ' is ' + f + ', the bowl is at ' + by); }
  }
  return ok;
}
async function farRoofs(s) {
  const v = s.op(9, 3, 0, 0); const [, vx, vy, vz] = v; s.settle(vx, vz, 112); let n = 0, ok = true;
  for (let k = 0; k < 10; k++) {
    const hx = vx + LOTX[k], hz = vz + LOTZ[k]; if (!(s.op(7, hx + 3, vy, hz + 2)[0] > 0 && s.op(7, hx + 3, vy + 1, hz + 2)[0] > 0)) continue;
    n++; const f = farAt(s, hx, hz), t = topAt(s, hx, hz);
    if (Math.abs(f[0] - t[0]) > 1 || f[0] < vy + 5 || !FB.ROOFS.includes(f[1])) { ok = false; console.log('  far: house ' + k + ' is ' + f + ', its roof ends at ' + t[0] + ' (the flat is at ' + vy + ')'); }
  }
  return ok && n >= 5;
}
async function farTrees(s) {          // the trees of home's west (the Emberwood), 60 blocks west of its fire
  const [bx, , bz] = s.op(9, 2, -1, 0); let n = 0, good = 0;
  for (const [ox, oz] of [[-60, 40], [-60, -40]]) {
    s.settle(bx + ox, bz + oz, 112);
    for (let x = ((bx + ox - 24) >> 2 << 2) + 2; x < bx + ox + 24; x += 4) for (let z = ((bz + oz - 24) >> 2 << 2) + 2; z < bz + oz + 24; z += 4) {
      const gr = s.op(5, x, z)[0], t = topAt(s, x, z); if (!((t[1] === FB.RLEAF || t[1] === FB.LEAF) && t[0] >= gr + 5)) continue;
      n++; const f = farAt(s, x, z); if ((f[1] === FB.RLEAF || f[1] === FB.LEAF) && f[0] >= gr + 5) good++;
    }
  }
  if (!(n >= 10 && good >= 0.9 * n)) console.log('  far: ' + good + ' of ' + n + ' trees of the Emberwood are trees on the far map');
  return n >= 10 && good >= 0.9 * n;
}
async function farDecks(s) {          // home's bridges to the east (whole) and the north (a gap of 6): a deck where boards lie, water where they do not
  let deck = 0, deckGood = 0, gap = 0, gapGood = 0;
  for (const [ax, az, k] of [[0, 0, 0], [0, -1, 1]]) {
    const l = s.op(13, ax, az, k, 0, 0)[0]; const mid = s.op(13, ax, az, k, l >> 1, l >> 1); s.settle(mid[1], mid[2], 112);
    const r = s.op(14, ax, az, k, Math.max(0, (l >> 1) - 60), Math.min(l, (l >> 1) + 60));
    for (let i = 0; i + 4 < r.length - 2; i += 5) {
      const x = r[i], z = r[i + 1]; if (r[i + 4] > 16) continue;
      const here = s.op(7, x, DECK_Y, z)[0] === BLOCK.BOARDS, round = [[1, 0], [-1, 0], [0, 1], [0, -1], [1, 1], [-1, -1], [1, -1], [-1, 1]].some(([dx, dz]) => s.op(7, x + dx, DECK_Y, z + dz)[0] === BLOCK.BOARDS);
      const f = farAt(s, x, z);
      if (here) { deck++; if (f[1] === BLOCK.BOARDS) deckGood++; } else if (!round) { gap++; if (f[1] !== BLOCK.BOARDS) gapGood++; }
    }
  }
  const ok = deck >= 8 && deckGood >= 0.8 * deck && gap >= 3 && gapGood >= 0.6 * gap;
  if (!ok) console.log('  far: ' + deckGood + ' of ' + deck + ' places of a deck are a deck on the far map, ' + gapGood + ' of ' + gap + ' places of the gap are open');
  return ok;
}
async function farSand(s) {
  const m = findMarch(s, LAND.SANDS, 0); const [bx, , bz] = s.op(9, 2, m[0], m[1]); s.settle(bx, bz, 112); let ok = true;
  for (const [dx, dz] of [[8, 0], [-9, 3], [0, 12], [14, -14], [-3, 20]]) { const f = farAt(s, bx + dx, bz + dz), t = topAt(s, bx + dx, bz + dz); if (Math.abs(f[0] - t[0]) > 2 || f[1] !== BLOCK.SAND) { ok = false; console.log('  far: the sand round the tower of march ' + m + ' at ' + [dx, dz] + ' is ' + f + ', the land ends at ' + t[0]); } }
  return ok;
}
async function farRime(s) {          // the far map shows a lake's ice round a Rime tower where the land has the lake, and only there
  let lakes = 0, bare = 0, ok = true; const list = [[0, -1]]; for (let i = 0; i < 6; i++) { const m = findMarch(s, LAND.RIME, i); if (m && !(m[0] === 0 && m[1] === -1)) list.push(m); }
  for (const m of list) {
    const [bx, by, bz] = s.op(9, 2, m[0], m[1]); s.settle(bx, bz, 112); const lake = s.op(7, bx + 8, by - LL_BOWL - 1, bz)[0] === BLOCK.ICE; const f = farAt(s, bx + 8, bz);
    if (lake) lakes++; else bare++;
    if ((f[1] === BLOCK.ICE) !== lake) { ok = false; console.log('  far: the Rime tower of march ' + m + (lake ? ' stands on a lake that the far map does not show' : ' has no lake, the far map shows ice')); }
  }
  return ok && lakes >= 1 && bare >= 1;
}
// 17. what lies in the ground and grows on it (nothing is sown later in this world): emberstone, tin and copper in the stone, cellarcaps in the caves, roots on the turf, kale on the Rime's snow, reeds in the Fens
const ORE = { emberstone: 8, tin: 28, copper: 29, cellarcap: 23, ashroot: 22, rimekale: 45, reeds: 19 };
async function groundOf(s) {
  const sum = {}; for (const k of Object.keys(ORE)) sum[k] = 0;
  for (const [mx, mz] of [[0, 0], [0, -1], [0, 1]]) {          // home's meadow, the Rime north of it, the Fens south of it
    const [bx, , bz] = s.op(9, 2, mx, mz); const cx = bx - 60, cz = bz + 50; s.settle(cx, cz, 64);
    for (const [k, id] of Object.entries(ORE)) sum[k] += s.op(8, cx - 40, 0, cz - 40, cx + 39, 63, cz + 39, id)[0];
  }
  const ok = sum.emberstone >= 30 && sum.tin >= 30 && sum.copper >= 30 && sum.cellarcap >= 5 && sum.ashroot >= 10 && sum.rimekale >= 3 && sum.reeds >= 30;
  if (!ok) console.log('  in three squares of 80 x 80: ' + JSON.stringify(sum));
  return ok;
}
// 18. a waystone stands beside the road every 12 blocks: along home's dry road to the west, at seven places of ten
async function waystonesOf(s) {
  const l = s.op(13, -1, 0, 0, 0, 0)[0]; let want = 0, got = 0;
  for (let t = 24; t < l - 24; t += 12) {
    const [, x, z] = s.op(13, -1, 0, 0, t, t); s.settle(x, z, 64); want++;
    if (s.op(8, x - 3, 0, z - 3, x + 3, 63, z + 3, 46)[0] > 0) got++;
  }
  if (!(want >= 10 && got >= 0.7 * want)) console.log('  ' + got + ' waystones at ' + want + ' places of the road');
  return want >= 10 && got >= 0.7 * want;
}
// 19. water lies in the land: no cell of water, and no ice of a lake, has a free cell (or a plant) beside or under it. Counted in squares of 80 x 80: round a fire, 90 blocks beside it, and where its roads to the
// east and the south cross the border (a river with its bridge, or two lands that meet)
async function wetSquare(s, cx, cz) { s.settle(cx, cz, 112); const [n, bad, x, y, z, un] = s.op(32, cx - 40, cz - 40, cx + 39, cz + 39); return { n, bad, at: [x, y, z], un }; }
async function wetPlaces(s, mx, mz) {
  const [, x, z] = s.op(4, mx, mz); const mid = (k) => { const l = s.op(13, mx, mz, k, 0, 0)[0]; const m = s.op(13, mx, mz, k, l >> 1, l >> 1); return [m[1], m[2]]; };
  return [[x, z], [x - 90, z + 30], mid(0), mid(1)];
}
async function waterOf(s, places) {
  let n = 0, bad = 0;
  for (const [x, z] of places) { const r = await wetSquare(s, x, z); n += r.n; bad += r.bad; if (r.bad || r.un) console.log('  round ' + [x, z] + ': ' + r.bad + ' of ' + r.n + ' cells of water are open, the first at ' + r.at + (r.un ? ', ' + r.un + ' columns are not made' : '')); if (r.un) bad++; }
  return { n, bad };
}
const waterIn = async (s, places) => { const r = await waterOf(s, places); return r.n > 0 && r.bad === 0; };
async function farPools(s) {          // the terraces of the Kettles: a pool on the far map where the land has one there, its rim or the ground where not; and the Fens' tower in its pool, land behind the shore
  const m = findMarch(s, LAND.KETTLE, 0), f = s.op(9, 2, m[0], m[1]); let pools = 0, good = 0, n = 0, same = 0;
  for (const [ox, oz] of [[-70, 0], [0, 75]]) {
    const cx = (f[0] + ox) >> 2 << 2, cz = (f[2] + oz) >> 2 << 2; s.settle(cx, cz, 112);
    for (let x = cx - 40; x < cx + 40; x += 4) for (let z = cz - 40; z < cz + 40; z += 4) { const w = farAt(s, x + 2, z + 2)[1] === BLOCK.WATER, r = topAt(s, x + 2, z + 2)[1] === BLOCK.WATER; n++; if (w === r) same++; if (r) { pools++; if (w) good++; } }
  }
  const e = findMarch(s, LAND.FEN, 0), b = s.op(9, 2, e[0], e[1]); let fen = true;
  for (const [dx, dz, wet] of [[8, 0, true], [0, 8, true], [-8, 0, true], [12, 0, false], [0, -12, false]]) if ((farAt(s, b[0] + dx, b[2] + dz)[1] === BLOCK.WATER) !== wet) fen = false;
  const ok = pools >= 20 && good >= 0.85 * pools && same >= 0.95 * n && fen;
  if (!ok) console.log('  far: ' + good + ' of ' + pools + ' places of a Kettle\'s pools are water, ' + same + ' of ' + n + ' places agree; the Fens\' pool ' + (fen ? 'is' : 'is not') + ' where it should be');
  return ok;
}
// 20. the towers. The inside is what the game stands on: walls, post, stair, door, a free bowl with free cells beside it and the sky over it, the crate's cell; whoever comes to the door climbs out on the top
function grab(s, x0, z0, x1, z1) { const c = new Map(); for (let x = x0; x <= x1; x++) for (let z = z0; z <= z1; z++) c.set(x + ',' + z, s.op(10, x, z)); return (x, y, z) => { const v = c.get(x + ',' + z); return v ? (y > 63 ? 0 : v[y]) : -1; }; }
const PLANTS = [0, 19, 22, 23, 45, 16];
const STEPS = [[1, -1], [1, 0], [1, 1], [0, 1], [-1, 1], [-1, 0], [-1, -1], [0, -1]];
function climbs(g, bx, by, bz, free) {          // from before the door to the rim of the top, one block up at a step, two cells high
    const stand = (x, y, z) => free(g(x, y, z)) && free(g(x, y + 1, z)) && g(x, y - 1, z) > 0 && !free(g(x, y - 1, z)) && g(x, y - 1, z) !== BLOCK.WATER;
    const foot = by - LL_BOWL; const todo = [[bx, foot, bz - 2]], seen = new Set([todo[0].join()]);
    while (todo.length) {
      const [x, y, z] = todo.pop(); if (y === by && Math.max(Math.abs(x - bx), Math.abs(z - bz)) === 2) return true;
      for (const [dx, dz] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) for (const dy of [1, 0, -1]) {
        const q = [x + dx, y + dy, z + dz]; if (Math.max(Math.abs(q[0] - bx), Math.abs(q[2] - bz)) > 4 || seen.has(q.join()) || !stand(...q) || (dy === 1 && !free(g(x, y + 2, z))) || (dy === -1 && !free(g(q[0], q[1] + 2, q[2])))) continue;
        seen.add(q.join()); todo.push(q);
      }
    }
    return false;
}
async function towerInside(s, mx, mz) {
  const kind = s.op(4, mx, mz)[0]; const [bx, by, bz] = s.op(9, 2, mx, mz); const h = by - LL_BOWL; s.settle(bx, bz, 112); const g = grab(s, bx - 7, bz - 7, bx + 7, bz + 7); const bad = [];
  const sand = kind === LAND.SANDS, home = mx === 0 && mz === 0; const free = (v) => PLANTS.includes(v) || v === BLOCK.RLEAF;
  for (let y = h; y < by; y++) {
    for (let dx = -2; dx <= 2; dx++) for (let dz = -2; dz <= 2; dz++) {
      const v = g(bx + dx, y, bz + dz), rim = Math.max(Math.abs(dx), Math.abs(dz)) === 2;
      if (dx === 0 && dz === 0 && v !== BLOCK.CAIRN) bad.push('post ' + y);
      if (rim && !(dx === 0 && dz === -2 && y < h + 2) && ![BLOCK.CAIRN, 38, 100].includes(v)) bad.push('wall ' + [dx, y - h, dz] + ' is ' + v);
      if (!rim && (dx || dz)) { const j = STEPS.findIndex(([a, b]) => a === dx && b === dz), step = (y - h) % 8 === j; const want = step && !(home && (y - h === 4 || y - h === 5)); if (kind === LAND.CINDER && y === by - 1 ? v !== BLOCK.SLAG : want !== (v === 38) || (!want && !sand && v !== 0)) bad.push('stairwell ' + [dx, y - h, dz] + ' is ' + v); }
    }
  }
  if (!sand && (g(bx, h, bz - 2) !== 0 || g(bx, h + 1, bz - 2) !== 0)) bad.push('the door');
  if (!sand) for (const dx of [0, 1]) for (const dz of [-3, -4]) for (const y of [h, h + 1]) if (!free(g(bx + dx, y, bz + dz))) bad.push('the way to the door or the crate\'s cell ' + [dx, y - h, dz] + ' is ' + g(bx + dx, y, bz + dz));
  for (let y = by; y < 64; y++) if (g(bx, y, bz) !== 0 && !(kind === LAND.WOOD && y > by && y <= by + 3 && g(bx, y, bz) === BLOCK.RLEAF)) bad.push('over the bowl ' + (y - by));
  for (const [dx, dz] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) if (!free(g(bx + dx, by, bz + dz))) bad.push('beside the bowl');
  if (!sand && !home && kind !== LAND.CINDER && !climbs(g, bx, by, bz, free)) bad.push('one does not climb out on the top');
  bad.slice(0, 4).forEach((b) => console.log('  tower of march ' + [mx, mz] + ' (land ' + kind + '): ' + b)); return bad.length === 0;
}
// what one sees of a tower from afar, along x and along z: for each row of cells of the far map its highest cell over the bowl's height and that cell's block
async function skyline(s, mx, mz) {
  const [bx, by, bz] = s.op(9, 2, mx, mz); const cx = bx >> 2, cz = bz >> 2; const out = [];
  const cell = (i, j) => { const f = farAt(s, (cx + i) * 4 + 2, (cz + j) * 4 + 2); return [f[0] - by, f[1]]; };
  for (const along of [0, 1]) for (let i = -3; i <= 3; i++) { let best = [-99, 0]; for (let j = -3; j <= 3; j++) { const c = along ? cell(i, j) : cell(j, i); if (c[0] > best[0]) best = c; } out.push(best[0] >= -7 ? best : [0, 0]);          // (7 below the bowl: the Sands' slope belongs to their tower)
   }
  return out;
}
const apart = (a, b) => { let d = 0; for (let i = 0; i < a.length; i++) if (a[i][1] !== b[i][1] || Math.abs(a[i][0] - b[i][0]) >= 3) d++; return d; };          // rows that differ in colour or by 3 blocks and more
async function skylines(s) {          // no two lands have the same tower on the far map (4 of the 14 rows differ at least), none is a plain box, and a Great Cairn is wider than the others and has two horns
  const kinds = [0, 1, 2, 3, 4, 5, 6, 7].map((k) => { for (let i = 0; i < 20; i++) { const m = findMarch(s, k, i); if (m && !s.op(4, m[0], m[1])[3]) return m; } return null; }); let ok = true; const L = [];
  for (const m of kinds) L.push(await skyline(s, m[0], m[1]));
  for (let i = 0; i < 8; i++) for (let j = i + 1; j < 8; j++) { const d = apart(L[i], L[j]); if (d < 4) { ok = false; console.log('  the towers of the lands ' + i + ' and ' + j + ' differ in ' + d + ' of 14 rows of the far map'); } }
  const width = (l) => l.slice(0, 7).filter((c) => c[1]).length; let gm = null; for (let i = 0; i < 40 && !gm; i++) { const m = findMarch(s, i % 8, i >> 3); if (m && s.op(4, m[0], m[1])[3] && i % 8 !== LAND.CINDER) gm = m; }
  const g = await skyline(s, gm[0], gm[1]); const a = g.slice(0, 7).map((c) => (c[0] >= -1 ? c : [0, 0])), first = a.findIndex((c) => c[1]), last = 6 - a.slice().reverse().findIndex((c) => c[1]); const mid = Math.min(...a.slice(first, last + 1).map((c) => c[0]));
  if (last - first < 3 || a[first][0] < mid + 4 || a[last][0] < mid + 4) { ok = false; console.log('  the Great Cairn of march ' + gm + ' has no two horns on the far map: ' + JSON.stringify(a)); }
  return ok;
}
async function farAsNear(s, marches) {          // the far map against what the console makes of the real blocks, cell by cell round the towers
  let n = 0, good = 0, marks = 0, shown = 0;
  for (const [mx, mz] of marches) {
    const [bx, by, bz] = s.op(9, 2, mx, mz); s.settle(bx, bz, 112);
    for (let i = -3; i <= 3; i++) for (let j = -3; j <= 3; j++) { const x = ((bx >> 2) + i) * 4, z = ((bz >> 2) + j) * 4; const r = s.op(33, x, z), f = farAt(s, x + 2, z + 2); if (r[0] < by && f[0] < by) continue; const same = Math.abs(r[0] - f[0]) <= 3 && r[1] === f[1]; n++; if (same) good++; if (Math.max(r[0], f[0]) >= by + 4) { marks++; if (same) shown++; } }
  }
  const ok = n >= 20 && good >= 0.8 * n && marks >= 10 && shown >= 0.85 * marks;
  if (!ok) console.log('  ' + good + ' of ' + n + ' cells of the towers and ' + shown + ' of ' + marks + ' cells of their marks are the same (height within 3, block) on the far map and in the land');
  return ok;
}
// 21. to 24. what a walker finds: a flood of steps (one block up, three down, two cells high; doors are open to him) over the real blocks
const OPENS = new Set([0, 16, 17, 19, 20, 22, 23, 45, 33, 70, 71, 72]);
function walk(g, start, lim) {
  const pass = (v) => OPENS.has(v), st = (x, y, z) => pass(g(x, y, z)) && pass(g(x, y + 1, z)) && g(x, y - 1, z) > 0 && !pass(g(x, y - 1, z)) && g(x, y - 1, z) !== BLOCK.WATER; const seen = new Set([start.join()]), q = [start];
  for (let h = 0; h < q.length; h++) {
    const [x, y, z] = q[h];
    for (const [dx, dz] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) for (let dy = 1; dy >= -3; dy--) {
      const n = [x + dx, y + dy, z + dz]; if (Math.max(Math.abs(n[0] - start[0]), Math.abs(n[2] - start[2])) > lim || !st(...n) || (dy === 1 && !pass(g(x, y + 2, z)))) continue;
      let room = true; for (let k = n[1] + 2; k <= y + 1; k++) if (!pass(g(n[0], k, n[2]))) room = false;
      if (!room) continue; if (!seen.has(n.join())) { seen.add(n.join()); q.push(n); } break;
    }
  }
  return seen;
}
const round = (s, x, z, r) => { s.settle(x, z, 112); return grab(s, x - r, z - r, x + r, z + r); };
function* lots(s, half) { for (let lx = -half; lx <= half; lx++) for (let lz = -half; lz <= half; lz++) { const [k, x, y, z] = s.op(11, lx * 64 + 32, lz * 64 + 32); if (k >= 0) yield [k, x, y, z]; } }
async function hutDoors(s, half) {          // whoever stands in a hut walks out of its door and 12 blocks away: home's three and those of the lots
  const huts = [0, 1, 2].map((i) => s.op(9, 5, i)); for (const [k, x, y, z] of lots(s, half)) if (k === 0) huts.push([x, y, z]); let ok = true;
  for (const [x, y, z] of huts) { const seen = walk(round(s, x, z, 13), [x + 1, y, z], 13); let far = 0; for (const c of seen) { const [a, , b] = c.split(',').map(Number); if (Math.max(Math.abs(a - x), Math.abs(b - z)) >= 12) far++; } if (far < 5) { ok = false; console.log('  the hut at ' + [x, y, z] + ' has no way out of its door'); } }
  return ok && huts.length >= (half > 5 ? 4 : 3);
}
async function villageWalk(s, marches) {          // from the square to each door and into the house, and out of the village on three sides at least
  let ok = true, n = 0;
  for (const [mx, mz] of marches) {
    const [has, vx, vy, vz] = s.op(9, 3, mx, mz); if (!has) continue; const g = round(s, vx, vz, 38), seen = walk(g, [vx, vy, vz], 37), at = (x, z) => seen.has([x, vy, z].join()); n++;
    for (let k = 0; k < 10; k++) { const hx = vx + LOTX[k], hz = vz + LOTZ[k]; if (OPENS.has(g(hx + 3, vy, hz + 2))) continue; const [dx, dz] = [[0, 1], [1, 0], [0, -1], [-1, 0]][FACE(k)], d = dx ? 4 : 3; if (!at(hx + dx * d, hz + dz * d) || !at(hx + dx, hz + dz)) { ok = false; console.log('  village ' + [mx, mz] + ': one does not come into house ' + k); } }
    const out = [0, 0, 0, 0]; for (const c of seen) { const [x, , z] = c.split(',').map(Number); if (x - vx === 36) out[0]++; if (vx - x === 36) out[1]++; if (z - vz === 36) out[2]++; if (vz - z === 36) out[3]++; }
    if (out.filter((v) => v > 3).length < 3) { ok = false; console.log('  village ' + [mx, mz] + ': the ways out are ' + out); }
  }
  return ok && n > 0;
}
async function roadWalk(s, edges) {          // whoever walks along a road, 30 blocks at a time and never more than 5 beside it, gets on (one block up at a step at most, nothing dug or built); where a stretch has water in it, a bridge is there or its gap: not asked
  let n = 0, bad = 0;
  for (const [ax, az, k] of edges) {
    const l = s.op(13, ax, az, k, 0, 0)[0];
    for (let t = 6; t + 30 < l - 6; t += 30) {
      const r = s.op(14, ax, az, k, t, t + 30), way = []; let wet = false; for (let i = 0; i + 4 < r.length - 2; i += 5) { way.push([r[i], r[i + 1]]); if (r[i + 4] <= 17) wet = true; } if (wet) continue;
      const cx = (way[0][0] + way[30][0]) >> 1, cz = (way[0][1] + way[30][1]) >> 1, g0 = round(s, cx, cz, 26), g = (x, y, z) => (way.some(([a, b]) => Math.abs(a - x) <= 5 && Math.abs(b - z) <= 5) ? g0(x, y, z) : -1);
      const top = ([x, z]) => { let y = 62; while (y > 0 && g(x, y, z) !== BLOCK.ROAD) y--; if (y) do y++; while (!OPENS.has(g(x, y, z))); return y; };          // (over the sand round a tower of the Sands)
      const y0 = top(way[0]), y1 = top(way[30]); if (y0 < 2 || y1 < 2) continue;
      n++; for (const [p, q] of [[[way[0][0], y0, way[0][1]], [way[30][0], y1, way[30][1]]], [[way[30][0], y1, way[30][1]], [way[0][0], y0, way[0][1]]]]) if (!walk(g, p, 60).has(q.join())) { bad++; if (bad < 4) console.log('  road ' + [ax, az, k] + ': one does not get from ' + p + ' to ' + q); }
    }
  }
  if (n < 15) console.log('  only ' + n + ' stretches of road looked at');
  return n >= 15 && bad === 0;
}
function floats(s, x0, z0, r) {          // how many blocks hang in the air: no way from face to face to the ground (what goes over the edge of the square is taken as held)
  const g = round(s, x0, z0, r), key = (x, y, z) => (x - x0 + r) * 64 * 64 + (z - z0 + r) * 64 + y, seen = new Uint8Array(64 * 64 * 64), q = [];
  for (let x = x0 - r; x <= x0 + r; x++) for (let z = z0 - r; z <= z0 + r; z++) for (let y = 0; y < 64; y++) if (g(x, y, z) > 0 && (y === 0 || Math.abs(x - x0) === r || Math.abs(z - z0) === r)) { seen[key(x, y, z)] = 1; q.push([x, y, z]); }
  for (let h = 0; h < q.length; h++) for (const [a, b, c] of [[1, 0, 0], [-1, 0, 0], [0, 1, 0], [0, -1, 0], [0, 0, 1], [0, 0, -1]]) { const x = q[h][0] + a, y = q[h][1] + b, z = q[h][2] + c; if (y < 0 || y > 63 || Math.abs(x - x0) > r || Math.abs(z - z0) > r || !(g(x, y, z) > 0) || seen[key(x, y, z)]) continue; seen[key(x, y, z)] = 1; q.push([x, y, z]); }
  let n = 0; for (let x = x0 - r; x <= x0 + r; x++) for (let z = z0 - r; z <= z0 + r; z++) for (let y = 1; y < 64; y++) if (g(x, y, z) > 0 && !seen[key(x, y, z)]) n++;
  return n;
}
async function nothingFloats(s, half) {          // towers with their marks, home's huts, the small places and the trees round them. (Single leaves of the Emberwood's crowns and a stone of a crater over a cave are let pass.)
  let ok = true; const say = (what, n, most) => { if (n > (most || 8)) { ok = false; console.log('  ' + n + ' blocks hang in the air round ' + what); } };
  for (const m of kindMarches(s)) { const f = s.op(9, 2, m[0], m[1]); say('the tower of march ' + m, floats(s, f[0], f[2], 12), s.op(4, m[0], m[1])[0] === LAND.WOOD ? 24 : 8); }
  for (let i = 0; i < 3; i++) { const h = s.op(9, 5, i); say('home hut ' + i, floats(s, h[0], h[2], 14)); }
  for (const [k, x, , z] of lots(s, half)) say(['the hut', 'the ring', 'the crater', 'the watch post'][k] + ' at ' + [x, z], floats(s, x, z, 14));
  return ok;
}
const kindMarches = (s, skip) => [0, 1, 2, 3, 4, 5, 6, 7].map((k) => findMarch(s, k, skip || 0)).filter((m) => m);
async function main() {
  if (process.env.LL_COLOURS) {          // a table of the distances between the lands (for tuning)
    const names = ['Meadows', 'Emberwood', 'Fens', 'Teeth', 'Rime', 'Sands', 'Kettles', 'Cinder'];
    for (const seed of SEEDS.slice(0, 2)) { const c = await lib.session(REPO, MODULE, undefined, seed); const l = await colours(c, REPO, seed); const out = []; for (let i = 0; i < 8; i++) for (let j = i + 1; j < 8; j++) out.push([Math.hypot(...l[i].map((v, k) => v - l[j][k])), names[i] + '-' + names[j]]); out.sort((a, b) => a[0] - b[0]); console.log(seed, out.slice(0, 6).map((o) => o[1] + ' ' + o[0].toFixed(1)).join(', ')); }
    return;
  }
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
  await control('Emberwood without its leaves', mutate('long_stands.ember', '>> 3) % 10) >= 4)', '>> 3) % 10) >= 14)'), (c) => towersOf(c, [LAND.WOOD]));
  await control('the Rime without its lake', mutate('long_stands.ember', 'if (ice) { vox_set(x, fy - 1, z, B_ICE); }', ''), (c) => towersOf(c, [LAND.RIME]));
  await control('Sands without their sand', mutate('long_stands.ember', 'if (d >= 1 && d != 2 && top >= h)', 'if (d >= 99)'), (c) => towersOf(c, [LAND.SANDS]));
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
  check(mouthsOk(mc), 'caves open to the sky in 6 to 10 mouths a march (counted ' + mc.join(',') + '; mean 6 to 10, 70% of marches 3 to 15, none over 20)');
  await control('no mouths at all', mutate('long_caves.ember', 'const LL_MP: i64[8] = [220, 77, 600, 31, 59, 36, 46, 275];', 'const LL_MP: i64[8] = [0, 0, 0, 0, 0, 0, 0, 0];'), async (c) => { const m = findMarch(c, 1, 0); return mouthsOk([await mouthsOf(c, m[0], m[1])]); });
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
  for (const seed of SEEDS.slice(0, QUICK ? 1 : 4)) {
    const c = await lib.session(REPO, MODULE, undefined, seed);
    const parts = [await farTower(c), await farRoofs(c), await farTrees(c), await farDecks(c), await farSand(c), await farRime(c)];
    check(parts.every((p) => p), 'seed ' + seed + ': the far map shows the tower, the roofs, the trees, the decks and the gap of a bridge, the sand of the Sands and the ice of a Rime lake where the land has them');
    s.other.push(...c.other);
  }
  await control('a far map without towers', mutate('long_far.ember', 'if (cd <= 14) { let t: i64 = ll_far_tower(', 'if (cd <= 0 - 1) { let t: i64 = ll_far_tower('), farTower);
  await control('a far map without houses', mutate('long_far.ember', 'if (ll_o_v != 0) { return ll_far_village(x, z, h, b, ll_o_i); }', ''), farRoofs);
  await control('a far map without trees', (tx, n) => (n === 'long_far.ember' ? tx.replace('if (!near && ll_tree(', 'if (h < 0 && ll_tree(').replace('if (b == LL_WOOD && !near && (', 'if (h < 0 && (') : undefined), farTrees);
  await control('a far map without decks', mutate('long_far.ember', 'if (ll_far_deck(x, z)) { return far(LL_SEA + 3, B_BOARDS); }', ''), farDecks);
  await control('a far map whose bridges have no gap', mutate('long_far.ember', 'return t < ll_bs_g0 || t >= ll_bs_g1 ? 1 : 0;', 'return 1;'), farDecks);
  await control('a far map without the sand round the Sands\' tower', mutate('long_far.ember', 'if (b == LL_SANDS && cd <= 34) { return ll_far_sand(x, z, h, ll_o_i); }', ''), farSand);
  await control('a far map with ice round every Rime tower', mutate('long_far.ember', 'if (ll_lake_here(ll_t_ax[ll_o_i], ll_t_az[ll_o_i])) { return far(fy, B_ICE); }', '{ return far(fy, B_ICE); }'), farRime);
  // 8. order independence
  for (const seed of SEEDS.slice(0, QUICK ? 2 : 20)) {
    const a = await lib.session(REPO, MODULE, undefined, seed), b = await lib.session(REPO, MODULE, undefined, seed);
    check(await orderOf(a, b, seed), 'seed ' + seed + ': a piece is the same in either order, with the far map and the api asked between, and made again over its neighbours');
    s.other.push(...a.other, ...b.other);
  }
  for (const seed of SEEDS.slice(0, QUICK ? 2 : 10)) { const a = await lib.session(REPO, MODULE, undefined, seed), b = await lib.session(REPO, MODULE, undefined, seed); check(await sidesOf(a, b), 'seed ' + seed + ': the pieces round pools, ponds, rivers and roads are the same from whatever side one comes'); s.other.push(...a.other, ...b.other); }
  const sided = (tx, n) => (n === 'long_water.ember' ? tx.replace('if (k != ll_ok_k || q != ll_ok_q || ll_ok_s != g_ll_seed)', 'if (ll_ok_v == 0 || (k & 3) == 0)') : undefined);
  await control('a memory of the last square of a terrace that is not emptied', sided, async (c) => { const c2 = await lib.session(REPO, MODULE, sided); return sidesOf(c, c2); });
  // (vox_get beyond the piece gives -1 to @land in every order, so a tree that asks it cannot differ; what can is a piece that remembers the pieces made before it)
  const hidden = (tx, n) => (n === 'long_caves.ember' ? tx.replace('fn ll_scatter(x0: i64, z0: i64) {', 'global ll_seen: i64 = 0;\nfn ll_scatter(x0: i64, z0: i64) { ll_seen += 1;').replace('&& vox_get(x, (v & 255) - 1, z) == (v >> 12 & 255)', '&& vox_get(x, (v & 255) - 1, z) == (v >> 12 & 255) && (ll_seen & 3) != 1') : undefined);
  await control('a piece that depends on how many were made before it', hidden, async (c) => { const c2 = await lib.session(REPO, MODULE, hidden); return orderOf(c, c2, 5); });
  // 9. pins (rule 1)
  let pins = fs.existsSync(PINS_FILE) ? JSON.parse(fs.readFileSync(PINS_FILE, 'utf8')) : null; const got = {};
  for (const [name, base] of Object.entries(PIN_SPOTS)) { const c = await lib.session(REPO, MODULE, undefined, 0); c.cap(1); got[name] = await pinHashes(c, base); s.other.push(...c.other); }
  if (UPDATE_PINS) { fs.writeFileSync(PINS_FILE, JSON.stringify(got) + '\n'); pins = got; console.log('pins renewed in ' + PINS_FILE); }
  for (const name of Object.keys(PIN_SPOTS)) check(pins && sameList(got[name], pins[name]), 'rule 1: the hashes of 200 pieces ' + name + ' are the pinned ones');
  let pins2 = fs.existsSync(PINS2_FILE) ? JSON.parse(fs.readFileSync(PINS2_FILE, 'utf8')) : null; const got2 = {};
  for (const [name, base] of Object.entries(PIN_SPOTS)) { const c = await lib.session(REPO, MODULE, undefined, 0); got2[name] = await pinHashes(c, base); s.other.push(...c.other); }
  if (UPDATE_PINS && !process.argv.includes('--update-pins2')) console.log('(rule 2 pins are renewed with --update-pins2 only)');
  if (process.argv.includes('--update-pins2')) { fs.writeFileSync(PINS2_FILE, JSON.stringify(got2) + '\n'); pins2 = got2; console.log('rule 2 pins renewed in ' + PINS2_FILE); }
  for (const name of Object.keys(PIN_SPOTS)) check(pins2 && sameList(got2[name], pins2[name]), 'rule 2: the hashes of 200 pieces ' + name + ' are the pinned ones');
  check(pins2 && pins.near.some((h, i) => h !== pins2.near[i]), 'rule 2 differs from rule 1 near home (it adds caves and places)');
  if (pins2) { const bent2 = JSON.parse(JSON.stringify(pins2)); bent2.near[7] += 1; check(!sameList(got2.near, bent2.near), 'control: one number changed in the rule 2 pins is caught'); }
  check(pins && pins.near.every((h, i) => h !== pins.near[(i + 1) % 200]) , 'the pinned pieces differ from each other');
  check(!sameList(got.near, got.far100k) && !sameList(got.near, got.far130m), 'the three places are not the same land');
  if (pins) { const bent = JSON.parse(JSON.stringify(pins)); bent.near[7] += 1; check(!sameList(got.near, bent.near), 'control: one number changed in the pins is caught'); }
  // 10. the marches
  check(await greatOf(s), 'every ordinary march has exactly one Great Cairn among its four neighbours');
  await control('Great Cairns every fourth march', mutate('long_land.ember', 'return ll_mod(mx + 2 * mz, 5) == 1;', 'return ll_mod(mx + 2 * mz, 4) == 1;'), greatOf);
  let so = 0, sn = 0;
  for (const seed of SEEDS.slice(0, QUICK ? 1 : 20)) { const c = await lib.session(REPO, MODULE, undefined, seed); const [o, n] = await smokeOf(c, QUICK ? 3 : 5); so += o; sn += n; s.other.push(...c.other); }
  check(so >= 0.95 * sn, 'from the bowl 3 of 4 neighbours are in sight with 60 blocks of smoke in 95% of marches (' + so + ' of ' + sn + ')');
  await control('smokes that stand under the ground of their fires', mutate('driver.ember', 'LL_BOWL + 60', 'LL_BOWL - 20'), async (c) => { const [o, n] = await smokeOf(c, 3); return o >= 0.95 * n; });
  let rv = 1;
  for (const seed of SEEDS.slice(0, QUICK ? 2 : 20)) { const c = await lib.session(REPO, MODULE, undefined, seed); rv = Math.min(rv, await riverOf(c, QUICK ? 6 : 10)); }
  check(rv >= 0.9, 'the largest connected river touches 90% of the marches (least over the seeds: ' + (rv * 100).toFixed(0) + '%)');
  await control('no rivers', mutate('long_land.ember', '% 5) != 0;\n}', '% 5) != 0 && false;\n}'), async (c) => (await riverOf(c, 6)) >= 0.9);
  // 11. colours
  let cmin = 1e9;
  for (const seed of SEEDS.slice(0, QUICK ? 1 : 3)) { const c = await lib.session(REPO, MODULE, undefined, seed); cmin = Math.min(cmin, minDist(await colours(c, REPO, seed))); s.other.push(...c.other); }
  check(cmin >= 11, 'no two lands are under a colour distance of 11 on the far map (closest ' + cmin.toFixed(1) + ')');
  const fenTeeth = (tx, n) => (n === 'long_far.ember' ? tx.replace('return far(h, B_REEDS);', 'return far(h, B_SLATE);').replace('return far(h, ll_top(b, h, x, z));', 'return far(h, b == LL_FEN ? B_SLATE : ll_top(b, h, x, z));').replace('if (h <= LL_SEA) {', 'if (h <= LL_SEA && b != LL_FEN) {') : undefined);
  await control('the Fens as the Teeth', fenTeeth, async (c) => minDist(await colours(c, REPO, 3)) >= 11);
  // 12. units
  let um = 0, ux = 0, fm = 0, ms = 1e9, un = 0;
  for (const seed of SEEDS.slice(0, QUICK ? 1 : 20)) {
    const c = await lib.session(REPO, MODULE, undefined, seed); await idle(c);
    const u = unitsOf(c, seed, QUICK ? 40 : 60); um += u.mean; ux = Math.max(ux, u.max); fm = Math.max(fm, farUnits(c, seed)); ms = Math.min(ms, u.ms); un++;          // (op 2 calls the rule outside the window: the console drops and logs what it writes there, so this session's log is not read)
  }
  check(um / un <= 480000, 'a piece costs ' + Math.round(um / un) + ' units on the mean (rule 2: at most 480,000)');
  check(ux <= 720000, 'the dearest piece costs ' + ux + ' units (rule 2: at most 720,000)');
  check(fm <= 3500, 'a far cell costs at most ' + Math.round(fm) + ' units, 16 of a piece in a row (at most 3,500)');
  console.log('info web module: a piece takes ' + ms.toFixed(2) + ' ms (median of one seed, the least over the seeds; the limit on the desk computer is 4 ms)');
  const most = process.env.CI ? 40 : 8;   // (the machines of CI are two to three times slower and shared: 9.3 ms there; the units above are what is judged, this only catches a rule gone wild)
  check(ms <= most, 'a piece in the web module takes ' + ms.toFixed(2) + ' ms (here at most ' + most + '; the limit is 4 on an idle desk computer)');
  await control('a rule of twice the work', mutate('long_fill.ember', '    if (rule >= 2) { ll_rule2(x0, z0); }\n}', '    if (rule >= 2) { ll_rule2(x0, z0); }\n    for (let mut i: i64 = 0; i < 2; i += 1) { vox_box(at(x0, 1, z0), at(x0 + 15, 2, z0 + 15), B_SLATE, -1); ll_prepare(x0, z0); ll_fill(x0, z0); ll_caves(x0, z0); ll_scatter(x0, z0); }\n}'), async (c) => { await idle(c); return unitsOf(c, 3, 20).mean <= 480000; });
  // 13. places
  for (const seed of SEEDS.slice(0, QUICK ? 2 : 6)) { const c = await lib.session(REPO, MODULE, undefined, seed); check(await placesOf(c), 'seed ' + seed + ': three huts with a crate by home, and the hut, the ring, the crater and the watch post of the lots stand as they should'); s.other.push(...c.other); }
  await control('huts without their crate', mutate('long_places.ember', '    ll_s(cx, hy, cz, B_CRATE);\n    for (let', '    for (let'), placesOf);
  // 14. and 15.
  check(await hutsDry(await lib.session(REPO, MODULE)), 'the three huts of home stand dry and on home\'s own land for 20 seeds');
  await control('huts at 110 blocks whatever lies there', mutate('long_places.ember', 'if (ll_hh_ok(ll_hh_x[i], ll_hh_z[i])) { return; }', 'if (c >= 0) { return; }'), hutsDry);
  check(await villageRoads(await lib.session(REPO, MODULE)), 'no road to the east fire runs through a house of its village (20 seeds, 12 marches)');
  await control('villages on either side of their road by a hash', mutate('long_land.ember', '(march_z(ax + 1, az) < z ? 44 : 0 - 44)', '(((hv >> 7) & 1) == 0 ? 44 : 0 - 44)'), villageRoads);
  // 17. and 18.
  for (const seed of SEEDS.slice(0, QUICK ? 1 : 4)) {
    const c = await lib.session(REPO, MODULE, undefined, seed);
    check(await groundOf(c), 'seed ' + seed + ': emberstone, tin and copper lie in the stone, cellarcaps in the caves, roots, kale and reeds grow');
    check(await waystonesOf(c), 'seed ' + seed + ': a waystone stands beside the road every 12 blocks');
    s.other.push(...c.other);
  }
  await control('ores whose kind hangs on bits the hash does not have (no copper)', mutate('long_caves.ember', 'll_ore_kind(x0, z0, k, y)); }', '(q >> 12) % 8 < 3 ? (y <= 8 ? 0 : 3) : (q >> 12) % 8 < 6 ? 3 : 6); }'), groundOf);
  await control('roads without waystones', mutate('long_roads.ember', 'll_rd[x * 16 + z] = code | 8;', 'll_rd[x * 16 + z] = 0;'), waystonesOf);
  // 19. water
  let wn = 0, wb = 0;
  for (const [i, seed] of SEEDS.slice(0, QUICK ? 3 : 20).entries()) {
    const c = await lib.session(REPO, MODULE, undefined, seed); const kinds = QUICK ? [[2, 6], [4, 7], [5, 3]][i] : [i % 8, (i * 3 + 6) % 8];
    for (const k of kinds) { const m = findMarch(c, k, i % 3) || findMarch(c, k, 0); const r = await waterOf(c, await wetPlaces(c, m[0], m[1])); wn += r.n; wb += r.bad; }
    s.other.push(...c.other);
  }
  check(wn > (QUICK ? 5000 : 40000) && wb === 0, 'water lies in the land: of ' + wn + ' cells of water and ice round fires, beside them and at the borders ' + wb + ' have a free cell beside or under them');
  const near = (k, dx, dz) => async (c) => { const m = findMarch(c, k, 0), f = c.op(4, m[0], m[1]); return waterIn(c, [[f[1] + dx, f[2] + dz]]); };
  await control('the old pool of the Fens, on a knoll that falls away behind its shore', mutate('long_land.ember', 'b == LL_FEN ? 4 :', 'b == LL_FEN ? 0 :'), near(LAND.FEN, 0, 0));
  await control('the old lake of the Rime', mutate('long_stands.ember', 'else if (ll_t_e[i] == 6) {', 'else if (b == LL_RIME) {'), async (c) => { const m = [0, 1, 2, 3, 4, 5].map((i) => findMarch(c, LAND.RIME, i)); return waterIn(c, m.map(([a, b]) => { const f = c.op(4, a, b); return [f[1], f[2]]; })); });
  await control('a Kettle\'s terraces without rims', mutate('long_water.ember', 'xi, zi, h) ? B_WATER : B_CRUST', 'xi, zi, h) || h > 0 ? B_WATER : B_CRUST'), near(LAND.KETTLE, -90, 30));
  await control('drifts and huts cut into a Kettle\'s pools', mutate('long_water.ember', 'if (x0 <= x1 && z0 <= z1) { vox_box(at(x0, ay, z0), at(x1, by, z1), id, B_WATER); }', 'if (x0 > x1) { vox_box(at(x0, ay, z0), at(x1, by, z1), id, B_WATER); }'), async (c) => waterIn(c, [[-150, 760]]));
  await control('water in the caves at the height of each floor', (tx, n) => (n === 'long_caves.ember' ? tx.replace('max(5 + ll_hills(52, 6, x, z, 26), 8)', '5 + ll_hills(52, 6, x, z, 26)') : undefined), near(LAND.MEADOW, -140, -20));
  await control('caves that open the rivers', mutate('long_caves.ember', '(ll_c_y > LL_SEA || ', '(ll_c_y >= 0 || '), near(LAND.CINDER, -79, -155));
  for (const seed of SEEDS.slice(0, QUICK ? 1 : 4)) { const c = await lib.session(REPO, MODULE, undefined, seed); check(await farPools(c), 'seed ' + seed + ': the far map shows the pools of the Kettles\' terraces and the pool round the Fens\' tower where the land has them'); s.other.push(...c.other); }
  await control('a far map whose terraces are water to the edge', mutate('long_far.ember', 'll_far_pool((x >> 2) << 2, (z >> 2) << 2, h) ? B_WATER : B_CRUST', 'h > 0 ? B_WATER : B_CRUST'), farPools);
  // 20. the towers
  for (const seed of SEEDS.slice(0, QUICK ? 2 : 20)) {
    const c = await lib.session(REPO, MODULE, undefined, seed); let ok = true; const list = kindMarches(c).concat([[0, 0], [1, 0]]);
    for (const [mx, mz] of list) ok = (await towerInside(c, mx, mz)) && ok;
    check(ok, 'seed ' + seed + ': the towers of all lands have their inside, a free bowl under the sky, the crate\'s cell and the way to the door free, and one climbs out on the top');
    if (seed < 8000 * (QUICK ? 1 : 8)) { check(await skylines(c), 'seed ' + seed + ': on the far map no two lands have the same tower, and a Great Cairn is wider and has two horns'); check(await farAsNear(c, list), 'seed ' + seed + ': the far map shows the towers with their marks as the land has them'); }
    s.other.push(...c.other);
  }
  await control('towers without the marks of their lands on the far map', mutate('long_towers.ember', '(!great || b == LL_WOOD || b == LL_CINDER)) {', 'u > 99) {'), skylines);
  await control('Great Cairns like the other towers', mutate('long_towers.ember', '    if (great) { m =', '    if (u > 99) { m ='), skylines);
  await control('towers without their marks in the land', mutate('long_stands.ember', '    ll_tower_mark(i);\n', ''), (c) => farAsNear(c, kindMarches(c)));
  await control('a stair without its eighth step', mutate('long_towers.ember', 'if (!home || (j != 4 && j != 5)) {', 'if ((!home || (j != 4 && j != 5)) && j != 7) {'), (c) => towerInside(c, 0, 1));
  await control('a second wall that closes the door', mutate('long_towers.ember', '    ll_t(0 - 1, 0, 0 - 4, 1, 2, 0 - 3, 0);\n', ''), (c) => towerInside(c, 1, 0));
  // 21. to 24. huts, villages, roads, nothing in the air
  for (const seed of SEEDS.slice(0, QUICK ? 2 : 20)) {
    const c = await lib.session(REPO, MODULE, undefined, seed);
    check(await hutDoors(c, seed < 8000 * 4 ? 6 : 3), 'seed ' + seed + ': one walks out of the door of every hut');
    if (seed < 8000 * (QUICK ? 1 : 4)) {
      check(await villageWalk(c, [[0, 0], [1, 0], [-1, 0], [0, 1], [0, -1], [1, 2], [0, 4]]), 'seed ' + seed + ': from the square of a village one walks into every house, and out into the land');
      check(await roadWalk(c, QUICK ? [[0, 0, 0], [1, 0, 1], [1, 2, 1]] : [[0, 0, 0], [0, 0, 1], [-1, 0, 0], [0, -1, 1], [1, 0, 0], [1, 0, 1], [1, 2, 1], [0, 2, 0], [-2, 3, 0], [2, -4, 1]]), 'seed ' + seed + ': one walks along the roads without digging or building, through the Teeth and up the Kettles, too');
    }
    if (seed < 8000 * (QUICK ? 1 : 4)) check(await nothingFloats(c, QUICK ? 3 : 4), 'seed ' + seed + ': nothing hangs in the air at the towers, the huts and the small places');
    s.other.push(...c.other);
  }
  await control('huts without a way cut to their doors', mutate('long_places.ember', 'for (let mut j: i64 = 0; j < 5; j += 1) {          // the way to the door', 'for (let mut j: i64 = 9; j < 5; j += 1) {          // the way to the door'), (c) => hutDoors(c, 1));
  await control('houses without doors', mutate('long_land.ember', 'let id: i64 = q == 0 ? B_DOOR : B_DOOR_1 + q - 1;', 'let id: i64 = q < 9 ? B_BOARDS : B_DOOR_1 + q - 1;'), (c) => villageWalk(c, [[0, 0]]));
  await control('roads that lie on the ground as it is', mutate('long_fill.ember', '    if (ll_e_n > 0) { ll_road_cols(); }\n', ''), (c) => roadWalk(c, [[1, 0, 1], [1, 2, 1]]));
  await control('trees cut by the places that stand among them', mutate('long_caves.ember', ' && !ll_cleared(x, z)', ''), (c) => nothingFloats(c, 5));
  check(s.other.length === 0, 'no log line from the rule while it made the pieces: ' + s.other.slice(0, 2).join(' / '));
  if (failures) { console.log('cairnlight_land_test: FAIL (' + failures + ')'); process.exit(1); }
  console.log('cairnlight_land_test: PASS');
}
main().catch((e) => { console.error(e); process.exit(1); });
