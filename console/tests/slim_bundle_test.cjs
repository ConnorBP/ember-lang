#!/usr/bin/env node
// slim_bundle_test.cjs [REPO] [module.js ...]
// A slim text (web/console/cart_bundle.js: slim, unslim) is a joined game without the spaces its lines begin with. What must hold:
//   - every game of the repository comes back byte for byte: its files as their authors wrote them, out of the text that is delivered;
//   - only spaces at the beginnings of lines of code go: what a reader of its own (words, below) finds in the text is the same, in random texts too;
//   - the console makes the same program of both (the same start, 60 ticks, pictures, sounds and units), and every message names the file, the
//     line and the column its author sees: what the compiler says, a stop while the game runs, the end of the text;
//   - a cart under the console's limit is never slim unless it is asked for, and one that is over it only with its indentation runs;
//   - rule 1 stays as it is: texts are published and signed with it (kOld, below).
// Every section has a control: a wrong version of the thing that must be found out. Without a module the console's part is left out.
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const MODULES = process.argv.slice(3).map((m) => path.resolve(m));
const WEB = path.join(REPO, 'web', 'console');
const B = require(path.join(WEB, 'cart_bundle.js'));
const CF = require(path.join(WEB, 'cart_files.js'));
const Share = require(path.join(WEB, 'cart_share.js'));
const Market = require(path.join(WEB, 'cart_market.js'));
const T = require(path.join(REPO, 'tools', 'bundle_carts.cjs'));

let failures = 0, checks = 0;
function section(name, fn) { try { const r = fn(); console.log('ok ' + name + (typeof r === 'string' ? ' (' + r + ')' : '')); } catch (e) { failures++; console.log('FAIL ' + name + ': ' + String((e && e.message) || e).slice(0, 900)); } }
function assert(c, what) { checks++; if (!c) throw new Error(what); }
function eq(a, b, what) { const x = JSON.stringify(a), y = JSON.stringify(b); checks++; if (x !== y) throw new Error(what + ': got ' + String(x).slice(0, 300) + ', want ' + String(y).slice(0, 300)); }
function red(what, fn) { let bad = false; try { bad = fn(); } catch (e) { bad = true; } assert(bad, 'the control was not found out: ' + what); }

// ---- a reader of its own: the words of a text, strings and comments whole. Two texts with the same words are the same program but for places.
function words(t) {
  const out = [], n = t.length;
  let i = 0;
  const upTo = (from, end) => { const k = t.indexOf(end, from); return k < 0 ? n : k + end.length; };
  const string = (from) => { let k = from; while (k < n && t[k] !== '"') k += t[k] === '\\' ? 2 : 1; return Math.min(n, k + 1); };   // from behind the opening mark
  while (i < n) {
    const c = t[i], from = i, two = t.substr(i, 2);
    if (c === ' ' || c === '\t' || c === '\r' || c === '\n') { i++; continue; }
    if (two === '//') { i = t.indexOf('\n', i); if (i < 0) i = n; }
    else if (two === '/*') i = upTo(i + 2, '*/');
    else if (t.substr(i, 4) === 'r\"\"\"') i = upTo(i + 4, '\"\"\"');
    else if (two === 'f"') {
      let deep = 0; i += 2;
      for (; i < n; i++) {
        const d = t[i];
        if (!deep) { if (d === '"') { i++; break; } if ((d === '{' || d === '}') && t[i + 1] === d) i++; else if (d === '{') deep = 1; }
        else if (d === '"') i = string(i + 1) - 1;
        else if (d === '{') deep++;
        else if (d === '}') deep--;
      }
      i = Math.min(i, n);
    } else if (c === '"') i = string(i + 1);
    else if (c === "'") { const m = /^'(?:\\x[0-9a-fA-F]{2}|\\[\x00-\x7f]|[\x00-\x26\x28-\x5b\x5d-\x7f])'/.exec(t.substr(i, 6)); i += m && !m[0].includes('\n') ? m[0].length : 1; }
    else if (/[A-Za-z0-9_]/.test(c)) while (i < n && /[A-Za-z0-9_]/.test(t[i])) i++;
    else i++;
    out.push(t.slice(from, i));
  }
  return out;
}
function sameWords(a, b) { const x = words(a), y = words(b); if (x.length !== y.length) return 'got ' + y.length + ' words, want ' + x.length; for (let i = 0; i < x.length; i++) if (x[i] !== y[i]) return 'word ' + i + ': ' + JSON.stringify(y[i].slice(0, 80)) + ', want ' + JSON.stringify(x[i].slice(0, 80)); return ''; }
const body = (slim) => slim.slice(0, slim.lastIndexOf('\n', slim.length - 2) + 1);   // without the last line, which says that it is slim
const ended = (t) => (t === '' || t.endsWith('\n') ? t : t + '\n');                 // a slim text always has a line end before that line
// what a slim text owes its source: back byte for byte, the same words, no line more or less but the last, nothing but spaces gone
function holds(t, what) {
  const s = B.slim(t), lines = B.splitLines(t), thin = B.splitLines(body(s));
  assert(B.unslim(s) === t, what + ': does not come back');
  assert(B.slim(s) === s, what + ': slim twice');
  eq(thin.length, lines.length, what + ': lines');
  for (let i = 0; i < lines.length; i++) if (thin[i] !== lines[i]) assert(lines[i].endsWith(thin[i]) && /^ +$/.test(lines[i].slice(0, lines[i].length - thin[i].length)), what + ': line ' + (i + 1) + ' lost more than spaces');
  eq(sameWords(ended(t), body(s)), '', what + ': words');
  return s;
}

// ---- every game
const carts = T.cartDirs(REPO).map((c) => { const b = T.bundleCart(c); return { id: c.id, sub: c.sub, files: b.files, slim: b.text, full: B.bundle({ files: b.files, entry: 'main.ember', slim: false }).text }; });
section('every game comes back out of its bundle as its author wrote it', () => {
  let before = 0, after = 0, list = 0, lines = 0;
  for (const c of carts) {
    assert(B.isSlim(c.slim) && !B.isSlim(c.full), c.id + ': slim');
    eq(holds(c.full, c.id), c.slim, c.id + ': the bundle');
    const sp = B.split(c.slim, 'main.ember'), bare = B.wantsBare(c.files['main.ember']);
    eq(Object.keys(sp.files).sort(), Object.keys(c.files).sort(), c.id + ': files');
    for (const n of Object.keys(c.files)) assert(sp.files[n] === (bare ? B.bareText(c.files[n], n === 'main.ember') : c.files[n]), c.id + '/' + n + ' differs');
    const again = B.bundle({ files: sp.files, entry: 'main.ember', slim: true });
    assert(again.ok && again.text === c.slim, c.id + ': the files make the same bundle again');
    before += Buffer.byteLength(c.full); after += Buffer.byteLength(c.slim); list += c.slim.length - body(c.slim).length; lines += B.splitLines(c.full).length;
  }
  assert(carts.length >= 29 && after < before * 0.93, 'sizes ' + before + ' ' + after);
  return carts.length + ' games, ' + lines + ' lines, ' + before + ' -> ' + after + ' bytes, ' + list + ' of them the last lines';
});
section('control: a rule that is a little wrong, a list that is lost, are found out by the games', () => {
  const src = fs.readFileSync(path.join(WEB, 'cart_bundle.js'), 'utf8');
  const wrong = (from, to) => { assert(src.split(from).length === 2, 'the control no longer fits: ' + from); const m = { exports: {} }; new Function('module', src.replace(from, to))(m); return m.exports; };
  const bad = (M) => carts.filter((c) => M.unslim(c.slim) !== c.full).length;
  eq(bad(B), 0, 'the real one');
  red('no list', () => bad(wrong("list = tail.whole ? tail.list : ''", "list = ''")) > 0);
  red('a closing bracket goes in', () => bad(wrong('r.open[r.open.length - n].at : 0', 'r.open[r.open.length - n].at + 4 : 0')) === carts.length);
  red('a goes on', () => bad(wrong('r.went >= 0 ? r.went : r.on + r.step', 'r.on + r.step')) > 0);
});
section('every text of the repository comes back alone', () => {
  const all = [];
  const walk = (d, deep) => { for (const e of fs.readdirSync(d, { withFileTypes: true })) { const p = path.join(d, e.name); if (e.isDirectory()) { if (deep) walk(p, deep - 1); } else if (e.name.endsWith('.ember')) all.push(p); } };
  for (const d of ['console', 'market', 'examples', 'tests', 'demo', 'window', 'web']) if (fs.existsSync(path.join(REPO, d))) walk(path.join(REPO, d), 6);
  let n = 0;
  for (const p of all) { const t = fs.readFileSync(p, 'utf8'); if (B.isSlim(t)) continue; holds(t, path.relative(REPO, p)); n++; }
  assert(n > 400, 'only ' + n + ' texts');
  return n + ' texts';
});

// ---- what nobody wrote
const PIECES = ['fn a() {', '}', ') {', '};', 'let x: i64 = 1;', 'x = a +', 'b', '|| c)', 'f(a,', '[1, 2,', '3];', '"a {', '"a\\', 'r"""', '"""', '""");', 'f"{a} {{', 'f"{f("}")}"', '/* c', '*/', '// " c', "'\"'", "let q = '\"';", "'\\''", "'", '@on_tick', '(', ')', '[', ']', '{', '', ' ', '\t', '\r', 'import "x.ember";', '// --- begin import: a.ember ---', '// --- end import: a.ember ---', '// --- import skipped (already included): a.ember ---', '// @tune x', '\u00e9\ud83d\ude00', '"\u00e9"', '// --- indentation left out (1:00000000:) ---'];
function rng(seed) { let s = seed >>> 0; return (n) => { s = (Math.imul(s, 1664525) + 1013904223) >>> 0; return Math.floor((s / 4294967296) * n); }; }
function soup(r) {
  const n = r(40), out = [];
  for (let i = 0; i < n; i++) { const k = r(4); let l = [' '.repeat(r(60)), '\t'.repeat(r(3)) + ' '.repeat(r(5)), ' '.repeat(r(6)) + '\t', ' '.repeat(4 * r(4))][k]; const m = r(4); for (let j = 0; j < m; j++) l += PIECES[r(PIECES.length)] + (r(3) ? ' ' : ''); out.push(l); }
  return out.join('\n') + (r(2) ? '\n' : '');
}
section('random texts: unfinished strings, tabs, CR, marks in the middle, long lines', () => {
  let n = 0;
  for (let seed = 1; seed <= 20; seed++) { const r = rng(seed * 7919), rounds = seed <= 2 ? 6000 : 2000; for (let i = 0; i < rounds; i++) { const t = soup(r); if (B.isSlim(t)) continue; holds(t, 'seed ' + seed + ' round ' + i + ' ' + JSON.stringify(t).slice(0, 300)); n++; } }
  return n + ' texts';
});
section('control: a slim text that takes the spaces inside a string is found out', () => {
  const blunt = (t) => t.replace(/^ +/gm, '');
  red('words', () => sameWords('let a = r"""\n  x\n""";\n', blunt('let a = r"""\n  x\n""";\n')) !== '');
  red('words of a line that goes on', () => sameWords('let a = "x\\\n  y";\n', blunt('let a = "x\\\n  y";\n')) !== '');
  eq(sameWords('fn a() {\n    b();\n}\n', blunt('fn a() {\n    b();\n}\n')), '', 'code');
});
section('a line that would read as a mark of the bundler keeps its spaces', () => {
  const t = 'fn a() {\n    // --- begin import: b.ember ---\n}\n', s = B.slim(t);
  assert(s.includes('\n    // --- begin import: b.ember ---\n'), s);
  eq(B.split(s, 'main.ember').split, false, 'split');
});
section('somebody changed a slim text by hand: nothing is lost, and the brackets say how far the lines go in', () => {
  const src = 'fn a() {\n  if (b) {\n    c();\n  }\n}\n', s = B.slim(src), t = s.replace('c();', 'c(1);\n      d();');
  const u = B.unslim(t);
  eq(u, 'fn a() {\n    if (b) {\n        c(1);\n      d();\n    }\n}\n', 'by the brackets, a line with spaces of its own as it is');
  eq(sameWords(src.replace('c();', 'c(1); d();'), u), '', 'words');
  const files = { 'main.ember': 'import "a.ember";\nfn m() {\n  a();\n}\n', 'a.ember': src };
  const b = B.bundle({ files, entry: 'main.ember', slim: true }).text.replace('c();', 'c(2);');
  eq(Object.keys(B.split(b, 'main.ember').files).sort(), ['a.ember', 'main.ember'], 'still two files');
});

section('a text somebody made to be large stays small', () => {
  const deep = 'fn a() {\n' + 'if (b) {\n'.repeat(60000), t = deep + '// --- indentation left out (1:00000000:) ---\n', u = B.unslim(t);
  assert(B.isSlim(t) && u.length < deep.length + 52 * 60001 && u.includes('\n' + ' '.repeat(51) + 'if (b) {\n'), 'sixty thousand open brackets: ' + u.length);
  holds(deep, 'deep');
  const list = 'fn a() {\n}\n// --- indentation left out (1:00000000:' + '1'.repeat(1e6) + ') ---\n', far = ' '.repeat(5000) + 'if (b) {\n' + 'c();\n'.repeat(50000) + '// --- indentation left out (1:00000000:' + 'z'.repeat(1e6) + ') ---\n';
  assert(B.unslim(list) === list, 'a list with no letter is no list');
  assert(B.unslim(far).length < 4e6, 'a line that stands far in: ' + B.unslim(far).length);
});

// ---- rule 1, as it was when the first texts were delivered with it
const kOld = {
  full: 'import_me();\n@on_tick\nfn tick() {\n  let a: i64 = f(1,\n                 2);\n  let t: string = r"""\n  raw\n""";\n  if (a > 1 ||\n      a < 0) {\n    // c\n\tb();\n    c = d +\n      e +\n      g;\n  } else {\n      odd();\n      odd();\n  }\n}\nconst L: i64[4] = [\n    1, 2,\n    3, 4\n];\n',
  slim: 'import_me();\n@on_tick\nfn tick() {\nlet a: i64 = f(1,\n2);\nlet t: string = r"""\n  raw\n""";\nif (a > 1 ||\na < 0) {\n// c\n\tb();\nc = d +\ne +\ng;\n} else {\nodd();\nodd();\n}\n}\nconst L: i64[4] = [\n1, 2,\n3, 4\n];\n'
};
const kLast = '// --- indentation left out (1:40a19490:3cr2gee2cg) ---';
section('rule 1 is the one the first delivered texts were made with', () => {
  const s = B.slim(kOld.full), last = B.splitLines(s).pop();
  eq(body(s), kOld.slim, 'the text');
  eq(last, kLast, 'its last line');
  eq(B.unslim(kOld.slim + kLast + '\n'), kOld.full, 'and back');
});

// ---- sizes, and whose text is touched
// n functions of 1000 lines, the last one named a; `spaces` at the start of each line
const big = (spaces, n) => { let t = ''; for (let i = 1; i <= n; i++) t += 'fn a' + (i < n ? i : '') + '(x: i64) -> i64 {\n' + (' '.repeat(spaces) + 'if (x == 12345678) { return 1; }\n').repeat(998) + '    return x;\n}\n'; return t; };
const sorted = (o) => Object.keys(o).sort().map((k) => [k, o[k]]);
section('a cart is slim only where it would be over the limit otherwise', () => {
  const small = { id: 'c', entry: 'main.ember', files: { 'main.ember': 'import "a.ember";\n@on_tick\nfn tick() {\n    a(1);\n}\n', 'a.ember': 'fn a(x: i64) -> i64 {\n    return x;\n}\n' } };
  const b = CF.bundleOf(small);
  assert(!B.isSlim(b.text) && b.text.includes('\n    return x;\n') && !b.map.lost, 'a small cart is joined as it is');
  const large = { id: 'c', entry: 'main.ember', files: { 'main.ember': small.files['main.ember'], 'a.ember': big(8, 27) } }, l = CF.bundleOf(large), copy = JSON.stringify(large);
  assert(Buffer.byteLength(large.files['a.ember']) > B.MAX_BYTES, 'the files alone are over the limit');
  assert(l.ok && B.isSlim(l.text) && Buffer.byteLength(l.text) <= B.MAX_BYTES, 'it fits: ' + Buffer.byteLength(l.text));
  eq(JSON.stringify(large), copy, 'the files are not touched');
  eq(sorted(B.split(l.text, 'main.ember').files), sorted(large.files), 'and come back');
  const over = CF.bundleOf({ id: 'c', entry: 'main.ember', files: { 'main.ember': small.files['main.ember'], 'a.ember': big(1, 40) } });
  assert(!over.ok && /^the bundle is \d+ bytes without its indentation, over the 1048576 byte limit/.test(over.rows[0].msg), JSON.stringify(over.rows).slice(0, 200));
  eq(B.bundle({ files: large.files, entry: 'main.ember', slim: false }).ok, false, 'slim: false never makes it slim');
  const one = { id: 'c', entry: 'main.ember', files: { 'main.ember': big(8, 27) } }, o = CF.bundleOf(one);
  assert(o.ok && B.isSlim(o.text), 'one file too');
  // a file somebody saved and brings back, a project file, a remix
  for (const [name, text] of [['one .ember', l.text], ['project', Share.projectFileText({ title: 'Large', files: large.files })]]) { const r = Share.readImport(text); assert(r.project, name + ': ' + r.reason); eq(sorted(r.project.files), sorted(large.files), name); }
  assert(!Share.readImport(Share.projectFileText({ title: 'Large', files: { 'main.ember': big(0, 40) } })).project, 'over the limit is still over it');
});
section('a game that is downloaded, imported or remixed out of the Market is the files of its author', () => {
  let n = 0;
  for (const c of carts.filter((x) => ['cairnlight', 'ember_brawl', 'homefire', 'mosskeep', 'launcher'].includes(x.id))) {
    const want = B.split(c.full, 'main.ember').files;
    for (const text of [c.full, c.slim]) { const r = Share.readImport(text); assert(r.project, c.id + ': ' + r.reason); eq(Object.keys(r.project.files).length, Object.keys(want).length, c.id); for (const k of Object.keys(want)) assert(r.project.files[k] === want[k], c.id + '/' + k); }
    const remix = Market.buildRemixSource(c.slim, { slug: c.id, version: '1.0.0', author: 'x' });
    assert(remix.split('\n').slice(1).join('\n') === c.full, c.id + ': the remix is not the indented text');
    n++;
  }
  return n + ' games';
});

// ---- the console itself
async function consoleSections(file) {
  const tag = ' [' + path.basename(file) + ']', M = await require(file)(), enc = new TextEncoder();
  const diag = () => M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()).split('\n').filter(Boolean).map((r) => { const a = r.split('\t'); return { kind: a[0], line: +a[1] || 0, col: +a[2] || 0, msg: a.slice(3).join(' ') }; });
  const send = (text) => { const u = enc.encode(text), p = M._ec_src_buffer(u.length); if (!p) return { rc: -1, diag: [] }; M.HEAPU8.set(u, p); M._ec_set_seed(7); M.HEAP32.fill(0, M._ec_saves() >> 2, (M._ec_saves() >> 2) + M._ec_save_count()); const rc = M._ec_load(u.length, 1); return { rc, diag: diag() }; };
  const hash = (h, p, n) => { for (let i = 0; i < n; i++) h = Math.imul(h ^ M.HEAPU8[p + i], 0x01000193); return h >>> 0; };
  const play = (ticks) => { let h = 0x811c9dc5, units = 0, rc = 0, t = 0; for (; t < ticks && !rc; t++) { rc = M._ec_tick(t % 50 < 6 ? 16 : t % 90 > 70 ? 8 : 0); units += M._ec_stat(0); if (t % 10 === 9) h = hash(h, M._ec_framebuffer(), 160 * 144); h = hash(h, M._ec_audio_ptr(), M._ec_audio_count() * 20); } return [rc, t, units, h]; };
  // the two ways a page can send the same files: with the indentation, and slim
  const both = (files) => [false, true].map((slim) => { const s = CF.seam(), b = B.bundle({ files, entry: 'main.ember', slim }); return { seam: s, text: b.text, map: b.map, res: s.loadBuilt(b, 'main.ember', send) }; });
  section('the same program: start, 60 ticks, pictures, sounds, units' + tag, () => {
    let units = 0;
    for (const c of carts) {
      const r = [c.full, c.slim].map((t) => { const l = send(t), start = [l.rc, M._ec_stat(13), l.diag.length]; return [start, play(60)]; });
      eq(r[1], r[0], c.id); eq(r[0][0][0], 0, c.id + ': rc'); units += r[0][1][2];
    }
    const a = send(carts[0].full) && play(60), b = send(carts[0].full.replace(/(const [A-Z_]+: i64 = )(\d+);/, (m, x, y) => x + (+y + 1) + ';')) && play(60);
    red('a game with one number changed', () => JSON.stringify(a) !== JSON.stringify(b));
    return carts.length + ' games, ' + units + ' units';
  });
  const MAIN = 'import "lib.ember";\n@on_tick\nfn tick() {\n    helper();\n}\n';
  const MIST = [
    ['a name nobody knows, in the middle of a line', 'fn helper() {\n    if (true) {\n        let x: i64 = 1 + nope;\n    }\n}\n', ['lib.ember', 3, 26]],
    ['the same after a tab', 'fn helper() {\n\t  let x: i64 = nope;\n}\n', ['lib.ember', 2, 17]],
    ['in a line that goes on', 'fn helper() {\n    let x: i64 = 1 +\n           nope;\n}\n', ['lib.ember', 3, 12]],
    ['after a string over several lines', 'fn helper() {\n    trace(r"""\n   a\n  """); let x: i64 = nope;\n}\n', ['lib.ember', 4, 22]],
    ['after a comment in the middle of the line', 'fn helper() {\n    /* a\n    b */ let x: i64 = nope;\n}\n', ['lib.ember', 3, 23]],
    ['a sign too much', 'fn helper() {\n      let x: i64 = ;\n}\n', ['lib.ember', 2, 20]],
    ['a string with no end', 'fn helper() {\n        trace("abc);\n}\n', ['lib.ember', 2, 15]]
  ];
  section('a message names the file, the line and the column of the author' + tag, () => {
    for (const [what, lib, at] of MIST) {
      const files = { 'main.ember': MAIN, 'lib.ember': lib }, [full, thin] = both(files);
      eq(full.res.rc, -1, what + ': it must not compile'); assert(B.isSlim(thin.text), 'slim');
      const d = thin.res.diag.filter((r) => r.kind !== 'warn')[0];
      eq([d.path, d.line, d.col], at, what + ' (' + d.msg + ')');
      eq(thin.res.diag, full.res.diag, what + ': all rows');
    }
    const files = { 'main.ember': MAIN, 'lib.ember': MIST[0][1] }, thin = both(files)[1];
    delete thin.map.lost;
    red('the columns of the text that was sent', () => CF.mapRows(send(thin.text).diag, thin.map, 'main.ember')[0].col !== 26);
    // the end of the text: an open bracket is missed there, in the file the text ends with
    for (const end of ['fn last() {\n    if (true) {\n', 'fn last() {\n    if (true) {']) {
      const f = { 'main.ember': MAIN.replace('import "lib.ember";\n', '') + 'import "lib.ember";\n' + end, 'lib.ember': 'fn helper() {\n}\n' }, [a, b] = both(f);
      eq(a.res.rc, -1, 'open end'); eq(b.res.diag, a.res.diag, 'the end of the text');
    }
  });
  section('a game that stops names its line' + tag, () => {
    const files = { 'main.ember': MAIN, 'lib.ember': '// c\nfn helper() {\n    let z: i64 = 0;\n    let a: i64 = 1 / z;\n}\n' };
    const at = both(files).map((r, i) => { send(r.text); M._ec_tick(0); const d = CF.mapRows(diag(), r.map, 'main.ember').pop(), w = r.seam.whereLive(M._ec_stat(11)); return [d.kind, d.path, d.line, d.col, w.path, w.line]; });
    eq(at[1], at[0], 'slim and not'); eq(at[1].slice(0, 3), ['trap', 'lib.ember', 4], 'place');
  });
  section('a cart over the limit runs, and its messages are right' + tag, () => {
    const files = { 'main.ember': MAIN.replace('helper()', 'a(1)').replace('lib.ember', 'a.ember'), 'a.ember': big(8, 27) }, s = CF.seam();
    const r = s.load({ id: 'c', entry: 'main.ember', files }, send);
    eq(r.rc, 0, 'it compiles: ' + JSON.stringify(r.diag).slice(0, 200)); eq(M._ec_tick(0), 0, 'it runs');
    eq(send(B.bundle({ files, entry: 'main.ember', slim: false }).text).rc, -1, 'control: with the indentation the console refuses it');
    files['a.ember'] = files['a.ember'].replace(/return x;\n}\n$/, 'return y;\n}\n');
    const bad = s.load({ id: 'c', entry: 'main.ember', files }, send), d = bad.diag.filter((x) => x.kind === 'sema')[0];
    eq([d.path, d.line, d.col], ['a.ember', 27 * 1001 - 1, 12], d.msg);
  });
}

(async () => {
  for (const m of MODULES) await consoleSections(m).catch((e) => { failures++; console.log('FAIL ' + path.basename(m) + ': ' + ((e && e.stack) || e)); });
  console.log('slim_bundle_test: ' + checks + ' checks, ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
})();
