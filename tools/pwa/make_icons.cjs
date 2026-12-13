#!/usr/bin/env node
// Draws the Ember Pocket app icons (tools/pwa/icons/*.png) from the console's own look: the flame of the page's wordmark
// (the two paths of the .flame svg in web/console/index.html) on the handheld's dark bezel, with the page's palette.
// Plain RGBA PNGs written with node's zlib, no image library and no third-party art or font.
//   node tools/pwa/make_icons.cjs            write the four icons
//   node tools/pwa/make_icons.cjs --check    exit 1 unless the committed icons hold the pixels this script draws (within 2 per channel)
// Icons: icon-192.png and icon-512.png (purpose any: a rounded tile, transparent corners), icon-maskable-512.png (full-bleed, the flame inside
// the 80 percent safe circle), apple-touch-icon.png (180, opaque and full-bleed: iOS rounds it itself).
'use strict';
const fs = require('fs');
const path = require('path');
const zlib = require('zlib');

const BEZEL = [0x16, 0x1a, 0x22];          // console.css --bezel in the dark theme
const WELL = [0x0c, 0x0e, 0x12];           // --dpad, the darkest panel colour
const FLAME = [0xd4, 0x40, 0x1c];          // --accent and the wordmark flame
const CORE = [0xff, 0xb5, 0x3d];           // --stripe-2 and the wordmark flame's core
const GLOW = [0xff, 0x6a, 0x2a];           // --led-on

const OUTER = [
  ['M', 12, 1], ['C', 13, 7, 20, 10, 20, 19], ['A', 12, 19, 8, 0, Math.PI],
  ['C', 4, 15, 6, 13, 7, 11], ['C', 8, 13, 9, 14, 10, 14], ['C', 10, 10, 9, 6, 12, 1]
];
const INNER = [
  ['M', 12, 14], ['C', 13, 17, 16, 18, 16, 22], ['A', 12, 22, 4, 0, Math.PI],
  ['C', 8, 20, 9, 19, 10, 18], ['C', 11, 19, 11, 19, 12, 19], ['C', 11.5, 17, 11.5, 16, 12, 14]
];
const GLYPH_CENTRE = [12, 14];             // the middle of the flame's 16 by 26 box, in the svg's units

function flatten(path) {
  const pts = [];
  let cur = null;
  for (const seg of path) {
    if (seg[0] === 'M') { cur = [seg[1], seg[2]]; pts.push(cur); continue; }
    if (seg[0] === 'C') {
      const [x1, y1, x2, y2, x3, y3] = seg.slice(1), [x0, y0] = cur;
      for (let i = 1; i <= 24; i++) {
        const t = i / 24, u = 1 - t;
        pts.push([u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3, u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3]);
      }
      cur = [x3, y3];
    } else {                                // a half circle from angle a0 to a1 through the positive angles (y down: through the bottom)
      const [cx, cy, r, a0, a1] = seg.slice(1);
      for (let i = 1; i <= 48; i++) { const a = a0 + (a1 - a0) * i / 48; pts.push([cx + r * Math.cos(a), cy + r * Math.sin(a)]); }
      cur = pts[pts.length - 1];
    }
  }
  return pts;
}

function inside(poly, x, y) {
  let c = false;
  for (let i = 0, j = poly.length - 1; i < poly.length; j = i++) {
    const xi = poly[i][0], yi = poly[i][1], xj = poly[j][0], yj = poly[j][1];
    if ((yi > y) !== (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) c = !c;
  }
  return c;
}

const SAMPLES = 4;
// coverage 0..1 of a shape over the pixel (px, py): the four corners and the middle when they agree, else SAMPLES x SAMPLES points
function coverage(test, px, py) {
  const probe = [test(px, py), test(px + 1, py), test(px, py + 1), test(px + 1, py + 1), test(px + 0.5, py + 0.5)];
  if (probe.every((v) => v === probe[0])) return probe[0] ? 1 : 0;
  let n = 0;
  for (let sy = 0; sy < SAMPLES; sy++) for (let sx = 0; sx < SAMPLES; sx++) if (test(px + (sx + 0.5) / SAMPLES, py + (sy + 0.5) / SAMPLES)) n++;
  return n / (SAMPLES * SAMPLES);
}

const mix = (a, b, t) => [a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t];

// size: edge in pixels; rounded: a tile with transparent corners (else full-bleed)
function draw(size, rounded) {
  const px = Buffer.alloc(size * size * 4);
  const scale = 0.0265 * size;             // the flame is 69 percent of the tile tall; its far corner is 0.344 of the size from the middle, inside the maskable safe circle (0.4)
  const toGlyph = (x, y) => [GLYPH_CENTRE[0] + (x - size / 2) / scale, GLYPH_CENTRE[1] + (y - size / 2) / scale];
  const outer = flatten(OUTER), inner = flatten(INNER);
  const radius = 0.22 * size, half = size / 2;
  const tile = (x, y) => {
    if (!rounded) return true;
    const dx = Math.max(Math.abs(x - half) - (half - radius), 0), dy = Math.max(Math.abs(y - half) - (half - radius), 0);
    return dx * dx + dy * dy <= radius * radius;
  };
  const flameAt = (poly) => (x, y) => { const g = toGlyph(x, y); return inside(poly, g[0], g[1]); };
  const outerAt = flameAt(outer), innerAt = flameAt(inner);
  const gx = half, gy = half + 0.03 * size;  // the glow sits low, where the flame's body is
  for (let y = 0; y < size; y++) {
    for (let x = 0; x < size; x++) {
      const alpha = rounded ? coverage(tile, x, y) : 1;
      let rgb = BEZEL;
      const dist = Math.hypot(x + 0.5 - gx, y + 0.5 - gy) / (0.5 * size);
      if (dist < 1) rgb = mix(rgb, mix(GLOW, FLAME, 0.4), 0.34 * (1 - dist) * (1 - dist));
      const edge = Math.min(x + 0.5, y + 0.5, size - x - 0.5, size - y - 0.5);
      if (!rounded) rgb = mix(rgb, WELL, Math.max(0, 1 - edge / (0.18 * size)) * 0.55);   // a darker rim toward the corners
      const g = toGlyph(x + 0.5, y + 0.5);
      if (g[0] > 3 && g[0] < 21 && g[1] > 0 && g[1] < 28) {
        const body = coverage(outerAt, x, y);
        if (body > 0) { rgb = mix(rgb, FLAME, body); rgb = mix(rgb, CORE, coverage(innerAt, x, y)); }
      }
      const o = (y * size + x) * 4;
      px[o] = Math.round(rgb[0]); px[o + 1] = Math.round(rgb[1]); px[o + 2] = Math.round(rgb[2]); px[o + 3] = Math.round(255 * alpha);
    }
  }
  return px;
}

const crcTable = new Int32Array(256).map((_, n) => { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; return c; });
function crc32(buf) { let c = -1; for (const b of buf) c = crcTable[(c ^ b) & 255] ^ (c >>> 8); return (c ^ -1) >>> 0; }
function chunk(type, data) {
  const out = Buffer.alloc(12 + data.length);
  out.writeUInt32BE(data.length, 0); out.write(type, 4, 'latin1'); data.copy(out, 8);
  out.writeUInt32BE(crc32(out.subarray(4, 8 + data.length)), 8 + data.length);
  return out;
}
function encode(size, px) {
  const head = Buffer.alloc(13);
  head.writeUInt32BE(size, 0); head.writeUInt32BE(size, 4); head[8] = 8; head[9] = 6;   // 8 bit RGBA, no interlace
  const raw = Buffer.alloc(size * (size * 4 + 1));
  for (let y = 0; y < size; y++) px.copy(raw, y * (size * 4 + 1) + 1, y * size * 4, (y + 1) * size * 4);   // filter byte 0 on every row
  return Buffer.concat([Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]), chunk('IHDR', head), chunk('IDAT', zlib.deflateSync(raw, { level: 9 })), chunk('IEND', Buffer.alloc(0))]);
}

// the pixels of a PNG this script wrote (filter 0 rows); throws on anything else
function decode(file) {
  const png = fs.readFileSync(file);
  const size = png.readUInt32BE(16);
  const idat = [];
  for (let at = 8; at < png.length;) { const len = png.readUInt32BE(at), type = png.toString('latin1', at + 4, at + 8); if (type === 'IDAT') idat.push(png.subarray(at + 8, at + 8 + len)); at += 12 + len; }
  const raw = zlib.inflateSync(Buffer.concat(idat)), px = Buffer.alloc(size * size * 4);
  for (let y = 0; y < size; y++) { if (raw[y * (size * 4 + 1)] !== 0) throw new Error(file + ': not a filter 0 PNG'); raw.copy(px, y * size * 4, y * (size * 4 + 1) + 1, (y + 1) * (size * 4 + 1)); }
  return { size, px };
}

const ICONS = [['icon-192.png', 192, true], ['icon-512.png', 512, true], ['icon-maskable-512.png', 512, false], ['apple-touch-icon.png', 180, false]];
function main() {
  const dir = path.join(__dirname, 'icons');
  const check = process.argv.includes('--check');
  let bad = 0;
  for (const [name, size, rounded] of ICONS) {
    const px = draw(size, rounded), file = path.join(dir, name);
    if (check) {
      let ok = false;
      try { const have = decode(file); ok = have.size === size && have.px.every((v, i) => Math.abs(v - px[i]) <= 2); } catch (e) { console.error(String(e.message || e)); }
      if (!ok) { console.error('::error::tools/pwa/icons/' + name + ' is not what tools/pwa/make_icons.cjs draws; run node tools/pwa/make_icons.cjs'); bad = 1; }
    } else {
      fs.mkdirSync(dir, { recursive: true });
      fs.writeFileSync(file, encode(size, px));
      console.log('wrote tools/pwa/icons/' + name);
    }
  }
  process.exit(bad);
}
if (require.main === module) main();
module.exports = { draw, encode, decode, ICONS };
