// tools/market/auth_admin.cjs - Secure SSO (OAuth2/OIDC + PKCE), HMAC-SHA256 sessions,
// double-submit CSRF, telemetry/stats, audit log, and Admin state for Node market server.
// Pure 7-bit ASCII. Zero external dependencies.
'use strict';

const crypto = require('crypto');
const fs = require('fs');
const path = require('path');
const { originMayPost } = require('./rules.cjs');

const SESSION_TTL_SEC = 7 * 24 * 3600; // 7 days
const OAUTH_STATE_TTL_SEC = 600;       // 10 minutes
const MAX_AUDIT_ENTRIES = 100;
const SESSION_COOKIE = 'ember_session';
const CSRF_COOKIE = 'ember_csrf';
const OAUTH_COOKIE = 'ember_oauth_state';

function b64urlEncode(buf) {
  return Buffer.from(buf).toString('base64')
    .replace(/\+/g, '-')
    .replace(/\//g, '_')
    .replace(/=+$/g, '');
}

function randomToken(bytes) {
  return b64urlEncode(crypto.randomBytes(bytes || 32));
}

function sha256B64url(str) {
  return b64urlEncode(crypto.createHash('sha256').update(String(str), 'utf8').digest());
}

function hmacB64url(secret, msg) {
  return b64urlEncode(crypto.createHmac('sha256', secret).update(String(msg), 'utf8').digest());
}

function constantTimeEqual(a, b) {
  if (typeof a !== 'string' || typeof b !== 'string') return false;
  const ha = crypto.createHash('sha256').update(a, 'utf8').digest();
  const hb = crypto.createHash('sha256').update(b, 'utf8').digest();
  return a.length === b.length && crypto.timingSafeEqual(ha, hb);
}

function validateReturnTo(raw) {
  if (raw === undefined || raw === null || raw === '') return { ok: true, path: '/' };
  if (typeof raw !== 'string' || raw.length > 256) return { ok: false, error: 'invalid return_to' };
  if (raw[0] !== '/' || raw[1] === '/' || raw[1] === '\\') {
    return { ok: false, error: 'return_to must be a safe relative path' };
  }
  if (raw.includes('\\') || raw.includes('..') || raw.includes('\0') || raw.includes('\r') || raw.includes('\n')) {
    return { ok: false, error: 'return_to contains forbidden characters' };
  }
  for (let i = 0; i < raw.length; i++) {
    const c = raw.charCodeAt(i);
    if (c < 0x20 || c >= 0x7f) return { ok: false, error: 'return_to must be printable ASCII' };
  }
  const qIdx = raw.indexOf('?');
  const hIdx = raw.indexOf('#');
  const cut = Math.min(qIdx >= 0 ? qIdx : raw.length, hIdx >= 0 ? hIdx : raw.length);
  if (raw.slice(0, cut).includes('://')) {
    return { ok: false, error: 'return_to must not contain a URL scheme' };
  }
  try {
    const u = new URL(raw, 'https://ember.local');
    if (u.origin !== 'https://ember.local' || !u.pathname.startsWith('/') || u.pathname.startsWith('//')) {
      return { ok: false, error: 'invalid return_to URL' };
    }
    return { ok: true, path: u.pathname + u.search + u.hash };
  } catch (e) {
    return { ok: false, error: 'malformed return_to' };
  }
}

function parseCookies(cookieHeader) {
  const out = {};
  if (typeof cookieHeader !== 'string' || !cookieHeader) return out;
  const parts = cookieHeader.split(';');
  for (let i = 0; i < parts.length; i++) {
    const part = parts[i].trim();
    if (!part) continue;
    const eq = part.indexOf('=');
    if (eq <= 0) continue;
    const k = part.slice(0, eq).trim();
    const v = part.slice(eq + 1).trim();
    if (k && !(k in out)) out[k] = v;
  }
  return out;
}

function buildCookie(name, value, opts) {
  const o = opts || {};
  let s = name + '=' + value + '; Path=' + (o.path || '/');
  if (o.maxAge !== undefined) s += '; Max-Age=' + String(o.maxAge);
  if (o.httpOnly) s += '; HttpOnly';
  s += '; SameSite=' + (o.sameSite || 'Lax');
  if (o.secure) s += '; Secure';
  return s;
}

function isSecureRequest(req, trustProxy) {
  if (!req) return false;
  if (req.socket && req.socket.encrypted) return true;
  if (trustProxy) {
    const xf = req.headers && req.headers['x-forwarded-proto'];
    if (typeof xf === 'string' && xf.split(',')[0].trim().toLowerCase() === 'https') return true;
  }
  return false;
}

function normalizePublicOrigin(raw) {
  const s = String(raw || '').trim();
  if (!s) return '';
  try {
    const u = new URL(s);
    if (u.protocol !== 'http:' && u.protocol !== 'https:') return '';
    return u.origin;
  } catch (e) {
    return '';
  }
}

function requestOrigin(req, opts) {
  const o = opts || {};
  if (o.publicOrigin) return o.publicOrigin;
  const proto = isSecureRequest(req, !!o.trustProxy) ? 'https' : 'http';
  const rawHost = o.trustProxy
    ? (req && req.headers && (req.headers['x-forwarded-host'] || req.headers.host))
    : (req && req.headers && req.headers.host);
  const host = String(rawHost || '127.0.0.1').split(',')[0].trim();
  if (!/^[A-Za-z0-9.\[\]:-]+$/.test(host)) return proto + '://127.0.0.1';
  return proto + '://' + host;
}

function sanitizeHandle(raw, fallback) {
  const s = String(raw || '')
    .trim()
    .replace(/[^a-zA-Z0-9 _.-]/g, '')
    .replace(/\s+/g, ' ')
    .slice(0, 20)
    .trim();
  if (s.length >= 1) return s;
  const fb = String(fallback || 'author').replace(/[^a-zA-Z0-9_.-]/g, '').slice(0, 20);
  return fb || 'author';
}

function sanitizeDisplayName(raw, fallback) {
  const s = String(raw || '')
    .replace(/[^\x20-\x7e]/g, '')
    .trim()
    .slice(0, 48);
  return s || fallback || 'Author';
}

function sanitizeRuntimeHeader(raw) {
  if (typeof raw !== 'string') return '';
  const s = raw.trim().slice(0, 32);
  // a platform word and a dotted version only, e.g. web-1.2.0 or 1.2.0
  return /^([a-z]{2,10}-)?[0-9]{1,3}(\.[0-9]{1,3}){1,3}$/.test(s) ? s : '';
}

function parseCsvSet(val, lower) {
  const out = new Set();
  if (typeof val !== 'string' || !val.trim()) return out;
  const parts = val.split(',');
  for (let i = 0; i < parts.length; i++) {
    const item = parts[i].trim();
    if (!item) continue;
    out.add(lower ? item.toLowerCase() : item);
  }
  return out;
}

function atomicWriteJson(destPath, obj) {
  const dir = path.dirname(destPath);
  fs.mkdirSync(dir, { recursive: true });
  const tmp = path.join(dir, '.' + path.basename(destPath) + '.' + process.pid + '.' + Date.now() + '.tmp');
  fs.writeFileSync(tmp, JSON.stringify(obj, null, 2) + '\n', 'utf8');
  fs.renameSync(tmp, destPath);
}

// The development sign-in (no password, any name, any role) is offered to a loopback peer only, whatever the settings say.
// The peer is the socket's address; a Host header is the sender's own word and does not count.
function isLoopbackPeer(req) {
  const a = String((req && req.socket && req.socket.remoteAddress) || '').toLowerCase();
  return a === '::1' || a === '127.0.0.1' || a.startsWith('127.') || a.startsWith('::ffff:127.');
}

function createAuthAdmin(opts) {
  const options = opts || {};
  const env = options.env || process.env;
  const statePath = options.statePath || null;
  const secret = options.sessionSecret || env.EMBER_SESSION_SECRET || randomToken(32);
  const fetchFn = options.fetchFn || (typeof globalThis.fetch === 'function' ? globalThis.fetch.bind(globalThis) : null);
  const oauthExchangeHook = typeof options.oauthExchange === 'function' ? options.oauthExchange : null;
  const trustProxy = options.trustProxy !== undefined
    ? !!options.trustProxy
    : (String(env.EMBER_TRUST_PROXY || '') === '1');
  const publicOrigin = normalizePublicOrigin(options.publicOrigin !== undefined ? options.publicOrigin : env.EMBER_PUBLIC_ORIGIN);
  const originOpts = { trustProxy, publicOrigin };
  const allowDevAuth = !trustProxy && (options.allowDevAuth !== undefined
    ? !!options.allowDevAuth
    : (String(env.EMBER_ALLOW_DEV_AUTH || '') === '1'));
  const adminEmails = parseCsvSet(options.adminEmails !== undefined ? options.adminEmails : env.EMBER_ADMIN_EMAILS, true);
  const adminSubs = parseCsvSet(options.adminSubs !== undefined ? options.adminSubs : env.EMBER_ADMIN_SUBS, false);
  const allowedOrigins = parseCsvSet(options.allowedOrigins !== undefined ? options.allowedOrigins : env.EMBER_ALLOWED_ORIGINS, false);

  const oauthStates = new Map(); // state -> tx (short-lived, in-memory)

  let state = {
    users: {},
    sessions: {},
    cart_overrides: {},
    deleted_slugs: [],
    tombstones: {},   // slug -> { deleted_at, by_admin, owner_id, version_code }: who held a removed name
    leaderboards: {},
    stars: {}, // slug -> [user_id, ...] (one star per user per cart)
    stats: {
      total_installs: 0,
      cart_installs: {},
      total_publishes: 0,
      rate_limit_rejections: 0,
      runtime_versions: {},
      audit_log: [],
    },
  };

  function loadState() {
    if (!statePath || !fs.existsSync(statePath)) return;
    try {
      const raw = JSON.parse(fs.readFileSync(statePath, 'utf8'));
      if (raw && typeof raw === 'object') {
        if (raw.users && typeof raw.users === 'object') state.users = raw.users;
        if (raw.sessions && typeof raw.sessions === 'object') state.sessions = raw.sessions;
        if (raw.cart_overrides && typeof raw.cart_overrides === 'object') state.cart_overrides = raw.cart_overrides;
        if (Array.isArray(raw.deleted_slugs)) state.deleted_slugs = raw.deleted_slugs;
        if (raw.tombstones && typeof raw.tombstones === 'object') state.tombstones = raw.tombstones;
        if (raw.leaderboards && typeof raw.leaderboards === 'object') state.leaderboards = raw.leaderboards;
        if (raw.stars && typeof raw.stars === 'object') {
          const clean = {};
          for (const k of Object.keys(raw.stars)) {
            if (Array.isArray(raw.stars[k])) clean[k] = raw.stars[k].filter((u) => typeof u === 'string');
          }
          state.stars = clean;
        }
        if (raw.stats && typeof raw.stats === 'object') {
          state.stats = Object.assign({
            total_installs: 0,
            cart_installs: {},
            total_publishes: 0,
            rate_limit_rejections: 0,
            runtime_versions: {},
            audit_log: [],
          }, raw.stats);
        }
      }
    } catch (e) { /* start fresh on corrupt state */ }
  }

  function saveState() {
    const nowSec = Math.floor(Date.now() / 1000);
    const sids = Object.keys(state.sessions);
    for (let i = 0; i < sids.length; i++) {
      const s = state.sessions[sids[i]];
      if (!s || !s.exp || s.exp <= nowSec) delete state.sessions[sids[i]];
    }
    if (!statePath) return;
    try {
      atomicWriteJson(statePath, state);
    } catch (e) { /* ignore transient fs errors */ }
  }

  loadState();

  function getConfiguredProviders(req) {
    const list = [];
    if (env.EMBER_OAUTH_GITHUB_CLIENT_ID && env.EMBER_OAUTH_GITHUB_CLIENT_SECRET) {
      list.push({ id: 'github', name: 'GitHub', type: 'oauth2' });
    }
    if (env.EMBER_OAUTH_GOOGLE_CLIENT_ID && env.EMBER_OAUTH_GOOGLE_CLIENT_SECRET) {
      list.push({ id: 'google', name: 'Google', type: 'oidc' });
    }
    if (env.EMBER_OIDC_CLIENT_ID && env.EMBER_OIDC_CLIENT_SECRET &&
        env.EMBER_OIDC_AUTH_URL && env.EMBER_OIDC_TOKEN_URL && env.EMBER_OIDC_USERINFO_URL) {
      list.push({
        id: 'oidc',
        name: sanitizeDisplayName(env.EMBER_OIDC_NAME || 'SSO (OIDC)', 'SSO (OIDC)'),
        type: 'oidc',
      });
    }
    if (allowDevAuth && isLoopbackPeer(req)) {
      list.push({ id: 'dev', name: 'Dev SSO (Local)', type: 'dev' });
    }
    return list;
  }

  function signToken(prefix, id, exp) {
    const payload = id + '.' + String(exp);
    const sig = hmacB64url(secret, prefix + payload);
    return payload + '.' + sig;
  }

  function verifyToken(prefix, token) {
    if (typeof token !== 'string') return null;
    const parts = token.split('.');
    if (parts.length !== 3) return null;
    const id = parts[0];
    const expStr = parts[1];
    const sig = parts[2];
    if (!id || !/^\d+$/.test(expStr) || !sig) return null;
    const exp = parseInt(expStr, 10);
    const nowSec = Math.floor(Date.now() / 1000);
    if (exp <= nowSec) return null;
    const expected = hmacB64url(secret, prefix + id + '.' + expStr);
    if (!constantTimeEqual(sig, expected)) return null;
    return { id, exp };
  }

  function appendAudit(actor, action, target, detail) {
    const entry = {
      id: randomToken(8),
      ts: new Date().toISOString(),
      actor_id: actor ? actor.id : 'system',
      actor_handle: actor ? actor.handle : 'system',
      action: String(action || ''),
      target: String(target || ''),
      detail: String(detail || '').slice(0, 160),
    };
    state.stats.audit_log.unshift(entry);
    if (state.stats.audit_log.length > MAX_AUDIT_ENTRIES) {
      state.stats.audit_log.length = MAX_AUDIT_ENTRIES;
    }
    saveState();
    return entry;
  }

  // A small fixed-size table: a new name is taken only while there is room (same rule as the Pages Function).
  function bumpRuntime(ver) {
    const rvs = state.stats.runtime_versions;
    const known = Object.prototype.hasOwnProperty.call(rvs, ver);
    if (!known && Object.keys(rvs).length >= 32) return;
    rvs[ver] = (known ? rvs[ver] : 0) + 1;
  }

  function recordRuntime(req) {
    if (!req || !req.headers) return;
    const ver = sanitizeRuntimeHeader(req.headers['x-ember-runtime']);
    if (!ver) return;
    bumpRuntime(ver);
    saveState();
  }

  function recordInstall(slug, runtimeVer) {
    if (!slug) return;
    state.stats.total_installs = (state.stats.total_installs || 0) + 1;
    state.stats.cart_installs[slug] = (state.stats.cart_installs[slug] || 0) + 1;
    const rv = sanitizeRuntimeHeader(runtimeVer);
    if (rv) bumpRuntime(rv);
    saveState();
  }

  function recordPublish(actor, slug, version) {
    state.stats.total_publishes = (state.stats.total_publishes || 0) + 1;
    appendAudit(actor, 'cart.publish', slug, 'v' + version);
  }

  function recordRateLimitRejection() {
    state.stats.rate_limit_rejections = (state.stats.rate_limit_rejections || 0) + 1;
    saveState();
  }

  // Who the settings name as an administrator: a verified address, or an exact account (provider:id).
  function isAdminIdentity(provider, sub, email, emailVerified) {
    if (email && emailVerified === true && adminEmails.has(String(email).toLowerCase())) return true;
    if (sub && adminSubs.has(provider + ':' + String(sub))) return true;
    return false;
  }

  function upsertUser(provider, profile) {
    const sub = String(profile.sub || '').trim();
    if (!sub) throw new Error('missing identity subject');
    const id = provider + ':' + sub;
    const nowIso = new Date().toISOString();
    const email = typeof profile.email === 'string' ? profile.email.trim().toLowerCase().slice(0, 120) : '';
    const existing = state.users[id];
    const emailVerified = profile.email_verified === true;
    const bootstrappedAdmin = isAdminIdentity(provider, sub, email, emailVerified);

    let role = existing ? existing.role : 'author';
    // the right the list gave ends when the list no longer names the person
    if (existing && existing.boot_admin && !bootstrappedAdmin && role === 'admin') role = 'author';
    if (bootstrappedAdmin) role = 'admin';
    if (!existing && provider === 'dev' && allowDevAuth && profile.role === 'admin') {
      role = 'admin';
    }

    const user = {
      id,
      provider,
      sub,
      handle: sanitizeHandle(profile.handle, 'author-' + crypto.createHash('sha256').update(id).digest('hex').slice(0, 6)),
      display_name: sanitizeDisplayName(profile.name || profile.handle || '', 'Author'),
      email,
      email_verified: emailVerified,
      boot_admin: bootstrappedAdmin || !!(existing && existing.boot_admin && role === 'admin'),
      avatar: (typeof profile.avatar === 'string' && /^https?:\/\//i.test(profile.avatar)) ? profile.avatar.slice(0, 256) : '',
      role,
      banned: existing ? !!existing.banned : false,
      created_at: existing ? existing.created_at : nowIso,
      last_login_at: nowIso,
    };
    state.users[id] = user;
    saveState();
    return user;
  }

  function publicUser(user) {
    if (!user) return null;
    return {
      id: user.id,
      handle: user.handle,
      display_name: user.display_name,
      provider: user.provider,
      role: user.role,
      avatar: user.avatar || '',
    };
  }

  function authenticateRequest(req) {
    const cookies = parseCookies(req && req.headers && req.headers.cookie);
    const rawCookie = cookies[SESSION_COOKIE];
    if (!rawCookie) return { hasCookie: false, authenticated: false, user: null, session: null };
    const parsed = verifyToken('ember-sess-v1:', rawCookie);
    if (!parsed) return { hasCookie: true, authenticated: false, user: null, session: null, error: 'invalid or expired session' };
    const sess = state.sessions[parsed.id];
    const nowSec = Math.floor(Date.now() / 1000);
    if (!sess || sess.exp <= nowSec) {
      return { hasCookie: true, authenticated: false, user: null, session: null, error: 'session revoked or expired' };
    }
    const user = state.users[sess.user_id];
    if (!user) {
      return { hasCookie: true, authenticated: false, user: null, session: null, error: 'user not found' };
    }
    // a right that came from the settings' list ends with the list, without waiting for the next sign-in
    let effective = user;
    if (user.boot_admin && user.role === 'admin' && !isAdminIdentity(user.provider, user.sub, user.email, user.email_verified)) {
      effective = Object.assign({}, user, { role: 'author' });
    }
    return { hasCookie: true, authenticated: true, user: effective, session: sess, cookies };
  }

  function verifyCsrf(req, auth) {
    if (!auth || !auth.authenticated || !auth.session) return false;
    const hdr = req && req.headers && req.headers['x-csrf-token'];
    if (typeof hdr !== 'string' || !hdr) return false;
    if (!constantTimeEqual(hdr, auth.session.csrf_token)) return false;
    const csrfCookie = auth.cookies && auth.cookies[CSRF_COOKIE];
    if (csrfCookie && !constantTimeEqual(csrfCookie, auth.session.csrf_token)) return false;
    return true;
  }

  function createSessionForUser(user, secure) {
    const sid = randomToken(32);
    const csrfToken = randomToken(32);
    const nowSec = Math.floor(Date.now() / 1000);
    const exp = nowSec + SESSION_TTL_SEC;
    const sess = {
      sid,
      user_id: user.id,
      csrf_token: csrfToken,
      created_at: new Date().toISOString(),
      exp,
    };
    state.sessions[sid] = sess;
    saveState();
    const token = signToken('ember-sess-v1:', sid, exp);
    const cookies = [
      buildCookie(SESSION_COOKIE, token, { maxAge: SESSION_TTL_SEC, httpOnly: true, sameSite: 'Lax', secure }),
      buildCookie(CSRF_COOKIE, csrfToken, { maxAge: SESSION_TTL_SEC, httpOnly: false, sameSite: 'Lax', secure }),
    ];
    return { session: sess, cookies };
  }

  function revokeSession(sid) {
    if (sid && state.sessions[sid]) {
      delete state.sessions[sid];
      saveState();
    }
  }

  function revokeUserSessions(userId) {
    const sids = Object.keys(state.sessions);
    let removed = 0;
    for (let i = 0; i < sids.length; i++) {
      if (state.sessions[sids[i]] && state.sessions[sids[i]].user_id === userId) {
        delete state.sessions[sids[i]];
        removed++;
      }
    }
    if (removed) saveState();
    return removed;
  }

  function clearSessionCookies(secure) {
    return [
      buildCookie(SESSION_COOKIE, '', { maxAge: 0, httpOnly: true, sameSite: 'Lax', secure }),
      buildCookie(CSRF_COOKIE, '', { maxAge: 0, httpOnly: false, sameSite: 'Lax', secure }),
    ];
  }

  function buildLoginRedirect(req, urlObj) {
    const provider = urlObj.searchParams.get('provider') || '';
    const configured = getConfiguredProviders(req);
    if (!configured.some((p) => p.id === provider)) {
      return { ok: false, status: 400, error: 'SSO provider not configured or disabled' };
    }
    const retCheck = validateReturnTo(urlObj.searchParams.get('return_to'));
    if (!retCheck.ok) {
      return { ok: false, status: 400, error: retCheck.error };
    }

    const stateId = randomToken(32);
    const codeVerifier = randomToken(32);
    const codeChallenge = sha256B64url(codeVerifier);
    const nonce = randomToken(16);
    const nowSec = Math.floor(Date.now() / 1000);
    const exp = nowSec + OAUTH_STATE_TTL_SEC;

    // Clean expired oauth transactions
    for (const [k, v] of oauthStates.entries()) {
      if (!v || v.exp <= nowSec) oauthStates.delete(k);
    }

    const tx = {
      state: stateId,
      provider,
      code_verifier: codeVerifier,
      nonce,
      return_to: retCheck.path,
      exp,
      dev_profile: null,
    };

    if (provider === 'dev') {
      const asRole = urlObj.searchParams.get('as') === 'admin' ? 'admin' : 'author';
      const handle = sanitizeHandle(urlObj.searchParams.get('handle') || (asRole === 'admin' ? 'dev_admin' : 'dev_author'), 'dev_user');
      const sub = sanitizeHandle(urlObj.searchParams.get('sub') || handle, handle);
      const email = (urlObj.searchParams.get('email') || (sub + '@dev.local')).toLowerCase().slice(0, 120);
      tx.dev_profile = { sub, handle, name: handle, email, email_verified: true, role: asRole };
    }

    oauthStates.set(stateId, tx);

    const origin = requestOrigin(req, originOpts);
    const callbackUri = origin + '/api/v1/auth/callback';
    let location = '';
    if (provider === 'github') {
      const q = new URLSearchParams({
        client_id: env.EMBER_OAUTH_GITHUB_CLIENT_ID,
        redirect_uri: callbackUri,
        scope: 'read:user user:email',
        state: stateId,
        code_challenge: codeChallenge,
        code_challenge_method: 'S256',
      });
      location = 'https://github.com/login/oauth/authorize?' + q.toString();
    } else if (provider === 'google') {
      const q = new URLSearchParams({
        client_id: env.EMBER_OAUTH_GOOGLE_CLIENT_ID,
        redirect_uri: callbackUri,
        response_type: 'code',
        scope: 'openid email profile',
        state: stateId,
        nonce,
        code_challenge: codeChallenge,
        code_challenge_method: 'S256',
      });
      location = 'https://accounts.google.com/o/oauth2/v2/auth?' + q.toString();
    } else if (provider === 'oidc') {
      const q = new URLSearchParams({
        client_id: env.EMBER_OIDC_CLIENT_ID,
        redirect_uri: callbackUri,
        response_type: 'code',
        scope: 'openid email profile',
        state: stateId,
        nonce,
        code_challenge: codeChallenge,
        code_challenge_method: 'S256',
      });
      const sep = env.EMBER_OIDC_AUTH_URL.includes('?') ? '&' : '?';
      location = env.EMBER_OIDC_AUTH_URL + sep + q.toString();
    } else if (provider === 'dev') {
      const q = new URLSearchParams({ code: 'dev_code_' + randomToken(12), state: stateId });
      location = '/api/v1/auth/callback?' + q.toString();
    }

    const secure = isSecureRequest(req, trustProxy);
    const stateCookie = buildCookie(
      OAUTH_COOKIE,
      signToken('ember-oauth-state-v1:', stateId, exp),
      { maxAge: OAUTH_STATE_TTL_SEC, httpOnly: true, sameSite: 'Lax', secure }
    );

    return { ok: true, location, cookies: [stateCookie] };
  }

  async function exchangeOAuthProfile(tx, code, callbackUri) {
    if (oauthExchangeHook) {
      return await oauthExchangeHook({
        provider: tx.provider,
        code,
        code_verifier: tx.code_verifier,
        redirect_uri: callbackUri,
        nonce: tx.nonce,
      });
    }
    if (tx.provider === 'dev') {
      if (!allowDevAuth) throw new Error('dev auth disabled');
      return tx.dev_profile;
    }
    if (!fetchFn) throw new Error('fetch unavailable for OAuth exchange');

    if (tx.provider === 'github') {
      const tokRes = await fetchFn('https://github.com/login/oauth/access_token', {
        method: 'POST',
        headers: {
          'Content-Type': 'application/x-www-form-urlencoded',
          Accept: 'application/json',
        },
        body: new URLSearchParams({
          client_id: env.EMBER_OAUTH_GITHUB_CLIENT_ID,
          client_secret: env.EMBER_OAUTH_GITHUB_CLIENT_SECRET,
          code,
          redirect_uri: callbackUri,
          code_verifier: tx.code_verifier,
        }).toString(),
      });
      if (!tokRes.ok) throw new Error('GitHub token exchange failed');
      const tok = await tokRes.json();
      if (!tok || !tok.access_token) throw new Error('GitHub missing access_token');
      const uRes = await fetchFn('https://api.github.com/user', {
        headers: {
          Authorization: 'Bearer ' + tok.access_token,
          Accept: 'application/vnd.github+json',
          'User-Agent': 'EmberPocket-Market',
        },
      });
      if (!uRes.ok) throw new Error('GitHub userinfo failed');
      const u = await uRes.json();
      // An address counts as verified only when GitHub says so: an entry of /user/emails that is verified. The public address of
      // the profile is shown as the contact but never makes anybody an admin.
      let email = u.email || '';
      let emailVerified = false;
      try {
        const eRes = await fetchFn('https://api.github.com/user/emails', {
          headers: {
            Authorization: 'Bearer ' + tok.access_token,
            Accept: 'application/vnd.github+json',
            'User-Agent': 'EmberPocket-Market',
          },
        });
        if (eRes.ok) {
          const emails = await eRes.json();
          const vlist = Array.isArray(emails) ? emails.filter((x) => x && x.verified === true && typeof x.email === 'string') : [];
          const primary = vlist.find((x) => x.primary) || vlist[0];
          if (primary) {
            if (!email) email = primary.email;
            emailVerified = vlist.some((x) => x.email.toLowerCase() === String(email).toLowerCase());
          }
        }
      } catch (e) { /* optional */ }
      return {
        sub: String(u.id),
        handle: u.login,
        name: u.name || u.login,
        email,
        email_verified: emailVerified,
        avatar: u.avatar_url || '',
      };
    }

    const tokenUrl = tx.provider === 'google' ? 'https://oauth2.googleapis.com/token' : env.EMBER_OIDC_TOKEN_URL;
    const userInfoUrl = tx.provider === 'google' ? 'https://openidconnect.googleapis.com/v1/userinfo' : env.EMBER_OIDC_USERINFO_URL;
    const clientId = tx.provider === 'google' ? env.EMBER_OAUTH_GOOGLE_CLIENT_ID : env.EMBER_OIDC_CLIENT_ID;
    const clientSecret = tx.provider === 'google' ? env.EMBER_OAUTH_GOOGLE_CLIENT_SECRET : env.EMBER_OIDC_CLIENT_SECRET;

    const tokRes = await fetchFn(tokenUrl, {
      method: 'POST',
      headers: { 'Content-Type': 'application/x-www-form-urlencoded', Accept: 'application/json' },
      body: new URLSearchParams({
        grant_type: 'authorization_code',
        client_id: clientId,
        client_secret: clientSecret,
        code,
        redirect_uri: callbackUri,
        code_verifier: tx.code_verifier,
      }).toString(),
    });
    if (!tokRes.ok) throw new Error('OAuth token exchange failed');
    const tok = await tokRes.json();
    if (!tok || !tok.access_token) throw new Error('missing access_token');

    const uRes = await fetchFn(userInfoUrl, {
      headers: { Authorization: 'Bearer ' + tok.access_token, Accept: 'application/json' },
    });
    if (!uRes.ok) throw new Error('OIDC userinfo failed');
    const u = await uRes.json();
    return {
      sub: String(u.sub || ''),
      // never the part of the e-mail address before the @: a handle is shown to everybody
      handle: u.preferred_username || u.nickname || '',
      name: u.name || u.preferred_username || '',
      email: u.email || '',
      email_verified: u.email_verified === true,
      avatar: u.picture || '',
    };
  }

  function appendAuthErrorParam(pathStr, reason) {
    const clean = String(reason || 'auth_failed').replace(/[^a-zA-Z0-9_-]/g, '_').slice(0, 64) || 'auth_failed';
    const sep = pathStr.includes('?') ? '&' : '?';
    return pathStr + sep + 'auth_error=' + encodeURIComponent(clean);
  }

  async function handleCallback(req, urlObj) {
    const oauthErr = urlObj.searchParams.get('error') || '';
    const code = urlObj.searchParams.get('code') || '';
    const stateParam = urlObj.searchParams.get('state') || '';
    const cookies = parseCookies(req.headers && req.headers.cookie);
    const secure = isSecureRequest(req, trustProxy);
    const clearOAuth = buildCookie(OAUTH_COOKIE, '', { maxAge: 0, httpOnly: true, sameSite: 'Lax', secure });

    if (oauthErr) {
      let retPath = '/';
      if (stateParam) {
        const cookieParsed = verifyToken('ember-oauth-state-v1:', cookies[OAUTH_COOKIE]);
        if (cookieParsed && constantTimeEqual(cookieParsed.id, stateParam)) {
          const tx = oauthStates.get(stateParam);
          oauthStates.delete(stateParam);
          const rc = tx && validateReturnTo(tx.return_to);
          if (rc && rc.ok) retPath = rc.path;
        }
      }
      return {
        ok: true,
        location: appendAuthErrorParam(retPath, oauthErr),
        cookies: [clearOAuth],
      };
    }

    if (!code || !stateParam) {
      return { ok: false, status: 400, error: 'missing code or state' };
    }
    const cookieParsed = verifyToken('ember-oauth-state-v1:', cookies[OAUTH_COOKIE]);
    if (!cookieParsed || !constantTimeEqual(cookieParsed.id, stateParam)) {
      return { ok: false, status: 400, error: 'invalid or mismatched OAuth state' };
    }

    const tx = oauthStates.get(stateParam);
    oauthStates.delete(stateParam); // single-use
    const nowSec = Math.floor(Date.now() / 1000);
    if (!tx || tx.exp <= nowSec || !constantTimeEqual(tx.state, stateParam)) {
      return { ok: false, status: 400, error: 'expired or unknown OAuth state' };
    }

    if (tx.provider === 'dev' && !isLoopbackPeer(req)) {
      return { ok: false, status: 400, error: 'SSO provider not configured or disabled' };
    }
    const callbackUri = requestOrigin(req, originOpts) + '/api/v1/auth/callback';
    let profile;
    try {
      profile = await exchangeOAuthProfile(tx, code, callbackUri);
    } catch (e) {
      return { ok: false, status: 502, error: 'OAuth exchange failed' };   // (what the provider or the network said stays out of the answer)
    }
    if (!profile || !profile.sub) {
      return { ok: false, status: 502, error: 'identity provider returned incomplete profile' };
    }

    const user = upsertUser(tx.provider, profile);
    if (user.banned) {
      return { ok: false, status: 403, error: 'account is banned' };
    }

    const sessOut = createSessionForUser(user, secure);
    appendAudit(user, 'auth.login', user.id, 'provider=' + user.provider);

    const retCheck = validateReturnTo(tx.return_to);
    const redirectTo = retCheck.ok ? retCheck.path : '/';
    return {
      ok: true,
      location: redirectTo,
      cookies: sessOut.cookies.concat([clearOAuth]),
      user: publicUser(user),
    };
  }

  function getCartOverride(slug) {
    return state.cart_overrides[slug] || {};
  }

  function isCartDeleted(slug) {
    return state.deleted_slugs.includes(slug);
  }

  function setCartOverride(slug, patch) {
    const cur = state.cart_overrides[slug] || { status: 'active', featured: false };
    state.cart_overrides[slug] = Object.assign({}, cur, patch, { updated_at: new Date().toISOString() });
    if (state.deleted_slugs.includes(slug) && patch.status === 'active') {
      state.deleted_slugs = state.deleted_slugs.filter((s) => s !== slug);
    }
    saveState();
    return state.cart_overrides[slug];
  }

  // A removed name goes back only to the one who held it, to an admin or to an official release. A state file of an earlier version
  // lists removed names without a holder: those count as removed by an admin.
  function getTombstone(slug) {
    if (state.tombstones[slug]) return state.tombstones[slug];
    return state.deleted_slugs.includes(slug) ? { by_admin: true, owner_id: '', version_code: 0 } : null;
  }

  function markCartDeleted(slug, tomb) {
    if (!state.deleted_slugs.includes(slug)) state.deleted_slugs.push(slug);
    state.tombstones[slug] = Object.assign({ deleted_at: new Date().toISOString(), by_admin: true, owner_id: '', version_code: 0 }, tomb || {});
    delete state.cart_overrides[slug];
    delete state.stars[slug];
    saveState();
  }

  function unmarkCartDeleted(slug) {
    if (state.deleted_slugs.includes(slug) || state.tombstones[slug]) {
      state.deleted_slugs = state.deleted_slugs.filter((s) => s !== slug);
      delete state.tombstones[slug];
      saveState();
    }
  }

  function starCount(slug) {
    const list = state.stars[slug];
    return Array.isArray(list) ? list.length : 0;
  }

  function isStarredBy(slug, userId) {
    const list = state.stars[slug];
    return !!userId && Array.isArray(list) && list.includes(userId);
  }

  // Idempotent: returns true only when the star set changed.
  function setStar(slug, userId, on) {
    const list = Array.isArray(state.stars[slug]) ? state.stars[slug] : [];
    const has = list.includes(userId);
    if (on && !has) {
      list.push(userId);
      state.stars[slug] = list;
      saveState();
      return true;
    }
    if (!on && has) {
      const next = list.filter((u) => u !== userId);
      if (next.length) state.stars[slug] = next; else delete state.stars[slug];
      saveState();
      return true;
    }
    return false;
  }

  function deleteLeaderboardEntry(slug, entryId) {
    const list = state.leaderboards[slug];
    if (!Array.isArray(list)) return false;
    const before = list.length;
    state.leaderboards[slug] = list.filter((e) => !(e && (typeof e.id === 'string' || typeof e.id === 'number') && String(e.id) === String(entryId)));
    const removed = state.leaderboards[slug].length < before;
    if (removed) saveState();
    return removed;
  }

  function isOriginAllowed(req) {
    const origin = req && req.headers && req.headers.origin;
    if (!origin) return null;
    if (origin === requestOrigin(req, originOpts)) return origin;
    if (allowedOrigins.has(origin)) return origin;
    return null;
  }

  // may a page of this origin send scores here? (rules.cjs; a program sends no Origin)
  function mayPostFrom(req) {
    return originMayPost(req && req.headers && req.headers.origin, requestOrigin(req, originOpts), allowedOrigins);
  }

  return {
    state,
    mayPostFrom,
    isListedAdmin: (u) => isAdminIdentity(u.provider, u.sub, u.email, u.email_verified),
    getConfiguredProviders,
    authenticateRequest,
    verifyCsrf,
    createSessionForUser,
    revokeSession,
    revokeUserSessions,
    clearSessionCookies,
    buildLoginRedirect,
    handleCallback,
    publicUser,
    appendAudit,
    recordRuntime,
    recordInstall,
    recordPublish,
    recordRateLimitRejection,
    getCartOverride,
    setCartOverride,
    isCartDeleted,
    markCartDeleted,
    unmarkCartDeleted,
    getTombstone,
    deleteLeaderboardEntry,
    starCount,
    isStarredBy,
    setStar,
    validateReturnTo,
    constantTimeEqual,
    isSecureRequest: (req) => isSecureRequest(req, trustProxy),
    isOriginAllowed,
    saveState,
    allowDevAuth,
  };
}

module.exports = {
  createAuthAdmin,
  validateReturnTo,
  constantTimeEqual,
  parseCookies,
  sanitizeHandle,
  sanitizeRuntimeHeader,
};
