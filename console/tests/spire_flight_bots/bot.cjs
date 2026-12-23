// bot.cjs - the SPIRE FLIGHT planner: reads a state dump (lib.cjs parse) and picks one of nine moves by a 16-tick lookahead.
// Bullets are constant velocity (plan 5.2), telegraphs are still until they arm, walls drift left at 1 px/t, a lightning column is
// a strike in [60, 74) of its own clock. The bot holds A (autofire), presses B only when every move meets a bullet, and steers
// toward the nearest foe on its row (or the boss), then toward pick-ups.
'use strict';
const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32;
const MOVES = [[0, 0, 0], [L, -1, 0], [R, 1, 0], [U, 0, -1], [D, 0, 1], [L | U, -1, -1], [L | D, -1, 1], [R | U, 1, -1], [R | D, 1, 1]];
const EW = [0, 5, 5, 5, 5, 4, 4, 8, 5, 5, 6], EH = [0, 4, 5, 5, 5, 4, 4, 5, 4, 5, 4];
// the enemy kinds' leftward drift in px/t (the bot's model of their bodies)
const EV = [0, 0.75, 0.4, 1, 0.6, 1.25, 1, 0.5, 0.75, 1, 0.35];
const H = 16;

function clampH(x, y) { return [Math.min(154, Math.max(6, x)), Math.min(138, Math.max(16, y))]; }

// the first tick in 1..H at which a heart moving (dx, dy) px/t from (x, y), holding that move, is hit; and the smallest clearance seen
function evalMove(s, mv) {
  const [, mx, my] = mv;
  const sp = (mx && my) ? 1.06 : 1.5;
  let x = s.hx, y = s.hy, clear = 99;
  const wind = s.wind / 256;
  for (let t = 1; t <= H; t++) {
    [x, y] = clampH(x + mx * sp + (wind || 0), y + my * sp);
    if (t <= 3 && s.inv > t) continue;                      // still invulnerable (the hit's i-frames, a bloom)
    for (const b of s.bullets) {
      let bx = b.x, by = b.y;
      if (b.s === 1) { const m = Math.max(0, t - b.t); bx += b.vx * m; by += b.vy * m; if (t <= b.t) continue; }
      else { bx += b.vx * t; by += b.vy * t; }
      const r = (b.k === 2 ? 3 : 2) + 1.2;
      const dx = Math.abs(bx - x), dy = Math.abs(by - y);
      if (dx <= r && dy <= r) return { hit: t, clear: 0 };
      const c = Math.max(dx, dy) - r; if (c < clear) clear = c;
    }
    for (const e of s.enemies) {
      if (e.k === 4) continue;                              // pods are harmless
      const ex = e.x - EV[e.k] * t;
      const dx = Math.abs(ex - x) - (EW[e.k] + 2), dy = Math.abs(e.y - y) - (EH[e.k] + 2);
      if (dx <= 0 && dy <= 0) return { hit: t, clear: 0 };
      const c = Math.max(dx, dy); if (c < clear) clear = c;
    }
    if (s.bo_on && s.bo_st === 1) {
      const dx = Math.abs(s.bo_x / 256 - x) - 15, dy = Math.abs(s.bo_y / 256 - y) - 14;
      if (dx <= 0 && dy <= 0) return { hit: t, clear: 0 };
    }
    for (const h of s.hazards) {
      if (h.k === 1) {
        const hx = h.x - t;
        if (x + 3 >= hx && x - 3 <= hx + h.w && y + 3 >= h.y && y - 3 <= h.y + h.h) return { hit: t, clear: 0 };
      } else if (h.k === 2) {
        const tt = h.t + t;
        if (tt >= 58 && tt <= 76 && x + 3 >= h.x && x - 3 <= h.x + h.w) return { hit: t, clear: 0 };
      }
    }
  }
  return { hit: 0, clear };
}

// pick the move; returns { mask, bloom }
function decide(s, ctx) {
  const wantA = A;
  let targetY = 77, targetX = 40;
  const ahead = s.enemies.filter((e) => e.x > s.hx && e.x < 200 && e.k !== 3 || (e.k === 3 && e.x > s.hx));
  if (s.bo_on) { targetY = s.bo_y / 256; targetX = 34; }
  else if (ahead.length) {
    ahead.sort((a, b) => (a.x - s.hx) * 0.5 + Math.abs(a.y - s.hy) - ((b.x - s.hx) * 0.5 + Math.abs(b.y - s.hy)));
    targetY = ahead[0].y;
  }
  // pick-ups: Thistle first, then the rest; an owned weapon's pickup raises its level
  let pk = null;
  for (const p of s.pickups) { const d = Math.abs(p.x - s.hx) + Math.abs(p.y - s.hy); if (p.x < 150 && (!pk || d < pk.d)) pk = { p, d }; }
  if (pk && pk.d < 160) { targetY = pk.p.y; targetX = pk.p.x; }
  const res = MOVES.map((mv) => ({ mv, r: evalMove(s, mv) }));
  const safe = res.filter((o) => o.r.hit === 0);
  if (!safe.length) {
    const bloom = s.bloom > 0 && s.fs === 1 && s.inv === 0;
    // the move that is hit latest
    res.sort((a, b) => b.r.hit - a.r.hit);
    return { mask: wantA | res[0].mv[0], bloom };
  }
  let best = null;
  for (const o of safe) {
    const sp = (o.mv[1] && o.mv[2]) ? 1.06 : 1.5;
    let ny = Math.min(138, Math.max(16, s.hy + o.mv[2] * sp * 8)), nx = Math.min(154, Math.max(6, s.hx + o.mv[1] * sp * 8));
    let score = Math.min(o.r.clear, 8) * 6 - Math.abs(ny - targetY) * 1.0 - Math.abs(nx - targetX) * (pk ? 0.8 : 0.25);
    if (o.mv[0] === 0) score += 1;
    if (!best || score > best.score) best = { score, mv: o.mv };
  }
  return { mask: wantA | best.mv[0], bloom: false };
}

module.exports = { decide, evalMove, MOVES, A, B, L, R, U, D };
