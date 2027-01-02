#!/usr/bin/env node
// blob_idb_test.cjs <REPO> [app.js]
// The page's big-save layer in web/console/app.js (blobOpen .. blobPut: two copies of a slot in IndexedDB), cut out and run in a vm against a model of
// IndexedDB that can lose its connection and fail reads. Rules:
//   1. a connection the browser has closed (a versionchange of another tab, an eviction, a close without an event) is never used again: the next save opens a new one
//   2. a read that failed is not a verdict on the save: it is tried again, and when it keeps failing the slot is not "damaged"; it is not written to (NOT SAVED) either
//   3. a save that is damaged for real (both copies bad) is still told so and never written over
//   5. a save that waits for the regions of an endless world is not lost when the cart is unloaded or the page goes away
// Every rule has a control: the layer without the repair (the optional second argument, an older app.js) must fail it. Node only.
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm');
const REPO = path.resolve(process.argv[2] || '.');
const APP = process.argv[3] ? path.resolve(process.argv[3]) : path.join(REPO, 'web', 'console', 'app.js');
let failures = 0;
function check(c, what) { if (!c) { failures++; console.log('FAIL ' + what); } else console.log('ok   ' + what); }

// ---- a model of IndexedDB: one store "b"; a connection can be closed from outside (with or without the events), reads can fail ----
function makeIdb() {
  const data = new Map();
  const world = { data, conns: [], failGets: 0, failPuts: 0, opens: 0 };
  function conn() {
    const db = { closed: false, onversionchange: null, onclose: null };
    db.close = function () { db.closed = true; };
    db.transaction = function (name, mode) {
      if (db.closed) { const e = new Error('The database connection is closing.'); e.name = 'InvalidStateError'; throw e; }
      const tx = { oncomplete: null, onerror: null, onabort: null, commit() {} };
      const queued = [];
      tx.objectStore = function () {
        return {
          get(key) {
            const r = { onsuccess: null, onerror: null, result: undefined };
            setImmediate(function () {
              if (world.failGets > 0) { world.failGets--; r.onerror && r.onerror(); return; }
              if (world.failKey && world.failKey(key)) { r.onerror && r.onerror(); return; }
              r.result = data.get(key); r.onsuccess && r.onsuccess();
            });
            return r;
          },
          getAllKeys(range) {
            const r = { onsuccess: null, onerror: null, result: undefined };
            setImmediate(function () { r.result = [...data.keys()].filter((k) => k >= range.lo && k <= range.hi); r.onsuccess && r.onsuccess(); });
            return r;
          },
          put(value, key) { queued.push(function () { data.set(key, value); }); return {}; },
          add(value, key) { queued.push(function () { if (data.has(key)) { const e = new Error('the key is there'); e.name = 'ConstraintError'; throw e; } data.set(key, value); }); return {}; },
          delete(key) { queued.push(function () { data.delete(key); }); return {}; },
        };
      };
      setImmediate(function () { setImmediate(function () {
        if (mode === 'readwrite' && world.failPuts > 0) { world.failPuts--; tx.onabort && tx.onabort(); return; }
        try { for (const f of queued) f(); } catch (e) { tx.error = e; tx.onabort && tx.onabort(); return; }
        tx.oncomplete && tx.oncomplete();
      }); });
      return tx;
    };
    world.conns.push(db);
    return db;
  }
  world.indexedDB = {
    open() {
      world.opens++;
      const r = { onsuccess: null, onerror: null, onupgradeneeded: null, onblocked: null, result: null };
      setImmediate(function () { r.result = conn(); r.onsuccess && r.onsuccess(); });
      return r;
    },
  };
  world.killAll = function (events) { for (const c of world.conns) { if (c.closed) continue; if (events === 'versionchange' && c.onversionchange) c.onversionchange(); else if (events === 'close') { c.closed = true; c.onclose && c.onclose(); } else if (!events) c.closed = true; } };
  return world;
}

function crc32(u8) { let c = 0xFFFFFFFF; for (let i = 0; i < u8.length; i++) { c ^= u8[i]; for (let k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1); } return (c ^ 0xFFFFFFFF) >>> 0; }

function load(world) {
  const src = fs.readFileSync(APP, 'utf8');
  const a = src.indexOf('const BLOB_DB'), b = src.indexOf('  function regionBind(id)');
  if (a < 0 || b < a) { console.log('FAIL app.js has no big-save layer to cut out'); process.exit(1); }
  const provided = [], notices = [];
  const M = {
    _ec_blob_provide(s, len, state, counter) { provided[s] = { len, state, counter }; },
    _ec_blob_buffer() { return 16; }, HEAPU8: new Uint8Array(200000),
    dones: [], pend: Array(16).fill(false),
    _ec_blob_done(s, c, ok) { M.dones.push([s, c, ok]); },
    _ec_blob_pending(s) { return M.pend[s]; }, _ec_blob_len() { return 3; }, _ec_blob_counter() { return 7; }, _ec_blob_data() { return 100; },
    _ec_blob_taken(s) { M.pend[s] = false; },
  };
  const els = new Map();
  const makeEl = (tag) => ({ tag, id: '', className: '', hidden: false, textContent: '', dataset: {}, children: [], setAttribute() {}, addEventListener() {}, appendChild(c) { this.children.push(c); } });
  const document = { body: { appendChild(e) { if (e.id) els.set(e.id, e); } }, getElementById: (id) => els.get(id) || null, createElement: makeEl };
  const addLog = (msg, kind) => notices.push({ msg, kind });
  const sb = { IDBKeyRange: { bound: (lo, hi) => ({ lo, hi }) }, indexedDB: world.indexedDB, document, addLog, window: {}, M, NS: 't:', saveRef: (id) => id, cartId: 'c', EMBED: false, Date, setTimeout, clearTimeout, Promise, Uint8Array, ArrayBuffer, Uint32Array, console, safe: (f) => f() };
  vm.createContext(sb);
  const api = vm.runInContext(src.slice(a, b) + '\n({ blobBind, blobPoll, blobInvalidate: typeof blobInvalidate === \"function\" ? blobInvalidate : null, blobStore, regionBackend, blobOpen, blobReadSlot, blobKeyBase, state: () => ({ wait: blobWait, damaged: blobDamaged.slice() }) })', sb);
  return { api, provided, M, notices, els };
}
const rec = (counter, bytes) => ({ counter, crc: crc32(bytes), bytes });
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

(async () => {
  // 1. connection lost, three ways
  for (const how of [null, 'versionchange', 'close']) {
    const world = makeIdb();
    const { api } = load(world);
    const id = 'cartA';
    const base = api.blobKeyBase(id);
    world.data.set(base + '0a', rec(1, Uint8Array.from([1, 2, 3])));
    api.blobBind(id); await sleep(80);
    const ok1 = await api.blobStore(id, 0, 2, Uint8Array.from([4, 5, 6]));
    check(ok1 === true, 'lost(' + how + '): the first save works');
    world.killAll(how);
    const ok2 = await api.blobStore(id, 0, 3, Uint8Array.from([7, 8, 9]));
    check(ok2 === true, 'lost(' + how + '): a save after the connection was closed goes through on a new one');
    const copies = [world.data.get(base + '0a'), world.data.get(base + '0b')].filter(Boolean).sort((x, y) => y.counter - x.counter);
    check(copies[0] && copies[0].counter === 3 && copies[0].bytes[0] === 7, 'lost(' + how + '): the newest copy in the store is the last save');
  }
  // 2. a read that fails
  {
    const world = makeIdb();
    const { api, provided } = load(world);
    const id = 'cartB', base = api.blobKeyBase(id);
    world.data.set(base + '0a', rec(5, Uint8Array.from([9, 9, 9, 9])));
    world.failGets = 1;   // the first read of the slot fails once
    api.blobBind(id); await sleep(150);
    check(provided[0] && provided[0].state === 2 && provided[0].counter === 5, 'a read that fails once is tried again: the save is loaded (state ' + (provided[0] && provided[0].state) + ')');
  }
  {
    const world = makeIdb();
    const { api, provided } = load(world);
    const id = 'cartC', base = api.blobKeyBase(id);
    const good = rec(5, Uint8Array.from([9, 9, 9, 9]));
    world.data.set(base + '2a', good);
    world.failGets = 1000;   // the store cannot be read for the whole load
    api.blobBind(id); await sleep(1200);
    check(provided[2] && provided[2].state !== 4, 'a store that cannot be read does not make the save damaged (state ' + (provided[2] && provided[2].state) + ')');
    world.failGets = 0;
    const ok = await api.blobStore(id, 2, 1, Uint8Array.from([1]));
    check(ok === false, 'a slot that was never read is not written to (NOT SAVED)');
    check(world.data.get(base + '2a') === good && !world.data.has(base + '2b'), 'the stored save is untouched');
  }
  // 2b. a slot that could not be read at the load, and is empty when the store answers again: the first save goes through (and a stored save is never taken for none: above)
  {
    const world = makeIdb();
    const { api, provided } = load(world);
    const id = 'cartF';
    world.failGets = 1000;
    api.blobBind(id); await sleep(1200);
    world.failGets = 0;
    check((await api.blobStore(id, 0, 1, Uint8Array.from([5, 6]))) === true, 'a slot that could not be read at the load and is empty is written once the store answers');
    check(world.data.has(api.blobKeyBase(id) + '0a'), 'its save is in the store');
  }
  // 2d. one of the two copies cannot be read, and it is the newer one: the older world must never silently take its place
  {
    // (i) the read fails once: it is tried again and the newer world is loaded
    const world = makeIdb();
    const { api, provided, M } = load(world);
    const id = 'cartG', base = api.blobKeyBase(id);
    world.data.set(base + '1a', rec(5, Uint8Array.from([5, 5])));
    world.data.set(base + '1b', rec(6, Uint8Array.from([6, 6, 6])));
    let n = 1;
    world.failKey = (k) => k === base + '1b' && n-- > 0;
    api.blobBind(id); await sleep(150);
    check(provided[1] && provided[1].state === 2 && provided[1].counter === 6 && provided[1].len === 3, 'the newer copy fails to read once: it is read again and the newer world is loaded (' + JSON.stringify(provided[1]) + ')');
  }
  {
    // (ii) the read keeps failing during the load: the game gets the older world, and when the store answers again a save made from it does not go over the newer one
    const world = makeIdb();
    const { api, provided, notices, els } = load(world);
    const id = 'cartH', base = api.blobKeyBase(id);
    const newer = rec(6, Uint8Array.from([6, 6, 6]));
    world.data.set(base + '1a', rec(5, Uint8Array.from([5, 5])));
    world.data.set(base + '1b', newer);
    world.failKey = (k) => k === base + '1b';
    api.blobBind(id); await sleep(1200);
    check(provided[1] && provided[1].state !== 4, 'one unreadable copy is no damaged save (state ' + (provided[1] && provided[1].state) + ')');
    world.failKey = null;
    const ok = await api.blobStore(id, 1, 6, Uint8Array.from([7]));
    check(ok === false, 'a save made from the older world is refused when the store turns out to hold a newer one (NOT SAVED)');
    const newerBefore = notices.filter((n) => /newer save/i.test(n.msg)).length;
    check(newerBefore === 1 && els.get('storeLine') && els.get('storeLine').dataset.what === 'newer', 'and the player is told a newer save is in the store');
    await api.blobStore(id, 1, 7, Uint8Array.from([8]));
    check(notices.filter((n) => /newer save/i.test(n.msg)).length === 1, 'and told only once per cart load');
    check(world.data.get(base + '1b') === newer && world.data.get(base + '1a').counter === 5, 'both stored copies are untouched');
    // and when the copy that failed was the older one, the save goes on as usual
    const w2 = makeIdb(); const c2 = load(w2);
    const b2 = c2.api.blobKeyBase(id);
    w2.data.set(b2 + '1a', rec(5, Uint8Array.from([5, 5])));
    w2.data.set(b2 + '1b', rec(6, Uint8Array.from([6, 6, 6])));
    w2.failKey = (k) => k === b2 + '1a';
    c2.api.blobBind(id); await sleep(1200);
    w2.failKey = null;
    check(c2.provided[1] && c2.provided[1].counter === 6, 'the older copy unreadable: the newer world is loaded');
    check((await c2.api.blobStore(id, 1, 7, Uint8Array.from([7]))) === true && w2.data.get(b2 + '1a').counter === 7 && w2.data.get(b2 + '1b').counter === 6, 'and its next save goes to the older copy');
  }
  // 2e. a copy that never reads again (its record is lost for good), beside a good one: the game loads the good one, and the next save goes over the lost copy;
  //     the slot is not NOT SAVED for ever, and it can be erased
  {
    const world = makeIdb();
    const { api, provided } = load(world);
    const id = 'cartI', base = api.blobKeyBase(id);
    const good = rec(5, Uint8Array.from([5, 5]));
    world.data.set(base + '0a', good);
    world.data.set(base + '0b', rec(4, Uint8Array.from([4])));
    let dead = true;
    world.failKey = (k) => dead && k === base + '0b';
    api.blobBind(id); await sleep(1200);
    check(provided[0] && provided[0].state === 2 && provided[0].counter === 5, 'beside a copy that never reads the good one is loaded');
    const origSet = world.data.set.bind(world.data);
    world.data.set = (k, v) => { if (k === base + '0b') dead = false; return origSet(k, v); };   // a new record in its place reads again
    world.failPuts = 1;
    check((await api.blobStore(id, 0, 6, Uint8Array.from([6, 6, 6]))) === false && world.data.get(base + '0b').counter === 4, 'a write that fails changes nothing');
    check((await api.blobStore(id, 0, 6, Uint8Array.from([6, 6, 6]))) === true, 'the next save is taken');
    check(world.data.get(base + '0a') === good && world.data.get(base + '0b').counter === 6, 'it went over the lost copy, the good one is untouched');
    check((await api.blobStore(id, 0, 7, Uint8Array.from([7]))) === true && world.data.get(base + '0a').counter === 7, 'and the save after it goes on as usual');
    // no good copy at all and the store keeps failing: nothing is written
    const w2 = makeIdb(); const c2 = load(w2);
    w2.data.set(base + '0a', rec(5, Uint8Array.from([5, 5])));
    w2.failKey = (k) => k === base + '0a';
    c2.api.blobBind(id); await sleep(1200);
    check((await c2.api.blobStore(id, 0, 1, Uint8Array.from([1]))) === false && !w2.data.has(base + '0b'), 'a slot whose only copy does not read takes no write');
  }
  // 2c. the region store's key list and erase on a connection the browser has closed: a new one is opened, the list is not empty by mistake
  {
    const world = makeIdb();
    const { api } = load(world);
    const be = api.regionBackend();
    world.data.set('t:blob:w:reg:1:0:0:a', { x: 1 });
    await be.get('t:blob:w:reg:1:0:0:a');
    world.killAll(null);
    const ks = await be.keys('t:blob:w:reg:');
    check(ks.length === 1, 'the key list after a closed connection is the real list, not an empty one (' + ks.length + ')');
    world.killAll(null);
    check((await be.del('t:blob:w:reg:1:0:0:a')) === true && !world.data.has('t:blob:w:reg:1:0:0:a'), 'an erase after a closed connection goes through');
  }
  // 3. damaged for real
  {
    const world = makeIdb();
    const { api, provided } = load(world);
    const id = 'cartD', base = api.blobKeyBase(id);
    const bad = rec(5, Uint8Array.from([9, 9, 9, 9])); bad.crc ^= 1;
    world.data.set(base + '3a', bad); world.data.set(base + '3b', Object.assign({}, bad));
    api.blobBind(id); await sleep(100);
    check(provided[3] && provided[3].state === 4, 'both copies bad: damaged (state 4)');
    check((await api.blobStore(id, 3, 6, Uint8Array.from([1, 2]))) === false, 'a damaged slot is not written over');
  }
  // 4. a console that crashed and was rebooted: the answers of writes of the old instance do not reach the new one
  {
    const world = makeIdb();
    const { api, M } = load(world);
    const id = 'cartE';
    api.blobBind(id); await sleep(60);
    M.pend[0] = true; api.blobPoll(true);
    if (api.blobInvalidate) api.blobInvalidate();   // what the reboot does when the new instance is made
    await sleep(80);
    check(M.dones.length === 0, 'after a reboot a write of the old instance is not reported to the new one (' + JSON.stringify(M.dones) + ')');
    const world2 = makeIdb(); const c2 = load(world2);
    c2.api.blobBind(id); await sleep(60); c2.M.pend[0] = true; c2.api.blobPoll(true); await sleep(80);
    check(c2.M.dones.length === 1 && c2.M.dones[0][2] === 1, 'control: without a reboot the write is reported');
  }
  // 5. a save that still waits for the regions of an endless world (the core says "not pending" until they are safe: console_vox_region.cpp moment_ask) when the cart is unloaded by a cold
  //    load, or when the page goes away: it is taken all the same, the regions first; what the cart changes in the world in the ticks of leaving goes to the store before its last save
  {
    const app = fs.readFileSync(APP, 'utf8');
    const from = app.indexOf('  function regionPoll()'), to = app.indexOf('  // What the player has in hand (pad_caps)');
    const send = app.indexOf('function sendSource(text, flags)');
    const cold = /if \(flags & 1\) (.*?)\/\//.exec(app.slice(send, send + 900));
    check(from > 0 && to > from && cold !== null, 'app.js has the hand-over of a cart that is unloaded');
    const run = async function (code) {
      const world = makeIdb(), { api, M } = load(world), id = 'cartF', base = api.blobKeyBase(id), order = [];
      api.blobBind(id); await sleep(60);
      let leaving = 0, dirty = true, ticks = 0;
      M.pend[3] = true;                                                       // blob_save was called; its regions are not safe yet
      M._ec_blob_pending = (s) => M.pend[s] && leaving !== 0;
      M._ec_blob_taken = (s) => { M.pend[s] = false; order.push('blob' + (dirty ? ' before its region' : '')); };
      M._ec_set_leaving = (on) => { leaving = on; };
      M._ec_blob_used = () => 1;
      const sb = { BLOB_SLOTS: 16, blobSlotsOf: () => Array(16).fill(0), leaveFrom: () => 0, blobLeaveFrom: null, blobLeaveTick: -1, stat: () => 0, M, crashed: false, worldsHold: false, safe: (f) => f(), blobPoll: api.blobPoll, regionDriver: { flush: () => { order.push('regions'); dirty = false; }, poll() {} },
        tickCore: () => { if (ticks++ === 0) { dirty = true; M.pend[3] = true; } } };       // (the first tick of leaving: the cart changes a block and saves)
      vm.createContext(sb);
      vm.runInContext(app.slice(from, to) + '\n' + code, sb);
      await sleep(80);
      return { stored: !!(world.data.get(base + '3a') || world.data.get(base + '3b')), order: order.join(', '), leaving };
    };
    const c = cold === null ? { stored: false, order: 'none', leaving: 0 } : await run('(function (flags) { if (flags & 1) ' + cold[1] + '})(1)');
    check(c.stored && c.order === 'regions, blob' && c.leaving === 0, 'a cold load while a save waits for its regions: both are handed to the store, the regions first (' + JSON.stringify(c) + ')');
    const l = await run('blobLeave()');
    check(l.stored && l.order === 'regions, blob' && l.leaving === 0, 'the page goes away: after the tick of leaving the regions (with a block changed in that tick), then the save that speaks of them, and nothing before or between (' + JSON.stringify(l) + ')');
  }
  {
    const app = fs.readFileSync(APP, 'utf8');
    const i = app.indexOf('const fresh = async function ()');
    check(i > 0 && /blobInvalidate\(\)/.test(app.slice(i, i + 400)), 'reboot() makes the old writes stale when it makes the new instance');
  }
  console.log(failures ? 'blob_idb_test: FAIL (' + failures + ')' : 'blob_idb_test: PASS');
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.log('FAIL exception ' + (e && e.stack || e)); process.exit(1); });
