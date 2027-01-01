// functions/api/v1/leaderboards/[[route]].js - Cloudflare Pages Functions adapter for
// Ember Pocket Global Leaderboards (market-synced scripts, character-limited player IDs).
// Higher route specificity than functions/api/v1/[[route]].js. Pure 7-bit ASCII.
// The rules are in tools/market/rules.cjs (the local server uses the same file), the store in tools/market/kv_store.cjs.

import R from '../../../../tools/market/rules.cjs';
import S from '../../../../tools/market/kv_store.cjs';

const DEFAULT_IP_RATE_MAX = 30;
const DEFAULT_TAG_RATE_MAX = 5;
const RATE_WINDOW_MS = 60000;

function baseHeaders(extra) {
  return Object.assign({
    'Access-Control-Allow-Origin': '*',
    'Access-Control-Allow-Methods': 'GET, POST, OPTIONS',
    'Access-Control-Allow-Headers': 'Content-Type',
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

async function marketGameSlugExists(env, requestUrl, slug) {
  const kv = env && env.EMBER_MARKET_KV;
  if (kv && typeof kv.get === 'function') {
    // a cart that was delisted or deleted by a moderator has no scoreboard any more (same rule as the catalog)
    // the state of a community cart has its own key; a shipped cart's lives in mod:static; records of an earlier version are in stats:v1
    const own = await kv.get('status:' + slug, 'json');
    let ovr = own && typeof own === 'object' ? own : null;
    if (!ovr) {
      const mod = await kv.get('mod:static', 'json');
      const st = await kv.get('stats:v1', 'json');
      ovr = (mod && mod.overrides && mod.overrides[slug]) || (st && st.cart_overrides && typeof st.cart_overrides === 'object' ? st.cart_overrides[slug] : null);
      if (mod && mod.deleted && mod.deleted[slug]) return false;
      if (st && Array.isArray(st.deleted_slugs) && st.deleted_slugs.includes(slug) && !(ovr && ovr.status)) return false;
    }
    if (ovr && ovr.status && ovr.status !== 'active') return false;
    const meta = await kv.get('meta:' + slug, 'json');
    if (meta && typeof meta === 'object' && meta.slug === slug && meta.kind !== 'bootloader') {
      return true;
    }
  }
  if (env && env.ASSETS && typeof env.ASSETS.fetch === 'function') {
    try {
      const u = new URL('/api/v1/index.json', requestUrl);
      const r = await env.ASSETS.fetch(new Request(u.toString(), { method: 'GET' }));
      if (r.ok) {
        const idx = await r.json();
        if (idx && Array.isArray(idx.carts)) {
          return idx.carts.some((c) => c && c.slug === slug && c.kind !== 'bootloader');
        }
      }
    } catch (e) { /* ignore */ }
  }
  return false;
}

// Counted in memory, all at once and before the store is asked anything: requests that come at the same moment are counted one by one.
function takeRate(kv, env, sender, slug, tag) {
  const rates = S.memoryOf(kv).rates;
  const ipMax = S.envNumber(env, 'EMBER_LB_RATE_IP_MAX', DEFAULT_IP_RATE_MAX);
  const tagMax = S.envNumber(env, 'EMBER_LB_RATE_TAG_MAX', DEFAULT_TAG_RATE_MAX);
  const tagKey = 'lb:tag:' + sender + ':' + slug + ':' + tag;
  if (ipMax > 0 && rates.count('lb:ip:' + sender, RATE_WINDOW_MS) >= ipMax) return 'rate limit exceeded (ip)';
  if (tagMax > 0 && !rates.take(tagKey, tagMax, RATE_WINDOW_MS)) return 'rate limit exceeded (player tag)';
  if (ipMax > 0) rates.take('lb:ip:' + sender, ipMax, RATE_WINDOW_MS);
  return '';
}

export async function onRequest(context) {
  const { request, env } = context;
  const rawUrl = request.url || '';
  if (rawUrl.includes('..') || rawUrl.includes('%2e') || rawUrl.includes('%2E') ||
      rawUrl.includes('%2f') || rawUrl.includes('%2F') || rawUrl.includes('%5c') ||
      rawUrl.includes('%5C') || rawUrl.includes('%00') || rawUrl.includes('\\')) {
    return jsonResp(400, { ok: false, error: 'invalid request path' });
  }
  if (request.method === 'OPTIONS') {
    return new Response(null, { status: 204, headers: baseHeaders() });
  }

  const url = new URL(rawUrl);
  const prefix = '/api/v1/leaderboards/';
  if (!url.pathname.startsWith(prefix)) {
    return jsonResp(404, { ok: false, error: 'unknown leaderboard endpoint' });
  }
  const slug = url.pathname.slice(prefix.length);
  if (!slug || slug.includes('/')) {
    return jsonResp(400, { ok: false, error: 'invalid leaderboard route' });
  }
  if (!R.isValidLeaderboardSlug(slug)) {
    return jsonResp(400, { ok: false, error: 'invalid cart slug' });
  }

  const kv = env && env.EMBER_MARKET_KV;
  const unknownCart = () => jsonResp(404, { ok: false, error: 'cart not found in market catalog' });

  if (request.method === 'GET') {
    if (!(await marketGameSlugExists(env, rawUrl, slug))) return unknownCart();
    const boardParam = url.searchParams.get('board');
    const board = R.normalizeBoard(boardParam === null ? 'main' : boardParam);
    if (!board) {
      return jsonResp(400, { ok: false, error: 'invalid board (must be 1..16 lowercase ASCII chars [a-z0-9_-])' });
    }
    const limit = R.clampLimit(url.searchParams.get('limit'));
    const entries = kv && typeof kv.get === 'function' ? (await S.readBoard(kv, env, slug, board)).slice(0, limit) : [];
    return jsonResp(200, { ok: true, slug, board, entries });
  }

  if (request.method === 'POST') {
    // scores come from the site's own pages and from programs, which send no Origin
    if (!R.originMayPost(request.headers.get('origin'), url.origin, S.csvSet(env && env.EMBER_ALLOWED_ORIGINS))) {
      return jsonResp(403, { ok: false, error: 'scores are taken from the site itself only' });
    }
    if (!kv || typeof kv.put !== 'function' || typeof kv.get !== 'function') {
      if (!(await marketGameSlugExists(env, rawUrl, slug))) return unknownCart();
      return jsonResp(503, { ok: false, error: 'leaderboard storage unavailable (EMBER_MARKET_KV not bound)' });
    }

    const rawBuf = new Uint8Array(await request.arrayBuffer());
    if (rawBuf.length > R.MAX_LB_BODY_BYTES) {
      return jsonResp(413, { ok: false, error: 'request body too large' });
    }
    let payload;
    try {
      payload = JSON.parse(new TextDecoder().decode(rawBuf));
    } catch (e) {
      return jsonResp(400, { ok: false, error: 'invalid JSON body' });
    }
    const sub = R.checkSubmission(slug, payload);
    if (!sub.ok) return jsonResp(sub.status, { ok: false, error: sub.error });

    const sender = R.senderOf(request.headers.get('cf-connecting-ip'));
    const limited = takeRate(kv, env, sender, slug, sub.tag);
    if (limited) return jsonResp(429, { ok: false, error: limited });
    if (!(await marketGameSlugExists(env, rawUrl, slug))) return unknownCart();

    const r = await S.submitScore(kv, env, slug, sub, sender);
    if (r.status !== 200) return jsonResp(r.status, { ok: false, error: r.error });
    return jsonResp(200, {
      ok: true, slug, board: sub.board, tag: sub.tag,
      rank: r.rank, best_score: r.best_score, improved: r.improved, entries: r.entries,
    });
  }

  if (!(await marketGameSlugExists(env, rawUrl, slug))) return unknownCart();
  return jsonResp(405, { ok: false, error: 'method not allowed' });
}
