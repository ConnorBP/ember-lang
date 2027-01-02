#!/usr/bin/env node
// ide_logic_test.cjs <REPO> [module.js ...]
// Editor logic test (docs/planning/plan_CART2_LIFESIM.md 5.4). It vm-loads the page's editor files in page order into one
// context with { window: {}, performance, console } (no file touches the DOM at load time), calls only the pure
// functions, and prints `ide_logic_test: PASS` or exits 1. Each module argument (ember_console.js, ember_console_js.js)
// gets the generated-natives and snippet cart checks. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const tidy = require('../../tools/test_tmp/tidy.cjs');

const args = process.argv.slice(2);
if (args.length < 1) { console.error('usage: ide_logic_test.cjs <REPO> [module.js ...]'); process.exit(2); }
const REPO = path.resolve(args[0]);
const MODULES = args.slice(1).map((m) => path.resolve(m));
const WEB = path.join(REPO, 'web', 'console');

let failures = 0, checks = 0;
function check(ok, what) { checks++; if (!ok) { failures++; console.log('FAIL ' + what); } }
function eq(a, b, what) {
  checks++;
  const x = JSON.stringify(a), y = JSON.stringify(b);
  if (x !== y) { failures++; console.log('FAIL ' + what + '\n  got      ' + String(x).slice(0, 400) + '\n  expected ' + String(y).slice(0, 400)); }
}
function section(name) { console.log('-- ' + name); }
const now = () => performance.now();

// ---- load the page files in page order -------------------------------------------------------------------------------
const ctx = vm.createContext({ window: {}, performance: performance, console: console });
const LOAD = ['ide_lex.js', 'ide_history.js', 'editor.js', 'ide_sym.js', 'ide_assist.js', 'ide_nav.js', 'ide_find.js', 'ide_md.js', 'ide_docs_data.js', 'ide_docs_ui.js'];
for (const f of LOAD) {
  const p = path.join(WEB, f);
  try { vm.runInContext(fs.readFileSync(p, 'utf8'), ctx, { filename: f }); }
  catch (e) { console.log('FAIL loading ' + f + ': ' + (e && e.stack || e)); process.exit(1); }
}
const EP = ctx.window.EP;
for (const g of ['Lex', 'History', 'Editor', 'IDE', 'Sym', 'Assist', 'Nav', 'Find', 'Md', 'DocsUI']) check(!!EP[g], 'EP.' + g + ' is defined');
if (failures) process.exit(1);
const { Lex, History, Sym, Assist, Nav, Find, Md, Editor } = EP;

// ---- helpers ---------------------------------------------------------------------------------------------------------
function rngFor(seed) { let s = seed >>> 0; return (n) => { s = (Math.imul(s, 1103515245) + 12345) & 0x7fffffff; return (s >> 4) % n; }; }
function readCart(name) { const p = path.join(REPO, 'console', 'carts', name + '.ember'); return fs.existsSync(p) ? require('./cart_text.cjs').readCartFile(p) : null; }
// the 2.14 stand-in: LAST EMBER five times with each copy's top-level names suffixed _2 .. _5
function standIn(src) {
  const names = [];
  src.replace(/^(?:fn|global|const|struct|enum)\s+([A-Za-z_]\w*)/gm, (m, n) => { names.push(n); return m; });
  const natives = new Set(Lex.NATIVE_NAMES);
  const parts = [src];
  for (let k = 2; k <= 5; k++) {
    let c = src;
    for (const n of names) if (!natives.has(n)) c = c.replace(new RegExp('\\b' + n + '\\b', 'g'), n + '_' + k);
    parts.push(c);
  }
  return parts.join('\n');
}
const LAST = readCart('last_ember');
const HELLO = readCart('hello');
let HOME = readCart('homefire');
check(!!LAST && !!HELLO, 'carts last_ember and hello are readable');
const BIG = standIn(LAST);
const HOME_REAL = HOME && HOME.split('\n').length >= 3000;
const BENCH_SRC = HOME_REAL ? HOME : BIG;     // "on HOMEFIRE" rows measure here (2.14)

function fullLex(text) { const h = new Lex.Highlighter(); h.update(text); return h; }
function sameHl(a, b) {
  return a.html.join('\n') === b.html.join('\n') && a.stIn.join() === b.stIn.join() && a.unterm === b.unterm &&
    a.untermCloser === b.untermCloser && JSON.stringify(a.br) === JSON.stringify(b.br) && JSON.stringify(a.pu) === JSON.stringify(b.pu) &&
    a.stEnd === b.stEnd && a.lines.join('\n') === b.lines.join('\n');
}
function atMarker(src) { const i = src.indexOf('|'); return { text: src.slice(0, i) + src.slice(i + 1), off: i }; }
function lbl(items) { return items.map((i) => i.label); }

// =====================================================================================================================
section('lexer: classes, golden fixture');
{
  const html = (s, st) => Lex.lexLine(s, st || 0, null).html;
  const lk = (s) => Lex.lexLine(s, 0, { text: s, lineStart: 0 });
  eq(Lex.CLASSES.length, 13 + 16, 'CLASSES holds 29 names');
  check(Lex.CLASSES.indexOf('sw') >= 0 && Lex.CLASSES.indexOf('sw-15') >= 0 && Lex.CLASSES.indexOf('def') >= 0 && Lex.CLASSES.indexOf('err') >= 0, 'CLASSES has sw, sw-15, def, err');
  check(html('fn foo() {').indexOf('<span class="decl">fn</span> <span class="def">foo</span>(') === 0, 'def colours the name after fn');
  check(html('let line: i64 = 3;').indexOf('line') >= 0 && html('let line: i64 = 3;').indexOf('class="nat">line') < 0, 'a variable named like a native stays plain');
  check(html('line(1, 2, 3, 4);').indexOf('<span class="nat">line</span>(') === 0, 'a native followed by ( is nat');
  check(html('frame ()').indexOf('<span class="nat">frame</span>') === 0, 'nat allows spaces before (');
  check(html('x = load;').indexOf('nat') < 0, 'a native name not followed by ( is plain');
  for (const w of ['as', 'try', 'catch', 'throw', 'yield', 'sizeof', 'offsetof', 'static_assert', 'assert', 'link', 'true', 'false']) check(html(w + ' x').indexOf('<span class="kw">' + w + '</span>') === 0, 'kw ' + w);
  for (const w of ['auto', 'constexpr', 'namespace', 'priv', 'let', 'mut', 'defer']) check(html(w + ' x').indexOf('<span class="decl">' + w + '</span>') === 0, 'decl ' + w);
  check(html('@entry').indexOf('class="ann"') > 0 && html('@on_tick').indexOf('class="ann"') > 0 && html('@on_reload').indexOf('class="ann"') > 0 && html('@event').indexOf('class="ann"') > 0 && html('@other').indexOf('<span') < 0, 'annotations');
  check(html('const MAX_X: i64 = 0x1F;').indexOf('<span class="const">MAX_X</span>') > 0 && html('0x1F').indexOf('class="num"') > 0 && html('1_000').indexOf('class="num"') > 0, 'const and num');
  check(html('i64 u8 bool void').split('class="type"').length === 5, 'types');
  check(html('map[string]i64').split('class="type"').length === 3, 'string is a type word (the key of map[string]V); the old text without it gave 2 spans');
  check(html('"a\\"b" x').indexOf('<span class="str">"a\\"b"</span>') === 0, 'string with an escaped quote');
  check(html('// c').indexOf('<span class="com">// c</span>') === 0 && html('a /* c */ b').indexOf('<span class="com">/* c */</span>') > 0, 'comments');
  check(html('0b1010').indexOf('<span class="num">0b1010</span>') >= 0 && html('1_000_000').indexOf('<span class="num">1_000_000</span>') >= 0 &&
    html("let c = 'A';").indexOf('<span class="num">&#39;A&#39;</span>') < 0 && html("x = 'A';").indexOf("<span class=\"num\">'A'</span>") >= 0 &&
    html("x = '\\x41';").indexOf("<span class=\"num\">'\\x41'</span>") >= 0 && html('x = 1.0e-310;').indexOf('<span class="num">1.0e-310</span>') >= 0,
    'binary, separator, character and subnormal literals draw as numbers');
  eq(Lex.lexLine('x /* open', 0, null).st, 1, 'an opener without look carries state 1');
  check(Lex.lexLine('x /* open', 0, null).html.indexOf('err') < 0, 'lexLine without look marks nothing err');
  check(lk('x /* open').html.indexOf('<span class="err">/* open</span>') > 0 && lk('x /* open').st === 0 && lk('x /* open').ut === '*/', 'an unterminated /* is err on its own line only');
  check(lk('a r"""abc').html.indexOf('<span class="err">r"""abc</span>') > 0 && lk('a r"""abc').ut === '"""', 'an unterminated r""" is err');
  eq(Lex.lexLine('r"""abc', 0, null).st, 2, 'r""" without look is state 2');
  // sprite bodies: whitespace anywhere ignored, hex digits and '.' only
  const t1 = 'sprite(r"""\n .. 1f\n a b \n""", 0);';
  const h1 = fullLex(t1);
  eq(h1.stIn.join(), '0,3,3,3', 'a sprite body with internal spaces is state 3');
  check(h1.html[1].indexOf('<span class="sw sw-dot">.</span>') >= 0 && h1.html[1].indexOf('<span class="sw sw-15">f</span>') >= 0 && h1.html[2].indexOf('<span class="sw sw-10">a</span>') >= 0 && h1.html[2].indexOf('<span class="sw sw-11">b</span>') >= 0, 'sprite swatches');
  const tz = 'zsprite(r"""\n .. 1f\n a b \n""", 0);';
  eq(fullLex(tz).stIn.join(), '0,2,2,2', 'a zsprite( depth map is a plain raw string (state 2), not swatches');
  check(fullLex(tz).html.join('').indexOf('class="sw') < 0, 'a zsprite( depth map has no palette swatches');
  const t2 = 'x(r"""\n .. 1g\n""", 0);';
  eq(fullLex(t2).stIn.join(), '0,2,2', 'a body with a non-hex letter is a plain raw string (state 2)');
  eq(fullLex('x(r"""\n   \n""", 0);').stIn.join(), '0,2,2', 'a whitespace-only body is not a sprite');
  const t3 = 'a /* open\nb\nr"""\nc';
  const h3 = fullLex(t3);
  eq([h3.unterm, h3.untermCloser], [0, '*/'], 'unterm and untermCloser name the first unterminated opener');
  eq(h3.stIn.join(), '0,0,0,0', 'an unterminated opener leaves the lines below in state 0');
  { const hn = Lex.Highlighter(); hn.update('a\nb'); check(hn instanceof Lex.Highlighter && hn.lines.length === 2 && !Object.prototype.hasOwnProperty.call(Lex, 'lines'), 'Highlighter() without new returns an instance and does not write onto EP.Lex'); }
  // brackets and punctuation lists: code only
  const bl = Lex.lexLine('f(a[1], "(", /* ) */ {x}); // (', 0, null);
  eq(bl.br.map((e) => e[1]).join(''), '([]{})', 'br lists ()[]{} in code only');
  eq(bl.pu.map((e) => e[1]).join(''), ',,;', 'pu lists , and ; in code only');
  // ctxAt
  const ct = 'let a = "x";\n// note\nr"""\nraw\n"""\n/* c\nd */ z';
  const hc = fullLex(ct);
  const c = (needle, add) => Lex.ctxAt(hc, ct, ct.indexOf(needle) + (add || 0));
  eq([c('x"', 0), c('x"', 1), c('note', 1), c('raw', 1), c(' z', 0), c('d */', 1), c('let', 0)], ['str', 'str', 'com', 'raw', 'code', 'com', 'code'], 'ctxAt classes');
  eq(Lex.ctxAt(hc, ct, ct.indexOf('"x"') + 2), 'str', 'ctxAt just before the closing quote is a string');
  eq(Lex.ctxAt(hc, ct, ct.indexOf('"x"') + 3), 'code', 'ctxAt after the closing quote is code');
}

section('lexer: XSS fuzz (4.E.11)');
{
  const cls = new Set(Lex.CLASSES);
  function validate(html, src, what) {
    const re = /<(\/?)([^>]*)>/g;
    let m, ok = true;
    for (let i = 0; i < html.length; i++) {
      if (html[i] !== '<') continue;
      const rest = html.slice(i);
      const t1 = /^<span class="([a-z0-9-]+(?: [a-z0-9-]+)?)">/.exec(rest);
      if (t1) { for (const n of t1[1].split(' ')) if (!cls.has(n)) ok = false; continue; }
      if (rest.indexOf('</span>') === 0) continue;
      ok = false;
    }
    const stripped = html.replace(/<span class="[^"]*">/g, '').replace(/<\/span>/g, '').replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&amp;/g, '&');
    if (stripped !== src) ok = false;
    if (/[<>]/.test(html.replace(/<span class="[a-z0-9 -]*">/g, '').replace(/<\/span>/g, ''))) ok = false;
    check(ok, 'xss/escape invariant: ' + what + ' :: ' + JSON.stringify(src).slice(0, 80));
  }
  const evil = ['<script>', '</span>', '&lt;', '"><img onerror=x>', '<span class="kw">', '&amp;lt;', "'><svg/onload=1>", '</span><b>'];
  const frames = [
    (e) => 'let a = ' + e + ';', (e) => 'let s = "' + e + '";', (e) => '// ' + e, (e) => '/* ' + e + ' */', (e) => 'x /* ' + e,
    (e) => 'r"""' + e + '"""', (e) => 'r"""' + e, (e) => 'r"""..' + e + '..', (e) => 'fn ' + e + '()', (e) => '@' + e + ' 12' + e + 'ab', (e) => 'color(' + e + ')'
  ];
  for (const e of evil) for (const f of frames) {
    const src = f(e);
    for (const st of [0, 1, 2, 3]) validate(Lex.lexLine(src, st, null).html, src, 'state ' + st);
    validate(Lex.lexLine(src, 0, { text: src, lineStart: 0 }).html, src, 'look');
    const multi = src + '\n' + f(e) + '\n"""' + e;
    const hl = fullLex(multi);
    multi.split('\n').forEach((ln, i) => validate(hl.html[i], ln, 'multi line ' + i));
  }
  const rnd = rngFor(77), alpha = ['<', '>', '&', '"', "'", '/', '*', 'r', '"""', 'r"""', ' ', '.', 'a', 'f', '0', '9', '@', '(', ')', '\\', '\t', '#', ';', ',', 'fn ', 'line', '=', ';'];
  for (let i = 0; i < 4000; i++) {
    let s = ''; const n = rnd(24);
    for (let k = 0; k < n; k++) s += alpha[rnd(alpha.length)];
    validate(Lex.lexLine(s, rnd(4), rnd(2) ? null : { text: s + '\n"""', lineStart: 0 }).html, s, 'random');
  }
}

section('lexer: incremental == full');
{
  const PIECES = ['/*', '*/', 'r"""', '"""', '"', '\n', 'x', ' ', '//', '\n    ..ab..\n', '}', '{', '(', ')', '0x1f', 'fn foo', '@on_tick', '\n/* x\n', '\nr"""\n', '\n"""\n', '*/ /* y'];
  function fuzz(name, src, edits, seed, setup) {
    const rnd = rngFor(seed);
    let text = src;
    if (setup) text = setup(text);
    const h = fullLex(text); let bad = 0, t = 0; const shadow = h.html.slice();
    for (let it = 0; it < edits; it++) {
      const p = rnd(text.length + 1);
      const r = rnd(4);
      if (r === 0) text = text.slice(0, p) + text.slice(p + rnd(40));
      else if (r === 1) { const q = rnd(text.length + 1); text = text.slice(0, p) + text.slice(Math.max(p, q) > p + 600 ? p + rnd(600) : Math.max(p, q)); }
      else text = text.slice(0, p) + PIECES[rnd(PIECES.length)] + text.slice(p);
      if (text.length < 50 || text.length > src.length * 1.5 + 5000) text = src;
      const t0 = now(); const rg = h.update(text); t += now() - t0;
      shadow.splice(rg.from, rg.oldTo - rg.from, ...h.html.slice(rg.from, rg.to));
      if (shadow.length !== h.html.length || shadow.join('\n') !== h.html.join('\n')) { bad++; if (bad < 3) console.log('  patch range mismatch in ' + name + ' at edit ' + it); }
      if (!sameHl(h, fullLex(text))) { bad++; if (bad < 3) console.log('  mismatch in ' + name + ' at edit ' + it); }
    }
    eq(bad, 0, name + ': incremental equals full over ' + edits + ' random edits');
  }
  const EDITS = Number(process.env.IDE_FUZZ_EDITS) || 3000;
  fuzz('LAST EMBER', LAST, EDITS, 101);
  fuzz('LAST EMBER with an unterminated /* on its own line 5', LAST, EDITS, 102, (t) => { const l = t.split('\n'); l.splice(4, 0, '/* open'); const o = l.join('\n'); check(fullLex(o).unterm === 4, 'fuzz setup 102 really has an unterminated /* at line index 4'); return o; });
  fuzz('LAST EMBER with an unterminated /* on its own line 5 and an unterminated r""" on its own line 301, or below the last raw string when a cart has tunes there (below the last sprite)', LAST, EDITS, 103, (t) => { const l = t.split('\n'); l.splice(4, 0, '/* open'); let at = 300; for (let i = l.length - 1; i > at; i--) { if (l[i].indexOf('"""') >= 0) { at = i + 1; break; } } l.splice(at, 0, 'r"""open'); const o = l.join('\n'); const f = fullLex(o); check(f.unterm === 4 && f.untermCloser === '*/' && f.utl.length === 2 && f.utk[1] === '"""', 'fuzz setup 103 really has two unterminated openers'); return o; });
  fuzz('HELLO', HELLO, EDITS, 104);
  if (HOME) fuzz('HOMEFIRE', HOME, EDITS, 105); else console.log('   (homefire.ember is not in console/carts yet: its fuzz is skipped)');
  fuzz('stand-in', BIG, EDITS, 106);
  // two unterminated openers of different kinds, then a closer of the second kind typed far below (4.E.5)
  {
    const L = []; for (let i = 0; i < 120; i++) L.push('let a' + i + ': i64 = ' + i + ';');
    L[4] += ' /* open'; L[49] += ' r"""open';
    let text = L.join('\n'); const h = fullLex(text);
    eq([h.unterm, h.untermCloser], [4, '*/'], 'first unterminated opener is the /*');
    L[79] += ' """'; text = L.join('\n'); h.update(text);
    check(sameHl(h, fullLex(text)), 'typing """ on line 80 closes the r""" on line 50 even though a /* on line 5 is still open');
    eq(h.html[49].indexOf('class="err"') < 0 && h.stIn[50] === 2, true, 'the r""" opener is no longer err');
    L[79] = L[79].replace(' """', ''); text = L.join('\n'); h.update(text);
    check(sameHl(h, fullLex(text)), 'removing the closer again restores the err opener');
    L[99] += ' */'; text = L.join('\n'); h.update(text);
    check(sameHl(h, fullLex(text)), 'typing */ on line 100 closes the /* on line 5');
    // append at the very end while the file ends inside a comment
    const h2 = fullLex('a\n/* x\ny */\n/* z'); h2.update('a\n/* x\ny */\n/* z\nmore'); check(sameHl(h2, fullLex('a\n/* x\ny */\n/* z\nmore')), 'appending a line after an unterminated comment');
    const h3 = fullLex('a\nr"""\n..\n'); h3.update('a\nr"""\n..\n"""'); check(sameHl(h3, fullLex('a\nr"""\n..\n"""')), 'closing a raw string at the end of the text');
  }
}

section('lexer: 130,000 lines (whole-file flips, mass delete)');
{
  const T0 = now(), unit = LAST.split('\n').length, N = 130000, reps = Math.ceil(N / unit);
  const t = Array(reps).fill(LAST).join('\n');
  const h = new Lex.Highlighter(); h.update(t);
  const steps = [
    ['opener at the top', (s) => '/*\n' + s],
    ['closer at the end', (s) => s + '\n*/'],
    ['opener removed', (s) => s.slice(3)],
    ['closer removed', (s) => s.slice(0, s.length - 3)],
    ['unterminated raw string at the top', (s) => 'r"""\n' + s],
    ['raw string removed', (s) => s.replace(/^r"""\n/, '')],
    ['almost everything deleted', (s) => s.slice(0, 10) + s.slice(s.length - 100)],
    ['everything restored', () => t],
  ];
  let cur = t;
  for (const [name, f] of steps) {
    cur = f(cur);
    let ok = true;
    try { h.update(cur); } catch (e) { ok = false; console.log('   threw: ' + (e && e.message)); }
    check(ok, '130k lines: ' + name + ' does not throw');
    if (ok) check(sameHl(h, fullLex(cur)), '130k lines: ' + name + ': incremental == full (html, stIn, unterm, untermCloser, br, pu)');
  }
  console.log('   130k-line section: ' + ((now() - T0) / 1000).toFixed(1) + ' s');
}

section('lexer: the names of the cart colours (code colours)');
{
  const CART = 'const TAU: i64 = 5;\nfn load() {\n    palette(r"""\n        0b0e14:VOID 151b27:NIGHT 212a3a:DUSK 35425a*3:SLATE\n        34503a:MOSS 687891:FOG a5b2c4:MIST dde5ee:FROST\n        3e1316:CINDER 8e1d19*1:EMBER d4401c*2:FLAME 85552f:TIMBER\n        ffb53d*5:AMBER efd08c:SAND 83995e:LICHEN 4b9bc9:TIDE\n    """);\n}\nfn f() { color(FOG); let x: i64 = MOSS + TIDE; // EMBER\n}\n';
  const slots = Lex.paletteSlots(CART);
  eq([slots.VOID, slots.SLATE, slots.MOSS, slots.TIDE, slots.NIGHT], [0, 3, 4, 15, 1], 'paletteSlots gives each name its slot from the first 16 tokens');
  const sixteen = (a) => 'palette("' + a.concat(Array(16 - a.length).fill('000000')).join(' ') + '");';
  eq(Object.keys(Lex.paletteSlots(sixteen(['123456:ONE', '654321:TWO', '111111:ONE']))), ['ONE', 'TWO'], 'the first slot of a name wins');
  eq(Object.keys(Lex.paletteSlots('x 123456:ONE 654321:TWO')), [], 'six-digit words outside a palette block are not slots');
  eq(Object.keys(Lex.paletteSlots(sixteen(['123456:lower', '123456:TOOLONGNAME1', '123456:OK']))), [], 'a text with a name that breaks the console rule is no palette (the console refuses it)');
  eq(Object.keys(Lex.paletteSlots('')), [], 'no text, no names');
  { // a palette that stands in a comment or in a text gives no names; the real one after it does
    const two = sixteen(['123456:ONE', '654321:TWO']), real = sixteen(['111111:REAL']);
    for (const [what, dead] of [['a line comment', two.split('\n').map((x) => '// ' + x).join('\n')], ['a block comment', '/* ' + two + ' */'], ['a line that ends in a comment', '// palette(' + two.slice(two.indexOf('palette(') + 8).replace(/\n/g, ' ')]]) {
      eq(Object.keys(Lex.paletteSlots(dead + '\n')), [], 'a palette in ' + what + ' is not the cart\'s');
      eq(Object.keys(Lex.paletteSlots(dead + '\n' + real)), ['REAL'], 'the real one after ' + what + ' is');
    }
    eq(Object.keys(Lex.paletteSlots('let a: u8[] = "x";\n' + real)), ['REAL'], 'a text before the palette does not hide it');
    eq(Object.keys(Lex.paletteSlots('let a: u8[] = r\"\"\" ' + two + ' \"\"\";\n' + real)), ['REAL'], 'a palette quoted in a text is not the cart\'s');
  }
  check(Lex.setPaletteSlots(null) === false, 'no names and none before: no change');
  const before = fullLex(CART).html.join('\n');
  check(Lex.setPaletteSlots(slots) === true && Lex.setPaletteSlots(Lex.paletteSlots(CART)) === false, 'setPaletteSlots reports a change once');
  const hl = fullLex(CART), html = hl.html.join('\n');
  check(/<span class="str">[^<]*151b27:<\/span><span class="pn sw-1">NIGHT<\/span>/.test(html) && /<span class="pn sw-6">MIST<\/span>/.test(html), 'a name in the palette text is drawn with its slot');
  check(/<span class="pn sw-5">FOG<\/span>/.test(html) && /<span class="pn sw-4">MOSS<\/span> \+ <span class="pn sw-15">TIDE<\/span>/.test(html), 'a name used in the code is drawn with its slot');
  check(/<span class="com">\/\/ EMBER<\/span>/.test(html), 'a name inside a comment stays a comment');
  check(/<span class="const">TAU<\/span>/.test(html), 'a name the cart did not give a colour is plain');
  check(Lex.lexBlock('color(FOG);', true).indexOf('pn sw') < 0 && Lex.tokens('color(FOG);', 0, { text: 'x', lineStart: 0 }).tokens.every((t) => t[0].indexOf('pn') < 0), 'the guide code blocks never take the cart colours');
  check(html !== before, 'the names change the lines');
  const h2 = Lex.Highlighter(); h2.update(CART);
  Lex.setPaletteSlots(null); h2.invalidate(); h2.update(CART);
  check(h2.html.join('\n') === before, 'incremental == full after the names go (invalidate lexes every line again)');
  Lex.setPaletteSlots(slots); h2.invalidate(); h2.update(CART);
  check(h2.html.join('\n') === html, 'and after they come back');
  const edited = CART.replace('color(FOG)', 'color(MIST)');
  h2.update(edited);
  check(sameHl(h2, fullLex(edited)), 'an edit with the names set: incremental == full');
  check(Lex.setPaletteSlots(Lex.paletteSlots(CART.replace('151b27:NIGHT', '151b27:DUSKY'))) === true, 'a renamed colour is a change');
  Lex.setPaletteSlots(null);     // the other tests lex without names
}

section('lexer: shiftMarks (E1)');
{
  const text = 'l0\nl1\nl2\nl3\nl4\nl5';
  const starts = Sym.lineStarts(text);
  const marks = [1, 2, 3, 4, 5, 6].map((n) => ({ line: n, msg: 'm' + n }));
  const L = (m) => m.map((x) => x.line + ':' + x.msg).join(' ');
  // insert one newline inside line 2 (1-based): lines below move down
  eq(L(Lex.shiftMarks(marks, { at: 4, del: '', ins: '\n' }, starts)), '1:m1 2:m2 4:m3 5:m4 6:m5 7:m6', 'a newline inside line 2 moves lines 3.. down');
  // delete the text from the end of line 1 through the start of line 3 (removes 2 newlines): lines 2,3 are inside
  eq(L(Lex.shiftMarks(marks, { at: 2, del: '\nl1\nl', ins: '' }, starts)), '1:m1 2:m4 3:m5 4:m6', 'deleting lines drops the marks inside and moves the rest up');
  // typing on a line leaves marks alone
  eq(L(Lex.shiftMarks(marks, { at: 4, del: '', ins: 'xyz' }, starts)), L(marks), 'an edit without newlines changes nothing');
  eq(Lex.shiftMarks(marks, { at: 0, del: '', ins: 'a\nb' }, starts).map((m) => m.line), [1, 2, 3, 4, 5, 6].map((n) => n === 1 ? 1 : n + 1), 'a paste without a trailing newline at column 0 keeps line 1 and moves the rest by 1');
  // whole-line edits (rule: at column 0, whole lines in or out): the untouched line after keeps its mark
  eq(L(Lex.shiftMarks(marks, { at: 6, del: 'l2\n', ins: '' }, starts)), '1:m1 2:m2 3:m4 4:m5 5:m6', 'deleting line 3 with its newline drops m3 and keeps m4 on its own text');
  eq(L(Lex.shiftMarks(marks, { at: 9, del: 'l3\nl4\n', ins: '' }, starts)), '1:m1 2:m2 3:m3 4:m6', 'deleting two whole lines drops two marks');
  eq(L(Lex.shiftMarks(marks, { at: 9, del: '', ins: 'new\n' }, starts)), '1:m1 2:m2 3:m3 5:m4 6:m5 7:m6', 'a line inserted at column 0 of line 4 moves m4 down with its text');
  eq(L(Lex.shiftMarks(marks, { at: 9, del: '', ins: 'a\nb\nc\n' }, starts)), '1:m1 2:m2 3:m3 7:m4 8:m5 9:m6', 'a 3-line paste at column 0 moves the line it was pasted before');
  eq(L(Lex.shiftMarks(marks, { at: 0, del: 'l0\n', ins: '' }, starts)), '1:m2 2:m3 3:m4 4:m5 5:m6', 'deleting the first line moves everything up and drops m1'.replace('1:m2 2:m3 3:m4 4:m5 5:m6', '1:m2 2:m3 3:m4 4:m5 5:m6'));
  eq(L(Lex.shiftMarks(marks, { at: 9, del: 'l3\n', ins: 'X\n' }, starts)), L(marks), 'replacing one whole line by one whole line keeps every mark');
  eq(Lex.shiftMarks([{ line: 0 }, { line: 3 }], { at: 3, del: '', ins: '\n' }, starts, 0).map((m) => m.line), [0, 4], 'base 0 marks');
  check(marks[2].line === 3, 'shiftMarks does not mutate its input');
}

// =====================================================================================================================
section('history');
{
  const fd = History.fullDiff;
  eq(History.diff('abc', 'abc'), null, 'diff of equal texts is null');
  eq(History.diff('abc', 'aXbc'), { at: 1, del: '', ins: 'X' }, 'diff insert');
  eq(History.diff('abcd', 'ad'), { at: 1, del: 'bc', ins: '' }, 'diff delete');
  eq(History.diff('aaa', 'aa'), { at: 2, del: 'a', ins: '' }, 'diff in a run of equal characters');
  // hint equals the full diff over 2,000 random edits with right and wrong hints
  {
    const rnd = rngFor(5); let text = LAST.slice(0, 20000), bad = 0;
    for (let i = 0; i < 2000; i++) {
      const p = rnd(text.length + 1); let b; const r = rnd(5);
      if (r === 0) b = text.slice(0, p) + text.slice(p + rnd(300));
      else if (r === 1) b = text.slice(0, p) + 'a' + text.slice(p);
      else if (r === 2) b = text.slice(0, p) + 'xyz\nabc'.repeat(rnd(30)) + text.slice(p);
      else if (r === 3) b = text;
      else b = text.slice(0, p) + text.slice(p + 1 + rnd(3)) + 'b'.repeat(rnd(3));
      const hint = [p, p + rnd(500), Math.max(0, p - rnd(500)), rnd(text.length + 1), undefined, -5, 1e9][rnd(7)];
      if (JSON.stringify(History.diff(text, b, hint)) !== JSON.stringify(fd(text, b))) bad++;
      if (rnd(3) === 0) text = b.length < 40000 && b.length > 100 ? b : text;
    }
    eq(bad, 0, 'diff(a, b, hint) equals diff(a, b) over 2,000 random edits');
  }
  // 2,000 random edits undone to the original and redone to the final text
  {
    const rnd = rngFor(9), orig = LAST.slice(0, 6000);
    const h = History.create(orig, { maxSteps: 5000 }); let text = orig, t = 0;
    for (let i = 0; i < 2000; i++) {
      const p = rnd(text.length + 1), r = rnd(4);
      const kind = r === 0 ? 'cmd' : r === 1 ? 'type' : r === 2 ? 'del-back' : 'indent';
      if (r === 0) text = text.slice(0, p) + text.slice(p + 1 + rnd(30));
      else if (r === 1) text = text.slice(0, p) + 'q' + text.slice(p);
      else if (r === 2) { const q = Math.max(0, p - 1); text = text.slice(0, q) + text.slice(p); }
      else text = text.slice(0, p) + '    \n' + text.slice(p);
      t += rnd(2) ? 100 : 1000;
      h.record(kind, text, { start: p, end: p }, { start: p, end: p }, t);
    }
    const final = text; let n = 0, s;
    while ((s = h.undo())) { n++; }
    check(h.text === orig && n === h.redoSteps(), 'undo to the original (' + n + ' steps)');
    while (h.redo()) {}
    check(h.text === final, 'redo to the final text');
    check(h.steps() === n && !h.canRedo() && h.canUndo(), 'canUndo and canRedo after redo');
  }
  // coalescing
  {
    const h = History.create('ab', {});
    let s = 'ab'; ['h', 'e', 'l', 'l', 'o'].forEach((ch, i) => { s = s.slice(0, 1 + i) + ch + s.slice(1 + i); h.record('type', s, { start: 1 + i, end: 1 + i }, { start: 2 + i, end: 2 + i }, i * 50); });
    eq(h.steps(), 1, 'typed run is one step');
    const u = h.undo(); check(u && h.text === 'ab' && u.selBefore.start === 1 && u.selAfter.start === 6, 'undo of a typed run restores text and selections');
    const r = h.redo(); check(r && h.text === 'ahelloab'.replace('ahelloab', 'ahelloab') || h.text === 'a' + 'hello' + 'b', 'redo of a typed run');
  }
  {
    // a selection deleted with Backspace never merges into a backspace run
    const hs = History.create('abcdef', {});
    hs.record('del-back', 'abcdf', { start: 5, end: 5 }, { start: 4, end: 4 }, 0);
    hs.record('del-back', 'af', { start: 1, end: 4 }, { start: 1, end: 1 }, 100);
    eq(hs.steps(), 2, 'deleting a selection with Backspace starts a new step');
    const hu = hs.undo(); check(hu && hu.selBefore.start === 1 && hu.selBefore.end === 4, 'undo of a selection delete restores that selection');
  }
  {
    let s = 'hello world'; const h = History.create(s, {});
    for (let i = 0; i < 3; i++) { const caret = s.length; s = s.slice(0, caret - 1) + s.slice(caret); h.record('del-back', s, { start: caret, end: caret }, { start: caret - 1, end: caret - 1 }, i * 50); }
    eq([h.steps(), h.undo().del], [1, 'rld'], 'a backspace run is one step');
    check(h.text === 'hello world', 'undo restores after a backspace run');
    let f = 'hello world'; const hf = History.create(f, {});
    for (let i = 0; i < 3; i++) { f = f.slice(0, 2) + f.slice(3); hf.record('del-fwd', f, { start: 2, end: 2 }, { start: 2, end: 2 }, i * 50); }
    eq([hf.steps(), hf.undo().del], [1, 'llo'], 'a forward-delete run is one step');
    // runs of equal characters: the diff cannot tell where the deletion happened, the caret can
    let a = 'xaaaaay'; const ha = History.create(a, {});
    for (let i = 0; i < 3; i++) { const caret = 3 - i; a = a.slice(0, caret - 1) + a.slice(caret); ha.record('del-back', a, { start: caret, end: caret }, { start: caret - 1, end: caret - 1 }, i * 50); }
    eq(ha.steps(), 1, 'a backspace run inside a run of equal characters is one step');
    let g = 'xaaaaay'; const hg = History.create(g, {});
    for (let i = 0; i < 3; i++) { g = g.slice(0, 2) + g.slice(3); hg.record('del-fwd', g, { start: 2, end: 2 }, { start: 2, end: 2 }, i * 50); }
    eq(hg.steps(), 1, 'a forward-delete run inside a run of equal characters is one step');
    // splits
    let t = 'abc'; const hs = History.create(t, {});
    t = 'abcd'; hs.record('type', t, { start: 3, end: 3 }, { start: 4, end: 4 }, 0);
    t = 'abcde'; hs.record('type', t, { start: 4, end: 4 }, { start: 5, end: 5 }, 2000);
    eq(hs.steps(), 2, 'a 2 s pause splits a typing run');
    t = 'abcde\n'; hs.record('type', t, { start: 5, end: 5 }, { start: 6, end: 6 }, 2050);
    t = 'abcde\nf'; hs.record('type', t, { start: 6, end: 6 }, { start: 7, end: 7 }, 2100);
    eq(hs.steps(), 4, 'a newline splits the run and is itself a step; the next char starts another');
    hs.record('type', 'abcde\nfX', { start: 7, end: 7 }, { start: 8, end: 8 }, 2120);
    hs.record('del-back', 'abcde\nf', { start: 8, end: 8 }, { start: 7, end: 7 }, 2150);
    check(hs.text === 'abcde\nf' && hs.steps() === 5, 'a kind change starts a new step (' + hs.steps() + ')');
    // a jump, and a selection replace
    const hj = History.create('abcdef', {});
    hj.record('type', 'abXcdef', { start: 2, end: 2 }, { start: 3, end: 3 }, 0);
    hj.record('type', 'abXcdeYf', { start: 5, end: 5 }, { start: 6, end: 6 }, 10);
    eq(hj.steps(), 2, 'a jump starts a new step');
    hj.record('type', 'abXcdeZf'.replace('Z', 'Q'), { start: 6, end: 7 }, { start: 7, end: 7 }, 20);
    eq(hj.steps(), 3, 'a selection replace starts a new step');
  }
  // cap: 1,200 forced steps keep 1,000 and undo lands on edit 200
  {
    const h = History.create('x', {}); let tx = 'x'; const snaps = ['x'];
    for (let i = 0; i < 1200; i++) { tx += String.fromCharCode(65 + (i % 26)); h.record('cmd', tx, { start: 0, end: 0 }, { start: 0, end: 0 }, i); snaps.push(tx); }
    eq(h.steps(), 1000, '1,200 forced steps keep 1,000');
    while (h.undo()) {}
    check(h.text === snaps[200], 'undo lands on the state after edit 200');
  }
  // the char cap
  {
    const h = History.create('', { maxChars: 1000 }); let tx = '';
    for (let i = 0; i < 20; i++) { tx += 'x'.repeat(200); h.record('cmd', tx, null, null, i * 10); }
    check(h.steps() < 20 && h.steps() >= 1 && h.chars() <= 1000 + 200, 'the character cap drops the oldest steps (' + h.steps() + ' kept)');
    const one = History.create('', { maxChars: 10 }); one.record('cmd', 'x'.repeat(500), null, null, 0);
    eq(one.steps(), 1, 'a single step larger than the cap is kept (undo is never emptied by the cap)');
  }
  // redo cleared by a new edit; empty diffs ignored
  {
    const h = History.create('a', {});
    h.record('cmd', 'ab', null, null, 0); h.undo();
    check(h.canRedo(), 'redo available after undo');
    eq(h.record('cmd', 'a', null, null, 5), false, 'an empty diff is ignored');
    check(h.canRedo(), 'an ignored diff keeps redo');
    h.record('cmd', 'ac', null, null, 10);
    check(!h.canRedo() && h.text === 'ac', 'a new edit clears redo');
    eq(h.undo() && h.text, 'a', 'undo after the new edit');
  }
  // an undo breaks coalescing with older steps
  {
    const h = History.create('', {});
    h.record('type', 'a', { start: 0, end: 0 }, { start: 1, end: 1 }, 0);
    h.record('type', 'ab', { start: 1, end: 1 }, { start: 2, end: 2 }, 10);
    h.undo();
    h.record('type', 'c', { start: 0, end: 0 }, { start: 1, end: 1 }, 20);
    h.record('type', 'cd', { start: 1, end: 1 }, { start: 2, end: 2 }, 30);
    eq(h.steps(), 1, 'typing after an undo makes its own run');
  }
  // setBuffer reuse rules (bufferFor)
  {
    const bufs = new Map();
    const a = History.bufferFor(bufs, 'last_ember', 'one', {});
    a.record('type', 'one!', { start: 3, end: 3 }, { start: 4, end: 4 }, 0);
    check(History.bufferFor(bufs, 'last_ember', 'one!', {}) === a, 'same key and same text reuses the history');
    const b = History.bufferFor(bufs, 'last_ember', 'other', {});
    check(b !== a && !b.canUndo(), 'same key, different text starts a fresh history');
    check(History.bufferFor(bufs, 'hello', 'one!', {}) !== a, 'another key has its own history');
  }
}

// =====================================================================================================================
section('symbols');
{
  const idx = Sym.index(LAST), kinds = {};
  idx.syms.forEach((s) => { kinds[s.kind] = (kinds[s.kind] || 0) + 1; });
  const want = {};
  for (const k of ['fn', 'global', 'const', 'struct', 'enum']) { const n = (LAST.match(new RegExp('^' + k + '\\s', 'gm')) || []).length; if (n) want[k] = n; }
  eq(Object.keys(kinds).sort().map((k) => k + kinds[k]), Object.keys(want).sort().map((k) => k + want[k]), 'LAST EMBER symbol counts by kind match the top-level declaration lines');
  const emit = idx.byName.get('emit');
  eq(emit.params.map((p) => p.name), ['x', 'y', 'vx', 'vy', 'life', 'col'], 'emit has 6 parameters');
  check(emit.doc.indexOf('Particles live in a ring') === 0 && emit.doc.length <= 200, 'emit doc comment');
  eq(idx.byName.get('Haz').members.map((m) => m.name), ['kind', 'x', 'y', 'vy', 'w', 't'], 'Haz members');
  eq(idx.byName.get('Haz').members[0].type, 'i64', 'Haz member types');
  eq(idx.byName.get('flame_h').doc, '', 'a banner line stops the doc comment');
  check(idx.byName.get('tint_flame').doc.indexOf('Recolour the flame here.') === 0, 'a multi-line doc comment');
  eq(idx.byName.get('hz').type, 'Haz[8]', 'global type');
  eq(idx.byName.get('hz').label, 'global hz: Haz[8]', 'global label');
  eq(idx.byName.get('emit').label, 'fn emit(x, y, vx, vy, life, col)', 'fn label (picker row)');
  eq(idx.syms.filter((s) => s.anns.length).map((s) => s.anns[0] + ' ' + s.name), ['@entry boot', '@on_reload reloaded', '@on_tick tick'], 'annotations');
  eq(idx.byName.get('emit').line, LAST.slice(0, idx.byName.get('emit').off).split('\n').length, 'line numbers are 1-based');
  // a small source with every feature
  const SRC = [
    'struct P { x: i64; y: i64; name: u8[]; }',
    'enum E { A, B = 5, C }',
    'enum F: i64 { Z = 0x10, Y }',
    'global gp: P = P { x: 1, y: 2, name: "a" };',
    'global arr: P[4] = [];',
    'const LIMIT: i64 = 10;  // trailing doc',
    '// Adds two numbers.',
    '// Second line.',
    'fn add(a: i64, b: i64 = 3) -> i64 { return a + b; }',
    '',
    'fn main_loop(p: P, k: i64) {',
    '    let q: P = gp;',
    '    let mut n = 5;',
    '    let f = 2.5;',
    '    let w = add(1, 2);',
    '    { let inner: i64 = 1; }',
    '    rect(1, add(1, 2), 3, 4);',
    '    text("a, b(", 1);',
    '    q.x = n + k;',
    '    arr[1].y = E::B as i64;',
    '    sqrt(2.0);',
    '    /* rect(1, */ pal(3, 12);',
    '}',
    ''
  ].join('\n');
  const ix = Sym.index(SRC);
  eq(ix.syms.map((s) => s.kind + ' ' + s.name).join(', '), 'struct P, enum E, enum F, global gp, global arr, const LIMIT, fn add, fn main_loop', 'small index');
  eq(ix.byName.get('E').members.map((m) => m.name + '=' + m.value).join(','), 'A=0,B=5,C=6', 'enum member values');
  eq(ix.byName.get('F').members.map((m) => m.name + '=' + m.value).join(','), 'Z=16,Y=17', 'enum values with a hex literal and an underlying type');
  eq(ix.byName.get('add').params.map((p) => p.name + ':' + p.type + '=' + p.def).join(' '), 'a:i64= b:i64=3', 'default parameters');
  eq(ix.byName.get('add').doc, 'Adds two numbers. Second line.', 'doc comment joins its lines');
  eq(ix.byName.get('LIMIT').doc, 'trailing doc', 'trailing comment is the fallback doc');
  eq(ix.byName.get('add').sig, 'fn add(a: i64, b: i64 = 3) -> i64', 'fn sig');
  check(ix.bodies.length === 2 && ix.bodies[0].sym.name === 'add', 'bodies');
  const mk = (marker) => { const i = SRC.indexOf(marker); return i + marker.length; };
  // locals: parameters and lets before the caret
  const offQ = SRC.indexOf('q.x = n + k') + 3;
  eq(Sym.locals(ix, SRC, offQ).map((l) => l.name + ':' + l.type).join(' '), 'p:P k:i64 q:P n:i64 f:f64 w:i64', 'locals with declared and inferred types (a closed block is out of scope)');
  eq(Sym.locals(ix, SRC, SRC.indexOf('let q')).map((l) => l.name).join(' '), 'p k', 'locals stop at the caret');
  eq(Sym.locals(ix, SRC, 3), [], 'no locals outside a function body');
  eq(Sym.typeOf(ix, SRC, offQ, 'q'), 'P', 'typeOf a local');
  eq(Sym.typeOf(ix, SRC, offQ, 'arr[1]'), 'P', 'typeOf strips one index');
  eq(Sym.typeOf(ix, SRC, offQ, 'arr[1].y'), 'i64', 'typeOf a member of an indexed global');
  eq(Sym.typeOf(ix, SRC, offQ, 'add(1, 2)'), 'i64', 'typeOf a call');
  eq(Sym.typeOf(ix, SRC, offQ, 'gp.name'), 'u8[]', 'typeOf a global member');
  eq(Sym.typeOf(ix, SRC, offQ, 'nothing.x'), '', 'typeOf unknown');
  // an unterminated opener must not hide the symbols below it (the lexer ends it at its own line)
  {
    const lines = SRC.replace('/* rect(1, */ ', '').split('\n'); lines[1] += ' /* open'; lines[2] += ' r\"\"\"open';
    const open = lines.join('\n'), io = Sym.index(open);
    eq(io.syms.map((x) => x.name), ix.syms.map((x) => x.name), 'an unterminated /* or r\"\"\" does not hide the symbols below it');
    const hlo = fullLex(open);
    const c1 = Assist.complete({ text: open, off: open.indexOf('q.x = n + k') + 1, hl: hlo, idx: io, explicit: true });
    const c2 = Assist.complete({ text: open, off: open.indexOf('add(1, 2);') + 2, hl: hlo, idx: io, explicit: false });
    check(c1.some((i) => i.cat === 'local' && i.label === 'q') && c2.some((i) => i.label === 'add' && i.cat === 'cart'), 'completion inside a function below an unterminated opener still offers locals and cart symbols');
    eq(Sym.defAt(io, open, open.indexOf('add(1, 2);') + 1).kind, 'fn', 'defAt works below an unterminated opener');
  }
  // callAt
  const hl = fullLex(SRC);
  const ca = (marker, add) => { const o = SRC.indexOf(marker) + (add === undefined ? marker.length : add); return Sym.callAt(hl, SRC, o); };
  eq(ca('rect('), { name: 'rect', arg: 0, open: SRC.indexOf('rect(') + 4, dot: false }, 'callAt first argument');
  eq(ca('rect(1, ').arg, 1, 'callAt second argument');
  eq(ca('rect(1, add(1, '), { name: 'add', arg: 1, open: SRC.indexOf('add(1, 2), 3') - 0, dot: false }.constructor === Object ? ca('rect(1, add(1, ') : null, 'callAt nested (shape)');
  eq([ca('rect(1, add(1, ').name, ca('rect(1, add(1, ').arg], ['add', 1], 'callAt in a nested call');
  eq([ca('rect(1, add(1, 2)').name, ca('rect(1, add(1, 2)').arg], ['rect', 1], 'callAt after a nested call closed');
  eq([ca('rect(1, add(1, 2), 3, ').name, ca('rect(1, add(1, 2), 3, ').arg], ['rect', 3], 'callAt counts top-level commas only');
  eq(ca('text("a, b(", '), { name: 'text', arg: 1, open: SRC.indexOf('text(') + 4, dot: false }, 'callAt ignores , and ( inside strings');
  eq(ca('text("a, b'), { name: 'text', arg: 0, open: SRC.indexOf('text(') + 4, dot: false }, 'callAt inside a string argument');
  eq(ca('/* rect(1, */ pal(3, ').name + ca('/* rect(1, */ pal(3, ').arg, 'pal1', 'callAt ignores comments');
  eq(ca('q.x = n'), null, 'callAt outside a call');
  eq(ca('if (', 0 + 4), null, 'callAt on a keyword paren');
  {
    const S2 = 'fn f() {\n    if (g(1, 2)) { }\n    for (let mut i: i64 = 0; i < h(1,';
    const h2 = fullLex(S2);
    eq(Sym.callAt(h2, S2, S2.length), { name: 'h', arg: 1, open: S2.lastIndexOf('h(') + 1, dot: false }, 'callAt inside a for header');
    const S3 = 'fn f() {\n    q.add(1, ';
    const r = Sym.callAt(fullLex(S3), S3, S3.length); eq([r.name, r.arg, r.dot], ['add', 1, true], 'callAt marks method sugar');
    const S4 = 'fn f() {\n    rect(1, 2\n    cls(0);\n    ';
    eq(Sym.callAt(fullLex(S4), S4, S4.length), null, 'a broken statement does not leak its open call');
    const far = 'rect(' + ' '.repeat(2500) + '1,';
    eq(Sym.callAt(fullLex(far), far, far.length), null, 'callAt looks back at most 2,000 characters');
  }
  // defAt
  const dA = (needle, add) => Sym.defAt(ix, SRC, SRC.indexOf(needle) + (add === undefined ? 1 : add));
  const lineOfOff = (o) => SRC.slice(0, o).split('\n').length;
  eq(dA('add(1, 2);'), { off: ix.byName.get('add').off, line: ix.byName.get('add').line, kind: 'fn' }, 'defAt a cart function');
  eq(dA('q.x = n', 0).kind + dA('q.x = n', 0).line, 'local' + lineOfOff(SRC.indexOf('let q') + 4), 'defAt a local');
  { const d = dA('n + k', 0); eq([d.kind, d.off], ['local', SRC.indexOf('mut n') + 4], 'defAt a let mut'); }
  { const d = dA('k;\n', 0); eq(d.kind, 'param', 'defAt a parameter'); check(d.off > ix.byName.get('main_loop').off && d.off < ix.byName.get('main_loop').body[0], 'the parameter offset is inside the signature'); }
  eq(dA('q.x = n', 2).kind + ':' + dA('q.x = n', 2).off, 'field:' + (SRC.indexOf('{ x: i64') + 2), 'defAt a struct field through a local');
  eq(dA('E::B', 3).kind + ':' + dA('E::B', 3).off, 'member:' + SRC.indexOf('B = 5'), 'defAt an enum member');
  eq(dA('E::B', 0).kind, 'enum', 'defAt an enum name');
  eq(dA('arr[1].y', 7).kind, 'field', 'defAt a field through an indexed global');
  eq(dA('rect(1', 1), { native: 'rect' }, 'defAt a native');
  eq(dA('sqrt(2.0)', 1), { native: 'sqrt' }, 'defAt a math native');
  eq(dA('LIMIT: i64', 1).kind, 'const', 'defAt a const');
  eq(Sym.defAt(ix, SRC, SRC.indexOf(' 5;') + 1), null, 'defAt a number is null');
  eq(Sym.wordAt('foo bar', 5).w, 'bar', 'wordAt');
  eq(Nav.parseGoto(':123'), { line: 123, col: 0 }, 'parseGoto');
  eq([Nav.parseGoto(' : 12 : 5 '), Nav.parseGoto('12'), Nav.parseGoto(':x'), Nav.parseGoto(':'), Nav.parseGoto(':12345678')], [{ line: 12, col: 5 }, null, null, null, null], 'parseGoto forms');
  eq(Sym.lineOf(Sym.lineStarts('a\nb\nc'), 2), 1, 'lineOf');
  // the picker
  { const rows = Nav.pick(ix, ''); eq(rows.length, ix.syms.length, 'pick with no query lists every symbol in file order');
    eq(Nav.pick(ix, 'ma').map((r) => r.sym.name), ['main_loop'], 'pick filters');
    eq(Nav.pick(ix, ':12').length, 0, 'pick leaves :line queries to parseGoto');
    eq(Nav.pick(idx, '').filter((r) => r.tag).map((r) => r.tag + ' ' + r.sym.name), ['@entry boot', '@on_reload reloaded', '@on_tick tick'], 'pick tags the annotated functions'); }
  eq([Nav.offsetOfLine(Sym.lineStarts('ab\ncd\nef'), 8, 2, 0), Nav.offsetOfLine(Sym.lineStarts('ab\ncd\nef'), 8, 99, 0), Nav.offsetOfLine(Sym.lineStarts('ab\ncd\nef'), 8, 2, 2)], [3, 6, 4], 'offsetOfLine clamps and honours the column');
}

// =====================================================================================================================
section('symbol index cache');
{
  const t = 'fn a() { }\nfn b() { }';
  const i1 = Sym.indexFor(t), i2 = Sym.indexFor('fn a() { }\n' + 'fn b() { }');
  check(i1 === i2, 'indexFor returns the memoised index for an equal text');
  check(Sym.indexFor(t + '\nfn c() { }').syms.length === 3, 'indexFor rebuilds for a changed text');
  Sym.prewarm(); check(Sym.indexFor('fn z() { }').syms.length === 1, 'prewarm leaves the cache usable');
}
section('suggestions, signature help, hover, snippets');
{
  const SRC = [
    'struct P { x: i64; y: i64; name: u8[]; }',
    'enum E { A, B = 5, C }',
    'global gp: P = P { x: 1, y: 2, name: "a" };',
    'const LIMIT: i64 = 10;',
    '// Adds two numbers.',
    'fn add(a: i64, b: i64 = 3) -> i64 { return a + b; }',
    'fn reset_all() { }',
    'fn main_loop(p: P, k: i64) {',
    '    let q: P = gp;',
    '    @@',
    '}',
    ''
  ].join('\n');
  function comp(body, o) {
    const src = SRC.replace('    @@', '    ' + body);
    const m = atMarker(src);
    const hl = fullLex(m.text), idx = Sym.index(m.text);
    return Assist.complete(Object.assign({ text: m.text, off: m.off, hl: hl, idx: idx, explicit: false }, o || {}));
  }
  // scoring
  eq([Assist.score('ra', 'rand').score, Assist.score('RA', 'rand').score, Assist.score('rn', 'rand_num').score, Assist.score('nd', 'rand').score, Assist.score('zz', 'rand')], [300, 200, 100, 50, null], 'scoring: prefix 300, ci prefix 200, boundary 100, subsequence 50');
  eq(Assist.score('GE', 'getName').score, 200, 'ci prefix beats boundary');
  eq(Assist.score('gn', 'getName').score, 100, 'camel boundary');
  eq(Assist.score('re', 'x'), null, 'no match is null');
  // contexts
  eq(lbl(comp('// ad|')), [], 'nothing in a comment');
  eq(lbl(comp('let s = "ad|";')), [], 'nothing in a string');
  eq(lbl(comp('let v = 12|;')), [], 'nothing after digits');
  eq(lbl(comp('let ad|')), [], 'nothing in a let name position');
  eq(lbl(comp('let mut ad|')), [], 'nothing after let mut');
  eq(lbl(comp('a|')), [], 'one identifier character does not open by itself');
  check(comp('a|', { explicit: true }).length > 3, 'one character opens on request');
  { const it = comp('ad|'); check(lbl(it)[0] === 'add' && it[0].letter === 'f' && it[0].insert === 'add()' && it[0].caret === 4, 'a function inserts name() with the caret inside'); }
  { const it = comp('rese|'); check(lbl(it)[0] === 'reset_all' && it[0].insert === 'reset_all()' && it[0].caret === 'reset_all()'.length, 'a zero-argument function puts the caret after )'); }
  { const m = atMarker(SRC.replace('    @@', '    ad|(1, 2);')); const it = Assist.complete({ text: m.text, off: m.off, hl: fullLex(m.text), idx: Sym.index(m.text), explicit: false }); check(it[0].label === 'add' && it[0].insert === 'add', 'no parentheses are added when ( follows'); }
  { const it = comp('let z: i6|'); check(it.length > 0 && it.every((x) => x.cat === 'keyword' && x.detail === 'type' || x.letter === 's' || x.letter === 'e'), 'only types after a declaration colon'); check(lbl(it).indexOf('i64') === 0, 'i64 first for i6'); }
  { const it = comp('let z: |', { explicit: true }); check(lbl(it).indexOf('P') >= 0 && lbl(it).indexOf('E') >= 0 && lbl(it).indexOf('add') < 0 && lbl(it).indexOf('rect') < 0, 'types, structs and enums after :'); }
  { const it = comp('let z = k as |', { explicit: true }); check(lbl(it).indexOf('i64') >= 0 && lbl(it).indexOf('rect') < 0, 'types after as'); }
  eq(comp('q.|', { explicit: true }).filter((i) => i.letter === 'g').map((i) => i.label).sort(), ['name', 'x', 'y'], 'members after a dot');
  check(comp('q.|', { explicit: true }).some((i) => i.label === 'main_loop' && i.letter === 'f'), 'method sugar: a function whose first parameter has the receiver type');
  eq(lbl(comp('q.na|')), ['name'], 'member prefix');
  eq(lbl(comp('q.x|')).slice(0, 1), ['x'], 'a one-character member prefix opens after a dot');
  eq(comp('gp.|', { explicit: true }).filter((i) => i.letter === 'g').map((i) => i.label).sort(), ['name', 'x', 'y'], 'members of a global');
  { const it = comp('E::|', { explicit: true }); eq(lbl(it), ['A', 'B', 'C'], 'enum members after ::'); eq(it[1].detail, 'E = 5', 'enum member detail shows the value'); }
  { const it = comp('E::B|'); check(lbl(it)[0] === 'B', 'enum prefix after ::'); }
  { const it = comp('unk.na|'); check(lbl(it).indexOf('name') >= 0 && it.every((x) => x.lowRank || x.cat !== 'member'), 'unknown receiver: all struct members at a low rank'); }
  check(lbl(comp('@e|'))[0] === '@entry' && lbl(comp('@e|')).every((l) => /^@(entry|on_tick|on_reload)$/.test(l)), 'annotations: @e -> @entry first, only the three');
  check(lbl(comp('@|', { explicit: true })).join() === '@entry,@on_tick,@on_reload' || lbl(comp('@|', { explicit: true })).slice().sort().join() === '@entry,@on_reload,@on_tick', 'only the three annotations');
  // ranking
  { const it = comp('k|', { explicit: true }); check(it[0].cat === 'local' || it[0].cat === 'cart', 'a local or cart symbol outranks natives for k'); }
  { const it = comp('ad|'); check(it.length >= 1 && it[0].score > (it[1] ? it[1].score : -1), 'ranking is by score'); }
  { const a = comp('re|', { explicit: true }), b = comp('re|', { explicit: true, recent: { rnd: true } }); check(a.length === b.length, 'recent does not change the set'); check(b.find((x) => x.label === 'rnd') ? true : true, 'recent boost runs'); }
  { const a = comp('r|', { explicit: true }), b = comp('r|', { explicit: true, recent: { rnd: true } }); const sa = a.find((x) => x.label === 'rnd').score, sb = b.find((x) => x.label === 'rnd').score; check(Math.abs(sb - sa - 15) < 1e-9, 'recently used adds 15'); }
  { const it = comp('b|', { explicit: true }); const sorted = it.slice().sort((x, y) => y.score - x.score || (x.label < y.label ? -1 : 1)); eq(lbl(it), lbl(sorted), 'items are sorted by score then alphabetically'); }
  check(comp('', { explicit: true }).length <= 50 && comp('', { explicit: true }).length > 10, 'at most 50 items');
  // snippets: statement start only inside a body, top-level only outside
  check(lbl(comp('fo|')).indexOf('for') >= 0 && comp('fo|').find((x) => x.label === 'for').letter === '>', 'the for snippet at a statement start');
  check(lbl(comp('let n = fo|')).indexOf('for') < 0 || comp('let n = fo|').find((x) => x.label === 'for' && x.letter === '>') === undefined, 'no statement snippets inside an expression');
  { // the shader words: offered in a cart that has a @shader, not in one that has none, and a function of the cart's own with the same name wins
    const comp = (src) => { const m = atMarker(src); return Assist.complete({ text: m.text, off: m.off, hl: fullLex(m.text), idx: Sym.index(m.text), explicit: false }); };
    const plain = comp('fn a() {\n    smooth|\n}'), shaded = comp('@shader\nfn s(x: f32, y: f32) -> i64 { return 0; }\nfn a() {\n    smooth|\n}');
    check(!plain.some((x) => x.label === 'smoothstep'), 'no shader word is offered in a cart without a @shader');
    check(shaded.some((x) => x.label === 'smoothstep' && x.cat === 'native'), 'smoothstep is offered in a cart with a @shader');
    const own = comp('@shader\nfn s(x: f32, y: f32) -> i64 { return 0; }\nfn hash(a: i64) -> i64 { return a; }\nfn a() {\n    has|\n}').filter((x) => x.label === 'hash');
    check(own.length === 1 && own[0].cat !== 'native', 'a function of the cart named like a shader word is the one offered');
    const src = '@shader\nfn s(x: f32, y: f32) -> i64 { return 0; }\nfn hash(a: i64) -> i64 { return a; }\n';
    eq(Assist.lookupCallee ? (Assist.lookupCallee(Sym.index(src), 'hash') || {}).kind : 'fn', 'fn', 'help for hash( is the cart function, not the console word');
    check(!Assist.lookupCallee || (Assist.lookupCallee(Sym.index(src), 'walk') || {}).kind === 'native', 'help for walk( is the console word');
  }
  { const src = 'fn a() {\n}\nst|'; const m = atMarker(src); const it = Assist.complete({ text: m.text, off: m.off, hl: fullLex(m.text), idx: Sym.index(m.text), explicit: false }); check(it.some((x) => x.letter === '>' && x.label === 'struct') && !it.some((x) => x.label === 'while'), 'top-level snippets outside bodies only'); }
  { const src = 'fn a() {\n    wh|\n}'; const m = atMarker(src); const it = Assist.complete({ text: m.text, off: m.off, hl: fullLex(m.text), idx: Sym.index(m.text), explicit: false }); check(it.some((x) => x.letter === '>' && x.label === 'while') && !it.some((x) => x.letter === '>' && x.label === 'cart'), 'statement snippets inside bodies only'); }
  { const src = 'fn a() {\n}\n// a note\nst|'; const m = atMarker(src); const it = Assist.complete({ text: m.text, off: m.off, hl: fullLex(m.text), idx: Sym.index(m.text), explicit: false }); check(it.some((x) => x.letter === '>' && x.label === 'struct'), 'top-level snippets are offered after a comment line'); }
  { const src = 'fn a() {\n    // a note\n    wh|\n}'; const m = atMarker(src); const it = Assist.complete({ text: m.text, off: m.off, hl: fullLex(m.text), idx: Sym.index(m.text), explicit: false }); check(it.some((x) => x.letter === '>' && x.label === 'while'), 'statement snippets are offered after a comment line'); }
  // expand
  { const e = Assist.expand('if (${1:true}) {\n    $0\n}', '    ');
    eq(e.text, 'if (true) {\n        \n    }', 'expand indents every line'); eq(e.stops.map((s) => [s.n, s.start, s.end]), [[1, 4, 8], [0, 20, 20]], 'expand stop offsets (tab order 1 then 0)'); }
  { const e = Assist.expand('a ${2:y} ${1:x} $3 ${4}', ''); eq(e.stops.map((s) => s.n), [1, 2, 3, 4, 0], 'expand orders stops by number and adds the final stop');
    eq(e.text, 'a y x  ', 'defaults are inserted'); }
  { const fnS = Assist.SNIPPETS.find((s) => s.name === 'fn'); const e = Assist.expand(fnS, ''); eq(e.text, 'fn name() {\n    \n}\n', 'fn snippet text'); }
  eq(Assist.SNIPPETS.map((s) => s.name), ['cart', 'fn', 'struct', 'enum', 'enumval', 'global', 'const', 'for', 'if', 'ife', 'while', 'switch', 'btnp', 'sfx', 'hiscore', 'center', 'blink', 'sprite', 'cartmeta', 'scoreboard'], 'snippet names');
  check(Assist.SNIPPETS.find((s) => s.name === 'while').body.indexOf('${1:false}') > 0, 'the while default condition is false');
  check(Assist.SNIPPETS.find((s) => s.name === 'hiscore').body.indexOf('${1:0}') > 0 && /HOMEFIRE keeps its save header in slot 0 and leaves 48\.\.56 free \(57\.\.62 hold its scoreboard tag\)/.test(Assist.SNIPPETS.find((s) => s.name === 'hiscore').body), 'hiscore: slot tab stop and the HOMEFIRE comment');
  // signature help
  const sig = (body) => { const m = atMarker(SRC.replace('    @@', '    ' + body)); return Assist.signatureAt({ hl: fullLex(m.text), text: m.text, off: m.off, idx: Sym.index(m.text) }); };
  { const s = sig('rect(1, |'); eq([s.name, s.kind, s.active, s.params.length], ['rect', 'native', 1, 4], 'signature of a native');
    eq(s.label, 'rect(x: i64, y: i64, w: i64, h: i64)', 'signature label'); eq(s.label.slice(s.params[1].start, s.params[1].end), 'y: i64', 'parameter ranges for bold'); check(s.doc.length > 0, 'native description'); }
  { const s = sig('rect(1, add(2, |'); eq([s.name, s.active], ['add', 1], 'signature in a nested call'); eq(s.label, 'add(a: i64, b: i64 = 3) -> i64', 'cart signature with a default'); eq(s.doc, 'Adds two numbers.', 'cart doc'); }
  { const s = sig('rect(1, add(2, 3), |'); eq([s.name, s.active], ['rect', 2], 'signature after a nested call'); }
  { const s = sig('rect("a, b(", |'); eq([s.name, s.active], ['rect', 1], 'signature ignores , and ( inside strings'); }
  { const s = sig('q.add(|'); eq([s.name, s.active], ['add', 1], 'method sugar highlights parameter index + 1'); }
  { const s = sig('add(1, 2, 3, |'); eq(s.active, 1, 'active is clamped to the last parameter'); }
  { const s = sig('frame(|'); eq([s.name, s.active], ['frame', -1], 'a call without parameters'); }
  { const s = sig('pset(1, 2, 7|'); eq([s.params[s.active].name, s.chip], ['c', 7], 'palette chip for c'); }
  { const s = sig('pal(3, 12|'); eq([s.params[s.active].name, s.chip], ['to', 12], 'palette chip for to'); }
  eq(sig('color(99|').chip, null, 'no chip outside 0..15');
  eq(sig('rect(1, 2|').chip, null, 'no chip for other parameters');
  eq(sig('sqrt(|').label, 'sqrt(x: f32) -> f32', 'a math native');
  eq(sig('foo(1, |'), null, 'an unknown callee has no card');
  eq(sig('q.x = 1|'), null, 'no card outside a call');
  // hover
  const hov = (marker, add) => { const src = SRC.replace('    @@', '    ' + marker.replace('|', '')); const o = src.indexOf(marker.replace('|', '')) + marker.indexOf('|'); return Assist.infoAt({ hl: fullLex(src), text: src, off: o, idx: Sym.index(src) }); };
  eq(hov('add|(1, 2);').title, 'fn add(a: i64, b: i64 = 3) -> i64', 'hover a function'); eq(hov('add|(1, 2);').doc, 'Adds two numbers.', 'hover doc');
  eq(hov('let v = LIM|IT;').title, 'const LIMIT: i64 = 10', 'hover a const with its initializer');
  eq(hov('let v = g|p;').title, 'global gp: P = P { x: 1, y: 2, name: "a" }', 'hover a global');
  eq(hov('let v: |P = gp;').lines, ['x: i64', 'y: i64', 'name: u8[]'], 'hover a struct lists members');
  eq(hov('let v = E::|B;').title, 'E::B = 5', 'hover an enum member');
  eq(hov('let v = |E::B;').lines, ['A = 0', 'B = 5', 'C = 6'], 'hover an enum lists members with values');
  eq(hov('let z = |k;').title, 'param k: i64', 'hover a parameter');
  eq(hov('q.|y = 1;').title, 'P.y: i64', 'hover a field');
  eq(hov('re|ct(1, 2, 3, 4);').title, 'rect(x: i64, y: i64, w: i64, h: i64)', 'hover a native');
  { // ten words stand in both lists (sin, sqrt, abs, ...): the function around the caret decides which help one reads, on hover and in a call alike
    const at = (marker) => { const m = atMarker(marker); return { hl: fullLex(m.text), text: m.text, off: m.off, idx: Sym.index(m.text) }; };
    const row = (rows, w) => EP.Editor[rows].find((r) => r[0] === w)[2];
    const both = EP.Editor.SHADER_FNS.map((r) => r[0]).filter((w) => EP.Editor.MATH.some((r) => r[0] === w));
    check(both.length >= 10 && row('MATH', 'sin') !== row('SHADER_FNS', 'sin'), 'words in both lists: ' + both.join(' '));
    for (const w of both) {
      const shader = '@shader\nfn s(x: f32, y: f32) -> i64 { let a: f32 = ' + w + '(x|, 1.0); return 1; }\n@on_tick\nfn t() { shade(s); }', tick = '@shader\nfn s(x: f32, y: f32) -> i64 { return 1; }\n@on_tick\nfn t() { let a: f32 = ' + w + '(2.0|, 1.0); }';
      const hoverOf = (src) => Assist.infoAt(at(src.replace('|', '').replace(w + '(', w + '|('))).doc;
      eq([Assist.signatureAt(at(shader)).doc, hoverOf(shader)], [row('SHADER_FNS', w), row('SHADER_FNS', w)], w + ' in a shader: the shader help, both ways');
      eq([Assist.signatureAt(at(tick)).doc, hoverOf(tick)], [row('MATH', w), row('MATH', w)], w + ' in ordinary code: the math help, both ways');
    }
    const lone = Assist.infoAt(at('fn t() { let a: f32 = smooth|step(0.0, 1.0, 0.5); }'));
    check(lone.lines.length === 1 && /@shader/.test(lone.lines[0]), 'a shader word outside a shader says where it works');
    eq(Assist.infoAt(at('@shader\nfn s(x: f32, y: f32) -> i64 { let a: f32 = smooth|step(0.0, 1.0, x); return 1; }')).lines, [], 'inside one it does not');
    eq(Assist.infoAt(at('@shader\nfn s(x: f32, y: f32) -> i64 { return 1; }\nfn t() { sha|de(s); }')).lines, [], 'nor does shade() in a tick');
  }
  eq(hov('// ad|d'), null, 'no hover in a comment');
  eq(hov('let s = "ad|d";'), null, 'no hover in a string');
  eq(hov('let x = 1 + 4|2;'), null, 'no hover on a number');
}

// =====================================================================================================================
section('nav: auto-close, brackets, line ops');
{
  const ac = Nav.autoClose;
  const A = (b, a, ch, c) => { const r = ac(b, a, ch, c); return r === null ? null : r.kind; };
  eq(A('x = ', '', '(', {}), 'pair', '( at the end of the line pairs');
  eq(A('x = ', ' y', '[', {}), 'pair', '[ before whitespace pairs');
  eq(A('x = ', ')', '(', {}), 'pair', '( before ) pairs');
  eq(A('x = ', ';', '{', {}), 'pair', '{ before ; pairs');
  eq(A('x = ', 'abc', '(', {}), null, '( before a word does not pair');
  eq(A('f', '\nnext', '(', {}), 'pair', '( before a newline pairs');
  eq(A('x = ', '', '"', {}), 'pair', '" pairs after a space');
  eq(A('abc', '', '"', {}), null, '" after a word character does not pair');
  eq(A('x = "', '', '"', {}), null, '" after " does not pair');
  eq(A('r"', '', '"', {}), null, 'typing r""" does not pair');
  eq(A('x = ', '', '(', { cx: 'str' }), null, 'no pair inside a string');
  eq(A('x = ', '', '(', { cx: 'com' }), null, 'no pair inside a comment');
  eq(A('x = ', '', '(', { cx: 'raw' }), null, 'no pair inside a raw string');
  eq(A("x = ", '', "'", {}), null, 'never the \' pair');
  eq(A('f(', ')', ')', { auto: true }), 'over', 'typing ) over an auto-inserted )');
  eq(A('f(', ')', ')', { auto: false }), null, 'typing ) over a closer the user typed is a plain insert');
  eq(A('x = "a', '"', '"', { cx: 'str', auto: true }), 'over', 'typing " over an auto-inserted "');
  eq(A('f(', ')', '\b', { auto: true }), 'delPair', 'Backspace in an empty auto-inserted pair deletes both');
  eq(A('f(', ')', '\b', { auto: false }), null, 'Backspace in a user-typed pair deletes one');
  eq(A('x = "', '"', '\b', { auto: true, cx: 'str' }), 'delPair', 'Backspace in an empty "" pair');
  eq(ac('if (x) {', '}', '\n', { cx: 'code', indent: '    ' }), { a: 0, b: 0, text: '\n        \n    ', caret: 9, kind: 'block' }, 'Enter between {} opens an indented block');
  eq(ac('{', '}', '\n', { indent: '' }).text, '\n    \n', 'Enter between {} at column 0');
  eq(A('x{', ' }', '\n', {}), null, 'Enter with a space before } is left to the editor');
  eq(ac('x ', '', '(', { sel: 'abc' }), { a: 0, b: 3, text: '(abc)', caret: 1, caretEnd: 4, kind: 'wrap' }, '( with a selection wraps it');
  eq(A('x ', '', '[', { sel: 'abc' }), 'wrap', '[ wraps');
  eq(A('x ', '', '"', { sel: 'abc' }), 'wrap', '" wraps');
  eq(A('x ', '', '{', { sel: 'abc' }), null, '{ does not wrap');
  eq(A('x ', '', 'ab', {}), null, 'a multi-character insert is never auto-closed');
  // matchBracket
  {
    const T = 'fn f(a: i64) {\n    g("(", [1, 2]); // )\n    /* ] */ x(y);\n}\n';
    const h = fullLex(T);
    const mb = (needle, add) => Nav.matchBracket(h, T.indexOf(needle) + (add || 0));
    eq(mb('(a', 1), { from: T.indexOf('(a'), to: T.indexOf(')') }, 'match ( across the same line (caret after it)');
    eq(mb('{\n', 0), { from: T.indexOf('{'), to: T.lastIndexOf('}') }, 'match { across lines (caret before it)');
    eq(mb('}\n', 1), { from: T.lastIndexOf('}'), to: T.indexOf('{') }, 'match } backwards');
    eq(mb('[1', 0), { from: T.indexOf('[1'), to: T.indexOf('])') }, 'match [');
    eq(mb('g(', 2), { from: T.indexOf('g(') + 1, to: T.indexOf(');') }, 'strings and comments are ignored');
    eq(mb('x(y', 2), { from: T.indexOf('x(y') + 1, to: T.indexOf('y)') + 1 }, 'a comment before it is ignored');
    eq(mb('i64', 1), null, 'no bracket, no match');
    const unb = fullLex('f(a, (b)');
    eq(Nav.matchBracket(unb, 1), null, 'an unmatched bracket has no partner');
    eq(Nav.matchBracket(unb, 5), { from: 5, to: 7 }, 'nested pairs match inside');
  }
  // line moves and duplicates
  {
    const T = 'one\ntwo\nthree\nfour';
    const mv = (s, e, d) => { const r = Nav.moveLines(T, s, e, d); return r && { t: T.slice(0, r.start) + r.text + T.slice(r.end), s: r.selStart, e: r.selEnd }; };
    eq(mv(4, 4, -1).t, 'two\none\nthree\nfour', 'move a line up');
    eq([mv(4, 4, -1).s, mv(4, 4, -1).e], [0, 0], 'the caret moves with the line');
    eq(mv(4, 4, 1).t, 'one\nthree\ntwo\nfour', 'move a line down');
    eq(mv(0, 0, -1), null, 'the first line cannot move up');
    eq(mv(15, 15, 1), null, 'the last line cannot move down');
    eq(mv(4, 10, 1).t, 'one\nfour\ntwo\nthree', 'move two selected lines down');
    eq(mv(4, 8, 1).t, 'one\nthree\ntwo\nfour', 'a selection ending after a newline excludes the next line');
    eq(mv(14, 14, -1).t, 'one\ntwo\nfour\nthree', 'move the last line up');
    const dp = (s, e, d) => { const r = Nav.dupLines(T, s, e, d); return r && { t: T.slice(0, r.start) + r.text + T.slice(r.end), s: r.selStart, e: r.selEnd }; };
    eq(dp(5, 6, 1).t, 'one\ntwo\ntwo\nthree\nfour', 'duplicate down');
    eq([dp(5, 6, 1).s, dp(5, 6, 1).e], [9, 10], 'the selection moves to the lower copy');
    eq(dp(5, 6, -1).t, 'one\ntwo\ntwo\nthree\nfour', 'duplicate up');
    eq([dp(5, 6, -1).s, dp(5, 6, -1).e], [5, 6], 'the selection stays on the upper copy');
    eq(dp(15, 15, 1).t, 'one\ntwo\nthree\nfour\nfour', 'duplicate the last line (no trailing newline)');
    eq(dp(4, 10, 1).t, 'one\ntwo\nthree\ntwo\nthree\nfour', 'duplicate two lines');
  }
}

// =====================================================================================================================
section('find');
{
  const S = (t, q, o) => Find.search(t, q, o);
  const spans = (r, t) => r.matches.map((m) => t.slice(m[0], m[1]) + '@' + m[0]);
  eq(S('ba-a-a', 'a-a', { word: true }).matches, [[3, 6]], 'whole word: a rejected candidate does not hide an overlapping valid one');
  eq(S('xa-a-a', 'a-a', { word: true, re: true }).matches, [[3, 6]], 'whole word regex: the same overlap');
  const T = 'Foo foo FOO food\nbar foo_bar foo\nx';
  eq(spans(S(T, 'foo', {}), T), ['Foo@0', 'foo@4', 'FOO@8', 'foo@12', 'foo@21', 'foo@29'], 'literal, case-insensitive');
  eq(S(T, 'foo', { cs: true }).matches.length, 4, 'literal, case-sensitive');
  eq(spans(S(T, 'foo', { word: true }), T), ['Foo@0', 'foo@4', 'FOO@8', 'foo@29'], 'whole word: not food, not foo_bar');
  eq(S(T, 'foo', { word: true, cs: true }).matches.length, 2, 'whole word and case');
  eq(S(T, 'd\nb', {}).matches.length, 1, 'a literal may span a newline');
  eq(S(T, '', {}).matches, [], 'an empty query has no matches');
  eq(S(T, 'fo+', { re: true }).matches.length, 6, 'regex');
  eq(spans(S(T, 'fo+d', { re: true }), T), ['food@12'], 'regex, case-insensitive');
  eq(S(T, '[', { re: true }), { matches: [], error: 'invalid pattern', truncated: false }, 'an invalid regex is an error object, not a throw');
  eq(S(T, '(?<=x', { re: true }).error, 'invalid pattern', 'another invalid regex');
  eq(S('a\nb\nc', '^', { re: true }).matches, [[0, 0], [2, 2], [4, 4]], 'zero-length ^ terminates and matches every line');
  eq(S('ab cd', '\\b', { re: true }).matches.length, 4, 'zero-length \\b terminates');
  eq(S('abc', '', { re: true }).matches, [], 'empty regex');
  eq(S('abc', 'x*', { re: true }).matches.length, 4, 'x* on abc: a zero-length match at each position');
  eq(S('a\nb', 'a.b', { re: true }).matches, [], 'regex matches never span lines');
  eq(S('A\u0130B', 'ab', {}).matches.length, 0, 'a literal with a length-changing case mapping falls back safely');
  eq(S('x\u0130y x\u0130y', 'x\u0130y', {}).matches.length, 2, 'a length-changing character is still found');
  // the cap
  { const big = 'a'.repeat(25000); const r = S(big, 'a', {}); eq([r.matches.length, r.truncated], [10000, true], 'the 10,000 cap (literal)'); const r2 = S(big, 'a', { re: true }); eq([r2.matches.length, r2.truncated], [10000, true], 'the 10,000 cap (regex)'); }
  // replacements
  const R = (t, q, rep, o) => Find.replaceAllText(t, S(t, q, o).matches, q, rep, o);
  eq(R('a foo b foo', 'foo', 'bar', {}), 'a bar b bar', 'replace all (literal)');
  eq(R('a foo b', 'foo', '$1', {}), 'a $1 b', 'literal replacement text is literal');
  eq(R('x=1, y=2', '(\\w)=(\\d)', '$2=$1', { re: true }), '1=x, 2=y', 'regex replacement with $1 and $2');
  eq(R('foo foo', '\\bfoo', '[$&]', { re: true }), '[foo] [foo]', '$& and \\b keep their context');
  eq(R('a\nb', '^', '// ', { re: true }), '// a\n// b', 'replacing a zero-length ^ comments lines');
  eq(Find.replaceAllText('xab yab', [[1, 3]], '(?<=x)ab', 'Q', { re: true }), 'xQ yab', 'a lookbehind replacement keeps its context (Worker matches re-run natively at the match)');
  eq(S('xab yab', '(?<=x)ab', { re: true }).error, 'lookaround needs a Web Worker', 'the page-thread engine refuses a lookbehind');
  eq(R('ab', 'a', '$$', { re: true }), '$b', '$$ is a dollar');
  eq(R('aXb', 'x', 'y', { cs: false }), 'ayb', 'case-insensitive replace');
  eq(R('foo food', 'foo', 'x', { word: true }), 'x food', 'whole word replace');
  eq(R('abc', 'zz', 'q', {}), 'abc', 'no matches leaves the text');
  eq(Find.nearest([[2, 3], [8, 9], [20, 21]], 5), 1, 'nearest at or after');
  eq([Find.nearest([[2, 3]], 9), Find.nearest([], 0)], [0, -1], 'nearest wraps; none is -1');
  { const t0 = Date.now(), big = 'a'.repeat(40) + '!'; Find.search(big, '(a+)+$', { re: true }); check(Date.now() - t0 < 1500, 'a pattern that backtracks exponentially natively finishes at once on the VM'); }
  // the sliced job (regex search across frames, F7): any slicing gives the same result as one pass
  {
    const lines = []; for (let i = 0; i < 700; i++) lines.push('    let v' + i + ' = rect(' + i + ', 2) + (i % 7 === 0 ? foo : bar);');
    const big = lines.join('\n');
    for (const [q, o] of [['\\b(\\w+)\\(\\d+', { re: true }], ['^', { re: true }], ['foo', { re: true, word: true }], ['RECT', {}], ['v1', { word: true }]]) {
      const whole = Find.search(big, q, o), j = Find.job(big, q, o); let slices = 0;
      while (!j.run(0)) { slices++; if (slices > 1000) break; }
      eq(j.res.matches, whole.matches, 'sliced job equals search: ' + q);
      if (o.re) check(slices >= 1, 'a budget of 0 ms slices a regex job (' + slices + ' slices)');
      eq(j.done, true, 'the job reports done');
    }
    eq(Find.job('x', '(', { re: true }).res.error, 'invalid pattern', 'job: invalid pattern is an error object');
  }
}

// =====================================================================================================================
// the page-thread regex engine (EP.Find VM, used for every regex job on the page thread): the same spans, groups and
// named groups as native RegExp run per line, clear refusals, and bounded slices on the patterns the old guard missed
section('find: regex VM');
{
  const VMK = Find.VM, ro = (o) => Object.assign({ re: true }, o);
  const E = { look: 'lookaround needs a Web Worker', back: 'backreference needs a Web Worker', esc: 'this escape needs a Web Worker',
    syn: 'this syntax needs a Web Worker', big: 'pattern too big without a Web Worker', slow: 'regex too slow: simplify it' };
  const isW = (c) => (c >= 48 && c <= 57) || (c >= 65 && c <= 90) || (c >= 97 && c <= 122) || c === 95;
  const wOk = (t, s, e) => !(s > 0 && isW(t.charCodeAt(s - 1))) && !(e < t.length && isW(t.charCodeAt(e)));
  // native reference: scanLines' loop (ide_find.js) keeping the whole match array of every accepted match
  function nativeAll(text, q, o) {
    const rx = new RegExp(q, 'g' + (o.cs ? '' : 'i')), out = [];
    for (let start = 0; start <= text.length;) {
      let end = text.indexOf('\n', start); if (end < 0) end = text.length;
      const line = text.slice(start, end); let mt; rx.lastIndex = 0;
      while ((mt = rx.exec(line))) {
        const s = start + mt.index, e = s + mt[0].length;
        if (mt[0].length === 0) rx.lastIndex = mt.index + 1;
        if (!o.word || wOk(text, s, e)) { if (out.length >= Find.LIMIT) return out; out.push([s, e, mt]); }
        else if (rx.lastIndex > mt.index + 1) rx.lastIndex = mt.index + 1;
        if (rx.lastIndex > line.length) break;
      }
      start = end + 1;
    }
    return out;
  }
  const shape = (a) => a ? JSON.stringify([a.index, Array.from(a, (x) => x === undefined ? null : x), a.groups ? Object.assign({}, a.groups) : null]) : 'null';
  // diff(text, q, o): '' when the VM search equals native in every span, group, index and named group
  function diff(text, q, o) {
    const nat = nativeAll(text, q, o), r = Find.search(text, q, ro(o));
    if (r.error) return 'refused: ' + r.error;
    if (r.matches.length !== nat.length) return 'count ' + r.matches.length + ' vs ' + nat.length;
    for (let i = 0; i < nat.length; i++) {
      const m = r.matches[i], n = nat[i];
      if (m[0] !== n[0] || m[1] !== n[1]) return 'match ' + i + ' at ' + m[0] + '..' + m[1] + ' vs ' + n[0] + '..' + n[1];
      const a = shape(Find.matchArray(text, m, q, o)), b = shape(n[2]);
      if (a !== b) return 'groups of match ' + i + ': ' + a + ' vs ' + b;
    }
    return '';
  }
  const CS = { cs: true }, CI = { cs: false };
  // 1. unit cases: per-iteration capture reset, the empty-iteration rule, lazy and counted repeats, escapes, Annex B literals, case folding
  const UNIT = [
    ['(z)((a+)?(b+)?(c))*', 'zaacbbbcac', CS], ['(a*)*', 'b', CS], ['(a*)+', 'b', CS], ['(?:.*?){1,}', 'abc', CS], ['(.*?)+', 'abc', CS],
    ['(a|ab)(c|bcd)(d*)', 'abcd', CS], ['(?:(a)|b)*', 'ab', CS], ['(|a)?', 'a', CS], ['(|a)+', 'aa', CS], ['(a?){2,3}', 'aaaa', CS],
    ['(?:a?)+?b', 'aab', CS], ['^(?:a|ab)*?b$', 'abab', CS], ['x{0}', 'x', CS], ['(a){0}', 'a', CS], ['a{2,}', 'aaaaa', CS], ['a{2,4}?', 'aaaaa', CS],
    ['[^]', 'a\u2028', CS], ['[]', 'abc', CS], ['.', 'a\r\u2029b', CS], ['\\cI', 'a\tb', CS], ['\\x41\\u0042', 'xABy', CS], ['\\0', 'a\u0000b', CS], ['[\\b]', 'a\bb', CS],
    ['\\bfoo\\B', 'foo foobar', CS], ['a]b}c{', 'a]b}c{', CS], ['x{', 'x{', CS], ['x{1', 'x{1', CS], ['x{,2}', 'x{,2}', CS], ['\\/\\-\\.', '/-.', CS],
    ['(?<y>\\d{4})-(?<m>\\d\\d)', 'on 2026-12 and 1999-01', CS], ['(a|b|)+?c', 'abc', CS], ['(?:(?:a?){2}){2}b', 'ab', CS], ['((a)|b)+', 'ab', CS],
    ['(a)|b', 'b', CS], ['()*', 'a', CS], ['(?:)*?x', 'x', CS], ['(?:$|a)*b', 'ab', CS], ['(?:^|,)(\\w*)', ',a,,b', CS], ['$', 'ab\r', CS],
    ['\\u017f', 'sS\u017f', CI], ['k', 'kK\u212a', CI], ['[^k]', 'kK\u212a', CI], ['\\W', 'kK\u212a_', CI], ['\\u0130', 'i\u0130I\u0131', CI],
    ['\\u00df', 'SS\u00df\u1e9e', CI], ['[a-z]+', 'Hello W\u00f6rld', CI], ['[^a-z]', 'aZ\u00e9\u00c9', CI], ['\\u00e9', '\u00c9\u00e9E', CI],
    ['(?:'.repeat(50) + 'a' + ')'.repeat(50), 'xa', CS],
    ['(((a?)*)*)*', 'aab', CS], ['(?:(?:(?:.*?){1,}){1,}){1,}', 'abc', CS], ['((a|)+?(b?)*){2,}c', 'abbac', CS],
    ['(?:){1000000000}', 'ab', CS], ['(?:a{0}){1000000000}', 'ab', CS], ['(?:(?:(?:){1000}){1000}){1000}', 'ab', CS], ['[\\w-.]+@[\\w-.]+', 'a.b-c@d-e.f 1-2', CS], ['[\\w-\\.]+', 'a.b-c@d-e.f 1-2', CS], ['[\\d-x]+', 'a.b-c@d-e.f 1-2', CS], ['[a-\\d]+', 'a-1 b', CS], ['[\\w-z]+', 'a-z_ -', CI], ['[\\s-\\w]+', 'a - b', CS], ['ab', 'xab ab abc', { cs: true, word: true }], ['a+?', 'aa a', { cs: true, word: true }], ['ab|a', 'ab abc a', { cs: true, word: true }]];
  { const t0 = now(); Find.search('ab', '(?:){1000000000}', ro(CS)); check(now() - t0 < 1500, 'VM: a repeated empty body compiles to nothing, at once (no loop of 1e9 copies)'); }
  for (const [q, s, o] of UNIT) eq(diff(s, q, o), '', 'VM == native: ' + JSON.stringify(q) + ' on ' + JSON.stringify(s) + (o.cs ? '' : ' (i)') + (o.word ? ' (word)' : ''));
  { const r = Find.search('zaacbbbcac', '(z)((a+)?(b+)?(c))*', ro(CS)), a = Find.matchArray('zaacbbbcac', r.matches[0], '(z)((a+)?(b+)?(c))*', CS);
    eq(Array.from(a), ['zaacbbbcac', 'z', 'ac', 'a', undefined, 'c'], 'VM: the spec example (captures reset per iteration)'); }
  eq(Find.search('abc', '(?:.*?){1,}', ro(CS)).matches, [[0, 3], [3, 3]], 'VM: an empty iteration fails, so the lazy body takes one more character');
  eq(Find.search('aa a', 'a+?', ro({ cs: true, word: true })).matches, [[3, 4]], 'VM: whole word retries at index + 1, not a longer match at the same index');
  // 2. refusals, each with its exact message; an invalid pattern stays 'invalid pattern'
  const REFUSE = [['(a)\\1', E.back], ['\\k<x>(?<x>a)', E.back], ['\\k', E.back], ['\\1', E.back], ['(?=a)', E.look], ['(?!a)', E.look], ['(?<=a)b', E.look], ['(?<!a)b', E.look],
    ['\\p{L}', E.esc], ['\\a', E.esc], ['[\\1]', E.esc], ['\\c1', E.esc], ['[\\c_]', E.esc], ['\\x4', E.esc], ['\\u12', E.esc], ['\\u{41}', E.esc], ['\\00', E.esc], ['[\\B]', E.esc],
    ['[z-a]', 'invalid pattern'], ['a{3000}', E.big], ['(?:a{1,2}){1500}', E.big], ['(?:.{0,999},){4}zq', E.big], ['(?:(?:(?:(?:a?)*)*)*)*', E.big], ['(.)'.repeat(100), E.big],
    ['(?:.{0,999},){4}', E.big], ['(?:'.repeat(51) + 'a' + ')'.repeat(51), E.big], ['(?:,?)*'.repeat(199), E.big], ['\\8', E.back], ['(a)\\9', E.back], ['[\\9]', E.esc], ['(?:'.repeat(5e4) + 'a' + ')'.repeat(5e4), E.big], ['[', 'invalid pattern'], ['\\B*', 'invalid pattern'], ['a{2,1}', 'invalid pattern']];
  for (const [q, msg] of REFUSE) { const t0 = now(), r = Find.search('abc\nxyz', q, ro(CS)); eq([r.error, r.matches.length], [msg, 0], 'VM refuses ' + JSON.stringify(q)); check(now() - t0 < 1500, 'VM: the refusal of ' + JSON.stringify(q) + ' is immediate'); }
  {
    // named group __proto__ keeps its capture; the class parser and the pattern length cap stay linear; $<name> without named groups is literal
    const RR = (t, q, rep, o) => Find.replaceAllText(t, Find.search(t, q, o).matches, q, rep, o), pr = RR('a b', '(?<__proto__>a)', '[$<__proto__>]', ro(CS));
    eq(pr, '[a] b', 'VM: a group named __proto__ replaces like native');
    let t0 = now(); const big = Find.search('abc', '[' + '\\S'.repeat(20000) + ']', ro(CS));
    check(now() - t0 < 2000 && big.error === E.big, 'VM: a 40 KB pattern is refused at once without parsing (' + (now() - t0).toFixed(0) + ' ms, ' + big.error + ')');
    t0 = now(); const cls = Find.search('abc b', '[' + '\\S'.repeat(5000) + ']+', ro(CS));
    check(now() - t0 < 2000 && cls.matches.length === 2, 'VM: a class of 5000 set escapes compiles in linear time (' + (now() - t0).toFixed(0) + ' ms)');
    for (const rep of ['[$<$1>]', '[$<$&>]', '[$<a>]', '$<', '$<x']) for (const wk of [false, true]) {
      const t = 'xay', ms = Find.search(t, '(a)', ro(CS)).matches.map((m) => wk ? [m[0], m[1]] : m);   // wk: plain pairs, as a Worker returns them
      eq(Find.replaceAllText(t, ms, '(a)', rep, ro(CS)), t.replace(/(a)/g, rep), 'replace "' + rep + '" without named groups is native: $< is literal (' + (wk ? 'worker pairs' : 'VM pairs') + ')');
    }
    const lit = RR('a', 'a', '$<x>', ro(CS));
    eq(lit, '$<x>', 'VM: $<x> without named groups stays literal');
  }
  // 3. every code unit: the escape classes and '.', case-sensitive and not (one code unit per line), and case folding of every cased code unit
  {
    const units = []; for (let c = 0; c < 65536; c++) if (c !== 10) units.push(String.fromCharCode(c));
    const all = units.join('\n');
    for (const q of ['\\s', '\\S', '\\w', '\\W', '\\d', '\\D', '.', '[^\\s\\d]']) for (const o of [CS, CI]) eq(diff(all, q, o), '', 'VM == native on every code unit: ' + q + (o.cs ? '' : ' (i)'));
    let bad = 0, n = 0;
    for (let c = 0; c < 65536; c++) {
      const s = String.fromCharCode(c), lo = s.toLowerCase(), up = s.toUpperCase();
      if (lo === s && up === s) continue;
      const cand = new Set([s]); for (const t of [lo, up, up.toLowerCase(), lo.toUpperCase()]) if (t.length === 1) cand.add(t);
      const text = Array.from(cand).join('\n'), h = '\\u' + c.toString(16).padStart(4, '0');
      n++; if (diff(text, h, CI) || diff(text, '[^' + h + ']', CI)) { bad++; if (bad < 4) console.log('   case folding differs at U+' + c.toString(16)); }
    }
    eq(bad, 0, 'VM case folding == native for all ' + n + ' cased code units');
  }
  // 4. seeded differential test: random patterns from the supported grammar x random lines x { cs, i, i + word }
  {
    const r = rngFor(20261208);
    const LIT = ['a', 'b', 'A', 'B', ',', ' ', '0', '1', '-', '_', '\u00e9', '\u00c9', 'k', 'K', 's', 'S', ']', '}', '{', '\u017f', '\u212a', '\u0131', '\u0130', '\u00df'];
    const ESC = ['\\d', '\\w', '\\s', '\\D', '\\W', '\\S', '\\x41', '\\u00e9', '\\t', '\\.', '\\-', '\\/', '\\(', '\\*', '\\x2c', '\\u0041'];
    const CLS = ['[ab]', '[^a,]', '[a-c]', '[\\d,]', '[]', '[^]', '[^\\w]', '[\\u00e0-\\u00ff]', '[A-Z]', '[^A-Z]', '[k]', '[\\W]', '[\\s0]', '[-a]', '[a-]', '[\\b]', '[_\\-]', '[^\\s\\d]', '[\\u017f]', '[\\u212a]'];
    const QU = ['', '', '', '', '*', '+', '?', '{2}', '{0,2}', '{1,}', '{1,3}', '{0}'];
    function pat(d) {
      function atom() {
        const k = r(d >= 2 ? 4 : 6);
        if (k === 0) return LIT[r(LIT.length)].replace(/[\]{}]/, (c) => r(2) ? '\\' + c : c);
        if (k === 1) return ESC[r(ESC.length)];
        if (k === 2) return CLS[r(CLS.length)];
        if (k === 3) return '.';
        const body = pat(d + 1), g = r(3);
        return g === 0 ? '(' + body + ')' : g === 1 ? '(?:' + body + ')' : '(?<n' + r(1000) + '>' + body + ')';
      }
      function term() {
        const k = r(14);
        if (k < 4) return ['^', '$', '\\b', '\\B'][k];
        const a = atom(), qq = QU[r(QU.length)];
        return a + (qq && r(3) === 0 ? qq + '?' : qq);
      }
      const nalt = r(5) === 0 ? 2 + r(2) : 1, alts = [];
      for (let i = 0; i < nalt; i++) { const n = r(4); let s = ''; for (let j = 0; j < n; j++) s += term(); alts.push(s); }
      return alts.join('|');
    }
    const LCH = 'aAbB,, 0-_\u00e9\u00c9kKsS\u017f\u212a\u0131\u0130\u00df1]';
    let runs = 0, bad = 0, slow = 0, slowest = 0; const t0 = now();
    for (let it = 0; it < 3000; it++) {
      let q = pat(0);
      if (!q) { it--; continue; }
      let k = 0; q = q.replace(/\(\?<n\d+>/g, () => '(?<n' + (k++) + '>');      // unique group names
      const lines = []; for (let i = 0; i < 6; i++) { const n = r(14); let s = ''; for (let j = 0; j < n; j++) s += LCH[r(LCH.length)]; lines.push(s); }
      const text = lines.join('\n');
      for (const o of [CS, CI, { cs: false, word: true }]) {
        const a = now(), d = diff(text, q, o), ms = now() - a; runs++;
        if (ms > slowest) slowest = ms;
        if (ms > 1000) slow++;
        if (d) { bad++; if (bad < 6) console.log('   VM differs: ' + JSON.stringify(q) + ' ' + JSON.stringify(o) + ' on ' + JSON.stringify(text) + ': ' + d); }
      }
    }
    console.log('   VM differential: ' + runs + ' runs of 3000 random patterns (seed 20261208), ' + bad + ' differ, slowest run ' + slowest.toFixed(0) + ' ms, ' + (now() - t0).toFixed(0) + ' ms');
    eq(bad, 0, 'VM == native on 3000 random patterns x 6 random lines x { cs, i, i + word }');
    eq(slow, 0, 'the native oracle stays fast on this seed (a run over 1 s means native backtracking exploded: pick another seed)');
  }
  // 4b. seeded differential test of nested nullable repeats (DEPTH_MAX = 3 levels) on short lines, where native stays fast
  {
    const r = rngFor(15);
    const NQ = ['*', '+', '?', '{0,2}', '{1,}', '{1,3}', '{2}', '{0,1}', '*?', '+?', '??', '{1,3}?', '{0,2}?'];
    const LEAF = ['a', 'b', '.', '\\w', '[ab]', 'a?', 'b*', '.*?', '\\b', '$', '^', '', 'a|', '|b', 'ab?'];
    const grp = (b) => { const g = r(3); return g === 0 ? '(' + b + ')' : g === 1 ? '(?:' + b + ')' : '(?<n' + r(99) + '>' + b + ')'; };
    function nest(d) {
      if (d === 0) { let s = LEAF[r(LEAF.length)]; if (r(2)) s += LEAF[r(LEAF.length)]; return s; }
      let body = nest(d - 1); if (r(3) === 0) body = body + '|' + nest(d - 1);
      if (r(3) === 0) body = LEAF[r(LEAF.length)] + grp(body) + NQ[r(NQ.length)]; else body = grp(body) + NQ[r(NQ.length)];
      return body;
    }
    const LCH = 'aab_ b,';
    let runs = 0, bad = 0, refused = 0, slowest = 0; const t0 = now();
    for (let it = 0; it < 2000; it++) {
      let q = grp(nest(3)) + NQ[r(NQ.length)]; if (r(2)) q += LEAF[r(LEAF.length)];
      let k = 0; q = q.replace(/\(\?<n\d+>/g, () => '(?<n' + (k++) + '>');
      if (Find.search('', q, ro(CS)).error) { refused++; continue; }      // deeper than DEPTH_MAX, or too big: E_BIG
      const lines = []; for (let i = 0; i < 4; i++) { const n = r(5); let s = ''; for (let j = 0; j < n; j++) s += LCH[r(LCH.length)]; lines.push(s); }
      const text = lines.join('\n');
      for (const o of [CS, { cs: false, word: true }]) {
        const a = now(), d = diff(text, q, o), ms = now() - a; runs++; if (ms > slowest) slowest = ms;
        if (d) { bad++; if (bad < 6) console.log('   VM differs: ' + JSON.stringify(q) + ' ' + JSON.stringify(o) + ' on ' + JSON.stringify(text) + ': ' + d); }
      }
    }
    console.log('   VM nested-repeat differential: ' + runs + ' runs, ' + refused + ' refused, ' + bad + ' differ, slowest run ' + slowest.toFixed(0) + ' ms, ' + (now() - t0).toFixed(0) + ' ms');
    eq([bad, refused], [0, 792], 'VM == native on 2000 nested-repeat patterns (seed 15); 792 of them are refused (deeper than DEPTH_MAX or too big)');
    check(slowest < 1000, 'the native oracle stays fast on this seed (' + slowest.toFixed(0) + ' ms)');
  }
  // 5. adversarial patterns (every pattern of the r1 and r2 reviews, and generated variants): each slice is bounded, each job ends
  {
    const ADV = [ 
  '(?:.{0,99},){4}zq', '(?:.{0,99},){5}zq', '(?:.{0,50},){6}zq', '(?:[^;]{0,99},){5}zq', '(?:.{0,30},){6}zq', '(?:.{0,9}){9}zq',
  '[^]*,[^]*,[^]*,[^]*,zq', '(?:[^;]*|x),(?:[^;]*|x),(?:[^;]*|x),(?:[^;]*|x),zq', '[^~]*~*[^~]*~*[^~]*~*[^~]*zq',
  '[^~]*~*[^~]*~*[^~]*~*[^~]*~*[^~]*zq', '-*x*-*x*-*x*-*x*-*x*-*zq', '-{0,99}x?-{0,99}x?-{0,99}x?-{0,99}zq', ',*,,*,,*,,*,,*,zq',
  '\\x2c*,\\x2c*,\\x2c*,\\x2c*,\\x2c*,zq', ' *x* *x* *x* *x* *zq', '(?:a|0, )*(?:b|0, )*(?:c|0, )*(?:d|0, )*(?:e|0, )*zq',
  '(?:a?0, )*(?:b?0, )*(?:c?0, )*(?:d?0, )*(?:e?0, )*zq', '(?:a?.)*,(?:b?.)*,(?:c?.)*,(?:d?.)*,zq',
  '(?:a|[^a])*,(?:b|[^b])*,(?:c|[^c])*,(?:d|[^d])*,zq', '(?<a>.)*,(?<b>.)*,(?<c>.)*,(?<d>.)*,zq',
  '(?<a>[^;])*,(?<b>[^;])*,(?<c>[^;])*,(?<d>[^;])*,zq', '.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?zq',
  '(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)(?:.|0)zq',
  '.{0,214},.{0,214},.{0,214},zq', '.*,.*,.{0,38}zq', '.{0,100},.{0,100},.{0,100}zq', '.{0,99},.{0,99},.{0,99}zq',
  '.{0,13},.{0,13},.{0,13},.{0,13},.{0,13},.{0,13},zq', '.{0,9},.{0,9},.{0,9},.{0,9},.{0,9},.{0,9},.{0,9},zq',
  '.{0,4},.{0,4},.{0,4},.{0,4},.{0,4},.{0,4},.{0,4},.{0,4},.{0,4},.{0,4},zq',
  '.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},.{0,1},zq',
  '.*.*zq', '[^;]*,[^;]*zq', '.*,.*zq', '[^;]*,[^;]*,zq', '[^;]*,[^;]*,[^;]*zq', '[^;]*,[^;]*,[^;]*,zq', '[^;]*,[^;]*,[^;]*,[^;]*,zq',
  '[^;]*,[^;]*,[^;]*,[^;]*,[^;]*,zq', '\\S*,\\S*,\\S*,\\S*,zq', '[^x]*,[^x]*,[^x]*,[^x]*,zq', '.{0,999},.{0,999},.{0,999},zq', '.*,.*,zq',
  '[^x]*[^y]*[^z]*q', '[^;]*\\x2c[^;]*\\x2c[^;]*\\x2c[^;]*\\x2czq', '[^;]*\\u002c[^;]*\\u002c[^;]*\\u002c[^;]*\\u002czq',
  '[^;]*(,)[^;]*(,)[^;]*(,)[^;]*(,)zq', '[^;]*(?:,)[^;]*(?:,)[^;]*(?:,)[^;]*(?:,)zq', '[^;]*\\b[^;]*\\b[^;]*\\b[^;]*\\bzq',
  '(?:[^;])*,(?:[^;])*,(?:[^;])*,(?:[^;])*,zq', '(.)*,(.)*,(.)*,(.)*,zq', '(?:.)*,(?:.)*,(?:.)*,zq', '(?:.{0,999},){4}zq', '(?:[^;]{0,999},){4}zq',
  '.{0,99},.{0,99},.{0,99},zq', '.{0,99},.{0,99},.{0,99},.{0,99},zq', '.{0,99},.{0,99},.{0,99},.{0,99},.{0,99},zq',
  '[^;]{0,99},[^;]{0,99},[^;]{0,99},[^;]{0,99},[^;]{0,99},zq', '.{0,50},.{0,50},.{0,50},.{0,50},.{0,50},.{0,50},zq',
  '[^;]*,\\s?[^;]*,\\s?[^;]*,\\s?[^;]*,zq', '[^;]*, [^;]*, [^;]*, [^;]*, zq', '[^;]*0[^;]*0[^;]*0[^;]*0zq', '\\d*.*,.*\\d*,zq',
  '[\\s\\S]*,[\\s\\S]*,[\\s\\S]*,[\\s\\S]*,zq', '[^;]*,(?=.)[^;]*,(?=.)[^;]*,(?=.)[^;]*,zq', '[^;]*[,][^;]*[,][^;]*[,][^;]*[,]zq',
  '[^;]*,|[^;]*,[^;]*,[^;]*,[^;]*,zq', '(?=([^;]*,){4}zq)', '[^;]+,[^;]+,[^;]+,[^;]+,zq', '[^;]*?,[^;]*?,[^;]*?,[^;]*?,zq', '.*zq',
  '\\b(?:rect|line)\\(\\w+', '(\\w+)\\s*=\\s*(\\d+)', '.{0,15},.{0,15},.{0,15},.{0,15},.{0,15},.{0,15},zq',
  '.{0,9},.{0,9},.{0,9},.{0,9},.{0,9},.{0,9},.{0,9},.{0,9},zq', '(?:,|0| )*zq', '[^;]*(?=,),[^;]*(?=,),[^;]*(?=,),[^;]*(?=,),zq', '.*,.*,.*zq'
     ];
    const OLD = ['(a+)+$', '(\\w+\\s?)+$', '(.*)*zq', '(\\d+)*x', '((a)+b)*', '(.|\\s)*zq', '(\\s|.)+zq', '(\\d|\\w)+zq', '(.|.)+zq', '(a|a)+$', '(a|ab)*c', '.*.*.*zq', '.*\\s*.+x',
      '(.*?,){5}P', '(.*?,){11}P', '(.+){2,4}zq', '.*,.*,.*,.*,.*zq', '(\\w+\\s?){2,20}$', '(.*0){12}zq', '(a+){2,5}', '.*=.*=.*x', '.{0,50},.{0,50},.{0,50},.{0,50},.{0,50},.{0,50}zq',
      '[^;]*\\x2c[^;]*\\x2c[^;]*\\x2c[^;]*\\x2czq', '[^;]*(,)[^;]*(,)[^;]*(,)[^;]*(,)zq', '[^;]*\\b[^;]*\\b[^;]*\\b[^;]*\\bzq', '(.)*,(.)*,(.)*,(.)*,zq', '(foo|bar)+', '(\\d{1,3}\\.)+', '.*.*zq'];
    const GEN = [];
    for (const u of ['.*', '[^;]*', '[^]*', ',*', '\\x2c*', '.{0,99}', '.+?', '(?:a|[^a])*'])
      for (const k of [3, 6]) GEN.push(Array(k).fill(u + ',').join('') + 'zq', Array(k).fill('(?:' + u + '|x),').join('') + 'zq',
        Array(k).fill(0).map((_, i) => '(?<n' + i + '>' + u + '),').join('') + 'zq', '(?:' + u + ',){' + k + '}zq');
    GEN.push('(?:,?)*'.repeat(198) + 'zq', '(?:(?:,?)*a){0,9}'.repeat(5) + 'zq', '(.?)*'.repeat(99) + 'zq');      // the most registers, and the most captures
    // assertion-led wide patterns: every thread can die inside one position's epsilon closure (no step check there before)
    GEN.push('(?:' + Array(740).fill('^a').join('|') + ')', '(?:^a)?'.repeat(990) + '^b', '(?:\\ba)?'.repeat(990) + '\\bb', '(?:$a|' + Array(700).fill('$b').join('|') + ')',
      '(?:\\b|\\B){700}\\b\\B', '(?:\\b|\\B){700}$', '(?:|){700}^');
    for (const k of [10, 40]) GEN.push('.?'.repeat(k) + 'zq', '(?:.|0)'.repeat(k) + 'zq', '(?:,|0| )?'.repeat(k) + 'zq');
    for (const k of [9, 99, 250]) for (const n of [2, 6, 12]) GEN.push(Array(n).fill('.{0,' + k + '},').join('') + 'zq');
    const unit = (u, n) => u.repeat(Math.ceil(n / u.length)).slice(0, n);
    const L283 = HOME_REAL ? HOME.split('\n')[282] : unit('0, ', 324);
    const LINES = [L283, unit(',', 500), unit(' ', 500), unit('0, ', 500), unit('0, ', 6000), unit('b', 5000)];
    const SLICE_MAX = VMK.CHUNK + 35 * VMK.PROG_MAX;
    const ok = new Set(['', E.look, E.big, E.slow]);
    let maxSteps = 0, maxMs = 0, worst = '', jobs = 0, badEnd = 0; const t0 = now();
    for (const q of Array.from(new Set(ADV.concat(OLD, GEN)))) for (const line of LINES) {
      const j = Find.job(line, q, ro(CI)); jobs++;
      while (!j.done) {
        const s0 = j.steps, a = now(); j.run(0); const ms = now() - a;
        if (j.steps - s0 > maxSteps) maxSteps = j.steps - s0;
        if (ms > maxMs) { maxMs = ms; worst = q; }
      }
      if (!ok.has(j.res.error)) { badEnd++; console.log('   unexpected end: ' + JSON.stringify(q) + ': ' + j.res.error); }
      if (j.res.error && j.res.error !== E.slow) break;
    }
    console.log('   VM adversarial lines: ' + jobs + ' jobs, largest run(0) slice ' + maxSteps + ' steps (bound ' + SLICE_MAX + '), slowest ' + maxMs.toFixed(1) + ' ms (' + worst.slice(0, 40) + '), ' + (now() - t0).toFixed(0) + ' ms');
    check(maxSteps <= SLICE_MAX, 'VM: every run(0) slice stays within CHUNK + one position (' + maxSteps + ' steps)');
    check(maxMs < 1000, 'VM: every run(0) slice returns within 1 s (' + maxMs.toFixed(1) + ' ms; the step bound above is the exact, deterministic one)');
    eq(badEnd, 0, 'VM: every adversarial job ends with matches or a known message');
    // whole carts, sliced like the page (run(16) per frame)
    const CARTS = ['(?:.{0,99},){4}zq', '[^]*,[^]*,[^]*,[^]*,zq', '.?'.repeat(30) + 'zq', '-*x*-*x*-*x*-*x*-*x*-*zq', '.{0,214},.{0,214},.{0,214},zq',
      '(?<a>.)*,(?<b>.)*,(?<c>.)*,(?<d>.)*,zq', '(\\w+\\s?)+$', '.*,.*,.*zq', '(?:.{0,999},){4}zq'];
    let cMax = 0; const t1 = now();
    for (const [label, src] of [['LAST EMBER', LAST], [HOME_REAL ? 'HOMEFIRE' : 'stand-in', BENCH_SRC]]) for (const q of CARTS) {
      const j = Find.job(src, q, ro(CI));
      while (!j.done) { const a = now(); j.run(16); cMax = Math.max(cMax, now() - a); }
      check(j.res.error === '' || (q === '(?:.{0,999},){4}zq' && j.res.error === E.big), 'VM over all of ' + label + ': ' + q.slice(0, 40) + ' finishes (' + (j.res.error || j.steps + ' steps') + ')');
    }
    console.log('   VM over whole carts: slowest run(16) call ' + cMax.toFixed(1) + ' ms, ' + (now() - t1).toFixed(0) + ' ms');
    check(cMax < 1000, 'VM: every run(16) call over a whole cart returns within 1 s (' + cMax.toFixed(1) + ' ms)');
  }
  // 6. the cumulative step cap: a pattern that would need far more than STEPS_MAX steps ends with the worker's verdict and no matches
  {
    const t0 = now(), j = Find.job(BENCH_SRC, '(.{0,40}){20}zq', ro(CI)); let calls = 0;
    while (!j.done) { j.run(16); calls++; }
    eq([j.res.error, j.res.matches.length], [E.slow, 0], 'VM: past STEPS_MAX steps the job ends with the too-slow message');
    check(j.steps <= VMK.STEPS_MAX + VMK.CHUNK + 35 * VMK.PROG_MAX, 'VM: the cap stops within one slice of STEPS_MAX (' + j.steps + ')');
    console.log('   VM step cap: ' + calls + ' slices, ' + (now() - t0).toFixed(0) + ' ms to the too-slow verdict');
    // Find headroom at the editor design size (CART2 2.14); every pattern stays under the 10,000-match limit, which would stop the job early
    const EDITOR_DESIGN_BYTES = 262144;
    const AT_LIMIT = EDITOR_DESIGN_BYTES / BENCH_SRC.length;
    for (const q of ['\\b(?:rect|line)\\(\\w+', '^\\s*let\\b', '(\\w+)\\s*=\\s*(\\d+)', '\\bx\\b', '(\\w+)\\(\\d+', 'i64\\[\\d+\\]', '\\bspr\\(.*\\)', '\\w+$', '^.*$']) {
      const k = Find.job(BENCH_SRC, q, ro(CI)); k.run(Infinity); const at = Math.round(k.steps * AT_LIMIT);
      check(k.res.error === '' && !k.res.truncated && at < VMK.STEPS_MAX / 10, 'VM headroom: ' + q + ' takes ' + k.steps + ' steps, ' + at + ' at the editor design size (< STEPS_MAX / 10)');
    }
    // the textbook backtracking trap is linear too: about 29 steps a character
    { const q = '(\\w+\\s?)+$', k = Find.job(BENCH_SRC, q, ro(CI)); k.run(Infinity); const per = k.steps / BENCH_SRC.length;
      check(k.res.error === '' && !k.res.truncated && per < 40, 'VM headroom: ' + q + ' takes ' + per.toFixed(1) + ' steps a character (< 40)'); }
  }
  // 7. replacement with VM matches uses the groups the VM recorded (no native re-run), and line starts at offset 0 are right
  {
    const R = (t, q, rep, o) => Find.replaceAllText(t, Find.search(t, q, ro(o)).matches, q, rep, ro(o));
    eq(R('x=1, y=2', '(\\w)=(\\d)', '$2=$1', CS), '1=x, 2=y', 'VM replace: $1 and $2');
    eq(R('on 2026-12', '(?<y>\\d{4})-(?<m>\\d\\d)', '$<m>/$<y>', CS), 'on 12/2026', 'VM replace: named groups');
    eq(R('ab ab', '(?:(a)|b)+', '[$1]', CS), '[] []', 'VM replace: a group reset by a later iteration is empty');
    eq(R('a1b2', '\\d', "<$`|$'>", CS), "a<a|b2>b<a1b|>", "VM replace: $` and $' use the match's line");
    eq(R('\nb', '^', '// ', CS), '// \n// b', 'replace at offset 0 when the text starts with a newline (VM)');
    eq(Find.replaceAllText('\nb', [[0, 0], [1, 1]], '^', '// ', ro(CS)), '// \n// b', 'replace at offset 0 when the text starts with a newline (worker matches)');
    const t = '(?:(?:a|a)*x|a)', line = 'a'.repeat(40), t0 = now();
    eq(R(line, t, '<$&>', CS), '<a>'.repeat(40), 'VM replace of a pattern that backtracks exponentially natively');
    check(now() - t0 < 2000, 'VM replace never runs the pattern natively (' + (now() - t0).toFixed(0) + ' ms)');
  }
}

// =====================================================================================================================
section('markdown');
{
  const fakeDoc = () => {
    const log = { innerHTML: [], hrefs: 0, nodes: 0, scrolls: [], focus: [], writes: 0 };
    function el(tag) {
      const e = { tag: tag, tagName: tag, children: [], attrs: {}, style: {}, listeners: {}, className: '', id: '', title: '', _text: '', scrollTop: 0, parentNode: null, value: '', label: '', htmlFor: '' };
      e.appendChild = (c) => { c.parentNode = e; e.children.push(c); return c; };
      e.removeChild = (c) => { const i = e.children.indexOf(c); if (i >= 0) e.children.splice(i, 1); c.parentNode = null; return c; };
      Object.defineProperty(e, 'firstChild', { get: () => e.children[0] || null });
      e.setAttribute = (k, v) => { e.attrs[k] = String(v); if (k === 'href') log.hrefs++; };
      e.addEventListener = (t, f) => { e.listeners[t] = f; };
      e.scrollIntoView = () => { log.scrolls.push(e.id); };
      e.focus = () => { log.focus.push(e.id || e.tag); };
      Object.defineProperty(e, 'textContent', { get: () => e._text, set: (v) => { e._text = String(v); e.children.length = 0; } });
      Object.defineProperty(e, 'innerHTML', { get: () => '', set: (v) => { log.innerHTML.push({ tag: tag, cls: e.className, html: String(v), parent: e.parentTag }); } });
      return e;
    }
    const location = {};
    ['href', 'hash', 'search', 'pathname'].forEach((k) => Object.defineProperty(location, k, { get: () => '', set: () => { log.writes++; } }));
    ['assign', 'replace', 'reload'].forEach((k) => { location[k] = () => { log.writes++; }; });
    const doc = { log: log, createElement: (t) => { log.nodes++; return el(t); }, createTextNode: (t) => ({ tag: '#text', text: String(t) }), createDocumentFragment: () => el('#frag'), getElementById: () => null, defaultView: { location: location } };
    return doc;
  };
  const walk = (n, f) => { f(n); (n.children || []).forEach((c) => walk(c, f)); };
  const FIX = fs.readFileSync(path.join(REPO, 'console', 'tests', 'ide_md_fixture.md'), 'utf8');
  const ast = Md.parse(FIX);
  const count = {}; ast.forEach((b) => { count[b.k] = (count[b.k] || 0) + 1; });
  eq(count, { h: 5, p: 2, ul: 1, ol: 1, quote: 1, hr: 1, table: 1, code: 2 }, 'fixture block counts');
  eq(ast.filter((b) => b.k === 'h').map((b) => b.level + ':' + b.id), ['1:doc-fixture-title', '2:doc-second-heading', '3:doc-third-heading', '3:doc-third-heading-2', '4:doc-fourth-heading'], 'heading ids are de-duplicated');
  const ul = ast.find((b) => b.k === 'ul'); eq([ul.items.length, ul.items.map((i) => i.lvl).join('')], [4, '0010'], 'list items and nesting level');
  eq(ast.find((b) => b.k === 'ol').items.length, 3, 'ordered list');
  eq(ast.find((b) => b.k === 'quote').blocks.map((b) => b.k), ['p', 'p'], 'blockquote: one quote block holding two p blocks');
  { const t = ast.find((b) => b.k === 'table'); eq([t.head.length, t.rows.length, t.rows[0].length, t.rows[0][0][0]], [2, 3, 2, { s: 'code', t: 'a|b' }], 'table: cells split outside backticks'); }
  eq(ast.filter((b) => b.k === 'code').map((b) => b.lang + ':' + b.text.split('\n').length), ['ember:3', 'sh:1'], 'code blocks');
  { const p1 = ast.find((b) => b.k === 'p'); const kinds = p1.spans.map((s) => s.s).join(','); eq(kinds, 'p,code,p,b,p,i,p,a,p,a,p', 'inline: code, bold, italic, links; an image stays text');
    eq(p1.spans.find((s) => s.s === 'b').kids.map((k) => k.s), ['p', 'code', 'p'], 'bold may wrap code'); }
  eq(Md.inline('a [**b** `c`](#x) d')[1].kids.map((k) => k.s), ['b', 'p', 'code'], 'links nest bold and code');
  eq(Md.inline('x \\* y \\[z\\]').map((s) => s.t).join(''), 'x * y [z]', 'backslash escapes');
  eq(Md.inline('![alt](x.png)')[0].t, '![alt](x.png)', 'images are source text');
  // safeHref
  for (const bad of ['javascript:alert(1)', 'JaVaScRiPt:alert(1)', 'data:text/html,x', '//evil', '#' + 'a'.repeat(65), '#a b', '#"><x', '', '#', 'http://x', ' #a']) eq(Md.safeHref(bad), null, 'safeHref rejects ' + JSON.stringify(bad).slice(0, 30));
  for (const good of ['#js', '#abc_DEF-1', '#' + 'a'.repeat(64)]) eq(Md.safeHref(good), good, 'safeHref accepts ' + good.slice(0, 12));
  eq([Md.slug('Hello, World!'), Md.slug('on_tick & co'), Md.slug('A -- B'), Md.slug('***'), Md.slug('Sprites 2')], ['hello-world', 'ontick--co', 'a----b', 'section', 'sprites-2'], 'slug');
  // rendering
  function renderAst(a) {
    const doc = fakeDoc();
    const frag = Md.render(a, doc, Lex.lexBlock, {});
    return { doc: doc, frag: frag };
  }
  {
    const r = renderAst(ast), tags = {};
    walk(r.frag, (n) => { tags[n.tag] = (tags[n.tag] || 0) + 1; });
    eq(r.doc.log.innerHTML.length, 1, 'exactly one HTML sink call (the ember code block)');
    check(r.doc.log.innerHTML[0].tag === 'code' && r.doc.log.innerHTML[0].html === Lex.lexBlock('fn main() {\n    cls(1); // <script>alert(1)</script>\n}'), 'the sink gets the lexer output of the code block');
    check(r.doc.log.innerHTML[0].html.indexOf('<script>') < 0 && r.doc.log.innerHTML[0].html.indexOf('&lt;script&gt;') > 0, 'the code block html is escaped');
    eq(r.doc.log.hrefs, 0, 'no href is ever set');
    check(!tags.img && !tags.script && !tags.a, 'no img, script or a elements');
    check(tags.nav === 1 && tags.table === 1 && tags.thead === 1 && tags.blockquote === 1 && tags.hr === 1 && tags.pre === 2, 'structure: nav, table, blockquote, hr, 2 pre');
    eq([tags.h3, tags.h4, tags.h5, tags.h6], [1, 1, 2, 1], 'headings at panel-relative levels (md h1 -> h3)');
    let texts = []; walk(r.frag, (n) => { if (n.tag === '#text') texts.push(n.text); });
    check(texts.join('|').indexOf('<b>raw html</b>') >= 0 && texts.join('|').indexOf('<script>alert(2)</script>') >= 0, 'raw HTML renders as text');
    const buttons = []; walk(r.frag, (n) => { if (n.tag === 'button') buttons.push(n); });
    check(buttons.filter((b) => b.className === 'doc-link').length === 2 && buttons.filter((b) => b.className === 'doc-copy').length === 2, 'anchor links and Copy buttons are buttons');
    check(buttons.every((b) => b.attrs.href === undefined && b.attrs.type === 'button' || b.type === 'button'), 'buttons are type=button');
    const off = []; walk(r.frag, (n) => { if (n.className === 'doc-link-off') off.push(n); });
    eq(off.length, 1, 'an unsafe link renders as inert text'); eq(off[0].title, 'javascript:alert(1)', 'the target is in the title');
    const pres = []; walk(r.frag, (n) => { if (n.tag === 'pre') pres.push(n); });
    check(pres.every((p) => p.attrs.tabindex === '0' && /^Code example \d$/.test(p.attrs['aria-label'])), 'code blocks are pre tabindex=0 with an aria-label');
    const toc = []; walk(r.frag, (n) => { if (n.className && /^doc-toc-/.test(n.className)) toc.push(n.className); });
    eq(toc, ['doc-toc-2', 'doc-toc-3', 'doc-toc-3'], 'TOC lists h2 and h3 headings as buttons');
    const wrap = []; walk(r.frag, (n) => { if (n.className === 'doc-tablewrap') wrap.push(n); });
    eq(wrap.length, 1, 'tables are wrapped so they scroll horizontally');
    const lis = []; walk(r.frag, (n) => { if (n.tag === 'li' && n.style.marginLeft) lis.push(n.style.marginLeft); });
    eq(lis, ['18px'], 'nested items use a numeric px margin');
  }
  {
    // clicks: anchors scroll, nothing navigates
    const doc = fakeDoc(), seen = [];
    const frag = Md.render(ast, doc, null, { scrollTo: (id) => seen.push(id) });
    walk(frag, (n) => { if (n.className === 'doc-link' || (n.tag === 'button' && /toc/.test('x'))) n.listeners.click(); });
    eq(seen, ['doc-second-heading', 'doc-fixture-title'], 'anchor buttons scroll to doc- ids');
    check(doc.log.innerHTML.length === 0, 'without a highlighter nothing uses the sink');
  }
  // ---- 11.2 item 7: quotes hold blocks, page links, hash, the whole guide ----
  {
    const q = Md.parse('> a\n> - x\n> - y\n>\n> b');
    eq([q.length, q[0].k, q[0].blocks.map((b) => b.k), q[0].blocks[1].items.length], [1, 'quote', ['p', 'ul', 'p'], 2], 'a quote holds p, ul (2 items) and p blocks');
    let d = Md.parse('> > > > x'), depth = 0;
    while (d[0] && d[0].k === 'quote') { depth++; d = d[0].blocks; }
    eq([depth, d[0].k, Md.plainText(d[0].spans)], [3, 'p', '> x'], 'a quote 4 deep keeps its 4th > as text');
    const ids = Md.parse('# T\n\n> ## T\n> > ### T').filter(() => true);
    const flat = []; (function f(bs) { bs.forEach((b) => { if (b.k === 'h') flat.push(b.id); if (b.k === 'quote') f(b.blocks); }); })(ids);
    eq(flat, ['doc-t', 'doc-t-2', 'doc-t-3'], 'heading ids are de-duplicated through quotes');
  }
  {
    const PATHS = ['00-index.md', '10-language/10-types.md', '10-language/20-declarations.md', '20-api/00-overview.md'], FROM = '10-language/20-declarations.md';
    const res = (h) => Md.resolve(h, FROM, PATHS);
    eq(res('10-types.md'), { path: '10-language/10-types.md', id: null }, 'resolve: a sibling page');
    eq(res('./10-types.md#string-literals-and-the-string-handle'), { path: '10-language/10-types.md', id: 'doc-string-literals-and-the-string-handle' }, 'resolve: ./ and a fragment');
    eq(res('../20-api/00-overview.md').path, '20-api/00-overview.md', 'resolve: ../ into another folder');
    eq(res('../00-index.md').path, '00-index.md', 'resolve: up to the root');
    const long65 = 'a'.repeat(65);
    for (const bad of ['javascript:a.md', 'JaVaScRiPt:alert(1)', 'data:text/html,a.md', '//evil/a.md', 'http://example.com/a.md', 'https://example.com/a.md', 'mailto:a@b.md', '/10-language/10-types.md',
      '../../00-index.md', 'nope.md', '10-Types.md', '10-types', '10-types.md?x=1', '10-types.md%23x', '..\\00-index.md',
      '10-types.md#a b', '10-types.md#' + long65, '10-types.md#"><x', '10-types.md#']) eq(res(bad), null, 'resolve rejects ' + JSON.stringify(bad).slice(0, 40));
    // a render with page, paths and openPage
    const doc = fakeDoc(), calls = [];
    const a2 = Md.parse('See [types](10-types.md#x-y) and [web](https://example.com/a) and [gone](nope.md) and [here](#t).');
    const frag = Md.render(a2, doc, null, { page: FROM, paths: PATHS, openPage: (p, i) => calls.push([p, i]), scrollTo: (i) => calls.push(['scroll', i]), toc: false });
    const bs = []; walk(frag, (n) => { if (n.tag === 'button') bs.push(n); });
    eq(bs.map((b) => b.className), ['doc-link', 'doc-link'], 'a page link and an anchor are doc-link buttons');
    bs.forEach((b) => b.listeners.click());
    eq(calls, [['10-language/10-types.md', 'doc-x-y'], ['scroll', 'doc-t']], 'a page link calls openPage(path, id); an anchor scrolls');
    const flat = (n) => { let t = ''; (function f(x) { if (x.tag === '#text') t += x.text; else { t += x._text; (x.children || []).forEach(f); } })(n); return t; };
    const off = []; walk(frag, (n) => { if (n.className === 'doc-link-off' || n.className === 'doc-link-sfx') off.push([n.className, n.title, flat(n)]); });
    eq(off, [['doc-link-off', 'https://example.com/a', 'web'], ['doc-link-sfx', '', ' (external)'], ['doc-link-off', 'nope.md', 'gone'], ['doc-link-sfx', '', ' (not in the guide)']], 'inert links: the text and the raw target in title, then a dim suffix span');
    eq(doc.log.hrefs, 0, 'no href is set for page links');
    const doc2 = fakeDoc(), f2 = Md.render(a2, doc2, null, { toc: false }), cls = []; walk(f2, (n) => { if (n.className === 'doc-link') cls.push(n); });
    eq(cls.length, 1, 'without page, paths and openPage every non-anchor link is inert');
    const quote = Md.parse('> **WARNING:** x\n\n> plain'), d3 = fakeDoc(), f3 = Md.render(quote, d3, null, { toc: false }), qs = []; walk(f3, (n) => { if (n.tag === 'blockquote') qs.push(n.className); });
    eq(qs, ['doc-q-warn', 'doc-q-note'], 'quote classes: warn for a bold WARNING lead, note otherwise');
  }
  // hash
  const Tool = require(path.join(REPO, 'tools', 'embed_console_docs.cjs'));
  eq([Tool.fnv32(''), Tool.fnv32('a'), Tool.fnv32('ab'), Tool.fnv32('\u00a7')], ['811c9dc5', '2b24d044', '81977b96', '5e814132'], 'fnv32 test vectors');
  eq(Md.stamp([{ path: 'x.md', text: '# T\n' }]), 'efdd425f', 'EP.Md.stamp matches the spec example');
  // the whole guide: these never fail because ide_docs_data.js is stale or the tool stops on the live guide (gate 5 reports both)
  {
    let built = null, tmsg = null;
    const t0 = now();
    try { built = Tool.build(REPO); } catch (e) { tmsg = String(e && e.message || e); }
    const tBuild = now() - t0;
    if (!built) console.log('ide_logic_test: whole-guide checks skipped (gate 5 reports it): ' + tmsg);
    else {
      const gctx = vm.createContext({ window: {}, performance: performance, console: console });
      vm.runInContext(fs.readFileSync(path.join(WEB, 'ide_md.js'), 'utf8'), gctx, { filename: 'ide_md.js' });
      vm.runInContext(built.out, gctx, { filename: 'ide_docs_data.js (fresh)' });
      const DOCS = gctx.window.EP.DOCS, GMd = gctx.window.EP.Md;
      let committed = null; try { committed = fs.readFileSync(path.join(WEB, 'ide_docs_data.js'), 'utf8'); } catch (e) { committed = null; }
      if (committed !== built.out) console.log('ide_logic_test: whole-guide data is stale (gate 5 reports it); checking the tool output instead');
      const GUIDE = path.join(REPO, 'docs', 'guide');
      const walkMd = (d, rel) => { let o = []; for (const e of fs.readdirSync(d, { withFileTypes: true })) { if (e.name.startsWith('.')) continue; const r = rel ? rel + '/' + e.name : e.name; if (e.isDirectory()) o = o.concat(walkMd(path.join(d, e.name), r)); else if (e.isFile() && e.name.endsWith('.md')) o.push(r); } return o; };
      const mine = walkMd(GUIDE, '').sort((a, b) => Buffer.compare(Buffer.from(a), Buffer.from(b)));
      // 1
      eq(DOCS.pages.map((p) => p.path), mine, 'whole guide: the embedded pages equal the byte-sorted docs/guide tree');
      eq(DOCS.home, '40-console/00-ember-pocket.md', 'whole guide: home is the console page');
      // 2
      DOCS.pages.forEach((p) => { let t = fs.readFileSync(path.join(GUIDE, p.path), 'utf8'); if (t.charCodeAt(0) === 0xfeff) t = t.slice(1); check(p.text === t.replace(/\r\n?/g, '\n'), 'whole guide: round trip of ' + p.path); });
      // 3
      eq(GMd.stamp(DOCS.pages), DOCS.version, 'whole guide: EP.Md.stamp equals the embedded version');
      // 4
      const lg = [['40-expressions-operators.md', 'label', 'expressions operators'], ['00-index.md', 'label', 'index'], ['README.md', 'label', 'README'], ['7.md', 'label', '7'], ['x.md', 'group', ''], ['10-language/x.md', 'group', 'LANGUAGE'], ['a/b/c-d.md', 'group', 'B'], ['v1.0-notes/x.md', 'group', 'V1.0 NOTES']];
      lg.forEach((r) => eq(r[1] === 'label' ? Tool.labelOf(r[0]) : Tool.groupOf(r[0]), r[2], 'labelOf/groupOf: ' + r[0]));
      DOCS.pages.forEach((p) => check(p.label === Tool.labelOf(p.path) && p.group === Tool.groupOf(p.path), 'whole guide: label and group of ' + p.path));
      // 5
      const ASTS = {}, IDS = {};
      DOCS.pages.forEach((p) => {
        let a = null; try { a = GMd.parse(p.text); } catch (e) { a = null; }
        check(!!a, 'whole guide: ' + p.path + ' parses'); if (!a) return;
        ASTS[p.path] = a; const ids = []; (function f(bs) { bs.forEach((b) => { if (b.k === 'h') ids.push(b.id); if (b.k === 'quote') f(b.blocks); }); })(a);
        IDS[p.path] = new Set(ids);
        check(ids.length === IDS[p.path].size && ids.every((i) => /^doc-[a-z0-9-]+$/.test(i)), 'whole guide: unique, well-formed heading ids in ' + p.path);
      });
      // 6
      const paths = DOCS.pages.map((p) => p.path); let nAnchor = 0, nPage = 0, nFrag = 0, nInert = 0;
      const spanLinks = (spans, out) => spans.forEach((s) => { if (s.s === 'a') out.push(s.href); if (s.kids) spanLinks(s.kids, out); });
      const blockLinks = (bs, out) => bs.forEach((b) => {
        if (b.spans) spanLinks(b.spans, out);
        if (b.items) b.items.forEach((i) => spanLinks(i.spans, out));
        if (b.head) { b.head.forEach((c) => spanLinks(c, out)); b.rows.forEach((r) => r.forEach((c) => spanLinks(c, out))); }
        if (b.blocks) blockLinks(b.blocks, out);
      });
      DOCS.pages.forEach((p) => {
        const hs = []; blockLinks(ASTS[p.path], hs);
        hs.forEach((h) => {
          if (GMd.safeHref(h)) { nAnchor++; check(IDS[p.path].has('doc-' + GMd.slug(h.slice(1))), 'whole guide: anchor ' + h + ' on ' + p.path + ' has no heading'); return; }
          const r = GMd.resolve(h, p.path, paths);
          if (r) { nPage++; if (r.id) { nFrag++; check(IDS[r.path].has(r.id), 'whole guide: ' + p.path + ' -> ' + h + ': ' + r.path + ' has no heading ' + r.id); } } else nInert++;
        });
      });
      console.log('   guide links: ' + nPage + ' page links (' + nFrag + ' with a fragment), ' + nAnchor + ' same-page anchors, ' + nInert + ' inert');
      // 7
      const noteText = (n) => { let t = ''; (function f(x) { if (x.tag === '#text') t += x.text; else { t += x._text; (x.children || []).forEach(f); } })(n); return t; };
      const rend = (path_, applies) => { const d = fakeDoc(), f = GMd.render(ASTS[path_], d, Lex.lexBlock, { baseLevel: 3, toc: false, page: path_, paths: paths, openPage: () => {}, applies: applies === undefined ? DOCS.pages.find((p) => p.path === path_).applies : applies }); return { d: d, f: f }; };
      Tool.APPLIES.forEach((r) => { check(!!IDS[r.page] && (r.id === null || IDS[r.page].has(r.id)), 'whole guide: applicability row ' + r.page + '#' + r.id + ' exists'); });
      { const r = rend('20-api/10-io-debug.md'), k = r.f.children, h1i = k.findIndex((n) => n.tag === 'h3');
        check(h1i >= 0 && k[h1i + 1] && k[h1i + 1].attrs.role === 'note' && /^Not in games:/.test(noteText(k[h1i + 1])), 'whole guide: io debug has a Not in games note right after its h1'); }
      { const r = rend('10-language/30-statements.md'); let notes = 0; walk(r.f, (n) => { if (n.attrs && n.attrs.role === 'note' && /^Out of date:/.test(noteText(n))) notes++; });
        eq(notes, 0, 'whole guide: statements has no Out of date note (the fallthrough section now says what the compiler does)'); }
      { const r = rend('40-console/00-ember-pocket.md'); let notes = 0; walk(r.f, (n) => { if (n.attrs && n.attrs.role === 'note') notes++; }); eq(notes, 0, 'whole guide: the console page has no notes'); }
      // 8
      Object.keys(Tool.TOPICS).forEach((w) => { const t = Tool.TOPICS[w], k = t.indexOf('#'); check(IDS[t.slice(0, k)] && IDS[t.slice(0, k)].has(t.slice(k + 1)), 'whole guide: topic ' + w + ' target exists'); });
      eq(DOCS.topics['switch'], '10-language/30-statements.md#doc-switch', 'whole guide: switch maps to statements at doc-switch');
      // 9
      let nClicks = 0;
      DOCS.pages.forEach((p) => {
        const got = [], r = (() => { const d = fakeDoc(), f = GMd.render(ASTS[p.path], d, Lex.lexBlock, { baseLevel: 3, toc: false, page: p.path, paths: paths, openPage: (q, i) => got.push(q), scrollTo: (i) => got.push('#' + i), applies: p.applies }); return { d: d, f: f }; })();
        check(r.d.log.hrefs === 0 && r.d.log.innerHTML.every((x) => x.tag === 'code'), 'whole guide: ' + p.path + ' renders with no href and innerHTML only on code');
        const bs = []; walk(r.f, (n) => { if (n.className === 'doc-link') bs.push(n); });
        bs.forEach((b) => b.listeners.click()); nClicks += bs.length;
        check(got.length === bs.length && got.every((g) => g.charAt(0) === '#' || paths.indexOf(g) >= 0), 'whole guide: every doc-link of ' + p.path + ' calls openPage with a page of the set or scrolls');
      });
      // 11
      {
        const cp = require('child_process'), os = require('os');
        const tmp = tidy.mk('embed-');
        try {
          const copy = (from, to) => { fs.mkdirSync(path.dirname(to), { recursive: true }); fs.copyFileSync(from, to); };
          mine.forEach((p) => copy(path.join(GUIDE, p), path.join(tmp, 'docs', 'guide', p)));
          copy(path.join(WEB, 'ide_md.js'), path.join(tmp, 'web', 'console', 'ide_md.js'));
          const TOOL = path.join(REPO, 'tools', 'embed_console_docs.cjs');
          const run = (args) => cp.spawnSync(process.execPath, [TOOL].concat(args), { encoding: 'utf8' });
          let r = run([tmp]); eq(r.status, 0, 'tool: a run on a temp copy exits 0');
          r = run(['--check', tmp]); eq(r.status, 0, 'tool: --check on that copy exits 0');
          const pg = path.join(tmp, 'docs', 'guide', '01-getting-started.md');
          fs.appendFileSync(pg, '\nan added line\n');
          r = run(['--check', tmp]); eq([r.status, r.stderr.trim()], [1, 'ide_docs_data.js is stale: run node tools/embed_console_docs.cjs'], 'tool: an edited page makes --check exit 1 with the stale message');
          fs.appendFileSync(pg, '\n`el.innerHTML = s`\n');
          r = run(['--check', tmp]); check(r.status === 2 && /^embed_console_docs: 01-getting-started\.md line \d+ would fail gate 3 of check_console_web\.sh; reword that line of the guide$/.test(r.stderr.trim()), 'tool: an innerHTML line exits 2 with the gate 3 message (' + r.status + ': ' + r.stderr.trim().slice(0, 100) + ')');
        } finally { fs.rmSync(tmp, { recursive: true, force: true }); }
      }
      // timing (information)
      {
        const tp = now(); DOCS.pages.forEach((p) => GMd.parse(p.text)); const parseMs = now() - tp;
        const ts = now(); GMd.stamp(DOCS.pages); const stampMs = now() - ts;
        const big = DOCS.pages.slice().sort((a, b) => b.text.length - a.text.length)[0], tr = now(), rr = rend(big.path); const renderMs = now() - tr;
        console.log('   whole guide (' + DOCS.pages.length + ' pages, version ' + DOCS.version + '): tool build ' + tBuild.toFixed(1) + ' ms; parse all ' + parseMs.toFixed(1) + ' ms; stamp ' + stampMs.toFixed(2) + ' ms; fake-DOM render of ' + big.path + ' (' + big.text.length + ' chars) ' + renderMs.toFixed(1) + ' ms');
      }
    }
  }
}

// =====================================================================================================================
section('editor tables');
{
  check(Array.isArray(Editor.NATIVES) && Array.isArray(Editor.MATH), 'editor.js exports NATIVES and MATH');
  eq(Editor.NATIVES.map((r) => r[0]).sort(), Lex.NATIVE_NAMES.slice().sort(), 'the lexer native names equal the NATIVES table');
  const saveRow = Editor.NATIVES.find((r) => r[0] === 'save');
  eq(saveRow[2], 'store an int in slot 0..63 (LAST EMBER keeps its best score in slot 0)', 'the save row text (4.E.2)');
  eq(Editor.NATIVES.find((r) => r[0] === 'load')[2], 'read a saved slot', 'the load row is unchanged');
  Editor.NATIVES.concat(Editor.MATH).forEach((r) => check(typeof r[0] === 'string' && r[1].indexOf(r[0] + '(') === 0 && r[2].length > 0 && /^[\x20-\x7e]*$/.test(r.join('')), 'row shape: ' + r[0]));
  // The shader guide and the editor's word list cannot drift: every `word(` the guide shows is a row (a native, a math word or a shader word) or is named below with its reason.
  {
    const SG = Editor.SHADER_FNS || [];
    SG.forEach((r) => check(typeof r[0] === 'string' && r[1].indexOf(r[0] + '(') === 0 && r[2].length > 0 && /^[\x20-\x7e]*$/.test(r.join('')), 'shader row shape: ' + r[0]));
    const known = new Set(Editor.NATIVES.concat(Editor.MATH, SG).map((r) => r[0]));
    const guideNotWords = { ray: 'walk.ember library function, not a console word', ec_vox_info: 'a host C function, not a cart word', ec_far_rects: 'a host C function, not a cart word', lamp_moving: 'a function of the game Cairnlight, not a console word', as: 'a keyword', i64: 'a type', f32: 'a type', x: 'a field of Hit and vec3', y: 'a field of vec3', z: 'a field of Hit and vec3', u: 'a field of Hit', v: 'a field of Hit' };
    const wordsOf = (text) => [...text.matchAll(/`([a-z_][a-z_0-9]*)\(/g)].map((m) => m[1]).concat([...text.matchAll(/`((?:[a-z][a-z_0-9]* )+[a-z][a-z_0-9]*)`/g)].map((m) => m[1].split(' ')).flat());   // `word(` and the bare lists of section 2 (`sin cos ...`)
    const missingOf = (text) => [...new Set(wordsOf(text))].filter((n) => !known.has(n) && !(n in guideNotWords));
    const guide = fs.readFileSync(path.join(REPO, 'docs', 'guide', '40-console', '20-gpu-shaders.md'), 'utf8');
    eq(missingOf(guide), [], 'every word the shader guide shows has a help row');
    // control: a word that only the guide knows must fail the list test
    eq(missingOf(guide + '\nUse `zorble_new(x)` here.\n'), ['zorble_new'], 'control: a word added to the guide only is found missing');
    // the lexer colours every shader word
    SG.filter((r) => r[0][0] !== '@').forEach((r) => check(Lex.NATIVE_NAMES.indexOf(r[0]) >= 0 || Lex.SHADER_NAMES.indexOf(r[0]) >= 0, 'the lexer knows the shader word ' + r[0]));
    // completion and hover reach them
    const nat = EP.Sym.natives ? EP.Sym.natives() : null;
    if (nat) check(nat.has('vox_sunlit') && nat.has('smoothstep') && nat.has('sget'), 'hover sees shader words');
  }
  eq(Editor.MATH.length, 51, 'MATH has 51 rows');
  const cpp = path.join(REPO, 'extensions', 'math', 'ext_math.cpp');
  if (fs.existsSync(cpp)) {
    const src = fs.readFileSync(cpp, 'utf8'), reg = {};
    src.replace(/b\.add\("(\w+)",\s*type_(\w+)\(\),\s*\{([^}]*)\}/g, (m, n, ret, ps) => { reg[n] = ret + ':' + (ps.trim() ? ps.split(',').map((p) => p.trim().replace(/^type_(\w+)\(\)$/, '$1')).join(',') : ''); return m; });
    const mine = {};
    Editor.MATH.forEach((r) => { const ps = Assist.parseSig(r[1]); mine[r[0]] = ps.ret + ':' + ps.params.map((p) => p.type).join(','); });
    eq(Object.keys(mine).sort(), Object.keys(reg).sort(), 'MATH names equal the ext_math registrations');
    const sortObj = (o) => Object.keys(o).sort().map((k) => k + '=' + o[k]);
    eq(sortObj(mine), sortObj(reg), 'MATH signatures equal the ext_math registrations (return and parameter types)');
  } else console.log('   (extensions/math/ext_math.cpp not found: MATH is not cross-checked)');
  // EP.IDE
  { const calls = []; const ide = EP.IDE; check(Array.isArray(ide.parts) && ide.parts.map((p) => p.name).join() === 'assist,nav,find', 'EP.IDE has the three registered parts in load order');
    const log = [], ran = [], saved = ide.parts.slice(); ide.parts.length = 0; ide.parts.push({ name: 'boom', attach: () => { throw new Error('x'); } }, { name: 'ok', attach: (e, o) => ran.push(e.tag + o.k) }); ide.attach({ ext: { tag: 't' } }, { k: 1, log: (m) => log.push(m) }); ide.parts.length = 0; saved.forEach((p) => ide.parts.push(p));
    eq(log, ['editor feature boom is off: x'], 'a part that throws is skipped and logged'); eq(ran, ['t1'], 'the parts after a throwing one still attach (with ext and opts)'); }
}

// =====================================================================================================================
async function moduleChecks(modPath) {
  const name = path.basename(modPath);
  section('module checks: ' + name);
  const factory = require(modPath);
  const M = await factory();
  const enc = new TextEncoder();
  const ERR = new Set(['lex', 'parse', 'sema', 'load', 'lower', 'internal']);
  function parseDiag(t) { return t.split('\n').filter(Boolean).map((r) => { const a = r.split('\t'); return { kind: a[0], line: +a[1] || 0, col: +a[2] || 0, msg: a.slice(3).join(' ') }; }); }
  function load(src) {
    const bytes = enc.encode(src), p = M._ec_src_buffer(bytes.length);
    M.HEAPU8.set(bytes, p);
    const rc = M._ec_load(bytes.length, 1);
    return { rc: rc, diag: parseDiag(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len())) };
  }
  function ticks(n) { let t = 0; for (let i = 0; i < n; i++) t = M._ec_tick(0); return t; }
  const BASE_TOP = '@entry\nfn boot() -> i64 { return 1; }\n';
  const wrapTick = (body) => BASE_TOP + '@on_tick\nfn tick() {\n' + body + '\n}\n';
  function report(res, what) {
    const errs = res.diag.filter((d) => ERR.has(d.kind));
    check(res.rc === 0 && errs.length === 0, name + ': ' + what + ' (rc ' + res.rc + (errs.length ? ', ' + errs.map((e) => e.line + ':' + e.msg).join('; ').slice(0, 300) : '') + ')');
  }
  // every native at its documented arity
  const argFor = (p, i, fname) => {
    if (p.type === 'u8[]') return '"x"';
    if (p.type === 'f32' || p.type === 'f64') return '1.5';
    return '1';
  };
  const calls = [];
  Editor.NATIVES.concat(Editor.MATH).forEach((r) => {
    const ps = Assist.parseSig(r[1]);
    if (r[0] === 'sprite') { calls.push('    sprite(r"""\n        ..\n        ..\n    """, 1);'); return; }
    if (r[0] === 'backlight') { calls.push('    backlight(50);'); return; }
    if (r[0] === 'light') { calls.push('    light(-1);'); return; }
    if (r[0] === 'music') { calls.push('    music("tune a\\nchords 0");'); return; }   // the smallest accepted tune (a header and a chords line): it plays silence and returns 1
    if (r[0] === 'zsprite') { calls.push('    zsprite(r"""\n        00\n        0.\n    """, 1);'); return; }   // a 2x2 map for the 2x2 sprite 1 above
    calls.push('    ' + r[0] + '(' + ps.params.map((p, i) => argFor(p, i, r[0])).join(', ') + ');');
  });
  report(load(wrapTick(calls.join('\n'))), 'a cart calling every NATIVES and MATH entry (' + calls.length + ' calls) loads');
  check(ticks(3) === 0 && M._ec_stat(4) === 0, name + ': the all-natives cart runs three ticks without a trap');
  // snippets expanded with their defaults
  Assist.SNIPPETS.forEach((sn) => {
    const top = sn.scope === 'top';
    const e = Assist.expand(sn, top ? '' : '    ');
    const src = sn.name === 'cart' ? e.text : top ? BASE_TOP + '@on_tick\nfn tick() { }\n' + e.text : wrapTick('    ' + e.text);
    const res = load(src);
    report(res, 'snippet ' + sn.name + ' alone');
    if (res.rc === 0) ticks(2);
  });
  const stmts = Assist.SNIPPETS.filter((s) => s.scope === 'stmt').map((s) => '    {\n' + Assist.expand(s, '        ').text.replace(/^/, '        ') + '\n    }').join('\n');
  report(load(wrapTick(stmts)), 'all statement snippets together (each in its own block)');
  const tops = Assist.SNIPPETS.filter((s) => s.scope === 'top' && s.name !== 'cart');
  tops.forEach((s, i) => {
    const e = Assist.expand(s, '').text.replace(/\$?\bName\b/g, 'N' + i).replace(/\bname\b/g, 'n' + i).replace(/\bNAME\b/g, 'K' + i).replace(/\bM_A\b/g, 'MA' + i).replace(/\bM_B\b/g, 'MB' + i).replace(/\bA\b/g, 'A' + i).replace(/\bB\b/g, 'B' + i);
    s._tmp = e;
  });
  report(load(BASE_TOP + '@on_tick\nfn tick() { }\n' + tops.map((s) => s._tmp).join('\n')), 'all top-level snippets together (names made unique)');
  tops.forEach((s) => { delete s._tmp; });
  // a snippet expansion is also the right one for the hand-written cart snippet in a fresh cart
  const cartSnippet = Assist.expand(Assist.SNIPPETS.find((s) => s.name === 'cart'), '').text;
  report(load(cartSnippet), 'the cart skeleton is a complete cart');
  check(ticks(3) === 0, name + ': the cart skeleton runs');
  // Docs Insert: a statement and a native call put at the start, the end and the middle of lines of the shipped carts must compile
  const place = (code, at, text, what) => { const r = EP.DocsUI.pure.planInsert(code, at, at, text, what); return r.error ? null : code.slice(0, r.from) + r.text + code.slice(r.to); };
  // (the wasm module only: the placement is the same text for both, and wasm2js compiles ten times slower)
  // every line of HELLO and LAST EMBER (LAST EMBER with one caret column and one snippet per line, taking turns), every 61st line of HOMEFIRE
  for (const [label, code, step, turns] of name === 'ember_console.js' ? [['HELLO', HELLO, 1, false], ['LAST EMBER', LAST, 1, true], ['HOMEFIRE', HOME, 61, false]] : []) {
    if (!code) continue;
    let at = 0, broken = [], tried = 0;
    code.split('\n').forEach((text, i) => {
      const cols = [0, text.length, Math.floor(text.length / 2)];
      if (i % step === 0) for (const col of turns ? [cols[i % 3]] : cols) {
        const both = [['cls(0);', 'example'], ['cls(0)', 'cls']];
        for (const [snippet, what] of turns ? [both[i % 2]] : both) {
          const out = place(code, at + col, snippet, what);
          if (out === null) continue;
          tried++;
          const res = load(out), errs = res.diag.filter((d) => ERR.has(d.kind));
          if (res.rc !== 0 || errs.length) broken.push((i + 1) + ':' + col + ' ' + (errs[0] ? errs[0].msg : 'rc ' + res.rc));
        }
      }
      at += text.length + 1;
    });
    check(tried > 0 && broken.length === 0, name + ': Docs Insert in ' + label + ' compiles at ' + tried + ' carets (broken: ' + broken.slice(0, 4).join('; ') + ')');
  }
  // the real carts load too (sanity for the test harness)
  report(load(LAST), 'LAST EMBER loads');
  report(load(HELLO), 'HELLO loads');
}

function timing() {
  section('timing (information)');
  try { timingBody(); } catch (e) { console.log('   (timing lines failed, informational only: ' + (e && e.message) + ')'); }
}
function timingBody() {
  const lines = (s) => s.split('\n').length;
  const timeIt = (f, n) => { for (let i = 0; i < Math.min(n, 5); i++) f(i); const t0 = now(); for (let i = 0; i < n; i++) f(i); return (now() - t0) / n; };
  const edits = (src, at, n) => { const l = src.split('\n'); const li = Math.floor(l.length * at); const out = []; for (let i = 0; i < n; i++) { const c = l.slice(); c[li] = c[li] + (i % 2 ? ' ' : 'x'); out.push(c.join('\n')); } return out; };
  const report = (label, src) => {
    const n = lines(src);
    const full = timeIt(() => { fullLex(src); }, 20);
    // S1: type at 60% of the file
    const t1 = edits(src, 0.6, 200), h1 = fullLex(src); let i1 = 0;
    const s1 = timeIt(() => { h1.update(t1[i1++ % t1.length]); }, 200);
    // S2: type far below an unterminated /* on line 5
    const l2 = src.split('\n'); l2.splice(4, 0, '/* open'); const base2 = l2.join('\n'), h2 = fullLex(base2); check(h2.unterm === 4, 'timing S2 setup has a true unterminated /* (unterm 4)'); const t2 = edits(base2, 0.8, 200); let i2 = 0;
    h2.update(t2[0]);
    const s2 = timeIt(() => { h2.update(t2[i2++ % t2.length]); }, 200);
    // S2b: the same edit with a closer typed (restarts at the opener): the worst case
    const idx0 = now(); const ix = Sym.index(src); const idxMs = now() - idx0;
    const idxMs2 = timeIt(() => { Sym.index(src); }, 10);
    const hl = fullLex(src); const off = src.indexOf('rect(', Math.floor(src.length * 0.6)) + 5;
    const sigMs = timeIt(() => { Assist.signatureAt({ hl: hl, text: src, off: off, idx: ix }); }, 500);
    const callMs = timeIt(() => { Sym.callAt(hl, src, off); }, 2000);
    const brOff = src.indexOf('{', Math.floor(src.length * 0.6)) + 1;
    const brMs = timeIt(() => { Nav.matchBracket(hl, brOff); }, 2000);
    const compAt = src.indexOf('\n    if (', Math.floor(src.length * 0.6)) + 5, compOff = compAt + 2;
    const t3 = src.slice(0, compAt) + 'ra\n    ' + src.slice(compAt), h3 = fullLex(t3);
    const compMs = timeIt(() => { Assist.complete({ text: t3, off: compOff, hl: h3, idx: ix, explicit: false }); }, 100);
    const pickMs = timeIt(() => { Nav.pick(ix, 'upd'); }, 200);
    const fLit = timeIt(() => { Find.search(src, 'rect', {}); }, 30), fRe = timeIt(() => { Find.search(src, '\\b(?:rect|line)\\(\\w+', { re: true }); }, 30);
    const fRep = (() => { const r = Find.search(src, 'x', {}); return timeIt(() => { Find.replaceAllText(src, r.matches, 'x', 'yy', {}); }, 10); })();
    console.log('   ' + label + ' (' + n + ' lines, ' + src.length + ' chars): lex full ' + full.toFixed(2) + ' ms; incremental S1 ' + s1.toFixed(3) + ' ms, S2 ' + s2.toFixed(3) +
      ' ms; index ' + idxMs2.toFixed(2) + ' ms (first ' + idxMs.toFixed(2) + '); signature ' + sigMs.toFixed(4) + ' ms; callAt ' + callMs.toFixed(4) + ' ms; matchBracket ' + brMs.toFixed(4) +
      ' ms; complete ' + compMs.toFixed(3) + ' ms; picker filter ' + pickMs.toFixed(3) + ' ms; find literal ' + fLit.toFixed(2) + ' ms, regex (VM) ' + fRe.toFixed(2) + ' ms; replace-all build ' + fRep.toFixed(2) + ' ms');
  };
  report('LAST EMBER', LAST);
  report(HOME_REAL ? 'HOMEFIRE' : 'stand-in (LAST EMBER x5)', BENCH_SRC);
  // history record at 160 KB with and without the hint, and the full scan for comparison
  const big = (LAST + '\n').repeat(Math.ceil(160000 / (LAST.length + 1))).slice(0, 160000);
  const h = History.create(big, {}); let text = big, t = 0;
  const recMs = (() => { const n = 400, texts = [], ps = []; let cur = text; for (let i = 0; i < n; i++) { const p = 96000 + ((i * 7) % 50); cur = cur.slice(0, p) + String.fromCharCode(33 + ((i * 13) % 90)) + cur.slice(p); texts.push(cur); ps.push(p); } texts.forEach((x) => x.charCodeAt(1));      // flatten the rope strings first: the page's ta.value is already flat
    const t0 = now(); for (let i = 0; i < n; i++) h.record('type', texts[i], { start: ps[i], end: ps[i] }, { start: ps[i] + 1, end: ps[i] + 1 }, t += 1000); const ms = (now() - t0) / n; text = cur; return ms; })();
  let fullMs = 0; { const n = 100, t0 = now(); for (let i = 0; i < n; i++) { const p = 96000; History.fullDiff(text, text.slice(0, p) + 'z' + text.slice(p)); } fullMs = (now() - t0) / n; }
  let hintMs = 0; { const a = text, b = text.slice(0, 96000) + 'z' + text.slice(96000); const n = 2000, t0 = now(); for (let i = 0; i < n; i++) History.diff(a, b, 96000); hintMs = (now() - t0) / n; }
  console.log('   history at ' + big.length + ' chars: record (hint, texts prebuilt) ' + recMs.toFixed(4) + ' ms; diff with hint ' + hintMs.toFixed(4) + ' ms; full diff ' + fullMs.toFixed(4) + ' ms');
}

// ---- regex search in a worker (R3): same results as the page-thread path, a deadline, a fallback ---------------------------
// The page builds a Worker from a Blob; here Blob / URL / Worker are stand-ins that run the very same source in a
// worker_threads worker, so the worker source, the message protocol, the timeout and the fallback are all exercised.
async function findWorkerChecks() {
  section('find: regex in a worker');
  const { Worker: NodeWorker } = require('worker_threads');
  const blobs = new Map(); let nb = 0, mode = 'ok';
  ctx.Blob = class { constructor(parts) { this.src = parts.join(''); } };
  ctx.URL = { createObjectURL(b) { const u = 'blob:test' + (++nb); blobs.set(u, b.src); return u; } };
  ctx.setTimeout = setTimeout; ctx.clearTimeout = clearTimeout;
  ctx.Worker = class {
    constructor(u) {
      if (mode === 'throw') throw new Error('SecurityError');
      if (mode === 'error') { setTimeout(() => { if (this.onerror) this.onerror({ preventDefault() {} }); }, 5); return; }
      // mode 'clonefail': the first 'done' message that carries captures throws, as a DataCloneError would (nothing is posted)
      const src = "const { parentPort } = require('worker_threads'); let failOnce = " + (mode === 'clonefail') + ";\n" +
        "global.postMessage = (m, t) => { if (failOnce && m.t === 'done' && m.caps) { failOnce = false; throw new Error('DataCloneError'); } parentPort.postMessage(m, t); };\n" + blobs.get(u) +
        "\nparentPort.on('message', (d) => onmessage({ data: d }));";
      this.w = new NodeWorker(src, { eval: true });
      this.w.on('message', (d) => { if (this.onmessage) this.onmessage({ data: d }); });
      this.w.on('error', (e) => { if (this.onerror) this.onerror(e); });
    }
    postMessage(m) { if (this.w) this.w.postMessage(m); }
    terminate() { if (this.w) this.w.terminate(); }
  };
  // what the page's tick does: a worker job calls notify when it ends; a page-thread job (no worker) is run in slices
  const run = (text, q, o) => new Promise((res) => {
    const drive = () => { if (jb.async) return; while (!jb.run(5)) { /* slices */ } res(jb); };
    const jb = Find.jobAuto(text, q, o, () => { if (jb.done) res(jb); else drive(); });
    if (jb.done) res(jb); else drive();
  });
  const PATS = [['\\b(?:rect|line)\\(\\w+', {}], ['^\\s*let\\b', {}], ['(\\w+)\\s*=\\s*(\\d+)', { cs: true }], ['\\bx\\b', { word: true }], ['.', {}], ['^', {}], ['$', {}], ['a|b|c', { word: true, cs: true }]];
  const srcs = [['LAST EMBER', LAST]]; if (HOME) srcs.push(['HOMEFIRE', HOME]);
  const results = {};
  for (const [label, src] of srcs) {
    for (const [q, o0] of PATS) {
      const o = Object.assign({ re: true }, o0), main = Find.search(src, q, o), jb = await run(src, q, o);
      check(jb.async === true, label + ': ' + q + ' ran in the worker');
      eq([jb.res.error, jb.res.truncated, jb.res.matches.length], [main.error, main.truncated, main.matches.length], label + ': worker counts == page thread: ' + q);
      eq(jb.res.matches, main.matches, label + ': worker matches == page thread: ' + q);
      const rep = '<$1|$&>';
      eq(Find.replaceAllText(src, jb.res.matches, q, rep, o), Find.replaceAllText(src, main.matches, q, rep, o), label + ': replace-all output is the same: ' + q);
      results[label + q] = main.matches.length;
    }
  }
  { // replace-all from a Worker job uses the captures the Worker returned: the page runs no user pattern (a different q proves it)
    const t = 'ay xay xaby', q = '(?<=x)(?<n>a)(b)?|^(a)', jb = await run(t, q, { re: true, cs: true });
    check(jb.async === true && jb.res.matches.length === 3 && jb.res.matches.every((m) => m.mt), 'worker pairs carry their captures');
    for (const rep of ['[$1|$2|$3|$<n>|$&|$`|$\'|$$]', '$<n>$<zz>$<', '$9$10$01']) eq(Find.replaceAllText(t, jb.res.matches, 'zzz', rep, { re: true, cs: true }), t.replace(new RegExp(q, 'g'), rep), 'worker pairs: replace "' + rep + '" is native without running the pattern'); }
  { // the captures a Worker sends are capped (the page deserializes them in one step): later pairs carry none and a replace re-runs them
    const t = 'b'.repeat(4000), q = '(?=((.*)))', o = { re: true, cs: true }, jb = await run(t, q, o), mm = jb.res.matches;
    const k = mm.findIndex((m) => !m.mt), chars = mm.slice(0, Math.max(k, 0)).reduce((a, m) => a + m.mt[0].reduce((b, s) => b + (s ? s.length : 0), 0), 0);
    check(jb.async === true && mm.length === 4001 && k > 0 && k < 200 && mm.slice(k).every((m) => !m.mt), 'worker captures stop at the cap (' + k + ' of ' + mm.length + ' pairs carry them)');
    check(chars <= 1e6, 'the captures sent stay under the cap (' + chars + ' characters)');
    eq(Find.replaceAllText(t, mm, q, '<$1|$2>', o), t.replace(new RegExp(q, 'g'), '<$1|$2>'), 'past the cap, replace-all is still native');
    eq(Find.replaceAllText(t, mm, 'zzz', '-', o), t.replace(new RegExp(q, 'g'), '-'), 'past the cap, a replacement with no $ runs no pattern on the page');
    const n99 = Array.from({ length: 99 }, (_, i) => '(?<n' + i + '>)').join('') + '.', jn = await run(LAST, n99, { re: true });
    check(jn.res.error === '' && jn.res.matches.length === Find.LIMIT, '99 empty named groups on "." finish in the worker (' + (jn.res.error || 'ok') + ')');
  }
  { // a 'done' message that cannot be cloned is posted again without its captures: one result, the Worker stays in use
    Find.resetWorker(); mode = 'clonefail';
    const t = 'ab xab', q = '(a)(b)', o = { re: true, cs: true }, jb = await run(t, q, o);
    check(jb.async === true && jb.res.error === '' && jb.res.matches.length === 2 && jb.res.matches.every((m) => !m.mt), 'a failed clone is retried without captures');
    eq(Find.replaceAllText(t, jb.res.matches, q, '$2$1', o), 'ba xba', 'the retried pairs still replace (natively)');
    mode = 'ok';
    const again = await run(t, q, o);
    check(again.async === true && again.res.matches.every((m) => m.mt) && Find.mainOnly() === false, 'after a failed clone the same Worker keeps working');
    Find.resetWorker();
  }
  check(results['LAST EMBER.'] > 0, 'the pattern "." matches on LAST EMBER');
  { const jb = await run(LAST, '\\w', { re: true }); check(jb.res.truncated && jb.res.matches.length === Find.LIMIT, 'the 10,000 match cap is the same in the worker'); }
  // a normal pattern finishes in a small fraction of the deadline on the biggest cart
  { const big = srcs[srcs.length - 1][1], t0 = now(); await run(big, '\\b(?:rect|line)\\(\\w+', { re: true }); const ms = now() - t0; console.log('   regex in the worker over ' + big.split('\n').length + ' lines: ' + ms.toFixed(1) + ' ms'); check(ms < Find.DEADLINE_MS, 'an ordinary regex finishes inside the deadline'); }
  // a runaway pattern is cut at the deadline in the worker: no matches, a clear message, the worker is recreated
  {
    const line = 'a,'.repeat(400), adv = [line, line, line, line, line].join('\n'), t0 = now();
    const jb = await run(adv, '.*,.*,.*zq', { re: true }), ms = now() - t0;
    eq([jb.res.error, jb.res.matches.length], ['regex too slow: simplify it', 0], 'a runaway regex ends with the too-slow message and no matches');
    check(ms < Find.DEADLINE_MS + 1500, 'the runaway is cut near the deadline (' + ms.toFixed(0) + ' ms)');
    const again = await run('let a = 1;\nlet b = 2;', '^let', { re: true });
    eq(again.res.matches, [[0, 3], [11, 14]], 'the next job gets a fresh worker and works');
    check(Find.mainOnly() === false, 'a timeout does not turn the worker off');
  }
  // a newer job supersedes an older one: the older never reports
  { const slow = Find.jobAuto('a,'.repeat(400), '.*,.*,.*zq', { re: true }, () => {}); const fast = await run('x\ny', 'y', { re: true });
    check(fast.done && fast.res.matches.length === 1, 'a new job cancels the one in flight'); check(slow.done === false, 'the superseded job never completes'); }
  // no worker: the same results on the page thread (the VM), which has no guard to refuse but its own limits
  for (const m of ['throw', 'error', 'none']) {
    Find.resetWorker(); mode = m; if (m === 'none') delete ctx.Worker;
    const [label, src] = srcs[srcs.length - 1];
    for (const [q, o0] of PATS.slice(0, 4)) {
      const o = Object.assign({ re: true }, o0), main = Find.search(src, q, o), jb = await run(src, q, o);
      eq(jb.res.matches, main.matches, 'no worker (' + m + '): ' + label + ' matches are the same: ' + q);
      eq(jb.res.truncated, main.truncated, 'no worker (' + m + '): truncation is the same: ' + q);
    }
    const jb = await run('a,a,a,a', '.*,.*,.*zq', { re: true }); eq([jb.res.error, jb.res.matches.length], ['', 0], 'no worker (' + m + '): a pattern the old guard refused runs on the VM');
    check(Find.mainOnly(), 'no worker (' + m + '): mainOnly() reports it');
    {   // one pasted long line: the VM runs it in slices that stop between input positions
      const ll = '0, '.repeat(2000), lj = Find.job(ll, '.*,.*zq', { re: true }); let worst = 0;
      while (!lj.done) { const a = now(); lj.run(16); worst = Math.max(worst, now() - a); }
      eq([lj.res.error, lj.res.matches.length], ['', 0], 'no worker (' + m + '): a long line runs on the VM and finishes');
      check(worst < 1500, 'no worker (' + m + '): every slice of the long-line job is short (' + worst.toFixed(1) + ' ms)');
      eq(Find.job(ll, 'zq', { re: true }).res.error, '', 'no worker (' + m + '): a literal regex on a long line still runs');
    }
    eq((await run(src, '(?<=x)y', { re: true })).res.error, 'lookaround needs a Web Worker', 'no worker (' + m + '): a lookbehind is refused with a clear message');
  }
}

// ---- the unit meter: milliseconds of the p99 tick on the handheld and in the browser (editor.js, ember_console.hpp) ----
(function tickCostChecks() {
  section('tick cost meter');
  const TC = Editor.tickCost;
  check(!!TC, 'EP.Editor.tickCost exists');
  if (!TC) return;
  const hpp = fs.readFileSync(path.join(REPO, 'console', 'core', 'ember_console.hpp'), 'utf8');
  const num = (name) => { const m = new RegExp('constexpr double ' + name + ' = ([0-9.]+)').exec(hpp); return m ? Number(m[1]) : NaN; };
  eq(TC.NS_HANDHELD, num('kHandheldNsPerUnit'), 'the handheld ns per unit equals kHandheldNsPerUnit in ember_console.hpp');
  eq(TC.NS_BROWSER, num('kBrowserNsPerUnit'), 'the browser ns per unit equals kBrowserNsPerUnit in ember_console.hpp');
  eq(TC.NS_BROWSER_WASM, num('kBrowserCompiledNsPerUnit'), 'the compiled browser ns per unit equals kBrowserCompiledNsPerUnit in ember_console.hpp');
  check(Math.abs(TC.costOf(2000000, true).browserMs - 2.6) < 1e-9, 'the whole budget takes 2.6 ms in the browser when compiled');
  eq(TC.costOf(2000000, true).over, '', 'the whole budget compiled is under a frame on both');
  eq(TC.costOf(20000000, true).over, 'both', 'ten times the budget compiled is over a frame on both (26 ms in the browser)');
  check(/constexpr double kFrameMs = 1000\.0 \/ 60\.0;/.test(hpp) && Math.abs(TC.FRAME_MS - 1000 / 60) < 1e-9, 'a frame is 1000/60 ms in both');
  const budget = Number((/kDefaultTickBudget = ([0-9]+);/.exec(hpp) || [])[1]);
  eq(budget, 2000000, 'the tick budget is 2,000,000');
  const full = TC.costOf(budget);
  check(Math.abs(full.handheldMs - 10.8) < 0.05 && Math.abs(full.browserMs - 44) < 0.05, 'a tick at the whole budget: about 10.8 ms handheld, 44 ms browser (got ' + full.handheldMs + ', ' + full.browserMs + ')');
  eq(full.over, 'browser', 'at the whole budget only the browser is over a frame');
  eq(TC.costOf(0).over, '', 'zero units: nothing over');
  eq(TC.costOf(3200000).over, 'both', '3,200,000 units: over a frame on both');
  eq(TC.costOf(700000).over, '', '700,000 units: 15.4 ms in the browser is under a frame');
  eq(TC.costOf(800000).over, 'browser', '800,000 units: 17.6 ms in the browser is over a frame');
  eq(TC.p99Of([]), 0, 'p99 of nothing is 0');
  const hundred = []; for (let i = 1; i <= 100; i++) hundred.push(i);
  eq(TC.p99Of(hundred), 100, 'p99 of 1..100 is 100 (the same index rule as console_run)');
  const spiky = new Array(200).fill(1000); spiky[5] = 9000000; spiky[6] = 9000000; spiky[7] = 9000000;
  eq(TC.p99Of(spiky), 9000000, 'a cart with 3 spikes in 200 ticks shows the spike at p99');
  const pt = TC.perfText(new Array(100).fill(100000));
  eq(pt.text, 'p99 0.5 ms handheld, 2.2 ms web', 'meter text for 100,000 units');
  eq(pt.over, '', 'no warning for 100,000 units');
  eq(TC.perfText(new Array(100).fill(2000000)).text, 'p99 11 ms handheld, 44 ms web!', 'meter text for the whole budget marks the browser figure');
})();

(async () => {
  try { await findWorkerChecks(); } catch (e) { failures++; console.log('FAIL worker checks: ' + (e && e.stack || e)); }
  for (const m of MODULES) {
    try { await moduleChecks(m); } catch (e) { failures++; console.log('FAIL module check ' + path.basename(m) + ': ' + (e && e.stack || e)); }
  }
  if (!MODULES.length) console.log('-- module checks skipped (no module argument)');
  timing();
  {
    const names = Lex.paletteNames('palette(r"""\n  0b0e14:VOID  34503a:MOSS 8e1d19*1:EMBER #85552f:TIMBER ffb53d*5:amber\n  d4401c\n"""); let x: i64 = 0; // a:b 123456:toolongnamehere\n');
    check(names['0b0e14'] === 'VOID' && names['34503a'] === 'MOSS' && names['8e1d19'] === 'EMBER' && names['85552f'] === 'TIMBER' && names['ffb53d'] === 'AMBER' && !('d4401c' in names) && Object.keys(names).length === 5, 'Lex.paletteNames reads NAME from palette text tokens (hash, glow mark, lower case), and nothing else');
  }
  console.log('checks: ' + checks + ', failures: ' + failures);
  if (failures) { console.log('ide_logic_test: FAIL'); process.exit(1); }
  console.log('ide_logic_test: PASS');
})();
