#!/usr/bin/env node
// make_ll_base_cart.cjs [--cart FILE] [--out FILE] [--base full|empty|belts|still|cords|pulled] [--do walk|save|away] [--hour N]
// Cairnlight's own text (the bundle console/carts/cairnlight.ember, or --cart) that plays by itself in a base near home: 100 crates, 60 lamps and 60 seedlings on a floor of 40 x 40 blocks
// (--base empty: the same floor with nothing on it), for a bench on the handheld (EMBER_POCKET_PERF=1) or a look at the units of a tick. Everything is set by the game's own functions, so a
// game from before the stores lay in the land fills its lists (15 crates, 32 lights) and only sets the blocks of the rest.
//   --base belts 32 lines of six and seven belts, each from a full crate through a spout to an empty one; --base still: the same with nothing in the crates, so the slats run and nothing rides
//   --base cords 12 nets of 40 cells with a pull, a plate, six lamps, a door and a lift each, all at rest; --base pulled: every two seconds all of them are pulled or let go, one a tick
//   --do walk   the player walks a round through the base and looks about (what a tick costs)
//   --do save   the same, with a stack moved into a crate and a save every 4 seconds (what a save costs)
//   --do away   every 9 seconds the player is set 300 blocks away or back (what it costs when a base falls asleep and wakes)
// ASCII only. It writes only --out.
'use strict';
const fs = require('fs');
const path = require('path');
const opt = { '--cart': path.join(__dirname, '..', 'console', 'carts', 'cairnlight.ember'), '--out': 'base.ember', '--base': 'full', '--do': 'walk', '--hour': '9000' };
const args = process.argv.slice(2);
for (let i = 0; i < args.length; i += 2) {
  if (!(args[i] in opt) || i + 1 >= args.length) { console.error('usage: make_ll_base_cart.cjs [--cart FILE] [--out FILE] [--base full|empty|belts|still|cords|pulled] [--do walk|save|away] [--hour N]'); process.exit(2); }
  opt[args[i]] = args[i + 1];
}
const kind = ['walk', 'save', 'away'].indexOf(opt['--do']);
if (kind < 0 || !['full', 'empty', 'belts', 'still', 'cords', 'pulled'].includes(opt['--base'])) { console.error('--base full, empty, belts, still, cords or pulled, --do walk, save or away'); process.exit(2); }
let src = require('../console/tests/cart_text.cjs').readCartFile(opt['--cart']);
const HEAD = '@on_tick\nfn tick() {';
if (src.split(HEAD).length !== 2) { console.error('the cart has not exactly one @on_tick tick()'); process.exit(1); }
const belts = opt['--base'] === 'belts' || opt['--base'] === 'still'; if (belts && !src.includes('fn wk_crate(')) { console.error('this game has no belts'); process.exit(1); }
const cords = opt['--base'] === 'cords' || opt['--base'] === 'pulled'; if (cords && !src.includes('fn cd_flood(')) { console.error('this game has no cords'); process.exit(1); }
const land = src.includes('fn st_sow(');          // are the stores things of the land in this game?
src = src.replace(HEAD, 'fn bs_inner() {').replace(/global g_world: i64 = \d;/, 'global g_world: i64 = 3;').replace('global g_set_hints: i64 = 1;', 'global g_set_hints: i64 = 0;');
src += `
global bs_n: i64 = 0; global bs_x: i64 = 0; global bs_y: i64 = 0; global bs_z: i64 = 0; global bs_far: i64 = 0;
fn bs_put(id: i64, x: i64, z: i64) {
    let ax: i64 = bs_x + x; let az: i64 = bs_z + z;
${land ? '    if (id == B_SPROUT) { st_sow(1, ax, bs_y, az); } else if (!place_ok(id, ax, bs_y, az)) { return; }\n' : ''}    vox_set(ax, bs_y, az, id);
    if (id != B_SPROUT) { on_placed(id, ax, bs_y, az); }
}
${belts ? `fn bs_line(k: i64) {
    let x: i64 = 2 + k / 16 * 19; let z: i64 = 4 + k % 16 * 2; let n: i64 = 6 + (k & 1);
    bs_put(B_CRATE, x, z); bs_put(B_SPOUT, x + 1, z); for (let mut i: i64 = 0; i < n; i += 1) { vox_set(bs_x + x + 2 + i, bs_y - 1, bs_z + z, B_BELT + 1); } bs_put(B_CRATE, x + 2 + n, z); wd_form(WD_BELTS);
    ${opt['--base'] === 'belts' ? 'let e: i64 = wk_crate(bs_x + x, bs_y, bs_z + z); for (let mut i: i64 = 0; i < 16 && e >= 0; i += 1) { cs_put(e, i % 3 == 0 ? I_BRONZE : (i % 3 == 1 ? B_WOOD : I_RESIN), STACK); }' : ''}
}
` : ''}${cords ? `fn bs_part(id: i64, x: i64, y: i64, z: i64) { let a: i64 = bs_x + x; let b: i64 = bs_y + y; let c: i64 = bs_z + z; if (place_ok(id, a, b, c)) { vox_set(a, b, c, id); cd_put(id, gd_key(a, b, c)); } }
fn bs_net(k: i64) {
    let z: i64 = 2 + k * 3; bs_part(B_PULL, 2, 0 - 1, z); for (let mut i: i64 = 0; i < 30; i += 1) { bs_part(B_CORD, 3 + i, 0 - 1, z); } for (let mut i: i64 = 0; i < 8; i += 1) { bs_part(B_CORD, 33, i - 1, z); }
    for (let mut i: i64 = 0; i < 6; i += 1) { bs_part(B_LAMP, 4 + i * 5, 0 - 1, z + 1); } bs_part(B_PLATE, 7, 0 - 1, z + 1); bs_part(B_DOOR, 12, 0, z); vox_set(bs_x + 34, bs_y - 1, bs_z + z, 0); bs_part(B_LIFT, 34, 0 - 1, z);
}
fn bs_pull(k: i64) { cd_use(vox_get(bs_x + 2, bs_y - 1, bs_z + 2 + k * 3), bs_x + 2, bs_y - 1, bs_z + 2 + k * 3); }
` : ''}fn bs_build(t: i64) {          // in steps, a few a tick
    if (t == 0) { bs_x = march_x(0, 0) + 24; bs_z = march_z(0, 0) + 24; bs_y = ll_ground(bs_x, bs_z); vox_box(at(bs_x, bs_y, bs_z), at(bs_x + 39, bs_y + 12, bs_z + 39), 0, 0 - 1); return; }
    if (t == 1) { vox_box(at(bs_x, bs_y - 3, bs_z), at(bs_x + 39, bs_y - 1, bs_z + 39), B_LOAM, 0 - 1); return; }
    ${belts ? 'if (t < 34) { bs_line(t - 2); }' : ''}${cords ? 'if (t < 14) { bs_net(t - 2); }' : ''}
    if (${opt['--base'] === 'full' ? 't > 47' : 'true'}) { return; }
    let k: i64 = t - 2;          // (0 to 45: three crates, two lamps and two seedlings a tick, as many as there are)
    for (let mut i: i64 = k * 3; i < k * 3 + 3 && i < 100; i += 1) { bs_put(B_CRATE, 1 + i % 38, 2 + i / 38 * 2); }
    for (let mut i: i64 = k * 2; i < k * 2 + 2 && i < 60; i += 1) { bs_put(B_LAMP, 1 + i * 2 % 38, 10 + i / 19 * 3); bs_put(B_SPROUT, 1 + i % 38, 26 + i / 38 * 2); }
}
@on_tick
fn tick() {
    if (g_mode == M_TITLE && g_mt > 2) { start_play(); g_time = g_t0 + ${+opt['--hour']}; }
    if (g_mode == M_PLAY) {
        if (bs_n < 60) { bs_build(bs_n); }
        g_warm = WARM_MAX; g_bank = BANK_MAX; g_diff = 0; g_sprint = 0;
        let t: i64 = max(bs_n - 60, 0); let a: i64 = (t * 5) & 4095;
        ${kind === 2 ? 'if (t % 540 == 539) { bs_far = 300 - bs_far; }' : ''}
        if (bs_n >= 60) { g_px = (bs_x + 19 + bs_far) * 256 + (isin(a) * 9) / 64; g_pz = (bs_z + 20) * 256 + (icos(a) * 9) / 64; g_py = (bs_far != 0 ? 58 : bs_y + 1) * 256; g_vy = 0; g_yaw16 = ((a + 1024) & 4095) * 16; g_pitch16 = 0 - 2600; player_place(); }
        ${kind === 1 ? 'if (t % 240 == 120) { g_inv_id[0] = B_BOARDS; g_inv_n[0] = 5; let c: i64 = crate_find(bs_x + 1 + t / 240 % 12, bs_y, bs_z + 2); if (c >= 0) { crate_swap_stack(c, t / 240 % 2 == 0 ? 0 : 0, true); } save_world(); }' : ''}
        ${opt['--base'] === 'pulled' ? 'if (t % 120 < 12) { bs_pull(t % 120); }' : ''}
        bs_n += 1;
    }
    bs_inner();
}
`;
fs.writeFileSync(opt['--out'], require('../console/tests/cart_text.cjs').fit(src));
console.log('wrote ' + opt['--out'] + ' (' + Buffer.byteLength(src) + ' bytes; the stores are ' + (land ? 'things of the land' : 'lists') + ')');
