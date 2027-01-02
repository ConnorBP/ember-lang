#!/usr/bin/env node
// cairnlight_stores_test.cjs <REPO> <module.js> [--quick]
// THE LONG LAND, package ll-stores: crates, lit things, crops and bundles are things of the land (console/carts/cairnlight/long_stores.ember). What must never happen is that something one owns is lost or
// doubled, so the game is played by thousands of random actions, killed at random ticks, loaded, and every item is counted. Sections:
//   numbers   the things of the satchel are 128 to 146: names, uses, sources and pictures are those of 48 to 66 before; a save holds the old numbers
//   basics    place, fill, empty, break; the way of a crate through the hand, the block and the land; kilns, hearths, rushlights, lamps, crops, bundles; more than the lists held
//   washed    a seedling the hand, running water or a keg takes gives its seed back, and its thing goes at once
//   full      a piece of land that holds 64 things: the next crate, light and seed are refused with a sentence, and nothing is taken
//   away      what burns or grows while one is away and while one sleeps, against the same things with the player beside them
//   open      a crate that stays open for minutes while the world goes on behind it, a fall with a crate open, a keg that takes the crate one looks into
//   failing   writes of the land that fail once and for minutes, a store that refuses the block: the battery dies at EVERY moment at which something has reached the store, and each time everything is there
//   arrive    an entry that waits for its land does not go into it in the tick in which one arrives and the land is not made yet
//   border    a bundle that is buried beside the border of two region files, the same way
//   damaged   one region file that cannot be read: the crates of the rest of the land go on working
//   kept      a kiln's work, heaps on the ground, a bundle with 48 kinds, twenty crates in hand: what the block holds comes back as it was
//   random    thousands of actions in three places far apart, with kills at random ticks: the sum of every item stays what it was
//   old       the saves of every version and a world with its lists full are carried over once; entries whose land is far away wait in the list
//   programs  older programs meeting the new save: the one with the list of worlds shows the world and never plays it; the one from before it plays HOME on, and nothing is lost when the new game comes back
// A control for each: a deliberately wrong step must make it fail. ASCII only. Prints "cairnlight_stores_test: PASS".
'use strict';
const path = require('path');
const fs = require('fs');
const zlib = require('zlib');
const L = require('./cairnlight_lib.cjs');
const RS = require(path.join(__dirname, '..', '..', 'web', 'console', 'region_store.js'));
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const QUICK = process.argv.includes('--quick');
const ONLY = (process.env.STORES_ONLY || '').split(',').filter(Boolean);
const LONG = +(process.env.STORES_ROUNDS || (QUICK ? 12 : 60));
let M, fails = 0, checks = 0;
const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else if (process.env.VERBOSE) console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const SKIP = (process.env.STORES_SKIP || '').split(',').filter(Boolean), asked = new Set();          // (STORES_ONLY=a,b these sections; STORES_SKIP=a,b all but these)
const want = (n) => { asked.add(n); return (ONLY.length === 0 || ONLY.includes(n)) && !SKIP.includes(n); };
let LEVEL = 1;          // NORMAL: the world goes on behind an open satchel (0 QUIET: it stops there, and a test that only plays so sees none of what may happen behind a crate; 2 HARSH)
const turn = () => new Promise((r) => setImmediate(r));
const CART = process.env.CART ? require('./cart_text.cjs').readCartFile(process.env.CART) : L.cartSource(REPO);          // (CART: another bundle, for a look at a changed game)
const K = {};
for (const m of CART.matchAll(/\bconst ([A-Z][A-Z0-9_]*): i64 = (-?\d+);/g)) K[m[1]] = +m[2];
const mutate = (src, from, to) => { const n = src.split(from).length - 1; if (n !== 1) throw new Error('control: "' + from.slice(0, 70) + '" occurs ' + n + ' times'); return src.replace(from, to); };
const BTN = { A: 4, B: 5, START: 6, SELECT: 7, X: 8, Y: 9 };
const bit = (b) => 1 << b;
const rng = (seed) => { let x = seed >>> 0 || 1; return (n) => { x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0; return x % n; }; };

// ---- the cart with the driver's extra ops: everything goes through the game's own functions; only the crosshair is put where the test wants it ----
// what the game says of a thing and how it lets it be dug: every word as the picture of its letters (both games)
const SAID = `
fn ts_line(row: i64) -> i64 { let mut h: i64 = 7; for (let mut y: i64 = 0; y < 7; y += 1) { for (let mut x: i64 = 0; x < 160; x += 1) { h = (h * 31 + pget(x, y)) & 0x3fffffff; } } rect(0, 0, 160, 7); return h; }
fn ts_said(id: i64, less: i64) {
    let t: i64 = id - less; camera(0, 0); palreset(); color(0); rect(0, 0, 160, 7);
    color(7); cursor(0, 1); item_name(t); color(0); tracen(ts_line(0)); color(7); cursor(0, 1); item_use(t); color(0); tracen(ts_line(0)); color(7); cursor(0, 1); item_source(t); color(0); tracen(ts_line(0));
    tracen(hardness(t)); tracen(tool_for(t)); tracen(drop_of(t) + (drop_of(t) >= 48 && drop_of(t) <= 66 ? 80 : 0)); tracen(side_tex(t)); tracen(fuel_of(t)); tracen(bank_of(t)); tracen(is_food(t) ? 1 : 0); tracen(seed_kind(t)); tracen(placeable(t) ? 1 : 0);
}
`;
const ST_OPS = `
${SAID}global ts_level: i64 = 1;
fn ts_words(t: i64) { for (let mut k: i64 = 4; k < 8; k += 1) { let w: i64 = thing_get(t, k); tracen(w & 0xFFFFFFFF); tracen((w >> 32) & 0xFFFFFFFF); } }
fn ts_ops(op: i64) {
    if (op == 600) {                                  // put down the thing a of the satchel on top of the cell (b, c, d) -> 1 when it was put
        for (let mut i: i64 = 0; i < NSLOT; i += 1) { if (g_inv_n[i] > 0 && g_inv_id[i] == load(51)) { g_sel = i; break; } }
        g_face = 3; g_hit = at(load(52), load(53), load(54)); g_msg = 0;
        let ok: bool = g_inv_id[g_sel] == load(51) && (seed_kind(load(51)) != 0 ? sow_selected() : place_block());
        tracen(ok ? 1 : 0); tracen(g_msg); tracen(vox_get(load(52), load(53) + 1, load(54))); tracen(inv_count(load(51)));
    }
    if (op == 601) { g_bag_crate = ll_crate_use(load(51), load(52), load(53)); tracen(g_bag_crate); if (g_bag_crate >= 0) { open_bag(0); } }
    if (op == 602) { tracen(g_mode == M_BAG && g_bag_crate >= 0 && crate_swap_stack(g_bag_crate, load(51), load(52) != 0) ? 1 : 0); }          // (who fell with the crate open has none)
    if (op == 603) { if (g_mode == M_BAG) { close_bag(); } }
    if (op == 604) { g_msg = 0; let c: i64 = at(load(51), load(52), load(53)); let was: i64 = vox_get(load(51), load(52), load(53)); break_block(c); tracen(was); tracen(vox_get(load(51), load(52), load(53))); tracen(g_msg); }
    if (op == 605) {                                  // the things of the land that are awake (kind, cell, words), then what the lists hold
        let n: i64 = thing_near(g_px >> 8, g_pz >> 8, 400, load(51)); tracen(n);
        for (let mut i: i64 = 0; i < n; i += 1) { let t: i64 = thing_nth(i); tracen(thing_get(t, 0)); tracen(thing_get(t, 1)); tracen(thing_get(t, 2)); tracen(thing_get(t, 3)); ts_words(t); tracen(vox_get(thing_get(t, 1), thing_get(t, 2), thing_get(t, 3))); }
    }
    if (op == 606) {
        for (let mut i: i64 = 0; i < NSLOT; i += 1) { tracen(g_inv_id[i]); tracen(g_inv_n[i]); }
        for (let mut i: i64 = 0; i < NITEM; i += 1) { tracen(g_it_id[i]); tracen(g_it_id[i] != 0 ? g_it_n[i] : 0); }
    }
    if (op == 607) {                                  // the entries of the lists: number, step, cell, then (id, n) of its stacks, or what a light holds
        let mut n: i64 = 0; for (let mut u: i64 = 0; u < 64; u += 1) { if (st_on(u)) { n += 1; } } tracen(n);
        for (let mut u: i64 = 0; u < 64; u += 1) {
            if (!st_on(u)) { continue; }
            tracen(u); tracen(st_s[u]); tracen(st_x(u)); tracen(st_y(u)); tracen(st_z(u)); tracen(vox_get(st_x(u), st_y(u), st_z(u)));
            if (u < 24) { for (let mut q: i64 = u * 16; q < u * 16 + 16; q += 1) { tracen(g_cr_id[q]); tracen(g_cr_n[q]); } }
            else if (u < 32) { for (let mut q: i64 = (u - 24) * 48; q < (u - 24) * 48 + 48; q += 1) { tracen(g_bd_id[q]); tracen(g_bd_n[q]); } }
            else { tracen(g_f_k[u - 32]); tracen(g_f_t[u - 32]); tracen(g_f_a[u - 32]); tracen(g_f_b[u - 32]); tracen(g_f_c[u - 32]); }
        }
    }
    if (op == 608) { tracen(vox_ready()); tracen(g_sv_state); tracen(blob_info(bslot(), 2)); tracen(vox_saved()); tracen(g_time); tracen(st_pn); tracen(st_nn); tracen(g_msg); tracen(wd_get(g_wd_cur, WF_VER)); tracen(g_sv_n); tracen(st_next); tracen(st_hn); }
    if (op == 609) { lk_put_bundle(load(51), load(52), load(53), load(54), load(55)); }
    if (op == 610) { tracen(keg_blast(load(51), load(52), load(53))); }
    if (op == 611) { for (let mut y: i64 = load(52); y < load(52) + 12; y += 1) { vox_box(at(load(51), y, load(53)), at(load(51) + load(54) - 1, y, load(53) + load(55) - 1), y == load(52) ? B_BOARDS : 0, 0 - 1); } }      // a floor with air over it
    if (op == 612) { g_face = 3; g_hit = at(load(51), load(52), load(53)); g_msg = 0; tracen(do_use_target() ? 1 : 0); tracen(g_msg); tracen(vox_get(load(51), load(52), load(53))); }
    if (op == 613) { stations_scan(); tracen(make_one(load(51)) ? 1 : 0); tracen(g_msg); tracen(g_stn); }
    if (op == 614) { tracen(burning_near(load(51), load(52), load(53), load(54)) ? 1 : 0); tracen(hearth_near(load(51), load(52), load(53), load(54)) ? 1 : 0); tracen(nearest_bundle()); tracen(nb_x); tracen(nb_z); tracen(lights_to_snuff()); }
    if (op == 615) { thing_put(load(51), load(52), load(53), load(54), 1, 2, 3, load(55)); }
    if (op == 616) { let t: i64 = st_at(load(51), load(52), load(53), load(54)); tracen(t); if (t != 0) { ts_words(t); } }
    if (op == 617) { g_diff = ts_level; g_warm = WARM_MAX; g_bank = BANK_MAX; g_cr_next = g_time + 1000000; g_cr_next2 = g_time + 1000000; creatures_clear(false); fi_ps = FP_EMPTY; }      // nobody disturbs the count
    if (op == 618) { die(1); }
    if (op == 619) { for (let mut i: i64 = 0; i < NSLOT; i += 1) { if (g_inv_n[i] > 0) { tracen(g_inv_id[i]); } } }
    if (op == 620) { cls(0); vox_icon(load(51), 8, 8, 0); for (let mut y: i64 = 8; y < 16; y += 1) { for (let mut x: i64 = 8; x < 16; x += 1) { tracen(pget(x, y)); } } cursor(0 - 400, 0); tracen(item_name(load(51))); cursor(0 - 400, 0); tracen(item_use(load(51))); cursor(0 - 400, 0); tracen(item_source(load(51))); tracen(side_tex(load(51))); tracen(is_thing(load(51)) ? 1 : 0); tracen(placeable(load(51)) ? 1 : 0); }
    if (op == 622) { light_fire(load(51), load(52), load(53), load(54)); }
    if (op == 624) { let b: i64 = load(51); g_bd_on[b] = 1; g_bd_x[b] = load(52); g_bd_y[b] = load(53); g_bd_z[b] = load(54); st_s[ST_BD + b] = 0; for (let mut q: i64 = b * 48; q < b * 48 + 48; q += 1) { g_bd_id[q] = B_SLATE; g_bd_n[q] = STACK; } }          // a full bundle in hand, anywhere
    if (op == 623) { ts_said(load(51), 0); }
    if (op == 625) { ts_level = load(51); g_diff = ts_level; }
    if (op == 626) { drop_out(load(51), load(52), load(53), load(54), load(55)); }          // a heap on the ground
    if (op == 628) { g_px = load(51) * 256 + 128; g_py = load(52) * 256; g_pz = load(53) * 256 + 128; for (let mut u: i64 = 0; u < 64; u += 1) { if (st_on(u)) { tracen(u); tracen(st_s[u]); st_visit(u); } } }          // one arrives somewhere, and every entry is asked before the eye is there
    if (op == 627) { tracen(g_bag_crate); tracen(g_msg); tracen(g_mode); }
    if (op == 621) { let was: i64 = g_time; g_time += load(51); tracen(was); }
}
`;
let MORE = '';          // (another test's own commands, fn more_ops(op): setMore)
function instrument(src) {
  let out = src;
  out = mutate(out, 'fn wd_back() { title_view(); }', 'fn wd_back() { cls(1); }');          // (the turning world of the title is dear on the interpreter, and no business of this test)
  out = mutate(out, 'fn draw_title() {\n    title_view();', 'fn draw_title() {\n    cls(1);');
  out = L.instrument(out, 3);
  return mutate(out, '    cl_inner();\n    cl_check();', '    ts_ops(op);\n' + (MORE ? '    more_ops(op);\n' : '') + '    cl_inner();\n    cl_check();') + ST_OPS + MORE;
}

// ---- the host: what a machine keeps. Every write takes its time; a kill loses what was on its way ----
class Mem {
  constructor() { this.m = new Map(); this.slow = () => 0; this.gen = 0; }
  async wait() { const g = this.gen; for (let i = this.slow(); i >= 0; i--) await turn(); return g === this.gen; }
  async get(k) { await turn(); return { ok: true, v: this.m.has(k) ? this.m.get(k) : undefined }; }
  // (full: the store takes no more land. fails(): the status a write of the land is answered with, 0 when it works. landed(): called when something has reached the store)
  async put(k, v) { const st = /reg:/.test(k) ? (this.full ? 2 : (this.fails ? this.fails(k) : 0)) : 0; if (st) { await this.wait(); return st; } if (await this.wait()) { this.m.set(k, v); if (this.landed) this.landed(); } return 0; }
  async keys(p) { await turn(); return [...this.m.keys()].filter((k) => k.startsWith(p)); }
  async del(k) { if (await this.wait()) this.m.delete(k); return true; }
}
class Host {
  constructor() { this.be = new Mem(); this.bs = new L.BlobStore(); this.drv = null; this.slotDelay = null; }
}
async function boot(host, src, raw) {
  if (host.drv) host.drv.unbind();
  const s = new L.Sess(M);
  s.host = host; if (host.slotDelay) s.slotDelay = host.slotDelay;
  s.start(raw ? src : instrument(src || CART), 42, host.bs); s.setSlot(50, 0); M._ec_set_limits(2000000, 20000000, 256);          // (the budget of the console; a command the kill cut off is none of this run's)
  host.drv = new RS.RegionDriver(M, new RS.RegionStore(host.be, 'h:')); host.drv.bind();
  return s;
}
const KILLED = { killed: true };
let KILL_IN = null, WORST = { units: 0, op: 0 };          // (the dearest tick, and the driver's command in it)
const tk = async (s, mask) => {
  if (KILL_IN !== null && --KILL_IN < 0) { KILL_IN = null; throw KILLED; }
  const op = M.HEAP32[(M._ec_saves() >> 2) + 50], st = s.tick(mask || 0); if (s.units > WORST.units) WORST = { units: s.units, op }; if (s.host.drv) s.host.drv.poll(); await turn(); return st;
};
const run = async (s, n, mask) => { let st; for (let i = 0; i < n; i++) st = await tk(s, mask); return st; };
async function cmd(s, op, ...a) { s.cmd(op, ...a); return (await tk(s, 0)).extra || []; }
async function untilMode(s, mode, max) { let st = await tk(s, 0), n = 0; while (st.mode !== mode && n < (max || 4000)) { st = await tk(s, 0); n++; } if (st.mode !== mode) throw new Error('mode ' + mode + ' never came (' + st.mode + ')'); return st; }
const press = async (s, b, hold) => { await tk(s, bit(b)); return run(s, hold || 3, 0); };
async function toPlay(s) { await untilMode(s, 1); await run(s, 5, 0); await press(s, BTN.A, 4); await untilMode(s, 2, 6000); await cmd(s, 625, LEVEL); await run(s, 10, 0); await cmd(s, 617); }
async function kill(s, host) { s.kill(true); host.be.gen++; host.drv.unbind(); host.drv = null; await turn(); await turn(); }      // the process is gone: what was on its way is torn or never happened
async function go(s, x, y, z) {          // stands at (x, y, z) (a floor is there) when the land round it is made and its things are awake
  for (let i = 0; i < 900; i++) { s.cmd(120, x, y, z, 0, 0); await tk(s, 0); if (i > 4 && M._ec_vox_info(9) >= 64) break; }
  for (let i = 0; i < 600 && (await cmd(s, 608))[0] < 64; i++);
  await cmd(s, 617); await run(s, 20, 0);
}
async function save(s) {          // a save, and everything it waits for
  await cmd(s, 17);
  for (let i = 0; i < 400; i++) { const e = await cmd(s, 608); if (e[1] === 2 && (e[3] & 1) === 0) return true; if (e[1] === 2 && i > 90) return true; }
  return false;
}
const warm = async (s, n) => { for (; n > 0; n -= 1500) { await cmd(s, 617); await run(s, Math.min(n, 1500), 0); } };          // (time goes by and nobody freezes)
const settle = async (s) => { for (let i = 0; i < 3; i++) { await save(s); await run(s, 140, 0); } };          // every entry has gone its way into the land

// ---- the books: every item, wherever it lies ----
const wordsOf = (e, b) => { const w = []; for (let k = 0; k < 4; k++) { w.push(e[b + 2 * k] >>> 0, e[b + 2 * k + 1] >>> 0); } return w; };
const stacksOf = (w, from, n) => { const r = []; for (let k = 0; k < n; k++) { const h = w[from * 2 + (k >> 1)] >>> ((k & 1) * 16) & 65535; const c = (h >> 8) & 127; if (c) r.push([h & 255, c]); } return r; };
async function listsOf(s) {
  const e = await cmd(s, 607); let p = 1; const out = [];
  for (let i = 0; i < e[0]; i++) {
    const r = { u: e[p], step: e[p + 1], x: e[p + 2], y: e[p + 3], z: e[p + 4], v: e[p + 5], st: [] }; p += 6;
    if (r.u < 32) { const n = r.u < 24 ? 16 : 48; for (let q = 0; q < n; q++) if (e[p + 2 * q + 1] > 0) r.st.push([e[p + 2 * q], e[p + 2 * q + 1]]); p += 2 * n; r.kind = r.u < 24 ? 30 : 33; }
    else { r.k = e[p]; r.t = e[p + 1]; r.kind = 31; if (e[p + 2]) r.st.push([e[p + 2], e[p + 3]]); r.ready = e[p + 4]; p += 5; }
    out.push(r);
  }
  return out;
}
async function landOf(s, kind) {
  const e = await cmd(s, 605, kind || 0), out = [];
  for (let i = 0; i < e[0]; i++) { const b = 1 + i * 13; const w = wordsOf(e, b + 4); out.push({ kind: e[b], x: e[b + 1], y: e[b + 2], z: e[b + 3], w, v: e[b + 12], d: w[6] }); }
  return out;
}
// what the land holds within reach, by cell; then what the lists hold, which are right where both speak of a cell
const key = (r) => r.kind + ':' + r.x + ':' + r.y + ':' + r.z;
async function landInto(s, into) {
  const land = await landOf(s), e = await cmd(s, 121, 0, 0);          // (the land one came from leaves piece by piece: what is still awake there was read there, and may have moved since)
  for (const t of land) {
    if ((t.kind !== 30 && t.kind !== 31 && t.kind !== 33) || Math.abs(t.x - e[3]) > 110 || Math.abs(t.z - e[5]) > 110) continue;
    if (t.kind === 30 && t.v === K.B_CRATE) into.crates.add(key(t));          // (a crate is where its block stands: one that was broken has its thing until the save is written)
    into.set(key(t) + '/' + (t.kind === 33 ? t.w[6] : 0), t.kind === 30 ? stacksOf(t.w, 0, 16) : (t.kind === 33 ? stacksOf(t.w, 0, 12) : ((t.w[4] & 255) ? [[t.w[4] & 255, (t.w[4] >>> 8) & 255]] : [])));
  }
  return into;
}
async function listsInto(s, into) {
  const lists = (await listsOf(s)).filter((x) => x.u !== 15);
  for (const r of lists) { for (const k of [...into.keys()]) if (k.startsWith(key(r) + '/')) into.delete(k); into.set(key(r) + '/L', r.st); if (r.kind === 30 && r.v >= 0) into.crates[r.v === K.B_CRATE ? 'add' : 'delete'](key(r)); }
  return lists;
}
async function bodyOf(s) { const e = await cmd(s, 606), r = []; for (let i = 0; i < 32; i++) if (e[2 * i + 1] > 0) r.push([e[2 * i], e[2 * i + 1]]); return r; }
const sum = (lists) => { const t = {}; for (const st of lists) for (const [id, n] of st) t[id] = (t[id] || 0) + n; return t; };
const same = (a, b, ids) => ids.every((i) => (a[i] || 0) === (b[i] || 0));
const show = (t, ids) => ids.map((i) => i + ':' + (t[i] || 0)).join(' ');
function books() { const m = new Map(); m.crates = new Set(); return m; }
async function countHere(s) { const b = await landInto(s, books()); await listsInto(s, b); return sum([...b.values(), await bodyOf(s)]); }

const FLOOR = 50;          // (high over the land: nothing of the land is in the way)
async function floor(s, x, z, w, d) { await cmd(s, 611, x, FLOOR, z, w, d); }
const give = (s, slot, id, n) => cmd(s, 4, slot, id, n);
const put = async (s, id, x, z) => { const e = await cmd(s, 600, id, x, FLOOR, z); return { ok: e[0] === 1, msg: e[1], v: e[2], left: e[3] }; };
const at616 = async (s, kind, x, z) => { const e = await cmd(s, 616, kind, x, FLOOR + 1, z); return e[0] ? { id: e[0], w: wordsOf(e, 1) } : null; };
async function fresh(src, o) { const host = new Host(); const s = await boot(host, src); await toPlay(s); const e = await cmd(s, 121, 0, 0); const bx = e[3], bz = e[5]; const g = { host, s, bx, bz }; if (!o || !o.bare) { await floor(s, bx - 12, bz - 12, 24, 24); await go(s, bx, FLOOR + 1, bz); for (let i = 0; i < 24; i++) await give(s, i, 0, 0); } return g; }

// ================================================================ numbers
async function numbersSection() {
  section('numbers');
  check(K.I_FIRST === 128 && K.I_LAST === 146 && K.I_RESIN === 129 && K.I_BUCKET === 140 && K.I_KALE === 146, 'the nineteen things of the satchel are 128 to 146');
  const g = await fresh(CART, { bare: true }); const bad = [];
  const old = [];
  for (let id = 1; id < 148; id++) {
    const e = await cmd(g.s, 620, id); const pic = e.slice(0, 64), thing = e[68] === 1;
    if (thing !== (id >= 128 && id <= 146)) bad.push('is_thing ' + id);
    if (thing && (pic.every((c) => c === pic[0]) || e[64] + 400 < 8 || e[69] === 1)) bad.push('picture, name or placeable ' + id);
    if (thing && e[67] !== 2 + id - 80) bad.push('texture ' + id);
    if (id >= 61 && id <= 66 && pic.some((c) => c !== 0)) bad.push('61 to 66 still have a picture: ' + id);
    if (id >= 48 && id <= 60 && (pic.every((c) => c === pic[0]) || thing || e[69] !== 1)) bad.push('a belt, the spout or a part of a cord without a picture, or not to be placed: ' + id);
    old.push(e);
  }
  check(bad.length === 0, 'names, uses, pictures and is_thing for 1 to 147 (' + bad.slice(0, 5).join('; ') + ')');
  // against the game of yesterday: the same words, the same pictures, the same digging for every number
  // (the line of use of clinker, 100, and of the bell, 113, says more since the slag and the cords: not asked)
  const same = (s, id) => { if (id !== 100 && id !== 113) return s; const a = JSON.parse(s); a[1] = 0; return JSON.stringify(a); };
  { const said = []; for (let id = 1; id < 148; id++) if (id < 48 || id > 66) said.push([id, JSON.stringify(await cmd(g.s, 623, id))]); await cmd(g.s, 64, 0); const isle = []; for (const [id] of said) isle.push(JSON.stringify(await cmd(g.s, 623, id)));
    const h = new Host(), o = await boot(h, older(OLDGAME), true); await untilMode(o, 1); await run(o, 5, 0); await press(o, BTN.A, 4); await untilMode(o, 2, 6000); const other = [];
    for (const [id, v] of said) { const w = JSON.stringify(await cmd(o, 652, id)); if (same(w, id) !== same(v, id) && id !== 147) other.push(id + ': ' + v + ' was ' + w); } await cmd(o, 64, 0); said.forEach(([id], i) => { said[i].push(i); });
    for (const [id, , i] of said) { const w = JSON.stringify(await cmd(o, 652, id)); if (same(w, id) !== same(isle[i], id) && id !== 147) other.push('island ' + id + ': ' + isle[i] + ' was ' + w); }
    const names = new Set(said.map((x) => JSON.parse(x[1])[0])).size; if (names < 70) other.push('only ' + names + ' different names: nothing was compared');
    check(other.length === 0, 'name, use, source, picture, hardness, tool, what it leaves, fuel, food and seed of ' + said.length + ' numbers are those of the game of yesterday, in the Long Land and on the islands (' + other.length + ': ' + other.slice(0, 3).join('; ') + ')');
    h.drv.unbind(); g.s = await boot(g.host); await toPlay(g.s); }
  // the block holds the old numbers, and they come back as the new ones
  await give(g.s, 3, K.I_BRONZE, 7); await save(g.s);
  const b = g.host.bs.best(3).bytes, w32 = (i) => b[i * 4] | (b[i * 4 + 1] << 8) | (b[i * 4 + 2] << 16) | (b[i * 4 + 3] << 24);
  check(w32(22 + 6) === 54 && w32(23 + 6) === 7 && w32(1) === 4 && w32(1900 + 14) === 100 + K.LL_NEWEST, 'a save holds BRONZE as 54, as every save before it; header version 4, the number of the world ' + (100 + K.LL_NEWEST));
  await kill(g.s, g.host); const s2 = await boot(g.host); await toPlay(s2);
  const inv = await bodyOf(s2); check(inv.some(([i, n]) => i === K.I_BRONZE && n === 7), 'read again it is ' + K.I_BRONZE + ' (' + JSON.stringify(inv) + ')');
  g.host.drv.unbind();
}

// ================================================================ basics
async function basicsSection() {
  section('basics');
  const g = await fresh(); const { s, bx, bz } = g;
  // a crate
  await give(s, 0, K.B_CRATE, 50); await give(s, 1, K.I_RESIN, 30); await give(s, 2, K.I_TIN, 50); await give(s, 3, K.I_TIN, 20);
  let r = await put(s, K.B_CRATE, bx + 3, bz + 3); check(r.ok && r.v === K.B_CRATE && r.left === 49, 'a crate is set');
  let t = await at616(s, 30, bx + 3, bz + 3); check(t && t.w.every((x) => x === 0), 'it is a thing of the land (kind 30), empty');
  let e = await cmd(s, 601, bx + 3, FLOOR + 1, bz + 3); check(e[0] >= 0, 'USE opens it');
  await cmd(s, 602, 1, 1); await cmd(s, 602, 2, 1); await cmd(s, 602, 3, 1); await cmd(s, 603);
  t = await at616(s, 30, bx + 3, bz + 3); check(t && stacksOf(t.w, 0, 16).length === 0 && (t.w[0] & 32768) !== 0, 'filled, it is in hand: the land does not say so yet, and is marked');
  check((await listsOf(s)).some((x) => x.u < 24 && x.st.length === 3 && x.step === 0), 'the list holds what was put in');
  await settle(s);
  t = await at616(s, 30, bx + 3, bz + 3); check(t && JSON.stringify(stacksOf(t.w, 0, 16)) === JSON.stringify([[K.I_RESIN, 30], [K.I_TIN, 50], [K.I_TIN, 20]]) && (t.w[0] & 32768) === 0, 'after the saves it lies in the land, and nothing is in hand any more');
  check((await listsOf(s)).filter((x) => x.u < 32).length === 0, 'the lists are empty');
  e = await cmd(s, 604, bx + 3, FLOOR + 1, bz + 3); check(e[1] === K.B_CRATE && e[2] === K.M_CRATE_FULL, 'a crate with things in it cannot be broken');
  await cmd(s, 601, bx + 3, FLOOR + 1, bz + 3); for (let k = 0; k < 3; k++) await cmd(s, 602, k, 0); await cmd(s, 603);
  e = await cmd(s, 604, bx + 3, FLOOR + 1, bz + 3); check(e[1] === 0, 'emptied it can');
  await run(s, 60, 0);
  check((await cmd(s, 14, 0, 0, 0, K.I_TIN))[1] === 70, 'and everything is back in the satchel');
  await settle(s); check(!(await at616(s, 30, bx + 3, bz + 3)), 'the thing of the land is gone with it');
  // more than the lists held: 40 crates, 60 lamps
  for (let i = 0; i < 40; i++) { if (i % 20 === 0) { await give(s, 0, K.B_CRATE, 50); await give(s, 4, K.B_LAMP, 50); await give(s, 5, K.B_LAMP, 50); } const q = await put(s, K.B_CRATE, bx - 11 + (i % 20), bz - 11 + Math.floor(i / 20)); if (!q.ok) check(false, 'crate ' + i + ' ' + JSON.stringify(q)); }
  for (let i = 0; i < 60; i++) { const q = await put(s, K.B_LAMP, bx - 11 + 2 * (i % 11), bz - 8 + 2 * Math.floor(i / 11)); if (!q.ok) check(false, 'lamp ' + i + ' ' + JSON.stringify(q)); }
  const land = await landOf(s); check(land.filter((x) => x.kind === 30).length === 40 && land.filter((x) => x.kind === 31).length === 60, '40 crates and 60 lamps stand (the lists held 15 and 32)');
  // a hearth and a kiln
  await give(s, 6, K.I_KINDLING, 20); await give(s, 7, K.B_BOARDS, 50); await give(s, 8, K.B_HEARTH, 3); await give(s, 9, K.B_KILN, 2); await give(s, 10, K.I_CLAY, 40); await cmd(s, 6, 7);
  await put(s, K.B_HEARTH, bx + 4, bz + 4); e = await cmd(s, 612, bx + 4, FLOOR + 1, bz + 4); check(e[2] === K.B_HEARTH_LIT, 'a hearth is lit');
  await run(s, 70, 0); let h = await at616(s, 31, bx + 4, bz + 4); const now = (await cmd(s, 608))[4];
  check(h && (h.w[0] & 7) === 1 && h.w[2] > now && h.w[2] <= now + 2400, 'it is a thing of the land with the hour it goes out');
  e = await cmd(s, 614, bx + 2, FLOOR + 1, bz + 2, 6); check(e[0] === 1 && e[1] === 1, 'it warms');
  await cmd(s, 6, 7); await cmd(s, 622, bx + 4, FLOOR + 1, bz + 4, K.B_HEARTH); await run(s, 70, 0); let h2 = await at616(s, 31, bx + 4, bz + 4); check(h2.w[2] === h.w[2] + 2400, 'fed, it burns 40 seconds longer (' + h.w[2] + ', ' + h2.w[2] + ')');
  await put(s, K.B_KILN, bx + 1, bz + 2); await cmd(s, 6, 7); e = await cmd(s, 612, bx + 1, FLOOR + 1, bz + 2); check(e[2] === K.B_KILN_LIT, 'a kiln is lit');
  const rec = (out) => { const m = /const REC: i64\[\d+\] = \[([^\]]*)\]/.exec(CART)[1].split(',').map((x) => x.trim()); for (let q = 0; q * 9 < m.length; q++) if (m[q * 9] === out) return q; return -1; };
  await go(s, bx, FLOOR + 1, bz);
  const clay0 = (await cmd(s, 14, 0, 0, 0, K.I_CLAY))[1];
  e = await cmd(s, 613, rec('B_BRICKS')); check(e[0] === 1 && (await cmd(s, 14, 0, 0, 0, K.I_CLAY))[1] === clay0 - 2, 'work is given to the kiln (' + JSON.stringify(e) + ')');
  e = await cmd(s, 613, rec('B_BRICKS')); check(e[0] === 0 && (await cmd(s, 14, 0, 0, 0, K.I_CLAY))[1] === clay0 - 2, 'a second time it is busy, and takes nothing (' + JSON.stringify(e) + ')');
  await settle(s); let kl = await at616(s, 31, bx + 1, bz + 2); check(kl && (kl.w[4] & 255) === K.B_BRICKS && ((kl.w[4] >>> 8) & 255) === 2, 'the work lies in the land (' + JSON.stringify(kl && kl.w) + ')');
  await run(s, 1700, 0); check((await cmd(s, 14, 0, 0, 0, K.B_BRICKS))[1] === 2, 'it is handed over when it is done');
  await settle(s); await run(s, 900, 0); await settle(s); kl = await at616(s, 31, bx + 1, bz + 2); e = await cmd(s, 14, bx + 1, FLOOR + 1, bz + 2, 0); check(!kl && e[0] === K.B_KILN, 'the cold kiln with nothing in it is no thing of the land any more (' + JSON.stringify([kl && kl.w, e[0]]) + ')');
  await run(s, 1500, 0); h = await at616(s, 31, bx + 4, bz + 4); e = await cmd(s, 14, bx + 4, FLOOR + 1, bz + 4, 0); check(!h && e[0] === K.B_HEARTH, 'the hearth has burnt down (' + e[0] + ')');
  // crops: a rushlight near, a seed, a minute
  await cmd(s, 16, bx - 2, FLOOR, bz + 3, K.B_LOAM); await give(s, 11, K.I_SEED_A, 3);
  r = await put(s, K.I_SEED_A, bx - 2, bz + 3); check(r.ok && r.v === K.B_SPROUT && r.left === 2, 'a seed is sown in the Long Land, in the light of a lamp (' + JSON.stringify(r) + ')');
  await run(s, 3590, 0); e = await cmd(s, 14, bx - 2, FLOOR + 1, bz + 3, 0); const early = e[0]; await run(s, 30, 0); e = await cmd(s, 14, bx - 2, FLOOR + 1, bz + 3, 0);
  check(early === K.B_SPROUT && e[0] === K.B_ASHROOT && !(await at616(s, 32, bx - 2, bz + 3)), 'after 3,600 ticks it is ripe, and no thing any more (' + early + ', ' + e[0] + ')');
  const had = (await cmd(s, 14, 0, 0, 0, K.I_SEED_A))[1]; await cmd(s, 604, bx - 2, FLOOR + 1, bz + 3); await run(s, 60, 0);
  check((await cmd(s, 14, 0, 0, 0, K.I_SEED_A))[1] === had + 1, 'picked, it gives a seed back');
  // a bundle
  const before = await countHere(s); await cmd(s, 618); await run(s, 4, 0);
  let lb = (await listsOf(s)).filter((x) => x.kind === 33); check(lb.length === 1, 'who falls leaves a bundle (in hand: it is in the block first)');
  await untilMode(s, 2, 3000); await cmd(s, 617); await run(s, 10, 0);
  let nb = await cmd(s, 614, 0, 0, 0, 1); check(nb[2] >= 0 && Math.abs(nb[3] - bx) < 8 && Math.abs(nb[4] - bz) < 8, 'the mark leads there');
  await settle(s); const c2 = lb[0]; await go(s, c2.x + 6, FLOOR + 1, c2.z); await settle(s);
  check((await listsOf(s)).filter((x) => x.kind === 33).length === 0 && (await landOf(s, 33)).length > 0, 'it lies in the land (kind 33, ' + (await landOf(s, 33)).length + ' parts)');
  nb = await cmd(s, 614, 0, 0, 0, 1); check(nb[2] >= 0 && nb[3] === c2.x && nb[4] === c2.z, 'the mark still leads there');
  await cmd(s, 120, c2.x, FLOOR + 1, c2.z, 0, 0); await run(s, 30, 0);
  const after = await countHere(s); const ids = [...new Set([...Object.keys(before), ...Object.keys(after)])].map(Number);
  check(same(before, after, ids) && (await cmd(s, 606)).length > 0, 'touched, everything is back (' + show(before, ids) + ' | ' + show(after, ids) + ')');
  await settle(s); check((await landOf(s, 33)).length === 0 && (await cmd(s, 614, 0, 0, 0, 1))[2] < 0, 'and nothing of it is left in the land, nor a mark');
  // a bundle that is buried comes up, also over the border of a piece, and one that loses its ground sinks; whole
  { const ex = ((bx >> 4) << 4) + 15, ez = bz - 4, lie = async () => { const t = await landOf(s, 33); return t.length ? [t[0].x, t[0].y, t[0].z, t.length, t[0].v, JSON.stringify(t.map((q) => stacksOf(q.w, 0, 12)))] : []; };
    for (let dx = -3; dx < 5; dx++) for (let dz = -3; dz < 4; dz++) await cmd(s, 16, ex + dx, FLOOR + 1, ez + dz, 0);
    for (let i = 0; i < 14; i++) await cmd(s, 609, 200 + i, 7 + i, ex, FLOOR + 1, ez); await settle(s); const a = await lie();
    for (let dx = -2; dx < 1; dx++) for (let dz = -2; dz < 3; dz++) for (let y = 1; y < 12; y++) await cmd(s, 16, ex + dx, FLOOR + y, ez + dz, K.B_SLATE); await run(s, 80, 0); const hand = (await listsOf(s)).filter((x) => x.kind === 33); await settle(s); const b = await lie();
    check(hand.length === 2 && hand.filter((x) => x.st.length === 0 && x.x === ex && x.z === ez).length === 1 && hand.filter((x) => x.st.length === 14 && x.x > ex).length === 1, 'it moves as two entries of one block: an empty one where it lay, a full one where it lies now (' + JSON.stringify(hand.map((x) => [x.u, x.step, x.x, x.y, x.z, x.st.length])) + ')');
    check(a.length && a[0] === ex && a[3] === 2 && b.length && b[0] > ex && b[4] === 0 && b[5] === a[5], 'a bundle of two parts that is buried at the border of a piece lies beside the rock afterwards, whole (' + JSON.stringify([a.slice(0, 5), b.slice(0, 5)]) + ')');
    await cmd(s, 16, b[0], b[1] - 1, b[2], 0); await run(s, 40, 0); await settle(s); const c = await lie(); check(c.length && c[1] < b[1] && c[5] === b[5], 'where its ground is dug away it sinks (' + JSON.stringify(c.slice(0, 5)) + ')'); }
  g.host.drv.unbind();
}

// ================================================================ a seedling that is taken away: by the hand, by running water, by a keg (and a rushlight the water takes)
async function washedSection() {
  section('washed');
  const gone = async (src, how) => {
    LEVEL = 1; const g = await fresh(src), { s, host, bx, bz } = g; await give(s, 1, K.B_LAMP, 1); await put(s, K.B_LAMP, bx + 4, bz + 7); await cmd(s, 16, bx + 4, FLOOR, bz + 4, K.B_LOAM); await give(s, 0, K.I_SEED_A, 1); const sown = await put(s, K.I_SEED_A, bx + 4, bz + 4);
    await give(s, 2, K.B_RUSH, 1); await put(s, K.B_RUSH, bx + 3, bz + 2); await cmd(s, 120, bx - 9, FLOOR + 1, bz - 9, 0, 0);
    if (how === 'the hand') await cmd(s, 604, bx + 4, FLOOR + 1, bz + 4); else if (how === 'running water') await cmd(s, 16, bx + 1, FLOOR + 1, bz + 3, K.B_WATER); else await cmd(s, 610, bx + 4, FLOOR + 1, bz + 6);
    await run(s, how === 'running water' ? 160 : 4, 0); const t = await countHere(s), crops = (await landOf(s, 32)).length, lights = (await landOf(s, 31)).filter((x) => x.v !== K.B_LAMP && x.v !== K.B_RUSH).length; host.drv.unbind();
    return { ok: sown.ok && (t[K.I_SEED_A] || 0) === 1 && crops === 0 && lights === 0, seeds: t[K.I_SEED_A] || 0, crops, lights };
  };
  for (const how of ['the hand', 'running water', 'a keg']) { const q = await gone(CART, how); check(q.ok, 'a seedling that ' + how + ' takes gives its seed back, and is no thing of the land from then on (' + JSON.stringify(q) + ')'); }
  const c = await gone(mutate(CART, 'st_washed(was, x, y, z, now == B_RUN);', ''), 'running water'); control(!c.ok, 'water that says nothing to the seedling it takes (' + JSON.stringify(c) + ')');
}

// ================================================================ a full piece of land
async function fullSection() {
  section('full');
  const g = await fresh(); const { s, bx, bz } = g; const px = bx >> 4 << 4, pz = bz >> 4 << 4;
  await floor(s, px, pz, 16, 16); await go(s, px + 8, FLOOR + 1, pz + 8);
  const mine = (await landOf(s)).filter((t) => t.x >> 4 === px >> 4 && t.z >> 4 === pz >> 4).length;
  for (let i = mine; i < 64; i++) await cmd(s, 615, 200, px + (i % 16), 5, pz + (i >> 4), 0);
  await give(s, 0, K.B_CRATE, 3); await give(s, 1, K.B_LAMP, 3); await give(s, 2, K.B_RUSH, 3); await give(s, 3, K.I_SEED_A, 3); await give(s, 4, K.B_HEARTH, 1); await give(s, 5, K.I_KINDLING, 2); await give(s, 6, K.B_BOARDS, 5);
  await cmd(s, 16, px + 3, FLOOR, pz + 3, K.B_LOAM); await cmd(s, 16, px + 3, FLOOR + 1, pz + 5, K.B_LAMP);
  const before = await countHere(s);
  for (const [id, n] of [[K.B_CRATE, 'crate'], [K.B_LAMP, 'lamp'], [K.B_RUSH, 'rushlight']]) { const r = await put(s, id, px + 2, pz + 2); check(!r.ok && r.msg === K.M_LAND_FULL && r.v === 0 && r.left === 3, 'a piece with 64 things refuses a ' + n + ' with a sentence, sets no block and takes nothing (' + JSON.stringify(r) + ')'); }
  await cmd(s, 300); const r = await put(s, K.I_SEED_A, px + 3, pz + 3); check(r.v === 0 && r.left === 3, 'nor a seed (' + JSON.stringify(r) + ')');
  let e = await put(s, K.B_HEARTH, px + 5, pz + 5); e = await cmd(s, 612, px + 5, FLOOR + 1, pz + 5); check(e[1] === K.M_LAND_FULL && e[2] === K.B_HEARTH && (await cmd(s, 14, 0, 0, 0, K.I_KINDLING))[1] === 2, 'nor is a hearth lit: no kindling is used (' + JSON.stringify(e) + ')');
  // what has to go somewhere goes next door: a bundle of a full piece stays in the list, works from there, and what fits nowhere else is laid in the next piece
  await cmd(s, 618); await run(s, 4, 0); await untilMode(s, 2, 3000); await go(s, px + 8, FLOOR + 1, pz + 8); await run(s, 20, 0);
  await settle(s); const after = await countHere(s); const ids = [...new Set([...Object.keys(before), ...Object.keys(after)])].map(Number).filter((i) => i !== K.B_HEARTH);
  check(same(before, after, ids), 'a bundle in a full piece: nothing is lost (' + show(before, ids) + ' | ' + show(after, ids) + ')');
  // one step into the next piece it goes
  await floor(s, px + 16, pz, 16, 16); await give(s, 0, K.B_CRATE, 3); const q = await put(s, K.B_CRATE, px + 17, pz + 2); check(q.ok, 'a step farther, in the next piece, the crate stands');
  g.host.drv.unbind();
  // somebody fills crate after crate, one every second and a half, with a store that takes its time: there is always a hand free (the saves that empty the hands come by themselves)
  { const q = await fresh(), t = q.s, at = (i) => [q.bx - 11 + 2 * (i % 10), q.bz - 11 + 2 * Math.floor(i / 10)]; for (let i = 0; i < 40; i++) { if (i % 20 === 0) await give(t, 0, K.B_CRATE, 50); await put(t, K.B_CRATE, ...at(i)); } await give(t, 0, 0, 0); await settle(t); q.host.be.slow = () => 30; t.slotDelay = () => 31; let refused = 0;
    for (let i = 0; i < 40; i++) { await give(t, 5, K.I_RESIN, 50); const e = await cmd(t, 601, at(i)[0], FLOOR + 1, at(i)[1]); if (e[0] < 0) refused++; else { await cmd(t, 602, 5, 1); await cmd(t, 603); } await run(t, 86, 0); if (i % 15 === 0) await cmd(t, 617); }
    const c = (await countHere(t))[K.I_RESIN]; check(refused === 0 && c === 2000, 'forty crates filled in a minute, one after the other: none is refused (' + refused + ', ' + c + ')'); q.host.drv.unbind(); }
  // the files of the land cannot be stored any more (the card is full), the game's block still can: what one puts into crates stays in the block, and when no hand is free a crate will not open, rather than forget one
  const sick = async (src) => {
    const q = await fresh(src), t = q.s; await give(t, 0, K.B_CRATE, 40); for (let i = 0; i < 30; i++) await put(t, K.B_CRATE, q.bx - 11 + (i % 20), q.bz - 11 + Math.floor(i / 20) * 2); for (let i = 1; i < 24; i++) await give(t, i, K.I_RESIN, 50); await settle(t);
    q.host.be.full = true; await cmd(t, 16, q.bx, 20, q.bz, K.B_SLATE); let opened = 0, msg = 0;
    for (let i = 0; i < 30; i++) { const e = await cmd(t, 601, q.bx - 11 + (i % 20), FLOOR + 1, q.bz - 11 + Math.floor(i / 20) * 2); if (e[0] >= 0) { opened++; await cmd(t, 602, 1 + i % 23, 1); await cmd(t, 603); } else msg = (await cmd(t, 608))[7]; if (i % 3 === 2) { await cmd(t, 17); await run(t, 200, 0); } if (i < 22) await give(t, 1 + i % 23, 0, 0); }
    await cmd(t, 17); await run(t, 300, 0); const had = (await countHere(t))[K.I_RESIN]; await kill(t, q.host); q.host.be.full = false; const u = await boot(q.host, src); await toPlay(u); const now = (await countHere(u))[K.I_RESIN] || 0; q.host.drv.unbind(); return { opened, msg, had, now };
  };
  const k1 = await sick(CART); check(k1.opened >= 22 && k1.opened < 30 && (k1.msg === K.M_ST_WAIT || k1.msg === K.M_ST_SICK) && k1.now === k1.had, 'a card that takes no more land: ' + k1.opened + ' crates can be used, then it says so; after a battery that dies everything is there (' + JSON.stringify(k1) + ')');
  const k2 = await sick(mutate(CART, '(!st_on(u) || st_s[u] >= 4)', '(!st_on(u) || st_s[u] >= 3)')); control(k2.now < k2.had, 'entries that go before their time although the land is not stored (' + JSON.stringify(k2) + ')');
  const bad = await (async () => { const g2 = await fresh(mutate(CART, 'id == B_CRATE && !st_crate_new(x, y, z)', 'id == B_CRATE && !st_crate_new(x, y, z) && false')); const x = g2.bx >> 4 << 4, z = g2.bz >> 4 << 4; await floor(g2.s, x, z, 16, 16); await go(g2.s, x + 8, FLOOR + 1, z + 8); for (let i = 0; i < 64; i++) await cmd(g2.s, 615, 200, x + (i % 16), 5, z + (i >> 4), 0); await give(g2.s, 0, K.B_CRATE, 3); const w = await put(g2.s, K.B_CRATE, x + 2, z + 2); g2.host.drv.unbind(); return w; })();
  control(bad.ok, 'a crate that is set although the land holds no more');
}

// ================================================================ a crate that stays open
async function openSection() {
  section('open');
  const ids = [K.I_TIN, K.I_RESIN, K.I_SILK];
  const look = async (src, level, wait, way) => {
    LEVEL = level; const g = await fresh(src); let { s } = g; const { host, bx, bz } = g;
    await give(s, 23, K.B_CRATE, 1); await put(s, K.B_CRATE, bx + 2, bz + 2); await give(s, 23, 0, 0); await settle(s); await give(s, 0, K.I_TIN, 50); await give(s, 1, K.I_RESIN, 50); await cmd(s, 6, 0);
    await cmd(s, 612, bx + 2, FLOOR + 1, bz + 2); await run(s, 10, 0); const mode = (await tk(s, 0)).mode; await press(s, BTN.Y, 3);          // TIN goes across
    await warm(s, wait); const at = await cmd(s, 627);
    if (way === 'put') { await press(s, 1, 3); await press(s, BTN.Y, 3); } else { for (let q = 0; q < 4; q++) await press(s, 2, 3); await press(s, BTN.Y, 3); }          // RESIN goes across, too; or TIN comes back
    const body = sum([await bodyOf(s)]); await press(s, BTN.B, 5); await settle(s); const c = await countHere(s); await kill(s, host); s = await boot(host, src); await toPlay(s); await settle(s); const d = await countHere(s); host.drv.unbind();
    return { ok: mode === 6 && at[0] >= 0 && (way === 'put' ? !body[K.I_RESIN] : body[K.I_TIN] === 50) && [c, d].every((x) => (x[K.I_TIN] || 0) === 50 && (x[K.I_RESIN] || 0) === 50), c, d };
  };
  for (const [level, wait] of QUICK ? [[1, 4200]] : [[1, 1300], [1, 4200], [1, 9000], [2, 4200]]) for (const way of ['put', 'take']) {
    const q = await look(CART, level, wait, way); check(q.ok, (level === 1 ? 'NORMAL' : 'HARSH') + ': a crate that stays open for ' + Math.round(wait / 60) + ' seconds, then one more stack ' + (way === 'put' ? 'in' : 'out') + ': TIN ' + show(q.c, ids) + ', read again ' + show(q.d, ids)); }
  { const q = await look(mutate(mutate(mutate(CART, '(u == g_bag_crate && s > 3)) { return; }', 'false) { return; }'), 'st_on(u) && u != g_bag_crate)', 'st_on(u))'), '(g_cr_on[g_bag_crate] == 0 || vox_get(', '(vox_get('), 1, 4200, 'put'); control(!q.ok && (q.c[K.I_RESIN] || 0) !== 50, 'an open crate that is let go like any other (' + show(q.c, ids) + ', read again ' + show(q.d, ids) + ')'); }
  // one falls while a crate is open, wakes, and opens the satchel a second or more than a minute later
  const fall = async (src, later, way) => {
    LEVEL = 1; const g = await fresh(src); const { s, host, bx, bz } = g; await give(s, 23, K.B_CRATE, 1); await put(s, K.B_CRATE, bx + 2, bz + 2); await give(s, 23, 0, 0); await settle(s); await give(s, 0, K.I_TIN, 50); await give(s, 1, K.I_SILK, 20); await cmd(s, 6, 0);
    await cmd(s, 612, bx + 2, FLOOR + 1, bz + 2); await run(s, 10, 0); await press(s, BTN.Y, 3); const open = (await cmd(s, 627))[0]; await cmd(s, 618); await untilMode(s, 2, 6000); await cmd(s, 617); await give(s, 0, K.I_RESIN, 50); await warm(s, later);
    await press(s, BTN.START, 5); await press(s, BTN.A, 5); const at = await cmd(s, 627);
    if (way === 'put') await press(s, BTN.Y, 3); else { for (let q = 0; q < 4; q++) await press(s, 2, 3); await press(s, BTN.Y, 3); }
    await press(s, BTN.B, 5); await go(s, bx, FLOOR + 1, bz); await settle(s); const c = await countHere(s); host.drv.unbind(); return { ok: open >= 0 && at[0] === -1 && at[2] === 6 && c[K.I_TIN] === 50 && c[K.I_RESIN] === 50 && c[K.I_SILK] === 20, c, at };
  };
  for (const [later, way] of QUICK ? [[4200, 'put']] : [[60, 'put'], [4200, 'put'], [4200, 'take']]) { const q = await fall(CART, later, way); check(q.ok, 'who falls with a crate open wakes with the satchel alone, ' + Math.round(later / 60) + ' seconds later, too (' + show(q.c, ids) + ', ' + JSON.stringify(q.at) + ')'); }
  { const q = await fall(mutate(mutate(CART, '    g_bag_crate = -1; g_bag_lift = -1;\n    g_mode = M_DEAD;', '    g_mode = M_DEAD;'), '    if (g_mode != M_BAG) { g_bag_crate = 0 - 1; }', '    '), 60, 'put'); control(!q.ok, 'a fall that leaves the crate open (' + JSON.stringify(q.at) + ')'); }
  // a keg takes the crate one looks into: the crate closes, what was in it lies there
  { LEVEL = 1; const g = await fresh(); const { s, host, bx, bz } = g; await give(s, 23, K.B_CRATE, 1); await put(s, K.B_CRATE, bx + 5, bz + 5); await give(s, 23, 0, 0); await give(s, 0, K.I_TIN, 50); await give(s, 1, K.I_RESIN, 50); await cmd(s, 6, 0);
    await cmd(s, 612, bx + 5, FLOOR + 1, bz + 5); await run(s, 10, 0); await press(s, BTN.Y, 3); await cmd(s, 610, bx + 6, FLOOR + 1, bz + 5); await run(s, 2, 0); const at = await cmd(s, 627); await press(s, 1, 3); await press(s, BTN.Y, 3); await cmd(s, 617); await settle(s); const c = await countHere(s);
    check(at[0] === -1 && at[2] === 2 && c[K.I_TIN] === 50 && c[K.I_RESIN] === 50, 'a keg blows the crate away one looks into: it closes, and nothing is lost (' + JSON.stringify(at) + ' ' + show(c, ids) + ')'); host.drv.unbind(); }
}

// ================================================================ writes that fail, and a battery that dies at every moment at which something has reached the store
const copyOf = (host) => ({ m: new Map(host.be.m), slots: host.bs.slots.map((x) => ({ a: x.a, b: x.b })) });
const hostFrom = (c) => { const h = new Host(); h.be.m = new Map(c.m); h.bs.slots = c.slots.map((x) => ({ a: x.a, b: x.b })); return h; };
const film = (host) => { const pics = []; const snap = () => pics.push(copyOf(host)); host.be.landed = snap; host.bs.landed = (slot) => { if (slot === 3) snap(); }; return pics; };
// the program starts again from what the store held then: what is there, at once and after everything has gone its way?
async function countFrom(src, pic, at, ids, want) {
  const host = hostFrom(pic); const s = await boot(host, src); await toPlay(s); await go(s, at[0], FLOOR + 1, at[1]); const a = await countHere(s); await settle(s); const b = await countHere(s); host.drv.unbind();
  return same(a, want, ids) && same(b, want, ids) ? null : show(a, ids) + (same(a, b, ids) ? '' : ' then ' + show(b, ids));
}
// Crates, a bundle that is taken up, a fall, a bundle that is taken up again, a kiln given work: all that goes between the satchel and the land, with saves between. `faults(host)` says which writes fail
async function journey(src, faults, every) {
  LEVEL = 1; const g = await fresh(src), { s, host, bx, bz } = g; const ids = [K.I_RESIN, K.I_TIN, K.I_COPPER, K.I_SILK, K.I_SHARD];
  await give(s, 0, K.B_CRATE, 3); for (let i = 0; i < 3; i++) await put(s, K.B_CRATE, bx - 6 + 3 * i, bz - 5); await give(s, 0, 0, 0);
  const into = async (i, ...slots) => { await cmd(s, 601, bx - 6 + 3 * i, FLOOR + 1, bz - 5); for (const q of slots) await cmd(s, 602, q, 1); await cmd(s, 603); }, out = async (i, ...slots) => { await cmd(s, 601, bx - 6 + 3 * i, FLOOR + 1, bz - 5); for (const q of slots) await cmd(s, 602, q, 0); await cmd(s, 603); };
  for (let i = 0; i < 4; i++) await give(s, i, K.I_RESIN, 50); await into(0, 0, 1, 2, 3); await give(s, 0, K.I_TIN, 50); await give(s, 1, K.I_TIN, 25); await into(1, 0, 1); await cmd(s, 609, K.I_COPPER, 41, bx + 8, FLOOR + 1, bz + 8); await cmd(s, 609, K.I_SHARD, 17, bx + 8, FLOOR + 1, bz + 8);
  await give(s, 0, K.I_SILK, 50); await give(s, 1, K.I_SILK, 11); await settle(s); await settle(s); const want = await countHere(s);
  const pics = film(host), step = async () => { await save(s); await run(s, 140, 0); }; faults(host);
  await out(0, 1, 2); await into(2, 0); await step(); await into(1, 1); await cmd(s, 120, bx + 8, FLOOR + 1, bz + 8, 0, 0); await run(s, 30, 0); await cmd(s, 120, bx, FLOOR + 1, bz, 0, 0); await step(); await step();
  await cmd(s, 618); await untilMode(s, 2, 4000); await go(s, bx + 10, FLOOR + 1, bz + 3); await step(); await cmd(s, 120, bx, FLOOR + 1, bz, 0, 0); await run(s, 30, 0); await out(1, 0, 1, 2); await step(); await cmd(s, 120, bx + 8, FLOOR + 1, bz - 2, 0, 0); await step(); await step(); await step();
  host.be.fails = null; host.bs.refuse = null; const live = await countHere(s); host.be.landed = host.bs.landed = null; await settle(s); const end = await countHere(s); await kill(s, host); pics.push(copyOf(host));
  const bad = []; if (!same(live, want, ids) || !same(end, want, ids)) bad.push('while it ran: ' + show(live, ids) + ' then ' + show(end, ids));
  const pick = pics.filter((_, i) => i === pics.length - 1 || i % every === every - 1); let n = 0;
  for (const q of pick) { n++; const w = await countFrom(src, q, [bx, bz], ids, want); if (w) bad.push('moment ' + n + ' of ' + pick.length + ': ' + w); if (bad.length > 2) break; }
  return { bad, n, want: show(want, ids) };
}
const nth = (...which) => (host) => { let n = 0; host.be.fails = () => (which.includes(n++) ? 1 : 0); };
const stretch = (from, to) => (host) => { let n = 0; host.be.fails = () => { n++; return n > from && n <= to ? 2 : 0; }; };
const refused = (from, to) => (host) => { let n = 0; host.bs.refuse = (slot) => { if (slot !== 3) return false; n++; return n > from && n <= to; }; };
async function failingSection() {
  section('failing');
  const plans = [['every write works', () => {}], ['the first write of the land fails', nth(0)], ['the second fails', nth(1)], ['the third fails', nth(2)], ['the fourth and the sixth fail', nth(3, 5)], ['no land is written for a long while', stretch(0, 9)], ['the block is refused three times', refused(1, 4)], ['both fail for a while', (h) => { stretch(1, 4)(h); refused(1, 3)(h); }]];
  let moments = 0;
  for (const [name, f] of QUICK ? [plans[1], plans[6]] : plans) { const q = await journey(CART, f, QUICK ? 3 : 1); moments += q.n; check(q.bad.length === 0, name + ': the battery dies at ' + q.n + ' moments, and every time everything is there, once (' + q.want + (q.bad.length ? ' | ' + q.bad.join(' | ') : '') + ')'); }
  console.log('   ' + moments + ' moments at which the battery died');
  const wrong = [
    ['an entry that leaves the block although the file of its land was not written', 'if (s == 3 && un <= g_play_t - st_q[u])', 'if (s == 3)', stretch(0, 9)],
    ['an entry that takes its own thing for somebody else\'s where the mark did not reach the file', 'st_mg = s == 4 ? st_mg | bit : st_mg & ~bit;', 'st_mg = st_mg & ~bit;', nth(0)],
    ['an entry that goes into the land before its block is safe', 'if (st_s[u] == 2 && st_apply(u))', 'if (st_s[u] <= 2 && st_apply(u))', refused(1, 4)],
  ];
  for (const [name, a, b, f] of wrong) { const q = await journey(mutate(CART, a, b), f, 1); control(q.bad.length > 0, name + ' (' + (q.bad[0] || 'nothing') + ')'); }
}

// ================================================================ the tick in which one arrives somewhere: the land there is not here yet
async function arriveSection() {
  section('arrive');
  const trip = async (src) => {
    LEVEL = 1; const g = await fresh(src), { s, host, bx, bz } = g, x2 = bx + 300, ids = [K.I_RESIN, K.I_TIN, K.I_SILK]; await floor(s, x2 - 12, bz - 12, 24, 24); await go(s, x2, FLOOR + 1, bz); await floor(s, x2 - 12, bz - 12, 24, 24); await go(s, x2, FLOOR + 1, bz);
    await give(s, 0, K.B_CRATE, 1); await put(s, K.B_CRATE, x2 + 3, bz + 3); await give(s, 0, K.I_TIN, 50); await cmd(s, 601, x2 + 3, FLOOR + 1, bz + 3); await cmd(s, 602, 0, 1); await cmd(s, 603); await cmd(s, 609, K.I_RESIN, 40, x2 + 7, FLOOR + 1, bz + 7); await cmd(s, 609, K.I_SILK, 5, x2 + 7, FLOOR + 1, bz + 7); await settle(s); const want = await countHere(s);
    // over there a bundle is taken up and the crate emptied; the block is refused until one is back here: then it is safe, and its entries wait for their land
    host.bs.refuse = (slot) => slot === 3; await cmd(s, 120, x2 + 7, FLOOR + 1, bz + 7, 0, 0); await run(s, 30, 0); await cmd(s, 601, x2 + 3, FLOOR + 1, bz + 3); await cmd(s, 602, 0, 0); await cmd(s, 603); await go(s, bx, FLOOR + 1, bz); host.bs.refuse = null; await settle(s);
    const steps = (await cmd(s, 628, x2, FLOOR + 1, bz)).filter((_, i) => i % 2); await go(s, x2, FLOOR + 1, bz); await settle(s); const c = await countHere(s); await settle(s); await kill(s, host); const t = await boot(host, src); await toPlay(t); await go(t, x2, FLOOR + 1, bz); await settle(t); const d = await countHere(t); host.drv.unbind();
    return { ok: steps.length === 2 && steps.every((v) => v === 2) && same(c, want, ids) && same(d, want, ids), steps, c: show(c, ids), d: show(d, ids), want: show(want, ids) };
  };
  const q = await trip(CART); check(q.ok, 'two entries wait for their land; in the tick in which one arrives there and the land is not made yet neither goes into it (' + JSON.stringify(q) + ')');
  const c = await trip(mutate(CART, 'return max(abs(x - st_vx), abs(z - st_vz)) + 16 < vox_ready();', 'return max(abs(x - (g_px >> 8)), abs(z - (g_pz >> 8))) + 16 < vox_ready();')); control(!c.ok, 'land that is asked for from where one stands, not from where the eye was set to last (' + c.c + ' of ' + c.want + ')');
}

// ================================================================ a bundle beside the border of two region files
async function borderSection() {
  section('border');
  const over = async (src, from, lo, hi, plan) => {
    LEVEL = 1; const g = await fresh(src), { s, host, bz } = g; await floor(s, 500, bz - 12, 24, 24); await go(s, 506, FLOOR + 1, bz - 8); await floor(s, 500, bz - 12, 24, 24); await go(s, 506, FLOOR + 1, bz - 8); await settle(s);
    for (let i = 0; i < 14; i++) await cmd(s, 609, K.I_BRONZE, 50, from, FLOOR + 1, bz); await cmd(s, 609, K.I_TIN, 9, from, FLOOR + 1, bz); await settle(s); const ids = [K.I_BRONZE, K.I_TIN], want = await countHere(s); const pics = film(host); plan(host);
    for (let y = 12; y > 0; y--) for (let x = lo; x <= hi; x++) for (let z = -4; z <= 4; z++) await cmd(s, 16, x, FLOOR + y, bz + z, K.B_SLATE); await run(s, 70, 0);
    const to = (await listsOf(s)).filter((x) => x.kind === 33 && x.st.length); for (let i = 0; i < 4; i++) { await save(s); await run(s, 140, 0); } host.be.fails = null; await settle(s); const t = await landOf(s, 33); await kill(s, host); pics.push(copyOf(host));
    const bad = []; for (const q of pics) { const w = await countFrom(src, q, [506, bz - 8], ids, want); if (w) bad.push(w); if (bad.length > 1) break; }
    return { bad, n: pics.length, want: show(want, ids), to: to.map((x) => x.x), lies: [...new Set(t.map((x) => x.x))] };
  };
  for (const [name, from, lo, hi] of [['from region 0 into region 1', 511, 507, 511], ['from region 1 into region 0', 512, 512, 516]]) for (const [pn, plan] of QUICK ? [['', () => {}]] : [['', () => {}], [', where a write fails', nth(1)]]) {
    const q = await over(CART, from, lo, hi, plan); check(q.bad.length === 0 && q.to.length === 1 && (q.to[0] >> 9) !== (from >> 9) && q.lies.length === 1 && q.lies[0] === q.to[0], 'a bundle that comes up ' + name + pn + ': the battery dies at ' + q.n + ' moments, every time all of it is there, once (' + q.want + ', ' + JSON.stringify([q.to, q.lies]) + (q.bad.length ? ' | ' + q.bad.join(' | ') : '') + ')'); }
  const c = await over(mutate(CART, 'if (((st_ld >> u) & 1) != 0) {\n        if (!st_cover', 'if (false) {\n        if (!st_cover'), 511, 507, 511, () => {}); control(c.bad.length > 0, 'a bundle that leaves nothing behind in the block where it lay (' + (c.bad[0] || 'nothing') + ')');
}

// ================================================================ a region file that cannot be read
async function damagedSection() {
  section('damaged');
  const run1 = async (src, inside) => {
    LEVEL = 1; const g = await fresh(src); let { s } = g; const { host, bx, bz } = g; const rx = bx >> 9, rz = bz >> 9, nx = (bx & 511) < 256 ? rx - 1 : rx + 1;
    const edge = nx < rx ? rx * 512 : rx * 512 + 511, there = nx < rx ? edge - 20 : edge + 20;          // (a place in the region beside)
    await give(s, 0, K.B_CRATE, 40); for (let i = 0; i < 30; i++) await put(s, K.B_CRATE, bx - 11 + (i % 20), bz - 11 + Math.floor(i / 20) * 2); await settle(s); await kill(s, host); const world = /reg:(-?\d+):/.exec([...host.be.m.keys()].find((k) => /reg:/.test(k)))[1];
    for (const c of ['a', 'b']) host.be.m.set('h:reg:' + world + ':' + nx + ':' + rz + ':' + c, { world, rx: nx, rz, counter: 1, crc: 1, bytes: new Uint8Array(40) });
    s = await boot(host, src); await toPlay(s); let stuck = 0, msg = 0;
    if (inside) {          // crates in the damaged land itself: a good many of them work, and never so many that no hand is left for the rest of the land
      await floor(s, there - 10, bz - 10, 20, 20); await go(s, there, FLOOR + 1, bz); await floor(s, there - 10, bz - 10, 20, 20); await go(s, there, FLOOR + 1, bz); await give(s, 0, K.B_CRATE, 40); await warm(s, 7400);
      for (let i = 0; i < 24; i++) { await put(s, K.B_CRATE, there - 9 + (i % 18), bz - 9 + 2 * Math.floor(i / 18)); await give(s, 1, K.I_TIN, 10); const e = await cmd(s, 601, there - 9 + (i % 18), FLOOR + 1, bz - 9 + 2 * Math.floor(i / 18)); if (e[0] >= 0) { stuck++; await cmd(s, 602, 1, 1); await cmd(s, 603); } else msg = (await cmd(s, 627))[1]; await give(s, 1, 0, 0); }
      await settle(s); }
    await go(s, bx, FLOOR + 1, bz); for (let i = 1; i < 24; i++) await give(s, i, K.I_RESIN, 50); let opened = 0; await cmd(s, 617);
    for (let i = 0; i < 30; i++) { const e = await cmd(s, 601, bx - 11 + (i % 20), FLOOR + 1, bz - 11 + Math.floor(i / 20) * 2); if (e[0] >= 0) { opened++; await cmd(s, 602, 1 + i % 23, 1); await cmd(s, 603); } await run(s, 240, 0); if (i % 8 === 7) await cmd(s, 617); }
    await settle(s); await settle(s); const bits = (await cmd(s, 608))[3], hand = (await listsOf(s)).filter((x) => x.u < 24).length, had = (await countHere(s))[K.I_RESIN]; await kill(s, host); s = await boot(host, src); await toPlay(s); await go(s, bx, FLOOR + 1, bz); await settle(s); const now = (await countHere(s))[K.I_RESIN]; host.drv.unbind();
    return { opened, bits, hand, stuck, msg, had, now };
  };
  const a = await run1(CART, false); check(a.opened === 30 && (a.bits & 4) !== 0 && a.hand === 0 && a.had === a.now && a.had === 1150, 'a damaged region beside the base: all ' + a.opened + ' crates of the base work, nothing is left in hand, all is there after a battery that dies (' + JSON.stringify(a) + ')');
  if (!QUICK) { const b = await run1(CART, true); check(b.stuck >= 12 && b.stuck <= 17 && b.msg === K.M_ST_SICK && b.opened === 30 && b.hand === b.stuck && b.had === b.now, 'crates in the damaged land itself: ' + b.stuck + ' work (they stay in the block), then it says so, and the base goes on working (' + JSON.stringify(b) + ')'); }
  const c = await run1(mutate(CART, 'let un = s == 3 ? vox_unsaved(x, z) : 0;', 'let un: i64 = s == 3 && vox_saved() != 0 ? 1 << 40 : 0;'), false); control(c.opened < 30 || c.hand > 0, 'all the land asked for at once, not the one place (' + JSON.stringify(c) + ')');
}

// ================================================================ what the block holds besides crates
async function keptSection() {
  section('kept');
  const ids = [K.I_BRONZE, K.I_RESIN, K.I_SILK, K.I_TIN, ...Array.from({ length: 48 }, (_, i) => 150 + i)];
  const keep = async (src, rest) => {
    LEVEL = 1; const g = await fresh(src); let { s } = g; const { host, bx, bz } = g, want = {}; for (let i = 0; i < 48; i++) want[150 + i] = 1 + i;
    if (!rest) host.bs.refuse = (slot) => slot === 3;          // (no block is taken before the last one, so all of it is in hand when the battery dies: in the very tick that block is stored)
    await give(s, 0, K.B_KILN, 1); await give(s, 1, K.I_KINDLING, 5); await give(s, 2, K.B_BOARDS, 9); await give(s, 3, K.I_COPPER, 3); await give(s, 4, K.I_TIN, 1); await cmd(s, 6, 2);          // a kiln that makes BRONZE
    await put(s, K.B_KILN, bx + 2, bz + 2); await cmd(s, 622, bx + 2, FLOOR + 1, bz + 2, K.B_KILN); const e = await cmd(s, 613, recipe('I_BRONZE')); for (let i = 0; i < 24; i++) await give(s, i, 0, 0);
    for (let i = 0; i < 48; i++) await cmd(s, 609, 150 + i, 1 + i, bx + 8, FLOOR + 1, bz + 8);          // a bundle with 48 kinds
    await give(s, 0, K.B_CRATE, 20); for (let i = 0; i < 20; i++) await put(s, K.B_CRATE, bx - 10 + i, bz - 9); for (let i = 0; i < 20; i++) { await give(s, 0, K.I_TIN, 2); await cmd(s, 601, bx - 10 + i, FLOOR + 1, bz - 9); await cmd(s, 602, 0, 1); await cmd(s, 603); }          // twenty crates in hand
    await cmd(s, 626, K.I_RESIN, 9, bx - 8, FLOOR + 1, bz + 8); await cmd(s, 626, K.I_SILK, 31, bx - 6, FLOOR + 1, bz + 9); want[K.I_RESIN] = 9; want[K.I_SILK] = 31; want[K.I_TIN] = 40;          // heaps
    await cmd(s, 120, bx + 8, FLOOR + 1, bz - 2, 0, 0); host.bs.refuse = null; if (rest) { await settle(s); await settle(s); } else { await run(s, 30, 0); const c = host.bs.best(3); await cmd(s, 17); for (let i = 0; i < 900 && host.bs.best(3) === c; i++) await tk(s, 0); } await kill(s, host); s = await boot(host, src); await toPlay(s); const now = (await cmd(s, 608))[4]; await settle(s);
    await cmd(s, 120, bx + 1, FLOOR + 1, bz + 1, 0, 0); for (let i = 0; i < 40 && !(await cmd(s, 14, 0, 0, 0, K.I_BRONZE))[1]; i++) await run(s, 60, 0); const t = await countHere(s); want[K.I_BRONZE] = e[0] === 1 && t[K.I_BRONZE] > 0 ? t[K.I_BRONZE] : 2; host.drv.unbind();
    return { bad: ids.filter((i) => (t[i] || 0) !== want[i]).map((i) => i + ' ' + want[i] + ' -> ' + (t[i] || 0)), ghost: Object.keys(t).filter((i) => i >= 48 && i <= 66), t };
  };
  for (const rest of [false, true]) { const q = await keep(CART, rest); check(q.bad.length === 0 && q.ghost.length === 0 && q.t[K.I_BRONZE] === 2, (rest ? 'laid in the land' : 'kept in the block') + ': a kiln\'s BRONZE, two heaps, a bundle of 48 kinds and twenty crates come back as they were (' + JSON.stringify([q.bad.slice(0, 6), q.ghost, q.t[K.I_BRONZE]]) + ')'); }
  const wrong = [
    ['a kiln\'s work that is saved under its new number', 'put32(a, p + 6, sv_id(g_f_a[i]));', 'put32(a, p + 6, g_f_a[i]);', false],
    ['heaps that are saved under their new numbers', 'put32(a, 70 + 5 * i, sv_id(g_it_id[i]));', 'put32(a, 70 + 5 * i, g_it_id[i]);', false],
    ['a bundle whose last twelve stacks are forgotten', 'for (let mut p = 0; p < 4 && full && ok; p += 1) {', 'for (let mut p = 0; p < 3 && full && ok; p += 1) {', true],
    ['the crates beyond the header\'s sixteen forgotten', 'if (l[p] >= 16) { p = take_crate(l, p, clamp(l[p], 16, 23)); }', 'if (l[p] >= 16) { p += 36; }', false],
  ];
  for (const [name, a, b, rest] of wrong) { const q = await keep(mutate(CART, a, b), rest); control(q.bad.length > 0 || q.ghost.length > 0, name + ' (' + q.bad.slice(0, 3).join(', ') + ' ' + q.ghost.join(',') + ')'); }
}

// ================================================================ thousands of actions, kills, and the books
const COUNTED = () => [K.I_RESIN, K.I_TIN, K.I_COPPER, K.I_BRONZE, K.I_SILK, K.I_SHARD, K.I_DOWN, K.I_CHITIN, K.I_SKYIRON];          // (and clay with the bricks a kiln makes of it)
const tallies = (t) => { const o = {}; for (const i of COUNTED()) o[i] = t[i] || 0; o[K.I_CLAY] = (t[K.I_CLAY] || 0) + (t[K.B_BRICKS] || 0); return o; };
const recipe = (out) => { const m = /const REC: i64\[\d+\] = \[([^\]]*)\]/.exec(CART)[1].split(',').map((x) => x.trim()); for (let q = 0; q * 9 < m.length; q++) if (m[q * 9] === out) return q; return -1; };
async function randomRun(src, rounds, seed, o) {
  const R = rng(seed), stat = { acts: 0, kills: 0, ticks: 0, regions: 0, titles: 0, blasts: 0, deaths: 0, open: 0, fellOpen: 0, closed: 0, single: 0, noLand: 0, noBlock: 0, neither: 0, harsh: 0, worst: 0, full: 0 }, out = { bad: [], stat };
  WORST = { units: 0, op: 0 };
  const g = await fresh(src, { bare: true }); let s = g.s; const host = g.host;
  const bases = [[g.bx, g.bz], [g.bx + 290, g.bz + 30], [g.bx - 40, g.bz - 330]];
  const chaos = () => { host.salt = R(97); host.slotDelay = (slot) => 1 + ((slot * 7 + host.salt) % 9) * (host.salt % 3); host.be.slow = () => (host.salt % 5 === 0 ? 40 : R(6)); s.slotDelay = host.slotDelay; };
  let here = 0;
  const travel = async (i) => { here = i; await go(s, bases[i][0], FLOOR + 1, bases[i][1]); };
  for (let i = 0; i < 3; i++) { await floor(s, bases[i][0] - 10, bases[i][1] - 10, 20, 20); await travel(i); await floor(s, bases[i][0] - 10, bases[i][1] - 10, 20, 20); }
  for (let i = 0; i < 24; i++) await give(s, i, 0, 0);
  await give(s, 0, K.B_CRATE, 50);
  for (let i = 2; i >= 0; i--) { if (i < 2) await travel(i); for (let j = 0; j < 8; j++) await cmd(s, 600, K.B_CRATE, bases[i][0] - 9 + R(18), FLOOR, bases[i][1] - 9 + R(18)); }
  let k = 0; for (const id of COUNTED()) { await give(s, k++, id, 50); await give(s, k++, id, 10 + R(40)); }
  await give(s, k++, K.I_CLAY, 50); await give(s, k++, K.B_CRATE, 50); await give(s, k++, K.B_KILN, 6); await give(s, k++, K.I_KINDLING, 50); await give(s, k++, K.B_WOOD, 50); await give(s, k++, K.B_LAMP, 30);
  await save(s);
  // the count: every entry of the lists goes its way first (a tour), then a second tour reads the land, and the lists and the body at its end
  const audit = async () => {
    for (let round = 0; round < 12; round++) {
      const open = (await listsOf(s)).filter((x) => x.u !== 15 && (x.u < 32 || x.st.length)); if (!open.length) break;
      const e = open[round % open.length], to = bases.findIndex((q) => Math.abs(q[0] - e.x) < 60 && Math.abs(q[1] - e.z) < 60);
      if (to >= 0) await travel(to);
      const okk = await save(s); await run(s, 140, 0);
      if (process.env.DBG) console.log('  .. audit ' + round + ' to ' + to + ' save ' + okk + ' ' + JSON.stringify(open.map((x) => [x.u, x.step, x.x, x.y, x.z, x.st.length])) + ' ' + JSON.stringify(await cmd(s, 608)) + ' at ' + JSON.stringify((await cmd(s, 121, 0, 0)).slice(3, 6)));
    }
    let b, lists;
    for (let again = 0; again < 6; again++) {          // (where one arrives on a bundle one picks it up: then the tour is made once more)
      b = books(); const before = JSON.stringify(tallies(sum([await bodyOf(s)])));
      const seen = new Map(); let moved = false; const note = (l) => { for (const x of l) if (x.kind === 33 && x.st.length) { moved = moved || (seen.has(x.u) && seen.get(x.u) !== key(x)); seen.set(x.u, key(x)); } return l; };          // (a bundle whose ground is gone falls a block in 32 ticks: read on its way at two heights it would be counted twice, so the tour is made once more)
      let stood = true;          // (who counts has to stand where he counts: through a hole in the floor he falls, wakes at home, and has read nothing of this place)
      for (let i = 0; i < 3; i++) {
        await travel(i); const [x, z] = bases[i]; if ((await cmd(s, 14, x, FLOOR, z, 0))[0] === 0) { await cmd(s, 16, x, FLOOR, z, K.B_BOARDS); await travel(i); }
        await run(s, 30, 0); await landInto(s, b); note(await listsInto(s, b));          // (the lists at once, too: an entry may reach the land a moment later)
        const at = await cmd(s, 121, 0, 0); stood = stood && (await tk(s, 0)).mode === 2 && Math.abs(at[3] - x) < 12 && Math.abs(at[5] - z) < 12;
      }
      lists = note(await listsInto(s, b));
      if (!stood) { if (again === 5) throw new Error('nobody could stand at the places to count'); continue; }
      if (!moved && JSON.stringify(tallies(sum([await bodyOf(s)]))) === before) break;
    }
    stat.full += lists.filter((x) => x.u < 32).length;
    const body = await bodyOf(s), t = sum([...b.values(), body]); b.set('body', body); t.b = b; t.crates = b.crates.size; t.all = (t[K.B_CRATE] || 0) + b.crates.size; return t;
  };
  let start = await audit(); const want0 = tallies(start), ids = Object.keys(want0).map(Number); let crates = start.all;
  const cellOf = () => [bases[here][0] - 9 + R(18), bases[here][1] - 9 + R(18)];
  const mine = async (kind) => (await landOf(s, kind)).filter((t) => Math.abs(t.x - bases[here][0]) < 14 && Math.abs(t.z - bases[here][1]) < 14);
  const crateAt = async () => { const c = await mine(30); return c.length ? c[R(c.length)] : null; };
  const act = async () => {
    if (here < 0) await travel(R(3));
    const a = R(100); stat.acts++; acts.push(a); if (process.env.DBG) console.log('    act ' + a + ' base ' + here);
    if (a < 9) { for (let n = 0; n < 3; n++) { const [x, z] = cellOf(); await cmd(s, 600, K.B_CRATE, x, FLOOR, z); ops++; } }
    else if (a < 62) {
      const c = await crateAt(); if (!c) return;
      await cmd(s, 120, c.x, c.y + 1, c.z, 0, 0); const e = await cmd(s, 601, c.x, c.y, c.z); if (e[0] < 0) return;
      for (let n = 1 + R(7); n > 0; n--) {
        const toCrate = R(2) === 1; await cmd(s, 602, toCrate ? R(24) : R(16), toCrate ? 1 : 0);
        if (!o.calm && R(18) === 0) { stat.open++; await run(s, R(4200), 0); if ((await tk(s, 0)).mode !== 6) return; }          // (it stays open for up to seventy seconds; who freezes there wakes somewhere else)
        else if (!o.calm && R(60) === 0) { stat.fellOpen++; await cmd(s, 618); await untilMode(s, 2, 4000); await run(s, R(200), 0); await cmd(s, 617); here = -1; return; }
      }
      await cmd(s, 603);
    }
    else if (a < 66) { const c = await crateAt(); if (c) { await cmd(s, 120, c.x, c.y + 1, c.z, 0, 0); await cmd(s, 604, c.x, c.y, c.z); ops++; await run(s, 30, 0); } }
    else if (a < 69) { stat.deaths++; const pre = process.env.DBG ? [(await listsOf(s)).map((x) => [x.u, x.step, x.x, x.y, x.z, x.st.length]), (await landOf(s, 33)).map((t) => [t.x, t.y, t.z, t.v, stacksOf(t.w, 0, 12).length]), (await cmd(s, 121, 0, 0)).slice(3, 6), (await bodyOf(s)).length] : 0; await cmd(s, 618); if (pre && s.units > 500000) console.log('  DIE ' + s.units + ' ' + JSON.stringify(pre)); await run(s, 2 + R(40), 0); const was = here; await untilMode(s, 2, 4000); await run(s, 2, 0); await travel(R(3) && R(4) ? was : R(3)); }
    else if (a < 77) { const b = await mine(33); if (b.length) { const t = b[R(b.length)]; await cmd(s, 120, t.x, t.y, t.z, 0, 0); await run(s, 8 + R(30), 0); } }
    else if (a < 83) await travel(R(3));
    else if (a < 85 && R(3) === 0) {          // the ground under a bundle is dug away, or a block falls on it (that ground may be a crate: its block is gone then, and what was in it must come out)
      ops += 1000;
      const b = [...(await mine(33)), ...(await listsOf(s)).filter((x) => x.kind === 33 && x.v >= 0)]; if (!b.length) return;
      const t = b[R(b.length)]; await cmd(s, 16, t.x, t.y - R(2), t.z, 0); if (R(3) === 0) await cmd(s, 16, t.x, t.y, t.z, K.B_SLATE); else if (t.y > 2) await cmd(s, 16, t.x, t.y - 1, t.z, 0); await run(s, R(70), 0);
    }
    else if (a < 85 && o.blasts) { const c = await crateAt(); if (c) { stat.blasts++; await cmd(s, 120, c.x + 6, c.y, c.z, 0, 0); await cmd(s, 610, c.x + R(3) - 1, c.y, c.z + R(3) - 1); ops += 1000; await run(s, 10, 0); await cmd(s, 617); await floor(s, c.x - 3, c.z - 3, 1, 1); for (let dx = -4; dx < 5; dx++) for (let dz = -4; dz < 5; dz++) await cmd(s, 16, c.x + dx, FLOOR, c.z + dz, K.B_BOARDS); } }
    else if (a < 89) { const [x, z] = cellOf(); const e = await cmd(s, 600, K.B_KILN, x, FLOOR, z); if (e[0]) { await cmd(s, 120, x, FLOOR + 2, z, 0, 0); await cmd(s, 622, x, FLOOR + 1, z, K.B_KILN); await cmd(s, 613, recipe('B_BRICKS')); } }
    else if (a < 90) { const l = (await mine(31)).filter((t) => (t.w[0] & 7) === 4); if (l.length) { const t = l[R(l.length)]; await cmd(s, 120, t.x, t.y + 1, t.z, 0, 0); if (R(2)) await cmd(s, 604, t.x, t.y, t.z); await run(s, 40, 0); } }
    else if (a < 94) { if (killing && R(3) > 0) { if (R(3) > 0) host.be.landed = () => { KILL_IN = R(5); host.be.landed = null; }; else KILL_IN = 2 + R(60); } await cmd(s, 17); await run(s, R(40), 0); }          // (the worst moments to die are those of a save: a region has just been stored, the block not yet)
    else if (a < 96) {
      stat.titles++; const m = [(await untilMode(s, 2, 4000)).mode]; m.push((await press(s, BTN.START, 3)).mode); m.push((await press(s, BTN.B, 3)).mode); if (m[2] !== 1) throw new Error('START and B do not lead to the title: modes ' + m.join(', ') + ' after the actions ' + acts.slice(-6).join(', '));
      await run(s, 1 + R(30), 0); await press(s, BTN.A, 4); await untilMode(s, 2, 4000); await cmd(s, 617); }
    else if (a < 98) { await cmd(s, 621, R(4000)); }
    else await run(s, 1 + R(300), 0);
  };
  // the game is closed as a host does it: the land first, then some ticks of leaving()
  const closeGame = async () => { stat.closed++; M._ec_reg_flush(); host.drv.poll(); await run(s, 1 + R(3), 0); M._ec_set_leaving(1); for (let i = 0; i < 30; i++) { await tk(s, 0); M._ec_reg_flush(); host.drv.poll(); } for (let i = 0; i < 200; i++) await turn(); for (let i = 0; i < 100 && s.queue.length; i++) s.blobPoll(); M._ec_set_leaving(0); await kill(s, host); s = await boot(host, src); chaos(); await toPlay(s); here = -1; };
  // what fails in a round: one write of the land in six; all of them for a while; the block for a while; both
  const fault = (k) => {
    faulty = k < 4; host.be.fails = null; host.bs.refuse = null; let n = 0, m = 0; const from = R(4), to = from + 1 + R(12);
    if (k === 0) { stat.single++; host.be.fails = () => (R(6) === 0 ? 1 : 0); }
    if (k === 1 || k === 3) host.be.fails = () => { n++; return n > from && n <= to ? 2 : 0; };
    if (k === 2 || k === 3) host.bs.refuse = (slot) => { if (slot !== 3) return false; m++; return m > from && m <= to; };
    if (k === 1) stat.noLand++; if (k === 2) stat.noBlock++; if (k === 3) stat.neither++;
  };
  let ops = 0, killing = false, faulty = false; const acts = [];
  for (let r = 1; r <= rounds && out.bad.length < (o.stop || 3); r++) {
    chaos(); ops = 0; const killIt = o.kills && r % 4 !== 0;
    LEVEL = r % 3 === 2 ? 2 : 1; stat.harsh += LEVEL - 1; await cmd(s, 625, LEVEL); if (o.faults) fault(R(7));
    KILL_IN = killIt ? 1 + R(R(2) ? 2600 : 12000) : null; killing = killIt; let killed = false;
    try { const n = killIt ? 1000 : 25; for (let i = 0; i < n; i++) { await act(); if (R(5) === 0) await run(s, R(60), 0); } } catch (e) { if (e !== KILLED) throw e; killed = true; stat.kills++; }
    KILL_IN = null; host.be.landed = null;
    let torn = killed; if (!killed && o.faults && R(2)) { torn = faulty; await closeGame(); }          // (closed while a write failed: a crate that was set is gone from the satchel and not in the land, as after a battery that dies)
    host.be.fails = null; host.bs.refuse = null;
    if (killed) { await kill(s, host); s = await boot(host, src); chaos(); host.be.slow = () => 0; await toPlay(s); here = -1; } else host.be.slow = () => 0;
    host.slotDelay = s.slotDelay = null;
    const t = await audit(), now = tallies(t);
    if (!same(want0, now, ids) && process.env.VERBOSE) { console.log('  .. where it lies: ' + [...t.b].filter(([k, v]) => v.length).map(([k, v]) => k + ' ' + JSON.stringify(v)).join(' | ') + '\n  .. before: ' + [...(out.prev || [])].filter(([k, v]) => v.length).map(([k, v]) => k + ' ' + JSON.stringify(v)).join(' | ') + '\n  .. acts ' + acts.slice(-30).join(',')); }
    out.prev = t.b;
    if (!same(want0, now, ids)) { out.bad.push('round ' + r + (killed ? ' (killed)' : '') + ': ' + ids.filter((i) => want0[i] !== now[i]).map((i) => i + ' ' + want0[i] + ' -> ' + now[i]).join(', ')); for (const i of ids) want0[i] = now[i]; }
    if (Math.abs(t.all - crates) > (torn || ops >= 1000 ? ops : 0) && process.env.VERBOSE) console.log('  .. crates: ' + [...t.b.crates].join(' ') + ' and ' + t[K.B_CRATE] + '\n  .. acts ' + acts.slice(-40).join(','));
    if (Math.abs(t.all - crates) > (torn || ops >= 1000 ? ops : 0)) out.bad.push('round ' + r + ': crates ' + crates + ' -> ' + t.all + ' after ' + ops + ' placed or broken' + (killed ? ', killed' : ''));
    crates = t.all; stat.worst = Math.max(stat.worst, t.crates);
    if (t[K.B_CRATE] < 8 || (t[K.B_CRATE] || 0) + 0 === 0) { const e = await cmd(s, 606); for (let i = 0; i < 24; i++) if (e[2 * i + 1] === 0) { await give(s, i, K.B_CRATE, 30); crates += 30; break; } }
    if (process.env.VERBOSE) console.log((out.bad.length ? '  . ' + out.bad[out.bad.length - 1] + '\n' : '') + '  . round ' + r + (killed ? ' killed' : '') + ' acts ' + stat.acts + ' crates ' + t.crates + ' bad ' + out.bad.length + ' (' + ((Date.now() - t0) / 1000).toFixed(0) + ' s)');
  }
  stat.worstTick = WORST; stat.viol = (await tk(s, 0)).viol; stat.other = s.other.filter((l) => !/^(saving|wake)/.test(l)).slice(0, 3);
  host.drv.unbind();
  return out;
}
async function randomSection() {
  section('random');
  const r = await randomRun(CART, LONG, +(process.env.STORES_SEED || 20270101), { kills: true, blasts: true, faults: true });
  check(r.bad.length === 0, r.stat.acts + ' actions, ' + r.stat.kills + ' kills, ' + r.stat.deaths + ' deaths, ' + r.stat.blasts + ' blasts, ' + r.stat.titles + ' times to the title and back, ' + r.stat.open + ' crates left open, ' + r.stat.fellOpen + ' falls with one open, ' + (r.stat.single + r.stat.noLand + r.stat.noBlock + r.stat.neither) + ' rounds in which writes fail: every item is there, once (' + r.bad.slice(0, 4).join(' | ') + ')');
  console.log('   ' + JSON.stringify(r.stat));
  check(r.stat.worstTick.units < 1000000, 'the dearest tick of all took ' + r.stat.worstTick.units + ' units of 2,000,000 (command ' + r.stat.worstTick.op + ')');
  if (process.env.STORES_SEED) return;
  const wrong = [          // (calm: nobody leaves a crate open for a minute, so more happens in a round and a fault is met sooner)
    ['a crate that is changed in the land at once, without the way through the block', 'if (st_s[u] == 2 && st_apply(u)) { st_s[u] = 3;', 'if (st_s[u] < 3 && st_apply(u)) { st_free(u);'],
    ['the block forgets an entry that is not in the land yet', 'if (st_s[u] == 6 && st_on(u) && u != g_bag_crate) { st_s[u] = 5;', 'if (st_s[u] >= 1 && st_s[u] != 4 && st_on(u) && u != g_bag_crate) { st_s[u] = 5;'],
    ['a stack that goes into a crate and stays in the satchel, too', '        g_inv_n[slot] = left;\n        if (left == 0) { g_inv_id[slot] = 0; }', '        g_inv_n[slot] = left + (rnd(12) == 0 ? n - left : 0);\n        if (g_inv_n[slot] == 0) { g_inv_id[slot] = 0; }'],
  ];
  for (const [name, a, b] of wrong) { const c = await randomRun(mutate(CART, a, b), 40, +(process.env.STORES_CSEED || 20270101), { kills: true, blasts: false, faults: false, calm: true, stop: 1 }); control(c.bad.length > 0, name + ' (' + (c.bad[0] || 'nothing') + ')'); }
}

// ================================================================ away: what burns, works and grows
async function awaySection() {
  section('away');
  // the same things twice: with the player beside them, and with the player three hundred blocks away from a little after they were set until all of it is over
  const story = async (src, how) => {
    const g = await fresh(src); const { s, bx, bz } = g; await floor(s, bx + 300 - 12, bz - 12, 24, 24);
    await give(s, 0, K.B_RUSH, 5); await give(s, 1, K.I_SEED_A, 5); await give(s, 2, K.B_HEARTH, 2); await give(s, 3, K.B_KILN, 2); await give(s, 4, K.I_KINDLING, 9); await give(s, 5, K.B_BOARDS, 20); await give(s, 6, K.I_CLAY, 9); await give(s, 7, K.B_LAMP, 2);
    await cmd(s, 3, 36000); await cmd(s, 16, bx + 4, FLOOR, bz - 4, K.B_LOAM);          // (half an hour before the dawn of the rushlights: they burn to tick 39,600 of the day)
    await put(s, K.B_RUSH, bx - 4, bz - 4); await put(s, K.B_LAMP, bx + 6, bz - 6); await put(s, K.I_SEED_A, bx + 4, bz - 4); await put(s, K.B_HEARTH, bx - 4, bz + 4); await put(s, K.B_KILN, bx + 2, bz + 2);
    await cmd(s, 6, 5); await cmd(s, 622, bx - 4, FLOOR + 1, bz + 4, K.B_HEARTH); await cmd(s, 622, bx + 2, FLOOR + 1, bz + 2, K.B_KILN); await cmd(s, 613, recipe('B_BRICKS'));
    const t1 = (await cmd(s, 608))[4]; const look = async () => { const r = []; for (const [x, z] of [[-4, -4], [6, -6], [4, -4], [-4, 4], [2, 2]]) r.push((await cmd(s, 14, bx + x, FLOOR + 1, bz + z, 0))[0]); return r; };
    const ev = {}; let last = await look();
    if (how === 'beside') {
      for (let t = 0; t < 4400; t += 10) { await run(s, 4, 0); const now = await look(); const at = (await cmd(s, 608))[4] - t1; now.forEach((v, i) => { if (v !== last[i]) { ev[i + ':' + v] = at; if (i === 2 && v === 0) ev[i + ':' + v] = at; } }); last = now; }
    } else if (how === 'away') {
      await settle(s); await go(s, bx + 300, FLOOR + 1, bz); await settle(s); while ((await cmd(s, 608))[4] < t1 + 4300) await run(s, 50, 0);
      for (let i = 0; i < 900; i++) { s.cmd(120, bx, FLOOR + 1, bz, 0, 0); await tk(s, 0); if (i > 4 && M._ec_vox_info(9) >= 64) break; } for (let i = 0; i < 600 && (await cmd(s, 608))[0] < 64; i++); await cmd(s, 617); await run(s, 24, 0); last = await look();
    } else if (how === 'asleep') {          // the night one sleeps through: the game's clock jumps, the console's does not
      await settle(s); await cmd(s, 621, 4000); await run(s, 24, 0); last = await look();
    } else if (how === 'paused') {          // START, 4,000 ticks of pause, START: nothing has happened
      await settle(s); await cmd(s, 617); await press(s, BTN.START, 3); await run(s, 4000, 0); await press(s, BTN.START, 3); await run(s, 30, 0); last = await look();
    }
    await cmd(s, 120, bx + 1, FLOOR + 1, bz + 1, 0, 0); await run(s, 60, 0);
    const bricks = (await cmd(s, 14, 0, 0, 0, K.B_BRICKS))[1]; await settle(s); const lit = (await landOf(s, 31)).length, crops = (await landOf(s, 32)).length;
    g.host.drv.unbind(); return { last, ev, bricks, lit, crops };
  };
  const near = await story(CART, 'beside'), over = [K.B_RUSH_OUT, K.B_LAMP, K.B_ASHROOT, K.B_HEARTH, K.B_KILN];
  check(JSON.stringify(near.last) === JSON.stringify(over) && near.bricks === 2 && near.lit === 1 && near.crops === 0, 'beside them: the rushlight is out, the lamp burns, the ashroot is ripe, hearth and kiln are cold, two bricks (' + JSON.stringify(near) + ')');
  const ok = (v, from) => v >= from && v <= from + 50;          // (looked at every ten ticks; what is in the list is asked every twenty)
  check(ok(near.ev['3:' + K.B_HEARTH], 2380) && ok(near.ev['4:' + K.B_KILN], 2380) && ok(near.ev['2:' + K.B_ASHROOT], 3590) && ok(near.ev['0:' + K.B_RUSH_OUT], 3560), '... each at its time: 40 seconds a board, a minute the crop, the rushlight at dawn (' + JSON.stringify(near.ev) + ')');
  const far = await story(CART, 'away'); check(JSON.stringify(far.last) === JSON.stringify(near.last) && far.bricks === 2 && far.lit === 1 && far.crops === 0, 'from 300 blocks away one comes back to the same, 24 ticks after its land is there (' + JSON.stringify(far) + ')');
  const slept = await story(CART, 'asleep'); check(JSON.stringify(slept.last) === JSON.stringify(near.last) && slept.bricks === 2, 'a night one sleeps through counts (' + JSON.stringify(slept) + ')');
  const paused = await story(CART, 'paused'); check(paused.last[2] === K.B_SPROUT && paused.last[3] === K.B_HEARTH_LIT && paused.last[0] === K.B_RUSH && paused.bricks === 0, 'a pause does not (' + JSON.stringify(paused) + ')');
  // the control: the ticks the console counts (field 8) in place of the game's clock would know neither the night nor the pause
  const c = await story(mutate(CART, 'fn st_due(t: i64) { if (t > 0) { st_next = min(st_next, t); } }', 'fn st_due(t: i64) { }'), 'away'); control(c.last[0] === K.B_RUSH || c.last[3] === K.B_HEARTH_LIT, 'a light that is not asked for when it wakes (' + JSON.stringify(c.last) + ')');
}

// ================================================================ old worlds
const OLDGAME = zlib.brotliDecompressSync(fs.readFileSync(path.join(__dirname, 'cairnlight_before_stores.ember.br'))).toString();       // the game of the day before this package
const ANCIENT = zlib.brotliDecompressSync(fs.readFileSync(path.join(__dirname, 'cairnlight_before_worlds.ember.br'))).toString();      // ... and of the day before the list of worlds
// the driver for the older programs: their own functions, and the lists as they had them
const OLD_OPS = `
${SAID}fn to_ops(op: i64) {
    if (op == 640) { for (let mut y: i64 = load(52); y < load(52) + 12; y += 1) { vox_box(at(load(51), y, load(53)), at(load(51) + load(54) - 1, y, load(53) + load(55) - 1), y == load(52) ? B_BOARDS : 0, 0 - 1); } }
    if (op == 641) { vox_set(load(51), load(52), load(53), B_CRATE); crate_new(load(51), load(52), load(53)); thing_put(40, load(51), load(52), load(53), 0, 0, 0, 0); tracen(crate_find(load(51), load(52), load(53))); }
    if (op == 642) { let c: i64 = crate_find(load(51), load(52), load(53)); tracen(c); if (c >= 0) { for (let mut q: i64 = 0; q < 16; q += 1) { if (g_cr_n[c * 16 + q] == 0) { g_cr_id[c * 16 + q] = load(54); g_cr_n[c * 16 + q] = load(55); break; } } } }
    if (op == 643) { let b: i64 = load(51); g_bd_on[b] = 1; g_bd_x[b] = load(52); g_bd_y[b] = load(53); g_bd_z[b] = load(54); for (let mut s: i64 = 0; s < 48; s += 1) { g_bd_n[b * 48 + s] = 0; } for (let mut s: i64 = 0; s < 20; s += 1) { g_bd_id[b * 48 + s] = 48 + (s + b) % 12; g_bd_n[b * 48 + s] = 7 + s; } }
    if (op == 644) { vox_set(load(52), load(53), load(54), load(55)); tracen(f_add(load(51), load(52), load(53), load(54), load(51) == 3 ? 0 : g_time + 2000)); }
    if (op == 645) { let i: i64 = f_find(load(51), load(52), load(53)); g_f_a[i] = load(54); g_f_b[i] = load(55); g_f_c[i] = g_time + 900; }
    if (op == 646) { for (let mut i: i64 = 0; i < NSLOT; i += 1) { tracen(g_inv_id[i]); tracen(g_inv_n[i]); } let mut n: i64 = 0; for (let mut i: i64 = 0; i < NCR; i += 1) { if (g_cr_on[i] != 0) { n += 1; } } tracen(n); n = 0; for (let mut i: i64 = 0; i < NBD; i += 1) { if (g_bd_on[i] != 0) { n += 1; } } tracen(n); n = 0; for (let mut i: i64 = 0; i < NF; i += 1) { if (g_f_k[i] != 0) { n += 1; } } tracen(n); }
    if (op == 647) { g_bag_crate = ll_crate_use(load(51), load(52), load(53)); tracen(g_bag_crate); if (g_bag_crate >= 0) { open_bag(0); } }
    if (op == 648) { tracen(crate_swap_stack(g_bag_crate, load(51), load(52) != 0) ? 1 : 0); }
    if (op == 649) { if (g_mode == M_BAG) { close_bag(); } }
    if (op == 650) { g_diff = 0; g_warm = WARM_MAX; g_bank = BANK_MAX; g_cr_next = g_time + 1000000; g_cr_next2 = g_time + 1000000; creatures_clear(false); }
    if (op == 652) { ts_said(load(51), load(51) >= 128 ? 80 : 0); }
    if (op == 651) { break_block(at(load(51), load(52), load(53))); tracen(vox_get(load(51), load(52), load(53))); }
}
`;
const older = (src) => mutate(L.instrument(src, 3), '    cl_inner();\n    cl_check();', '    to_ops(op);\n    cl_inner();\n    cl_check();') + (src.includes('fn item_source(') ? OLD_OPS : OLD_OPS.replace(SAID, '').replace(/ +if \(op == 652\).*\n/, ''));          // (the older one says nothing of where a thing comes from)
const LIFT = (id) => (id >= 48 && id <= 66 ? id + 80 : id);
async function goOld(s, x, y, z) { for (let i = 0; i < 900; i++) { s.cmd(120, x, y, z, 0, 0); await tk(s, 0); if (i > 4 && M._ec_vox_info(9) >= 64) break; } await cmd(s, 650); await run(s, 10, 0); }
// a world with every list full, made by the game before this one: 15 crates in three places far apart, four bundles, lights and a kiln at work, a full satchel
async function fullOldWorld(src) {
  const host = new Host(), s = await boot(host, older(src), true); await untilMode(s, 1); await run(s, 5, 0); await press(s, BTN.A, 4); await untilMode(s, 2, 6000); await cmd(s, 650);
  const e = await cmd(s, 121, 0, 0), bx = e[3], bz = e[5], places = [[bx + 310, bz], [bx, bz - 320], [bx, bz]], owned = {}, add = (id, n) => { owned[LIFT(id)] = (owned[LIFT(id)] || 0) + n; }, crates = [];
  for (let p = 0; p < 3; p++) {
    const [x, z] = places[p]; await cmd(s, 640, x - 10, FLOOR, z - 10, 20, 20); await goOld(s, x, FLOOR + 1, z); await cmd(s, 640, x - 10, FLOOR, z - 10, 20, 20);
    for (let i = 0; i < 5; i++) { const cx = x - 6 + 2 * i, cz = z - 5; await cmd(s, 641, cx, FLOOR + 1, cz); crates.push([cx, cz]); for (let k = 0; k < 9; k++) { const id = 48 + (p * 5 + i * 3 + k) % 19, n = 1 + (k * 13 + i) % 50; await cmd(s, 642, cx, FLOOR + 1, cz, id, n); add(id, n); } await cmd(s, 642, cx, FLOOR + 1, cz, 26, 11 + i); add(26, 11 + i); }
    if (p < 2) { for (let b = 0; b < 2; b++) { await cmd(s, 643, p * 2 + b, x + 5, FLOOR + 1, z + 3 + 4 * b); for (let q = 0; q < 20; q++) add(48 + (q + p * 2 + b) % 12, 7 + q); } }
  }
  await cmd(s, 644, 1, bx + 4, FLOOR + 1, bz + 4, K.B_HEARTH_LIT); await cmd(s, 644, 2, bx + 6, FLOOR + 1, bz + 4, K.B_RUSH); await cmd(s, 644, 3, bx + 8, FLOOR + 1, bz + 4, K.B_LAMP); await cmd(s, 644, 4, bx - 4, FLOOR + 1, bz + 7, K.B_KILN_LIT); await cmd(s, 645, bx - 4, FLOOR + 1, bz + 7, 54, 2); add(54, 2);
  for (let i = 0; i < 24; i++) { const id = i < 19 ? 48 + i : 3; await cmd(s, 4, i, id, 5 + i); add(id, 5 + i); }
  await cmd(s, 17); for (let i = 0; i < 300; i++) await tk(s, 0); await cmd(s, 17); for (let i = 0; i < 300; i++) await tk(s, 0);
  const l = await cmd(s, 646);
  return { host, s, places, owned, crates, lists: l.slice(48), bx, bz };
}
// the books of a world in three places: (walks there, reads the land and the lists)
async function booksOf(s, places) {
  const b = books(); let lists;
  for (const [x, z] of places) { await go(s, x, FLOOR + 1, z); await landInto(s, b); } lists = await listsInto(s, b);
  return { t: sum([...b.values(), await bodyOf(s)]), lists, crates: b.crates.size };
}
const hostOf = (f) => {
  const host = new Host(); host.bs.write(3, f.block.counter, new Uint8Array(zlib.gunzipSync(Buffer.from(f.block.gz, 'base64'))), false);
  for (const [k, v] of JSON.parse(zlib.gunzipSync(Buffer.from(f.regions, 'base64')).toString())) host.be.m.set(k, v && v.bytes ? Object.assign({}, v, { bytes: new Uint8Array(Buffer.from(v.bytes, 'base64')) }) : v);
  return host;
};
async function oldSection() {
  section('old');
  const w = await fullOldWorld(OLDGAME), ids = Object.keys(w.owned).map(Number); check(w.lists[0] === 15 && w.lists[1] === 4 && w.lists[2] >= 4, 'the game of yesterday made a world with its lists full (' + w.lists.join(', ') + ' entries)');
  await kill(w.s, w.host);
  let s = await boot(w.host); await toPlay(s);
  let l = await listsOf(s), b = sum([...l.map((x) => x.st), await bodyOf(s)]);
  check(l.filter((x) => x.u < 16).length === 15 && l.filter((x) => x.kind === 33).length === 4 && same(b, w.owned, ids) && Object.keys(b).every((i) => i < 48 || i > 66), 'read by this game every entry is in its list, and every thing of the satchel has its new number (' + show(b, ids.slice(0, 6)) + ')');
  await settle(s); l = await listsOf(s); check(l.filter((x) => x.u < 16).length === 10 && l.filter((x) => x.kind === 33).length === 4, 'after three saves the five crates that stand here are things of the land; ten crates and four bundles wait for their land (' + l.filter((x) => x.u < 32).length + ')');
  check((await landOf(s, 30)).length === 5, 'the land has those five');
  check((await put(s, K.B_CRATE, w.bx, w.bz)).ok === false, '(no crate in the satchel)'); await give(s, 23, K.B_CRATE, 5); const more = await put(s, K.B_CRATE, w.bx + 1, w.bz + 1); const open = await cmd(s, 601, w.bx + 1, FLOOR + 1, w.bz + 1); await cmd(s, 602, 0, 1); await cmd(s, 603); check(more.ok && open[0] >= 0, 'a sixteenth crate is set and filled while ten wait');
  await cmd(s, 601, w.bx + 1, FLOOR + 1, w.bz + 1); await cmd(s, 602, 0, 0); await cmd(s, 603); await cmd(s, 604, w.bx + 1, FLOOR + 1, w.bz + 1); await run(s, 60, 0); await give(s, 23, 3, 28);
  for (const p of w.places) { await go(s, p[0], FLOOR + 1, p[1]); await settle(s); }
  let r = await booksOf(s, w.places); check(same(r.t, w.owned, ids) && r.crates === 15 && r.lists.filter((x) => x.u < 32).length === 0, 'when all three places were visited everything lies in the land, nothing is lost and nothing is twice (' + r.crates + ' crates, ' + show(r.t, ids.slice(0, 6)) + ')');
  await save(s); await kill(s, w.host); s = await boot(w.host); await toPlay(s); r = await booksOf(s, w.places); check(same(r.t, w.owned, ids) && r.crates === 15, 'and read once more'); w.host.drv.unbind();
  // the controls: numbers that are not exchanged; entries that are let go whether their land is there or not
  const wrong = async (src) => { const o = await fullOldWorld(OLDGAME); await kill(o.s, o.host); const q = await boot(o.host, src); await toPlay(q); for (const p of o.places) { await settle(q); await go(q, p[0], FLOOR + 1, p[1]); } await settle(q); const x = await booksOf(q, o.places); o.host.drv.unbind(); return !same(x.t, o.owned, ids); };
  control(await wrong(mutate(CART, 'fn sv_id(id: i64) -> i64 { if', 'fn sv_id(id: i64) -> i64 { if (g_world == 3) { return id; } if')), 'a save whose numbers are not exchanged');
  control(await wrong(mutate(CART, '    if (!st_cover(st_x(u), st_z(u))) { return false; }\n', '    if (!st_cover(st_x(u), st_z(u))) { return true; }\n')), 'an entry that leaves the list although its land is not here');
  // the saves of every version
  for (const tag of ['w1', 'w2', 'water', 'glass', 'worlds']) {
    const f = JSON.parse(fs.readFileSync(path.join(__dirname, 'cairnlight_long_save_' + tag + '.json'), 'utf8')), host = hostOf(f);
    let q = await boot(host, older(tag === 'w1' ? ANCIENT : OLDGAME), true); await untilMode(q, 1); await run(q, 5, 0); await press(q, BTN.A, 4); await untilMode(q, 2, 6000); const was = await cmd(q, 646); host.drv.unbind();
    const host2 = hostOf(f); q = await boot(host2); await toPlay(q); await settle(q); await kill(q, host2); q = await boot(host2); await toPlay(q); await settle(q);
    const now = await cmd(q, 606); const inv = (e) => JSON.stringify([...Array(24)].map((_, i) => [LIFT(e[2 * i]), e[2 * i + 1]]).filter((x) => x[1] > 0)); const lists = await listsOf(q), land = await landOf(q);
    check(inv(was) === inv(now) && lists.filter((x) => x.u < 32).length + land.filter((t) => t.kind === 30).length + new Set(land.filter((t) => t.kind === 33).map(key)).size >= was[48] + was[49], tag + ': the save of that day keeps its satchel, ' + was[48] + ' crates and ' + was[49] + ' bundles, carried over and read again (' + inv(now).slice(0, 60) + ')');
    host2.drv.unbind();
  }
}

// ================================================================ older programs meeting the new save
const bytesOf = (host) => { const o = {}; for (let i = 3; i < 16; i++) { const b = host.bs.best(i); o[i] = b ? Buffer.from(b.bytes).toString('base64') : null; } return o; };
async function programsSection() {
  section('programs');
  const g = await fresh(); let { s } = g; const { host, bx, bz } = g, here = [[bx, bz]];
  await give(s, 0, K.B_CRATE, 6); await give(s, 1, K.I_BRONZE, 50); await give(s, 2, K.I_TIN, 40); await give(s, 3, K.B_BRICKS, 33); await give(s, 4, K.I_RESIN, 21);
  for (const [i, sl] of [[0, 1], [1, 2]]) { await put(s, K.B_CRATE, bx - 5 + 3 * i, bz - 5); await cmd(s, 601, bx - 5 + 3 * i, FLOOR + 1, bz - 5); await cmd(s, 602, sl, 1); await cmd(s, 603); }
  await put(s, K.B_CRATE, bx + 4, bz - 5); await settle(s); await cmd(s, 601, bx + 4, FLOOR + 1, bz - 5); await cmd(s, 602, 3, 1); await cmd(s, 603); await give(s, 5, K.B_LAMP, 3); await put(s, K.B_LAMP, bx - 7, bz - 7);
  await save(s); const owned = await countHere(s), ids = Object.keys(owned).map(Number); const raised = (await cmd(s, 608))[8];
  check(raised === 100 + K.LL_NEWEST, 'the world is a land ' + raised + ' to every program (' + K.LL_NEWEST + ', and 100 for its stores)');
  await kill(s, host); const snap = bytesOf(host), regs = new Map(host.be.m);
  // the game of yesterday, which has the list of worlds
  const meet = async (src) => {
    let q = await boot(host, older(src), true); await untilMode(q, 1); await run(q, 5, 0); await press(q, BTN.A, 4); await run(q, 60, 0); let st = await tk(q, 0); const first = st.mode;
    await press(q, BTN.A, 4); await run(q, 10, 0); await press(q, BTN.A, 4); await run(q, 2200, 0); st = await tk(q, 0); host.drv.unbind();          // (longer than any save of the clock waits)
     return [first, st.mode];
  };
  const m = await meet(OLDGAME); check(m[0] === 9 && m[1] !== 2, 'the game of yesterday shows the world in its list and does not play it, whatever one presses (modes ' + m.join(', ') + ')');
  const after = bytesOf(host); check(after[3] === snap[3], 'and never writes its block: byte for byte as it was');
  s = await boot(host); await toPlay(s); await settle(s); let c = await countHere(s); check(same(c, owned, ids), 'the new game finds everything (' + show(c, ids) + ')'); await save(s); await kill(s, host);
  // the game from before the list: it knows slot 3 and no number of the world, and plays HOME on
  const kept = [K.I_BRONZE, K.I_TIN, K.B_BRICKS, K.I_RESIN];
  const ancient = async (src, quiet) => {
  let q = await boot(host, older(ANCIENT), true); await untilMode(q, 1); await run(q, 5, 0); await press(q, BTN.A, 4); await untilMode(q, 2, 6000); await cmd(q, 650); await goOld(q, bx, FLOOR + 1, bz);
  const inv = await cmd(q, 646); const sat = {}; for (let i = 0; i < 24; i++) if (inv[2 * i + 1]) sat[inv[2 * i]] = inv[2 * i + 1]; if (!quiet) check(sat[49] === 21, 'the game from before the list of worlds plays HOME on, and reads the satchel right: RESIN is 49 to it (' + JSON.stringify(sat) + ')');
  // it takes the crates for empty ones, and puts something in, breaks another, and builds one of its own
  for (let k = 0; k < 4; k++) { const e = await cmd(q, 647, bx - 5, FLOOR + 1, bz - 5); if (e[0] >= 0) break; } const slot = [...Array(24).keys()].find((i) => inv[2 * i] === 49); await cmd(q, 648, slot, 1); await cmd(q, 649);
  for (let k = 0; k < 4; k++) { const e = await cmd(q, 647, bx - 2, FLOOR + 1, bz - 5); if (e[0] >= 0) break; } await cmd(q, 649); const br = await cmd(q, 651, bx - 2, FLOOR + 1, bz - 5); if (!quiet) check(br[0] === 0, '(it can break the crate it takes for an empty one)'); await run(q, 60, 0);
  await cmd(q, 17); await run(q, 300, 0); await cmd(q, 17); await run(q, 300, 0); await kill(q, host);
  s = await boot(host, src); await toPlay(s); await go(s, bx, FLOOR + 1, bz); await settle(s); await settle(s); c = await countHere(s); return same(c, owned, kept);
  };
  check(await ancient(CART), 'back in the new game: what it put into a crate and what lay there before are together, what was in the crate it broke lies there as a bundle (' + show(c, kept) + ' of ' + show(owned, kept) + ')');
  const one = (await cmd(s, 616, 30, bx - 5, FLOOR + 1, bz - 5)); const st = stacksOf(wordsOf(one, 1), 0, 16); check(st.some((x) => x[0] === K.I_BRONZE && x[1] === 50) && st.some((x) => x[0] === K.I_RESIN && x[1] === 21), 'the crate holds both (' + JSON.stringify(st) + ')');
  await save(s); await kill(s, host); s = await boot(host); await toPlay(s); await settle(s); c = await countHere(s); check(same(c, owned, kept), 'and once more, read again'); host.drv.unbind();
  // the controls: a world whose number says nothing is played by the game of yesterday; an entry that always wins over the thing loses what lay in the crate
  const back = async () => { host.be.gen++; if (host.drv) host.drv.unbind(); host.drv = null; for (let i = 3; i < 16; i++) { host.bs.slots[i] = { a: null, b: null }; if (snap[i]) host.bs.write(i, 50, Buffer.from(snap[i], 'base64'), false); } host.be.m = new Map(regs); await turn(); };
  await back(); const lost = !(await ancient(mutate(CART, 'if (t != 0 && (thing_get(t, 4) & ST_M) == 0 && ((st_mg >> c) & 1) == 0 && !st_empty(t)) {', 'if (false) {'), true)); await kill(s, host); control(lost, 'an entry of the old game that always wins over the thing of the land: what lay in the crate is lost (' + show(c, kept) + ')');
  await back();
  { const b = Uint8Array.from(Buffer.from(snap[3], 'base64')), at = (1900 + 14) * 4; b[at] = K.LL_NEWEST; b[at + 1] = 0; host.bs.write(3, 60, b, false); }          // (this world has no list yet: its block alone says what it is)
  const m2 = await meet(OLDGAME); control(m2[0] === 2, 'a world without the 100 in its number is played by the game of yesterday (mode ' + m2[0] + ')');
}

async function main() {
  M = await L.openModule(MODULE);
  if (want('numbers')) await numbersSection();
  if (want('basics')) await basicsSection();
  if (want('washed')) await washedSection();
  if (want('full')) await fullSection();
  if (want('kept')) await keptSection();
  if (want('open')) await openSection();
  if (want('failing')) await failingSection();
  if (want('arrive')) await arriveSection();
  if (want('border')) await borderSection();
  if (want('damaged')) await damagedSection();
  LEVEL = 1;
  if (want('away')) await awaySection();
  if (want('old')) await oldSection();
  if (want('programs')) await programsSection();
  if (want('random')) await randomSection();
  for (const n of [...ONLY, ...SKIP]) check(asked.has(n), 'there is a section ' + n);          // (a name nobody knows would leave something out unseen)
  if (fails) { console.log('cairnlight_stores_test: FAIL (' + fails + ' of ' + checks + ' checks)'); process.exitCode = 1; }
  else console.log('cairnlight_stores_test: PASS (' + checks + ' checks) in ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
}
if (require.main === module) main().catch((e) => { console.log('FAIL exception ' + (e && e.stack || JSON.stringify(e))); console.log('cairnlight_stores_test: FAIL'); process.exitCode = 1; });
else module.exports = { RS, L, M: () => M, setLevel: (n) => { LEVEL = n; }, setMore: (text) => { MORE = text; }, mutate, rng, recipe, journey, nth, stretch, refused, randomRun, booksOf, fullOldWorld, books, landInto, listsInto, ANCIENT, hostOf, tallies, setKill: (n) => { KILL_IN = n; }, KILLED, K, CART, OLDGAME, FLOOR, Host, boot, older, run, tk, cmd, press, BTN, toPlay, untilMode, go, goOld, save, settle, kill, floor, give, put, fresh, listsOf, landOf, bodyOf, countHere, sum, same, show, LIFT, film, copyOf, hostFrom, bytesOf, open: async () => { M = await L.openModule(MODULE); return M; } };      // (for a look at a real world, and for pictures)
