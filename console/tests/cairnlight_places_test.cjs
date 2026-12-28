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
// can one walk from a standing cell to another: steps of one up and three down, two cells of headroom; water is swum
function walkable(g, start, goal, passable) {
  const free = (x, y, z) => { const b = g.get(x, y, z); return b >= 0 && (FREE.has(b) || (passable && passable.has(b))); };
  const solid = (x, y, z) => { const b = g.get(x, y, z); return b >= 0 && !FREE.has(b) && !(passable && passable.has(b)); };
  const stand = (x, y, z) => free(x, y, z) && free(x, y + 1, z) && (solid(x, y - 1, z) || g.get(x, y - 1, z) === B.WATER || g.get(x, y, z) === B.WATER);
  const key = (x, y, z) => x + ',' + y + ',' + z; const seen = new Set([key(...start)]); const q = [start];
  while (q.length) {
    const [x, y, z] = q.shift(); if (Math.abs(x - goal[0]) + Math.abs(z - goal[2]) <= 1 && Math.abs(y - goal[1]) <= 1) return true;
    for (const [dx, dz] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) for (const dy of [1, 0, -1, -2, -3]) {
      const nx = x + dx, ny = y + dy, nz = z + dz;
      if (seen.has(key(nx, ny, nz)) || !stand(nx, ny, nz) || (dy === 1 && !free(x, y + 2, z))) continue;
      if (dy < 0 && !(free(nx, y, nz) && free(nx, y + 1, nz))) continue;
      seen.add(key(nx, ny, nz)); q.push([nx, ny, nz]);
    }
  }
  return false;
}
// the frame of a cave site: the cell u along the way and v across it
const cell = (o, u, v) => [o.x + o.dx * u + o.dz * v, o.z + o.dz * u + o.dx * v];
function caveBox(s, o, ym) {
  const a = cell(o, -7, -7), b = cell(o, 26, 7); const F = o.k === 3 ? o.y - 7 : o.y - o.a;
  return grid(s, Math.min(a[0], b[0]), F - 4, Math.min(a[1], b[1]), Math.max(a[0], b[0]), o.y + 9, Math.max(a[1], b[1]));
}
const surfaceOf = (g, x, z) => { for (let y = g.y1; y >= g.y0; y--) { const b = g.get(x, y, z); if (b > 0 && !FREE.has(b)) return y; } return g.y0; };


// ---- the whole game, for the light door and the pages: the game's own files with a driver (as the kegs test does) ----
const DRIVER = `
@on_tick
fn tick() {
    let op: i64 = load(50); if (op != 0) { save(50, 0); }
    if (op == 1) { g_world = 3; ll_load_blocks(); ll_load(); ll_new(); g_ll_seed = load(51); tracen(vox_endless(load(51))); }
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
    if (op == 15) { g_ll_cap = load(51); }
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
  for (let i = 0; i < 40 && g.cmd(3, 1)[0] < 9; i++);          // the nine lots round the player are copied one a tick
  const d = c(16, 0), here = c(15, 0), side = c(15, 1);
  const open = () => g.cmd(4, d[0], F, d[1])[0] === 0 && g.cmd(4, d[0], F + 1, d[1])[0] === 0, shut = () => g.cmd(4, d[0], F, d[1])[0] === B.LDOOR && g.cmd(4, d[0], F + 1, d[1])[0] === B.LDOOR;
  const tick = (n) => { for (let i = 0; i < n; i += 8) g.cmd(3, 8); };
  const stand = (u) => { const q = c(u, 0); g.cmd(2, q[0], F, q[1]); };
  g.cmd(7, 26000);          // night
  stand(8); tick(32); const out = { dark: shut() };
  const put = (u, v, y, b) => { const q = c(u, v); g.cmd(5, q[0], y, q[1], b); };
  const results = { label, dark: out.dark };
  if (process.env.DBG) console.log('door cell', d, 'F', F, 'blocks', g.cmd(4, d[0], F, d[1]), g.cmd(4, d[0], F + 1, d[1]), g.cmd(4, d[0], F, c(16, 1)[1]), 'kp', g.cmd(3, 1), 'light', g.cmd(6, here[0], F + 1, here[1]));
  put(14, 1, F + 1, 30 /* B_LAMP */); tick(32); results.lamp = open();
  put(14, 1, F + 1, 0); tick(32); results.lampOff = shut();
  put(14, 1, F, 101 /* B_SLAG */); tick(32); results.slag = open(); put(14, 1, F, 3); tick(32);
  put(14, 1, F, 111 /* B_BLAZE */); tick(32); results.blaze = open(); put(14, 1, F, 3); tick(32);
  results.afterAll = shut();
  g.cmd(8, here[0], F + 1, here[1], 12, 11); tick(8); results.boat = open(); tick(32); results.boatOff = shut();
  g.cmd(7, 0);          // day: a shaft to the sun down the corridor
  for (let y = F + 3; y < 63; y++) put(15, 0, y, 0);
  tick(32); results.sun = open();
  g.cmd(7, 26000); tick(32); results.sunDark = shut();
  return results;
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
  const sOf = (k, n) => sites.filter((q) => q.k === k)[n || 0];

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
  const promise = async (o) => {
    const s = await world(o); const g = caveBox(s, o); const F = o.k === 3 ? o.y - 7 : o.y - o.a;
    const crate = o.k === 3 ? cell(o, 22, 3) : cell(o, 19, 0); const crateY = F;
    const out = { ok: true, why: '' }; const need = (c, m) => { if (!c) { out.ok = false; out.why += m + '; '; } };
    need(g.get(crate[0], crateY, crate[1]) === B.CRATE, 'crate');
    const start = (() => { const p = cell(o, -3, 0); return [p[0], o.y, p[1]]; })();          // (on the level ground in front of the mouth, one floor high)
    if (o.k === 0) { need(g.count(o.b === 7 ? B.SLAG : B.STONE) >= 8, 'warm shine (emberstone or slag)'); }
    if (o.k === 1) { need(g.count(B.ICE) >= 5 && g.count(B.SKYIRON) >= 1, 'ice and the frozen thing'); }
    if (o.k === 2) {
      need(g.count(B.WATER) >= 20, 'a lake');
      let open = 0; for (let x = g.x0 + 1; x < g.x1; x++) for (let z = g.z0 + 1; z < g.z1; z++) for (let y = g.y0 + 1; y < g.y1; y++) if (g.get(x, y, z) === B.WATER) { for (const [dx, dy, dz] of [[1, 0, 0], [-1, 0, 0], [0, 0, 1], [0, 0, -1], [0, -1, 0]]) { const n = g.get(x + dx, y + dy, z + dz); if (n === 0 || (n >= 0 && FREE.has(n) && n !== B.WATER)) open++; } }
      need(open === 0, 'water that runs out: ' + open);
    }
    if (o.k === 3) {
      const d = cell(o, 16, 0); const door = [g.get(d[0], F, d[1]), g.get(d[0], F + 1, d[1])];
      need(door[0] === B.LDOOR && door[1] === B.LDOOR, 'the light door');
      const p = cell(o, 23, 0); need(g.get(p[0], F + 1, p[1]) === B.SIGN, 'the page');
      const shut = walkable(g, start, [crate[0], F, crate[1]], null);
      const open = walkable(g, start, [crate[0], F, crate[1]], new Set([B.LDOOR]));
      need(!shut && open, 'the door is a real gate: shut ' + shut + ', open ' + open);
      return out;
    }
    if (o.k !== 3) need(walkable(g, start, [crate[0], F, crate[1]], null) || o.k === 2, 'the hall cannot be reached');
    if (o.k === 2) {          // swim: water is walkable already; the far shore is the crate's
      need(walkable(g, start, [crate[0], F, crate[1]], null), 'the far shore cannot be reached');
    }
    return out;
  };
  for (let k = 0; k < 5; k++) {
    const list = byKind(k).slice(0, QUICK ? 2 : 5); let allOk = true, why = '';
    for (const o of list) { const r = await promise(o); if (!r.ok) { allOk = false; why += '[' + o.seed + ' ' + o.lx + ',' + o.lz + ': ' + r.why + '] '; } }
    check(list.length > 0 && allOk, 'the sign "' + SIGNS[k] + '" is true for the hall behind it (' + list.length + ' mouths) ' + why);
  }
  await control('a drip hall whose lake has no basin under it', mutate('long_caves2.ember', 'q_box(11, 17, 0 - 4, 4, f - 4, f - 1, B_SLATE);', 'q_box(12, 16, 0 - 3, 3, f - 4, f - 4, 0);'), async (c) => {
    const o = byKind(2)[0]; const g = caveBox(c, o);
    c.settle(o.x, o.z, 112); c.settle(cell(o, 14, 0)[0], cell(o, 14, 0)[1], 112);
    const g2 = caveBox(c, o); let open = 0; for (let x = g2.x0 + 1; x < g2.x1; x++) for (let z = g2.z0 + 1; z < g2.z1; z++) for (let y = g2.y0 + 1; y < g2.y1; y++) if (g2.get(x, y, z) === B.WATER) { for (const [dx, dy, dz] of [[1, 0, 0], [-1, 0, 0], [0, 0, 1], [0, 0, -1], [0, -1, 0]]) { const n = g2.get(x + dx, y + dy, z + dz); if (n === 0) open++; } }
    void g; return open === 0;
  }, byKind(2)[0].seed);

  // 3b. no cave and no small place lets river or lake run out by itself when it is made: the console's open-water check (op 32 of the driver) over the box of each site
  {
    let n = 0, bad = 0, where = '';
    for (const o of sites.filter((q) => (q.seed === SEEDS[0] || q.seed === SEEDS[1])).slice(0, QUICK ? 30 : 80)) {
      const s = await lib.session(REPO, MODULE, undefined, o.seed); s.settle(o.x, o.z, 112); s.settle(cell(o, 14, 0)[0], cell(o, 14, 0)[1], 112);
      if (o.k === 1 || o.k === 8 + 7) {          // ice is solid and does not run (the console's check counts it as water): only the water of these sites is looked at
        const g = grid(s, o.x0 - 2, 3, o.z0 - 2, o.x1 + 2, 61, o.z1 + 2); let w = 0, open = 0;
        for (let x = g.x0 + 1; x < g.x1; x++) for (let z = g.z0 + 1; z < g.z1; z++) for (let y = 4; y < 61; y++) if (g.get(x, y, z) === B.WATER) { w++; for (const [dx, dy, dz] of [[1, 0, 0], [-1, 0, 0], [0, 0, 1], [0, 0, -1], [0, -1, 0]]) { const q = g.get(x + dx, y + dy, z + dz); if (q === 0 || q === 16 || q === 19) open++; } }
        n += w; if (open > 0) { bad += open; where += ' [' + o.seed + ' kind ' + o.k + ']'; }
        continue;
      }
      const r = s.op(32, o.x0 - 2, o.z0 - 2, o.x1 + 2, o.z1 + 2); n += r[0]; if (r[1] > 0) { bad += r[1]; where += ' [' + o.seed + ' kind ' + o.k + ' ' + r.slice(2, 5).join(',') + ']'; }
    }
    check(n > 0 && bad === 0, 'no site lets water run out by itself: ' + n + ' water cells looked at, ' + bad + ' open' + where);
  }
  // 4. what each small place holds, and a crate to take
  for (let k = 8; k < 20; k++) {
    const list = byKind(k).slice(0, QUICK ? 1 : 3); let allOk = true, why = '';
    for (const o of list) {
      const s = await lib.session(REPO, MODULE, undefined, o.seed); s.settle(o.x, o.z, 112);
      const g = grid(s, o.x - 12, o.y - 12, o.z - 12, o.x + 12, o.y + 14, o.z + 12);
      const crates = g.count(B.CRATE); let ok = crates >= 1 || k === 8 + 3 || k === 8 + 9 || k === 8 + 11;          // (the charcoal stack holds emberstone, the grave a page)
      if (k === 8 + 3) ok = g.count(B.STONE) >= 3;
      if (k === 8 + 4) { ok = ok && g.get(o.a, o.h - 2, o.c) === B.CRATE; }
      if (k === 8 + 7) ok = ok && g.count(B.ICE) > 20;
      if (k === 8 + 9) ok = ok && g.count(B.SIGN) >= 1;
      if (k === 8 + 5) ok = ok && g.count(B.WATER) >= 1 && g.count(B.STONE) >= 1;
      if (k === 8 + 6) ok = ok && g.count(B.SLUICE) >= 1;
      if (k === 8 + 1) ok = ok && g.count(B.WAYSTONE) >= 1;
      if (k === 8 + 11) ok = ok && g.count(B.SLATEBRICK) + g.count(B.CRUST) + g.count(102) + g.count(12) + g.count(106) + g.count(100) > 20;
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
    const walks = QUICK ? 6 : 20; let good = 0, worstGap = 0; const gaps = [];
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
    check(good >= Math.ceil(walks * 0.9), 'straight walks of 20 minutes meet something at least every 90 seconds: ' + good + ' of ' + walks + ' (longest gaps in seconds ' + gaps.join(' ') + ')');
  }
  // 7. the light door and the pages in the whole game
  {
    M = await L.openModule(MODULE); const text = await buildGame();
    check(text.length < 1048576, 'the game with the keeper is under the cart limit: ' + text.length + ' bytes');
    const stairs = byKind(3).slice(0, QUICK ? 1 : 3); let r = null;
    for (const o of stairs) {
      r = await doorTests(text, o);
      const ok = r.dark && r.lamp && r.lampOff && r.slag && r.blaze && r.afterAll && r.boat && r.boatOff && r.sun && r.sunDark;
      const o0 = o; void o0;
      check(ok, 'the light door of the stair at ' + o.lx + ',' + o.lz + ' (seed ' + o.seed + ') is shut in the dark, opens to a lamp, slag, a blaze, a boat lamp and the noon sun down a shaft, and shuts again: ' + JSON.stringify(r));
    }
    {          // the controls: a door that wants more light than a lamp gives never opens; a door that never shuts stays open in the dark
      const o = stairs[0];
      const r1 = await doorTests(await buildGame(['const KP_T: i64 = 8;', 'const KP_T: i64 = 16;']), o);
      check(!(r1.lamp && r1.slag && r1.boat && r1.sun), 'control: a door that asks for more light than any lamp gives is caught (lamp ' + r1.lamp + ')');
      const r2 = await doorTests(await buildGame(['else if (!lit && now == 0 &&', 'else if (false && now == 0 &&']), o);
      check(!(r2.lampOff && r2.boatOff && r2.sunDark), 'control: a door that never shuts again is caught');
    }
    // the pages: a stair's room gives its part once (also after the game is begun again: a thing of the console remembers), a grave gives its page and no part
    {
      const o = stairs[0], g = game(text, o.seed), F = o.y - 7, q = cell(o, 23, 0), fr = cell(o, -3, 0);
      for (let i = 0; i < 3000 && g.cmd(2, fr[0], o.y + 1, fr[1])[0] < 64; i++);
      for (let i = 0; i < 40 && g.cmd(3, 1)[0] < 9; i++);
      g.cmd(2, q[0], F, q[1]); for (let i = 0; i < 3000 && g.cmd(2, q[0], F, q[1])[0] < 64; i++);
      const sign = g.cmd(4, q[0], F + 1, q[1])[0];
      const a = g.cmd(9, B.SIGN, q[0], F + 1, q[1]), b = g.cmd(9, B.SIGN, q[0], F + 1, q[1]); g.cmd(10);
      for (let i = 0; i < 12; i++) g.cmd(3, 8);
      const c2 = g.cmd(9, B.SIGN, q[0], F + 1, q[1]);
      check(sign === B.SIGN && a[0] === 1 && a[1] === (o.h >> 2) % 24 && a[2] === 1 && a[3] === 3, 'the page in the keeper\'s room is read, and its part taken: page ' + a[1] + ', skyiron ' + a[2] + ', bronze ' + a[3]);
      check(b[0] === 1 && b[2] === 1 && b[3] === 3 && c2[2] === 1 && c2[3] === 3, 'the part is taken once, also after the game is begun again: ' + b.join(',') + ' / ' + c2.join(','));
      const miss = g.cmd(9, B.SIGN, q[0] + 5, F + 1, q[1]);
      check(miss[0] === 0, 'a sign that is no page is left to the player');
      const gr = byKind(17)[0], g2 = game(text, gr.seed);
      for (let i = 0; i < 3000 && g2.cmd(2, gr.x, gr.y + 1, gr.z)[0] < 64; i++);
      for (let i = 0; i < 40 && g2.cmd(3, 1)[0] < 9; i++);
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
      const al2 = afterLoad(await buildGame(['if (kp_inside(x, y, z)) { g_py', 'if (false) { g_py']));
      check(!al2.lifted, 'control: with no lifting a player in stone stays in it is caught');
      {          // mist and drip are drawn only where the mouth is: on a land of rule 1 (a region made before) the lot may say a cave where there is none
        const mi = byKind(1)[0], real = (cap) => { const g4 = game(text, mi.seed); if (cap) g4.cmd(15, cap); const f4 = cell(mi, -3, 0); for (let i = 0; i < 3000 && g4.cmd(2, f4[0], mi.y + 1, f4[1])[0] < 64; i++); for (let i = 0; i < 40 && g4.cmd(3, 1)[0] < 9; i++); return g4.cmd(14); };
        const r2 = real(0), r1 = real(1);
        check(r2[0] === 1 && r2[1] === 1 && r1[0] === 0, 'a mist mouth is drawn where it stands (' + r2.join(',') + ') and not on a land of rule 1 (' + r1.join(',') + ')');
      }
      const kp = fs.readFileSync(path.join(REPO, 'console', 'carts', 'cairnlight', 'long_keeper.ember'), 'utf8');
      const lines = {}; for (const m of kp.matchAll(/if \(p == (\d+) && l == (\d)\) \{ return text\("([^"]*)"\); \}/g)) { (lines[m[1]] = lines[m[1]] || {})[m[2]] = m[3]; }
      let bad = 0; for (let p = 0; p < 24; p++) { const ls = lines[p] || {}; if (!ls[0] || Object.values(ls).some((x) => x.length > 26 || !/^[A-Z0-9 ,.:'?!-]+$/.test(x))) bad++; }
      check(Object.keys(lines).length === 24 && bad === 0, '24 pages of at most 4 lines of 26 letters: ' + Object.keys(lines).length + ' pages, ' + bad + ' bad');
    }
  }
  check(s0.other.length === 0 && sx.other.length === 0, 'no log line from the land: ' + s0.other.concat(sx.other).slice(0, 2).join(' / '));
  console.log('cairnlight_places_test: ' + (fails ? 'FAIL ' + fails + ' of ' + checks : 'PASS ' + checks));
  process.exit(fails ? 1 : 0);
}
main().catch((e) => { console.log('ERROR ' + (e && e.stack || e)); process.exit(1); });
