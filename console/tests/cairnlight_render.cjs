#!/usr/bin/env node
// cairnlight_render.cjs <REPO> <module.js> <OUT_DIR> [scene,scene,...]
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
const ONLY = process.argv[5] ? process.argv[5].split(',') : null;

// a scene: where the player stands (block units, y is the feet), which way, the clock, what is in the satchel, what the player is doing
// yaw and pitch are in degrees (yaw 0 looks along +z, 90 along +x); mask/axes are held for `hold` ticks
const SCENES = [
  { name: '01_title', title: true, ticks: 90 },
  { name: '02_spawn', at: [60.5, 17, 68.5], yaw: 0, pitch: 0, done: 0 },
  { name: '03_cairn_close', at: [60.5, 17, 72.5], yaw: 0, pitch: 25, done: 1 },
  { name: '04_giant_tree', at: [66.5, 17, 66.5], yaw: 50, pitch: 5 },
  { name: '05_hut', at: [76.5, 17, 69.5], yaw: 180, pitch: 15 },
  { name: '06_lake_shore', at: [75.5, 17, 76.5], yaw: 75, pitch: -8 },
  { name: '07_jetty', at: [74.5, 16, 82.5], yaw: 90, pitch: -10 },
  { name: '08_lookout', at: [89.5, 30, 62.5], yaw: 200, pitch: -10 },
  { name: '09_cave_mouth', at: [96.5, 17, 83.5], yaw: 90, pitch: 5 },
  { name: '10_tunnel', at: [102.5, 17, 83.5], yaw: 90, pitch: 0 },
  { name: '11_hall', at: [106.5, 17, 84.5], yaw: 100, pitch: 0 },
  { name: '12_deep_vein', at: [111.5, 17, 84.5], yaw: 90, pitch: 0 },
  { name: '13_from_afar', at: [60.5, 17, 68.5], yaw: 78, pitch: 10 },
  { name: '14_dusk', at: [60.5, 17, 68.5], yaw: 0, pitch: 5, time: 18200 },
  { name: '15_night', at: [60.5, 17, 68.5], yaw: 0, pitch: 5, time: 21000 },
  { name: '16_mining', at: [60.5, 17, 72.5], yaw: 0, pitch: -50, hold: 20, mask: 1 << 13 },
  { name: '17_placing', at: [60.5, 17, 72.5], yaw: 0, pitch: -40, give: [[0, 2, 8], [1, 1, 5]], hold: 6, mask: 1 << 12 },
  { name: '18_goal_bowl', at: [64.5, 22, 76.5], yaw: 300, pitch: -25, done: 15, give: [[0, 8, 1]] },
  { name: '19_lit', at: [60.5, 17, 68.5], yaw: 0, pitch: 12, lit: true },
  { name: '20_ledger', ledger: true, at: [60.5, 17, 68.5], yaw: 0, pitch: 0, done: 3 },
  { name: '21_pause', pause: true, at: [60.5, 17, 68.5], yaw: 0, pitch: 0 },
];

(async () => {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  const cart = L.instrument(L.cartSource(REPO));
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
      s.cmd(1, Math.round(sc.at[0] * 256), Math.round(sc.at[1] * 256), Math.round(sc.at[2] * 256), Math.round(sc.yaw * 4096 / 360) * 16, Math.round(sc.pitch * 1000 / 88) * 16); st = s.tick(0);
      if (sc.time !== undefined) { s.cmd(3, sc.time); s.tick(0); }
      (sc.give || []).forEach((g) => { s.cmd(4, g[0], g[1], g[2]); s.tick(0); });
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
