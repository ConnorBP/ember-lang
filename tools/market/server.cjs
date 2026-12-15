#!/usr/bin/env node
// tools/market/server.cjs - Zero-dependency Node HTTP reference server for Ember Pocket Cart Market API v1.
// Implements GET/POST/OPTIONS /api/v1/* with Ed25519 verification, SHA-256 checks, 24x24 BMP validation,
// anti-rollback (409), anti-hijack (403), unsigned bootloader rejection (403), body cap (413),
// path traversal guards (400), CORS, and per-IP rate limiting (429).
'use strict';

const fs = require('fs');
const http = require('http');
const path = require('path');
const M = require('./crypto.cjs');
const { loadCatalogFromDir, buildEnvelope } = require('./build_index.cjs');

const DEFAULT_MAX_BODY_BYTES = 1572864; // 1.5 MiB
const DEFAULT_SOCKET_TIMEOUT_MS = 15000;
const DEFAULT_RATE_MAX = 10;
const DEFAULT_RATE_WINDOW_MS = 60000;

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
};

function baseHeaders(extra) {
  return Object.assign({
    'Access-Control-Allow-Origin': '*',
    'Access-Control-Allow-Methods': 'GET, POST, OPTIONS',
    'Access-Control-Allow-Headers': 'Content-Type, X-Publish-Token',
    'X-Content-Type-Options': 'nosniff',
  }, extra || {});
}

function sendJson(res, status, obj) {
  const body = Buffer.from(JSON.stringify(obj) + '\n', 'utf8');
  res.writeHead(status, baseHeaders({
    'Content-Type': 'application/json; charset=utf-8',
    'Content-Length': String(body.length),
    'Cache-Control': 'no-store',
  }));
  res.end(body);
}

function sendBytes(res, status, buf, contentType) {
  res.writeHead(status, baseHeaders({
    'Content-Type': contentType,
    'Content-Length': String(buf.length),
    'Cache-Control': 'no-store',
  }));
  res.end(buf);
}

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

  const rateBuckets = new Map(); // ip -> [timestamps]

  function checkRateLimit(ip) {
    if (rateMax <= 0) return true;
    const now = Date.now();
    const list = (rateBuckets.get(ip) || []).filter((t) => now - t < rateWindowMs);
    if (list.length >= rateMax) {
      rateBuckets.set(ip, list);
      return false;
    }
    list.push(now);
    rateBuckets.set(ip, list);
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

  function loadCatalog() {
    return loadCatalogFromDir(cartsRootCanon, officialPubKeys);
  }

  function readAuthMeta(slugDir) {
    const p = path.join(slugDir, '.publish_auth.json');
    if (!fs.existsSync(p)) return {};
    try { return JSON.parse(fs.readFileSync(p, 'utf8')); } catch (e) { return {}; }
  }

  function serveStatic(req, res, pathname) {
    if (!staticWebDir) return sendJson(res, 404, { ok: false, error: 'not found' });
    let rel = pathname === '/' ? 'index.html' : pathname.replace(/^\/+/, '');
    if (rel.includes('\0') || rel.includes('..') || rel.includes('\\')) {
      return sendJson(res, 400, { ok: false, error: 'bad path' });
    }
    const candidate = path.resolve(staticWebDir, rel);
    if (candidate !== staticWebDir && !candidate.startsWith(staticWebDir + path.sep)) {
      return sendJson(res, 400, { ok: false, error: 'bad path' });
    }
    if (!fs.existsSync(candidate) || !fs.statSync(candidate).isFile()) {
      return sendJson(res, 404, { ok: false, error: 'not found' });
    }
    const real = fs.realpathSync(candidate);
    if (!real.startsWith(staticWebDir + path.sep)) {
      return sendJson(res, 403, { ok: false, error: 'forbidden' });
    }
    const ext = path.extname(real).toLowerCase();
    const buf = fs.readFileSync(real);
    res.writeHead(200, baseHeaders({
      'Content-Type': MIME_BY_EXT[ext] || 'application/octet-stream',
      'Content-Length': String(buf.length),
    }));
    res.end(buf);
  }

  async function handlePostCart(req, res) {
    const ip = (req.socket && req.socket.remoteAddress) || 'unknown';
    if (!checkRateLimit(ip)) {
      return sendJson(res, 429, { ok: false, error: 'rate limit exceeded' });
    }

    let bodyBuf;
    try {
      bodyBuf = await readBoundedBody(req, maxBodyBytes);
    } catch (e) {
      return sendJson(res, e.status || 400, { ok: false, error: e.message || 'bad body' });
    }

    let payload;
    try {
      payload = JSON.parse(bodyBuf.toString('utf8'));
    } catch (e) {
      return sendJson(res, 400, { ok: false, error: 'invalid JSON body' });
    }

    if (!payload || typeof payload !== 'object' || typeof payload.source !== 'string') {
      return sendJson(res, 400, { ok: false, error: 'missing cart source string' });
    }

    const sourceBuf = Buffer.from(payload.source, 'utf8');
    let iconBuf = null;
    if (payload.icon_bmp_base64 !== undefined && payload.icon_bmp_base64 !== null && payload.icon_bmp_base64 !== '') {
      if (typeof payload.icon_bmp_base64 !== 'string') {
        return sendJson(res, 400, { ok: false, error: 'icon_bmp_base64 must be a base64 string' });
      }
      iconBuf = Buffer.from(payload.icon_bmp_base64, 'base64');
    }

    const check = M.validateAndNormalizeEntry(payload, sourceBuf, iconBuf, officialPubKeys);
    if (!check.ok) {
      return sendJson(res, check.status || 400, { ok: false, error: check.error });
    }

    const entry = check.entry;
    const slugDir = safeSlugDir(entry.slug);
    if (!slugDir) {
      return sendJson(res, 400, { ok: false, error: 'invalid slug path' });
    }

    const metaPath = path.join(slugDir, 'meta.json');
    const pubTokenHeader = typeof req.headers['x-publish-token'] === 'string' ? req.headers['x-publish-token'] : '';
    const pubTokenHash = pubTokenHeader ? M.sha256Hex(pubTokenHeader) : '';

    let isUpdate = false;
    let existingAuth = {};
    if (fs.existsSync(metaPath)) {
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

      if (entry.version_code <= existing.version_code) {
        return sendJson(res, 409, {
          ok: false,
          error: 'version_code must be strictly greater than existing (' + existing.version_code + ')',
        });
      }

      // Anti-hijack enforcement
      if (existing.official) {
        if (!entry.official) {
          return sendJson(res, 403, { ok: false, error: 'official cart can only be updated with an official signature' });
        }
      } else if (existing.pubkey) {
        const sameKey = check.sigVerified && entry.pubkey === existing.pubkey;
        if (!sameKey && !entry.official) {
          return sendJson(res, 403, { ok: false, error: 'cart update must be signed by original author key or official key' });
        }
      } else if (existingAuth.publish_token_sha256) {
        if (pubTokenHash !== existingAuth.publish_token_sha256 && !entry.official) {
          return sendJson(res, 403, { ok: false, error: 'invalid X-Publish-Token for existing cart' });
        }
      }
    }

    fs.mkdirSync(slugDir, { recursive: true });
    atomicWriteFile(path.join(slugDir, 'cart.ember'), sourceBuf);
    if (iconBuf) {
      atomicWriteFile(path.join(slugDir, 'icon.bmp'), iconBuf);
    } else if (fs.existsSync(path.join(slugDir, 'icon.bmp'))) {
      fs.unlinkSync(path.join(slugDir, 'icon.bmp'));
    }
    atomicWriteFile(metaPath, JSON.stringify(entry, null, 2) + '\n');

    if (!isUpdate && pubTokenHash) {
      atomicWriteFile(
        path.join(slugDir, '.publish_auth.json'),
        JSON.stringify({ publish_token_sha256: pubTokenHash }, null, 2) + '\n'
      );
    }

    return sendJson(res, isUpdate ? 200 : 201, { ok: true, cart: entry });
  }

  const server = http.createServer((req, res) => {
    const rawUrl = req.url || '/';
    // Reject raw path-traversal encodings before URL normalization collapses them
    if (rawUrl.includes('..') || rawUrl.includes('%2e') || rawUrl.includes('%2E') ||
        rawUrl.includes('%2f') || rawUrl.includes('%2F') || rawUrl.includes('%5c') ||
        rawUrl.includes('%5C') || rawUrl.includes('%00') || rawUrl.includes('\0') ||
        rawUrl.includes('\\')) {
      return sendJson(res, 400, { ok: false, error: 'invalid request path' });
    }

    let urlObj;
    try {
      urlObj = new URL(rawUrl, 'http://localhost');
    } catch (e) {
      return sendJson(res, 400, { ok: false, error: 'malformed URL' });
    }
    const pathname = urlObj.pathname;

    if (req.method === 'OPTIONS') {
      res.writeHead(204, baseHeaders());
      return res.end();
    }

    if (pathname === '/api/v1/index.json' || pathname === '/api/v1/carts') {
      if (req.method === 'POST' && pathname === '/api/v1/carts') {
        handlePostCart(req, res).catch((err) => {
          sendJson(res, 500, { ok: false, error: err && err.message ? err.message : 'internal error' });
        });
        return;
      }
      if (req.method !== 'GET') {
        return sendJson(res, 405, { ok: false, error: 'method not allowed' });
      }
      try {
        let carts = loadCatalog().map((x) => x.entry);
        const tag = urlObj.searchParams.get('tag');
        const kind = urlObj.searchParams.get('kind');
        const q = urlObj.searchParams.get('q');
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
        return sendJson(res, 200, buildEnvelope(carts, officialPubKeys, latestRuntime));
      } catch (e) {
        return sendJson(res, 500, { ok: false, error: e.message });
      }
    }

    if (pathname.startsWith('/api/v1/carts/')) {
      if (req.method !== 'GET') {
        return sendJson(res, 405, { ok: false, error: 'method not allowed' });
      }
      const rest = pathname.slice('/api/v1/carts/'.length);

      if (rest.endsWith('.json') && !rest.includes('/')) {
        const slug = rest.slice(0, -5);
        if (!M.isValidSlug(slug)) return sendJson(res, 400, { ok: false, error: 'invalid slug' });
        const hit = loadCatalog().find((x) => x.entry.slug === slug);
        if (!hit) return sendJson(res, 404, { ok: false, error: 'cart not found' });
        return sendJson(res, 200, { ok: true, cart: hit.entry });
      }

      const parts = rest.split('/');
      if (parts.length === 2 && (parts[1] === 'cart.ember' || parts[1] === 'icon.bmp')) {
        const slug = parts[0];
        if (!M.isValidSlug(slug)) return sendJson(res, 400, { ok: false, error: 'invalid slug' });
        const slugDir = safeSlugDir(slug);
        if (!slugDir || !fs.existsSync(slugDir)) return sendJson(res, 404, { ok: false, error: 'cart not found' });
        const filePath = path.join(slugDir, parts[1]);
        if (!fs.existsSync(filePath)) return sendJson(res, 404, { ok: false, error: 'asset not found' });
        const buf = fs.readFileSync(filePath);
        const ctype = parts[1] === 'icon.bmp' ? 'image/bmp' : 'text/plain; charset=utf-8';
        return sendBytes(res, 200, buf, ctype);
      }

      return sendJson(res, 400, { ok: false, error: 'invalid cart route' });
    }

    if (pathname.startsWith('/api/v1/')) {
      return sendJson(res, 404, { ok: false, error: 'unknown market endpoint' });
    }

    if (req.method === 'GET') {
      return serveStatic(req, res, pathname);
    }
    return sendJson(res, 404, { ok: false, error: 'not found' });
  });

  server.setTimeout(socketTimeoutMs);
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
