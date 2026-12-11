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
const { createDom } = require('./music_fake_dom.cjs');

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
  return { active: active, entry: 'main.ember', files: Object.keys(files).map((p) => ({ path: p, text: files[p] })) };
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
function hlOf(text) { const h = new EP.Lex.Highlighter(); h.update(text); return h; }
section('go to symbol lists every file, in cart order, with the path of each row', () => {
  useCart('main.ember', { 'main.ember': MAIN, 'util.ember': UTIL });
  const idx = Sym.indexFor(MAIN);
  eq(Nav.pick(idx, '').map((r) => r.sym.path + ':' + r.sym.name), ['main.ember:start', 'util.ember:LIMIT', 'util.ember:Pt', 'util.ember:Mode', 'util.ember:helper']);
  eq(Nav.pick(idx, 'help').map((r) => r.sym.name), ['helper']);
  eq(Nav.pick(idx, 'help')[0].sym.line, 6);
  Sym.setCartSource(null);
  eq(Nav.pick(Sym.indexFor(MAIN), '').map((r) => r.sym.name), ['start'], 'one file: its own symbols');
});
section('completion offers the names of every file and says where they live', () => {
  useCart('main.ember', { 'main.ember': MAIN, 'util.ember': UTIL });
  const src = MAIN.replace('    return LIMIT;', '    return LIM;');
  const off = src.indexOf('LIM;') + 3;
  const items = Assist.complete({ text: src, off: off, hl: hlOf(src), idx: Sym.indexFor(src), explicit: true });
  const lim = items.find((i) => i.label === 'LIMIT');
  assert(lim && lim.letter === 'c', 'LIMIT of util.ember is offered');
  assert(/^in util\.ember: the limit/.test(lim.doc), 'doc: ' + lim.doc);
  const src2 = MAIN.replace('    return LIMIT;', '    help\n    return LIMIT;');
  const its2 = Assist.complete({ text: src2, off: src2.indexOf('help') + 4, hl: hlOf(src2), idx: Sym.indexFor(src2), explicit: true });
  const hf = its2.find((i) => i.label === 'helper');
  assert(hf && hf.fn && hf.params === 2, 'helper() of util.ember is offered as a function');
  const src2b = MAIN.replace('    return LIMIT;', '    sta\n    return LIMIT;');
  const own = Assist.complete({ text: src2b, off: src2b.indexOf('sta\n') + 3, hl: hlOf(src2b), idx: Sym.indexFor(src2b), explicit: true }).find((i) => i.label === 'start');
  assert(own && own.doc === '', 'a name of this file has no file note');
  const src3 = MAIN.replace('    return LIMIT;', '    let q: Mo = 0;\n    return LIMIT;');
  const its3 = Assist.complete({ text: src3, off: src3.indexOf('Mo =') + 2, hl: hlOf(src3), idx: Sym.indexFor(src3), explicit: true });
  assert(its3.some((i) => i.label === 'Mode' && i.letter === 'e'), 'a type position offers the enum of the other file');
  const src4 = MAIN.replace('    return LIMIT;', '    p.\n    return LIMIT;');
  const its4 = Assist.complete({ text: src4, off: src4.indexOf('p.\n') + 2, hl: hlOf(src4), idx: Sym.indexFor(src4), explicit: true });
  eq(its4.filter((i) => i.cat === 'member' && i.letter === 'g').map((i) => i.label).sort(), ['x', 'y'], 'fields of a struct from another file');
  assert(its4.some((i) => i.label === 'helper' && i.cat === 'member') === false, 'helper takes i64, not Pt');
});
section('signature help and the hover card know functions of other files', () => {
  useCart('main.ember', { 'main.ember': MAIN, 'util.ember': UTIL });
  const call = MAIN.replace('helper(p.x, 3);', 'helper(p.x, 3);');
  const off = call.indexOf('3);') + 1;
  const sig = Assist.signatureAt({ hl: hlOf(call), text: call, off: off, idx: Sym.indexFor(call) });
  assert(sig && sig.name === 'helper' && sig.active === 1 && sig.params.length === 2, 'signature: ' + JSON.stringify(sig));
  assert(/in util\.ember: draws a dot/.test(sig.doc), 'doc: ' + sig.doc);
  const info = Assist.infoAt({ hl: hlOf(call), text: call, off: call.indexOf('helper') + 2, idx: Sym.indexFor(call) });
  assert(info && info.kind === 'fn' && /in util\.ember/.test(info.doc), 'hover card: ' + JSON.stringify(info));
  const lim = Assist.infoAt({ hl: hlOf(call), text: call, off: call.indexOf('LIMIT') + 2, idx: Sym.indexFor(call) });
  assert(lim && lim.title === 'const LIMIT: i64 = 40', 'const card: ' + JSON.stringify(lim));
});
section('the did-you-mean hint reads function names from every file', () => {
  useCart('main.ember', { 'main.ember': MAIN, 'util.ember': UTIL });
  const names = Sym.otherNames('fn');
  eq(names, ['helper']);
  assert(EP.Editor.hintFor("unknown function 'helpr'", []) === 'See Console API.', 'without the other files there is no suggestion');
  eq(EP.Editor.hintFor("unknown function 'helpr'", names), 'Did you mean `helper`?');
  useCart('util.ember', { 'main.ember': MAIN, 'util.ember': UTIL });
  eq(Sym.otherNames('fn'), ['start']);
  eq(Sym.namesOf(Sym.indexFor(UTIL).all, 'fn'), ['start', 'helper']);
});
section('an import line names the file F12 and Ctrl+click open', () => {
  const t = '// import "no.ember";\nimport "util.ember";\nimport "a-b_1.ember";\n  import  "x.ember" ;\nfn f() { let s = "import \\"y.ember\\";"; }\n/* \nimport "z.ember";\n*/\n';
  const at = (needle) => t.indexOf(needle);
  eq(Nav.importAt(t, at('import "util')), 'util.ember');
  eq(Nav.importAt(t, at('util.ember') + 3), 'util.ember');
  eq(Nav.importAt(t, at('a-b_1')), 'a-b_1.ember');
  eq(Nav.importAt(t, at('x.ember')), 'x.ember', 'spaces around the name');
  eq(Nav.importAt(t, at('no.ember')), '', 'a commented import is no import');
  eq(Nav.importAt(t, at('fn f')), '');
  eq(Nav.importAt(t, at('z.ember')), '', 'inside a block comment');
});
const SPR = (id) => '    sprite(r"""\n    11\n    11\n    """, ' + id + ');\n';
section('the sprite tool sees ids and consts of every file', () => {
  const Sp = EP.Sprite;
  const main = 'import "art.ember";\nconst HERO: i64 = 2;\n@on_reload\nfn art_main() {\n' + SPR('HERO') + SPR(0) + '    art_more();\n}\n';
  const art = 'const GEM: i64 = 3;\nfn art_more() {\n' + SPR(1) + SPR('GEM') + '}\n';
  useCart('main.ember', { 'main.ember': main, 'art.ember': art });
  const idx = Sym.indexFor(main), blocks = Sp.scanAll(main, idx.toks);
  eq(blocks.length, 2, 'two sprites in the active file');
  eq(Array.from(Sp.usedIds(blocks, idx)).slice(0, 5), [1, 1, 1, 1, 0], 'ids 0 and 2 here, 1 and 3 in art.ember');
  eq(Sp._x.lowestFreeId(Sp.usedIds(blocks, idx)), 4, 'the lowest free id skips the other file');
  eq(Sp.whereId(3, blocks, idx, null), { line: 7, name: 'GEM', path: 'art.ember' }, 'a const defined in the other file resolves');
  eq(Sp.resolveId({ idText: 'GEM' }, idx), { id: 3, name: 'GEM' }, 'resolveId finds a const of another file');
  eq(Sp.whereId(2, blocks, idx, null), { line: 5, name: 'HERO' });
  const clash = main.replace(SPR(0), SPR(1));
  useCart('main.ember', { 'main.ember': clash, 'art.ember': art });
  const idx2 = Sym.indexFor(clash), bl2 = Sp.scanAll(clash, idx2.toks);
  const info = Sp.describe(clash, bl2[1], idx2, bl2);
  eq([info.id, info.dupPath, info.dupLine], [1, 'art.ember', 3], 'a clash with a sprite of another file names the file');
  const own = Sp.describe(main, blocks[0], Sym.indexFor(main), blocks);
  eq([own.id, own.dupLine, own.dupPath], [2, 0, ''], 'no clash, no note');
  Sym.setCartSource(null);
  eq(Array.from(Sp.usedIds(Sp.scanAll(main, Sym.indexFor(main).toks), Sym.indexFor(main))).slice(0, 4), [1, 0, 1, 0], 'one file: only its own ids');
});
section('the sprite byte budget counts the bundle', () => {
  const Sp = EP.Sprite, MAXB = 1048576;
  const big = '// ' + 'x'.repeat(1000) + '\n';
  const other = big.repeat(1000);                 // about 1,004,000 bytes in the other file
  const main = 'import "big.ember";\n' + SPR(0).replace('    sprite', 'fn f() {\n    sprite') + '}\n';
  useCart('main.ember', { 'main.ember': main, 'big.ember': other });
  assert(Sp._x.cartBytes(main) > 1004000, 'cartBytes counts big.ember: ' + Sp._x.cartBytes(main));
  const blk = Sp.scanAll(main, Sym.indexFor(main).toks)[0];
  const g = Sp.make(32, 32, 7);
  const r = Sp.writeBack(main, blk, g);
  assert(r && !r.error, 'a 32x32 sprite still fits: ' + JSON.stringify(r && r.error));
  const nearly = 'x'.repeat(MAXB - Sp._x.cartBytes(main) - 100);
  const main2 = main.replace('fn f() {', '// ' + nearly + '\nfn f() {');
  useCart('main.ember', { 'main.ember': main2, 'big.ember': other });
  const blk2 = Sp.scanAll(main2, Sym.indexFor(main2).toks)[0];
  const r2 = Sp.writeBack(main2, blk2, g);
  assert(r2 && /1,048,576 bytes/.test(r2.error || ''), 'the same edit does not fit once the other file counts: ' + JSON.stringify(r2 && (r2.error || 'fits')));
  Sym.setCartSource(null);
  const r3 = Sp.writeBack(main2, Sp.scanAll(main2, Sym.indexFor(main2).toks)[0], g);
  assert(r3 && !r3.error, 'without the other file it fits (' + Sp._x.cartBytes(main2) + ' bytes)');
});
const tuneName = (P) => P.dom.find(P.root, (e) => e.tagName === 'INPUT' && e.maxLength === 24).value;
function musicPage(files, active) {
  const dom = createDom(), win = dom.window;
  vm.createContext(win);
  win.window = win; win.console = console;
  for (const f of ['ide_lex.js', 'ide_sym.js', 'cart_bundle.js', 'music_kit.js', 'ide_music.js']) vm.runInContext(fs.readFileSync(path.join(WEB, f), 'utf8'), win, { filename: f });
  const M = win.EP.Music, ta = { value: files[active], selectionStart: 0, readOnly: false };
  const P = { dom, win, M, ta, files, active, opened: [], applied: [] };
  const ext = { ta, version: 1, apply(a, b, text) { P.applied.push({ path: P.active, a, b, text }); ta.value = ta.value.slice(0, a) + text + ta.value.slice(b); files[P.active] = ta.value; ext.version++; }, undo() { return false; }, redo() { return false; } };
  const host = {
    audio: { play() {}, running() { return true; }, muted() { return false; } }, hold() {}, readOnly() { return false; }, cartId() { return 'c'; }, log() {},
    palette() { return { rgba: null, names: [] }; },
    otherFiles() { return Object.keys(files).filter((p) => p !== P.active).map((p) => ({ path: p, text: files[p] })); },
    openFile(p, then) { P.opened.push(p); files[P.active] = ta.value; P.active = p; ta.value = files[p]; ext.version++; then(); }
  };
  win.EP.Sym.setCartSource(() => ({ active: P.active, entry: 'main.ember', files: Object.keys(files).map((p) => ({ path: p, text: p === P.active ? '' : files[p] })) }));
  P.root = dom.document.createElement('div');
  P.ui = win.EP.MusicUI.mount(P.root, ext, host);
  P.M = M; P.ext = ext;
  return P;
}
section('the Music panel lists the tunes of every file and picking one opens its tab', () => {
  const probe = musicPage({ 'main.ember': '@on_tick\nfn tick() {\n}\n', 'util.ember': '' }, 'main.ember');
  const M = probe.M;
  const tune = (name, seed) => M.print(M.generate({ name: name, key: 5, mode: 6, mood: 'calm', tps: 10, bars: 2, seed: seed, drums: false, arp: true, lw: 1, lv: 7 }));
  const util = 'const K: i64 = 1;\n' + tune('dusk', 3) + '\n' + tune('dawn', 4);
  const main = 'import "util.ember";\n' + tune('town', 1) + '\n@on_tick\nfn tick() {\n}\n';
  const P = musicPage({ 'main.ember': main, 'util.ember': util }, 'main.ember');
  P.ui.show();
  const rows = () => P.dom.byClass(P.root, 'mk-item').map((li) => P.dom.byClass(li, 'mk-item-t')[0].textContent.split(' - ')[0] + '@' + (P.dom.byClass(li, 'mk-item-file')[0] || { textContent: '' }).textContent);
  eq(rows(), ['town@', 'dusk@util.ember', 'dawn@util.ember'], 'this file first, then the others with their file');
  const open = (i) => P.dom.byClass(P.root, 'mk-open')[i];
  P.dom.fire(open(1), 'click', {});
  eq(P.opened, ['util.ember'], 'Open on a tune of another file opens its tab');
  eq(P.active, 'util.ember');
  eq(tuneName(P), 'dusk', 'and loads the tune');
  eq(rows(), ['dusk@', 'dawn@', 'town@main.ember'], 'the list follows the file now in the editor');
  P.dom.fire(open(2), 'click', {});
  eq([P.opened.length, P.active, tuneName(P)], [2, 'main.ember', 'town']);
  assert(P.applied.length === 0, 'listing and opening change no file');
});
section('inserting a tune is refused when another file already has that name, and never adds a second @entry', () => {
  const probe = musicPage({ 'main.ember': '', 'util.ember': '' }, 'main.ember');
  const M = probe.M, Sym = probe.win.EP.Sym;
  const t = M.parse(M.print(M.generate({ name: 'dusk', key: 5, mode: 6, mood: 'calm', tps: 10, bars: 2, seed: 3, drums: false, arp: true, lw: 1, lv: 7 }))).tune;
  const util = 'fn tune_dusk() {\n}\n@entry\nfn boot() -> i64 {\n    return 1;\n}\n';
  const main = 'import "util.ember";\n@on_tick\nfn tick() {\n}\n';
  Sym.setCartSource(() => ({ active: 'main.ember', entry: 'main.ember', files: [{ path: 'main.ember', text: '' }, { path: 'util.ember', text: util }] }));
  const clash = M.planInsert(main, main.length, t, { start: false, sym: Sym.indexFor(main) });
  assert(!clash.ok && /already used/.test(clash.msg), 'name clash across files: ' + JSON.stringify(clash).slice(0, 200));
  const util2 = '@entry\nfn boot() -> i64 {\n    return 1;\n}\n';
  Sym.setCartSource(() => ({ active: 'main.ember', entry: 'main.ember', files: [{ path: 'main.ember', text: '' }, { path: 'util.ember', text: util2 }] }));
  const started = M.planInsert(main, main.length, t, { start: true, sym: Sym.indexFor(main) });
  assert(started.ok && started.kase !== 2 && !/@entry/.test(started.ins), 'with @entry in another file the tune is placed without a second @entry: ' + JSON.stringify(started).slice(0, 300));
  Sym.setCartSource(null);
  const alone = M.planInsert(main, main.length, t, { start: true, sym: Sym.indexFor(main) });
  assert(alone.ok && alone.kase === 2 && /@entry/.test(alone.ins), 'in a one-file cart the same call adds @entry');
});
section('Copy whole cart is the bundle: every file, with markers a later import can split again', () => {
  const proj = { id: 'c', entry: 'main.ember', files: { 'main.ember': MAIN, 'util.ember': UTIL } };
  const b = EP.CartFiles.bundleOf(proj);
  assert(b.text.indexOf('// --- begin import: util.ember ---') >= 0 && b.text.indexOf('fn helper') > 0 && b.text.indexOf('fn start') > 0, 'both files are in it');
  const back = EP.CartBundle.split(b.text, 'main.ember');
  assert(back.split, 'the markers balance');
  eq([back.files['main.ember'], back.files['util.ember']], [MAIN, UTIL], 'splitting gives the files back');
  const one = EP.CartFiles.bundleOf({ id: 'c', entry: 'main.ember', files: { 'main.ember': MAIN } });
  eq(one.text, MAIN, 'one file: the text itself');
  const bad = EP.CartFiles.bundleOf({ id: 'c', entry: 'main.ember', files: { 'main.ember': 'import "nope.ember";\nfn a() {}\n', 'util.ember': UTIL } });
  assert(bad.ok === false && bad.text.indexOf('fn a') > 0, 'a broken import still yields text, flagged not ok');
});
section('one file again after two: no path stays on the symbols, and a tune can be updated', () => {
  useCart('main.ember', { 'main.ember': MAIN, 'util.ember': UTIL });
  Sym.indexFor(MAIN);
  Sym.setCartSource(null);
  const one = Sym.indexFor(MAIN);
  assert(one.path === undefined && one.syms.every((s) => s.path === undefined), 'the same text, one file: no symbol has a path');
  const probe = musicPage({ 'main.ember': '', 'util.ember': '' }, 'main.ember');
  const M = probe.M, t = M.parse(M.print(M.generate({ name: 'dusk', key: 5, mode: 6, mood: 'calm', tps: 10, bars: 2, seed: 3, drums: false, arp: true, lw: 1, lv: 7 }))).tune;
  const src = 'import "util.ember";\n' + M.print(t) + '\nfn tune_dusk() {\n}\n';
  useCart('main.ember', { 'main.ember': src, 'util.ember': UTIL });
  Sym.indexFor(src);
  Sym.setCartSource(null);
  const plan = M.planInsert(M.print(t) + '\n', 0, t, { start: false, sym: Sym.indexFor(M.print(t) + '\n') });
  assert(plan.ok, 'Update in code after the cart went back to one file: ' + JSON.stringify(plan).slice(0, 160));
});
section('the cart key changes when a file is added, renamed or deleted', () => {
  const files = { 'main.ember': MAIN, 'util.ember': UTIL };
  useCart('main.ember', files);
  const k0 = Sym.cartKey();
  assert(Sym.cartKey() === k0, 'stable while nothing changes');
  Sym.indexFor(MAIN);
  files['extra.ember'] = 'fn extra() {}\n';
  const k1 = Sym.cartKey();
  assert(k1 !== k0 && Sym.indexFor(MAIN).byName.has('extra'), 'a new file');
  delete files['util.ember'];
  const k2 = Sym.cartKey();
  assert(k2 !== k1 && !Sym.indexFor(MAIN).byName.has('helper'), 'a deleted file');
  files['util2.ember'] = UTIL;
  assert(Sym.cartKey() !== k2 && Sym.indexFor(MAIN).byName.get('helper').path === 'util2.ember', 'a renamed file');
  Sym.setCartSource(null);
});
section('the sprite notes follow @on_reload across files', () => {
  const Sp = EP.Sprite;
  const main = 'import "art.ember";\n@on_reload\nfn reloaded() {\n    load_sprites();\n}\n@on_tick\nfn tick() {\n}\n';
  const art = 'fn load_sprites() {\n    \n}\nfn other() {\n}\n';
  useCart('art.ember', { 'main.ember': main, 'art.ember': art });
  const idx = Sym.indexFor(art);
  eq(Array.from(Sp.reachable(idx)).sort(), ['load_sprites', 'reloaded'], 'reachable from the @on_reload of main.ember, through its call into art.ember');
  const blocks = Sp.scanAll(art, idx.toks);
  const hl = hlOf(art);
  const plan = Sp.insertPlan(art, art.indexOf('    \n') + 4, hl, idx, blocks, null, 8, 8, null, 255, {});
  const notes = (plan.options || []).reduce((a, o) => a.concat(o.notes), []);
  assert(plan.options && plan.options.length && !notes.some((n) => /no @on_reload|does not run from @on_reload/.test(n)), 'New in art.ember gives no @on_reload warning: ' + JSON.stringify(plan).slice(0, 300));
  const art2 = 'fn load_sprites() {\n    \n}\nfn other() {\n    \n}\n';
  useCart('art.ember', { 'main.ember': main, 'art.ember': art2 });
  const idx2 = Sym.indexFor(art2);
  const plan2 = Sp.insertPlan(art2, art2.lastIndexOf('    \n') + 4, hlOf(art2), idx2, [], null, 8, 8, null, 255, {});
  assert((plan2.options || []).some((o) => o.notes.some((n) => /other does not run from @on_reload/.test(n))), 'a function nothing reloads is still reported: ' + JSON.stringify(plan2).slice(0, 300));
  Sym.setCartSource(null);
});
section('the index of four files with 4,000 lines in all (the plan asks for 5 ms; printed, guarded at 50)', () => {
  const files = {};
  const body = (k) => { let t = ''; for (let i = 0; i < 112; i++) t += '// doc ' + i + '\nfn f' + k + '_' + i + '(a: i64, b: i64) -> i64 {\n    let s: i64 = a + b;\n    return s * ' + i + ';\n}\nconst C' + k + '_' + i + ': i64 = ' + i + ';\nglobal g' + k + '_' + i + ': i64 = 0;\nstruct S' + k + '_' + i + ' { x: i64, y: i64 }\n\n'; return t; };
  const names = ['main.ember', 'a.ember', 'b.ember', 'c.ember'];
  names.forEach((n, k) => { files[n] = body(k); });
  const lines = names.reduce((s, n) => s + files[n].split('\n').length, 0);
  assert(lines >= 4000, 'fixture has ' + lines + ' lines');
  for (let w = 0; w < 30; w++) { useCart('main.ember', files); Sym.indexFor(files['main.ember'] + ' '.repeat(w)); }
  const cold = [], warm = [];
  for (let r = 0; r < 25; r++) {
    const f2 = Object.assign({}, files); names.forEach((n) => { f2[n] = files[n] + '// ' + r + n + '\n'; });
    useCart('main.ember', f2);
    let t0 = performance.now(); Sym.indexFor(f2['main.ember']); cold.push(performance.now() - t0);
    const f3 = Object.assign({}, f2, { 'main.ember': f2['main.ember'] + 'x' });
    useCart('main.ember', f3);
    t0 = performance.now(); Sym.indexFor(f3['main.ember']); warm.push(performance.now() - t0);
  }
  cold.sort((a, b) => a - b); warm.sort((a, b) => a - b);
  const med = (a) => a[a.length >> 1].toFixed(2);
  // like every timing in this gate the 5 ms of the plan is information: other jobs share the machine. The bound is only a guard against a slowdown by an order of magnitude.
  console.log('   index of 4 files, ' + lines + ' lines (25 runs, load ' + os.loadavg()[0].toFixed(1) + '): all four rebuilt min ' + cold[0].toFixed(2) + ' median ' + med(cold) + ' max ' + cold[cold.length - 1].toFixed(2) +
    ' ms; one edited file min ' + warm[0].toFixed(2) + ' median ' + med(warm) + ' max ' + warm[warm.length - 1].toFixed(2) + ' ms');
  assert(cold[0] <= 50, 'rebuilding all four files takes ' + cold[0].toFixed(2) + ' ms at best');
  assert(warm[0] <= 50, 'an edit takes ' + warm[0].toFixed(2) + ' ms at best');
});

console.log(failures ? 'ide_cart_files_test: FAIL' : 'ide_cart_files_test: PASS');
process.exit(failures ? 1 : 0);
