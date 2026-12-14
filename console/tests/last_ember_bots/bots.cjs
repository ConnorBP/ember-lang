'use strict';
// Two bots for LAST EMBER. Both see only what is on screen: the hazards the cart has spawned.
//   naive  - reacts at fixed distances, no lookahead (a player cruising on habit)
//   solver - searches input sequences through the cart's own physics (model.cjs) and replans as hazards appear
const Mo = require('./model.cjs');
const { FP, GY, PX, K_NONE, K_PUDDLE, K_SHARD, K_DROP, K_FLAKE, K_KINDLE, A, DOWN } = Mo;

const PX0 = PX + 1, PX1 = PX + 7;

function isDamage(kind) { return kind !== K_NONE && kind !== K_KINDLE; }

// ---------------------------------------------------------------- naive
// Fixed distances in pixels, no physics: jump when a low hazard is jumpAt px from the flame's front and hold
// for `hold` frames; hop for kindling kindleAt px away; do not take off under a falling drop that is within
// dropAt px; in the air, drop fast when a hazard at flame height is within duckAt px.
function makeNaive(opt = {}) {
  const JUMP_AT = opt.jumpAt ?? 14;
  const HOLD = opt.hold ?? 13;
  const KINDLE_AT = opt.kindleAt ?? 22;
  const DUCK_AT = opt.duckAt ?? 40;
  const DROP_AT = opt.dropAt ?? 0;
  const SCALE_BY_SPEED = !!opt.scaleBySpeed;
  let holdLeft = 0;
  return {
    name: 'naive',
    act(s, ext) {
      let held = false, down = false;
      const prevHeld = !!s._prevHeld;
      const reach = (px) => (SCALE_BY_SPEED ? Math.round(px * s.speed / 768) : px);
      const top = Mo.div(s.py, FP) - Mo.flameH(s.heat) + 2, bot = Mo.div(s.py, FP);
      if (s.ground) {
        let groundNear = false, kindleNear = false, dropOver = false, urgent = false;
        for (const h of s.hz) {
          if (h.kind === K_NONE) continue;
          const b = Mo.hazBox(h, ext);
          const ahead = b[0] - PX1;
          if (b[2] <= PX0) continue;
          const low = b[3] > GY - 14;
          if (isDamage(h.kind) && low && ahead <= reach(JUMP_AT)) { groundNear = true; if (ahead <= 2) urgent = true; }
          if (h.kind === K_KINDLE && ahead <= reach(KINDLE_AT) && ahead >= 0) kindleNear = true;
          if (DROP_AT > 0 && h.kind === K_DROP && !low && ahead <= DROP_AT) dropOver = true;
        }
        if ((groundNear || kindleNear) && (!dropOver || urgent) && !prevHeld) { held = true; holdLeft = HOLD - 1; }
      } else {
        if (holdLeft > 0) { held = true; holdLeft -= 1; }
        for (const h of s.hz) {
          if (!isDamage(h.kind)) continue;
          const b = Mo.hazBox(h, ext);
          const ahead = b[0] - PX1;
          if (b[2] <= PX0 || ahead > reach(DUCK_AT)) continue;
          if (b[3] < GY - 14 && b[1] < bot + 4 && b[3] > top - 4) { down = true; held = false; holdLeft = 0; }
        }
      }
      return (held ? A : 0) | (down ? DOWN : 0);
    },
  };
}

// ---------------------------------------------------------------- solver
// Projects the known hazards H frames ahead (they move without regard to the player), then a depth-first
// search over per-frame inputs (hold jump, hold down) finds a sequence with no damage, preferring one that
// eats kindling while the flame is not full. Memoised on the full player state.
function project(s, H, cfg, ext) {
  const hz = s.hz.map((h) => ({ ...h }));
  let speed = s.speed, t = s.t;
  const frames = [];
  let lastNeeded = 0, lastKindle = 0;
  for (let f = 1; f <= H; f++) {
    speed = Mo.nextSpeed(speed, t, cfg.cap, cfg.rampEvery, ext, s.score + Math.floor((f - 1) * s.heat * speed / 1024));
    t += 1;
    const dmg = [], kin = [];
    for (let i = 0; i < hz.length; i++) {
      const h = hz[i];
      if (h.kind === K_NONE) continue;
      if (!Mo.stepHaz(h, speed, ext)) continue;
      const b = Mo.hazBox(h, ext);
      if (b[2] > PX0 - 1 && b[0] < PX1 + 1) {
        if (h.kind === K_KINDLE) kin.push({ i, b }); else dmg.push(b);
      }
      if (b[2] > PX0 - 1) { if (h.kind === K_KINDLE) lastKindle = f; else lastNeeded = f; }
    }
    frames.push({ dmg, kin });
  }
  return { frames, lastNeeded, lastKindle };
}

// Depth-first over per-frame inputs, memoised on a bucketed state (pixel height, vy/32, flags, invulnerable
// frames, heat, hits): a bucket that failed at a frame is not tried again. Every plan returned is an exact
// trajectory; the buckets only prune near-duplicates, so the search can miss a needle-thin escape.
function dfsPlan(s, prevHeld, frames, H, wantKindle, allowHits, budget) {
  const dead = [];
  for (let f = 0; f <= H + 1; f++) dead.push(new Set());
  const seq = new Array(H);
  let nodes = 0, out = false;
  let kinMask = 0;
  function dfs(f, py, vy, fl, inv, heat, hits, got) {
    if (f > H) return !wantKindle || got;
    if (++nodes > budget) { out = true; return false; }
    const key = (((((Mo.div(py, FP) * 256 + ((vy >> 5) + 128)) * 8 + fl) * 64 + Math.min(inv, 63)) * 4 + heat) * 4 + hits) * 2 + (got ? 1 : 0);
    if (dead[f].has(key)) return false;
    const ground = (fl & 1) !== 0, prevH = (fl & 4) !== 0;
    const order = ground ? (wantKindle ? ORD_GROUND_K : ORD_GROUND) : (prevH ? ORD_AIR_HELD : ORD_AIR);
    const fr = frames[f - 1];
    for (const ai of order) {
      const held = ai === 1 || ai === 3, down = ai >= 2;
      const q = { py, vy, ground, flared: (fl & 2) !== 0, prevHeld: prevH, inv };
      Mo.stepPlayer(q, held, down);
      let h2 = heat, hl = hits, g2 = got, ok = true;
      const top = Mo.div(q.py, FP) - Mo.flameH(heat) + 2, bot = Mo.div(q.py, FP);
      let took = 0;
      for (const k of fr.kin) {
        if (!(kinMask & (1 << k.i)) && Mo.hits(k.b, PX0, top, PX1, bot)) { took |= 1 << k.i; if (h2 < 3) h2 += 1; g2 = true; }
      }
      for (const b of fr.dmg) {
        if (q.inv === 0 && Mo.hits(b, PX0, top, PX1, bot)) {
          hl += 1; h2 -= 1; q.inv = 48;
          if (h2 <= 0 || hl > allowHits) { ok = false; break; }
        }
      }
      if (!ok) continue;
      const ph = q.ground || !q.flared ? q.prevHeld : false;
      const nfl = (q.ground ? 1 : 0) | (q.flared ? 2 : 0) | (ph ? 4 : 0);
      seq[f - 1] = (held ? A : 0) | (down ? DOWN : 0);
      kinMask |= took;
      if (dfs(f + 1, q.py, q.vy, nfl, q.inv, h2, hl, g2)) return true;
      kinMask &= ~took;
      if (out) return false;
    }
    dead[f].add(key);
    return false;
  }
  const fl0 = (s.ground ? 1 : 0) | (s.flared ? 2 : 0) | (prevHeld ? 4 : 0);
  const ok = dfs(1, s.py, s.vy, fl0, s.inv, s.heat, 0, false);
  return { seq: ok ? seq : null, nodes, out };
}
const ORD_GROUND = [0, 1], ORD_GROUND_K = [1, 0], ORD_AIR = [0, 1, 2, 3], ORD_AIR_HELD = [1, 0, 3, 2];

// What a player can see: a hazard whose left edge has crossed into the 160 px view, or a falling drop,
// whose landing ripple is drawn from the frame it spawns. With a reaction time of `react` frames, a hazard
// counts only once it has been in view that long.
function onScreen(h, speed = 0, react = 0, ext = null) {
  if (h.kind === K_NONE) return false;
  if (h.kind === K_DROP) return h.t > react;
  if (h.kind >= 6 && ext && ext.onScreen) return ext.onScreen(h, speed, react);
  const extra = h.kind === K_FLAKE ? 96 : h.kind === 6 ? 64 : h.kind === 7 ? 80 : h.kind === 9 ? 160 : 0;
  if (h.kind === 8) return h.t > react;
  return h.x < 160 * FP - react * (speed + extra);
}

function makeSolver(cfg = {}) {
  const C = { cap: cfg.cap ?? 768, rampEvery: cfg.rampEvery ?? 10, horizon: cfg.horizon ?? 100, budget: cfg.budget ?? 300000, react: cfg.react ?? 0 };
  C.kindleBudget = cfg.kindleBudget ?? C.budget / 4;
  let plan = [];
  const stats = { replans: 0, plannedHits: 0, nodes: 0, maxNodes: 0, noPlan: 0, budgetOuts: 0 };

  function search(s, prevHeld, ext) {
    const proj = project(s, C.horizon, C, ext);
    const run = (wantKindle, allowHits, budget) => {
      const H = Math.min(C.horizon, Math.max(proj.lastNeeded, wantKindle ? proj.lastKindle : 0) + 2);
      const r = dfsPlan(s, prevHeld, proj.frames, H, wantKindle, allowHits, budget);
      stats.nodes += r.nodes; stats.maxNodes = Math.max(stats.maxNodes, r.nodes);
      if (r.out) stats.budgetOuts += 1;
      return r.seq;
    };
    let p = null;
    if (proj.lastKindle > 0) p = run(true, 0, C.kindleBudget);
    if (!p) p = run(false, 0, C.budget);
    for (let k = 1; k <= 2 && !p; k++) { p = run(false, k, C.budget); if (p) stats.plannedHits += 1; }
    return p;
  }

  // the queued plan, replayed against the hazards known now: still no new damage, and long enough?
  function planStillGood(s, prevHeld, ext) {
    if (plan.length === 0) return false;
    const proj = project(s, plan.length, C, ext);
    if (proj.lastNeeded >= plan.length) return false;
    const q = { py: s.py, vy: s.vy, ground: s.ground, flared: s.flared, prevHeld, inv: s.inv };
    const heat = s.heat;
    for (let f = 1; f <= plan.length; f++) {
      const m = plan[f - 1];
      Mo.stepPlayer(q, (m & A) !== 0, (m & DOWN) !== 0);
      const top = Mo.div(q.py, FP) - Mo.flameH(heat) + 2, bot = Mo.div(q.py, FP);
      for (const b of proj.frames[f - 1].dmg) if (q.inv === 0 && Mo.hits(b, PX0, top, PX1, bot)) return false;
    }
    return true;
  }

  let prevHeld = false;
  let known = '';
  return {
    name: 'solver',
    stats,
    act(s0, ext) {
      const s = { ...s0, hz: s0.hz.map((h) => (onScreen(h, s0.speed, C.react, ext) ? h : { ...h, kind: K_NONE })) };
      const ids = s.hz.map((h) => h.kind).join(',');
      if (ids !== known || !planStillGood(s, prevHeld, ext)) {
        stats.replans += 1;
        const p = search(s, prevHeld, ext);
        if (!p) stats.noPlan += 1;
        plan = p || [];
      }
      known = ids;
      const m = plan.length ? plan.shift() : 0;
      prevHeld = (m & A) !== 0;
      return m;
    },
  };
}

module.exports = { makeNaive, makeSolver, project, onScreen };
