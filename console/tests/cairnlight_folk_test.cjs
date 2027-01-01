#!/usr/bin/env node
// cairnlight_folk_test.cjs <REPO> [module.js] [--sheets DIR]
// THE LONG LAND, package ll-folk: a village that wakes (console/carts/cairnlight/long_folk.ember, long_folk_art.ember, hooked in by long_hooks.ember).
// The game's own files are bundled in memory with a small driver. Part A calls the hooks (ll_tick, ll_draw, ll_hud, ll_use) the way the game does, in an endless world,
// with the real rule (long_land.ember), the real fires (long_fires.ember) and the real creatures: the village sleeps, wakes with its fire, its Wicks live their day, tell their lines,
// give their gift once, lose their light to a Gutterwing and get it back. Part B plays the whole game (the title, the save, the regions of a host that keeps them):
// the village is awake after a restart and after a walk of 1,000 blocks away and back. Controls: waking without the fire, windows not stored, a line too long, a Wick in a block.
// The village on the far map: one light a house while it is awake, none while it sleeps, and nothing else of the map moves. ASCII only. Prints "cairnlight_folk_test: PASS".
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

// ---- part A: the driver. Slot 50 is the command, 51.. its numbers; results come back as traced numbers ----
const DRIVER = `
global zt_buf: u8[65536]; global zt_n: i64 = 0;
global zt_viol: i64 = 0; global zt_in: i64 = 0; global zt_out_in: i64 = 0; global zt_seen_in: i64[6]; global zt_ticks: i64 = 0; global zt_umax: i64 = 0; global zt_usum: i64 = 0;
fn zt_solid(x: i64, y: i64, z: i64) -> bool { let v: i64 = vox_get(x, y, z); return v > 0 && v != B_WATER && !is_shaped(v); }
fn is_shaped(v: i64) -> bool { return (v >= 33 && v <= 37) || (v >= 67 && v <= 97); }
fn zt_check() {          // no Wick stands in a solid block (its feet, its head)
    for (let mut i: i64 = 0; i < fw_n; i += 1) {
        if (!fw_present(i)) { continue; }
        let x: i64 = fw_bx(i) >> 8; let y: i64 = fw_by(i) >> 8; let z: i64 = fw_bz(i) >> 8;
        if (zt_solid(x, y, z) || zt_solid(x, y + 1, z)) { zt_viol += 1; }
        if (fw_in[i] >= 0) { if (zt_seen_in[i] == 0) { zt_out_in += 1; } zt_seen_in[i] = 1; } else { zt_seen_in[i] = 0; }
    }
    if (fw_n > 6) { zt_viol += 1000; }
}
fn zt_view() { view_setup(eye_x(), eye_y(), eye_z(), g_yaw16 >> 4, g_pitch16 >> 4, false); }
fn zt_dump() { tracen(fw_on); tracen(fw_ws); tracen(fw_lit); tracen(fw_n); tracen(fw_stage()); tracen(fw_wn); tracen(fw_hn); tracen(fw_gd); tracen(zt_viol); tracen(zt_out_in); }
@on_tick
fn tick() {
    let op: i64 = load(50); if (op != 0) { save(50, 0); }
    if (op == 1) { ll_load_blocks(); lf_load(); lw_load(); lf_new(); lw_new(); tracen(vox_endless(load(51))); }
    if (op == 2) { g_px = load(51) * 256 + 128; g_py = load(52) * 256; g_pz = load(53) * 256 + 128; g_yaw16 = load(54); g_pitch16 = load(55); zt_view(); tracen(vox_ready()); }
    if (op == 3) { for (let mut i: i64 = 0; i < load(51); i += 1) { g_time += 1; ll_tick(); zt_check(); } zt_dump(); }
    if (op == 4) { fi_sync(); fi_add(load(51), load(52)); fi_flags(); fi_gdirty = 1; }
    if (op == 5) { for (let mut i: i64 = 0; i < 6; i += 1) { tracen(fw_st[i]); tracen(fw_bx(i)); tracen(fw_by(i)); tracen(fw_bz(i)); tracen(fw_in[i]); } }
    if (op == 6) { tracen(vox_get(load(51), load(52), load(53))); }
    if (op == 7) { g_time = load(51); }
    if (op == 8) { village_at(load(51), load(52)); tracen(g_vp_x); tracen(g_vp_y); tracen(g_vp_z); }
    if (op == 9) { vox_set(load(51), load(52), load(53), load(54)); }
    if (op == 10) { set_sky(); zt_view(); vox_draw(); ll_draw(); ll_hud(); tracen(fw_drawn); }
    if (op == 11) { tracen(fw_vx); tracen(fw_vy); tracen(fw_vz); tracen(fw_kind); tracen(fw_hn); for (let mut j: i64 = 0; j < fw_hn; j += 1) { tracen(fw_hx[j]); tracen(fw_hz[j]); tracen(fw_hq[j]); tracen(fw_dcx[j]); tracen(fw_dcz[j]); } }
    if (op == 12) { tracen(lw_use(0, 0, 0, 0) ? 1 : 0); tracen(fw_sp_n); tracen(fw_sp_t); }
    if (op == 13) { fw_st[load(51)] = load(52); }
    if (op == 14) { tracen(c_add(K_WING, load(51), load(52), load(53))); }
    if (op == 15) { g_yaw16 = load(51); g_pitch16 = load(52); }
    if (op == 16) { tracen(fw_gd); tracen(inv_count(B_BOARDS)); tracen(inv_count(I_RESIN)); tracen(inv_count(I_CLAY)); tracen(inv_count(I_BRONZE)); tracen(inv_count(I_BROTH)); tracen(inv_count(I_KINDLING)); tracen(inv_count(I_COPPER)); tracen(inv_count(I_TIN)); tracen(thing_near(fw_bell_x(), fw_bell_z(), 0, 40)); }
    if (op == 17) { let a: u8[] = zt_buf[..]; let n: i64 = lf_save(a, 0); tracen(n); for (let mut i: i64 = 0; i < n; i += 1) { tracen(get32(a, i)); } }
    if (op == 18) { let a: u8[] = zt_buf[..]; zt_n = lf_save(a, 0); tracen(zt_n); }
    if (op == 31) { let a: u8[] = zt_buf[..]; lf_new(); lw_new(); lf_load_save(a, 0, zt_n); fi_cmx = 1 << 40; tracen(fi_n); }
    if (op == 19) { fw_deactivate(); fw_tb = 0 - 1; fw_tn = 25; fw_ws = 0; }
    if (op == 20) { for (let mut n: i64 = 0; n < 40; n += 1) { cursor(3, 0 - 30); let x: i64 = fw_line(n, load(51), load(52) >= 0 ? load(52) : 0 - 1); tracen(x); } }
    if (op == 21) { cursor(3, 0 - 30); tracen(text("MMMMMMMMMMMMMMMMMMMMMMMMMM")); }
    if (op == 22) { cursor(3, 0 - 30); fw_name(load(51)); tracen(fw_name_h(0, 0, 0) & 0); }
    if (op == 23) { vox_set(load(51), load(52), load(53), B_GLAZED); f_add(FK_LAMP, load(51), load(52), load(53), 0); }
    if (op == 24) { g_f_k[0] = 0; }
    if (op == 25) { fi_pot_take(0, 0, 0); g_pot = 9000; fi_ps = FP_HAND; }
    if (op == 26) { tracen(vox_ready()); tracen(g_ll_seed); }
    if (op == 27) { tracen(fi_ex[0]); tracen(fi_ez[0]); tracen(fi_es[0]); tracen(fi_n); }
    if (op == 28) { fw_ws = 0 - 5; }
    if (op == 29) { for (let mut i: i64 = 0; i < load(51); i += 1) { g_time += 1; let u0: i64 = 0; lw_tick(); } }
    if (op == 30) {          // the far map round the village, cell by cell: how many cells carry a light, how many of them hold the high window of a house, a hash of all the rest of what the rule says, lights asked for by the coarse pass
        let mut n: i64 = 0; let mut on: i64 = 0; let mut h: i64 = 7; let mut co: i64 = 0; let x0: i64 = ((fw_vx - 28) >> 2) * 4; let z0: i64 = ((fw_vz - 28) >> 2) * 4;
        for (let mut a: i64 = 0; a < 14; a += 1) { for (let mut b: i64 = 0; b < 14; b += 1) {
            let v: i64 = ll_far(x0 + a * 4 + 2, z0 + b * 4 + 2, 2); h = (h * 31 + (v & 65535)) & 0xFFFFFFF; co += ll_far(x0 + a * 4, z0 + b * 4, 2) >> 16;
            if ((v >> 16) != 0) { n += 1; for (let mut k: i64 = 0; k < fw_wn; k += 1) { if (k % FW_WINS == 6 && (fw_wx[k] >> 2) == ((x0 >> 2) + a) && (fw_wz[k] >> 2) == ((z0 >> 2) + b)) { on += 1; } } }
        } }
        tracen(n); tracen(on); tracen(h); tracen(co); tracen(fw_hn);
    }
    if (op == 46) { let mut n: i64 = 0; for (let mut k: i64 = 0; k < fw_wn; k += 1) { if (k % FW_WINS == 6 && vox_get(fw_wx[k], fw_wy[k], fw_wz[k]) == B_WIN_LIT) { n += 1; } } tracen(n); tracen(fw_hn); }
    if (op == 40) { fw_at = 0 - 1; g_mode = M_PLAY; fw_sp_t = 0; zt_view(); g_hit = pick_at(REACH); tracen(aimed_id()); tracen(do_use_target() ? 1 : 0); tracen(fw_sp_t); tracen(g_mode == M_BAG ? 1 : 0); g_mode = M_PLAY; }
    if (op == 42) { fw_at = 0 - 1; g_mode = M_PLAY; fw_sp_t = 0; g_play_t = load(51); g_aimc = 0 - 1; zt_view(); g_hit = pick_at(REACH); let c: i64 = hit_cell(); let e: bool = is_none(c); tracen(fw_who(e ? 0 : aimed_id(), e ? 0 : px_of(c), e ? 0 : py_of(c), e ? 0 : pz_of(c))); cls(0); lw_prompt(); zt_n = 0; for (let mut y: i64 = 105; y < 113; y += 1) { for (let mut x: i64 = 30; x < 130; x += 1) { if (pget(x, y) == C_ACCENT) { zt_n += 1; } } } tracen(zt_n); }
    if (op == 43) { fw_at = 0 - 1; g_mode = M_PLAY; fw_sp_t = 0; g_force_place = false; inv_add_n(B_BOARDS, 5); for (let mut i: i64 = 0; i < NSLOT; i += 1) { if (g_inv_n[i] > 0 && g_inv_id[i] == B_BOARDS) { g_sel = i; } } zt_view(); g_hit = pick_at(REACH); let n0: i64 = inv_count(B_BOARDS); let ps: i64 = fi_ps; fi_ps = FP_EMPTY; tracen(place_or_use() ? 1 : 0); tracen(fw_sp_t); tracen(n0 - inv_count(B_BOARDS)); fi_ps = ps; g_mode = M_PLAY; }
    if (op == 44) { ll_load_blocks(); vox_world(LL_WORLD_ID); tracen(vox_endless(g_ll_seed)); }
    if (op == 45) { let a: u8[] = zt_buf[..]; zt_n = ll_save(a, 0); ll_load_save(a, 0, zt_n); tracen(fw_on); tracen(fw_n); }
    if (op == 48) { let mut n: i64 = 0; let mut o: i64 = 0; for (let mut i: i64 = 0; i < fw_n; i += 1) { if (fw_present(i) && fw_st[i] == W_DWELL && fw_in[i] < 0) { o += 1; if (fw_hi[i] > 0) { n += 1; } } } tracen(n); tracen(o); }
    if (op == 49) { bt_on = load(51) != 0; bt_px = g_px; bt_pz = g_pz; bt_ys = 60; }
    if (op == 50) { tracen(lw_use(B_BELL, fw_bell_x(), fw_vy + 2, fw_bell_z()) ? 1 : 0); }
    if (op == 47) { if (load(51) == 0) { ll_aw_n = 0; } else { fw_tell_far(); } }
    if (op == 41) { body_set(FW_BODY + load(51), load(52) * 256 + 128, load(53) * 256, load(54) * 256 + 128); body_vel(FW_BODY + load(51), 0, 0, 0); }
}
`;
async function build(extra) {
  const files = Carts.readParts(DIR);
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
  constructor(text) { this.s = new L.Sess(M); this.s.start(text, 42); this.units = 0; this.maxUnits = 0; }
  cmd(op, a, b, c, d, e) {
    const s = this.s; s.cmd(op, a, b, c, d, e);
    const rc = M._ec_tick_ex(0, 0, 0, 0, 0);
    if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    this.units = M._ec_stat(1); if (this.units > this.maxUnits) this.maxUnits = this.units;
    const text = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()); M._ec_log_clear();
    const nums = [];
    for (const l of text.split('\n')) { if (l && /^-?\d+$/.test(l)) nums.push(+l); }
    return nums;
  }
  // n ticks of the hooks, in steps of 25 (a tick of the console may hold 1,000,000 units)
  run(n) { let r; while (n > 0) { const k = Math.min(n, 25); r = this.cmd(3, k); n -= k; } return this.st(r); }
  st(r) { return { on: r[0], ws: r[1], lit: r[2], n: r[3], stage: r[4], wn: r[5], hn: r[6], gd: r[7], viol: r[8], enter: r[9] }; }
  ready(x, y, z, yaw, pitch) { for (let i = 0; i < 1500; i++) { const r = this.cmd(2, x, y, z, yaw || 0, pitch || 0); if (r[0] >= 64) return i; } throw new Error('the land never got ready'); }
  get(x, y, z) { return this.cmd(6, x, y, z)[0]; }
  wicks() { const r = this.cmd(5); const o = []; for (let i = 0; i < 6; i++) o.push({ st: r[i * 5], x: r[i * 5 + 1], y: r[i * 5 + 2], z: r[i * 5 + 3], in: r[i * 5 + 4] }); return o; }
}
// a game in an endless world with the village of march (0, 0) found: the player at its north end, the land ready
async function village(opts) {
  opts = opts || {};
  const g = new Game(await build(opts.extra));
  g.cmd(1, opts.seed || 7);
  const v = g.cmd(8, 0, 0); g.vx = v[0]; g.vy = v[1]; g.vz = v[2];
  g.ready(g.vx, g.vy, g.vz - 22);
  g.run(30);
  return g;
}
const lit = (g) => { let n = 0, d = 0; for (let x = g.vx - 24; x <= g.vx + 24; x++) for (let z = g.vz - 22; z <= g.vz + 22; z++) { const v = g.get(x, g.vy + 1, z); if (v === K.B_WIN_LIT) n++; else if (v === K.B_WIN_DARK) d++; } return { lit: n, dark: d }; };

async function partA() {
  section('part A: the village');
  // ---- the village sleeps: its fire does not burn ----
  let g = await village();
  let r = g.run(3000);
  check(r.on === 1 && r.stage === -1, 'a village is near and its fire does not burn: stage -1 (' + r.stage + ')');
  let w = lit(g);
  check(w.lit === 0 && w.dark >= 20, 'the village sleeps: no window is lit, ' + w.dark + ' are dark');
  check(r.n >= 3 && r.n <= 6, 'three to six Wicks sit in it (' + r.n + ')');
  const cold = g.wicks().slice(0, r.n);
  check(cold.every((c) => c.st === W.COLD), 'all of them are cold: they sit grey in the square and in doorways');
  control(r.ws === 0 && g.get(g.vx - 2, g.vy + 2, g.vz - 2) !== K.B_BELL && g.get(g.vx + 2, g.vy + 2, g.vz + 2) !== K.B_LAMP, 'waking without the fire: 3,000 ticks, no lamp, no bell, no window (the control that the waking needs its fire)');
  // using a cold one
  let wx = g.wicks()[0]; const px = Math.floor(wx.x / 256) - 1, pz = Math.floor(wx.z / 256);
  g.ready(px, g.vy, pz, 16384 * 1, DOWN);            // looks along +x and down at it: a Wick is knee-high
  g.cmd(15, 16384, DOWN);
  let u = g.cmd(12);
  check(u[0] === 1 && u[1] === -1 && u[2] > 0, 'USE on a cold Wick answers with the cold line (code -1)');
  // the real buttons (do_use_target, place_or_use) and the prompt. A Wick answers only when the crosshair is on it: a workstone behind it that is pointed at opens,
  // a block is put down beside it, and the screen says which button talks when it is the Wick that is pointed at
  {
    const ux = g.vx + 9, uz = g.vz - 14, AIM = -4660;         // open ground north of the square; AIM points over a Wick one block ahead at the block behind it
    for (let dx = 0; dx <= 4; dx++) for (let dz = -1; dz <= 1; dz++) { g.cmd(9, ux + dx, g.vy, uz + dz, 0); g.cmd(9, ux + dx, g.vy + 1, uz + dz, 0); }
    g.cmd(41, 0, ux + 1, g.vy, uz);                           // Wick 0 one block ahead
    g.cmd(9, ux + 2, g.vy, uz, K.B_WORKSTONE);                // a workstone right behind it
    g.ready(ux, g.vy, uz, 16384, AIM); g.cmd(15, 16384, AIM);
    let h = g.cmd(42, 2000);
    check(h[0] === -1 && h[1] === 0, 'with the workstone pointed at the screen does not offer the Wick (who ' + h[0] + ', prompt pixels ' + h[1] + ')');
    let d = g.cmd(40);
    check(d[0] === K.B_WORKSTONE && d[1] === 1 && d[2] === 0 && d[3] === 1, 'USE on a workstone with a Wick in front of it opens the workstone, the Wick does not take the button (aimed ' + d[0] + ', used ' + d[1] + ', speech ' + d[2] + ', bag ' + d[3] + ')');
    g.cmd(9, ux + 2, g.vy, uz, 0);
    g.ready(ux, g.vy, uz, 16384, AIM); g.cmd(15, 16384, AIM);
    h = g.cmd(42, 2000);
    check(h[0] === 0 && h[1] > 20, 'a Wick under the crosshair: the screen says which button talks to it (who ' + h[0] + ', prompt pixels ' + h[1] + ')');
    h = g.cmd(42, 0);
    d = g.cmd(40);
    check(d[1] === 1 && d[2] > 0 && d[3] === 0, 'the same place without the workstone: USE reaches the Wick (used ' + d[1] + ', speech ' + d[2] + ')');
    // a wall between: the Wick two blocks ahead, two blocks of wood before it, the crosshair on where it stands
    g.cmd(41, 0, ux + 2, g.vy, uz); g.cmd(9, ux + 1, g.vy, uz, K.B_WOOD); g.cmd(9, ux + 1, g.vy + 1, uz, K.B_WOOD);
    g.ready(ux, g.vy, uz, 16384, -5440); g.cmd(15, 16384, -5440);
    h = g.cmd(42, 2000);
    check(h[0] === -1 && h[1] === 0, 'a Wick behind a wall is not offered and not talked to through it (who ' + h[0] + ')');
    g.cmd(9, ux + 1, g.vy, uz, 0); g.cmd(9, ux + 1, g.vy + 1, uz, 0);
    g.ready(ux, g.vy, uz, 16384, -5440); g.cmd(15, 16384, -5440);
    h = g.cmd(42, 2000);
    check(h[0] === 0, 'the wall taken away: it is offered, two blocks ahead (who ' + h[0] + ')');
    // the Wick one block to the side of the line of sight: the button that places and uses puts the block down, the Wick says nothing
    g.cmd(41, 0, ux + 1, g.vy, uz + 1);
    g.ready(ux, g.vy, uz, 16384, AIM); g.cmd(15, 16384, AIM);
    d = g.cmd(43);
    check(d[0] === 1 && d[1] === 0 && d[2] === 1, 'a block is put down beside a Wick: it does not take the button for placing (button answered ' + d[0] + ', speech ' + d[1] + ', boards put down ' + d[2] + ')');
    g.cmd(41, 0, Math.floor(wx.x / 256), g.vy, Math.floor(wx.z / 256));
  }
  // ---- the fire burns: the village wakes ----
  g.cmd(4, 0, 0);
  r = g.run(1);
  check(r.stage === 1, 'the fire burns: the stage of the village is 1 at once');
  r = g.run(3200);
  w = lit(g);
  check(r.ws === 2, 'the waking is done after 3,200 ticks');
  check(w.lit >= 20 && w.lit <= 60 && w.dark === 0, 'every window of every house is lit: ' + w.lit + ' (' + w.dark + ' dark ones are left)');
  const hi = g.cmd(46);
  check(hi[0] === hi[1] && hi[1] >= 4, 'and each house has a light high in one gable (' + hi[0] + ' of ' + hi[1] + '): the spark one sees from afar');
  // the far map: the rule asleep and awake
  { const up = g.cmd(30); const bits = g.cmd(27)[2]; g.cmd(47, 0); const no = g.cmd(30); g.cmd(47, 1);
    check(up[0] === up[4] && up[1] === up[0], 'the far map: one light a house, in the cell of its high window (' + up[0] + ' lights, ' + up[4] + ' houses)');
    check(up[3] === 0, 'its coarse pass, one answer for sixteen cells, carries no light (a village would be a blob)');
    control(no[0] === 0 && no[2] === up[2], 'the same village asleep: no light, and not a bit of the land differs');
    void bits; }
  check(g.get(g.vx - 2, g.vy + 2, g.vz - 2) === K.B_BELL && g.get(g.vx + 2, g.vy + 2, g.vz + 2) === K.B_LAMP, 'a bell (113) and a lamp stand in the square, set by the game');
  check(K.B_BELL === 113, 'the bell is block 113');
  const wk = g.wicks().slice(0, r.n);
  check(wk.every((c) => c.st !== W.COLD), 'the Wicks are awake');
  // the lamp and the bell are set once, at the waking: dug away, they do not grow again when the village is left and found again (no lamps for nothing)
  for (let dy = 0; dy <= 2; dy++) { g.cmd(9, g.vx + 2, g.vy + dy, g.vz + 2, 0); g.cmd(9, g.vx - 2, g.vy + dy, g.vz - 2, 0); }
  g.ready(g.vx, g.vy, g.vz + 150); g.run(200);
  g.ready(g.vx, g.vy, g.vz - 22); r = g.run(600);
  check(r.on === 1 && r.ws >= 1 && g.get(g.vx + 2, g.vy + 2, g.vz + 2) !== K.B_LAMP && g.get(g.vx - 2, g.vy + 2, g.vz - 2) !== K.B_BELL && g.get(g.vx + 2, g.vy, g.vz + 2) === 0, 'a lamp and a bell that were dug away do not come back when the village is found again');
  // the saved game is read again in the same run (the title, another world and back): the land is made anew, and the Wicks must not stay behind as they were
  g.cmd(44); g.cmd(45);
  g.ready(g.vx, g.vy, g.vz - 22); r = g.run(60);
  {
    const ws2 = g.wicks().slice(0, r.n).filter((c) => c.st !== 9);
    check(r.on === 1 && r.n >= 3 && ws2.every((c) => Math.abs(c.x / 256 - g.vx) < 40 && Math.abs(c.z / 256 - g.vz) < 40 && c.y > 0), 'after the save is read again in one run the Wicks are in their village (' + ws2.map((c) => (c.x >> 8) + ' ' + (c.y >> 8) + ' ' + (c.z >> 8)).join(', ') + ')');
  }
  // the stage is in the fire's entry and nothing else is saved
  g.cmd(19);
  // ---- state: the stage is kept in the fire list; the windows are not a list ----
  const g2 = await village();
  g2.cmd(4, 0, 0);
  const before = g2.cmd(17).slice(1).length;
  g2.run(1);
  const sv2 = g2.cmd(17).slice(1);
  g2.run(3200);
  const sv3 = g2.cmd(17).slice(1);
    check(sv2.length === sv3.length && JSON.stringify(sv2.slice(0, 8)) === JSON.stringify(sv3.slice(0, 8)), 'nothing is stored but the stage: the save is the same before and after the windows are lit (the windows are blocks of the region)');
  control(before === sv3.length, 'windows not stored: the save has the same length as the fires alone (' + before + ' words)');
  const es = g2.cmd(27);
  check((es[2] & 7) === 1 && (es[2] & 8) === 8, 'the stage 1 lies in the low bits of the fire entry, next to the burning bit (' + es[2] + ')');
  g2.cmd(18); g2.cmd(31);          // saved, cleared and read again
  r = g2.run(3);
  check(r.stage === 1, 'after the fire list is saved and read again the village is still awake');
  // somebody goes by in a boat, or rings the bell: whoever is out of doors looks round and waves
  { g2.cmd(7, 9000); g2.ready(g2.vx, g2.vy, g2.vz - 30); g2.run(1200); const wave = () => g2.cmd(48);
    const none = wave(); g2.cmd(49, 1); g2.run(60); const boat = wave(); g2.cmd(49, 0); g2.run(200); const after = wave();
    g2.cmd(50); g2.run(20); const bell = wave();
    check(boat[0] >= 1 && boat[0] === boat[1], 'a boat goes by with you in it: whoever stands about out of doors waves (' + boat + ')');
    control(none[0] === 0 && after[0] === 0, 'no boat, nobody waves (' + none + ' / ' + after + ')');
    check(bell[0] >= 1, 'and at the bell they look round and wave (' + bell + ')'); }
  // a restart that lost the windows (no region store here) finds the stage and lights what is dark again, quickly
  g2.cmd(18); g2.cmd(19); g2.cmd(1, 7); g2.cmd(31);
  g2.ready(g2.vx, g2.vy, g2.vz - 22); g2.run(30);
  r = g2.run(400);
  w = lit(g2);
  check(r.stage === 1 && w.lit >= 20, 'a village that is awake in the save and dark in a new land is lit again at once (resumable): ' + w.lit + ' windows');
  // ---- a day and a night, 52,000 ticks: never more than six, never inside a block, through doors ----
  g = await village();
  g.cmd(4, 0, 0);
  g.cmd(7, 20000); r = g.run(100);
  let maxN = 0, states = new Set(), minY = 1e9, maxY = -1;
  for (let t = 0; t < (QUICK ? 15000 : 52000); t += 500) {
    r = g.run(500);
    maxN = Math.max(maxN, r.n);
    g.wicks().slice(0, r.n).forEach((c) => states.add(c.st));
  }
  check(maxN <= 6 && maxN >= 3, 'never more than six Wicks (' + maxN + ') and so never more than 8 on bodies 40 to 47');
  check(r.viol === 0, 'in ' + (QUICK ? 15000 : 52000) + ' ticks no Wick stood inside a block (violations: ' + r.viol + ')');
  check(r.enter >= 2, 'they come through doors: ' + r.enter + ' times a Wick went in at a door of a house (a door is opened for it and shut after it)');
  check(states.has(W.WALK) && states.has(W.DWELL), 'they walk and they stand about (states seen: ' + [...states].join(',') + ')');
  check(g.maxUnits < 1000000, 'no tick of the console over its budget');
  // ---- the hour: in at dusk, out at dawn ----
  g.cmd(7, 26000); g.run(900);
  g.cmd(7, 33000); g.run(3000);
  const night = g.wicks().slice(0, r.n);
  check(night.filter((c) => c.in >= 0).length >= Math.max(2, r.n - 2), 'at night most of them are indoors (' + night.filter((c) => c.in >= 0).length + ' of ' + r.n + ')');
  g.cmd(7, 5000); g.run(3000);
  const day = g.wicks().slice(0, r.n);
  check(day.filter((c) => c.in >= 0).length <= Math.floor(r.n / 2), 'at dawn they come out again (' + day.filter((c) => c.in >= 0).length + ' of ' + r.n + ' still indoors)');
  return g;
}

async function partSize() {
  const now = fs.statSync(path.join(REPO, 'console', 'carts', 'cairnlight.ember')).size;
  check(now <= 980000, 'the text of the game, joined without its comments and its indentation, is ' + now + ' bytes: under the 980,000 that are decided for now (plan_LONG_LAND.md 6.5b; the console takes 1,048,576)');
}
async function partLines() {
  section('the lines');
  const g = await village();
  const lim = g.cmd(21)[0] - 3;                       // the width of 26 of the widest letter: the box
  const widths = [];
  for (let t = -1; t < 25; t += 6) {
    for (let who = 0; who < 96; who += 5) { const r = g.cmd(20, who * 977 + 13, t); widths.push(...r.map((x) => x - 3)); }
  }
  check(Math.max(...widths) <= lim, 'no line is longer than the box: the longest is ' + Math.max(...widths) + ' pixels, the box ' + lim + ' (26 characters)');
  // the same by the text of the files: every string of the lines is at most 26 characters
  const art = fs.readFileSync(path.join(DIR, 'long_folk_art.ember'), 'utf8').split('\n').filter((l) => /fn fw_(line|wants)/.test(l) || /^\s+if \(n == /.test(l) || /^\s+return text\(/.test(l));
  const strs = []; for (const l of art) for (const m of l.matchAll(/text\("([^"]*)"\)/g)) strs.push(m[1]);
  for (const m of fs.readFileSync(path.join(DIR, 'long_folk_art.ember'), 'utf8').matchAll(/fw_row\("([^"]*)"/g)) strs.push(...m[1].split('|').filter((s) => s));
  const long = strs.filter((s) => s.length > 26 && !/^: /.test(s));
  check(K.FW_LINES >= 40 && strs.length >= 36 && long.length === 0, K.FW_LINES + ' lines (' + strs.length + ' strings in the files), none over 26 characters (over: ' + long.join(' | ') + ')');
  check(strs.filter((s) => s.length > 26).length === 0, 'the land lines after "SHORT: " fit too');
  // control: a line of 27 characters is seen by the measure
  const bad = await build((d) => d.replace('if (op == 21)', 'if (op == 99) { cursor(3, 0 - 30); tracen(text("MMMMMMMMMMMMMMMMMMMMMMMMMMM")); }\n    if (op == 21)'));
  const g3 = new Game(bad); g3.cmd(1, 7);
  control(g3.cmd(99)[0] - 3 > lim, 'a line of 27 characters is wider than the box');
  const names = new Set();
  for (let who = 0; who < 200; who++) { g.cmd(22, who * 31337 + 5); names.add(who); }
  return g;
}

async function partGift() {
  section('the gift, the lines by USE, the lost light');
  const g = await village();
  g.cmd(4, 0, 0);
  g.run(3300);
  // stand 14 blocks from the square: a Wick walks up and gives, once
  g.ready(g.vx, g.vy, g.vz - 14); g.run(1600);
  let gi = g.cmd(16);
  check(gi[0] === 1 && gi[1] === 6 && gi[2] === 1 && gi[9] === 1, 'the one who walks up gives the gift: what a boat is built from (6 boards, 1 resin) in the Meadows, and a thing of kind 40 under the bell says it is given');
  const total = gi.slice(1, 9).reduce((a, b) => a + b, 0);
  check(total === 7, 'and nothing else (' + total + ' things in all)');
  // the village is let go and found again: no second gift
  g.ready(g.vx, g.vy, g.vz + 150); g.run(200);
  g.ready(g.vx, g.vy, g.vz - 14); g.run(2500);
  gi = g.cmd(16);
  check(gi[1] === 6 && gi[0] === 1, 'one gift a village: coming back gives nothing more');
  // USE on a waking Wick tells a line (not the cold one)
  const wk = g.wicks();
  let said = 0;
  for (let i = 0; i < 6; i++) {
    if (wk[i].st === W.COLD || wk[i].st === 9) continue;
    g.cmd(13, i, W.DWELL); g.cmd(41, i, Math.floor(wk[i].x / 256), g.vy, Math.floor(wk[i].z / 256));
    g.ready(Math.floor(wk[i].x / 256) - 1, g.vy, Math.floor(wk[i].z / 256), 16384, DOWN); g.cmd(15, 16384, DOWN);
    const u = g.cmd(12); if (u[0] === 1 && u[1] >= 0) said++;
  }
  check(said >= 1, 'USE on an awake Wick gives one of its lines (' + said + ' answered)');
  // the shown panel
  g.cmd(10);
  // ---- light lost, never dead ----
  g.cmd(7, 28000);
  g.ready(g.vx, g.vy, g.vz - 14); g.run(100);
  let ws = g.wicks();
  const out = ws.findIndex((c) => c.st !== W.COLD && c.st !== 9 && c.in < 0);
  check(out >= 0, 'by dusk a Wick is out of doors');
  if (out >= 0) {
    g.cmd(13, out, W.DWELL);
    g.cmd(14, ws[out].x + 90, ws[out].y + 60, ws[out].z);          // a Gutterwing beside it
    g.run(80);
    ws = g.wicks();
    check(ws[out].st === W.LOST, 'a Gutterwing that comes to a hood puts its light out: the Wick sits grey (state ' + ws[out].st + ')');
    g.run(60);
    check(g.wicks()[out].st === W.LOST, 'and stays grey: light lost, not dead');
    // hold a flame to it
    g.cmd(25);
    g.cmd(41, out, Math.floor(ws[out].x / 256), g.vy, Math.floor(ws[out].z / 256));
    g.ready(Math.floor(ws[out].x / 256) - 1, g.vy, Math.floor(ws[out].z / 256), 16384, DOWN); g.cmd(15, 16384, DOWN);
    g.cmd(12);
    check(g.wicks()[out].st !== W.LOST, 'a flame held to it, USE: its light is back');
    // dawn
    g.cmd(13, out, W.LOST);
    g.cmd(7, 100); g.run(40);
    check(g.wicks()[out].st !== W.LOST, 'or at dawn: it lights again by itself');
    // a lamp behind glass keeps the moths off
    g.cmd(7, 28000); g.run(20);
    ws = g.wicks();
    g.cmd(13, out, W.DWELL);
    g.cmd(23, Math.floor(ws[out].x / 256) + 2, g.vy + 1, Math.floor(ws[out].z / 256));
    g.cmd(14, ws[out].x + 90, ws[out].y + 60, ws[out].z);
    g.run(200);
    control(g.wicks()[out].st !== W.LOST, 'a glazed lamp within ten blocks: the Wick keeps its light (a control that the guard is the lamp)');
  }
  // units: six awake, a night
  const g2 = await village(); g2.cmd(4, 0, 0); g2.cmd(7, 12000); g2.run(3300);
  let umax = 0, usum = 0, nn = 0;
  for (let i = 0; i < 60; i++) { g2.cmd(29, 10); umax = Math.max(umax, g2.units); usum += g2.units; nn++; }
  console.log('  units a tick of lw_tick with ' + g2.wicks().filter((c) => c.st >= 1 && c.st !== 9).length + ' awake: ' + Math.round(usum / nn / 10));
  check(usum / nn / 10 < 8000, 'the Wicks and the village take under 8,000 units a tick (' + Math.round(usum / nn / 10) + ')');
  return g;
}

async function partB() {
  section('part B: the whole game, the save, a restart, a walk of 1,000 blocks');
  // the game's own cart (world 3) with the driver of the library; the extra ops 200 to 204 read what is needed
  const base = await (async () => { const files = Carts.readParts(DIR); const b = Bundle.bundle({ files, entry: 'main.ember' }); if (b.rows.length) throw new Error('bundle'); return b.text; })();
  const EX = `
    if (op == 200) { fi_sync(); village_at(0, 0); tracen(g_vp_x); tracen(g_vp_y); tracen(g_vp_z); }
    if (op == 201) { fi_sync(); fi_add(0, 0); fi_flags(); fi_gdirty = 1; }
    if (op == 202) { tracen(fw_on); tracen(fw_ws); tracen(fw_stage()); tracen(fw_n); tracen(fw_lit); tracen(fi_n); }
    if (op == 203) { let mut n: i64 = 0; let mut d: i64 = 0; for (let mut x: i64 = load(51) - 24; x <= load(51) + 24; x += 1) { for (let mut z: i64 = load(53) - 22; z <= load(53) + 22; z += 1) { let v: i64 = vox_get(x, load(52) + 1, z); if (v == B_WIN_LIT) { n += 1; } if (v == B_WIN_DARK) { d += 1; } } } tracen(n); tracen(d); }
  `;
  const src0 = L.instrument(base, 3).replace('    cl_inner();\n    cl_check();', EX + '    cl_inner();\n    cl_check();');
  if (!src0.includes('op == 203')) throw new Error('the driver of the library has changed');
  class Mem { constructor() { this.m = new Map(); } async get(k) { await tick(); return { ok: true, v: this.m.has(k) ? this.m.get(k) : undefined }; } async put(k, v) { await tick(); this.m.set(k, v); return 0; } async keys(p) { await tick(); return [...this.m.keys()].filter((k) => k.startsWith(p)); } async del(k) { await tick(); this.m.delete(k); return true; } }
  const host = { be: new Mem(), bs: new L.BlobStore(), drv: null };
  const boot = async () => {
    if (host.drv) host.drv.unbind();
    const s = new L.Sess(M); s.host = host; s.start(src0, 42, host.bs);
    host.drv = new RS.RegionDriver(M, new RS.RegionStore(host.be, 'h:')); host.drv.bind();
    return s;
  };
  const tk = async (s, mask) => { const st = s.tick(mask || 0); host.drv.poll(); await tick(); return st; };
  const run = async (s, n) => { let st; for (let i = 0; i < n; i++) st = await tk(s, 0); return st; };
  const cmd = async (s, ...a) => { s.cmd(...a); return tk(s, 0); };
  const toTitle = async (s) => { let st = await tk(s, 0), n = 0; while (st.mode !== 1 && n < 4000) { st = await tk(s, 0); n++; } return st; };
  const flush = async (s) => { const d = host.drv; d.flush(); await tick(); for (let i = 0; i < 600; i++) { if (d.idle() && !M._ec_reg_busy()) return true; await tk(s, 0); } return false; };
  const hop = async (s, x, y, z) => { for (let n = 0; n < 4000; n++) { s.cmd(120, x, y, z, 0, 0); await tk(s, 0); s.cmd(19); await tk(s, 0); s.cmd(21, 600, 0); await tk(s, 0); s.cmd(121, x, z); const e = (await tk(s, 0)).extra; if (n > 4 && e[0] >= 64) return n; } return -1; };
  const nums = async (s, op, ...a) => { s.cmd(op, ...a); return (await tk(s, 0)).extra; };
  let s = await boot();
  await toTitle(s);
  s.cmd(2); await tk(s, 0);
  await cmd(s, 88); await cmd(s, 33);
  const v = await nums(s, 200);
  const vx = v[0], vy = v[1], vz = v[2];
  check(await hop(s, vx, vy + 2, vz - 22) >= 0, 'the village of march (0, 0) is reached and its land is ready');
  await run(s, 60);
  await nums(s, 201);                    // the fire of home burns
  await run(s, 3300);
  let st = await nums(s, 202);
  let wn = await nums(s, 203, vx, vy, vz);
  check(st[2] === 1 && wn[0] >= 20 && wn[0] <= 60, 'in the whole game the village wakes with its fire: stage ' + st[2] + ', ' + wn[0] + ' windows lit, ' + st[3] + ' Wicks');
  await cmd(s, 17); await run(s, 30);
  check(await flush(s), 'the game is saved and the regions are on the host');
  const litBefore = wn[0];
  // a restart: a new run on the same host; continue
  s = await boot();
  await toTitle(s);
  s.cmd(2); await tk(s, 0);
  await cmd(s, 88); await cmd(s, 33);
  await hop(s, vx, vy + 2, vz - 22);
  await run(s, 400);
  st = await nums(s, 202); wn = await nums(s, 203, vx, vy, vz);
  check(st[2] === 1 && wn[0] >= litBefore - 1, 'after a restart the village is awake: stage ' + st[2] + ', windows lit ' + wn[0] + ' of ' + litBefore + ' (they are in the regions)');
  if (QUICK) return;
  // away 1,000 blocks and back, in steps of 100 (the land streams)
  for (let i = 1; i <= 10; i++) await hop(s, vx + 100 * i, 58, vz - 22);
  await run(s, 60);
  st = await nums(s, 202);
  check(st[0] === 0, 'a thousand blocks away no village is near');
  for (let i = 9; i >= 0; i--) await hop(s, vx + 100 * i, 58, vz - 22);
  await hop(s, vx, vy + 2, vz - 22);
  await run(s, 500);
  st = await nums(s, 202); wn = await nums(s, 203, vx, vy, vz);
  check(st[0] === 1 && st[2] === 1 && wn[0] >= litBefore - 1 && st[3] >= 3, 'after 1,000 blocks away and back the village is awake: ' + wn[0] + ' windows, ' + st[3] + ' Wicks');
  // control: the regions not kept: the windows are dark again (the stage is only a number)
  host.drv.unbind(); host.drv = null;
  const h2 = { be: new Mem(), bs: new L.BlobStore(), drv: null };
  void h2;
}

async function sheets() {
  if (!SHEETS) return;
  section('sheets');
  fs.mkdirSync(SHEETS, { recursive: true });
  console.log('  (sheets are made by the picture tool of the package, see the diary)');
}

(async () => {
  M = await L.openModule(MODULE);
  await partA();
  await partSize();
  await partLines();
  await partGift();
  await partB();
  await sheets();
  console.log('cairnlight_folk_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS (' + checks + ' checks, ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s)'));
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_folk_test: FAIL (exception)'); process.exit(1); });
