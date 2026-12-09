#!/usr/bin/env node
// saves_logic_test.cjs <REPO>
// Pure save-file logic test (docs/planning/plan_RETRO_CONSOLE.md 4.B.14). It vm-loads web/console/saves.js alone into a
// context with { window: {} } (no document, so the file touches no DOM at load) and prints `saves_logic_test: PASS`
// or exits 1. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const args = process.argv.slice(2);
if (args.length < 1) { console.error('usage: saves_logic_test.cjs <REPO>'); process.exit(2); }
const REPO = path.resolve(args[0]);
const WEB = path.join(REPO, 'web', 'console');

let failures = 0, checks = 0;
function check(ok, what) { checks++; if (!ok) { failures++; console.log('FAIL ' + what); } }
function eq(a, b, what) {
  checks++;
  const x = JSON.stringify(a), y = JSON.stringify(b);
  if (x !== y) { failures++; console.log('FAIL ' + what + '\n  got      ' + String(x).slice(0, 400) + '\n  expected ' + String(y).slice(0, 400)); }
}
function section(name) { console.log('-- ' + name); }

const ctx = vm.createContext({ window: {} });
try { vm.runInContext(fs.readFileSync(path.join(WEB, 'saves.js'), 'utf8'), ctx, { filename: 'saves.js' }); }
catch (e) { console.log('FAIL loading saves.js: ' + (e && e.stack || e)); process.exit(1); }
const S = ctx.window.EP && ctx.window.EP.Saves;
check(!!S, 'EP.Saves is defined');
if (!S) process.exit(1);

const TOO_BIG = 'it is too big to be a save file (over 64 KB)';

section('load');
eq([S.FORMAT, S.VERSION, S.MAX_CHARS, S.MAX_SLOTS, S.MAX_CARTS], ['ember-pocket-saves', 1, 65536, 64, 64], 'constants');
eq(S.TOO_BIG, TOO_BIG, 'TOO_BIG');

section('clean');
eq(S.clean([1, 0, 0]), [1], 'trailing zeros');
eq(S.clean('x'), [], 'not an array');
eq(S.clean([1.7, 'a', null, -0, 3e9, 0]), [1, 0, 0, 0, -1294967296], 'a[i] | 0 semantics');
eq(S.clean(['5', true, [7], {}, 0]), [5, 1, 7], 'coercions');
eq(S.clean(new Array(70).fill(3)).length, 64, 'cut to 64');
check(S.isBlank([0, 0]), 'isBlank');
check(S.same([1, 0], [1]), 'same ignores trailing zeros');

section('build golden');
const g = S.build([{ id: 'last_ember', title: 'LAST EMBER', slots: [499, 0] }, { id: 'hello', title: 'HELLO', slots: [0] },
  { id: 'homefire', title: 'HOMEFIRE', slots: [5, -1] }], { saved: '2026-12-08T14:03:11.000Z' });
eq(g.text, '{\n  "format": "ember-pocket-saves",\n  "version": 1,\n  "saved": "2026-12-08T14:03:11.000Z",\n  "carts": [\n    { "id": "last_ember", "title": "LAST EMBER", "slots": [499] },\n    { "id": "homefire", "title": "HOMEFIRE", "slots": [5, -1] }\n  ]\n}\n', 'golden text');
eq(g.ids, ['last_ember', 'homefire'], 'golden ids');
check(/^[\x09\x0a\x20-\x7e]*$/.test(g.text), 'golden is ASCII');
check(g.text.indexOf('"from"') < 0 && g.text.indexOf('"change"') < 0, 'no from or change key');

section('build rules');
const kb = S.build([{ id: 'a', title: 'A', slots: [0] }, { id: 'b', title: 'B', slots: [1] }], { saved: 's' }, { keepBlank: true });
check(kb.text.indexOf('"id": "a", "title": "A", "slots": []') >= 0, 'keepBlank keeps blank carts');
check(S.build([{ id: 'a', title: 'A', slots: [0] }], { saved: 's' }).ids.length === 0, 'blank omitted');
const ch = S.build([{ id: 'a', title: 'A', slots: [1] }], { saved: 's', change: 'import' });
check(ch.text.indexOf('  "saved": "s",\n  "change": "import",\n') >= 0, 'change line follows saved');
eq(S.build([{ id: 'Bad', title: 'x', slots: [1] }, { id: 'a', title: 'A', slots: [1] }, { id: 'a', title: 'A2', slots: [2] }], {}).ids, ['a'], 'bad and duplicate ids skipped');
const odd = S.build([{ id: 'a', title: 'caf\u00e9' + 'x'.repeat(80), slots: [1] }], {});
check(odd.titles[0].indexOf('caf?x') === 0 && odd.titles[0].length === 64, 'non-ASCII title and 64 cut');
check(/"carts": \[\]/.test(S.build([], {}).text), 'empty list');

section('size');
const big = [];
for (let i = 0; i < 64; i++) big.push({ id: 'c' + i, title: 'C' + i, slots: new Array(64).fill(-2147483648) });
const bt = S.build(big, { saved: '2026-12-08T14:03:11.000Z' }).text;
check(bt.length < 65536, 'max file fits: ' + bt.length);
check(S.read(bt).ok, 'max file reads');

section('round-trip fuzz');
let seed = 12345;
function rnd() { seed = (Math.imul(seed, 1103515245) + 12345) >>> 0; return seed / 4294967296; }
const pool = [0, 1, -1, 2147483647, -2147483648];
for (let k = 0; k < 300; k++) {
  const n = 1 + Math.floor(rnd() * 5), list = [];
  for (let i = 0; i < n; i++) {
    const m = Math.floor(rnd() * 65), slots = [];
    for (let j = 0; j < m; j++) slots.push(rnd() < 0.5 ? pool[Math.floor(rnd() * pool.length)] : ((rnd() * 4294967296) | 0));
    list.push({ id: 'c' + i, title: 'C' + i, slots: slots });
  }
  const b = S.build(list, { saved: 'x' }), r = S.read(b.text);
  const want = list.map((c) => ({ id: c.id, slots: S.clean(c.slots) })).filter((c) => c.slots.length);
  if (!r.ok) { check(false, 'fuzz ' + k + ' reads: ' + r.error); continue; }
  eq(r.file.carts, want, 'fuzz ' + k + ' round trip');
  eq(S.build(list, { saved: 'x' }).text, b.text, 'fuzz ' + k + ' deterministic');
}

section('read rejects');
function V(extra) { return JSON.stringify(Object.assign({ format: 'ember-pocket-saves', version: 1, carts: [] }, extra)); }
function rej(text, err, what) { const r = S.read(text); check(!r.ok && r.file === null, what + ' rejected'); eq(r.error, err, what + ' error'); }
rej(5, 'it is not text', 'number');
rej('x'.repeat(65537), TOO_BIG, 'too long');
for (const t of ['', '{']) rej(t, 'it is not a save file (not valid JSON)', 'bad json ' + JSON.stringify(t));
for (const t of ['[]', 'null', JSON.stringify({ format: 'nope', version: 1, carts: [] })]) rej(t, 'it is not an Ember Pocket save file', 'shape ' + t);
const VE = 'its format version is missing or not a whole number';
rej(JSON.stringify({ format: 'ember-pocket-saves', carts: [] }), VE, 'version missing');
for (const v of ['0', '1.5', '"1"', '1e400']) rej('{"format":"ember-pocket-saves","version":' + v + ',"carts":[]}', VE, 'version ' + v);
rej(V({ version: 2 }), 'it was made by a newer Ember Pocket (save format 2); this page reads format 1', 'version 2');
rej(JSON.stringify({ format: 'ember-pocket-saves', version: 1 }), 'it has no list of carts', 'carts missing');
rej(V({ carts: {} }), 'it has no list of carts', 'carts object');
rej(V({ carts: new Array(65).fill(0).map((x, i) => ({ id: 'c' + i, slots: [] })) }), 'it lists more than 64 carts', '65 carts');
for (const e of [null, [], 5]) rej(V({ carts: [e] }), 'cart entry 1 is not an object', 'entry ' + JSON.stringify(e));
for (const id of ['Home', '__proto__', '1abc', 'a'.repeat(33), '']) rej(V({ carts: [{ id: id, slots: [] }] }), 'cart entry 1 has a bad cart id', 'id ' + id);
rej(V({ carts: [{ slots: [] }] }), 'cart entry 1 has a bad cart id', 'id missing');
rej(V({ carts: [{ id: 'a', slots: [] }, { id: 'a', slots: [] }] }), 'it lists a twice', 'duplicate id');
rej(V({ carts: [{ id: 'a', slots: 'x' }] }), 'a: its slots are not a list', 'slots not list');
rej(V({ carts: [{ id: 'a', slots: new Array(65).fill(0) }] }), 'a: more than 64 slots', '65 slots');
for (const v of ['1.5', '"1"', 'null', 'true', '2147483648', '-2147483649', '1e400'])
  rej('{"format":"ember-pocket-saves","version":1,"carts":[{"id":"a","slots":[0,' + v + ']}]}', 'a: slot 1 is not a 32-bit whole number', 'slot ' + v);
rej(V({ carts: [{ id: 'a', slots: [1] }, { id: 'b', slots: ['x'] }] }), 'b: slot 0 is not a 32-bit whole number', 'bad cart after good');

section('read accepts');
check(S.read('\ufeff' + V({})).ok, 'BOM');
const unk = S.read(V({ extra: 1, carts: [{ id: 'a', slots: [1], more: 2 }] }));
check(unk.ok && unk.file.carts.length === 1, 'unknown fields ignored');
const ab = S.read(V({ saved: 5, change: 7 }));
check(ab.ok && ab.file.saved === '' && ab.file.change === '', 'saved and change non-strings -> empty');
const ab0 = S.read(V({}));
check(ab0.ok && ab0.file.saved === '' && ab0.file.change === '', 'saved and change absent -> empty');
eq(S.read('{"format":"ember-pocket-saves","version":1,"carts":[{"id":"a","slots":[1e3,-0]}]}').file.carts, [{ id: 'a', slots: [1000] }], '1e3 and -0');
const pp = S.read('{"__proto__":{"polluted":1},"format":"ember-pocket-saves","version":1,"carts":[]}');
check(pp.ok, '__proto__ key accepted');
check(vm.runInContext('({}).polluted', ctx) === undefined, 'no prototype pollution');
check(S.read(V({ carts: new Array(64).fill(0).map((x, i) => ({ id: 'c' + i, slots: new Array(64).fill(1) })) })).ok, '64 carts of 64 slots');
check(S.read(V({ carts: [] })).ok, 'empty carts');

section('plan');
const shipped = [{ id: 'last_ember', title: 'LAST EMBER' }, { id: 'hello', title: 'HELLO' }, { id: 'homefire', title: 'HOMEFIRE' }];
const have = (id) => (id === 'homefire' ? [7] : []);
const pf = { carts: [{ id: 'homefire', slots: [8] }, { id: 'last_ember', slots: [499] }, { id: 'hello', slots: [] }, { id: 'mystery', slots: [1] }] };
const pl = S.plan(pf, shipped, have);
eq(pl.rows.map((r) => [r.id, r.replaces, r.clears]), [['last_ember', false, false], ['homefire', true, false]], 'rows in page order');
eq(pl.same, ['hello'], 'same');
eq(pl.unknown, ['mystery'], 'unknown');
eq(S.plan({ carts: [{ id: 'homefire', slots: [] }] }, shipped, have).rows.map((r) => r.clears), [true], 'clears');
eq(S.plan({ carts: [{ id: 'homefire', slots: [7] }] }, shipped, have).rows, [], 'identical gives no rows');
eq(S.plan({ carts: [{ id: 'homefire', slots: [7, 0] }] }, shipped, have).rows, [], 'trailing zero counts as same');

section('joinAnd, fileName, stamp');
eq([S.joinAnd([]), S.joinAnd(['A']), S.joinAnd(['A', 'B']), S.joinAnd(['A', 'B', 'C'])], ['', 'A', 'A and B', 'A, B and C'], 'joinAnd');
eq(S.fileName(new Date(2026, 11, 8, 4, 3)), 'ember-pocket-saves-2026-12-08-0403.json', 'fileName');
eq(S.stamp(new Date(2026, 11, 8, 4, 3).toISOString()), '2026-12-08 04:03', 'stamp');
eq([S.stamp('x'), S.stamp('2026-13-45T99:99'), S.stamp(5)], ['', '', ''], 'stamp rejects');

section('repo facts');
for (const f of fs.readdirSync(path.join(REPO, 'console', 'carts'))) {
  if (!/\.ember$/.test(f)) continue;
  check(S.ID_RE.test(f.replace(/\.ember$/, '')), 'cart id ' + f + ' matches ID_RE');
}
const html = fs.readFileSync(path.join(WEB, 'index.html'), 'utf8');
const sTag = '<script src="saves.js"></script>', aTag = '<script src="app.js"></script>';
check(html.split(sTag).length === 2, 'saves.js script tag appears once');
check(html.indexOf(sTag) >= 0 && html.indexOf(sTag) < html.indexOf(aTag), 'saves.js loads before app.js');
const fileTag = (html.match(/<input[^>]*id="savesFile"[^>]*>/) || [''])[0];
check(fileTag !== '' && fileTag.indexOf('accept=') < 0, 'savesFile has no accept attribute');

console.log('checks: ' + checks + ', failures: ' + failures);
if (failures) { console.log('saves_logic_test: FAIL'); process.exit(1); }
console.log('saves_logic_test: PASS');
