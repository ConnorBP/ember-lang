#!/usr/bin/env node
// make_cairnlight_tone.cjs [--check] [REPO]
// Works out CAIRNLIGHT's table of hues (GL_TONE in console/carts/cairnlight/gpu.ember) from the palette in looks.ember and writes it between the two marks there; --check only
// compares (exit 1 when the cart's table is not the palette's). Run it, then tools/bundle_carts.cjs, whenever a colour of the palette changes.
// The table: for a haze of colour F, a step k (0 to 7) and a colour c, the palette colour that stands for c when k sevenths of what one sees are F. The shader works out how
// light the pixel is by itself and takes only the hue from here, at the very same brightness, so a step is hard to see. One number holds eight colours, the lowest 4 bits first.
// Rows: the hazes that the sky has at the horizon and behind a silhouette, the water (TIDE), and for AMBER no haze but the light of a lamp. ASCII only, Node only.
'use strict';
const fs = require('fs');
const path = require('path');
const args = process.argv.slice(2), check = args.includes('--check');
const REPO = path.resolve(args.find((a) => !a.startsWith('--')) || path.join(__dirname, '..'));
const GPU = path.join(REPO, 'console', 'carts', 'cairnlight', 'gpu.ember');
const looks = fs.readFileSync(path.join(REPO, 'console', 'carts', 'cairnlight', 'looks.ember'), 'utf8');
const names = [], rgb = [];
for (const m of looks.slice(looks.indexOf('palette(r"""')).split('"""')[1].matchAll(/([0-9a-f]{6})(?:\*\d+)?:([A-Z]+)/g)) { rgb.push([0, 2, 4].map((i) => parseInt(m[1].slice(i, i + 2), 16))); names.push(m[2]); }
if (rgb.length !== 16) throw new Error('the palette of looks.ember was not found');
const C = Object.fromEntries(names.map((n, i) => [n, i]));
const lum = (p) => 0.3 * p[0] + 0.59 * p[1] + 0.11 * p[2];
// 0 the greys and blues, 1 the greens, 2 the browns
const family = (c) => (c === C.MOSS || c === C.LICHEN ? 1 : [C.CINDER, C.EMBER, C.TIMBER, C.SAND].includes(c) ? 2 : 0);
// the palette colour that comes nearest to a mixture at the mixture's own brightness; a glowing colour is never taken, `weigh` says how much a colour's distance counts
function near(mix, weigh, c) {
  const l = lum(mix);
  let best = Infinity, q = c;
  for (let j = 0; j < 16; j++) {
    const r = l / lum(rgb[j]);
    if (r > 1.02 || j === C.FLAME || j === C.AMBER) continue;
    const e = weigh(j) * [0.3, 0.59, 0.4].reduce((s, w, i) => s + w * (rgb[j][i] * r - mix[i]) ** 2, 0);
    if (e < best) { best = e; q = j; }
  }
  return q;
}
function haze(F, c, k) {
  if (k === 0) return c;
  const a = k / 7, sea = F === C.TIDE, lit = 0.7, thick = sea ? 0.5 : 0.9;
  const mix = rgb[c].map((v, i) => v * lit * (1 - a) * (i === 0 && sea ? 1 - 0.2 * Math.min(2 * a, 1) : 1) + rgb[F][i] * thick * a);   // the water takes the red away first
  return near(mix, (j) => {
    if (sea && j === C.FROST) return Infinity;                                       // in the water a grey is a blue grey
    if (j === c) return sea ? 0.15 : 0.35;                                           // the colour itself stays as long as it can
    if (!sea && family(c) !== 0 && family(j) === family(c)) return 0.15;             // a green stays green, a brown brown
    return family(j) !== 0 && family(j) !== family(c) && j !== F && !(sea && c === C.SAND && j === C.LICHEN) ? 4 : 1;
  }, c);
}
const lamp = (c, k) => (k === 0 ? c : near(rgb[c].map((v, i) => v * 0.6 * [1 + 0.6 * k / 7, 1 - 0.12 * k / 7, 1 - 0.7 * k / 7][i]), (j) => (j === c ? 0.35 : 1), c));
const rows = ['MIST', 'TIDE', 'SAND', 'TIMBER', 'EMBER', 'CINDER', 'AMBER'];
const nums = [];
for (const r of rows) for (let k = 0; k < 8; k++) for (const h of [0, 8]) {
  let v = 0;
  for (let i = 7; i >= 0; i--) v = v * 16 + (r === 'AMBER' ? lamp(h + i, k) : haze(C[r], h + i, k));
  nums.push('0x' + v.toString(16).padStart(8, '0'));
}
let text = '// (made by tools/make_cairnlight_tone.cjs from the palette: do not edit)\nconst GL_TONE_ROW: i64[' + rows.length + '] = [' + rows.map((r) => C[r]).join(', ') + '];   // ' + rows.join(', ') + '\nconst GL_TONE: i64[' + nums.length + '] = [\n';
for (let i = 0; i < nums.length; i += 16) text += '    ' + nums.slice(i, i + 16).join(', ') + (i + 16 < nums.length ? ',' : '') + '\n';
text += '];\nconst GL_LUM: i64[16] = [' + rgb.map((p) => Math.round(lum(p))).join(', ') + '];   // how light each colour is, 0 to 255\n// (end of the table)\n';
const src = fs.readFileSync(GPU, 'utf8');
const a = src.indexOf('// (made by tools/make_cairnlight_tone.cjs'), end = '// (end of the table)\n', b = src.indexOf(end);
if (a < 0 || b < a) throw new Error('the marks of the table are not in gpu.ember');
if (src.slice(a, b + end.length) === text) { console.log('cairnlight tone: the table is the palette\'s (' + nums.length + ' numbers)'); process.exit(0); }
if (check) { console.log('cairnlight tone: FAIL: gpu.ember holds another table; run node tools/make_cairnlight_tone.cjs'); process.exit(1); }
fs.writeFileSync(GPU, src.slice(0, a) + text + src.slice(b + end.length));
console.log('cairnlight tone: wrote ' + nums.length + ' numbers');
