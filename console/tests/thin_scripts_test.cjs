#!/usr/bin/env node
// thin_scripts_test.cjs [REPO]: tools/pwa/thin_scripts.py takes the comments and the indentation out of the staged site's scripts and styles and nothing else.
//   1. small pieces whose every "/" and quote means something else, with the exact result;
//   2. every script and style of web/console/: none is refused, none has a comment line left, each is still a script, and each means the same: its syntax tree (read by the
//      acorn that comes with Emscripten, where there is one: EMSDK) or, without it, its words one by one by a second reader written here in another way;
//   3. controls: the obvious short way to do it (a regular expression) is found out by the same comparison, and so is one character changed.
// Node and python3. Prints `thin_scripts_test: PASS` or exits 1. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const { execFileSync, spawnSync } = require('child_process');
const tidy = require('../../tools/test_tmp/tidy.cjs');
const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const TOOL = path.join(REPO, 'tools', 'pwa', 'thin_scripts.py'), WEB = path.join(REPO, 'web', 'console');
const scratch = tidy.mk('thin_scripts_test-');
let fails = 0, checks = 0;
function check(c, m) { checks++; if (!c) { fails++; console.log('FAIL ' + m); } }
const thin = (name, text) => { const f = path.join(scratch, name); fs.writeFileSync(f, text); const r = spawnSync('python3', ['-I', TOOL, '--print', f], { encoding: 'utf8', maxBuffer: 1 << 26 }); return r.status === 0 ? r.stdout : 'REFUSED ' + (/Unsure: (.*)/.exec(r.stderr) || [])[1]; };

// ---- 1: small pieces ----
const B = '`', CASES = [
  ['a comment at the end of a line', 'let a = 1;   // one\nlet b = 2;\n', 'let a = 1;\nlet b = 2;\n'],
  ['comment lines and empty lines go, line breaks between statements stay', 'a\n\n  // x\n  /* y\n z */\nb()\n', 'a\nb()\n'],
  ['a comment between two words leaves a space', 'return/* x */a;\nvar/**/b', 'return a;\nvar b\n'],
  ['// in a text', 'f("http://x", \'//y\'); // z\n', 'f("http://x", \'//y\');\n'],
  ['quotes in a comment', "a(); // don't\nb(\"it's\");\n", "a();\nb(\"it's\");\n"],
  ['a regular expression with // in it', 'x = /https?:\\/\\//.test(u); // y\n', 'x = /https?:\\/\\//.test(u);\n'],
  ['a class with / and a quote in it', 'x = s.replace(/[/"\']/g, "/*"); /* y */ z\n', 'x = s.replace(/[/"\']/g, "/*"); z\n'],
  ['a division is no expression', 'x = a / b; // c / d\ny = (a) / 2 / c[1] / 3;\n', 'x = a / b;\ny = (a) / 2 / c[1] / 3;\n'],
  ['an expression after return and after (', 'return /a b/.exec(s)\n(/"/)\n', 'return /a b/.exec(s)\n(/"/)\n'],
  ['an expression divided', 'x = /a/ / 2; // "\n', 'x = /a/ / 2;\n'],
  ['a template keeps its spaces, lines and slashes', 'x = ' + B + '  a // b\n   /* c */ ${ y /* in */ + ' + B + 'n${ {a:1}.a }' + B + ' }  d\n' + B + ';   // e\n', 'x = ' + B + '  a // b\n   /* c */ ${ y + ' + B + 'n${ {a:1}.a }' + B + ' }  d\n' + B + ';\n'],
  ['an escaped quote and an escaped line end', 'x = "a\\"//b\\\n   c"; // d\n', 'x = "a\\"//b\\\n   c";\n'],
  ['two plus signs stay apart', 'a = b + +c; // +\na = b +/**/+c;\n', 'a = b + +c;\na = b + +c;\n'],
  ['what is not sure is refused: a / after a }', 'x = {} / 2;\n', 'REFUSED a "/" after a "}"'],
  ['and a text without an end', 'x = "abc\ny();\n', 'REFUSED a text without an end'],
];
CASES.forEach(([what, from, want], i) => { const got = thin('case' + i + '.js', from); check(got === want, what + ': ' + JSON.stringify(got) + ', wanted ' + JSON.stringify(want)); });
check(thin('a.css', '/* x */\n.a {\n  content: "/* y */";  /* z */\n  background: url(data:a/*b);\n\n}\n') === '.a {\ncontent: "/* y */";\nbackground: url(data:a/*b);\n}\n', 'a style: comments and indentation go, texts and addresses stay');

// ---- 2: the page's own files ----
let acorn = null;
for (const dir of [process.env.EMSDK, '/opt/emsdk'].filter(Boolean)) { try { acorn = require(path.join(dir, 'upstream', 'emscripten', 'node_modules', 'acorn')); break; } catch (e) { /* not there */ } }
const tree = (s) => JSON.stringify(acorn.parse(s, { ecmaVersion: 2022 }), (k, v) => k === 'start' || k === 'end' ? undefined : typeof v === 'bigint' ? String(v) : v instanceof RegExp ? String(v) : v);
// the second reader: one sticky expression per kind of word, with the breaks between lines as words of their own where a statement could end there
const KINDS = [/\/\/[^\n]*/y, /\/\*[\s\S]*?\*\//y, /"(?:[^"\\\n]|\\[\s\S])*"/y, /'(?:[^'\\\n]|\\[\s\S])*'/y, /[A-Za-z0-9_$]+/y, /\s+/y];
const REGEX = /\/(?![*/])(?:[^\\/[\n]|\\.|\[(?:[^\]\\\n]|\\.)*\])+\/[a-z]*/y;
function words(s) {
  const out = []; let i = 0, line = false, depth = 0; const open = [];
  const push = (w) => { if (line && out.length) out.push('\n'); line = false; out.push(w); };
  const inTemplate = () => { const a = i; for (;;) { const c = s[i]; if (c === undefined) throw new Error('template'); if (c === '\\') { i += 2; continue; } if (c === '`') { i++; push('T' + s.slice(a, i)); return; } if (c === '$' && s[i + 1] === '{') { i += 2; push('T' + s.slice(a, i)); open.push(depth); return; } i++; } };
  while (i < s.length) {
    let hit = false;
    for (const k of KINDS) { k.lastIndex = i; const m = k.exec(s); if (!m) continue; i += m[0].length; hit = true; if (/^\s|^\/[/*]/.test(m[0])) { if (m[0].includes('\n')) line = true; } else push(m[0]); break; }
    if (hit) continue;
    const before = out.length ? out[out.length - 1] === '\n' ? out[out.length - 2] : out[out.length - 1] : '';
    if (s[i] === '`') { i++; push('`'); inTemplate(); continue; }
    if (s[i] === '/' && (/^(?:return|typeof|case|in|of|delete|void|throw|new|instanceof|else|do)$/.test(before) || !/[\w$)\]"'`]$/.test(before))) { REGEX.lastIndex = i; const m = REGEX.exec(s); if (!m) throw new Error('expression at ' + i); i += m[0].length; push(m[0] + ')'); continue; }
    if (s[i] === '{') depth++;
    if (s[i] === '}') { if (open.length && open[open.length - 1] === depth) { open.pop(); i++; push('}'); inTemplate(); continue; } depth--; }
    push(s[i]); i++;
  }
  return out;
}
const same = (a, b) => { try { return acorn ? tree(a) === tree(b) && words(a).join('\u0001') === words(b).join('\u0001') : words(a).join('\u0001') === words(b).join('\u0001'); } catch (e) { return false; } };
const styleOf = (s) => s.replace(/"(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*'|url\([^)]*\)|\/\*[\s\S]*?\*\//g, (m) => m.startsWith('/*') ? ' ' : m).replace(/\s+/g, ' ').trim();
{
  const site = path.join(scratch, 'site'); fs.mkdirSync(site);
  const names = fs.readdirSync(WEB).filter((n) => /\.(js|css)$/.test(n));
  for (const n of names) fs.copyFileSync(path.join(WEB, n), path.join(site, n));
  const said = execFileSync('python3', ['-I', TOOL, site], { encoding: 'utf8' });
  check(said === '', 'no file of the page is refused: ' + said);
  let before = 0, after = 0, scripts = 0;
  for (const n of names) {
    const a = fs.readFileSync(path.join(WEB, n), 'utf8'), b = fs.readFileSync(path.join(site, n), 'utf8');
    if (/^ember_console/.test(n)) { check(a === b, n + ' (generated) is left alone'); continue; }
    before += a.length; after += b.length;
    if (n.endsWith('.css')) { check(styleOf(a) === styleOf(b), n + ' says the same'); check(!/^\s/m.test(b.trim().replace(/"[^"]*"/g, '')), n + ' has no indentation left'); continue; }
    scripts++;
    const r = spawnSync(process.execPath, ['--check', path.join(site, n)], { encoding: 'utf8' });
    check(r.status === 0, n + ' is still a script ' + r.stderr.slice(0, 200));
    check(same(a, b), n + ' means the same as its source');
    check(b.includes('`') || !/^\s*(\/\/|\/\*)/m.test(b), n + ' has no comment line left');
  }
  check(scripts > 35 && after < before * 0.9, scripts + ' scripts, ' + before + ' -> ' + after + ' bytes');
  console.log('   ' + scripts + ' scripts and the styles: ' + before + ' -> ' + after + ' bytes; compared by ' + (acorn ? 'syntax tree and words' : 'words (no acorn here: set EMSDK)'));
  // ---- 3: controls ----
  const app = fs.readFileSync(path.join(WEB, 'app.js'), 'utf8'), good = fs.readFileSync(path.join(site, 'app.js'), 'utf8');
  check(same(app, good) && !same(app, app.replace(/\/\/.*$/gm, '')), 'control: cutting at every // is found out');
  const at = good.indexOf('performance.now() - t0 > 8'); check(at > 0 && !same(app, good.slice(0, at) + good.slice(at).replace('> 8', '> 9')), 'control: one number changed is found out');
  check(same('a = b\nc()', 'a = b\nc()') && !same('a = b\n++c', 'a = b ++\nc'), 'control: a line break in another place is found out');
}
console.log(checks + ' checks, ' + fails + ' failed');
console.log('thin_scripts_test: ' + (fails ? 'FAIL' : 'PASS'));
process.exit(fails ? 1 : 0);
