#!/usr/bin/env node
// cairnlight_fires_test.cjs <REPO> <module.js> [--sheets DIR]
// THE LONG LAND, package ll-fires: the fires (console/carts/cairnlight/long_fires.ember, long_fires_hud.ember). The game's own files are bundled in memory, the two
// fire files and their stubs (stubs_ll-fires.ember: what ll-land and ll-game give) are imported after them, and a small driver sets the player, the clock, the
// warmth and the satchel and calls the fire functions the way the hooks of the game will. The world is the Long Land's own rule (long_land.ember) in an endless world.
// What needs the real game or the real rule (the bot's whole way over rivers and bridges, the stair, the keys) is marked AT THE JOIN and is run there.
// ASCII only. Prints "cairnlight_fires_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const si = process.argv.indexOf('--sheets');
const SHEETS = si > 0 ? path.resolve(process.argv[si + 1]) : null;
const Bundle = require(path.join(REPO, 'web', 'console', 'cart_bundle.js'));
const Carts = require(path.join(REPO, 'tools', 'bundle_carts.cjs'));
const DIR = path.join(REPO, 'console', 'carts', 'cairnlight');
let fails = 0, checks = 0;
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else if (process.env.VERBOSE) console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const DAY = 43200;

// ---- the driver: slot 50 is the command, 51.. its numbers; results come back as traced numbers ----
const DRIVER = `
global zt_buf: u8[65536];
global zt_view: i64 = 0;
fn zt_dump() {
    tracen(fi_n); tracen(fi_ps); tracen(g_pot); tracen(fi_outf); tracen(fi_g); tracen(fi_gt); tracen(g_fm_x); tracen(g_fm_z); tracen(fi_m); tracen(fi_m_t); tracen(fi_m_p);
    tracen(fi_ban_t); tracen(fi_rv_n); tracen(fi_pt_n); tracen(fi_builds); tracen(inv_count(B_STONE)); tracen(fi_cmx); tracen(fi_cmz);
}
fn zt_place() {
    g_px = load(51) * 256 + 128; g_py = load(52) * 256; g_pz = load(53) * 256 + 128; g_yaw16 = load(54); g_pitch16 = load(55);
}
fn zt_view_setup() { view_setup(eye_x(), eye_y(), eye_z(), g_yaw16 >> 4, g_pitch16 >> 4, false); }
@on_tick
fn tick() {
    let op: i64 = load(50); if (op != 0) { save(50, 0); }
    if (op == 1) { lf_new(); tracen(vox_endless(load(51))); }
    if (op == 2) { zt_place(); zt_view_setup(); tracen(vox_ready()); }
    if (op == 3) { lf_tick(); zt_dump(); }
    if (op == 4) { tracen(lf_use(load(51), load(52), load(53), load(54)) ? 1 : 0); zt_dump(); }
    if (op == 5) { lf_put(load(51), load(52), load(53), load(54)); zt_dump(); }
    if (op == 6) { g_time = load(51); g_warm = load(52); g_wet = load(53); g_wet_until = load(54); g_pot = load(55) < 0 ? g_pot : load(55); }
    if (op == 7) { tracen(inv_add_n(load(51), load(52))); }
    if (op == 8) { tracen(inv_count(load(51))); }
    if (op == 9) { tracen(vox_get(load(51), load(52), load(53))); }
    if (op == 10) { vox_set(load(51), load(52), load(53), load(54)); }
    if (op == 11) { tracen(fires_line1(0 - 30)); tracen(fires_line2(0 - 30)); tracen(fires_goal()); }
    if (op == 12) { fire_bowl(load(51), load(52)); tracen(g_fb_x); tracen(g_fb_y); tracen(g_fb_z); tracen(march_kind(load(51), load(52))); tracen(is_great(load(51), load(52)) ? 1 : 0); }
    if (op == 13) { for (let mut i: i64 = 0; i < load(53); i += 1) { fi_add(load(51) + i, load(52) + i * 3); } tracen(fi_n); }
    if (op == 14) { let a: u8[] = zt_buf[..]; let n: i64 = lf_save(a, load(51)); tracen(n); for (let mut i: i64 = load(52); i < n; i += 1) { tracen(get32(a, i)); } }
    if (op == 15) { let a: u8[] = zt_buf[..]; lf_load_save(a, load(52), load(51)); zt_dump(); }
    if (op == 16) { let a: u8[] = zt_buf[..]; put32(a, load(51), load(52)); }
    if (op == 17) { fires_home(); tracen(g_px); tracen(g_py); tracen(g_pz); }
    if (op == 18) { tracen(ll_gale() ? 1 : 0); tracen(ll_sleet() ? 1 : 0); tracen(ll_calm() ? 1 : 0); tracen(fi_land_here()); }
    if (op == 19) { zt_view_setup(); vox_draw(); lf_draw(); lf_hud(); tracen(fi_drawn); tracen(fi_seln); }
    if (op == 20) { tracen(fi_find(load(51), load(52))); tracen(fi_burns(load(51), load(52)) ? 1 : 0); }
    if (op == 21) { tracen(lf_busy() ? 1 : 0); }
    if (op == 22) { for (let mut i: i64 = 0; i < 25; i += 1) { tracen(ft_mx[i]); tracen(ft_mz[i]); tracen(ft_b[i]); tracen(ft_a[i]); tracen(ft_k[i]); tracen(ft_g[i]); tracen(ft_x[i]); tracen(ft_y[i]); tracen(ft_z[i]); } }
    if (op == 23) { g_time = g_time + load(51); }
    if (op == 24) { fi_pick_dump(); }
    if (op == 27) { fi_add(load(51), load(52)); fi_flags(); fi_gdirty = 1; }
    if (op == 25) { tracen(fi_es[load(51)]); tracen(fi_ex[load(51)]); tracen(fi_ez[load(51)]); }
}
fn fi_pick_dump() { for (let mut w: i64 = 1; w <= 4; w += 1) { tracen(fi_pick(w)); } }
`;

async function build(extra) {
  const files = Carts.readParts(DIR);
  if (!files['main.ember'].includes('@on_tick\nfn tick() {')) throw new Error('no cart tick');
  files['main.ember'] = files['main.ember'].replace('@on_tick\nfn tick() {', 'fn cl_inner() {');
  for (const n of ['stubs_ll-fires.ember', 'long_fires.ember', 'long_fires_hud.ember']) { if (!files[n]) files[n] = fs.readFileSync(path.join(DIR, n), 'utf8'); }
  files['zz_driver.ember'] = DRIVER;
  files['main.ember'] += '\nimport "stubs_ll-fires.ember";\nimport "long_fires.ember";\nimport "long_fires_hud.ember";\nimport "zz_driver.ember";\n';
  if (extra) extra(files);
  const b = Bundle.bundle({ files, entry: 'main.ember' });
  if (b.rows.length) throw new Error(b.rows.map((r) => r.path + ':' + r.line + ': ' + r.msg).join('\n'));
  return b.text;
}
let M; const setM = (m) => { M = m; };
class Game {
  constructor(text) {
    this.s = new L.Sess(M);
    this.s.start(text, 42);
    this.units = 0; this.maxUnits = 0;
  }
  // one tick with the command: returns the traced numbers
  cmd(op, a, b, c, d, e) {
    const s = this.s;
    s.cmd(op, a, b, c, d, e);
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
const DUMPN = 18;
const KEYS = ['n', 'ps', 'pot', 'outf', 'g', 'gt', 'fmx', 'fmz', 'm', 'mt', 'mp', 'ban', 'rv', 'ptn', 'builds', 'stones', 'cmx', 'cmz'];
const dump = (nums) => { const t = nums.slice(nums.length - DUMPN); const o = {}; KEYS.forEach((k, i) => { o[k] = t[i]; }); o.pre = nums.slice(0, nums.length - DUMPN); return o; };


// ---- constants of the cart, read from its files (const NAME: i64 = N;) ----
const K = {};
for (const f of fs.readdirSync(DIR)) {
  if (!f.endsWith('.ember')) continue;
  for (const m of fs.readFileSync(path.join(DIR, f), 'utf8').matchAll(/const ([A-Z_0-9]+): i64 = (-?\d+);/g)) K[m[1]] = +m[2];
}
const NONE = 2 ** 40;
const G = { OUT: 20, CARRY: 21, NIGHT: 22, BEGUN: 23, CHOOSE: 24, WIDER: 25, NEAR: 26, GREAT: 27, RING: 28, FAR: 29 };
const FM = { NONE: 0, NOFLAME: 1, LEAVES: 2, WET: 3, WIND: 4, COLD: 5, GREAT: 6, FULL: 7, DOWN: 8, CRATE: 9, OUT: 10, FILLED: 11, CRATE_COLD: 12 };

// ---- helpers over a game ----
const tk = (g, n) => { let d; for (let i = 0; i < (n || 1); i++) d = dump(g.cmd(3)); return d; };
const bowlOf = (g, mx, mz) => { const r = g.cmd(12, mx, mz); return { x: r[0], y: r[1], z: r[2], kind: r[3], great: r[4] === 1, mx, mz }; };
const ready = (g) => { for (let i = 0; i < 1500; i++) { const r = g.cmd(2, g._x, g._y, g._z, g._yaw || 0, g._pitch || 0); if (r[0] >= 64) return i; } throw new Error('the land never got ready'); };
const stand = (g, x, y, z, yaw, pitch) => { g._x = x; g._y = y; g._z = z; g._yaw = yaw || 0; g._pitch = pitch || 0; return ready(g); };
const foot = (g, b) => stand(g, b.x, b.y - K.LL_BOWL, b.z - 3);       // at the foot of a tower, at its door
const world = (text, seed) => { const g = new Game(text); g.cmd(1, seed === undefined ? 7 : seed); return g; };
const get = (g, x, y, z) => g.cmd(9, x, y, z)[0];
const setb = (g, x, y, z, b) => g.cmd(10, x, y, z, b);
const use = (g, id, x, y, z) => { const r = g.cmd(4, id, x, y, z); return { ok: r[0] === 1, d: dump(r.slice(1)) }; };
const put = (g, id, x, y, z) => dump(g.cmd(5, id, x, y, z));
const clock = (g, t, warm, wet, wetu, pot) => g.cmd(6, t, warm === undefined ? 600 : warm, wet || 0, wetu || 0, pot === undefined ? -1 : pot);
const give = (g, id, n) => g.cmd(7, id, n)[0];
const count = (g, id) => g.cmd(8, id)[0];
const addFire = (g, mx, mz) => { g.cmd(27, mx, mz); };
const lines = (g) => { const r = g.cmd(11); return { w1: r[0] - 0, w2: r[1], g: r[2] }; };
const catchHome = (g, how) => {                    // light home's bowl: with the pot (USE on the post's top), or with an emberstone set in the bowl
  const b = bowlOf(g, 0, 0);
  if (how === 'stone') { give(g, K.B_STONE, 1); setb(g, b.x, b.y, b.z, K.B_STONE); return put(g, K.B_STONE, b.x, b.y, b.z); }
  return use(g, K.B_CAIRN, b.x, b.y - 1, b.z).d;
};

async function main() {
  M = await L.openModule(MODULE);
  setM(M);
  const text = await build();
  console.log('cart text with the fires: ' + text.length + ' bytes (limit 1,048,576)');
  check(text.length < 1048576, 'the bundle with the fires is under the cart limit');
  testBasics(text);
  console.log('cairnlight_fires_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS (' + checks + ' checks)'));
  process.exit(fails ? 1 : 0);
}

function testBasics(text) {
  const g = world(text);
  const home = bowlOf(g, 0, 0);
  check(home.kind === K.LL_MEADOW && !home.great, 'home is a Meadow and not a Great Cairn');
  foot(g, home);
  check(get(g, home.x, home.y, home.z) === 0 && get(g, home.x, home.y - 1, home.z) === K.B_CAIRN, 'the bowl is the empty cell on top of the tower post');
  let d = tk(g);
  check(d.n === 0 && d.ps === 1 && d.pot > 8990 && d.g === G.CARRY, 'a new world: a pot with its ember in the hands, no fire, CARRY THE EMBER UP');
  check(g.cmd(21)[0] === 1, 'both hands are full: busy');
  // before the first fire burns the ring stops at its last tenth
  clock(g, 0, 600, 0, 0, 905); d = tk(g, 200);
  check(d.pot === 900 && d.ps === 1 && d.outf === 0, 'before the first fire the pot stops at its last tenth: the start can never be lost (' + d.pot + ')');
  // lighting home with the pot (USE on the top of the post)
  clock(g, 0, 600, 0, 0, 5000);
  const r = use(g, K.B_CAIRN, home.x, home.y - 1, home.z);
  check(r.ok && r.d.n === 1 && get(g, home.x, home.y, home.z) === K.B_FIRE, 'USE with the pot on the bowl lights it');
  check(r.d.ps === 0 && r.d.pot === 0 && r.d.outf === 0, 'the pot gave its flame to the bowl and is empty (not "out")');
  check(r.d.ban > 400 && r.d.rv === 4, 'a banner of seven seconds, four answers wait');
  console.log('home lit; ticks to the four answers:');
}
main().catch((e) => { console.error(e); process.exit(1); });
