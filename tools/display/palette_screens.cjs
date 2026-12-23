'use strict';
// palette_screens.cjs REPO OUTDIR [MODULE.js]  - the console's own board screens over a test cart in other palettes, as PNGs.
// The cart is console/tests/fixtures/scoreboard_v3_probe.ember with the v3 overlay (console/shared/scoreboard_v3.ember); the
// leaderboard is the harness's fake online board. One file per palette and state: <palette>_<state>.png (3x, nearest), the
// framebuffer drawn with the colours the console shows (ec_palette_rgba). Also <palette>_v2_<state>.png: the old overlay on the same
// colours, for the before and after. tools/display/palette_sheet.py joins them into a contact sheet.
const fs = require('fs');
const path = require('path');
const zlib = require('zlib');
const root = path.resolve(process.argv[2] || '.');
const outDir = path.resolve(process.argv[3] || '.');
const modulePath = path.resolve(process.argv[4] || path.join(root, 'web/console/ember_console.js'));
const H = require(path.join(root, 'console/tests/scoreboards/harness.cjs'));
const P = require(path.join(root, 'console/tests/scoreboards/palette_v3.cjs'));

function crc32(buf) {
  let c, crc = ~0;
  for (let n = 0; n < buf.length; n++) { c = (crc ^ buf[n]) & 255; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; crc = (crc >>> 8) ^ c; }
  return ~crc >>> 0;
}
function chunk(type, data) {
  const len = Buffer.alloc(4); len.writeUInt32BE(data.length);
  const td = Buffer.concat([Buffer.from(type), data]);
  const crc = Buffer.alloc(4); crc.writeUInt32BE(crc32(td));
  return Buffer.concat([len, td, crc]);
}
function png(w, h, rgb) {
  const raw = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0; y < h; y++) { raw[y * (w * 3 + 1)] = 0; rgb.copy(raw, y * (w * 3 + 1) + 1, y * w * 3, (y + 1) * w * 3); }
  const ihdr = Buffer.alloc(13); ihdr.writeUInt32BE(w, 0); ihdr.writeUInt32BE(h, 4); ihdr[8] = 8; ihdr[9] = 2;
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}
function frameRgb(M, fb, scale) {
  const p = M._ec_palette_rgba(), pal = M.HEAPU8.slice(p, p + 64);
  const W = 160 * scale, Hh = 144 * scale, out = Buffer.alloc(W * Hh * 3);
  for (let y = 0; y < Hh; y++) for (let x = 0; x < W; x++) {
    const v = fb[((y / scale) | 0) * 160 + ((x / scale) | 0)] & 15, o = (y * W + x) * 3;
    out[o] = pal[v * 4]; out[o + 1] = pal[v * 4 + 1]; out[o + 2] = pal[v * 4 + 2];
  }
  return png(W, Hh, out);
}

(async () => {
  const M = await H.openModule(modulePath);
  const { v3, v2 } = P.sources(root);
  fs.mkdirSync(outDir, { recursive: true });
  const want = (process.env.PALETTES || '1,3,4').split(',').map(Number);
  const states = (process.env.STATES || P.STATES.join(',')).split(',');
  let n = 0;
  for (const pal of [0].concat(want)) {
    for (const [tag, src] of [['', v3], ['v2_', v2]]) {
      if (pal === 0 && tag) continue;
      for (const st of states) {
        const d = P.drive(M, H, src, pal, st);
        fs.writeFileSync(path.join(outDir, P.PAL[pal] + '_' + tag + st + '.png'), frameRgb(M, d.c.fb(), 3));
        n++;
      }
    }
  }
  console.log('wrote ' + n + ' pictures to ' + outDir);
})().catch((e) => { console.error(e); process.exit(2); });
