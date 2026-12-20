'use strict';
// Steamworks harness library: drives the REAL cart (bundled source) through the console ABI with button masks.
// Instrumentation: '@on_tick fn tick() {' renamed to sw_inner; a driver reads save slots 60..62 (unused by the cart)
// and a small state dump is traced after every tick.
const enc = new TextEncoder();

const BTN = { L: 1, R: 2, U: 4, D: 8, A: 16, B: 32, START: 64, SELECT: 128 };
const MAT = { EMPTY: 0, STONE: 1, DIRT: 2, CLAY: 3, OBS: 4, GA: 5, GB: 6, WATER: 10, LAVA: 11, OIL: 12, STEAM: 13, FIRE: 14 };
const CH = { 0: ' ', 1: '#', 2: ':', 3: 'c', 4: 'o', 5: 'A', 6: 'B', 10: '~', 11: 'L', 12: 'O', 13: '^', 14: '*' };
const GW = 52, GH = 42;
const S_OP = 60, S_ARG = 61, S_GRID = 62;

const DRIVER = `
fn sw_drive() {
    let op: i64 = load(${S_OP});
    if (op == 1) { g_unlocked = NUM_LEVELS; start_puzzle(load(${S_ARG})); }
    if (op == 3) {
        let g: u8[] = g_grid[..];
        for (let mut i: i64 = GW; i < GN - GW; i += 1) {
            if (((g[i] as i64) & 15) == M_DIRT) { g[i] = 0; wake_nbrs(g, i); wake_rows(g_row_l[..], g_row_g[..], i / GW); }
        }
        g_terrain_dirty = 1;
        for (let mut k: i64 = 0; k < g_gate_n; k += 1) { if (gt_open[k] == 0) { toggle_gate_group(gt_mat[k]); } }
    }
    if (op == 2) { g_unlocked = NUM_LEVELS; start_puzzle(0); sw_proto(load(${S_ARG})); g_cx = iclamp(g_cx, 2, GW - 3); render_world(true, true); }
}
fn sw_dump() {
    tracen(g_mode); tracen(g_lv); tracen(g_lv_t); tracen(g_win_delay); tracen(g_clay); tracen(g_clay_used);
    tracen(g_cx); tracen(g_cy); tracen(g_hover_gate); tracen(g_goal_n); tracen(g_unlocked); tracen(g_paused ? 1 : 0); tracen(g_spout_n); tracen(g_gate_n); tracen(sr_n); tracen(g_sel_lv);
    for (let mut i: i64 = 0; i < 3; i += 1) { tracen(gl_kind[i]); tracen(gl_cur[i]); tracen(gl_pct[i]); }
    tracen(total_stars());
    for (let mut i: i64 = 0; i < 3; i += 1) { tracen(gl_tgt[i]); }
    if (load(${S_GRID}) != 0) {
        let g: u8[] = g_grid[..];
        for (let mut y: i64 = 0; y < GH; y += 1) {
            for (let mut q: i64 = 0; q < 4; q += 1) {
                let mut v: i64 = 0;
                for (let mut k: i64 = 0; k < 13; k += 1) {
                    v = v * 16 + ((g[y * GW + q * 13 + k] as i64) & 15);
                }
                tracen(v);
            }
        }
    }
}
@on_tick
fn tick() { sw_drive(); sw_inner(); sw_dump(); }
`;
const NBASE = 16 + 9 + 1 + 3;

function instrument(src, proto) {
  const head = '@on_tick\nfn tick() {';
  if (src.indexOf(head) < 0 || src.indexOf(head) !== src.lastIndexOf(head)) throw new Error('cannot find @on_tick fn tick()');
  return src.replace(head, 'fn sw_inner() {') + (proto || 'fn sw_proto(k: i64) { }\n') + DRIVER;
}

function parse(nums) {
  if (nums.length !== NBASE && nums.length !== NBASE + GH * 4) throw new Error('bad dump length ' + nums.length);
  const v = nums;
  const s = { mode: v[0], lv: v[1], t: v[2], winDelay: v[3], clay: v[4], clayUsed: v[5], cx: v[6], cy: v[7], hover: v[8], goalN: v[9], unlocked: v[10], paused: v[11], spoutN: v[12], gateN: v[13], spans: v[14], sel: v[15], stars: v[25], goals: [] };
  for (let i = 0; i < 3; i++) s.goals.push({ kind: v[16 + i * 3], cur: v[17 + i * 3], pct: v[18 + i * 3], tgt: v[26 + i] });
  s.goals = s.goals.slice(0, s.goalN);
  if (v.length > NBASE) {
    const g = new Uint8Array(GW * GH);
    for (let y = 0; y < GH; y++) for (let q = 0; q < 4; q++) {
      let x = BigInt(v[NBASE + y * 4 + q]);
      for (let k = 12; k >= 0; k--) { g[y * GW + q * 13 + k] = Number(x & 15n); x >>= 4n; }
    }
    s.grid = g;
  }
  return s;
}

class Sess {
  constructor(M) { this.M = M; this.maxUnits = 0; this.other = []; this.unitsHist = []; }
  clearSaves() { const p = this.M._ec_saves() >> 2; for (let i = 0; i < this.M._ec_save_count(); i++) this.M.HEAP32[p + i] = 0; this.M._ec_saves_dirty(); }
  slot(i) { return this.M.HEAP32[(this.M._ec_saves() >> 2) + i]; }
  setSlot(i, v) { this.M.HEAP32[(this.M._ec_saves() >> 2) + i] = v; }
  boot(src, seed, keepSaves) {
    if (!keepSaves) this.clearSaves();
    this.M._ec_set_limits(this.tickBudget || 1000000, 50000000, 256);
    this.M._ec_set_seed(seed == null ? 1 : seed);
    this.M._ec_log_clear();
    const b = enc.encode(src), p = this.M._ec_src_buffer(b.length);
    this.M.HEAPU8.set(b, p);
    const rc = this.M._ec_load(b.length, 1);
    const diag = this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len());
    if (rc !== 0) throw new Error('load rc ' + rc + ' ' + diag);
    const errs = diag.split('\n').filter((x) => x && !x.startsWith('warn'));
    if (errs.length) throw new Error('diag: ' + errs.join(' | '));
    this.M._ec_log_clear();
    this.mask = 0; this.prevMask = 0;
  }
  tick(mask, wantGrid) {
    if (wantGrid) this.setSlot(S_GRID, 1);
    const rc = this.M._ec_tick(mask);
    if (wantGrid) this.setSlot(S_GRID, 0);
    if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len()));
    const u = this.M._ec_stat(1);
    if (!wantGrid && u > this.maxUnits) this.maxUnits = u;
    const text = this.M.UTF8ToString(this.M._ec_log_ptr(), this.M._ec_log_len());
    this.M._ec_log_clear();
    const nums = [];
    for (const l of text.split('\n')) { if (!l) continue; if (/^-?\d+$/.test(l)) nums.push(+l); else this.other.push(l); }
    this.prevMask = mask;
    this.s = parse(nums);
    return this.s;
  }
  // enter level idx (0-based) directly through start_puzzle (the same function the menus call)
  enter(idx) {
    this.setSlot(S_ARG, idx); this.setSlot(S_OP, 1);
    const s = this.tick(0);
    this.setSlot(S_OP, 0);
    this.maxUnits = 0;
    return s;
  }
  stressAll() { this.setSlot(S_OP, 3); const s = this.tick(0); this.setSlot(S_OP, 0); return s; }
  enterProto(k) {
    this.setSlot(S_ARG, k); this.setSlot(S_OP, 2);
    this.M._ec_set_limits(5000000, 50000000, 256);
    const s = this.tick(0);
    this.M._ec_set_limits(this.tickBudget || 1000000, 50000000, 256);
    this.setSlot(S_OP, 0);
    this.maxUnits = 0;
    return s;
  }
  grid() { return this.tick(0, true).grid; }
}

async function open(modulePath) {
  const factory = require(modulePath);
  return new Sess(await factory());
}

function ascii(g, cx, cy) {
  const out = [];
  out.push('    ' + Array.from({ length: GW }, (_, x) => (x % 10).toString()).join(''));
  for (let y = 0; y < GH; y++) {
    let r = (y < 10 ? ' ' : '') + y + '  ';
    for (let x = 0; x < GW; x++) r += (x === cx && y === cy) ? '@' : (CH[g[y * GW + x]] || '?');
    out.push(r);
  }
  return out.join('\n');
}

function counts(g) {
  const c = {};
  for (let i = 0; i < g.length; i++) c[g[i]] = (c[g[i]] || 0) + 1;
  return c;
}

// ---- scripted player (closed loop on the dumped cursor) ----
class Player {
  constructor(S, opts) { this.S = S; this.opts = opts || {}; this.won = false; this.wonAt = -1; this.frames = 0; this.rng = (this.opts.jitterSeed || 0) >>> 0; }
  rnd() { this.rng = (Math.imul(this.rng ^ 0x9e3779b9, 1103515245) + 12345) >>> 0; return this.rng >>> 8; }
  jit(n) { if (!this.opts.jitter) return n; return Math.max(0, n + (this.rnd() % (2 * this.opts.jitter + 1)) - this.opts.jitter); }
  // human slop: opts.lag idles 0..lag frames before every action (dig / clay / valve); opts.react idles react0..react1 frames
  // after every until() that had to wait (the player sees the meter, then reacts)
  lag() { if (this.opts.lag) { const m = this.rnd() % (this.opts.lag + 1); for (let i = 0; i < m; i++) this.step(0); } }
  react() { if (this.opts.react) { const r = this.opts.react; const m = r[0] + (this.rnd() % (r[1] - r[0] + 1)); for (let i = 0; i < m; i++) this.step(0); } }
  step(mask) {
    const s = this.S.tick(mask);
    this.frames++;
    if (!this.won && s.winDelay > 0) { this.won = true; this.wonAt = s.t; }
    if (!this.won && (s.mode === 3 || s.mode === 5)) { this.won = true; this.wonAt = s.t; }
    return s;
  }
  wait(n) { const m = this.jit(n); for (let i = 0; i < m; i++) this.step(0); return this.S.s; }
  // move the cursor to (x, y) by tapping directions (one cell per 2 frames); 'hold' keeps A or B down (dig/clay paths)
  goto(x, y, hold) {
    const h = hold || 0;
    let guard = 0;
    while ((this.S.s.cx !== x || this.S.s.cy !== y) && guard++ < 400) {
      let m = h;
      if (this.S.s.cx < x) m |= BTN.R; else if (this.S.s.cx > x) m |= BTN.L;
      if (this.S.s.cy < y) m |= BTN.D; else if (this.S.s.cy > y) m |= BTN.U;
      this.step(m);
      this.step(h);
    }
    if (this.S.s.cx !== x || this.S.s.cy !== y) throw new Error('cursor stuck at ' + this.S.s.cx + ',' + this.S.s.cy + ' going to ' + x + ',' + y);
    return this.S.s;
  }
  hold(btn, n) { for (let i = 0; i < n; i++) this.step(btn); this.step(0); return this.S.s; }
  tap(btn) { this.step(btn); this.step(0); return this.S.s; }
  // dig along a polyline of points, holding A (dwell frames at each point)
  dig(points, dwell) {
    this.lag();
    this.goto(points[0][0], points[0][1]);
    if (this.S.s.hover >= 0) throw new Error('dig starts on a gate at ' + points[0]);
    for (const [x, y] of points) { this.goto(x, y, BTN.A); for (let i = 0; i < (dwell || 1); i++) this.step(BTN.A); }
    this.step(0);
    return this.S.s;
  }
  clay(points, dwell) {
    this.lag();
    this.goto(points[0][0], points[0][1]);
    if (this.S.s.hover >= 0) throw new Error('clay starts on a gate at ' + points[0]);
    for (const [x, y] of points) { this.goto(x, y, BTN.B); for (let i = 0; i < (dwell || 1); i++) this.step(BTN.B); }
    this.step(0);
    return this.S.s;
  }
  valve(x, y) { this.lag(); this.goto(x, y); if (this.S.s.hover < 0) throw new Error('valve press at ' + x + ',' + y + ' hits no gate'); return this.tap(BTN.A); }
  untilWin(max) { let i = 0; while (!this.won && i++ < max) this.step(0); return this.won; }
  until(fn, max) { let i = 0; while (!fn(this.S.s) && i++ < max) this.step(0); if (i > 1) this.react(); return fn(this.S.s); }
}

module.exports = { BTN, MAT, GW, GH, instrument, open, ascii, counts, Player, parse };
