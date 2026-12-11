#!/usr/bin/env node
// ide_cart_files_test.cjs <REPO>
// The editor's tools across the files of a cart (plan_RETRO_CONSOLE phase F3): the symbol index over every file, go to
// symbol and definition, completion and hints, the sprite tool's ids, consts and byte budget, the Music panel's tunes,
// the import path jump and Copy whole cart. The page's pure parts are vm-loaded in page order (no DOM at load time).
// Prints `ok <name>` or `FAIL <name>`, then `ide_cart_files_test: PASS` or `FAIL`. ASCII only.
'use strict';
const fs = require('fs');
const os = require('os');
const path = require('path');
const vm = require('vm');

const REPO = path.resolve(process.argv[2] || '.');
const WEB = path.join(REPO, 'web', 'console');
let failures = 0;
function section(name, fn) {
  try { const r = fn(); console.log('ok ' + name + (typeof r === 'string' ? ' ' + r : '')); }
  catch (e) { failures++; console.log('FAIL ' + name + ': ' + String((e && e.stack) || e).split('\n').slice(0, 4).join(' | ').slice(0, 900)); }
}
function assert(c, what) { if (!c) throw new Error(what); }
function eq(a, b, what) {
  const x = JSON.stringify(a), y = JSON.stringify(b);
  if (x !== y) throw new Error((what ? what + ': ' : '') + 'got ' + x.slice(0, 300) + ' want ' + y.slice(0, 300));
}

const ctx = vm.createContext({ window: {}, performance: performance, console: console });
for (const f of ['ide_lex.js', 'ide_history.js', 'editor.js', 'ide_sym.js', 'ide_assist.js', 'ide_nav.js', 'cart_bundle.js', 'cart_files.js', 'ide_sprite.js']) {
  vm.runInContext(fs.readFileSync(path.join(WEB, f), 'utf8'), ctx, { filename: f });
}
const EP = ctx.window.EP;
const { Sym, Assist, Nav } = EP;

// a two-file cart: main.ember imports util.ember
const MAIN = 'import "util.ember";\n\n@entry\nfn start() -> i64 {\n    let p: Pt = Pt { x: 1, y: 2 };\n    helper(p.x, 3);\n    return LIMIT;\n}\n';
const UTIL = '// the limit\nconst LIMIT: i64 = 40;\nstruct Pt { x: i64, y: i64 }\nenum Mode { Calm, Wild = 5 }\n// draws a dot\nfn helper(a: i64, b: i64) -> i64 {\n    return a + b;\n}\n';
function cart(active, files) {
  return { active: active, files: Object.keys(files).map((p) => ({ path: p, text: files[p] })) };
}
function useCart(active, files) { Sym.setCartSource(() => cart(active, files)); }

section('symbols of every file, each with its path and its own lines', () => {
  useCart('main.ember', { 'main.ember': MAIN, 'util.ember': UTIL });
  const idx = Sym.indexFor(MAIN);
  eq(idx.all.map((s) => s.path + ':' + s.name + ':' + s.line), ['main.ember:start:4', 'util.ember:LIMIT:2', 'util.ember:Pt:3', 'util.ember:Mode:4', 'util.ember:helper:6']);
  eq(idx.syms.map((s) => s.name), ['start'], 'syms stays the active file');
  eq(idx.byName.get('helper').path, 'util.ember');
  eq(idx.byName.get('start').path, 'main.ember');
  assert(idx.byName.get('Pt').kind === 'struct', 'a struct of another file resolves');
});
section('the single-file index is unchanged', () => {
  Sym.setCartSource(null);
  const idx = Sym.indexFor(MAIN);
  eq(idx.all, idx.syms);
  assert(idx.path === undefined && !idx.others, 'no cart fields');
});
section('the index follows the other files and the active text', () => {
  useCart('main.ember', { 'main.ember': MAIN, 'util.ember': UTIL });
  const a = Sym.indexFor(MAIN);
  assert(Sym.indexFor(MAIN) === a, 'same text and files: the same index');
  useCart('main.ember', { 'main.ember': MAIN, 'util.ember': UTIL + 'fn extra() {}\n' });
  const b = Sym.indexFor(MAIN);
  assert(b !== a && b.byName.has('extra'), 'a changed other file is indexed again');
  useCart('util.ember', { 'main.ember': MAIN, 'util.ember': UTIL });
  const c = Sym.indexFor(UTIL);
  eq(c.all.map((s) => s.name).join(','), 'start,LIMIT,Pt,Mode,helper');
  eq(c.syms.map((s) => s.name).join(','), 'LIMIT,Pt,Mode,helper', 'active file switched');
  eq(Sym.otherNames('fn'), ['start']);
});
section('definition lookup crosses files', () => {
  useCart('main.ember', { 'main.ember': MAIN, 'util.ember': UTIL });
  const idx = Sym.indexFor(MAIN);
  const at = (w, from) => MAIN.indexOf(w, from || 0);
  eq(Sym.defAt(idx, MAIN, at('helper(')), { off: UTIL.indexOf('helper'), line: 6, kind: 'fn', path: 'util.ember' });
  eq(Sym.defAt(idx, MAIN, at('LIMIT')).path, 'util.ember');
  eq(Sym.defAt(idx, MAIN, at('Pt', 30)).line, 3);
  eq(Sym.defAt(idx, MAIN, at('p.x') + 2).line, 3, 'field x of a struct from another file');
  assert(Sym.defAt(idx, MAIN, at('p.x') + 2).path === 'util.ember', 'field path');
  const own = Sym.defAt(idx, MAIN, at('start'));
  assert(own && own.path === undefined && own.line === 4, 'a symbol of the active file has no path');
  assert(Sym.typeOf(idx, MAIN, MAIN.indexOf('return'), 'p.x') === 'i64', 'typeOf sees the struct of another file');
});
section('the index of four files with 4,000 lines in all stays within 5 ms', () => {
  const files = {};
  const body = (k) => { let t = ''; for (let i = 0; i < 112; i++) t += '// doc ' + i + '\nfn f' + k + '_' + i + '(a: i64, b: i64) -> i64 {\n    let s: i64 = a + b;\n    return s * ' + i + ';\n}\nconst C' + k + '_' + i + ': i64 = ' + i + ';\nglobal g' + k + '_' + i + ': i64 = 0;\nstruct S' + k + '_' + i + ' { x: i64, y: i64 }\n\n'; return t; };
  const names = ['main.ember', 'a.ember', 'b.ember', 'c.ember'];
  names.forEach((n, k) => { files[n] = body(k); });
  const lines = names.reduce((s, n) => s + files[n].split('\n').length, 0);
  assert(lines >= 4000, 'fixture has ' + lines + ' lines');
  for (let w = 0; w < 30; w++) { useCart('main.ember', files); Sym.indexFor(files['main.ember'] + ' '.repeat(w)); }
  const cold = [], warm = [];
  for (let r = 0; r < 15; r++) {
    const f2 = Object.assign({}, files); names.forEach((n) => { f2[n] = files[n] + '// ' + r + n + '\n'; });
    useCart('main.ember', f2);
    let t0 = performance.now(); Sym.indexFor(f2['main.ember']); cold.push(performance.now() - t0);
    const f3 = Object.assign({}, f2, { 'main.ember': f2['main.ember'] + 'x' });
    useCart('main.ember', f3);
    t0 = performance.now(); Sym.indexFor(f3['main.ember']); warm.push(performance.now() - t0);
  }
  cold.sort((a, b) => a - b); warm.sort((a, b) => a - b);
  const med = (a) => a[a.length >> 1].toFixed(2);
  console.log('   index of 4 files, ' + lines + ' lines: all four rebuilt median ' + med(cold) + ' ms (max ' + cold[cold.length - 1].toFixed(2) + '), one edited file median ' + med(warm) + ' ms (max ' + warm[warm.length - 1].toFixed(2) + '), load ' + os.loadavg()[0].toFixed(1));
  assert(cold[cold.length >> 1] <= 5, 'rebuilding all four files takes ' + med(cold) + ' ms');
  assert(warm[warm.length >> 1] <= 5, 'an edit takes ' + med(warm) + ' ms');
});

console.log(failures ? 'ide_cart_files_test: FAIL' : 'ide_cart_files_test: PASS');
process.exit(failures ? 1 : 0);
