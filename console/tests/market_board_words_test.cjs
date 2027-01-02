#!/usr/bin/env node
'use strict';
// console/tests/market_board_words_test.cjs <REPO>
// The lines with which a game names its scoreboards (`// @board main time "BEST TIME"`): how they are read (web/console/board_words.js), and the life of such a
// game in the Market, the same story told to both servers: the Pages Functions on a model of their store (market_kv_model.cjs) and the local server over HTTP.
// Each part has controls: the same checks on a copy with one rule taken out must fail. No network but this computer's own. Pure 7-bit ASCII.
// Prints `market_board_words_test: PASS` or exits 1.
const fs = require('fs');
const http = require('http');
const path = require('path');
const { World, pass, copyWith, loadFunctions, request, answer, shipped } = require('./market_kv_model.cjs');
const tidy = require('../../tools/test_tmp/tidy.cjs');

const ROOT = path.resolve(process.argv[2] || '.');
const WORDS = 'web/console/board_words.js';
const RULES = 'tools/market/rules.cjs';
const ROUTE = 'functions/api/v1/[[route]].js';
const LBF = 'functions/api/v1/leaderboards/[[route]].js';
const KVS = 'tools/market/kv_store.cjs';
const LOCAL = 'tools/market/server.cjs';
const LLB = 'tools/market/leaderboards.cjs';
const CRYPTO = 'tools/market/crypto.cjs';
const LOCAL_FILES = [RULES, LOCAL, LLB, CRYPTO, WORDS].concat(['ai_reviewer.cjs', 'auth_admin.cjs', 'build_index.cjs', 'agent_grants.cjs', 'boards.json'].map((f) => 'tools/market/' + f));

let checks = 0;
let failures = 0;
function check(ok, what) { checks++; if (!ok) { failures++; console.log('FAIL ' + what); } }
const J = JSON.stringify;

// ---- how the lines are read ------------------------------------------------------------------------------------------
function reading(W, say) {
  const names = (text) => { const r = W.boardsOf(text); return r.error ? 'no ' + (/line (\d+)/.exec(r.error) || [])[1] : r.boards.map((b) => [b.board, b.kind, b.label, b.from, b.to].filter((x) => x !== undefined).join(':')).join(' '); };
  const eq = (text, want, what) => { const got = names(text); say(got === want, what + ': ' + got + (got === want ? '' : ', not ' + want)); };
  const good = [
    ['// @board main time "BEST TIME"', 'main:time:BEST TIME', 'the line as the guide has it'],
    ['// @cart.version: 1.0.0\n// @board main time "BEST TIME" from 900 to 36000\n//@board wild points "WILD CUP"\n\t //\t@board\tb-1_x\tfewest\t"A \'B\' (c)!"\t', 'main:time:BEST TIME:900:36000 wild:points:WILD CUP b-1_x:fewest:A \'B\' (c)!', 'several, in their order, with any blanks'],
    ['// @board a points "A" from -5\r\n// @board b fewest "B" to -1\r\n', 'a:points:A:-5 b:fewest:B:-1', 'lines that end as Windows writes them; numbers below zero'],
    ['// @board __proto__ points "P"\n// @board constructor time "C"', '__proto__:points:P constructor:time:C', 'names that JavaScript knows are names like any other'],
    ['// @board a points "  A  "', 'a:points:A', 'blanks round the name a player reads'],
    ['', '', 'an empty text'], ['// @boards a b\n// the @board stands here\nlet x = "// @board";\n', '', 'words that only look like it'],
    ['\n'.repeat(31) + '// @board a time "A"', 'a:time:A', 'the last line that is read, the 32nd'],
  ];
  const bad = [
    ['// @board', 'no 1'], ['// @board: main time "A"', 'no 1'], ['// @board Main time "A"', 'no 1'], ['// @board ' + 'a'.repeat(17) + ' time "A"', 'no 1'], ['// @board a/b time "A"', 'no 1'],
    ['// @board a "A"', 'no 1'], ['// @board a TIME "A"', 'no 1'], ['// @board a constructor "A"', 'no 1'], ['// @board a time', 'no 1'], ['// @board a time A', 'no 1'], ['// @board a time ""', 'no 1'],
    ['// @board a time "   "', 'no 1'], ['// @board a time "' + 'x'.repeat(17) + '"', 'no 1'], ['// @board a time "caf\u00e9"', 'no 1'], ['// @board a time "A\u0007"', 'no 1'], ['// @board a time "A" 900', 'no 1'],
    ['// @board a time "A" to 9 from 3', 'no 1'], ['// @board a time "A" from 1.5', 'no 1'], ['// @board a time "A" from 0', 'no 1'], ['// @board a time "A" to 0', 'no 1'], ['// @board a points "A" from 9 to 3', 'no 1'],
    ['// @board a points "A" to 2000000001', 'no 1'], ['// @board a points "A" from -2000000001', 'no 1'], ['\n// @board a time "A"\n// @board a points "B"', 'no 3'], ['// @board a time "Lap"\n// @board b time "LAP"', 'no 2'],
    ['\n'.repeat(32) + '// @board a time "A"', 'no 33'], ['// @board a time "A"\n' + '\n'.repeat(60) + '  // @board b time "B"', 'no 62'],
    [Array.from({ length: 13 }, (_, i) => '// @board b' + i + ' time "B ' + i + '"').join('\n'), 'no 13'],
  ];
  for (const [text, want, what] of good) eq(text, want, what);
  for (const [text, want] of bad) eq(text, want, 'refused: ' + J(text.trim().slice(0, 60)));
  for (const [text] of bad) { const e = W.boardsOf(text).error; say(/^[\x20-\x7e]{20,240}$/.test(e), 'and why is one plain sentence: ' + J(e)); }
  eq(Array.from({ length: 12 }, (_, i) => '// @board b' + i + ' time "B ' + i + '"').join('\n'), Array.from({ length: 12 }, (_, i) => 'b' + i + ':time:B ' + i).join(' '), 'twelve boards');
  const r = (kind, more) => W.ruleFor(W.boardsOf('// @board a ' + kind + ' "A"' + (more || '')).boards, 'a');
  say(r('time').best === 'low' && r('time').min === 1 && J(r('time').show) === J({ as: 'time', per_second: 60 }), 'a time: the lowest first, 1 or more, shown as a time');
  say(r('fewest').best === 'low' && !r('fewest').show && r('points').best === 'high' && r('points').max === null && r('points', ' from 3 to 7').min === 3 && r('points', ' from 3 to 7').max === 7, 'the other two kinds, and the limits');
  say(W.ruleFor(W.boardsOf('// @board a time "A"').boards, 'b') === null, 'a board that is not named has no rule');
}

// ---- the life of a game, on one server --------------------------------------------------------------------------------
const SRC = '@entry fn boot() -> i64 { lb_board("wild"); lb_board("shots"); lb_board("nope"); return 1; }\n@on_tick fn tick() { cls(1); }\n';
const HEAD = '// @cart.version: 1.0.0\n';
const THREE = '// @board main time "BEST TIME" from 900\n// @board wild points "WILD CUP" to 9000\n// @board shots fewest "FEWEST SHOTS"\n';
const LIST = [{ board: 'main', label: 'BEST TIME' }, { board: 'wild', label: 'WILD CUP' }, { board: 'shots', label: 'FEWEST SHOTS' }];

async function life(S, say) {
  const anna = await S.login('anna');
  const boss = await S.login('boss');
  const put = (slug, vc, head) => S.call('POST', '/api/v1/carts', { as: anna, body: { slug, title: 'Trial ' + slug, version: '1.0.0', version_code: vc, source: HEAD + head + SRC } });
  const look = async (slug, board) => {
    pass(300000);
    const a = (await S.call('GET', '/api/v1/leaderboards/' + slug + '?board=' + board)).json || {};
    return { best: a.best, show: a.show, boards: a.boards, board: a.board, on: (a.entries || []).map((e) => e.rank + e.tag + e.score).join(' ') };
  };
  const post = async (slug, board, tag, score, vc, more) => {
    pass(20000);
    const r = await S.call('POST', '/api/v1/leaderboards/' + slug, { body: Object.assign({ tag, board, score }, vc === undefined ? {} : { version_code: vc }, more || {}) });
    return r.status === 200 ? r.json.rank + ':' + r.json.best_score : r.status + ' ' + (r.json && r.json.error);
  };
  const is = (got, want, what) => say(J(got) === J(want), what + (J(got) === J(want) ? '' : ': ' + J(got) + ', not ' + J(want)));

  // it is published with three boards
  const first = await put('lap_trial', 100, THREE);
  is([first.status, (first.json.cart.boards || []).map((b) => b.board + b.kind).join()], [201, 'maintime,wildpoints,shotsfewest'], 'published, and the answer says which boards were read');
  is(await look('lap_trial', 'main'), { best: 'low', show: { as: 'time', per_second: 60 }, boards: LIST, board: 'main', on: '' }, 'the board of times tells a page all a board of the site tells');
  is(await look('lap_trial', 'wild'), { best: 'high', boards: LIST, board: 'wild', on: '' }, 'so does the one of points');
  is(await look('lap_trial', 'nope'), { boards: LIST, board: 'nope', on: '' }, 'a board it does not name: only the list of those it has');
  is([await post('lap_trial', 'main', 'ANNA', 1000, 100), await post('lap_trial', 'main', 'BERT', 1100, 100), await post('lap_trial', 'main', 'CARA', 950, 100, { higher_is_better: true })], ['1:1000', '2:1100', '1:950'], 'the shortest time is the first, whatever a sender says of the order');
  is([await post('lap_trial', 'main', 'BERT', 1200, 100), await post('lap_trial', 'main', 'BERT', 980, 100)], ['3:1100', '2:980'], 'a longer time changes nothing, a shorter one does');
  is((await look('lap_trial', 'main')).on, '1CARA950 2BERT980 3ANNA1000', 'the board of times');
  const no = [await post('lap_trial', 'main', 'DORA', 899, 100), await post('lap_trial', 'wild', 'DORA', 9001, 100), await post('lap_trial', 'nope', 'DORA', 5, 100)];
  say(/^400 score is not possible/.test(no[0]) && /^400 score is not possible/.test(no[1]) && no[2] === '400 this game has no such board', 'a time under the lowest, points over the highest and a board it does not name are refused (' + no.join('; ') + ')');
  is([await post('lap_trial', 'wild', 'ANNA', 50, 100), await post('lap_trial', 'wild', 'BERT', 70, 100), await post('lap_trial', 'shots', 'ANNA', 50, 100), await post('lap_trial', 'shots', 'BERT', 70, 100)], ['1:50', '1:70', '1:50', '2:70'], 'points the highest first, shots the fewest first');
  const index = ((await S.call('GET', '/api/v1/index.json')).json || {}).carts || [], one = ((await S.call('GET', '/api/v1/carts/lap_trial')).json || {}).cart || {};
  const mine = index.find((c) => c.slug === 'lap_trial') || {};
  say(mine.slug && mine.boards === undefined && mine.boards_turned === undefined && one.boards === undefined, 'the list of all games does not grow by them');

  // an update turns the times into points
  is((await put('lap_trial', 200, THREE.replace('main time "BEST TIME" from 900', 'main points "HIGH SCORE"'))).status, 200, 'an update that counts points where times were');
  is(await look('lap_trial', 'main'), { best: 'high', boards: [{ board: 'main', label: 'HIGH SCORE' }].concat(LIST.slice(1)), board: 'main', on: '' }, 'begins with an empty list');
  const late = [await post('lap_trial', 'main', 'DORA', 960, 100), await post('lap_trial', 'main', 'DORA', 960)];
  say(late.every((x) => /^400 this board counts something else since version_code 200/.test(x)), 'a time from a player who has the older version, or does not say which, is no number of points (' + late.join('; ') + ')');
  is([await post('lap_trial', 'main', 'DORA', 40, 200), await post('lap_trial', 'main', 'ANNA', 60, 200), await post('lap_trial', 'wild', 'CARA', 60, 100)], ['1:40', '1:60', '2:60'], 'the new version counts, and the board that stayed as it was still takes both');
  is([(await look('lap_trial', 'main')).on, (await look('lap_trial', 'wild')).on], ['1ANNA60 2DORA40', '1BERT70 2CARA60 3ANNA50'], 'both lists');

  // and back again
  await put('lap_trial', 300, THREE);
  is((await look('lap_trial', 'main')).on, '1CARA950 2BERT980 3ANNA1000', 'times again: the old times are back, and no points among them');
  say(/^400 this board counts/.test(await post('lap_trial', 'main', 'EMIL', 1000, 200)), 'points of the version between are no time');
  await put('lap_trial', 310, THREE.replace('from 900', 'from 960'));
  is((await look('lap_trial', 'main')).on, '1BERT980 2ANNA1000', 'an update that knows better what is possible takes the impossible off the list');
  is([await post('lap_trial', 'main', 'CARA', 990, 300), await post('lap_trial', 'main', 'EMIL', 970, 310)], ['2:990', '1:970'], 'and who stood there begins anew; the version before still counts, its times are times');

  // an update without the lines
  await put('lap_trial', 400, '');
  is(await look('lap_trial', 'main'), { board: 'main', on: '1ANNA60 2DORA40' }, 'without the lines: bare numbers as in any other game, and no time among them');
  say(/^400 this board counts/.test(await post('lap_trial', 'main', 'EMIL', 1000, 310)), 'nor does one come in with an older version');
  is(await post('lap_trial', 'main', 'EMIL', 50, 400), '2:50', 'the version of now counts');

  // lines that cannot be read: nothing happens
  const bad = await put('lap_trial', 500, '// @board main time\n');
  say(bad.status === 400 && /^@board in line 2: what a player reads stands in "quotes"/.test(bad.json.error), 'a line that is not right is not published, and the answer says which and why (' + bad.json.error + ')');
  is((await look('lap_trial', 'main')).on, '1ANNA60 2EMIL50 3DORA40', 'and the game stays as it was');

  // its author takes it off and brings it back
  is((await S.call('DELETE', '/api/v1/my-carts/lap_trial', { as: anna })).status, 200, 'taken off by its author');
  pass(300000);
  is((await put('lap_trial', 600, '// @board main points "POINTS"\n')).status, 201, 'and brought back');
  say(/^400 this board counts/.test(await post('lap_trial', 'main', 'FRED', 1000, 310)), 'a version from before still sends times, and they are still no points');

  // an administrator takes a player off a board: whatever the board counted
  await put('lap_trial', 700, THREE.replace('from 900', 'from 960'));
  await post('lap_trial', 'main', 'ANNA', 1500, 700);
  const off = await S.call('DELETE', '/api/v1/admin/leaderboards/lap_trial/anna?board=main', { as: boss });
  is([off.status, off.json.removed_count, off.json.boards], [200, 2, ['main', 'main.t']], 'an administrator takes a player off a board, in all it ever counted');
  is((await look('lap_trial', 'main')).on, '1EMIL970 2BERT980 3CARA990', 'gone there');
  await put('lap_trial', 800, '// @board main points "POINTS"\n// @board shots fewest "SHOTS"\n');
  is([(await look('lap_trial', 'main')).on, (await look('lap_trial', 'shots')).on], ['1EMIL50 2DORA40', '1ANNA50 2BERT70'], 'and in the points, not on another board');
  const all = await S.call('DELETE', '/api/v1/admin/leaderboards/lap_trial/BERT', { as: boss });
  is([all.json.removed_count, all.json.boards], [3, ['main.t', 'shots.l', 'wild']], 'and another one off every board of the game');

  // a game that had no lines, and gets them
  await put('plain_game', 100, '');
  is([await post('plain_game', 'main', 'ANNA', 7, 100), await post('plain_game', 'wild', 'ANNA', 3), await post('plain_game', 'main', 'BERT', 9)], ['1:7', '1:3', '1:9'], 'a game without the lines is as it was');
  is(await look('plain_game', 'main'), { board: 'main', on: '1BERT9 2ANNA7' }, 'and nothing is said of its boards');
  await put('plain_game', 200, '// @board main points "HIGH SCORE"\n');
  is([(await look('plain_game', 'main')).on, await post('plain_game', 'main', 'CARA', 8, 100)], ['1BERT9 2ANNA7', '2:8'], 'a name for its points changes nothing but the name');
  await put('plain_game', 300, '// @board main time "TIME"\n');
  say((await look('plain_game', 'main')).on === '' && /^400 this board counts/.test(await post('plain_game', 'main', 'CARA', 99992, 200)), 'but the numbers it had are no times, and do not become any');
}

// what the reviewer is shown: a name a player reads is as public as the title
async function reviewed(S, say) {
  const anna = await S.login('anna');
  await S.call('POST', '/api/v1/carts', { as: anna, body: { slug: 'odd_one', title: 'Odd', version: '1.0.0', version_code: 100, source: HEAD + '// @board main time "ODD WORDS 77"\n' + SRC } });
  const asked = S.asked.filter((q) => q.body.includes('ODD WORDS 77')).map((q) => q.url.split('/').pop()).sort().join();
  say(asked === 'completions,moderations', 'the names of the boards are looked at by both reviewers (' + asked + ')');
}

// what is done for a game of the site is the table's business alone
function shippedOnes(R, say) {
  const game = { slug: 'x', boards: [{ board: 'main', kind: 'time', label: 'MINE' }, { board: 'mine', kind: 'time', label: 'TWO' }], boards_turned: { main: 999999 } };
  const bad = [];
  for (const slug of R.BOARD_TABLE.names) for (const b of ['main', 'mine', 'track1', 'table2']) {
    if (J(R.boardFacts(slug, b, game)) !== J(R.boardFacts(slug, b)) || R.boardRule(slug, b, game) !== R.boardRule(slug, b)) bad.push(slug + ' ' + b);
    const p = { tag: 'ANNA', board: b, score: 100 };
    if (slug !== 'launcher' && J(R.checkSubmission(slug, p, game)) !== J(R.checkSubmission(slug, p))) bad.push(slug + ' ' + b + ' score');
    if (R.checkBoards(slug, '// @board main nonsense').boards === undefined) bad.push(slug + ' words');
  }
  say(bad.length === 0, 'nothing in a text or an entry touches the boards of a game of the site (' + (bad[0] || R.BOARD_TABLE.names.length + ' games') + ')');
}

// ---- the two servers ---------------------------------------------------------------------------------------------------
let addr = 0;
function ip() { addr++; return '198.' + (18 + ((addr >> 16) & 1)) + '.' + ((addr >> 8) & 255) + '.' + (addr & 255); }
const PEOPLE = { boss: '1', anna: '2' };
const person = (h) => ({ sub: PEOPLE[h], handle: h, name: h.toUpperCase(), email: h + '@example.com', email_verified: true });
const LLM = { code_risk: 'low', ux_hazards: [], content_flags: [], confidence: 0.99, summary: 'fine' };
const ENV = { EMBER_OAUTH_GITHUB_CLIENT_ID: 'a', EMBER_OAUTH_GITHUB_CLIENT_SECRET: 'b', EMBER_ADMIN_SUBS: 'github:1', EMBER_NEW_AUTHOR_CARTS: '20' };
const SECRET = 'words-test-secret-key-at-least-32-chars!!';

function faced(S, raw) {
  S.asked = [];
  S.ai = async (url, init) => {
    S.asked.push({ url: String(url), body: String(init && init.body) });
    return Response.json(String(url).endsWith('/moderations') ? { results: [{ flagged: false, categories: {} }] } : { choices: [{ message: { content: J(LLM) } }] });
  };
  S.call = (method, p, q) => { const y = q || {}; return raw(method, p, y.body, Object.assign({}, y.headers || {}, y.as ? { cookie: y.as.cookie, 'x-csrf-token': y.as.csrf } : {})); };
  S.login = async (handle) => {
    const a = await S.call('GET', '/api/v1/auth/login?provider=github&return_to=%2F');
    const state = new URL(a.headers.get('location')).searchParams.get('state');
    const b = await S.call('GET', '/api/v1/auth/callback?code=' + handle + '&state=' + encodeURIComponent(state), { headers: { cookie: a.headers.getSetCookie().map((c) => c.split(';')[0]).join('; ') } });
    const ck = b.headers.getSetCookie().map((c) => c.split(';')[0]).filter((c) => !c.endsWith('='));
    return { cookie: ck.join('; '), csrf: (ck.find((c) => c.startsWith('ember_csrf=')) || '').slice(11) };
  };
  return S;
}
async function pages(patches, queue) {
  const code = await loadFunctions(ROOT, patches);
  const W = new World();
  const S = {};
  const env = Object.assign({ EMBER_MARKET_KV: W.place('fra'), ASSETS: shipped([], {}), EMBER_SESSION_SECRET: SECRET, EMBER_APPROVAL_QUEUE: queue ? '1' : '0', __OAUTH_EXCHANGE: async (q) => person(q.code), __AI_FETCH: (u, i) => S.ai(u, i) },
    ENV, queue ? { EMBER_OPENAI_API_KEY: 'sk-test', EMBER_AI_REVIEW_MODE: 'balanced' } : {});
  S.close = async () => {};
  return faced(S, async (method, p, body, headers) => {
    const waits = [];
    const res = await (p.startsWith('/api/v1/leaderboards/') ? code.lb : code.route).onRequest({ request: request(method, p, { ip: ip(), body, headers }), env, waitUntil: (w) => waits.push(w) });
    const a = await answer(res);
    await Promise.all(waits);
    return a;
  });
}
async function local(patches, queue) {
  const base = patches ? copyWith(ROOT, LOCAL_FILES, patches) : ROOT;
  const { createMarketServer } = require(path.join(base, LOCAL));
  const S = {};
  const srv = createMarketServer(Object.assign({
    cartsDir: tidy.mk('board_words_carts-'), leaderboardsDir: tidy.mk('board_words_lists-'), sessionSecret: SECRET, rateLimitMax: 100000, env: ENV, approvalQueue: !!queue, lbRateLimitIpMax: 0, lbRateLimitTagMax: 0,
    oauthExchange: async ({ code }) => person(code), aiFetchFn: (u, i) => S.ai(u, i),
  }, queue ? { openaiApiKey: 'sk-test', aiReviewMode: 'balanced', aiUseModeration: true, openaiBaseUrl: 'https://ai.test/v1' } : {}));
  await new Promise((r) => srv.listen(0, '127.0.0.1', r));
  const port = srv.address().port;
  S.close = () => new Promise((r) => srv.close(r));
  return faced(S, (method, p, body, headers) => new Promise((resolve, reject) => {
    const text = body === undefined ? null : J(body);
    const req = http.request({ hostname: '127.0.0.1', port, method, path: p, agent: false, headers: Object.assign({}, headers, text === null ? {} : { 'content-type': 'application/json' }) }, (res) => {
      const parts = [];
      res.on('data', (d) => parts.push(d));
      res.on('end', () => {
        let json = null;
        try { json = JSON.parse(Buffer.concat(parts).toString('utf8')); } catch (e) { /* not json */ }
        resolve({ status: res.statusCode, json, headers: { get: (k) => res.headers[k] || null, getSetCookie: () => res.headers['set-cookie'] || [] } });
      });
    });
    req.on('error', reject);
    if (text !== null) req.write(text);
    req.end();
  }));
}
const SERVERS = [['pages', pages], ['local', local]];

async function told(story, make, patches, queue, say) {
  let S = null;
  try { S = await make(patches, queue); await story(S, say); } catch (e) { say(false, 'stopped: ' + (e && e.stack ? e.stack.split('\n').slice(0, 3).join(' ') : e)); }
  if (S) await S.close();
}
// a control must be noticed by a check, not by a program that does not start
function noticed(what, bad) { check(bad.length > 0 && !bad.some((w) => /^stopped: (Syntax|Reference|Type)Error|^stopped: Error: control/.test(w)), 'control: ' + what + ' is noticed (' + (bad[0] || 'nothing failed') + ')'); }

async function main() {
  console.log('-- reading');
  reading(require(path.join(ROOT, WORDS)), check);
  for (const [what, from, to] of [
    ['a time with the highest first', "time: { best: 'low'", "time: { best: 'high'"],
    ['a time of nothing', "(row.kind === 'time' ? 1 : LOWEST)", 'LOWEST'],
    ['a kind looked up in the wrong place', '!has(KINDS, m[1])', '!KINDS[m[1]]'],
    ['two boards of one name', 'if (boards[k].board === row.board)', 'if (false)'],
    ['two boards that read the same', 'if (boards[k].label.toUpperCase() === row.label.toUpperCase())', 'if (false)'],
    ['boards without end', 'if (boards.length === MAX_BOARDS)', 'if (false)'],
    ['a line too far down passed over in silence', 'if (low) return', 'if (false) return'],
    ['a line less', 'i <= HEAD_LINES', 'i < HEAD_LINES'],
    ['what follows the quotes passed over', "if (!m) return 'behind the quotes", "if (!m) m = []; if (false) return 'behind the quotes"],
    ['limits the wrong way round', '(r.max < r.min || ', '('],
  ]) {
    const bad = [];
    try { reading(require(path.join(copyWith(ROOT, [WORDS], [[WORDS, from, to]]), WORDS)), (ok, w) => { if (!ok) bad.push(w); }); } catch (e) { bad.push('stopped: ' + e); }
    noticed(what, bad);
  }

  console.log('-- games of the site');
  shippedOnes(require(path.join(ROOT, RULES)), check);
  {
    const bad = [];
    shippedOnes(require(path.join(copyWith(ROOT, [RULES, WORDS, 'tools/market/boards.json'], [[RULES, 'return BOARD_TABLE.names.includes(slug); }', 'return false; }']]), RULES)), (ok, w) => { if (!ok) bad.push(w); });
    noticed('a game of the site taken for any other', bad);
  }

  for (const [name, make] of SERVERS) {
    console.log('-- a life, ' + name);
    await told(life, make, null, false, (ok, what) => check(ok, name + ': ' + what));
    await told(reviewed, make, null, true, (ok, what) => check(ok, name + ': ' + what));
  }
  const on = (p, l) => ({ pages: p, local: l });
  const both = (...patch) => on([patch], [patch]);
  for (const [what, patches, queue] of [
    ['one list for all a board ever counted', both(RULES, "((rule && rule.own && SHELVES[rule.kind]) || '')", "''")],
    ['older versions heard', both(RULES, 'if (since && !(vc >= since))', 'if (false)')],
    ['a version that is not named heard', both(RULES, 'if (since && !(vc >= since))', 'if (since && vc < since)')],
    ['what an update turned not noted', on([[ROUTE, '  if (existing) R.noteTurned(entry, existing);', '']], [[LOCAL, '      R.noteTurned(entry, existingRaw);\n', '']])],
    ['what was turned forgotten with the next update', both(RULES, 'new Map(Object.entries((before && before.boards_turned) || {}))', 'new Map()')],
    ['what was turned forgotten when the game is taken off', on([[ROUTE, '    R.noteTurned(entry, grave);\n', '']], [[LOCAL, '      R.noteTurned(entry, aa.getTombstone(entry.slug));\n', '']])],
    ['a board without a name open', both(RULES, 'if (!rule && ownBoards(slug, game).length)', 'if (false)')],
    ['the game\'s own word not asked', on([[LBF, '    sub = R.checkSubmission(slug, payload, game.entry);', '    sub = R.checkSubmission(slug, payload);']], [[LLB, 'R.checkSubmission(slug, payload, game)', 'R.checkSubmission(slug, payload)']])],
    ['limits for new scores only', on([[RULES, 'score >= rule.min &&', 'true &&']], [[RULES, 'score >= rule.min &&', 'true &&']])],
    ['lines that cannot be read passed over', on([[ROUTE, '  if (!boardCheck.ok) return', '  if (!boardCheck.ok) boardCheck.boards = []; if (false) return']], [[LOCAL, '    if (!boardCheck.ok) return', '    if (!boardCheck.ok) boardCheck.boards = []; if (false) return']])],
    ['the boards in the list of all games', on([[ROUTE, '  delete out.boards; ', '  ']], [[CRYPTO, '  delete out.boards; ', '  ']])],
    ['a player taken off one list of a board', both(RULES, 'return [board, board + SHELVES.fewest, board + SHELVES.time];', 'return [board];')],
    ['a page not told', on([[LBF, 'R.boardFacts(slug, board, game.entry)', 'R.boardFacts(slug, board)']], [[LLB, 'R.boardFacts(slug, board, game)', 'R.boardFacts(slug, board)']])],
    ['names nobody looks at', both(RULES, 'entry.boards.map((b) => String(b.label))', '[]'), true],
  ]) {
    for (const [name, make] of SERVERS) {
      const bad = [];
      await told(queue ? reviewed : life, make, patches[name], !!queue, (ok, w) => { if (!ok) bad.push(w); });
      noticed(name + ', ' + what, bad);
    }
  }
  console.log(checks + ' checks, ' + failures + ' failed');
  console.log('market_board_words_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
}
main().catch((e) => { console.error('FAIL exception: ' + (e && e.stack ? e.stack : String(e))); process.exit(1); });
