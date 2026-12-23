'use strict';
// map builder: the same primitives as the cart's levels_*.ember, plus the new pieces
const { Sim, M, GW, GH } = require('./sim.js');
class Map0 extends Sim {
  constructor() { super(); this.code = []; for (let y = 0; y < GH; y++) for (let x = 0; x < GW; x++) this.g[y * GW + x] = M.STONE; }
  fill(x, y, w, h, m) { for (let yy = Math.max(0, y); yy < Math.min(GH, y + h); yy++) for (let xx = Math.max(0, x); xx < Math.min(GW, x + w); xx++) { this.g[yy * GW + xx] = m; } return this; }
  air(x, y, w, h) { return this.fill(x, y, w, h, M.EMPTY); }
  steam(x, y, w, h, u) { this.fill(x, y, w, h, 0); for (let yy = y; yy < y + h; yy++) for (let xx = x; xx < x + w; xx++) this.s[yy * GW + xx] = u || 64; return this; }
  gate0(x, y, w, h, mat, open) { this.gates.push({ x, y, w, h, mat, open: open ? 1 : 0 }); this.fill(x, y, w, h, open ? 0 : mat); return this; }
  goal(kind, x, y, w, h, tgt, thr) { this.goals.push({ kind, x, y, w, h, tgt, thr: thr || 0, cur: 0, work: 0, spin: 0 }); if (kind === 'T') this.fill(x, y, w, h, M.TURB); return this; }
}
module.exports = { Map0 };
