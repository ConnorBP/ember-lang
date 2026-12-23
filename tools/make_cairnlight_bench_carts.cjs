#!/usr/bin/env node
// make_cairnlight_bench_carts.cjs [REPO] OUT_DIR
// Writes the CAIRNLIGHT carts of the handheld test (romi_work gpu_device): the bundled game with its view distance and light setting fixed
// and a small driver that starts the wide island by itself and walks a circle round the cairn, turning, by day or by night with 48
// lamps set in a ring. No cart code is changed besides two default values; the driver is appended in memory. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv.length > 3 ? process.argv[2] : '.');
const OUT = path.resolve(process.argv[process.argv.length - 1]);
const src = fs.readFileSync(path.join(REPO, 'console', 'carts', 'cairnlight.ember'), 'utf8');
const HEAD = '@on_tick\nfn tick() {';
if (src.split(HEAD).length !== 2) throw new Error('cannot find the cart tick');
const driver = (night) => `
global bn_t: i64 = 0;
global bn_play: i64 = 0;
fn bn_lamps() {
    for (let mut k: i64 = 0; k < 48; k += 1) {
        let a: i64 = (k * 4096) / 48;
        let r: i64 = 7 + (k % 3) * 4;
        let x: i64 = 60 + (isin(a) * r) / 16384;
        let z: i64 = 66 + (icos(a) * r) / 16384;
        let y: i64 = top_cell(x, z, 46) + 1;
        vox_set(x, y, z, B_LAMP);
    }
}
@on_tick
fn tick() {
    bn_t += 1;
    if (g_mode == M_TITLE && bn_t > 30) { start_play(); g_time = ${night ? 31000 : 9000}; bn_play = 0; }
    cl_inner_bench();
    if (g_mode == M_PLAY) {
        bn_play += 1;
        ${night ? 'if (bn_play == 2) { bn_lamps(); }' : ''}
        // a walk: a circle of 11 blocks round the cairn's foot, 40 seconds a turn, looking round as a player would
        let a: i64 = (bn_play * 100) & 4095;
        let x: i64 = 60 + (isin(a) * 11) / 16384;
        let z: i64 = 70 + (icos(a) * 11) / 16384;
        g_px = x * 256 + 128; g_pz = z * 256 + 128; g_py = (top_cell(x, z, 46) + 1) * 256; g_vy = 0; g_lag = 0; g_ground = 0;
        g_yaw16 = ((a + 1024 + isin(bn_play * 7) / 40) & 4095) * 16; g_pitch16 = 0;
    }
}
`;
// the profiling cart: one walk, the shader's parts switched off one after another, 6 seconds each (gl_off bits, see gpu.ember); the first play second of the
// log is where the units drop; variant k is the k-th 6 seconds from there
// [gl_off, gl_half, gl_shadow, gl_sfar, g_set_light, gl_sn, gl_sstep, g_set_view]
const VARIANTS = [[1024, 0, 24, 999, 0, 0, 1.5, 1], [0, 2, 24, 999, 0, 0, 1.5, 1], [512, 0, 24, 999, 0, 0, 1.5, 1], [512, 0, 24, 999, 0, 0, 1.5, 0], [512 + 256 + 128, 0, 24, 999, 0, 0, 1.5, 1],
  [0, 0, 24, 999, 0, 8, 2.0, 1], [2 + 4, 0, 24, 999, 0, 8, 2.0, 1], [0, 0, 24, 999, 0, 8, 2.0, 0], [0, 0, 24, 999, 1, 8, 2.0, 1], [16 + 32, 0, 24, 999, 0, 8, 2.0, 1]];
const NIGHT_PICK = [0, 2, 5, 6, 8];
const profDriver = (night) => driver(night).replace('    cl_inner_bench();', `    cl_inner_bench();
    if (g_mode == M_PLAY) {
        let v: i64 = (bn_play / 300) % ${night ? NIGHT_PICK.length : VARIANTS.length};
        ${(night ? NIGHT_PICK.map((k) => VARIANTS[k]) : VARIANTS).map((q, i) => `if (v == ${i}) { gl_off = ${q[0]}; gl_half = ${q[1]}; gl_shadow = ${q[2]}.0f; gl_sfar = ${q[3]}.0f; g_set_light = ${q[4]}; gl_sn = ${q[5]}; gl_sstep = ${Number(q[6]).toFixed(1)}f; g_set_view = ${q[7]}; }`).join('\n        ')}
    }`);
fs.mkdirSync(OUT, { recursive: true });
const made = [];
for (const night of [false, true]) {
  for (const view of [0, 1, 2]) {
    for (const light of [0, 1]) {
      let s = src;
      const rep = (a, b) => { if (!s.includes(a)) throw new Error('missing ' + a); s = s.replace(a, b); };
      rep('global g_set_view: i64 = 1;', 'global g_set_view: i64 = ' + view + ';');
      rep('global g_set_hints: i64 = 1;', 'global g_set_hints: i64 = 0;');
      rep('global g_set_light: i64 = 0;', 'global g_set_light: i64 = ' + light + ';');
      rep(HEAD, 'fn cl_inner_bench() {');
      s += driver(night);
      const name = 'cl_' + (night ? 'night' : 'day') + '_v' + [24, 40, 56][view] + '_' + (light ? 'plain' : 'full') + '.ember';
      fs.writeFileSync(path.join(OUT, name), s);
      made.push(name);
    }
  }
}
for (const night of [false, true]) {
  let s = src;
  s = s.replace('global g_set_hints: i64 = 1;', 'global g_set_hints: i64 = 0;').replace(HEAD, 'fn cl_inner_bench() {') + profDriver(night);
  const name = 'prof_' + (night ? 'night' : 'day') + '.ember';
  fs.writeFileSync(path.join(OUT, name), s);
  made.push(name);
}
console.log(made.length + ' carts in ' + OUT);
