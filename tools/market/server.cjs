#!/usr/bin/env node
// tools/market/server.cjs - Zero-dependency Node HTTP reference server for Ember Pocket Cart Market API v1.
// Implements SSO OAuth2/OIDC+PKCE auth (/api/v1/auth/*), authenticated publishing (/api/v1/carts, /api/v1/my-carts),
// telemetry (/api/v1/telemetry/install), and Admin Panel API (/api/v1/admin/*) with Ed25519 verification,
// SHA-256 checks, 24x24 BMP validation, anti-rollback (409), anti-hijack/ownership (403), CSRF protection,
// unsigned bootloader rejection (403), body cap (413), path traversal guards (400), CORS, and rate limiting (429).
'use strict';

const fs = require('fs');
const http = require('http');
const path = require('path');
const M = require('./crypto.cjs');
const { loadCatalogFromDir, buildEnvelope } = require('./build_index.cjs');
const { createAuthAdmin } = require('./auth_admin.cjs');
const { createLeaderboardStore } = require('./leaderboards.cjs');
const R = require('./rules.cjs');
const AG = require('./agent_grants.cjs');
const aiReviewer = require('./ai_reviewer.cjs');

const DEFAULT_MAX_BODY_BYTES = 1572864; // 1.5 MiB
const DEFAULT_SMALL_BODY_BYTES = 65536; // 64 KiB for JSON admin/telemetry requests
const DEFAULT_SOCKET_TIMEOUT_MS = 15000;
const DEFAULT_RATE_MAX = 10;
const DEFAULT_RATE_WINDOW_MS = 60000;
const STAR_RATE_MULTIPLIER = 3; // star toggles allow 3x the publish rate budget per user (30/min by default)

const MIME_BY_EXT = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'application/javascript; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.json': 'application/json; charset=utf-8',
  '.ember': 'text/plain; charset=utf-8',
  '.bmp': 'image/bmp',
  '.png': 'image/png',
  '.svg': 'image/svg+xml',
  '.txt': 'text/plain; charset=utf-8',
  '.mjs': 'application/javascript; charset=utf-8',
  '.wasm': 'application/wasm',
  '.md': 'text/markdown; charset=utf-8',
  '.webmanifest': 'application/manifest+json',
};

function atomicWriteFile(destPath, data) {
  const dir = path.dirname(destPath);
  const tmp = path.join(dir, '.' + path.basename(destPath) + '.' + process.pid + '.' + Date.now() + '.tmp');
  fs.writeFileSync(tmp, data);
  fs.renameSync(tmp, destPath);
}

function readBoundedBody(req, maxBytes) {
  return new Promise((resolve, reject) => {
    const chunks = [];
    let total = 0;
    let settled = false;
    if (Number(req.headers['content-length']) > maxBytes) {
      settled = true;
      req.resume();
      reject(Object.assign(new Error('request body too large'), { status: 413 }));
      return;
    }
    req.on('data', (chunk) => {
      if (settled) return;
      total += chunk.length;
      if (total > maxBytes) {
        settled = true;
        const err = new Error('request body too large');
        err.status = 413;
        reject(err);
        req.resume();
        return;
      }
      chunks.push(chunk);
    });
    req.on('end', () => {
      if (settled) return;
      settled = true;
      resolve(Buffer.concat(chunks, total));
    });
    req.on('error', (err) => {
      if (settled) return;
      settled = true;
      err.status = 400;
      reject(err);
    });
  });
}

function createMarketServer(opts) {
  const options = opts || {};
  const cartsDir = path.resolve(options.cartsDir || 'market/carts');
  fs.mkdirSync(cartsDir, { recursive: true });
  const cartsRootCanon = fs.realpathSync(cartsDir);

  const officialPubKeys = Array.isArray(options.officialPubKeys)
    ? options.officialPubKeys.slice()
    : M.OFFICIAL_PUBKEYS.slice();
  const latestRuntime = options.latestRuntime || {
    version: M.RUNTIME_VERSION_STR,
    version_code: M.RUNTIME_VERSION_CODE,
    url: M.RUNTIME_URL,
  };
  const staticWebDir = options.staticWebDir ? fs.realpathSync(path.resolve(options.staticWebDir)) : null;
  const maxBodyBytes = options.maxBodyBytes || DEFAULT_MAX_BODY_BYTES;
  const rateMax = options.rateLimitMax === undefined ? DEFAULT_RATE_MAX : options.rateLimitMax;
  const rateWindowMs = options.rateLimitWindowMs || DEFAULT_RATE_WINDOW_MS;
  const socketTimeoutMs = options.socketTimeoutMs || DEFAULT_SOCKET_TIMEOUT_MS;
  const envCfg = options.env || process.env;
  // Publishing needs a signed-in session or a valid official signature. This opt-in lifts that for a private test host only.
  const allowAnonPublish = options.allowAnonPublish !== undefined
    ? !!options.allowAnonPublish
    : (String(envCfg.EMBER_ALLOW_ANON_PUBLISH || '') === '1');
  const openaiApiKey = options.openaiApiKey !== undefined
    ? String(options.openaiApiKey || '')
    : String(envCfg.EMBER_OPENAI_API_KEY || '');
  const openaiBaseUrl = options.openaiBaseUrl !== undefined
    ? String(options.openaiBaseUrl || aiReviewer.DEFAULT_BASE_URL)
    : String(envCfg.EMBER_OPENAI_BASE_URL || aiReviewer.DEFAULT_BASE_URL);
  const openaiModel = options.openaiModel !== undefined
    ? String(options.openaiModel || aiReviewer.DEFAULT_MODEL)
    : String(envCfg.EMBER_OPENAI_MODEL || aiReviewer.DEFAULT_MODEL);
  const aiReviewMode = aiReviewer.normalizeMode(
    options.aiReviewMode !== undefined ? options.aiReviewMode : envCfg.EMBER_AI_REVIEW_MODE,
    !!openaiApiKey
  );
  const aiUseModeration = options.aiUseModeration !== undefined
    ? !!options.aiUseModeration
    : (envCfg.EMBER_OPENAI_USE_MODERATION !== undefined
      ? String(envCfg.EMBER_OPENAI_USE_MODERATION) === '1'
      : undefined);
  const approvalQueueEnabled = options.approvalQueue !== undefined
    ? !!options.approvalQueue
    : (envCfg.EMBER_APPROVAL_QUEUE !== undefined
      ? String(envCfg.EMBER_APPROVAL_QUEUE) === '1'
      : !!openaiApiKey);
  const aiFetchFn = options.aiFetchFn || options.fetchFn;
  const aiVerdictCache = new Map();
  const aiDailyQuota = new Map(); // sender:YYYY-MM-DD -> count
  const aiDailyAllMax = Number.isInteger(Number(envCfg.EMBER_AI_DAILY_MAX)) && Number(envCfg.EMBER_AI_DAILY_MAX) > 0
    ? Number(envCfg.EMBER_AI_DAILY_MAX) : M.AI_DAILY_ALL_DEFAULT;
  const maxCommunityCarts = Number.isInteger(Number(envCfg.EMBER_MAX_COMMUNITY_CARTS)) && Number(envCfg.EMBER_MAX_COMMUNITY_CARTS) > 0
    ? Math.min(1000, Number(envCfg.EMBER_MAX_COMMUNITY_CARTS)) : M.MAX_COMMUNITY_CARTS_DEFAULT;

  const newAuthorCarts = Number.isInteger(Number(envCfg.EMBER_NEW_AUTHOR_CARTS || NaN)) ? Number(envCfg.EMBER_NEW_AUTHOR_CARTS) : R.NEW_ACCOUNT_CARTS;

  // Paid reviews per day: a sender (account or address) and the whole Market each have a count.
  function checkAiDailyQuota(uid) {
    if (!uid) return true;
    const day = new Date().toISOString().slice(0, 10);
    for (const k of Array.from(aiDailyQuota.keys())) if (!k.endsWith(':' + day)) aiDailyQuota.delete(k);
    const k = uid + ':' + day;
    const allKey = '*all*:' + day;
    const cnt = aiDailyQuota.get(k) || 0;
    const all = aiDailyQuota.get(allKey) || 0;
    if (cnt >= M.AI_DAILY_PER_SENDER || all >= aiDailyAllMax) return false;
    aiDailyQuota.set(k, cnt + 1);
    aiDailyQuota.set(allKey, all + 1);
    return true;
  }

  async function runCartAiReview(entry, sourceText, skipCache) {
    const pre = aiReviewer.sanitizeEmberSource(sourceText);
    const cacheKey = aiReviewer.normalizeMode(aiReviewMode, !!openaiApiKey) + ':' + openaiModel + ':' +
      M.sha256Hex(JSON.stringify([entry.slug, entry.title, entry.author, entry.summary || '', entry.changelog || '', entry.sha256]));
    if (!skipCache && aiVerdictCache.has(cacheKey)) {
      return aiVerdictCache.get(cacheKey);
    }
    const report = await aiReviewer.reviewSubmission(entry, sourceText, {
      apiKey: openaiApiKey,
      baseUrl: openaiBaseUrl,
      model: openaiModel,
      mode: aiReviewMode,
      useModeration: aiUseModeration,
      fetchFn: aiFetchFn,
    });
    if (!report.natives) report.natives = pre.natives;
    if (!report.llm || !report.llm.error) {
      aiVerdictCache.set(cacheKey, report);
      if (aiVerdictCache.size > 256) {
        const firstKey = aiVerdictCache.keys().next().value;
        aiVerdictCache.delete(firstKey);
      }
    }
    return report;
  }

  const aa = createAuthAdmin({
    env: options.env || process.env,
    statePath: options.statePath !== undefined ? options.statePath : path.join(cartsRootCanon, '.market_state.json'),
    sessionSecret: options.sessionSecret,
    fetchFn: options.fetchFn,
    oauthExchange: options.oauthExchange,
    allowDevAuth: options.allowDevAuth,
    adminEmails: options.adminEmails,
    adminSubs: options.adminSubs,
    allowedOrigins: options.allowedOrigins,
  });
  const leaderboards = createLeaderboardStore({
    dataDir: options.leaderboardsDir === null
      ? null
      : (options.leaderboardsDir || path.join(cartsRootCanon, '.leaderboards')),
    rateLimitIpMax: options.lbRateLimitIpMax,
    rateLimitTagMax: options.lbRateLimitTagMax,
    rateLimitWindowMs: options.lbRateLimitWindowMs,
  });

  const rateBuckets = new Map(); // key -> [timestamps]

  function baseHeaders(req, extra) {
    const allowedOrigin = aa.isOriginAllowed(req);
    const hdrs = {
      'Access-Control-Allow-Origin': allowedOrigin || '*',
      'Access-Control-Allow-Methods': 'GET, POST, PATCH, DELETE, OPTIONS',
      'Access-Control-Allow-Headers': 'Content-Type, X-Publish-Token, X-CSRF-Token, X-Ember-Runtime',
      'X-Content-Type-Options': 'nosniff',
    };
    if (allowedOrigin) {
      hdrs['Access-Control-Allow-Credentials'] = 'true';
      hdrs['Vary'] = 'Origin';
    }
    return Object.assign(hdrs, extra || {});
  }

  function sendJson(req, res, status, obj, extraHeaders) {
    const body = Buffer.from(JSON.stringify(obj) + '\n', 'utf8');
    res.writeHead(status, baseHeaders(req, Object.assign({
      'Content-Type': 'application/json; charset=utf-8',
      'Content-Length': String(body.length),
      'Cache-Control': 'no-store',
    }, extraHeaders || {})));
    res.end(body);
  }

  function sendBytes(req, res, status, buf, contentType) {
    res.writeHead(status, baseHeaders(req, {
      'Content-Type': contentType,
      'Content-Length': String(buf.length),
      'Cache-Control': 'no-store',
    }));
    res.end(buf);
  }

  function sendRedirect(req, res, location, cookies) {
    const extra = { Location: location, 'Cache-Control': 'no-store' };
    if (cookies && cookies.length) extra['Set-Cookie'] = cookies;
    res.writeHead(302, baseHeaders(req, extra));
    res.end();
  }

  function checkRateLimitKey(key, maxOverride) {
    const limit = maxOverride || rateMax;
    if (rateMax <= 0) return true;
    const now = Date.now();
    const list = (rateBuckets.get(key) || []).filter((t) => now - t < rateWindowMs);
    if (list.length >= limit) {
      rateBuckets.set(key, list);
      aa.recordRateLimitRejection();
      return false;
    }
    list.push(now);
    rateBuckets.set(key, list);
    return true;
  }

  function safeSlugDir(slug) {
    if (!M.isValidSlug(slug)) return null;
    const target = path.resolve(cartsRootCanon, slug);
    if (!target.startsWith(cartsRootCanon + path.sep)) return null;
    if (fs.existsSync(target)) {
      const real = fs.realpathSync(target);
      if (!real.startsWith(cartsRootCanon + path.sep)) return null;
      return real;
    }
    return target;
  }

  // The files of one cart, by name (a cart folder holds nothing else), and then the empty folder.
  function removeSlugFiles(slugDir) {
    for (const f of ['cart.ember', 'icon.bmp', 'meta.json', '.publish_auth.json']) {
      try { fs.unlinkSync(path.join(slugDir, f)); } catch (e) { /* not there */ }
    }
    try { fs.rmdirSync(slugDir); } catch (e) { /* not empty or gone */ }
  }

  function readAuthMeta(slugDir) {
    const p = path.join(slugDir, '.publish_auth.json');
    if (!fs.existsSync(p)) return {};
    try { return JSON.parse(fs.readFileSync(p, 'utf8')); } catch (e) { return {}; }
  }

  function enrichCartEntry(entry) {
    const slugDir = safeSlugDir(entry.slug);
    const authMeta = (slugDir && fs.existsSync(slugDir)) ? readAuthMeta(slugDir) : {};
    const ovr = aa.getCartOverride(entry.slug);
    const status = ovr.status || 'active';
    const featured = !!ovr.featured;
    const ownerId = ovr.owner_id || authMeta.owner_id || '';
    const ownerHandle = ovr.owner_handle || authMeta.owner_handle || '';
    const installs = (aa.state.stats.cart_installs && aa.state.stats.cart_installs[entry.slug]) || 0;
    return Object.assign({}, entry, {
      shell: entry.shell === 'plus' ? 'plus' : 'pocket',
      status,
      featured,
      installs,
      star_count: aa.starCount(entry.slug),
      owner_id: ownerId,
      owner_handle: ownerHandle,
      decided_by: ovr.decided_by || '',
      signed: !!(entry.pubkey && entry.signature),
      review_status: ovr.review_status || (status === 'active' ? 'approved' : status),
      review_note: ovr.review_note || '',
      ai_review: ovr.ai_review || null,
      updated_at: ovr.updated_at || authMeta.updated_at || '',
    });
  }

  function loadCatalogAll() {
    const loaded = loadCatalogFromDir(cartsRootCanon, officialPubKeys);
    return loaded
      .filter((x) => !aa.isCartDeleted(x.entry.slug))
      .map((x) => Object.assign({}, x, { entry: enrichCartEntry(x.entry) }));
  }

  // Optional viewer identity for GET responses: only a valid, non-banned session marks starred_by_me.
  function viewerOf(req) {
    const auth = aa.authenticateRequest(req);
    return (auth.authenticated && auth.user && !auth.user.banned) ? auth.user : null;
  }

  function withViewer(entry, viewer) {
    return Object.assign({}, entry, { starred_by_me: !!(viewer && aa.isStarredBy(entry.slug, viewer.id)) });
  }

  // POST/DELETE /api/v1/carts/:slug/star - auth + CSRF required, one star per user, idempotent, rate limited per user.
  function handleStar(req, res, slug) {
    const auth = aa.authenticateRequest(req);
    if (!auth.authenticated || !auth.user) {
      return sendJson(req, res, 401, { ok: false, error: 'authentication required' });
    }
    if (auth.user.banned) {
      return sendJson(req, res, 403, { ok: false, error: 'account is banned' });
    }
    if (!aa.verifyCsrf(req, auth)) {
      return sendJson(req, res, 403, { ok: false, error: 'invalid or missing CSRF token' });
    }
    if (!M.isValidSlug(slug)) return sendJson(req, res, 400, { ok: false, error: 'invalid slug' });
    if (!checkRateLimitKey('star:' + auth.user.id, rateMax * STAR_RATE_MULTIPLIER)) {
      return sendJson(req, res, 429, { ok: false, error: 'rate limit exceeded' });
    }
    const hit = loadCatalogPublic().find((x) => x.entry.slug === slug);
    if (!hit) return sendJson(req, res, 404, { ok: false, error: 'cart not found' });
    if (hit.entry.kind === 'bootloader') {
      return sendJson(req, res, 400, { ok: false, error: 'bootloader releases cannot be starred' });
    }
    const on = req.method === 'POST';
    const changed = aa.setStar(slug, auth.user.id, on);
    return sendJson(req, res, 200, { ok: true, slug, starred: on, changed, star_count: aa.starCount(slug) });
  }

  function loadCatalogPublic() {
    return loadCatalogAll().filter((x) => x.entry.status === 'active').map((x) => Object.assign({}, x, { entry: M.publicCart(x.entry) }));
  }

  function serveStatic(req, res, pathname) {
    if (!staticWebDir) return sendJson(req, res, 404, { ok: false, error: 'not found' });
    let rel = pathname === '/' ? 'index.html' : pathname.replace(/^\/+/, '');
    if (rel === 'admin' || rel === 'admin/') rel = 'admin/index.html';
    else if (rel.endsWith('/')) rel += 'index.html';
    if (rel.includes('\0') || rel.includes('..') || rel.includes('\\')) {
      return sendJson(req, res, 400, { ok: false, error: 'bad path' });
    }
    const candidate = path.resolve(staticWebDir, rel);
    if (candidate !== staticWebDir && !candidate.startsWith(staticWebDir + path.sep)) {
      return sendJson(req, res, 400, { ok: false, error: 'bad path' });
    }
    let found = candidate;
    // as on Pages: /agent/login is agent/login.html
    if ((!fs.existsSync(found) || !fs.statSync(found).isFile()) && !pathname.endsWith('/') && fs.existsSync(candidate + '.html')) found = candidate + '.html';
    if (!fs.existsSync(found) || !fs.statSync(found).isFile()) {
      return sendJson(req, res, 404, { ok: false, error: 'not found' });
    }
    const real = fs.realpathSync(found);
    if (!real.startsWith(staticWebDir + path.sep)) {
      return sendJson(req, res, 403, { ok: false, error: 'forbidden' });
    }
    const ext = path.extname(real).toLowerCase();
    const buf = fs.readFileSync(real);
    // the page where a person says yes to an agent may not be shown inside another page (as the admin pages, tools/build_pages_site.sh)
    const framed = /^agent\/login(\.html)?$/.test(rel) ? { 'X-Frame-Options': 'DENY', 'Content-Security-Policy': "frame-ancestors 'none'" } : {};
    res.writeHead(200, baseHeaders(req, Object.assign({
      'Content-Type': MIME_BY_EXT[ext] || 'application/octet-stream',
      'Content-Length': String(buf.length),
    }, framed)));
    res.end(buf);
  }

  function requireAdmin(req, res, requireCsrf) {
    const auth = aa.authenticateRequest(req);
    if (!auth.authenticated || !auth.user) {
      sendJson(req, res, 401, { ok: false, error: 'authentication required' });
      return null;
    }
    if (auth.user.banned) {
      sendJson(req, res, 403, { ok: false, error: 'account is banned' });
      return null;
    }
    if (auth.user.role !== 'admin') {
      sendJson(req, res, 403, { ok: false, error: 'admin access required' });
      return null;
    }
    if (requireCsrf && !aa.verifyCsrf(req, auth)) {
      sendJson(req, res, 403, { ok: false, error: 'invalid or missing CSRF token' });
      return null;
    }
    return auth;
  }

  async function readJsonSmall(req) {
    const buf = await readBoundedBody(req, DEFAULT_SMALL_BODY_BYTES);
    if (!buf.length) return {};
    return JSON.parse(buf.toString('utf8'));
  }

  // a setting: a whole number from 0 up; empty, text and negative numbers keep the default
  const agentSetting = (v, dflt) => { if (v === undefined || v === '') return dflt; const n = Number(v); return Number.isInteger(n) && n >= 0 ? n : dflt; };
  // ---- Agent passes (rules in agent_grants.cjs, shared with the Pages Functions); the store is this process's memory ----
  const agentStore = new Map();   // key -> { value, until }
  const agentRates = AG.makeLimiter();   // tables of their own: no other traffic can push an agent limit out
  const agentIo = {
    now: () => Date.now(),
    get: async (key) => { const e = agentStore.get(key); if (!e) return null; if (e.until <= Date.now()) { agentStore.delete(key); return null; } return JSON.parse(e.value); },
    put: async (key, obj, ttl) => { agentStore.set(key, { value: JSON.stringify(obj), until: Date.now() + ttl * 1000 }); },
    del: async (key) => { agentStore.delete(key); },
    list: async (prefix) => { const out = []; for (const [k, e] of agentStore) if (k.startsWith(prefix) && e.until > Date.now()) out.push(JSON.parse(e.value)); return out; },
    limit: (key, max, windowMs) => agentRates(key, max, windowMs),
    mayWrite: async () => true,
    config: { perDay: agentSetting(envCfg.EMBER_AGENT_CODES_PER_DAY, 90), perHome: agentSetting(envCfg.EMBER_AGENT_CODES_PER_HOME, 12) },
    slugState: async (slug, userId) => {
      const x = loadCatalogAll().find((c) => c && c.entry && c.entry.slug === slug);
      const hit = x && x.entry;
      if (!hit) return R.isKeptName(slug) ? 'others' : 'free';   // a name kept for the site is not free
      return !hit.official && hit.owner_id && hit.owner_id === userId ? 'yours' : 'others';
    },
  };
  // a pass that may publish: the account it belongs to (never an administrator) and the one game it names
  async function agentPassOf(req) {
    const h = String((req.headers && req.headers.authorization) || '');
    if (!/^Bearer\s/i.test(h)) return null;
    const v = await AG.verify(agentIo, h.replace(/^Bearer\s+/i, '').trim(), R.senderOf((req.socket && req.socket.remoteAddress) || 'unknown'));
    if (!v.ok) return { error: v };
    const user = aa.state.users[v.pass.user_id];
    if (!user || user.banned) return { error: { status: 403, error: 'account not allowed to publish' } };
    if (user.sessions_revoked_at && v.pass.created < user.sessions_revoked_at) return { error: { status: 401, error: 'invalid, ended or expired agent pass' } };
    return { user: Object.assign({}, user, { role: 'author' }), pass: v.pass };
  }
  async function handleAgentRoute(req, res, pathname) {
    const send = (r) => sendJson(req, res, r.status, r.ok ? Object.assign({ ok: true }, r.body) : { ok: false, error: r.error });
    const rest = pathname.slice('/api/v1/agent/'.length);
    let body = {};
    if (req.method === 'POST') {
      try { body = await readJsonSmall(req); } catch (e) { return sendJson(req, res, 400, { ok: false, error: 'invalid JSON body' }); }
    }
    const ip = (req.socket && req.socket.remoteAddress) || 'unknown';
    const signedIn = (needCsrf) => {
      const auth = aa.authenticateRequest(req);
      if (!auth.authenticated || !auth.user) { sendJson(req, res, 401, { ok: false, error: 'sign in first' }); return null; }
      if (auth.user.banned) { sendJson(req, res, 403, { ok: false, error: 'account is banned' }); return null; }
      if (needCsrf && !aa.verifyCsrf(req, auth)) { sendJson(req, res, 403, { ok: false, error: 'invalid or missing CSRF token' }); return null; }
      return auth;
    };
    // the kit asks for a code and for the answer, not a page: a browser always says where a page comes from (Origin), a program does not
    if ((rest === 'device' || rest === 'token') && req.method === 'POST' && req.headers && req.headers.origin) return sendJson(req, res, 403, { ok: false, error: 'codes are asked for by a program, not by a web page' });
    if (rest === 'device' && req.method === 'POST') return send(await AG.start(agentIo, { slug: body.slug, secretHash: body.secret_hash, sender: R.senderOf(ip), home: R.homeOf(ip) }));
    if (rest === 'token' && req.method === 'POST') return send(await AG.poll(agentIo, { deviceCode: body.device_code, sender: R.senderOf(ip) }));
    if (rest === 'device/lookup' && req.method === 'POST') {
      const a = signedIn(true); if (!a) return;
      return send(await AG.lookup(agentIo, { code: body.user_code, userId: a.user.id, handle: a.user.handle || a.user.name || '' }));
    }
    if (rest === 'device/decide' && req.method === 'POST') {
      const a = signedIn(true); if (!a) return;
      if (typeof body.approve !== 'boolean') return sendJson(req, res, 400, { ok: false, error: 'approve must be true or false' });
      return send(await AG.decide(agentIo, { code: body.user_code, userId: a.user.id, handle: a.user.handle || a.user.name || '', approve: body.approve }));
    }
    if (rest === 'passes' && req.method === 'GET') {
      const a = signedIn(false); if (!a) return;
      return send(await AG.list(agentIo, { userId: a.user.id }));
    }
    if (rest.startsWith('passes/') && req.method === 'DELETE') {
      const a = signedIn(true); if (!a) return;
      return send(await AG.revoke(agentIo, { userId: a.user.id, id: rest.slice('passes/'.length) }));
    }
    return sendJson(req, res, 404, { ok: false, error: 'unknown agent endpoint' });
  }

  async function handlePostCart(req, res) {
    const ip = (req.socket && req.socket.remoteAddress) || 'unknown';
    const pass = await agentPassOf(req);
    if (pass && pass.error) return sendJson(req, res, pass.error.status, { ok: false, error: pass.error.error });
    const auth = pass ? { hasCookie: false, authenticated: true, user: pass.user, session: null, agentPass: pass.pass } : aa.authenticateRequest(req);
    if (auth.hasCookie && !auth.authenticated) {
      return sendJson(req, res, 401, { ok: false, error: auth.error || 'invalid session' });
    }
    if (auth.authenticated) {
      if (!auth.agentPass && !aa.verifyCsrf(req, auth)) {
        return sendJson(req, res, 403, { ok: false, error: 'invalid or missing CSRF token' });
      }
      if (auth.user.banned) {
        return sendJson(req, res, 403, { ok: false, error: 'user is banned' });
      }
    }

    if (!checkRateLimitKey('ip:' + ip)) {
      return sendJson(req, res, 429, { ok: false, error: 'rate limit exceeded' });
    }
    if (auth.authenticated && !checkRateLimitKey('user:' + auth.user.id)) {
      return sendJson(req, res, 429, { ok: false, error: 'user rate limit exceeded' });
    }

    let bodyBuf;
    try {
      bodyBuf = await readBoundedBody(req, maxBodyBytes);
    } catch (e) {
      return sendJson(req, res, e.status || 400, { ok: false, error: e.message || 'bad body' });
    }

    let payload;
    try {
      payload = JSON.parse(bodyBuf.toString('utf8'));
    } catch (e) {
      return sendJson(req, res, 400, { ok: false, error: 'invalid JSON body' });
    }

    if (!payload || typeof payload !== 'object' || typeof payload.source !== 'string') {
      return sendJson(req, res, 400, { ok: false, error: 'missing cart source string' });
    }

    if (!auth.authenticated && !allowAnonPublish && !(payload.pubkey && payload.signature)) {
      return sendJson(req, res, 401, { ok: false, error: 'sign in to publish' });
    }
    if (auth.agentPass && (payload.slug !== auth.agentPass.slug || (payload.kind !== undefined && payload.kind !== 'game') || payload.pubkey || payload.signature || payload.meta_signature || payload.official)) {
      return sendJson(req, res, 403, { ok: false, error: 'this agent pass may publish only the game "' + auth.agentPass.slug + '", as a game' });
    }

    const sourceBuf = Buffer.from(payload.source, 'utf8');
    let iconBuf = null;
    if (payload.icon_bmp_base64 !== undefined && payload.icon_bmp_base64 !== null && payload.icon_bmp_base64 !== '') {
      if (typeof payload.icon_bmp_base64 !== 'string') {
        return sendJson(req, res, 400, { ok: false, error: 'icon_bmp_base64 must be a base64 string' });
      }
      iconBuf = Buffer.from(payload.icon_bmp_base64, 'base64');
    }

    // Default author from authenticated user if omitted
    const normalizedRaw = Object.assign({}, payload);
    if (!normalizedRaw.author && auth.authenticated) {
      normalizedRaw.author = auth.user.handle;
    }

    const check = M.validateAndNormalizeEntry(normalizedRaw, sourceBuf, iconBuf, officialPubKeys);
    if (!check.ok) {
      return sendJson(req, res, check.status || 400, { ok: false, error: check.error });
    }
    const shellCheck = R.resolveShell(payload.shell, payload.source);
    if (!shellCheck.ok) {
      return sendJson(req, res, shellCheck.status || 400, { ok: false, error: shellCheck.error });
    }
    const shaderCheck = R.checkShaders(payload.source);
    if (!shaderCheck.ok) return sendJson(req, res, 400, { ok: false, error: shaderCheck.error });
    const boardCheck = R.checkBoards(payload.slug, payload.source);
    if (!boardCheck.ok) return sendJson(req, res, 400, { ok: false, error: boardCheck.error });

    const entry = check.entry;
    entry.shell = shellCheck.shell;
    if (boardCheck.boards.length) entry.boards = boardCheck.boards;
    if (!auth.authenticated && !allowAnonPublish && !entry.official) {
      return sendJson(req, res, 401, { ok: false, error: 'sign in to publish' });
    }
    // An official signature alone covers the cart and its numbers, not the words around it: without an administrator's session the
    // release must also carry the second signature over title, author, tag, summary, changelog and shell.
    if (entry.official && !(auth.authenticated && auth.user.role === 'admin')) {
      const withWords = Object.assign({}, entry, { meta_signature: typeof payload.meta_signature === 'string' ? payload.meta_signature : '' });
      if (!M.verifyMetaSignature(withWords)) {
        return sendJson(req, res, 400, { ok: false, error: 'an official release must also be signed over its title, author, tag, summary, changelog and shell (meta_signature)' });
      }
    }
    // The second signature that checked out is kept with the entry, so that the catalog delivers it and a client can check the words itself.
    if (entry.official && typeof payload.meta_signature === 'string' && M.verifyMetaSignature(Object.assign({}, entry, { meta_signature: payload.meta_signature }))) entry.meta_signature = payload.meta_signature;
    // Enforce admin role for official flag or bootloader releases when submitted via session
    if (payload.official === true) {
      if (!entry.official || (auth.authenticated && auth.user.role !== 'admin')) {
        return sendJson(req, res, 403, { ok: false, error: 'official carts require admin role and valid official Ed25519 signature' });
      }
    }
    if (entry.kind === 'bootloader' && auth.authenticated && auth.user.role !== 'admin') {
      return sendJson(req, res, 403, { ok: false, error: 'bootloader releases require admin role and official signature' });
    }

    const isAdminSession = auth.authenticated && auth.user.role === 'admin';
    // Names that read as the Market's own are for official carts and admins only.
    if (M.isReservedAuthorName(entry.author) && !entry.official && !isAdminSession) {
      return sendJson(req, res, 403, { ok: false, error: 'this author name is reserved' });
    }

    if (auth.authenticated && !isAdminSession && !entry.official) {
      entry.author = R.authorOf(entry.author, auth.user, loadCatalogAll().map((x) => x.entry));
      if (M.isReservedAuthorName(entry.author)) return sendJson(req, res, 403, { ok: false, error: 'this author name is reserved' });
    }

    const slugDir = safeSlugDir(entry.slug);
    if (!slugDir) {
      return sendJson(req, res, 400, { ok: false, error: 'invalid slug path' });
    }

    const metaPath = path.join(slugDir, 'meta.json');
    let isUpdate = false;
    let existingAuth = {};
    if (fs.existsSync(metaPath) && !aa.isCartDeleted(entry.slug)) {
      isUpdate = true;
      const existingRaw = JSON.parse(fs.readFileSync(metaPath, 'utf8'));
      const existingCheck = M.validateAndNormalizeEntry(
        existingRaw,
        fs.readFileSync(path.join(slugDir, 'cart.ember')),
        fs.existsSync(path.join(slugDir, 'icon.bmp')) ? fs.readFileSync(path.join(slugDir, 'icon.bmp')) : null,
        officialPubKeys
      );
      const existing = existingCheck.ok ? existingCheck.entry : existingRaw;
      existingAuth = readAuthMeta(slugDir);
      R.noteTurned(entry, existingRaw);

      if (entry.version_code <= existing.version_code) {
        return sendJson(req, res, 409, {
          ok: false,
          error: 'version_code must be strictly greater than existing (' + existing.version_code + ')',
        });
      }

      // Anti-hijack & author ownership enforcement
      if (existing.official) {
        if (!entry.official || (auth.authenticated && !isAdminSession)) {
          return sendJson(req, res, 403, { ok: false, error: 'official cart can only be updated with an official signature' });
        }
      } else if (existingAuth.owner_id) {
        const isOwner = auth.authenticated && auth.user.id === existingAuth.owner_id;
        if (!isOwner && !isAdminSession && !entry.official) {
          return sendJson(req, res, 403, { ok: false, error: 'cart slug is owned by another author' });
        }
      } else if (!allowAnonPublish && !entry.official && !isAdminSession) {
        // a cart that has no owner on record is handled by an admin; no other sender may replace it
        return sendJson(req, res, 403, { ok: false, error: 'cart has no owner on record; ask an admin' });
      }
    } else {
      if (R.isKeptName(entry.slug) && !entry.official && !isAdminSession) {
        return sendJson(req, res, 403, { ok: false, error: 'this name is kept for a game of the site; choose another' });
      }
      const no = R.nameTaken(aa.getTombstone(entry.slug), { id: auth.authenticated ? auth.user.id : '', admin: isAdminSession }, entry) ||
        (entry.official || isAdminSession ? null : R.roomFor(loadCatalogAll().map((x) => x.entry), auth.authenticated ? auth.user : null, maxCommunityCarts, newAuthorCarts));
      if (no) return sendJson(req, res, no.status, { ok: false, error: no.error });
      R.noteTurned(entry, aa.getTombstone(entry.slug));
    }

    // The state is written before the cart is: a request that stops half way leaves the cart hidden, not public.
    const startIso = new Date().toISOString();
    const was = aa.getTombstone(entry.slug);
    aa.unmarkCartDeleted(entry.slug);
    // its author took it off and brings it back: held back then, held back now (an administrator's or an official one is another cart)
    if (was && was.held && !entry.official && !isAdminSession) aa.setCartOverride(entry.slug, was.held);
    const prevOvr = aa.getCartOverride(entry.slug);
    const bypassQueue = !!entry.official || entry.kind === 'bootloader' ||
      (auth.authenticated && (auth.user.role === 'admin' || auth.user.role === 'trusted'));
    // What a moderator decided stays: rejected and delisted carts, and a cart an admin put on hold, are changed by an admin only.
    const heldByModerator = R.isHeld(prevOvr);
    const reviewing = approvalQueueEnabled && !bypassQueue && !heldByModerator;
    const ownerIdNow = existingAuth.owner_id || (auth.authenticated ? auth.user.id : '') || prevOvr.owner_id || '';
    const ownerHandleNow = existingAuth.owner_handle || (auth.authenticated ? auth.user.handle : '') || prevOvr.owner_handle || '';
    if (heldByModerator) {
      aa.setCartOverride(entry.slug, { owner_id: ownerIdNow, owner_handle: ownerHandleNow });
    } else if (reviewing) {
      aa.setCartOverride(entry.slug, {
        status: 'pending', featured: !!prevOvr.featured, owner_id: ownerIdNow, owner_handle: ownerHandleNow,
        review_status: 'in_review', review_note: '', ai_review: null, decided_by: '',
      });
    } else {
      aa.setCartOverride(entry.slug, {
        status: 'active', featured: !!prevOvr.featured, owner_id: ownerIdNow, owner_handle: ownerHandleNow,
        review_status: bypassQueue ? 'trusted_bypass' : 'approved', review_note: '', ai_review: null, decided_by: '',
      });
    }

    fs.mkdirSync(slugDir, { recursive: true });
    atomicWriteFile(path.join(slugDir, 'cart.ember'), sourceBuf);
    if (iconBuf) {
      atomicWriteFile(path.join(slugDir, 'icon.bmp'), iconBuf);
    } else if (fs.existsSync(path.join(slugDir, 'icon.bmp'))) {
      fs.unlinkSync(path.join(slugDir, 'icon.bmp'));
    }
    atomicWriteFile(metaPath, JSON.stringify(entry, null, 2) + '\n');

    const nowIso = new Date().toISOString();
    const newAuthMeta = Object.assign({}, existingAuth, { updated_at: nowIso });
    if (!isUpdate) {
      newAuthMeta.published_at = nowIso;
      if (auth.authenticated) {
        newAuthMeta.owner_id = auth.user.id;
        newAuthMeta.owner_handle = auth.user.handle;
      }
    } else if (!newAuthMeta.owner_id && auth.authenticated) {
      newAuthMeta.owner_id = auth.user.id;
      newAuthMeta.owner_handle = auth.user.handle;
    }
    if (Object.keys(newAuthMeta).length) {
      atomicWriteFile(path.join(slugDir, '.publish_auth.json'), JSON.stringify(newAuthMeta, null, 2) + '\n');
    }

    if (reviewing) {
      const nowIso = new Date().toISOString();
      let nextStatus = 'pending';
      let reviewStatus = 'pending_human';
      let aiReport = null;
      if (openaiApiKey && aiReviewMode !== 'off') {
        const withinQuota = checkAiDailyQuota(auth.authenticated ? auth.user.id : ip);
        if (!withinQuota) {
          nextStatus = 'pending';
          reviewStatus = 'needs_human_review';
          aiReport = {
            reviewed_at: nowIso,
            mode: aiReviewMode,
            model: openaiModel,
            decision: 'pending',
            review_status: 'needs_human_review',
            auto_approved: false,
            reasons: ['daily AI review limit reached; queued for human review'],
            pre_gate: { passed: true, hard_flags: [], advisory_flags: [], notes: [] },
            moderation: null,
            llm: null,
          };
        } else {
          aiReport = await runCartAiReview(entry, payload.source, false);
          nextStatus = aiReport.decision === 'active' ? 'active' : 'pending';
          reviewStatus = aiReport.review_status || (nextStatus === 'active' ? 'auto_approved' : 'needs_human_review');
        }
        aa.appendAudit(
          auth.authenticated ? auth.user : null,
          nextStatus === 'active' ? 'ai.review.approve' : 'ai.review.hold',
          entry.slug,
          (aiReport.reasons || []).join('; ').slice(0, 140)
        );
      } else {
        const san = aiReviewer.sanitizeEmberSource(payload.source);
        const pre = aiReviewer.runDeterministicPreGate(entry, san);
        aiReport = {
          reviewed_at: nowIso,
          mode: 'off',
          model: 'none',
          decision: 'pending',
          review_status: 'pending_human',
          auto_approved: false,
          reasons: pre.passed ? ['awaiting human moderator review'] : ['pre-gate flags: ' + pre.hard_flags.join(', ')],
          pre_gate: pre,
          moderation: null,
          llm: null,
          natives: san.natives,
          stats: san.stats,
        };
        aa.appendAudit(auth.authenticated ? auth.user : null, 'cart.pending_review', entry.slug, 'queued for approval');
      }
      // a newer version may have come while the review ran: this answer is about the older source and decides nothing
      let stored = null;
      try { stored = JSON.parse(fs.readFileSync(metaPath, 'utf8')); } catch (e) { stored = null; }
      if (stored && (stored.version_code !== entry.version_code || stored.sha256 !== entry.sha256)) {
        return sendJson(req, res, 409, { ok: false, error: 'a newer version of this cart was published while this one was being reviewed' });
      }
      // an admin may have decided while the review ran: the moderator's word stands
      const now = aa.getCartOverride(entry.slug);
      if (now.decided_by === 'admin' && String(now.updated_at || '') > startIso) {
        // keep it
      } else if (aa.getTombstone(entry.slug)) {
        removeSlugFiles(slugDir);   // removed while the review ran
        return sendJson(req, res, 409, { ok: false, error: 'the cart was removed while it was being reviewed' });
      } else {
        aa.setCartOverride(entry.slug, { status: nextStatus, review_status: reviewStatus, ai_review: aiReport });
      }
    }

    aa.recordPublish(auth.authenticated ? auth.user : null, entry.slug, entry.version);
    const enriched = enrichCartEntry(entry);
    return sendJson(req, res, isUpdate ? 200 : 201, { ok: true, cart: enriched });
  }

  async function handleAdminRoute(req, res, urlObj) {
    const pathname = urlObj.pathname;
    const isWrite = req.method !== 'GET';
    const auth = requireAdmin(req, res, isWrite);
    if (!auth) return;

    if (pathname === '/api/v1/admin/stats') {
      if (req.method !== 'GET') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      const allCarts = loadCatalogAll().map((x) => x.entry);
      const users = Object.values(aa.state.users);
      const activeSessUserIds = new Set(Object.values(aa.state.sessions).map((s) => s && s.user_id).filter(Boolean));
      const topCarts = allCarts
        .slice()
        .sort((a, b) => (b.installs || 0) - (a.installs || 0))
        .slice(0, 10)
        .map((c) => ({ slug: c.slug, title: c.title, installs: c.installs || 0, official: !!c.official, status: c.status }));

      return sendJson(req, res, 200, {
        ok: true,
        stats: {
          total_carts: allCarts.length,
          active_carts: allCarts.filter((c) => c.status === 'active').length,
          delisted_carts: allCarts.filter((c) => c.status === 'delisted').length,
          pending_carts: allCarts.filter((c) => c.status === 'pending').length,
          rejected_carts: allCarts.filter((c) => c.status === 'rejected').length,
          auto_approved_carts: allCarts.filter((c) => c.review_status === 'auto_approved').length,
          official_carts: allCarts.filter((c) => c.official).length,
          community_carts: allCarts.filter((c) => !c.official).length,
          featured_carts: allCarts.filter((c) => c.featured).length,
          total_installs: aa.state.stats.total_installs || 0,
          total_publishes: aa.state.stats.total_publishes || 0,
          total_users: users.length,
          active_users: activeSessUserIds.size,
          banned_users: users.filter((u) => u.banned).length,
          admin_users: users.filter((u) => u.role === 'admin').length,
          trusted_users: users.filter((u) => u.role === 'trusted').length,
          rate_limit_rejections: aa.state.stats.rate_limit_rejections || 0,
          runtime_versions: Object.assign({}, aa.state.stats.runtime_versions || {}),
          top_carts: topCarts,
          recent_audit: R.recentLog(aa.state.stats.audit_log || []),
          providers: aa.getConfiguredProviders(req),
          review_policy: {
            approval_queue: approvalQueueEnabled,
            ai_enabled: !!openaiApiKey && aiReviewMode !== 'off',
            ai_mode: aiReviewMode,
            ai_model: openaiApiKey ? openaiModel : 'none',
          },
          storage: {
            mode: 'node-fs',
            kv_bound: true,
            healthy: true,
          },
        },
      });
    }

    if (pathname === '/api/v1/admin/carts') {
      if (req.method !== 'GET') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      const allCarts = loadCatalogAll().map((x) => x.entry);
      return sendJson(req, res, 200, { ok: true, carts: allCarts });
    }

    if (pathname === '/api/v1/admin/review-queue') {
      if (req.method !== 'GET') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      const items = loadCatalogAll()
        .map((x) => x.entry)
        .filter((c) => c.status === 'pending' || c.status === 'rejected')
        .map((c) => {
          let srcPreview = '';
          const slugDir = safeSlugDir(c.slug);
          if (slugDir && fs.existsSync(path.join(slugDir, 'cart.ember'))) {
            try { srcPreview = fs.readFileSync(path.join(slugDir, 'cart.ember'), 'utf8').slice(0, 12000); } catch (e) { /* ignore */ }
          }
          return Object.assign({}, c, { source_preview: srcPreview });
        });
      return sendJson(req, res, 200, {
        ok: true,
        queue: items,
        policy: {
          approval_queue: approvalQueueEnabled,
          ai_enabled: !!openaiApiKey && aiReviewMode !== 'off',
          ai_mode: aiReviewMode,
          ai_model: openaiApiKey ? openaiModel : 'none',
        },
      });
    }

    if (pathname.startsWith('/api/v1/admin/carts/') && pathname.endsWith('/review')) {
      if (req.method !== 'POST') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      const slug = pathname.slice('/api/v1/admin/carts/'.length, -'/review'.length);
      if (!M.isValidSlug(slug)) return sendJson(req, res, 400, { ok: false, error: 'invalid slug' });
      const hit = loadCatalogAll().find((x) => x.entry.slug === slug);
      if (!hit) return sendJson(req, res, 404, { ok: false, error: 'cart not found' });
      let body;
      try { body = await readJsonSmall(req); } catch (e) {
        return sendJson(req, res, e.status || 400, { ok: false, error: 'invalid JSON body' });
      }
      const action = body && body.action;
      if (action === 'approve') {
        const note = typeof body.note === 'string' ? body.note.replace(/[^\x20-\x7e]/g, '').slice(0, 200) : '';
        aa.setCartOverride(slug, { status: 'active', review_status: 'approved', review_note: note, decided_by: 'admin' });
        aa.appendAudit(auth.user, 'admin.review.approve', slug, note || 'approved by admin');
        return sendJson(req, res, 200, { ok: true, cart: enrichCartEntry(hit.entry) });
      }
      if (action === 'reject') {
        const note = typeof body.note === 'string' ? body.note.replace(/[^\x20-\x7e]/g, '').slice(0, 200) : 'Rejected by moderator';
        aa.setCartOverride(slug, { status: 'rejected', review_status: 'rejected', review_note: note, decided_by: 'admin' });
        aa.appendAudit(auth.user, 'admin.review.reject', slug, note);
        return sendJson(req, res, 200, { ok: true, cart: enrichCartEntry(hit.entry) });
      }
      if (action === 'rerun_ai') {
        const slugDir = safeSlugDir(slug);
        if (!slugDir || !fs.existsSync(path.join(slugDir, 'cart.ember'))) {
          return sendJson(req, res, 404, { ok: false, error: 'cart source not found' });
        }
        const srcText = fs.readFileSync(path.join(slugDir, 'cart.ember'), 'utf8');
        const report = await runCartAiReview(hit.entry, srcText, true);
        const nextStatus = report.decision === 'active' ? 'active' : 'pending';
        aa.setCartOverride(slug, {
          status: nextStatus,
          review_status: report.review_status,
          ai_review: report,
          decided_by: '',
        });
        aa.appendAudit(auth.user, 'admin.review.rerun_ai', slug, 'decision=' + nextStatus);
        return sendJson(req, res, 200, { ok: true, cart: enrichCartEntry(hit.entry), ai_review: report });
      }
      return sendJson(req, res, 400, { ok: false, error: 'action must be approve, reject, or rerun_ai' });
    }

    if (pathname.startsWith('/api/v1/admin/carts/')) {
      const slug = pathname.slice('/api/v1/admin/carts/'.length);
      if (!M.isValidSlug(slug)) return sendJson(req, res, 400, { ok: false, error: 'invalid slug' });
      const allCarts = loadCatalogAll();
      const hit = allCarts.find((x) => x.entry.slug === slug);

      if (req.method === 'DELETE') {
        if (!hit) return sendJson(req, res, 404, { ok: false, error: 'cart not found' });
        const slugDir = safeSlugDir(slug);
        if (slugDir && fs.existsSync(slugDir)) {
          fs.rmSync(slugDir, { recursive: true, force: true });
        }
        aa.markCartDeleted(slug, { by_admin: true, owner_id: hit.entry.owner_id || '', version_code: hit.entry.version_code || 0, official: !!hit.entry.official, boards: hit.entry.boards, boards_turned: hit.entry.boards_turned, version_top: hit.entry.version_top });
        aa.appendAudit(auth.user, 'admin.cart.delete', slug, 'removed by admin');
        return sendJson(req, res, 200, { ok: true, deleted: slug });
      }

      if (req.method === 'PATCH') {
        if (!hit) return sendJson(req, res, 404, { ok: false, error: 'cart not found' });
        let body;
        try { body = await readJsonSmall(req); } catch (e) {
          return sendJson(req, res, e.status || 400, { ok: false, error: 'invalid JSON body' });
        }
        if (body.action === 'delete') {
          const slugDir = safeSlugDir(slug);
          if (slugDir && fs.existsSync(slugDir)) fs.rmSync(slugDir, { recursive: true, force: true });
          aa.markCartDeleted(slug, { by_admin: true, owner_id: hit.entry.owner_id || '', version_code: hit.entry.version_code || 0, official: !!hit.entry.official, boards: hit.entry.boards, boards_turned: hit.entry.boards_turned, version_top: hit.entry.version_top });
          aa.appendAudit(auth.user, 'admin.cart.delete', slug, 'removed by admin');
          return sendJson(req, res, 200, { ok: true, deleted: slug });
        }
        const patch = {};
        const changes = [];
        if (body.status !== undefined) {
          if (!['active', 'delisted', 'pending', 'rejected'].includes(body.status)) {
            return sendJson(req, res, 400, { ok: false, error: 'invalid status' });
          }
          patch.status = body.status;
          patch.decided_by = 'admin';
          changes.push('status=' + body.status);
        }
        if (body.featured !== undefined) {
          if (typeof body.featured !== 'boolean') {
            return sendJson(req, res, 400, { ok: false, error: 'featured must be boolean' });
          }
          patch.featured = body.featured;
          changes.push('featured=' + String(body.featured));
        }
        if (!changes.length) {
          return sendJson(req, res, 400, { ok: false, error: 'no valid fields to update' });
        }
        aa.setCartOverride(slug, patch);
        aa.appendAudit(auth.user, 'admin.cart.update', slug, changes.join(', '));
        const updated = enrichCartEntry(hit.entry);
        return sendJson(req, res, 200, { ok: true, cart: updated });
      }

      return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
    }

    if (pathname === '/api/v1/admin/users') {
      if (req.method !== 'GET') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      const allCarts = loadCatalogAll().map((x) => x.entry);
      const countByOwner = {};
      for (const c of allCarts) {
        if (c.owner_id) countByOwner[c.owner_id] = (countByOwner[c.owner_id] || 0) + 1;
      }
      const users = Object.values(aa.state.users).map((u) => ({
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
      }));
      return sendJson(req, res, 200, { ok: true, users });
    }

    if (pathname.startsWith('/api/v1/admin/users/')) {
      if (req.method !== 'PATCH') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      let targetId;
      try { targetId = decodeURIComponent(pathname.slice('/api/v1/admin/users/'.length)); } catch (e) {
        return sendJson(req, res, 400, { ok: false, error: 'invalid user id' });
      }
      const target = Object.prototype.hasOwnProperty.call(aa.state.users, targetId)
        ? aa.state.users[targetId]
        : null;
      if (!target) return sendJson(req, res, 404, { ok: false, error: 'user not found' });

      let body;
      try { body = await readJsonSmall(req); } catch (e) {
        return sendJson(req, res, e.status || 400, { ok: false, error: 'invalid JSON body' });
      }

      const changes = [];
      if (body.role !== undefined) {
        if (body.role !== 'admin' && body.role !== 'author' && body.role !== 'trusted') {
          return sendJson(req, res, 400, { ok: false, error: 'role must be admin, trusted, or author' });
        }
        if (target.id === auth.user.id && body.role !== 'admin') {
          return sendJson(req, res, 400, { ok: false, error: 'cannot demote yourself' });
        }
        if (body.role !== 'admin' && aa.isListedAdmin(target)) {
          return sendJson(req, res, 400, { ok: false, error: 'the settings of the site name this account as an administrator; it is changed there' });
        }
        target.role = body.role;
        target.boot_admin = false;   // an admin's own decision now, not the list's
        changes.push('role=' + body.role);
      }
      if (body.banned !== undefined) {
        if (typeof body.banned !== 'boolean') {
          return sendJson(req, res, 400, { ok: false, error: 'banned must be boolean' });
        }
        if (target.id === auth.user.id && body.banned === true) {
          return sendJson(req, res, 400, { ok: false, error: 'cannot ban yourself' });
        }
        target.banned = body.banned;
        if (body.banned) aa.revokeUserSessions(target.id);
        changes.push('banned=' + String(body.banned));
      }
      if (!changes.length) {
        return sendJson(req, res, 400, { ok: false, error: 'no valid fields to update' });
      }
      aa.saveState();
      aa.appendAudit(auth.user, 'admin.user.update', target.id, changes.join(', '));
      return sendJson(req, res, 200, {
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
      });
    }

    if (pathname.startsWith('/api/v1/admin/leaderboards/')) {
      if (req.method !== 'DELETE') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      const rest = pathname.slice('/api/v1/admin/leaderboards/'.length);
      const parts = rest.split('/');
      if (parts.length !== 2 || !M.isValidSlug(parts[0]) || !/^[a-zA-Z0-9_-]{1,64}$/.test(parts[1])) {
        return sendJson(req, res, 400, { ok: false, error: 'invalid leaderboard target' });
      }
      // ?board=<name> limits the removal to one board; without it the player leaves every board of the cart (and the old list).
      const boardParam = urlObj.searchParams.get('board');
      if (boardParam !== null && !/^[a-z0-9_-]{1,16}$/.test(boardParam)) {
        return sendJson(req, res, 400, { ok: false, error: 'invalid board (must be 1..16 lowercase ASCII chars [a-z0-9_-])' });
      }
      const res2 = leaderboards.removeEntry(parts[0], parts[1], boardParam);
      const legacy = boardParam === null && aa.deleteLeaderboardEntry(parts[0], parts[1]);
      const boards = res2.boards.concat(legacy ? ['(legacy)'] : []);
      const removedCount = res2.removed + (legacy ? 1 : 0);
      const removed = removedCount > 0;
      aa.appendAudit(auth.user, 'admin.leaderboard.delete', parts[0] + '/' + parts[1],
        removed ? ('removed ' + removedCount + ' from ' + boards.join(',')) : 'not_found');
      return sendJson(req, res, 200, { ok: true, slug: parts[0], entry_id: parts[1], board: boardParam, removed, removed_count: removedCount, boards });
    }

    return sendJson(req, res, 404, { ok: false, error: 'unknown admin endpoint' });
  }

  const server = http.createServer((req, res) => {
    const rawUrl = req.url || '/';
    const qPos = rawUrl.indexOf('?');
    const rawPath = qPos >= 0 ? rawUrl.slice(0, qPos) : rawUrl;
    // Reject raw path-traversal encodings in path before URL normalization collapses them
    if (rawPath.includes('..') || rawPath.includes('%2e') || rawPath.includes('%2E') ||
        rawPath.includes('%2f') || rawPath.includes('%2F') || rawPath.includes('%5c') ||
        rawPath.includes('%5C') || rawPath.includes('%00') || rawPath.includes('\0') ||
        rawPath.includes('\\')) {
      return sendJson(req, res, 400, { ok: false, error: 'invalid request path' });
    }

    let urlObj;
    try {
      urlObj = new URL(rawUrl, 'http://localhost');
    } catch (e) {
      return sendJson(req, res, 400, { ok: false, error: 'malformed URL' });
    }
    const pathname = urlObj.pathname;

    if (req.method === 'OPTIONS') {
      res.writeHead(204, baseHeaders(req));
      return res.end();
    }

    if (pathname.startsWith('/api/v1/agent/')) {
      handleAgentRoute(req, res, pathname).catch((err) => sendJson(req, res, 500, { ok: false, error: err && err.message ? err.message : 'agent error' }));
      return;
    }

    // ---- Auth routes (/api/v1/auth/*) ----
    if (pathname === '/api/v1/auth/providers') {
      if (req.method !== 'GET') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      return sendJson(req, res, 200, {
        ok: true,
        providers: aa.getConfiguredProviders(req),
        dev_auth_enabled: aa.allowDevAuth && aa.getConfiguredProviders(req).some((p) => p.id === 'dev'),
      });
    }

    if (pathname === '/api/v1/auth/login') {
      if (req.method !== 'GET') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      const r = aa.buildLoginRedirect(req, urlObj);
      if (!r.ok) return sendJson(req, res, r.status || 400, { ok: false, error: r.error });
      return sendRedirect(req, res, r.location, r.cookies);
    }

    if (pathname === '/api/v1/auth/callback') {
      if (req.method !== 'GET') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      aa.handleCallback(req, urlObj).then((r) => {
        if (!r.ok) return sendJson(req, res, r.status || 400, { ok: false, error: r.error });
        return sendRedirect(req, res, r.location, r.cookies);
      }).catch((err) => {
        sendJson(req, res, 500, { ok: false, error: err && err.message ? err.message : 'auth callback error' });
      });
      return;
    }

    if (pathname === '/api/v1/auth/me') {
      if (req.method !== 'GET') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      const auth = aa.authenticateRequest(req);
      if (!auth.authenticated || !auth.user || auth.user.banned) {
        return sendJson(req, res, 200, { ok: true, authenticated: false, user: null, csrf_token: null });
      }
      return sendJson(req, res, 200, {
        ok: true,
        authenticated: true,
        user: aa.publicUser(auth.user),
        csrf_token: auth.session.csrf_token,
      });
    }

    if (pathname === '/api/v1/auth/logout') {
      if (req.method !== 'POST') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      const auth = aa.authenticateRequest(req);
      if (auth.authenticated) {
        if (!aa.verifyCsrf(req, auth)) {
          return sendJson(req, res, 403, { ok: false, error: 'invalid or missing CSRF token' });
        }
        aa.revokeSession(auth.session.sid);
      }
      return sendJson(req, res, 200, { ok: true }, {
        'Set-Cookie': aa.clearSessionCookies(aa.isSecureRequest(req)),
      });
    }

    // ---- My Carts (/api/v1/my-carts, DELETE /api/v1/my-carts/:slug) ----
    if (pathname === '/api/v1/my-carts') {
      if (req.method !== 'GET') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      const auth = aa.authenticateRequest(req);
      if (!auth.authenticated || !auth.user) {
        return sendJson(req, res, 401, { ok: false, error: 'authentication required' });
      }
      if (auth.user.banned) {
        return sendJson(req, res, 403, { ok: false, error: 'account is banned' });
      }
      const mine = loadCatalogAll()
        .map((x) => x.entry)
        .filter((c) => c.owner_id === auth.user.id);
      return sendJson(req, res, 200, { ok: true, carts: mine });
    }

    if (pathname.startsWith('/api/v1/my-carts/')) {
      if (req.method !== 'DELETE') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      const auth = aa.authenticateRequest(req);
      if (!auth.authenticated || !auth.user) {
        return sendJson(req, res, 401, { ok: false, error: 'authentication required' });
      }
      if (auth.user.banned) {
        return sendJson(req, res, 403, { ok: false, error: 'account is banned' });
      }
      if (!aa.verifyCsrf(req, auth)) {
        return sendJson(req, res, 403, { ok: false, error: 'invalid or missing CSRF token' });
      }
      const slug = pathname.slice('/api/v1/my-carts/'.length);
      if (!M.isValidSlug(slug)) return sendJson(req, res, 400, { ok: false, error: 'invalid slug' });
      const hit = loadCatalogAll().find((x) => x.entry.slug === slug);
      if (!hit) return sendJson(req, res, 404, { ok: false, error: 'cart not found' });
      if (hit.entry.owner_id !== auth.user.id && auth.user.role !== 'admin') {
        return sendJson(req, res, 403, { ok: false, error: 'forbidden: you do not own this cart' });
      }
      if ((hit.entry.official || hit.entry.kind === 'bootloader') && auth.user.role !== 'admin') {
        return sendJson(req, res, 403, { ok: false, error: 'official or bootloader carts can only be removed by an admin' });
      }
      const slugDir = safeSlugDir(slug);
      if (slugDir && fs.existsSync(slugDir)) {
        fs.rmSync(slugDir, { recursive: true, force: true });
      }
      const e = hit.entry;
      const held = e.owner_id === auth.user.id && R.isHeld(e) ? { status: e.status, review_status: e.review_status, review_note: e.review_note, decided_by: 'admin' } : undefined;
      aa.markCartDeleted(slug, { by_admin: e.owner_id !== auth.user.id, owner_id: e.owner_id || '', version_code: e.version_code || 0, official: !!e.official, boards: e.boards, boards_turned: e.boards_turned, version_top: e.version_top, held });
      aa.appendAudit(auth.user, 'author.cart.delete', slug, 'removed by owner');
      return sendJson(req, res, 200, { ok: true, deleted: slug });
    }

    // ---- Telemetry (/api/v1/telemetry/install) ----
    if (pathname === '/api/v1/telemetry/install') {
      if (req.method !== 'POST') return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      const ip = (req.socket && req.socket.remoteAddress) || 'unknown';
      if (!checkRateLimitKey('tel:' + ip)) {
        return sendJson(req, res, 429, { ok: false, error: 'rate limit exceeded' });
      }
      readJsonSmall(req).then((body) => {
        if (!body || !M.isValidSlug(body.slug)) {
          return sendJson(req, res, 400, { ok: false, error: 'invalid slug' });
        }
        if (!loadCatalogAll().some((x) => x.entry.slug === body.slug)) return sendJson(req, res, 200, { ok: true });   // only a cart that exists is counted
        const rt = body.runtime_version || req.headers['x-ember-runtime'] || '';
        aa.recordInstall(body.slug, rt);
        return sendJson(req, res, 200, { ok: true });
      }).catch((e) => {
        sendJson(req, res, e.status || 400, { ok: false, error: 'invalid JSON body' });
      });
      return;
    }

    // ---- Admin routes (/api/v1/admin/*) ----
    if (pathname.startsWith('/api/v1/admin/')) {
      handleAdminRoute(req, res, urlObj).catch((err) => {
        sendJson(req, res, 500, { ok: false, error: err && err.message ? err.message : 'admin error' });
      });
      return;
    }

    // ---- Public Catalog & Publish (/api/v1/index.json, /api/v1/carts) ----
    if (pathname === '/api/v1/index.json' || pathname === '/api/v1/carts') {
      if (req.method === 'POST' && pathname === '/api/v1/carts') {
        handlePostCart(req, res).catch((err) => {
          sendJson(req, res, 500, { ok: false, error: err && err.message ? err.message : 'internal error' });
        });
        return;
      }
      if (req.method !== 'GET') {
        return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      }
      try {
        const viewer = viewerOf(req);
        let carts = loadCatalogPublic().map((x) => withViewer(x.entry, viewer));
        const tag = urlObj.searchParams.get('tag');
        const kind = urlObj.searchParams.get('kind');
        const q = urlObj.searchParams.get('q');
        const author = urlObj.searchParams.get('author');
        if (tag) carts = carts.filter((c) => c.tag === tag.toUpperCase());
        if (kind) carts = carts.filter((c) => c.kind === kind);
        if (author) {
          const al = author.trim().toLowerCase();
          carts = carts.filter((c) => String(c.author || '').toLowerCase() === al);
        }
        if (q) {
          const ql = q.toLowerCase();
          carts = carts.filter((c) =>
            c.slug.toLowerCase().includes(ql) ||
            c.title.toLowerCase().includes(ql) ||
            c.author.toLowerCase().includes(ql) ||
            c.summary.toLowerCase().includes(ql)
          );
        }
        return sendJson(req, res, 200, buildEnvelope(carts, officialPubKeys, latestRuntime));
      } catch (e) {
        return sendJson(req, res, 500, { ok: false, error: e.message });
      }
    }

    if (pathname.startsWith('/api/v1/carts/')) {
      const rest = pathname.slice('/api/v1/carts/'.length);

      if (rest.endsWith('/star') && rest.indexOf('/') === rest.length - '/star'.length) {
        if (req.method !== 'POST' && req.method !== 'DELETE') {
          return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
        }
        return handleStar(req, res, rest.slice(0, -'/star'.length));
      }

      if (req.method !== 'GET') {
        return sendJson(req, res, 405, { ok: false, error: 'method not allowed' });
      }

      if (rest.endsWith('.json') && !rest.includes('/')) {
        const slug = rest.slice(0, -5);
        if (!M.isValidSlug(slug)) return sendJson(req, res, 400, { ok: false, error: 'invalid slug' });
        const hit = loadCatalogPublic().find((x) => x.entry.slug === slug);
        if (!hit) return sendJson(req, res, 404, { ok: false, error: 'cart not found' });
        return sendJson(req, res, 200, { ok: true, cart: withViewer(hit.entry, viewerOf(req)) });
      }

      const parts = rest.split('/');
      if (parts.length === 2 && (parts[1] === 'cart.ember' || parts[1] === 'icon.bmp')) {
        const slug = parts[0];
        if (!M.isValidSlug(slug)) return sendJson(req, res, 400, { ok: false, error: 'invalid slug' });
        if (aa.isCartDeleted(slug) || (aa.getCartOverride(slug).status || 'active') !== 'active') {
          return sendJson(req, res, 404, { ok: false, error: 'cart not found' });
        }
        const slugDir = safeSlugDir(slug);
        if (!slugDir || !fs.existsSync(slugDir)) return sendJson(req, res, 404, { ok: false, error: 'cart not found' });
        const filePath = path.join(slugDir, parts[1]);
        if (!fs.existsSync(filePath)) return sendJson(req, res, 404, { ok: false, error: 'asset not found' });
        const buf = fs.readFileSync(filePath);
        if (parts[1] === 'cart.ember') {
          aa.recordInstall(slug, req.headers['x-ember-runtime'] || '');
        }
        const ctype = parts[1] === 'icon.bmp' ? 'image/bmp' : 'text/plain; charset=utf-8';
        return sendBytes(req, res, 200, buf, ctype);
      }

      return sendJson(req, res, 400, { ok: false, error: 'invalid cart route' });
    }

    if (pathname.startsWith('/api/v1/leaderboards/')) {
      leaderboards.handleRequest(req, res, urlObj, {
        sendJson: (r, status, obj) => sendJson(req, r, status, obj),
        readBoundedBody,
        gameOf: (slug) => (loadCatalogAll().find((x) => x.entry.slug === slug && x.entry.status === 'active' && x.entry.kind !== 'bootloader') || {}).entry || null,
        cartText: (slug) => { try { return fs.readFileSync(path.join(safeSlugDir(slug), 'cart.ember'), 'utf8'); } catch (e) { return null; } },
        originMayPost: (r) => aa.mayPostFrom(r),
      }).catch((err) => {
        sendJson(req, res, 500, { ok: false, error: err && err.message ? err.message : 'internal error' });
      });
      return;
    }

    if (pathname.startsWith('/api/v1/')) {
      return sendJson(req, res, 404, { ok: false, error: 'unknown market endpoint' });
    }

    if (req.method === 'GET') {
      return serveStatic(req, res, pathname);
    }
    return sendJson(req, res, 404, { ok: false, error: 'not found' });
  });

  server.setTimeout(socketTimeoutMs);
  server._authAdmin = aa;
  return server;
}

function parseCliArgs(argv) {
  const out = {
    host: '127.0.0.1',
    port: 8787,
    cartsDir: 'market/carts',
    staticWebDir: null,
    officialPubKeys: null,
    latestRuntime: null,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--host') out.host = argv[++i];
    else if (a === '--port') out.port = parseInt(argv[++i], 10);
    else if (a === '--carts-dir') out.cartsDir = argv[++i];
    else if (a === '--static-web') out.staticWebDir = argv[++i];
    else if (a === '--pubkey') {
      if (!out.officialPubKeys) out.officialPubKeys = M.OFFICIAL_PUBKEYS.slice();
      out.officialPubKeys.push(argv[++i]);
    } else if (a === '--latest-runtime-version') {
      const v = argv[++i];
      out.latestRuntime = { version: v, version_code: M.parseVersionCode(v), url: M.RUNTIME_URL };
    } else if (a === '--help' || a === '-h') out.help = true;
    else throw new Error('unknown argument: ' + a);
  }
  return out;
}

if (require.main === module) {
  try {
    const args = parseCliArgs(process.argv.slice(2));
    if (args.help) {
      console.log(
        'usage: node tools/market/server.cjs [--host 127.0.0.1] [--port 8787] ' +
        '[--carts-dir market/carts] [--static-web web/console] [--pubkey <hex>]'
      );
      process.exit(0);
    }
    const server = createMarketServer(args);
    server.listen(args.port, args.host, () => {
      const addr = server.address();
      console.log('READY http://' + addr.address + ':' + addr.port + '/api/v1');
    });
  } catch (e) {
    console.error('error: ' + (e && e.message ? e.message : String(e)));
    process.exit(1);
  }
}

module.exports = { createMarketServer };
