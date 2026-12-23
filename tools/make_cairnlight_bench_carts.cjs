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
console.log(made.length + ' carts in ' + OUT);
