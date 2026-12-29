#!/usr/bin/env node
// cairnlight_water_top_test.cjs <REPO> <module.js>
// The surface of the water seen from above (gpu_water.ember), each claim with the control that must fail:
//   wrap     the waves are the same 4,096 blocks farther on, so nothing jumps when the window of the endless land moves; control: one wave of a broken number of turns
//   lattice  the pattern does not lie on itself when it is moved by 3 to 24 blocks (no rows of equal spots); control: the two crossed waves the water had before
//   shapes   no dots: few pixels stand alone among their neighbours, near and far; control: ripples of a fixed length, far away
//   wide     gl_wide: about 0 inland, near 2 on the open sea, and it moves slowly (no step in the picture); control: a jump at once
//   dusk     the low sun's reds and golds are seen in the water; control: the sky asked at the horizon for every pixel gives fewer hues
//   path     the light of the sun lies on the water below it as separate strokes; control: with the light behind the eye there is none
//   cave     water with no sky over it shows no sky (the same view under a wide raft)
// ASCII only. Prints "cairnlight_water_top_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
process.env.GPU_PATH = '1';
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); return !!c; };
const REAL = L.cartSource(REPO);
function edit(from, to) {      // the cart with one text replaced; it must exist exactly once, else the control would be no control
  if (REAL.split(from).length !== 2) throw new Error('control text not found exactly once: ' + from);
  return REAL.replace(from, to);
}
const C_EMBER = 9, C_TIMBER = 11, C_FROST = 7, C_SAND = 13, C_TIDE = 15;

// ---- the waves alone, on a small cart that draws them: from straight above (a map, STEP blocks a pixel) or as a picture from the height H ----
const WAVES = REAL.slice(REAL.indexOf('struct Wave {'), REAL.indexOf('\n}\n', REAL.indexOf('fn water_waves(')) + 3);
const TODAY = `struct Wave { dir: vec3; tone: f32; crest: f32; }
fn water_waves(ax: f32, az: f32, d: vec3, far: f32) -> Wave {
    let t: f32 = 0.0; let mut w: Wave; w.dir = d; w.crest = 0.0;
    w.tone = 0.5 + 0.5 * sin(ax * 2.307107 - t * 1.7 + 1.9 * sin(az * 1.104466 + ax * 0.441786 - t * 0.6)) * sin(az * 2.896156 - t * 1.3 + 1.7 * sin(ax * 0.908117 - az * 0.490874 - t * 0.5));
    return w;
}
`;
const mini = (waves) => `global gl_wind: f32 = 1.0; global gl_swell: f32 = 0.0;
${waves}
@shader
fn map(x: f32, y: f32) -> i64 { let w: Wave = water_waves(x * 0.25 + X0, y * 0.25 + 40.0, vec3(0.61, 0.0 - 0.5, 0.61), 12.0); return lit(1, clamp(w.tone * 80.0 + 20.0, 0.0, 100.0) as i64); }
@shader
fn eye(x: f32, y: f32) -> i64 {
    let d: vec3 = normalize(vec3((x - 79.5) * 0.009, (0.0 - 10.0 - y) * 0.009, 1.0));
    let far: f32 = HIGH / (0.0 - d.y);
    let w: Wave = water_waves(300.0 + d.x * far, 200.0 + d.z * far, d, far);
    return lit(w.tone > 0.62 ? 4 : (w.tone > 0.4 ? 3 : (w.tone > 0.2 ? 2 : 1)), 100);
}
@on_tick
fn tick() { cls(0); if (MAP) { shade(map); } else { shade(eye); } }
`;
async function draw(waves, o) {
  const M = await L.openModule(MODULE), s = new L.Sess(M);
  s.start(mini(waves).replace('X0', (o.x0 || 0).toFixed(1)).replace('HIGH', (o.high || 1.7).toFixed(1)).replace('MAP', o.map ? 'true' : 'false'));
  for (let i = 0; i < 3; i++) M._ec_tick_ex(0, 0, 0, 0, 0);
  const fb = M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040), lp = M.HEAPU8.slice(M._ec_light_plane(), M._ec_light_plane() + 23040);
  return o.map ? lp : fb;
}
const far = (a, b) => { let n = 0; for (let i = 0; i < a.length; i++) if (Math.abs(a[i] - b[i]) > 3) n++; return n; };
// how well the map lies on itself when it is moved by (dx, dy) pixels: the best over all ways of 12 to 96 pixels (3 to 24 blocks)
function repeats(f) {
  let m = 0, v = 0; for (const q of f) m += q / f.length; for (const q of f) v += (q - m) * (q - m) / f.length;
  let best = 0;
  for (let dx = 0; dx <= 96; dx += 2) for (let dy = -72; dy <= 72; dy += 2) {
    if (dx * dx + dy * dy < 144 || dx * dx + dy * dy > 96 * 96) continue;
    let s = 0, n = 0;
    for (let y = Math.max(0, -dy); y < Math.min(144, 144 - dy); y += 2) for (let x = 0; x < 160 - dx; x += 2) { s += (f[y * 160 + x] - m) * (f[(y + dy) * 160 + x + dx] - m); n++; }
    best = Math.max(best, s / n / v);
  }
  return best;
}
const lone = (f) => { let n = 0; for (let y = 1; y < 143; y++) for (let x = 1; x < 159; x++) { const i = y * 160 + x, c = f[i]; if (f[i - 1] !== c && f[i + 1] !== c && f[i - 160] !== c && f[i + 160] !== c) n++; } return n; };

// ---- the game ----
const PROBE = (src) => { const a = 'water_tick(ex >> 8, ez >> 8);'; if (src.split(a).length !== 2) throw new Error('probe'); return src.replace(a, a + ' save(61, (gl_wide * 1000.0) as i64);'); };
async function game(src, o) {
  const M = await L.openModule(MODULE), s = new L.Sess(M);
  s.start(L.instrument(PROBE(src), 1));
  let st = s.tick(0); while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(46, 0); s.tick(0); s.cmd(47, 1); s.tick(0);
  const wide = () => M.HEAP32[(M._ec_saves() >> 2) + 61] / 1000;
  const at = (q) => { s.cmd(1, Math.round(q.x * 256), Math.round(q.y * 256), Math.round(q.z * 256), Math.round((q.yaw || 0) * 4096 / 360) * 16, Math.round((q.pitch || 0) * 1000 / 88) * 16); s.tick(0); };
  const shot = () => ({ fb: M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040), lp: M.HEAPU8.slice(M._ec_light_plane(), M._ec_light_plane() + 23040) });
  return { M, s, wide, at, shot };
}
// a look over a hundred blocks of open sea beside the wide island, toward the low sun; o.raft: a roof of 45 x 45 blocks three over the water
async function sea(src, o) {
  const g = await game(src, o);
  if (o.raft) { g.s.cmd(99, 116, 18, 12, 45, 9); g.s.setSlot(56, 1); g.s.setSlot(57, 45); g.s.tick(0); }
  g.s.cmd(3, o.time); g.s.tick(0);
  for (let i = 0; i < 3; i++) g.at({ x: 150.5, y: 14.6, z: 36.5, yaw: o.yaw, pitch: -10 });
  return g.shot();
}
const count = (f, cs, x0, x1) => { let n = 0; for (let y = 62; y < 100; y++) for (let x = x0; x < x1; x++) if (cs.includes(f.fb[y * 160 + x] & 15)) n++; return n; };

(async () => {
  // wrap
  const m0 = await draw(WAVES, { map: 1, x0: 0 }), m1 = await draw(WAVES, { map: 1, x0: 4096 });
  check(far(m0, m1) < 60, 'wrap: 4,096 blocks farther on the waves are the same (' + far(m0, m1) + ' of 23040 pixels differ)');
  const BAD = WAVES.replace('x * 0.417243', 'x * 0.418'); if (BAD === WAVES) throw new Error('control');
  const b0 = await draw(BAD, { map: 1, x0: 0 }), b1 = await draw(BAD, { map: 1, x0: 4096 });
  check(!(far(b0, b1) < 60), 'control: a wave with a broken number of turns there FAILS (' + far(b0, b1) + ' pixels differ)');
  // lattice
  const r = repeats(m0), r0 = repeats(await draw(TODAY, { map: 1 }));
  check(r < 0.65, 'lattice: the pattern does not lie on itself 3 to 24 blocks away (' + r.toFixed(2) + ' at the best, 1 is the same)');
  check(!(r0 < 0.65), 'control: the two crossed waves of before FAIL (' + r0.toFixed(2) + ')');
  // shapes
  const FIXED = WAVES.replace('let l0: f32 = 2.75 - log(row) * 1.442695;', 'let l0: f32 = 5.0;'); if (FIXED === WAVES) throw new Error('control');
  for (const high of [1.7, 17]) { const n = lone(await draw(WAVES, { high })); check(n < 230, 'shapes: from ' + high + ' blocks above the water ' + n + ' pixels of 23040 stand alone'); }
  const n0 = lone(await draw(FIXED, { high: 17 })); check(!(n0 < 230), 'control: ripples of one length FAIL from 17 blocks (' + n0 + ')');
  // wide
  const g = await game(REAL, {}); g.at({ x: 128.5, y: 40, z: 128.5 });
  for (let i = 0; i < 700; i++) g.s.tick(0);
  const inland = g.wide(); g.at({ x: 245.5, y: 14, z: 128.5 }); for (let i = 0; i < 9; i++) g.s.tick(0);
  const soon = g.wide(); for (let i = 0; i < 700; i++) g.s.tick(0);
  const open = g.wide();
  check(inland < 1.01, 'wide: in the middle of the island it is a pond or a lake (' + inland.toFixed(2) + ')');
  check(open > 1.6, 'wide: on the open sea there is swell (' + open.toFixed(2) + ')');
  check(Math.abs(soon - inland) <= 0.05, 'wide: it moves slowly, ten ticks after a jump it is ' + soon.toFixed(3));
  // dusk, the path of light, the cave
  const dusk = { time: 26300, yaw: 247 }, hues = [C_EMBER, C_TIMBER, C_SAND];
  const a = await sea(REAL, dusk), f = await sea(edit('if (side == 0) { sd = w.dir; }', ''), dusk);
  const ha = count(a, hues, 0, 105), hf = count(f, hues, 0, 105);
  check(ha > 400 && count(a, [C_TIDE], 0, 105) > 400, 'dusk: the water is red and gold between its blue (' + ha + ' pixels)');
  const kinds = (q) => hues.filter((c) => count(q, [c], 0, 105) > 60).length;
  check(kinds(a) >= 3 && kinds(a) > kinds(f), 'dusk: ' + kinds(a) + ' of the sky\'s bands lie in the waves; control: with the sky of the horizon for all there are ' + kinds(f) + ' (' + hf + ' pixels)');
  const mid = count(a, [C_FROST, C_SAND], 55, 105), back = await sea(edit('gl_sun.y > 0.0f - 0.03f ? gl_sun : gl_moon;', 'gl_sun.y > 0.0f - 0.03f ? gl_moon : gl_sun;'), dusk);
  check(mid > 60, 'path: the sun lies on the water below it (' + mid + ' light pixels)');
  let rows = 0, was = false; for (let y = 58; y < 100; y++) { let n = 0; for (let x = 60; x < 100; x++) if ((a.fb[y * 160 + x] & 15) === C_FROST) n++; if (n >= 3 && !was) rows++; was = n >= 3; }
  check(rows >= 2, 'path: in strokes, not as one spot (' + rows + ' groups of rows)');
  check(!(count(back, [C_FROST], 55, 105) > 20), 'control: with the light behind the eye there is none (' + count(back, [C_FROST], 55, 105) + ')');
  const cave = await sea(REAL, Object.assign({ raft: 1 }, dusk));
  const hc = count(cave, hues, 0, 105); check(hc < ha * 0.5, 'cave: under a raft of blocks the water shows less of the sky (' + hc + ' against ' + ha + ' pixels)');
  if (failures) { console.log('cairnlight_water_top_test: ' + failures + ' FAILED'); process.exit(1); }
  console.log('cairnlight_water_top_test: PASS');
})().catch((e) => { console.error(e); process.exit(1); });
