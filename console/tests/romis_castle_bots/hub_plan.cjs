// hub_plan.cjs - the bots' jump planner: it searches the model-equal replica (hub_model.cjs) for a standing takeoff that lands on a target foothold, so a route bot does not hard-code
// pixels. A leap starts standing still at x (so a lag in the inputs only delays the whole sequence: the trajectory is the same), holds a direction toward the target, presses A,
// holds it for h ticks, optionally flutters at tick f (and then holds A, which also glides), and lands. The search prefers takeoffs whose neighbours (x +- 1, 2 px) also land,
// so one pixel of error in the walk to the takeoff does not matter. Hazards the model does not simulate (spikes, veils) reject a candidate that touches them.
'use strict';
const { Model, L, R, A, D } = require('./hub_model.cjs');

const HOLDS = [0, 3, 6, 9, 12, 16, 22, 30, 999];

function touches(m, C, kinds) {
  for (const k of kinds) if (m.hitKind(m.px, m.py, C.HB_W, C.HB_H, k)) return true;
  return false;
}

// run one leap in the model; returns { ok, ticks, masks, px } (ok: lands with feet on tg.feet and at least `need` px of the hitbox over [tg.x0, tg.x1))
function simLeap(cart, tiles, ab, x, feet, cand, tg, mdl) {
  const C = cart.C;
  const m = mdl || new Model(cart, tiles, ab);
  m.t = tiles; m.ab = ab;
  Object.assign(m, { vx: 0, vy: 0, coyote: 0, buf: 0, drop: 0, flut: 0, dashed: 0, dash_t: 0, grace: 0, pips: C.HOVER_T, hovering: false, gliding: false, flut_t: 0, kb_t: 0, kb_dir: 0, web: false, prev: 0, face: cand.dir === L ? 1 : 0 });
  m.place(x, feet);
  m.step(0);                       // settle (the first tick of a leap sees support)
  const masks = [];
  const T = cand.maxT || 200;
  for (let t = 0; t < T; t++) {
    let mask = cand.dir;
    const s = t - 1;
    if (cand.h >= 0) {
      if (t === 1) mask |= A;
      else if (t > 1) {
        let held = s <= cand.h;
        if (cand.f > 0 && s >= cand.f) held = true;
        if (cand.f > 0 && s === cand.f - 1) held = false;
        if (held) mask |= A;
      }
    }
    if (cand.dropAt !== undefined && t === cand.dropAt) mask = D | A;
    masks.push(mask);
    m.step(mask);
    if (touches(m, C, [C.T_SPIKE, C.T_VEIL])) return { ok: false };
    if (m.py > 135) return { ok: false };
    if (tg.exit === 'up' && m.py + 5 < 0) return { ok: true, masks, ticks: t + 1, px: m.px };
    if (tg.exit === 'down' && m.py + 5 >= 128) return { ok: true, masks, ticks: t + 1, px: m.px };
    if (tg.exit === 'west' && m.px + 3 < 0) return { ok: true, masks, ticks: t + 1, px: m.px };
    if (tg.exit === 'east' && m.px + 3 >= 160) return { ok: true, masks, ticks: t + 1, px: m.px };
    if (t > 3 && m.ground) {
      const f = m.py + C.HB_H;
      if (tg.exit) return { ok: false };
      const over = Math.min(m.px + C.HB_W, tg.x1) - Math.max(m.px, tg.x0);
      return { ok: f === tg.feet && over >= (tg.need || 4), masks, ticks: t + 1, px: m.px, feet: f, over };
    }
  }
  return { ok: false };
}

// the plan: from the platform [p0, p1) px at feet `feet` to the target. Returns { x, dir, h, f, masks, ticks, robust } or null
const cache = new Map();
function planLeap(cart, tiles, ab, from, tg, opts) {
  const o = opts || {};
  const key = JSON.stringify([tiles.join('').length, tiles.reduce((a, b) => (a * 31 + b) | 0, 7), ab, from, tg, o.fixedX, o.holds, o.noFlutter]);
  if (cache.has(key)) return cache.get(key);
  const C = cart.C;
  const mdl = new Model(cart, tiles, ab);
  const mid = (tg.x0 + tg.x1) / 2, fmid = (from.x0 + from.x1) / 2;
  const dirs = tg.exit === 'up' || tg.exit === 'down' ? [L, R] : (mid >= fmid ? [R, L] : [L, R]);
  const hasF = (ab & 1) && !o.noFlutter;
  const fs = hasF ? [0].concat(Array.from({ length: 31 }, (_, i) => 1 + 2 * i)) : [0];
  const xs = [];
  if (o.fixedX !== undefined) xs.push(o.fixedX);
  else for (let x = from.x0 - 5; x <= from.x1 - 1; x++) xs.push(x);
  const ok = new Map();   // "x|dir|h|f" -> result
  const holds = o.holds || HOLDS;
  const tryOne = (x, dir, h, f) => {
    const k = x + '|' + dir + '|' + h + '|' + f;
    if (ok.has(k)) return ok.get(k);
    const r = simLeap(cart, tiles, ab, x, from.feet, { dir, h, f }, tg, mdl);
    ok.set(k, r);
    return r;
  };
  let best = null;
  for (const dir of dirs) for (const h of holds) for (const f of fs) {
    for (const x of xs) {
      const r = tryOne(x, dir, h, f);
      if (!r.ok) continue;
      // robustness: neighbours in x that also land (each of the four), and in f
      let rob = 0;
      for (const d of [-2, -1, 1, 2]) { if (xs.length > 1 && tryOne(x + d, dir, h, f).ok) rob++; }
      if (f > 0) for (const d of [-2, 2]) if (tryOne(x, dir, h, f + d).ok) rob++;
      const score = rob * 1000 - r.ticks - (h === 999 ? 0 : 0);
      if (!best || score > best.score) best = { x, dir, h, f, masks: r.masks, ticks: r.ticks, robust: rob, score, px: r.px };
    }
  }
  cache.set(key, best);
  return best;
}

module.exports = { planLeap, simLeap };
