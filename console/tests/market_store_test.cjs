#!/usr/bin/env node
'use strict';
// console/tests/market_store_test.cjs <REPO>
// The accounts, carts and counters of the Market's server on a model of its store (market_kv_model.cjs): answers that come late, answers up to a
// minute old in another place, writes that fail, what a request may cost. The scoreboards have a test of their own (market_boards_test.cjs).
// Each group has controls: the same checks on a server with one rule taken out must fail. MARKET_CODE=<folder> runs the checks (without the
// controls) on the servers of another copy of the repository; GROUP=<name,name> runs some groups. No network. Pure 7-bit ASCII.
// Prints `market_store_test: PASS` or exits 1.
const fs = require('fs');
const path = require('path');
const { World, pass, loadFunctions, request, answer, shipped } = require('./market_kv_model.cjs');

const ROOT = path.resolve(process.argv[2] || '.');
const CODE = process.env.MARKET_CODE ? path.resolve(process.env.MARKET_CODE) : ROOT;
const ROUTE = 'functions/api/v1/[[route]].js';
const KVS = 'tools/market/kv_store.cjs';
const MC = require(path.join(ROOT, 'tools', 'market', 'crypto.cjs'));

let checks = 0;
let failures = 0;
function check(ok, what) {
  checks++;
  if (!ok) { failures++; console.log('FAIL ' + what); }
}

const SRC = '// @cart.version: 1.0.0\n@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() { cls(1); }\n';
const PEOPLE = { boss: { sub: '1', handle: 'boss' } };
function person(h) { return PEOPLE[h] || { sub: 'x' + h, handle: h, name: h.toUpperCase(), email: h + '@example.com', email_verified: true }; }
let addr = 0;
function ip() { addr++; return '198.' + (18 + ((addr >> 16) & 1)) + '.' + ((addr >> 8) & 255) + '.' + (addr & 255); }

// one store, its places, the games that ship with the site, and people who sign in
function site(code, o) {
  const x = Object.assign({ env: {}, carts: [], texts: {} }, o || {});
  const W = new World(x.world);
  const envs = new Map();
  const S = {
    W,
    carts: x.carts,
    texts: x.texts,
    env(place, fresh) {
      if (!envs.has(place) || fresh) {
        envs.set(place, Object.assign({
          EMBER_MARKET_KV: W.place(place), ASSETS: shipped(S.carts, S.texts), EMBER_SESSION_SECRET: 'store-test-secret-key-at-least-32-chars!!',
          EMBER_OAUTH_GITHUB_CLIENT_ID: 'a', EMBER_OAUTH_GITHUB_CLIENT_SECRET: 'b', EMBER_ADMIN_SUBS: 'github:1', EMBER_APPROVAL_QUEUE: '0',
          __OAUTH_EXCHANGE: async (q) => { S.exchanged = q; return person(q.code); },
        }, x.env));
      }
      return envs.get(place);
    },
    async call(method, p, q) {
      const y = q || {};
      const headers = Object.assign({}, y.headers || {}, y.as ? { cookie: y.as.cookie, 'x-csrf-token': y.as.csrf } : {});
      const waits = [];
      const mod = p.startsWith('/api/v1/leaderboards/') ? code.lb : code.route;
      const res = await mod.onRequest({ request: request(method, p, { ip: y.ip || ip(), body: y.body, headers }), env: S.env(y.place || 'fra', y.fresh), waitUntil: (w) => waits.push(w) });
      const a = await answer(res);
      await Promise.all(waits);
      return a;
    },
    async start(place) {
      const r = await S.call('GET', '/api/v1/auth/login?provider=github&return_to=%2Fadmin%2F', { place });
      return { r, state: new URL(r.headers.get('location')).searchParams.get('state'), cookie: r.headers.getSetCookie()[0].split(';')[0], to: new URL(r.headers.get('location')) };
    },
    async login(handle, place) {
      const s = await S.start(place);
      const r = await S.call('GET', '/api/v1/auth/callback?code=' + handle + '&state=' + s.state, { place, headers: { cookie: s.cookie } });
      const ck = r.headers.getSetCookie().map((c) => c.split(';')[0]).filter((c) => !c.endsWith('='));
      return { status: r.status, cookie: ck.join('; '), csrf: (ck.find((c) => c.startsWith('ember_csrf=')) || '').slice(11), id: 'github:' + person(handle).sub, to: r.headers.get('location') };
    },
    cart: (slug, vc, extra) => Object.assign({ slug, title: 'T ' + slug, version: '1.0.0', version_code: vc, source: SRC + '// ' + slug + ' ' + vc + '\n' }, extra || {}),
    publish: (as, slug, vc, extra, q) => S.call('POST', '/api/v1/carts', Object.assign({ as, body: S.cart(slug, vc, extra) }, q || {})),
    async list(q) { const r = await S.call('GET', '/api/v1/index.json', q); return (r.json && r.json.carts) || []; },
    async slugs(q) { return (await S.list(q)).map((c) => c.slug); },
  };
  return S;
}
const settle = () => pass(200000);

const GROUPS = [];
function group(title, fn, controls) { GROUPS.push([title, fn, controls]); }
async function runGroup(title, fn, controls) {
  console.log('-- ' + title);
  const run = async (code, say) => { try { await fn(code, say); } catch (e) { say(false, 'stopped: ' + (e && e.stack ? e.stack.split('\n').slice(0, 3).join(' ') : e)); } };
  await run(await loadFunctions(CODE), (ok, what) => check(ok, title + ': ' + what));
  if (process.env.MARKET_CODE) return;
  for (const [what, patches] of controls) {
    const bad = [];
    let code = null;
    try { code = await loadFunctions(ROOT, patches); } catch (e) { check(false, title + ', control: ' + what + ': ' + e.message); continue; }
    await run(code, (ok, w) => { if (!ok) bad.push(w); });
    check(bad.length > 0 && !bad.some((w) => /^stopped: (Syntax|Reference)Error/.test(w)), title + ', control: ' + what + ' is noticed (' + (bad[0] || 'nothing failed') + ')');
  }
}

// ---------------------------------------------------------------------------------------------------------------------
group('sign-in', async (code, say) => {
  const S = site(code);
  const s = await S.start();
  say(s.r.status === 302 && s.to.hostname === 'github.com' && /^[A-Za-z0-9_-]{43}$/.test(s.to.searchParams.get('code_challenge')), 'a sign-in starts at the provider, with a challenge');
  say(S.W.count.writes === 0 && S.W.count.deletes === 0, 'starting one writes nothing (' + JSON.stringify(S.W.count) + ')');
  for (let i = 0; i < 200; i++) await S.call('GET', '/api/v1/auth/login?provider=github', { ip: '192.0.2.1' });
  say(S.W.count.writes === 0, 'nor do two hundred (' + S.W.count.writes + ' writes)');
  const text = decodeURIComponent(s.r.headers.getSetCookie().join(' '));
  const back = (cookie, state, c) => S.call('GET', '/api/v1/auth/callback?code=' + (c || 'anna') + '&state=' + state, { headers: { cookie } });
  const other = await S.start();
  say((await back(other.cookie, s.state)).status === 400, 'the way back needs the cookie of the same browser');
  say((await back(s.cookie.slice(0, -2) + (s.cookie.endsWith('AA') ? 'BB' : 'AA'), s.state)).status === 400, 'and the signature of the site');
  say((await back('', s.state)).status === 400, 'and a cookie at all');
  const ok = await back(s.cookie, s.state);
  say(ok.status === 302 && ok.headers.get('location') === '/admin/', 'then the person is signed in, where the sign-in was started from');
  const want = require('crypto').createHash('sha256').update(S.exchanged.code_verifier).digest('base64url');
  say(want === s.to.searchParams.get('code_challenge') && !text.includes(S.exchanged.code_verifier), 'the verifier belongs to the challenge, and the browser never saw it');
  say((await back(s.cookie, s.state)).status === 400, 'a state is good once');
  const late = await S.start();
  pass(601000);
  say((await back(late.cookie, late.state)).status === 400, 'and for ten minutes');
  const no = await S.start();
  const c = await S.call('GET', '/api/v1/auth/callback?error=access_denied&state=' + no.state, { headers: { cookie: no.cookie } });
  say(c.status === 302 && c.headers.get('location') === '/admin/?auth_error=access_denied', 'who says no at the provider comes back to the same page');
}, [
  ['a cookie whose signature is not looked at', [[ROUTE, '  if (!constantTimeEqual(sig, expected)) return null;\n  return { id, exp };', '  return { id, exp };']]],
  ['a state that is good again and again', [[ROUTE, "  if (!S.memoryOf(kv).rates.take('oauth:' + stateParam, 1, (OAUTH_STATE_TTL_SEC + 10) * 1000)) {", '  if (false) {']]],
  ['a start that is written down', [[ROUTE, '  const tx = { state: stateId, provider, return_to: retCheck.path };', "  const tx = { state: stateId, provider, return_to: retCheck.path }; await kv.put('oauth:' + stateId, '1');"]]],
]);

// ---------------------------------------------------------------------------------------------------------------------
group('limits', async (code, say) => {
  const S = site(code, { world: { delay: 4 }, carts: [{ slug: 'shipped_one', title: 'S', kind: 'game', version_code: 1, author: 'Ember Team', summary: '', official: true }], texts: { shipped_one: SRC } });
  const many = (n, fn) => Promise.all(Array.from({ length: n }, (_, i) => fn(i)));
  const tally = (rs) => { const t = {}; for (const r of rs) t[r.status] = (t[r.status] || 0) + 1; return JSON.stringify(t); };
  const load = (q) => S.call('GET', '/api/v1/carts/shipped_one/cart.ember', q);
  const installs = () => { const st = S.W.json('stats:v1'); return st ? [st.total_installs, (st.cart_installs || {}).shipped_one].join() : 'none'; };
  // downloads: all served, few writes, every one counted in the end
  const dl = await many(500, () => load());
  say(tally(dl) === '{"200":500}' && S.W.count.writes <= 25, '500 downloads of one moment are served, with ' + S.W.count.writes + ' writes');
  for (let i = 0; i < 5; i++) { pass(11 * 60000); await load(); }
  say(installs() === '505,505', 'and each is counted in the end (' + installs() + ')');
  S.W.reset();
  for (let i = 0; i < 3000; i++) { pass(20000); await load(); }
  say(S.W.count.writes <= 140, '3000 downloads in seventeen hours write ' + S.W.count.writes + ' times');
  pass(11 * 60000); await load();
  say(installs() === '3506,3506', 'and are all counted (' + installs() + ')');
  // a store that refuses for a while
  S.W.before = async (what, key) => { if (what === 'put' && key === 'stats:v1') throw new Error('no'); };
  const bad = [];
  for (let i = 0; i < 3; i++) { pass(11 * 60000); bad.push(await load()); }
  S.W.before = null;
  pass(11 * 60000); await load();
  say(tally(bad) === '{"200":3}' && installs() === '3510,3510', 'a counter that cannot be stored never holds up a download, and is stored later (' + installs() + ')');
  // who has no account
  S.W.reset();
  const pub = await many(100, () => S.publish(null, 'nobody', 1, {}, { ip: '192.0.2.9' }));
  say(tally(pub) === '{"401":10,"429":90}' && S.W.count.writes === 0, '100 carts without an account at the same moment: ten are looked at, none is kept, nothing is written (' + tally(pub) + ', ' + S.W.count.writes + ')');
  const tel = await many(60, () => S.call('POST', '/api/v1/telemetry/install', { ip: '192.0.2.9', body: { slug: 'shipped_one' } }));
  say(tally(tel) === '{"200":10,"429":50}', '60 reports of one sender at the same moment: ten are taken (' + tally(tel) + ')');
  for (const p of ['/api/v1/index.json', '/api/v1/auth/providers', '/api/v1/auth/me', '/api/v1/my-carts', '/api/v1/admin/stats', '/api/v1/carts/shipped_one.json', '/api/v1/carts/shipped_one/icon.bmp', '/api/v1/auth/login?provider=github', '/api/v1/auth/callback?code=x&state=y']) {
    S.W.reset();
    await S.call('GET', p);
    say(S.W.count.writes + S.W.count.deletes === 0, 'GET ' + p + ' without an account writes nothing');
  }
  for (const [m, p, body] of [['POST', '/api/v1/auth/logout'], ['POST', '/api/v1/carts/shipped_one/star'], ['DELETE', '/api/v1/my-carts/shipped_one'], ['PATCH', '/api/v1/admin/carts/shipped_one', { status: 'delisted' }], ['DELETE', '/api/v1/admin/users/x'], ['POST', '/api/v1/carts', { slug: 'x' }]]) {
    S.W.reset();
    await S.call(m, p, { body });
    say(S.W.count.writes + S.W.count.deletes === 0, m + ' ' + p + ' without an account writes nothing');
  }
}, [
  ['a limiter that waits between looking and counting', [[ROUTE, "  if (!checkRateLimit(kv, 'tel:'", "  if (!(await kv.get('x').then(() => true)) || !(S.memoryOf(kv).rates.count('w', 60000) < 10 ? await kv.get('y').then(() => S.memoryOf(kv).rates.take('w', 1e9, 60000)) : false) && !checkRateLimit(kv, 'tel:'"], [ROUTE, 'function checkRateLimit(kv, key, max) {', "function checkRateLimit(kv, key, max) {\n  if (key.startsWith('tel:')) return true;"]]],
  ['a write for each download', [[ROUTE, "  if (c.busy || !S.mayCount(kv) || !(await S.mayWrite(kv, env, 1, 0.5)) || c.busy) return;", '']]],
  ['counts that are dropped when the store refuses', [[ROUTE, '    c.waiting = now.concat(c.waiting);   // the next one stores them', '']]],
]);

// ---------------------------------------------------------------------------------------------------------------------
async function main() {
  const only = process.env.GROUP ? process.env.GROUP.split(',') : null;
  for (const [title, fn, controls] of GROUPS) if (!only || only.includes(title)) await runGroup(title, fn, controls);
  console.log(checks + ' checks, ' + failures + ' failed');
  console.log('market_store_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
}
main().catch((e) => { console.error('FAIL exception: ' + (e && e.stack ? e.stack : String(e))); process.exit(1); });
