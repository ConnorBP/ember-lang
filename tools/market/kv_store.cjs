// tools/market/kv_store.cjs - how the Pages Functions (functions/api/v1/) keep things in Cloudflare KV. Pure 7-bit ASCII.
//
// What KV is: a store of keys without "change this if nobody else did". An answer can be up to a minute old in another place, two
// writers of one key leave the work of one of them, a key takes one write a second, and the free plan has 1,000 writes, 1,000 deletes
// and 1,000 lists a day (100,000 reads). So: what may not get lost has a key of its own that is written once and never changed; what
// is only quicker to read (a view) may be wrong for a moment and is made again from those keys.
'use strict';

const R = require('./rules.cjs');

// ---- What this copy of the program remembers by itself (a few minutes to hours; each place in the world has its own) ----
const memories = new WeakMap();
function memoryOf(kv) {
  let m = memories.get(kv);
  if (!m) {
    m = {
      id: crypto.randomUUID().slice(0, 8),
      rates: new R.RateWindow(),
      boards: new Map(),                                   // board -> { until, value }
      listing: new Map(),                                  // board (or "index") -> when a request here last listed it
      lists: { left: LISTS_AT_ONCE, at: 0, pausedUntil: 0 },
      day: newDay(''),
      newCarts: [],                                        // { slug, owner_id, status, at }: published here a moment ago, perhaps not in the list yet
      refused: 0,                                          // requests over a limit, not stored yet
      installs: { waiting: [], busy: false, left: COUNTS_AT_ONCE, at: 0 },
    };
    memories.set(kv, m);
  }
  return m;
}

async function getJson(kv, key) {
  const v = await kv.get(key, 'json');
  return v && typeof v === 'object' ? v : null;
}
async function kvDelete(kv, key) {
  if (kv && typeof kv.delete === 'function') await kv.delete(key);
  else if (kv && typeof kv.put === 'function') await kv.put(key, 'null', { expirationTtl: 60 });
}
function envNumber(env, key, fallback) {
  if (!env || env[key] === undefined || env[key] === '') return fallback;
  const n = Number(env[key]);
  return Number.isInteger(n) && n >= 0 ? n : fallback;
}

function csvSet(val) {
  return new Set(typeof val === 'string' ? val.split(',').map((x) => x.trim()).filter(Boolean) : []);
}

// The body of a request, at most `max` bytes: a longer one is refused by what it says of itself, or as soon as that much of it has come.
async function readBody(request, max) {
  const tooLarge = () => Object.assign(new Error('request body too large'), { status: 413 });
  if (Number(request.headers.get('content-length')) > max) throw tooLarge();
  if (!request.body) return new Uint8Array(0);
  const reader = request.body.getReader();
  const parts = [];
  let size = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    size += value.byteLength;
    if (size > max) {
      try { await reader.cancel(); } catch (e) { /* it is over anyway */ }
      throw tooLarge();
    }
    parts.push(value);
  }
  const out = new Uint8Array(size);
  let at = 0;
  for (const p of parts) { out.set(p, at); at += p.byteLength; }
  return out;
}

// ---- The day's writes that need no account ----
// Scores and the counters of downloads are written for anybody. Together they may take this many of the store's writes of a day (UTC),
// so that signing in, publishing and the admin pages have theirs. `share`: the part of it that this kind of write may fill, so that
// scores have the rest (a view or a counter can wait). EMBER_ANON_WRITES_PER_DAY: another number, 0 for no limit.
// The count is exact in one copy of the program (no wait between looking and counting); the copies tell one another their own sums of the day, every
// DAY_TELL writes. A copy may end before that (on a quiet site most do): until its first telling each write is told with the chance of one in DAY_TELL,
// and then as DAY_TELL and the telling itself, so that on the whole as many are told as were made.
// Where they tell it: sixteen records, day:<date> (the only one of earlier versions, so it goes on counting) and day:<date>:1 to :15. A place sees for a
// minute what it wrote itself, and not what another wrote over it: copies that always used the same record would never hear one another while they are
// busy. So each telling goes to a record this copy has not written for a minute, and says all it knows of the others as well: what one telling writes
// over stands in the next. Everybody reads all sixteen in one call: before its first write, and then once a minute while it is busy (ten writes since the last
// time; a slow one every ten minutes). Who knows already that the day is used up need not ask again: the sums only grow.
// Together the copies can go past the limit by a little.
const ANON_WRITES_PER_DAY = 600;
const DAY_TELL = 10;
const DAY_RECORDS = 16;
const DAY_HEAR_MS = 60000;
const DAY_HEAR_SLOW_MS = 600000;
const dayKey = (name, i) => 'day:' + name + (i ? ':' + i : '');
function newDay(name) { return { name, mine: 0, told: 0, drawn: 0, others: 0, known: {}, readAt: 0, readMine: 0, wrote: new Array(DAY_RECORDS).fill(0) }; }
async function mayWrite(kv, env, writes, share) {
  const max = envNumber(env, 'EMBER_ANON_WRITES_PER_DAY', ANON_WRITES_PER_DAY);
  if (max === 0) return true;
  const full = (d) => d.others + d.mine + writes > max * (share || 1);
  if (full(today(kv))) return false;
  const d = await hearDay(kv);
  if (full(d)) return false;
  d.mine += writes;
  return true;
}
// this copy's numbers of the day
function today(kv) {
  const d = memoryOf(kv).day;
  const name = new Date(Date.now()).toISOString().slice(0, 10);
  if (d.name !== name) Object.assign(d, newDay(name));
  return d;
}
// the same, with what the others have told
async function hearDay(kv) {
  const m = memoryOf(kv);
  const d = today(kv);
  const name = d.name;
  const first = d.readAt === 0;         // until the first answer is there, every request asks for itself: none may go on as if nobody had written anything
  const age = Date.now() - d.readAt;
  if (age <= DAY_HEAR_MS || (age <= DAY_HEAR_SLOW_MS && d.mine - d.readMine < DAY_TELL)) return d;
  if (!first) d.readAt = Date.now();
  d.readMine = d.mine;
  let all = null;
  try { all = await getMany(kv, Array.from({ length: DAY_RECORDS }, (_, i) => dayKey(name, i))); } catch (e) { /* what is known already */ }
  if (d.name !== name) return d;        // (midnight went by)
  if (all) for (const rec of all.values()) heard(d, rec, m.id);
  if (first) d.readAt = Date.now();
  return d;
}
// Sums only grow, so the largest one that was heard of a copy is the newest.
function heard(d, rec, me) {
  if (rec) for (const k of Object.keys(rec)) if (k !== me && Number.isInteger(rec[k]) && rec[k] > (d.known[k] || 0)) d.known[k] = rec[k];
  d.others = Object.values(d.known).reduce((a, b) => a + b, 0);
}
// after the writes: tell the other copies now and then. Each copy writes its own sum of the day, so a lost telling is made good by the next one.
async function tellDay(kv) {
  const m = memoryOf(kv);
  const d = m.day;
  const now = Date.now();
  const untold = d.mine - d.told;
  const drawn = d.told === 0 && d.mine > d.drawn && Math.random() < (d.mine - d.drawn) / DAY_TELL;
  d.drawn = d.mine;
  if (untold < DAY_TELL && !drawn) return;
  const free = d.wrote.map((t, i) => i).filter((i) => now - d.wrote[i] > DAY_HEAR_MS);
  if (free.length <= DAY_RECORDS / 2 && untold < 4 * DAY_TELL) return;      // (in a storm more rarely: what it has just written itself it cannot hear others from)
  d.mine += 1;                          // this telling is a write too
  d.told = Math.max(d.mine, DAY_TELL + 1);
  const at = free.length ? free[Math.floor(Math.random() * free.length)] : d.wrote.indexOf(Math.min(...d.wrote));
  d.wrote[at] = now;
  const key = dayKey(d.name, at);
  try {
    heard(d, await getJson(kv, key), m.id);
    await kv.put(key, JSON.stringify(Object.assign({}, d.known, { [m.id]: d.told })), { expirationTtl: 2 * 24 * 3600 });
  } catch (e) { /* the next one tells it */ }
}

// May the counters be stored now? COUNTS_AT_ONCE times in a row, then once every COUNT_EVERY_MS.
const COUNTS_AT_ONCE = 20;
const COUNT_EVERY_MS = 10 * 60000;
function mayCount(kv) { return takeOne(memoryOf(kv).installs, COUNTS_AT_ONCE, COUNT_EVERY_MS); }
function takeOne(b, most, everyMs) {
  const now = Date.now();
  b.left = Math.min(most, b.left + (b.at ? (now - b.at) / everyMs : 0));
  b.at = now;
  if (b.left < 1) return false;
  b.left -= 1;
  return true;
}

// ---- Lists ----
// A list request is as rare as a write, so looking at a board must not cost one each time: at most LISTS_AT_ONCE in a row and one more every
// LIST_EVERY_MS. A store that refuses is left alone for ten minutes; the views are shown meanwhile.
const LISTS_AT_ONCE = 50;
const LIST_EVERY_MS = 4 * 60000;
function mayList(kv, always) {
  const l = memoryOf(kv).lists;
  if (typeof kv.list !== 'function' || Date.now() < l.pausedUntil) return false;
  return always ? true : takeOne(l, LISTS_AT_ONCE, LIST_EVERY_MS);
}
// Every key with this prefix, at most `maxKeys`; null when the store does not answer.
// enough: ends earlier, when this says so of what was found.
async function listKeys(kv, prefix, maxKeys, enough) {
  const out = [];
  let cursor;
  try {
    for (let page = 0; page < 1000; page++) {
      const res = await kv.list(cursor ? { prefix, cursor } : { prefix });
      for (const k of (res && Array.isArray(res.keys) ? res.keys : [])) {
        if (k && typeof k.name === 'string' && k.name.startsWith(prefix)) out.push(k);
      }
      if (!res || res.list_complete !== false || !res.cursor || out.length >= maxKeys || (enough && enough(out))) return out;
      cursor = res.cursor;
    }
  } catch (e) {
    memoryOf(kv).lists.pausedUntil = Date.now() + 10 * 60000;
    return null;
  }
  return out;
}

// ---- Many keys at once ----
// Up to 100 keys are one call for the store (a request may make 1,000). Map key -> value or null.
async function getMany(kv, keys) {
  const out = new Map();
  const parts = [];
  for (let i = 0; i < keys.length; i += 100) parts.push(keys.slice(i, i + 100));
  await Promise.all(parts.map(async (part) => {
    let got = null;
    if (part.length > 1) { try { got = await kv.get(part, 'json'); } catch (e) { got = null; } }
    if (got && typeof got.get === 'function') for (const k of part) out.set(k, got.get(k) || null);
    else await Promise.all(part.map(async (k) => { out.set(k, (await kv.get(k, 'json')) || null); }));
  }));
  return out;
}

// ---- What administrators decide ----
// Each decision has a key that only administrators write. Signing in and publishing read it and never write it, so what they write, perhaps from
// a copy a minute old, leaves the decision as it is.
//   ban:<account>    { banned, at, revoked_at }   sessions from before revoked_at are over
//   role:<account>   { role, at }
//   held:<slug>      { status, review_status, review_note, featured, version_code, updated_at }   the state of a community cart
// The same is noted in user:<account> and status:<slug> as well, where earlier versions kept it: it counts there while the key does not exist.

// The account with what was decided about it. `listed`: the settings of the site name it as an administrator.
function personOf(user, ban, role, listed) {
  if (!user) return null;
  const p = Object.assign({}, user);
  if (ban) {
    p.banned = ban.banned === true;
    p.sessions_revoked_at = Math.max(user.sessions_revoked_at || 0, ban.revoked_at || 0);
  }
  if (listed) p.role = 'admin';
  else if (role) p.role = role.role;
  else if (user.boot_admin && user.role === 'admin') p.role = 'author';   // the right came from the settings and ends with them
  return p;
}
async function readPerson(kv, id, isListed) {
  const [user, ban, role] = await Promise.all([getJson(kv, 'user:' + id), getJson(kv, 'ban:' + id), getJson(kv, 'role:' + id)]);
  return { user, ban, role, person: personOf(user, ban, role, !!user && !!isListed && isListed(user)) };
}

// New carts of the last ten minutes that `carts` does not show yet. Who publishes several at the same moment is counted for each.
function newCartsBeside(kv, carts) {
  const m = memoryOf(kv);
  m.newCarts = m.newCarts.filter((c) => Date.now() - c.at < 10 * 60000);
  return m.newCarts.filter((c) => !carts.some((x) => x.slug === c.slug));
}
// (the cart did not come about, or is gone)
function forgetNewCart(kv, slug) { const m = memoryOf(kv); m.newCarts = m.newCarts.filter((c) => c.slug !== slug); }

function isHidden(status) { return status === 'delisted' || status === 'rejected' || status === 'pending'; }

// The state of a community cart: what publishing and the review wrote (`own`) under what an administrator decided (`held`).
// An approval is about the version it was given for; a later one has the state its own publishing gave it. A state that is older than the
// cart (another place may see the new cart before its state) is not taken for an approval when carts wait for one (`queueOn`).
function cartState(own, held, versionCode, queueOn) {
  if (!own && !held) return null;
  const st = Object.assign({}, own || {});
  if (queueOn && st.status === 'active' && Number.isInteger(st.version_code) && st.version_code < versionCode) Object.assign(st, { status: 'pending', review_status: 'in_review' });
  if (!held) return st;
  if (held.featured !== undefined) st.featured = !!held.featured;
  const forThis = isHidden(held.status) || (held.status === 'active' && !(versionCode > held.version_code) && !(st.published_at > held.updated_at));   // (a cart that was published after the approval, under a name that was free again, is another one)
  if (forThis) Object.assign(st, { status: held.status, review_status: held.review_status || (held.status === 'active' ? 'approved' : held.status), review_note: held.review_note || '', decided_by: 'admin' });
  if (!st.updated_at || String(held.updated_at || '') > st.updated_at) st.updated_at = held.updated_at || '';
  return st;
}
function modOf(raw) {
  return {
    overrides: (raw && raw.overrides && typeof raw.overrides === 'object') ? raw.overrides : {},
    deleted: (raw && raw.deleted && typeof raw.deleted === 'object') ? raw.deleted : {},
  };
}
// The state record of a cart: status:<slug> (`own`) of a community cart, mod:static of one that ships with the site, or what an earlier version
// of the program kept in stats:v1.
function ownState(own, stats, mod, slug, dynamic) {
  if (dynamic && own) return own;
  if (!dynamic && mod.overrides[slug]) return mod.overrides[slug];
  const legacy = stats && stats.cart_overrides && stats.cart_overrides[slug];
  return legacy && typeof legacy === 'object' ? legacy : null;
}
// One cart by its name: { meta: the store's record of it or null, fromStore: is it the store's cart that counts, open: may players have it? }.
// `shippedOf(slug)` gives the entry of the cart that ships with the site under this name, or null.
async function lookUp(kv, env, slug, shippedOf) {
  const got = await getMany(kv, ['meta:' + slug, 'status:' + slug, 'held:' + slug, 'mod:static', 'stats:v1']);
  const meta = got.get('meta:' + slug);
  const own = got.get('status:' + slug);
  const held = got.get('held:' + slug);
  const mod = modOf(got.get('mod:static'));
  const stats = got.get('stats:v1') || {};
  const oldGone = Array.isArray(stats.deleted_slugs) && stats.deleted_slugs.includes(slug);   // removed by an earlier version, until a newer state exists
  const shipped = meta || own || held ? await shippedOf(slug) : null;
  const fromStore = meta ? R.storeWins(meta, shipped) : !shipped && !!(own || held);   // a decision about a cart that is gone is not about the site's game of that name
  let st;
  if (fromStore) {
    st = cartState(ownState(own, stats, mod, slug, true), held, meta ? meta.version_code : 0, approvalQueueOn(env));
  } else {
    st = ownState(null, stats, mod, slug, false);
    if (mod.deleted[slug]) return { meta, fromStore, open: false };
  }
  if (oldGone && !(st && st.status)) return { meta, fromStore, open: false };
  return { meta, fromStore, open: !(st && st.status && st.status !== 'active') };
}
function approvalQueueOn(env) {
  if (env && env.EMBER_APPROVAL_QUEUE !== undefined) return String(env.EMBER_APPROVAL_QUEUE) === '1';
  return !!(env && typeof env.EMBER_OPENAI_API_KEY === 'string' && env.EMBER_OPENAI_API_KEY.trim());
}

// ---- Scoreboards ----
//   <board> is the name of a board; the lists of a board whose game counts a time or fewest-is-best in it stand beside it, as <board>.t and <board>.l (rules.cjs, shelfOf).
//   lbe:<slug>:<board>:<h|l><ten digits>:<NAME>:<time>   one score of one player; the whole entry is the key, the value is nothing. Written once,
//       never changed: two players cannot overwrite each other, and a lower score cannot overwrite a higher one. The digits are made so
//       that the best score is the first key. The best entry of a name counts.
//   lb:<slug>:<board>    the board as earlier versions wrote it. Its entries count as they are; only an administrator's removal changes it.
//   lbv:<slug>:<board>   the best 50 as the last writer of a score knew them, and when that was.
//   lbq:<slug>:<board>   the best 50 as a visitor found them in the keys, and when that was. It is right when that was three minutes or more after
//       the last score (lbv): by then every place knows every key. Writers and visitors have a key each, so a visitor who has not heard of a
//       score yet cannot hide it.
//   lbx:<slug>:<board>   the names an administrator took off, with the time. Entries of that name up to this time are not shown.
//   lbn:<slug>           the boards of a community cart that makes their names while it runs: how many there are, no more.
const SCORES_OF_A_SENDER = 150;      // new bests one sender may store in a day: at most half of what all may write together (EMBER_LB_DAY_IP_MAX; 0 for no limit)
const KEEP_NAMES = 200;              // a score that would be below this place is not kept
const SETTLE_MS = 3 * 60000;         // after this time every place in the world knows a key
const RECHECK_MS = 24 * 3600000;     // and what was found right is looked up again after this
const BOARD_MEMORY_MS = 10000;

function entryKey(slug, board, higher, score, tag, at) {
  const n = higher ? R.MAX_SCORE - score : score - R.MIN_SCORE;
  return 'lbe:' + slug + ':' + board + ':' + (higher ? 'h' : 'l') + String(n).padStart(10, '0') + ':' + tag + ':' + at.toString(36);
}
function readEntryKey(name) {
  const m = /^lbe:([a-z0-9_-]+):([a-z0-9_-]+(?:\.[lt])?):([hl])(\d{10}):([A-Z0-9_-]{3,8}):([0-9a-z]{1,10})$/.exec(name);
  if (!m) return null;
  const higher = m[3] === 'h';
  const at = parseInt(m[6], 36);
  return { key: name, board: m[2], higher, score: higher ? R.MAX_SCORE - Number(m[4]) : Number(m[4]) + R.MIN_SCORE, tag: m[5], at, updated_at: new Date(at).toISOString() };
}

// Was the list of `found` made when everything up to `changed` was known everywhere, and not too long ago? (Both are records with a time `at`.)
function isRight(changed, found, now) {
  return !!found && now >= found.at && now - found.at < RECHECK_MS && !(changed && found.at < changed.at + SETTLE_MS);
}

// (board: the name of the list, R.shelfOf. A game that names its boards says which scores count on them: R.countingOf)
async function readRecords(kv, slug, board, rule) {
  const name = slug + ':' + board;
  const [base, view, found, gone] = await Promise.all([getJson(kv, 'lb:' + name), getJson(kv, 'lbv:' + name), getJson(kv, 'lbq:' + name), getJson(kv, 'lbx:' + name)]);
  return { base, view, found, gone, lists: [base, view, found].map((rec) => R.countingOf(rule, rec)) };
}
async function listEntries(kv, slug, board, rule) {
  const read = (keys) => keys.map((k) => readEntryKey(k.name)).filter((e) => e && R.counts(rule, e.score));
  // the best keys come first. Where a game says what is possible, those that are not may stand before all that count: then a few pages more
  const limited = !!rule && !!rule.own;
  const keys = await listKeys(kv, 'lbe:' + slug + ':' + board + ':', limited ? 5000 : 1000, limited ? (found) => read(found).length >= KEEP_NAMES : undefined);
  return keys ? read(keys) : null;
}
// Which way round a board is: as the table says, or as it was made.
function directionOf(rule, recs, listed) {
  if (rule) return rule.best !== 'low';
  if (recs.base) return recs.base.higher_is_better !== false;
  if (recs.view || recs.found) return (recs.view || recs.found).higher_is_better !== false;
  if (listed && listed.length) return listed.reduce((a, b) => (b.at < a.at ? b : a)).higher;
  return undefined;
}
function newestOf(entries) { return entries.reduce((t, e) => Math.max(t, Date.parse(e.updated_at) || 0), 0); }
async function writeView(kv, key, slug, board, higher, entries, at, rule) {
  await kv.put(key + slug + ':' + board, JSON.stringify({ slug, board, higher_is_better: higher, entries: entries.slice(0, R.MAX_ENTRIES), at, limits: R.limitsOf(rule) }));
}

// The board for a visitor. While the last score is younger than three minutes the keys are listed; the first visitor after that keeps what is found.
async function readBoard(kv, env, slug, boardName, game) {
  const rule = R.boardRule(slug, boardName, game);
  const board = R.shelfOf(boardName, rule);
  const name = slug + ':' + board;
  const m = memoryOf(kv);
  const now = Date.now();
  const kept = m.boards.get(name);
  if (kept && now < kept.until) return kept.value;
  const recs = await readRecords(kv, slug, board, rule);
  const { base, view, found, gone } = recs;
  const right = isRight(view, found, now) && found.limits === R.limitsOf(rule);      // (seen under other limits it is not right any more)
  let listed = null;
  // Visitors of the same moment are shown the records, one of them lists. A board of the site that nobody has played is listed every ten minutes at most, one that
  // another game names not at all: its first score writes a record before its key.
  const any = base || view || found;
  if (!right && ((rule && !rule.own) || any) && !(now - m.listing.get(name) < (any ? 5000 : 10 * 60000)) && mayList(kv)) {
    noteListing(m, name, now);
    listed = await listEntries(kv, slug, board, rule);
  }
  const higher = directionOf(rule, recs, listed) !== false;
  const entries = R.bestOfEach(recs.lists.concat([listed]), higher, gone).slice(0, R.MAX_ENTRIES);
  const quiet = now - Math.max(newestOf(entries), (view && view.at) || 0) >= SETTLE_MS;
  if (listed && quiet && entries.length && (await mayWrite(kv, env, 1, 0.6))) {
    try { await writeView(kv, 'lbq:', slug, board, higher, entries, now, rule); } catch (e) { /* the next visitor */ }
    await tellDay(kv);
  }
  m.boards.delete(name);
  m.boards.set(name, { until: Date.now() + BOARD_MEMORY_MS, value: entries });
  while (m.boards.size > 500) m.boards.delete(m.boards.keys().next().value);
  return entries;
}
function noteListing(m, name, now) {
  m.listing.delete(name);
  m.listing.set(name, now);
  while (m.listing.size > 500) m.listing.delete(m.listing.keys().next().value);
}

// May this board take a score? A game of the site has the boards of the table, and one that names its boards has those (another one was refused before, in
// checkSubmission). Any other cart of the store has those its text names, those it has already,
// and up to MAX_BOARDS_MADE whose names it makes while it runs (`names`: the list with this one, a new one for the sender's count of the day).
async function boardIsOpen(kv, slug, board, rule, recs, fromStore) {
  if (rule) return { ok: true };
  if (!fromStore) return { ok: false };
  if (!R.isShippedName(slug) && (recs.base || recs.view || recs.found)) return { ok: true };
  const text = await kv.get('cart:' + slug, 'text');
  const named = R.textNamesBoard(text, board);
  if (named !== 'maybe') return { ok: named === 'yes' };
  const names = await kv.get('lbn:' + slug, 'json');
  const list = Array.isArray(names) ? names : [];
  if (list.includes(board)) return { ok: true };
  return list.length < R.MAX_BOARDS_MADE ? { ok: true, names: list.concat([board]) } : { ok: false };
}

// Takes one checked score (rules.checkSubmission). Returns { status, error } or { status: 200, rank, best_score, improved, entries }.
async function submitScore(kv, env, slug, sub, home, fromStore) {
  const { tag, score, rule } = sub;
  const board = R.shelfOf(sub.board, rule);
  const now = Date.now();
  const m = memoryOf(kv);
  const recs = await readRecords(kv, slug, board, rule);
  const open = await boardIsOpen(kv, slug, board, rule, recs, fromStore);
  if (!open.ok) return { status: 400, error: 'this game has no such board' };
  let higher = directionOf(rule, recs, null);
  let listed = null;
  if (higher === undefined) {                               // a board without a record: perhaps somebody is making it at this moment
    if (mayList(kv, true)) listed = await listEntries(kv, slug, board, rule);
    higher = directionOf(rule, recs, listed);
    if (higher === undefined) higher = sub.higher !== false;
  }
  const known = recs.lists;
  const mine = { tag, score, updated_at: new Date(now).toISOString() };
  const answer = (ranked, improved) => {
    const me = ranked.find((e) => e.tag === tag);
    return { status: 200, rank: me && me.rank <= R.MAX_ENTRIES ? me.rank : 0, best_score: improved || !me ? score : me.score, improved, entries: ranked.slice(0, R.DEFAULT_LIMIT) };
  };
  const before = R.bestOfEach(known.concat([listed]), higher, recs.gone);
  const old = before.find((e) => e.tag === tag);
  if (old && !R.isBetter(score, old.score, higher)) return answer(before, false);
  // Below the last place that is shown: kept as well, so that it moves up when somebody above is taken off, but not without end.
  const place = R.bestOfEach(known.concat([listed, [mine]]), higher, recs.gone).find((e) => e.tag === tag).rank;
  const shown = place <= R.MAX_ENTRIES;
  if (!shown) {
    if (!listed && mayList(kv)) listed = await listEntries(kv, slug, board, rule);
    const all = R.bestOfEach(known.concat([listed, [mine]]), higher, recs.gone);
    const me = all.find((e) => e.tag === tag);
    if (!listed || me.rank > KEEP_NAMES || me.score !== score) return answer(all, me.score === score);
  }
  const DAY = 24 * 3600000;
  if (open.names && m.rates.count('lb:names:' + home, DAY, now) >= R.BOARDS_OF_A_SENDER) return { status: 429, error: 'rate limit exceeded (new boards of one day)' };
  if (!m.rates.take('lb:day:' + home, envNumber(env, 'EMBER_LB_DAY_IP_MAX', SCORES_OF_A_SENDER) || Infinity, DAY, now)) return { status: 429, error: 'rate limit exceeded (new bests of one day)' };
  if (open.names) m.rates.take('lb:names:' + home, R.BOARDS_OF_A_SENDER, DAY, now);
  if (!(await mayWrite(kv, env, (shown ? 2 : 1) + (open.names ? 1 : 0)))) return { status: 503, error: 'the scoreboards take no more scores today; try again tomorrow' };
  // Nobody looks for the keys of a board that has no record yet: there the record comes first, so that a program that ends between the two
  // writes leaves a score that is found.
  let noted = false;
  if (!recs.base && !recs.view && !recs.found) {
    try { await writeView(kv, 'lbv:', slug, board, higher, R.bestOfEach([listed, [mine]], higher, recs.gone), now); noted = true; } catch (e) { /* after the score once more */ }
  }
  // (the player's own best may be one this place has not heard of yet: the list after the write tells)
  try {
    await kv.put(entryKey(slug, board, higher, score, tag, now), '1');
  } catch (e) {
    return { status: 503, error: 'the score could not be stored; try again later' };
  }
  const after = shown && mayList(kv, true) ? await listEntries(kv, slug, board, rule) : null;
  const ranked = R.bestOfEach(known.concat([listed, after, [mine]]), higher, recs.gone);
  try {
    if (shown && !noted) await writeView(kv, 'lbv:', slug, board, higher, ranked, now);
    if (open.names) await kv.put('lbn:' + slug, JSON.stringify(open.names));
  } catch (e) { /* the score has its own key: the next visitor's list finds it */ }
  m.boards.delete(slug + ':' + board);
  const goneAt = (recs.gone && recs.gone[tag]) || 0;   // what an administrator took off is no reason to drop a later score
  if (after) await sweepOwn(kv, after.filter((e) => e.at > goneAt), tag, higher, now);
  await tellDay(kv);
  const me = ranked.find((e) => e.tag === tag);
  return answer(ranked, me.score === score);
}

// Older, lower scores of this player are not needed once a better one is known everywhere. At most two a time.
async function sweepOwn(kv, listed, tag, higher, now) {
  const own = listed.filter((e) => e.tag === tag && e.higher === higher).sort((a, b) => (R.isBetter(a.score, b.score, higher) ? -1 : (a.score === b.score ? a.at - b.at : 1)));
  const sure = own.findIndex((e) => now - e.at > 10 * 60000);
  if (sure < 0) return;
  for (const e of own.slice(sure + 1, sure + 3)) {
    try { await kvDelete(kv, e.key); } catch (err) { return; }
  }
}

// An administrator takes a player off. The time is noted first: from then on no older entry of this name is shown, wherever it still stands.
// (board: the name of one list, R.shelvesOf)
async function removePlayer(kv, slug, board, tagUp, ownKeys) {
  const recs = await readRecords(kv, slug, board);
  const is = (e) => !!e && typeof e.tag === 'string' && e.tag.toUpperCase() === tagUp;
  const gone = recs.gone || {};
  const count = R.bestOfEach(recs.lists.concat([ownKeys]), true, gone).filter(is).length;
  if (!count) return 0;
  const name = slug + ':' + board;
  const without = (rec, more) => JSON.stringify(Object.assign({}, rec, { entries: (rec.entries || []).filter((e) => !is(e)) }, more));
  gone[tagUp] = Date.now();
  await kv.put('lbx:' + name, JSON.stringify(gone));
  if (recs.base && (recs.base.entries || []).some(is)) await kv.put('lb:' + name, without(recs.base));
  // as after a score: the keys are looked up again, and who stood below the last place moves up
  await kv.put('lbv:' + name, without(recs.view || recs.found || { slug, board, higher_is_better: directionOf(R.boardRule(slug, board), recs, ownKeys) !== false }, { at: Date.now() }));
  for (const e of (ownKeys || []).slice(0, 20)) await kvDelete(kv, e.key);
  memoryOf(kv).boards.delete(name);
  return count;
}

module.exports = {
  getMany, personOf, readPerson, isHidden, isHeld: R.isHeld, newCartsBeside, forgetNewCart, cartState, approvalQueueOn, modOf, ownState, lookUp,
  memoryOf, getJson, kvDelete, envNumber, csvSet, readBody, mayWrite, tellDay, mayCount, mayList, listKeys, noteListing,
  entryKey, readEntryKey, readBoard, submitScore, removePlayer, isRight, SETTLE_MS,
};
