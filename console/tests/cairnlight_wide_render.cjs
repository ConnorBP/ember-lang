#!/usr/bin/env node
// cairnlight_wide_render.cjs <REPO> <module.js> <OUT_DIR> [scene,scene,...] [--world N]
// The same for the wide island (world 1 by default); the scenes are in cairnlight_wide_scenes.cjs.
// Renders CAIRNLIGHT screens to PNG (the console palette, 4x, nearest neighbour) and a contact sheet sheet.png: the title, the island from several
// places, the cave, mining, placing and the goal text. The player is put in place by the test driver (cairnlight_lib.cjs); the picture is
// whatever the cart draws for real. Writes only into OUT_DIR. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');

const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const OUT = path.resolve(process.argv[4] || '.');
const ONLY = process.argv[5] && !process.argv[5].startsWith('--') ? process.argv[5].split(',') : null;

// a scene: where the player stands (block units, y is the feet), which way, the clock, what is in the satchel, what the player is doing
// yaw and pitch are in degrees (yaw 0 looks along +z, 90 along +x); mask/axes are held for `hold` ticks
const SCENES = require('./cairnlight_wide_scenes.cjs');


(async () => {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  const wi = process.argv.indexOf('--world');
  const cart = L.instrument(L.cartSource(REPO), wi > 0 ? +process.argv[wi + 1] : 1);
  fs.mkdirSync(OUT, { recursive: true });
  const pal = (() => { s.start(cart); return s.palette(); })();
  // build the world once: tick until the title shows
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  const frames = [];
  const worldHash = s.worldHash();
  for (const sc of SCENES) {
    if (ONLY && !ONLY.includes(sc.name)) continue;
    if (sc.title) {
      for (let i = 0; i < sc.ticks; i++) st = s.tick(0);
    } else {
      s.cmd(2); st = s.tick(0);
      s.cmd(46, sc.hints ? 1 : 0); s.tick(0); s.cmd(47, sc.view === undefined ? 2 : sc.view); s.tick(0);
      if (sc.at[1] === 'g') { s.cmd(8, Math.floor(sc.at[0]), 0, Math.floor(sc.at[2])); const q = s.tick(0).extra; sc.at = [sc.at[0], q[1] + 1, sc.at[2]]; }
      s.cmd(1, Math.round(sc.at[0] * 256), Math.round(sc.at[1] * 256), Math.round(sc.at[2] * 256), Math.round(sc.yaw * 4096 / 360) * 16, Math.round(sc.pitch * 1000 / 88) * 16); st = s.tick(0);
      if (sc.time !== undefined) { s.cmd(3, sc.time); s.tick(0); }
      (sc.crit || []).forEach((c) => { s.cmd(22, c[0], c[1], c[2], c[3]); s.tick(0); });
      (sc.give || []).forEach((g) => { s.cmd(4, g[0], g[1], g[2]); s.tick(0); });
      (sc.cmds || []).forEach((c) => { s.cmd(...c); s.tick(0); });
      if (sc.done !== undefined) { s.cmd(7, sc.done, 0); s.tick(0); }
      if (sc.lit) { s.cmd(7, 63, 1); s.tick(0); }
      for (let i = 0; i < 12; i++) st = s.tick(0);       // settle onto the ground
      for (let i = 0; i < (sc.hold || 0); i++) st = s.tick(sc.mask || 0);
      if (sc.ledger) { s.cmd(5, 4); st = s.tick(0); st = s.tick(0); }
      if (sc.pause) { s.cmd(5, 3); st = s.tick(0); st = s.tick(0); }
    }
    const fb = s.fb();
    fs.writeFileSync(path.join(OUT, sc.name + '.png'), L.png(fb, pal, 4));
    frames.push({ name: sc.name, fb });
    console.log(sc.name, 'units', s.units, 'pos', (st.px / 256).toFixed(1), (st.py / 256).toFixed(1), (st.pz / 256).toFixed(1));
  }
  // the contact sheet: 4 columns of 160 x 144 at 2x with a gap
  const cols = 4, sc2 = 2, gap = 4, w = 160 * sc2, h = 144 * sc2;
  const rows = Math.ceil(frames.length / cols);
  const SW = cols * (w + gap) + gap, SH = rows * (h + gap) + gap;
  const big = new Uint8Array(SW * SH).fill(0);
  frames.forEach((f, i) => {
    const ox = gap + (i % cols) * (w + gap), oy = gap + ((i / cols) | 0) * (h + gap);
    for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) big[(oy + y) * SW + ox + x] = f.fb[((y / sc2) | 0) * 160 + ((x / sc2) | 0)];
  });
  // reuse the png writer on a wider buffer: it assumes 160 wide, so write a tiny dedicated path
  const zlib = require('zlib');
  const raw = Buffer.alloc((SW * 3 + 1) * SH);
  let o = 0;
  for (let y = 0; y < SH; y++) { raw[o++] = 0; for (let x = 0; x < SW; x++) { const c = big[y * SW + x] & 15; raw[o++] = pal[c * 4]; raw[o++] = pal[c * 4 + 1]; raw[o++] = pal[c * 4 + 2]; } }
  const crcT = (() => { const t = new Uint32Array(256); for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; t[n] = c >>> 0; } return t; })();
  const crc = (b) => { let c = 0xffffffff; for (let i = 0; i < b.length; i++) c = crcT[(c ^ b[i]) & 255] ^ (c >>> 8); return (c ^ 0xffffffff) >>> 0; };
  const chunk = (t, d) => { const l = Buffer.alloc(4); l.writeUInt32BE(d.length); const td = Buffer.concat([Buffer.from(t), d]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([l, td, c]); };
  const ih = Buffer.alloc(13); ih.writeUInt32BE(SW, 0); ih.writeUInt32BE(SH, 4); ih[8] = 8; ih[9] = 2;
  fs.writeFileSync(path.join(OUT, 'sheet.png'), Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ih), chunk('IDAT', zlib.deflateSync(raw, { level: 9 })), chunk('IEND', Buffer.alloc(0))]));
  console.log('world hash', worldHash.toString(16), 'sheet', SW + 'x' + SH);
})().catch((e) => { console.error(e); process.exit(1); });
