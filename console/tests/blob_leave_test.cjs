#!/usr/bin/env node
// blob_leave_test.cjs <REPO>
// web/console/blob_leave.js: the rules for the save of the last moment kept in localStorage (one entry for each game and slot: counter, checksum, length, bytes), with a control for
// each rule (the same source with the one line changed that keeps the rule must break it). Node only; no page, no IndexedDB.
'use strict';
const path = require('path');
const fs = require('fs');
const REPO = path.resolve(process.argv[2] || '.');
const FILE = path.join(REPO, 'web', 'console', 'blob_leave.js');
const SOURCE = fs.readFileSync(FILE, 'utf8');
let failures = 0;
function check(c, what) { if (!c) { failures++; console.log('FAIL ' + what); } else console.log('ok   ' + what); }
function control(caught, what) { if (!caught) { failures++; console.log('FAIL control not caught: ' + what); } else console.log('control ' + what + ': caught'); }
function load(change) {
  let src = SOURCE;
  if (change) { const n = src.split(change[0]).length - 1; if (n !== 1) { console.log('FAIL blob_leave.js holds this ' + n + ' times: ' + change[0].slice(0, 80)); process.exit(1); } src = src.replace(change[0], change[1]); }
  const m = { exports: {} };
  new Function('module', 'window', src)(m, undefined);
  return m.exports;
}
function fakeLs(o) {
  o = o || {};
  const m = new Map();
  return {
    m, get length() { return m.size; }, key(i) { return [...m.keys()][i] === undefined ? null : [...m.keys()][i]; },
    getItem(k) { return m.has(k) ? m.get(k) : null; },
    setItem(k, v) { if (o.throws) { const e = new Error('full'); e.name = 'QuotaExceededError'; throw e; } m.set(k, String(v)); },
    removeItem(k) { m.delete(k); },
  };
}
const B = load();
const PB = 'p:', G = 'p:blob:g:', H = 'p:blob:h:';
const u = (...a) => Uint8Array.from(a);
const same = (a, b) => a && b && a.length === b.length && a.every((x, i) => x === b[i]);

// 1. what goes in comes out, with its number
{
  const ls = fakeLs();
  check(B.put(ls, PB, G, 3, 7, u(1, 2, 3)) === 'put', 'a save is put');
  const e = B.take(ls, G, 3);
  check(e && e.counter === 7 && same(e.bytes, u(1, 2, 3)), 'and taken again with its number and bytes');
  check(B.take(ls, G, 4) === null && B.take(ls, H, 3) === null, 'another slot and another game have no entry');
  check([...ls.m.keys()].every((k) => k.indexOf(G) === 0), 'the key is under the game\'s own prefix (' + [...ls.m.keys()].join(',') + ')');
  check(B.put(ls, PB, G, 5, 2, u()) === 'put' && B.take(ls, G, 5).bytes.length === 0, 'a save of length 0 (the cart\'s delete) is kept too: it is a save with a number');
}
// 2. numbers: a newer one replaces, the same or an older one does not
{
  const ls = fakeLs();
  B.put(ls, PB, G, 0, 5, u(5));
  check(B.put(ls, PB, G, 0, 6, u(6)) === 'put' && B.take(ls, G, 0).counter === 6, 'a newer save replaces the entry');
  check(B.put(ls, PB, G, 0, 6, u(9)) === 'kept' && same(B.take(ls, G, 0).bytes, u(6)), 'the same number does not');
  check(B.put(ls, PB, G, 0, 4, u(4)) === 'kept' && B.take(ls, G, 0).counter === 6, 'an older one does not');
  const bad = load(['if (m && +m[1] >= counter && decode(was)) return \'kept\';', 'if (false) return \'kept\';']);
  const l2 = fakeLs(); bad.put(l2, PB, G, 0, 6, u(6)); bad.put(l2, PB, G, 0, 4, u(4));
  control(bad.take(l2, G, 0).counter === 4, 'without the number rule an older save overwrites a newer entry');
}
// 3. limit of size; a refused or full localStorage never throws and never removes anything
{
  const ls = fakeLs();
  ls.setItem('p:other', 'x'.repeat(100));
  check(B.put(ls, PB, G, 0, 1, new Uint8Array(B.MAX_BYTES)) === 'put', 'a save of exactly the limit (' + B.MAX_BYTES + ' bytes) is put');
  check(B.put(ls, PB, G, 1, 1, new Uint8Array(B.MAX_BYTES + 1)) === 'big' && ls.getItem(B.key(G, 1)) === null, 'a larger one is left to IndexedDB (nothing written)');
  check(B.MAX_BYTES === 131072 && B.MAX_CHARS * 2 <= 5 * 1024 * 1024 / 8 * 2 * 1.0001 && B.MAX_CHARS * 8 <= 5.3 * 1024 * 1024, 'one entry may hold the largest big save (131072 bytes) and all entries of the page take at most an eighth of its 5 MB');
  const full = fakeLs({ throws: true });
  full.m.set('p:other', 'keep'); full.m.set(B.key(G, 2), B.encode(3, u(3)));
  let r = null, threw = false;
  try { r = B.put(full, PB, G, 2, 9, u(9)); } catch (e) { threw = true; }
  check(!threw && r === 'full', 'a full localStorage (the write throws) gives \'full\' and throws nothing');
  check(full.m.get('p:other') === 'keep' && B.take(full, G, 2).counter === 3 && full.m.size === 2, 'nothing else was removed: the other key and the older entry are as they were');
  const nothrow = load(['    } catch (e) { return \'full\'; }', '    } finally { }']);
  let t2 = false; try { nothrow.put(fakeLs({ throws: true }), PB, G, 0, 1, u(1)); } catch (e) { t2 = true; }
  control(t2, 'without the guard a full localStorage throws into the leaving page');
  check(B.put(null, PB, G, 0, 1, u(1)) === 'none' && B.take(null, G, 0) === null, 'no localStorage: nothing happens, nothing throws');
  B.drop(null, G, 0, 1); B.dropGame(null, G);
  check(B.put(ls, PB, G, 16, 1, u(1)) === 'none' && B.put(ls, PB, G, -1, 1, u(1)) === 'none' && B.put(ls, PB, G, 0, 0, u(1)) === 'none', 'a slot or a number that cannot be is refused');
  // the whole page
  const many = fakeLs();
  let put = 0, refused = 0;
  for (let g = 0; g < 8; g++) for (let s = 0; s < 4; s++) { const r2 = B.put(many, PB, 'p:blob:g' + g + ':', s, 1, new Uint8Array(B.MAX_BYTES)); if (r2 === 'put') put++; else if (r2 === 'full') refused++; }
  let chars = 0; for (const [k, v] of many.m) if (/:ls:\d+$/.test(k)) chars += v.length;
  check(refused > 0 && chars <= B.MAX_CHARS, 'all entries of the page together stay under ' + B.MAX_CHARS + ' characters (' + put + ' put, ' + refused + ' refused, ' + chars + ' characters)');
  const nolimit = load(['if (used(ls, pageBase, k) + text.length > MAX_CHARS) return \'full\';', '']);
  const m2 = fakeLs(); let c2 = 0; for (let g = 0; g < 8; g++) for (let s = 0; s < 4; s++) nolimit.put(m2, PB, 'p:blob:g' + g + ':', s, 1, new Uint8Array(B.MAX_BYTES)); for (const [, v] of m2.m) c2 += v.length;
  control(c2 > B.MAX_CHARS, 'without the limit of the page the entries crowd it (' + c2 + ' characters)');
}
// 4. a damaged entry is dropped
{
  const good = B.encode(4, u(1, 2, 3, 4));
  const cases = {
    'a wrong checksum': good.replace('"k":' + B.crc32(u(1, 2, 3, 4)), '"k":1'),
    'bytes changed': JSON.stringify(Object.assign(JSON.parse(good), { b: Buffer.from([1, 2, 3, 5]).toString('base64') })),
    'a wrong length': JSON.stringify(Object.assign(JSON.parse(good), { n: 3 })),
    'cut off': good.slice(0, good.length - 7),
    'not JSON': 'garbage',
    'another version': JSON.stringify(Object.assign(JSON.parse(good), { v: 2 })),
    'a number that is none': JSON.stringify(Object.assign(JSON.parse(good), { c: -1 })),
    'a text instead of bytes': JSON.stringify(Object.assign(JSON.parse(good), { b: 5 })),
    'bytes that are not base64': JSON.stringify(Object.assign(JSON.parse(good), { b: '!!!' })),
    'too many bytes': JSON.stringify({ v: 1, c: 1, n: B.MAX_BYTES + 1, k: 0, b: '' }),
  };
  check(B.take(fakeLsWith(B.key(G, 0), good), G, 0).counter === 4, 'the entry used below is good');
  for (const [name, text] of Object.entries(cases)) {
    const ls = fakeLsWith(B.key(G, 0), text);
    check(B.take(ls, G, 0) === null && ls.getItem(B.key(G, 0)) === null, 'a damaged entry (' + name + ') is not given and is removed');
  }
  const nocrc = load(['if (u.length !== o.n || crc32(u) !== o.k) return null;', 'if (u.length !== o.n) return null;']);
  control(nocrc.take(fakeLsWith(B.key(G, 0), cases['bytes changed']), G, 0) !== null, 'without the checksum an entry with changed bytes is taken');
}
function fakeLsWith(k, v) { const ls = fakeLs(); ls.m.set(k, v); return ls; }
// 5. an answered write takes the entry out when it is not newer than the write
{
  const mk = (c) => { const ls = fakeLs(); B.put(ls, PB, G, 0, c, u(c)); return ls; };
  let ls = mk(5); B.drop(ls, G, 0, 5); check(ls.getItem(B.key(G, 0)) === null, 'the write of the same number was answered: the entry goes');
  ls = mk(5); B.drop(ls, G, 0, 6); check(ls.getItem(B.key(G, 0)) === null, 'the write of a newer number: the entry goes');
  ls = mk(5); B.drop(ls, G, 0, 4); check(B.take(ls, G, 0).counter === 5, 'the write of an older number: the entry stays (a newer save is not answered yet)');
  ls = mk(5); B.drop(ls, G, 0); check(ls.getItem(B.key(G, 0)) === null, 'no number given (a delete of a damaged slot, an import): the entry goes');
  ls = mk(5); B.put(ls, PB, G, 1, 2, u(2)); B.put(ls, PB, H, 0, 2, u(2)); B.dropGame(ls, G);
  check(ls.getItem(B.key(G, 0)) === null && ls.getItem(B.key(G, 1)) === null && B.take(ls, H, 0) !== null, 'dropGame clears every slot of the game and no other game');
  const old = load(['if (!e || e.counter <= counter) remove(ls, base, slot);', 'remove(ls, base, slot);']);
  ls = mk(5); old.drop(ls, G, 0, 4);
  control(ls.getItem(B.key(G, 0)) === null, 'without the number check an old answer takes a newer entry away');
}
// 6. the next start: what is done with an entry, given the best copy of the store
{
  const e = (c) => ({ counter: c, bytes: u(c) });
  check(B.decide(e(5), 4) === 'use', 'newer than the store: use');
  check(B.decide(e(5), 5) === 'drop', 'the same as the store: drop');
  check(B.decide(e(5), 9) === 'drop', 'older than the store: drop (an imported, restored or later save is not overtaken)');
  check(B.decide(e(1), -1) === 'use', 'the store holds nothing: use');
  check(B.decide(null, 3) === 'none', 'no entry: nothing');
  const ge = load(['return entry.counter > storeCounter ? \'use\' : \'drop\';', 'return entry.counter >= storeCounter ? \'use\' : \'drop\';']);
  control(ge.decide(e(5), 5) === 'use', 'with >= the same save is written once more (and an equal one could be taken over a newer one)');
  const always = load(['return entry.counter > storeCounter ? \'use\' : \'drop\';', 'return \'use\';']);
  control(always.decide(e(5), 9) === 'use', 'without the comparison an old entry overtakes a newer save');
}
// 7. the files are in place
{
  const html = fs.readFileSync(path.join(REPO, 'web', 'console', 'index.html'), 'utf8');
  check(/<script src="blob_leave\.js"><\/script>/.test(html), 'index.html loads blob_leave.js');
  check(html.indexOf('blob_leave.js') < html.indexOf('"app.js') || html.indexOf('blob_leave.js') < html.indexOf('app.js'), 'before app.js');
}
if (failures) { console.log('blob_leave_test: FAIL (' + failures + ')'); process.exit(1); }
console.log('blob_leave_test: PASS');
