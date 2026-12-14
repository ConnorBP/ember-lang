#!/usr/bin/env node
// docs_examples_test.cjs <REPO> [module.js]
// Every guide example that the Docs offers Insert on is placed in a fixture cart where the Docs would put it and compiled by the console's
// compiler. The examples that cannot compile in any cart (sized integers, string, @obf_keyed, a declaration with a statement after it) are the list ide_docs_ui.js keeps
// (NOT_IN_A_CART); this test fails, and prints the list that fits, when the guide and the list disagree. Prints `docs_examples_test: PASS`. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

if (process.argv.length < 3) { console.error('usage: docs_examples_test.cjs <REPO> [ember_console.js]'); process.exit(2); }
const REPO = path.resolve(process.argv[2]);
const WEB = path.join(REPO, 'web', 'console');
const ctx = vm.createContext({ window: {}, performance: performance, console: console });
['ide_lex.js', 'ide_history.js', 'editor.js', 'ide_md.js', 'ide_docs_data.js', 'ide_docs_ui.js'].forEach((f) => vm.runInContext(fs.readFileSync(path.join(WEB, f), 'utf8'), ctx, { filename: f }));
const EP = ctx.window.EP, P = EP.DocsUI.pure;
const model = P.model({ natives: EP.Editor.NATIVES, math: EP.Editor.MATH, data: EP.DOCS, md: EP.Md });
const fixture = fs.readFileSync(path.join(REPO, 'console', 'tests', 'fixtures', 'docs_example_cart.ember'), 'utf8');
const ERROR_KINDS = new Set(['lex', 'parse', 'sema', 'load', 'lower', 'internal', 'import']);

const fakeDoc = (() => {
  const el = () => ({ children: [], className: '', attrs: {}, appendChild(c) { this.children.push(c); return c; }, setAttribute() {}, addEventListener() {}, set textContent(v) { this._t = v; }, get textContent() { return this._t; }, style: {} });
  return { createDocumentFragment: el, createTextNode: (t) => ({ text: t, nodeType: 3 }), createElement: el, getElementById: () => null };
})();

function exampleBlocks() {                 // the ember examples of every page that the Docs shows with Insert room (pages and sections that are not for carts leave out)
  const out = [];
  EP.DOCS.pages.forEach((page) => {
    let n = 0;
    EP.Md.render(EP.Md.parse(page.text), fakeDoc, (t) => t, { toc: false, applies: page.applies, codeActions: (box, info) => {
      n++;
      if (info.inCart) out.push({ where: page.path + ' #' + n, text: info.text });
    } });
  });
  return out;
}

(async () => {
  const factory = require(path.resolve(process.argv[3] || path.join(WEB, 'ember_console.js')));
  const M = await factory(), enc = new TextEncoder();
  const errorsOf = (src) => {
    const bytes = enc.encode(src), at = M._ec_src_buffer(bytes.length);
    M.HEAPU8.set(bytes, at);
    M._ec_load(bytes.length, 1);
    return M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()).split('\n').filter(Boolean).map((r) => r.split('\t')).filter((a) => ERROR_KINDS.has(a[0])).map((a) => a.slice(3).join(' '));
  };
  let failures = 0;
  const fail = (what) => { failures++; console.log('FAIL ' + what); };
  if (errorsOf(fixture).length) fail('the fixture cart compiles');

  const tickCaret = fixture.indexOf('cls(0)') + 2;
  const cannot = [];
  let offered = 0;
  exampleBlocks().filter((b) => P.insertable(model, EP.Lex, b.text)).forEach((b) => {
    offered++;
    let plan = P.planInsert(fixture, tickCaret, tickCaret, b.text, 'example');
    if (plan.error && /declaration/.test(plan.error)) plan = P.planInsert(fixture, 0, 0, b.text, 'example');
    if (plan.error && /^this cart already declares/.test(plan.error)) return;     // the example names a global of the fixture: it fits a cart without that name
    if (plan.error) { fail(b.where + ' has no place in the fixture cart: ' + plan.error); return; }
    const errors = errorsOf(fixture.slice(0, plan.from) + plan.text + fixture.slice(plan.to));
    if (errors.length) cannot.push({ key: P.exampleKey(b.text), where: b.where, why: errors[0] });
  });
  const want = cannot.map((c) => c.key).sort(), have = P.notInACart.slice().sort();
  if (JSON.stringify(want) !== JSON.stringify(have)) {
    fail('NOT_IN_A_CART in ide_docs_ui.js is not the list of examples that do not compile; it should be\n  var NOT_IN_A_CART = ' +
      JSON.stringify(want).replace(/","/g, "', '").replace(/^\["/, "['").replace(/"\]$/, "']") + ';\n' + cannot.map((c) => '  ' + c.key + '  ' + c.where + ': ' + c.why).join('\n'));
  }
  console.log('examples offered ' + offered + ', not compiling in a cart ' + cannot.length);
  console.log(failures ? 'docs_examples_test: FAIL' : 'docs_examples_test: PASS');
  process.exit(failures ? 1 : 0);
})();
