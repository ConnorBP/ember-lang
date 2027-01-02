#!/usr/bin/env node
// blob_menu_page_test.cjs <REPO> [module.js]
// A game that is closed on the page never takes a stored save away from its player: the layer for the big saves in web/console/app.js (cut out and run in a vm, as in blob_leave_page_test)
// with the real console module and a game that has a menu, over a model of IndexedDB and localStorage that can stop at any moment, as a page does that is closed. The twin of
// console/tests/native_leave_saves_test.cpp (the handheld's host); the rules are in console/core/console_blob.hpp.
//   1. closed in its menu: the save it has not loaded stays, both copies of it; the settings, which it has loaded, are stored
//   2. after CONTINUE: what it holds is stored, also when the page is left twice; the other copy is the one from before the page was left, also when the browser dropped one of the writes
//   3. a new game: with nothing stored it is asked and stored; over a stored save it is kept away from it until it has saved once itself
//   4. a page that is closed while its saves are still being read, or that could not read them, writes nothing
//   5. another tab has made the first save meanwhile: the tab with the menu does not write over it, and says that there is a newer one
//   7. a game that loads in @entry gets its save there, on every start, after a Reset and after it was mended; a store that does not answer holds it no longer than before
//   6. the page ends after every single thing that reaches the store: a save always loads, the stored one or the next one of the same game
// Controls: the same page with the one line of each rule changed must lose the save. Node only. Without the rule in the module (a module older than it) the test says so and is skipped.
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || (process.env.EMBER_WEB_MODULE_DIR ? path.join(process.env.EMBER_WEB_MODULE_DIR, 'ember_console.js') : path.join(REPO, 'web', 'console', 'ember_console.js')));
const APP = path.join(REPO, 'web', 'console', 'app.js');
const BL = require(path.join(REPO, 'web', 'console', 'blob_leave.js')), PACER = require(path.join(REPO, 'web', 'console', 'blob_pacer.js'));
let failures = 0, checks = 0;
function check(c, what) { checks++; if (!c) { failures++; console.log('FAIL ' + what); } else console.log('ok   ' + what); }
function control(caught, what) { checks++; if (!caught) { failures++; console.log('FAIL control not caught: ' + what); } else console.log('control ' + what + ': caught'); }
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const until = async (f) => { for (let t = 0; t < 3000; t++) { if (f()) return true; await sleep(5); } return false; };

// The same game as in native_leave_saves_test.cpp. Button 4: CONTINUE, 5: NEW GAME, 1: NEW GAME that saves at once.
const GAME = `
global G: u8[64];
global playing: i64 = 0;
global gold: i64 = 0;
global sound: i64 = 0;
global t: i64 = 0;
fn put() { G[0] = (gold & 255) as u8; G[1] = ((gold >> 8) & 255) as u8; blob_save(G[..], 64 << 4); }
@on_tick
fn tick() {
    cls(1);
    t += 1;
    if (t == 1 && blob_load(G[..], 1) > 0) { sound = G[0] as i64; }
    if (playing == 0) {
        if (btnp(4) && blob_load(G[..], 0) > 0) { playing = 1; gold = (G[0] as i64) | ((G[1] as i64) << 8); }
        if (btnp(5)) { playing = 1; gold = 1000; }
        if (btnp(1)) { playing = 1; gold = 1000; put(); }
    } else if (t % 3 == 0) { gold += 1; }
    if (leaving() != 0) { put(); G[0] = (sound + 1) as u8; blob_save(G[..], 1 + (64 << 4)); }
}
`;

// ---- the browser's two stores. left: how many more things reach them before the page is gone (Infinity: it stays); drop: writes that are never done nor answered (the n-th, counted from 0)
function makeBrowser() {
  const w = { data: new Map(), ls: new Map(), left: Infinity, n: 0, hold: () => false, drop: () => false, writes: 0 };
  const reach = () => { if (w.n >= w.left) return false; w.n++; return true; };
  const later = (kind, f) => { if (!w.hold(kind)) setImmediate(() => { if (w.n < w.left) f(); }); };
  function conn() {
    return { close() {}, transaction(name, mode) {
      const tx = { commit() {} }, jobs = [], no = mode === 'readwrite' ? w.writes++ : -1;
      tx.objectStore = () => ({
        get(key) { const r = {}; later('get', () => { r.result = w.data.get(key); r.onsuccess && r.onsuccess(); }); return r; },
        put(value, key) { jobs.push(() => { w.data.set(key, value); }); return {}; },
        add(value, key) { jobs.push(() => { if (w.data.has(key)) { const e = new Error('the key is there'); e.name = 'ConstraintError'; throw e; } w.data.set(key, value); }); return {}; },
      });
      if (mode === 'readwrite' && !w.drop(no)) later('put', () => { if (!reach()) return; try { for (const j of jobs) j(); } catch (e) { tx.error = e; tx.onabort && tx.onabort(); return; } setImmediate(() => { if (w.n < w.left) tx.oncomplete && tx.oncomplete(); }); });
      return tx;
    } };
  }
  w.indexedDB = { open() { const r = {}; later('open', () => { r.result = conn(); r.onsuccess && r.onsuccess(); }); return r; } };
  w.localStorage = { get length() { return w.ls.size; }, key(i) { const k = [...w.ls.keys()][i]; return k === undefined ? null : k; }, getItem(k) { return w.ls.has(k) ? w.ls.get(k) : null; },
    setItem(k, v) { if (reach()) w.ls.set(k, String(v)); }, removeItem(k) { if (w.ls.has(k) && reach()) w.ls.delete(k); } };
  w.again = () => { w.left = Infinity; w.n = 0; w.hold = () => false; w.drop = () => false; w.writes = 0; };   // the browser is opened again
  return w;
}
const KEY = 't:blob:c:';
const rec = (counter, bytes) => ({ counter, crc: BL.crc32(bytes), bytes });
const world = (gold) => { const u = new Uint8Array(64); u[0] = gold & 255; u[1] = gold >> 8; return u; };
const copies = (w, s) => [w.data.get(KEY + s + 'a'), w.data.get(KEY + s + 'b')];
const sorted = (w, s) => copies(w, s).filter(Boolean).sort((x, y) => y.counter - x.counter);
const goldOf = (r) => (r ? r.bytes[0] | r.bytes[1] << 8 : -1);
const text = (w, s) => JSON.stringify(copies(w, s).map((r) => r && [r.counter, Array.from(r.bytes)]));
// what an evening of play has left: gold 699, then 700 in slot 0, settings in slot 1
function filled() { const w = makeBrowser(); w.data.set(KEY + '0a', rec(1, world(699))); w.data.set(KEY + '0b', rec(2, world(700))); w.data.set(KEY + '1a', rec(1, world(40))); return w; }

const SOURCE = fs.readFileSync(APP, 'utf8');
function once(src, a, b) { const n = src.split(a).length - 1; if (n !== 1) { console.log('FAIL app.js holds this ' + n + ' times, the test expects once: ' + a.slice(0, 90)); process.exit(1); } return src.replace(a, b); }
let factory = null;
async function page(w, change, game, asThePage) {
  const M = await factory();
  const a = SOURCE.indexOf('const BLOB_DB'), b = SOURCE.indexOf('  // What the player has in hand (pad_caps)');
  let src = once(SOURCE.slice(a, b), 'const STORE_LIMIT = 3000;', 'const STORE_LIMIT = 300;');
  for (const [from, to] of change || []) src = once(src, from, to);
  const said = [], elements = new Map();
  const element = () => ({ children: [], dataset: {}, hidden: false, setAttribute() {}, appendChild(c) { this.children.push(c); if (c.id) elements.set(c.id, c); return c; }, addEventListener() {}, textContent: '' });
  const sb = { indexedDB: w.indexedDB, IDBKeyRange: { bound: (lo, hi) => ({ lo, hi }) }, window: { EmberBlobLeave: BL, EmberBlobPacer: PACER }, document: { getElementById: (id) => elements.get(id) || null, createElement: element, body: element() },
    M, NS: 't:', saveRef: (id) => id, cartId: 'c', EMBED: false, crashed: false, loaded: true, trapped: false, idle: false, MID: '-', Date, setTimeout, clearTimeout, setImmediate, Promise, Uint8Array, ArrayBuffer, Uint32Array, console, PREVIEW_ID: '#link', store: { ls: () => w.localStorage },
    safe: (f) => f(), ABORT: {}, addLog: (t) => said.push(t), say2() {}, setStatus() {}, refreshChip() {}, refreshWorldSeed() {}, afterCall() {}, hideTrap() {}, showTrap() {}, powerCycle() {}, savesFresh: () => true, persistSaves() {}, stat: (n) => M._ec_stat(n), tickCore: (bits, ax) => M._ec_tick_ex(bits, ax[0], ax[1], ax[2], ax[3]) };
  const traps = [];
  Object.assign(sb, { enc: new TextEncoder(), parseDiag: (t) => t, markCompiling() {}, clearCompiling() {}, applyBackend() {}, webPadCaps: () => 384, newerBuildCheck() {}, madeGames: null, EP: { BoardWords: require(path.join(REPO, 'web', 'console', 'board_words.js')) }, showTrap: () => traps.push(M._ec_stat(11)), seam: { lastGood: { text: game || GAME } } });
  const sa = SOURCE.indexOf('  function sendSource(text, flags) {'), sb_ = SOURCE.indexOf('  function ecLoad(proj, flags) {');
  let send = SOURCE.slice(sa, sb_);
  for (const [from, to] of (asThePage && asThePage.change) || []) send = once(send, from, to);
  src += send;
  vm.createContext(sb);
  const api = vm.runInContext(src + '\n({ blobBind, blobPoll, blobLeave, handOver, sendSource, coreReset, state: () => ({ wait: blobWait, store: storeState, busy: blobBusy }) })', sb);
  if (asThePage) {
    const r = api.sendSource(game || GAME, 1);
    if (r.rc !== 0) { console.log('FAIL the game did not load: ' + r.diag); process.exit(1); }
    return { M, api, said, traps, tick: (b) => { const rc = M._ec_tick_ex(b || 0, 0, 0, 0, 0); api.blobPoll(false); return rc; }, ready: () => until(() => !api.state().wait), still: () => until(() => api.state().busy === 0) };
  }
  const bytes = new TextEncoder().encode(game || GAME), p = M._ec_src_buffer(bytes.length);
  M.HEAPU8.set(bytes, p);
  if (M._ec_load(bytes.length, 1) !== 0) { console.log('FAIL the game did not load: ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len())); process.exit(1); }
  api.blobBind('c', GAME);
  const tick = (b) => { M._ec_tick_ex(b || 0, 0, 0, 0, 0); api.blobPoll(false); };
  return { M, api, said, tick, log: () => M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()), ready: () => until(() => !api.state().wait), still: () => until(() => api.state().busy === 0) };
}
const PRESS = { menu: 0, go_on: 1 << 4, fresh: 1 << 5, fresh_saved: 1 << 1 };
// one evening: the page comes up, the player does one thing in the menu, the page is left (hidden, then closed)
async function evening(w, what, change, opts) {
  const o = opts || {}, p = await page(w, change, o.game);
  await p.ready();
  for (let i = 0; i < (o.ticks || 90); i++) { p.tick(i === 9 ? PRESS[what] : 0); if (i === 12) await p.still(); }
  if (o.before) await o.before(p);
  p.api.blobLeave();
  if (o.twice !== false) { await p.still(); p.api.blobLeave(); }
  if (o.end !== false) await p.still();
  return p;
}
async function newStart(w) { w.again(); const p = await page(w); await p.ready(); await p.still(); return p; }

(async () => {
  if (!fs.existsSync(MODULE)) { console.log('blob_menu_page_test: no console module at ' + MODULE); process.exit(1); }
  factory = require(MODULE);
  { const M = await factory(); if (typeof M._ec_blob_asks !== 'function') { console.log('blob_menu_page_test: skipped, the module is older than the rule (_ec_blob_asks; a rebuild is due)'); process.exit(0); } }
  const BLIND = [["storeState === 'ok' && stat(0) >= 60 && blobAsks()))", "storeState === 'ok' && stat(0) >= 60))"]];

  // ---- 1. closed in its menu ----
  {
    const w = filled(), was = text(w, 0), p = await evening(w, 'menu');
    check(text(w, 0) === was, '1: both copies of the save it has not loaded are as they were');
    check(goldOf(sorted(w, 1)[0]) === 41, '1: the settings, which it has loaded, are stored');
    check(/slot 0 holds a save/.test(p.log()), '1: the log says that slot 0 was kept');
    const w2 = filled(); w2.data.delete(KEY + '1a');
    const was2 = text(w2, 0), q = await evening(w2, 'menu');
    check(text(w2, 0) === was2 && copies(w2, 1).every((r) => !r) && w2.ls.size === 0 && q.log() === '', '1: a game that has loaded nothing is not asked at all: nothing is written anywhere');
    const w3 = filled(); w3.data.delete(KEY + '1a');
    const r = await evening(w3, 'menu', BLIND);
    control(/slot 0 holds a save/.test(r.log()), '1: without the question it is asked, and only the second rule keeps the save');
    const w4 = filled();
    await evening(w4, 'menu', null, { game: GAME.replace('if (t == 1 && ', 'if (t == 1) { blob_load(H[..], 0); }\n    if (t == 1 && ').replace('global G: u8[64];', 'global G: u8[64]; global H: u8[64];') });
    control(goldOf(sorted(w4, 0)[0]) === 0, '1: with every slot counted as loaded (the rules from before) the save is gone, 0 gold');
  }
  // ---- 2. CONTINUE ----
  {
    const w = filled(); await evening(w, 'go_on');
    const c = sorted(w, 0);
    check(goldOf(c[0]) > 720 && c[0].counter > 3, '2: what the game holds is stored (gold ' + goldOf(c[0]) + ', save ' + c[0].counter + ')');
    check(c[1].counter === 2 && goldOf(c[1]) === 700, '2: the other copy is the one from before the page was left (save ' + c[1].counter + '), though it was left twice');
    const wc = filled(); await evening(wc, 'go_on', [['return blobLeaveFrom && blobLeaveTick === stat(0) ? blobLeaveFrom[s] + blobLift[s] : 0;', 'return 0;']]);
    control(sorted(wc, 0)[1].counter > 2, '2: without the number of the first save of a closing both copies are of the closing');
    // the browser drops the last write of the closing: the entry in localStorage brings it, and it, too, leaves the copy from before alone
    for (const keep of [0, 1]) {
      const d = filled(); let no = -1;
      await evening(d, 'go_on', null, { twice: false, end: false, before: async () => { no = d.writes; d.drop = (n) => n >= no + 2 * keep; } });   // (slot 0 and slot 1 are written in each tick)
      await sleep(20);
      const entry = BL.decode(d.ls.get(KEY + 'ls:0') || ''), had = sorted(d, 0)[0].counter;
      const q = await newStart(d), e = sorted(d, 0);
      check(entry !== null && had === (keep ? 3 : 2) && e[0].counter === entry.counter && e[1].counter === 2 && q.M._ec_blob_counter(0) === entry.counter, '2: ' + (keep ? 'the last write' : 'every write') + ' of the closing was dropped: the next start brings the save, and the copy from before stays (' + e.map((x) => x.counter) + ')');
    }
    const d = filled();
    await evening(d, 'go_on', null, { twice: false, end: false, before: async () => { const no = d.writes; d.drop = (n) => n >= no + 2; } }); await sleep(20);
    { const k = KEY + 'ls:0', t = d.ls.get(k) || ''; d.ls.set(k, t.replace(/"f":\d+/, '"f":0')); }
    await newStart(d);
    control(sorted(d, 0)[1].counter > 2, '2: an entry that does not know the first number of its closing goes over the copy from before');
    // ... and then the game is closed in its menu: the save that came through the entry is a stored one like any other
    const m = filled();
    await evening(m, 'go_on', null, { twice: false, end: false, before: async () => { const no = m.writes; m.drop = (n) => n >= no; } }); await sleep(20);
    const entry = BL.decode(m.ls.get(KEY + 'ls:0') || ''); m.again();
    await evening(m, 'menu');
    check(entry && sorted(m, 0)[0].counter === entry.counter && goldOf(sorted(m, 0)[0]) === goldOf(entry), '2: the next evening ends in the menu: the save from the last moment of the evening before stays');
  }
  // ---- 3. a new game ----
  {
    const w = makeBrowser(); await evening(w, 'fresh');
    check(goldOf(sorted(w, 0)[0]) > 1020, '3: with nothing stored a new game is asked and stored (gold ' + goldOf(sorted(w, 0)[0]) + ')');
    const o = filled(), was = text(o, 0), p = await evening(o, 'fresh');
    check(text(o, 0) === was && /saves once when it begins/.test(p.log()), '3: over a stored save it is kept away from it, and the log says what to do');
    const s = filled(); await evening(s, 'fresh_saved');
    check(goldOf(sorted(s, 0)[0]) > 1020, '3: a new game that saved once when it began is stored when the page is left');
  }
  // ---- 4. saves that are not there yet ----
  {
    const w = filled(), was = text(w, 0) + text(w, 1); w.hold = (k) => k === 'get';
    const p = await page(w); p.api.blobLeave(); p.api.handOver(); await sleep(30);
    check(w.writes === 0 && w.ls.size === 0 && p.api.state().wait, '4: closed while the saves are being read: nothing is written');
    await p.ready();
    check(p.api.state().store === 'late', '4: the store does not answer: the game runs without its saves');
    for (let i = 0; i < 90; i++) p.tick(i === 9 ? PRESS.fresh_saved : 0);
    p.api.blobLeave(); await sleep(30);
    check(w.writes === 0 && w.ls.size === 0 && text(w, 0) + text(w, 1) === was, '4: and nothing it saves goes over them');
  }
  // ---- 5. two tabs ----
  for (const change of [null, [['if (first) os.add(rec, base + c); else os.put(rec, base + c);', 'os.put(rec, base + c);']]]) {
    const w = makeBrowser();
    const a = await page(w, change); await a.ready();
    for (let i = 0; i < 90; i++) a.tick(0);                       // the first tab stands in the menu, nothing is stored yet
    await evening(w, 'fresh_saved');                              // the second tab plays and is closed
    const was = text(w, 0), best = goldOf(sorted(w, 0)[0]);
    a.api.blobLeave(); await a.still(); a.api.blobLeave(); await a.still();
    const now = text(w, 0);
    if (change) control(now !== was, '5: a plain write goes over a copy of the other tab');
    else {
      check(now === was && best > 1020, '5: the save the other tab has made meanwhile stays (gold ' + best + ')');
      a.tick(1 << 1); await until(() => a.said.some((t) => /newer save/.test(t)));
      check(text(w, 0) === was && a.said.some((t) => /newer save/.test(t)), '5: a game begun in the first tab does not go over it either, and its player is told');
    }
  }
  // ---- 6. the page ends after every single thing that reaches the store ----
  {
    let ends = 0;
    for (const what of ['menu', 'go_on', 'fresh_saved']) {
      const bad = [];
      for (let left = 0; left < 60; left++) {
        const w = filled(); let all = 0;
        const p = await page(w); await p.ready();
        w.n = 0; w.left = left;
        for (let i = 0; i < 90 && w.n < left; i++) { p.tick(i === 9 ? PRESS[what] : 0); if (i === 12) await sleep(5); }
        if (w.n < left) { p.api.blobLeave(); await sleep(5); }
        if (w.n < left) { p.api.blobLeave(); await sleep(5); }
        all = w.n; ends++;
        const q = await newStart(w), b = sorted(w, 0)[0], g = goldOf(b);
        const fine = b && q.M._ec_blob_counter(0) === b.counter && (what === 'menu' ? g === 700 && b.counter === 2 : what === 'go_on' ? g >= 700 && g < 760 : g === 700 || (g >= 1000 && g < 1060));
        if (!fine) bad.push(left + ':' + g);
        if (all < left) break;                                    // the page reached its end: there is no later moment
      }
      check(bad.length === 0, '6: ' + what + ': the next start always finds a whole save, the stored one or the next (' + bad.join(' ') + ')');
    }
    check(ends > 20, '6: the page ended at ' + ends + ' different moments');
  }
  // ---- 7. a game that loads in @entry ----
  {
    const COUNT = 'global G: u8[64]; global b: i64 = 0;\n@entry fn boot() { if (blob_load(G[..], 0) > 0) { b = G[0] as i64; } }\n@on_tick fn tick() { cls(1); if (frame() == 5) { G[0] = (b + 1) as u8; blob_save(G[..], 64 << 4); } }\n';
    const starts = async (asThePage) => { const w = makeBrowser(), got = []; for (let n = 0; n < 3; n++) { w.again(); const p = await page(w, null, COUNT, asThePage); await p.ready(); for (let i = 0; i < 20; i++) p.tick(); p.api.blobLeave(); await p.still(); got.push(goldOf(sorted(w, 0)[0])); } return got.join(); };
    check(await starts({}) === '1,2,3', '7: a game that loads in @entry and counts its starts counts them');
    control(await starts({ change: [['    holdStart(text);\n', '']] }) === '1,1,1', '7: with @entry run before the saves are in it begins again every time');
    // a Reset, and a game whose @entry stopped and was mended while it ran
    const w = makeBrowser(); w.data.set(KEY + '0a', rec(3, world(7)));
    const p = await page(w, null, COUNT, {}); await p.ready();
    const settled = () => until(() => !p.M._ec_blob_pending(0) && p.api.state().busy === 0);   // (a second save waits for its second)
    for (let i = 0; i < 20; i++) p.tick();
    await settled();
    check(goldOf(sorted(w, 0)[0]) === 8, '7: the stored count goes on');
    p.api.coreReset(); await p.ready(); for (let i = 0; i < 20; i++) p.tick(); await settled();
    check(goldOf(sorted(w, 0)[0]) === 9, '7: and after a Reset, which starts the game again (' + goldOf(sorted(w, 0)[0]) + ')');
    const BAD = COUNT.replace('global b: i64 = 0;', 'global b: i64 = 0; global z: i64 = 0;').replace('{ if (blob_load', '{ G[0] = 99; blob_save(G[..], 64 << 4); z = 1 / z; if (blob_load'), was = text(w, 0);
    check(p.api.sendSource(BAD, 1).rc === 0, '7: a text whose @entry will stop is loaded');
    await p.ready();
    check(p.traps.length === 1 && p.tick() === 1, '7: its @entry stops when the saves are in, and the page shows it');
    p.api.blobLeave(); await settled();
    check(text(w, 0) === was, '7: nothing it saved before it stopped is stored');
    check(p.api.sendSource(COUNT + '// mended', 0).rc === 0, '7: the mended text, swapped in, starts afresh');
    await p.ready(); for (let i = 0; i < 20; i++) p.tick(); await settled();
    check(goldOf(sorted(w, 0)[0]) === 10, '7: and goes on from the stored count (' + goldOf(sorted(w, 0)[0]) + ')');
    // a store that does not answer
    const s = makeBrowser(); s.data.set(KEY + '0a', rec(3, world(7))); s.hold = (k) => k === 'get';
    const q = await page(s, null, COUNT, {}); await q.ready();
    for (let i = 0; i < 20; i++) q.tick();
    q.api.blobLeave(); await sleep(30);
    check(q.api.state().store === 'late' && s.writes === 0, '7: a store that does not answer: the game starts after the limit without its save, and writes nothing over it');
  }
  if (failures) { console.log('blob_menu_page_test: FAIL (' + failures + ' of ' + checks + ')'); process.exit(1); }
  console.log('blob_menu_page_test: PASS (' + checks + ' checks)');
  process.exit(0);
})().catch((e) => { console.log('FAIL exception ' + (e && e.stack || e)); process.exit(1); });
