// The documents that go to a project together with the six files: whoever has only them must be able to believe them. Every game in docs/EMBER_WINDOW.md is compiled and played, its tables are
// compared with the header and the engine, the README's server is the tested file, and what the JavaScript examples import is there.
import fs from 'node:fs';
import path from 'node:path';
import { api, module, text, ROOT, DIST } from './data.mjs';

const guide = () => fs.readFileSync(path.join(ROOT, 'docs', 'EMBER_WINDOW.md'), 'utf8').replace(/\r\n/g, '\n');
const blocks = (doc, language) => [...doc.matchAll(new RegExp('^```' + language + '\\n([\\s\\S]*?)^```$', 'gm'))].map((m) => m[1]);
const listed = (header, name) => { const from = header.indexOf('#define ' + name), rows = header.slice(from).split('\n'); let n = 0; while (rows[n].endsWith('\\')) n++; return rows.slice(0, n + 1).join('\n'); };

function gameProblems(engine, doc) {
  const bad = [], games = blocks(doc, 'ember').filter((b) => /@on_step fn \w+\(\) *\{ *(\n|[^ }])/.test(b));
  if (games.length < 3) bad.push('only ' + games.length + ' games in the guide');
  for (const source of games) {
    const name = source.trim().split('\n')[0];
    try {
      const run = engine.start({ source, seed: 3, sound: true });
      for (let i = 0; i < 700 && run.status() === 0; i++) { run.step({ keys: i % 90 < 45 ? [api.KEYS.ArrowRight, api.KEYS.KeyX] : [api.KEYS.ArrowUp], buttons: i % 40 === 0 ? 1 : 0, focused: true }); if (i % 50 === 0) run.draw(128, 320, 180); }
      if (run.status() !== 0 && run.status() !== 1) bad.push(`${name}: status ${run.status()}`);
      for (const d of run.diagnostics()) bad.push(`${name}: ${d.kind} ${d.line}: ${d.text}`);
      run.destroy();
    } catch (e) { bad.push(`${name}: ${e.message}`); }
  }
  return bad;
}

function tableProblems(engine, doc, header) {
  const bad = [];
  // the keys and the other constants: all of them, and none that is not there
  const real = [...listed(header, 'EW_KEY_LIST').matchAll(/"(KEY_\w+)"/g), ...listed(header, 'EW_CONST_LIST').matchAll(/X\("(\w+)"/g)].map((m) => m[1]), said = new Set(doc.match(/\b(KEY|MOUSE|VIEW|FLIP)_[A-Z0-9_]*[A-Z0-9]\b/g));
  if (real.length < 90) bad.push('the header gives only ' + real.length + ' constants');
  for (const k of real) if (!said.has(k)) bad.push(k + ' is not in the guide');
  for (const k of said) if (!real.includes(k)) bad.push(k + ' is in the guide and not in the engine');
  // every function of the host
  for (const m of listed(header, 'EW_NATIVE_LIST').matchAll(/X\("(\w+)"/g)) if (!new RegExp('`[^`\n]*\\b' + m[1] + '\\b').test(doc)) bad.push(m[1] + '() is not in the guide');
  // the mathematics: what is named exists
  const maths = [...doc.slice(doc.indexOf('## 13.')).matchAll(/`([a-z0-9_]+)(?:\([^`]*\))?`/g)].map((m) => m[1]).filter((n) => n !== 'f64' && n !== 'f32' && n !== 'turn');
  if (maths.length < 40) bad.push('only ' + maths.length + ' functions in section 13');
  for (const n of maths) { let e; try { engine.start({ source: `@on_step fn t() { ${n}(); }`, seed: 1 }).destroy(); e = ''; } catch (x) { e = x.message; } if (/unknown function/.test(e)) bad.push(n + ' is in the guide and not in the engine'); }
  // the sixteen colours
  const run = engine.start({ source: '@entry fn e() { sprite("0123456789abcdef", 0); }\n@on_step fn t() { }', seed: 1 }), px = Buffer.from(run.sprites()[0].pixels).toString('hex').match(/.{8}/g).map((c) => c.slice(0, 6)); run.destroy();
  const table = [...doc.matchAll(/^ *\|((?: `[0-9a-f]{6}` \|){8})$/gm)].flatMap((m) => m[1].match(/[0-9a-f]{6}/g));
  if (table.join() !== px.join()) bad.push('the colours are ' + px.join(' ') + ', the guide says ' + table.join(' '));
  return bad;
}

// sentences of section 10 that no example shows: [source of @on_step, what comes of it: a result, or a part of the message]
const SAID = [
  ['result(0, -7 / 2 * 10 + -7 % 3);', -31], ['result(0, 9223372036854775807 + 1 < 0 ? 1 : 0);', 1], ['let n = 1; if (n) { }', 'bool'], ['result(0, 1 + 1.5);', 'as '], ['let m = 1; m = 2;', 'let mut'],
  ['push(xs, 5); xs[0] = f();', 'local first'], ['push(xs, 5); insert(xs, 0, 7); push(xs, 9); remove(xs, 1); result(0, xs[0] * 10 + xs[1] + len(xs));', 81], ['result(0, m[4]);', 'has no key 4'], ['m[4] += 1;', 'has no key 4'], ['m[4] = 2; m[4] += 1; m[5] = 1; let mut n = 0; for (k, v in m) { n += k * v; } result(0, n);', 17],
  ['push(xs, 5); grow(xs); result(0, len(xs));', 2], ['result(0, late);', 6], ['result(0, len("score "));', 6], ['result(0, 1 / (step() - step()));', 'zero'], ['let a = new S { n: 1 };', 'new'], ['push(ss, S { n: 1 }); for (s in ss) { let mut c = s; c.n = 9; } result(0, ss[0].n);', 1], ['pop(xs);', 'empty'],
];
function saidProblems(engine, list) {
  const bad = [];
  for (const [body, want] of list) {
    const source = `global xs: i64[..]; global m: map[i64]i64; global ss: S[..];\nfn f() -> i64 { return 3; }\nfn grow(l: i64[..]) { push(l, 1); }\n@on_step fn t() { ${body} }\nglobal late: i64 = 6; struct S { n: i64; }`;
    let got; try { const run = engine.start({ source, seed: 1 }); run.step(); got = run.status() === 0 ? run.results()[0] : run.diagnostics().map((d) => d.text).join(' '); run.destroy(); } catch (e) { got = e.message; }
    if (typeof want === 'number' ? got !== want : !String(got).includes(want)) bad.push(`${body} gives ${got}, wanted ${want}`);
  }
  return bad;
}

async function scriptProblems(docs) {
  const bad = [], there = { './ember_window.mjs': Object.keys(api), './ember_window_host.mjs': ['mountHost', 'viewBox', 'toLogical', 'planFrame'], './check_run.mjs': ['runChecker'] };
  for (const [name, doc] of Object.entries(docs)) for (const block of [...blocks(doc, 'js'), ...blocks(doc, 'html')]) for (const m of block.matchAll(/^\s*import\s*\{([^}]*)\}\s*from\s*'(\.[^']+)';/gm))
    for (const n of m[1].split(',').map((x) => x.trim())) if (!there[m[2]] || !there[m[2]].includes(n)) bad.push(`${name}: import { ${n} } from '${m[2]}'`);
  return bad;
}

export async function docsTests(s) {
  const engine = await api.createEngine({ module }), doc = guide(), header = text('core/ember_window.hpp').replace(/\r\n/g, '\n'), readme = text('README.md').replace(/\r\n/g, '\n'), host = text('host/README.md').replace(/\r\n/g, '\n');
  s.eq(gameProblems(engine, doc), [], 'every game in docs/EMBER_WINDOW.md compiles, plays and draws without a warning');
  s.control(gameProblems(engine, doc.replace('let before = get(seen, kind, 0);', 'let before = seen[kind];').replace('lead   0...2', 'lead   z...2')), 'the guide: a key that is not there, a tune that cannot be read');
  s.eq(tableProblems(engine, doc, header), [], 'the guide names every key, constant and function of the engine and no other; its sixteen colours are the engine\'s');
  s.control(tableProblems(engine, doc.replaceAll('KEY_PAD_7', 'KEY_PAD_77').replaceAll('music_duck', 'music_dock').replace('4b9bc9', '4b9bc8').replace('`hypot_f64`', '`hipot_f64`'), header).length >= 5 ? ['found'] : [], 'the guide: a wrong key, function and colour');
  s.eq(saidProblems(engine, SAID), [], 'what section 10 says of numbers, lists, maps and structs is so');
  s.control(saidProblems(engine, [['result(0, -7 / 2);', -4]]), 'the guide: a wrong sentence');
  s.eq(blocks(doc, 'ember')[1], text('tests/native/first_game.ember').replace(/\r\n/g, '\n').replace(/^\/\/.*\n/, ''), 'the first game of the guide is the one the native tests play');
  s.ok(readme.includes('```js\n' + text('sample/check_run.mjs').replace(/\r\n/g, '\n') + '```'), 'the server in the README is window/sample/check_run.mjs, letter for letter');
  s.eq(await scriptProblems({ README: readme, 'host/README': host, guide: doc }), [], 'what the JavaScript of the documents imports is there');
  s.control(await scriptProblems({ README: readme.replace('EmberWindowError }', 'WindowError }') }), 'the documents: an import that is not there');
  s.eq(fs.readdirSync(DIST).sort(), ['build.json', 'ember_window.d.mts', 'ember_window.mjs', 'ember_window.wasm', 'ember_window_compile.d.mts', 'ember_window_compile.mjs', 'ember_window_compile.wasm', 'ember_window_host.d.mts', 'ember_window_host.mjs'], 'dist holds the six files the README names, and the three that compile a game');
}
