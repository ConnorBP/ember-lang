#!/usr/bin/env node
// cart_bundle_test.cjs <REPO> [module.js ...] [--native BIN] [--write-expected]
// The CI gate compares the bundler with fixtures/bundle/<case>/expected.txt, written by the compiler's own
// resolve_imports. To re-check those against the compiler locally:
//   c++ -std=c++17 -I src console/tests/import_diff_harness.cpp src/import.cpp -o build/import_diff
//   node console/tests/cart_bundle_test.cjs . web/console/ember_console.js --native build/import_diff
// The comparison drops marker lines and normalises the final newline; --write-expected regenerates the files.
'use strict';
const fs = require('fs');
const os = require('os');
const path = require('path');
const cp = require('child_process');

const argv = process.argv.slice(2);
let NATIVE = null, WRITE = false;
const pos = [];
for (let i = 0; i < argv.length; i++) {
  if (argv[i] === '--native') NATIVE = path.resolve(argv[++i]);
  else if (argv[i] === '--write-expected') WRITE = true;
  else pos.push(argv[i]);
}
if (pos.length < 1) { console.error('usage: cart_bundle_test.cjs <REPO> [module.js ...] [--native BIN] [--write-expected]'); process.exit(2); }
const REPO = path.resolve(pos[0]);
const MODULES = pos.slice(1).map((m) => path.resolve(m));
const B = require(path.join(REPO, 'web', 'console', 'cart_bundle.js'));
const tidy = require('../../tools/test_tmp/tidy.cjs');
const FIX = path.join(REPO, 'console', 'tests', 'fixtures', 'bundle');

let failures = 0;
function ok(name, extra) { console.log('ok ' + name + (extra ? ' ' + extra : '')); }
function fail(name, detail) { failures++; const d = String(detail); console.log('FAIL ' + name + ': ' + (d.length > 900 ? d.slice(0, 900) + ' ...[cut]' : d)); }
function section(name, fn) {
  try { const r = fn(); ok(name, typeof r === 'string' ? r : ''); } catch (e) { fail(name, (e && e.message) || String(e)); }
}
async function asection(name, fn) {
  try { const r = await fn(); ok(name, typeof r === 'string' ? r : ''); } catch (e) { fail(name, (e && e.message) || String(e)); }
}
function eq(a, b, what) {
  const x = JSON.stringify(a), y = JSON.stringify(b);
  if (x !== y) throw new Error((what ? what + ': ' : '') + 'got ' + x.slice(0, 400) + ' want ' + y.slice(0, 400));
}
const sortKeys = (o) => { const x = {}; for (const k of Object.keys(o).sort()) x[k] = o[k]; return x; };
function assert(c, what) { if (!c) throw new Error(what); }
const bun = (files, entry) => B.bundle({ files, entry: entry || 'main.ember' });
const errRows = (r) => r.rows.filter((x) => x.kind === 'import');

// ---- identity ----
section('identity: the shipped carts come out byte for byte', () => {
  const dir = path.join(REPO, 'console', 'carts');
  const names = fs.readdirSync(dir).filter((n) => n.endsWith('.ember')).sort();
  const BUNDLED = require('./bundled_games.cjs');
  assert(names.length === BUNDLED.carts, 'console/carts has ' + names.length + ' carts, console/tests/bundled_games.txt says ' + BUNDLED.games + ' games + launcher: change the number in that file');
  for (const n of names) {
    const buf = fs.readFileSync(path.join(dir, n));
    const r = bun({ 'main.ember': buf.toString('utf8') });
    assert(r.ok && r.rows.length === 0, n + ': rows ' + JSON.stringify(r.rows));
    assert(Buffer.from(r.text, 'utf8').equals(buf), n + ': text differs');
    eq(r.bytes, buf.length, n + ' bytes');
    const hasDir = fs.existsSync(path.join(dir, n.replace(/\.ember$/, '')));   // a cart kept as a directory ships as its bundle: marker comments, no import lines
    assert(/--- (begin|end) import|import skipped/.test(r.text) === hasDir, n + ': marker lines iff the cart is a directory (' + hasDir + ')');
    eq(r.included, ['main.ember'], n + ' included');
  }
  return names.join(' ');
});
section('identity: no final newline, CRLF and an empty file are left alone', () => {
  for (const t of ['fn a() {\n}', 'fn a() {\r\n}\r\n', '', '\n', 'x\n\n\n']) {
    const r = bun({ 'main.ember': t });
    eq(r.text, t, JSON.stringify(t)); eq(r.map.length === 0 ? 0 : 1, t === '' ? 0 : 1, 'map');
  }
});
section('identity: the map of a one file cart is one segment', () => {
  const t = 'a\nb\nc\n';
  const r = bun({ 'main.ember': t });
  eq(r.map, [{ bundleLine: 1, path: 'main.ember', fileLine: 1, count: 3 }], 'map');
  eq(B.lookup(r.map, 3), { path: 'main.ember', line: 3 }, 'line 3');
  eq(bun({ 'main.ember': 'a\nb' }).map, [{ bundleLine: 1, path: 'main.ember', fileLine: 1, count: 2 }], 'no final newline counts the last line');
});

// ---- the scanner: an import is honoured only on a line that starts in code ----
section('scanner: block comment, raw string, plain string and f-string lines are not imports', () => {
  const main = fs.readFileSync(path.join(FIX, 'not_in_code', 'main.ember'), 'utf8');
  const r = bun({ 'main.ember': main, 'a.ember': 'fn fa() {\n}\n' });
  assert(r.ok, JSON.stringify(r.rows));
  eq(r.text.split('\n').filter((l) => /^\/\/ --- begin import/.test(l)).length, 1, 'begin markers');
  eq(r.text.split('\n').filter((l) => l === 'import "a.ember";').length, 4, 'the four text lines stay');
});
section('scanner: the state carries over comments, strings and f-strings like src/import.cpp', () => {
  const st = (s) => { const x = B.newScan(); for (const l of s.split('\n')) B.scanLine(l, x); return x; };
  eq(st('/* a').mode, 1, 'block'); eq(st('/* a */ b').mode, 0, 'closed'); eq(st('// /* x').mode, 0, 'line comment');
  eq(st('let s = r"""abc').mode, 3, 'raw'); eq(st('let s = r"""abc"""').mode, 0, 'raw closed');
  eq(st('let s = "abc\\').mode, 2, 'plain string with a trailing backslash'); eq(st('let s = "a\\"b"').mode, 0, 'escaped quote');
  eq(st('f"{a} {').mode, 4, 'f-string open'); eq(st('f"{a}"').mode, 0, 'f-string closed'); eq(st('f"{{ x"').mode, 0, 'doubled brace');
  eq(st('f"{ "}" }"').mode, 0, 'a nested string holds a brace'); eq(st('xr"""').mode, 2, 'a r prefix inside a word is not a raw string, the quotes start a string');
  eq(st('buf"').mode, 2, 'f/r inside an identifier is no prefix');
});
section('scanner: the import line pattern is the compiler regex', () => {
  const f = { 'main.ember': '', 'a.ember': 'x\n' };
  const imp = (line) => bun(Object.assign({}, f, { 'main.ember': line + '\n' })).included.length === 2;
  assert(imp('import "a.ember";'), 'plain'); assert(imp('   import   "a.ember"   ;  '), 'spaces'); assert(!imp('\timport"a.ember";'), 'no space before the quote');
  assert(imp('import "a.ember";\r'), 'CR at the end');
  assert(!imp('import "a.ember"; // c'), 'trailing comment'); assert(!imp('x import "a.ember";'), 'text before'); assert(!imp('import "a.ember"'), 'no semicolon');
  assert(!imp('import "";'), 'empty name'); assert(!imp('importa "a.ember";'), 'import glued to the name');
});

// ---- markers, include-once, cycles ----
section('markers: begin, lines, end, and the page-only skip line', () => {
  const r = bun({ 'main.ember': 'import "u.ember";\nimport "u.ember";\nfn m() {\n}\n', 'u.ember': 'fn u() {\n}\n' });
  eq(r.text, '// --- begin import: u.ember ---\nfn u() {\n}\n// --- end import: u.ember ---\n// --- import skipped (already included): u.ember ---\nfn m() {\n}\n');
  assert(r.ok && r.rows.length === 0, 'rows ' + JSON.stringify(r.rows));
  eq(r.included, ['main.ember', 'u.ember'], 'included');
  eq(r.bytes, Buffer.byteLength(r.text), 'bytes');
});
section('include-once across nesting', () => {
  const r = bun({ 'main.ember': 'import "a.ember";\nimport "b.ember";\n', 'a.ember': 'import "b.ember";\nA\n', 'b.ember': 'B\n' });
  eq(r.text, '// --- begin import: a.ember ---\n// --- begin import: b.ember ---\nB\n// --- end import: b.ember ---\nA\n// --- end import: a.ember ---\n// --- import skipped (already included): b.ember ---\n');
});
section('cycles are skipped with a warning row on the import line', () => {
  const r = bun({ 'main.ember': 'import "a.ember";\n', 'a.ember': 'x\nimport "main.ember";\nimport "a.ember";\ny\n' });
  assert(r.ok, 'a cycle is not an error');
  eq(r.rows.map((x) => [x.kind, x.path, x.line]), [['warn', 'a.ember', 2], ['warn', 'a.ember', 3]], 'warning rows');
  eq(r.text, '// --- begin import: a.ember ---\nx\n// --- import skipped (already included): main.ember ---\n// --- import skipped (already included): a.ember ---\ny\n// --- end import: a.ember ---\n');
});
section('rows: at most 50 of each kind, then one closing row with the count', () => {
  const cycles = bun({ 'main.ember': 'import "a.ember";\n', 'a.ember': 'import "a.ember";\n'.repeat(15000) });
  assert(cycles.ok, 'cycles stay warnings');
  assert(cycles.rows.length === 51, 'rows ' + cycles.rows.length);
  eq(cycles.rows[50].msg, 'and 14950 more import cycles', 'closing row');
  const broken = bun({ 'main.ember': 'import "n.ember";\n'.repeat(30000) });
  assert(!broken.ok, 'a dropped import row still fails the bundle');
  assert(broken.rows.length === 51 && broken.rows[50].kind === 'import', 'broken rows ' + broken.rows.length);
});
section('depth: 64 nested imports are allowed, 65 are an error', () => {
  const chain = (n) => { const f = { 'main.ember': 'import "f1.ember";\n' }; for (let i = 1; i <= n; i++) f['f' + i + '.ember'] = i < n ? 'import "f' + (i + 1) + '.ember";\n' : 'x\n'; return f; };
  const r64 = bun(chain(64));
  assert(r64.ok, '64 deep: ' + JSON.stringify(r64.rows));
  const r65 = bun(chain(65));
  eq(errRows(r65).map((x) => [x.path, x.line]), [['f64.ember', 1]], '65 deep error row');
  assert(/64 levels/.test(errRows(r65)[0].msg), 'message names the limit');
});
section('limits: kMaxSourceBytes pass, one more fails with the bytes per file', () => {
  const core = fs.readFileSync(path.join(REPO, 'console', 'core', 'ember_console.hpp'), 'utf8');
  eq(B.MAX_BYTES, Number(/kMaxSourceBytes = (\d+);/.exec(core)[1]), 'MAX_BYTES matches the core');
  const pad = (n) => ('//' + 'x'.repeat(n - 3) + '\n');
  const exact = bun({ 'main.ember': pad(B.MAX_BYTES) });
  assert(exact.ok && exact.bytes === B.MAX_BYTES, 'exact: ' + exact.bytes);
  const over = bun({ 'main.ember': pad(B.MAX_BYTES + 1) });
  assert(!over.ok && over.bytes === B.MAX_BYTES + 1, 'over');
  // fits alone, not with the begin/end markers
  const lib = pad(B.MAX_BYTES - 40 - 2);
  const two = bun({ 'main.ember': 'import "lib.ember";\n', 'lib.ember': lib });
  assert(!two.ok, 'markers push it over: ' + two.bytes);
  const e = errRows(two)[0];
  assert(e.path === 'main.ember' && new RegExp(B.MAX_BYTES + ' byte limit').test(e.msg) && /lib\.ember \d+/.test(e.msg) && /main\.ember \d+/.test(e.msg), e.msg);
  // multi byte characters count as bytes
  eq(bun({ 'main.ember': '// \u00e9\u20ac\n' }).bytes, 3 + 2 + 3 + 1, 'utf8 bytes');
});
section('CRLF is normalised on import, a final newline is added', () => {
  const r = bun({ 'main.ember': 'import "a.ember";\nz\n', 'a.ember': 'one\r\ntwo\r\nthree' });
  eq(r.text, '// --- begin import: a.ember ---\none\ntwo\nthree\n// --- end import: a.ember ---\nz\n');
  assert(r.text.indexOf('\r') < 0, 'no CR');
});
section('a file that ends inside a block comment or raw string is an import row', () => {
  for (const [body, what] of [['/* never closed\n', 'block'], ['let s = r"""abc\n', 'raw']]) {
    const r = bun({ 'main.ember': 'x\nimport "a.ember";\nfn m() {}\n', 'a.ember': body });
    eq(errRows(r).map((x) => [x.path, x.line]), [['main.ember', 2]], what);
    assert(/ends inside a block comment or raw string/.test(errRows(r)[0].msg), what);
  }
  assert(bun({ 'main.ember': 'import "a.ember";\n', 'a.ember': '/* ok */\nr"""x"""\n' }).ok, 'closed ones are fine');
});
section('names: flat [a-z0-9_-]+.ember, missing files, the entry', () => {
  for (const bad of ['sub/x.ember', '../x.ember', 'X.ember', 'x.em', 'x y.ember', '/x.ember', 'x.ember ']) {
    const r = bun({ 'main.ember': 'import "' + bad + '";\n' });
    eq(errRows(r).map((x) => [x.path, x.line]), [['main.ember', 1]], 'bad name ' + bad);
  }
  const miss = bun({ 'main.ember': 'x\nimport "gone.ember";\n' });
  eq(errRows(miss).map((x) => [x.path, x.line]), [['main.ember', 2]], 'missing'); assert(/no such file/.test(errRows(miss)[0].msg), 'msg');
  const toString = bun({ 'main.ember': 'import "constructor.ember";\n' });
  assert(!toString.ok, 'a name from Object.prototype is not a file');
  assert(!bun({ 'util.ember': 'x\n' }).ok, 'no entry file'); assert(!bun({ 'main.ember': 'x' }, 'Main.ember').ok, 'bad entry name');
  assert(B.validName('a-b_9.ember') && !B.validName('a.ember.ember') && !B.validName('.ember') && !B.validName('a.ember\n'), 'validName');
});
section('deterministic: the same files give the same bytes', () => {
  const f = { 'main.ember': 'import "a.ember";\nimport "b.ember";\n', 'a.ember': 'A\n', 'b.ember': 'B\n' };
  eq(bun(f).text, bun(JSON.parse(JSON.stringify(f))).text);
  const g = { 'b.ember': 'B\n', 'a.ember': 'A\n', 'main.ember': f['main.ember'] };
  eq(bun(g).text, bun(f).text, 'key order does not matter');
});

// ---- the line map ----
section('map: marker lines map to the import line, bodies to their own lines, nested files too', () => {
  const r = bun({ 'main.ember': 'm1\nimport "a.ember";\nm3\nimport "b.ember";\nm5\n', 'a.ember': 'a1\nimport "b.ember";\na3\n', 'b.ember': 'b1\nb2\n' });
  const want = [
    ['m1', 'main.ember', 1], ['// --- begin import: a.ember ---', 'main.ember', 2], ['a1', 'a.ember', 1],
    ['// --- begin import: b.ember ---', 'a.ember', 2], ['b1', 'b.ember', 1], ['b2', 'b.ember', 2],
    ['// --- end import: b.ember ---', 'a.ember', 2], ['a3', 'a.ember', 3], ['// --- end import: a.ember ---', 'main.ember', 2],
    ['m3', 'main.ember', 3], ['// --- import skipped (already included): b.ember ---', 'main.ember', 4], ['m5', 'main.ember', 5]];
  const lines = r.text.split('\n'); lines.pop();
  eq(lines.length, want.length, 'line count');
  want.forEach((w, i) => { eq(lines[i], w[0], 'text ' + (i + 1)); eq(B.lookup(r.map, i + 1), { path: w[1], line: w[2] }, 'line ' + (i + 1)); });
  eq(B.lookup(r.map, 0), null, 'line 0'); eq(B.lookup(r.map, want.length + 1), null, 'past the end'); eq(B.lookup(r.map, -3), null, 'negative');
  for (let i = 1; i < r.map.length; i++) assert(r.map[i].bundleLine === r.map[i - 1].bundleLine + r.map[i - 1].count, 'segments are contiguous and sorted');
});
section('map: an empty imported file and a big file', () => {
  const r = bun({ 'main.ember': 'import "e.ember";\nz\n', 'e.ember': '' });
  eq(r.text, '// --- begin import: e.ember ---\n// --- end import: e.ember ---\nz\n');
  eq([1, 2, 3].map((l) => B.lookup(r.map, l)), [{ path: 'main.ember', line: 1 }, { path: 'main.ember', line: 1 }, { path: 'main.ember', line: 2 }]);
  const big = []; for (let i = 0; i < 5000; i++) big.push('l' + i);
  const r2 = bun({ 'main.ember': 'import "b.ember";\n', 'b.ember': big.join('\n') + '\n' });
  eq(B.lookup(r2.map, 2 + 4321), { path: 'b.ember', line: 4322 }); eq(r2.map.length, 3, 'three segments');
});

// ---- split ----
const SAMPLE = { 'main.ember': 'import "a.ember";\nimport "b.ember";\nimport "a.ember";\n@on_tick\nfn tick() {\n}\n', 'a.ember': 'import "b.ember";\nfn fa() {\n}\n', 'b.ember': 'fn fb() {\n}\n' };
section('split: a bundle goes back into the files', () => {
  const s = B.split(bun(SAMPLE).text);
  assert(s.split, 'split'); eq(s.entry, 'main.ember'); eq(sortKeys(s.files), sortKeys(SAMPLE));
});
section('split: round trips (identity, nesting, empty file, imports in text)', () => {
  const cases = [
    { 'main.ember': 'fn a() {\n}\n' },
    { 'main.ember': 'import "e.ember";\nz\n', 'e.ember': '' },
    { 'main.ember': 'import "a.ember";\nimport "main.ember";\n', 'a.ember': 'import "main.ember";\nx\n' },
    { 'main.ember': fs.readFileSync(path.join(FIX, 'not_in_code', 'main.ember'), 'utf8').replace(/^import "a.ember";$/m, 'import "a.ember";'), 'a.ember': 'fn fa() {\n}\n' },
    { 'main.ember': 'import "a-1.ember";\n', 'a-1.ember': 'import "b_2.ember";\nq\n', 'b_2.ember': 'w\n' }];
  for (const f of cases) {
    const b = bun(f); assert(b.ok, JSON.stringify(b.rows));
    const s = B.split(b.text);
    eq(sortKeys(s.files), sortKeys(f), 'files'); eq(bun(s.files).text, b.text, 'bundle of the split bundle');
  }
});
section('split: only when markers balance and names are valid, otherwise one file', () => {
  const one = (t, why) => { const s = B.split(t); assert(!s.split && s.files['main.ember'] === t && Object.keys(s.files).length === 1, why + ': ' + JSON.stringify(s)); };
  one('fn a() {\n}\n', 'no markers');
  one('// --- begin import: a.ember ---\nx\n', 'unclosed begin');
  one('x\n// --- end import: a.ember ---\n', 'end without begin');
  one('// --- begin import: a.ember ---\n// --- end import: b.ember ---\n', 'mismatched names');
  one('// --- begin import: A.ember ---\n// --- end import: A.ember ---\n', 'bad name');
  one('// --- begin import: ../a.ember ---\n// --- end import: ../a.ember ---\n', 'path escape');
  one('// --- begin import: a.ember ---\n// --- end import: a.ember ---\n// --- begin import: a.ember ---\n// --- end import: a.ember ---\n', 'a file twice');
  one('// --- import skipped (already included): z.ember ---\n', 'a skip of a file that is not there');
  one('// --- begin import: main.ember ---\n// --- end import: main.ember ---\n', 'the entry as an import');
  one('/*\n// --- begin import: a.ember ---\n*/\n', 'markers inside a comment are text');
  one('let s = r"""\n// --- begin import: a.ember ---\n// --- end import: a.ember ---\n""";\n', 'markers inside a raw string are text');
  const s = B.split('// --- begin import: a.ember ---\nx\n// --- end import: a.ember ---\n', 'game.ember');
  eq(s.entry, 'game.ember'); eq(sortKeys(s.files), sortKeys({ 'game.ember': 'import "a.ember";\n', 'a.ember': 'x\n' }), 'another entry name');
  assert(!B.split('x\n', 'Bad Name').split, 'bad entry name');
});

// ---- fixtures: the compiler's output is the expectation ----
function readCase(dir) {
  const files = {};
  for (const n of fs.readdirSync(dir)) if (n.endsWith('.ember')) files[n] = fs.readFileSync(path.join(dir, n), 'utf8');
  return files;
}
const MARK = /^\/\/ --- (begin|end) import: .* ---$/;
const PAGE_SKIP = /^\/\/ --- import skipped \(already included\): .* ---$/;
function normalise(text, skipToo) {
  const lines = text.split('\n');
  const kept = lines.filter((l) => !MARK.test(l) && !(skipToo && PAGE_SKIP.test(l)));
  const t = kept.join('\n');
  return t === '' || t.endsWith('\n') ? t : t + '\n';
}
function jsOutput(files) { const r = bun(files); return r.ok ? normalise(r.text, true) : 'ERROR\n'; }
function nativeOutput(dir) {
  const r = cp.spawnSync(NATIVE, [path.join(dir, 'main.ember')], { encoding: 'utf8', maxBuffer: 64 << 20 });
  if (r.error) throw r.error;
  if (r.status === 1 && r.stdout.startsWith('ERROR: ')) return 'ERROR\n';
  if (r.status !== 0) throw new Error('harness exit ' + r.status + ': ' + r.stderr);
  return normalise(r.stdout, false);
}
const cases = fs.readdirSync(FIX).filter((n) => fs.statSync(path.join(FIX, n)).isDirectory()).sort();
section('fixtures: the bundler equals the compiler output stored in expected.txt', () => {
  if (WRITE) return 'skipped while writing';
  assert(cases.length >= 8, 'fixture folders: ' + cases.length);
  for (const c of cases) {
    const exp = fs.readFileSync(path.join(FIX, c, 'expected.txt'), 'utf8');
    eq(jsOutput(readCase(path.join(FIX, c))), exp, c);
  }
  return cases.length + ' folders';
});
function genChains() {
  const out = {};
  for (const n of [64, 65]) {
    const f = { 'main.ember': 'import "f1.ember";\nfn m() {\n}\n' };
    for (let i = 1; i <= n; i++) f['f' + i + '.ember'] = i < n ? 'import "f' + (i + 1) + '.ember";\n' : 'fn leaf() {\n}\n';
    out['chain' + n] = f;
  }
  return out;
}
if (NATIVE) {
  section('differential: native resolve_imports on every fixture folder', () => {
    let n = 0;
    for (const c of cases) {
      const dir = path.join(FIX, c), want = nativeOutput(dir);
      if (WRITE) fs.writeFileSync(path.join(dir, 'expected.txt'), want);
      eq(fs.readFileSync(path.join(dir, 'expected.txt'), 'utf8'), want, c + ': expected.txt is the compiler output');
      eq(jsOutput(readCase(dir)), want, c); n++;
    }
    return n + ' folders';
  });
  section('differential: generated import chains (depth 64 passes, 65 is an error in both)', () => {
    const tmp = tidy.mk('bundle_diff_');
    try {
      const ch = genChains();
      for (const k of Object.keys(ch)) {
        const dir = path.join(tmp, k); fs.mkdirSync(dir);
        for (const f of Object.keys(ch[k])) fs.writeFileSync(path.join(dir, f), ch[k][f]);
        const want = nativeOutput(dir);
        eq(jsOutput(ch[k]), want, k);
        eq(want === 'ERROR\n', k === 'chain65', k + ' error state');
      }
    } finally { fs.rmSync(tmp, { recursive: true, force: true }); }
  });
} else {
  console.log('note: differential against the native compiler skipped (pass --native BIN; see the header)');
}

// ---- the map of every record kind, through the wasm module ----
const enc = new TextEncoder();
function parseDiag(text) {
  const out = [];
  for (const row of text.split('\n')) { if (!row) continue; const a = row.split('\t'); out.push({ kind: a[0], line: (+a[1]) || 0, col: (+a[2]) || 0, msg: a.slice(3).join(' ') }); }
  return out;
}
const MAIN = 'import "lib.ember";\n@on_tick\nfn tick() {\n  helper();\n}\n';
const libOf = (body) => ({ 'main.ember': MAIN, 'lib.ember': body });

async function moduleSections(modPath) {
  const tag = ' [' + path.basename(modPath) + ']';
  const M = await require(modPath)();
  function load(res, flags) {
    const bytes = enc.encode(res.text);
    const p = M._ec_src_buffer(bytes.length);
    if (!p) throw new Error('source buffer refused ' + bytes.length + ' bytes');
    M.HEAPU8.set(bytes, p);
    const rc = M._ec_load(bytes.length, flags);
    return { rc, diag: parseDiag(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len())), map: res.map };
  }
  const diagNow = () => parseDiag(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
  const at = (res, row) => B.lookup(res.map, row.line);
  const mk = (files) => { const r = bun(files); assert(r.ok, 'fixture bundle: ' + JSON.stringify(r.rows)); return r; };
  // lib.ember line 3 is the interesting one in every case; the bundle line is 3 + 1 (begin marker)
  const kinds = [
    ['lex', '// c\nfn helper() {\n  let x = 1 `;\n}\n', 'lex', 3],
    ['parse', '// c\nfn helper( {\n}\n', 'parse', 2],
    ['sema', '// c\nfn helper() {\n  let x: i32 = nope;\n}\n', 'sema', 3]];
  for (const [name, body, kind, line] of kinds) {
    await asection('map: a ' + name + ' row maps to lib.ember' + tag, () => {
      const r = mk(libOf(body)), l = load(r, 1);
      eq(l.rc, -1, 'rc'); const row = l.diag.find((x) => x.kind === kind); assert(row, 'no ' + kind + ' row: ' + JSON.stringify(l.diag));
      assert(row.line > line, 'the bundle line is shifted by the marker (' + row.line + ')');
      eq(at(l, row), { path: 'lib.ember', line }, name);
    });
  }
  await asection('map: a warn row maps to lib.ember (and a load that succeeds)' + tag, () => {
    const r = mk(libOf('// c\nfn make_f() -> lambda fn() -> i32 {\n  return fn[]() -> i32 { return 1; };\n}\nfn helper() {\n  make_f();\n}\n')), l = load(r, 1);
    eq(l.rc, 0, 'rc'); const w = l.diag.find((x) => x.kind === 'warn'); assert(w, 'no warn row: ' + JSON.stringify(l.diag));
    eq(at(l, w), { path: 'lib.ember', line: 3 }, 'warn');
  });
  await asection('map: a sema error in the entry maps to main.ember after the import' + tag, () => {
    const r = mk({ 'main.ember': 'import "lib.ember";\n@on_tick\nfn tick() {\n  let x: i32 = nope;\n}\n', 'lib.ember': 'fn helper() {\n}\n' }), l = load(r, 1);
    const row = l.diag.find((x) => x.kind === 'sema'); assert(row, 'no sema row');
    eq(at(l, row), { path: 'main.ember', line: 4 }, 'entry line');
  });
  await asection('map: a trap row maps through the map of the installed build' + tag, () => {
    const r = mk(libOf('// c\nglobal n: i32 = 0;\nfn helper() {\n  while (true) { n = n + 1; }\n}\n')), l = load(r, 1);
    eq(l.rc, 0, 'rc'); eq(M._ec_tick(0), 1, 'tick traps');
    const t = diagNow().find((x) => x.kind === 'trap'); assert(t, 'no trap row');
    eq(at(l, t), { path: 'lib.ember', line: 4 }, 'trap line (the core said bundle line ' + t.line + ')');
    eq(M._ec_stat(11), t.line, 'ec_stat(11) is the bundle line');
  });
  await asection('map: a reset row maps through the map of the new bundle' + tag, () => {
    const a = mk(libOf('// c\nglobal n: i32 = 0;\nfn helper() {\n  n = n + 1;\n}\n'));
    eq(load(a, 1).rc, 0, 'first load'); M._ec_tick(0);
    // the global moves to another file and changes type: the reset row is computed from the NEW bundle
    const b = mk({ 'main.ember': MAIN, 'lib.ember': 'import "g.ember";\nfn helper() {\n  n = n + 1;\n}\n', 'g.ember': '// g\n\nglobal n: i64 = 0;\n' }), l = load(b, 0);
    assert(l.rc === 0 || l.rc === 1, 'rc ' + l.rc);
    const rs = l.diag.find((x) => x.kind === 'reset'); assert(rs, 'no reset row: ' + JSON.stringify(l.diag));
    eq(at(l, rs), { path: 'g.ember', line: 3 }, 'reset');
    assert(JSON.stringify(B.lookup(a.map, rs.line)) !== JSON.stringify({ path: 'g.ember', line: 3 }), 'the old map would give another place');
  });
  await asection('map: line 0 rows have no file line' + tag, () => {
    eq(B.lookup(mk(libOf('fn helper() {\n}\n')).map, 0), null);
  });
  await asection('multi-file carts compile and the bundle of the fixtures loads' + tag, () => {
    let n = 0;
    for (const c of ['basic', 'nested_dup', 'cycle', 'in_namespace', 'repeat']) {
      const r = bun(readCase(path.join(FIX, c))), l = load(r, 1);
      assert(r.ok && (l.rc === 0 || l.rc === 1), c + ': rc ' + l.rc + ' ' + JSON.stringify(l.diag.concat(r.rows))); n++;
    }
    return n + ' carts';
  });
  await asection('a shipped cart split in two files loads and plays the same' + tag, () => {
    const src = require('./cart_text.cjs').readCart('last_ember', REPO);
    const lines = src.split('\n'), cut = Math.floor(lines.length / 2);
    // moving whole top level functions between files is what a user does: cut at the first blank line after the middle
    let c = cut; while (c < lines.length && lines[c] !== '') c++;
    const files = { 'main.ember': 'import "rest.ember";\n' + lines.slice(0, c).join('\n') + '\n', 'rest.ember': lines.slice(c).join('\n') };
    const two = bun(files); assert(two.ok, JSON.stringify(two.rows));
    const play = (text) => {
      M._ec_set_limits(2000000, 10000000, 256); M._ec_set_seed(0xC0FFEE);
      const r = load({ text, map: [] }, 1); if (r.rc !== 0) throw new Error('rc ' + r.rc + ' ' + JSON.stringify(r.diag));
      let h = 2166136261 >>> 0;
      for (let t = 1; t <= 300; t++) {
        if (M._ec_tick(t % 50 === 0 ? 16 : 0) !== 0) throw new Error('trap');
        const p = M._ec_framebuffer(), fb = M.HEAPU8.subarray(p, p + 160 * 144);
        for (let i = 0; i < fb.length; i += 7) { h ^= fb[i]; h = Math.imul(h, 16777619) >>> 0; }
      }
      return h >>> 0;
    };
    eq(play(two.text), play(src), 'framebuffer hash after 300 ticks');
  });
}

section('the last few results are kept, and only for the very same files', () => {
  const load = () => { const k = require.resolve(path.join(REPO, 'web', 'console', 'cart_bundle.js')); delete require.cache[k]; return require(k); };   // (one that has joined nothing yet)
  const files = { 'main.ember': 'import "a.ember";\nimport "b.ember";\n@on_tick fn tick() { cls(a() + b()); }\n', 'a.ember': 'fn a() -> i64 { return 1; }\n', 'b.ember': 'fn b() -> i64 { return 2; }\n' };
  const ask = (f, o) => Object.assign({ files: f, entry: 'main.ember' }, o), plain = (r) => JSON.stringify([r.text, r.bytes, r.map, r.rows, r.ok, r.included, r.perFile]);
  const K = load(), first = K.bundle(ask(files)), want = plain(first);
  eq(plain(K.bundle(ask(Object.assign({}, files)))), want, 'the same again');
  first.included.push('x.ember'); first.rows.push({});
  eq(plain(K.bundle(ask(files))), want, 'what a caller did to his lists stays his');
  let n = 0;
  const changes = [{ 'a.ember': 'fn a() -> i64 { return 3; }\n' }, { 'b.ember': 'fn b() -> i64 { return 2; }' }, { 'c.ember': '' }, { 'main.ember': files['main.ember'] + '\n' }, { 'main.ember': 'import "a.ember";\nimport "nope.ember";\n' }];
  for (let round = 0; round < 3; round++) for (const c of changes) for (const o of [{}, { slim: true }, { slim: false }, { entry: 'a.ember' }]) {   // every one of them right after another that is nearly the same
    const f = Object.assign({}, files, c); eq(plain(K.bundle(ask(f, o))), plain(load().bundle(ask(f, o))), 'after others: ' + JSON.stringify([c, o])); n++;
    eq(plain(K.bundle(ask(files))), want, 'and the first one again');
  }
  const less = Object.assign({}, files); delete less['b.ember'];
  eq(plain(K.bundle(ask(less))), plain(load().bundle(ask(less))), 'a file that is gone');
  eq(plain(K.bundle(undefined)), plain(load().bundle(undefined)), 'nothing at all');
  return n + ' bundles among others';
});

(async () => {
  for (const m of MODULES) {
    try { await moduleSections(m); } catch (e) { fail('module ' + path.basename(m), (e && e.stack) || String(e)); }
  }
  console.log('cart_bundle_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
})();
