'use strict';
// lib.cjs - drives EMBER PINBALL (console/carts/ember_pinball.ember) with simulated players and measures ball paths.
//
// Two back ends with one interface { tick(mask) -> state }: the committed web module (openWeb/webCart, the truth) and the
// translated cart (jsCart, see ember_js.cjs), bit-exact with it and fast enough for thousands of balls.
// ASCII only; writes no files.
const fs = require('fs');
const path = require('path');
const E = require('./ember_js.cjs');

const BTN = { L: 1, R: 2, U: 4, D: 8, A: 16, B: 32, START: 64, SELECT: 128 };
const FP = 256;
const M = { TITLE: 0, PLAY: 1, BONUS: 2, OVER: 3 };

// field name -> Ember expression (an i64 or a bool)
const FIELDS = {
  mode: 'g_mode', on0: 'balls[0].active', x0: 'balls[0].x', y0: 'balls[0].y', vx0: 'balls[0].vx', vy0: 'balls[0].vy',
  shoot0: 'balls[0].in_shooter', lock0: 'balls[0].locked_t', on1: 'balls[1].active', x1: 'balls[1].x', y1: 'balls[1].y',
  vx1: 'balls[1].vx', vy1: 'balls[1].vy', shoot1: 'balls[1].in_shooter', lock1: 'balls[1].locked_t',
  score: 'g_score', ballNum: 'g_ball_num', ballsLeft: 'g_balls_left', bonus: 'g_bonus', mult: 'g_mult', mbs: 'g_mb_count',
  lang: 'g_lflip_ang', rang: 'g_rflip_ang', slingL: 'g_sling_l_flash', slingR: 'g_sling_r_flash',
  bump: 'bumpers[0].hits + bumpers[1].hits + bumpers[2].hits', save: 'g_save_t',
  drops: 'drops[0].flash + drops[1].flash * 100 + drops[2].flash * 10000 + drops[3].flash * 1000000',
  runes: 'ltgts[0].flash + ltgts[1].flash * 100 + ltgts[2].flash * 10000',
  cruc: 'g_crucible_flash', kickb: 'g_kickback_flash', lanes: 'g_lane_cd[0] + g_lane_cd[1] * 100 + g_lane_cd[2] * 10000',
  spin: 'g_spinner_cd', tilted: 'g_tilted ? 1 : 0', paused: 'g_paused ? 1 : 0',
};
const NAMES = Object.keys(FIELDS);
const toState = (v) => { const s = {}; for (let i = 0; i < NAMES.length; i++) s[NAMES[i]] = v[i]; return s; };

const readCart = (root) => fs.readFileSync(path.join(root, 'console', 'carts', 'ember_pinball.ember'), 'utf8');

function jsCart(src, seed, opts) {
  const o = opts || {};
  const c = E.makeCart(src, { seed, reads: NAMES.map((n) => FIELDS[n]), patches: o.patches || [] });
  return { c, tick(mask) { c.tick(mask); return toState(c.read()); }, get: c.get, set: c.set, call: c.call, has: c.has };
}

// the web module: same fields through tracen, wrapped as the other console tests do
const HEAD = '@on_tick\nfn tick() {';
async function openWeb(modulePath) { return require(path.resolve(modulePath))(); }
function webCart(Mod, src, seed, opts) {
  const o = opts || {};
  for (const [a, b] of o.patches || []) { if (!src.includes(a)) throw new Error('patch anchor missing: ' + a.slice(0, 80)); src = src.replace(a, () => b); }
  if (src.indexOf(HEAD) < 0 || src.indexOf(HEAD) !== src.lastIndexOf(HEAD)) throw new Error('cannot find a single tick head');
  const text = src.replace(HEAD, 'fn pbx_inner() {') + '\n@on_tick\nfn tick() {\n    pbx_inner();\n'
    + NAMES.map((n) => '    tracen(' + FIELDS[n] + ');').join('\n') + '\n}\n';
  const enc = new TextEncoder().encode(text);
  const sp = Mod._ec_saves() >> 2;
  for (let i = 0; i < Mod._ec_save_count(); i++) Mod.HEAP32[sp + i] = 0;
  Mod._ec_saves_dirty();
  Mod._ec_lb_reset(); Mod._ec_lb_set_enabled(0);
  Mod._ec_set_limits(o.tickLimit || 50000000, 50000000, 256);
  Mod._ec_set_seed(seed); Mod._ec_log_clear();
  const p = Mod._ec_src_buffer(enc.length); Mod.HEAPU8.set(enc, p);
  const rc = Mod._ec_load(enc.length, 1);
  if (rc !== 0) throw new Error('load rc ' + rc + ' ' + Mod.UTF8ToString(Mod._ec_diag_ptr(), Mod._ec_diag_len()));
  Mod._ec_log_clear();
  const cart = {
    units: 0, maxUnits: 0, ticks: 0,
    tick(mask) {
      const r = Mod._ec_tick(mask);
      if (r !== 0) throw new Error('tick rc ' + r + ' ' + Mod.UTF8ToString(Mod._ec_diag_ptr(), Mod._ec_diag_len()));
      const u = Mod._ec_stat(1); cart.units += u; cart.ticks++; if (u > cart.maxUnits) cart.maxUnits = u;
      const text2 = Mod.UTF8ToString(Mod._ec_log_ptr(), Mod._ec_log_len()); Mod._ec_log_clear();
      const v = text2.split('\n').filter((x) => x.length).map(Number);
      if (v.length !== NAMES.length) throw new Error('bad dump length ' + v.length);
      return toState(v);
    },
  };
  return cart;
}

// ---- simulated players: button masks only ----
function mulberry(a) { a >>>= 0; return () => { a = (a + 0x6D2B79F5) >>> 0; let t = a; t = Math.imul(t ^ (t >>> 15), t | 1); t ^= t + Math.imul(t ^ (t >>> 7), t | 61); return ((t ^ (t >>> 14)) >>> 0) / 4294967296; }; }

// idle: launches and never touches a flipper.
// casual: sees the ball 11 ticks late (180 ms), projects it forward in free flight, flips when it expects the ball over a
//         blade, with a timing error of up to 4 ticks and a missed flip now and then; never holds a ball.
// practiced: 7 ticks late, up to 2 ticks of error, rarely misses.
// mash: presses both flippers on a fixed beat (the crudest player).
const PLAYERS = {
  idle: { flip: false },
  casual: { flip: true, lat: 11, err: 4, miss: 0.12 },
  practiced: { flip: true, lat: 7, err: 2, miss: 0.03 },
  mash: { flip: true, mash: 24 },
};

class Player {
  constructor(name, seed) {
    this.p = PLAYERS[name]; if (!this.p) throw new Error('no player ' + name);
    this.r = mulberry(seed * 7919 + 17); this.hist = []; this.pull = 0; this.target = 0; this.wait = 0;
    this.side = [{ until: 0, at: -1, seen: false }, { until: 0, at: -1, seen: false }]; this.t = 0;
  }
  // free-flight projection of a ball n ticks ahead (gravity 2 a substep, 4 substeps)
  static ahead(x, y, vx, vy, n) { const k = n * 4; return [x + vx * k, y + vy * k + k * (k + 1)]; }
  mask(s) {
    this.t++;
    const P = this.p, t = this.t; let m = 0;
    this.hist.push(s); if (this.hist.length > 40) this.hist.shift();
    if (s.mode === M.TITLE || s.mode === M.OVER) return this.t % 30 === 5 ? BTN.START : 0;
    if (s.mode !== M.PLAY) return 0;
    if ((s.on0 && s.shoot0) || (s.on1 && s.shoot1)) {
      const y = s.on0 && s.shoot0 ? s.y0 : s.y1, vy = s.on0 && s.shoot0 ? s.vy0 : s.vy1;
      if (this.pull === 0) {
        if (y > 238 * FP && Math.abs(vy) < 40) { if (++this.wait > 20) { this.target = 6 + Math.floor(this.r() * 30); this.pull = 1; this.wait = 0; } }
      }
      if (this.pull > 0) { if (this.pull <= this.target) { m |= BTN.D; this.pull++; } else this.pull = 0; }
    } else this.pull = 0;
    if (!P.flip) return m;
    if (P.mash) { const k = t % (P.mash * 2); if (k < 7) m |= BTN.L; if (k >= P.mash && k < P.mash + 7) m |= BTN.R; return m; }
    const o = this.hist[Math.max(0, this.hist.length - 1 - P.lat)];
    for (let side = 0; side < 2; side++) {
      const S = this.side[side]; let hot = false;
      if (o.mode === M.PLAY) {
        for (const b of ['0', '1']) {
          if (!o['on' + b] || o['shoot' + b] || o['lock' + b]) continue;
          const q = Player.ahead(o['x' + b], o['y' + b], o['vx' + b], o['vy' + b], P.lat + 2);
          const x = q[0] / FP, y = q[1] / FP;
          const inX = side === 0 ? x > 47 && x < 74 : x > 71 && x < 98;
          if (inX && y > 221 && y < 250 && o['y' + b] < 246 * FP && o['y' + b] > 150 * FP) hot = true;
        }
      }
      if (hot && !S.seen) { S.seen = true; if (this.r() >= P.miss) S.at = t + Math.floor(this.r() * (P.err + 1)); }
      if (!hot && t > S.until) S.seen = false;
      if (S.at >= 0 && t >= S.at) { S.at = -1; S.until = t + 8 + Math.floor(this.r() * 7); }
      if (t < S.until) m |= side === 0 ? BTN.L : BTN.R;
    }
    return m;
  }
}

// ---- playing: returns { score, ticks, balls: [{ path: Int32Array-like [x, y, ...] per tick, events: [...] }] } ----
// A "ball" is one slot-0 ball from the launch to the drain. Events: { t, k } with k in slingL slingR bump rune drop flip cruc kick lane.
function playGame(cart, player, seed, opts) {
  const o = Object.assign({ maxTicks: 60000, balls: 99, keepState: false }, opts);
  const bot = new Player(player, seed);
  let s = cart.tick(0), prev = s, started = false, over = null;
  const balls = []; let cur = null, t = 1;
  for (; t < o.maxTicks; t++) {
    prev = s; s = cart.tick(bot.mask(s));
    if (!started) { if (s.mode === M.PLAY) started = true; else continue; }
    const live = s.mode === M.PLAY && s.on0 && !s.shoot0;
    if (live && !cur) { cur = { path: [], vel: [], lock: [], events: [], t0: t, num: s.ballNum }; balls.push(cur); }
    if (!live) cur = null;
    if (cur) {
      const k = cur.path.length / 2;
      cur.path.push(s.x0, s.y0); cur.vel.push(s.vx0, s.vy0); cur.lock.push(s.lock0);
      if (s.slingL === 12) cur.events.push({ t: k, k: 'slingL' });
      if (s.slingR === 12) cur.events.push({ t: k, k: 'slingR' });
      if (s.bump > prev.bump) cur.events.push({ t: k, k: 'bump' });
      if (s.runes > prev.runes) cur.events.push({ t: k, k: 'rune' });
      if (s.drops > prev.drops) cur.events.push({ t: k, k: 'drop' });
      if (s.cruc > prev.cruc) cur.events.push({ t: k, k: 'cruc' });
      if (s.kickb > prev.kickb) cur.events.push({ t: k, k: 'kick' });
      if (s.y0 > 210 * FP && ((s.lang < prev.lang && s.x0 < 74 * FP) || (s.rang < prev.rang && s.x0 > 71 * FP))) cur.events.push({ t: k, k: 'flip' });
    }
    if (s.mode === M.OVER) { over = s.score; break; }
    if (balls.length >= o.balls && !live && cur === null && balls[balls.length - 1].path.length) { if (balls.length >= o.balls) break; }
  }
  return { score: over, last: s.score, ticks: t, balls, mbs: s.mbs };
}

// ---- repeated paths ----
// The path has repeated itself when P(t) follows P(t - L) within TOL pixels, where the lag L may slip by one tick per tick
// (the second lap may be a little slower). For every end point the longest such run is found; a run is worth
// (arc travelled in it) / (arc of one lap) laps on top of the first one. A lap shorter than MINARC pixels is no loop
// (a ball that settles on a flipper). Returns the loops found, best first per stretch, non overlapping.
const LOOP = { TOL: 6, MINLAG: 20, MAXLAG: 420, MINARC: 70, SLIP: 0.12 };
function findLoops(pathXY, opts) {
  const C = Object.assign({}, LOOP, opts);
  const n = pathXY.length / 2, X = new Float64Array(n), Y = new Float64Array(n), S = new Float64Array(n);
  for (let i = 0; i < n; i++) { X[i] = pathXY[i * 2] / FP; Y[i] = pathXY[i * 2 + 1] / FP; if (i) S[i] = S[i - 1] + Math.hypot(X[i] - X[i - 1], Y[i] - Y[i - 1]); }
  const W = C.MAXLAG + 2, tol2 = C.TOL * C.TOL;
  let sp = new Int32Array(W).fill(-1), l0 = new Int32Array(W), sp2 = new Int32Array(W), l02 = new Int32Array(W);  // run start and the lag it started with
  const byRun = new Map();   // one entry a run (start point, starting lag): its latest and so longest state
  for (let t = C.MINLAG; t < n; t++) {
    sp2.fill(-1);
    const hi = Math.min(C.MAXLAG, t);
    for (let L = C.MINLAG; L <= hi; L++) {
      const dx = X[t] - X[t - L], dy = Y[t] - Y[t - L];
      if (dx * dx + dy * dy > tol2) continue;
      let b = sp[L], bl = l0[L];
      if (sp[L - 1] >= 0 && (b < 0 || sp[L - 1] < b)) { b = sp[L - 1]; bl = l0[L - 1]; }
      if (sp[L + 1] >= 0 && (b < 0 || sp[L + 1] < b)) { b = sp[L + 1]; bl = l0[L + 1]; }
      if (b >= 0 && Math.abs(L - bl) > Math.max(3, bl * C.SLIP * Math.max(1, (t - b) / bl))) { b = -1; }
      if (b < 0) { b = t; bl = L; }
      sp2[L] = b; l02[L] = bl;
      const arc = S[t] - S[b], lap = S[b] - S[Math.max(0, b - bl)];
      if (lap >= C.MINARC && arc >= lap) byRun.set(b * 1024 + bl, { from: b - bl, start: b, end: t, lag: bl, laps: arc / lap, lap });
    }
    [sp, sp2] = [sp2, sp]; [l0, l02] = [l02, l0];
  }
  // keep the longest stretch, then what does not overlap it
  const cands = [...byRun.values()];
  cands.sort((a, b) => (b.end - b.from) - (a.end - a.from) || a.lag - b.lag);
  const out = [];
  for (const c of cands) { if (!out.some((o) => c.from < o.end && c.end > o.from)) out.push(c); if (out.length >= 8) break; }
  // of the same stretch prefer the shortest lap (a two-lap period is also a period)
  return out.map((o) => { const same = cands.filter((c) => c.end >= o.end - 5 && c.from <= o.from + o.lag * 0.35 && c.lag < o.lag * 0.7); same.sort((a, b) => a.lag - b.lag); return same[0] || o; });
}

// Consecutive hits of one slingshot (or bouncing between the two) with no flipper, bumper or target in between.
function slingChains(events) {
  const out = []; let n = 0, k = null;
  for (const e of events) {
    if (e.k === 'slingL' || e.k === 'slingR') { n++; continue; }
    if (n) out.push(n); n = 0;
  }
  if (n) out.push(n);
  return out;
}

// The same visible routine again and again, whatever the exact path: the longest stretch in which the sequence of scoring hits
// (flips left out) repeats with a period of 2 to 6 hits. Returned as { reps, period, sig, from, end }: reps 1 = seen once.
function hitRoutine(events) {
  const ev = events.filter((e) => e.k !== 'flip' && e.k !== 'lane');
  let best = { reps: 0, period: 0, sig: '', from: 0, end: 0 };
  for (let p = 2; p <= 6; p++) {
    let run = 0;
    for (let i = p; i <= ev.length; i++) {
      if (i < ev.length && ev[i].k === ev[i - p].k) { run++; continue; }
      if (run >= p) {
        const from = i - run - p, sig = ev.slice(from, from + p).map((e) => e.k), reps = 1 + run / p;
        const kinds = new Set(sig);
        if (reps > best.reps && kinds.size > 1) best = { reps, period: p, sig: sig.join('>'), from: ev[from].t, end: ev[i - 1].t };
      }
      run = 0;
    }
  }
  return best;
}

// A ball that lies still: the longest stretch (ticks) in which it stays within 1.5 pixels, outside the saucer.
function longestStill(pathXY, lock) {
  let a = 0, best = 0, at = 0;
  for (let i = 1; i < pathXY.length / 2; i++) {
    if (lock[i] || Math.hypot(pathXY[i * 2] - pathXY[a * 2], pathXY[i * 2 + 1] - pathXY[a * 2 + 1]) > 1.5 * FP) { a = i; continue; }
    if (i - a > best) { best = i - a; at = a; }
  }
  return { ticks: best, x: pathXY[at * 2] / FP, y: pathXY[at * 2 + 1] / FP };
}

module.exports = { hitRoutine, longestStill, BTN, FP, M, FIELDS, NAMES, readCart, jsCart, openWeb, webCart, Player, PLAYERS, playGame, findLoops, slingChains, mulberry, LOOP };
