// tools/market/leaderboards.cjs - Global leaderboards backend module for market-synced carts.
// Enforces character-limited player IDs (3..8 uppercase ASCII [A-Z0-9_-]), board names
// (1..16 lowercase [a-z0-9_-]), bounded integer scores, best-score upsert, top-50 cap,
// and dual per-IP + per-(ip, slug, tag) rate limiting. Pure 7-bit ASCII.
'use strict';

const fs = require('fs');
const path = require('path');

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
const DEFAULT_RATE_WINDOW_MS = 60000;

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
  const capped = sorted.slice(0, MAX_ENTRIES);
  return capped.map((e, i) => ({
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

function atomicWriteJson(destPath, obj) {
  const dir = path.dirname(destPath);
  fs.mkdirSync(dir, { recursive: true });
  const tmp = path.join(dir, '.' + path.basename(destPath) + '.' + process.pid + '.' + Date.now() + '.tmp');
  fs.writeFileSync(tmp, JSON.stringify(obj, null, 2) + '\n', 'utf8');
  fs.renameSync(tmp, destPath);
}

function createLeaderboardStore(opts) {
  const options = opts || {};
  const dataDir = options.dataDir ? path.resolve(options.dataDir) : null;
  let dataDirCanon = null;
  if (dataDir) {
    fs.mkdirSync(dataDir, { recursive: true });
    dataDirCanon = fs.realpathSync(dataDir);
  }

  const ipRateMax = options.rateLimitIpMax === undefined ? DEFAULT_IP_RATE_MAX : options.rateLimitIpMax;
  const tagRateMax = options.rateLimitTagMax === undefined ? DEFAULT_TAG_RATE_MAX : options.rateLimitTagMax;
  const rateWindowMs = options.rateLimitWindowMs || DEFAULT_RATE_WINDOW_MS;

  const memBoards = new Map(); // key: slug + ':' + board -> { higher_is_better, entries }
  const ipBuckets = new Map();
  const tagBuckets = new Map();

  function boardFilePath(slug, board) {
    if (!dataDirCanon) return null;
    if (!isValidLeaderboardSlug(slug)) return null;
    if (!normalizeBoard(board)) return null;
    const slugDir = path.resolve(dataDirCanon, slug);
    if (!slugDir.startsWith(dataDirCanon + path.sep)) return null;
    const fp = path.resolve(slugDir, board + '.json');
    if (!fp.startsWith(slugDir + path.sep)) return null;
    return fp;
  }

  function loadBoard(slug, board) {
    const key = slug + ':' + board;
    if (memBoards.has(key)) return memBoards.get(key);
    const fp = boardFilePath(slug, board);
    if (fp && fs.existsSync(fp)) {
      try {
        const raw = JSON.parse(fs.readFileSync(fp, 'utf8'));
        if (raw && typeof raw === 'object' && Array.isArray(raw.entries)) {
          const rec = {
            higher_is_better: raw.higher_is_better !== false,
            entries: raw.entries,
            created: true,
          };
          memBoards.set(key, rec);
          return rec;
        }
      } catch (e) { /* fall through to empty */ }
    }
    const empty = { higher_is_better: true, entries: [], created: false };
    memBoards.set(key, empty);
    return empty;
  }

  function saveBoard(slug, board, rec) {
    const key = slug + ':' + board;
    rec.created = true;
    memBoards.set(key, rec);
    const fp = boardFilePath(slug, board);
    if (fp) {
      atomicWriteJson(fp, {
        slug,
        board,
        higher_is_better: rec.higher_is_better !== false,
        entries: rec.entries,
      });
    }
  }

  function checkBucket(map, key, maxCount, now) {
    if (maxCount <= 0) return true;
    const recent = (map.get(key) || []).filter((t) => now - t < rateWindowMs);
    if (recent.length >= maxCount) {
      map.set(key, recent);
      return false;
    }
    recent.push(now);
    map.set(key, recent);
    return true;
  }

  function checkSubmitRateLimit(ip, slug, tag) {
    const now = Date.now();
    // Check tag bucket first so an IP check does not consume a token on failure
    if (ipRateMax > 0) {
      const recentIp = (ipBuckets.get(ip) || []).filter((t) => now - t < rateWindowMs);
      if (recentIp.length >= ipRateMax) {
        ipBuckets.set(ip, recentIp);
        return { ok: false, error: 'rate limit exceeded (ip)' };
      }
    }
    const tagKey = ip + '|' + slug + '|' + tag;
    if (tagRateMax > 0) {
      const recentTag = (tagBuckets.get(tagKey) || []).filter((t) => now - t < rateWindowMs);
      if (recentTag.length >= tagRateMax) {
        tagBuckets.set(tagKey, recentTag);
        return { ok: false, error: 'rate limit exceeded (player tag)' };
      }
    }
    checkBucket(ipBuckets, ip, ipRateMax, now);
    checkBucket(tagBuckets, tagKey, tagRateMax, now);
    return { ok: true };
  }

  function getEntries(slug, board, limit) {
    const rec = loadBoard(slug, board);
    const lim = clampLimit(limit);
    const ranked = sortAndRankEntries(rec.entries, rec.higher_is_better);
    return ranked.slice(0, lim);
  }

  function submitScore(ip, slug, payload) {
    if (!payload || typeof payload !== 'object') {
      return { ok: false, status: 400, error: 'invalid JSON body' };
    }
    const tag = normalizePlayerTag(payload.tag);
    if (!tag) {
      return { ok: false, status: 400, error: 'invalid player tag (must be 3..8 ASCII chars [A-Z0-9_-])' };
    }
    const board = normalizeBoard(payload.board);
    if (!board) {
      return { ok: false, status: 400, error: 'invalid board (must be 1..16 lowercase ASCII chars [a-z0-9_-])' };
    }
    const score = validateScore(payload.score);
    if (score === null) {
      return { ok: false, status: 400, error: 'invalid score (must be integer in [-2000000000, 2000000000])' };
    }
    const cap = boardMaxScore(slug, board);
    if (cap !== null && (score < 0 || score > cap)) {
      return { ok: false, status: 400, error: 'score is not possible on this board (must be in [0, ' + cap + '])' };
    }
    if (payload.higher_is_better !== undefined && typeof payload.higher_is_better !== 'boolean') {
      return { ok: false, status: 400, error: 'higher_is_better must be boolean' };
    }
    if (payload.cart_sha256 !== undefined && payload.cart_sha256 !== '' && !isValidSha256Hex(payload.cart_sha256)) {
      return { ok: false, status: 400, error: 'invalid cart_sha256' };
    }
    if (payload.version_code !== undefined && payload.version_code !== 0) {
      if (typeof payload.version_code !== 'number' || !Number.isInteger(payload.version_code) ||
          payload.version_code < 0 || payload.version_code > 2147483647) {
        return { ok: false, status: 400, error: 'invalid version_code' };
      }
    }

    const rl = checkSubmitRateLimit(ip, slug, tag);
    if (!rl.ok) {
      return { ok: false, status: 429, error: rl.error };
    }

    const rec = loadBoard(slug, board);
    // The direction of a board is fixed by the first score that creates it; later senders cannot turn it round.
    const higherIsBetter = (!rec.created && payload.higher_is_better !== undefined)
      ? payload.higher_is_better
      : rec.higher_is_better;
    const up = upsertLeaderboardEntry(rec.entries, {
      tag,
      score,
      higherIsBetter,
      nowIso: new Date().toISOString(),
    });
    saveBoard(slug, board, {
      higher_is_better: higherIsBetter,
      entries: up.entries,
    });
    return {
      ok: true,
      status: 200,
      body: {
        ok: true,
        slug,
        board,
        tag,
        rank: up.rank,
        best_score: up.bestScore,
        improved: up.improved,
        entries: up.entries.slice(0, DEFAULT_LIMIT),
      },
    };
  }

  async function handleRequest(req, res, urlObj, deps) {
    const sendJson = deps.sendJson;
    const readBoundedBody = deps.readBoundedBody;
    const slugExists = deps.slugExists;

    const rest = urlObj.pathname.slice('/api/v1/leaderboards/'.length);
    if (!rest || rest.includes('/')) {
      return sendJson(res, 400, { ok: false, error: 'invalid leaderboard route' });
    }
    const slug = rest;
    if (!isValidLeaderboardSlug(slug)) {
      return sendJson(res, 400, { ok: false, error: 'invalid cart slug' });
    }
    if (!slugExists(slug)) {
      return sendJson(res, 404, { ok: false, error: 'cart not found in market catalog' });
    }

    if (req.method === 'GET') {
      const boardParam = urlObj.searchParams.get('board');
      const board = normalizeBoard(boardParam === null ? 'main' : boardParam);
      if (!board) {
        return sendJson(res, 400, { ok: false, error: 'invalid board (must be 1..16 lowercase ASCII chars [a-z0-9_-])' });
      }
      const limit = clampLimit(urlObj.searchParams.get('limit'));
      const entries = getEntries(slug, board, limit);
      return sendJson(res, 200, { ok: true, slug, board, entries });
    }

    if (req.method === 'POST') {
      let bodyBuf;
      try {
        bodyBuf = await readBoundedBody(req, MAX_LB_BODY_BYTES);
      } catch (e) {
        return sendJson(res, e.status || 400, { ok: false, error: e.message || 'bad body' });
      }
      let payload;
      try {
        payload = JSON.parse(bodyBuf.toString('utf8'));
      } catch (e) {
        return sendJson(res, 400, { ok: false, error: 'invalid JSON body' });
      }
      const ip = (req.socket && req.socket.remoteAddress) || 'unknown';
      const result = submitScore(ip, slug, payload);
      if (!result.ok) {
        return sendJson(res, result.status || 400, { ok: false, error: result.error });
      }
      return sendJson(res, result.status || 200, result.body);
    }

    return sendJson(res, 405, { ok: false, error: 'method not allowed' });
  }

  // Names of the boards a cart has: those posted to in this run and those on disk.
  function listBoards(slug) {
    const names = new Set();
    for (const key of memBoards.keys()) {
      if (key.startsWith(slug + ':')) names.add(key.slice(slug.length + 1));
    }
    if (dataDirCanon && isValidLeaderboardSlug(slug)) {
      const slugDir = path.resolve(dataDirCanon, slug);
      if (slugDir.startsWith(dataDirCanon + path.sep) && fs.existsSync(slugDir)) {
        for (const f of fs.readdirSync(slugDir)) {
          if (f.endsWith('.json') && normalizeBoard(f.slice(0, -5)) === f.slice(0, -5)) names.add(f.slice(0, -5));
        }
      }
    }
    return Array.from(names).sort();
  }

  // Admin moderation: removes a player (by tag, any case) from one board, or from every board of the cart when board is
  // null. Returns { removed: count, boards: [names that changed] }. Callers must have checked the admin role.
  function removeEntry(slug, tag, board) {
    const out = { removed: 0, boards: [] };
    const tagUp = typeof tag === 'string' ? tag.toUpperCase() : '';
    if (!isValidLeaderboardSlug(slug) || !tagUp) return out;
    let targets;
    if (board === null || board === undefined) targets = listBoards(slug);
    else if (normalizeBoard(board) === board) targets = [board];
    else return out;
    for (const b of targets) {
      const rec = loadBoard(slug, b);
      const kept = rec.entries.filter((e) => !(e && typeof e.tag === 'string' && e.tag.toUpperCase() === tagUp));
      if (kept.length === rec.entries.length) continue;
      out.removed += rec.entries.length - kept.length;
      out.boards.push(b);
      saveBoard(slug, b, { higher_is_better: rec.higher_is_better, entries: kept });
    }
    return out;
  }

  return {
    getEntries,
    removeEntry,
    submitScore,
    handleRequest,
    listBoards,
    removeEntry,
  };
}

module.exports = {
  MIN_TAG_LEN,
  MAX_TAG_LEN,
  MAX_BOARD_LEN,
  MAX_ENTRIES,
  DEFAULT_LIMIT,
  MIN_SCORE,
  MAX_SCORE,
  MAX_LB_BODY_BYTES,
  isValidLeaderboardSlug,
  normalizePlayerTag,
  normalizeBoard,
  validateScore,
  BOARD_MAX_SCORE,
  boardMaxScore,
  clampLimit,
  sortAndRankEntries,
  upsertLeaderboardEntry,
  createLeaderboardStore,
};
