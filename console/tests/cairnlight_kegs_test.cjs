#!/usr/bin/env node
// cairnlight_kegs_test.cjs <REPO> <module.js>
// THE LONG LAND, package ll-kegs: the keg and the blaze (console/carts/cairnlight/long_kegs.ember). The game's own files are bundled in memory with the stub of
// ll-glow's moving lamp (stubs_ll-kegs.ember) and a driver that sets the player, the clock, the satchel and the blocks and calls the keg functions as the hooks of the
// game do. The world is the Long Land's own rule in an endless world; each test builds its own arena high above any land of it.
// What needs the real game (the bot's whole way through the Pale Sands) is marked AT THE JOIN. ASCII only. Prints "cairnlight_kegs_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const Bundle = require(path.join(REPO, 'web', 'console', 'cart_bundle.js'));
const Carts = require(path.join(REPO, 'tools', 'bundle_carts.cjs'));
const DIR = path.join(REPO, 'console', 'carts', 'cairnlight');
let fails = 0, checks = 0;
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else if (process.env.VERBOSE) console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };

// ---- constants of the cart, read from its files ----
const K = {};
for (const f of fs.readdirSync(DIR)) {
  if (!f.endsWith('.ember')) continue;
  for (const m of fs.readFileSync(path.join(DIR, f), 'utf8').matchAll(/const ([A-Z_0-9]+): i64 = (-?\d+);/g)) K[m[1]] = +m[2];
}

// ---- the driver: slot 50 is the command, 51.. its numbers; results come back as traced numbers ----
const DRIVER = `
global zt_buf: u8[65536];
fn zt_place() { g_px = load(51) * 256 + 128; g_py = load(52) * 256; g_pz = load(53) * 256 + 128; g_yaw16 = 0; g_pitch16 = 0; }
fn zt_view() { view_setup(eye_x(), eye_y(), eye_z(), 0, 0, false); }
fn zt_state() {
    tracen(lk_lit_n()); tracen(lk_bn); tracen(lk_pn); tracen(lk_blasts); tracen(lk_hole); tracen(lk_loot); tracen(lk_kinds); tracen(heaps());
}
@on_tick
fn tick() {
    let op: i64 = load(50); if (op != 0) { save(50, 0); }
    if (op == 1) { g_world = 3; ll_load_blocks(); ll_load(); ll_new(); tracen(vox_endless(load(51))); }
    if (op == 2) { zt_place(); zt_view(); tracen(vox_ready()); }
    if (op == 3) { for (let mut i: i64 = 0; i < load(51); i += 1) { g_time += 1; lk_tick(); falls_tick(); } zt_state(); }
    if (op == 4) { tracen(vox_get(load(51), load(52), load(53))); }
    if (op == 5) { vox_set(load(51), load(52), load(53), load(54)); }
    if (op == 6) { tracen(vox_box(cell(load(51), load(52), load(53)), cell(load(54), load(55), load(56)), load(57), load(58))); }
    if (op == 7) { tracen(keg_light(load(51), load(52), load(53)) ? 1 : 0); zt_state(); }
    if (op == 8) { tracen(keg_blast(load(51), load(52), load(53))); zt_state(); }
    if (op == 9) { tracen(blaze_start(load(51), load(52), load(53)) ? 1 : 0); zt_state(); }
    if (op == 10) { zt_state(); }
    if (op == 11) { for (let mut i: i64 = 0; i < NITEM; i += 1) { tracen(g_it_id[i]); tracen(g_it_n[i]); } }
    if (op == 12) { tracen(inv_add_n(load(51), load(52))); }
    if (op == 13) { tracen(inv_count(load(51))); }
    if (op == 14) { g_stn = load(51); tracen(make_one(load(52)) ? 1 : 0); }
    if (op == 15) { for (let mut i: i64 = 0; i < NITEM; i += 1) { g_it_id[i] = 0; g_it_n[i] = 0; } }
    if (op == 16) { fi_ps = load(51); tracen(lk_use(load(52), load(53), load(54), load(55)) ? 1 : 0); tracen(fi_m - 16); zt_state(); }
    if (op == 17) { tracen(crate_new(load(51), load(52), load(53)) ? 1 : 0); let c: i64 = crate_find(load(51), load(52), load(53)); g_cr_id[c * 16 + load(54)] = load(55); g_cr_n[c * 16 + load(54)] = load(56); crate_changed(c); tracen(c); }
    if (op == 18) { for (let mut b: i64 = 0; b < NBD; b += 1) { tracen(g_bd_on[b]); for (let mut s: i64 = 0; s < 48; s += 1) { tracen(g_bd_id[b * 48 + s]); tracen(g_bd_n[b * 48 + s]); } } }
    if (op == 19) { tracen(g_cr_on[load(51)]); for (let mut s: i64 = 0; s < 16; s += 1) { tracen(g_cr_id[load(51) * 16 + s]); tracen(g_cr_n[load(51) * 16 + s]); } }
    if (op == 20) { g_warm = load(51); g_bank = 0; g_px = load(52) * 256 + 128; g_py = load(53) * 256; g_pz = load(54) * 256 + 128; g_kn_x = 0; g_kn_z = 0; g_kn_y = 0; tracen(g_warm); }
    if (op == 21) { tracen(g_warm); tracen(g_kn_x); tracen(g_kn_z); tracen(g_kn_y); tracen(g_hurt_t); }
    if (op == 22) { tracen(c_add(load(51), load(52) * 256 + 128, load(53) * 256, load(54) * 256 + 128)); }
    if (op == 23) { let i: i64 = load(51); tracen(c_k[i]); tracen(c_hp[i]); tracen(c_st[i]); tracen(c_kx[i]); tracen(c_kz[i]); tracen(c_x(i)); tracen(c_z(i)); tracen(lk_noise); }
    if (op == 24) { let a: u8[] = zt_buf[..]; tracen(lk_save(a, load(51))); }
    if (op == 25) { lk_new(); }
    if (op == 26) { let a: u8[] = zt_buf[..]; lk_load_save(a, load(51), load(52)); zt_state(); }
    if (op == 27) { for (let mut i: i64 = 0; i < LK_KEGS; i += 1) { tracen(lk_kt[i] > 0 ? lk_kt[i] : 0); tracen(lk_kx[i]); tracen(lk_ky[i]); tracen(lk_kz[i]); } for (let mut i: i64 = 0; i < lk_bn; i += 1) { tracen(lk_bx[i]); tracen(lk_by[i]); tracen(lk_bz[i]); tracen(lk_ba[i]); } }
    if (op == 28) { f_add(load(51), load(52), load(53), load(54), load(55)); }
    if (op == 29) { g_time = load(51) + g_t0; }
    if (op == 30) { fi_pt_n = 1; fi_pt_x[0] = load(51); fi_pt_y[0] = load(52); fi_pt_z[0] = load(53); fi_pt_t[0] = 9000; }
    if (op == 31) { for (let mut i: i64 = 0; i < NC; i += 1) { c_k[i] = 0; } }
    if (op == 32) { let a: u8[] = zt_buf[..]; put32(a, load(51), load(52)); }
    if (op == 33) { tracen(lk_cache_kegs(load(51), load(52))); }
    if (op == 34) { tracen(lk_leaves_burn(load(51), load(52), load(53))); zt_state(); }
    if (op == 35) { g_wet = load(51); }
    if (op == 36) { tracen(ll_sleet() ? 1 : 0); }
    if (op == 37) { let i: i64 = f_find(load(51), load(52), load(53)); tracen(i); if (i >= 0) { g_f_a[i] = load(54); g_f_b[i] = load(55); f_changed(i); } }
    if (op == 38) { for (let mut b: i64 = 0; b < NBD; b += 1) { g_bd_on[b] = 1; g_bd_x[b] = 0 - 100000; g_bd_y[b] = 1; g_bd_z[b] = 0; for (let mut s: i64 = 0; s < 48; s += 1) { g_bd_id[b * 48 + s] = B_STONE; g_bd_n[b * 48 + s] = 50; } } }
    if (op == 39) { for (let mut r: i64 = 1; r < 15; r += 1) { for (let mut mx: i64 = 0 - r; mx <= r; mx += 1) { for (let mut mz: i64 = 0 - r; mz <= r; mz += 1) { if (max(abs(mx), abs(mz)) == r && march_kind(mx, mz) == load(51)) { tracen(march_x(mx, mz)); tracen(march_z(mx, mz)); return; } } } } tracen(0 - 99999); }
    if (op == 40) { tracen(lk_echo); tracen(lk_noise); tracen(lk_fl_t); }
    if (op == 41) { lk_dug(load(51), load(52), load(53), load(54)); zt_state(); }
    if (op == 42) { lk_put(load(51), load(52), load(53), load(54)); zt_state(); }
    if (op == 43) { tracen(march_x(load(51), load(52))); tracen(march_z(load(51), load(52))); tracen(lk_cache_kegs(march_x(load(51), load(52)), march_z(load(51), load(52)))); }
    if (op == 45) { tracen(vox_ball(cell(load(51), load(52), load(53)), load(54), load(55), load(56))); }
    if (op == 46) { let w: i64 = load(51); if (w == 1) { lk_fall_above(); } if (w == 2) { lk_shock(load(52), load(53), load(54)); } if (w == 3) { tracen(fi_land_here()); } if (w == 4) { sfx_fire(); sfx_hiss(); voice(4, 12); tone(90, 40, 360); } if (w == 5) { lk_heaps(load(52), load(53), load(54)); } if (w == 8) { lk_tamp(load(52), load(53), load(54)); } if (w == 9) { lk_scan(load(52), load(53), load(54)); } if (w == 10) { lk_lists(load(52), load(53), load(54)); } if (w == 11) { tracen(lk_balls(load(52), load(53), load(54))); } if (w == 12) { vox_set(load(52), load(53), load(54), 0); } if (w == 13) { let mut t: i64 = 0; for (let mut c: i64 = 0; c < 49; c += 1) { let h: i64 = LK_H[c]; if (h < 0) { continue; } let x: i64 = load(52) + c / 7 - 3; let z: i64 = load(54) + c % 7 - 3; for (let mut dy: i64 = 0 - h; dy <= h; dy += 1) { t += vox_get(x, load(53) + dy, z); } } tracen(t); }
    if (w == 14) { let mut t: i64 = 0; for (let mut c: i64 = 0; c < 49; c += 1) { let h: i64 = LK_H[c]; if (h < 0) { continue; } let x: i64 = load(52) + c / 7 - 3; let z: i64 = load(54) + c % 7 - 3; for (let mut dy: i64 = 0 - h; dy <= h; dy += 1) { t += x + z; } } tracen(t); }
    if (w == 15) { let cx0: i64 = load(52); let cy0: i64 = load(53); let cz0: i64 = load(54); let mut ml: i64 = 0; for (let mut c: i64 = 0; c < 49; c += 1) { let h: i64 = LK_H[c]; if (h < 0) { continue; } let x: i64 = cx0 + c / 7 - 3; let z: i64 = cz0 + c % 7 - 3; for (let mut dy: i64 = 0 - h; dy <= h; dy += 1) { let v: i64 = vox_get(x, cy0 + dy, z); if (v <= 0 || v >= 128) { continue; } ml += v; } } tracen(ml); }
    if (w == 16) { let cx0: i64 = load(52); let cy0: i64 = load(53); let cz0: i64 = load(54); let mut ml: i64 = 0; let mut mh: i64 = 0; for (let mut c: i64 = 0; c < 49; c += 1) { let h: i64 = LK_H[c]; if (h < 0) { continue; } let x: i64 = cx0 + c / 7 - 3; let z: i64 = cz0 + c % 7 - 3; for (let mut dy: i64 = 0 - h; dy <= h; dy += 1) { let v: i64 = vox_get(x, cy0 + dy, z); if (v <= 0 || v >= 128) { continue; } if (v == B_KEG) { ml += 1; } else if (v < 64) { ml = ml | (1 << v); } else { mh = mh | (1 << (v - 64)); } } } tracen(ml); }
    if (w == 17) { let cx0: i64 = load(52); let cy0: i64 = load(53); let cz0: i64 = load(54); let mut ml: i64 = 0; let mut mh: i64 = 0; for (let mut c: i64 = 0; c < 49; c += 1) { let h: i64 = LK_H[c]; if (h < 0) { continue; } let x: i64 = cx0 + c / 7 - 3; let z: i64 = cz0 + c % 7 - 3; for (let mut dy: i64 = 0 - h; dy <= h; dy += 1) { let v: i64 = vox_get(x, cy0 + dy, z); if (v <= 0 || v >= 128) { continue; } ml = ml | (1 << v); } } tracen(ml + mh); }
    if (w == 18) { let cx0: i64 = load(52); let cy0: i64 = load(53); let cz0: i64 = load(54); let mut ml: i64 = 0; let mut mh: i64 = 0; for (let mut c: i64 = 0; c < 49; c += 1) { let h: i64 = LK_H[c]; if (h < 0) { continue; } let x: i64 = cx0 + c / 7 - 3; let z: i64 = cz0 + c % 7 - 3; for (let mut dy: i64 = 0 - h; dy <= h; dy += 1) { let v: i64 = vox_get(x, cy0 + dy, z); if (v <= 0 || v >= 128) { continue; } if (v < 64) { ml = ml | (1 << v); } else { mh = mh | (1 << (v - 64)); } } } tracen(ml + mh); }
    if (w == 19) { let cx0: i64 = load(52); let cy0: i64 = load(53); let cz0: i64 = load(54); let mut ml: i64 = 0; let mut mh: i64 = 0; for (let mut c: i64 = 0; c < 49; c += 1) { let h: i64 = LK_H[c]; if (h < 0) { continue; } let x: i64 = cx0 + c / 7 - 3; let z: i64 = cz0 + c % 7 - 3; for (let mut dy: i64 = 0 - h; dy <= h; dy += 1) { let v: i64 = vox_get(x, cy0 + dy, z); if (v <= 0 || v >= 128) { continue; } if (v == B_KEG) { ml += 1; } } } tracen(ml + mh); }
    if (w == 20) { let cx0: i64 = load(52); let cy0: i64 = load(53); let cz0: i64 = load(54); let mut ml: i64 = 0; let mut mh: i64 = 0; for (let mut c: i64 = 0; c < 49; c += 1) { let h: i64 = LK_H[c]; if (h < 0) { continue; } let x: i64 = cx0 + c / 7 - 3; let z: i64 = cz0 + c % 7 - 3; for (let mut dy: i64 = 0 - h; dy <= h; dy += 1) { let v: i64 = vox_get(x, cy0 + dy, z); if (v <= 0 || v >= 128) { continue; } ml = ml | v; } } tracen(ml + mh); }
    if (w == 21) { let cx0: i64 = load(52); let cy0: i64 = load(53); let cz0: i64 = load(54); let mut ml: i64 = 0; let mut mh: i64 = 0; for (let mut c: i64 = 0; c < 49; c += 1) { let h: i64 = LK_H[c]; if (h < 0) { continue; } let x: i64 = cx0 + c / 7 - 3; let z: i64 = cz0 + c % 7 - 3; for (let mut dy: i64 = 0 - h; dy <= h; dy += 1) { let v: i64 = vox_get(x, cy0 + dy, z); if (v <= 0 || v >= 128) { continue; } ml = ml | (1 << (v & 63)); } } tracen(ml + mh); }
    if (w == 6) { let mut s: i64 = 0; for (let mut i: i64 = 0; i < 343; i += 1) { s += vox_get(load(52) + i % 7, load(53), load(54)); } tracen(s); } if (w == 7) { let mut s: i64 = 0; for (let mut i: i64 = 0; i < 343; i += 1) { s += i % 7; } tracen(s); } }
    if (op == 60) { let b: i64 = load(51); g_bd_on[b] = 1; g_bd_x[b] = load(52); g_bd_y[b] = load(53); g_bd_z[b] = load(54); for (let mut s: i64 = 0; s < 48; s += 1) { g_bd_id[b * 48 + s] = s < load(55) ? 200 + b * 48 + s : 0; g_bd_n[b * 48 + s] = s < load(55) ? 50 : 0; } }
    if (op == 61) { let b: i64 = load(51); g_bd_id[b * 48 + load(52)] = load(53); g_bd_n[b * 48 + load(52)] = load(54); }
    if (op == 62) { let c: i64 = crate_find(load(51), load(52), load(53)); for (let mut s: i64 = 0; s < 16; s += 1) { g_cr_id[c * 16 + s] = load(54) + s; g_cr_n[c * 16 + s] = load(55); } crate_changed(c); tracen(c); }
    if (op == 63) { let mut n: i64 = 0; for (let mut f: i64 = 0; f < NF; f += 1) { if (g_f_k[f] != 0 && (g_f_k[f] != FK_KILN || g_f_t[f] != 0 || g_f_a[f] != 0)) { n += 1; } } let m: i64 = thing_near(g_px >> 8, g_pz >> 8, 200, K_LIT); for (let mut i: i64 = 0; i < m; i += 1) { st_where(thing_nth(i)); if (st_find(ST_F, ST_N, st_hx, st_hy, st_hz) < 0) { n += 1; } } tracen(n); }      // (those of the land and those in hand; a kiln that waits for the save with nothing in it is none)
    if (op == 64) { let mut n: i64 = 0; for (let mut i: i64 = 0; i < NSLOT; i += 1) { n += g_inv_n[i]; } tracen(n); }
    if (op == 65) { for (let mut i: i64 = 0; i < NSLOT; i += 1) { g_inv_n[i] = 0; g_inv_id[i] = 0; } }
    if (op == 66) { tracen(lk_qn); tracen(falls_busy()); }
    if (op == 67) { let keep: i64 = g_world; g_world = load(51); let mut r: i64 = 0 - 1; for (let mut i: i64 = 0; i < NREC; i += 1) { if (rec(i, 0) == B_KEG) { r = i; } } g_mk_grp = REC_GRP[r]; build_order(); let mut seen: i64 = 0; for (let mut i: i64 = 0; i < g_norder; i += 1) { if (g_order[i] == r) { seen = 1; } } tracen(seen); g_stn = load(52); tracen(make_one(r) ? 1 : 0); g_world = keep; }
    if (op == 44) { fi_n = fi_n; tracen(fi_land_here()); }
}
`;

async function build() {
  const files = Carts.readParts(DIR);
  if (!files['main.ember'].includes('@on_tick\nfn tick() {')) throw new Error('no cart tick');
  files['main.ember'] = files['main.ember'].replace('@on_tick\nfn tick() {', 'fn cl_inner() {');
  files['zz_driver.ember'] = DRIVER + L.helpers(Object.values(files).join('\n'));
  files['main.ember'] += '\nimport "zz_driver.ember";\n';
  const b = Bundle.bundle({ files, entry: 'main.ember' });
  if (b.rows.length) throw new Error(b.rows.map((r) => r.path + ':' + r.line + ': ' + r.msg).join('\n'));
  return b.text;
}
let M;
class Game {
  constructor(text) { this.s = new L.Sess(M); this.s.start(text, 42); this.maxUnits = 0; this.units = 0; this.other = []; }
  cmd(op, a, b, c, d, e, f, g, h) {
    const s = this.s;
    s.cmd(op, a, b, c, d, e);
    if (f !== undefined) { s.setSlot(56, f); if (g !== undefined) s.setSlot(57, g); if (h !== undefined) s.setSlot(58, h); }
    const rc = M._ec_tick_ex(0, 0, 0, 0, 0);
    if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    this.units = M._ec_stat(1); if (this.units > this.maxUnits) this.maxUnits = this.units;
    const text = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()); M._ec_log_clear();
    const nums = [], other = [];
    for (const l of text.split('\n')) { if (!l) continue; if (/^-?\d+$/.test(l)) nums.push(+l); else other.push(l); }
    this.other = other;
    return nums;
  }
}
const NS = 8;
const STATE = (nums) => { const t = nums.slice(nums.length - NS); return { lit: t[0], bn: t[1], pn: t[2], blasts: t[3], hole: t[4], loot: t[5], kinds: t[6], heaps: t[7], pre: nums.slice(0, nums.length - NS) }; };

// ---- helpers over a game ----
const world = (text, seed) => { const g = new Game(text); g.cmd(1, seed === undefined ? 7 : seed); return g; };
const AX = 3000, AZ = 3000, AY = 20;                      // the arena: far from home; its floor is at y 20, the air above it from 21 to 50
const stand = (g, x, y, z) => { g._x = x; g._y = y; g._z = z; for (let i = 0; i < 2000; i++) { if (g.cmd(2, x, y, z)[0] >= 64) return i; } throw new Error('the land never got ready'); };
const get = (g, x, y, z) => g.cmd(4, x, y, z)[0];
const setb = (g, x, y, z, b) => { g.cmd(5, x, y, z, b); };
const box = (g, x0, y0, z0, x1, y1, z1, id, over) => g.cmd(6, x0, y0, z0, x1, y1, z1, id, over === undefined ? -1 : over)[0];
const give = (g, id, n) => g.cmd(12, id, n)[0];
const count = (g, id) => g.cmd(13, id)[0];
const tickN = (g, n) => { let r; while (n > 0) { const k = Math.min(n, 40); r = STATE(g.cmd(3, k)); n -= k; } return r; };
const state = (g) => STATE(g.cmd(10));
const heaps = (g) => { const r = g.cmd(11); const o = {}; for (let i = 0; i < 8; i++) if (r[i * 2]) o[r[i * 2]] = (o[r[i * 2]] || 0) + r[i * 2 + 1]; return o; };
const clearHeaps = (g) => { g.cmd(15); };
// a clean arena: air from y 21 to 50 over (2R+1)^2, a floor of slate (y 18 to 20)
function arena(g, R) {
  R = R || 12;
  stand(g, AX, 22, AZ);
  box(g, AX - R, 21, AZ - R, AX + R, 50, AZ + R, 0, -1);
  box(g, AX - R, 17, AZ - R, AX + R, 20, AZ + R, K.B_SLATE, -1);
  for (let i = 0; i < 40; i++) g.cmd(3, 1);
  clearHeaps(g);
}
const dumpBox = (g, cx, cy, cz, r) => { const o = []; for (let x = cx - r; x <= cx + r; x++) for (let y = cy - r; y <= cy + r; y++) for (let z = cz - r; z <= cz + r; z++) o.push(get(g, x, y, z)); return o; };

async function main() {
  M = await L.openModule(MODULE);
  const text = await build();
  console.log('cart text with the kegs: ' + text.length + ' bytes (limit 1,048,576)');
  check(text.length < 1048576, 'the bundle with the kegs is under the cart limit');
  if (process.env.PROBE) { probe(text); return; }
  testCraft(text);
  testHolds(text);
  testLoot(text);
  testCrates(text);
  testChain(text);
  testLighting(text);
  testHiss(text);
  testBlaze(text);
  testWalls(text);
  testHouse(text);
  testTower(text);
  testShock(text);
  testFlash(text);
  testSave(text);
  testCache(text);
  testWood(text);
  testPour(text);
  testPourTwo(text);
  testWorlds(text);
  console.log('cairnlight_kegs_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS (' + checks + ' checks)'));
  process.exit(fails ? 1 : 0);
}


const Y = AY + 1;                                          // the first cell above the floor
const keg = (g, x, y, z) => setb(g, x, y, z, K.B_KEG);
const blast = (g, x, y, z) => { const r = g.cmd(8, x, y, z); return { changed: r[0], st: STATE(r.slice(1)), units: g.units }; };
const diffKinds = (a, b) => { const d = {}; for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) d[a[i]] = (d[a[i]] || 0) + 1; return d; };
const bundleTotals = (g) => {
  const r = g.cmd(18); const t = {};
  for (let b = 0; b < K.NBD; b++) { const base = b * 97; if (!r[base]) continue; for (let s = 0; s < 48; s++) { const id = r[base + 1 + s * 2], n = r[base + 2 + s * 2]; if (n > 0) t[id] = (t[id] || 0) + n; } }
  return t;
};
const crateOf = (g, c) => { const r = g.cmd(19, c); const o = { on: r[0], items: {} }; for (let s = 0; s < 16; s++) { const id = r[1 + s * 2], n = r[2 + s * 2]; if (n > 0) o.items[id] = (o.items[id] || 0) + n; } return o; };
const sumObj = (o) => Object.values(o).reduce((a, b) => a + b, 0);

// the recipe: 3 BOARDS + 2 RESIN + 1 EMBERSTONE at a workstone
function testCraft(text) {
  const g = world(text);
  give(g, K.B_BOARDS, 3); give(g, K.I_RESIN, 2);
  check(g.cmd(14, 3, 36)[0] === 0 && count(g, K.B_KEG) === 0, 'a keg needs its emberstone');
  give(g, K.B_STONE, 1);
  check(g.cmd(14, 1, 36)[0] === 0, 'a keg is made at a workstone, not by hand');
  check(g.cmd(14, 3, 36)[0] === 1 && count(g, K.B_KEG) === 1 && count(g, K.B_BOARDS) === 0 && count(g, K.I_RESIN) === 0 && count(g, K.B_STONE) === 0, 'at the workstone 3 boards, 2 resin and an emberstone make a keg');
  check(K.B_KEG === 110 && K.B_BLAZE === 111, 'the numbers of the keg and the blaze are the plan\'s 110 and 111');
}

// what holds and what breaks
const SOFT = ['B_TURF', 'B_LOAM', 'B_SAND', 'B_SLATE', 'B_WOOD', 'B_LEAF', 'B_STONE', 'B_BOARDS', 'B_WORKSTONE', 'B_HEARTH', 'B_REEDS', 'B_CURTAIN', 'B_BEDROLL', 'B_LADDER', 'B_STAIRS', 'B_DOOR', 'B_GLASS', 'B_MUD', 'B_SNOW', 'B_ICE', 'B_RLEAF', 'B_ROAD', 'B_ASH', 'B_CRUST', 'B_THATCH', 'B_PLASTER', 'B_ROOF', 'B_WIN_DARK', 'B_LAMP', 'B_SLUICE'];
const HARD = ['B_CAIRN', 'B_BRICKS', 'B_SLATEBRICK', 'B_CLINKER', 'B_KEEL', 'B_GLAZED', 'B_WAYSTONE', 'B_FIRE'];
function ringCells() {         // cells round the origin with 2 <= d2 <= 5, nearest first (none touches the keg: a wall against it would tamp the hole)
  const o = [];
  for (let dx = -2; dx <= 2; dx++) for (let dy = -2; dy <= 2; dy++) for (let dz = -2; dz <= 2; dz++) { const d2 = dx * dx + dy * dy + dz * dz; if (d2 >= 2 && d2 <= 5) o.push([d2, dx, dy, dz]); }
  return o.sort((a, b) => a[0] - b[0] || a[1] - b[1] || a[2] - b[2] || a[3] - b[3]);
}
function testHolds(text) {
  const g = world(text);
  arena(g, 10);
  const cy = Y + 4, ring = ringCells();
  const kinds = SOFT.concat(HARD).map((n) => K[n]);
  check(kinds.every((k) => k > 0) && ring.length >= kinds.length, 'the table of kinds is whole (' + kinds.length + ' kinds, ' + ring.length + ' cells)');
  // hard kinds on the far cells of the ring, soft ones on the near cells: every kind once
  const place = [];
  HARD.forEach((n, i) => place.push([ring[ring.length - 1 - i], K[n]]));
  SOFT.forEach((n, i) => place.push([ring[i], K[n]]));
  for (const [c, id] of place) setb(g, AX + c[1], cy + c[2], AZ + c[3], id);
  keg(g, AX, cy, AZ);
  const r = blast(g, AX, cy, AZ);
  let soft = 0, hard = 0;
  for (const [c, id] of place) { const v = get(g, AX + c[1], cy + c[2], AZ + c[3]); if (HARD.some((n) => K[n] === id)) hard += v === id ? 1 : 0; else soft += v === 0 ? 1 : 0; }
  check(soft === SOFT.length, 'every soft kind in the hole breaks (' + soft + ' of ' + SOFT.length + ')');
  check(hard === HARD.length, 'cairnstone, bricks, slate brick, clinker, keel, glazed lamp, waystone and a fire hold: none breaks (' + hard + ' of ' + HARD.length + ')');
  check(get(g, AX, cy, AZ) === 0 && r.changed >= SOFT.length, 'the keg itself is gone and the call returned how many cells changed (' + r.changed + ')');
  check(r.st.kinds >= 20 && r.st.kinds <= SOFT.length, 'one call for each soft kind that is there, and only those (' + r.st.kinds + ' kinds)');
  // (170,000 since the loot of every kind is put somewhere, not only that of the eight most frequent kinds: about 9,000 units for the 22 kinds more of this hole)
  check(r.units < 170000, 'a blast with ' + r.st.kinds + ' kinds, a lamp among them (its light has to be taken away), costs under 170,000 units (' + r.units + ')');
  // control: a keg that does not look at the kinds first would call for all 128: the cost shows what one call per kind there is would be
  control(r.st.kinds < 100, 'the blast does not call once for every one of 128 kinds');
}

// loot: half of what each call changed, as heaps of at most 8 kinds, the most frequent first
function testLoot(text) {
  const g = world(text);
  arena(g, 10);
  const cy = Y + 4;
  const mix = [K.B_TURF, K.B_LOAM, K.B_ICE, K.B_SLATE, K.B_WOOD, K.B_LEAF, K.B_BOARDS, K.B_STONE, K.B_MUD, K.B_SNOW, K.B_REEDS];
  // 11 kinds in layers of different thickness so that their counts are all different
  let y = cy - 3; const heights = [1, 1, 1, 1, 1, 1, 1];
  for (let z = -4; z <= 4; z++) for (let x = -4; x <= 4; x++) for (let yy = -4; yy <= 4; yy++) { const id = mix[(Math.abs(x * 7 + yy * 3 + z * 5)) % mix.length]; setb(g, AX + x, cy + yy, AZ + z, id); }
  keg(g, AX, cy, AZ);
  const before = dumpBox(g, AX, cy, AZ, 4);
  const r = blast(g, AX, cy, AZ);
  const after = dumpBox(g, AX, cy, AZ, 4);
  const gone = diffKinds(before, after);
  const dropOf = (k) => (k === K.B_TURF ? K.B_LOAM : k);
  const want = {};
  for (const k of Object.keys(gone)) { if (+k === K.B_KEG || +k === 0) continue; const d = dropOf(+k); want[d] = (want[d] || 0) + Math.floor(gone[k] / 2); }
  const wantTop = Object.entries(want).filter(([, n]) => n > 0).sort((a, b) => b[1] - a[1]).slice(0, 8);
  const got = heaps(g);
  if (process.env.DBG) console.log('gone', JSON.stringify(gone), 'ids', JSON.stringify(Object.fromEntries(['B_TURF','B_LOAM','B_SAND','B_SLATE','B_WOOD','B_LEAF','B_BOARDS','B_STONE','B_MUD','B_SNOW','B_REEDS'].map((n)=>[n,K[n]]))), 'changed', r.changed);
  check(Object.keys(got).length <= 8, 'at most eight kinds lie as heaps (' + Object.keys(got).length + ')');
  check(wantTop.every(([id, n]) => got[id] === Math.min(50, n)) && Object.keys(got).length === wantTop.length, 'the loot is half of what each call changed, the most frequent kinds first: ' + JSON.stringify(got) + ' = ' + JSON.stringify(wantTop));
  check(Object.keys(want).filter((k) => want[k] > 0).length > 8, 'the test had more than eight kinds to choose from (' + Object.keys(want).length + ')');
  check(r.changed === Object.entries(gone).filter(([k]) => +k !== K.B_KEG).reduce((a, [, n]) => a + n, 0), 'the number a blast returns is the number of cells that changed (' + r.changed + ')');
}

// crates and kilns in the hole give back what they held as a bundle
function testCrates(text) {
  const g = world(text);
  arena(g, 10);
  const cy = Y + 4;
  const put = (x, y, z) => { setb(g, x, y, z, K.B_CRATE); };
  put(AX + 1, cy, AZ); put(AX - 2, cy + 1, AZ);
  const c1 = g.cmd(17, AX + 1, cy, AZ, 0, K.B_WOOD, 30)[1]; g.cmd(17, AX + 1, cy, AZ, 1, K.I_RESIN, 5); g.cmd(17, AX + 1, cy, AZ, 2, K.B_STONE, 2);
  const c2 = g.cmd(17, AX - 2, cy + 1, AZ, 0, K.B_BOARDS, 7)[1];
  setb(g, AX, cy, AZ + 2, K.B_KILN);
  g.cmd(28, K.FK_KILN, AX, cy, AZ + 2, 99999999);                  // FK_KILN with a job of 4 bricks
  g.cmd(37, AX, cy, AZ + 2, K.B_BRICKS, 4);
  const owned = { [K.B_WOOD]: 30, [K.I_RESIN]: 5, [K.B_STONE]: 2, [K.B_BOARDS]: 7, [K.B_BRICKS]: 4 };
  keg(g, AX, cy, AZ);
  blast(g, AX, cy, AZ);
  check(get(g, AX + 1, cy, AZ) === 0 && get(g, AX - 2, cy + 1, AZ) === 0, 'both crates broke');
  check(sumObj(crateOf(g, c1).items) === 0 && sumObj(crateOf(g, c2).items) === 0, 'the list of crates holds nothing of them any more');
  const b = bundleTotals(g), h = heaps(g);
  const tot = {}; for (const k of Object.keys(owned)) tot[k] = (b[k] || 0);
  check(Object.keys(owned).every((k) => tot[k] === owned[k]), 'what the crates and the kiln held lies in a bundle: ' + JSON.stringify(b) + ' (owned ' + JSON.stringify(owned) + ')');
  // nothing is deleted: a crate that cannot be saved (all four bundles full) stays whole, and so does what it holds
  const g2 = world(text);
  arena(g2, 10);
  setb(g2, AX + 1, cy, AZ, K.B_CRATE);
  const c3 = g2.cmd(17, AX + 1, cy, AZ, 0, K.B_WOOD, 30)[1];
  setb(g2, AX - 2, cy, AZ, K.B_LOAM);
  g2.cmd(38);
  keg(g2, AX, cy, AZ);
  blast(g2, AX, cy, AZ);
  const cr = crateOf(g2, c3);
  check(get(g2, AX + 1, cy, AZ) === K.B_CRATE && cr.on === 1 && cr.items[K.B_WOOD] === 30, 'with no room for what it holds a crate is spared: the block stands and its 30 wood are in it');
  check(get(g2, AX - 2, cy, AZ) === 0, 'and the rest of the hole is made');
  // an unlisted crate (a cache of the rule) is just a block
  const g3 = world(text);
  arena(g3, 10);
  setb(g3, AX + 1, cy, AZ, K.B_CRATE); keg(g3, AX, cy, AZ); blast(g3, AX, cy, AZ);
  check(get(g3, AX + 1, cy, AZ) === K.B_CRATE && sumObj(bundleTotals(g3)) === 0, 'a crate of the land that nobody has opened (no list entry: what it holds is not given yet) is never blown away');
  check(get(g3, AX - 1, cy, AZ) === 0 && get(g3, AX, cy - 3, AZ) === 0, 'and the rest of the hole is made round it');
  testOwned(text);
}

// nothing owned is ever deleted, and nothing is doubled
function testOwned(text) {
  const cy = Y + 6;
  const owned = (g, lo) => { let n = 0; for (const o of [bundleTotals(g), heaps(g)]) for (const k of Object.keys(o)) if (+k >= lo) n += o[k]; return n; };
  // two full crates (32 stacks), room for 20 stacks in the bundles, a full satchel: the crates stay whole (before: both broke and four stacks were gone)
  {
    const g = world(text); arena(g, 10);
    setb(g, AX + 1, cy, AZ, K.B_CRATE); setb(g, AX - 1, cy, AZ, K.B_CRATE);
    g.cmd(17, AX + 1, cy, AZ, 0, 1, 1); g.cmd(17, AX - 1, cy, AZ, 0, 1, 1);
    const c1 = g.cmd(62, AX + 1, cy, AZ, 1000, 50)[0], c2 = g.cmd(62, AX - 1, cy, AZ, 2000, 50)[0];
    for (let b = 0; b < K.NBD; b++) g.cmd(60, b, -100000, 1, 0, b === 0 ? 28 : 48);
    g.cmd(65); for (let i = 0; i < 24; i++) give(g, 500 + i, 50);
    keg(g, AX, cy, AZ); blast(g, AX, cy, AZ);
    const all = owned(g, 1000) + sumObj(crateOf(g, c1).items) + sumObj(crateOf(g, c2).items);
    check(all === 1600, 'two full crates in one hole and room for only 20 of their 32 stacks: all 1,600 things are still there (' + all + ')');
    check(get(g, AX + 1, cy, AZ) === K.B_CRATE && get(g, AX - 1, cy, AZ) === K.B_CRATE, 'both crates stand: one that could be saved alone is not broken when the other cannot');
    // with room for all of it both break and everything lies in bundles
    const g2 = world(text); arena(g2, 10);
    setb(g2, AX + 1, cy, AZ, K.B_CRATE); setb(g2, AX - 1, cy, AZ, K.B_CRATE);
    g2.cmd(17, AX + 1, cy, AZ, 0, 1, 1); g2.cmd(17, AX - 1, cy, AZ, 0, 1, 1);
    g2.cmd(62, AX + 1, cy, AZ, 1000, 50); g2.cmd(62, AX - 1, cy, AZ, 2000, 50);
    for (let b = 0; b < 3; b++) g2.cmd(60, b, -100000, 1, 0, b === 0 ? 16 : 48);
    g2.cmd(65); for (let i = 0; i < 24; i++) give(g2, 500 + i, 50);
    keg(g2, AX, cy, AZ); blast(g2, AX, cy, AZ);
    const bt = bundleTotals(g2); let inB = 0; for (const k of Object.keys(bt)) if (+k >= 1000) inB += bt[k];
    check(get(g2, AX + 1, cy, AZ) === 0 && get(g2, AX - 1, cy, AZ) === 0 && inB === 1600, 'with room for all 32 stacks both crates break and all 1,600 things lie in bundles (' + inB + '), one of them a new one at the hole');
  }
  // a bundle beside the hole that takes only a part of a stack: the rest goes elsewhere, nothing is doubled (before: 190 emberstones became 220)
  {
    const g = world(text); arena(g, 10);
    setb(g, AX + 1, cy, AZ, K.B_CRATE);
    const c = g.cmd(17, AX + 1, cy, AZ, 0, K.B_STONE, 30)[1];
    for (let b = 0; b < 4; b++) { g.cmd(60, b, b === 0 ? AX : -100000, b === 0 ? cy : 1, b === 0 ? AZ + 1 : 0, 48); g.cmd(61, b, 0, K.B_STONE, 40); }
    g.cmd(61, 3, 47, 0, 0);
    keg(g, AX, cy, AZ); blast(g, AX, cy, AZ);
    const bt = bundleTotals(g), hp = heaps(g);
    const n = (bt[K.B_STONE] || 0) + (hp[K.B_STONE] || 0) + (crateOf(g, c).items[K.B_STONE] || 0);
    check(n === 190 && get(g, AX + 1, cy, AZ) === 0, 'a stack that a bundle takes only in part is not doubled: 190 emberstones before and after (' + n + ')');
  }
  // thirteen crates, eleven lamps and a kiln with a job in one hole (25 cells with a list entry): every entry is let go, the kiln's bricks are kept (before: the list of 24 forgot the kiln)
  {
    const g = world(text); arena(g, 10);
    let n = 0;
    for (let dx = -1; dx <= 1; dx++) for (let dz = -1; dz <= 1; dz++) for (let dy = -1; dy <= 1; dy++) {
      if (!dx && !dy && !dz) continue;
      if (n < 13) { setb(g, AX + dx, cy + dy, AZ + dz, K.B_CRATE); g.cmd(17, AX + dx, cy + dy, AZ + dz, 0, K.B_WOOD, 1); }
      else if (n < 24) { setb(g, AX + dx, cy + dy, AZ + dz, K.B_LAMP); g.cmd(28, K.FK_LAMP, AX + dx, cy + dy, AZ + dz, 0); }
      n++;
    }
    setb(g, AX + 2, cy, AZ, K.B_KILN); g.cmd(28, K.FK_KILN, AX + 2, cy, AZ, 99999999); g.cmd(37, AX + 2, cy, AZ, K.B_BRICKS, 4);
    const before = g.cmd(63)[0];
    keg(g, AX, cy, AZ); blast(g, AX, cy, AZ);
    const bt = bundleTotals(g);
    check(before === 12 && g.cmd(63)[0] === 0, 'all twelve lit things of the hole left the list (' + g.cmd(63)[0] + ' left)');
    check(get(g, AX + 2, cy, AZ) === 0 && bt[K.B_BRICKS] === 4 && bt[K.B_WOOD] === 13, 'the kiln broke and its four bricks lie in the bundle with the thirteen crates\' wood: ' + JSON.stringify(bt));
  }
}

// sand over the hole comes down, column by column, until none hangs in the air
function testPour(text) {
  const g = world(text); arena(g, 12);
  const cy = Y + 6;
  box(g, AX - 4, Y, AZ - 4, AX + 4, cy + 6, AZ + 4, K.B_SAND);
  keg(g, AX, cy, AZ);
  blast(g, AX, cy, AZ);
  const hanging = () => { let n = 0, sand = 0; for (let x = AX - 4; x <= AX + 4; x++) for (let z = AZ - 4; z <= AZ + 4; z++) for (let y = Y; y <= cy + 7; y++) { if (get(g, x, y, z) === K.B_SAND) { sand++; if (get(g, x, y - 1, z) === 0) n++; } } return { n, sand }; };
  let maxU = 0, t = 0, q = [29, 0];
  for (; t < 900; t++) { g.cmd(3, 1); maxU = Math.max(maxU, g.units); q = g.cmd(66); if (q[0] === 0 && q[1] === 0) break; }
  const h = hanging();
  check(h.n === 0 && h.sand === 930, 'a keg under four layers of sand: after ' + t + ' ticks no sand hangs over air and none is lost (' + h.n + ' hang, ' + h.sand + ' of 930 blocks of sand)');
  check(t < 900 && maxU < 30000, 'the sand has come to rest within 15 seconds and no tick of it cost 30,000 units (' + t + ' ticks, ' + maxU + ')');
  for (let x = AX - 1; x <= AX + 1; x++) { const col = []; for (let y = Y; y <= cy + 7; y++) col.push(get(g, x, y, AZ) === K.B_SAND ? 1 : 0); check(col.join('').replace(/0+$/, '').indexOf('0') < 0, 'the column at ' + (x - AX) + ' is whole from the floor up (' + col.join('') + ')'); }
}

// two kegs one over the other in sand, the lower one lit: the second hole cuts the same columns again, and neither hole leaves sand hanging (before: the second forgot the first's)
function testPourTwo(text) {
  const g = world(text); arena(g, 12);
  const cy = Y + 5;
  box(g, AX - 5, Y, AZ - 5, AX + 5, cy + 12, AZ + 5, K.B_SAND);
  keg(g, AX, cy, AZ); keg(g, AX, cy + 3, AZ);
  g.cmd(7, AX, cy, AZ);
  let t = 0, q = [1, 1], blasts = 0;
  for (; t < 2400; t++) { const st = STATE(g.cmd(3, 1)); blasts = st.blasts; q = g.cmd(66); if (blasts === 2 && q[0] === 0 && q[1] === 0) break; }
  let hang = 0, sand = 0;
  for (let x = AX - 5; x <= AX + 5; x++) for (let z = AZ - 5; z <= AZ + 5; z++) for (let y = Y; y <= cy + 13; y++) { if (get(g, x, y, z) === K.B_SAND) { sand++; if (get(g, x, y - 1, z) === 0) hang++; } }
  check(blasts === 2 && t < 2400, 'the keg above went off with the one below and the sand came to rest (' + blasts + ' blasts, ' + t + ' ticks)');
  check(hang === 0, 'after two holes in the same columns no sand hangs over air (' + hang + ' of ' + sand + ' blocks hang)');
}

// the keg belongs to the Long Land: the three old worlds have no pot and no keg on their make pages
function testWorlds(text) {
  const g = world(text);
  for (const w of [0, 1, 2, 3]) {
    g.cmd(65); give(g, K.B_BOARDS, 3); give(g, K.I_RESIN, 2); give(g, K.B_STONE, 1);
    const r = g.cmd(67, w, 14);
    if (w === 3) check(r[0] === 1 && r[1] === 1 && count(g, K.B_KEG) === 1, 'the Long Land\'s make page shows the keg and makes it');
    else check(r[0] === 0 && r[1] === 0 && count(g, K.B_STONE) === 1 && count(g, K.B_KEG) === 0, 'world ' + w + ' does not show the keg and does not make one: the emberstone stays (shown ' + r[0] + ', made ' + r[1] + ')');
  }
}

// kegs in reach go off 6 to 18 ticks later; a line of twelve and a clump of twelve
function testChain(text) {
  const g = world(text);
  arena(g, 16);
  const cy = Y;
  const xs = []; for (let i = 0; i < 12; i++) xs.push(AX - 12 + i * 2);
  for (const x of xs) keg(g, x, cy, AZ);
  g.cmd(7, xs[0], cy, AZ);
  let maxLit = 0, ticks = 0, maxU = 0, lowReady = 1e9, last = null;
  const firstGap = [];
  for (let t = 0; t < 700; t++) {
    const st = tickN(g, 1); ticks++;
    maxLit = Math.max(maxLit, st.lit); maxU = Math.max(maxU, g.units);
    if (t % 10 === 0) lowReady = Math.min(lowReady, g.cmd(2, AX, 22, AZ)[0]);
    if (last !== null && st.blasts !== last) firstGap.push(t);
    last = st.blasts;
    if (st.blasts === 12 && st.lit === 0) break;
  }
  const st = state(g);
  check(st.blasts === 12 && xs.every((x) => get(g, x, cy, AZ) === 0), 'a chain of twelve kegs, two blocks apart: all twelve went off (' + st.blasts + ' in ' + ticks + ' ticks)');
  const gaps = firstGap.slice(1).map((v, i) => v - firstGap[i]);
  check(gaps.length > 0 && gaps.every((v) => v >= 6 && v <= 18), 'each neighbour went off 6 to 18 ticks after the one before (gaps ' + gaps.join(',') + ')');
  check(maxLit <= 8, 'never more than eight are lit at once (' + maxLit + ')');
  check(maxU < 120000, 'no tick of the chain costs more than 120,000 units (' + maxU + ')');
  check(lowReady >= 64, 'the picture never lacks its near land during the chain (lowest ready ' + lowReady + ')');
  // a clump: all twelve in reach of each other, more than eight to light at once: the rest wait their turn
  const g2 = world(text);
  arena(g2, 10);
  const ks = []; for (let x = 0; x < 3; x++) for (let y = 0; y < 2; y++) for (let z = 0; z < 2; z++) ks.push([AX + x, Y + 2 + y, AZ + z]);
  for (const [x, y, z] of ks) setb(g2, x, y, z, K.B_KEG);
  g2.cmd(7, ks[0][0], ks[0][1], ks[0][2]);
  let pend = 0, ml = 0, mu = 0; let t2 = 0;
  for (; t2 < 600; t2++) { const s2 = tickN(g2, 1); pend = Math.max(pend, s2.pn); ml = Math.max(ml, s2.lit); mu = Math.max(mu, g2.units); if (s2.blasts === 12 && s2.lit === 0 && s2.pn === 0) break; }
  const s2 = state(g2);
  check(s2.blasts === 12 && ks.every(([x, y, z]) => get(g2, x, y, z) === 0), 'twelve kegs in a clump: all twelve went off (' + s2.blasts + ' in ' + t2 + ' ticks)');
  check(pend > 0 && ml <= 8, 'those that did not fit among the eight waited in the queue (up to ' + pend + ') and never more than eight were lit (' + ml + ')');
  check(mu < 120000, 'the clump: no tick over 120,000 units (' + mu + ')');
}

// lit by: the pot in the hands, a lit rushlight, a blaze, a pot set down, a cairnfire, another keg; at most eight
function testLighting(text) {
  const cy = Y;
  const fresh = () => { const g = world(text); arena(g, 14); return g; };
  let g = fresh();
  keg(g, AX, cy, AZ);
  let r = STATE(g.cmd(16, 0, K.B_KEG, AX, cy, AZ));
  check(r.lit === 0, 'with no pot in the hands the keg is not lit');
  r = STATE(g.cmd(16, 1, K.B_KEG, AX, cy, AZ));
  check(r.lit === 1, 'USE with the pot in the hands lights it');
  // a rushlight lit beside it
  g = fresh(); keg(g, AX + 4, cy, AZ); setb(g, AX + 5, cy, AZ, K.B_RUSH); g.cmd(28, K.FK_RUSH, AX + 5, cy, AZ, 99999999);
  tickN(g, 12);
  check(state(g).lit === 1 && get(g, AX + 4, cy, AZ) === K.B_KEG, 'a lit rushlight beside a keg lights it');
  g = fresh(); keg(g, AX - 4, cy, AZ); setb(g, AX - 5, cy, AZ, K.B_RUSH_OUT);
  tickN(g, 12);
  check(state(g).lit === 0, 'a rushlight that is out does not');
  g = fresh(); keg(g, AX, cy, AZ + 4); setb(g, AX, cy, AZ + 5, K.B_LEAF); g.cmd(9, AX, cy, AZ + 5);
  tickN(g, 35);
  check(state(g).lit === 1, 'a blaze beside a keg lights it at its next look');
  g = fresh(); keg(g, AX, cy, AZ - 4); setb(g, AX, cy, AZ - 5, K.B_POT); g.cmd(30, AX, cy, AZ - 5);
  tickN(g, 12);
  check(state(g).lit === 1, 'a pot that stands beside a keg lights it');
  g = fresh(); keg(g, AX - 8, cy, AZ + 8); keg(g, AX - 7, cy, AZ + 8);
  g.cmd(7, AX - 8, cy, AZ + 8);
  const l2 = tickN(g, 12).lit;
  check(l2 === 2, 'a lit keg lights the keg beside it (' + l2 + ' lit)');
  g = fresh(); keg(g, AX, cy, AZ); keg(g, AX + 2, cy, AZ);
  g.cmd(7, AX, cy, AZ); tickN(g, 30);
  check(state(g).lit === 1 && get(g, AX + 2, cy, AZ) === K.B_KEG, 'but a keg two blocks off is not lit by it');
  g = fresh();
  let ok = 0, refused = 0;
  for (let i = 0; i < 9; i++) { keg(g, AX - 12 + i * 3, cy, AZ - 10); const v = g.cmd(7, AX - 12 + i * 3, cy, AZ - 10)[0]; if (v) ok++; else refused++; }
  check(ok === 8 && refused === 1 && state(g).lit === 8, 'eight kegs are lit and the ninth is refused (' + ok + ' lit, ' + refused + ' refused)');
  g.cmd(41, K.B_KEG, AX - 12, cy, AZ - 10);
  check(state(g).lit === 7, 'a lit keg that is dug up is no longer lit');
  g = fresh();
  setb(g, AX + 1, cy, AZ, K.B_POT); g.cmd(30, AX + 1, cy, AZ);
  keg(g, AX, cy, AZ);
  check(STATE(g.cmd(42, K.B_KEG, AX, cy, AZ)).lit === 1, 'a keg placed against a flame is lit at once');
}

// the hiss: 180 ticks, then the blast
function testHiss(text) {
  const g = world(text);
  arena(g, 10);
  keg(g, AX, Y, AZ);
  g.cmd(7, AX, Y, AZ);
  tickN(g, 179);
  check(get(g, AX, Y, AZ) === K.B_KEG && state(g).blasts === 0, 'the keg still stands after 179 ticks');
  tickN(g, 1);
  check(state(g).blasts === 1 && get(g, AX, Y, AZ) === 0, 'and goes off at 180');
}

// the blaze
function testBlaze(text) {
  const g = world(text);
  arena(g, 14);
  const cy = Y;
  // a field of leaves, reeds, thatch and curtains with a stripe of water down the middle
  const mats = [K.B_LEAF, K.B_RLEAF, K.B_REEDS, K.B_THATCH, K.B_CURTAIN];
  for (let x = -12; x <= 12; x++) for (let z = -6; z <= 6; z++) setb(g, AX + x, cy, AZ + z, x === 0 ? K.B_WATER : mats[(x * 3 + z * 5 + 100) % 5]);
  const right = () => { let n = 0; for (let x = 1; x <= 12; x++) for (let z = -6; z <= 6; z++) if (get(g, AX + x, cy, AZ + z) !== 0) n++; return n; };
  const left = () => { let n = 0; for (let x = -12; x <= -1; x++) for (let z = -6; z <= 6; z++) if (get(g, AX + x, cy, AZ + z) !== 0) n++; return n; };
  const total = 12 * 13;
  check(g.cmd(9, AX - 12, cy, AZ)[0] === 1 && get(g, AX - 12, cy, AZ) === K.B_BLAZE, 'a leaf catches');
  check(g.cmd(9, AX + 1, cy, AZ + 20)[0] === 0, 'a place with nothing flammable does not');
  let maxN = 0, ticks = 0;
  for (let t = 0; t < 4000; t++) { const st = tickN(g, 1); maxN = Math.max(maxN, st.bn); ticks++; if (st.bn === 0 && t > 10) break; }
  check(maxN > 3, 'the fire spread (up to ' + maxN + ' blazes at once)');
  check(maxN <= 32, 'never more than 32 blazes (' + maxN + ')');
  check(left() < total * 0.2, 'the fire on the left burnt most of its side (' + left() + ' of ' + total + ' cells left)');
  check(right() === total && get(g, AX, cy, AZ) === K.B_WATER, 'it never crossed the water: the far side is whole (' + right() + ' of ' + total + ')');
  check(state(g).bn === 0 && ticks < 4000, 'a blaze burns out (' + ticks + ' ticks for the whole field)');
  // water puts out a blaze that burns beside it, at its first look (30 ticks); one that stands dry burns on
  const gw = world(text); arena(gw, 10);
  setb(gw, AX, cy, AZ, K.B_REEDS); setb(gw, AX + 1, cy, AZ, K.B_WATER); setb(gw, AX + 6, cy, AZ, K.B_REEDS);
  gw.cmd(9, AX, cy, AZ); gw.cmd(9, AX + 6, cy, AZ);
  tickN(gw, 29);
  check(get(gw, AX, cy, AZ) === K.B_BLAZE && get(gw, AX + 6, cy, AZ) === K.B_BLAZE, 'reeds beside water burn for their first 29 ticks');
  tickN(gw, 2);
  check(get(gw, AX, cy, AZ) === 0 && get(gw, AX + 6, cy, AZ) === K.B_BLAZE && state(gw).bn === 1, 'the water beside it puts the blaze out at its first look, the dry one burns on');
  // the age: 120 ticks
  const g2 = world(text); arena(g2, 10);
  setb(g2, AX, cy, AZ, K.B_LEAF); g2.cmd(9, AX, cy, AZ);
  tickN(g2, 119);
  check(get(g2, AX, cy, AZ) === K.B_BLAZE, 'a lone blaze still burns at 119 ticks');
  tickN(g2, 1);
  check(get(g2, AX, cy, AZ) === 0 && state(g2).bn === 0, 'and has burnt out at 120');
  // bare ground: a blaze on a block that cannot burn is refused; a cut blaze leaves the list
  setb(g2, AX + 3, cy, AZ, K.B_LOAM);
  check(g2.cmd(9, AX + 3, cy, AZ)[0] === 0, 'bare ground does not catch');
  setb(g2, AX + 5, cy, AZ, K.B_LEAF); g2.cmd(9, AX + 5, cy, AZ); setb(g2, AX + 5, cy, AZ, 0);
  check(tickN(g2, 2).bn === 0, 'a blaze that was dug away leaves the list');
  // the list of 32
  const g3 = world(text); arena(g3, 14);
  for (let x = -7; x <= 8; x++) for (let z = 0; z < 3; z++) setb(g3, AX + x, cy, AZ + z, K.B_LEAF);
  let started = 0;
  for (let x = -7; x <= 8; x++) for (let z = 0; z < 3; z++) started += g3.cmd(9, AX + x, cy, AZ + z)[0];
  check(started === 32 && state(g3).bn === 32, '48 leaves in a row: 32 catch and the rest wait (' + started + ')');
  // a keg beside a blaze goes off
  // weather: sleet snuffs it, in the dry it burns
  const w = g.cmd(39, K.LL_RIME); const rx = w[0], rz = w[1];
  check(rx > -99999, 'a Rime march was found for the weather test');
  const g4 = world(text);
  stand(g4, rx, 30, rz);
  let t0 = -1; for (let t = 43200; t < 43200 * 6; t += 600) { g4.cmd(29, t); if (g4.cmd(36)[0] === 1) { t0 = t; break; } }
  check(t0 > 0, 'a time of sleet in the Rime was found');
  if (t0 < 0) return;
  box(g4, rx - 3, 40, rz - 3, rx + 3, 40, rz + 3, 0, -1);
  setb(g4, rx, 40, rz, K.B_LEAF);
  g4.cmd(29, t0);
  check(g4.cmd(9, rx, 40, rz)[0] === 0, 'in sleet nothing catches');
  g4.cmd(29, 0);
  check(g4.cmd(9, rx, 40, rz)[0] === 1, 'in the dry the same leaf catches');
  g4.cmd(29, t0 - 1);
  tickN(g4, 1);
  check(get(g4, rx, 40, rz) === 0 && state(g4).bn === 0, 'and sleet puts a burning leaf out');
}

// the hole's size, tamping, and the Sands
function testWalls(text) {
  // the three things behind the wall, each in its own run: what the hole would reach, at 3 blocks from the keg (d2 9) with no wall
  const behind = (what, thick, gap) => {
    const g = world(text);
    arena(g, 10);
    const cy = Y;
    const kx = AX - gap;
    if (thick > 0) box(g, kx + 1 + gap, cy - 1, AZ - 4, kx + gap + thick, cy + 4, AZ + 4, K.B_BRICKS, -1);
    const bx = kx + 3 + gap + (thick > 0 ? 0 : 0);
    const px = thick > 0 ? kx + gap + thick + 1 : kx + 3;
    let c = -1;
    if (what === 'crate') { setb(g, px, cy, AZ, K.B_CRATE); c = g.cmd(17, px, cy, AZ, 0, K.B_WOOD, 9)[1]; } else setb(g, px, cy, AZ, what === 'lamp' ? K.B_LAMP : K.B_LOAM);
    keg(g, kx, cy, AZ);
    const wall = thick > 0 ? dumpBox(g, kx + 1 + gap, cy + 2, AZ, 3).filter((v) => v === K.B_BRICKS).length : 0;
    blast(g, kx, cy, AZ);
    const wall2 = thick > 0 ? dumpBox(g, kx + 1 + gap, cy + 2, AZ, 3).filter((v) => v === K.B_BRICKS).length : 0;
    return { v: get(g, px, cy, AZ), wall: wall === wall2, cr: c >= 0 ? crateOf(g, c) : null };
  };
  const res = {};
  for (const what of ['loam', 'lamp', 'crate']) res[what] = behind(what, 2, 0);
  check(res.loam.v === K.B_LOAM && res.lamp.v === K.B_LAMP && res.crate.v === K.B_CRATE && res.crate.cr.on === 1 && res.crate.cr.items[K.B_WOOD] === 9 && res.loam.wall, 'a wall of bricks two blocks thick, the keg against it: what stands behind it is whole (loam, lamp, a crate with its wood)');
  const free = {};
  for (const what of ['loam', 'lamp', 'crate']) free[what] = behind(what, 0, 0);
  control(free.loam.v === 0 && free.lamp.v === 0 && free.crate.v === 0, 'the same with no wall: all of it is gone');
  const w1 = behind('loam', 1, 0);
  control(w1.v === 0, 'a wall of one block, the keg against it, does not shield what is at its back (tamping moves the hole by one block only)');
  const far = behind('loam', 2, 1);
  check(far.v === K.B_LOAM && far.wall, 'a wall two blocks thick with a block of air before it shields as well');
  // the size of the hole: at most 123 cells (a ball of radius 3), the floor under the keg is part of it
  const g = world(text);
  arena(g, 10);
  const cy = Y;
  box(g, AX - 4, cy, AZ - 4, AX + 4, cy + 8, AZ + 4, K.B_LOAM, -1);
  keg(g, AX, cy + 4, AZ);
  const r = blast(g, AX, cy + 4, AZ);
  check(r.changed === 122, 'a keg in loam digs a ball of radius 3: 123 cells with its own (' + r.changed + ' and the keg)');
  check(get(g, AX, cy + 4 - 3, AZ) === 0 && get(g, AX, cy + 4 - 4, AZ) !== 0, 'three blocks down, not four');
}

function testHouse(text) {
  const bricksOf = (g, cy) => { const o = []; let i = 0; for (let x = -5; x <= 5; x++) for (let y = -2; y <= 6; y++) for (let z = -5; z <= 5; z++) { if (get(g, AX + x, cy + y, AZ + z) === K.B_BRICKS) o.push(i); i++; } return o.join(','); };
  const build = (id) => {
    const g = world(text);
    arena(g, 14);
    const cy = Y;
    // a house 9 x 5 x 9, hollow, with a floor and a roof
    box(g, AX - 4, cy - 1, AZ - 4, AX + 4, cy + 4, AZ + 4, id, -1);
    box(g, AX - 3, cy, AZ - 3, AX + 3, cy + 3, AZ + 3, 0, -1);
    return g;
  };
  const cy = Y;
  let seed = 12345; const rnd = (n) => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return (seed >> 8) % n; };
  const salvo = (g) => { let maxU = 0; for (let i = 0; i < 200; i++) { let x, z; do { x = AX + rnd(21) - 10; z = AZ + rnd(21) - 10; } while (Math.abs(x - AX) <= 5 && Math.abs(z - AZ) <= 5); const r = blast(g, x, cy + rnd(5), z); maxU = Math.max(maxU, r.units); clearHeaps(g); } return maxU; };
  const g = build(K.B_BRICKS);
  const before = bricksOf(g, cy), n0 = before.split(',').length;
  seed = 12345;
  const maxU = salvo(g);
  check(bricksOf(g, cy) === before, 'a house of bricks is untouched after 200 random blasts beside it (' + n0 + ' bricks in the same places)');
  check(maxU < 60000, 'no blast of the 200 cost 60,000 units (' + maxU + ')');
  const g2 = build(K.B_BOARDS);
  const w0 = dumpBox(g2, AX, cy + 1, AZ, 5).filter((v) => v === K.B_BOARDS).length;
  seed = 12345;
  salvo(g2);
  const w1 = dumpBox(g2, AX, cy + 1, AZ, 5).filter((v) => v === K.B_BOARDS).length;
  control(w1 < w0 * 0.5, 'the same blasts at a house of boards: only ' + w1 + ' of ' + w0 + ' boards are left');
}

// the buried tower of the Sands: two kegs open it
function testTower(text) {
  const run = (kegs) => {
    const g = world(text);
    arena(g, 12);
    const B = 26, S = B + 3;
    box(g, AX - 12, Y, AZ - 12, AX + 12, S, AZ + 12, K.B_SAND, -1);
    box(g, AX - 2, Y, AZ - 2, AX + 2, B - 1, AZ + 2, K.B_CAIRN, -1);
    const buried = () => { for (let y = B; y <= S + 2; y++) if (get(g, AX, y, AZ) !== 0) return true; return false; };
    check(buried(), 'the bowl of the tower is buried under three blocks of sand');
    if (kegs >= 1) { keg(g, AX, S + 1, AZ); g.cmd(7, AX, S + 1, AZ); tickN(g, 180); }
    if (kegs >= 2) { const top = (() => { for (let y = S + 2; y >= B; y--) if (get(g, AX, y, AZ) !== 0) return y; return B - 1; })(); keg(g, AX, top + 1, AZ); g.cmd(7, AX, top + 1, AZ); tickN(g, 180); }
    tickN(g, 80);                       // the sand that is left without support falls
    return { open: !buried(), bowl: get(g, AX, B, AZ), post: get(g, AX, B - 1, AZ), g };
  };
  const one = run(1);
  control(!one.open, 'one keg is not enough: the bowl is still under sand');
  const two = run(2);
  check(two.open && two.bowl === 0 && two.post === K.B_CAIRN, 'two kegs open the buried tower: the bowl is free to the sky and the tower stands');
  // AT THE JOIN: the Pale Sands' own tower made by the rule, with sand that runs back in, and the bot that plays the whole answer
}

// embers lost, the throw, creatures, the Rimers
function testShock(text) {
  const near = (dist, warm) => {
    const g = world(text);
    arena(g, 14);
    keg(g, AX, Y, AZ);
    g.cmd(20, warm || 600, AX + dist, Y, AZ);
    g.cmd(31);
    blast(g, AX, Y, AZ);
    const r = g.cmd(21);
    return { warm: r[0], kx: r[1], kz: r[2], ky: r[3], hurt: r[4] };
  };
  const d1 = near(1), d3 = near(3), d5 = near(4), d9 = near(9);
  check(600 - d1.warm === 3 * K.EMBER, 'a blast beside you takes three embers (' + (600 - d1.warm) + ' points)');
  check(600 - d3.warm === 2 * K.EMBER, 'three blocks away two embers (' + (600 - d3.warm) + ' points)');
  check(600 - d5.warm === 1 * K.EMBER, 'four blocks away one ember (' + (600 - d5.warm) + ' points)');
  check(d9.warm === 600 && d9.kx === 0 && d9.ky === 0, 'nine blocks away nothing');
  check(d3.kx > 0 && d3.ky > 0, 'and you are thrown away from it and up (' + d3.kx + ', ' + d3.ky + ')');
  // creatures
  const g = world(text);
  arena(g, 20);
  keg(g, AX, Y, AZ);
  g.cmd(20, 600, AX + 18, Y, AZ);
  g.cmd(31);
  const t = g.cmd(22, K.K_TOLL, AX + 2, Y, AZ)[0];             // a Toll (6 hearts) two blocks away
  const w = g.cmd(22, K.K_WING, AX - 2, Y, AZ)[0];             // a Gutterwing (1)
  const far = g.cmd(22, K.K_TOLL, AX - 12, Y, AZ)[0];
  const rimN = g.cmd(22, K.K_RIMER, AX + 14, Y, AZ + 6)[0];    // a Rimer 15 blocks away
  const rimF = g.cmd(22, K.K_RIMER, AX + 200, Y, AZ)[0];       // and one 200 blocks away
  blast(g, AX, Y, AZ);
  const ct = g.cmd(23, t), cw = g.cmd(23, w), cf = g.cmd(23, far);
  check(ct[0] === K.K_TOLL && ct[1] === 3, 'a Toll beside the keg lost 3 of its 6 (hp ' + ct[1] + ')');
  check(cw[0] === 0, 'a Gutterwing beside it is killed');
  check(cf[0] === K.K_TOLL && cf[1] === 6, 'a Toll twelve blocks away is not hurt');
  const rn = g.cmd(23, rimN), rf = g.cmd(23, rimF);
  check(rn[7] > 590, 'the noise runs for ten seconds (' + rn[7] + ' ticks left)');
  tickN(g, 5);
  const rn2 = g.cmd(23, rimN), rf2 = g.cmd(23, rimF);
  check(rn2[2] === 3 && rn2[3] > 150, 'a Rimer within 80 blocks runs away from the blast (state ' + rn2[2] + ', shove ' + rn2[3] + ')');
  check(rf2[2] !== 3, 'a Rimer 200 blocks away does not');
  tickN(g, 640);
  check(g.cmd(23, rimN)[7] === 0, 'after ten seconds the noise is over');
  // the Teeth: a second, weaker note half a second later
  const w4 = g.cmd(39, K.LL_TEETH);
  if (w4[0] > -99999) {
    const gt = world(text); stand(gt, w4[0], 40, w4[1]);
    check(gt.cmd(44)[0] === K.LL_TEETH, 'the test stands in the Teeth');
    keg(gt, w4[0] + 3, 41, w4[1]); box(gt, w4[0], 30, w4[1], w4[0], 30, w4[1], K.B_SLATE, -1);
    blast(gt, w4[0] + 3, 41, w4[1]);
    check(gt.cmd(40)[0] === 30, 'in the Teeth the echo is set half a second behind');
    const gm = world(text); stand(gm, 0, 40, 0);
    keg(gm, 3, 41, 0); blast(gm, 3, 41, 0);
    check(gm.cmd(40)[0] === 0, 'in the Meadows there is none');
  }
}

// the flash and the sound are the stub's and the engine's; here: the flash is asked for 13 ticks
function testFlash(text) {
  const g = world(text);
  arena(g, 10);
  keg(g, AX, Y, AZ);
  blast(g, AX, Y, AZ);
  check(g.cmd(40)[2] === 13, 'a blast asks for the flash for 13 ticks (3 growing, 10 falling)');
  tickN(g, 13);
  check(g.cmd(40)[2] === 0, 'and it is over after them');
}

// the save: lit kegs and blazes
function testSave(text) {
  const g = world(text);
  arena(g, 14);
  for (let i = 0; i < 3; i++) { keg(g, AX - 6 + i * 5, Y, AZ); g.cmd(7, AX - 6 + i * 5, Y, AZ); }
  tickN(g, 7);
  for (let i = 0; i < 5; i++) { setb(g, AX + i, Y, AZ + 8, K.B_LEAF); g.cmd(9, AX + i * 2, Y, AZ + 8); }
  for (let i = 0; i < 5; i++) { setb(g, AX + i * 2, Y, AZ + 8, K.B_LEAF); g.cmd(9, AX + i * 2, Y, AZ + 8); }
  tickN(g, 3);
  const dump = g.cmd(27);
  const n = g.cmd(24, 10)[0];
  check(n > 10 && n < 10 + 2 + 2 + 4 * 16, 'the section has its tag, length and counts (' + (n - 10) + ' words)');
  g.cmd(25);
  check(state(g).lit === 0 && state(g).bn === 0, 'a new world forgets them');
  const st = STATE(g.cmd(26, 10, n));
  check(JSON.stringify(g.cmd(27)) === JSON.stringify(dump) && st.lit === 3, 'the lists read back as they were saved (' + st.lit + ' kegs, ' + st.bn + ' blazes)');
  // a section that lies about its length is not trusted; a tag it does not know is skipped
  g.cmd(32, 11, 99999);
  const st2 = STATE(g.cmd(26, 10, n));
  check(st2.lit === 0 && st2.bn === 0, 'a section that is longer than the save is dropped whole');
  g.cmd(32, 10, 0x41424344); g.cmd(32, 11, 3); g.cmd(26, 10, n);
}

// the cache of the huts: two kegs in every second march
function testCache(text) {
  const g = world(text);
  let two = 0, none = 0, wrong = 0;
  for (let mx = -3; mx <= 3; mx++) for (let mz = -3; mz <= 3; mz++) {
    const r = g.cmd(43, mx, mz);
    const want = ((r[0] === undefined) ? 0 : 0);
    if (r[2] === 2) two++; else if (r[2] === 0) none++; else wrong++;
  }
  check(wrong === 0 && two > 10 && none > 10 && Math.abs(two - none) <= 2, 'the cache of a march holds two kegs in every second march (' + two + ' with, ' + none + ' without)');
}

// the Emberwood: the leaves round a bowl burn, the wood stays bare
function testWood(text) {
  const g = world(text);
  arena(g, 14);
  const cy = Y + 3;
  for (let i = 0; i < 40; i++) setb(g, AX - 3 + (i % 7), cy + (i % 3) - 1, AZ - 3 + Math.floor(i / 7), i % 2 ? K.B_RLEAF : K.B_LEAF);
  for (let y = Y; y < cy; y++) setb(g, AX, y, AZ, K.B_WOOD);
  const leaves = () => { let n = 0; for (let x = -3; x <= 3; x++) for (let z = -3; z <= 3; z++) for (let y = -2; y <= 2; y++) { const v = get(g, AX + x, cy + y, AZ + z); if (v === K.B_LEAF || v === K.B_RLEAF) n++; } return n; };
  const n0 = leaves();
  const r = g.cmd(34, AX, cy, AZ);
  check(n0 > 32 && r[0] === 32 && r[r.length - 7 - 0] !== undefined && state(g).bn === 32, 'lighting the bowl: the leaves near it catch, up to the 32 the list holds (' + r[0] + ' of ' + n0 + ')');
  for (let t = 0; t < 3000; t++) { if (tickN(g, 1).bn === 0) break; }
  check(leaves() <= n0 - 32 && get(g, AX, Y, AZ) === K.B_WOOD && get(g, AX, cy - 1, AZ) === K.B_WOOD, 'the leaves burnt and the wood stands bare (' + leaves() + ' leaves left)');
}

function probe(text) {
  const g = world(text); arena(g, 12);
  const cy = Y + 4;
  for (const [what, kind] of [['absent kind', K.B_ICE], ['air over absent', K.B_SNOW]]) { const r = g.cmd(45, AX, cy, AZ, 12, 0, kind); console.log(what, 'changed', r[0], 'units', g.units); }
  setb(g, AX + 1, cy, AZ, K.B_ICE);
  let r = g.cmd(45, AX, cy, AZ, 12, 0, K.B_ICE); console.log('one cell', 'changed', r[0], 'units', g.units);
  r = g.cmd(45, AX, cy, AZ, 12, 0, K.B_ICE); console.log('again nothing', 'changed', r[0], 'units', g.units);
  box(g, AX - 5, cy - 3, AZ - 5, AX + 5, cy + 3, AZ + 5, K.B_LOAM, -1); console.log('box units', g.units);
  r = g.cmd(45, AX, cy, AZ, 12, 0, K.B_LOAM); console.log('full loam', 'changed', r[0], 'units', g.units);
  r = g.cmd(3, 1); console.log('empty tick units', g.units);
  r = g.cmd(10); console.log('nothing', g.units);
  const g2 = world(text); arena(g2, 12);
  keg(g2, AX, Y, AZ); const b1 = blast(g2, AX, Y, AZ); console.log('keg on the slate floor: changed', b1.changed, 'units', b1.units, 'kinds', b1.st.kinds);
  keg(g2, AX + 6, Y, AZ); const b2 = blast(g2, AX + 6, Y, AZ); console.log('second', b2.changed, b2.units);
  { const g4 = world(text); arena(g4, 12); const r0 = g4.cmd(45, AX, Y, AZ, 12, 0, K.B_SLATE); console.log('direct ball over slate on the floor: changed', r0[0], 'units', g4.units); g4.cmd(3, 1); console.log('next tick', g4.units); g4.cmd(3, 1); console.log('next', g4.units);
    const r1 = g4.cmd(45, AX + 8, Y + 6, AZ, 12, K.B_LOAM, 0); console.log('ball of loam in the air: ', r1[0], g4.units); g4.cmd(3, 1); console.log('next', g4.units); }
  { const g5 = world(text); arena(g5, 12); g5.cmd(3,1); console.log('idle tick after arena', g5.units); g5.cmd(3,1); console.log('idle', g5.units); }
  for (const w of [5, 15, 17, 18, 19, 20, 21]) { g2.cmd(46, w, AX, Y, AZ); console.log('piece', w, g2.units); }
  setb(g2, AX - 3, Y + 5, AZ, K.B_LAMP); keg(g2, AX - 3, Y + 4, AZ);
  const b3 = blast(g2, AX - 3, Y + 4, AZ); console.log('with a lamp', b3.changed, b3.units);
}
main().catch((e) => { console.error(e); process.exit(1); });
