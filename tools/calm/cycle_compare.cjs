#!/usr/bin/env node
// tools/calm/cycle_compare.cjs <REPO> <module.js> <OLD_RENDER_JS> <OUT_DIR> [frames] [cart[,cart]]   (carts: ids in console/carts, or a path to an .ember file)
// Runs each cart for `frames` frames with a button presser and Calm on, twice: through the colour guard of OLD_RENDER_JS (before) and of this repo's
// web/console/render.js (after). Counts the pictures that Calm shows differently, and writes PNGs (the screen as the cart drew it, the screen Calm
// showed before, the screen Calm shows after) of the first frame where they differ, or of the middle frame when they never do. ASCII only.
'use strict';
const fs = require('fs'), path = require('path'), zlib = require('zlib');
const REPO = path.resolve(process.argv[2]), MODULE = path.resolve(process.argv[3]), OLD = path.resolve(process.argv[4]), OUT = path.resolve(process.argv[5]);
const FRAMES = parseInt(process.argv[6] || '600', 10), ONLY = process.argv[7] ? process.argv[7].split(',') : null;
const loadRender = (file) => { global.window = {}; global.location = { hash: '' };
  new Function(fs.readFileSync(path.join(REPO, 'web/console/display_presets.js'), 'ascii'))();
  new Function(fs.readFileSync(path.join(REPO, 'web/console/display.js'), 'ascii'))();
  new Function(fs.readFileSync(file, 'ascii'))(); return window.EP.Render; };
const RNEW = loadRender(path.join(REPO, 'web/console/render.js')); const ROLD = loadRender(OLD);
const L = require(path.join(REPO, 'console/tests/cairnlight_lib.cjs'));
function crc(b) { let c, t = crc.t; if (!t) { t = crc.t = new Int32Array(256); for (let n = 0; n < 256; n++) { c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; t[n] = c; } } c = -1; for (const x of b) c = t[(c ^ x) & 255] ^ (c >>> 8); return (c ^ -1) >>> 0; }
function png(w, h, rgb) { const raw = Buffer.alloc((w * 3 + 1) * h); for (let y = 0; y < h; y++) { raw[y * (w * 3 + 1)] = 0; rgb.copy(raw, y * (w * 3 + 1) + 1, y * w * 3, (y + 1) * w * 3); }
  const ch = (t, d) => { const b = Buffer.alloc(12 + d.length); b.writeUInt32BE(d.length, 0); b.write(t, 4, 'ascii'); d.copy(b, 8); b.writeUInt32BE(crc(b.subarray(4, 8 + d.length)), 8 + d.length); return b; };
  const ih = Buffer.alloc(13); ih.writeUInt32BE(w, 0); ih.writeUInt32BE(h, 4); ih[8] = 8; ih[9] = 2;
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), ch('IHDR', ih), ch('IDAT', zlib.deflateSync(raw)), ch('IEND', Buffer.alloc(0))]); }
function rgb(fb, pal, scale) { const w = 160 * scale, h = 144 * scale, o = Buffer.alloc(w * h * 3); for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) { const i = fb[((y / scale) | 0) * 160 + ((x / scale) | 0)] & 15, j = (y * w + x) * 3; o[j] = pal[i * 4]; o[j + 1] = pal[i * 4 + 1]; o[j + 2] = pal[i * 4 + 2]; } return o; }
function display(M) { const p = M._ec_display(), b = M.HEAPU8.subarray(p, p + 16); let plane = null; if (b[2]) { const q = M._ec_light_plane(); plane = M.HEAPU8.slice(q, q + 23040); } return { level: b[1], plane }; }
let held = 0;
function mask(f, rng) { if (f % 8 === 0) { const r = rng(); held = r < 0.25 ? (1 << 4) : r < 0.35 ? (1 << 9) : (1 << ((rng() * 14) | 0)) | (r < 0.7 ? 1 << ((rng() * 4) | 0) : 0); if (r > 0.9) held = 0; } return held; }
function lcg(seed) { let s = seed >>> 0; return () => { s = (Math.imul(s, 1664525) + 1013904223) >>> 0; return s / 4294967296; }; }
(async () => {
  const M = await L.openModule(MODULE);
  fs.mkdirSync(OUT, { recursive: true });
  const dir = path.join(REPO, 'console', 'carts');
  const list = (ONLY || fs.readdirSync(dir).filter((f) => f.endsWith('.ember')).map((f) => f.slice(0, -6))).map((c) => c.endsWith('.ember') ? { id: path.basename(c, '.ember'), file: c } : { id: c, file: path.join(dir, c + '.ember') });
  for (const { id, file } of list) {
    const s = new L.Sess(M); s.start(fs.readFileSync(file, 'utf8'), 42);
    const gn = RNEW.createColourGuard(), go = ROLD.createColourGuard(), rng = lcg(7);
    let shownN = null, shownO = null, diff = 0, first = -1, heldN = 0, heldO = 0, chN = 0, chO = 0, shot = null, mid = null, prevFb = null;
    for (let f = 0; f < FRAMES; f++) {
      s.tick(mask(f, rng)); gn.tick(1); go.tick(1);
      const fb = s.fb().slice(), d = display(M), pal = s.palette().slice();
      const aN = gn.check(fb, d.plane, pal, d.level), aO = go.check(fb, d.plane, pal, d.level);
      if (aN) { shownN = fb; chN++; } else heldN++;
      if (aO) { shownO = fb; chO++; } else heldO++;
      if (!shownN) shownN = fb; if (!shownO) shownO = fb;
      let same = true; for (let i = 0; i < fb.length; i++) if (shownN[i] !== shownO[i]) { same = false; break; }
      if (!same) { diff++; if (!shot) { first = f; shot = { fb, o: shownO.slice(), n: shownN.slice(), pal }; } }
      if (f === (FRAMES >> 1)) mid = { fb, o: shownO.slice(), n: shownN.slice(), pal };
    }
    const sel = shot || mid;
    const w = 320, h = 288, out = Buffer.alloc(w * 3 * 3 * h);
    [sel.fb, sel.o, sel.n].forEach((f, k) => { const p = rgb(f, sel.pal, 2); for (let y = 0; y < h; y++) p.copy(out, (y * w * 3 + k * w) * 3, y * w * 3, (y + 1) * w * 3); });
    fs.writeFileSync(path.join(OUT, id + '.png'), png(w * 3, h, out));
    console.log(id.padEnd(16), 'frames', FRAMES, 'held before', String(heldO).padStart(4), 'after', String(heldN).padStart(4), 'pictures shown differently:', String(diff).padStart(4), shot ? 'first at frame ' + first : '(png: frame ' + (FRAMES >> 1) + ')');
  }
})();
