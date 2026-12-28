#!/usr/bin/env node
// cairnlight_worlds_test.cjs <REPO> <module.js> [--quick]
// THE LONG LAND, package ll-worlds: many worlds, each with the land it was made with, and seeds of the player's choice (console/carts/cairnlight/long_worlds.ember).
// The game's own files are bundled in memory with a driver that reads the list of worlds (ops from 300 on); everything else is done with the buttons, from the title, on a host that keeps
// what a machine keeps (the two copies of each big-save slot, the console's regions in a store in memory). Sections:
//   seeds     the one fixed rule from a text to a number (pinned), case alike, digits alone, the ends of the range
//   worlds    three worlds made from the list, played and saved, switched, renamed, erased; the others byte for byte; after a restart all of it
//   keys      pad, D-pad alone (the stick's own buttons too) and the keyboard's keys reach every screen
//   grow      a test rule 2 in a scratch copy of the game: a world keeps its land until GROW; what was built stays
//   kills     the program is killed at many moments while worlds are made, saved, switched and erased: never a lost world, never a mixed one
//   old       the game as it was before this package, meeting a store of many worlds: it plays HOME on and never writes a slot it does not know
//   noroom    twelve worlds: the list says so before anything is made
// A control for each guard shows that the check would catch its loss. ASCII only. Prints "cairnlight_worlds_test: PASS".
'use strict';
const path = require('path');
const fs = require('fs');
const cp = require('child_process');
const L = require('./cairnlight_lib.cjs');
const RS = require(path.join(__dirname, '..', '..', 'web', 'console', 'region_store.js'));
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const QUICK = process.argv.includes('--quick');
const ONLY = (process.env.WORLDS_ONLY || '').split(',').filter(Boolean);
let M, fails = 0, checks = 0;
const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else if (process.env.VERBOSE) console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const want = (n) => ONLY.length === 0 || ONLY.includes(n);
const tick = () => new Promise((r) => setImmediate(r));
const CART = L.cartSource(REPO);
const K = {};
for (const m of CART.matchAll(/^const ([A-Z][A-Z0-9_]*): i64 = (-?\d+);/gm)) K[m[1]] = +m[2];
const mutate = (src, from, to) => { const n = src.split(from).length - 1; if (n !== 1) throw new Error('control: "' + from.slice(0, 60) + '" occurs ' + n + ' times'); return src.replace(from, to); };
const BTN = { A: 4, B: 5, START: 6, SELECT: 7, X: 8, Y: 9, L1: 10, R1: 11, LEFT: 0, RIGHT: 1, UP: 2, DOWN: 3 };
const bit = (b) => 1 << b;
const HOME_ID = 4000;

// ---- the cart with the driver's extra ops ----
const WT = `
fn wt_text(n: i64) { for (let mut k: i64 = 0; k < 12; k += 1) { g_wd_fb[k] = (load(52 + k) & 255) as u8; } }
fn wt_ops(op: i64) {
    if (op == 301) {                                  // the list: count, then for each world: id slot land seed ord day nlen slen, name bytes, seed text bytes
        tracen(g_wd_state); tracen(wd_count()); tracen(g_wd_cur);
        for (let mut i: i64 = 0; i < wd_count(); i += 1) {
            tracen(wd_id(i)); tracen(wd_slot(i)); tracen(wd_ver(i)); tracen(wd_seed(i)); tracen(wd_get(i, WF_ORD)); tracen(wd_get(i, WF_DAY)); tracen(wd_get(i, WF_NLEN)); tracen(wd_get(i, WF_SLEN));
            for (let mut k: i64 = 0; k < 12; k += 1) { tracen(g_wd_img[64 + i * 64 + 36 + k] as i64); }
            for (let mut k: i64 = 0; k < 12; k += 1) { tracen(g_wd_img[64 + i * 64 + 48 + k] as i64); }
        }
    }
    if (op == 302) { wt_text(0); tracen(wd_word_number(g_wd_fb[0..load(51)])); }
    if (op == 303) { tracen(g_wd_ui); tracen(g_wd_row); tracen(g_wd_nr); tracen(g_wd_ns); tracen(g_wd_ntl); tracen(g_wd_nv); tracen(g_wd_fl); tracen(wd_room() ? 1 : 0); tracen(g_wd_dirty); }
    if (op == 304) { tracen(g_ll_seed); tracen(wd_world_ver()); tracen(wd_world_id()); tracen(wd_world_slot()); tracen(vox_ready()); tracen(g_have_save); tracen(g_px >> 8); tracen(g_pz >> 8); }
    if (op == 305) { tracen(vox_get(load(51), load(52), load(53))); }
    if (op == 306) { tracen(wd_ver(load(51))); }
    if (op == 307) { let mut h: i64 = 7; for (let mut x: i64 = load(51); x < load(51) + 16; x += 1) { for (let mut z: i64 = load(52); z < load(52) + 16; z += 1) { for (let mut y: i64 = 20; y < 68; y += 1) { h = (h * 31 + vox_get(x, y, z) + 1) & 0x3fffffff; } } } tracen(h); }
    if (op == 308) { wt_init(); }
    if (op == 309) { wt_walk(); }
    if (op == 311) { wt_text(0); g_wd_ntl = load(51); for (let mut k: i64 = 0; k < 12; k += 1) { g_wd_nt[k] = g_wd_fb[k]; } g_wd_ns = wd_word_number(g_wd_fb[0..load(51)]); tracen(g_wd_ns); }
}
global g_wt_q: i64[4096];
global g_wt_y: i64[4096];
global g_wt_s: u8[4096];
global g_wt_a: i64 = 0;
global g_wt_b: i64 = 0;
global g_wt_x0: i64 = 0;
global g_wt_z0: i64 = 0;
global g_wt_tx: i64 = 0;
global g_wt_tz: i64 = 0;
global g_wt_found: i64 = 0;
fn wt_stand(x: i64, z: i64, yh: i64) -> i64 {          // the cell to stand in on the column near the height yh, or 0: air, air above it, dry ground that is not leaves under it
    for (let mut y: i64 = yh + 2; y >= yh - 2; y -= 1) {
        let a: i64 = vox_get(x, y, z); let b: i64 = vox_get(x, y + 1, z); let g: i64 = vox_get(x, y - 1, z);
        if (a == 0 && b == 0 && g > 0 && !is_water(g) && g != B_LEAF && g != B_RLEAF && g != B_WOOD) { return y; }
    }
    return 0;
}
fn wt_init() {
    for (let mut i: i64 = 0; i < 4096; i += 1) { g_wt_s[i] = 0; }
    let bx: i64 = g_px >> 8; let by: i64 = g_py >> 8; let bz: i64 = g_pz >> 8;
    fire_bowl(0, 0);
    g_wt_tx = g_fb_x; g_wt_tz = g_fb_z - 3;
    g_wt_x0 = bx - 32; g_wt_z0 = bz - 32; g_wt_a = 0; g_wt_b = 1; g_wt_found = 0;
    g_wt_q[0] = 32 * 64 + 32; g_wt_s[32 * 64 + 32] = 1; g_wt_y[32 * 64 + 32] = by;
    tracen(wt_stand(bx, bz, by) == by ? 1 : 0); tracen(g_wt_tx); tracen(g_wt_tz); tracen(bx); tracen(by); tracen(bz);
}
fn wt_walk() {                                           // up to 120 cells a tick: the cells one can walk to from where one stands (a step up or down of one, no water, no leaves)
    let mut n: i64 = 0;
    while (g_wt_a < g_wt_b && n < 120) {
        let c: i64 = g_wt_q[g_wt_a]; g_wt_a += 1; n += 1;
        let cx: i64 = c / 64; let cz: i64 = c % 64; let y: i64 = g_wt_y[c];
        if (abs(g_wt_x0 + cx - g_wt_tx) <= 2 && abs(g_wt_z0 + cz - g_wt_tz) <= 2) { g_wt_found = 1; }
        for (let mut d: i64 = 0; d < 4; d += 1) {
            let nx: i64 = cx + (d == 0 ? 1 : (d == 1 ? 0 - 1 : 0)); let nz: i64 = cz + (d == 2 ? 1 : (d == 3 ? 0 - 1 : 0));
            if (nx < 0 || nz < 0 || nx >= 64 || nz >= 64 || g_wt_s[nx * 64 + nz] != 0) { continue; }
            let ny: i64 = wt_stand(g_wt_x0 + nx, g_wt_z0 + nz, y);
            if (ny == 0 || ny > y + 1 || ny < y - 3) { continue; }
            g_wt_s[nx * 64 + nz] = 1; g_wt_y[nx * 64 + nz] = ny; g_wt_q[g_wt_b] = nx * 64 + nz; g_wt_b += 1;
        }
    }
    tracen(g_wt_a < g_wt_b ? 0 : 1); tracen(g_wt_found); tracen(g_wt_b);
}
`;
// the picture behind the title and the list (the turning world) is the dearest thing a tick of those screens does on the interpreter; the test has no use for it
function flat(src) {
  let out = src;
  if (out.includes('fn wd_back() { title_view(); }')) out = mutate(out, 'fn wd_back() { title_view(); }', 'fn wd_back() { cls(1); }');
  if (out.includes('fn draw_title() {\n    title_view();')) out = mutate(out, 'fn draw_title() {\n    title_view();', 'fn draw_title() {\n    cls(1);');
  return out;
}
function instrumentWorlds(src) {
  let out = L.instrument(flat(src), 3);
  out = mutate(out, '    cl_inner();\n    cl_check();', '    wt_ops(op);\n    cl_inner();\n    cl_check();');
  return out + WT;
}
// a scratch copy of the game with a land rule 2: the cells (x0, 63, z0) of a piece made with rule 2 hold a block that rule 1 never puts there
function withRule2(src) {
  let out = mutate(src, 'const LL_NEWEST: i64 = 1;', 'const LL_NEWEST: i64 = 2;');
  out = mutate(out, '@land\nfn ll_land(x0: i64, z0: i64) {', '@land(2)\nfn ll_land(x0: i64, z0: i64, rule: i64) {');
  out = mutate(out, '    ll_places(x0, z0);\n}\n', '    ll_places(x0, z0);\n    if (rule >= 2) { vox_set(x0, 63, z0, ' + K.B_SLATE + '); }\n}\n');
  out = mutate(out, '@far\nfn ll_far(x: i64, z: i64) -> i64 {', '@far(2)\nfn ll_far(x: i64, z: i64, rule: i64) -> i64 {');
  return out;
}

// ---- the host ----
class Mem {
  constructor() { this.m = new Map(); }
  async get(k) { await tick(); return { ok: true, v: this.m.has(k) ? this.m.get(k) : undefined }; }
  async put(k, v) { await tick(); if (this.dead) return 0; this.m.set(k, v); return 0; }
  async keys(p) { await tick(); return [...this.m.keys()].filter((k) => k.startsWith(p)); }
  async del(k) { await tick(); if (this.dead) return true; this.m.delete(k); return true; }
}
class Host {
  constructor() { this.be = new Mem(); this.bs = new L.BlobStore(); this.drv = null; this.settings = null; }
  regionsOf(id) { return [...this.be.m.keys()].filter((k) => k.startsWith('h:reg:' + id + ':')).length; }
  regionBytes(id) { return Buffer.concat([...this.be.m.keys()].filter((k) => k.startsWith('h:reg:' + id + ':')).sort().map((k) => { const v = this.be.m.get(k); return Buffer.from(v.bytes || []); })); }
  regionKeys() { return [...this.be.m.keys()].filter((k) => /:reg:/.test(k)); }
}
async function boot(host, src, o) {
  if (host.drv) host.drv.unbind();
  const s = new L.Sess(M);
  if (host.slotDelay) s.slotDelay = host.slotDelay;
  s.host = host;
  s.start(instrumentWorlds(src || CART), (o && o.seed) || 42, host.bs);
  host.drv = new RS.RegionDriver(M, new RS.RegionStore(host.be, 'h:')); host.drv.bind();
  if (host.settings) for (const [i, v] of Object.entries(host.settings)) s.setSlot(+i, v);
  return s;
}
const KILLED = { killed: true };
let QUIET = false, KILL_WAS = false;
let KILL_IN = null;                              // ticks left until the process is killed (null: never)
const tk = async (s, mask, lx, ly) => { if (KILL_IN !== null && --KILL_IN < 0) { KILL_IN = null; throw KILLED; } const st = s.tick(mask || 0, lx, ly); if (s.host.drv) s.host.drv.poll(); await tick(); return st; };
const run = async (s, n, mask) => { let st; for (let i = 0; i < n; i++) st = await tk(s, mask); return st; };
const cmd = async (s, ...a) => { s.cmd(...a); return tk(s, 0); };
let LOOP = 0;
const guard = () => { if (++LOOP > 3000) throw new Error('a loop of the test does not end'); };
const dbg = (...a) => { if (process.env.WORLDS_DEBUG) console.log('  . ' + a.join(' ')); };
let DIRMAP = 'pad';                              // pad: buttons 0 to 3; dpad: the physical D-pad alone (14 to 17)
const press = async (s, b, hold) => {
  guard();
  if (b < 4 && DIRMAP === 'dpad') await tk(s, bit(b + 14));
  else await tk(s, bit(b));
  return run(s, hold || 3, 0);
};
async function untilMode(s, mode, max) { let st = await tk(s, 0), n = 0; while (st.mode !== mode && n < (max || 4000)) { st = await tk(s, 0); n++; } s.loadTicks = n; return st; }
async function flush(s) {
  const d = s.host.drv; if (!d) return true;
  d.flush(); await tick();
  for (let i = 0; i < 900; i++) { if (d.idle() && !M._ec_reg_busy()) { await run(s, 6, 0); return true; } await tk(s, 0); }
  return false;
}
const word = (b) => String.fromCharCode(...b.filter((c) => c > 0));
async function worlds(s) {                       // the list as the game holds it
  s.cmd(301); const e = (await tk(s, 0)).extra;
  const o = { state: e[0], n: e[1], cur: e[2], w: [] };
  for (let i = 0; i < o.n; i++) {
    const b = 3 + i * 32;
    o.w.push({ id: e[b], slot: e[b + 1], ver: e[b + 2], seed: e[b + 3], ord: e[b + 4], day: e[b + 5], name: word(e.slice(b + 8, b + 8 + e[b + 6])), stext: word(e.slice(b + 20, b + 20 + e[b + 7])) });
  }
  return o;
}
const ui = async (s) => { s.cmd(303); const e = (await tk(s, 0)).extra; return { ui: e[0], row: e[1], nr: e[2], ns: e[3], ntl: e[4], nv: e[5], fl: e[6], room: e[7] === 1, dirty: e[8] }; };
const cur = async (s) => { s.cmd(304); const e = (await tk(s, 0)).extra; return { seed: e[0], ver: e[1], id: e[2], slot: e[3], ready: e[4], have: e[5], bx: e[6], bz: e[7] }; };
const typed = async (s, t) => { for (let k = 0; k < 12; k++) s.setSlot(52 + k, k < t.length ? t.charCodeAt(k) : 0); s.cmd(311, t.length); return (await tk(s, 0)).extra[0]; };
const wordNumber = async (s, t) => { for (let k = 0; k < 12; k++) s.setSlot(52 + k, k < t.length ? t.charCodeAt(k) : 0); s.cmd(302, t.length); const e = (await tk(s, 0)).extra; return e[0]; };
const blockOf = (host, slot) => { const b = host.bs.best(slot); return b ? Buffer.from(b.bytes) : null; };
async function clearField(s) { const u = await ui(s); for (let i = 0; i < u.fl; i++) await press(s, BTN.B, 2); }      // B deletes the last letter (on an empty field it leaves the field)
// the keys that go to a cell of the letter field and back
const GRID = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789';
async function typeText(s, text, from) {
  let cell = from || 0;
  for (const ch of text) {
    const c = GRID.indexOf(ch.toUpperCase());
    const ra = Math.floor(cell / 10), ca = cell % 10, rb = Math.floor(c / 10), cb = c % 10;
    const dr = (rb - ra + 4) % 4, dc = (cb - ca + 10) % 10;
    for (let i = 0; i < (dr <= 2 ? dr : 4 - dr); i++) await press(s, dr <= 2 ? BTN.DOWN : BTN.UP, 2);
    for (let i = 0; i < (dc <= 5 ? dc : 10 - dc); i++) await press(s, dc <= 5 ? BTN.RIGHT : BTN.LEFT, 2);
    await press(s, BTN.A, 2);
    cell = c;
  }
  return cell;
}
// from the title to the list, and the other way
async function openList(s, key) { await press(s, key === undefined ? BTN.DOWN : key, 3); await run(s, 4, 0); dbg('list opened', JSON.stringify(await ui(s))); }
async function toTitle(s) { const st = await untilMode(s, 1, 4000); await run(s, 5, 0); return st; }
// the first world the game makes by itself: HOME. From the title the player presses A: play
async function newWorld(s, o) {              // the list is open: NEW WORLD, optionally a name, a seed text or number, a land; START. Returns when play has begun
  const w = await worlds(s);
  // the cursor is on the world last played: go to the NEW WORLD row (one past the last)
  const u0 = await ui(s); dbg('newWorld: ui', JSON.stringify(u0), 'n', w.n);
  for (let r = u0.row; r < w.n; r++) await press(s, BTN.DOWN, 3);
  await press(s, BTN.A, 4); await run(s, 6, 0);
  let u = await ui(s);
  if (u.ui !== 2) throw new Error('NEW WORLD did not open the page: ui ' + u.ui);
  if (o && o.name !== undefined) {
    while (u.nr !== 0) { await press(s, BTN.UP, 3); u = await ui(s); }
    await press(s, BTN.A, 4); await run(s, 6, 0);
    await clearField(s);
    await typeText(s, o.name); await press(s, BTN.START, 4); await run(s, 6, 0);
  }
  if (o && o.seed !== undefined) {
    u = await ui(s);
    while (u.nr !== 1) { await press(s, u.nr > 1 ? BTN.UP : BTN.DOWN, 3); u = await ui(s); }
    await press(s, BTN.A, 4); await run(s, 6, 0);
    await typeText(s, o.seed); await press(s, BTN.START, 4); await run(s, 6, 0);
  }
  if (o && o.land !== undefined) {
    u = await ui(s);
    while (u.nr !== 2) { await press(s, u.nr > 2 ? BTN.UP : BTN.DOWN, 3); u = await ui(s); }
    for (let i = 0; i < 3; i++) await press(s, o.land < u.nv ? BTN.LEFT : BTN.RIGHT, 3);
  }
  u = await ui(s);
  for (let g = 0; u.nr !== 3 && g < 6; g++) { await press(s, BTN.DOWN, 3); u = await ui(s); }
  if (u.nr !== 3) throw new Error('the page of the new world is not where it should be: ' + JSON.stringify(u));
  await press(s, BTN.A, 4);
  const st = await untilMode(s, 2, 4000);
  await run(s, 20, 0);
  return st;
}
const leaveToTitle = async (s) => { await cmd(s, 17); await flush(s); await press(s, BTN.START, 3); await run(s, 3, 0); await press(s, BTN.B, 3); await run(s, 4, 0); };
// play a little in the world in play: dig a block somewhere near and save (a change in the regions, a block in the world's slot)
async function touch(s, dx) {
  const c = await cur(s);
  await cmd(s, 16, c.bx + dx, 40, c.bz + 3, K.B_SLATE);
  await run(s, 10, 0);
  await cmd(s, 17); await run(s, 20, 0); await flush(s);
}

// ================================================================ seeds
const PINS = [['LANTERN', 901145679], ['lantern', 901145679], ['Lantern', 901145679], ['MOSS', 537708435], ['A', 67892940], ['ZZZZZZZZZZZZ', 869497701], ['007', 583742990], ['1234567890', 554231876],
  ['0', 0], ['1', 1], ['999999999', 999999999], ['1000000000', 1058825284], ['a1', 466997319], ['ABC', 478424939], ['12AB', 391277705], ['EMBER', 280662500], ['0007', 787335120], ['00', 569209421],
  ['9', 9], ['10', 10], ['100', 100], ['LONG LAND', 1057601864], ['QUILL', 481281942], ['DUSK1', 41427483], ['42', 42], ['31415926', 31415926], ['2147483648', 651603412]];
async function seedsSection() {
  section('seeds');
  const host = new Host();
  const s = await boot(host);
  await run(s, 3, 0);
  let bad = [];
  for (const [t, n] of PINS) { const got = await wordNumber(s, t); if (got !== n) bad.push(t + ' ' + got + ' != ' + n); }
  check(bad.length === 0, 'the rule from a text to a number: ' + PINS.length + ' pinned texts (' + bad.slice(0, 3).join('; ') + ')');
  const all = PINS.map((p) => p[1]);
  check(all.every((n) => n >= 0 && n < 1073741824), 'every number is in the land\'s range, 0 to 2^30 - 1');
  check((await wordNumber(s, 'LANTERN')) === (await wordNumber(s, 'lAnTeRn')), 'upper and lower case are one word');
  check((await wordNumber(s, '7')) !== (await wordNumber(s, '07')) && (await wordNumber(s, '07')) !== (await wordNumber(s, '007')), 'a digit text with a zero in front is a word of its own, never silently the number');
  // two different digit texts are two different numbers (digits alone are the number): 100000 of them
  let clash = 0; const seen = new Map();
  for (const t of ['1', '12', '123', '1234', '12345', '123456', '1234567', '12345678', '123456789', '999999999', '0']) { const n = await wordNumber(s, t); if (n !== +t) clash++; seen.set(n, t); }
  check(clash === 0, 'digit texts of one to nine digits are their number');
  // the control: a rule that does not fold case would make "lantern" another land
  const sm = await boot(new Host(), mutate(CART, 'fn wd_upper(c: i64) -> i64 { return (c >= 97 && c <= 122) ? c - 32 : c; }', 'fn wd_upper(c: i64) -> i64 { return c; }'));
  await run(sm, 3, 0);
  control((await wordNumber(sm, 'lantern')) !== (await wordNumber(sm, 'LANTERN')), 'a rule that keeps case apart');
  host.drv.unbind();
}


// ================================================================ worlds
async function playWorld(s) { await press(s, BTN.A, 4); const st = await untilMode(s, 2, 4000); await run(s, 20, 0); return st; }
async function listPlay(s, i) {            // from the title: the list, row i, A, PLAY (the first choice), A
  await openList(s, BTN.DOWN);
  let u = await ui(s);
  while (u.row !== i) { await press(s, BTN.DOWN, 3); u = await ui(s); }
  await press(s, BTN.A, 4); await run(s, 6, 0);
  await press(s, BTN.A, 4);
  const st = await untilMode(s, 2, 4000); await run(s, 20, 0); return st;
}
async function listChoose(s, i, k) {        // the list, row i, A, then k presses of DOWN, A (rename 1, erase 2 when nothing can grow)
  await openList(s, BTN.DOWN);
  let u = await ui(s);
  while (u.row !== i) { await press(s, BTN.DOWN, 3); u = await ui(s); }
  await press(s, BTN.A, 4); await run(s, 6, 0);
  for (let j = 0; j < k; j++) await press(s, BTN.DOWN, 3);
  await press(s, BTN.A, 4); await run(s, 6, 0);
}
async function holdA(s, n) { for (let i = 0; i < n; i++) await tk(s, bit(BTN.A)); await run(s, 3, 0); }
async function worldsSection() {
  section('worlds');
  const host = new Host();
  let s = await boot(host);
  await toTitle(s);
  let w = await worlds(s);
  check(w.state === 1 && w.n === 1 && w.w[0].id === HOME_ID && w.w[0].slot === 3 && w.w[0].name === 'HOME' && w.w[0].ver === 1, 'a first start has one world, HOME: id 4000, slot 3, land 1 (' + JSON.stringify(w.w[0]) + ')');
  // one world, played before or not: one press goes on (A on the title plays)
  await playWorld(s);
  let c = await cur(s);
  check(c.id === HOME_ID && c.slot === 3 && c.ver === 1, 'one press of A plays the only world, HOME');
  const homeSeed = c.seed;
  await touch(s, 0);
  await leaveToTitle(s);
  const H1 = blockOf(host, 3);
  check(H1 && H1.length > 8192, 'HOME has a block in slot 3');
  // a world from the list: a seed typed as a word
  await openList(s);
  await newWorld(s, { name: 'ONE', seed: 'LANTERN' });
  c = await cur(s);
  check(c.id === 4001 && c.slot === 5 && c.seed === 901145679 && c.ver === 1, 'NEW WORLD with the seed LANTERN is world 4001 in slot 5 with the seed number 901145679 and land 1 (' + JSON.stringify(c) + ')');
  check(c.have === 0, 'a new world is begun, not read from a save');
  await touch(s, 0);
  await leaveToTitle(s);
  w = await worlds(s);
  check(w.n === 2 && w.w[1].name === 'ONE' && w.w[1].stext === 'LANTERN' && w.w[1].seed === 901145679 && w.cur === 1, 'the list holds HOME and ONE; the seed is kept as it was typed (' + JSON.stringify(w.w[1]) + ')');
  check(Buffer.compare(blockOf(host, 3), H1) === 0, 'HOME\'s block is byte for byte the same after another world was made and saved');
  const B1 = blockOf(host, 5);
  // a second, with a number
  await openList(s);
  await newWorld(s, { name: 'TWO', seed: '42' });
  c = await cur(s);
  check(c.id === 4002 && c.slot === 6 && c.seed === 42, 'a seed of digits is that number: world 4002, slot 6, seed 42');
  await touch(s, 5);
  await leaveToTitle(s);
  const B2 = blockOf(host, 6);
  check(Buffer.compare(blockOf(host, 3), H1) === 0 && Buffer.compare(blockOf(host, 5), B1) === 0, 'the blocks of HOME and ONE are unchanged by TWO');
  const R1 = host.regionBytes(4001), R0 = host.regionBytes(HOME_ID);
  check(host.regionsOf(4001) > 0 && host.regionsOf(4002) > 0 && host.regionsOf(HOME_ID) > 0, 'each world has regions of its own (' + host.regionsOf(HOME_ID) + ', ' + host.regionsOf(4001) + ', ' + host.regionsOf(4002) + ')');
  // switch to HOME from the list: its land, its seed, its block
  await listPlay(s, 0);
  c = await cur(s);
  check(c.id === HOME_ID && c.seed === homeSeed && c.have === 1, 'PLAY on HOME in the list: HOME again, its seed, its saved game read');
  s.cmd(305, c.bx, 40, c.bz + 3); check((await tk(s, 0)).extra[0] === K.B_SLATE, 'HOME\'s block the player placed is still there');
  await touch(s, 7);
  await leaveToTitle(s);
  check(Buffer.compare(blockOf(host, 5), B1) === 0 && Buffer.compare(blockOf(host, 6), B2) === 0, 'saving HOME leaves the blocks of the other worlds byte for byte');
  check(Buffer.compare(host.regionBytes(4001), R1) === 0, 'and the regions of ONE');
  const H2 = blockOf(host, 3);
  // rename ONE: the list, row 1, RENAME
  await listChoose(s, 1, 1);
  await clearField(s);
  await typeText(s, 'FIRST'); await press(s, BTN.START, 4); await run(s, 6, 0);
  w = await worlds(s);
  check(w.w[1].name === 'FIRST' && w.w[1].id === 4001 && w.w[1].seed === 901145679, 'RENAME: the name changes, the id and the seed do not');
  check(Buffer.compare(blockOf(host, 3), H2) === 0 && Buffer.compare(blockOf(host, 5), B1) === 0, 'a rename touches no block');
  await press(s, BTN.B, 3); await run(s, 3, 0);
  // the title after leaving the list: B on the list goes back to the title
  check((await tk(s, 0)).mode === 1, 'B on the list goes back to the title');
  // erase TWO: asked twice, the second with a hold
  await listChoose(s, 2, 2);
  let u = await ui(s);
  check(u.ui === 5, 'ERASE asks first (' + u.ui + ')');
  await press(s, BTN.A, 4); await run(s, 4, 0);
  u = await ui(s);
  check(u.ui === 6, 'ERASE asks a second time, with the hold of A (' + u.ui + ')');
  await holdA(s, 40);
  check((await worlds(s)).n === 3, 'a hold that is let go early erases nothing');
  await press(s, BTN.A, 4); await run(s, 4, 0);        // the hold begins again only after the button was let go
  await holdA(s, 100); await run(s, 10, 0);
  w = await worlds(s);
  check(w.n === 2 && w.w.every((x) => x.id !== 4002), 'a held A erases TWO: the list holds two worlds');
  await flush(s);
  check(host.regionsOf(4002) === 0, 'the regions of the erased world are gone');
  const b6 = blockOf(host, 6);
  check(!b6 || b6.length === 0, 'the block of the erased world is emptied');
  check(Buffer.compare(blockOf(host, 3), H2) === 0 && Buffer.compare(blockOf(host, 5), B1) === 0 && Buffer.compare(host.regionBytes(4001), R1) === 0, 'the other worlds are byte for byte as they were');
  // a kill here and a restart: all of it is found
  host.drv.unbind();
  s = await boot(host);
  await toTitle(s);
  w = await worlds(s);
  check(w.n === 2 && w.w[0].name === 'HOME' && w.w[1].name === 'FIRST' && w.w[1].stext === 'LANTERN' && w.w[1].slot === 5, 'after a restart: HOME and FIRST, with the seed as typed (' + JSON.stringify(w.w.map((x) => x.name + '/' + x.stext)) + ')');
  c = await cur(s);
  check(c.id === HOME_ID, 'the world last played is the one on the title (HOME was played last)');
  // a new world after an erase: ids are never used twice, the slot is
  await openList(s);
  await newWorld(s, { name: 'THREE', seed: 'ABC' });
  c = await cur(s);
  check(c.id === 4003 && c.slot === 6 && c.seed === 478424939, 'a world made after an erase: a new id (4003), the free slot (6), the seed of the word ABC');
  check(c.have === 0, 'the slot of the erased world held no save for the new one');
  host.drv.unbind();
  return { host };
}


// ================================================================ grow: a world keeps its land until GROW (a test rule 2 in a scratch copy of the game)
const ready = () => M._ec_vox_info(9);
async function hopTo(s, x, z) {
  let n = 0;
  for (; n < 4000; n++) { s.cmd(120, x, 58, z, 0, 0); await tk(s, 0); s.cmd(19); await tk(s, 0); s.cmd(21, 600, 0); await tk(s, 0); if (n > 4 && ready() >= 64) break; }
  return n;
}
const marker = async (s, x, z) => { s.cmd(305, (x >> 4) << 4, 63, (z >> 4) << 4); return (await tk(s, 0)).extra[0]; };   // the cell a piece made with rule 2 holds a block in
async function growSection(src2, name, ctl) {
  const host = new Host();
  let s = await boot(host, src2);
  await toTitle(s);
  await playWorld(s);                                  // HOME: version 1, though the game's newest is 2
  let c = await cur(s);
  const R = {};
  R.homeVer = c.ver;
  await touch(s, 0);                                   // a change near home: the region is built in under rule 1
  const nearX = c.bx, nearZ = c.bz;
  R.nearOld = await marker(s, nearX, nearZ);
  await hopTo(s, 3000, 3000);
  R.farOld = await marker(s, 3000, 3000);              // land nobody has changed, a world of rule 1: no rule 2 in it
  await hopTo(s, nearX, nearZ);
  await leaveToTitle(s);
  // a world made now gets the newest, an older one can be chosen
  await openList(s);
  await newWorld(s, { name: 'NEWEST', seed: 'FIVE' });
  c = await cur(s); R.newVer = c.ver;
  await hopTo(s, 3000, 3000);
  R.farNew = await marker(s, 3000, 3000);
  await leaveToTitle(s);
  await openList(s);
  await newWorld(s, { name: 'OLDEST', seed: 'SIX', land: 1 });
  c = await cur(s); R.oldVer = c.ver;
  await hopTo(s, 3000, 3000);
  R.farOldChosen = await marker(s, 3000, 3000);
  await leaveToTitle(s);
  // GROW on HOME (row 0): RENAME is the second choice, GROW the third
  await listChoose(s, 0, 2);
  let u = await ui(s);
  R.growAsks = u.ui;
  await press(s, BTN.A, 4); await run(s, 6, 0);
  R.homeVerAfter = (await worlds(s)).w[0].ver;
  await press(s, BTN.B, 3); await run(s, 3, 0);
  await listPlay(s, 0);
  c = await cur(s); R.verPlaying = c.ver;
  R.nearGrown = await marker(s, nearX, nearZ);         // the region that was built in keeps rule 1
  s.cmd(305, nearX + 0, 40, nearZ + 3);
  R.builtStays = (await tk(s, 0)).extra[0];
  await hopTo(s, 3000, 3000);
  R.farGrown = await marker(s, 3000, 3000);            // land nobody changed takes rule 2
  await leaveToTitle(s);
  // GROW of the world on the title (the loaded one) makes it again under the newer rule: the old world 'OLDEST' (row 2)
  host.drv.unbind();
  return R;
}
async function growSections() {
  section('grow');
  const src2 = withRule2(CART);
  const R = await growSection(src2);
  check(R.homeVer === 1, 'the world of today is land 1 even when the game knows land 2');
  check(R.nearOld === 0 && R.farOld === 0, 'a world of land 1 has no rule 2 in land nobody has changed (' + R.nearOld + ' ' + R.farOld + ')');
  check(R.newVer === 2 && R.farNew === K.B_SLATE, 'a new world gets the newest land: land 2, and rule 2 in its far land (' + R.newVer + ' ' + R.farNew + ')');
  check(R.oldVer === 1 && R.farOldChosen === 0, 'an older land can be chosen for a new world: land 1, no rule 2 in it');
  check(R.growAsks === 4, 'GROW asks once (' + R.growAsks + ')');
  check(R.homeVerAfter === 2 && R.verPlaying === 2, 'after GROW the world is land 2');
  check(R.farGrown === K.B_SLATE, 'after GROW land nobody has changed takes rule 2');
  check(R.nearGrown === 0 && R.builtStays === K.B_SLATE, 'what was built stays: the changed region keeps rule 1 and its block (' + R.nearGrown + ' ' + R.builtStays + ')');
  // the control: a game that does not hold a world at its land (vox_land left out) shows rule 2 in the old world
  const Rc = await growSection(mutate(src2, '        vox_land(wd_world_ver());', '        vox_land(0);'));
  control(Rc.farOld === K.B_SLATE, 'a game that gives every world the newest land');
}


// ================================================================ kills
const idWord = (b) => b.length > 7672 ? (b[7668] | (b[7669] << 8) | (b[7670] << 16) | (b[7671] << 24)) >>> 0 : -1;
const seedWord = (b) => b.length > 7672 ? (b[7652] | (b[7653] << 8) | (b[7654] << 16) | (b[7655] << 24)) >>> 0 : -1;
function rng(seed) { let x = seed >>> 0 || 1; return () => { x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0; return x; }; }
async function killAct(s, host, kind, R, n) {           // one thing the player does, from the title
  const w = await worlds(s);
  if (kind === 0 && w.n < 12) { await openList(s); await newWorld(s, { name: 'K' + n, seed: String(n * 7919 + 13) }); await touch(s, 1); }
  else if (kind === 1) {
    const i = R() % w.n;
    const st = await listPlay(s, i);
    const c = await cur(s);
    KILL_IN = null;
    if (!QUIET) check(c.id === w.w[i].id && c.slot === w.w[i].slot && c.seed === w.w[i].seed, 'kills ' + n + ': PLAY on row ' + i + ' loads that world (' + JSON.stringify(c) + ' for ' + JSON.stringify(w.w[i]) + ')');
    await touch(s, 2);
  } else if (kind === 2 && w.n > 1) { const i = 1 + R() % (w.n - 1); await listChoose(s, i, 2); await press(s, BTN.A, 4); await run(s, 4, 0); KILL_IN = null; await holdA(s, 91); KILL_IN = 1 + R() % 30; await run(s, 60, 0); }       // the kill falls in the steps after the hold
  else if (kind === 3) { const i = R() % w.n; await listChoose(s, i, 1); await clearField(s); await typeText(s, 'R' + (n % 10)); await press(s, BTN.START, 4); await run(s, 6, 0); }
}
async function killsSection() {
  section('kills');
  const r = await killsRun(CART, QUICK ? 30 : 200, false);
  check(r.bad === 0, r.kinds.join('/') + ' actions (new, switch, erase, rename), ' + r.killed + ' of them killed in the middle, ' + r.N + ' restarts, ' + r.blocks + ' blocks read: no world lost, none twice, no block in another world\'s slot');
  check(r.killed >= r.N / 4, 'the kills did fall inside the actions (' + r.killed + ' of ' + r.N + ')');
  // the erase, killed while the host is still writing the directory (slot 4 is slow, the others quick): the world is listed with its block, or not listed. The control writes the leavings at once.
  const lost = async (src) => {
    const host = new Host(); let s = await boot(host, src); await toTitle(s);
    await playWorld(s); await touch(s, 0); await leaveToTitle(s);
    await openList(s); await newWorld(s, { name: 'ONE', seed: '5' }); await touch(s, 1); await leaveToTitle(s);
    host.slotDelay = (slot) => (slot === 4 ? 60 : 1);
    s.slotDelay = host.slotDelay;
    await listChoose(s, 1, 2); await press(s, BTN.A, 4); await run(s, 4, 0);
    let n2 = 2;
    for (let i = 0; i < 200 && n2 === 2; i++) { s.cmd(301); n2 = (await tk(s, bit(BTN.A))).extra[1]; }
    check(n2 === 1, 'the hold erased the world (the list holds ' + n2 + ')');
    await run(s, 15, 0);
    s.kill(true); host.be.dead = true; host.drv.unbind(); host.be.dead = false;
    s = await boot(host, src); await toTitle(s);
    const w = await worlds(s); const x = w.w.find((e) => e.id === 4001); const b = x ? blockOf(host, x.slot) : null;
    if (process.env.WORLDS_DEBUG) console.log('  . lost: ' + JSON.stringify(w.w.map((e) => e.id)) + ' block ' + (b ? b.length : null) + ' slot5 ' + (blockOf(host, 5) ? blockOf(host, 5).length : null));
    host.drv.unbind();
    return !!x && !(b && b.length > 7672);
  };
  check(!(await lost(CART)), 'an erase killed while the directory is still being written leaves the world listed with its block, or not listed');
  control(await lost(mutate(CART, 'g_wd_er = 1; g_wd_er_slot = sl; g_wd_er_id = id;', 'blob_save(g_wd_img[..], sl); vox_world_erase(id);')), 'an erase that empties the block without waiting for the directory');
}
async function killsRun(src, N, quiet) {
  let badTotal = 0; QUIET = quiet;
  const host = new Host(), R = rng(20261228);
  let prev = null, homeOk = 0, kinds = [0, 0, 0, 0], killed = 0, blocks = 0;
  host.slotDelay = (slot) => 1 + ((slot * 7 + host.salt) % 11) * (slot === 4 ? 6 : 1);        // the host writes the slots in no order of ours: each slot has its own time
  host.salt = 0;
  let s = await boot(host, src);
  await toTitle(s);
  const first = await worlds(s); prev = { ids: first.w.map((x) => x.id), blk: {} };
  for (let n = 1; n <= N; n++) {
    const kind = (n < 6 ? 0 : R() % 4);
    kinds[kind]++;
    host.salt = R() % 97;
    const budget = 1 + (R() % 700);
    KILL_IN = kind === 2 ? null : budget;
    KILL_WAS = false; try { await killAct(s, host, kind, R, n); } catch (e) { if (e !== KILLED) throw e; killed++; KILL_WAS = true; }
    KILL_IN = null;
    if (process.env.WORLDS_DEBUG && kind === 2) console.log('  . erase n=' + n + ' killed=' + (KILL_WAS) + ' queue=' + s.queue.map((q) => q.slot + ':' + q.bytes.length + ':' + q.left).join(','));
    s.kill(true); host.be.dead = true; host.drv.unbind(); host.be.dead = false;      // the process is gone: torn writes, nothing else
    s = await boot(host, src); await toTitle(s);
    const w = await worlds(s);
    const ids = w.w.map((x) => x.id);
    let bad = [];
    if (w.n < 1 || !ids.includes(HOME_ID)) bad.push('HOME is gone');
    if (new Set(ids).size !== ids.length) bad.push('an id twice');
    if (new Set(w.w.map((x) => x.slot)).size !== w.n) bad.push('a slot twice');
    for (const x of w.w) {
      const b = blockOf(host, x.slot);
      if (b && b.length > 7672) {
        blocks++;
        const bid = idWord(b);
        if (x.id === HOME_ID ? (bid !== 0 && bid !== HOME_ID) : (bid !== x.id || seedWord(b) !== x.seed)) bad.push('the block in slot ' + x.slot + ' is not the world ' + x.id + ' (names ' + bid + ')');
      }
      const was = prev.blk[x.id];
      if (was && (!b || b.length <= 7672)) bad.push('world ' + x.id + ' lost its block');
    }
    for (const id of prev.ids) if (!ids.includes(id) && !(kind === 2)) bad.push('world ' + id + ' is gone though nothing erased it (action ' + kind + ')');
    if (kind === 2 && prev.ids.length - ids.length > 1) bad.push('an erase took more than one world');
    if (kind === 0 && ids.length - prev.ids.length > 1) bad.push('a new world made two');
    if (bad.length) { badTotal++; if (!quiet) check(false, 'kills ' + n + ' (action ' + kind + ', killed at tick ' + budget + '): ' + bad.join('; ')); }
    prev = { ids, blk: {} };
    for (const x of w.w) { const b = blockOf(host, x.slot); if (b && b.length > 7672) prev.blk[x.id] = 1; }
  }
  host.drv.unbind();
  return { kinds, killed, N, blocks, bad: badTotal };
}


// ================================================================ old: saves of every version since 27 Dec (fixtures made once by the game of that day: --make-old DIR)
const zlib = require('zlib');
const OLDVER = [['w1', '', 'wave one'], ['w2', '38d899ef', 'wave two (the boat, the kegs and the villages joined)'], ['water', '653833d2', 'the running water'], ['glass', '87f9bf20', 'the glass (the game just before the worlds)']];
const FXDIR = __dirname;
const fxFile = (tag) => path.join(FXDIR, 'cairnlight_long_save_' + tag + '.json');
const MARK = { x: 7, y: 41, z: -9 };                  // a changed cell, far from the start, written by the old game (relative to where one stands)
async function makeOld(dir) {
  for (const [tag, commit, what] of OLDVER) {
    const src = cp.execFileSync('git', ['show', commit + ':console/carts/cairnlight.ember'], { cwd: REPO, maxBuffer: 1 << 26 }).toString();
    const host = new Host();
    const s = new L.Sess(M); s.host = host;
    s.start(L.instrument(src, 3), 42, host.bs);
    host.drv = new RS.RegionDriver(M, new RS.RegionStore(host.be, 'h:')); host.drv.bind();
    await untilMode(s, 1, 4000); await run(s, 5, 0);
    await press(s, BTN.A, 4); await untilMode(s, 2, 6000); await run(s, 30, 0);
    const st0 = await tk(s, 0);
    const px = st0.px, pz = st0.pz;
    const cx = (px >> 8) - 16 + MARK.x, cz = (pz >> 8) - 16 + MARK.z;
    s.cmd(16, cx, MARK.y, cz, 16); await tk(s, 0); await run(s, 10, 0);
    s.cmd(17); await run(s, 20, 0); await flush(s);
    s.cmd(17); await run(s, 20, 0); await flush(s);
    const best = host.bs.best(3); if (!best) throw new Error(tag + ': no block was saved');
    const regs = [];
    for (const [k, v] of host.be.m) regs.push([k, v && v.bytes ? Object.assign({}, v, { bytes: Buffer.from(v.bytes).toString('base64') }) : v]);
    const f = { what: 'a world of THE LONG LAND saved by the game of ' + what + ' (' + commit + '), made by cairnlight_worlds_test.cjs --make-old: the block of slot 3, the regions, and what was in it', cell: { x: cx, y: MARK.y, z: cz, v: 16 }, px, pz, bytes: best.bytes.length,
      block: { counter: best.counter, gz: zlib.gzipSync(Buffer.from(best.bytes)).toString('base64') }, regions: zlib.gzipSync(Buffer.from(JSON.stringify(regs))).toString('base64') };
    fs.writeFileSync(path.join(dir, 'cairnlight_long_save_' + tag + '.json'), JSON.stringify(f) + '\n');
    console.log('made ' + tag + ' from ' + commit + ': block ' + best.bytes.length + ' bytes, ' + regs.length + ' region records, cell ' + cx + ',' + MARK.y + ',' + cz);
    host.drv.unbind();
  }
}
const hostOf = (f, slot) => {
  const host = new Host(); host.bs.write(slot === undefined ? 3 : slot, f.block.counter, new Uint8Array(zlib.gunzipSync(Buffer.from(f.block.gz, 'base64'))), false);
  for (const [k, v] of JSON.parse(zlib.gunzipSync(Buffer.from(f.regions, 'base64')).toString())) host.be.m.set(k, v && v.bytes ? Object.assign({}, v, { bytes: new Uint8Array(Buffer.from(v.bytes, 'base64')) }) : v);
  return host;
};
async function oldSection() {
  section('old');
  for (const tag of OLDVER.map((o) => o[0])) {
    if (!fs.existsSync(fxFile(tag))) { check(false, 'the fixture of ' + tag + ' is missing (' + fxFile(tag) + ')'); continue; }
    const f = JSON.parse(fs.readFileSync(fxFile(tag), 'utf8'));
    const host = hostOf(f);
    const hb = Buffer.from(blockOf(host, 3));
    let s = await boot(host); await toTitle(s);
    let w = await worlds(s);
    check(w.n === 1 && w.w[0].id === HOME_ID && w.w[0].slot === 3 && w.w[0].name === 'HOME' && w.w[0].ver === 1, tag + ': the save of that day is one world, HOME, land 1 (nothing was copied)');
    check(blockOf(host, 4) === null && blockOf(host, 5) === null, tag + ': the title wrote no slot beyond HOME\'s');
    await playWorld(s);
    let c = await cur(s);
    check(c.id === HOME_ID && c.ver === 1 && c.have === 1, tag + ': one press of A reads it (' + JSON.stringify(c) + ')');
    if (f.cell) { s.cmd(305, f.cell.x, f.cell.y, f.cell.z); check((await tk(s, 0)).extra[0] === f.cell.v, tag + ': the block its player changed is there'); }
    if (f.cell) check(Math.abs(c.bx - (f.px >> 8)) <= 2 && Math.abs(c.bz - (f.pz >> 8)) <= 2, tag + ': one stands where one stood');
    else check(Math.abs(c.bx - f.world.state.px / 256) <= 3 && Math.abs(c.bz - f.world.state.pz / 256) <= 3, tag + ': one stands where one stood');
    await touch(s, 3); await leaveToTitle(s);
    const nb = blockOf(host, 3);
    check(nb.length > 8192 && Buffer.compare(nb, hb) !== 0, tag + ': the first save of this game replaces the block');
    // once more: restart and read what this game saved
    s = await boot(host); await toTitle(s); await playWorld(s);
    c = await cur(s);
    if (f.cell) s.cmd(305, f.cell.x, f.cell.y, f.cell.z);
    check(c.have === 1 && c.id === HOME_ID && (!f.cell || (await tk(s, 0)).extra[0] === f.cell.v), tag + ': read again after the new game saved it');
    host.drv.unbind();
  }
  {   // the control: a game that keeps HOME somewhere else than slot 3 would lose every save of the days before
    const f = JSON.parse(fs.readFileSync(fxFile('glass'), 'utf8')), host = hostOf(f);
    const s = await boot(host, mutate(CART, 'const WD_HOME_SLOT: i64 = 3;', 'const WD_HOME_SLOT: i64 = 5;')); await toTitle(s); await playWorld(s);
    control((await cur(s)).have === 0, 'a game that moves HOME out of slot 3 starts it empty');
    host.drv.unbind();
  }
  // the game as it was, meeting a store of many worlds: it plays HOME and never touches a slot above 3
  await oldProgram();
}
async function oldProgram() {
  const host = new Host(); let s = await boot(host); await toTitle(s);
  await playWorld(s); await touch(s, 0); await leaveToTitle(s);
  await openList(s); await newWorld(s, { name: 'TWO', seed: 'LANTERN' }); await touch(s, 1); await leaveToTitle(s);
  host.drv.unbind();
  const snap = []; for (let i = 3; i < 16; i++) { const b = blockOf(host, i); snap.push(b ? b.toString('base64') : null); }
  const dirBefore = blockOf(host, 4), homeBefore = blockOf(host, 3);
  check(dirBefore && dirBefore.length === 832, 'two worlds: the directory is in slot 4');
  const old = cp.execFileSync('git', ['show', '87f9bf20:console/carts/cairnlight.ember'], { cwd: REPO, maxBuffer: 1 << 26 }).toString();
  const writes = [];
  const s2 = new L.Sess(M); s2.host = host;
  s2.start(L.instrument(old, 3), 42, host.bs);
  host.drv = new RS.RegionDriver(M, new RS.RegionStore(host.be, 'h:')); host.drv.bind();
  await untilMode(s2, 1, 4000); await run(s2, 5, 0);
  await press(s2, BTN.A, 4); await untilMode(s2, 2, 6000); await run(s2, 30, 0);
  s2.cmd(16, 3, 40, 3, 16); await tk(s2, 0); await run(s2, 10, 0);
  s2.cmd(17); await run(s2, 20, 0); await flush(s2);
  const st = await tk(s2, 0);
  check(st.mode === 2 && st.havesave === 1, 'the game from before the worlds plays HOME from a store of many worlds (it reads slot 3 as it always did)');
  let same = true; for (let i = 4; i < 16; i++) { const b = blockOf(host, i); if ((b ? b.toString('base64') : null) !== snap[i - 3]) same = false; }
  check(same, 'and writes no slot beyond HOME\'s: the directory and the other worlds\' blocks are byte for byte as they were');
  check(Buffer.compare(blockOf(host, 3), homeBefore) !== 0 && blockOf(host, 3).length > 8192, 'it saves HOME in slot 3 as before');
  host.drv.unbind();
  // the new game reads on: the directory and the worlds are all there
  const s3 = await boot(host); await toTitle(s3);
  const w = await worlds(s3);
  check(w.n === 2 && w.w[1].name === 'TWO' && w.w[1].stext === 'LANTERN', 'the game with worlds, back again: both worlds are there');
  host.drv.unbind();
}


// ================================================================ keys: the buttons 0 to 3 (pad, left stick and keyboard as the host maps them; the touch screen's on-screen pad) and the physical D-pad alone (14 to 17) reach every screen
async function oneFlow(how) {
  DIRMAP = how;
  const host = new Host(); let s = await boot(host); await toTitle(s);
  await playWorld(s); await touch(s, 0); await leaveToTitle(s);
  const r = {};
  await openList(s);                                   // the title opens the list with a direction
  r.list = (await tk(s, 0)).mode;
  await newWorld(s, { name: 'KEY', seed: 'ab' });
  const c = await cur(s); r.id = c.id; r.seed = c.seed;
  await touch(s, 0); await leaveToTitle(s);
  await listChoose(s, 1, 1); await clearField(s); await typeText(s, 'X'); await press(s, BTN.START, 4); await run(s, 6, 0);
  r.name = (await worlds(s)).w[1].name;
  await press(s, BTN.B, 3); await run(s, 3, 0);
  await listChoose(s, 1, 2); await press(s, BTN.A, 4); await run(s, 4, 0); await holdA(s, 100); await run(s, 10, 0);
  r.left = (await worlds(s)).n;
  host.drv.unbind(); DIRMAP = 'pad';
  return r;
}
async function keysSection() {
  section('keys');
  const want = await wordNumber(await boot(new Host()), 'ab');
  for (const how of ['pad', 'dpad']) {          // the left stick and the keyboard reach the cart as buttons 0 to 3 (the host maps them), so the pad flow is theirs too
    const r = await oneFlow(how);
    check(r.list === 9 && r.id === 4001 && r.seed === want && r.name === 'X' && r.left === 1, how + ': title to the list, a new world with a typed seed, a rename, an erase asked twice (' + JSON.stringify(r) + ')');
  }
  // the control: a title that does not open the list with a D-pad alone
  const c = await (async () => { DIRMAP = 'dpad'; const h = new Host(); const s = await boot(h, mutate(CART, 'btnp(16) || btnp(17)))', 'false))')); await toTitle(s); await playWorld(s); await touch(s, 0); await leaveToTitle(s);
    await press(s, BTN.DOWN, 3); const m = (await tk(s, 0)).mode; DIRMAP = 'pad'; h.drv.unbind(); return m; })();
  control(c !== 9, 'a title that ignores the D-pad alone');
}


// ================================================================ starts: 20 seeds pinned as land (block hashes), and 200 typed seeds each with a way from the first step to the first fire
const SEEDS20 = ['0', '1', '42', '7', '1000', '999999999', '1000000000', '2147483648', 'LANTERN', 'MOSS', 'A', 'ZZZZZZZZZZZZ', 'EMBER', 'QUILL', 'DUSK1', '12AB', 'a1', 'LONG LAND', 'ABC', '0007'];
const SEEDPINS = path.join(__dirname, 'cairnlight_world_seed_pins.json');
async function startOf(src, text, land) {            // a new world from the list with a seed text; the page's START
  const host = new Host(); const s = await boot(host, src); await toTitle(s);
  await openList(s); await press(s, BTN.DOWN, 3); await press(s, BTN.A, 4); await run(s, 6, 0);
  const n = await typed(s, text);
  const u = await ui(s); if (u.ui !== 2 || u.nr !== 3) throw new Error('the page of the new world: ' + JSON.stringify(u));
  await press(s, BTN.A, 4); await untilMode(s, 2, 4000); await run(s, 20, 0);
  return { s, host, n };
}
async function hashAt(s, x, z) { s.cmd(307, x, z); return (await tk(s, 0)).extra[0]; }
async function startsSection() {
  section('starts');
  const update = process.argv.includes('--update-pins');
  const pins = fs.existsSync(SEEDPINS) && !update ? JSON.parse(fs.readFileSync(SEEDPINS, 'utf8')) : {};
  const got = {}; let bad = [];
  for (const t of SEEDS20) {
    const { s, host, n } = await startOf(CART, t);
    const c = await cur(s);
    if (c.seed !== n || c.ver !== 1) bad.push(t + ' seed ' + c.seed + ' vs ' + n);
    const x0 = (c.bx >> 4) << 4, z0 = (c.bz >> 4) << 4;
    const h1 = await hashAt(s, x0, z0);
    await hopTo(s, 900, 400); const h2 = await hashAt(s, 896, 400);
    got[t] = [n, h1, h2];
    if (!update && JSON.stringify(pins[t]) !== JSON.stringify(got[t])) bad.push(t + ' ' + JSON.stringify(got[t]) + ' != ' + JSON.stringify(pins[t]));
    host.drv.unbind();
  }
  if (update) { fs.writeFileSync(SEEDPINS, JSON.stringify(got) + '\n'); console.log('wrote ' + SEEDPINS); }
  check(bad.length === 0, '20 typed seeds: the number of each, and the blocks at the start and at (900, 400) hash as pinned in cairnlight_world_seed_pins.json (' + bad.slice(0, 2).join('; ') + ')');
  const vals = Object.values(got).map((v) => v[1]); check(new Set(vals).size === vals.length, 'the 20 seeds are 20 different lands at the start');
  // 200 seeds: the start is dry firm ground with room to stand, and a walk of cells leads from it to the tower's door where the first fire is lit
  const texts = ['0', '1', '1073741823', '1073741824', 'A', 'Z', '9', 'ZZZZZZZZZZZZ', '999999999'];
  for (let i = 0; texts.length < (QUICK ? 24 : 200); i++) texts.push(i % 3 === 0 ? String(i * 5347 + 11) : ['ELM', 'OAK', 'FEN', 'MOSS', 'LAKE', 'SAND', 'ROCK', 'DUSK', 'DAWN', 'TIDE'][i % 10] + String(i));
  const sweep = async (src, list) => {
    const fails = []; let walked = 0;
    for (const t of list) {
      const { s, host } = await startOf(src, t);
      s.cmd(308); const e = (await tk(s, 0)).extra;
      const stands = e[0] === 1;
      let done = 0, found = 0;
      for (let k = 0; k < 400 && !done; k++) { s.cmd(309); const r = (await tk(s, 0)).extra; done = r[0]; found = r[1]; }
      if (!stands || !found) fails.push(t + ' (' + (stands ? 'no way' : 'bad ground') + ')'); else walked++;
      host.drv.unbind();
    }
    return { fails, walked };
  };
  const r = await sweep(CART, texts);
  check(r.fails.length === 0, texts.length + ' typed seeds (0, 1, the largest, one letter among them): the first step stands on dry ground with room, and a way of steps leads to the first fire (' + r.walked + ' ok; ' + r.fails.slice(0, 5).join(', ') + ')');
  const c = await sweep(mutate(CART, '    g_px = bx * 256 + 128; g_py = by * 256; g_pz = bz * 256 + 128;\n    // the look', '    g_px = (bx + 45) * 256 + 128; g_py = by * 256; g_pz = bz * 256 + 128;\n    // the look'), texts.slice(0, 10));
  control(c.fails.length > 0, 'a start that is put 45 blocks off its place (' + c.fails.length + ' of 10 seeds fail)');
}


// ================================================================ noroom: twelve worlds (HOME and eleven), then the list says so before anything is made
async function quickNew(s, text) {
  await openList(s);
  const w = await worlds(s); const u0 = await ui(s);
  for (let r = u0.row; r < w.n; r++) await press(s, BTN.DOWN, 3);
  await press(s, BTN.A, 4); await run(s, 6, 0);
  await typed(s, text);
  await press(s, BTN.A, 4); await untilMode(s, 2, 4000); await run(s, 20, 0);
  await touch(s, 0); await leaveToTitle(s);
}
async function noroomSection() {
  section('noroom');
  const host = new Host(); let s = await boot(host); await toTitle(s);
  for (let i = 1; i <= 11; i++) await quickNew(s, 'W' + i);
  let w = await worlds(s);
  check(w.n === 12 && new Set(w.w.map((x) => x.slot)).size === 12, 'twelve worlds fit: HOME and eleven, each in a slot of its own (' + w.w.map((x) => x.slot).join(',') + ')');
  const blocks = []; for (let i = 3; i < 16; i++) { const b = blockOf(host, i); blocks.push(b ? b.toString('base64') : null); }
  await openList(s);
  let u = await ui(s);
  check(u.room === false, 'with twelve worlds the list knows there is no room, before anything is made');
  for (let r = u.row; r < w.n; r++) await press(s, BTN.DOWN, 3);
  await press(s, BTN.A, 4); await run(s, 6, 0);
  u = await ui(s); w = await worlds(s);
  check(u.ui === 0 && w.n === 12, 'A on NEW WORLD makes nothing (the page does not open, still twelve)');
  const same = blocks.every((b, i) => { const c = blockOf(host, i + 3); return (c ? c.toString('base64') : null) === b; });
  check(same, 'and no slot was written');
  // the control: a list that does not know it is full
  const s2 = await boot(new Host(), mutate(CART, 'wd_count() < WD_MAX && wd_free_slot() >= 0 && ', ''));
  await toTitle(s2);
  for (let i = 1; i <= 11; i++) await quickNew(s2, 'W' + i);
  await openList(s2);
  control((await ui(s2)).room === true, 'a rule that forgets the limit of worlds');
  host.drv.unbind(); s2.host.drv.unbind();
  // an erase gives the room back
  s = await boot(host); await toTitle(s);
  await listChoose(s, 5, 2); await press(s, BTN.A, 4); await run(s, 4, 0); await holdA(s, 100); await run(s, 10, 0); await flush(s); await run(s, 40, 0);
  u = await ui(s);
  check(u.room === true && (await worlds(s)).n === 11, 'an erase gives the room back (eleven worlds, room again)');
  host.drv.unbind();
}

// ================================================================ main
async function main() {
  M = await require(MODULE)();
  const mk = process.argv.indexOf('--make-old');
  if (mk > 0) { await makeOld(path.resolve(process.argv[mk + 1])); return; }
  if (want('seeds')) await seedsSection();
  if (want('worlds')) await worldsSection();
  if (want('keys')) await keysSection();
  if (want('noroom')) await noroomSection();
  if (want('grow')) await growSections();
  if (want('kills')) await killsSection();
  if (want('old')) await oldSection();
  if (want('starts')) await startsSection();
  console.log('cairnlight_worlds_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ' checks)' : 'PASS (' + checks + ' checks)') + ' in ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
  process.exit(fails ? 1 : 0);
}
main().catch((e) => { console.log('FAIL exception: ' + (e && e.stack || e)); process.exit(1); });
