// functions/api/v1/[[route]].js - Cloudflare Pages Functions adapter for Ember Pocket Cart Market API v1.
// Uses Web crypto.subtle (SHA-256 + Ed25519), merges static env.ASSETS catalog with optional
// env.EMBER_MARKET_KV dynamic uploads + per-IP rate limiting, and falls back cleanly to static
// read-only mode when KV is unbound. Pure 7-bit ASCII.

const OFFICIAL_PUBKEY_HEX = 'a6a67077476a058332ad81d2e7d6e40ca5b1b6a225df6d4fb330c9b052d62acf';
const MAX_SOURCE_BYTES = 1048576;
const MAX_ICON_BYTES = 262144;
const MAX_BODY_BYTES = 1572864;
const RUNTIME_VERSION_STR = '1.2.0';
const RUNTIME_VERSION_CODE = 10200;
const RUNTIME_URL = 'https://ember.segfault.site/';
const RATE_MAX = 10;
const RATE_WINDOW_SEC = 60;

const enc = new TextEncoder();

function baseHeaders(extra) {
  return Object.assign({
    'Access-Control-Allow-Origin': '*',
    'Access-Control-Allow-Methods': 'GET, POST, OPTIONS',
    'Access-Control-Allow-Headers': 'Content-Type, X-Publish-Token',
    'X-Content-Type-Options': 'nosniff',
    'Cache-Control': 'no-store',
  }, extra || {});
}

function jsonResp(status, obj) {
  return new Response(JSON.stringify(obj) + '\n', {
    status,
    headers: baseHeaders({ 'Content-Type': 'application/json; charset=utf-8' }),
  });
}

function bytesResp(status, bytes, contentType) {
  return new Response(bytes, {
    status,
    headers: baseHeaders({ 'Content-Type': contentType }),
  });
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

async function sha256Hex(u8) {
  const digest = await crypto.subtle.digest('SHA-256', u8);
  return toHex(new Uint8Array(digest));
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

async function loadMergedCatalog(env, requestUrl) {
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

  const carts = Array.from(map.values()).sort((a, b) => {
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
  };
}

async function handlePostCart(request, env) {
  const kv = env && env.EMBER_MARKET_KV;
  if (!kv || typeof kv.put !== 'function') {
    return jsonResp(503, { ok: false, error: 'market storage is read-only (EMBER_MARKET_KV not bound)' });
  }

  const ip = request.headers.get('cf-connecting-ip') || 'unknown';
  const rateKey = 'rl:' + ip;
  const nowSec = Math.floor(Date.now() / 1000);
  const existingRate = (await kv.get(rateKey, 'json')) || [];
  const recent = existingRate.filter((t) => nowSec - t < RATE_WINDOW_SEC);
  if (recent.length >= RATE_MAX) {
    return jsonResp(429, { ok: false, error: 'rate limit exceeded' });
  }
  recent.push(nowSec);
  await kv.put(rateKey, JSON.stringify(recent), { expirationTtl: RATE_WINDOW_SEC + 5 });

  const rawBuf = new Uint8Array(await request.arrayBuffer());
  if (rawBuf.length > MAX_BODY_BYTES) {
    return jsonResp(413, { ok: false, error: 'request body too large' });
  }

  let payload;
  try {
    payload = JSON.parse(new TextDecoder().decode(rawBuf));
  } catch (e) {
    return jsonResp(400, { ok: false, error: 'invalid JSON body' });
  }

  if (!payload || typeof payload !== 'object' || typeof payload.source !== 'string') {
    return jsonResp(400, { ok: false, error: 'missing cart source string' });
  }

  const kind = payload.kind === undefined ? 'game' : payload.kind;
  const slug = payload.slug;
  if (kind !== 'game' && kind !== 'bootloader') return jsonResp(400, { ok: false, error: 'invalid kind' });
  if (!isValidSlug(slug)) return jsonResp(400, { ok: false, error: 'invalid slug' });
  if (kind === 'bootloader' && slug !== 'launcher') {
    return jsonResp(403, { ok: false, error: 'bootloader releases must use slug "launcher"' });
  }
  if ((slug === 'launcher' || slug === 'bootloader') && kind !== 'bootloader') {
    return jsonResp(403, { ok: false, error: 'reserved bootloader slug' });
  }

  const title = payload.title;
  const author = payload.author;
  const tag = payload.tag === undefined ? (kind === 'bootloader' ? 'SYSTEM' : 'GAME') : payload.tag;
  const summary = payload.summary === undefined ? '' : payload.summary;
  const changelog = payload.changelog === undefined ? '' : payload.changelog;
  const version = payload.version;
  const versionCode = payload.version_code;
  const minRuntime = payload.min_runtime_version === undefined ? 10000 : payload.min_runtime_version;

  if (!isPrintableAscii(title, 1, 32)) return jsonResp(400, { ok: false, error: 'invalid title' });
  if (!isPrintableAscii(author, 1, 20)) return jsonResp(400, { ok: false, error: 'invalid author' });
  if (!isValidTag(tag)) return jsonResp(400, { ok: false, error: 'invalid tag' });
  if (!isPrintableAscii(summary, 0, 140)) return jsonResp(400, { ok: false, error: 'invalid summary' });
  if (!isPrintableAscii(changelog, 0, 140)) return jsonResp(400, { ok: false, error: 'invalid changelog' });
  if (!isValidSemver(version)) return jsonResp(400, { ok: false, error: 'invalid version' });
  if (!isPositiveInt(versionCode)) return jsonResp(400, { ok: false, error: 'invalid version_code' });
  if (!isPositiveInt(minRuntime)) return jsonResp(400, { ok: false, error: 'invalid min_runtime_version' });

  const sourceU8 = enc.encode(payload.source);
  if (sourceU8.length === 0) return jsonResp(400, { ok: false, error: 'empty cart source' });
  if (sourceU8.length > MAX_SOURCE_BYTES) return jsonResp(413, { ok: false, error: 'source exceeds max size' });
  for (let i = 0; i < sourceU8.length; i++) {
    if (sourceU8[i] === 0) return jsonResp(400, { ok: false, error: 'source contains NUL byte' });
  }
  const srcSha = await sha256Hex(sourceU8);
  if (payload.sha256 !== undefined && payload.sha256 !== srcSha) {
    return jsonResp(400, { ok: false, error: 'sha256 mismatch' });
  }

  let iconU8 = null;
  let iconSha = 'none';
  if (payload.icon_bmp_base64) {
    if (typeof payload.icon_bmp_base64 !== 'string') return jsonResp(400, { ok: false, error: 'invalid icon_bmp_base64' });
    try { iconU8 = decodeBase64(payload.icon_bmp_base64); } catch (e) { return jsonResp(400, { ok: false, error: 'bad base64 icon' }); }
    const bmpErr = validateBmp24x24(iconU8);
    if (bmpErr) return jsonResp(400, { ok: false, error: bmpErr });
    iconSha = await sha256Hex(iconU8);
    if (payload.icon_sha256 !== undefined && payload.icon_sha256 !== 'none' && payload.icon_sha256 !== iconSha) {
      return jsonResp(400, { ok: false, error: 'icon_sha256 mismatch' });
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
      return jsonResp(400, { ok: false, error: 'invalid Ed25519 signature' });
    }
    sigVerified = true;
    entry.official = officialPubKeys.includes(pubkey);
  }
  if (kind === 'bootloader' && (!sigVerified || !entry.official)) {
    return jsonResp(403, { ok: false, error: 'bootloader releases require official signature' });
  }

  const pubToken = request.headers.get('x-publish-token') || '';
  const pubTokenHash = pubToken ? await sha256Hex(enc.encode(pubToken)) : '';

  const catalog = await loadMergedCatalog(env, request.url);
  const existing = catalog.carts.find((c) => c.slug === slug);
  if (existing) {
    if (entry.version_code <= existing.version_code) {
      return jsonResp(409, { ok: false, error: 'version_code must be greater than existing' });
    }
    if (existing.official && !entry.official) {
      return jsonResp(403, { ok: false, error: 'official cart requires official signature' });
    }
    if (existing.pubkey && !(sigVerified && entry.pubkey === existing.pubkey) && !entry.official) {
      return jsonResp(403, { ok: false, error: 'author key mismatch' });
    }
    const existingAuth = (await kv.get('auth:' + slug, 'json')) || {};
    if (existingAuth.publish_token_sha256 && pubTokenHash !== existingAuth.publish_token_sha256 && !entry.official) {
      return jsonResp(403, { ok: false, error: 'publish token mismatch' });
    }
  }

  await kv.put('cart:' + slug, payload.source);
  if (iconU8) {
    await kv.put('icon:' + slug, iconU8.buffer.slice(iconU8.byteOffset, iconU8.byteOffset + iconU8.byteLength));
  }
  await kv.put('meta:' + slug, JSON.stringify(entry));
  if (!existing && pubTokenHash) {
    await kv.put('auth:' + slug, JSON.stringify({ publish_token_sha256: pubTokenHash }));
  }
  const slugs = (await kv.get('index:slugs', 'json')) || [];
  if (!slugs.includes(slug)) {
    slugs.push(slug);
    await kv.put('index:slugs', JSON.stringify(slugs));
  }

  return jsonResp(existing ? 200 : 201, { ok: true, cart: entry });
}

export async function onRequest(context) {
  const { request, env } = context;
  const rawUrl = request.url || '';
  if (rawUrl.includes('..') || rawUrl.includes('%2e') || rawUrl.includes('%2E') ||
      rawUrl.includes('%00') || rawUrl.includes('\\')) {
    return jsonResp(400, { ok: false, error: 'invalid request path' });
  }
  if (request.method === 'OPTIONS') {
    return new Response(null, { status: 204, headers: baseHeaders() });
  }

  const url = new URL(rawUrl);
  const pathname = url.pathname;

  if (pathname === '/api/v1/index.json' || pathname === '/api/v1/carts') {
    if (request.method === 'POST' && pathname === '/api/v1/carts') {
      return handlePostCart(request, env);
    }
    if (request.method !== 'GET') return jsonResp(405, { ok: false, error: 'method not allowed' });
    const catalog = await loadMergedCatalog(env, rawUrl);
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
    catalog.carts = carts;
    return jsonResp(200, catalog);
  }

  if (pathname.startsWith('/api/v1/carts/')) {
    if (request.method !== 'GET') return jsonResp(405, { ok: false, error: 'method not allowed' });
    const rest = pathname.slice('/api/v1/carts/'.length);
    const kv = env && env.EMBER_MARKET_KV;

    if (rest.endsWith('.json') && !rest.includes('/')) {
      const slug = rest.slice(0, -5);
      if (!isValidSlug(slug)) return jsonResp(400, { ok: false, error: 'invalid slug' });
      const catalog = await loadMergedCatalog(env, rawUrl);
      const hit = catalog.carts.find((c) => c.slug === slug);
      if (!hit) return jsonResp(404, { ok: false, error: 'cart not found' });
      return jsonResp(200, { ok: true, cart: hit });
    }

    const parts = rest.split('/');
    if (parts.length === 2 && (parts[1] === 'cart.ember' || parts[1] === 'icon.bmp')) {
      const slug = parts[0];
      if (!isValidSlug(slug)) return jsonResp(400, { ok: false, error: 'invalid slug' });
      if (kv && typeof kv.get === 'function') {
        if (parts[1] === 'cart.ember') {
          const src = await kv.get('cart:' + slug, 'text');
          if (src !== null) return bytesResp(200, enc.encode(src), 'text/plain; charset=utf-8');
        } else {
          const ab = await kv.get('icon:' + slug, 'arrayBuffer');
          if (ab !== null) return bytesResp(200, new Uint8Array(ab), 'image/bmp');
        }
      }
      const asset = await loadStaticAsset(env, rawUrl, '/api/v1/carts/' + slug + '/' + parts[1]);
      if (asset) {
        const buf = new Uint8Array(await asset.arrayBuffer());
        const ctype = parts[1] === 'icon.bmp' ? 'image/bmp' : 'text/plain; charset=utf-8';
        return bytesResp(200, buf, ctype);
      }
      return jsonResp(404, { ok: false, error: 'asset not found' });
    }
    return jsonResp(400, { ok: false, error: 'invalid cart route' });
  }

  return jsonResp(404, { ok: false, error: 'unknown market endpoint' });
}
