#!/usr/bin/env node
// console/tests/market_community_test.cjs <REPO>
// Community Market features: shareable deep links (?market_cart= / ?cart=), the ?author= catalog filter, per-user cart stars
// (POST/DELETE /api/v1/carts/<slug>/star: auth, CSRF, idempotency, rate limit, star_count + starred_by_me) on BOTH
// tools/market/server.cjs and functions/api/v1/[[route]].js (one scenario, run against each, so they stay behaviorally
// identical), plus the pure web logic: author filter, sort-by-stars, Copy Link, and the Remix / Fork source and My cart id.
// Prints `market_community_test: PASS` or exits 1. Pure 7-bit ASCII.
'use strict';

const fs = require('fs');
const http = require('http');
const os = require('os');
const path = require('path');
const { pathToFileURL } = require('url');

const args = process.argv.slice(2);
if (args.length < 1) {
  console.error('usage: market_community_test.cjs <REPO>');
  process.exit(2);
}
const ROOT = path.resolve(args[0]);

const MC = require(path.join(ROOT, 'tools', 'market', 'crypto.cjs'));
const { createMarketServer } = require(path.join(ROOT, 'tools', 'market', 'server.cjs'));
const CartMarket = require(path.join(ROOT, 'web', 'console', 'cart_market.js'));
const AuthPublishUi = require(path.join(ROOT, 'web', 'console', 'auth_publish_ui.js'));
const MyCarts = require(path.join(ROOT, 'web', 'console', 'my_carts.js'));
const CartStore = require(path.join(ROOT, 'web', 'console', 'cart_store.js'));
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
function eq(a, b, msg) {
  const x = JSON.stringify(a);
  const y = JSON.stringify(b);
  check(x === y, msg + ' (got ' + x + ', want ' + y + ')');
}

const SAMPLE_SRC = '// @cart.title: Alpha Quest\n// @cart.version: 1.0.0\n// @cart.version_code: 10000\n@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() { cls(1); }\n';

// ---------------------------------------------------------------------------------------------------------------
// 1. Pure web logic: deep links, Copy Link, author filter, sort, Remix source + My cart id
// ---------------------------------------------------------------------------------------------------------------
function runPureTests() {
  console.log('-- 1. Deep links, Copy Link, author filter, star sort, Remix (pure web logic)');

  // deep link parsing
  eq(CartMarket.parseDeepLink('?market_cart=star-hopper'), { marketCart: 'star-hopper', cart: '' }, 'parseDeepLink reads ?market_cart=');
  eq(CartMarket.parseDeepLink('?cart=ember_pinball'), { marketCart: '', cart: 'ember_pinball' }, 'parseDeepLink reads ?cart=');
  eq(CartMarket.parseDeepLink('?cart=a&market_cart=b'), { marketCart: 'b', cart: 'a' }, 'parseDeepLink reads both params');
  eq(CartMarket.parseDeepLink(''), { marketCart: '', cart: '' }, 'parseDeepLink: empty search');
  eq(CartMarket.parseDeepLink(undefined), { marketCart: '', cart: '' }, 'parseDeepLink: non-string search');
  for (const bad of ['Bad', '../x', 'a b', '1abc', 'x'.repeat(33), '%2e%2e', '<script>', 'a/b', '']) {
    const r = CartMarket.parseDeepLink('?market_cart=' + encodeURIComponent(bad) + '&cart=' + encodeURIComponent(bad));
    eq(r, { marketCart: '', cart: '' }, 'parseDeepLink drops invalid slug ' + JSON.stringify(bad));
  }
  eq(CartMarket.parseDeepLink('?market_cart=ok_1&market_cart=other').marketCart, 'ok_1', 'parseDeepLink: first value wins');
  eq(CartMarket.parseDeepLink('?x=' + 'y'.repeat(3000)), { marketCart: '', cart: '' }, 'parseDeepLink ignores an oversized query');
  eq(CartMarket.parseDeepLink('?market_cart=' + 'q'.repeat(33)).marketCart, '', 'parseDeepLink: 33-char slug rejected');

  // Copy Link builder
  const loc = { origin: 'https://ember.segfault.site', pathname: '/', search: '?cart=old&embed=0' };
  eq(CartMarket.buildCartLink(loc, 'star-hopper'), 'https://ember.segfault.site/?market_cart=star-hopper', 'buildCartLink default is a market link');
  eq(CartMarket.buildCartLink(loc, 'star-hopper', 'market'), 'https://ember.segfault.site/?market_cart=star-hopper', 'buildCartLink market');
  eq(CartMarket.buildCartLink(loc, 'star-hopper', 'play'), 'https://ember.segfault.site/?cart=star-hopper', 'buildCartLink play');
  eq(CartMarket.buildCartLink({ protocol: 'http:', host: '127.0.0.1:8787', pathname: '/console/', search: '' }, 'a1'),
    'http://127.0.0.1:8787/console/?market_cart=a1', 'buildCartLink works from protocol + host');
  eq(CartMarket.buildCartLink({ origin: 'null', protocol: 'https:', host: 'h.example', pathname: '/p', search: '' }, 'a1'),
    'https://h.example/p?market_cart=a1', 'buildCartLink ignores an opaque origin');
  eq(CartMarket.buildCartLink(loc, 'Bad Slug'), '', 'buildCartLink rejects an invalid slug');
  eq(CartMarket.buildCartLink(null, 'ok'), '', 'buildCartLink rejects a missing location');
  eq(CartMarket.buildCartLink({ origin: 'https://h.example', pathname: '/', search: '?market=' + encodeURIComponent('http://127.0.0.1:8787/api/v1') }, 'ok'),
    'https://h.example/?market_cart=ok&market=' + encodeURIComponent('http://127.0.0.1:8787/api/v1'), 'buildCartLink carries an allowed ?market= override');
  eq(CartMarket.buildCartLink({ origin: 'https://h.example', pathname: '/', search: '?market=' + encodeURIComponent('http://evil.example/api') }, 'ok'),
    'https://h.example/?market_cart=ok', 'buildCartLink drops a disallowed ?market= override');
  // a built link parses back to the same slug
  eq(CartMarket.parseDeepLink('?' + CartMarket.buildCartLink(loc, 'star-hopper', 'market').split('?')[1]).marketCart, 'star-hopper', 'market link round-trips through parseDeepLink');
  eq(CartMarket.parseDeepLink('?' + CartMarket.buildCartLink(loc, 'star-hopper', 'play').split('?')[1]).cart, 'star-hopper', 'play link round-trips through parseDeepLink');

  // author filter, author list, star sort
  const catalog = [
    { slug: 'launcher', kind: 'bootloader', title: 'Boot', author: 'Ember', official: true },
    { slug: 'a_one', kind: 'game', title: 'Zeta', author: 'Alice', tag: 'GAME', installs: 5, star_count: 2, starred_by_me: true },
    { slug: 'a_two', kind: 'game', title: 'Beta', author: 'alice ', tag: 'PUZZLE', installs: 50, star_count: 2 },
    { slug: 'b_one', kind: 'game', title: 'Alpha', author: 'Bob', tag: 'GAME', installs: 1, star_count: 9 },
    { slug: 'c_one', kind: 'game', title: 'Gamma', author: 'Carol', tag: 'GAME', official: true },
  ];
  eq(AuthPublishUi.filterMarketCatalog(catalog, '', 'ALL', 'alice').map((c) => c.slug), ['a_one', 'a_two'], 'author filter is case-insensitive and trimmed');
  eq(AuthPublishUi.filterMarketCatalog(catalog, '', 'ALL', 'ALICE').map((c) => c.slug), ['a_one', 'a_two'], 'author filter ignores case of the query');
  eq(AuthPublishUi.filterMarketCatalog(catalog, '', 'ALL', 'ali').map((c) => c.slug), [], 'author filter is an exact match, not a substring');
  eq(AuthPublishUi.filterMarketCatalog(catalog, '', 'ALL', '').length, 4, 'empty author keeps every browsable cart');
  eq(AuthPublishUi.filterMarketCatalog(catalog, '', 'ALL').length, 4, 'omitted author keeps every browsable cart (old 3-arg call)');
  eq(AuthPublishUi.filterMarketCatalog(catalog, '', 'ALL', 'Ember').length, 0, 'bootloaders stay out even when the author matches');
  eq(AuthPublishUi.filterMarketCatalog(catalog, 'beta', 'ALL', 'alice').map((c) => c.slug), ['a_two'], 'author filter combines with the text query');
  eq(AuthPublishUi.filterMarketCatalog(catalog, '', 'PUZZLE', 'alice').map((c) => c.slug), ['a_two'], 'author filter combines with the tag filter');
  eq(AuthPublishUi.filterMarketCatalog(catalog, '', 'STARRED').map((c) => c.slug), ['a_one'], 'STARRED filter keeps only starred_by_me carts');
  eq(AuthPublishUi.listMarketAuthors(catalog), ['Alice', 'Bob', 'Carol'], 'listMarketAuthors: distinct, case-insensitive, sorted, no bootloader');
  eq(AuthPublishUi.listMarketAuthors(null), [], 'listMarketAuthors tolerates null');

  eq(AuthPublishUi.sortMarketCatalog(catalog.slice(1), 'stars').map((c) => c.slug), ['b_one', 'a_two', 'a_one', 'c_one'], 'sort by stars: most first, installs break ties');
  eq(AuthPublishUi.sortMarketCatalog(catalog.slice(1), 'installs').map((c) => c.slug), ['a_two', 'a_one', 'b_one', 'c_one'], 'sort by installs');
  eq(AuthPublishUi.sortMarketCatalog(catalog.slice(1), 'title').map((c) => c.slug), ['b_one', 'a_two', 'c_one', 'a_one'], 'sort by title A-Z');
  eq(AuthPublishUi.sortMarketCatalog(catalog.slice(1), 'default').map((c) => c.slug), ['a_one', 'a_two', 'b_one', 'c_one'], 'default sort keeps catalog order');
  eq(AuthPublishUi.sortMarketCatalog(catalog.slice(1), 'nope').map((c) => c.slug), ['a_one', 'a_two', 'b_one', 'c_one'], 'unknown sort keeps catalog order');
  const before = catalog.slice(1).map((c) => c.slug);
  AuthPublishUi.sortMarketCatalog(catalog.slice(1), 'stars');
  eq(catalog.slice(1).map((c) => c.slug), before, 'sorting does not mutate the input');
  eq(AuthPublishUi.sortMarketCatalog(undefined, 'stars'), [], 'sort tolerates undefined');

  // Remix header + source
  eq(CartMarket.remixHeader({ slug: 'star-hopper', version: '1.2.3', author: 'Alice' }), '// remix of star-hopper@1.2.3 by Alice', 'remixHeader format');
  eq(CartMarket.remixHeader({ slug: 'Bad!', version: '', author: '' }), '// remix of unknown@0.0.0 by unknown', 'remixHeader falls back on bad input');
  const evilHdr = CartMarket.remixHeader({ slug: 'ok', version: '1.0.0\nfn evil()', author: 'Eve\r\nfn pwn() {}\u00e9' });
  check(evilHdr.indexOf('\n') < 0 && evilHdr.indexOf('\r') < 0 && /^[\x20-\x7e]+$/.test(evilHdr), 'remixHeader cannot be broken out of its comment line or leave 7-bit ASCII');
  check(evilHdr.startsWith('// remix of ok@1.0.0fnevil by Eve'), 'remixHeader strips unsafe version characters');
  check(CartMarket.remixHeader({ slug: 'ok', version: '1.0.0', author: 'A'.repeat(200) }).length <= 80, 'remixHeader caps the author length');
  const remixed = CartMarket.buildRemixSource(SAMPLE_SRC, { slug: 'alpha_game', version: '1.1.0', author: 'alice' });
  check(remixed.startsWith('// remix of alpha_game@1.1.0 by alice\n') && remixed.endsWith(SAMPLE_SRC), 'buildRemixSource: header line then the source unchanged');
  eq(CartMarket.buildRemixSource('', { slug: 'x' }), null, 'buildRemixSource rejects empty source');
  eq(CartMarket.buildRemixSource(null, { slug: 'x' }), null, 'buildRemixSource rejects non-string source');
  eq(CartMarket.buildRemixSource('x'.repeat(CartMarket.MAX_SOURCE_BYTES + 1), { slug: 'x' }), null, 'buildRemixSource rejects an oversized source');
  const crlf = CartMarket.buildRemixSource('fn a() {}\r\nfn b() {}\r\n', { slug: 'x_1', version: '1.0.0', author: 'bob' });
  check(crlf.startsWith('// remix of x_1@1.0.0 by bob\r\nfn a()'), 'buildRemixSource keeps CRLF files CRLF');
  check(CartMarket.buildRemixSource('\ufefffn a() {}\n', { slug: 'x_1' }).indexOf('\ufeff') < 0, 'buildRemixSource drops a byte order mark');
  // the remix header is a comment: the cart headers of the original are still read
  const hdrs = AuthPublishUi.parseCartHeaders(remixed);
  check(hdrs.title === 'Alpha Quest' && hdrs.version === '1.0.0', 'a remixed cart still carries the original cart headers after the remix line');

  // Remix lands as a new unique My cart: a fresh id every time (never the original's id or a clash), source stored as the draft
  const mem = new Map();
  const kv = {
    get: (k) => (mem.has(k) ? mem.get(k) : null),
    set: (k, v) => { mem.set(k, v); },
    del: (k) => { mem.delete(k); },
    keys: (p) => Array.from(mem.keys()).filter((k) => k.startsWith(p)),
    durable: () => true,
  };
  const NS = 'ns:';
  const mc = MyCarts.create(kv, NS);
  const store = CartStore.create(kv, NS);
  const ids = [];
  const shipped = ['last_ember', 'launcher'];
  for (let i = 0; i < 4; i++) {
    const id = mc.freeId('Alpha Quest remix', shipped.concat(mc.list().carts.map((c) => c.id)));
    store.writeEntry(id, remixed, '');
    kv.set(NS + 'saves:' + id, '[' + i + ']');
    check(mc.add({ id, title: 'Alpha Quest remix', from: 'remix', at: 1 + i }), 'remix My cart ' + id + ' registered');
    ids.push(id);
  }
  eq(ids, ['my_alpha_quest_remix', 'my_alpha_quest_remix_2', 'my_alpha_quest_remix_3', 'my_alpha_quest_remix_4'], 'repeated remixes get distinct my_ ids');
  check(ids.every((id) => /^[a-z][a-z0-9_]{0,31}$/.test(id) && id.startsWith('my_')), 'remix ids satisfy the save file id rule');
  eq(mc.list().carts.map((c) => c.from), ['remix', 'remix', 'remix', 'remix'], 'the registry keeps from: remix');
  eq(MyCarts.create(kv, NS).list().carts.map((c) => c.from), ['remix', 'remix', 'remix', 'remix'], 'from: remix survives a reload');
  eq(ids.map((id) => kv.get(NS + 'saves:' + id)), ['[0]', '[1]', '[2]', '[3]'], 'every remix keeps its own saves (no collision)');
  check(store.read(ids[1], '').entry.startsWith('// remix of alpha_game@') || String(JSON.stringify(store.read(ids[1], ''))).indexOf('remix of alpha_game@') >= 0, 'the remix draft starts with the provenance header');
  const longTitle = mc.freeId('x'.repeat(60) + ' remix', []);
  check(longTitle.length <= 32 && /^[a-z][a-z0-9_]*$/.test(longTitle), 'a long remix title still yields a valid id');

  // static hygiene of the files this feature touches
  const files = ['cart_market.js', 'auth_publish_ui.js', 'app.js', 'my_carts.js', 'console.css'].map((f) => path.join(ROOT, 'web', 'console', f));
  for (const fp of files) {
    const raw = fs.readFileSync(fp);
    check(!raw.some((b) => b > 126 || (b < 32 && b !== 9 && b !== 10 && b !== 13)), path.relative(ROOT, fp) + ' is pure 7-bit ASCII');
    if (fp.endsWith('.js')) {
      const txt = raw.toString('utf8');
      check(!/innerHTML|outerHTML|insertAdjacentHTML|document\.write|eval\(|new Function|\balert\(|\bconfirm\(|\bprompt\(|window\.open\(/.test(txt),
        path.relative(ROOT, fp) + ' has zero innerHTML, confirm, prompt, alert or other forbidden APIs');
    }
  }

  // app.js wiring (regression guards: the page reads the deep links and hands Remix to the Market Browser)
  const appJs = fs.readFileSync(path.join(ROOT, 'web', 'console', 'app.js'), 'utf8');
  check(/EP\.CartMarket\.parseDeepLink\(location\.search\)/.test(appJs), 'app.js parses the deep link query with EP.CartMarket.parseDeepLink');
  check(/const coming = publishBack \|\| bootLink \|\| heldLinkMarker \? null : await linkedGame\(\);\s*if \(coming && coming\.id\) prefs\.cart = coming\.id;/.test(appJs), 'app.js fetches the game of ?market_cart= and ?cart= before anything is opened');
  check(/link\.marketCart \|\| \(link\.cart && !gameHere\(link\.cart\) \? link\.cart : ''\)/.test(appJs) && /handleMarketDeepLinks\(coming\);/.test(appJs), 'app.js takes ?cart=<slug> from the Market when it is not installed');
  check(/onRemixCart: function \(spec\) \{ const r = remixMarketCart\(spec\); if \(r\.ok\) arrive\('code'\); return r; \}/.test(appJs) && /from:\s*'remix'/.test(appJs), 'app.js passes Remix to the Market Browser and files it as a remix My cart');
  const uiJs = fs.readFileSync(path.join(ROOT, 'web', 'console', 'auth_publish_ui.js'), 'utf8');
  check(/'Copy link'/.test(uiJs) && !/play link/i.test(uiJs) && /'Remix'/.test(uiJs) && /\/star'/.test(uiJs), 'the Market window has Copy link (one link, which plays the game), Remix and stars');
}

// ---------------------------------------------------------------------------------------------------------------
// 2. One scenario, two backends
// ---------------------------------------------------------------------------------------------------------------
function httpReq(port, method, urlPath, body, headers) {
  return new Promise((resolve, reject) => {
    const req = http.request({ hostname: '127.0.0.1', port, method, path: urlPath, headers: headers || {} }, (res) => {
      const chunks = [];
      res.on('data', (c) => chunks.push(c));
      res.on('end', () => {
        const buf = Buffer.concat(chunks);
        let json = null;
        try { json = JSON.parse(buf.toString('utf8')); } catch (e) { /* non-json */ }
        resolve({ status: res.statusCode, headers: res.headers, json });
      });
    });
    req.on('error', reject);
    if (body) req.write(body);
    req.end();
  });
}

function cookieMapFrom(list) {
  const map = {};
  for (const line of list) {
    const first = String(line).split(';')[0];
    const eqPos = first.indexOf('=');
    if (eqPos > 0) map[first.slice(0, eqPos).trim()] = first.slice(eqPos + 1).trim();
  }
  return map;
}
function cookieHeaderOf(map) {
  return Object.entries(map).filter(([, v]) => v !== '').map(([k, v]) => k + '=' + v).join('; ');
}

const PROFILES = {
  code_alice: { sub: '101', handle: 'alice', name: 'Alice Dev', email: 'alice@example.com' },
  code_bob: { sub: '202', handle: 'Bob Dev', name: 'Bob Dev', email: 'bob@example.com' },
  code_carol: { sub: '303', handle: 'carol', name: 'Carol Dev', email: 'carol@example.com' },
  code_erin: { sub: '505', handle: 'erin', name: 'Erin Dev', email: 'erin@example.com' },
  code_dave: { sub: '404', handle: 'dave', name: 'Dave Dev', email: 'dave@example.com' },
  code_admin: { sub: '999', handle: 'boss', name: 'Boss Admin', email: 'boss@ember.dev', email_verified: true },
};

async function makeNodeAdapter(scratch, name, carol) {
  let srv = null;
  let port = 0;
  const carts = path.join(scratch, name + '_carts');
  const cfg = {
    cartsDir: carts,
    sessionSecret: 'community-test-secret-32-bytes-minimum!!',
    env: {
      EMBER_OAUTH_GITHUB_CLIENT_ID: 'gh-client-1',
      EMBER_OAUTH_GITHUB_CLIENT_SECRET: 'gh-secret-1',
      EMBER_ADMIN_EMAILS: 'boss@ember.dev',
    },
    oauthExchange: async ({ provider, code }) => {
      if (provider !== 'github' || !PROFILES[code]) throw new Error('unknown test code');
      return PROFILES[code];
    },
  };
  async function start() {
    srv = createMarketServer(cfg);
    await new Promise((r) => srv.listen(0, '127.0.0.1', r));
    port = srv.address().port;
  }
  async function stop() { await new Promise((r) => srv.close(r)); srv = null; }
  await start();
  const adapter = {
    name: 'node server.cjs ' + (carol || ''),
    async call(method, p, o) {
      o = o || {};
      const headers = {};
      if (o.cookie) headers.Cookie = o.cookie;
      if (o.csrf) headers['X-CSRF-Token'] = o.csrf;
      if (o.body !== undefined) headers['Content-Type'] = 'application/json';
      const r = await httpReq(port, method, p, o.body, headers);
      return { status: r.status, json: r.json };
    },
    async login(code) {
      const l = await httpReq(port, 'GET', '/api/v1/auth/login?provider=github&return_to=%2F');
      const st = new URL(l.headers.location).searchParams.get('state');
      const c1 = cookieMapFrom(l.headers['set-cookie'] || []);
      const cb = await httpReq(port, 'GET', '/api/v1/auth/callback?code=' + code + '&state=' + encodeURIComponent(st), null, { Cookie: cookieHeaderOf(c1) });
      const c2 = cookieMapFrom(cb.headers['set-cookie'] || []);
      const cookie = cookieHeaderOf(c2);
      const me = await httpReq(port, 'GET', '/api/v1/auth/me', null, { Cookie: cookie });
      return { cookie, csrf: me.json.csrf_token, user: me.json.user };
    },
    async restart() { await stop(); await start(); },
    async persistedStarCount(slug) {
      // after a restart the stars come back from the state file
      const r = await adapter.call('GET', '/api/v1/carts/' + slug + '.json');
      return r.json && r.json.cart ? r.json.cart.star_count : -1;
    },
    close: stop,
  };
  return adapter;
}

async function importPagesFunction() {
  const src = path.join(ROOT, 'functions', 'api', 'v1', '[[route]].js');
  try {
    return await import(pathToFileURL(src).href);
  } catch (e) {
    // older Node cannot tell that this Pages module is ESM; load a copy with an .mjs name instead
    const tmp = path.join(os.tmpdir(), 'ember_pages_route_' + process.pid + '.mjs');
    fs.writeFileSync(tmp, fs.readFileSync(src));
    process.on('exit', () => { try { fs.unlinkSync(tmp); } catch (e2) { /* ignore */ } });
    return await import(pathToFileURL(tmp).href);
  }
}

async function makePagesAdapter() {
  const cfMod = await importPagesFunction();
  const kvMap = new Map();
  const mockKv = {
    get: async (k, type) => {
      if (!kvMap.has(k)) return null;
      const v = kvMap.get(k);
      if (type === 'json') return JSON.parse(v);
      return v;
    },
    put: async (k, v) => { kvMap.set(k, v); },
    delete: async (k) => { kvMap.delete(k); },
  };
  const env = {
    EMBER_MARKET_KV: mockKv,
    EMBER_SESSION_SECRET: 'cf-community-secret-key-at-least-32-chars!!',
    EMBER_OAUTH_GITHUB_CLIENT_ID: 'cf-gh-id',
    EMBER_OAUTH_GITHUB_CLIENT_SECRET: 'cf-gh-sec',
    EMBER_ADMIN_EMAILS: 'boss@ember.dev',
    __OAUTH_EXCHANGE: async ({ code }) => PROFILES[code],
  };
  const raw = (method, p, body, headers) => cfMod.onRequest({
    request: new Request('https://ember.segfault.site' + p, { method, headers: headers || {}, body: body !== undefined ? body : undefined }),
    env,
  });
  const setCookies = (headers) => (typeof headers.getSetCookie === 'function' ? headers.getSetCookie() : (headers.get('set-cookie') ? [headers.get('set-cookie')] : []));
  const adapter = {
    name: 'pages [[route]].js',
    kvMap,
    async call(method, p, o) {
      o = o || {};
      const headers = {};
      if (o.cookie) headers.cookie = o.cookie;
      if (o.csrf) headers['x-csrf-token'] = o.csrf;
      if (o.body !== undefined) headers['content-type'] = 'application/json';
      const r = await raw(method, p, o.body, headers);
      let json = null;
      try { json = JSON.parse(await r.text()); } catch (e) { /* non-json */ }
      return { status: r.status, json };
    },
    async login(code) {
      const l = await raw('GET', '/api/v1/auth/login?provider=github&return_to=%2F');
      const st = new URL(l.headers.get('location')).searchParams.get('state');
      const c1 = cookieMapFrom(setCookies(l.headers));
      const cb = await raw('GET', '/api/v1/auth/callback?code=' + code + '&state=' + encodeURIComponent(st), undefined, { cookie: cookieHeaderOf(c1) });
      const cookie = cookieHeaderOf(cookieMapFrom(setCookies(cb.headers)));
      const me = await (await raw('GET', '/api/v1/auth/me', undefined, { cookie })).json();
      return { cookie, csrf: me.csrf_token, user: me.user };
    },
    close: async () => {},
  };
  return adapter;
}

function cartBody(slug, author, versionCode, title) {
  const src = SAMPLE_SRC + '// ' + slug + ' ' + versionCode + '\n';
  return JSON.stringify({
    kind: 'game', slug, title: title || slug, author, tag: 'GAME', summary: 'Test cart ' + slug,
    version: '1.0.0', version_code: versionCode, source: src, sha256: MC.sha256Hex(src),
  });
}

async function runScenario(S) {
  const tag = S.name + ': ';
  console.log('-- 2. ' + S.name + ': author filter + stars');

  const alice = await S.login('code_alice');
  const bob = await S.login('code_bob');
  const carol = await S.login('code_carol');
  const dave = await S.login('code_dave');
  const erin = await S.login('code_erin');
  const admin = await S.login('code_admin');
  check(alice.user && bob.user && carol.user && dave.user && erin.user && admin.user.role === 'admin', tag + 'six users sign in (alice, bob, carol, dave, erin, admin)');

  const pub = (u, slug, author, vc) => S.call('POST', '/api/v1/carts', { body: cartBody(slug, author, vc), cookie: u.cookie, csrf: u.csrf });
  check((await pub(alice, 'alpha_game', 'alice', 10000)).status === 201, tag + 'alice publishes alpha_game');
  check((await pub(alice, 'alpha_two', 'Alice', 10000)).status === 201, tag + 'alice publishes alpha_two (author spelled Alice)');
  check((await pub(bob, 'beta_game', 'alice', 10000)).status === 201, tag + 'bob publishes beta_game');
  check((await S.call('GET', '/api/v1/carts/beta_game.json')).json.cart.author === 'Bob Dev', tag + 'the author of a cart is the handle of its account, whatever name the sender writes');
  check((await S.call('GET', '/api/v1/carts/alpha_two.json')).json.cart.author === 'Alice', tag + 'spelled as the sender likes it');

  // ---- author filter ----
  const slugsOf = (r) => ((r.json && r.json.carts) || []).map((c) => c.slug).sort();
  for (const base of ['/api/v1/carts', '/api/v1/index.json']) {
    const all = await S.call('GET', base);
    eq(slugsOf(all), ['alpha_game', 'alpha_two', 'beta_game'], tag + base + ' lists all three carts');
    eq(slugsOf(await S.call('GET', base + '?author=alice')), ['alpha_game', 'alpha_two'], tag + base + '?author=alice filters (author case ignored)');
    eq(slugsOf(await S.call('GET', base + '?author=ALICE')), ['alpha_game', 'alpha_two'], tag + base + '?author=ALICE filters');
    eq(slugsOf(await S.call('GET', base + '?author=' + encodeURIComponent(' Bob Dev '))), ['beta_game'], tag + base + '?author= is trimmed and matches a name with a space');
    eq(slugsOf(await S.call('GET', base + '?author=ali')), [], tag + base + '?author= is an exact match, not a substring');
    eq(slugsOf(await S.call('GET', base + '?author=nobody')), [], tag + base + '?author=nobody is empty');
    eq(slugsOf(await S.call('GET', base + '?author=')), ['alpha_game', 'alpha_two', 'beta_game'], tag + base + '?author= (empty) filters nothing');
    eq(slugsOf(await S.call('GET', base + '?author=alice&q=two')), ['alpha_two'], tag + base + ' author + q combine');
    eq(slugsOf(await S.call('GET', base + '?author=alice&tag=puzzle')), [], tag + base + ' author + tag combine');
  }

  // ---- star auth, CSRF, validation ----
  const star = (slug) => '/api/v1/carts/' + slug + '/star';
  eq((await S.call('POST', star('alpha_game'))).status, 401, tag + 'POST /star without a session is 401');
  eq((await S.call('DELETE', star('alpha_game'))).status, 401, tag + 'DELETE /star without a session is 401');
  eq((await S.call('POST', star('alpha_game'), { cookie: bob.cookie })).status, 403, tag + 'POST /star without X-CSRF-Token is 403');
  eq((await S.call('POST', star('alpha_game'), { cookie: bob.cookie, csrf: 'wrong-token' })).status, 403, tag + 'POST /star with a wrong X-CSRF-Token is 403');
  eq((await S.call('DELETE', star('alpha_game'), { cookie: bob.cookie })).status, 403, tag + 'DELETE /star without X-CSRF-Token is 403');
  eq((await S.call('POST', star('alpha_game'), { cookie: bob.cookie, csrf: alice.csrf })).status, 403, tag + "another user's CSRF token is rejected");
  eq((await S.call('POST', star('alpha_game'), { cookie: 'ember_session=garbage', csrf: bob.csrf })).status, 401, tag + 'a forged session cookie is 401');
  eq((await S.call('POST', star('Bad_Slug'), { cookie: bob.cookie, csrf: bob.csrf })).status, 400, tag + 'an invalid slug is 400');
  eq((await S.call('POST', star('no_such_cart'), { cookie: bob.cookie, csrf: bob.csrf })).status, 404, tag + 'an unknown cart is 404');
  eq((await S.call('GET', star('alpha_game'), { cookie: bob.cookie })).status, 405, tag + 'GET /star is 405 (or not a cart route)');
  eq((await S.call('PUT', star('alpha_game'), { cookie: bob.cookie, csrf: bob.csrf })).status, 405, tag + 'PUT /star is 405');
  const noStarYet = await S.call('GET', '/api/v1/carts/alpha_game.json');
  check(noStarYet.json.cart.star_count === 0 && noStarYet.json.cart.starred_by_me === false, tag + 'nothing was starred by the rejected calls');

  // ---- star, idempotency, one star per user ----
  let r = await S.call('POST', star('alpha_game'), { cookie: bob.cookie, csrf: bob.csrf });
  check(r.status === 200 && r.json.ok === true && r.json.starred === true && r.json.changed === true && r.json.star_count === 1 && r.json.slug === 'alpha_game',
    tag + 'bob stars alpha_game: starred, changed, count 1');
  r = await S.call('POST', star('alpha_game'), { cookie: bob.cookie, csrf: bob.csrf });
  check(r.status === 200 && r.json.starred === true && r.json.changed === false && r.json.star_count === 1, tag + 'a repeated POST is idempotent: not changed, still count 1');
  r = await S.call('POST', star('alpha_game'), { cookie: alice.cookie, csrf: alice.csrf });
  check(r.status === 200 && r.json.changed === true && r.json.star_count === 2, tag + 'a second user raises the count to 2');
  r = await S.call('POST', star('beta_game'), { cookie: alice.cookie, csrf: alice.csrf });
  check(r.status === 200 && r.json.star_count === 1, tag + 'alice stars beta_game (count 1)');

  // ---- star_count + starred_by_me in the catalog and cart JSON ----
  const byslug = (resp) => Object.fromEntries(((resp.json && resp.json.carts) || []).map((c) => [c.slug, c]));
  let anon = byslug(await S.call('GET', '/api/v1/index.json'));
  check(anon.alpha_game.star_count === 2 && anon.alpha_game.starred_by_me === false && anon.beta_game.star_count === 1 && anon.alpha_two.star_count === 0,
    tag + 'anonymous catalog: star_count set, starred_by_me false');
  let asBob = byslug(await S.call('GET', '/api/v1/carts', { cookie: bob.cookie }));
  check(asBob.alpha_game.starred_by_me === true && asBob.beta_game.starred_by_me === false && asBob.alpha_game.star_count === 2,
    tag + "bob's catalog: starred_by_me only on what bob starred");
  let asAlice = byslug(await S.call('GET', '/api/v1/index.json', { cookie: alice.cookie }));
  check(asAlice.alpha_game.starred_by_me === true && asAlice.beta_game.starred_by_me === true && asAlice.alpha_two.starred_by_me === false,
    tag + "alice's catalog: starred_by_me per user");
  let asCarol = byslug(await S.call('GET', '/api/v1/index.json', { cookie: carol.cookie }));
  check(asCarol.alpha_game.starred_by_me === false && asCarol.alpha_game.star_count === 2, tag + 'carol sees the counts but has no stars of her own');
  const one = await S.call('GET', '/api/v1/carts/alpha_game.json', { cookie: bob.cookie });
  check(one.json.cart.star_count === 2 && one.json.cart.starred_by_me === true, tag + 'GET /carts/<slug>.json carries star_count + starred_by_me');
  const oneAnon = await S.call('GET', '/api/v1/carts/alpha_game.json');
  check(oneAnon.json.cart.star_count === 2 && oneAnon.json.cart.starred_by_me === false, tag + 'GET /carts/<slug>.json anonymous: starred_by_me false');
  const badCookie = await S.call('GET', '/api/v1/index.json', { cookie: 'ember_session=garbage' });
  check(badCookie.status === 200 && byslug(badCookie).alpha_game.starred_by_me === false, tag + 'a bad session cookie still gets the public catalog');
  const myCarts = await S.call('GET', '/api/v1/my-carts', { cookie: alice.cookie });
  check(myCarts.status === 200 && myCarts.json.carts.find((c) => c.slug === 'alpha_game').star_count === 2, tag + 'my-carts shows star_count to the owner');

  // ---- unstar, idempotent ----
  r = await S.call('DELETE', star('alpha_game'), { cookie: bob.cookie, csrf: bob.csrf });
  check(r.status === 200 && r.json.starred === false && r.json.changed === true && r.json.star_count === 1, tag + 'DELETE removes bob\'s star (count 1)');
  r = await S.call('DELETE', star('alpha_game'), { cookie: bob.cookie, csrf: bob.csrf });
  check(r.status === 200 && r.json.starred === false && r.json.changed === false && r.json.star_count === 1, tag + 'a repeated DELETE is idempotent');
  r = await S.call('DELETE', star('alpha_game'), { cookie: carol.cookie, csrf: carol.csrf });
  check(r.status === 200 && r.json.changed === false && r.json.star_count === 1, tag + 'DELETE by a user who never starred changes nothing');
  asBob = byslug(await S.call('GET', '/api/v1/index.json', { cookie: bob.cookie }));
  check(asBob.alpha_game.starred_by_me === false && asBob.alpha_game.star_count === 1, tag + 'the catalog follows the unstar');

  // ---- sort by stars is a client concern; the catalog gives it the numbers ----
  await S.call('POST', star('beta_game'), { cookie: bob.cookie, csrf: bob.csrf });
  const sorted = AuthPublishUi.sortMarketCatalog((await S.call('GET', '/api/v1/index.json')).json.carts, 'stars').map((c) => c.slug);
  eq(sorted[0], 'beta_game', tag + 'sort-by-stars puts the most starred cart first (beta_game has 2)');

  // ---- starred carts follow a delete + re-publish: stars never leak to a new cart of the same slug ----
  await S.call('POST', star('alpha_two'), { cookie: bob.cookie, csrf: bob.csrf });
  check(byslug(await S.call('GET', '/api/v1/index.json')).alpha_two.star_count === 1, tag + 'alpha_two has one star before deletion');
  const del = await S.call('DELETE', '/api/v1/my-carts/alpha_two', { cookie: alice.cookie, csrf: alice.csrf });
  eq(del.status, 200, tag + 'alice deletes alpha_two');
  eq((await S.call('POST', star('alpha_two'), { cookie: carol.cookie, csrf: carol.csrf })).status, 404, tag + 'a deleted cart cannot be starred (404)');
  check((await pub(alice, 'alpha_two', 'alice', 10000)).status === 201, tag + 'alice re-publishes alpha_two');
  asBob = byslug(await S.call('GET', '/api/v1/index.json', { cookie: bob.cookie }));
  check(asBob.alpha_two.star_count === 0 && asBob.alpha_two.starred_by_me === false, tag + 'the re-published cart starts with zero stars');

  // ---- delisted carts cannot be starred ----
  const delist = await S.call('PATCH', '/api/v1/admin/carts/beta_game', { body: JSON.stringify({ status: 'delisted' }), cookie: admin.cookie, csrf: admin.csrf });
  eq(delist.status, 200, tag + 'admin delists beta_game');
  eq((await S.call('POST', star('beta_game'), { cookie: carol.cookie, csrf: carol.csrf })).status, 404, tag + 'a delisted cart cannot be starred (404)');
  eq((await S.call('PATCH', '/api/v1/admin/carts/beta_game', { body: JSON.stringify({ status: 'active' }), cookie: admin.cookie, csrf: admin.csrf })).status, 200, tag + 'admin relists beta_game');

  // ---- banned users ----
  const ban = await S.call('PATCH', '/api/v1/admin/users/' + encodeURIComponent(dave.user.id), { body: '{"banned":true}', cookie: admin.cookie, csrf: admin.csrf });
  eq(ban.status, 200, tag + 'admin bans dave');
  const daveStar = await S.call('POST', star('alpha_game'), { cookie: dave.cookie, csrf: dave.csrf });
  check(daveStar.status === 401 || daveStar.status === 403, tag + 'a banned user cannot star (' + daveStar.status + ')');

  // ---- per-user rate limit: 30 toggles per window, then 429; other users are unaffected ----
  let ok = 0;
  let firstLimited = 0;
  for (let i = 1; i <= 33; i++) {
    const rr = await S.call(i % 2 ? 'POST' : 'DELETE', star('alpha_game'), { cookie: erin.cookie, csrf: erin.csrf });
    if (rr.status === 200) ok++;
    else if (rr.status === 429 && !firstLimited) firstLimited = i;
  }
  check(ok === 30 && firstLimited === 31, tag + 'star toggles are rate limited per user: 30 allowed, the 31st is 429 (ok=' + ok + ', first429=' + firstLimited + ')');
  const limited = await S.call('POST', star('alpha_game'), { cookie: erin.cookie, csrf: erin.csrf });
  eq(limited.status, 429, tag + 'the limit holds until the window passes');
  const bobAgain = await S.call('POST', star('alpha_game'), { cookie: bob.cookie, csrf: bob.csrf });
  eq(bobAgain.status, 200, tag + "erin's limit does not affect bob");
  // 30 allowed calls alternate POST/DELETE and end on DELETE, so erin ends unstarred
  const erinView = byslug(await S.call('GET', '/api/v1/index.json', { cookie: erin.cookie }));
  check(erinView.alpha_game.starred_by_me === false, tag + 'a rate limited call changes no state');

  if (S.restart) {
    const before = (await S.call('GET', '/api/v1/carts/alpha_game.json')).json.cart.star_count;
    await S.restart();
    eq(await S.persistedStarCount('alpha_game'), before, tag + 'stars persist across a server restart');
    const bobKept = byslug(await S.call('GET', '/api/v1/index.json', { cookie: bob.cookie }));
    check(bobKept.alpha_game.starred_by_me === true, tag + "bob's star persists across a server restart");
  } else if (S.kvMap) {
    check(S.kvMap.has('stars:alpha_game') && S.kvMap.has('ustars:' + bob.user.id), tag + 'stars live in KV (stars:<slug> and ustars:<user>)');
    const ustars = JSON.parse(S.kvMap.get('ustars:' + bob.user.id));
    check(Array.isArray(ustars) && ustars.includes('alpha_game') && !ustars.includes('alpha_two'), tag + "the deleted cart's star was purged from bob's list");
  }
}

async function runReadOnlyPages() {
  console.log('-- 3. Pages: read-only mode (no KV) and static sanity');
  const cfMod = await importPagesFunction();
  const env = { EMBER_SESSION_SECRET: 'cf-community-secret-key-at-least-32-chars!!' };
  const r = await cfMod.onRequest({ request: new Request('https://ember.segfault.site/api/v1/index.json?author=nobody'), env });
  const doc = await r.json();
  check(r.status === 200 && Array.isArray(doc.carts) && doc.carts.length === 0, 'Pages without KV or assets: ?author= answers with an empty catalog');
  const s = await cfMod.onRequest({ request: new Request('https://ember.segfault.site/api/v1/carts/alpha_game/star', { method: 'POST' }), env });
  check(s.status === 401, 'Pages without KV: starring without a session is 401');
  const bad = await cfMod.onRequest({ request: new Request('https://ember.segfault.site/api/v1/carts/alpha_game/star', { method: 'GET' }), env });
  check(bad.status === 405, 'Pages: GET /star is 405');
}

// ---------------------------------------------------------------------------------------------------------------
// 4. The Market Browser itself, on the fake DOM (web/console/auth_publish_ui.js openMarketModal)
// ---------------------------------------------------------------------------------------------------------------
async function runMarketBrowserUi() {
  console.log('-- 4. Market Browser UI on a fake DOM: Copy Link, stars, author filter, sort, Remix, focus');
  const vm = require('vm');
  const { makeEnv } = require('./sprite_fake_dom.cjs');
  const settle = async () => { for (let i = 0; i < 25; i++) await new Promise((r) => setImmediate(r)); };
  // real loopback HTTP needs wall-clock time, not a fixed count of event loop turns (which flaked under CPU load)
  const waitFor = async (pred, ms) => { const end = Date.now() + (ms || 5000); await settle(); while (!pred() && Date.now() < end) await new Promise((r) => setTimeout(r, 10)); await settle(); };

  const env = makeEnv();
  const G = env.global;
  // what the page code touches beyond sprite_fake_dom's Node
  env.Node.prototype.remove = function () { if (this.parentNode) this.parentNode.removeChild(this); };
  env.Node.prototype.select = function () { this._selected = true; };
  env.Node.prototype.scrollIntoView = function () { this._scrolled = true; };
  env.Node.prototype.querySelector = function (sel) {
    if (sel.charAt(0) === '.') return this.byClass(sel.slice(1))[0] || null;
    return this.all((n) => n !== this && /^(INPUT|SELECT|TEXTAREA|BUTTON)$/.test(n.tagName))[0] || null;
  };
  Object.defineProperty(env.Node.prototype, 'style', { get() { if (!this._style) this._style = { setProperty() {}, removeProperty() {} }; return this._style; } });
  { const mk = env.document.createElement; env.document.createElement = (tag) => { const n = mk(tag), cl = n.classList; cl.toggle = (c, on) => { if (on === undefined ? !cl.contains(c) : on) cl.add(c); else cl.remove(c); }; return n; }; for (const e of [env.document.documentElement, env.document.body]) e.classList.toggle = () => {}; }
  // ui_kit.js draws its icons and its dialog with these
  env.document.createElementNS = (ns, tag) => env.document.createElement(tag);
  env.document.createComment = () => env.document.createElement('#comment');
  env.document.createTextNode = (text) => { const n = env.document.createElement('#text'); n.textContent = text; return n; };
  env.Node.prototype.insertBefore = function (n, at) { if (n.parentNode) n.parentNode.removeChild(n); n.parentNode = this; const i = at ? this.children.indexOf(at) : -1; if (i < 0) this.children.push(n); else this.children.splice(i, 0, n); return n; };
  env.Node.prototype.replaceWith = function (n) { const p = this.parentNode; if (p) { p.insertBefore(n, this); p.removeChild(this); } };
  env.Node.prototype.getClientRects = function () { return this.parentNode ? [1] : []; };
  env.Node.prototype.querySelectorAll = function (sel) { return this.all((n) => n !== this && sel.split(',').some((q) => (q.trim().charAt(0) === '.' ? n.classList.contains(q.trim().slice(1)) : n.tagName === q.trim().split(/[[:]/)[0].toUpperCase()))); };
  Object.defineProperty(env.Node.prototype, 'isConnected', { get() { return env.document.documentElement.contains(this); } });
  Object.assign(G, { TextEncoder, TextDecoder, URL, URLSearchParams, console, crypto: require('crypto').webcrypto, setImmediate });
  const ctx = vm.createContext(G);
  for (const f of ['ui_kit.js', 'cart_bundle.js', 'cart_market.js', 'auth_publish_ui.js', 'ui_publish.js']) {
    vm.runInContext(fs.readFileSync(path.join(ROOT, 'web', 'console', f), 'utf8'), ctx, { filename: f });
  }
  const UI = G.EP.AuthPublishUi;

  const srcAlpha = SAMPLE_SRC + '// alpha\n';
  const mkCart = (slug, author, stars, installs, over) => Object.assign({
    kind: 'game', slug, title: slug.replace('_', ' '), author, tag: 'GAME', version: '1.2.0', version_code: 10200,
    summary: 'Cart ' + slug, official: false, installs, star_count: stars, starred_by_me: false, sha256: MC.sha256Hex(slug === 'alpha_game' ? srcAlpha : 'x'),
  }, over || {});
  function makeServer(authenticated) {
    const srv = { carts: [mkCart('alpha_game', 'alice', 0, 3), mkCart('alpha_two', 'Alice', 4, 9), mkCart('beta_game', 'Bob Dev', 7, 1), mkCart('launcher', 'Ember', 0, 0, { kind: 'bootloader', official: true })],
      calls: [], authenticated };
    srv.fetch = async (url, opts) => {
      const o = opts || {};
      const u = new URL(url, 'https://ember.example');
      srv.calls.push((o.method || 'GET') + ' ' + u.pathname + ' ' + JSON.stringify(o.headers || {}));
      const json = (status, obj) => ({ ok: status >= 200 && status < 300, status, json: async () => obj, arrayBuffer: async () => new ArrayBuffer(0) });
      if (u.pathname === '/api/v1/auth/providers') return json(200, { ok: true, providers: [{ id: 'github', name: 'GitHub' }] });
      if (u.pathname === '/api/v1/auth/me') return json(200, srv.authenticated ? { ok: true, authenticated: true, user: { id: 'u1', handle: 'bob', role: 'author' }, csrf_token: 'tok123' } : { ok: true, authenticated: false, user: null, csrf_token: null });
      if (u.pathname === '/api/v1/my-carts') return json(200, { ok: true, carts: [] });
      if (u.pathname === '/api/v1/index.json') return json(200, { carts: srv.carts.map((c) => Object.assign({}, c)) });
      let m = /^\/api\/v1\/carts\/([a-z_]+)\/star$/.exec(u.pathname);
      if (m) {
        if (!srv.authenticated) return json(401, { ok: false, error: 'authentication required' });
        if ((o.headers || {})['X-CSRF-Token'] !== 'tok123') return json(403, { ok: false, error: 'invalid or missing CSRF token' });
        const c = srv.carts.find((x) => x.slug === m[1]);
        const on = o.method === 'POST';
        if (on !== c.starred_by_me) { c.starred_by_me = on; c.star_count += on ? 1 : -1; }
        return json(200, { ok: true, slug: c.slug, starred: on, changed: true, star_count: c.star_count });
      }
      m = /^\/api\/v1\/carts\/([a-z_]+)\/cart\.ember$/.exec(u.pathname);
      if (m) {
        const body = Buffer.from(m[1] === 'alpha_game' ? srcAlpha : (m[1] === 'alpha_two' ? 'tampered' : 'x'), 'utf8');
        return { ok: true, status: 200, arrayBuffer: async () => body.buffer.slice(body.byteOffset, body.byteOffset + body.length) };
      }
      m = /^\/api\/v1\/leaderboards\/([a-z_]+)$/.exec(u.pathname);
      if (m) {
        const board = u.searchParams.get('board'), facts = srv.silent ? {} : R.boardFacts(m[1], board, srv.game);
        return json(200, Object.assign({ ok: true, slug: m[1], board }, facts, { entries: (srv.scores || []).map((v, i) => ({ rank: i + 1, tag: 'P' + i, score: v })) }));
      }
      return json(404, { ok: false, error: 'nope' });
    };
    return srv;
  }

  const textOf = (n) => n.textContent;
  const buttonsIn = (root, label) => root.all((n) => n.tagName === 'BUTTON' && (typeof label === 'string' ? textOf(n) === label : label.test(textOf(n))));
  const modal = () => env.document.body.byClass('dlg-shade')[0] || null;
  const cardsOf = () => (modal() ? modal().byClass('gm-card') : []);
  const slugOfCard = (card) => card.getAttribute('data-slug');
  const click = (b) => b.dispatchEvent(new env.Event('click'));
  const change = (sel, value) => { sel.value = value; sel.dispatchEvent(new env.Event('change')); };

  async function openUi(srv, openOpts, extra) {
    const authBar = env.document.createElement('div');
    const remixed = [];
    const played = [];
    const logs = [];
    const ui = UI.create(Object.assign({
      authBar, apiBase: '/api/v1', fetchFn: srv.fetch,
      getProject: () => ({}), getCartMeta: () => ({ id: 'x', title: 'x' }),
      getLocation: () => ({ origin: 'https://ember.example', pathname: '/', search: '' }),
      onPlayMarketCart: async (slug) => { played.push(slug); return { ok: true }; },
      onRemixCart: async (spec) => { remixed.push(spec); return { ok: true, id: 'my_x' }; },
      onLog: (m, k) => logs.push([k, m]),
    }, extra || {}));
    await ui.ready;
    ui.openMarketModal(openOpts);
    await settle();
    return { ui, remixed, played, logs, authBar };
  }
  const closeAll = () => G.EP.Ui.closeAll('quiet');

  // -- a board of the site: the values as the game writes them, from what the server says of the board; no game's name stands in the page --
  const R = require(path.join(ROOT, 'tools', 'market', 'rules.cjs'));
  const boardOf = async (slug, scores, silent) => {
    const s = makeServer(false); s.scores = scores; s.silent = silent;
    const x = await openUi(s); closeAll(); x.ui.openScoreboardModal({ slug, title: slug }, false); await settle();
    const all = (tag) => modal().all((n) => n.tagName === tag).map(textOf), out = { head: all('TH').join(), rows: all('TD').filter((_, i) => i % 3 === 2).join(' | ') };
    closeAll(); return out;
  };
  eq(await boardOf('wildfire_karts', [20743, 20823, 36061]), { head: '#,Player,Time', rows: '5:45.71 | 5:47.05 | 10:01.01' }, 'the board of a cup shows times');
  eq(await boardOf('ember_brawl', [506355, 304120, 100085]), { head: '#,Player,Score', rows: 'KING 06355 | 3 WON 04120 | 1 WON 00085' }, 'the board of a ladder shows how far and how well');
  eq(await boardOf('cinder_run', [4457, 12]), { head: '#,Player,Score', rows: '4457 | 12' }, 'any other board shows its numbers');
  eq(await boardOf('wildfire_karts', [20743], true), { head: '#,Player,Score', rows: '20743' }, 'control: a server that says nothing of the board (an older one): the bare number, no error');
  // the first three places can be read in every colour set of the page (light and dark, each as the system's choice and the visitor's): 4.5:1 on the page's ground
  const css = fs.readFileSync(path.join(ROOT, 'web/console/console.css'), 'utf8');
  const lum = (hex) => { const v = [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16) / 255).map((x) => (x <= 0.03928 ? x / 12.92 : Math.pow((x + 0.055) / 1.055, 2.4))); return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2]; };
  const ratio = (x, y) => { const p = lum(x), q = lum(y); return (Math.max(p, q) + 0.05) / (Math.min(p, q) + 0.05); };
  const all = (name) => Array.from(css.matchAll(new RegExp('--' + name + ': (#[0-9a-f]{6});', 'g'))).map((m) => m[1]), pages = all('page');
  check(pages.length === 4 && [1, 2, 3].every((n) => all('rank-' + n).length === 4 && css.includes('.ep-mkt-rank-' + n + ' td { color: var(--rank-' + n + ');') && all('rank-' + n).every((c, i) => ratio(c, pages[i]) >= 4.5)), 'the first three places read in all four colour sets (' + [1, 2, 3].map((n) => all('rank-' + n).map((c, i) => ratio(c, pages[i]).toFixed(1)).join(' ')).join(' | ') + ')');
  check(['#ffb53d', '#e2e8f0', '#fdba74'].every((c) => ratio(c, pages[0]) < 4.5), 'control: the colours that stood there for both did not read on the light page');
  // -- the boards of a game: a list with the game's own names, nothing where there is one board, the field where nobody knows them --
  const openBoard = async (slug, o) => {
    const s = makeServer(false); Object.assign(s, { scores: [4457], held: null }, o || {});
    const real = s.fetch, asked = [], waits = [];
    s.fetch = (url, init) => { const m = /leaderboards\/[a-z_]+\?board=([a-z0-9_-]+)/.exec(url); if (!m) return real(url, init); asked.push(m[1]); return s.slow ? new Promise((done) => waits.push(() => done(real(url, init)))) : (s.down ? Promise.reject(new Error('no network')) : real(url, init)); };
    const x = await openUi(s); closeAll(); (o && o.ui ? o.ui(s) : x.ui).openScoreboardModal({ slug, title: slug }, false); await settle();
    const q = (tag) => modal().all((n) => n.tagName === tag);
    return { s, asked, waits, sel: () => q('SELECT')[0], field: () => q('INPUT')[0], load: () => buttonsIn(modal(), 'Show')[0], said: () => textOf(modal().byClass('ep-mkt-lb-host')[0]), q };
  };
  for (const [slug, labels] of [['wildfire_karts', 'WARM CUP,WILD CUP,HEARTH LANE,LOTUS PIER,FROSTBELL PASS,WILDFIRE RIM'], ['ember_brawl', 'WARM,WILD'], ['homefire', 'STARS,SHEEP,FLIES,PILLOWS'], ['glasskey_hall', 'CANDLESTEP,INK AND GLASS,TURRET REEL,HUSH NOCTURNE'], ['wyrm_grid', 'CLASSIC,PORTALS,DUEL'], ['romis_castle', 'CASTLE TOTAL,GLASSKEY HALL,LANTERN WALL,SPIRE FLIGHT']]) {
    const b = await openBoard(slug);
    eq([b.sel() ? b.sel().all((n) => n.tagName === 'OPTION').map(textOf).join() : 'no list', !!b.field(), !!b.load(), b.asked.join()], [labels, false, false, 'main'], slug + ': a list with the names of the game, no field');
    closeAll();
  }
  let bd = await openBoard('wildfire_karts');
  check(textOf(bd.sel().parentNode).startsWith('Board') && bd.sel().parentNode.tagName === 'LABEL', 'the list has a name for who hears the page');
  bd.s.scores = []; change(bd.sel(), 'track3'); await settle();
  eq([bd.asked.join(), bd.said()], ['main,track3', 'No scores on FROSTBELL PASS yet. Play the game, then press SELECT to send yours.'], 'a choice asks for that board and speaks of it by its name');
  closeAll();
  for (const [slug, board] of [['cinder_run', 'main'], ['ember_pinball', 'table2']]) {
    bd = await openBoard(slug, { scores: [] });
    eq([!!bd.sel(), !!bd.field(), !!bd.load(), bd.asked.join(), bd.said()], [false, false, false, board, 'No scores yet. Play the game, then press SELECT to send yours.'], slug + ': one board, nothing to choose');
    closeAll();
  }
  bd = await openBoard('alpha_game', { scores: [] });
  eq([!!bd.sel(), bd.field() && bd.field().value, !!bd.load(), bd.said()], [false, 'main', true, 'No scores on board "main" yet. Play the game, then press SELECT to send yours.'], 'a community cart keeps the field');
  bd.field().value = ' Lap '; click(bd.load()); await settle();
  eq([bd.asked.join(), bd.field().value], ['main,lap', 'lap'], 'and what is typed there is asked for');
  closeAll();
  // a community cart that names its boards in its text: the list with its names and its times, as a game of the site (board_words.js, rules.cjs)
  const named = { boards: require(path.join(ROOT, 'web', 'console', 'board_words.js')).boardsOf('// @board lap time "ONE LAP"\n// @board constructor points "BUILDER"\n').boards };
  bd = await openBoard('alpha_game', { game: named });
  eq([bd.sel() && bd.sel().all((n) => n.tagName === 'OPTION').map(textOf).join(), !!bd.field(), bd.asked.join(), bd.q('TD').map(textOf)[2], bd.q('TH').map(textOf)[2]], ['ONE LAP,BUILDER', false, 'main,lap', '1:14.28', 'Time'], 'a community cart that names its boards: its first one, with a list and its times');
  bd.s.scores = []; change(bd.sel(), 'constructor'); await settle();
  eq(bd.said(), 'No scores on BUILDER yet. Play the game, then press SELECT to send yours.', 'and the other one by its name');
  closeAll();
  bd = await openBoard('alpha_game', { game: { boards: named.boards.slice(0, 1) } });
  eq([!!bd.sel(), !!bd.field(), bd.asked.join(), bd.q('TD').map(textOf)[2]], [false, false, 'main,lap', '1:14.28'], 'with one board: nothing to choose');
  closeAll();
  bd = await openBoard('wildfire_karts', { silent: true });
  check(!bd.sel() && bd.field(), 'control: a server that names no boards (an older one): the field as before');
  closeAll();
  bd = await openBoard('wildfire_karts', { down: true });
  check(!bd.sel() && bd.field() && /cannot be reached/.test(bd.said()), 'no answer at all: the field, so one can ask again');
  bd.s.down = false; click(bd.load()); await settle();
  check(bd.sel() && !bd.field() && bd.q('TD').length === 3, 'and the first answer that names the boards turns it into the list');
  closeAll();
  // a late answer never stands under another board's name: two choices, the first answered last
  const late = async (ui) => {
    const b = await openBoard('wildfire_karts', { ui }); b.s.slow = true;
    change(b.sel(), 'track1'); change(b.sel(), 'track2'); await settle();
    b.s.scores = [5452]; b.waits[1](); await settle(); b.s.scores = [4357]; b.waits[0](); await settle();
    const got = b.q('TD').map(textOf)[2]; closeAll(); return got;
  };
  eq(await late(), '1:30.86', 'two choices in a row: the board of the last one stands, however late the other answer comes');
  {
    const text = fs.readFileSync(path.join(ROOT, 'web', 'console', 'auth_publish_ui.js'), 'utf8'), from = /            if \(mine !== asked\) return;\n(            showChoice\(boardsFrom\(doc\)\);\n)            if \(board !== of\)[^\n]*\n/;
    if (!from.test(text)) throw new Error('control: the lines are gone');
    vm.runInContext(text.replace(from, '$1'), ctx); const Bad = G.EP.AuthPublishUi; vm.runInContext(text, ctx);
    eq(await late((s) => Bad.create({ authBar: env.document.createElement('div'), apiBase: '/api/v1', fetchFn: s.fetch, getProject: () => ({}), getCartMeta: () => ({ id: 'x', title: 'x' }) })), '1:12.61', 'control: a page that takes every answer shows the first board under the name of the second');
  }
  // it is the page's own field and the page's own buttons (ui_kit.css gives them their size: a finger's width where a finger is used), and nothing of the look before
  {
    const b = await openBoard('wildfire_karts'), c = (n) => String(n.className);
    check(c(b.sel()) === 'dlg-input' && buttonsIn(modal(), /./).every((n) => /\btb-btn\b/.test(c(n))), 'the list and the buttons are the page\'s own (' + c(b.sel()) + ')');
    closeAll();
    const sheet = fs.readFileSync(path.join(ROOT, 'web/console/console.css'), 'utf8') + fs.readFileSync(path.join(ROOT, 'web/console/ui_kit.css'), 'utf8') + fs.readFileSync(path.join(ROOT, 'web/console/auth_publish_ui.js'), 'utf8');
    check(!/ep-modal|ep-mkt-lb-top|ep-mkt-board-in|ep-mkt-card|ep-pub-err/.test(sheet), 'nothing of the old window\'s look is left in the sheets or the page');
  }

  check(!/wildfire_karts|ember_brawl/.test(fs.readFileSync(path.join(ROOT, 'web/console/auth_publish_ui.js'), 'utf8') + fs.readFileSync(path.join(ROOT, 'web/console/cart_market.js'), 'utf8')), 'the page knows the displays, not the games');

  // -- deep link focus: ?market_cart=beta_game pins and highlights that cart --
  let srv = makeServer(true);
  let t = await openUi(srv, { focus: 'beta_game' });
  let cards = cardsOf();
  eq(cards.map(slugOfCard), ['beta_game', 'alpha_game', 'alpha_two'], 'focused cart is first and the bootloader is never listed');
  check(cards[0].classList.contains('gm-focus') && !cards[1].classList.contains('gm-focus'), 'the focused card is highlighted');
  check(cards[0]._scrolled === true, 'the focused card is scrolled into view');
  check(textOf(modal().byClass('ep-mkt-note')[0]) === '', 'no notice for a found cart');
  closeAll();

  // -- focus on an unknown cart: a notice, normal list --
  t = await openUi(srv, { focus: 'ghost_cart' });
  check(/no game at this link any more/.test(textOf(modal().byClass('ep-mkt-note')[0])), 'an unknown ?market_cart= shows a not-found notice');
  eq(cardsOf().length, 3, 'an unknown focus still lists the catalog');
  closeAll();
  // a click handler passes an Event as the first argument; it must not count as a focus request
  t = await openUi(srv, new env.Event('click'));
  check(!cardsOf().some((c) => c.classList.contains('gm-focus')), 'an Event argument is not a focus request');
  closeAll();

  // -- Copy Link: clipboard, then the read-only field fallback --
  let copied = '';
  G.navigator = { clipboard: { writeText: async (txt) => { copied = txt; } } };
  t = await openUi(srv);
  cards = cardsOf();
  let alpha = cards.find((c) => slugOfCard(c) === 'alpha_game');
  click(buttonsIn(alpha, 'Copy link')[0]);
  await settle();
  eq(copied, 'https://ember.example/?market_cart=alpha_game', 'Copy Link copies the ?market_cart= link');
  G.navigator = undefined;
  click(buttonsIn(alpha, 'Copy link')[0]);
  await settle();
  const box = alpha.byClass('ep-mkt-linkbox')[0];
  check(box && box.value === 'https://ember.example/?market_cart=alpha_game' && box.readOnly === true, 'without a clipboard the link is shown in a read-only field');
  closeAll();

  // -- stars: toggle, count, CSRF header, sort-by-stars --
  t = await openUi(srv);
  alpha = cardsOf().find((c) => slugOfCard(c) === 'alpha_game');
  let starBtn = buttonsIn(alpha, /^[\u2605\u2606]/)[0];
  eq(textOf(starBtn), '\u2606 0', 'an unstarred cart offers Star (0)');
  click(starBtn);
  await settle();
  starBtn = buttonsIn(alpha, /^[\u2605\u2606]/)[0];
  eq(textOf(starBtn), '\u2605 1', 'starring updates the button and the count');
  check(starBtn.getAttribute('aria-pressed') === 'true' && starBtn.classList.contains('ep-mkt-star-on'), 'a starred cart is aria-pressed');
  check(srv.calls.some((c) => c.startsWith('POST /api/v1/carts/alpha_game/star') && c.indexOf('tok123') >= 0), 'the star POST carries X-CSRF-Token');
  click(starBtn);
  await settle();
  eq(textOf(buttonsIn(alpha, /^[\u2605\u2606]/)[0]), '\u2606 0', 'a second click removes the star');
  check(srv.calls.some((c) => c.startsWith('DELETE /api/v1/carts/alpha_game/star')), 'removing a star uses DELETE');
  // sort by stars + starred filter
  const sels = modal().all((n) => n.tagName === 'SELECT');
  const sortSel = sels.find((x) => x.classList.contains('ep-mkt-sort'));
  const authorSel = sels.find((x) => x.classList.contains('ep-mkt-author-sel'));
  const whoSel = sels.find((x) => x.classList.contains('ep-mkt-who')), kindSel = sels.find((x) => x.classList.contains('ep-mkt-kind'));
  // the kind stands beside the search; the rest is behind one button that wears a dot while something of it is set
  const filterBtn = modal().byClass('mk-filter-btn')[0], filters = modal().byClass('mk-filters')[0], dot = modal().byClass('mk-dot')[0];
  check(filters.hidden === true && dot.hidden === true && filterBtn.getAttribute('aria-expanded') === 'false' && filters.all((n) => n.tagName === 'SELECT').length === 3, 'who made it, by whom and the order are behind the Filter button, which has no dot');
  click(filterBtn);
  check(filters.hidden === false && filterBtn.getAttribute('aria-expanded') === 'true', 'the Filter button shows them');
  change(sortSel, 'stars');
  eq(cardsOf().map(slugOfCard), ['beta_game', 'alpha_two', 'alpha_game'], 'Sort: most starred orders the cards by star_count');
  click(buttonsIn(cardsOf().find((c) => slugOfCard(c) === 'alpha_game'), /^[\u2605\u2606]/)[0]);
  await settle();
  eq(cardsOf().map(slugOfCard), ['beta_game', 'alpha_two', 'alpha_game'], 'a star keeps the sort consistent');
  check(dot.hidden === false && /something is set/.test(filterBtn.getAttribute('aria-label')), 'an order that was chosen gives the button its dot');
  change(whoSel, 'STARRED');
  eq(cardsOf().map(slugOfCard), ['alpha_game'], 'Starred by me shows only my stars');
  change(whoSel, 'ALL');

  // -- author filter: select and click-on-name --
  const authorNames = authorSel.children.map((o) => o.value);
  eq(authorNames, ['', 'alice', 'Bob Dev'], 'the author list holds each author once, case-insensitively');
  change(sortSel, 'default');
  change(authorSel, 'alice');
  eq(cardsOf().map(slugOfCard).sort(), ['alpha_game', 'alpha_two'], 'the author filter keeps that author only (case-insensitive)');
  change(authorSel, '');
  eq(cardsOf().length, 3, 'All authors clears the filter');
  check(dot.hidden === true, 'and with nothing set the dot is gone');
  const bobBtn = buttonsIn(cardsOf().find((c) => slugOfCard(c) === 'beta_game'), 'Bob Dev')[0];
  click(bobBtn);
  eq(cardsOf().map(slugOfCard), ['beta_game'], 'clicking an author name filters to that author');
  check(authorSel.value === 'Bob Dev' && dot.hidden === false, 'the author select follows the click, and the button has its dot');
  click(buttonsIn(filters, 'Show all')[0]);
  check(cardsOf().length === 3 && authorSel.value === '' && dot.hidden === true, 'Show all takes back what the button hides');
  // the kinds are written one way, also one that is not on our list, and it can be chosen
  const kindsSeen = kindSel.children.map((o) => [o.value, textOf(o)]);
  check(kindsSeen.every((k) => !/^[A-Z]{2,}$/.test(k[1])) && kindsSeen[0][0] === 'ALL' && kindsSeen[kindsSeen.length - 1][0] === 'GAME', 'no kind is written in capitals ' + JSON.stringify(kindsSeen.map((k) => k[1])));
  closeAll();

  // -- Remix: download, SHA check, header, hand-off; tampered source is refused --
  t = await openUi(srv);
  alpha = cardsOf().find((c) => slugOfCard(c) === 'alpha_game');
  click(buttonsIn(alpha, 'Remix')[0]);
  await waitFor(() => t.remixed.length > 0 || t.logs.some((l) => /Remixed/.test(l[1])));
  eq(t.remixed.length, 1, 'Remix hands one draft to the page');
  const spec = t.remixed[0] || {};
  check(spec.slug === 'alpha_game' && spec.version === '1.2.0' && spec.author === 'alice' && spec.title === 'alpha game', 'Remix passes slug, version, author and title');
  check(spec.source === '// remix of alpha_game@1.2.0 by alice\n' + srcAlpha, 'the remix draft is the header line plus the published source unchanged');
  check(modal() === null, 'a successful Remix closes the Market Browser');
  check(t.logs.some((l) => /Remixed/.test(l[1])), 'a remix is logged');
  t = await openUi(srv);
  const two = cardsOf().find((c) => slugOfCard(c) === 'alpha_two');
  click(buttonsIn(two, 'Remix')[0]);
  await waitFor(() => { const m = modal(); return m && /not the one the Market promised/.test(textOf(m.byClass('ep-mkt-note')[0] || { })); });
  eq(t.remixed.length, 0, 'a source that fails its SHA-256 check is not remixed');
  check(/not the one the Market promised/.test(textOf(modal().byClass('ep-mkt-note')[0])), 'the failed check is reported');
  closeAll();
  t = await openUi(srv, undefined, { onRemixCart: null });
  check(buttonsIn(cardsOf()[0], 'Remix').length === 0, 'no Remix button when the page offers no remix hook');
  closeAll();

  // -- signed out: stars say so, nothing is sent --
  const srvOut = makeServer(false);
  t = await openUi(srvOut);
  click(buttonsIn(cardsOf()[0], /^[\u2605\u2606]/)[0]);
  await settle();
  check(/Sign in/.test(textOf(modal().byClass('ep-mkt-note')[0])), 'starring while signed out asks to sign in');
  check(!srvOut.calls.some((c) => /\/star/.test(c)), 'no star request is sent while signed out');
  closeAll();
  // a catalog host without auth endpoints (read-only): no star buttons, no crash
  const roSrv = makeServer(false);
  const origFetch = roSrv.fetch;
  roSrv.fetch = async (url, o) => (String(url).indexOf('/auth/') >= 0 ? { ok: false, status: 404, json: async () => ({}) } : origFetch(url, o));
  t = await openUi(roSrv);
  check(cardsOf().length === 3 && buttonsIn(modal(), /^[\u2605\u2606]/).length === 0, 'a read-only catalog host lists carts without star buttons');
  closeAll();

  // -- account bar redraws when /auth/me answers without wiping unchanged buttons or active presses --
  {
    let signed = true;
    let authStatus = 200;
    let releaseMyCarts = null;
    const dynSrv = makeServer(false);
    const baseFetch = dynSrv.fetch;
    dynSrv.fetch = async (url, o) => {
      const s = String(url);
      if (s.indexOf('/auth/me') >= 0) {
        if (authStatus !== 200) return { ok: false, status: authStatus, json: async () => ({}) };
        return {
          ok: true, status: 200,
          json: async () => signed
            ? { ok: true, authenticated: true, user: { id: 'u1', handle: 'alice', role: 'author' }, csrf_token: 'tokA' }
            : { ok: true, authenticated: false, user: null, csrf_token: '' },
        };
      }
      if (s.indexOf('/my-carts') >= 0 && releaseMyCarts) {
        await releaseMyCarts;
      }
      return baseFetch(url, o);
    };
    const prevWin = G.window;
    G.window = G;
    const bar = env.document.createElement('div');
    let resolveCarts;
    releaseMyCarts = new Promise((res) => { resolveCarts = res; });
    const ui = UI.create({
      authBar: bar, apiBase: '/api/v1', fetchFn: dynSrv.fetch,
      getProject: () => ({}), getCartMeta: () => ({ id: 'x', title: 'x' }),
      getLocation: () => ({ origin: 'https://ember.example', pathname: '/', search: '' }),
      onLog: () => {},
    });
    await waitFor(() => /alice/.test(textOf(bar)), 2000);
    check(/alice/.test(textOf(bar)) && /Sign out/.test(textOf(bar)), 'account bar redraws as soon as /auth/me answers before /my-carts finishes');
    const firstSignOut = buttonsIn(bar, 'Sign out')[0];
    resolveCarts();
    await ui.ready;
    check(buttonsIn(bar, 'Sign out')[0] === firstSignOut, 'unchanged account bar keeps the same DOM button instance across /my-carts completion');
    await ui.refreshAuth();
    check(buttonsIn(bar, 'Sign out')[0] === firstSignOut, 'unchanged refreshAuth does not recreate account bar buttons');
    // Holding pointerdown across a changed refreshAuth defers teardown until pointerup/click
    signed = false;
    bar.dispatchEvent(new env.Event('pointerdown'));
    await ui.refreshAuth();
    check(/alice/.test(textOf(bar)) && buttonsIn(bar, 'Sign out')[0] === firstSignOut, 'account bar does not wipe buttons while pointerdown is held');
    G.fireWindow('pointerup');
    env.runTimers(10);
    await settle();
    check(/Sign in/.test(textOf(bar)) && !/alice/.test(textOf(bar)), 'account bar redraws to Sign in after pointerup releases');
    // 401 from /auth/me clears stale authenticated state
    signed = true;
    await ui.refreshAuth();
    check(/alice/.test(textOf(bar)), 'account bar redraws back to signed-in user');
    authStatus = 401;
    await ui.refreshAuth();
    check(/Sign in/.test(textOf(bar)) && !/alice/.test(textOf(bar)), '401 from /auth/me clears stale account bar state');
    G.window = prevWin;
  }
}

async function main() {
  const scratch = tidy.mk('market_community_test-');
  process.on('exit', () => { try { fs.rmSync(scratch, { recursive: true, force: true }); } catch (e) { /* ignore */ } });

  runPureTests();

  const nodeS = await makeNodeAdapter(scratch, 'node');
  try { await runScenario(nodeS); } finally { await nodeS.close(); }

  const pagesS = await makePagesAdapter();
  await runScenario(pagesS);
  await runReadOnlyPages();
  await runMarketBrowserUi();

  console.log(checks + ' checks, ' + failures + ' failed');
  console.log('market_community_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
}

main().catch((e) => {
  console.error('FAIL exception: ' + (e && e.stack ? e.stack : String(e)));
  process.exit(1);
});
