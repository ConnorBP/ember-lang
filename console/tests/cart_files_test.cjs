#!/usr/bin/env node
// cart_files_test.cjs <REPO> [module.js ...]
// The F0 seam of web/console/cart_files.js: a cart is a project, a one-file project is sent as is with an identity map; more files go through the bundler, each load result
// carries its own line map, and the live map is the one of the last load that installed a build. The module sections
// also prove the compile input is byte-identical to the cart source for the shipped carts.
'use strict';
const fs = require('fs');
const path = require('path');
const CT = require('./cart_text.cjs');

const REPO = path.resolve(process.argv[2] || '.');
const MODULES = process.argv.slice(3).map((m) => path.resolve(m));
const CF = require(path.join(REPO, 'web', 'console', 'cart_files.js'));
const B = require(path.join(REPO, 'web', 'console', 'cart_bundle.js'));
const CARTS = path.join(REPO, 'console', 'carts');

let failures = 0;
function eq(a, b, what) { const x = JSON.stringify(a), y = JSON.stringify(b); if (x !== y) throw new Error(what + ': got ' + x + ', want ' + y); }
function assert(c, what) { if (!c) throw new Error(what); }
function ok(name) { console.log('ok ' + name); }
function fail(name, e) { failures++; console.log('FAIL ' + name + ': ' + String((e && e.message) || e).slice(0, 900)); }
function section(name, fn) { try { fn(); ok(name); } catch (e) { fail(name, e); } }
async function asection(name, fn) { try { await fn(); ok(name); } catch (e) { fail(name, e); } }

const enc = new TextEncoder();
const row = (kind, line, col, msg) => ({ kind, line, col: col || 0, msg: msg || kind });
const MAIN = 'import "lib.ember";\n@on_tick\nfn tick() {\n  helper();\n}\n';
const twoFiles = (lib) => ({ id: 'c', entry: 'main.ember', files: { 'main.ember': MAIN, 'lib.ember': lib } });
const sendWith = (rc, diag) => () => ({ rc, diag });

section('a cart is a project with one entry file', () => {
  const p = CF.project('hello', 'fn x() {}\n');
  eq(p, { id: 'hello', entry: 'main.ember', files: { 'main.ember': 'fn x() {}\n' } }, 'project');
  assert(B.validName(p.entry), 'the entry name is a valid cart file name');
});

section('one file is sent verbatim, with an identity map', () => {
  for (const text of ['', 'fn a() {}', 'fn a() {}\n', 'a\n\n\nb\n', '\n', 'x\r\ny\r\n', 'import "main.ember";\nfn a() {}', 'import "x.ember";\nfn a() {}', 'import "x.ember";\r\nfn a() {}\r\n']) {
    const b = CF.bundleOf(CF.project('c', text));
    eq(b.text, text, 'text ' + JSON.stringify(text));
    for (let l = 1; l <= B.splitLines(text).length; l++) eq(B.lookup(b.map, l), { path: 'main.ember', line: l }, 'line ' + l);
  }
});

section('mapRows: file coordinates, line 0 against the entry, past the end continues the last segment', () => {
  const b = CF.bundleOf(twoFiles('// c\nfn helper() {\n}\n'));
  const rows = CF.mapRows([row('sema', 3, 5), row('sema', 0, 0), row('warn', 1, 1), row('parse', 99, 2)], b.map, 'main.ember');
  eq(rows.map((r) => [r.path, r.line, r.col]), [['lib.ember', 2, 5], ['main.ember', 0, 0], ['main.ember', 1, 1], ['main.ember', 95, 2]], 'rows');
  eq(rows[0].msg, 'sema', 'msg kept');
  eq(CF.mapRows([row('load', 4, 1)], [], 'main.ember').map((r) => [r.path, r.line]), [['main.ember', 4]], 'no map');
});

section('each load result carries the map of the bundle it sent', () => {
  const s = CF.seam(), sent = [];
  const send = (rc, diag) => (t) => { sent.push(t); return { rc, diag }; };
  const a = s.load(twoFiles('// c\nfn helper() {\n}\n'), send(-1, [row('sema', 3, 1)]));
  const b = s.load(CF.project('c', 'fn x() {}\n'), send(-1, [row('sema', 1, 1)]));
  eq(a.diag[0].path + ':' + a.diag[0].line, 'lib.ember:2', 'first result keeps its own map');
  eq(b.diag[0].path + ':' + b.diag[0].line, 'main.ember:1', 'second result');
  assert(a.map !== b.map && a.map.length > b.map.length, 'two maps');
  assert(sent[0].startsWith('// --- begin import: lib.ember ---\n'), 'the first bundle has the markers');
  assert(sent[1] === 'fn x() {}\n', 'the second is the file itself');
});

section('rc 0 and 1 set lastGood and live; rc -1 changes neither; rc -2 sets live only', () => {
  const s = CF.seam();
  eq([s.lastGood, s.live], [null, null], 'start');
  const good = s.load(twoFiles('// c\nfn helper() {\n}\n'), sendWith(0, []));
  eq(s.lastGood, { text: good.text, map: good.map }, 'rc 0 lastGood');
  assert(s.live === good.map, 'rc 0 live');
  const bad3 = s.load(CF.project('c', 'a\nb\nfn x( {\n'), sendWith(-1, [row('parse', 3, 6)]));
  eq([bad3.diag[0].path, bad3.diag[0].line], ['main.ember', 3], 'a failed result maps its rows through its own map, not live');
  const bad = s.load(CF.project('c', 'fn x( {\n'), sendWith(-1, [row('parse', 1, 6)]));
  assert(s.live === good.map && s.lastGood.map === good.map, 'a failed edit keeps the live map and lastGood');
  eq(s.whereLive(3), { path: 'lib.ember', line: 2 }, 'a trap line still maps through the running build');
  assert(bad.map !== good.map, 'the failed result has its own map');
  const swap = s.load(CF.project('c', 'fn y() {}\n'), sendWith(1, []));
  assert(s.live === swap.map && s.lastGood.text === swap.text, 'rc 1');
  const declined = s.load(twoFiles('// d\nfn helper() {\n}\n'), sendWith(-2, []));
  assert(s.live === declined.map, 'rc -2 installed a build: live follows');
  assert(s.lastGood.text === swap.text, 'rc -2 is not a last good build');
});

section('a send that throws leaves the state alone', () => {
  const s = CF.seam();
  const good = s.load(CF.project('c', 'fn x() {}\n'), sendWith(0, []));
  let threw = false;
  try { s.load(twoFiles('// c\n'), () => { throw new Error('abort'); }); } catch (e) { threw = true; }
  assert(threw && s.live === good.map && s.lastGood.map === good.map, 'state kept');
});

section('loadBuilt resends a stored bundle with its own map (reboot)', () => {
  const s = CF.seam();
  const good = s.load(twoFiles('// c\nfn helper() {\n}\n'), sendWith(0, []));
  const again = s.loadBuilt(s.lastGood, 'main.ember', sendWith(-2, [row('trap', 3, 1)]));
  assert(again.map === good.map, 'the stored map is reused, the bundle is not bundled again');
  eq(again.diag[0].path + ':' + again.diag[0].line, 'lib.ember:2', 'rows through the stored map');
  assert(s.live === good.map, 'live');
});

section('cold load: the draft fails, the original runs; the draft rows show against the draft map', () => {
  const s = CF.seam();
  const orig = CF.project('c', 'fn tick() {}\n');
  const bad = s.load(twoFiles('// c\nfn helper( {\n}\n'), sendWith(-1, [row('parse', 3, 11)]));
  const good = s.load(orig, sendWith(0, []));
  assert(s.live === good.map, 'live is the original now');
  eq([bad.diag[0].path, bad.diag[0].line], ['lib.ember', 2], 'the draft row, through the draft map');
  eq(s.whereLive(1), { path: 'main.ember', line: 1 }, 'a later trap maps through the original');
  eq(CF.mapRows(bad.diag, good.map, 'main.ember')[0].path, 'main.ember', 'the original map would have put the row in the wrong file');
});

section('a bundle with an import error is not sent: rc -1, the bundler rows, nothing installed', () => {
  const s = CF.seam(), sent = [];
  const good = s.load(twoFiles('// c\nfn helper() {\n}\n'), sendWith(0, []));
  const r = s.load({ id: 'c', entry: 'main.ember', files: { 'main.ember': 'import "gone.ember";\nfn a() {}\n', 'x.ember': '' } }, (t) => { sent.push(t); return { rc: 0, diag: [] }; });
  eq(sent.length, 0, 'ec_load not called');
  eq([r.rc, r.diag.length, r.diag[0].kind, r.diag[0].path, r.diag[0].line], [-1, 1, 'import', 'main.ember', 1], 'the row is on the import line');
  assert(s.live === good.map && s.lastGood.map === good.map, 'live and lastGood untouched');
});

section('a cycle warning joins the rows of a sent result, in file coordinates', () => {
  const proj = { id: 'c', entry: 'main.ember', files: { 'main.ember': 'import "a.ember";\n', 'a.ember': 'import "main.ember";\nfn f() {}\n' } };
  const r = CF.seam().load(proj, sendWith(0, [row('warn', 1, 1, 'core warning')]));
  eq(r.rc, 0, 'rc');
  eq(r.diag.map((d) => d.kind + ':' + d.path + ':' + d.line), ['warn:main.ember:1', 'warn:a.ember:1'], 'core row mapped, bundler row appended');
});

section('importRefs and retarget: only imports that start in code, one line each', () => {
  const t = 'import "a.ember";\n/* import "a.ember";\n*/\nlet s = "x";\n  import  "a.ember" ;\nimport "b.ember";\r\nimport "a.ember";\r\n';
  eq(B.importRefs(t).map((r) => r.line + r.name), ['1a.ember', '5a.ember', '6b.ember', '7a.ember'], 'refs');
  const r = B.retarget(t, 'a.ember', 'c-d.ember');
  eq(r.count, 3, 'count');
  eq(r.text, 'import "c-d.ember";\n/* import "a.ember";\n*/\nlet s = "x";\n  import  "c-d.ember" ;\nimport "b.ember";\r\nimport "c-d.ember";\r\n', 'text');
  eq(B.retarget('fn a() {}\n', 'a.ember', 'b.ember'), { text: 'fn a() {}\n', count: 0 }, 'no match, same text');
  eq(B.retarget('import "a.ember";', 'a.ember', 'b$&.ember').text, 'import "b$&.ember";', 'replacement is literal');
});

async function moduleSections(modPath) {
  const tag = ' [' + path.basename(modPath) + ']';
  const M = await require(modPath)();
  const parse = (text) => text.split('\n').filter(Boolean).map((r) => { const a = r.split('\t'); return row(a[0], +a[1] || 0, +a[2] || 0, a.slice(3).join(' ')); });
  const diagNow = () => parse(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
  const received = [];
  const send = (flags) => (text) => {
    const bytes = enc.encode(text), p = M._ec_src_buffer(bytes.length);
    M.HEAPU8.set(bytes, p);
    received.push(Buffer.from(M.HEAPU8.subarray(p, p + bytes.length)));
    const rc = M._ec_load(bytes.length, flags);
    return { rc, diag: diagNow() };
  };
  for (const id of ['hello', 'last_ember', 'homefire', 'warmlings', 'ridge_run', 'mosskeep', 'iron_crater', 'ember_pong', 'cinder_run', 'ember_pinball', 'blaze_maze', 'steamworks', 'tidewatch', 'sunward', 'updraft', 'cairnlight', 'glasskey_hall', 'lantern_wall', 'spire_flight', 'romis_castle', 'wyrm_grid', 'lantern_cross', 'kiln_stack', 'drift_rock', 'prism_break', 'room_404', 'wildfire_karts', 'ember_brawl']) {
    await asection(id + ': ec_load receives exactly the cart source' + tag, () => {
      const file = fs.readFileSync(path.join(CARTS, id + '.ember'));
      let src = null;
      for (let i = 0; i < M._ec_cart_count(); i++) {
        if (M.UTF8ToString(M._ec_cart_name_ptr(i), M._ec_cart_name_len(i)) === id) src = CT.cartSource(M, i, REPO);
      }
      assert(src !== null && Buffer.from(src, 'utf8').equals(file), 'the embedded cart is the file');
      received.length = 0;
      const r = CF.seam().load(CF.project(id, src), send(1));
      eq(r.rc, 0, 'rc');
      assert(received.length === 1 && received[0].equals(Buffer.from(src, 'utf8')), 'bytes differ from the source');
    });
  }
  await asection('a real trap in an imported file maps to that file' + tag, () => {
    const s = CF.seam();
    const proj = twoFiles('// c\nfn helper() {\n  let z: i32 = 0;\n  let a: i32 = 1 / z;\n}\n');
    const r = s.load(proj, send(1));
    eq(r.rc, 0, 'rc'); M._ec_tick(0);
    eq(M._ec_stat(12) !== 0, true, 'trapped');
    const line = M._ec_stat(11);
    assert(line > 4, 'the core line is the bundle line (' + line + ')');
    eq(s.whereLive(line), { path: 'lib.ember', line: 4 }, 'trap line');
  });
  await asection('a failed edit keeps the live map, so a later trap maps through the running build' + tag, () => {
    const s = CF.seam();
    s.load(twoFiles('// c\nfn helper() {\n  let z: i32 = 0;\n  let a: i32 = 1 / z;\n}\n'), send(1));
    const bad = s.load(CF.project('c', 'fn x( {\n'), send(0));
    eq(bad.rc, -1, 'rc');
    M._ec_tick(0);
    eq(s.whereLive(M._ec_stat(11)), { path: 'lib.ember', line: 4 }, 'trap through the live map');
    eq([bad.diag[0].path, bad.diag[0].line], ['main.ember', 1], 'the error row against the new one-file text');
  });
  await asection('a compile error in an imported file maps to that file' + tag, () => {
    const r = CF.seam().load(twoFiles('// c\nfn helper() {\n  let x: i32 = nope;\n}\n'), send(1));
    eq(r.rc, -1, 'rc');
    const d = r.diag.find((x) => x.kind === 'sema'); assert(d, 'no sema row: ' + JSON.stringify(r.diag));
    eq([d.path, d.line], ['lib.ember', 3], 'sema row');
  });
}

(async () => {
  for (const m of MODULES) {
    try { await moduleSections(m); } catch (e) { fail('module ' + path.basename(m), (e && e.stack) || e); }
  }
  console.log('cart_files_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
})();
