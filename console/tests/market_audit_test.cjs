#!/usr/bin/env node
// console/tests/market_audit_test.cjs <REPO> [<web ember_console.js>]
// Guards for the Market and the repository files around it, all run without a network:
//  1. the signing key the console pins is the key the Market signs with, and the shipped carts verify under it (no test key)
//  2. local server files are ignored by git; the CI workflows keep every merge's checks and run the plugin job on pull requests
//  3. publishing needs a session or a valid official signature (Pages Function and server.cjs); carts without owner go to an admin
//  4. cheap GET requests write nothing to the store; a counter that cannot be written never fails a download; the table is bounded
//  5. scoreboards: the first score fixes the direction of a board; delisted carts take no scores; admin delete removes by tag
//  6. ?market= links: own origin and loopback pass, any other host needs an answer; the OFFICIAL badge comes from the console's check
// Prints `market_audit_test: PASS` or exits 1. Pure 7-bit ASCII.
'use strict';

const fs = require('fs');
const http = require('http');
const os = require('os');
const path = require('path');
const { execFileSync } = require('child_process');
const { pathToFileURL } = require('url');

const args = process.argv.slice(2);
if (args.length < 1) {
  console.error('usage: market_audit_test.cjs <REPO> [<ember_console.js>]');
  process.exit(2);
}
const ROOT = path.resolve(args[0]);
const WASM_PATH = args[1] ? path.resolve(args[1]) : '';

const MC = require(path.join(ROOT, 'tools', 'market', 'crypto.cjs'));
const LB = require(path.join(ROOT, 'tools', 'market', 'leaderboards.cjs'));
const { createMarketServer } = require(path.join(ROOT, 'tools', 'market', 'server.cjs'));
const CartMarket = require(path.join(ROOT, 'web', 'console', 'cart_market.js'));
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
function read(rel) { return fs.readFileSync(path.join(ROOT, rel), 'utf8'); }

const SRC = '// @cart.version: 1.0.0\n@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() { cls(1); }\n';
const O = 'https://site.test';

class KV {
  constructor() { this.m = new Map(); this.puts = 0; this.failKeys = new Set(); }
  async get(k, t) {
    if (!this.m.has(k)) return null;
    const v = this.m.get(k);
    if (t === 'json') return JSON.parse(v);
    return v;
  }
  async put(k, v) {
    if (this.failKeys.has(k)) throw new Error('write budget used up');
    this.puts++;
    this.m.set(k, v);
  }
  async delete(k) { this.m.delete(k); }
  async list(o) {
    const p = (o && o.prefix) || '';
    return { keys: Array.from(this.m.keys()).filter((k) => k.startsWith(p)).map((name) => ({ name })) };
  }
}

function mkEnv(extra) {
  return Object.assign({
    EMBER_MARKET_KV: new KV(),
    EMBER_SESSION_SECRET: 'audit-test-secret-key-at-least-32-chars!!',
    EMBER_OAUTH_GITHUB_CLIENT_ID: 'id',
    EMBER_OAUTH_GITHUB_CLIENT_SECRET: 'sec',
    EMBER_ADMIN_EMAILS: 'admin@ember.dev',
    ASSETS: { fetch: async () => new Response('{"carts":[]}', { status: 200 }) },
  }, extra || {});
}

function rq(method, p, body, headers) {
  const h = Object.assign({ 'cf-connecting-ip': '1.1.1.1' }, body !== undefined ? { 'content-type': 'application/json' } : {}, headers || {});
  return new Request(O + p, { method, headers: h, body: body !== undefined ? (typeof body === 'string' ? body : JSON.stringify(body)) : undefined });
}

async function login(mod, env, profile) {
  env.__OAUTH_EXCHANGE = async () => profile;
  const r = await mod.onRequest({ request: rq('GET', '/api/v1/auth/login?provider=github&return_to=%2F'), env });
  const st = new URL(r.headers.get('location'), O).searchParams.get('state');
  const ck = r.headers.getSetCookie()[0].split(';')[0];
  const c = await mod.onRequest({ request: rq('GET', '/api/v1/auth/callback?code=abc&state=' + st, undefined, { cookie: ck }), env });
  const cs = c.headers.getSetCookie().map((s) => s.split(';')[0]).filter((s) => !s.endsWith('='));
  return { cookie: cs.join('; '), csrf: (cs.find((s) => s.startsWith('ember_csrf=')) || '').slice(11) };
}
function asUser(u, extra) { return Object.assign({ cookie: u.cookie, 'x-csrf-token': u.csrf }, extra || {}); }

function cartBody(slug, vc, extra) {
  return Object.assign({ slug, title: 'T ' + slug, author: 'Someone', version: '1.0.0', version_code: vc, source: SRC }, extra || {});
}

// ---------------------------------------------------------------------------------------------------------------------
function sectionKeyAndRepoFiles() {
  console.log('-- 1+2. pinned key, shipped carts, git ignore, workflows');
  // the key bytes in the C++ header (what every console build pins) are the key the JavaScript side signs with
  const hdr = read('console/core/console_catalog.hpp');
  const m = /kOfficialReleasePubKey\[32\] = \{([^}]*)\}/.exec(hdr);
  const hex = m ? (m[1].match(/0x[0-9a-fA-F]{2}/g) || []).map((x) => x.slice(2).toLowerCase()).join('') : '';
  check(hex.length === 64 && hex === MC.OFFICIAL_PUBKEY_HEX && hex === CartMarket.OFFICIAL_PUBKEY_HEX,
    'the key pinned in console_catalog.hpp is the official key of crypto.cjs and cart_market.js');
  // the shipped carts verify under exactly that key, with no test key set
  const dir = path.join(ROOT, 'market', 'carts');
  let seen = 0;
  for (const slug of fs.readdirSync(dir)) {
    const mp = path.join(dir, slug, 'meta.json');
    if (!fs.existsSync(mp)) continue;
    const meta = JSON.parse(fs.readFileSync(mp, 'utf8'));
    seen++;
    check(meta.pubkey === hex && MC.verifyCartMeta(meta), 'market/carts/' + slug + '/meta.json is signed with the pinned key and verifies');
  }
  check(seen >= 3, 'the three shipped Market carts were checked (' + seen + ')');

  // git ignore: the local server's private state
  const probes = ['market/carts/.market_state.json', 'market/carts/star_hopper/.publish_auth.json', 'market/carts/.leaderboards/ember_spark/main.json'];
  let viaGit = false;
  try {
    execFileSync('git', ['-C', ROOT, 'rev-parse', '--git-dir'], { stdio: 'ignore' });
    viaGit = true;
  } catch (e) { /* not a git checkout: read the file instead */ }
  for (const pr of probes) {
    let ignored = false;
    if (viaGit) {
      try { execFileSync('git', ['-C', ROOT, 'check-ignore', '-q', '--no-index', pr], { stdio: 'ignore' }); ignored = true; } catch (e) { ignored = false; }
    } else {
      const gi = read('.gitignore');
      ignored = gi.indexOf(path.basename(pr)) >= 0 || gi.indexOf('market/carts/.leaderboards/') >= 0;
    }
    check(ignored, pr + ' is ignored by git');
  }

  // workflows
  const wfDir = path.join(ROOT, '.github', 'workflows');
  if (fs.existsSync(wfDir)) {
    const ci = read('.github/workflows/ci.yml');
    check(/cancel-in-progress:\s*\$\{\{\s*github\.event_name == 'pull_request'\s*\}\}/.test(ci) && !/cancel-in-progress:\s*true/.test(ci),
      'ci.yml cancels older runs of a pull request only, never the checks of a merge');
    const fp = read('.github/workflows/filter-plugin.yml');
    const on = fp.slice(0, fp.indexOf('permissions:'));
    check(/pull_request:\s*\n\s+paths:/.test(on), 'filter-plugin.yml starts on pull requests with a paths filter');
    for (const p of ['src/**', 'extensions/opt/**', 'examples/filters/**', 'examples/filter_plugin/**', 'examples/music_plugin/**', 'console/core/console_music.inc']) {
      check(on.indexOf("'" + p + "'") >= 0, 'filter-plugin.yml watches ' + p);
    }
    for (const job of ['windows', 'macos-arm64', 'linux-sanitizers']) {
      const i = fp.indexOf('\n  ' + job + ':\n');
      const block = i >= 0 ? fp.slice(i, i + 200) : '';
      check(/if: github\.event_name != 'pull_request'/.test(block), 'filter-plugin.yml job ' + job + ' stays off pull requests');
    }
    const li = fp.indexOf('\n  linux:\n');
    check(li >= 0 && !/if: github\.event_name != 'pull_request'/.test(fp.slice(li, li + 120)), 'filter-plugin.yml job linux runs on pull requests');
  }
}

// ---------------------------------------------------------------------------------------------------------------------
async function sectionPublish() {
  console.log('-- 3. publishing needs a session or an official signature');
  const route = await import(pathToFileURL(path.join(ROOT, 'functions', 'api', 'v1', '[[route]].js')).href);
  const official = MC.ed25519KeypairFromSeed('101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f');
  const stranger = MC.ed25519KeypairFromSeed('303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f');
  const env = mkEnv({ EMBER_OFFICIAL_PUBKEYS: official.pubkeyHex });
  let ipn = 0;   // a new address for each request: the publish rate limit is not what is tested here
  const post = (body, h, e) => route.onRequest({ request: rq('POST', '/api/v1/carts', body, Object.assign({ 'cf-connecting-ip': '5.5.5.' + (ipn++) }, h || {})), env: e || env });

  function signed(slug, vc, kp) {
    const b = cartBody(slug, vc, { author: 'Ember Team', tag: 'ARCADE' });
    const meta = { kind: 'game', slug, version: b.version, version_code: vc, min_runtime_version: 10000, sha256: MC.sha256Hex(SRC), icon_sha256: 'none' };
    return Object.assign(b, MC.signCartMetaFull(Object.assign({}, b, meta), kp.seedHex));
  }

  check((await post(cartBody('anon_one', 1))).status === 401, 'Pages: an anonymous publish is refused');
  check((await post(cartBody('anon_two', 1), { 'x-publish-token': 'anything-at-all' })).status === 401, 'Pages: a made-up X-Publish-Token does not open publishing');
  check((await post(signed('self_made', 1, stranger))).status === 401, 'Pages: a signature from a key the sender made up does not open publishing');
  const idx0 = await (await route.onRequest({ request: rq('GET', '/api/v1/index.json'), env })).json();
  check(!idx0.carts.some((c) => ['anon_one', 'anon_two', 'self_made'].includes(c.slug)), 'Pages: the refused carts are not in the list');
  check((await post(signed('ours_ok', 1, official))).status === 201, 'Pages: a cart with a valid official signature is accepted');

  const u1 = await login(route, env, { sub: 'u1', handle: 'alice', name: 'Alice', email: 'alice@example.com' });
  const u2 = await login(route, env, { sub: 'u2', handle: 'bob', name: 'Bob', email: 'bob@example.com' });
  const adm = await login(route, env, { sub: 'adm', handle: 'root', name: 'Root', email: 'admin@ember.dev', email_verified: true });
  check((await post(cartBody('alice_game', 1), asUser(u1))).status === 201, 'Pages: a signed-in author can publish');
  check((await post(cartBody('alice_game', 2), asUser(u2))).status === 403, 'Pages: another author cannot replace it');
  check((await post(cartBody('alice_game', 2), asUser(u1))).status === 200, 'Pages: the owner can update it');

  // a game with a shader is published like any other: what it may cost the player's graphics chip is held by the compiler's limits and the console's pace, not by the Market
  const SHADER = '@shader\nfn s(x: f32, y: f32) -> i64 { return 1; }\n' + SRC;
  const withShader = (b) => Object.assign(b, { source: SHADER });
  const signedShader = (slug, vc, kp) => {
    const b = withShader(cartBody(slug, vc, { author: 'Ember Team', tag: 'ARCADE' }));
    const meta = { kind: 'game', slug, version: b.version, version_code: vc, min_runtime_version: 10000, sha256: MC.sha256Hex(SHADER), icon_sha256: 'none' };
    return Object.assign(b, MC.signCartMetaFull(Object.assign({}, b, meta), kp.seedHex));
  };
  const sh1 = await post(withShader(cartBody('alice_shader', 1)), asUser(u1));
  check(sh1.status === 201 && (await sh1.json()).ok === true, 'Pages: a cart with @shader from a signed-in author is published (' + sh1.status + ')');
  check((await post(withShader(cartBody('anon_shader', 1)))).status === 401, 'Pages, control: the same cart without a session is not');
  check((await post(signedShader('ours_shader', 1, official))).status === 201, 'Pages: an official cart with @shader is accepted');

  // what a cart may ask of the chip is asked here too, for players whose program does not know the limits yet
  const many = (n, mark) => Array.from({ length: n }, (_, i) => mark + '\nfn s' + i + '(x: f32, y: f32) -> i64 { return 1; }\n').join('') + SRC;
  const pub = async (slug, source) => { const r = await post(Object.assign(cartBody(slug, 1), { source }), asUser(u1)); return [r.status, (await r.json()).error || '']; };
  // (what is allowed is asked of the rule itself: an account may publish two carts in its first week)
  const rule = require(path.join(ROOT, 'tools', 'market', 'rules.cjs')).checkShaders;
  let got = rule(many(32, '@shader'));
  check(got.ok === true, 'the rule: 32 shaders are allowed (' + JSON.stringify(got) + ')');
  for (const [name, mark] of [['plain', '@shader'], ['blank', '@ \t\n shader'], ['comment', '@/* a */ // b\n shader'], ['long', '@/*' + 'x'.repeat(4000) + '*/shader']]) {
    got = await pub('shaders_33', many(33, mark));
    check(got[0] === 400 && /32 shaders/.test(got[1]), 'Pages: 33 shaders are refused, written ' + name + ' (' + got + ')');
  }
  got = await pub('own_names', '@shader\nfn s(x: f32, y: f32) -> i64 { return __turn(1); }\n' + SRC);
  check(got[0] === 400 && /__turn/.test(got[1]), 'Pages: a name of the console in a cart with a shader is refused and named (' + got + ')');
  got = rule('// __init\n' + SRC);
  check(got.ok === true, 'the rule: without a shader such a word is nobody\'s business (' + JSON.stringify(got) + ')');
  got = rule('// ______ part one ______ __ _\n@shader\nfn s(x: f32, y: f32) -> i64 { let a_b__c = 1; return a_b__c; }\n' + SRC);
  check(got.ok === true, 'the rule: a drawn line in a comment and two underscores inside a name are fine (' + JSON.stringify(got) + ')');
  const t0 = Date.now();
  for (const bad of ['@'.repeat(1 << 20), '@/*'.repeat(349000), '@ '.repeat(1 << 19), '@shader ' + '_'.repeat(1 << 20), '@shader ' + '_ '.repeat(1 << 19)]) rule(bad);
  check(Date.now() - t0 < 4000, 'the rule: texts of 1 MB made to be slow are not (' + (Date.now() - t0) + ' ms for five)');

  // a cart with no owner on record (published before the rule): only an admin or an official signature replaces it
  const openEnv = Object.assign({}, env, { EMBER_ALLOW_ANON_PUBLISH: '1' });
  check((await post(cartBody('orphan', 1), {}, openEnv)).status === 201, 'Pages: the private-test opt-in still allows an anonymous publish');
  check((await post(cartBody('orphan', 2), { 'x-publish-token': 'x' })).status === 401, 'Pages: a stranger cannot replace a cart that has no owner');
  check((await post(cartBody('orphan', 2), asUser(u2))).status === 403, 'Pages: a signed-in stranger cannot take over a cart that has no owner');
  check((await post(cartBody('orphan', 2), asUser(adm))).status === 200, 'Pages: an admin can replace a cart that has no owner');

  // server.cjs: the same rules (the carts folder is a new directory of the system temp folder; nothing is deleted)
  const scratch = tidy.mk('market_audit-');
  const srv = createMarketServer({ cartsDir: path.join(scratch, 'carts'), officialPubKeys: [MC.OFFICIAL_PUBKEY_HEX, official.pubkeyHex], leaderboardsDir: null });
  await new Promise((r) => srv.listen(0, '127.0.0.1', r));
  const port = srv.address().port;
  const nreq = (method, p, body, h) => new Promise((resolve, reject) => {
    const rqq = http.request({ hostname: '127.0.0.1', port, method, path: p, headers: Object.assign({ 'Content-Type': 'application/json' }, h || {}) }, (res) => {
      const ch = [];
      res.on('data', (c) => ch.push(c));
      res.on('end', () => resolve({ status: res.statusCode, text: Buffer.concat(ch).toString('utf8') }));
    });
    rqq.on('error', reject);
    if (body !== undefined) rqq.write(JSON.stringify(body));
    rqq.end();
  });
  try {
    check((await nreq('POST', '/api/v1/carts', cartBody('anon_one', 1))).status === 401, 'server.cjs: an anonymous publish is refused');
    check((await nreq('POST', '/api/v1/carts', cartBody('anon_two', 1), { 'X-Publish-Token': 'anything' })).status === 401, 'server.cjs: a made-up X-Publish-Token does not open publishing');
    check((await nreq('POST', '/api/v1/carts', signed('self_made', 1, stranger))).status === 401, 'server.cjs: a self-made key does not open publishing');
    check((await nreq('POST', '/api/v1/carts', signed('ours_ok', 1, official))).status === 201, 'server.cjs: a valid official signature is accepted');
    const list = JSON.parse((await nreq('GET', '/api/v1/index.json')).text);
    check(!list.carts.some((c) => ['anon_one', 'anon_two', 'self_made'].includes(c.slug)), 'server.cjs: the refused carts are not in the list');
    check((await nreq('POST', '/api/v1/carts', signedShader('ours_shader', 1, official))).status === 201, 'server.cjs: an official cart with @shader is accepted');
  } finally {
    await new Promise((r) => srv.close(r));
  }
  // the same on server.cjs, with publishing opened as a private test host opens it
  const srv2 = createMarketServer({ cartsDir: path.join(scratch, 'carts2'), officialPubKeys: [official.pubkeyHex], leaderboardsDir: null, allowAnonPublish: true });
  await new Promise((r) => srv2.listen(0, '127.0.0.1', r));
  const post2 = async (body) => {
    const r = await fetch('http://127.0.0.1:' + srv2.address().port + '/api/v1/carts', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) });
    return { status: r.status, text: await r.text() };
  };
  try {
    const no = await post2(withShader(cartBody('open_shader', 1))), yes = await post2(cartBody('open_plain', 1));
    check(no.status === 201, 'server.cjs: a cart with @shader that is not official is published (' + no.status + ')');
    const heavy = await post2(Object.assign(cartBody('open_many', 1), { source: many(33, '@ shader') }));
    check(heavy.status === 400 && /32 shaders/.test(heavy.text), 'server.cjs: 33 shaders are refused there too (' + heavy.status + ')');
    check(yes.status === 201, 'server.cjs: the same cart without a shader, too (' + yes.status + ')');
  } finally {
    await new Promise((r) => srv2.close(r));
  }
}

// ---------------------------------------------------------------------------------------------------------------------
async function sectionWrites() {
  console.log('-- 4. cheap requests write nothing; a counter never fails a download');
  const route = await import(pathToFileURL(path.join(ROOT, 'functions', 'api', 'v1', '[[route]].js')).href);
  const official = MC.ed25519KeypairFromSeed('101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f');
  const env = mkEnv({ EMBER_OFFICIAL_PUBKEYS: official.pubkeyHex, EMBER_ALLOW_ANON_PUBLISH: '1' });
  const kv = env.EMBER_MARKET_KV;
  const pr = await route.onRequest({ request: rq('POST', '/api/v1/carts', cartBody('counted', 1)), env });
  check(pr.status === 201, 'writes: setup cart published');
  const before = kv.puts;
  for (let i = 0; i < 50; i++) {
    const r = await route.onRequest({ request: rq('GET', '/api/v1/index.json', undefined, { 'x-ember-runtime': 'web-9.9.' + i, 'cf-connecting-ip': '2.2.2.' + (i % 200) }), env });
    if (r.status !== 200) check(false, 'writes: list GET answered ' + r.status);
  }
  check(kv.puts === before, 'writes: 50 list requests with X-Ember-Runtime made no store write (' + (kv.puts - before) + ')');
  const one = await route.onRequest({ request: rq('GET', '/api/v1/carts/counted.json'), env });
  check(one.status === 200 && kv.puts === before, 'writes: a single-cart GET made no store write');

  // a download is counted after the answer, and a counter that cannot be written does not fail it
  kv.failKeys.add('stats:v1');
  const waited = [];
  const dl = await route.onRequest({ request: rq('GET', '/api/v1/carts/counted/cart.ember', undefined, { 'x-ember-runtime': 'web-1.2.0' }), env, waitUntil: (p) => waited.push(p) });
  check(dl.status === 200 && (await dl.text()) === SRC, 'writes: a download is served although the counter cannot be written');
  await Promise.all(waited);
  const dl2 = await route.onRequest({ request: rq('GET', '/api/v1/carts/counted/cart.ember'), env });
  check(dl2.status === 200, 'writes: the same without a waitUntil hook');
  kv.failKeys.delete('stats:v1');
  const dl3 = await route.onRequest({ request: rq('GET', '/api/v1/carts/counted/cart.ember', undefined, { 'x-ember-runtime': 'web-1.2.0' }), env });
  check(dl3.status === 200 && (await kv.get('stats:v1', 'json')).cart_installs.counted >= 1, 'writes: with a working store the download is counted');

  // a refused (rate limited) request writes nothing
  for (let i = 0; i < 10; i++) await route.onRequest({ request: rq('POST', '/api/v1/telemetry/install', { slug: 'counted' }, { 'cf-connecting-ip': '4.4.4.4' }), env });
  const pAfterAccepted = kv.puts;
  const limited = await route.onRequest({ request: rq('POST', '/api/v1/telemetry/install', { slug: 'counted' }, { 'cf-connecting-ip': '4.4.4.4' }), env });
  check(limited.status === 429 && kv.puts === pAfterAccepted, 'writes: a rate limited request is refused without a store write');

  // the runtime-version table cannot grow without bound
  for (let i = 0; i < 80; i++) {
    await route.onRequest({ request: rq('POST', '/api/v1/telemetry/install', { slug: 'counted', runtime_version: 'web-1.2.' + i }, { 'cf-connecting-ip': '3.3.' + Math.floor(i / 200) + '.' + (i % 200) }), env });
  }
  await route.onRequest({ request: rq('POST', '/api/v1/telemetry/install', { slug: 'counted', runtime_version: 'x'.repeat(30) }, { 'cf-connecting-ip': '3.4.0.1' }), env });
  await route.onRequest({ request: rq('POST', '/api/v1/telemetry/install', { slug: 'counted', runtime_version: 'a_b-c' }, { 'cf-connecting-ip': '3.4.0.2' }), env });
  const st = await kv.get('stats:v1', 'json');
  check(!Object.keys(st.runtime_versions).some((k) => !/^([a-z]{2,10}-)?[0-9]{1,3}(\.[0-9]{1,3}){1,3}$/.test(k)), 'writes: only a platform word and a dotted version is taken as a runtime name');
  check(Object.keys(st.runtime_versions).length <= 32, 'writes: the runtime-version table holds at most 32 names (' + Object.keys(st.runtime_versions).length + ')');
}

// ---------------------------------------------------------------------------------------------------------------------
async function sectionBoards() {
  console.log('-- 5. scoreboards: direction, delisted carts, admin delete');
  const route = await import(pathToFileURL(path.join(ROOT, 'functions', 'api', 'v1', '[[route]].js')).href);
  const lb = await import(pathToFileURL(path.join(ROOT, 'functions', 'api', 'v1', 'leaderboards', '[[route]].js')).href);
  const env = mkEnv();
  const kv = env.EMBER_MARKET_KV;
  await kv.put('meta:lbgame', JSON.stringify({ slug: 'lbgame', kind: 'game' }));
  let n = 0;
  const lbPost = (slug, body) => lb.onRequest({ request: rq('POST', '/api/v1/leaderboards/' + slug, body, { 'cf-connecting-ip': '9.9.' + Math.floor(n / 200) + '.' + (n++ % 200) }), env });
  const lbGet = async (slug, board) => (await (await lb.onRequest({ request: rq('GET', '/api/v1/leaderboards/' + slug + '?board=' + board), env })).json()).entries;

  // a board created by a time score (lower is better): a later sender cannot turn it round
  check((await lbPost('lbgame', { tag: 'AAA', board: 'time', score: 100, higher_is_better: false })).status === 200, 'boards: a time board is created');
  for (let i = 0; i < 4; i++) await lbPost('lbgame', { tag: 'BB' + i, board: 'time', score: 50 + i, higher_is_better: false });
  const flip = await lbPost('lbgame', { tag: 'EVIL', board: 'time', score: 999999, higher_is_better: true });
  const flipJson = await flip.json();
  const tl = await lbGet('lbgame', 'time');
  check(tl.length === 6 && tl[0].tag === 'BB0' && tl[0].score === 50 && tl[tl.length - 1].tag === 'EVIL', 'boards: a later sender cannot turn a board round (best stays first)');
  check(flipJson.ok === true, 'boards: the late score itself is still accepted');
  // a board created without the flag stays higher-is-better whatever later senders say
  await lbPost('lbgame', { tag: 'CCC', board: 'main', score: 10 });
  await lbPost('lbgame', { tag: 'DDD', board: 'main', score: 20, higher_is_better: false });
  const ml = await lbGet('lbgame', 'main');
  check(ml[0].tag === 'DDD' && ml[0].score === 20, 'boards: a board made without the flag stays higher-is-better');

  // delisted and deleted carts take no scores
  await kv.put('stats:v1', JSON.stringify({ cart_overrides: { lbgame: { status: 'delisted' } }, deleted_slugs: [] }));
  check((await lbPost('lbgame', { tag: 'ZZZ', board: 'main', score: 5 })).status === 404, 'boards: a delisted cart takes no score');
  check((await lb.onRequest({ request: rq('GET', '/api/v1/leaderboards/lbgame?board=main'), env })).status === 404, 'boards: a delisted cart shows no board');
  await kv.put('stats:v1', JSON.stringify({ cart_overrides: {}, deleted_slugs: ['lbgame'] }));
  check((await lbPost('lbgame', { tag: 'ZZZ', board: 'main', score: 5 })).status === 404, 'boards: a deleted cart takes no score');
  await kv.put('stats:v1', JSON.stringify({ cart_overrides: { lbgame: { status: 'active' } }, deleted_slugs: [] }));
  check((await lbPost('lbgame', { tag: 'ZZZ', board: 'main', score: 5 })).status === 200, 'boards: an active cart takes scores again');

  // admin delete removes the player's entry from the real board keys
  const adm = await login(route, env, { sub: 'adm', handle: 'root', name: 'Root', email: 'admin@ember.dev', email_verified: true });
  const del = await route.onRequest({ request: rq('DELETE', '/api/v1/admin/leaderboards/lbgame/ddd', undefined, asUser(adm)), env });
  const delJson = await del.json();
  check(del.status === 200 && delJson.removed === true, 'boards: admin delete by player tag reports removed');
  check(!(await lbGet('lbgame', 'main')).some((e) => e.tag === 'DDD') && (await lbGet('lbgame', 'main')).some((e) => e.tag === 'CCC'), 'boards: the entry is gone from the board and the others stay');
  const del2 = await (await route.onRequest({ request: rq('DELETE', '/api/v1/admin/leaderboards/lbgame/evil?board=time', undefined, asUser(adm)), env })).json();
  check(del2.removed === true && !(await lbGet('lbgame', 'time')).some((e) => e.tag === 'EVIL'), 'boards: admin delete with ?board= removes from that board');
  const del3 = await (await route.onRequest({ request: rq('DELETE', '/api/v1/admin/leaderboards/lbgame/nobody', undefined, asUser(adm)), env })).json();
  check(del3.removed === false, 'boards: deleting a tag that is not there reports not removed');

  // server.cjs store: same direction rule and a working removal
  const store = LB.createLeaderboardStore({ dataDir: null });
  store.submitScore('1.1.1.1', 'lbgame', { tag: 'AAA', board: 'time', score: 100, higher_is_better: false });
  store.submitScore('1.1.1.2', 'lbgame', { tag: 'BBB', board: 'time', score: 50, higher_is_better: false });
  store.submitScore('1.1.1.3', 'lbgame', { tag: 'EVL', board: 'time', score: 9999, higher_is_better: true });
  const ents = store.getEntries('lbgame', 'time', 10);
  check(ents[0].tag === 'BBB' && ents[ents.length - 1].tag === 'EVL', 'boards (server.cjs): a later sender cannot turn a board round');
  check(store.removeEntry('lbgame', 'evl').removed === 1 && !store.getEntries('lbgame', 'time', 10).some((e) => e.tag === 'EVL'), 'boards (server.cjs): removal by player tag works');
  check(store.removeEntry('lbgame', 'nobody').removed === 0, 'boards (server.cjs): removing a tag that is not there reports false');
}

// ---------------------------------------------------------------------------------------------------------------------
async function sectionLinks() {
  console.log('-- 6. ?market= links and the OFFICIAL badge');
  const here = { protocol: 'https:', host: 'ember.segfault.site', origin: 'https://ember.segfault.site', pathname: '/', search: '' };
  const withQ = (q) => Object.assign({}, here, { search: q });
  const R = (q, ask) => CartMarket.resolveBaseUrl(null, withQ(q), ask);
  check(R('') === '/api/v1', 'links: no ?market= uses the page market');
  check(R('?market=https://ember.segfault.site/api/v1') === 'https://ember.segfault.site/api/v1', 'links: the page own origin passes');
  check(R('?market=/api/v1') === '/api/v1', 'links: a path on the page passes');
  check(R('?market=http://127.0.0.1:8787/api/v1') === 'http://127.0.0.1:8787/api/v1', 'links: loopback passes');
  check(R('?market=http://localhost:8787/api/v1') === 'http://localhost:8787/api/v1', 'links: localhost passes');
  check(R('?market=https://evil.example/api/v1') === '/api/v1', 'links: a foreign host is not used without an answer');
  const asked = [];
  check(R('?market=https://evil2.example/api/v1', (h) => { asked.push(h); return false; }) === '/api/v1' && asked.join() === 'evil2.example', 'links: a foreign host is asked about by name and a "no" falls back to the page market');
  check(R('?market=https://evil3.example/api/v1', (h) => h === 'evil3.example') === 'https://evil3.example/api/v1', 'links: a foreign host is used only after a "yes"');
  check(CartMarket.foreignMarketHost(withQ('?market=https://evil.example/api/v1')) === 'evil.example', 'links: foreignMarketHost names the host');
  check(CartMarket.foreignMarketHost(withQ('?market=http://127.0.0.1:1/api/v1')) === '' && CartMarket.foreignMarketHost(withQ('')) === '', 'links: no question for loopback or for no link');
  check(CartMarket.buildCartLink(withQ('?market=https://evil.example/api/v1'), 'star-hopper') === 'https://ember.segfault.site/?market_cart=star-hopper', 'links: a copied link never passes on a foreign host');
  check(CartMarket.buildCartLink(withQ('?market=http://127.0.0.1:8787/api/v1'), 'a1').indexOf('&market=') > 0, 'links: a copied link still carries a loopback market');
  for (const sneaky of ['/\t/evil.example/api', '/\n/evil.example/api', '/\r/evil.example/api', '/\\evil.example/api', '/\\/evil.example/api', '//evil.example/api', '/ /evil.example/api']) {
    const got = R('?market=' + encodeURIComponent(sneaky), () => true);
    let dest = 'none';
    if (got !== null) { try { dest = new URL(got + '/index.json', 'https://ember.segfault.site/').origin; } catch (e) { dest = 'bad'; } }
    check(got === null && !CartMarket.isAllowedMarketUrl(sneaky), 'links: a path that a browser would read as another host is refused (' + JSON.stringify(sneaky) + ' -> ' + dest + ')');
  }
  check(CartMarket.isAllowedMarketUrl('/api/v1') && CartMarket.isAllowedMarketUrl('/market-2/api_v1.x~y/'), 'links: plain paths are still allowed');
  check(R('?market=ftp://evil.example/x') === null && R('?market=javascript:alert(1)') === null, 'links: other schemes are refused');
  check(!/searchParams\.get\('market'\)/.test(read('web/console/admin/admin.js')), 'links: /admin/ takes no market address from the link');
  const pub = read('web/console/auth_publish_ui.js');
  check(/verifyOfficial/.test(pub) && /official: typeof opts\.verifyOfficial === 'function'/.test(pub), 'links: the Market list takes OFFICIAL from the console check, not from the server field');
  check(/'Another Market: ' \+ opts\.marketHost/.test(pub) && /leaveMarketHost/.test(pub) && /signs you in at ' \+ opts\.marketHost/.test(pub) && /env\.marketHost\(\)/.test(read('web/console/ui_publish.js')), 'links: the Market window, the sign-in and the publish page name a Market that came from a link, and the window leads back to ours');
  const app = read('web/console/app.js');
  check(/settleForeignMarket\(\)/.test(app) && /askForeignMarket/.test(app) && /verifyOfficial:/.test(app), 'links: the page asks before using a foreign Market and wires the console check');

  if (WASM_PATH && fs.existsSync(WASM_PATH)) {
    const factory = require(WASM_PATH);
    const M = await (factory.default || factory)();
    if (M._ec_init) M._ec_init();
    require(path.join(ROOT, 'console', 'tests', 'cart_text.cjs')).giveBaselines(M, ROOT);   // what the page does with the list of games: the module holds no text of them
    const dev = MC.ed25519KeypairFromSeed('101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f');
    const srcA = SRC;
    const srcB = SRC + '// b\n';
    const metaA = { kind: 'game', slug: 'real_one', version: '1.0.0', version_code: 100, min_runtime_version: 10000, sha256: MC.sha256Hex(srcA), icon_sha256: 'none' };
    const sigA = MC.signCartMeta(metaA, dev.seedHex);
    const stranger = MC.ed25519KeypairFromSeed('303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f');
    const metaB = { kind: 'game', slug: 'liar_one', version: '1.0.0', version_code: 100, min_runtime_version: 10000, sha256: MC.sha256Hex(srcB), icon_sha256: 'none' };
    const sigB = MC.signCartMeta(metaB, stranger.seedHex);
    const carts = [
      Object.assign({ title: 'Real', author: 'Ember Team', tag: 'GAME', size_bytes: srcA.length, has_icon: false, official: true }, metaA, sigA),
      Object.assign({ title: 'Liar', author: 'Ember Team', tag: 'GAME', size_bytes: srcB.length, has_icon: false, official: true }, metaB, sigB),
      { title: 'Plain', author: 'Someone', tag: 'GAME', size_bytes: srcB.length, has_icon: false, official: true, kind: 'game', slug: 'plain_one', version: '1.0.0', version_code: 100, min_runtime_version: 10000, sha256: MC.sha256Hex(srcB) },
    ];
    const store = (() => { const m = new Map(); return { get: (k) => (m.has(k) ? m.get(k) : null), set: (k, v) => m.set(k, String(v)), del: (k) => m.delete(k), durable: () => true }; })();
    const mk = CartMarket.create({
      M, store, ns: 'audit:', baseUrl: 'https://x.test/api/v1', devPubkeyHex: dev.pubkeyHex,
      fetchFn: async () => new Response(JSON.stringify({ carts })),
    });
    check(await mk.refresh(), 'badge: the catalog loads in the console module');
    check(typeof mk.verifiedOfficial === 'function', 'badge: the market client offers the console check');
    check(mk.verifiedOfficial(carts[0]) === true, 'badge: a cart signed with a trusted key is OFFICIAL by the console check');
    check(mk.verifiedOfficial(carts[1]) === false, 'badge: a cart signed with another key is not official although the server says so');
    check(mk.verifiedOfficial(carts[2]) === false, 'badge: an unsigned cart is not official although the server says so');
    check(mk.verifiedOfficial(Object.assign({}, carts[0], { sha256: 'f'.repeat(64) })) === false, 'badge: a different file than the one the console checked is not official');

    // the real catalog (shipped carts and the Market carts) through the same check, no test key: every cart that ships with the
    // console reads official by the console's own check. The three carts signed with the current key read official only in a
    // module that pins that key (same rebuild as the key in console_catalog.hpp), so they are counted but not required here.
    const { buildIndex } = require(path.join(ROOT, 'tools', 'market', 'build_index.cjs'));
    const outDir = tidy.mk('market_audit_idx-');
    const built = buildIndex({ cartsDir: path.join(ROOT, 'market', 'carts'), shippedDir: path.join(ROOT, 'console', 'carts'), outDir });
    const real = CartMarket.create({
      M, store: (() => { const m = new Map(); return { get: (k) => (m.has(k) ? m.get(k) : null), set: (k, v) => m.set(k, String(v)), del: (k) => m.delete(k), durable: () => true }; })(),
      ns: 'audit2:', baseUrl: 'https://x.test/api/v1',
      fetchFn: async (u) => new Response(fs.readFileSync(path.join(outDir, /\/api\/v1\/(.*)$/.exec(u)[1]))),
    });
    check(await real.refresh(), 'badge: the real catalog loads');
    const unsignedOfficial = built.carts.filter((c) => c.official && !c.pubkey);
    const signedOfficial = built.carts.filter((c) => c.official && c.pubkey);
    check(unsignedOfficial.length >= 20 && unsignedOfficial.every((c) => real.verifiedOfficial(c)), 'badge: all ' + unsignedOfficial.length + ' pre-loaded official carts still read OFFICIAL by the console check');
    console.log('(info) signed official carts that read OFFICIAL in this module: ' + signedOfficial.filter((c) => real.verifiedOfficial(c)).length + ' of ' + signedOfficial.length);
  } else {
    console.log('(no module path given: the console check of the badge was not run)');
  }
}

async function main() {
  // each section on its own: an exception in one is one failure, and the others still run
  for (const [name, fn] of [['key and repo files', sectionKeyAndRepoFiles], ['publish', sectionPublish], ['writes', sectionWrites], ['boards', sectionBoards], ['links', sectionLinks]]) {
    try {
      await fn();
    } catch (e) {
      check(false, 'section ' + name + ' stopped: ' + (e && e.message ? e.message : String(e)));
    }
  }
  console.log(checks + ' checks, ' + failures + ' failed');
  console.log('market_audit_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
}
main().catch((e) => {
  console.error('FAIL exception: ' + (e && e.stack ? e.stack : String(e)));
  process.exit(1);
});
