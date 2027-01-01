#!/usr/bin/env node
// make_cairnlight_bench_carts.cjs [REPO] OUT_DIR
// Writes the CAIRNLIGHT carts of the handheld test: the bundled game with its view distance and light setting fixed and a small driver that starts
// the world by itself and then either walks a circle (or stands and turns) at a place, or flies a tour of the whole island. No cart code is changed
// besides three default values; the driver is appended in memory. Names: cl_<scene>_v<40|80|112>_<full|plain>.ember, cl_tour_<time>_v..._<..>.ember and cl_dig_<time>_v<..>.ember (the tour as a player digs along it, the clock held at that time of day).
// Scenes (the same places are in console/tests/cairnlight_gpu_scenes.cjs as b_<scene>, for picture pairs):
//   day        the cairn's meadow at noon, a circle of 11 blocks               night   the same at night with 48 lamps set in a ring
//   dusk       the same with the sun low (long shadows, the glow of dusk)       forest  dense trees, a circle of 6 blocks
//   cave       the small isle's cave with its emberstone, standing, turning      steep   the foot of the highest hill, standing, turning
//   under      the eye under the open sea, looking up (the surface seen from below)
//   lake       the west beach looking out over the sea, standing, turning to and fro (a view full of water, for the water's cost)
//   lakedusk   the open sea toward the low sun, a hundred blocks of it
//   stand, standdig, nightstand   the meadow with nobody walking: looking level by day, looking down by day (the hand's own cost), at night with the lamp ring (the three the hand test uses)
//   reeds, mixed, reedsnight, tufts   the day (or night) meadow of 'day' with a field of plants over 30 x 30 blocks, half of the cells: all reeds, or the five kinds (the cost of the cross blocks)
// Views 40, 80 and 112 (the view setting's three values) and the light settings FULL and PLAIN for day and night; the other scenes at view 40 FULL (and forest and steep also at 112).
// The tour carts walk from place to place over the wide island (14 legs of 5 seconds), at walking height, turning. The dig carts fly a tour at a steady speed and set or take away a block
// beside the player every third of a second (the changes the world's copy on the chip must take), with the clock held at day (9000), dusk (26500) or night (31000, 48 lamps). ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv.length > 3 ? process.argv[2] : '.');
const OUT = path.resolve(process.argv[process.argv.length - 1]);
let src = require('../console/tests/cart_text.cjs').readCart('cairnlight', REPO);
if (process.env.CAIRN_BENCH_LONG_WORLD) src += '\nconst W_LONG: i64 = ' + Number(process.env.CAIRN_BENCH_LONG_WORLD) + ';\n';          // to try the Long Land tours before the game has its world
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
  lakedusk: { world: 1, cx: 150, cz: 36, r: 0, y: 15, time: 26300, sway: 247, pitch: -6 },   // a hundred blocks of open sea toward the low sun: the sky's colours and the sun in the waves
  reeds: { world: 1, cx: 60, cz: 70, r: 11, time: 9000, plants: 'reeds' },
  mixed: { world: 1, cx: 60, cz: 70, r: 11, time: 9000, plants: 'mixed' },
  reedsfar: { world: 1, cx: 60, cz: 36, r: 0, time: 9000, sway: 0, pitch: -6, plants: 'reeds' },
  tufts: { world: 1, cx: 60, cz: 70, r: 11, time: 9000, plants: 'tufts' },
  stand: { world: 1, cx: 60, cz: 70, r: 0, time: 9000, sway: 350, pitch: 0 },
  standdig: { world: 1, cx: 60, cz: 70, r: 0, time: 9000, sway: 350, pitch: -40 },
  nightstand: { world: 1, cx: 60, cz: 70, r: 0, time: 31000, lamps: true, sway: 350, pitch: 0 },
  under: { world: 1, cx: 245, cz: 128, r: 0, y: 11, time: 9000, sway: 270, pitch: 30 },   // the eye under the open sea, looking up at the surface
  reedsnight: { world: 1, cx: 60, cz: 70, r: 11, time: 31000, lamps: true, plants: 'reeds' },
};
// the stills of the view sheet (names vs_<scene>_v<40|80|112>): a fixed place, direction and clock, nothing moves; render them with the real binary and --dump-window-ppm
const DAY_LEN = 43200;
const STILLS = {
  lookout: { world: 1, cx: 89, cz: 62, y: 30, yaw: 200, pitch: -4, time: 9000 },
  lake: { world: 1, cx: 75, cz: 76, yaw: 75, pitch: -3, time: 12000 },
  fen: { world: 1, cx: 172, cz: 64, yaw: 90, pitch: 3, time: 9000 },
  teeth: { world: 1, cx: 62, cz: 128, yaw: 0, pitch: 8, time: 9000 },
  teeth_dusk: { world: 1, cx: 62, cz: 128, yaw: 0, pitch: 8, time: 26500 },
  teeth_night: { world: 1, cx: 62, cz: 128, yaw: 0, pitch: 8, time: 33000 },
  lookout_dusk: { world: 1, cx: 89, cz: 62, y: 30, yaw: 200, pitch: -4, time: 26500 },
  lookout_night: { world: 1, cx: 89, cz: 62, y: 30, yaw: 200, pitch: -4, time: 33000 },
  frost: { world: 1, cx: 192, cz: 172, yaw: 0, pitch: 5, time: 8 * DAY_LEN + 9000 },
  ash: { world: 1, cx: 172, cz: 64, yaw: 90, pitch: 3, time: 4 * DAY_LEN + 9000 },
  dawn: { world: 1, cx: 62, cz: 128, yaw: 0, pitch: 8, time: 41000 },
  hill: { world: 1, cx: 76, cz: 160, yaw: 0, pitch: 12, time: 9000 },
  forest: { world: 1, cx: 114, cz: 98, yaw: 225, pitch: 3, time: 9000 },
  cave: { world: 0, cx: 106, cz: 84, y: 17, yaw: 90, pitch: 0, time: 9000 },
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
${sp.lamps ? lampCode : ''}${sp.plants ? plantCode(sp.plants) : ''}${sp.globals || ''}
@on_tick
fn tick() {
    bn_t += 1;
    if (g_mode == M_TITLE && bn_t > 30) {
        if (g_world != ${sp.world}) { g_world = ${sp.world}; g_new = 0; g_mode = M_LOAD; g_gen = 0; g_lt = 0; g_mt = 0; g_music = 0 - 1; g_have_save = 0; return; }
        start_play(); g_time = ${sp.time} + g_t0; bn_play = 0;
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
  const file = (name.startsWith('vs_') ? name : 'cl_' + name) + '_v' + [40, 80, 112][view] + '_' + (light ? 'plain' : 'full') + '.ember';
  fs.writeFileSync(path.join(OUT, file), require('../console/tests/cart_text.cjs').fit(s));
  made.push(file);
};
for (const [name, sp] of Object.entries(SCENES)) {
  const grid = name === 'day' || name === 'night';
  if (sp.plants) { make(name, sp, 0, 0, place(sp)); continue; }
  for (const view of grid ? [0, 1, 2] : (name === 'forest' || name === 'steep' ? [0, 2] : [0])) {
    for (const light of grid || name === 'lake' ? [0, 1] : [0]) make(name, sp, view, light, place(sp));
  }
}
for (const [name, time, lamps] of [['day', 9000, false], ['dusk', 26500, false], ['night', 31000, true]]) {
  for (const view of name === 'day' ? [0, 1, 2] : [1]) make('tour_' + name, { world: 1, time, lamps }, view, 0, tour());
}
const still = (sp) => `
        g_time = ${sp.time} + g_t0;
        g_vy = 0; g_lag = 0; g_ground = 0;
        g_px = ${sp.cx} * 256 + 128; g_pz = ${sp.cz} * 256 + 128; g_py = ${sp.y !== undefined ? sp.y * 256 : '(top_cell(' + sp.cx + ', ' + sp.cz + ', 46) + 1) * 256'};
        g_yaw16 = ${Math.round(sp.yaw * 4096 / 360) * 16}; g_pitch16 = ${Math.round(sp.pitch * 1000 / 88) * 16};
    }
}
`;
for (const [name, sp] of Object.entries(STILLS)) for (const view of [0, 1, 2]) make('vs_' + name, { world: sp.world, time: sp.time }, view, 0, still(sp));
// the dig tours: the same start, a steady flight over the island, a block set or taken away beside the player every 20 ticks, the clock held
const digTour = (time) => `
        g_time = ${time} + g_t0;
        g_vy = 0; g_lag = 0; g_ground = 0;
        let n: i64 = (tw_i + 1) % TN;
        let dx: i64 = TW[n * 2] * 256 - tw_x; let dz: i64 = TW[n * 2 + 1] * 256 - tw_z;
        let ax: i64 = abs_i64(dx); let az: i64 = abs_i64(dz);
        let l: i64 = max_i64(ax, az) + min_i64(ax, az) / 2 + 1;
        if (l < 300) { tw_i = n; } else { tw_x += dx * 34 / l; tw_z += dz * 34 / l; }
        let mut best: i64 = 0; let mut bv: i64 = 0 - (1 << 40);
        for (let mut k: i64 = 0; k < 64; k += 1) { let v: i64 = isin(k * 64) * dx + icos(k * 64) * dz; if (v > bv) { bv = v; best = k * 64; } }
        let mut turn: i64 = ((best - tw_yaw) & 4095); if (turn > 2048) { turn -= 4096; }
        tw_yaw = (tw_yaw + clamp_i64(turn, 0 - 14, 14)) & 4095;
        let want: i64 = (top_cell(tw_x / 256, tw_z / 256, 62) + 1) * 256;
        if (tw_h == 0) { tw_h = want; }
        tw_h = max_i64(tw_h + clamp_i64(want - tw_h, 0 - 40, 60), want);
        g_px = tw_x; g_pz = tw_z; g_py = tw_h;
        if ((bn_play % 20) == 0) { let c: i64 = tw_x / 256 + 3; let e: i64 = tw_z / 256 + 3; let y: i64 = top_cell(c, e, 62); if ((bn_play / 20) % 2 == 0) { vox_set(c, y + 1, e, B_LOAM); } else { vox_set(c, y, e, 0); } }
        g_yaw16 = ((tw_yaw + isin(bn_play * 9) / 30) & 4095) * 16; g_pitch16 = (isin(bn_play * 13) / 60) * 16;
    }
}
`;
const digGlobals = `
const TN: i64 = 14;
const TW: i64[28] = [60, 81, 100, 70, 128, 84, 128, 104, 128, 86, 164, 74, 182, 70, 196, 90, 176, 120, 160, 182, 192, 180, 150, 170, 70, 170, 60, 100];
global tw_i: i64 = 0;
global tw_x: i64 = 15360;
global tw_z: i64 = 20736;
global tw_h: i64 = 0;
global tw_yaw: i64 = 1024;
`;
for (const [name, time, lamps] of [['day', 9000, false], ['dusk', 26500, false], ['night', 31000, true]]) {
  for (const view of [0, 1, 2]) make('dig_' + name, { world: 1, time, lamps, globals: digGlobals }, view, 0, digTour(time));
}
// The Long Land tours of plan_LONG_LAND.md 6.1 (they need the world of ll-game: the cart must have a world number W_LONG that starts vox_endless; until then none is written):
//   ll_lands   the eight lands at noon, walking (legs of 5 seconds, a circle of 12 blocks 30 blocks from each land's first fire, looking round)  ll_village  a village at night, 48 lamps in a ring round its square, walking the lanes
//   ll_shore   the shore of the Fens' pool, standing, turning to and fro (water and horizon)        ll_under   under water: the eye inside the Fens' pool looking up at its surface
// They find their places from the rule's own names (march_kind, march_x, fire_bowl, village_at, ll_ground), so they run in any seed.
const hasLong = /\bconst W_LONG\b/.test(src) && /\bfn march_kind\b/.test(src);
const llCode = `
global bn_vx: i64 = 0; global bn_vz: i64 = 0;
fn bn_ll_find(k: i64, skip: i64) -> i64 {
    let mut left: i64 = skip;
    for (let mut r: i64 = 0; r < 9; r += 1) { for (let mut mx: i64 = 0 - r; mx <= r; mx += 1) { for (let mut mz: i64 = 0 - r; mz <= r; mz += 1) {
        if (max(abs(mx), abs(mz)) == r && march_kind(mx, mz) == k) { if (left == 0) { return (mx + 100) * 1000 + mz + 100; } left -= 1; }
    } } }
    return 100100;
}
fn bn_ll_lamps(cx: i64, cz: i64) {
    for (let mut k: i64 = 0; k < 48; k += 1) {
        let a: i64 = (k * 4096) / 48; let r: i64 = 8 + (k % 3) * 3;
        let x: i64 = cx + (isin(a) * r) / 16384; let z: i64 = cz + (icos(a) * r) / 16384;
        vox_set(x, ll_ground(x, z), z, B_LAMP);
    }
}`;
const llBody = (kind) => {
  if (kind === 'lands') return `
        let leg: i64 = (bn_play / 300) % 8; let f: i64 = bn_play % 300;
        let m: i64 = bn_ll_find(leg, 0); let mx: i64 = m / 1000 - 100; let mz: i64 = m % 1000 - 100;
        let a: i64 = (f * 100) & 4095;
        let x: i64 = march_x(mx, mz) + 30 + (isin(a) * 12) / 16384; let z: i64 = march_z(mx, mz) + (icos(a) * 12) / 16384;
        g_px = x * 256 + 128; g_pz = z * 256 + 128; g_py = (ll_ground(x, z) + 1) * 256;
        g_yaw16 = ((a + 1024 + isin(bn_play * 7) / 40) & 4095) * 16; g_pitch16 = 0;
    }
}
`;
  if (kind === 'village') return `
        if (bn_play == 2) { village_at(0, 0); bn_vx = g_vp_x; bn_vz = g_vp_z; }   // (kept in the driver's own names: the game asks for other villages too, and each answer lands in g_vp_x)
        if (bn_play == 240 && village_at(0, 0)) { bn_ll_lamps(g_vp_x, g_vp_z); }   // (the land round it stands by now: a lamp outside the window would be refused)
        let a: i64 = (bn_play * 40) & 4095;
        let x: i64 = bn_vx + (isin(a) * 10) / 16384; let z: i64 = bn_vz + (icos(a) * 10) / 16384;
        g_px = x * 256 + 128; g_pz = z * 256 + 128; g_py = (ll_ground(x, z) + 1) * 256;
        g_yaw16 = ((a + 1024 + isin(bn_play * 7) / 40) & 4095) * 16; g_pitch16 = 0;
    }
}
`;
  const under = kind === 'under';
  return `
        let m: i64 = bn_ll_find(2, 0); let mx: i64 = m / 1000 - 100; let mz: i64 = m % 1000 - 100;
        let x: i64 = march_x(mx, mz) + ${under ? 5 : 12}; let z: i64 = march_z(mx, mz);
        g_px = x * 256 + 128; g_pz = z * 256 + 128; g_py = ${under ? '(ll_fire_y(2, march_x(mx, mz), march_z(mx, mz)) - 2) * 256' : '(ll_ground(x, z) + 1) * 256'};
        g_yaw16 = (((${under ? 270 : 90} * 4096 / 360 + (isin(bn_play * 9) * 560) / 16384) & 4095) * 16); g_pitch16 = ${under ? 30 : -4} * 1000 / 88 * 16;
    }
}
`;
};
if (hasLong) {
  for (const [name, kind, time, lamps] of [['ll_lands', 'lands', 9000, false], ['ll_village', 'village', 31000, true], ['ll_shore', 'shore', 9000, false], ['ll_under', 'under', 9000, false]]) {
    for (const view of [1]) make(name, { world: 'W_LONG', time, globals: llCode }, view, 0, llBody(kind));
  }
} else console.log('the Long Land tours are not written: the cart has no world W_LONG yet (the join of ll-game)');
console.log(made.length + ' carts in ' + OUT);

