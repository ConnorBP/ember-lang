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
const { World, pass, luck, loadFunctions, request, answer, shipped } = require('./market_kv_model.cjs');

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
let names = 0;
function rename(h) { PEOPLE[h] = Object.assign({}, person(h), { name: 'Name ' + (++names) }); }   // a changed profile: the next sign-in writes the account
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
          EMBER_OAUTH_GITHUB_CLIENT_ID: 'a', EMBER_OAUTH_GITHUB_CLIENT_SECRET: 'b', EMBER_ADMIN_SUBS: 'github:1', EMBER_APPROVAL_QUEUE: '0', EMBER_NEW_AUTHOR_CARTS: '20',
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
  // who has one: a day of one account leaves the others their writes
  const anna = await S.login('anna');
  S.W.reset();
  const all = [];
  for (let i = 0; i < 300; i++) { if (i % 9 === 0) pass(61000); all.push((await S.publish(anna, 'again', i + 1)).status); await S.call(i % 2 ? 'DELETE' : 'POST', '/api/v1/carts/again/star', { as: anna }); }
  say(all.filter((s) => s < 300).length === 40 && S.W.count.writes <= 620, '300 versions and as many stars of one account in a day: 40 versions are taken, ' + S.W.count.writes + ' writes');
  S.W.reset();
  const own = [];
  for (let i = 0; i < 1200; i++) { if (i % 30 === 0) pass(61000); own.push((await S.call('GET', '/api/v1/my-carts', { as: anna })).status); }
  const gone = [];
  for (let i = 0; i < 200; i++) { if (i % 10 === 0) pass(61000); gone.push((await S.call('DELETE', '/api/v1/my-carts/none_' + i, { as: anna })).status); }
  say(own.filter((x) => x === 200).length === 500 && gone.filter((x) => x === 404).length === 40 && S.W.count.lists <= 45, '1200 looks at the own carts and 200 removals of carts that are not there: ' + S.W.count.lists + ' lists of keys');
  pass(86400000);
  say((await S.publish(anna, 'again', 1000)).status === 200, 'and the next day goes on');
  // who has no account
  S.W.reset();
  const pub = await many(100, () => S.publish(null, 'nobody', 1, {}, { ip: '192.0.2.9' }));
  say(tally(pub) === '{"401":10,"429":90}' && S.W.count.writes === 0, '100 carts without an account at the same moment: ten are looked at, none is kept, nothing is written (' + tally(pub) + ', ' + S.W.count.writes + ')');
  const tel = await many(60, () => S.call('POST', '/api/v1/telemetry/install', { ip: '192.0.2.9', body: { slug: 'shipped_one' } }));
  say(tally(tel) === '{"200":10,"429":50}', '60 reports of one sender at the same moment: ten are taken (' + tally(tel) + ')');
  await S.slugs();
  settle();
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
  ['a limiter that waits between looking and counting', [[ROUTE, "  if (!checkRateLimit(kv, 'tel:'", "  if (!(await kv.get('x').then(() => true)) || !(S.memoryOf(kv).rates.count('w', 60000) < 10 ? await kv.get('y').then(() => S.memoryOf(kv).rates.take('w', 1e9, 60000)) : false) && !checkRateLimit(kv, 'tel:'"], [ROUTE, 'function checkRateLimit(kv, key, max, windowMs) {', "function checkRateLimit(kv, key, max, windowMs) {\n  if (key.startsWith('tel:')) return true;"]]],
  ['a write for each download', [[ROUTE, "  if (c.busy || !S.mayCount(kv) || !(await S.mayWrite(kv, env, 1, 0.5)) || c.busy) return;", '']]],
  ['an own list from the keys each time', [[ROUTE, '    const catalog = await loadMergedCatalog(env, rawUrl, true, true);', '    const catalog = await loadMergedCatalog(env, rawUrl, true, true, true);']]],
  ['an account without an end to its day', [[ROUTE, "!checkRateLimit(kv, 'u:day:' + auth.user.id, PUBLISH_PER_DAY, DAY_MS)", 'false']]],
  ['counts that are dropped when the store refuses', [[ROUTE, '    c.waiting = now.concat(c.waiting);   // the next one stores them', '']]],
]);

// ---------------------------------------------------------------------------------------------------------------------
group('decisions', async (code, say) => {
  const S = site(code);
  const boss = await S.login('boss');
  const A = (m, p, body) => S.call(m, p, { as: boss, body });
  const user = (h) => '/api/v1/admin/users/' + encodeURIComponent('github:' + person(h).sub);
  const warm = async (h) => { await S.login(h, 'nyc'); await S.login(h, 'fra'); settle(); await S.login(h, 'nyc'); };   // nyc has a copy of the account
  const roleOf = async (as, place) => { const r = await S.call('GET', '/api/v1/auth/me', { as, place }); return r.json.authenticated ? r.json.user.role : 'nobody'; };

  // a ban, then a sign-in in a place that still has the copy of before
  await warm('mallory');
  say((await A('PATCH', user('mallory'), { banned: true })).status === 200, 'an administrator bans an account');
  pass(3000);
  rename('mallory');
  await S.login('mallory', 'nyc');
  settle();
  for (const place of ['fra', 'nyc']) {
    const again = await S.login('mallory', place);
    say(again.status === 403, place + ': the ban holds after a sign-in that met the older copy (' + again.status + ')');
  }
  const listed = (await A('GET', '/api/v1/admin/users')).json.users.find((u) => u.handle === 'mallory');
  say(listed && listed.banned === true, 'and the list of accounts shows it');
  say((await A('PATCH', user('mallory'), { banned: false })).status === 200, 'the administrator lifts it');
  settle();
  const back = await S.login('mallory', 'nyc');
  say(back.status === 302 && (await roleOf(back, 'nyc')) === 'author', 'and the person can sign in again');

  // a right that was taken
  for (const right of ['admin', 'trusted']) {
    const h = 'helper' + right;
    await S.login(h);
    await A('PATCH', user(h), { role: right });
    settle();
    await S.login(h, 'nyc');
    settle();
    const s0 = await S.login(h, 'nyc');
    say((await roleOf(s0, 'nyc')) === right, '(setup) ' + h + ' has the right');
    await A('PATCH', user(h), { role: 'author' });
    pass(3000);
    rename(h);
    await S.login(h, 'nyc');
    settle();
    const s1 = await S.login(h, 'nyc');
    say((await roleOf(s1, 'nyc')) === 'author' && (await roleOf(s1, 'fra')) === 'author', 'the right of a ' + right + ' stays taken after a sign-in that met the older copy');
  }

  // a cart that was held back, then a new version from a place with the copy of before
  const anna = await S.login('anna', 'nyc');
  settle();
  let n = 0;
  for (const status of ['delisted', 'rejected', 'pending']) {
    const slug = 'held_' + status;
    await S.publish(anna, slug, 100, {}, { place: 'nyc' });
    settle();
    await S.slugs({ place: 'nyc' });
    await S.call('GET', '/api/v1/carts/' + slug + '/cart.ember', { place: 'nyc' });
    say((await A('PATCH', '/api/v1/admin/carts/' + slug, { status })).status === 200, 'an administrator sets a cart to ' + status);
    pass(3000);
    const r = await S.publish(anna, slug, 101, {}, { place: 'nyc' });
    settle();
    const shown = (await S.slugs({ place: 'fra' })).includes(slug) || (await S.slugs({ place: 'nyc' })).includes(slug);
    const dl = await S.call('GET', '/api/v1/carts/' + slug + '/cart.ember');
    const adm = (await A('GET', '/api/v1/admin/carts')).json.carts.find((c) => c.slug === slug);
    say(!shown && dl.status === 404 && adm.status === status, 'a new version (' + r.status + ') of the minute after leaves it ' + status + ' (' + (adm && adm.status) + ', ' + dl.status + ')');
    say((await S.call('POST', '/api/v1/leaderboards/' + slug, { body: { tag: 'ANNA', score: 5 } })).status === 404, 'and its scoreboard is closed');
    if (status !== 'delisted') continue;
    // the author takes it off himself and brings it back
    await S.call('DELETE', '/api/v1/my-carts/' + slug, { as: anna });
    settle();
    const again = await S.publish(anna, slug, 102);
    settle();
    say(again.status === 201 && !(await S.slugs()).includes(slug), 'taken off and brought back by its author it is ' + status + ' still');
    say((await A('PATCH', '/api/v1/admin/carts/' + slug, { status: 'active' })).status === 200 && (await S.slugs()).includes(slug), 'the administrator lists it again');
    settle();
    await S.publish(anna, slug, 103);
    settle();
    say((await S.list()).find((c) => c.slug === slug).version_code === 103, 'and after that its author\'s versions are public');
    n++;
  }
  say(n === 1, '(setup) one cart was brought back');
}, [
  ['a ban that is only in the account', [[KVS, '  if (ban) {\n    p.banned', '  if (false) {\n    p.banned']]],
  ['a right that is only in the account', [[KVS, '  else if (role) p.role = role.role;', '']]],
  ['a decision about a cart that is only in its state', [[KVS, '  if (!held) return st;', '  return st;']]],
]);

// ---------------------------------------------------------------------------------------------------------------------
group('old decisions', async (code, say) => {
  // What earlier versions decided is in user:<account> and status:<slug>: it counts as it stands.
  const S = site(code);
  const u = (h, extra) => S.W.seed('user:github:x' + h, Object.assign({ id: 'github:x' + h, provider: 'github', sub: 'x' + h, handle: h, display_name: h, email: '', email_verified: false, boot_admin: false, avatar: '', role: 'author', banned: false, created_at: '2026-12-01T00:00:00.000Z', last_login_at: '2026-12-01T00:00:00.000Z' }, extra));
  u('bad', { banned: true, sessions_revoked_at: 1 });
  u('good', { role: 'trusted' });
  u('chief', { role: 'admin' });
  u('formerly', { role: 'admin', boot_admin: true });
  S.W.seed('users:ids', ['github:xbad', 'github:xgood', 'github:xchief', 'github:xformerly']);
  const meta = (slug) => ({ kind: 'game', slug, title: slug, author: 'good', tag: 'GAME', summary: '', changelog: '', version: '1.0.0', version_code: 100, min_runtime_version: 10000, shell: 'pocket', size_bytes: 9, sha256: 'a'.repeat(64), official: false, pubkey: '', signature: '' });
  for (const [slug, st] of [['was_off', { status: 'delisted', decided_by: 'admin' }], ['was_on', { status: 'active', featured: true }]]) {
    S.W.seed('meta:' + slug, meta(slug));
    S.W.seed('cart:' + slug, SRC);
    S.W.seed('auth:' + slug, { owner_id: 'github:xgood', owner_handle: 'good' });
    S.W.seed('status:' + slug, Object.assign({ owner_id: 'github:xgood', owner_handle: 'good', updated_at: '2026-12-02T00:00:00.000Z' }, st));
  }
  S.W.seed('index:slugs', ['was_off', 'was_on']);
  const two = await Promise.all([S.login('bad'), S.login('bad', 'nyc')]);
  say(two.every((r) => r.status === 403), 'who was banned is banned, in two places at once');
  settle();
  say((await S.login('bad')).status === 403, 'and stays it');
  const good = await S.login('good');
  const chief = await S.login('chief');
  const formerly = await S.login('formerly');
  const role = async (as) => (await S.call('GET', '/api/v1/auth/me', { as })).json.user.role;
  say((await role(good)) === 'trusted' && (await role(chief)) === 'admin' && (await role(formerly)) === 'author', 'rights that were given are there; one that came from the settings ends with them');
  const list = await S.list();
  say(list.length === 1 && list[0].slug === 'was_on' && list[0].featured === true, 'the carts are as they were');
  await S.publish(good, 'was_off', 101);
  settle();
  say((await S.slugs()).join() === 'was_on', 'a new version of a cart that was held back leaves it so');
  const users = (await S.call('GET', '/api/v1/admin/users', { as: chief })).json.users;
  say(users.length === 4 && users.find((x) => x.handle === 'bad').banned === true && users.find((x) => x.handle === 'good').role === 'trusted' && users.every((x) => x.created_at === '2026-12-01T00:00:00.000Z'), 'the list of accounts has them all');
  await S.call('PATCH', '/api/v1/admin/users/github%3Axbad', { as: chief, body: { banned: false } });
  await S.call('PATCH', '/api/v1/admin/carts/was_off', { as: chief, body: { status: 'active' } });
  settle();
  say((await S.login('bad')).status === 302 && (await S.slugs()).sort().join() === 'was_off,was_on', 'an administrator can change both');
  await S.call('PATCH', '/api/v1/admin/carts/was_off', { as: chief, body: { featured: true } });
  settle();
  const f = (await S.list()).find((c) => c.slug === 'was_off');
  say(f && f.featured === true, 'a featured mark alone changes nothing else');
}, [
  ['the old ban forgotten', [[ROUTE, '    banned: person ? !!person.banned : false,', '    banned: false,']]],
  ['the old state forgotten', [[KVS, '  if (dynamic && own) return own;', '']]],
]);

// ---------------------------------------------------------------------------------------------------------------------
group('waiting carts', async (code, say) => {
  // With the approval queue on: an approval is about the version the administrator saw.
  const S = site(code, { env: { EMBER_APPROVAL_QUEUE: '1' } });
  const boss = await S.login('boss');
  const anna = await S.login('anna');
  const approve = (q) => S.call('POST', '/api/v1/admin/carts/waits/review', Object.assign({ as: boss, body: { action: 'approve' } }, q || {}));
  await S.publish(anna, 'waits', 100);
  say(!(await S.slugs()).includes('waits'), 'a new cart waits');
  await S.call('GET', '/api/v1/admin/review-queue', { as: boss, place: 'nyc' });
  settle();
  await S.call('GET', '/api/v1/admin/review-queue', { as: boss, place: 'nyc' });      // the administrator looks at version 100 in another place
  await S.publish(anna, 'waits', 101, { source: SRC + '// not seen by anybody\n' });
  pass(2000);
  say((await approve({ place: 'nyc' })).status === 200, 'the administrator approves what he saw');
  settle();
  const text = (await S.call('GET', '/api/v1/carts/waits/cart.ember')).text;
  say(!(await S.slugs()).includes('waits') && !/not seen/.test(text), 'the version that came meanwhile goes on waiting');
  say((await approve()).status === 200 && (await S.slugs()).includes('waits'), 'until it is approved too');
  settle();
  await S.slugs({ place: 'nyc' });
  await S.publish(anna, 'waits', 102, { source: SRC + '// third\n' });
  // a place that hears of the new cart before it hears of its state
  S.W.kept.get('nyc').delete('meta:waits');
  S.W.kept.get('nyc').delete('cart:waits');
  say(!(await S.slugs({ place: 'nyc' })).includes('waits'), 'a place that knows the new version but not its state yet does not show it');
}, [
  ['an approval for every version', [[KVS, "(held.status === 'active' && !(versionCode > held.version_code) && !(st.published_at > held.updated_at))", "held.status === 'active'"]]],
  ['a state of any age', [[KVS, "  if (queueOn && st.status === 'active'", "  if (false && st.status === 'active'"]]],
]);

// ---------------------------------------------------------------------------------------------------------------------
group('names', async (code, say) => {
  const OFF = MC.ed25519KeypairFromSeed('101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f');
  const signed = (slug, vc, text) => {
    const b = { slug, title: 'Release ' + slug, author: 'Ember Team', version: '1.0.0', version_code: vc, source: text };
    const sg = MC.signCartMetaFull(Object.assign({ kind: 'game', min_runtime_version: 10000, sha256: MC.sha256Hex(text), icon_sha256: 'none' }, b), OFF.seedHex);
    return Object.assign(b, { pubkey: sg.pubkey, signature: sg.signature, meta_signature: sg.meta_signature });
  };
  for (const vc of [1, 2147483647]) {
    const S = site(code, { env: { EMBER_OFFICIAL_PUBKEYS: OFF.pubkeyHex } });
    const boss = await S.login('boss');
    const anna = await S.login('anna');
    const t = 'version code ' + vc + ': ';
    await S.publish(anna, 'next_game', vc, { source: SRC + '// by anna\n' });
    say((await S.slugs()).join() === 'next_game', t + '(setup) a community cart');
    // the site ships a game of that name
    S.carts.push({ slug: 'next_game', title: 'Next Game', author: 'Ember Team', summary: '', kind: 'game', version: '1.0.0', version_code: 100, sha256: 'f'.repeat(64), official: true });
    S.texts.next_game = '// from the site';
    const one = async () => (await S.list()).map((c) => c.title + ' v' + c.version_code).join();
    const text = async () => { const r = await S.call('GET', '/api/v1/carts/next_game/cart.ember'); return r.status === 200 ? r.text.split('\n').find((l) => l.startsWith('// ') && !l.includes('@')) : r.status; };
    say((await one()) === 'Next Game v100' && (await text()) === '// from the site', t + 'the game of the site is listed, and its own text is what is downloaded (' + (await one()) + ', ' + (await text()) + ')');
    say((await S.call('GET', '/api/v1/leaderboards/next_game')).status === 200, t + 'its scoreboard is open');
    const mine = (await S.call('GET', '/api/v1/my-carts', { as: anna })).json.carts;
    say(mine.length === 1 && mine[0].version_code === vc && /another name/.test(mine[0].review_note) && S.W.raw('cart:next_game').includes('by anna'), t + 'the author still has the cart, and is told why it is not listed');
    say((await S.publish(anna, 'next_game', vc === 1 ? 200 : 2147483647)).status >= 400, t + 'she cannot put it over the game');
    const adm = (await S.call('GET', '/api/v1/admin/carts', { as: boss })).json.carts.find((c) => c.slug === 'next_game');
    say(adm.title === 'Next Game' && adm.also_in_store && adm.also_in_store.owner_handle === 'anna', t + 'an administrator sees both');
    await S.call('PATCH', '/api/v1/admin/carts/next_game', { as: boss, body: { featured: true } });
    say((await S.list())[0].featured === true, t + 'and changes the one of the site');
    const del = await S.call('DELETE', '/api/v1/admin/carts/next_game', { as: boss });
    settle();
    say(del.status === 200 && (await one()) === 'Next Game v100' && (await text()) === '// from the site' && S.W.raw('cart:next_game') === null, t + 'a removal takes the community cart and leaves the game (' + (await one()) + ', ' + (await text()) + ')');
    say((await S.call('GET', '/api/v1/leaderboards/next_game')).status === 200, t + 'and its scoreboard');
    await S.call('DELETE', '/api/v1/admin/carts/next_game', { as: boss });
    settle();
    say((await one()) === '' && (await text()) === 404, t + 'a second removal takes the game itself');
  }
  {   // a cart that was held back before the site shipped the name; releases of the site through the store
    const S = site(code, { env: { EMBER_OFFICIAL_PUBKEYS: OFF.pubkeyHex } });
    const boss = await S.login('boss');
    const anna = await S.login('anna');
    await S.publish(anna, 'later', 5);
    await S.call('PATCH', '/api/v1/admin/carts/later', { as: boss, body: { status: 'delisted' } });
    S.carts.push({ slug: 'later', title: 'Later', author: 'Ember Team', summary: '', kind: 'game', version: '1.0.0', version_code: 100, official: true });
    S.texts.later = '// from the site';
    settle();
    say((await S.slugs()).join() === 'later' && (await S.call('GET', '/api/v1/carts/later/cart.ember')).text === '// from the site', 'a decision about the community cart says nothing about the game');
    await S.call('DELETE', '/api/v1/my-carts/later', { as: anna });
    settle();
    say((await S.slugs()).join() === 'later', 'its author can remove it');
    await S.W.seed('meta:later', { slug: 'later', kind: 'game', version_code: 5, title: 'Behind', author: 'anna', summary: '' });
    await S.W.seed('index:slugs', ['later']);
    pass(61000);
    say((await S.call('POST', '/api/v1/carts', { body: signed('later', 101, SRC + '// newer release\n') })).status === 409 && S.W.json('meta:later').title === 'Behind', 'a release does not write over somebody\'s cart that stands behind the game');
    await S.call('DELETE', '/api/v1/admin/carts/later', { as: boss });
    settle();
    const old = await S.call('POST', '/api/v1/carts', { body: signed('later', 99, SRC + '// older release\n') });
    const neu = await S.call('POST', '/api/v1/carts', { body: signed('later', 101, SRC + '// newer release\n') });
    settle();
    const c = (await S.list()).find((x) => x.slug === 'later');
    say(old.status === 409 && neu.status === 200 && c.version_code === 101 && /newer release/.test((await S.call('GET', '/api/v1/carts/later/cart.ember')).text), 'an official release that is newer than the shipped game takes its place, in the list and in the download');
    S.carts[0].version_code = 102;
    say((await S.list())[0].version_code === 102 && (await S.call('GET', '/api/v1/carts/later/cart.ember')).text === '// from the site', 'until the site ships a newer one');
  }
  {   // names that are kept
    const S = site(code);
    const boss = await S.login('boss');
    const anna = await S.login('anna');
    for (const slug of ['cinder_run', 'cinder-run', 'cinderrun', 'room_404']) say((await S.publish(anna, slug, 1)).status === 403, 'the name ' + slug + ' is kept for the site');
    say((await S.publish(anna, 'cinder_runner', 1)).status === 201 && (await S.publish(boss, 'room_404', 1)).status === 201, 'a name that only begins like it is free, and an administrator may use it');
  }
}, [
  ['the higher number wins', [['tools/market/rules.cjs', '  return !shippedCart || (storeCart.official === true && storeCart.version_code >= shippedCart.version_code);', '  return !shippedCart || storeCart.version_code >= shippedCart.version_code;']]],
  ['the download asks the store first', [[ROUTE, '      if (look.fromStore) {', "      if (kv) {"]]],
  ['a removal that goes for both', [[ROUTE, '  if (!catalog._dyn.has(slug) || (catalog._static.has(slug) && catalog._shown.has(slug))) {', '  if (true) {']]],
]);

// ---------------------------------------------------------------------------------------------------------------------
group('at once', async (code, say) => {
  const S = site(code, { world: { delay: 4 } });
  const boss = await S.login('boss');
  const names = Array.from({ length: 8 }, (_, i) => 'author' + i);
  const who = await Promise.all(names.map((h, i) => S.login(h, i % 2 ? 'nyc' : 'fra')));
  settle();
  const users = (await S.call('GET', '/api/v1/admin/users', { as: boss })).json.users.map((u) => u.handle);
  say(names.every((h) => users.includes(h)) && users.includes('boss') && users.length === 9, 'eight people who sign in at the same moment are all in the list of accounts (' + users.length + ' of 9)');
  const rs = await Promise.all(who.map((u, i) => S.publish(u, 'cart_' + i, 100, {}, { place: i % 2 ? 'nyc' : 'fra' })));
  say(rs.every((r) => r.status === 201), 'eight carts are published at the same moment');
  settle();
  for (const place of ['fra', 'nyc']) { await S.slugs({ place, fresh: true }); pass(61000); say((await S.slugs({ place, fresh: true })).length === 8, place + ': all eight are in the public list (' + (await S.slugs({ place })).length + ')'); }
  const mine = (await S.call('GET', '/api/v1/my-carts', { as: who[3] })).json.carts;
  say(mine.length === 1 && mine[0].slug === 'cart_3', 'and each author has his own');
  // one goes while one comes
  await Promise.all([S.call('DELETE', '/api/v1/my-carts/cart_0', { as: who[0] }), S.publish(who[1], 'cart_9', 1, {}, { place: 'nyc' })]);
  settle();
  await S.slugs({ fresh: true });
  settle();
  say((await S.slugs({ fresh: true })).sort().join() === ['cart_1', 'cart_2', 'cart_3', 'cart_4', 'cart_5', 'cart_6', 'cart_7', 'cart_9'].join(), 'a cart that goes and one that comes at the same moment (' + (await S.slugs()).length + ')');
  settle();
  S.W.reset();
  for (let i = 0; i < 200; i++) { pass(60000); await S.slugs({ place: i % 2 ? 'nyc' : 'fra', fresh: i % 7 === 0 }); }
  say(S.W.count.writes <= 2 && S.W.count.lists <= 2, 'two hundred looks at the list in three hours write and list next to nothing (' + JSON.stringify(S.W.count) + ')');
}, [
  ['the list is what was written down', [[ROUTE, "  if (!sure && (!due || now - m.listing.get('index') < 60000)) return slugs;", '  return slugs;']]],
  ['the accounts are what was written down', [[ROUTE, "  const ids = Array.from(new Set(noted.concat((keys || []).map((k) => k.name.slice('user:'.length)))));", '  const ids = noted;']]],
]);

// ---------------------------------------------------------------------------------------------------------------------
group('many accounts', async (code, say) => {
  const S = site(code);
  const ids = [];
  for (let i = 0; i < 2500; i++) {
    const id = 'github:n' + i;
    ids.push(id);
    S.W.seed('user:' + id, { id, provider: 'github', sub: 'n' + i, handle: 'n' + i, display_name: 'N ' + i, email: '', role: i === 7 ? 'trusted' : 'author', banned: i % 500 === 0, created_at: '2026-12-01T00:00:00.000Z', last_login_at: '2026-12-01T00:00:00.000Z' });
  }
  S.W.seed('users:ids', ids);
  const boss = await S.login('boss');
  for (const p of ['/api/v1/admin/users', '/api/v1/admin/stats']) {
    S.W.reset();
    const r = await S.call('GET', p, { as: boss });
    const n = r.json.users ? r.json.users.length : r.json.stats.total_users;
    const banned = r.json.users ? r.json.users.filter((u) => u.banned).length : r.json.stats.banned_users;
    say(n === 2501 && banned === 5 && S.W.calls < 500, p + ' with 2501 accounts makes ' + S.W.calls + ' calls of the store, which allows 1000');
  }
}, [
  ['one call for each account', [[KVS, "    if (part.length > 1) { try { got = await kv.get(part, 'json'); } catch (e) { got = null; } }", '']]],
]);

// ---------------------------------------------------------------------------------------------------------------------
group('log', async (code, say) => {
  const S = site(code);
  // what an earlier version wrote: one log for everything
  const old = Array.from({ length: 100 }, (_, i) => ({ id: 'o' + i, ts: new Date(Date.now() - 86400000 - i * 1000).toISOString(), actor_id: 'x', actor_handle: 'x', action: i % 10 === 0 ? 'admin.cart.update' : 'auth.login', target: 't' + i, detail: '' }));
  S.W.seed('audit:v1', old);
  const boss = await S.login('boss');
  const anna = await S.login('anna');
  await S.publish(anna, 'logged', 1);
  await S.call('PATCH', '/api/v1/admin/carts/logged', { as: boss, body: { status: 'delisted' } });
  const log = async () => (await S.call('GET', '/api/v1/admin/stats', { as: boss })).json.stats.recent_audit;
  say((await log())[0].action === 'admin.cart.update' && (await log())[0].target === 'logged', 'a decision is in the log');
  for (let i = 0; i < 120; i++) { if (i % 20 === 0) settle(); await S.login('anna'); }
  for (let i = 0; i < 120; i++) { pass(i % 40 === 0 ? 86400000 : 61000); await S.publish(anna, 'logged', i + 2); }
  const now = await log();
  say(now.some((e) => e.target === 'logged' && e.action === 'admin.cart.update' && e.detail === 'status=delisted'), 'after 120 sign-ins and 120 new versions of one author it is there still');
  say(old.filter((e) => e.action === 'admin.cart.update').every((e) => now.some((x) => x.id === e.id)), 'and so are the decisions of the earlier version');
  say(now.some((e) => e.action === 'cart.publish') && now.length === 50 && now.every((e, i) => i === 0 || e.ts <= now[i - 1].ts), 'new versions are logged too; the page has the newest fifty, in order');
  await Promise.all([1, 2, 3, 4, 5].map((i) => S.call('PATCH', '/api/v1/admin/users/' + encodeURIComponent(anna.id), { as: boss, body: { role: i % 2 ? 'trusted' : 'author' } })));
  settle();
  say((await log()).filter((e) => e.action === 'admin.user.update').length === 5, 'five decisions of one moment are all in the log');
}, [
  ['decisions among everything else', [['tools/market/rules.cjs', "return !!e && typeof e.action === 'string' && e.action.startsWith('admin.');", 'return false;']]],
]);

// ---------------------------------------------------------------------------------------------------------------------
group('authors', async (code, say) => {
  const S = site(code);
  const nice = await S.login('nice_author');
  const other = await S.login('other');
  const boss = await S.login('boss');
  await S.publish(nice, 'one', 100, { author: 'Nice_Author' });
  const r = await S.publish(other, 'two', 100, { author: 'nice_author' });
  say(r.status === 201 && r.json.cart.author === 'other', 'who writes another name on his cart is its author under his own (' + (r.json.cart && r.json.cart.author) + ')');
  const by = async (a) => (await S.list()).filter((c) => c.author.toLowerCase() === a).map((c) => c.slug).join();
  say((await by('nice_author')) === 'one' && (await S.call('GET', '/api/v1/index.json?author=nice_author')).json.carts.length === 1, 'the carts of an author are his own');
  say((await S.list()).find((c) => c.slug === 'one').author === 'Nice_Author', 'spelled as he likes it');
  PEOPLE.double = { sub: '77', handle: 'NICE_author', name: 'N' };
  const twin = await S.login('double');
  const t = await S.publish(twin, 'three', 100, { author: 'nice_author' });
  say(t.status === 201 && /^NICE_author-[0-9a-z]{4}$/.test(t.json.cart.author) && t.json.cart.author.length <= 20, 'a second account with the same handle gets a few letters more (' + (t.json.cart && t.json.cart.author) + ')');
  const t2 = await S.publish(twin, 'three', 101, {});
  say(t2.json.cart.author === t.json.cart.author && (await S.publish(nice, 'one', 101)).json.cart.author === 'nice_author', 'the same ones each time, and the first keeps the name');
  say((await S.publish(boss, 'four', 1, { author: 'Guest Star' })).json.cart.author === 'Guest Star', 'an administrator may name somebody else');
  say((await S.publish(other, 'five', 1, { author: 'Ember Team' })).status === 403, 'the names of the Market itself are refused');
}, [
  ['the name the sender writes', [[ROUTE, '    entry.author = R.authorOf(author, auth.user, catalog.carts);', '']]],
]);

// ---------------------------------------------------------------------------------------------------------------------
group('room', async (code, say) => {
  const S = site(code, { world: { delay: 4 }, env: { EMBER_NEW_AUTHOR_CARTS: '2', EMBER_MAX_COMMUNITY_CARTS: '30' } });
  const anna = await S.login('anna');
  const rs = await Promise.all(Array.from({ length: 10 }, (_, i) => S.publish(anna, 'quick_' + i, 1)));
  say(rs.filter((r) => r.status === 201).length === 2, 'ten carts of a new account at the same moment: two are taken (' + rs.filter((r) => r.status === 201).length + ')');
  pass(660000);
  say((await S.publish(anna, 'quick_later', 1)).status === 429 && (await S.slugs()).length === 2, 'and no third ten minutes later');
  // a cart that does not come about takes no place: the store fails in the middle, and the author tries again, also with another one
  const T = site(code, { env: { EMBER_NEW_AUTHOR_CARTS: '2' } });
  const bert = await T.login('bert');
  say((await T.publish(bert, 'b_first', 1)).status === 201, '(setup) the first cart of a new account');
  T.W.before = async (what, key) => { if (what === 'put' && key.startsWith('cart:')) throw new Error('the store is gone'); };
  await T.publish(bert, 'b_second', 1).catch(() => null);
  T.W.before = null;
  const other = await T.publish(bert, 'b_other', 1);
  say(other.status === 201, 'a second cart that failed half way does not stand in the way of another one (' + other.status + ')');
  say((await T.publish(bert, 'b_third', 1)).status === 429, 'after that the two are there');
  let n = 0;
  let last = 0;
  for (let u = 0; u < 20 && last !== 503; u++) { const a = await S.login('crowd' + u); for (let i = 0; i < 4; i++) { last = (await S.publish(a, 'crowd_' + u + '_' + i, 1)).status; if (last === 201) n++; if (last === 503) break; } }
  say(n === 28 && last === 503, 'the Market of 30 carts is full after 14 more accounts, not after one (' + n + ' carts)');
}, [
  ['carts of one moment that are not counted', [[ROUTE, 'R.roomFor(all.concat(S.newCartsBeside(kv, all).filter((c) => c.slug !== slug)),', 'R.roomFor(all,']]],
  ['a cart that failed and is counted', [[ROUTE, '    if (begun.slug && !(res && res.status < 300)) S.forgetNewCart(env.EMBER_MARKET_KV, begun.slug);', '']]],
  ['a new account like any other', [['tools/market/rules.cjs', '  if (young && mine >= newMax)', '  if (false)']]],
]);

// ---------------------------------------------------------------------------------------------------------------------
group('long requests', async (code, say) => {
  const S = site(code, { carts: [{ slug: 'updraft', title: 'U', kind: 'game', version_code: 1, official: true, author: 'Ember Team', summary: '' }] });
  const anna = await S.login('anna');
  for (const [p, as, max] of [['/api/v1/carts', null, 1572864], ['/api/v1/telemetry/install', null, 65536], ['/api/v1/leaderboards/updraft', null, 4096]]) {
    let given = 0;
    const body = new ReadableStream({ pull(c) { if (given >= 90e6) { c.close(); return; } given += 65536; c.enqueue(new Uint8Array(65536).fill(32)); } }, { highWaterMark: 0 });
    const mod = p.includes('leaderboards') ? code.lb : code.route;
    const r = await mod.onRequest({ request: new Request('https://site.test' + p, { method: 'POST', body, duplex: 'half', headers: { 'cf-connecting-ip': ip() } }), env: S.env('fra') });
    say(r.status >= 400 && given <= max + 2 * 65536, p + ': of 90 MB ' + Math.round(given / 1024) + ' KB are read before the answer ' + r.status);
    let asked = 0;
    const lazy = new ReadableStream({ pull(c) { asked++; c.enqueue(new Uint8Array(1)); c.close(); } }, { highWaterMark: 0 });
    const q = await mod.onRequest({ request: new Request('https://site.test' + p, { method: 'POST', body: lazy, duplex: 'half', headers: { 'cf-connecting-ip': ip(), 'content-length': String(max + 1) } }), env: S.env('fra') });
    say(q.status === 413 || q.status === 400 ? asked === 0 : false, p + ': one that says it is too long is not read at all (' + q.status + ', ' + asked + ')');
  }
  const big = SRC + '// ' + 'x'.repeat(1000000);
  say((await S.publish(anna, 'biggest', 1, { source: big })).status === 201 && S.W.raw('cart:biggest') === big, 'a cart of a million characters arrives whole');
  const umlaut = SRC + '// ' + '\u00e4\u20ac'.repeat(50000);
  say((await S.publish(anna, 'letters', 1, { source: umlaut })).status === 201 && S.W.raw('cart:letters') === umlaut, 'and so do letters that fall between two pieces');
}, [
  ['a request that is read to its end', [[KVS, '    if (size > max) {', '    if (false) {']]],
  ['a length that is not looked at', [[KVS, "  if (Number(request.headers.get('content-length')) > max) throw tooLarge();", '']]],
]);

// ---------------------------------------------------------------------------------------------------------------------
// What each request takes from the store: writes/deletes/lists. The numbers stand here so that a change shows.
group('costs', async (code, say) => {
  const S = site(code, { carts: [{ slug: 'updraft', title: 'U', kind: 'game', version_code: 1, official: true, author: 'Ember Team', summary: '' }], texts: { updraft: SRC } });
  luck(0.99);
  const list = [];
  const is = async (what, want, fn) => {
    settle();
    S.W.reset();
    const r = await fn();
    const c = S.W.count;
    const got = c.writes + '/' + c.deletes + '/' + c.lists;
    list.push(what + ' ' + got + ' (' + c.reads + ' reads)');
    say(got === want && !(r && r.status >= 400), what + ': ' + want + ' (' + got + (r && r.status >= 400 ? ', status ' + r.status : '') + ')');
  };
  await is('the very first look at the list', '1/0/1', () => S.call('GET', '/api/v1/index.json'));
  await is('the list of carts', '0/0/0', () => S.call('GET', '/api/v1/index.json'));
  await is('a download', '1/0/0', () => S.call('GET', '/api/v1/carts/updraft/cart.ember'));
  await is('an install report', '1/0/0', () => S.call('POST', '/api/v1/telemetry/install', { body: { slug: 'updraft' } }));
  await is('the start of a sign-in', '0/0/0', () => S.start());
  let boss = null;
  let anna = null;
  await is('the first sign-in of a person', '3/0/0', async () => { anna = await S.login('anna'); });
  await is('another sign-in of the same day', '1/0/0', async () => { anna = await S.login('anna'); });
  boss = await S.login('boss');
  await is('a new cart', '8/1/1', () => S.publish(anna, 'costly', 1));
  await is('the list after a change', '1/0/1', () => S.call('GET', '/api/v1/index.json'));
  await is('the list after that', '0/0/0', () => S.call('GET', '/api/v1/index.json'));
  await is('a new version', '6/1/1', () => S.publish(anna, 'costly', 2));
  await is('a star', '3/0/0', () => S.call('POST', '/api/v1/carts/costly/star', { as: anna }));
  await is('the same star again', '0/0/0', () => S.call('POST', '/api/v1/carts/costly/star', { as: anna }));
  await is('an author\'s own list', '0/0/0', () => S.call('GET', '/api/v1/my-carts', { as: anna }));
  await is('the page of an administrator', '0/0/3', () => S.call('GET', '/api/v1/admin/stats', { as: boss }));
  await is('a decision about a cart', '3/0/1', () => S.call('PATCH', '/api/v1/admin/carts/costly', { as: boss, body: { featured: true } }));
  await is('a decision about a person', '3/0/0', () => S.call('PATCH', '/api/v1/admin/users/' + encodeURIComponent(anna.id), { as: boss, body: { role: 'trusted' } }));
  await is('a cart that is removed', '6/6/1', () => S.call('DELETE', '/api/v1/my-carts/costly', { as: anna }));
  await is('a sign-out', '0/1/0', () => S.call('POST', '/api/v1/auth/logout', { as: anna }));
  const post = (tag, score) => S.call('POST', '/api/v1/leaderboards/updraft', { body: { tag, score } });
  await is('a new best', '2/0/1', () => post('ANNA', 10));
  await is('a score that is not better', '0/0/0', () => post('ANNA', 9));
  await is('the first look at the board after it', '1/0/1', () => S.call('GET', '/api/v1/leaderboards/updraft'));
  await is('a look at a board', '0/0/0', () => S.call('GET', '/api/v1/leaderboards/updraft', { fresh: true }));
  luck();
  console.log('(info) writes/deletes/lists: ' + list.join('; '));
}, [
  ['a limiter in the store', [[ROUTE, "  if (!checkRateLimit(kv, 'star:' + auth.user.id, STAR_RATE_MAX) ||", "  await kv.put('rl:star', '1'); if (!checkRateLimit(kv, 'star:' + auth.user.id, STAR_RATE_MAX) ||"]]],
]);

// ---------------------------------------------------------------------------------------------------------------------
// The store stops at the n-th call of a request (from there on, or for that one call), for every n: a person, a cart or a decision is never lost.
group('break', async (code, say) => {
  const DO = {
    'a sign-in': (S) => S.login('anna'),
    'a new version': (S, w) => S.publish(w.anna, 'kept', 101),
    'a new cart': (S, w) => S.publish(w.anna, 'fresh', 1),
    'a decision about a cart': (S, w) => S.call('PATCH', '/api/v1/admin/carts/kept', { as: w.boss, body: { status: 'delisted' } }),
    'a decision about a person': (S, w) => S.call('PATCH', '/api/v1/admin/users/' + encodeURIComponent(w.bert.id), { as: w.boss, body: { banned: true } }),
    'a removal': (S, w) => S.call('DELETE', '/api/v1/my-carts/kept', { as: w.anna }),
  };
  for (const [what, run] of Object.entries(DO)) {
    const bad = [];
    let steps = 0;
    for (const mode of ['from', 'one']) {
      for (let n = 1; n < 80; n++) {
        const S = site(code);
        const w = { boss: await S.login('boss'), anna: await S.login('anna'), bert: await S.login('bert') };
        await S.call('PATCH', '/api/v1/admin/users/' + encodeURIComponent(w.anna.id), { as: w.boss, body: { role: 'trusted' } });
        await S.publish(w.anna, 'kept', 100);
        await S.publish(w.bert, 'other', 7);
        settle();
        await S.slugs();
        rename('anna');                            // the sign-in writes the account
        let i = 0;
        let hit = false;
        S.W.before = async () => { i++; if (mode === 'one' ? i === n : i >= n) { hit = true; throw new Error('the store is gone'); } };
        let r = { status: -1 };
        try { r = await run(S, w); } catch (e) { /* the request ended */ }
        S.W.before = null;
        steps = Math.max(steps, i);
        settle();
        const boss = await S.login('boss');
        const users = (await S.call('GET', '/api/v1/admin/users', { as: boss })).json.users;
        const carts = (await S.call('GET', '/api/v1/admin/carts', { as: boss })).json.carts;
        const u = (h) => users.find((x) => x.handle === h);
        const kept = carts.find((c) => c.slug === 'kept');
        const pub = await S.slugs();
        const at = mode + ' ' + n + ': ';
        if (users.length !== 3 || !u('anna') || u('anna').role !== 'trusted') bad.push(at + 'people ' + users.map((x) => x.handle + ' ' + x.role).join());
        if (!pub.includes('other')) bad.push(at + 'somebody else\'s cart');
        if (what !== 'a removal' && (!kept || kept.owner_handle !== 'anna')) bad.push(at + 'the cart');
        if (what === 'a removal' && r.status === 200 && (kept || (await S.call('GET', '/api/v1/carts/kept/cart.ember')).status !== 404)) bad.push(at + 'removed and there');
        if (what === 'a decision about a cart' && r.status === 200 && pub.includes('kept')) bad.push(at + 'the decision');
        if (what === 'a decision about a person' && r.status === 200 && (!u('bert').banned || (await S.login('bert')).status !== 403)) bad.push(at + 'the ban');
        if (what === 'a new cart' && r.status === 201 && !pub.includes('fresh')) bad.push(at + 'the new cart');
        if (what === 'a new version' || what === 'a new cart' || what === 'a removal') {      // whoever does it again has it
          const again = await S.login('anna');
          const slug = what === 'a new cart' ? 'fresh' : 'kept';
          if (what === 'a removal') { await S.call('DELETE', '/api/v1/my-carts/kept', { as: again }); settle(); if ((await S.slugs()).includes('kept')) bad.push(at + 'not removed the second time'); }
          else { await S.publish(again, slug, 102); settle(); const t = await S.call('GET', '/api/v1/carts/' + slug + '/cart.ember'); if (!(await S.slugs()).includes(slug) || !t.text.includes(slug + ' 102')) bad.push(at + 'not published the second time'); }
        }
        if (!hit) break;
      }
    }
    say(bad.length === 0 && steps >= 5, what + ', stopped at each of its ' + steps + ' calls of the store, loses nothing (' + bad.slice(0, 3).join('; ') + ')');
  }
}, [
  ['the account written first and the decision not at all', [[ROUTE, "      await kv.put('ban:' + target.id,", "      if (false) await kv.put('ban:' + target.id,"], [ROUTE, "    await kv.put('user:' + target.id,", "    if (body.role !== undefined) await kv.put('user:' + target.id,"]]],
]);

// ---------------------------------------------------------------------------------------------------------------------
// The author acts in the minute after a decision, in a place that has not heard of it: whatever he does, the decision is there in the end.
group('the minute after', async (code, say) => {
  const begin = async () => {
    const S = site(code);
    const w = { S, boss: await S.login('boss'), bob: await S.login('bob', 'nyc') };
    await S.publish(w.bob, 'b_one', 1, {}, { place: 'nyc' });
    settle();
    await S.call('GET', '/api/v1/my-carts', { as: w.bob, place: 'nyc' });
    await S.publish(w.bob, 'b_one', 1, {}, { place: 'nyc' });      // (refused: nyc has every record of the cart now)
    return w;
  };
  const shown = async (S) => { let n = 0; for (const place of ['fra', 'nyc', 'syd']) if ((await S.slugs({ place, fresh: true })).includes('b_one') || (await S.call('GET', '/api/v1/carts/b_one/cart.ember', { place })).status === 200) n++; return n; };
  const later = async (S) => { pass(600000); return shown(S); };
  const offs = [['delisted', 'PATCH', { status: 'delisted' }], ['rejected', 'PATCH', { status: 'rejected' }], ['put on hold', 'PATCH', { status: 'pending' }], ['removed', 'DELETE']];
  for (const [what, method, body] of offs) {
    for (const wait of [5000, 120000]) {
      for (const way of ['a new version', 'removes it and publishes the name again']) {
        const { S, boss, bob } = await begin();
        say((await S.call(method, '/api/v1/admin/carts/b_one', { as: boss, body })).status === 200, '(setup) an administrator acts');
        pass(wait);
        const r = [];
        if (way !== 'a new version') r.push((await S.call('DELETE', '/api/v1/my-carts/b_one', { as: bob, place: 'nyc' })).status);
        r.push((await S.publish(bob, 'b_one', 2, {}, { place: 'nyc' })).status);
        const n = await later(S);
        const again = (await S.publish(bob, 'b_one', 3, {}, { place: 'nyc' })).status;
        const m = await later(S);
        say(n === 0 && m === 0, what + ', ' + wait / 1000 + ' s later its author ' + (way === 'a new version' ? 'publishes ' : '') + way + ' (' + r.join() + ', later ' + again + '): it is not public (' + n + ', ' + m + ')');
        if (wait === 5000 && way === 'a new version') {
          // the administrators can bring it back
          const done = what === 'removed' && !(await S.call('GET', '/api/v1/admin/carts', { as: boss })).json.carts.some((c) => c.slug === 'b_one')
            ? await S.publish(boss, 'b_one', 9) : await S.call('PATCH', '/api/v1/admin/carts/b_one', { as: boss, body: { status: 'active' } });
          say(done.status < 300 && (await later(S)) === 3, what + ': an administrator brings it back (' + done.status + ')');
        }
      }
    }
  }
}, [
  ['a removal that leaves no decision', [[ROUTE, "    if (byAdmin) await kv.put('held:' + slug,", "    if (false) await kv.put('held:' + slug,"]]],
  ['a removal by the author that takes the decision along', [[ROUTE, '    await removeCartRecords(kv, slug, true);', '    await removeCartRecords(kv, slug, held);']]],
]);

// ---------------------------------------------------------------------------------------------------------------------
group('a name that the site takes', async (code, say) => {
  // somebody's cart was held back and is gone; later the site ships a game of that name
  for (const how of ['delisted, then removed by its author', 'removed by an administrator', 'removed by its author']) {
    const S = site(code);
    const boss = await S.login('boss');
    const bob = await S.login('bob');
    await S.publish(bob, 'moon_base', 1);
    if (how[0] === 'd') await S.call('PATCH', '/api/v1/admin/carts/moon_base', { as: boss, body: { status: 'delisted' } });
    settle();
    await (how === 'removed by an administrator' ? S.call('DELETE', '/api/v1/admin/carts/moon_base', { as: boss }) : S.call('DELETE', '/api/v1/my-carts/moon_base', { as: bob }));
    settle();
    S.carts.push({ slug: 'moon_base', title: 'Moon Base', kind: 'game', version_code: 1, official: true, author: 'Ember Team', summary: '' });
    S.texts.moon_base = '// from the site';
    const l = (await S.list()).find((c) => c.slug === 'moon_base');
    const t = await S.call('GET', '/api/v1/carts/moon_base/cart.ember');
    const b = await S.call('GET', '/api/v1/leaderboards/moon_base');
    say(l && l.title === 'Moon Base' && t.text === '// from the site' && b.status === 200, how + ': the game of the site is listed, downloaded and has its scoreboard (' + (l && l.title) + ', ' + t.status + ', ' + b.status + ')');
  }
}, [
  ['a decision that outlives its cart and meets another', [[KVS, 'meta ? R.storeWins(meta, shipped) : !shipped && !!(own || held);', 'meta ? R.storeWins(meta, shipped) : !!(own || held);']]],
]);

// ---------------------------------------------------------------------------------------------------------------------
group('approved while it is reviewed', async (code, say) => {
  let go = null;
  const gate = new Promise((r) => { go = r; });
  const S = site(code, { env: { EMBER_APPROVAL_QUEUE: '1', EMBER_OPENAI_API_KEY: 'k', EMBER_OPENAI_USE_MODERATION: '0', __AI_FETCH: async () => { await gate; return Response.json({ choices: [{ message: { content: JSON.stringify({ code_risk: 'high', ux_hazards: [], content_flags: [], confidence: 0.9, summary: 'not sure' }) } }] }); } } });
  const boss = await S.login('boss');
  const anna = await S.login('anna');
  const p = S.publish(anna, 'watched', 5);
  while (!S.W.raw('meta:watched') || !S.W.raw('index:slugs')) await new Promise((r) => setTimeout(r, 5));
  pass(2000);
  say((await S.call('POST', '/api/v1/admin/carts/watched/review', { as: boss, body: { action: 'approve' } })).status === 200, 'an administrator approves a cart while the reviewer still reads it');
  pass(2000);
  go();
  say((await p).json.cart.status === 'active', 'the reviewer is not sure; the cart is public');
  settle();
  say((await S.slugs()).includes('watched'), 'and stays so');
  // the approval was for that cart: taken off and published again under the same name, also with a lower number, it waits anew
  settle();
  await S.call('DELETE', '/api/v1/my-carts/watched', { as: anna });
  settle();
  for (const vc of [3, 6]) { const r = await S.publish(anna, 'watched', vc); settle(); say(r.status < 300 && !(await S.slugs()).includes('watched'), 'taken off and published again with number ' + vc + ' it waits (' + r.status + ')'); }
}, [
  ['the time of the review taken for that of the publishing', [[KVS, '!(st.published_at > held.updated_at))', '!(st.updated_at > held.updated_at))']]],
  ['an approval for the name', [[KVS, ' && !(st.published_at > held.updated_at))', ')']]],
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
