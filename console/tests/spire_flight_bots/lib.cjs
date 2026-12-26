// lib.cjs - the SPIRE FLIGHT test harness (written for the cart's own tests; modelled on romis_castle_bots/lib.cjs).
//
//   instrument(src)   the real bundle with its one '@on_tick\nfn tick() {' renamed to sf_inner() and a driver appended. The driver reads an op
//                     from save slots 54..57 (op, arg0, arg1, arg2; the cart never reads or writes them), runs sf_inner() and emits a state
//                     dump through the numeric record channel (tracen): the common block, then the live bullets, enemies, hazards and pickups.
//   Sess              one module instance: start(), tick(mask, axes), st() (the dump parsed), units per tick, non-number log lines collected.
//   writePng/shot     frames of the 160x144 framebuffer as PNG, and a contact sheet.
'use strict';
const fs = require('fs');
const zlib = require('zlib');
const enc = new TextEncoder();
const HEAD = '@on_tick\nfn tick() {';
const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32, ST = 64, SE = 128;
const stats = { ticks: 0 };

const OPS = `
fn sf_dump() {
    tracen(g_mode); tracen(g_fs); tracen(g_st_t); tracen(g_stage); tracen(g_px); tracen(g_py); tracen(g_pinv); tracen(g_plives); tracen(g_pbloom);
    tracen(g_pwep); tracen(g_plvl); tracen(g_pfly); tracen(g_score); tracen(g_bo_on ? 1 : 0); tracen(g_bo_x); tracen(g_bo_y); tracen(g_bo_hp);
    tracen(g_bo_st); tracen(g_bo_ph); tracen(g_dropped); tracen(g_wind); tracen(g_fade_t); tracen(g_lb_open ? 1 : 0); tracen(g_cp); tracen(g_conts);
    tracen(g_lost_life); tracen(g_fs_t); tracen(g_sp); tracen(g_pbt); tracen(g_bo_t); tracen(g_bo_id); tracen(g_over_reason); tracen(g_bl);
    tracen(g_kill_n); tracen(g_res_stars); tracen(g_run_score); tracen(g_boon); tracen(g_sel); tracen(g_scr); tracen(g_row); tracen(g_end_page);
    if (g_mode == M_FLY) { sf_dump_lists(); } else { tracen(0); tracen(0); tracen(0); tracen(0); }
}
fn sf_dump_lists() {
    let mut n: i64 = g_bn;
    tracen(n);
    for (let mut i: i64 = 0; i < n; i += 1) {
        tracen(g_bx[i] >> 4); tracen(g_by[i] >> 4); tracen(g_bvx[i]); tracen(g_bvy[i]); tracen(g_bs[i] * 10 + g_bk[i]); tracen(g_bt[i]);
    }
    n = 0;
    for (let mut i: i64 = 0; i < NE; i += 1) { if (g_ek[i] != 0) { n += 1; } }
    tracen(n);
    for (let mut i: i64 = 0; i < NE; i += 1) {
        if (g_ek[i] != 0) { tracen(g_ek[i]); tracen(g_ex[i] >> 4); tracen(g_ey[i] >> 4); tracen(g_ehp[i]); }
    }
    n = 0;
    for (let mut i: i64 = 0; i < NH; i += 1) { if (g_hk[i] != 0) { n += 1; } }
    tracen(n);
    for (let mut i: i64 = 0; i < NH; i += 1) {
        if (g_hk[i] != 0) { tracen(g_hk[i]); tracen(g_hx[i] >> 4); tracen(g_hy[i]); tracen(g_hw[i]); tracen(g_hh[i]); tracen(g_ht[i]); }
    }
    n = 0;
    for (let mut i: i64 = 0; i < NK; i += 1) { if (g_kt[i] > 0) { n += 1; } }
    tracen(n);
    for (let mut i: i64 = 0; i < NK; i += 1) {
        if (g_kt[i] > 0) { tracen(g_kx[i] >> 4); tracen(g_ky[i] >> 4); tracen(g_kk[i]); }
    }
}
fn sf_tune(i: i64) {
    if (i == 0) { tune_title(); } else if (i == 1) { tune_moon(); } else if (i == 2) { tune_lantern(); } else if (i == 3) { tune_storm(); }
    else if (i == 4) { tune_boss1(); } else if (i == 5) { tune_boss2(); } else if (i == 6) { tune_boss3(); } else { tune_ending(); }
    tracen(music_pos());
}
@on_tick
fn tick() {
    let op: i64 = load(54);
    if (op == 1) {
        // stage a, checkpoint b, boon c: straight into play
        g_stage = load(55); g_boon = load(57); g_mode = M_FLY; g_fade_t = 0; g_in_arm = 255;
        fl_begin(g_stage, load(56));
        g_fs = g_cp == 2 ? FS_WARN : FS_PLAY; g_fs_t = 0;
        music_stop();
        if (g_stage >= 0) { fl_music_stage(); }
        sf_dump();
    } else if (op == 2) {
        sf_tune(load(55));
    } else if (op == 3) {
        g_plives = 99; g_pbloom = 5; sf_dump();
    } else if (op == 4) {
        g_bo_hp = load(55); sf_dump();
    } else if (op == 5) {
        for (let mut i: i64 = 0; i < 32; i += 1) { tracen(g_sv[i]); }
    } else if (op == 6) {
        tracen(sv_checksum());
    } else if (op == 20) {
        rd_frame();
    } else if (op == 21) {
        in_begin(); fl_tick_play();
    } else if (op == 22) {
        rd_sky(g_stage);
    } else if (op == 23) {
        rd_hud();
    } else if (op == 24) {
        rd_bullets(); rd_enemies(); rd_hazards();
    } else if (op == 25) { rd_bullets();
    } else if (op == 26) { rd_enemies();
    } else if (op == 27) { rd_hazards();
    } else if (op == 28) { rd_pickups(); rd_bolts(); rd_particles();
    } else if (op == 29) { rd_romi(); rd_boss();
    } else if (op == 30) { fl_bullets_step();
    } else if (op == 31) { fl_bolts_step();
    } else if (op == 32) { fl_enemies_step(); fl_hazards_step();
    } else if (op == 33) { fl_move(); fl_fire(); fl_bloom();
    } else if (op == 34) { fl_pickups_step(); fl_parts_step(); fl_contact(); tracen(fl_hazard_hit());
    } else if (op == 35) { let bs: i64[] = g_bs[..]; let bx: i64[] = g_bx[..]; let by: i64[] = g_by[..]; let bvx: i64[] = g_bvx[..]; let bvy: i64[] = g_bvy[..]; let bt: i64[] = g_bt[..]; let bk: i64[] = g_bk[..]; tracen(bs[0] + bx[0] + by[0] + bvx[0] + bvy[0] + bt[0] + bk[0]);
    } else if (op == 36) { let bs: i64[] = g_bs[..]; let mut n: i64 = 0; for (let mut i: i64 = 0; i < NB; i += 1) { if (bs[i] == 0) { continue; } n += 1; } tracen(n);
    } else if (op == 40) { let mut n: i64 = 0; for (let mut i: i64 = 0; i < NR; i += 1) { if (g_rl[i] != 0) { n += 1; tracen(g_rx[i] / 256); tracen(g_ry[i] / 256); } } tracen(n); tracen(g_pcd); tracen(g_in_arm); tracen(g_in_now); tracen(g_pbt);
    } else if (op == 41) {
        tracen(fl_tell(load(55), load(56), load(57) * FP) ? 1 : 0);
    } else if (op == 42) {
        let mut n: i64 = 0;
        for (let mut i: i64 = 0; i < NE; i += 1) { if (g_ek[i] != 0) { n += 1; } }
        tracen(n);
        for (let mut i: i64 = 0; i < NE; i += 1) {
            if (g_ek[i] != 0) { tracen(i); tracen(g_ek[i]); tracen(g_et[i]); tracen(g_ex[i] >> 4); tracen(g_ey[i] >> 4); tracen(fl_tell(g_ek[i], g_et[i], g_ex[i]) ? 1 : 0); }
        }
    } else if (op == 43) {
        fl_pickup(load(55)); tracen(g_pk); tracen(g_pk_a); tracen(g_pk_t); tracen(g_pwep); tracen(g_plvl);
    } else if (op == 44) {
        g_plvl = load(55); g_pinv = 0; g_pk_t = 0; fl_hurt(1); tracen(g_pk); tracen(g_pk_t); tracen(g_plvl);
    } else if (op == 45) {
        g_bo_fl = load(55); tracen(g_bo_fl);
    } else if (op == 46) {
        // a foe of kind a at y b, half way across, with hp c
        fl_spawn(load(55), load(56), 0, 0);
        for (let mut i: i64 = 0; i < NE; i += 1) { if (g_ek[i] == load(55)) { g_ex[i] = 100 * FP; g_ehp[i] = load(57); } }
        tracen(1);
    } else if (op == 47) {
        tracen(g_sv[SAV_CLEARS]); tracen(g_sv[9]); tracen(g_sv[10]);
    } else if (op == 7) {
        g_st_t = load(55); g_sp = fl_script_from(g_stage, g_st_t); sf_dump();
    } else {
        sf_inner();
        sf_dump();
    }
}
`;

function instrument(src) {
  if (src.indexOf(HEAD) < 0 || src.indexOf(HEAD) !== src.lastIndexOf(HEAD)) throw new Error('cannot find a single "@on_tick fn tick() {" in the bundle');
  return src.replace(HEAD, 'fn sf_inner() {') + OPS;
}

function jsChecksum(slots) {
  let h = 18652613;
  for (let i = 0; i < 31; i++) h = Number((BigInt((h ^ (slots[i] & 0x7fffffff)) >>> 0) * 16777619n) & 0x7fffffffn);
  return h;
}
// a valid save block with given slots: [[slot, value], ...], checksum included
function validBlock(over) {
  const b = new Array(32).fill(0); b[0] = 0x53464C01; b[6] = 12;
  Object.keys(over || {}).forEach((k) => { b[+k] = over[k]; });
  b[31] = jsChecksum(b);
  return b.map((v, i) => [i, v | 0]);
}

const HEAD_FIELDS = ['mode', 'fs', 'st_t', 'stage', 'px', 'py', 'inv', 'lives', 'bloom', 'wep', 'lvl', 'fly', 'score', 'bo_on', 'bo_x', 'bo_y', 'bo_hp',
  'bo_st', 'bo_ph', 'dropped', 'wind', 'fade', 'lb', 'cp', 'conts', 'lost', 'fs_t', 'sp', 'pbt', 'bo_t', 'bo_id', 'reason', 'bl', 'kills', 'stars', 'run', 'boon', 'sel', 'scr', 'row', 'endpage'];

class Sess {
  constructor(M) { this.M = M; this.other = []; this.units = []; this.maxBytes = 0; }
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
    this.clearSaves();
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
  // one tick; axes = [lx, ly, rx, ry] optional
  tick(mask, axes) {
    const a = axes || [0, 0, 0, 0];
    const rc = this.M._ec_tick_ex(mask, a[0], a[1], a[2], a[3]); stats.ticks++;
    if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len()));
    this.units.push(this.M._ec_stat(1));
    const text = this.M.UTF8ToString(this.M._ec_log_ptr(), this.M._ec_log_len());
    this.M._ec_log_clear();
    if (text.length > this.maxBytes) this.maxBytes = text.length;
    if (text.length >= 8000) throw new Error('the state dump is ' + text.length + ' bytes, near the 8,192 log bound');
    const nums = [];
    for (const l of text.split('\n')) { if (!l) continue; if (/^-?\d+$/.test(l)) nums.push(+l); else this.other.push(l); }
    return nums;
  }
  // an instrumented tick, parsed: the head fields, then bullets {x,y,vx,vy,s,k}, enemies {k,x,y,hp}, hazards {k,x,y,w,h,t}, pickups {x,y,k}
  st(mask, axes) { return parse(this.tick(mask, axes)); }
  op(op, a, b, c) {
    this.setSlot(54, op); this.setSlot(55, a || 0); this.setSlot(56, b || 0); this.setSlot(57, c || 0);
    const n = this.tick(0); [54, 55, 56, 57].forEach((i) => this.setSlot(i, 0));
    return n;
  }
  idle(k) { let s = null; for (let i = 0; i < k; i++) s = this.st(0); return s; }
  fb() { const p = this.M._ec_framebuffer(); return this.M.HEAPU8.subarray(p, p + 160 * 144); }
  fbHash() { return this.M._ec_stat(3); }
  // go straight into a stage (harness op 1), the card skipped; returns the first dump
  into(stage, cp, boon) { const n = this.op(1, stage, cp || 0, boon || 0); return parse(n); }
}

function parse(n) {
  const o = {};
  HEAD_FIELDS.forEach((k, i) => { o[k] = n[i]; });
  let p = HEAD_FIELDS.length;
  const take = (cnt, f) => { const c = n[p++]; const out = []; for (let i = 0; i < c; i++) { out.push(f(n.slice(p, p + cnt))); p += cnt; } return out; };
  o.bullets = take(6, (v) => ({ x: v[0] / 16, y: v[1] / 16, vx: v[2] / 256, vy: v[3] / 256, s: Math.floor(v[4] / 10), k: v[4] % 10, t: v[5] }));
  o.enemies = take(4, (v) => ({ k: v[0], x: v[1] / 16, y: v[2] / 16, hp: v[3] }));
  o.hazards = take(6, (v) => ({ k: v[0], x: v[1] / 16, y: v[2], w: v[3], h: v[4], t: v[5] }));
  o.pickups = take(3, (v) => ({ x: v[0] / 16, y: v[1] / 16, k: v[2] }));
  o.hx = o.px / 256; o.hy = o.py / 256;       // the heart in pixels
  return o;
}

// ---- PNG ----
const crcT = new Int32Array(256).map((_, n) => { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; return c; });
const crc = (b) => { let c = -1; for (const x of b) c = crcT[(c ^ x) & 255] ^ (c >>> 8); return (c ^ -1) >>> 0; };
function chunk(t, d) { const l = Buffer.alloc(4); l.writeUInt32BE(d.length); const td = Buffer.concat([Buffer.from(t), d]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([l, td, c]); }
function writePng(file, rgb, W, H) {
  const raw = Buffer.alloc((W * 3 + 1) * H);
  for (let y = 0; y < H; y++) { raw[y * (W * 3 + 1)] = 0; rgb.copy(raw, y * (W * 3 + 1) + 1, y * W * 3, (y + 1) * W * 3); }
  const ih = Buffer.alloc(13); ih.writeUInt32BE(W, 0); ih.writeUInt32BE(H, 4); ih[8] = 8; ih[9] = 2;
  fs.writeFileSync(file, Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ih), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]));
}
// the framebuffer (palette indices) as RGB at scale sc, tinted by the backlight is not modelled: the raw palette
function toRgb(M, fb, sc) {
  const palPtr = M._ec_palette_rgba(); const pal = M.HEAPU8.slice(palPtr, palPtr + 64);
  const W = 160 * sc, H = 144 * sc, o = Buffer.alloc(W * H * 3);
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
    const i = fb[Math.floor(y / sc) * 160 + Math.floor(x / sc)] & 15; const p = (y * W + x) * 3;
    o[p] = pal[i * 4]; o[p + 1] = pal[i * 4 + 1]; o[p + 2] = pal[i * 4 + 2];
  }
  return o;
}
function shotPng(M, S, file, sc) { writePng(file, toRgb(M, S.fb(), sc || 3), 160 * (sc || 3), 144 * (sc || 3)); }
// a contact sheet of framebuffer copies: cols across, scale sc
function sheet(M, fbs, file, cols, sc) {
  const rows = Math.ceil(fbs.length / cols), W = 160 * sc * cols + (cols + 1) * 4, H = 144 * sc * rows + (rows + 1) * 4;
  const out = Buffer.alloc(W * H * 3, 40);
  fbs.forEach((fb, n) => {
    const rgb = toRgb(M, fb, sc), cx = 4 + (n % cols) * (160 * sc + 4), cy = 4 + Math.floor(n / cols) * (144 * sc + 4);
    for (let y = 0; y < 144 * sc; y++) rgb.copy(out, ((cy + y) * W + cx) * 3, y * 160 * sc * 3, (y + 1) * 160 * sc * 3);
  });
  writePng(file, out, W, H);
}

module.exports = { instrument, jsChecksum, validBlock, Sess, parse, stats, writePng, toRgb, shotPng, sheet, HEAD, L, R, U, D, A, B, ST, SE, HEAD_FIELDS };
