#!/usr/bin/env node
// cairnlight_fires_test.cjs <REPO> <module.js> [--sheets DIR]
// THE LONG LAND: the fires (console/carts/cairnlight/long_fires.ember, long_fires_hud.ember). The game's own files are bundled in memory as they are, and a small driver takes the place of
// the game's tick: it sets the player, the clock, the warmth and the satchel and calls the fire functions one by one. The land is the real rule (long_land.ember) in an endless world.
// The whole way with buttons and sticks (the stair, rivers, bridges, the hut's emberstone, the night, dying) is played by cairnlight_first_test.cjs.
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
    if (op == 1) { ll_load_blocks(); lf_load(); lf_new(); g_time = 0; g_dist_walked = 1000; g_ll_seed = load(51); tracen(vox_endless(load(51))); }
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
    if (op == 28) { cursor(3, 0 - 30); let k: i64 = load(51);
        if (k == 0) { tracen(text("CARRY THE FLAME UP")); } if (k == 1) { tracen(text("YOUR POT IS EMPTY. FETCH A FLAME")); } if (k == 5) { tracen(text("YOUR POT IS EMPTY. A FIRE IS ABOVE")); } if (k == 6) { tracen(text("IT IS NIGHT, AND YOUR POT IS EMPTY")); }
        if (k == 2) { tracen(text("THREE FIRES ANSWER. CHOOSE ONE")); } if (k == 3) { tracen(text("TWO FIRES. THE LAND IS WIDER THAN THIS")); } if (k == 4) { text("FILL YOUR POT AT THE FIRE: "); tracen(hint_place()); } }
    if (op == 29) { tracen(fi_units_probe()); }
    if (op == 30) { tracen(items_flying()); tracen(heaps()); }
    if (op == 31) { zt_place(); zt_view_setup(); lf_tick(); zt_dump(); }
    if (op == 32) { for (let mut i: i64 = 0; i < load(51); i += 1) { g_time += 1; lf_tick(); } zt_dump(); }
    if (op == 34) { zt_dump(); }
    if (op == 35) { let a: u8[] = zt_buf[..]; tracen(lf_save(a, 0)); }
    if (op == 36) { tracen(inv_take(B_STONE, 99) ? 1 : 0); }
    if (op == 39) { gl_force = load(51); }
    if (op == 37) { set_sky(); zt_view_setup(); if (gl_on != 0) { gl_draw(); } else { vox_draw(); } lf_draw(); lf_hud(); tracen(fi_drawn); tracen(fi_seln); }
    if (op == 38) { set_sky(); zt_view_setup(); vox_draw(); vox_at(load(51) * 256 + 128, load(52) * 256, load(53) * 256 + 128); tracen(vox_spr(load(54), load(55), load(56), load(57))); }
    if (op == 40) { set_sky(); zt_view_setup(); vox_draw(); lf_draw(); zt_goal(); lf_hud(); }
    if (op == 41) { for (let mut k: i64 = 1; k <= FM_POOL; k += 1) { let p41: i64 = k == 6 ? 3 : (k == 2 ? 120 : (k >= FM_SLAG ? 99 : 3)); tracen(fi_mw(k, p41, 1)); tracen(fi_mw(k, p41, 2)); } }
    if (op == 42) { fi_g = load(51); fi_gt = load(52); fi_bg = load(53); fi_ps = load(54); tracen(fires_line1(0 - 30)); tracen(fires_line2(0 - 30)); }
    if (op == 43) { for (let mut i: i64 = 0; i < load(51); i += 1) { lf_hud(); } tracen(fi_look_i); tracen(fi_look_t); }
    if (op == 44) { let a: u8[] = zt_buf[..]; lf_load_save(a, 0, load(51)); tracen(fi_n); }
    if (op == 45) { gl_force = load(51); set_sky(); zt_view_setup(); if (gl_on != 0) { gl_draw(); } else { vox_draw(); } lf_draw(); tracen(fi_drawn); tracen(fi_seln); tracen(fi_cols); }
    if (op == 46) { gl_force = load(51); set_sky(); zt_view_setup(); if (gl_on != 0) { gl_draw(); } else { vox_draw(); } }
    if (op == 49) { for (let mut i: i64 = 0; i < load(51); i += 1) { lf_hud(); } }
    if (op == 48) { tracen(lf_fire_dist(load(51), load(52))); }
    if (op == 47) { for (let mut i: i64 = 0; i < load(53); i += 1) { fi_add(load(51) + i, load(52)); } tracen(fi_n); }
    if (op == 52) { fi_g = G_NIGHT; nt_v = load(51); nt_t = load(52); fi_gt = load(52); fi_ps = load(53) & 3; g_where = load(53) >> 2; st_on = load(54) != 0; fi_gfill = 0; tracen(fires_line1(0 - 30)); tracen(fires_line2(0 - 30)); st_on = false; }
    if (op == 51) { home_hut(load(51)); tracen(g_hh_x); tracen(g_hh_z); }
    if (op == 50) { fi_g = G_OUT; fi_gt = 0 - 1; fi_ps = FP_EMPTY; fi_gfill = 0; fi_fs = load(51); fi_fd = load(52); fi_away_t = load(53); g_px = 0; g_pz = 0; fi_fx = load(52); fi_fz = 0 - load(52); fi_fy = 30; tracen(fires_line1(0 - 30)); tracen(fires_line2(0 - 30)); }
    if (op == 25) { tracen(fi_es[load(51)]); tracen(fi_ex[load(51)]); tracen(fi_ez[load(51)]); }
}
fn zt_goal() {
    color(C_TEXT);
    let w1: i64 = fires_line1(0 - 30);
    color(C_PANEL); rect(0, 0, w1 + 3, 9); color(C_LINE); rect(0, 9, w1 + 3, 1);
    color(C_TEXT); fires_line1(2);
    color(C_DIM);
    let w2: i64 = fires_line2(0 - 30);
    color(C_PANEL); rect(0, 10, w2 + 3, 8);
    color(C_DIM); fires_line2(11);
    if (!is_none(g_fm_x)) { marker_at(g_fm_x, g_fm_z, 44, C_ACCENT); }
}
fn fi_units_probe() -> i64 { return 0; }
fn fi_pick_dump() { for (let mut w: i64 = 1; w <= 4; w += 1) { tracen(fi_pick(w)); } }
`;

async function build(extra) {
  const files = Carts.readParts(DIR);
  if (!files['main.ember'].includes('@on_tick\nfn tick() {')) throw new Error('no cart tick');
  files['main.ember'] = files['main.ember'].replace('@on_tick\nfn tick() {', 'fn cl_inner() {');
  files['zz_driver.ember'] = DRIVER + L.helpers(Object.values(files).join('\n'));
  files['main.ember'] += '\nimport "zz_driver.ember";\n';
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
const FM = { NONE: 0, NOFLAME: 1, LEAVES: 2, WET: 3, WIND: 4, COLD: 5, GREAT: 6, FULL: 7, DOWN: 8, CRATE: 9, OUT: 10, FILLED: 11, CRATE_HOME: 12, NOROOM: 13, FLOOR: 14 };

// ---- helpers over a game ----
const tk = (g, n) => { let d; for (let i = 0; i < (n || 1); i++) d = dump(g.cmd(3)); return d; };
const bowlOf = (g, mx, mz) => { const r = g.cmd(12, mx, mz); return { x: r[0], y: r[1], z: r[2], kind: r[3], great: r[4] === 1, mx, mz }; };
const ready = (g) => { for (let i = 0; i < 1500; i++) { const r = g.cmd(2, g._x, g._y, g._z, g._yaw || 0, g._pitch || 0); if (r[0] >= 64) return i; } throw new Error('the land never got ready'); };
const stand = (g, x, y, z, yaw, pitch) => { g._x = x; g._y = y; g._z = z; g._yaw = yaw || 0; g._pitch = pitch || 0; return ready(g); };
const foot = (g, b) => stand(g, b.x, b.y - K.LL_BOWL, b.z - 4);       // at the foot of a tower, two blocks before its door (the cell between is free for the pot)
const clearLeaves = (g, b) => { for (let dx = -3; dx <= 3; dx++) for (let dy = -3; dy <= 3; dy++) for (let dz = -3; dz <= 3; dz++) { const v = get(g, b.x + dx, b.y + dy, b.z + dz); if (v === K.B_RLEAF || v === K.B_LEAF) setb(g, b.x + dx, b.y + dy, b.z + dz, 0); } };      // the rule's own leaves round an Emberwood bowl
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

async function mainTour() {
  M = await L.openModule(MODULE); setM(M);
  const outDir = process.env.TOUR_OUT;
  for (const [name, fires] of [['ll_f8', 8], ['ll_f0', 0]]) {
    const text = await build((files) => { files['zz_driver.ember'] = TOUR.replaceAll('@FIRES@', String(fires)); });
    fs.writeFileSync(path.join(outDir, name + '.ember'), text);
    console.log(name + ' ' + text.length);
  }
}
const TOUR = `
global zt_n: i64 = 0;
fn zt_tour_add(mx: i64, mz: i64) { fi_add(mx, mz); }
@on_tick
fn tick() {
    zt_n += 1;
    if (zt_n == 1) { ll_load_blocks(); lf_load(); lf_new(); g_ll_seed = 7; vox_endless(7); }
    if (vox_ready() < 64) { return; }
    if (zt_n < 3) { return; }
    fire_bowl(0, 0);
    g_px = (g_fb_x + 2) * 256 + 128; g_py = g_fb_y * 256; g_pz = (g_fb_z + 2) * 256 + 128;
    g_yaw16 = (zt_n * 9) * 16; g_pitch16 = 0;
    g_time = 9000 + (zt_n >> 1);
    if (@FIRES@ > 0 && zt_n == 3) {
        fi_add(0, 0); fi_add(1, 0); fi_add(-1, 0); fi_add(0, 1); fi_add(0, -1); fi_add(1, 1); fi_add(-1, -1); fi_add(1, -1);
        fi_flags(); fi_gdirty = 1;
    }
    if (@FIRES@ > 0) { lf_tick(); }
    set_sky(); zt_view_setup();
    if (gl_on != 0) { gl_draw(); } else { vox_draw(); }
    if (@FIRES@ > 0) { lf_draw(); lf_hud(); }
}
fn zt_view_setup() { view_setup(eye_x(), eye_y(), eye_z(), g_yaw16 >> 4, g_pitch16 >> 4, false); }
`;
async function main() {
  M = await L.openModule(MODULE);
  setM(M);
  const text = await build();
  console.log('cart text with the fires: ' + text.length + ' bytes (limit 1,048,576)');
  check(text.length < 1048576, 'the bundle with the fires is under the cart limit');
  testBasics(text);
  testLands(text);
  testPot(text);
  testGreat(text);
  testPotMoves(text);
  testSave(text);
  testCost(text);
  testWeather(text);
  testGoalLine(text);
  testWays(text);
  testSheets(text);
  testHud(text);
  testTable(text);
  testStartKept(text);
  testPotFar(text);
  testLabelFar(text);
  testBegunLine(text);
  testNightLine(text);
  testFillHint(text);
  testFireDist(text);
  testHudCost(text);
  testBigLoad(text);
  testTwin(text);
  testWhiteSeen(text);
  testDrawCost(text);
  testControls(text);
  if (process.env.PROBE) probe(text);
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
  check(d.n === 0 && d.ps === 1 && d.pot > 8990 && d.g === G.CARRY, 'a new world: a pot with its ember in the hands, no fire, CARRY THE FLAME UP');
  check(g.cmd(21)[0] === 1, 'both hands are full: busy');
  // before the first fire burns the ring stops at its last tenth
  clock(g, 0, 600, 0, 0, 905); d = tk(g, 200);
  check(d.pot === 900 && d.ps === 1 && d.outf === 0, 'before the first fire the pot stops at its last tenth: the start can never be lost (' + d.pot + ')');
  // lighting home with the pot (USE on the top of the post)
  clock(g, 0, 600, 0, 0, 5000);
  const r = use(g, K.B_CAIRN, home.x, home.y - 1, home.z);
  check(r.ok && r.d.n === 1 && get(g, home.x, home.y, home.z) === K.B_FIRE, 'USE with the pot on the bowl lights it');
  check(r.d.ps === 1 && r.d.pot === 9000 && r.d.outf === 0, 'the pot gave its flame to the bowl, and the first bowl of all gives one back: it is full (' + [r.d.ps, r.d.pot] + ')');
  check(r.d.ban > 400 && r.d.rv === 4, 'a banner of seven seconds, four answers wait');
  console.log('home lit; ticks to the four answers:');
}

// the nearest march of a kind (and, when wanted, a Great Cairn or not) round home
function findMarch(g, kind, great) {
  for (let r = 1; r < 12; r++) for (let mx = -r; mx <= r; mx++) for (let mz = -r; mz <= r; mz++) {
    if (Math.max(Math.abs(mx), Math.abs(mz)) !== r) continue;
    const b = bowlOf(g, mx, mz);
    if (b.kind === kind && (great === undefined || b.great === great)) return b;
  }
  throw new Error('no march of kind ' + kind);
}
const WORDS = (g, k) => g.cmd(28, k)[0];

function testLands(text) {
  const g = world(text);
  const home = bowlOf(g, 0, 0);
  foot(g, home); tk(g);
  check(lines(g).w1 === WORDS(g, 0), 'the first goal line is CARRY THE FLAME UP (clock from 0)');
  catchHome(g);
  tk(g);
  // the answers: one after the other, 40 ticks apart, north to south
  const seen = [];
  let d = tk(g); seen.push(d.rv);
  for (let i = 1; i <= 170; i++) { d = tk(g); if (d.rv !== seen[seen.length - 1]) seen.push(d.rv); }
  check(JSON.stringify(seen) === '[4,3,2,1,0]', 'four answers, one after the other (waiting: ' + seen.join(',') + ')');
  d = tk(g);
  check(d.g === G.CHOOSE && lines(g).w1 === WORDS(g, 2), 'after the first fire: THREE FIRES ANSWER. CHOOSE ONE (not four: the east one is a Great Cairn)');
  const t = g.cmd(22); const tab = []; for (let i = 0; i < 25; i++) tab.push({ mx: t[i * 9], mz: t[i * 9 + 1], b: t[i * 9 + 2], a: t[i * 9 + 3], k: t[i * 9 + 4], g: t[i * 9 + 5] });
  const ans = tab.filter((e) => e.a === 1).map((e) => e.mx + ',' + e.mz).sort().join(' ');
  check(ans === '-1,0 0,-1 0,1 1,0' && tab.filter((e) => e.b).length === 1, 'the four neighbours of home answer, nothing else (' + ans + ')');
  check(tab.find((e) => e.mx === 1 && e.mz === 0).g === 1, 'the answer in the east is a Great Cairn');
  check(g.other.length === 0, 'no log line from the fires (' + g.other.slice(0, 2) + ')');
}

// refill the pot at home's fire, then go to another tower's foot
const refill = (g) => { const h = bowlOf(g, 0, 0); foot(g, h); tk(g); const r = use(g, K.B_CAIRN, h.x, h.y - 1, h.z); return r.d; };
const go = (g, b) => { foot(g, b); return tk(g); };
function setupLit() {}
function testPot(text) {
  const g = world(text);
  const home = bowlOf(g, 0, 0);
  foot(g, home); tk(g); catchHome(g); tk(g, 200);
  let d = refill(g);
  check(d.ps === 1 && d.pot === 9000 && d.m === FM.FILLED, 'USE with empty hands on a burning fire fills the pot');
  const lit = (b) => use(g, K.B_CAIRN, b.x, b.y - 1, b.z);
  const refused = (b, code, what) => { const r = lit(b); check(!r.d.n || r.d.n === 1, 'x'); return r; };
  const expect = (r, code, mp, what) => { check(r.ok && r.d.m === code && (mp === undefined || r.d.mp % 1000 === mp), what + ' -> message ' + code + (mp === undefined ? '' : ', ' + mp) + ' (got ' + r.d.m + ', ' + r.d.mp + ')'); };
  const nfires = (r) => r.d.n;
  const kinds = {};

  // ---- Emberwood: no red leaf or emberleaf within 3 blocks of the bowl; the line says how many are left ----
  const wood = bowlOf(g, -1, 0);
  go(g, wood);
  let r = lit(wood); check(r.ok && r.d.m === FM.LEAVES && r.d.mp >= 30 && r.d.mp <= 60, 'the Emberwood tower as the rule grows it has 30 to 60 leaves round its bowl (' + r.d.mp + ')');
  clearLeaves(g, wood);
  let leaves = 0;
  for (const [dx, dy, dz, id] of [[1, 0, 0, K.B_RLEAF], [-3, -3, 3, K.B_RLEAF], [0, 3, -3, K.B_LEAF], [2, 1, 2, K.B_RLEAF], [3, 3, 3, K.B_LEAF]]) { setb(g, wood.x + dx, wood.y + dy, wood.z + dz, id); leaves++; }
  setb(g, wood.x + 4, wood.y, wood.z, K.B_RLEAF);          // 4 blocks away: does not count
  r = lit(wood);
  expect(r, FM.LEAVES, leaves, 'Emberwood with ' + leaves + ' leaves near the bowl');
  check(r.d.n === 1 && get(g, wood.x, wood.y, wood.z) === 0, 'the bowl stays cold and nothing burns');
  setb(g, wood.x + 1, wood.y, wood.z, 0);
  r = lit(wood); expect(r, FM.LEAVES, leaves - 1, 'one cut: the count falls');
  for (const [dx, dy, dz] of [[-3, -3, 3], [0, 3, -3], [2, 1, 2], [3, 3, 3]]) setb(g, wood.x + dx, wood.y + dy, wood.z + dz, 0);
  r = lit(wood);
  check(r.ok && r.d.n === 2 && get(g, wood.x, wood.y, wood.z) === K.B_FIRE, 'Emberwood: the leaves cut, the bowl catches');
  check(r.d.ps === 0, 'the pot is spent on the second fire');
  const crateOf = (b) => [b.x + 1, b.y - K.LL_BOWL, b.z - 3];
  check(get(g, ...crateOf(wood)) === K.B_CRATE, 'a crate stands at the tower\'s foot once it burns');

  // ---- Low Fens: dry hands ----
  refill(g);
  const fen = bowlOf(g, 0, 1);
  go(g, fen);
  clock(g, 100, 600, 0, 700);
  r = lit(fen); expect(r, FM.WET, undefined, 'Fens with wet hands');
  clock(g, 701, 600, 0, 700);
  r = lit(fen); check(r.ok && r.d.n === 3, 'Fens: dry again, the bowl catches');

  // ---- The Rime: at least half warmth ----
  refill(g);
  const rime = bowlOf(g, 0, -1);
  go(g, rime);
  clock(g, 800, 299, 0, 0);
  r = lit(rime); expect(r, FM.COLD, undefined, 'Rime at 299 of 600 warmth');
  clock(g, 801, 300, 0, 0);
  r = lit(rime); check(r.ok && r.d.n === 4, 'Rime: at half warmth the bowl catches');

  // ---- The Teeth (not a Great Cairn): four closed sides, or the calm hour ----
  const teeth = findMarch(g, K.LL_TEETH, false);
  refill(g);
  go(g, teeth);
  clock(g, 1000, 600, 0, 0);
  r = lit(teeth); expect(r, FM.WIND, 0, 'Teeth with no side closed');
  setb(g, teeth.x - 1, teeth.y, teeth.z, K.B_SLATE); setb(g, teeth.x + 1, teeth.y, teeth.z, K.B_SLATE); setb(g, teeth.x, teeth.y, teeth.z - 1, K.B_SLATE);
  r = lit(teeth); expect(r, FM.WIND, 3, 'Teeth with three sides closed');
  setb(g, teeth.x, teeth.y, teeth.z + 1, K.B_SLATE);
  r = lit(teeth); check(r.ok && r.d.n === 5, 'Teeth: four sides closed, the bowl catches');
  const teeth2 = findMarch(g, K.LL_TEETH, true);
  const teeth3 = bowlOf(g, 1, 0);
  check(teeth3.great, 'the Teeth east of home are a Great Cairn');
  // the calm hour
  refill(g);
  const t2 = (() => { for (let r_ = 1; r_ < 12; r_++) for (let mx = -r_; mx <= r_; mx++) for (let mz = -r_; mz <= r_; mz++) { if (Math.max(Math.abs(mx), Math.abs(mz)) !== r_) continue; const b = bowlOf(g, mx, mz); if (b.kind === K.LL_TEETH && !b.great && (mx !== teeth.mx || mz !== teeth.mz)) return b; } })();
  go(g, t2);
  clock(g, 39999, 600, 0, 0);
  r = lit(t2); expect(r, FM.WIND, 0, 'a second Teeth tower, one tick before the calm hour');
  clock(g, 40000, 600, 0, 0);
  r = lit(t2); check(r.ok && r.d.n === 6, 'Teeth: in the calm hour (tick 40,000 of the day) the open bowl catches');

  // ---- Pale Sands, Kettles, Cinderlands: as the land has made them their bowls refuse the flame, each with its reason (the answers are played in cairnlight_slag_test) ----
  for (const [kind, why, what] of [[K.LL_SANDS, K.FM_SAND, 'sand in the stair'], [K.LL_KETTLE, K.FM_JET, 'the jet'], [K.LL_CINDER, K.FM_SLAG, 'slag round the bowl']]) {
    const b = findMarch(g, kind, false);
    refill(g); go(g, b); clock(g, 5000, 600, 0, 0);
    r = lit(b);
    expect(r, why, undefined, 'the land of kind ' + kind + ': ' + what);
    check(get(g, b.x, b.y, b.z) === 0 && r.d.ps === 1, 'its bowl stays cold, and the flame stays in the pot');
  }
  check(g.other.length === 0, 'no log line while lighting (' + g.other.slice(0, 2) + ')');
  return g;
}
function testGreat(text) {
  const g = world(text);
  const home = bowlOf(g, 0, 0);
  foot(g, home); tk(g); catchHome(g); tk(g, 200); refill(g);
  const east = bowlOf(g, 1, 0);
  go(g, east);
  check(east.great && east.kind === K.LL_TEETH, 'the fire east of home is a Great Cairn in the Teeth');
  let r = use(g, K.B_CAIRN, east.x, east.y - 1, east.z);
  check(r.ok && r.d.m === FM.GREAT && r.d.mp === 3, 'a Great Cairn with one of its four fires burning: three are left (mp ' + r.d.mp + ')');
  check(get(g, east.x, east.y, east.z) === 0 && r.d.n === 1, 'it does not catch');
  addFire(g, 1, -1);
  r = use(g, K.B_CAIRN, east.x, east.y - 1, east.z);
  check(r.d.m === FM.GREAT && r.d.mp === 22, 'two burn: two are left and the first cold side is the east (mp ' + r.d.mp + ')');
  addFire(g, 2, 0); addFire(g, 1, 1);
  clock(g, 100, 600, 0, 0);            // the Teeth's own wind does not matter to a Great Cairn: only its four fires
  // a pot waiting? the pot was spent on nothing: it still burns. A Great Cairn takes a flame from the pot or from a stone
  r = use(g, K.B_CAIRN, east.x, east.y - 1, east.z);
  check(r.ok && r.d.n === 5 && get(g, east.x, east.y, east.z) === K.B_FIRE, 'a Great Cairn whose four fires burn catches (' + r.d.n + ' fires)');
  tk(g);
  const d = dump(g.cmd(3));
  check(d.ban > 300, 'its banner stands');
  // the crate: 2 sky-iron and 4 emberstones, once
  const cr = [east.x + 1, east.y - K.LL_BOWL, east.z - 3];
  check(get(g, ...cr) === K.B_CRATE, 'the crate stands at the foot of the Great Cairn');
  const b0 = count(g, K.B_STONE), s0 = count(g, K.I_SKYIRON);
  r = use(g, K.B_CRATE, ...cr);
  check(r.ok && count(g, K.I_SKYIRON) - s0 === 2 && count(g, K.B_STONE) - b0 === 4, 'the crate gives 2 sky-iron and 4 emberstones');
  r = use(g, K.B_CRATE, ...cr);
  check(!r.ok && count(g, K.I_SKYIRON) - s0 === 2 && count(g, K.B_STONE) - b0 === 4, 'a closed ring gives its crate once');
  // the goal line names the next ring by its direction
  tk(g, 12);
  check(dump(g.cmd(3)).g === G.RING, 'after a Great Cairn the goal line is the next ring (' + dump(g.cmd(3)).g + ')');
  // the gift of a land: Emberwood 12 boards and 2 resin
  const wood = bowlOf(g, -1, 0);
  refill(g); go(g, wood); clearLeaves(g, wood);
  r = use(g, K.B_CAIRN, wood.x, wood.y - 1, wood.z);
  check(r.d.n === 6, 'Emberwood catches');
  const wc = [wood.x + 1, wood.y - K.LL_BOWL, wood.z - 3];
  const bo = count(g, K.B_BOARDS), re = count(g, K.I_RESIN);
  r = use(g, K.B_CRATE, ...wc);
  check(r.ok && count(g, K.B_BOARDS) - bo === 12 && count(g, K.I_RESIN) - re === 2, 'Emberwood: 12 boards and 2 resin');
  // before the fire burns no crate stands there: one that a player sets at a cold tower is his own, the fires leave it to the game
  const fen = bowlOf(g, 0, 1);
  go(g, fen);
  const fc = [fen.x + 1, fen.y - K.LL_BOWL, fen.z - 3];
  check(get(g, ...fc) === 0, 'no crate stands at a cold tower');
  setb(g, ...fc, K.B_CRATE);
  r = use(g, K.B_CRATE, ...fc);
  check(!r.ok, 'a crate that a player sets there is his own (the fires do not answer it)');
  setb(g, ...fc, 0);
  // a full satchel: the rest lies at the feet as heaps
  for (let i = 0; i < 30; i++) give(g, K.B_SLATE, 50);
  refill(g); go(g, fen); clock(g, 0, 600, 0, 0);
  r = use(g, K.B_CAIRN, fen.x, fen.y - 1, fen.z);
  check(r.d.n === 7, 'the Fens catch');
  const h0 = g.cmd(30)[0];
  r = use(g, K.B_CRATE, ...fc);
  const h1 = g.cmd(30);
  check(r.ok && h1[0] - h0 === 20 && count(g, K.B_REEDS) === 0, 'with a full satchel the 12 reeds and 8 clay lie at your feet as heaps (' + (h1[0] - h0) + ')');
}
function testPotMoves(text) {
  const g = world(text);
  const home = bowlOf(g, 0, 0);
  foot(g, home); tk(g);
  const gx = home.x, gy = home.y - K.LL_BOWL, gz = home.z - 3;
  const below = get(g, gx, gy - 1, gz);
  // set down: USE on the ground
  let r = use(g, below, gx, gy - 1, gz);
  check(r.ok && r.d.ps === 2 && r.d.ptn === 1 && get(g, gx, gy, gz) === K.B_POT, 'USE on the ground sets the pot down (B_POT stands there)');
  check(g.cmd(21)[0] === 0, 'with the pot set down the hands are free');
  tk(g, 600); const left = dump(g.cmd(3));
  check(left.ps === 2 && get(g, gx, gy, gz) === K.B_POT, 'a pot set down burns on');
  // a set-down pot keeps its ticks: take it up
  r = use(g, K.B_POT, gx, gy, gz);
  check(r.ok && r.d.ps === 1 && r.d.ptn === 0 && get(g, gx, gy, gz) === 0, 'USE on it takes it up');
  check(r.d.pot >= 8390 && r.d.pot <= 8400, 'it burned on for the 600 ticks it stood there and has the rest (' + r.d.pot + ' of 9000)');
  // water puts the pot out, and the goal line leads to flame
  catchHome(g); tk(g, 20);
  const refillAtHome = refill(g);
  clock(g, 100, 600, 0, 0);
  tk(g, 5);
  clock(g, 100, 600, 1, 0);
  let d = tk(g, 30);
  check(d.ps === 1 && d.outf === 0 && d.pot > 8900, 'wading with the feet in water keeps the flame: the pot is carried before the chest (' + JSON.stringify([d.ps, d.outf, d.pot]) + ')');
  clock(g, 100, 600, 2, 0);
  d = tk(g, 2);
  check(d.ps === 0 && d.outf === 1 && d.m === FM.OUT, 'a pot in deep water goes out at once (' + JSON.stringify([d.ps, d.outf, d.m]) + ')');
  clock(g, 100, 600, 0, 0);
  d = tk(g, 12);
  check(d.g === G.CHOOSE && lines(g).w1 === WORDS(g, 5), 'at the tower\'s foot the goal line says that the pot is empty and a fire burns above');
  const hb = bowlOf(g, 0, 0); stand(g, hb.x - 40, hb.y - K.LL_BOWL, hb.z); d = tk(g, 12);
  check(d.g === G.OUT && lines(g).w1 === WORDS(g, 1), '40 blocks away: YOUR POT IS EMPTY. FETCH A FLAME');
  check(d.fmx === hb.x * 256 + 128 && d.fmz === hb.z * 256 + 128, 'and the marker leads to the nearest burning fire');
  // with an emberstone in the satchel the line is the usual one again
  give(g, K.B_STONE, 1); d = tk(g, 12);
  check(d.g !== G.OUT, 'a player with an emberstone is not sent for a flame');
  // time: a full pot lasts 9,000 ticks once a fire burns
  refill(g); clock(g, 100, 600, 0, 0, 3);
  d = tk(g, 5);
  check(d.ps === 1 && d.pot === 3, 'beside a burning fire the pot keeps its flame, however little is left (' + d.pot + ' ticks)');
  stand(g, hb.x - 40, hb.y - K.LL_BOWL, hb.z); d = tk(g, 15);
  check(d.ps === 0 && d.outf === 1, 'a pot that runs down goes out');
  // sleet: out in the open, safe under a roof
  const rime = bowlOf(g, 0, -1);
  refill(g); foot(g, rime); tk(g);
  let sl = -1;
  for (let t = DAY; t < 2 * DAY; t += 300) { clock(g, t, 600, 0, 0); if (g.cmd(18)[1] === 1) { sl = t; break; } }
  check(sl > 0, 'the Rime has sleet on its second day (tick ' + sl + ')');
  clock(g, 100, 600, 0, 0); tk(g); clock(g, sl, 600, 0, 0);
  d = tk(g, 3);
  check(d.ps === 0 && d.outf === 1, 'a pot out in the sleet goes out');
  refill(g); foot(g, rime); const px = rime.x, py = rime.y - K.LL_BOWL, pz = rime.z - 4;
  setb(g, px, py + 4, pz, K.B_SLATE);
  clock(g, sl, 600, 0, 0); d = tk(g, 5);
  check(d.ps === 1, 'under a roof the sleet does not reach it');
}

function testSave(text) {
  const g = world(text);
  const home = bowlOf(g, 0, 0);
  foot(g, home); tk(g); catchHome(g); tk(g, 5);
  // fires far away and below zero: the march is 24 bits a number, signed
  const far = [[-5000, 7000], [8388607, -8388608], [-8388608, 8388607], [-1, -1], [123456, -654321]];
  for (const [mx, mz] of far) addFire(g, mx, mz);
  // the gift taken, a stage written: bits of the entry
  const e0 = g.cmd(20, 0, 0)[0];
  // a pot set down, the list in the save
  const gx = home.x, gy = home.y - K.LL_BOWL, gz = home.z - 3;
  clock(g, 100, 600, 0, 0, 7000);
  refill(g); foot(g, home); tk(g);
  const below = get(g, gx, gy - 1, gz);
  use(g, below, gx, gy - 1, gz); tk(g, 30);
  const before = dump(g.cmd(3));
  const W0 = 7;                                   // words of a section of somebody else before ours
  for (let i = 0; i < W0; i++) g.cmd(16, i, i === 0 ? 0x554e4b4e : (i === 1 ? 5 : 1000 + i));      // tag "UNKN", 5 words
  const res = g.cmd(14, W0, 0);
  const end = res[0];
  const words = res.slice(1);
  check(end === W0 + 3 + 2 * 6 + 5 + 4 && words[W0] === 0x46495245 && words[W0 + 1] === 1 + 2 * 6, 'the save section FIRE: tag, length, count, two words a fire (' + (end - W0) + ' words)');
  check(words[W0 + 3 + 2 * 6] === 0x504f5453, 'then the section POTS');
  // an unknown section after ours
  g.cmd(16, end, 0x5a5a5a5a); g.cmd(16, end + 1, 3); g.cmd(16, end + 2, 11); g.cmd(16, end + 3, 12); g.cmd(16, end + 4, 13);
  // wipe, then load
  g.cmd(1, 7);
  check(g.cmd(3).length > 0 && dump(g.cmd(3)).n === 0, 'a new world has no fires');
  const d = dump(g.cmd(15, end + 5, 0));
  check(d.n === 6 && d.ps === 2 && d.ptn === 1, 'loaded: six fires, the pot stands set down (' + d.n + ', ' + d.ps + ', ' + d.ptn + ')');
  const finds = [[0, 0], ...far].map(([mx, mz]) => g.cmd(20, mx, mz));
  check(finds.every((r) => r[0] >= 0 && r[1] === 1), 'every fire is found again, also at -8,388,608 and 8,388,607 and below zero');
  check(g.cmd(20, 3, 3)[0] === -1 && g.cmd(20, 4, 4)[1] === 0, 'a fire that was not lit is not there');
  // the last one lit is where you wake
  const h = g.cmd(17); const lastB = bowlOf(g, 123456, -654321);
  check(h[0] === lastB.x * 256 + 128 && h[2] === (lastB.z - 3) * 256 + 128 && h[1] === (lastB.y - K.LL_BOWL) * 256, 'you wake at the foot of the tower that was lit last (the exact place before its door is found when the land is there: cairnlight_first_test.cjs)');
  // a save with nothing after the unknown section, a damaged length, an end inside a section: no crash
  const d2 = dump(g.cmd(15, 10, 0)); check(d2.n === 0, 'a cut save with an end inside the first section loads nothing and does not crash');
  check(g.other.length === 0, 'no log line while saving and loading');
}

function testCost(text) {
  const g = world(text);
  const home = bowlOf(g, 0, 0);
  foot(g, home); tk(g); catchHome(g); tk(g, 200);
  const east = bowlOf(g, 1, 0);
  // what a tick of the fires costs: the same tick with and without lf_tick (the driver's dump is in both)
  const lfCost = () => { g.cmd(34); const b = g.units; g.cmd(3); return g.units - b; };
  const sample = (n) => { let s = 0, w = 0; for (let i = 0; i < n; i++) { const c = lfCost(); s += c; w = Math.max(w, c); } return { mean: s / n, worst: w }; };
  const change = () => { foot(g, east); g.cmd(34); const b = g.units; g.cmd(3); const c1 = g.units - b; foot(g, home); g.cmd(34); const b2 = g.units; g.cmd(3); return Math.max(c1, g.units - b2); };
  tk(g, 5);
  const s4 = sample(100); const c4 = change();
  for (let c = 0; c < 8; c++) g.cmd(13, 100000 + c * 600, 50000 + c * 7, c === 7 ? 511 : 512);
  const n = dump(g.cmd(3)).n;
  check(n === 4096, 'the list holds 4,096 burning fires (' + n + ')');
  tk(g, 5);
  const s4096 = sample(100); const c4096 = change();
  console.log('  units of lf_tick: mean ' + s4.mean.toFixed(0) + ' (worst ' + s4.worst + ') with 1 fire, mean ' + s4096.mean.toFixed(0) + ' (worst ' + s4096.worst + ') with 4096; a tick that makes the table of 25: ' + c4 + ' and ' + c4096);
  check(s4096.mean - s4.mean <= s4.mean * 0.15 + 50 && s4096.worst <= s4.worst * 1.3 + 500, '4,096 fires cost no more in a tick than one (' + s4096.mean.toFixed(0) + ' against ' + s4.mean.toFixed(0) + ')');
  check(c4096 <= c4 * 1.12 + 500, 'nor in the tick of a new march: the table of 25 is made from the hash, never by a scan (' + c4096 + ' against ' + c4 + ')');
  check(s4096.worst < 20000 && c4096 < 120000, 'no tick of the fires costs more than 120,000 units (the table of 25 is the dearest)');
  // the 4097th bowl refuses, with a line that says so
  refill(g);
  const rime = bowlOf(g, 0, -1);
  foot(g, rime); tk(g);
  const r = use(g, K.B_CAIRN, rime.x, rime.y - 1, rime.z);
  check(r.d.n === 4096 && r.d.m === FM.FULL && r.d.mp === 4096 && get(g, rime.x, rime.y, rime.z) === 0, 'the 4,097th bowl refuses: THE LIST OF FIRES IS FULL, nothing is added');
  give(g, K.B_STONE, 1); setb(g, rime.x, rime.y, rime.z, K.B_STONE);
  const stoneTry = put(g, K.B_STONE, rime.x, rime.y, rime.z);
  check(stoneTry.n === 4096 && stoneTry.m === FM.FULL, 'an emberstone in the 4,097th bowl is refused as well');
  g.cmd(35); console.log('  saving 4,096 fires: ' + g.units + ' units in one tick');
  check(g.units < 1500000, 'saving 4,096 fires is one tick under the limit');
  check(g.other.length === 0, 'no log line');
}
function testWeather(text) {
  const g = world(text);
  const home = bowlOf(g, 0, 0);
  foot(g, home); tk(g);
  const at = (b) => { foot(g, b); tk(g); };
  const w = (t) => { clock(g, t, 600, 0, 0); return g.cmd(18); };            // gale, sleet, calm, kind
  // the Meadow: no wind, no sleet, day or night, on any day
  let any = 0;
  for (let day = 0; day < 6; day++) for (let h = 0; h < DAY; h += 1200) { const r = w(day * DAY + h); any += r[0] + r[1]; }
  check(any === 0, 'the Meadows have no gale and no sleet on any day');
  // pure: the same time, the same answer, twice
  check(JSON.stringify(w(5 * DAY + 777)) === JSON.stringify(w(5 * DAY + 777)), 'the weather is a pure function of the land, the day and the hour');
  const calmAll = []; for (let h = 0; h < DAY; h += 500) calmAll.push(w(h)[2] === 1);
  check(calmAll.every((c, i) => c === (i * 500 >= 40000)), 'the calm hour is from tick 40,000 of the day, everywhere');
  // the Teeth: a gale all day but the calm hour
  const teeth = bowlOf(g, 1, 0); at(teeth);
  let gale = 0, galeCalm = 0, sl0 = 0, sl = 0, slots = 0;
  for (let h = 0; h < DAY; h += 400) { const r = w(h); if (h < 40000) gale += r[0]; else galeCalm += r[0]; sl0 += r[1]; }
  check(gale === Math.ceil(40000 / 400) && galeCalm === 0, 'the Teeth: a gale all day but the calm hour');
  check(sl0 === 0, 'no sleet on the first day, anywhere');
  for (let day = 1; day < 9; day++) for (let h = 0; h < DAY; h += 2400) { slots++; sl += w(day * DAY + h)[1]; }
  check(sl > 0 && sl < slots / 2, 'the Teeth have some sleet later (' + sl + ' of ' + slots + ' slices)');
  const rime = bowlOf(g, 0, -1); at(rime);
  let rsl = 0, rg = 0; slots = 0;
  for (let day = 1; day < 9; day++) for (let h = 0; h < DAY; h += 2400) { slots++; rsl += w(day * DAY + h)[1]; }
  for (let day = 0; day < 9; day++) for (let h = 0; h < 40000; h += 1200) rg += w(day * DAY + h)[0];
  check(rsl > sl && rsl < slots, 'the Rime has more sleet than the Teeth (' + rsl + ' of ' + slots + ')');
  check(rg > 0 && rg < 9 * 34, 'the Rime has gusty slices, not a gale all day (' + rg + ')');
  // the land under the player: kind follows him
  at(home); check(w(0)[3] === K.LL_MEADOW, 'the land under the player at home is the Meadows');
  at(rime); check(w(0)[3] === K.LL_RIME, 'and at the north tower the Rime');
}
function mulberry(a) { return () => { a |= 0; a = (a + 0x6D2B79F5) | 0; let t = Math.imul(a ^ (a >>> 15), 1 | a); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t; return ((t ^ (t >>> 14)) >>> 0) / 4294967296; }; }
function testGoalLine(text) {
  // 20,000 ticks of a player who walks, jumps in time, loses his pot, picks up stones and lights fires at random: the line is never empty and never wider than the screen
  const g = world(text, 11);
  const rnd = mulberry(12345);
  const home = bowlOf(g, 0, 0);
  foot(g, home); tk(g);
  let px = home.x, pz = home.z - 3, py = home.y - K.LL_BOWL, yaw = 0, head = 0.7, bad = 0, hist = {}, samples = 0, minw = 999, maxw = 0;
  let warm = 600, wet = 0, wetu = 0, time = 0;
  g._x = px; g._y = py; g._z = pz;
  const t0 = Date.now();
  for (let i = 0; i < 20000; i++) {
    if (i % 90 === 0) head += (rnd() - 0.5) * 1.4;
    px += Math.round(Math.cos(head) * 0.07 * 10) / 10; pz += Math.round(Math.sin(head) * 0.07 * 10) / 10;
    g._x = Math.round(px); g._z = Math.round(pz); g._y = py; yaw = (yaw + 7) & 65535; g._yaw = yaw;
    if (i % 200 === 100) {
      const e = rnd();
      if (e < 0.2) time = Math.floor(rnd() * 5 * DAY);
      else if (e < 0.35) { wet = 2; }
      else if (e < 0.45) { wet = 0; warm = Math.floor(rnd() * 600); }
      else if (e < 0.6) { const m = [Math.floor(px / 320), Math.floor(pz / 320)]; addFire(g, m[0] + Math.floor(rnd() * 5) - 2, m[1] + Math.floor(rnd() * 5) - 2); }
      else if (e < 0.7) { give(g, K.B_STONE, 1); }
      else if (e < 0.78) { g.cmd(36); }
      else if (e < 0.85) { const h = bowlOf(g, 0, 0); if (Math.abs(h.x - px) < 300 && Math.abs(h.z - pz) < 300) { const r = use(g, K.B_CAIRN, h.x, h.y - 1, h.z); } }
      clock(g, time, warm, wet, wetu);
    }
    if (i % 200 === 130) wet = 0;
    time += 1;
    g.cmd(31, g._x, g._y, g._z, g._yaw, 0);
    clock(g, time, warm, wet, wetu);
    if (i % 3 === 0) {
      const r = g.cmd(11); const w1 = r[0], w2 = r[1], gg = r[2];
      samples++; hist[gg] = (hist[gg] || 0) + 1; minw = Math.min(minw, w1, w2); maxw = Math.max(maxw, w1, w2);
      if (!(gg >= 20 && gg <= 29) || w1 < 24 || w2 < 24 || w1 > 158 || w2 > 158) { if (bad++ < 5) console.log('  bad line at tick ' + i + ': goal ' + gg + ' widths ' + w1 + ' ' + w2); }
    }
  }
  console.log('  20,000 random ticks (' + ((Date.now() - t0) / 1000).toFixed(0) + ' s): goals seen ' + JSON.stringify(hist) + ', line ends from ' + minw + ' to ' + maxw + ' px');
  check(bad === 0, 'the goal line is never empty, always a source of the plan, and fits the screen in 20,000 random ticks (' + samples + ' looks)');
  check(Object.keys(hist).length >= 4, 'the random walk met at least four different sources of the goal line');
  check(g.other.length === 0, 'no log line in 20,000 ticks (' + g.other.slice(0, 2) + ')');
}

// ---- a bot plays from the wake-up to the second fire by each of the three open ways, with the pot and with an emberstone ----
// The pace is a first player's (plan 3): the stair mended at 1:20, a walk of 4.2 blocks a second. The bot walks in four legs; each leg stands the player at its end (the land is made there)
// and lets the legs' ticks run in one step. What is not played here is AT THE JOIN: the broken stair by digging and placing, the rivers, bridges and gaps of ll-land, the hut's emberstone,
// the survival of warmth and the fall of night on the way.
const WAYS = [['Emberwood', -1, 0], ['Rime', 0, -1], ['Fens', 0, 1]];
const MIN = (ticks) => (ticks / 3600).toFixed(1);
function runWay(text, way, flame, log) {
  const g = world(text, 7);
  const home = bowlOf(g, 0, 0), dest = bowlOf(g, way[1], way[2]);
  let T = 0; const row = { way: way[0], flame };
  const lf = (n) => { let d; for (let left = n; left > 0; left -= 100) d = dump(g.cmd(32, Math.min(100, left))); T += n; return d; };
  foot(g, home); clock(g, 0, 600, 0, 0); tk(g); T = 1;
  check(dump(g.cmd(3)).g === G.CARRY, way[0] + '/' + flame + ': at 0:00 the line is CARRY THE FLAME UP');
  lf(1199);
  const gx = home.x, gy = home.y - K.LL_BOWL, gz = home.z - 3, below = get(g, gx, gy - 1, gz);
  let r = use(g, below, gx, gy - 1, gz); check(r.ok && r.d.ps === 2, way[0] + '/' + flame + ': 0:20 the pot is set down for the stair');
  lf(2400); r = use(g, K.B_POT, gx, gy, gz); check(r.ok && r.d.ps === 1 && r.d.pot > 5000, way[0] + '/' + flame + ': 1:00 the pot is taken up, it burned on (' + r.d.pot + ')');
  lf(1199); clock(g, T, 600, 0, 0);
  r = use(g, K.B_CAIRN, home.x, home.y - 1, home.z); row.lit1 = T;
  check(r.ok && r.d.n === 1, way[0] + '/' + flame + ': 1:20 the bowl catches');
  const notes = []; let prev = r.d.rv; for (let i = 0; i < 200; i++) { const d = lf(1); if (d.rv !== prev) { notes.push(i + 1); prev = d.rv; } }
  row.notes = notes.join(',');
  check(notes.length === 4 && notes.every((v, i) => Math.abs(v - 40 * (i + 1)) <= 1), way[0] + '/' + flame + ': four answers 40 ticks apart (' + notes.join(',') + ')');
  const d1 = dump(g.cmd(3));
  check(d1.g === G.CHOOSE && lines(g).w1 === WORDS(g, 2), way[0] + '/' + flame + ': THREE FIRES ANSWER. CHOOSE ONE');
  if (flame === 'pot') { r = use(g, K.B_CAIRN, home.x, home.y - 1, home.z); check(r.d.ps === 1 && r.d.pot === 9000, way[0] + '/pot: filled at the new fire'); }
  const dx = dest.x - home.x, dz = dest.z - home.z, dist = Math.hypot(dx, dz), walk = Math.ceil(dist / 4.2 * 60);
  row.dist = Math.round(dist); row.walk = walk;
  const goals = [];
  for (let leg = 1; leg <= 4; leg++) {
    const x = Math.round(home.x + dx * leg / 4), z = Math.round(home.z + dz * leg / 4);
    stand(g, x, home.y - K.LL_BOWL, z);
    const d = lf(Math.round(walk / 4)); goals.push(d.g);
    if (flame === 'stone' && leg === 1) give(g, K.B_STONE, 1);
  }
  const dEnd = dump(g.cmd(3));
  row.potLeft = flame === 'pot' ? dEnd.pot : null;
  check(flame === 'stone' || dEnd.ps === 1, way[0] + '/' + flame + ': the pot still burns when the walk ends (' + dEnd.pot + ' of 9000)');
  foot(g, dest); if (way[0] === 'Emberwood') clearLeaves(g, dest); lf(1200); clock(g, T, 600, 0, 0);               // the climb (and the leaves round the bowl cut)
  if (flame === 'pot') r = use(g, K.B_CAIRN, dest.x, dest.y - 1, dest.z);
  else { setb(g, dest.x, dest.y, dest.z, K.B_STONE); r = { d: put(g, K.B_STONE, dest.x, dest.y, dest.z) }; }
  row.lit2 = T;
  check(r.d.n === 2 && get(g, dest.x, dest.y, dest.z) === K.B_FIRE, way[0] + '/' + flame + ': the second fire burns at ' + MIN(T) + ' minutes');
  lf(12);
  check(dump(g.cmd(3)).g === G.WIDER && lines(g).w1 === WORDS(g, 3), way[0] + '/' + flame + ': TWO FIRES. THE LAND IS WIDER THAN THIS');
  row.goals = goals.join('');
  log.push(row);
  check(g.other.length === 0, way[0] + '/' + flame + ': no log line');
}
function testWays(text) {
  const log = [];
  for (const way of WAYS) for (const flame of ['pot', 'stone']) runWay(text, way, flame, log);
  console.log('  the bot, ticks written down (60 a second; the first fire at 1:20 as in the plan):');
  console.log('    way        flame   first fire  walk(blocks, ticks)   second fire        pot left   goal codes on the legs');
  for (const r of log) console.log('    ' + r.way.padEnd(10) + ' ' + r.flame.padEnd(7) + ' ' + String(r.lit1).padStart(6) + '      ' + (r.dist + ' ' + r.walk).padEnd(20) + '  ' + (r.lit2 + ' (' + MIN(r.lit2) + ' min)').padEnd(18) + ' ' + String(r.potLeft).padStart(6) + '     ' + r.goals + '  answers at +' + r.notes);
  // a first player is slow: the pot dies on the way and the line leads to flame
  const g = world(text, 7);
  const home = bowlOf(g, 0, 0), dest = bowlOf(g, -1, 0);
  foot(g, home); clock(g, 0, 600, 0, 0); tk(g);
  use(g, K.B_CAIRN, home.x, home.y - 1, home.z); tk(g, 200);
  use(g, K.B_CAIRN, home.x, home.y - 1, home.z);
  stand(g, Math.round(home.x + (dest.x - home.x) / 2), home.y - K.LL_BOWL, Math.round(home.z + (dest.z - home.z) / 2));
  clock(g, 6000, 600, 0, 0, 20); g.cmd(32, 30);
  let d = dump(g.cmd(3));
  check(d.outf === 1 && d.ps === 0, 'a slow player: the pot dies on the way (the ring ran down)');
  g.cmd(32, 10); d = dump(g.cmd(3));
  check(d.g === G.OUT && lines(g).w1 === WORDS(g, 1), 'at once the goal line says YOUR POT IS EMPTY. FETCH A FLAME');
  const from = [home, ...[0, 1, 2].map((i) => { const e = g.cmd(51, i); return { x: e[0], z: e[1] }; })].map((p) => ({ p, d: Math.hypot(p.x - g._x, p.z - g._z) })).sort((p, q) => p.d - q.d)[0];
  check(d.fmx === from.p.x * 256 + 128 && d.fmz === from.p.z * 256 + 128, 'the strip and the marker lead to the nearest flame: home\'s fire, or the crate of the hut on this way when that is nearer (' + from.d.toFixed(0) + ' blocks)');
  // walking back and filling the pot again ends it
  foot(g, home); tk(g);
  use(g, K.B_CAIRN, home.x, home.y - 1, home.z); d = tk(g, 12);
  check(d.outf === 0 && d.g !== G.OUT && d.ps === 1, 'a refilled pot ends the line');
}


// ---- pictures: smoke by day, dusk and night from the home tower, four ways, as the processor draws them (no chip in node) ----
function pngBig(fb, w, h, pal, scale) {
  const zlib = require('zlib');
  const W = w * scale, H = h * scale, raw = Buffer.alloc((W * 3 + 1) * H);
  let o = 0;
  for (let y = 0; y < H; y++) { raw[o++] = 0; for (let x = 0; x < W; x++) { const c = fb[((y / scale) | 0) * w + ((x / scale) | 0)] & 15; raw[o++] = pal[c * 4]; raw[o++] = pal[c * 4 + 1]; raw[o++] = pal[c * 4 + 2]; } }
  const crcT = []; for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; crcT[n] = c >>> 0; }
  const crc = (b) => { let c = 0xffffffff; for (let i = 0; i < b.length; i++) c = crcT[(c ^ b[i]) & 255] ^ (c >>> 8); return (c ^ 0xffffffff) >>> 0; };
  const chunk = (type, data) => { const len = Buffer.alloc(4); len.writeUInt32BE(data.length); const td = Buffer.concat([Buffer.from(type), data]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([len, td, c]); };
  const ihdr = Buffer.alloc(13); ihdr.writeUInt32BE(W, 0); ihdr.writeUInt32BE(H, 4); ihdr[8] = 8; ihdr[9] = 2;
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', zlib.deflateSync(raw, { level: 9 })), chunk('IEND', Buffer.alloc(0))]);
}
function testSheets(text) {
  const g = world(text, 7);
  const home = bowlOf(g, 0, 0);
  foot(g, home); tk(g); catchHome(g); tk(g, 520);
  // stand on the rim of the tower beside the bowl: the four neighbours answer, home burns
  const yaws = [['north', 2048], ['east', 1024], ['south', 0], ['west', 3072]];
  const times = [['day', 9000], ['dusk', 26500], ['night', 33000]];
  const W = 4 * 160, H = 3 * 144;
  const out = {};
  for (const gl of [0, 1]) {
    g.cmd(39, gl);
    const sheet = new Uint8Array(W * H); const per = []; let drawn = 0;
    for (let ti = 0; ti < times.length; ti++) for (let yi = 0; yi < yaws.length; yi++) {
      stand(g, home.x + 2, home.y, home.z + 2, yaws[yi][1] * 16, 0);
      clock(g, times[ti][1] + (ti === 2 ? 96 * yi : 0), 600, 0, 0);
      tk(g, 2);
      for (let k = 0; k < 3; k++) g.cmd(2, g._x, g._y, g._z, g._yaw, g._pitch);
      const r = g.cmd(37);
      const fb = g.s.fb();
      for (let y = 0; y < 144; y++) for (let x = 0; x < 160; x++) sheet[(ti * 144 + y) * W + yi * 160 + x] = fb[y * 160 + x];
      per.push(times[ti][0].slice(0, 2) + '/' + yaws[yi][0][0] + ':' + r[0]);
      drawn += r[0];
    }
    out[gl] = sheet;
    console.log('  ' + (gl ? 'shader picture (the chip\'s, as the processor works it out), plumes as rectangles' : 'processor picture, vox_spr flag 4') + ': sprite pixels ' + per.join(' '));
    if (gl === 0) check(drawn > 0, 'the smoke is drawn over the far land without a chip (vox_spr flag 4)');
    if (SHEETS) { fs.mkdirSync(SHEETS, { recursive: true }); const f = path.join(SHEETS, gl ? 'fires_chip.png' : 'fires_processor.png'); fs.writeFileSync(f, pngBig(sheet, W, H, g.s.palette(), 2)); console.log('  wrote ' + f); }
  }
  g.cmd(39, 0);
}
function testWidths(text) {
  const g = world(text, 7);
  const home = bowlOf(g, 0, 0);
  foot(g, home); tk(g); catchHome(g); tk(g, 200);
  const w = g.cmd(41);
  let worst = 0; for (const v of w) worst = Math.max(worst, v);
  check(w.length === 60 && worst <= 156, 'every message line fits the screen (widest ' + worst + ' px of 160)');
  let widest = 0, n = 0;
  for (const gc of [20, 21, 22, 23, 24, 25, 26, 27, 28, 29]) for (const ent of [0, 7, 12, 17]) for (const bg of [2005, 4000, 6103, 1000, 7000, 25018, 26040, 27030, 30000]) for (const ps of [0, 1, 2]) {
    const r = g.cmd(42, gc, ent, bg, ps); n++; widest = Math.max(widest, r[0], r[1]);
    if (r[0] < 20 || r[1] < 20 || r[0] > 158 || r[1] > 158) check(false, 'goal ' + gc + ' entry ' + ent + ' begun ' + bg + ' pot ' + ps + ' draws widths ' + r[0] + ', ' + r[1]);
  }
  for (const fs of [1, 2, 3]) for (const d of [1, 9, 71, 640, 9999]) for (const aw of [0, 30]) for (const t of [9000, 30000]) {      // where the next flame is: a fire, a hut, the pot left behind, at any distance, by day and by night
    clock(g, t, 600, 0, 0); const r = g.cmd(50, fs, d, aw); n++; widest = Math.max(widest, r[0], r[1]);
    if (r[0] < 60 || r[1] < 60 || r[0] > 158 || r[1] > 158) check(false, 'no flame, source ' + fs + ' at ' + d + ' blocks' + (aw ? ', walking away' : '') + ' draws widths ' + r[0] + ', ' + r[1]);
  }
  for (const nv of [1, 2, 3, 4, 5, 6]) for (const ent of [0, 7, 12, 17, 24]) for (const ps of [0, 1, 5]) for (const on of [0, 1]) for (const t of [25900, 30000]) {      // the night's
    clock(g, t, 600, 0, 0); const r = g.cmd(52, nv, ent, ps, on); n++; widest = Math.max(widest, r[0], r[1]);
    if (r[0] < 60 || r[1] < 60 || r[0] > 158 || r[1] > 158) check(false, 'the night, ' + nv + ' entry ' + ent + ' pot ' + ps + (on ? ' sitting' : '') + ' at ' + t + ' draws widths ' + r[0] + ', ' + r[1]);
  }
  check(widest <= 158, 'all ' + n + ' goal lines of the ten sources fit the screen (widest ' + widest + ' px)');
}
function testHud(text) {
  testWidths(text);
  // the HUD of the fires as a player sees it: the goal lines, the strip, the ring of the pot, the banner, a refusal; each state a picture (processor), looked at, and measured
  const g = world(text, 7);
  const home = bowlOf(g, 0, 0), wood = bowlOf(g, -1, 0);
  const shots = [];
  const shot = (name) => { for (let k = 0; k < 2; k++) g.cmd(2, g._x, g._y, g._z, g._yaw, g._pitch); g.cmd(40); shots.push({ name, fb: g.s.fb() }); };
  foot(g, home); clock(g, 9000, 600, 0, 0); tk(g, 14); shot('start');
  tk(g, 600);
  use(g, K.B_CAIRN, home.x, home.y - 1, home.z); tk(g, 30); shot('catch');
  tk(g, 600); stand(g, home.x - 10, home.y - K.LL_BOWL, home.z - 6, 3072 * 16, 0); tk(g, 14); shot('choose');
  g.cmd(6, 9000, 600, 0, 0, 1); refill(g); stand(g, wood.x, wood.y - K.LL_BOWL, wood.z - 3, 3072 * 16, 0);
  for (const [dx, dy, dz] of [[1, 0, 0], [-3, -3, 3], [0, 3, -3]]) setb(g, wood.x + dx, wood.y + dy, wood.z + dz, K.B_RLEAF);
  tk(g, 3); use(g, K.B_CAIRN, wood.x, wood.y - 1, wood.z); tk(g, 12); shot('refused');
  clock(g, 20000, 600, 2, 0); tk(g, 3); clock(g, 20000, 600, 0, 0); tk(g, 14); shot('out');
  const W = 3 * 160, H = 2 * 144, sheet = new Uint8Array(W * H);
  shots.forEach((s, k) => { const cx = (k % 3) * 160, cy = Math.floor(k / 3) * 144; for (let y = 0; y < 144; y++) for (let x = 0; x < 160; x++) sheet[(cy + y) * W + cx + x] = s.fb[y * 160 + x]; });
  if (SHEETS) { const f = path.join(SHEETS, 'fires_hud.png'); fs.writeFileSync(f, pngBig(sheet, W, H, g.s.palette(), 3)); console.log('  wrote ' + f); }
  check(shots.length === 5, 'five HUD pictures made');
}
function testTable(text) {
  // the table of 25 marches is rebuilt only when the march changes, and then it is the new march's neighbours
  const g = world(text);
  const home = bowlOf(g, 0, 0), east = bowlOf(g, 1, 0), far = bowlOf(g, 4, 0);
  foot(g, home); let d = tk(g, 3);
  check(d.cmx === 0 && d.cmz === 0, 'the table is made for the home march');
  const b0 = d.builds; d = tk(g, 40);
  check(d.builds === b0, 'it is not rebuilt while the player stays in the march (' + b0 + ' builds)');
  d = go(g, east);
  check(d.cmx === 1 && d.builds === b0 + 1, 'one march east: the table is rebuilt once (cmx ' + d.cmx + ', builds ' + d.builds + ')');
  d = go(g, far);
  check(d.cmx === 4 && d.builds === b0 + 2, 'four marches east: rebuilt (cmx ' + d.cmx + ')');
  d = go(g, home);
  check(d.cmx === 0 && d.builds === b0 + 3, 'and back home again (cmx ' + d.cmx + ')');
  // a fire lit in a far march is found at once from the table when the player comes back
  foot(g, east); tk(g); addFire(g, 1, 0); d = tk(g, 3);
  check(d.n >= 1, 'a fire of the east march is on the list');
}
// ---- found by the review: each of these was wrong once, and each has its control in testControls ----
const yawTo = (dx, dz) => Math.round(((Math.atan2(dx, dz) / (2 * Math.PI)) * 4096 + 4096) % 4096) * 16;
function testStartKept(text) {
  // before the first fire burns nothing puts the ember out: not water, not a pool beside a pot set down
  const g = world(text); const home = bowlOf(g, 0, 0); foot(g, home); tk(g);
  clock(g, 100, 600, 2, 0); tk(g, 3); clock(g, 100, 600, 0, 0);
  let d = tk(g, 12);
  check(d.ps === 1 && d.pot >= 900 && d.outf === 0 && d.g === G.CARRY, 'water before the first fire does not put the ember out: the start can never be lost (pot ' + d.ps + ', ' + d.pot + ', goal ' + d.g + ')');
  const gx = home.x, gy = home.y - K.LL_BOWL, gz = home.z - 3, below = get(g, gx, gy - 1, gz);
  let r = use(g, below, gx, gy - 1, gz); check(r.ok && r.d.ps === 2, 'the pot is set down before the first fire');
  setb(g, gx + 1, gy, gz, K.B_WATER); d = tk(g, 25);
  check(d.ps === 1 && d.pot >= 900 && d.outf === 0 && get(g, gx, gy, gz) === 0, 'water beside a pot set down before the first fire: the pot is in the hands again, its ember alive (' + d.ps + ', ' + d.pot + ')');
  setb(g, gx + 1, gy, gz, 0);
  // after the first fire water does put it out, and the line leads to flame
  catchHome(g); tk(g, 5); refill(g); r = use(g, below, gx, gy - 1, gz); setb(g, gx + 1, gy, gz, K.B_WATER); d = tk(g, 25);
  check(d.ps === 0 && d.outf === 1 && d.m === FM.OUT && get(g, gx, gy, gz) === 0, 'once a fire burns, water beside a pot set down puts it out, with the line THE FLAME IN YOUR POT IS OUT');
  stand(g, home.x - 40, home.y - K.LL_BOWL, home.z); d = tk(g, 12); check(d.g === G.OUT && d.fmx === home.x * 256 + 128, 'and the goal line leads to the fire');
}
function testPotFar(text) {
  // a pot set down waits when its land is not loaded (far away, or right after a save is read), and a pot that was dug up is in the hands
  const g = world(text); const home = bowlOf(g, 0, 0); foot(g, home); tk(g); catchHome(g); tk(g, 5); refill(g);
  const gx = home.x, gy = home.y - K.LL_BOWL, gz = home.z - 3, below = get(g, gx, gy - 1, gz);
  let r = use(g, below, gx, gy - 1, gz); check(r.ok && r.d.ps === 2, 'the pot is set down at home');
  let worst = 2;
  for (const far of [200, 400, 900]) { stand(g, gx + far, gy, gz); const d = tk(g, 5); if (d.ps !== 2 || d.ptn !== 1 || d.outf !== 0) worst = d.ps; }
  check(worst === 2, 'walking 200, 400 and 900 blocks away does not lose the pot that stands at home');
  stand(g, gx, gy, gz - 1); tk(g, 5);
  check(get(g, gx, gy, gz) === K.B_POT, 'it still stands there when you come back');
  r = use(g, K.B_POT, gx, gy, gz); check(r.ok && r.d.ps === 1 && r.d.pot > 8900, 'and is taken up with its ember (it did not burn down while you were far: ' + r.d.pot + ')');
  // dug up by something else: in the hands, not out
  use(g, below, gx, gy - 1, gz); tk(g, 100); setb(g, gx, gy, gz, 0);
  let d = tk(g, 2); check(d.ps === 1 && d.outf === 0 && d.pot > 8700 && d.ptn === 0, 'a pot whose block was dug away is in the hands again with its ember (' + d.ps + ', ' + d.pot + ')');
  // a save with the pot set down: the first ticks after it is read, before the land is there, do not lose it
  use(g, below, gx, gy - 1, gz); tk(g, 3);
  const end = g.cmd(14, 0, 0)[0];
  g.cmd(1, 7); d = dump(g.cmd(15, end, 0)); check(d.ps === 2 && d.ptn === 1, 'the save is read: the pot stands set down');
  d = tk(g, 1); check(d.outf === 0 && (d.ps === 2 || (d.ps === 1 && d.pot > 8000)), 'the first ticks after loading do not put it out: it stands, or (this test has no region store, its block is not there) it is in the hands (' + d.ps + ', ' + d.pot + ')');
  // the pot went out, saved, loaded: the line still leads to flame
  const g2 = world(text); const h2 = bowlOf(g2, 0, 0); foot(g2, h2); tk(g2); catchHome(g2); tk(g2, 20); refill(g2);
  clock(g2, 100, 600, 2, 0); tk(g2, 2); clock(g2, 100, 600, 0, 0); d = tk(g2, 12); check(d.ps === 0 && lines(g2).w1 === WORDS(g2, 5), 'the pot is out');
  const e2 = g2.cmd(14, 0, 0)[0]; g2.cmd(1, 7); g2.cmd(15, e2, 0); stand(g2, h2.x - 40, h2.y - K.LL_BOWL, h2.z); d = tk(g2, 12);
  check(d.g === G.OUT && d.outf === 1 && d.ps === 0, 'saved and loaded with the ember out: the goal line still says so and leads to flame (goal ' + d.g + ')');
}
function testLabelFar(text) {
  // looking at a smoke for half a second shows its land and distance, also where home is far (the table of 25 does not hold it)
  const g = world(text); const b = bowlOf(g, 4, 0), c = bowlOf(g, 5, 0); addFire(g, 5, 0);
  stand(g, b.x, b.y - K.LL_BOWL, b.z - 3, yawTo(c.x - b.x, c.z - (b.z - 3)), 0); tk(g, 3);
  let r = g.cmd(43, 40);
  check(r[0] >= 0 && r[1] >= 30, 'four marches from home, looking at a burning fire for 40 pictures shows its label (entry ' + r[0] + ', ' + r[1] + ' pictures)');
  const h = bowlOf(g, 0, 0), e = bowlOf(g, 1, 0); addFire(g, 1, 0);
  stand(g, h.x, h.y - K.LL_BOWL, h.z - 3, yawTo(e.x - h.x, e.z - (h.z - 3)), 0); tk(g, 3);
  r = g.cmd(43, 40); check(r[0] >= 0 && r[1] >= 30, 'and at home as well');
  r = g.cmd(43, 1); stand(g, h.x, h.y - K.LL_BOWL, h.z - 3, yawTo(e.x - h.x, e.z - (h.z - 3)) + 600 * 16, 0); tk(g, 1); r = g.cmd(43, 5);
  check(r[1] < 30, 'looking away ends it');
}
function testBegunLine(text) {
  // a stone waits in a cold Rime bowl; the player goes away and warms up: the rule holds now, the stone catches only when he is back. The line must not be empty meanwhile
  const g = world(text); const home = bowlOf(g, 0, 0); foot(g, home); tk(g); catchHome(g); tk(g, 200);
  const rime = bowlOf(g, 0, -1); foot(g, rime); clock(g, 9000, 100, 0, 0); tk(g);
  give(g, K.B_STONE, 1); setb(g, rime.x, rime.y, rime.z, K.B_STONE);
  let d = put(g, K.B_STONE, rime.x, rime.y, rime.z); check(d.m === FM.COLD && d.n === 1, 'cold hands: the stone waits in the Rime bowl');
  d = tk(g, 12); let l = lines(g); check(d.g === G.BEGUN && l.w1 > 24 && l.w2 > 24, 'the goal line is the fire half solved, with its why and its way');
  stand(g, rime.x + 60, rime.y - K.LL_BOWL, rime.z); clock(g, 9000, 600, 0, 0); d = tk(g, 45); l = lines(g);
  check(d.n === 1 && l.w1 > 24 && l.w2 > 24 && d.g !== G.BEGUN, '60 blocks away and warm again: the line is not empty (goal ' + d.g + ', ends ' + l.w1 + ', ' + l.w2 + ')');
  check(d.fmx === rime.x * 256 + 128 && d.fmz === rime.z * 256 + 128, 'and its marker still leads to that bowl');
  foot(g, rime); d = tk(g, 45); check(d.n === 2, 'back at the tower the waiting stone catches');
}
function testFillHint(text) {
  // the pot is empty beside a burning fire: the first line says how it is filled, the second what comes then; from below that one has to go up. With a flame, or with an emberstone, neither is said
  const dry = (gg) => { clock(gg, 100, 600, 2, 0); tk(gg, 2); clock(gg, 100, 600, 0, 0); return tk(gg, 12); };
  const g = world(text); const home = bowlOf(g, 0, 0); foot(g, home); tk(g); catchHome(g); let d = tk(g, 200);
  const fill = WORDS(g, 4), above = WORDS(g, 5), usual = lines(g).w1;
  check(d.ps === 1 && d.g === G.CHOOSE && usual === WORDS(g, 2), 'after the first fire the pot has a flame, and the line speaks of the smokes');
  d = dry(g); let l = lines(g);
  check(d.ps === 0 && d.g === G.CHOOSE && l.w1 === above && l.w2 > 80 && l.w2 <= 158, 'the pot empty at the tower\'s foot: A FIRE IS ABOVE, UP THE STAIR (' + [l.w1, l.w2] + ' px)');
  stand(g, home.x, home.y, home.z + 1); d = tk(g, 12); l = lines(g);
  check(l.w1 === fill && fill > 60 && fill <= 158 && l.w2 > 60, 'on top of the tower: FILL YOUR POT AT THE FIRE, and what comes then (' + [l.w1, l.w2] + ' px)');
  refill(g); tk(g, 12); check(lines(g).w1 === usual, 'with the pot filled the line is the usual one again');
  stand(g, home.x - 40, home.y - K.LL_BOWL, home.z); g.cmd(6, 9000, 600, 0, 0, 2); d = tk(g, 15); l = lines(g);
  check(d.g === G.OUT && l.w1 === WORDS(g, 1) && l.w2 > 80, '40 blocks away with the pot empty both lines lead to the fire');
  clock(g, 30000, 600, 0, 0); d = tk(g, 12); check(d.g === G.OUT && lines(g).w1 === WORDS(g, 6) && d.fmx === home.x * 256 + 128, 'by night, too');
  clock(g, 9000, 600, 0, 0); give(g, K.B_STONE, 1); d = tk(g, 12); l = lines(g);
  check(d.g !== G.OUT && l.w1 !== WORDS(g, 1) && l.w1 !== fill, 'with an emberstone in the satchel one is not sent for a flame');
  // a Great Cairn lit with the pot: seven seconds long the first line is the ring that closes, the second how the pot is filled; then the flame goes first
  const g2 = world(text); const h2 = bowlOf(g2, 0, 0); foot(g2, h2); tk(g2); catchHome(g2); tk(g2, 200);
  for (const [mx, mz] of [[1, -1], [2, 0], [1, 1]]) addFire(g2, mx, mz);
  refill(g2); const east = bowlOf(g2, 1, 0); go(g2, east); clock(g2, 9000, 600, 0, 0);
  const r = use(g2, K.B_CAIRN, east.x, east.y - 1, east.z); d = tk(g2, 12); l = lines(g2);
  check(count(g2, K.B_STONE) === 0, 'no emberstone in the satchel there');
  check(r.d.n === 5 && d.ps === 0 && d.g === G.RING && l.w1 !== above && l.w1 !== fill && l.w2 > 100 && l.w2 <= 158, 'after a Great Cairn caught by the pot: A RING CLOSES, and under it how the pot is filled again (' + [l.w1, l.w2] + ' px)');
  tk(g2, 450); check(lines(g2).w1 === above, 'when the banner is gone the flame goes first');
}
function testHudCost(text) {
  // the HUD of the fires with the pot in the hands (ring, strip, 25 marches): what one picture costs
  const g = world(text); const home = bowlOf(g, 0, 0); foot(g, home); tk(g); catchHome(g); tk(g, 200); refill(g); tk(g, 300);
  g.cmd(49, 1); g.cmd(49, 0); const u0 = g.units; g.cmd(49, 10); const u = Math.round((g.units - u0) / 10);
  console.log('  lf_hud with the pot in the hands: ' + u + ' units a picture');
  check(u <= HUD_LIMIT, 'lf_hud with the pot in the hands costs at most ' + HUD_LIMIT + ' units a picture (' + u + ')');
}
const HUD_LIMIT = 22000;      // (since the join the marks over the smokes are drawn here, three of them while one chooses; the game's own marker of about 3,000 units is not drawn in this world)
function testFireDist(text) {
  // what the game asks for creatures and the night's cold: blocks to the nearest burning fire, 100000 when none is near
  const g = world(text); const home = bowlOf(g, 0, 0), fen = bowlOf(g, 0, 1); foot(g, home); tk(g);
  check(g.cmd(48, home.x, home.z)[0] === 100000, 'no fire burns: the distance is 100000');
  catchHome(g); tk(g, 3);
  check(g.cmd(48, home.x, home.z)[0] === 0 && g.cmd(48, home.x + 30, home.z - 40)[0] === 50, 'home burns: 0 at its bowl, 50 at 30 and 40 blocks from it');
  addFire(g, 0, 1);
  const want = Math.floor(Math.hypot(fen.x - home.x - 100, fen.z - home.z - 200)), got = g.cmd(48, home.x + 100, home.z + 200)[0];
  check(Math.abs(got - Math.min(want, 223)) <= 1, 'with two fires the nearer one counts (' + got + ')');
}
function testNightLine(text) {
  const g = world(text); const home = bowlOf(g, 0, 0); foot(g, home); tk(g); catchHome(g); tk(g, 200);
  const fen = bowlOf(g, 0, 1); foot(g, fen); clock(g, 33000, 600, 0, 0); const d = tk(g, 12); const l = lines(g);
  check(d.g === G.NIGHT && l.w1 <= 158 && l.w2 <= 158 && l.w2 > 100, 'at night beside a cold bowl that answers both lines fit the screen (LIGHT IT, OR SIT THE NIGHT OUT HERE: ' + l.w2 + ' px of 160)');
  // the second fire is lit after dusk at a first player's pace (plan 3, minute ten): beside it the line is TWO FIRES, not the night; away from it the night again
  give(g, K.B_STONE, 1); setb(g, fen.x, fen.y, fen.z, K.B_STONE); let e = put(g, K.B_STONE, fen.x, fen.y, fen.z);
  e = tk(g, 12);
  check(e.n === 2 && e.g === G.WIDER && lines(g).w1 === WORDS(g, 3), 'the second fire lit at night: TWO FIRES. THE LAND IS WIDER THAN THIS (goal ' + e.g + ')');
  stand(g, fen.x + 100, fen.y - K.LL_BOWL, fen.z); e = tk(g, 12);
  check(e.g === G.NIGHT, '100 blocks from it the night is the line again (goal ' + e.g + ')');
  // a damaged save that holds no fire and no flame: the pot is in the hands with its last tenth
  for (const [i, v] of [[0, 0x504f5453], [1, 3], [2, 0 | (1 << 8)], [3, 0], [4, 0]]) g.cmd(16, i, v);
  g.cmd(1, 7); e = dump(g.cmd(15, 5, 0));
  check(e.n === 0 && e.ps === 1 && e.pot === 900 && e.outf === 0, 'a save with no fire and no flame gives the pot back with its last tenth (' + e.ps + ', ' + e.pot + ')');
  // CARRY THE FLAME UP: at the foot the second line is about the way up, at the top about the bowl
  const g2 = world(text); const h2 = bowlOf(g2, 0, 0); foot(g2, h2); tk(g2, 12); const a = lines(g2);
  stand(g2, h2.x, h2.y, h2.z + 1); tk(g2, 12); const b = lines(g2);
  check(a.g === G.CARRY && b.g === G.CARRY && a.w2 !== b.w2 && b.w2 > 60 && b.w2 <= 158, 'with the pot at the top of the tower the second line is about the bowl, no more about the stair (' + a.w2 + ' and ' + b.w2 + ' px)');
}
function testBigLoad(text) {
  // 4,096 fires in a square of 64 x 64 marches, as a player lights them: saved, then read into a new world inside one tick of this test's budget (1,000,000 units, half of the console's).
  // Before the review reading them cost 1.8 million units and the walk over the whole hash 0.23 million more: over the console's own 2,000,000, so such a save could not be read at all.
  const g = world(text);
  for (let r = 0; r < 64; r++) g.cmd(47, -32, r - 32, 64);
  g.cmd(34); const b = g.units; const end = g.cmd(35)[0]; const su = g.units - b;
  check(end === 3 + 2 * 4096 + 5, '4,096 fires are saved as ' + end + ' words');
  let n = -1, lu = -1, err = '';
  g.cmd(1, 7);
  try { n = g.cmd(44, end)[0]; lu = g.units - b; } catch (e) { err = String(e.message).split('\n')[0]; }
  console.log('  4,096 fires: saving ' + su + ' units, reading ' + lu + ' units (a tick has 2,000,000)');
  check(n === 4096 && lu > 0 && lu < 950000 && su < 600000, 'a save of 4,096 fires is read inside one tick (' + (err || lu + ' units') + ')');
  check([[-32, -32], [31, 31], [0, 0], [-1, 17]].every(([mx, mz]) => g.cmd(20, mx, mz)[1] === 1) && g.cmd(20, 32, 0)[0] === -1, 'and every fire burns again, none more');
  g.cmd(1, 7); check(dump(g.cmd(3)).n === 0 && g.cmd(20, 0, 0)[0] === -1 && g.cmd(20, 31, 31)[0] === -1, 'a new world after it is empty');
}
function testTwin(text) {
  // a Great Cairn's smoke is double, also while it only answers (plan 3, at 1:30): from home the east smoke has two columns
  const g = world(text, 7); const home = bowlOf(g, 0, 0); foot(g, home); tk(g); catchHome(g); tk(g, 520);
  for (const gl of [0, 1]) {
    stand(g, home.x + 2, home.y, home.z + 2, 1024 * 16, 0); clock(g, 9000, 600, 0, 0); tk(g, 2);
    for (let k = 0; k < 3; k++) g.cmd(2, g._x, g._y, g._z, g._yaw, g._pitch);
    g.cmd(46, 0); const one = g.cmd(45, gl);
    check(one[1] === 4 && one[2] === 5, (gl ? 'shaders' : 'processor') + ': four smokes answer and five columns are drawn, the Great Cairn in the east is double (' + one[1] + ' smokes, ' + one[2] + ' columns)');
  }
  g.cmd(39, 0);
}
function testWhiteSeen(text) {
  // without a chip the far sky is nearly white: the smoke of a fire that burns must still be seen. From the Fens tower, looking back at home by day: its smoke has a shaded side and a burning foot
  const g = world(text, 7); const home = bowlOf(g, 0, 0), fen = bowlOf(g, 0, 1); foot(g, home); tk(g); catchHome(g); tk(g, 520);
  stand(g, fen.x + 2, fen.y, fen.z + 2, yawTo(home.x - fen.x - 2, home.z - fen.z - 2), 0); clock(g, 9000, 600, 0, 0); tk(g, 9);
  for (let k = 0; k < 3; k++) g.cmd(2, g._x, g._y, g._z, g._yaw, g._pitch);
  g.cmd(46, 0); const before = Uint8Array.from(g.s.fb()); const r = g.cmd(45, 0); const fb = g.s.fb();
  let changed = 0, dark = 0, flame = 0, sky = {};
  for (let y = 0; y < 144; y++) for (let x = 60; x < 100; x++) { const a = before[y * 160 + x] & 15, b = fb[y * 160 + x] & 15; if (a !== b) { changed++; sky[a] = (sky[a] || 0) + 1; if (b === K.C_FOG || b === K.C_SLATE) dark++; if (b === K.C_FLAME || b === K.C_AMBER) flame++; } }
  check(r[2] >= 1 && changed >= 8 && dark >= 3 && flame >= 2, 'without a chip the burning fire of home is seen from the next tower against the pale sky: ' + changed + ' pixels of smoke, ' + dark + ' of them shaded and ' + flame + ' of flame (sky colours behind it ' + JSON.stringify(sky) + ')');
  // with shaders (gl = 1) the shaded side (c2 = C_MIST) must be drawn before the lit face (c1 = C_FROST), else the GPU depth test hides it
  g.cmd(46, 1); const beforeGl = Uint8Array.from(g.s.fb()); const rGl = g.cmd(45, 1); const fbGl = g.s.fb();
  let glLit = 0, glShade = 0;
  for (let y = 0; y < 144; y++) for (let x = 60; x < 100; x++) { const a = beforeGl[y * 160 + x] & 15, b = fbGl[y * 160 + x] & 15; if (a !== b) { if (b === K.C_FROST) glLit++; if (b === K.C_MIST) glShade++; } }
  g.cmd(39, 0);
  check(rGl[2] >= 1 && glLit >= 3 && glShade >= 3, 'with shaders the burning fire of home shows both lit (' + glLit + ' C_FROST) and shaded (' + glShade + ' C_MIST) smoke pixels');
}
function testDrawCost(text) {
  // eight smokes round the player (every second march burns, the others answer): what lf_draw costs in one picture, on both ways of drawing, by day and by night.
  // Measured as the same picture with and without lf_draw, the second of two alike each time (the first after a turn makes the land's own cost jump).
  const g = world(text, 7); const home = bowlOf(g, 0, 0); foot(g, home); tk(g);
  const bowls = [];
  for (let mx = -2; mx <= 2; mx++) for (let mz = -2; mz <= 2; mz++) { bowls.push(bowlOf(g, mx, mz)); if (((mx + mz) & 1) === 0) addFire(g, mx, mz); }
  let at = null;
  for (let dx = -150; dx <= 150 && !at; dx += 25) for (let dz = -150; dz <= 150 && !at; dz += 25) {
    const x = home.x + dx, z = home.z + dz;
    if (Math.floor(x / 320) !== 0 || Math.floor(z / 320) !== 0) continue;
    const n = bowls.filter((b) => { const d = (b.x - x) ** 2 + (b.z - z) ** 2; return d <= 470 * 470 && d >= 100; }).length;
    if (n >= 8) at = [x, z];
  }
  if (!check(!!at, 'a place in the home march from which eight fires are within 480 blocks')) return;
  const worst = [0, 0]; let sel = 0; const rows = [];
  for (const gl of [0, 1]) for (const [nm, t] of [['day', 9000], ['night', 33000]]) for (const yaw of [0, 1024, 2048, 3072]) {
    stand(g, at[0], home.y + 30, at[1], yaw * 16, 0); clock(g, t, 600, 0, 0); tk(g, 9);
    for (let k = 0; k < 3; k++) g.cmd(2, g._x, g._y, g._z, g._yaw, g._pitch);
    g.cmd(46, gl); g.cmd(46, gl); const u0 = g.units; g.cmd(45, gl); const r = g.cmd(45, gl); const u = g.units - u0;
    worst[gl] = Math.max(worst[gl], u); sel = Math.max(sel, r[1]); rows.push((gl ? 'gl' : 'cpu') + '/' + nm[0] + '/' + yaw + ':' + u);
  }
  g.cmd(39, 0);
  console.log('  lf_draw with ' + sel + ' smokes, units a picture: ' + rows.join(' '));
  check(sel === 8, 'eight smokes are shown at once (' + sel + ')');
  check(worst[0] <= DRAW_LIMIT, 'without a chip lf_draw with eight smokes costs at most ' + DRAW_LIMIT + ' units a picture, the plan\'s limit (worst ' + worst[0] + ')');
  check(worst[1] <= DRAW_LIMIT_GL, 'with the shaders (48 to 96 rectangles) at most ' + DRAW_LIMIT_GL + ' (worst ' + worst[1] + '; it was 24,000 to 30,000 with six smokes before the review, and is still over the plan\'s 5,000)');
}
const DRAW_LIMIT = 5000, DRAW_LIMIT_GL = 14000;
// controls: each is a change of the cart on purpose; the named tests have to turn red with it, else they check nothing
function runRed(name, text, from, to, tests) {
  const bad = typeof from === 'function' ? from(text) : text.replace(from, to);
  if (bad === text) { check(false, 'control ' + name + ': the place to change was not found'); return; }
  const f0 = fails, c0 = checks, log = console.log; const lines = [];
  console.log = (s) => { lines.push(String(s)); };
  let threw = false;
  try { for (const fn of tests) fn(bad); } catch (e) { threw = true; lines.push('threw ' + e.message); }
  console.log = log;
  const red = fails - f0;
  fails = f0; checks = c0;
  check(red > 0 || threw, 'control ' + name + ' turns the tests red (' + red + ' checks failed' + (threw ? ', and one threw' : '') + '; first: ' + (lines.find((l) => l.startsWith('FAIL') || l.startsWith('threw')) || '').slice(0, 90) + ')');
}
function testControls(text) {
  runRed('"the four fires of a Great Cairn left out"', text, 'let n: i64 = 4 - fi_great_n(mx, mz);', 'let n: i64 = 0;', [testGreat]);
  runRed('"the table not renewed at a new march"', text, 'if (cx != fi_cmx || cz != fi_cmz) { fi_fill(cx, cz); }', 'if (fi_builds == 0) { fi_fill(cx, cz); }', [testTable]);
  runRed('"the 4,097th fire accepted"', text, 'const FI_MAX: i64 = 4096;', 'const FI_MAX: i64 = 4200;', [testSave, testCost]);
  // the review's repairs, each taken out again
  runRed('"water puts the ember out before the first fire"', text, 'if (fi_n == 0) { if (g_pot > FI_POT_FLOOR) { g_pot -= 1; } else { g_pot = FI_POT_FLOOR; } return; }', 'if (g_wet != 0) { fi_pot_out(1); return; } if (fi_n == 0 && g_pot <= FI_POT_FLOOR) { g_pot = FI_POT_FLOOR; return; }', [testStartKept]);
  runRed('"wet feet put the ember out"', text, 'if (g_wet >= 2 || is_water(vox_get(g_px >> 8, (g_py + 256) >> 8, g_pz >> 8))) { return true; }', 'if (g_wet != 0) { return true; }', [testPotMoves]);
  runRed('"land that is not loaded counts as a pot taken away"', text, 'if (v < 0) { i += 1; continue; }', '', [testPotFar]);
  runRed('"the ember that went out is not in the save"', text, 'fi_ps | (fi_outf << 8) | (fi_gap << 9)', 'fi_ps | (fi_gap << 9)', [testPotFar]);
  runRed('"the look label only where home is in the table"', text, 'if (fi_cmx == 1 << 40) { return; }', 'if (fi_ti(0, 0) < 0 || fi_cmx == 1 << 40) { return; }', [testLabelFar]);
  runRed('"a waiting stone whose rule holds gives an empty line"', text, 'if (r == FM_NONE) { return false; }', '', [testBegunLine]);
  runRed('"the night line wider than the screen"', text, 'return text("LIGHT THIS FIRE"); }', 'return text("LIGHT THIS FIRE BEFORE THE COLD COMES"); }', [testNightLine]);
  runRed('"the night hides TWO FIRES beside the fire just lit"', text, 'if (!nt_first() || fi_ban_t > 0) { return NV_NONE; }', 'if (!nt_first()) { return NV_NONE; }', [testNightLine]);
  runRed('"nothing says how to take a flame along"', text, 'if (g == G_OUT || (fi_gfill != 0 && !fi_reward())) { return fi_flame1(); }', '', [testFillHint]);
  runRed('"the ring that closes is never said"', text, 'fn fi_reward() -> bool { return fi_ban_t > 0', 'fn fi_reward() -> bool { return false', [testFillHint]);
  runRed('"no flame is news only near a fire"', text, 'else if (fi_fs != FS_NONE && fi_gfill == 0 && !nt_first_word() && !(', 'else if (false && !(', [testFillHint]);
  runRed('"the pot burns down beside the fire that could fill it"', text, 'if (fi_by != 0) { return; }', '', [testPotMoves]);
  runRed('"the top of the tower still talks of the stair"', text, 'if (abs(dx) <= 3 && abs(dz) <= 3 && y >= LL_BOWL - 1) {', 'if (y < 0) {', [testNightLine]);
  runRed('"a Great Cairn that answers has one smoke (shaders)"', text, 'fi_plume(i, ft_g[i] != 0);', 'fi_plume(i, ft_g[i] != 0 && ft_b[i] != 0);', [testTwin]);
  runRed('"a Great Cairn that answers has one smoke (processor)"', text, 'fi_spr(i, ft_g[i] != 0);', 'fi_spr(i, ft_g[i] != 0 && ft_b[i] != 0);', [testTwin]);
  runRed('"white smoke without a shaded side and a burning foot"', text, (t) => { const a = t.indexOf('sprite(r"""', t.indexOf('fn lf_load()')), b = t.indexOf('""", 53);', a); return a < 0 || b < 0 ? t : t.slice(0, a) + t.slice(a, b).replace(/[5ac]/g, '7') + t.slice(b); }, null, [testWhiteSeen]);
  runRed('"GPU smoke plume lit face drawn full width before shaded side"', text, 'color(c2); rect(xa + w - e, sy, e, h); if (twin) { rect(xa + w + max(2, w / 2) + w - e, sy, e, h); }\n        color(c1); rect(xa, sy, w - e, h); if (twin) { rect(xa + w + max(2, w / 2), sy, w - e, h); }', 'color(c1); rect(xa, sy, w, h); if (twin) { rect(xa + w + max(2, w / 2), sy, w, h); }\n        color(c2); rect(xa + w - e, sy, e, h); if (twin) { rect(xa + w + max(2, w / 2) + w - e, sy, e, h); }', [testWhiteSeen]);
  runRed('"64 sines for the ring in every picture"', text, 'let x: i64 = cx + fi_rgx[k]; let y: i64 = cy - fi_rgy[k];', 'let x: i64 = cx + ((r * isin(k * 128)) >> 14); let y: i64 = cy - ((r * icos(k * 128)) >> 14);', [testHudCost]);
  runRed('"the smokes chosen anew in every picture"', text, 'if (fi_sdirty == 0 && fi_tk >= fi_selt && fi_tk - fi_selt < 8) { return; }', '', [testDrawCost]);
  runRed('"the hash walked whole when a save is read"', text, 'fi_slot[s] = 0;\n    }\n    fi_n = 0;', 'fi_slot[s] = 0;\n    }\n    for (let mut s: i64 = 0; s < 16384; s += 1) { fi_slot[s] = 0; }\n    fi_n = 0;', [testBigLoad]);
}
function probe(text) {
  const g = world(text, 7);
  const home = bowlOf(g, 0, 0);
  foot(g, home); tk(g); catchHome(g); tk(g, 520);
  stand(g, home.x + 2, home.y, home.z, 2048 * 16, 0);
  clock(g, 9000, 600, 0, 0); tk(g, 2); for (let k = 0; k < 3; k++) g.cmd(2, g._x, g._y, g._z, g._yaw, g._pitch);
  for (const D of [30, 100, 200, 300]) for (const [id, w, h, fl] of [[53, 3072, 15360, 4], [1, 3072, 15360, 4], [53, 3072, 15360, 0], [53, 12288, 15360, 4], [2, 1500, 3400, 6]]) {
    const r = g.cmd(38, home.x + 2, home.y - 10, home.z - D, id, w, h, fl);
    console.log('  D=' + D + ' sprite ' + id + ' ' + w + 'x' + h + ' flag ' + fl + ' -> pixels ' + r[0]);
  }
}
if (require.main === module) (process.env.TOUR_OUT ? mainTour() : main()).catch((e) => { console.error(e); process.exit(1); });

