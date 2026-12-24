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
new Function(fs.readFileSync(path.join(REPO, 'web/console/display.js'), 'ascii'))();
new Function(fs.readFileSync(path.join(REPO, 'web/console/render.js'), 'ascii'))();
const R = window.EP.Render;
const L = require(path.join(REPO, 'console/tests/cairnlight_lib.cjs'));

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
    const src = fs.readFileSync(path.join(dir, id + '.ember'), 'utf8');
    const row = { id, best: 0, bestRed: 0, held: 0, err: '' };
    for (const mode of [0, 1]) {
      let s;
      try {
        s = new L.Sess(M);
        s.start(src, 42);
        const g = R.createColourGuard({ measureOnly: true }), ge = R.createColourGuard();   // ge: the real guard on the same pictures (how many it would hold)
        const ev = [], evRed = [];
        const rng = lcg(7 + mode);
        let lastFb = null;
        for (let f = 0; f < FRAMES; f++) {
          s.tick(mask(mode, f, rng));
          ge.tick(1);
          const fb = s.fb();
          let same = lastFb !== null;
          if (same) for (let i = 0; i < fb.length; i++) if (fb[i] !== lastFb[i]) { same = false; break; }
          lastFb = fb;
          if (same) continue;
          g.check(fb, null, s.palette(), 100); ge.check(fb, null, s.palette(), 100);
          if (g.lastReversals * R.CG.AREA_DIV >= R.CG.N) ev.push(f);
          if (g.lastRedReversals * R.CG.AREA_DIV >= R.CG.N) evRed.push(f);
        }
        const win = (a) => { let b = 0; for (let i = 0, j = 0; i < a.length; i++) { while (a[i] - a[j] >= 60) j++; b = Math.max(b, i - j + 1); } return b; };
        row.held += ge.held;
        row.best = Math.max(row.best, win(ev)); row.bestRed = Math.max(row.bestRed, win(evRed));
      } catch (e) { row.err = String(e.message || e).slice(0, 80); }
    }
    rows.push(row);
    const verdict = row.err ? 'ERROR ' + row.err : row.best > 6 || row.bestRed > 4 ? 'FLASHES' : 'ok';
    console.log(id.padEnd(16), 'max reversals in 1 s:', String(row.best).padStart(3), ' red:', String(row.bestRed).padStart(3), ' held by Calm:', String(row.held).padStart(4), ' ', verdict);
  }
  console.log('flash_scan flashing: ' + (rows.filter((r) => r.best > 6 || r.bestRed > 4).map((r) => r.id).join(',') || 'none'));
console.log('flash_scan held by Calm: ' + (rows.filter((r) => r.held > 0).map((r) => r.id + '=' + r.held).join(',') || 'none'));
})();
