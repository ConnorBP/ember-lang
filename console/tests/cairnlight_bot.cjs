// cairnlight_bot.cjs - shared by the tests of THE LONG LAND that play the whole way: a run of CAIRNLIGHT in world 3 on a host with a region store, and a bot that plays it with the console's
// buttons and sticks only (the STICKS layout of the handheld: left stick walks, right stick looks, R2 digs, L2 places and uses, X uses, L1 and R1 choose). The bot sees the land through a
// driver op that paints a tile of 16 x 16 columns into the picture of one tick (a wall, a water, a leaf, free); it plans over those tiles and steers. ASCII only.
'use strict';
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const RS = require(path.join(__dirname, '..', '..', 'web', 'console', 'region_store.js'));
const BTN = { A: 4, B: 5, START: 6, SELECT: 7, X: 8, Y: 9, L1: 10, R1: 11, L2: 12, R2: 13, LEFT: 0, RIGHT: 1, UP: 2, DOWN: 3 };
const bit = (b) => 1 << b;
const nextTurn = () => new Promise((r) => setImmediate(r));
const MIN_Y = 6, SPAN = 52;               // the heights a tile holds: y 6 to 57
// more ops of the driver: 140 paints a tile, 141 the fires' state, 142 a fire's bowl, 143 the huts, 144 what stands at a place, 145 the widths of the goal's lines, 146 a fire: burning, its crate, 147 lights one, 148 the road, 149 the bar
const EXTRA = `
fn cb_tile(x0: i64, z0: i64) {
    for (let mut i: i64 = 0; i < 16; i += 1) { for (let mut k: i64 = 0; k < 16; k += 1) { for (let mut y: i64 = 0; y < ${SPAN}; y += 1) {
        let v: i64 = vox_get(x0 + i, y + ${MIN_Y}, z0 + k); let n: i64 = (i * 16 + k) * ${SPAN} + y;
        pset(n % 160, n / 160, v < 0 ? 7 : (v == 0 ? 0 : (v == B_WATER ? 2 : (v == B_RLEAF || v == B_LEAF ? 3 : (v == B_POT ? 4 : (v == B_CRATE ? 5 : (v == B_SLAG ? 6 : 1)))))));
    } } }
}
fn cb_state() {
    tracen(fi_n); tracen(fi_ps); tracen(g_pot); tracen(fi_outf); tracen(fi_g); tracen(fi_cs); tracen(fi_m); tracen(fi_m_t); tracen(fi_ban_t); tracen(fi_pt_n); tracen(g_ground); tracen(g_px >> 8); tracen(g_px & 255); tracen(g_pz >> 8); tracen(g_pz & 255);
    tracen(is_none(g_hit) ? 0 : 1); tracen(is_none(g_hit) ? 0 : px_of(g_hit)); tracen(is_none(g_hit) ? 0 : py_of(g_hit)); tracen(is_none(g_hit) ? 0 : pz_of(g_hit)); tracen(night_level()); tracen(fi_gap); tracen(fi_gl); tracen(ll_blocks());
    let t: i64 = place_target(); tracen(is_none(t) ? 0 : 1); tracen(is_none(t) ? 0 : px_of(t)); tracen(is_none(t) ? 0 : py_of(t)); tracen(is_none(t) ? 0 : pz_of(t));
    tracen(g_stk); tracen(fi_hw); tracen(vox_ready()); tracen(g_ll_wk); tracen(g_world); tracen(fi_rv_n); tracen(fi_pt_x[0]); tracen(fi_pt_y[0]); tracen(fi_pt_z[0]);
}
`;
const OPS = `    if (op == 141) { cb_state(); }
    if (op == 142) { fire_bowl(load(51), load(52)); tracen(g_fb_x); tracen(g_fb_y); tracen(g_fb_z); tracen(march_kind(load(51), load(52))); tracen(is_great(load(51), load(52)) ? 1 : 0); }
    if (op == 143) { home_hut(load(51)); tracen(g_hh_x); tracen(g_hh_y); tracen(g_hh_z); }
    if (op == 145) { tracen(fires_line1(0 - 30)); tracen(fires_line2(0 - 30)); tracen(fires_goal()); }
    if (op == 146) { fi_sync(); let ti: i64 = fi_ti(load(51), load(52)); tracen(fi_burns(load(51), load(52)) ? 1 : 0); if (ti >= 0) { tracen(fi_crate_x(ti)); tracen(fi_crate_y(ti)); tracen(fi_crate_z(ti)); tracen(fi_code(ti)); } }
    if (op == 149) { tracen(g_sel); for (let mut i149: i64 = 0; i149 < 8; i149 += 1) { tracen(g_inv_id[i149]); tracen(g_inv_n[i149]); } }
    if (op == 150) { write_header(g_sv[..]); snapshot_run(); let l150: i64[] = g_ld[..]; l150[load(51)] = load(52); if (load(53) > 0) { l150[load(53)] = load(54); } apply_save(); }
    if (op == 151) { for (let mut i151: i64 = 0; i151 < load(53); i151 += 1) { fi_add(load(51) + i151, load(52)); } tracen(fi_n); }
    if (op == 152) { fi_sync(); let t152: i64 = fi_ti(load(51), load(52)); tracen(t152); if (t152 >= 0) { tracen(fi_catch(t152, false) ? 1 : 0); } }
    if (op == 153) { tracen(lt_drop(load(51))); tracen(drop_of(load(51))); }
    if (op == 154) { let mut h154: i64 = 7; for (let mut x: i64 = load(51); x < load(51) + 16; x += 1) { for (let mut z: i64 = load(52); z < load(52) + 16; z += 1) { for (let mut y: i64 = 0; y < 64; y += 1) { h154 = (h154 * 31 + vox_get(x, y, z) + 1) & 0xFFFFFFF; } } } tracen(h154); }
    if (op == 155) { let x155: i64 = g_px >> 8; let y155: i64 = g_py >> 8; let z155: i64 = g_pz >> 8; fire_bowl(load(51), load(52)); tracen(ll_seen(x155, y155, z155, g_fb_x, g_fb_y - LL_BOWL, g_fb_z)); tracen(vox_get(x155, y155 - 1, z155)); tracen(vox_get(x155, y155, z155)); tracen(vox_get(x155, y155 + 1, z155)); }
    if (op == 156) { tracen(g_home); tracen(g_home_x); tracen(g_home_y); tracen(g_home_z); tracen(ll_by_hearth() ? 1 : 0); }
    if (op == 157) { tracen(view_blocks(set_view())); tracen(g_set_view); tracen(g_set_far); tracen(load(13)); tracen(gl_reach_now() as i64); }
    if (op == 147) { fi_sync(); fi_add(load(51), load(52)); fi_flags(); fi_gdirty = 1; }
    if (op == 148) { let l148: i64 = road_at(load(51), load(52), load(53), 0); for (let mut t148: i64 = load(54); t148 < load(54) + 60; t148 += 1) { if (t148 <= l148) { road_at(load(51), load(52), load(53), t148); tracen(g_rd_x); tracen(g_rd_z); } } }
`;
const TILE_OP = '    if (op == 140) { cl_inner(); cl_check(); cls(0); cb_tile(load(51), load(52)); cl_dump(); return; }\n';
const HEADX = '@on_tick\nfn tick() {\n    let op: i64 = load(50);\n    if (op != 0) { save(50, 0); }\n';
function instrument(src, world, ops) {          // ops: more ops of a test of its own (numbers from 500 on)
  let out = L.instrument(src, world === undefined ? 3 : world);
  if (!out.includes(HEADX)) throw new Error('the driver of cairnlight_lib.cjs has changed');
  out = out.replace(HEADX, EXTRA + HEADX + OPS + (ops || '') + TILE_OP);
  if (!out.includes('global gl_force: i64 = 0;') && !out.includes('global gl_force: i64 = 1;')) throw new Error('cannot find gl_force');
  return out.replace('global gl_force: i64 = 0;', 'global gl_force: i64 = 1;');      // the shaders' path: no pixel of the land is worked out unless a picture is asked for (many times faster)
}

// ---- the host: the game's block and the console's regions ----
class Mem {
  constructor() { this.m = new Map(); }
  async get(k) { await nextTurn(); return { ok: true, v: this.m.has(k) ? this.m.get(k) : undefined }; }
  async put(k, v) { await nextTurn(); this.m.set(k, v); return 0; }
  async keys(p) { await nextTurn(); return [...this.m.keys()].filter((k) => k.startsWith(p)); }
  async del(k) { await nextTurn(); this.m.delete(k); return true; }
}
class Host { constructor() { this.be = new Mem(); this.bs = new L.BlobStore(); this.drv = null; this.saves = new Map(); } }

const STATE = ['n', 'ps', 'pot', 'outf', 'g', 'cs', 'm', 'mt', 'ban', 'ptn', 'ground', 'bx', 'fx', 'bz', 'fz', 'hit', 'hx', 'hy', 'hz', 'night', 'gap', 'gl', 'blocks', 'tgt', 'tx', 'ty', 'tz', 'stk', 'hw', 'ready', 'wk', 'world', 'rv', 'potx', 'poty', 'potz'];

class Bot {
  constructor(M, host, K) { this.M = M; this.host = host; this.K = K; this.tiles = new Map(); this.ticks = 0; this.log = []; this.want = new Map(); }
  async boot(src, o) {
    o = o || {};
    if (this.host.drv) this.host.drv.unbind();
    const s = new L.Sess(this.M); this.s = s;
    s.start(instrument(src, o.world, o.ops) + (o.more || ''), o.seed === undefined ? 42 : o.seed, this.host.bs);
    this.M._ec_set_limits(5000000, 10000000, 256);       // (painting a tile costs more than a tick of the game may; the game's own ticks are held against the console's 2,000,000 by maxUnits)
    // the ordinary save slots of the last run (a new load of the cart in the module empties them, as another machine would; the host puts them back)
    for (const [i, v] of this.host.saves) s.setSlot(i, v);
    this.host.drv = new RS.RegionDriver(this.M, new RS.RegionStore(this.host.be, 'h:')); this.host.drv.bind();
    this.tiles.clear(); this.ticks = 0;
    return this.idle(1);
  }
  // The D-pad layout (a pad without sticks, the touch screen): this.dpad makes every step of the bot one of UP DOWN LEFT RIGHT, A, B, SELECT and START. L2 (use, place) is B, R2 (mine) is A,
  // a jump is SELECT+A (in water A alone), the next block SELECT+LEFT or RIGHT, the look up and down SELECT+UP or DOWN; walking is a turn toward the way and UP. No stick is ever moved
  padInput(mask, lx, ly) {
    const s = this.st || {}; let m = mask & (bit(BTN.START) | bit(BTN.B) | bit(BTN.SELECT) | 15);
    if (mask & bit(BTN.L2)) m |= bit(BTN.B);
    if (mask & bit(BTN.R2)) m |= bit(BTN.A);
    if (mask & bit(BTN.R1)) m |= bit(BTN.SELECT) | bit(BTN.RIGHT);
    else if (mask & bit(BTN.L1)) m |= bit(BTN.SELECT) | bit(BTN.LEFT);
    else if (mask & bit(BTN.A)) { m |= bit(BTN.A); if (s.mode === 2 && !(s.wet > 0)) m |= bit(BTN.SELECT); }
    else if (lx || ly) {
      const yaw = (s.yaw16 / 65536) * 2 * Math.PI, fwd = -ly, side = lx;
      let e = (this.yawTo(fwd * Math.sin(yaw) + side * Math.cos(yaw), fwd * Math.cos(yaw) - side * Math.sin(yaw)) - s.yaw16) & 65535; if (e > 32768) e -= 65536;
      if (Math.abs(e) > 330) m |= bit(e > 0 ? BTN.RIGHT : BTN.LEFT);
      if (Math.abs(e) < 1000) m |= bit(BTN.UP);
      // the sprint: UP tapped twice (the stick layout's click of the left stick)
      if ((mask & (1 << 18)) && !this.padTap && (m & bit(BTN.UP))) this.padTap = 4;
      if (this.padTap) { if (this.padTap === 4 || this.padTap === 2) m &= ~bit(BTN.UP); this.padTap--; }
    }
    // SELECT counts as used only when its partner is pressed while it is down: a partner that is held already is let go for one tick
    if ((m & bit(BTN.SELECT)) && !((this.padLast || 0) & bit(BTN.SELECT))) m &= ~((this.padLast || 0) & (15 | bit(BTN.A) | bit(BTN.B)));
    this.padLast = m; return m;
  }
  async raw(mask, lx, ly, rx, ry) {
    if (this.dpad) { mask = this.padInput(mask | 0, lx | 0, ly | 0); lx = 0; ly = 0; rx = 0; ry = 0; }
    if (this.record) this.record.push([this.ticks, mask | 0, lx | 0, ly | 0, rx | 0, ry | 0]);          // (what was pressed, tick by tick: the same way can be played again in the console's own program, for pictures)
    const st = this.s.tick(mask | 0, lx | 0, ly | 0, rx | 0, ry | 0);
    if (this.host.drv) this.host.drv.poll();
    if (this.M._ec_reg_busy && this.M._ec_reg_busy()) await nextTurn(); else if ((this.ticks & 15) === 0) await nextTurn();
    this.ticks++; if (st.mode !== undefined) this.st = st;
    if (!this.painting && this.s.units > (this.maxUnits || 0)) this.maxUnits = this.s.units;
    return st;
  }
  async idle(n) { let st; for (let i = 0; i < n; i++) st = await this.raw(0); return st; }
  async cmd(op, a, b, c, d, e) { this.s.cmd(op, a, b, c, d, e); return (await this.raw(0)).extra || []; }
  async state(mask, lx, ly, rx, ry) {         // one tick with this input, and what the driver says after ... the tick before it (the op runs first)
    this.s.cmd(141); const st = await this.raw(mask, lx, ly, rx, ry); const o = {}; STATE.forEach((k, i) => { o[k] = st.extra[i]; });
    return Object.assign({}, st, o);
  }
  async bowl(mx, mz) { const e = await this.cmd(142, mx, mz); return { x: e[0], y: e[1], z: e[2], kind: e[3], great: e[4] === 1, foot: e[1] - this.K.LL_BOWL, mx, mz }; }
  async hut(i) { const e = await this.cmd(143, i); return { x: e[0], y: e[1], z: e[2] }; }
  async press(b, n) { await this.raw(bit(b)); return this.idle(n === undefined ? 2 : n); }
  async toTitle() { let n = 0; while ((!this.st || this.st.mode !== 1) && n < 6000) { await this.idle(1); n++; } return n; }
  async flush() {
    const d = this.host.drv; d.flush(); await nextTurn();
    for (let i = 0; i < 900; i++) { if (d.idle() && !this.M._ec_reg_busy()) return true; await this.idle(1); }
    return false;
  }

  // ---- the land as the bot knows it ----
  key(x, z) { return (x >> 4) + ',' + (z >> 4); }
  async fetchTile(tx, tz, mask, lx, ly, rx, ry) {
    this.s.cmd(140, tx * 16, tz * 16); this.painting = true; await this.raw(mask, lx, ly, rx, ry); this.painting = false;
    const fb = this.s.fb(), t = new Uint8Array(16 * 16 * SPAN); let bad = 0;
    for (let i = 0; i < t.length; i++) { t[i] = fb[i] & 15; if (t[i] === 7) bad++; }
    if (bad) return false;
    this.tiles.set(tx + ',' + tz, t); return true;
  }
  at(x, y, z) {               // -1 unknown, 0 free, 1 solid, 2 water, 3 leaf, 4 pot, 5 crate, 6 slag
    if (y < MIN_Y) return 1; if (y >= MIN_Y + SPAN) return 0;
    const t = this.tiles.get((x >> 4) + ',' + (z >> 4)); if (!t) return -1;
    return t[((x & 15) * 16 + (z & 15)) * SPAN + y - MIN_Y];
  }
  put(x, y, z, v) { const t = this.tiles.get((x >> 4) + ',' + (z >> 4)); if (t && y >= MIN_Y && y < MIN_Y + SPAN) t[((x & 15) * 16 + (z & 15)) * SPAN + y - MIN_Y] = v; }
  forget(x, z) { this.tiles.delete((x >> 4) + ',' + (z >> 4)); }
  async know(x, z, r) {      // the tiles round a place
    for (let a = (x - r) >> 4; a <= (x + r) >> 4; a++) for (let b = (z - r) >> 4; b <= (z + r) >> 4; b++) if (!this.tiles.has(a + ',' + b)) await this.fetchTile(a, b);
  }
  free(x, y, z) { const v = this.at(x, y, z); return v === 0; }
  stands(x, y, z) { const u = this.at(x, y - 1, z); return u > 0 && u !== 2 && u !== 6 && this.free(x, y, z) && this.free(x, y + 1, z); }
  swims(x, y, z) { return this.at(x, y, z) === 2 && this.at(x, y + 1, z) === 0; }          // the top water cell of a column
  // A* over cells one can stand in: up one, down three; build: over water or a hole at a price (a block before the feet, level with them); swim: through the top water cells at a price
  plan(from, goalFn, hFn, o) {
    o = o || {}; const limit = o.limit || 60000, build = o.build || 0, swim = !!o.swim;
    const K = (x, y, z) => x + ',' + y + ',' + z;
    const open = [], came = new Map(), g = new Map();
    const push = (n) => { let i = open.length; open.push(n); while (i > 0) { const p = (i - 1) >> 1; if (open[p].f <= open[i].f) break; [open[p], open[i]] = [open[i], open[p]]; i = p; } };
    const pop = () => { const r = open[0], l = open.pop(); if (open.length) { open[0] = l; let i = 0; for (;;) { let c = 2 * i + 1; if (c >= open.length) break; if (c + 1 < open.length && open[c + 1].f < open[c].f) c++; if (open[i].f <= open[c].f) break; [open[i], open[c]] = [open[c], open[i]]; i = c; } } return r; };
    const start = { x: from.x, y: from.y, z: from.z, g: 0, f: hFn(from.x, from.y, from.z), b: 0, sw: false };
    push(start); g.set(K(start.x, start.y, start.z), 0); let best = start, bestH = start.f, steps = 0;
    const D = [[1, 0], [-1, 0], [0, 1], [0, -1]];
    while (open.length && steps++ < limit) {
      const c = pop(), ck = K(c.x, c.y, c.z);
      if (c.g > g.get(ck)) continue;
      if (goalFn(c.x, c.y, c.z)) { best = c; bestH = -1; break; }
      const h = c.f - c.g; if (h < bestH && !c.sw) { bestH = h; best = c; }
      const add = (x, y, z, cost, kind, b) => { const k = K(x, y, z), ng = c.g + cost; if (g.has(k) && g.get(k) <= ng) return; g.set(k, ng); came.set(k, { p: ck, c: c, kind }); push({ x, y, z, g: ng, f: ng + hFn(x, y, z), b: b === undefined ? c.b : b, sw: kind === 'swim' }); };
      for (const [dx, dz] of D) {
        const x = c.x + dx, z = c.z + dz;
        if (this.at(x, c.y, z) < 0) continue;
        if (this.free(c.x, c.y + 2, c.z) && this.stands(x, c.y + 1, z)) { add(x, c.y + 1, z, 1.3, 'walk'); continue; }
        if (this.stands(x, c.y, z)) { add(x, c.y, z, 1, 'walk'); continue; }
        if (this.free(x, c.y, z) && this.free(x, c.y + 1, z)) {
          let done = false;
          for (let d = 1; d <= 3; d++) { if (this.stands(x, c.y - d, z)) { add(x, c.y - d, z, 1 + d * 0.4, 'walk'); done = true; break; } if (!this.free(x, c.y - d, z)) break; }
          if (!done && c.b < build && !c.sw) add(x, c.y, z, 5, 'build', c.b + 1);
          if (swim) for (let d = 1; d <= 3; d++) { if (this.swims(x, c.y - d, z)) { add(x, c.y - d, z, 8, 'swim'); break; } if (!this.free(x, c.y - d, z)) break; }
        }
        if (swim && this.swims(x, c.y, z)) add(x, c.y, z, 3, 'swim');
      }
    }
    const pathOut = []; let k = K(best.x, best.y, best.z), n = best;
    while (n) { const e = came.get(k); pathOut.push({ x: n.x, y: n.y, z: n.z, kind: e ? e.kind : 'start' }); if (!e) break; k = e.p; n = e.c; }
    pathOut.reverse(); pathOut.found = bestH === -1; pathOut.steps = steps;
    return pathOut;
  }

  // ---- the hands ----
  yawTo(dx, dz) { return Math.round((Math.atan2(dx, dz) / (2 * Math.PI)) * 65536) & 65535; }
  stickFor(e, per) {          // the stick value whose step comes nearest to e (the shaping of player.ember at look speed 3: shape(v) x per a tick)
    const shape = (v) => Math.trunc((v + Math.trunc((v * Math.abs(v)) / 127)) / 2);
    const want = Math.max(-127, Math.min(127, e / per)); let lo = 0, hi = 127; const a = Math.abs(want);
    while (lo < hi) { const m = (lo + hi + 1) >> 1; if (shape(m) <= a) lo = m; else hi = m - 1; }
    return e < 0 ? -lo : lo;
  }
  lookSticks(yaw, pitch) {
    let e = (yaw - this.st.yaw16) & 65535; if (e > 32768) e -= 65536;
    return [this.stickFor(e, 5), pitch === undefined ? 0 : -this.stickFor(pitch - this.st.pitch16, 3), Math.abs(e), pitch === undefined ? 0 : Math.abs(pitch - this.st.pitch16)];
  }
  async look(yaw, pitch, mask, max) {        // turns until the look is there
    if (this.dpad) {
      for (let i = 0; i < (max || 400); i++) {
        let e = (yaw - this.st.yaw16) & 65535; if (e > 32768) e -= 65536; const ep = pitch === undefined ? 0 : pitch - this.st.pitch16;
        if (Math.abs(e) <= 300 && Math.abs(ep) <= 200) return true;
        if (Math.abs(e) > 300) await this.raw(bit(e > 0 ? BTN.RIGHT : BTN.LEFT)); else await this.raw(bit(BTN.SELECT) | bit(ep > 0 ? BTN.UP : BTN.DOWN));
      }
      return false;
    }
    for (let i = 0; i < (max || 220); i++) { const [rx, ry, ey, ep] = this.lookSticks(yaw, pitch); if (ey < 60 && ep < 60) return true; await this.raw(mask || 0, 0, 0, rx, ry); }
    return false;
  }
  async lookAt(x, y, z, mask) {              // at a point of the world, in blocks
    for (let k = 0; k < 3; k++) {
      const s = await this.state(mask || 0); const ex = s.bx + s.fx / 256, ez = s.bz + s.fz / 256, ey = (s.py + 384) / 256;
      const dx = x - ex, dz = z - ez, dy = y - ey, d = Math.hypot(dx, dz);
      if (!(await this.look(this.yawTo(dx, dz), Math.max(-15800, Math.min(15800, Math.round((Math.atan2(dy, d) / (2 * Math.PI)) * 65536))), mask))) return false;
    }
    return true;
  }
  walkSticks(tx, tz, sp) {                   // the left stick that walks toward a point, whatever one looks at
    const s = this.st; const px = s.px / 256, pz = s.pz / 256; const dx = tx - px, dz = tz - pz, d = Math.hypot(dx, dz) || 1;
    const yaw = (s.yaw16 / 65536) * 2 * Math.PI; const fwd = (dx * Math.sin(yaw) + dz * Math.cos(yaw)) / d, side = (dx * Math.cos(yaw) - dz * Math.sin(yaw)) / d;
    const v = Math.min(127, sp || 127) * Math.min(1, d < 0.3 ? d / 0.3 + 0.15 : 1);
    return [Math.round(side * v), Math.round(-fwd * v), d];
  }
  async cell() { const s = await this.state(); return { x: s.bx, y: (s.py + 40) >> 8, z: s.bz, s }; }
  async hold(btnNo) { this.holdMask = btnNo === undefined ? 0 : bit(btnNo); }

  // walks a planned path. Returns 'ok', 'stuck', 'dead', 'land' (the way leads to land it does not know yet)
  async follow(p, o) {
    o = o || {}; let i = 1, still = 0, last = null, t = 0, bestD = 1e9, bestT = 0;
    while (i < p.length) {
      const n = p[i], s = this.st;
      if (s.mode === 7) return 'dead';
      if (s.mode !== 2) return 'mode' + s.mode;
      if (n.kind === 'build') {
        const r = await this.build(p[i - 1], n, o); if (r !== 'ok') return r; n.kind = 'walk'; still = 0; bestD = 1e9; bestT = t; continue;
      }
      // the next cells in one line of the same height: aim at the farthest of them that is one straight run (smoother), at most three ahead
      const [lx, ly, d] = this.walkSticks(n.x + 0.5, n.z + 0.5, 127);
      const inCell = Math.abs(s.px / 256 - n.x - 0.5) < 0.42 && Math.abs(s.pz / 256 - n.z - 0.5) < 0.42 && Math.abs(((s.py + 40) >> 8) - n.y) <= (n.kind === 'swim' ? 1 : 0);
      if (inCell) { i++; still = 0; bestD = 1e9; bestT = t; continue; }
      if (d < bestD - 0.05) { bestD = d; bestT = t; } else if (t - bestT > 100) { this.why = 'no nearer to ' + JSON.stringify(n) + ' at ' + (s.px / 256).toFixed(2) + ',' + (s.py / 256).toFixed(2) + ',' + (s.pz / 256).toFixed(2); return 'stuck'; }
      // the look follows the way slowly, so the pictures and the "looking at" are a player's
      let ahead = p[Math.min(p.length - 1, i + 6)]; const [rx, , ey] = this.lookSticks(this.yawTo(ahead.x + 0.5 - s.px / 256, ahead.z + 0.5 - s.pz / 256));
      let mask = this.holdMask || 0;
      if (o.run !== false && !s.sprint && n.kind === 'walk' && p.length - i > 5 && t % 20 === 0) mask |= bit(18);        // a click of the left stick: he runs
      if (n.kind === 'swim' || s.wet > 0) mask |= bit(BTN.A);
      const nextTiles = o.fetch !== false ? this.nextUnknown(s.px >> 8, s.pz >> 8) : null;
      if (o.watch) { const w = await o.watch(this); if (w) return w; }
      if (nextTiles) await this.fetchTile(nextTiles[0], nextTiles[1], mask, lx, ly, Math.max(-60, Math.min(60, rx)), 0);
      else await this.raw(mask, lx, ly, Math.max(-60, Math.min(60, rx)), 0);
      const q = this.st; const here = q.px + ',' + q.pz + ',' + q.py;
      if (last && Math.hypot(q.px - last.px, q.pz - last.pz) < 3) still++; else still = Math.max(0, still - 1);
      last = { px: q.px, pz: q.pz };
      if (still === 25) { await this.raw(mask | bit(BTN.A), lx, ly, 0, 0); }         // a jump helps over an edge
      if (still > 60) { this.why = 'stuck at ' + (q.px >> 8) + ',' + (q.py >> 8) + ',' + (q.pz >> 8) + ' before ' + JSON.stringify(n); return 'stuck'; }
      if (++t > (o.max || 20000)) return 'slow';
      if (Math.abs(((q.py + 40) >> 8) - n.y) > 4) return 'fell';
    }
    return 'ok';
  }
  nextUnknown(x, z) {        // one tile near the bot it does not know yet and that is ready
    const r = Math.min(56, (this.M._ec_vox_info(9) | 0) - 16); let best = null, bd = 1e9;
    for (let a = (x - r) >> 4; a <= (x + r) >> 4; a++) for (let b = (z - r) >> 4; b <= (z + r) >> 4; b++) {
      if (this.tiles.has(a + ',' + b)) continue; const d = Math.max(Math.abs(a * 16 + 8 - x), Math.abs(b * 16 + 8 - z)); if (d < r && d < bd) { bd = d; best = [a, b]; }
    }
    return best;
  }
  // the middle of a road, from the fire of march (ax, az) to the next one east (k 0) or south (k 1): [{x, z}] by distance along it
  async road(ax, az, k) {
    const out = [];
    for (let t = 0; ; t += 60) { const e = await this.cmd(148, ax, az, k, t); for (let i = 0; i + 1 < e.length; i += 2) out.push({ x: e[i], z: e[i + 1] }); if (e.length < 120) return out; }
  }
  // walks a road as a player would: from point to point, 14 blocks apart; the bridge's gap is mended on the way
  async alongRoad(pts, o) {
    for (let i = 10; i < pts.length - 8; i += 14) {
      const q = pts[i], c = await this.cell(); if (Math.hypot(q.x - c.x, q.z - c.z) < 6) continue;
      const r = await this.go((x, y, z) => Math.abs(x - q.x) + Math.abs(z - q.z) <= 2, q.x, q.z, o);
      if (r !== 'ok') { this.why = 'on the road at ' + i + ' of ' + pts.length + ' (' + q.x + ',' + q.z + '): ' + r + ' ' + (this.why || ''); return r; }
    }
    return 'ok';
  }
  async select(id) {          // L1 and R1 until the block is in the hand (it lies in the bar)
    for (let i = 0; i < 9; i++) { const inv = await this.bar(); if (inv.ids[inv.sel] === id && inv.n[inv.sel] > 0) return true; if (!inv.ids.some((v, k) => v === id && inv.n[k] > 0)) return false; await this.press(BTN.R1, 3); }
    return false;
  }
  async bar() { const e = await this.cmd(149); return { sel: e[0], ids: [1, 3, 5, 7, 9, 11, 13, 15].map((i) => e[i]), n: [2, 4, 6, 8, 10, 12, 14, 16].map((i) => e[i]) }; }
  async selectAny(ids) { for (const id of ids) if (await this.select(id)) return id; return 0; }
  async build(from, to, o) {   // a block before the feet, level with them, and one step onto it
    const K = this.K; const s0 = await this.state(); if (s0.ps === 1) return 'pot';          // both hands are full
    for (let k = 0; k < 60; k++) { const [lx, ly, d] = this.walkSticks(from.x + 0.5, from.z + 0.5, 127); if (d < 0.12) break; await this.raw(this.holdMask || 0, lx, ly, 0, 0); }
    if (!(await this.selectAny(o.blocks || [K.B_BOARDS, K.B_LOAM, K.B_SLATE, K.B_MUD, K.B_SNOW, K.B_WOOD]))) { this.why = 'no block in the bar'; return 'noblock'; }
    await this.look(this.yawTo(to.x - from.x, to.z - from.z), -9000);
    for (let k = 0; k < 40; k++) {
      const s = await this.state(k % 8 === 4 ? bit(BTN.L2) : 0);
      if (this.at(to.x, to.y - 1, to.z) !== 1) { const e = await this.cmd(14, to.x, to.y - 1, to.z, 0); if (e[0] > 0 && e[0] !== K.B_WATER) { this.put(to.x, to.y - 1, to.z, 1); this.built = (this.built || 0) + 1; return 'ok'; } }
      void s;
    }
    const s = await this.state(); this.why = 'no block set at ' + JSON.stringify(to) + ' from ' + JSON.stringify(from) + ' target ' + [s.tgt, s.tx, s.ty, s.tz].join(',') + ' ground ' + s.ground + ' at ' + [s.px / 256, s.py / 256, s.pz / 256, s.yaw16, s.pitch16, s.hit, s.hx, s.hy, s.hz, s.blocks, s.ps].join(' '); return 'nobuild';
  }
  // goes to a place: plans over what it knows, walks, plans again, until goalFn holds where it stands
  async go(goalFn, tx, tz, o) {
    o = o || {}; const t0 = this.ticks; let build = o.build || 0, tries = 0;
    const h = (x, y, z) => Math.abs(x - tx) + Math.abs(z - tz) + (o.ty !== undefined ? Math.abs(y - o.ty) * 0.5 : 0);
    for (let leg = 0; leg < 400; leg++) {
      const c = await this.cell();
      if (c.s.mode === 7) return 'dead';
      if (goalFn(c.x, c.y, c.z)) return 'ok';
      if (this.ticks - t0 > (o.max || 40000)) return 'slow';
      const wait = await this.idle(0); void wait;
      for (let k = 0; k < 40 && !this.tiles.has(this.key(c.x, c.z)); k++) await this.know(c.x, c.z, 8);
      if (leg % 3 === 0 || tries) { const n = Math.min(24, 3 + tries * 8); for (let k = 0; k < n; k++) { const u = this.nextUnknown(c.x, c.z); if (!u) break; await this.fetchTile(u[0], u[1]); } }
      const p = this.plan({ x: c.x, y: c.y, z: c.z }, goalFn, h, { build, swim: o.swim, limit: o.limit });
      if (process.env.BOT_DEBUG) console.log('  leg ' + leg + ' at ' + [c.x, c.y, c.z] + ' path ' + p.length + (p.found ? ' found' : ' part') + ' to ' + JSON.stringify(p[p.length - 1]) + ' steps ' + p.steps + ' tick ' + this.ticks);
      if (p.length < 2) { tries++; if (tries > 6) { this.why = 'no way on from ' + [c.x, c.y, c.z]; return 'noway'; } await this.idle(30); continue; }
      const cut = p.found ? p : p.slice(0, Math.max(2, Math.min(p.length, 40)));
      const r = await this.follow(cut, o);
      if (r === 'ok') { tries = 0; continue; }
      if (r === 'pot') {           // the bridge is broken and the pot is in both hands: it is set down, the gap is mended to the other side, the pot is fetched
        const i0 = cut.findIndex((n) => n.kind === 'build'); let i1 = i0; for (let i = i0; i < cut.length && i < i0 + 24; i++) if (cut[i].kind === 'build') i1 = i;
        const far = cut[Math.min(cut.length - 1, i1 + 1)];
        if (!(await this.setPot())) return 'nopotdown';
        const r2 = await this.go((x, y, z) => x === far.x && z === far.z, far.x, far.z, Object.assign({}, o, { ty: far.y }));
        if (r2 !== 'ok') return 'mend:' + r2;
        if (!(await this.fetchPot())) return 'nopotup';
        this.mends = (this.mends || 0) + 1; tries = 0; continue;
      }
      if (r === 'dead' || r.startsWith('mode') || r.startsWith('w:')) return r;
      tries++; if (process.env.BOT_DEBUG) console.log('  ' + r + ' ' + (this.why || ''));
      const q = this.st; for (const [dx, dz] of [[0, 0], [16, 0], [-16, 0], [0, 16], [0, -16]]) this.forget((q.px >> 8) + dx, (q.pz >> 8) + dz);
      if (r === 'noblock' && !o.more) return r;
      if (r === 'noblock' && !(await o.more(this))) return r;
      if (tries > 12) return r;
    }
    return 'legs';
  }
  async setPot() {             // USE with the look at the ground beside the feet: the pot is set down
    for (let k = 0; k < 6; k++) { await this.look(this.st.yaw16, -6500); await this.press(BTN.L2, 10); const s = await this.state(); if (s.ps === 2) { for (const [a, b] of [[0, 0], [1, 0], [-1, 0], [0, 1], [0, -1]]) this.forget(s.potx + a, s.potz + b); this.pot = { x: s.potx, y: s.poty, z: s.potz }; return true; } await this.idle(20); }
    return false;
  }
  async fetchPot() {           // back to the pot, and USE on it
    const q = this.pot; this.forget(q.x, q.z);
    const r = await this.go((x, y, z) => Math.abs(x - q.x) + Math.abs(z - q.z) <= 2 && Math.abs(y - q.y) <= 2, q.x, q.z, { ty: q.y });
    if (r !== 'ok') { this.why = 'to the pot: ' + r + ' ' + (this.why || ''); return false; }
    for (let k = 0; k < 4; k++) { await this.lookAt(q.x + 0.5, q.y + 0.5, q.z + 0.5); await this.press(BTN.L2, 8); const s = await this.state(); if (s.ps === 1) { this.forget(q.x, q.z); return true; } }
    this.why = 'the pot cannot be taken up'; return false;
  }
  // digs the block at a cell with R2 (the look is on it); true when it is gone
  async dig(x, y, z, max) {
    if (!(await this.lookAt(x + 0.5, y + 0.6, z + 0.5))) return false;
    for (let k = 0; k < (max || 400); k++) { await this.raw(bit(BTN.R2)); if (k % 6 === 5) { const e = await this.cmd(14, x, y, z, 0); if (e[0] === 0 || e[0] === this.K.B_WATER) { this.put(x, y, z, e[0] === 0 ? 0 : 2); return true; } } }
    return false;
  }
}
module.exports = { Bot, Host, instrument, BTN, bit, SPAN, MIN_Y };
