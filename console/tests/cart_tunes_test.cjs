#!/usr/bin/env node
// cart_tunes_test.cjs <REPO>
// Every tune a shipped cart plays must parse: music_cue / music_queue / music refuse a tune the parser rejects, and the
// cart then plays nothing (the victory fanfare of Sunward used a '-' in a drums row, which drums do not know). This takes
// every raw string that starts with `tune` from console/carts/*.ember and market/carts/*/cart.ember, runs it through the
// same parser the Music tool uses (web/console/music_kit.js parseText, a twin of the core's), and fails with the file,
// the line of the literal and the parser's message.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const REPO = path.resolve(process.argv[2] || '.');
const WEB = path.join(REPO, 'web', 'console');
const MIN_TUNES = 80;   // a tripwire: the finder must not silently stop finding the tunes

const ctx = { console };
ctx.window = ctx; ctx.self = ctx;
vm.createContext(ctx);
for (const f of ['ide_lex.js', 'ide_sym.js', 'music_kit.js'])
  vm.runInContext(fs.readFileSync(path.join(WEB, f), 'utf8'), ctx, { filename: f });
const M = ctx.EP.Music;

function cartFiles() {
  const out = [];
  const carts = path.join(REPO, 'console', 'carts');
  for (const e of fs.readdirSync(carts)) if (e.endsWith('.ember')) out.push(path.join(carts, e));
  const market = path.join(REPO, 'market', 'carts');
  if (fs.existsSync(market))
    for (const e of fs.readdirSync(market, { withFileTypes: true }))
      if (e.isDirectory() && fs.existsSync(path.join(market, e.name, 'cart.ember'))) out.push(path.join(market, e.name, 'cart.ember'));
  return out.sort();
}

let found = 0, bad = 0;
const re = /r"""([\s\S]*?)"""/g;
for (const file of cartFiles()) {
  const src = require('./cart_text.cjs').readCartFile(file);
  let m;
  while ((m = re.exec(src))) {
    const text = m[1].replace(/^[ \t]*\r?\n/, '');
    if (!/^\s*tune\b/.test(text)) continue;
    found++;
    const line = src.slice(0, m.index).split('\n').length;
    const r = M.parseText(text);
    if (!r || !r.tune) {
      bad++;
      console.log('FAIL ' + path.relative(REPO, file) + ':' + line + ': ' + ((r && r.error) || 'no tune'));
    }
  }
}
if (found < MIN_TUNES) { bad++; console.log('FAIL found only ' + found + ' tunes, expected at least ' + MIN_TUNES); }
console.log('cart_tunes_test: ' + found + ' tunes, ' + bad + ' failure(s)');
console.log(bad ? 'cart_tunes_test: FAIL' : 'cart_tunes_test: PASS');
process.exit(bad ? 1 : 0);
