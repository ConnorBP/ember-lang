'use strict';
// map builder: the same primitives as the cart's levels_*.ember, plus the new pieces
const { Sim, M, GW, GH } = require('./sim.js');
const NM = ['M_EMPTY', 'M_STONE', 'M_DIRT', 'M_CLAY', 'M_OBSIDIAN', 'M_GATE_A', 'M_GATE_B', 'M_COPPER', 'M_GRATE', 'M_BRICK', 'M_WATER', 'M_LAVA', 'M_OIL', 'M_TURBINE', 'M_FIRE', 'M_GATE_C'];
class Map0 extends Sim {
  constructor() { super(); this.code = ['lv_fill(0, 0, GW, GH, M_STONE);']; for (let y = 0; y < GH; y++) for (let x = 0; x < GW; x++) this.g[y * GW + x] = M.STONE; }
  hold(n) { this.holdN = n; this.code.push(`lv_hold(${n});`); return this; }
  mx(x, w) { return this.mirror ? GW - x - w : x; }
  raw(x, y, w, h, m) { for (let yy = Math.max(0, y); yy < Math.min(GH, y + h); yy++) for (let xx = Math.max(0, x); xx < Math.min(GW, x + w); xx++) { this.g[yy * GW + xx] = m; this.s[yy * GW + xx] = 0; } return this; }
  fill(x, y, w, h, m) { x = this.mx(x, w); this.code.push(`lv_fill(${x}, ${y}, ${w}, ${h}, ${NM[m]});`); return this.raw(x, y, w, h, m); }
  air(x, y, w, h) { return this.fill(x, y, w, h, M.EMPTY); }
  steam(x, y, w, h, u) { x = this.mx(x, w); this.raw(x, y, w, h, 0); for (let yy = y; yy < y + h; yy++) for (let xx = x; xx < x + w; xx++) this.s[yy * GW + xx] = u || 64; this.code.push(`lv_steam(${x}, ${y}, ${w}, ${h}, ${u || 64});`); return this; }
  gate0(x, y, w, h, mat, open) { x = this.mx(x, w); this.gates.push({ x, y, w, h, mat, open: open ? 1 : 0 }); this.raw(x, y, w, h, open ? 0 : mat); this.code.push(`lv_gate(${x}, ${y}, ${w}, ${h}, ${NM[mat]}, ${open ? 1 : 0});`); return this; }
  goal(kind, x, y, w, h, tgt, thr) { x = this.mx(x, w); this.goals.push({ kind, x, y, w, h, tgt, thr: thr || 0, cur: 0, work: 0, spin: 0 }); if (kind === 'T') this.raw(x, y, w, h, M.TURB); this.code.push(`lv_goal(GOAL_${{ W: 'WATER', L: 'LAVA', O: 'OIL', T: 'TURBINE' }[kind]}, ${x}, ${y}, ${w}, ${h}, ${tgt}, ${thr || 0});`); return this; }
}
module.exports = { Map0 };
