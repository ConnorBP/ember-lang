#!/usr/bin/env node
// console/tests/handheld_record_fixture.cjs OUTDIR
// An export for the handheld made as the page makes it (web/console/handheld_export.js build) with a Market release signed by a key made on the spot (never the real
// one), unpacked into OUTDIR/card (a card that already holds one game installed on the handheld itself) for the native test (market_words_test.cpp), which reads the records the handheld reads. Writes pubkey.txt
// and cart.ember beside it. Needs the unzip program.
'use strict';
const fs = require('fs');
const path = require('path');
const cp = require('child_process');
const REPO = path.join(__dirname, '..', '..');
const H = require(path.join(REPO, 'web', 'console', 'handheld_export.js'));
const CM = require(path.join(REPO, 'web', 'console', 'cart_market.js'));
const { build, CART } = require(path.join(__dirname, 'market_words_fixture.cjs'));

(async function main() {
  const out = process.argv[2];
  if (!out) { console.error('usage: handheld_record_fixture.cjs OUTDIR'); process.exit(2); }
  const fx = build();
  const c = (slug) => fx.index.carts.find((x) => x.slug === slug);
  const official = (slug) => {
    const e = c(slug);
    return { slug, version: e.version, version_code: e.version_code, official: true, sha256: e.sha256, min_runtime_version: e.min_runtime_version, icon_sha256: 'none', pubkey: e.pubkey,
             signature: e.signature, title: e.title, author: e.author, tag: e.tag, summary: e.summary, changelog: e.changelog, shell: e.shell, meta_signature: e.meta_signature };
  };
  const games = [
    { title: 'Words ok', source: CART, name: 'words_ok', market: true, marketRecord: official('words_ok') },                          // the signed game
    { title: 'Words author', source: CART, name: 'words_author', market: true, marketRecord: Object.assign(official('words_author'), { author: 'Someone Else' }) },   // a word of the second signature changed
    { title: 'Words summary', source: CART, name: 'words_summary', market: true, marketRecord: Object.assign(official('words_summary'), { version_code: 101 }) },   // a word of the first signature changed
    { title: 'Words title', source: CART + '// edited\n', name: 'words_title', market: true, marketRecord: official('words_title') },    // not the signed bytes
    { title: 'Words community', source: CART, name: 'words_community', market: true, marketRecord: { slug: 'words_community', version: '1.0.0', version_code: 100, official: false } },
    { title: 'Mine', source: CART + '// mine\n' },                                                                                     // the user's own game: no record
  ];
  const others = [{ name: 'words_changelog', record: official('words_changelog') }];
  const res = await H.build({ games, marketOthers: others, sha256Hex: CM.sha256Hex, gamesOnly: true });
  // the card already holds a community game that the handheld's own Market client installed, with the record that client wrote: unpacking must leave that record alone
  const scripts = path.join(out, 'card', 'ports', 'emberpocket', 'scripts');
  fs.mkdirSync(scripts, { recursive: true });
  fs.writeFileSync(path.join(scripts, 'on_handheld.ember'), CART + '// installed on the handheld\n');
  fs.writeFileSync(path.join(scripts, '.market_meta.json'), '{\n  "on_handheld": { "version": "1.0.0", "version_code": 4, "official": false }\n}\n');
  const zip = path.join(out, 'export.zip');
  fs.writeFileSync(zip, Buffer.from(res.bytes));
  const r = cp.spawnSync('unzip', ['-qo', zip, '-d', path.join(out, 'card')], { encoding: 'utf8' });
  if (r.status !== 0) { console.error('unzip failed: ' + r.stderr); process.exit(1); }
  fs.writeFileSync(path.join(out, 'pubkey.txt'), fx.pubkey);
  fs.writeFileSync(path.join(out, 'cart.ember'), CART);
})().catch((e) => { console.error(e && e.stack || e); process.exit(1); });
