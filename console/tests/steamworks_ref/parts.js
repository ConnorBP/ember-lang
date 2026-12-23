'use strict';
// machine parts used by many chambers (the cart can keep them as lv_* helpers)
const { M } = require('./sim.js');
const { WATER: W, LAVA: L, COPPER: CU, GRATE: G, GB } = M;
// lava tank (5 rows) over a shaft of width w; valve B at rows top..top+1; copper wall on one side, rows cu0..bottom
function hearth(m, x, top, bottom, cu0, w, side, rows, mat, floor) {
  const r = rows || 5; m.fill(x, top - r - 2, w, 1, G).air(x, top - r - 1, w, bottom - top + r + 2).fill(x, top - r, w, r, L).gate0(x, top, w, 2, mat || GB, 0);
  m.fill(side > 0 ? x + w : x - 1, cu0, 1, bottom - cu0 + 1, CU);
  const f = floor === undefined ? 7 : floor;      // the copper runs on under the boiler floor: f cells of steady heat
  if (f) m.fill(side > 0 ? x + w : x - 1 - f, bottom + 1, f + 1, 1, CU);
}
// closed boiler x..x+w-1, y0..y1, water line yw; a sump hole at its right end leads to a main under the floor and a riser at rx up to yt
function boiler(m, x, w, y0, y1, yw, rx, yt) {
  m.air(x, y0, w, y1 - y0 + 1).fill(x, yw, w, y1 - yw + 1, W);
  m.fill(x + w - 2, y1 + 1, 2, 2, W).fill(x + w, y1 + 1, rx - x - w, 2, W);
  m.air(rx, yt, 2, y1 + 3 - yt).fill(rx, yw, 2, y1 + 3 - yw, W);
}
// a flat pan of heat under a copper floor: floor cells x..x+w-1 at row y, pan row y+1 (fuel or lava), reaching on to column to
function pan(m, x, w, y, to) { m.fill(x, y, w, 1, CU); const a = Math.min(x, to), b = Math.max(x + w - 1, to); m.air(a, y + 1, b - a + 1, 1); }
module.exports = { hearth, boiler, pan };
