#!/usr/bin/env node
// cairnlight_orders_test.cjs <REPO> [module.js]
// THE LONG LAND, package ll-orders: loads (long_orders.ember), the board and the stages (long_board.ember, long_build.ember). The game's files are bundled in memory with a small driver (zz_driver.ember):
// the hooks are called the way the game calls them. ASCII only. Prints "cairnlight_orders_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const RS = require(path.join(__dirname, '..', '..', 'web', 'console', 'region_store.js'));
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] && !process.argv[3].startsWith('--') ? process.argv[3] : path.join(REPO, 'web', 'console', 'ember_console.js'));
const si = process.argv.indexOf('--sheets');
const SHEETS = si > 0 ? path.resolve(process.argv[si + 1]) : null;
const QUICK = process.argv.includes('--quick');
const Bundle = require(path.join(REPO, 'web', 'console', 'cart_bundle.js'));
const Carts = require(path.join(REPO, 'tools', 'bundle_carts.cjs'));
const DIR = path.join(REPO, 'console', 'carts', 'cairnlight');
let M, fails = 0, checks = 0;
const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const tick = () => new Promise((r) => setImmediate(r));

// the cart's constants (const NAME: i64 = N;)
const K = {};
for (const f of fs.readdirSync(DIR)) { if (f.endsWith('.ember')) for (const m of fs.readFileSync(path.join(DIR, f), 'utf8').matchAll(/const ([A-Z][A-Z0-9_]*): i64 = (-?\d+);/g)) K[m[1]] = +m[2]; }
const W = { COLD: 0, IDLE: 1, WALK: 2, DWELL: 3, LOST: 4, GIFT: 5 };
const DOWN = -8920;          // the pitch (1/16 of 1/4096 turn) that points at the middle of a Wick one block ahead


const DRIVER = `
global zt_buf: u8[65536]; global zt_n: i64 = 0;
fn zt_view() { view_setup(eye_x(), eye_y(), eye_z(), g_yaw16 >> 4, g_pitch16 >> 4, false); }
fn zt_dump() {
    tracen(ld_good); tracen(ld_state); tracen(ld_age); tracen(ld_msg); tracen(ld_made); tracen(ld_lost); tracen(ld_boomed);
    for (let mut i: i64 = 0; i < 8; i += 1) { tracen(ld_cnt[i]); }
    tracen(ld_coal); tracen(thing_near(g_px >> 8, g_pz >> 8, 40, LD_KIND));
}
global zz_noord: i64 = 0;
fn zt_ob() {
    tracen(ob_av); tracen(ob_pan); tracen(ob_tk_v); tracen(ob_tk_g); tracen(ob_filled); tracen(ob_board ? 1 : 0); tracen(ob_phase()); tracen(ob_av >= 0 ? ob_vload[ob_av] : 0 - 1);
    tracen(ob_av >= 0 ? ob_vstep[ob_av] : 0 - 1); tracen(ob_av >= 0 ? ob_vlink[ob_av] : 0 - 1); tracen(ob_av >= 0 ? ob_vblk[ob_av] : 0 - 1); tracen(ob_built); tracen(ob_taken); tracen(fw_stage());
    tracen(ob_og[0]); tracen(ob_og[1]); tracen(ob_og[2]); tracen(ob_od[0]); tracen(ob_od[1]); tracen(ob_od[2]);
    tracen(ob_known(ob_oi[0]) ? 1 : 0); tracen(ob_known(ob_oi[1]) ? 1 : 0); tracen(ob_known(ob_oi[2]) ? 1 : 0); tracen(fw_kind);
}
@on_tick
fn tick() {
    let op: i64 = load(50); if (op != 0) { save(50, 0); }
    if (op == 1) { g_ll_seed = load(52); ll_load_blocks(); ld_load(); lf_load(); lw_load(); lf_new(); lw_new(); ld_new(); ob_new(); tracen(vox_endless(load(51))); }
    if (op == 2) { g_px = load(51) * 256 + 128; g_py = load(52) * 256; g_pz = load(53) * 256 + 128; g_yaw16 = load(54); g_pitch16 = load(55); zt_view(); tracen(vox_ready()); }
    if (op == 3) { for (let mut i: i64 = 0; i < load(51); i += 1) { g_time += 1; g_play_t += 1; ll_tick(); } zt_dump(); }
    if (op == 4) { fi_sync(); fi_add(load(51), load(52)); fi_flags(); fi_gdirty = 1; }
    if (op == 6) { tracen(vox_get(load(51), load(52), load(53))); }
    if (op == 7) { g_time = load(51); }
    if (op == 8) { village_at(load(51), load(52)); tracen(g_vp_x); tracen(g_vp_y); tracen(g_vp_z); }
    if (op == 9) { vox_set(load(51), load(52), load(53), load(54)); }
    if (op == 60) { zt_dump(); }
    if (op == 95) { zz_noord = load(51); return; }
    if (op == 61) { if (zz_noord == 0) { ob_tk_v = 0; ob_tk_g = fi_land_here(); ob_filled = 0; } ld_dug(load(51), load(52), load(53), load(54)); zt_dump(); }
    if (op == 62) { march_kind(load(51), load(52)); fire_bowl(load(51), load(52)); g_px = g_fb_x * 256 + 128; g_pz = (g_fb_z - 3) * 256 + 128; g_py = (g_fb_y - LL_BOWL) * 256; fi_cmx = 1 << 40; fi_lc_x = 1 << 40; tracen(march_kind(load(51), load(52))); tracen(g_fb_x); tracen(g_fb_y); tracen(g_fb_z); }
    if (op == 63) { ld_good = load(51); ld_state = load(52); ld_age = 0; zt_dump(); }
    if (op == 64) { tracen(ld_act(load(51)) ? 1 : 0); zt_dump(); }
    if (op == 65) { tracen(ob_act(load(51), load(52), load(53), load(54)) ? 1 : 0); zt_ob(); }
    if (op == 66) { zt_ob(); }
    if (op == 67) { g_yaw16 = load(51); }
    if (op == 68) { tracen(thing_put(load(51), load(52), load(53), load(54), load(55), load(56), load(57), 0)); }
    if (op == 69) { tracen(thing_near(load(51), load(52), load(53), load(54))); for (let mut i: i64 = 0; i < thing_near(load(51), load(52), load(53), load(54)) && i < 8; i += 1) { let o: i64 = thing_nth(i); tracen(thing_get(o, 1)); tracen(thing_get(o, 2)); tracen(thing_get(o, 3)); tracen(thing_get(o, 4)); tracen(thing_get(o, 5)); tracen(thing_get(o, 6)); } }
    if (op == 70) { g_wet = load(51); g_ground = load(52); g_jumps += load(53); }
    if (op == 71) { g_sleet = load(51); }
    if (op == 72) { ob_open(); zt_ob(); }
    if (op == 73) { ob_cur = load(51); ob_pan = load(52); zt_ob(); }
    if (op == 74) { fi_ps = FP_EMPTY; }
    if (op == 75) { tracen(bd_count(load(51))); }
    if (op == 77) { tracen(ld_step(load(51), load(52), load(53), load(54), load(55), load(56))); }
    if (op == 78) { g_mode = M_PLAY; die(1); tracen(g_mode == M_DEAD ? 1 : 0); zt_dump(); }
    if (op == 79) { let a: u8[] = zt_buf[..]; zt_n = ob_save(a, 0); ob_new(); ld_new(); tracen(zt_n); }
    if (op == 80) { let a: u8[] = zt_buf[..]; ob_load_save(a, 0, zt_n); zt_dump(); zt_ob(); }
    if (op == 81) { fi_ps = FP_HAND; }
    if (op == 82) { ld_tick(); zt_dump(); }
    if (op == 83) { tracen(ll_busy() ? 1 : 0); }
    if (op == 84) { ob_ok = 0 - 1; ob_orders(); zt_ob(); }
    if (op == 85) { tracen(inv_count(B_STONE)); tracen(inv_count(I_BRONZE)); }
    if (op == 87) { tracen(ob_mast_view() ? 1 : 0); }
    if (op == 88) { tracen(ob_msg); tracen(ob_skipped); }
    if (op == 89) { ob_sync(); if (ob_av >= 0) { ob_vph[ob_av] = load(51); ob_vlink[ob_av] = load(52); ob_vload[ob_av] = load(53); ob_vstep[ob_av] = 0; ob_vblk[ob_av] = 0; } zt_ob(); }
    if (op == 90) { let a: u8[] = zt_buf[..]; zt_n = ob_save(a, 0); ob_new(); ld_new(); if (load(51) == 0) { ob_load_save(a, 0, zt_n); } tracen(zt_n); }
    if (op == 92) { bt_on = load(51) != 0; bt_id = load(52); tracen(ld_was_boat ? 1 : 0); }
    if (op == 93) { tracen(cart_load(load(51), load(52)) ? 1 : 0); tracen(thing_get(load(51), 6)); }
    if (op == 94) { tracen(thing_get(load(51), load(52))); }
    if (op == 76) { g_py = load(51) * 256; g_ground = 0; }
    if (op == 96) { ob_vver[ob_av] = load(51); tracen(ob_vver[ob_av]); }
    if (op == 97) { let n: i64 = load(51); for (let mut i: i64 = 0; i < n; i += 1) { ob_bt = 100; ob_build_tick(); } tracen(ob_vstep[ob_av]); }
    if (op == 98) { tracen(ob_vtok[ob_av]); tracen(fw_n); for (let mut i: i64 = 0; i < fw_n; i += 1) { tracen(fw_kd[i]); tracen(fw_ld[i]); tracen(fw_bx(i) >> 8); tracen(fw_bz(i) >> 8); tracen(cw_h[i]); } }
    if (op == 100) { tracen(ll_clear(load(51) * 256 + 128, (cw_ground(load(51), load(52), load(56)) * 256) + EYE, load(52) * 256 + 128, load(53) * 256 + 128, load(54) * 256 + 128, load(55) * 256 + 128) ? 1 : 0); }
    if (op == 101) { mh_use(ob_vsite[ob_av]); mh_cell(load(51), load(52)); tracen(mh_x); tracen(mh_z); tracen(ob_vsite[ob_av]); tracen(mh_r); }
    if (op == 102) { let a: u8[] = zt_buf[..]; ob_save(a, 0); put32(a, 1, 3 + ob_vn * 4); let e: i64 = 5 + ob_vn * 4; ob_new(); ob_load_save(a, 0, e); ob_sync(); tracen(ob_vver[ob_av]); tracen(ob_vstep[ob_av]); tracen(ob_vph[ob_av]); }
    if (op == 103) { let l: i64 = road_at(load(51), load(52), load(53), load(54)); tracen(l); tracen(g_rd_x); tracen(g_rd_z); }
    if (op == 105) { ob_sync(); ob_vload[ob_av] = load(51); ob_tk_v = ob_av; ob_tk_g = load(52); ob_fx = ob_bx + 1; ob_fz = ob_bz - 3; ob_filled = 1; ob_pan = 2; ob_choose(0); zt_ob(); }
    if (op == 106) { tracen(cw_there(ob_vph[ob_av]) ? 1 : 0); tracen(ob_skipped); }
    if (op == 108) { let y: i64 = cw_ground(load(51), load(52), 24) - 1; tracen(vox_get(load(51), y, load(52)) == B_LAMP && vox_get(load(51), y - 1, load(52)) == B_WOOD && vox_get(load(51), y - 2, load(52)) == B_WOOD ? 1 : 0); }
    if (op == 109) { for (let mut s: i64 = 0; s < 3; s += 1) { let i: i64 = ob_oi[s]; tracen(ob_og[s]); tracen(ob_next(i) ? 1 : 0); tracen(ob_known(i) ? 1 : 0); tracen(ob_next(i) && river_between(fw_mx, fw_mz, ft_mx[i], ft_mz[i]) ? 1 : 0); } }
    if (op == 111) { let mut p: i64[6]; let mut c: i64 = 0; let mut w: i64 = 0; for (let mut i: i64 = 0; i < fw_n; i += 1) { p[i] = fw_st[i]; } for (let mut n: i64 = 0; n < load(51); n += 1) { g_time += 1; g_play_t += 1; ll_tick(); for (let mut i: i64 = 0; i < fw_n; i += 1) { if (fw_st[i] != p[i] && fw_kd[i] < CW_JOBS) { c += 1; } p[i] = fw_st[i]; if (fw_ld[i] != 0) { w = 1; } } } tracen(c); tracen(w); }
    if (op == 115) { let q: i64 = item_free(); g_it_id[q] = B_LOAM; g_it_n[q] = 7; g_it_x[q] = load(51) * 256 + 128; g_it_y[q] = load(52) * 256 + 20; g_it_z[q] = load(53) * 256 + 128; tracen(q); }
    if (op == 116) { let q: i64 = load(51); tracen(g_it_id[q]); tracen(g_it_n[q]); tracen(g_it_x[q] >> 8); tracen(g_it_y[q] >> 8); tracen(g_it_z[q] >> 8); }
    if (op == 117) { let n: i64 = thing_near(load(51), load(52), load(53), BT_KIND); if (n > 0) { thing_del(thing_nth(0)); } tracen(n); }
    if (op == 118) { let i: i64 = ob_vi(load(51), load(52)); village_at(load(51), load(52)); tracen(cw_known(i) ? 1 : 0); tracen(cw_vx[i] == g_vp_x && cw_vz[i] == g_vp_z ? 1 : 0); }
    if (op == 112) { let mut b: i64 = 0 - 1; for (let mut i: i64 = 0; i < fw_n; i += 1) { if (cw_h[i] > 700) { b = i; } } if (b >= 0) { fw_st[b] = W_LOST; } tracen(b); }
    if (op == 113) { tracen(fw_by(load(51)) - fw_vy * 256); }
    if (op == 114) { ob_choose(load(51)); tracen(ob_drawing(ob_av, 1)); }
    if (op == 110) { bt_on = true; bt_id = load(51); let n: i64 = load(53); for (let mut i: i64 = 0; i < n; i += 1) { bt_sp = load(52); ld_boats_tick(); } bt_on = false; ld_was_boat = false; tracen(thing_get(load(51), 5)); }
}
`;
async function build(extra, patch) {
  const files = Carts.readParts(DIR);
  if (patch) for (const [f, a, b] of patch) { if (!files[f] || !files[f].includes(a)) throw new Error('control: ' + f + ' has no "' + a + '"'); files[f] = files[f].replace(a, b); }          // (a control breaks one line of the game)
  if (!files['main.ember'].includes('@on_tick\nfn tick() {')) throw new Error('no cart tick');
  files['main.ember'] = files['main.ember'].replace('@on_tick\nfn tick() {', 'fn cl_inner() {');
  files['state.ember'] = files['state.ember'].replace(/global g_world: i64 = \d;/, 'global g_world: i64 = 3;');
  files['zz_driver.ember'] = extra ? extra(DRIVER) : DRIVER;
  files['main.ember'] += '\nimport "zz_driver.ember";\n';
  const b = Bundle.bundle({ files, entry: 'main.ember' });
  if (b.rows.length) throw new Error(b.rows.map((r) => r.path + ':' + r.line + ': ' + r.msg).join('\n'));
  return b.text;
}
class Game {
  constructor(text) { Game.now = this; this.s = new L.Sess(M); this.s.start(text, 42); this.units = 0; this.maxUnits = 0; }
  cmd(op, a, b, c, d, e, f, h) {
    if (Game.now !== this) throw new Error('another game was loaded over this one (the module holds one)');
    const s = this.s; s.cmd(op, a, b, c, d, e);
    if (f !== undefined) s.setSlot(56, f); if (h !== undefined) s.setSlot(57, h);
    const rc = M._ec_tick_ex(0, 0, 0, 0, 0);
    if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    this.units = M._ec_stat(1); if (this.units > this.maxUnits) this.maxUnits = this.units;
    const text = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()); M._ec_log_clear();
    const nums = [];
    for (const l of text.split('\n')) { if (l && /^-?\d+$/.test(l)) nums.push(+l); }
    return nums;
  }
  run(n) { let r; while (n > 0) { const k = Math.min(n, 25); r = this.cmd(3, k); n -= k; } return this.ld(r); }
  ld(r) { return { good: r[0], state: r[1], age: r[2], msg: r[3], made: r[4], lost: r[5], boomed: r[6], cnt: r.slice(7, 15), coal: r[15], near: r[16] }; }
  ob(r) { return { av: r[0], pan: r[1], tkv: r[2], tkg: r[3], filled: r[4], board: r[5], phase: r[6], loads: r[7], step: r[8], link: r[9], blk: r[10], built: r[11], taken: r[12], stage: r[13], og: r.slice(14, 17), od: r.slice(17, 20), kn: r.slice(20, 23), kind: r[23] }; }
  ready(x, y, z, yaw, pitch) { for (let i = 0; i < 1500; i++) { const r = this.cmd(2, x, y, z, yaw || 0, pitch || 0); if (r[0] >= 64) return i; } throw new Error('the land never got ready'); }
  get(x, y, z) { return this.cmd(6, x, y, z)[0]; }
}
async function village(opts) {
  opts = opts || {};
  const g = new Game(await build(opts.extra, opts.patch));
  g.cmd(1, opts.seed || 7, opts.land || 0);
  g.mx = opts.mx || 0; g.mz = opts.mz || 0; const v = g.cmd(8, g.mx, g.mz); g.vx = v[0]; g.vy = v[1]; g.vz = v[2];
  g.ready(g.vx, g.vy, g.vz - 22);
  g.run(30);
  return g;
}

const GOODS = [ // good, land, [block, count]...
  { g: 0, land: 0, b: 1, n: 8, name: 'grain' }, { g: 1, land: 1, b: 6, n: 8, name: 'logs' }, { g: 2, land: 2, b: 19, n: 12, name: 'reeds' }, { g: 3, land: 3, b: 43, n: 8, name: 'iron' },
  { g: 4, land: 4, b: 42, n: 4, name: 'ice' }, { g: 5, land: 5, b: 4, n: 12, name: 'glass sand' }, { g: 6, land: 6, b: 102, n: 8, name: 'salt' }, { g: 7, land: 7, b: 99, n: 8, name: 'powder' } ];
async function partLoads() {
  section('part 1: the loads');
  const g = await village();
  const lands = {};
  for (let mx = -4; mx <= 4; mx++) for (let mz = -4; mz <= 4; mz++) { const r = g.cmd(62, mx, mz); if (!(r[0] in lands)) lands[r[0]] = [mx, mz]; }
  check(Object.keys(lands).length === 8, 'all eight lands are found near home: ' + Object.keys(lands).join(','));
  g.cmd(74);                                    // the pot is set down: both arms are free
  // ---- every good can be got by its work in its own land, and by no other ----
  for (const G of GOODS) {
    const [mx, mz] = lands[G.land]; g.cmd(62, mx, mz);
    let r = g.ld(g.cmd(63, -1, 0));
    for (let i = 0; i < G.n - 1; i++) r = g.ld(g.cmd(61, G.b, 0, 0, 0));
    check(r.good === -1 && r.cnt[G.g] === G.n - 1, G.name + ': ' + (G.n - 1) + ' of ' + G.n + ' worked, nothing in the arms yet');
    if (G.g === 7) { r = g.ld(g.cmd(61, 99, 0, 0, 0)); check(r.good === -1, 'powder: 8 ash alone make nothing (it needs a blaze put out too)'); r = g.ld(g.cmd(61, 111, 0, 0, 0)); }
    else r = g.ld(g.cmd(61, G.b, 0, 0, 0));
    check(r.good === G.g && r.state === 4095 && r.made >= 1, G.name + ': the work is done, a whole load is in the arms (good ' + r.good + ', state ' + r.state + ')');
    g.cmd(63, -1, 0);
  }
  // control: with no order taken (or one for another good) the same work makes nothing, so a bridge of reeds is nobody's load
  { const [mx, mz] = lands[2]; g.cmd(62, mx, mz); g.cmd(95, 1); let r;
    for (let i = 0; i < 14; i++) r = g.ld(g.cmd(61, 19, 0, 0, 0));
    control(r.good === -1 && r.cnt[2] === 0, 'reeds cut with no order taken make no load (' + r.cnt[2] + ' counted)'); g.cmd(95, 0); }
  // controls: the same block in a land that is not its own counts for nothing
  { const [mx, mz] = lands[1]; g.cmd(62, mx, mz); let r = g.ld(g.cmd(61, 1, 0, 0, 0)); const before = r.cnt[0]; r = g.ld(g.cmd(61, 1, 0, 0, 0));    // turf in the Emberwood
    control(r.cnt[0] === before && r.good === -1, 'turf cut in the Emberwood is not grain'); }
  // with the pot in the hands the load lies at the feet (both arms for one thing)
  { g.cmd(81); const [mx, mz] = lands[7]; const fb = g.cmd(62, mx, mz); g.ready(fb[1], fb[2] - 12, fb[3] - 3); g.run(5); g.cmd(63, -1, 0); let r;
    for (let i = 0; i < 8; i++) r = g.ld(g.cmd(61, 99, 0, 0, 0)); r = g.ld(g.cmd(61, 111, 0, 0, 0));
    check(r.good === -1 && r.near >= 1, 'with the pot in the hands the load is made at the feet (' + r.near + ' lying near)'); g.cmd(74); }
}
async function partWeak() {
  section('part 2: weakness, carrying, loss');
  const g = await village();
  g.cmd(74);
  const x = g.vx + 9, z = g.vz - 14, y = g.vy;
  g.ready(x, y, z - 2); g.run(5);
  for (let dx = -2; dx <= 3; dx++) for (let dz = -2; dz <= 2; dz++) { for (let dy = 0; dy <= 6; dy++) g.cmd(9, x + dx, y + dy, z + dz, 0); }
  const step = (G, st, age) => g.cmd(77, G, st, x, y, z, age === undefined ? 2 : age)[0];
  const S = 4000;
  // ---- each good has its own weakness and no other: a table of good by condition ----
  const cond = {
    dry: () => { g.cmd(7, 8000); g.cmd(71, 0); },
    water: () => { g.cmd(7, 36000); g.cmd(9, x, y, z, K.B_WATER); },
    sleet: () => { g.cmd(7, 36000); g.cmd(71, 1); },
    flame: () => { g.cmd(7, 36000); g.cmd(9, x + 1, y, z, K.B_FIRE); },
    night: () => { g.cmd(7, 36000); },
  };
  const undo = { water: () => { g.cmd(9, x, y, z, 0); g.cmd(7, 8000); }, flame: () => { g.cmd(9, x + 1, y, z, 0); g.cmd(7, 8000); }, sleet: () => { g.cmd(71, 0); g.cmd(7, 8000); }, night: () => g.cmd(7, 8000), dry: () => {} };
  const hits = {};
  for (const c of Object.keys(cond)) {
    cond[c]();
    for (let G = 0; G < 8; G++) hits[c + G] = step(G, S);
    undo[c]();
  }
  const own = { dry: [4], water: [0, 6], sleet: [0, 6], flame: [2, 7], night: [] };
  for (const c of Object.keys(cond)) {
    for (let G = 0; G < 8; G++) {
      const v = hits[c + G]; const should = own[c].includes(G);
      check(should ? v < S : v === S, 'good ' + G + ' in "' + c + '": ' + (should ? 'hurt' : 'unharmed') + ' (' + S + ' -> ' + v + ')');
    }
  }
  check(hits.flame2 === 0 && hits.flame7 === -1, 'a flame near: reeds are gone (0), powder goes off (-1)');
  check(hits.water6 < hits.water0, 'salt dissolves faster than grain spoils in water');
  control(hits.night4 === S && hits.dry4 < S, 'ice melts by day and not by night (the control that the night matters)');
  // ---- carrying ----
  g.cmd(7, 8000); g.cmd(70, 0, 1, 0);
  const sx = x - 1, sz = z;          // a load on the ground near the feet
  g.ready(sx, y, sz, 16384, 0); g.cmd(70, 0, 1, 0);
  let id = g.cmd(68, K.LD_KIND, sx + 1, y, sz, 3, 3000, 0)[0];
  let r = g.ld(g.cmd(60)); check(r.good === -1, 'nothing in the arms to begin with');
  let u = g.cmd(64, 0); r = g.ld(u.slice(1));
  check(u[0] === 1 && r.good === 3 && r.state === 3000, 'USE on a load near: it is in the arms, its state kept (good ' + r.good + ', state ' + r.state + ')');
  check(g.cmd(83)[0] === 1, 'both hands are full: ll_busy is true');
  u = g.cmd(64, 0); r = g.ld(u.slice(1));
  check(u[0] === 1 && r.good === -1 && r.near >= 1, 'USE again sets it down (' + r.near + ' lying near)');
  // never lost, never doubled: 200 picks and sets, at the end exactly one load exists
  { let total = 0; for (let i = 0; i < 200; i++) { u = g.cmd(64, 0); } r = g.ld(g.cmd(60)); const carried = r.good >= 0 ? 1 : 0; total = carried + r.near;
    check(total === 1, 'after 200 picks and sets there is exactly one load (carried ' + carried + ', lying ' + r.near + ')'); }
  if (g.ld(g.cmd(60)).good < 0) g.cmd(64, 0);
  // swimming: the load is let go
  g.cmd(70, 1, 0, 0); g.run(2); r = g.ld(g.cmd(60));
  check(r.good === -1, 'in water the load is let go (no swimming with it)'); g.cmd(70, 0, 1, 0);
  // iron halves the pace: the constant, 171 and half of it
  check(K.LD_SPEED === 171 && K.LD_SPEED / 2 < 100, 'the pace with a load is 2.5 blocks a second (171 of 1/4096 block a tick), iron half');
  // glass sand runs out on a bumpy way, nothing else does
  for (const G of [5, 3]) {
    g.cmd(63, G, 4095); g.cmd(70, 0, 1, 0); g.run(1);
    for (let i = 0; i < 12; i++) { g.cmd(70, 0, 1, 1); g.run(1); }
    r = g.ld(g.cmd(60));
    if (G === 5) check(r.good === -1 && r.lost >= 1, 'glass sand: twelve jumps and it has run out');
    else control(r.good === 3 && r.state === 4095, 'iron does not mind the jumps');
    if (G === 5) g.cmd(63, -1, 0);
  }
  // powder goes off on a fall of four blocks; the others do not
  for (const G of [7, 1]) {
    g.cmd(63, G, 4095); g.cmd(76, y + 5); g.cmd(70, 0, 0, 0); g.run(2); g.cmd(76, y); g.cmd(70, 0, 1, 0); g.run(2);
    r = g.ld(g.cmd(60));
    if (G === 7) check(r.boomed >= 1 && r.good === -1, 'powder: a fall of five blocks and it goes off (boomed ' + r.boomed + ')');
    else control(r.good === 1, 'logs do not mind a fall');
    g.cmd(63, -1, 0);
  }
  g.cmd(63, 7, 4095); g.cmd(76, y + 3); g.cmd(70, 0, 0, 0); g.run(2); g.cmd(76, y); g.cmd(70, 0, 1, 0); g.run(2);
  check(g.ld(g.cmd(60)).good === 7, 'powder: a fall of three blocks is nothing'); g.cmd(63, -1, 0);
  // a load that lies about spoils by its own weakness in the real tick: ice by day, not by night
  for (const [t, name] of [[8000, 'day'], [36000, 'night']]) {
    g.cmd(7, t); const o = g.cmd(68, K.LD_KIND, x + 2, y, z + 2, 4, 4000, 0)[0]; void o; g.run(200);
    const L = g.cmd(69, x + 2, z + 2, 0, K.LD_KIND); const st = L[4 + 1];
    if (name === 'day') check(st < 4000, 'ice that lies in the sun melts (' + st + ')'); else control(st === 4000, 'by night it does not melt');
    g.cmd(9, x + 2, y, z + 2, 0);
  }
  // death: the load is set down where you fell; and the save keeps the load in the arms
  g.cmd(63, 3, 2500); g.cmd(79); g.cmd(80); r = g.ld(g.cmd(60));
  check(r.good === 3 && r.state === 2500, 'the load in the arms is in the save: after a restart it is still there (good ' + r.good + ', state ' + r.state + ')');
  const dead = g.cmd(78); r = g.ld(dead.slice(1));
  check(dead[0] === 1 && r.good === -1 && r.near >= 1, 'on death the load is set down where one fell (' + r.near + ' lying)');
}

// ---- the drawings, from the text of long_build.ember (0 to 3, the older ones) and long_marks.ember (4 to 7, the landmarks) ----
const HOLLOW = 32;
function parseArr(name, file) { const m = fs.readFileSync(path.join(DIR, file || 'long_build.ember'), 'utf8').match(new RegExp('const ' + name + ': i64\\[\\d+\\] = \\[([^\\]]*)\\]')); return m[1].replace(/\/\/[^\n]*/g, '').split(',').map((t) => t.trim()).filter((t) => t).map((t) => t.startsWith('0 - ') ? -(+t.slice(4)) : (/^[A-Z][A-Z_0-9]*$/.test(t) ? K[t] : +t)); }
const BDS = []; { const src = fs.readFileSync(path.join(DIR, 'long_marks.ember'), 'utf8');          // the drawings are text: six numbers and a letter for each box, a small one for a hollow box
  for (let d = 0; d < 8; d++) { const m = src.match(new RegExp('if \\(d == ' + d + '\\) \\{\\s*bd_read\\(r"""([^"]*)"""')); BDS.push(m[1].trim().split(/\s+/).map((w) => /^-?\d+$/.test(w) ? +w : (w >= 'a' ? w.charCodeAt(0) - 97 + HOLLOW : w.charCodeAt(0) - 65))); if (BDS[d].length % 7) throw new Error('drawing ' + d + ' is not made of boxes'); } }
const BDLAND = parseArr('BD_LAND');
function drawing(d) { const a = BDS[d], boxes = []; for (let i = 0; i < a.length; i += 7) boxes.push(a.slice(i, i + 7)); return boxes; }
function cellsOf(d) { const out = []; for (const b of drawing(d)) for (let y = b[1]; y <= b[4]; y++) for (let z = b[2]; z <= b[5]; z++) for (let x = b[0]; x <= b[3]; x++) { if (b[6] >= HOLLOW && x !== b[0] && x !== b[3] && z !== b[2] && z !== b[5]) continue; out.push([x, y, z, b[6] % HOLLOW]); } return out; }
function expected(d, land, rope) {      // the block of each cell after the whole drawing: later boxes over earlier ones
  const L3 = land * 3, blk = [0, BDLAND[L3], BDLAND[L3 + 2], BDLAND[L3 + 1], K.B_WOOD, K.B_WIN_LIT, K.B_LAMP, K.B_BOARDS, K.B_BELL, K.B_WORKSTONE, K.B_HEARTH, K.B_LADDER_1 + 2, K.B_SIGN, K.B_LOAM, K.B_LADDER_1 + 1, K.B_SLAB, K.B_BRICKS, K.B_WOOD, K.B_CLINKER, K.B_LADDER_1, 0, 0,
    K.B_SLATEBRICK, K.B_LADDER, rope === undefined ? K.B_LADDER : rope, K.B_PLASTER];          // by letter, A first
  const m = new Map(); for (const [x, y, z, c] of cellsOf(d)) { if (c === K.BD_LANE || c === K.BD_LINE) continue; m.set(x + ',' + y + ',' + z, blk[c]); } return m;
}

async function awake(opts) {
  const g = await village(opts);
  g.cmd(4, g.mx, g.mz); g.run(1); g.run(3300);
  g.cmd(74);
  return g;
}
async function partBoard() {
  section('part 3: the board and the orders');
  const g = await awake();
  check(g.get(g.vx + 3, g.vy + 1, g.vz - 2) === K.B_BOARD && g.get(g.vx + 3, g.vy, g.vz - 2) === K.B_WOOD, 'when the village wakes the game sets an order board (112) on a post in the square');
  check(K.B_BOARD === 112, 'the board is block 112');
  { const r = g.ob(g.cmd(66)); check(r.av >= 0 && r.board === 1 && r.phase === 0 && r.stage === 1, 'the awake village has its entry in the table and stage 1'); }
  // ---- three orders: two from lands whose fires burn, one from a land only seen; never the village's own land; 200 random states ----
  const lands = {}; for (let mx = -2; mx <= 2; mx++) for (let mz = -2; mz <= 2; mz++) { const r = g.cmd(62, mx, mz); if (!(r[0] in lands)) lands[r[0]] = []; lands[r[0]].push([mx, mz]); }
  g.ready(g.vx, g.vy, g.vz - 22); g.run(30);
  let bad = 0, n = 0, known2 = 0, unk1 = 0, dup = 0, own = 0, varied = new Set();
  const lightN = [0, 3, 8, 16];
  let flat = []; for (const L of Object.keys(lands)) if (+L !== 0) for (const m of lands[L]) flat.push(m);
  let lit = 0;
  for (let stage = 0; stage < 4; stage++) {
    while (lit < lightN[stage]) { const m = flat[(lit * 7) % flat.length]; g.cmd(4, m[0], m[1]); lit++; }
    for (let k = 0; k < 50; k++) {
      g.cmd(7, (k * 7 + stage * 3) * 3 * 43200 + 100);
      const r = g.ob(g.cmd(84)); n++;
      if (r.og.some((v) => v < 0 || v > 7)) { bad++; continue; }
      if (r.og.includes(r.kind)) own++;
      if (new Set(r.og).size < 3) dup++;
      if (r.kn[0] && r.kn[1]) known2++;
      if (!r.kn[2]) unk1++;
      varied.add(r.og.join());
    }
  }
  check(n === 200 && bad === 0, '200 random states (the third day, the fires that burn): every order has a good (' + bad + ' without)');
  check(own === 0, 'never an order for the village\'s own land (' + own + ')');
  check(dup === 0, 'the three goods differ (' + dup + ' with a twin)');
  check(known2 >= 100 && unk1 >= 100, 'with fires burning, two come from burning lands (' + known2 + ' of 200) and one from a land only seen (' + unk1 + ' of 200)');
  check(varied.size >= 20, 'new orders come with the days: ' + varied.size + ' different boards in 200 states');
  g.cmd(7, 100); const a1 = g.ob(g.cmd(84)).og.join(), a2 = g.ob(g.cmd(84)).og.join(); g.cmd(7, 100 + 2 * 43200); const a3 = g.ob(g.cmd(84)).og.join(); g.cmd(7, 3 * 43200 + 5); const a4 = g.ob(g.cmd(84)).og.join();
  check(a1 === a2 && a1 === a3, 'the board stays the same for three days (' + a1 + ')'); check(a1 !== a4, 'and changes on the fourth (' + a4 + ')');
  // ---- take ONE ----
  g.cmd(7, 100); g.ready(g.vx + 3, g.vy, g.vz - 5); g.run(30);
  let r = g.ob(g.cmd(72)); check(r.pan === 1, 'USE on the board opens the list of three');
  const og = r.og.slice(); r = g.ob(g.cmd(65, 0, 0, 0, 0).slice(1));
  check(r.tkv >= 0 && r.tkg === og[0] && r.pan === 0, 'row 0 is taken: the order is the first (' + r.tkg + ')');
  g.cmd(72); r = g.ob(g.cmd(73, 1, 1)); r = g.ob(g.cmd(65, 0, 0, 0, 0).slice(1));
  check(r.tkg === og[0], 'one order at a time: a second row does not replace the first');
  g.cmd(72); g.cmd(73, 3, 1); r = g.ob(g.cmd(65, 0, 0, 0, 0).slice(1)); check(r.tkv === -1, 'the row "give up" lets it go');
  g.cmd(72); r = g.ob(g.cmd(65, 0, 0, 0, 0).slice(1)); const tg = r.tkg;
  // ---- fill: a load of another good does not fill it; the ordered one, set down within 6 blocks, does ----
  const wrong = (tg + 1) % 8;
  g.cmd(68, K.LD_KIND, g.vx + 3, g.vy, g.vz - 6, wrong, 4000, 0); g.run(40); r = g.ob(g.cmd(66));
  control(r.filled === 0 && r.pan === 0, 'a load of another good set down at the board fills nothing');
  g.cmd(68, K.LD_KIND, g.vx + 6, g.vy, g.vz - 4, tg, 4000, 0); g.run(40); r = g.ob(g.cmd(66));
  check(r.filled === 1 && r.pan === 2, 'the ordered good set down within 6 blocks fills it, and the choice is asked');
  check(g.cmd(69, g.vx + 6, g.vz - 4, 0, K.LD_KIND)[0] === 0 && g.cmd(69, g.vx + 3, g.vz - 6, 0, K.LD_KIND)[0] === 1, 'the load was taken in by the village (only the wrong one lies about)');
  // ---- you take: 2 emberstones and a part, and it does not count for the village ----
  const s0 = g.cmd(85); r = g.ob(g.cmd(73, 1, 2)); r = g.ob(g.cmd(65, 0, 0, 0, 0).slice(1)); const s1 = g.cmd(85);
  check(s1[0] === s0[0] + 2 && s1[1] === s0[1] + 1 && r.loads === 0 && r.taken === 1, 'YOU TAKE: two emberstones and a part, the village has built nothing from it');
  // ---- the village builds: two loads, and the workshop ----
  for (let i = 0; i < 2; i++) {
    g.cmd(72); g.cmd(65, 0, 0, 0, 0); g.cmd(73, 0, 1); r = g.ob(g.cmd(66)); const t = r.tkg;
    g.cmd(68, K.LD_KIND, g.vx + 6, g.vy, g.vz - 4 + i, t, 4000, 0); g.run(40);
    g.cmd(73, 0, 2); r = g.ob(g.cmd(65, 0, 0, 0, 0).slice(1));
    check(r.loads === i + 1, 'THE VILLAGE BUILDS: load ' + (i + 1) + ' counted');
  }
  g.run(30); r = g.ob(g.cmd(66));
  check(r.phase === 1 && r.stage === 1, 'two loads built from: the workshop begins');
  // ---- three orders ask for three ways: with the fires of the neighbours burning the first is a next land (never iron), the second lies behind them or is iron, the third is a land only seen ----
  { const boards = async (patch) => { const h = await awake({ patch }), o = { first: 0, dry: 0, second: 0, third: 0, spray: 0, m: 0 }; for (const m of [[1, 0], [-1, 0], [0, 1], [0, -1], [2, 1], [-2, 0], [1, 2]]) h.cmd(4, m[0], m[1]);
      for (let k = 0; k < 60; k++) { h.cmd(7, k * 3 * 43200 + 100); h.cmd(84); const w = h.cmd(109); o.m++; if (w[1] === 1 && w[0] !== 3 && w[2] === 1) { o.first++; if (w[3] === 0) o.dry++; } if ((w[5] === 0 || w[4] === 3) && w[6] === 1) o.second++; if (w[10] === 0) o.third++; if (w[8] === 0 || w[8] === 6) o.spray++; } return o; };
    const o = await boards();
    check(o.first === o.m && o.dry > o.m / 4, 'the first order comes from a burning land next door, never iron (' + o.first + ' of ' + o.m + '), over a dry border ' + o.dry + ' times');
    check(o.second === o.m, 'the second from a burning land behind those, or it is iron (' + o.second + ' of ' + o.m + ')');
    const p = await boards([['long_board.ember', 'return s == 2 && (g == 0 || g == 6) ? 3 : 1;', 'return 1;']]);
    check(o.third === o.m && o.spray >= p.spray * 1.4, 'the third from a land only seen, ' + o.spray + ' of ' + o.m + ' times a good that spray spoils (' + p.spray + ' when every land lies in the lot once)');
    const q = await boards([['long_board.ember', '(!near || g == 3)', '(g == 3)']]); control(q.first < q.m, 'when any burning land may be the first it is next door ' + q.first + ' of ' + q.m + ' times'); }
}

// the village of the first march of a land that has one, within 3 marches of home
function villageOf(g, land) {
  for (let r = 0; r <= 9; r++) for (let mx = -r; mx <= r; mx++) for (let mz = -r; mz <= r; mz++) {
    if (Math.max(Math.abs(mx), Math.abs(mz)) !== r) continue;
    if (g.cmd(62, mx, mz)[0] !== land) continue;
    const v = g.cmd(8, mx, mz); if (v[1] > 0) return { mx, mz, vx: v[0], vy: v[1], vz: v[2] };
  }
  return null;
}
// where cell (x, y, z) of drawing d lies in the world: the harbour's at the water, turned to it (asked of the game), the others round the square
function placer(g, V, d) {
  if (d !== 5) return (x, y, z) => [V.vx + x, V.vy + y, V.vz + z];
  const o = g.cmd(101, 0, 0), u = g.cmd(101, 1, 0), w = g.cmd(101, 0, 1);
  return (x, y, z) => [o[0] + (u[0] - o[0]) * x + (w[0] - o[0]) * z, K.LL_SEA + y, o[1] + (u[1] - o[1]) * x + (w[1] - o[1]) * z];
}
// build stage ph (1 the workshop, 4 the link) by the game's own ticks, a restart at every tenth block
function buildIt(g, V, ph, link, opts) {
  opts = opts || {};
  g.cmd(89, ph, link, ph === 1 ? 2 : 5); if (opts.ver !== undefined) g.cmd(96, opts.ver);
  let lost = 0, fin = null, restarts = 0;
  for (let t = 0; t < (opts.max || 400); t++) {
    const r = g.ob(g.cmd(66));
    if (r.phase !== ph) { fin = r; break; }
    g.run(80);
    if (opts.restart !== false) { const s = g.ob(g.cmd(66)); g.cmd(90, 0); g.run(1); restarts++; if (s.phase === ph && g.ob(g.cmd(66)).step < s.step) lost++; }
  }
  return { fin, lost, restarts };
}
// a block of the harbour's piles that is not there because the ground is: the land's own (no wood, no boards, not air, not water)
function diff(g, V, d, land, skip) {
  const at = placer(g, V, d), rope = d === 5 ? ((g.cmd(101, 0, 0)[2] >> 16) & 1 ? K.B_LADDER_1 : K.B_LADDER) : undefined;
  const exp = expected(d, land, rope); let bad = 0, n = 0, first = '', solid = 0;
  for (const [k, want] of exp) { const [x, y, z] = k.split(',').map(Number); if (skip && skip(x, y, z, want)) continue; n++; const got = g.get(...at(x, y, z)); if (got > 0) solid++;
    if (got !== want) { if (d === 5 && y <= 0 && got > 0 && got !== K.B_WATER) continue; bad++; if (!first) first = k + ' want ' + want + ' got ' + got; } }
  return { bad, n, first, solid };
}
const bedOf = (d) => (x, y, z) => (d === 2 && x >= -9 && x <= -6 && z >= -5 && z <= 5 && y <= 2) || (d === 6 && x >= -21 && x <= -11 && z >= 3 && z <= 6 && y <= 0);          // (the line and its platform have taken the bed's place)
const SEEN = { 4: [[17, 15, 4], [15, 14, 3], [17, 12, 4]], 6: [[-16, 12, 5], [-14, 9, 3], [-16, 5, 5]], 7: [[-7, 22, 5], [-7, 17, 5]], 5: [[8, 12, 3], [4, 10, 3], [0, 7, 8]] };          // what is looked for of each landmark
// is one of the points of landmark d seen from the board's place, and from how many of the places of the roads that pass within 60 blocks?
function sees(g, V, d, low) {
  const at = placer(g, V, d), tg = (low || SEEN[d]).map((p) => at(...p)); let road = 0, n = 0;
  const look = (x, z, y0) => tg.some((q) => g.cmd(100, x, z, q[0], q[1], q[2], y0)[0] === 1);
  const board = look(V.vx + 3, V.vz - 4, V.vy);
  for (const [ax, az, k] of [[V.mx, V.mz, 0], [V.mx, V.mz, 1], [V.mx - 1, V.mz, 0], [V.mx, V.mz - 1, 1], [V.mx, V.mz + 1, 0], [V.mx + 1, V.mz - 1, 1], [V.mx, V.mz - 1, 0]]) {
    const l = g.cmd(103, ax, az, k, 0)[0];
    for (let t = 0; t < l; t += 8) { const p = g.cmd(103, ax, az, k, t); if (Math.hypot(p[1] - tg[0][0], p[2] - tg[0][2]) > 60) continue; n++; if (look(p[1], p[2], V.vy)) road++; }
  }
  return { board, road, n };
}
const LINKS = ['', 'harbour', 'station', 'mast'];
// the harbour's place is looked for while the village waits for your choice
function seek(g) { g.cmd(89, 3, 0, 5); for (let i = 0; i < 400; i++) { g.run(1); const r = g.cmd(101, 0, 0); if (r[2] !== 0 || r[3] > K.MH_FAR) return r[2] !== 0; } return false; }
async function partStages() {
  section('part 4: the stages');
  const g = await village();
  g.cmd(74);
  const WL = ['Meadows', 'Emberwood', 'Low Fens', 'Teeth', 'Rime', 'Pale Sands', 'Kettles', 'Cinderlands'];
  for (let d = 0; d < 8; d++) { const n = cellsOf(d).length; check(n >= 180 && n <= 560 && n === g.cmd(75, d)[0], 'drawing ' + d + ' has ' + n + ' steps, as many as the game counts'); }
  // ---- the outlines: each landmark is higher than any house (12 blocks at most), the mast twice as high ----
  const top = (d) => Math.max(...[...expected(d, 0)].filter(([, v]) => v > 0).map(([k]) => +k.split(',')[1])) + 1;
  check(top(7) >= 24, 'the mast is ' + top(7) + ' high, a house 9 or 12'); check(top(4) >= 16 && top(6) >= 13 && top(5) >= 13, 'the chimney ends at ' + top(4) + ', the station\'s bell house at ' + top(6) + ', the crane ' + top(5) + ' over the water');
  let Vm = null; const seenAll = [];
  for (let land = 0; land < 8; land++) {
    const V = villageOf(g, land);
    if (land === 7) { check(V === null, 'the Cinderlands have no village in the rule (none of 37 marches): nothing to build there'); continue; }
    if (!check(V !== null, WL[land] + ': a village is found')) continue;
    g.ready(V.vx, V.vy, V.vz - 22); g.cmd(4, V.mx, V.mz); g.run(1); g.run(3300);
    let r = g.ob(g.cmd(66)); if (!check(r.av >= 0 && r.stage === 1 && r.kind === land, WL[land] + ': the village is awake, stage 1')) continue;
    // blocks of yours stand where the workshop comes: bricks in its wall, a heap of earth in another, a seedling inside, a brick floor of yours, and a pit goes down where its floor comes (you may be in it). None is replaced
    const mine = land === 0 ? [[14, 1, 7, K.B_BRICKS], [18, 1, 3, K.B_TURF], [13, 0, 4, K.B_SPROUT], [14, 4, 5, K.B_CRATE], [16, 5, 3, K.B_LOAM], [16, -1, 5, 0], [16, -2, 5, 0], [16, -3, 5, 0], [12, -1, 4, K.B_BRICKS]] : [];
    for (const [x, y, z, v] of mine) g.cmd(9, V.vx + x, V.vy + y, V.vz + z, v);
    const isMine = (x, y, z) => mine.some((m) => m[0] === x && m[1] === y && m[2] === z);
    const b0 = buildIt(g, V, 1, 0);
    r = b0.fin;
    check(r && r.phase === 2 && r.stage === 2 && b0.lost === 0 && b0.restarts >= 40, WL[land] + ': the workshop is built over ' + b0.restarts + ' restarts, one at every tenth block, stage 2 (steps lost: ' + b0.lost + ')');
    const df = diff(g, V, 4, land, isMine);
    check(df.bad === 0 && df.solid > 250, WL[land] + ': every one of the ' + df.n + ' cells of the workshop is as drawn, the scaffold is gone (' + df.bad + ' wrong ' + df.first + ')');
    if (mine.length) check(mine.every(([x, y, z, v]) => g.get(V.vx + x, V.vy + y, V.vz + z) === v) && r.blk >= 5, 'your six blocks in its place (bricks, earth, a seedling, a crate, a floor) and your pit are as they were, and the village counted those in its walls and its floor (' + r.blk + ')');
    const s0 = sees(g, V, 4); seenAll.push(['workshop', WL[land], s0]);
    const link = land % 2 === 0 ? 2 : 3;
    if (land === 0) { Vm = V; check(!seek(g), 'Meadows: no water that carries a boat within ' + K.MH_FAR + ' blocks');
      g.cmd(72); g.run(200); g.cmd(73, 0, 3); r = g.ob(g.cmd(65, 0, 0, 0, 0).slice(1)); check(r.phase === 3 && g.cmd(88)[0] === K.OB_M_NOWATER, 'so a harbour cannot be chosen there, and the board says why'); g.cmd(73, 0, 0); }
    const b1 = buildIt(g, V, 4, link, { restart: true });
    r = b1.fin;
    check(r && r.phase === 5 && r.stage === 3 && b1.lost === 0, WL[land] + ': the ' + LINKS[link] + ' is built over ' + b1.restarts + ' restarts, stage 3 (steps lost: ' + b1.lost + ')');
    const d1 = diff(g, V, 4 + link, land, bedOf(4 + link));
    check(d1.bad === 0 && d1.solid > 120, WL[land] + ': every one of the ' + d1.n + ' cells of the ' + LINKS[link] + ' is as drawn (' + d1.bad + ' wrong ' + d1.first + ')');
    seenAll.push([LINKS[link], WL[land], sees(g, V, 4 + link)]);
    if (link === 2) check(g.get(V.vx - 16, V.vy - 1, V.vz + 6) === K.TK_STOP && g.get(V.vx - 13, V.vy, V.vz + 3) === K.B_BELL, WL[land] + ': the station has its stop, its line and its bell on the platform (station_offer put them down)');
    if (link === 3) {
      g.cmd(2, V.vx - 6, V.vy + 17, V.vz + 6, 0, 0); g.run(2); const on = g.cmd(87)[0]; g.cmd(2, V.vx - 7, V.vy, V.vz - 10, 0, 0); g.run(2); const off = g.cmd(87)[0];
      check(on === 1, WL[land] + ': standing in the nest of the mast: the far view is on'); if (land === 1) control(off === 0, 'on the ground beside it it is not');
      const low = sees(g, V, 7, [[-7, 5, 5]]); if (land === 1) control(!(low.road > 0 && low.road >= seenAll[seenAll.length - 1][2].road), 'a mast as low as a roof would be seen from fewer places of the road (' + low.road + ' instead of ' + seenAll[seenAll.length - 1][2].road + ' of ' + low.n + ')');
    }
  }
  // control: a hood over the board's place (your own hut round it) hides them, so the look is a real one
  { const V = Vm; g.ready(V.vx, V.vy, V.vz - 22); g.run(20); const x = V.vx + 3, z = V.vz - 4; for (let a = -1; a <= 1; a++) for (let b = -1; b <= 1; b++) for (let y = 0; y <= 5; y++) if (a || b || y === 5) g.cmd(9, x + a, V.vy + y, z + b, K.B_BRICKS);
    control(!sees(g, V, 4).board, 'from inside a hut of yours round the board the workshop is not seen'); }
  // ---- the harbour: another land, a village of the Low Fens with deep water 30 blocks away. It stands at the water, not in the square ----
  {
    const h = await awake({ land: 8, mx: 0, mz: 1 }), V = h; h.ready(V.vx, V.vy, V.vz - 14); h.run(30);
    buildIt(h, V, 1, 0, { restart: false });
    check(seek(h), 'a village of the Low Fens (land 8): the Wicks find open water');
    const at = placer(h, V, 5), mine = [[3, 8, 4, K.B_LEAF], [0, 5, 8, K.B_REEDS], [7, 12, 3, K.B_RLEAF]]; for (const [x, y, z, v] of mine) h.cmd(9, ...at(x, y, z), v);
    const by = at(-2, 1, 5); h.cmd(68, K.BT_KIND, by[0], K.LL_SEA + 1, by[2], 0, 0, 0, 0);          // your boat lies where a pile comes
    const b1 = buildIt(h, V, 4, 1), r = b1.fin, d1 = diff(h, V, 5, 2, (x, y, z) => mine.some((m) => m[0] === x && m[1] === y && m[2] === z)), bell = at(-2, 3, 2), root = at(0, 1, 0);
    check(r && r.phase === 5 && r.stage === 3 && b1.lost === 0, 'the harbour is built over ' + b1.restarts + ' restarts, stage 3 (steps lost: ' + b1.lost + ')');
    check(d1.bad === 0 && d1.solid > 120, 'every one of the ' + d1.n + ' cells of the harbour is as drawn (' + d1.bad + ' wrong ' + d1.first + ')');
    check(mine.every(([x, y, z, v]) => h.get(...at(x, y, z)) === v), 'leaves and reeds of yours that hang where its crane and its lantern come are left alone');
    { const q = at(-4, 1, 6), bt = h.cmd(69, q[0], q[2], 4, K.BT_KIND); check(bt[0] === 1 && [1, 2, 3].every((y) => h.get(bt[1], bt[2] - y, bt[3]) === K.B_WATER) && h.get(bt[1], bt[2], bt[3]) === 0, 'your boat, that lay where a pile came, lies beside the jetty (' + bt.slice(1, 4) + ')');
      const id = h.cmd(117, q[0], q[2], 4); check(id[0] === 1, 'it is taken away for the bell below'); }
    const far = Math.round(Math.hypot(root[0] - V.vx, root[2] - V.vz)); let deep = 0; for (const [u, w] of [[-4, 4], [-4, 6], [0, 10]]) { const c = at(u, 0, w); if ([0, 1, 2].every((y) => h.get(c[0], K.LL_SEA - y, c[2]) === K.B_WATER)) deep++; }
    check(far > 22 && far <= K.MH_FAR * 1.42 && deep === 3 && h.get(...bell) === K.B_BELL, 'it lies ' + far + ' blocks from the square, at water three deep, its bell on a pile');
    let lamps = 0; for (let x = -K.MH_FAR; x <= K.MH_FAR; x++) for (let z = -K.MH_FAR; z <= K.MH_FAR; z++) { if (Math.max(Math.abs(x), Math.abs(z)) < 23 || Math.hypot(x, z) > far) continue; if (h.cmd(108, V.vx + x, V.vz + z)[0] === 1) lamps++; }
    check(lamps >= 1, 'lanterns on posts stand on the way to it (' + lamps + ')');
    seenAll.push(['harbour', 'Low Fens (land 8)', sees(h, V, 5)]);
    // ---- its bell brings an empty boat to its jetty ----
    const bx = V.vx + 24; h.ready(bx, V.vy, V.vz); h.run(3); h.cmd(68, K.BT_KIND, bx, V.vy, V.vz, 0, 0, 0, 0); h.ready(V.vx, V.vy, V.vz - 4); h.run(3);
    const quay = at(-4, 1, 4), u = h.cmd(65, K.B_BELL, ...bell), boat = h.cmd(69, quay[0], quay[2], 5, K.BT_KIND);
    check(u[0] === 1 && boat[0] >= 1 && boat[2] === K.LL_SEA + 1 && [1, 2, 3].every((y) => h.get(boat[1], boat[2] - y, boat[3]) === K.B_WATER), 'its bell brings the empty boat to the deep water beside the jetty (it lies at ' + boat.slice(1, 4) + ')');
    control(h.cmd(65, K.B_BELL, V.vx - 2, V.vy + 2, V.vz - 2)[0] === 0, 'the village bell is not the harbour bell');
  }
  // ---- each stage is seen from the place before the board or from a road within 60 blocks ----
  for (const [what, where, s] of seenAll) check(s.board || s.road > 0, where + ': the ' + what + ' is seen ' + (s.board ? 'from the board' : 'not from the board') + ' and from ' + s.road + ' of ' + s.n + ' places of the roads');
  check(new Set(seenAll.map((s) => s[0])).size === 4, 'all four landmarks were built and looked at');
  void M;
}

// ---- part 6: the building goes on visibly, and nothing is lost by it ----
const crewOf = (g) => { const r = g.cmd(98), w = []; for (let i = 0; i < r[1]; i++) w.push({ kd: r[2 + i * 5], ld: r[3 + i * 5], x: r[4 + i * 5], z: r[5 + i * 5], h: r[6 + i * 5] }); const tok = []; for (let k = 0; k < 5; k++) { const v = (r[0] >> (k * 6)) & 63; tok.push(v ? { g: (v & 15) - 1, p: v >> 4 } : null); } return { w, tok }; };
// a load of good G is given to the village as its n-th; who carries it, from where to where
function carry(g, n, G, ticks, opts) {
  opts = opts || {}; g.cmd(105, n, G); const V = g; let first = null, last = null, seen = 0, max = 0, early = 0, step0 = g.ob(g.cmd(66)).step, done = -1, both = 0;
  for (let t = 0; t < ticks; t += 10) {
    g.run(10); const c = crewOf(g), who = c.w.filter((w) => w.ld === G + 1); max = Math.max(max, who.length);
    if (who.length) { seen++; if (!first) first = [who[0].x - V.vx, who[0].z - V.vz]; last = [who[0].x - V.vx, who[0].z - V.vz]; if (g.ob(g.cmd(66)).step !== step0) early++; }
    const tk = c.tok[n]; if (!tk || tk.g !== G) both++;
    if (opts.restartAt && seen === opts.restartAt) { g.cmd(90, 0); g.run(1); opts.restartAt = 0; first = null; }
    if (tk && tk.p === (opts.place || 1)) { done = t; break; }
  }
  return { first, last, seen, max, early, done, both };
}
async function partCrew() {
  section('part 6: Wicks carry the load to the building place and work there');
  let g = await awake();
  g.ready(g.vx, g.vy, g.vz - 14); g.run(60);
  const near = (p, x, z, r) => p && Math.hypot(p[0] - x, p[1] - z) <= r;
  // ---- the first load: from where it was set down (beside the board) to the yard before the workshop's place; then the place is staked out and the village waits for the second ----
  let c = carry(g, 0, 1, 2400);
  check(c.done >= 0 && c.seen >= 4 && c.max === 1, 'the first load is carried by one Wick, ' + (c.seen * 10) + ' ticks long, and lies in the yard after ' + c.done);
  check(near(c.first, 4, -5, 3) && near(c.last, 7, 3, 3), 'it went from the board (' + c.first + ') to the building place (' + c.last + ')');
  check(c.early === 0 && c.both === 0, 'nothing is built before it is there, and it is one load all the way');
  g.run(400); let r = g.ob(g.cmd(66));
  check(r.phase === 0 && r.step === K.BM_STAKE && r.step === drawing(4).slice(0, 5).reduce((s, b) => s + (b[3] - b[0] + 1) * (b[4] - b[1] + 1) * (b[5] - b[2] + 1), 0) && g.get(g.vx + 9, g.vy + 5, g.vz + 1) === K.B_LADDER_1 + 1, 'the place is staked out: ' + r.step + ' steps, and the village waits for one more load');
  // ---- the second one, with a restart while it is in a Wick's arms: it is carried once more, never lost, never two ----
  c = carry(g, 1, 3, 3600, { restartAt: 3 });
  check(c.done >= 0 && c.both === 0 && c.max === 1, 'the second load, a restart while it is carried: it comes all the same, one load at every look (after ' + c.done + ' ticks)');
  check(near(c.first, 4, -5, 4) || near(c.first, 5, -4, 4), 'after the restart it was taken up at the board again (' + c.first + ')');
  // ---- the crew: at the wall, on the scaffold, and between the yard and the wall ----
  let high = 0, work = 0, haul = 0, looks = 0, grow = []; for (let t = 0; t < 1800; t += 30) { g.run(30); const w = crewOf(g).w; looks++; if (w.some((x) => x.kd === K.CW_WORK && x.h > 700)) high++; if (w.some((x) => x.kd === K.CW_WORK)) work++; if (w.some((x) => x.kd === K.CW_BRING)) haul++; grow.push(g.ob(g.cmd(66)).step); }
  check(work > looks / 2 && high > looks / 4 && haul > looks / 6, 'while it goes on Wicks work at it (' + work + ' of ' + looks + ' looks), stand on the scaffold (' + high + ') and bring blocks (' + haul + ')');
  check(grow[grow.length - 1] - grow[0] > 120 && grow.every((s, i) => i === 0 || s >= grow[i - 1]), 'the wall grows: step ' + grow[0] + ' to ' + grow[grow.length - 1] + ' in half a minute');
  // ---- one that loses its flame up on the scaffold does not hang in the air when that is taken away ----
  { let b = -1; for (let t = 0; t < 40 && b < 0; t++) { b = g.cmd(112)[0]; if (b < 0) g.run(30); } const y0 = b >= 0 ? g.cmd(113, b)[0] : 0; const e = buildIt2(g); g.run(200); const y1 = b >= 0 ? g.cmd(113, b)[0] : 999; check(crewOf(g).tok.every((t) => t === null), 'the workshop stands: its two loads are used up, none is left in the yard');
    check(b >= 0 && y0 > 600 && e && e.phase === 2 && y1 < 64, 'a Wick that loses its flame on the scaffold sits on the ground when the scaffold is gone (height ' + y0 + ' and ' + y1 + ' of 256 a block)'); }
  // ---- you stand in the way, a load of yours lies there: it waits for the one and moves the other ----
  g = await awake(); g.ready(g.vx, g.vy, g.vz - 14); g.run(60);
  const cell = [g.vx + 12, g.vy, g.vz + 7];
  g.cmd(68, K.LD_KIND, cell[0], cell[1], cell[2], 4, 3000, 0); g.cmd(7, 36000); const heap = g.cmd(115, g.vx + 15, g.vy, g.vz + 7)[0];
  g.cmd(89, 1, 0, 2); g.cmd(2, g.vx + 10, g.vy, g.vz + 2, 0, 0); g.run(2400); r = g.ob(g.cmd(66)); const stuck = r.step; g.run(200); r = g.ob(g.cmd(66));
  check(r.step === stuck && g.get(g.vx + 10, g.vy, g.vz + 2) === 0 && g.cmd(88)[0] === K.OB_M_ASIDE, 'where you stand no block is put: it waits at step ' + stuck + ' and says so');
  g.cmd(2, g.vx, g.vy, g.vz - 14, 0, 0); const bw = buildIt2(g); r = bw;
  const L1 = g.cmd(69, g.vx, g.vz, 30, K.LD_KIND);
  check(r && r.phase === 2 && L1[0] === 1 && L1[4] === 4 && L1[5] === 3000 && g.get(L1[1], L1[2], L1[3]) === 0, 'a load of yours that lay where the wall came lies in the yard, whole and free (' + (L1[1] - g.vx) + ',' + (L1[3] - g.vz) + ')');
  { const p = g.cmd(116, heap); check(p[0] === K.B_LOAM && p[1] === 7 && g.get(p[2], p[3], p[4]) === 0, 'a heap of yours that lay there lies on the wall, not in it (' + (p[3] - g.vy) + ' up)'); }
  // ---- a village that has all it can build from gives the reward, whatever row is chosen ----
  { g.cmd(89, 5, 3, 5); const s0 = g.cmd(85); r = g.ob(g.cmd(105, 5, 2)); const s1 = g.cmd(85); check(r.loads === 5 && s1[0] === s0[0] + 2, 'a finished village: the order is filled for the reward (' + (s1[0] - s0[0]) + ' emberstones), no load counts for nothing'); }
  // ---- what a tick of building costs: each step alone, for the three landmarks of the square. A lamp or a lit window put, or a scaffold taken away, makes the console light its surroundings anew: dearer, and rare ----
  { const all = []; let line = 0;
    for (const [ph, ln] of [[1, 0], [4, 2], [4, 3]]) { g.cmd(89, 2, 0, 5); g.cmd(89, ph, ln, 5); g.cmd(97, 0); const base = g.units; for (let i = 0; i < 900; i++) { const s = g.ob(g.cmd(66)).step; g.cmd(97, 1); const u = g.units - base; if (g.ob(g.cmd(66)).phase !== ph) break; if (ln === 2 && s === 32) line = u; else all.push(u); } }
    all.sort((p, q) => p - q); const at = (f) => all[Math.floor((all.length - 1) * f)];
    check(at(0.5) <= 2500 && at(0.9) <= 5000 && at(1) <= 12000, 'a step of building costs ' + at(0.5) + ' units in the middle, ' + at(0.9) + ' at the ninth tenth, ' + at(1) + ' at most (one step in eight ticks); the station\'s line, laid once, ' + line);
    check(all.reduce((s, u) => s + u, 0) / all.length / 8 <= 3000, 'spread over its ticks that is ' + Math.round(all.reduce((s, u) => s + u, 0) / all.length / 8) + ' a tick (limit 3,000)'); }
  // ---- while one carries, the others go on with what they do (they were called to order every sixteen ticks, and stood and started) ----
  const calm = async (patch) => { const q = await awake({ patch }); q.ready(q.vx, q.vy, q.vz - 14); q.run(60); q.cmd(105, 0, 1); let n = 0, c2 = 0; for (let i = 0; i < 20; i++) { const u = q.cmd(111, 20); if (u[1]) c2++; n += u[0]; } return [n, c2]; };
  { const [n, w] = await calm(); check(n <= 24 && w >= 4, 'while one carries the load the others go on with what they do (' + n + ' starts and stops in 400 ticks)');
    const [m] = await calm([['long_crew.ember', 'if (!free && !cw_builds())', 'if (!todo && !cw_builds())']]); control(m > 60, 'called to order all the time they start and stop ' + m + ' times'); }
  // ---- another world is begun: smoke and lights stand over its villages, not where those of the world before stood ----
  { const worlds = async (patch) => { const q = await village({ patch }); const a = q.cmd(118, 0, 0); q.cmd(1, 7, 21); return [a, q.cmd(118, 0, 0)]; };
    const [a, b] = await worlds(); check(a.join() === '1,1' && b.join() === '1,1', 'in the next world the smoke and the light stand over that world\'s village');
    const [, c] = await worlds([['long_board.ember', '{ cw_vk[i] = 0; }', '{ }']]); control(c[1] === 0, 'kept from the world before they stand in the wrong place'); }
  // ---- controls: each breaks one line of the game ----
  const broken = async (patch) => { const q = await awake({ patch }); q.ready(q.vx, q.vy, q.vz - 14); q.run(60); return q; };
  { const q = await broken([['long_crew.ember', 'fn cw_job(i: i64) -> bool {', 'fn cw_job(i: i64) -> bool { if (true) { return false; }']]); const k = carry(q, 0, 1, 1200); control(k.seen === 0, 'when no Wick takes a load up, nobody is seen carrying one'); }
  { const q = await broken([['long_board.ember', 'put32(a, p + 3, ob_vstep[i]); p += 4;', 'put32(a, p + 3, 0); p += 4;']]); const k = buildIt(q, q, 1, 0, { max: 60 }); control(k.lost > 0 && !k.fin, 'when the step is not stored the building begins anew at every restart and never ends (' + k.lost + ' times)'); }
  { const q = await broken([['long_build.ember', 'if (v == 0) { return d == 5 || bd_cy != 0 - 1; }', 'if (true) { return true; }']]); q.cmd(9, q.vx + 14, q.vy + 1, q.vz + 7, K.B_BRICKS); q.cmd(9, q.vx + 16, q.vy - 1, q.vz + 5, 0); buildIt(q, q, 1, 0, { restart: false }); control(q.get(q.vx + 14, q.vy + 1, q.vz + 7) !== K.B_BRICKS && q.get(q.vx + 16, q.vy - 1, q.vz + 5) !== 0, 'when every cell may be taken your bricks are gone and your pit is closed'); }
  { const q = await broken([['long_crew.ember', 'if (o > 0) { if (!cw_aside(o)) { return false; } }', '']]); q.cmd(7, 36000); q.cmd(68, K.LD_KIND, q.vx + 12, q.vy, q.vz + 7, 4, 3000, 0); buildIt(q, q, 1, 0, { restart: false }); const l = q.cmd(69, q.vx, q.vz, 30, K.LD_KIND); control(l[0] !== 1 || q.get(l[1], l[2], l[3]) !== 0, 'when loads are not moved the wall stands on yours'); }
}
function buildIt2(g) { for (let t = 0; t < 120; t++) { g.run(80); const r = g.ob(g.cmd(66)); if (r.phase !== 1) return r; } return null; }

// ---- part 7: villages of before the landmarks: what was begun is finished as it was drawn, what stands stays ----
async function partOld() {
  section('part 7: villages built by the older version');
  const g = await awake(); g.ready(g.vx, g.vy, g.vz - 22); g.run(30);
  g.cmd(89, 1, 0, 2); g.cmd(96, 0); g.run(900); const half = g.ob(g.cmd(66)).step;
  check(half > 60 && half < g.cmd(75, 0)[0] - 20, 'an old workshop is half built (' + half + ' of ' + g.cmd(75, 0)[0] + ' blocks)');
  let o = g.cmd(102); g.run(1);          // written and read as the older version wrote it: four words a village
  check(o[0] === 2 && o[1] === half && o[2] === 1, 'its section of four words is read: the workshop goes on after its older drawing, the link will be a landmark (ver ' + o[0] + ', step ' + o[1] + ')');
  let r = buildIt2(g); let d = diff(g, g, 0, 0);
  check(r && r.phase === 2 && d.bad === 0, 'it is finished as it was begun: every one of its ' + d.n + ' cells as drawn (' + d.bad + ' wrong ' + d.first + ')');
  const b = buildIt(g, g, 4, 3, { ver: 2 }); d = diff(g, g, 7, 0); const d0 = diff(g, g, 0, 0);
  check(b.fin && b.fin.phase === 5 && d.bad === 0 && d0.bad === 0, 'the mast that follows is the landmark, and the old workshop beside it is untouched (' + d.bad + ' and ' + d0.bad + ' wrong)');
  // the older harbour, half built: finished, and its bell still brings a boat to a pool that was dug near
  { const h = await awake(); const px = h.vx - 30, pz = h.vz; h.ready(px, h.vy, pz); h.run(3);
    for (let dx = -3; dx <= 3; dx++) for (let dz = -3; dz <= 3; dz++) { for (let y = K.LL_SEA + 1; y <= h.vy + 6; y++) h.cmd(9, px + dx, y, pz + dz, 0); h.cmd(9, px + dx, K.LL_SEA, pz + dz, K.B_WATER); h.cmd(9, px + dx, K.LL_SEA - 1, pz + dz, K.B_WATER); }
    h.ready(h.vx, h.vy, h.vz - 22); h.run(120); h.cmd(89, 4, 1, 5); h.cmd(96, 0); h.run(900); o = h.cmd(102); check(o[0] === 0 && o[1] > 60 && o[2] === 4, 'an old harbour, half built (' + o[1] + ' blocks), is read as an old one'); h.run(1);
    for (let t = 0; t < 120 && h.ob(h.cmd(66)).phase === 4; t++) h.run(80);
    const dh = diff(h, h, 1, 0); check(h.ob(h.cmd(66)).phase === 5 && dh.bad === 0, 'it is finished: ' + dh.n + ' cells, ' + dh.bad + ' wrong ' + dh.first);
    const bx = h.vx + 24; h.ready(bx, h.vy, h.vz); h.run(3); h.cmd(68, K.BT_KIND, bx, h.vy, h.vz, 0, 0, 0, 0); h.ready(h.vx - 8, h.vy, h.vz - 4); h.run(3);
    const u = h.cmd(65, K.B_BELL, h.vx - 8, h.vy + 2, h.vz + 2), at = h.cmd(69, px, pz, 5, K.BT_KIND); check(u[0] === 1 && at[0] >= 1 && at[2] === K.LL_SEA + 1, 'its bell still brings the boat to the nearest water'); }
  // the older station gets no line (a block of yours stands on it): you choose again, and the mast is the older one, for the older hall stands where the new one would
  { const old = async (patch) => { const q = await awake({ patch }); q.ready(q.vx, q.vy, q.vz - 22); q.run(30); q.cmd(89, 4, 2, 5); q.cmd(96, 0); q.cmd(9, q.vx - 9, q.vy, q.vz - 4, K.B_BRICKS); for (let t = 0; t < 120 && q.ob(q.cmd(66)).phase === 4; t++) q.run(80); const p = q.ob(q.cmd(66)).phase; q.cmd(73, 2, 3); const dr = q.cmd(114, 2)[0]; for (let t = 0; t < 120 && q.ob(q.cmd(66)).phase === 4; t++) q.run(80); return [p, dr, q.ob(q.cmd(66)), diff(q, q, dr, 0)]; };
    const [p, dr, e, dm] = await old(); check(p === 3 && dr === 3 && e.phase === 5 && dm.bad === 0, 'an older station that gets no line asks again; the mast then is the older one and stands whole (' + dm.bad + ' of ' + dm.n + ' wrong)');
    const [, d2, , dn] = await old([['long_board.ember', '== bd_block(fw_kind, BD_ROOF) ? 0 : 2)', '== bd_block(fw_kind, BD_ROOF) ? 2 : 2)']]); control(d2 === 7 && dn.bad > 10, 'the new mast there would lack ' + dn.bad + ' of its blocks'); }
  // a finished old village: nothing is changed in it any more
  { const g = await awake(); g.ready(g.vx, g.vy, g.vz - 22); g.run(30); g.cmd(89, 5, 3, 5); g.cmd(96, 0); o = g.cmd(102); const before = []; const box = []; for (let x = -12; x <= 19; x += 1) for (let z = -8; z <= 10; z += 1) for (let y = 0; y <= 6; y += 2) box.push([g.vx + x, g.vy + y, g.vz + z]); for (const c of box) before.push(g.get(...c)); g.run(1500);
    let ch = 0; box.forEach((c, i) => { const v = g.get(...c); if (v !== before[i] && !(v >= K.B_DOOR && v < K.B_LADDER_1 + 3)) ch++; }); check(o[2] === 5 && o[0] === 0 && ch === 0 && g.ob(g.cmd(66)).phase === 5, 'an old village that is finished stays as it stands: ' + ch + ' of ' + box.length + ' cells changed in 1,500 ticks'); }
  // control: read as a new one, the half built old workshop would be gone on with after the wrong drawing
  { const q = await awake({ patch: [['long_board.ember', 'ob_vver[i] = six ? get32(a, e) & 3 :', 'ob_vver[i] = !six ? 3 :']] }); q.ready(q.vx, q.vy, q.vz - 22); q.run(30); q.cmd(89, 1, 0, 2); q.cmd(96, 0); q.run(900); q.cmd(102); q.run(1); buildIt2(q); const dq = diff(q, q, 0, 0); control(dq.bad > 20, 'read as a landmark the old workshop is never finished (' + dq.bad + ' of its cells wrong)'); }
}

async function partCargo() {
  section('part 5: boats and carts');
  let g = await village(); g.cmd(74);
  const x = g.vx + 9, z = g.vz - 14, y = g.vy;
  g.ready(x, y, z - 2, 16384, 0); g.run(5);
  for (let dx = -2; dx <= 6; dx++) for (let dz = -2; dz <= 2; dz++) { for (let dy = 0; dy <= 6; dy++) g.cmd(9, x + dx, y + dy, z + dz, 0); }
  g.cmd(2, x, y, z, 16384, 0); g.cmd(67, 16384); g.cmd(70, 0, 1, 0);
  const near = (k, n) => g.cmd(69, x, z, 8, k);
  // ---- a boat takes two loads, not three; leaving it sets them ashore ----
  const boat = g.cmd(68, K.BT_KIND, x + 2, y, z, 0, 0, 0)[0];
  g.cmd(63, 2, 3500); let u = g.cmd(64, 0); let r = g.ld(u.slice(1));
  check(u[0] === 1 && r.good === -1 && g.cmd(94, boat, 5)[0] !== 0, 'USE with a load at the boat puts it in the boat (the boat\'s word b holds it)');
  g.cmd(63, 4, 3000); u = g.cmd(64, 0); r = g.ld(u.slice(1)); check(r.good === -1, 'a second load goes in too');
  g.cmd(63, 1, 4095); u = g.cmd(64, 0); r = g.ld(u.slice(1)); check(r.good === 1 && r.near === 0, 'a third does not: two in a boat (it stays in the arms)');
  g.cmd(63, -1, 0);
  g.cmd(92, 1, boat); g.run(2); g.cmd(92, 0, boat); g.run(2);
  r = g.ld(g.cmd(60)); const lie = g.cmd(69, x, z, 4, K.LD_KIND);
  check(r.near === 2 && g.cmd(94, boat, 5)[0] === 0, 'getting out sets both ashore round the feet, the boat is empty (' + r.near + ' lying)');
  const goods = []; for (let i = 0; i < lie[0]; i++) goods.push(lie[1 + i * 6 + 3] + ':' + lie[1 + i * 6 + 4]); goods.sort();
  check(goods.join() === '2:3500,4:3000', 'and they are the same two, with their states (' + goods.join() + '): none lost, none doubled');
  // ---- spray: in a boat under way what must stay dry gets wet (a river is crossed, one does not row it home); lying still nothing happens, and the other goods do not mind ----
  { const word = (G, st) => (G + 1) | (st << 4), run = (G, sp, n) => { const o = g.cmd(68, K.BT_KIND, x + 2, y, z, 0, word(G, 4000), 0)[0]; const w = g.cmd(110, o, sp, n)[0]; g.cmd(110, o, 0, 0); return (w & 65535) >> 4; };
    const wet = [0, 6].map((G) => run(G, K.BT_VMAX, 8)), long = [0, 6].map((G) => run(G, K.BT_VMAX, 60)), still = [0, 6].map((G) => run(G, 0, 60)), dry = [1, 2, 3, 5].map((G) => run(G, K.BT_VMAX, 60));
    check(wet[0] < 4000 && wet[1] < wet[0] && wet[1] > 2000, 'a crossing of 80 ticks: grain and salt are damp, salt more (' + wet + ' of 4000)'); check(long.every((v) => v === 0), 'ten seconds of rowing and they are lost');
    control(still.every((v) => v === 4000), 'a boat that lies still keeps them dry (' + still + ')'); check(dry.every((v) => v === 4000), 'logs, reeds, iron and sand do not mind the spray (' + dry + ')'); }
  // ---- a cart: the tub holds two loads, one kind; iron counts twice ----
  g = await village(); g.cmd(74); g.ready(x, y, z - 2, 16384, 0); g.run(5);
  for (let dx = -2; dx <= 6; dx++) for (let dz = -2; dz <= 2; dz++) { for (let dy = 0; dy <= 6; dy++) g.cmd(9, x + dx, y + dy, z + dz, 0); }
  g.cmd(2, x, y, z, 16384, 0); g.cmd(67, 16384); g.cmd(70, 0, 1, 0);
  const cart = g.cmd(68, K.CT_KIND, x + 3, y, z + 1, 0, 0, 0)[0];
  // the two loads on the ground are taken up and put in
  g.cmd(63, 1, 4000); u = g.cmd(64, 0); r = g.ld(u.slice(1)); check(r.good === -1, 'a load goes into the cart (cart_load)');
  g.cmd(63, 3, 4000); u = g.cmd(64, 0); r = g.ld(u.slice(1)); check(r.good === 3, 'iron into a cart that holds logs: one kind at a time');
  g.cmd(63, 1, 3000); u = g.cmd(64, 0); r = g.ld(u.slice(1)); check(r.good === -1, 'a second load of logs goes in');
  g.cmd(63, 1, 2000); u = g.cmd(64, 0); r = g.ld(u.slice(1)); check(r.good === 1, 'a third does not (a cart without wagons holds two)');
  g.cmd(63, -1, 0);
  u = g.cmd(64, 0); r = g.ld(u.slice(1)); check(r.good === 1 && r.state === 3000, 'USE at a loaded cart with free hands takes a load out again (' + r.good + ', ' + r.state + ')');
  const w = g.cmd(93, cart, 0); check(w[1] >> 2 === 2, 'the cart\'s weight is one load (2 halves): ' + (w[1] >> 2));
  g.cmd(63, -1, 0);
  // control: a restart does not forget the load in the arms but a cart that vanished takes its loads with it (never doubled): the load in the arms is not also in the cart
  void near;
}

(async () => {
  M = await L.openModule(MODULE);
  await partLoads();
  await partWeak();
  await partBoard();
  await partStages();
  await partCrew();
  await partOld();
  await partCargo();
  console.log('cairnlight_orders_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS (' + checks + ' checks, ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s)'));
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_orders_test: FAIL (exception)'); process.exit(1); });
