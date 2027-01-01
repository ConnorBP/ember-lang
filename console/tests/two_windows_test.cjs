#!/usr/bin/env node
// two_windows_test.cjs <REPO>
// web/console/two_windows.js: one cart open in several windows, and nothing that was typed in any of them may be lost. The browser's storage is
// modelled as it was measured in two real tabs: each window has its own view of it, a write reaches the others later, two writes in the same
// moment do not see each other, and each window hears of the other's write by a storage event. Windows type, write, listen, sleep, are
// reloaded and are killed at any write, in random order. What is typed is a word of its own each time, so that it can be looked for afterwards: it must stand
// in the cart or in a project that was put aside. Controls: the page as it was before, a window that does not listen, one without records.
'use strict';
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const CartStore = require(path.join(REPO, 'web', 'console', 'cart_store.js'));
const TwoWindows = require(path.join(REPO, 'web', 'console', 'two_windows.js'));

let failures = 0;
function eq(a, b, what) { const x = JSON.stringify(a), y = JSON.stringify(b); if (x !== y) throw new Error(what + ': got ' + x + ', want ' + y); }
function assert(c, what) { if (!c) throw new Error(what); }
function section(name, fn) { try { const t = fn(); console.log('ok ' + name + (t ? ' (' + t + ')' : '')); } catch (e) { failures++; console.log('FAIL ' + name + ': ' + String((e && e.message) || e).slice(0, 900)); } }
function rng(seed) { let s = seed >>> 0 || 1; return (n) => { s = (Math.imul(s, 1664525) + 1013904223) >>> 0; return Math.floor((s / 4294967296) * n); }; }

const NS = 'ns:', ENTRY = 'main.ember', ID = 'hello', ORIG = 'fn orig() {}\n';
class Killed extends Error {}

// ---- the browser: one storage, and each window's own view of it ----
function browser(limit) {
  const B = { data: new Map(), windows: [], limit: limit || Infinity };
  B.size = () => { let n = 0; B.data.forEach((v, k) => { n += k.length + v.length; }); return n; };
  B.attach = () => {
    const w = { view: new Map(B.data), pending: new Map(), inbox: [], outbox: [], alive: true, asleep: false, killAt: -1, puts: 0 };
    w.step = () => { if (!w.alive) throw new Killed('dead'); if (w.killAt >= 0 && w.puts++ >= w.killAt) { w.alive = false; throw new Killed('killed'); } };
    w.room = (k, v) => { let n = 0; w.view.forEach((x, y) => { if (y !== k) n += y.length + x.length; }); return n + k.length + v.length <= B.limit; };
    w.put = (k, v) => {                                 // v null: removed
      w.step();
      if (v !== null && !w.room(k, v)) throw new Error('quota');
      if (v === null) { if (!w.view.has(k)) return; w.view.delete(k); } else w.view.set(k, v);
      w.pending.set(k, (w.pending.get(k) || 0) + 1); w.outbox.push([k, v]);
    };
    w.flush = () => {                                   // its writes reach the one storage, and the others' inboxes
      w.outbox.splice(0).forEach(([k, v]) => {
        if (v === null) B.data.delete(k); else B.data.set(k, v);
        B.windows.forEach((x) => x.inbox.push([k, v, x === w]));
      });
    };
    w.receive = (listen) => {                           // what the browser says: its own write is acknowledged, another's is seen unless one of its own is on the way
      w.inbox.splice(0).forEach(([k, v, own]) => {
        if (own) { w.pending.set(k, w.pending.get(k) - 1); return; }
        if (!w.pending.get(k)) { if (v === null) w.view.delete(k); else w.view.set(k, v); }
        listen(k, v);
      });
    };
    B.windows.push(w);
    return w;
  };
  return B;
}

// ---- a window of the page: what app.js does with two_windows.js, without the screen ----
function openWindow(B, opts) {
  opts = opts || {};
  const w = B.attach(), mem = new Map();
  const W = { w, told: [], kept: [], dirty: false, stale: false, held: new Set(), lost: false, old: !!opts.old, listed: true };
  const kv = {
    get: (k) => (W.held.has(k) ? mem.get(k) : w.view.has(k) ? w.view.get(k) : null),
    set: (k, v) => { try { w.put(k, v); W.held.delete(k); } catch (e) { if (e instanceof Killed) throw e; W.held.add(k); mem.set(k, v); } },
    del: (k) => { W.held.delete(k); w.put(k, null); },
    keys: (p) => Array.from(w.view.keys()).filter((k) => k.startsWith(p)),
    durable: (k) => !W.held.has(k)
  };
  const s = { order: [], texts: {}, active: ENTRY };
  W.s = s;
  const keyOf = (p) => (p === ENTRY ? NS + 'draft:' + ID : NS + 'fdraft:' + ID + ':' + p);
  const twins = TwoWindows.create({
    kv, ns: NS, on: () => !opts.old, me: opts.me,
    peek: (k) => (w.view.has(k) ? w.view.get(k) : null),
    note: (k, v) => { if (opts.noRecords) return; try { w.put(k, v); } catch (e) { if (e instanceof Killed) throw e; } },
    hooks: {
      mine: (whole) => { const unsaved = {}; s.order.forEach((p) => { if (whole || (p === s.active && W.dirty) || W.held.has(keyOf(p))) unsaved[p] = true; }); return { files: Object.assign({}, s.texts), order: s.order.slice(), unsaved }; },
      listed: () => W.listed, stuck: (id) => kv.get(NS + 'stuck:' + id),
      show: (plan) => {
        Object.keys(plan.texts).forEach((p) => { s.texts[p] = plan.texts[p]; }); plan.gone.forEach((p) => { delete s.texts[p]; });
        s.order = plan.order.slice(); if (s.order.indexOf(s.active) < 0) s.active = ENTRY;
      },
      again: () => W.whole(), tell: (what, x) => { W.told.push(what); if (x && x.key) W.kept.push(x.key); }
    }
  });
  W.twins = twins;
  const cs = W.cs = CartStore.create(opts.old ? kv : twins.kv, NS);
  twins.attach(cs);
  const man = () => ({ entry: ENTRY, files: s.order.slice(), tabs: [ENTRY], active: s.active, view: {} });
  W.load = () => {
    const r = cs.read(ID, ORIG);
    s.order = r.order.slice(); s.texts = Object.assign({}, r.files); s.active = r.active;
    if (!opts.old) twins.open(ID, ORIG);
  };
  W.whole = () => { s.order.forEach((p) => { if (p === ENTRY) cs.writeEntry(ID, s.texts[p], ORIG); else cs.writeFile(ID, p, s.texts[p], ORIG); }); cs.writeManifest(ID, man(), ORIG); };
  const put = (p) => { if (p === ENTRY) cs.writeEntry(ID, s.texts[p], ORIG); else cs.writeFile(ID, p, s.texts[p], ORIG); };
  W.persist = () => {
    const may = opts.old || opts.blind || twins.settle();
    if (W.dirty) {
      W.dirty = false;
      if (!may) { W.held.add(keyOf(s.active)); mem.set(keyOf(s.active), s.texts[s.active]); return false; }
      put(s.active);
      if (s.order.length > 1) cs.writeManifest(ID, man(), ORIG);
    }
    if (may) s.order.forEach((p) => { if (W.held.has(keyOf(p))) put(p); });
    return may;
  };
  W.type = (word, at) => { const t = s.texts[s.active]; let i = at % (t.length + 1); while (i > 0 && t.lastIndexOf('<', i - 1) > t.lastIndexOf('>', i - 1)) i--;   // never inside another word
    s.texts[s.active] = t.slice(0, i) + word + t.slice(i); W.dirty = true; };
  W.listen = () => w.receive((k, v) => { if (!opts.old && !opts.deaf && twins.event(k, v)) W.stale = true; });
  W.look = () => { if (W.stale && !W.dirty) { W.stale = false; twins.settle(); } };
  W.switchTo = (p) => { W.persist(); if (s.order.indexOf(p) >= 0) s.active = p; };
  W.addFile = (p, text) => { if (!W.persist() || s.order.indexOf(p) >= 0) return; s.order.push(p); s.texts[p] = text; cs.addFile(ID, p, text, man(), ORIG); s.active = p; };
  W.removeFile = (p) => { if (!W.persist() || p === ENTRY || s.order.indexOf(p) < 0) return ''; const t = s.texts[p]; if (s.active === p) s.active = ENTRY; s.order = s.order.filter((x) => x !== p); delete s.texts[p]; cs.removeFile(ID, p, man(), ORIG); return t; };
  W.close = () => { W.persist(); w.flush(); w.alive = false; B.windows = B.windows.filter((x) => x !== w); };
  W.load();
  return W;
}
function settleAll(B, list) {
  for (let i = 0; i < 6; i++) { list.forEach((W) => { if (W.w.alive) W.persist(); W.w.flush(); }); list.forEach((W) => { if (W.w.alive) { W.listen(); W.w.flush(); } }); list.forEach((W) => { if (W.w.alive) { W.listen(); W.look(); W.w.flush(); } }); }
}
// every text the storage holds: the cart's files and the projects put aside
function everywhere(B) { const out = []; B.data.forEach((v, k) => { if (!k.startsWith(NS + 'who:')) out.push(v); }); return out.join('\n'); }
const main = (B) => B.data.get(NS + 'draft:' + ID) || ORIG;
const copies = (B) => Array.from(B.data.keys()).filter((k) => k.startsWith(NS + 'prev:')).length;

// ---- the plain cases ----
section('what one window writes is shown in the other, nothing is put aside, nobody is told anything', () => {
  const B = browser(), a = openWindow(B), b = openWindow(B);
  a.type('<1>', 0); a.persist(); a.w.flush(); b.listen(); b.look();
  eq(b.s.texts[ENTRY], '<1>' + ORIG, 'the second window');
  b.type('<2>', 0); b.persist(); b.w.flush(); a.listen(); a.look();
  eq([a.s.texts[ENTRY], copies(B), a.told, b.told], ['<2><1>' + ORIG, 0, [], []], 'typed on top of it');
});
section('a text that came from the other window is written over here: a copy is put aside (one for a cart), and a word changed in it leaves none', () => {
  const B = browser(), a = openWindow(B), b = openWindow(B);
  a.type('<two hours of work>', 0); a.persist(); a.w.flush(); b.listen(); b.look();
  b.type('<1>', 3); b.persist(); eq([b.told, copies(B)], [[], 0], 'typed in it');
  b.w.flush(); a.listen(); a.look(); a.s.texts[ENTRY] = '<3>'; a.dirty = true; a.persist(); a.w.flush();
  eq([main(B), a.told, copies(B)], ['<3>', ['spare'], 1], 'written over');
  assert(/two hours/.test(everywhere(B)), 'the copy holds it');
  b.listen(); b.look(); b.s.texts[ENTRY] = '<5 another hour of work here>'; b.dirty = true; b.persist(); b.w.flush(); a.listen(); a.look(); a.s.texts[ENTRY] = '<6>'; a.dirty = true; a.persist(); a.w.flush();
  eq(copies(B), 1, 'the next copy takes its place'); assert(/another hour/.test(everywhere(B)), 'the newer one');
  const c = openWindow(B); c.s.texts[ENTRY] = '<4 alone>'; c.dirty = true; c.persist(); c.w.flush();
  eq([c.told, copies(B)], [[], 1], 'a page that only opened the cart later makes none');
});
section('typed in both before either heard of the other: one text stays, the other is put aside, each window is told once', () => {
  const B = browser(), a = openWindow(B), b = openWindow(B);
  a.type('<1>', 0); b.type('<2>', 0);
  a.persist(); a.w.flush(); b.listen(); b.look();
  b.persist(); b.w.flush(); a.listen(); a.look();
  eq([main(B), a.s.texts[ENTRY], copies(B), b.told, a.told], ['<2>' + ORIG, '<2>' + ORIG, 1, ['there'], ['here']], 'after');
  assert(everywhere(B).indexOf('<1>') >= 0, 'the other text is kept');
  eq(a.kept, b.kept, 'both point at the same copy');
});
section('two windows that write in the same moment: the text that lost is put aside', () => {
  for (const first of [0, 1]) {
    const B = browser(), a = openWindow(B), b = openWindow(B);
    a.type('<1>', 0); b.type('<2>', 0); a.persist(); b.persist();     // neither sees the other
    (first ? [b, a] : [a, b]).forEach((x) => x.w.flush());
    settleAll(B, [a, b]);
    eq([main(B), a.s.texts[ENTRY], b.s.texts[ENTRY]], first ? ['<1>' + ORIG, '<1>' + ORIG, '<1>' + ORIG] : ['<2>' + ORIG, '<2>' + ORIG, '<2>' + ORIG], 'one text');
    assert(/<1>/.test(everywhere(B)) && /<2>/.test(everywhere(B)), 'both are kept');
    eq(copies(B), 1, 'one copy');
  }
});
// both write in the same moment and the one whose text is written over ends there and then: only the other window can still save it
function loserEnds(opts) {
  const B = browser(), a = openWindow(B), b = openWindow(B, opts);
  a.type('<1>', 0); b.type('<2>', 0);
  a.persist(); b.persist(); a.w.flush(); b.w.flush();
  a.w.alive = false; B.windows = B.windows.filter((x) => x !== a.w);
  settleAll(B, [b]);
  return /<1>/.test(everywhere(B)) && /<2>/.test(everywhere(B));
}
section('both put the same text aside in the same moment: one copy', () => {
  const B = browser(), a = openWindow(B), b = openWindow(B);
  a.type('<1>', 0); b.type('<2>', 0); a.persist(); b.persist(); a.w.flush(); b.w.flush();
  a.listen(); b.listen(); a.look(); a.w.flush(); b.w.flush(); settleAll(B, [a, b]);
  eq([copies(B), a.kept.length, a.kept], [1, 1, b.kept], 'one copy, and both point at it');
});
section('the same when the window that lost is closed or killed at that moment', () => { assert(loserEnds(), 'both are kept'); });
section('different files of one cart: each window\'s work stays in the cart, nothing is put aside', () => {
  const B = browser(), a = openWindow(B);
  a.addFile('util.ember', 'fn u() {}\n'); a.w.flush();
  const b = openWindow(B);
  a.switchTo('util.ember'); b.switchTo(ENTRY);
  a.type('<1>', 0); b.type('<2>', 0); a.persist(); b.persist(); a.w.flush(); b.w.flush();
  settleAll(B, [a, b]);
  eq([main(B), B.data.get(NS + 'fdraft:hello:util.ember'), copies(B), a.told, b.told], ['<2>' + ORIG, '<1>fn u() {}\n', 0, [], []], 'merged');
  eq([a.s.texts, a.s.order], [b.s.texts, b.s.order], 'both show it');
});
section('a file made there appears here, a file deleted there goes here, and one that was typed in here stays', () => {
  const B = browser(), a = openWindow(B), b = openWindow(B);
  a.addFile('one.ember', '<1>'); a.addFile('two.ember', '<2>'); a.w.flush(); b.listen(); b.look();
  eq(b.s.order, [ENTRY, 'one.ember', 'two.ember'], 'files');
  b.switchTo('two.ember'); b.type('<3>', 0);
  a.removeFile('one.ember'); a.removeFile('two.ember'); a.w.flush(); b.listen(); b.look(); b.persist(); b.w.flush(); a.listen(); a.look();
  eq([b.s.order, a.s.order, b.told], [[ENTRY, 'two.ember'], [ENTRY, 'two.ember'], ['back']], 'after');
  eq(a.s.texts['two.ember'], '<3><2>', 'the typed file is back in both');
});
section('a window that slept while the other worked on shows the other\'s text and says nothing', () => {
  const B = browser(), a = openWindow(B), b = openWindow(B);
  a.type('<1>', 0); a.persist(); a.w.flush(); b.listen(); b.look();
  for (let i = 2; i < 40; i++) { b.type('<' + i + '>', i * 7); b.persist(); b.w.flush(); }
  a.w.receive(() => {}); a.stale = true; a.look();        // it gets no event (the browser kept the page aside), only the storage is newer
  eq([a.s.texts[ENTRY], a.told, copies(B)], [b.s.texts[ENTRY], [], 0], 'silent');
});
section('a page from before this file writes over the text: this window keeps what it showed, once, and not each later write', () => {
  const B = browser(), a = openWindow(B), c = openWindow(B, { old: true });
  a.type('<1>', 0); a.persist(); a.w.flush();
  for (let i = 2; i < 12; i++) { c.type('<' + i + '>', 0); c.persist(); c.w.flush(); a.listen(); a.look(); a.w.flush(); }
  assert(/<1>/.test(everywhere(B)) && /<11>/.test(everywhere(B)), 'both are there');
  eq([copies(B), a.told], [1, ['here']], 'one copy, told once');
  a.type('<20>', 0); a.persist(); a.w.flush(); c.type('<21>', 0); c.persist(); c.w.flush(); a.listen(); a.look(); a.w.flush();
  assert(/<20>/.test(everywhere(B)) && /<21>/.test(everywhere(B)), 'the next time as well');
});
section('a full storage: the other window\'s text is not written over, this one\'s stays in its window, and both are stored when there is room again', () => {
  const B = browser(), a = openWindow(B), b = openWindow(B);
  const big = 'x'.repeat(4000);
  a.type('<1>' + big, 0); b.type('<2>' + big, 0);
  a.persist(); a.w.flush(); b.w.receive(() => {});
  B.limit = B.size() + 200;
  b.persist(); b.type('<3>', 0); b.persist(); b.w.flush();
  assert(main(B).indexOf('<1>') === 0, 'the other text stands');
  eq([b.told, b.s.texts[ENTRY].slice(0, 6), copies(B)], [['full'], '<3><2>', 0], 'told once, nothing lost here');
  B.limit = Infinity; b.persist(); b.w.flush();
  assert(main(B).indexOf('<3><2>') === 0 && /<1>/.test(everywhere(B)), 'stored when there is room');
});
section('a full storage: this window\'s text that another one wrote over without seeing it stays on screen', () => {
  const B = browser(), a = openWindow(B), c = openWindow(B, { old: true });
  a.type('<1>' + 'x'.repeat(4000), 0); a.persist(); a.w.flush();
  c.type('<2>', 0); c.persist(); c.w.flush(); B.limit = B.size() + 200;
  a.listen(); a.look();
  eq([a.s.texts[ENTRY].slice(0, 3), a.told], ['<1>', ['full']], 'kept on screen');
  B.limit = Infinity; a.type('<3>', 0); a.persist(); a.w.flush();
  assert(/<1>/.test(main(B)) && /<2>/.test(everywhere(B)), 'and stored later');
});
section('a cart deleted in the other window stays on screen, is not stored again by looking at it, and comes back whole when it is typed in', () => {
  const B = browser(), a = openWindow(B), b = openWindow(B);
  a.addFile('util.ember', '<1>'); a.w.flush(); b.listen(); b.look(); b.switchTo(ENTRY);
  Array.from(a.w.view.keys()).forEach((k) => a.w.put(k, null)); a.w.flush(); b.listed = false; b.listen(); b.look(); b.persist(); b.w.flush();
  eq([b.twins.gone(), b.told, b.s.order, B.data.size], ['deleted', ['deleted'], [ENTRY, 'util.ember'], 0], 'nothing written');
  b.type('<2>', 0); eq(b.twins.settle(true), true, 'may be stored'); b.whole(); b.listed = true; b.twins.open(ID, ORIG); b.w.flush();
  assert(/<1>/.test(everywhere(B)) && /<2>/.test(main(B)), 'the whole cart');
  eq(b.twins.gone(), '', 'known again');
});
section('a page that starts while this one compiles takes the draft for a hung one: this window, which runs, stores it again', () => {
  const B = browser(), a = openWindow(B);
  a.type('<1>', 0); a.persist(); a.w.flush();
  const b = openWindow(B); eq(b.cs.moveToStuck(ID, ORIG, () => true).moved, true, 'set aside'); b.load(); b.w.flush(); a.listen(); a.look(); a.w.flush(); b.listen(); b.look();
  eq([main(B), b.s.texts[ENTRY], a.told], ['<1>' + ORIG, '<1>' + ORIG, []], 'back');
});
section('an unreadable record, a record of a foreign shape and a record under odd names change nothing but the care taken', () => {
  for (const bad of ['{', '[]', '7', '{"main.ember":{"h":1}}', '{"__proto__":{"h":"-","by":"x","w":{},"k":{}},"main.ember":{"h":"x","by":"y","w":{"q":"z","w1":-4},"k":null}}']) {
    const B = browser(); B.data.set(NS + 'who:' + ID, bad); B.data.set(NS + 'draft:' + ID, '<1>');
    const a = openWindow(B), b = openWindow(B);
    a.type('<2>', 3); a.persist(); a.w.flush(); b.listen(); b.look(); b.type('<3>', 0); b.persist(); b.w.flush();
    eq(main(B), '<3><1><2>', 'typing goes on with ' + bad);
  }
});
section('a list of files that cannot be read and has no room to be set aside stays where it is, also when this window takes over what it finds', () => {
  const B = browser(), a = openWindow(B), bad = '{not json' + 'x'.repeat(3000);
  B.data.set(NS + 'files:' + ID, bad); B.data.set(NS + 'fdraft:' + ID + ':util.ember', 'fn u() {}\n'); B.limit = B.size() + 500;
  a.w.view = new Map(B.data); a.twins.settle(); a.cs.writeManifest(ID, { entry: ENTRY, files: a.s.order.slice(), tabs: [ENTRY], active: ENTRY, view: {} }, ORIG); a.w.flush();
  eq([a.s.order, B.data.get(NS + 'files:' + ID) === bad], [[ENTRY, 'util.ember'], true], 'the file is found, the list is left');
  B.limit = Infinity; a.w.view.set(NS + 'draft:' + ID, '<1>'); a.twins.settle(); a.w.flush();
  eq([B.data.get(NS + 'bad:files:' + ID) === bad, B.data.has(NS + 'files:' + ID), a.told], [true, false, ['badlist']], 'set aside when there is room');
});
section('keys of a shared link and of other things leave no record; a cart nobody typed in leaves none either', () => {
  const B = browser(), a = openWindow(B);
  a.twins.kv.set(NS + 'draft:#link', 'x'); a.twins.kv.set(NS + 'prefs', 'y'); a.twins.kv.del(NS + 'draft:hello'); a.persist(); a.w.flush();
  eq(Array.from(B.data.keys()).sort(), [NS + 'draft:#link', NS + 'prefs'], 'keys');
});

// ---- random windows ----
// Plays one random history; returns { lost: [words that stand nowhere], copies, told }. Words that somebody deleted on purpose do not count.
function play(seed, o) {
  const dice = rng(seed * 104729 + 7); Math.random = () => dice(1000003) / 1000003;   // the numbers the page draws by chance: the same history each time
  const r = rng(seed * 7919 + 13), B = browser(o.limit), words = new Set(), all = [];
  let n = 0;
  const open = (extra) => { const W = openWindow(B, Object.assign({}, o.window || {}, extra || {}, { me: 'w' + seed + '_' + all.length })); all.push(W); return W; };
  let live = []; for (let i = 0; i < (o.windows || 2); i++) live.push(open(o.oldOne && i === 1 ? { old: true } : null));
  // a window ends: what it wrote has reached the others before any of them ends as well (that takes a few milliseconds)
  const die = (W) => { B.windows = B.windows.filter((x) => x !== W.w); live = live.filter((x) => x !== W); live.forEach((x) => { if (!x.asleep) { x.w.killAt = -1; x.listen(); } }); };
  // what stood in the storage, and what a window wrote before it was killed, is looked for afterwards; a word that only ever was in a killed window is not
  const written = () => { const t = everywhere(B); words.forEach((w) => { if (!w.safe && t.indexOf(w.t) >= 0) w.safe = true; }); };
  const names = ['a.ember', 'b.ember'];
  const rounds = o.rounds || 60;
  for (let i = 0; i < rounds; i++) {
    const W = live[r(live.length)];
    const act = r(100);
    W.w.killAt = -1;
    if (W.asleep) { if (act < 12) { W.asleep = false; W.listen(); W.look(); } continue; }   // a page the browser froze runs nothing; it hears everything when it wakes
    W.w.killAt = o.kill && r(12) === 0 && live.length > 1 ? (W.w.puts = 0, r(6)) : -1;
    const before = o.kill ? everywhere(B) : '';
    try {
      if (act < 38) { const w = { t: '<' + String.fromCharCode(0x4e00 + (++n)) + '>', safe: false };   // one sign for each word: no two words together can look like a third
        words.add(w); W.type(w.t, r(1000)); }
      else if (act < 60) W.persist();
      else if (act < 74) W.w.flush();
      else if (act < 88) { W.listen(); W.look(); }
      else if (act < 91) { if (o.sleep) { W.persist(); W.w.flush(); W.asleep = true; } }
      else if (act < 94 && o.files) W.addFile(names[r(2)], '// made\n');
      else if (act < 95 && o.files) { const gone = W.removeFile(names[r(2)]); words.forEach((w) => { if (gone.indexOf(w.t) >= 0) words.delete(w); }); }   // deleted on purpose
      else if (act < 98 && o.files) W.switchTo([ENTRY].concat(names)[r(3)]);
      else if (act < 100 && o.reload && !W.old) { W.listen(); W.close(); die(W); written(); live.push(open()); }
    } catch (e) {
      if (!(e instanceof Killed)) throw e;
      // one case is beyond help: another window wrote over this text a moment ago without having seen it, and this one is killed in the few
      // milliseconds in which it puts it back. Such words are not counted; whatever stood in the storage when the killed step began is
      words.forEach((w) => { if (w.safe && before.indexOf(w.t) < 0) w.safe = false; });
      W.w.flush(); die(W); live.push(open());             // what it had written reaches the storage, and the user opens the page again
    }
    written();
  }
  live.forEach((W) => { W.w.killAt = -1; W.asleep = false; });
  settleAll(B, live); written();
  const end = everywhere(B) + (o.limit ? live.map((W) => JSON.stringify(W.s.texts)).join('') : ''), lost = [];   // with a full storage a text may have to stay in its window, where it is shown
  words.forEach((w) => { if ((w.safe || !o.kill) && end.indexOf(w.t) < 0) lost.push(w.t); });
  const shown = live.filter((W) => !W.old).map((W) => JSON.stringify(Object.keys(W.s.texts).sort().map((p) => [p, W.s.texts[p]])));
  return { lost, copies: copies(B), told: all.reduce((s, W) => s + W.told.length, 0), same: shown.every((t) => t === shown[0]), words: words.size };
}
function many(count, o) { const sum = { lost: 0,  games: 0, copies: 0, told: 0, apart: 0, words: 0, first: '' }; for (let s = 1; s <= count; s++) { const p = play(s, o); sum.words += p.words; if (p.lost.length) { sum.lost += p.lost.length; sum.games++; if (!sum.first) sum.first = 'seed ' + s + ' lost ' + p.lost.join(' '); } sum.copies += p.copies; sum.told += p.told; if (!p.same) sum.apart++; } return sum; }
const GAMES = [
  ['two windows, one file', { windows: 2 }],
  ['two windows that sleep and are reloaded', { windows: 2, sleep: true, reload: true }],
  ['three windows, several files', { windows: 3, files: true, sleep: true, reload: true }],
  ['two windows, killed at any write', { windows: 2, kill: true, reload: true, sleep: true }],
  ['three windows, several files, killed at any write', { windows: 3, kill: true, files: true, reload: true }]
];
GAMES.forEach(([name, o]) => section('random: ' + name, () => {
  const a = many(400, o), b = many(8, Object.assign({}, o, { rounds: 600 }));
  eq([a.lost, b.lost], [0, 0], 'lost words (' + (a.first || b.first) + ')');
  eq([a.apart, b.apart], [0, 0], 'histories after which the windows show different texts');
  return (a.words + b.words) + ' words typed, ' + (a.copies + b.copies) + ' projects put aside in 408 histories';
}));
section('random: two windows and a storage that is soon full: every word stands in the storage or still in its window', () => {
  const a = many(300, { windows: 2, files: true, limit: 900, rounds: 120 });
  eq(a.lost, 0, 'lost words (' + a.first + ')');
  return a.words + ' words typed, ' + a.apart + ' of 300 histories ended with different texts in the two windows';
});
section('random: one window alone, reloaded, several files: nothing is ever put aside or said', () => {
  const a = many(300, { windows: 1, files: true, reload: true, sleep: true });
  eq([a.lost, a.copies, a.told], [0, 0, 0], 'one window');
});

// ---- controls: the same histories with a part taken out must lose words ----
section('control: a window that writes without looking loses words', () => { const a = many(200, { windows: 2, window: { blind: true, deaf: true } }); assert(a.lost > 50, 'it lost only ' + a.lost); return a.lost + ' of ' + a.words + ' words lost'; });
section('control: a window that does not listen loses the other text when that window ends in the same moment', () => { assert(!loserEnds({ deaf: true }), 'nothing was lost'); });
section('control: without the records a window that slept puts copies aside that nobody needs', () => {
  const B = browser(), a = openWindow(B, { noRecords: true }), b = openWindow(B, { noRecords: true });
  a.type('<1>', 0); a.persist(); a.w.flush(); b.listen(); b.look(); b.type('<2>', 0); b.s.texts[ENTRY] = '<3>'; b.persist(); b.w.flush(); a.listen(); a.look();
  eq(a.told, ['here'], 'told for nothing');
});

console.log('two_windows_test: ' + (failures ? 'FAIL' : 'PASS'));
process.exit(failures ? 1 : 0);
