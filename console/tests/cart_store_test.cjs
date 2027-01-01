#!/usr/bin/env node
// cart_store_test.cjs <REPO>
// The storage invariants of web/console/cart_store.js against an in-memory store: a cart without a manifest is a one-file
// project that writes today's keys only, a stored file the manifest does not list is adopted (never dropped), a manifest that
// does not parse is moved to a bad: key (never deleted), an interrupted write leaves a file too many and never one too few, the
// hung-compile guard works on the bundle, and the project a Revert cart replaced lives beside the plain-text prev:<id>.
'use strict';
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const Store = require(path.join(REPO, 'web', 'console', 'cart_store.js'));
const Files = require(path.join(REPO, 'web', 'console', 'cart_files.js'));

let failures = 0;
function eq(a, b, what) { const x = JSON.stringify(a), y = JSON.stringify(b); if (x !== y) throw new Error(what + ': got ' + x + ', want ' + y); }
function assert(c, what) { if (!c) throw new Error(what); }
function section(name, fn) { try { fn(); console.log('ok ' + name); } catch (e) { failures++; console.log('FAIL ' + name + ': ' + String((e && e.message) || e).slice(0, 900)); } }

const NS = 'ns:';
function fresh() {
  const m = new Map(), writes = [];
  const kv = {
    get: (key) => (m.has(key) ? m.get(key) : null),
    set: (key, v) => { writes.push(['set', key]); m.set(key, v); },
    del: (key) => { writes.push(['del', key]); m.delete(key); },
    keys: (prefix) => Array.from(m.keys()).filter((x) => x.startsWith(prefix))
  };
  return { m, kv, writes, st: Store.create(kv, NS) };
}
const ORIG = 'fn orig() {}\n';
const MAIN = 'import "util.ember";\n@on_tick\nfn tick() {\n  helper();\n}\n';
const UTIL = 'fn helper() {\n}\n';
const mf = (files, extra) => Object.assign({ v: 1, entry: 'main.ember', files: ['main.ember'].concat(files), tabs: ['main.ember'], active: 'main.ember', view: {} }, extra || {});

section('a cart without a manifest is a one-file project; reading writes nothing', () => {
  const { st, writes, m } = fresh();
  const r = st.read('hello', ORIG);
  eq([r.order, r.files['main.ember'], r.hasDraft, r.hasManifest, r.tabs, r.active], [['main.ember'], ORIG, false, false, ['main.ember'], 'main.ember'], 'original');
  eq([writes.length, m.size], [0, 0], 'no writes');
  m.set(NS + 'draft:hello', 'fn mine() {}\n');
  const d = st.read('hello', ORIG);
  eq([d.files['main.ember'], d.hasDraft, d.hasManifest], ['fn mine() {}\n', true, false], 'draft:<id> is the entry');
  m.set(NS + 'draft:hello', '');
  eq(st.read('hello', ORIG).files['main.ember'], ORIG, 'an empty draft counts as none, as before');
});

section('writing a one-file project touches only draft:<id>, and none while it equals the original', () => {
  const { st, writes, m } = fresh();
  st.writeEntry('hello', 'fn mine() {}\n', ORIG);
  st.writeManifest('hello', mf([]));
  eq(Array.from(m.keys()), [NS + 'draft:hello'], 'keys');
  st.writeEntry('hello', ORIG, ORIG);
  eq(Array.from(m.keys()), [], 'back to nothing');
  assert(writes.every((w) => w[1] === NS + 'draft:hello' || w[1] === NS + 'files:hello'), 'no other key was touched');
});

section('a manifest round-trips: order, tabs, active tab, caret and scroll', () => {
  const { st, m } = fresh();
  st.addFile('c', 'util.ember', UTIL, mf(['util.ember'], { tabs: ['main.ember', 'util.ember'], active: 'util.ember', view: { 'util.ember': { sel: [3, 9], scroll: [0, 120] } } }));
  st.writeEntry('c', MAIN, ORIG);
  const r = st.read('c', ORIG);
  eq([r.order, r.tabs, r.active, r.view, r.recovered, r.missing, r.badKey], [['main.ember', 'util.ember'], ['main.ember', 'util.ember'], 'util.ember', { 'util.ember': { sel: [3, 9], scroll: [0, 120] } }, [], [], null], 'read');
  eq(r.files, { 'main.ember': MAIN, 'util.ember': UTIL }, 'texts');
  eq(Object.keys(JSON.parse(m.get(NS + 'files:c'))).sort(), ['active', 'entry', 'files', 'tabs', 'v', 'view'], 'manifest fields');
  eq(st.projectOf('c', r), { id: 'c', entry: 'main.ember', files: { 'main.ember': MAIN, 'util.ember': UTIL } }, 'projectOf');
});

section('a project back to one file drops the manifest key', () => {
  const { st, m } = fresh();
  st.addFile('c', 'util.ember', UTIL, mf(['util.ember']));
  st.removeFile('c', 'util.ember', mf([]));
  eq(Array.from(m.keys()), [], 'no keys');
});

section('orphans: a stored file the manifest does not list is adopted as recovered, and kept', () => {
  const { st, m } = fresh();
  m.set(NS + 'draft:c', MAIN);
  m.set(NS + 'fdraft:c:util.ember', UTIL);
  m.set(NS + 'fdraft:c:extra.ember', '// x\n');
  m.set(NS + 'fdraft:other:util.ember', 'another cart');
  const r = st.read('c', ORIG);
  eq([r.order, r.recovered, r.hasManifest, r.hasDraft], [['main.ember', 'extra.ember', 'util.ember'], ['extra.ember', 'util.ember'], false, true], 'adopted');
  eq(r.tabs, ['main.ember', 'extra.ember', 'util.ember'], 'recovered files get a tab');
  eq(r.files['extra.ember'], '// x\n', 'text');
  eq(m.get(NS + 'fdraft:c:util.ember'), UTIL, 'the key is untouched');
  eq(st.read('c', ORIG).recovered, ['extra.ember', 'util.ember'], 'adopting again is the same');
  st.writeManifest('c', mf(['extra.ember', 'util.ember']));
  eq(st.read('c', ORIG).recovered, [], 'once the manifest names them they are ordinary files');
});

section('orphans with a name the page cannot show are reported and kept, not adopted', () => {
  const { st, m } = fresh();
  m.set(NS + 'fdraft:c:Bad Name.ember', 'x');
  m.set(NS + 'fdraft:c:main.ember', 'shadow of the entry');
  const r = st.read('c', ORIG);
  eq([r.order, r.skipped.sort()], [['main.ember'], ['Bad Name.ember', 'main.ember']], 'skipped');
  eq([m.get(NS + 'fdraft:c:Bad Name.ember'), m.get(NS + 'fdraft:c:main.ember')], ['x', 'shadow of the entry'], 'kept');
  eq(r.files['main.ember'], ORIG, 'the entry is not the shadow');
});

section('a manifest that does not parse is moved to a bad: key, never deleted', () => {
  const good = JSON.stringify({ v: 1, entry: 'main.ember', files: ['main.ember', 'util.ember'], tabs: [], active: 'main.ember', view: {} });
  const bads = ['{not json', 'null', '[]', JSON.stringify({ v: 2, entry: 'main.ember', files: ['main.ember'] }),
    JSON.stringify({ v: 1, entry: 'main.ember', files: ['main.ember', '../x.ember'] }),
    JSON.stringify({ v: 1, entry: 'main.ember', files: ['util.ember'] }),
    JSON.stringify({ v: 1, entry: 'main.ember', files: ['main.ember', 'main.ember'] }),
    JSON.stringify({ v: 1, entry: 'start.ember', files: ['start.ember'] })];
  bads.forEach((raw) => {
    const { st, m } = fresh();
    m.set(NS + 'files:c', raw);
    m.set(NS + 'fdraft:c:util.ember', UTIL);
    const r = st.read('c', ORIG);
    eq([r.badKey, m.get(NS + 'bad:files:c'), m.has(NS + 'files:c')], [NS + 'bad:files:c', raw, false], 'moved: ' + raw);
    eq([r.order, r.recovered], [['main.ember', 'util.ember'], ['util.ember']], 'the files are still found: ' + raw);
  });
  const { st, m } = fresh();
  m.set(NS + 'files:c', good);
  eq(st.read('c', ORIG).badKey, null, 'a good manifest stays');
  m.set(NS + 'files:c', '{bad');
  m.set(NS + 'bad:files:c', 'an earlier bad one');
  const r = st.read('c', ORIG);
  eq([r.badKey, m.get(NS + 'bad:files:c'), m.get(NS + 'bad:files:c.2')], [NS + 'bad:files:c.2', 'an earlier bad one', '{bad'], 'an earlier bad manifest is not overwritten');
});

section('a manifest naming a file whose text is gone: reported, not invented', () => {
  const { st, m } = fresh();
  m.set(NS + 'files:c', JSON.stringify(mf(['util.ember', 'gone.ember'], { tabs: ['main.ember', 'gone.ember'], active: 'gone.ember' })));
  m.set(NS + 'fdraft:c:util.ember', UTIL);
  const r = st.read('c', ORIG);
  eq([r.order, r.missing, r.tabs, r.active], [['main.ember', 'util.ember'], ['gone.ember'], ['main.ember'], 'main.ember'], 'read');
});

section('a stored manifest with repeated tabs reads each once, fast', () => {
  const { st, m } = fresh();
  const repeats = ['main.ember', 'util.ember', 'util.ember', 'main.ember', 'util.ember', 7, 'nope.ember'].concat(Array(100000).fill('util.ember'));
  m.set(NS + 'files:c', JSON.stringify(mf(['util.ember'], { tabs: repeats })));
  m.set(NS + 'fdraft:c:util.ember', UTIL);
  const t0 = Date.now();
  const r = st.read('c', ORIG);
  eq(r.tabs, ['main.ember', 'util.ember'], 'each tab once, in order');
  assert(Date.now() - t0 < 200, 'under 200 ms');
});

section('a stored file name over 64 characters still loads', () => {
  const { st, m } = fresh();
  const long = 'a'.repeat(70) + '.ember';
  st.addFile('c', long, UTIL, mf([long], { tabs: ['main.ember', long] }));
  const r = st.read('c', ORIG);
  eq([r.order, r.tabs, r.skipped, r.badKey], [['main.ember', long], ['main.ember', long], [], null], 'a long stored name is kept');
});

section('a manifest may carry an empty file', () => {
  const { st } = fresh();
  st.addFile('c', 'empty.ember', '', mf(['empty.ember']));
  const r = st.read('c', ORIG);
  eq([r.order, r.files['empty.ember'], r.missing], [['main.ember', 'empty.ember'], '', []], 'empty text is text');
});

section('an interrupted create, delete or rename leaves a file too many, never one too few', () => {
  let t = fresh();
  t.m.set(NS + 'fdraft:c:new.ember', 'n');                       // create: text written, manifest not yet
  eq(t.st.read('c', ORIG).recovered, ['new.ember'], 'create');
  t = fresh();
  t.st.addFile('c', 'util.ember', UTIL, mf(['util.ember']));
  t.m.set(NS + 'files:c', JSON.stringify(mf([])));               // delete: manifest rewritten, text not yet removed
  eq(t.st.read('c', ORIG).recovered, ['util.ember'], 'delete comes back as recovered');
  t = fresh();
  t.st.addFile('c', 'a.ember', 'text of a', mf(['a.ember']));
  t.kv.set(NS + 'fdraft:c:b.ember', 'text of a');                // rename: new text written, manifest still names the old
  const r = t.st.read('c', ORIG);
  eq([r.order, r.recovered], [['main.ember', 'a.ember', 'b.ember'], ['b.ember']], 'rename');
  assert(t.writes.length > 0, 'sanity');
});

section('the write order of create, delete and rename', () => {
  const t = fresh();
  t.writes.length = 0;
  t.st.addFile('c', 'a.ember', 'x', mf(['a.ember']));
  eq(t.writes.map((w) => w[1].replace(NS, '')), ['fdraft:c:a.ember', 'files:c'], 'create: text, then manifest');
  t.writes.length = 0;
  t.st.stageFile('c', 'b.ember', 'x');
  t.st.renameFile('c', 'a.ember', 'b.ember', mf(['b.ember']));
  eq(t.writes.map((w) => w[0] + ' ' + w[1].replace(NS, '')), ['set fdraft:c:b.ember', 'set files:c', 'del fdraft:c:a.ember'], 'rename');
  t.writes.length = 0;
  t.st.removeFile('c', 'b.ember', mf(['b.ember']).files.length ? mf([]) : mf([]));
  eq(t.writes.map((w) => w[0] + ' ' + w[1].replace(NS, '')), ['del files:c', 'del fdraft:c:b.ember'], 'delete: manifest, then text');
});

const text = (files) => (b) => b === files;
section('the hung-compile guard works on the bundle, and moves the whole draft set', () => {
  const t = fresh();
  t.st.addFile('c', 'util.ember', UTIL, mf(['util.ember'], { tabs: ['main.ember', 'util.ember'], active: 'util.ember' }));
  t.st.writeEntry('c', MAIN, ORIG);
  const bundle = Files.bundleOf({ id: 'c', entry: 'main.ember', files: { 'main.ember': MAIN, 'util.ember': UTIL } }).text;
  assert(bundle.indexOf('// --- begin import: util.ember ---') === 0, 'the sent text has markers');
  eq(t.st.moveToStuck('c', ORIG, text(MAIN)), null, 'the entry text alone is not what was sent');
  eq(t.st.moveToStuck('c', ORIG, text(UTIL)), null, 'nor is another file');
  assert(t.m.has(NS + 'draft:c') && t.m.has(NS + 'files:c') && t.m.has(NS + 'fdraft:c:util.ember'), 'no match, nothing moved');
  const r = t.st.moveToStuck('c', ORIG, text(bundle));
  eq([r.text, r.replaced, r.extra], [MAIN, false, 1], 'moved');
  eq(Array.from(t.m.keys()).sort(), [NS + 'fstuck:c', NS + 'stuck:c'], 'only stuck keys remain');
  eq(t.st.stuckFiles('c'), { files: { 'util.ember': UTIL }, tabs: ['main.ember', 'util.ember'], active: 'util.ember' }, 'the other files are kept');
});

section('the guard rebuilds the project the way a cold load does: an entry equal to the original has no draft key', () => {
  const t = fresh();
  t.st.addFile('c', 'util.ember', UTIL, mf(['util.ember']));
  const bundle = Files.bundleOf({ id: 'c', entry: 'main.ember', files: { 'main.ember': 'import "util.ember";\n' + ORIG.slice(0, 0), 'util.ember': UTIL } }).text;
  eq(t.st.moveToStuck('c', 'import "util.ember";\n', text(bundle)).text, 'import "util.ember";\n', 'the original stands in for the absent draft');
});

section('the guard on a one-file cart: the draft bytes themselves; the original alone never matches', () => {
  const t = fresh();
  eq(t.st.moveToStuck('c', ORIG, text(ORIG)), null, 'no draft, nothing to set aside');
  t.m.set(NS + 'draft:c', 'import "x.ember";\nfn a() {}');
  eq(t.st.moveToStuck('c', ORIG, text('import "x.ember";\nfn a() {}')).text, 'import "x.ember";\nfn a() {}', 'a one-file draft is hashed as written, import line and all');
  eq(Array.from(t.m.keys()), [NS + 'stuck:c'], 'draft moved, no fstuck for one file');
});

section('the guard: an older stuck draft is reported as replaced, an identical one is not; a bundle with an import error never matches', () => {
  const t = fresh();
  t.m.set(NS + 'stuck:c', 'older');
  t.m.set(NS + 'draft:c', 'newer');
  eq(t.st.moveToStuck('c', ORIG, text('newer')).replaced, true, 'replaced');
  t.m.set(NS + 'draft:c', 'newer');
  eq(t.st.moveToStuck('c', ORIG, text('newer')).replaced, false, 'same text again');
  const u = fresh();
  u.st.addFile('c', 'util.ember', UTIL, mf(['util.ember']));
  u.m.set(NS + 'draft:c', 'import "nope.ember";\n');
  eq(u.st.moveToStuck('c', ORIG, () => true), null, 'a bundle that was never sent cannot have hung');
});

section('stuck:<id> stays the entry text; dropStuck removes both stuck keys', () => {
  const t = fresh();
  t.m.set(NS + 'stuck:c', 'x'); t.m.set(NS + 'fstuck:c', '{}');
  eq(t.st.stuckFiles('c'), null, 'an fstuck without files is nothing');
  t.st.dropStuck('c');
  eq(t.m.size, 0, 'dropped');
  t.m.set(NS + 'fstuck:c', '{bad');
  eq(t.st.stuckFiles('c'), null, 'unparsable fstuck is nothing, and is kept');
  assert(t.m.has(NS + 'fstuck:c'), 'kept');
});

section('the guard leaves keys the page cannot show, and fdraft:<id>:main.ember, where they are', () => {
  const t = fresh();
  t.st.addFile('c', 'util.ember', UTIL, mf(['util.ember']));
  t.st.writeEntry('c', MAIN, ORIG);
  t.m.set(NS + 'fdraft:c:Bad Name.ember', 'UNSHOWABLE 1');
  t.m.set(NS + 'fdraft:c:main.ember', 'UNSHOWABLE 2');
  const bundle = Files.bundleOf({ id: 'c', entry: 'main.ember', files: { 'main.ember': MAIN, 'util.ember': UTIL } }).text;
  assert(t.st.moveToStuck('c', ORIG, text(bundle)), 'moved');
  eq(Array.from(t.m.keys()).sort(), [NS + 'fdraft:c:Bad Name.ember', NS + 'fdraft:c:main.ember', NS + 'fstuck:c', NS + 'stuck:c'], 'only the shown files left their keys');
});

section('the guard hands back a manifest it moved aside, and never matches the original', () => {
  const t = fresh();
  t.m.set(NS + 'draft:c', 'newer');
  t.m.set(NS + 'fdraft:c:util.ember', UTIL);
  t.m.set(NS + 'files:c', '{oops');
  const r = t.st.moveToStuck('c', ORIG, () => true);
  assert(r && r.badKey === NS + 'bad:files:c' && t.m.get(NS + 'bad:files:c') === '{oops', 'the bad manifest is kept and reported');
  const u = fresh();
  u.st.addFile('c', 'extra.ember', UTIL, mf(['extra.ember']));
  eq(u.st.moveToStuck('c', ORIG, () => true), null, 'an entry equal to the original with an unimported file is the original bundle: not a stuck draft');
  assert(u.m.has(NS + 'fdraft:c:extra.ember'), 'nothing moved');
});

const kept = (st) => st.keptProjects('c').map((e) => [e.key.replace(NS, ''), e.files]);
const P1 = { 'main.ember': MAIN, 'util.ember': UTIL };
const P2 = { 'main.ember': ORIG, 'other.ember': 'fn other() {}\n' };
const P3 = { 'main.ember': MAIN, 'third.ember': 'fn third() {}\n' };

section('Revert cart twice: both projects stay recoverable, the plain original is never kept', () => {
  const t = fresh();
  t.m.set(NS + 'prev:c', 'plain text of an earlier restore');
  eq(t.st.keepProject('c', { 'main.ember': ORIG }, ORIG), 'plain', 'the plain original');
  eq(t.st.keepProject('c', P1, ORIG), 'kept', 'first');
  eq(t.st.keepProject('c', P2, ORIG), 'kept', 'second');
  eq(kept(t.st), [['prev:c:cart', P2], ['prev:c:cart.2', P1]], 'newest first, the older one moved, not overwritten');
  eq(t.st.keepProject('c', P1, ORIG), 'kept', 'the same project again');
  eq(kept(t.st).length, 2, 'is not kept twice');
  eq(t.st.keepProject('c', P3, ORIG), 'kept', 'third');
  eq(kept(t.st).map((e) => e[0]), ['prev:c:cart', 'prev:c:cart.3', 'prev:c:cart.2'], 'three, the older displaced one last');
  eq(t.m.get(NS + 'prev:c'), 'plain text of an earlier restore', 'the legacy backup is untouched');
});

section('a kept project tagged hung: an ordinary Revert cart keeps no tag, a held hung project and a stuck set-aside do, a swap keeps it only when told, and the tag is added to an untagged copy', () => {
  const t = fresh();
  t.st.keepProject('c', P1, ORIG);
  eq(t.st.keptProjects('c').map((e) => e.hung), [false], 'a Revert cart project is untagged');
  eq(t.st.keepProject('c', P1, ORIG, true), 'kept', 'the same files, now known to have hung');
  eq([t.st.keptProjects('c').length, t.st.keptProjects('c')[0].hung], [1, true], 'the one copy gains the tag');
  eq(t.st.keepProject('c', P1, ORIG), 'kept', 'kept again without the tag');
  eq(t.st.keptProjects('c')[0].hung, true, 'the tag stays');
  eq(t.st.keepProject('c', P2, ORIG, true), 'kept', 'another hung project');
  eq(t.st.keptProjects('c').map((e) => e.hung), [true, true], 'both tagged');
  t.st.swapKept('c', t.st.keptProjects('c')[0].key, P3, ORIG);
  eq(t.st.keptProjects('c').map((e) => e.hung), [false, true], 'a swap stores the replaced project untagged');
  t.st.swapKept('c', t.st.keptProjects('c')[0].key, P1, ORIG, undefined, true);
  eq(t.st.keptProjects('c').map((e) => e.hung), [true, true], 'a swap told the replaced project hung keeps the tag');
  t.st.swapKept('c', t.st.keptProjects('c')[0].key, P3, ORIG);
  eq(t.st.keptProjects('c').map((e) => e.hung), [false, true], 'and untagged again when it did not');
  t.m.set(NS + 'prev:c:cart.9', JSON.stringify({ v: 1, files: P1, hung: 'yes' }));
  eq(t.st.keptProjects('c').filter((e) => e.key.endsWith('.9'))[0].hung, false, 'only hung:true counts');
  const u = limited(1e9);
  u.st.keepProject('c', P1, ORIG);
  u.setQuota(u.disk.get(NS + 'prev:c:cart').length + 3);
  eq(u.st.keepProject('c', P1, ORIG, true), 'failed', 'a tag storage does not take is a failure');
  eq(u.st.keptProjects('c').map((e) => e.hung), [false], 'and the copy is as it was');
});

section('kept projects: a missing newest slot is reused, a swap replaces in place, unparsable ones are never overwritten', () => {
  const t = fresh();
  t.st.keepProject('c', P1, ORIG); t.st.keepProject('c', P2, ORIG);
  t.kv.del(NS + 'prev:c:cart');
  eq(kept(t.st), [['prev:c:cart.2', P1]], 'dropped the newest only; gaps are fine');
  eq(t.st.keepProject('c', P3, ORIG), 'kept', 'a new one takes the free newest slot');
  eq(kept(t.st).map((e) => e[0]), ['prev:c:cart', 'prev:c:cart.2'], 'the older stays');
  assert(t.st.swapKept('c', NS + 'prev:c:cart.2', P2, ORIG), 'swap');
  eq(kept(t.st), [['prev:c:cart', P3], ['prev:c:cart.2', P2]], 'swapped in place');
  assert(t.st.swapKept('c', NS + 'prev:c:cart.2', { 'main.ember': ORIG }, ORIG), 'swap with the plain original');
  eq(kept(t.st).length, 1, 'the plain original is not kept');
  const u = fresh();
  u.m.set(NS + 'prev:c:cart', '{bad');
  eq(u.st.keepProject('c', P1, ORIG), 'kept', 'kept beside it');
  eq(u.m.get(NS + 'prev:c:cart.2'), '{bad', 'the unparsable text moved to a free key');
  eq(kept(u.st), [['prev:c:cart', P1]], 'only parsable projects are offered');
  u.m.set(NS + 'prev:c:cart.5', JSON.stringify({ v: 1, files: { 'util.ember': 'no entry' } }));
  eq(kept(u.st).length, 1, 'a kept project needs its entry');
});

section('a project that storage did not take is not reported as kept, and the older one is not lost', () => {
  const t = fresh();
  t.st.keepProject('c', P1, ORIG);
  const stuckNewest = Store.create(Object.assign({}, t.kv, { durable: (key) => !key.endsWith('cart') }), NS);
  eq(stuckNewest.keepProject('c', P2, ORIG), 'failed', 'the write to the newest slot did not stick');
  assert(t.st.keptProjects('c').some((e) => JSON.stringify(e.files) === JSON.stringify(P1)), 'the older project was copied to a free key first');
  const u = fresh();
  u.st.keepProject('c', P1, ORIG);
  const full = Store.create(Object.assign({}, u.kv, { durable: () => false }), NS);
  eq(full.keepProject('c', P3, ORIG), 'failed', 'the move of the older one did not stick');
  eq(u.m.get(NS + 'prev:c:cart'), JSON.stringify({ v: 1, files: P1 }), 'the older project is still in its slot');
});

// a store shaped like the page's: a byte quota, and a write over it is kept in memory only (durable() says false)
function limited(quota) {
  const m = new Map(), mem = new Set();
  const disk = new Map();
  const kv = {
    get: (key) => (m.has(key) ? m.get(key) : null),
    set: (key, v) => {
      m.set(key, v);
      let n = key.length + v.length;
      disk.forEach((dv, dk) => { if (dk !== key) n += dk.length + dv.length; });
      if (n <= quota) { disk.set(key, v); mem.delete(key); } else mem.add(key);
    },
    del: (key) => { m.delete(key); disk.delete(key); mem.delete(key); },
    keys: (prefix) => Array.from(m.keys()).filter((x) => x.startsWith(prefix)),
    durable: (key) => !mem.has(key)
  };
  return { m, disk, kv, st: Store.create(kv, NS), setQuota: (q) => { quota = q; } };
}
const BIG = 'x'.repeat(2000);

section('the guard keeps every source key when storage does not take the stuck copy', () => {
  const t = limited(1e9);
  t.st.addFile('c', 'util.ember', BIG, mf(['util.ember']));
  t.st.writeEntry('c', MAIN, ORIG);
  const bundle = Files.bundleOf({ id: 'c', entry: 'main.ember', files: { 'main.ember': MAIN, 'util.ember': BIG } }).text;
  t.setQuota(3500);
  const r = t.st.moveToStuck('c', ORIG, text(bundle));
  eq([r.moved, r.notDurable], [false, true], 'refused');
  eq(Array.from(t.disk.keys()).sort(), [NS + 'draft:c', NS + 'fdraft:c:util.ember', NS + 'files:c'], 'the stored project is whole');
  eq(t.m.has(NS + 'stuck:c') || t.m.has(NS + 'fstuck:c'), false, 'no half-written stuck key is left');
  t.setQuota(1e9);
  eq(t.st.moveToStuck('c', ORIG, text(bundle)).moved, true, 'with room it moves');
});

section('the guard with a failed first write leaves an older stuck pair as it was', () => {
  const t = limited(1e9);
  t.st.addFile('c', 'util.ember', BIG, mf(['util.ember']));
  t.st.writeEntry('c', MAIN, ORIG);
  t.kv.set(NS + 'stuck:c', 'old stuck');
  const bundle = Files.bundleOf({ id: 'c', entry: 'main.ember', files: { 'main.ember': MAIN, 'util.ember': BIG } }).text;
  t.setQuota(3500);
  eq(t.st.moveToStuck('c', ORIG, text(bundle)).notDurable, true, 'refused');
  eq([t.kv.get(NS + 'stuck:c'), t.disk.get(NS + 'stuck:c')], ['old stuck', 'old stuck'], 'the old text is back, in memory and stored');
});

section('an older stuck project is kept as a project, not overwritten by a one-file hang', () => {
  const t = fresh();
  t.m.set(NS + 'stuck:c', MAIN);
  t.m.set(NS + 'fstuck:c', JSON.stringify({ v: 1, files: { 'util.ember': 'FIRST STUCK UTIL' }, tabs: [], active: 'main.ember' }));
  t.m.set(NS + 'draft:c', 'newer');
  const r = t.st.moveToStuck('c', ORIG, text('newer'));
  eq([r.moved, r.replaced], [true, true], 'moved, and reported as replacing');
  eq(t.m.has(NS + 'fstuck:c'), false, 'the new one-file stuck has no fstuck');
  eq(kept(t.st), [['prev:c:cart', { 'util.ember': 'FIRST STUCK UTIL', 'main.ember': MAIN }]], 'the older project is offered back');
  eq(t.st.keptProjects('c').map((e) => e.hung), [true], 'and is tagged as one that hung the compiler');
  const u = fresh();
  u.m.set(NS + 'stuck:c', MAIN);
  u.m.set(NS + 'fstuck:c', '{unparsable');
  u.m.set(NS + 'draft:c', 'newer');
  eq(u.st.moveToStuck('c', ORIG, text('newer')).moved, true, 'moved');
  eq(u.m.get(NS + 'bad:fstuck:c'), '{unparsable', 'an fstuck that does not parse is kept under a bad: key');
});

section('rename: the copy under the new name is staged and checked before the old one goes', () => {
  const t = limited(1e9);
  t.st.addFile('c', 'lib.ember', BIG, mf(['lib.ember']));
  t.setQuota(2200);
  eq(t.st.stageFile('c', 'util.ember', BIG), false, 'refused');
  eq([t.m.has(NS + 'fdraft:c:util.ember'), t.disk.has(NS + 'fdraft:c:lib.ember')], [false, true], 'no stuck new key, the old file stays');
  t.setQuota(1e9);
  eq(t.st.stageFile('c', 'util.ember', BIG), true, 'with room it stages');
});

section('restore: nothing goes until the kept key, the restored files and the entry are all durable; a rollback puts it back', () => {
  const t = limited(1e9);
  t.st.addFile('c', 'cur.ember', BIG, mf(['cur.ember']));
  t.st.writeEntry('c', MAIN, ORIG);
  const keptRaw = JSON.stringify({ v: 1, files: { 'main.ember': ORIG, 'big.ember': BIG + 'y' } });
  t.kv.set(NS + 'prev:c:cart', keptRaw);
  t.setQuota(5400);
  const j = t.st.journal();
  const cur = { 'main.ember': MAIN, 'cur.ember': BIG };
  const ok = t.st.swapKept('c', NS + 'prev:c:cart', cur, ORIG, j) && j.set(NS + 'fdraft:c:big.ember', BIG + 'y') && j.entry('c', 'restored', ORIG);
  eq(ok, false, 'a write did not stick');
  j.rollback();
  eq([t.kv.get(NS + 'prev:c:cart'), t.m.has(NS + 'fdraft:c:big.ember'), t.kv.get(NS + 'draft:c')], [keptRaw, false, MAIN], 'kept key, files and draft are as they were');
  eq(t.kv.durable(NS + 'prev:c:cart'), true, 'and the kept key is durable again');
});

section('draftsDurable: false while the entry draft or any file key is memory-only', () => {
  const t = limited(1e9);
  t.st.addFile('c', 'util.ember', BIG, mf(['util.ember']));
  t.st.writeEntry('c', MAIN, ORIG);
  eq(t.st.draftsDurable('c', ['main.ember', 'util.ember']), true, 'all stored');
  t.setQuota(10);
  t.st.writeFile('c', 'more.ember', BIG);
  eq(t.st.draftsDurable('c', ['main.ember', 'util.ember', 'more.ember']), false, 'a file did not stick');
  t.st.writeEntry('c', MAIN + '// more\n', ORIG);
  eq(t.st.draftsDurable('c', ['main.ember']), false, 'the entry draft did not stick');
});

section('the guard hands back a manifest it moved aside even when the marker does not match', () => {
  const t = fresh();
  t.m.set(NS + 'draft:c', 'newer');
  t.m.set(NS + 'files:c', '{oops');
  const r = t.st.moveToStuck('c', ORIG, () => false);
  eq([r.moved, r.badKey], [false, NS + 'bad:files:c'], 'reported');
  eq(t.m.get(NS + 'bad:files:c'), '{oops', 'kept');
});

section('read() over an unparsable manifest with no room: the manifest stays, nothing is written over it', () => {
  const t = limited(1e9);
  t.kv.set(NS + 'files:c', '{not json' + 'x'.repeat(300));
  t.kv.set(NS + 'fdraft:c:util.ember', UTIL);
  t.setQuota(t.disk.get(NS + 'files:c').length + NS.length * 3 + 'files:c'.length + 'fdraft:c:util.ember'.length + UTIL.length + 10);
  const raw = t.m.get(NS + 'files:c');
  const r = t.st.read('c', ORIG);
  eq([r.badHeld, r.badKey, t.m.get(NS + 'files:c') === raw, t.m.has(NS + 'bad:files:c')], [true, null, true, false], 'left where it is, no bad: key kept in memory');
  eq(r.recovered, ['util.ember'], 'the files are still found');
  t.st.writeManifest('c', mf(['util.ember']));
  eq(t.m.get(NS + 'files:c') === raw, true, 'writeManifest does not replace it');
  t.st.writeManifest('c', mf([]));
  eq(t.m.get(NS + 'files:c') === raw, true, 'nor delete it');
  t.m.set(NS + 'draft:c', 'newer');
  const g = t.st.moveToStuck('c', ORIG, () => true);
  eq([g.moved, g.badHeld, t.m.get(NS + 'files:c') === raw], [false, true, true], 'a stuck move with no room leaves it too');
  t.setQuota(1e9);
  const again = t.st.read('c', ORIG);
  eq([again.badHeld, again.badKey, t.m.get(NS + 'bad:files:c') === raw, t.m.has(NS + 'files:c')], [false, NS + 'bad:files:c', true, false], 'with room the next read moves it aside');
  t.st.writeManifest('c', mf(['util.ember']));
  assert(t.m.has(NS + 'files:c'), 'and the manifest can be written again');
});

section('the guard: the same files hanging again with other tabs is not a replacement', () => {
  const t = fresh();
  t.m.set(NS + 'stuck:c', 'newer');
  t.m.set(NS + 'fstuck:c', JSON.stringify({ v: 1, files: { 'util.ember': UTIL }, tabs: ['main.ember'], active: 'main.ember' }));
  t.st.addFile('c', 'util.ember', UTIL, mf(['util.ember'], { tabs: ['main.ember', 'util.ember'], active: 'util.ember' }));
  t.m.set(NS + 'draft:c', 'newer');
  const r = t.st.moveToStuck('c', ORIG, () => true);
  eq([r.moved, r.replaced, kept(t.st).length], [true, false, 0], 'not replaced, nothing set aside');
});

section('the guard: an older one-file stuck draft is set aside when replaced, and not when storage refuses', () => {
  const t = fresh();
  t.m.set(NS + 'stuck:c', 'OLDER ONE-FILE STUCK');
  t.m.set(NS + 'draft:c', 'newer');
  t.m.set(NS + 'fdraft:c:util.ember', UTIL);
  const r = t.st.moveToStuck('c', ORIG, () => true);
  eq([r.moved, r.replaced], [true, true], 'replaced');
  eq(kept(t.st), [['prev:c:cart', { 'main.ember': 'OLDER ONE-FILE STUCK' }]], 'the older text is offered back');
  eq(t.st.keptProjects('c').map((e) => e.hung), [true], 'tagged as hung');
  const u = limited(1e9);
  u.kv.set(NS + 'stuck:c', 'OLDER ONE-FILE STUCK');
  u.kv.set(NS + 'draft:c', 'newer');
  u.setQuota(u.disk.get(NS + 'stuck:c').length + NS.length * 2 + 'stuck:c'.length + 'draft:c'.length + 5 + 'newer'.length);
  const g = u.st.moveToStuck('c', ORIG, () => true);
  eq([g.moved, g.notDurable, u.m.get(NS + 'stuck:c'), u.m.get(NS + 'draft:c')], [false, true, 'OLDER ONE-FILE STUCK', 'newer'], 'refused, all as it was');
});

// ---- a cart whose original has several files (HOMEFIRE, LAST EMBER) ----
const OMAIN = '// game\nimport "a.ember";\nimport "b.ember";\n';
const OA = 'fn a() {\n}\n';
const OB = 'fn b() {\n}\n';
const SHIPPED = { 'main.ember': OMAIN, 'a.ember': OA, 'b.ember': OB };
const keysOf = (m) => Array.from(m.keys()).sort();

section('an original of several files: nothing stored opens as the original, and reading writes nothing', () => {
  const { st, writes, m } = fresh();
  const r = st.read('g', SHIPPED);
  eq([r.order, r.files, r.hasDraft, r.hasManifest, r.tabs, r.active, r.missing, r.recovered], [['main.ember', 'a.ember', 'b.ember'], SHIPPED, false, false, ['main.ember'], 'main.ember', [], []], 'the original');
  eq([writes.length, m.size], [0, 0], 'no writes');
  eq(Store.create(fresh().kv, NS).read('h', { 'main.ember': ORIG }).files, { 'main.ember': ORIG }, 'an original of one file given as files reads like its text');
});

section('an original of several files: an edit of one file stores that file only, and every file is there on reload', () => {
  const { st, m } = fresh();
  st.writeFile('g', 'a.ember', 'fn a() {\n  x();\n}\n', SHIPPED);
  eq(keysOf(m), [NS + 'fdraft:g:a.ember'], 'one key');
  const r = st.read('g', SHIPPED);
  eq([r.order, r.files['a.ember'], r.files['b.ember'], r.files['main.ember'] === OMAIN, r.hasDraft, r.missing], [['main.ember', 'a.ember', 'b.ember'], 'fn a() {\n  x();\n}\n', OB, true, true, []], 'edited a, original b and main, no file missing');
  st.writeFile('g', 'a.ember', OA, SHIPPED);
  eq(keysOf(m), [], 'a file back to its original is not stored');
});

section('an original of several files: the first draft of the entry writes the manifest, so it is never taken for an older one-file draft', () => {
  const { st, m } = fresh();
  st.writeEntry('g', OMAIN + '// mine\n', SHIPPED);
  eq(JSON.parse(m.get(NS + 'files:g')).files, ['main.ember', 'a.ember', 'b.ember'], 'the manifest names the files');
  const r = st.read('g', SHIPPED);
  eq([r.order, r.files['main.ember'], r.files['a.ember']], [['main.ember', 'a.ember', 'b.ember'], OMAIN + '// mine\n', OA], 'all three files, the entry edited');
  st.writeEntry('g', OMAIN + '// mine too\n', SHIPPED);
  eq(JSON.parse(m.get(NS + 'files:g')).files.length, 3, 'a second write leaves the manifest');
  st.writeEntry('g', OMAIN, SHIPPED);
  assert(!m.has(NS + 'draft:g'), 'the entry back to its original is not stored');
  eq(st.read('g', SHIPPED).order, ['main.ember', 'a.ember', 'b.ember'], 'still all three');
});

section('an original of several files: a one-file draft an older page kept (no manifest) opens as one file, and stays one file', () => {
  const { st, m } = fresh();
  const OLD = '// the whole cart as one file\nfn a() {\n}\nfn b() {\n}\n';
  m.set(NS + 'draft:g', OLD);
  const r = st.read('g', SHIPPED);
  eq([r.order, r.files, r.hasDraft, r.hasManifest], [['main.ember'], { 'main.ember': OLD }, true, false], 'one file, the draft');
  st.writeEntry('g', OLD + '// more\n', SHIPPED);
  assert(!m.has(NS + 'files:g'), 'an edit of the old draft writes no manifest, so it stays one file');
  eq(st.read('g', SHIPPED).order, ['main.ember'], 'still one file');
  st.writeManifest('g', mf([]), SHIPPED);
  eq(JSON.parse(m.get(NS + 'files:g')).files, ['main.ember'], 'a manifest of one file is kept when the original has several');
  eq(st.read('g', SHIPPED).order, ['main.ember'], 'and the project stays one file');
});

section('an original of several files: the manifest of the untouched original is not stored, one with another tab or any draft is', () => {
  const { st, m } = fresh();
  st.writeManifest('g', mf(['a.ember', 'b.ember']), SHIPPED);
  assert(!m.has(NS + 'files:g'), 'nothing stored for the original with one tab');
  st.writeManifest('g', mf(['a.ember', 'b.ember'], { tabs: ['main.ember', 'b.ember'], active: 'b.ember' }), SHIPPED);
  const r = st.read('g', SHIPPED);
  eq([r.tabs, r.active, r.order, r.hasDraft], [['main.ember', 'b.ember'], 'b.ember', ['main.ember', 'a.ember', 'b.ember'], false], 'the tabs come back, the project is still the original');
  st.writeFile('g', 'b.ember', 'fn b() {\n  y();\n}\n', SHIPPED);
  st.writeManifest('g', mf(['a.ember', 'b.ember']), SHIPPED);
  assert(m.has(NS + 'files:g'), 'a stored file keeps the manifest');
});

section('an original of several files: a deleted or renamed file stays deleted, and an added one is stored', () => {
  const { st } = fresh();
  st.removeFile('g', 'b.ember', mf(['a.ember']), SHIPPED);
  const r = st.read('g', SHIPPED);
  eq([r.order, r.hasDraft, r.missing], [['main.ember', 'a.ember'], true, []], 'b is gone and the project is not the original');
  st.addFile('g', 'c.ember', 'fn c() {\n}\n', mf(['a.ember', 'c.ember']), SHIPPED);
  eq(st.read('g', SHIPPED).files['c.ember'], 'fn c() {\n}\n', 'an added file is stored');
  assert(st.stageFile('g', 'a2.ember', OA), 'the copy under the new name is staged');
  st.renameFile('g', 'a.ember', 'a2.ember', mf(['a2.ember', 'c.ember']), SHIPPED);
  eq([st.read('g', SHIPPED).order, st.read('g', SHIPPED).files['a2.ember']], [['main.ember', 'a2.ember', 'c.ember'], OA], 'a renamed file keeps its text');
  const only = fresh();
  only.st.writeManifest('g', mf([]), SHIPPED);
  eq(only.st.read('g', SHIPPED).order, ['main.ember'], 'every part deleted: one file, not the original again');
});

section('an original of several files: the plain original is never kept, another project is, and the guard sees the changed files', () => {
  const { st, m } = fresh();
  eq(st.keepProject('g', SHIPPED, SHIPPED, false), 'plain', 'the original');
  eq(st.keepProject('g', Object.assign({}, SHIPPED, { 'a.ember': 'fn a() {\n  x();\n}\n' }), SHIPPED, false), 'kept', 'an edited copy');
  eq(st.keptProjects('g').length, 1, 'one kept');
  eq(st.keepProject('g', { 'main.ember': OMAIN }, SHIPPED, false), 'kept', 'a project of one file is not the original');
  assert(m.has(NS + 'prev:g:cart'), 'the kept key');
  const u = fresh();
  eq(u.st.moveToStuck('g', SHIPPED, () => true), null, 'the untouched original is never moved');
  u.st.writeFile('g', 'a.ember', 'fn a() {\n  hang();\n}\n', SHIPPED);
  u.st.writeManifest('g', mf(['a.ember', 'b.ember']), SHIPPED);
  const mv = u.st.moveToStuck('g', SHIPPED, () => true);
  eq([mv && mv.moved, mv && mv.extra], [true, 2], 'an edited part is moved to the stuck keys with the other files');
  eq(keysOf(u.m).filter((x) => x.indexOf('fdraft') >= 0 || x.indexOf('files:') >= 0), [], 'its sources are gone');
  eq(u.st.read('g', SHIPPED).files, SHIPPED, 'and the cart opens as the original again');
});

section('an original of several files: the entry draft and the guard use the entry of the original', () => {
  const { st, m } = fresh();
  const tx = st.journal();
  assert(tx.entry('g', OMAIN, SHIPPED), 'entry equal to the original');
  assert(!m.has(NS + 'draft:g'), 'no draft');
  assert(tx.entry('g', OMAIN + 'x\n', SHIPPED) && m.has(NS + 'draft:g'), 'a draft otherwise');
});

section('the text of another window is kept: once, the longer one in place of the shorter, and one knowingly replaced copy for a cart', () => {
  const { st, m } = fresh(), P = (t, u) => (u === undefined ? { 'main.ember': t } : { 'main.ember': t, 'util.ember': u });
  const kept = () => st.keptProjects('hello').map((e) => e.files['main.ember']);
  eq(st.keepOther('hello', P(ORIG), ORIG), { plain: true }, 'the original');
  const one = st.keepOther('hello', P('fn a() {}\n'), ORIG);
  eq([m.get(one.key), kept()], [one.raw, ['fn a() {}\n']], 'kept under the key it says');
  eq(st.keepOther('hello', P('fn a() {}\n'), ORIG).key, one.key, 'the same text again: no second copy');
  const more = st.keepOther('hello', P('fn a() { x(); }\n', UTIL), ORIG);
  eq([kept(), m.has(one.key)], [['fn a() { x(); }\n'], false], 'typed on: the longer one takes its place');
  eq(st.keepOther('hello', P('fn a() {}\n'), ORIG).key, more.key, 'a text the longer one holds is not kept twice');
  st.keepOther('hello', P('fn b() {}\n'), ORIG);
  eq(kept().sort(), ['fn a() { x(); }\n', 'fn b() {}\n'], 'another text is a copy of its own');
  st.keepOther('hello', P('fn c() {}\n'), ORIG, true); st.keepOther('hello', P('fn d() {}\n'), ORIG, true);
  eq(kept().filter((t) => /[cd]\(/.test(t)), ['fn d() {}\n'], 'one spare copy');
  const d = st.keepOther('hello', P('fn d() {}\n'), ORIG); st.keepOther('hello', P('fn e() {}\n'), ORIG, true);
  eq(m.get(d.key), d.raw, 'a text that had to be kept is never the spare copy that the next one replaces');
  eq(st.keepProject('hello', P('fn mine() {}\n'), ORIG, false), 'kept', 'Revert cart keeps its project beside them');
  eq(st.keepProject('hello', P('fn mine2() {}\n'), ORIG, false), 'kept', 'and the next one');
  assert(['fn mine() {}\n', 'fn mine2() {}\n', 'fn b() {}\n'].every((t) => kept().indexOf(t) >= 0), 'all are there');
});
section('the text of another window and a store without room: null, and nothing that was kept is gone', () => {
  const { st, m, kv } = fresh(), P = (t) => ({ 'main.ember': t });
  const first = st.keepOther('hello', P('fn a() {}\n'), ORIG);
  const size = () => Array.from(m).reduce((n, [k, v]) => n + k.length + v.length, 0), limit = size() + 20, lost = new Set();
  const put = kv.set; kv.durable = (k) => !lost.has(k);
  kv.set = (k, v) => { const was = m.get(k); put(k, v); if (size() > limit) { lost.add(k); if (was === undefined) m.delete(k); else m.set(k, was); } else lost.delete(k); };
  eq([st.keepOther('hello', P('fn zebra() { z(); }\n'), ORIG), m.get(first.key), m.size], [null, first.raw, 1], 'refused');
  const grown = st.keepOther('hello', P('fn a() { }\n'), ORIG);
  eq([grown && grown.key, m.get(first.key), m.size], [first.key, grown.raw, 1], 'the text it grew from makes room for it');
});

console.log('cart_store_test: ' + (failures ? 'FAIL' : 'PASS'));
process.exit(failures ? 1 : 0);
