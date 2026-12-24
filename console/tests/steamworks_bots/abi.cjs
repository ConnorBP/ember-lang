'use strict';
// abi.cjs: drives the real bundled STEAMWORKS cart through the console ABI with real button masks and real save slots.
// The instrumented copy renames '@on_tick fn tick()' and traces a small state dump after every tick (tracen).
const fs = require('fs');
const path = require('path');
const enc = new TextEncoder();
const BTN = { L: 1, R: 2, U: 4, D: 8, A: 16, B: 32, START: 64, SELECT: 128 };
const MODE = { title: 0, select: 1, play: 2, win: 3, sandbox: 4, done: 5, how: 6 };
const FIELDS = ['mode', 'lv', 'lvT', 'winDelay', 'cx', 'cy', 'hover', 'goalN', 'unlocked', 'paused', 'sel', 'moves', 'tookBack', 'won', 'clay', 'hintN', 'note', 'oldStars', 'lbOpen', 'tick', 'stars', 'mark', 'lostW', 'step', 'pct0', 'hold', 'pz', 'pzSeen', 'digs', 'digs0', 'toast', 'pzEnd', 'labK', 'labT'];
const DUMP = `
fn sw_dump() {
    tracen(g_mode); tracen(g_lv); tracen(g_lv_t); tracen(g_win_delay); tracen(g_cx); tracen(g_cy); tracen(g_hover_gate); tracen(g_goal_n);
    tracen(g_unlocked); tracen(g_paused ? 1 : 0); tracen(g_sel_lv); tracen(g_moves); tracen(g_took_back ? 1 : 0); tracen(g_won ? 1 : 0); tracen(g_clay);
    tracen(g_hint_n); tracen(g_note_t); tracen(g_old_stars); tracen(g_lb_open ? 1 : 0); tracen(g_tick); tracen(total_stars()); tracen(g_last_mark); tracen(g_lost_w); tracen(g_step); tracen(gl_pct[0]); tracen(g_win); tracen(g_pz); tracen(g_pz_seen); tracen(g_digs); tracen(g_digs0); tracen(g_toast_kind); tracen(g_pz_end); tracen(g_lab_k); tracen(g_lab_t);
}
@on_tick
fn tick() { sw_inner(); sw_dump(); }
`;
function instrument(src) {
  const head = '@on_tick\nfn tick() {';
  if (src.indexOf(head) < 0 || src.indexOf(head) !== src.lastIndexOf(head)) throw new Error('cannot find @on_tick fn tick()');
  return src.replace(head, 'fn sw_inner() {') + DUMP;
}
class Sess {
  constructor(M) { this.M = M; this.maxUnits = 0; this.units = []; }
  slot(i) { return this.M.HEAP32[(this.M._ec_saves() >> 2) + i]; }
  setSlot(i, v) { this.M.HEAP32[(this.M._ec_saves() >> 2) + i] = v; this.M._ec_saves_dirty(); }
  clearSaves() { const p = this.M._ec_saves() >> 2; for (let i = 0; i < this.M._ec_save_count(); i++) this.M.HEAP32[p + i] = 0; this.M._ec_saves_dirty(); }
  boot(src, keepSaves) {
    if (!keepSaves) this.clearSaves();
    this.M._ec_set_limits(2000000, 50000000, 256);
    this.M._ec_set_seed(1);
    this.M._ec_log_clear();
    const b = enc.encode(src), p = this.M._ec_src_buffer(b.length);
    this.M.HEAPU8.set(b, p);
    const rc = this.M._ec_load(b.length, 1);
    const diag = this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len());
    if (rc !== 0) throw new Error('load rc ' + rc + ' ' + diag);
    this.M._ec_log_clear();
    this.maxUnits = 0;
  }
  tick(mask) {
    const rc = this.M._ec_tick(mask || 0);
    if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len()));
    const u = this.M._ec_stat(1); this.units.push(u); if (u > this.maxUnits) this.maxUnits = u;
    const text = this.M.UTF8ToString(this.M._ec_log_ptr(), this.M._ec_log_len());
    this.M._ec_log_clear();
    const nums = text.split('\n').filter((l) => /^-?\d+$/.test(l)).map(Number);
    if (nums.length !== FIELDS.length) throw new Error('bad dump length ' + nums.length);
    const s = {}; FIELDS.forEach((f, i) => { s[f] = nums[i]; });
    this.s = s;
    return s;
  }
  ticks(n, mask) { let s; for (let i = 0; i < n; i++) s = this.tick(mask); return s; }
  press(mask, hold) { this.ticks(hold || 1, mask); return this.tick(0); }
  // move the cursor to (x, y): one press per cell, a release tick in between
  goto(x, y) {
    let guard = 0;
    while ((this.s.cx !== x || this.s.cy !== y) && guard++ < 200) {
      const m = this.s.cx < x ? BTN.R : this.s.cx > x ? BTN.L : this.s.cy < y ? BTN.D : BTN.U;
      this.tick(m); this.tick(0);
    }
    return this.s;
  }
}
async function open(modulePath) { return new Sess(await require(modulePath)()); }
module.exports = { open, instrument, BTN, MODE, Sess };
