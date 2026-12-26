#!/usr/bin/env node
// console/tests/market_words_fixture.cjs [OUTDIR]
// The catalog the second-signature tests (native: market_words_test.cpp, web: market_words_test.cjs) both read: one release per case, signed with a key made on the spot
// (never the real one), as the Market delivers it. The expectations are the same for both clients:
//   official  the console shows the entry as official (the first signature checked out, and the second one, when there is one, does too)
//   kept      the second signature is kept with the entry (and with the record of an installed cart)
//   logged    the client says why the entry is not official any more
// With OUTDIR it writes index.json, expect.json, pubkey.txt and cart.ember there; as a module it exports build().
'use strict';
const fs = require('fs');
const path = require('path');
const MC = require(path.join(__dirname, '..', '..', 'tools', 'market', 'crypto.cjs'));

const CART = '@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() { cls(0); }\n';

function build() {
  const official = MC.generateKeypair();
  const other = MC.generateKeypair();
  const sha = MC.sha256Hex(CART);
  const carts = [], expect = {};
  const base = (slug, extra) => Object.assign({
    kind: 'game', slug, title: 'Words ' + slug, author: 'Ember Team', tag: 'ARCADE', summary: 'A summary', changelog: 'First release', shell: 'pocket',
    version: '1.0.0', version_code: 100, min_runtime_version: 10000, size_bytes: CART.length, sha256: sha, has_icon: false, icon_sha256: 'none',
  }, extra || {});
  // a release as the Market delivers it: both signatures made over `meta`, then the words of `shown` (what the client is told) differ from them when a case says so
  const add = (slug, want, meta, shown, mutate) => {
    const m = base(slug, meta);
    const s = MC.signCartMetaFull(m, official.seedHex);
    const entry = Object.assign({}, m, shown || {}, { official: true, pubkey: s.pubkey, signature: s.signature, meta_signature: s.meta_signature });
    if (mutate) mutate(entry, s, m);
    carts.push(entry);
    expect[slug] = want;
  };
  const yes = { official: true, kept: true, logged: false };
  const no = { official: false, kept: false, logged: true };
  add('words_ok', yes);
  add('words_none', { official: true, kept: false, logged: false }, null, null, (e) => { delete e.meta_signature; });
  add('words_empty', { official: true, kept: false, logged: false }, null, null, (e) => { e.meta_signature = ''; });
  for (const [f, v] of [['title', 'Another Title'], ['author', 'Another Author'], ['tag', 'TOOLS'], ['summary', 'Another summary'], ['changelog', 'Another changelog'], ['shell', 'plus']]) {
    add('words_' + f, no, null, { [f]: v });
  }
  add('words_reuse', no, null, null, (e, s) => { e.meta_signature = s.signature; });
  add('words_nothex', no, null, null, (e) => { e.meta_signature = 'zz'.repeat(64); });
  add('words_short', no, null, null, (e, s) => { e.meta_signature = s.meta_signature.slice(0, 126); });
  add('words_long', no, null, null, (e, s) => { e.meta_signature = s.meta_signature + '00'; });
  add('words_otherkey', no, null, null, (e, s, m) => { e.meta_signature = MC.signCartMetaFull(m, other.seedHex).meta_signature; });
  add('words_quote', yes, { title: 'Say "hi" \\ ok', summary: 'back\\slash and "quotes"' });
  add('words_quote_changed', no, { title: 'Say "hi" \\ ok' }, { title: 'Say "hi" / ok' });
  // an entry whose key is not the official one has no business with a second signature: it is not official, and there is nothing to say about it
  {
    const m = base('words_community', { author: 'Someone' });
    const s = MC.signCartMetaFull(m, other.seedHex);
    carts.push(Object.assign({}, m, { official: false, pubkey: s.pubkey, signature: s.signature, meta_signature: s.meta_signature }));
    expect.words_community = { official: false, kept: false, logged: false };
  }
  {
    const m = base('words_unsigned', { author: 'Someone' });
    carts.push(Object.assign({}, m, { official: false, pubkey: '', signature: '', meta_signature: '0'.repeat(128) }));
    expect.words_unsigned = { official: false, kept: false, logged: false };
  }
  return { pubkey: official.pubkeyHex, index: { latest_runtime: { version_code: 10000 }, carts }, expect, cart: CART };
}

if (require.main === module) {
  const out = process.argv[2];
  if (!out) { console.error('usage: market_words_fixture.cjs OUTDIR'); process.exit(2); }
  const b = build();
  fs.writeFileSync(path.join(out, 'index.json'), JSON.stringify(b.index));
  fs.writeFileSync(path.join(out, 'expect.json'), JSON.stringify(b.expect));
  fs.writeFileSync(path.join(out, 'pubkey.txt'), b.pubkey);
  fs.writeFileSync(path.join(out, 'cart.ember'), b.cart);
}
module.exports = { build, CART };
