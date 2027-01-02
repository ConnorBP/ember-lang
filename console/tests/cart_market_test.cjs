#!/usr/bin/env node
// console/tests/cart_market_test.cjs <REPO> [ember_console.js]
// End-to-end test suite for Ember Pocket Cart Market API, Ed25519 signing, build_index.cjs,
// Cloudflare Pages Functions adapter (functions/api/v1/[[route]].js), server.cjs security/rate-limiting,
// and Web WASM + EP.CartMarket install/update/save-preservation/bootloader-watchdog flows.
// Prints `cart_market_test: PASS` or exits 1. Pure 7-bit ASCII.
'use strict';

const fs = require('fs');
const http = require('http');
const os = require('os');
const path = require('path');
const { execFileSync } = require('child_process');
const { pathToFileURL } = require('url');

const args = process.argv.slice(2);
if (args.length < 1) {
  console.error('usage: cart_market_test.cjs <REPO> [ember_console.js]');
  process.exit(2);
}
const ROOT = path.resolve(args[0]);
const WASM_PATH = path.resolve(args[1] || path.join(ROOT, 'web', 'console', 'ember_console.js'));

const MC = require(path.join(ROOT, 'tools', 'market', 'crypto.cjs'));
const { buildIndex, SHIPPED_CART_META } = require(path.join(ROOT, 'tools', 'market', 'build_index.cjs'));
const { createMarketServer } = require(path.join(ROOT, 'tools', 'market', 'server.cjs'));
const CartMarket = require(path.join(ROOT, 'web', 'console', 'cart_market.js'));
const AuthPublishUi = require(path.join(ROOT, 'web', 'console', 'auth_publish_ui.js'));
const tidy = require('../../tools/test_tmp/tidy.cjs');

let checks = 0;
let failures = 0;
function check(ok, msg) {
  checks++;
  if (!ok) {
    failures++;
    console.log('FAIL ' + msg);
  }
}

function makeBmp24(w, h, r, g, b) {
  const rowBytes = Math.floor((w * 24 + 31) / 32) * 4;
  const pixBytes = rowBytes * h;
  const buf = Buffer.alloc(54 + pixBytes, 0);
  buf[0] = 0x42; buf[1] = 0x4d;
  buf.writeUInt32LE(54 + pixBytes, 2);
  buf.writeUInt32LE(54, 10);
  buf.writeUInt32LE(40, 14);
  buf.writeInt32LE(w, 18);
  buf.writeInt32LE(h, 22);
  buf.writeUInt16LE(1, 26);
  buf.writeUInt16LE(24, 28);
  buf.writeUInt32LE(0, 30);
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const off = 54 + y * rowBytes + x * 3;
      buf[off] = b; buf[off + 1] = g; buf[off + 2] = r;
    }
  }
  return buf;
}

function httpReq(port, method, urlPath, body, headers) {
  return new Promise((resolve, reject) => {
    const req = http.request({
      hostname: '127.0.0.1',
      port,
      method,
      path: urlPath,
      headers: headers || {},
    }, (res) => {
      const chunks = [];
      res.on('data', (c) => chunks.push(c));
      res.on('end', () => {
        const buf = Buffer.concat(chunks);
        let json = null;
        try { json = JSON.parse(buf.toString('utf8')); } catch (e) { /* non-json */ }
        resolve({ status: res.statusCode, headers: res.headers, buf, text: buf.toString('utf8'), json });
      });
    });
    req.on('error', reject);
    if (body) req.write(body);
    req.end();
  });
}

function makeMemStore() {
  const m = new Map();
  return {
    get: (k) => (m.has(k) ? m.get(k) : null),
    set: (k, v) => { m.set(k, String(v)); },
    del: (k) => { m.delete(k); },
    keys: (prefix) => Array.from(m.keys()).filter((k) => k.startsWith(prefix)),
    durable: () => true,
    _map: m,
  };
}

async function main() {
  const scratch = tidy.mk('cart_market_test-');
  process.on('exit', () => fs.rmSync(scratch, { recursive: true, force: true }));

  const officialKp = MC.ed25519KeypairFromSeed('101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f');
  const authorKp = MC.ed25519KeypairFromSeed('303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f');
  const bmp24 = makeBmp24(24, 24, 255, 169, 64);
  const bmp16 = makeBmp24(16, 16, 255, 169, 64);

  // ---- 1. Crypto & canonical payload tamper matrix ----
  console.log('-- 1. Ed25519 canonical payload & tamper matrix');
  const sampleSrc = '// @cart.version: 1.0.0\n// @cart.version_code: 100\n@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() { cls(1); }\n';
  const sampleMeta = {
    kind: 'game',
    slug: 'forge_dash',
    version: '1.0.0',
    version_code: 100,
    min_runtime_version: 10000,
    sha256: MC.sha256Hex(sampleSrc),
    icon_sha256: MC.sha256Hex(bmp24),
  };
  const sigObj = MC.signCartMeta(sampleMeta, officialKp.seedHex);
  const signedMeta = Object.assign({}, sampleMeta, { pubkey: sigObj.pubkey, signature: sigObj.signature });
  check(MC.verifyCartMeta(signedMeta), 'valid Ed25519 signature verifies');

  const tamperFields = [
    ['kind', 'bootloader'],
    ['slug', 'forge_dash2'],
    ['version', '1.0.1'],
    ['version_code', 101],
    ['min_runtime_version', 10100],
    ['sha256', MC.sha256Hex(sampleSrc + ' ')],
    ['icon_sha256', 'none'],
  ];
  for (const [k, v] of tamperFields) {
    const tampered = Object.assign({}, signedMeta, { [k]: v });
    check(!MC.verifyCartMeta(tampered), 'tampering field "' + k + '" invalidates Ed25519 signature');
  }
  check(MC.validateBmp24x24(bmp24).ok, '24x24 BI_RGB BMP accepted');
  check(!MC.validateBmp24x24(bmp16).ok, '16x16 BMP rejected');

  // ---- 2. Static build_index.cjs + Cloudflare Pages Functions adapter ----
  console.log('-- 2. build_index.cjs & functions/api/v1/[[route]].js');
  const staticOut = path.join(scratch, 'static_api');
  const built = buildIndex({
    cartsDir: path.join(ROOT, 'market', 'carts'),
    outDir: staticOut,
    officialPubKeys: [MC.OFFICIAL_PUBKEY_HEX, officialKp.pubkeyHex],
  });
  check(built.format === 'ember-pocket-market' && built.api_version === 1 && built.carts.length >= 16,
    'build_index emits valid static index with linked pre-loaded official carts and seeded market/carts');
  const shippedSlugs = Object.keys(SHIPPED_CART_META);
  const BUNDLED_GAMES = require('./bundled_games.cjs').games;
  check(shippedSlugs.length === BUNDLED_GAMES, 'SHIPPED_CART_META defines all ' + BUNDLED_GAMES + ' pre-loaded shipped carts');
  for (const s of shippedSlugs) {
    const sc = built.carts.find((c) => c.slug === s);
    check(!!sc && sc.official === true && sc.preloaded === true && sc.version_code === 100 && sc.has_icon === true,
      'linked official shipped cart ' + s + ' emitted at baseline version_code 100 with icon');
    const wantShell = s === 'cairnlight' ? 'plus' : 'pocket';
    check(!!sc && sc.shell === wantShell, 'shipped cart ' + s + ' has shell="' + wantShell + '"');
  }
  // build_index derives shell from // @cart.shell: and rejects invalid meta.json shell values
  const shellIdxDir = path.join(scratch, 'shell_idx_carts');
  fs.mkdirSync(path.join(shellIdxDir, 'plus_hdr'), { recursive: true });
  const plusHdrSrc = '// @cart.shell: PLUS\n// @cart.version: 1.0.0\n// @cart.version_code: 100\n@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() { cls(1); }\n';
  fs.writeFileSync(path.join(shellIdxDir, 'plus_hdr', 'cart.ember'), plusHdrSrc, 'utf8');
  fs.writeFileSync(path.join(shellIdxDir, 'plus_hdr', 'meta.json'), JSON.stringify({
    kind: 'game', slug: 'plus_hdr', title: 'Plus Header', author: 'Dev', tag: 'ACTION',
    version: '1.0.0', version_code: 100, min_runtime_version: 10000, sha256: MC.sha256Hex(plusHdrSrc),
  }, null, 2), 'utf8');
  const shellIdxBuilt = buildIndex({ cartsDir: shellIdxDir, includeShipped: false, outDir: path.join(scratch, 'shell_idx_out') });
  check(shellIdxBuilt.carts.length === 1 && shellIdxBuilt.carts[0].shell === 'plus',
    'build_index derives shell="plus" case-insensitively from // @cart.shell: header');
  const badShellDir = path.join(scratch, 'bad_shell_carts');
  fs.mkdirSync(path.join(badShellDir, 'bad_sh'), { recursive: true });
  fs.writeFileSync(path.join(badShellDir, 'bad_sh', 'cart.ember'), sampleSrc, 'utf8');
  fs.writeFileSync(path.join(badShellDir, 'bad_sh', 'meta.json'), JSON.stringify({
    kind: 'game', slug: 'bad_sh', title: 'Bad Shell', author: 'Dev', tag: 'GAME',
    version: '1.0.0', version_code: 100, min_runtime_version: 10000, shell: 'xbox', sha256: MC.sha256Hex(sampleSrc),
  }, null, 2), 'utf8');
  let badShellThrew = false;
  try { buildIndex({ cartsDir: badShellDir, includeShipped: false, outDir: path.join(scratch, 'bad_shell_out') }); } catch (e) { badShellThrew = true; }
  check(badShellThrew, 'build_index rejects invalid meta.json shell value');
  // sign_cart.cjs extracts shell from @cart.shell: without breaking signature verification, and leaves omitted shell absent
  const signDir = path.join(scratch, 'sign_shell');
  fs.mkdirSync(signDir, { recursive: true });
  const seedFile = path.join(signDir, 'seed');
  fs.writeFileSync(seedFile, authorKp.seedHex + '\n', 'utf8');
  const signPlusCart = path.join(signDir, 'plus.ember');
  const signPlusMeta = path.join(signDir, 'plus.json');
  fs.writeFileSync(signPlusCart, plusHdrSrc, 'utf8');
  fs.writeFileSync(signPlusMeta, JSON.stringify({
    kind: 'game', slug: 'plus_hdr', title: 'Plus Header', author: 'Dev', tag: 'ACTION',
    version: '1.0.0', version_code: 100,
  }, null, 2), 'utf8');
  execFileSync(process.execPath, [path.join(ROOT, 'tools', 'market', 'sign_cart.cjs'),
    '--sign', '--meta', signPlusMeta, '--cart', signPlusCart, '--seed', '@' + seedFile]);
  const signedPlusDoc = JSON.parse(fs.readFileSync(signPlusMeta, 'utf8'));
  check(signedPlusDoc.shell === 'plus' && MC.verifyCartMeta(signedPlusDoc),
    'sign_cart.cjs extracts shell="plus" from @cart.shell: and produces valid signature');
  const signPlainCart = path.join(signDir, 'plain.ember');
  const signPlainMeta = path.join(signDir, 'plain.json');
  fs.writeFileSync(signPlainCart, sampleSrc, 'utf8');
  fs.writeFileSync(signPlainMeta, JSON.stringify({
    kind: 'game', slug: 'plain_cart', title: 'Plain Cart', author: 'Dev', tag: 'GAME',
    version: '1.0.0', version_code: 100,
  }, null, 2), 'utf8');
  execFileSync(process.execPath, [path.join(ROOT, 'tools', 'market', 'sign_cart.cjs'),
    '--sign', '--meta', signPlainMeta, '--cart', signPlainCart, '--seed', '@' + seedFile]);
  const signedPlainDoc = JSON.parse(fs.readFileSync(signPlainMeta, 'utf8'));
  check(!('shell' in signedPlainDoc) && MC.verifyCartMeta(signedPlainDoc),
    'sign_cart.cjs omits shell when neither meta.json nor @cart.shell: declares it');
  // Signed official update in market/carts supersedes pre-loaded baseline; unsigned override is rejected
  const ovrDir = path.join(scratch, 'shipped_ovr_carts');
  fs.mkdirSync(path.join(ovrDir, 'last_ember'), { recursive: true });
  const leUpdSrc = '// @cart.version: 1.1.0\n// @cart.version_code: 110\n@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() { cls(2); }\n';
  fs.writeFileSync(path.join(ovrDir, 'last_ember', 'cart.ember'), leUpdSrc, 'utf8');
  const leUnsignedMeta = {
    kind: 'game', slug: 'last_ember', title: 'Fake Last Ember', author: 'Mallory', tag: 'ACTION',
    summary: 'Spoof', changelog: 'Bad', version: '1.1.0', version_code: 110, min_runtime_version: 10000,
    sha256: MC.sha256Hex(leUpdSrc),
  };
  fs.writeFileSync(path.join(ovrDir, 'last_ember', 'meta.json'), JSON.stringify(leUnsignedMeta, null, 2), 'utf8');
  let unsignedThrew = false;
  try {
    buildIndex({
      cartsDir: ovrDir,
      shippedDir: path.join(ROOT, 'console', 'carts'),
      outDir: path.join(scratch, 'ovr_bad_out'),
      officialPubKeys: [MC.OFFICIAL_PUBKEY_HEX, officialKp.pubkeyHex],
    });
  } catch (e) { unsignedThrew = true; }
  check(unsignedThrew, 'build_index rejects unsigned cart colliding with pre-loaded shipped slug');

  const leSignedBase = Object.assign({}, leUnsignedMeta, { title: 'Last Ember', author: 'Ember Team' });
  const leSignedMeta = Object.assign({}, leSignedBase, MC.signCartMeta(leSignedBase, officialKp.seedHex));
  fs.writeFileSync(path.join(ovrDir, 'last_ember', 'meta.json'), JSON.stringify(leSignedMeta, null, 2), 'utf8');
  const ovrBuilt = buildIndex({
    cartsDir: ovrDir,
    shippedDir: path.join(ROOT, 'console', 'carts'),
    outDir: path.join(scratch, 'ovr_good_out'),
    officialPubKeys: [MC.OFFICIAL_PUBKEY_HEX, officialKp.pubkeyHex],
  });
  const leEntry = ovrBuilt.carts.find((c) => c.slug === 'last_ember');
  check(!!leEntry && leEntry.official === true && leEntry.version_code === 110 && leEntry.version === '1.1.0',
    'build_index lets signed official v1.1.0 update supersede pre-loaded last_ember baseline');
  // the second signature (over the words) of an official release is delivered by the static index when it checks out, and by nothing else
  {
    const full = MC.signCartMetaFull(leSignedBase, officialKp.seedHex);
    const withWords = Object.assign({}, leSignedBase, { pubkey: full.pubkey, signature: full.signature, meta_signature: full.meta_signature });
    const buildWith = (meta, out) => {
      fs.writeFileSync(path.join(ovrDir, 'last_ember', 'meta.json'), JSON.stringify(meta, null, 2), 'utf8');
      return buildIndex({ cartsDir: ovrDir, shippedDir: path.join(ROOT, 'console', 'carts'), outDir: path.join(scratch, out), officialPubKeys: [MC.OFFICIAL_PUBKEY_HEX, officialKp.pubkeyHex] });
    };
    const good = buildWith(withWords, 'ovr_words_out').carts.find((c) => c.slug === 'last_ember');
    check(good && good.meta_signature === full.meta_signature, 'build_index delivers the meta_signature of an official release when it checks out');
    const idxText = JSON.parse(fs.readFileSync(path.join(scratch, 'ovr_words_out', 'index.json'), 'utf8')).carts.find((c) => c.slug === 'last_ember');
    check(idxText && idxText.meta_signature === full.meta_signature, 'index.json (the file the clients read) carries it');
    const bad = buildWith(Object.assign({}, withWords, { title: 'Another Title' }), 'ovr_words_bad_out').carts.find((c) => c.slug === 'last_ember');
    check(bad && bad.official === true && !('meta_signature' in bad), 'a meta_signature that does not check out is not delivered (the release stays as it was)');
    const none = buildWith(leSignedMeta, 'ovr_words_none_out').carts.find((c) => c.slug === 'last_ember');
    check(none && !('meta_signature' in none), 'a release without one delivers none');
  }
  for (const c of built.carts) {
    check(fs.existsSync(path.join(staticOut, 'carts', c.slug + '.json')), 'static carts/' + c.slug + '.json exists');
    check(fs.existsSync(path.join(staticOut, 'carts', c.slug, 'cart.ember')), 'static carts/' + c.slug + '/cart.ember exists');
    if (c.has_icon) {
      check(fs.existsSync(path.join(staticOut, 'carts', c.slug, 'icon.bmp')), 'static carts/' + c.slug + '/icon.bmp exists');
    }
  }

  const cfMod = await import(pathToFileURL(path.join(ROOT, 'functions', 'api', 'v1', '[[route]].js')).href);
  const mockAssets = {
    fetch: async (req) => {
      const u = new URL(req.url);
      const rel = u.pathname.replace(/^\/api\/v1\//, '');
      const fp = path.join(staticOut, rel);
      if (!fs.existsSync(fp)) return new Response('not found', { status: 404 });
      return new Response(fs.readFileSync(fp), { status: 200 });
    },
  };
  // Read-only fallback (no KV)
  const roIdx = await cfMod.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/index.json'),
    env: { ASSETS: mockAssets },
  });
  check(roIdx.status === 200 && (await roIdx.json()).carts.length >= 2, 'Pages Function serves static index without KV');
  const roPost = await cfMod.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/carts', { method: 'POST', body: '{}' }),
    env: { ASSETS: mockAssets },
  });
  check(roPost.status === 503, 'Pages Function returns 503 on POST when KV unbound');

  // Mock KV dynamic upload + merge
  const kvMap = new Map();
  const mockKv = {
    get: async (k, type) => {
      if (!kvMap.has(k)) return null;
      const v = kvMap.get(k);
      if (type === 'json') return JSON.parse(v);
      if (type === 'arrayBuffer') return v;
      return v;
    },
    put: async (k, v) => { kvMap.set(k, v); },
  };
  const kvPayload = {
    kind: 'game', slug: 'kv_game', title: 'KV Game', author: 'Cloud', tag: 'ACTION',
    version: '1.0.0', version_code: 100, min_runtime_version: 10000,
    source: sampleSrc, sha256: MC.sha256Hex(sampleSrc),
  };
  const kvPost = await cfMod.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/carts', {
      method: 'POST',
      headers: { 'content-type': 'application/json', 'cf-connecting-ip': '10.0.0.1' },
      body: JSON.stringify(kvPayload),
    }),
    env: { ASSETS: mockAssets, EMBER_MARKET_KV: mockKv, EMBER_OFFICIAL_PUBKEYS: officialKp.pubkeyHex, EMBER_ALLOW_ANON_PUBLISH: '1' },
  });
  check(kvPost.status === 201, 'Pages Function POST creates cart in mock KV (status ' + kvPost.status + ')');
  const kvIdx = await (await cfMod.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/index.json'),
    env: { ASSETS: mockAssets, EMBER_MARKET_KV: mockKv },
  })).json();
  check(kvIdx.carts.some((c) => c.slug === 'kv_game') && kvIdx.carts.some((c) => c.slug === 'ember_spark'),
    'Pages Function merges static ASSETS and KV carts');
  const kvGameEntry = kvIdx.carts.find((c) => c.slug === 'kv_game');
  check(!!kvGameEntry && kvGameEntry.shell === 'pocket',
    'Pages Function defaults omitted shell to "pocket"');
  // Pages Function shell validation + explicit + derived from @cart.shell:
  const kvPlusPost = await cfMod.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/carts', {
      method: 'POST',
      headers: { 'content-type': 'application/json', 'cf-connecting-ip': '10.0.0.2' },
      body: JSON.stringify({
        kind: 'game', slug: 'kv_plus', title: 'KV Plus', author: 'Cloud', tag: 'ACTION',
        version: '1.0.0', version_code: 100, min_runtime_version: 10000, shell: 'plus',
        source: sampleSrc, sha256: MC.sha256Hex(sampleSrc),
      }),
    }),
    env: { ASSETS: mockAssets, EMBER_MARKET_KV: mockKv, EMBER_ALLOW_ANON_PUBLISH: '1' },
  });
  const kvPlusDoc = await kvPlusPost.json();
  check(kvPlusPost.status === 201 && kvPlusDoc.cart && kvPlusDoc.cart.shell === 'plus',
    'Pages Function accepts and returns explicit shell="plus"');
  const kvPlusGet = await (await cfMod.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/carts/kv_plus.json'),
    env: { ASSETS: mockAssets, EMBER_MARKET_KV: mockKv, EMBER_ALLOW_ANON_PUBLISH: '1' },
  })).json();
  check(kvPlusGet.ok && kvPlusGet.cart.shell === 'plus',
    'Pages Function /carts/<slug>.json returns shell="plus"');
  const kvHdrPost = await cfMod.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/carts', {
      method: 'POST',
      headers: { 'content-type': 'application/json', 'cf-connecting-ip': '10.0.0.3' },
      body: JSON.stringify({
        kind: 'game', slug: 'kv_hdr_plus', title: 'KV Hdr Plus', author: 'Cloud', tag: 'ACTION',
        version: '1.0.0', version_code: 100, min_runtime_version: 10000,
        source: plusHdrSrc, sha256: MC.sha256Hex(plusHdrSrc),
      }),
    }),
    env: { ASSETS: mockAssets, EMBER_MARKET_KV: mockKv, EMBER_ALLOW_ANON_PUBLISH: '1' },
  });
  const kvHdrDoc = await kvHdrPost.json();
  check(kvHdrPost.status === 201 && kvHdrDoc.cart && kvHdrDoc.cart.shell === 'plus',
    'Pages Function derives shell="plus" from // @cart.shell: header');
  const kvBadShell = await cfMod.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/carts', {
      method: 'POST',
      headers: { 'content-type': 'application/json', 'cf-connecting-ip': '10.0.0.4' },
      body: JSON.stringify({
        kind: 'game', slug: 'kv_bad_shell', title: 'Bad', author: 'Cloud', tag: 'GAME',
        version: '1.0.0', version_code: 100, shell: 'switch',
        source: sampleSrc, sha256: MC.sha256Hex(sampleSrc),
      }),
    }),
    env: { ASSETS: mockAssets, EMBER_MARKET_KV: mockKv, EMBER_ALLOW_ANON_PUBLISH: '1' },
  });
  check(kvBadShell.status === 400, 'Pages Function rejects invalid shell with 400');

  // ---- 3. Live server.cjs CRUD, security, anti-rollback, anti-hijack, rate-limit ----
  console.log('-- 3. live server.cjs CRUD & security guards');
  const srvCartsDir = path.join(scratch, 'srv_carts');
  const server = createMarketServer({
    cartsDir: srvCartsDir,
    officialPubKeys: [MC.OFFICIAL_PUBKEY_HEX, officialKp.pubkeyHex],
    latestRuntime: { version: '1.3.0', version_code: 10300, url: 'https://ember.segfault.site/' },
    rateLimitMax: 25,
    rateLimitWindowMs: 60000,
    allowAnonPublish: true,   // this scenario publishes without a session; the default (closed) is checked in market_publish_policy_test
  });
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  const port = server.address().port;

  try {
    // CORS preflight
    const optRes = await httpReq(port, 'OPTIONS', '/api/v1/carts');
    check(optRes.status === 204 && optRes.headers['access-control-allow-origin'] === '*',
      'OPTIONS preflight returns 204 + CORS');

    // Community cart v1
    const comV1Src =
      '// @cart.version: 1.0.0\n// @cart.version_code: 100\n' +
      'global g_v: i64 = 1;\n@entry\nfn boot() -> i64 { save(0, load(0) + 10); return 1; }\n' +
      '@on_tick\nfn tick() { cls(2); }\n';
    const comV1Body = JSON.stringify({
      kind: 'game', slug: 'save-keeper', title: 'Save Keeper', author: 'IndieDev', tag: 'RPG',
      summary: 'Preserves saves across market updates', version: '1.0.0', version_code: 100,
      min_runtime_version: 10000, source: comV1Src, sha256: MC.sha256Hex(comV1Src),
      icon_bmp_base64: bmp24.toString('base64'), icon_sha256: MC.sha256Hex(bmp24),
    });
    const r1 = await httpReq(port, 'POST', '/api/v1/carts', comV1Body, {
      'Content-Type': 'application/json',
    });
    check(r1.status === 201 && r1.json.cart.official === false && r1.json.cart.has_icon === true,
      'POST community cart succeeds (201, official=false)');
    check(r1.headers['x-content-type-options'] === 'nosniff', 'X-Content-Type-Options: nosniff set');

    // Anti-rollback (409)
    const rRollback = await httpReq(port, 'POST', '/api/v1/carts', comV1Body, {
      'Content-Type': 'application/json',
    });
    check(rRollback.status === 409, 'anti-rollback rejects same/lower version_code with 409');

    // Anti-hijack (403 on wrong publish token)
    const comV2Src = comV1Src.replace('1.0.0', '2.0.0').replace('100', '200').replace('g_v: i64 = 1', 'g_v: i64 = 2');
    const comV2Body = JSON.stringify({
      kind: 'game', slug: 'save-keeper', title: 'Save Keeper', author: 'IndieDev', tag: 'RPG',
      version: '2.0.0', version_code: 200, min_runtime_version: 10000,
      source: comV2Src, sha256: MC.sha256Hex(comV2Src),
      icon_bmp_base64: bmp24.toString('base64'), icon_sha256: MC.sha256Hex(bmp24),
    });

    // Official signed cart
    const offMeta = {
      kind: 'game', slug: 'official_gem', title: 'Official Gem', author: 'Ember Team', tag: 'ARCADE',
      version: '1.0.0', version_code: 100, min_runtime_version: 10000,
      source: sampleSrc, sha256: MC.sha256Hex(sampleSrc),
      icon_bmp_base64: bmp24.toString('base64'), icon_sha256: MC.sha256Hex(bmp24),
    };
    const offSig = MC.signCartMetaFull(offMeta, officialKp.seedHex);
    const rOff = await httpReq(port, 'POST', '/api/v1/carts', JSON.stringify(Object.assign({}, offMeta, {
      pubkey: offSig.pubkey, signature: offSig.signature, meta_signature: offSig.meta_signature,
    })), { 'Content-Type': 'application/json' });
    check(rOff.status === 201 && rOff.json.cart.official === true, 'official signed cart gets official=true');

    // Unsigned bootloader rejection (403)
    const badBoot = await httpReq(port, 'POST', '/api/v1/carts', JSON.stringify({
      kind: 'bootloader', slug: 'launcher', title: 'Evil Boot', author: 'Mallory', tag: 'SYSTEM',
      version: '9.9.9', version_code: 999, min_runtime_version: 10000,
      source: sampleSrc, sha256: MC.sha256Hex(sampleSrc),
    }), { 'Content-Type': 'application/json' });
    check(badBoot.status === 403, 'unsigned bootloader release rejected with 403');

    // Community-signed bootloader rejection (403)
    const commBootMeta = {
      kind: 'bootloader', slug: 'launcher', title: 'Unofficial Boot', author: 'Author', tag: 'SYSTEM',
      version: '1.3.0', version_code: 130, min_runtime_version: 10000,
      source: sampleSrc, sha256: MC.sha256Hex(sampleSrc), icon_sha256: 'none',
    };
    const commBootSig = MC.signCartMeta(commBootMeta, authorKp.seedHex);
    const rCommBoot = await httpReq(port, 'POST', '/api/v1/carts', JSON.stringify(Object.assign({}, commBootMeta, {
      pubkey: commBootSig.pubkey, signature: commBootSig.signature,
    })), { 'Content-Type': 'application/json' });
    check(rCommBoot.status === 403, 'non-official key bootloader release rejected with 403');

    // Valid official signed bootloader release (that simulates a tick-1 trap for watchdog test!)
    const trapBootSrc =
      '// @cart.version: 1.3.0\n// @cart.version_code: 130\n' +
      '@entry\nfn boot() -> i64 { return 1; }\n' +
      '@on_tick\nfn tick() { let mut z: i64 = 0; let mut x: i64 = 1 / z; cls(x); }\n';
    const goodBootMeta = {
      kind: 'bootloader', slug: 'launcher', title: 'Bootloader', author: 'Ember Team', tag: 'SYSTEM',
      version: '1.3.0', version_code: 130, min_runtime_version: 10200,
      source: trapBootSrc, sha256: MC.sha256Hex(trapBootSrc), icon_sha256: 'none',
    };
    const goodBootSig = MC.signCartMetaFull(goodBootMeta, officialKp.seedHex);
    const rGoodBoot = await httpReq(port, 'POST', '/api/v1/carts', JSON.stringify(Object.assign({}, goodBootMeta, {
      pubkey: goodBootSig.pubkey, signature: goodBootSig.signature, meta_signature: goodBootSig.meta_signature,
    })), { 'Content-Type': 'application/json' });
    check(rGoodBoot.status === 201 && rGoodBoot.json.cart.kind === 'bootloader' && rGoodBoot.json.cart.official === true,
      'official signed bootloader release accepted (201)');

    // Path traversal, bad slug, SHA mismatch, bad BMP, oversized payload
    check((await httpReq(port, 'GET', '/api/v1/carts/..%2fetc/cart.ember')).status === 400, 'path traversal %2e/%2f -> 400');
    check((await httpReq(port, 'GET', '/api/v1/carts/a'.repeat(40) + '.json')).status === 400, 'oversized slug -> 400');
    check((await httpReq(port, 'POST', '/api/v1/carts', JSON.stringify({
      kind: 'game', slug: 'bad_sha', title: 'Bad Sha', author: 'A', tag: 'GAME',
      version: '1.0.0', version_code: 100, source: sampleSrc, sha256: '0'.repeat(64),
    }), { 'Content-Type': 'application/json' })).status === 400, 'SHA-256 mismatch -> 400');
    check((await httpReq(port, 'POST', '/api/v1/carts', JSON.stringify({
      kind: 'game', slug: 'bad_bmp', title: 'Bad BMP', author: 'A', tag: 'GAME',
      version: '1.0.0', version_code: 100, source: sampleSrc, sha256: MC.sha256Hex(sampleSrc),
      icon_bmp_base64: bmp16.toString('base64'),
    }), { 'Content-Type': 'application/json' })).status === 400, 'non-24x24 BMP -> 400');
    const hugeBody = '{"source":"' + 'a'.repeat(1600000) + '"}';
    check((await httpReq(port, 'POST', '/api/v1/carts', hugeBody, { 'Content-Type': 'application/json' })).status === 413,
      'oversized body (>1.5 MiB) -> 413');

    // Query filters
    const filtered = await httpReq(port, 'GET', '/api/v1/carts?tag=ARCADE&q=gem');
    check(filtered.status === 200 && filtered.json.carts.length === 1 && filtered.json.carts[0].slug === 'official_gem',
      'GET /api/v1/carts?tag=&q= filters accurately');
    check(filtered.json.carts[0].shell === 'pocket',
      'server.cjs defaults omitted shell to "pocket"');

    // server.cjs shell parity: explicit, header-derived, and invalid (400)
    const rShellPlus = await httpReq(port, 'POST', '/api/v1/carts', JSON.stringify({
      kind: 'game', slug: 'twin_stick', title: 'Twin Stick', author: 'IndieDev', tag: 'ACTION',
      version: '1.0.0', version_code: 100, shell: 'plus',
      source: sampleSrc, sha256: MC.sha256Hex(sampleSrc),
    }), { 'Content-Type': 'application/json' });
    check(rShellPlus.status === 201 && rShellPlus.json.cart.shell === 'plus',
      'server.cjs accepts and persists explicit shell="plus"');
    const rShellHdr = await httpReq(port, 'POST', '/api/v1/carts', JSON.stringify({
      kind: 'game', slug: 'hdr_plus', title: 'Header Plus', author: 'IndieDev', tag: 'ACTION',
      version: '1.0.0', version_code: 100,
      source: plusHdrSrc, sha256: MC.sha256Hex(plusHdrSrc),
    }), { 'Content-Type': 'application/json' });
    check(rShellHdr.status === 201 && rShellHdr.json.cart.shell === 'plus',
      'server.cjs derives shell="plus" from // @cart.shell: header');
    const rShellGet = await httpReq(port, 'GET', '/api/v1/carts/hdr_plus.json');
    check(rShellGet.status === 200 && rShellGet.json.cart.shell === 'plus',
      'server.cjs /carts/<slug>.json returns shell="plus"');
    const rShellBad = await httpReq(port, 'POST', '/api/v1/carts', JSON.stringify({
      kind: 'game', slug: 'bad_shell', title: 'Bad Shell', author: 'IndieDev', tag: 'GAME',
      version: '1.0.0', version_code: 100, shell: 'PLUS',
      source: sampleSrc, sha256: MC.sha256Hex(sampleSrc),
    }), { 'Content-Type': 'application/json' });
    check(rShellBad.status === 400, 'server.cjs rejects non-strict/invalid shell with 400');

    // AuthPublishUi header parser & form validator
    check(AuthPublishUi.parseCartHeaders(plusHdrSrc).shell === 'plus',
      'AuthPublishUi.parseCartHeaders parses // @cart.shell: case-insensitively');
    check(AuthPublishUi.validatePublishForm({
      slug: 'ok_cart', title: 'Ok', author: 'Dev', tag: 'GAME', version: '1.0.0', version_code: 100,
      summary: '', changelog: '', shell: 'plus',
    }, 10) === null, 'AuthPublishUi.validatePublishForm accepts shell="plus"');
    check(AuthPublishUi.validatePublishForm({
      slug: 'ok_cart', title: 'Ok', author: 'Dev', tag: 'GAME', version: '1.0.0', version_code: 100,
      summary: '', changelog: '', shell: 'invalid',
    }, 10) !== null, 'AuthPublishUi.validatePublishForm rejects invalid shell');

    // ---- 4. Web WASM + EP.CartMarket full integration ----
    console.log('-- 4. Web WASM + EP.CartMarket integration');
    const factory = require(WASM_PATH);
    const M = await factory();
    const store = makeMemStore();
    const ns = 'ember-pocket:v1:test:';
    const installedEvents = [];
    const bootEvents = [];
    M._ec_set_bootloader_mode(1);

    const mkt = CartMarket.create({
      M,
      store,
      ns,
      fetchFn: globalThis.fetch.bind(globalThis),
      baseUrl: 'http://127.0.0.1:' + port + '/api/v1',
      devPubkeyHex: officialKp.pubkeyHex,
      onInstallCart: (rec) => installedEvents.push(rec),
      onInstallBootloader: (ovr) => bootEvents.push(ovr),
    });

    check(await mkt.refresh(), 'EP.CartMarket.refresh() succeeds against live server.cjs');
    const entries = mkt.entries();
    const idxSaveKeeper = entries.findIndex((e) => e.slug === 'save-keeper');
    const idxOfficial = entries.findIndex((e) => e.slug === 'official_gem');
    const idxBoot = entries.findIndex((e) => e.slug === 'launcher');
    check(idxSaveKeeper >= 0 && idxOfficial >= 0 && idxBoot >= 0, 'all 3 published carts present in market');
    check(M._ec_market_entry_official(idxOfficial) === 1 && M._ec_market_entry_official(idxSaveKeeper) === 0,
      'WASM verified official_gem=1 and save-keeper=0');

    // Install v1 of save-keeper & write save slot
    check(await mkt.install(idxSaveKeeper), 'EP.CartMarket installs save-keeper v1');
    check(installedEvents.length >= 1 && installedEvents[installedEvents.length - 1].official === false &&
      installedEvents[installedEvents.length - 1].shell === 'pocket',
      'community cart install record reports official=false and shell="pocket"');

    // Install twin_stick (shell="plus") and verify persisted + restored shell metadata
    const idxTwinStick = entries.findIndex((e) => e.slug === 'twin_stick');
    check(idxTwinStick >= 0 && entries[idxTwinStick].shell === 'plus', 'market entry exposes shell="plus"');
    check(await mkt.install(idxTwinStick), 'EP.CartMarket installs twin_stick (shell="plus")');
    check(installedEvents[installedEvents.length - 1].shell === 'plus',
      'onInstallCart receives rec.shell="plus" for Plus cart');
    const savedMap = JSON.parse(store.get(ns + 'mcarts'));
    check(savedMap.twin_stick && savedMap.twin_stick.shell === 'plus',
      'installed manifest persists shell="plus" for offline restore');
    const restoredInfo = mkt.restoreInstalled();
    const restoredTwin = restoredInfo.carts.find((r) => r.slug === 'twin_stick');
    check(!!restoredTwin && restoredTwin.shell === 'plus',
      'restoreInstalled preserves rec.shell="plus"');
    const saveId = CartMarket.sanitizeCartId('save-keeper');
    check(saveId === 'save_keeper', 'hyphenated slug maps to valid save id save_keeper');
    store.set(ns + 'saves:' + saveId, JSON.stringify([777, 42]));

    // Publish v2 update of save-keeper and update via EP.CartMarket -> verify saves preserved!
    const r2 = await httpReq(port, 'POST', '/api/v1/carts', comV2Body, {
      'Content-Type': 'application/json',
    });
    check(r2.status === 200, 'server accepts authorized v2 update (200)');
    check(await mkt.refresh(), 'EP.CartMarket refreshes for v2');
    const idxSaveKeeperV2 = mkt.entries().findIndex((e) => e.slug === 'save-keeper');
    check(await mkt.install(idxSaveKeeperV2), 'EP.CartMarket installs v2 update');
    check(store.get(ns + 'saves:' + saveId) === JSON.stringify([777, 42]),
      'v2 cart update preserves saves:' + saveId + ' intact');

    // the second signature of an official release: kept by the client after refresh() and in the install record (a module built before it is left as it was)
    if (typeof M._ec_market_set_entry_words === 'function') {
      const gem = mkt.entries().find((e) => e.slug === 'official_gem');
      check(gem && gem.meta_signature === offSig.meta_signature && M._ec_market_entry_official(gem._idx) === 1, 'official_gem keeps its meta_signature after refresh() and is official');
      check(await mkt.install(mkt.entries().findIndex((e) => e.slug === 'official_gem')), 'official_gem installs');
      const gemRec = JSON.parse(store.get(ns + 'mcarts')).official_gem;
      check(gemRec && gemRec.official === true && gemRec.meta_signature === offSig.meta_signature, 'the install record of official_gem keeps the meta_signature');
    } else console.log('(skipped: this module predates the second signature)');

    // Tampered hash on disk rejected by WASM _ec_market_verify_download
    fs.writeFileSync(path.join(srvCartsDir, 'official_gem', 'cart.ember'), sampleSrc + '\n// MITM tamper\n');
    const idxOff2 = mkt.entries().findIndex((e) => e.slug === 'official_gem');
    check(!(await mkt.install(idxOff2)), 'EP.CartMarket rejects tampered cart.ember download via WASM SHA-256');

    // Signed bootloader self-update + watchdog fallback on tick-1 trap
    const idxBoot2 = mkt.entries().findIndex((e) => e.slug === 'launcher');
    check(await mkt.install(idxBoot2), 'EP.CartMarket installs official signed launcher v1.3.0 override');
    check(bootEvents.length === 1 && mkt.getBootloaderOverride().version_code === 130,
      'bootloader override persisted under bootloader:override');

    // Simulate app.js boot watchdog: arm -> load override -> tick 1 traps -> quarantine & fallback!
    const ovr = mkt.getBootloaderOverride();
    mkt.armBootloaderWatchdog();
    const enc = new TextEncoder();
    const ovrBytes = enc.encode(ovr.src);
    const sp = M._ec_src_buffer(ovrBytes.length);
    M.HEAPU8.set(ovrBytes, sp);
    check(M._ec_load(ovrBytes.length, 1) === 0, 'trapping bootloader override loads @entry');
    const tickRc = M._ec_tick(0);
    check(tickRc === 1, 'trapping bootloader override traps on tick 1');
    if (tickRc !== 0) mkt.quarantineBootloaderOverride('tick 1 trap');
    check(mkt.getBootloaderOverride() === null && M._ec_bootloader_version_code() === 120,
      'watchdog quarantines trapping override and restores built-in launcher version_code');

    // Rate limit test (dedicated low-limit server)
    const rlSrv = createMarketServer({ cartsDir: path.join(scratch, 'rl_carts'), allowAnonPublish: true, rateLimitMax: 2, rateLimitWindowMs: 60000 });
    await new Promise((resolve) => rlSrv.listen(0, '127.0.0.1', resolve));
    const rlPort = rlSrv.address().port;
    try {
      await httpReq(rlPort, 'POST', '/api/v1/carts', '{}', { 'Content-Type': 'application/json' });
      await httpReq(rlPort, 'POST', '/api/v1/carts', '{}', { 'Content-Type': 'application/json' });
      const rl3 = await httpReq(rlPort, 'POST', '/api/v1/carts', '{}', { 'Content-Type': 'application/json' });
      check(rl3.status === 429, 'rate limiter returns 429 after exceeding bucket');
    } finally {
      await new Promise((resolve) => rlSrv.close(resolve));
    }
  } finally {
    await new Promise((resolve) => server.close(resolve));
  }

  console.log(checks + ' checks, ' + failures + ' failed');
  console.log('cart_market_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
}

main().catch((e) => {
  console.error('FAIL exception: ' + (e && e.stack ? e.stack : String(e)));
  process.exit(1);
});
