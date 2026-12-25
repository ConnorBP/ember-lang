'use strict';
// STEAMWORKS OVERHAUL: reference simulation (integer only, no random numbers, fixed scan orders).
// The cart's sim must give the same grid as this file, step by step. One step = 2 console ticks (30 steps a second).
const GW = 52, GH = 42, GN = GW * GH;
const M = { EMPTY: 0, STONE: 1, DIRT: 2, CLAY: 3, OBS: 4, GA: 5, GB: 6, COPPER: 7, GRATE: 8, BRICK: 9, WATER: 10, LAVA: 11, OIL: 12, TURB: 13, FIRE: 14, GC: 15 };
const CH = ' #:coAB=%x~LOT*C';               // index = material id
// tuning
const ATM = 64;            // gas units of one cell of air at rest
const LIFT = 10;           // one atmosphere = 10 cells of water (so a vacuum sucks 10 cells at most)
const BOIL = 640;          // one water cell makes 640 units = 10 cells of steam
const HEAT = 10;           // units of steam per hot contact and step
const COOL = 40;           // units of steam taken per cold contact and step
const FLOW = 2;            // solver moves per body and step
const STR = 80;            // clay and brick hold 80/16 = 5 per cell of thickness
const BURST_T = 15;        // steps over the limit before a plug bursts
const PMAX = 40 * 16;      // boiling stops at pressure 40
const HOLD = 60;            // all goals must hold this long
const LIFE = 60;           // steps one oil cell burns
const BUBBLE = 6;          // a closed gas space of this many cells or fewer is a bubble: it rises through liquid
const SMOKE = 320;         // gas units one burnt oil cell leaves (5 cells of air)
const DENS = new Uint8Array(16); DENS[M.OIL] = 1; DENS[M.FIRE] = 1; DENS[M.WATER] = 2; DENS[M.LAVA] = 3;

const isLiq = m => m === 10 || m === 11 || m === 12 || m === 14;
const LIQ = new Uint8Array(16); for (let i = 0; i < 16; i++) LIQ[i] = isLiq(i) ? 1 : 0;

const open = m => m === 0 || LIQ[m] === 1;

class Sim {
  constructor() {
    this.g = new Uint8Array(GN); this.a = new Int32Array(GN); this.s = new Int32Array(GN);
    this.rg = new Int16Array(GN); this.bd = new Int16Array(GN);
    this.hb = new Int32Array(GW); this.cd = new Int32Array(GW);
    this.strain = new Uint8Array(GN);
    this.cg = new Int16Array(GN); this.cgN = 0;
    this.gates = []; this.goals = []; this.gauges = []; this.spouts = [];
    this.t = 0; this.holdN = HOLD; this.clay = 0; this.digs = -1; this.clayUsed = 0; this.digUsed = 0; this.lost = { 10: 0, 11: 0, 12: 0 };
    this.stack = new Int32Array(GN);
    // region tables
    this.V = new Int32Array(GN); this.A = new Int32Array(GN); this.S = new Int32Array(GN); this.vent = new Uint8Array(GN);
    this.P = new Int32Array(GN); this.T = new Int32Array(GN); this.rn = 0; this.bn = 0;
    this.phi = new Int32Array(GN); this.bl = new Int32Array(GN); this.b0 = new Int32Array(GN + 1);
    this.win = 0; this.won = false; this.events = [];
  }
  clone() {
    const o = new Sim();
    for (const k of ['g', 'a', 's', 'rg', 'bd', 'hb', 'cd', 'strain', 'cg', 'V', 'A', 'S', 'vent', 'P', 'T']) o[k].set(this[k]);
    o.cgN = this.cgN; o.gates = this.gates.map(x => ({ ...x })); o.goals = this.goals.map(x => ({ ...x })); o.gauges = this.gauges; o.spouts = this.spouts.map(x => ({ ...x }));
    o.t = this.t; o.holdN = this.holdN; o.clay = this.clay; o.digs = this.digs; o.clayUsed = this.clayUsed; o.digUsed = this.digUsed; o.lost = { ...this.lost }; o.win = this.win; o.won = this.won; o.rn = this.rn; o.bn = this.bn;
    return o;
  }
  // ---- after building a map ----
  init() {
    for (let i = 0; i < GN; i++) { if (this.g[i] === 0 && this.a[i] === 0 && this.s[i] === 0) this.a[i] = ATM; if (this.g[i] === M.FIRE) this.s[i] = LIFE; }
    this.hb.fill(0); this.cd.fill(0);
    this.copperGroups(); this.labelGas(); this.labelLiq();
  }
  copperGroups() {
    this.cg.fill(-1); this.cgN = 0; const st = this.stack;
    for (let i = 0; i < GN; i++) if (this.g[i] === M.COPPER && this.cg[i] < 0) {
      let n = 0; st[n++] = i; this.cg[i] = this.cgN;
      while (n) { const c = st[--n]; for (const d of [-GW, -1, 1, GW]) { const j = c + d; if (this.g[j] === M.COPPER && this.cg[j] < 0) { this.cg[j] = this.cgN; st[n++] = j; } } }
      this.cgN++;
    }
  }
  p16(G, V) { return ((G * 5 / (2 * V)) | 0) - 160; }     // (G/(64V) - 1) * LIFT * 16
  // give the gas of cell i to a neighbouring gas cell (before i becomes solid or liquid)
  pushGas(i) {
    const g = this.g;
    if (this.a[i] || this.s[i]) for (const d of [-GW, -1, 1, GW]) { const j = i + d; if (g[j] === 0) { this.a[j] += this.a[i]; this.s[j] += this.s[i]; break; } }
    this.a[i] = 0; this.s[i] = 0;
  }
  // ---- 1. heat ----
  heat() {
    const g = this.g, s = this.s, D = [-GW, -1, 1, GW];
    const hot = new Uint8Array(this.cgN), cold = new Uint8Array(this.cgN);
    for (let i = GW; i < GN - GW; i++) if (g[i] === M.COPPER) for (const d of D) { const m = g[i + d]; if (m === M.LAVA || m === M.FIRE) hot[this.cg[i]] = 1; else if (m === M.WATER) cold[this.cg[i]] = 1; }
    this.hot = hot; this.cold = cold;
    for (let i = GW; i < GN - GW; i++) {
      const m = g[i];
      if (m === M.COPPER) {
        const k = this.cg[i];
        if (hot[k]) { for (const d of D) if (g[i + d] === M.WATER) this.boil(i + d); }
        else if (cold[k]) { for (const d of D) if (g[i + d] === 0) this.condense(i + d); }
      } else if (m === M.FIRE) {
        for (const d of D) if (g[i + d] === M.WATER) this.boil(i + d);
        const life = --s[i];
        if ((life & 7) === 0) for (const d of D) if (g[i + d] === M.OIL) { g[i + d] = M.FIRE; s[i + d] = LIFE; }
        if (life <= 0) { g[i] = 0; s[i] = 0; this.a[i] = SMOKE; }
      }
    }
  }
  // one hot contact heats water cell c: the steam appears above the column, and the column's top water cell is used up
  boil(c) {
    const g = this.g, hb = this.hb; let t = c, u = c - GW;
    while (LIQ[g[u]]) { if (g[u] === M.WATER) t = u; u -= GW; }
    if (g[u] === 0) {
      if (this.rg[u] >= 0 && this.P[this.rg[u]] >= PMAX) return;
      this.s[u] += HEAT; hb[0] += HEAT;                      // one counter for the whole chamber: nothing is lost
      if (hb[0] >= BOIL) { hb[0] -= BOIL; g[t] = 0; this.a[t] = 0; this.s[t] = 0; this.rg[t] = this.rg[u]; }
    } else {
      hb[1] += HEAT;                                         // under a ceiling the heat is saved up until it makes a whole cell
      if (hb[1] >= BOIL) { hb[1] -= BOIL; g[t] = 0; this.a[t] = 0; this.s[t] = BOIL; this.rg[t] = -1; }
    }
  }
  condense(c) {
    const q = this.s[c] < COOL ? this.s[c] : COOL;
    if (q <= 0) return;
    this.s[c] -= q; this.cd[0] += q;                         // one counter for the whole chamber
    if (this.cd[0] >= BOIL) { this.cd[0] -= BOIL; this.pushGas(c); this.g[c] = M.WATER; }
  }
  // ---- 2. water meets lava, lava meets oil ----
  react() {
    const g = this.g; let n = 0;
    for (let i = GW; i < GN - GW; i++) if (g[i] === M.LAVA) {
      for (const d of [-GW, -1, 1, GW]) {
        const j = i + d;
        if (g[j] === M.WATER && n < 4) { g[i] = M.OBS; g[j] = 0; this.a[j] = 0; this.s[j] = BOIL; n++; break; }
        if (g[j] === M.OIL) { g[j] = M.FIRE; this.s[j] = LIFE; }
      }
    }
    if (n) this.events.push('sizzle');
  }
  // ---- 3. gas regions: volume, air, steam, pressure ----
  labelGas() {
    const { g, a, s, rg, V, A, S, vent, P, T, stack: st } = this;
    rg.fill(-1); let r = 0;
    for (let i = GW; i < GN - GW; i++) if (g[i] === 0 && rg[i] < 0) {
      let n = 0; st[n++] = i; rg[i] = r; V[r] = 0; A[r] = 0; S[r] = 0; vent[r] = 0; T[r] = 0;
      while (n) {
        const c = st[--n]; V[r]++; A[r] += a[c]; S[r] += s[c];
        for (const d of [-GW, -1, 1, GW]) { const j = c + d, m = g[j]; if (m === 0) { if (rg[j] < 0) { rg[j] = r; st[n++] = j; } } else if (m === M.GRATE) vent[r] = 1; else if (m === M.TURB) T[r]++; }
      }
      r++;
    }
    this.rn = r;
  }
  gas() {
    const { g, a, s, rg, V, A, S, vent, P, T } = this;
    this.labelGas();
    for (let r = 0; r < this.rn; r++) {
      if (vent[r]) {                                        // open to the outside: always at rest; air leaves first, air comes in
        const ex = A[r] + S[r] - ATM * V[r];
        if (ex > 0) { const q = ex < A[r] ? ex : A[r]; A[r] -= q; S[r] -= ex - q; } else A[r] -= ex;
        this.blow = ex;
      } else if (T[r]) {
        for (const go of this.goals) if (go.kind === 'T' && this.touch(go, r)) {
          const need = Math.ceil((go.thr * 16 + 160) * 2 * V[r] / 5);
          let q = A[r] + S[r] - need; if (q > 160) q = 160;
          if (q > 0) { const qs = q < S[r] ? q : S[r]; S[r] -= qs; A[r] -= q - qs; go.work += q; go.spin = 8; } else if (go.spin > 0) go.spin--;
        }
      }
      P[r] = vent[r] ? 0 : this.p16(A[r] + S[r], V[r]);
    }
    // write the averages back (the remainders go to the first cells in scan order)
    const qa = this._qa || (this._qa = new Int32Array(GN)), qs = this._qs || (this._qs = new Int32Array(GN)), ra = this._ra || (this._ra = new Int32Array(GN)), rs = this._rs || (this._rs = new Int32Array(GN));
    for (let r = 0; r < this.rn; r++) { qa[r] = (A[r] / V[r]) | 0; ra[r] = A[r] - qa[r] * V[r]; qs[r] = (S[r] / V[r]) | 0; rs[r] = S[r] - qs[r] * V[r]; }
    for (let i = GW; i < GN - GW; i++) { const r = rg[i]; if (r >= 0) { a[i] = qa[r] + (ra[r] > 0 ? (ra[r]--, 1) : 0); s[i] = qs[r] + (rs[r] > 0 ? (rs[r]--, 1) : 0); } }
  }
  touch(go, r) {
    for (let y = go.y; y < go.y + go.h; y++) for (let x = go.x; x < go.x + go.w; x++) { const i = y * GW + x; for (const d of [-GW, -1, 1, GW]) if (this.g[i + d] === 0 && this.rg[i + d] === r) return true; }
    return false;
  }
  // ---- 4. liquid bodies: water, oil and fire together; lava on its own ----
  labelLiq() {
    const { g, bd, stack: st, bl, b0 } = this, mixed = this.mixed || (this.mixed = new Uint8Array(GN)); bd.fill(-1); let b = 0;
    for (let i = GW; i < GN - GW; i++) if (LIQ[g[i]] && bd[i] < 0) {
      const lava = g[i] === M.LAVA, m0 = g[i]; let n = 0; st[n++] = i; bd[i] = b; mixed[b] = 0;
      while (n) { const c = st[--n]; if (g[c] !== m0) mixed[b] = 1; for (const d of [-GW, -1, 1, GW]) { const j = c + d; if (LIQ[g[j]] && bd[j] < 0 && (g[j] === M.LAVA) === lava) { bd[j] = b; st[n++] = j; } } }
      b++;
    }
    this.bn = b;
    // boundary cells of every body, in scan order
    const cnt = this._cnt || (this._cnt = new Int32Array(GN + 1)); cnt.fill(0, 0, b + 1);
    const edge = i => { const u = g[i - GW], l = g[i - 1], r = g[i + 1], d = g[i + GW]; return u === 0 || l === 0 || r === 0 || d === 0 || u === 8 || l === 8 || r === 8 || d === 8; };
    for (let i = GW; i < GN - GW; i++) if (bd[i] >= 0 && edge(i)) cnt[bd[i]]++;
    let o = 0; for (let k = 0; k < b; k++) { b0[k] = o; o += cnt[k]; cnt[k] = b0[k]; } b0[b] = o;
    for (let i = GW; i < GN - GW; i++) if (bd[i] >= 0 && edge(i)) bl[cnt[bd[i]]++] = i;
    for (let k = 0; k < b; k++) this.phi[k] = this.bodyPhi(k);
  }
  bodyPhi(b) {     // the pressure head of a body: the highest (height + gas pressure) over its free surfaces
    const { g, bl, b0, rg, P } = this; let best = -99999;
    for (let k = b0[b]; k < b0[b + 1]; k++) { const i = bl[k], w = g[i] === M.LAVA ? 32 : 16, h = GH - ((i / GW) | 0); const u = i - GW; if (g[u] === 0) { const f = w * h + P[rg[u]]; if (f > best) best = f; } }
    if (best === -99999) for (let k = b0[b]; k < b0[b + 1]; k++) { const i = bl[k], w = g[i] === M.LAVA ? 32 : 16, h = GH - ((i / GW) | 0); for (const d of [-1, 1]) if (g[i + d] === 0) { const f = w * h + P[rg[i + d]]; if (f > best) best = f; } if (g[i + GW] === 0) { const f = w * (h - 1) + P[rg[i + GW]]; if (f > best) best = f; } }
    return best;
  }
  pInc(r) { return this.vent[r] ? 0 : this.p16(this.A[r] + this.S[r], this.V[r] + 1); }
  pDec(r) { return this.vent[r] ? 0 : (this.V[r] <= 1 ? 99999 : this.p16(this.A[r] + this.S[r], this.V[r] - 1)); }
  solve() {
    for (let b = 0; b < this.bn; b++) {
      const lava = this.g[this.bl[this.b0[b]]] === M.LAVA; if (this.b0[b] === this.b0[b + 1]) continue;
      if (lava && (this.t & 1)) continue;
      const k = lava ? 1 : FLOW;
      for (let n = 0; n < k; n++) if (!this.move(b, lava, false) && !this.move(b, lava, true)) break;
    }
  }
  // one move of one body: find the lowest sink and the highest source; imp = use the pressures after the move
  move(b, lava, imp) {
    const { g, bl, b0, rg, P } = this, w = lava ? 32 : 16; let ks = 99999, kj = -1, ki = -1;
    const later = this.t & 1;
    const PK = r => r < 0 ? 0 : (imp ? this.pDec(r) : P[r]), PS = r => r < 0 ? 0 : (imp ? this.pInc(r) : P[r]);
    for (let k = b0[b]; k < b0[b + 1]; k++) {
      const i = bl[k]; if (!LIQ[g[i]]) continue; const h = GH - ((i / GW) | 0);
      const below = g[i + GW];
      for (let q = 0; q < 4; q++) {
        const j = q === 0 ? i - GW : q === 1 ? i - 1 : q === 2 ? i + 1 : i + GW, m = g[j]; let f;
        if (m !== 0 && m !== M.GRATE) continue;
        if (m === 0 && rg[j] < 0) continue;
        const pj = m === 0 ? PK(rg[j]) : 0;
        if (q === 0) f = w * (h + 1) + pj;
        else if (q === 3) f = w * (h - 1) + pj;
        else { if (below === 0 || below === M.GRATE) continue; f = w * h + pj; const bj = g[j + GW]; if (m === M.GRATE || bj === 0 || bj === M.GRATE) f -= w; }
        if (m === 0 && this.V[rg[j]] <= 1 && !this.vent[rg[j]]) continue;
        if (f < ks || (f === ks && later)) { ks = f; kj = j; ki = i; }
      }
    }
    if (kj < 0) return false;
    const kx = kj % GW, rk = g[kj] === 0 ? rg[kj] : -1; let ss = -99999, si = -1, sr = -1, sd = -1;
    for (let k = b0[b]; k < b0[b + 1]; k++) {
      const i = bl[k]; if (!LIQ[g[i]]) continue; const h = GH - ((i / GW) | 0), dx = Math.abs(i % GW - kx);
      for (let q = 0; q < 4; q++) {
        const j = q === 0 ? i - GW : q === 1 ? i - 1 : q === 2 ? i + 1 : i + GW;
        if (g[j] !== 0 || rg[j] < 0) continue;
        const f = w * (q === 3 ? h - 1 : h) + PS(rg[j]);
        if (f > ss || (f === ss && dx > sd)) { ss = f; si = i; sr = rg[j]; sd = dx; }
      }
    }
    if (si < 0 || si === ki && false) return false;
    if (sr === rk) { if (ss - ks < (imp ? 99999 : w)) return false; }
    else {
      if (!imp && ss - ks < w) return false;
      // stability: the move must still be downhill with the pressures it leaves behind
      const fs = ss - PS(sr) + this.pInc(sr), fk = rk < 0 ? ks : ks - PK(rk) + this.pDec(rk);
      if (fs - fk < 1) return false;
      if (imp && (ss - PS(sr) + P[sr]) - (rk < 0 ? ks : ks - PK(rk) + P[rk]) < w) return false;
    }
    this.transfer(si, kj, ki, sr, rk, b); return true;
  }
  // take the liquid cell si away (it becomes gas of region sr) and add one liquid cell at kj, next to liquid cell ki.
  // In a body of one liquid that is all. In a mixed body (water with oil or fire) what comes out is the liquid at the mouth
  // ki, and every border between oil and water on the shortest way from si to ki moves on by one cell (see border)
  transfer(si, kj, ki, sr, rk, b) {
    const { g, a, s, rg, bd } = this;
    if (g[kj] === 0) this.pushGas(kj);
    const grate = g[kj] === M.GRATE; let out = g[si], life = g[si] === M.FIRE ? s[si] : 0;
    if (this.mixed[b] && si !== ki) {
      const from = this._from || (this._from = new Int32Array(GN)), q = this.stack; from.fill(-1); let h = 0, n = 0; q[n++] = ki; from[ki] = ki;
      while (h < n && from[si] < 0) { const c = q[h++]; for (const d of [-GW, -1, 1, GW]) { const j = c + d; if (from[j] < 0 && LIQ[g[j]] && g[j] !== M.LAVA) { from[j] = c; q[n++] = j; } } }
      if (from[si] >= 0) {
        const path = []; for (let c = si; ; c = from[c]) { path.push(c); if (c === ki) break; }
        const cls = path.map(c => g[c] === M.WATER ? M.WATER : M.OIL), last = cls[cls.length - 1];
        const pick = []; let ok = true;            // choose all border cells first, each cell once; if that fails, move the source's own liquid
        for (let k = path.length - 1; k > 0 && ok; k--) if (cls[k] !== cls[k - 1]) { const c = this.border(path[k], cls[k], cls[k - 1], si, pick); if (c < 0) ok = false; else pick.push(c, cls[k - 1]); }
        if (ok) { if (last !== cls[0]) { out = last; life = 0; } for (let k = 0; k < pick.length; k += 2) { g[pick[k]] = pick[k + 1]; s[pick[k]] = 0; } }
      }
    }
    g[si] = 0; a[si] = 0; s[si] = 0; rg[si] = sr; bd[si] = -1;
    if (sr >= 0) { this.V[sr]++; this.reP(sr); }
    if (grate) this.lost[out === M.FIRE ? M.OIL : out]++;
    else { g[kj] = out; s[kj] = life; rg[kj] = -1; bd[kj] = b; if (rk >= 0) { this.V[rk]--; this.reP(rk); } }
  }
  // the border between two liquids at cell c (of liquid cc, which touches liquid cp): follow it over all cells of cc that
  // touch cp (8 neighbours) and take the highest cell when cc is water, the lowest when cc is oil: layers stay level in a
  // tank, and in a pipe the border is just the one or two cells at the end of the slug
  border(c0, cc, cp, si, pick) {
    const g = this.g, seen = this._bs || (this._bs = new Uint8Array(GN)), q = this._bq || (this._bq = new Int32Array(GN)); let h = 0, n = 0, best = -1; const used = i => { for (let k = 0; k < pick.length; k += 2) if (pick[k] === i) return true; return false; };
    const is = (i, k) => k === M.WATER ? g[i] === M.WATER : (g[i] === M.OIL || g[i] === M.FIRE), on = i => is(i, cc) && (is(i - GW, cp) || is(i - 1, cp) || is(i + 1, cp) || is(i + GW, cp));
    q[n++] = c0; seen[c0] = 1;
    while (h < n) { const c = q[h++], y = (c / GW) | 0, by = (best / GW) | 0; if (c !== si && !used(c) && (best < 0 || (cc === M.WATER ? y < by : y > by))) best = c; for (const d of [-GW - 1, -GW, -GW + 1, -1, 1, GW - 1, GW, GW + 1]) { const j = c + d; if (!seen[j] && on(j)) { seen[j] = 1; q[n++] = j; } } }
    for (let k = 0; k < n; k++) seen[q[k]] = 0; return best;
  }
  // ---- 5. falling ----
  swap(i, j) { const { g, a, s, rg, bd } = this; let t = g[i]; g[i] = g[j]; g[j] = t; t = a[i]; a[i] = a[j]; a[j] = t; t = s[i]; s[i] = s[j]; s[j] = t; t = rg[i]; rg[i] = rg[j]; rg[j] = t; t = bd[i]; bd[i] = bd[j]; bd[j] = t; }
  // is liquid cell i held up instead of falling into cell j (gas or grate)? It may fall only when gas can follow from above
  // or from the side, and when the pressure below does not carry the column. Leaves the top of the column in this.ct
  // and the gas space above it in this.cr
  holds(i, j) {
    const { g, rg, P } = this;
    // a cell the solver freed in this very step has no gas yet: nothing may fall into it before the next step
    if (g[j] === 0 && rg[j] >= 0 && this.a[j] + this.s[j] === 0 && !this.vent[rg[j]] && this.A[rg[j]] + this.S[rg[j]] > 0) return true;
    const w = g[i] === M.LAVA ? 32 : 16; let c = i, n = 1, ru = -1;
    // only a passage of 1 or 2 cells can hold a column; through a wider one gas always bubbles up
    let wide = 1; for (let k = i - 1; wide < 3 && open(g[k]); k--) wide++; for (let k = i + 1; wide < 3 && open(g[k]); k++) wide++;
    if (wide >= 3) { this.ct = i; this.cr = g[j] === 0 ? rg[j] : -1; return false; }
    for (;;) {
      if (g[c - 1] === 0) { ru = rg[c - 1]; break; }
      if (g[c + 1] === 0) { ru = rg[c + 1]; break; }
      const u = c - GW, m = g[u];
      if (m === 0) { ru = rg[u]; break; }
      if (m === M.GRATE) break;
      if (!LIQ[m]) return true;                              // the column ends under a ceiling: only the solver moves it
      c = u; n++;
    }
    this.ct = c; this.cr = ru; const rj = g[j] === 0 ? rg[j] : -1; if (ru === rj) return false;
    if (rj >= 0 && !this.vent[rj] && this.V[rj] <= BUBBLE) { this.cr = rj; return false; } // a small bubble always rises
    return n * w + (ru < 0 ? 0 : P[ru]) < (rj < 0 ? 0 : P[rj]);
  }
  // cell i goes down into gas or grate cell j. Inside one gas space the two cells just change places. Between two gas
  // spaces no gas changes sides: the whole column drops by one cell and the space above it grows
  drop(i, j) {
    const { g, a, s, rg, bd } = this, rj = g[j] === 0 ? rg[j] : -1, grate = g[j] === M.GRATE;
    if (!grate && this.cr === rj) { this.swap(i, j); return; }
    if (grate && this.cr < 0) { this.lost[g[i] === M.FIRE ? M.OIL : g[i]]++; g[i] = 0; a[i] = ATM; s[i] = 0; bd[i] = -1; rg[i] = -1; return; }
    if (grate) this.lost[g[i] === M.FIRE ? M.OIL : g[i]]++;
    else { this.pushGas(j); g[j] = g[i]; s[j] = g[i] === M.FIRE ? s[i] : 0; a[j] = 0; rg[j] = -1; bd[j] = bd[i]; if (rj >= 0) { this.V[rj]--; this.reP(rj); } }
    const c = this.ct; for (let k = i; k !== c; k -= GW) { g[k] = g[k - GW]; s[k] = s[k - GW]; }
    g[c] = 0; a[c] = 0; s[c] = 0; bd[c] = -1; rg[c] = this.cr; if (this.cr >= 0) { this.V[this.cr]++; this.reP(this.cr); }
  }
  reP(r) { this.P[r] = this.vent[r] || this.V[r] <= 0 ? 0 : this.p16(this.A[r] + this.S[r], this.V[r]); }
  fall() {
    const g = this.g;
    for (let y = GH - 2; y >= 1; y--) {
      const dir = ((y + this.t) & 1) ? 1 : -1; let i = y * GW + (dir === 1 ? 1 : GW - 2);
      for (let k = 0; k < GW - 2; k++, i += dir) {
        const m = g[i]; if (!LIQ[m]) continue;
        if (m === M.LAVA && (this.t & 1)) continue;
        const j = i + GW, mj = g[j];
        if (mj === 0 || mj === M.GRATE) { if (!this.holds(i, j)) this.drop(i, j); continue; }
        if (LIQ[mj] && DENS[mj] < DENS[m] && m !== M.LAVA) { this.swap(i, j); continue; }
        let done = false;
        for (let q = 0; q < 2 && !done; q++) {
          const e = q === 0 ? dir : -dir, ms = g[i + e], md = g[j + e];
          if (ms === 0 && (md === 0 || md === M.GRATE)) { if (!this.holds(i, j + e)) { this.drop(i, j + e); done = true; } }
          else if (m === M.WATER && LIQ[md] && DENS[md] < 2 && (ms === 0 || LIQ[ms] && DENS[ms] < 2)) { this.swap(i, j + e); done = true; }
        }
        if (!done) this.creep(i, dir);
      }
    }
  }
  // a surface cell with gas above and beside it runs along the floor towards the nearest way down, at most 16 cells away
  creep(i, dir) {
    const g = this.g; if (g[i - GW] !== 0) return; let best = 17, be = 0;
    for (let q = 0; q < 2; q++) {
      const e = q === 0 ? dir : -dir; let k = 1, c = i + e;
      while (k < best && g[c] === 0) { const u = g[c + GW]; if (u === 0 || u === M.GRATE) { best = k; be = e; break; } c += e; k++; }
    }
    if (be) this.swap(i, i + be);
  }
  // ---- 6. plugs: clay and brick burst when the pressure difference is more than their thickness holds ----
  pAt(i) { const m = this.g[i]; if (m === 0) return this.rg[i] < 0 ? 0 : this.P[this.rg[i]]; if (m === M.GRATE) return 0; if (LIQ[m]) { const b = this.bd[i]; if (b < 0) return null; return this.phi[b] - (m === M.LAVA ? 32 : 16) * (GH - ((i / GW) | 0)); } return null; }
  plugs() {
    const g = this.g, seen = this._seen || (this._seen = new Uint8Array(GN)); seen.fill(0); const kill = []; this.tremble = 0;
    for (let i = GW; i < GN - GW; i++) {
      const m = g[i]; if (m !== M.CLAY && m !== M.BRICK) { this.strain[i] = 0; continue; }
      for (const d of [1, GW]) {
        const pm = g[i - d]; if (pm === M.CLAY || pm === M.BRICK) continue;       // start of a run
        let e = i, n = 0; while (g[e] === M.CLAY || g[e] === M.BRICK) { e += d; n++; }
        const p1 = this.pAt(i - d), p2 = this.pAt(e); if (p1 === null || p2 === null) continue;
        const dp = Math.abs(p1 - p2);
        if (dp * 10 >= STR * n * 7) { this.tremble++; for (let q = i; q !== e; q += d) seen[q] = Math.max(seen[q], dp > STR * n ? 2 : 1); }
      }
    }
    for (let i = GW; i < GN - GW; i++) if (g[i] === M.CLAY || g[i] === M.BRICK) { if (seen[i] === 2) { if (++this.strain[i] >= BURST_T) kill.push(i); } else this.strain[i] = 0; }
    // a plug goes as a whole: everything of clay and brick that hangs together with the burst cells
    for (let q = 0; q < kill.length; q++) { g[kill[q]] = 0; for (const d of [-GW, -1, 1, GW]) { const j = kill[q] + d; if (g[j] === M.CLAY || g[j] === M.BRICK) { g[j] = 0; kill.push(j); } } }
    for (const i of kill) { g[i] = 0; this.a[i] = ATM; this.s[i] = 0; this.strain[i] = 0; }
    if (kill.length) this.events.push('burst@' + (kill[0] % GW) + ',' + ((kill[0] / GW) | 0));
  }
  // ---- 7. goals ----
  count(m, x, y, w, h) { let n = 0; for (let yy = y; yy < y + h; yy++) for (let xx = x; xx < x + w; xx++) if (this.g[yy * GW + xx] === m) n++; return n; }
  goalsUpdate() {
    let all = this.goals.length > 0;
    for (const go of this.goals) {
      if (go.kind === 'T') go.cur = (go.work / 64) | 0;
      else if (go.kind === 'P') { const r = this.g[go.y * GW + go.x] === 0 ? this.rg[go.y * GW + go.x] : -1; const p = r < 0 ? 0 : this.P[r]; if (p >= go.thr * 16) go.cur++; else go.cur = 0; go.p = p; }
      else go.cur = this.count({ W: M.WATER, L: M.LAVA, O: M.OIL }[go.kind], go.x, go.y, go.w, go.h);
      if (go.cur < go.tgt) all = false;
    }
    if (all) { this.win++; if (this.win >= this.holdN) this.won = true; } else this.win = 0;
  }
  step() {
    this.events.length = 0;
    this.heat(); this.react(); this.gas(); this.labelLiq(); this.plugs(); this.labelIfBurst(); this.goalsUpdate();
    this.solve(); this.fall(); this.t++;
  }
  labelIfBurst() { if (this.events.some(e => e.startsWith('burst'))) { this.gas(); this.labelLiq(); } }
  // ---- tools ----
  gate(mat) {
    const g = this.g;
    for (const q of this.gates) if (q.mat === mat) {
      q.open ^= 1;
      for (let y = q.y; y < q.y + q.h; y++) for (let x = q.x; x < q.x + q.w; x++) {
        const i = y * GW + x;
        if (q.open) { if (g[i] === mat) { g[i] = 0; this.a[i] = ATM; this.s[i] = 0; } }
        else { if (g[i] === 0) this.pushGas(i); else if (LIQ[g[i]]) this.squeeze(i); g[i] = mat; this.a[i] = 0; this.s[i] = 0; }
      }
    }
  }
  squeeze(i) {      // a liquid cell under a closing gate or fresh clay moves to the nearest gas cell above its own body, else it is lost
    const g = this.g, m = g[i], st = this.stack, seen = new Uint8Array(GN); let h = 0, n = 0; st[n++] = i; seen[i] = 1;
    while (h < n) { const c = st[h++]; for (const d of [-GW, -1, 1, GW]) { const j = c + d; if (seen[j]) continue; seen[j] = 1; if (g[j] === 0) { this.pushGas(j); g[j] = m; this.s[j] = this.s[i]; return; } if (LIQ[g[j]]) st[n++] = j; } }
    this.lost[m === M.FIRE ? M.OIL : m]++;
  }
  gateAt(x, y) { for (const q of this.gates) if (x >= q.x - 1 && x <= q.x + q.w && y >= q.y - 1 && y <= q.y + q.h) return q; return null; }
  // how many dirt or clay cells the 3x3 cut centred on (cx, cy) takes
  cutCount(cx, cy) { let n = 0; const g = this.g; for (let y = cy - 1; y <= cy + 1; y++) for (let x = cx - 1; x <= cx + 1; x++) { if (x < 1 || x > GW - 2 || y < 1 || y > GH - 2) continue; const m = g[y * GW + x]; if (m === M.DIRT || m === M.CLAY) n++; } return n; }
  // honest cut (only in a chamber with a limited number of cuts): when the frame at (cx, cy) touches something, the cut goes to the
  // position within one cell of it that takes the most; the nearest one wins a tie, then the first in scan order (up before down, left before right)
  aimCut(cx, cy) {
    if (this.cutCount(cx, cy) === 0) return -1;
    let best = -1, bn = 0, bd = 99;
    for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) { const n = this.cutCount(cx + dx, cy + dy), d = dx * dx + dy * dy; if (n > bn || (n === bn && d < bd)) { best = (cy + dy) * GW + cx + dx; bn = n; bd = d; } }
    return best;
  }
  dig(cx, cy) {
    if (this.digs === 0) return 0; let n = 0; const g = this.g;
    if (this.digs > 0) { const a = this.aimCut(cx, cy); if (a < 0) return 0; cx = a % GW; cy = (a / GW) | 0; }
    for (let y = cy - 1; y <= cy + 1; y++) for (let x = cx - 1; x <= cx + 1; x++) { if (x < 1 || x > GW - 2 || y < 1 || y > GH - 2) continue; const i = y * GW + x; if (g[i] === M.DIRT || g[i] === M.CLAY) { if (g[i] === M.CLAY) this.clay++; g[i] = 0; this.a[i] = ATM; this.s[i] = 0; n++; } }
    if (n) { this.digUsed++; if (this.digs > 0) this.digs--; } return n;
  }
  putClay(cx, cy) {
    let n = 0; const g = this.g;
    if (this.clay <= 0) return 0;      // a placement is one lump: it costs LUMP (4) whatever number of cells it fills, or what is left
    for (let y = cy; y <= cy + 1; y++) for (let x = cx; x <= cx + 1; x++) { if (x < 1 || x > GW - 2 || y < 1 || y > GH - 2 || this.gateAt(x, y)) continue; const i = y * GW + x; if (g[i] === 0 || LIQ[g[i]]) { if (g[i] === 0) this.pushGas(i); else this.squeeze(i); g[i] = M.CLAY; this.a[i] = 0; this.s[i] = 0; n++; } }
    if (n > 0) { const c = Math.min(4, this.clay); this.clay -= c; this.clayUsed += c; }
    return n;
  }
  hash() { let h = 2166136261; for (let i = 0; i < GN; i++) { h = Math.imul(h ^ this.g[i], 16777619); h = Math.imul(h ^ (this.a[i] + this.s[i] * 1024), 16777619); } return h >>> 0; }
  // the state without the slow counters, to see whether anything still moves
  matHash() { let h = 2166136261; for (let i = 0; i < GN; i++) h = Math.imul(h ^ this.g[i], 16777619); return h >>> 0; }
  text(marks) { const out = []; for (let y = 0; y < GH; y++) { let r = ''; for (let x = 0; x < GW; x++) r += CH[this.g[y * GW + x]]; out.push(r); } return out; }
}
module.exports = { Sim, M, CH, GW, GH, GN, LIQ, ATM, BOIL };
