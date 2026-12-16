// functions/api/v1/[[route]].js - Cloudflare Pages Functions adapter for Ember Pocket Cart Market API v1.
// Uses Web crypto.subtle (SHA-256, HMAC-SHA256, Ed25519), SSO OAuth2/OIDC+PKCE, revocable KV sessions,
// double-submit CSRF, authenticated publishing with ownership, telemetry/stats, and Admin API.
// Merges static env.ASSETS catalog with optional env.EMBER_MARKET_KV dynamic uploads and falls back
// cleanly to static read-only mode when KV is unbound. Pure 7-bit ASCII.

const OFFICIAL_PUBKEY_HEX = 'a6a67077476a058332ad81d2e7d6e40ca5b1b6a225df6d4fb330c9b052d62acf';
const MAX_SOURCE_BYTES = 1048576;
const MAX_ICON_BYTES = 262144;
const MAX_BODY_BYTES = 1572864;
const MAX_SMALL_BODY_BYTES = 65536;
const RUNTIME_VERSION_STR = '1.2.0';
const RUNTIME_VERSION_CODE = 10200;
const RUNTIME_URL = 'https://ember.segfault.site/';
const RATE_MAX = 10;
const RATE_WINDOW_SEC = 60;
const SESSION_TTL_SEC = 7 * 24 * 3600;
const OAUTH_STATE_TTL_SEC = 600;
const MAX_AUDIT_ENTRIES = 100;
const SESSION_COOKIE = 'ember_session';
const CSRF_COOKIE = 'ember_csrf';
const OAUTH_COOKIE = 'ember_oauth_state';

const enc = new TextEncoder();
const dec = new TextDecoder();

// Ephemeral fallback secret per isolate when EMBER_SESSION_SECRET is not configured.
let ephemeralSecret = null;
function getSessionSecret(env) {
  if (env && typeof env.EMBER_SESSION_SECRET === 'string' && env.EMBER_SESSION_SECRET.length >= 16) {
    return env.EMBER_SESSION_SECRET;
  }
  if (!ephemeralSecret) {
    const b = new Uint8Array(32);
    crypto.getRandomValues(b);
    ephemeralSecret = toB64url(b);
  }
  return ephemeralSecret;
}

function toHex(u8) {
  let out = '';
  for (let i = 0; i < u8.length; i++) out += u8[i].toString(16).padStart(2, '0');
  return out;
}

function fromHex(hex) {
  const out = new Uint8Array(hex.length / 2);
  for (let i = 0; i < out.length; i++) out[i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16);
  return out;
}

function toB64url(u8) {
  let bin = '';
  for (let i = 0; i < u8.length; i++) bin += String.fromCharCode(u8[i]);
  return btoa(bin).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/g, '');
}

function randomToken(bytes) {
  const b = new Uint8Array(bytes || 32);
  crypto.getRandomValues(b);
  return toB64url(b);
}

function constantTimeEqual(a, b) {
  if (typeof a !== 'string' || typeof b !== 'string') return false;
  const ba = enc.encode(a);
  const bb = enc.encode(b);
  const len = Math.max(ba.length, bb.length);
  let diff = ba.length ^ bb.length;
  for (let i = 0; i < len; i++) {
    diff |= (ba[i] || 0) ^ (bb[i] || 0);
  }
  return diff === 0;
}

async function sha256Bytes(u8) {
  return new Uint8Array(await crypto.subtle.digest('SHA-256', u8));
}

async function sha256Hex(u8) {
  return toHex(await sha256Bytes(u8));
}

async function sha256B64url(str) {
  return toB64url(await sha256Bytes(enc.encode(String(str))));
}

async function hmacB64url(secret, msg) {
  const key = await crypto.subtle.importKey(
    'raw',
    enc.encode(secret),
    { name: 'HMAC', hash: 'SHA-256' },
    false,
    ['sign']
  );
  const sig = await crypto.subtle.sign('HMAC', key, enc.encode(String(msg)));
  return toB64url(new Uint8Array(sig));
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

function isSecureRequest(request) {
  try {
    const u = new URL(request.url);
    if (u.protocol === 'https:') return true;
  } catch (e) { /* ignore */ }
  const xf = request.headers.get('x-forwarded-proto') || '';
  return xf.split(',')[0].trim().toLowerCase() === 'https';
}

function getAllowedOrigin(request, env) {
  const origin = request.headers.get('origin');
  if (!origin) return null;
  try {
    if (origin === new URL(request.url).origin) return origin;
  } catch (e) { /* ignore */ }
  const allowed = parseCsvSet(env && env.EMBER_ALLOWED_ORIGINS, false);
  return allowed.has(origin) ? origin : null;
}

function buildHeaders(request, env, extra, cookies) {
  const allowedOrigin = request ? getAllowedOrigin(request, env) : null;
  const h = new Headers({
    'Access-Control-Allow-Origin': allowedOrigin || '*',
    'Access-Control-Allow-Methods': 'GET, POST, PATCH, DELETE, OPTIONS',
    'Access-Control-Allow-Headers': 'Content-Type, X-Publish-Token, X-CSRF-Token, X-Ember-Runtime',
    'X-Content-Type-Options': 'nosniff',
    'Cache-Control': 'no-store',
  });
  if (allowedOrigin) {
    h.set('Access-Control-Allow-Credentials', 'true');
    h.set('Vary', 'Origin');
  }
  if (extra) {
    for (const [k, v] of Object.entries(extra)) h.set(k, v);
  }
  if (Array.isArray(cookies)) {
    for (const c of cookies) h.append('Set-Cookie', c);
  }
  return h;
}

function jsonResp(status, obj, request, env, cookies) {
  return new Response(JSON.stringify(obj) + '\n', {
    status,
    headers: buildHeaders(request, env, { 'Content-Type': 'application/json; charset=utf-8' }, cookies),
  });
}

function bytesResp(status, bytes, contentType, request, env) {
  return new Response(bytes, {
    status,
    headers: buildHeaders(request, env, { 'Content-Type': contentType }),
  });
}

function redirectResp(location, request, env, cookies) {
  return new Response(null, {
    status: 302,
    headers: buildHeaders(request, env, { Location: location }, cookies),
  });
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

function isValidHex(str, byteLen) {
  return typeof str === 'string' && str.length === byteLen * 2 && /^[0-9a-f]+$/.test(str);
}

function isValidSlug(slug) {
  return typeof slug === 'string' && /^[a-z][a-z0-9_-]{0,31}$/.test(slug);
}

function isValidSemver(ver) {
  if (typeof ver !== 'string') return false;
  const m = /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/.exec(ver);
  return !!m && Number(m[1]) <= 99 && Number(m[2]) <= 99 && Number(m[3]) <= 99;
}

function isPositiveInt(v) {
  return typeof v === 'number' && Number.isInteger(v) && v > 0 && v <= 2147483647;
}

function isPrintableAscii(str, minLen, maxLen) {
  if (typeof str !== 'string' || str.length < minLen || str.length > maxLen) return false;
  for (let i = 0; i < str.length; i++) {
    const c = str.charCodeAt(i);
    if (c < 0x20 || c > 0x7e) return false;
  }
  return true;
}

function isValidTag(tag) {
  return typeof tag === 'string' && /^[A-Z0-9_-]{1,10}$/.test(tag);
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
  const s = String(raw || '').replace(/[^\x20-\x7e]/g, '').trim().slice(0, 48);
  return s || fallback || 'Author';
}

function sanitizeRuntimeHeader(raw) {
  if (typeof raw !== 'string') return '';
  const s = raw.trim().slice(0, 32);
  return /^[a-zA-Z0-9._-]+$/.test(s) ? s : '';
}

function canonicalPayload(meta) {
  const iconHash = (meta.icon_sha256 && meta.icon_sha256 !== 'none') ? meta.icon_sha256 : 'none';
  return (
    'ember-market-sig-v1\n' +
    'kind:' + meta.kind + '\n' +
    'slug:' + meta.slug + '\n' +
    'version:' + meta.version + '\n' +
    'version_code:' + String(meta.version_code) + '\n' +
    'min_runtime_version:' + String(meta.min_runtime_version) + '\n' +
    'sha256:' + meta.sha256 + '\n' +
    'icon_sha256:' + iconHash + '\n'
  );
}

async function verifyEd25519(meta) {
  try {
    if (!isValidHex(meta.pubkey, 32) || !isValidHex(meta.signature, 64)) return false;
    const key = await crypto.subtle.importKey(
      'raw',
      fromHex(meta.pubkey),
      { name: 'Ed25519' },
      false,
      ['verify']
    );
    const msg = enc.encode(canonicalPayload(meta));
    return await crypto.subtle.verify('Ed25519', key, fromHex(meta.signature), msg);
  } catch (e) {
    return false;
  }
}

function decodeBase64(b64) {
  const bin = atob(b64);
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

function rdU16(u8, off) { return u8[off] | (u8[off + 1] << 8); }
function rdU32(u8, off) {
  return (u8[off] | (u8[off + 1] << 8) | (u8[off + 2] << 16) | (u8[off + 3] << 24)) >>> 0;
}
function rdI32(u8, off) {
  return (u8[off] | (u8[off + 1] << 8) | (u8[off + 2] << 16) | (u8[off + 3] << 24)) | 0;
}

function validateBmp24x24(u8) {
  if (!u8 || u8.length < 54 || u8.length > MAX_ICON_BYTES) return 'invalid BMP length';
  if (u8[0] !== 0x42 || u8[1] !== 0x4d) return 'invalid BMP magic';
  const bfOff = rdU32(u8, 10);
  const biSize = rdU32(u8, 14);
  if (biSize < 40 || 14 + biSize > u8.length || bfOff < 14 + biSize || bfOff >= u8.length) {
    return 'invalid BMP header';
  }
  const w = rdI32(u8, 18);
  const hRaw = rdI32(u8, 22);
  if (hRaw === -2147483648) return 'invalid BMP height';
  const h = Math.abs(hRaw);
  if (w !== 24 || h !== 24) return 'BMP icon must be 24x24';
  const planes = rdU16(u8, 26);
  const bpp = rdU16(u8, 28);
  const comp = rdU32(u8, 30);
  if (planes !== 1 || (bpp !== 8 && bpp !== 24 && bpp !== 32) || comp !== 0) {
    return 'BMP must be uncompressed 8/24/32-bit BI_RGB';
  }
  const rowBytes = Math.floor((w * bpp + 31) / 32) * 4;
  if (bfOff + rowBytes * h > u8.length) return 'truncated BMP pixel data';
  if (bpp === 8) {
    const clrUsed = rdU32(u8, 46);
    const numColors = clrUsed === 0 ? 256 : clrUsed;
    if (numColors === 0 || numColors > 256 || 14 + biSize + numColors * 4 > bfOff) {
      return 'invalid 8-bit BMP palette';
    }
    for (let y = 0; y < h; y++) {
      const off = bfOff + y * rowBytes;
      for (let x = 0; x < w; x++) {
        if (u8[off + x] >= numColors) return '8-bit BMP pixel index out of range';
      }
    }
  }
  return null;
}

function getOfficialPubKeys(env) {
  const keys = [OFFICIAL_PUBKEY_HEX];
  if (env && typeof env.EMBER_OFFICIAL_PUBKEYS === 'string') {
    for (const part of env.EMBER_OFFICIAL_PUBKEYS.split(',')) {
      const k = part.trim().toLowerCase();
      if (isValidHex(k, 32) && !keys.includes(k)) keys.push(k);
    }
  }
  return keys;
}

function getConfiguredProviders(env) {
  const list = [];
  if (!env) return list;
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
  if (String(env.EMBER_ALLOW_DEV_AUTH || '') === '1') {
    list.push({ id: 'dev', name: 'Dev SSO (Local)', type: 'dev' });
  }
  return list;
}

async function signToken(env, prefix, id, exp) {
  const secret = getSessionSecret(env);
  const payload = id + '.' + String(exp);
  const sig = await hmacB64url(secret, prefix + payload);
  return payload + '.' + sig;
}

async function verifyToken(env, prefix, token) {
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
  const expected = await hmacB64url(getSessionSecret(env), prefix + id + '.' + expStr);
  if (!constantTimeEqual(sig, expected)) return null;
  return { id, exp };
}

async function loadStats(kv) {
  const def = {
    total_installs: 0,
    cart_installs: {},
    total_publishes: 0,
    rate_limit_rejections: 0,
    runtime_versions: {},
    audit_log: [],
    cart_overrides: {},
    deleted_slugs: [],
  };
  if (!kv || typeof kv.get !== 'function') return def;
  const raw = await kv.get('stats:v1', 'json');
  if (!raw || typeof raw !== 'object') return def;
  return Object.assign(def, raw, {
    cart_installs: (raw.cart_installs && typeof raw.cart_installs === 'object') ? raw.cart_installs : {},
    runtime_versions: (raw.runtime_versions && typeof raw.runtime_versions === 'object') ? raw.runtime_versions : {},
    audit_log: Array.isArray(raw.audit_log) ? raw.audit_log : [],
    cart_overrides: (raw.cart_overrides && typeof raw.cart_overrides === 'object') ? raw.cart_overrides : {},
    deleted_slugs: Array.isArray(raw.deleted_slugs) ? raw.deleted_slugs : [],
  });
}

async function saveStats(kv, stats) {
  if (!kv || typeof kv.put !== 'function') return;
  await kv.put('stats:v1', JSON.stringify(stats));
}

async function appendAuditKv(kv, stats, actor, action, target, detail) {
  const entry = {
    id: randomToken(8),
    ts: new Date().toISOString(),
    actor_id: actor ? actor.id : 'system',
    actor_handle: actor ? actor.handle : 'system',
    action: String(action || ''),
    target: String(target || ''),
    detail: String(detail || '').slice(0, 160),
  };
  stats.audit_log.unshift(entry);
  if (stats.audit_log.length > MAX_AUDIT_ENTRIES) stats.audit_log.length = MAX_AUDIT_ENTRIES;
  await saveStats(kv, stats);
  return entry;
}

async function authenticateRequest(request, env) {
  const cookies = parseCookies(request.headers.get('cookie') || '');
  const rawCookie = cookies[SESSION_COOKIE];
  if (!rawCookie) return { hasCookie: false, authenticated: false, user: null, session: null, cookies };
  const parsed = await verifyToken(env, 'ember-sess-v1:', rawCookie);
  if (!parsed) return { hasCookie: true, authenticated: false, user: null, session: null, cookies, error: 'invalid or expired session' };
  const kv = env && env.EMBER_MARKET_KV;
  if (!kv || typeof kv.get !== 'function') {
    return { hasCookie: true, authenticated: false, user: null, session: null, cookies, error: 'session store unavailable' };
  }
  const sess = await kv.get('sess:' + parsed.id, 'json');
  const nowSec = Math.floor(Date.now() / 1000);
  if (!sess || !sess.exp || sess.exp <= nowSec) {
    return { hasCookie: true, authenticated: false, user: null, session: null, cookies, error: 'session revoked or expired' };
  }
  const user = await kv.get('user:' + sess.user_id, 'json');
  if (!user) {
    return { hasCookie: true, authenticated: false, user: null, session: null, cookies, error: 'user not found' };
  }
  return { hasCookie: true, authenticated: true, user, session: sess, cookies };
}

function verifyCsrf(request, auth) {
  if (!auth || !auth.authenticated || !auth.session) return false;
  const hdr = request.headers.get('x-csrf-token') || '';
  if (!hdr || !constantTimeEqual(hdr, auth.session.csrf_token)) return false;
  const csrfCookie = auth.cookies && auth.cookies[CSRF_COOKIE];
  if (csrfCookie && !constantTimeEqual(csrfCookie, auth.session.csrf_token)) return false;
  return true;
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

async function kvDelete(kv, key) {
  if (!kv) return;
  if (typeof kv.delete === 'function') {
    await kv.delete(key);
  } else if (typeof kv.put === 'function') {
    await kv.put(key, 'null', { expirationTtl: 1 });
  }
}

async function loadStaticIndex(env, requestUrl) {
  if (!env || !env.ASSETS || typeof env.ASSETS.fetch !== 'function') return null;
  try {
    const u = new URL('/api/v1/index.json', requestUrl);
    const r = await env.ASSETS.fetch(new Request(u.toString(), { method: 'GET' }));
    if (!r.ok) return null;
    return await r.json();
  } catch (e) {
    return null;
  }
}

async function loadStaticAsset(env, requestUrl, assetPath) {
  if (!env || !env.ASSETS || typeof env.ASSETS.fetch !== 'function') return null;
  try {
    const u = new URL(assetPath, requestUrl);
    const r = await env.ASSETS.fetch(new Request(u.toString(), { method: 'GET' }));
    if (!r.ok) return null;
    return r;
  } catch (e) {
    return null;
  }
}

async function loadMergedCatalog(env, requestUrl, includeAllStatuses) {
  const staticIdx = await loadStaticIndex(env, requestUrl);
  const map = new Map();
  const officialPubKeys = getOfficialPubKeys(env);
  let latestRuntime = {
    version: RUNTIME_VERSION_STR,
    version_code: RUNTIME_VERSION_CODE,
    url: RUNTIME_URL,
  };

  if (staticIdx && Array.isArray(staticIdx.carts)) {
    if (staticIdx.latest_runtime) latestRuntime = staticIdx.latest_runtime;
    for (const c of staticIdx.carts) {
      if (c && isValidSlug(c.slug)) map.set(c.slug, c);
    }
  }

  const kv = env && env.EMBER_MARKET_KV;
  const stats = await loadStats(kv);
  const deletedSet = new Set(stats.deleted_slugs || []);

  if (kv && typeof kv.get === 'function') {
    const kvIdxRaw = await kv.get('index:slugs', 'json');
    if (Array.isArray(kvIdxRaw)) {
      for (const slug of kvIdxRaw) {
        if (!isValidSlug(slug)) continue;
        const meta = await kv.get('meta:' + slug, 'json');
        if (!meta) continue;
        const prev = map.get(slug);
        if (!prev || meta.version_code >= prev.version_code) {
          map.set(slug, meta);
        }
      }
    }
  }

  const list = [];
  for (const raw of map.values()) {
    if (deletedSet.has(raw.slug)) continue;
    const ovr = (stats.cart_overrides && stats.cart_overrides[raw.slug]) || {};
    const status = ovr.status || 'active';
    if (!includeAllStatuses && status !== 'active') continue;
    let ownerId = ovr.owner_id || '';
    let ownerHandle = ovr.owner_handle || '';
    let updatedAt = ovr.updated_at || '';
    if ((!ownerId || !updatedAt) && kv && typeof kv.get === 'function') {
      const aMeta = await kv.get('auth:' + raw.slug, 'json');
      if (aMeta) {
        if (!ownerId && aMeta.owner_id) ownerId = aMeta.owner_id;
        if (!ownerHandle && aMeta.owner_handle) ownerHandle = aMeta.owner_handle;
        if (!updatedAt && aMeta.updated_at) updatedAt = aMeta.updated_at;
      }
    }
    list.push(Object.assign({}, raw, {
      status,
      featured: !!ovr.featured,
      installs: (stats.cart_installs && stats.cart_installs[raw.slug]) || 0,
      owner_id: ownerId,
      owner_handle: ownerHandle,
      signed: !!(raw.pubkey && raw.signature),
      updated_at: updatedAt,
    }));
  }

  const carts = list.sort((a, b) => {
    const ak = a.kind === 'bootloader' ? 0 : 1;
    const bk = b.kind === 'bootloader' ? 0 : 1;
    if (ak !== bk) return ak - bk;
    if (!!a.official !== !!b.official) return a.official ? -1 : 1;
    return a.slug < b.slug ? -1 : (a.slug > b.slug ? 1 : 0);
  });

  return {
    format: 'ember-pocket-market',
    api_version: 1,
    generated_at: new Date().toISOString(),
    latest_runtime: latestRuntime,
    official_pubkeys: officialPubKeys,
    carts,
    _stats: stats,
  };
}

async function checkRateLimit(kv, stats, key) {
  const nowSec = Math.floor(Date.now() / 1000);
  const existingRate = (await kv.get(key, 'json')) || [];
  const recent = Array.isArray(existingRate) ? existingRate.filter((t) => nowSec - t < RATE_WINDOW_SEC) : [];
  if (recent.length >= RATE_MAX) {
    if (stats) {
      stats.rate_limit_rejections = (stats.rate_limit_rejections || 0) + 1;
      await saveStats(kv, stats);
    }
    return false;
  }
  recent.push(nowSec);
  await kv.put(key, JSON.stringify(recent), { expirationTtl: RATE_WINDOW_SEC + 5 });
  return true;
}

async function readSmallJson(request) {
  const rawBuf = new Uint8Array(await request.arrayBuffer());
  if (rawBuf.length > MAX_SMALL_BODY_BYTES) {
    const e = new Error('request body too large');
    e.status = 413;
    throw e;
  }
  if (!rawBuf.length) return {};
  return JSON.parse(dec.decode(rawBuf));
}

async function handleAuthLogin(request, env, url) {
  const kv = env && env.EMBER_MARKET_KV;
  if (!kv || typeof kv.put !== 'function') {
    return jsonResp(503, { ok: false, error: 'auth storage unavailable (EMBER_MARKET_KV not bound)' }, request, env);
  }
  const provider = url.searchParams.get('provider') || '';
  const providers = getConfiguredProviders(env);
  if (!providers.some((p) => p.id === provider)) {
    return jsonResp(400, { ok: false, error: 'SSO provider not configured or disabled' }, request, env);
  }
  const retCheck = validateReturnTo(url.searchParams.get('return_to'));
  if (!retCheck.ok) {
    return jsonResp(400, { ok: false, error: retCheck.error }, request, env);
  }

  const stateId = randomToken(32);
  const codeVerifier = randomToken(32);
  const codeChallenge = await sha256B64url(codeVerifier);
  const nonce = randomToken(16);
  const nowSec = Math.floor(Date.now() / 1000);
  const exp = nowSec + OAUTH_STATE_TTL_SEC;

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
    const asRole = url.searchParams.get('as') === 'admin' ? 'admin' : 'author';
    const handle = sanitizeHandle(url.searchParams.get('handle') || (asRole === 'admin' ? 'dev_admin' : 'dev_author'), 'dev_user');
    const sub = sanitizeHandle(url.searchParams.get('sub') || handle, handle);
    const email = (url.searchParams.get('email') || (sub + '@dev.local')).toLowerCase().slice(0, 120);
    tx.dev_profile = { sub, handle, name: handle, email, role: asRole };
  }

  await kv.put('oauth:' + stateId, JSON.stringify(tx), { expirationTtl: OAUTH_STATE_TTL_SEC + 10 });

  const callbackUri = url.origin + '/api/v1/auth/callback';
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

  const secure = isSecureRequest(request);
  const signedState = await signToken(env, 'ember-oauth-state-v1:', stateId, exp);
  const stateCookie = buildCookie(OAUTH_COOKIE, signedState, {
    maxAge: OAUTH_STATE_TTL_SEC,
    httpOnly: true,
    sameSite: 'Lax',
    secure,
  });
  return redirectResp(location, request, env, [stateCookie]);
}

async function exchangeOAuthProfile(env, tx, code, callbackUri) {
  if (env && typeof env.__OAUTH_EXCHANGE === 'function') {
    return await env.__OAUTH_EXCHANGE({
      provider: tx.provider,
      code,
      code_verifier: tx.code_verifier,
      redirect_uri: callbackUri,
      nonce: tx.nonce,
    });
  }
  if (tx.provider === 'dev') {
    if (String(env && env.EMBER_ALLOW_DEV_AUTH || '') !== '1') throw new Error('dev auth disabled');
    return tx.dev_profile;
  }

  const doFetch = (env && typeof env.__FETCH === 'function') ? env.__FETCH : fetch;
  if (tx.provider === 'github') {
    const tokRes = await doFetch('https://github.com/login/oauth/access_token', {
      method: 'POST',
      headers: { 'Content-Type': 'application/x-www-form-urlencoded', Accept: 'application/json' },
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
    const uRes = await doFetch('https://api.github.com/user', {
      headers: {
        Authorization: 'Bearer ' + tok.access_token,
        Accept: 'application/vnd.github+json',
        'User-Agent': 'EmberPocket-Market',
      },
    });
    if (!uRes.ok) throw new Error('GitHub userinfo failed');
    const u = await uRes.json();
    let email = u.email || '';
    if (!email) {
      try {
        const eRes = await doFetch('https://api.github.com/user/emails', {
          headers: {
            Authorization: 'Bearer ' + tok.access_token,
            Accept: 'application/vnd.github+json',
            'User-Agent': 'EmberPocket-Market',
          },
        });
        if (eRes.ok) {
          const emails = await eRes.json();
          const primary = Array.isArray(emails) && (emails.find((x) => x.primary && x.verified) || emails.find((x) => x.verified));
          if (primary && primary.email) email = primary.email;
        }
      } catch (e) { /* optional */ }
    }
    return { sub: String(u.id), handle: u.login, name: u.name || u.login, email, avatar: u.avatar_url || '' };
  }

  const tokenUrl = tx.provider === 'google' ? 'https://oauth2.googleapis.com/token' : env.EMBER_OIDC_TOKEN_URL;
  const userInfoUrl = tx.provider === 'google' ? 'https://openidconnect.googleapis.com/v1/userinfo' : env.EMBER_OIDC_USERINFO_URL;
  const clientId = tx.provider === 'google' ? env.EMBER_OAUTH_GOOGLE_CLIENT_ID : env.EMBER_OIDC_CLIENT_ID;
  const clientSecret = tx.provider === 'google' ? env.EMBER_OAUTH_GOOGLE_CLIENT_SECRET : env.EMBER_OIDC_CLIENT_SECRET;

  const tokRes = await doFetch(tokenUrl, {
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
  const uRes = await doFetch(userInfoUrl, {
    headers: { Authorization: 'Bearer ' + tok.access_token, Accept: 'application/json' },
  });
  if (!uRes.ok) throw new Error('OIDC userinfo failed');
  const u = await uRes.json();
  return {
    sub: String(u.sub || ''),
    handle: u.preferred_username || u.nickname || (u.email ? String(u.email).split('@')[0] : u.sub),
    name: u.name || u.preferred_username || u.sub,
    email: u.email || '',
    avatar: u.picture || '',
  };
}

function appendAuthErrorParam(pathStr, reason) {
  const clean = String(reason || 'auth_failed').replace(/[^a-zA-Z0-9_-]/g, '_').slice(0, 64) || 'auth_failed';
  const sep = pathStr.includes('?') ? '&' : '?';
  return pathStr + sep + 'auth_error=' + encodeURIComponent(clean);
}

async function handleAuthCallback(request, env, url) {
  const kv = env && env.EMBER_MARKET_KV;
  if (!kv || typeof kv.put !== 'function') {
    return jsonResp(503, { ok: false, error: 'auth storage unavailable (EMBER_MARKET_KV not bound)' }, request, env);
  }
  const oauthErr = url.searchParams.get('error') || '';
  const code = url.searchParams.get('code') || '';
  const stateParam = url.searchParams.get('state') || '';
  const cookies = parseCookies(request.headers.get('cookie') || '');
  const secure = isSecureRequest(request);
  const clearOAuthCookie = buildCookie(OAUTH_COOKIE, '', { maxAge: 0, httpOnly: true, sameSite: 'Lax', secure });

  if (oauthErr) {
    let retPath = '/';
    if (stateParam) {
      const cookieParsed = await verifyToken(env, 'ember-oauth-state-v1:', cookies[OAUTH_COOKIE]);
      if (cookieParsed && constantTimeEqual(cookieParsed.id, stateParam)) {
        const tx = await kv.get('oauth:' + stateParam, 'json');
        await kvDelete(kv, 'oauth:' + stateParam);
        const rc = tx && validateReturnTo(tx.return_to);
        if (rc && rc.ok) retPath = rc.path;
      }
    }
    return redirectResp(appendAuthErrorParam(retPath, oauthErr), request, env, [clearOAuthCookie]);
  }
  if (!code || !stateParam) {
    return jsonResp(400, { ok: false, error: 'missing code or state' }, request, env);
  }
  const cookieParsed = await verifyToken(env, 'ember-oauth-state-v1:', cookies[OAUTH_COOKIE]);
  if (!cookieParsed || !constantTimeEqual(cookieParsed.id, stateParam)) {
    return jsonResp(400, { ok: false, error: 'invalid or mismatched OAuth state' }, request, env);
  }

  const tx = await kv.get('oauth:' + stateParam, 'json');
  await kvDelete(kv, 'oauth:' + stateParam);
  const nowSec = Math.floor(Date.now() / 1000);
  if (!tx || !tx.exp || tx.exp <= nowSec || !constantTimeEqual(tx.state, stateParam)) {
    return jsonResp(400, { ok: false, error: 'expired or unknown OAuth state' }, request, env);
  }

  const callbackUri = url.origin + '/api/v1/auth/callback';
  let profile;
  try {
    profile = await exchangeOAuthProfile(env, tx, code, callbackUri);
  } catch (e) {
    return jsonResp(502, { ok: false, error: e && e.message ? e.message : 'OAuth exchange failed' }, request, env);
  }
  if (!profile || !profile.sub) {
    return jsonResp(502, { ok: false, error: 'identity provider returned incomplete profile' }, request, env);
  }

  const sub = String(profile.sub).trim();
  const id = tx.provider + ':' + sub;
  const email = typeof profile.email === 'string' ? profile.email.trim().toLowerCase().slice(0, 120) : '';
  const existing = await kv.get('user:' + id, 'json');
  const adminEmails = parseCsvSet(env.EMBER_ADMIN_EMAILS, true);
  const adminSubs = parseCsvSet(env.EMBER_ADMIN_SUBS, false);
  const isBootAdmin = (email && adminEmails.has(email)) || adminSubs.has(sub) || adminSubs.has(id);

  let role = existing ? existing.role : 'author';
  if (isBootAdmin) role = 'admin';
  if (!existing && tx.provider === 'dev' && String(env.EMBER_ALLOW_DEV_AUTH || '') === '1' && profile.role === 'admin') {
    role = 'admin';
  }

  const nowIso = new Date().toISOString();
  const user = {
    id,
    provider: tx.provider,
    sub,
    handle: sanitizeHandle(profile.handle || profile.name || (email ? email.split('@')[0] : sub), sub),
    display_name: sanitizeDisplayName(profile.name || profile.handle || sub, 'Author'),
    email,
    avatar: (typeof profile.avatar === 'string' && /^https?:\/\//i.test(profile.avatar)) ? profile.avatar.slice(0, 256) : '',
    role,
    banned: existing ? !!existing.banned : false,
    created_at: existing ? existing.created_at : nowIso,
    last_login_at: nowIso,
  };
  await kv.put('user:' + id, JSON.stringify(user));
  const userIds = (await kv.get('users:ids', 'json')) || [];
  if (!userIds.includes(id)) {
    userIds.push(id);
    await kv.put('users:ids', JSON.stringify(userIds));
  }

  if (user.banned) {
    return jsonResp(403, { ok: false, error: 'account is banned' }, request, env);
  }

  const sid = randomToken(32);
  const csrfToken = randomToken(32);
  const exp = nowSec + SESSION_TTL_SEC;
  const sess = { sid, user_id: user.id, csrf_token: csrfToken, created_at: nowIso, exp };
  await kv.put('sess:' + sid, JSON.stringify(sess), { expirationTtl: SESSION_TTL_SEC + 10 });
  const uSids = (await kv.get('user_sessions:' + user.id, 'json')) || [];
  uSids.push(sid);
  await kv.put('user_sessions:' + user.id, JSON.stringify(uSids.slice(-20)), { expirationTtl: SESSION_TTL_SEC + 10 });

  const stats = await loadStats(kv);
  await appendAuditKv(kv, stats, user, 'auth.login', user.id, 'provider=' + user.provider);

  const signedSess = await signToken(env, 'ember-sess-v1:', sid, exp);
  const setCookies = [
    buildCookie(SESSION_COOKIE, signedSess, { maxAge: SESSION_TTL_SEC, httpOnly: true, sameSite: 'Lax', secure }),
    buildCookie(CSRF_COOKIE, csrfToken, { maxAge: SESSION_TTL_SEC, httpOnly: false, sameSite: 'Lax', secure }),
    clearOAuthCookie,
  ];

  const retCheck = validateReturnTo(tx.return_to);
  return redirectResp(retCheck.ok ? retCheck.path : '/', request, env, setCookies);
}

async function handlePostCart(request, env) {
  const kv = env && env.EMBER_MARKET_KV;
  if (!kv || typeof kv.put !== 'function') {
    return jsonResp(503, { ok: false, error: 'market storage is read-only (EMBER_MARKET_KV not bound)' }, request, env);
  }

  const auth = await authenticateRequest(request, env);
  if (auth.hasCookie && !auth.authenticated) {
    return jsonResp(401, { ok: false, error: auth.error || 'invalid session' }, request, env);
  }
  if (auth.authenticated) {
    if (!verifyCsrf(request, auth)) {
      return jsonResp(403, { ok: false, error: 'invalid or missing CSRF token' }, request, env);
    }
    if (auth.user.banned) {
      return jsonResp(403, { ok: false, error: 'user is banned' }, request, env);
    }
  }

  const stats = await loadStats(kv);
  const ip = request.headers.get('cf-connecting-ip') || 'unknown';
  if (!(await checkRateLimit(kv, stats, 'rl:ip:' + ip))) {
    return jsonResp(429, { ok: false, error: 'rate limit exceeded' }, request, env);
  }
  if (auth.authenticated && !(await checkRateLimit(kv, stats, 'rl:u:' + auth.user.id))) {
    return jsonResp(429, { ok: false, error: 'user rate limit exceeded' }, request, env);
  }

  const rawBuf = new Uint8Array(await request.arrayBuffer());
  if (rawBuf.length > MAX_BODY_BYTES) {
    return jsonResp(413, { ok: false, error: 'request body too large' }, request, env);
  }

  let payload;
  try {
    payload = JSON.parse(dec.decode(rawBuf));
  } catch (e) {
    return jsonResp(400, { ok: false, error: 'invalid JSON body' }, request, env);
  }

  if (!payload || typeof payload !== 'object' || typeof payload.source !== 'string') {
    return jsonResp(400, { ok: false, error: 'missing cart source string' }, request, env);
  }

  const pubToken = request.headers.get('x-publish-token') || '';
  const pubTokenHash = pubToken ? await sha256Hex(enc.encode(pubToken)) : '';
  const requireAuth = String(env.EMBER_REQUIRE_AUTH || '') === '1';
  if (requireAuth && !auth.authenticated && !pubToken && !(payload.pubkey && payload.signature)) {
    return jsonResp(401, { ok: false, error: 'authentication required to publish' }, request, env);
  }

  const kind = payload.kind === undefined ? 'game' : payload.kind;
  const slug = payload.slug;
  if (kind !== 'game' && kind !== 'bootloader') return jsonResp(400, { ok: false, error: 'invalid kind' }, request, env);
  if (!isValidSlug(slug)) return jsonResp(400, { ok: false, error: 'invalid slug' }, request, env);
  if (kind === 'bootloader' && slug !== 'launcher') {
    return jsonResp(403, { ok: false, error: 'bootloader releases must use slug "launcher"' }, request, env);
  }
  if ((slug === 'launcher' || slug === 'bootloader') && kind !== 'bootloader') {
    return jsonResp(403, { ok: false, error: 'reserved bootloader slug' }, request, env);
  }

  const title = payload.title;
  const author = payload.author || (auth.authenticated ? auth.user.handle : '');
  const tag = payload.tag === undefined ? (kind === 'bootloader' ? 'SYSTEM' : 'GAME') : payload.tag;
  const summary = payload.summary === undefined ? '' : payload.summary;
  const changelog = payload.changelog === undefined ? '' : payload.changelog;
  const version = payload.version;
  const versionCode = payload.version_code;
  const minRuntime = payload.min_runtime_version === undefined ? 10000 : payload.min_runtime_version;

  if (!isPrintableAscii(title, 1, 32)) return jsonResp(400, { ok: false, error: 'invalid title' }, request, env);
  if (!isPrintableAscii(author, 1, 20)) return jsonResp(400, { ok: false, error: 'invalid author' }, request, env);
  if (!isValidTag(tag)) return jsonResp(400, { ok: false, error: 'invalid tag' }, request, env);
  if (!isPrintableAscii(summary, 0, 140)) return jsonResp(400, { ok: false, error: 'invalid summary' }, request, env);
  if (!isPrintableAscii(changelog, 0, 140)) return jsonResp(400, { ok: false, error: 'invalid changelog' }, request, env);
  if (!isValidSemver(version)) return jsonResp(400, { ok: false, error: 'invalid version' }, request, env);
  if (!isPositiveInt(versionCode)) return jsonResp(400, { ok: false, error: 'invalid version_code' }, request, env);
  if (!isPositiveInt(minRuntime)) return jsonResp(400, { ok: false, error: 'invalid min_runtime_version' }, request, env);

  const sourceU8 = enc.encode(payload.source);
  if (sourceU8.length === 0) return jsonResp(400, { ok: false, error: 'empty cart source' }, request, env);
  if (sourceU8.length > MAX_SOURCE_BYTES) return jsonResp(413, { ok: false, error: 'source exceeds max size' }, request, env);
  for (let i = 0; i < sourceU8.length; i++) {
    if (sourceU8[i] === 0) return jsonResp(400, { ok: false, error: 'source contains NUL byte' }, request, env);
  }
  const srcSha = await sha256Hex(sourceU8);
  if (payload.sha256 !== undefined && payload.sha256 !== srcSha) {
    return jsonResp(400, { ok: false, error: 'sha256 mismatch' }, request, env);
  }

  let iconU8 = null;
  let iconSha = 'none';
  if (payload.icon_bmp_base64) {
    if (typeof payload.icon_bmp_base64 !== 'string') return jsonResp(400, { ok: false, error: 'invalid icon_bmp_base64' }, request, env);
    try { iconU8 = decodeBase64(payload.icon_bmp_base64); } catch (e) { return jsonResp(400, { ok: false, error: 'bad base64 icon' }, request, env); }
    const bmpErr = validateBmp24x24(iconU8);
    if (bmpErr) return jsonResp(400, { ok: false, error: bmpErr }, request, env);
    iconSha = await sha256Hex(iconU8);
    if (payload.icon_sha256 !== undefined && payload.icon_sha256 !== 'none' && payload.icon_sha256 !== iconSha) {
      return jsonResp(400, { ok: false, error: 'icon_sha256 mismatch' }, request, env);
    }
  }

  const officialPubKeys = getOfficialPubKeys(env);
  const pubkey = typeof payload.pubkey === 'string' ? payload.pubkey : '';
  const signature = typeof payload.signature === 'string' ? payload.signature : '';

  const entry = {
    kind,
    slug,
    title,
    author,
    tag,
    summary,
    changelog,
    version,
    version_code: versionCode,
    min_runtime_version: minRuntime,
    size_bytes: sourceU8.length,
    sha256: srcSha,
    has_icon: !!iconU8,
    icon_size_bytes: iconU8 ? iconU8.length : 0,
    icon_sha256: iconSha,
    official: false,
    pubkey,
    signature,
    cart_url: 'carts/' + slug + '/cart.ember',
    icon_url: iconU8 ? ('carts/' + slug + '/icon.bmp') : '',
  };

  let sigVerified = false;
  if (pubkey || signature) {
    if (!pubkey || !signature || !(await verifyEd25519(entry))) {
      return jsonResp(400, { ok: false, error: 'invalid Ed25519 signature' }, request, env);
    }
    sigVerified = true;
    entry.official = officialPubKeys.includes(pubkey);
  }
  if (payload.official === true && (!entry.official || (auth.authenticated && auth.user.role !== 'admin'))) {
    return jsonResp(403, { ok: false, error: 'official carts require admin role and valid official Ed25519 signature' }, request, env);
  }
  if (kind === 'bootloader' && (!sigVerified || !entry.official || (auth.authenticated && auth.user.role !== 'admin'))) {
    return jsonResp(403, { ok: false, error: 'bootloader releases require official signature' }, request, env);
  }

  const catalog = await loadMergedCatalog(env, request.url, true);
  const existing = catalog.carts.find((c) => c.slug === slug);
  const existingAuth = (await kv.get('auth:' + slug, 'json')) || {};
  const isAdminSession = auth.authenticated && auth.user.role === 'admin';

  if (existing) {
    if (entry.version_code <= existing.version_code) {
      return jsonResp(409, { ok: false, error: 'version_code must be greater than existing' }, request, env);
    }
    if (existing.official && (!entry.official || (auth.authenticated && !isAdminSession))) {
      return jsonResp(403, { ok: false, error: 'official cart requires official signature' }, request, env);
    }
    if (existingAuth.owner_id) {
      const isOwner = auth.authenticated && auth.user.id === existingAuth.owner_id;
      if (!isOwner && !isAdminSession && !entry.official) {
        return jsonResp(403, { ok: false, error: 'cart slug is owned by another author' }, request, env);
      }
    } else if (existing.pubkey && !(sigVerified && entry.pubkey === existing.pubkey) && !entry.official && !isAdminSession) {
      return jsonResp(403, { ok: false, error: 'author key mismatch' }, request, env);
    } else if (existingAuth.publish_token_sha256) {
      const tokenMatches = pubTokenHash && constantTimeEqual(pubTokenHash, existingAuth.publish_token_sha256);
      if (!tokenMatches && !entry.official && !isAdminSession) {
        return jsonResp(403, { ok: false, error: 'publish token mismatch' }, request, env);
      }
    }
  }

  await kv.put('cart:' + slug, payload.source);
  if (iconU8) {
    await kv.put('icon:' + slug, iconU8.buffer.slice(iconU8.byteOffset, iconU8.byteOffset + iconU8.byteLength));
  }
  await kv.put('meta:' + slug, JSON.stringify(entry));

  const nowIso = new Date().toISOString();
  const newAuth = Object.assign({}, existingAuth, { updated_at: nowIso });
  if (!existing) {
    newAuth.published_at = nowIso;
    if (pubTokenHash) newAuth.publish_token_sha256 = pubTokenHash;
    if (auth.authenticated) {
      newAuth.owner_id = auth.user.id;
      newAuth.owner_handle = auth.user.handle;
    }
  } else if (!newAuth.owner_id && auth.authenticated) {
    newAuth.owner_id = auth.user.id;
    newAuth.owner_handle = auth.user.handle;
  }
  await kv.put('auth:' + slug, JSON.stringify(newAuth));

  const slugs = (await kv.get('index:slugs', 'json')) || [];
  if (!slugs.includes(slug)) {
    slugs.push(slug);
    await kv.put('index:slugs', JSON.stringify(slugs));
  }

  stats.deleted_slugs = (stats.deleted_slugs || []).filter((s) => s !== slug);
  const prevOvr = stats.cart_overrides[slug] || {};
  stats.cart_overrides[slug] = {
    status: prevOvr.status || 'active',
    featured: !!prevOvr.featured,
    owner_id: newAuth.owner_id || prevOvr.owner_id || '',
    owner_handle: newAuth.owner_handle || prevOvr.owner_handle || '',
    updated_at: nowIso,
  };
  stats.total_publishes = (stats.total_publishes || 0) + 1;
  await appendAuditKv(kv, stats, auth.authenticated ? auth.user : null, 'cart.publish', slug, 'v' + version);

  const enriched = Object.assign({}, entry, {
    status: stats.cart_overrides[slug].status,
    featured: stats.cart_overrides[slug].featured,
    installs: (stats.cart_installs && stats.cart_installs[slug]) || 0,
    owner_id: stats.cart_overrides[slug].owner_id,
    owner_handle: stats.cart_overrides[slug].owner_handle,
    signed: sigVerified,
    updated_at: nowIso,
  });
  return jsonResp(existing ? 200 : 201, { ok: true, cart: enriched }, request, env);
}

async function handleAdminRoute(request, env, url) {
  const kv = env && env.EMBER_MARKET_KV;
  if (!kv || typeof kv.get !== 'function') {
    return jsonResp(503, { ok: false, error: 'admin storage unavailable (EMBER_MARKET_KV not bound)' }, request, env);
  }
  const auth = await authenticateRequest(request, env);
  if (!auth.authenticated || !auth.user) {
    return jsonResp(401, { ok: false, error: 'authentication required' }, request, env);
  }
  if (auth.user.banned) {
    return jsonResp(403, { ok: false, error: 'account is banned' }, request, env);
  }
  if (auth.user.role !== 'admin') {
    return jsonResp(403, { ok: false, error: 'admin access required' }, request, env);
  }
  if (request.method !== 'GET' && !verifyCsrf(request, auth)) {
    return jsonResp(403, { ok: false, error: 'invalid or missing CSRF token' }, request, env);
  }

  const pathname = url.pathname;

  if (pathname === '/api/v1/admin/stats') {
    if (request.method !== 'GET') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    const catalog = await loadMergedCatalog(env, request.url, true);
    const allCarts = catalog.carts;
    const stats = catalog._stats;
    const userIds = (await kv.get('users:ids', 'json')) || [];
    const users = [];
    for (const uid of userIds) {
      const u = await kv.get('user:' + uid, 'json');
      if (u) users.push(u);
    }
    const topCarts = allCarts
      .slice()
      .sort((a, b) => (b.installs || 0) - (a.installs || 0))
      .slice(0, 10)
      .map((c) => ({ slug: c.slug, title: c.title, installs: c.installs || 0, official: !!c.official, status: c.status }));

    return jsonResp(200, {
      ok: true,
      stats: {
        total_carts: allCarts.length,
        active_carts: allCarts.filter((c) => c.status === 'active').length,
        delisted_carts: allCarts.filter((c) => c.status === 'delisted').length,
        pending_carts: allCarts.filter((c) => c.status === 'pending').length,
        official_carts: allCarts.filter((c) => c.official).length,
        community_carts: allCarts.filter((c) => !c.official).length,
        featured_carts: allCarts.filter((c) => c.featured).length,
        total_installs: stats.total_installs || 0,
        total_publishes: stats.total_publishes || 0,
        total_users: users.length,
        active_users: users.filter((u) => !u.banned).length,
        banned_users: users.filter((u) => u.banned).length,
        admin_users: users.filter((u) => u.role === 'admin').length,
        rate_limit_rejections: stats.rate_limit_rejections || 0,
        runtime_versions: Object.assign({}, stats.runtime_versions || {}),
        top_carts: topCarts,
        recent_audit: (stats.audit_log || []).slice(0, 50),
        providers: getConfiguredProviders(env),
        storage: { mode: 'cloudflare-kv', kv_bound: true, healthy: true },
      },
    }, request, env);
  }

  if (pathname === '/api/v1/admin/carts') {
    if (request.method !== 'GET') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    const catalog = await loadMergedCatalog(env, request.url, true);
    return jsonResp(200, { ok: true, carts: catalog.carts }, request, env);
  }

  if (pathname.startsWith('/api/v1/admin/carts/')) {
    const slug = pathname.slice('/api/v1/admin/carts/'.length);
    if (!isValidSlug(slug)) return jsonResp(400, { ok: false, error: 'invalid slug' }, request, env);
    const catalog = await loadMergedCatalog(env, request.url, true);
    const hit = catalog.carts.find((c) => c.slug === slug);
    const stats = catalog._stats;

    async function removeCart() {
      await kvDelete(kv, 'cart:' + slug);
      await kvDelete(kv, 'icon:' + slug);
      await kvDelete(kv, 'meta:' + slug);
      await kvDelete(kv, 'auth:' + slug);
      const slugs = (await kv.get('index:slugs', 'json')) || [];
      await kv.put('index:slugs', JSON.stringify(slugs.filter((s) => s !== slug)));
      if (!stats.deleted_slugs.includes(slug)) stats.deleted_slugs.push(slug);
      delete stats.cart_overrides[slug];
      await appendAuditKv(kv, stats, auth.user, 'admin.cart.delete', slug, 'removed by admin');
    }

    if (request.method === 'DELETE') {
      if (!hit) return jsonResp(404, { ok: false, error: 'cart not found' }, request, env);
      await removeCart();
      return jsonResp(200, { ok: true, deleted: slug }, request, env);
    }

    if (request.method === 'PATCH') {
      if (!hit) return jsonResp(404, { ok: false, error: 'cart not found' }, request, env);
      let body;
      try { body = await readSmallJson(request); } catch (e) {
        return jsonResp(e.status || 400, { ok: false, error: 'invalid JSON body' }, request, env);
      }
      if (body.action === 'delete') {
        await removeCart();
        return jsonResp(200, { ok: true, deleted: slug }, request, env);
      }
      const cur = stats.cart_overrides[slug] || { status: hit.status || 'active', featured: !!hit.featured };
      const changes = [];
      if (body.status !== undefined) {
        if (!['active', 'delisted', 'pending'].includes(body.status)) {
          return jsonResp(400, { ok: false, error: 'invalid status' }, request, env);
        }
        cur.status = body.status;
        changes.push('status=' + body.status);
      }
      if (body.featured !== undefined) {
        if (typeof body.featured !== 'boolean') {
          return jsonResp(400, { ok: false, error: 'featured must be boolean' }, request, env);
        }
        cur.featured = body.featured;
        changes.push('featured=' + String(body.featured));
      }
      if (!changes.length) {
        return jsonResp(400, { ok: false, error: 'no valid fields to update' }, request, env);
      }
      cur.updated_at = new Date().toISOString();
      stats.cart_overrides[slug] = cur;
      await appendAuditKv(kv, stats, auth.user, 'admin.cart.update', slug, changes.join(', '));
      return jsonResp(200, { ok: true, cart: Object.assign({}, hit, cur) }, request, env);
    }
    return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
  }

  if (pathname === '/api/v1/admin/users') {
    if (request.method !== 'GET') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    const catalog = await loadMergedCatalog(env, request.url, true);
    const countByOwner = {};
    for (const c of catalog.carts) {
      if (c.owner_id) countByOwner[c.owner_id] = (countByOwner[c.owner_id] || 0) + 1;
    }
    const userIds = (await kv.get('users:ids', 'json')) || [];
    const users = [];
    for (const uid of userIds) {
      const u = await kv.get('user:' + uid, 'json');
      if (!u) continue;
      users.push({
        id: u.id,
        handle: u.handle,
        display_name: u.display_name,
        email: u.email || '',
        provider: u.provider,
        role: u.role,
        banned: !!u.banned,
        cart_count: countByOwner[u.id] || 0,
        created_at: u.created_at,
        last_login_at: u.last_login_at,
      });
    }
    return jsonResp(200, { ok: true, users }, request, env);
  }

  if (pathname.startsWith('/api/v1/admin/users/')) {
    if (request.method !== 'PATCH') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    let targetId;
    try { targetId = decodeURIComponent(pathname.slice('/api/v1/admin/users/'.length)); } catch (e) {
      return jsonResp(400, { ok: false, error: 'invalid user id' }, request, env);
    }
    const target = await kv.get('user:' + targetId, 'json');
    if (!target) return jsonResp(404, { ok: false, error: 'user not found' }, request, env);
    let body;
    try { body = await readSmallJson(request); } catch (e) {
      return jsonResp(e.status || 400, { ok: false, error: 'invalid JSON body' }, request, env);
    }
    const changes = [];
    if (body.role !== undefined) {
      if (body.role !== 'admin' && body.role !== 'author') {
        return jsonResp(400, { ok: false, error: 'role must be admin or author' }, request, env);
      }
      if (target.id === auth.user.id && body.role !== 'admin') {
        return jsonResp(400, { ok: false, error: 'cannot demote yourself' }, request, env);
      }
      target.role = body.role;
      changes.push('role=' + body.role);
    }
    if (body.banned !== undefined) {
      if (typeof body.banned !== 'boolean') {
        return jsonResp(400, { ok: false, error: 'banned must be boolean' }, request, env);
      }
      if (target.id === auth.user.id && body.banned === true) {
        return jsonResp(400, { ok: false, error: 'cannot ban yourself' }, request, env);
      }
      target.banned = body.banned;
      if (body.banned) {
        const sids = (await kv.get('user_sessions:' + target.id, 'json')) || [];
        for (const sid of sids) await kvDelete(kv, 'sess:' + sid);
        await kvDelete(kv, 'user_sessions:' + target.id);
      }
      changes.push('banned=' + String(body.banned));
    }
    if (!changes.length) return jsonResp(400, { ok: false, error: 'no valid fields to update' }, request, env);
    await kv.put('user:' + target.id, JSON.stringify(target));
    const stats = await loadStats(kv);
    await appendAuditKv(kv, stats, auth.user, 'admin.user.update', target.id, changes.join(', '));
    return jsonResp(200, {
      ok: true,
      user: {
        id: target.id,
        handle: target.handle,
        display_name: target.display_name,
        email: target.email || '',
        provider: target.provider,
        role: target.role,
        banned: !!target.banned,
      },
    }, request, env);
  }

  if (pathname.startsWith('/api/v1/admin/leaderboards/')) {
    if (request.method !== 'DELETE') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    const rest = pathname.slice('/api/v1/admin/leaderboards/'.length);
    const parts = rest.split('/');
    if (parts.length !== 2 || !isValidSlug(parts[0]) || !/^[a-zA-Z0-9_-]{1,64}$/.test(parts[1])) {
      return jsonResp(400, { ok: false, error: 'invalid leaderboard target' }, request, env);
    }
    const list = (await kv.get('lb:' + parts[0], 'json')) || [];
    const filtered = Array.isArray(list) ? list.filter((e) => e && String(e.id) !== String(parts[1])) : [];
    const removed = Array.isArray(list) && filtered.length < list.length;
    if (removed) await kv.put('lb:' + parts[0], JSON.stringify(filtered));
    const stats = await loadStats(kv);
    await appendAuditKv(kv, stats, auth.user, 'admin.leaderboard.delete', parts[0] + '/' + parts[1], removed ? 'removed' : 'not_found');
    return jsonResp(200, { ok: true, slug: parts[0], entry_id: parts[1], removed }, request, env);
  }

  return jsonResp(404, { ok: false, error: 'unknown admin endpoint' }, request, env);
}

export async function onRequest(context) {
  const { request, env } = context;
  const rawUrl = request.url || '';
  const qPos = rawUrl.indexOf('?');
  const rawPath = qPos >= 0 ? rawUrl.slice(0, qPos) : rawUrl;
  if (rawPath.includes('..') || rawPath.includes('%2e') || rawPath.includes('%2E') ||
      rawPath.includes('%00') || rawPath.includes('\\')) {
    return jsonResp(400, { ok: false, error: 'invalid request path' }, request, env);
  }
  if (request.method === 'OPTIONS') {
    return new Response(null, { status: 204, headers: buildHeaders(request, env) });
  }

  const url = new URL(rawUrl);
  const pathname = url.pathname;
  const kv = env && env.EMBER_MARKET_KV;

  // ---- Auth routes (/api/v1/auth/*) ----
  if (pathname === '/api/v1/auth/providers') {
    if (request.method !== 'GET') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    return jsonResp(200, {
      ok: true,
      providers: getConfiguredProviders(env),
      dev_auth_enabled: String(env && env.EMBER_ALLOW_DEV_AUTH || '') === '1',
      kv_bound: !!(kv && typeof kv.put === 'function'),
    }, request, env);
  }

  if (pathname === '/api/v1/auth/login') {
    if (request.method !== 'GET') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    return handleAuthLogin(request, env, url);
  }

  if (pathname === '/api/v1/auth/callback') {
    if (request.method !== 'GET') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    return handleAuthCallback(request, env, url);
  }

  if (pathname === '/api/v1/auth/me') {
    if (request.method !== 'GET') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    const auth = await authenticateRequest(request, env);
    if (!auth.authenticated || !auth.user || auth.user.banned) {
      return jsonResp(200, { ok: true, authenticated: false, user: null, csrf_token: null }, request, env);
    }
    return jsonResp(200, {
      ok: true,
      authenticated: true,
      user: publicUser(auth.user),
      csrf_token: auth.session.csrf_token,
    }, request, env);
  }

  if (pathname === '/api/v1/auth/logout') {
    if (request.method !== 'POST') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    const auth = await authenticateRequest(request, env);
    if (auth.authenticated) {
      if (!verifyCsrf(request, auth)) {
        return jsonResp(403, { ok: false, error: 'invalid or missing CSRF token' }, request, env);
      }
      if (kv) {
        await kvDelete(kv, 'sess:' + auth.session.sid);
        const stats = await loadStats(kv);
        await appendAuditKv(kv, stats, auth.user, 'auth.logout', auth.user.id, '');
      }
    }
    const secure = isSecureRequest(request);
    return jsonResp(200, { ok: true }, request, env, [
      buildCookie(SESSION_COOKIE, '', { maxAge: 0, httpOnly: true, sameSite: 'Lax', secure }),
      buildCookie(CSRF_COOKIE, '', { maxAge: 0, httpOnly: false, sameSite: 'Lax', secure }),
    ]);
  }

  // ---- My Carts (/api/v1/my-carts, DELETE /api/v1/my-carts/:slug) ----
  if (pathname === '/api/v1/my-carts') {
    if (request.method !== 'GET') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    const auth = await authenticateRequest(request, env);
    if (!auth.authenticated || !auth.user) {
      return jsonResp(401, { ok: false, error: 'authentication required' }, request, env);
    }
    if (auth.user.banned) {
      return jsonResp(403, { ok: false, error: 'account is banned' }, request, env);
    }
    const catalog = await loadMergedCatalog(env, rawUrl, true);
    const mine = catalog.carts.filter((c) => c.owner_id === auth.user.id);
    return jsonResp(200, { ok: true, carts: mine }, request, env);
  }

  if (pathname.startsWith('/api/v1/my-carts/')) {
    if (request.method !== 'DELETE') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    if (!kv || typeof kv.put !== 'function') {
      return jsonResp(503, { ok: false, error: 'market storage is read-only (EMBER_MARKET_KV not bound)' }, request, env);
    }
    const auth = await authenticateRequest(request, env);
    if (!auth.authenticated || !auth.user) {
      return jsonResp(401, { ok: false, error: 'authentication required' }, request, env);
    }
    if (auth.user.banned) {
      return jsonResp(403, { ok: false, error: 'account is banned' }, request, env);
    }
    if (!verifyCsrf(request, auth)) {
      return jsonResp(403, { ok: false, error: 'invalid or missing CSRF token' }, request, env);
    }
    const slug = pathname.slice('/api/v1/my-carts/'.length);
    if (!isValidSlug(slug)) return jsonResp(400, { ok: false, error: 'invalid slug' }, request, env);
    const catalog = await loadMergedCatalog(env, rawUrl, true);
    const hit = catalog.carts.find((c) => c.slug === slug);
    if (!hit) return jsonResp(404, { ok: false, error: 'cart not found' }, request, env);
    if (hit.owner_id !== auth.user.id && auth.user.role !== 'admin') {
      return jsonResp(403, { ok: false, error: 'forbidden: you do not own this cart' }, request, env);
    }
    if ((hit.official || hit.kind === 'bootloader') && auth.user.role !== 'admin') {
      return jsonResp(403, { ok: false, error: 'official or bootloader carts can only be removed by an admin' }, request, env);
    }
    const stats = await loadStats(kv);
    await kvDelete(kv, 'meta:' + slug);
    await kvDelete(kv, 'src:' + slug);
    await kvDelete(kv, 'icon:' + slug);
    await kvDelete(kv, 'auth:' + slug);
    const slugs = (await kv.get('index:slugs', 'json')) || [];
    await kv.put('index:slugs', JSON.stringify(slugs.filter((s) => s !== slug)));
    if (!stats.deleted_slugs.includes(slug)) stats.deleted_slugs.push(slug);
    delete stats.cart_overrides[slug];
    await appendAuditKv(kv, stats, auth.user, 'author.cart.delete', slug, 'removed by owner');
    return jsonResp(200, { ok: true, deleted: slug }, request, env);
  }

  // ---- Telemetry (/api/v1/telemetry/install) ----
  if (pathname === '/api/v1/telemetry/install') {
    if (request.method !== 'POST') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    if (!kv || typeof kv.put !== 'function') {
      return jsonResp(200, { ok: true, persisted: false }, request, env);
    }
    const stats = await loadStats(kv);
    const ip = request.headers.get('cf-connecting-ip') || 'unknown';
    if (!(await checkRateLimit(kv, stats, 'rl:tel:' + ip))) {
      return jsonResp(429, { ok: false, error: 'rate limit exceeded' }, request, env);
    }
    let body;
    try { body = await readSmallJson(request); } catch (e) {
      return jsonResp(e.status || 400, { ok: false, error: 'invalid JSON body' }, request, env);
    }
    if (!body || !isValidSlug(body.slug)) {
      return jsonResp(400, { ok: false, error: 'invalid slug' }, request, env);
    }
    stats.total_installs = (stats.total_installs || 0) + 1;
    stats.cart_installs[body.slug] = (stats.cart_installs[body.slug] || 0) + 1;
    const rv = sanitizeRuntimeHeader(body.runtime_version || request.headers.get('x-ember-runtime') || '');
    if (rv) stats.runtime_versions[rv] = (stats.runtime_versions[rv] || 0) + 1;
    await saveStats(kv, stats);
    return jsonResp(200, { ok: true, persisted: true }, request, env);
  }

  // ---- Admin routes (/api/v1/admin/*) ----
  if (pathname.startsWith('/api/v1/admin/')) {
    return handleAdminRoute(request, env, url);
  }

  // ---- Public Catalog & Publish ----
  if (pathname === '/api/v1/index.json' || pathname === '/api/v1/carts') {
    if (request.method === 'POST' && pathname === '/api/v1/carts') {
      return handlePostCart(request, env);
    }
    if (request.method !== 'GET') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    const catalog = await loadMergedCatalog(env, rawUrl, false);
    const rv = sanitizeRuntimeHeader(request.headers.get('x-ember-runtime') || '');
    if (rv && kv && typeof kv.put === 'function') {
      const stats = catalog._stats;
      stats.runtime_versions[rv] = (stats.runtime_versions[rv] || 0) + 1;
      await saveStats(kv, stats);
    }
    let carts = catalog.carts;
    const tag = url.searchParams.get('tag');
    const kind = url.searchParams.get('kind');
    const q = url.searchParams.get('q');
    if (tag) carts = carts.filter((c) => c.tag === tag.toUpperCase());
    if (kind) carts = carts.filter((c) => c.kind === kind);
    if (q) {
      const ql = q.toLowerCase();
      carts = carts.filter((c) =>
        c.slug.toLowerCase().includes(ql) ||
        c.title.toLowerCase().includes(ql) ||
        c.author.toLowerCase().includes(ql) ||
        c.summary.toLowerCase().includes(ql)
      );
    }
    return jsonResp(200, {
      format: catalog.format,
      api_version: catalog.api_version,
      generated_at: catalog.generated_at,
      latest_runtime: catalog.latest_runtime,
      official_pubkeys: catalog.official_pubkeys,
      carts,
    }, request, env);
  }

  if (pathname.startsWith('/api/v1/carts/')) {
    if (request.method !== 'GET') return jsonResp(405, { ok: false, error: 'method not allowed' }, request, env);
    const rest = pathname.slice('/api/v1/carts/'.length);

    if (rest.endsWith('.json') && !rest.includes('/')) {
      const slug = rest.slice(0, -5);
      if (!isValidSlug(slug)) return jsonResp(400, { ok: false, error: 'invalid slug' }, request, env);
      const catalog = await loadMergedCatalog(env, rawUrl, false);
      const hit = catalog.carts.find((c) => c.slug === slug);
      if (!hit) return jsonResp(404, { ok: false, error: 'cart not found' }, request, env);
      return jsonResp(200, { ok: true, cart: hit }, request, env);
    }

    const parts = rest.split('/');
    if (parts.length === 2 && (parts[1] === 'cart.ember' || parts[1] === 'icon.bmp')) {
      const slug = parts[0];
      if (!isValidSlug(slug)) return jsonResp(400, { ok: false, error: 'invalid slug' }, request, env);
      const stats = await loadStats(kv);
      const ovr = stats.cart_overrides[slug] || {};
      if ((stats.deleted_slugs || []).includes(slug) || (ovr.status && ovr.status !== 'active')) {
        return jsonResp(404, { ok: false, error: 'cart not found' }, request, env);
      }

      async function trackInstall() {
        if (parts[1] === 'cart.ember' && kv && typeof kv.put === 'function') {
          stats.total_installs = (stats.total_installs || 0) + 1;
          stats.cart_installs[slug] = (stats.cart_installs[slug] || 0) + 1;
          const rv = sanitizeRuntimeHeader(request.headers.get('x-ember-runtime') || '');
          if (rv) stats.runtime_versions[rv] = (stats.runtime_versions[rv] || 0) + 1;
          await saveStats(kv, stats);
        }
      }

      if (kv && typeof kv.get === 'function') {
        if (parts[1] === 'cart.ember') {
          const src = await kv.get('cart:' + slug, 'text');
          if (src !== null) {
            await trackInstall();
            return bytesResp(200, enc.encode(src), 'text/plain; charset=utf-8', request, env);
          }
        } else {
          const ab = await kv.get('icon:' + slug, 'arrayBuffer');
          if (ab !== null) return bytesResp(200, new Uint8Array(ab), 'image/bmp', request, env);
        }
      }
      const asset = await loadStaticAsset(env, rawUrl, '/api/v1/carts/' + slug + '/' + parts[1]);
      if (asset) {
        await trackInstall();
        const buf = new Uint8Array(await asset.arrayBuffer());
        const ctype = parts[1] === 'icon.bmp' ? 'image/bmp' : 'text/plain; charset=utf-8';
        return bytesResp(200, buf, ctype, request, env);
      }
      return jsonResp(404, { ok: false, error: 'asset not found' }, request, env);
    }
    return jsonResp(400, { ok: false, error: 'invalid cart route' }, request, env);
  }

  return jsonResp(404, { ok: false, error: 'unknown market endpoint' }, request, env);
}
