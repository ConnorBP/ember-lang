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
// o.throws: every write is refused; o.room: the characters (keys and values) that fit
function fakeLs(o) {
  o = o || {};
  const m = new Map();
  const size = () => { let n = 0; for (const [k, v] of m) n += k.length + v.length; return n; };
  return {
    m, get length() { return m.size; }, key(i) { return [...m.keys()][i] === undefined ? null : [...m.keys()][i]; },
    getItem(k) { return m.has(k) ? m.get(k) : null; },
    setItem(k, v) {
      v = String(v);
      if (o.throws || (o.room !== undefined && size() - (m.has(k) ? k.length + m.get(k).length : 0) + k.length + v.length > o.room)) { const e = new Error('full'); e.name = 'QuotaExceededError'; throw e; }
      m.set(k, v);
    },
    removeItem(k) { m.delete(k); },
  };
}
const B = load();
const PB = 'p:', G = 'p:blob:g:', H = 'p:blob:h:';
const u = (...a) => Uint8Array.from(a);
const same = (a, b) => a && b && a.length === b.length && a.every((x, i) => x === b[i]);
const EMPTY = [[0, 0]];                                             // the line of a game whose store held nothing
const part = (slot, counter, bytes, line) => ({ slot, counter, bytes, line: line || EMPTY });
const one = (b, ls, g, slot, counter, bytes, line) => b.putAll(ls, PB, g, [part(slot, counter, bytes, line)]);
const sto = (counter, bytes) => ({ counter, crc: B.crc32(bytes) });   // the best copy of a store

// 1. what goes in comes out, with its number and its line
{
  const ls = fakeLs();
  check(one(B, ls, G, 3, 7, u(1, 2, 3), [[6, 99], [5, 98]]) === true, 'a save is put');
  const e = B.take(ls, G, 3);
  check(e && e.counter === 7 && same(e.bytes, u(1, 2, 3)) && e.crc === B.crc32(u(1, 2, 3)) && JSON.stringify(e.line) === '[[6,99],[5,98]]', 'and taken again with its number, checksum, line and bytes');
  check(B.take(ls, G, 4) === null && B.take(ls, H, 3) === null, 'another slot and another game have no entry');
  check([...ls.m.keys()].every((k) => k.indexOf(G) === 0), 'the key is under the game\'s own prefix (' + [...ls.m.keys()].join(',') + ')');
  check(one(B, ls, G, 5, 2, u()) && B.take(ls, G, 5).bytes.length === 0, 'a save of length 0 (the cart\'s delete) is kept too: it is a save with a number');
  const line = []; for (let i = 0; i < 40; i++) B.lineAdd(line, { counter: i + 1, crc: i });
  check(line.length === B.LINE && line[line.length - 1][0] === 40 && JSON.stringify(B.lineAdd([], null)) === '[[0,0]]', 'a line keeps the last ' + B.LINE + ' saves; a store that holds nothing is [0, 0]');
}
// 2. the last one to leave has the entry, whatever its number: another tab may have left one with a higher number, which says nothing about this one
{
  const ls = fakeLs();
  one(B, ls, G, 0, 5, u(5)); one(B, ls, G, 0, 6, u(6));
  check(B.take(ls, G, 0).counter === 6, 'a newer save replaces the entry');
  one(B, ls, G, 0, 4, u(4));
  check(B.take(ls, G, 0).counter === 4, 'the entry of another tab with a higher number does not keep this page\'s own save out');
  const t0 = ls.getItem(B.key(G, 0)); let sets = 0; const set = ls.setItem; ls.setItem = (k, v) => { sets++; set(k, v); };
  check(one(B, ls, G, 0, 4, u(4), [[3, 3]]) && sets === 0 && ls.getItem(B.key(G, 0)) === t0, 'the same save is not written twice (the page leaves twice: hidden, then closed)');
  check(one(B, ls, G, 0, 4, u(9)) && B.take(ls, G, 0).bytes[0] === 9, 'the same number with other bytes is another save: it is written');
  const keeps = load(['if (m && +m[1] === p.counter && +m[2] === p.bytes.length && +m[3] === crc) {', 'if (m && +m[1] >= p.counter) {']);
  const l2 = fakeLs(); one(keeps, l2, G, 0, 6, u(6)); one(keeps, l2, G, 0, 4, u(4));
  control(keeps.take(l2, G, 0).counter === 6, 'a rule that keeps the higher number leaves this page\'s save out');
}
// 3. limit of size; a refused or full localStorage never throws and never removes anything else
{
  const ls = fakeLs();
  ls.setItem('p:other', 'x'.repeat(100));
  check(one(B, ls, G, 0, 1, new Uint8Array(B.MAX_BYTES)), 'a save of exactly the limit (' + B.MAX_BYTES + ' bytes) is put');
  check(!one(B, ls, H, 1, 1, new Uint8Array(B.MAX_BYTES + 1)) && ls.getItem(B.key(H, 1)) === null, 'a larger one is left to IndexedDB (nothing written)');
  check(B.MAX_BYTES === 131072 && B.MAX_CHARS * 8 <= 5.3 * 1024 * 1024, 'one entry may hold the largest big save (131072 bytes) and all entries of the page an eighth of the room (' + B.MAX_CHARS + ' characters)');
  const full = fakeLs({ throws: true });
  full.m.set('p:other', 'keep'); full.m.set(B.key(H, 2), B.encode(3, u(3), EMPTY));
  let r = null, threw = false;
  try { r = one(B, full, G, 2, 9, u(9)); } catch (e) { threw = true; }
  check(!threw && r === false, 'a full localStorage (the write throws): false, and nothing is thrown');
  check(full.m.get('p:other') === 'keep' && B.take(full, H, 2).counter === 3 && full.m.size === 2, 'nothing else was removed: the other key and the other game\'s entry are as they were');
  const nothrow = load(['    } catch (e) { ok = false; }', '    } finally { }']);
  let t2 = false; try { one(nothrow, fakeLs({ throws: true }), G, 0, 1, u(1)); } catch (e) { t2 = true; }
  control(t2, 'without the guard a full localStorage throws into the leaving page');
  check(!one(B, null, G, 0, 1, u(1)) && B.take(null, G, 0) === null, 'no localStorage: nothing happens, nothing throws');
  B.drop(null, G, 0, 1); B.dropGame(null, G);
  check(!one(B, ls, G, 16, 1, u(1)) && !one(B, ls, G, -1, 1, u(1)) && !one(B, ls, G, 0, 0, u(1)) && !B.putAll(ls, PB, G, [{ slot: 0, counter: 1, bytes: u(1) }]), 'a slot or a number that cannot be, or no line, is refused');
  // the whole page
  const many = fakeLs();
  let put = 0, refused = 0;
  for (let g = 0; g < 8; g++) for (let s = 0; s < 4; s++) { if (one(B, many, 'p:blob:g' + g + '_' + s + ':', s, 1, new Uint8Array(B.MAX_BYTES))) put++; else refused++; }
  let chars = 0; for (const [k, v] of many.m) if (/:ls:\d+$/.test(k)) chars += v.length;
  check(put === 3 && refused === 29 && chars <= B.MAX_CHARS, 'all entries of the page together stay under ' + B.MAX_CHARS + ' characters (' + put + ' put, ' + refused + ' refused, ' + chars + ' characters)');
  const nolimit = load(['if (chars > MAX_CHARS) ok = false;', '']);
  const m2 = fakeLs(); let c2 = 0; for (let g = 0; g < 8; g++) one(nolimit, m2, 'p:blob:g' + g + ':', 0, 1, new Uint8Array(B.MAX_BYTES)); for (const [, v] of m2.m) c2 += v.length;
  control(c2 > B.MAX_CHARS, 'without the limit of the page the entries crowd it (' + c2 + ' characters)');
}
// 3b. the slots of one leave: all or none
{
  const two = (b, ls) => b.putAll(ls, PB, G, [part(4, 21, u(1, 1)), part(5, 31, new Uint8Array(3000))]);
  const ok = fakeLs(); check(two(B, ok) && B.take(ok, G, 4) && B.take(ok, G, 5), 'two slots that fit are both there');
  const tight = fakeLs({ room: 2500 }); tight.setItem(B.key(G, 7), B.encode(3, u(3), EMPTY)); tight.setItem('p:draft', 'text');
  check(!two(B, tight) && B.take(tight, G, 4) === null && B.take(tight, G, 5) === null, 'the second does not fit: the first does not stay either');
  check(B.take(tight, G, 7) === null && tight.getItem('p:draft') === 'text', 'nor an older entry of the game beside them; other keys stay');
  const half = load(['if (!ok) dropGame(ls, base);', '']);
  const t2 = fakeLs({ room: 2500 }); two(half, t2);
  control(half.take(t2, G, 4) !== null && half.take(t2, G, 5) === null, 'without the rule one slot of the moment is there and the other is not');
  check(!B.putAll(ok, PB, G, []) && B.take(ok, G, 4) !== null, 'a leave with nothing to keep changes nothing');
}
// 3c. any other key goes first
{
  const ls = fakeLs({ room: 9000 });
  one(B, ls, G, 0, 2, new Uint8Array(3000)); one(B, ls, H, 1, 2, new Uint8Array(1000)); ls.setItem('p:saves:g', '[1]'); ls.setItem('q:blob:g:ls:0', 'of another page');
  check(B.dropAll(ls, 'p:blob:') === 2 && ls.m.size === 2 && ls.getItem('p:saves:g') === '[1]' && ls.getItem('q:blob:g:ls:0') !== null, 'dropAll takes out every entry of the page, of every game, and no other key');
  check(B.dropAll(ls, 'p:blob:') === 0, 'and says when there was none');
}
// 4. a damaged entry is dropped
{
  const good = B.encode(4, u(1, 2, 3, 4), [[3, 7]]);
  const change = (o) => JSON.stringify(Object.assign(JSON.parse(good), o));
  const cases = {
    'a wrong checksum': good.replace('"k":' + B.crc32(u(1, 2, 3, 4)), '"k":1'),
    'bytes changed': change({ b: Buffer.from([1, 2, 3, 5]).toString('base64') }),
    'a wrong length': change({ n: 3 }),
    'cut off': good.slice(0, good.length - 7),
    'not JSON': 'garbage',
    'another version': change({ v: 2 }),
    'a number that is none': change({ c: -1 }),
    'a text instead of bytes': change({ b: 5 }),
    'bytes that are not base64': change({ b: '!!!' }),
    'too many bytes': JSON.stringify({ v: 1, c: 1, n: B.MAX_BYTES + 1, k: 0, p: EMPTY, b: '' }),
    'no line': change({ p: undefined }),
    'an empty line': change({ p: [] }),
    'a line that is none': change({ p: [[1]] }),
    'a line of text': change({ p: [['3', 7]] }),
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
  const mk = (c) => { const ls = fakeLs(); one(B, ls, G, 0, c, u(c)); return ls; };
  let ls = mk(5); B.drop(ls, G, 0, 5); check(ls.getItem(B.key(G, 0)) === null, 'the write of the same number was answered: the entry goes');
  ls = mk(5); B.drop(ls, G, 0, 6); check(ls.getItem(B.key(G, 0)) === null, 'the write of a newer number: the entry goes');
  ls = mk(5); B.drop(ls, G, 0, 4); check(B.take(ls, G, 0).counter === 5, 'the write of an older number: the entry stays (a newer save is not answered yet)');
  ls = mk(5); B.drop(ls, G, 0); check(ls.getItem(B.key(G, 0)) === null, 'no number given (a delete of a damaged slot, an import): the entry goes');
  ls = mk(5); one(B, ls, G, 1, 2, u(2)); one(B, ls, H, 0, 2, u(2)); B.dropGame(ls, G);
  check(ls.getItem(B.key(G, 0)) === null && ls.getItem(B.key(G, 1)) === null && B.take(ls, H, 0) !== null, 'dropGame clears every slot of the game and no other game');
  const old = load(['if (!m || +m[1] <= counter) remove(ls, base, slot);', 'remove(ls, base, slot);']);
  ls = mk(5); old.drop(ls, G, 0, 4);
  control(ls.getItem(B.key(G, 0)) === null, 'without the number check an old answer takes a newer entry away');
}
// 6. the next start: what is done with an entry, given the best copy of the store
{
  const A4 = u(40), A5 = u(50), line = [[3, 1], [4, B.crc32(A4)]];
  const e = { counter: 5, crc: B.crc32(A5), line, bytes: A5 };
  check(B.decide(e, sto(4, A4)) === 'use', 'the store holds the save this one follows: use');
  check(B.decide(e, { counter: 3, crc: 1 }) === 'use', 'the store holds an older one of the same line (the write between was dropped, too): use');
  check(B.decide(e, sto(5, A5)) === 'drop', 'the store has this very save: drop');
  check(B.decide(e, sto(4, u(41))) === 'other', 'the store holds the same number with other bytes (another tab, an older page): other');
  check(B.decide(e, sto(1, u(9))) === 'other', 'the store holds a low number this entry does not know (an import counts from 1): other');
  check(B.decide(e, sto(5, u(51))) === 'other' && B.decide(e, sto(9, u(9))) === 'other', 'the same or a higher number of something else: other');
  check(B.decide(e, null) === 'other', 'the store holds nothing and did before (the site was cleared, an import without this slot): other');
  check(B.decide({ counter: 1, crc: 2, line: EMPTY, bytes: A5 }, null) === 'use', 'the store never held anything: use');
  check(B.decide(null, sto(3, A4)) === 'none', 'no entry: nothing');
  check(B.decide({ counter: 3, crc: 9, line: [[4, B.crc32(A4)]], bytes: A5 }, sto(4, A4)) === 'other', 'an entry below the store is never used, whatever its line says');
  const byNumber = load(["return c < entry.counter && entry.line.some(function (x) { return x[0] === c && x[1] === k; }) ? 'use' : 'other';", "return c < entry.counter ? 'use' : 'other';"]);
  control(byNumber.decide(e, sto(1, u(9))) === 'use' && byNumber.decide(e, sto(4, u(41))) === 'use', 'with the number alone an old entry overtakes an import and the save of another tab');
  const noNumber = load(['return c < entry.counter && entry.line', 'return entry.line']);
  control(noNumber.decide({ counter: 3, crc: 9, line: [[4, B.crc32(A4)]], bytes: A5 }, sto(4, A4)) === 'use', 'without the number an older save could be taken over a newer one');
}
// 7. the files are in place
{
  const html = fs.readFileSync(path.join(REPO, 'web', 'console', 'index.html'), 'utf8');
  check(/<script src="blob_leave\.js"><\/script>/.test(html), 'index.html loads blob_leave.js');
  check(html.indexOf('blob_leave.js') < html.indexOf('"app.js') || html.indexOf('blob_leave.js') < html.indexOf('app.js'), 'before app.js');
}
if (failures) { console.log('blob_leave_test: FAIL (' + failures + ')'); process.exit(1); }
console.log('blob_leave_test: PASS');
