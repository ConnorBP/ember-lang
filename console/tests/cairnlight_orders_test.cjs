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
fn zt_ob() {
    tracen(ob_av); tracen(ob_pan); tracen(ob_tk_v); tracen(ob_tk_g); tracen(ob_filled); tracen(ob_board ? 1 : 0); tracen(ob_phase()); tracen(ob_av >= 0 ? ob_vload[ob_av] : 0 - 1);
    tracen(ob_av >= 0 ? ob_vstep[ob_av] : 0 - 1); tracen(ob_av >= 0 ? ob_vlink[ob_av] : 0 - 1); tracen(ob_av >= 0 ? ob_vblk[ob_av] : 0 - 1); tracen(ob_built); tracen(ob_taken); tracen(fw_stage());
    tracen(ob_og[0]); tracen(ob_og[1]); tracen(ob_og[2]); tracen(ob_od[0]); tracen(ob_od[1]); tracen(ob_od[2]);
}
@on_tick
fn tick() {
    let op: i64 = load(50); if (op != 0) { save(50, 0); }
    if (op == 1) { ll_load_blocks(); ld_load(); lf_load(); lw_load(); lf_new(); lw_new(); ld_new(); ob_new(); tracen(vox_endless(load(51))); }
    if (op == 2) { g_px = load(51) * 256 + 128; g_py = load(52) * 256; g_pz = load(53) * 256 + 128; g_yaw16 = load(54); g_pitch16 = load(55); zt_view(); tracen(vox_ready()); }
    if (op == 3) { for (let mut i: i64 = 0; i < load(51); i += 1) { g_time += 1; g_play_t += 1; ll_tick(); } zt_dump(); }
    if (op == 4) { fi_sync(); fi_add(load(51), load(52)); fi_flags(); fi_gdirty = 1; }
    if (op == 6) { tracen(vox_get(load(51), load(52), load(53))); }
    if (op == 7) { g_time = load(51); }
    if (op == 8) { village_at(load(51), load(52)); tracen(g_vp_x); tracen(g_vp_y); tracen(g_vp_z); }
    if (op == 9) { vox_set(load(51), load(52), load(53), load(54)); }
    if (op == 60) { zt_dump(); }
    if (op == 61) { ld_dug(load(51), load(52), load(53), load(54)); zt_dump(); }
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
    if (op == 76) { g_py = load(51) * 256; g_ground = 0; }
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
  cmd(op, a, b, c, d, e, f, h) {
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
  ob(r) { return { av: r[0], pan: r[1], tkv: r[2], tkg: r[3], filled: r[4], board: r[5], phase: r[6], loads: r[7], step: r[8], link: r[9], blk: r[10], built: r[11], taken: r[12], stage: r[13], og: r.slice(14, 17), od: r.slice(17, 20) }; }
  ready(x, y, z, yaw, pitch) { for (let i = 0; i < 1500; i++) { const r = this.cmd(2, x, y, z, yaw || 0, pitch || 0); if (r[0] >= 64) return i; } throw new Error('the land never got ready'); }
  get(x, y, z) { return this.cmd(6, x, y, z)[0]; }
}
async function village(opts) {
  opts = opts || {};
  const g = new Game(await build(opts.extra));
  g.cmd(1, opts.seed || 7);
  const v = g.cmd(8, 0, 0); g.vx = v[0]; g.vy = v[1]; g.vz = v[2];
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
  // controls: the same block in a land that is not its own counts for nothing
  { const [mx, mz] = lands[1]; g.cmd(62, mx, mz); let r = g.ld(g.cmd(61, 1, 0, 0, 0)); const before = r.cnt[0]; r = g.ld(g.cmd(61, 1, 0, 0, 0));    // turf in the Emberwood
    control(r.cnt[0] === before && r.good === -1, 'turf cut in the Emberwood is not grain'); }
  // with the pot in the hands the load lies at the feet (both arms for one thing)
  { g.cmd(81); const [mx, mz] = lands[7]; const fb = g.cmd(62, mx, mz); g.ready(fb[1], fb[2] - 12, fb[3] - 3); g.run(5); g.cmd(63, -1, 0); let r;
    for (let i = 0; i < 8; i++) r = g.ld(g.cmd(61, 99, 0, 0, 0)); r = g.ld(g.cmd(61, 111, 0, 0, 0));
    check(r.good === -1 && r.near >= 1, 'with the pot in the hands the load is made at the feet (' + r.near + ' lying near)'); g.cmd(74); }
}
(async () => {
  M = await L.openModule(MODULE);
  await partLoads();
  console.log('cairnlight_orders_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS (' + checks + ' checks, ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s)'));
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_orders_test: FAIL (exception)'); process.exit(1); });
