// node console/tests/publish_words_test.cjs [ROOT]
// Every answer the Market can give to a game that is sent to it has a sentence of its own on the publish page (web/console/ui_publish.js): the answers are read
// out of both servers (functions/api/v1/[[route]].js and tools/market/server.cjs, with rules.cjs), so a new refusal there without words here fails this test.
// Also: the words say nothing of the server's own language, name the field they belong to where there is one, and the version counted up is always a greater one.
'use strict';
const fs = require('fs'), path = require('path');
const ROOT = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const P = require(path.join(ROOT, 'web', 'console', 'ui_publish.js')), R = require(path.join(ROOT, 'tools', 'market', 'rules.cjs'));
let checks = 0, fails = 0;
function check(ok, what) { checks++; if (!ok) { fails++; console.log('FAIL ' + what); } }

// the text of the function that holds `mark`, from the line it begins on to the first line that is as little indented and closes it
function functionWith(text, mark) {
  const at = text.indexOf(mark);
  if (at < 0) throw new Error('not found: ' + mark);
  const heads = Array.from(text.slice(0, at).matchAll(/^( *)(?:async )?function \w+\(/gm)), h = heads[heads.length - 1];
  const end = text.indexOf('\n' + h[1] + '}', at);
  return text.slice(h.index, end);
}
// 'an account may publish ' + N + ' versions a day' -> the text with a number in each gap
function literal(expr) {
  let out = '', rest = expr.trim();
  for (;;) {
    const s = /^'((?:[^'\\]|\\.)*)'/.exec(rest);
    if (s) { out += s[1].replace(/\\(.)/g, '$1'); rest = rest.slice(s[0].length).trim(); } else {
      const v = /^(?:\([^()]*(?:\([^()]*\))?[^()]*\)|[\w.]+)/.exec(rest);
      if (!v) return out;
      out += '20'; rest = rest.slice(v[0].length).trim();
    }
    if (rest[0] !== '+') return out;
    rest = rest.slice(1).trim();
  }
}
const errorsIn = (code) => Array.from(code.matchAll(/error: (?=')([^\n]*)/g)).map((m) => literal(m[1]));

const sources = { route: fs.readFileSync(path.join(ROOT, 'functions', 'api', 'v1', '[[route]].js'), 'utf8'), server: fs.readFileSync(path.join(ROOT, 'tools', 'market', 'server.cjs'), 'utf8') };
const rules = fs.readFileSync(path.join(ROOT, 'tools', 'market', 'rules.cjs'), 'utf8');
const all = new Map();
const add = (from, list) => list.forEach((e) => { if (e && !all.has(e)) all.set(e, from); });
for (const [name, text] of Object.entries(sources)) {
  const body = functionWith(text, 'missing cart source string'), found = errorsIn(body);
  check(found.length > 20, name + ': the function that takes a game gives many answers (' + found.length + ')');
  add(name, found);
  add(name, errorsIn(text).filter((e) => /CSRF|session|^authentication required$|request body too large/.test(e)));
}
const errorsOrReturns = (code) => errorsIn(code).concat(Array.from(code.matchAll(/return '([^']+)'/g)).map((m) => m[1]));
for (const [name, text, mark] of [['route', sources.route, 'must be 24x24'], ['crypto', fs.readFileSync(path.join(ROOT, 'tools', 'market', 'crypto.cjs'), 'utf8'), 'must be exactly 24x24']]) {
  const b = errorsOrReturns(functionWith(text, mark));
  check(b.length >= 3, name + ': the answers about the picture (' + b.length + ')');
  add(name, b);
}
add('rules', errorsIn(rules).filter((e) => /^(this name was|version_code|the Market has|an author may|an account may|shell must)/.test(e)));
// what the rule about the graphics chip says, asked of the rule itself (its texts are put together from numbers and names)
add('rules', ['@shader\n'.repeat(R.MAX_SHADERS + 1), '@shader\nfn a() { __x(); }\n'].map((s) => R.checkShaders(s).error));
check(all.size >= 45, 'the answers of both servers were read (' + all.size + ')');

const ABOUT = { title: 'Star Hopper', slug: 'star_hopper', kb: 1300, name: 'mara' };
const JARGON = /\bslug|\bSHA|CSRF|\bJSON\b|Ed25519|\bHTTP|\bcarts?\b|payload|version_code|base64|undefined|\$\d|\bNUL\b/;
for (const [e, from] of all) {
  const w = P.words(400, e, ABOUT);
  check(w.known === true, from + ': "' + e + '" has words of its own');
  check(!JARGON.test(w.text) || /@cart\./.test(w.text), '"' + e + '" is said in plain words: ' + w.text);
  check(/[.?]$/.test(w.text) && w.text.length > 20, '"' + e + '" is a whole sentence: ' + w.text);
}
// numbers and names come through
check(P.words(429, 'an account may publish 20 versions a day', ABOUT).text.indexOf('20 times') > 0, 'the number of a limit is in the sentence');
check(P.words(403, 'cart slug is owned by another author', ABOUT).field === 'title' && /Star Hopper/.test(P.words(403, 'cart slug is owned by another author', ABOUT).text), 'a taken name stands at the title and names it');
check(P.words(401, 'sign in to publish', ABOUT).act === 'signin', 'signed out: the button signs in');
// the control: an answer nobody gave words to is told apart, and is still a sentence, never the server's own text
{ const w = P.words(500, 'kv put failed: E_QUOTA at shard 7', ABOUT); check(w.known === false && !/quota|shard|kv/i.test(w.text) && w.act === 'again', 'control: an unknown answer is known to be unknown and its raw text is not shown: ' + w.text); }

// the version: always a greater number, and text and number say the same
let code = 0;
for (let i = 0; i < 300; i++) {
  const n = P.nextVersion(code), m = n.version.split('.').map(Number);
  if (!(n.version_code > code) || m[0] * 10000 + m[1] * 100 + m[2] !== n.version_code || m[1] > 99 || m[2] > 99) { check(false, 'version after ' + code + ': ' + JSON.stringify(n)); break; }
  code = n.version_code;
}
check(code > 990000, 'three hundred versions in a row count up (' + code + ')');
check(P.nextVersion(10203).version === '2.0.0' && P.sayVersion('3.0.0') === '3' && P.sayVersion('1.2.0') === '1.2', 'after 1.2.3 comes 2, said as a person says it');
// what is typed with accents and curly quotes becomes what the handheld can show
check(P.plain('Caf\u00e9 \u201cM\u00fcller\u201d \u2013 \ud83d\ude80') === 'Cafe "Muller" - ' && P.addressOf('3 Caf\u00e9s & More!') === 'cafes_more', 'plain letters and the address made of a title');
check(R && typeof R.nameTaken === 'function', 'the rules were loaded');

console.log(checks + ' checks, ' + fails + ' failed');
console.log(fails ? 'publish_words_test: FAILED' : 'publish_words_test: PASS');
process.exit(fails ? 1 : 0);
