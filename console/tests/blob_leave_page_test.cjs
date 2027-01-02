#!/usr/bin/env node
// blob_leave_page_test.cjs <REPO>
// The page's side of the save of the last moment (web/console/blob_leave.js + the layer for the big saves in web/console/app.js, cut out and run in a vm against a model of
// IndexedDB whose writes can be dropped, as a browser drops a transaction that was started while the page was being left, and a model of localStorage). The cases of the numbers
// (the counters of the store, blobGiven, blobLift) are written down here, each with a control: the same source with the one line changed that keeps the rule must break it.
//   1. leaving: what waits, and what was written without an answer, is in localStorage (the newest of each slot); a new page gives the game that save and writes it to the store
//   2. numbers: an entry above the store is used; the same, or an older one, is dropped and written nowhere; a deleted save (length 0) is a save with a number
//   3. a damaged entry is dropped; a damaged store, a store that does not read, a late one: nothing is written and nothing is taken over
//   4. a save that is not let through (late, offered, unread, damaged) is not put there either
//   5. the player's own choices: keep (the numbers go on above the entry), load, an import or a restore (entries of the game go), two tabs
//   6. a full or absent localStorage works as today
//   7. what another tab, an older page, an import or a page from the back/forward cache saved is never overtaken, whatever the numbers say
//   8. the slots of one leave are kept together or not at all
//   9. an endless world: no save of the last moment while a region of that moment lies neither in its journal nor in the store
//  10. every other key of the page goes first when localStorage is full
// Node only.
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm');
const REPO = path.resolve(process.argv[2] || '.');
const APP = path.join(REPO, 'web', 'console', 'app.js');
const BL = require(path.join(REPO, 'web', 'console', 'blob_leave.js'));
const PACER = require(path.join(REPO, 'web', 'console', 'blob_pacer.js'));
let failures = 0, checks = 0;
function check(c, what) { checks++; if (!c) { failures++; console.log('FAIL ' + what); } else console.log('ok   ' + what); }
function control(caught, what) { checks++; if (!caught) { failures++; console.log('FAIL control not caught: ' + what); } else console.log('control ' + what + ': caught'); }
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const until = async (f, ms = 4000) => { for (let t = 0; t < ms; t += 10) { if (f()) return true; await sleep(10); } return false; };
const NSLOTS = 16;

// ---- IndexedDB: world.hold(kind) true: the request is kept for ever (a write that is held is also never applied: the browser dropped it) ----
function makeIdb(data) {
  const world = { data: data || new Map(), hold: () => false, fail: () => false, puts: 0, writes: [] };
  const answer = (kind, f) => { if (world.hold(kind)) return; setImmediate(f); };
  function conn() {
    const db = { closed: false, close() { db.closed = true; } };
    db.transaction = (name, mode) => {
      const tx = { commit() {} }, jobs = [];
      tx.objectStore = () => ({
        get(key) { const r = {}; answer('get', () => { if (world.fail('get') || (world.failKey && world.failKey(key))) { r.onerror && r.onerror(); return; } r.result = world.data.get(key); r.onsuccess && r.onsuccess(); }); return r; },
        getAllKeys(range, n) { const r = {}; answer('get', () => { r.result = [...world.data.keys()].filter((k) => k >= range.lo && k <= range.hi).slice(0, n || 1e9); r.onsuccess && r.onsuccess(); }); return r; },
        put(value, key) { world.puts++; jobs.push(() => { world.data.set(key, value); world.writes.push(key); }); return {}; },
        add(value, key) { world.puts++; jobs.push(() => { if (world.data.has(key)) { const e = new Error('the key is there'); e.name = 'ConstraintError'; throw e; } world.data.set(key, value); world.writes.push(key); }); return {}; },
        delete(key) { jobs.push(() => { world.data.delete(key); }); return {}; },
      });
      if (mode === 'readwrite') { const dropped = world.hold('put'); setImmediate(() => { if (!dropped) answer('put', () => { if (world.fail('put')) { tx.onabort && tx.onabort(); return; } try { for (const j of jobs) j(); } catch (e) { tx.error = e; tx.onabort && tx.onabort(); return; } tx.oncomplete && tx.oncomplete(); }); }); }
      return tx;
    };
    return db;
  }
  world.indexedDB = { open() { const r = {}; answer('open', () => { r.result = conn(); r.onsuccess && r.onsuccess(); }); return r; } };
  return world;
}
// ---- localStorage ----
function makeLs(o) {
  o = o || {};
  const m = new Map();
  return { m, o, get length() { return m.size; }, key(i) { const k = [...m.keys()][i]; return k === undefined ? null : k; }, getItem(k) { return m.has(k) ? m.get(k) : null; },
    setItem(k, v) { if (o.full) { const e = new Error('full'); e.name = 'QuotaExceededError'; throw e; } m.set(k, String(v)); }, removeItem(k) { m.delete(k); } };
}
const crc32 = BL.crc32;
// the rule from before the line: an entry is taken when its number is higher (for the controls)
const BY_NUMBER = Object.assign({}, BL, { decide: (e, best) => (!e ? 'none' : e.counter > (best ? best.counter : 0) ? 'use' : 'drop') });
const rec = (counter, bytes) => ({ counter, crc: crc32(Uint8Array.from(bytes)), bytes: Uint8Array.from(bytes) });
const KEY = 't:blob:c:', BASE = 't:blob:c:';
const stored = (w, s) => [w.data.get(KEY + s + 'a'), w.data.get(KEY + s + 'b')].filter(Boolean).sort((x, y) => y.counter - x.counter)[0];
const entryOf = (ls, s) => { const t = ls.getItem(BL.key(BASE, s)); return t === null ? null : BL.decode(t); };
// an entry that follows what the store holds now (w), or the line given
const putEntry = (ls, s, c, bytes, w, line) => ls.setItem(BL.key(BASE, s), BL.encode(c, Uint8Array.from(bytes), line || [BL.pair(w && stored(w, s) ? stored(w, s) : null)]));
// the turns of the promise queue a leaving page still has (its task ends, nothing else runs): the entries are written in them
const turns = async () => { for (let i = 0; i < 12; i++) await null; };

const SOURCE = fs.readFileSync(APP, 'utf8');
function once(src, a, b) { const n = src.split(a).length - 1; if (n !== 1) { console.log('FAIL app.js holds this ' + n + ' times, the test expects once: ' + a.slice(0, 90)); process.exit(1); } return src.replace(a, b); }
// the page: world (IndexedDB), ls (localStorage, shared by the pages of one browser); opts.noLs: the browser has none; change: [[from, to]] of the source (a control)
function page(world, ls, change, opts) {
  opts = opts || {};
  const a = SOURCE.indexOf('const BLOB_DB'), b = SOURCE.indexOf('  // What the player has in hand (pad_caps)');
  let src = SOURCE.slice(a, b);
  src = once(src, 'const STORE_LIMIT = 3000;', 'const STORE_LIMIT = 300;');
  src = once(src, 'storeLookMs = 5000;', 'storeLookMs = 300;');
  if (change) for (const [from, to] of change) src = once(src, from, to);
  const slots = []; for (let i = 0; i < NSLOTS; i++) slots.push({ state: -1, len: 0, counter: 0, bytes: [], pending: false });
  const M = {
    HEAPU8: new Uint8Array(400000), slots, starts: 0, provided: [],
    _ec_blob_buffer: (s) => 1000 + s * 1000,
    _ec_blob_provide(s, len, state, counter) { slots[s] = { state, len, counter, bytes: Array.from(M.HEAPU8.slice(1000 + s * 1000, 1000 + s * 1000 + len)), pending: false }; M.provided.push([s, len, state, counter]); },
    _ec_blob_pending: (s) => slots[s].pending, _ec_blob_len: (s) => slots[s].bytes.length, _ec_blob_counter: (s) => slots[s].counter,
    _ec_blob_data(s) { M.HEAPU8.set(slots[s].bytes, 1000 + s * 1000); return 1000 + s * 1000; }, _ec_blob_taken(s) { slots[s].pending = false; },
    _ec_blob_done(s, c, ok) { if (c === slots[s].counter && !slots[s].pending) slots[s].state = ok ? 2 : 3; },
    _ec_saves_dirty: () => 0, _ec_set_seed() {}, ticks: 0, frames: 1000, onTick: null, used: 1, _ec_blob_used: () => M.used, asks: 1, _ec_blob_asks: () => M.asks, _ec_set_leaving() {},
  };
  const save = (s, bytes) => { slots[s] = { state: 1, len: bytes.length, counter: slots[s].counter + 1, bytes, pending: true }; };
  const lines = [], elements = new Map();
  const element = () => ({ children: [], dataset: {}, hidden: false, setAttribute() {}, appendChild(c) { this.children.push(c); if (c.id) elements.set(c.id, c); return c; }, addEventListener(t, f) { this['on' + t] = f; }, set textContent(v) { this.text = v; this.children = []; }, get textContent() { return (this.text || '') + this.children.map((c) => c.textContent).join('|'); } });
  const document = { getElementById: (id) => elements.get(id) || null, createElement: element, body: element() };
  const line = () => { const e = elements.get('storeLine'); return e && !e.hidden ? e.dataset.what : ''; };
  const press = (text) => { const e = elements.get('storeLine'); const k = e && !e.hidden && e.children.find((c) => c.text === text); if (!k) return false; k.onclick(); return true; };
  const sb = { IDBKeyRange: { bound: (lo, hi) => ({ lo, hi }) }, indexedDB: world.indexedDB, window: { EmberBlobLeave: opts.BL || BL, EmberBlobPacer: PACER }, document, M, NS: 't:', saveRef: (id) => id, cartId: 'c', EMBED: false, crashed: false, MID: '-', Date, setTimeout, clearTimeout, setImmediate, Promise, Uint8Array, ArrayBuffer, Uint32Array, console,
    PREVIEW_ID: '#link', store: { ls: () => (opts.noLs ? null : ls) }, safe: (f) => f(), ABORT: {}, EP: { CartFiles: { ENTRY: 'main.ember' } }, addLog: (t) => lines.push(t), say2() {}, setStatus() {}, refreshChip() {}, afterCall() {}, hideTrap() {}, showTrap() {}, powerCycle() {}, stat: (n) => (n === 0 ? M.frames : 0), idle: false, savesFresh: () => true, persistSaves() {}, tickCore() { M.ticks++; if (M.onTick) M.onTick(); } };
  sb.seam = { lastGood: { text: 'blob_save' }, loadBuilt: (built, entry, send) => send(built.text) };
  sb.sendSource = (text) => { sb.api.handOver(); M.starts++; sb.api.blobBind('c', text); return { rc: 0 }; };
  vm.createContext(sb);
  sb.api = vm.runInContext(src + '\n({ blobBind, blobPoll, blobLeave, handOver, lsDropGame, setHold: (v) => { worldsHold = v; }, setRegions: (d) => { regionDriver = d; }, state: () => ({ wait: blobWait, store: storeState, busy: blobBusy }) })', sb);
  return Object.assign({ M, slots, save, lines, line, press, world, ls }, sb.api);
}
// a started page: the store read, the game running
async function start(world, ls, change, opts) { const p = page(world, ls, change, opts); p.blobBind('c', 'blob_save blob_load'); await until(() => !p.state().wait); return p; }
const idle = (p) => until(() => p.state().busy === 0);
// a page that is left while the store drops the write: the writes of the tab never reach the store
const drops = (w) => { w.hold = (k) => k === 'put'; };

(async () => {
  // ---- 1. leaving ----
  {
    const w = makeIdb(), ls = makeLs();
    const p = await start(w, ls);
    p.save(0, [1]); p.blobPoll(false); await idle(p);   // an ordinary write, answered
    check(stored(w, 0).counter === 1, '1: the first save went to the store');
    drops(w);
    p.save(0, [2]); p.blobPoll(false);                  // the gap is on: this one waits in the core
    p.save(0, [3]); p.blobLeave(); await turns();                      // the page is left: its write is started and dropped
    const e = entryOf(ls, 0);
    check(e && e.counter === 3 && e.bytes.join() === '3', '1: the save of the last moment is in localStorage with its number (' + (e ? e.counter : 'none') + ')');
    check(stored(w, 0).counter === 1, '1: the store never got it (the write was dropped)');
    w.hold = () => false;
    const q = await start(w, ls);
    check(q.slots[0].state === 2 && q.slots[0].counter === 3 && q.slots[0].bytes.join() === '3', '1: the next start gives the game the newest save (' + q.slots[0].counter + ')');
    check(await until(() => stored(w, 0) && stored(w, 0).counter === 3) && stored(w, 0).bytes[0] === 3, '1: and writes it to the store');
    check(await until(() => entryOf(ls, 0) === null), '1: the entry goes only after that write was answered');
    q.save(0, [4]); q.blobPoll(false); await idle(q);
    check(stored(w, 0).counter === 4 && stored(w, 0).bytes[0] === 4, '1: the game saves on above it (' + stored(w, 0).counter + ')');

    // a write that was started and has not answered (in flight), and a save that waits behind it: the newest of them is in the entry
    const w2 = makeIdb(), ls2 = makeLs(); const r = await start(w2, ls2);
    drops(w2); r.save(1, [1]); r.blobPoll(false);
    check(entryOf(ls2, 1) === null, '1: while the page stays nothing is put into localStorage (the write may still answer)');
    r.blobLeave(); await turns();
    check(entryOf(ls2, 1) && entryOf(ls2, 1).counter === 1, '1: a write that has not answered when the page is left goes there too');
    r.save(1, [2]); r.blobLeave(); await turns();
    check(entryOf(ls2, 1).counter === 2 && entryOf(ls2, 1).bytes[0] === 2, '1: and a newer one replaces it; no older one comes back');
    r.blobLeave(); await turns();
    check(entryOf(ls2, 1).counter === 2, '1: leaving twice (hidden, then pagehide) changes nothing');
    r.save(2, [9]); r.save(3, [8]); r.blobLeave(); await turns();
    check(entryOf(ls2, 2).bytes[0] === 9 && entryOf(ls2, 3).bytes[0] === 8, '1: every slot has its own entry');
    // controls
    const wc = makeIdb(), lsc = makeLs(); const c = await start(wc, lsc, [['if (force) lsLeave();', 'if (false) lsLeave();']]);
    drops(wc); c.save(0, [1]); c.blobLeave(); await turns(); wc.hold = () => false; const c2 = await start(wc, lsc);
    control(c2.slots[0].state === 0 && lsc.m.size === 0, '1: without the entries of the last moment the dropped save is gone after the next start');
  }
  // ---- 2. numbers ----
  {
    // newer than the store: used and written; an older and the same one: dropped, nothing written
    for (const [entry, hold, name] of [[7, 7, 'the same as the store'], [5, 7, 'older than the store']]) {
      const w = makeIdb(new Map([[KEY + '0a', rec(hold, [70])]])), ls = makeLs(); putEntry(ls, 0, entry, [70], w);
      const p = await start(w, ls);
      check(p.slots[0].counter === hold && p.slots[0].bytes.join() === '70' && entryOf(ls, 0) === null && w.puts === 0, '2: an entry ' + name + ' is dropped, the game gets the store\'s save, nothing is written (puts ' + w.puts + ')');
    }
    const w = makeIdb(new Map([[KEY + '0a', rec(7, [70])], [KEY + '0b', rec(6, [60])]])), ls = makeLs(); putEntry(ls, 0, 8, [80], w);
    const p = await start(w, ls);
    check(p.slots[0].counter === 8 && p.slots[0].bytes.join() === '80' && p.slots[0].state === 2, '2: an entry above the store is the newest copy: the game gets it');
    check(await until(() => entryOf(ls, 0) === null) && stored(w, 0).counter === 8 && w.data.get(KEY + '0b').counter === 8 && w.data.get(KEY + '0a').counter === 7, '2: it goes to the older copy (b) and the newer one stays; then the entry goes');
    p.save(0, [81]); p.blobPoll(false); await idle(p);
    check(p.slots[0].counter === 9 && stored(w, 0).counter === 9, '2: the next save of the game is numbered above it (' + p.slots[0].counter + ')');
    // no store copy at all
    const w3 = makeIdb(), ls3 = makeLs(); putEntry(ls3, 2, 1, [1, 2]);
    const p3 = await start(w3, ls3);
    check(p3.slots[2].counter === 1 && p3.slots[2].bytes.join() === '1,2' && await until(() => stored(w3, 2) && stored(w3, 2).counter === 1), '2: an empty store takes the entry as its first save');
    // a delete: the store holds an empty save with a higher number than an old entry
    const w4 = makeIdb(new Map([[KEY + '1a', rec(3, [])]])), ls4 = makeLs(); putEntry(ls4, 1, 2, [7, 7], null, [[1, 5]]);
    const p4 = await start(w4, ls4);
    check(p4.slots[1].len === 0 && p4.slots[1].counter === 3 && entryOf(ls4, 1) === null, '2: an old entry does not bring a deleted save back');
    // a delete that was in flight when the page was left: the entry is empty and newer; it deletes
    const w5 = makeIdb(new Map([[KEY + '1a', rec(2, [7, 7])]])), ls5 = makeLs();
    const p5 = await start(w5, ls5); drops(w5); p5.save(1, []); p5.blobLeave(); await turns(); w5.hold = () => false;
    const p6 = await start(w5, ls5);
    check(p6.slots[1].len === 0 && p6.slots[1].counter === 3 && p6.slots[1].state === 2, '2: a delete of the last moment is also kept: the next start has no save');
    // controls
    const wg = makeIdb(new Map([[KEY + '0a', rec(7, [70])]])), lsg = makeLs(); putEntry(lsg, 0, 5, [5], null, [[4, 4]]);
    const g = await start(wg, lsg, [["if (d === 'use') use.push(x);", "if (d !== 'none') use.push(x);"]]);
    control(g.slots[0].counter === 5, '2: an old entry that is used all the same overtakes a newer save');
    const wh = makeIdb(new Map([[KEY + '0a', rec(7, [70])]])), lsh = makeLs(); putEntry(lsh, 0, 8, [80], wh);
    const h = await start(wh, lsh, [['lastMoment.forEach(function (x) { blobStoreEntry(id, x[0], x[1]); });', '']]);
    await idle(h);
    control(h.slots[0].counter === 8 && stored(wh, 0).counter === 7, '2: an entry that the game gets but that is not written to the store leaves the store behind the game');
    const wi = makeIdb(new Map([[KEY + '0a', rec(7, [70])]])), lsi = makeLs(); putEntry(lsi, 0, 8, [80], wi);
    const i = await start(wi, lsi, [['lsDrop(id, slot, known.damaged ? undefined : counter);', '']]);
    await idle(i);
    control(entryOf(lsi, 0) !== null, '2: without the drop after the answer the entry stays for ever');
    const wj = makeIdb(new Map([[KEY + '0a', rec(7, [70])]])), lsj = makeLs(); putEntry(lsj, 0, 8, [80], wj); wj.hold = (k) => k === 'put';
    const j = await start(wj, lsj); await idle(j);   // (the write is dropped: the limit of the store ends it)
    check(entryOf(lsj, 0) && entryOf(lsj, 0).counter === 8, '2: while the write has not been answered (it is dropped) the entry stays');
    const jj = await start(wj, lsj); wj.hold = () => false;
    check(jj.slots[0].counter === 8, '2: and the next start takes it again'); await idle(jj);
  }
  // ---- 3. damaged things ----
  {
    const w = makeIdb(new Map([[KEY + '0a', rec(2, [20])]])), ls = makeLs(); ls.setItem(BL.key(BASE, 0), BL.encode(9, Uint8Array.from([9]), [BL.pair(stored(w, 0))]).replace('"k":', '"k":1,"x":'));
    putEntry(ls, 1, 4, [4]); ls.setItem(BL.key(BASE, 1), ls.getItem(BL.key(BASE, 1)).slice(0, -9));
    const p = await start(w, ls);
    check(p.slots[0].counter === 2 && p.slots[1].state === 0 && ls.getItem(BL.key(BASE, 0)) === null && ls.getItem(BL.key(BASE, 1)) === null && w.puts === 0, '3: damaged entries are dropped, the game gets what the store holds, nothing is written');
    const wc = makeIdb(new Map([[KEY + '0a', rec(2, [20])]])), lsc = makeLs(); lsc.setItem(BL.key(BASE, 0), BL.encode(9, Uint8Array.from([9]), [BL.pair(stored(wc, 0))]).replace('"b":"CQ=="', '"b":"Cg=="'));
    const c = await start(wc, lsc);
    // (the checksum rule itself has its control in blob_leave_test.cjs)
    check(c.slots[0].counter === 2, '3: an entry with changed bytes does not overtake');
    // a damaged store (both copies bad): the entry is left alone, nothing is written, the game starts damaged
    const wd = makeIdb(new Map([[KEY + '0a', { counter: 3, crc: 1, bytes: Uint8Array.from([1]) }], [KEY + '0b', { counter: 4, crc: 1, bytes: Uint8Array.from([2]) }]])), lsd = makeLs(); putEntry(lsd, 0, 9, [9]);
    const d = await start(wd, lsd);
    check(d.slots[0].state === 4 && wd.puts === 0 && entryOf(lsd, 0) && entryOf(lsd, 0).counter === 9, '3: over a damaged world nothing is written (the entry is kept, the game is told "damaged")');
    d.save(0, [5]); d.blobPoll(true); await turns();
    check(entryOf(lsd, 0).counter === 9 && wd.puts === 0, '3: and a save over it is neither written nor put into localStorage');
    const wd2 = makeIdb(new Map([[KEY + '0a', { counter: 3, crc: 1, bytes: Uint8Array.from([1]) }]])), lsd2 = makeLs(); putEntry(lsd2, 0, 9, [9]);
    const dd = await start(wd2, lsd2, [["const e = r.damaged ? null : lsTake(id, s);", "const e = lsTake(id, s);"]]);
    await idle(dd);
    control(dd.slots[0].state !== 4 || wd2.puts > 0, '3: if damaged slots took part the entry would be written over the damaged world');
    // a read that fails: nothing is taken
    const wf = makeIdb(new Map([[KEY + '0a', rec(2, [20])]])), lsf = makeLs(); putEntry(lsf, 0, 9, [9], wf); wf.fail = (k) => k === 'get';
    const f = page(wf, lsf); f.blobBind('c', 'blob_save'); await until(() => !f.state().wait && f.state().store === 'late', 6000);
    check(f.slots[0].state === 0 && wf.puts === 0 && entryOf(lsf, 0) && entryOf(lsf, 0).counter === 9, '3: a store that does not read: the game starts without saves, the entry is not touched, nothing is written');
  }
  // ---- 3b. one slot does not read while another holds an entry above its store: the store is "late" ----
  {
    const mk = () => { const w = makeIdb(new Map([[KEY + '0a', rec(2, [20])]])), ls = makeLs(); putEntry(ls, 0, 6, [60], w); w.failKey = (k) => k.indexOf(KEY + '1') === 0; return [w, ls]; };
    const [w, ls] = mk(); const p = page(w, ls); p.blobBind('c', 'blob_save'); await until(() => !p.state().wait && p.state().store === 'late', 6000); await idle(p);
    check(p.state().store === 'late' && p.slots[0].counter === 2 && w.puts === 0 && entryOf(ls, 0) && entryOf(ls, 0).counter === 6, '3b: a slot that does not read makes the store late: the game gets what the store holds, nothing is written, the entry waits');
    w.failKey = () => false;
    check(await until(() => p.line() === 'offer'), '3b: the store reads again: the player is asked (the entry is newer)');
    check(p.press('Load my saves') && await until(() => !p.state().wait && p.slots[0].counter === 6 && p.slots[0].bytes.join() === '60'), '3b: Load starts the game with the entry');
    check(await until(() => stored(w, 0).counter === 6 && entryOf(ls, 0) === null), '3b: and it is written to the store, then the entry goes');
    const [w2, ls2] = mk();
    const c = page(w2, ls2, [['const lastMoment = got.some(slotUnread) ? [] : lsPlan(id, got);', 'const lastMoment = lsPlan(id, got);'], ["if (!db || storeState !== 'ok') return false;", 'if (!db) return false;'], ["if (r.failed || r.damaged || storeState !== 'ok') return false;", 'if (r.failed || r.damaged) return false;']]);
    c.blobBind('c', 'blob_save'); await until(() => !c.state().wait && c.state().store === 'late', 6000); await idle(c);
    control(w2.puts > 0, '3b: without the gate the entry is written while the store is late');
  }
  // ---- 4. a save that is not let through is not kept in localStorage either ----
  {
    const w = makeIdb(new Map([[KEY + '0a', rec(2, [20])]])), ls = makeLs(); w.hold = (k) => k === 'open';
    const p = page(w, ls); p.blobBind('c', 'blob_save'); await until(() => !p.state().wait);
    check(p.state().store === 'late', '4: the store does not answer: the game runs without its saves (late)');
    p.save(0, [1]); p.blobLeave(); await turns();
    check(ls.m.size === 0, '4: a save answered NOT KEPT (late) is not put into localStorage');
    w.hold = () => false; await until(() => p.line() === 'offer');
    p.save(0, [2]); p.blobLeave(); await turns();
    check(ls.m.size === 0, '4: nor while the player has not decided (offer)');
    // control: a page whose gate is open puts a save into localStorage while the slot was never read
    const wu = makeIdb(); wu.hold = (k) => k === 'get'; const lsu = makeLs();
    const u = page(wu, lsu, [["line: blobLine[s] ? blobLine[s].slice() : null,", "line: [[0, 0]],"], ["if (flight.line) BL.lineAdd(blobLine[s], flight);", ""], ["if (storeState !== 'ok') {", "if (false) {"]]);
    u.blobBind('c', 'blob_save'); await until(() => !u.state().wait); u.save(0, [1]); u.blobLeave(); await turns();
    control(lsu.m.size > 0, '4: with the gate open an unread slot gets an entry');
    const wv = makeIdb(); wv.hold = (k) => k === 'get'; const lsv = makeLs();
    const v = page(wv, lsv); v.blobBind('c', 'blob_save'); await until(() => !v.state().wait); v.save(0, [1]); v.blobLeave(); await turns();
    check(lsv.m.size === 0, '4: with the gate shut it does not');
    // the shared-link preview (the id '#link') keeps nothing in localStorage
    {
      const lsp = makeLs(), wp = makeIdb();
      const pv = page(wp, lsp); pv.blobBind('#link', 'blob_save'); await until(() => !pv.state().wait);
      pv.save(0, [1]); pv.blobLeave(); await turns();
      check(lsp.m.size === 0, '4: the preview of a shared game puts nothing into localStorage');
      const pw = page(makeIdb(), makeLs(), [["if (!BL || id === PREVIEW_ID) return null;", "if (!BL) return null;"]]);
      const ls2 = pw.ls; pw.blobBind('#link', 'blob_save'); await until(() => !pw.state().wait); pw.save(0, [1]); pw.blobLeave(); await turns();
      control(ls2.m.size > 0, '4: without the rule the preview of a shared game gets an entry');
    }
    // a held import: nothing is stored while worlds are being replaced
    const lsh = makeLs(); const hh = await start(makeIdb(), lsh); hh.save(0, [1]); hh.setHold(true); hh.blobLeave(); hh.blobPoll(true); await turns();
    check(lsh.m.size === 0, '4: while an import replaces the worlds nothing of the running game is kept');
  }
  // ---- 5. the player's choices, an import, two tabs ----
  {
    // keep: the store answers late holding an older save; the entry is above it; the player keeps the game that runs: its saves are numbered above the entry
    const w = makeIdb(new Map([[KEY + '0a', rec(4, [40])]])), ls = makeLs(); putEntry(ls, 0, 6, [60], w); w.hold = (k) => k === 'open';
    const p = page(w, ls); p.blobBind('c', 'blob_save'); await until(() => !p.state().wait);
    check(p.slots[0].state === 0 && entryOf(ls, 0).counter === 6, '5: the store is late: the game starts without it, the entry stays');
    w.hold = () => false; check(await until(() => p.line() === 'offer'), '5: the store answers: the player is asked (the entry is newer than the store)');
    check(p.press('Replace my old saves') && p.line() === '', '5: the player keeps the running game');
    p.save(0, [1]); p.blobPoll(false); await idle(p);
    check(stored(w, 0).counter > 4 && stored(w, 0).bytes[0] === 1, '5: its next save is numbered above the store (' + stored(w, 0).counter + ')');
    const q = await start(w, ls);
    check(q.slots[0].bytes.join() === '1' && entryOf(ls, 0) === null, '5: the next start gives that save, not the entry of the old one, which goes');
    const wk = makeIdb(new Map([[KEY + '0a', rec(4, [40])]])), lsk = makeLs(); putEntry(lsk, 0, 6, [60], wk); wk.hold = (k) => k === 'open';
    const k = page(wk, lsk); k.blobBind('c', 'blob_save'); await until(() => !k.state().wait); wk.hold = () => false; await until(() => k.line() === 'offer');
    k.press('Replace my old saves'); k.save(0, [1]); k.blobPoll(false); await idle(k); const kq = await start(wk, lsk, null, { BL: BY_NUMBER });
    control(kq.slots[0].bytes.join() !== '1', '5: by its number alone the old entry overtakes the kept game at the next start');
    // load: the game starts again with the entry
    const wl = makeIdb(new Map([[KEY + '0a', rec(4, [40])]])), lsl = makeLs(); putEntry(lsl, 0, 6, [60], wl); wl.hold = (k2) => k2 === 'open';
    const l = page(wl, lsl); l.blobBind('c', 'blob_save'); await until(() => !l.state().wait); wl.hold = () => false; await until(() => l.line() === 'offer');
    check(l.press('Load my saves') && await until(() => !l.state().wait && l.slots[0].state === 2) && l.slots[0].counter === 6 && l.slots[0].bytes.join() === '60', '5: "Load my saves" starts the game again with the newest copy, the entry');
    // an import or a restore replaces the worlds with copies numbered from 1: the entries of the game go (app.js takeWorlds and mergeOneWorld call lsDropGame)
    const wm = makeIdb(new Map([[KEY + '0a', rec(5, [50])]])), lsm = makeLs(); const m = await start(wm, lsm); putEntry(lsm, 0, 9, [9]); putEntry(lsm, 3, 4, [4]); putEntry(lsm, 5, 4, [4]);
    wm.data.set(KEY + '0a', rec(1, [11])); wm.data.delete(KEY + '0b');         // what WF.replace leaves
    m.lsDropGame('c'); const mm = await start(wm, lsm);
    check(mm.slots[0].counter === 1 && mm.slots[0].bytes.join() === '11' && mm.slots[3].state === 0 && lsm.m.size === 0, '5: after an import the old entries are gone: the imported save is the game\'s');
    const wn = makeIdb(new Map([[KEY + '0a', rec(1, [11])]])), lsn = makeLs(); putEntry(lsn, 0, 9, [9]);
    const n = await start(wn, lsn, null, { BL: BY_NUMBER });
    control(n.slots[0].counter === 9, '5: without the clearing and by its number alone an old entry overtakes the imported save');
    const app = SOURCE, tw = app.slice(app.indexOf('async function takeWorlds'), app.indexOf('if (WORLDS_UI) {', app.indexOf('async function takeWorlds'))), mo = app.slice(app.indexOf('async function mergeOneWorld'), app.indexOf('async function importWorlds'));
    check(/await WF\.replace\([^\n]*\n\s*done = true;\n\s*lsDropGame\(id\);/.test(tw), '5: takeWorlds (replace all worlds) clears the entries of the game right after the store was replaced');
    check(/await WF\.merge\([^\n]*\n\s*done = true;\n\s*lsDropGame\(id, plan/.test(mo), '5: mergeOneWorld (one world added) clears the entries of the slots it wrote (the world list, the new world)');
    // the other place that writes slot data with a number of its own: blobPut for a damaged slot's explicit delete
    const wo = makeIdb(new Map([[KEY + '0a', { counter: 3, crc: 1, bytes: Uint8Array.from([1]) }]])), lso = makeLs(); putEntry(lso, 0, 9, [9]);
    const o = await start(wo, lso); o.save(0, []); o.blobPoll(false); await idle(o);
    check(entryOf(lso, 0) === null && (await start(wo, lso)).slots[0].len === 0, '5: the player deletes a damaged slot: the entry does not bring it back');
    // two tabs of the same game: the other tab's answered write of a newer number takes this one's older entry out; its older write does not take a newer entry
    const wt = makeIdb(), lst = makeLs(); const A = await start(wt, lst), B = await start(wt, lst);
    putEntry(lst, 0, 2, [2]);
    B.save(0, [1]); B.save(0, [5]); B.save(0, [6]); B.blobPoll(false); await idle(B);
    check(entryOf(lst, 0) === null && stored(wt, 0).counter === 3, '5: two tabs: a write of a newer number from the other tab clears the older entry (' + stored(wt, 0).counter + ')');
    const C = await start(wt, lst); putEntry(lst, 0, 8, [8], null, [[7, 7]]); C.save(0, [7]); C.blobPoll(false); await idle(C);
    check(entryOf(lst, 0) && entryOf(lst, 0).counter === 8, '5: and its write of an older number leaves a newer entry (the next start judges it)');
    A.blobPoll(false);
  }
  // ---- 7. lines: what somebody else saved after the entry was made is never overtaken, whatever the numbers say ----
  {
    // a tab is closed with two saves the browser dropped (numbers 3 and 4 over the store's 2); then something else saves under a lower number
    const left = async () => {
      const w = makeIdb(new Map([[KEY + '0a', rec(2, [20])], [KEY + '1a', rec(6, [61])]])), ls = makeLs(); const a = await start(w, ls);
      drops(w); a.save(0, [3]); a.blobPoll(false); a.save(0, [4]); a.save(1, [7]); a.blobLeave(); await turns(); w.hold = () => false;
      return [w, ls];
    };
    {
      const [w, ls] = await left(); const e = entryOf(ls, 0);
      check(e && e.counter === 4 && JSON.stringify(e.line) === JSON.stringify([BL.pair(rec(2, [20])), BL.pair(rec(3, [3]))]), '7: the entry names what the store may hold: the save the page began with and the one it gave to the store (' + JSON.stringify(e && e.line) + ')');
      const p = await start(w, ls);
      check(p.slots[0].bytes.join() === '4' && p.slots[1].bytes.join() === '7', '7: nobody else saved: the next start has the saves of the last moment');
    }
    {
      const [w, ls] = await left(); w.data.set(KEY + '0b', rec(3, [3])); const p = await start(w, ls);
      check(p.slots[0].bytes.join() === '4', '7: one of the two writes came in after all: the other one is still taken');
    }
    const others = {
      'another tab saved once (3)': (w) => w.data.set(KEY + '0b', rec(3, [99])),
      'another tab saved twice (3, 4)': (w) => { w.data.set(KEY + '0b', rec(3, [98])); w.data.set(KEY + '0a', rec(4, [99])); },
      'an import by an older page (1)': (w) => { w.data.set(KEY + '0a', rec(1, [99])); w.data.delete(KEY + '0b'); },
      'an older page deleted the world (3, empty)': (w) => w.data.set(KEY + '0b', rec(3, [])),
    };
    for (const [name, act] of Object.entries(others)) {
      const [w, ls] = await left(); act(w); const now = Array.from(stored(w, 0).bytes).join(), puts = w.puts;
      const p = await start(w, ls); await idle(p);
      check(p.slots[0].bytes.join() === now && w.puts === puts, '7: ' + name + ': that save stays, nothing is written over it');
      check(p.slots[1].bytes.join() === '61' && ls.m.size === 0, '7: ' + name + ': the entry of the game\'s other slot is not taken either (one moment, or none), and the entries go');
      const [w2, ls2] = await left(); act(w2); const c = await start(w2, ls2, null, { BL: BY_NUMBER });
      if (!/twice/.test(name)) control(c.slots[0].bytes.join() === '4', '7: ' + name + ': by its number alone the entry comes over it');
    }
    {
      const [w, ls] = await left(); w.data.set(KEY + '0b', rec(3, [99])); const c = await start(w, ls, [['if (other) { lsDropGame(id); return []; }', '']]);
      control(c.slots[1].bytes.join() === '7', '7: without the rule for the whole game the other slot comes from the old tab\'s moment');
    }
    {
      // the entry was taken and written; the next last moment follows it
      const [w, ls] = await left(); const p = await start(w, ls); await idle(p); check(stored(w, 0).bytes[0] === 4, '7: the entry that was taken is in the store');
      drops(w); p.save(0, [5]); p.blobLeave(); await turns(); w.hold = () => false; const q = await start(w, ls);
      check(q.slots[0].bytes.join() === '5', '7: the save of the last moment that follows a taken entry is taken, too');
    }
    {
      // another tab saves after this page has read the store and before the entry is written: nothing goes over that save
      const between = async (change) => { const [w, ls] = await left(), p = page(w, ls, change), give = p.M._ec_blob_provide; p.M._ec_blob_provide = (s, ...x) => { give(s, ...x); if (s === NSLOTS - 1) w.data.set(KEY + '0b', rec(3, [99])); }; p.blobBind('c', 'blob_save'); await until(() => !p.state().wait); await idle(p); return [w, ls]; };
      const [w, ls] = await between();
      check(stored(w, 0).bytes[0] === 99 && entryOf(ls, 0) === null, '7: another tab saves between the look at the store and the write of the entry: its save stays');
      const [w2] = await between([["if (BL.decide(e, r.best) !== 'use') { lsDrop(id, slot, e.counter); return true; }", '']]);
      control(stored(w2, 0).bytes[0] === 4, '7: without the second look the entry is written over it');
    }
    {
      // the store was emptied (the site was cleared while the tab was open)
      const [w, ls] = await left(); w.data.clear(); const p = await start(w, ls);
      check(p.slots[0].state === 0 && ls.m.size === 0, '7: a store that was cleared stays clear');
    }
    {
      // one copy does not read: no verdict. The game goes on from the older copy and saves; the old entry does not come over that either
      const [w, ls] = await left(); w.failKey = (k) => k === KEY + '0b'; const p = await start(w, ls);
      check(p.slots[0].bytes.join() === '20' && entryOf(ls, 0) && entryOf(ls, 1), '7: a copy that does not read: no entry is taken and none goes');
      w.failKey = () => false; p.save(0, [21]); p.blobPoll(false); await idle(p); check(stored(w, 0).bytes[0] === 21 && stored(w, 0).counter === 3, '7: the game saves on from what it was given (3)');
      p.save(0, [22]); drops(w); p.blobLeave(); await turns(); w.hold = () => false; const e = entryOf(ls, 0);
      check(e && e.bytes[0] === 22, '7: and its own last moment is kept again (the line begins with the later look)');
      const q = await start(w, ls); check(q.slots[0].bytes.join() === '22', '7: and taken by the next start');
    }
    {
      // two tabs that leave in the same moment, all writes dropped: the one that left last has the entry, and a store that got the other one's write is left as it is
      const w = makeIdb(new Map([[KEY + '0a', rec(2, [20])]])), ls = makeLs(); const a = await start(w, ls), b = await start(w, ls);
      drops(w); a.save(0, [3]); a.save(0, [4]); b.save(0, [5]); a.blobLeave(); b.blobLeave(); await turns(); w.hold = () => false;
      check(entryOf(ls, 0).bytes[0] === 5, '7: two tabs leave together: the last one has the entry, though its number is lower');
      w.data.set(KEY + '0b', rec(4, [4])); const p = await start(w, ls);
      check(p.slots[0].bytes.join() === '4' && ls.m.size === 0, '7: the store got the write of the other one: it stays');
    }
    {
      // the page comes back (the back button, a tab that was hidden) and goes on without a new start: its later saves are of the same line
      const w = makeIdb(new Map([[KEY + '0a', rec(2, [20])]])), ls = makeLs(); const a = await start(w, ls);
      drops(w); a.save(0, [3]); a.blobLeave(); await turns(); w.hold = () => false;
      a.save(0, [4]); a.blobPoll(true); await until(() => stored(w, 0).counter === 4);
      check(await until(() => entryOf(ls, 0) === null), '7: a page that comes back and saves: the entry goes with the answer');
      drops(w); a.save(0, [5]); a.blobLeave(); await turns(); w.hold = () => false; const q = await start(w, ls);
      check(q.slots[0].bytes.join() === '5', '7: and its next last moment follows what it saved');
      // another page took the entry and went on while this one lay in the back/forward cache
      q.save(0, [6]); q.blobPoll(false); await idle(q);
      a.save(0, [50]); drops(w); a.blobLeave(); await turns(); w.hold = () => false; const r = await start(w, ls);
      check(r.slots[0].bytes.join() === '6' && ls.m.size === 0, '7: a page from the back/forward cache does not come over what was played meanwhile');
    }
  }
  // ---- 8. the slots of one leave, all or none ----
  {
    const w = makeIdb(), ls = makeLs(); const p = await start(w, ls); const set = ls.setItem;
    ls.setItem = (k, v) => { if (/ls:5$/.test(k)) { const e = new Error('full'); e.name = 'QuotaExceededError'; throw e; } set(k, v); };
    drops(w); p.save(4, [4]); p.save(5, [5]); p.blobLeave(); await turns();
    check(ls.m.size === 0, '8: one slot of the moment does not fit: the other one is not kept alone');
  }
  // ---- 9. an endless world: the save speaks of the blocks of its moment ----
  {
    const run = async (loose, change) => { const w = makeIdb(), ls = makeLs(); const p = await start(w, ls, change); putEntry(ls, 1, 1, [9]); p.setRegions({ loose: () => loose, flush() {}, release() {} }); drops(w); p.save(0, [1]); p.blobLeave(); await turns(); return ls; };
    check((await run(false)).getItem(BL.key(BASE, 0)) !== null, '9: every region handed over is in its journal or in the store: the save is kept');
    check((await run(true)).m.size === 0, '9: one is not (no room, another window has the world): no entry, and none from an earlier leave');
    control((await run(true, [['if (Array.from(g.regions).some(function (d) { return d.loose(); })) { lsDropGame(id); return; }', '']])).m.size > 0, '9: without the rule the save is there and the blocks are not');
    // the page is left before the game has saved for the first time in this run: it is asked all the same, or the blocks would be written without the satchel
    const early = async (change, text, before, frames) => { const w = makeIdb(new Map([[KEY + '0a', rec(2, [20])]])), ls = makeLs(); if (before) before(w); const p = page(w, ls, change); p.M.used = 0; if (frames !== undefined) p.M.frames = frames; let once1 = true; p.M.onTick = () => { if (once1) { once1 = false; p.save(0, [7]); } }; p.blobBind('c', text || 'blob_save vox_endless'); if (!before) await until(() => !p.state().wait); drops(w); p.blobLeave(); await turns(); return [p.M.ticks, entryOf(ls, 0)]; };
    { const [n, e] = await early(); check(n > 0 && e && e.bytes[0] === 7, '9: left before its first save: the game is asked to save, and the save is kept'); }
    { const [n] = await early(null, 'a game with vox_endless and without big saves'); check(n === 0, '9: a game without big saves is not ticked'); }
    { const [n, e] = await early(null, null, (w) => { w.hold = () => true; }); check(n === 0 && !e, '9: nor one whose saves are not in yet (it would take "none" for a new game)'); }
    { const [n, e] = await early(null, null, null, 0); check(n === 0 && !e, '9: nor one that has not run yet (a tab nobody looked at): it has not loaded its save'); }
    { const [n] = await early([[' && stat(0) >= 60', '']], null, null, 0); control(n > 0, '9: without that rule its first tick is the tick of leaving'); }
    { const [n, e] = await early([["(M._ec_blob_used() || (blobSaves && !blobWait && storeState === 'ok' && stat(0) >= 60 && blobAsks()))", 'M._ec_blob_used()']]); control(n === 0 && !e, '9: without the rule a game that has not saved yet is not asked'); }
    // the regions of the game that is left are asked, not those of the game that is loaded in the same call
    const w = makeIdb(), ls = makeLs(); const p = await start(w, ls); p.setRegions({ loose: () => true, flush() {}, release() {} }); drops(w); p.save(0, [1]); p.handOver(); p.setRegions(null); await turns();
    check(ls.m.size === 0, '9: another game is loaded in the same call: the regions of the game that is left are asked');
  }
  // ---- 6. a full or absent localStorage ----
  {
    const w = makeIdb(), ls = makeLs({ full: true }); const p = await start(w, ls);
    drops(w); p.save(0, [1]); let threw = false; try { p.blobLeave(); await turns(); } catch (e) { threw = true; }
    check(!threw && ls.m.size === 0, '6: a full localStorage: nothing is thrown into the leaving page, nothing is stored there');
    w.hold = () => false; p.save(0, [2]); p.blobPoll(true); await idle(p);
    check(stored(w, 0) && stored(w, 0).bytes[0] === 2, '6: and the store is written as before');
    const lsx = makeLs(); lsx.setItem('t:other', 'keep'); lsx.o.full = true;
    const w2 = makeIdb(); const p2 = await start(w2, lsx); drops(w2); p2.save(0, [1]); p2.blobLeave(); await turns();
    check(lsx.getItem('t:other') === 'keep' && lsx.m.size === 1, '6: and nothing else of the page was removed to make room');
    const w3 = makeIdb(); const p3 = await start(w3, null, null, { noLs: true }); p3.save(0, [1]); p3.blobLeave(); await turns(); await idle(p3);
    check(stored(w3, 0) && stored(w3, 0).bytes[0] === 1, '6: a browser without localStorage (or with it off): as before');
    // an entry above the limit of size is left to IndexedDB
    const w4 = makeIdb(), ls4 = makeLs(); const p4 = await start(w4, ls4); p4.save(0, Array.from({ length: BL.MAX_BYTES + 1 }, () => 7)); p4.blobLeave(); await turns(); await idle(p4);
    check(ls4.m.size === 0 && stored(w4, 0) && stored(w4, 0).bytes.length === BL.MAX_BYTES + 1, '6: a save above the limit (' + BL.MAX_BYTES + ' bytes) is only written to the store');
  }
  // ---- 10. localStorage nearly full: a text, a small save or a region that does not fit beside the entries gets their room ----
  {
    const a = SOURCE.indexOf('  const memOnly = new Set();'), b = SOURCE.indexOf("  const MOCK = HASH === '#mock'"), ja = SOURCE.indexOf('  function regionJournal() {'), jb = SOURCE.indexOf('  function regionBind(id) {');
    const storeOf = (ls, change) => {
      let src = "const mem = new Map(), previewMem = new Map(), isPreviewKey = () => false, EMBED = false, HASH = '', NS = 't:';\n" + SOURCE.slice(a, b) + SOURCE.slice(ja, jb);
      if (change) src = once(src, change[0], change[1]);
      const sb = { window: { EmberBlobLeave: BL, localStorage: ls }, addLog() {} };
      return vm.runInNewContext(src + '\n({ store, journal: regionJournal(), memOnly })', sb);
    };
    const tight = (room) => { const ls = makeLs(), set = ls.setItem; ls.setItem = (k, v) => { let n = k.length + String(v).length; for (const [q, w] of ls.m) if (q !== k) n += q.length + w.length; if (n > room) { const e = new Error('full'); e.name = 'QuotaExceededError'; throw e; } set(k, v); }; return ls; };
    const fill = () => { const ls = tight(5000); putEntry(ls, 0, 3, new Uint8Array(2000)); ls.setItem('t:draft:c', 'old'); return ls; };
    let ls = fill(), p = storeOf(ls); p.store.set('t:draft:c', 'x'.repeat(4000));
    check(ls.getItem('t:draft:c').length === 4000 && p.store.durable('t:draft:c') && entryOf(ls, 0) === null, '10: a text that does not fit beside an entry is stored, the entry goes');
    ls = fill(); p = storeOf(ls); p.journal.setItem('t:blob:c:regj:1:0:0', 'x'.repeat(4000));
    check(ls.getItem('t:blob:c:regj:1:0:0').length === 4000 && entryOf(ls, 0) === null && p.journal.length === 2 && p.journal.getItem('t:draft:c') === 'old', '10: so is a region in its journal');
    ls = fill(); p = storeOf(ls); p.store.set('t:draft:c', 'x'.repeat(40));
    check(entryOf(ls, 0) !== null, '10: a text that fits leaves the entry where it is');
    ls = fill(); p = storeOf(ls); p.store.set('t:draft:c', 'x'.repeat(9000));
    check(!p.store.durable('t:draft:c') && p.store.get('t:draft:c').length === 9000 && ls.getItem('t:draft:c') === 'old', '10: a text that does not fit at all is kept in memory as before, the older one stays stored');
    ls = fill(); p = storeOf(ls, ["if (!window.EmberBlobLeave || !window.EmberBlobLeave.dropAll(l, NS + 'blob:')) throw e;", 'throw e;']); p.store.set('t:draft:c', 'x'.repeat(4000));
    control(ls.getItem('t:draft:c') === 'old', '10: without the rule the text typed last is lost to the entry');
  }
  if (failures) { console.log('blob_leave_page_test: FAIL (' + failures + ' of ' + checks + ')'); process.exit(1); }
  console.log('blob_leave_page_test: PASS (' + checks + ' checks)');
  process.exit(0);   // (the pages keep timers that look at the store again)
})();
