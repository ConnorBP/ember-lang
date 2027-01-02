#!/usr/bin/env node
// page_load_test.cjs [REPO]: web/console/page_load.js, what the page loads and when. The program's two halves go together only when they are of one build, and anything
// that goes wrong with them is an error the page can act on (it then takes the single file), never a wait without end; an answer to an early request is used once and a
// failed one is asked for again; the browser's SHA-256 gives what ours gives; a group of files is loaded once, in order, and again after a failure. Node only.
'use strict';
const path = require('path');
const fs = require('fs');
const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const FILE = path.join(REPO, 'web', 'console', 'page_load.js');
const load = require(FILE);
const { sha256Hex } = require(path.join(REPO, 'web', 'console', 'cart_market.js'));
let fails = 0, checks = 0;
function check(c, m) { checks++; console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) fails++; }
const why = (p) => Promise.race([p.then(() => '', (e) => String((e && e.message) || e)), new Promise((ok) => setTimeout(() => ok('NO ANSWER'), 5000))]);

// a program of three bytes of code with the digits of its build (tools/pwa/stage_program.py writes them the same way), and one that needs an import
const HEAD = [0, 97, 115, 109, 1, 0, 0, 0];
const IMPORT = [1, 4, 1, 96, 0, 0, 2, 7, 1, 1, 97, 1, 102, 0, 0];   // (import "a" "f" (func))
const digits = (d) => { const b = [11, ...Buffer.from('ember.build' + d)]; return [0, b.length, ...b]; };
const wasm = (d, body) => new WebAssembly.Module(new Uint8Array([...HEAD, ...(body || []), ...(d ? digits(d) : [])]));
const A = '0123456789abcdef', B = 'fedcba9876543210';
function page(program, glue) {   // a window with the start script's results; glue: the digits of the script that is loaded
  const w = { EmberStart: { script: 'half.js', program } };
  const loaded = [];
  const loadScript = (f) => { loaded.push(f); w.createEmberConsole = (o) => new Promise((ok) => { o.instantiateWasm({}, (inst) => ok({ inst })); }); if (glue) w.createEmberConsole.wasmBuild = glue; return Promise.resolve(); };
  return { w, loaded, go: (L) => (L || load)(w).program(loadScript) };
}

(async () => {
  check(!/[^\x09\x0a\x20-\x7e]/.test(fs.readFileSync(FILE, 'latin1')), 'page_load.js is plain ASCII');
  {
    const p = page(Promise.resolve(wasm(A)), A), r = await p.go();
    check(r.M.inst instanceof WebAssembly.Instance && p.loaded.join() === 'half.js', 'two halves of one build: the console starts');
    const again = await r.make();
    check(again.inst instanceof WebAssembly.Instance && again.inst !== r.M.inst && p.loaded.length === 1, 'and a second one of the same program is made without loading anything');
  }
  {
    const two = await why(page(Promise.resolve(wasm(B)), A).go());
    check(/two builds/.test(two), 'a program of another build than the script is refused (' + two + ')');
    check(/two builds/.test(await why(page(Promise.resolve(wasm(null)), A).go())), 'so is one without digits');
    check(/two builds/.test(await why(page(Promise.resolve(wasm(A)), null).go())), 'and a script without digits');
    // control: the same page with the comparison taken out puts the two together
    const src = fs.readFileSync(FILE, 'utf8'), cut = src.replace(" || new TextDecoder().decode(own) !== f.wasmBuild", '');
    const m = { exports: {} }; new Function('module', 'window', cut)(m, undefined);
    check(cut !== src && (await why(page(Promise.resolve(wasm(B)), A).go(m.exports))) === '', 'control: without the comparison the two builds are put together');
  }
  check(/no network/.test(await why(page(Promise.reject(new Error('no network')), A).go())), 'a program that did not come is an error');
  check(/import|link/i.test(await why(page(Promise.resolve(wasm(A, IMPORT)), A).go())), 'a program that does not fit its script is an error, not a wait without end');
  check(/no program in two halves/.test(await why(load({}).program(() => Promise.resolve()))), 'a page without the start script says so');

  {
    const asked = [], answers = new Map();
    const w = { fetch: (u, i) => { asked.push(u + (i && i.cache ? ' ' + i.cache : '')); return Promise.resolve({ ok: true, from: 'again' }); }, EmberStart: { take: (u) => { const p = answers.get(u); answers.delete(u); return p || null; } } };
    const L = load(w);
    answers.set('a', Promise.resolve({ ok: true, from: 'early' }));
    check((await L.fetch('a')).from === 'early' && asked.length === 0, 'the answer to an early request is taken');
    check((await L.fetch('a', { cache: 'no-cache' })).from === 'again' && asked[0] === 'a no-cache', 'only once: the next one asks');
    answers.set('b', Promise.resolve({ ok: false, status: 503 })); answers.set('c', Promise.reject(new Error('gone')));
    check((await L.fetch('b')).from === 'again' && (await L.fetch('c')).from === 'again' && asked.length === 3, 'an early request that failed is made again');
    delete w.EmberStart;
    check((await L.fetch('d')).from === 'again', 'a page without the start script just asks');
  }
  {
    const text = new Uint8Array(fs.readFileSync(path.join(REPO, 'web', 'console', 'carts', 'hello.ember'))), want = sha256Hex(text);
    const crypto = require('crypto').webcrypto; let own = 0; const ours = (b) => { own++; return sha256Hex(b); };
    check((await load({ isSecureContext: true, crypto }).sha256(text, ours)) === want && own === 0, 'the browser\'s SHA-256 gives what ours gives');
    check((await load({ isSecureContext: false, crypto }).sha256(text, ours)) === want && own === 1, 'at an address that is no secure one ours is used');
    check((await load({ isSecureContext: true, crypto: { subtle: { digest: () => Promise.reject(new Error('no')) } } }).sha256(text, ours)) === want && own === 2, 'and when the browser refuses');
  }
  {
    const seen = []; let bad = true;
    const g = load({}).group(['one.js', 'two.js', 'three.js'], (f) => { seen.push(f); return f === 'two.js' && bad ? Promise.reject(new Error('lost')) : Promise.resolve(); });
    check(seen.length === 0, 'a group loads nothing before it is used');
    check(/lost/.test(await why(g())) && seen.join() === 'one.js,two.js', 'a file that does not come is an error, and the ones after it wait');
    bad = false; seen.length = 0;
    await g(); await Promise.all([g(), g()]);
    check(seen.join() === 'one.js,two.js,three.js', 'the next use loads the group, in its order, and it is loaded once');
  }
  // ---- the compiled form of games, kept (EP.Load.made): a storage and a console that only note what they are asked ----
  {
    const shelf = () => {   // Cache Storage in memory; fail: what throws
      const all = new Map(), o = { all, fail: '', slow: false };
      const cache = (n) => ({ put: async (u, r) => { if (o.fail === 'put') throw new Error('QuotaExceededError'); all.get(n).delete(u); all.get(n).set(u, r); }, keys: async () => [...all.get(n).keys()], delete: async (u) => all.get(n).delete(u) });
      o.caches = { open: async (n) => { if (o.fail === 'open') throw new Error('SecurityError'); if (!all.has(n)) all.set(n, new Map()); return cache(n); }, keys: async () => [...all.keys()], delete: async (n) => all.delete(n),
        match: async (u, q) => { if (o.slow) return new Promise(() => {}); if (o.fail === 'match') throw new Error('broken'); const c = all.get(q.cacheName); return c && c.has(u) ? c.get(u).clone() : undefined; } };
      return o;
    };
    const engine = () => { const M = { HEAPU8: new Uint8Array(4096), build: 1, left: 2, offered: null, steps: 0, ticks: 1000, _ec_stat: (k) => k === 0 ? M.ticks : M.build, _ec_image_buffer: (n) => { M.offered = n; return 100; }, _ec_image_step: () => { M.steps++; return M.left-- > 0 ? 0 : 5; }, _ec_image_made: () => 200, _ec_image_drop: () => { M.dropped = true; } }; M.HEAPU8.set([9, 8, 7, 6, 5], 200); return M; };
    const win = (sh) => ({ caches: sh && sh.caches, Response, URL, setTimeout: (f) => setTimeout(f, 20), location: { origin: 'https://x.test', pathname: '/app/' } });
    const rest = () => new Promise((ok) => setTimeout(ok, 30));
    const sh = shelf(), first = load(win(sh)).made('b1'), M = engine();
    await first.ready('hello'); first.offer(M, 'hello');
    check(M.offered === null, 'the first visit has nothing to offer');
    check(first.step(M, 2, true) === 0 && first.step(M, 2, true) === 0 && first.step(M, 2, true) === -1 && M.dropped === true, 'the entry is made a piece at a time beside the game');
    await rest();
    check(sh.all.has('ember-made-b1') && [...sh.all.get('ember-made-b1').keys()].join() === 'https://x.test/app/made/hello', 'and kept under the game\'s name, in the cache of this build');
    check(first.step(M, 2, true) === -1 && M.steps === 3, 'once is enough');
    const next = load(win(sh)).made('b1'), N = engine(); N.HEAPU8.fill(0);
    await next.ready('hello'); next.offer(N, 'hello');
    check(N.offered === 5 && N.HEAPU8.slice(100, 105).join() === '9,8,7,6,5', 'the next visit offers the same bytes');
    N.offered = null; next.offer(N, 'hello');
    check(N.offered === 5, 'and, as it is small, again when the game is opened a second time in the same visit');
    { const L = engine(); L.HEAPU8 = new Uint8Array(400000); await next.keep('big', new Uint8Array(300000)); await next.ready('big'); next.offer(L, 'big'); const one = L.offered; L.offered = null; next.offer(L, 'big'); check(one === 300000 && L.offered === null, 'a large one is offered once and not held in memory');
      const was = (await next.ready('hello'), next.offer(N, 'hello'), N.offered); N.left = 0; N.HEAPU8.set([1, 1, 1, 1, 1], 200); N.build++; next.offer(N, 'hello'); while (next.step(N, 2, true) === 0); N.HEAPU8.fill(0); next.offer(N, 'hello'); check(was === 5 && N.HEAPU8.slice(100, 105).join() === '1,1,1,1,1', 'one that was made anew takes the place of the one at hand'); await rest(); }
    { // the start is the player's: nothing is made before the game has run a while, nor after a picture that left no room
      const E = engine(), e = load(win(sh)).made('b1'); await e.ready('pong'); e.offer(E, 'pong');
      const at = (t, room) => { E.ticks = t; return e.step(E, 2, room) + ':' + E.steps; };
      check(at(0, true) === '0:0' && at(1, true) === '0:0' && at(599, true) === '0:0', 'nothing is made in the first ten seconds of a game');
      check(at(600, false) === '0:0' && at(7199, false) === '0:0', 'nor after a picture that left no room for it');
      check(at(600, true) === '0:1', 'then it is'); check(at(7200, false) === '0:2', 'and a game that never leaves room has its turn in the end');
    }
    const other = load(win(sh)).made('b2'), O = engine();
    await other.ready('hello'); other.offer(O, 'hello');
    check(O.offered === null, 'a program of another build finds nothing');
    while (other.step(O, 2, true) === 0); await rest();
    check([...sh.all.keys()].join() === 'ember-made-b2', 'and takes the old build\'s cache away when it keeps its first');
    sh.all.set('ember-pocket-v1', new Map());
    const P = engine(); await other.ready('pong'); other.offer(P, 'pong'); while (other.step(P, 2, true) === 0); await rest();
    check(sh.all.has('ember-pocket-v1'), 'the worker\'s cache is not touched');
    { const E = engine(), e = load(win(sh)).made('b2'); e.offer(E, 'hello'); e.step(E, 2, true); E.build = 2; check(e.step(E, 2, true) === -1 && E.steps === 1, 'a game whose code is changed meanwhile is not kept'); }
    { const E = engine(), e = load(win(sh)).made('b2'); e.offer(E, null); check(e.step(E, 2, true) === -1 && E.steps === 0, 'nor one that is not the page\'s to keep'); }
    { const many = load(win(sh)).made('b2'); for (let i = 0; i < 45; i++) await many.keep('g' + i, new Uint8Array([1])); const k = [...sh.all.get('ember-made-b2').keys()]; check(k.length === 40 && k[39].endsWith('/g44') && !k.some((u) => u.endsWith('/hello')), 'forty are kept, the oldest go'); }
    for (const how of ['open', 'put']) {
      const bad = shelf(); bad.fail = how; const e = load(win(bad)).made('b1'), E = engine();
      await e.ready('hello'); e.offer(E, 'hello'); while (e.step(E, 2, true) === 0); await rest();
      E.left = 2; const n = E.steps; e.offer(E, 'pong'); check(e.step(E, 2, true) === -1 && E.steps === n, 'a storage that refuses (' + how + ') is asked once and the game goes on');
    }
    { const bad = shelf(); bad.fail = 'match'; const e = load(win(bad)).made('b1'), E = engine(); check((await why(e.ready('hello'))) === '', 'a storage that cannot be read is no error'); e.offer(E, 'hello'); check(E.offered === null, 'and gives nothing'); }
    { const slow = shelf(); slow.slow = true; check((await why(load(win(slow)).made('b1').ready('hello'))) === '', 'one that never answers is not waited for'); }
    { const box = win(shelf()); box.top = {}; box.self = box; const f = load(box).made('b1'), E = engine(); await f.ready('hello'); f.offer(E, 'hello'); check(f.step(E, 2, true) === -1 && E.steps === 0, 'a page in a frame keeps nothing'); }
    { const sh2 = shelf(), w2 = win(sh2), ears = []; w2.document = { visibilityState: 'visible', addEventListener: (n, f) => ears.push(f) };
      const e = load(w2).made('b1'), E = engine(); E.left = 50; E.ticks = 700; await e.ready('hello'); e.offer(E, 'hello'); e.step(E, 2, true); E.ticks = 30;   // (a page that is left early, too)
      ears[0](); check(E.steps === 1, 'a page that comes into view finishes nothing at once'); w2.document.visibilityState = 'hidden'; ears[0](); await rest();
      check(E.steps === 51 && sh2.all.has('ember-made-b1') && e.step(E, 2, true) === -1, 'one that is left finishes the entry'); }
    { const odd = win(shelf()); Object.defineProperty(odd, 'caches', { get: () => { throw new Error('SecurityError'); } }); let e = null; try { e = load(odd).made('b1'); } catch (x) { /* the check says it */ }
      const E = engine(); if (e) { await e.ready('hello'); e.offer(E, 'hello'); } check(!!e && e.step(E, 2, true) === -1, 'a browser that throws at the question whether it has one makes none, and the page goes on'); }
    { const none = load(win(null)).made('b1'), E = engine(); await none.ready('hello'); none.offer(E, 'hello'); check(none.step(E, 2, true) === -1 && E.steps === 0, 'a browser without such a storage makes none'); }
  }
  console.log(checks + ' checks, ' + fails + ' failed');
  console.log('page_load_test: ' + (fails ? 'FAIL' : 'PASS'));
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
