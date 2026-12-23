#!/usr/bin/env node
// make_cairnlight_bench_carts.cjs [REPO] OUT_DIR
// Writes the CAIRNLIGHT carts of the handheld test: the bundled game with its view distance and light setting fixed and a small driver that starts
// the world by itself and then either walks a circle (or stands and turns) at a place, or flies a tour of the whole island. No cart code is changed
// besides three default values; the driver is appended in memory. Names: cl_<scene>_v<24|40|56>_<full|plain>.ember and cl_tour_<time>_v..._<..>.ember.
// Scenes (the same places are in console/tests/cairnlight_gpu_scenes.cjs as b_<scene>, for picture pairs):
//   day        the cairn's meadow at noon, a circle of 11 blocks               night   the same at night with 48 lamps set in a ring
//   dusk       the same with the sun low (long shadows, the glow of dusk)       forest  dense trees, a circle of 6 blocks
//   cave       the small isle's cave with its emberstone, standing, turning      steep   the foot of the highest hill, standing, turning
//   lake       the west beach looking out over the sea, standing, turning to and fro (a view full of water, for the water's cost)
//   stand, standdig, nightstand   the meadow with nobody walking: looking level by day, looking down by day (the hand's own cost), at night with the lamp ring (the three the hand test uses)
//   reeds, mixed, reedsnight, tufts   the day (or night) meadow of 'day' with a field of plants over 30 x 30 blocks, half of the cells: all reeds, or the five kinds (the cost of the cross blocks)
// Views 24, 40 and 56 and the light settings FULL and PLAIN for day and night; the other scenes at view 40 FULL (and forest and steep also at 56).
// The tour carts walk from place to place over the wide island (14 legs of 5 seconds), at walking height, turning. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv.length > 3 ? process.argv[2] : '.');
const OUT = path.resolve(process.argv[process.argv.length - 1]);
const src = fs.readFileSync(path.join(REPO, 'console', 'carts', 'cairnlight.ember'), 'utf8');
const HEAD = '@on_tick\nfn tick() {';
if (src.split(HEAD).length !== 2) throw new Error('cannot find the cart tick');

// time: the game clock (43200 a day: noon 9000, dusk 25200 to 28800, night 28800 to 39600)
const SCENES = {
  day: { world: 1, cx: 60, cz: 70, r: 11, time: 9000 },
  night: { world: 1, cx: 60, cz: 70, r: 11, time: 31000, lamps: true },
  dusk: { world: 1, cx: 60, cz: 70, r: 11, time: 26500 },
  forest: { world: 1, cx: 108, cz: 92, r: 6, time: 9000 },
  cave: { world: 0, cx: 106, cz: 84, r: 0, y: 17, time: 9000 },
  steep: { world: 1, cx: 76, cz: 172, r: 0, time: 9000 },
  lake: { world: 1, cx: 19, cz: 46, r: 0, time: 9000, sway: 270, pitch: -12, up: 2 },
  reeds: { world: 1, cx: 60, cz: 70, r: 11, time: 9000, plants: 'reeds' },
  mixed: { world: 1, cx: 60, cz: 70, r: 11, time: 9000, plants: 'mixed' },
  reedsfar: { world: 1, cx: 60, cz: 36, r: 0, time: 9000, sway: 0, pitch: -6, plants: 'reeds' },
  tufts: { world: 1, cx: 60, cz: 70, r: 11, time: 9000, plants: 'tufts' },
  stand: { world: 1, cx: 60, cz: 70, r: 0, time: 9000, sway: 350, pitch: 0 },
  standdig: { world: 1, cx: 60, cz: 70, r: 0, time: 9000, sway: 350, pitch: -40 },
  nightstand: { world: 1, cx: 60, cz: 70, r: 0, time: 31000, lamps: true, sway: 350, pitch: 0 },
  reedsnight: { world: 1, cx: 60, cz: 70, r: 11, time: 31000, lamps: true, plants: 'reeds' },
};
// the tour: where the legs go (x, z), the whole island by day
const TOUR = [[60, 70], [66, 60], [75, 76], [100, 100], [132, 84], [172, 64], [172, 110], [192, 172], [150, 190], [100, 188], [76, 172], [62, 128], [70, 72], [60, 70]];

const lampCode = `
fn bn_lamps() {
    for (let mut k: i64 = 0; k < 48; k += 1) {
        let a: i64 = (k * 4096) / 48;
        let r: i64 = 7 + (k % 3) * 4;
        let x: i64 = 60 + (isin(a) * r) / 16384;
        let z: i64 = 66 + (icos(a) * r) / 16384;
        let y: i64 = top_cell(x, z, 46) + 1;
        vox_set(x, y, z, B_LAMP);
    }
}`;
// a field of plants: one column of the 30 x 30 a tick, on the ground (not on water), about half of the cells
const plantCode = (kind) => `
fn bn_plants(c: i64) {
    let x: i64 = 46 + c;
    for (let mut z: i64 = 56; z < 86; z += 1) {
        let h: i64 = ((x * 73 + z * 151 + (x ^ z) * 31 + x * z) & 1023) % 100;
        let y: i64 = top_cell(x, z, 46) + 1;
        if (h < ${kind === 'tufts' ? 12 : 50} && vox_get(x, y, z) == 0 && vox_get(x, y - 1, z) != B_WATER) {
            vox_set(x, y, z, ${kind === 'mixed' ? '(h % 5 == 0 ? B_REEDS : (h % 5 == 1 ? B_SPROUT : (h % 5 == 2 ? B_ASHROOT : (h % 5 == 3 ? B_CELLARCAP : B_RIMEKALE))))' : 'B_REEDS'});
        }
    }
}`;
const head = (sp) => `
global bn_t: i64 = 0;
global bn_play: i64 = 0;
${sp.lamps ? lampCode : ''}${sp.plants ? plantCode(sp.plants) : ''}
@on_tick
fn tick() {
    bn_t += 1;
    if (g_mode == M_TITLE && bn_t > 30) {
        if (g_world != ${sp.world}) { g_world = ${sp.world}; g_new = 0; g_mode = M_LOAD; g_gen = 0; g_lt = 0; g_mt = 0; g_music = 0 - 1; g_have_save = 0; return; }
        start_play(); g_time = ${sp.time}; bn_play = 0;
    }
    cl_inner_bench();
    if (g_mode == M_PLAY) {
        bn_play += 1;
        ${sp.lamps ? 'if (bn_play == 2) { bn_lamps(); }' : ''}
        ${sp.plants ? 'if (bn_play >= 3 && bn_play < 33) { bn_plants(bn_play - 3); }' : ''}
        g_vy = 0; g_lag = 0; g_ground = 0;
`;
const place = (sp) => `
        // ${sp.r > 0 ? 'a walk: a circle of ' + sp.r + ' blocks, 40 seconds a turn, looking round as a player would' : 'standing still and turning, 40 seconds a turn'}
        let a: i64 = (bn_play * 100) & 4095;
        let x: i64 = ${sp.cx} + (isin(a) * ${sp.r}) / 16384;
        let z: i64 = ${sp.cz} + (icos(a) * ${sp.r}) / 16384;
        g_px = x * 256 + 128; g_pz = z * 256 + 128; g_py = ${sp.y !== undefined ? sp.y * 256 : '(top_cell(x, z, 46) + 1' + (sp.up ? ' + ' + sp.up : '') + ') * 256'};
        ${sp.sway ? 'g_yaw16 = (((' + Math.round(sp.sway * 4096 / 360) + ' + (isin(bn_play * 9) * 560) / 16384) & 4095) * 16); g_pitch16 = ' + Math.round(sp.pitch * 1000 / 88) * 16 + ';' : 'g_yaw16 = ((a + 1024 + isin(bn_play * 7) / 40) & 4095) * 16; g_pitch16 = 0;'}
    }
}
`;
const tour = () => {
  const n = TOUR.length - 1;
  const legs = TOUR.slice(0, n).map((p, i) => `if (leg == ${i}) { x0 = ${p[0]}; z0 = ${p[1]}; x1 = ${TOUR[i + 1][0]}; z1 = ${TOUR[i + 1][1]}; }`).join('\n        ');
  return `
        let leg: i64 = (bn_play / 300) % ${n};
        let f: i64 = bn_play % 300;
        let mut x0: i64 = 0; let mut z0: i64 = 0; let mut x1: i64 = 0; let mut z1: i64 = 0;
        ${legs}
        let x: i64 = x0 + ((x1 - x0) * f) / 300;
        let z: i64 = z0 + ((z1 - z0) * f) / 300;
        g_px = x * 256 + 128; g_pz = z * 256 + 128; g_py = (top_cell(x, z, 46) + 1) * 256;
        let a: i64 = (bn_play * 60) & 4095;
        g_yaw16 = ((a + 1024 + isin(bn_play * 7) / 40) & 4095) * 16; g_pitch16 = 0;
    }
}
`;
};

fs.mkdirSync(OUT, { recursive: true });
const made = [];
const make = (name, sp, view, light, body) => {
  let s = src;
  const rep = (a, b) => { if (!s.includes(a)) throw new Error('missing ' + a); s = s.replace(a, b); };
  rep('global g_set_view: i64 = 1;', 'global g_set_view: i64 = ' + view + ';');
  rep('global g_set_hints: i64 = 1;', 'global g_set_hints: i64 = 0;');
  rep('global g_set_light: i64 = 0;', 'global g_set_light: i64 = ' + light + ';');
  rep(HEAD, 'fn cl_inner_bench() {');
  s += head(sp) + body;
  const file = 'cl_' + name + '_v' + [24, 40, 56][view] + '_' + (light ? 'plain' : 'full') + '.ember';
  fs.writeFileSync(path.join(OUT, file), s);
  made.push(file);
};
for (const [name, sp] of Object.entries(SCENES)) {
  const grid = name === 'day' || name === 'night';
  if (sp.plants) { make(name, sp, 1, 0, place(sp)); continue; }
  for (const view of grid ? [0, 1, 2] : (name === 'forest' || name === 'steep' ? [1, 2] : [1])) {
    for (const light of grid || name === 'lake' ? [0, 1] : [0]) make(name, sp, view, light, place(sp));
  }
}
for (const [name, time, lamps] of [['day', 9000, false], ['dusk', 26500, false], ['night', 31000, true]]) {
  for (const view of name === 'day' ? [0, 1, 2] : [1]) make('tour_' + name, { world: 1, time, lamps }, view, 0, tour());
}
console.log(made.length + ' carts in ' + OUT);
