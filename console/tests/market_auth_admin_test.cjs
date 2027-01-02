#!/usr/bin/env node
// console/tests/market_auth_admin_test.cjs <REPO>
// Comprehensive test suite for Secure SSO Auth (OAuth2/OIDC+PKCE), HMAC-SHA256 sessions,
// double-submit CSRF, open-redirect guards, authenticated publishing & ownership, bans,
// telemetry/stats, Admin API RBAC & audit log, parity between tools/market/server.cjs and
// functions/api/v1/[[route]].js, and Web AuthPublishUi helpers.
// Prints `market_auth_admin_test: PASS` or exits 1. Pure 7-bit ASCII.
'use strict';

const crypto = require('crypto');
const fs = require('fs');
const http = require('http');
const os = require('os');
const path = require('path');
const { pathToFileURL } = require('url');

const args = process.argv.slice(2);
if (args.length < 1) {
  console.error('usage: market_auth_admin_test.cjs <REPO>');
  process.exit(2);
}
const ROOT = path.resolve(args[0]);

const MC = require(path.join(ROOT, 'tools', 'market', 'crypto.cjs'));
const { createMarketServer } = require(path.join(ROOT, 'tools', 'market', 'server.cjs'));
const AuthPublishUi = require(path.join(ROOT, 'web', 'console', 'auth_publish_ui.js'));
const Publish = require(path.join(ROOT, 'web', 'console', 'ui_publish.js'));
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

// The publish page's launcher preview (plan_CART_PALETTES 2.3): the nearest console colour, as console_catalog.cpp decodes an icon.
// icon_quant_vectors.json is checked against the real decoder by console_headless_test (section 48).
function runIconPreviewTests() {
  const v = JSON.parse(fs.readFileSync(path.join(ROOT, 'console', 'tests', 'icon_quant_vectors.json'), 'utf8'));
  let bad = 0;
  for (const [r, g, b, idx] of v.colours) if (AuthPublishUi.nearestConsoleColour(r, g, b).idx !== idx) bad++;
  check(v.colours.length > 200 && bad === 0, 'icon preview: nearestConsoleColour equals the decoder\'s index for all ' + v.colours.length + ' vectors (' + bad + ' differ)');
  const green = AuthPublishUi.nearestConsoleColour(0x83, 0x99, 0x5e), purple = AuthPublishUi.nearestConsoleColour(0x5b, 0x3b, 0x8c);
  check(green.dist > 0 && purple.dist > 0 && green.idx !== 255 && purple.idx !== 255, 'icon preview: a green and a purple are not console colours (they turn to ' + green.idx + ' and ' + purple.idx + ')');
  const px = new Uint8ClampedArray([0xd4, 0x40, 0x1c, 255, 0x83, 0x99, 0x5e, 255, 255, 0, 255, 255]);
  const off = AuthPublishUi.launcherIconInPlace(px);
  check(off === 1 && px[0] === 0xd4 && px[4] !== 0x83 && px[11] === 0, 'icon preview: an exact colour stays, an off-palette one is replaced and counted, magenta becomes transparent');
}

function makeBmp24(w, h) {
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

function extractCookies(setCookieHeader) {
  const list = Array.isArray(setCookieHeader)
    ? setCookieHeader
    : (setCookieHeader ? [setCookieHeader] : []);
  const map = {};
  for (const line of list) {
    const first = String(line).split(';')[0];
    const eq = first.indexOf('=');
    if (eq > 0) map[first.slice(0, eq).trim()] = first.slice(eq + 1).trim();
  }
  return { list, map };
}

function cookieHeaderFrom(map) {
  return Object.entries(map).filter(([, v]) => v !== '').map(([k, v]) => k + '=' + v).join('; ');
}

function getSetCookiesFromHeaders(headers) {
  if (typeof headers.getSetCookie === 'function') return headers.getSetCookie();
  const raw = headers.get('set-cookie');
  return raw ? [raw] : [];
}

function sha256B64url(str) {
  return crypto.createHash('sha256').update(str, 'utf8').digest('base64')
    .replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/g, '');
}

const SAMPLE_SRC = '// @cart.title: Alpha Quest\n// @cart.version: 1.0.0\n// @cart.version_code: 10000\n@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() { cls(1); }\nfn boards(i: i64) -> i64 { return i == 1 ? lb_board("table2") : lb_board("extra"); }\n';

async function runNodeServerTests(scratch) {
  console.log('-- 2. Node server.cjs SSO/PKCE, CSRF, Ownership, Bans, Telemetry & Admin API');

  // 2a. Verify dev auth is disabled by default
  const defSrv = createMarketServer({
    cartsDir: path.join(scratch, 'def_carts'),
    env: {},
  });
  await new Promise((r) => defSrv.listen(0, '127.0.0.1', r));
  const defPort = defSrv.address().port;
  try {
    const prov = await httpReq(defPort, 'GET', '/api/v1/auth/providers');
    check(prov.status === 200 && prov.json.dev_auth_enabled === false && prov.json.providers.length === 0,
      'Node default config has dev auth disabled and no unconfigured providers');
    const devLogin = await httpReq(defPort, 'GET', '/api/v1/auth/login?provider=dev');
    check(devLogin.status === 400, 'Node rejects dev login when EMBER_ALLOW_DEV_AUTH is not set');
  } finally {
    await new Promise((r) => defSrv.close(r));
  }

  // 2b. Full server with GitHub OAuth mock + Admin email bootstrap + staticWebDir
  const pendingProfiles = {
    'code_alice': { sub: '101', handle: 'alice', name: 'Alice Dev', email: 'alice@example.com' },
    'code_bob': { sub: '202', handle: 'bob', name: 'Bob Dev', email: 'bob@example.com' },
    'code_admin': { sub: '999', handle: 'boss', name: 'Boss Admin', email: 'boss@ember.dev', email_verified: true },
  };
  let lastPkceVerifier = '';

  const srv = createMarketServer({
    cartsDir: path.join(scratch, 'node_carts'),
    staticWebDir: path.join(ROOT, 'web', 'console'),
    sessionSecret: 'test-session-secret-32-bytes-minimum-key',
    rateLimitMax: 50,
    rateLimitWindowMs: 60000,
    env: {
      EMBER_OAUTH_GITHUB_CLIENT_ID: 'gh-client-1',
      EMBER_OAUTH_GITHUB_CLIENT_SECRET: 'gh-secret-1',
      EMBER_ADMIN_EMAILS: 'boss@ember.dev',
    },
    oauthExchange: async ({ provider, code, code_verifier }) => {
      lastPkceVerifier = code_verifier;
      if (provider !== 'github' || !pendingProfiles[code]) throw new Error('unknown test code');
      return pendingProfiles[code];
    },
  });
  await new Promise((r) => srv.listen(0, '127.0.0.1', r));
  const port = srv.address().port;

  // Seed a leaderboard entry for moderation testing
  // (real scoreboards: scores are posted to the public route once the cart exists; see the moderation check below)

  async function ssoLoginAs(codeKey, returnTo) {
    const q = '/api/v1/auth/login?provider=github' + (returnTo ? ('&return_to=' + encodeURIComponent(returnTo)) : '');
    const loginRes = await httpReq(port, 'GET', q);
    check(loginRes.status === 302, 'login returns 302 redirect for ' + codeKey);
    const loc = new URL(loginRes.headers.location);
    const state = loc.searchParams.get('state');
    const challenge = loc.searchParams.get('code_challenge');
    check(loc.searchParams.get('code_challenge_method') === 'S256' && !!challenge && !!state,
      'login redirect includes PKCE S256 challenge and state for ' + codeKey);
    const c1 = extractCookies(loginRes.headers['set-cookie']);
    check(c1.list.some((s) => s.includes('HttpOnly') && s.includes('SameSite=Lax') && s.startsWith('ember_oauth_state=')),
      'login sets HttpOnly SameSite=Lax signed oauth state cookie');

    const cbRes = await httpReq(port, 'GET', '/api/v1/auth/callback?code=' + codeKey + '&state=' + encodeURIComponent(state), null, {
      Cookie: cookieHeaderFrom(c1.map),
    });
    check(cbRes.status === 302, 'callback succeeds with 302 for ' + codeKey);
    check(sha256B64url(lastPkceVerifier) === challenge, 'PKCE code_verifier hashes to sent code_challenge');
    const c2 = extractCookies(cbRes.headers['set-cookie']);
    check(c2.list.some((s) => s.startsWith('ember_session=') && s.includes('HttpOnly') && s.includes('SameSite=Lax')),
      'callback issues HttpOnly SameSite=Lax session cookie');

    const meRes = await httpReq(port, 'GET', '/api/v1/auth/me', null, {
      Cookie: cookieHeaderFrom(c2.map),
    });
    check(meRes.status === 200 && meRes.json.authenticated === true && !!meRes.json.csrf_token,
      '/auth/me returns authenticated user + csrf_token for ' + codeKey);

    return {
      cookies: c2.map,
      cookieHdr: cookieHeaderFrom(c2.map),
      csrf: meRes.json.csrf_token,
      user: meRes.json.user,
      state,
      oauthCookie: cookieHeaderFrom(c1.map),
      redirectLocation: cbRes.headers.location,
    };
  }

  try {
    // Static Admin Panel served at /admin/
    const adminPage = await httpReq(port, 'GET', '/admin/');
    check(adminPage.status === 200 && adminPage.text.includes('Ember Market Admin') && adminPage.text.includes('admin.js'),
      'server.cjs serves standalone admin panel at /admin/');

    // Open-redirect rejection
    for (const badRet of ['https://evil.com', '//evil.com', '/\\evil.com', '/foo/../bar', 'javascript:alert(1)']) {
      const r = await httpReq(port, 'GET', '/api/v1/auth/login?provider=github&return_to=' + encodeURIComponent(badRet));
      check(r.status === 400, 'open-redirect rejected for return_to=' + badRet);
    }

    // OAuth state validation failures
    const noCookieCb = await httpReq(port, 'GET', '/api/v1/auth/callback?code=code_alice&state=fake_state');
    check(noCookieCb.status === 400, 'callback without oauth state cookie rejected (400)');

    // Alice signs in with safe return_to
    const alice = await ssoLoginAs('code_alice', '/admin/?tab=overview');
    check(alice.redirectLocation === '/admin/?tab=overview' && alice.user.role === 'author',
      'Alice redirects to safe return_to and gets author role');

    // Replay of same OAuth state must fail (single-use)
    const replayCb = await httpReq(port, 'GET', '/api/v1/auth/callback?code=code_alice&state=' + encodeURIComponent(alice.state), null, {
      Cookie: alice.oauthCookie,
    });
    check(replayCb.status === 400, 'replaying used OAuth state is rejected (400)');

    // HMAC session tamper rejection
    const tamperedCookie = 'ember_session=' + alice.cookies.ember_session.slice(0, -1) +
      (alice.cookies.ember_session.endsWith('A') ? 'B' : 'A');
    const tamperMe = await httpReq(port, 'GET', '/api/v1/auth/me', null, { Cookie: tamperedCookie });
    check(tamperMe.status === 200 && tamperMe.json.authenticated === false, 'tampered HMAC session rejected by /auth/me');
    const tamperPost = await httpReq(port, 'POST', '/api/v1/carts', '{}', {
      'Content-Type': 'application/json',
      Cookie: tamperedCookie,
      'X-CSRF-Token': alice.csrf,
    });
    check(tamperPost.status === 401, 'tampered HMAC session rejected with 401 on POST /carts');

    // CSRF enforcement on POST /carts & POST /auth/logout
    const cartV1 = JSON.stringify({
      kind: 'game', slug: 'alpha_game', title: 'Alpha Game', author: 'alice', tag: 'ACTION',
      summary: 'Test cart', version: '1.0.0', version_code: 10000, source: SAMPLE_SRC,
      sha256: MC.sha256Hex(SAMPLE_SRC),
    });
    const noCsrfPost = await httpReq(port, 'POST', '/api/v1/carts', cartV1, {
      'Content-Type': 'application/json',
      Cookie: alice.cookieHdr,
    });
    check(noCsrfPost.status === 403, 'POST /carts without X-CSRF-Token rejected (403)');
    const badCsrfPost = await httpReq(port, 'POST', '/api/v1/carts', cartV1, {
      'Content-Type': 'application/json',
      Cookie: alice.cookieHdr,
      'X-CSRF-Token': 'wrong-csrf-token',
    });
    check(badCsrfPost.status === 403, 'POST /carts with wrong X-CSRF-Token rejected (403)');
    const noCsrfLogout = await httpReq(port, 'POST', '/api/v1/auth/logout', '', {
      Cookie: alice.cookieHdr,
    });
    check(noCsrfLogout.status === 403, 'POST /auth/logout without X-CSRF-Token rejected (403)');

    // Valid authenticated publish by Alice
    const pub1 = await httpReq(port, 'POST', '/api/v1/carts', cartV1, {
      'Content-Type': 'application/json',
      Cookie: alice.cookieHdr,
      'X-CSRF-Token': alice.csrf,
    });
    check(pub1.status === 201 && pub1.json.cart.owner_id === alice.user.id && pub1.json.cart.owner_handle === 'alice',
      'Alice publishes alpha_game v1.0.0 (201) with owner_id bound');

    // Non-admin cannot set official: true or kind: bootloader
    const tryOfficial = await httpReq(port, 'POST', '/api/v1/carts', JSON.stringify({
      kind: 'game', slug: 'fake_off', title: 'Fake Official', author: 'alice', tag: 'GAME',
      official: true, version: '1.0.0', version_code: 10000, source: SAMPLE_SRC, sha256: MC.sha256Hex(SAMPLE_SRC),
    }), {
      'Content-Type': 'application/json',
      Cookie: alice.cookieHdr,
      'X-CSRF-Token': alice.csrf,
    });
    check(tryOfficial.status === 403, 'non-admin claiming official=true rejected (403)');

    // GET /api/v1/my-carts
    const myUnauth = await httpReq(port, 'GET', '/api/v1/my-carts');
    check(myUnauth.status === 401, 'unauthenticated /my-carts returns 401');
    const myAlice = await httpReq(port, 'GET', '/api/v1/my-carts', null, { Cookie: alice.cookieHdr });
    check(myAlice.status === 200 && myAlice.json.carts.length === 1 && myAlice.json.carts[0].slug === 'alpha_game',
      'Alice /my-carts returns her published cart');

    // User B cannot overwrite User A's slug!
    const bob = await ssoLoginAs('code_bob', '/');
    const cartV2 = JSON.stringify({
      kind: 'game', slug: 'alpha_game', title: 'Hijacked', author: 'bob', tag: 'ACTION',
      version: '2.0.0', version_code: 20000, source: SAMPLE_SRC + '// v2\n',
      sha256: MC.sha256Hex(SAMPLE_SRC + '// v2\n'),
    });
    const bobHijack = await httpReq(port, 'POST', '/api/v1/carts', cartV2, {
      'Content-Type': 'application/json',
      Cookie: bob.cookieHdr,
      'X-CSRF-Token': bob.csrf,
    });
    check(bobHijack.status === 403, 'User B (bob) cannot overwrite User A (alice) cart slug (403)');

    // Alice can update her own cart to v1.1.0, and rollback is rejected (409)
    const aliceV11 = JSON.stringify({
      kind: 'game', slug: 'alpha_game', title: 'Alpha Game', author: 'alice', tag: 'ACTION',
      version: '1.1.0', version_code: 10100, source: SAMPLE_SRC + '// v1.1\n',
      sha256: MC.sha256Hex(SAMPLE_SRC + '// v1.1\n'),
    });
    const pub2 = await httpReq(port, 'POST', '/api/v1/carts', aliceV11, {
      'Content-Type': 'application/json',
      Cookie: alice.cookieHdr,
      'X-CSRF-Token': alice.csrf,
    });
    check(pub2.status === 200 && pub2.json.cart.version_code === 10100, 'Alice updates her own cart to v1.1.0 (200)');
    const rollback = await httpReq(port, 'POST', '/api/v1/carts', aliceV11, {
      'Content-Type': 'application/json',
      Cookie: alice.cookieHdr,
      'X-CSRF-Token': alice.csrf,
    });
    check(rollback.status === 409, 'monotonic version_code rejects duplicate version_code (409)');

    // Telemetry: cart download + POST /telemetry/install
    const dl = await httpReq(port, 'GET', '/api/v1/carts/alpha_game/cart.ember', null, {
      'X-Ember-Runtime': 'web-1.2.0',
    });
    check(dl.status === 200, 'downloading active cart.ember succeeds');
    const tel = await httpReq(port, 'POST', '/api/v1/telemetry/install',
      JSON.stringify({ slug: 'alpha_game', runtime_version: 'desktop-1.2.0' }),
      { 'Content-Type': 'application/json' }
    );
    check(tel.status === 200 && tel.json.ok === true, 'POST /telemetry/install succeeds');

    // OAuth cancel (?error=access_denied) redirects cleanly with ?auth_error=access_denied
    const cancelLogin = await httpReq(port, 'GET', '/api/v1/auth/login?provider=github&return_to=%2F%3Ftab%3Dcode');
    const cancelLoc = new URL(cancelLogin.headers.location);
    const cancelState = cancelLoc.searchParams.get('state');
    const cancelOauthCookie = (cancelLogin.headers['set-cookie'] || []).map((c) => c.split(';')[0]).join('; ');
    const cancelCb = await httpReq(port, 'GET',
      '/api/v1/auth/callback?error=access_denied&state=' + encodeURIComponent(cancelState),
      null, { Cookie: cancelOauthCookie });
    check(cancelCb.status === 302 && cancelCb.headers.location === '/?tab=code&auth_error=access_denied',
      'OAuth cancel redirects cleanly to return_to with auth_error param');

    // Owner DELETE /api/v1/my-carts/:slug (non-owner 403, missing CSRF 403, owner 200)
    const bobTempCart = JSON.stringify({
      kind: 'game', slug: 'bob_temp', title: 'Bob Temp', author: 'bob', tag: 'GAME',
      version: '1.0.0', version_code: 10000, source: SAMPLE_SRC, sha256: MC.sha256Hex(SAMPLE_SRC),
    });
    const bobPub = await httpReq(port, 'POST', '/api/v1/carts', bobTempCart, {
      'Content-Type': 'application/json', Cookie: bob.cookieHdr, 'X-CSRF-Token': bob.csrf,
    });
    check(bobPub.status === 201, 'Bob publishes bob_temp cart (201)');
    const aliceDelBob = await httpReq(port, 'DELETE', '/api/v1/my-carts/bob_temp', null, {
      Cookie: alice.cookieHdr, 'X-CSRF-Token': alice.csrf,
    });
    check(aliceDelBob.status === 403, 'non-owner cannot DELETE /my-carts/:slug (403)');
    const bobDelNoCsrf = await httpReq(port, 'DELETE', '/api/v1/my-carts/bob_temp', null, {
      Cookie: bob.cookieHdr,
    });
    check(bobDelNoCsrf.status === 403, 'DELETE /my-carts/:slug rejects missing CSRF (403)');
    const bobDelOk = await httpReq(port, 'DELETE', '/api/v1/my-carts/bob_temp', null, {
      Cookie: bob.cookieHdr, 'X-CSRF-Token': bob.csrf,
    });
    check(bobDelOk.status === 200 && bobDelOk.json.deleted === 'bob_temp', 'owner can DELETE /my-carts/:slug (200)');

    // Admin RBAC: unauthenticated -> 401, author -> 403
    check((await httpReq(port, 'GET', '/api/v1/admin/stats')).status === 401, 'unauth /admin/stats -> 401');
    check((await httpReq(port, 'GET', '/api/v1/admin/stats', null, { Cookie: alice.cookieHdr })).status === 403,
      'non-admin /admin/stats -> 403');
    check((await httpReq(port, 'GET', '/api/v1/admin/users', null, { Cookie: alice.cookieHdr })).status === 403,
      'non-admin /admin/users -> 403');
    check((await httpReq(port, 'PATCH', '/api/v1/admin/carts/alpha_game', '{"featured":true}', {
      'Content-Type': 'application/json', Cookie: alice.cookieHdr, 'X-CSRF-Token': alice.csrf,
    })).status === 403, 'non-admin PATCH /admin/carts -> 403');

    // Admin login via EMBER_ADMIN_EMAILS bootstrap
    const admin = await ssoLoginAs('code_admin', '/admin/');
    check(admin.user.role === 'admin', 'admin bootstrap email grants role=admin');

    const statsRes = await httpReq(port, 'GET', '/api/v1/admin/stats', null, { Cookie: admin.cookieHdr });
    check(statsRes.status === 200 && statsRes.json.stats.total_installs >= 2 &&
      statsRes.json.stats.runtime_versions['web-1.2.0'] >= 1 &&
      statsRes.json.stats.runtime_versions['desktop-1.2.0'] >= 1 &&
      statsRes.json.stats.total_users === 3 &&
      statsRes.json.stats.recent_audit.length > 0,
      'admin /stats returns accurate installs, runtime breakdown, user counts & audit log');

    // Admin PATCH requires CSRF
    const adminNoCsrf = await httpReq(port, 'PATCH', '/api/v1/admin/carts/alpha_game', '{"featured":true}', {
      'Content-Type': 'application/json', Cookie: admin.cookieHdr,
    });
    check(adminNoCsrf.status === 403, 'admin PATCH without X-CSRF-Token rejected (403)');

    // Admin feature + delist + restore
    const featRes = await httpReq(port, 'PATCH', '/api/v1/admin/carts/alpha_game',
      JSON.stringify({ featured: true, status: 'delisted' }),
      { 'Content-Type': 'application/json', Cookie: admin.cookieHdr, 'X-CSRF-Token': admin.csrf }
    );
    check(featRes.status === 200 && featRes.json.cart.featured === true && featRes.json.cart.status === 'delisted',
      'admin features and delists alpha_game');

    const pubCat = await httpReq(port, 'GET', '/api/v1/carts');
    check(!pubCat.json.carts.some((c) => c.slug === 'alpha_game'), 'delisted cart hidden from public catalog');
    const delistedDl = await httpReq(port, 'GET', '/api/v1/carts/alpha_game/cart.ember');
    check(delistedDl.status === 404, 'delisted cart download returns 404');
    const admCat = await httpReq(port, 'GET', '/api/v1/admin/carts', null, { Cookie: admin.cookieHdr });
    check(admCat.json.carts.some((c) => c.slug === 'alpha_game' && c.status === 'delisted'),
      'delisted cart remains visible in /admin/carts');

    // Restore cart
    await httpReq(port, 'PATCH', '/api/v1/admin/carts/alpha_game', '{"status":"active"}', {
      'Content-Type': 'application/json', Cookie: admin.cookieHdr, 'X-CSRF-Token': admin.csrf,
    });
    const pubCat2 = await httpReq(port, 'GET', '/api/v1/carts');
    check(pubCat2.json.carts.some((c) => c.slug === 'alpha_game'), 'restored cart returns to public catalog');

    // Admin self-protection (cannot self-demote or self-ban)
    const selfDemote = await httpReq(port, 'PATCH', '/api/v1/admin/users/' + encodeURIComponent(admin.user.id),
      '{"role":"author"}',
      { 'Content-Type': 'application/json', Cookie: admin.cookieHdr, 'X-CSRF-Token': admin.csrf }
    );
    check(selfDemote.status === 400, 'admin cannot demote self (400)');
    const selfBan = await httpReq(port, 'PATCH', '/api/v1/admin/users/' + encodeURIComponent(admin.user.id),
      '{"banned":true}',
      { 'Content-Type': 'application/json', Cookie: admin.cookieHdr, 'X-CSRF-Token': admin.csrf }
    );
    check(selfBan.status === 400, 'admin cannot ban self (400)');

    // Admin bans Bob -> revokes Bob's sessions & blocks Bob's re-login and publishing
    const banBob = await httpReq(port, 'PATCH', '/api/v1/admin/users/' + encodeURIComponent(bob.user.id),
      '{"banned":true}',
      { 'Content-Type': 'application/json', Cookie: admin.cookieHdr, 'X-CSRF-Token': admin.csrf }
    );
    check(banBob.status === 200 && banBob.json.user.banned === true, 'admin bans Bob');
    const bobMeAfter = await httpReq(port, 'GET', '/api/v1/auth/me', null, { Cookie: bob.cookieHdr });
    check(bobMeAfter.status === 200 && bobMeAfter.json.authenticated === false, 'banned user sessions are revoked');
    const bobPostAfter = await httpReq(port, 'POST', '/api/v1/carts', cartV2, {
      'Content-Type': 'application/json', Cookie: bob.cookieHdr, 'X-CSRF-Token': bob.csrf,
    });
    check(bobPostAfter.status === 401 || bobPostAfter.status === 403, 'banned user rejected on publish');

    // Leaderboard moderation reaches the per-board data the posts write (lb/<slug>/<board>.json), not only the old list
    const lbPost = (board, tag, score) => httpReq(port, 'POST', '/api/v1/leaderboards/alpha_game',
      JSON.stringify({ tag, board, score }), { 'Content-Type': 'application/json' });
    check((await lbPost('main', 'CHEATER', 999999)).status === 200 && (await lbPost('table2', 'CHEATER', 888888)).status === 200 &&
      (await lbPost('main', 'LEGIT', 1200)).status === 200 && (await lbPost('table2', 'LEGIT', 1100)).status === 200 &&
      (await lbPost('extra', 'CHEATER', 5)).status === 200, 'moderation test: scores posted to three boards');
    const lbTags = async (board) => (await httpReq(port, 'GET', '/api/v1/leaderboards/alpha_game?board=' + board)).json.entries.map((e) => e.tag).join(',');
    check((await lbTags('main')) === 'CHEATER,LEGIT' && (await lbTags('table2')) === 'CHEATER,LEGIT', 'moderation test: both boards list the cheater first');
    const lbTarget = '/api/v1/admin/leaderboards/alpha_game/CHEATER';
    check((await httpReq(port, 'DELETE', lbTarget)).status === 401, 'leaderboard delete without a session is refused (401)');
    check((await httpReq(port, 'DELETE', lbTarget, '', { Cookie: alice.cookieHdr, 'X-CSRF-Token': alice.csrf })).status === 403,
      'leaderboard delete by a non-admin is refused (403)');
    check((await httpReq(port, 'DELETE', lbTarget, '', { Cookie: admin.cookieHdr })).status === 403, 'leaderboard delete without CSRF is refused (403)');
    check((await httpReq(port, 'GET', lbTarget, '', { Cookie: admin.cookieHdr })).status === 405, 'leaderboard moderation only accepts DELETE (405)');
    check((await lbTags('main')) === 'CHEATER,LEGIT' && (await lbTags('table2')) === 'CHEATER,LEGIT' && (await lbTags('extra')) === 'CHEATER',
      'refused leaderboard deletes changed nothing');
    const admH = { Cookie: admin.cookieHdr, 'X-CSRF-Token': admin.csrf };
    check((await httpReq(port, 'DELETE', lbTarget + '?board=Bad%20Board', '', admH)).status === 400, 'leaderboard delete with an invalid board is refused (400)');
    check((await httpReq(port, 'DELETE', lbTarget + '?board=', '', admH)).status === 400, 'leaderboard delete with an empty board is refused (400)');
    const one = await httpReq(port, 'DELETE', lbTarget + '?board=main', '', admH);
    check(one.status === 200 && one.json.removed === true && one.json.removed_count === 1 && one.json.boards.join() === 'main',
      'admin removes the cheater from the one named board');
    check((await lbTags('main')) === 'LEGIT' && (await lbTags('table2')) === 'CHEATER,LEGIT', 'the other board kept the entry');
    const all = await httpReq(port, 'DELETE', '/api/v1/admin/leaderboards/alpha_game/cheater', '', admH);   // any case
    check(all.status === 200 && all.json.removed === true && all.json.removed_count === 2 && all.json.boards.join() === 'extra,table2',
      'admin removes the cheater from every remaining board (tag in any case)');
    check((await lbTags('table2')) === 'LEGIT' && (await lbTags('extra')) === '' && (await lbTags('main')) === 'LEGIT',
      'the honest player stays on every board');
    const again = await httpReq(port, 'DELETE', lbTarget, '', admH);
    check(again.status === 200 && again.json.removed === false && again.json.removed_count === 0, 'removing a second time reports not_found');
    check((await httpReq(port, 'DELETE', '/api/v1/admin/leaderboards/alpha_game/undefined', '', admH)).json.removed === false &&
      (await lbTags('main')) === 'LEGIT', 'a target named "undefined" does not match rows without that field');
    const audit = await httpReq(port, 'GET', '/api/v1/admin/stats', null, { Cookie: admin.cookieHdr });
    check(audit.json.stats.recent_audit.some((a) => a.action === 'admin.leaderboard.delete' && /removed 2 from extra,table2/.test(a.detail || '')),
      'the audit log names the boards a removal reached');

    // Leaderboard entry moderation
    await httpReq(port, 'POST', '/api/v1/leaderboards/alpha_game', JSON.stringify({ tag: 'CHEAT', score: 999999 }), { 'Content-Type': 'application/json' });
    await httpReq(port, 'POST', '/api/v1/leaderboards/alpha_game', JSON.stringify({ tag: 'LEGIT', score: 1200 }), { 'Content-Type': 'application/json' });
    const lbDel = await httpReq(port, 'DELETE', '/api/v1/admin/leaderboards/alpha_game/cheat', '', {
      Cookie: admin.cookieHdr, 'X-CSRF-Token': admin.csrf,
    });
    check(lbDel.status === 200 && lbDel.json.removed === true, 'admin deletes leaderboard entry');
    const lbAfter = await httpReq(port, 'GET', '/api/v1/leaderboards/alpha_game', null);
    check(lbAfter.status === 200 && lbAfter.json.entries.length === 1 && lbAfter.json.entries[0].tag === 'LEGIT',
      'the removed player is gone from the public board and the other stays');

    // Admin cart delete
    const delCart = await httpReq(port, 'DELETE', '/api/v1/admin/carts/alpha_game', '', {
      Cookie: admin.cookieHdr, 'X-CSRF-Token': admin.csrf,
    });
    check(delCart.status === 200 && delCart.json.deleted === 'alpha_game', 'admin deletes alpha_game');

    // Logout revokes admin session
    const logoutRes = await httpReq(port, 'POST', '/api/v1/auth/logout', '', {
      Cookie: admin.cookieHdr, 'X-CSRF-Token': admin.csrf,
    });
    check(logoutRes.status === 200 && logoutRes.json.ok === true, 'admin logout succeeds with CSRF token');
    const afterLogout = await httpReq(port, 'GET', '/api/v1/admin/stats', null, { Cookie: admin.cookieHdr });
    check(afterLogout.status === 401, 'revoked session rejected with 401 after logout');
  } finally {
    await new Promise((r) => srv.close(r));
  }
}

async function runCfPagesParityTests() {
  console.log('-- 3. Cloudflare Pages Functions (functions/api/v1/[[route]].js) parity');
  const cfMod = await import(pathToFileURL(path.join(ROOT, 'functions', 'api', 'v1', '[[route]].js')).href);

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
    delete: async (k) => { kvMap.delete(k); },
    list: async (opts) => {                      // Cloudflare KV list: sorted names, 2 per page so the cursor loop is exercised
      const pre = (opts && opts.prefix) || '';
      const names = Array.from(kvMap.keys()).filter((k) => k.startsWith(pre)).sort();
      const from = opts && opts.cursor ? Number(opts.cursor) : 0;
      const page = names.slice(from, from + 2);
      const more = from + 2 < names.length;
      return { keys: page.map((name) => ({ name })), list_complete: !more, cursor: more ? String(from + 2) : undefined };
    },
  };

  kvMap.set('lb:cf_game', JSON.stringify([{ id: 'score_99', score: 999 }]));
  const lbRec = (board, rows) => JSON.stringify({ slug: 'cf_game', board, higher_is_better: true, entries: rows });
  kvMap.set('lb:cf_game:main', lbRec('main', [{ tag: 'CHEATER', score: 9, updated_at: 'x' }, { tag: 'LEGIT', score: 5, updated_at: 'x' }]));
  kvMap.set('lb:cf_game:table2', lbRec('table2', [{ tag: 'CHEATER', score: 8, updated_at: 'x' }, { tag: 'LEGIT', score: 4, updated_at: 'x' }]));
  kvMap.set('lb:cf_game:extra', lbRec('extra', [{ tag: 'CHEATER', score: 7, updated_at: 'x' }]));
  kvMap.set('lb:cf_game2:main', lbRec('main', [{ tag: 'CHEATER', score: 7, updated_at: 'x' }]));   // another cart: never touched
  kvMap.set('lb:cf_game', JSON.stringify([{ id: 'score_99', score: 999 }]));
  kvMap.set('lb:cf_game:hardening', JSON.stringify({ higher_is_better: true, entries: [{ tag: 'SCORE99', score: 999, updated_at: '2026-01-01T00:00:00.000Z' }] }));   // a board of its own for the tag removal check by tag

  const profiles = {
    'gh_u1': { sub: 'u1', handle: 'cf_alice', name: 'CF Alice', email: 'cf_alice@example.com' },
    'gh_u2': { sub: 'u2', handle: 'cf_bob', name: 'CF Bob', email: 'cf_bob@example.com' },
    'gh_adm': { sub: 'adm', handle: 'cf_admin', name: 'CF Admin', email: 'cf_admin@ember.dev', email_verified: true },
  };
  const env = {
    EMBER_MARKET_KV: mockKv,
    EMBER_SESSION_SECRET: 'cf-test-secret-key-at-least-32-chars!!',
    EMBER_OAUTH_GITHUB_CLIENT_ID: 'cf-gh-id',
    EMBER_OAUTH_GITHUB_CLIENT_SECRET: 'cf-gh-sec',
    EMBER_ADMIN_EMAILS: 'cf_admin@ember.dev',
    __OAUTH_EXCHANGE: async ({ code }) => profiles[code],
  };

  const call = (method, p, body, headers) => cfMod.onRequest({
    request: new Request('https://ember.segfault.site' + p, {
      method,
      headers: headers || {},
      body: body !== undefined ? body : undefined,
    }),
    env,
  });

  // Dev auth disabled by default
  const prov = await call('GET', '/api/v1/auth/providers');
  const provJson = await prov.json();
  check(prov.status === 200 && provJson.dev_auth_enabled === false && provJson.providers.some((p) => p.id === 'github'),
    'CF Functions /auth/providers lists GitHub and disables dev auth by default');

  // Open-redirect rejection
  const badRedir = await call('GET', '/api/v1/auth/login?provider=github&return_to=' + encodeURIComponent('//evil.test'));
  check(badRedir.status === 400, 'CF Functions rejects open redirect //evil.test');

  async function cfLogin(codeKey, returnTo) {
    const r1 = await call('GET', '/api/v1/auth/login?provider=github&return_to=' + encodeURIComponent(returnTo || '/'));
    check(r1.status === 302, 'CF login redirects for ' + codeKey);
    const sc1 = extractCookies(getSetCookiesFromHeaders(r1.headers));
    check(sc1.list.some((s) => s.includes('Secure') && s.includes('HttpOnly') && s.includes('SameSite=Lax')),
      'CF HTTPS login sets Secure + HttpOnly + SameSite=Lax oauth cookie');
    const st = new URL(r1.headers.get('location')).searchParams.get('state');
    const r2 = await call('GET', '/api/v1/auth/callback?code=' + codeKey + '&state=' + encodeURIComponent(st), undefined, {
      cookie: cookieHeaderFrom(sc1.map),
    });
    check(r2.status === 302, 'CF callback redirects for ' + codeKey);
    const sc2 = extractCookies(getSetCookiesFromHeaders(r2.headers));
    check(sc2.list.some((s) => s.startsWith('ember_session=') && s.includes('Secure') && s.includes('HttpOnly')),
      'CF HTTPS callback sets Secure + HttpOnly session cookie');
    const cookieHdr = cookieHeaderFrom(sc2.map);
    const me = await (await call('GET', '/api/v1/auth/me', undefined, { cookie: cookieHdr })).json();
    return { cookieHdr, csrf: me.csrf_token, user: me.user, sessionRaw: sc2.map.ember_session };
  }

  const u1 = await cfLogin('gh_u1', '/');
  const u2 = await cfLogin('gh_u2', '/');
  const adm = await cfLogin('gh_adm', '/admin/');
  check(u1.user.role === 'author' && adm.user.role === 'admin', 'CF Functions assigns author vs admin roles accurately');

  // Session tamper rejected
  const badSess = 'ember_session=' + u1.sessionRaw.slice(0, -1) + (u1.sessionRaw.endsWith('x') ? 'y' : 'x');
  const badMe = await (await call('GET', '/api/v1/auth/me', undefined, { cookie: badSess })).json();
  check(badMe.authenticated === false, 'CF Functions rejects tampered HMAC session');

  // CSRF rejected
  const cfCart = JSON.stringify({
    kind: 'game', slug: 'cf_game', title: 'CF Game', author: 'cf_alice', tag: 'PUZZLE',
    version: '1.0.0', version_code: 10000, source: SAMPLE_SRC, sha256: MC.sha256Hex(SAMPLE_SRC),
  });
  check((await call('POST', '/api/v1/carts', cfCart, { 'content-type': 'application/json', cookie: u1.cookieHdr })).status === 403,
    'CF Functions rejects POST /carts without X-CSRF-Token');

  // Author U1 publishes cf_game
  const p1 = await call('POST', '/api/v1/carts', cfCart, {
    'content-type': 'application/json', cookie: u1.cookieHdr, 'x-csrf-token': u1.csrf, 'cf-connecting-ip': '10.0.0.5',
  });
  check(p1.status === 201, 'CF Functions publishes cf_game for u1 (201)');

  // Author U2 cannot overwrite U1's cart
  const cfCartV2 = JSON.stringify({
    kind: 'game', slug: 'cf_game', title: 'CF Hijack', author: 'cf_bob', tag: 'PUZZLE',
    version: '2.0.0', version_code: 20000, source: SAMPLE_SRC + '// hijack\n',
    sha256: MC.sha256Hex(SAMPLE_SRC + '// hijack\n'),
  });
  const p2 = await call('POST', '/api/v1/carts', cfCartV2, {
    'content-type': 'application/json', cookie: u2.cookieHdr, 'x-csrf-token': u2.csrf, 'cf-connecting-ip': '10.0.0.6',
  });
  check(p2.status === 403, 'CF Functions enforces slug ownership (u2 cannot overwrite u1)');

  // Download increments install stats & runtime breakdown
  const dl = await call('GET', '/api/v1/carts/cf_game/cart.ember', undefined, { 'x-ember-runtime': 'web-1.2.0' });
  check(dl.status === 200, 'CF Functions serves cart.ember and tracks telemetry');

  // CF Functions OAuth cancel redirect + owner DELETE /api/v1/my-carts/:slug
  const cfCancelLogin = await call('GET', '/api/v1/auth/login?provider=github&return_to=%2F');
  const cfCancelState = new URL(cfCancelLogin.headers.get('location')).searchParams.get('state');
  const cfCancelCookie = cfCancelLogin.headers.get('set-cookie').split(';')[0];
  const cfCancelCb = await call('GET', '/api/v1/auth/callback?error=access_denied&state=' + encodeURIComponent(cfCancelState),
    undefined, { cookie: cfCancelCookie });
  check(cfCancelCb.status === 302 && cfCancelCb.headers.get('location') === '/?auth_error=access_denied',
    'CF Functions redirects cleanly on OAuth cancel with auth_error param');

  const u1Temp = JSON.stringify({
    kind: 'game', slug: 'cf_temp', title: 'CF Temp', author: 'u1', tag: 'GAME',
    version: '1.0.0', version_code: 10000, source: SAMPLE_SRC, sha256: MC.sha256Hex(SAMPLE_SRC),
  });
  check((await call('POST', '/api/v1/carts', u1Temp, {
    'content-type': 'application/json', cookie: u1.cookieHdr, 'x-csrf-token': u1.csrf,
  })).status === 201, 'CF Functions publishes cf_temp for owner delete test (201)');
  check((await call('DELETE', '/api/v1/my-carts/cf_temp', undefined, {
    cookie: u2.cookieHdr, 'x-csrf-token': u2.csrf,
  })).status === 403, 'CF Functions blocks non-owner DELETE /my-carts/:slug (403)');
  const cfDelOwn = await call('DELETE', '/api/v1/my-carts/cf_temp', undefined, {
    cookie: u1.cookieHdr, 'x-csrf-token': u1.csrf,
  });
  check(cfDelOwn.status === 200 && (await cfDelOwn.json()).deleted === 'cf_temp',
    'CF Functions allows owner DELETE /my-carts/:slug (200)');

  // Non-admin blocked from /admin/*
  check((await call('GET', '/api/v1/admin/stats', undefined, { cookie: u1.cookieHdr })).status === 403,
    'CF Functions blocks non-admin on /admin/stats (403)');

  // Admin stats, delist, ban, self-protection, leaderboard delete, logout
  const st = await (await call('GET', '/api/v1/admin/stats', undefined, { cookie: adm.cookieHdr })).json();
  check(st.ok && st.stats.total_installs === 1 && st.stats.runtime_versions['web-1.2.0'] === 1 && st.stats.storage.mode === 'cloudflare-kv',
    'CF Functions /admin/stats returns accurate telemetry & KV mode');

  const delist = await call('PATCH', '/api/v1/admin/carts/cf_game', JSON.stringify({ status: 'delisted', featured: true }), {
    'content-type': 'application/json', cookie: adm.cookieHdr, 'x-csrf-token': adm.csrf,
  });
  check(delist.status === 200, 'CF Functions admin delists cf_game');
  const pubIdx = await (await call('GET', '/api/v1/index.json')).json();
  check(!pubIdx.carts.some((c) => c.slug === 'cf_game'), 'CF Functions hides delisted cart from /index.json');

  check((await call('PATCH', '/api/v1/admin/users/' + encodeURIComponent(adm.user.id), '{"banned":true}', {
    'content-type': 'application/json', cookie: adm.cookieHdr, 'x-csrf-token': adm.csrf,
  })).status === 400, 'CF Functions blocks admin self-ban (400)');

  check((await call('PATCH', '/api/v1/admin/users/' + encodeURIComponent(u2.user.id), '{"banned":true}', {
    'content-type': 'application/json', cookie: adm.cookieHdr, 'x-csrf-token': adm.csrf,
  })).status === 200, 'CF Functions admin bans u2');
  const u2Me = await (await call('GET', '/api/v1/auth/me', undefined, { cookie: u2.cookieHdr })).json();
  check(u2Me.authenticated === false, 'CF Functions revokes banned user sessions');

  const lbRes = await (await call('DELETE', '/api/v1/admin/leaderboards/cf_game/score99', undefined, {
    cookie: adm.cookieHdr, 'x-csrf-token': adm.csrf,
  })).json();
  check(lbRes.ok && lbRes.removed === true, 'CF Functions admin deletes leaderboard entry');

  // Per-board keys (lb:<slug>:<board>), same rules as server.cjs
  const cfTags = (key) => JSON.parse(kvMap.get(key)).entries.map((e) => e.tag).join(',');
  const cfT = '/api/v1/admin/leaderboards/cf_game/CHEATER';
  const admHdr = { cookie: adm.cookieHdr, 'x-csrf-token': adm.csrf };
  check((await call('DELETE', cfT)).status === 401, 'CF Functions leaderboard delete without a session is refused (401)');
  check((await call('DELETE', cfT, undefined, { cookie: u1.cookieHdr, 'x-csrf-token': u1.csrf })).status === 403,
    'CF Functions leaderboard delete by a non-admin is refused (403)');
  check((await call('DELETE', cfT, undefined, { cookie: adm.cookieHdr })).status === 403, 'CF Functions leaderboard delete without CSRF is refused (403)');
  check(cfTags('lb:cf_game:main') === 'CHEATER,LEGIT' && cfTags('lb:cf_game:extra') === 'CHEATER', 'CF Functions refused deletes changed nothing');
  check((await call('DELETE', cfT + '?board=Bad%20Board', undefined, admHdr)).status === 400, 'CF Functions leaderboard delete with an invalid board is refused (400)');
  const cfOne = await (await call('DELETE', cfT + '?board=main', undefined, admHdr)).json();
  check(cfOne.removed === true && cfOne.removed_count === 1 && cfOne.boards.join() === 'main' && cfOne.board === 'main',
    'CF Functions removes the cheater from the one named board');
  check(cfTags('lb:cf_game:main') === 'LEGIT' && cfTags('lb:cf_game:table2') === 'CHEATER,LEGIT', 'CF Functions: the other board kept the entry');
  const cfAll = await (await call('DELETE', '/api/v1/admin/leaderboards/cf_game/cheater', undefined, admHdr)).json();
  check(cfAll.removed === true && cfAll.removed_count === 2 && cfAll.boards.join() === 'extra,table2',
    'CF Functions removes the cheater from every remaining board across KV list pages');
  check(cfTags('lb:cf_game:table2') === 'LEGIT' && cfTags('lb:cf_game:extra') === '' && cfTags('lb:cf_game:main') === 'LEGIT',
    'CF Functions: the honest player stays on every board');
  for (let i = 0; i < 20; i++) kvMap.set('lb:cf_many:b' + i, lbRec('b' + i, [{ tag: 'CHEATER', score: 1, updated_at: 'x' }]));
  const cfMany = await (await call('DELETE', '/api/v1/admin/leaderboards/cf_many/CHEATER', undefined, admHdr)).json();
  check(cfMany.removed_count === 14 && cfMany.truncated === true && typeof cfMany.next_after === 'string', 'CF Functions: a cart with many boards is handled 15 keys per call (KV call limit)');
  check((await (await call('DELETE', '/api/v1/admin/leaderboards/cf_many/CHEATER?after=' + cfMany.next_after, undefined, admHdr)).json()).removed_count === 6, 'CF Functions: the second call (?after=) finishes the rest');
  check(cfTags('lb:cf_game2:main') === 'CHEATER', 'CF Functions: another cart whose slug starts the same is untouched');
  check((await (await call('DELETE', cfT, undefined, admHdr)).json()).removed === false, 'CF Functions: a second removal reports not_found');
  check((await (await call('DELETE', '/api/v1/admin/leaderboards/cf_game/undefined', undefined, admHdr)).json()).removed === false &&
    cfTags('lb:cf_game:main') === 'LEGIT', 'CF Functions: a target named "undefined" does not match rows without that field');

  check((await call('POST', '/api/v1/auth/logout', undefined, {
    cookie: adm.cookieHdr, 'x-csrf-token': adm.csrf,
  })).status === 200, 'CF Functions logout revokes session');
  check((await call('GET', '/api/v1/admin/stats', undefined, { cookie: adm.cookieHdr })).status === 401,
    'CF Functions rejects revoked admin session after logout');
}

async function main() {
  const scratch = tidy.mk('market_auth_admin_test-');
  process.on('exit', () => fs.rmSync(scratch, { recursive: true, force: true }));

  console.log('-- 1. AuthPublishUi pure helpers & static hygiene');
  check(AuthPublishUi.isValidSlug('ember_quest-1') && !AuthPublishUi.isValidSlug('Bad Slug') && !AuthPublishUi.isValidSlug('../x'),
    'AuthPublishUi.isValidSlug validates slugs');
  check(AuthPublishUi.parseVersionCode('1.2.3') === 10203 && AuthPublishUi.parseVersionCode('bad') === 0,
    'AuthPublishUi.parseVersionCode computes monotonic version_code');
  const up = (code) => { const n = Publish.nextVersion(code); return n.version + ' ' + n.version_code; };
  check(up(0) === '1.0.0 10000' && up(10000) === '2.0.0 20000' && up(10203) === '2.0.0 20000' && up(990000) === '99.0.1 990001' && up(990099) === '99.1.0 990100', 'a version is counted up by itself, and past 99 by its smaller numbers: ' + [0, 10000, 10203, 990000, 990099].map(up).join(', '));
  check([0, 1, 9999, 10000, 10001, 989999, 990000, 995000].every((c) => { const n = Publish.nextVersion(c); return n.version_code > c && MC.isValidSemver(n.version) && MC.parseVersionCode(n.version) === n.version_code; }), 'the next version is higher than the last one, and its two forms agree');
  const rgba24 = new Uint8Array(24 * 24 * 4);
  for (let i = 0; i < rgba24.length; i += 4) { rgba24[i] = 255; rgba24[i + 1] = 128; rgba24[i + 2] = 32; rgba24[i + 3] = 255; }
  const encodedBmp = AuthPublishUi.encodeBmp24x24(rgba24);
  check(encodedBmp && encodedBmp.length === 1782 && AuthPublishUi.validateBmp24x24(encodedBmp).ok && MC.validateBmp24x24(Buffer.from(encodedBmp)).ok,
    'AuthPublishUi.encodeBmp24x24 produces valid 1782B 24x24 BI_RGB BMP accepted by client & server');
  check(AuthPublishUi.safeReturnTo({ pathname: '/admin/', search: '?tab=stats' }) === '/admin/?tab=stats',
    'AuthPublishUi.safeReturnTo preserves safe relative path');
  check(AuthPublishUi.safeReturnTo({ pathname: '//evil.com', search: '' }) === '/',
    'AuthPublishUi.safeReturnTo neutralizes protocol-relative URL');
  const bmp24 = makeBmp24(24, 24);
  const bmp16 = makeBmp24(16, 16);
  check(AuthPublishUi.validateBmp24x24(bmp24).ok && !AuthPublishUi.validateBmp24x24(bmp16).ok,
    'AuthPublishUi.validateBmp24x24 accepts 24x24 and rejects 16x16');
  const shaJs = await AuthPublishUi.sha256Hex(new Uint8Array(Buffer.from(SAMPLE_SRC, 'utf8')));
  check(shaJs === MC.sha256Hex(SAMPLE_SRC), 'AuthPublishUi.sha256Hex matches Node crypto SHA-256');
  const good = { slug: 'cool_game', title: 'Cool', author: 'A', tag: 'GAME', version: '1.0.0', version_code: 10000, summary: 'Hi', changelog: '', source: 'x', shell: 'plus' };
  const says = (over, about) => { const r = Publish.check(Object.assign({}, good, over), about); return r ? (r.field || 'page') + ': ' + r.text : null; };
  check(says({}) === null, 'a good game may go');
  check(/^title: .*menu of the console/.test(says({ slug: 'launcher' })), 'the name of the start menu is refused beside the title');
  check(/^page: .*kept for the makers/.test(says({ author: 'Ember Team' })) && says({ author: 'Ember Team' }, { admin: true }) === null, 'the names of the makers are refused, but not to an administrator');
  check(/^title: Your game needs a title/.test(says({ title: '' })) && /^slug: /.test(says({ slug: 'Bad Name' })) && /^shell: /.test(says({ shell: 'invalid' })) && /^line: /.test(says({ summary: 'x'.repeat(141) })), 'each refusal stands beside its field');
  check(/^title: Cool comes with Ember Pocket/.test(says({}, { kept: ['cool_game'] })) && /^title: /.test(says({ slug: 'coolgame' }, { kept: ['cool_game'] })) && says({}, { kept: ['cool_game'], update: true }) === null, 'a name of a game that comes with the page is refused, also with other dashes, except to its own update');
  check(/^page: Line 2 of your code names a scoreboard.*points, fewest or time/.test(says({ source: '// a game\n// @board main tim "TIME"\n' })) && says({ source: '// @board main time "TIME"\n' }) === null, 'a scoreboard that is not named right is told before anything is sent, with its line (' + says({ source: '// a game\n// @board main tim "TIME"\n' }) + ')');
  check(/too big/.test(says({}, { bytes: 1048577, kb: '1,025' })) && says({}, { bytes: 1048576 }) === null, 'the size limit is the server\'s');

  check(AuthPublishUi.hasUnconditionalTickLbSubmit('@on_tick\nfn tick() { lb_submit("ACE", 10); }') === true,
    'AuthPublishUi flags unconditional lb_submit inside @on_tick');
  check(AuthPublishUi.hasUnconditionalTickLbSubmit('@on_tick\nfn tick() { if (btnp(4)) { lb_submit("ACE", 10); } }') === false,
    'AuthPublishUi allows guarded lb_submit inside @on_tick');

  const sampleCatalog = [
    { slug: 'launcher', kind: 'bootloader', title: 'Bootloader', official: true, tag: 'SYSTEM' },
    { slug: 'ember_pinball', kind: 'game', title: 'Ember Pinball', author: 'Ember', official: true, tag: 'ARCADE', summary: 'Forge pinball table' },
    { slug: 'star_puzzle', kind: 'game', title: 'Star Puzzle', author: 'Alice', official: false, tag: 'PUZZLE', summary: 'Gem swapper' },
  ];
  check(AuthPublishUi.filterMarketCatalog(sampleCatalog, '', 'ALL').length === 2,
    'filterMarketCatalog excludes bootloader entries');
  check(AuthPublishUi.filterMarketCatalog(sampleCatalog, '', 'OFFICIAL').length === 1
    && AuthPublishUi.filterMarketCatalog(sampleCatalog, '', 'OFFICIAL')[0].slug === 'ember_pinball',
    'filterMarketCatalog filters OFFICIAL carts');
  check(AuthPublishUi.filterMarketCatalog(sampleCatalog, '', 'COMMUNITY').length === 1
    && AuthPublishUi.filterMarketCatalog(sampleCatalog, '', 'COMMUNITY')[0].slug === 'star_puzzle',
    'filterMarketCatalog filters COMMUNITY carts');
  check(AuthPublishUi.filterMarketCatalog(sampleCatalog, 'pinball', 'ARCADE').length === 1,
    'filterMarketCatalog combines query search and tag filter');
  check(AuthPublishUi.filterMarketCatalog(sampleCatalog, 'missing', 'ALL').length === 0,
    'filterMarketCatalog returns empty on non-matching query');

  // Verify pure 7-bit ASCII and zero innerHTML/forbidden APIs in new web files
  const newWebFiles = [
    path.join(ROOT, 'web', 'console', 'auth_publish_ui.js'),
    path.join(ROOT, 'web', 'console', 'admin', 'index.html'),
    path.join(ROOT, 'web', 'console', 'admin', 'admin.css'),
    path.join(ROOT, 'web', 'console', 'admin', 'admin.js'),
  ];
  for (const fp of newWebFiles) {
    const raw = fs.readFileSync(fp);
    const badByte = raw.some((b) => b > 126 || (b < 32 && b !== 9 && b !== 10 && b !== 13));
    check(!badByte, path.relative(ROOT, fp) + ' is pure 7-bit ASCII');
    if (fp.endsWith('.js')) {
      const txt = raw.toString('utf8');
      check(!/innerHTML|outerHTML|insertAdjacentHTML|document\.write|eval\(|new Function|\balert\(|\bconfirm\(|\bprompt\(/.test(txt),
        path.relative(ROOT, fp) + ' has zero innerHTML or forbidden DOM APIs');
    }
  }

  await runNodeServerTests(scratch);
  await runCfPagesParityTests();
  runIconPreviewTests();

  console.log(checks + ' checks, ' + failures + ' failed');
  console.log('market_auth_admin_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
}

main().catch((e) => {
  console.error('FAIL exception: ' + (e && e.stack ? e.stack : String(e)));
  process.exit(1);
});
