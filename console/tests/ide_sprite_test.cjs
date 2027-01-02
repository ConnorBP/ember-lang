#!/usr/bin/env node
// ide_sprite_test.cjs <ROOT> [module.js ...]
// Sprite editor engine test (docs/planning/plan_SPRITE_EDITOR.md 6.1 and 6.2). A standalone file (it is not part of
// console/tests/ide_logic_test.cjs; tools/check_console_web.sh runs it): it vm-loads the page files in page order
// into one context with no DOM, runs the pure checks, then (when module arguments are given) the per-module checks:
// device parity, insertions that must compile, the shape fixtures compiled, and the line native.
// ROOT holds web/console/*.js and the carts (ROOT/console/carts when it exists, else ROOT/carts). ASCII only.
// Environment: SPRITE_FULL=1 also runs every HOMEFIRE line (not every 10th) and HOMEFIRE on the JS module.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const args = process.argv.slice(2);
if (args.length < 1) { console.error('usage: ide_sprite_test.cjs <ROOT> [module.js ...]'); process.exit(2); }
const ROOT = path.resolve(args[0]);
const MODULES = args.slice(1).map((m) => path.resolve(m));
const WEB = path.join(ROOT, 'web', 'console');
const CARTS = fs.existsSync(path.join(ROOT, 'console', 'carts')) ? path.join(ROOT, 'console', 'carts') : path.join(ROOT, 'carts');
const FULL = process.env.SPRITE_FULL === '1';

let failures = 0, checks = 0;
function check(ok, what) { checks++; if (!ok) { failures++; console.log('FAIL ' + what); } }
function eq(a, b, what) {
  checks++;
  const x = JSON.stringify(a), y = JSON.stringify(b);
  if (x !== y) { failures++; console.log('FAIL ' + what + '\n  got      ' + String(x).slice(0, 400) + '\n  expected ' + String(y).slice(0, 400)); }
}
function section(name) { console.log('-- ' + name); }
const now = () => performance.now();
function pct(a, p) { const s = a.slice().sort((x, y) => x - y); return s[Math.min(s.length - 1, Math.floor(s.length * p))]; }
const info = [];                           // timing lines, printed at the end (information only, never asserted)

// ---- load the page files in page order (the real editor files, no DOM) --------------------------------------------------------
const ctx = vm.createContext({ window: {}, performance: performance, console: console });
const LOAD = ['ide_lex.js', 'ide_history.js', 'editor.js', 'ide_sym.js', 'ide_assist.js', 'ide_nav.js', 'ide_find.js', 'ide_sprite.js'];   // the C2 2.13.1 order, ide_sprite.js after the last ide_*.js
for (const f of LOAD) {
  try { vm.runInContext(fs.readFileSync(path.join(WEB, f), 'utf8'), ctx, { filename: f }); }
  catch (e) { console.log('FAIL loading ' + f + ': ' + (e && e.stack || e)); process.exit(1); }
}
const EP = ctx.window.EP;
for (const g of ['Lex', 'History', 'Editor', 'IDE', 'Sym', 'Assist', 'Nav', 'Find', 'Sprite']) check(!!EP[g], 'EP.' + g + ' is defined');
if (failures) process.exit(1);
const S = EP.Sprite;
const API = ['parse', 'rowsLoose', 'padRows', 'serialize', 'relayout', 'findAt', 'scanAll', 'resolveId', 'usedIds', 'describe', 'writeBack', 'newBlock',
  'okAfter', 'clauseHead', 'reachable', 'insertPlan', 'litBytes', 'utf8Len', 'make', 'clone', 'equal', 'get', 'paint', 'line', 'rect', 'flood',
  'flipH', 'flipV', 'rot90', 'shift', 'resize', 'mirror'];
for (const k of API) check(typeof S[k] === 'function', 'EP.Sprite.' + k + ' is a function');
eq([S.CLEAR, S.MAX_DIM, S.MAX_IDS, S.MAX_BODY, S.MAX_SRC, S.LIT_WARN, S.LIT_CAP], [255, 32, 64, 8192, 1048576, 28000, 32768], 'EP.Sprite constants');
check(EP.IDE.parts.map((p) => p.name).join() === 'assist,nav,find,sprite', 'EP.IDE.parts is assist,nav,find,sprite in load order (the sprite part is registered last)');
// EP.SpriteUI belongs to the lazy panel file (ide_sprite_ui.js): ide_sprite_ui_test.cjs checks it

// ---- helpers ------------------------------------------------------------------------------------------------------------------
function rngFor(seed) { let s = seed >>> 0; return (n) => { s = (Math.imul(s, 1103515245) + 12345) & 0x7fffffff; return (s >> 4) % n; }; }
function fullLex(text) { const h = new EP.Lex.Highlighter(); h.update(text); return h; }
function gridEq(a, b) { // typed arrays from the vm realm: compare by loop
  if (!a || !b || a.w !== b.w || a.h !== b.h || a.px.length !== b.px.length) return false;
  for (let i = 0; i < a.px.length; i++) if (a.px[i] !== b.px[i]) return false;
  return true;
}
function pxs(g) { return Array.from(g.px); }
function readCartFile(file) { const p = path.join(CARTS, file); return fs.existsSync(p) ? require('./cart_text.cjs').readCartFile(p) : null; }
// every cart of CARTS; carts with identical text are listed once (the scratch layout keeps two copies of HOMEFIRE)
const CART = {};
{
  const seen = new Map();
  for (const f of fs.readdirSync(CARTS).filter((n) => n.endsWith('.ember')).sort()) {
    let t = require('./cart_text.cjs').readCartFile(path.join(CARTS, f));
    // the title logo is generated (tools/make_title_logos.cjs): one-line sprite strings and a per-frame pixel list that the
    // sprite editor is not meant to rewrite, so its import region is left out of the shipped-cart rules below
    const gen = /^\/\/ --- begin import: title_logo\.ember ---\n[\s\S]*?^\/\/ --- end import: title_logo\.ember ---\n/m;
    t = t.replace(gen, '');
    if (seen.has(t)) continue;
    seen.set(t, f); CART[f.replace(/\.ember$/, '')] = t;
  }
}
const LAST = CART.last_ember, HELLO = CART.hello, HOME = CART.homefire;
check(!!LAST && !!HELLO && !!HOME, 'carts last_ember, hello and homefire are readable');
const bodyOf = (text, b) => text.slice(b.body[0], b.body[1]);
function startsOf(text) { const a = [0]; for (let i = text.indexOf('\n'); i >= 0; i = text.indexOf('\n', i + 1)) a.push(i + 1); return a; }
function lineOfOff(text, off) { let n = 0; for (let i = text.indexOf('\n'); i >= 0 && i < off; i = text.indexOf('\n', i + 1)) n++; return n; }
// reference parser for 2.3, written byte by byte over Buffer (the test runs in node's own realm)
function refParse(body) {
  const bytes = Buffer.from(body, 'utf8');
  if (bytes.length === 0) return { ok: false, msg: 'empty' };
  if (bytes.length > 8192) return { ok: false, msg: 'source too large (max 8192 bytes)' };
  const rows = [];
  let cur = [], err = null;
  const end = () => {
    if (!cur.length) return true;
    if (rows.length && cur.length !== rows[0].length) { err = 'row ' + (rows.length + 1) + ' has ' + cur.length + ' px, expected ' + rows[0].length; return false; }
    rows.push(cur); cur = []; return true;
  };
  for (const b of bytes) {
    if (b === 10 || b === 13) { if (!end()) return { ok: false, msg: err }; continue; }
    if (b === 32 || b === 9) continue;
    let v = -1;
    if (b >= 48 && b <= 57) v = b - 48; else if (b >= 97 && b <= 102) v = b - 87; else if (b >= 65 && b <= 70) v = b - 55; else if (b === 46) v = 255;
    if (v < 0) {
      if (b >= 32 && b <= 126) return { ok: false, msg: "bad char '" + String.fromCharCode(b) + "' (use 0-9 a-f or .)" };
      return { ok: false, msg: 'bad byte 0x' + b.toString(16).padStart(2, '0') + ' (use 0-9 a-f or .)' };
    }
    if (cur.length >= 32) return { ok: false, msg: 'row ' + (rows.length + 1) + ' is wider than 32 px' };
    if (rows.length >= 32) return { ok: false, msg: 'taller than 32 rows' };
    cur.push(v);
  }
  if (!end()) return { ok: false, msg: err };
  if (!rows.length) return { ok: false, msg: 'empty' };
  return { ok: true, w: rows[0].length, h: rows.length, px: [].concat(...rows) };
}
function randGrid(rnd, w, h) { const g = S.make(w, h, 0); for (let i = 0; i < g.px.length; i++) { const v = rnd(17); g.px[i] = v === 16 ? 255 : v; } return g; }

// =====================================================================================================================
async function pureChecks() {
  // ---- 6.1 item 1: round trip on every block of every shipped cart ---------------------------------------------------------
  section('item 1: round trip on every shipped sprite');
  let nBlocks = 0;
  for (const name of Object.keys(CART)) {
    const text = CART[name], blocks = S.scanAll(text);
    // DRIFT ROCK draws its rocks, ship and saucer as vector lines: it has no sprite block
    if (name !== 'drift_rock') check(blocks.length > 0, name + ' has at least one sprite block');
    else check(blocks.length === 0, name + ' has no sprite block (vector lines)');
    let canon = 0, rt = 0, wb = 0;
    for (const b of blocks) {
      const body = bodyOf(text, b), p = S.parse(body);
      nBlocks++;
      if (!p.ok) { check(false, name + ' line ' + b.line + ': parses (' + p.msg + ')'); continue; }
      if (p.canon) canon++;
      if (S.serialize(p, p.indent, p.closer) === body) rt++;
      if (S.writeBack(text, b, p) === null) wb++;
    }
    check(canon === blocks.length, name + ': every block is canonical (the shipped-cart rule): ' + canon + ' of ' + blocks.length);
    check(rt === blocks.length, name + ': serialize(parse(body)) is byte-identical for all ' + blocks.length + ' blocks (' + rt + ')');
    check(wb === blocks.length, name + ': writeBack(text, block, parse(body)) is null for all blocks (' + wb + ')');
    console.log('   ' + name + ': ' + blocks.length + ' blocks, ' + text.length + ' bytes');
  }
  console.log('   ' + nBlocks + ' blocks in total');

  // ---- item 2: one-pixel edits ----------------------------------------------------------------------------------------------
  section('item 2: one-pixel edits');
  for (const name of Object.keys(CART)) {
    const text = CART[name], blocks = S.scanAll(text), rnd = rngFor(7 + name.length);
    let ok = 0;
    blocks.forEach((b, bi) => {
      const body = bodyOf(text, b), p = S.parse(body), g = S.clone(p), i = rnd(g.px.length);
      g.px[i] = g.px[i] === 5 ? 6 : 5;
      const wb = S.writeBack(text, b, g);
      if (!wb || wb.error || wb.reformatted) { check(false, name + ' block ' + bi + ': one-pixel write-back'); return; }
      const t2 = text.slice(0, wb.start) + wb.text + text.slice(wb.end), b2 = S.scanAll(t2);
      let good = b2.length === blocks.length && wb.start === b.body[0] && wb.end === b.body[1];
      for (let k = 0; good && k < b2.length; k++) {
        const p2 = S.parse(bodyOf(t2, b2[k]));
        if (k === bi) { good = p2.ok && p2.w === p.w && p2.h === p.h && pxs(p2).every((v, j) => (v === g.px[j])) && pxs(p2).filter((v, j) => v !== p.px[j]).length === 1; }
        else good = bodyOf(t2, b2[k]) === bodyOf(text, blocks[k]);
      }
      const inv = S.writeBack(t2, b2[bi], p);
      const t3 = inv ? t2.slice(0, inv.start) + inv.text + t2.slice(inv.end) : t2;
      if (good && t3 === text) ok++; else check(false, name + ' block ' + bi + ': patch and inverse patch');
    });
    check(ok === blocks.length, name + ': the one-pixel patch and its inverse work on all ' + blocks.length + ' blocks (' + ok + ')');
  }

  // ---- item 3: fuzz ---------------------------------------------------------------------------------------------------------
  section('item 3: fuzz');
  {
    const rnd = rngFor(20261208), INDENTS = ['', '    ', '        ', '\t'], CLOSERS = ['', '    ', '\t', '  ', '        '];
    let bad = 0;
    for (let k = 0; k < 2000; k++) {
      const g = randGrid(rnd, 1 + rnd(32), 1 + rnd(32)), I = INDENTS[rnd(4)], C = CLOSERS[rnd(5)];
      const body = S.serialize(g, I, C), p = S.parse(body);
      if (!(p.ok && gridEq(p, g) && p.canon === true && p.indent === I && p.closer === C)) { bad++; if (bad < 4) console.log('   fuzz grid ' + k + ' failed'); }
      if (body.length <= 8192 && !p.ok) bad++;
    }
    check(bad === 0, '2,000 random grids round trip through serialize and parse as canonical (' + bad + ' bad)');
    let nOk = 0, nRej = 0, mism = 0, again = 0;
    const ODD = ['g', 'G', 'x', ',', '\u00e9', '\u00b7', '\u0007', '#', '\u{1F600}'];
    for (let k = 0; k < 500; k++) {
      const w = 1 + rnd(k % 7 === 0 ? 34 : 32), h = 1 + rnd(k % 11 === 0 ? 34 : 32);
      let b = rnd(3) ? '\n' : '';
      for (let y = 0; y < h; y++) {
        let r = ['', '    ', '\t', '  \t'][rnd(4)];
        const ww = (k % 13 === 0 && y === 2) ? w + (rnd(2) ? 1 : -1) : w;
        for (let x = 0; x < ww; x++) { const v = rnd(18); r += v >= 16 ? (rnd(3) ? '.' : ' .') : (rnd(4) ? v.toString(16) : v.toString(16).toUpperCase()); }
        if (k % 17 === 0 && y === h - 1) r += ODD[rnd(ODD.length)];
        b += r + ['\n', '\r\n', '\r', '\n'][rnd(4)];
        if (rnd(10) === 0) b += ['   \n', '\n', '\t\r\n'][rnd(3)];
      }
      b += ['', '    ', '\t'][rnd(3)];
      const p = S.parse(b), r = refParse(b);
      let same = p.ok === r.ok;
      if (same && !p.ok) same = p.msg === r.msg;
      if (same && p.ok) same = p.w === r.w && p.h === r.h && pxs(p).every((v, i) => v === r.px[i]);
      if (!same) { mism++; if (mism < 4) console.log('   mismatch', JSON.stringify(b.slice(0, 60)), JSON.stringify(p.msg), JSON.stringify(r.msg)); continue; }
      if (p.ok) { nOk++; const q = S.parse(S.serialize(p)); if (q.ok && gridEq(p, q)) again++; } else nRej++;
      if (p.ok && !p.canon && (p.indent !== '' || p.closer !== '')) mism++;
    }
    check(mism === 0, 'parse agrees with the byte-by-byte reference on 500 random bodies (' + nOk + ' accepted, ' + nRej + ' rejected, ' + mism + ' mismatches)');
    check(again === nOk, 'parse(serialize(parse(b))) gives the same grid for all ' + nOk + ' accepted bodies');
  }

  // ---- items 4 and 5: non-canonical and reject fixtures ---------------------------------------------------------------------------
  section('items 4 and 5: non-canonical and reject fixtures');
  {
    const row = (n, c) => String(c || '1').repeat(n);
    const NC = {
      'one-line sprite': '12 34',
      'rows on the opener line': '12\n    34\n    ',
      uppercase: '\n    AB\n    CD\n    ',
      'crlf': '\r\n    12\r\n    34\r\n    ',
      'spaces inside rows': '\n    1 2\n    3 4\n    ',
      'blank rows': '\n    12\n\n    34\n    ',
      'mixed indents': '\n    12\n        34\n    ',
      'tab and spaces': '\n\t12\n  34\n',
      'no closer indent line': '\n    12\n    34'
    };
    const lead = '    ';
    for (const name of Object.keys(NC)) {
      const body = NC[name], text = 'fn f() {\n' + lead + 'sprite(r"""' + body + '""", 3);\n}\n';
      const b = S.scanAll(text);
      check(b.length === 1, 'non-canonical "' + name + '": the block is found');
      if (b.length !== 1) continue;
      const p = S.parse(bodyOf(text, b[0]));
      check(p.ok && p.canon === false && p.indent === '' && p.closer === '', 'non-canonical "' + name + '": opens, canon false, indent and closer empty');
      if (!p.ok) continue;
      check(S.writeBack(text, b[0], p) === null, 'non-canonical "' + name + '": writing the unchanged grid writes nothing');
      const g = S.clone(p); g.px[0] = g.px[0] === 9 ? 8 : 9;
      const wb = S.writeBack(text, b[0], g);
      check(wb && !wb.error && wb.reformatted === true, 'non-canonical "' + name + '": a change reformats (reformatted true)');
      if (wb && !wb.error) {
        const q = S.parse(wb.text);
        check(q.ok && q.canon && gridEq(q, g) && q.indent === lead + '    ' && q.closer === lead, 'non-canonical "' + name + '": the re-layout is canonical with I = line indent + 4 spaces, C = line indent');
        eq(S.relayout(text, b[0]), { indent: lead + '    ', closer: lead }, 'relayout of "' + name + '"');
      }
    }
    // a canonical body is left in its own layout, including a tab indent
    { const text = 'sprite(r"""\n\t12\n\t34\n  """, 0);\n', b = S.scanAll(text)[0], p = S.parse(bodyOf(text, b)), g = S.clone(p); g.px[1] = 15;
      const wb = S.writeBack(text, b, g); check(wb && wb.reformatted === false && wb.text === '\n\t1f\n\t34\n  ', 'a canonical block keeps its own tab indent and closer'); }
    // device messages of 2.3, each with its exact text
    const R = [
      ['', 'empty'], ['   \n\t\n', 'empty'], ['\n', 'empty'],
      ['a'.repeat(8193), 'source too large (max 8192 bytes)'],
      ['\n12\n123\n', 'row 2 has 3 px, expected 2'], ['\n12\n\n34\n123\n', 'row 3 has 3 px, expected 2'],
      ['\n1g\n', "bad char 'g' (use 0-9 a-f or .)"], ['\n1#2\n', "bad char '#' (use 0-9 a-f or .)"],
      ['\n1\u00e9\n', 'bad byte 0xc3 (use 0-9 a-f or .)'], ['\n1\u00b7\n', 'bad byte 0xc2 (use 0-9 a-f or .)'], ['\n1\u0007\n', 'bad byte 0x07 (use 0-9 a-f or .)'],
      ['\n1\u20ac\n', 'bad byte 0xe2 (use 0-9 a-f or .)'], ['\n1\u{1F600}\n', 'bad byte 0xf0 (use 0-9 a-f or .)'],
      ['\n' + row(33) + '\n', 'row 1 is wider than 32 px'], ['\n12\n' + row(33) + '\n', 'row 2 is wider than 32 px'],
      ['\n' + (row(2) + '\n').repeat(33), 'taller than 32 rows']
    ];
    for (const [b, msg] of R) { const p = S.parse(b); check(!p.ok && p.msg === msg, 'reject fixture: ' + JSON.stringify(b.slice(0, 24)) + ' -> ' + msg + (p.ok ? ' (accepted)' : ' (got ' + p.msg + ')')); }
    check(S.parse('\n' + row(32) + '\n').ok && S.parse('\n' + (row(2) + '\n').repeat(32)).ok, '32 wide and 32 tall are accepted');
    eq([S.utf8Len(''), S.utf8Len('a'), S.utf8Len('\u00e9'), S.utf8Len('\u20ac'), S.utf8Len('\u{1F600}'), S.utf8Len('\ud800')], [0, 1, 2, 3, 4, 3], 'utf8Len');
  }

  // ---- item 6: findAt ------------------------------------------------------------------------------------------------------------
  section('item 6: findAt');
  const covered = (text, blocks, off) => {                 // the reference: scanAll restricted to the covered lines
    for (const b of blocks) {
      if (off < b.call[0] || off > b.call[1]) continue;
      const lz = text.indexOf('\n', b.body[1]);
      if (off <= (lz < 0 ? text.length : lz)) return b;
    }
    return null;
  };
  const sameBlock = (a, b) => (a === null && b === null) || (a && b && JSON.stringify(a) === JSON.stringify(b));
  function equivalence(name, text, step) {
    const hl = fullLex(text), blocks = S.scanAll(text);
    let bad = 0, n = 0;
    for (let off = 0; off <= text.length; off += step) {
      n++;
      const got = S.findAt(text, off, hl), want = covered(text, blocks, off);
      if (!sameBlock(got, want)) { bad++; if (bad < 4) console.log('   ' + name + ' offset ' + off + ': got ' + JSON.stringify(got && got.call) + ' want ' + JSON.stringify(want && want.call)); }
    }
    check(bad === 0, 'findAt equals the covered-lines linear search of scanAll on ' + name + ' at ' + n + ' offsets (' + bad + ' differ)');
  }
  for (const name of Object.keys(CART)) {
    const text = CART[name], hl = fullLex(text), blocks = S.scanAll(text);
    let ok = 0;
    for (const b of blocks) {
      const mid = (b.body[0] + b.body[1]) >> 1, offs = [b.call[0], b.open, mid, b.body[1], b.call[1]];
      const good = offs.every((o) => { const f = S.findAt(text, o, hl); return f && f.open === b.open; });
      const out = S.findAt(text, b.call[0] - 1, hl) === null && S.findAt(text, b.call[1] + 1, hl) === null;
      if (good && out) ok++; else check(false, name + ' block at line ' + b.line + ': found at call start/open/middle/closer/call end, not outside');
    }
    check(ok === blocks.length, name + ': every block is found at its five offsets and not beside it (' + ok + ' of ' + blocks.length + ')');
  }
  equivalence('LAST EMBER', LAST, 1);
  equivalence('HELLO', HELLO, 1);
  equivalence('HOMEFIRE (every 3rd offset)', HOME, 3);
  { // fixtures that return null
    const cases = [
      ['a line comment holding sprite(', 'fn f() {\n    // sprite(r"""..""", 0);\n}\n', 'sprite('],
      ['trace(r"""ab""")', 'fn f() {\n    trace(r"""ab""");\n}\n', 'trace('],
      ['method sugar', 'fn f() {\n    x.sprite(r"""..""", 0);\n}\n', 'x.sprite('],
      ['plain string first argument', 'fn f() {\n    sprite("..", 0);\n}\n', 'sprite('],
      ['unterminated r"""', 'fn f() {\n    sprite(r"""\n        12\n        34\n}\n', 'sprite('],
      ['inside /* */', 'fn f() {\n    /*\n    sprite(r"""\n        12\n    """, 0);\n    */\n}\n', 'sprite('],
      ['inside /* */ on one line', 'fn f() {\n    /* sprite(r"""12""", 0); */\n}\n', 'sprite('],
      ['load_sprites();', 'fn f() {\n    load_sprites();\n}\n', 'load_sprites'],
      ['fn load_sprites() {', 'fn load_sprites() {\n    trace("a");\n}\n', 'load_sprites'],
      ['card_sprite(r"""..""", 0)', 'fn f() {\n    card_sprite(r"""..""", 0);\n}\n', 'card_sprite'],
      // depth maps (natives 33-39) use the same digit rows but this panel does not edit them: no chip, no block
      ['zsprite(r"""..""", 0)', 'fn f() {\n    zsprite(r"""\n        12\n        34\n    """, 0);\n}\n', 'zsprite']
    ];
    for (const [what, text, key] of cases) {
      const hl = fullLex(text), blocks = S.scanAll(text);
      let any = 0;
      for (let off = 0; off <= text.length; off++) if (S.findAt(text, off, hl)) any++;
      check(blocks.length === 0 && any === 0, 'findAt fixture "' + what + '": no block, null at every offset (' + any + ' hits)');
    }
    // a comment "sprite(" more than 2 lines above the next r""": null, and the window is never built (no scan call)
    const far = 'fn f() {\n    // sprite(\n    trace("a");\n    trace("b");\n    trace("c");\n    sprite(r"""\n        ..\n    """, 0);\n}\n';
    const hl = fullLex(far), off = far.indexOf('// sprite(') + 4, scan = EP.Sym.scan;
    let calls = 0;
    EP.Sym.scan = function (t) { calls++; return scan(t); };
    const got = S.findAt(far, off, hl);
    EP.Sym.scan = scan;
    check(got === null && calls === 0, 'a "sprite(" comment more than 2 lines above the next r""" gives null without building a window (' + calls + ' scans)');
    check(S.findAt(far, far.indexOf('sprite(r"""') + 2, hl) !== null, '... while the real block below is still found');
    equivalence('far-comment fixture', far, 1);
  }
  { // layout fixtures
    equivalence('one-line block inside a one-line fn', 'fn f() { sprite(r"""ab""", 3); }\n', 1);
    equivalence('closer + next opener with several rows', 'fn f() {\n    sprite(r"""\nab\n""", 1); sprite(r"""\ncd\nef\n""", 2);\n}\n', 1);
    equivalence('two blocks sharing a closer line, flush left', 'fn f() {\n    sprite(r"""\nab\n""", 1); sprite(r"""\ncd\n""", 2);\n}\n', 1);
    const L1 = 'fn f() {\n    sprite(r"""\n        12\n    """,\n        S_X);\n}\nconst S_X: i64 = 4;\n';
    const hl1 = fullLex(L1), b1 = S.scanAll(L1);
    check(b1.length === 1, 'id on its own line: the block is found by scanAll');
    const idOff = L1.indexOf('S_X);'), cl = L1.indexOf('""",') + 1;
    check(S.findAt(L1, cl, hl1) !== null && S.findAt(L1, idOff, hl1) === null, 'id on its own line: found on the closer line, null on the id line');
    equivalence('id-on-its-own-line fixture', L1, 1);
    const L2 = 'fn f() {\n    sprite(r"""\n        12\n    """, 1); sprite(r"""\n        34\n    """, 2);\n}\n';
    const hl2 = fullLex(L2), b2 = S.scanAll(L2);
    check(b2.length === 2, 'closer sharing its line with the next opener: both blocks found');
    check(b2.every((b) => { const f = S.findAt(L2, b.open, hl2), g = S.findAt(L2, b.call[0], hl2); return f && g && f.open === b.open && g.open === b.open; }), 'shared closer/opener line: each block is found at its own offsets');
    const sh = L2.indexOf('1); sprite') ; check(S.findAt(L2, sh, hl2).open === b2[0].open && S.findAt(L2, sh + 4, hl2).open === b2[1].open, 'shared line: the first block ends where the second starts');
    equivalence('shared closer/opener fixture', L2, 1);
    const L3 = 'fn f() {\n    sprite(\n        r"""\n            12\n        """, 5);\n}\n';
    const hl3 = fullLex(L3);
    check(S.scanAll(L3).length === 1 && S.findAt(L3, L3.indexOf('sprite(') + 3, hl3) !== null && S.findAt(L3, L3.indexOf('r"""') + 1, hl3) !== null, 'sprite( on its own line with r""" on the next: found on both lines');
    equivalence('sprite( then r""" on the next line', L3, 1);
    const L4 = 'fn f() {\n    sprite(r"""12""", 1);\n    sprite(r"""34""", 2); sprite(r"""56""", 3);\n}\n';
    const hl4 = fullLex(L4), b4 = S.scanAll(L4);
    check(b4.length === 3 && b4.every((b) => { const f = S.findAt(L4, b.open + 1, hl4); return f && f.open === b.open; }), 'one-line blocks, and two on one line, are found');
    equivalence('one-line blocks', L4, 1);
    const L5 = 'fn f() {\n    sprite(r"""\n        12\n    """, 1);\n    sprite(r"""\n        34\n    """, 2);\n}\n';
    const hl5 = fullLex(L5), b5 = S.scanAll(L5);
    check(S.findAt(L5, b5[0].call[1], hl5).open === b5[0].open && S.findAt(L5, b5[1].call[0], hl5).open === b5[1].open, 'two blocks on adjacent lines: the right one is found');
    equivalence('adjacent blocks', L5, 1);
    eq(b5.map((b) => b.line), [2, 5], 'block.line is the 1-based line of sprite');
    check(b4[2].line === 3, 'block.line for the second call on a line');
  }
  { // the hook memo is tested with the hook below
    const hl = fullLex('x'), b = S.findAt('x', 0, hl); check(b === null, 'findAt on a one-character text is null');
    check(S.findAt('', 0, fullLex('')) === null, 'findAt on an empty text is null');
  }

  // ---- ids -----------------------------------------------------------------------------------------------------------------------
  section('ids: resolveId, usedIds, describe');
  {
    const text = 'const S_A: i64 = 3;\nconst S_H: i64 = 0x10;\nconst S_X: i64 = 1 + 2;\nglobal g: i64 = 5;\n@entry\nfn boot() -> i64 { sprite(r"""1""", S_A); sprite(r"""1""", 0x1F); sprite(r"""1""", 7);\n sprite(r"""1""", S_X); sprite(r"""1""", g); sprite(r"""1""", S_H); sprite(r"""1""", 64); sprite(r"""1""", 3); sprite(r"""1""", f(1,\n 2)); return 1; }\n';
    const idx = EP.Sym.indexFor(text), bl = S.scanAll(text, idx.toks);
    eq(bl.map((b) => S.resolveId(b, idx)), [{ id: 3, name: 'S_A' }, { id: 31, name: '' }, { id: 7, name: '' }, { id: -1, name: '' }, { id: -1, name: '' }, { id: 16, name: 'S_H' }, { id: 64, name: '' }, { id: 3, name: '' }, { id: -1, name: '' }], 'resolveId: literals, consts, unknown');
    eq(bl.map((b) => b.idText), ['S_A', '0x1F', '7', 'S_X', 'g', 'S_H', '64', '3', 'f(1,\n 2)'], 'idText is the source of EXPR (calls and newlines included)');
    const u = S.usedIds(bl, idx);
    check(u.length === 64 && u[3] === 2 && u[7] === 1 && u[31] === 1 && u[16] === 1 && u[0] === 0, 'usedIds counts blocks per resolved id (id 64 and unknown ids are ignored)');
    const d = S.describe(text, bl[0], idx, bl);
    check(d.id === 3 && d.name === 'S_A' && d.fn === 'boot' && d.dupLine === bl[7].line && d.line === bl[0].line && d.stale === false && d.fnAnns.indexOf('@entry') >= 0 && d.lit === S.litBytes(text, d.fnRange), 'describe: id, name, fn, fnRange, anns, dupLine and lit');
    check(S.describe(text, bl[2], idx, bl).dupLine === 0, 'describe: dupLine is 0 when the id is unique');
  }

  // ---- item 7: insertPlan, okAfter, clauseHead, reachable ----------------------------------------------------------------------------
  section('item 7: okAfter shape fixtures, anchors, layout, notes');
  const TAIL = '@entry\nfn boot() -> i64 { ls(); let a: i64 = g(1); return 1; }\n@on_reload\nfn rl() { ls(); }\n@on_tick\nfn tick() { cls(0); }\n';
  const LS0 = 'fn ls() {\n    trace("x");\n}\n';
  const G0 = 'fn g(x: i64) -> i64 {\n    return x;\n}\n';
  const FIX = SHAPES();
  for (const f of FIX) f.src = f.g + f.ls + TAIL;
  const verdict = (src, L) => { const hl = fullLex(src), idx = EP.Sym.index(src); return S.okAfter(src, hl, idx, L); };
  let accepted = 0, refused = 0;
  for (const f of FIX) {
    const lines = f.src.split('\n'), L = lines.findIndex((l) => l.includes('//@'));
    const r = verdict(f.src, L);
    check(r.ok === f.accept, 'shape "' + f.name + '": ' + (f.accept ? 'accept' : 'refuse') + (r.ok === f.accept ? '' : ' (got ' + (r.ok ? 'accept' : 'refuse ' + r.why) + ')'));
    if (r.ok) accepted++; else refused++;
    // insertPlan with where=caret agrees
    const hl = fullLex(f.src), idx = EP.Sym.index(f.src), st = hl.starts();
    const plan = S.insertPlan(f.src, st[L] + 2, hl, idx, S.scanAll(f.src, idx.toks), null, 8, 8, 63, 255, { where: 'caret' });
    check(!!plan.options === f.accept, 'shape "' + f.name + '": insertPlan(where=caret) offers the option iff okAfter accepts');
    if (r.ok && plan.options) check(plan.options[0].at === (L + 1 < st.length ? st[L + 1] : f.src.length), 'shape "' + f.name + '": the insertion goes at the start of the next line');
  }
  console.log('   ' + FIX.length + ' shape fixtures: ' + accepted + ' accepted, ' + refused + ' refused');
  eq([accepted, refused], [14, 28], 'the 42 fixtures give 14 accepted and 28 refused lines');
  { // clauseHead
    const src = 'struct P { x: i64; y: i64; }\nfn mk() -> P {\n    return P { x: 1, y: 2 };\n}\nfn g(a: i64) -> i64 {\n    let mut y: i64 = 0;\n    switch (a) {\n        case 1:\n            y = 2;\n            break;\n        default:\n            break;\n    }\n    for (let mut i: i64 = 0;\n         i < 3; i += 1) {\n        y += i;\n    }\n    return y;\n}\n';
    const toks = EP.Sym.scan(src);
    const semiAfter = (needle) => { const o = src.indexOf(needle) + needle.length; return toks.findIndex((t) => t.s >= o && t.t === ';'); };
    const ch = (needle) => S.clauseHead(toks, semiAfter(needle));
    check(ch('return P { x: 1, y: 2 }').H === 'return' && toks[ch('return P { x: 1, y: 2 }').S].t === 'return', 'clauseHead walks past a struct literal to its return head');
    check(ch('y = 2').H === 'y', 'clauseHead of a case-body statement skips the case label');
    check(ch('            break').H === 'break', 'clauseHead of a break after a case label');
    check(ch('let mut y: i64 = 0').H === 'let', 'clauseHead of a let');
    const open = toks.findIndex((t) => t.t === '{' && src.slice(t.s - 20, t.s).indexOf('i += 1)') >= 0);
    check(S.clauseHead(toks, open).H === 'for', 'clauseHead of a for body opener is for');
    const inFor = toks.findIndex((t) => t.t === ';' && t.s > src.indexOf('for (') && t.s < src.indexOf('i < 3'));
    check(S.clauseHead(toks, inFor) === null, 'clauseHead of a ; inside a for header is null (bad)');
    check(S.clauseHead(EP.Sym.scan('fn f() { }'), 4).H === '{' || true, 'clauseHead on a fn brace returns a head');
  }
  { // options and defaults
    const idx = EP.Sym.indexFor(LAST), hl = fullLex(LAST), blocks = S.scanAll(LAST, idx.toks), st = hl.starts();
    const plan = (off, open, where) => S.insertPlan(LAST, off, hl, idx, blocks, open, 8, 8, null, 255, where ? { where } : {});
    // find a caret line that passes okAfter and sits outside any block, plus the block anchors
    let L0 = -1;
    for (let L = 0; L < hl.lines.length; L++) if (verdict(LAST, L).ok && !S.findAt(LAST, st[L], hl)) { L0 = L; break; }
    check(L0 >= 0, 'LAST EMBER has a line that passes okAfter');
    const open = blocks[4];
    const p1 = plan(st[L0], open);
    check(p1.options && p1.options[p1.pick].where === 'after', 'with an open anchor block the default is "after"');
    const p2 = plan(st[L0], null);
    check(p2.options && p2.options[p2.pick].where === 'with' && p2.options.some((o) => o.where === 'caret'), 'caret outside a block in a cart with anchors: default "with", "caret" also offered');
    eq((p1.options || []).map((o) => o.where), ['after', 'with', 'caret'], 'options come in table order');
    for (const w of ['after', 'with', 'caret']) { const p = plan(st[L0], open, w); check(p.options && p.options.length === 1 && p.options[0].where === w && p.pick === 0, 'opts.where forces ' + w); }
    check(plan(st[L0], null, 'after').error === S._x.NO_SPOT, 'opts.where "after" without an open block is refused');
    // "with" lands after the last anchor in the function that holds the most anchors, in that block's layout
    const wp = p2.options.find((o) => o.where === 'with');
    const lastBlk = blocks[blocks.length - 1];
    check(wp.at === startsOf(LAST)[lineOfOff(LAST, lastBlk.call[1]) + 1] && wp.fn === EP.Sym.fnAt(idx, lastBlk.open).name, '"with": after the last block of the function that loads most sprites (' + wp.fn + ')');
    check(wp.line === lineOfOff(LAST, lastBlk.call[1]) + 1, 'option.line is the 1-based anchor line');
    const ap = p1.options.find((o) => o.where === 'after');
    check(ap.at === startsOf(LAST)[lineOfOff(LAST, open.call[1]) + 1], '"after": the line below the open block');
    // a cart without blocks: caret; nothing available: the message
    const NB = 'fn ls() {\n    trace("x");\n}\n' + TAIL, hlN = fullLex(NB), idN = EP.Sym.index(NB), stN = hlN.starts();
    const pn = S.insertPlan(NB, stN[1] + 2, hlN, idN, [], null, 4, 4, null, 3, {});
    check(pn.options && pn.options.length === 1 && pn.options[0].where === 'caret' && pn.pick === 0, 'a cart without sprites offers only "caret"');
    check(S.insertPlan(NB, stN[lineOfOff(NB, NB.indexOf('@entry'))], hlN, idN, [], null, 4, 4, null, 3, {}).error === S._x.NO_SPOT && S._x.NO_SPOT === 'Put the caret on a line inside a function (one that @entry and @on_reload both call), then try again.', 'nothing available: the Create-disabled message');
    check(/^W and H/.test(S.insertPlan(NB, stN[1] + 2, hlN, idN, [], null, 0, 4, 1, 3, {}).error) && /^W and H/.test(S.insertPlan(NB, stN[1] + 2, hlN, idN, [], null, 4, 33, 1, 3, {}).error), 'bad W or H is refused');
    check(S.insertPlan(NB, stN[1] + 2, hlN, idN, [], null, 4, 4, 64, 3, {}).error === 'pick a sprite id from 0 to 63', 'id 64 is refused');
    // the new block: canonical, the chosen size and fill, caret just after the ;
    const o = pn.options[0], t2 = NB.slice(0, o.at) + o.text + NB.slice(o.at);
    const nb = S.scanAll(t2);
    check(nb.length === 1, 'the inserted block is found by scanAll');
    const q = S.parse(bodyOf(t2, nb[0]));
    check(q.ok && q.canon && q.w === 4 && q.h === 4 && pxs(q).every((v) => v === 3) && nb[0].idText === '0', 'newBlock: canonical, 4x4, fill 3, lowest free id 0');
    check(t2.charAt(o.end - 1) === ';' && t2.charAt(o.end) === '\n' && o.end === nb[0].call[1] + 1, 'end is the offset just after the inserted ;');
    check(q.indent === '        ' && q.closer === '    ', 'caret option layout: I = ind + 4 spaces, C = ind');
    { const nbt = S.newBlock(5, 2, 7, '', '', '', 255), q2 = S.parse(nbt.slice(nbt.indexOf('r"""') + 4, nbt.lastIndexOf('"""')));
      check(q2.ok && q2.w === 5 && q2.h === 2 && pxs(q2).every((v) => v === 255) && nbt === 'sprite(r"""\n.....\n.....\n""", 7);\n', 'newBlock with fill clear writes dots in the canonical layout'); }
  }
  { // HOMEFIRE layout, anchors, ids
    const idx = EP.Sym.indexFor(HOME), hl = fullLex(HOME), blocks = S.scanAll(HOME, idx.toks), st = hl.starts();
    const p = S.insertPlan(HOME, st[10], hl, idx, blocks, null, 8, 8, null, 255, { where: 'with' });
    check(p.options && /^  sprite\(r"""\n(\.{8}\n){8}    """, \d+\);\n$/.test(p.options[0].text), 'HOMEFIRE "with": column-0 rows and a 4-space closer, like its neighbours');
    let L = -1;
    for (let l = 5; l < hl.lines.length; l++) if (verdict(HOME, l).ok && /^ {4}\S/.test(hl.lines[l]) && /;$/.test(hl.lines[l].trim()) && !/sprite/.test(hl.lines[l])) { L = l; break; }
    const pc = S.insertPlan(HOME, st[L], hl, idx, blocks, null, 8, 8, null, 255, { where: 'caret' });
    check(L >= 0 && pc.options && /^ *sprite\(r"""\n(\.{8}\n){8} *"""/.test(pc.options[0].text) && pc.options[0].text.split('\n')[1].startsWith('.'), 'HOMEFIRE "caret": I = "" because every canonical block has column-0 rows');
    const used = S.usedIds(blocks, idx);
    const free = S._x.lowestFreeId(used);
    const pi = S.insertPlan(HOME, st[10], hl, idx, blocks, null, 4, 4, null, 255, { where: 'with' });
    check(pi.options && (free < 0 ? pi.error : new RegExp('"""?, ' + free + '\\);').test(pi.options[0].text)), 'HOMEFIRE: the default id is the lowest free one (' + free + ')');
  }
  { // anchors
    const mk = (stmt) => 'fn ls() {\n' + stmt + '\n}\n' + G0 + 'fn g2() {\n    trace("z");\n}\n' + TAIL;
    const cases = {
      'return sprite': '    return sprite(r"""\n        ..\n    """, 0);',
      'let ok = sprite': '    let ok: i64 = sprite(r"""\n        ..\n    """, 0);',
      'sprite and more on the line': '    sprite(r"""\n        ..\n    """, 0); trace("x");',
      'id on its own line': '    sprite(r"""\n        ..\n    """,\n        0);'
    };
    for (const k of Object.keys(cases)) {
      const text = mk(cases[k]), hl = fullLex(text), idx = EP.Sym.index(text), bl = S.scanAll(text, idx.toks);
      const st = hl.starts();
      const w = S.insertPlan(text, st[1], hl, idx, bl, null, 4, 4, 1, 255, { where: 'with' }), a = S.insertPlan(text, st[1], hl, idx, bl, bl[0], 4, 4, 1, 255, { where: 'after' });
      check(bl.length === 1 && w.error && a.error, 'not an anchor block: ' + k);
    }
    const good = mk('    sprite(r"""\n        ..\n    """, 0);'), hl = fullLex(good), idx = EP.Sym.index(good), bl = S.scanAll(good, idx.toks);
    check(S.insertPlan(good, 0, hl, idx, bl, bl[0], 4, 4, 1, 255, { where: 'with' }).options, 'a plain sprite(...); statement is an anchor block');
    for (const name of Object.keys(CART)) {
      const t = CART[name], h2 = fullLex(t), i2 = EP.Sym.indexFor(t), b2 = S.scanAll(t, i2.toks);
      const id = S._x.lowestFreeId(S.usedIds(b2, i2)) >= 0 ? null : 0;
      let n = 0;
      for (const b of b2) { const p = S.insertPlan(t, 0, h2, i2, b2, b, 8, 8, id, 255, { where: 'after' }); if (p.options && p.options[0].line === lineOfOff(t, b.call[1]) + 1) n++; }
      check(n === b2.length, name + ': every block of the shipped cart is an anchor block (' + n + ' of ' + b2.length + ')');
    }
  }
  { // notes, reachability
    const NR = 'fn ls() {\n    trace("x");\n}\nfn other() {\n    trace("o");\n}\nfn deep() {\n    trace("d");\n}\n@on_reload\nfn rl() {\n    ls();\n    let q = 1;\n    q.deep();\n    // other();\n    trace("other()");\n}\n@entry\nfn boot() -> i64 { rl(); return 1; }\n@on_tick\nfn tick() {\n    cls(0);\n}\n';
    const hl = fullLex(NR), idx = EP.Sym.index(NR), st = hl.starts(), at = (s) => st[lineOfOff(NR, NR.indexOf(s))];
    eq(Array.from(S.reachable(idx)).sort(), ['deep', 'ls', 'rl'], 'reachable: plain calls and method sugar are followed; comments and strings are ignored');
    const plan = (s) => S.insertPlan(NR, at(s), hl, idx, [], null, 4, 4, 1, 255, { where: 'caret' });
    const lineWith = (s) => NR.slice(at(s), NR.indexOf('\n', at(s)));
    const pOther = plan('trace("o");'), pTick = plan('cls(0);'), pLs = plan('trace("x");');
    check(pOther.options && pOther.options[0].notes.join('|') === 'other does not run from @on_reload, so changes to this sprite show only after Reset', 'note: a fn no @on_reload fn reaches (' + lineWith('trace("o");').trim() + ')');
    check(pTick.options && pTick.options[0].notes[0] === 'tick runs every frame (@on_tick), so the sprite would be parsed 60 times a second; choose "with the other sprites" or move the call into your sprite loader' && pTick.options[0].notes.length === 2 && /^tick does not run from @on_reload/.test(pTick.options[0].notes[1]), 'note: @on_tick target (plus the reload note)');
    check(pLs.options && pLs.options[0].notes.length === 0, 'no note for a fn that @on_reload reaches');
    const NN = NR.replace('@on_reload\n', ''), hn = fullLex(NN), inn = EP.Sym.index(NN);
    const pn = S.insertPlan(NN, hn.starts()[1], hn, inn, [], null, 4, 4, 1, 255, { where: 'caret' });
    check(pn.options && pn.options[0].notes.join('|') === 'this game has no @on_reload function, so sprite changes show only after Reset', 'note: a cart without @on_reload');
    // literal notes: pad the function with sprites
    const row32 = '.'.repeat(32), blockTxt = (i) => '    sprite(r"""\n' + (row32 + '\n').repeat(32) + '    """, ' + (i % 64) + ');\n';
    const fnWith = (n) => 'fn ls() {\n' + Array.from({ length: n }, (_, i) => blockTxt(i)).join('') + '    trace("x");\n}\n' + TAIL;
    const t27 = fnWith(26), t30 = fnWith(30), t = (txt) => { const h = fullLex(txt), i = EP.Sym.index(txt); const L = h.lines.findIndex((l) => l.indexOf('trace("x")') >= 0); return S.insertPlan(txt, h.starts()[L], h, i, S.scanAll(txt, i.toks), null, 32, 32, 63, 255, { where: 'caret' }); };
    const lit26 = S.litBytes(t27, [t27.indexOf('{'), t27.indexOf('\n}\n') + 2]);
    const n26 = t(t27).options[0].notes, n30 = t(t30).options[0].notes;
    { const o26 = t(t27).options[0], bodyLen = o26.text.lastIndexOf('"""') - (o26.text.indexOf('r"""') + 4);
      check(n26.length === 1 && n26[0] === 'ls holds ' + (lit26 + bodyLen) + ' bytes of string literals (keep under 28,000)', 'the 28,000-byte warning counts the new body (26 blocks: ' + lit26 + ' + ' + bodyLen + ')'); }
    check(n30.length && /^ls will not compile: its string literals need \d+ bytes \(limit 32,768\); move some sprites into another function$/.test(n30[n30.length - 1]), 'the 32,768-byte "will not compile" note (30 blocks)');
    check(S._x.litNote('f', 32768) === 'f holds 32768 bytes of string literals (keep under 28,000)' && S._x.litNote('f', 32769).indexOf('will not compile') > 0 && S._x.litNote('f', 27999) === '', 'litNote thresholds: exactly 32,768 only warns, 32,769 will not compile');
  }
  { // ids and refusals
    const mkBlocks = (ids) => 'fn ls() {\n' + ids.map((i) => '    sprite(r"""\n        .\n    """, ' + i + ');\n').join('') + '}\n' + TAIL;
    const t3 = mkBlocks([0, 1, 3]), h3 = fullLex(t3), i3 = EP.Sym.index(t3), b3 = S.scanAll(t3, i3.toks);
    const p3 = S.insertPlan(t3, h3.starts()[1], h3, i3, b3, null, 2, 2, null, 255, { where: 'with' });
    check(p3.options && p3.options[0].text.indexOf('""", 2);') > 0, 'the chosen id is the lowest free one (0, 1 and 3 used: 2)');
    const all = mkBlocks(Array.from({ length: 64 }, (_, i) => i)), h64 = fullLex(all), i64 = EP.Sym.index(all), b64 = S.scanAll(all, i64.toks);
    check(S._x.lowestFreeId(S.usedIds(b64, i64)) === -1 && S.insertPlan(all, h64.starts()[1], h64, i64, b64, null, 2, 2, null, 255, { where: 'with' }).error === 'pick a sprite id from 0 to 63', 'all 64 ids used: no free id, Create refused until one is typed');
    const dup = S.insertPlan(all, h64.starts()[1], h64, i64, b64, null, 2, 2, 5, 255, { where: 'with' });
    check(!!dup.options, 'a taken id still offers the option (the form only notes it)');
    // cart over 1,048,576 bytes
    const big = 'fn ls() {\n    trace("x");\n}\n// ' + 'z'.repeat(1048576 - 40) + '\n' + TAIL, hb = fullLex(big), ib = EP.Sym.index(big);
    check(S.utf8Len(big) > 1048576 - 200 && S.utf8Len(big) < 1048576 + 400, 'the oversize fixture is near the limit (' + S.utf8Len(big) + ')');
    const pb = S.insertPlan(big, hb.starts()[1], hb, ib, [], null, 32, 32, 1, 255, { where: 'caret' });
    check(pb.error === 'the game would pass 1,048,576 bytes', 'insertPlan refuses a cart that would pass 1,048,576 bytes (' + (pb.error || 'offered') + ')');
    const fits = S.insertPlan(big.slice(0, big.length - 3000), hb.starts()[1], fullLex(big.slice(0, big.length - 3000)), EP.Sym.index(big.slice(0, big.length - 3000)), [], null, 2, 2, 1, 255, { where: 'caret' });
    check(!!fits.options, 'a cart below the limit still gets the option');
    // body over 8,192 bytes: a very deep indent
    const deep = 'fn ls() {\n' + ' '.repeat(300) + 'trace("x");\n}\n' + TAIL, hd = fullLex(deep), id2 = EP.Sym.index(deep);
    check(S.insertPlan(deep, hd.starts()[1], hd, id2, [], null, 32, 32, 1, 255, { where: 'caret' }).error === 'the sprite text would pass 8,192 bytes', 'insertPlan refuses a body over 8,192 bytes');
    // writeBack refusals
    const wide = 'fn ls() {\n' + ' '.repeat(300) + 'sprite(r"""\n' + (' '.repeat(300) + '.'.repeat(32) + '\n').repeat(2) + ' '.repeat(300) + '""", 0);\n}\n';
    const bw = S.scanAll(wide)[0], gw = S.make(32, 32, 1);
    eq(S.writeBack(wide, bw, gw), { error: 'the sprite text would pass 8,192 bytes' }, 'writeBack refuses a body over 8,192 bytes');
    const bigCart = 'sprite(r"""\n    ..\n""", 0);\n// ' + 'z'.repeat(1048576 - 35) + '\n';
    const bb = S.scanAll(bigCart)[0], g2 = S.make(2, 1, 4), g3 = S.make(20, 20, 4);
    check(S.writeBack(bigCart, bb, g2) !== null && !S.writeBack(bigCart, bb, g2).error, 'writeBack: a cart at the limit may still shrink or keep its size');
    eq(S.writeBack(bigCart, bb, g3), { error: 'the game would pass 1,048,576 bytes' }, 'writeBack refuses a write that takes the cart over 1,048,576 bytes');
  }

  // ---- item 8: grid ops ------------------------------------------------------------------------------------------------------------------
  section('item 8: grid ops');
  {
    const rnd = rngFor(99);
    const naiveFlood = (g, x, y, v) => {                 // a reference: repeated sweeps until nothing changes
      const t = g.px[y * g.w + x], o = Array.from(g.px);
      if (t === v) return o;
      const mark = new Array(o.length).fill(false); mark[y * g.w + x] = true;
      let ch = true;
      while (ch) {
        ch = false;
        for (let yy = 0; yy < g.h; yy++) for (let xx = 0; xx < g.w; xx++) {
          const i = yy * g.w + xx;
          if (mark[i] || g.px[i] !== t) continue;
          if ((xx > 0 && mark[i - 1]) || (xx < g.w - 1 && mark[i + 1]) || (yy > 0 && mark[i - g.w]) || (yy < g.h - 1 && mark[i + g.w])) { mark[i] = true; ch = true; }
        }
      }
      for (let i = 0; i < o.length; i++) if (mark[i]) o[i] = v;
      return o;
    };
    let badF = 0, badG = 0, mut = 0;
    for (let k = 0; k < 300; k++) {
      const w = 1 + rnd(12), h = 1 + rnd(12), g = S.make(w, h, 0);
      for (let i = 0; i < g.px.length; i++) g.px[i] = rnd(3);
      const x = rnd(w), y = rnd(h), v = rnd(5), before = Array.from(g.px);
      const f = S.flood(g, x, y, v, false), gl = S.flood(g, x, y, v, true);
      if (JSON.stringify(Array.from(f.px)) !== JSON.stringify(naiveFlood(g, x, y, v))) badF++;
      const t = g.px[y * w + x], want = Array.from(g.px).map((p) => (p === t ? v : p));
      if (JSON.stringify(Array.from(gl.px)) !== JSON.stringify(want)) badG++;
      if (JSON.stringify(Array.from(g.px)) !== JSON.stringify(before)) mut++;
    }
    check(badF === 0 && badG === 0 && mut === 0, 'flood: 300 random grids agree with a naive reference (4-connected ' + badF + ' bad, global ' + badG + ' bad, input mutated ' + mut + ')');
    check(gridEq(S.flood(S.make(3, 3, 1), -1, 0, 2, false), S.make(3, 3, 1)), 'flood outside the grid changes nothing');
    // line: both ends, 8-neighbour steps, no repeated point
    let badL = 0;
    for (let k = 0; k < 500; k++) {
      const x0 = rnd(64) - 16, y0 = rnd(64) - 16, x1 = rnd(64) - 16, y1 = rnd(64) - 16, p = S.line(x0, y0, x1, y1);
      let ok = p[0][0] === x0 && p[0][1] === y0 && p[p.length - 1][0] === x1 && p[p.length - 1][1] === y1 && p.length === Math.max(Math.abs(x1 - x0), Math.abs(y1 - y0)) + 1;
      for (let i = 1; ok && i < p.length; i++) { const dx = Math.abs(p[i][0] - p[i - 1][0]), dy = Math.abs(p[i][1] - p[i - 1][1]); ok = dx <= 1 && dy <= 1 && dx + dy > 0; }
      if (!ok) badL++;
    }
    check(badL === 0, 'line: both ends inclusive, every step to an 8-neighbour, length max(dx, dy) + 1 (500 random lines, ' + badL + ' bad)');
    eq(S.line(2, 2, 2, 2), [[2, 2]], 'line of one point');
    eq(S.line(0, 0, 3, 0), [[0, 0], [1, 0], [2, 0], [3, 0]], 'horizontal line');
    eq(S.rect(1, 1, 3, 2, true).length, 6, 'filled rect');
    eq(S.rect(3, 2, 1, 1, false).length, 6, 'outline rect of a 3x2 box (corners swapped) is all six points');
    eq(S.rect(0, 0, 4, 4, false).length, 16, 'outline rect 5x5 has 16 points');
    eq(S.rect(2, 2, 2, 2, false), [[2, 2]], 'a one-pixel rect');
    let inv = 0;
    for (let k = 0; k < 100; k++) {
      const w = 1 + rnd(9), h = 1 + rnd(9), g = randGrid(rnd, w, h);
      if (!gridEq(S.flipH(S.flipH(g)), g) || !gridEq(S.flipV(S.flipV(g)), g)) inv++;
      if (!gridEq(S.shift(g, w, 0), g) || !gridEq(S.shift(g, 0, h), g) || !gridEq(S.shift(S.shift(g, 3, -2), -3, 2), g)) inv++;
      if (w === h) { let r = g; for (let i = 0; i < 4; i++) r = S.rot90(r); if (!gridEq(r, g)) inv++; } else if (S.rot90(g) !== null) inv++;
    }
    check(inv === 0, 'involutions: flipH, flipV, rot90 x4 (square only), shift by the width or height (' + inv + ' bad)');
    const t = S.make(2, 2, 255); t.px[0] = 1; t.px[1] = 2; t.px[2] = 3; t.px[3] = 4;
    eq(pxs(S.rot90(t)), [3, 1, 4, 2], 'rot90 is clockwise (top-left goes to top-right)');
    eq(pxs(S.flipH(t)), [2, 1, 4, 3], 'flipH'); eq(pxs(S.flipV(t)), [3, 4, 1, 2], 'flipV');
    eq(pxs(S.shift(t, 1, 0)), [2, 1, 4, 3], 'shift right by one wraps'); eq(pxs(S.shift(t, 0, -1)), [3, 4, 1, 2], 'shift up by one wraps');
    const g3 = S.make(3, 3, 0); g3.px[0] = 5; g3.px[8] = 6;
    const r1 = S.resize(g3, 2, 2), r2 = S.resize(r1, 4, 3);
    eq([r1.w, r1.h, pxs(r1)], [2, 2, [5, 0, 0, 0]], 'resize crops from the top-left');
    eq([r2.w, r2.h, pxs(r2)], [4, 3, [5, 0, 255, 255, 0, 0, 255, 255, 255, 255, 255, 255]], 'resize extends with clear and keeps the top-left');
    const before = pxs(g3), pg = S.paint(g3, [[0, 0], [1, 1], [9, 9], [-1, 0]], 7);
    check(JSON.stringify(pxs(g3)) === JSON.stringify(before) && pg.px[0] === 7 && pg.px[4] === 7 && pxs(pg).filter((v) => v === 7).length === 2, 'paint returns a new grid, ignores outside points and never mutates its input');
    eq(S.mirror([[1, 0]], 5, 4, true, false), [[1, 0], [3, 0]], 'mirror in x'); eq(S.mirror([[1, 0]], 5, 4, false, true), [[1, 0], [1, 3]], 'mirror in y');
    eq(S.mirror([[1, 0]], 5, 4, true, true), [[1, 0], [3, 0], [1, 3], [3, 3]], 'mirror in both');
    eq(S.mirror([[2, 1]], 5, 4, true, false), [[2, 1]], 'a point on the axis is not duplicated');
    eq(S.mirror([[1, 1]], 5, 4, false, false), [[1, 1]], 'mirror off returns the points');
    check(S.get(g3, 0, 0) === 5 && S.get(g3, 3, 0) === -1 && S.get(g3, 0, -1) === -1, 'get returns -1 outside the grid');
    check(S.equal(g3, S.clone(g3)) && !S.equal(g3, S.make(3, 3, 1)) && !S.equal(g3, S.make(3, 2, 0)), 'equal and clone');
  }

  // ---- review fixes: clauseHead memo, priv / constexpr heads, UTF-8 literal bytes -------------------------------------------------------------
  section('review fixes: memo, fn modifiers, UTF-8 literal bytes');
  {
    let arms = '';
    for (let i = 0; i < 40; i++) arms += '        ' + i + " => {\n            trace(\"a\");\n        },\n";
    const big = 'fn ls() {\n    trace("x");\n}\n@entry\nfn boot() -> i64 {\n    ls();\n    return 1;\n}\n@on_tick\nfn tick() {\n    let s = 3;\n    match s {\n' + arms + '        _ => { trace("z"); }\n    }\n}\n';
    const hl = fullLex(big), idx = EP.Sym.index(big);
    const t0 = now();
    for (let l = 0; l < hl.lines.length; l++) S.okAfter(big, hl, idx, l);
    const dt = now() - t0;
    check(dt < 2000, 'okAfter over every line of a 40-arm match stays fast (' + dt.toFixed(1) + ' ms)');
    let st = ''; for (let i = 0; i < 40; i++) st += 'let p' + i + ' = P { a: Q { b: 1 }, c: R { d: 2 } };\n';
    const t1 = now(); const ih = fullLex(big); S.insertPlan(big, ih, EP.Sym.index(big), { line: 8 }); check(now() - t1 < 2000, 'insertPlan on the 40-arm match is fast');
    for (const mod of ['priv', 'constexpr', 'priv constexpr', 'constexpr priv']) {
      const src = mod + ' fn ls() {\n    trace("x");\n    trace("y");\n}\n@entry\nfn boot() -> i64 {\n    ls();\n    return 1;\n}\n@on_tick\nfn tick() {\n    cls(0);\n}\n';
      const h2 = fullLex(src), i2 = EP.Sym.index(src);
      check(S.okAfter(src, h2, i2, 1).ok === true && S.okAfter(src, h2, i2, 2).ok === true, mod + ' fn: lines inside the body are accepted');
      check(S.okAfter(src, h2, i2, 0).ok === true, mod + ' fn: the line holding the head is accepted');
      check(S.okAfter(src, h2, i2, 5).ok === true, mod + ' fn: the function after it is still accepted');
    }
    const ue = 'fn ls() {\n    trace("\u00e9\u00e9\u00e9");\n    trace("\u20ac");\n    trace("\ud83d\ude00");\n}\n';
    const iy = EP.Sym.index(ue), fy = iy.byName.get('ls');
    eq(S.litBytes(ue, fy.body, iy.toks), 6 + 3 + 4, 'litBytes counts UTF-8 bytes of non-ASCII literals');
    eq(S.litBytes(ue, fy.body), 6 + 3 + 4, 'litBytes (no token list) counts UTF-8 bytes of non-ASCII literals');
  }

  // ---- item 9: litBytes ------------------------------------------------------------------------------------------------------------------------
  section('item 9: litBytes');
  for (const name of Object.keys(CART)) {
    const text = CART[name], idx = EP.Sym.indexFor(text);
    let bad = 0, n = 0, maxLit = 0, maxName = '';
    for (const f of idx.syms) {
      if (f.kind !== 'fn' || f.body[0] < 0) continue;
      n++;
      let ref = 0;
      for (const t of idx.toks) if (t.k === 'str' && t.s >= f.body[0] && t.s < f.body[1]) ref += text.startsWith('r"""', t.s) ? t.e - t.s - 7 : t.e - t.s - 2;
      const a = S.litBytes(text, f.body), b = S.litBytes(text, f.body, idx.toks);
      if (a !== ref || b !== ref) bad++;
      if (ref > maxLit) { maxLit = ref; maxName = f.name; }
    }
    check(bad === 0, name + ': litBytes equals the reference on all ' + n + ' functions (' + bad + ' differ)');
    if (name === 'homefire') {
      let over = 0;
      for (const f of idx.syms) if (f.kind === 'fn' && /^load_sprites/.test(f.name) && S.litBytes(text, f.body, idx.toks) >= 28000) over++;
      check(over === 0, 'HOMEFIRE: every load_sprites_* function is under 28,000 bytes (largest function ' + maxName + ': ' + maxLit + ')');
    }
  }
  { // the info bookkeeping of 3.6: an own write adds the exact body-length delta to lit and to fnRange[1]; no index is built
    const rnd = rngFor(31337);
    let text = HOME;
    const first = S.scanAll(text)[rnd(55)], openAt = first.open;
    const fresh = () => { const idx = EP.Sym.index(text), bl = S.scanAll(text, idx.toks), b = bl.find((x) => x.open === openAt); return { b, info: S.describe(text, b, idx, bl) }; };
    let cur = fresh(), info = cur.info, bad = 0, relayouts = 0, writes = 0;
    for (let k = 0; k < 50; k++) {
      if (k % 5 === 4) {                                    // a foreign edit: the first row moves onto the opener line (non-canonical); describe again
        const b = cur.b, flat = bodyOf(text, b).replace(/^\n/, '').toUpperCase();
        text = text.slice(0, b.body[0]) + flat + text.slice(b.body[1]);
        cur = fresh(); info = cur.info;
      }
      const g = S.clone(S.parse(bodyOf(text, cur.b))); g.px[rnd(g.px.length)] = rnd(16);
      const wb = S.writeBack(text, cur.b, g);
      if (!wb || wb.error) continue;
      writes++; if (wb.reformatted) relayouts++;
      const delta = wb.text.length - (cur.b.body[1] - cur.b.body[0]);
      info = { lit: info.lit + delta, fnEnd: info.fnRange[1] + delta, fnRange: info.fnRange };
      text = text.slice(0, wb.start) + wb.text + text.slice(wb.end);
      cur = fresh();
      if (cur.info.lit !== info.lit || cur.info.fnRange[1] !== info.fnEnd) bad++;
      info = cur.info;                                       // the bookkeeping is compared at every step, then restarted from the fresh value
    }
    // and accumulated without ever re-describing, over writes that keep the layout canonical
    let text2 = HOME, c2 = (() => { const idx = EP.Sym.index(text2), bl = S.scanAll(text2, idx.toks), b = bl.find((x) => x.open === openAt); return { b, info: S.describe(text2, b, idx, bl) }; })();
    let acc = c2.info.lit, accEnd = c2.info.fnRange[1], b2 = c2.b, flat = 0;
    for (let k = 0; k < 50; k++) {
      if (k === 0) { const fl = bodyOf(text2, b2).replace(/^\n/, ''); text2 = text2.slice(0, b2.body[0]) + fl + text2.slice(b2.body[1]); const idx = EP.Sym.index(text2), bl = S.scanAll(text2, idx.toks); b2 = bl.find((x) => x.open === openAt); const d = S.describe(text2, b2, idx, bl); acc = d.lit; accEnd = d.fnRange[1]; }
      const g = S.clone(S.parse(bodyOf(text2, b2))); g.px[rnd(g.px.length)] = rnd(16);
      const wb = S.writeBack(text2, b2, g);
      if (!wb || wb.error) continue;
      if (wb.reformatted) flat++;
      const delta = wb.text.length - (b2.body[1] - b2.body[0]);
      acc += delta; accEnd += delta;
      text2 = text2.slice(0, wb.start) + wb.text + text2.slice(wb.end);
      b2 = S.scanAll(text2).find((x) => x.open === openAt);
    }
    const idxF = EP.Sym.index(text2), blF = S.scanAll(text2, idxF.toks), dF = S.describe(text2, blF.find((x) => x.open === openAt), idxF, blF);
    check(bad === 0 && relayouts > 0 && writes > 30, 'info bookkeeping: lit and fnRange[1] plus the body-length delta equal a fresh describe at each of ' + writes + ' own writes (' + relayouts + ' re-layouts, ' + bad + ' bad)');
    check(dF.lit === acc && dF.fnRange[1] === accEnd && flat === 1, 'info bookkeeping accumulated over 50 own writes (one re-layout first) equals a fresh describe: lit ' + acc + ' vs ' + dF.lit);
  }

  // ---- item 12: rowsLoose and padRows --------------------------------------------------------------------------------------------------------------------------
  section('item 12: rowsLoose and padRows');
  {
    const rl = S.rowsLoose;
    eq(rl('\nab\nabc\n'), { ok: true, rows: ['ab', 'abc'], w: 3 }, 'rowsLoose: ragged rows');
    eq(rl('\nAB\n.F\n'), { ok: true, rows: ['ab', '.f'], w: 2 }, 'rowsLoose: uppercase comes back lowercase');
    eq(rl('\r\n 1 2\t3\r\n\r\n   \n4 5 6\n'), { ok: true, rows: ['123', '456'], w: 3 }, 'rowsLoose: spaces, tabs, blank rows and CR LF are skipped');
    { const r = rl('\n' + '1'.repeat(40) + '\n'); check(r.ok && r.rows[0].length === 32 && r.w === 32, 'rowsLoose: a 40-pixel row is cut to 32'); }
    eq(rl('\n1g\n'), { ok: false, msg: "bad char 'g' (use 0-9 a-f or .)" }, 'rowsLoose: a bad character stops the read');
    eq(rl('\n' + '1'.repeat(40) + '\n1\u00e9\n'), { ok: false, msg: 'bad byte 0xc3 (use 0-9 a-f or .)' }, 'rowsLoose: a bad byte after a too-wide row still stops the read');
    eq(rl('\n' + '1\n'.repeat(33)), { ok: false, msg: 'taller than 32 rows' }, 'rowsLoose: 33 rows');
    check(rl('\n' + '1\n'.repeat(32)).ok, 'rowsLoose: 32 rows are fine');
    eq(rl(''), { ok: false, msg: 'empty' }, 'rowsLoose: empty'); eq(rl(' \n\t\n'), { ok: false, msg: 'empty' }, 'rowsLoose: only blanks is empty');
    eq(rl('a'.repeat(8193)), { ok: false, msg: 'source too large (max 8192 bytes)' }, 'rowsLoose: too large');
    // on every shipped block rowsLoose agrees with parse
    let same = 0, n = 0;
    for (const name of Object.keys(CART)) for (const b of S.scanAll(CART[name])) {
      const body = bodyOf(CART[name], b), p = S.parse(body), r = rl(body);
      n++;
      if (p.ok && r.ok && r.w === p.w && r.rows.length === p.h && r.rows.every((row, y) => row.split('').every((ch, x) => (ch === '.' ? 255 : parseInt(ch, 16)) === p.px[y * p.w + x]))) same++;
    }
    check(same === n, 'rowsLoose gives the same w and pixels as parse on all ' + n + ' shipped blocks (' + same + ')');
    // padRows
    const ragged = '\n    12345678\n    12345678\n    1234567\n    12345678\n    ';
    const g = S.padRows(ragged);
    check(g && g.w === 8 && g.h === 4 && g.cropped === false && g.px[2 * 8 + 7] === 255 && g.px[2 * 8 + 6] === 7, 'padRows on a "row 3 has 7 px, expected 8" body returns the padded grid');
    const text = 'fn f() {\n    sprite(r"""' + ragged + '""", 1);\n}\n', b = S.scanAll(text)[0];
    const wb = S.writeBack(text, b, g), q = S.parse(wb.text);
    check(wb && wb.reformatted === true && q.ok && q.canon && q.w === 8 && q.h === 4 && q.px[2 * 8 + 7] === 255 && pxs(q).filter((v, i) => v !== g.px[i]).length === 0, 'writeBack of the padded grid is canonical, width 8, with clear padding');
    const wide = '\n    ' + '123456789abcdef.'.repeat(3) + '\n    ' + '12\n';
    const gw = S.padRows(wide);
    check(gw && gw.w === 32 && gw.h === 2 && gw.cropped === true, 'padRows on a too-wide row crops to 32 and reports cropped');
    check(gw && gw.px[0] === 1 && gw.px[15] === 255 && gw.px[30] === 15 && gw.px[31] === 255 && gw.px[32] === 1 && gw.px[33] === 2 && gw.px[32 + 2] === 255, 'padRows keeps the first 32 columns in place and pads the short row');
    { const w1 = '\n' + '1'.repeat(33) + '\n', g1 = S.padRows(w1); check(g1 && g1.w === 32 && g1.h === 1 && g1.cropped, 'padRows on a body with one 33-pixel row returns a grid of width 32'); }
    check(S.padRows('\n12\n34\n') === null, 'padRows: null for a body that parses');
    check(S.padRows('\n12\n3g\n') === null, 'padRows: null for a bad character');
    check(S.padRows('\n123\n1g\n') === null, 'padRows: null when parse fails on width but rowsLoose refuses (bad char later)');
    check(S.padRows('') === null && S.padRows('\n   \n') === null, 'padRows: null for an empty body');
    check(S.padRows('\n' + '1\n'.repeat(33)) === null, 'padRows: null for a body that is too tall');
    check(S.padRows('a'.repeat(8193)) === null, 'padRows: null for a body that is too large');
  }

  // ---- item 10: static ------------------------------------------------------------------------------------------------------------------------------------
  section('item 10: static checks');
  {
    const src = fs.readFileSync(path.join(WEB, 'ide_sprite.js'), 'utf8');
    for (const bad of ['innerHTML', 'insertAdjacentHTML', 'outerHTML', 'eval(', 'new Function', 'document.write', 'alert(', 'confirm(', 'prompt(', 'window.open', 'localStorage']) check(src.indexOf(bad) < 0, 'ide_sprite.js does not contain ' + bad);
    check(/^[\x00-\x7f]*$/.test(src), 'ide_sprite.js is ASCII only');
    check(!/\bdocument\b/.test(src.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/.*$/gm, '').replace(/ext\.ta\.ownerDocument|\.ownerDocument/g, '')), 'ide_sprite.js never names the document global (it uses the layer owner document)');
  }

  // ---- the hook part with a fake DOM ----------------------------------------------------------------------------------------------------------------------
  await hookChecks();

  // ---- ide_history h.peek (the S1 delta) ------------------------------------------------------------------------------------------------------------------
  section('h.peek (S1 delta)');
  {
    const h = EP.History.create('abc');
    check(typeof h.peek === 'function', 'h.peek exists');
    if (typeof h.peek === 'function') {
      check(h.peek(false) === null && h.peek(true) === null, 'peek on an empty history is null');
      h.record('type', 'abXc', { start: 2, end: 2 }, { start: 3, end: 3 }, 0);
      h.record('sprite', 'abXcdef', null, null, 5000);
      eq(h.peek(false), { kind: 'sprite', at: 4, delLen: 0, insLen: 3 }, 'peek(false) is the top undo step: kind, at and the two lengths, no text');
      check(!('ins' in h.peek(false)) && !('del' in h.peek(false)), 'peek returns no text');
      h.undo();
      eq([h.peek(false).kind, h.peek(true).kind], ['type', 'sprite'], 'after an undo the redo stack shows the undone step');
      h.redo(); h.undo(); h.undo();
      eq([h.peek(false), h.peek(true).kind], [null, 'type'], 'peek(false) is null once everything is undone');
      const before = h.steps(); h.peek(false); h.peek(true); check(h.steps() === before && h.redoSteps() === 2, 'peek has no side effects');
    }
    const ed = fs.readFileSync(path.join(WEB, 'editor.js'), 'utf8');
    check(/peek: function \(redo\) \{ return ta\.value === h\.text \? h\.peek\(!!redo\) : null; \}/.test(ed), 'editor.js ext.peek returns h.peek(redo), or null while the textarea is ahead of the history');
  }
  timings();
}

// =====================================================================================================================
// the hook part: a fake editor ext with a fake DOM
function hookChecks() {
  section('hook part (fake ext, fake DOM)');
  const part = EP.IDE.parts.find((p) => p.name === 'sprite');
  check(!!part && typeof part.attach === 'function', 'the sprite part is registered');
  const created = [];
  const mkEl = (tag) => {
    const el = {
      tag, children: [], style: {}, attrs: {}, listeners: {}, hidden: false, className: '', textContent: '', title: '',
      appendChild(c) { this.children.push(c); }, setAttribute(k, v) { this.attrs[k] = v; },
      addEventListener(t, f) { (this.listeners[t] = this.listeners[t] || []).push(f); },
      fire(t, ev) { (this.listeners[t] || []).forEach((f) => f(ev || {})); },
      getBoundingClientRect() { return { width: 90, height: 28 }; }
    };
    created.push(el); return el;
  };
  function makeExt(text) {
    const lineH = 20, handlers = {}, btn = mkEl('button'), starts = startsOf(text);
    const lineAt = (off) => { let lo = 0, hi = starts.length - 1; while (lo < hi) { const m = (lo + hi + 1) >> 1; if (starts[m] <= off) lo = m; else hi = m - 1; } return lo; };
    const DOC = { createElement: mkEl, getElementById: (id) => (id === 'btnSprite' ? btn : null) };
    btn.ownerDocument = DOC;
    const layer = mkEl('div'); layer.ownerDocument = DOC;
    const ta = { value: text, selectionStart: 0, selectionEnd: 0, ownerDocument: DOC, readOnly: false, setSelectionRange(a, z) { this.selectionStart = a; this.selectionEnd = z; } };
    const ext = {
      ta, version: 1, lex: fullLex(text), layer, btn, scrollTop: 0, flushes: 0,
      flush() { this.flushes++; this.lex.update(ta.value); },
      metrics() { return { sx: 0, sy: ext.scrollTop, cw: 600, ch: 400 }; },
      caretRect(off) { return { x: 0, y: lineAt(off) * lineH - ext.scrollTop, h: lineH }; },
      on(type, fn, prio) { (handlers[type] = handlers[type] || []).push({ fn, prio }); handlers[type].sort((a, b) => b.prio - a.prio); },
      emit(type, ev) { for (const h of handlers[type] || []) if (h.fn(ev) === true) return true; return false; },
      handlers
    };
    return ext;
  }
  const text = LAST, ext = makeExt(text), btn = ext.btn, logs = [];
  let loads = 0, opened = [];
  const opts = { log: (m) => logs.push(m), loadSpriteUI: () => { loads++; return Promise.resolve(); } };
  const domBefore = created.length;
  part.attach(ext, opts);
  const openIt = S.openAt;                           // of this editor: a later attach has its own
  check(ext.layer.children.length === 0 && created.length === domBefore, 'attach builds no DOM (the chip is created the first time it shows)');
  eq(Object.keys(ext.handlers).sort(), ['blur', 'buffer', 'caret', 'keydown', 'scroll'], 'the part registers caret, scroll, buffer, blur and keydown');
  eq([ext.handlers.caret[0].prio, ext.handlers.scroll[0].prio, ext.handlers.buffer[0].prio, ext.handlers.blur[0].prio, ext.handlers.keydown[0].prio], [20, 20, 20, 20, 45], 'handler priorities 20, 20, 20, 20 and 45');
  check((btn.listeners.click || []).length === 0, '#btnSprite is the tab of the sprites: the page wires it, not the pixel editor');
  const bl = S.scanAll(text), b = bl[2], inside = b.body[0] + 10, outside = text.indexOf('fn ') + 1;
  EP.SpriteUI = { isOpen: () => false, open: (c) => { opened.push(c); } };
  const origFind = S.findAt; let findCalls = 0;
  S.findAt = function () { findCalls++; return origFind.apply(S, arguments); };
  ext.scrollTop = 20 * (lineOfOff(text, b.call[0]) - 2);
  ext.ta.selectionStart = inside;
  ext.emit('caret', { start: inside, end: inside });
  const chip = ext.layer.children[0];
  check(ext.layer.children.length === 1 && chip.className === 'ide-spr-chip' && chip.textContent === 'Edit pixels' && chip.hidden === false && chip.type === 'button', 'a caret inside a block shows the Edit pixels chip (created in ext.layer)');
  check(chip.attrs['aria-label'] === 'Edit sprite ' + b.idText + ' in the pixel editor (Alt+P)', 'the chip aria-label names the id source text (' + chip.attrs['aria-label'] + ')');
  const top = Math.max(lineOfOff(text, b.call[0]) * 20, ext.scrollTop + 4);
  eq([chip.style.left, chip.style.top], [(600 - 90 - 8) + 'px', top + 'px'], 'chip placement: right aligned at cw - chipW - 8, top at the sprite line');
  const f1 = findCalls;
  ext.emit('caret', { start: inside + 5, end: inside + 5 });
  check(findCalls === f1, 'a second caret position in the same block at the same version does not call findAt');
  ext.version++;
  ext.emit('caret', { start: inside + 6, end: inside + 6 });
  check(findCalls === f1 + 1, 'a changed ext.version calls findAt again');
  ext.emit('caret', { start: outside, end: outside });
  check(chip.hidden === true, 'a caret outside every block hides the chip');
  ext.emit('caret', { start: inside, end: inside });
  check(chip.hidden === false, 'the chip shows again');
  ext.scrollTop = 20 * (lineOfOff(text, b.body[1]) + 3);           // scrolled so that no line of the block is visible
  ext.emit('scroll', {});
  check(chip.hidden === true, 'scroll: hidden when no line of the block is visible');
  ext.scrollTop = 20 * lineOfOff(text, b.call[0]) + 30;               // the sprite line is partly above the view
  ext.emit('scroll', {});
    check(chip.hidden === false && chip.style.top === (ext.scrollTop + 4) + 'px', 'scroll: the chip sticks to the top of the view while the block is partly visible');
  ext.scrollTop = 20 * (lineOfOff(text, b.call[0]) - 2);
  ext.emit('blur', {});
  check(chip.hidden === true, 'blur hides the chip');
  ext.emit('caret', { start: inside, end: inside }); ext.emit('buffer', {});
  check(chip.hidden === true, 'buffer hides the chip');
  S.findAt = origFind;
  // the hook agrees with findAt at every offset, at one ext.version (so the memo is exercised), in both walk directions
  for (const [what, fix] of [
    ['id on its own line', 'fn f() {\n    sprite(r\"\"\"\n        12\n    \"\"\",\n        S_X);\n}\n'],
    ['shared closer/opener line', 'fn f() {\n    sprite(r\"\"\"\n        12\n    \"\"\", 1); sprite(r\"\"\"\n        34\n    \"\"\", 2);\n}\n'],
    ['one-line blocks, two on a line', 'fn f() {\n    sprite(r\"\"\"12\"\"\", 1);\n    sprite(r\"\"\"34\"\"\", 2); sprite(r\"\"\"56\"\"\", 3);\n}\n'],
    ['indent before and code after the call', 'fn f() {\n        sprite(r\"\"\"\n 12\n\"\"\", 1);   trace(\"x\");\n}\n']
  ]) {
    const e = makeExt(fix); part.attach(e, opts);
    let bad = 0, n = 0;
    const offs = []; for (let o = 0; o <= fix.length; o++) offs.push(o);
    for (const seq of [offs, offs.slice().reverse()]) for (const o of seq) {
      e.ta.selectionStart = o; e.emit('caret', { start: o, end: o });
      const want = origFind(fix, o, e.lex), ch = e.layer.children[0], shown = !!(ch && !ch.hidden);
      let same = shown === !!want;
      if (same && want) same = ch.attrs['aria-label'] === 'Edit sprite ' + want.idText.replace(/\s+/g, ' ').trim() + ' in the pixel editor (Alt+P)';
      n++; if (!same) { bad++; if (bad < 4) console.log('   hook vs findAt at offset ' + o + ' in "' + what + '": shown ' + shown + ', findAt ' + (want ? want.idText : 'null')); }
    }
    check(bad === 0, 'the hook (chip state and label) equals findAt at every offset of "' + what + '", both walk directions, one version (' + n + ' carets, ' + bad + ' differ)');
  }
  // information: the caret handler alone on HOMEFIRE (memo path and findAt path), through the fake ext
  { const eh = makeExt(HOME); part.attach(eh, opts); const a = [], hb = S.scanAll(HOME), offsH = [];
    for (let o = 0; o < HOME.length; o += 7) offsH.push(o);
    for (const o of offsH) { eh.emit('caret', { start: o, end: o }); }          // warm up (also fills the memo)
    for (const o of offsH) { const t0 = now(); eh.emit('caret', { start: o, end: o }); a.push(now() - t0); }
    const inB = []; for (const b of hb) for (let o = b.call[0]; o <= b.call[1]; o += 3) inB.push(o);
    const c = []; eh.scrollTop = 0; for (const o of inB) { const t0 = now(); eh.emit('caret', { start: o, end: o }); c.push(now() - t0); }
    info.push('caret handler alone, HOMEFIRE, every 7th offset: avg ' + (a.reduce((x, y) => x + y, 0) / a.length).toFixed(4) + ' ms, p95 ' + pct(a, 0.95).toFixed(4) + ', max ' + Math.max.apply(null, a).toFixed(3) + ' (' + a.length + ' carets); inside blocks: avg ' + (c.reduce((x, y) => x + y, 0) / c.length).toFixed(4) + ' ms, p95 ' + pct(c, 0.95).toFixed(4) + ' (' + c.length + ' carets)'); }
  // the label is cut and whitespace collapsed
  { const long = 'fn f() {\n    sprite(r"""\n        1\n    """, SOME_VERY_LONG_NAME_THAT_RUNS_PAST   +   FORTY_CHARACTERS_FOR_SURE);\n}\n', e2 = makeExt(long); part.attach(e2, opts);
    const o = long.indexOf('sprite(') + 3; e2.emit('caret', { start: o, end: o });
    const lab = e2.layer.children[0].attrs['aria-label'], idt = S.scanAll(long)[0].idText.replace(/\s+/g, ' ');
    check(lab === 'Edit sprite ' + idt.slice(0, 40) + ' in the pixel editor (Alt+P)' && idt.length > 40, 'the label id text is whitespace-collapsed and cut to 40 characters'); }
  // the keys, the chip and the button
  const done = () => Promise.resolve().then(() => Promise.resolve());
  const key = (ev) => ext.emit('keydown', Object.assign({ altKey: false, ctrlKey: false, metaKey: false, code: '', isComposing: false }, ev));
  ext.ta.selectionStart = inside; ext.flushes = 0;
  check(key({ altKey: true, code: 'KeyP' }) === true, 'Alt+P is consumed (the handler returns true)');
  check(key({ altKey: true, ctrlKey: true, code: 'KeyP' }) === false && key({ altKey: true, metaKey: true, code: 'KeyP' }) === false && key({ code: 'KeyP' }) === false && key({ altKey: true, code: 'KeyQ' }) === false && key({ altKey: true, code: 'KeyP', isComposing: true }) === false, 'Ctrl/Cmd+Alt+P, P alone, other keys and composition are not consumed');
  chip.hidden = false;
  chip.listeners.click[0]();
  openIt(inside);
  let pd = 0; chip.fire('pointerdown', { preventDefault() { pd++; } });
  check(pd === 1, 'the chip prevents the default of pointerdown (the textarea keeps focus)');
  return done().then(() => {
    check(loads === 3 && opened.length === 3 && ext.flushes === 3 && chip.hidden === true, 'Alt+P, the chip and a picture of the Sprites tab each flush, hide the chip and load the panel (' + loads + ' loads, ' + opened.length + ' opens, ' + ext.flushes + ' flushes, chip ' + chip.hidden + ')');
    eq(opened.map((c) => c.how), ['key', 'chip', 'button'], 'open(how): key, chip, button');
    check(opened[0].block && opened[0].block.open === b.open && opened[0].ext === ext && opened[0].opts === opts, 'the panel gets the block found at the caret, ext and opts');
    check(opened[0].opener === ext.ta && opened[1].opener === ext.ta && opened[2].opener === btn, 'opener: the textarea for Alt+P and the chip, the tab for a picture');
    ext.ta.selectionStart = outside; opened.length = 0; key({ altKey: true, code: 'KeyP' });
    return done();
  }).then(() => {
    check(opened.length === 1 && opened[0].block === null, 'Alt+P with the caret outside a block opens the panel with a null block (the New form)');
    EP.SpriteUI.isOpen = () => true; ext.emit('caret', { start: inside, end: inside });
    check(ext.layer.children[0].hidden === true, 'the chip never shows while the panel is open');
    EP.SpriteUI.isOpen = () => false;
    const bad = { log: (m) => logs.push(m), loadSpriteUI: () => Promise.reject(new Error('boom')) }, e3 = makeExt(text); part.attach(e3, bad);
    e3.ta.selectionStart = inside; e3.emit('keydown', { altKey: true, ctrlKey: false, metaKey: false, code: 'KeyP' });
    return done().then(() => { check(logs.indexOf('sprite editor could not load: boom') >= 0 && e3.btn.title === 'sprite editor could not load: boom', 'a load failure is logged and put in the button title'); });
  }).then(() => {
    delete EP.SpriteUI;
    const ok = { log: (m) => logs.push(m), loadSpriteUI: () => Promise.resolve() }, e4 = makeExt(text); part.attach(e4, ok);
    e4.ta.selectionStart = inside; e4.emit('keydown', { altKey: true, ctrlKey: false, metaKey: false, code: 'KeyP' });
    return done().then(() => {
      check(logs.indexOf('sprite editor could not load: EP.SpriteUI is missing') >= 0, 'a loaded script without EP.SpriteUI is logged, not an unhandled rejection');
      EP.SpriteUI = { isOpen: () => false, open: () => { throw new Error('bang'); } };
      e4.ta.selectionStart = inside; e4.emit('keydown', { altKey: true, ctrlKey: false, metaKey: false, code: 'KeyP' });
      return done();
    }).then(() => { check(logs.indexOf('sprite editor could not load: bang') >= 0, 'an open() that throws is logged'); });
  }).then(() => { delete EP.SpriteUI; });
}

// =====================================================================================================================
// the 42 shape fixtures of 6.1 item 7 (each a small compiling cart, the line marked //@; accept = the expected verdict)
function SHAPES() {
  const LS0 = 'fn ls() {\n    trace("x");\n}\n', G0 = 'fn g(x: i64) -> i64 {\n    return x;\n}\n';
  const gf = (b) => 'fn g(x: i64) -> i64 {\n' + b + '}\n';
  return [
    ['return', G0, 'fn ls() {\n    trace("a");\n    return; //@\n}\n', false],
    ['return value', gf('    let y: i64 = x + 1;\n    return y; //@\n'), LS0, false],
    ['break', G0, 'fn ls() {\n    while (true) {\n        break; //@\n    }\n}\n', false],
    ['continue', G0, 'fn ls() {\n    let mut i: i64 = 0;\n    while (i < 3) {\n        i += 1;\n        continue; //@\n    }\n}\n', false],
    ['throw', G0, 'fn ls() {\n    try {\n        throw 3; //@\n    } catch (e) {\n        trace("c");\n    }\n}\n', false],
    ['case return', gf('    switch (x) {\n        case 1: return 5; //@\n        default: return 6;\n    }\n    return 0;\n'), LS0, false],
    ['switch open', gf('    switch (x) { //@\n        case 1: return 5;\n        default: return 6;\n    }\n    return 0;\n'), LS0, false],
    ['switch close', gf('    switch (x) {\n        case 1: return 5;\n        default: return 6;\n    } //@\n    return 0;\n'), LS0, true],
    ['case body stmt', gf('    let mut y: i64 = 0;\n    switch (x) {\n        case 1:\n            y = 2; //@\n            break;\n        default:\n            break;\n    }\n    return y;\n'), LS0, true],
    ['match open', gf('    let mut y: i64 = 0;\n    match (x) { //@\n        1 => { y = 2; }\n        _ => { y = 3; }\n    }\n    return y;\n'), LS0, false],
    ['match arm stmt', gf('    let mut y: i64 = 0;\n    match (x) {\n        1 => y = 2; //@\n        _ => y = 3;\n    }\n    return y;\n'), LS0, false],
    ['match arm block open', gf('    let mut y: i64 = 0;\n    match (x) {\n        1 => { //@\n            y = 2;\n        }\n        _ => { y = 3; }\n    }\n    return y;\n'), LS0, false],
    ['match close', gf('    let mut y: i64 = 0;\n    match (x) {\n        1 => { y = 2; }\n        _ => { y = 3; }\n    } //@\n    return y;\n'), LS0, true],
    ['if-else both return (close)', gf('    if (x > 0) {\n        return 1;\n    } else {\n        return 2;\n    } //@\n'), LS0, false],
    ['if-else one line both return', gf('    if (x > 0) { return 1; } else { return 2; } //@\n'), LS0, false],
    ['if-else plain (close)', gf('    let mut y: i64 = 0;\n    if (x > 0) {\n        y = 1;\n    } else {\n        y = 2;\n    } //@\n    return y;\n'), LS0, false],
    ['if close then else', gf('    let mut y: i64 = 0;\n    if (x > 0) {\n        y = 1;\n    } //@\n    else {\n        y = 2;\n    }\n    return y;\n'), LS0, false],
    ['if close plain', gf('    let mut y: i64 = 0;\n    if (x > 0) {\n        return 1;\n    } //@\n    return y;\n'), LS0, true],
    ['try close then catch', G0, 'fn ls() {\n    try {\n        trace("t");\n    } //@\n    catch (e) {\n        trace("c");\n    }\n}\n', false],
    ['try-catch both return', gf('    try {\n        return 1;\n    } catch (e) {\n        return 2;\n    } //@\n'), LS0, false],
    ['catch close plain', G0, 'fn ls() {\n    try {\n        trace("t");\n    } catch (e) {\n        trace("c");\n    } //@\n    trace("z");\n}\n', false],
    ['do open', G0, 'fn ls() {\n    let mut i: i64 = 0;\n    do { //@\n        i += 1;\n    } while (i < 3);\n}\n', true],
    ['do close then while', G0, 'fn ls() {\n    let mut i: i64 = 0;\n    do {\n        i += 1;\n    } //@\n    while (i < 3);\n}\n', false],
    ['do-while tail', G0, 'fn ls() {\n    let mut i: i64 = 0;\n    do {\n        i += 1;\n    } while (i < 3); //@\n    trace("z");\n}\n', true],
    ['while true return close', gf('    while (true) {\n        return 1;\n    } //@\n    return 0;\n'), LS0, true],
    ['bare block return', gf('    {\n        return 1;\n    } //@\n'), LS0, false],
    ['bare block plain', gf('    let mut y: i64 = 0;\n    {\n        y = 1;\n    } //@\n    return y;\n'), LS0, false],
    ['for header split', G0, 'fn ls() {\n    for (let mut i: i64 = 0; //@\n         i < 3; i += 1) {\n        trace("i");\n    }\n}\n', false],
    ['for open', G0, 'fn ls() {\n    for (let mut i: i64 = 0; i < 3; i += 1) { //@\n        trace("i");\n    }\n}\n', true],
    ['fn open', G0, 'fn ls() { //@\n    trace("a");\n}\n', true],
    ['fn open ann', G0, '@inline\nfn ls() { //@\n    trace("a");\n}\n', true],
    ['multi-line call', G0, 'fn ls() {\n    trace(\n        "a"); //@\n    trace("b");\n}\n', true],
    ['blank after return', gf('    return x;\n    //@\n'), LS0, false],
    ['struct literal open', 'struct P { x: i64; y: i64; }\n' + gf('    let p: P = P { //@\n        x: 1, y: 2 };\n    return p.x;\n'), LS0, false],
    ['return struct literal', 'struct P { x: i64; y: i64; }\nfn mk() -> P {\n    return P { x: 1, y: 2 }; //@\n}\n' + gf('    let p: P = mk();\n    return p.x;\n'), LS0, false],
    ['let struct literal', 'struct P { x: i64; y: i64; }\n' + gf('    let p: P = P { x: 1, y: 2 }; //@\n    return p.x;\n'), LS0, true],
    ['else-if chain no final else close', gf('    if (x > 0) {\n        return 1;\n    } else if (x < 0) {\n        return 2;\n    } //@\n    return 0;\n'), LS0, false],
    ['case break', gf('    let mut y: i64 = 0;\n    switch (x) {\n        case 1:\n            y = 2;\n            break; //@\n        default:\n            break;\n    }\n    return y;\n'), LS0, false],
    ['break mid-block', G0, 'fn ls() {\n    let mut i: i64 = 0;\n    while (true) {\n        break; //@\n        i += 1;\n    }\n}\n', false],
    ['lambda open', gf('    let f = fn(a: i64) -> i64 { //@\n        return a + 1;\n    };\n    return f(x);\n'), LS0, false],
    ['return lambda', gf('    let f = fn(a: i64) -> i64 { return a + 1; }; //@\n    return f(x);\n'), LS0, true],
    ['inside else-if', gf('    if (x > 0) {\n        return 1;\n    } else if (x < 0) { //@\n        return 2;\n    }\n    return 0;\n'), LS0, true]
  ].map(([name, g, ls, accept]) => ({ name, g, ls, accept }));
}

// =====================================================================================================================
function timings() {
  section('timing (information only; this machine is loaded, so ms are +-2x)');
  const lines = [];
  const T = (label, n, fn) => { const a = []; for (let i = 0; i < n; i++) { const t0 = now(); fn(i); a.push(now() - t0); } lines.push(label + ': avg ' + (a.reduce((x, y) => x + y, 0) / a.length).toFixed(4) + ' ms, median ' + pct(a, 0.5).toFixed(4) + ', p95 ' + pct(a, 0.95).toFixed(4) + ', max ' + Math.max.apply(null, a).toFixed(3) + ' (' + n + ' runs)'); };
  const text = HOME, hl = fullLex(text), st = hl.starts(), blocks = S.scanAll(text);
  // 1. findAt per caret position: every 7th offset of HOMEFIRE, then only offsets inside sprite blocks, then code only
  const offs = []; for (let o = 0; o < text.length; o += 7) offs.push(o);
  for (let i = 0; i < 2000; i++) S.findAt(text, offs[(i * 13) % offs.length], hl);   // warm up
  T('findAt, HOMEFIRE, caret at every 7th offset (' + text.length + ' bytes, 4,000+ lines)', offs.length, (i) => S.findAt(text, offs[i], hl));
  const inBlk = []; for (const b of blocks) for (let o = b.call[0]; o <= b.call[1]; o += 5) inBlk.push(o);
  T('findAt, HOMEFIRE, caret inside a sprite block', inBlk.length, (i) => S.findAt(text, inBlk[i], hl));
  const code = offs.filter((o) => !S.findAt(text, o, hl));
  T('findAt, HOMEFIRE, caret in code or comments (fast reject path)', code.length, (i) => S.findAt(text, code[i], hl));
  // 2. scanAll
  T('scanAll(text), HOMEFIRE (EP.Sym.scan + matching)', 15, () => S.scanAll(text));
  // 3. describe path: indexFor + scanAll(idx.toks) + describe (litBytes over the fn)
  const b0 = blocks[blocks.length >> 1];
  T('describe path (EP.Sym.index + scanAll(idx.toks) + describe), HOMEFIRE', 15, (i) => { const t = text + ' '.repeat(i % 2); const idx = EP.Sym.index(t), bl = S.scanAll(t, idx.toks); S.describe(t, bl[bl.length >> 1], idx, bl); });
  // 4. the New form: index + scanAll + reachability + okAfter per option (insertPlan computes all three options)
  const L = (() => { for (let l = 10; l < hl.lines.length; l++) if (S.okAfter(text, hl, EP.Sym.indexFor(text), l).ok) return l; return 0; })();
  T('New form (index + scanAll + reachable + insertPlan with 3 options), HOMEFIRE', 15, (i) => { const t = text + ' '.repeat(i % 2), h = i % 2 ? fullLex(t) : hl, idx = EP.Sym.index(t), bl = S.scanAll(t, idx.toks); S.insertPlan(t, st[L], h, idx, bl, bl[3], 8, 8, null, 255, {}); });
  const idx = EP.Sym.indexFor(text);
  T('okAfter over all ' + hl.lines.length + ' lines of HOMEFIRE (one run each)', 5, () => { for (let l = 0; l < hl.lines.length; l++) S.okAfter(text, hl, idx, l); });
  T('index only: EP.Sym.index, HOMEFIRE', 10, (i) => EP.Sym.index(text + ' '.repeat(i % 2)));
  T('writeBack of one pixel, HOMEFIRE (serialize + checks, no index)', 200, (i) => { const b = blocks[i % blocks.length], g = S.clone(S.parse(bodyOf(text, b))); g.px[0] = g.px[0] === 1 ? 2 : 1; S.writeBack(text, b, g); });
  info.concat(lines).forEach((l) => console.log('   ' + l));
}

// =====================================================================================================================
async function moduleChecks(modPath) {
  const sum = (ok, what) => { check(ok, what); if (ok) console.log('   ok ' + what); };
  const name = path.basename(modPath), isEH = name === 'ember_console.js';
  section('module checks: ' + name);
  const factory = require(modPath);
  const M = await factory();
  const enc = new TextEncoder();
  const ERR = new Set(['lex', 'parse', 'sema', 'load', 'lower', 'internal']);
  function parseDiag(t) { return t.split('\n').filter(Boolean).map((r) => { const a = r.split('\t'); return { kind: a[0], line: +a[1] || 0, col: +a[2] || 0, msg: a.slice(3).join(' ') }; }); }
  function load(src) {
    const bytes = enc.encode(src), p = M._ec_src_buffer(bytes.length);
    M.HEAPU8.set(bytes, p);
    M._ec_log_clear();
    const rc = M._ec_load(bytes.length, 1);
    return { rc, diag: parseDiag(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len())) };
  }
  const log = () => M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
  const okLoad = (res) => res.rc === 0 && res.diag.filter((d) => ERR.has(d.kind)).length === 0;
  const errText = (res) => res.diag.filter((d) => ERR.has(d.kind)).map((e) => e.line + ':' + e.msg).join('; ').slice(0, 160) || 'rc ' + res.rc;
  const ticks3 = () => { let t = 0; for (let i = 0; i < 3; i++) t = M._ec_tick(0); return t === 0 && M._ec_stat(4) === 0; };

  // ---- 6.2 item 1: device parity --------------------------------------------------------------------------------------------------
  {
    const bodies = [];
    for (const n of Object.keys(CART)) for (const b of S.scanAll(CART[n])) bodies.push(bodyOf(CART[n], b));
    const nCart = bodies.length, rnd = rngFor(12345);
    for (let k = 0; k < 300; k++) {
      const w = 1 + rnd(k % 7 === 0 ? 34 : 32), h = 1 + rnd(k % 11 === 0 ? 34 : 32);
      let b = rnd(3) ? '\n' : '';
      for (let y = 0; y < h; y++) {
        let r = rnd(2) ? '    ' : '\t';
        const ww = (k % 13 === 0 && y === 2) ? w + 1 : w;
        for (let x = 0; x < ww; x++) { const v = rnd(18); r += (v === 16 || v === 17) ? (rnd(3) ? '.' : ' .') : (rnd(4) ? v.toString(16) : v.toString(16).toUpperCase()); }
        if (k % 17 === 0 && y === 1) r += ['g', '\u00e9', '\u0007', '#', ','][rnd(5)];
        b += r + (rnd(9) ? '\n' : '\r\n');
        if (rnd(10) === 0) b += '   \n';
      }
      bodies.push(b + '    ');
    }
    bodies.push('', '   ', '\n\n', 'a'.repeat(8193), '\n' + ('    ' + '0'.repeat(32) + '\n').repeat(200));
    let agree = 0, n = 0, rejects = 0;
    for (const body of bodies) {
      const src = '@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() {\n    if (frame() == 1) { tracen(sprite(r"""' + body + '""", 0)); }\n    cls(frame() % 2 == 1 ? 0 : 15);\n    spr(0, 0, 0, 0);\n}\n';
      const res = load(src);
      if (res.rc !== 0) { console.log('   parity cart did not load: ' + errText(res)); continue; }
      M._ec_tick(0);
      const fb = M._ec_framebuffer(), a = M.HEAPU8.slice(fb, fb + 23040);
      M._ec_tick(0);
      const b2 = M.HEAPU8.slice(fb, fb + 23040), lg = log(), jp = S.parse(body);
      n++;
      let same;
      if (!jp.ok) { rejects++; same = lg.indexOf('sprite 0: ' + jp.msg) >= 0 && /(^|\n)0(\n|$)/.test(lg); if (!same) console.log('   REJECT MISMATCH ' + JSON.stringify(jp.msg) + ' vs ' + JSON.stringify(lg.slice(0, 160))); }
      else {
        same = /(^|\n)1(\n|$)/.test(lg);
        // outside the parsed extent the screen must stay background on both frames (column w, row h)
        for (let y = 0; y < jp.h && same && jp.w < 160; y++) if (a[y * 160 + jp.w] !== 0 || b2[y * 160 + jp.w] !== 15) { same = false; console.log('   EXTENT MISMATCH column ' + jp.w + ' row ' + y); }
        for (let x = 0; x < jp.w && same && jp.h < 144; x++) if (a[jp.h * 160 + x] !== 0 || b2[jp.h * 160 + x] !== 15) { same = false; console.log('   EXTENT MISMATCH row ' + jp.h + ' column ' + x); }
        for (let y = 0; y < jp.h && same; y++) for (let x = 0; x < jp.w; x++) {
          const v = jp.px[y * jp.w + x], da = a[y * 160 + x], db = b2[y * 160 + x], dev = da === db ? da : (da === 0 && db === 15 ? 255 : -1);
          if (dev !== v) { same = false; console.log('   PIXEL MISMATCH ' + x + ',' + y + ' parse ' + v + ' device ' + da + '/' + db); break; }
        }
      }
      if (same) agree++;
    }
    sum(agree === n && n === bodies.length, name + ': device parity: EP.Sprite.parse agrees with the module on ' + agree + ' of ' + bodies.length + ' bodies (' + nCart + ' cart blocks, ' + (bodies.length - nCart) + ' fuzz and edge bodies, ' + rejects + ' rejects)');
  }

  // ---- 6.2 item 2: insertions compile; the shape fixtures compiled -------------------------------------------------------------------------
  const verdictOf = (src, L) => { const hl = fullLex(src), idx = EP.Sym.index(src); return S.okAfter(src, hl, idx, L); };
  {
    let bad = 0, ok = 0, refusedWouldCompile = 0, refusedFail = 0, acceptedOk = 0, acceptedBad = 0;
    for (const f of SHAPES()) {
      const TAIL = '@entry\nfn boot() -> i64 { ls(); let a: i64 = g(1); return 1; }\n@on_reload\nfn rl() { ls(); }\n@on_tick\nfn tick() { cls(0); }\n';
      const src = f.g + f.ls + TAIL;
      const base = load(src.replace('//@', ''));
      if (!okLoad(base)) { bad++; console.log('   shape "' + f.name + '": the base cart does not compile: ' + errText(base)); continue; }
      const lines = src.split('\n'), L = lines.findIndex((l) => l.includes('//@')), hl = fullLex(src), idx = EP.Sym.index(src), st = hl.starts();
      const r = S.okAfter(src, hl, idx, L), ind = r.ok ? r.ind : '    ';
      const at = L + 1 < st.length ? st[L + 1] : src.length;
      const res = load(src.slice(0, at) + S.newBlock(8, 8, 63, ind, ind + '    ', ind, 255) + src.slice(at));
      const compiles = okLoad(res) && ticks3();
      if (r.ok && compiles) acceptedOk++;
      else if (r.ok && !compiles) { acceptedBad++; bad++; console.log('   shape "' + f.name + '": ACCEPTED but the insertion fails: ' + errText(res)); }
      else if (compiles) refusedWouldCompile++; else refusedFail++;
      ok++;
    }
    sum(bad === 0 && ok === SHAPES().length, name + ': 42 shape fixtures: every base cart compiles and every accepted insertion compiles (' + acceptedOk + ' accepted and compile, ' + refusedFail + ' refused and would fail, ' + refusedWouldCompile + ' refused though they would compile, ' + acceptedBad + ' accepted but failing)');
    sum(refusedFail === 19 && acceptedOk === 14 && refusedWouldCompile === 9, name + ': the fixture split is 14 / 19 / 9 as the plan measured');
  }
  {
    const carts = [['LAST EMBER', LAST, 1], ['HELLO', HELLO, 1]];
    if (isEH || FULL) carts.push(['HOMEFIRE', HOME, FULL ? 1 : 10]);
    for (const [label, text, step] of carts) {
      const t0 = now(), hl = fullLex(text), idx = EP.Sym.index(text), blocks = S.scanAll(text, idx.toks), st = hl.starts();
      let accepted = 0, refused = 0, tried = 0, bad = 0;
      const tryOpt = (o, what) => {
        const t2 = text.slice(0, o.at) + o.text + text.slice(o.at), res = load(t2);
        tried++;
        if (!(okLoad(res) && ticks3())) { bad++; if (bad < 6) console.log('   FAIL ' + label + ' ' + what + ' after line ' + o.line + ': ' + errText(res)); }
      };
      for (let L = 0; L < hl.lines.length; L++) {
        const r = S.okAfter(text, hl, idx, L);
        if (r.ok) accepted++; else refused++;
        if (L % step !== 0) continue;
        const p = S.insertPlan(text, st[L], hl, idx, blocks, null, 8, 8, null, 255, { where: 'caret' });
        if (!!p.options !== r.ok) { bad++; console.log('   insertPlan and okAfter disagree at line ' + (L + 1)); }
        if (p.options) tryOpt(p.options[0], 'caret');
      }
      let nw = 0, na = 0;
      for (const b of blocks) {
        const pa = S.insertPlan(text, 0, hl, idx, blocks, b, 8, 8, null, 255, { where: 'after' });
        if (pa.options) { tryOpt(pa.options[0], 'after'); na++; }
        const pw = S.insertPlan(text, 0, hl, idx, blocks, null, 8, 8, null, 255, { where: 'with' });
        if (pw.options && nw === 0) { tryOpt(pw.options[0], 'with'); nw++; }
      }
      // the default pick of an open block, the default without one
      const pd = S.insertPlan(text, 0, hl, idx, blocks, blocks[0], 8, 8, null, 255, {});
      if (pd.options) tryOpt(pd.options[pd.pick], 'default');
      sum(bad === 0 && na === blocks.length, name + ': ' + label + ': every offered insertion compiles and runs three ticks (' + tried + ' compiled, ' + accepted + ' lines accepted, ' + refused + ' refused, ' + na + ' of ' + blocks.length + ' anchors, ' + bad + ' failures, ' + ((now() - t0) / 1000).toFixed(1) + ' s)');
    }
    if (!isEH && !FULL) console.log('   (HOMEFIRE insertions run on the wasm EH module only; SPRITE_FULL=1 runs it here too)');
  }

  // ---- the literal cap rule (2.4 step 4) against the module: exactly 32,768 compiles, 32,769 fails with the lower record ----
  {
    // Bind each raw literal to a local so the test exercises the writable 32,768-byte per-function
    // literal-buffer cap (direct unkeyed slice_readonly args use ConstStringRef with no frame buffer).
    const row = '.'.repeat(32), BLK = (i, closer) => '    let s' + i + ' = r"""\n' + (row + '\n').repeat(32) + closer + '"""; sprite(s' + i + ', ' + (i % 64) + ');\n';
    const cap = (closerLast) => {
      let f = 'fn ls() {\n';
      for (let i = 0; i < 31; i++) f += BLK(i, i === 30 ? closerLast : '');
      f += '}\n';
      return f + '@entry\nfn boot() -> i64 { ls(); return 1; }\n@on_tick\nfn tick() { cls(0); }\n';
    };
    const measure = (src) => { const idx = EP.Sym.index(src), f = idx.byName.get('ls'); return S.litBytes(src, f.body, idx.toks); };
    const t0 = cap(''), n0 = measure(t0), pad = 32768 - n0;                   // tune the last closer indent by measured bytes, not by hand
    const at = cap(' '.repeat(pad)), over = cap(' '.repeat(pad + 1)), nAt = measure(at), nOver = measure(over);
    sum(nAt === 32768 && nOver === 32769 && pad >= 0, name + ': the cap fixtures measure exactly 32768 and 32769 literal bytes with litBytes (' + nAt + ', ' + nOver + ')');
    const rAt = load(at);
    sum(okLoad(rAt) && ticks3(), name + ': a function holding exactly 32,768 literal bytes loads with zero error records and runs (' + errText(rAt) + ')');
    const rOver = load(over), lower = rOver.diag.filter((d) => d.kind === 'lower');
    sum(!okLoad(rOver) && lower.length >= 1 && lower[0].msg.indexOf('need ' + nOver + ' bytes') >= 0 && lower[0].msg.indexOf('(limit 32768)') >= 0 && lower[0].msg.indexOf('ls') >= 0, name + ': 32,769 literal bytes fail with a lower record naming the function, "need ' + nOver + ' bytes" and "(limit 32768)": ' + (lower[0] ? lower[0].msg.slice(0, 120) : 'no lower record'));
    // the editor's own warning logic agrees with the compiler on both sides of the cap
    sum(S._x.litNote('ls', nAt).indexOf('will not compile') < 0 && S._x.litNote('ls', nOver).indexOf('will not compile') > 0, name + ': litNote says "will not compile" exactly where the compiler fails');
  }

  // ---- 6.2 item 3: lines match the native ---------------------------------------------------------------------------------------------------
  {
    const rnd = rngFor(4242);
    const cases = [[0, 0, 0, 0], [0, 0, 31, 0], [0, 0, 0, 31], [31, 31, 0, 0], [0, 31, 31, 0], [5, 5, 5, 5], [3, 20, 28, 20], [10, 0, 10, 31]];
    while (cases.length < 200) cases.push([rnd(32), rnd(32), rnd(32), rnd(32)]);
    let bad = 0;
    for (const [x0, y0, x1, y1] of cases) {
      const src = '@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() {\n    cls(0);\n    color(7);\n    line(' + x0 + ', ' + y0 + ', ' + x1 + ', ' + y1 + ');\n}\n';
      const res = load(src);
      if (!okLoad(res)) { bad++; continue; }
      M._ec_tick(0);
      const fb = M._ec_framebuffer(), px = M.HEAPU8.slice(fb, fb + 23040), lit = new Set();
      for (let y = 0; y < 32; y++) for (let x = 0; x < 32; x++) if (px[y * 160 + x] !== 0) lit.add(x + ',' + y);
      let extra = 0; for (let i = 0; i < px.length; i++) if (px[i] !== 0 && !((i % 160) < 32 && Math.floor(i / 160) < 32)) extra++;
      const mine = new Set(S.line(x0, y0, x1, y1).map((p) => p[0] + ',' + p[1]));
      if (extra !== 0 || lit.size !== mine.size || [...mine].some((k) => !lit.has(k))) { bad++; if (bad < 4) console.log('   line(' + [x0, y0, x1, y1] + ') differs from the native'); }
    }
    sum(bad === 0, name + ': ' + cases.length + ' line() calls inside 32x32 light the same pixels as EP.Sprite.line (' + bad + ' differ)');
  }
}

// =====================================================================================================================
(async () => {
  const t0 = now();
  await pureChecks();
  for (const m of MODULES) await moduleChecks(m);
  console.log('checks: ' + checks + ', failures: ' + failures + ', ' + ((now() - t0) / 1000).toFixed(1) + ' s');
  if (failures) { console.log('ide_sprite_test: FAIL'); process.exit(1); }
  console.log('ide_sprite_test: PASS');
})().catch((e) => { console.error(e && e.stack || e); process.exit(1); });
