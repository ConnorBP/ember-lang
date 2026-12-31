#!/usr/bin/env node
// cairnlight_track_dir_test.cjs <REPO> <module.js>
// Points (TK_P0/TK_P1) and stops (TK_STOP) derive their top-face orientation from
// neighboring track blocks in gpu.ember without changing saved block IDs or physics:
// - dead-end TK_STOP renders all 4 directions distinctly with the bumper on the dead end;
// - two-ended station TK_STOP distinguishes z-axis from x-axis;
// - T-junction TK_P0 and TK_P1 render all 4 orientations distinctly, and straight differs from thrown;
// - control build with gl_tk_look bypassed fails these checks.
// ASCII only. Prints "cairnlight_track_dir_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
process.env.GPU_PATH = '1';
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); return !!c; };
const REAL = process.env.CART_FILE ? fs.readFileSync(process.env.CART_FILE, 'utf8') : L.cartSource(REPO);

const B_TRACK = 116; // z-axis (mask 5)
const B_TRACK_X = 117; // x-axis (mask 10)
const TK_P0 = 122;
const TK_P1 = 123;
const TK_STOP = 124;
const C_EMBER = 9;
const C_SAND = 13;

function edit(from, to) {
  if (REAL.split(from).length !== 2) throw new Error('control text not found exactly once: ' + from);
  return REAL.replace(from, to);
}

const CX = 64, CY = 36, CZ = 64;
const DIRS = [
  { name: '+z', dx: 0, dz: 1, id: B_TRACK },
  { name: '+x', dx: 1, dz: 0, id: B_TRACK_X },
  { name: '-z', dx: 0, dz: -1, id: B_TRACK },
  { name: '-x', dx: -1, dz: 0, id: B_TRACK_X },
];

async function makeSession(src) {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(L.instrument(src, 1));
  let st = s.tick(0); while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(46, 0); s.tick(0); s.cmd(47, 1); s.tick(0);
  s.cmd(3, 12000); s.tick(0); // midday
  return { M, s };
}

function render(sess, centerId, nbMask) {
  const { M, s } = sess;
  // clear a 5x4x5 pad around (CX, CY, CZ) and put a solid stone floor at CY-1
  s.cmd(99, CX - 2, CY - 1, CZ - 2, 5, 3); s.setSlot(56, 1); s.setSlot(57, 5); s.tick(0);
  s.cmd(99, CX - 2, CY, CZ - 2, 5, 0); s.setSlot(56, 3); s.setSlot(57, 5); s.tick(0);
  for (let d = 0; d < 4; d++) {
    if ((nbMask >> d) & 1) {
      const D = DIRS[d];
      s.cmd(16, CX + D.dx, CY, CZ + D.dz, D.id); s.tick(0);
    }
  }
  s.cmd(16, CX, CY, CZ, centerId); s.tick(0);
  // look nearly straight down from slightly south-east so the whole center top face fills the screen
  for (let i = 0; i < 6; i++) {
    s.cmd(1, (CX * 256) + 128, ((CY + 2) * 256) + 128, (CZ * 256) + 128 - 40, 0, -88 * 1000 / 88 * 16);
    s.tick(0);
  }
  return M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040);
}

// Exact pixel bounds of the center tile top face (CX, CY, CZ).
const BOX = [63, 97, 55, 88];
function diffPx(a, b, box = BOX) {
  const [x0, x1, y0, y1] = box;
  let n = 0;
  for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) {
    const i = y * 160 + x;
    if ((a[i] & 15) !== (b[i] & 15)) n++;
  }
  return n;
}

function allDistinct(frames, minDiff) {
  let worst = Infinity;
  for (let i = 0; i < frames.length; i++) {
    for (let j = i + 1; j < frames.length; j++) {
      const d = diffPx(frames[i], frames[j]);
      if (d < worst) worst = d;
    }
  }
  return worst;
}

function centroid(fb, cols, box = BOX) {
  const [x0, x1, y0, y1] = box;
  let sx = 0, sy = 0, n = 0;
  for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) {
    if (cols.includes(fb[y * 160 + x] & 15)) { sx += x; sy += y; n++; }
  }
  return n ? { x: sx / n, y: sy / n, n } : { x: -1, y: -1, n: 0 };
}

(async () => {
  const NO_DIR = edit(
    'if (hs.id >= TK_P0 && hs.id <= TK_STOP && h.side == 0 && h.land == 0 && h.far < 24.0) {',
    'if (false) {'
  );

  const real = await makeSession(REAL);
  const ctrl = await makeSession(NO_DIR);

  // 1. Dead-end stops: all 4 single-neighbor masks (1=+z, 2=+x, 4=-z, 8=-x)
  const stop4 = [1, 2, 4, 8].map((m) => render(real, TK_STOP, m));
  const stop4c = [1, 2, 4, 8].map((m) => render(ctrl, TK_STOP, m));
  const stopMin = allDistinct(stop4);
  const stopMinC = allDistinct(stop4c);
  check(stopMin >= 80, 'dead-end TK_STOP: all 4 directions distinct (min diff ' + stopMin + ' px)');
  check(stopMinC === 0, 'control dead-end TK_STOP: without gl_tk_look all 4 look identical (min diff ' + stopMinC + ' px)');

  // Check bumper centroid shifts toward the dead-end edge (opposite neighbor)
  const cPz = centroid(stop4[0], [C_EMBER, C_SAND]); // neighbor +z -> bumper at -z
  const cMz = centroid(stop4[2], [C_EMBER, C_SAND]); // neighbor -z -> bumper at +z
  const cPx = centroid(stop4[1], [C_EMBER, C_SAND]); // neighbor +x -> bumper at -x
  const cMx = centroid(stop4[3], [C_EMBER, C_SAND]); // neighbor -x -> bumper at +x
  check(cPz.n >= 20 && cMz.n >= 20 && Math.abs(cPz.y - cMz.y) >= 12, 'dead-end TK_STOP bumper flips along z (y=' + cPz.y.toFixed(1) + ' vs ' + cMz.y.toFixed(1) + ')');
  check(cPx.n >= 20 && cMx.n >= 20 && Math.abs(cPx.x - cMx.x) >= 12, 'dead-end TK_STOP bumper flips along x (x=' + cPx.x.toFixed(1) + ' vs ' + cMx.x.toFixed(1) + ')');

  // 2. Station stops: z-axis (5) vs x-axis (10)
  const stZ = render(real, TK_STOP, 5), stX = render(real, TK_STOP, 10);
  const stDiff = diffPx(stZ, stX);
  const stDiffC = diffPx(render(ctrl, TK_STOP, 5), render(ctrl, TK_STOP, 10));
  check(stDiff >= 80, 'station TK_STOP: z-axis vs x-axis distinct (diff ' + stDiff + ' px)');
  check(stDiffC === 0, 'control station TK_STOP: without gl_tk_look z/x identical (diff ' + stDiffC + ' px)');

  // 3. T-junction points (TK_P0 straight, TK_P1 thrown): masks 7, 11, 13, 14
  const tm = [7, 11, 13, 14];
  const p0 = tm.map((m) => render(real, TK_P0, m));
  const p1 = tm.map((m) => render(real, TK_P1, m));
  const p0Min = allDistinct(p0);
  const p1Min = allDistinct(p1);
  const p01Min = Math.min(...tm.map((_, i) => diffPx(p0[i], p1[i])));
  const p0MinC = allDistinct(tm.map((m) => render(ctrl, TK_P0, m)));
  check(p0Min >= 40, 'T-junction TK_P0: all 4 orientations distinct (min diff ' + p0Min + ' px)');
  check(p1Min >= 40, 'T-junction TK_P1: all 4 orientations distinct (min diff ' + p1Min + ' px)');
  check(p01Min >= 80, 'T-junction TK_P0 vs TK_P1 distinct at every orientation (min diff ' + p01Min + ' px)');
  check(p0MinC === 0, 'control T-junction TK_P0: without gl_tk_look all 4 identical (min diff ' + p0MinC + ' px)');

  // 4. 4-way crossing (cm = 15): TK_P0 vs TK_P1 still distinct
  const crDiff = diffPx(render(real, TK_P0, 15), render(real, TK_P1, 15));
  check(crDiff >= 40, '4-way crossing: TK_P0 vs TK_P1 distinct (diff ' + crDiff + ' px)');

  if (failures) { console.log('cairnlight_track_dir_test: FAIL (' + failures + ')'); process.exit(1); }
  console.log('cairnlight_track_dir_test: PASS');
})();
