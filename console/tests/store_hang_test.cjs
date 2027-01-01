#!/usr/bin/env node
// store_hang_test.cjs <REPO> [app.js]
// A save store (IndexedDB) that does not answer must not hold the game, and nothing may go over what could not be read. The page's layer for the big saves and the regions of an endless
// world is cut out of web/console/app.js and run in a vm against a model of IndexedDB whose answers can be held back, fail, or come late; web/console/region_store.js runs with a core of
// its own here. Rules, each with a control (the same source with the one line changed that keeps the rule must break it):
//   1. an open, a read that never answers: the game starts after the limit, told "none", and one line says so; a game that has no word for the store starts at once and hears nothing
//   2. until the store has answered: no save and no region is written or erased, also when the page goes away
//   3. it answers later and holds a save: the running game is not touched, the line offers it; still nothing is written; "Load" starts the game again and gives it the save;
//      "Keep" writes the running game over it, with a number above the old one, and erases the worlds the game erased meanwhile
//   4. it answers later and holds nothing: the line goes and saving works
//   5. an open or reads that fail are the same as silence, but are asked again
//   6. a write that never answers counts as not kept, the player is told once, the next save tries again; a region is tried again and nothing piles up in the store
// The limits are made ten times shorter here. Node only.
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm');
const REPO = path.resolve(process.argv[2] || '.');
const APP = process.argv[3] ? path.resolve(process.argv[3]) : path.join(REPO, 'web', 'console', 'app.js');
const { RegionStore, RegionDriver } = require(path.join(REPO, 'web', 'console', 'region_store.js'));
let failures = 0, checks = 0;
function check(c, what) { checks++; if (!c) { failures++; console.log('FAIL ' + what); } else console.log('ok   ' + what); }
function control(caught, what) { checks++; if (!caught) { failures++; console.log('FAIL control not caught: ' + what); } else console.log('control ' + what + ': caught'); }
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const until = async (f, ms = 6000) => { for (let t = 0; t < ms; t += 20) { if (f()) return true; await sleep(20); } return false; };

// ---- a model of IndexedDB: world.hold(kind) true: the request is kept and answered by world.release(); world.fail(kind) true: it fails. kinds: open, get, put ----
function makeIdb(data) {
  const world = { data: data || new Map(), held: [], hold: () => false, fail: () => false, opens: 0, puts: 0, writes: [] };
  const answer = (kind, f) => { if (world.hold(kind)) { world.held.push(f); return; } if (world.slow) setTimeout(f, world.slow); else setImmediate(f); };
  world.release = () => { world.hold = () => false; const all = world.held; world.held = []; for (const f of all) setImmediate(f); };
  function conn() {
    const db = { closed: false, close() { db.closed = true; } };
    db.transaction = (name, mode) => {
      if (db.closed) { const e = new Error('closing'); e.name = 'InvalidStateError'; throw e; }
      const tx = { commit() {} }, jobs = [];
      tx.objectStore = () => ({
        get(key) { const r = {}; answer('get', () => { if (world.fail('get')) { r.onerror && r.onerror(); return; } r.result = world.data.get(key); r.onsuccess && r.onsuccess(); }); return r; },
        getAllKeys(range, n) { const r = {}; answer('get', () => { if (world.fail('get')) { r.onerror && r.onerror(); return; } r.result = [...world.data.keys()].filter((k) => k >= range.lo && k <= range.hi).slice(0, n || 1e9); r.onsuccess && r.onsuccess(); }); return r; },
        put(value, key) { world.puts++; jobs.push(() => { world.data.set(key, value); world.writes.push(key); }); return {}; },
        add(value, key) { world.puts++; jobs.push(() => { if (world.data.has(key)) { const e = new Error('the key is there'); e.name = 'ConstraintError'; throw e; } world.data.set(key, value); world.writes.push(key); }); return {}; },
        delete(key) { jobs.push(() => { world.data.delete(key); world.writes.push('-' + key); }); return {}; },
      });
      if (mode === 'readwrite') setImmediate(() => answer('put', () => { if (world.fail('put')) { tx.onabort && tx.onabort(); return; } try { for (const j of jobs) j(); } catch (e) { tx.error = e; tx.onabort && tx.onabort(); return; } tx.oncomplete && tx.oncomplete(); }));
      return tx;
    };
    return db;
  }
  world.indexedDB = { open() { world.opens++; const r = {}; answer('open', () => { if (world.fail('open')) { r.onerror && r.onerror(); return; } r.result = conn(); r.onsuccess && r.onsuccess(); }); return r; } };
  return world;
}
function crc32(u8) { let c = 0xFFFFFFFF; for (let i = 0; i < u8.length; i++) { c ^= u8[i]; for (let k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1); } return (c ^ 0xFFFFFFFF) >>> 0; }
const rec = (counter, bytes) => ({ counter, crc: crc32(Uint8Array.from(bytes)), bytes: Uint8Array.from(bytes) });

// ---- the page: the layer, a core with four slots, and a document that keeps the line ----
const SOURCE = fs.readFileSync(APP, 'utf8');
function once(src, a, b) { const n = src.split(a).length - 1; if (n !== 1) { console.log('FAIL app.js holds this ' + n + ' times, the test expects once: ' + a.slice(0, 90)); process.exit(1); } return src.replace(a, b); }
function page(world, change) {
  const a = SOURCE.indexOf('const BLOB_DB'), b = SOURCE.indexOf('  // What the player has in hand (pad_caps)');
  if (a < 0 || b < a) { console.log('FAIL app.js has no big-save layer to cut out'); process.exit(1); }
  let src = SOURCE.slice(a, b);
  src = once(src, 'const STORE_LIMIT = 3000;', 'const STORE_LIMIT = 300;');
  src = once(src, 'storeLookMs = 5000;', 'storeLookMs = 300;');
  if (change) for (const [from, to] of change) src = once(src, from, to);
  const slots = [0, 1, 2, 3].map(() => ({ state: -1, len: 0, counter: 0, bytes: null, pending: false }));
  const M = {
    HEAPU8: new Uint8Array(400000), slots, starts: 0,
    _ec_blob_buffer: (s) => 1000 + s * 1000,
    _ec_blob_provide(s, len, state, counter) { slots[s] = { state, len, counter, bytes: Array.from(M.HEAPU8.slice(1000 + s * 1000, 1000 + s * 1000 + len)), pending: false }; M.given = (M.given || 0) + 1; },
    _ec_blob_pending: (s) => slots[s].pending, _ec_blob_len: (s) => slots[s].bytes.length, _ec_blob_counter: (s) => slots[s].counter,
    _ec_blob_data(s) { M.HEAPU8.set(slots[s].bytes, 1000 + s * 1000); return 1000 + s * 1000; }, _ec_blob_taken(s) { slots[s].pending = false; },
    _ec_blob_done(s, c, ok) { if (c === slots[s].counter && !slots[s].pending) slots[s].state = ok ? 2 : 3; },
    _ec_saves_dirty: () => 0, _ec_set_seed() {}, _ec_blob_used: () => 1, _ec_set_leaving() {},
  };
  const save = (s, bytes) => { slots[s] = { state: 1, len: bytes.length, counter: slots[s].counter + 1, bytes, pending: true }; };
  const lines = [], elements = new Map();
  const element = () => ({ children: [], dataset: {}, hidden: false, setAttribute() {}, appendChild(c) { this.children.push(c); if (c.id) elements.set(c.id, c); return c; }, addEventListener(t, f) { this['on' + t] = f; }, set textContent(v) { this.text = v; this.children = []; }, get textContent() { return (this.text || '') + this.children.map((c) => c.textContent).join('|'); } });
  const document = { getElementById: (id) => elements.get(id) || null, createElement: element, body: element() };
  const line = () => { const e = elements.get('storeLine'); return e && !e.hidden ? e.dataset.what : ''; };
  const press = (text) => { const e = elements.get('storeLine'); const k = e && !e.hidden && e.children.find((c) => c.text === text); if (!k) return false; k.onclick(); return true; };
  const world2 = { on: false, asked: [] };
  const sb = { IDBKeyRange: { bound: (lo, hi) => ({ lo, hi }) }, indexedDB: world.indexedDB, window: {}, document, M, NS: 't:', saveRef: (id) => id, cartId: 'c', EMBED: false, crashed: false, MID: '-', Date, setTimeout, clearTimeout, setImmediate, Promise, Uint8Array, ArrayBuffer, Uint32Array, console,
    safe: (f) => f(), ABORT: {}, EP: { CartFiles: { ENTRY: 'main.ember' } }, addLog: (t) => lines.push(t), say2() {}, setStatus() {}, refreshChip() {}, afterCall() {}, hideTrap() {}, showTrap() {}, powerCycle() {}, stat: () => 0, idle: false, savesFresh: () => true, persistSaves() {}, tickCore() {} };
  sb.seam = { lastGood: { text: 'blob_save' }, loadBuilt: (built, entry, send) => send(built.text) };
  sb.sendSource = (text) => { sb.api.handOver(); M.starts++; sb.api.blobBind('c', text); return { rc: 0 }; };
  vm.createContext(sb);
  sb.api = vm.runInContext(src + '\n({ blobBind, blobPoll, blobLeave, handOver, regionBackend, blobKeyBase, setDriver: (d) => { regionDriver = d; }, driver: () => ({ unread: () => storeState !== "ok", onUnread: () => storeWithout(blobGen) }), state: () => ({ wait: blobWait, store: storeState, silent: storeSilent }) })', sb);
  return Object.assign({ M, slots, save, lines, line, press, world }, sb.api);
}
const KEY = 't:blob:c:';
const stored = (w, s) => [w.data.get(KEY + s + 'a'), w.data.get(KEY + s + 'b')].filter(Boolean).sort((x, y) => y.counter - x.counter)[0];

(async () => {
  // 1 and 2, 3: an open that never answers, over a store that holds a save
  for (const kind of ['open', 'get']) {
    const w = makeIdb(new Map([[KEY + '0a', rec(56, [5, 6])], [KEY + '0b', rec(57, [5, 7])]]));
    w.hold = (k) => k === kind;
    const p = page(w), was = JSON.stringify([...w.data]);
    const t0 = Date.now(); p.blobBind('c', 'fn f() { blob_save(a, 0); }');
    check(p.state().wait === true, kind + ' never answers: the game waits at first');
    check(await until(() => !p.state().wait, 1500) && Date.now() - t0 >= 280, kind + ' never answers: it starts after the limit (' + (Date.now() - t0) + ' ms, limit 300)');
    check(p.slots.every((s) => s.state === 0) && p.line() === 'late' && /cannot be read right now/.test(p.lines.join()), kind + ' never answers: the cart is told "none" and the line says so (' + p.lines.join('; ') + ')');
    p.save(0, [1]); p.blobPoll(false); await sleep(30);
    check(p.slots[0].state === 3, kind + ' never answers: a save is answered NOT KEPT at once');
    p.save(0, [2]); p.blobLeave(); p.save(0, [3]); p.handOver(); await sleep(400);
    check(w.puts === 0 && JSON.stringify([...w.data]) === was, kind + ' never answers: nothing was written, also when the page goes away');
    const given = p.M.given;
    w.release();
    check(await until(() => p.line() === 'offer'), kind + ' answers later: the line offers the save (' + p.line() + ')');
    check(p.M.given === given && p.M.starts === 0, kind + ' answers later: the running game is not touched');
    p.save(0, [4]); p.blobPoll(true); await sleep(60);
    check(w.puts === 0 && p.slots[0].state === 3, kind + ' answers later: until the player decides nothing is written');
    check(p.press('Load my saves') && await until(() => !p.state().wait && p.slots[0].state === 2), kind + ': Load starts the game again');
    check(p.M.starts === 1 && p.slots[0].counter === 57 && p.slots[0].bytes.join() === '5,7' && p.line() === '' && w.puts === 0, kind + ': and gives it its newest save, untouched');
    p.save(0, [9]); p.blobPoll(false); await sleep(60);
    check(p.slots[0].state === 2 && stored(w, 0).counter === 58 && stored(w, 0).bytes[0] === 9, kind + ': from then on it saves as always');
  }
  // 3b. keep
  {
    const w = makeIdb(new Map([[KEY + '0a', rec(56, [5, 6])], [KEY + '0b', rec(57, [5, 7])]])); w.hold = (k) => k === 'open';
    const p = page(w); p.blobBind('c', 'blob_save'); await until(() => !p.state().wait); w.release(); await until(() => p.line() === 'offer');
    p.save(0, [1]); p.blobPoll(false);
    check(p.press('Replace my old saves') && p.line() === '' && p.M.starts === 0, 'Keep: the line goes, the game runs on');
    p.save(0, [2, 2]); p.blobPoll(false); await sleep(60);
    check(p.slots[0].state === 2 && stored(w, 0).bytes.join() === '2,2' && stored(w, 0).counter > 57, 'Keep: the next save is stored and is the newest (number ' + stored(w, 0).counter + ' over 57)');
    p.blobBind('c', 'blob_save'); await until(() => !p.state().wait);
    check(p.slots[0].bytes.join() === '2,2', 'Keep: the next start gives the kept game');
    const p2w = makeIdb(new Map([[KEY + '0b', rec(57, [5, 7])]])); p2w.hold = (k) => k === 'open';
    const q = page(p2w, [['blobLift[s] = r.best && r.best.counter !== blobGiven[s] ? r.best.counter : 0;', 'blobLift[s] = 0;']]);
    q.blobBind('c', 'blob_save'); await until(() => !q.state().wait); p2w.release(); await until(() => q.line() === 'offer'); q.press('Replace my old saves'); q.save(0, [2, 2]); q.blobPoll(false); await sleep(60);
    control(stored(p2w, 0).bytes.join() !== '2,2', 'a kept game whose numbers begin at 1 again loses against the old save');
  }
  // 4. nothing stored
  {
    const w = makeIdb(); w.hold = (k) => k === 'open';
    const p = page(w); p.blobBind('c', 'blob_save'); await until(() => !p.state().wait);
    check(p.line() === 'late', 'nothing stored: at first the page cannot know');
    w.release(); check(await until(() => p.state().store === 'ok') && p.line() === '', 'nothing stored: the store answers and the line goes, no question');
    p.save(1, [7]); p.blobPoll(false); await sleep(60);
    check(p.slots[1].state === 2 && stored(w, 1).bytes[0] === 7, 'nothing stored: saving works from then on');
  }
  // 1b. a game without a word for the store
  {
    const w = makeIdb(); w.hold = () => true;
    const p = page(w); p.blobBind('c', '@on_tick fn tick() { cls(0); }');
    check(p.state().wait === false, 'a game that has no saves in this store starts at once');
    await sleep(500); check(p.line() === '' && p.lines.length === 0, 'and its player hears nothing');
  }
  // 1c. a slow store is not a silent one: three answers, 130 ms each, are longer than the limit together (the sixteen slots are asked at once: one after the other they were longer than three limits, and the
  // game began without its saves)
  for (const change of [null, [['const stop = storeTimer(STORE_LIMIT, without, true);', 'const stop = storeTimer(STORE_LIMIT, without, false);']]]) {
    const w = makeIdb(new Map([[KEY + '3a', rec(5, [8])]])); w.slow = 130;
    const p = page(w, change); const t0 = Date.now(); p.blobBind('c', 'blob_load'); await until(() => !p.state().wait);
    if (!change) check(p.slots[3].state === 2 && p.line() === '' && Date.now() - t0 > 330 && Date.now() - t0 < 800, 'a store that is slow but answers is waited for: the save is there, no line (' + (Date.now() - t0) + ' ms, limit 300)');
    else control(p.slots[3].state === 0, 'a limit that does not hear the answers starts the game without a save that was on its way');
  }
  // 5. failures
  for (const kind of ['open', 'get']) {
    const w = makeIdb(new Map([[KEY + '2a', rec(5, [8])]])); w.fail = (k) => k === kind;
    const p = page(w); const t0 = Date.now(); p.blobBind('c', 'blob_load');
    check(await until(() => !p.state().wait) && p.line() === 'late', kind + ' fails: the game starts without its saves and the line says so (' + (Date.now() - t0) + ' ms)');
    p.save(2, [1]); p.blobPoll(false); await sleep(50);
    check(w.puts === 0 && p.slots[2].state === 3, kind + ' fails: nothing is written');
    w.fail = () => false;
    check(await until(() => p.line() === 'offer'), kind + ' fails, then works: it was asked again and the save is offered');
  }
  // 6. a write that never answers
  {
    const w = makeIdb(); const p = page(w); p.blobBind('c', 'blob_save'); await until(() => !p.state().wait);
    w.hold = (k) => k === 'put';
    p.save(0, [1]); p.blobPoll(true); await sleep(20); check(p.slots[0].state === 1, 'a write on its way: the game is told "writing"');
    check(await until(() => p.slots[0].state === 3, 1500) && p.line() === 'write', 'a write that never answers counts as not kept, and the line says so');
    const said = p.lines.length; w.hold = () => true;
    for (let i = 0; i < 4; i++) { p.save(0, [2 + i]); p.blobPoll(false); await until(() => p.slots[0].state === 3, 2500); }
    check(p.lines.length === said, 'and says it once (' + said + ')');
    check(w.puts === 1, 'the next saves ask the store first: no writes pile up in it (' + w.puts + ')');
    w.release(); await sleep(60);
    p.save(0, [42]); p.blobPoll(true); await until(() => p.slots[0].state === 2);
    check(p.slots[0].state === 2 && stored(w, 0).bytes[0] === 42, 'the store answers again: the next save is kept and is the newest');
  }
  // the controls of 1 and 2
  {
    const w = makeIdb(); w.hold = () => true;
    const p = page(w, [['const stop = storeTimer(STORE_LIMIT, without, true);', 'const stop = function () {};'], ['const stop = storeTimer(STORE_LIMIT, function () { over = true; storeSilent = true; resolve(none); if (onLimit) onLimit(); });', 'const stop = function () {};']]);
    p.blobBind('c', 'blob_save'); await sleep(1000);
    control(p.state().wait === true, 'without the limit the game waits for ever');
    const w2 = makeIdb(new Map([[KEY + '0b', rec(57, [5, 7])]])); w2.hold = (k) => k === 'open';
    const q = page(w2, [["if (storeState !== 'ok') {                    // nothing goes over", "if (false) {                    // nothing goes over"], ['if (id === blobId && blobUnread[slot]) {', 'if (false) {']]);
    q.blobBind('c', 'blob_save'); await until(() => !q.state().wait); q.save(0, [1]); q.blobPoll(false); w2.release(); await sleep(500);
    control(w2.puts > 0, 'without the guard a game that never saw its save writes into its slot');
  }

  // ---- the regions: a core that asks for the regions round the camera, and writes one the player changed ----
  const regionCore = () => {
    const q = [], M = { HEAP32: new Int32Array(64), HEAPU8: new Uint8Array(100000), loaded: [], written: [], erased: [], listed: [], cur: null };
    Object.assign(M, { ask: (kind, rx, bytes) => q.push({ kind, rx, bytes: bytes || [] }), _ec_reg_attach() {}, _ec_reg_flush() {}, _ec_reg_busy: () => 0, _ec_reg_req: () => 0, _ec_reg_data: () => 5000, _ec_reg_buffer: () => 9000,
      _ec_reg_pull() { const j = q.shift(); if (!j) return 0; M.HEAP32.set([7, 0, j.rx, 0, 1, j.bytes.length]); M.HEAPU8.set(j.bytes, 5000); return j.kind; },
      _ec_reg_loaded(lo, hi, rx, rz, status, n) { M.loaded.push([rx, status, Array.from(M.HEAPU8.slice(9000, 9000 + n))]); }, _ec_reg_written(lo, hi, rx, rz, c, st) { M.written.push([rx, st]); },
      _ec_reg_erased(lo, hi, ok) { M.erased.push(ok); }, _ec_reg_listed(st, n) { M.listed.push([st, n]); } });
    return M;
  };
  const land = async (w, change, opts) => {
    const p = page(w, change), C = regionCore();
    p.setDriver(null); p.blobBind('c', 'vox_endless(7)');
    const d = new RegionDriver(C, new RegionStore(p.regionBackend(), p.blobKeyBase('c'), null), Object.assign({ locks: null, unavailable: () => false }, p.driver(), opts));
    p.setDriver(d); d.bind();
    return { p, C, d, go: async (kind, rx, bytes) => { C.ask(kind, rx, bytes); d.poll(); } };
  };
  const house = async () => { const w = makeIdb(); const l = await land(w); await until(() => !l.p.state().wait); await l.go(1, 0); await until(() => l.C.loaded.length); await l.go(2, 0, [1, 2, 3]); await until(() => l.C.written.length); return w.data; };
  {
    const data = await house(); check([...data.keys()].some((k) => /reg:7:0:0:a$/.test(k)), 'land: a house is stored');
    const was = JSON.stringify([...data]);
    for (const kind of ['open', 'get']) {
      const w = makeIdb(new Map(data)); w.hold = (k) => k === kind;
      const l = await land(w); await until(() => !l.p.state().wait);
      await l.go(1, 0); await l.go(4, 0); check(await until(() => l.C.loaded.length === 1, 1500) && l.C.loaded[0][1] === 0, 'land, ' + kind + ' never answers: the land is made (told "none")');
      await sleep(20); check(l.C.listed.length === 1 && l.C.listed[0][0] === 0, 'land, ' + kind + ' never answers: the list of worlds is not answered with an empty one');
      await l.go(2, 0, [9]); await l.go(3, 0); await until(() => l.C.written.length === 1 && l.C.erased.length === 1);
      check(l.C.written[0][1] === 0 && l.C.erased[0] === 0 && w.puts === 0 && JSON.stringify([...w.data]) === was, 'land, ' + kind + ' never answers: a write and an erase are refused, the stored land is untouched');
      w.release(); check(await until(() => l.p.line() === 'offer'), 'land, ' + kind + ' answers later: the stored land is offered');
      await l.go(2, 0, [9]); await until(() => l.C.written.length === 2); check(l.C.written[1][1] === 0 && w.puts === 0, 'land: until the player decides no region is written');
      check(l.p.press('Replace my old saves'), 'land: Keep'); await sleep(60);
      check(![...w.data.keys()].some((k) => /reg:7:/.test(k)), 'land: Keep erases the world the game erased meanwhile');
      await l.go(2, 0, [9]); await until(() => l.C.written.length === 3); check(l.C.written[2][1] === 1, 'land: and its regions are written');
    }
    // the blobs answer, the first region does not (the store broke in between)
    const w = makeIdb(new Map(data)); let blobs = 8; w.hold = (k) => k === 'get' && blobs-- <= 0;
    const l = await land(w); await until(() => !l.p.state().wait); await l.go(1, 0);
    check(await until(() => l.C.loaded.length === 1, 4000) && l.C.loaded[0][1] === 0 && l.p.line() === 'late', 'land: the first region does not answer: the land is made and the line says so');
    w.release(); check(await until(() => l.p.line() === 'offer'), 'land: and is offered when the store answers');
    // a region that cannot be read later on is waited for, never shown as new land
    const w3 = makeIdb(new Map(data)); const m = await land(w3); await until(() => !m.p.state().wait); await m.go(1, 5); await until(() => m.C.loaded.length === 1);
    w3.fail = (k) => k === 'get'; await m.go(1, 0); await until(() => m.C.loaded.length === 2);
    check(m.C.loaded[1][1] === 3 && m.p.line() === '', 'land: a region that cannot be read in the middle of a game is asked for again (status 3)');
    w3.fail = () => false; await m.go(1, 0); await until(() => m.C.loaded.length === 3); check(m.C.loaded[2][1] === 1 && m.C.loaded[2][2].join() === '1,2,3', 'land: and comes with its house');
    // a region write that never answers
    w3.hold = (k) => k === 'put'; const puts = w3.puts; await m.go(2, 0, [4]); check(await until(() => m.C.written.length === 1, 1500) && m.C.written[0][1] === 0 && m.p.line() === 'write', 'land: a write that never answers is answered "failed" and told');
    w3.hold = () => true; await m.go(2, 0, [5]); await until(() => m.C.written.length === 2, 2500); check(w3.puts === puts + 1, 'land: the next try asks first, no writes pile up');
    w3.release(); await sleep(50); await m.go(2, 0, [6]); await until(() => m.C.written.length === 3); check(m.C.written[2][1] === 1, 'land: and goes through when the store answers');
    // controls
    const w4 = makeIdb(new Map(data)); w4.hold = (k) => k === 'open'; const n = await land(w4, null, { unread: () => false, onUnread: null }); await until(() => !n.p.state().wait);
    n.C.ask(1, 0); n.d.poll(); await sleep(1200); control(n.C.loaded.length === 0 || n.C.loaded[0][1] === 3, 'without unread() the land is never made while the store is silent');
    const w5 = makeIdb(new Map(data)); w5.hold = (k) => k === 'open'; let blind = true; const o = await land(w5, null, { unread: () => blind }); await until(() => !o.p.state().wait);
    await o.go(1, 0); await until(() => o.C.loaded.length); blind = false; w5.release(); await sleep(50); await o.go(2, 0, [9]); await until(() => o.C.written.length === 1);
    control(o.C.written[0][1] === 1, 'a driver that forgets that the land was never read writes the empty region over the house');
  }
  console.log(failures ? 'store_hang_test: FAIL (' + failures + ' of ' + checks + ')' : 'store_hang_test: PASS (' + checks + ' checks)');
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.log('FAIL exception ' + (e && e.stack || e)); process.exit(1); });
