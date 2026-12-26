#!/usr/bin/env node
// cairnlight_gpu_fix_test.cjs <REPO> <module.js>   (CART_FILE=path runs another bundled cart)
// Three things the shader renderer's review found, each checked on the pictures the cart draws (GPU_PATH code path, the module works the pixels out):
//   reach     a block wall seen on a steep ray, at most the setting's reach away, is drawn (a cut of the reach for climbing rays took the tops of cairns and peaks away)
//   creature  a creature on open ground is drawn out to the shaders' reach, not only to the CPU renderer's 16 to 24 blocks
//   water     under water the air meter's rings (TIDE) are on a dark backing and the view is the water's own colour, not the open sky
// ASCII only. Prints "cairnlight_gpu_fix_test: PASS".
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
const C_TIDE = 15, C_NIGHT = 1;

async function open(view, o) {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(L.instrument(SRC(), 1));
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(46, 0); s.tick(0); s.cmd(47, view); s.tick(0);
  let y = o.y;
  if (y === undefined) { s.cmd(8, Math.floor(o.x), 0, Math.floor(o.z)); y = s.tick(0).extra[1] + 1 + 0.2 - 0.2; }
  s.cmd(1, Math.round(o.x * 256), Math.round(y * 256), Math.round(o.z * 256), Math.round(o.yaw * 4096 / 360) * 16, Math.round(o.pitch * 1000 / 88) * 16); s.tick(0);
  s.cmd(3, 9000); s.tick(0);
  return { M, s, y };
}
const fb = (M) => M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040);
const settle = (s, n) => { for (let i = 0; i < n; i++) s.tick(0); };
// pixels that differ inside the middle of the picture (x 68..92, y 56..88): where a creature straight ahead stands, and not the edge marks of the HUD
const diffMid = (a, b) => { let n = 0; for (let y = 56; y < 88; y++) for (let x = 68; x < 92; x++) if (a[y * 160 + x] !== b[y * 160 + x]) n++; return n; };
const diff = (a, b) => { let n = 0; for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) n++; return n; };

(async () => {
  // reach: a wall of cairnstone (7 x 7 blocks, larger the farther) on the ray through the middle of the picture, `t` blocks along it
  for (const [view, reach, t, pitch] of [[0, 64, 60, 40], [0, 64, 62, 60], [1, 128, 122, 25], [2, 160, 154, 15]]) {
    const o = { x: 70.5, z: t > 60 ? 40.5 : 150.5, yaw: 0, pitch };
    let base;
    { const a = await open(view, o); settle(a.s, 8); base = fb(a.M); }
    const a = await open(view, o);
    const ey = a.y, p = pitch * Math.PI / 180;
    const wz = Math.round(o.z + t * Math.cos(p)), wy = Math.round(ey + t * Math.sin(p));
    const hw = Math.max(3, Math.round(t / 11));   // the wall grows with the distance, so it covers about the same part of the picture
    for (let dx = -hw; dx <= hw; dx++) for (let dy = -hw; dy <= hw; dy++) { a.s.cmd(16, Math.floor(o.x) + dx, wy + dy, wz, 9); a.s.tick(0); }
    settle(a.s, 8);
    const n = diff(base, fb(a.M));
    check(n > 150, 'reach: a wall ' + t + ' blocks away on a ray ' + pitch + ' degrees up shows at reach ' + reach + ' (' + n + ' pixels changed)');
  }
  // creatures: one on open ground straight ahead, changed pixels against none
  for (const [view, ds] of [[0, [8, 22, 30]], [1, [26, 30]], [2, [30]]]) {
    // the game removes a creature beyond 48 blocks, and one past about 34 is under a pixel wide at this size (the pictures do not change): so only the near ones are compared here; the sprite reach itself (up to 128 blocks) is checked in the core (console_vox_checks.inc)) {
    const o = { x: 45.5, z: 66.5, yaw: 90, pitch: 2 };   // along +x over open turf (the land is flat for 100 blocks)
    let base;
    { const a = await open(view, o); settle(a.s, 6); base = fb(a.M); }
    for (const D of ds) {
      const a = await open(view, o);
      a.s.cmd(8, 45 + D, 0, 66); const cy = a.s.tick(0).extra[1] + 1;
      a.s.cmd(22, 1, 45 + D, cy, 66); a.s.tick(0);
      settle(a.s, 6);
      const n = diffMid(base, fb(a.M));
      check(n > 0, 'creature: one ' + D + ' blocks away is drawn at VIEW ' + view + ' (' + n + ' pixels changed)');
    }
  }
  // water: the eye under the sea
  {
    const a = await open(1, { x: 245.5, y: 11.2, z: 128.5, yaw: 270, pitch: 30 });
    settle(a.s, 40);
    const f = fb(a.M);
    const px = (x, y) => f[y * 160 + x];
    const st = a.s.tick(0);
    let ring = 0; for (let x = 0; x < 40; x++) for (let y = 102; y <= 106; y++) if (px(x, y) === C_TIDE) ring++;
    check(ring > 10, 'water: the breath rings are drawn (' + ring + ' ring pixels)');
    check(px(6, 104) !== C_TIDE && px(6, 104) === C_NIGHT, 'water: the inside of the first ring is the dark backing, not the same blue (index ' + px(6, 104) + ')');
    let tide = 0; for (let x = 0; x < 160; x++) for (let y = 0; y < 60; y++) if (px(x, y) === C_TIDE) tide++;
    // the view under water is the water's blue (TIDE, in places) and is not the open sky's picture: the same look from just above the sea differs in a sixth or more of the pixels of the top rows
    const above = await open(1, { x: 245.5, y: 14.6, z: 128.5, yaw: 270, pitch: 30 });
    settle(above.s, 40);
    const fa = fb(above.M);
    let differ = 0; for (let x = 0; x < 160; x++) for (let y = 12; y < 60; y++) if (px(x, y) !== fa[y * 160 + x]) differ++;
    check(tide > 300, 'water: the view under water is the water\'s blue (' + tide + ' TIDE pixels in the top rows)');
    check(differ > 0.15 * 48 * 160, 'water: the view under water is not the open sky\'s picture (' + differ + ' of ' + 48 * 160 + ' pixels differ from the look above the sea; the sea's top rows share the sky's blue)');
  }
  if (failures) { console.log('cairnlight_gpu_fix_test: ' + failures + ' FAILED'); process.exit(1); }
  console.log('cairnlight_gpu_fix_test: PASS');
})().catch((e) => { console.error(e); process.exit(1); });
