#!/usr/bin/env node
// my_carts_test.cjs <REPO>
// web/console/my_carts.js over an in-memory store: ids that pass the save file's rule, clashes, a registry that does not parse,
// carts found by their keys, the write order, rename, delete with the trash and put back, and a reload. Node only.
'use strict';
const path = require('path');
const fs = require('fs');
const REPO = path.resolve(process.argv[2] || '.');
const MyCarts = require(path.join(REPO, 'web', 'console', 'my_carts.js'));
const Store = require(path.join(REPO, 'web', 'console', 'cart_store.js'));

let failures = 0;
function eq(a, b, what) { const x = JSON.stringify(a), y = JSON.stringify(b); if (x !== y) throw new Error(what + ': got ' + x + ', want ' + y); }
function assert(c, what) { if (!c) throw new Error(what); }
function test(name, fn) { try { fn(); console.log('ok   ' + name); } catch (e) { failures++; console.log('FAIL ' + name + ': ' + String((e && e.message) || e).slice(0, 600)); } }

const NS = 'ns:';
function fresh(opts) {
  const m = new Map(), log = [];
  const kv = {
    get: (k) => (m.has(k) ? m.get(k) : null),
    set: (k, v) => { log.push(['set', k]); m.set(k, v); },
    del: (k) => { log.push(['del', k]); m.delete(k); },
    keys: (p) => Array.from(m.keys()).filter((k) => k.startsWith(p)),
    durable: (k) => !(opts && opts.refuse && opts.refuse(k))
  };
  return { m, kv, log, mc: MyCarts.create(kv, NS), store: Store.create(kv, NS) };
}
function addCart(f, title, from) {
  const id = f.mc.freeId(title, f.mc.list().carts.map((c) => c.id));
  f.store.writeEntry(id, 'fn ' + id + '() {}\n', '');
  f.store.addFile(id, 'b.ember', 'fn b() {}\n', { entry: 'main.ember', files: ['main.ember', 'b.ember'], tabs: ['main.ember'], active: 'main.ember', view: {} });
  f.kv.set(NS + 'saves:' + id, '[1,2]');
  assert(f.mc.add({ id, title, from: from || 'new', at: 5 }), 'registered');
  return id;
}

test('ids pass the save file rule and hold no colon or hash; clashes count up', () => {
  const f = fresh();
  const ids = [];
  for (const t of ['Wick', 'wick', 'WICK!', '', 'Z'.repeat(80), '!!!', 'caf' + String.fromCharCode(233)]) {
    const id = f.mc.freeId(t, ids); ids.push(id);
    assert(/^[a-z][a-z0-9_]{0,31}$/.test(id) && id.startsWith('my_'), 'id ' + id);
    assert(!/[:#]/.test(id), 'no colon or hash');
  }
  eq(ids.slice(0, 3), ['my_wick', 'my_wick_2', 'my_wick_3'], 'clashes');
  eq(new Set(ids).size, ids.length, 'all distinct');
  const long = [f.mc.freeId('a'.repeat(60), []), f.mc.freeId('a'.repeat(60), ['my_' + 'a'.repeat(29)])];
  assert(long[1].length <= 32 && long[1] !== long[0], 'a clash on a long slug still fits in 32');
});
test('no shipped cart name starts with my_', () => {
  for (const f of fs.readdirSync(path.join(REPO, 'console', 'carts'))) assert(!f.startsWith('my_'), f);
});
test('add, list and a reload give the same carts', () => {
  const f = fresh();
  const a = addCart(f, 'Wick', 'new'), b = addCart(f, 'Wick', 'copy');
  eq([a, b], ['my_wick', 'my_wick_2'], 'ids');
  const l = f.mc.list();
  eq(l.carts.map((c) => [c.id, c.title, c.from]), [['my_wick', 'Wick', 'new'], ['my_wick_2', 'Wick', 'copy']], 'list');
  eq(MyCarts.create(f.kv, NS).list().carts, l.carts, 'after a reload');
});
test('a registry that does not parse moves to bad: and its carts are found by their keys', () => {
  const f = fresh();
  const id = addCart(f, 'Keep me');
  f.m.set(NS + 'mycarts', '{not json');
  const l = f.mc.list();
  eq(l.movedBad, NS + 'bad:mycarts', 'moved');
  assert(f.m.get(NS + 'bad:mycarts') === '{not json' && !f.m.has(NS + 'mycarts'), 'the text is kept and the registry gone');
  eq(l.carts.map((c) => [c.id, c.title, !!c.recovered]), [[id, 'Recovered ' + id, true]], 'recovered');
  f.m.set(NS + 'mycarts', '{bad again');
  eq(f.mc.list().movedBad, NS + 'bad:mycarts.2', 'a second one does not overwrite the first');
});
test('hostile registry entries are dropped or cleaned', () => {
  const f = fresh();
  f.m.set(NS + 'mycarts', JSON.stringify({ v: 1, carts: [{ id: 'hello', title: 'x' }, { id: 'my_ok', title: ' <b>t</b> ', from: 'zzz', at: 'x' }, { id: 'my_ok', title: 'dup' }, { id: 'my_a:b', title: 'colon' }, null, 5] }));
  const l = f.mc.list().carts;
  eq(l.map((c) => [c.id, c.title, c.from, c.at]), [['my_ok', '<b>t</b>', 'import', 0]], 'only one clean entry');
});
test('the files are written before the entry, and the entry goes before the files', () => {
  const f = fresh();
  const id = f.mc.freeId('Order', []);
  f.store.writeEntry(id, 'x', '');
  f.mc.add({ id, title: 'Order', from: 'new', at: 1 });
  const setKeys = f.log.filter((e) => e[0] === 'set').map((e) => e[1]);
  assert(setKeys.indexOf(NS + 'draft:' + id) < setKeys.indexOf(NS + 'mycarts'), 'files first');
  f.log.length = 0;
  assert(f.mc.remove(id), 'removed');
  const order = f.log.map((e) => e.join(' '));
  assert(order.indexOf('set ' + NS + 'trash:my') < order.indexOf('set ' + NS + 'mycarts'), 'trash first');
  assert(order.indexOf('set ' + NS + 'mycarts') < order.indexOf('del ' + NS + 'draft:' + id), 'the entry before the files');
  // an interruption between the two steps leaves keys without an entry: the cart is listed as recovered, never lost
  const g = fresh();
  const gid = addCart(g, 'Cut');
  g.m.set(NS + 'mycarts', JSON.stringify({ v: 1, carts: [] }));
  eq(g.mc.list().carts.map((c) => c.id), [gid], 'found again');
});
test('a registry write that does not stick registers nothing', () => {
  const f = fresh({ refuse: (k) => k === NS + 'mycarts' });
  const id = f.mc.freeId('No room', []);
  f.store.writeEntry(id, 'x', '');
  assert(!f.mc.add({ id, title: 'x', from: 'new', at: 0 }), 'refused');
  assert(!f.m.has(NS + 'mycarts'), 'nothing left in the registry');
});
test('setFrom changes where a cart is from (Replace with foreign code)', () => {
  const f = fresh();
  const a = addCart(f, 'Alpha');
  assert(f.mc.setFrom(a, 'import'), 'changed');
  eq(f.mc.list().carts.map((c) => c.from), ['import'], 'now an import');
  assert(!f.mc.setFrom(a, 'bogus') && !f.mc.setFrom('my_nope', 'import'), 'an unknown origin or cart is refused');
  eq(f.mc.list().carts.map((c) => c.from), ['import'], 'unchanged');
});
test('rename keeps the id; delete, trash and put back', () => {
  const f = fresh();
  const a = addCart(f, 'Alpha'), b = addCart(f, 'Beta');
  f.m.set(NS + 'draft:hello', 'not mine');
  assert(f.mc.rename(a, '  Alpha two  '), 'renamed');
  eq(f.mc.list().carts.map((c) => [c.id, c.title]), [[a, 'Alpha two'], [b, 'Beta']], 'renamed, same id');
  const keysBefore = f.mc.keysOf(a).length;
  assert(keysBefore >= 4, 'draft, files, a file and saves: ' + keysBefore);
  assert(f.mc.remove(a), 'deleted');
  eq(f.mc.keysOf(a), [], 'its keys are gone');
  assert(f.m.has(NS + 'draft:' + b) && f.m.has(NS + 'draft:hello'), 'other carts untouched');
  eq(f.mc.trashed(), { id: a, title: 'Alpha two' }, 'in the trash');
  assert(f.mc.putBack(a), 'put back');
  eq(f.mc.keysOf(a).length, keysBefore, 'every key is back');
  eq(f.mc.list().carts.map((c) => c.id), [b, a], 'listed again');
  assert(f.mc.trashed() === null, 'the trash is empty');
  assert(!f.mc.putBack(a), 'nothing left to put back');
});
test('a new cart never takes the id the trash holds, so Put back still works', () => {
  const f = fresh();
  const a = addCart(f, 'Alpha');
  f.mc.remove(a);
  const again = addCart(f, 'Alpha');
  eq(again, a + '_2', 'the id of the trashed cart is not reused');
  assert(f.mc.putBack(a), 'put back works with a cart of the same name');
  eq(f.mc.list().carts.map((c) => c.id), [again, a], 'both are listed');
});
test('put back refuses when the id is taken now; another delete replaces the trash', () => {
  const f = fresh();
  const a = addCart(f, 'Alpha');
  f.mc.remove(a);
  f.m.set(NS + 'draft:' + a, 'x');
  assert(!f.mc.putBack(a), 'taken');
  f.m.delete(NS + 'draft:' + a);
  const b = addCart(f, 'Beta');
  f.mc.remove(b);
  eq(f.mc.trashed().id, b, 'only the last delete is kept');
  assert(!f.mc.putBack(a), 'the first cart cannot come back once the trash holds the second');
  eq(f.mc.trashed().id, b, 'and the trash still holds the second');
  eq(f.mc.keysOf(b), [], 'a refused put back restores nothing');
});
test('keys of my_a are not mistaken for my_ab', () => {
  const f = fresh();
  const a = addCart(f, 'a'), ab = addCart(f, 'ab');
  f.m.set(NS + 'prev:' + ab + ':cart.2', '{}');
  assert(f.mc.keysOf(a).every((k) => !k.includes('my_ab')), 'exact');
  f.mc.remove(a);
  assert(f.mc.keysOf(ab).length >= 4, 'the other cart is whole');
});

test('the record of who wrote a text goes and comes back with the cart, and is no cart by itself', () => {
  const f = fresh(), a = addCart(f, 'Alpha');
  f.m.set(NS + 'who:' + a, '{}'); f.m.set(NS + 'who:my_gone', '{}');
  eq(f.mc.list().carts.map((c) => c.id), [a], 'a record alone is not a recovered cart');
  f.mc.remove(a); assert(!f.m.has(NS + 'who:' + a), 'deleted with it');
  f.mc.putBack(a); eq(f.m.get(NS + 'who:' + a), '{}', 'put back with it');
});
test('has: in the list, not in it, no list, a list that cannot be read denies nothing', () => {
  const f = fresh(); assert(!f.mc.has('my_alpha'), 'no list');
  const a = addCart(f, 'Alpha'); eq([f.mc.has(a), f.mc.has('my_beta')], [true, false], 'a list');
  f.m.set(f.mc.registryKey, '{'); assert(f.mc.has(a) && f.mc.has('my_beta'), 'unreadable');
});

console.log(failures ? 'my_carts_test: FAIL (' + failures + ')' : 'my_carts_test: PASS');
process.exit(failures ? 1 : 0);
