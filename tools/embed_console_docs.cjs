#!/usr/bin/env node
// embed_console_docs.cjs [--check] [REPO]
// Writes web/console/ide_docs_data.js from every page under docs/guide/ (spec 2.13.7), so the Docs panel can show the
// whole language guide with no network. With --check it compares instead: exit 1 when the file is stale, 2 when a table
// or a guide page is wrong. Node only, no dependencies. The output is pure ASCII: every character above 0x7e is
// written as \uXXXX. When it is require()d it runs nothing and exports build(repo), fnv32, labelOf, groupOf, APPLIES
// and TOPICS (console/tests/ide_logic_test.cjs uses them).
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const REL_OUT = 'web/console/ide_docs_data.js';
const MAX_BYTES = 344064;
const GATE3 = /alert\(|confirm\(|prompt\(|window\.open\(|insertAdjacentHTML|outerHTML *=|document\.write|eval\(|new Function/;

// ---- the tables (spec 2.13.8; ASCII only) --------------------------------------------------------------------------
// APPLIES: one row per page note (id null) or section note. s is none (not in a cart), some (applies in part), swap
// (works after the swaps named) or stale (the guide disagrees with the compiler front end the console shares).
// If the tool stops naming a page or heading, re-read that page and update the row here.
const APPLIES = [
  {"page": "00-index.md", "id": null, "s": "some", "note": "the language pages apply, with the corrections noted on each page. Of the standard extension API only the math functions exist; the console natives are on the Ember Pocket page. Of the features the staleness notice lists, for-each, match, enums, try/catch/throw, constexpr fn, static_assert, namespaces, lambdas and fn(Args) -> Ret handles work; yield and cross-module handles do not."},
  {"page": "01-getting-started.md", "id": null, "s": "swap", "note": "fn main never runs and print_* does not exist. Put setup in @entry and per-frame code in @on_tick, and return 1 from @entry (0 or less means the cart does not start). Print with trace(\"text\") and tracen(n) (shown in the Log panel) or draw with text, num and numz."},
  {"page": "10-language/10-types.md", "id": null, "s": "some", "note": "primitives, structs, fixed arrays and slices apply; there are no string values and no handle types."},
  {"page": "10-language/10-types.md", "id": null, "s": "stale", "note": "integer suffixes (3u, 0xFFu8) do not compile: write 3 as u32. let small: i8 = -12; is rejected: write -12 as i8 (a positive literal narrows by itself)."},
  {"page": "10-language/10-types.md", "id": "doc-slices", "s": "some", "note": "a slice cannot be a mutable global (Ember Pocket page, section 10)."},
  {"page": "10-language/10-types.md", "id": "doc-string-literals-and-the-string-handle", "s": "some", "note": "a string literal becomes u8[] when passed to a native, as in text(\"HI\"); let s: string = \"x\" and f-strings do not compile. Backslash continuation and raw strings work when passed as u8[]."},
  {"page": "10-language/10-types.md", "id": "doc-opaque-handle-types", "s": "none", "note": "there are no vec2, vec3, vec4, quat, mat4, string or array handles."},
  {"page": "10-language/10-types.md", "id": "doc-type-summary", "s": "some", "note": "the string, vector and matrix, and array handle rows do not apply."},
  {"page": "10-language/20-declarations.md", "id": null, "s": "some", "note": "fn, struct, global, let, mut, auto, const and default parameters apply. Examples that print use a host print native: use trace(\"text\")."},
  {"page": "10-language/20-declarations.md", "id": null, "s": "stale", "note": "an array size must be an integer literal: u8[SIZE] with a const SIZE does not parse."},
  {"page": "10-language/20-declarations.md", "id": "doc-globals", "s": "some", "note": "a global or top-level const initialized from another const (SPEED * 2) or from sizeof or offsetof reads 0; literals and literal arithmetic work. A hot swap keeps the value of every global."},
  {"page": "10-language/20-declarations.md", "id": "doc-type-inference-defaults-for-string-literals", "s": "none", "note": "there is no string type; a string literal with no declared type is u8[]."},
  {"page": "10-language/20-declarations.md", "id": "doc-annotations", "s": "some", "note": "@entry runs once at start, and the cart does not start when it returns 0 or less; @on_tick runs every frame and @on_reload after every hot swap; @event is accepted but never called; @obf_keyed does not compile; the natives in the built-in example do not exist."},
  {"page": "10-language/30-statements.md", "id": null, "s": "some", "note": "every statement here works, and for (x in slice) works too. The examples print with host print natives: use tracen(n) and trace(\"text\")."},
  {"page": "10-language/30-statements.md", "id": "doc-fallthrough-is-real-and-is-not-checked", "s": "stale", "note": "a non-empty case that does not end in break, continue or return is a compile error, a final default included. Stacked empty labels (case 2: case 3:) are fine."},
  {"page": "10-language/40-expressions-operators.md", "id": null, "s": "some", "note": "most operators apply. Examples that print use a host print native: use tracen(n)."},
  {"page": "10-language/40-expressions-operators.md", "id": null, "s": "stale", "note": "integer suffixes (3u, 0xFFu8) do not compile: write 3 as u32."},
  {"page": "10-language/40-expressions-operators.md", "id": "doc-arithmetic-operators", "s": "some", "note": "i64 and i32 overflow wraps silently instead of trapping; integer division by zero traps."},
  {"page": "10-language/40-expressions-operators.md", "id": "doc-casts-and-implicit-widening", "s": "stale", "note": "casts between integers and bool are rejected: write b ? 1 : 0 and n != 0. let x: i32 = -1; is rejected: write -1 as i32."},
  {"page": "10-language/40-expressions-operators.md", "id": "doc-field-access", "s": "stale", "note": "a mut parameter (fn f(mut p: Point)) does not parse; parameters can be assigned without it."},
  {"page": "10-language/40-expressions-operators.md", "id": "doc-method-call-sugar", "s": "stale", "note": "the sugar works only on natives (k.abs_i64(), f.sqrt()), not on your own functions."},
  {"page": "10-language/40-expressions-operators.md", "id": "doc-view-syntax-array-to-slice", "s": "stale", "note": "slice_length does not exist: use for (x in s) or pass the length."},
  {"page": "10-language/40-expressions-operators.md", "id": "doc-sizeof-and-offsetof", "s": "some", "note": "a top-level const set to sizeof or offsetof reads 0; inside a function the values are right."},
  {"page": "10-language/40-expressions-operators.md", "id": "doc-operator-overloading", "s": "none", "note": "no type registers operators."},
  {"page": "10-language/40-expressions-operators.md", "id": "doc-string-concatenation", "s": "none", "note": "there are no string values. Draw the pieces: text(\"HP \"); num(hp);"},
  {"page": "10-language/40-expressions-operators.md", "id": "doc-f-string-interpolation", "s": "none", "note": "f-strings do not compile. Draw the pieces: text(\"HP \"); num(hp);"},
  {"page": "10-language/50-gotchas.md", "id": null, "s": "some", "note": "most of these hold in a cart; there are no handle types and no operator overloads."},
  {"page": "10-language/50-gotchas.md", "id": "doc-indexing-is-bounds-checked-at-runtime", "s": "stale", "note": "buf[10] in the example below does not compile: a literal index past the end of a fixed array is a compile error. An index held in a variable or a named const is checked at run time and traps when it is out of range."},
  {"page": "10-language/50-gotchas.md", "id": "doc-handle-types-are-opaque", "s": "none", "note": "there are no handle types."},
  {"page": "10-language/50-gotchas.md", "id": "doc-switch-falls-through-just-like-c-with-no-compile-time-check", "s": "stale", "note": "implicit fallthrough is a compile error: end each non-empty case with break, continue or return."},
  {"page": "10-language/50-gotchas.md", "id": "doc-operator-overloads-resolve-statically", "s": "none", "note": "there are no string values and no operator overloads."},
  {"page": "10-language/50-gotchas.md", "id": "doc-no-implicit-int-to-bool", "s": "stale", "note": "there is no explicit as bool cast either: write n != 0."},
  {"page": "20-api/00-overview.md", "id": null, "s": "some", "note": "of this API only the math functions exist, and there are more of them than these pages list (Ember Pocket page, section 3). I/O, assertions, strings, vectors and arrays do not exist."},
  {"page": "20-api/00-overview.md", "id": "doc-naming-conventions", "s": "stale", "note": "the example assigns to an immutable let, which does not compile: declare total and i with let mut."},
  {"page": "20-api/10-io-debug.md", "id": null, "s": "none", "note": "none of these natives exist. Print with trace(\"text\") and tracen(n) (shown in the Log panel), or draw with text, num and numz."},
  {"page": "20-api/20-assertions.md", "id": null, "s": "none", "note": "none of these assertion natives exist. Check by hand: if (a != b) { trace(\"FAIL\"); tracen(a); }"},
  {"page": "20-api/30-strings.md", "id": null, "s": "none", "note": "there are no string values, no string_* natives, no fmt1..fmt4 and no string + or ==. Pass a literal straight to a native: text(\"SCORE \"); num(score);"},
  {"page": "20-api/40-math-vectors.md", "id": null, "s": "some", "note": "only Scalar Math applies, and carts have more math natives than it lists (Ember Pocket page, section 3). vec2, vec3, vec4, quat and mat4 do not exist."},
  {"page": "20-api/40-math-vectors.md", "id": "doc-the-times-operator-distinction", "s": "none", "note": "there are no quat or mat4 values."},
  {"page": "20-api/40-math-vectors.md", "id": "doc-scalar-math", "s": "some", "note": "the two host-specific entries at the end of the table do not exist; clamp_i64 and clamp_f64 do."},
  {"page": "20-api/40-math-vectors.md", "id": "doc-vec2", "s": "none", "note": "there is no vec2 type."},
  {"page": "20-api/40-math-vectors.md", "id": "doc-vec3", "s": "none", "note": "there is no vec3 type."},
  {"page": "20-api/40-math-vectors.md", "id": "doc-vec4", "s": "none", "note": "there is no vec4 type."},
  {"page": "20-api/40-math-vectors.md", "id": "doc-quat", "s": "none", "note": "there is no quat type."},
  {"page": "20-api/40-math-vectors.md", "id": "doc-mat4", "s": "none", "note": "there is no mat4 type."},
  {"page": "20-api/50-arrays.md", "id": null, "s": "none", "note": "there are no array handles. Use fixed arrays (T[N]) and pools of structs (Ember Pocket page, section 10)."},
  {"page": "30-examples/10-fibonacci.md", "id": null, "s": "swap", "note": "runs after four swaps: fn main -> @entry, the final return 0 of main -> return 1 (0 or less means the cart does not start; the helpers keep their return 0), print_i64(n) -> tracen(n), and each assertion call -> if (a != b) { trace(\"FAIL\"); tracen(a); }."},
  {"page": "30-examples/20-vector-math.md", "id": null, "s": "none", "note": "every example uses vec3, vec4, quat, mat4 or an assertion native, and none of them exist here."},
  {"page": "30-examples/50-bubble-sort.md", "id": null, "s": "swap", "note": "runs after three swaps: fn main -> @entry, the final return 0 of main -> return 1 (0 or less means the cart does not start; is_sorted keeps its return 0), and each assertion call -> if (a != b) { trace(\"FAIL\"); tracen(a); }."}
];

// TOPICS: a word -> <page>#<heading id>, for the editor's go to definition on keywords (4.E.10).
const TOPICS = {
  "bool": "10-language/10-types.md#doc-primitive-types",
  "i8": "10-language/10-types.md#doc-primitive-types",
  "i16": "10-language/10-types.md#doc-primitive-types",
  "i32": "10-language/10-types.md#doc-primitive-types",
  "i64": "10-language/10-types.md#doc-primitive-types",
  "u8": "10-language/10-types.md#doc-primitive-types",
  "u16": "10-language/10-types.md#doc-primitive-types",
  "u32": "10-language/10-types.md#doc-primitive-types",
  "u64": "10-language/10-types.md#doc-primitive-types",
  "f32": "10-language/10-types.md#doc-primitive-types",
  "f64": "10-language/10-types.md#doc-primitive-types",
  "void": "10-language/10-types.md#doc-primitive-types",
  "true": "10-language/10-types.md#doc-primitive-types",
  "false": "10-language/10-types.md#doc-primitive-types",
  "fn": "10-language/20-declarations.md#doc-functions-fn",
  "struct": "10-language/20-declarations.md#doc-structs",
  "global": "10-language/20-declarations.md#doc-globals",
  "let": "10-language/20-declarations.md#doc-locals-let-mut-const",
  "mut": "10-language/20-declarations.md#doc-locals-let-mut-const",
  "auto": "10-language/20-declarations.md#doc-locals-let-mut-const",
  "const": "10-language/20-declarations.md#doc-locals-let-mut-const",
  "if": "10-language/30-statements.md#doc-if--else",
  "else": "10-language/30-statements.md#doc-if--else",
  "while": "10-language/30-statements.md#doc-while",
  "do": "10-language/30-statements.md#doc-do-while",
  "for": "10-language/30-statements.md#doc-for",
  "in": "10-language/30-statements.md#doc-for",
  "switch": "10-language/30-statements.md#doc-switch",
  "case": "10-language/30-statements.md#doc-switch",
  "default": "10-language/30-statements.md#doc-switch",
  "break": "10-language/30-statements.md#doc-break-and-continue",
  "continue": "10-language/30-statements.md#doc-break-and-continue",
  "return": "10-language/30-statements.md#doc-return",
  "defer": "10-language/30-statements.md#doc-defer",
  "as": "10-language/40-expressions-operators.md#doc-casts-and-implicit-widening",
  "sizeof": "10-language/40-expressions-operators.md#doc-sizeof-and-offsetof",
  "offsetof": "10-language/40-expressions-operators.md#doc-sizeof-and-offsetof",
  "enum": "40-console/00-ember-pocket.md#doc-10-language-tips-for-carts",
  "match": "10-language/30-statements.md#doc-match",
  "yield": "40-console/00-ember-pocket.md#doc-10-language-tips-for-carts",
  "@entry": "40-console/00-ember-pocket.md#doc-1-the-shape-of-a-cart",
  "@on_tick": "40-console/00-ember-pocket.md#doc-1-the-shape-of-a-cart",
  "@on_reload": "40-console/00-ember-pocket.md#doc-1-the-shape-of-a-cart",
  "@event": "10-language/20-declarations.md#doc-built-in-annotations",
  "music": "40-console/10-dynamic-audio.md#doc-2-writing-a-tune-music",
  "music_lane": "40-console/10-dynamic-audio.md#doc-5-runtime-game-state-control",
  "music_filter": "40-console/10-dynamic-audio.md#doc-5-runtime-game-state-control",
  "music_tempo": "40-console/10-dynamic-audio.md#doc-5-runtime-game-state-control",
  "music_transpose": "40-console/10-dynamic-audio.md#doc-5-runtime-game-state-control",
  "music_vary": "40-console/10-dynamic-audio.md#doc-3-procedural-variation-vary",
  "music_section": "40-console/10-dynamic-audio.md#doc-4-multi-section-tunes-section-and-order",
  "music_queue": "40-console/10-dynamic-audio.md#doc-5-runtime-game-state-control",
  "music_cue": "40-console/10-dynamic-audio.md#doc-5-runtime-game-state-control",
  "music_duck": "40-console/10-dynamic-audio.md#doc-5-runtime-game-state-control",
  "runtime_version": "40-console/12-cart-market.md#doc-2-cart-headers-versioning--runtimeversion",
  "runtime_draw_version": "40-console/12-cart-market.md#doc-2-cart-headers-versioning--runtimeversion",
  "lb_available": "40-console/12-cart-market.md#doc-8-global-scoreboard-api-lb",
  "lb_status": "40-console/12-cart-market.md#doc-8-global-scoreboard-api-lb",
  "lb_board": "40-console/12-cart-market.md#doc-8-global-scoreboard-api-lb",
  "lb_fetch": "40-console/12-cart-market.md#doc-8-global-scoreboard-api-lb",
  "lb_submit": "40-console/12-cart-market.md#doc-8-global-scoreboard-api-lb",
  "lb_count": "40-console/12-cart-market.md#doc-8-global-scoreboard-api-lb",
  "lb_rank": "40-console/12-cart-market.md#doc-8-global-scoreboard-api-lb",
  "lb_score": "40-console/12-cart-market.md#doc-8-global-scoreboard-api-lb",
  "lb_draw_name": "40-console/12-cart-market.md#doc-8-global-scoreboard-api-lb",
  "lb_name_char": "40-console/12-cart-market.md#doc-8-global-scoreboard-api-lb",
  "lb_my_rank": "40-console/12-cart-market.md#doc-8-global-scoreboard-api-lb"
};

// SECTIONS: the guide's navigation, in order. The console pages come first; what the console does not run sits in the last
// section, which the Docs panel folds. Every page must be named here exactly once.
const SECTIONS = [
  { name: 'Ember Pocket', pages: ['40-console/00-ember-pocket.md', '40-console/10-dynamic-audio.md', '40-console/11-tilemap-editor.md', '40-console/12-cart-market.md', '40-console/20-gpu-shaders.md'] },
  { name: 'Language', pages: ['10-language/10-types.md', '10-language/20-declarations.md', '10-language/30-statements.md', '10-language/40-expressions-operators.md', '10-language/50-gotchas.md'] },
  { name: 'Examples', pages: ['30-examples/10-fibonacci.md', '30-examples/50-bubble-sort.md'] },
  { name: 'Ember outside the console', folded: true, pages: ['00-index.md', '01-getting-started.md', '20-api/00-overview.md', '20-api/10-io-debug.md', '20-api/20-assertions.md', '20-api/30-strings.md', '20-api/40-math-vectors.md', '20-api/50-arrays.md', '30-examples/20-vector-math.md'] }
];
// TITLES: a page title the first heading does not give (the heading is the title otherwise)
const TITLES = {
  '30-examples/10-fibonacci.md': 'Fibonacci',
  '40-console/00-ember-pocket.md': 'Ember Pocket',
  '40-console/10-dynamic-audio.md': 'Dynamic Audio & Music',
  '40-console/11-tilemap-editor.md': 'Visual Tilemap Editor',
  '40-console/12-cart-market.md': 'Cart Market & Signing',
  '40-console/20-gpu-shaders.md': 'GPU Shaders'
};

// ---- helpers -------------------------------------------------------------------------------------------------------
function fnv32(s) {
  let h = 0x811c9dc5;
  for (let i = 0; i < s.length; i++) {
    const c = s.charCodeAt(i);
    h ^= c & 0xff; h = Math.imul(h, 0x01000193) >>> 0;
    h ^= c >>> 8; h = Math.imul(h, 0x01000193) >>> 0;
  }
  return (h >>> 0).toString(16).padStart(8, '0');
}
function stripPrefix(s) { return s.replace(/^[0-9]+-(?=.)/, '').replace(/-/g, ' '); }
function labelOf(p) {
  let s = p.split('/').pop();
  const d = s.lastIndexOf('.');
  if (d >= 0) s = s.slice(0, d);
  return stripPrefix(s);
}
function groupOf(p) {
  const seg = p.split('/');
  return seg.length < 2 ? '' : stripPrefix(seg[seg.length - 2]).toUpperCase();
}
function aj(v) {
  return JSON.stringify(v).replace(/[\u007f-\uffff]/g, (c) => '\\u' + c.charCodeAt(0).toString(16).padStart(4, '0'));
}
function walk(dir, rel) {
  let out = [];
  for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
    if (e.name.startsWith('.')) continue;
    const r = rel ? rel + '/' + e.name : e.name;
    if (e.isDirectory()) out = out.concat(walk(path.join(dir, e.name), r));
    else if (e.isFile() && e.name.endsWith('.md')) out.push(r);
  }
  return out;
}
function headingIds(blocks, into) {
  for (const b of blocks) {
    if (b.k === 'h') into.add(b.id);
    else if (b.k === 'quote') headingIds(b.blocks, into);
  }
  return into;
}

// build(repo) -> { out, data, notes }. It never writes, prints or exits: every exit-2 condition throws an Error whose
// message is the exit-2 text.
function build(repo) {
  const root = path.join(repo, 'docs', 'guide');
  let paths = [];
  try { paths = walk(root, ''); } catch (e) { paths = []; }
  if (!paths.length) throw new Error('embed_console_docs: no pages under docs/guide');
  paths.sort((a, b) => Buffer.compare(Buffer.from(a), Buffer.from(b)));
  const notes = [];
  const pages = paths.map((p) => {
    let t = fs.readFileSync(path.join(root, p), 'utf8');
    if (t.charCodeAt(0) === 0xfeff) t = t.slice(1);
    t = t.replace(/\r\n?/g, '\n');
    const h1 = /^# +(.+?)\s*$/m.exec(t);
    return { path: p, label: labelOf(p), group: groupOf(p), title: TITLES[p] || (h1 ? h1[1] : labelOf(p)), text: t };
  });
  const named = SECTIONS.reduce((a, s) => a.concat(s.pages), []);
  if (named.slice().sort().join('\n') !== paths.slice().sort().join('\n')) throw new Error('embed_console_docs: SECTIONS must name every guide page exactly once');
  if (pages.some((p) => /[^\x20-\x7e]/.test(p.title))) throw new Error('embed_console_docs: a page title is not ASCII');
  const ctx = vm.createContext({ window: {} });
  vm.runInContext(fs.readFileSync(path.join(repo, 'web', 'console', 'ide_md.js'), 'utf8'), ctx, { filename: 'ide_md.js' });
  const Md = ctx.window.EP.Md;
  const ids = {};
  for (const p of pages) ids[p.path] = headingIds(Md.parse(p.text), new Set());
  const tableStrings = [];
  for (const r of APPLIES) tableStrings.push(String(r.page), String(r.id), r.s, r.note);
  for (const w of Object.keys(TOPICS)) tableStrings.push(w, TOPICS[w]);
  if (tableStrings.some((v) => /[^\x20-\x7e]/.test(v))) throw new Error('embed_console_docs: a table string is not ASCII');
  const appl = {};
  for (const r of APPLIES) {
    if (!ids[r.page] || (r.id !== null && !ids[r.page].has(r.id))) {
      throw new Error('embed_console_docs: applicability ' + r.page + (r.id !== null ? '#' + r.id : '') + ' matches no heading');
    }
    const a = appl[r.page] = appl[r.page] || { notes: [], sections: [] };
    if (r.id === null) a.notes.push({ s: r.s, note: r.note }); else a.sections.push({ id: r.id, s: r.s, note: r.note });
  }
  for (const p of pages) if (!appl[p.path]) notes.push('note: no applicability rows for ' + p.path);
  for (const w of Object.keys(TOPICS)) {
    const t = TOPICS[w], k = t.indexOf('#'), pg = t.slice(0, k), id = t.slice(k + 1);
    if (k < 0 || !ids[pg] || !ids[pg].has(id)) throw new Error('embed_console_docs: topic ' + w + ' -> ' + t + ' matches no heading');
  }
  // gate 3 of tools/check_console_web.sh scans the generated file like every page script (4.E.12)
  for (const p of pages) {
    const lines = p.text.split('\n');
    for (let i = 0; i < lines.length; i++) {
      if (GATE3.test(lines[i]) || lines[i].indexOf('innerHTML') >= 0) {
        throw new Error('embed_console_docs: ' + p.path + ' line ' + (i + 1) + ' would fail gate 3 of check_console_web.sh; reword that line of the guide');
      }
    }
  }
  const version = fnv32(pages.map((p) => p.path + '\u0000' + p.text + '\u0000').join(''));
  const home = paths.indexOf('40-console/00-ember-pocket.md') >= 0 ? '40-console/00-ember-pocket.md' : paths[0];
  const data = { version, root: 'docs/guide', home, topics: TOPICS, sections: SECTIONS, pages: pages.map((p) => ({ path: p.path, label: p.label, group: p.group, title: p.title, text: p.text, applies: appl[p.path] || null })) };
  const out = '// GENERATED by tools/embed_console_docs.cjs from docs/guide/**/*.md. Do not edit.\n' +
    '(function () { var EP = window.EP = window.EP || {}; EP.DOCS = {\n' +
    'version: ' + aj(data.version) + ',\nroot: ' + aj(data.root) + ',\nhome: ' + aj(data.home) + ',\ntopics: ' + aj(data.topics) + ',\nsections: ' + aj(data.sections) + ',\npages: [\n' +
    data.pages.map(aj).join(',\n') + '\n]\n}; })();\n';
  if (/[^\n\x20-\x7e]/.test(out)) throw new Error('embed_console_docs: the output holds a character that is not printable ASCII');
  const bytes = Buffer.byteLength(out);
  if (bytes > MAX_BYTES) throw new Error('embed_console_docs: output is ' + bytes + ' bytes, over the budget of 2.14 (336 KB, raised from 320 KB when the GPU shader guide page joined the guide)');
  return { out, data, notes };
}

module.exports = { build, fnv32, labelOf, groupOf, APPLIES, TOPICS, SECTIONS };

if (require.main === module) {
  const usage = () => { console.error('usage: embed_console_docs.cjs [--check] [REPO]'); process.exit(2); };
  let check = false, repo = null;
  for (const a of process.argv.slice(2)) {
    if (a === '--check') check = true;
    else if (a.startsWith('-')) usage();
    else if (repo === null) repo = a;
    else usage();
  }
  repo = path.resolve(repo === null ? path.join(__dirname, '..') : repo);
  const outPath = path.join(repo, REL_OUT);
  let r;
  try { r = build(repo); } catch (e) { console.error(String(e && e.message || e)); process.exit(2); }
  r.notes.forEach((n) => console.log(n));
  const n = r.data.pages.length;
  if (check) {
    let cur = null;
    try { cur = fs.readFileSync(outPath, 'utf8'); } catch (e) { cur = null; }
    if (cur !== r.out) { console.error('ide_docs_data.js is stale: run node tools/embed_console_docs.cjs'); process.exit(1); }
    console.log('ide_docs_data.js is current (' + n + ' pages, version ' + r.data.version + ')');
  } else {
    fs.mkdirSync(path.dirname(outPath), { recursive: true });
    fs.writeFileSync(outPath, r.out);
    console.log('wrote ' + REL_OUT + ' (' + n + ' pages, ' + Buffer.byteLength(r.out) + ' bytes, version ' + r.data.version + ')');
  }
}
