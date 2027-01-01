#!/usr/bin/env node
// tools/calm/flash_scan.cjs <REPO> <ember_console.js> [frames] [only,carts]
// Which bundled carts reverse the colour of a large part of the screen faster than three flashes a second, with Calm off?
// Runs every console/carts/*.ember on the web module for `frames` frames (default 1800 = 30 s) twice: with no input and with a
// pseudo-random button presser (every picture that changed), measures every presented picture with the Calm colour guard's detector (render.js,
// createColourGuard({measureOnly})) and prints, per cart, the most reversals in any 60 frames, the same for the saturated red
// ones, and a verdict. Reads only; writes nothing. ASCII only.
'use strict';
const fs = require('fs'), path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const FRAMES = parseInt(process.argv[4] || '1800', 10);
const ONLY = process.argv[5] ? process.argv[5].split(',') : null;
global.window = {}; global.location = { hash: '' };
new Function(fs.readFileSync(path.join(REPO, 'web/console/display_presets.js'), 'ascii'))();
new Function(fs.readFileSync(path.join(REPO, 'web/console/display.js'), 'ascii'))();
new Function(fs.readFileSync(path.join(REPO, 'web/console/render.js'), 'ascii'))();
const R = window.EP.Render;
const L = require(path.join(REPO, 'console/tests/cairnlight_lib.cjs'));
// the real EP.Render with Calm on, on a pipe that only counts: how many pictures does Calm hold back (r.held)?
window.EPD.create = function () { return { gl: { isContextLost: () => false }, setPalette() {}, setLook() {}, draw() {}, status: () => ({}) }; };
const fakeEl = () => ({ parentNode: { insertBefore() {} }, addEventListener() {}, style: { setProperty() {} }, classList: { toggle() {} }, getAttribute: () => null, setAttribute() {}, className: '', width: 160, height: 144 });
function display(M) {              // as web/console/app.js display() reads the cart's display block: backlight level and light plane
  const p = M._ec_display(), b = M.HEAPU8.subarray(p, p + 16);
  let plane = null;
  if (b[2]) { const q = M._ec_light_plane(); plane = M.HEAPU8.slice(q, q + 23040); }
  return { level: b[1], plane };
}

let held = 0;
function mask(mode, f, rng) {          // 0: nothing; 1: a button presser: A and Start taps, then a random one or two buttons held for 8 frames
  if (mode === 0) return 0;
  if (f % 8 === 0) {
    const r = rng();
    held = r < 0.25 ? (1 << 4) : r < 0.35 ? (1 << 9) : (1 << ((rng() * 14) | 0)) | (r < 0.7 ? 1 << ((rng() * 4) | 0) : 0);
    if (r > 0.9) held = 0;
  }
  return held;
}
function lcg(seed) { let s = seed >>> 0; return () => { s = (Math.imul(s, 1664525) + 1013904223) >>> 0; return s / 4294967296; }; }

(async () => {
  const M = await L.openModule(MODULE);
  const dir = path.join(REPO, 'console', 'carts');
  const ids = fs.readdirSync(dir).filter((f) => f.endsWith('.ember')).map((f) => f.slice(0, -6)).filter((id) => !ONLY || ONLY.includes(id)).sort();
  const rows = [];
  for (const id of ids) {
    const src = require('../../console/tests/cart_text.cjs').readCartFile(path.join(dir, id + '.ember'));
    const row = { id, best: 0, bestRed: 0, held: 0, err: '' };
    for (const mode of [0, 1]) {
      let s;
      try {
        s = new L.Sess(M);
        s.start(src, 42);
        const g = R.createColourGuard({ measureOnly: true }), ge = R.createColourGuard();   // ge: the real guard on the same pictures (how many it would hold)
        const ev = [], evRed = [];
        const rng = lcg(7 + mode);
        const rr = window.EP.Render.create(fakeEl(), fakeEl());
        rr.setPalette(s.palette()); rr.resize(480, 432); rr.setCalm(true);
        let lastFb = null, lastLevel = -1, lastPlane = null, lights = 0;
        for (let f = 0; f < FRAMES; f++) {
          s.tick(mask(mode, f, rng));
          ge.tick(1); rr.clock(1);
          const fb = s.fb(), d = display(M);
          rr.syncPalette(s.palette(), window.EPD.DEFAULT_GLOW, f === 0);
          rr.draw(fb, d);                                       // the real thing, Calm on
          if (d.level !== 100 || d.plane) lights++;
          let same = lastFb !== null && d.level === lastLevel && !!d.plane === !!lastPlane;
          if (same) for (let i = 0; i < fb.length; i++) if (fb[i] !== lastFb[i]) { same = false; break; }
          if (same && d.plane) for (let i = 0; i < 23040; i++) if (d.plane[i] !== lastPlane[i]) { same = false; break; }
          lastFb = fb; lastLevel = d.level; lastPlane = d.plane;
          if (same) continue;
          g.check(fb, d.plane, s.palette(), d.level); ge.check(fb, d.plane, s.palette(), d.level);
          if (g.lastReversals * R.CG.AREA_DIV >= R.CG.N) ev.push(f);
          if (g.lastRedReversals * R.CG.AREA_DIV >= R.CG.N) evRed.push(f);
        }
        const win = (a) => { let b = 0; for (let i = 0, j = 0; i < a.length; i++) { while (a[i] - a[j] >= 60) j++; b = Math.max(b, i - j + 1); } return b; };
        row.held += ge.held; row.heldR = (row.heldR || 0) + rr.held; row.lights = Math.max(row.lights || 0, lights);
        row.best = Math.max(row.best, win(ev)); row.bestRed = Math.max(row.bestRed, win(evRed));
      } catch (e) { row.err = String(e.message || e).slice(0, 80); }
    }
    rows.push(row);
    const verdict = row.err ? 'ERROR ' + row.err : row.best > 6 || row.bestRed > 4 ? 'FLASHES' : 'ok';
    console.log(id.padEnd(16), 'max reversals in 1 s:', String(row.best).padStart(3), ' red:', String(row.bestRed).padStart(3), ' held (guard/Render):', String(row.held).padStart(4), String(row.heldR).padStart(4), ' light frames:', String(row.lights).padStart(5), ' ', verdict);
  }
  console.log('flash_scan flashing: ' + (rows.filter((r) => r.best > 6 || r.bestRed > 4).map((r) => r.id).join(',') || 'none'));
console.log('flash_scan held by Calm: ' + (rows.filter((r) => r.held > 0 || r.heldR > 0).map((r) => r.id + '=' + r.held + '/' + r.heldR).join(',') || 'none'));
})();
