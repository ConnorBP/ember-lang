#!/usr/bin/env node
// page_words_test.cjs <REPO>
// Where the page speaks to a person it says "game"; "cart" is the word of the file format (// @cart.title, .cart.json, the guide). This reads every text with a space in it
// out of the page's scripts and out of index.html, and names those that say "cart". A control: a sentence of that kind is found. ASCII only.
'use strict';
const fs = require('fs'), path = require('path');
const ROOT = path.resolve(process.argv[2] || path.join(__dirname, '..', '..')), DIR = path.join(ROOT, 'web', 'console');
// what may say it: the compiler's own messages, kept word for word as the native one gives them; the name of the file format and its parts
const FREE = [/a cart file name is lowercase letters/, /no such file in the cart/, /\.cart\.json/, /@cart\./, /cart\.ember/, /^\s*"carts": \[/, /empty cart source/];
function textsOf(source) {
  const out = [];
  source.split('\n').forEach((line, i) => {
    const code = line.replace(/(^|\s)\/\/.*$/, ''), re = /'((?:[^'\\]|\\.)*)'|"((?:[^"\\]|\\.)*)"|`((?:[^`\\]|\\.)*)`/g;
    for (let m; (m = re.exec(code));) out.push([i + 1, m[1] || m[2] || m[3] || '']);
  });
  return out;
}
const says = (t) => /\bcarts?\b/i.test(t) && / /.test(t.trim()) && !FREE.some((f) => f.test(t)) && !/querySelector|\[data-|^\/\*/.test(t);
let checks = 0, fails = 0;
const check = (ok, what) => { checks++; if (!ok) { fails++; console.log('FAIL ' + what); } };
for (const f of fs.readdirSync(DIR).filter((x) => /\.js$/.test(x) && !/^(ember_console|ide_docs_data|game_faces)/.test(x))) {
  const bad = textsOf(fs.readFileSync(path.join(DIR, f), 'utf8')).filter((t) => says(t[1]));
  check(bad.length === 0, f + ' says "cart" to a person: ' + bad.map((t) => t[0] + ': ' + t[1].slice(0, 80)).join(' | '));
}
const html = fs.readFileSync(path.join(DIR, 'index.html'), 'utf8').replace(/<!--[^]*?-->/g, '').replace(/<script[^]*?<\/script>/g, '').replace(/<[^>]*?((?:aria-label|title|placeholder)="[^"]*")[^>]*>/g, '>$1<').replace(/<[^>]*>/g, '\n');
const lines = html.split('\n').filter((l) => says(l));
check(lines.length === 0, 'index.html says "cart" to a person: ' + lines.join(' | ').slice(0, 300));
check(says(textsOf("  say('This cart is full.');")[0][1]) && !says(textsOf("  const kind = 'cart';")[0][1]) && !says(textsOf("  x('// @cart.title: My game');")[0][1]), 'control: a sentence with the word is found, a name in the code and the format are not');
console.log(checks + ' checks, ' + fails + ' failed'); console.log('page_words_test: ' + (fails ? 'FAIL' : 'PASS')); process.exit(fails ? 1 : 0);
