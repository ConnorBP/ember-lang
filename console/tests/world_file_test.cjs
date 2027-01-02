#!/usr/bin/env node
// console/tests/world_file_test.cjs <REPO>
// web/console/world_file.js: the worlds of one cart as a file (build, read) and in and out of the store (collect, replace) on a model of IndexedDB. The file may come from a stranger: every
// number, length and check sum is looked at, and a file is taken whole or not at all. The page itself is driven by tools/page_check/worlds_check.mjs.
// Prints `world_file_test: PASS` or exits 1. ASCII only.
'use strict';
const fs = require('fs'), path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const WF = require(path.join(REPO, 'web', 'console', 'world_file.js'));
const RS = require(path.join(REPO, 'web', 'console', 'region_store.js'));
let checks = 0, fails = 0;
const check = (ok, what) => { checks++; if (!ok) { fails++; console.log('FAIL ' + what); } };
const bytes = (n, k) => { const u = new Uint8Array(n); let x = k * 2654435761 >>> 0 || 1; for (let i = 0; i < n; i++) { x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0; u[i] = x; } return u; };
const eq = (a, b) => Buffer.compare(Buffer.from(a), Buffer.from(b)) === 0;

// ---- the file ----
const cart = { id: 'cairnlight', origin: 'official', title: 'CAIRNLIGHT', slots: [0, 5, -7, 2147483647] };
const what = { blobs: [{ slot: 3, bytes: bytes(8460, 1) }, { slot: 4, bytes: bytes(832, 2) }, { slot: 15, bytes: bytes(131072, 3) }],
  regions: [{ world: '4000', rx: 0, rz: -1, bytes: bytes(300, 4) }, { world: '-9223372036854775808', rx: -2147483648, rz: 2147483647, bytes: bytes(1, 5) }, { world: '4001', rx: 0, rz: -1, bytes: bytes(2 * 1024 * 1024, 6) }] };
const text = WF.build(cart, what, '2026-12-28T20:00:00.000Z').join('');
const r = WF.read(text);
check(r.ok && r.file.id === 'cairnlight' && r.file.origin === 'official' && r.file.slots.join() === '0,5,-7,2147483647' && r.file.saved === '2026-12-28T20:00:00.000Z', 'a file is read back: the cart and its small slots (' + r.error + ')');
check(r.ok && r.file.blobs.length === 3 && r.file.blobs.every((b, i) => b.slot === what.blobs[i].slot && eq(b.bytes, what.blobs[i].bytes)), 'every big save, byte for byte, the largest too');
check(r.ok && r.file.regions.length === 3 && r.file.regions.every((g, i) => g.world === what.regions[i].world && g.rx === what.regions[i].rx && g.rz === what.regions[i].rz && eq(g.bytes, what.regions[i].bytes)), 'every region, byte for byte, the ends of the numbers too');
check(!/[^\x0a\x20-\x7e]/.test(text), 'the file is plain text');
check(WF.read(text.replace(/\n/g, '\r\n')).ok, 'a file whose line ends were changed on the way is still read');
check(WF.read('\ufeff' + text).ok, 'and one with a mark at its start');

// ---- what is refused, whole ----
const small = WF.build(cart, { blobs: [{ slot: 3, bytes: bytes(40, 1) }], regions: [{ world: '4000', rx: 0, rz: -1, bytes: bytes(30, 4) }] }, '').join('');
const L = small.split('\n');                             // head, B, R, END, ''
const lines = (f) => { const a = L.slice(); f(a); return a.join('\n'); };
const crcLine = (kind, u) => kind + ' ' + RS.crc32(u) + ' ' + Buffer.from(u).toString('base64');
const no = (t, what2) => { const x = WF.read(t); check(!x.ok && x.file === null && typeof x.error === 'string' && x.error.length > 0, 'refused: ' + what2); };
check(WF.read(small).ok, 'the small file is good');
no('', 'an empty file'); no('hello\n', 'some text'); no('{}\n', 'another JSON'); no(null, 'no text'); no('{"format":"ember-pocket-saves","version":1,"carts":[]}\n', 'a save file');
no(lines((a) => { a[0] = a[0].replace('"version":1', '"version":2'); }), 'a newer version');
no(lines((a) => { a[0] = a[0].replace('"version":1', '"version":0.5'); }), 'a broken version');
no(lines((a) => { a[0] = a[0].replace('"cairnlight"', '"../x"'); }), 'a cart id that is none');
no(lines((a) => { a[0] = a[0].replace('[0,', '[0.5,'); }), 'a small slot that is no whole number');
no(lines((a) => { a[0] = a[0].replace('[0,', '[2147483648,'); }), 'a small slot that is too large');
no(lines((a) => { a[0] = a[0].replace(/\[0,.*?\]/, JSON.stringify(Array(65).fill(1))); }), 'too many small slots');
for (let i = 0; i < small.length; i += 7) { const c = small[i] === 'A' ? 'B' : 'A'; const t = small.slice(0, i) + c + small.slice(i + 1), x = WF.read(t); if (i > L[0].length + 1) check(!x.ok, 'a changed letter at ' + i); }
for (let i = 0; i < small.length - 1; i += 3) check(!WF.read(small.slice(0, i)).ok, 'cut off at ' + i);
no(lines((a) => { a[1] = crcLine('B 16', bytes(4, 1)); }), 'slot 16'); no(lines((a) => { a[1] = crcLine('B -1', bytes(4, 1)); }), 'slot -1'); no(lines((a) => { a[1] = crcLine('B 03', bytes(4, 1)); }), 'slot 03');
no(lines((a) => { a[1] = crcLine('B 3', bytes(131073, 1)); }), 'a big save over 128 KB');
no(lines((a) => { a.splice(2, 0, a[1]); a[4] = 'END 3'; }), 'a slot twice'); no(lines((a) => { a.splice(3, 0, a[2]); a[4] = 'END 3'; }), 'a region twice');
no(lines((a) => { a[2] = crcLine('R 9223372036854775808 0 0', bytes(4, 1)); }), 'a world past 64 bits'); no(lines((a) => { a[2] = crcLine('R 4000 2147483648 0', bytes(4, 1)); }), 'a region past 32 bits');
no(lines((a) => { a[2] = crcLine('R 4000:0:0:a/../ 0 0', bytes(4, 1)); }), 'a world that is no number'); no(lines((a) => { a[2] = crcLine('R 4000 0 0', new Uint8Array(0)); }), 'an empty region');
no(lines((a) => { a[2] = crcLine('R 4000 0 0', bytes(2 * 1024 * 1024 + 1, 1)); }), 'a region over 2 MB');
no(lines((a) => { a[3] = 'END 1'; }), 'an end that names another number'); no(small + 'B 5 0 \n', 'something after the end'); no(lines((a) => { a[2] = 'X 1 2 3'; }), 'a line that is none');
{ const big = crcLine('R 1 0 0', bytes(2 * 1024 * 1024, 9)).slice(8), a = [L[0]]; for (let i = 0; i < 33; i++) a.push('R 1 ' + i + ' 0 ' + big.slice(0)); a.push('END 33', ''); no(a.join('\n'), 'more than 64 MB of land'); }

// ---- the store: a model of IndexedDB whose transactions are whole or nothing ----
function makeDb() {
  const data = new Map();
  const db = { data, failPut: 0, transaction(name, mode) {
    const work = [], put = [], tx = { oncomplete: null, onabort: null, onerror: null, error: null };
    const inR = (k, q) => k >= q.lo && k <= q.hi, req = (f) => { const q = { onsuccess: null }; work.push(() => { f(q); }); return q; };
    tx.objectStore = () => ({
      getAllKeys: (q) => req((x) => { x.result = [...data.keys()].filter((k) => inR(k, q)); x.onsuccess(); }),
      openCursor: (q) => req((x) => { const ks = [...data.keys()].filter((k) => inR(k, q)).sort(); let i = 0; const step = () => { x.result = i < ks.length ? { key: ks[i], value: data.get(ks[i]), continue() { i++; work.push(step); } } : null; x.onsuccess(); }; step(); }),
      put: (v, k) => { put.push(() => data.set(k, v)); if (db.failPut && put.length > db.failPut) tx.error = new Error('QuotaExceededError'); },
      delete: (k) => { put.push(() => data.delete(k)); }
    });
    const turn = () => { const w = work.shift(); if (w) { w(); setImmediate(turn); return; } if (tx.error) { if (tx.onabort) tx.onabort(); return; } for (const f of put) f(); if (tx.oncomplete) tx.oncomplete(); };
    setImmediate(turn); return tx;
  } };
  return db;
}
const B = 'ember-pocket:v1:blob:cairnlight:', RANGE = { lo: B, hi: B + '\uffff' };
const rec = (u, counter, extra) => Object.assign({ counter, crc: RS.crc32(u), bytes: u }, extra || {});
async function store() {
  const db = makeDb(), put = (k, v) => db.data.set(k, v);
  put(B + '3a', rec(bytes(50, 1), 4)); put(B + '3b', rec(bytes(50, 2), 5));                                       // the newer copy
  put(B + '4a', rec(bytes(50, 3), 9)); put(B + '4b', Object.assign(rec(bytes(50, 4), 10), { crc: 1 }));             // the newer one is torn
  put(B + '5a', rec(new Uint8Array(0), 2));                                                                     // emptied by the cart
  put(B + '6a', Object.assign(rec(bytes(50, 5), 1), { crc: 1 }));                                               // damaged
  put(B + 'reg:4000:0:-1:a', rec(bytes(60, 6), 1, { world: '4000', rx: 0, rz: -1 })); put(B + 'reg:4000:0:-1:b', rec(bytes(60, 7), 2, { world: '4000', rx: 0, rz: -1 }));
  put('ember-pocket:v1:blob:cairn:3a', rec(bytes(5, 8), 1)); put('ember-pocket:v1:blob:cairnlight2:3a', rec(bytes(5, 9), 1)); put(B + 'x:3a', rec(bytes(5, 10), 1));      // other carts, and a cart whose key begins like this one's
  const w = await WF.collect(db, B, RANGE);
  check(w.blobs.length === 2 && w.blobs[0].slot === 3 && eq(w.blobs[0].bytes, bytes(50, 2)) && w.blobs[1].slot === 4 && eq(w.blobs[1].bytes, bytes(50, 3)), 'out of the store: the newer copy that checks out of every slot, an emptied one is left out');
  check(w.regions.length === 1 && w.regions[0].world === '4000' && w.regions[0].rz === -1 && eq(w.regions[0].bytes, bytes(60, 7)) && w.bad === 1, 'the newer copy of a region; what is damaged is counted (' + w.bad + ')');
  const others = ['ember-pocket:v1:blob:cairn:3a', 'ember-pocket:v1:blob:cairnlight2:3a', B + 'x:3a'].map((k) => db.data.get(k));
  const before = [...db.data.keys()].sort().join();
  const f = WF.read(WF.build(cart, what, '').join('')).file;
  db.failPut = 6; let refused = false; try { await WF.replace(db, B, RANGE, f); } catch (e) { refused = true; }
  check(refused && [...db.data.keys()].sort().join() === before && eq(db.data.get(B + '3b').bytes, bytes(50, 2)), 'a store that refuses in the middle holds the old worlds, all of them');
  db.failPut = 0; await WF.replace(db, B, RANGE, f);
  const again = await WF.collect(db, B, RANGE);
  check(again.blobs.length === 3 && again.regions.length === 3 && again.bad === 0 && !db.data.has(B + '6a') && !db.data.has(B + 'reg:4000:0:-1:b'), 'into the store: the worlds of the file and nothing of the ones before');
  check(['ember-pocket:v1:blob:cairn:3a', 'ember-pocket:v1:blob:cairnlight2:3a', B + 'x:3a'].every((k, i) => db.data.get(k) === others[i]), 'other carts\' worlds are not touched');
  // what was put in is what the page's own reader takes
  const st = new RS.RegionStore({ get: async (k) => ({ ok: true, v: db.data.get(k) }), put: async () => 0, keys: async () => [...db.data.keys()], del: async () => true }, B);
  const g = await st.read('4001', 0, -1); check(g.status === 1 && eq(g.best.bytes, what.regions[2].bytes), 'the page\'s region store reads an imported region');
}
store().then(async () => {
  // ---- active world seed (LWD1 directory blob or legacy slot 12) ----
  const makeDir = (recs, badSum) => {
    const u = new Uint8Array(832), dv = new DataView(u.buffer);
    dv.setInt32(0, 0x3144574C, true); dv.setInt32(4, 1, true); dv.setInt32(8, recs.length, true); dv.setInt32(12, 4000 + recs.length, true);
    recs.forEach((r, i) => {
      const base = 64 + i * 64, w = base >> 2;
      dv.setInt32((w + 0) * 4, r.id, true); dv.setInt32((w + 1) * 4, r.slot, true);
      dv.setInt32((w + 2) * 4, r.ver || 1, true); dv.setInt32((w + 3) * 4, r.seed, true);
      dv.setInt32((w + 4) * 4, r.ord || 0, true);
      const nb = Buffer.from(r.name || ''), sb = Buffer.from(r.text || '');
      dv.setInt32((w + 7) * 4, nb.length, true); dv.setInt32((w + 8) * 4, sb.length, true);
      nb.copy(u, base + 36); sb.copy(u, base + 48);
    });
    let h = 17;
    for (let i = 0; i < 208; i++) if (i !== 7) { h = (h * 31 + dv.getInt32(i * 4, true) + i) % 2147483648; if (h < 0) h += 2147483648; }
    dv.setInt32(28, badSum ? h ^ 1 : h, true);
    return u;
  };
  const d1 = makeDir([{ id: 4000, slot: 3, ver: 1, seed: 42, ord: 2, name: 'HOME', text: '42' }, { id: 4001, slot: 5, ver: 2, seed: 901145679, ord: 7, name: 'MOSSY', text: 'LANTERN' }]);
  const s1 = WF.readSeed(d1, [], 'cairnlight');
  check(s1 && s1.text === 'LANTERN' && s1.seed === 901145679 && s1.name === 'MOSSY' && s1.ver === 2, 'readSeed picks the most recently played LWD1 world and its typed text');
  const d2 = makeDir([{ id: 4000, slot: 3, ver: 1, seed: 42, ord: 9, name: 'HOME', text: '' }, { id: 4001, slot: 5, ver: 2, seed: 123, ord: 4, name: 'TWO', text: 'TWO' }]);
  const s2 = WF.readSeed(d2, [], 'cairnlight');
  check(s2 && s2.text === '42' && s2.seed === 42 && s2.name === 'HOME', 'readSeed falls back to decimal digits when seed text is empty');
  const dBad = makeDir([{ id: 4000, slot: 3, ver: 1, seed: 42, ord: 1, name: 'HOME', text: '42' }], true);
  check(WF.readSeed(dBad, [], 'cairnlight') === null, 'readSeed rejects an LWD1 blob with a bad checksum');
  const dEmpty = makeDir([{ id: 4000, slot: 3, ver: 1, seed: -1, ord: 0, name: 'HOME', text: '' }]);
  const slots12 = Array(16).fill(0); slots12[12] = 777;
  const s3 = WF.readSeed(dEmpty, slots12, 'cairnlight');
  check(s3 && s3.text === '777' && s3.seed === 777 && s3.name === 'HOME', 'readSeed falls back to legacy slot 12 for cairnlight when HOME is unstarted');
  check(WF.readSeed(null, slots12, 'homefire') === null, 'readSeed does not read slot 12 for unrelated carts');
  const dNeg = makeDir([{ id: 4000, slot: 3, ver: 1, seed: 99, ord: -5, name: 'NEG', text: '99' }]);
  const s4 = WF.readSeed(dNeg, [], 'cairnlight');
  check(s4 && s4.seed === 99 && s4.name === 'NEG', 'readSeed handles negative int32 words in checksum');

  // ---- single-world list and merge (LWD1) ----
  const makeDirEx = (recs, opts) => {
    const o = opts || {};
    const u = new Uint8Array(832), dv = new DataView(u.buffer);
    const nextId = o.nextId || (4000 + recs.length);
    dv.setInt32(0, 0x3144574C, true); dv.setInt32(4, o.ver || 1, true); dv.setInt32(8, recs.length, true); dv.setInt32(12, nextId, true);
    dv.setInt32(20, o.clock || 10, true); dv.setInt32(32, o.eraseSlot || 0, true); dv.setInt32(36, o.eraseId || 0, true);
    recs.forEach((r, i) => {
      const base = 64 + i * 64, w = base >> 2;
      dv.setInt32((w + 0) * 4, r.id, true); dv.setInt32((w + 1) * 4, r.slot, true);
      dv.setInt32((w + 2) * 4, r.ver || 1, true); dv.setInt32((w + 3) * 4, r.seed, true);
      dv.setInt32((w + 4) * 4, r.ord || 0, true); dv.setInt32((w + 5) * 4, r.day || 0, true);
      dv.setInt32((w + 15) * 4, r.fires || 0, true);
      const nb = Buffer.from(r.name || ''), sb = Buffer.from(r.text || '');
      dv.setInt32((w + 7) * 4, nb.length, true); dv.setInt32((w + 8) * 4, sb.length, true);
      nb.copy(u, base + 36); sb.copy(u, base + 48);
    });
    let h = 17;
    for (let i = 0; i < 208; i++) if (i !== 7) { h = (h * 31 + dv.getInt32(i * 4, true) + i) % 2147483648; if (h < 0) h += 2147483648; }
    dv.setInt32(28, o.badSum ? h ^ 1 : h, true);
    return u;
  };
  const makeLLBlock = (seed, ver, worldId, tagByte) => {
    const u = new Uint8Array(8460), dv = new DataView(u.buffer);
    dv.setInt32(0, 0x31474C43, true); dv.setInt32(4, 4, true);
    dv.setInt32(1899 * 4, 0x57444531, true); dv.setInt32(1900 * 4, 3, true);
    dv.setInt32(1913 * 4, seed, true); dv.setInt32(1914 * 4, ver, true); dv.setInt32(1917 * 4, worldId, true);
    u[8200] = tagByte || 1;
    return u;
  };
  const readWord = (u, w) => new DataView(u.buffer, u.byteOffset, u.byteLength).getInt32(w * 4, true);

  // listWorlds
  const srcDir = makeDirEx([
    { id: 4000, slot: 3, ver: 1, seed: 42, ord: 2, day: 5, fires: 3, name: 'HOME', text: '42' },
    { id: 4001, slot: 5, ver: 2, seed: 777, ord: 9, day: 12, fires: 6, name: 'COVE', text: 'LANTERN' },
    { id: 4002, slot: 6, ver: 2, seed: 888, ord: 4, day: 3, fires: 1, name: 'PEAK', text: 'PEAK' }
  ], { nextId: 4003, clock: 10 });
  const srcFile = WF.read(WF.build(cart, {
    blobs: [
      { slot: 4, bytes: srcDir },
      { slot: 3, bytes: makeLLBlock(42, 1, 4000, 11) },
      { slot: 5, bytes: makeLLBlock(777, 2, 4001, 22) },
      { slot: 6, bytes: makeLLBlock(888, 2, 4002, 33) }
    ],
    regions: [
      { world: '4000', rx: 0, rz: 0, bytes: bytes(32, 10) },
      { world: '4001', rx: 1, rz: -2, bytes: bytes(48, 20) },
      { world: '4001', rx: 2, rz: 3, bytes: bytes(64, 21) },
      { world: '4002', rx: -1, rz: 0, bytes: bytes(40, 30) }
    ]
  }, '2026-12-30T12:00:00.000Z').join('')).file;
  const wl = WF.listWorlds(srcFile);
  check(wl.length === 3 && wl[0].id === 4001 && wl[0].name === 'COVE' && wl[0].text === 'LANTERN' && wl[0].day === 12 && wl[0].fires === 6 && wl[1].id === 4002 && wl[2].id === 4000 && wl[2].isHome, 'listWorlds lists LWD1 worlds most recently played first');
  check(WF.listWorlds({ blobs: [], regions: [] }).length === 0, 'listWorlds returns empty array when no slot 4 directory exists');
  check(WF.listWorlds({ blobs: [{ slot: 4, bytes: makeDirEx([{ id: 4000, slot: 3, seed: 42 }], { badSum: true }) }], regions: [] }).length === 0, 'listWorlds returns empty array on corrupt directory');
  check(WF.listWorlds({ blobs: [{ slot: 4, bytes: makeDirEx([{ id: 4000, slot: 3, seed: 42 }], { ver: 2 }) }], regions: [] }).length === 0, 'listWorlds returns empty array on newer LWD1 version');

  // mergeWorld: non-HOME into occupied store (slot 5 and id 4001 already taken)
  const exDir = makeDirEx([
    { id: 4000, slot: 3, ver: 1, seed: 100, ord: 1, name: 'HOME', text: '100' },
    { id: 4001, slot: 5, ver: 2, seed: 200, ord: 5, name: 'MINE', text: 'MINE' }
  ], { nextId: 4002, clock: 5 });
  const exState = { blobs: [{ slot: 4, bytes: exDir }, { slot: 3, bytes: makeLLBlock(100, 1, 4000, 1) }, { slot: 5, bytes: makeLLBlock(200, 2, 4001, 2) }], regions: [{ world: '4001', rx: 0, rz: 0, counter: 1, bytes: bytes(20, 99) }] };
  const origSrcBlob5 = srcFile.blobs.find((b) => b.slot === 5).bytes.slice();
  const m1 = WF.mergeWorld(exState, srcFile, 4001);
  check(m1.ok && m1.plan.worldId === 4002 && m1.plan.oldId === 4001 && m1.plan.newSlot === 6 && !m1.plan.replacedHome, 'mergeWorld assigns fresh id 4002 and free slot 6 when 4001/slot 5 are taken');
  check(readWord(m1.plan.blob.bytes, 1917) === 4002 && m1.plan.blob.bytes[8200] === 22, 'mergeWorld patches block EXT0+17 to the new world id');
  check(readWord(srcFile.blobs.find((b) => b.slot === 5).bytes, 1917) === 4001 && eq(srcFile.blobs.find((b) => b.slot === 5).bytes, origSrcBlob5), 'mergeWorld does not mutate the source file buffers');
  check(m1.plan.regions.length === 2 && m1.plan.regions.every((r) => r.world === '4002') && eq(m1.plan.regions[0].bytes, bytes(48, 20)), 'mergeWorld remaps only the selected world\'s regions to the new id');
  const m1List = WF.listWorlds({ blobs: [{ slot: 4, bytes: m1.plan.dirBytes }], regions: [] });
  check(m1List.length === 3 && m1List[0].id === 4002 && m1List[0].slot === 6 && m1List[0].name === 'COVE' && m1List[0].text === 'LANTERN' && m1List[0].seed === 777 && m1List[0].ver === 2, 'mergeWorld updates LWD1 directory with valid checksum and puts imported world on top');

  // a region names its world in its own bytes, and the core takes none that names another world than the one it is kept under: the new number is written into them
  { const reg = (world, n) => { const b = bytes(n, 7); b[0] = 69; b[1] = 82; b[2] = 4; new DataView(b.buffer).setBigInt64(3, BigInt(world), true); return b; }, names = (b) => String(new DataView(b.buffer, b.byteOffset, b.byteLength).getBigInt64(3, true));
    const f = { blobs: srcFile.blobs, regions: [{ world: '4001', rx: 0, rz: -1, bytes: reg('4001', 90) }, { world: '4001', rx: 1, rz: 0, bytes: reg('4000', 40) }, { world: '4002', rx: 0, rz: 0, bytes: reg('4002', 50) }] }, was = f.regions.map((q) => q.bytes.slice());
    const m = WF.mergeWorld(exState, f, 4001), same = (a, b) => eq(a.subarray(0, 3), b.subarray(0, 3)) && eq(a.subarray(11), b.subarray(11));
    check(m.ok && m.plan.regions.length === 2 && m.plan.regions.every((q, i) => names(q.bytes) === '4002' && same(q.bytes, was[i])) && f.regions.every((q, i) => eq(q.bytes, was[i])), 'mergeWorld writes the new number of the world into each of its regions, and nothing else (also into one that named a wrong number before)');
    const db = makeDb(); await WF.replace(db, B, RANGE, { id: 'cairnlight', blobs: [], regions: f.regions });
    const k1 = db.data.get(B + 'reg:4001:0:-1:a'), k2 = db.data.get(B + 'reg:4001:1:0:a'); check(k1 && k2 && eq(k1.bytes, was[0]) && names(k2.bytes) === '4001' && same(k2.bytes, was[1]) && k1.crc === RS.crc32(k1.bytes) && k2.crc === RS.crc32(k2.bytes), 'replace leaves a region that names its world as it is, and puts one right that names another (a world that was added before this was known); the check sums are those of the bytes');
  }

  // mergeWorld: into empty store (no slot 4)
  const mEmpty = WF.mergeWorld({ blobs: [], regions: [] }, srcFile, 4002);
  check(mEmpty.ok && mEmpty.plan.worldId === 4001 && mEmpty.plan.newSlot === 5 && mEmpty.plan.regions.length === 1 && mEmpty.plan.regions[0].world === '4001', 'mergeWorld synthesizes LWD1 directory when store has no slot 4');
  const mEmptyList = WF.listWorlds({ blobs: [{ slot: 4, bytes: mEmpty.plan.dirBytes }], regions: [] });
  check(mEmptyList.length === 2 && mEmptyList[0].name === 'PEAK' && mEmptyList[1].name === 'HOME', 'synthesized directory contains HOME and imported world');

  // mergeWorld: HOME into empty store restores HOME slot 3 / id 4000
  const mHomeEmpty = WF.mergeWorld({ blobs: [], regions: [] }, srcFile, 4000);
  check(mHomeEmpty.ok && mHomeEmpty.plan.replacedHome && mHomeEmpty.plan.worldId === 4000 && mHomeEmpty.plan.newSlot === 3 && mHomeEmpty.plan.regions.length === 1 && mHomeEmpty.plan.regions[0].world === '4000', 'mergeWorld restores HOME into slot 3 when no existing HOME exists');

  // mergeWorld: HOME when existing HOME is present becomes a new non-HOME world
  const mHomeCopy = WF.mergeWorld(exState, srcFile, 4000);
  check(mHomeCopy.ok && !mHomeCopy.plan.replacedHome && mHomeCopy.plan.worldId === 4002 && mHomeCopy.plan.newSlot === 6 && readWord(mHomeCopy.plan.blob.bytes, 1917) === 4002 && mHomeCopy.plan.regions[0].world === '4002', 'mergeWorld adds HOME as a separate world when an existing HOME is present');

  // mergeWorld: refuses legacy (non-v4) HOME block when adding as a separate world
  const legFile = { blobs: [{ slot: 4, bytes: srcDir }, { slot: 3, bytes: bytes(200, 5) }], regions: [] };
  check(!WF.mergeWorld(exState, legFile, 4000).ok, 'mergeWorld refuses non-v4 block when importing HOME as a separate world');

  // mergeWorld: skips eraseSlot, orphan slot blobs, and orphan region world ids
  const orphanDir = makeDirEx([{ id: 4000, slot: 3, ver: 1, seed: 100, ord: 1, name: 'HOME', text: '100' }], { nextId: 4003, eraseSlot: 5, eraseId: 4002 });
  const mOrphan = WF.mergeWorld({ blobs: [{ slot: 4, bytes: orphanDir }, { slot: 6, bytes: makeLLBlock(9, 2, 4009, 9) }], regions: [{ world: '4005', rx: 0, rz: 0, counter: 1, bytes: bytes(16, 1) }] }, srcFile, 4001);
  check(mOrphan.ok && mOrphan.plan.newSlot === 7 && mOrphan.plan.worldId === 4006, 'mergeWorld skips pending eraseSlot, orphan slot blob, and orphan region world id');

  // mergeWorld: refusals
  const fullRecs = [{ id: 4000, slot: 3, ver: 1, seed: 1, ord: 1, name: 'HOME', text: '1' }];
  for (let i = 0; i < 11; i++) fullRecs.push({ id: 4001 + i, slot: 5 + i, ver: 2, seed: 10 + i, ord: 2 + i, name: 'W' + i, text: String(10 + i) });
  check(!WF.mergeWorld({ blobs: [{ slot: 4, bytes: makeDirEx(fullRecs, { nextId: 4012, clock: 20 }) }], regions: [] }, srcFile, 4001).ok, 'mergeWorld refuses when all 12 world slots are full');
  check(!WF.mergeWorld({ blobs: [{ slot: 4, bytes: makeDirEx([{ id: 4000, slot: 3, seed: 1 }], { ver: 2 }) }], regions: [] }, srcFile, 4001).ok, 'mergeWorld refuses newer LWD1 directory in store');
  check(!WF.mergeWorld({ blobs: [{ slot: 4, bytes: makeDirEx([{ id: 4000, slot: 3, seed: 1 }], { badSum: true }) }], regions: [] }, srcFile, 4001).ok, 'mergeWorld refuses damaged LWD1 directory in store');
  check(!WF.mergeWorld(exState, srcFile, 4999).ok, 'mergeWorld refuses unknown world id');
  check(!WF.mergeWorld(exState, { blobs: [], regions: [] }, 4001).ok, 'mergeWorld refuses file without LWD1 directory');
  const mismatchFile = { blobs: [{ slot: 4, bytes: srcDir }, { slot: 5, bytes: makeLLBlock(999, 2, 4001, 22) }], regions: [] };
  check(!WF.mergeWorld(exState, mismatchFile, 4001).ok, 'mergeWorld refuses block whose seed disagrees with its directory entry');

  // merge() in store: atomic, preserves ping-pong copies, existing worlds, other carts, and rolls back on failure
  async function mergeStore() {
    const db = makeDb(), put = (k, v) => db.data.set(k, v);
    const otherKey = 'ember-pocket:v1:blob:cairn:3a', otherRec = rec(bytes(12, 77), 1);
    put(otherKey, otherRec);
    put(B + '4a', rec(exDir, 5));
    put(B + '4b', rec(makeDirEx([{ id: 4000, slot: 3, ver: 1, seed: 100, ord: 1, name: 'HOME', text: '100' }], { nextId: 4001, clock: 1 }), 4));
    put(B + '3a', rec(makeLLBlock(100, 1, 4000, 1), 3));
    put(B + '5a', rec(makeLLBlock(200, 2, 4001, 2), 2));
    put(B + '6b', rec(new Uint8Array(0), 8)); // stale emptied copy in slot 6
    put(B + 'reg:4001:0:0:a', rec(bytes(20, 99), 1, { world: '4001', rx: 0, rz: 0 }));

    // failure mid-write leaves store unchanged
    const before = [...db.data.keys()].sort().join();
    db.failPut = 1;
    let refused = false;
    try { await WF.merge(db, B, RANGE, srcFile, 4001); } catch (e) { refused = true; }
    check(refused && [...db.data.keys()].sort().join() === before && readWord(db.data.get(B + '4a').bytes, 2) === 2, 'merge rolls back completely when store refuses mid-transaction');

    // success writes new dir to older ping-pong copy (4b) with counter 6, keeping 4a (counter 5) intact
    db.failPut = 0;
    const plan = await WF.merge(db, B, RANGE, srcFile, 4001);
    check(plan.worldId === 4002 && plan.newSlot === 6, 'merge returns allocated worldId and slot');
    check(db.data.get(B + '4a').counter === 5 && db.data.get(B + '4b').counter === 6 && readWord(db.data.get(B + '4b').bytes, 2) === 3, 'merge updates the older slot 4 ping-pong copy with maxCounter + 1');
    check(db.data.get(B + '6a').counter === 9 && !db.data.has(B + '6b') && readWord(db.data.get(B + '6a').bytes, 1917) === 4002, 'merge writes new slot above stale counter and removes stale b copy');
    check(db.data.has(B + '3a') && db.data.has(B + '5a') && db.data.has(B + 'reg:4001:0:0:a') && db.data.get(otherKey) === otherRec, 'merge leaves existing worlds and other carts untouched');
    const st = new RS.RegionStore({ get: async (k) => ({ ok: true, v: db.data.get(k) }), put: async () => 0, keys: async () => [...db.data.keys()], del: async () => true }, B);
    const g = await st.read('4002', 1, -2);
    check(g.status === 1 && eq(g.best.bytes, bytes(48, 20)), 'RegionStore reads a region imported and remapped by merge');

    // refuses when slot 4 only has a damaged record
    const dbBad = makeDb();
    dbBad.data.set(B + '4a', Object.assign(rec(exDir, 3), { crc: 1 }));
    let badRefused = false;
    try { await WF.merge(dbBad, B, RANGE, srcFile, 4001); } catch (e) { badRefused = true; }
    check(badRefused && dbBad.data.size === 1, 'merge refuses when slot 4 only has a damaged record');
  }
  // a world that does not fit: every region is kept twice, so a land needs twice its size of the room there is for all worlds (MAX_TOTAL of region_store.js)
  async function room() {
    const MB = 1048576, land = (w, n, from) => { const a = []; for (let i = 0; i < n; i++) a.push({ world: String(w), rx: i, rz: from || 0, bytes: new Uint8Array(MB).fill(i + 1) }); return a; };
    const real = (db) => new RS.RegionStore({ get: async (k) => ({ ok: true, v: db.data.get(k) }), put: async (k, v) => { db.data.set(k, v); return 0; }, keys: async (pre) => [...db.data.keys()].filter((k) => k.startsWith(pre)), del: async (k) => db.data.delete(k) }, B);
    const mine = () => { const db = makeDb(); db.data.set(B + '4a', rec(makeDirEx([{ id: 4000, slot: 3, ver: 2, seed: 100, ord: 1, name: 'HOME', text: '100' }], { nextId: 4001, clock: 1 }), 5)); for (const r of land(4000, 10)) db.data.set(B + 'reg:4000:' + r.rx + ':0:a', rec(r.bytes, 1, { world: '4000', rx: r.rx, rz: 0 })); return db; };
    const friend = (n) => ({ blobs: [{ slot: 4, bytes: srcDir }], regions: land(4001, n) });
    const changeAll = async (db) => { const st = real(db), got = new Set(); for (const k of [...db.data.keys()]) { const m = /reg:(\d+):(\d+):0:a$/.exec(k); if (!m) continue; await st.read(m[1], +m[2], 0); got.add(await st.write(m[1], +m[2], 0, new Uint8Array(MB).fill(99))); } return [...got].join(); };
    check(WF.MAX_TOTAL === RS.MAX_TOTAL, 'the limit for all land is the one of region_store.js');
    const db = mine(), before = [...db.data.entries()]; let why = '';
    try { await WF.merge(db, B, RANGE, friend(23), 4001); } catch (e) { why = e.message; }
    check(/needs 66 MB/.test(why) && /room for 64 MB/.test(why), 'a world that does not fit beside the land that is here is refused with both numbers: ' + why);
    check(db.data.size === before.length && before.every((e) => db.data.get(e[0]) === e[1]), 'and nothing was changed');
    check((await changeAll(db)) === '1', 'the player\'s own land can still be changed everywhere');
    const fits = mine(); await WF.merge(fits, B, RANGE, friend(22), 4001);
    check((await changeAll(fits)) === '1', 'a world that just fits is added, and every region of both lands can be changed');
    const both = mine(); for (const r of land(4000, 10)) both.data.set(B + 'reg:4000:' + r.rx + ':0:b', rec(r.bytes, 2, { world: '4000', rx: r.rx, rz: 0 }));
    why = ''; try { await WF.merge(both, B, RANGE, friend(22), 4001); } catch (e) { why = e.message; }
    check(why === '', 'a land that has both copies already is not counted four times ' + why);
    // control: the same land put in without adding up, as it was before
    const old = mine(); for (const r of land(4001, 60)) old.data.set(B + 'reg:4001:' + r.rx + ':0:a', rec(r.bytes, 1, { world: '4001', rx: r.rx, rz: 0 }));
    check(/6/.test(await changeAll(old)), 'control: without the look a change is refused afterwards (answer 6)');
    // all worlds of a file
    const all = mine(), was = [...all.data.entries()]; why = '';
    try { await WF.replace(all, B, RANGE, friend(33)); } catch (e) { why = e.message; }
    check(/^it does not fit. It needs 66 MB, and there is room for 64 MB/.test(why) && WF.replaceProblem(friend(33)) === why, 'all worlds of a file that is too large: refused with both numbers: ' + why);
    check(all.data.size === was.length && was.every((e) => all.data.get(e[0]) === e[1]), 'and the worlds that are here stay');
    await WF.replace(all, B, RANGE, friend(32));
    check((await changeAll(all)) === '1' && WF.replaceProblem(friend(32)) === '', 'a file that just fits is taken, and all of it can be changed');
  }
  return mergeStore().then(room);
}).then(() => {
  const wfSrc = fs.readFileSync(path.join(REPO, 'web', 'console', 'world_file.js'), 'utf8');
  check(wfSrc.split('for (const r of file.regions) os.put(').length === 2, 'world_file.js preserves worlds_check.mjs control hook');
  const html = fs.readFileSync(path.join(REPO, 'web', 'console', 'index.html'), 'utf8');
  check(/<script src="world_file\.js"><\/script>/.test(html) && /id="btnWorldsExport"/.test(html) && /id="btnWorldsImport"/.test(html) && /id="btnWorldsSeed"/.test(html), 'index.html loads world_file.js and has its worlds buttons');
  console.log(fails ? 'world_file_test: FAIL (' + fails + ' of ' + checks + ')' : 'world_file_test: PASS');
  process.exit(fails ? 1 : 0);
}).catch((e) => { console.log('FAIL ' + (e && e.stack || e)); process.exit(1); });
