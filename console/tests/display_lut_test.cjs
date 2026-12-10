#!/usr/bin/env node
/* display_lut_test: the display look-up table and its page copies, in node (no browser).
   usage: node console/tests/display_lut_test.cjs [REPO_ROOT]
   Checks (docs/planning/plan_DISPLAY.md 11.4):
     - web/console/display.js is byte for byte tools/display/display.js; display_presets.js matches presets.json;
     - EP.Render.buildLut for every preset at floors 0 and 55 equals display_lut_vectors.json (made by ref.py);
     - the plane vector (cells, plane values, backlight -> expected RGB) equals the LUT rows;
     - LUT row 100 at floor 0 equals the palette bytes, so FX off at the default is today's picture;
     - gapEff and gauss9 equal their pinned values;
     - the dev mock's palette is the same palette (so a page on the mock shows the same LUT). */
'use strict';
const fs = require('fs'), path = require('path');
const root = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
let checks = 0, failed = 0;
function ok(cond, msg) { checks++; if (!cond) { failed++; console.log('FAIL ' + msg); } }
const rd = (p) => fs.readFileSync(path.join(root, p));

// the page copies
ok(Buffer.compare(rd('tools/display/display.js'), rd('web/console/display.js')) === 0, 'web/console/display.js differs from tools/display/display.js (run node tools/display/embed_web.cjs)');
const pj = JSON.parse(rd('tools/display/presets.json').toString('utf8'));
delete pj._doc;
global.window = {};
global.location = { hash: '' };
new Function(rd('web/console/display_presets.js').toString('ascii'))();       // sets window.EPD_PRESETS
ok(JSON.stringify(window.EPD_PRESETS) === JSON.stringify(pj), 'display_presets.js differs from presets.json (run node tools/display/embed_web.cjs)');
new Function(rd('web/console/display.js').toString('ascii'))();
new Function(rd('web/console/render.js').toString('ascii'))();
const R = window.EP.Render;
ok(typeof R.buildLut === 'function' && window.EPD && typeof window.EPD.create === 'function', 'EP.Render / EPD are loaded');

const V = JSON.parse(rd('console/tests/display_lut_vectors.json').toString('utf8'));
const pal = new Uint8Array(64);
V.palette.forEach((c, i) => c.forEach((v, k) => { pal[i * 4 + k] = v; }));
function fnv1a(b) { let h = 2166136261; for (let i = 0; i < b.length; i++) { h ^= b[i]; h = Math.imul(h, 16777619) >>> 0; } return h; }
const hex = (b, o, n) => Array.from(b.subarray(o, o + n)).map((x) => ('0' + x.toString(16)).slice(-2)).join('');

for (const name of pj.order) {
  for (const floor of [0, 55]) {
    const key = name + ':' + floor, want = V.luts[key];
    const lut = R.buildLut(pal, pj.presets[name], floor);
    ok(lut.length === 16 * 256 * 4, key + ' LUT size');
    ok(want && fnv1a(lut) === want.fnv, key + ' LUT fnv ' + (want && fnv1a(lut).toString(16)) + ' != ' + (want && want.fnv.toString(16)));
    for (const r of V.rows) ok(want && hex(lut, r * 64, 64) === want.rows[String(r)], key + ' row ' + r);
  }
  // row 100 at floor 0 is the palette, every channel; alpha is the accept value (255 on an index that does not bloom)
  const lut = R.buildLut(pal, pj.presets[name], 0);
  let same = true;
  for (let i = 0; i < 16; i++) for (let c = 0; c < 3; c++) if (lut[(100 * 16 + i) * 4 + c] !== pal[i * 4 + c]) same = false;
  ok(same, name + ': row 100 at floor 0 equals the palette bytes');
  ok(lut[3] === 255, name + ': VOID accepts bloom fully');
  // level 0 at floor 0 is black; the floor lifts it
  ok(hex(lut, 0, 3) === '000000' && hex(lut, 15 * 4, 3) === '000000', name + ': row 0 is black');
  const f55 = R.buildLut(pal, pj.presets[name], 55);
  ok(f55[(0 * 16 + 7) * 4] === Math.floor((pal[7 * 4] * 55 + 50) / 100), name + ': floor 55 lifts row 0');
}

// the light plane: a cell shows at its plane value when that is 0..100, else at the backlight; the expected RGB is the
// vectors' soft:0 row at that level (plan_DISPLAY.md 3). The same case is checked in C++ (lit.hpp) in the headless test.
{
  const P = V.plane, lut = R.buildLut(pal, pj.presets.soft, 0);
  ok(P && P.fb.length === P.plane.length && P.plane.length === P.rgb.length && P.rgb.length > 8, 'the plane vector is well formed');
  let bad = 0;
  P.fb.forEach((idx, i) => {
    const lv = P.plane[i] <= 100 ? P.plane[i] : P.level;
    if (hex(lut, (lv * 16 + idx) * 4, 3) !== P.rgb[i]) bad++;
  });
  ok(bad === 0, 'plane vector: ' + bad + ' cells differ from the LUT row at their level');
  ok(P.plane.includes(255) && P.plane.some((v) => v > 100 && v < 255) && P.plane.includes(0) && P.plane.includes(100), 'the plane vector covers ambient, above-100, 0 and 100');
}

// pins
for (const gap of Object.keys(V.gapEff)) for (const s of Object.keys(V.gapEff[gap])) {
  ok(Math.abs(R.gapEff(+gap, +s) - V.gapEff[gap][s]) < 1e-9, 'gapEff(' + gap + ', ' + s + ')');
}
for (const sg of Object.keys(V.gauss9)) {
  const g = R.gauss9(+sg);
  ok(g.length === 5 && g.every((v, i) => Math.abs(v - V.gauss9[sg][i]) < 1e-9), 'gauss9(' + sg + ')');
  ok(Math.abs(g[0] + 2 * (g[1] + g[2] + g[3] + g[4]) - 1) < 1e-12, 'gauss9(' + sg + ') sums to 1');
}
ok(R.gapEff(0.24, 2) === 0 && R.gapEff(0.24, 6) > 0.06, 'gapEff is off below 3x');

// the dev mock's palette is the page palette (the vectors come from the real ec_palette_rgba bytes)
const mock = rd('web/console/dev/mock_console.js').toString('ascii');
const m = mock.match(/const PALETTE = \[([^\]]*)\]/);
const mp = m ? m[1].match(/[0-9a-f]{6}/g) : [];
ok(mp.length === 16 && mp.every((h, i) => [0, 1, 2].every((k) => parseInt(h.slice(k * 2, k * 2 + 2), 16) === pal[i * 4 + k])), 'the mock palette equals the vectors palette');

console.log('display_lut_test: ' + checks + ' checks, ' + failed + ' failed');
console.log(failed ? 'display_lut_test: FAIL' : 'display_lut_test: PASS');
process.exit(failed ? 1 : 0);
