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
  console.log(checks + ' checks, ' + fails + ' failed');
  console.log('page_load_test: ' + (fails ? 'FAIL' : 'PASS'));
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
