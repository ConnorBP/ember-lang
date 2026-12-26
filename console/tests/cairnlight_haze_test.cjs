#!/usr/bin/env node
// cairnlight_haze_test.cjs <REPO> <module.js>
// Block pictures far out, and a haze without rings (the shader `land` in gpu.ember, default VIEW DISTANCE = 128 blocks):
//   far     a wall of leaves 85 blocks away keeps its own colour family in most of its pixels (against the same picture with no haze at all)
//   smooth  on a plain the mean brightness does not step between neighbouring bands of rows (a band is a range of distances)
//   haze    the haze is there: the same wall at the end of the view is far from its own brightness, and more so than at 85 blocks
// Control: the haze as three whole steps (the look before) must fail `smooth`; no haze at all (NO_HAZE) must fail `haze`.
// ASCII only. Prints "cairnlight_haze_test: PASS".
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
function edit(from, to) {
  if (REAL.split(from).length !== 2) throw new Error('control text not found exactly once: ' + from);
  return REAL.replace(from, to);
}
const NO_HAZE = edit('let mut fogf: f32 = clamp((h.far - gl_fog0) / gl_fogw, 0.0, 1.0);', 'let mut fogf: f32 = 0.0;');
const STEPS = edit('let f: f32 = fogf * fogf * fogf;', 'let f: f32 = floor(fogf * 3.0) / 3.0;');
// colour families of the palette indices (greys and blues, greens, browns, sand and gold): a block keeps its family when the haze only lightens it
const FAM = [0, 0, 0, 3, 1, 3, 4, 4, 2, 2, 2, 2, 2, 5, 1, 6];
const PAL_LUM = (M) => { const p = M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64); return Array.from({ length: 16 }, (_, i) => 0.3 * p[i * 4] + 0.59 * p[i * 4 + 1] + 0.11 * p[i * 4 + 2]); };

// the player at the start of a flat stretch (x 45.5, z 66.5, looking along +x: the land is flat for 100 blocks); a wall `dist` blocks away when given
async function shot(src, o) {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(L.instrument(src, 1));
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(46, 0); s.tick(0); s.cmd(47, 1); s.tick(0);   // VIEW DISTANCE 1: 128 blocks
  s.cmd(8, 45, 0, 66); const gy = s.tick(0).extra[1] + 10;   // a flat slab of turf 10 blocks above the land (clear of its trees and hills): 130 x 60 blocks, the player on it
  // (the cart's tick may only set about 1500 blocks, so a box goes in pieces of 10 blocks in z)
  const fill = (x0, y0, z0, nx, ny, nz, id) => { for (let z = 0; z < nz; z += 10) { s.setSlot(56, ny); s.setSlot(57, Math.min(10, nz - z)); s.cmd(99, x0, y0, z0 + z, nx, id); s.tick(0); } };
  fill(40, gy, 36, 65, 1, 60, 1); fill(105, gy, 36, 65, 1, 60, 1);
  if (o.wall) fill(45 + o.wall, gy + 1, 66 - 28, 1, 24, 56, 7);   // 24 blocks high, 56 wide: leaves, which are green
  s.setSlot(56, 0); s.setSlot(57, 0);
  // the eye `eye` blocks above the slab; a high one hovers: the player is put back each tick
  const eyeY = Math.round((gy + 1 + (o.eye || 1.6)) * 256);
  const put = () => s.cmd(1, Math.round(45.5 * 256), eyeY, Math.round(66.5 * 256), Math.round(90 * 4096 / 360) * 16, Math.round((o.pitch || 0) * 1000 / 88) * 16);
  put(); s.tick(0);
  s.cmd(3, 9000); s.tick(0);
  for (let i = 0; i < 40; i++) { if (o.eye) put(); s.tick(0); }
  const fb = M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040);
  const lp = M.HEAPU8.slice(M._ec_light_plane(), M._ec_light_plane() + 23040);
  if (o.png) fs.writeFileSync(o.png, L.png(fb, M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64), 3));   // (a picture to look at: HAZE_PNG=file)
  return { fb, lp, lum: PAL_LUM(M) };
}
// the wall's pixels are those of the picture with no haze whose colour is green; how many of them keep their family with the haze
function kept(real, nohaze) {
  let n = 0, k = 0;
  for (let y = 12; y < 100; y++) for (let x = 0; x < 160; x++) {
    const i = y * 160 + x; if (x > 100 && y > 70) continue;   // the hand
    const f = FAM[nohaze.fb[i] & 15];
    if (f !== 1) continue;   // the wall is leaves: green
    if (nohaze.lp[i] > 100) continue;
    n++; if (FAM[real.fb[i] & 15] === f) k++;
  }
  return { n, k, share: n ? k / n : 0 };
}
// how far the wall's brightness (colour x light) is from the picture with no haze, as a share of it, over the wall's pixels (green with no haze)
function shift(real, nohaze) {
  let a = 0, b = 0;
  for (let y = 12; y < 100; y++) for (let x = 0; x < 160; x++) {
    const i = y * 160 + x; if (x > 100 && y > 70) continue;
    if (FAM[nohaze.fb[i] & 15] !== 1 || nohaze.lp[i] > 100) continue;
    a += Math.abs(real.lum[real.fb[i] & 15] * real.lp[i] - nohaze.lum[nohaze.fb[i] & 15] * nohaze.lp[i]); b += nohaze.lum[nohaze.fb[i] & 15] * nohaze.lp[i];
  }
  return b ? a / b : 0;
}
// the plain: mean brightness (colour x light) of a band of rows below the horizon, left part (clear of the hand and bars)
function bands(p, y0, y1, h) {
  const out = [];
  for (let y = y0; y + h <= y1; y += h) { let t = 0, c = 0; for (let yy = y; yy < y + h; yy++) for (let x = 30; x < 95; x++) { const i = yy * 160 + x; t += p.lum[p.fb[i] & 15] * Math.min(p.lp[i], 100) / 100; c++; } out.push(t / c); }
  return out;
}
// a step in a gradient: how much the change from one row to the next changes (a smooth haze changes its slope slowly; a whole step is a jump of the slope)
const maxStep = (b) => { const d = b.slice(1).map((v, i) => v - b[i]); return Math.max(...d.slice(1).map((v, i) => Math.abs(v - d[i]))); };

(async () => {
  // far: a wall 85 blocks away
  const real = await shot(REAL, { wall: 85, png: process.env.HAZE_PNG && process.env.HAZE_PNG + '.wall85.png' });
  const nohaze = await shot(NO_HAZE, { wall: 85 });
  const k = kept(real, nohaze);
  check(k.n > 300, 'far: the wall is seen (' + k.n + ' pixels of it with no haze)');
  check(k.share >= 0.6, 'far: at 85 blocks the wall keeps its colour family in ' + (100 * k.share).toFixed(0) + ' % of its pixels (at least 60 %; the look before kept 3 %)');
  // haze: toward the end of the view (125 of 128 blocks) the wall is mostly the horizon's light, not its own: its mean brightness moves a third or more
  const endR = await shot(REAL, { wall: 125 });
  const endN = await shot(NO_HAZE, { wall: 125 });
  const se = shift(endR, endN), s85 = shift(real, nohaze);
  check(se > 0.3, 'haze: at 125 blocks the wall\'s brightness is ' + (100 * se).toFixed(0) + ' % off its own (more than 30 %)');
  check(se > s85 * 1.5, 'haze: it grows with the distance (' + (100 * s85).toFixed(0) + ' % at 85 blocks, ' + (100 * se).toFixed(0) + ' % at 125)');
  check(!(shift(endN, endN) > 0.3), 'control: with no haze the wall stays its own brightness (' + (100 * shift(endN, endN)).toFixed(0) + ' %): the haze claim FAILS');
  // smooth: the plain seen from 30 blocks up, rows 78 to 97 (89 to 38 blocks away; the horizon's edge is left out)
  const plain = await shot(REAL, { eye: 30, pitch: -15, png: process.env.HAZE_PNG });
  const plainS = await shot(STEPS, { eye: 30, pitch: -15 });
  const b = bands(plain, 78, 98, 1), bs = bands(plainS, 78, 98, 1);
  console.log('     bands real ' + b.map((v) => v.toFixed(0)).join(' ') + '   steps ' + bs.map((v) => v.toFixed(0)).join(' '));
  check(maxStep(b) <= 10, 'smooth: no jump (over 10) in the slope of the mean brightness between rows of the plain, 89 to 38 blocks away (largest ' + maxStep(b).toFixed(1) + ')');
  check(!(maxStep(bs) <= 10), 'control: with the haze in three whole steps the largest step is ' + maxStep(bs).toFixed(1) + ': the smooth claim FAILS');
  if (failures) { console.log('cairnlight_haze_test: ' + failures + ' FAILED'); process.exit(1); }
  console.log('cairnlight_haze_test: PASS');
})().catch((e) => { console.error(e); process.exit(1); });
