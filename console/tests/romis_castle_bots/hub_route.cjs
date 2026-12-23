// hub_route.cjs - the route planner for the Castle tests (plan 8.4): from the model-equal replica (hub_model.cjs) it builds, per room and ability set, the graph of standing places
// ("nodes": a run of hitbox positions on one floor line) and the leaps between them, with the room edges followed into the next room, and plans a path from any node to a goal.
// A leap is a standing takeoff: hold a direction, press A at tick 1, hold it h ticks, flutter at tick f (A held from then on, which also glides), or walk off (h = -1).
// It is searched, not hard-coded, so a moved tile moves the route with it. Spikes and veils (without a dash) reject a leap; foes are the executor's business.
'use strict';
const { Model, L, R, U, A, B, D } = require('./hub_model.cjs');

const HOLDS = [-2, -1, 0, 3, 6, 9, 12, 16, 22, 30, 999];
const RUNUPS = [1, 6, 12, 20];   // the tick of the jump press: the run-up before it (a run along the floor line keeps its speed into the leap)
// the rooms of the cart, in room-table order, read from its source (hub_model.loadCart): the world is the whole castle, so no exit leads out of it
const ROOM_NAMES = require('./hub_model.cjs').loadCart(require('path').resolve(__dirname, '..', '..', '..')).order;
const ALL_ROOMS = ROOM_NAMES;

class World {
  // cart: loadCart result; exits: HUB_EXITS parsed (room*4+d -> room or -1)
  // opts.webs: keep the cobwebs as tiles (the graph of a player who never casts); by default they count as burnt, and the Runner burns them on entering a room
  constructor(cart, exits, opts) {
    this.cart = cart; this.C = cart.C; this.exits = exits; this.nodeCache = new Map(); this.edgeCache = new Map();
    // the whole-castle route (the walk test) holds the Castle Crest by the time it reaches the Crown Gate, so the model's gate (kind 20) is open; the other users keep the gate shut
    Model.crestDefault = !!(opts && opts.all);
    this.raw = (opts && opts.all ? ALL_ROOMS : ROOM_NAMES).map((n) => cart.rooms[n].kinds); this.keepWebs = !!(opts && opts.webs);
    this.tiles = this.raw.map((t) => (this.keepWebs ? t : Array.from(t, (k) => (k === cart.C.T_WEB ? 0 : k))));
    this.mdl = new Model(cart, this.tiles[0], 0);
  }
  // the webs of room r as the cart has them now (a set of tile indices; null puts the room back to the world's default): the planner then leaps through
  // the web that is really there, not through an assumed-burnt room
  setWebs(r, set) {
    const T = this.C.T_WEB;
    this.tiles[r] = set ? Array.from(this.raw[r], (k, i) => (k === T ? (set.has(i) ? k : 0) : k)) : (this.keepWebs ? this.raw[r] : Array.from(this.raw[r], (k) => (k === T ? 0 : k)));
    (this.webSig = this.webSig || {})[r] = set ? [...set].sort((a, b) => a - b).join(',') : '';      // edges are cached per web set, so a repeated burn costs nothing
  }
  // the standing runs of a room: [{id, room, feet, x0, x1}] (hitbox-left positions x0..x1 inclusive)
  nodes(r) {
    if (this.nodeCache.has(r)) return this.nodeCache.get(r);
    const C = this.C, m = new Model(this.cart, this.tiles[r], 0), out = [];
    for (let row = 1; row <= 15; row++) {
      let run = null;
      for (let x = -5; x <= 159; x++) {
        const feet = row * 8;
        const ok = x >= 0 && x <= 154 && !m.hitSolid(x, feet - C.HB_H, C.HB_W, C.HB_H) && m.floorRow(x, feet, C.HB_W) !== 0 &&
          !m.hitKind(x, feet - C.HB_H, C.HB_W, C.HB_H, C.T_SPIKE);
        if (ok) { if (run) run.x1 = x; else { run = { room: r, feet, x0: x, x1: x }; out.push(run); } } else run = null;
      }
    }
    out.forEach((n, i) => { n.id = i; });
    this.nodeCache.set(r, out);
    return out;
  }
  nodeAt(r, x, feet) {
    for (const n of this.nodes(r)) if (n.feet === feet && x >= n.x0 && x <= n.x1) return n;
    return null;
  }
  // one leap from node n (standing at x): returns { room, x, feet, masks, ticks, via: [rooms crossed] } or null
  leap(n, x, ab, cand, xsub, foes) {
    const C = this.C, m = this.mdl;
    let room = n.room;
    m.t = this.tiles[room]; m.ab = ab;
    Object.assign(m, { vx: 0, vy: 0, coyote: 0, buf: 0, drop: 0, flut: 0, dashed: 0, dash_t: 0, grace: 0, pips: C.HOVER_T, hovering: false, gliding: false, flut_t: 0, kb_t: 0, kb_dir: 0, web: false, prev: 0, inv: 0, face: cand.dir === L ? 1 : 0 });
    m.place(x, n.feet);
    if (xsub !== undefined) m.x = xsub;
    m.step(0);
    const masks = [], via = [], path = []; let ys = null;
    let air = false, frozen = 0;
    for (let t = 0; t < 220; t++) {
      let mask = cand.dir;
      const s = t - cand.jt;
      if (cand.h === -2) { if (t === 1) mask = D | A | cand.dir; }       // drop through a plank (down + A)
      else if (cand.h >= 0) {
        if (t === cand.jt) mask |= A;
        else if (t > cand.jt) {
          let held = s <= cand.h;
          if (cand.f > 0 && s >= cand.f) held = true;
          if (cand.f > 0 && s === cand.f - 1) held = false;
          if (held) mask |= A;
        }
      }
      masks.push(mask);
      if (frozen > 0) {                    // the frozen ticks of a room flip (hub_flip_step: HUB_PARTS + 1): no physics, and a press made on them reads as up on the next tick
        frozen--;
        m.prev = mask & m.prev;
        continue;
      }
      m.step(mask);
      path.push(m.px); (ys = ys || []).push(m.py);
      if (foes && !via.length) {
        for (const f of foes) {
          if (f.bottom === n.feet) continue;           // a foe on the takeoff line is fought, not leapt through
          const reach = f.w / 2 + 3 + Math.min(12, f.v * (t + 1));      // a walker may be up to 12 px farther along its patrol by the landing (round 6: with 6 the bot landed 1 px into a snail it had predicted past)
          if (Math.abs(m.px + 3 - f.cx) < reach && m.py < f.bottom + 2 && m.py + C.HB_H > f.top - 2 && !f.near) return null;
        }
      }
      if (m.hitKind(m.px, m.py, C.HB_W, C.HB_H, C.T_SPIKE)) return null;
      if (m.dash_t === 0 && m.grace === 0 && m.hitKind(m.px, m.py, C.HB_W, C.HB_H, C.T_VEIL)) return null;
      if (m.py > 135 || m.py < -20) {
        // a vertical edge: cross when the centre passes it
      }
      const cx = m.px + 3, cy = m.py + 5;
      let d = -1;
      if (cx < 0) d = 0; else if (cx >= 160) d = 1; else if (cy < 0) d = 2; else if (cy >= 128) d = 3;
      if (d >= 0) {
        const to = this.exits[room * 4 + d];
        if (to < 0) return null;                    // a wall edge holds Romi in; never a useful leap
        if (via.length >= 1) return null;
        frozen = 5; via.push(to); room = to; m.t = this.tiles[room];
        if (d === 0) m.x += 160 * 256; else if (d === 1) m.x -= 160 * 256; else if (d === 2) m.y += 128 * 256; else m.y -= 128 * 256;
      }
      if (!m.ground) air = true;
      if (air && m.ground) {
        const f = m.py + C.HB_H;
        const nn = this.nodeAt(room, m.px, f);
        if (!nn) return null;
        // a landing is only a landing if Romi stays on it once the buttons are released: the slide of a run (up to 7 ticks of friction) must not carry Romi off the floor line
        for (let k = 0; k < 16; k++) { m.step(0); if (!m.ground || m.py + C.HB_H !== f) return null; }
        return { room, x: m.px, feet: f, node: nn, masks, ticks: t + 1, via, path, ys };
      }
      if (cand.h < 0 && t > 150) return null;
    }
    return null;
  }
  // all outgoing leaps of a node under ab: Map of "room:id" -> the best (most robust: widest set of takeoff x) edge, kept as { to, x, cand, masks, ticks, via, nOk }
  edges(n, ab) {
    const key = n.room + ':' + n.id + ':' + ab + ':' + ((this.webSig && this.webSig[n.room]) || '');
    if (this.edgeCache.has(key)) return this.edgeCache.get(key);
    const hasF = (ab & 1) !== 0;
    const fs = hasF ? [0, 4, 8, 12, 16, 20, 26, 32, 40, 52] : [0];
    const xs = [];
    for (let x = n.x0; x <= n.x1; x += 4) xs.push(x);
    if (xs[xs.length - 1] !== n.x1) xs.push(n.x1);
    const out = new Map();
    // a leap is a run-up from the far end of the run (jt ticks of walking, then the jump) or a standing/short-run takeoff from a few x
    const far = (dir) => (dir === R ? Math.min(n.x0 + 2, n.x1) : Math.max(n.x1 - 2, n.x0));   // two px in from a ledge end: a tap-walker can overshoot by one
    const runJt = []; for (let j = 1; j <= Math.min(70, Math.ceil((n.x1 - n.x0) * 0.9) + 14); j++) runJt.push(j);
    for (const dir of [L, R]) for (const h of HOLDS) for (const f of (h < 0 ? [0] : fs)) {
      const combos = [];
      if (h === -2) { for (const x of xs) combos.push([x, 1]); }
      else if (h < 0) combos.push([dir === R ? n.x1 : n.x0, 1]);
      else {
        for (const jt of runJt) combos.push([far(dir), jt]);
        for (const x of xs) for (const jt of [1, 6]) combos.push([x, jt]);
      }
      for (const [x, jt] of combos) {
        const r = this.leap(n, x, ab, { dir, h, f, jt });
        if (!r) continue;
        if (r.node === n && !r.via.length) continue;
        const k = r.room + ':' + r.node.id;
        const cur = out.get(k);
        const c = { x, cand: { dir, h, f, jt }, ticks: r.ticks, via: r.via };
        if (!cur) out.set(k, { to: r.node, x, cand: c.cand, masks: r.masks, ticks: r.ticks, via: r.via, nOk: 1, list: [c] });
        else { cur.nOk++; if (cur.list.length < 400) cur.list.push(c); }
      }
    }
    this.edgeCache.set(key, out);
    return out;
  }
  // BFS over nodes from `starts` under ab; returns Map key -> { node, prev, edge }
  // goal (optional): stop as soon as a node satisfying it is found (the first goal node of a full search, in the same discovery order), so a plan costs only the edges up to it
  reach(starts, ab, banned, goal, rooms) {
    const seen = new Map(), q = [];
    for (const s of starts) { seen.set(s.room + ':' + s.id, { node: s, prev: null, edge: null }); q.push(s); }
    for (let i = 0; i < q.length; i++) {
      const n = q[i];
      if (rooms && !rooms.has(n.room)) continue;
      for (const [k, e] of this.edges(n, ab)) {
        if (seen.has(k) || (banned && (banned.get(n.room + ':' + n.id + '>' + k) || 0) >= 3)) continue;
        seen.set(k, { node: e.to, prev: n.room + ':' + n.id, edge: e });
        if (goal && goal(e.to)) return seen;
        q.push(e.to);
      }
    }
    return seen;
  }
  // the rooms on a shortest exit path (or within two hops of one) from room r0 to any room holding a node that satisfies goal: a plan searches only these first
  corridor(r0, goal, slack) {
    const ex = this.exits, dist = (src) => { const d = new Array(ex.length / 4).fill(99); d[src] = 0; const q = [src]; for (let i = 0; i < q.length; i++) for (let k = 0; k < 4; k++) { const t = ex[q[i] * 4 + k]; if (t >= 0 && d[t] === 99) { d[t] = d[q[i]] + 1; q.push(t); } } return d; };
    const goalRooms = []; for (let r = 0; r < ex.length / 4; r++) if (this.nodes(r).some(goal)) goalRooms.push(r);
    if (!goalRooms.length) return null;
    const dS = dist(r0), best = Math.min(...goalRooms.map((g) => dS[g]));
    const dGs = goalRooms.map((g) => dist(g));
    const out = new Set();
    for (let r = 0; r < ex.length / 4; r++) if (dGs.some((dg) => dS[r] + dg[r] <= best + (slack || 0))) out.add(r);
    return out;
  }
  pathTo(seen, goalKey) {
    const path = [];
    let k = goalKey;
    while (seen.get(k) && seen.get(k).prev) { path.push(seen.get(k).edge); k = seen.get(k).prev; }
    return path.reverse();
  }
  roomsOf(seen) { return new Set([...seen.values()].map((v) => v.node.room)); }
}


// ---- the executor: drives a Sess (lib.cjs) along a planned route with real masks ----
class Runner {
  constructor(S, world) { this.S = S; this.W = world; this.s = null; this.masks = []; this.legs = 0; this.replans = 0; this.fails = 0; }
  step(m) {
    if (this.lagQ) { this.lagQ.push(m); m = this.lagQ.shift(); }
    this.masks.push(m); this.s = this.S.st(m);
    (this.roomAt = this.roomAt || []).push(this.s.room);
    (this.hpAt = this.hpAt || []).push(this.s.mode === 1 ? this.s.hp : -1);
    (this.pendAt = this.pendAt || []).push(this.s.mode === 1 && this.s.pend >= 0);      // a room flip in progress (the cart's own flag: the hub test classifies flip ticks by it, never by cost)
    const h = (this.hist = this.hist || []); h.push(this.s); if (h.length > 40) h.shift();
    return this.s;
  }
  // the state as the player saw it n ticks ago (the screen a reaction late)
  view(n) { const h = this.hist || []; return h[Math.max(0, h.length - 1 - n)] || this.s; }
  idle(n) { for (let i = 0; i < n; i++) this.step(0); }
  ab() { return this.S.slot(1) & 15; }
  px() { return this.s.x / 256; }
  feet() { return Math.floor(this.s.y / 256) + 10; }
  playing() { return this.s.mode === 1 && this.s.hstate === 0; }
  locate() { return this.W.nodeAt(this.s.room, Math.floor(this.px()), this.feet()); }
  settle(max) { let n = 0; while (!(this.s.ground && this.s.vx === 0 && this.s.vy === 0) && n++ < (max || 150)) this.step(0); return n < (max || 150); }
  // walk to the pixel x on the current floor line (taps for the last pixels), then stand still
  walkTo(x, max, tol) {      // tol: stop within this many px (a leap run-up is searched again from the exact position, so a takeoff needs no pixel-exact stand; with lag a pixel-exact tap loop overshoots for hundreds of ticks)
    let n = 0;
    const room = this.s.room;
    const lg = this.lag || 0;
    while (Math.abs(this.px() - x) > 10 + 2 * lg && n++ < (max || 400)) { this.step(this.px() < x ? R : L); if (this.s.room !== room) return false; }
    { let k = 0; this.idle(lg + 1); while (this.s.vx !== 0 && k++ < 40) this.step(0); }
    const off = () => tol ? Math.abs(this.px() - x) > tol : Math.floor(this.px()) !== Math.floor(x);
    // with lag, the last px are covered by presses of h ticks (h = 8..1, the longest whose run and slide, in px, do not pass x), not by one-tick taps of 0.16 px each
    const SLIDE = [0, 0.16, 0.59, 1.31, 2.34, 3.59, 5.16, 7.03, 9.19];
    const hold = (d) => { let h = 1; while (h < 8 && SLIDE[h + 1] <= d) h++; return h; };
    while (off() && n++ < (max || 400)) { const m = this.px() < x ? R : L; for (let h = lg > 0 ? hold(Math.abs(this.px() - x)) : 1; h > 0; h--) this.step(m); this.idle(lg + 1); if (lg > 0) { let k = 0; while (this.s.vx !== 0 && k++ < 30) this.step(0); } }
    let k = 0; while (this.s.vx !== 0 && k++ < 30) this.step(0);
    return !off();
  }
  // the ground foes on Romi's floor line within `range` px: [{i, k, dx (foe centre minus Romi centre), z}]
  threats(range) {
    const out = [], H = { 1: 8, 5: 10, 7: 12, 8: 10, 9: 8 }, Wd = { 1: 8, 5: 12, 7: 10, 8: 10, 9: 8 };
    for (let i = 0; i < 6; i++) {
      const k = this.s['e' + i + 'k'];
      if (!H[k]) continue;
      const bottom = this.s['e' + i + 'y'] + H[k];
      const dx = this.s['e' + i + 'x'] + Wd[k] / 2 - (this.px() + 3);
      if (Math.abs(bottom - this.feet()) <= 6 && Math.abs(dx) <= range) out.push({ i, k, dx, z: this.s['e' + i + 'z'], t: this.s['e' + i + 't'], v: this.s['e' + i + 'v'] });
    }
    return out;
  }
  // foes standing on a ledge 6..36 px above Romi's line within `range` px: a jump-cast (a bolt flies level at the hitbox's middle, so cast at the top of a hop)
  above(range) {
    const out = [], H = { 1: 8, 5: 10, 7: 12, 8: 10 }, Wd = { 1: 8, 5: 12, 7: 10, 8: 10 };
    for (let i = 0; i < 6; i++) {
      const k = this.s['e' + i + 'k'];
      if (!H[k]) continue;
      const bottom = this.s['e' + i + 'y'] + H[k], dx = this.s['e' + i + 'x'] + Wd[k] / 2 - (this.px() + 3);
      if (bottom <= this.feet() - 6 && bottom >= this.feet() - 40 && Math.abs(dx) <= range) out.push({ i, k, dx, top: this.s['e' + i + 'y'], bottom });
    }
    return out;
  }
  jumpCast(t) {
    const dirTo = t.dx < 0 ? L : R;
    this.step(dirTo); this.step(0); this.settle(30);
    this.step(A | 0);
    for (let n = 0; n < 40; n++) {
      const mid = this.feet() - 5, ft = this.s['e' + t.i + 'y'];   // where the hitbox middle will be when a press lands
      const aligned = mid >= ft && mid <= t.bottom;
      this.step(A | (aligned && this.s.cd === 0 ? B : 0));
      if (aligned && this.s.cd !== 0) break;
      if (this.s.ground && n > 3) break;
    }
    this.settle(60);
  }
  // clear the foes that stand on this floor line: face the nearest, cast when it is within 40 px (a Guard only after its thrust, from outside its reach), wait for the cooldown
  // one input tick, then the lag ticks it takes to land, so the next decision sees its effect
  act(m) { this.step(m); this.idle(this.lag || 0); }
  fight(maxTicks) {
    let used = 0, lastCast = -99;
    for (;;) {
      if (!this.playing() || used > (maxTicks || 900)) return used;
      const th = this.threats(70).filter((x) => !(x.k === 7 && this.onStack())).sort((a, b) => Math.abs(a.dx) - Math.abs(b.dx));
      if (!th.length) {
        const ab2 = this.above(44).filter((f) => f.k === 5 || f.k === 1 || Math.abs(f.dx) >= 14).sort((a, b) => Math.abs(a.dx) - Math.abs(b.dx));
        if (ab2.length && (this.aboveTries = (this.aboveTries || 0) + 1) <= 40) { if (ab2[0].k === 5 || ab2[0].k === 1) used += this.underCast(ab2[0], 500); else { this.jumpCast(ab2[0]); used += 40; } continue; }
        return used;
      }
      const t = th[0], d = Math.abs(t.dx);
      const face = t.dx < 0 ? L : R;
      const facing = (this.s.face === 1) === (t.dx < 0);
      if (t.k === 7) { used += this.guardFight(t.i, 900 - used); continue; }      // the Thimble Guard: the human routine, decisions on the delayed view
      if (d > 40) { if (d > 62) return used; this.step(face); used++; continue; }
      if (!facing) { this.step(face); this.step(0); used += 2; continue; }
      if (d < 14) { this.step(t.dx < 0 ? R : L); used++; continue; }
      if (this.s.cd === 0) { this.step(B); used++; } else { this.step(0); used++; }
    }
  }
  // before a leap onto a short floor with a guard on it (a stack): wait, standing off its row, until the guard walks to the far end of its patrol (its post, away from the
  // landing), so the landing is as far from its spear as the stack allows; the decision is made on the view `react` ticks old
  waitGuardEnd(node) {
    if (!this.stackNode(node)) return;
    const gi = [0, 1, 2, 3, 4, 5].find((i) => this.s['e' + i + 'k'] === 7 && Math.abs(this.s['e' + i + 'y'] + 12 - node.feet) <= 6);
    if (gi === undefined) return;
    const react = this.react === undefined ? 3 : this.react, lag = this.lag || 0;
    const east = this.px() > node.x1;       // Romi comes from the east: the far end is the guard's west limit
    for (let k = 0; k < 400; k++) {
      const v = this.view(react), gx = v['e' + gi + 'x'], lo = v['e' + gi + 'p'] >> 8, hi = v['e' + gi + 'p'] & 255;
      if (v['e' + gi + 'z'] === 0 && (east ? gx <= lo + 1 : gx >= hi - 1) && v['e' + gi + 'v'] === (east ? 1 : -1) * 0 + v['e' + gi + 'v']) return;
      this.step(0);
    }
  }
  // Romi stands on a short floor (a book stack, under 40 px): a guard here is passed, not fought: land, then leave inside its tell
  // a stack: a floor line above the room's floor that a Thimble Guard stands on (round 5: the safe stack of L4 is 80 px long, so the old 'under 40 px' test no longer found it and the bot fought the guard at the stack's west edge and stepped back off it)
  stackNode(n) { return !!n && n.feet < 120 && [0, 1, 2, 3, 4, 5].some((i) => this.s['e' + i + 'k'] === 7 && Math.abs(this.s['e' + i + 'y'] + 12 - n.feet) <= 6); }
  onStack() { return this.stackNode(this.locate()); }
  hurry() { for (const t of this.threats(66)) if (t.k === 7) return true; return false; }
  // the Thimble Guard as a player plays it (plan 2.5, I5): every decision is made on the screen `react` ticks ago, and every input lands `lag` ticks late.
  //   patrol: walk toward it; blue shield (the tell): back away `bk` ticks, then stand facing it; spear out: stand; shield down (open): turn if needed, then one cast;
  //   red shield (alarmed: no opening is coming until it fades): hold the spot (step away only from inside the reach), throw nothing.
  guardFight(gi, maxT) {
    const react = this.react === undefined ? 3 : this.react, lag = this.lag || 0, bk = this.back === undefined ? 0 : this.back;
    const room = this.s.room;
    let stuck = 0, lastX = 0, lastTap = -999, castWin = -1, backLeft = 0, prevZ = -1, t = 0;
    for (; t < Math.max(60, maxT || 900); t++) {
      if (!this.playing() || this.s.room !== room || this.s['e' + gi + 'k'] !== 7) break;
      const v = this.view(react), s = this.s;
      const p = { w: v['e' + gi + 'yf'], z: v['e' + gi + 'z'], gx: v['e' + gi + 'x'], rx: v.x / 256, face: v.face };
      const toward = (p.rx + 3) < p.gx + 5 ? R : L, away = toward === L ? R : L;
      const facingToward = (toward === R) === (p.face === 0);
      const tap = (dir) => { if (t - lastTap > lag + react) { lastTap = t; return dir; } return 0; };
      let m = 0;
      if (p.z !== prevZ) { if (p.z === 1) backLeft = bk; prevZ = p.z; }
      const dist = Math.abs(p.rx + 3 - (p.gx + 5));
      if (p.z === 0) m = dist > 48 ? toward : 0;      // walk up to casting range (the bolt flies 48 px; the lunge reaches 38) and stand
      else if (p.z === 1 && p.w === 0 && bk === 0) { m = dist > 50 ? toward : (dist < 36 ? away : 0); if (m === 0 && !facingToward) m = tap(toward); }      // blue shield: hold the sweet spot, 36..50 px
      else if (p.z === 1 && p.w !== 0) {      // a red shield (alarmed: nothing depends on where Romi stands, the alarm wears off by itself): hold the spot, step away only from inside the reach
        m = dist < 36 ? away : 0; stuck = 0;
      } else if (p.z === 1) { if (backLeft > 0) { m = away; backLeft--; } else if (!facingToward) m = tap(toward); }
      else if ((p.z === 2 && p.w === 0) || p.z === 3) { if (!facingToward) m = tap(toward); else if (castWin < 0 || t - castWin > 30) { m = B; castWin = t; } }      // the spear out (or stuck in the floor): one cast, so the bolt lands while it is stuck; an alarmed guard's jab (red shield) is waited out
      this.step(m);
    }
    return t;
  }
  // a foe on a plank above: stand under it (|dx| <= 3 on the delayed view) and cast straight up (UP+B), waiting under its patrol rather than chasing it (lag-proof)
  underCast(f, maxT) {
    const lag = this.lag || 0, react = this.react === undefined ? 3 : this.react, room = this.s.room;
    const lo = this.s['e' + f.i + 'p'] >> 8, hi = this.s['e' + f.i + 'p'] & 255;
    const nd = this.locate();
    let tx = Math.round(this.px());
    if (hi > 0 && nd) { const mid = Math.round((lo + hi) / 2) - 3; tx = Math.max(nd.x0, Math.min(nd.x1, Math.max(lo - 2, Math.min(hi, tx)))); if (Math.abs(this.px() - mid) < 60 && tx < lo - 4) tx = lo; }
    if (Math.abs(this.px() - tx) > 4) this.walkTo(tx);
    let used = 0, lastCast = -99;
    for (; used < (maxT || 500); used++) {
      if (!this.playing() || this.s.room !== room || this.s['e' + f.i + 'k'] !== f.k) break;
      const v = this.view(react + lag), scx = v['e' + f.i + 'x'] + 6, rcx = v.x / 256 + 3;
      let m = 0;
      if (Math.abs(scx - rcx) <= 3 && v.cd === 0 && used - lastCast > 3 + lag) { m = U | B; lastCast = used; }
      this.step(m);
    }
    this.idle(lag + 1);
    return used;
  }
  // hunt the ground foes of this room one by one before moving on: go to a node that holds the foe, walk to 40 px from it, fight
  hunt() {
    if (this.noHunt) return;
    const H = { 1: 8, 5: 10, 7: 12, 8: 10 }, Wd = { 1: 8, 5: 12, 7: 10, 8: 10 };
    this.tries = this.tries || new Map();
    for (let round = 0; round < 8; round++) {
      let best = null;
      for (let i = 0; i < 6; i++) {
        const k = this.s['e' + i + 'k'];
        if (!H[k]) continue;
        const key = this.s.room + ':' + i;
        if ((this.tries.get(key) || 0) >= 3) continue;
        const cx = this.s['e' + i + 'x'] + Wd[k] / 2, bottom = this.s['e' + i + 'y'] + H[k];
        const node = this.W.nodeAt(this.s.room, Math.floor(cx - 3), bottom) || this.W.nodes(this.s.room).find((n) => n.feet === bottom && cx - 3 >= n.x0 - 8 && cx - 3 <= n.x1 + 8);
        if (!node) continue;
        if (k === 7) { const here = this.locate(); if (!here || here.id !== node.id || this.onStack()) continue; }      // a Thimble Guard is fought from its own floor; one on a stack above is passed (land, leave inside its tell)
        if (this.feet() - bottom >= 6 && this.feet() - bottom <= 44 && Math.abs(cx - (this.px() + 3)) < 70) { this.tries.set(key, (this.tries.get(key) || 0) + 1); this.aboveTries = 0; this.fight(300); continue; }
        const d = Math.abs(cx - (this.px() + 3)) + Math.abs(bottom - this.feet());
        if (!best || d < best.d) best = { i, k, cx, node, d, key };
      }
      if (!best) return;
      this.tries.set(best.key, (this.tries.get(best.key) || 0) + 1);
      if (this.log) this.log(`hunt foe ${best.i} k${best.k} cx ${best.cx.toFixed(0)} node ${best.node.id} (${best.node.x0}..${best.node.x1}) from ${this.px().toFixed(1)}`);
      this.noHunt = true;
      try {
        const here = this.locate();
        if (!here || here.id !== best.node.id) { if (!this.goto((n) => n.room === best.node.room && n.id === best.node.id, 12)) continue; }
        const tx = Math.max(best.node.x0, Math.min(best.node.x1, Math.round(best.cx - 3 + (this.px() < best.cx - 3 ? -1 : 1) * (best.k === 7 ? 60 : 44))));
        if (best.k === 7) { for (let n2 = 0; n2 < 200 && Math.abs(this.px() - tx) > 12; n2++) { this.step(this.px() < tx ? R : L); if (!this.playing()) break; } this.idle(1 + (this.lag || 0)); }   // a Guard is approached loosely: exact taps would walk into its tell
        else this.walkTo(tx);
        this.fight(500);
      } finally { this.noHunt = false; }
      if (!this.playing()) return;
    }
  }
  // run one edge: choose the candidate whose takeoff is nearest and whose model run from Romi's exact position lands on the target
  runEdge(n, e, ab) {
    const here = this.px();
    const list = e.list.slice().sort((a, b) => Math.abs(a.x - here) - Math.abs(b.x - here) || a.ticks - b.ticks);
    const H = { 1: 8, 5: 10, 7: 12, 8: 10 }, Wd = { 1: 8, 5: 12, 7: 10, 8: 10 }, V = { 1: 0.5, 5: 0.25, 7: 0.5, 8: 0 };
    const foes = [];
    for (let i = 0; i < 6; i++) {
      const k = this.s['e' + i + 'k'];
      if (!H[k]) continue;
      const cx = this.s['e' + i + 'x'] + Wd[k] / 2, top = this.s['e' + i + 'y'];
      // a foe already within 26 px of Romi on Romi's own line is being fought, not avoided
      const same = Math.abs(top + H[k] - this.feet()) <= 6 && Math.abs(cx - (this.px() + 3)) < 26;
      foes.push({ cx, top, bottom: top + H[k], w: Wd[k], v: V[k], near: same });
    }
    this.foes = foes;
    let tried = 0;
    for (let i = 0; i < list.length; i++) {
      const c = list[i];
      const r0 = this.W.leap(n, c.x, ab, c.cand, undefined, foes);
      if (!r0 || r0.node !== e.to) continue;
      if (this.tryLeap(n, e, ab, c)) return true;
      if (++tried >= 6) return false;
    }
    // no leap keeps clear of the foes: take the nearest takeoff anyway
    for (let i = 0; i < Math.min(4, list.length); i++) if (this.tryLeap(n, e, ab, list[i])) return true;
    return false;
  }
  // the fewest-ticks leap from Romi's exact position that lands on e.to (and keeps clear of the foes); { cand, ticks } or null
  exact(n, e, ab, c, foes) {
    const fs = (ab & 1) ? [0, 4, 8, 12, 16, 20, 26, 32, 40, 52] : [0];
    let best = null;
    for (const dir of [L, R]) for (const h of [-2, -1, 0, 3, 6, 9, 12, 16, 22, 30, 999]) for (const f of (h < 0 ? [0] : fs)) for (const jt of (h < 0 ? [1] : [1, 2, 3, 5, 8, 12, 17, 23, 30, 38])) {
      const cand = { dir, h, f, jt };
      const r = this.W.leap(n, c.x, ab, cand, this.s.x, foes);
      if (r && r.node === e.to && (!best || r.ticks < best.ticks)) best = { cand, ticks: r.ticks };
    }
    return best;
  }
  tryLeap(n, e, ab, c) {
    const rush = this.hurry();      // a guard in its sight: no walking about, take off from here
    if (!rush) { if (!this.walkTo(c.x, 400, (this.lag || 0) > 0 ? 1.5 : 0)) { if (this.dbg) this.dbg('walk fail', c.x, this.px()); return false; } this.idle(this.lag || 0); }
    // search again from Romi's exact position (sub-pixels and all): the grid candidate c only chose where to stand
    let r = null;
    for (let k = 0; k < 4 && !r; k++) {
      r = this.exact(n, e, ab, c, this.foes) || (this.s.hp >= 2 ? this.exact(n, e, ab, c, []) : null);
      if (r) break;
      this.walkTo(c.x + [1, 2, -1, -2][k]); this.idle((this.lag || 0) + 1);      // a window a pixel or two wide is tried at the pixels beside it (one tap moves a fraction of a pixel, so the sub-pixel is a matter of the pixel)
    }
    if (!r) {      // the grid candidate was a pixel that only works at some sub-pixels: look along the whole floor (every third pixel, nearest first) for a pixel that has a leap, and walk there
      const xs = []; for (let x = n.x0; x <= n.x1; x += 3) xs.push(x);
      xs.sort((a, b) => Math.abs(a - this.px()) - Math.abs(b - this.px()));
      for (const x of xs) {
        let ok = false;
        for (const dir of [L, R]) { for (const h of [-2, -1, 0, 3, 6, 9, 12, 16, 22, 30, 999]) { for (const f of ((ab & 1) ? [0, 8, 16, 26, 40] : [0])) { for (const jt of [1, 3, 8, 17, 30]) { const rr = this.W.leap(n, x, ab, { dir, h, f, jt }, x * 256 + 40, this.foes); if (rr && rr.node === e.to) { ok = true; break; } } if (ok) break; } if (ok) break; } if (ok) break; }
        if (ok && this.walkTo(x)) { this.idle((this.lag || 0) + 1); r = this.exact(n, e, ab, c, this.foes) || this.exact(n, e, ab, c, []); if (r) { c = { x, cand: r.cand }; break; } }
      }
    }
    if (!r) { if (this.dbg) this.dbg('no exact leap', c.x, this.px(), JSON.stringify(this.foes), 'ents', [0,1,2,3].map((i) => this.s['e' + i + 'k'] + '@' + this.s['e' + i + 'x'] + ',' + this.s['e' + i + 'y']).join(' ')); return false; }
    c = { x: c.x, cand: r.cand };
    const rp = this.W.leap(n, c.x, ab, c.cand, this.s.x);
    if (!rp) return false;
    // let the Paper Kites of the room pass: wait (up to 300 ticks) until none comes within 16 px of Romi's path (kites fly 0.5 px/t)
    for (let w = 0; w < 300; w++) {
      let bad = false;
      for (let i = 0; i < 6 && !bad; i++) {
        if (this.s['e' + i + 'k'] !== 6) continue;
        const kx = this.s['e' + i + 'x'] + 5, v = this.s['e' + i + 'v'] || 1;
        for (let tt = 0; tt < rp.path.length; tt += 3) if (Math.abs(kx + v * 0.5 * tt - (rp.path[tt] + 3)) < 16) { bad = true; break; }
      }
      if (!bad) break;
      this.step(0);
    }
    this.waitGuardEnd(e.to);
    const r2 = this.W.leap(n, c.x, ab, c.cand, this.s.x);
    if (!r2 || r2.node !== e.to) return false;
    this.step(0);
    const pred = r2.path.slice(), act = [], actY = [];
    for (const m of r2.masks) { this.step(m); act.push(this.px()); actY.push(Math.floor(this.s.y / 256)); if (!this.playing()) break; }
    if (this.dbgLeap) this.dbgLeap({ n, e, cand: c.cand, x0: this.s.x, pred, act, predY: r2.ys, actY, masks: r2.masks });
    this.settle(160);
    (this.usedLegs = this.usedLegs || []).push({ room: n.room, cand: c.cand, to: e.to, x: c.x });
    return true;
  }
  // the cobwebs of L1 are burnt on the first leg after entering it (the graph counts them as burnt). The web hangs over the entry ledge and holds every jump down
  // (a forward B burns only the row of tiles it flies along): cast west and east at x 140, then straight up (UP+B) at x 140 and at x 146, positions read after the lag
  burnWebs() {
    if (this.s.room !== 8) { if (this.burnedVisit) this.W.setWebs(8, null); this.burnedVisit = false; return; }
    if (this.burnedVisit || this.noBurn || !this.playing()) return;
    this.burnedVisit = true;
    const lag = this.lag || 0;
    this.W.setWebs(8, null);
    for (const [tx, m] of [[140, 'L'], [140, 'R'], [140, 'U'], [146, 'U']]) {
      this.walkTo(tx); this.idle(6 + lag);
      if (m === 'U') this.step(U | B); else { this.step(m === 'L' ? L : R); this.step(0); this.step(B); }
      this.idle(19 + lag);
    }
    this.W.setWebs(8, new Set(this.S.webTiles()));      // plan from the webs that are left
  }
  // go to the first node satisfying goal(node); returns true on arrival (within maxLegs legs)
  goto(goal, maxLegs) {
    for (let leg = 0; leg < (maxLegs || 60); leg++) {
      if (!this.playing()) { this.idle(1); continue; }
      if (!this.settle(200)) { this.fails++; }
      this.burnWebs();
      this.fight(600);
      this.hunt();
      if (!this.playing()) continue;
      if (!this.settle(60)) continue;
      const n = this.locate();
      if (!n) { if (this.s.ground && (this.px() > 154 || this.px() < 0)) { for (let k2 = 0; k2 < 4; k2++) this.step(this.px() > 80 ? L : R); } this.idle(2); this.fails++; if (this.fails > 40) return false; continue; }
      if (goal(n)) return true;
      const ab = this.ab();
      this.banned = this.banned || new Map();
      let seen = null;
      if (this.roomsOnly) seen = this.W.reach([n], ab, this.banned, goal, this.roomsOnly);      // a control that searches only these rooms (no fallback to the whole castle)
      else for (const slack of [0, 2, -1]) {      // the shortest exit path first, then two hops of slack, then the whole castle
        seen = this.W.reach([n], ab, this.banned, goal, slack < 0 ? null : this.W.corridor(n.room, goal, slack));
        if ([...seen.values()].some((v) => goal(v.node))) break;
      }
      let target = null;
      for (const [k, v] of seen) if (goal(v.node) && (!target || false)) { target = k; break; }
      if (!target) {
        if (this.banned.size) { this.banned.clear(); this.idle(2); continue; }   // every way is banned: forgive and try again
        return false;
      }
      const path = this.W.pathTo(seen, target);
      const e = path[0];
      this.legs++;
      const okEdge = this.runEdge(n, e, ab);
      if (this.log) this.log(`leg ${this.legs} t=${this.masks.length} ${ALL_ROOMS[n.room]}#${n.id}@${Math.floor(this.px())} -> ${ALL_ROOMS[e.to.room]}#${e.to.id} ${okEdge ? 'ran' : 'FAILED'} now ${ALL_ROOMS[this.s.room]} ${this.px().toFixed(1)},${this.feet()} hp ${this.s.hp}${this.usedLegs && this.usedLegs.length && okEdge ? ' ' + JSON.stringify(this.usedLegs[this.usedLegs.length - 1].cand) : ''}`);
      if (!okEdge) {
        this.fails++; this.idle(3);
        const bk = n.room + ':' + n.id + '>' + e.to.room + ':' + e.to.id;
        this.banned.set(bk, (this.banned.get(bk) || 0) + 1);
      }
    }
    return false;
  }
}

module.exports = { World, ROOM_NAMES, ALL_ROOMS, HOLDS, Runner };
