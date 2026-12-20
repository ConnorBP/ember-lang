// hub_reach.cjs - the enumerated reach search of plan 8.4 (HUB-2). For one gate (two footholds A and B of a room) the model-equal replica enumerates the takeoff (the run-up, so
// the takeoff offset and the coyote ticks), the A-hold length, the flutter tick, and (for rooms with foes) a knock-back at any tick from either side, always steering toward B.
// A candidate is a list of masks; its margin is measured in px:
//   a rise gate (B above A): the clearance above B's surface while the hitbox overlaps B (positive: the best jump clears it by this much)
//   a gap gate (B level or lower, or the uphill return of a glide gate): the horizontal depth the hitbox reaches into B when it comes down through B's surface level, minus 1
//     (Romi stands while one column of the hitbox is over floor, so a gap of w px needs w - 4 px of travel).
// A gate is passable with its ability by at least 6 px and unpassable without it (a negative margin: how far short the best candidate falls).
'use strict';
const { Model, L, R, A, B } = require('./hub_model.cjs');

// the foothold geometry, in px
function foot(g) {
  return { a0: g.a0 * 8, a1: g.a1 * 8 + 8, af: g.ay * 8, b0: g.b0 * 8, b1: g.b1 * 8 + 8, bf: g.by * 8 };
}

// one candidate: dir (L or R), takeoff tick jt, the A-hold h (ticks after the jump press, then released), the flutter tick f after the jump (0: none; it is held from then on, which is
// also what glides), a knock-back at tick kt (-1: none) from dir kd. Returns { margin, ok, masks, vClear, hDepth, landed }
function runOne(cart, tiles, ab, F, g, cand, mdl) {
  const C = cart.C;
  const m = mdl || new Model(cart, tiles, ab);
  m.t = tiles; m.ab = ab;
  Object.assign(m, { vx: 0, vy: 0, coyote: 0, buf: 0, drop: 0, flut: 0, dashed: 0, dash_t: 0, grace: 0, pips: C.HOVER_T, hovering: false, gliding: false, flut_t: 0, kb_t: 0, kb_dir: 0, web: false, prev: 0, inv: 0, face: cand.dir === L ? 1 : 0 });
  // start standing at the far end of A, away from B
  const east = F.b0 >= F.a1 - 1 || (F.b1 > F.a1 && F.b0 > F.a0);
  const startX = cand.startX;
  m.place(startX, F.af);
  m.step(0);                       // the cart replay's teleport consumes one idle tick, so the model does too
  const masks = [];
  let vClear = -1e9, hDepth = -1e9, maxDepth = -1e9, crossed = false, above = false, landedOn = false;
  const dir = cand.dir;
  const maxT = cand.jt + 140;
  for (let t = 0; t < maxT; t++) {
    let mask = (t >= cand.jt + cand.dd || t < cand.jt) ? dir : 0;       // the direction is released for dd ticks after the jump press (a vertical rise first, then the steer)
    if (t === cand.jt) mask |= A;
    else if (t > cand.jt) {
      const s = t - cand.jt;
      let heldA = s <= cand.h;
      if (cand.f > 0 && s >= cand.f) heldA = true;
      if (cand.f > 0 && s === cand.f - 1) heldA = false;
      if (heldA) mask |= A;
    }
    if (t < cand.jt && t === cand.jt - 1) { /* the jump press needs A released */ }
    masks.push(mask);
    if (cand.kt >= 0 && t === cand.kt) m.hurt(cand.kd);
    m.step(mask);
    if (m.hitKind(m.px, m.py, C.HB_W, C.HB_H, C.T_SPIKE) || (m.dash_t === 0 && m.grace === 0 && m.hitKind(m.px, m.py, C.HB_W, C.HB_H, C.T_VEIL))) return { vClear: -1e9, hDepth: -1e9, landedOn: false, masks };   // a spike or a veil ends the try
    const feet = m.py + C.HB_H;
    // overlap depth into B: how far the hitbox reaches over B's near edge (toward B), in px; B east of A: right edge minus b0; B west: b1 minus left edge
    const depth = (F.bDir > 0) ? (m.px + C.HB_W) - F.b0 : F.b1 - m.px;
    const overlap = (m.px + C.HB_W > F.b0 && m.px < F.b1);
    if (depth > maxDepth) maxDepth = depth;
    if (overlap) vClear = Math.max(vClear, F.bf - feet);
    if (feet < F.bf) above = true;
    if (above && !crossed && feet >= F.bf) { crossed = true; hDepth = depth - 1; }
    if (t > cand.jt + 2 && m.ground) {
      landedOn = overlap && feet === F.bf;
      break;
    }
    if (m.py > 140 || m.px < -20 || m.px > 180) break;
  }
  // a candidate that never came down through B's level has failed: its margin is how far short it fell (negative)
  if (!crossed) hDepth = Math.min(-0.5, maxDepth - 1, vClear > -1e8 ? vClear : 0);
  return { vClear, hDepth, landedOn, masks };
}

// the whole search for one gate: returns { best: {margin, cand...}, list of the three best }
function searchGate(cart, tiles, g, ab, opts) {
  const o = opts || {};
  const C = cart.C;
  const F = foot(g);
  const a0 = g.a0 * 8, a1 = g.a1 * 8 + 8;
  const mdl = new Model(cart, tiles, ab);
  const results = [];
  const rise = g.kind === 1;
  const dirs = (F.b0 >= a1 - 1) ? [R] : ((F.b1 <= a0 + 1) ? [L] : [L, R]);
  for (const dir of dirs) {
    F.bDir = dir === R ? 1 : -1;
    // the start: the far end of A (a hitbox standing on its last column), at most 70 px of run-up
    const farLeft = a0 - 5, farRight = a1 - 1;
    let startX = dir === R ? farLeft : farRight - 5;
    // the run-up never starts more than 64 px from the edge toward B
    const edgeX = dir === R ? a1 - 6 : a0;
    if (Math.abs(edgeX - startX) > 64) startX = dir === R ? edgeX - 64 : edgeX + 64;
    startX = Math.max(0, Math.min(154, startX));
    { const pm = new Model(cart, tiles, ab); while (startX < 154 && (pm.hitKind(startX, F.af - C.HB_H, C.HB_W, C.HB_H, C.T_SPIKE) || pm.hitSolid(startX, F.af - C.HB_H, C.HB_W, C.HB_H))) startX++; }
    // the tick at which a full-speed walk leaves the ledge (or reaches a wall)
    const probe = new Model(cart, tiles, ab);
    probe.place(startX, F.af);
    probe.face = dir === L ? 1 : 0;
    let tEdge = 0;
    for (let t = 0; t < 200; t++) {
      probe.step(dir); tEdge = t;
      // the edge of A toward B: the hitbox leaves A's columns, walks off, or meets a wall
      if (!probe.ground || (probe.vx === 0 && t > 3) || (dir === R ? probe.px >= a1 - 6 : probe.px <= a0 - 0)) break;
    }
    const jtLo = Math.max(0, tEdge - 14), jtHi = tEdge + 9;
    const holds = [0, 3, 6, 10, 14, 20, 30, 999];
    const kbList = [{ kt: -1, kd: 0 }];
    if (o.foes) for (let kt = 0; kt <= 70; kt += (o.fine ? 2 : 4)) { kbList.push({ kt, kd: -1 }); kbList.push({ kt, kd: 1 }); }
    const jts = new Set([1, 3, 6, 9]); for (let j = jtLo; j <= jtHi; j++) jts.add(j);
    for (const jt of jts) {
      for (const h of holds) {
        const fs = ((ab & 1) ? [0].concat(Array.from({ length: 22 }, (_, i) => 3 * i + 1)) : [0]);
        for (const f of fs) {
          for (const dd of [0, 8, 16]) for (const kb of kbList) {
            if (kb.kt >= 0 && (jt % 3 !== 0 || (f !== 0 && f % 2 !== 0))) continue;   // the knock-back search is coarser (it multiplies the cost)
            const cand = { dir, startX, jt, h, f, dd, kt: kb.kt, kd: kb.kd };
            const r = runOne(cart, tiles, ab, F, g, cand, mdl);
            const margin = rise ? r.vClear : r.hDepth;
            results.push({ margin, cand, landedOn: r.landedOn, masks: r.masks, vClear: r.vClear, hDepth: r.hDepth });
          }
        }
      }
    }
  }
  results.sort((x, y) => y.margin - x.margin);
  const pure = results.filter((r) => r.cand.kt < 0);       // no knock-back: the ones a lab replay on the cart can repeat
  return { best: results[0], top: results.slice(0, 3), topPure: pure.slice(0, 3), n: results.length };
}

module.exports = { searchGate, runOne, foot };
