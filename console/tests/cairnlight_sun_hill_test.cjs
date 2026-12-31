#!/usr/bin/env node
// cairnlight_sun_hill_test.cjs <REPO> <module.js>
// The sun's path on water fades out where the sun shadow map marks the water shaded (a hill, cliff, or overhang hiding the sun),
// while open sea stays unchanged and the moon path at night stays untouched.
// Includes a red/control check replacing svis with 1.0, which must FAIL the hill checks.
// ASCII only. Prints "cairnlight_sun_hill_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
process.env.GPU_PATH = '1';
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); return !!c; };
const REAL = process.env.CART_FILE ? fs.readFileSync(process.env.CART_FILE, 'utf8') : L.cartSource(REPO);
const C_FROST = 7, C_SAND = 13;

function edit(from, to) {
  if (REAL.split(from).length !== 2) throw new Error('control text not found exactly once: ' + from);
  return REAL.replace(from, to);
}

async function shot(src, o) {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(L.instrument(src, 1));
  let st = s.tick(0); while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(46, 0); s.tick(0); s.cmd(47, 1); s.tick(0);
  if (o.hill) {
    s.cmd(99, o.hill.x, 13, o.hill.z, o.hill.w, 3);
    s.setSlot(56, o.hill.h);
    s.setSlot(57, o.hill.d);
    s.tick(0);
  }
  s.cmd(3, o.time); s.tick(0);
  for (let i = 0; i < 40; i++) {
    s.cmd(1, Math.round(o.eye.x * 256), Math.round(o.eye.y * 256), Math.round(o.eye.z * 256), Math.round(o.yaw * 4096 / 360) * 16, Math.round(o.pitch * 1000 / 88) * 16);
    s.tick(0);
  }
  return { fb: M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040), lp: M.HEAPU8.slice(M._ec_light_plane(), M._ec_light_plane() + 23040) };
}

const count = (f, cs, box) => {
  const [x0, x1, y0, y1] = box;
  let n = 0;
  for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) {
    const i = y * 160 + x;
    if (f.lp[i] <= 100 && cs.includes(f.fb[i] & 15)) n++;
  }
  return n;
};

const diff = (a, b, box) => {
  const [x0, x1, y0, y1] = box;
  let n = 0;
  for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) {
    const i = y * 160 + x;
    if (a.lp[i] <= 100 && (a.fb[i] !== b.fb[i] || a.lp[i] !== b.lp[i])) n++;
  }
  return n;
};

(async () => {
  const NO_GATE = edit(
    'let svis: f32 = gl_sun.y > 0.0 ? (h.land == 1 ? far_seen(h.farx) : vox_sunlit(h)) : 1.0;',
    'let svis: f32 = 1.0;'
  );

  // Dusk: low sun toward (-X, -Z), open sea vs hill blocking the water
  const duskBox = [55, 105, 62, 100];
  const duskOpen = { time: 26300, eye: { x: 150.5, y: 14.6, z: 36.5 }, yaw: 247, pitch: -10, hill: null };
  const duskHill = { time: 26300, eye: { x: 150.5, y: 14.6, z: 36.5 }, yaw: 247, pitch: -10, hill: { x: 122, z: 10, w: 3, d: 40, h: 14 } };
  const d0 = await shot(REAL, duskOpen);
  const d0c = await shot(NO_GATE, duskOpen);
  const d1 = await shot(REAL, duskHill);
  const d1c = await shot(NO_GATE, duskHill);
  const dOpenN = count(d0, [C_FROST, C_SAND], duskBox);
  const dHillN = count(d1, [C_FROST, C_SAND], duskBox);
  const dCtrlN = count(d1c, [C_FROST, C_SAND], duskBox);
  check(dOpenN > 300 && diff(d0, d0c, duskBox) === 0, 'dusk open sea: sun path unchanged (' + dOpenN + ' light pixels, diff ' + diff(d0, d0c, duskBox) + ')');
  check(dHillN < 20, 'dusk hill: sun path disappears behind hill (' + dHillN + ' light pixels)');
  check(!(dCtrlN < 20), 'control (dusk hill): without vox_sunlit gating the sun path stays on shaded water (' + dCtrlN + ' light pixels)');

  // Afternoon (slope > 0.4, exact sun shadow map): open sea vs tall hill
  const aftBox = [40, 120, 40, 120];
  const aftOpen = { time: 22000, eye: { x: 150.5, y: 20.6, z: 36.5 }, yaw: 247, pitch: -28, hill: null };
  const aftHill = { time: 22000, eye: { x: 150.5, y: 20.6, z: 36.5 }, yaw: 247, pitch: -28, hill: { x: 130, z: 10, w: 3, d: 40, h: 18 } };
  const a0 = await shot(REAL, aftOpen);
  const a0c = await shot(NO_GATE, aftOpen);
  const a1 = await shot(REAL, aftHill);
  const a1c = await shot(NO_GATE, aftHill);
  const aOpenN = count(a0, [C_FROST], aftBox);
  const aHillN = count(a1, [C_FROST], aftBox);
  const aCtrlN = count(a1c, [C_FROST], aftBox);
  check(aOpenN > 200 && diff(a0, a0c, aftBox) === 0, 'afternoon open sea: sun path unchanged (' + aOpenN + ' frost pixels, diff ' + diff(a0, a0c, aftBox) + ')');
  check(aHillN < aOpenN * 0.2, 'afternoon hill: sun path hidden in shadow (' + aHillN + ' vs ' + aOpenN + ' frost pixels)');
  check(!(aCtrlN < aOpenN * 0.2), 'control (afternoon hill): without vox_sunlit gating the sun path stays (' + aCtrlN + ' frost pixels)');

  // Night (moon): hill must not gate out the moon path (gl_sun.y <= 0 leaves svis = 1.0)
  const nightHill = { time: 39000, eye: { x: 150.5, y: 20.6, z: 36.5 }, yaw: 247, pitch: -24, hill: { x: 130, z: 10, w: 3, d: 40, h: 18 } };
  const n1 = await shot(REAL, nightHill);
  const n1c = await shot(NO_GATE, nightHill);
  const nDiff = diff(n1, n1c, [0, 160, 0, 144]);
  const nMoon = count(n1, [C_FROST], aftBox);
  check(nDiff === 0 && nMoon > 100, 'night hill: moon path and ambient water stay untouched (' + nMoon + ' moon pixels, diff ' + nDiff + ')');

  if (failures) { console.log('cairnlight_sun_hill_test: ' + failures + ' FAILED'); process.exit(1); }
  console.log('cairnlight_sun_hill_test: PASS');
})().catch((e) => { console.error(e); process.exit(1); });
