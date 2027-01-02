#!/usr/bin/env node
// bundle_carts_test.cjs [REPO]
// tools/bundle_carts.cjs: a cart directory becomes the one file the console module embeds (with the page's own bundler),
// --check fails on a stale or missing bundle, a directory that is not a well-formed cart is refused, a one-file cart with
// no directory is left alone, and the shipped carts are current. Also pins that the build-input hash
// (tools/console_inputs_hash.sh) sees the committed bundles and not the part files. Node and git only.
'use strict';
const fs = require('fs');
const os = require('os');
const path = require('path');
const { spawnSync } = require('child_process');

const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const TOOL = path.join(REPO, 'tools', 'bundle_carts.cjs');
const HASH = path.join(REPO, 'tools', 'console_inputs_hash.sh');
const Bundle = require(path.join(REPO, 'web', 'console', 'cart_bundle.js'));
const tidy = require('../../tools/test_tmp/tidy.cjs');

let failures = 0;
function ok(name) { console.log('ok ' + name); }
function fail(name, e) { failures++; console.log('FAIL ' + name + ': ' + String((e && e.message) || e).slice(0, 900)); }
function section(name, fn) { try { fn(); ok(name); } catch (e) { fail(name, e); } }
function assert(c, what) { if (!c) throw new Error(what); }
function eq(a, b, what) { if (a !== b) throw new Error(what + ': got ' + JSON.stringify(a).slice(0, 300) + ', want ' + JSON.stringify(b).slice(0, 300)); }

const scratch = tidy.mk('bundle_carts_test-');
process.on('exit', () => { try { fs.rmSync(scratch, { recursive: true, force: true }); } catch (e) { /* left behind */ } });
let n = 0;
function repoWith(carts) {
  const root = path.join(scratch, 'r' + (n++));
  fs.mkdirSync(path.join(root, 'console', 'carts'), { recursive: true });
  for (const id of Object.keys(carts)) {
    const c = carts[id];
    if (typeof c === 'string') { fs.writeFileSync(path.join(root, 'console', 'carts', id + '.ember'), c); continue; }
    fs.mkdirSync(path.join(root, 'console', 'carts', id));
    for (const f of Object.keys(c)) fs.writeFileSync(path.join(root, 'console', 'carts', id, f), c[f]);
  }
  return root;
}
const run = (root, ...args) => {
  const r = spawnSync(process.execPath, [TOOL, ...args, root], { encoding: 'utf8' });
  return { code: r.status, out: (r.stdout || '') + (r.stderr || '') };
};
const read = (root, id) => fs.readFileSync(path.join(root, 'console', 'carts', id + '.ember'), 'utf8');
const exists = (root, id) => fs.existsSync(path.join(root, 'console', 'carts', id + '.ember'));

const MAIN = '// the game\n// the helper\nimport "helper.ember";\n// the loop\nimport "loop.ember";\n';
const HELPER = 'fn helper() {\n  color(9);\n}\n';
const LOOP = '@on_tick\nfn tick() {\n  helper();\n}\n';
const CART = { 'main.ember': MAIN, 'helper.ember': HELPER, 'loop.ember': LOOP };
const BUNDLE = '// the game\n// the helper\n// --- begin import: helper.ember ---\n' + HELPER + '// --- end import: helper.ember ---\n// the loop\n// --- begin import: loop.ember ---\n' + LOOP + '// --- end import: loop.ember ---\n';

section('a cart directory is written as its bundle, with markers between the parts', () => {
  const root = repoWith({ game: CART, hello: 'fn x() {}\n' });
  const r = run(root);
  eq(r.code, 0, 'exit ' + r.out);
  const thin = read(root, 'game');
  assert(thin.startsWith('// the game\n// the helper\n// --- begin import: helper.ember ---\nfn helper() {\ncolor(9);\n}\n') && !/^ /m.test(thin), 'the lines are not indented: ' + thin);
  eq(Bundle.unslim(thin), BUNDLE, 'the bundle with its indentation');
  eq(thin, Bundle.slim(BUNDLE), 'the bundle');
  assert(/wrote console\/carts\/game.ember \(3 files/.test(r.out), 'says what it wrote: ' + r.out);
});
section('a cart that asks for it is joined without its // comments (but for the marks the editor and the Market read), every line in its place', () => {
  const main = '// @cart.shell: plus\n// @cart.bundle: bare\n// the game\n\n// a note\n// @board main time "BEST TIME"\nimport "helper.ember";\nfn two() {}   // the second\n';
  const helper = '// what helps\n// @tune hearth begin  gen=1\n// a note\n// @tune hearth end\n// @map-legend a=1\nfn helper() {  // helps\n  text("http://a // b");  // a link\n  sprite(r"""\n    // no comment\n  """, 1); // done\n  /* a // b\n  c // d */ color(9);   // nine\n}\n';
  const root = repoWith({ game: { 'main.ember': main, 'helper.ember': helper } });
  const r = run(root); eq(r.code, 0, 'exit ' + r.out);
  const want = '// @cart.shell: plus\n// @cart.bundle: bare\n// the game\n\n\n// @board main time "BEST TIME"\n// --- begin import: helper.ember ---\n\n// @tune hearth begin  gen=1\n\n// @tune hearth end\n// @map-legend a=1\nfn helper() {\n  text("http://a // b");\n  sprite(r"""\n    // no comment\n  """, 1);\n  /* a // b\n  c // d */ color(9);\n}\n// --- end import: helper.ember ---\nfn two() {}\n';
  const thin = read(root, 'game');
  eq(Bundle.unslim(thin), want, 'the joined text');
  assert(thin.includes('\n    // no comment\n  """, 1);\n') && thin.includes('\n  c // d */ color(9);\n') && thin.includes('\ntext("http://a // b");\n'), 'only lines that start in code lose their spaces: ' + thin);
  eq(run(root, '--check').code, 0, '--check');
  const files = { 'main.ember': main, 'helper.ember': helper }, b = Bundle.bundle({ files, entry: 'main.ember' }), full = Bundle.bundle({ files: Object.assign({}, files, { 'main.ember': main.replace('bundle: bare', 'bundle: full') }), entry: 'main.ember' });
  eq(b.text, want, 'the page joins the same text');
  eq(JSON.stringify(b.map), JSON.stringify(full.map), 'an error in line N is told in the same line of the same file');
  assert(full.text.includes('// the second') && full.text.includes('// what helps'), 'control: without the line the comments stay');
  const sp = Bundle.split(want, 'main.ember');
  assert(sp.split, 'the joined text splits'); eq(Bundle.bundle({ files: sp.files, entry: 'main.ember' }).text, want, 'and joins into itself again');
});
section('the bundle is what the page bundles, and splits back into the parts', () => {
  const root = repoWith({ game: CART });
  run(root);
  const b = Bundle.bundle({ files: CART, entry: 'main.ember' });
  eq(Bundle.unslim(read(root, 'game')), b.text, 'same text as cart_bundle.js');
  eq(read(root, 'game'), Bundle.bundle({ files: CART, entry: 'main.ember', slim: true }).text, 'same slim text as cart_bundle.js');
  const back = Bundle.split(read(root, 'game'), 'main.ember');
  assert(back.split, 'splits');
  for (const f of Object.keys(CART)) eq(back.files[f], CART[f], 'part ' + f);
});
section('a cart with no directory is left alone', () => {
  const root = repoWith({ game: CART, hello: 'fn x() {}' });
  run(root);
  eq(read(root, 'hello'), 'fn x() {}', 'hello untouched');
  eq(run(root, '--check').code, 0, 'check passes with hello beside a directory');
});
section('--check passes on a current bundle and writes nothing', () => {
  const root = repoWith({ game: CART });
  run(root);
  const before = fs.statSync(path.join(root, 'console', 'carts', 'game.ember')).mtimeMs;
  const r = run(root, '--check');
  eq(r.code, 0, 'exit ' + r.out);
  assert(/is current \(3 files\)/.test(r.out), r.out);
  eq(fs.statSync(path.join(root, 'console', 'carts', 'game.ember')).mtimeMs, before, 'file untouched');
  eq(run(root).code, 0, 'a second run');
  assert(/is current/.test(run(root).out), 'second run says current');
});
section('--check fails on a stale bundle and on a missing one, and does not repair them', () => {
  const root = repoWith({ game: CART });
  run(root);
  fs.writeFileSync(path.join(root, 'console', 'carts', 'game', 'helper.ember'), 'fn helper() {\n  color(3);\n}\n');
  const r = run(root, '--check');
  eq(r.code, 1, 'stale exit ' + r.out);
  assert(/console\/carts\/game.ember is stale: run node tools\/bundle_carts.cjs/.test(r.out), r.out);
  eq(read(root, 'game'), Bundle.slim(BUNDLE), 'the stale file is not repaired by --check');
  eq(run(root).code, 0, 'a plain run repairs it');
  eq(run(root, '--check').code, 0, 'and then the check passes');
  fs.rmSync(path.join(root, 'console', 'carts', 'game.ember'));
  const m = run(root, '--check');
  eq(m.code, 1, 'missing exit ' + m.out);
  assert(!exists(root, 'game'), 'a missing bundle is not written by --check');
});
section('a bundle edited by hand is stale', () => {
  const root = repoWith({ game: CART });
  run(root);
  fs.appendFileSync(path.join(root, 'console', 'carts', 'game.ember'), '// hand edit\n');
  eq(run(root, '--check').code, 1, 'stale');
});
section('a directory that is not a well-formed cart is refused (exit 2, nothing written)', () => {
  const bad = {
    'no main.ember': { 'helper.ember': HELPER },
    'a part nothing imports': Object.assign({}, CART, { 'spare.ember': 'fn spare() {\n}\n' }),
    'an import with no file': { 'main.ember': 'import "gone.ember";\n' },
    'an import cycle': { 'main.ember': 'import "a.ember";\n', 'a.ember': 'import "main.ember";\n' },
    'a file name that is not a cart file name': { 'main.ember': 'import "Helper.ember";\n', 'Helper.ember': HELPER },
    'a stray file': Object.assign({}, CART, { 'notes.txt': 'x\n' }),
    'a CR': { 'main.ember': 'import "a.ember";\n', 'a.ember': 'fn a() {\r\n}\r\n' },
    'no final newline': { 'main.ember': 'import "a.ember";\n', 'a.ember': 'fn a() {\n}' },
    'a last line that says the text is slim': { 'main.ember': 'import "a.ember";\n' + Bundle.slim('fn m() {\n  a();\n}\n'), 'a.ember': 'fn a() {\n}\n' },
    'an import line the page would write differently': { 'main.ember': 'import   "a.ember" ;\n', 'a.ember': 'fn a() {\n}\n' }
  };
  for (const why of Object.keys(bad)) {
    const root = repoWith({ game: bad[why] });
    const r = run(root);
    eq(r.code, 2, why + ': exit ' + r.out);
    assert(/^console\/carts\/game: /.test(r.out), why + ': names the cart: ' + r.out);
    assert(!exists(root, 'game'), why + ': nothing written');
    eq(run(root, '--check').code, 2, why + ': --check refuses too');
  }
});
section('a nested directory is refused', () => {
  const root = repoWith({ game: CART });
  fs.mkdirSync(path.join(root, 'console', 'carts', 'game', 'sub'));
  const r = run(root);
  eq(r.code, 2, 'exit ' + r.out);
  assert(/no folders|flat file/.test(r.out), r.out);
});
section('the shipped carts are current, every part is imported, and each cart is a few hundred lines a part', () => {
  const r = spawnSync(process.execPath, [TOOL, '--check', REPO], { encoding: 'utf8' });
  eq(r.status, 0, 'bundle_carts --check on the repo: ' + r.stdout + r.stderr);
  const carts = path.join(REPO, 'console', 'carts');
  const dirs = fs.readdirSync(carts, { withFileTypes: true }).filter((e) => e.isDirectory()).map((e) => e.name);
  assert(dirs.length >= 2, 'expected the split carts, found ' + dirs.join(','));
  for (const d of dirs) {
    assert(fs.existsSync(path.join(carts, d + '.ember')), d + ' has its bundle');
    for (const f of fs.readdirSync(path.join(carts, d))) {
      const lines = fs.readFileSync(path.join(carts, d, f), 'utf8').split('\n').length - 1;
      assert(lines <= 600, d + '/' + f + ' is ' + lines + ' lines; split it further');
    }
  }
});

section('the build-input hash sees the committed bundles, not the part files', () => {
  const root = path.join(scratch, 'hashrepo');
  const put = (rel, text) => { fs.mkdirSync(path.dirname(path.join(root, rel)), { recursive: true }); fs.writeFileSync(path.join(root, rel), text); };
  put('src/a.cpp', 'int a;\n'); put('thirdparty/ed25519/e.c', 'int e;\n'); put('thirdparty/musl_libm/l.c', 'int l;\n'); put('extensions/math/m.cpp', 'int m;\n'); put('CMakeLists.txt', '# cmake\n');
  put('console/core/x.cpp', 'int x;\n'); put('console/kern/k.hpp', '// kern\n'); put('console/embed_carts.cmake', '# embed\n');
  put('tools/build_console_web.sh', '#\n'); put('tools/console_inputs_hash.sh', fs.readFileSync(HASH, 'utf8'));
  put('console/carts/hello.ember', 'fn h() {}\n'); put('console/carts/game.ember', BUNDLE);
  for (const f of Object.keys(CART)) put('console/carts/game/' + f, CART[f]);
  const git = (...a) => spawnSync('git', a, { cwd: root, encoding: 'utf8' });
  git('init', '-q'); git('add', '-A');
  const hash = () => { const r = spawnSync('bash', [path.join(root, 'tools', 'console_inputs_hash.sh'), root, 'wasm'], { encoding: 'utf8' }); eq(r.status, 0, 'hash script: ' + r.stderr); return r.stdout.trim(); };
  const h0 = hash();
  put('console/carts/game/helper.ember', 'fn helper() {\n  color(1);\n}\n');
  eq(hash(), h0, 'a part file is not a build input');
  put('console/carts/game/extra.ember', 'fn extra() {}\n');
  eq(hash(), h0, 'a new part file is not a build input');
  put('console/carts/game.ember', BUNDLE + '// changed\n');
  assert(hash() !== h0, 'the committed bundle is a build input');
});

console.log('bundle_carts_test: ' + (failures ? 'FAIL' : 'PASS'));
process.exit(failures ? 1 : 0);
