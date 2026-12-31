#!/usr/bin/env node
// one_version_test.cjs [REPO]: web/console/one_version.js, the page older than the game it fetched. A shipped game that does not compile makes
// the page ask once for its own page (past every cache); another build reloads it once, after everything unsaved is safe, and never twice for the
// same pair of builds. Each rule is played, and then played again against a copy of the source with that rule cut out (the control): the
// control must fail, so that the test proves it looks at the rule.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const WEB = path.join(REPO, 'web', 'console');
const SRC = fs.readFileSync(path.join(WEB, 'one_version.js'), 'utf8');
let fails = 0, checks = 0;
function check(c, m) { checks++; console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) fails++; }

function load(src) { const m = { exports: {} }; vm.runInNewContext(src, { module: m, setTimeout, clearTimeout, Promise, Date, String, encodeURIComponent, Error }); return m.exports; }
function mutant(from, to) { if (!SRC.includes(from)) throw new Error('the control cannot be made: ' + from); return load(SRC.split(from).join(to)); }
const REAL = load(SRC);

const page = (b) => '<!DOCTYPE html><html><head><meta charset="utf-8">\n<meta name="ember-build" content="' + b + '">\n</head><body></body></html>';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
function store(refuse, init) {   // a sessionStorage that may refuse everything, or take a write and forget it
  const m = new Map(Object.entries(init || {}));
  return { m, getItem: (k) => { if (refuse === 'throw') throw new Error('denied'); return refuse === 'forget' ? null : (m.has(k) ? m.get(k) : null); },
    setItem: (k, v) => { if (refuse === 'throw') throw new Error('denied'); m.set(k, v); } };
}
// one page-load's world. s: what the server answers ({ build } | { status } | { body } | { reject } | { hang })
function world(over, M) {
  const w = { reloads: 0, fetches: [], lines: [], prepared: 0, timers: [] };
  const o = Object.assign({
    build: 'aaaaaaaaaa', pageUrl: 'https://x.test/play/', timeoutMs: undefined,
    fetch: (url, init) => {
      w.fetches.push({ url, init });
      const s = w.server || { build: 'bbbbbbbbbb' };
      if (s.reject) return Promise.reject(new Error('offline'));
      if (s.hang) return new Promise(() => {});
      if (s.status) return Promise.resolve({ ok: false, status: s.status, text: () => Promise.resolve(page('bbbbbbbbbb')) });
      return Promise.resolve({ ok: true, status: 200, text: () => Promise.resolve(s.body !== undefined ? s.body : page(s.build)) });
    },
    storage: () => w.store, reload: () => { w.reloads++; }, prepare: () => { w.prepared++; return w.safe !== false; },
    announce: (a) => { w.lines.push(a); }, nonce: () => 'n1',
    setTimeout: (f, ms) => { w.timers.push(ms); return setTimeout(f, w.fast ? 5 : ms); }, clearTimeout
  }, over || {});
  w.store = over && over.__store ? over.__store : store();
  w.guard = (M || REAL).create(o);
  return w;
}
const run = async (w) => w.guard.check();

(async () => {
  // 1 another build: one reload, after prepare, with the pair marked
  { const w = world(); const r = await run(w);
    check(r.action === 'reload' && w.reloads === 1 && w.prepared === 1 && w.lines.length === 0, 'another build: prepared, reloaded once, no line');
    check(w.store.m.get(REAL.MARK) === 'aaaaaaaaaa>bbbbbbbbbb', 'the mark holds the pair of builds');
    check(w.fetches.length === 1 && w.fetches[0].url === 'https://x.test/play/?build-check=n1' && w.fetches[0].init.cache === 'no-store', 'the page is asked for once, under an address nobody has asked for, cache no-store');
    await run(w); check(w.fetches.length === 1 && w.reloads === 1, 'a second failure on the same page asks nothing more and reloads nothing');
  }
  // 1b a page that stays open: first the same build (or no answer), later the site has moved on: the next game that fails asks again
  for (const first of [{ build: 'aaaaaaaaaa' }, { reject: true }]) {
    const w = world(); w.server = first; await run(w); w.server = { build: 'bbbbbbbbbb' }; const r = await run(w);
    check(r.action === 'reload' && w.reloads === 1 && w.fetches.length === 2, 'asked again after ' + (first.build ? 'the same build' : 'no answer') + ': the newer build is found');
    const c = mutant("if (r.action === 'none') asked = null;", ''); const w2 = world(null, c); w2.server = first; await run(w2); w2.server = { build: 'bbbbbbbbbb' }; await run(w2);
    check(w2.reloads === 0, 'control: with the first answer kept for ever the page would stay old');
  }
  // 2 same build
  { const w = world(); w.server = { build: 'aaaaaaaaaa' }; const r = await run(w);
    check(r.action === 'none' && r.why === 'same' && w.reloads === 0 && w.lines.length === 0 && w.prepared === 0, 'the same build: nothing happens');
    const c = mutant('theirs === o.build', 'false'); const w2 = world(null, c); w2.server = { build: 'aaaaaaaaaa' }; await run(w2);
    check(w2.reloads === 1, 'control: without the same-build rule the page would reload');
  }
  // 3 twice in a row (the reloaded page is still the old one: the same pair)
  { const st = store(); const w = world({ __store: st }); await run(w);
    const w2 = world({ __store: st }); const r2 = await run(w2);
    check(w.reloads === 1 && w2.reloads === 0 && r2.action === 'line' && r2.why === 'twice' && w2.lines.length === 1, 'the same pair a second time: no reload, the line with its button');
    const c = mutant('s.getItem(MARK) === pair', 'false'); const st2 = store(); const a = world({ __store: st2 }, c); await run(a); const b = world({ __store: st2 }, c); await run(b);
    check(b.reloads === 1, 'control: without the mark a second reload happens (a loop)');
    const st3 = store(); await run(world({ __store: st3 })); const w3 = world({ __store: st3, build: 'bbbbbbbbbb' }); w3.server = { build: 'cccccccccc' }; await run(w3);
    check(w3.reloads === 1, 'a pair never seen before (the build moved on again) reloads once more');
  }
  // 4 storage refused: never reload by itself
  for (const kind of ['throw', 'forget']) {
    const w = world({ __store: store(kind) }); const r = await run(w);
    check(r.action === 'line' && r.why === 'no-storage' && w.reloads === 0 && w.lines.length === 1, 'storage refused (' + kind + '): no reload, the line with a button');
  }
  { const w = world({ storage: () => null }); const r = await run(w); check(r.action === 'line' && w.reloads === 0, 'no storage at all: the line');
    const w2 = world({ storage: () => { throw new Error('SecurityError'); } }); const r2 = await run(w2); check(r2.action === 'line' && w2.reloads === 0, 'storage that throws when it is asked for: the line');
    const c = mutant("if (s.getItem(MARK) !== pair) throw new Error('not kept');", ''); const w3 = world({ __store: store('forget') }, c); await run(w3);
    check(w3.reloads === 1, 'control: without the read-back of the mark a forgetful storage loops');
  }
  // 5 no network, an error status, an answer that is no page, a slow answer
  { const w = world(); w.server = { reject: true }; const r = await run(w); check(r.action === 'none' && w.reloads === 0 && w.lines.length === 0, 'no network: nothing happens');
    const w2 = world(); w2.server = { status: 503 }; const r2 = await run(w2); check(r2.action === 'none' && w2.reloads === 0, 'a 503 with a page in it: nothing happens');
    const w3 = world(); w3.server = { body: '<html><body>Not found</body></html>' }; const r3 = await run(w3); check(r3.action === 'none' && w3.reloads === 0, 'an answer with no ember-build: nothing happens');
    const w4 = world(); w4.server = { body: '{"build":"bbbbbbbbbb"}' }; const r4 = await run(w4); check(r4.action === 'none' && w4.reloads === 0, 'an answer that is no page: nothing happens');
    const c = mutant('}, function () { end(\'\'); });', '}, function () { end(\'dead00beef\'); });'); const w5 = world(null, c); w5.server = { reject: true }; await run(w5);
    check(w5.reloads === 1, 'control: a failed ask counted as another build would reload');
  }
  { const w = world(); w.server = { hang: true }; w.fast = true; const t0 = Date.now(); const r = await run(w);
    check(r.action === 'none' && r.why === 'no-answer' && w.reloads === 0 && w.timers[0] === 3000, 'an answer that does not come: given up after 3000 ms, nothing happens');
    const c = mutant('limit = o.timeoutMs || 3000', 'limit = 1e9'); const w2 = world(null, c); w2.server = { hang: true }; w2.fast = false;
    const settled = await Promise.race([run(w2).then(() => true), sleep(100).then(() => false)]);
    check(settled === false, 'control: without the time-out the check waits for ever');
    const w3 = world({ fetch: () => new Promise((res) => setTimeout(() => res({ ok: true, text: () => Promise.resolve(page('bbbbbbbbbb')) }), 40)) }); w3.fast = true;
    const r3 = await run(w3); check(r3.action === 'none' && w3.reloads === 0, 'an answer that comes after the limit is not used');
  }
  // 6 unsaved work that cannot be made safe: no reload, the line, and its button tries again
  { const w = world(); w.safe = false; const r = await run(w);
    check(r.action === 'line' && r.why === 'unsafe' && w.reloads === 0 && !w.store.m.has(REAL.MARK), 'something cannot be made safe: no reload, no mark, the line with a button');
    w.lines[0].click(); check(w.reloads === 0 && w.lines.length === 2 && /not saved/.test(w.lines[1].text), 'the button while it is still unsafe: no reload, says why');
    w.safe = true; w.lines[1].click(); check(w.reloads === 1, 'the button once it is safe: reloads');
    const c = mutant('safe = o.prepare() === true', 'safe = true'); const w2 = world(null, c); w2.safe = false; await run(w2);
    check(w2.reloads === 1, 'control: without the safety step it reloads over unsaved work');
    const w3 = world({ prepare: () => { throw new Error('boom'); } }); const r3 = await run(w3); check(r3.action === 'line' && w3.reloads === 0, 'a prepare that throws counts as unsafe');
  }
  // 7 which games ask at all
  { const E = REAL.eligible, g = { listed: true };
    check(E(g) === true, 'a shipped game, unchanged: asks');
    check(E({ listed: true, changed: true }) === false, 'the visitor changed its text: does not ask');
    check(E({ listed: true, market: true }) === false && E({ listed: false, market: true }) === false, 'a Market cart: does not ask');
    check(E({ listed: false }) === false && E({ listed: true, user: true }) === false && E({ listed: true, preview: true }) === false && E({ listed: true, example: true }) === false, 'a project of his own, a shared preview, an example, a game not in the list: does not ask');
    check(E(null) === false, 'nothing: does not ask');
    for (const [name, from, to, bad] of [['changed', '!g.changed', 'true', { listed: true, changed: true }], ['market', '!g.market', 'true', { listed: true, market: true }], ['user', '!g.user', 'true', { listed: true, user: true }], ['listed', 'g.listed === true', 'true', { listed: false }], ['preview', '!g.preview', 'true', { listed: true, preview: true }], ['example', '!g.example', 'true', { listed: true, example: true }]]) {
      check(mutant(from, to).eligible(bad) === true, 'control: without the ' + name + ' rule it would ask');
    }
  }
  // 8 a page under a service worker: another address, so the worker's cached copy is not the answer
  { const w = world(); await run(w);
    check(/^https:\/\/x\.test\/play\/\?build-check=n1$/.test(w.fetches[0].url) && w.fetches[0].init.cache === 'no-store' && w.reloads === 1, 'a page held by a service worker, too: the question carries a fresh query and reaches the network');
    const c = mutant("o.pageUrl + '?build-check=' + encodeURIComponent(String(o.nonce ? o.nonce() : Date.now()))", 'o.pageUrl'); const w2 = world(null, c); await run(w2);
    check(w2.fetches[0].url === 'https://x.test/play/', 'control: without the query the address is the one the worker holds a copy of');
  }
  // 9 an embed: the same flow, a line and not a dialog; a frame that is refused storage never reloads by itself
  { const w = world({ __store: store() }); const r = await run(w); check(r.action === 'reload' && w.reloads === 1 && w.lines.length === 0, 'embed with storage: reloads once, no dialog');
    const w2 = world({ __store: store('throw') }); await run(w2); check(w2.reloads === 0 && w2.lines.length === 1 && Object.keys(w2.lines[0]).sort().join() === 'button,click,text', 'embed without storage: the line (text, button), no reload');
    check(w2.lines[0].text.length < 60 && /^[\x20-\x7e]+$/.test(w2.lines[0].text), 'the line is short plain ASCII: ' + w2.lines[0].text);
  }
  // 10 pages without the meta never ask
  { const w = world({ build: '' }); const r = await run(w); check(r.why === 'no-meta' && w.fetches.length === 0 && w.reloads === 0, 'a page without ember-build (the repository page, tests): never asks');
    check(REAL.buildOf(page('0123456789')) === '0123456789' && REAL.buildOf('<p>') === '', 'the build is read from the meta');
  }
  // 11 the page text: wiring and the rules about words
  { const app = fs.readFileSync(path.join(WEB, 'app.js'), 'utf8'), idx = fs.readFileSync(path.join(WEB, 'index.html'), 'utf8');
    check(/<script src="one_version\.js"><\/script>/.test(idx) && idx.indexOf('one_version.js') < idx.indexOf('app.js'), 'index.html loads one_version.js before app.js');
    check(/if \(mode === 'boot'\) newerBuildCheck\(\);/.test(app) && /function leaveSafe\(\)[\s\S]*?persistDraft\(\); persistView\(\);[\s\S]*?blobLeave\(\);[\s\S]*?if \(EMBED\) return true;/.test(app), 'app.js asks after a boot compile error and saves (draft, view, saves, regions) in leaveSafe');
    check(/if \(stat\(12\) !== 0\) \{ if \(mode === 'boot'\) newerBuildCheck\(\); showTrap\(\); return; \}/.test(app), 'app.js asks after a boot runtime trap');
    check(/newerBuildCheck\(id\);/.test(app) && /changed: forId \? false : !isOriginalNow\(\)/.test(app), 'app.js asks after a lazy cart fetch failure using the requested cart id');
    check(/showCrash\('it crashed again right after a reboot: '[\s\S]*?newerBuildCheck\(\);/.test(app), 'app.js asks after a double-crash console stop');
    check(/reload: reloadToGame/.test(app) && /searchParams\.set\('cart', wantedCart\)/.test(app) && /location\.replace\(u\.href\)/.test(app) && /location\.reload\(\)/.test(app), 'the reload goes to the game that did not load (query and hash kept), or reloads as it is');
    check(!/\b(alert|confirm|prompt)\s*\(/.test(SRC), 'one_version.js uses no alert, confirm or prompt');
    check(!/[^\x00-\x7f]/.test(SRC), 'one_version.js is plain ASCII');
  }
  console.log('one_version_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS (' + checks + ' checks)'));
  process.exit(fails ? 1 : 0);
})();
