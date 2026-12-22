// lib.cjs - the ROMI'S CASTLE test harness (plan 8.2). Written for the cart's own tests, modelled on updraft_test's instrument() and setSlot().
//
//   instrument(src)      the real bundle with its one '@on_tick\nfn tick() {' renamed to rc_inner() and a driver appended. The driver reads
//                        an op from save slots 54..57 (op, arg0, arg1, arg2; the cart never reads or writes them), runs rc_inner() and emits
//                        a compact state dump through the numeric record channel (tracen). The dump is the common block, then a block per mode.
//   Sess                 one module instance: load/start, prefilled saves through jsChecksum, tick(mask), st(mask) (the dump as an object),
//                        the dump bound asserted on every tick, units per tick, non-number log lines collected.
//   Two budgets          instrumented runs use _ec_set_limits(50M, 50M, 256) so the dump never counts against the cart; the cost replay runs
//                        the same masks on the un-instrumented bundle at the real limits (1M a tick, 10M for the entry): see Sess.start().
//   Adapters             lagMasks (inputs delayed L ticks), jitterMasks (seeded +-1 tick), idle(k) for an entry offset, seed through opts.seed.
//   Wing dumps are added by the wing steps (hub block here; keys, wall, flight, finale later) with their bounds in DUMP_BOUND.
'use strict';
const enc = new TextEncoder();
const HEAD = '@on_tick\nfn tick() {';

const stats = { ticks: 0 };
const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32, ST = 64, SE = 128;

// the common block of every dump, then the hub block when the mode is the hub (mode 1)
const COMMON_FIELDS = ['mode', 'scr', 'scene', 'fade', 'row', 'selw', 'optrow', 'erase', 'lbopen', 'svstatus', 'notice', 'dx', 'dy', 'scenet', 'skip', 'msgt', 'vol', 'arm', 't', 'nextmode', 'ehold'];
const HUB_FIELDS = ['room', 'x', 'y', 'vx', 'vy', 'face', 'ground', 'coyote', 'buf', 'hp', 'maxhp', 'inv', 'kb', 'dash', 'pips', 'flut', 'cd', 'hstate', 'hmenu', 'hmsg', 'namet', 'lit', 'drop', 'grace', 'cast', 'zone',
  'e0k', 'e0x', 'e0y', 'e0v', 'e1k', 'e1x', 'e1y', 'e1v', 'e2k', 'e2x', 'e2y', 'e2v', 'e3k', 'e3x', 'e3y', 'e3v', 'e4k', 'e4x', 'e4y', 'e4v', 'e5k', 'e5x', 'e5y', 'e5v',
  'b0l', 'b0x', 'b0y', 'b1l', 'b1x', 'b1y', 'b2l', 'b2x', 'b2y', 'web', 'scroll',
  'e0t', 'e0z', 'e1t', 'e1z', 'e2t', 'e2z', 'e3t', 'e3z', 'e4t', 'e4z', 'e5t', 'e5z',
  'pend', 'e0yf', 'e1yf', 'e2yf', 'e3yf', 'e4yf', 'e5yf', 'e0hp', 'e1hp', 'e2hp', 'e3hp', 'e4hp', 'e5hp', 'e0p', 'e1p', 'e2p', 'e3p', 'e4p', 'e5p', 'hmsgid', 'keyst', 'goal'];
// bytes of log a tick's dump may reach (the log holds 8,192 per tick); asserted on every tick, never truncated silently
const DUMP_BOUND = { 0: 512, 1: 512, 6: 512 };


const OPS = `
fn rc_dump() {
    tracen(g_mode); tracen(g_scr); tracen(g_scene); tracen(g_fade_t); tracen(g_title_row); tracen(g_sel_wing); tracen(g_opt_row);
    tracen(g_erase_yes ? 1 : 0); tracen(g_lb_open ? 1 : 0); tracen(g_sv_status); tracen(g_sv_notice); tracen(g_in_dx); tracen(g_in_dy);
    tracen(g_scene_t); tracen(g_intro_skip ? 1 : 0); tracen(g_msg_t); tracen(sv_volume()); tracen(g_in_arm); tracen(g_t); tracen(g_next_mode);
    tracen(g_erase_hold);
    if (g_mode == M_HUB) { rc_dump_hub(); }
}
fn rc_dump_hub() {
    tracen(g_hub_room); tracen(g_hub_x); tracen(g_hub_y); tracen(g_hub_vx); tracen(g_hub_vy); tracen(g_hub_face); tracen(g_hub_ground ? 1 : 0);
    tracen(g_hub_coyote); tracen(g_hub_buf); tracen(g_hub_hp); tracen(hub_maxhp()); tracen(g_hub_inv); tracen(g_hub_kb_t); tracen(g_hub_dash_t);
    tracen(g_hub_pips); tracen(g_hub_flut); tracen(g_hub_cd); tracen(g_hub_state); tracen(g_hub_menu); tracen(g_hub_msg_t); tracen(g_hub_name_t);
    tracen(g_hub_lit ? 1 : 0); tracen(g_hub_drop); tracen(g_hub_grace); tracen(g_hub_cast_t); tracen(g_hub_zone);
    for (let mut i: i64 = 0; i < 6; i += 1) { tracen(g_hub_ek[i]); tracen(g_hub_ex[i] >> 8); tracen(g_hub_ey[i]); tracen(g_hub_ev[i]); }
    for (let mut i: i64 = 0; i < 3; i += 1) { tracen(g_hub_bl[i]); tracen(g_hub_bx[i]); tracen(g_hub_by[i]); }
    tracen(g_hub_web ? 1 : 0); tracen(g_hub_scroll);
    for (let mut i: i64 = 0; i < 6; i += 1) { tracen(g_hub_et[i]); tracen(g_hub_ez[i]); }
    tracen(g_hub_pend);
    for (let mut i: i64 = 0; i < 6; i += 1) { tracen(g_hub_eyf[i]); }
    for (let mut i: i64 = 0; i < 6; i += 1) { tracen(g_hub_ehp[i]); }
    for (let mut i: i64 = 0; i < 6; i += 1) { tracen(g_hub_ep[i]); }
    tracen(g_hub_msg); tracen(hub_key_state()); tracen(hub_goal_code());
}
fn rc_tp(r: i64, x: i64, feet: i64) {
    hub_load_whole(r);
    g_hub_x = x * FP; g_hub_y = (feet - HB_H) * FP; g_hub_vx = 0; g_hub_vy = 0;
    hub_room_ready(r);
    g_hub_inv = 0; g_hub_state = HS_PLAY; g_hub_pend = -1; g_hub_kb_t = 0; g_hub_dash_t = 0;
    g_hub_scroll = 0; g_hub_note_t = 0;
}
// op 12: the room's safe point, or with slot 55 = 1 the live tile map (its own function: a bigger tick() frame costs every tick units)
fn rc_op12() {
    if (load(55) == 1) { let tm: u8[] = g_hub_tm[..]; for (let mut i: i64 = 0; i < 320; i += 1) { tracen(tm[i] as i64); } }
    else { tracen(g_hub_safe_x); tracen(g_hub_safe_y); tracen(g_hub_safe_pend ? 1 : 0); }
}
@on_tick
fn tick() {
    let op: i64 = load(54);
    if (op == 1) {
        for (let mut i: i64 = 0; i < 32; i += 1) { tracen(g_sv[i]); }
    } else if (op == 2) {
        tracen(sv_checksum());
    } else if (op == 3) {
        lb_ui_open(load(55), true, load(56));
    } else if (op == 5) {
        rc_tp(load(55), load(56), load(57));
    } else if (op == 9) {
        rc_tp(load(55), load(56), load(57));
        for (let mut i: i64 = 0; i < 6; i += 1) { g_hub_ek[i] = EK_NONE; }
    } else if (op == 11) {
        rc_tp(load(55), load(56), load(57));
        for (let mut i: i64 = 0; i < 6; i += 1) { g_hub_ek[i] = EK_NONE; }
        g_hub_hp = hub_maxhp(); g_hub_dead = false; g_hub_cd = 0; g_hub_flut = 0; g_hub_pips = HOVER_T;
    } else if (op == 12) {
        rc_op12();
    } else if (op == 8) {
        for (let mut i: i64 = 0; i < 6; i += 1) { g_hub_ek[i] = EK_NONE; }
    } else if (op == 7) {
        in_begin();
        g_hub_anim += 1;
        hub_romi_step();
        rc_dump();
    } else if (op == 10) {
        let tm: u8[] = g_hub_tm[..];
        for (let mut i: i64 = 0; i < 320; i += 1) { if ((tm[i] as i64) == T_WEB) { tracen(i); } }
    } else if (op == 6) {
        tracen(hub_exit(load(55), load(56)));
    } else if (op == 4) {
        textscale(2); tracen(textw("ROMI'S CASTLE")); textscale(1); tracen(textw("ROMI'S CASTLE"));
    } else {
        rc_inner();
        rc_dump();
    }
}
`;

function instrument(src) {
  if (src.indexOf(HEAD) < 0 || src.indexOf(HEAD) !== src.lastIndexOf(HEAD)) throw new Error('cannot find a single "@on_tick fn tick() {" in the bundle');
  return src.replace(HEAD, 'fn rc_inner() {') + OPS;
}

// the JS copy of the cart's save checksum (plan 8.2): an FNV-1a style hash of whole slots, 31 bits
function jsChecksum(slots) {
  let h = 18652613;
  for (let i = 0; i < 31; i++) h = Number((BigInt((h ^ (slots[i] & 0x7fffffff)) >>> 0) * 16777619n) & 0x7fffffffn);
  return h;
}

// a valid save block with given slots (slot -> value over a fresh save), as [slot, value] pairs, checksum included
function validBlock(over) {
  const b = new Array(32).fill(0); b[0] = 0x524D4301; b[23] = 12; b[11] = 12 << 12;
  Object.keys(over || {}).forEach((k) => { if (/^\d+$/.test(k)) b[+k] = over[k]; });
  // both gift bits set: the one-time notices are marked shown (bits 21, 22) unless the test wants them (notices: false)
  if ((b[1] & 3) === 3 && (over || {}).notices !== false) b[1] |= (1 << 21) | (1 << 22);
  b[31] = jsChecksum(b);
  return b.map((v, i) => [i, v | 0]);
}

// ---- adapters ----
// a lag queue: the mask pressed at tick t reaches the cart at tick t + lag (the first `lag` ticks see 0)
const lagMasks = (masks, lag) => masks.map((_, i) => (i >= lag ? masks[i - lag] : 0));
// seeded +-1 tick jitter: each mask is delayed by 0 or 1 tick (a small LCG, never the platform's random)
function jitterMasks(masks, seed) {
  let s = (seed >>> 0) || 1; const out = new Array(masks.length).fill(0);
  masks.forEach((m, i) => { s = (Math.imul(s, 1103515245) + 12345) >>> 0; const j = Math.min(masks.length - 1, i + ((s >>> 16) & 1)); out[j] |= m; });
  return out;
}

class Sess {
  constructor(M) { this.M = M; this.other = []; this.units = []; this.dumpMax = 0; this.lastDumpBytes = 0; }
  load(src, cold) {
    const b = enc.encode(src), p = this.M._ec_src_buffer(b.length);
    this.M.HEAPU8.set(b, p);
    const rc = this.M._ec_load(b.length, cold);
    return { rc, diag: this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len()) };
  }
  clearSaves() { const p = this.M._ec_saves() >> 2; for (let i = 0; i < this.M._ec_save_count(); i++) this.M.HEAP32[p + i] = 0; this.M._ec_saves_dirty(); }
  slot(i) { return this.M.HEAP32[(this.M._ec_saves() >> 2) + i]; }
  setSlot(i, v) { this.M.HEAP32[(this.M._ec_saves() >> 2) + i] = v; }
  slots() { const o = []; for (let i = 0; i < 64; i++) o.push(this.slot(i)); return o; }
  // a cold boot of src with the saves as given (an array of [slot, value] pairs), the harness op 0, seed s. opts.real = the real limits
  start(src, opts) {
    const o = opts || {};
    this.clearSaves();
    (o.saves || []).forEach(([i, v]) => this.setSlot(i, v));
    if (o.real || o.lim) this.M._ec_set_limits(1000000, 10000000, 256); else this.M._ec_set_limits(50000000, 50000000, 256);
    this.M._ec_set_seed(o.seed === undefined ? 1 : o.seed);
    this.M._ec_log_clear();
    const r = this.load(src, 1);
    if (r.rc !== 0) throw new Error('load rc ' + r.rc + ' ' + r.diag);
    if (r.diag.trim() !== '') throw new Error('diag records: ' + r.diag);
    this.entryUnits = this.M._ec_stat(13);
    this.M._ec_log_clear();
    this.other = [];
    this.units = [];
    this.lastMode = 0;
    return r;
  }
  tick(mask) {
    const rc = this.M._ec_tick(mask); stats.ticks++;
    if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len()));
    this.units.push(this.M._ec_stat(1));
    const text = this.M.UTF8ToString(this.M._ec_log_ptr(), this.M._ec_log_len());
    this.M._ec_log_clear();
    const nums = [];
    for (const l of text.split('\n')) { if (!l) continue; if (/^-?\d+$/.test(l)) nums.push(+l); else this.other.push(l); }
    if (nums.length > COMMON_FIELDS.length && !this.rawOp) {      // an instrumented tick: the dump must stay under its mode's bound
      const bound = DUMP_BOUND[nums[0]] || 512;
      this.lastDumpBytes = text.length;
      if (text.length > this.dumpMax) this.dumpMax = text.length;
      if (text.length >= bound) throw new Error('the state dump of mode ' + nums[0] + ' is ' + text.length + ' bytes, at or over its bound ' + bound);
    }
    return nums;
  }
  // an instrumented tick: the state dump as an object
  st(mask) {
    const n = this.tick(mask), o = {};
    COMMON_FIELDS.forEach((k, i) => { o[k] = n[i]; });
    if (o.mode === 1) HUB_FIELDS.forEach((k, i) => { o[k] = n[COMMON_FIELDS.length + i]; });
    return o;
  }
  // [[ticks, mask], ...] -> the last dump
  play(seq) { let s = null; for (const [n, m] of seq) for (let i = 0; i < n; i++) s = this.st(m); return s; }
  idle(k) { let s = null; for (let i = 0; i < k; i++) s = this.st(0); return s; }
  // the g_sv mirror through op 1, and the cart's own checksum through op 2
  mirror() { this.setSlot(54, 1); const n = this.tick(0); this.setSlot(54, 0); return n; }
  // teleport Romi (harness op 5): room, x px (the hitbox's left edge), feet y px; the next dump is the new state
  tp(room, x, feet) { this.setSlot(54, 5); this.setSlot(55, room); this.setSlot(56, x); this.setSlot(57, feet); this.tick(0); this.setSlot(54, 0); this.setSlot(55, 0); this.setSlot(56, 0); this.setSlot(57, 0); return this.st(0); }
  // clear the room's entities (harness op 8), for the physics lab
  // one physics-only step (harness op 7: the input layer, then hub_romi_step alone, on the tick's own mask); returns the dump
  simStep(mask) { this.setSlot(54, 7); const r = this.st(mask); this.setSlot(54, 0); return r; }
  tpClear(room, x, feet) { this.setSlot(54, 9); this.setSlot(55, room); this.setSlot(56, x); this.setSlot(57, feet); this.tick(0); this.setSlot(54, 0); this.setSlot(55, 0); this.setSlot(56, 0); this.setSlot(57, 0); return this.st(0); }   // a teleport that empties the room before the first physics tick
  // the cobweb tiles standing in the current room (harness op 10): their indices, row * 20 + column
  webTiles() { this.setSlot(54, 10); const n = this.tick(0); this.setSlot(54, 0); return n; }
  clearEnts() { this.setSlot(54, 8); this.tick(0); this.setSlot(54, 0); }
  // harness op 11: a teleport into an empty room with full hearts (the edge sweep's start); op 12: the room's safe point [x, y, pending] (neither runs a tick of the cart)
  tpFresh(room, x, feet) { this.setSlot(54, 11); this.setSlot(55, room); this.setSlot(56, x); this.setSlot(57, feet); this.tick(0); [54, 55, 56, 57].forEach((i) => this.setSlot(i, 0)); }
  // harness op 12 with slot 55 = 1: the live tile map of the current room, 320 kinds (row * 20 + column), broken chalk included
  liveMap() { this.setSlot(54, 12); this.setSlot(55, 1); this.rawOp = true; const n = this.tick(0); this.rawOp = false; this.setSlot(54, 0); this.setSlot(55, 0); return n; }
  safePoint() { this.setSlot(54, 12); const n = this.tick(0); this.setSlot(54, 0); return n; }
  cartSum() { this.setSlot(54, 2); const n = this.tick(0); this.setSlot(54, 0); return n[0]; }
  fb() { const p = this.M._ec_framebuffer(); return this.M.HEAPU8.subarray(p, p + 160 * 144); }
  fbHash() { return this.M._ec_stat(3); }
}

module.exports = { instrument, jsChecksum, validBlock, Sess, stats, lagMasks, jitterMasks, COMMON_FIELDS, HUB_FIELDS, DUMP_BOUND, HEAD, L, R, U, D, A, B, ST, SE };
