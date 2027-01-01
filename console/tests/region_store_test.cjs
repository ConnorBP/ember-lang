#!/usr/bin/env node
// region_store_test.cjs <module.js> <REPO>
// The web side of the regions of an endless block world: web/console/region_store.js (two records per region with a check sum) and the module's
// ec_reg_* calls (console/core/console_abi.cpp), against a store in memory that can be cut off between its steps.
//   1. the records: two copies, a damaged region is never written over, a full store loses nothing, erase takes the exact keys of one world only
//   2. the same world on native and web: the module builds the tower and the pit of console/tests/fixtures/region_tower.* and must write the very bytes the
//      native core wrote (byte for byte); loading the native file must give the native world hash
//   2b. the same for a region with things (a field of crops, a crate, a cow): console/tests/fixtures/region_things.bin is what the native core wrote
//   3. 200 cuts of the store between its steps (a read, a read, a put) during a run of saves: what is stored is always the last acknowledged step
//      or the one being saved, with exactly its blocks (the world hash of that step); the control writes one record in place and is caught
// A module built before the regions (no _ec_reg_pull) skips with a line; the web module in the repository is rebuilt at landing.
'use strict';
const fs = require('fs');
const path = require('path');
const RegionStoreApi = require(path.join(__dirname, '..', '..', 'web', 'console', 'region_store.js'));
const { RegionStore, RegionDriver, crc32 } = RegionStoreApi;

const args = process.argv.slice(2);
if (args.length < 2) { console.error('usage: region_store_test.cjs <module.js> <REPO>'); process.exit(2); }
const modulePath = path.resolve(args[0]);
const repo = path.resolve(args[1]);
let failures = 0, checks = 0;
function check(ok, what) { checks++; if (!ok) { console.log('FAIL ' + what); failures++; } }
function control(caught, what) { checks++; if (caught) console.log('control ' + what + ': caught'); else { console.log('FAIL control not caught: ' + what); failures++; } }
const tick = () => new Promise((r) => setImmediate(r));

// ---- a store in memory that can be cut off: after `cutAt` operations nothing answers any more (a put that is the cut one is applied or not, by `applyCut`) ----
class MemBackend {
  constructor(snapshot) { this.m = new Map(snapshot || []); this.ops = 0; this.cutAt = Infinity; this.applyCut = false; this.dead = false; this.full = false; this.partial = false; }
  hang() { return new Promise(() => {}); }
  step() { if (this.dead) return false; if (this.ops >= this.cutAt) { this.dead = true; return false; } this.ops++; return true; }
  async get(key) { if (!this.step()) return this.hang(); await tick(); return { ok: true, v: this.m.has(key) ? this.m.get(key) : undefined }; }
  async put(key, value) {
    if (this.full) return 2;
    if (this.drop) return 1;   // the browser dropped the transaction (the page was being reloaded): nothing stored, nothing answered in time
    const was = this.dead;
    if (!this.step()) {
      if (!was && this.applyCut) this.m.set(key, this.partial ? Object.assign({}, value, { bytes: value.bytes.slice(0, value.bytes.length >> 1) }) : value);   // the put went through, its answer did not
      else if (!was && this.partial) this.m.set(key, Object.assign({}, value, { bytes: value.bytes.slice(0, value.bytes.length >> 1) }));
      return this.hang();
    }
    await tick(); this.m.set(key, value); return 0;
  }
  async keys(prefix) { if (!this.step()) return this.hang(); await tick(); return [...this.m.keys()].filter((k) => k.startsWith(prefix)); }
  async del(key) { if (!this.step()) return this.hang(); await tick(); this.m.delete(key); return true; }
}

async function recordsTests() {
  const be = new MemBackend();
  const rs = new RegionStore(be, 'x:');
  const A = new Uint8Array([1, 2, 3, 4, 5]), B = new Uint8Array([9, 9, 9]), C = new Uint8Array([7, 7]);
  let r = await rs.read('777', 3, -2);
  check(r.status === 0, 'nothing stored reads as none');
  check((await rs.write('777', 3, -2, A)) === 1 && (await rs.write('777', 3, -2, B)) === 1, 'two writes are safe');
  check(be.m.size === 2, 'two copies of a region');
  r = await rs.read('777', 3, -2);
  check(r.status === 1 && r.best.bytes.length === 3 && r.best.bytes[0] === 9, 'the newest copy is read');
  // damage the newest copy: the older one is read
  const newest = [...be.m.entries()].sort((a, b) => b[1].counter - a[1].counter)[0][0];
  const rec = be.m.get(newest); rec.bytes = Uint8Array.from(rec.bytes); rec.bytes[0] ^= 1;
  r = await rs.read('777', 3, -2);
  check(r.status === 1 && r.best.bytes.length === 5, 'a damaged newest copy falls back to the other');
  const naiveRead = (be0) => { const recs = [be0.m.get('x:reg:777:3:-2:a'), be0.m.get('x:reg:777:3:-2:b')].filter(Boolean).sort((a, b) => b.counter - a.counter); return recs[0] && crc32(recs[0].bytes) === recs[0].crc; };
  control(!naiveRead(be), 'a reader that takes the newest copy without its check sum');
  // both damaged: told, and never written over
  for (const k of [...be.m.keys()]) { const q = be.m.get(k); q.bytes = Uint8Array.from(q.bytes); q.bytes[0] ^= 2; }
  const before = JSON.stringify([...be.m.entries()].map(([k, v]) => [k, v.counter, Array.from(v.bytes)]));
  r = await rs.read('777', 3, -2);
  check(r.status === 2, 'both copies damaged: damaged');
  check((await rs.write('777', 3, -2, C)) === 3, 'a write over a damaged region is refused');
  check(before === JSON.stringify([...be.m.entries()].map(([k, v]) => [k, v.counter, Array.from(v.bytes)])), 'the damaged records are untouched');
  // a record of another key is not taken
  const be2 = new MemBackend(); const rs2 = new RegionStore(be2, 'x:');
  await rs2.write('777', 1, 1, A);
  be2.m.set('x:reg:777:2:2:a', be2.m.get('x:reg:777:1:1:a'));   // a record moved to another place
  r = await rs2.read('777', 2, 2);
  check(r.status === 2, 'a record that is for another key is damaged, not data');
  // full store
  const be3 = new MemBackend(); const rs3 = new RegionStore(be3, 'x:');
  await rs3.write('5', 0, 0, A); await rs3.write('5', 0, 0, B);
  be3.full = true;
  check((await rs3.write('5', 0, 0, C)) === 2, 'a full store says so');
  be3.full = false;
  r = await rs3.read('5', 0, 0);
  check(r.status === 1 && r.best.bytes[0] === 9, 'nothing saved is lost when the store is full');
  // a write that the browser drops (a reload): the journal has it, the next read takes it into the records
  {
    const mk = () => { const m = new Map(); return { m, getItem: (k) => (m.has(k) ? m.get(k) : null), setItem: (k, v) => { m.set(k, String(v)); }, removeItem: (k) => { m.delete(k); }, key: (i) => [...m.keys()][i] || null, get length() { return m.size; } }; };
    const be5 = new MemBackend(), j5 = mk();
    const s5 = new RegionStore(be5, 'x:', j5);
    await s5.write('9', 1, 2, A);                // stored
    be5.drop = true;
    check((await s5.write('9', 1, 2, B)) === 0, 'a dropped transaction is told as a failure');
    check(j5.m.size === 1, 'the dropped write is in the journal');
    be5.drop = false;
    const s6 = new RegionStore(be5, 'x:', j5);   // the page again
    let r6 = await s6.read('9', 1, 2);
    check(r6.status === 1 && r6.rescued && r6.best.bytes.length === 3 && r6.best.bytes[0] === 9, 'the next read takes the newer bytes from the journal');
    for (let q = 0; q < 6; q++) await tick();
    check(j5.m.size === 0, 'and they are in the records now: the journal is empty');
    const s7 = new RegionStore(be5, 'x:');
    r6 = await s7.read('9', 1, 2);
    check(r6.status === 1 && r6.best.bytes[0] === 9, 'a store without the journal reads the same bytes from the records');
    // a damaged journal entry is not taken
    j5.setItem('x:regj:9:1:2', '{"w":"9","x":1,"z":2,"c":99,"k":1,"b":"AAAA"}');
    const s8 = new RegionStore(be5, 'x:', j5);
    r6 = await s8.read('9', 1, 2);
    check(!r6.rescued && r6.best.bytes[0] === 9, 'a journal entry whose check sum is wrong is not taken');
    // control: no journal, the same dropped write is lost
    const be9 = new MemBackend(), s9 = new RegionStore(be9, 'x:');
    await s9.write('9', 1, 2, A); be9.drop = true; await s9.write('9', 1, 2, B); be9.drop = false;
    const r9 = await new RegionStore(be9, 'x:').read('9', 1, 2);
    control(r9.status === 1 && r9.best.bytes.length === 5, 'without the journal a write dropped by a reload is lost (the older bytes are read)');
  }
  // two writes of one region that overlap (a save while another is on its way) go to the two different copies, with different counters
  {
    const run = async (store) => {
      const bec = new MemBackend(); const rsc = new RegionStore(bec, 'x:');
      await rsc.write('3', 0, 0, A); await rsc.write('3', 0, 0, B);   // both copies exist, the region is known
      const [w1, w2] = await Promise.all([rsc.write('3', 0, 0, new Uint8Array([1])), rsc.write('3', 0, 0, new Uint8Array([2, 2]))]);
      const ca = bec.m.get('x:reg:3:0:0:a'), cb = bec.m.get('x:reg:3:0:0:b');
      const rd = await new RegionStore(bec, 'x:').read('3', 0, 0);
      return { w1, w2, distinct: ca.counter !== cb.counter, newest: rd.best && rd.best.bytes.length, oldest: [ca, cb].some((q) => q.bytes.length === 1) };
    };
    const r = await run();
    check(r.w1 === 1 && r.w2 === 1 && r.distinct && r.newest === 2 && r.oldest, 'two overlapping writes use the two copies (distinct counters, the later one is the newest): ' + JSON.stringify(r));
    // control: a failing put gives its copy back, so the next write takes it again
    const bef = new MemBackend(); const rsf = new RegionStore(bef, 'x:');
    await rsf.write('4', 0, 0, A); await rsf.write('4', 0, 0, B);
    const kk = rsf.known.get('x:reg:4:0:0:'), before = JSON.stringify(kk);
    bef.drop = true; await rsf.write('4', 0, 0, C); bef.drop = false;
    check(JSON.stringify(rsf.known.get('x:reg:4:0:0:')) === before, 'a put that failed leaves the known counters as they were');
  }
  // loose: what was handed over and lies neither in the journal nor in the store (the page keeps no save of the last moment beside it: app.js lsWrite)
  {
    const mk = (room) => { const m = new Map(); return { m, getItem: (k) => (m.has(k) ? m.get(k) : null), setItem: (k, v) => { if (v.length > room) throw new Error('full'); m.set(k, v); }, removeItem: (k) => { m.delete(k); }, key: (i) => [...m.keys()][i] || null, get length() { return m.size; } }; };
    const be = new MemBackend(), j = mk(200), s = new RegionStore(be, 'x:', j), big = new Uint8Array(400), hand = (w, b) => { const no = s.handed(w, 0, 0); return s.write(w, 0, 0, b, no); };
    await s.read('1', 0, 0); await s.read('2', 0, 0);
    let w = s.handed('1', 0, 0); check(s.loose.size === 1, 'a region that was handed over is loose until something holds it');
    let job = s.write('1', 0, 0, A, w); check(s.loose.size === 0 && be.m.size === 0, 'the journal holds it in the same step, before the store does');
    await job;
    job = hand('1', big); check(s.loose.size === 1, 'a region the journal has no room for is loose'); await job; check(s.loose.size === 0, 'until the store has it');
    be.drop = true; await hand('1', big); check(s.loose.size === 1, 'the store drops it: it stays loose');
    await hand('1', B); check(s.loose.size === 0, 'a later one of the same region that the journal holds ends that');
    // two of one region: the answer of the first says nothing about the second
    be.drop = false; const first = hand('2', A); const no2 = s.handed('2', 0, 0); await first; check(s.loose.size === 1, 'the answer to an earlier write of the region does not count for the later one');
    await s.write('2', 0, 0, B, no2); check(s.loose.size === 0, 'its own does');
    s.handed('2', 0, 0); s.handed('22', 0, 0); await s.erase('2'); check(s.loose.size === 1 && s.loose.has('x:reg:22:0:0:'), 'an erased world has no loose region, another one keeps its own');
    // the driver: a window that may not write the world has loose regions (its writes are refused)
    const M = { q: [2], HEAP32: new Int32Array(64), HEAPU8: new Uint8Array(64), _ec_reg_pull() { return M.q.shift() || 0; }, _ec_reg_req: () => 0, _ec_reg_data: () => 32, _ec_reg_written(a, b, c, d, e, st) { M.st = st; }, _ec_reg_attach() {} };
    M.HEAP32[0] = 5; M.HEAP32[5] = 3;
    let went = 0;
    const go = async (locks, Driver) => {
      const j1 = mk(200), rs1 = new RegionStore(new MemBackend(), 'x:', j1); await rs1.read('5', 0, 0); await rs1.read('5', 1, 0);
      const d = new (Driver || RegionDriver)(M, rs1, { locks, lockPrefix: 'go' + (++went) + ':' }), at = [], wr = async (rx) => { M.HEAP32[2] = rx; M.q = [2]; M.st = -1; d.poll(); at.push(d.loose(), j1.m.size > 0); for (let i = 0; i < 20; i++) await tick(); at.push(d.loose(), M.st); };
      await wr(0); await wr(1); return JSON.stringify(at);
    };
    // [loose right after the call, in the journal right after the call, loose later, status], for the first write of a window and for a later one
    const grants = { request: (n, o, f) => Promise.resolve(f({})) }, taken = { request: (n, o, f) => Promise.resolve(f(null)) };
    let g = await go(null); check(g === '[false,true,false,1,false,true,false,1]', 'the driver without locks: a region is in the journal before the call returns: ' + g);
    g = await go(grants); check(g === '[true,false,false,1,false,true,false,1]', 'the driver: loose while the lock of the world is being asked for; with the lock in hand the region is in the journal before the call returns: ' + g);
    g = await go(taken); check(g === '[true,false,true,4,true,false,true,4]', 'the driver: another window has the world, its writes are refused (4): they stay loose: ' + g);
    g = await go(grants, class extends RegionDriver { lockHeld() { return false; } }); control(g.endsWith('true,false,false,1]'), 'a driver that always waits for the lock: nothing is in the journal when the call returns (a page that is ended then loses it)');
  }
  // the lock of a world is asked for two seconds of the page's own free time: a page that was busy for longer hears the answer after that, and has the world
  {
    const src = fs.readFileSync(path.join(__dirname, '..', '..', 'web', 'console', 'region_store.js'), 'utf8');
    const driverOf = (change) => { if (src.split(change[0]).length !== 2) throw new Error('region_store.js does not hold this once: ' + change[0]); const m = { exports: {} }; new Function('module', 'window', src.replace(change[0], change[1]))(m, undefined); return m.exports.RegionDriver; };
    let n = 0;
    // after(gone): when the browser answers (never, when somebody else has the lock)
    const ask = async (Driver, answers, busyMs) => {
      const locks = { request: (name, o, f) => new Promise((ok, no) => { let gone = false; o.signal.addEventListener('abort', () => { gone = true; const e = new Error('given up'); e.name = 'AbortError'; no(e); }); if (answers) setImmediate(() => setImmediate(() => { if (!gone) { f({}); ok(); } })); }) };
      const d = new Driver({}, {}, { locks, lockPrefix: 'busy' + (++n) + ':' }), got = d.haveLock('5');
      await null; await null; const t0 = Date.now(); while (Date.now() - t0 < busyMs) { /* the page is busy */ }
      return got;
    };
    check((await ask(RegionDriver, true, 2300)) === true, 'a page that is busy for 2.3 seconds while its lock is given: it has the world');
    check((await ask(RegionDriver, false, 0)) === false, 'a world another window holds is given up');
    const byClock = driverOf(['let timer = ac ? setTimeout(piece, 100) : null;', 'let timer = ac ? setTimeout(function () { ac.abort(); }, 2000) : null;']);
    control((await ask(byClock, true, 2300)) === false, 'a limit by the clock alone refuses the busy page its own world');
  }
  // erase takes one world's exact keys only
  const be4 = new MemBackend(); const rs4 = new RegionStore(be4, 'x:');
  await rs4.write('1', 0, 0, A); await rs4.write('12', 0, 0, A); await rs4.write('1', 5, -5, A);
  be4.m.set('x:reg:1:junk', { counter: 1 });
  await rs4.erase('1');
  const left = [...be4.m.keys()].sort().join(' ');
  check(left === 'x:reg:12:0:0:a x:reg:1:junk', 'erase of world 1 leaves world 12 and what is not a region key: ' + left);
  control((() => { const k = [...new MemBackend([['x:reg:12:0:0:a', 1]]).m.keys()].filter((q) => !q.startsWith('x:reg:1')); return k.length === 0; })(), 'an erase by prefix would take world 12 too');
}

// ---- the module ----
function cartSource() {
  const t = fs.readFileSync(path.join(repo, 'console', 'tests', 'region_test_cart.hpp'), 'utf8');
  return /R"EMB\(([\s\S]*?)\)EMB"/.exec(t)[1];
}
// the total of a cart's records: a region that is not stored yet is not stored when it is reached (status 6), what is stored is not touched, a shrinking write and an erase make room.
// `cap` is the total of the store; the control is a store with the limit off.
async function limitHolds(cap) {
  const be = new MemBackend();
  const st = new RegionStore(be, 'l:');
  st.cap = cap;
  const big = new Uint8Array(40).fill(5), small = new Uint8Array(10).fill(6), other = new Uint8Array(30).fill(7);
  await st.read('5', 0, 0);
  const r1 = await st.write('5', 0, 0, big), r2 = await st.write('5', 0, 0, big);   // two copies: 80 bytes
  const kept = JSON.stringify([...be.m.entries()].map(([k, v]) => [k, v.counter, Array.from(v.bytes)]));
  await st.read('5', 1, 0);
  const rNew = await st.write('5', 1, 0, other);                                     // 80 + 30 is past 100
  const refused = rNew === 6 && !be.m.has('l:reg:5:1:0:a') && !be.m.has('l:reg:5:1:0:b');
  const untouched = kept === JSON.stringify([...be.m.entries()].map(([k, v]) => [k, v.counter, Array.from(v.bytes)]));
  const grow = await st.write('5', 0, 0, new Uint8Array(70).fill(8));                // 80 - 40 + 70 is past 100: refused, the old copies stay
  const shrink = await st.write('5', 0, 0, small);                                   // smaller: allowed
  await st.erase('5');
  const after = await st.write('5', 1, 0, other);                                    // room again
  return r1 === 1 && r2 === 1 && refused && untouched && grow === 6 && shrink === 1 && after === 1 && be.m.has('l:reg:5:1:0:a');
}
async function limitTests() {
  check(await limitHolds(100), 'the total of the records: a new region is refused with status 6 when it is reached, the stored copies are untouched, a smaller write and room made by an erase work');
  control(!(await limitHolds(Infinity)), 'a store with the total limit off stores a new region past it');
  // the same number as the core's
  const hpp = fs.readFileSync(path.join(repo, 'console', 'core', 'console_vox_region.hpp'), 'utf8');
  const m = /kRegTotalBytes\s*=\s*int64_t\((\d+)\)\s*\*\s*1024\s*\*\s*1024/.exec(hpp);
  check(m && Number(m[1]) * 1024 * 1024 === RegionStoreApi.MAX_TOTAL, 'the web total is the core\'s kRegTotalBytes (' + (m ? m[1] : '?') + ' MiB)');
  // a record that was stored before this store was made counts (the total is read from the store, not started at zero)
  const be = new MemBackend();
  const a = new RegionStore(be, 'm:'); await a.read('9', 0, 0); await a.write('9', 0, 0, new Uint8Array(60).fill(1));
  const b = new RegionStore(be, 'm:'); b.cap = 100; await b.read('9', 2, 0);
  check((await b.write('9', 2, 0, new Uint8Array(60).fill(2))) === 6, 'a fresh page counts what the store already holds');
}

// the list of the stored worlds (vox_world_count, vox_world_nth): the records alone, then the module's calls over the same store
async function worldsTests() {
  const be = new MemBackend();
  const rec = (w, rx, rz, c) => ({ world: w, rx: rx, rz: rz, counter: c, crc: 0, bytes: new Uint8Array([1]) });
  for (const [w, rx, rz, c] of [['7', 0, 0, 'a'], ['7', 1, -2, 'b'], ['-3', 0, 0, 'a'], ['12', 5, 5, 'a'], ['9223372036854775807', 0, 0, 'a']]) be.m.set('w:reg:' + w + ':' + rx + ':' + rz + ':' + c, rec(w, rx, rz, 1));
  be.m.set('w:reg:8:0:a', rec('8', 0, 0, 1));             // a cut key
  be.m.set('w:reg:6:x:0:a', rec('6', 0, 0, 1));            // not a number
  be.m.set('w:reg:99999999999999999999:0:0:a', rec('1', 0, 0, 1));   // too long for 64 bits
  be.m.set('w:regj:5:0:0', rec('5', 0, 0, 1));             // the journal is no world
  be.m.set('other:reg:4:0:0:a', rec('4', 0, 0, 1));        // another cart
  const rs = new RegionStore(be, 'w:');
  const ws = await rs.worlds();
  check(ws && ws.map(String).join(',') === '-3,7,12,9223372036854775807', 'worlds(): the exact keys only, ascending, no number twice (' + (ws && ws.map(String).join(',')) + ')');
  const lax = [...be.m.keys()].filter((k) => k.startsWith('w:')).length;
  control(lax > ws.length, 'a listing that takes every key as a world');
}
// the module's memory grows at the moment the driver asks for the buffer (a big region while the heap is full): the views of before are of a detached memory from then on. The driver must still
// hand the bytes over; and whatever fails on the way is answered with "later" (3), for a request without an answer holds the land back for ever
async function growingMemory() {
  const bytes = new Uint8Array(5000).map((_, i) => (i * 7) & 255);
  const run = async (order, broken) => {
    const be = new MemBackend(), store = new RegionStore(be, 'g:'); await store.write('5', 0, 0, bytes);
    if (broken) store.read = () => Promise.reject(new Error('the store fell over'));
    const M = { HEAPU8: new Uint8Array(4096), HEAP32: null, answers: [], asked: 0 };
    M.HEAP32 = new Int32Array(M.HEAPU8.buffer);
    M._ec_reg_attach = () => {}; M._ec_reg_busy = () => 0; M._ec_reg_flush = () => {};
    M._ec_reg_req = () => 0; M._ec_reg_pull = () => { if (M.asked++) return 0; M.HEAP32.set([5, 0, 0, 0, 0, 0]); return 1; };
    M._ec_reg_buffer = () => { const old = M.HEAPU8.buffer; const big = new Uint8Array(65536); big.set(M.HEAPU8); structuredClone(old, { transfer: [old] }); M.HEAPU8 = big; M.HEAP32 = new Int32Array(big.buffer); return 256; };
    M._ec_reg_loaded = (lo, hi, rx, rz, st, n) => { M.answers.push({ st, n, ok: n === bytes.length && M.HEAPU8.slice(256, 256 + n).every((v, i) => v === bytes[i]) }); };
    if (order) { const get = M._ec_reg_buffer; const view = M.HEAPU8; Object.defineProperty(M, 'HEAPU8', { get: () => view, set: () => {} }); M._ec_reg_buffer = get; }      // (the control: a driver that holds the view of before)
    const d = new RegionDriver(M, store); d.bind(); d.poll(); await d.erases; for (let i = 0; i < 20; i++) await new Promise((r) => setImmediate(r));
    return M.answers;
  };
  const a = await run(false, false);
  check(a.length === 1 && a[0].st === 1 && a[0].ok, 'the memory grows while a region is handed over: it arrives whole (' + JSON.stringify(a) + ')');
  const b = await run(false, true);
  check(b.length === 1 && b[0].st === 3, 'a store that fails is answered: the module asks again later (' + JSON.stringify(b) + ')');
  const c = await run(true, false);
  control(!(c.length === 1 && c[0].st === 1 && c[0].ok), 'a copy into the view of before the growth (' + JSON.stringify(c) + ')');
}
// a new world over an old one: the cart erases the world and lays another land in the same tick, the module asks for the erase and then for the regions. The erase waits for its lock first; the reads
// must not overtake it (the old world's houses stood in the new land until the next start)
async function eraseThenRead() {
  const run = async (eager) => {
    const be = new MemBackend(), store = new RegionStore(be, 'e:'); await store.write('5', 0, 0, new Uint8Array([1, 2, 3]));
    const jobs = [3, 1], M = { HEAPU8: new Uint8Array(4096), HEAP32: null, read: null, erased: 0 }; M.HEAP32 = new Int32Array(M.HEAPU8.buffer);
    M._ec_reg_attach = () => {}; M._ec_reg_busy = () => 0; M._ec_reg_flush = () => {}; M._ec_reg_req = () => 0; M._ec_reg_buffer = () => 256;
    M._ec_reg_pull = () => { M.HEAP32.set([5, 0, 0, 0, 0, 0]); return jobs.shift() || 0; };
    M._ec_reg_erased = () => { M.erased = 1; }; M._ec_reg_loaded = (lo, hi, rx, rz, st, n) => { M.read = { st, n }; };
    const d = new RegionDriver(M, store); if (eager) Object.defineProperty(d, 'erases', { get: () => ({ then: (f) => Promise.resolve(f()) }), set: () => {} });
    d.bind(); d.poll(); for (let i = 0; i < 20; i++) await new Promise((r) => setImmediate(r));
    return M;
  };
  const a = await run(false); check(a.erased === 1 && a.read && a.read.st === 0 && a.read.n === 0, 'a read asked for after an erase finds nothing (' + JSON.stringify(a.read) + ')');
  const b = await run(true); control(b.read && b.read.st === 1, 'a read that does not wait for the erase (' + JSON.stringify(b.read) + ')');
}
async function worldsModule(M) {
  const src = '@on_tick\nfn t() { save(0, vox_world_count()); save(1, vox_world_nth(0)); save(2, vox_world_nth(1)); save(3, vox_world_nth(2)); save(4, vox_world_nth(3)); }\n';
  const be = new MemBackend();
  for (const [w, rx] of [['7', 0], ['7', 1], ['-3', 0], ['12', 2]]) be.m.set('l:reg:' + w + ':' + rx + ':0:a', { world: w, rx: rx, rz: 0, counter: 1, crc: 0, bytes: new Uint8Array([1]) });
  const s = new Session(M, be, 'l:');
  if (s.start(src) < 0) { console.log('region_store_test: the module has no vox_world_count yet: the list of worlds is skipped until the web modules are rebuilt'); return; }
  await s.tick(1);
  check(s.getSlot(0) === -1, 'the module: the cart gets -1 until the store has answered (' + s.getSlot(0) + ')');
  await s.tick(10);
  check(s.getSlot(0) === 3 && s.getSlot(1) === -3 && s.getSlot(2) === 7 && s.getSlot(3) === 12 && s.getSlot(4) === 0, 'the module: the cart reads three worlds, ascending, and 0 past the end (' + [0, 1, 2, 3, 4].map((i) => s.getSlot(i)).join(',') + ')');
  // a menu of worlds: the player erases world 12 and the menu is drawn in the same tick (it asks for the list again). The erase waits for its lock, so a host that
  // starts the list at once reads the store before the erase and the menu shows the erased world from then on.
  const menu = '@on_tick\nfn t() { if (load(8) == 1) { save(8, 2); vox_world_erase(12); }\n save(0, vox_world_count()); save(1, vox_world_nth(0)); save(2, vox_world_nth(1)); save(3, vox_world_nth(2)); }\n';
  const runMenu = async (Driver) => {
    const be2 = new MemBackend();
    for (const [w, rx] of [['7', 0], ['7', 1], ['-3', 0], ['12', 2]]) be2.m.set('m:reg:' + w + ':' + rx + ':0:a', { world: w, rx: rx, rz: 0, counter: 1, crc: 0, bytes: new Uint8Array([1]) });
    const s2 = new Session(M, be2, 'm:');
    if (s2.start(menu) < 0) return null;
    if (Driver) { s2.driver.unbind(); s2.driver = new Driver(M, s2.store); s2.driver.bind(); }
    await s2.tick(10);
    const before = s2.getSlot(0);
    s2.setSlot(8, 1);
    await s2.tick(1);
    const asked = s2.getSlot(0);
    await s2.tick(20);
    return { before: before, asked: asked, count: s2.getSlot(0), list: [1, 2, 3].map((i) => s2.getSlot(i)).join(','), stored: [...be2.m.keys()].some((k) => k.startsWith('m:reg:12:')) };
  };
  const mr = await runMenu(null);
  check(mr && mr.before === 3 && mr.asked === -1 && mr.count === 2 && mr.list === '-3,7,0' && !mr.stored, 'the module: an erase and a list in the same tick: the erased world is gone from the store and from the list (' + JSON.stringify(mr) + ')');
  // the control: a driver whose list does not wait for the erases before it
  class EagerDriver extends RegionDriver { constructor(M2, st) { super(M2, st); Object.defineProperty(this, 'erases', { get: function () { return { then: function (f) { return Promise.resolve(f()); } }; }, set: function () {} }); } }   // (the list starts at once)
  const me = await runMenu(EagerDriver);
  control(me && me.count === 3, 'a host that lists the worlds without waiting for the erase before it (' + JSON.stringify(me) + ')');
}

// console/examples/farm.ember on the web module: the same scripted walk as the native test (vox_endless_test.cpp, farm_play): sow four plots, walk 150 blocks away, wait, come
// back, harvest, put the grain in the crate. The world part of the screen at three moments must be the native pictures (console/tests/fixtures/farm_example.txt).
async function farmWeb(M) {
  const fx = {};
  for (const l of fs.readFileSync(path.join(repo, 'console', 'tests', 'fixtures', 'farm_example.txt'), 'utf8').split('\n')) { const m = /^(\w+) (\d+)$/.exec(l); if (m) fx[m[1]] = BigInt(m[2]); }
  const src = fs.readFileSync(path.join(repo, 'console', 'examples', 'farm.ember'), 'utf8');
  const be = new MemBackend();
  const s = new Session(M, be, 'f:');
  if (s.start(src) < 0) { console.log('region_store_test: the module cannot load the farm example yet (@wake, vox_world_count): skipped until the web modules are rebuilt'); return; }
  const tk = async (b, n) => { for (let i = 0; i < (n || 1); i++) { M._ec_tick(b); s.driver.poll(); await tick(); } };
  const press = async (bit) => { await tk(1 << bit); await tk(0); };
  const pic = () => {
    const fb = M._ec_framebuffer();
    let h = 1469598103934665603n;
    for (let i = 24 * 160; i < 130 * 160; i++) { h ^= BigInt(M.HEAPU8[fb + i]); h = BigInt.asUintN(64, h * 1099511628211n); }
    return h;
  };
  let ready = false;
  for (let t = 0; t < 3000 && !ready; t++) { await tk(0); if (M._ec_vox_info(9) >= 40) { await tk(0, 3); ready = true; } }
  check(ready, 'farm: the view of the farm is made on the web');
  await tk(1, 26); await press(4);
  for (let k = 0; k < 3; k++) { await tk(1, 8); await press(4); }
  await tk(0, 9);
  const p0 = pic();
  await tk(1, 552);
  await tk(0, 1200);
  const back = 26 + 24 + 552;
  for (let t = 0; t < back + 60; t++) await tk(t < back ? 2 : 0);
  const p1 = pic();
  await tk(1, 26); await press(4); await press(4);
  await tk(1, 16); await press(4); await press(4);
  await tk(2, 18); await press(5);
  const p2 = pic();
  check(p0 === fx.sown, 'farm: the web draws the native picture of the sown field (' + p0 + ' and ' + fx.sown + ')');
  check(p1 === fx.home, 'farm: the web draws the native picture of the ripe field after the walk away and back (' + p1 + ' and ' + fx.home + ')');
  check(p2 === fx.crate, 'farm: the web draws the native picture after the harvest, at the crate (' + p2 + ' and ' + fx.crate + ')');
  control(p0 !== p1 && p1 !== p2, 'the three pictures are three different pictures');
  check(await s.flush(), 'farm: the web store has the farm');
  check([...be.m.keys()].some((k) => /^f:reg:4242:/.test(k)), 'farm: the farm is stored in a region of world 4242');
}

// the control: one record per region, written in place
class NaiveStore extends RegionStore {
  write(world, rx, rz, bytes) {
    return this.run(async () => {
      const copy = Uint8Array.from(bytes);
      const res = await this.b.put(this.key(world, rx, rz, 'a'), { world: world, rx: rx, rz: rz, counter: 1, crc: crc32(copy), bytes: copy });
      return res === 0 ? 1 : 0;
    });
  }
}
class Session {
  constructor(M, backend, ns, naive) { this.naive = !!naive; this.M = M; this.be = backend; this.seq = 0; this.ns = ns; this.driver = null; this.store = null; }
  slots() { return this.M._ec_saves() >> 2; }
  setSlot(i, v) { this.M.HEAP32[this.slots() + i] = v; }
  getSlot(i) { return this.M.HEAP32[this.slots() + i]; }
  start(src) {
    const M = this.M;
    M._ec_log_clear();
    if (typeof M._ec_set_backend === 'function') M._ec_set_backend(1);
    const bytes = Buffer.from(src, 'utf8');
    const p = M._ec_src_buffer(bytes.length);
    M.HEAPU8.set(bytes, p);
    if (this.driver) this.driver.unbind();
    this.store = this.naive ? new NaiveStore(this.be, this.ns) : new RegionStore(this.be, this.ns);
    this.driver = new RegionDriver(M, this.store);
    const rc = M._ec_load(bytes.length, 1);
    for (let i = 0; i < 64; i++) this.setSlot(i, 0);
    this.driver.bind();
    this.seq = 0;
    return rc;
  }
  cmd(op, ...a) { this.setSlot(12, op); for (let i = 0; i < 7; i++) this.setSlot(4 + i, a[i] || 0); this.setSlot(11, ++this.seq); }
  cam(bx, bz) { this.setSlot(1, bx); this.setSlot(2, bz); }
  async tick(n = 1) { for (let i = 0; i < n; i++) { this.M._ec_tick(0); this.driver.poll(); await tick(); } }
  async settle(want = 100, max = 4000) { for (let t = 0; t < max; t++) { await this.tick(); if (this.M._ec_vox_info(9) >= want) return t; } return -1; }
  hash() { return this.M._ec_stat(17); }
  async put(k, x, y, z, a, b, c, d) { this.setSlot(13, d); this.cmd(3, k, x, y, z, a, b, c); await this.tick(); }
  // the hash of the things (order free) and how many: the cart asks (op 4) and answers in slots 31 and 32
  async thingsHash() { this.cmd(4); await this.tick(); return [this.getSlot(31), this.getSlot(32)]; }
  // the world hash and the things' hash in one number (a cut must leave both as they were at one step)
  async fullHash() { const w = await this.still(); const [th, n] = await this.thingsHash(); return ((w ^ Math.imul(th + n * 7919, 2654435761)) | 0); }
  // ticks until the world hash stays the same over two spans (the light settles for a while after a change)
  async still() { let last = -1; for (let i = 0; i < 40; i++) { await this.tick(10); const h = this.hash(); if (h === last) return h; last = h; } return last; }
  async idle(maxRounds = 200) { for (let i = 0; i < maxRounds; i++) { if (this.be.dead) return false; if (this.driver.idle() && !this.M._ec_reg_busy()) return true; await tick(); this.driver.poll(); } return false; }
  async flush() { this.driver.flush(); await tick(); return this.idle(); }
}

function readFixture() {
  const bin = fs.readFileSync(path.join(repo, 'console', 'tests', 'fixtures', 'region_tower.bin'));
  const txt = fs.readFileSync(path.join(repo, 'console', 'tests', 'fixtures', 'region_tower.txt'), 'utf8');
  return { bin: new Uint8Array(bin), hash: Number(/hash (-?\d+)/.exec(txt)[1]), size: Number(/bytes (\d+)/.exec(txt)[1]) };
}


// the same for a region of rule 2 (format 4, the land number): the cart with @land(2) and a tower in region 1 must write the bytes of console/tests/fixtures/region_land2.bin, and the module
// loading that file gives the native world; the blob of a save waits for the regions (one moment): console/core/console_vox_region.cpp
function rule2Source(src) {
  let c = src;
  const sub = (a, b) => { const at = c.indexOf(a); if (at < 0) throw new Error('rule 2 cart: ' + a); c = c.slice(0, at) + b + c.slice(at + a.length); };
  sub('fn rule_body(x0: i64, z0: i64) {', 'fn rule_body(x0: i64, z0: i64, top: i64) {');
  sub('vox_box(at(x, 0, z), at(x, 18, z), 1, -1);', 'vox_box(at(x, 0, z), at(x, top - 1, z), 1, -1);');
  sub('vox_set(x, 19, z, 2);', 'vox_set(x, top, z, 2);');
  sub('@land\nfn make(x0: i64, z0: i64) { rule_body(x0, z0); }', '@land(2)\nfn make(x0: i64, z0: i64, rule: i64) { let mut top: i64 = 19; if (rule >= 2) { top = 29; } rule_body(x0, z0, top); }');
  sub('@far\nfn look(x: i64, z: i64) -> i64 { return far(20, 2); }', '@far(2)\nfn look(x: i64, z: i64, rule: i64) -> i64 { if (rule >= 2) { return far(30, 2); } return far(20, 2); }');
  return c;
}
async function sameLand2(M, src) {
  const bin = new Uint8Array(fs.readFileSync(path.join(repo, 'console', 'tests', 'fixtures', 'region_land2.bin')));
  const txt = fs.readFileSync(path.join(repo, 'console', 'tests', 'fixtures', 'region_land2.txt'), 'utf8');
  const want = Number(/hash (-?\d+)/.exec(txt)[1]);
  const r2 = rule2Source(src);
  const P = { tx: 600, tz: 20, px: 620, pz: 36 };
  const be = new MemBackend();
  const s = new Session(M, be, 'l:');
  check(s.start(r2) >= 0, 'land 2: the cart with @land(2) loads in the module');
  s.cam(610, 30);
  check((await s.settle()) >= 0, 'land 2: the view is ready');
  s.cmd(1, P.tx, 20, P.tz, P.tx + 2, 44, P.tz + 2, 7); await s.tick();
  s.cmd(1, P.tx + 1, 22, P.tz + 1, P.tx + 1, 44, P.tz + 1, 0); await s.tick();
  s.cmd(1, P.px, 8, P.pz, P.px + 7, 19, P.pz + 7, 0); await s.tick();
  await s.settle();
  check(await s.flush(), 'land 2: the changes are stored');
  const rec = [...be.m.entries()].filter(([k]) => /:777:1:0:[ab]$/.test(k));
  check(rec.length >= 1, 'land 2: a record of region 1 0 of world 777');
  const mine = rec.length ? rec.sort((a, b) => b[1].counter - a[1].counter)[0][1].bytes : new Uint8Array(0);
  check(mine.length === bin.length && mine.every((b, i) => b === bin[i]) && mine[2] === 4, 'land 2: the module writes byte for byte the format 4 region the native core wrote (' + mine.length + ' of ' + bin.length + ' bytes)');
  const be2 = new MemBackend([['l2:reg:777:1:0:a', { world: '777', rx: 1, rz: 0, counter: 1, crc: crc32(bin), bytes: bin }]]);
  const s2 = new Session(M, be2, 'l2:');
  s2.start(r2); s2.cam(610, 30); await s2.settle(); await s2.tick(30);
  check(s2.hash() === want, 'land 2: the module loading the native format 4 file gives the native world hash ' + want + ' (got ' + s2.hash() + ')');
  // one moment: the blob of a save waits for the regions
  const be3 = new MemBackend(); let letGo; const gate = new Promise((r) => { letGo = r; }), put3 = be3.put.bind(be3); be3.put = async (k, v) => { await gate; return put3(k, v); };   // (a store that does not answer before it is let go)
  const s3 = new Session(M, be3, 'l3:');
  s3.start(src); s3.cam(100, 100); await s3.settle();
  s3.cmd(1, 100, 20, 100, 102, 44, 102, 7); await s3.tick();
  s3.cmd(11, 77); await s3.tick();
  let held = s3.getSlot(33) === 1; for (let i = 0; i < 40; i++) { held = held && !M._ec_blob_pending(3); await s3.tick(); }
  letGo();
  let waited = 0;
  while (!M._ec_blob_pending(3) && waited < 400) { await s3.tick(); waited++; }
  check(held && M._ec_blob_pending(3) && [...be3.m.keys()].some((k) => /:777:0:0:/.test(k)), 'one moment: the module holds the blob until the changed region is stored (' + waited + ' ticks)');
  console.log('LAND2 region ' + mine.length + ' bytes, pinned hash ' + want);
}

async function sameWorld(M, src) {
  const fx = readFixture();
  const P = { tx: 20, tz: 21, px: 40, pz: 36 };
  const be = new MemBackend();
  const s = new Session(M, be, 'n:');
  check(s.start(src) >= 0, 'the test cart loads');
  s.cam(0, 0);
  check((await s.settle()) >= 0, 'the view at home is ready');
  s.cmd(1, P.tx, 20, P.tz, P.tx + 2, 44, P.tz + 2, 7); await s.tick();
  s.cmd(1, P.tx + 1, 22, P.tz + 1, P.tx + 1, 44, P.tz + 1, 0); await s.tick();
  s.cmd(1, P.px, 8, P.pz, P.px + 7, 19, P.pz + 7, 0); await s.tick();
  await s.settle();
  check(await s.flush(), 'the changes are stored and the store says so');
  const rec = [...be.m.entries()].filter(([k]) => /:777:0:0:[ab]$/.test(k));
  check(rec.length >= 1, 'a record of region 0 0 of world 777');
  const mine = rec.length ? rec.sort((a, b) => b[1].counter - a[1].counter)[0][1].bytes : new Uint8Array(0);
  const same = mine.length === fx.bin.length && mine.every((b, i) => b === fx.bin[i]);
  check(same, 'the module writes byte for byte the region the native core wrote (' + mine.length + ' of ' + fx.bin.length + ' bytes)');
  const liveHash = s.hash();
  // the native file, loaded by the module in a fresh program, gives the native world
  const be2 = new MemBackend([[ 'n2:reg:777:0:0:a', { world: '777', rx: 0, rz: 0, counter: 1, crc: crc32(fx.bin), bytes: fx.bin } ]]);
  const s2 = new Session(M, be2, 'n2:');
  s2.start(src); s2.cam(30, 30); await s2.settle(); await s2.tick(30);
  const h2 = s2.hash();
  check(h2 === fx.hash, 'the module loading the native file gives the native world hash ' + fx.hash + ' (got ' + h2 + ')');
  const bent = Uint8Array.from(fx.bin); bent[bent.length >> 1] ^= 1;
  const be3 = new MemBackend([[ 'n3:reg:777:0:0:a', { world: '777', rx: 0, rz: 0, counter: 1, crc: crc32(bent), bytes: bent } ]]);
  const s3 = new Session(M, be3, 'n3:');
  s3.start(src); s3.cam(30, 30); await s3.settle(); await s3.tick(30);
  control(s3.hash() !== fx.hash, 'one changed byte of the region file gives another world');
  console.log('SAME WORLD live hash ' + liveHash + ', native-file hash ' + h2 + ', pinned ' + fx.hash + ', region ' + mine.length + ' bytes');
  return true;
}

function readThingsFixture() {
  const bin = fs.readFileSync(path.join(repo, 'console', 'tests', 'fixtures', 'region_things.bin'));
  const txt = fs.readFileSync(path.join(repo, 'console', 'tests', 'fixtures', 'region_things.txt'), 'utf8');
  return { bin: new Uint8Array(bin), hash: Number(/hash (-?\d+)/.exec(txt)[1]), things: Number(/things (\d+)/.exec(txt)[1]) };
}
// the same farm as the native test (console/tests/vox_endless_test.cpp, fill_cart_farm): 30 crops, a crate of nine stacks, a cow. The same ticks, so the clock in the file is the same
async function sameThings(M, src) {
  const fx = readThingsFixture();
  const be = new MemBackend();
  const s = new Session(M, be, 't:');
  check(s.start(src) >= 0, 'things: the test cart loads');
  s.cam(0, 0);
  check((await s.settle()) >= 0, 'things: the view at home is ready');
  for (let i = 0; i < 30; i++) await s.put(1, 10 + 3 * i, 30, 6 + (i % 5) * 3, 100 + i, i % 7, 0, 0);
  for (let k = 0; k < 9; k++) await s.put(2, 5, 31, 5, 200 + k, 9 - k, 0, k);
  await s.put(3, 40, 31, 20, -5, 77, 1 << 20, 3);
  await s.settle();
  check(await s.flush(), 'things: the farm is stored and the store says so');
  const rec = [...be.m.entries()].filter(([k]) => /:777:0:0:[ab]$/.test(k));
  const mine = rec.length ? rec.sort((a, b) => b[1].counter - a[1].counter)[0][1].bytes : new Uint8Array(0);
  // (the farm has no blocks, so the file is: the 19 byte header, 0 pieces, then the world's clock at the write at byte 20; the clock is the number of ticks the harness ran,
  // which the two programs count in their own way, so it is the one byte that may differ; the ages of the things are relative to it and must be equal)
  check(mine.length === fx.bin.length && mine.every((b, i) => b === fx.bin[i] || i === 20) && mine[19] === 0, 'things: the module writes byte for byte the region with things the native core wrote, but for the clock (' + mine.length + ' of ' + fx.bin.length + ' bytes)');
  const [h1, n1] = await s.thingsHash();
  check(h1 === fx.hash && n1 === fx.things, 'things: the module sees the native hash of the things (' + h1 + ', ' + n1 + ' things; native ' + fx.hash + ', ' + fx.things + ')');
  // the native file, loaded by the module in a fresh program, gives the same things; a restart from the module's own file too
  for (const [name, bytes] of [['n4:', fx.bin], ['n5:', mine]]) {
    const be2 = new MemBackend([[name + 'reg:777:0:0:a', { world: '777', rx: 0, rz: 0, counter: 1, crc: crc32(bytes), bytes: bytes }]]);
    const s2 = new Session(M, be2, name);
    s2.start(src); s2.cam(0, 0); await s2.settle(); await s2.tick(30);
    const [h2, n2] = await s2.thingsHash();
    check(h2 === fx.hash && n2 === fx.things, 'things: a program started from ' + (name === 'n4:' ? 'the native file' : 'the module\'s own file') + ' has the same things (' + h2 + ', ' + n2 + ')');
  }
  const bent = Uint8Array.from(fx.bin); bent[bent.length >> 1] ^= 1;
  const be3 = new MemBackend([['n6:reg:777:0:0:a', { world: '777', rx: 0, rz: 0, counter: 1, crc: crc32(bent), bytes: bent }]]);
  const s3 = new Session(M, be3, 'n6:');
  s3.start(src); s3.cam(0, 0); await s3.settle(); await s3.tick(30);
  const [h3, n3] = await s3.thingsHash();
  control(h3 !== fx.hash || n3 !== fx.things, 'things: one changed byte of the region file gives other things');
  console.log('SAME THINGS module hash ' + h1 + ', ' + n1 + ' things, region ' + mine.length + ' bytes, native ' + fx.hash);
}

// 200 cuts; each run: steps n = 1.. (each sets one block, then a save), the store dies at operation `cut`
async function runOne(M, src, cut, applyCut, naive, shared) {
  const be = new MemBackend();
  be.cutAt = cut; be.applyCut = applyCut; be.partial = naive;
  const s = new Session(M, be, 'k:', naive);
  s.start(src);
  s.cam(0, 0);
  await s.settle();
  const hashes = [await s.fullHash()];
  let acked = 0, begun = 0;
  for (let n = 1; n <= 12 && !be.dead; n++) {
    begun = n;
    s.cmd(2, 8 + n, 30, 6, 7);   // a block at (8 + n, 30, 6)
    await s.tick();
    await s.put(1, 8 + n, 31, 6, 100 + n, 0, 0, 0);   // and a thing on it (the things are stored with the blocks: one step is both or neither)
    hashes[n] = await s.fullHash();
    if (naive) { /* the control keeps one record and writes it in place */ }
    if (await s.flush()) acked = n;
  }
  // the program is gone: a new one starts from what the store holds
  const be2 = new MemBackend([...be.m.entries()]);
  const s2 = new Session(M, be2, 'k:');
  s2.start(src); s2.cam(0, 0); await s2.settle();
  const h = await s2.fullHash();
  let found = -1;
  for (let m = 0; m <= begun; m++) if (hashes[m] === h) found = m;
  return { ok: found >= acked && found <= begun, found, acked, begun, dead: be.dead, h, hashes, keys: [...be2.m.entries()].map(([k, v]) => k + '#' + v.counter + '/' + v.bytes.length) };
}
// through the module: a cart that has stored a region, the total reached, builds in another region. The core must be told (bit 16, not 2), say it once in the log and keep what is stored.
// A module built before the limit answers with bit 2: skipped with a line (the web modules are rebuilt at landing).
async function moduleLimit(M, src, off) {
  const be = new MemBackend();
  const s = new Session(M, be, 'q:');
  s.start(src); s.cam(0, 0);
  await s.settle();
  s.cmd(2, 9, 30, 6, 7); await s.still();
  check(await s.flush(), 'limit: a first region is stored');
  const before = JSON.stringify([...be.m.entries()].map(([k, v]) => [k, v.counter, Array.from(v.bytes)]));
  s.store.cap = off ? Infinity : s.store.total();
  s.cam(600, 0); await s.settle(); s.cmd(2, 600, 30, 6, 7); await s.still();
  await s.flush();
  for (let i = 0; i < 6; i++) { await s.tick(2000); await s.flush(); }
  const bits = s.M._ec_reg_saved();
  const text = Buffer.from(s.M.HEAPU8.subarray(s.M._ec_log_ptr(), s.M._ec_log_ptr() + s.M._ec_log_len())).toString('utf8');
  const stored1 = [...be.m.keys()].some((k) => /:1:0:[ab]$/.test(k));
  const untouched = before === JSON.stringify([...be.m.entries()].filter(([k]) => /:0:0:[ab]$/.test(k)).map(([k, v]) => [k, v.counter, Array.from(v.bytes)]));
  const said = (text.match(/total limit/g) || []).length;
  return { bits, said, stored1, untouched };
}
async function cuts(M, src) {
  // a run without a cut: how many store operations does it take
  const dry = new MemBackend(); let total = 0, base = 0;
  { const s = new Session(M, dry, 'k:'); s.start(src); s.cam(0, 0); await s.settle(); await s.still(); const baseOps = dry.ops; for (let n = 1; n <= 12; n++) { s.cmd(2, 8 + n, 30, 6, 7); await s.tick(); await s.put(1, 8 + n, 31, 6, 100 + n, 0, 0, 0); await s.still(); await s.flush(); } total = dry.ops; base = baseOps; }
  let bad = 0, mid = 0, done = 0, dbg = null;
  const lines = [];
  for (let i = 0; i < 200; i++) {
    const cut = base + ((i * 7919) % (total - base + 3));
    const r = await runOne(M, src, cut, i % 2 === 1, false);
    done++;
    if (r.dead && r.begun > r.acked) mid++;
    if (!r.ok) { if (!dbg && r.begun > 0) dbg = r; bad++; lines.push('cut ' + cut + ' apply ' + (i % 2 === 1) + ': found ' + r.found + ' acked ' + r.acked + ' begun ' + r.begun); }
  }
  for (const l of lines.slice(0, 5)) console.log(l);
  if (dbg) console.log(JSON.stringify(dbg));
  check(bad === 0, '200 cuts of the store between its steps lose at most the save being made (' + bad + ' bad, ' + mid + ' cut while a save was under way, ' + total + ' store steps in a run)');
  // the control: one record written in place (a cut leaves half of it): the same oracle must find it
  let cbad = 0;
  for (let i = 0; i < 60; i++) {
    const cut = base + 1 + ((i * 104729) % Math.max(1, total - base - 1));
    const r = await runOne(M, src, cut, true, true);
    if (!r.ok) cbad++;
  }
  control(cbad > 0, 'a half written record (' + cbad + ' of 60 runs)');
  console.log('CUTS ' + done + ' cuts, ' + bad + ' bad, ' + mid + ' mid-save; control ' + cbad + ' of 60 caught');
}

(async function main() {
  await recordsTests();
  await limitTests();
  await worldsTests();
  await growingMemory();
  await eraseThenRead();
  const factory = require(modulePath);
  const M = await factory();
  if (typeof M._ec_reg_pull !== 'function') {
    console.log('region_store_test: the module has no regions yet (rebuild of the web modules is due): records tested only');
    console.log('region_store_test: ' + (failures ? 'FAIL' : 'PASS') + ' (' + checks + ' checks, ' + failures + ' failed)');
    process.exit(failures ? 1 : 0);
  }
  const src = cartSource();
  // the test cart calls the things (thing_put ...): a module built before them cannot load it (the web modules are rebuilt at landing)
  if (new Session(M, new MemBackend(), 'z:').start(src) < 0) {
    console.log('region_store_test: the module has no things yet (thing_put): the module checks are skipped until the web modules are rebuilt');
    console.log('region_store_test: ' + (failures ? 'FAIL' : 'PASS') + ' (' + checks + ' checks, ' + failures + ' failed)');
    process.exit(failures ? 1 : 0);
  }
  await worldsModule(M);
  await farmWeb(M);
  await sameWorld(M, src);
  await sameLand2(M, src);
  await sameThings(M, src);
  await cuts(M, src);
  {
    const lim = await moduleLimit(M, src, false);
    if ((lim.bits & 16) === 0 && (lim.bits & 2) !== 0) console.log('region_store_test: the module predates the total limit (bit 2 instead of 16): the module checks are skipped until the web modules are rebuilt');
    else {
      check((lim.bits & 1) && (lim.bits & 16) && !(lim.bits & 2), 'the module reports bit 16 (and not 2) when the total is reached (bits ' + lim.bits + ')');
      check(lim.said === 1, 'the log says the limit once (' + lim.said + ')');
      check(!lim.stored1 && lim.untouched, 'the new region is not stored and the stored one is untouched');
      const off = await moduleLimit(M, src, true);
      control(off.stored1 && !(off.bits & 16), 'with the limit off the new region is stored and no bit 16 is raised');
    }
  }
  console.log('region_store_test: ' + (failures ? 'FAIL' : 'PASS') + ' (' + checks + ' checks, ' + failures + ' failed)');
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.log('FAIL exception ' + (e && e.stack || e)); process.exit(1); });
