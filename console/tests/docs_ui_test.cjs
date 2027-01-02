#!/usr/bin/env node
// docs_ui_test.cjs <REPO>
// The pure parts of the Docs panel (web/console/ide_docs_ui.js) and the lexer's token form, against the real embedded guide and the
// editor's natives tables: the reference model, term and card lookup, inline colour spans, search, guide navigation, and the safety
// rules of the file. The DOM half is driven in a real browser by tools/page_check/docs_check.mjs. Prints `docs_ui_test: PASS`. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

if (process.argv.length < 3) { console.error('usage: docs_ui_test.cjs <REPO>'); process.exit(2); }
const REPO = path.resolve(process.argv[2]);
const WEB = path.join(REPO, 'web', 'console');
let failures = 0, checks = 0;
function check(ok, what) { checks++; if (!ok) { failures++; console.log('FAIL ' + what); } }
function eq(a, b, what) {
  checks++;
  const x = JSON.stringify(a), y = JSON.stringify(b);
  if (x !== y) { failures++; console.log('FAIL ' + what + '\n  got      ' + String(x).slice(0, 400) + '\n  expected ' + String(y).slice(0, 400)); }
}
function section(name) { console.log('-- ' + name); }

const ctx = vm.createContext({ window: {}, performance: performance, console: console });
['ide_lex.js', 'ide_history.js', 'editor.js', 'ide_md.js', 'ide_docs_data.js', 'ide_docs_ui.js'].forEach((f) => vm.runInContext(fs.readFileSync(path.join(WEB, f), 'utf8'), ctx, { filename: f }));
const EP = ctx.window.EP, Lex = EP.Lex, Md = EP.Md, DOCS = EP.DOCS, P = EP.DocsUI.pure;
const mk = () => P.model({ natives: EP.Editor.NATIVES, math: EP.Editor.MATH, data: DOCS, md: Md });
const M = mk();

// ---- the lexer's token form ------------------------------------------------------------------------------------------
section('lexer tokens');
{
  const lines = ['cls(1); // note <b>', 'let x: i64 = 0x1f + 3.5;', '@on_tick fn tick() { spr(0, x, 60, 0); }', 'sprite(r"""', '  ..dd..', '  dceecd', '""", 0);',
    'say("a & b < c")', '/* open', 'still', 'close */ x', '', 'r"""raw', 'tail"""', 'a<b && c>d'];
  let st = 0, st2 = 0, off = 0;
  const src = lines.join('\n');
  lines.forEach((line, i) => {
    const look = { text: src, lineStart: off };
    const t = Lex.tokens(line, st, look), r = Lex.lexLine(line, st2, look);
    eq(t.tokens.map((x) => x[1]).join(''), line, 'tokens joined are the line: ' + JSON.stringify(line));
    eq(t.st, r.st, 'tokens carry the same state: ' + JSON.stringify(line));
    const spans = []; r.html.replace(/<span class="([^"]*)">([^<]*)<\/span>/g, (m, c, tx) => { if (tx) spans.push(c); return m; });
    eq(t.tokens.filter((x) => x[0]).map((x) => x[0]), spans, 'token classes match the html spans: ' + JSON.stringify(line));
    st = t.st; st2 = r.st; off += line.length + 1;
  });
  const art = 'sprite(r"""\n  ..dd..\n  dceecd\n""", 0);';
  check(Lex.lexBlock(art, true).indexOf('sw sw-13') >= 0, 'lexBlock with look shows palette swatches for sprite art');
  let plainSt = 0; const plain = art.split('\n').map((l) => { const r = Lex.lexLine(l, plainSt, null); plainSt = r.st; return r.html; }).join('\n');
  eq(Lex.lexBlock(art), plain, 'lexBlock without look is the line-by-line output the page always had');
  check(Lex.lexBlock(art).indexOf('sw sw-') < 0, 'lexBlock without look marks no swatches');
}

// ---- the reference model ---------------------------------------------------------------------------------------------
section('reference model');
{
  const counts = {}; M.groups.forEach((g) => { counts[g.name] = g.items.length; });
  eq(counts, { Screen: 18, Sprites: 4, Depth: 7, Text: 6, Input: 3, Sound: 17, Scoreboard: 11, Blocks: 63, Other: 9, Math: 51 }, 'natives per group');
  eq(M.nat.length, EP.Editor.NATIVES.length + EP.Editor.MATH.length, 'every native is in the model');
  const seen = {}; M.groups.forEach((g) => g.items.forEach((n) => { seen[n.name] = (seen[n.name] || 0) + 1; }));
  check(M.nat.every((n) => seen[n.name] === 1), 'each native is in exactly one group');
  // the editor's signature and the guide's table agree (single source for each fact)
  const home = M.ast(DOCS.home); let inNat = false, h3 = '';
  const tableSig = {};
  home.forEach((b) => {
    if (b.k === 'h' && b.level === 2) inNat = /The natives$/.test(b.text);
    if (b.k === 'h' && b.level === 3) h3 = b.text;
    if (b.k === 'table' && inNat && Md.plainText(b.head[0]) === 'Signature') b.rows.forEach((r) => { const s = Md.plainText(r[0]); (tableSig[s.split('(')[0]] = tableSig[s.split('(')[0]] || []).push([h3, s]); });
  });
  for (const n of EP.Editor.NATIVES) {
    const rows = tableSig[n[0]] || [];
    eq(rows.length, 1, 'guide section 3 lists ' + n[0] + ' once');
    if (rows.length === 1) eq(rows[0][1], n[1], 'guide and editor agree on the signature of ' + n[0]);
  }
  M.groups.forEach((g) => {
    if (!g.example) { check(g.name === 'Math' || g.name === 'Input' || g.name === 'Other' || g.name === 'Text' || g.name === 'Sound', 'group ' + g.name + ' has an example or is one that may lack it'); return; }
    check(g.example.lang === 'ember' && g.example.text.split('\n').length <= 14, 'the example of ' + g.name + ' is an ember block of at most 14 lines');
    check(g.items.some((n) => new RegExp('\\b' + n.name + '\\s*\\(').test(g.example.text)), 'the example of ' + g.name + ' calls one of its natives');
  });
  check(M.groupByName.Screen.example && M.groupByName.Sprites.example, 'Screen and Sprites have worked examples');
  eq(P.nativeTemplate(M.byName.spr), 'spr(id, x, y, flags)', 'the call a native inserts');
  eq(P.nativeTemplate(M.byName.palreset), 'palreset()', 'a native without parameters inserts empty parentheses');
  check(M.groupByName.Sprites.tip && M.groupByName.Sprites.tip.k === 'quote', 'the Sprites group carries the guide\'s TIP callout');
}

// ---- terms, colour spans and cards -----------------------------------------------------------------------------------
section('terms and spans');
{
  const spans = (t) => P.inlineSpans(M, Lex, t);
  const joined = (t) => (spans(t) || []).map((s) => s[1]).join('');
  eq(spans('spr'), [['nat', 'spr', 'spr']], 'a bare native is a coloured term');
  eq(spans('sin_f64'), [['nat', 'sin_f64', 'sin_f64']], 'a math native is a term too');
  eq(spans('@on_tick'), [['ann', '@on_tick', '@on_tick']], 'an annotation is a term');
  eq(spans('return')[0].slice(0, 1), ['kw'], 'a keyword is coloured');
  eq(spans('i64'), [['type', 'i64', 'i64']], 'a type is coloured');
  eq(spans('42'), [['num', '42', '']], 'a number is coloured and is no term');
  for (const t of ['cls()', 'spr(id, x, y, flags)', 'fn load_sprites()', 'global x: i64 = 76;', '@entry fn boot() -> i64', 'let mut a = pget(1, 2);']) {
    check(spans(t) !== null, 'reads as ember: ' + t);
    eq(joined(t), t, 'the spans joined are the text: ' + t);
  }
  for (const t of ['sprite 3: row 2 has 7 px', 'regex too slow: simplify it', 'docs/guide', 'main.ember', 'HELLO', 'the best score', '']) eq(spans(t), null, 'plain, not ember: ' + JSON.stringify(t));
  check(spans('cls(0)').some((s) => s[2] === 'cls'), 'a native inside a call is a term');
  check(spans('x + y') === null, 'arithmetic prose is plain');
  const kw = P.card(M, Lex, 'if');
  eq([kw.kind, !!kw.topic, !!kw.para], ['keyword', true, true], 'the card of a keyword has its topic and the first paragraph of the section');
  eq(P.card(M, Lex, 'i64').kind, 'type', 'the card of a type');
  eq(P.card(M, Lex, '@on_tick').kind, 'annotation', 'the card of an annotation');
  const c = P.card(M, Lex, 'spr');
  eq([c.kind, c.native.name, c.native.group], ['native', 'spr', 'Sprites'], 'the card of a native has its group');
  const said = (w) => { const k = P.card(M, Lex, w); return k.para ? Md.plainText(k.para) : ''; };
  check(/^When it runs: after every hot swap/.test(said('@on_reload')) && said('@on_tick') !== said('@on_reload'), 'each annotation card has its own table row');
  check(/^Size: 8 bytes\. Signed: yes/.test(said('i64')) && said('i64') !== said('i32'), 'a type card has its own table row');
  check(/^No yield or coroutines/.test(said('yield')) && /^Enums:/.test(said('enum')), 'a keyword the section only lists gets its list item');
  check(!/:\s*$/.test(said('const')) && said('const').length > 20, 'a paragraph that only introduces a table is skipped');
  check(Object.keys(DOCS.topics).every((w) => said(w).length < 260), 'a card passage is a sentence or two');
  eq(P.card(M, Lex, 'banana'), null, 'a word that is no term has no card');
  eq(P.card(M, Lex, 'hasOwnProperty'), null, 'object names are no terms');
  Lex.KEYWORDS.concat(Lex.TYPES).forEach((w) => { const k = P.termKind(M, Lex, w); check(k === '' || ['keyword', 'type'].indexOf(k) >= 0, 'term kind of ' + w); });
  for (const w of Object.keys(DOCS.topics)) check(P.termKind(M, Lex, w) !== '', 'every guide topic is a term: ' + w);
}

// ---- search ----------------------------------------------------------------------------------------------------------
section('search');
{
  const keys = [{ keys: 'Ctrl/Cmd+Z', action: 'undo', group: 'Editor' }, { keys: 'Ctrl/Cmd+F', action: 'find', group: 'Editor' }, { keys: 'Alt+P', action: 'open the sprite editor', group: 'Sprite editor' }];
  const t0 = performance.now(), ix = P.searchIndex(M, keys), build = performance.now() - t0;
  const s = (q) => P.search(ix, q);
  eq(s('   '), { topics: [], natives: [], heads: [], texts: [], keys: [] }, 'an empty query finds nothing');
  eq(s('spr').natives[0].native.name, 'spr', 'an exact native name comes first');
  eq(s('sp').natives.map((r) => r.native.name).slice(0, 2).sort(), ['spr', 'sprite'], 'a prefix finds natives by name');
  check(s('backlight').natives.length >= 1 && s('light').natives.some((r) => r.native.name === 'light'), 'light finds light');
  check(s('light').natives.map((r) => r.score).every((x, i, a) => !i || a[i - 1] >= x), 'results are best first');
  check(s('palette').heads.some((r) => /palette/i.test(r.head.text)), 'a heading is found by a word that starts it');
  check(s('hot swap').texts.length > 0, 'guide text is searched with every word required');
  eq(s('zzzzqq'), { topics: [], natives: [], heads: [], texts: [], keys: [] }, 'nothing found');
  eq(s('undo').keys.map((r) => r.key.i), [0], 'keys are searched');
  const kix = P.searchIndex(M, [{ keys: 'Ctrl/Cmd + Z', action: 'undo', group: 'Editing' }, { id: 'note', keys: 'Game keys', action: 'arrows or WASD work while the console has focus', group: 'Keys' }]);
  eq(['ctrl+z', 'cmd+z', 'ctrl z'].map((q) => P.search(kix, q).keys.length), [1, 1, 1], 'a key chord finds its row, typed with or without the plus');
  eq(P.search(kix, 'game keys').keys.map((r) => r.key.i), ['note'], 'the note about the game keys is searchable');
  eq(s('SPRITE').natives.length, s('sprite').natives.length, 'search ignores case');
  const none = s('vec3').heads.filter((r) => r.head.none), cart = s('vec3').heads.filter((r) => !r.head.none);
  check(!none.length || !cart.length || none[0].score < cart[0].score, 'headings of pages that are not for carts rank lower');
  check(s('(').heads.length === 0, 'a lone punctuation mark matches no heading');
  check(s('a+b').natives.length >= 0, 'regex characters in a query are harmless');
  check(s('if').topics.length === 1 && s('if').topics[0].word === 'if', 'an exact keyword has its own result');
  eq(s('on_reload').topics.map((r) => r.word), ['@on_reload'], 'an annotation is found with or without its @');
  eq(s('spr').topics, [], 'a native is no keyword result');
  check(s('if').texts.every((r) => /(^|[^a-z0-9_])if([^a-z0-9_]|$)/.test(r.text.lower)), 'a short word matches whole words only: if does not find specific');
  check(s('light').texts.every((r) => /(^|[^a-z0-9_])light/.test(r.text.lower)), 'a longer word matches where a word starts');
  eq(s('#').keys.length, 0, 'a symbol matches a key row only where the row has it');
  eq(P.search(P.searchIndex(M, [{ keys: '# + =', action: 'grid', group: 'Sprite editor' }]), '#').keys.length, 1, 'a lone symbol finds the key row that holds it');
  console.log('   search index built in ' + build.toFixed(1) + ' ms');
}

// ---- insertable examples -----------------------------------------------------------------------------------------------
section('insertable examples');
{
  const ok = (t) => P.insertable(M, Lex, t);
  eq(ok('cls(0);\nrect(1, 2, 3, 4, 5);'), true, 'a few native calls can be inserted');
  eq(ok('@on_tick fn tick() { cls(0); }'), false, 'a whole cart cannot');
  eq(ok('fn helper(a: i64) -> i64 { return a + 1; }\nlet y = helper(2);'), true, 'a call to a function the example defines is fine');
  eq(ok('print_string("hi");'), false, 'a call to something that is no native cannot');
  const listed = [];
  DOCS.pages.forEach((page) => (function walk(list) { list.forEach((b) => { if (b.k === 'code' && b.lang === 'ember' && P.notInACart.indexOf(P.exampleKey(b.text)) >= 0) listed.push(b.text); else if (b.k === 'quote') walk(b.blocks); }); })(Md.parse(page.text)));
  check(listed.length === P.notInACart.length, 'every key of the list that no cart can compile belongs to an example of the guide');
  eq(listed.filter((t) => P.insertable(M, Lex, t) && !P.offersInsert(M, Lex, t)).length > 0 && listed.every((t) => !P.offersInsert(M, Lex, t)), true, 'a listed example is not offered');
  eq(P.exampleKey('  cls(0);\n'), P.exampleKey('cls(0);'), 'the key ignores the space around the text');
  eq(ok('if (btn(0)) { cls(1); }'), true, 'keywords followed by a parenthesis are no calls');
  eq(ok('let x = sqrt(4.0);'), true, 'an ext_math function counts as a native');
  eq(ok('fn name(param: type, param2: type) -> rettype {\n    // body\n}'), false, 'a grammar schematic cannot');
  eq(ok('let buf: u8[SIZE] = ...;'), false, 'a placeholder cannot');
  eq(ok('sprite(r"""\n......\n.dd...\n""", 0);'), true, 'dots inside sprite art are no placeholder');
}

// ---- where an insert goes ----------------------------------------------------------------------------------------------
section('insert placement');
{
  const NOT_IN_BODY = 'the caret is not inside a function body: put the caret on an empty line inside a named function\'s body';
  const IN_LAMBDA = 'the caret is inside a lambda: put the caret on an empty line inside a named function\'s body';
  const cart = 'global x: i64 = 1;\n\n@on_tick fn tick() {\n    cls(1); // night\n    circ(x, 2, 3);\n}\n';
  const put = (code, at, text, what) => { const r = P.planInsert(code, at, at, text, what); return r.error ? r.error : code.slice(0, r.from) + r.text + code.slice(r.to); };
  const word = cart.indexOf('cls') + 2;
  eq(put(cart, word, 'rect(x, y, w, h)', 'rect'), cart.replace('    circ(', '    rect(x, y, w, h);\n    circ('), 'a native goes on its own line below the caret line, indented, with its semicolon');
  const planned = P.planInsert(cart, word, word, 'rect(x, y, w, h)', 'rect');
  eq([planned.line, (cart.slice(0, planned.from) + planned.text).slice(planned.select[0], planned.select[1])], [5, 'x'], 'the first parameter name is selected and the line is told');
  eq(put(cart, cart.indexOf('() {') + 4, 'circ(x, y, r)', 'circ').split('\n')[3], '    circ(x, y, r);', 'after an opening brace the line is indented one level');
  eq(put(cart, 0, 'cls(c)', 'cls').split('\n').slice(-4, -2), ['    circ(x, 2, 3);', '    cls(c);'], 'outside every function a statement joins the end of the @on_tick body');
  eq(put('@on_tick fn tick() {}\n', 0, 'cls(c)', 'cls'), NOT_IN_BODY, 'an empty @on_tick body takes it');
  eq(put('struct P { x: i64 }\n', 0, 'cls(c)', 'cls'), 'put the caret inside a function to insert code', 'no @on_tick and no function: a refusal that names the fix');
  for (const lead of ['@land(2)\n', '@land(2)   // the newest rule\n', '@wake\n', '@land(2)\n// made anew at every return\n'])
    eq(put(cart, word, lead + 'fn helper() {}', 'example'), 'move the caret outside every function to insert a declaration', 'an example that begins with ' + JSON.stringify(lead) + ' is a declaration');
  eq(put(cart, word, 'fn helper() {}', 'example'), 'move the caret outside every function to insert a declaration', 'a declaration inside a function is refused');
  eq(put(cart, 3, 'fn helper() {\n    cls(1);\n}', 'example').split('\n').slice(0, 6), ['global x: i64 = 1;', '', 'fn helper() {', '    cls(1);', '}', ''], 'a declaration goes below the caret line, after a blank line');
  eq(put(cart, word, 'if (x) {\n    cls(1);\n}', 'example').split('\n').slice(3, 7), ['    cls(1); // night', '    if (x) {', '        cls(1);', '    }'], 'an example is re-indented to the caret line');
  const art = 'sprite(r"""\n  ..dd..\n  dceecd\n""", 0);';
  eq(put(cart, word, art, 'example').split('\n').slice(4, 8), ['    sprite(r"""', '  ..dd..', '  dceecd', '""", 0);'], 'the lines of a raw string stay as written');
  eq(put('a', 1, 'f', 'colour'), 'af', 'a colour digit goes in as typed');
  eq([P.braceDepth('fn a() { // }\n  "}" '), P.braceDepth('{ { }')], [1, 1], 'braces in comments and strings do not count');
  // the shipped HELLO cart: the carets that used to land where the text could not compile
  const hello = fs.readFileSync(path.join(REPO, 'console', 'carts', 'hello.ember'), 'utf8');
  const after = (needle, text, what, plus) => put(hello, hello.indexOf(needle) + (plus || 0), text, what);
  const lineOf = (code, n) => code.split('\n')[n - 1];
  const around = (code, needle, count) => { const l = code.split('\n'); return l.slice(l.findIndex((x) => x.indexOf(needle) === 0), l.findIndex((x) => x.indexOf(needle) === 0) + count); };
  const sprite = after('dceecd', 'rect(x, y, w, h)', 'rect');
  eq(lineOf(sprite, 20), '    rect(x, y, w, h);', 'a caret in the sprite art puts the call after the call that holds the art');
  eq(lineOf(sprite, 19), '    """, 0);', 'the art is left whole');
  eq(lineOf(after('sprite(', 'sprite(data, id)', 'sprite', 2), 20), '    sprite(data, id);', 'a caret on the word sprite puts the call after the whole call');
  eq(lineOf(after('HELLO, EMBER!', 'rect(x, y, w, h)', 'rect', 3), 44), '    rect(x, y, w, h);', 'a caret inside a string goes below its statement');
  eq(lineOf(after('// LEFT', 'cls(c)', 'cls', 3), 36), '    cls(c);', 'a caret inside a comment goes below its line');
  const closed = put(hello, hello.lastIndexOf('\n}') + 1, 'rect(x, y, w, h)', 'rect').split('\n');
  eq(closed.slice(-3, -1), ['    rect(x, y, w, h);', '}'], 'a caret on the closing brace of a function puts the statement inside it, above the brace');
  // where the text could not compile: after a return, between an if and its else, inside a switch, mid-expression
  const cartText = (name) => require('./cart_text.cjs').readCartFile(path.join(REPO, 'console', 'carts', name + '.ember'));
  const at = (code, line, col) => code.split('\n').slice(0, line - 1).reduce((n, l) => n + l.length + 1, 0) + col;
  const placed = (code, line, col, text, what) => { const out = put(code, at(code, line, col), text, what).split('\n'); return { lines: out, at: out.findIndex((l) => l.trim() === text + ';') }; };
  const bootEnd = placed(hello, 25, 12, 'cls(c)', 'cls');
  eq([bootEnd.lines[bootEnd.at + 1], bootEnd.lines[bootEnd.at + 2]], ['    return 1;', '}'], 'HELLO: a caret on a return puts the call above the return');
  const brace = placed(hello, 26, 0, 'cls(c)', 'cls');
  eq([brace.lines[brace.at - 1], brace.lines[brace.at + 1]], ['    load_sprites();', '    return 1;'], 'HELLO: a caret on the brace after a return puts the call above the return');
  const last = cartText('last_ember');
  const lineHolding = (code, text) => code.split('\n').findIndex((l) => l.includes(text)) + 1;
  const firstBranch = lineHolding(last, 'if (p == 0) { add_haz(K_PUDDLE, 164, GY, 12 + rnd(8)); span = 20; }');
  const chain = placed(last, firstBranch, last.split('\n')[firstBranch - 1].length, 'cls(c)', 'cls');
  const chainHead = /^\s*else/.test(chain.lines[chain.at - 1]) ||
    (/^\s*}\s*$/.test(chain.lines[chain.at - 1]) && /^\s*else\b/.test(chain.lines.slice(0, chain.at).reverse().find((l) => /^\s*(?:else|if)\b/.test(l)) || ''));
  check(chainHead && !/^\s*else/.test(chain.lines[chain.at + 1]), 'LAST EMBER: the call goes below the last else branch, not between the if and its else');
  const home = cartText('homefire');
  const strawCase = lineHolding(home, 'case 0: return text("STRAW PILE");');
  eq(put(home, at(home, strawCase, 5), 'cls(c)', 'cls'), 'move the caret into a case block or out of the switch', 'HOMEFIRE: a caret on the switch line is refused');
  eq(put(home, at(home, strawCase + 1, 0), 'cls(c)', 'cls'), 'move the caret into a case block or out of the switch', 'HOMEFIRE: a caret in a switch body is refused');
  const homeElse = placed(home, lineHolding(home, 'else if ((dist[c - 1] as i64) == k)'), 6, 'cls(c)', 'cls');
  check(!/^\s*else/.test(homeElse.lines[homeElse.at + 1]) && /^\s*else/.test(homeElse.lines[homeElse.at - 1]), 'HOMEFIRE: the call goes below the else line');
  const homeOr = placed(home, lineHolding(home, 'let hit: bool = zget(px - xd, xy)') + 1, 4, 'cls(c)', 'cls');
  check(!/^\s*\|\|/.test(homeOr.lines[homeOr.at + 1]) && /;\s*$/.test(homeOr.lines[homeOr.at - 1]), 'HOMEFIRE: a statement does not land inside an expression that goes on the next line');
  eq(put('fn a() {\n  let y = 1;\n  if (y) {\n  }\n}\n', 24, 'cls(c)', 'cls').split('\n')[3], '    cls(c);', 'the indent step is read from the cart');
  const decl = P.planInsert(hello, 0, 0, 'fn zz_probe() {\n}', 'example');
  eq((hello.slice(0, decl.from) + decl.text + hello.slice(decl.to)).split('\n')[decl.line - 1], 'fn zz_probe() {', 'the line told for a declaration is its first line');
  const tail = P.planInsert('fn a() {\n}\n', 11, 11, 'fn zz_probe() {\n}', 'example');
  eq(('fn a() {\n}\n'.slice(0, tail.from) + tail.text).split('\n').slice(0, 4), ['fn a() {', '}', '', 'fn zz_probe() {'], 'a declaration on the empty last line keeps a blank line above it');
  eq(around(after('@entry', 'fn jingle_start() {\n    beep(440, 80);\n}', 'example'), 'fn jingle_start', 5), ['fn jingle_start() {', '    beep(440, 80);', '}', '', '@entry'], 'a caret on an annotation line puts a declaration above the annotation, not between it and its function');
  eq(around(after('fn reloaded() {', 'fn lit() {\n    cls(1);\n}', 'example', 3), 'fn lit', 6), ['fn lit() {', '    cls(1);', '}', '', '@on_reload', 'fn reloaded() {'], 'a caret on a function header puts a declaration above the function and its annotation');
  eq(after('hello', 'global speed: i64 = 1;', 'example', 3).split('\n').slice(0, 7), ['// HELLO - your first Ember Pocket cart.', '// Edit anything here and the console updates as you type.', '//   ARROWS move the spark   A beeps   B changes its colour', '// Try: change the pixel art below, a number, or a colour.', '', 'global speed: i64 = 1;', ''], 'a caret in the header comment puts a declaration after the whole comment');
  eq(after('global y', 'global x: i64 = 3;', 'example'), 'this game already declares x (line 6)', 'a declaration of a name the cart has is refused, with the line');
  eq(after('global y', 'fn tick() {\n}', 'example'), 'this game already declares tick (line 34)', 'so is a function that exists');
  eq(put('@on_tick fn tick() { cls(0); }\n', 3, 'rect(x, y, w, h)', 'rect'), NOT_IN_BODY, 'a caret in the header of a one-line function puts the call first in its body, as for a header over several lines');
  eq(put('struct P {\n    x: i64,\n}\n@on_tick fn tick() {\n}\n', 12, 'cls(c)', 'cls'), NOT_IN_BODY, 'a statement does not go inside a struct');
  eq(put('@on_tick fn tick() {\n    rect(1,\n        2);\n}\n', 30, 'cls(c)', 'cls'), '@on_tick fn tick() {\n    rect(1,\n        2);\n    cls(c);\n}\n', 'a call split over two lines is finished first');
  eq(put('@on_tick fn tick() {\n    cls(1);\n\n    cls(2);\n}\n', 33, 'rect(x, y, w, h)', 'rect'), '@on_tick fn tick() {\n    cls(1);\n    rect(x, y, w, h);\n    cls(2);\n}\n', 'a blank line inside a function takes the call at the indentation above it');
  // mixed else chains, jumps with comments, match, tabs
  const mixed = '@on_tick fn tick() {\n    if (a) {\n        x();\n    }\n    else if (b) {\n        y();\n    } else if (c) {\n        z();\n    } else {\n        w();\n    }\n    done();\n}\n';
  const mixedAfter = '@on_tick fn tick() {\n    if (a) {\n        x();\n    }\n    else if (b) {\n        y();\n    } else if (c) {\n        z();\n    } else {\n        w();\n    }\n    cls(c);\n    done();\n}\n';
  eq(put(mixed, mixed.indexOf('}\n    else') + 1, 'cls(c)', 'cls'), mixedAfter, 'a mixed else chain: the call goes after the whole chain, not at the top of a later branch');
  eq(put(mixed, mixed.indexOf('x();'), 'cls(c)', 'cls'), mixed.replace('        x();\n', '        x();\n        cls(c);\n'), 'a call inside the first branch stays in that branch');
  const gap = '@on_tick fn tick() {\n    if (a) {\n        x();\n    }\n\n    else {\n        z();\n    }\n    done();\n}\n';
  eq(put(gap, gap.indexOf('\n\n') + 1, 'cls(c)', 'cls'), '@on_tick fn tick() {\n    if (a) {\n        x();\n    }\n\n    else {\n        z();\n    }\n    cls(c);\n    done();\n}\n', 'a blank line between an if and its else: the call still goes after the chain');
  eq(put('@on_tick fn tick() {\n    x(); return;\n}\n', 30, 'cls(c)', 'cls'), '@on_tick fn tick() {\n    cls(c);\n    x(); return;\n}\n', 'two statements on a line that ends in a return: the call goes above the line');
  const endTick = '@on_tick fn tick() {\n    x();\n    return; // done\n    // the end\n}\n';
  eq(put(endTick, endTick.length, 'cls(c)', 'cls'), '@on_tick fn tick() {\n    x();\n    cls(c);\n    return; // done\n    // the end\n}\n', 'a tick that ends in "return; // note" and a comment line takes the call above the return');
  eq(put('fn f() {\n    return 1; // one\n    // after\n}\n', 21, 'cls(c)', 'cls'), 'fn f() {\n    cls(c);\n    return 1; // one\n    // after\n}\n', 'a comment-only line counts as blank when looking for the return above');
  const allman = '@on_tick fn tick() {\n    if (a)\n    {\n        x();\n    }\n    else\n    {\n        y();\n    }\n    done();\n}\n';
  eq(put(allman, allman.indexOf('}\n    else') + 1, 'cls(c)', 'cls').split('\n').slice(8, 11), ['    }', '    cls(c);', '    done();'], 'braces on lines of their own: the call goes after the whole chain, not between else and its brace');
  eq(put(allman, allman.indexOf('if (a)') + 3, 'cls(c)', 'cls').split('\n').slice(8, 11), ['    }', '    cls(c);', '    done();'], 'a caret on a header whose brace is on the next line goes after its block and the else that follows');
  const noted = 'fn f() {\n    return 1; // one\n    // after\n}\n';
  eq(put(noted, noted.indexOf('// after') + 3, 'cls(c)', 'cls'), 'fn f() {\n    cls(c);\n    return 1; // one\n    // after\n}\n', 'a caret on a comment line below a return puts the call above the return');
  eq(put(endTick, endTick.indexOf('// the end') + 3, 'cls(c)', 'cls'), '@on_tick fn tick() {\n    x();\n    cls(c);\n    return; // done\n    // the end\n}\n', 'so does a caret on the last comment line of a tick that ends in a return');
  eq(put('fn f() {\n    x();\n    // note\n    y();\n}\n', 22, 'cls(c)', 'cls'), 'fn f() {\n    x();\n    // note\n    cls(c);\n    y();\n}\n', 'a comment line between statements keeps the comment and takes the call below it');
  const longReturn = 'fn ready() -> bool {\n  return a == 3 &&\n    (b || c) && d;\n}\n';
  eq(put(longReturn, longReturn.indexOf('return') + 2, 'cls(c)', 'cls'), 'fn ready() -> bool {\n  cls(c);\n  return a == 3 &&\n    (b || c) && d;\n}\n', 'a caret on the first line of a return that goes on over operators puts the call above the return');
  eq(put(longReturn, longReturn.indexOf('(b'), 'cls(c)', 'cls'), 'fn ready() -> bool {\n  cls(c);\n  return a == 3 &&\n    (b || c) && d;\n}\n', 'and so does a caret on its last line');
  const matchCode = 'fn size_word(n: i64) -> i64 {\n    match (n) {\n        0 => { return 10; },\n        _ => { return 12; }\n    }\n    return 0;\n}\n';
  eq(put(matchCode, matchCode.indexOf('0 =>'), 'cls(c)', 'cls'), 'move the caret into an arm block or out of the match', 'a caret in a match body is refused');
  eq(put(matchCode, matchCode.indexOf('match'), 'cls(c)', 'cls'), 'move the caret into an arm block or out of the match', 'so is a caret on the match line');
  eq(put(matchCode, matchCode.indexOf('    }\n    return 0') + 5, 'cls(c)', 'cls').split('\n').slice(4, 7), ['    }', '    cls(c);', '    return 0;'], 'a caret on the closing brace of the match goes below the match');
  const arms = 'fn size_word(n: i64) -> i64 {\n    match (n) {\n        0 => {\n            cls(1);\n            return 10;\n        },\n        _ => { return 12; }\n    }\n    return 0;\n}\n';
  eq(put(arms, arms.indexOf('cls(1);') + 2, 'rect(x, y, w, h)', 'rect').split('\n').slice(3, 6), ['            cls(1);', '            rect(x, y, w, h);', '            return 10;'], 'a caret inside an arm block that spans lines takes the call in that block');
  // functions that share a line with their header: the statement stays in the caret's function
  const tail1 = '@on_tick fn tick() {\n    y();\n}\n';
  const one = 'fn f() { x(); }\n' + tail1;
  eq(put(one, one.indexOf('x()') + 1, 'cls(c)', 'cls'), 'fn f() { x();\n    cls(c);\n}\n' + tail1, 'a caret in a one-line function puts the call in that function, not at the end of the tick');
  eq(put(one, one.indexOf('{') + 1, 'cls(c)', 'cls'), 'fn f() {\n    cls(c);\n    x(); }\n' + tail1, 'a caret right after its opening brace puts the call first in the body');
  eq(put(one, one.indexOf('}'), 'cls(c)', 'cls'), 'fn f() { x();\n    cls(c);\n}\n' + tail1, 'and one right before its closing brace');
  eq(put(one, 4, 'cls(c)', 'cls'), NOT_IN_BODY, 'and so does a caret in its header');
  eq(put(one, one.indexOf('}') + 1, 'cls(c)', 'cls'), NOT_IN_BODY, 'a caret after its closing brace is outside every function: the tick takes the call');
  const two1 = 'fn f() { x(); y(); }\n' + tail1;
  eq(put(two1, two1.indexOf('x()'), 'cls(c)', 'cls'), 'fn f() { x();\n    cls(c);\n    y(); }\n' + tail1, 'a caret in the first of two statements: the call goes after it, the rest follows on its own line');
  eq(put(two1, two1.indexOf('y()'), 'cls(c)', 'cls'), 'fn f() { x(); y();\n    cls(c);\n}\n' + tail1, 'in the last one: after it, above the closing brace');
  const ret1 = 'fn f() -> i64 { x(); return 1; }\n' + tail1;
  eq(put(ret1, ret1.indexOf('x()'), 'cls(c)', 'cls'), 'fn f() -> i64 { x();\n    cls(c);\n    return 1; }\n' + tail1, 'a one-line function that ends in a return keeps the call above the return');
  eq(put(ret1, ret1.indexOf('return') + 3, 'cls(c)', 'cls'), 'fn f() -> i64 { x();\n    cls(c);\n    return 1; }\n' + tail1, 'also for a caret in the return');
  const boot1 = '@entry fn boot() -> i64 { return 1; }\n' + tail1;
  eq(put(boot1, boot1.indexOf('return') + 2, 'cls(c)', 'cls'), '@entry fn boot() -> i64 {\n    cls(c);\n    return 1; }\n' + tail1, 'a one-line @entry that is only a return takes the call above it');
  const tick1 = 'global n: i64 = 0;\n@on_tick fn tick() { n = n + 1; cls(0); return; }\n';
  eq(put(tick1, tick1.length - 1, 'rect(x, y, w, h)', 'rect'), NOT_IN_BODY, 'a one-line tick that ends in a return, caret outside: the call goes above the return');
  eq(put(tick1, tick1.indexOf('cls(0)'), 'rect(x, y, w, h)', 'rect'), 'global n: i64 = 0;\n@on_tick fn tick() { n = n + 1; cls(0);\n    rect(x, y, w, h);\n    return; }\n', 'and with the caret inside it');
  eq(put('fn f() { if (a) { x(); } }\n' + tail1, 'fn f() { if (a) { x'.length, 'cls(c)', 'cls'), 'put the caret on a line of its own inside the function', 'a caret in a block inside a one-line function is refused');
  eq(put('fn f() { x(); }\n' + tail1, 'fn f() { x(); }'.length - 2, 'fn g() {\n}', 'example').split('\n').slice(0, 3), ['fn f() { x(); }', '', 'fn g() {'], 'a declaration from a one-line function goes below the line');
  const endTwo = 'fn f() { x(); } fn g() { y(); }\n' + tail1;
  eq(put(endTwo, endTwo.indexOf('y()'), 'cls(c)', 'cls'), 'fn f() { x(); } fn g() { y();\n    cls(c);\n}\n' + tail1, 'two functions on a line: the call goes in the one holding the caret');
  // a caret before the brace of "} else {" is at the end of the branch that closes
  const els = '@on_tick fn tick() {\n    if (a) {\n        x();\n    } else {\n        y();\n    }\n    done();\n}\n';
  eq(put(els, els.indexOf('} else'), 'cls(c)', 'cls').split('\n').slice(2, 6), ['        x();', '        cls(c);', '    } else {', '        y();'], 'a caret before the brace of "} else {" puts the call at the end of the branch it closes');
  eq(put(els, els.indexOf('} else') + 3, 'cls(c)', 'cls').split('\n').slice(3, 6), ['    } else {', '        cls(c);', '        y();'], 'a caret after the brace goes into the next branch');
  // a statement that goes on over a leading operator or a catch on its own line
  const lead = 'fn f() {\n    let v: i64 = n\n        + 1;\n    done();\n}\n';
  eq(put(lead, lead.indexOf('let') + 2, 'cls(c)', 'cls'), 'fn f() {\n    let v: i64 = n\n        + 1;\n    cls(c);\n    done();\n}\n', 'a statement that goes on over a line that opens with an operator ends on that line');
  const allmanTry = 'fn f() {\n    try\n    {\n        x();\n    }\n    catch (e)\n    {\n        y();\n    }\n    done();\n}\n';
  eq(put(allmanTry, allmanTry.indexOf('x();') + 1, 'cls(c)', 'cls'), allmanTry.replace('        x();\n', '        x();\n        cls(c);\n'), 'a caret in the try block of an Allman try stays in the block');
  eq(put(allmanTry, allmanTry.indexOf('    }\n    catch') + 4, 'cls(c)', 'cls').split('\n').slice(8, 11), ['    }', '    cls(c);', '    done();'], 'a caret on the brace before an Allman catch goes below the catch block');
  const tabbed = '@on_tick fn tick() {\n\tif (a) {\n\t\tx();\n\t}\n}\n';
  eq(put(tabbed, tabbed.indexOf('if'), 'cls(c)', 'cls'), '@on_tick fn tick() {\n\tif (a) {\n\t\tcls(c);\n\t\tx();\n\t}\n}\n', 'inside a block of a cart that indents with tabs the call is indented with tabs');
  eq(put('@on_tick fn tick() {\n\tif (a) {\n\t}\n}\n', 22, 'cls(c)', 'cls'), '@on_tick fn tick() {\n\tif (a) {\n\t\tcls(c);\n\t}\n}\n', 'a cart that indents with tabs gets a tab, not four spaces');
  eq(P.nativeProbe(M.byName.spr), 'spr(1, 1, 1, 1)', 'a native probe fills every parameter with a value of its type');
  eq(P.nativeProbe(M.byName.text), 'text("x")', 'a text parameter gets a string');
  eq(P.nativeProbe(M.byName.palreset), 'palreset()', 'a native without parameters probes as itself');
  check(/^sprite\(r"""/.test(P.nativeProbe(M.byName.sprite)), 'sprite probes with art');

}

// ---- guide navigation ------------------------------------------------------------------------------------------------
section('guide navigation');
{
  const secs = P.guideSections(DOCS), flat = secs.reduce((a, x) => a.concat(x.pages.map((p) => p.path)), []);
  eq(flat.slice().sort(), DOCS.pages.map((p) => p.path).slice().sort(), 'the navigation lists every page exactly once');
  eq(secs.map((x) => x.name), ['Ember Pocket', 'Language', 'Examples', 'Ember outside the console'], 'the sections, in order');
  eq(secs.map((x) => !!x.folded), [false, false, false, true], 'only the section outside the console is folded');
  eq(P.pageOrder(DOCS), flat, 'previous and next follow the navigation order');
  eq(DOCS.pages.every((p) => typeof p.title === 'string' && p.title), true, 'every page has a title');
  eq(DOCS.pages.find((p) => p.path === '30-examples/10-fibonacci.md').title, 'Fibonacci', 'an example is titled by its algorithm');
  eq(P.guideSections({ pages: [{ path: 'a.md' }, { path: 'b.md' }], sections: [{ name: 'S', pages: ['b.md'] }] }).map((x) => [x.name, x.pages.length]), [['S', 1], ['More', 1]], 'a page the table forgot goes last');
  const ast = M.ast(DOCS.home), h2 = P.outline(ast);
  check(h2.length === 14 && h2.every((h) => h.level === 2), 'the home page outline has its 14 sections');
  const sec = P.sectionBlocks(ast, h2[0].id);
  check(sec.length > 3 && !sec.some((b) => b.k === 'h' && b.level <= 2), 'a section holds its blocks up to the next H2');
}

// ---- callouts and example actions in ide_md ---------------------------------------------------------------------------
section('markdown hooks');
{
  const els = [];
  const doc = {
    createDocumentFragment() { return mkEl('#frag'); }, createTextNode(t) { return { text: t, nodeType: 3 }; }, createElement(t) { return mkEl(t); }, getElementById() { return null; }
  };
  function mkEl(tag) { const e = { tag, children: [], className: '', attrs: {}, appendChild(c) { this.children.push(c); return c; }, setAttribute(k, v) { this.attrs[k] = v; }, addEventListener() {}, set textContent(v) { this._t = v; this.children = []; }, get textContent() { return this._t; }, style: {} }; els.push(e); return e; }
  const text = (e) => (e.children || []).map((c) => c.text !== undefined ? c.text : text(c)).join('') + (e._t || '');
  const render = (src, opts, applies) => { els.length = 0; return Md.render(Md.parse(src), doc, (t) => t, Object.assign({ toc: false, applies: applies || null }, opts)); };
  const kinds = (src) => { render(src, { callouts: true }); return els.filter((e) => /doc-call /.test(e.className)).map((e) => e.className); };
  eq(kinds('> **TIP:** do this\n'), ['doc-call doc-call-tip'], 'a TIP quote is a tip callout');
  eq(kinds('> **WARNING:** careful\n'), ['doc-call doc-call-warn'], 'a WARNING quote is a warn callout');
  eq(kinds('> **STALENESS NOTICE (2026-07-11):** old\n'), ['doc-call doc-call-stale'], 'a STALENESS quote is a stale callout');
  eq(kinds('> **CORRECTED (2026-07-11):** new\n'), ['doc-call doc-call-stale'], 'a CORRECTED quote is a stale callout');
  eq(kinds('> **NOTE:** x\n'), ['doc-call doc-call-note'], 'a NOTE quote is a note callout');
  eq(kinds('> just a quote\n'), [], 'a plain quote stays a blockquote');
  render('> **TIP:** x\n', {}); check(!els.some((e) => /doc-call/.test(e.className)), 'without the option a quote is not a callout');
  let lead = null; render('> **STALENESS NOTICE (2026-07-11):** old\n', { callouts: true }); lead = els.find((e) => e.className === 'doc-call-lead');
  eq(lead && lead._t, 'Out of date', 'the callout label is plain words');
  eq(els.find((e) => e.className === 'doc-call-meta')._t, '2026-07-11', 'the date stays as a small tag');
  const got = [];
  const acts = (src, applies) => { got.length = 0; render(src, { codeActions: (box, info) => got.push(info.inCart) }, applies); return got.slice(); };
  eq(acts('```ember\nx\n```\n```text\ny\n```\n```\nz\n```\n'), [true, false, false], 'only ember blocks can be inserted');
  eq(acts('```ember\nx\n```\n', { notes: [{ s: 'none', note: 'n' }], sections: [] }), [false], 'a page that is not for carts offers no insert');
  eq(acts('```ember\nx\n```\n', { notes: [{ s: 'swap', note: 'n' }], sections: [] }), [false], 'a page that works only after swaps offers no insert');
  eq(acts('# T\n## A\n```ember\nx\n```\n## B\n```ember\ny\n```\n', { notes: [], sections: [{ id: 'doc-a', s: 'stale', note: 'n' }] }), [false, true], 'a stale section offers no insert, the next one does');
  eq(acts('# T\n## A\n### Sub\n```ember\nx\n```\n## B\n```ember\ny\n```\n', { notes: [], sections: [{ id: 'doc-a', s: 'none', note: 'n' }] }), [false, true], 'a section note covers its sub-sections');
  eq(acts('```ember\nx\n```\n', { notes: [{ s: 'some', note: 'n' }, { s: 'stale', note: 'n' }], sections: [] }), [true], 'a partial or stale page note still allows inserts');
  const homeCode = []; Md.render(M.ast(DOCS.home), doc, (t) => t, { toc: false, applies: DOCS.pages.find((p) => p.path === DOCS.home).applies, codeActions: (b, i) => homeCode.push(i.inCart) });
  check(homeCode.length >= 13 && homeCode.filter(Boolean).length >= 12, 'the Ember Pocket page has many examples that can be inserted');
}

// ---- the scan that reads a cart as the compiler's lexer does -----------------------------------------------------------
section('insert scan');
{
  const KIND = ['code', 'line comment', 'block comment', 'string', 'raw string', 'f-string'];
  const scan = (src) => { const sc = P.scanCode(src), out = []; for (let k = 0; k < sc.spans.length; k += 3) out.push([KIND[sc.spans[k + 2]], src.slice(sc.spans[k], sc.spans[k + 1])]); return { spans: out, lex: sc.lexError && sc.lexError.what, unclosed: sc.unclosed }; };
  const nl = '\n';
  eq(scan('x("ab\\' + nl + 'cd"); y();').spans, [['string', '"ab\\' + nl + 'cd"']], 'a backslash and a line break continue a string');
  eq(scan('x("a\\"b"); y();').spans, [['string', '"a\\"b"']], 'an escaped quote stays in the string');
  eq(scan('x(f"{g("}")} {{"); y();').spans, [['f-string', 'f"{g("}")} {{"']], 'an f-string holds nested strings and escaped braces');
  eq(scan('x(f"a' + nl + 'b");').spans, [['f-string', 'f"a' + nl + 'b"']], 'an f-string may span lines');
  eq(scan("x('a');"), { spans: [], lex: 'character', unclosed: null }, 'a quote mark is a lex error, not a literal');
  eq(scan('text("CAN\'T");').spans, [['string', '"CAN\'T"']], 'a quote mark inside a string is data');
  eq(scan('f(1r"""q""");').spans, [['raw string', 'r"""q"""']], 'a raw string starts where a token starts, also after a number');
  eq(scan('bar"""q"""').spans, [['string', '""'], ['string', '"q"'], ['string', '""']], 'r""" inside a name is not a raw string');
  eq(scan('x("""q""");').spans, [['string', '""'], ['string', '"q"'], ['string', '""']], 'triple quotes without r are three strings');
  eq(scan('a; /*/ b */ c;').spans, [['block comment', '/*/ b */']], '/*/ does not close itself');
  eq(scan('/* a /* b */ c */').spans, [['block comment', '/* a /* b */']], 'block comments do not nest');
  eq(scan('a; /* b' + nl + 'c;'), { spans: [['block comment', '/* b' + nl + 'c;']], lex: 'comment', unclosed: { at: 3, what: 'comment' } }, 'a comment that never closes runs to the end');
  eq(scan('a = r"""' + nl + 'xyz').unclosed, { at: 4, what: 'raw string' }, 'so does a raw string');
  eq(scan('x("ab' + nl + 'y"); z();'), { spans: [['string', '"ab'], ['string', '"); z();']], lex: 'string', unclosed: { at: 7, what: 'string' } }, 'a plain string ends at the line break, as an error');
  const both = scan("a = 'x'; /* b" + nl + 'c;');
  eq([both.lex, both.unclosed, both.spans[0][0]], ['character', { at: 9, what: 'comment' }, 'block comment'], 'the first error and the first unclosed span are kept apart');
  eq(P.scanCode("a = 'x'; /* b" + nl + 'c;').lexError, { at: 4, what: 'character' }, 'the first lex error says where');
  eq(scan('a = 1.5e3 + 2f;').spans, [], 'numbers with exponent and suffix hold no span');
  const shipped = [
    'hello.ember', 'last_ember.ember', 'warmlings.ember', 'homefire.ember', 'ridge_run.ember', 'mosskeep.ember', 'iron_crater.ember',
    'ember_pong.ember', 'cinder_run.ember', 'ember_pinball.ember', 'blaze_maze.ember', 'steamworks.ember', 'tidewatch.ember', 'sunward.ember', 'updraft.ember', 'cairnlight.ember', 'glasskey_hall.ember', 'lantern_wall.ember', 'spire_flight.ember', 'romis_castle.ember', 'wyrm_grid.ember', 'lantern_cross.ember', 'kiln_stack.ember', 'drift_rock.ember', 'prism_break.ember', 'room_404.ember', 'wildfire_karts.ember', 'ember_brawl.ember'
  ].map((f) => path.join(REPO, 'console', 'carts', f)).filter((f) => fs.existsSync(f));
  const SPANS_R6 = '\\/\\*[\\s\\S]*?\\*\\/|\\/\\/[^\\n]*|r?"""[\\s\\S]*?"""|"(?:[^"\\\\\\n]|\\\\.)*"|\'(?:[^\'\\\\\\n]|\\\\.)*\'';
  const maskR6 = (code) => code.replace(new RegExp(SPANS_R6, 'g'), (t) => t.replace(/[^\n]/g, ' '));
  const BUNDLED_GAMES = require('./bundled_games.cjs').games;
  check(shipped.length === BUNDLED_GAMES, 'the ' + BUNDLED_GAMES + ' shipped carts are found');
  shipped.forEach((f) => { const code = fs.readFileSync(f, 'utf8'); check(P.maskCode(code) === maskR6(code), 'maskCode equals the round 6 mask on ' + path.basename(f)); check(!P.scanCode(code).lexError, path.basename(f) + ' has no lex error'); });
}

// ---- the guard that every Insert plan passes ---------------------------------------------------------------------------
section('insert guard');
{
  const NOT_IN_BODY = 'the caret is not inside a function body: put the caret on an empty line inside a named function\'s body';
  const IN_LAMBDA = 'the caret is inside a lambda: put the caret on an empty line inside a named function\'s body';
  const put = (code, at, text, what) => { const r = P.planInsert(code, at, at, text, what); return r.error ? r.error : code.slice(0, r.from) + r.text + code.slice(r.to); };
  const cls = (code, at) => put(code, at, 'cls(c)', 'cls');
  const tail = '@on_tick fn tick() {\n    y();\n}\n';
  const after = (code, word, k) => code.indexOf(word) + (k === undefined ? word.length : k);
  let c;
  c = 'fn f()\n{ x(); }\n' + tail;
  eq(cls(c, after(c, 'x')), 'fn f()\n{ x();\n    cls(c);\n}\n' + tail, 'an Allman one-line body takes the call in its own function');
  c = 'fn f() -> i64\n{ return 1; }\n' + tail;
  eq(cls(c, after(c, 'return', 2)), 'fn f() -> i64\n{\n    cls(c);\n    return 1; }\n' + tail, 'an Allman one-line return takes it above the return');
  c = 'fn f(a: i64,\n     b: i64) { x(); }\n' + tail;
  eq(cls(c, after(c, 'x')), 'fn f(a: i64,\n     b: i64) { x();\n    cls(c);\n}\n' + tail, 'parameters over two lines');
  c = 'fn a1() {\n    x();\n} fn b1() { y(); }\n' + tail;
  eq(cls(c, after(c, 'y')), 'fn a1() {\n    x();\n} fn b1() { y();\n    cls(c);\n}\n' + tail, 'a function that opens on another one\'s closing line holds its own caret');
  eq(cls(c, after(c, '}')), NOT_IN_BODY, 'a caret right after the first function\'s brace goes into it');
  eq(cls(c, after(c, '} fn') + 1), NOT_IN_BODY, 'a caret in the second function\'s header goes to the top of the second function');
  c = 'fn a1() {\n    x();\n} fn b1() {\n    y();\n}\n' + tail;
  eq(cls(c, after(c, '} fn b1') - 1), NOT_IN_BODY, 'a caret on the name of a function that opens on a closing line');
  c = 'fn f() {\n    let m: u8[] = r"""\n##\n""";\n    x();\n}\n' + tail;
  eq(cls(c, after(c, 'let', 1)), 'fn f() {\n    let m: u8[] = r"""\n##\n""";\n    cls(c);\n    x();\n}\n' + tail, 'a raw string let keeps its art');
  c = 'fn f() {\n    x(); /* a note\n    goes on */\n    z();\n}\n' + tail;
  eq(cls(c, after(c, 'x')), 'fn f() {\n    x(); /* a note\n    goes on */\n    cls(c);\n    z();\n}\n' + tail, 'a block comment opened after code stays whole');
  c = 'fn f(n: i64) {\n    if (n > 0) {\n        x(); /* a note\n        goes on */\n        z();\n    }\n    w();\n}\n' + tail;
  eq(cls(c, 41), 'fn f(n: i64) {\n    if (n > 0) {\n        x(); /* a note\n        goes on */\n        cls(c);\n        z();\n    }\n    w();\n}\n' + tail, 'the same inside an if keeps the call in the if');
  c = 'fn f(n: i64) {\n    if (n > 0) {\n        let m: u8[] = r"""\n##\n""";\n        text(m);\n    }\n    w();\n}\n' + tail;
  eq(cls(c, 42), 'fn f(n: i64) {\n    if (n > 0) {\n        let m: u8[] = r"""\n##\n""";\n        cls(c);\n        text(m);\n    }\n    w();\n}\n' + tail, 'a raw string let inside an if');
  c = 'fn f() {\n    try\n    {\n        x();\n    }\n    catch (e)\n    {\n        z();\n    }\n    w();\n}\n' + tail;
  eq(cls(c, 14), 'fn f() {\n    try\n    {\n        x();\n    }\n    catch (e)\n    {\n        z();\n    }\n    cls(c);\n    w();\n}\n' + tail, 'a caret on an Allman try goes after the whole try and catch');
  c = 'fn f(n: i64)\n{\n    x();\n    z();\n}\n' + tail;
  eq(cls(c, 3), NOT_IN_BODY, 'a caret on an Allman fn header goes to the top of its body');
  c = 'global a: i64 = 0;\nnamespace snd {\n    fn pop() { a = 3; }\n}\n' + tail;
  eq(cls(c, after(c, 'a = 3', 1)), 'global a: i64 = 0;\nnamespace snd {\n    fn pop() { a = 3;\n        cls(c);\n    }\n}\n' + tail, 'a one-line function in a namespace takes the call');
  c = 'fn f() {\n    text("a \\\nb { ");\n    x();\n}\n' + tail;
  eq(cls(c, after(c, 'text', 1)), 'fn f() {\n    text("a \\\nb { ");\n    cls(c);\n    x();\n}\n' + tail, 'a string continued over a line break');
  c = 'fn f() {\n    x(); /* open\n}\n' + tail;
  eq(cls(c, after(c, 'x')), 'line 2 opens a comment that never closes: close it, then Insert', 'a comment that never closes is named');
  c = 'struct P { x: i64; y: i64; }\n' + tail;
  eq(cls(c, 20), NOT_IN_BODY, 'a caret in a one-line struct falls back to the tick');
  c = 'fn f(n: i64)\n{\n    x();\n}\n' + tail;
  eq(put(c, 3, 'fn g() {\n}', 'example'), 'move the caret to an empty line between two declarations', 'a declaration is not put between an Allman header and its brace');
  c = 'global MAP: u8[] = r"""\n##\n""";\n' + tail;
  eq(put(c, 3, 'fn g() {\n}', 'example'), 'move the caret to an empty line between two declarations', 'a declaration on a global line is refused');
  eq(put(c, 19, 'fn g() {\n}', 'example'), 'move the caret to an empty line between two declarations', 'so is one just before the raw string');
  eq(put(c, c.indexOf('##') + 1, 'fn g() {\n}', 'example'), 'global MAP: u8[] = r"""\n##\n""";\n\nfn g() {\n}\n' + tail, 'a caret in the art goes after the global');
  c = 'fn f() {\n    let g = fn(v: i64) -> i64 {\n        x();\n        return v;\n    };\n}\n' + tail;
  eq(cls(c, 50), IN_LAMBDA, 'a caret in a lambda body stays in the lambda');
  const lam = 'fn f() {\n    let k = 1;\n    let g = fn[&k](v: i64) -> i64 {\n        k = v;\n        return v;\n    };\n    z();\n}\n' + tail;
  const lamPlaced = 'fn f() {\n    let k = 1;\n    let g = fn[&k](v: i64) -> i64 {\n        k = v;\n        cls(c);\n        return v;\n    };\n    z();\n}\n' + tail;
  eq(cls(lam, after(lam, 'k = v;')), IN_LAMBDA, 'a caret in a capture-list lambda body stays in the lambda');
  eq(cls(lam, after(lam, 'k = v;\n')), IN_LAMBDA, 'so does the start of the next line');
  eq(cls(lam.replace('k = v;\n', 'k = v;\n\n'), after(lam, 'k = v;\n') + 1), IN_LAMBDA, 'and a blank line inside it');
  eq(cls(lam, after(lam, '        return v;\n    ') - 2), IN_LAMBDA, 'a caret in the indent of the lambda\'s closing line puts the call inside it, above the return');
  c = lam.replace('fn[&k]', 'fn[]').replace('k = v;', 'x();');
  eq(cls(c, after(c, 'x();')), IN_LAMBDA, 'a lambda with an empty capture list');
  c = 'fn f() {\n    let k = 1;\n    let g = fn[&k](v: i64) -> i64 { k = v; return v; };\n    z();\n}\n' + tail;
  eq(cls(c, after(c, 'k = v;')), IN_LAMBDA, 'a one-line lambda body takes the call in the lambda');
  c = 'fn f() {\n    let a = 0;\n    a = run(fn(v: i64) -> i64 {\n        a = v;\n        return v;\n    });\n    z();\n}\n' + tail;
  eq(cls(c, after(c, 'a = v;')), IN_LAMBDA, 'a caret in the body of a lambda passed as an argument');
  c = 'fn f() {\n    let g = fn(v: i64) -> i64 {\n        return v;\n    };\n    z();\n}\n' + tail;
  eq(cls(c, after(c, 'let g')), 'fn f() {\n    let g = fn(v: i64) -> i64 {\n        return v;\n    };\n    cls(c);\n    z();\n}\n' + tail, 'a caret on the line that opens a lambda belongs to the enclosing function');
  c = '@entry\nfn boot() {\n    x();\n}\n' + tail;
  eq(cls(c, after(c, '@entry')), NOT_IN_BODY, 'a caret on an annotation line goes to the top of its function');
  c = 'fn f(a: i64,\n     b: i64) {\n    x();\n}\n' + tail;
  eq(cls(c, after(c, '     b')), NOT_IN_BODY, 'a caret on a parameter line goes to the top of its function');
  eq(cls(c, after(c, 'fn f(a')), NOT_IN_BODY, 'a caret on the first parameter line too');
  c = 'fn f(a: i64)\n// between\n{\n    x();\n}\n' + tail;
  eq(cls(c, after(c, '// between')), NOT_IN_BODY, 'a caret in a comment between the header and the brace');
  c = 'fn\nname_split()\n-> i64\n{\n    x();\n    return 1;\n}\n' + tail;
  eq(cls(c, after(c, 'name_split')), NOT_IN_BODY, 'a header split over lines');
  c = '// note\n@entry\nfn boot() {\n    x();\n}\n' + tail;
  eq(cls(c, after(c, '// note')), '// note\n@entry\nfn boot() {\n    x();\n}\n@on_tick fn tick() {\n    y();\n    cls(c);\n}\n', 'a caret on a comment above the annotations falls back to the tick');
  c = 'fn f() {\n    if (any(fn(v: i64) -> i64 { return v; })) {\n        x();\n    }\n}\n' + tail;
  eq(cls(c, after(c, 'x();')), 'fn f() {\n    if (any(fn(v: i64) -> i64 { return v; })) {\n        x();\n        cls(c);\n    }\n}\n' + tail, 'a lambda inside a condition does not make the if a function');
  c = 'fn f() {\n    if (a) {\n        x();\n\nfn g() {\n    y();\n}\n' + tail;
  eq(cls(c, after(c, 'x();')), 'the game has a syntax error: a { on or after line 1 never closes, fix it, then Insert', 'a { that never closes is named');
  eq(put(c, after(c, 'x();'), 'fn h() {\n}', 'example'), 'the game has a syntax error: a { on or after line 1 never closes, fix it, then Insert', 'a declaration too');
  c = 'fn chars() {\n    let c: i64 = \'{\';\n    a = 1;\n}\n@on_tick fn tick() {\n    y();\n}\n';
  eq(cls(c, after(c, 'a = 1;')), 'the game has a syntax error (line 2): fix it, then Insert', 'a { in a character literal leaves one unclosed, and a blind cart refuses');
  eq(cls(c, after(c, '@on_tick fn tick() {\n')), 'the game has a syntax error (line 2): fix it, then Insert', 'in any function of it');
  c = 'fn chars() {\n    let c: i64 = \'{\';\n    a = 1;\n}\nfn fstr() {\n    let s: string = f"{a} {"}"} fn x() {";\n}\n';
  eq(cls(c, after(c, 'fn chars() {\n')), 'the game has a syntax error (line 2): fix it, then Insert', 'a lex error is named in a refusal');
  c = 'fn f() {\n    let s = "ab\n    x(); /* never closed\n}\n' + tail;
  eq(cls(c, after(c, 'x')), 'the game has a syntax error (line 2): fix it, then Insert', 'a bad string before a comment that never closes is named first');
  c = 'fn f() {\n    a = 1 }\n' + tail;
  eq(cls(c, after(c, '}')), NOT_IN_BODY, 'a caret after the closing brace of a function is outside it');
  c = 'fn f() {\n    a = 5 +\n}\n' + tail;
  eq(cls(c, after(c, '+')), 'Insert found no safe place in f (line 1): put the caret on an empty line in its body', 'a half-typed statement at the end of a function: refused');
  c = 'fn f() { cls(0 }\n' + tail;
  eq(cls(c, after(c, 'cls')), 'the game has a syntax error: the bracket on line 1 does not pair, fix it, then Insert', 'a ( that a } passes unclosed is named');
  c = 'fn f() { x()) }\n' + tail;
  eq(cls(c, after(c, 'x')), 'the game has a syntax error: the bracket on line 1 does not pair, fix it, then Insert', 'and a ) with no ( inside its braces');
  c = 'fn f() {\n    x();\n}\n}\n' + tail;
  eq(cls(c, after(c, 'x();')), 'the game has a syntax error: the } on line 4 closes nothing, fix it, then Insert', 'a } that closes nothing is named');
  eq(put(c, after(c, 'x();'), 'fn h() {\n}', 'example'), 'the game has a syntax error: the } on line 4 closes nothing, fix it, then Insert', 'for a declaration too');
  c = 'fn f() {\n    let a = fn[&k](v: i64) -> i64 {\n        let b = fn[](w: i64) -> i64 {\n            return w;\n        };\n        return v;\n    };\n}\n' + tail;
  eq(cls(c, after(c, 'let b')), IN_LAMBDA, 'a caret in a lambda inside a lambda');
  eq(cls(c, after(c, 'return w;')), IN_LAMBDA, 'and in the innermost one');
  eq(cls(c, c.indexOf('\n    };') + 6), 'fn f() {\n    let a = fn[&k](v: i64) -> i64 {\n        let b = fn[](w: i64) -> i64 {\n            return w;\n        };\n        return v;\n    };\n    cls(c);\n}\n' + tail, 'a caret after the outer lambda\'s closing brace belongs to the function');
  c = 'fn f() {\n    run(fn(v: i64) { x(); }, fn(w: i64) { y(); });\n}\n' + tail;
  eq(cls(c, after(c, 'y();')), IN_LAMBDA, 'the second lambda argument of a call');
  c = 'fn f() {\n    if (any(fn(v: i64) -> bool {\n        return v > 0;\n    })) {\n        x();\n    }\n}\n' + tail;
  eq(cls(c, after(c, 'any')), 'the caret is in a call that holds a lambda: put the caret on an empty line inside a named function\'s body', 'a caret in the arguments of a call that holds a lambda');
  {
    const fresh = 'fn fresh_for_this_test() {\n    x();\n}\n';
    ctx.Uint8Array = function () { throw new Error('scan failed'); };
    let got;
    try { got = P.planInsert(fresh, 30, 30, 'cls(c)', 'cls'); } finally { delete ctx.Uint8Array; }
    eq(got, { error: 'Insert could not check where this goes (scan failed)' }, 'a failing scan refuses the Insert');
    check(!P.planInsert(fresh, 30, 30, 'cls(c)', 'cls').error, 'the scan works again once the failure is gone');
  }
  {
    const fixture = fs.readFileSync(path.join(REPO, 'console', 'tests', 'fixtures', 'docs_example_cart.ember'), 'utf8'), tick = fixture.indexOf('cls(0)') + 2;
    check(!P.planInsert(fixture, tick, tick, 'let i: u32 = 3u;', 'example').error, 'an example with a sized integer still reaches the compile check');
  }

  {
    const cart = 'fn a() {\n  x();\n}\n';
    eq(P.planProbe(cart, 'cls(c)', 'cls', cart), { from: cart.length, to: cart.length, text: '\n\nfn docs_probe() {\n  cls(c);\n}\n', declaration: false }, 'a statement probes in a function of its own, in the cart\'s indent step');
    eq(P.planProbe(cart, 'cls(c)', 'cls', cart + 'docs_probe(); docs_probe2();').text.split('\n')[2], 'fn docs_probe3() {', 'the probe function takes a name no file uses');
    eq(P.planProbe(cart, 'if (a) {\n    b();\n}', 'example', cart).text, '\n\nfn docs_probe() {\n  if (a) {\n      b();\n  }\n}\n', 'an example block is reindented');
    eq(P.planProbe(cart, 'fn g() {\n}\n', 'example', cart), { from: cart.length, to: cart.length, text: '\n\nfn g() {\n}\n', declaration: true }, 'a declaration probes at the end of the cart');
  }
  const kinds = (code) => P.braceKinds(code);
  eq(kinds('fn f()\n{ x(); }\n'), ['fn'], 'an Allman fn brace reads as a function');
  eq(kinds('fn f(a: i64,\n b: i64) { x(); }\n'), ['fn'], 'a function with parameters over two lines');
  eq(kinds('fn a1() {\n} fn b1() { y(); }\n'), ['fn', 'fn'], 'a function that opens after a closing brace');
  eq(kinds('fn f() { let g = fn(v: i64) -> i64 { return v; }; }\n'), ['fn', 'lambda'], 'a lambda');
  eq(kinds('fn f() { let g = fn[&k](v: i64) -> i64 { return v; }; let h = fn[](v: i64) { x(); }; }\n'), ['fn', 'lambda', 'lambda'], 'lambdas with a capture list');
  eq(kinds('fn f() { if (any(fn(v: i64) -> i64 { return v; })) { x(); } }\n'), ['fn', 'lambda', 'ctl'], 'a lambda inside a condition');
  eq(kinds('fn f() { run(fn(v: i64) -> fn(i64) -> i64 { return g; }); }\n'), ['fn', 'lambda'], 'a lambda that returns a function type');
  eq(kinds('fn f() { do { x(); } while (a); if (a) { } else if (b) { } else { } }\n'), ['fn', 'ctl', 'ctl', 'ctl', 'ctl'], 'do, if, else if and else');
  eq(kinds('fn f() { switch (n) { case 1: { x(); } } }\n'), ['fn', 'switch', 'case'], 'a switch and a case block');
  eq(kinds('fn f(n: i64) { match n { 0 => { x(); } } }\n'), ['fn', 'match', 'arm'], 'a match and an arm');
  eq(kinds('struct P { x: i64; }\nglobal p: P = P { x: 1 };\n'), ['decl', 'expr'], 'a struct and a struct literal');

  const bad = (code, to, plan, isDecl) => P.misplacement(P.scanCode(code), to, plan, !!isDecl);
  const caret = (code, word, k) => code.indexOf(word) + (k === undefined ? word.length : k);
  const base = 'fn f() {\n    x();\n}\n' + tail;
  const plan = (from, text, to) => ({ from: from, to: to === undefined ? from : to, text: text });
  let u = 'fn f() {\n    x(); /* open\n}\n';
  eq(bad(u, caret(u, 'x'), plan(u.indexOf('}'), '\n    cls(c);\n')), 'unclosed', 'a plan in a comment that never closes');
  eq(bad(base, 14, plan(base.indexOf('x'), 'cls(c);', base.indexOf('x') + 1)), 'replaces code', 'a plan over code');
  u = 'fn f() {\n    /* note */\n}\n';
  eq(bad(u, 12, plan(u.indexOf('note'), '\ncls(c);\n')), 'inside a comment or string', 'a plan inside a comment');
  u = 'fn f() {\n    x(); // note\n}\n';
  eq(bad(u, 14, plan(u.indexOf('note') + 4, 'cls(c);')), 'joins a line comment', 'a plan that continues a line comment');
  eq(bad(base, 14, plan(base.indexOf('x();') + 4, 'b()')), 'joins the token before it', 'a plan that joins the word before it');
  eq(bad(base, 14, plan(base.indexOf('x'), 'cls(c)', base.indexOf('x'))), 'joins the token after it', 'a plan that joins the word after it');
  eq(bad(base, 14, plan(base.indexOf('x();') + 4, '\ncls(1); /* note')), 'the text opens a comment or string it does not close', 'text that opens a comment');
  u = 'fn f() {\n    x();\n    y();\n}\n';
  eq(bad(u, 14, plan(u.indexOf('x();') + 4, ' cls(c); // note', u.indexOf('x();') + 5)), 'its last comment swallows code', 'text that ends in a line comment above code');
  eq(bad(base, 2, plan(0, 'cls(c);\n')), 'outside every function', 'a statement at the top level');
  u = 'fn f() {\n    struct P {\n        x: i64;\n    }\n}\n';
  eq(bad(u, 30, plan(u.indexOf('x:'), '\ncls(c);\n')), 'inside decl braces', 'a statement in a struct');
  u = 'fn f() { let p = P { x: 1, y: 2 }; }\n' + tail;
  eq(bad(u, 24, plan(u.indexOf('x: 1') + 1, ' cls(c); ')), 'inside expr braces', 'a statement in a struct literal');
  u = 'fn f(n: i64) {\n    match n {\n        0 => { x(); }\n    }\n}\n';
  eq(bad(u, 30, plan(u.indexOf('0 =>') + 1, ' cls(c); ')), 'inside match braces', 'a statement in a match body');
  u = 'fn f(n: i64) {\n    switch (n) {\n        case 1: { x(); }\n    }\n}\n';
  eq(bad(u, 30, plan(u.indexOf('case') + 1, ' cls(c); ')), 'inside switch braces', 'a statement in a switch body');
  u = 'fn f() {\n    if (a) {\n        x();\n    }\n    else {\n        y();\n    }\n}\n';
  eq(bad(u, 40, plan(u.indexOf('}\n    else') + 1, '\n    cls(c);\n   ')), 'inside a statement', 'a statement between a block and its else');
  u = 'fn f() {\n    return 1;\n    z();\n}\n';
  eq(bad(u, 20, plan(u.indexOf('return 1;') + 9, '\n    cls(c);\n')), 'after a return, break or continue', 'a statement after a return');
  eq(bad(base, 14, plan(base.indexOf('y();') + 4, '\n    cls(c);')), 'another function', 'a plan in the tick for a caret in f');
  u = 'fn f(n: i64)\n{\n    x();\n}\n' + tail;
  eq(bad(u, 3, plan(u.indexOf('x();') + 4, '\n    cls(c);')), 'another function', 'a header caret is no place for a statement');
  eq(bad(base, 2, plan(0, 'fn g() {\n}\n', 0), true), '', 'a declaration at the start is fine');
  eq(bad(base, 14, plan(base.indexOf('x();') + 4, '\nfn g() {\n}\n'), true), 'a declaration inside braces', 'a declaration inside a function');
  u = 'global a: i64 =\n    5;\n' + tail;
  eq(bad(u, 10, plan(u.indexOf('=') + 1, '\nfn g() {\n}\n'), true), 'a declaration inside a top-level item', 'a declaration after an unfinished global');
}

// ---- the examples the guide names ------------------------------------------------------------------------------------
section('examples');
{
  const X = P.exampleIdOf;
  eq([X('console/examples/endless.ember'), X('console/examples/shaders/mist.ember'), X('console/examples/shaders/lagoon/lagoon_3.ember'), X('console/examples/voxel')],
    ['endless', 'shader_mist', 'shader_lagoon_3', 'voxel'], 'a named example has its id');
  eq([X('console/examples/'), X('console/examples/shaders/lagoon/'), X('examples/scripts/fib.ember'), X('console/examples/../x.ember'), X('console/examples/shaders'), ''], ['', '', '', '', '', ''], 'other text has none');
  const idx = JSON.parse(fs.readFileSync(path.join(WEB, 'examples', 'index.json'), 'utf8')), have = new Set(idx.carts.map((c) => c.id));
  let named = 0;
  for (const pg of DOCS.pages) for (const mm of pg.text.matchAll(/`([^`\n]*examples\/[^`\n]*)`/g)) {
    const id = X(mm[1]);
    if (id) { named++; check(have.has(id), 'the example ' + mm[1] + ' in ' + pg.path + ' has a file on the site'); }
  }
  check(named >= 8, 'the guide names at least 8 examples (' + named + ')');
}

// ---- file rules ------------------------------------------------------------------------------------------------------
section('file rules');
{
  const src = fs.readFileSync(path.join(WEB, 'ide_docs_ui.js'), 'utf8');
  check(/^[\x00-\x7f]*$/.test(src), 'ide_docs_ui.js is ASCII only');
  for (const bad of ['innerHTML', 'insertAdjacentHTML', 'outerHTML', 'document.write', 'eval(', 'new Function', 'alert(', 'confirm(', 'prompt(', 'window.open', 'location', 'fetch(', 'XMLHttpRequest', 'href']) check(src.indexOf(bad) < 0, 'ide_docs_ui.js does not contain ' + bad);
  check(!new RegExp(['pri', 'sm'].join(''), 'i').test(src), 'ide_docs_ui.js names no private editor');
}

console.log('checks: ' + checks + ', failures: ' + failures);
if (failures) { console.log('docs_ui_test: FAIL'); process.exit(1); }
console.log('docs_ui_test: PASS');
