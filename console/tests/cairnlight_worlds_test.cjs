#!/usr/bin/env node
// cairnlight_worlds_test.cjs <REPO> <module.js> [--quick]
// THE LONG LAND, package ll-worlds: many worlds, each with the land it was made with, and seeds of the player's choice (console/carts/cairnlight/long_worlds.ember).
// The game's own files are bundled in memory with a driver that reads the list of worlds (ops from 300 on); everything else is done with the buttons, from the title, on a host that keeps
// what a machine keeps (the two copies of each big-save slot, the console's regions in a store in memory). Sections:
//   seeds     the one fixed rule from a text to a number (pinned), case alike, digits alone, the ends of the range
//   worlds    three worlds made from the list, played and saved, switched, renamed, erased; the others byte for byte; after a restart all of it
//   safe      what must never happen: a run that goes into another world, the last seconds lost, a list that is lost with its worlds, a damaged world, a land that changes by itself
//   keys      pad, D-pad alone (the stick's own buttons too) and the keyboard's keys reach every screen
//   grow      a world of the days when there was only land 1 keeps its land until GROW; what was built stays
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
const section = (n) => { LOOP = 0; console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)'); };
const want = (n) => ONLY.length === 0 || ONLY.includes(n);
const tick = () => new Promise((r) => setImmediate(r));
const CART = process.env.WORLDS_CART ? fs.readFileSync(process.env.WORLDS_CART, 'utf8') : L.cartSource(REPO);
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
            tracen(wd_id(i)); tracen(wd_slot(i)); tracen(wd_ver(i)); tracen(wd_seed(i)); tracen(wd_get(i, WF_ORD)); tracen(wd_get(i, WF_DAY)); tracen(wd_get(i, WF_NLEN)); tracen(wd_get(i, WF_SLEN)); tracen(wd_get(i, WF_FIRES));
            for (let mut k: i64 = 0; k < 12; k += 1) { tracen(g_wd_img[64 + i * 64 + 36 + k] as i64); }
            for (let mut k: i64 = 0; k < 12; k += 1) { tracen(g_wd_img[64 + i * 64 + 48 + k] as i64); }
        }
    }
    if (op == 302) { wt_text(0); tracen(wd_word_number(g_wd_fb[0..load(51)])); }
    if (op == 303) { tracen(g_wd_ui); tracen(wd_at(g_wd_row)); tracen(g_wd_nr); tracen(g_wd_ns); tracen(g_wd_ntl); tracen(g_wd_nv); tracen(g_wd_fl); tracen(wd_room() ? 1 : 0); tracen(g_wd_due); tracen(g_wd_er); }
    if (op == 304) { tracen(g_ll_seed); tracen(wd_world_ver()); tracen(wd_world_id()); tracen(wd_slot(g_wd_cur)); tracen(vox_ready()); tracen(g_have_save); tracen(g_px >> 8); tracen(g_pz >> 8); }
    if (op == 305) { tracen(vox_get(load(51), load(52), load(53))); }
    if (op == 306) { tracen(wd_ver(load(51))); }
    if (op == 307) { let mut h: i64 = 7; for (let mut x: i64 = load(51); x < load(51) + 16; x += 1) { for (let mut z: i64 = load(52); z < load(52) + 16; z += 1) { for (let mut y: i64 = 10; y < 58; y += 1) { h = (h * 31 + vox_get(x, y, z) + 1) & 0x3fffffff; } } } tracen(h); }
    if (op == 308) { wt_init(); }
    if (op == 309) { wt_walk(); }
    if (op == 312) { for (let mut k: i64 = load(51); k < load(51) + 32; k += 1) { wd_offer_name(k); tracen(g_wd_nnl); for (let mut q: i64 = 0; q < 14; q += 1) { tracen(q < g_wd_nnl ? g_wd_nn[q] as i64 : 0); } } }
    if (op == 313) { tracen(g_ll_ask); tracen(load(LL_KEPT)); tracen(load(12)); tracen(g_wd_nact); tracen(g_wd_acts[0]); tracen(fi_n); }
    if (op == 316) { tracen(wd_next_id()); }
    if (op == 315) { for (let mut i: i64 = 0; i < wd_count(); i += 1) { tracen(wd_at(i)); } }
    if (op == 314) { fi_add(0, 0); fi_add(1, 0); fi_add(3, 2); bt_made = 1; bt_lx = 77; }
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
let MORE = '';                                    // ops of another test that plays with these helpers (cairnlight_own_test.cjs)
function instrumentWorlds(src) {
  let out = L.instrument(flat(src), 3);
  out = mutate(out, '    cl_inner();\n    cl_check();', '    wt_ops(op); wt_more(op);\n    cl_inner();\n    cl_check();');
  return out + WT + 'fn wt_more(op: i64) {\n' + MORE + '}\n';
}
// The game of the days when there was only land 1: the same text without the second rule (its @land and @far know no number, a new world gets land 1)
function onlyLand1(src) {
  let out = src.replace(/^const LL_NEWEST: i64 = \d+;/m, 'const LL_NEWEST: i64 = 1;');
  out = mutate(out, '@land(2)\nfn ll_land(x0: i64, z0: i64, rule: i64) { ll_make(x0, z0, min(rule, g_ll_cap)); }', '@land\nfn ll_land(x0: i64, z0: i64) { ll_make(x0, z0, 1); }');
  return mutate(out, '@far(2)\nfn ll_far(x: i64, z: i64, rule: i64) -> i64 {', '@far\nfn ll_far(x: i64, z: i64) -> i64 {');
}
// ... and the game as it is, with a mark in the land of rule 2: the cells (x0, 63, z0) of a piece made with it hold a block that rule 1 never puts there
const withMark2 = (src) => mutate(src, '    if (rule >= 2) { ll_rule2(x0, z0); }\n', '    if (rule >= 2) { ll_rule2(x0, z0); vox_set(x0, 63, z0, ' + K.B_SLATE + '); }\n');
const NEW = K.LL_NEWEST;                          // the land a world made now gets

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
    const b = 3 + i * 33;
    o.w.push({ id: e[b], slot: e[b + 1], ver: e[b + 2], seed: e[b + 3], ord: e[b + 4], day: e[b + 5], fires: e[b + 8], name: word(e.slice(b + 9, b + 9 + e[b + 6])), stext: word(e.slice(b + 21, b + 21 + e[b + 7])) });
  }
  return o;
}
const ui = async (s) => { s.cmd(303); const e = (await tk(s, 0)).extra; return { ui: e[0], row: e[1], nr: e[2], ns: e[3], ntl: e[4], nv: e[5], fl: e[6], room: e[7] === 1, due: e[8], er: e[9] }; };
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
    const ring = rb === 3 ? 9 : 10;              // (the last row has nine keys: OK is two cells wide)
    const dr = (rb - ra + 4) % 4, dc = (cb - Math.min(ca, ring - 1) + ring) % ring;
    for (let i = 0; i < (dr <= 2 ? dr : 4 - dr); i++) await press(s, dr <= 2 ? BTN.DOWN : BTN.UP, 2);
    for (let i = 0; i < (dc <= 5 ? dc : ring - dc); i++) await press(s, dc <= 5 ? BTN.RIGHT : BTN.LEFT, 2);
    await press(s, BTN.A, 2);
    cell = c;
  }
  return cell;
}
// the cursor of the list to a world (its index; the count: NEW WORLD). The rows stand in the order of play, so the way is looked for
async function rowTo(s, i) { let u = await ui(s); for (let g = 0; u.row !== i && g < 14; g++) { await press(s, BTN.DOWN, 3); u = await ui(s); } if (u.row !== i) throw new Error('the list has no row for ' + i); return u; }
// from the title to the list, and the other way
async function openList(s, key) { await press(s, key === undefined ? BTN.DOWN : key, 3); await run(s, 4, 0); dbg('list opened', JSON.stringify(await ui(s))); }
async function toTitle(s) { const st = await untilMode(s, 1, 4000); await run(s, 5, 0); return st; }
// the first world the game makes by itself: HOME. From the title the player presses A: play
async function newWorld(s, o) {              // the list is open: NEW WORLD, optionally a name, a seed text or number, a land; START. Returns when play has begun
  const w = await worlds(s);
  // the cursor is on the world last played: go to the NEW WORLD row (one past the last)
  await rowTo(s, w.n);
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
  ['0', 0], ['1', 1], ['999999999', 999999999], ['1000000000', 1000000000], ['1073741823', 1073741823], ['1073741824', 826796402], ['a1', 466997319], ['ABC', 478424939], ['12AB', 391277705], ['EMBER', 280662500], ['0007', 787335120], ['00', 569209421],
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
  for (const t of ['1', '12', '123', '1234', '12345', '123456', '1234567', '12345678', '123456789', '999999999', '1000000000', '1073741823', '0']) { const n = await wordNumber(s, t); if (n !== +t) clash++; seen.set(n, t); }
  check(clash === 0, 'digit texts up to 1073741823, the greatest number of the land, are their number: the number a world shows can always be typed again');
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
  await rowTo(s, i);
  await press(s, BTN.A, 4); await run(s, 6, 0);
  await press(s, BTN.A, 4);
  const st = await untilMode(s, 2, 4000); await run(s, 20, 0); return st;
}
async function listChoose(s, i, k) {        // the list, row i, A, then k presses of DOWN, A (rename 1, erase 2 when nothing can grow)
  await openList(s, BTN.DOWN);
  await rowTo(s, i);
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
  check(w.state === 1 && w.n === 1 && w.w[0].id === HOME_ID && w.w[0].slot === 3 && w.w[0].name === 'HOME' && w.w[0].ver === NEW, 'a first start has one world, HOME: id 4000, slot 3, the newest land (' + JSON.stringify(w.w[0]) + ')');
  // one world, played before or not: one press goes on (A on the title plays)
  await playWorld(s);
  let c = await cur(s);
  check(c.id === HOME_ID && c.slot === 3 && c.ver === NEW, 'one press of A plays the only world, HOME');
  const homeSeed = c.seed;
  await touch(s, 0);
  await leaveToTitle(s);
  const H1 = blockOf(host, 3);
  check(H1 && H1.length > 8192, 'HOME has a block in slot 3');
  // a world from the list: a seed typed as a word
  await openList(s);
  await newWorld(s, { name: 'ONE', seed: 'LANTERN' });
  c = await cur(s);
  check(c.id === 4001 && c.slot === 5 && c.seed === 901145679 && c.ver === NEW, 'NEW WORLD with the seed LANTERN is world 4001 in slot 5 with the seed number 901145679 and the newest land (' + JSON.stringify(c) + ')');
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
  let s = await boot(host, onlyLand1(CART));           // HOME, begun in the game of before (land 1)
  await toTitle(s); await playWorld(s); await cmd(s, 17); await run(s, 20, 0); await leaveToTitle(s);
  s = await reboot(host, src2);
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
  const src2 = withMark2(CART);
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
  control(await lost(mutate(CART, 'g_wd_er = 1; g_wd_ert = 0; g_wd_wait = 0;', 'blob_save(g_wd_img[..], get32(g_wd_img[..], 8)); vox_world_erase(get32(g_wd_img[..], 9)); g_wd_er = 0;')), 'an erase that empties the block without waiting for the directory');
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
    kinds[kind]++; LOOP = 0;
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
  // what the kills left behind: every block belongs to a listed world and every region to one, or to a number that was never given out (it is emptied when it is)
  host.slotDelay = s.slotDelay = null; await run(s, 150, 0); await flush(s); await run(s, 20, 0);
  const end = await worlds(s), ids = new Set(end.w.map((x) => String(x.id))), slots = new Set(end.w.map((x) => x.slot)); let left = 0;
  s.cmd(316); const next = (await tk(s, 0)).extra[0];
  for (let i = 5; i < 16; i++) { const b = blockOf(host, i); if (b && b.length > 0 && !slots.has(i)) left++; }
  for (const k of host.regionKeys()) { const id = k.split(':')[2]; if (!ids.has(id) && +id < next) left++; }
  if (left) { badTotal++; if (!quiet) check(false, 'after the kills ' + left + ' blocks or regions belong to no world'); }
  host.drv.unbind();
  return { kinds, killed, N, blocks, bad: badTotal };
}


// ================================================================ old: saves of every version since 27 Dec (fixtures made once by the game of that day: --make-old DIR)
const zlib = require('zlib');
const OLDVER = [['w1', '', 'wave one'], ['w2', '38d899ef', 'wave two (the boat, the kegs and the villages joined)'], ['water', '653833d2', 'the running water'], ['glass', '87f9bf20', 'the glass (the game just before the worlds)'], ['worlds', '78a4dc3b', 'the worlds and the first night (the game just before the caves)', 77]];
const FXDIR = __dirname;
const fxFile = (tag) => path.join(FXDIR, 'cairnlight_long_save_' + tag + '.json');
const MARK = { x: 7, y: 41, z: -9 };                  // a changed cell, far from the start, written by the old game (relative to where one stands)
async function makeOld(dir) {
  for (const [tag, commit, what, seed] of OLDVER) {
    const src = cp.execFileSync('git', ['show', commit + ':console/carts/cairnlight.ember'], { cwd: REPO, maxBuffer: 1 << 26 }).toString();
    const host = new Host();
    const s = new L.Sess(M); s.host = host;
    s.start(L.instrument(src, 3), seed || 42, host.bs);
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
  const old = require('zlib').brotliDecompressSync(fs.readFileSync(path.join(__dirname, 'cairnlight_before_worlds.ember.br'))).toString();      // the game of the day before the worlds (a copy: a checkout without history has no older one)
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
  LOOP = 0;
  const host = new Host(); const s = await boot(host, src); await toTitle(s);
  await openList(s); await press(s, BTN.DOWN, 3); await press(s, BTN.A, 4); await run(s, 6, 0);
  const n = await typed(s, text);
  if (land === 1) { await press(s, BTN.UP, 3); await press(s, BTN.LEFT, 3); await press(s, BTN.DOWN, 3); }
  const u = await ui(s); if (u.ui !== 2 || u.nr !== 3 || u.nv !== (land || NEW)) throw new Error('the page of the new world: ' + JSON.stringify(u));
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
    const { s, host, n } = await startOf(CART, t, 1);          // (the pins are of land 1: a seed of the days before, with land 1 chosen, gives its old world)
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
  const vals2 = Object.values(got).map((v) => v[2]); check(new Set(vals2).size === vals2.length, 'the 20 seeds are 20 different lands at (900, 400)');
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
  const r = await sweep(CART, texts);          // (the newest land)
  check(r.fails.length === 0, texts.length + ' typed seeds (0, 1, the largest, one letter among them): the first step stands on dry ground with room, and a way of steps leads to the first fire (' + r.walked + ' ok; ' + r.fails.slice(0, 5).join(', ') + ')');
  const c = await sweep(mutate(CART, 'g_px = bx * 256 + 128; g_py = by * 256;', 'g_px = (bx + 45) * 256 + 128; g_py = by * 256;'), texts.slice(0, 10));
  control(c.fails.length > 0, 'a start that is put 45 blocks off its place (' + c.fails.length + ' of 10 seeds fail)');
}


// ================================================================ noroom: twelve worlds (HOME and eleven), then the list says so before anything is made
async function quickNew(s, text) {
  await openList(s);
  await rowTo(s, (await worlds(s)).n);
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
  await rowTo(s, w.n);
  await press(s, BTN.A, 4); await run(s, 6, 0);
  u = await ui(s); w = await worlds(s);
  check(u.ui === 0 && w.n === 12, 'A on NEW WORLD makes nothing (the page does not open, still twelve)');
  const same = blocks.every((b, i) => { const c = blockOf(host, i + 3); return (c ? c.toString('base64') : null) === b; });
  check(same, 'and no slot was written');
  // the control: a list that does not know it is full
  const s2 = await boot(new Host(), mutate(CART, 'wd_count() < WD_MAX && wd_next_id() < WD_HOME_ID + WD_ID_MAX && wd_free_slot() >= 0 && ', ''));
  await toTitle(s2);
  for (let i = 1; i <= 11; i++) await quickNew(s2, 'W' + i);
  await openList(s2);
  control((await ui(s2)).room === true, 'a rule that forgets the limit of worlds');
  host.drv.unbind(); s2.host.drv.unbind();
  // the list of twelve worlds is lost: all of them come back from their blocks (the work of a tick stays within the console's limit)
  const all = await ALL3(s = await reboot(host)); host.bs.slots[4] = { a: null, b: null };
  s = await reboot(host);
  check((await worlds(s)).n === 12 && (await ALL3(s)) === all, 'twelve worlds and no list: all twelve are found');
  // an erase gives the room back
  s = await reboot(host);
  await listChoose(s, 5, 2); await press(s, BTN.A, 4); await run(s, 4, 0); await holdA(s, 100); await run(s, 10, 0); await flush(s); await run(s, 40, 0);
  u = await ui(s);
  check(u.room === true && (await worlds(s)).n === 11, 'an erase gives the room back (eleven worlds, room again)');
  host.drv.unbind();
}

// ================================================================ safe: what must never happen to a world, tried one by one
const probe = async (s) => { s.cmd(313); const e = (await tk(s, 0)).extra; return { ask: e[0], kept: e[1], slot12: e[2], nact: e[3], act0: e[4], fires: e[5] }; };
const cellAt = async (s, x, y, z) => { s.cmd(305, x, y, z); return (await tk(s, 0)).extra[0]; };
const things = async (s, n) => { for (let i = 0; i < n; i++) await cmd(s, 4, 10 + i, 3, 4); };              // n heaps of four in the satchel
async function reboot(host, src, seed) {                       // the program starts again: the big saves, the regions and the ordinary slots are what the store holds
  host.be.dead = true; host.drv.unbind(); host.be.dead = false;
  const p = M._ec_saves() >> 2; host.settings = {}; for (let i = 0; i < 50; i++) host.settings[i] = M.HEAP32[p + i];
  const s = await boot(host, src, { seed }); await toTitle(s); return s;
}
async function leaving(s, n) { M._ec_set_leaving(1); await run(s, n || 4, 0); M._ec_set_leaving(0); await flush(s); await run(s, 12, 0); }      // the window closes: the host lets the cart run a few ticks more
async function threeWorlds(src) {                        // HOME, ONE (LANTERN) and TWO (42), each played, saved, with one block that was built; the title of TWO
  const host = new Host(); const s = await boot(host, src); await toTitle(s);
  const at = [];
  const build = async () => { const c = await cur(s); await touch(s, 1); at.push([c.bx + 1, 40, c.bz + 3]); await leaveToTitle(s); };
  await playWorld(s); await build();
  await openList(s); await newWorld(s, { name: 'ONE', seed: 'LANTERN' }); await build();
  await openList(s); await newWorld(s, { name: 'TWO', seed: '42' }); await build();
  return { host, s, at };
}
const names = (w) => w.w.map((x) => x.name + ':' + x.id + ':' + x.stext + ':' + x.ver).sort().join(' ');
const ALL3 = async (s) => names(await worlds(s));

// SETTINGS on the title and the window closes: nothing of a run that was never begun, or of another world's, goes over a save
async function settingsClose(src) {
  const host = new Host(); let s = await boot(host, src); await toTitle(s);
  await playWorld(s); await things(s, 3); await cmd(s, 17); await run(s, 20, 0); await leaveToTitle(s);
  s = await reboot(host, src);
  await press(s, BTN.SELECT, 3); const mode = (await tk(s, 0)).mode; await leaving(s);
  s = await reboot(host, src); await playWorld(s);
  const inv = (await tk(s, 0)).inv;
  // another world's run in memory: ONE is played and erased, the title shows HOME, SETTINGS, the window closes
  await leaveToTitle(s); await openList(s); await newWorld(s, { name: 'ONE', seed: '5' }); await touch(s, 0); await leaveToTitle(s);
  await listChoose(s, 1, 2); await press(s, BTN.A, 4); await run(s, 4, 0); await holdA(s, 95); await toTitle(s); await run(s, 60, 0);
  await press(s, BTN.SELECT, 3); await leaving(s);
  s = await reboot(host, src); await playWorld(s);
  const inv2 = (await tk(s, 0)).inv; host.drv.unbind();
  return { mode, inv, inv2 };
}
// the last seconds before another world is chosen: the save of the clock is still being written when the player leaves
async function busySwitch(src) {
  const { host, s } = await threeWorlds(src);
  await playWorld(s); s.slotDelay = host.slotDelay = () => 40;
  await cmd(s, 17); await run(s, 2, 0); await things(s, 3);
  await press(s, BTN.START, 3); await press(s, BTN.B, 3); await run(s, 6, 0);
  await listPlay(s, 0); await run(s, 60, 0); await leaveToTitle(s); await run(s, 60, 0);
  await listPlay(s, 2);
  const inv = (await tk(s, 0)).inv; host.drv.unbind(); return inv;
}
// the list itself is lost: never written, written over by a second window that knows only HOME, or damaged in both copies
async function lostList(src, how) {
  const { host, s: s0, at } = await threeWorlds(src);
  const was = await ALL3(s0);
  let s;
  if (how === 'stale') {
    const h2 = new Host(); const s2 = await boot(h2, src); await toTitle(s2); await playWorld(s2); await touch(s2, 0); await leaveToTitle(s2);
    host.drv.unbind(); const old = h2.bs.best(4); h2.drv.unbind();
    host.bs.write(4, 1000, old.bytes, false);
  } else { host.drv.unbind(); if (how === 'gone') host.bs.slots[4] = { a: null, b: null }; else host.bs.damaged[4] = true; }
  s = await reboot(host, src); await run(s, 30, 0);
  const now = await ALL3(s); const written = how !== 'damaged' || !host.bs.damaged[4];
  s = await reboot(host, src);
  const again = await ALL3(s);
  let built = 0, seedok = 0;
  if (again === was) for (let i = 0; i < 3; i++) { await listPlay(s, i); if ((await cellAt(s, ...at[(await cur(s)).id - HOME_ID])) === K.B_SLATE) built++; const c = await cur(s); if (c.have === 1) seedok++; await leaveToTitle(s); }
  host.drv.unbind();
  return { ok: now === was && again === was && written && built === 3 && seedok === 3, was, now, built, seedok };
}
// a damaged block of a world that is chosen in the list: the player is asked, what was built stays, and the world can be saved again
async function damagedWorld(src) {
  const { host, s: s0, at } = await threeWorlds(src); host.drv.unbind(); void s0;
  host.bs.damaged[5] = true;
  let s = await reboot(host, src);
  await openList(s); await rowTo(s, 1); await press(s, BTN.A, 4); await run(s, 6, 0); await press(s, BTN.A, 4);
  await run(s, 5, 0); let st = await tk(s, 0); for (let i = 0; i < 3000 && st.mode === 0; i++) st = await tk(s, 0);
  await run(s, 6, 0);
  const asked = (await tk(s, 0)).mode === 1 && (await probe(s)).ask === 2;
  if (asked) { await press(s, BTN.A, 4); await untilMode(s, 2, 2000); }
  await touch(s, 4); const b = blockOf(host, 5);
  const r = { asked, saved: !!(b && b.length > 8192), built: (await cellAt(s, ...at[1])) === K.B_SLATE, id: (await cur(s)).id, kept: (await probe(s)).kept };
  host.drv.unbind(); return r;
}
// HOME's block is damaged and its run begun again, the program dies before the first save; then another world is played and saved: HOME's land must still be HOME's
async function keptHome(src) {
  const { host, s: s0, at } = await threeWorlds(src); host.drv.unbind(); void s0;
  host.bs.damaged[3] = true;
  let s = await reboot(host, src);
  await openList(s); await rowTo(s, 0); await press(s, BTN.A, 4); await run(s, 6, 0); await press(s, BTN.A, 4);
  let st = await tk(s, 0); for (let i = 0; i < 3000 && st.mode === 0; i++) st = await tk(s, 0);
  await run(s, 6, 0); if ((await tk(s, 0)).mode === 1) { await tk(s, bit(BTN.A)); s.slotDelay = (slot) => (slot === 3 ? 100000 : 1); await untilMode(s, 2, 2000); }
  await run(s, 10, 0); s.kill(false);
  host.slotDelay = null; s = await reboot(host, src);
  const kept = (await probe(s)).kept;
  await listPlay(s, 1); await touch(s, 6); await leaveToTitle(s);
  s = await reboot(host, src);
  await listPlay(s, 0);
  const r = { kept, built: (await cellAt(s, ...at[0])) === K.B_SLATE, id: (await cur(s)).id }; host.drv.unbind(); return r;
}
// a game that knows land 2: the first world of a new player is the newest; HOME of today is land 1; HOME of land 2 stays so without its list; an erase of HOME that dies in the middle is finished
async function landOfHome(src2) {
  const r = {};
  let host = new Host(); let s = await boot(host, src2); await toTitle(s); await playWorld(s);
  r.fresh = (await cur(s)).ver; await touch(s, 0); await leaveToTitle(s);
  host.bs.slots[4] = { a: null, b: null }; s = await reboot(host, src2); r.alone = (await cur(s)).ver; host.drv.unbind();
  host = new Host(); s = await boot(host, onlyLand1(CART)); await toTitle(s); await playWorld(s); await touch(s, 0); await leaveToTitle(s); const seed = (await cur(s)).seed;      // the game of before
  const list1 = blockOf(host, 4);
  s = await reboot(host, src2); r.today = (await cur(s)).ver;
  await listChoose(s, 0, 2); await press(s, BTN.A, 4); await run(s, 6, 0); await toTitle(s); await playWorld(s); await touch(s, 3); await leaveToTitle(s);      // GROW, and play on
  const keep = host.bs.slots[4]; host.bs.slots[4] = { a: { counter: 1, bytes: new Uint8Array(list1), torn: false }, b: null };
  s = await reboot(host, src2); r.grown = (await cur(s)).ver; host.bs.slots[4] = keep; s = await reboot(host, src2);      // the list of before the GROW
  host.slotDelay = s.slotDelay = (slot) => (slot === 3 ? 400 : 2);
  await listChoose(s, 0, 2); await press(s, BTN.A, 4); await run(s, 4, 0); await holdA(s, 95); await run(s, 60, 0);
  s.kill(false); host.slotDelay = null; s = await reboot(host, src2, 43); await run(s, 60, 0);
  const c = await cur(s); r.erased = c.seed !== seed && c.ver === 2 && c.have === 0; r.mixed = c.seed === seed && c.ver !== 1; host.drv.unbind();
  return r;
}
// a world of a land this game does not know is shown and not played; the game that knows it plays it on
async function newerWorld(src2) {
  const host = new Host(); let s = await boot(host, src2); await toTitle(s); await playWorld(s); await touch(s, 0); await leaveToTitle(s);
  const homeVer = (await cur(s)).ver;
  await openList(s); await newWorld(s, { name: 'NEWER', seed: '9' }); await touch(s, 1); await leaveToTitle(s);
  await listPlay(s, 0); await leaveToTitle(s); await listPlay(s, 1); await leaveToTitle(s);
  const b = blockOf(host, 5), g = host.regionBytes(4001);
  s = await reboot(host, onlyLand1(CART));                // the game of land 1
  const c = await cur(s); await openList(s); await rowTo(s, 1); await press(s, BTN.A, 4); await run(s, 6, 0);
  const p = await probe(s); await press(s, BTN.B, 3); await press(s, BTN.B, 3); await run(s, 60, 0);
  const same = Buffer.compare(blockOf(host, 5), b) === 0 && Buffer.compare(host.regionBytes(4001), g) === 0;
  await press(s, BTN.A, 4); await run(s, 300, 0); const mode = (await tk(s, 0)).mode;      // HOME is of land 2 as well here: A on the title does not play it under rule 1
  s = await reboot(host, src2); await listPlay(s, 1); const d = await cur(s); host.drv.unbind();
  return { homeVer, cur: c.id, act0: p.act0, same, mode, back: d.id === 4001 && d.ver === 2 && d.have === 1 };
}
async function safeSection() {
  section('safe');
  const src2 = withMark2(CART);
  let r = await settingsClose(CART);
  check(r.mode === 5 && r.inv >= 12, 'SETTINGS on the title, and the window closes: the satchel of the save is still there (' + JSON.stringify(r) + ')');
  check(r.inv2 >= 12, 'and the run of an erased world does not go into the world on the title');
  control((await settingsClose(mutate(CART, 'g_sv_left == 0 && g_run_on != 0 && ', 'g_sv_left == 0 && '))).inv < 12, 'a game that saves a run nobody has begun');
  r = await busySwitch(CART);
  check(r >= 12, 'what one had when one left a world is saved, also when a save was being written just then (' + r + ')');
  control((await busySwitch(mutate(CART, 'fn save_last() { g_sv_last = 1; ', 'fn save_last() { '))) < 12, 'a last save that is refused while another is being written');
  for (const how of ['gone', 'stale', 'damaged']) { r = await lostList(CART, how); check(r.ok, 'the list is ' + how + ': the worlds come back from their blocks, with name, seed and land, and the list is written again (' + JSON.stringify(r) + ')'); }
  control(!(await lostList(mutate(CART, '{ wd_adopt(sl); return false; }', '{ return false; }'), 'stale')).ok, 'a game that believes the list alone');
  r = await damagedWorld(CART);
  check(r.asked && r.saved && r.built && r.id === 4001 && r.kept === 0, 'a world with a damaged block, chosen in the list: asked first, its buildings stay, it is saved again (' + JSON.stringify(r) + ')');
  r = await keptHome(CART);
  check(r.kept === 1 && r.built && r.id === HOME_ID, 'HOME begun again on its land, and the program dies: the save of another world does not take the land away (' + JSON.stringify(r) + ')');
  control(!(await keptHome(mutate(CART, 'if (g_sv_slot == WD_HOME_SLOT && load(LL_KEPT) != 0)', 'if (load(LL_KEPT) != 0)'))).built, 'another world\'s save that clears HOME\'s mark');
  r = await landOfHome(src2);
  check(r.fresh === 2 && r.today === 1, 'the first world of a new player has the newest land, the HOME of today keeps land 1 (' + JSON.stringify(r) + ')');
  check(r.alone === 2 && r.grown === 2, 'HOME without a list, and a grown world with a list from before, have the land their block names (' + r.alone + ' ' + r.grown + ')');
  control((await landOfHome(mutate(src2, 'if (l[EXT0 + 14] > wd_ver(cw))', 'if (l[EXT0 + 14] < 0)'))).grown === 1, 'a game that believes a list from before the world was grown');
  check(r.erased && !r.mixed, 'HOME erased, and the program dies before its block is gone: the erase is finished at the next start, never the old world on another land');
  control(!(await landOfHome(mutate(src2, 'if (get32(a, 8) != 0) { g_wd_er = 1; g_wd_ert = 0; }', ''))).erased, 'a game that forgets an erase it did not live to finish');
  r = await newerWorld(src2);
  check(r.homeVer === 2 && r.act0 !== 0 && r.same && r.mode === 9 && r.back, 'a world of a land the game does not know is shown and not played, and nothing of it is written; the newer game plays it on (' + JSON.stringify(r) + ')');
  // the state of one world never leaks into the next: a new world after a much played HOME is byte for byte the one of a fresh machine
  const fresh = async (dirty) => {
    const host = new Host(); const s = await boot(host); await toTitle(s);
    if (dirty) { await playWorld(s); await things(s, 9); await cmd(s, 7, 255, 1); await cmd(s, 3, 90000); await cmd(s, 21, 300, 200); await cmd(s, 314); const p = await probe(s); await leaveToTitle(s); const w = await worlds(s); check(p.fires === 3 && w.w[0].fires === 3 && w.w[0].day === 3, 'the list tells the day and the fires of a world (' + JSON.stringify(w.w[0]) + ')'); }
    await openList(s); await newWorld(s, { name: 'SAME', seed: '5' }); await run(s, 100, 0); await cmd(s, 17); await run(s, 20, 0); await flush(s);
    const b = blockOf(host, 5); host.drv.unbind(); return b;
  };
  const f0 = await fresh(false), f1 = await fresh(true);
  check(f0.length > 8192 && Buffer.compare(f0, f1) === 0, 'a new world after a much played one is byte for byte the one of a fresh machine');
  // the list: the world played last on top, the title goes on with it in one press, names that fit
  const { host, s } = await threeWorlds(CART);
  s.cmd(315); let o = (await tk(s, 0)).extra; await openList(s); s.cmd(315); o = (await tk(s, 0)).extra;
  check(o.join() === '2,1,0', 'the rows stand in the order of play, the last on top (' + o.join() + ')');
  await press(s, BTN.B, 3); await run(s, 4, 0); await playWorld(s);
  check((await cur(s)).id === 4002, 'with three worlds one press of A on the title goes on in the one that was played last');
  await leaveToTitle(s); await listChoose(s, 2, 2); await press(s, BTN.A, 4); await run(s, 4, 0); await holdA(s, 95); await toTitle(s);
  check((await cur(s)).id === 4001 && (await cur(s)).have === 1, 'the world of the title is erased: the one played before it stands there');
  const nm = new Set(); let long = 0;
  for (let k = 0; k < 256; k += 32) { s.cmd(312, k); const e = (await tk(s, 0)).extra; for (let i = 0; i < 32; i++) { if (e[i * 15] > 12) long++; nm.add(word(e.slice(i * 15 + 1, i * 15 + 15))); } }
  check(long === 0 && nm.size === 256 && [...nm].every((x) => /^[A-Z]{3,6} [A-Z]{3,5}$/.test(x)), '256 names are offered, all different, none longer than twelve letters (' + long + ' too long, ' + nm.size + ')');
  host.drv.unbind();
}

// ================================================================ main
async function main() {
  M = await require(MODULE)();
  const mk = process.argv.indexOf('--make-old');
  if (mk > 0) { await makeOld(path.resolve(process.argv[mk + 1])); return; }
  if (want('seeds')) await seedsSection();
  if (want('worlds')) await worldsSection();
  if (want('safe')) await safeSection();
  if (want('keys')) await keysSection();
  if (want('noroom')) await noroomSection();
  if (want('grow')) await growSections();
  if (want('kills')) await killsSection();
  if (want('old')) await oldSection();
  if (want('starts')) await startsSection();
  console.log('cairnlight_worlds_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ' checks)' : 'PASS (' + checks + ' checks)') + ' in ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
  process.exit(fails ? 1 : 0);
}
if (require.main === module) main().catch((e) => { console.log('FAIL exception: ' + (e && e.stack || e)); process.exit(1); });
module.exports = { L, K, BTN, bit, CART, MODULE, mutate, Host, onlyLand1, NEW, boot, tk, run, cmd, press, untilMode, flush, worlds, ui, cur, openList, toTitle, newWorld, leaveToTitle, playWorld, listPlay, listChoose, holdA, rowTo, typeText, clearField, reboot, leaving, blockOf, cellAt,
  calm: () => { LOOP = 0; }, setModule: (m) => { M = m; }, setOps: (t) => { MORE = t; }, setDirs: (d) => { DIRMAP = d; } };
