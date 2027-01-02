// tools/market/rules.cjs - the rules that the two Market servers share: the Pages Functions (functions/api/v1/, which import this file)
// and the local server (tools/market/server.cjs). No storage and no HTTP here, and nothing that only Node has. Pure 7-bit ASCII.
'use strict';

const BOARD_TABLE = require('./boards.json');   // made from the games' sources by board_table.cjs
const W = require('../../web/console/board_words.js');   // the boards a game names itself: the page reads the same lines for the practice board

// ---- Scoreboards: names, scores, the table ----
const MIN_TAG_LEN = 3;
const MAX_TAG_LEN = 8;
const MAX_BOARD_LEN = 16;
const MAX_ENTRIES = 50;
const DEFAULT_LIMIT = 20;
const MIN_SCORE = -2000000000;
const MAX_SCORE = 2000000000;
const MAX_LB_BODY_BYTES = 4096;
// Boards of a community cart whose text does not name them (it makes the names while it runs, a board a day for example): so many new ones one
// sender may open in a day, and so many a cart may have.
const BOARDS_OF_A_SENDER = 20;
const MAX_BOARDS_MADE = 2000;

function has(obj, key) { return Object.prototype.hasOwnProperty.call(obj, key); }

function isValidLeaderboardSlug(slug) {
  return typeof slug === 'string' && /^[a-z][a-z0-9_-]{0,31}$/.test(slug) && slug !== 'launcher' && slug !== 'bootloader';
}

function normalizePlayerTag(raw) {
  if (typeof raw !== 'string' || raw.length < MIN_TAG_LEN || raw.length > MAX_TAG_LEN) return null;
  const up = raw.toUpperCase();
  return /^[A-Z0-9_-]{3,8}$/.test(up) ? up : null;
}

function normalizeBoard(raw) {
  if (raw === undefined || raw === null || raw === '') return 'main';
  if (typeof raw !== 'string' || raw.length > MAX_BOARD_LEN) return null;
  return /^[a-z0-9_-]{1,16}$/.test(raw) ? raw : null;
}

function validateScore(raw) {
  if (typeof raw !== 'number' || !Number.isInteger(raw)) return null;
  return raw < MIN_SCORE || raw > MAX_SCORE ? null : raw;
}

function clampLimit(raw) {
  if (raw === undefined || raw === null || raw === '') return DEFAULT_LIMIT;
  const n = Number(raw);
  return !Number.isInteger(n) || n < 1 ? DEFAULT_LIMIT : Math.min(n, MAX_ENTRIES);
}

// A game that ships with the site, and the row of one of its boards: { best: 'high' | 'low', max: number | null, why }, and where the lowest value is the
// best one (a time) also min: nobody can be faster.
// max null: nobody can say what the highest score is (why says it in words), only the range above limits it.
function isShippedName(slug) { return BOARD_TABLE.names.includes(slug); }
// Every other game may name its boards in its text (`// @board ...`, web/console/board_words.js); they are kept with its entry when it is published:
// `boards`, and `boards_turned` (below). `game` is that entry, here and in what follows; for a name of the site it counts nothing, whatever stands in it.
function ownBoards(slug, game) { return !isShippedName(slug) && game && Array.isArray(game.boards) ? game.boards : []; }
function boardRule(slug, board, game) {
  if (!isShippedName(slug)) return W.ruleFor(ownBoards(slug, game), board);
  const g = has(BOARD_TABLE.games, slug) ? BOARD_TABLE.games[slug] : null;
  return g && has(g, board) ? g[board] : null;
}
// The boards a text names, when it is published: { ok, boards } or { ok: false, error }.
function checkBoards(slug, source) {
  const r = isShippedName(slug) ? { boards: [], error: '' } : W.boardsOf(source);
  return r.error ? { ok: false, error: r.error } : { ok: true, boards: r.boards };
}
// What players read of them: words of the author like the title, so whoever looks at the title looks at these too.
function boardLabels(entry) { return entry && Array.isArray(entry.boards) ? entry.boards.map((b) => String(b.label)) : []; }
// A list belongs to a kind of value. Points (and the boards of a game that names none) stand under the board's own name, `fewest` and `time` each beside it: when an
// update changes the kind of a board, it begins with an empty list, and the old one stays as it is and comes back if the kind does.
const SHELVES = { fewest: '.l', time: '.t' };
const SHELF = /^[a-z0-9_-]{1,16}(?:\.[lt])?$/;
function shelfOf(board, rule) { return board + ((rule && rule.own && SHELVES[rule.kind]) || ''); }
function shelvesOf(board) { return [board, board + SHELVES.fewest, board + SHELVES.time]; }
// Which of the scores of a list count on a board its game has named: those within what the game says is possible. (Each kind has a list of its own, so nobody asks which way
// round the list was made: a stranger's first score may have said anything.) The others are left out of what is shown and nowhere else: limits can be a mistake.
function counts(rule, score) {
  return !rule || !rule.own || (score >= rule.min && (rule.max === null || score <= rule.max));
}
function countingOf(rule, rec) {
  return rec && Array.isArray(rec.entries) ? rec.entries.filter((e) => !!e && counts(rule, e.score)) : [];
}
function restOf(rule, rec) {
  return rec && Array.isArray(rec.entries) ? rec.entries.filter((e) => !!e && !counts(rule, e.score)) : [];
}
// The limits in short, for a list that is kept as it was seen under them; undefined where a game says none.
function limitsOf(rule) { return rule && rule.own ? rule.min + ':' + rule.max : undefined; }
// Players keep the version they have. One from before a board changed its kind still sends the old kind, so the entry says since which version a board counts what it
// counts now, and a score of an earlier one is refused. `before` is what the entry takes the place of, or what was noted when the name was given up: a game that comes
// back may begin with a lower number than it had, so the number that is noted is above every one before it, and checkSubmission lets the version of now pass by itself.
const MAX_TURNED = 48;
// The highest number this name ever had, also in a life before: kept (version_top) while the version of now is below it.
function topOf(e) { return Math.max((e && e.version_top) || 0, (e && e.version_code) || 0); }
function noteTurned(entry, before) {
  delete entry.version_top;
  if (topOf(before) > entry.version_code) entry.version_top = topOf(before);
  const kinds = (e) => new Map(ownBoards(entry.slug, e).map((b) => [b.board, b.kind]));
  const was = kinds(before);
  const is = kinds(entry);
  const turned = new Map(Object.entries((before && before.boards_turned) || {}));
  for (const b of before ? new Set([...was.keys(), ...is.keys()]) : []) {
    if ((was.get(b) || 'points') !== (is.get(b) || 'points')) turned.set(b, Math.max(entry.version_code, topOf(before) + 1));
  }
  delete entry.boards_turned;
  if (turned.size) entry.boards_turned = Object.fromEntries(Array.from(turned).sort((a, b) => b[1] - a[1]).slice(0, MAX_TURNED));
}
function boardMaxScore(slug, board) {
  const r = boardRule(slug, board);
  return r ? r.max : null;
}

// Does the text of a cart name this board? 'yes', 'no', or 'maybe' when it makes board names while it runs.
function textNamesBoard(source, board) {
  if (board === 'main') return 'yes';
  if (typeof source !== 'string' || !source) return 'maybe';
  if (source.includes('"' + board + '"')) return 'yes';
  return /\blb_(?:board|fetch)\s*\(\s*[^"\s)]/.test(source.replace(/\bfn\s+lb_/g, 'fn ')) ? 'maybe' : 'no';
}

// The boards of a game of the site as a player can choose from them, in the order of the game: [{ board, label }], the label being the game's own name for it
// (a game with one board has none and needs none), or those another game names. null for a cart that names none.
function boardList(slug, game) {
  if (!isShippedName(slug)) { const own = ownBoards(slug, game); return own.length ? W.listOf(own) : null; }
  const g = has(BOARD_TABLE.games, slug) ? BOARD_TABLE.games[slug] : {};
  return Object.keys(g).filter((b) => !g[b].earlier).map((b) => (g[b].label ? { board: b, label: g[b].label } : { board: b }));
}
// What a page has to know of a board to show it: which end is the good one, how the game writes its values (the table's `show`), and the boards of the
// game. Empty for a cart that is not in the table and names none: bare numbers, the way round its first score gave it, and nobody knows its boards.
function boardFacts(slug, board, game) {
  const r = boardRule(slug, board, game), boards = boardList(slug, game);
  return Object.assign({}, r ? { best: r.best } : {}, r && r.show ? { show: r.show } : {}, boards ? { boards } : {});
}
// What a sender posts, checked as far as it can be without the store. `game` is the game's entry where it is known already; without it the boards a game
// names itself are not looked at, so a server that looks the game up afterwards asks once more.
function checkSubmission(slug, payload, game) {
  const no = (error) => ({ ok: false, status: 400, error });
  if (!payload || typeof payload !== 'object') return no('invalid JSON body');
  const tag = normalizePlayerTag(payload.tag);
  if (!tag) return no('invalid player tag (must be 3..8 ASCII chars [A-Z0-9_-])');
  const board = normalizeBoard(payload.board);
  if (!board) return no('invalid board (must be 1..16 lowercase ASCII chars [a-z0-9_-])');
  const score = validateScore(payload.score);
  if (score === null) return no('invalid score (must be integer in [-2000000000, 2000000000])');
  const rule = boardRule(slug, board, game);
  if (!rule && ownBoards(slug, game).length) return no('this game has no such board');
  const least = (rule && rule.min) || 0;
  if (rule && (score < least || (rule.max !== null && score > rule.max))) {
    return no('score is not possible on this board (must be in [' + least + ', ' + (rule.max === null ? MAX_SCORE : rule.max) + '])');
  }
  if (payload.higher_is_better !== undefined && typeof payload.higher_is_better !== 'boolean') return no('higher_is_better must be boolean');
  if (payload.cart_sha256 !== undefined && payload.cart_sha256 !== '' && !(typeof payload.cart_sha256 === 'string' && /^[0-9a-f]{64}$/.test(payload.cart_sha256))) return no('invalid cart_sha256');
  const vc = payload.version_code;
  if (vc !== undefined && vc !== 0 && !(Number.isInteger(vc) && vc >= 0 && vc <= 2147483647)) return no('invalid version_code');
  const since = !isShippedName(slug) && game && game.boards_turned && has(game.boards_turned, board) ? game.boards_turned[board] : 0;
  // the version that is in the Market counts whatever its number is, unless the sender says it plays another text
  const now = !!game && vc === game.version_code;
  const other = now && !!payload.cart_sha256 && !!game.sha256 && payload.cart_sha256 !== game.sha256;
  if (since && (other || !(now || vc >= since))) return no('this board counts something else since version_code ' + since + ' of the game: the score is from an older version');
  return { ok: true, tag, board, score, rule, higher: rule ? rule.best !== 'low' : payload.higher_is_better };
}

function isBetter(a, b, higherIsBetter) { return higherIsBetter !== false ? a > b : a < b; }

// The best score of each name out of any number of lists, best first. A lower score never takes the place of a higher one. `removed`
// holds, for a name an administrator took off the board, the time it was: what is not younger than that is left out.
function bestOfEach(lists, higherIsBetter, removed) {
  const best = new Map();
  for (const list of lists) {
    if (!Array.isArray(list)) continue;
    for (const e of list) {
      if (!e || typeof e.tag !== 'string' || validateScore(e.score) === null) continue;
      if (removed && has(removed, e.tag) && !(Date.parse(e.updated_at) > removed[e.tag])) continue;
      const cur = best.get(e.tag);
      if (!cur || isBetter(e.score, cur.score, higherIsBetter) || (e.score === cur.score && String(e.updated_at) < String(cur.updated_at))) {
        best.set(e.tag, { tag: e.tag, score: e.score, updated_at: e.updated_at });
      }
    }
  }
  return rankAll(Array.from(best.values()), higherIsBetter);
}

function rankAll(list, higherIsBetter) {
  return list.slice().sort((a, b) => {
    if (a.score !== b.score) return isBetter(a.score, b.score, higherIsBetter) ? -1 : 1;
    if (a.updated_at !== b.updated_at) return a.updated_at < b.updated_at ? -1 : 1;
    return a.tag < b.tag ? -1 : (a.tag > b.tag ? 1 : 0);
  }).map((e, i) => ({ rank: i + 1, tag: e.tag, score: e.score, updated_at: e.updated_at }));
}
function sortAndRankEntries(list, higherIsBetter) { return rankAll(list, higherIsBetter).slice(0, MAX_ENTRIES); }

function upsertLeaderboardEntry(existingEntries, submission) {
  const higher = submission.higherIsBetter !== false;
  const now = submission.nowIso || new Date().toISOString();
  const list = (Array.isArray(existingEntries) ? existingEntries : []).map((e) => ({ tag: e.tag, score: e.score, updated_at: e.updated_at || now }));
  const prev = list.find((e) => e.tag === submission.tag);
  const improved = !prev || isBetter(submission.score, prev.score, higher);
  const entries = bestOfEach([list, [{ tag: submission.tag, score: submission.score, updated_at: now }]], higher).slice(0, MAX_ENTRIES);
  const found = entries.find((e) => e.tag === submission.tag);
  return { entries, bestScore: improved ? submission.score : prev.score, rank: found ? found.rank : 0, improved };
}

// ---- The head of a cart's text ----
// `// @cart.<key>: <value>` in the first 32 lines; of each line the first 200 characters are looked at, so the work does not grow with the line.
const HEAD_LINES = 32;
const HEAD_LINE_CHARS = 200;
function headOf(source) {
  const out = [];
  if (typeof source !== 'string') return out;
  for (const line of source.split(/\r?\n/, HEAD_LINES)) {
    const m = /^\s*\/\/\s*@cart\.([a-z_]+)\s*:(.*)$/.exec(line.slice(0, HEAD_LINE_CHARS));
    if (m && m[2].trim()) out.push([m[1], m[2].trim()]);
  }
  return out;
}
// 'pocket' or 'plus' when the text says which console it is for, else ''
function shellOf(source) {
  for (const [key, value] of headOf(source)) {
    const v = value.toLowerCase();
    if (key === 'shell' && (v === 'pocket' || v === 'plus')) return v;
  }
  return '';
}
function resolveShell(wanted, source) {
  if (wanted === undefined || wanted === null || wanted === '') return { ok: true, shell: shellOf(source) || 'pocket' };
  if (wanted === 'pocket' || wanted === 'plus') return { ok: true, shell: wanted };
  return { ok: false, status: 400, error: 'shell must be "pocket" or "plus"' };
}

// ---- Names ----
// A name of a game of the site (boards.json, "names"), also when it is written with other dashes: kept for the site.
const KEPT_NAMES = new Set(BOARD_TABLE.names.map((n) => n.replace(/[-_]/g, '')));
function isKeptName(slug) { return KEPT_NAMES.has(String(slug || '').replace(/[-_]/g, '')); }
// Two carts under one name, one that ships with the site and one in the store: the one of the site counts, unless the other is an official
// release that is not older. The list, the download, the scoreboards and a removal all ask here.
function storeWins(storeCart, shippedCart) {
  return !shippedCart || (storeCart.official === true && storeCart.version_code >= shippedCart.version_code);
}

// The author of a community cart is the handle of its account, spelled as the sender likes it. When another account of the same handle has carts
// under it here already (`carts`: with author, owner_id and owner_handle), a few letters of its own are added to this one's.
function authorOf(wanted, person, carts) {
  const low = (x) => String(x || '').trim().toLowerCase();
  const handle = person.handle;
  if (carts.some((c) => c.owner_id && c.owner_id !== person.id && low(c.owner_handle) === low(handle) && low(c.author) === low(handle))) {
    let h = 2166136261;
    for (let i = 0; i < person.id.length; i++) h = Math.imul(h ^ person.id.charCodeAt(i), 16777619) >>> 0;
    return handle.slice(0, 15) + '-' + (h % 1679616).toString(36).padStart(4, '0');
  }
  return low(wanted) === low(handle) ? String(wanted).trim() : handle;
}

// A name whose cart was removed (`grave`: { by_admin, owner_id, official, version_code }). Returns what is said to the sender, or null when the name
// may be taken. What an administrator removed is brought back by an administrator only; what its author removed by the author, an
// administrator or an official release. An official release comes back with a higher number than the one that was removed.
function nameTaken(grave, who, entry) {
  if (!grave) return null;
  const may = who.admin || (!grave.by_admin && (entry.official || (!!grave.owner_id && who.id === grave.owner_id)));
  if (!may) return { status: 403, error: 'this name was used by another cart; ask an admin' };
  if (grave.official && entry.official && entry.version_code <= (grave.version_code || 0)) return { status: 409, error: 'version_code must be greater than that of the removed release (' + grave.version_code + ')' };
  return null;
}

// Is there room for one more community cart? `carts`: every cart with its state. Counted are the carts that are public; those that wait or are held
// back take no place from anybody (but there is an end to them too). An account of less than a week has `newMax` carts.
const MAX_COMMUNITY_CARTS_DEFAULT = 300;
const MAX_CARTS_PER_AUTHOR = 20;
const NEW_ACCOUNT_CARTS = 2;
const NEW_ACCOUNT_MS = 7 * 24 * 3600000;
function roomFor(carts, person, max, newMax) {
  const community = carts.filter((c) => !c.official && !c.preloaded);
  if (community.filter((c) => c.status === 'active').length >= max || community.length >= 4 * max) return { status: 503, error: 'the Market has no room for another community cart right now' };
  if (!person) return null;
  const mine = community.filter((c) => c.owner_id === person.id).length;
  if (mine >= MAX_CARTS_PER_AUTHOR) return { status: 429, error: 'an author may keep at most ' + MAX_CARTS_PER_AUTHOR + ' carts' };
  const young = person.role !== 'trusted' && Date.now() - (Date.parse(person.created_at || '') || 0) < NEW_ACCOUNT_MS;
  if (young && mine >= newMax) return { status: 429, error: 'an account may have ' + newMax + ' carts in its first week' };
  return null;
}

// ---- Moderation ----
// Does an administrator hold this cart back? (A cart that waits for its review is pending too, but nobody decided that.)
function isHeld(state) {
  return !!state && (state.status === 'rejected' || state.status === 'delisted' || (state.status === 'pending' && state.decided_by === 'admin'));
}

// ---- The log ----
// What administrators decided is one log, what everybody else does (publishing, removing an own cart) another: however much happens in the
// second, the first keeps its entries. A sign-in is not logged, the account has the time of the last one.
const MAX_DECISIONS = 1000;
const MAX_EVENTS = 100;
function isDecision(e) { return !!e && typeof e.action === 'string' && e.action.startsWith('admin.'); }
// newest first: a log that holds both kinds, each up to its own number
function trimLog(log) {
  let d = 0;
  let o = 0;
  return log.filter((e) => (isDecision(e) ? ++d <= MAX_DECISIONS : ++o <= MAX_EVENTS));
}
// the newest 50 for the administrators' page: decisions, and at least ten of the others when there are as many
function recentLog(log) {
  const newest = (list) => list.slice().sort((a, b) => (a.ts < b.ts ? 1 : (a.ts > b.ts ? -1 : 0)));
  const decisions = newest(log.filter(isDecision));
  const others = newest(log.filter((e) => !isDecision(e)));
  const d = decisions.slice(0, 50 - Math.min(10, others.length));
  return newest(d.concat(others.slice(0, 50 - d.length)));
}

// ---- Limits ----
// Counts of the last minutes in memory. take() has no wait in it, so requests that come at the same moment are counted one after the other.
class RateWindow {
  constructor(maxKeys) { this.map = new Map(); this.maxKeys = maxKeys || 5000; }
  count(key, windowMs, now) {
    const t = now === undefined ? Date.now() : now;
    const recent = (this.map.get(key) || []).filter((x) => t - x < windowMs);
    if (recent.length) this.map.set(key, recent); else this.map.delete(key);
    return recent.length;
  }
  take(key, max, windowMs, now) {
    const t = now === undefined ? Date.now() : now;
    if (this.count(key, windowMs, t) >= max) return false;
    const list = this.map.get(key) || [];
    list.push(t);
    this.map.delete(key);          // the newest key is last
    this.map.set(key, list);
    while (this.map.size > this.maxKeys) this.map.delete(this.map.keys().next().value);
    return true;
  }
}

// One sender of a moment: an IPv4 address, or the /64 network of an IPv6 one. What is counted for a day is counted for the home (homeOf): a
// provider gives a home up to 256 such networks, a /56.
function homeOf(ip) {
  const s = senderOf(ip);
  if (!s.endsWith('::/64')) return s;
  const g = s.slice(0, -5).split(':');
  while (g.length < 4) g.push('0');
  return g.slice(0, 3).concat([(parseInt(g[3], 16) & 0xff00).toString(16)]).join(':') + '::/56';
}
function senderOf(ip) {
  const s = String(ip || 'unknown').toLowerCase();
  if (!s.includes(':')) return s;
  const mapped = /^::ffff:(\d+\.\d+\.\d+\.\d+)$/.exec(s);
  if (mapped) return mapped[1];
  const [head, tail] = s.split('::');
  const a = head ? head.split(':') : [];
  const b = tail ? tail.split(':') : [];
  const full = s.includes('::') ? a.concat(Array(Math.max(0, 8 - a.length - b.length)).fill('0'), b) : a;
  return full.slice(0, 4).map((x) => x.replace(/^0+(?=.)/, '')).join(':') + '::/64';
}

// May a page of this origin send scores here? A program (the handheld) sends no Origin. Otherwise the site's own pages may, those the
// settings name, and a page on this computer when the server runs on this computer.
function isLoopbackHost(h) {
  const x = String(h || '').toLowerCase().replace(/^\[|\]$/g, '');
  return x === 'localhost' || x === '::1' || /^127\.\d{1,3}\.\d{1,3}\.\d{1,3}$/.test(x);
}
function originMayPost(origin, ownOrigin, allowed) {
  if (!origin) return true;
  if (origin === ownOrigin || (allowed && allowed.has(origin))) return true;
  try { return isLoopbackHost(new URL(origin).hostname) && isLoopbackHost(new URL(ownOrigin).hostname); } catch (e) { return false; }
}

// ---- What a cart may ask of the graphics chip ----
// The console refuses these carts itself when it loads them (console/core/console_shader.cpp); here they are refused when they are published, so that
// a player with an older program never gets one. Any mention counts, in a comment or a text too: a wrong no costs the author a word, a wrong yes more.
const MAX_SHADERS = 32;
const MARK_REACH = 64;   // so many characters of blanks and comments may stand between the `@` and its word; more is counted as a shader

// How many `@shader` a text holds. The language takes blanks and comments between `@` and `shader`, so a plain search would miss some. Linear in the text.
function countShaders(source) {
  let n = 0;
  for (let i = source.indexOf('@'); i >= 0; i = source.indexOf('@', i + 1)) {
    let j = i + 1;
    const end = j + MARK_REACH;
    for (;;) {
      if (j >= end) break;
      const c = source.charCodeAt(j);
      if (c === 32 || (c >= 9 && c <= 13)) { j++; continue; }
      if (c !== 47) break;
      const d = source[j + 1];
      if (d !== '/' && d !== '*') break;
      let k = j + 2;
      while (k < end && k < source.length && (d === '/' ? source[k] !== '\n' : !(source[k] === '*' && source[k + 1] === '/'))) k++;
      if (k >= end) { j = end; break; }
      j = k + (d === '/' ? 1 : 2);
    }
    if (j >= end || (source.startsWith('shader', j) && !/[A-Za-z0-9_]/.test(source.charAt(j + 6)))) n++;
  }
  return n;
}

// What a cart's text may ask of the chip: { ok: true } or { ok: false, error }.
function checkShaders(source) {
  const n = countShaders(source);
  if (n > MAX_SHADERS) return { ok: false, error: 'a cart may have ' + MAX_SHADERS + ' shaders, this one has ' + n };
  const own = n ? /(?:^|[^A-Za-z0-9_])(__[A-Za-z0-9_]{0,40})/.exec(source.replace(/(^|[^A-Za-z0-9_])_+(?![A-Za-z0-9_])/g, '$1')) : null;
  if (own) return { ok: false, error: 'names that begin with two underscores are the console\'s own, a cart with a shader cannot use them: ' + own[1] };
  return { ok: true };
}

module.exports = {
  MIN_TAG_LEN, MAX_TAG_LEN, MAX_BOARD_LEN, MAX_ENTRIES, DEFAULT_LIMIT, MIN_SCORE, MAX_SCORE, MAX_LB_BODY_BYTES, BOARDS_OF_A_SENDER, MAX_BOARDS_MADE,
  isValidLeaderboardSlug, normalizePlayerTag, normalizeBoard, validateScore, clampLimit,
  BOARD_TABLE, isShippedName, boardRule, boardFacts, boardList, boardMaxScore, checkBoards, boardLabels, noteTurned, shelfOf, shelvesOf, SHELF, counts, countingOf, restOf, limitsOf, textNamesBoard, checkSubmission,
  isBetter, bestOfEach, rankAll, sortAndRankEntries, upsertLeaderboardEntry,
  MAX_SHADERS, countShaders, checkShaders,
  headOf, shellOf, resolveShell, MAX_DECISIONS, MAX_EVENTS, isDecision, trimLog, recentLog, isKeptName, storeWins, authorOf,
  nameTaken, roomFor, MAX_COMMUNITY_CARTS_DEFAULT, MAX_CARTS_PER_AUTHOR, NEW_ACCOUNT_CARTS, isHeld, RateWindow, senderOf, homeOf, isLoopbackHost, originMayPost,
};
