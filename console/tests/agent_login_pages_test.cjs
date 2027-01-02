#!/usr/bin/env node
// agent_login_pages_test.cjs [REPO]: the same "let my coding agent publish one game" rules on the Pages Functions (functions/api/v1/[[route]].js) with a
// KV that is a Map: the flow, what a pass may not do (each refusal next to the same request made right), that only hashes are stored, and that a
// flood of codes cannot use more than the agents' own count of the site's writes of a day. Nothing leaves this process. ASCII only.
'use strict';
const fs = require('fs');
const os = require('os');
const path = require('path');
const { pathToFileURL } = require('url');
const ROOT = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
let checks = 0, failures = 0;
const check = (ok, msg) => { checks++; if (!ok) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); };

class KV {
  constructor() { this.m = new Map(); this.puts = 0; }
  async get(k, t) { if (!this.m.has(k)) return null; const v = this.m.get(k); return t === 'json' ? JSON.parse(v) : v; }
  async put(k, v) { this.puts++; this.m.set(k, v); }
  async delete(k) { this.m.delete(k); }
  async list(o) { const p = (o && o.prefix) || ''; return { keys: [...this.m.keys()].filter((k) => k.startsWith(p)).map((name) => ({ name })), list_complete: true }; }
}
const LAMP = '// @cart.title: T\nglobal s: i64 = 0;\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() { cls(1); }\n';

(async () => {
  const src = path.join(ROOT, 'functions/api/v1/[[route]].js');
  let mod;
  try { mod = await import(pathToFileURL(src).href); } catch (e) { const t = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'agp-')), 'route.mjs'); fs.writeFileSync(t, fs.readFileSync(src)); mod = await import(pathToFileURL(t).href); }
  const kv = new KV();
  const env = { EMBER_MARKET_KV: kv, EMBER_SESSION_SECRET: 'robust-test-secret-key-at-least-32-chars!!', EMBER_ALLOW_DEV_AUTH: '1', EMBER_APPROVAL_QUEUE: '0', EMBER_ANON_WRITES_PER_DAY: '600',
    ASSETS: { fetch: async (req) => (new URL(req.url).pathname.endsWith('/index.json') ? new Response('{"carts":[]}', { status: 200 }) : new Response('', { status: 404 })) } };
  let ipn = 0;
  const call = async (method, p, o) => {
    const x = o || {};
    const headers = Object.assign({ 'cf-connecting-ip': x.ip || ('7.7.' + ((ipn >> 8) & 255) + '.' + (ipn++ & 255)) }, x.headers || {});
    if (x.cookie) headers.cookie = x.cookie;
    if (x.csrf) headers['x-csrf-token'] = x.csrf;
    let body;
    if (x.body !== undefined) { headers['content-type'] = 'application/json'; body = JSON.stringify(x.body); }
    const r = await mod.onRequest({ request: new Request('http://127.0.0.1' + p, { method, headers, body }), env });
    const text = await r.text();
    let json = {};
    try { json = JSON.parse(text); } catch { /* not JSON */ }
    return { status: r.status, json, headers: r.headers };
  };
  const cookieStr = (h) => (h.getSetCookie ? h.getSetCookie() : []).map((c) => c.split(';')[0]).filter((c) => !/=$/.test(c)).join('; ');
  const person = async (handle) => {
    const l = await call('GET', '/api/v1/auth/login?provider=dev&handle=' + handle + '&return_to=%2F');
    const loc = new URL(l.headers.get('location'), 'http://127.0.0.1');
    const cb = await call('GET', loc.pathname + loc.search, { cookie: cookieStr(l.headers) });
    const cookie = cookieStr(cb.headers);
    const me = await call('GET', '/api/v1/auth/me', { cookie });
    return { cookie, csrf: me.json.csrf_token, ok: !!me.json.authenticated };
  };
  const sha = async (t) => Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', new TextEncoder().encode(t)))).map((b) => b.toString(16).padStart(2, '0')).join('');
  const alice = await person('alice');
  check(alice.ok && !!alice.csrf, 'a person signs in (dev sign-in)');
  const secret = 'ab'.repeat(32);
  const st = await call('POST', '/api/v1/agent/device', { body: { slug: 'lampgame', secret_hash: await sha(secret) } });
  const code = st.json.user_code;
  check(st.status === 200 && /^[A-Z2-9]{4}-[A-Z2-9]{4}$/.test(code || '') && st.json.minutes === 60, 'start: a code comes back for one game and 60 minutes (' + code + ')');
  const stored = JSON.stringify([...kv.m.entries()]);
  check(!stored.includes(secret), 'only the hash of the secret is stored, never the secret');
  const dev = 'agentdev:' + code;
  const look = await call('POST', '/api/v1/agent/device/lookup', { cookie: alice.cookie, csrf: alice.csrf, body: { user_code: code } });
  const lookNo = await call('POST', '/api/v1/agent/device/lookup', { body: { user_code: code } });
  check(look.status === 200 && look.json.slug === 'lampgame' && lookNo.status === 401, 'lookup: needs the account; shows the name');
  const nocsrf = await call('POST', '/api/v1/agent/device/decide', { cookie: alice.cookie, body: { user_code: code, approve: true } });
  check(nocsrf.status === 403, 'decide without the CSRF token is refused');
  const pend = await call('POST', '/api/v1/agent/token', { body: { device_code: code + '.' + secret } });
  check(pend.json.status === 'pending', 'poll: pending until the person answers');
  const yes = await call('POST', '/api/v1/agent/device/decide', { cookie: alice.cookie, csrf: alice.csrf, body: { user_code: code, approve: true } });
  await new Promise((r) => setTimeout(r, 2200));
  const done = await call('POST', '/api/v1/agent/token', { body: { device_code: code + '.' + secret } });
  const pass = done.json.status === 'approved' ? 'epa1.' + done.json.user_hash + '.' + done.json.pass_id + '.' + secret : '';
  check(yes.status === 200 && !!pass && done.json.slug === 'lampgame', 'yes, then the poll hands over what the agent needs to make its pass');
  const stored2 = JSON.stringify([...kv.m.entries()]);
  check(!stored2.includes(secret) && !stored2.includes(pass), 'after the yes the store still holds no secret and no pass');
  const pub = (over, hdr) => call('POST', '/api/v1/carts', { headers: hdr === undefined ? { authorization: 'Bearer ' + pass } : hdr, body: Object.assign({ slug: 'lampgame', title: 'Lamp', summary: 's', version: '1.0.0', version_code: 10000, source: LAMP }, over || {}) });
  const p1 = await pub();
  check(p1.status === 200 || p1.status === 201, 'control: the pass publishes its own game (' + p1.status + ' ' + (p1.json.error || '') + ')');
  const p2 = await pub({ slug: 'othergame' });
  const p3 = await pub({ kind: 'bootloader', version_code: 10001 });
  const p4 = await pub({ official: true, version_code: 10002 });
  const p5 = await pub({ pubkey: 'ab'.repeat(32), signature: 'cd'.repeat(64), version_code: 10003 });
  check(p2.status === 403 && p3.status === 403 && p4.status === 403 && p5.status === 403, 'another name, a bootloader, "official" and a signature are refused');
  const bad = await pub({ version_code: 10004 }, { authorization: 'Bearer ' + pass.slice(0, -1) + (pass.endsWith('0') ? '1' : '0') });
  const none = await pub({ version_code: 10004 }, {});
  check(bad.status === 401 && none.status === 401, 'a wrong pass and no pass are refused');
  const cookiePlusBearer = await call('POST', '/api/v1/carts', { cookie: alice.cookie, headers: { authorization: 'Bearer ' + pass }, body: { slug: 'othergame', title: 'O', summary: 's', version: '1.0.0', version_code: 10000, source: LAMP } });
  check(cookiePlusBearer.status === 403, 'a pass next to a session cookie is still held to its one game (the cookie is not read)');
  const me = await call('GET', '/api/v1/my-carts', { headers: { authorization: 'Bearer ' + pass } });
  check(me.status === 401, 'the pass is nothing on my-carts');
  const list = await call('GET', '/api/v1/agent/passes', { cookie: alice.cookie });
  const id = list.json.passes && list.json.passes[0] && list.json.passes[0].id;
  const bob = await person('bob');
  const bobEnd = await call('DELETE', '/api/v1/agent/passes/' + id, { cookie: bob.cookie, csrf: bob.csrf });
  const still = await pub({ version: '1.0.1', version_code: 10010 });
  check(list.json.passes.length === 1 && bobEnd.status === 404 && (still.status === 200 || still.status === 201), 'control: another account cannot end it');
  const end = await call('DELETE', '/api/v1/agent/passes/' + id, { cookie: alice.cookie, csrf: alice.csrf });
  const after = await pub({ version: '1.0.2', version_code: 10020 });
  check(end.status === 200 && after.status === 401, 'the owner ends it; the next publish is refused');
  const s2 = 'cd'.repeat(32);
  const st2 = await call('POST', '/api/v1/agent/device', { body: { slug: 'lampgame', secret_hash: await sha(s2) } });
  const lkA = await call('POST', '/api/v1/agent/device/lookup', { cookie: alice.cookie, csrf: alice.csrf, body: { user_code: st2.json.user_code } });
  const lkB = await call('POST', '/api/v1/agent/device/lookup', { cookie: bob.cookie, csrf: bob.csrf, body: { user_code: st2.json.user_code } });
  const yesB = await call('POST', '/api/v1/agent/device/decide', { cookie: bob.cookie, csrf: bob.csrf, body: { user_code: st2.json.user_code, approve: true } });
  check(lkA.json.slug_state === 'yours' && lkB.json.slug_state === 'others' && yesB.status === 409, 'a code for a game already on the Market: the owner is told it would replace theirs; another account may not approve it');
  // a flood of codes from many senders takes only the agents' own count of the day (90 codes, 90 writes of the site's 600), then "paused"
  const kv2 = new KV();
  env.EMBER_MARKET_KV = kv2; env.EMBER_ANON_WRITES_PER_DAY = '600';
  let made = 0, paused = 0;
  for (let i = 0; i < 120; i++) {
    const r = await call('POST', '/api/v1/agent/device', { body: { slug: 'flood' + (i % 9), secret_hash: '1'.repeat(64) } });
    if (r.status === 200) made++; else if (r.status === 429 || r.status === 503) paused++;
  }
  check(made === 60 && paused === 60 && kv2.puts >= 60 && kv2.puts <= 70, 'a flood of codes from many senders stops at the agents\' own count (60 in ten minutes, 90 a day, never more than 90 of the site\'s 600 writes): ' + made + ' made, ' + paused + ' turned away, ' + kv2.puts + ' writes (the codes and the few that tell the other copies)');
  env.EMBER_ANON_WRITES_PER_DAY = '600'; env.EMBER_MARKET_KV = new KV();
  let held = 0;
  for (let i = 0; i < 8; i++) { const r = await call('POST', '/api/v1/agent/device', { ip: '9.9.9.9', body: { slug: 'same', secret_hash: '2'.repeat(64) } }); if (r.status === 429) held++; }
  check(held >= 1, 'control: the same sender asking over and over is held back (429 ' + held + ' times)');
  check(done.status === 200 && dev.length > 0, 'done');
  // the page, run against a small stand-in for the browser: when the list of passes cannot be read it SAYS so (never an empty place)
  {
    const vm = require('vm');
    const html = fs.readFileSync(path.join(ROOT, 'web/console/agent/login.html'), 'utf8');
    const code = /<script>([\s\S]*?)<\/script>/.exec(html)[1];
    const run = (answers) => {
      const els = {};
      const mk = (id) => ({ id, hidden: false, textContent: '', children: [], className: '', value: '', listeners: {},
        appendChild(c) { this.children.push(c); }, addEventListener(t, f) { this.listeners[t] = f; }, setAttribute() {}, get text() { return this.textContent + this.children.map((c) => c.text || c.textContent || '').join(' '); } });
      const doc = { getElementById: (id) => els[id] || (els[id] = mk(id)), createElement: (t) => mk(t), createTextNode: (t) => ({ textContent: t }) };
      const fetchStub = async (url, o) => { const u = url.replace('/api/v1', ''); const a = answers[(o.method || 'GET') + ' ' + u.split('?')[0]] || { status: 404, body: { ok: false, error: 'none' } }; return { status: a.status, json: async () => a.body }; };
      const win = { top: null, location: { assign() {}, href: 'x' } }; win.self = win.top = win;
      const ctx = { window: win, document: doc, fetch: fetchStub, encodeURIComponent, Math, Date, String, JSON, Promise, setTimeout };
      vm.runInNewContext(code, ctx);
      return { els, doc };
    };
    const me = { status: 200, body: { ok: true, authenticated: true, csrf_token: 'c', user: { handle: 'alice' } } };
    for (const st of [503, 429]) {
      const r = run({ 'GET /auth/me': me, 'GET /agent/passes': { status: st, body: { ok: false, error: 'too many tries' } } });
      await new Promise((res) => setTimeout(res, 20));
      const box = r.els.passlist, sec = r.els.passes;
      check(sec && sec.hidden === false && /cannot be read just now/.test(box.text), 'the page says "The list cannot be read just now" when the list answers ' + st + ' (it does not show an empty place)');
    }
    const ok = run({ 'GET /auth/me': me, 'GET /agent/passes': { status: 200, body: { ok: true, passes: [] } } });
    await new Promise((res) => setTimeout(res, 20));
    check(ok.els.passes.hidden === true && !/cannot be read/.test(ok.els.passlist.text), 'CONTROL: a list that is really empty shows nothing (and no complaint)');
    const one = run({ 'GET /auth/me': me, 'GET /agent/passes': { status: 200, body: { ok: true, passes: [{ id: '0123456789abcdef', slug: 'lamp', created: 1, expires: Date.now() + 60000 }] } }, 'DELETE /agent/passes/0123456789abcdef': { status: 429, body: { ok: false, error: 'too many tries' } } });
    await new Promise((res) => setTimeout(res, 20));
    const btn = one.els.passlist.children[0] && one.els.passlist.children[0].children.find((c) => c.textContent === 'End it now');
    check(!!btn && one.els.passes.hidden === false, 'CONTROL: a list with a pass shows it with the button "End it now"');
    if (btn) { btn.listeners.click(); await new Promise((res) => setTimeout(res, 20)); }
    check(/could not be ended/.test(one.els.passlist.text), 'an end that is refused says so on the page');
    check(one.els.who && one.els.who.textContent === 'alice', 'the page names who is signed in');
  }
  console.log('agent_login_pages_test: ' + checks + ' checks');
  console.log(failures ? 'agent_login_pages_test: FAIL (' + failures + ')' : 'agent_login_pages_test: PASS');
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.log('agent_login_pages_test: FAIL ' + (e && e.stack || e)); process.exit(1); });
