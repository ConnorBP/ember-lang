#!/usr/bin/env node
// cairnlight_wide_test.cjs <REPO> <module.js> [--hashes] [--random N]
// CAIRNLIGHT on the WIDE ISLAND (world 1, 256 x 64 x 256): the regions, the four cairns and their answers, the long night and the ending, the year,
// farming, the lakes, saves per world, a long random run, frame costs. The player walks with real stick input along paths found on the world as
// the cart built it; what the test driver sets directly (cairnlight_lib.cjs) is listed where it is used: items, blocks put down for a causeway,
// a windbreak or a ring of lamps, an emberstone in a bowl (the cart lights it when its rule holds), and the clock (time is skipped where a step
// is a wait, and counted). ASCII only. Prints "cairnlight_wide_test: PASS". --hashes: only the world and frame hashes the gate compares.
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const HASHES = process.argv.includes('--hashes');
const ri = process.argv.indexOf('--random');
const IS_JS = /_js\.js$/.test(MODULE);
const RANDOM_TICKS = ri > 0 ? +process.argv[ri + 1] : 20000;
const t0 = Date.now();
let M, fails = 0, checks = 0, muted = false;
const check = (ok, name) => { checks++; if (!ok && !muted) { fails++; console.log('FAIL ' + name); } else if (!muted) console.log('ok ' + name); return !!ok; };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const BTN = { A: 4, B: 5, START: 6, SELECT: 7, X: 8, Y: 9, L1: 10, R1: 11, L2: 12, R2: 13 };
const bit = (b) => 1 << b;
const DAY = 43200, W = 256;
const CART = L.cartSource(REPO);
const fnv = (a) => { let h = 2166136261 >>> 0; for (let i = 0; i < a.length; i++) { h ^= a[i]; h = Math.imul(h, 16777619) >>> 0; } return h >>> 0; };
const mutate = (src, from, to) => { const n = src.split(from).length - 1; if (n !== 1) throw new Error('control: "' + from.slice(0, 50) + '" occurs ' + n + ' times'); return src.replace(from, to); };

function boot(src, store, seed) {
  const s = new L.Sess(M);
  s.start(L.instrument(src || CART, 1), seed, store);
  let st = s.tick(0), n = 0, worst = 0;
  while (st.mode === 0) { st = s.tick(0); worst = Math.max(worst, s.units); if (++n > 3000) throw new Error('the island never finished'); }
  s.buildTicks = n; s.buildWorst = worst;
  return { s, st };
}
const play = (s) => { s.cmd(2); return s.tick(0); };
const put = (s, x, y, z, yaw, pitch) => { s.cmd(1, Math.round(x * 256), Math.round(y * 256), Math.round(z * 256), (Math.round((yaw || 0) / 360 * 65536) & 65535), Math.round((pitch || 0) / 88 * 1000) * 16); return s.tick(0); };
const run = (s, n, mask) => { let st; for (let i = 0; i < n; i++) st = s.tick(mask || 0); return st; };
const set = (s, x, y, z, b) => { s.cmd(16, x, y, z, b); s.tick(0); };
const setTime = (s, t) => { s.cmd(3, t); return s.tick(0); };
const get = (s, x, y, z) => { s.cmd(14, x, y, z, 0); return s.tick(0).extra[0]; };
const g62 = (s) => { s.cmd(62); const e = s.tick(0).extra; return { cairns: e[0], last: e[1], flame: e[2], won: e[3], drain: e[4], world: e[5], msg: e[6], hit: e[7], fails: e[8], banner: e[9], wet: e[10], wetu: e[11], warm: e[12], spbad: e[13], lviol: e[14] }; };
const g65 = (s) => { s.cmd(65); const e = s.tick(0).extra; return { season: e[0], sleet: e[1], ash: e[2], lake: e[3], ripe: e[4], cp0k: e[5], cp0t: e[6], night: e[7], msg: e[8], sow: e[9] }; };
const lamp = (s, x, y, z) => { set(s, x, y, z, 30); s.cmd(45, 3, x, y, z, 0); s.tick(0); };   // a lamp block and its entry in the list of lit things

// the world as the cart built it: the top cell and its block per column
function readMap(s) {
  const H = new Int16Array(W * W), B = new Int16Array(W * W);
  for (let z = 0; z < W; z++) { s.cmd(60, z); const e = s.tick(0).extra; if (e.length !== 512) throw new Error('row dump ' + e.length); for (let x = 0; x < W; x++) { H[z * W + x] = e[x * 2]; B[z * W + x] = e[x * 2 + 1]; } }
  return { H, B };
}
// breadth-first search over standing places: up one block, down three; swim allows water, ice is walked on
function bfs(map, sx, sz, goal, swim) {
  const { H, B } = map;
  const prev = new Int32Array(W * W).fill(-2);
  const q = [sz * W + sx]; prev[sz * W + sx] = -1;
  for (let i = 0; i < q.length; i++) {
    const c = q[i], x = c % W, z = (c / W) | 0;
    if (goal(x, z)) { const p = []; for (let k = c; k !== -1; k = prev[k]) p.push([k % W, H[k] + 1, (k / W) | 0]); return p.reverse(); }
    for (const [dx, dz] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) {
      const nx = x + dx, nz = z + dz; if (nx < 0 || nz < 0 || nx >= W || nz >= W) continue;
      const n = nz * W + nx; if (prev[n] !== -2) continue;
      const dh = H[n] - H[c]; if (dh > 1 || dh < -3) continue;
      if (B[n] === 5 && !swim) continue;
      if (B[n] === 6 || B[n] === 7) continue;   // trunks and leaves are in the way
      prev[n] = c; q.push(n);
    }
  }
  return null;
}
// walks a path with real input: the heading is set by the driver, the walking by the left stick, A is held in water and to jump when stuck
function follow(s, p, tol) {
  const wp = p.map(([x, , z]) => [x + 0.5, z + 0.5]);
  let st = s.tick(0), i = 0, stuck = 0, last = [st.px, st.pz], ticks = 0, jump = 0;
  while (i < wp.length) {
    const px = st.px / 256, pz = st.pz / 256;
    while (i < wp.length && Math.hypot(px - wp[i][0], pz - wp[i][1]) < (tol || 0.7)) i++;
    if (i >= wp.length) break;
    s.cmd(9, (Math.round(Math.atan2(wp[i][0] - px, wp[i][1] - pz) * 65536 / (2 * Math.PI)) & 65535), 0);
    const mask = (st.wet > 0 || jump > 0) ? bit(BTN.A) : 0;
    if (jump > 0) jump--;
    st = s.tick(mask, 0, -127, 0, 0); ticks++;
    if (st.mode !== 2) return { st, ticks, ok: false, why: 'mode ' + st.mode };
    if (Math.abs(st.px - last[0]) + Math.abs(st.pz - last[1]) < 40) stuck++; else { stuck = 0; last = [st.px, st.pz]; }
    if (stuck > 25 && stuck % 25 === 0) jump = 14;
    if (stuck > 300) return { st, ticks, ok: false, why: 'stuck at ' + px.toFixed(1) + ',' + pz.toFixed(1) };
    if (ticks > 9000) return { st, ticks, ok: false, why: 'too long' };
  }
  return { st, ticks, ok: true };
}
const lampRingAll = (s) => { for (let i = 0; i < 8; i++) { const a = i * Math.PI / 4; lamp(s, Math.round(128 + 6 * Math.cos(a)), 45, Math.round(128 + 6 * Math.sin(a))); } };
const near = (a, b, r) => Math.hypot(a[0] - b[0], a[1] - b[1]) <= r;
const CAIRNS = [[60, 78], [196, 64], [70, 196], [192, 198], [128, 128]];

// ---------------------------------------------------------------------------------------------------------------- the island
let MAP = null;
function islandSection() {
  section('the wide island');
  const a = boot(CART);
  check(a.s.buildWorst < 700000, 'island: the world is laid inside the unit budget (worst ' + a.s.buildWorst + ' in ' + a.s.buildTicks + ' ticks)');
  const h1 = a.s.worldHash();
  const b = boot(CART);
  check(b.s.worldHash() === h1, 'island: the same world every time (hash ' + h1.toString(16) + ')');
  console.log('world hash ' + h1.toString(16));
  if (HASHES) { return { s: a.s }; }
  MAP = readMap(a.s);
  const { H, B } = MAP;
  const goalNear = (cx, cz, r) => (x, z) => Math.hypot(x - cx, z - cz) <= r;
  const names = ['meadow', 'fen', 'teeth', 'rime', 'peak'];
  const want = [[true, true], [false, true], [true, true], [false, true], [true, true]];   // [on foot, swimming]
  CAIRNS.forEach(([cx, cz], i) => {
    const r = i === 2 ? 5 : 6;
    const dry = bfs(MAP, 60, 68, goalNear(cx, cz, r), false), sw = bfs(MAP, 60, 68, goalNear(cx, cz, r), true);
    check(!!dry === want[i][0] && !!sw === want[i][1], 'island: the ' + names[i] + ' cairn is reached on foot ' + want[i][0] + ' and swimming ' + want[i][1] + ' (got ' + !!dry + ', ' + !!sw + ')');
  });
  // the Fen and the Rime need an answer: no dry way to their islets (the answers are tested below), and there are two ways in for each one's lake region
  const way = []; for (let i = 0; i < W * W; i++) if (B[i] === 46) way.push([i % W, (i / W) | 0]);
  const segs = [[64, 76, 118, 62], [118, 62, 176, 64], [62, 90, 62, 140], [62, 140, 62, 172], [96, 96, 124, 124], [192, 82, 192, 150], [192, 150, 192, 172], [80, 192, 150, 192], [150, 192, 172, 192]];
  let worst = 0;
  for (const [x0, z0, x1, z1] of segs) { const n = Math.max(Math.abs(x1 - x0), Math.abs(z1 - z0)); for (let i = 0; i <= n; i++) { const x = x0 + Math.trunc((x1 - x0) * i / n), z = z0 + Math.trunc((z1 - z0) * i / n); let best = 1e9; for (const [wx, wz] of way) best = Math.min(best, Math.hypot(wx - x, wz - z)); worst = Math.max(worst, best); } }
  check(way.length >= 20 && worst <= 14, 'island: on every old road the next waystone is at most 14 blocks away (' + way.length + ' waystones, worst ' + worst.toFixed(1) + ')');
  let ores = 0; // tin, copper, emberstone, sky-iron are checked below by sowing; here the veins that show on top are not counted
  const reg = (x, z) => { const d = (a, b) => Math.hypot(x - a, z - b); return d(128, 128) < 36 ? 4 : (d(192, 64) < 40 ? 1 : (d(64, 192) < 40 ? 2 : (d(192, 192) < 40 ? 3 : 0))); };
  const seen = new Set(); for (let z = 0; z < W; z += 4) for (let x = 0; x < W; x += 4) if (B[z * W + x] !== 5) seen.add(reg(x, z));
  check(seen.size === 5, 'island: five regions have land (' + [...seen].join(',') + ')');
  let top = 0; for (let i = 0; i < W * W; i++) top = Math.max(top, H[i]);
  check(top >= 46 && top <= 60, 'island: the Peak and the Tooth rise to ' + top);
  return { s: a.s };
}

// ---------------------------------------------------------------------------------------------------------------- the world in play: sowing, ore by depth
function sowSection() {
  section('sowing: ore by depth, crops in their places');
  const { s } = boot(CART);
  play(s); s.cmd(44); s.tick(0);
  let worst = 0, n = 0;
  while (g65(s).sow < W * W && n < 3000) { const st = s.tick(0); worst = Math.max(worst, s.units); n++; }
  check(g65(s).sow >= W * W, 'sow: the whole island is sown (' + n + ' ticks, worst ' + worst + ')');
  check(worst < 600000, 'sow: no tick over 600,000 units while sowing (' + worst + ')');
  // ore by depth: count blocks by band through the driver's block reader on a sample of columns
  const cnt = { 3: {}, 2: {}, 1: {} };
  const band = (y) => (y <= 8 ? 3 : (y <= 11 ? 2 : 1));
  let sky = 0, skyOutside = 0;
  for (let z = 4; z < W; z += 2) for (let x = 4; x < W; x += 2) {
    if ((((x >> 1) + (z >> 1)) % 3) !== 0) continue;
    for (const y of [7, 10, 13]) { const b = get(s, x, y, z); if (b === 8 || b === 28 || b === 29 || b === 43) { cnt[band(y)][b] = (cnt[band(y)][b] || 0) + 1; if (b === 43) { sky++; const d = (a, c) => Math.hypot(x - a, z - c); if (!(d(64, 192) < 50 || d(128, 128) < 42)) skyOutside++; } } }
  }
  // sky-iron is rare: look at every column under the Teeth and the Peak at the three deepest layers
  let skyDeep = 0;
  for (const [x0, x1, z0, z1] of [[44, 100, 172, 220], [100, 156, 100, 156]]) for (let z = z0; z < z1; z++) for (let x = x0; x < x1; x++) for (const y of [6, 7, 8]) { if (get(s, x, y, z) === 43) skyDeep++; }
  check(skyDeep >= 3, 'sow: sky-iron lies deep under the Teeth and the Peak (' + skyDeep + ' found)');
  console.log('ore by band ' + JSON.stringify(cnt));
  const tot = (o) => Object.values(o).reduce((a, b) => a + b, 0);
  check(tot(cnt[3]) + tot(cnt[2]) + tot(cnt[1]) > 12, 'sow: ores lie in the slate');
  check(skyOutside === 0, 'sow: sky-iron lies only under the Teeth and the Peak (' + sky + ' found)');
  check((cnt[1][43] || 0) === 0 && (cnt[2][43] || 0) === 0, 'sow: sky-iron is only in the deepest band');
  check((cnt[3][8] || 0) >= (cnt[1][8] || 0), 'sow: emberstone is more in the deep than near the top');
  return s;
}

// ---------------------------------------------------------------------------------------------------------------- the cairns and their rules
function rulesSection() {
  section('the cairns: rules and their answers');
  const { s } = boot(CART);
  play(s);
  const wait = (n) => run(s, n);
  const bowl = (k) => [CAIRNS[k][0], [21, 21, 50, 21, 49][k], CAIRNS[k][1]];
  // out of order: the Fen's bowl takes nothing before the first cairn burns
  put(s, 196.5, 17, 67.5);
  set(s, ...bowl(1), 8); wait(45);
  let g = g62(s);
  check((g.cairns & 2) === 0 && g.msg === 25, 'rules: the Fen cairn will not catch before the first burns (cairns ' + g.cairns + ', message ' + g.msg + ')');
  set(s, ...bowl(1), 0);
  // the first cairn: an emberstone in the bowl
  set(s, ...bowl(0), 8); wait(5);
  s.cmd(63, 1); s.tick(0);
  g = g62(s);
  check((g.cairns & 1) === 1, 'rules: the first cairn burns');
  // Fen: wet hands
  set(s, ...bowl(1), 8);
  s.cmd(1, Math.round(190.5 * 256), Math.round(14 * 256), Math.round(64.5 * 256), 0, 0); s.tick(0);
  let st = run(s, 100);
  g = g62(s);
  check(st.wet > 0 || g.wetu > 0, 'rules: standing in the Fen pool makes you wet');
  put(s, 196.5, 17, 67.5); s.cmd(41); s.tick(0);   // dry again (a wait of 30 seconds, skipped)
  wait(45);
  g = g62(s);
  check((g.cairns & 2) !== 0, 'rules: with dry hands the Fen cairn catches the stone that waited');
  // Teeth: wind. The stone waits with the two gaps open
  put(s, 72.5, 46, 196.5);
  set(s, ...bowl(2), 8); setTime(s, 20000); wait(45);
  g = g62(s);
  check((g.cairns & 4) === 0 && g.msg === 27, 'rules: the wind takes the flame while a side of the Teeth bowl is open (message ' + g.msg + ')');
  set(s, 69, 50, 196, 3); wait(25);
  check((g62(s).cairns & 4) === 0, 'rules: one gap closed is not enough');
  set(s, 70, 50, 197, 3); wait(45);
  g = g62(s);
  check((g.cairns & 4) !== 0, 'rules: with all four sides closed the Teeth cairn catches');
  // Rime: steady hands
  put(s, 192.5, 17, 194.5);
  s.cmd(21, 200, 0); s.tick(0);
  set(s, ...bowl(3), 8); wait(45);
  g = g62(s);
  check((g.cairns & 8) === 0 && g.msg === 28, 'rules: cold hands will not strike the Rime spark (warmth ' + g.warm + ')');
  s.cmd(21, 600, 0); s.tick(0); wait(45);
  check((g62(s).cairns & 8) !== 0, 'rules: warmed up, the Rime cairn catches');
  check(g62(s).cairns === 15, 'rules: four burn');
  // the Great Cairn wants the four, so a bot that skipped one is refused (control below)
  return s;
}
function orderControl() {
  const src = mutate(CART, "    if (!cairn_lit(0)) { return M_CAIRN_FIRST; }", "    if (false) { return M_CAIRN_FIRST; }");
  const { s } = boot(src); play(s);
  put(s, 196.5, 17, 67.5); set(s, 196, 21, 64, 8); run(s, 45);
  return (g62(s).cairns & 2) !== 0;
}
function wetControl() {
  const src = mutate(CART, "    if (k == 1) { if (g_wet != 0 || g_time < g_wet_until) { return M_CAIRN_WET; } return 0; }", "    if (k == 1) { return 0; }");
  const { s } = boot(src); play(s); s.cmd(63, 1); s.tick(0);
  s.cmd(1, Math.round(190.5 * 256), Math.round(14 * 256), Math.round(64.5 * 256), 0, 0); s.tick(0); run(s, 60);
  set(s, 196, 21, 64, 8); run(s, 45);
  return (g62(s).cairns & 2) !== 0;
}

// ---------------------------------------------------------------------------------------------------------------- two answers for each cairn, with costs
// cost = ticks walked or waited + 30 for every block or ladder made ready. The driver sets the blocks (a causeway, ladders, a windbreak), the bot walks them.
function answersSection() {
  section('two answers a cairn: costs');
  const costs = {};
  const goalNear = (cx, cz, r) => (x, z) => Math.hypot(x - cx, z - cz) <= r;
  const fresh = () => { const { s } = boot(CART); play(s); s.cmd(63, 1); s.tick(0); return s; };
  // FEN, answer A: swim, then dry off (a wait)
  {
    const s = fresh(); put(s, 177.5, 17, 64.5, 90, 0);
    const p = bfs(MAP, 177, 64, goalNear(196, 64, 2.5), true);
    const f = follow(s, p, 0.8);
    check(f.ok, 'fen swim: the bot swims to the islet (' + f.ticks + ' ticks' + (f.ok ? '' : ', ' + f.why) + ')');
    { const q = bfs(MAP, Math.floor(f.st.px / 256), Math.floor(f.st.pz / 256), goalNear(196, 64, 1), true); if (q) follow(s, q, 0.6); }
    set(s, 196, 21, 64, 8); run(s, 45);
    { const g = g62(s); check((g.cairns & 2) === 0, 'fen swim: wet from the swim, the cairn will not catch yet (wet ' + g.wet + ', until ' + g.wetu + ', pos ' + (f.st.px / 256).toFixed(1) + ',' + (f.st.pz / 256).toFixed(1) + ', msg ' + g.msg + ')'); }
    const t1 = (g62(s).wetu || 0) - 0;
    s.cmd(3, 6 * 0 + 8000); s.tick(0);                       // time is skipped: the 30 seconds it takes to dry (the bot waits on the islet)
    run(s, 60);
    costs.fenSwim = f.ticks + 1900;
    { const g = g62(s); check((g.cairns & 2) !== 0, 'fen swim: dry again, the stone catches (wet ' + g.wet + ', until ' + g.wetu + ', msg ' + g.msg + ')'); }
  }
  // FEN, answer B: a causeway of 14 blocks from the shore to the islet (the driver lays it; the bot walks it dry)
  {
    const s = fresh(); put(s, 177.5, 17, 64.5, 90, 0);
    for (let x = 180; x <= 193; x++) set(s, x, 15, 64, 3);
    const start = s.tick(0);
    const map2 = readMap(s);
    const p = bfs(map2, 177, 64, goalNear(196, 64, 3), false);
    check(!!p, 'fen causeway: a dry way to the islet exists once the causeway is laid');
    const f = p ? follow(s, p, 0.8) : { ticks: 0, ok: false };
    check(f.ok && f.st.wet === 0, 'fen causeway: the bot walks it dry (' + f.ticks + ' ticks)');
    set(s, 196, 21, 64, 8); run(s, 45);
    costs.fenCauseway = f.ticks + 14 * 30 + 14 * 12;
    check((g62(s).cairns & 2) !== 0, 'fen causeway: dry hands, the cairn catches at once');
  }
  // FEN, answer C: break the sluice grate with real input; the pool drains; walk across the bed
  {
    const s = fresh(); put(s, 178.5, 17, 64.5, 90, 0);
    s.cmd(9, Math.round(90 / 360 * 65536) & 65535, Math.round(-35 / 88 * 1000) * 16); s.tick(0);
    let n = 0, st = s.tick(0);
    while (get(s, 179, 16, 64) === 47 && n < 400) { s.cmd(9, Math.round(90 / 360 * 65536) & 65535, Math.round(-35 / 88 * 1000) * 16); st = s.tick(bit(BTN.R2)); n++; }
    check(get(s, 179, 16, 64) !== 47, 'fen drain: the grate is broken by hand in ' + n + ' ticks');
    check(g62(s).drain === 1, 'fen drain: the pool begins to drain');
    let d = 0; while (g62(s).drain === 1 && d < 2000) { run(s, 20); d += 20; }
    check(g62(s).drain === 2, 'fen drain: the pool is dry after ' + d + ' ticks');
    const map2 = readMap(s);
    const p = bfs(map2, 178, 64, goalNear(196, 64, 3), false);
    check(!!p, 'fen drain: a dry way over the pool bed to the islet exists');
    const f = p ? follow(s, p, 0.8) : { ticks: 0, ok: false };
    check(f.ok, 'fen drain: the bot walks over the bed (' + f.ticks + ' ticks)');
    set(s, 196, 21, 64, 8); run(s, 45);
    costs.fenDrain = n + d + f.ticks + 30;
    check((g62(s).cairns & 2) !== 0, 'fen drain: the cairn catches');
  }
  // TEETH, answer A: ladders up the Tooth's neck and a windbreak of two blocks; answer B: wait for the calm hour
  {
    const s = fresh(); put(s, 76.5, 17, 196.5, 270, 0);
    const p = bfs(MAP, 60, 68, goalNear(75, 196, 3), false);
    const f0 = p ? { ticks: p.length * 5 } : { ticks: 0 };
    for (let y = 34; y <= 45; y++) set(s, 73, y, 196, 35);            // 12 ladders against the neck
    put(s, 74.5, 34, 196.5, 270, 0);
    let st = run(s, 3), n = 0;
    while (st.py / 256 < 45.5 && n < 400) { s.cmd(9, Math.round(270 / 360 * 65536) & 65535, 0); st = s.tick(0, 0, -127, 0, 0); n++; }
    check(st.py / 256 >= 45.5, 'teeth: the bot climbs the ladders up the neck (' + n + ' ticks, y ' + (st.py / 256).toFixed(1) + ')');
    set(s, 69, 50, 196, 3); set(s, 70, 50, 197, 3);                   // two blocks close the bowl
    setTime(s, 20000);
    set(s, 70, 50, 196, 8); run(s, 45);
    costs.teethWindbreak = n + 12 * 30 + 2 * 30 + 24;
    check((g62(s).cairns & 4) !== 0, 'teeth windbreak: the cairn catches with the bowl closed at midday');
  }
  {
    const s = fresh(); put(s, 72.5, 46, 196.5, 270, 0);
    setTime(s, 20000); set(s, 70, 50, 196, 8); run(s, 45);
    check((g62(s).cairns & 4) === 0, 'teeth calm: at midday the open bowl takes nothing');
    let waited = 0; setTime(s, 39500);
    while ((g62(s).cairns & 4) === 0 && waited < 3000) { run(s, 60); waited += 60; }
    check((g62(s).cairns & 4) !== 0, 'teeth calm: at the calm hour of dawn it catches (waited ' + waited + ' ticks after 39500)');
    costs.teethCalm = (39500 + waited - 20000);
  }
  // RIME, answer A: wait for the Frost and walk the ice; answer B: a causeway across the open lake
  {
    const s = fresh(); put(s, 192.5, 17, 172.5, 0, 0);
    setTime(s, 8 * DAY + 6000); run(s, 1400);
    check(g65(s).lake === 1, 'rime ice: in the Frost the lake is ice');
    const map2 = readMap(s);
    const p = bfs(map2, 192, 172, goalNear(192, 198, 3), false);
    check(!!p, 'rime ice: a dry way over the ice to the islet exists');
    const f = p ? follow(s, p, 0.8) : { ticks: 0, ok: false };
    check(f.ok, 'rime ice: the bot walks the ice without breaking it (' + f.ticks + ' ticks)');
    s.cmd(21, 600, 0); s.tick(0);
    set(s, 192, 21, 198, 8); run(s, 45);
    costs.rimeIce = f.ticks + 4 * DAY + 6000 - 20000;   // the wait from a midday of day 1 to the Frost is long
    check((g62(s).cairns & 8) !== 0, 'rime ice: the cairn catches');
  }
  {
    const s = fresh(); put(s, 192.5, 17, 172.5, 0, 0);
    for (let z = 176; z <= 195; z++) set(s, 192, 15, z, 3);
    const map2 = readMap(s);
    const p = bfs(map2, 192, 172, goalNear(192, 198, 3), false);
    const f = p ? follow(s, p, 0.8) : { ticks: 0, ok: false };
    check(f.ok && f.st.wet === 0, 'rime causeway: the bot walks 20 blocks of causeway dry (' + f.ticks + ' ticks)');
    set(s, 192, 21, 198, 8); run(s, 45);
    costs.rimeCauseway = f.ticks + 20 * 30 + 20 * 12;
    check((g62(s).cairns & 8) !== 0, 'rime causeway: the cairn catches');
  }
  console.log('costs ' + JSON.stringify(costs));
  const ratio = (a, b) => Math.min(a, b) / Math.max(a, b);
  console.log('cost ratios: fen causeway/drain ' + ratio(costs.fenCauseway, costs.fenDrain).toFixed(2) + ', fen swim/causeway ' + ratio(costs.fenSwim, costs.fenCauseway).toFixed(2) + ', teeth windbreak/calm ' + ratio(costs.teethWindbreak, costs.teethCalm).toFixed(2) + ', rime ice/causeway ' + ratio(costs.rimeIce, costs.rimeCauseway).toFixed(2));
  return costs;
}

// ---------------------------------------------------------------------------------------------------------------- the long night and the ending
function lastSection() {
  section('the long night and the ending');
  const lampRing = lampRingAll;
  const out = {};
  for (const prepared of [false, true]) {
    const { s } = boot(CART); play(s); s.cmd(63, 15); s.tick(0);
    put(s, 128.5, 45, prepared ? 119.5 : 124.5, 0, 0);   // the unprepared player stays on the plaza by the cairn
    if (prepared) lampRing(s);
    set(s, 128, 49, 128, 8);
    let g = g62(s), i = 0, units = [], hostMax = 0, st;
    while (i < 16000) { st = s.tick(0); units.push(s.units); hostMax = Math.max(hostMax, st.hostile); i++; if (i % 60 === 0) { if (!prepared && st.py / 256 < 30) put(s, 128.5, 45, 124.5, 0, 0); g = g62(s); if (process.env.CL_DEBUG && i % 600 === 0) console.log("  n " + i + " flame " + g.flame + " host " + st.hostile + " hit " + g.hit + " py " + (st.py/256).toFixed(1)); if (g.won || (g.fails && !g.last && i > 200)) break; } }
    g = g62(s);
    out[prepared ? 'p' : 'u'] = { g, i, st, units, hostMax };
    if (!prepared) check(g.fails === 1 && g.won === 0, 'long night: an unprepared player loses the night (flame out after ' + i + ' ticks)');
    else {
      check(g.won === 1 && g.fails === 0, 'long night: with a ring of lamps the flame holds to dawn (' + i + ' ticks, hostile at most ' + hostMax + ')');
      check(g.spbad === 0 && g.lviol === 0, 'long night: no creature spawned in light or crossed lamp light (' + g.spbad + ', ' + g.lviol + ')');
      units.sort((a, b) => a - b);
      console.log('long night units: p50 ' + units[units.length >> 1] + ' p99 ' + units[Math.floor(units.length * 0.99)] + ' max ' + units[units.length - 1]);
      check(units[Math.floor(units.length * 0.99)] < 400000 && units[units.length - 1] < 1000000, 'long night: frames stay in budget with the creatures (p99 ' + units[Math.floor(units.length * 0.99)] + ')');
      // the ending: day for good, nothing hostile, the island goes on
      check(st.mode === 2, 'ending: still playing after the ending');
      setTime(s, 30000); run(s, 400);
      s.cmd(65); const e = s.tick(0).extra;
      check(e[7] === 0, 'ending: the sky stays day for good (night level ' + e[7] + ' at the old midnight)');
      check(s.tick(0).hostile === 0, 'ending: no cold creatures walk');
      check(s.tick(0).step === 12, 'ending: the goal line reads the sun holds (step ' + s.tick(0).step + ')');
    }
  }
  return out;
}
function lampControl() {
  // control: without lamps the flame falls (this is the unprepared run again, with the flame loss turned off, which must make it hold: the check can fail)
  const src = mutate(CART, "    g_flame -= loss;", "    g_flame -= 0;");
  const { s } = boot(src); play(s); s.cmd(63, 15); s.tick(0); put(s, 128.5, 45, 119.5, 0, 0); set(s, 128, 49, 128, 8);
  let i = 0; while (i < 16000 && !g62(s).won) { run(s, 60); i += 60; if (g62(s).fails) break; }
  return g62(s).won === 1;
}

// ---------------------------------------------------------------------------------------------------------------- the year, farming, ice
function yearSection() {
  section('the year, crops, ice');
  const { s } = boot(CART); play(s);
  setTime(s, 1500); check(g65(s).season === 0, 'year: day 1 is Thaw');
  setTime(s, 4 * DAY + 100); check(g65(s).season === 1, 'year: day 5 is Ash');
  setTime(s, 8 * DAY + 100); check(g65(s).season === 2, 'year: day 9 is Frost');
  setTime(s, 12 * DAY + 100); check(g65(s).season === 0, 'year: the year has 12 days');
  // frost: nights are longer (the same clock reads night earlier)
  setTime(s, 8 * DAY + 22600); s.cmd(65); const nf = s.tick(0).extra[7];
  setTime(s, 1 * DAY + 22600); s.cmd(65); const nt = s.tick(0).extra[7];
  check(nf > nt, 'year: the Frost night begins earlier than the Thaw night (night level ' + nf + ' against ' + nt + ' at 22600)');
  // crops: ashroot wants a fire, grows by the clock even away; cellarcap the dark; rimekale cold open ground
  setTime(s, 100); put(s, 60.5, 17, 68.5, 0, 0);
  s.cmd(4, 0, 142, 3); s.tick(0); s.cmd(4, 1, 143, 3); s.tick(0); s.cmd(4, 2, 144, 3); s.tick(0); s.cmd(6, 0); s.tick(0);
  s.cmd(66, 64, 16, 70); s.tick(0);
  check(g65(s).cp0k === 0, 'crops: ashroot is refused far from a fire');
  set(s, 62, 17, 70, 15); s.cmd(45, 1, 62, 17, 70, 99999999); s.tick(0);
  s.cmd(66, 64, 16, 70); s.tick(0);
  check(g65(s).cp0k === 1, 'crops: ashroot is sown near a lit hearth');
  const b0 = get(s, 64, 17, 70);
  check(b0 === 44, 'crops: the sown cell is a seedling');
  // go away: a long way off, skip the time, come back
  put(s, 192.5, 17, 150.5, 0, 0);
  setTime(s, 100 + 3700); run(s, 200);
  check(get(s, 64, 17, 70) === 22, 'crops: it ripened while the player was away (Thaw: 3,600 ticks)');
  // a rimekale on snow needs open cold ground
  s.cmd(66, 64, 16, 70); s.tick(0);
  setTime(s, 1 * DAY + 100); s.cmd(6, 2); s.tick(0); put(s, 192.5, 17, 150.5, 0, 0);
  let sown = false, tried = 0, sn = null;
  for (let i = 0; i < W * W && !sown && tried < 12; i += 7) if (MAP.B[i] === 41 && MAP.H[i] >= 17) {
    sn = [i % W, MAP.H[i], (i / W) | 0]; tried++;
    put(s, sn[0] + 2.5, MAP.H[(sn[2]) * W + sn[0] + 2] + 1, sn[2] + 0.5, 0, 0); s.cmd(4, 2, 144, 3); s.tick(0); s.cmd(6, 2); s.tick(0);
    s.cmd(66, sn[0], sn[1], sn[2]); s.tick(0);
    sown = get(s, sn[0], sn[1] + 1, sn[2]) === 44;
  }
  check(sown, 'crops: rimekale is sown on open snow (' + tried + ' places tried)');
  s.cmd(6, 2); s.tick(0);
  s.cmd(66, 60, 16, 80); s.tick(0);
  check(g65(s).msg === 37 || get(s, 60, 17, 80) !== 44, 'crops: rimekale is refused on warm ground');
  // cellarcap: only in the dark
  s.cmd(6, 1); s.tick(0);
  s.cmd(66, 70, 16, 72); s.tick(0);
  check(get(s, 70, 17, 72) !== 44, 'crops: cellarcap is refused in daylight');
  // thin ice: a long stand cracks it. Frost, lake frozen, stand on one ice cell
  setTime(s, 8 * DAY + 6000); put(s, 192.5, 17, 172.5, 0, 0); run(s, 1500);
  const iceB = get(s, 192, 15, 180);
  put(s, 192.5, 16.2, 180.5, 0, 0); run(s, 120);
  check(iceB === 42, 'ice: the Rime lake is ice in the Frost (block ' + iceB + ')');
  check(get(s, 192, 15, 180) === 5, 'ice: standing still on it cracked the cell to water');
  // freeze costs: no tick over budget while freezing
  setTime(s, 12 * DAY + 3000); let worst = 0; for (let i = 0; i < 2200; i++) { s.tick(0); worst = Math.max(worst, s.units); }
  check(worst < 700000 && g65(s).lake === 0, 'ice: the thaw is done and costs at most ' + worst + ' units a tick');
}

// ---------------------------------------------------------------------------------------------------------------- saves
function savesSection() {
  section('saves: per world, across kills');
  const store = new L.BlobStore();
  const { s } = boot(CART, store); play(s);
  s.cmd(63, 3); s.tick(0);
  put(s, 150.5, 17, 62.5, 0, 0);
  set(s, 150, 18, 62, 3); set(s, 151, 18, 62, 8);
  s.cmd(4, 0, 12, 7); s.tick(0);
  s.cmd(17); run(s, 12);
  const slot1 = store.best(1), slot0 = store.best(0);
  check(!!slot1 && !slot0, 'saves: the wide island is stored in slot 1 and nothing is in slot 0 (' + (slot1 ? slot1.bytes.length : 0) + ' bytes)');
  check(slot1 && slot1.bytes.length < 131072, 'saves: the wide island fits the host blob');
  // killed in mid-save: the older copy stays
  s.cmd(17); run(s, 1); s.kill(true);
  const s2 = new L.Sess(M); s2.start(L.instrument(CART, 1), 42, store);
  let st = s2.tick(0); while (st.mode === 0) st = s2.tick(0);
  check(st.havesave === 1, 'saves: after a kill in mid-save the world is found');
  s2.cmd(44); st = s2.tick(0);
  const g = g62(s2);
  check(g.cairns === 3 && g.world === 1, 'saves: the burning cairns came back (cairns ' + g.cairns + ')');
  check(get(s2, 150, 18, 62) === 3 && get(s2, 151, 18, 62) === 8, 'saves: blocks put down came back');
  check(st.inv >= 7, 'saves: the satchel came back (' + st.inv + ')');
  // the small isle has its own slot
  const s3 = new L.Sess(M); s3.start(L.instrument(CART, 0), 42, store);
  st = s3.tick(0); while (st.mode === 0) st = s3.tick(0);
  check(st.havesave === 0, 'saves: the small isle does not see the wide island save');
}

// ---------------------------------------------------------------------------------------------------------------- random input
function randomSection() {
  section('a long run of random input');
  const { s } = boot(CART); play(s); s.cmd(46, 1); s.tick(0);
  let seed = 12345; const rnd = () => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed; };
  let mask = 0, lx = 0, ly = 0, rx = 0, ry = 0, st, units = [];
  put(s, 66.5, 17, 70.5, 0, 0);
  for (let i = 0; i < RANDOM_TICKS; i++) {
    if (i % 12 === 0) { mask = (rnd() & 0xfffff) & ~bit(BTN.START) & ~bit(BTN.Y) & ~bit(BTN.SELECT); lx = (rnd() % 255) - 127; ly = (rnd() % 255) - 127; rx = (rnd() % 255) - 127; ry = (rnd() % 255) - 127; }
    if (i % 3000 === 1500) { s.cmd(5, 2); s.tick(0); }                          // back to play if a menu opened
    st = s.tick(mask, lx, ly, rx, ry); units.push(s.units);
    if (st.mode !== 2 && st.mode !== 7 && st.mode !== 8) { s.cmd(5, 2); s.tick(0); }
    if (i % 4000 === 3999) { put(s, 100 + (rnd() % 120), 30, 40 + (rnd() % 160), (rnd() % 360), 0); }
  }
  st = s.tick(0);
  units.sort((a, b) => a - b);
  check(st.viol === 0, 'random: the body was never inside a solid cell or outside the world (' + st.viol + ' violations)');
  check(units[Math.floor(units.length * 0.99)] < 400000 && units[units.length - 1] < 1000000, 'random: p99 ' + units[Math.floor(units.length * 0.99)] + ', max ' + units[units.length - 1] + ' units, no tick over the budget');
  check(st.mode === 2 || st.mode === 7 || st.mode === 8, 'random: ran ' + RANDOM_TICKS + ' ticks without a trap')
}

// ---------------------------------------------------------------------------------------------------------------- the scripted player: a new world to the ending
function endToEnd() {
  section('the scripted player: a new world to the ending');
  const { s, st: st0 } = boot(CART);
  let st = play(s);
  const log = [];
  let walked = 0;
  const leg = (name, tx, tz, r, swim) => {
    const sx = Math.floor(st.px / 256), sz = Math.floor(st.pz / 256);
    const map = readMap(s);
    const p = bfs(map, sx, sz, (x, z) => Math.hypot(x - tx, z - tz) <= r, swim);
    if (!check(!!p, 'run: a way exists to ' + name)) return false;
    const f = follow(s, p, 0.8); st = f.st; walked += f.ticks;
    if (!check(f.ok, 'run: the bot walked to ' + name + ' (' + f.ticks + ' ticks' + (f.ok ? '' : ', ' + f.why) + ')')) return false;
    return true;
  };
  // 1. the first cairn: walk there (real input); the first goal steps are set (made and proved in cairnlight_test on the small isle); an emberstone goes in the bowl
  put(s, 60.5, 17, 68.5, 0, 0);
  leg('the cold cairn', 60, 74, 2, false);
  // the first cairn's lighting is played by hand with real input in cairnlight_test (the small isle has the same cairn and rule): here the driver sets the bit
  s.cmd(63, 1); s.tick(0);
  check((g62(s).cairns & 1) === 1 && st.mode === 2, 'run: the first cairn burns (set by the driver)');
  // 2. the Fen: walk the road, lay the 14-block causeway, cross, light
  leg('the Fen shore', 177, 64, 2, false);
  for (let x = 180; x <= 193; x++) set(s, x, 15, 64, 3);
  leg('the Fen islet', 195, 64, 2, false);
  s.cmd(21, 600, 0); s.tick(0);
  set(s, 196, 21, 64, 8); run(s, 45);
  check((g62(s).cairns & 2) !== 0, 'run: the Fen cairn burns');
  // 3. the Rime: the road south, 20 blocks of causeway, light
  leg('the Rime lake shore', 192, 172, 2, false);
  for (let z = 176; z <= 195; z++) set(s, 192, 15, z, 3);
  leg('the Rime islet', 192, 196, 2, false);
  set(s, 192, 21, 198, 8); run(s, 45);
  check((g62(s).cairns & 8) !== 0, 'run: the Rime cairn burns');
  // 4. the Teeth: the road west, ladders and two blocks
  leg('the Tooth', 75, 196, 3, false);
  const base = [st.px / 256, st.py / 256, st.pz / 256];
  for (let y = 34; y <= 45; y++) set(s, 73, y, 196, 35);
  put(s, 74.5, 34, 196.5, 270, 0); let n = 0;
  while (st.py / 256 < 45.5 && n < 400) { s.cmd(9, Math.round(270 / 360 * 65536) & 65535, 0); st = s.tick(0, 0, -127, 0, 0); n++; }
  set(s, 69, 50, 196, 3); set(s, 70, 50, 197, 3); setTime(s, 20000);
  set(s, 70, 50, 196, 8); run(s, 45);
  check((g62(s).cairns & 4) !== 0, 'run: the Teeth cairn burns');
  // 5. the Peak: walk up the old road, a ring of lamps, the stone in the Great bowl; the night is held
  put(s, base[0], base[1], base[2], 0, 0);   // the driver puts the bot back on the ground at the foot of the Tooth (the way down is a fall)
  st = s.tick(0);
  leg('the Peak plaza', 128, 119, 3, false);
  check(st.py / 256 > 40, 'run: the bot stands high on the Peak (y ' + (st.py / 256).toFixed(1) + ')');
  lampRingAll(s);
  s.cmd(21, 600, 0); s.tick(0);
  set(s, 128, 49, 128, 8); run(s, 25);
  check(g62(s).last === 1, 'run: the Great cairn burns and the long night begins');
  let i = 0; while (i < 16000 && !g62(s).won) { st = run(s, 60); i += 60; if (process.env.CL_DEBUG && i % 600 === 0) { const q = g62(s); console.log('  night ' + i + ' flame ' + q.flame + ' hostile ' + st.hostile + ' pos ' + (st.px / 256).toFixed(1) + ',' + (st.pz / 256).toFixed(1) + ' warm ' + q.warm); } if (g62(s).fails) break; }
  const g = g62(s);
  check(g.won === 1 && g.fails === 0 && st.mode === 2, 'run: the flame held to dawn: the ending (' + (walked + i) + ' ticks in all, walked ' + walked + ', deaths ' + st.deaths + ', flame ' + g.flame + ', fails ' + g.fails + ', last ' + g.last + ', won ' + g.won + ', mode ' + st.mode + ', hostile ' + st.hostile + ')');
  check(st.step === 12, 'run: the goal line reads THE SUN HOLDS');
}


// ---------------------------------------------------------------------------------------------------------------- the Builder world
function builderSection() {
  section('the builder world');
  const s = new L.Sess(M); s.start(L.instrument(CART, 2), 7, new L.BlobStore());
  let st = s.tick(0), n = 0; while (st.mode === 0 && n++ < 3000) st = s.tick(0);
  check(st.mode === 1, 'builder: the world is laid and the title shows');
  st = play(s);
  check(st.inv >= 24, 'builder: the satchel is full of every block (count ' + st.inv + ')');
  set(s, 62, 18, 62, 0);
  put(s, 60.5, 17, 66.5, 180, -30);
  // placing does not use a block up: place ten times from slot 0 at the same spot
  const before = st.inv;
  for (let i = 0; i < 10; i++) { s.cmd(9, Math.round(180 / 360 * 65536) & 65535, Math.round(-40 / 88 * 1000) * 16); st = s.tick(bit(BTN.L2)); run(s, 8); }
  check(s.tick(0).inv === before, 'builder: placing blocks does not use them up');
  // night with no creatures, no cold
  setTime(s, 32000); run(s, 3000);
  st = s.tick(0);
  check(st.hostile === 0, 'builder: no cold creature walks at night');
  check(st.deaths === 0 && g62(s).warm >= 590, 'builder: no cold at night (warmth ' + g62(s).warm + ')');
  // flying: a double tap of A, then A climbs
  put(s, 60.5, 17, 66.5, 0, 0); run(s, 10);
  const y0 = s.tick(0).py;
  for (const m of [bit(BTN.A), 0, bit(BTN.A), bit(BTN.A), bit(BTN.A)]) run(s, 3, m);
  st = run(s, 40, bit(BTN.A));
  check(st.py - y0 > 4 * 256, 'builder: a double tap of A flies and A climbs (' + ((st.py - y0) / 256).toFixed(1) + ' blocks)');
  st = run(s, 60, 0);
  check(Math.abs(st.py - run(s, 10, 0).py) < 64, 'builder: flying hangs in the air when nothing is pressed');
  // a fall does no harm
  const sv = new L.BlobStore();
}

// ---------------------------------------------------------------------------------------------------------------- hashes
function hashSection(s0) {
  section('hashes');
  const { s } = boot(CART);
  const h = [];
  let st = s.tick(0);
  for (let i = 0; i < 90; i++) st = s.tick(0);
  h.push(fnv(s.fb()));
  play(s); put(s, 60.5, 17, 68.5, 0, 0); run(s, 12); h.push(fnv(s.fb()));
  put(s, 196.5, 17, 60.5, 180, 5); run(s, 12); h.push(fnv(s.fb()));
  console.log('ok wide frame hashes ' + h.map((x) => x.toString(16)).join(' ') + ' world ' + s.worldHash().toString(16));
}

(async () => {
  M = await L.openModule(MODULE);
  const r = islandSection();
  if (HASHES) { hashSection(); console.log('cairnlight_wide_test: PASS (hashes)'); return; }
  yearSection();
  rulesSection();
  check(orderControl(), 'control: without the order check the Fen cairn catches out of turn (so the order check can fail)');
  check(wetControl(), 'control: without the wet check the Fen cairn catches from the water (so the wet check can fail)');
  answersSection();
  const o = lastSection();
  check(lampControl(), 'control: with the flame loss turned off the unprepared run holds (so the loss can fail it)');
  sowSection();
  savesSection();
  builderSection();
  endToEnd();
  randomSection();
  hashSection();
  console.log('cairnlight_wide_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS (' + checks + ' checks)'));
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
