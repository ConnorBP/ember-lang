// tools/market/leaderboards.cjs - Global leaderboards backend module for market-synced carts.
// Enforces character-limited player IDs (3..8 uppercase ASCII [A-Z0-9_-]), board names
// (1..16 lowercase [a-z0-9_-]), bounded integer scores, best-score upsert, top-50 cap,
// and dual per-IP + per-(ip, slug, tag) rate limiting. Pure 7-bit ASCII.
'use strict';

const fs = require('fs');
const path = require('path');

const R = require('./rules.cjs');
const { MAX_LB_BODY_BYTES, DEFAULT_LIMIT, isValidLeaderboardSlug, normalizeBoard, clampLimit, sortAndRankEntries, upsertLeaderboardEntry } = R;

const DEFAULT_IP_RATE_MAX = 30;
const DEFAULT_TAG_RATE_MAX = 5;
const DEFAULT_RATE_WINDOW_MS = 60000;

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
  const rates = new R.RateWindow();

  function boardFilePath(slug, board) {
    if (!dataDirCanon) return null;
    if (!isValidLeaderboardSlug(slug)) return null;
    if (!R.SHELF.test(board)) return null;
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

  function checkSubmitRateLimit(ip, slug, tag) {
    const sender = R.senderOf(ip);
    if (ipRateMax > 0 && rates.count('ip:' + sender, rateWindowMs) >= ipRateMax) return { ok: false, error: 'rate limit exceeded (ip)' };
    if (tagRateMax > 0 && !rates.take('tag:' + sender + '|' + slug + '|' + tag, tagRateMax, rateWindowMs)) return { ok: false, error: 'rate limit exceeded (player tag)' };
    if (ipRateMax > 0) rates.take('ip:' + sender, ipRateMax, rateWindowMs);
    return { ok: true };
  }

  // A game of the site has the boards of the table; another cart those its text names, those it has, and some whose names it makes while it runs.
  function boardIsOpen(slug, board, rule, rec, cartText, ip) {
    if (rule) return true;
    if (rec.created && !R.isShippedName(slug)) return true;
    if (!cartText && R.isShippedName(slug)) return false;
    const named = R.textNamesBoard(cartText, board);
    return named === 'yes' || (named === 'maybe' && listBoards(slug).length < R.MAX_BOARDS_MADE && rates.take('names:' + R.homeOf(ip), R.BOARDS_OF_A_SENDER, 24 * 3600000));
  }

  // `game` is the game's entry: the boards it names itself (rules.cjs)
  function getEntries(slug, board, limit, game) {
    const rule = R.boardRule(slug, board, game);
    const rec = loadBoard(slug, R.shelfOf(board, rule));
    const lim = clampLimit(limit);
    const ranked = rule && rule.own ? R.bestOfEach([R.countingOf(rule, rec)], rule.best !== 'low') : sortAndRankEntries(rec.entries, rec.higher_is_better);
    return ranked.slice(0, lim);
  }

  function submitScore(ip, slug, payload, cartText, game) {
    const sub = R.checkSubmission(slug, payload, game);
    if (!sub.ok) return sub;
    const { tag, board, score, rule } = sub;

    const rl = checkSubmitRateLimit(ip, slug, tag);
    if (!rl.ok) {
      return { ok: false, status: 429, error: rl.error };
    }

    const shelf = R.shelfOf(board, rule);
    const rec = loadBoard(slug, shelf);
    if (!boardIsOpen(slug, board, rule, rec, cartText, ip)) return { ok: false, status: 400, error: 'this game has no such board' };
    // The table says which way round a board is; that of another cart is fixed by the first score that creates it.
    const higherIsBetter = rule ? rule.best !== 'low' : ((!rec.created && sub.higher !== undefined) ? sub.higher : rec.higher_is_better);
    const own = rule && rule.own;
    const up = upsertLeaderboardEntry(own ? R.bestOfEach([R.countingOf(rule, rec)], higherIsBetter) : rec.entries, {
      tag,
      score,
      higherIsBetter,
      nowIso: new Date().toISOString(),
    });
    saveBoard(slug, shelf, {
      higher_is_better: higherIsBetter,
      entries: own ? up.entries.concat(R.restOf(rule, rec).slice(0, 4 * R.MAX_ENTRIES)) : up.entries,      // (limits that are a mistake take nobody's score away)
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
    const gameOf = deps.gameOf;          // the entry of a game that players may have, or null

    const rest = urlObj.pathname.slice('/api/v1/leaderboards/'.length);
    if (!rest || rest.includes('/')) {
      return sendJson(res, 400, { ok: false, error: 'invalid leaderboard route' });
    }
    const slug = rest;
    if (!isValidLeaderboardSlug(slug)) {
      return sendJson(res, 400, { ok: false, error: 'invalid cart slug' });
    }
    const game = gameOf(slug);
    if (!game) {
      return sendJson(res, 404, { ok: false, error: 'cart not found in market catalog' });
    }

    if (req.method === 'GET') {
      const boardParam = urlObj.searchParams.get('board');
      const board = normalizeBoard(boardParam === null ? 'main' : boardParam);
      if (!board) {
        return sendJson(res, 400, { ok: false, error: 'invalid board (must be 1..16 lowercase ASCII chars [a-z0-9_-])' });
      }
      const limit = clampLimit(urlObj.searchParams.get('limit'));
      const entries = getEntries(slug, board, limit, game);
      return sendJson(res, 200, Object.assign({ ok: true, slug, board }, R.boardFacts(slug, board, game), { entries }));
    }

    if (req.method === 'POST') {
      if (deps.originMayPost && !deps.originMayPost(req)) {
        return sendJson(res, 403, { ok: false, error: 'scores are taken from the site itself only' });
      }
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
      const result = submitScore(ip, slug, payload, deps.cartText ? deps.cartText(slug) : null, game);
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
      if (key.startsWith(slug + ':') && memBoards.get(key).created) names.add(key.slice(slug.length + 1));
    }
    if (dataDirCanon && isValidLeaderboardSlug(slug)) {
      const slugDir = path.resolve(dataDirCanon, slug);
      if (slugDir.startsWith(dataDirCanon + path.sep) && fs.existsSync(slugDir)) {
        for (const f of fs.readdirSync(slugDir)) {
          if (f.endsWith('.json') && R.SHELF.test(f.slice(0, -5))) names.add(f.slice(0, -5));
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
    else if (normalizeBoard(board) === board) targets = R.shelvesOf(board);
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
    submitScore,
    handleRequest,
    listBoards,
    removeEntry,
  };
}

module.exports = Object.assign({ createLeaderboardStore }, R);
