// lib.cjs - the LANTERN WALL test harness: one module instance of the committed web console running the real bundled cart.
//
//   instrument(src)   the bundle with its one '@on_tick\nfn tick() {' renamed to lw_inner() and a driver appended. The driver reads an op
//                     from save slots 54..57 (the cart never reads or writes them), runs lw_inner() and then emits a compact state dump
//                     through the numeric record channel (tracen). Ops place builds, set up a night or run many night steps in one tick.
//   Sess              load/start, saves, tick(mask), st(mask) (the dump as an object), units per tick, framebuffer and PNG snapshots.
'use strict';
const fs = require('fs');
const path = require('path');
const zlib = require('zlib');
const enc = new TextEncoder();
const HEAD = '@on_tick\nfn tick() {';
const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32, ST = 64, SE = 128;

const FIELDS = ['mode', 'scr', 'scene', 'fade', 'row', 'notice', 'svstatus', 'lbopen', 'ph', 'ui', 'sel', 'night', 'gold', 'glow', 'wave', 'nwave', 'cx', 'cy', 'alive', 'left', 'win', 'stars', 'score', 'brief', 't', 'kills', 'spd', 'msg', 'wn', 'perks', 'cleared', 'rowsel'];

const OPS = `
fn lw_dump() {
    tracen(g_mode); tracen(g_scr); tracen(g_scene); tracen(g_fade_t); tracen(g_title_row); tracen(g_sv_notice); tracen(g_sv_status);
    tracen(g_lb_open ? 1 : 0); tracen(g_w_ph); tracen(g_w_ui); tracen(g_w_sel); tracen(g_w_night); tracen(g_w_gold); tracen(g_w_glow);
    tracen(g_w_wave); tracen(g_w_nwave); tracen(g_w_cx); tracen(g_w_cy); tracen(w_alive()); tracen(w_script_left()); tracen(g_w_win);
    tracen(g_w_stars); tracen(g_w_score); tracen(g_w_brief ? 1 : 0); tracen(g_w_t); tracen(g_w_kills); tracen(g_w_spd); tracen(g_w_msg);
    tracen(g_w_wn); tracen((g_sv[SAV_NIGHTS] >> 4) & 15); tracen(sv_cleared()); tracen(g_list_row);
}
// op 1: the save mirror; op 2: the save checksum; op 3: set up night arg0 at Dusk with the card shown or not (arg1)
// op 4: build kind arg1 at cell arg0 (level arg2 reached by upgrades, aim arg3 is slot 57 low bits), free of cost; the result goes to the log
// op 5: run arg0 night steps with no input, stopping at the end of the night
// op 6: begin the night; op 7: the board as numbers (cell kind, level) for every cell with a building
fn lw_op_build() {
    let c: i64 = load(55);
    let k: i64 = load(56);
    let lv: i64 = load(57) & 3;
    let aim: i64 = (load(57) >> 2) & 3;
    let pay: bool = (load(57) & 16) != 0;
    let keep: i64 = g_w_gold;
    if (!pay) { g_w_gold = 99999; }
    let mut r: i64 = w_build(c, k);
    if (r == 0) {
        g_w_aim[c] = aim;
        for (let mut l: i64 = 1; l < lv && r == 0; l += 1) { r = w_upgrade(c); }
    }
    if (!pay) { g_w_gold = keep; }
    tracen(r);
}
fn lw_op_steps() {
    let n: i64 = load(55);
    let mut i: i64 = 0;
    while (i < n && g_w_ph == PH_NIGHT) {
        w_sim_step(false);
        w_check_end();
        i += 1;
    }
    tracen(g_w_ph);
}
fn lw_op_board() {
    for (let mut c: i64 = 0; c < NCELL; c += 1) {
        if (g_w_bld[c] != 0) { tracen(c); tracen(g_w_bld[c]); tracen(g_w_lvl[c]); }
    }
}
@on_tick
fn tick() {
    let op: i64 = load(54);
    if (op == 1) {
        for (let mut i: i64 = 0; i < 32; i += 1) { tracen(g_sv[i]); }
    } else if (op == 2) {
        tracen(sv_checksum());
    } else if (op == 3) {
        w_enter(load(55) | (load(56) == 0 ? 256 : 0));
        g_mode = M_WALL;
        g_fade_t = 0;
        g_w_gold = w_start_gold();
        lw_dump();
    } else if (op == 4) {
        lw_op_build();
    } else if (op == 5) {
        lw_op_steps();
    } else if (op == 6) {
        w_begin_night();
        tracen(g_w_ph);
    } else if (op == 7) {
        lw_op_board();
    } else if (op == 10) {
        for (let mut r: i64 = 0; r < g_w_nrow; r += 1) { g_w_sg[r] = max_i64(4, (g_w_sg[r] * 100) / load(55)); let n: i64 = max_i64(1, (g_w_sn[r] * (100 + (load(55) - 100) / 2) + 50) / 100); g_w_sn[r] = n; g_w_sleft[r] = n; }
        tracen(g_w_nrow);
    } else if (op == 11) {
        for (let mut r: i64 = 0; r < g_w_nrow; r += 1) { tracen(g_w_sw[r]); tracen(g_w_st[r]); tracen(g_w_se[r]); tracen(g_w_sk[r]); tracen(g_w_sn[r]); tracen(g_w_sg[r]); }
    } else if (op == 12) {
        for (let mut k: i64 = 0; k < 7; k += 1) { tracen(g_w_leak_by[k]); }
    } else if (op == 13) {
        let e: i64[] = g_w_en[..];
        for (let mut i: i64 = 0; i < NEN; i += 1) { if (e[i * ES + EF_K] == load(55)) { tracen(e[i * ES + EF_X] >> 8); tracen(e[i * ES + EF_Y] >> 8); tracen(e[i * ES + EF_HP]); tracen(e[i * ES + EF_SL]); } }
    } else if (op == 15) {
        let e: i64[] = g_w_en[..];
        let cc: i64 = load(56);
        for (let mut i: i64 = 0; i < load(57); i += 1) { w_spawn(e, load(55), (w_x(cc) * CELL + 8) * 256, (w_y(cc) * CELL + 8) * 256, cc); }
        tracen(w_alive());
    } else if (op == 16) {
        tracen(g_w_end_t); tracen(g_w_msg); tracen(g_w_gate_t);
    } else if (op == 17) {
        // the dawn score of a won night from a made-up end state: glow (low byte of arg0), glimmers (the rest of arg0), the early sum arg1, foes appeared arg2
        g_w_glow = load(55) & 255; g_w_gold = load(55) >> 8; g_w_early = load(56); g_w_spawned = load(57);
        w_finish(true);
        tracen(g_w_score);
    } else if (op == 18) {
        tracen(g_w_early); tracen(g_w_spawned);
    } else if (op == 19) {
        // a ram appears at cell a, walks to cell b, sheds its two escorts there, and both are put out on the spot:
        // the early sum, the foes appeared, and the share of the ram's way that was left at cell b (percent)
        let e: i64[] = g_w_en[..];
        for (let mut i: i64 = 0; i < NEN; i += 1) { e[i * ES + EF_K] = 0; }
        g_w_early = 0; g_w_spawned = 0;
        let ca: i64 = load(55);
        let cb: i64 = load(56);
        w_spawn(e, E_SIEGE, (w_x(ca) * CELL + 8) * 256, (w_y(ca) * CELL + 8) * 256, ca);
        let mut ram: i64 = 0;
        for (let mut i: i64 = 0; i < NEN; i += 1) { if (e[i * ES + EF_K] == E_SIEGE) { ram = i; } }
        e[ram * ES + EF_X] = (w_x(cb) * CELL + 8) * 256;
        e[ram * ES + EF_Y] = (w_y(cb) * CELL + 8) * 256;
        w_siege_escort(e, ram);
        for (let mut i: i64 = 0; i < NEN; i += 1) { if (e[i * ES + EF_K] == E_DUST) { w_kill(e, i); } }
        tracen(g_w_early); tracen(g_w_spawned);
        tracen(w_lamp_len(e[ram * ES + EF_X], e[ram * ES + EF_Y]) * 100 / max_i64(1, e[ram * ES + EF_D0]));
        e[ram * ES + EF_K] = 0;
    } else if (op == 14) {
        w_remember();
        tracen(g_w_lmap);
    } else if (op == 9) {
        tracen(w_upgrade(load(55)));
    } else if (op == 8) {
        g_w_gold = load(55);
        tracen(g_w_gold);
    } else {
        lw_inner();
        lw_dump();
    }
}
`;

function instrument(src) {
  if (src.indexOf(HEAD) < 0 || src.indexOf(HEAD) !== src.lastIndexOf(HEAD)) throw new Error('cannot find a single "@on_tick fn tick() {" in the bundle');
  return src.replace(HEAD, 'fn lw_inner() {') + OPS;
}

function jsChecksum(slots) {
  let h = 18652613;
  for (let i = 0; i < 31; i++) h = Number((BigInt((h ^ (slots[i] & 0x7fffffff)) >>> 0) * 16777619n) & 0x7fffffffn);
  return h;
}

// a valid save block (slot -> value over a fresh save), as [slot, value] pairs, checksum included
function validBlock(over) {
  const b = new Array(32).fill(0); b[0] = 0x4C574101; b[12] = 15;
  Object.keys(over || {}).forEach((k) => { b[+k] = over[k]; });
  b[31] = jsChecksum(b);
  return b.map((v, i) => [i, v | 0]);
}

const PAL = ['0b0e14', '151b27', '212a3a', '323e53', '4b5a70', '71819a', 'a5b2c4', 'dde5ee', '3e1316', '8e1d19', 'd4401c', 'f47b1b', 'ffb53d', 'ffe38b', 'fff8e7', '4b9bc9'].map((h) => [0, 2, 4].map((i) => parseInt(h.substr(i, 2), 16)));
function pngBuf(w, h, rgb) {
  const raw = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0; y < h; y++) { raw[y * (w * 3 + 1)] = 0; rgb.copy(raw, y * (w * 3 + 1) + 1, y * w * 3, (y + 1) * w * 3); }
  const crcT = []; for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; crcT[n] = c >>> 0; }
  const crc = (b) => { let c = 0xffffffff; for (const x of b) c = crcT[(c ^ x) & 255] ^ (c >>> 8); return (c ^ 0xffffffff) >>> 0; };
  const chunk = (t, d) => { const l = Buffer.alloc(4); l.writeUInt32BE(d.length); const td = Buffer.concat([Buffer.from(t), d]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([l, td, c]); };
  const ih = Buffer.alloc(13); ih.writeUInt32BE(w, 0); ih.writeUInt32BE(h, 4); ih[8] = 8; ih[9] = 2;
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ih), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}

class Sess {
  constructor(M) { this.M = M; this.other = []; this.units = []; }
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
  start(src, opts) {
    const o = opts || {};
    if (!o.keepSaves) this.clearSaves();
    (o.saves || []).forEach(([i, v]) => this.setSlot(i, v));
    if (o.real) this.M._ec_set_limits(1000000, 10000000, 256); else this.M._ec_set_limits(50000000, 50000000, 256);
    this.M._ec_set_seed(o.seed === undefined ? 1 : o.seed);
    this.M._ec_log_clear();
    const r = this.load(src, 1);
    if (r.rc !== 0) throw new Error('load rc ' + r.rc + ' ' + r.diag);
    if (r.diag.trim() !== '') throw new Error('diag records: ' + r.diag);
    this.entryUnits = this.M._ec_stat(13);
    this.M._ec_log_clear();
    this.other = []; this.units = [];
    return r;
  }
  tick(mask) {
    const rc = this.M._ec_tick(mask || 0);
    if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len()));
    if (!this.rawOp) this.units.push(this.M._ec_stat(1));
    const text = this.M.UTF8ToString(this.M._ec_log_ptr(), this.M._ec_log_len());
    this.M._ec_log_clear();
    const nums = [];
    for (const l of text.split('\n')) { if (!l) continue; if (/^-?\d+$/.test(l)) nums.push(+l); else this.other.push(l); }
    return nums;
  }
  st(mask) { const n = this.tick(mask), o = {}; FIELDS.forEach((k, i) => { o[k] = n[i]; }); return o; }
  idle(k) { let s = null; for (let i = 0; i < k; i++) s = this.st(0); return s; }
  // a press: the button down for `down` ticks, then up for `up`
  press(mask, down, up) { let s = null; for (let i = 0; i < (down || 2); i++) s = this.st(mask); for (let i = 0; i < (up || 2); i++) s = this.st(0); return s; }
  op(n, a, b, c) { this.setSlot(54, n); this.setSlot(55, a || 0); this.setSlot(56, b || 0); this.setSlot(57, c || 0); this.rawOp = true; const r = this.tick(0); this.rawOp = false; [54, 55, 56, 57].forEach((i) => this.setSlot(i, 0)); return r; }
  mirror() { return this.op(1); }
  cartSum() { return this.op(2)[0]; }
  setupNight(n, showCard) { return this.op(3, n, showCard ? 1 : 0); }
  build(c, k, lv, aim, pay) { return this.op(4, c, k, (lv || 1) | ((aim || 0) << 2) | (pay ? 16 : 0))[0]; }
  upgrade(c) { return this.op(9, c)[0]; }
  steps(n) { return this.op(5, n)[0]; }
  beginNight() { return this.op(6)[0]; }
  board() { const r = this.op(7), o = []; for (let i = 0; i < r.length; i += 3) o.push({ c: r[i], k: r[i + 1], lv: r[i + 2] }); return o; }
  scale(pct) { return this.op(10, pct)[0]; }
  rows() { const r = this.op(11), o = []; for (let i = 0; i < r.length; i += 6) o.push(r.slice(i, i + 6)); return o; }
  leaks() { return this.op(12); }
  foe(k) { return this.op(13, k); }
  remember() { return this.op(14); }
  dawnScore(glow, gold, early, spawned) { return this.op(17, glow | (gold << 8), early, spawned)[0]; }
  earlyCount() { return this.op(18); }
  ramEscorts(cellFrom, cellAt) { return this.op(19, cellFrom, cellAt); }
  setGold(g) { return this.op(8, g); }
  spawn(kind, cell, n) { return this.op(15, kind, cell, n)[0]; }
  endInfo() { return this.op(16); }
  px(x, y) { return this.fb()[y * 160 + x]; }
  fb() { const p = this.M._ec_framebuffer(); return this.M.HEAPU8.subarray(p, p + 160 * 144); }
  fbHash() { return this.M._ec_stat(3); }
  png(file, scale) {
    const s = scale || 3, fb = this.fb(), w = 160 * s, h = 144 * s, rgb = Buffer.alloc(w * h * 3);
    for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) { const c = PAL[fb[Math.floor(y / s) * 160 + Math.floor(x / s)] & 15]; const o = (y * w + x) * 3; rgb[o] = c[0]; rgb[o + 1] = c[1]; rgb[o + 2] = c[2]; }
    fs.writeFileSync(file, pngBuf(w, h, rgb));
  }
}

async function open(modulePath) { const factory = require(modulePath); return new Sess(await factory()); }

module.exports = { instrument, jsChecksum, validBlock, Sess, open, FIELDS, L, R, U, D, A, B, ST, SE, pngBuf, PAL };
