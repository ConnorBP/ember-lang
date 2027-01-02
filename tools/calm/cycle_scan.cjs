#!/usr/bin/env node
// tools/calm/cycle_scan.cjs (measure of the cycle rule: 3 or more colours)
// based on tools/calm/flash_scan.cjs <REPO> <ember_console.js> [frames] [only,carts]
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


// ---- the prototype: cells, anchors, a history of K anchors, revisit within TOL ------------------------------------------------
const N = 360, CW = 20, STEP = 1536, TOL = parseInt(process.env.CYCLE_TOL || '768', 10), KS = (process.env.CYCLE_K || '2,3,4,8,16').split(',').map(Number);
function entry(pal, l, i) { const o = i * 4; return ((((pal[o] * l + 50) / 100 | 0) >> 1) << 20) | ((((pal[o + 1] * l + 50) / 100 | 0) >> 1) << 10) | (((pal[o + 2] * l + 50) / 100 | 0) >> 1); }
function cellSums(fb, plane, pal, level, sr, sg, sb) {
  const pk = new Int32Array(101 * 16);
  if (plane) { for (let l = 0; l <= 100; l++) for (let i = 0; i < 16; i++) pk[l * 16 + i] = entry(pal, l, i); } else { for (let i = 0; i < 16; i++) pk[i] = entry(pal, level, i); }
  sr.fill(0); sg.fill(0); sb.fill(0);
  for (let y = 0; y < 144; y++) for (let x = 0; x < 160; x++) {
    const i = y * 160 + x, l = plane ? (plane[i] > 100 ? level : plane[i]) : 0;
    const a = pk[l * 16 + (fb[i] & 15)], c = (y >> 3) * CW + (x >> 3);
    sr[c] += a >> 20; sg[c] += (a >> 10) & 1023; sb[c] += a & 1023;
  }
}
function proto(K) {
  const S = { K, ar: new Int32Array(N), ag: new Int32Array(N), ab: new Int32Array(N), dr: new Int32Array(N), dg: new Int32Array(N), db: new Int32Array(N),
    hr: new Int32Array(N * K), hg: new Int32Array(N * K), hb: new Int32Array(N * K), hn: new Int32Array(N), primed: false, moved: 0, rev: 0, ret: 0 };
  S.check = function (sr, sg, sb) {
    if (!S.primed) { S.ar.set(sr); S.ag.set(sg); S.ab.set(sb); S.primed = true; S.moved = S.rev = S.ret = 0; return; }
    let mv = 0, rv = 0, rt = 0;
    for (let c = 0; c < N; c++) {
      const ex = sr[c] - S.ar[c], ey = sg[c] - S.ag[c], ez = sb[c] - S.ab[c];
      const m = Math.max(Math.abs(ex), Math.abs(ey), Math.abs(ez));
      if (m < STEP) continue;
      mv++;
      let isRev = ex * S.dr[c] + ey * S.dg[c] + ez * S.db[c] < 0, isRet = false;
      if (!isRev && K > 2) {      // returns to one of the anchors before the last (up to K-1 back)
        const n = S.hn[c];
        for (let j = 0; j < n && j < K - 1; j++) {
          const o = c * K + ((S.hn[c] - 1 - j + 1000 * K) % K);
          if (Math.abs(sr[c] - S.hr[o]) < TOL && Math.abs(sg[c] - S.hg[o]) < TOL && Math.abs(sb[c] - S.hb[o]) < TOL) { isRet = true; break; }
        }
      }
      if (isRev) rv++; else if (isRet) rt++;
      // adopt: push the old anchor into the history
      const o = c * K + (S.hn[c] % K); S.hr[o] = S.ar[c]; S.hg[o] = S.ag[c]; S.hb[o] = S.ab[c]; S.hn[c]++;
      S.dr[c] = ex; S.dg[c] = ey; S.db[c] = ez; S.ar[c] = sr[c]; S.ag[c] = sg[c]; S.ab[c] = sb[c];
    }
    S.moved = mv; S.rev = rv; S.ret = rt;
  };
  return S;
}
const winMax = (a) => { let b = 0; for (let i = 0, j = 0; i < a.length; i++) { while (a[i] - a[j] >= 60) j++; b = Math.max(b, i - j + 1); } return b; };

(async () => {
  const M = await L.openModule(MODULE);
  const dir = process.env.CYCLE_DIR ? path.resolve(process.env.CYCLE_DIR) : path.join(REPO, 'console', 'carts');
  const ids = fs.readdirSync(dir).filter((f) => f.endsWith('.ember')).map((f) => f.slice(0, -6)).filter((id) => !ONLY || ONLY.includes(id)).sort();
  console.log('cart'.padEnd(16), 'moved/s', KS.map((k) => 'K' + k + ' ev/s').join(' '));
  for (const id of ids) {
    const src = require('../../console/tests/cart_text.cjs').readCartFile(path.join(dir, id + '.ember'));
    const out = { moved: 0 }; for (const k of KS) out[k] = 0;
    let err = '';
    for (const mode of [0, 1]) {
      try {
        const s = new L.Sess(M); s.start(src, 42);
        const P = KS.map(proto), evs = KS.map(() => []), evMoved = [];
        const rng = lcg(7 + mode);
        const sr = new Int32Array(N), sg = new Int32Array(N), sb = new Int32Array(N);
        let lastFb = null, lastLevel = -1, lastPlane = null;
        for (let f = 0; f < FRAMES; f++) {
          s.tick(mask(mode, f, rng));
          const fb = s.fb(), d = display(M), pal = s.palette();
          let same = lastFb !== null && d.level === lastLevel && !!d.plane === !!lastPlane;
          if (same) for (let i = 0; i < fb.length; i++) if (fb[i] !== lastFb[i]) { same = false; break; }
          if (same && d.plane) for (let i = 0; i < 23040; i++) if (d.plane[i] !== lastPlane[i]) { same = false; break; }
          lastFb = fb.slice(); lastLevel = d.level; lastPlane = d.plane;
          if (same) continue;
          cellSums(fb, d.plane, pal, d.level, sr, sg, sb);
          P.forEach((p, i) => { p.check(sr, sg, sb); if ((p.rev + p.ret) * 8 >= N) evs[i].push(f); if (i === 0 && p.moved * 8 >= N) evMoved.push(f); });
        }
        out.moved = Math.max(out.moved, winMax(evMoved));
        KS.forEach((k, i) => { out[k] = Math.max(out[k], winMax(evs[i])); });
      } catch (e) { err = String(e.message || e).slice(0, 80); }
    }
    console.log(id.padEnd(16), String(out.moved).padStart(7), KS.map((k) => String(out[k]).padStart(String('K' + k + ' ev/s').length)).join(' '), err);
  }
})();
