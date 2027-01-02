#!/usr/bin/env node
// agent_login_repairs_test.cjs [REPO]: what a stranger (or one busy address) can do to the site through the agent sign-in, on the Pages Functions with the KV
// model of the tests (market_kv_model.cjs: a value read is up to 60 s old, a free plan stops at 1,000 writes, deletes and lists a day, and every call is counted).
// Each case has a CONTROL (the same thing done right works), so that a refusal is shown to come from the rule. The rules under test:
//   - made-up input never costs a KV write, delete or list (its shape and a hash or signature are looked at first);
//   - each limit is a counter of its own that no other traffic can push out (a flood of made-up codes does not wash out the site's limits);
//   - the codes of agents have a count of their own and are not switched off by what players write in a day;
//   - the page that says yes shows exactly what will happen (a name that waits for review is taken; who is signed in).
// Nothing leaves this process. ASCII only.
'use strict';
const path = require('path');
const crypto = require('crypto');
const M = require('./market_kv_model.cjs');
const ROOT = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
let checks = 0, failures = 0;
const check = (ok, msg) => { checks++; if (!ok) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); };
const sha = (t) => crypto.createHash('sha256').update(t).digest('hex');
const SRC = '// @cart.title: T\nglobal s: i64 = 0;\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() { cls(1); }\n';

let fns = null;
async function site(extra, carts, worldOpt) {
  fns = fns || await M.loadFunctions(ROOT);
  const W = new M.World(worldOpt);
  const base = Object.assign({ EMBER_SESSION_SECRET: 'review-secret-key-at-least-32-chars!!!!', EMBER_OAUTH_GITHUB_CLIENT_ID: 'id', EMBER_OAUTH_GITHUB_CLIENT_SECRET: 's', EMBER_ADMIN_EMAILS: 'admin@ember.dev', EMBER_APPROVAL_QUEUE: '0', ASSETS: M.shipped(carts || [], {}) }, extra || {});
  const envs = {};
  const env = (place) => envs[place] || (envs[place] = Object.assign({ EMBER_MARKET_KV: W.place(place) }, base));
  const call = async (place, method, p, o) => M.answer(await (p.startsWith('/api/v1/leaderboards') ? fns.lb : fns.route).onRequest({ request: M.request(method, p, o), env: env(place), waitUntil() {} }));
  const login = async (place, sub, email) => {
    const e = env(place);
    e.__OAUTH_EXCHANGE = async () => ({ sub, handle: sub, name: sub, email: email || sub + '@x.test', email_verified: true });
    const r = await call(place, 'GET', '/api/v1/auth/login?provider=github&return_to=%2Fagent%2Flogin');
    const st = new URL(r.headers.get('location')).searchParams.get('state');
    const c = await call(place, 'GET', '/api/v1/auth/callback?code=x&state=' + st, { headers: { cookie: r.headers.getSetCookie()[0].split(';')[0] } });
    const cs = c.headers.getSetCookie().map((x) => x.split(';')[0]).filter((x) => !x.endsWith('='));
    return { headers: { cookie: cs.join('; '), 'x-csrf-token': (cs.find((x) => x.startsWith('ember_csrf=')) || '').slice(11) }, id: 'github:' + sub };
  };
  const start = (place, slug, secret, ip, headers) => call(place, 'POST', '/api/v1/agent/device', { ip, headers, body: { slug, secret_hash: sha(secret) } });
  const decide = (place, u, code, approve) => call(place, 'POST', '/api/v1/agent/device/decide', { headers: u.headers, body: { user_code: code, approve } });
  const lookup = (place, u, code) => call(place, 'POST', '/api/v1/agent/device/lookup', { headers: u.headers, body: { user_code: code } });
  const poll = (place, code, secret, ip, headers) => call(place, 'POST', '/api/v1/agent/token', { ip, headers, body: { device_code: code + '.' + secret } });
  const cart = (slug, vc, more) => Object.assign({ slug, title: 'T', summary: 's', version: '1.0.0', version_code: vc, source: SRC }, more || {});
  const getPass = async (place, u, slug, ip) => {
    const secret = crypto.randomBytes(32).toString('hex');
    const s = await start(place, slug, secret, ip);
    const d = await decide(place, u, s.json.user_code, true);
    if (d.status !== 200) return { err: d, start: s };
    const p = await poll(place, s.json.user_code, secret, ip);
    return { bearer: 'epa1.' + p.json.user_hash + '.' + p.json.pass_id + '.' + secret, id: p.json.pass_id, code: s.json.user_code, secret, polled: p.json };
  };
  const pub = (place, pass, body, ip) => call(place, 'POST', '/api/v1/carts', { ip, headers: { authorization: 'Bearer ' + pass }, body });
  return { W, env, call, login, start, decide, lookup, poll, cart, getPass, pub };
}
const hex16 = (i) => i.toString(16).padStart(16, '0');
const codeOf = (i) => { const abc = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789'; let c = ''; for (let k = 0; k < 8; k++) { c += abc[i % 32]; i = Math.floor(i / 32); } return c; };

(async () => {
  console.log('-- ending passes: a made-up id costs no delete');
  {
    const s = await site();
    const u = await s.login('fra', 'mallory'), bob = await s.login('fra', 'bob');
    const d0 = s.W.count.deletes, codes = [];
    for (let i = 0; i < 200; i++) codes.push((await s.call('fra', 'DELETE', '/api/v1/agent/passes/' + hex16(i + 1), { headers: u.headers })).status);
    check(s.W.count.deletes === d0, '200 ends of passes that are not there: no KV delete (' + (s.W.count.deletes - d0) + ')');
    check(codes.includes(404) && codes.includes(429) && codes.filter((c) => c === 429).length >= 150, 'they are answered 404, then held back by a limit of the account (' + codes.filter((c) => c === 429).length + ' of 200 held back)');
    const bad = await s.call('fra', 'DELETE', '/api/v1/agent/passes/not-an-id', { headers: bob.headers });
    check(bad.status === 400 && s.W.count.deletes === d0, 'an id of the wrong shape: 400, nothing read or deleted');
    const g = await s.getPass('fra', bob, 'bobgame', '10.0.0.1');
    const w0 = s.W.count.deletes;
    const end = await s.call('fra', 'DELETE', '/api/v1/agent/passes/' + g.id, { headers: bob.headers });
    check(end.status === 200 && s.W.count.deletes === w0 + 1, 'CONTROL: a pass that is there is ended with one delete');
    const after = await s.pub('fra', g.bearer, s.cart('bobgame', 1));
    check(after.status === 401, 'CONTROL: the ended pass no longer publishes (' + after.status + ')');
  }

  console.log('-- listing passes: limited, and a list that cannot be read is not "no passes"');
  {
    const s = await site();
    const u = await s.login('fra', 'lister');
    const g = await s.getPass('fra', u, 'lgame', '10.0.0.1');
    const first = await s.call('fra', 'GET', '/api/v1/agent/passes', { headers: u.headers });
    check(first.status === 200 && first.json.passes.length === 1 && first.json.passes[0].id === g.id, 'CONTROL: the first look shows the open pass');
    const l0 = s.W.count.lists;
    let held = 0;
    for (let i = 0; i < 100; i++) if ((await s.call('fra', 'GET', '/api/v1/agent/passes', { headers: u.headers })).status === 429) held++;
    check(s.W.count.lists - l0 <= 20 && held >= 79, '100 looks in a row: at most 20 KV lists and the rest held back (' + (s.W.count.lists - l0) + ' lists, ' + held + ' held back)');
    const v = await s.login('fra', 'lister2');
    const g2 = await s.getPass('fra', v, 'lgame2', '10.0.0.2');
    s.W.before = async (what) => { if (what === 'list') throw new Error('KV list() limit exceeded for the day.'); };
    const bad = await s.call('fra', 'GET', '/api/v1/agent/passes', { headers: v.headers });
    check(bad.status >= 500 && !(bad.json.passes && bad.json.passes.length === 0), 'the list cannot be read: the answer is an error, not an empty list that says "no pass open" (' + bad.status + ')');
    const before = s.W.keys('agentok:').length;
    const secret = 'c'.repeat(64);
    const st = await s.start('fra', 'lgame3', secret, '10.0.0.3');
    const no = await s.decide('fra', v, st.json.user_code, true);
    check(no.status >= 500 && s.W.keys('agentok:').length === before, 'no new pass is made while the passes cannot be counted (' + no.status + ')');
    s.W.before = null;
    const yes = await s.decide('fra', v, st.json.user_code, true);
    check(yes.status === 200 && g2.id, 'CONTROL: once the store can be read the same yes makes the pass');
  }

  console.log('-- a flood of made-up codes and passes does not wash out the site\'s limits');
  {
    const s = await site({ EMBER_NEW_AUTHOR_CARTS: '20' });
    const u = await s.login('fra', 'mallory');
    let n = 0, st;
    for (let i = 0; i < 60; i++) { M.pass(61000); st = await s.call('fra', 'POST', '/api/v1/carts', { headers: u.headers, body: s.cart('mygame', 100 + i) }); if (st.status !== 200 && st.status !== 201) break; n++; }
    const again = await s.call('fra', 'POST', '/api/v1/carts', { headers: u.headers, body: s.cart('mygame', 900) });
    check(n >= 10 && st.status === 429 && again.status === 429, 'CONTROL: the account is held at its publishes of the day (' + n + ' made, then ' + again.status + ')');
    // the starts of one address
    for (let i = 0; i < 5; i++) await s.start('fra', 'g' + i, 'b'.repeat(64), '198.51.100.7');
    const sixth = await s.start('fra', 'gx', 'b'.repeat(64), '198.51.100.7');
    check(sixth.status === 429, 'CONTROL: the sixth start of one address is held back');
    const w0 = s.W.count.writes, d0 = s.W.count.deletes, l0 = s.W.count.lists;
    for (let i = 0; i < 5200; i++) await s.poll('fra', codeOf(i), 'a'.repeat(64), '10.9.' + ((i >> 8) & 255) + '.' + (i & 255));
    for (let i = 0; i < 5200; i++) await s.pub('fra', 'epa1.' + '0'.repeat(16) + '.' + hex16(i) + '.' + 'a'.repeat(64), {}, '10.8.' + ((i >> 8) & 255) + '.' + (i & 255));
    check(s.W.count.writes === w0 && s.W.count.deletes === d0 && s.W.count.lists === l0, '10,400 made-up polls and publishes cost no write, delete or list');
    const after = await s.call('fra', 'POST', '/api/v1/carts', { headers: u.headers, body: s.cart('mygame', 901) });
    check(after.status === 429, 'after the flood the account is still held at its publishes of the day (' + after.status + ')');
    const seventh = await s.start('fra', 'gx', 'b'.repeat(64), '198.51.100.7');
    check(seventh.status === 429, 'after the flood the address is still held at its starts (' + seventh.status + ')');
    // one address asking over and over
    let held = 0;
    for (let i = 0; i < 300; i++) if ((await s.poll('fra', codeOf(i + 77), 'a'.repeat(64), '203.0.113.9')).status === 429) held++;
    check(held >= 150, 'one address asking 300 times is held back after its first 120 of a minute (' + held + ' held back)');
    const one = await s.poll('fra', codeOf(5), 'a'.repeat(64), '203.0.113.200');
    check(one.status === 400, 'CONTROL: another address is answered as before (unknown code: 400)');
  }

  console.log('-- who only sees the code cannot keep the agent from its answer');
  {
    const s = await site();
    const u = await s.login('fra', 'owner');
    const secret = 'e'.repeat(64);
    const a = await s.start('fra', 'mygame', secret, '10.0.0.1');
    await s.decide('fra', u, a.json.user_code, true);
    let got = 0, slow = 0;
    for (let t = 0; t < 60; t++) {
      await s.poll('fra', a.json.user_code, 'f'.repeat(64), '192.0.2.66'); M.pass(1500);
      const r = await s.poll('fra', a.json.user_code, secret, '10.0.0.1');
      if (r.json.status === 'approved') got++; else slow++;
      M.pass(1500);
    }
    check(got === 60 && slow === 0, 'the real agent is told yes every time while somebody else polls the code (' + got + ' of 60; slow_down ' + slow + ')');
    M.pass(3000);
    const q = await s.poll('fra', a.json.user_code, secret, '10.0.0.1');
    const q2 = await s.poll('fra', a.json.user_code, secret, '10.0.0.1');
    check(q.json.status === 'approved' && q2.json.status === 'slow_down', 'CONTROL: two polls of the real agent within two seconds: the second is asked to slow down');
  }

  console.log('-- the codes of agents are not turned off by what players write, and one address cannot turn them off');
  {
    const s = await site({ EMBER_LB_RATE_IP_MAX: '0', EMBER_LB_RATE_TAG_MAX: '0', EMBER_LB_DAY_IP_MAX: '0' });
    const u = await s.login('fra', 'owner');
    await s.call('fra', 'POST', '/api/v1/carts', { headers: u.headers, body: s.cart('boardgame', 1) });
    M.morning();
    let n = 0;
    for (let i = 0; i < 100 && n < 45; i++) { const r = await s.call('fra', 'POST', '/api/v1/leaderboards/boardgame', { ip: '10.3.' + i + '.1', body: { tag: 'Q' + String(i).padStart(3, '0'), score: 1000 + i, board: 'main' } }); if (r.status === 200) n++; }
    const c = await s.start('fra', 'mygame', 'a'.repeat(64), '10.4.0.1');
    check(n >= 40 && c.status === 200, 'a day on which ' + n + ' new bests were set: a login still gets its code (' + c.status + ' ' + (c.json.error || '') + ')');
    const sc = await s.call('fra', 'POST', '/api/v1/leaderboards/boardgame', { ip: '10.5.0.1', body: { tag: 'ZZZ', score: 99999, board: 'main' } });
    check(sc.status === 200, 'CONTROL: the scores themselves still go in (' + sc.status + ')');
  }
  {
    const s = await site();
    M.morning();
    let made = 0, stopped = 0;
    for (let w = 0; w < 40; w++) { for (let i = 0; i < 5; i++) { const r = await s.start('fra', 'x', 'c'.repeat(64), '192.0.2.5'); if (r.status === 200) made++; else if (r.status === 503) stopped++; } M.pass(10 * 60000 + 1000); }
    const v = await s.start('fra', 'honest', 'd'.repeat(64), '192.0.2.200');
    check(made <= 12 && stopped === 0 && v.status === 200, 'one address in a whole day: at most 12 codes (' + made + '), no stop of the site (' + stopped + '), and an honest person gets theirs (' + v.status + ')');
  }
  {
    const s = await site();
    M.morning();
    const u = await s.login('fra', 'owner');
    let ok = 0, last = null;
    for (let i = 0; i < 100; i++) { const r = await s.start('fra', 'g' + (i % 9), 'c'.repeat(64), '10.20.' + i + '.1'); if (r.status === 200) ok++; else { last = r; break; } if (i % 5 === 4) M.pass(10 * 60000 + 1000); }
    check(ok === 90 && last && last.status === 503, 'all agents together: 90 codes a day, then "paused for today" (' + ok + ', ' + (last && last.status) + ')');
    const p = await s.call('fra', 'POST', '/api/v1/carts', { headers: u.headers, body: s.cart('afterwards', 1) });
    check(p.status === 200 || p.status === 201, 'CONTROL: publishing by the person\'s own session still works when the codes are paused (' + p.status + ')');
  }

  console.log('-- the page that says yes shows what will happen');
  {
    const s = await site({ EMBER_APPROVAL_QUEUE: '1' });
    const u = await s.login('fra', 'owner'), m = await s.login('fra', 'stranger'), adm = await s.login('fra', 'boss', 'admin@ember.dev');
    const p = await s.call('fra', 'POST', '/api/v1/carts', { headers: u.headers, body: s.cart('waiting', 1) });
    check(p.status < 300, 'the owner publishes and the game waits for review (' + p.status + ')');
    const a = await s.start('fra', 'waiting', 'a'.repeat(64), '10.0.0.1');
    const l = await s.lookup('fra', u, a.json.user_code);
    check(l.json.slug_state === 'yours', 'a name that waits for review is "yours" for its owner: the REPLACE warning hangs on it (' + l.json.slug_state + ')');
    const l2 = await s.lookup('fra', m, a.json.user_code);
    check(l2.json.slug_state === 'others', 'and "others" for a stranger (' + l2.json.slug_state + ')');
    const g = await s.getPass('fra', m, 'waiting', '10.0.0.2');
    check(!!g.err && g.err.status === 409, 'the stranger\'s yes makes no pass for a name that is taken (' + (g.err ? g.err.status : 'pass made') + ')');
    const ap = await s.call('fra', 'PATCH', '/api/v1/admin/carts/waiting', { headers: adm.headers, body: { status: 'active' } });
    const l3 = await s.lookup('fra', u, a.json.user_code);
    check(ap.status === 200 && l3.json.slug_state === 'yours', 'CONTROL: the same when the game is active (' + l3.json.slug_state + ')');
    const a2 = await s.start('fra', 'brandnew', 'b'.repeat(64), '10.0.0.3');
    const l4 = await s.lookup('fra', u, a2.json.user_code);
    check(l4.json.slug_state === 'free', 'CONTROL: a name nobody has is "free" (' + l4.json.slug_state + ')');
    check(l4.json.handle === 'owner', 'the page is told who is signed in: the name the game will appear under (' + l4.json.handle + ')');
    const secret = 'd'.repeat(64);
    const a3 = await s.start('fra', 'brandnew', secret, '10.0.0.4');
    const d3 = await s.decide('fra', u, a3.json.user_code, true);
    const p3 = await s.poll('fra', a3.json.user_code, secret, '10.0.0.4');
    check(d3.json.handle === 'owner' && p3.json.status === 'approved' && p3.json.handle === 'owner', 'the yes and the agent\'s answer both carry the handle, so that the kit can say for whom it publishes');
  }

  console.log('-- a code is asked for by a program, not by a web page');
  {
    const s = await site();
    const w0 = s.W.count.writes;
    const web = await s.start('fra', 'evilgame', 'a'.repeat(64), '10.0.0.1', { origin: 'https://evil.test', 'content-type': 'text/plain' });
    check(web.status === 403 && s.W.count.writes === w0, 'a start that comes from another web site (it has an Origin) is refused and writes nothing (' + web.status + ')');
    const prog = await s.start('fra', 'evilgame', 'a'.repeat(64), '10.0.0.1');
    check(prog.status === 200 && !!prog.json.user_code, 'CONTROL: the same start without an Origin (a program) works');
    const w1 = await s.poll('fra', prog.json.user_code, 'a'.repeat(64), '10.0.0.1', { origin: 'https://evil.test' });
    check(w1.status === 403, 'a poll from another web site is refused too (' + w1.status + ')');
  }

  console.log('-- second look: one home cannot lock everybody, copies of the program tell each other, the two numbers are settings');
  {
    const s = await site();
    M.morning();
    const lockedWindows = [];
    for (let w = 0; w < 6; w++) {
      // one home (an IPv6 /56) asks over and over in a window of ten minutes: 13 networks, 5 asks each
      for (let n = 0; n < 13; n++) for (let i = 0; i < 5; i++) await s.start('fra', 'x', 'c'.repeat(64), '2001:db8:1:' + (0x100 + n).toString(16) + '::' + (i + 1));
      const honest = await s.start('fra', 'honest', 'd'.repeat(64), '192.0.2.' + (50 + w));
      lockedWindows.push(honest.status);
      M.pass(10 * 60000 + 1000);
    }
    check(lockedWindows.every((c) => c === 200), 'one IPv6 home that asks all day does not take the count for everybody: an honest person gets a code in every window (' + lockedWindows.join(',') + ')');
  }
  {
    const s = await site({}, [], { daily: 1000 });
    M.morning();
    let made = 0;
    for (let c = 0; c < 12; c++) {
      for (let i = 0; i < 95; i++) {
        const r = await s.start('copy' + c, 'g' + (i % 9), 'c'.repeat(64), '10.' + c + '.' + i + '.1');
        if (r.status === 200) made++;
        if (i % 50 === 49) M.pass(10 * 60000 + 1000);
      }
      M.pass(10 * 60000 + 1000);
    }
    let person = null, err = '';
    try { person = await s.login('latecopy', 'latecomer'); } catch (e) { err = String(e && e.message || e).slice(0, 80); }
    check(made <= 700 && s.W.count.writes <= 800, 'twelve copies of the program together do not give out the day\'s writes: ' + made + ' codes, ' + s.W.count.writes + ' writes of 1,000');
    check(!!person && person.headers.cookie && !err, 'and a person can still sign in afterwards (' + (err || 'signed in') + ')');
  }
  {
    const s = await site({ EMBER_AGENT_CODES_PER_DAY: '5', EMBER_AGENT_CODES_PER_HOME: '2' });
    M.morning();
    const a = [];
    for (let i = 0; i < 3; i++) a.push((await s.start('fra', 'x', 'c'.repeat(64), '192.0.2.5')).status);
    check(a.join() === '200,200,429', 'EMBER_AGENT_CODES_PER_HOME is a setting (2 for one home: ' + a.join() + ')');
    let made = 2;
    const b = [];
    for (let i = 0; i < 6; i++) b.push((await s.start('fra', 'x', 'c'.repeat(64), '192.0.3.' + i)).status);
    check(b.join() === '200,200,200,503,503,503', 'EMBER_AGENT_CODES_PER_DAY is a setting (5 in all, 2 made already: ' + b.join() + ')');
  }
  {
    const s = await site({}, [{ slug: 'shipped_game', official: true, version_code: 5, kind: 'game', title: 'S', version: '1.0.0' }]);
    const u = await s.login('fra', 'owner');
    const got = [];
    for (const k of ['mosskeep', 'cairnlight', 'shipped_game', 'brandnew']) {
      const a = await s.start('fra', k, 'a'.repeat(64), '10.7.' + got.length + '.1');
      got.push(k + '=' + (await s.lookup('fra', u, a.json.user_code)).json.slug_state);
    }
    check(got.join() === 'mosskeep=others,cairnlight=others,shipped_game=others,brandnew=free', 'names kept for the site and shipped games are not shown as free (' + got.join() + ')');
  }

  console.log('-- third look: a switch for a bad day, and an owner who took their own game off');
  {
    const res = [];
    for (const v of ['0', '', 'abc', '-3']) {
      const s = await site({ EMBER_AGENT_CODES_PER_DAY: v });
      M.morning();
      const r = await s.start('fra', 'x', 'c'.repeat(64), '192.0.2.5');
      res.push(v + '=' + r.status);
      if (v === '0') check(r.status === 503 && /switched off/.test(r.json.error || '') && /publish by hand/.test(r.json.error || ''), 'EMBER_AGENT_CODES_PER_DAY=0 switches agent logins off with a friendly sentence (' + (r.json.error || '').slice(0, 70) + ')');
    }
    check(res.slice(1).join() === '=200,abc=200,-3=200', 'CONTROL: empty, text and negative keep the defaults (' + res.join(' ') + ')');
  }
  {
    const s = await site();
    const u = await s.login('fra', 'owner'), m = await s.login('fra', 'stranger');
    const p = await s.call('fra', 'POST', '/api/v1/carts', { headers: u.headers, body: s.cart('gone', 1) });
    const d = await s.call('fra', 'DELETE', '/api/v1/my-carts/gone', { headers: u.headers });
    check(p.status < 300 && d.status === 200, 'the owner publishes a game and takes it off (' + p.status + ', ' + d.status + ')');
    const a = await s.start('fra', 'gone', 'a'.repeat(64), '10.0.0.1');
    const lo = await s.lookup('fra', u, a.json.user_code), ls = await s.lookup('fra', m, a.json.user_code);
    check(lo.json.slug_state === 'free' && ls.json.slug_state === 'others', 'the name is free for the owner and taken for a stranger (' + lo.json.slug_state + ', ' + ls.json.slug_state + ')');
    const g = await s.getPass('fra', u, 'gone', '10.0.0.2');
    check(!g.err, 'the owner\'s yes makes a pass for the game they took off (' + (g.err ? g.err.status : 'pass made') + ')');
    const q = g.err ? { status: 0 } : await s.pub('fra', g.bearer, s.cart('gone', 5));
    check(q.status === 200 || q.status === 201, 'and it publishes through the agent (' + q.status + ')');
    const gs = await s.getPass('fra', m, 'gone', '10.0.0.3');
    check(!!gs.err && gs.err.status === 409, 'CONTROL: a stranger\'s yes for that name is refused (' + (gs.err ? gs.err.status : 'pass made') + ')');
  }

  console.log(checks + ' checks' + (failures ? ', ' + failures + ' FAILED' : ''));
  console.log('agent_login_repairs_test: ' + (failures ? 'FAIL (' + failures + ')' : 'PASS'));
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.log('SCRIPT ERROR', e && e.stack); process.exit(2); });
