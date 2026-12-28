#!/usr/bin/env node
// cairnlight_wet_view_test.cjs <REPO> <module.js>   (CART_FILE=path runs another bundled cart: the control, the cart before this change, must FAIL it)
// The eye under the sea (gpu.ember wet_view): looking up shows the surface from below, a light moving ceiling that is brighter straight above the player than far along it,
// with the water's own dark blue below it; not one flat blue; and the open sea seen from above by day is lighter than it was.
// ASCII only. Prints "cairnlight_wet_view_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
process.env.GPU_PATH = '1';
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); return !!c; };
const SRC = () => (process.env.CART_FILE ? fs.readFileSync(process.env.CART_FILE, 'utf8') : L.cartSource(REPO));
const C_FOG = 5, C_MIST = 6, C_FROST = 7, C_TIDE = 15;

async function shot(o) {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(L.instrument(SRC(), 1));
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(46, 0); s.tick(0); s.cmd(47, 1); s.tick(0);
  s.cmd(1, Math.round(o.x * 256), Math.round(o.y * 256), Math.round(o.z * 256), Math.round(o.yaw * 4096 / 360) * 16, Math.round(o.pitch * 1000 / 88) * 16); s.tick(0);
  s.cmd(3, o.time || 9000); s.tick(0);
  for (let i = 0; i < (o.settle || 3); i++) s.tick(0);
  const fb = M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040);
  const lp = M.HEAPU8.slice(M._ec_light_plane(), M._ec_light_plane() + 23040);
  return { fb, lp, st };
}
// the picture's upper part (rows 8..60: below the HUD's top lines, above the hand and the meter)
function stats(f) {
  const n = {}; let light = 0, cnt = 0;
  for (let y = 12; y < 60; y++) for (let x = 0; x < 160; x++) { const c = f.fb[y * 160 + x] & 15; n[c] = (n[c] || 0) + 1; if (f.lp[y * 160 + x] < 255) { light += f.lp[y * 160 + x]; cnt++; } }
  return { n, light: light / cnt, colours: Object.keys(n).length };
}
(async () => {
  // (a place where a crest of the swell is overhead at these frames: the lighter patches of the ceiling are the crests, and between them it is the water's blue and still. The place
  // moved from x 245.5 when the waves got frequencies of whole turns in 256 blocks: under 1% in frequency, another phase at every place)
  const base = { x: 236.5, y: 11.2, z: 128.5, yaw: 270, time: 9000 };
  const up = stats(await shot(Object.assign({}, base, { pitch: 60 })));
  const flat = stats(await shot(Object.assign({}, base, { pitch: 8 })));
  const lightPx = (up.n[C_FOG] || 0) + (up.n[C_MIST] || 0) + (up.n[C_FROST] || 0);
  check(lightPx > 120, 'water view: looking up shows the light surface (' + lightPx + ' light pixels in the top rows)');
  check(up.colours >= 3, 'water view: the ceiling is made of several tones (' + up.colours + ')');
  // the ceiling may be TIDE (the water's own blue); the air meter has a dark ground of its own (cairnlight_gpu_fix_test), so only a flat blue is wrong
  check((up.n[C_TIDE] || 0) < 0.85 * 48 * 160, 'water view: the ceiling is not one flat blue (' + (up.n[C_TIDE] || 0) + ' of ' + 48 * 160 + ' pixels TIDE)');
  check(up.light > flat.light + 3, 'water view: straight above is brighter than the level view (' + up.light.toFixed(1) + ' against ' + flat.light.toFixed(1) + ')');
  // it moves: two pictures a second apart differ in the ceiling
  const a = await shot(Object.assign({}, base, { pitch: 45, settle: 3 }));
  const b = await shot(Object.assign({}, base, { pitch: 45, settle: 63 }));
  let moved = 0; for (let y = 12; y < 60; y++) for (let x = 0; x < 160; x++) if (a.fb[y * 160 + x] !== b.fb[y * 160 + x]) moved++;
  check(moved > 100, 'water view: the ceiling moves (' + moved + ' pixels differ a second later)');
  // deeper is darker: the same look up from the sea bed and from just under the surface
  const deepL = stats(await shot(Object.assign({}, base, { pitch: 45, y: 9.5, settle: 40 }))).light;
  const shalL = stats(await shot(Object.assign({}, base, { pitch: 45, y: 12.3, settle: 1 }))).light;
  check(shalL > deepL, 'water view: the ceiling is darker the deeper you are (' + shalL.toFixed(1) + ' near the top, ' + deepL.toFixed(1) + ' on the bed)');
  // the open sea by day, from above: lighter than before (the mean light of the sea's own pixels)
  const sea = await shot({ x: 12.5, y: 16.4, z: 44.5, yaw: 270, pitch: -8, time: 9000 });
  let k = 0, l = 0; for (let y = 95; y < 118; y++) for (let x = 0; x < 160; x++) if ((sea.fb[y * 160 + x] & 15) === C_TIDE) { k++; l += sea.lp[y * 160 + x]; }
  check(k > 500 && l / k >= 56, 'open sea: by day it is a step lighter (' + k + ' pixels, mean light ' + (l / Math.max(k, 1)).toFixed(1) + ')');
  if (failures) { console.log('cairnlight_wet_view_test: ' + failures + ' FAILED'); process.exit(1); }
  console.log('cairnlight_wet_view_test: PASS');
})().catch((e) => { console.error(e); process.exit(1); });
