#!/usr/bin/env node
// cairnlight_water_life_test.cjs <REPO> <module.js>
// What lives on the water (gpu_water.ember and long_drift.ember), each claim with the control that must fail:
//   drift    in a river the pattern of the waves goes the way the river runs, whichever that is, about a block a second; control: the same water with no river in it does not
//   still    where the river does not run the picture is the still water's to the pixel, so a lake at its mouth has no seam; control: a river that runs a little there
//   bed      a leaf that follows the run from the middle of a river stays on the water for 300 blocks, over two lands; control: the run turned by half a radian
//   same     the run of a place hangs on the place alone: asked in any order, from anywhere, the same; control: a run that trusts what was asked before
//   rings    one on dry land makes none, whoever comes into the water one, whoever stands still in it none, whoever wades some, what falls in one; they end; control: a game that takes land for water
//   sleet    its rings come with the sleet and not under a roof, and lie on no lattice; control: drops in the middle of the cells of one net
//   wake     behind the bow on both sides and nowhere else; control: none while the boat lies still
//   boat     a boat that nobody rows goes with the river, slowly, the same with a graphics chip and without one, and stays on water it can float on; control: the game before
// ASCII only. Prints "cairnlight_water_life_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const ONLY = process.env.ONLY ? process.env.ONLY.split(',') : null;      // for development: ONLY=drift,bed
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); return !!c; };
const REAL = process.env.CART_FILE ? fs.readFileSync(process.env.CART_FILE, 'utf8') : L.cartSource(REPO);
function edit(src, from, to) { if (src.split(from).length !== 2) throw new Error('text not found exactly once: ' + from); return src.replace(from, () => to); }

// ---- the waves alone, from straight above: 0.125 blocks a pixel ----
const mini = (waves, pre, call) => `global gl_wind: f32 = 1.0; global gl_swell: f32 = 0.0; global g_n: i64 = 0;
${waves}
@shader
fn map(x: f32, y: f32) -> i64 { let w: Wave = ${call || 'water_waves(x * 0.125 + 300.0, y * 0.125 + 40.0, vec3(0.5, 0.0 - 0.7, 0.5), 6.0)'}; return lit(w.crest > 1.5 ? 2 : 1, clamp(w.tone * 70.0 + 20.0, 0.0, 100.0) as i64); }
@on_tick
fn tick() { g_n += 1; ${pre || ''} cls(0); shade(map); }
`;
const WAVES = L.waterWaves(REAL);
const fill = (b) => `gl_rv = 1; for (let mut i: i64 = 0; i < 256; i += 1) { gl_wat[i] = ${b} as u8; }`;
const runs = (x, z) => (Math.round(x * 7) + 8) | ((Math.round(z * 7) + 8) << 4);
async function maps(src, ticks) {
  const M = await L.openModule(MODULE), s = new L.Sess(M), out = [];
  s.start(src);
  for (let t = 1; t <= Math.max(...ticks); t++) { M._ec_tick_ex(0, 0, 0, 0, 0); if (ticks.includes(t)) out.push({ lp: L.peekBytes(M, '_ec_light_plane', 23040), fb: L.peekBytes(M, '_ec_framebuffer', 23040) }); }
  return out;
}
const differ = (a, b) => { let n = 0; for (let i = 0; i < 23040; i++) if (a.lp[i] !== b.lp[i] || a.fb[i] !== b.fb[i]) n++; return n; };
// the way (in pixels) by which picture b lies best on picture a
function shift(a, b, R) {
  let ma = 0, mb = 0, best = [-9, 0, 0]; for (let i = 0; i < 23040; i++) { ma += a[i] / 23040; mb += b[i] / 23040; }
  for (let dy = -R; dy <= R; dy++) for (let dx = -R; dx <= R; dx++) {
    let s = 0, va = 0, vb = 0; for (let y = R; y < 144 - R; y += 3) for (let x = R; x < 160 - R; x += 3) { const p = a[y * 160 + x] - ma, q = b[(y + dy) * 160 + x + dx] - mb; s += p * q; va += p * p; vb += q * q; }
    const c = s / Math.sqrt(va * vb + 1e-9); if (c > best[0]) best = [c, dx, dy];
  }
  return best;
}
async function moves(src) {      // blocks a second, the middle of five looks over 24 ticks
  const t = []; for (let k = 0; k < 5; k++) t.push(200 + k * 47, 224 + k * 47);
  const f = await maps(src, t), xs = [], zs = [];
  for (let k = 0; k < 5; k++) { const r = shift(f[2 * k].lp, f[2 * k + 1].lp, 12); xs.push(r[1] * 0.3125); zs.push(r[2] * 0.3125); }
  const mid = (v) => v.sort((a, b) => a - b)[2];
  return [mid(xs), mid(zs)];
}

// ---- the game, played by a small driver of its own ----
function game(src, o) {
  let t = edit(src, '@on_tick\nfn tick() {', 'fn wl_inner() {');
  t = t.replace(/global g_world: i64 = \d;/, 'global g_world: i64 = 3;'); t = edit(t, 'global gl_force: i64 = 0;', 'global gl_force: i64 = ' + (o.chip === false ? 0 : 1) + ';');
  const seed = /g_ll_seed = 1 \+ \(\(hash\([^;]*;/; if (!seed.test(t)) throw new Error('seed'); t = t.replace(seed, 'g_ll_seed = ' + (o.land || 77) + ';');
  const at = Object.entries(o.at || {}).map(([k, c]) => `    if (wl_n == ${k}) { ${c} }`).join('\n');
  return t + `
global wl_n: i64 = 0; global wl_on: i64 = 0; global wl_x: i64 = 0; global wl_z: i64 = 0;
fn wl_put(x: i64, y: i64, z: i64) { g_px = x * 256 + 128; g_py = y * 256; g_pz = z * 256 + 128; g_vy = 0; g_vx = 0; g_vz = 0; g_lag = 0; player_place(); }
// the first river south of home: (wl_x, wl_z) is its first column of water, seen from the north
fn wl_river() { wl_x = march_x(0, 0) + 30; for (let mut z: i64 = march_z(0, 0) + 30; z < march_z(0, 0) + 330; z += 1) { if (ll_ground(wl_x, z) <= LL_SEA) { wl_z = z; return; } } }
${o.fns || ''}
@on_tick
fn tick() {
    if (wl_on == 0 && g_mode == M_TITLE && g_mt > 2) { wl_on = 1; start_play(); trace("GO"); }
    if (wl_on != 0) {
        g_time = g_t0 + 11000 + wl_n; g_diff = 0; g_warm = 600; g_set_hints = 0; g_cr_next = g_time + 99999; g_cr_next2 = g_time + 99999; creatures_clear(false);
${at}
        ${o.every || ''}
        wl_n += 1;
    }
    wl_inner();
}
`;
}
async function play(src, o) {
  const M = await L.openModule(MODULE), s = new L.Sess(M), out = [];
  s.start(game(src, o), 1);
  let t = -1;
  for (let i = 0; i < 6000 + o.ticks && t < o.ticks; i++) {
    const rc = M._ec_tick_ex(o.mask && t >= 0 ? o.mask(t) : 0, 0, 0, 0, 0); if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    const text = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()); M._ec_log_clear();
    for (const l of text.split('\n')) { if (l === 'GO') t = 0; else if (/^-?\d+$/.test(l)) out.push(+l); }
    if (t >= 0) t++;
  }
  if (t < o.ticks) throw new Error('the game did not begin');
  return out;
}

const SECTIONS = {
  async drift() {
    for (const [x, z] of [[1, 0], [-1, 0], [0, 1], [0, -1], [-0.7, -0.7]]) {
      const m = await moves(mini(WAVES, fill(runs(x, z)))), l = Math.hypot(...m), along = m[0] * x + m[1] * z;
      check(along > 0.6 && along < 1.6 && along > 0.9 * l, 'drift: a river that runs (' + x + ', ' + z + ') carries its waves (' + m.map((v) => v.toFixed(2)) + ') blocks a second');
    }
    const m = await moves(mini(WAVES, fill(136)));
    check(!(-m[0] > 0.6), 'control: still water does not go against the wind (' + m.map((v) => v.toFixed(2)) + ')');
  },
  async still() {
    const t = [3, 77, 300], a = await maps(mini(WAVES, ''), t), b = await maps(mini(WAVES, fill(136)), t), c = await maps(mini(WAVES, fill(137)), t);
    check(a.every((f, i) => differ(f, b[i]) === 0), 'still: where the river does not run the picture is the still water\'s (' + a.map((f, i) => differ(f, b[i])) + ' pixels)');
    check(!a.every((f, i) => differ(f, c[i]) === 0), 'control: a river that runs a little there is seen (' + a.map((f, i) => differ(f, c[i])) + ' pixels)');
  },
  async bed() {
    const leaf = (turn) => ({ ticks: 2600, fns: `
global lf_x: f32 = 0.0; global lf_z: f32 = 0.0; global lf_k: i64 = 0; global lf_s: i64 = 0; global lf_i: i64 = 0; global lf_ok: i64 = 0; global lf_bad: i64 = 0; global lf_n: i64 = 0;
fn lf_go() {          // a leaf is put in the middle of a river
    let x0: i64 = hash(lf_s, 5) % 4000 - 2000 + (lf_s % 3) * 30000; let z0: i64 = hash(lf_s, 9) % 4000 - 2000;
    for (let mut i: i64 = lf_i; i < lf_i + 40; i += 2) { ll_ground(x0 + i, z0); if (ll_q_n > 1 && ll_w_bd < 2 && ll_rb_r && ll_ground(x0 + i, z0) <= LL_SEA) { lf_x = (x0 + i) as f32 + 0.5; lf_z = z0 as f32 + 0.5; lf_k = 150; lf_i = 0; lf_s += 1; lf_n += 1; return; } }
    lf_i += 40; if (lf_i >= 400) { lf_i = 0; lf_s += 1; }
}
fn lf_step() {        // ... and goes two blocks with the run, ten times a tick
    for (let mut i: i64 = 0; i < 10 && lf_k > 0; i += 1) {
        let b: i64 = wr_run(floor(lf_x) as i64, floor(lf_z) as i64); let u: f32 = ((b & 15) - 8) as f32; let v: f32 = ((b >> 4) - 8) as f32; let l: f32 = sqrt(u * u + v * v);
        lf_k -= 1; if (l < 2.0) { lf_k = 0; return; }          // (the river ends here)
        lf_x += (u * cos(${turn}) - v * sin(${turn})) / l * 2.0; lf_z += (v * cos(${turn}) + u * sin(${turn})) / l * 2.0;
        if (ll_ground(floor(lf_x) as i64, floor(lf_z) as i64) <= LL_SEA + 1) { lf_ok += 1; } else { lf_bad += 1; }
    }
}`, every: 'if (lf_k > 0) { lf_step(); } else { lf_go(); } if (wl_n == 2590) { tracen(lf_n); tracen(lf_ok); tracen(lf_bad); }' });
    for (const land of [77, 4711]) { const r = await play(REAL, Object.assign(leaf('0.0'), { land })); check(r[0] > 40 && r[1] > 4000 && r[2] * 50 < r[1], 'bed: in land ' + land + ' ' + r[0] + ' leaves go ' + r[1] + ' steps of two blocks on water and ' + r[2] + ' on land'); }
    const c = await play(REAL, leaf('0.5')); check(!(c[2] * 50 < c[1]), 'control: with the run turned by half a radian they FAIL (' + c[1] + ' on water, ' + c[2] + ' on land)');
  },
  async same() {
    const ask = { ticks: 230, fns: `
global wa_a: i64[200]; global wa_bad: i64 = 0; global wa_some: i64 = 0;
fn wa_x(i: i64) -> i64 { return (hash(i, 3) % 900 - 450) * 8 + (i % 4) * 8000000; }
fn wa_z(i: i64) -> i64 { return (hash(i, 4) % 900 - 450) * 8 - (i % 4) * 8000000; }`,      // (two places a tick, then all of them backwards, each after a look at the ground somewhere else)
      every: `if (wl_n < 100) { for (let mut i: i64 = wl_n * 2; i < wl_n * 2 + 2; i += 1) { wa_a[i] = wr_run(wa_x(i), wa_z(i)); if (wa_a[i] != 136) { wa_some += 1; } } }
        else if (wl_n < 200) { for (let mut k: i64 = 0; k < 2; k += 1) { let i: i64 = (199 - wl_n) * 2 + k; ll_ground(wa_x(i) + 1000, wa_z(i) - 700); if (wr_run(wa_x(i), wa_z(i)) != wa_a[i]) { wa_bad += 1; } } }
        else if (wl_n == 200) { tracen(wa_some); tracen(wa_bad); }` };
    const r = await play(REAL, ask); check(r[0] > 15 && r[1] === 0, 'same: asked in another order, after other places, the run is the same (' + r[0] + ' of 200 places have a river, ' + r[1] + ' differ)');
    const c = await play(edit(REAL, 'll_gather(x, z); ll_w_at(x, z); let i = ll_w_i1;', 'll_w_at(x, z); let i = ll_w_i1;'), ask); check(!(c[1] === 0), 'control: a run that trusts what was asked before FAILS (' + c[1] + ' differ)');
  },
  async rings() {
    const walk = { ticks: 1300, at: { 0: 'wl_river();', 200: 'tracen(rg_n);', 330: 'tracen(rg_n);', 460: 'tracen(rg_n);', 600: 'tracen(rg_n);', 640: 'wl_put(wl_x, LL_SEA + 1, wl_z - 2);', 700: 'tracen(rg_n); drop_out(B_STONE, 1, wl_x, LL_SEA + 4, wl_z + 6);', 800: 'tracen(rg_n);',
      1290: 'let mut n: i64 = 0; for (let mut i: i64 = 0; i < 6; i += 1) { n += gl_wat[259 + i * 4] as i64; } tracen(n); tracen(frame() < gl_rg ? 1 : 0);' },
      every: 'if (wl_n < 200) { wl_put(wl_x, LL_SEA + 2, wl_z - 2); } else if (wl_n < 470) { if (wl_n == 210) { wl_put(wl_x, LL_SEA, wl_z); } } else if (wl_n < 600) { g_px = wl_x * 256 + (wl_n - 470) * 14; g_pz = wl_z * 256 + 128; g_py = LL_SEA * 256; player_place(); } else if (wl_n > 640) { g_it_hold[0] = 90; }' };
    const r = await play(REAL, walk);
    console.log('     rings so far on land, in the water, standing, wading, on land, after the fall; left at the end: ' + r);
    check(r[1] - r[0] >= 1 && r[1] - r[0] <= 3, 'rings: whoever comes into the water makes one (' + (r[1] - r[0]) + ')');
    check(r[2] - r[1] === 0, 'rings: whoever stands still in it makes none (' + (r[2] - r[1]) + ')');
    check(r[3] - r[2] >= 4 && r[3] - r[2] <= 8, 'rings: whoever wades makes them one after another (' + (r[3] - r[2]) + ' in two seconds)');
    check(r[5] - r[4] >= 1, 'rings: what falls in makes one (' + (r[5] - r[4]) + ')');
    check(r[6] === 0 && r[7] === 0, 'rings: they end (' + r[6] + ', ' + r[7] + ')');
    const dry = async (src) => (await play(src, { ticks: 300, at: { 0: 'wl_river();', 100: 'tracen(rg_n);', 290: 'tracen(rg_n);' }, every: 'wl_put(wl_x + ((wl_n / 8) % 6), LL_SEA + 2, wl_z - 2);' })).reduce((a, b) => b - a);
    const d = await dry(REAL), c = await dry(edit(REAL, 'let wet = is_water(vox_get(x >> 8, y, z >> 8)) &&', 'let wet = true &&'));
    check(d === 0, 'rings: whoever walks on dry land makes none (' + d + ')'); check(!(c === 0), 'control: a game that takes land for water FAILS (' + c + ')');
  },
  async sleet() {
    const r = await play(REAL, { ticks: 800, at: { 0: 'wl_river();', 190: 'tracen((gl_rain * 100.0) as i64);', 390: 'tracen((gl_rain * 100.0) as i64);', 590: 'tracen((gl_rain * 100.0) as i64);', 790: 'tracen((gl_rain * 100.0) as i64);' },
      every: 'wl_put(wl_x, LL_SEA + 2, wl_z - 2); g_sleet = wl_n >= 200 && wl_n < 600 ? 1 : 0; g_under = wl_n >= 400 ? 1 : 0;' });
    check(r.join() === '0,100,0,0', 'sleet: its rings come with it, and not for somebody under a roof (' + r + ')');
    // what the sleet alone draws, picture by picture; how well that lies on itself when it is moved by 4 to 40 pixels (half a block to five)
    const grid = async (w) => {
      const t = [100, 131, 177, 240], a = await maps(mini(w, 'gl_rain = 1.0;'), t), b = await maps(mini(w, ''), t); let sum = 0, px = 0;
      for (let k = 0; k < t.length; k++) {
        const f = new Float64Array(23040); let m = 0, v = 0; for (let i = 0; i < 23040; i++) { f[i] = Math.abs(a[k].lp[i] - b[k].lp[i]) > 2 ? 1 : 0; m += f[i] / 23040; px += f[i]; } for (const q of f) v += (q - m) * (q - m) / 23040;
        let best = 0; for (let dx = 0; dx <= 40; dx++) for (let dy = -40; dy <= 40; dy++) { if (dx * dx + dy * dy < 25) continue; let s = 0, n = 0; for (let y = Math.max(0, -dy); y < Math.min(144, 144 - dy); y += 2) for (let x = 0; x < 160 - dx; x += 2) { s += (f[y * 160 + x] - m) * (f[(y + dy) * 160 + x + dx] - m); n++; } best = Math.max(best, s / n / v); }
        sum += best / t.length;
      }
      return [sum, px / t.length];
    };
    const g = await grid(WAVES), c = await grid(edit(edit(edit(WAVES, '- gl_spot(i, n, j) * 0.4,', '- 0.2,'), '- gl_spot(j, n, i) * 0.4)', '- 0.2)'), ' + drops(x * 0.5 - z, z * 0.5 + x, t))', ')'));
    check(g[1] > 1000 && g[0] < 0.22, 'sleet: the rings lie on no lattice (' + g[0].toFixed(2) + ' at the best, 1 is the same; ' + Math.round(g[1]) + ' pixels a picture)');
    check(!(c[0] < 0.22), 'control: drops in the middle of the cells of one net FAIL (' + c[0].toFixed(2) + ')');
  },
  async wake() {
    // from above, the boat in the middle of the picture (pixel 80, 72), its bow up the picture (toward -z)
    const call = 'water_waves(x * 0.125 + 300.0, y * 0.125 + 40.0, vec3(x * 0.125 - 10.0, 0.0 - 0.7, y * 0.125 - 9.0), 1.0)';
    const t = [50, 90], a = await maps(mini(WAVES, 'gl_bw = 1.0; gl_bs = 0.0; gl_bc = 0.0 - 1.0;', call), t), b = await maps(mini(WAVES, '', call), t), z = await maps(mini(WAVES, 'gl_bw = 0.0;', call), t);
    const n = { ahead: 0, left: 0, right: 0, out: 0 };
    for (let k = 0; k < t.length; k++) for (let y = 0; y < 144; y++) for (let x = 0; x < 160; x++) {
      const i = y * 160 + x; if (a[k].lp[i] === b[k].lp[i] && a[k].fb[i] === b[k].fb[i]) continue;
      const side = (x - 80) * 0.125, back = (y - 72) * 0.125 + 1.4; if (back < 0) n.ahead++; else if (Math.abs(side) > 1.2 + back * 0.45) n.out++; else if (side < 0) n.left++; else n.right++;
    }
    check(n.left > 300 && n.right > 300 && n.ahead === 0 && n.out === 0, 'wake: behind the bow on both sides (' + n.left + ' and ' + n.right + ' pixels), none ahead of it (' + n.ahead + ') and none outside its arms (' + n.out + ')');
    check(!(differ(z[0], b[0]) > 0), 'control: none while the boat lies still (' + differ(z[0], b[0]) + ' pixels)');
  },
  async boat() {
    const idle = (chip) => ({ ticks: 2600, chip, at: { 0: 'wl_river();', 420: 'let id: i64 = bt_put(wl_x, LL_SEA + 1, wl_z + 6, 0); wl_put(wl_x, LL_SEA + 2, wl_z + 6); bo_board(id); tracen(id > 0 && bt_on ? 1 : 0);',
      430: 'tracen(bt_px); tracen(bt_pz);', 730: 'tracen(bt_px); tracen(bt_pz); let b: i64 = wr_run(bt_px >> 8, bt_pz >> 8); tracen((b & 15) - 8); tracen((b >> 4) - 8);',
      2590: 'tracen(bt_on && bt_okp(bt_px, bt_pz, LL_SEA + 1) ? 1 : 0); tracen(bt_px); tracen(bt_pz);' }, every: 'if (wl_n < 420) { wl_put(wl_x, LL_SEA + 2, wl_z - 2); }' });
    const r = await play(REAL, idle(true)), c = await play(REAL, idle(false));
    const way = (q) => { const x = (q[3] - q[1]) / 256, z = (q[4] - q[2]) / 256, l = Math.hypot(q[5], q[6]) || 1; return [Math.hypot(x, z), (x * q[5] + z * q[6]) / l]; };
    const w = way(r);
    check(r[0] === 1 && w[1] > 1 && w[1] < 3 && w[1] > 0.9 * w[0], 'boat: with nobody at the oars it goes ' + w[1].toFixed(2) + ' blocks down the river in five seconds');
    check(r[7] === 1, 'boat: half a minute later it still floats on water deep enough');
    check(r.join() === c.join(), 'boat: the same without a graphics chip');
    const o = way(await play(edit(REAL, 'if (id == B_WATER && bt_sp == 0)', 'if (false)'), idle(false))); check(!(o[1] > 1), 'control: the game before FAILS (' + o[1].toFixed(2) + ' blocks)');
  },
};
(async () => {
  for (const [n, f] of Object.entries(SECTIONS)) if (!ONLY || ONLY.includes(n)) await f();
  if (failures) { console.log('cairnlight_water_life_test: ' + failures + ' FAILED'); process.exit(1); }
  console.log('cairnlight_water_life_test: PASS');
})().catch((e) => { console.error(e); process.exit(1); });
