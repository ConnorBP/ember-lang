#!/usr/bin/env node
// console/tests/market_words_test.cjs <REPO> <module.js>
// The web client and the second signature of a Market release (the one over its title, author, tag, summary, changelog and shell): web/console/cart_market.js with the module's
// ec_market_set_entry_words. The catalog is console/tests/market_words_fixture.cjs (a key made on the spot, never the real one); the native twin is market_words_test.cpp, which reads
// the same catalog. Right: official as today. Missing (an older entry): official as today, nothing breaks. Present but wrong (a changed word, the first signature taken for the second,
// bad hex, another key): not official, one line in the log, the install record says so. A module built before the call is skipped with a line.
'use strict';
const fs = require('fs');
const path = require('path');

const args = process.argv.slice(2);
if (args.length < 2) { console.error('usage: market_words_test.cjs <REPO> <module.js>'); process.exit(2); }
const ROOT = path.resolve(args[0]);
const modulePath = path.resolve(args[1]);
const CartMarket = require(path.join(ROOT, 'web', 'console', 'cart_market.js'));
const { build } = require(path.join(__dirname, 'market_words_fixture.cjs'));

let checks = 0, failures = 0;
function check(ok, what) { checks++; if (!ok) { failures++; console.log('FAIL ' + what); } }
function control(caught, what) { checks++; if (caught) console.log('control ' + what + ': caught'); else { failures++; console.log('FAIL control not caught: ' + what); } }

function memStore() {
  const m = new Map();
  return { get: (k) => (m.has(k) ? m.get(k) : null), set: (k, v) => { m.set(k, String(v)); }, del: (k) => { m.delete(k); }, keys: (p) => Array.from(m.keys()).filter((k) => k.startsWith(p)), durable: () => true, _map: m };
}
const BASE = 'http://127.0.0.1:9/api/v1';   // loopback: the only plain http a client accepts (nothing connects: fetch is ours)
// a Market that serves this catalog (and the one cart every release has)
function fetcher(index, cart) {
  return async (url) => {
    const u = String(url);
    const body = u === BASE + '/index.json' ? JSON.stringify(index) : (/\/carts\/[^/]+\/cart\.ember$/.test(u) ? cart : null);
    if (body === null) return new Response('no', { status: 404 });
    return new Response(body, { status: 200 });
  };
}

async function run(factory, fixture, devKey, mutate) {
  const M = await factory();
  M._ec_set_bootloader_mode(1);
  const index = JSON.parse(JSON.stringify(fixture.index));
  if (mutate) mutate(index);
  const logs = [], store = memStore();
  const mkt = CartMarket.create({ M, store, ns: 'w:', fetchFn: fetcher(index, fixture.cart), baseUrl: BASE, devPubkeyHex: devKey, onLog: (line) => logs.push(line) });
  const ok = await mkt.refresh();
  return { M, mkt, logs, store, ok };
}

(async function main() {
  const factory = require(modulePath);
  const probe = await factory();
  if (typeof probe._ec_market_set_entry_words !== 'function') {
    console.log('market_words_test: the module predates the second signature: skipped until the web modules are rebuilt');
    console.log('market_words_test: PASS (0 checks, skipped)');
    return;
  }
  const fx = build();
  const r = await run(factory, fx, fx.pubkey);
  check(r.ok, 'the catalog loads');
  const entries = r.mkt.entries();
  for (const slug of Object.keys(fx.expect)) {
    const want = fx.expect[slug];
    const e = entries.find((x) => x.slug === slug);
    check(!!e, slug + ': listed');
    if (!e) continue;
    check(r.mkt.verifiedOfficial(e) === want.official, slug + ': official is ' + want.official);
    check((e.meta_signature || '') === (want.kept ? fx.index.carts.find((c) => c.slug === slug).meta_signature : ''), slug + ': the second signature is ' + (want.kept ? 'kept' : 'not kept'));
    const lines = r.logs.filter((l) => l.indexOf('market: ' + slug + ':') === 0);
    check(lines.length === (want.logged ? 1 : 0), slug + ': ' + (want.logged ? 'the log says why, once' : 'nothing is logged') + ' (' + lines.length + ')');
    if (want.logged) check(/does not match/.test(lines[0] || ''), slug + ': the line says the signature does not match');
  }
  // installing: the record keeps the second signature of an official release that has a right one, and nothing else
  for (const [slug, official, kept] of [['words_ok', true, true], ['words_none', true, false], ['words_title', false, false]]) {
    const idx = entries.findIndex((x) => x.slug === slug);
    const fresh = await run(factory, fx, fx.pubkey);
    const rc = await fresh.mkt.install(fresh.mkt.entries().findIndex((x) => x.slug === slug));
    check(rc === true, slug + ': installs (' + rc + ')');
    const rec = JSON.parse(fresh.store.get('w:mcarts') || '{}')[slug];
    check(!!rec && rec.official === official, slug + ': the record says official ' + official);
    check(kept ? rec && rec.meta_signature === fx.index.carts.find((c) => c.slug === slug).meta_signature : rec && !('meta_signature' in rec), slug + ': the record ' + (kept ? 'keeps' : 'has no') + ' second signature');
    void idx;
  }
  // an older record (no second signature) is read as it always was
  {
    const fresh = await run(factory, fx, fx.pubkey);
    fresh.store.set('w:mcarts', JSON.stringify({ old_cart: { id: 'old_cart', slug: 'old_cart', title: 'Old', version: '1.0.0', version_code: 3, official: true, shell: 'pocket', sha256: '', src: fx.cart, icon_b64: '' } }));
    const back = fresh.mkt.restoreInstalled();
    check(back.carts.length === 1 && back.carts[0].official === true, 'a record made before the second signature still restores, official as it was');
  }
  // the record proves itself at every start: its source and words are checked against both signatures again; the control is a record whose proof was left out
  {
    const nodeCrypto = require('crypto');
    for (const n of [0, 1, 55, 56, 63, 64, 65, 1000]) {
      const u8 = new Uint8Array(n).map((_, i) => (i * 7 + 3) & 255);
      check(CartMarket.sha256Hex(u8) === nodeCrypto.createHash('sha256').update(u8).digest('hex'), 'the sha-256 of ' + n + ' bytes is the standard one');
    }
    const installed = async (slug) => {
      const f = await run(factory, fx, fx.pubkey);
      const ok = await f.mkt.install(f.mkt.entries().findIndex((x) => x.slug === slug));
      check(ok === true, slug + ': installs for the record checks');
      return f;
    };
    const again = async (store, devKey) => {
      const M = await factory();
      M._ec_set_bootloader_mode(1);
      const logs = [];
      const mkt = CartMarket.create({ M, store, ns: 'w:', fetchFn: fetcher(fx.index, fx.cart), baseUrl: BASE, devPubkeyHex: devKey, onLog: (l) => logs.push(l) });
      return { M, mkt, logs, back: mkt.restoreInstalled() };
    };
    const f = await installed('words_ok');
    let map = JSON.parse(f.store.get('w:mcarts'));
    const rec0 = map.words_ok;
    check(rec0 && rec0.proof && rec0.proof.pubkey === fx.pubkey && typeof rec0.proof.signature === 'string' && rec0.words && rec0.words.author === 'Ember Team' && rec0.words.summary === 'A summary', 'the record keeps the key, the signature and the words');
    const save = (m) => f.store.set('w:mcarts', JSON.stringify(m));
    let r2 = await again(f.store, fx.pubkey);
    check(r2.back.carts.length === 1 && r2.back.carts[0].official === true && r2.back.carts[0].title === 'Words words_ok' && r2.logs.length === 0, 'an unchanged record restores as official, with its words, and says nothing');
    let ex = f.mkt.exportRecord('words_ok');
    check(ex && ex.official === true && ex.pubkey === fx.pubkey && ex.sha256 === rec0.sha256 && ex.meta_signature === rec0.meta_signature && ex.author === 'Ember Team', 'the export record of an installed official game has the proof and the words');
    // one byte of the game
    map = JSON.parse(f.store.get('w:mcarts')); map.words_ok.src = map.words_ok.src.replace('return 1', 'return 2'); save(map);
    r2 = await again(f.store, fx.pubkey);
    check(r2.back.carts[0].official === false && r2.logs.some((l) => /does not prove/.test(l)), 'one byte of an official game changed: a community game at the next start');
    ex = r2.mkt.exportRecord('words_ok');
    check(ex && ex.official === false && !('pubkey' in ex), 'and the export writes it as community');
    // one word of the record: the first signature covers the version code
    map = JSON.parse(f.store.get('w:mcarts')); map.words_ok = JSON.parse(JSON.stringify(rec0)); map.words_ok.version_code = 101; save(map);
    r2 = await again(f.store, fx.pubkey);
    check(r2.back.carts[0].official === false, 'one word of the record changed (the version code): a community game');
    // a word the second signature covers: the game stays official, shown without its words
    for (const [field, v] of [['author', 'Someone Else'], ['summary', 'Another summary'], ['changelog', 'Other'], ['tag', 'TOOLS'], ['title', 'Another Title']]) {
      map = JSON.parse(f.store.get('w:mcarts')); map.words_ok = JSON.parse(JSON.stringify(rec0)); map.words_ok.words[field] = v; save(map);
      r2 = await again(f.store, fx.pubkey);
      const c = r2.back.carts[0];
      check(c.official === true && c.title === 'words_ok' && !('meta_signature' in c) && r2.logs.some((l) => /words kept with the record/.test(l)), 'a changed ' + field + ' in the record: shown without its words, still official');
      ex = r2.mkt.exportRecord('words_ok');
      check(ex && ex.official === true && !('meta_signature' in ex), 'and the export record carries no second signature for a changed ' + field);
    }
    // the record taken to a console that does not know the key
    map = JSON.parse(f.store.get('w:mcarts')); map.words_ok = JSON.parse(JSON.stringify(rec0)); save(map);
    r2 = await again(f.store, '');
    control(r2.back.carts[0].official === false, 'a record signed by a key the console does not know is a community game');
    // an older record without its proof is read as it was; the catalog gives it the proof back without a download
    map = JSON.parse(f.store.get('w:mcarts')); const old = JSON.parse(JSON.stringify(rec0)); delete old.proof; delete old.words; delete old.meta_signature; map.words_ok = old; save(map);
    r2 = await again(f.store, fx.pubkey);
    check(r2.back.carts[0].official === true, 'an older record without its proof restores as it was');
    ex = r2.mkt.exportRecord('words_ok');
    check(ex && ex.official === false, 'but the export writes it as community until it has its proof');
    const refreshed = await r2.mkt.refresh();
    const renewed = JSON.parse(f.store.get('w:mcarts')).words_ok;
    check(refreshed && renewed.proof && renewed.proof.signature === rec0.proof.signature && renewed.meta_signature === rec0.meta_signature && r2.logs.some((l) => /written again/.test(l)), 'the catalog renews the older record when the file is the signed one');
    ex = r2.mkt.exportRecord('words_ok');
    check(ex && ex.official === true, 'and then the export carries the proof');
    // a stored source that is not the signed file is not renewed
    map = JSON.parse(f.store.get('w:mcarts')); const odd = JSON.parse(JSON.stringify(old)); odd.src = odd.src + ' '; map.words_ok = odd; save(map);
    r2 = await again(f.store, fx.pubkey);
    await r2.mkt.refresh();
    check(!JSON.parse(f.store.get('w:mcarts')).words_ok.proof, 'a source that is not the signed file is not renewed');
    // a community game: a community record
    const g = await installed('words_title');
    const exc = g.mkt.exportRecord('words_title');
    check(exc && exc.official === false && exc.version_code === 100 && !('pubkey' in exc), 'a community game exports a community record');
    check(g.mkt.exportRecord('nosuch') === null, 'nothing installed: no record');
  }
  // no test key: nothing of the fixture is official (the control: the first signature alone is what the key gate is about), and the words are not looked at
  {
    const none = await run(factory, fx, '');
    const eo = none.mkt.entries().find((x) => x.slug === 'words_ok');
    control(!none.mkt.verifiedOfficial(eo) && none.logs.length === 0, 'without the test key nothing is official and nothing is logged');
  }
  // a catalog that lost its second signatures altogether (an older Market): every release is official as it was
  {
    const old = await run(factory, fx, fx.pubkey, (idx) => { for (const c of idx.carts) delete c.meta_signature; });
    const offs = old.mkt.entries().filter((e) => old.mkt.verifiedOfficial(e)).length;
    const want = fx.index.carts.filter((c) => c.official && c.pubkey === fx.pubkey).length;
    check(old.ok && offs === want && old.logs.length === 0, 'a Market that delivers no second signature: all ' + want + ' releases are official as before, nothing is logged (' + offs + ')');
  }
  console.log('market_words_test: ' + (failures ? 'FAIL' : 'PASS') + ' (' + checks + ' checks, ' + failures + ' failed)');
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.log('FAIL exception ' + (e && e.stack || e)); process.exit(1); });
