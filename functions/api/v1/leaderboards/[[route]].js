// functions/api/v1/leaderboards/[[route]].js - Cloudflare Pages Functions adapter for
// Ember Pocket Global Leaderboards (market-synced scripts, character-limited player IDs).
// Higher route specificity than functions/api/v1/[[route]].js. Pure 7-bit ASCII.

const MIN_TAG_LEN = 3;
const MAX_TAG_LEN = 8;
const MAX_BOARD_LEN = 16;
const MAX_ENTRIES = 50;
const DEFAULT_LIMIT = 20;
const MIN_SCORE = -2000000000;
const MAX_SCORE = 2000000000;
const MAX_LB_BODY_BYTES = 4096;

const DEFAULT_IP_RATE_MAX = 30;
const DEFAULT_TAG_RATE_MAX = 5;
const RATE_WINDOW_SEC = 60;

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

function isValidLeaderboardSlug(slug) {
  if (typeof slug !== 'string') return false;
  if (!/^[a-z][a-z0-9_-]{0,31}$/.test(slug)) return false;
  if (slug === 'launcher' || slug === 'bootloader') return false;
  return true;
}

function normalizePlayerTag(raw) {
  if (typeof raw !== 'string') return null;
  if (raw.length < MIN_TAG_LEN || raw.length > MAX_TAG_LEN) return null;
  const up = raw.toUpperCase();
  if (!/^[A-Z0-9_-]{3,8}$/.test(up)) return null;
  return up;
}

function normalizeBoard(raw) {
  if (raw === undefined || raw === null || raw === '') return 'main';
  if (typeof raw !== 'string') return null;
  if (raw.length < 1 || raw.length > MAX_BOARD_LEN) return null;
  if (!/^[a-z0-9_-]{1,16}$/.test(raw)) return null;
  return raw;
}

function validateScore(raw) {
  if (typeof raw !== 'number' || !Number.isInteger(raw)) return null;
  if (raw < MIN_SCORE || raw > MAX_SCORE) return null;
  return raw;
}

// The highest score a board can give: the best possible run of the game, read from its own rules (a game's spec or test pins
// each number, see console/tests/leaderboard_test.cjs and glasskey_hall_test.cjs). A score above it is refused. A board that is not
// listed is limited by the range above only. The same table is in tools/market/leaderboards.cjs (parity is tested).
const BOARD_MAX_SCORE = {
  ember_pong: { main: 5045 },
  glasskey_hall: { main: 13950, song2: 29900, song3: 36550, song4: 46900 },
};
function boardMaxScore(slug, board) {
  const t = Object.prototype.hasOwnProperty.call(BOARD_MAX_SCORE, slug) ? BOARD_MAX_SCORE[slug] : null;
  if (!t || !Object.prototype.hasOwnProperty.call(t, board)) return null;
  return t[board];
}

function isValidSha256Hex(s) {
  return typeof s === 'string' && /^[0-9a-f]{64}$/.test(s);
}

function clampLimit(raw) {
  if (raw === undefined || raw === null || raw === '') return DEFAULT_LIMIT;
  const n = Number(raw);
  if (!Number.isInteger(n) || n < 1) return DEFAULT_LIMIT;
  return Math.min(n, MAX_ENTRIES);
}

function sortAndRankEntries(list, higherIsBetter) {
  const desc = higherIsBetter !== false;
  const sorted = list.slice().sort((a, b) => {
    if (a.score !== b.score) return desc ? (b.score - a.score) : (a.score - b.score);
    if (a.updated_at !== b.updated_at) return a.updated_at < b.updated_at ? -1 : 1;
    return a.tag < b.tag ? -1 : (a.tag > b.tag ? 1 : 0);
  });
  return sorted.slice(0, MAX_ENTRIES).map((e, i) => ({
    rank: i + 1,
    tag: e.tag,
    score: e.score,
    updated_at: e.updated_at,
  }));
}

function upsertLeaderboardEntry(existingEntries, submission) {
  const higherIsBetter = submission.higherIsBetter !== false;
  const nowIso = submission.nowIso || new Date().toISOString();
  const tag = submission.tag;
  const score = submission.score;

  const list = Array.isArray(existingEntries)
    ? existingEntries.map((e) => ({
        tag: e.tag,
        score: e.score,
        updated_at: e.updated_at || nowIso,
      }))
    : [];

  const idx = list.findIndex((e) => e.tag === tag);
  let improved = false;
  let bestScore = score;

  if (idx >= 0) {
    const prev = list[idx].score;
    const isBetter = higherIsBetter ? (score > prev) : (score < prev);
    if (isBetter) {
      list[idx] = { tag, score, updated_at: nowIso };
      improved = true;
      bestScore = score;
    } else {
      bestScore = prev;
    }
  } else {
    list.push({ tag, score, updated_at: nowIso });
    improved = true;
    bestScore = score;
  }

  const ranked = sortAndRankEntries(list, higherIsBetter);
  const found = ranked.find((e) => e.tag === tag);
  return {
    entries: ranked,
    bestScore,
    rank: found ? found.rank : 0,
    improved,
  };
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

function envPositiveInt(env, key, fallback) {
  if (!env || env[key] === undefined) return fallback;
  const n = Number(env[key]);
  return Number.isInteger(n) && n >= 0 ? n : fallback;
}

async function checkKvRateLimit(kv, ip, slug, tag, env) {
  const ipMax = envPositiveInt(env, 'EMBER_LB_RATE_IP_MAX', DEFAULT_IP_RATE_MAX);
  const tagMax = envPositiveInt(env, 'EMBER_LB_RATE_TAG_MAX', DEFAULT_TAG_RATE_MAX);
  const nowSec = Math.floor(Date.now() / 1000);

  const ipKey = 'rl:lb:ip:' + ip;
  const tagKey = 'rl:lb:tag:' + ip + ':' + slug + ':' + tag;

  const ipRecent = ((await kv.get(ipKey, 'json')) || []).filter((t) => nowSec - t < RATE_WINDOW_SEC);
  if (ipMax > 0 && ipRecent.length >= ipMax) {
    return { ok: false, error: 'rate limit exceeded (ip)' };
  }
  const tagRecent = ((await kv.get(tagKey, 'json')) || []).filter((t) => nowSec - t < RATE_WINDOW_SEC);
  if (tagMax > 0 && tagRecent.length >= tagMax) {
    return { ok: false, error: 'rate limit exceeded (player tag)' };
  }

  if (ipMax > 0) {
    ipRecent.push(nowSec);
    await kv.put(ipKey, JSON.stringify(ipRecent), { expirationTtl: RATE_WINDOW_SEC + 5 });
  }
  if (tagMax > 0) {
    tagRecent.push(nowSec);
    await kv.put(tagKey, JSON.stringify(tagRecent), { expirationTtl: RATE_WINDOW_SEC + 5 });
  }
  return { ok: true };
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
  const rest = url.pathname.slice(prefix.length);
  if (!rest || rest.includes('/')) {
    return jsonResp(400, { ok: false, error: 'invalid leaderboard route' });
  }
  const slug = rest;
  if (!isValidLeaderboardSlug(slug)) {
    return jsonResp(400, { ok: false, error: 'invalid cart slug' });
  }
  if (!(await marketGameSlugExists(env, rawUrl, slug))) {
    return jsonResp(404, { ok: false, error: 'cart not found in market catalog' });
  }

  const kv = env && env.EMBER_MARKET_KV;

  if (request.method === 'GET') {
    const boardParam = url.searchParams.get('board');
    const board = normalizeBoard(boardParam === null ? 'main' : boardParam);
    if (!board) {
      return jsonResp(400, { ok: false, error: 'invalid board (must be 1..16 lowercase ASCII chars [a-z0-9_-])' });
    }
    const limit = clampLimit(url.searchParams.get('limit'));
    let entries = [];
    if (kv && typeof kv.get === 'function') {
      const rec = await kv.get('lb:' + slug + ':' + board, 'json');
      if (rec && Array.isArray(rec.entries)) {
        entries = sortAndRankEntries(rec.entries, rec.higher_is_better !== false).slice(0, limit);
      }
    }
    return jsonResp(200, { ok: true, slug, board, entries });
  }

  if (request.method === 'POST') {
    if (!kv || typeof kv.put !== 'function' || typeof kv.get !== 'function') {
      return jsonResp(503, { ok: false, error: 'leaderboard storage unavailable (EMBER_MARKET_KV not bound)' });
    }

    const rawBuf = new Uint8Array(await request.arrayBuffer());
    if (rawBuf.length > MAX_LB_BODY_BYTES) {
      return jsonResp(413, { ok: false, error: 'request body too large' });
    }

    let payload;
    try {
      payload = JSON.parse(new TextDecoder().decode(rawBuf));
    } catch (e) {
      return jsonResp(400, { ok: false, error: 'invalid JSON body' });
    }
    if (!payload || typeof payload !== 'object') {
      return jsonResp(400, { ok: false, error: 'invalid JSON body' });
    }

    const tag = normalizePlayerTag(payload.tag);
    if (!tag) {
      return jsonResp(400, { ok: false, error: 'invalid player tag (must be 3..8 ASCII chars [A-Z0-9_-])' });
    }
    const board = normalizeBoard(payload.board);
    if (!board) {
      return jsonResp(400, { ok: false, error: 'invalid board (must be 1..16 lowercase ASCII chars [a-z0-9_-])' });
    }
    const score = validateScore(payload.score);
    if (score === null) {
      return jsonResp(400, { ok: false, error: 'invalid score (must be integer in [-2000000000, 2000000000])' });
    }
    const cap = boardMaxScore(slug, board);
    if (cap !== null && (score < 0 || score > cap)) {
      return jsonResp(400, { ok: false, error: 'score is not possible on this board (must be in [0, ' + cap + '])' });
    }
    if (payload.higher_is_better !== undefined && typeof payload.higher_is_better !== 'boolean') {
      return jsonResp(400, { ok: false, error: 'higher_is_better must be boolean' });
    }
    if (payload.cart_sha256 !== undefined && payload.cart_sha256 !== '' && !isValidSha256Hex(payload.cart_sha256)) {
      return jsonResp(400, { ok: false, error: 'invalid cart_sha256' });
    }
    if (payload.version_code !== undefined && payload.version_code !== 0) {
      if (typeof payload.version_code !== 'number' || !Number.isInteger(payload.version_code) ||
          payload.version_code < 0 || payload.version_code > 2147483647) {
        return jsonResp(400, { ok: false, error: 'invalid version_code' });
      }
    }

    const ip = request.headers.get('cf-connecting-ip') || 'unknown';
    const rl = await checkKvRateLimit(kv, ip, slug, tag, env);
    if (!rl.ok) {
      return jsonResp(429, { ok: false, error: rl.error });
    }

    const kvKey = 'lb:' + slug + ':' + board;
    const stored = await kv.get(kvKey, 'json');
    const existing = stored || { higher_is_better: true, entries: [] };
    // The direction of a board is fixed by the first score that creates it; later senders cannot turn it round.
    const higherIsBetter = (!stored && payload.higher_is_better !== undefined)
      ? payload.higher_is_better
      : (existing.higher_is_better !== false);
    const up = upsertLeaderboardEntry(existing.entries, {
      tag,
      score,
      higherIsBetter,
      nowIso: new Date().toISOString(),
    });
    await kv.put(kvKey, JSON.stringify({
      slug,
      board,
      higher_is_better: higherIsBetter,
      entries: up.entries,
    }));

    return jsonResp(200, {
      ok: true,
      slug,
      board,
      tag,
      rank: up.rank,
      best_score: up.bestScore,
      improved: up.improved,
      entries: up.entries.slice(0, DEFAULT_LIMIT),
    });
  }

  return jsonResp(405, { ok: false, error: 'method not allowed' });
}
