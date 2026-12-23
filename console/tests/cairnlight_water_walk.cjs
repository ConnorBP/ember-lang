#!/usr/bin/env node
// cairnlight_water_walk.cjs <REPO> <module.js> <OUT_DIR>   SEQ=walk|turn|still|noon   (a moving sequence of the water, for tools/display/cairnlight_water_seq.py; FROM=a TO=b writes only those frames)
// Puts the player at a place each tick (walking along a shore, or standing and turning) and dumps every frame in the format of cairnlight_look_dump.cjs
// (f000.frame ...). CART_FILE=path runs another bundled cart (the old water), LIGHT=0|1 the setting, N=frames (default 60), TIME=clock. Writes only into OUT_DIR. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const OUT = path.resolve(process.argv[4] || '.');
const SEQ = process.env.SEQ || 'walk';
const N = +(process.env.N || 60);
const TIME = +(process.env.TIME || 9000);
const FROM = +(process.env.FROM || 0), TO = +(process.env.TO || N);   // only frames FROM..TO-1 are written (the others are ticked without a picture, so chunks can run side by side and agree)
(async () => {
  fs.mkdirSync(OUT, { recursive: true });
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(L.instrument(process.env.CART_FILE ? fs.readFileSync(process.env.CART_FILE, 'utf8') : L.cartSource(REPO), 1));
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  s.cmd(2); st = s.tick(0);
  s.cmd(46, 0); s.tick(0); s.cmd(47, 1); s.tick(0);
  if (process.env.LIGHT !== undefined) { s.cmd(70, +process.env.LIGHT); s.tick(0); }
  s.cmd(3, TIME); s.tick(0);
  const groundAt = (x, z) => { s.cmd(8, Math.floor(x), 0, Math.floor(z)); return s.tick(0).extra[1] + 1; };
  for (let i = 0; i < N; i++) {
    let x, z, yaw, pitch, y;
    if (SEQ === 'walk') { x = 17.5 + 0.5 * Math.sin(i * 0.05); z = 38.5 + i * 0.1; yaw = 235 + i * 1.0; pitch = -24; }   // along the sand of the west beach, turning toward the sea
    else if (SEQ === 'still') { x = 17.5; z = 44.5; yaw = 265; pitch = -24; }   // stands still: only the water moves
    else if (SEQ === 'noon') { x = 19.5; z = 46.5; yaw = 270 + i * 0.5; pitch = -14; }   // looking along the sun's path: glints (TIME=24000)
    else { x = 19.5; z = 46.5; yaw = 230 + i * 1.0; pitch = -22; }   // stands and turns
    y = groundAt(x, z);
    s.cmd(1, Math.round(x * 256), Math.round(y * 256), Math.round(z * 256), Math.round(yaw * 4096 / 360) * 16, Math.round(pitch * 1000 / 88) * 16);
    st = s.tick(0);
    if (i < FROM || i >= TO) continue;
    const fb = M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040);
    const lp = M.HEAPU8.slice(M._ec_light_plane(), M._ec_light_plane() + 23040);
    const dp = M.HEAPU8.slice(M._ec_display(), M._ec_display() + 3);
    const pal = M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64);
    const gl = M.HEAPU8.slice(M._ec_palette_glow(), M._ec_palette_glow() + 32);
    fs.writeFileSync(path.join(OUT, 'f' + String(i).padStart(3, '0') + '.frame'), Buffer.concat([fb, lp, dp, pal, gl].map((a) => Buffer.from(a))));
  }
  console.log('frames', N, 'last at', (st.px / 256).toFixed(1), (st.pz / 256).toFixed(1), 'yaw16', st.yaw16);
})().catch((e) => { console.error(e); process.exit(1); });
