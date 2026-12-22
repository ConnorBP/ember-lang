'use strict';
// checks.cjs - physical checks of the pinball table, on the translated cart (ember_js.cjs). Each returns plain numbers; the
// caller holds the limits. ASCII only.
const L = require('./lib.cjs');
const FP = 256;
const NORENDER = [['fn render_table_world(frozen: bool) {', 'fn render_table_world(frozen: bool) { if (g_t >= 0) { return; }']];

const NODRAIN = [['balls[b].in_shooter == 0 && balls[b].y > 266 * FP', 'balls[b].y > 99999 * FP']];   // the checks end a ball themselves

// a cart in play with ball 0 free on the table; dead = a tilted table: nothing kicks, no flipper moves, no ball search
function table(src, seed, dead) {
  const c = L.jsCart(src, seed, { patches: NORENDER.concat(NODRAIN) });
  for (let i = 0; i < 10; i++) c.tick(i === 5 ? L.BTN.START : 0);
  if (c.get('g_mode') !== L.M.PLAY) throw new Error('no game started');
  if (dead) { c.set('g_tilted', true); c.set('g_save_t', 0); }
  return c;
}
function put(c, x, y, vx, vy) {
  const b = c.get('balls')[0];
  b.active = 1; b.in_shooter = 0; b.locked_t = 0; b.x = Math.round(x * FP); b.y = Math.round(y * FP); b.vx = Math.round(vx); b.vy = Math.round(vy);
  if ('spin' in b) { b.spin = 0; b.fx = 0; b.fy = 0; }
  if (c.has('g_search_t')) c.set('g_search_t', -1e9);
  return b;
}
const clearance = (c, x, y) => {   // distance from the ball's edge to the nearest wall line, in pixels
  const n = c.get('g_wall_n'), x1 = c.get('w_x1'), y1 = c.get('w_y1'), x2 = c.get('w_x2'), y2 = c.get('w_y2'); let best = 1e9;
  for (let i = 0; i < n; i++) {
    const ax = x1[i], ay = y1[i], bx = x2[i] - ax, by = y2[i] - ay, t = Math.max(0, Math.min(1, ((x - ax) * bx + (y - ay) * by) / (bx * bx + by * by)));
    best = Math.min(best, Math.hypot(x - ax - bx * t, y - ay - by * t));
  }
  return best / FP - 4;
};

// true where a ball centre can be: under the arch, clear of the bumpers, blades and slingshots, in front of both target banks (they stand on a dead table)
function onTable(x, y) {
  if (y < 56 && ((x - 79.5) / 69) ** 2 + ((y - 56) / 45.5) ** 2 > 1) return false;
  if (y >= 113 && y <= 170 && (x < 15 + Math.max(0, y - 124) * 6 / 33 || x > 129 - Math.max(0, y - 120) * 8 / 45)) return false;
  for (const [bx, by] of [[50, 86], [94, 86], [72, 114]]) if (Math.hypot(x - bx, y - by) < 14.3) return false;
  for (const [px, d] of [[46, 1], [99, -1]]) {   // the blades at rest: 22 px at 28 degrees down, 3 px of rubber
    const t = Math.max(0, Math.min(22, (x - px) * d * 0.882 + (y - 234) * 0.471));
    if (Math.hypot(x - px - d * 0.882 * t, y - 234 - 0.471 * t) < 7.3) return false;
  }
  for (const [a, b] of [[32, 48], [113, 97]]) {   // inside a slingshot triangle, behind its rubber
    const d = Math.sign(b - a), u = (x - a) * d;
    if (y > 178 && y < 218 && u > -1 && u < (y - 182) * 16 / 34 + 1 && u > (y - 208) * 2) return false;
  }
  return x > 10.2 && x < 134.8;
}

// From a grid of resting starts on a dead table: the longest time to the drain, and where it came from.
function drainTimes(src, step, seeds, cap) {
  let worst = { ticks: 0 }; let n = 0; const slow = [];
  for (const seed of seeds) {
    const c = table(src, seed, true);
    for (let y = 12; y < 262; y += step) for (let x = 11; x < 135; x += step) {
      if (!onTable(x, y) || clearance(c, x * FP, y * FP) < 0.2) continue;
      const b = put(c, x, y, 0, 0); n++; let t = 0;
      while (t < cap && b.active === 1 && b.y < 262 * FP) { c.tick(0); t++; if (c.get('g_mode') !== L.M.PLAY) break; }
      if (t > worst.ticks) worst = { ticks: t, x, y, atX: b.x / FP, atY: b.y / FP };
      if (t >= cap) slow.push([x, y, +(b.x / FP).toFixed(1), +(b.y / FP).toFixed(1)]);
      if (c.get('g_mode') !== L.M.PLAY || !c.get('g_tilted')) return Object.assign(worst, { error: 'left play', x, y });
    }
  }
  return { n, worst, stuck: slow };
}

// Free balls on a dead table: the largest rise of total energy (motion, spin, height, lean) over its lowest value so far,
// in pixels of height; and the smallest clearance to any wall seen at the end of a tick.
function energyAndWalls(src, balls, seed0) {
  const r = L.mulberry(seed0 || 5); let rise = 0, clear = 1e9, escaped = 0, at = null;
  const c = table(src, 3, true), g = c.get('GRAV_SUB');
  for (let k = 0; k < balls; k++) {
    let x, y; do { x = 11 + r() * 123; y = 12 + r() * 230; } while (!onTable(x, y) || clearance(c, x * FP, y * FP) < 0.5);
    const a = r() * 2 * Math.PI, v = r() * 540, b = put(c, x, y, Math.cos(a) * v, Math.sin(a) * v);
    const lean = c.has('g_lean') ? c.get('g_lean') : 0;
    const E = () => (b.vx * b.vx + b.vy * b.vy) / 2 + (b.spin || 0) ** 2 / 5 - g * b.y - lean / 1024 * b.x;
    let low = E();
    for (let t = 0; t < 1800 && b.active === 1 && b.y < 262 * FP; t++) {
      c.tick(0); const e = E(); if ((e - low) / (g * FP) > rise) { rise = (e - low) / (g * FP); at = [+(b.x / FP).toFixed(1), +(b.y / FP).toFixed(1), Math.round(Math.hypot(b.vx, b.vy))]; } low = Math.min(low, e);
      clear = Math.min(clear, clearance(c, b.x, b.y));
      if (b.x > 141 * FP && b.y > 70 * FP) escaped++;
    }
  }
  return { rise: +rise.toFixed(2), riseAt: at, clear: +clear.toFixed(2), escaped };
}

// Flipper shots: a ball rolls down a feed rail (from rest, or carrying some speed) and the flipper fires d ticks later.
// Returns, for each side, how many shots climbed above the slingshots and which elements they met before coming back:
// `first` = the first thing hit, `any` = hit at all on that trip. Keys: lane0-2 bump0-2 rune0-2 drop0-3 spin cruc sling.
function shotMap(src, seeds, opts) {
  const o = Object.assign({ delays: 70, speeds: [0, 50, 110] }, opts), out = [];
  for (const side of [0, 1]) {
    const first = {}, any = {}, speed = []; let shots = 0, tops = 0;
    for (let sd = 1; sd <= seeds; sd++) for (const v0 of o.speeds) for (let d = 4; d < o.delays; d++) {
      const c = L.jsCart(src, sd * 1000 + d, { patches: NORENDER.concat(NODRAIN) });
      for (let i = 0; i < 10; i++) c.tick(i === 5 ? L.BTN.START : 0);
      const b = put(c, side ? 116 : 29, 212, side ? -v0 : v0, v0 * 0.6);
      const look = () => { const z = {}; for (let i = 0; i < 3; i++) { z['lane' + i] = c.get('g_lane_cd')[i]; z['bump' + i] = c.get('bumpers')[i].hits; z['rune' + i] = c.get('ltgts')[i].flash; } for (let i = 0; i < 4; i++) z['drop' + i] = c.get('drops')[i].flash; z.spin = c.get('g_spinner_cd'); z.cruc = c.get('g_crucible_flash'); z.sling = Math.max(c.get('g_sling_l_flash'), c.get('g_sling_r_flash')); return z; };
      let p = look(), top = b.y, v = 0, one = null; const seen = new Set();
      for (let t = 0; t < d + 240; t++) {
        c.tick(t >= d && t < d + 12 ? (side ? L.BTN.R : L.BTN.L) : 0);
        const q = look();
        if (t >= d) { top = Math.min(top, b.y); v = Math.max(v, Math.hypot(b.vx, b.vy)); for (const k of Object.keys(q)) if (q[k] > p[k]) { seen.add(k); if (!one) one = k; } }
        p = q;
        if (b.y > 262 * FP || (t > d + 10 && b.y > 214 * FP)) break;
      }
      if (top > 170 * FP) continue;
      shots++; tops += top / FP; speed.push(v); if (one) first[one] = (first[one] || 0) + 1; for (const k of seen) any[k] = (any[k] || 0) + 1;
    }
    speed.sort((a, b2) => a - b2);
    out.push({ side: side ? 'R' : 'L', shots, meanTop: Math.round(tops / shots), speed50: Math.round(speed[speed.length >> 1]), first, any });
  }
  return out;
}

// The translated cart against the web module: the same seed and button masks, every dumped field of every tick.
// The statistics run with NORENDER (drawing a shaking screen draws random numbers, so it is another game): pass it here too
// to check exactly the games that were counted. Returns { ticks, mean, max } (units of the module's ticks) or throws at the first difference.
function parity(Mod, src, player, seed, ticks, patches) {
  const o = { patches: patches || [] }, a = L.webCart(Mod, src, seed, o), b = L.jsCart(src, seed, o), bot = new L.Player(player, seed);
  let s = a.tick(0), q = b.tick(0), n = 1;
  for (; n < ticks; n++) {
    const m = bot.mask(s); s = a.tick(m); q = b.tick(m);
    for (const k of L.NAMES) if (s[k] !== q[k]) throw new Error('parity: ' + player + ' seed ' + seed + ' tick ' + n + ' ' + k + ': module ' + s[k] + ', translated ' + q[k]);
    if (s.mode === L.M.OVER) break;
  }
  return { ticks: n, mean: Math.round(a.units / a.ticks), max: a.maxUnits, score: s.score };
}

// The same launch (a full pull) in many games: how many different places the ball is in after 0.5, 1, 2 and 3 s, and the
// median distance from the middle of them in pixels. A hair at 1 s, another game by 3 s.
function launchSpread(src, games) {
  const at = [30, 60, 120, 180], pts = at.map(() => []);
  for (let k = 1; k <= games; k++) {
    const c = L.jsCart(src, k * 77, { patches: NORENDER }); let s;
    for (let i = 0; i < 30; i++) s = c.tick(i === 5 ? L.BTN.START : 0);
    for (let i = 0; i < 34; i++) s = c.tick(L.BTN.D);
    for (let i = 1; i <= 180; i++) { s = c.tick(0); const j = at.indexOf(i); if (j >= 0 && s.on0) pts[j].push([s.x0 / FP, s.y0 / FP]); }
  }
  const mid = (v) => v.slice().sort((a, b) => a - b)[v.length >> 1];
  return {
    distinct: pts.map((a) => new Set(a.map(String)).size),
    median: pts.map((a) => { const mx = mid(a.map((p) => p[0])), my = mid(a.map((p) => p[1])); return +mid(a.map((p) => Math.hypot(p[0] - mx, p[1] - my))).toFixed(1); }),
  };
}

// A ball is among the fallen drop targets, as far in as the table lets it, when the bank comes back up: ticks until it drains
// (cap = it is wedged).
function bankReset(src, cap) {
  let worst = 0;
  for (let y = 122; y < 164; y += 3) {
    const c = table(src, 1, true), D = c.get('drops'), line = 134 - (y - 120) * 8 / 45;
    let x = line + 3;
    for (let i = 0; i < c.get('g_wall_n'); i++) {   // a wall behind the bank keeps the ball in front of it
      const [ax, ay, bx, by] = ['w_x1', 'w_y1', 'w_x2', 'w_y2'].map((n) => c.get(n)[i] / FP);
      if (ay === by || y < Math.min(ay, by) || y > Math.max(ay, by)) continue;
      const wx = ax + (bx - ax) * (y - ay) / (by - ay); if (wx > line + 0.5 && wx < 140) x = Math.min(x, wx - 4.15);
    }
    for (const d of D) d.state = 0;
    const b = put(c, x, y, 0, 0); for (const d of D) d.state = 1;
    let t = 0; while (t < cap && b.y < 262 * FP) { c.tick(0); t++; }
    worst = Math.max(worst, t);
  }
  return worst;
}

// Balls laid at rest on the top of every wall end (within 1.4 px either side of the tip, the ball touching it): ticks until the
// ball has moved 3 px, the worst of them, and how many starts held 2 s or more. A ball may balance a moment, never rest.
function tipStarts(src, seeds, cap) {
  let n = 0, held = 0, worst = 0, at = null;
  for (const seed of seeds) {
    const c = table(src, seed, true), cnt = c.get('g_wall_n'), x1 = c.get('w_x1'), y1 = c.get('w_y1'), x2 = c.get('w_x2'), y2 = c.get('w_y2');
    const pts = new Map(); for (let i = 0; i < cnt; i++) { pts.set(x1[i] + ',' + y1[i], [x1[i] / FP, y1[i] / FP]); pts.set(x2[i] + ',' + y2[i], [x2[i] / FP, y2[i] / FP]); }
    for (const [px, py] of pts.values()) for (let k = -7; k <= 7; k++) {
      const x = px + k * 0.2, y = py - Math.sqrt(16 - (k * 0.2) ** 2) - 0.02;
      if (x < 8 || x > 134 || y < 12 || y > 250 || clearance(c, x * FP, y * FP) < -0.05) continue;
      const b = put(c, x, y, 0, 0); let t = 0; n++;
      while (t < cap && b.active === 1 && Math.hypot(b.x / FP - x, b.y / FP - y) <= 3) { c.tick(0); t++; }
      if (t >= 120) held++;
      if (t > worst) { worst = t; at = [seed, px, py, +(k * 0.2).toFixed(1)]; }
    }
  }
  return { n, held, worst, at };
}

// A flipper is held up, the ball comes to rest against it, the flipper is let go: ticks until the ball is gone.
function cradle(src, cap) {
  let worst = 0, held = 0;
  for (const side of [0, 1]) for (let sd = 1; sd <= 6; sd++) {
    const c = table(src, sd, false), k = side ? L.BTN.R : L.BTN.L, b = c.get('balls')[0];
    for (let i = 0; i < 8; i++) c.tick(k);
    put(c, side ? 116 : 29, 208, 0, 0);
    for (let i = 0; i < 600; i++) c.tick(k);
    if (b.active === 1 && b.y > 215 * FP && b.y < 240 * FP) held++;
    let t = 0; while (t < cap && b.active === 1 && b.y < 262 * FP) { c.tick(0); t++; }
    worst = Math.max(worst, t);
  }
  return { held, of: 12, worst };
}

// ---- controls: each puts one old fault back into the new cart, and the check it belongs to must then fail ----
const swap = (s, pairs) => { for (const [a, b] of pairs) { if (s.split(a).length !== 2) throw new Error('control anchor not unique: ' + a.slice(0, 80)); s = s.replace(a, () => b); } return s; };
const konst = (s, set) => { for (const [k, v] of Object.entries(set)) { const re = new RegExp('^const ' + k + ': i64 = -?\\d+;', 'm'); if (!re.test(s)) throw new Error('control: no constant ' + k); s = s.replace(re, 'const ' + k + ': i64 = ' + v + ';'); } return s; };
const CONTROLS = {
  // loops: kicks that always end at the same speed, rune targets that kick, and no losses in between (the law until 2026-12)
  oldLaw: (s) => konst(swap(s, [
    ['    coil_push(b, g_hit_nx, g_hit_ny, power, fan);', '    power = 285 - ((balls[b].vx * g_hit_nx + balls[b].vy * g_hit_ny) >> 8);\n    if (power > 0 && fan < 9999) { coil_push(b, g_hit_nx, g_hit_ny, power, 0); }'],
    ['if (hit == 1 && g_hit_vn >= TARGET_MIN && ltgts[j].flash <= 10 && !g_tilted) {', 'if (hit == 1 && !g_tilted) {\n                let back: i64 = 140 - ((balls[b].vx * g_hit_nx + balls[b].vy * g_hit_ny) >> 8);\n                if (back > 0) { coil_push(b, g_hit_nx, g_hit_ny, back, 0); }'],
  ]), { SLING_MIN: -1, SLING_POST: 128, MU_STEEL: 0, MU_RUBBER: 0, DRAG_LIN: 0, DRAG_ROLL: 0 }),
  tooLively: (s) => konst(s, { REST_FADE: -90 }),                                                        // energy
  frictionReversed: (s) => swap(s, [['clamp_i64(-(slip * 2) / 7, -cap, cap)', 'clamp_i64((slip * 2) / 7, -cap, cap)']]),   // energy
  oldRails: (s) => swap(s, [['add_wall(20, 214, 46, 230,', 'add_wall(20, 218, 46, 234,'], ['add_wall(125, 214, 99, 230,', 'add_wall(125, 218, 99, 234,']]),   // drain
  noPosts: (s) => swap(s, [['    add_wall(6, 117, 10, 124, 150, W_SOLID);', ''], ['    add_wall(139, 113, 137, 120, 150, W_SOLID);', '']]),   // drain
  noBackWall: (s) => swap(s, [['    add_wall(137, 120, 129, 165, 150, W_SOLID);', '']]),                 // bankReset
  noCarry: (s) => swap(s, [['    balls[b].fx += (ix - dvx * 256) * 256;\n    balls[b].fy += (iy - dvy * 256) * 256;\n', '']]),   // tipStarts: the dropped rounding
  sameTable: (s) => swap(s, [['    g_lean = 4 + rnd(LEAN_MAX - 3);', '    g_lean = 6;'], ['    if (rnd(2) == 0) { g_lean = -g_lean; }', ''], ['    g_rub = rnd(5) - 2;', '    g_rub = 0;'], ['g_trim[i] = rnd(7) - 3;', 'g_trim[i] = 0;']]),   // launch spread
};

module.exports = { launchSpread, bankReset, cradle, CONTROLS, parity, shotMap,  onTable, table, put, clearance, drainTimes, tipStarts, energyAndWalls, NORENDER };
