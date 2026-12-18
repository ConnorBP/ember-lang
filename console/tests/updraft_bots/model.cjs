'use strict';
// Independent JS model of UPDRAFT's physics and of the generator's fairness rules (plan: Invariants I, C, D, B).
// It re-derives the reach tables from the physics consts in constants.ember, builds the coverage tables for EVERY
// attainable sideways speed, and checks a stream of generator records (the ledges, hazards and pickups the cart
// emits) against the rules. It shares no code with the cart.
const fs = require('fs');
const path = require('path');

const FP = 256;
const W = 160;

// the physics consts, parsed from the cart source so a retune moves the cart and the model together
function loadConsts(repo) {
  const src = fs.readFileSync(path.join(repo, 'console', 'carts', 'updraft', 'constants.ember'), 'utf8');
  const c = {};
  for (const m of src.matchAll(/^const ([A-Z_0-9]+): i64 = (-?\d+);/gm)) c[m[1]] = +m[2];
  return c;
}

function makeModel(C) {
  const { G, VB, VFALL, ACC, FRIC, VXMAX, VS, V_DRAFT, DRAFT_T, V_GUST, GUST_T, MARGIN_V, MARGIN_H } = C;
  // vertical profile from a launch: returns arrays alt[t], vy[t] (sub-px) for t = 0..n
  function vprofile(vy0, liftV, liftT, n) {
    const alt = [0], vy = [vy0];
    let a = 0, v = vy0, lt = liftT;
    for (let t = 1; t <= n; t++) {
      v -= G;
      if (lt > 0) { if (v < liftV) v = liftV; lt--; } else if (v < -VFALL) v = -VFALL;
      a += v; alt.push(a); vy.push(v);
    }
    return { alt, vy };
  }
  const N = 400;
  const normal = vprofile(VB, 0, 0, N);
  let apex = 0; for (const a of normal.alt) if (a > apex) apex = a;
  const HA = Math.floor(apex / FP);
  const DYCAP = HA - MARGIN_V;
  // descending crossing tick of d sub-px above the launch point
  function tcross(prof, d) {
    for (let t = 1; t < prof.alt.length; t++) if (prof.vy[t] < 0 && prof.alt[t - 1] >= d && prof.alt[t] < d) return t;
    return -1;
  }
  const TCROSS = []; for (let dy = 0; dy <= HA; dy++) TCROSS.push(tcross(normal, dy * FP));
  // horizontal: a policy is "hold dir for s ticks then release"; x[t] and prefix min/max per tick
  function hpath(vx0, dir, s, n) {
    const x = [0], mn = [0], mx = [0];
    let vx = vx0, p = 0, lo = 0, hi = 0;
    for (let t = 1; t <= n; t++) {
      const d = t <= s ? dir : 0;
      if (d !== 0) { vx += (vx * d < 0) ? d * (ACC + FRIC) : d * ACC; if (vx > VXMAX) vx = VXMAX; if (vx < -VXMAX) vx = -VXMAX; }
      else if (Math.abs(vx) <= FRIC) vx = 0; else vx -= Math.sign(vx) * FRIC;
      p += vx; if (p < lo) lo = p; if (p > hi) hi = p;
      x.push(p); mn.push(lo); mx.push(hi);
    }
    return { x, mn, mx };
  }
  // worst-case reach (px) in t ticks: arrive at full speed away, hold toward
  const worst = hpath(-VXMAX, 1, 400, N);
  const REACHW_T = worst.x.map((v) => Math.floor(v / FP));
  const REACHW = TCROSS.map((t) => (t < 0 ? 0 : REACHW_T[t]));
  const VXS = []; for (let v = -VXMAX; v <= VXMAX; v += 8) VXS.push(v);
  // COV[dy][wi] = Uint8Array over r in [-R0, R0] for each vx index: covered?
  const R0 = 220;
  const WIDTHS = [16, 24, 32];
  let COV = null;
  function buildCov(minDy, maxDy) {
    COV = {};
    for (let dy = minDy; dy <= maxDy; dy++) {
      const T = TCROSS[dy];
      COV[dy] = {};
      for (const wN of WIDTHS) COV[dy][wN] = VXS.map(() => new Uint8Array(2 * R0 + 1));
    }
    VXS.forEach((vx0, vi) => {
      for (const dir of [1, -1]) {
        for (let s = 0; s <= 130; s++) {
          const hp = hpath(vx0, dir, s, 130);
          for (let dy = minDy; dy <= maxDy; dy++) {
            const T = TCROSS[dy];
            const df = hp.x[T], dmin = hp.mn[T], dmax = hp.mx[T];
            if (dmin < Math.min(0, df) - 6 * FP || dmax > Math.max(0, df) + 6 * FP) continue;
            const dpx = Math.trunc(df / FP);
            for (const wN of WIDTHS) {
              const arr = COV[dy][wN][vi];
              for (let r = dpx - wN + 3; r <= dpx + 5; r++) if (r >= -R0 && r <= R0) arr[r + R0] = 1;
            }
          }
        }
      }
    });
  }
  // boost profiles
  const bell = vprofile(VS, 0, 0, N);
  const vent = vprofile(VB, V_DRAFT, DRAFT_T, N);
  function apexOf(p) { let a = 0; for (const v of p.alt) if (v > a) a = v; return a; }
  const APEX_B = Math.floor(apexOf(bell) / FP), APEX_V = Math.floor(apexOf(vent) / FP);
  // gust: entry vy anywhere in [-VFALL, VS]; the lift floor takes over at once
  function gustProf(vy0) { // starts with vy0, then the tick rule with lift
    const alt = [0], vy = [vy0]; let a = 0, v = vy0, lt = GUST_T;
    for (let t = 1; t <= N; t++) { v -= G; if (lt > 0) { if (v < V_GUST) v = V_GUST; lt--; } else if (v < -VFALL) v = -VFALL; a += v; alt.push(a); vy.push(v); }
    return { alt, vy };
  }
  const gustLo = gustProf(-VFALL), gustHi = gustProf(VS);
  return { C, HA, DYCAP, TCROSS, REACHW, REACHW_T, VXS, WIDTHS, buildCov, get COV() { return COV; }, R0, bell, vent, APEX_B, APEX_V, gustLo, gustHi, tcross, vprofile, hpath, normal };
}

const circD = (a, b) => { let d = (((b - a) % W) + W) % W; if (d > 80) d -= W; return d; };

// corridor of edge L -> N (plan 3.5): returns { lo, len, blo, bhi } with lo in [0,160)
function corridor(M, L, Nn) {
  const cl = L.x0 + L.w / 2, cn = Nn.x0 + Nn.w / 2, d = circD(cl, cn);
  const loL = L.x0 - L.amp, hiL = L.x0 + L.w + L.amp;
  const loN = cl + d - Nn.w / 2 - Nn.amp, hiN = cl + d + Nn.w / 2 + Nn.amp;
  const lo = Math.min(loL, loN) - 12, hi = Math.max(hiL, hiN) + 12;
  return { lo: ((lo % W) + W) % W, len: Math.min(W, hi - lo), blo: Math.min(L.alt, Nn.alt) - 1, bhi: L.alt + M.HA + 9 };
}
// swept boxes of hazards: x-arc [x0, x1) and altitude band [lo, hi] inclusive
function hazBox(h) {
  if (h.kind === 1) return { x0: h.x0, x1: h.x1 + 8, lo: h.alt, hi: h.alt + 5 };
  return { x0: h.x0, x1: h.x0 + 4, lo: h.alt - 53, hi: h.alt + 3 };
}
function arcHits(c, b) {
  if (c.blo > b.hi || b.lo > c.bhi) return false;
  if (c.len >= W) return true;
  if ((((b.x0 - c.lo) % W) + W) % W < c.len) return true;
  if ((((c.lo - b.x0) % W) + W) % W < b.x1 - b.x0) return true;
  return false;
}

// Check one stream. recs: { ledges:[{x0,alt,w,kind,amp,spd,off0,pad,route}], hazards:[...], picks:[...] }.
// Returns { failures:[{rule, msg}], stats }
function checkStream(M, recs, opt) {
  opt = opt || {};
  const C = M.C, fails = [];
  const fail = (rule, msg) => { if (fails.length < 50) fails.push({ rule, msg }); else fails.overflow = (fails.overflow || 0) + 1; };
  const led = recs.ledges.slice().sort((a, b) => a.alt - b.alt);
  const boxes = recs.hazards.map(hazBox);
  const stand = (l) => l.kind !== 3;
  const cov = M.COV;
  let minSlack = 1e9;
  // well formed
  for (const l of led) {
    if (l.kind === 0) continue;
    if (l.x0 - l.amp < 0 || l.x0 + l.w + l.amp > W) fail('form', 'ledge straddles the seam ' + JSON.stringify(l));
    if (![16, 24, 32].includes(l.w)) fail('form', 'bad width ' + JSON.stringify(l));
    if ((l.kind === 3 || l.kind === 4 || l.kind === 5) && l.amp !== 0) fail('form', 'kind with drift ' + JSON.stringify(l));
    if (l.route && l.kind === 3) fail('form', 'crumbling route ledge ' + JSON.stringify(l));
  }
  for (const h of recs.hazards) if (h.x0 < 0 || (h.kind === 1 ? h.x1 + 8 : h.x0 + 4) > W) fail('form', 'hazard out of the flue ' + JSON.stringify(h));
  // D: gaps between standable ledges
  const st = led.filter(stand);
  for (let i = 1; i < st.length; i++) if (st[i].alt - st[i - 1].alt > M.DYCAP) fail('D', 'gap ' + (st[i].alt - st[i - 1].alt) + ' px above alt ' + st[i - 1].alt);
  // I for every ledge but the floor, the vents and the bellows pad
  const topAlt = led[led.length - 1].alt;
  for (const L of led) {
    if (L.kind === 0 || L.kind === 5) continue;
    if (L.alt + M.HA + 20 > topAlt) continue; // the stream's frontier: successors not generated yet
    // landing positions on L
    let ps = [];
    for (let p = L.x0 - L.amp - 6; p <= L.x0 + L.amp + L.w - 2; p++) ps.push(p);
    if (L.kind === 4) { const pa = L.x0 + L.pad; ps = ps.filter((p) => !((((p + 4 - pa) % W) + W) % W < 8)); }
    let ok = false, best = null;
    for (const Nn of st) {
      const dy = Nn.alt - L.alt;
      if (dy <= 0) continue;
      if (dy > M.DYCAP) break;
      if (Nn === L) continue;
      const cl = L.x0 + L.w / 2, d = circD(cl, Nn.x0 + Nn.w / 2);
      const xnu = cl + d - Nn.w / 2; // unwrapped target left
      // I-b
      let bOk = true, slack = 1e9;
      const arrs = cov[dy][Nn.w];
      for (const p of ps) {
        for (let b = -Nn.amp; b <= Nn.amp && bOk; b++) {
          const r = xnu + b - p;
          if (r < -M.R0 || r > M.R0) { bOk = false; break; }
          for (let vi = 0; vi < arrs.length; vi++) if (!arrs[vi][r + M.R0]) { bOk = false; break; }
        }
        if (!bOk) break;
      }
      if (!bOk) { best = best || { N: Nn, why: 'I-b' }; continue; }
      // I-c
      const cor = corridor(M, L, Nn);
      if (boxes.some((bx) => arcHits(cor, bx))) { best = { N: Nn, why: 'I-c' }; continue; }
      ok = true;
      // slack: required sideways at the worst start vs REACHW - MARGIN_H
      // sideways travel still needed to put a foot on the target window (shrunk 1 px each side), worst over starts and drift
      let need = 0;
      for (const p of ps) for (const b of [-Nn.amp, Nn.amp]) {
        const r = xnu + b - p;
        const n1 = r - 5 > 0 ? r - 5 : (r + Nn.w - 3 < 0 ? -(r + Nn.w - 3) : 0);
        if (n1 > need) need = n1;
      }
      minSlack = Math.min(minSlack, M.REACHW[dy] - need);
      break;
    }
    if (!ok) fail(best ? best.why : 'I-a', 'no standable successor for ledge ' + JSON.stringify(L) + (best ? ' best candidate ' + JSON.stringify(best.N) : ''));
  }
  // B: boosts
  const bres = { bellows: 0, vent: 0, gust: 0 };
  function boostCheck(name, startsP, alt0, profLo, profHi, gAltLo, gAltHi) {
    // N altitudes window from the apex range
    const aLo = alt0 + gAltLo + Math.min(...[profLo, profHi].map((p) => Math.max(...p.alt) / FP));
    const aHi = alt0 + gAltHi + Math.max(...[profLo, profHi].map((p) => Math.max(...p.alt) / FP));
    if (aHi + 20 > topAlt) return null; // frontier
    const lo = Math.floor(aHi) - 80, hi = Math.floor(aLo) - 1;
    for (const Nn of st) {
      if (Nn.alt < lo || Nn.alt > hi) continue;
      // crossing tick of N: the smallest over the profile and trigger variants
      let T = 1e9;
      for (const p of [profLo, profHi]) for (const g of [gAltLo, gAltHi]) {
        const t = M.tcross(p, (Nn.alt - alt0 - g) * FP); if (t < 0) { T = -1; break; } T = Math.min(T, t);
        if (T < 0) break;
      }
      if (T < 0) continue;
      const reach = M.REACHW_T[T] - M.C.MARGIN_H;
      // worst circular distance from a start to the nearest foot-left position that lands on N (window shrunk 1 px)
      let dmax = 0;
      for (const p of startsP) {
        const q = ((p % W) + W) % W;
        for (let b = -Nn.amp; b <= Nn.amp; b++) {
          const wlo = Nn.x0 + b - 5, whi = Nn.x0 + b + Nn.w - 3;
          const inside = (((q - wlo) % W) + W) % W <= whi - wlo;
          const dd = inside ? 0 : Math.min((((wlo - q) % W) + W) % W, (((q - whi) % W) + W) % W);
          if (dd > dmax) dmax = dd;
        }
      }
      if (reach >= dmax) return { N: Nn, reach, dmax };
    }
    return false;
  }
  for (const L of led) {
    if (L.kind === 4) {
      const pa = L.x0 + L.pad, starts = []; for (let p = pa - 4; p <= pa + 3; p++) starts.push(p);
      const r = boostCheck('bellows', starts, L.alt, M.bell, M.bell, 0, 0);
      if (r === false) fail('B', 'no recovery ledge after bellows ' + JSON.stringify(L)); else if (r) bres.bellows++;
    } else if (L.kind === 5) {
      const starts = []; for (let p = L.x0 - 6; p <= L.x0 + L.w - 2; p++) starts.push(p);
      const r = boostCheck('vent', starts, L.alt, M.vent, M.vent, 0, 0);
      if (r === false) fail('B', 'no recovery ledge after vent ' + JSON.stringify(L)); else if (r) bres.vent++;
    }
  }
  for (const k of recs.picks) {
    if (k.kind !== 2) continue;
    const starts = []; for (let p = 0; p < W; p++) starts.push(p);
    const r = boostCheck('gust', starts, k.alt, M.gustLo, M.gustHi, -7, 7);
    if (r === false) fail('B', 'no recovery ledge after gust ' + JSON.stringify(k)); else if (r) bres.gust++;
  }
  return { failures: fails, overflow: fails.overflow || 0, minSlack, boosts: bres };
}

// The margin rule: on the designated edge of every route ledge (route -> next route) and of every extra ledge (extra -> the route ledge of its
// row), the sideways travel still needed from the worst landing position to the nearest foot position on the target, worst over the target's drift,
// leaves MARGIN_H px of the worst-case reach (and the edge's dy is within DY_CAP).
function checkMargins(M, recs) {
  const fails = [], C = M.C;
  const led = recs.ledges.slice().sort((a, b) => a.alt - b.alt);
  const route = led.filter((l) => l.route);
  let worst = 1e9;
  const edge = (L, Nn) => {
    const dy = Nn.alt - L.alt;
    if (dy <= 0 || dy > M.DYCAP) { fails.push('dy ' + dy + ' out of range for ' + JSON.stringify(L)); return; }
    const d = Math.abs(circD(L.x0 + L.w / 2, Nn.x0 + Nn.w / 2));
    const need = d + L.w / 2 + L.amp - Nn.w / 2 + Nn.amp; // worst start to the nearest point of the target's landing window
    const slack = M.REACHW[dy] - need;
    if (slack < worst) worst = slack;
    if (slack < C.MARGIN_H) fails.push('margin ' + slack + ' < ' + C.MARGIN_H + ' on ' + JSON.stringify(L) + ' -> ' + JSON.stringify(Nn));
  };
  const topAlt = led[led.length - 1].alt;
  for (let i = 1; i < route.length; i++) if (route[i - 1].kind !== 0) edge(route[i - 1], route[i]); // the floor is full width: no sideways budget
  for (const E of led) {
    if (E.route || E.kind === 0) continue;
    const Nn = route.find((r) => r.alt > E.alt);
    if (Nn) edge(E, Nn);
  }
  return { failures: fails, minSlack: worst };
}
module.exports = { checkMargins, loadConsts, makeModel, checkStream, corridor, hazBox, arcHits, circD, FP, W };
