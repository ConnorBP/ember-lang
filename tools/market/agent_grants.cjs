// tools/market/agent_grants.cjs - "let my coding agent publish one game": a short code the agent shows the person, the person's yes on the
// site, and a pass that can do that and nothing else. Shared by the Pages Functions (functions/api/v1/, which import this file) and the local
// server (tools/market/server.cjs), so that the two cannot differ. No HTTP and no storage of its own: what it needs comes in as `io`
// { get(key), put(key, obj, ttlSec), del(key), list(prefix), now(), limit(key, max, windowMs), mayWrite(n) }. Pure 7-bit ASCII.
//
// The flow:  start (the agent, no account)  ->  the person signs in, looks up the code, says yes or no  ->  poll (the agent)  ->  bearer pass.
// The pass is made by the agent: it makes the secret and sends only its hash; the site never holds the secret, so no copy of it can leak
// from the store. The pass is "epa1.<user hash>.<id>.<secret>" and is good for ONE slug, for an hour, for publishing that game only.
'use strict';

const TOKEN_TTL_SEC = 3600;          // a pass lives an hour from the person's yes
const CODE_TTL_SEC = 600;            // a code may be answered for ten minutes
const POLL_INTERVAL_SEC = 3;
const MAX_PASSES_PER_USER = 5;       // live passes of one account
const PASS_USES_PER_HOUR = 12;       // publishes with one pass
const DAY_MS = 86400000;
const START_PER_DAY = 90;            // codes of all agents together (EMBER_AGENT_CODES_PER_DAY)
const START_PER_HOME_DAY = 12;       // codes from one home (EMBER_AGENT_CODES_PER_HOME)
const ALPHABET = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789';   // no 0 O 1 I: a code is read out and typed
const BAD_ANSWER = { ok: false, status: 400, error: 'unknown or expired code' };

function hex(bytes) { let s = ''; for (let i = 0; i < bytes.length; i++) s += (bytes[i] < 16 ? '0' : '') + bytes[i].toString(16); return s; }
async function sha256Hex(text) { return hex(new Uint8Array(await crypto.subtle.digest('SHA-256', new TextEncoder().encode(String(text))))); }
function randomId(bytes) { const b = new Uint8Array(bytes); crypto.getRandomValues(b); return hex(b); }
function constantTimeEqual(a, b) {
  if (typeof a !== 'string' || typeof b !== 'string' || a.length !== b.length) return false;
  let d = 0;
  for (let i = 0; i < a.length; i++) d |= a.charCodeAt(i) ^ b.charCodeAt(i);
  return d === 0;
}
function newUserCode() {
  const b = new Uint8Array(8);
  crypto.getRandomValues(b);
  let s = '';
  for (let i = 0; i < 8; i++) s += ALPHABET[b[i] % 32];        // 256 is a multiple of 32: no bias
  return s.slice(0, 4) + '-' + s.slice(4);
}
// what a person types: any case, with or without the dash or spaces; null when it cannot be a code
function normalizeCode(raw) {
  if (typeof raw !== 'string' || raw.length > 20) return null;
  const s = raw.toUpperCase().replace(/[\s-]+/g, '');
  if (s.length !== 8) return null;
  for (let i = 0; i < 8; i++) if (ALPHABET.indexOf(s[i]) < 0) return null;
  return s.slice(0, 4) + '-' + s.slice(4);
}
function validSlug(slug) {
  return typeof slug === 'string' && /^[a-z][a-z0-9_-]{0,31}$/.test(slug) && slug !== 'launcher' && slug !== 'bootloader' && slug !== 'prototype';
}
// The limits of the agent routes, in memory, each kind in a table of its own ("agentstart:...", "agentpoll:..." and so on): what other traffic of the site
// counts, and what one kind of request makes up as its key, can never push the count of another kind out. One table holds at most 5,000 keys, the oldest go.
function makeLimiter(maxKeys) {
  const tables = new Map();
  const cap = maxKeys || 5000;
  return (key, max, windowMs) => {
    const kind = String(key).split(':')[0];
    let t = tables.get(kind);
    if (!t) { t = new Map(); tables.set(kind, t); }
    const now = Date.now();
    const recent = (t.get(key) || []).filter((x) => now - x < windowMs);
    if (recent.length >= max) { if (recent.length) t.set(key, recent); else t.delete(key); return false; }
    recent.push(now);
    t.delete(key);
    t.set(key, recent);
    while (t.size > cap) t.delete(t.keys().next().value);
    return true;
  };
}
const devKey = (code) => 'agentdev:' + code;
async function userHash(userId) { return (await sha256Hex('agent-user:' + String(userId))).slice(0, 16); }
const passKey = (uh, id) => 'agentok:' + uh + ':' + id;

// The agent asks for a code. The only step without an account, so it is the one that is held back: a few a minute from one sender, and a
// share of the day's writes of the whole site (a flood of these must not use up what real publishing needs).
async function start(io, { slug, secretHash, sender, home }) {
  if (!validSlug(slug)) return { ok: false, status: 400, error: 'invalid slug: lower case letters, digits, - and _, starting with a letter' };
  if (typeof secretHash !== 'string' || !/^[0-9a-f]{64}$/.test(secretHash)) return { ok: false, status: 400, error: 'invalid secret_hash (sha256 of the secret, hex)' };
  if (!io.limit('agentstartfrom:' + String(sender || 'unknown'), 5, 10 * 60 * 1000)) return { ok: false, status: 429, error: 'too many requests: try again in a few minutes' };
  // one home a few a day, and all agents together a number of their own a day (not a share of what the site's scores write: a day on which players set bests
  // must not turn the logins off); the day's hard limit of writes of the whole site still stands in mayWrite
  const cfg = io.config || {};
  if (cfg.perDay === 0) return { ok: false, status: 503, error: 'agent logins are switched off for now: the owner of this site did that on purpose. Try again another day, and publish by hand in the meantime.' };
  if (!io.limit('agentstarthome:' + String(home || sender || 'unknown'), cfg.perHome > 0 ? cfg.perHome : START_PER_HOME_DAY, DAY_MS)) return { ok: false, status: 429, error: 'too many codes from here today: try again tomorrow' };
  if (!io.limit('agentstartday', Number.isInteger(cfg.perDay) && cfg.perDay > 0 ? cfg.perDay : START_PER_DAY, DAY_MS)) return { ok: false, status: 503, error: 'agent logins are paused for today: try again tomorrow' };
  // the count for everybody comes LAST: a home or a sender that is already over its own count must not use it up (one home could lock all others)
  if (!io.limit('agentstartall', 60, 10 * 60 * 1000)) return { ok: false, status: 429, error: 'too many requests: try again in a few minutes' };
  if (!(await io.mayWrite(1))) return { ok: false, status: 503, error: 'agent logins are paused for today: try again tomorrow' };
  const now = io.now();
  for (let tries = 0; tries < 4; tries++) {
    const code = newUserCode();
    if (await io.get(devKey(code))) continue;
    await io.put(devKey(code), { slug, secret_hash: secretHash, status: 'pending', created: now, exp: now + CODE_TTL_SEC * 1000 }, CODE_TTL_SEC + 60);
    if (io.wrote) await io.wrote();    // the other running copies of the program are told what was written (each copy counts the day's writes from zero)
    return { ok: true, status: 200, body: { user_code: code, expires_in: CODE_TTL_SEC, interval: POLL_INTERVAL_SEC, minutes: TOKEN_TTL_SEC / 60, slug } };
  }
  return { ok: false, status: 503, error: 'try again' };
}

// The person looks up a code (signed in): what it asks for. Everything it carries came from the agent, so the page shows it as text only.
async function lookup(io, { code, userId, handle }) {
  const c = normalizeCode(code);
  if (!c || !io.limit('agentlook:' + String(userId), 20, 10 * 60 * 1000)) return c ? { ok: false, status: 429, error: 'too many tries: wait a few minutes' } : BAD_ANSWER;
  const rec = await io.get(devKey(c));
  if (!rec || rec.exp <= io.now()) return BAD_ANSWER;
  const slugState = io.slugState ? await io.slugState(rec.slug, userId) : 'free';   // free | yours | others
  return { ok: true, status: 200, body: { user_code: c, slug: rec.slug, slug_state: slugState, handle: handle || '', minutes: TOKEN_TTL_SEC / 60, state: rec.status, asked_seconds_ago: Math.max(0, Math.round((io.now() - rec.created) / 1000)) } };
}

// The person says yes or no. The pass is made here (a record that holds only the hash of the secret) and belongs to this account.
async function decide(io, { code, userId, handle, approve }) {
  const c = normalizeCode(code);
  if (!c) return BAD_ANSWER;
  if (!io.limit('agentdecide:' + String(userId), 10, 10 * 60 * 1000)) return { ok: false, status: 429, error: 'too many tries: wait a few minutes' };
  const rec = await io.get(devKey(c));
  if (!rec || rec.exp <= io.now() || rec.status !== 'pending') return BAD_ANSWER;
  if (!approve) {
    await io.put(devKey(c), Object.assign({}, rec, { status: 'denied' }), 120);
    return { ok: true, status: 200, body: { state: 'denied' } };
  }
  if (io.slugState && (await io.slugState(rec.slug, userId)) === 'others') return { ok: false, status: 409, error: 'the game name "' + rec.slug + '" belongs to somebody else: a pass for it would do nothing, so none is made' };
  const uh = await userHash(userId);
  let live;
  try { live = (await io.list('agentok:' + uh + ':')).filter((p) => p && p.exp > io.now()); } catch (e) { return { ok: false, status: 503, error: 'your passes cannot be looked at just now, so none is made: try again in a few minutes' }; }
  if (live.length >= MAX_PASSES_PER_USER) return { ok: false, status: 409, error: 'you already have ' + MAX_PASSES_PER_USER + ' agent passes: end one first' };
  const now = io.now(), id = randomId(8);
  const pass = { id, user_id: userId, slug: rec.slug, secret_hash: rec.secret_hash, created: now, exp: now + TOKEN_TTL_SEC * 1000 };
  await io.put(passKey(uh, id), pass, TOKEN_TTL_SEC + 120);
  await io.put(devKey(c), Object.assign({}, rec, { status: 'approved', pass_id: id, user_hash: uh, pass_exp: pass.exp, handle: String(handle || '').slice(0, 64) }), 300);
  return { ok: true, status: 200, body: { state: 'approved', slug: rec.slug, minutes: TOKEN_TTL_SEC / 60, handle: String(handle || '') } };
}

// The agent asks whether the person has answered. It proves itself with the secret (which only it has); the answer for a wrong secret is
// the same as for a code that does not exist.
async function poll(io, { deviceCode, sender }) {
  const dc = String(deviceCode || '');
  const dot = dc.indexOf('.');
  const c = normalizeCode(dot > 0 ? dc.slice(0, dot) : '');
  const secret = dot > 0 ? dc.slice(dot + 1) : '';
  if (!c || !/^[0-9a-f]{32,128}$/.test(secret)) return BAD_ANSWER;
  // First who asks (an address), then what is asked: a made-up code or secret is counted under the address only. The wait between two polls of one
  // code is counted once the secret was right, so that somebody who only saw the code cannot keep the real agent from its answer.
  if (!io.limit('agentpollfrom:' + String(sender || 'unknown'), 120, 60 * 1000)) return { ok: false, status: 429, error: 'too many requests: slow down' };
  const rec = await io.get(devKey(c));
  if (!rec || rec.exp <= io.now() || !constantTimeEqual(await sha256Hex(secret), rec.secret_hash)) return BAD_ANSWER;
  if (!io.limit('agentpoll:' + c, 1, 2000)) return { ok: true, status: 200, body: { status: 'slow_down', interval: POLL_INTERVAL_SEC } };
  if (rec.status === 'pending') return { ok: true, status: 200, body: { status: 'pending', interval: POLL_INTERVAL_SEC } };
  if (rec.status === 'denied') return { ok: true, status: 200, body: { status: 'denied' } };
  return { ok: true, status: 200, body: { status: 'approved', pass_id: rec.pass_id, user_hash: rec.user_hash, slug: rec.slug, expires_at: rec.pass_exp, handle: rec.handle || '' } };
}

// "epa1.<user hash>.<id>.<secret>" -> what it names, or null
function parsePass(bearer) {
  const m = /^epa1\.([0-9a-f]{16})\.([0-9a-f]{16})\.([0-9a-f]{32,128})$/.exec(String(bearer || ''));
  return m ? { uh: m[1], id: m[2], secret: m[3] } : null;
}

// A pass used to publish: the record it belongs to, or why not. The host then reads the account (banned? sessions ended?) and restricts
// the publish to pass.slug.
async function verify(io, bearer, sender) {
  const p = parsePass(bearer);
  if (!p) return { ok: false, status: 401, error: 'invalid agent pass' };
  if (!io.limit('agentverifyfrom:' + String(sender || 'unknown'), 120, 60 * 1000)) return { ok: false, status: 429, error: 'too many requests: slow down' };
  const rec = await io.get(passKey(p.uh, p.id));
  if (!rec || rec.exp <= io.now() || !constantTimeEqual(await sha256Hex(p.secret), rec.secret_hash)) return { ok: false, status: 401, error: 'invalid, ended or expired agent pass' };
  // counted only for a pass that is right: a made-up pass costs nothing but the look
  if (!io.limit('agentuse:' + p.id, PASS_USES_PER_HOUR, 3600 * 1000)) return { ok: false, status: 429, error: 'this pass has published enough for one hour' };
  return { ok: true, pass: rec };
}

// The person's own open passes. A list costs the site one of its day's lists, so it is limited per account; when the store cannot be read it says so
// (an empty answer would look like "no pass open" while one still publishes).
async function list(io, { userId }) {
  if (!io.limit('agentlist:' + String(userId), 20, 10 * 60 * 1000) || !io.limit('agentlistday:' + String(userId), 60, DAY_MS)) return { ok: false, status: 429, error: 'too many tries: wait a few minutes' };
  let found;
  try { found = await io.list('agentok:' + (await userHash(userId)) + ':'); } catch (e) { return { ok: false, status: 503, error: 'the passes cannot be read just now: try again in a few minutes' }; }
  return { ok: true, status: 200, body: { passes: found.filter((p) => p && p.exp > io.now()).map((p) => ({ id: p.id, slug: p.slug, created: p.created, expires: p.exp })) } };
}
// Ending a pass: a made-up id costs nothing (its shape is checked first, then the account's limit, then a read), and only a pass that is there is deleted.
async function revoke(io, { userId, id }) {
  if (!/^[0-9a-f]{16}$/.test(String(id || ''))) return { ok: false, status: 400, error: 'invalid pass id' };
  if (!io.limit('agentend:' + String(userId), 20, 10 * 60 * 1000)) return { ok: false, status: 429, error: 'too many tries: wait a few minutes' };
  const key = passKey(await userHash(userId), id);
  if (!(await io.get(key))) return { ok: false, status: 404, error: 'no such pass' };
  await io.del(key);
  return { ok: true, status: 200, body: { ended: id } };
}

module.exports = { TOKEN_TTL_SEC, CODE_TTL_SEC, POLL_INTERVAL_SEC, MAX_PASSES_PER_USER, ALPHABET, normalizeCode, newUserCode, validSlug, parsePass, sha256Hex, start, lookup, decide, poll, verify, list, revoke, makeLimiter, userHash, constantTimeEqual };
