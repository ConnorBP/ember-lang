#!/usr/bin/env node
// trial_person.mjs PORT CODE [yes|no] [HANDLE]: plays the PERSON in a trial of `node ember-kit.mjs login` against trial_site.mjs: signs in with the dev sign-in
// of the local Market server, looks the code up, prints what the agent asked for, and answers (default yes). Only for trials on 127.0.0.1.
const [port, code, answer = 'yes', handle = 'trial_person'] = process.argv.slice(2);
if (!/^\d+$/.test(port || '') || !code) { console.error('usage: trial_person.mjs PORT CODE [yes|no] [HANDLE]'); process.exit(2); }
const base = 'http://127.0.0.1:' + port;
const jar = {};
const take = (h) => { for (const c of (h.getSetCookie ? h.getSetCookie() : [])) { const [kv] = c.split(';'); const i = kv.indexOf('='); if (kv.slice(i + 1)) jar[kv.slice(0, i)] = kv.slice(i + 1); } };
const cookie = () => Object.entries(jar).map(([k, v]) => k + '=' + v).join('; ');
const go = async (method, p, body, extra) => {
  const r = await fetch(base + p, { method, redirect: 'manual', headers: Object.assign({ cookie: cookie() }, body ? { 'content-type': 'application/json' } : {}, extra || {}), body: body ? JSON.stringify(body) : undefined });
  take(r.headers);
  return { r, j: await r.json().catch(() => ({})) };
};
const l = await go('GET', '/api/v1/auth/login?provider=dev&handle=' + encodeURIComponent(handle) + '&return_to=%2Fagent%2Flogin');
const loc = new URL(l.r.headers.get('location'), base);
await go('GET', loc.pathname + loc.search);
const me = (await go('GET', '/api/v1/auth/me')).j;
if (!me.authenticated) { console.error('sign-in failed'); process.exit(1); }
const csrf = { 'x-csrf-token': me.csrf_token };
const look = (await go('POST', '/api/v1/agent/device/lookup', { user_code: code }, csrf)).j;
if (!look.ok) { console.log('lookup: ' + look.error); process.exit(1); }
console.log('the agent asks to publish and update ONE game: ' + look.slug + ' (' + look.slug_state + '), for ' + look.minutes + ' minutes');
const d = (await go('POST', '/api/v1/agent/device/decide', { user_code: code, approve: answer === 'yes' }, csrf)).j;
console.log(d.ok ? 'answered: ' + answer : 'decide: ' + d.error);
process.exit(d.ok ? 0 : 1);
