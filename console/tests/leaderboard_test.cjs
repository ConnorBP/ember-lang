#!/usr/bin/env node
// console/tests/leaderboard_test.cjs <REPO> [ember_console.js]
// End-to-end test suite for Global Leaderboards (market-synced scripts, character-limited IDs):
// - tools/market/leaderboards.cjs validation, best-score upsert, top-50 cap, dual rate-limiting
// - tools/market/server.cjs GET/POST /api/v1/leaderboards/:slug
// - functions/api/v1/leaderboards/[[route]].js Cloudflare Pages Function parity
// - web/console/cart_market.js host bridge (offline/unlinked fail-closed + live roundtrip)
// Prints `leaderboard_test: PASS` or exits 1. Pure 7-bit ASCII.
'use strict';

const fs = require('fs');
const http = require('http');
const os = require('os');
const path = require('path');
const { pathToFileURL } = require('url');

const args = process.argv.slice(2);
if (args.length < 1) {
  console.error('usage: leaderboard_test.cjs <REPO> [ember_console.js]');
  process.exit(2);
}
const ROOT = path.resolve(args[0]);
const WASM_PATH = args[1] ? path.resolve(args[1]) : null;

const LB = require(path.join(ROOT, 'tools', 'market', 'leaderboards.cjs'));
const { buildIndex } = require(path.join(ROOT, 'tools', 'market', 'build_index.cjs'));
const { createMarketServer } = require(path.join(ROOT, 'tools', 'market', 'server.cjs'));
const CartMarket = require(path.join(ROOT, 'web', 'console', 'cart_market.js'));
const tidy = require('../../tools/test_tmp/tidy.cjs');

let checks = 0;
let failures = 0;
function check(ok, msg) {
  checks++;
  if (!ok) {
    failures++;
    console.log('FAIL ' + msg);
  }
}

function httpReq(port, method, urlPath, body, headers) {
  return new Promise((resolve, reject) => {
    const req = http.request({
      hostname: '127.0.0.1',
      port,
      method,
      path: urlPath,
      headers: headers || {},
    }, (res) => {
      const chunks = [];
      res.on('data', (c) => chunks.push(c));
      res.on('end', () => {
        const buf = Buffer.concat(chunks);
        let json = null;
        try { json = JSON.parse(buf.toString('utf8')); } catch (e) { /* non-json */ }
        resolve({ status: res.statusCode, headers: res.headers, buf, text: buf.toString('utf8'), json });
      });
    });
    req.on('error', reject);
    if (body) req.write(body);
    req.end();
  });
}

function copyDirSync(src, dst) {
  fs.mkdirSync(dst, { recursive: true });
  for (const de of fs.readdirSync(src, { withFileTypes: true })) {
    const sp = path.join(src, de.name);
    const dp = path.join(dst, de.name);
    if (de.isDirectory()) copyDirSync(sp, dp);
    else fs.copyFileSync(sp, dp);
  }
}

function makeMockWasmModule() {
  const heap = new Uint8Array(65536);
  const dec = new TextDecoder();
  const enc = new TextEncoder();
  let heapCursor = 16;

  function allocString(s) {
    const u8 = enc.encode(s);
    if (heapCursor + u8.length + 1 >= heap.length) heapCursor = 16;
    const ptr = heapCursor;
    heap.set(u8, ptr);
    heap[ptr + u8.length] = 0;
    heapCursor += u8.length + 1;
    return { ptr, len: u8.length };
  }

  function readCStr(ptr) {
    let end = ptr;
    while (end < heap.length && heap[end] !== 0) end++;
    return dec.decode(heap.subarray(ptr, end));
  }

  const st = {
    enabled: false,
    slug: '',
    sha256: '',
    versionCode: 0,
    status: 0,
    myRank: 0,
    entries: [],
    pending: null,
    taken: null,
  };

  return {
    HEAPU8: heap,
    UTF8ToString: (ptr, len) => dec.decode(heap.subarray(ptr, ptr + len)),
    _state: st,
    _ec_market_buffer: (len) => {
      if (len < 0 || len + 32 >= heap.length) return 0;
      return 32768;
    },
    _ec_market_reset: () => {},
    _ec_market_set_enabled: () => {},
    _ec_lb_reset: () => {
      st.slug = '';
      st.sha256 = '';
      st.versionCode = 0;
      st.status = 0;
      st.myRank = 0;
      st.entries = [];
      st.pending = null;
      st.taken = null;
    },
    _ec_lb_set_enabled: (en) => { st.enabled = !!en; },
    _ec_lb_available: () => (st.enabled && st.slug ? 1 : 0),
    _ec_lb_set_cart: (slugPtr, shaPtr, vc) => {
      const slug = readCStr(slugPtr);
      if (!LB.isValidLeaderboardSlug(slug)) {
        st.slug = '';
        return 0;
      }
      st.slug = slug;
      st.sha256 = readCStr(shaPtr);
      st.versionCode = vc | 0;
      st.entries = [];
      st.myRank = 0;
      st.status = 0;
      st.pending = null;
      return 1;
    },
    _ec_lb_clear_cart: () => {
      st.slug = '';
      st.sha256 = '';
      st.versionCode = 0;
      st.entries = [];
      st.myRank = 0;
      st.status = 0;
      st.pending = null;
    },
    _ec_lb_set_status: (s) => { st.status = s | 0; },
    _ec_lb_set_my_rank: (r) => { st.myRank = r | 0; },
    _ec_lb_clear_entries: () => { st.entries = []; },
    _ec_lb_add_entry: (rank, tagPtr, score) => {
      const tag = LB.normalizePlayerTag(readCStr(tagPtr));
      if (!tag || rank <= 0) return -1;
      st.entries.push({ rank: rank | 0, tag, score: score | 0 });
      return st.entries.length - 1;
    },
    _queueFetch: (board) => {
      if (!st.enabled || !st.slug) return 0;
      st.status = 1;
      st.pending = { type: 1, slug: st.slug, board: board || 'main', tag: '', score: 0, sha256: st.sha256, vc: st.versionCode };
      return 1;
    },
    _queueSubmit: (board, tag, score) => {
      if (!st.enabled || !st.slug) return 0;
      const norm = LB.normalizePlayerTag(tag);
      if (!norm) return 0;
      st.status = 1;
      st.pending = { type: 2, slug: st.slug, board: board || 'main', tag: norm, score: score | 0, sha256: st.sha256, vc: st.versionCode };
      return 1;
    },
    _ec_lb_take_request: () => {
      if (!st.pending) return 0;
      const p = st.pending;
      st.pending = null;
      st.taken = {
        type: p.type,
        slug: allocString(p.slug),
        board: allocString(p.board),
        tag: allocString(p.tag),
        score: p.score,
        sha: allocString(p.sha256),
        vc: p.vc,
      };
      return p.type;
    },
    _ec_lb_req_slug_ptr: () => (st.taken ? st.taken.slug.ptr : 0),
    _ec_lb_req_slug_len: () => (st.taken ? st.taken.slug.len : 0),
    _ec_lb_req_board_ptr: () => (st.taken ? st.taken.board.ptr : 0),
    _ec_lb_req_board_len: () => (st.taken ? st.taken.board.len : 0),
    _ec_lb_req_tag_ptr: () => (st.taken ? st.taken.tag.ptr : 0),
    _ec_lb_req_tag_len: () => (st.taken ? st.taken.tag.len : 0),
    _ec_lb_req_score: () => (st.taken ? st.taken.score : 0),
    _ec_lb_req_sha256_ptr: () => (st.taken ? st.taken.sha.ptr : 0),
    _ec_lb_req_sha256_len: () => (st.taken ? st.taken.sha.len : 0),
    _ec_lb_req_version_code: () => (st.taken ? st.taken.vc : 0),
  };
}

async function main() {
  const scratch = tidy.mk('leaderboard_test-');
  process.on('exit', () => fs.rmSync(scratch, { recursive: true, force: true }));

  // ---- 1. Strict Player ID, Board, Score, Sorting & Top-50 Cap ----
  console.log('-- 1. Character-limited IDs, board/score validation, sorting & top-50 cap');
  check(LB.normalizePlayerTag('AB') === null, '2-char tag AB rejected');
  check(LB.normalizePlayerTag('ABCDEFGHI') === null, '9-char tag ABCDEFGHI rejected');
  check(LB.normalizePlayerTag('bad!tag') === null, 'tag with ! rejected');
  check(LB.normalizePlayerTag('A B') === null, 'tag with space rejected');
  check(LB.normalizePlayerTag('a\x00bc') === null, 'tag with NUL rejected');
  check(LB.normalizePlayerTag('CONNOR') === 'CONNOR', 'CONNOR accepted');
  check(LB.normalizePlayerTag('connor') === 'CONNOR', 'connor auto-uppercased to CONNOR');
  check(LB.normalizePlayerTag('P1-ACE') === 'P1-ACE', 'P1-ACE accepted');
  check(LB.normalizePlayerTag('ACE_99') === 'ACE_99', 'ACE_99 accepted');
  check(LB.normalizePlayerTag('123') === '123', '3-char tag accepted');
  check(LB.normalizePlayerTag('12345678') === '12345678', '8-char tag accepted');

  {   // moderation on disk: a fresh store (a restart) still finds every board file of the cart
    const dd = path.join(scratch, 'mod_store');
    const st1 = LB.createLeaderboardStore({ dataDir: dd, rateLimitIpMax: 0, rateLimitTagMax: 0 });
    for (const b of ['main', 'table2']) {
      st1.submitScore('1.1.1.1', 'modgame', { tag: 'CHEAT', board: b, score: 99 });
      st1.submitScore('1.1.1.1', 'modgame', { tag: 'HONEST', board: b, score: 5 });
    }
    st1.submitScore('1.1.1.1', 'modgame2', { tag: 'CHEAT', board: 'main', score: 99 });
    const st2 = LB.createLeaderboardStore({ dataDir: dd, rateLimitIpMax: 0, rateLimitTagMax: 0 });
    check(st2.listBoards('modgame').join() === 'main,table2', 'a restarted store lists the boards on disk');
    const rm = st2.removeEntry('modgame', 'cheat', null);
    check(rm.removed === 2 && rm.boards.join() === 'main,table2', 'removeEntry reaches every board on disk');
    const st3 = LB.createLeaderboardStore({ dataDir: dd, rateLimitIpMax: 0, rateLimitTagMax: 0 });
    check(st3.getEntries('modgame', 'table2', 50).map((e) => e.tag).join() === 'HONEST', 'the removal is saved to disk');
    check(st3.getEntries('modgame2', 'main', 50).length === 1, 'removeEntry leaves another cart alone');
    check(st3.removeEntry('modgame', 'HONEST', 'nope!').removed === 0, 'removeEntry with an invalid board removes nothing');
  }
  check(LB.normalizeBoard(undefined) === 'main', 'omitted board defaults to main');
  check(LB.normalizeBoard('') === 'main', 'empty board defaults to main');
  check(LB.normalizeBoard('hard-1') === 'hard-1', 'lowercase board hard-1 accepted');
  check(LB.normalizeBoard('UPPER') === null, 'uppercase board rejected');
  check(LB.normalizeBoard('../etc') === null, 'traversal board rejected');
  check(LB.normalizeBoard('a'.repeat(17)) === null, '17-char board rejected');

  {   // the highest score of a board (BOARD_MAX_SCORE): the best possible run is accepted, one point more is refused
    const st = LB.createLeaderboardStore({ rateLimitIpMax: 0, rateLimitTagMax: 0 });
    const pongSrc = fs.readFileSync(path.join(ROOT, 'console', 'carts', 'ember_pong', 'constants.ember'), 'utf8');
    const pongCap = Number(/^const EP_SPEED_CAP: i64 = (\d+);/m.exec(pongSrc)[1]);
    const pongMax = 3000 + 7 * 150 + pongCap;   // INFERNO, a shutout, the capped speed bonus
    check(LB.boardMaxScore('ember_pong', 'main') === pongMax, 'the ceiling of ember_pong main is the best possible match from the cart (' + pongMax + ')');
    const at = st.submitScore('1.1.1.1', 'ember_pong', { tag: 'ACE', board: 'main', score: pongMax });
    const over = st.submitScore('1.1.1.1', 'ember_pong', { tag: 'BEE', board: 'main', score: pongMax + 1 });
    check(at.ok === true && over.ok === false && over.status === 400 && /not possible/.test(over.error), 'ember_pong main: the best possible score is accepted, one more is refused with 400');
    check(st.getEntries('ember_pong', 'main', 10).length === 1, 'the refused score is not on the board');
    for (const [b, m] of [['main', 13950], ['song2', 29900], ['song3', 36550], ['song4', 46900]]) {
      check(LB.boardMaxScore('glasskey_hall', b) === m, 'the ceiling of glasskey_hall ' + b + ' is ' + m);
      const a = st.submitScore('1.1.1.1', 'glasskey_hall', { tag: 'ACE', board: b, score: m });
      const o = st.submitScore('1.1.1.1', 'glasskey_hall', { tag: 'BEE', board: b, score: m + 1 });
      check(a.ok === true && o.ok === false && o.status === 400, 'glasskey_hall ' + b + ': ' + m + ' accepted, ' + (m + 1) + ' refused');
    }
    check(st.submitScore('1.1.1.1', 'ember_spark', { tag: 'ACE', board: 'main', score: 1500000000 }).ok === true, 'a board whose highest score nobody can name takes any score in the range');
    check(st.submitScore('1.1.1.1', 'ember_pong', { tag: 'ACE', board: 'other', score: 9 }).status === 400, 'a game of the site has the boards of the table and no other');
    // the control: with a higher limit in its row the same score is accepted, so the refusal is the table's
    const row = LB.BOARD_TABLE.games.ember_pong.main;
    row.max = pongMax + 1;
    check(st.submitScore('1.1.1.1', 'ember_pong', { tag: 'CEE', board: 'main', score: pongMax + 1 }).ok === true, 'control: with another limit in the table the same score is accepted');
    row.max = pongMax;
    // the Pages function reads the same file of rules
    const cfText = fs.readFileSync(path.join(ROOT, 'functions', 'api', 'v1', 'leaderboards', '[[route]].js'), 'utf8');
    check(/from '\.\.\/\.\.\/\.\.\/\.\.\/tools\/market\/rules\.cjs'/.test(cfText), 'the Pages function has the same rules and table (tools/market/rules.cjs)');
  }
  check(LB.validateScore(0) === 0, 'score 0 accepted');
  check(LB.validateScore(-2000000000) === -2000000000, 'min score accepted');
  check(LB.validateScore(2000000000) === 2000000000, 'max score accepted');
  check(LB.validateScore(2000000001) === null, 'overflow score rejected');
  check(LB.validateScore(-2000000001) === null, 'underflow score rejected');
  check(LB.validateScore(12.5) === null, 'float score rejected');
  check(LB.validateScore('100') === null, 'string score rejected');

  // Top-50 cap & best-score upsert
  let rows = [];
  for (let i = 1; i <= 60; i++) {
    const tag = 'P' + String(i).padStart(3, '0');
    const up = LB.upsertLeaderboardEntry(rows, {
      tag,
      score: i * 100,
      higherIsBetter: true,
      nowIso: '2026-12-15T00:00:' + String(i % 60).padStart(2, '0') + 'Z',
    });
    rows = up.entries;
  }
  check(rows.length === 50, 'leaderboard caps at top 50 entries');
  check(rows[0].tag === 'P060' && rows[0].score === 6000 && rows[0].rank === 1, 'rank 1 is highest score (6000)');
  check(rows[49].tag === 'P011' && rows[49].score === 1100 && rows[49].rank === 50, 'rank 50 is 50th highest (1100)');

  // Lower submission for existing player keeps best score
  const keepBest = LB.upsertLeaderboardEntry(rows, {
    tag: 'P060',
    score: 1234,
    higherIsBetter: true,
    nowIso: '2026-12-15T01:00:00Z',
  });
  check(keepBest.improved === false && keepBest.bestScore === 6000 && keepBest.rank === 1,
    'lower score does not overwrite player best score');

  // ---- 2. Live Node server.cjs Leaderboard API & Rate Limits ----
  console.log('-- 2. Live server.cjs GET/POST /api/v1/leaderboards/:slug');
  const cartsDir = path.join(scratch, 'carts');
  copyDirSync(path.join(ROOT, 'market', 'carts'), cartsDir);
  // a cart of somebody else with boards of its own (the games of the site have those of the table)
  fs.mkdirSync(path.join(cartsDir, 'time_trial'));
  fs.writeFileSync(path.join(cartsDir, 'time_trial', 'cart.ember'), '@entry fn boot() -> i64 { return 1; }\nfn b(i: i64) -> i64 { return i == 0 ? lb_board("speedrun") : lb_board("table2"); }\n');
  fs.writeFileSync(path.join(cartsDir, 'time_trial', 'meta.json'), JSON.stringify({ slug: 'time_trial', title: 'Time Trial', author: 'Somebody', version: '1.0.0', version_code: 100 }));

  const server = createMarketServer({
    cartsDir,
    lbRateLimitIpMax: 30,
    lbRateLimitTagMax: 10,
    lbRateLimitWindowMs: 60000,
  });
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  const port = server.address().port;

  try {
    // CORS preflight
    const opt = await httpReq(port, 'OPTIONS', '/api/v1/leaderboards/ember_spark');
    check(opt.status === 204 && opt.headers['access-control-allow-origin'] === '*',
      'OPTIONS /api/v1/leaderboards/:slug returns 204 + CORS');

    // Empty board GET on valid market slug
    const g0 = await httpReq(port, 'GET', '/api/v1/leaderboards/ember_spark');
    check(g0.status === 200 && g0.json.ok === true && g0.json.board === 'main' && g0.json.entries.length === 0,
      'GET valid market slug starts empty');

    // Unknown slug & bootloader slug & path traversal rejected
    check((await httpReq(port, 'GET', '/api/v1/leaderboards/unregistered_draft')).status === 404,
      'GET unknown slug returns 404');
    check((await httpReq(port, 'POST', '/api/v1/leaderboards/unregistered_draft',
      JSON.stringify({ tag: 'CONNOR', score: 100 }), { 'Content-Type': 'application/json' })).status === 404,
      'POST unknown slug returns 404');
    check((await httpReq(port, 'GET', '/api/v1/leaderboards/launcher')).status === 400,
      'GET reserved bootloader slug returns 400');
    check((await httpReq(port, 'GET', '/api/v1/leaderboards/..%2fetc')).status === 400,
      'path traversal returns 400');

    // Invalid tags rejected with 400
    for (const badTag of ['AB', 'ABCDEFGHI', 'bad!tag', 'A B', '']) {
      const r = await httpReq(port, 'POST', '/api/v1/leaderboards/ember_spark',
        JSON.stringify({ tag: badTag, score: 500 }), { 'Content-Type': 'application/json' });
      check(r.status === 400, 'POST rejects invalid tag "' + badTag + '" with 400');
    }

    // Oversized body rejected with 413
    const big = await httpReq(port, 'POST', '/api/v1/leaderboards/ember_spark',
      '{"tag":"CONNOR","score":1,"pad":"' + 'x'.repeat(5000) + '"}', { 'Content-Type': 'application/json' });
    check(big.status === 413, 'oversized leaderboard POST rejected with 413');

    // Valid submits + best-score upsert + sorting
    const s1 = await httpReq(port, 'POST', '/api/v1/leaderboards/ember_spark',
      JSON.stringify({ tag: 'connor', score: 5000 }), { 'Content-Type': 'application/json' });
    check(s1.status === 200 && s1.json.ok === true && s1.json.tag === 'CONNOR' &&
          s1.json.rank === 1 && s1.json.best_score === 5000,
      'POST connor 5000 uppercases to CONNOR and ranks #1');

    const s2 = await httpReq(port, 'POST', '/api/v1/leaderboards/ember_spark',
      JSON.stringify({ tag: 'CONNOR', score: 3000 }), { 'Content-Type': 'application/json' });
    check(s2.status === 200 && s2.json.best_score === 5000 && s2.json.improved === false,
      'lower score keeps CONNOR best_score 5000');

    const s3 = await httpReq(port, 'POST', '/api/v1/leaderboards/ember_spark',
      JSON.stringify({ tag: 'P1-ACE', score: 9500 }), { 'Content-Type': 'application/json' });
    check(s3.status === 200 && s3.json.rank === 1 && s3.json.entries.length === 2 &&
          s3.json.entries[0].tag === 'P1-ACE' && s3.json.entries[1].tag === 'CONNOR',
      'P1-ACE 9500 takes rank #1 above CONNOR 5000');

    const s4 = await httpReq(port, 'POST', '/api/v1/leaderboards/ember_spark',
      JSON.stringify({ tag: 'CONNOR', score: 12000 }), { 'Content-Type': 'application/json' });
    check(s4.status === 200 && s4.json.rank === 1 && s4.json.best_score === 12000 && s4.json.improved === true,
      'CONNOR 12000 beats P1-ACE and climbs to rank #1');

    // Custom ascending board (speedrun)
    const sp1 = await httpReq(port, 'POST', '/api/v1/leaderboards/time_trial',
      JSON.stringify({ tag: 'ACE_99', score: 420, board: 'speedrun', higher_is_better: false }),
      { 'Content-Type': 'application/json' });
    const sp2 = await httpReq(port, 'POST', '/api/v1/leaderboards/time_trial',
      JSON.stringify({ tag: 'CONNOR', score: 380, board: 'speedrun', higher_is_better: false }),
      { 'Content-Type': 'application/json' });
    check(sp1.status === 200 && sp2.status === 200 && sp2.json.rank === 1 &&
          sp2.json.entries[0].tag === 'CONNOR' && sp2.json.entries[1].tag === 'ACE_99',
      'speedrun board with higher_is_better=false sorts ascending');

    check((await httpReq(port, 'POST', '/api/v1/leaderboards/time_trial',
      JSON.stringify({ tag: 'ACE_99', score: 420, board: 'nosuch' }), { 'Content-Type': 'application/json' })).status === 400,
      'a board the text of the cart does not name is refused');

    // Ember Pinball's fresh board: "table2" is a valid board, and posting to it leaves "main" untouched
    check(CartMarket.defaultBoardFor('ember_pinball') === 'table2' && CartMarket.defaultBoardFor('ember_spark') === 'main'
          && CartMarket.isValidBoard('table2') && LB.normalizeBoard('table2') === 'table2',
      'pinball default board is table2 (valid), other carts main');
    const t2a = await httpReq(port, 'POST', '/api/v1/leaderboards/time_trial',
      JSON.stringify({ tag: 'NEWTBL', score: 111, board: 'table2' }), { 'Content-Type': 'application/json' });
    const t2b = await httpReq(port, 'GET', '/api/v1/leaderboards/time_trial?board=table2');
    const t2m = await httpReq(port, 'GET', '/api/v1/leaderboards/time_trial?board=main&limit=20');
    check(t2a.status === 200 && t2b.status === 200 && t2b.json.entries.length === 1 && t2b.json.entries[0].tag === 'NEWTBL'
          && !t2m.json.entries.some((e) => e.tag === 'NEWTBL'),
      'a post to board table2 appears there only, main is untouched');

    // GET limit parameter
    const gLim = await httpReq(port, 'GET', '/api/v1/leaderboards/ember_spark?board=main&limit=1');
    check(gLim.status === 200 && gLim.json.entries.length === 1 && gLim.json.entries[0].tag === 'CONNOR',
      'GET ?limit=1 returns top 1 entry');

    // ---- 3. Web EP.CartMarket Host Bridge (Offline / Unlinked / Live Roundtrip) ----
    console.log('-- 3. EP.CartMarket leaderboard host bridge');
    // 3a. Offline (baseUrl null) -> fail-closed
    const mockOff = makeMockWasmModule();
    const mktOff = CartMarket.create({ M: mockOff, fetchFn: null, baseUrl: null });
    mktOff.setActiveCart('ember_spark', '', 100);
    check(mockOff._ec_lb_available() === 0, 'offline EP.CartMarket leaves lb_available() == 0');

    // 3a2. Offline Local Scoreboard Dev Sandbox (draft testing without network)
    mktOff.setDevSandbox(true, 'my_draft');
    check(mktOff.isDevSandbox() === true && mockOff._ec_lb_available() === 1,
      'Local Scoreboard Dev Sandbox enables lb_available() offline');
    const sbFetchOk = await mktOff.lbFetch('my_draft', 'main');
    check(sbFetchOk === true && mockOff._state.status === 2 && mockOff._state.entries.length === 3
      && mockOff._state.entries[0].tag === 'ACE' && mockOff._state.entries[0].score === 15000,
      'Dev Sandbox lbFetch returns seeded demo top-3 without network');
    const sbSubOk = await mktOff.lbSubmit('my_draft', 'main', 'dev', 22000);
    check(sbSubOk === true && mockOff._state.status === 2 && mockOff._state.myRank === 1
      && mockOff._state.entries[0].tag === 'DEV' && mockOff._state.entries[0].score === 22000,
      'Dev Sandbox lbSubmit uppercases tag, ranks #1, and updates entries locally');
    // the practice board is the same way round as the real one: what the table says of a board of the site's games comes from the page (boardFacts)
    const cases = [
      ['times, the lowest first', { best: 'low', show: { as: 'time', per_second: 60 } }, [4457, 20000, 4400], [1, 5, 1], 'EMA4400 EMA4457 ACE5000 EMB10000 PKT15000 EMA20000'],
      ['a ladder, the highest first', { best: 'high', show: { as: 'steps', step: 100000, word: 'WON', last: 5, last_word: 'KING', digits: 5 } }, [304120, 506355], [2, 1], 'EMA506355 ACE505000 EMA304120 EMB303000 PKT101000'],
      ['a cart nobody knows, the highest first', null, [12000], [2], 'ACE15000 EMA12000 EMB10000 PKT5000'],
    ];
    // and of a game that names its boards itself: as its own text says (board_words.js)
    const BW = require(path.join(ROOT, 'web', 'console', 'board_words.js'));
    const own = BW.boardsOf('// @board lap time "LAP" from 900\n// @board shots fewest "SHOTS"\n// @board wild points "WILD" to 7000\n').boards;
    cases.push(['a game\'s own times', BW.ruleFor(own, 'lap'), [899, 950, 7000], [0, 1, 3], 'EMA950 ACE5900 EMA7000 EMB10900 PKT15900']);
    cases.push(['a game\'s own shots, the fewest first', BW.ruleFor(own, 'shots'), [12, 40], [2, 5], 'ACE10 EMA12 EMB20 PKT30 EMA40']);
    cases.push(['a game\'s own points, none above what it says is possible', BW.ruleFor(own, 'wild'), [7001, 6000], [0, 3], 'ACE7000 EMB7000 EMA6000 PKT5000']);
    cases.push(['a board the game does not name', { closed: true }, [5], [0], 'ACE15000 EMB10000 PKT5000']);
    const practice = async (CMod, facts, scores) => {
      const mock = makeMockWasmModule(), asked = [], ranks = [];
      const mkt = CMod.create({ M: mock, fetchFn: null, baseUrl: null, boardFacts: (slug, board) => { asked.push(slug + ':' + board); return facts; } });
      mkt.setDevSandbox(true, 'some_game');
      for (const v of scores) { await mkt.lbSubmit('some_game', 'lap', 'ema', v); ranks.push(mock._state.myRank); }
      await mkt.lbFetch('some_game', 'lap');
      return { order: mock._state.entries.map((e) => e.tag + e.score).join(' '), ranks, asked: asked.every((x) => x === 'some_game:lap') };
    };
    for (const [what, facts, scores, ranks, order] of cases) {
      const r = await practice(CartMarket, facts, scores);
      check(r.order === order && JSON.stringify(r.ranks) === JSON.stringify(ranks) && r.asked, 'practice scoreboard, ' + what + ': ' + r.order + ', ranks ' + r.ranks);
    }
    {   // controls: the same page with the one line changed
      const text = fs.readFileSync(path.join(ROOT, 'web', 'console', 'cart_market.js'), 'utf8');
      const changed = (from, to) => { if (text.split(from).length !== 2) throw new Error('control: ' + from); const m = { exports: {} }; new Function('module', 'exports', 'require', text.replace(from, () => to))(m, m.exports, (n) => require(path.join(ROOT, 'web', 'console', n))); return m.exports; };
      const bad = await practice(changed("return !!facts && facts.best === 'low';", 'return false;'), cases[0][1], cases[0][2]);
      const open = await practice(changed("        if (no) {\n          if (typeof", "        if (false) {\n          if (typeof"), cases[3][1], cases[3][2]);
      check(open.order !== cases[3][4] && open.ranks[0] === 1, 'control: a practice board that takes what the Market refuses (' + open.order + ')');
      check(bad.order !== cases[0][4] && bad.ranks[0] !== 1, 'control: with every board the highest first the times stand upside down (' + bad.order + ')');
      const mixed = makeMockWasmModule(), two = CartMarket.create({ M: mixed, fetchFn: null, baseUrl: null, boardFacts: (slug) => (slug === 'karts' ? cases[0][1] : null) });
      two.setDevSandbox(true, 'karts'); await two.lbSubmit('karts', 'main', 'ema', 4457); await two.lbFetch('other', 'main');
      check(mixed._state.entries.map((e) => e.tag).join() === 'ACE,EMB,PKT', 'practice scoreboard: another game with a board of the same name has its own');
    }
    // the words of a value
    const W = CartMarket.scoreWords, time = cases[0][1].show, steps = cases[1][1].show;
    check(W(4457, time) === '1:14.28' && W(36061, time) === '10:01.01' && W(0, time) === '0:00.00' && W(59, time) === '0:00.98', 'a time: ' + [4457, 36061, 0, 59].map((v) => W(v, time)).join(' '));
    check(W(506355, steps) === 'KING 06355' && W(304120, steps) === '3 WON 04120' && W(85, steps) === '0 WON 00085', 'a ladder: ' + [506355, 304120, 85].map((v) => W(v, steps)).join(' '));
    check(W(4457) === '4457' && W(4457, null) === '4457' && W(-3, time) === '-3' && W(4457, { as: 'clock' }) === '4457' && W(4457, { as: 'time' }) === '4457' && W(4457, { as: 'steps', step: 0 }) === '4457' && W(undefined, time) === '0', 'a display that is missing, unknown or broken, and a value below 0, give the bare number');
    mktOff.setDevSandbox(false);
    check(mktOff.isDevSandbox() === false && mockOff._ec_lb_available() === 0,
      'Disabling Dev Sandbox restores offline lb_available() == 0');

    // 3b. Online + unlinked local draft -> fail-closed
    const mockOn = makeMockWasmModule();
    const mktOn = CartMarket.create({
      M: mockOn,
      fetchFn: globalThis.fetch.bind(globalThis),
      baseUrl: 'http://127.0.0.1:' + port + '/api/v1',
    });
    check(mockOn._ec_lb_available() === 0, 'online unlinked cart has lb_available() == 0');
    check(mktOn.setActiveCart('launcher', '', 100) === false && mockOn._ec_lb_available() === 0,
      'bootloader slug cannot be linked to leaderboards');

    // 3c. Online + linked market-synced cart -> submit & fetch roundtrip
    check(mktOn.setActiveCart('ember_spark', 'a'.repeat(64), 100) === true && mockOn._ec_lb_available() === 1,
      'linked ember_spark cart enables lb_available() == 1');
    check(mockOn._queueSubmit('main', 'web-01', 15000) === 1, 'mock cart queues submit');
    const pSub = mktOn.pollLeaderboard();
    check(pSub !== null && (await pSub) === true, 'EP.CartMarket services queued submit against live server');
    check(mockOn._state.status === 2 && mockOn._state.myRank === 1 &&
          mockOn._state.entries[0].tag === 'WEB-01' && mockOn._state.entries[0].score === 15000,
      'submit response updates status=ready, my_rank=1, and top entries');

    mktOn.setActiveCart('time_trial', '', 100);
    check(mockOn._queueFetch('speedrun') === 1, 'mock cart queues fetch for speedrun board');
    const pFetch = mktOn.pollLeaderboard();
    check(pFetch !== null && (await pFetch) === true, 'EP.CartMarket services queued fetch');
    check(mockOn._state.status === 2 && mockOn._state.entries.length === 2 &&
          mockOn._state.entries[0].tag === 'CONNOR' && mockOn._state.entries[0].score === 380,
      'fetch response populates speedrun board entries');

    // Switching cart clears active leaderboard state
    mktOn.clearActiveCart();
    check(mockOn._ec_lb_available() === 0 && mockOn._state.entries.length === 0,
      'clearActiveCart resets lb_available() == 0 and clears cached entries');

    // 3d. Optional real WASM integration when WASM module exports _ec_lb_set_enabled
    if (WASM_PATH && fs.existsSync(WASM_PATH)) {
      const factory = require(WASM_PATH);
      const M = await factory();
      if (typeof M._ec_lb_set_enabled === 'function') {
        console.log('-- 3d. Live WASM Ember cart leaderboard roundtrip');
        const mktW = CartMarket.create({
          M,
          fetchFn: globalThis.fetch.bind(globalThis),
          baseUrl: 'http://127.0.0.1:' + port + '/api/v1',
        });
        const cartSrc = [
          'global g_step: i64 = 0;',
          '@entry fn boot() -> i64 { return 1; }',
          '@on_tick fn tick() {',
          '  cls(0);',
          '  if (g_step == 0 && lb_available() == 1) {',
          '    let ok: i64 = lb_submit("wasm-p1", 18000);',
          '    if (ok == 1) { g_step = 1; }',
          '  } else if (g_step == 1 && lb_status() == 2) {',
          '    if (lb_my_rank() == 1 && lb_count() >= 1 && lb_score(0) == 18000) {',
          '      trace("WASM_LB_OK");',
          '      g_step = 2;',
          '    }',
          '  }',
          '}',
        ].join('\n');
        const srcU8 = new TextEncoder().encode(cartSrc);
        M._ec_set_bootloader_mode(0);
        mktW.setActiveCart('ember_spark', '', 100);
        const sp = M._ec_src_buffer(srcU8.length);
        M.HEAPU8.set(srcU8, sp);
        check(M._ec_load(srcU8.length, 1) === 0, 'WASM leaderboard cart compiles and loads');
        check(M._ec_tick(0) === 0, 'WASM tick 1 queues lb_submit');
        const pw = mktW.pollLeaderboard();
        check(pw !== null && (await pw) === true, 'EP.CartMarket services WASM lb_submit');
        check(M._ec_tick(0) === 0, 'WASM tick 2 reads lb_my_rank/lb_count/lb_score');
        const logStr = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
        check(logStr.includes('WASM_LB_OK'), 'WASM cart verified rank=1 and score=18000');

        // 3d2. A game that names its boards at the top of its text: for the language the lines are comments, and what the game gets back is in the order they say
        {
          const plays = [['ANN', 5000, 1, 5000], ['BOB', 4000, 1, 4000], ['CAT', 4500, 2, 4000], ['DAN', 899, 0], ['EVE', 3999, 1, 3999]]        /* name, time, its place then, the time at the top */;
          const src = ['// @cart.version: 1.0.0', '// @board lap time "ONE LAP" from 900', '// @board wild points "WILD CUP"', 'global g_n: i64 = 0;', 'global g_wait: i64 = 0;', '@entry fn boot() -> i64 { return 1; }', '@on_tick fn tick() {',
            ].concat(plays.map(([, , place, top], i) => '  if (g_wait == 1 && lb_status() == 2 && g_n == ' + i + ' && lb_my_rank() == ' + place + ' && lb_score(0) == ' + (top || 0) + ') { trace("ok' + i + '"); }'), [
            '  if (g_wait == 1 && lb_status() == 2) { g_wait = 0; g_n = g_n + 1; return; }', '  if (g_wait == 1 && lb_status() == 3) { trace("no"); g_wait = 0; g_n = g_n + 1; return; }', '  if (g_wait == 1) { return; }', '  lb_board("lap");'],
            plays.map(([tag, v], i) => '  if (g_n == ' + i + ') { g_wait = lb_submit("' + tag + '", ' + v + '); return; }'), '}').join('\n');        // (what it reads is right: it says so; refused: no)
          const dir = path.join(cartsDir, 'own_trial');
          fs.mkdirSync(dir);
          fs.writeFileSync(path.join(dir, 'cart.ember'), src);
          fs.writeFileSync(path.join(dir, 'meta.json'), JSON.stringify({ slug: 'own_trial', title: 'Own Trial', author: 'check', version: '1.0.0', version_code: 100 }));
          const u8 = new TextEncoder().encode(src), at = M._ec_src_buffer(u8.length);
          M.HEAPU8.set(u8, at);
          mktW.setActiveCart('own_trial', '', 100);
          check(M._ec_load(u8.length, 1) === 0, 'a game with the lines // @board compiles ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()).trim());
          const said = [];
          for (let i = 0; i < 40 && said.length < plays.length; i++) {
            M._ec_tick(0);
            said.push(...M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()).split('\n').map((l) => (/\b(ok\d|no)\b/.exec(l) || [])[1]).filter(Boolean));
            M._ec_log_clear && M._ec_log_clear();
            const p = mktW.pollLeaderboard();
            if (p) await p;
          }
          check(said.join('|') === 'ok0|ok1|ok2|no|ok4', 'and sees its board of times the shortest first, and a time it calls impossible refused: ' + said.join('|'));
        }

        // 3e. Verify every shipped cart with a Global Scoreboard opens, fetches board "main", renders, and closes it cleanly
        // (console carts are console/carts/<slug>.ember, market carts market/carts/<slug>/cart.ember)
        const arcadeCarts = ['ember_pinball', 'cinder_run', 'blaze_maze', 'ridge_run', 'updraft', 'spire_flight',
          'last_ember', 'ember_pong', 'iron_crater', 'tidewatch', 'sunward', 'mosskeep', 'homefire', 'warmlings',
          'glacier_slide', 'star_hopper', 'ember_spark', 'lantern_wall', 'romis_castle', 'wyrm_grid', 'lantern_cross', 'kiln_stack', 'drift_rock', 'prism_break', 'glasskey_hall'];
        const shippedBoard = (slug) => (slug === 'ember_pinball' ? 'table2' : 'main');   // pinball moved to a fresh board with its real table model
        const darkBoards = [];   // all shipped boards are live (tidewatch and mosskeep went live with pars.json)
        for (const slug of arcadeCarts) {
          const marketPath = path.join(ROOT, 'market', 'carts', slug, 'cart.ember');
          const raw = fs.readFileSync(fs.existsSync(marketPath) ? marketPath : path.join(ROOT, 'console', 'carts', slug + '.ember'));
          const bufPtr = M._ec_src_buffer(raw.length);
          M.HEAPU8.set(raw, bufPtr);
          check(M._ec_load(raw.length, 1) === 0, slug + ' compiles with Global Scoreboard module');
          mktW.setActiveCart(slug, '', 100);
          check(M._ec_tick(0) === 0, slug + ' tick 1 (title) clean');
          check(M._ec_tick(128) === 0, slug + ' tick 2 (SELECT opens Global Scoreboard) clean');
          const req = M._ec_lb_take_request();
          if (darkBoards.includes(slug)) {
            // the shipped board is dark (its *_PAR_MEASURED is 0): the title SELECT opens nothing and queues nothing
            check(req === 0, slug + ' is dark: SELECT queues nothing');
          } else {
            check(req === 1, slug + ' SELECT queues lb_fetch("' + shippedBoard(slug) + '")');
            check(M.UTF8ToString(M._ec_lb_req_board_ptr(), M._ec_lb_req_board_len()) === shippedBoard(slug), slug + ' the fetch is for board ' + shippedBoard(slug));
          }
          if (darkBoards.includes(slug)) {
            // no board is open on a dark title, so there is nothing to render or close (the gated specs in
            // console/tests/scoreboards/ cover the render with the flag on)
            check(M._ec_tick(0) === 0, slug + ' tick 3 (dark title) clean');
            continue;
          }
          M._ec_lb_clear_entries();
          const tp = M._ec_market_buffer(16);
          M.HEAPU8.set(Buffer.from('ACE\0'), tp);
          M._ec_lb_add_entry(1, tp, 25000);
          M._ec_lb_set_status(2);
          check(M._ec_tick(0) === 0, slug + ' tick 3 renders live Global Scoreboard without trap');
          check(M._ec_tick(32) === 0, slug + ' tick 4 (B closes Global Scoreboard) clean');
        }
      }
    }
  } finally {
    await new Promise((resolve) => server.close(resolve));
  }

  // ---- 4. Persistence Across Restart + Dual Rate-Limit Rejection ----
  console.log('-- 4. Persistence & dual rate-limit (per-tag and per-IP)');
  const srv2 = createMarketServer({
    cartsDir,
    lbRateLimitIpMax: 3,
    lbRateLimitTagMax: 2,
    lbRateLimitWindowMs: 60000,
  });
  await new Promise((resolve) => srv2.listen(0, '127.0.0.1', resolve));
  const port2 = srv2.address().port;
  try {
    const persisted = await httpReq(port2, 'GET', '/api/v1/leaderboards/ember_spark?board=main');
    const hasWeb01 = persisted.status === 200 && Array.isArray(persisted.json.entries) &&
      persisted.json.entries.some((e) => e.tag === 'WEB-01' && e.score === 15000);
    check(hasWeb01, 'leaderboard persists to disk across server restarts');

    // Per-(ip, slug, tag) limit = 2
    const t1 = await httpReq(port2, 'POST', '/api/v1/leaderboards/ember_spark',
      JSON.stringify({ tag: 'RL_TAG', score: 100 }), { 'Content-Type': 'application/json' });
    const t2 = await httpReq(port2, 'POST', '/api/v1/leaderboards/ember_spark',
      JSON.stringify({ tag: 'RL_TAG', score: 200 }), { 'Content-Type': 'application/json' });
    const t3 = await httpReq(port2, 'POST', '/api/v1/leaderboards/ember_spark',
      JSON.stringify({ tag: 'RL_TAG', score: 300 }), { 'Content-Type': 'application/json' });
    check(t1.status === 200 && t2.status === 200 && t3.status === 429,
      'per-(ip, slug, tag) rate limiter rejects 3rd submit with 429');

    // Per-IP limit = 3 (already used 2 tokens above -> 1 more succeeds, next fails with 429)
    const ip3 = await httpReq(port2, 'POST', '/api/v1/leaderboards/ember_spark',
      JSON.stringify({ tag: 'OTHER1', score: 100 }), { 'Content-Type': 'application/json' });
    const ip4 = await httpReq(port2, 'POST', '/api/v1/leaderboards/ember_spark',
      JSON.stringify({ tag: 'OTHER2', score: 100 }), { 'Content-Type': 'application/json' });
    check(ip3.status === 200 && ip4.status === 429,
      'per-IP rate limiter rejects 4th submit with 429');
  } finally {
    await new Promise((resolve) => srv2.close(resolve));
  }

  // ---- 5. Cloudflare Pages Function Parity (functions/api/v1/leaderboards/[[route]].js) ----
  console.log('-- 5. Cloudflare Pages Function parity');
  const staticOut = path.join(scratch, 'static_api');
  buildIndex({ cartsDir: path.join(ROOT, 'market', 'carts'), outDir: staticOut });
  const cfLb = await import(pathToFileURL(path.join(ROOT, 'functions', 'api', 'v1', 'leaderboards', '[[route]].js')).href);
  const mockAssets = {
    fetch: async (req) => {
      const u = new URL(req.url);
      const rel = u.pathname.replace(/^\/api\/v1\//, '');
      const fp = path.join(staticOut, rel);
      if (!fs.existsSync(fp)) return new Response('not found', { status: 404 });
      return new Response(fs.readFileSync(fp), { status: 200 });
    },
  };

  // Unbound KV: GET valid slug -> 200 empty, GET unknown -> 404, POST -> 503
  const cfRoGet = await cfLb.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/leaderboards/ember_spark'),
    env: { ASSETS: mockAssets },
  });
  check(cfRoGet.status === 200 && (await cfRoGet.json()).entries.length === 0,
    'CF Function GET returns 200 empty when KV unbound');
  const cfRoUnk = await cfLb.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/leaderboards/unknown_draft'),
    env: { ASSETS: mockAssets },
  });
  check(cfRoUnk.status === 404, 'CF Function GET unknown slug returns 404');
  const cfRoPost = await cfLb.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/leaderboards/ember_spark', {
      method: 'POST',
      body: JSON.stringify({ tag: 'CONNOR', score: 100 }),
    }),
    env: { ASSETS: mockAssets },
  });
  check(cfRoPost.status === 503, 'CF Function POST returns 503 when KV unbound');

  // Bound mock KV: validation, upsert, ranking, and dual rate-limit parity
  const kvMap = new Map();
  const mockKv = {
    get: async (k, type) => {
      if (!kvMap.has(k)) return null;
      const v = kvMap.get(k);
      return type === 'json' ? JSON.parse(v) : v;
    },
    put: async (k, v) => { kvMap.set(k, v); },
  };
  const cfEnv = {
    ASSETS: mockAssets,
    EMBER_MARKET_KV: mockKv,
    EMBER_LB_RATE_IP_MAX: '5',
    EMBER_LB_RATE_TAG_MAX: '2',
  };

  {   // the ceiling on the Pages function: the best possible score is accepted, one more is refused (a catalogued slug is a KV meta entry)
    kvMap.set('meta:ember_pong', JSON.stringify({ slug: 'ember_pong', kind: 'game' }));
    kvMap.set('meta:glasskey_hall', JSON.stringify({ slug: 'glasskey_hall', kind: 'game' }));
    const env2 = { ASSETS: mockAssets, EMBER_MARKET_KV: mockKv, EMBER_LB_RATE_IP_MAX: '1000', EMBER_LB_RATE_TAG_MAX: '1000' };
    const post = (slug, board, score, tag) => cfLb.onRequest({
      request: new Request('https://ember.segfault.site/api/v1/leaderboards/' + slug, {
        method: 'POST', headers: { 'content-type': 'application/json', 'cf-connecting-ip': '10.0.0.9' },
        body: JSON.stringify({ tag, board, score }),
      }), env: env2,
    });
    const a = await post('ember_pong', 'main', 5045, 'ACE');
    const o = await post('ember_pong', 'main', 5046, 'BEE');
    check(a.status === 200 && o.status === 400 && /not possible/.test((await o.json()).error), 'CF Function ember_pong main: 5045 accepted, 5046 refused with 400');
    const g1 = await post('glasskey_hall', 'song4', 46900, 'ACE');
    const g2 = await post('glasskey_hall', 'song4', 46901, 'BEE');
    check(g1.status === 200 && g2.status === 400, 'CF Function glasskey_hall song4: 46900 accepted, 46901 refused with 400');
    const n = await post('ember_pong', 'other', 9, 'CEE');
    check(n.status === 400, 'CF Function: a game of the site has the boards of the table and no other');
  }

  const cfBadTag = await cfLb.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/leaderboards/ember_spark', {
      method: 'POST',
      headers: { 'content-type': 'application/json', 'cf-connecting-ip': '10.0.0.2' },
      body: JSON.stringify({ tag: 'bad!tag', score: 100 }),
    }),
    env: cfEnv,
  });
  check(cfBadTag.status === 400, 'CF Function rejects bad!tag with 400');

  const cfSub1 = await cfLb.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/leaderboards/ember_spark', {
      method: 'POST',
      headers: { 'content-type': 'application/json', 'cf-connecting-ip': '10.0.0.2' },
      body: JSON.stringify({ tag: 'connor', score: 7000 }),
    }),
    env: cfEnv,
  });
  const cfSub1Json = await cfSub1.json();
  check(cfSub1.status === 200 && cfSub1Json.tag === 'CONNOR' && cfSub1Json.rank === 1 && cfSub1Json.best_score === 7000,
    'CF Function POST connor 7000 succeeds and normalizes tag');

  const cfSub2 = await cfLb.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/leaderboards/ember_spark', {
      method: 'POST',
      headers: { 'content-type': 'application/json', 'cf-connecting-ip': '10.0.0.2' },
      body: JSON.stringify({ tag: 'P1-ACE', score: 9000 }),
    }),
    env: cfEnv,
  });
  const cfSub2Json = await cfSub2.json();
  check(cfSub2.status === 200 && cfSub2Json.rank === 1 && cfSub2Json.entries[1].tag === 'CONNOR',
    'CF Function ranks P1-ACE 9000 above CONNOR 7000');

  // Hit per-tag rate limit (tag CONNOR already used 1 -> 2nd succeeds -> 3rd returns 429)
  const cfSub3 = await cfLb.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/leaderboards/ember_spark', {
      method: 'POST',
      headers: { 'content-type': 'application/json', 'cf-connecting-ip': '10.0.0.2' },
      body: JSON.stringify({ tag: 'CONNOR', score: 8500 }),
    }),
    env: cfEnv,
  });
  const cfSub4 = await cfLb.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/leaderboards/ember_spark', {
      method: 'POST',
      headers: { 'content-type': 'application/json', 'cf-connecting-ip': '10.0.0.2' },
      body: JSON.stringify({ tag: 'CONNOR', score: 9999 }),
    }),
    env: cfEnv,
  });
  check(cfSub3.status === 200 && cfSub4.status === 429,
    'CF Function enforces per-(ip, slug, tag) rate limit (429)');

  const cfGet = await cfLb.onRequest({
    request: new Request('https://ember.segfault.site/api/v1/leaderboards/ember_spark?board=main&limit=20'),
    env: cfEnv,
  });
  const cfGetJson = await cfGet.json();
  check(cfGet.status === 200 && cfGetJson.entries.length === 2 &&
        cfGetJson.entries[0].tag === 'P1-ACE' && cfGetJson.entries[0].score === 9000 &&
        cfGetJson.entries[1].tag === 'CONNOR' && cfGetJson.entries[1].score === 8500,
    'CF Function GET returns sorted best scores matching server.cjs');

  console.log(checks + ' checks, ' + failures + ' failed');
  console.log('leaderboard_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
}

main().catch((e) => {
  console.error('FAIL exception: ' + (e && e.stack ? e.stack : String(e)));
  process.exit(1);
});
