#!/usr/bin/env node
// cairnlight_shade_fade_test.cjs <REPO> <module.js>   (CART_FILE=path runs another bundled cart: the cart before this change must FAIL it)
// The shade's cooler hue (gpu.ember, `sunny`) comes in with the ordered dither as the evening sun grows weak, not at one line: on the meadow's turf the share of the lit
// green (LICHEN against its shade, MOSS) is the same by day and falls by a good part well before the sun is down. Before, it stayed put and then fell off a cliff in one go.
// ASCII only. Prints "cairnlight_shade_fade_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
process.env.GPU_PATH = '1';
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); return !!c; };
const C_MOSS = 4, C_LICHEN = 14;
(async () => {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(L.instrument(process.env.CART_FILE ? fs.readFileSync(process.env.CART_FILE, 'utf8') : L.cartSource(REPO), 1));
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(46, 0); s.tick(0); s.cmd(47, 1); s.tick(0);
  s.cmd(8, 60, 0, 68); const q = s.tick(0).extra;
  s.cmd(1, Math.round(60.5 * 256), Math.round((q[1] + 1) * 256), Math.round(68.5 * 256), Math.round(180 * 4096 / 360) * 16, Math.round(-4 * 1000 / 88) * 16); s.tick(0);
  const share = (t) => {
    s.cmd(3, t); for (let i = 0; i < 40; i++) s.tick(0);   // the sun's map is rebuilt a row a tick
    const fb = M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040);
    let a = 0, b = 0;
    for (let y = 96; y < 134; y++) for (let x = 0; x < 160; x++) { const c = fb[y * 160 + x] & 15; if (c === C_LICHEN) a++; else if (c === C_MOSS) b++; }
    return { n: a + b, v: a / Math.max(a + b, 1) };
  };
  share(25700);   // the first map of the sun's direction
  const noon = share(25800), early = share(26000), late = share(26200);
  console.log('lit share of the turf: ' + noon.v.toFixed(2) + ' (25800), ' + early.v.toFixed(2) + ' (26000), ' + late.v.toFixed(2) + ' (26200)');
  check(noon.n > 1500 && noon.v > 0.8, 'shade fade: the turf is in view and lit before the evening (' + noon.n + ' pixels)');
  check(late.v < noon.v - 0.15, 'shade fade: the shade hue has come in by dither well before sunset (' + late.v.toFixed(2) + ' against ' + noon.v.toFixed(2) + ')');
  check(late.v < early.v && early.v < noon.v + 0.01, 'shade fade: and it grows steadily (' + early.v.toFixed(2) + ' then ' + late.v.toFixed(2) + ')');
  if (failures) { console.log('cairnlight_shade_fade_test: ' + failures + ' FAILED'); process.exit(1); }
  console.log('cairnlight_shade_fade_test: PASS');
})().catch((e) => { console.error(e); process.exit(1); });
