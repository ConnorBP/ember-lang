#!/usr/bin/env node
// make_ll_tour_cart.cjs [--cart FILE] [--views FILE | --walk N | --ride S [--way X,Z]] [--out FILE] [--time T] [--hold N] [--wait N]
// Cairnlight's own text (the bundle console/carts/cairnlight.ember, or --cart) turned into a tour of the endless Long Land that draws only the world: no title, no creatures, no HUD.
// The picture is made by gl_draw, the very program `land` and `sea`, over the land of long_land.ember, in an endless world (g_world 3: the view of 480 blocks).
//   --walk N   a tour for the real program: after 300 ticks of loading the eye walks N / 256 blocks a tick in x and half of it in z, turning a little (the tours of plan_LONG_LAND 6.1)
//   --ride S   the same at S blocks a second (the rail carts' top speed is 10) straight along --way X,Z (1,0 when it is not given; 1,1 the diagonal), the eye at a cart's height, looking ahead, a little to and fro
//   --views F  views for a look-shot tool: one line each `name x z up yaw pitch time` (x, z in blocks from the world's origin, up in blocks over the ground, yaw in degrees,
//              pitch in degrees up, time of day in ticks); the names go to OUT.names
//   --game 1  the walk with what a real play adds (plan_LONG_LAND 6.6, measured first): 8 creatures round the eye, the HUD, 32 lamps and 24 shapes put down ahead of the eye
// With neither, the tour stands still at a fixed place (a program size check: `shader_pins_test --file OUT` prints the steps and bytes of the shaders).
// A test with its own copy of the lines appended here: console/tests/shader_endless_test.cpp (tour_cart).
'use strict';
const fs = require('fs');
const path = require('path');

const args = process.argv.slice(2);
const opt = { '--cart': path.join(__dirname, '..', 'console', 'carts', 'cairnlight.ember'), '--out': 'tour.ember', '--time': '9000', '--hold': '40', '--wait': '1100', '--walk': '', '--ride': '', '--way': '1,0', '--views': '', '--game': '0', '--x': '100005200', '--z': '-50002335' };
for (let i = 0; i < args.length; i += 2) {
  if (!(args[i] in opt) || i + 1 >= args.length) { console.error('usage: make_ll_tour_cart.cjs [--cart FILE] [--views FILE | --walk N] [--out FILE] [--time T] [--hold N] [--wait N] [--x N --z N]'); process.exit(2); }
  opt[args[i]] = args[i + 1];
}
let src = require('../console/tests/cart_text.cjs').readCartFile(opt['--cart']);
const HEAD = '@on_tick\nfn tick() {';
if (src.split(HEAD).length !== 2) { console.error('the cart has not exactly one @on_tick tick()'); process.exit(1); }
src = src.replace(HEAD, 'fn cl_inner_tick() {');
src = src.replace('global g_set_hints: i64 = 1;', 'global g_set_hints: i64 = 0;');   // (no hint boxes over the picture)
const common = `
global bn_t: i64 = 0; global bn_play: i64 = 0; global bn_x: i64 = 0; global bn_z: i64 = 0;
fn bn_begin() { ll_load_pictures(); ll_load_blocks(); g_world = 3; g_mode = M_PLAY; g_set_view = 2; vox_endless(1); }
fn bn_ground(x: i64, z: i64) -> i64 { return max(ll_ground(x >> 8, z >> 8), LL_SEA + 1); }
fn bn_draw(x: i64, z: i64, up: i64, yaw: i64, pitch: i64, tm: i64) {
    let y: i64 = bn_ground(x, z) * 256 + up;
    g_time = tm; g_px = x; g_py = y; g_pz = z; g_wet = 0; g_mprog = 0;
    view_setup(x, y + EYE, z, yaw, pitch, false); gl_mx = 0 - 1; gl_my = 0 - 1; gl_mz = 0 - 1;
    vox_mark(0 - 1, 0, 0); set_sky(); gl_draw();
}
`;
src += common;
if (opt['--views']) {
  const rows = fs.readFileSync(opt['--views'], 'utf8').split('\n').map((l) => l.split('#')[0].trim().split(/\s+/)).filter((v) => v.length >= 7);
  const ifs = rows.map((v, i) => `    if (k == ${i}) { x = ${Math.round(parseFloat(v[1]) * 256)}; z = ${Math.round(parseFloat(v[2]) * 256)}; up = ${Math.round(parseFloat(v[3]) * 256)}; yaw = ${Math.round(parseFloat(v[4]) * 4096 / 360) & 4095}; pitch = ${Math.round(parseFloat(v[5]) * 1000 / 88)}; tm = ${v[6]}; }`).join('\n');
  src += `
global bn_lx: i64 = 0; global bn_lz: i64 = 0; global bn_wait: i64 = ${opt['--wait']};
@on_tick
fn tick() {
    gl_force = 1; if (bn_t == 0) { bn_begin(); }
    bn_t += 1; let k: i64 = bn_play / ${opt['--hold']}; let f: i64 = bn_play % ${opt['--hold']};
    let mut x: i64 = 0; let mut z: i64 = 0; let mut up: i64 = 0; let mut yaw: i64 = 0; let mut pitch: i64 = 0; let mut tm: i64 = 9000;
${ifs}
    if (x != bn_lx || z != bn_lz) { bn_lx = x; bn_lz = z; bn_wait = ${opt['--wait']}; }
    bn_draw(x, z, up, yaw, pitch, tm);
    if (bn_wait > 0) { bn_wait -= 1; return; }
    color(k % 16); rect(159, 143, 1, 1); color(k / 16); rect(158, 143, 1, 1); color(f % 16); rect(157, 143, 1, 1); color(f / 16); rect(156, 143, 1, 1); color(9); rect(155, 143, 1, 1);
    bn_play += 1;
}
`;
  fs.writeFileSync(opt['--out'] + '.names', rows.map((v) => v[0]).join('\n') + '\n');
} else {
  const walk = opt['--walk'] || '0';
  const ride = Number(opt['--ride'] || 0), [wx, wz] = opt['--way'].split(',').map(Number), wl = Math.hypot(wx, wz) || 1;
  const rv = [wx, wz].map((v) => Math.round((ride * 65536 * v) / wl / 60));          // 1/65,536 block a tick
  const rideYaw = Math.round((Math.atan2(wx, wz) * 2048) / Math.PI) & 4095;
  src += `
@on_tick
fn tick() {
    gl_force = 1; if (bn_t == 0) { bn_begin(); bn_x = ${opt['--x']} * 256; bn_z = (${opt['--z']}) * 256; }
    bn_t += 1;
${ride ? `    if (bn_t > 300) { bn_play += 1; bn_x = ${opt['--x']} * 256 + ((bn_play * ${rv[0]}) >> 8); bn_z = (${opt['--z']}) * 256 + ((bn_play * ${rv[1]}) >> 8); }
    bn_draw(bn_x, bn_z, 0, ${rideYaw} + isin(bn_play * 5) / 60, 0 - 60 + isin(bn_play * 9) / 200, ${opt['--time']} + bn_play);` : `    if (bn_t > 300) { bn_play += 1; bn_x += ${walk}; bn_z += ${walk} / 2; }
    bn_draw(bn_x, bn_z, 0, 700 + isin(bn_play * 5) / 24, 0 - 60 + isin(bn_play * 9) / 200, ${opt['--time']});`}${opt['--game'] === '1' ? `
    bn_game();` : ''}
}
`;
  if (opt['--game'] === '1') {
    // lamps and shapes: one more every 10 ticks on the ground 6 to 40 blocks ahead of the eye (a player's own blocks, kept as changes); creatures: 8, moved with the eye; the HUD, as in play
    src += `
global bn_n: i64 = 0;
fn bn_game() {
    let ex: i64 = bn_x >> 8; let ez: i64 = bn_z >> 8;
    if (bn_t > 400 && bn_t % 10 == 0 && bn_n < 56) {
        let a: i64 = 6 + hash(bn_n, 3) % 34; let b: i64 = hash(bn_n, 5) % 17 - 8;
        let x: i64 = ex + a; let z: i64 = ez + a / 2 + b;
        let y: i64 = ll_ground(x, z);
        if (y > LL_SEA + 1) { vox_set(x, y, z, bn_n < 32 ? B_LAMP : (bn_n % 3 == 0 ? B_STAIRS_1 : (bn_n % 3 == 1 ? B_HALF : B_HALF_HIGH))); bn_n += 1; }
    }
    if (bn_t == 420) { for (let mut i: i64 = 0; i < 8; i += 1) { c_add(1 + i, ex + 6 + i * 3, ll_ground(ex + 6 + i * 3, ez + 4) * 256, ez + 4 + (i & 3)); } }
    creatures_draw();
    draw_play_hud();
}
`;
  }
}
fs.writeFileSync(opt['--out'], require('../console/tests/cart_text.cjs').fit(src));
console.log('wrote ' + opt['--out'] + ' (' + src.length + ' bytes)');
