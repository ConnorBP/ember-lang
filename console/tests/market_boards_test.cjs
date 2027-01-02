#!/usr/bin/env node
'use strict';
// console/tests/market_boards_test.cjs <REPO>
// The scoreboards of the Market's server on a store that behaves as Cloudflare KV does (market_kv_model.cjs): answers that come late, answers
// up to a minute old in another place, limits of a day, writes that fail. No network. Pure 7-bit ASCII.
//   table     every board of every game that ships with the site is in tools/market/boards.json, which the tool makes from the sources
//   together  players of the same moment all stay on the board, in one place and in several
//   best      a lower score of a name never takes the place of its higher one
//   old       boards an earlier version wrote are shown as they are and keep counting, also while that version still writes
//   limits    one sender, many senders, one day; what a request writes
//   open      which boards take scores, and up to which score; who may send
//   facts     every answer says which end of the board is the good one and how the game writes its values, as the table does; both servers the same
//   remove    a player an administrator took off does not come back through an older copy
//   break     the store stops at any call: nothing that was there is lost, and what was answered as stored is there
// Each group has controls: the same checks on a server with one rule taken out must fail. MARKET_CODE=<folder> runs the checks (without the
// controls) on the servers of another copy of the repository. Prints `market_boards_test: PASS` or exits 1.
const fs = require('fs');
const path = require('path');
const { World, pass, morning, luck, loadFunctions, request, answer, shipped } = require('./market_kv_model.cjs');

const ROOT = path.resolve(process.argv[2] || '.');
const CODE = process.env.MARKET_CODE ? path.resolve(process.env.MARKET_CODE) : ROOT;
const KVS = 'tools/market/kv_store.cjs';
const RULES = 'tools/market/rules.cjs';
const LBF = 'functions/api/v1/leaderboards/[[route]].js';
const T = require(path.join(ROOT, 'tools', 'market', 'board_table.cjs'));
const LB = require(path.join(ROOT, 'tools', 'market', 'leaderboards.cjs'));
const TABLE = JSON.parse(fs.readFileSync(path.join(ROOT, 'tools', 'market', 'boards.json'), 'utf8'));

let checks = 0;
let failures = 0;
function check(ok, what) {
  checks++;
  if (!ok) { failures++; console.log('FAIL ' + what); }
}

// ---- a site: one store, its places, the games that ship with it ----
const GAMES = Object.keys(TABLE.games).map((slug) => ({ slug, title: slug, kind: 'game', version_code: 100, official: true, author: 'Ember Team', summary: '' }));
function site(code, o) {
  const x = Object.assign({ env: {} }, o || {});
  const W = new World(x.world);
  const envs = new Map();
  const S = {
    W,
    env(place, fresh) {
      if (!envs.has(place) || fresh) envs.set(place, Object.assign({ EMBER_MARKET_KV: W.place(place), ASSETS: shipped(GAMES) }, x.env));
      return envs.get(place);
    },
    call: (method, p, q) => { const y = q || {}; return code.lb.onRequest({ request: request(method, '/api/v1/leaderboards/' + p, y), env: S.env(y.place || 'fra', y.fresh) }).then(answer); },
    post: (slug, body, q) => S.call('POST', slug, Object.assign({ body }, q || {})),
    async get(slug, board, q) {
      const r = await S.call('GET', slug + '?limit=50&board=' + (board || 'main'), q);
      return r.json && r.json.entries ? r.json.entries : [];
    },
    async tags(slug, board, q) { return (await S.get(slug, board, q)).map((e) => e.tag); },
  };
  return S;
}
let addr = 0;
function ip() { addr++; return '198.' + (18 + ((addr >> 16) & 1)) + '.' + ((addr >> 8) & 255) + '.' + (addr & 255); }
const name = (i) => 'P' + String(i).padStart(4, '0');

// A group is a function (code, say) that calls say(ok, text). The real code must pass all of it, each control must fail at least one.
async function group(title, fn, controls) {
  console.log('-- ' + title);
  const run = async (code, say) => { try { await fn(code, say); } catch (e) { say(false, 'stopped: ' + (e && e.stack ? e.stack.split('\n').slice(0, 3).join(' ') : e)); } };
  await run(await loadFunctions(CODE), (ok, what) => check(ok, title + ': ' + what));
  if (process.env.MARKET_CODE) return;
  for (const [what, patches] of controls) {
    const bad = [];
    await run(await loadFunctions(ROOT, patches), (ok, w) => { if (!ok) bad.push(w); });
    check(bad.length > 0 && !bad.some((w) => /^stopped: (Syntax|Reference|Type)Error/.test(w)), title + ', control: ' + what + ' is noticed (' + (bad[0] || 'nothing failed') + ')');
  }
}

// ---------------------------------------------------------------------------------------------------------------------
function table() {
  console.log('-- table');
  const made = T.build(ROOT);
  check(made.problems.length === 0, 'table: every board of every game has its row: ' + made.problems.join('; '));
  check(made.text === fs.readFileSync(path.join(ROOT, 'tools', 'market', 'boards.json'), 'utf8'), 'table: boards.json is what the sources give (node tools/market/board_table.cjs)');
  const games = T.readGames(ROOT);
  const rows = Object.values(TABLE.games).reduce((n, g) => n + Object.keys(g).length, 0);
  check(Object.keys(TABLE.games).length >= 26 && rows >= 38, 'table: ' + rows + ' boards of ' + Object.keys(TABLE.games).length + ' games');
  for (const g of Object.keys(games)) check(TABLE.names.includes(g), 'table: the name ' + g + ' is kept for the site');
  for (const [slug, g] of Object.entries(TABLE.games)) for (const [b, r] of Object.entries(g)) check((r.max === null || r.max > 0) && typeof r.why === 'string' && r.why.length > 10, 'table: ' + slug + ' ' + b + ' has a highest score or says why not');
  // controls: a game with a board more, a new game with a board, a constant that changed, a board that is gone
  const change = (slug, f) => Object.assign({}, games, { [slug]: f(games[slug] || '') });
  const probs = (gs) => T.makeTable(gs).problems.join('; ');
  check(/mosskeep: the board "extra" has no line/.test(probs(change('mosskeep', (s) => s + '\nfn more() { lb_board("extra"); }\n'))), 'table, control: a new board in a game is noticed');
  check(/brand_new: the board "main" has no line/.test(probs(change('brand_new', () => '@on_tick fn tick() { if (btnp(4)) { lb_submit("ABC", 1); } }'))), 'table, control: a new game with a board is noticed');
  check(!/mosskeep/.test(probs(change('mosskeep', (s) => s + '\n// lb_board("extra")\n'))), 'table: a board in a comment is none');
  check(T.makeTable(change('steamworks', (s) => s.replace(/const NUM_LEVELS: i64 = \d+;/, 'const NUM_LEVELS: i64 = 25;'))).games.steamworks.main.max === 25000, 'table, control: a changed game changes its row');
  check(/homefire: the game has no board "sheep"/.test(probs(change('homefire', (s) => s.replace(/lb_board\("sheep"\)/g, 'lb_board("main")')))), 'table, control: a board that is gone is noticed');
  // the karts: a faster kart makes the time nobody can beat shorter, and a board of times without such a time is no row
  const karts = (from, to) => T.makeTable(change('wildfire_karts', (s) => { if (!s.includes(from)) throw new Error('no ' + from); return s.replace(from, to); })).games.wildfire_karts.track1.min;
  check(karts('const TOP: i64 = 3584;', 'const TOP: i64 = 4000;') < TABLE.games.wildfire_karts.track1.min, 'table, control: a faster kart lowers the time nobody can beat');
  check(karts('const LAPS: i64 = 3;', 'const LAPS: i64 = 2;') < TABLE.games.wildfire_karts.track1.min, 'table, control: a shorter race lowers it too');
  const bare = Object.assign({}, T.RULES, { wildfire_karts: Object.assign({}, T.RULES.wildfire_karts, { track1: { best: 'low', max: 5, why: 'a control without a least time' } }) });
  check(/wildfire_karts track1: the lowest value is the best one, so the line needs a min/.test(T.makeTable(games, bare).problems.join('; ')), 'table, control: a board of times without a least time is noticed');
  // a display that is no display: every kind is looked at, so a typing mistake stops here and not on the page
  const shown = (show) => T.makeTable(games, Object.assign({}, T.RULES, { ember_brawl: Object.assign({}, T.RULES.ember_brawl, { wild: { label: 'WILD', max: 5, why: 'a control of the display', show } }) })).problems.join('; ');
  check(shown({ as: 'time', per_second: 60 }) === '' && shown({ as: 'steps', step: 1000, word: 'ROOMS', last: 9, last_word: 'ALL', digits: 3 }) === '', 'table: a new board may name either display without a line of code');
  for (const bad of [{ as: 'clock' }, { as: 'time' }, { as: 'time', per_second: 0 }, { as: 'time', per_second: 60, hours: 1 }, { as: 'steps', step: 1000, word: 'won', last: 9, last_word: 'ALL', digits: 3 }, { as: 'steps', step: 1000, word: 'WON', last: 9, digits: 3 }, null]) check(/ember_brawl wild: /.test(shown(bad)), 'table, control: the display ' + JSON.stringify(bad) + ' is refused');
  // the names of the boards: a game with several needs one for each, in words that stand in it and differ
  const named = (over) => T.makeTable(games, Object.assign({}, T.RULES, { ember_brawl: Object.assign({}, T.RULES.ember_brawl, { wild: Object.assign({}, T.RULES.ember_brawl.wild, over) }) })).problems.join('; ');
  check(named({}) === '', 'table: the names as they are');
  for (const [what, label] of [['no name', undefined], ['a name the game does not know', 'WILDEST'], ['the name of the other board', 'WARM'], ['small letters', 'Wild']]) check(/ember_brawl wild: .*label/.test(named({ label })), 'table, control: ' + what + ' is noticed (' + named({ label }) + ')');
  for (const [slug, g] of Object.entries(TABLE.games)) {
    const open = Object.values(g).filter((r) => !r.earlier);
    check(open.length === 1 ? !open[0].label : open.every((r) => r.label), 'table: ' + slug + ', ' + open.length + ' boards to choose from, ' + (open.length === 1 ? 'no name needed' : open.map((r) => r.label).join(', ')));
  }
  // every row: the highest score is taken, one more is not (the local server; the other one reads the same row)
  const store = LB.createLeaderboardStore({ rateLimitIpMax: 0, rateLimitTagMax: 0 });
  for (const [slug, g] of Object.entries(TABLE.games)) {
    for (const [b, r] of Object.entries(g)) {
      const top = r.max === null ? 2000000000 : r.max;
      const yes = store.submitScore('1.1.1.1', slug, { tag: 'TOP', board: b, score: top });
      const no = store.submitScore('1.1.1.1', slug, { tag: 'OVER', board: b, score: top + 1 });
      check(yes.ok && !no.ok && no.status === 400, 'table: ' + slug + ' ' + b + ' takes ' + top + ' and nothing above');
      if (r.best !== 'low') continue;
      // the lowest value is the best one: the least possible is taken and leads, one less is not
      const fast = store.submitScore('1.1.1.1', slug, { tag: 'FAST', board: b, score: r.min });
      const faster = store.submitScore('1.1.1.1', slug, { tag: 'UNDER', board: b, score: r.min - 1 });
      check(fast.ok && fast.body.rank === 1 && !faster.ok && faster.status === 400, 'table: ' + slug + ' ' + b + ' takes ' + r.min + ' as the first place and nothing below');
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------------
async function together(code, say) {
  {   // four, and forty, at the same moment in one place
    const S = site(code);
    for (const n of [4, 40]) {
      const slug = n === 4 ? 'cinder_run' : 'ridge_run';
      const rs = await Promise.all(Array.from({ length: n }, (_, i) => S.post(slug, { tag: name(i), score: 100 + i }, { ip: ip() })));
      say(rs.every((r) => r.status === 200), n + ' scores of one moment are all taken');
      const board = await S.get(slug);
      say(board.length === n && board[0].tag === name(n - 1) && board[0].rank === 1, 'and all ' + n + ' are on the board at once, best first (' + board.length + ')');
    }
  }
  {   // three places that hear of one another a minute later
    const S = site(code);
    await S.get('updraft', 'main', { place: 'fra' }); await S.get('updraft', 'main', { place: 'nyc' }); await S.get('updraft', 'main', { place: 'syd' });
    const told = [];
    for (let i = 0; i < 12; i++) {
      const place = ['fra', 'nyc', 'syd'][i % 3];
      const r = await S.post('updraft', { tag: name(i), score: 500 + i }, { place, ip: ip() });
      if (r.status === 200) told.push(name(i));
      pass(3000);
    }
    say(told.length === 12, 'twelve scores from three places are taken');
    const own = await S.tags('updraft', 'main', { place: 'nyc' });
    say(own.includes(name(10)), 'a player finds the score he just sent');
    pass(200000);
    for (const place of ['fra', 'nyc', 'syd']) {
      const t = await S.tags('updraft', 'main', { place, fresh: true });
      say(told.every((x) => t.includes(x)), 'three minutes later ' + place + ' shows all twelve (' + t.length + ')');
    }
  }
  {   // a visitor's request that makes the view while a score comes
    const S = site(code);
    await S.post('kiln_stack', { tag: 'FIRST', score: 10 }, { ip: ip() });
    pass(200000);
    const [, r] = await Promise.all([S.get('kiln_stack', 'main', { fresh: true }), S.post('kiln_stack', { tag: 'SECOND', score: 20 }, { ip: ip() })]);
    say(r.status === 200, 'a score that comes while a visitor looks is taken');
    pass(200000);
    say((await S.tags('kiln_stack', 'main', { fresh: true })).join() === 'SECOND,FIRST', 'and is there for the next visitor');
  }
  {   // a visitor in a place that has not heard of the score yet: what he finds and keeps does not hide it
    for (const first of [false, true]) {
      const S = site(code);
      const g = 'prism_break';
      S.W.seed('lb:' + g + ':main', { slug: g, board: 'main', higher_is_better: true, entries: [{ tag: 'OLDIE', score: 5, updated_at: '2026-12-20T00:00:00.000Z' }] });
      if (!first) { await S.post(g, { tag: 'EARLY', score: 10 }, { ip: ip() }); pass(200000); await S.get(g, 'main', { place: 'nyc', fresh: true }); pass(50000); }
      await S.call('GET', g, { place: 'syd' });
      await S.post(g, { tag: 'LATE', score: 20 }, { ip: ip(), place: 'fra' });
      pass(11000);
      await S.get(g, 'main', { place: 'nyc', fresh: true });
      await S.get(g, 'main', { place: 'syd', fresh: true });
      pass(200000);
      let all = true;
      for (const place of ['fra', 'nyc', 'syd']) { await S.get(g, 'main', { place, fresh: true }); pass(61000); all = all && (await S.tags(g, 'main', { place, fresh: true }))[0] === 'LATE'; }
      say(all, 'a visitor somewhere else in the same minute does not hide a score' + (first ? ', also on a board of an earlier version' : ''));
    }
  }
}

async function best(code, say) {
  const S = site(code);
  // the same name in two places: the second place does not know the higher score yet
  await S.get('blaze_maze', 'main', { place: 'nyc' });
  await S.post('blaze_maze', { tag: 'ANNA', score: 100 }, { place: 'fra', ip: ip() });
  pass(200000);
  await S.get('blaze_maze', 'main', { place: 'nyc', fresh: true });
  await S.post('blaze_maze', { tag: 'ANNA', score: 900 }, { place: 'fra', ip: ip() });
  pass(5000);
  const low = await S.post('blaze_maze', { tag: 'ANNA', score: 300 }, { place: 'nyc', ip: ip() });
  say(low.status === 200, 'a lower score from a place that has not heard of the higher one is answered');
  pass(200000);
  for (const place of ['fra', 'nyc']) {
    const b = await S.get('blaze_maze', 'main', { place, fresh: true });
    say(b.length === 1 && b[0].tag === 'ANNA' && b[0].score === 900, place + ': the higher score stands (' + JSON.stringify(b.map((e) => e.score)) + ')');
  }
  const again = await S.post('blaze_maze', { tag: 'ANNA', score: 500 }, { place: 'nyc', ip: ip() });
  say(again.json.improved === false && again.json.best_score === 900 && again.json.rank === 1, 'a later lower score answers with the best one');
  // both at once
  await Promise.all([S.post('blaze_maze', { tag: 'BERT', score: 700 }, { ip: ip() }), S.post('blaze_maze', { tag: 'BERT', score: 200 }, { ip: ip() })]);
  say((await S.get('blaze_maze')).find((e) => e.tag === 'BERT').score === 700, 'two scores of one name at the same moment: the higher one stands');
  // a board where less is better, of a community cart
  S.W.seed('meta:trial', { slug: 'trial', kind: 'game', version_code: 1 });
  S.W.seed('cart:trial', '@entry fn boot() -> i64 { lb_board("lap"); return 1; }');
  await S.post('trial', { tag: 'AAA', board: 'lap', score: 90, higher_is_better: false }, { ip: ip() });
  await S.post('trial', { tag: 'AAA', board: 'lap', score: 95, higher_is_better: false }, { ip: ip() });
  await S.post('trial', { tag: 'BBB', board: 'lap', score: 80 }, { ip: ip() });
  pass(200000);
  say((await S.get('trial', 'lap', { fresh: true })).map((e) => e.tag + e.score).join() === 'BBB80,AAA90', 'the same where the lowest is best');
}

// ---------------------------------------------------------------------------------------------------------------------
function oldBoard(slug, board, n, seed) {
  const entries = [];
  const low = ((TABLE.games[slug] || {})[board] || {}).best === 'low';
  for (let i = 0; i < n; i++) entries.push({ rank: i + 1, tag: 'O' + String(seed).padStart(2, '0') + String(i).padStart(3, '0'), score: low ? 200 + i * 2 : 200 - i * 2, updated_at: new Date(Date.UTC(2026, 11, 20, 10, i % 60, seed % 60)).toISOString() });
  return { slug, board, higher_is_better: !low, entries };
}
async function old(code, say) {
  const S = site(code);
  const boards = [];
  let k = 0;
  for (const [slug, g] of Object.entries(TABLE.games)) for (const b of Object.keys(g)) boards.push([slug, b, oldBoard(slug, b, 50, k++)]);
  for (const [slug, b, rec] of boards) S.W.seed('lb:' + slug + ':' + b, rec);
  const same = (got, rec) => JSON.stringify(got.map((e) => [e.rank, e.tag, e.score, e.updated_at])) === JSON.stringify(rec.entries.map((e) => [e.rank, e.tag, e.score, e.updated_at]));
  let fine = 0;
  for (const [slug, b, rec] of boards) { const two = await Promise.all([S.get(slug, b), S.get(slug, b)]); if (two.every((x) => same(x, rec))) fine++; }
  say(fine === boards.length, 'the first visitors, two at a time, see all ' + boards.length + ' old boards as they were (' + fine + ')');
  const first = S.W.count.writes;
  say(first <= 2 * boards.length, 'the first look at every board wrote ' + first + ' times');
  S.W.reset();
  for (const [slug, b] of boards) await S.get(slug, b, { fresh: true });
  say(S.W.count.writes === 0 && S.W.count.lists === 0, 'the second look writes nothing and lists nothing (' + JSON.stringify(S.W.count) + ')');
  say(boards.every(([slug, b, rec]) => S.W.raw('lb:' + slug + ':' + b) === JSON.stringify(rec)), 'the old records stand untouched');
  // new scores beside the old ones: a name of the old board, a new name, both at once
  const [slug, b, rec] = boards.find((x) => x[0] === 'cinder_run');
  const top = rec.entries[10];
  const rs = await Promise.all([S.post(slug, { tag: 'NEWONE', board: b, score: 199 }, { ip: ip() }), S.post(slug, { tag: top.tag, board: b, score: 500 }, { ip: ip() }), S.post(slug, { tag: rec.entries[5].tag, board: b, score: 1 }, { ip: ip() })]);
  say(rs.every((r) => r.status === 200) && rs[2].json.improved === false && rs[2].json.best_score === rec.entries[5].score, 'an old name with a lower score keeps its old one');
  pass(200000);
  const now = await S.get(slug, b, { fresh: true });
  say(now.length === 50 && now[0].tag === top.tag && now[0].score === 500 && now.some((e) => e.tag === 'NEWONE') && rec.entries.slice(0, 49).every((e) => now.some((x) => x.tag === e.tag && x.score >= e.score)), 'new and old scores stand together, each name once');
  // a copy of the earlier version still writes its record (the minute of a deployment)
  const lateRec = S.W.json('lb:' + slug + ':' + b);
  lateRec.entries[0] = { tag: 'LATEOLD', score: 450, updated_at: new Date(Date.now()).toISOString() };
  S.W.seed('lb:' + slug + ':' + b, lateRec);
  pass(70000);
  say((await S.tags(slug, b, { fresh: true })).includes('LATEOLD'), 'a score the earlier version writes meanwhile counts too');
}

// ---------------------------------------------------------------------------------------------------------------------
async function limits(code, say) {
  {   // one sender, 300 at once
    const S = site(code, { world: { delay: 5 } });
    const rs = await Promise.all(Array.from({ length: 300 }, (_, i) => S.post('drift_rock', { tag: name(i), score: 1000 + i }, { ip: '192.0.2.5' })));
    const ok = rs.filter((r) => r.status === 200).length;
    say(ok === 30 && rs.filter((r) => r.status === 429).length === 270, '300 scores of one sender at the same moment: 30 are taken (' + ok + ')');
    say(S.W.count.writes <= 65, 'and the store is written ' + S.W.count.writes + ' times');
    S.W.reset();
    say((await S.post('drift_rock', { tag: 'MORE', score: 5 }, { ip: '192.0.2.5' })).status === 429 && S.W.count.writes === 0, 'a refused score writes nothing');
    say((await S.post('drift_rock', { tag: 'OTHER', score: 5000 }, { ip: '192.0.2.6' })).status === 200, 'another sender is not held up');
    const v6 = await Promise.all(Array.from({ length: 60 }, (_, i) => S.post('wyrm_grid', { tag: name(i), score: 10 + i }, { ip: '2001:db8:1:2:' + i.toString(16) + '::1' })));
    say(v6.filter((r) => r.status === 200).length === 30, 'the addresses of one home network count as one sender');
    // the same sender all day long
    let day = 30;
    for (let m = 0; m < 20; m++) { pass(61000); const r = await Promise.all(Array.from({ length: 30 }, (_, i) => S.post('last_ember', { tag: name(m * 30 + i), score: 100000 + m * 30 + i }, { ip: '192.0.2.5' }))); day += r.filter((x) => x.status === 200).length; }
    say(day === 150, 'one sender has 150 new bests stored in a day and no more (' + day + ')');
  }
  {   // 400 senders at once, and again
    const S = site(code, { world: { daily: 1000 } });
    let ok = 0;
    for (let round = 0; round < 3; round++) {
      const rs = await Promise.all(Array.from({ length: 400 }, (_, i) => S.post(['ridge_run', 'updraft', 'kiln_stack'][round], { tag: name(i), score: 1000 + i }, { ip: ip() })));
      ok += rs.filter((r) => r.status === 200).length;
      pass(61000);
    }
    say(ok >= 250 && S.W.count.writes <= 810, '1200 scores of 1200 senders: ' + ok + ' are taken, with ' + S.W.count.writes + ' of the 1000 writes of the day');
    say((await S.tags('ridge_run', 'main', { fresh: true })).length === 50, 'the boards are still shown');
    pass(86400000);
    say((await S.post('ridge_run', { tag: 'NEXTDAY', score: 999999 }, { ip: ip() })).status === 200 || S.W.daily <= S.W.count.writes, 'the next day takes scores again');
  }
  {   // three copies of the program share the day
    const S = site(code);
    let ok = 0;
    for (let round = 0; round < 12; round++) {
      for (const place of ['fra', 'nyc', 'syd']) {
        const rs = await Promise.all(Array.from({ length: 20 }, () => { addr++; return S.post('prism_break', { tag: name(addr % 9000), score: 1000 + addr }, { ip: ip(), place }); }));
        ok += rs.filter((r) => r.status === 200).length;
      }
      pass(61000);
    }
    say(S.W.count.writes <= 950, '720 scores through three copies of the program: ' + ok + ' are taken, ' + S.W.count.writes + ' writes');
  }
  {   // what a request costs
    const S = site(code);
    luck(0.99);
    const cost = async (fn) => { S.W.reset(); await fn(); return [S.W.count.writes, S.W.count.lists, S.W.count.deletes].join('/'); };
    say((await cost(() => S.post('sunward', { tag: 'ANNA', score: 100 }, { ip: ip() }))) === '2/1/0' || (await cost(async () => {})) !== '0/0/0', 'a new best writes twice and lists once');
    const c2 = await cost(() => S.post('sunward', { tag: 'ANNA', score: 100 }, { ip: ip() }));
    const c3 = await cost(() => S.post('sunward', { tag: 'ANNA', score: 7 }, { ip: ip() }));
    say(c2 === '0/0/0' && c3 === '0/0/0', 'a score that is not better writes nothing (' + c2 + ' ' + c3 + ')');
    pass(200000);
    const c4 = await cost(() => S.get('sunward'));
    say(c4 === '1/1/0', 'the first visitor after three quiet minutes lists once and keeps the view (' + c4 + ')');
    const c5 = await cost(async () => { for (let i = 0; i < 100; i++) { pass(60000); await S.get('sunward', 'main', { fresh: i % 5 === 0 }); } });
    say(c5 === '0/0/0', 'a hundred visitors after that write and list nothing (' + c5 + ')');
    // a board that nobody has played yet, and its first score
    say((await S.get('tidewatch')).length === 0 && (await S.get('tidewatch')).length === 0, '(setup) an empty board');
    await S.post('tidewatch', { tag: 'FIRST', score: 5 }, { ip: ip(), place: 'nyc' });
    pass(61000);
    say((await S.tags('tidewatch')).join() === 'FIRST', 'the first score of a board is there a minute later, also where somebody looked before');
    const c6 = await cost(async () => { for (let i = 0; i < 300; i++) await S.get('sunward', 'zz' + i); });
    say(c6 === '0/0/0', 'asking for boards that do not exist writes and lists nothing (' + c6 + ')');
    const c7 = await cost(async () => { for (let i = 0; i < 2000; i++) { pass(1000); await S.get(GAMES[i % GAMES.length].slug, 'main', { fresh: i % 40 === 0 && i < 400 }); } });
    say(Number(c7.split('/')[0]) <= 60 && Number(c7.split('/')[1]) <= 700, '2000 requests for all the boards in half an hour: writes/lists/deletes ' + c7);
    luck();
  }
  {   // a home with many networks (IPv6: a /56 holds 256 of the /64 that count for a minute)
    const S = site(code);
    const at = (home, i) => '2001:db8:7:' + (home + (i % 200)).toString(16) + '::' + (i + 1).toString(16);
    let ok = 0;
    for (let i = 0; i < 400; i++) { pass(1000); if ((await S.post(['kiln_stack', 'updraft'][i % 2], { tag: name(i), score: 1000 + i }, { ip: at(0x4200, i) })).status === 200) ok++; }
    say(ok === 150, 'the networks of one home have the day of one sender (' + ok + ' new bests)');
    say((await S.post('kiln_stack', { tag: 'NEXTDOOR', score: 9999 }, { ip: at(0x4300, 1) })).status === 200, 'the home next door has its own');
  }
  {   // copies of the program that end after one score each
    const S = site(code);
    morning();
    let ok = 0;
    for (let i = 0; i < 700; i++) { pass(60000); if ((await S.post(['kiln_stack', 'updraft', 'ridge_run'][i % 3], { tag: name(i), score: 1000 + i }, { ip: ip(), place: ['fra', 'nyc'][i % 2], fresh: true })).status === 200) ok++; }
    say(ok >= 220 && S.W.count.writes <= 760, '700 scores, each to a copy of the program that has just begun: ' + ok + ' are taken, ' + S.W.count.writes + ' writes');
  }
}

// ---- the numbers of the day, when several places are busy at once: each hears the others in spite of answers that are a minute old ----
async function places(code, say) {
  let at = 1;
  const chance = () => (at = (at * 48271) % 2147483647) / 2147483647;      // (the moments of the senders; the same in every run)
  // each place has four senders and a score about every `every` seconds, until nothing is taken any more
  const busy = async (S, n, every) => {
    let refused = 0;
    for (let i = 0; i < 5000 && refused < 60; i++) {
      const p = Math.floor(chance() * n);
      const r = await S.post('drift_rock', { tag: name(i % 9000), score: 1000 + i }, { ip: '192.0.' + (10 + p) + '.' + (1 + Math.floor(chance() * 4)), place: 'b' + p });
      refused = r.status === 503 ? refused + 1 : 0;
      pass((every * 1000 / n) * (0.5 + chance()));
    }
  };
  for (const [n, every, most] of [[1, 3, 600], [2, 3, 680], [3, 3, 730], [6, 3, 870], [3, 20, 650], [3, 0.7, 950]]) {
    let worst = 0, least = Infinity;
    for (let round = 0; round < 3; round++) { const S = site(code); morning(); await busy(S, n, every); worst = Math.max(worst, S.W.count.writes); least = Math.min(least, S.W.count.writes); }
    say(worst <= most && least >= 560, n + ' places, in each a score every ' + every + ' s: the 600 writes of the day are used and not many more (' + least + ' to ' + worst + ')');
  }
  {   // the day it goes live: what copies of the version before have told, and go on telling, in the one record there was
    const S = site(code); morning();
    const key = 'day:' + new Date(Date.now()).toISOString().slice(0, 10);
    S.W.seed(key, { old00001: 300, old00002: 100 });
    for (let i = 0; i < 40; i++) { await S.post('drift_rock', { tag: name(i), score: 1000 + i }, { ip: ip(), place: 'fra' }); pass(3000); }
    const before = S.W.count.writes;
    S.W.seed(key, { old00001: 480, old00002: 100 }); pass(61000);
    let taken = 0; for (let i = 100; i < 160; i++) { if ((await S.post('drift_rock', { tag: name(i), score: 5000 + i }, { ip: ip(), place: 'fra' })).status === 200) taken++; pass(3000); }
    say(before >= 80 && before <= 100 && taken === 0, 'what the version before has written that day counts, also what it goes on writing (' + before + ' writes beside its 400; ' + taken + ' scores beside its 580)');
  }
  {   // a copy that told its number and ended; others are busy for hours after it; then a new place begins
    const S = site(code); morning();
    for (let i = 0; i < 60; i++) { await S.post('drift_rock', { tag: name(i), score: 1000 + i }, { ip: ip(), place: 'early' }); pass(3000); }
    const early = S.W.count.writes;
    for (let i = 0; i < 190; i++) { pass(150000); await S.post('drift_rock', { tag: name(1000 + i), score: 3000 + i }, { ip: ip(), place: 'long' }); }
    pass(61000); const all = S.W.count.writes;
    const told = Object.values(S.W.json(S.W.log.filter(([w, k]) => w === 'put' && k.startsWith('day:')).pop()[1])).reduce((a, b) => a + b, 0);
    say(told >= all - 40 && told <= all + 10, 'the newest telling says what all copies have written, not only its own (' + told + ' of ' + all + ')');
    for (let i = 0; i < 300; i++) { await S.post('drift_rock', { tag: name(2000 + i), score: 9000 + i }, { ip: ip(), place: 'late' }); pass(1000); }
    say(early >= 120 && all >= 520 && all < 590 && S.W.count.writes <= 630, 'a place that begins late knows what was written since the morning, also by copies that ended long ago (' + early + ', ' + all + ', ' + S.W.count.writes + ' writes)');
  }
  {   // a copy that has just begun, on a day that is nearly used up, and many at one moment
    const S = site(code, { world: { delay: 5 } }); morning();
    S.W.seed('day:' + new Date(Date.now()).toISOString().slice(0, 10) + ':7', { old00001: 590 });
    const rs = await Promise.all(Array.from({ length: 100 }, (_, i) => S.post('drift_rock', { tag: name(i), score: 1000 + i }, { ip: ip() })));
    say(S.W.count.writes <= 12 && rs.filter((r) => r.status === 503).length >= 94, 'a hundred at one moment in a place that has just begun, when 590 of the 600 are used: ' + S.W.count.writes + ' writes');
  }
  {   // what hearing costs
    const S = site(code); morning();
    await S.post('drift_rock', { tag: 'ANNA', score: 5 }, { ip: ip() }); S.W.reset();
    await S.post('drift_rock', { tag: 'BERT', score: 6 }, { ip: ip(), fresh: true }); const first = [S.W.count.reads, S.W.calls]; S.W.reset();
    await S.post('drift_rock', { tag: 'CLEO', score: 7 }, { ip: ip() }); const next = [S.W.count.reads, S.W.calls];
    say(first[0] <= 30 && first[1] <= 14 && next[0] <= first[0] - 15, 'the first score of a copy reads the sixteen records in one call, the next one within the minute does not (' + first.join(' reads, ') + ' calls; then ' + next.join(' reads, ') + ' calls)');
  }
}

// ---------------------------------------------------------------------------------------------------------------------
async function open(code, say) {
  const S = site(code);
  const post = async (slug, body, q) => (await S.post(slug, body, Object.assign({ ip: ip() }, q || {}))).status;
  say((await post('cinder_run', { tag: 'AAA', board: 'made_up', score: 5 })) === 400 && S.W.count.writes === 0, 'a game of the site has the boards of the table and no other, and the refusal writes nothing');
  say((await post('cinder_run', { tag: 'AAA', board: 'main', score: 5, higher_is_better: false })) === 200 && (await post('cinder_run', { tag: 'BBB', board: 'main', score: 9 })) === 200 && (await S.tags('cinder_run')).join() === 'BBB,AAA', 'the table says which way round a board is, not its first sender');
  say((await post('steamworks', { tag: 'AAA', score: TABLE.games.steamworks.main.max })) === 200 && (await post('steamworks', { tag: 'BBB', score: TABLE.games.steamworks.main.max + 1 })) === 400 && (await post('steamworks', { tag: 'CCC', score: -1 })) === 400, 'the highest possible score is taken, one more or less than nothing is not');
  // community carts
  S.W.seed('meta:comm', { slug: 'comm', kind: 'game', version_code: 1 });
  S.W.seed('cart:comm', '@entry fn boot() -> i64 { return lb_board("speed"); }');
  say((await post('comm', { tag: 'AAA', board: 'speed', score: 5 })) === 200 && (await post('comm', { tag: 'AAA', score: 5 })) === 200 && (await post('comm', { tag: 'AAA', board: 'other', score: 5 })) === 400, 'a community cart has the boards its text names, and "main"');
  S.W.seed('lb:comm:oldone', { slug: 'comm', board: 'oldone', higher_is_better: true, entries: [{ tag: 'OLDIE', score: 3, updated_at: '2026-12-01T00:00:00.000Z' }] });
  say((await post('comm', { tag: 'AAA', board: 'oldone', score: 5 })) === 200 && (await S.tags('comm', 'oldone')).join() === 'AAA,OLDIE', 'and the boards it has already');
  S.W.seed('meta:dyn', { slug: 'dyn', kind: 'game', version_code: 1 });
  S.W.seed('cart:dyn', '@entry fn boot() -> i64 { let b: u8[8]; return lb_board(b[..]); }');
  const many = async (from, n, who) => { let ok = 0; for (let i = 0; i < n; i++) { pass(13000); if ((await post('dyn', { tag: 'AAA', board: from + i, score: 5 }, { ip: who || ip() })) === 200) ok++; } return ok; };
  const junk = await many('junk', 60, '192.0.2.77');
  say(junk === 20, 'a cart that makes the names while it runs: one sender opens 20 boards in a day (' + junk + ' of 60)');
  say((await post('dyn', { tag: 'BBB', board: 'junk3', score: 5 }, { ip: '192.0.2.77' })) === 200, 'and may play on those that are open');
  say((await many('level', 20)) === 20 && (await many('room', 15)) === 15, 'others open theirs meanwhile');
  let days = 0;
  for (let d = 0; d < 60; d++) { pass(86400000); if ((await post('dyn', { tag: 'BOB', board: 'day-' + d, score: 100 + d }, { ip: '192.0.2.78' })) === 200) days++; }
  say(days === 60 && (await S.tags('dyn', 'day-59')).join() === 'BOB', 'a game with a board a day goes on day after day (' + days + ' of 60)');
  S.W.seed('lbn:dyn', Array.from({ length: 1999 }, (_, i) => 'x' + i));
  pass(61000);
  say((await post('dyn', { tag: 'BOB', board: 'last', score: 1 })) === 200 && (await post('dyn', { tag: 'BOB', board: 'toomany', score: 1 })) === 400 && (await post('dyn', { tag: 'BOB', board: 'day-3', score: 1 })) === 200, 'there is an end at 2000, and what is open stays open');
  // who sends
  const from = async (origin) => post('updraft', { tag: 'ORI', score: 5 }, { headers: origin ? { origin } : {} });
  say((await from('')) === 200, 'a program that sends no Origin (the handheld) is heard');
  say((await from('https://site.test')) === 200, 'a page of the site is heard');
  S.W.reset();
  say((await from('https://other.test')) === 403 && (await from('null')) === 403 && S.W.count.writes === 0, 'a page of another site is not');
  say((await from('http://localhost:8080')) === 403, 'nor one on somebody\'s own computer, when the server is not there too');
  say((await S.call('GET', 'updraft', { headers: { origin: 'https://other.test' } })).status === 200, 'every page may read the boards');
  const A = site(code, { env: { EMBER_ALLOWED_ORIGINS: 'https://friend.test' } });
  say((await A.post('updraft', { tag: 'ORI', score: 5 }, { headers: { origin: 'https://friend.test' }, ip: ip() })).status === 200, 'a site the settings name is heard');
}

// ---------------------------------------------------------------------------------------------------------------------
async function remove(code, say) {
  const K = { EMBER_SESSION_SECRET: 'boards-test-secret-key-at-least-32-chars!!', EMBER_OAUTH_GITHUB_CLIENT_ID: 'a', EMBER_OAUTH_GITHUB_CLIENT_SECRET: 'b', EMBER_ADMIN_SUBS: 'github:1', __OAUTH_EXCHANGE: async () => ({ sub: '1', handle: 'boss' }) };
  const S = site(code, { env: K });
  const signIn = async (on) => {
    const ask = (p, h) => code.route.onRequest({ request: request('GET', p, { headers: h }), env: on.env('fra') });
    const l = await ask('/api/v1/auth/login?provider=github');
    const c = await ask('/api/v1/auth/callback?code=x&state=' + new URL(l.headers.get('location')).searchParams.get('state'), { cookie: l.headers.getSetCookie()[0].split(';')[0] });
    const ck = c.headers.getSetCookie().map((x) => x.split(';')[0]).filter((x) => !x.endsWith('='));
    return { cookie: ck.join('; '), 'x-csrf-token': ck.find((x) => x.startsWith('ember_csrf=')).slice(11) };
  };
  const call = (method, p, h) => code.route.onRequest({ request: request(method, p, { headers: h }), env: S.env('fra') });
  const H = await signIn(S);
  const off = async (tag, q) => answer(await call('DELETE', '/api/v1/admin/leaderboards/lantern_cross/' + tag + (q || ''), H));

  S.W.seed('lb:lantern_cross:main', { slug: 'lantern_cross', board: 'main', higher_is_better: true, entries: [{ tag: 'CHEAT', score: 999, updated_at: '2026-12-20T00:00:00.000Z' }, { tag: 'OLDIE', score: 50, updated_at: '2026-12-20T00:00:00.000Z' }] });
  await S.post('lantern_cross', { tag: 'CHEAT', score: 5000 }, { ip: ip() });
  await S.post('lantern_cross', { tag: 'HONEST', score: 60 }, { ip: ip() });
  pass(200000);
  say((await S.tags('lantern_cross', 'main', { place: 'nyc' })).join() === 'CHEAT,HONEST,OLDIE', '(setup) three names on the board');
  const r = await off('cheat');
  say(r.status === 200 && r.json.removed === true && r.json.removed_count === 1 && r.json.boards.join() === 'main', 'an administrator takes a player off');
  say((await S.tags('lantern_cross')).join() === 'HONEST,OLDIE', 'he is gone at once where the administrator is');
  // a score in a place that still has the older copy, which writes that copy back
  const p = await S.post('lantern_cross', { tag: 'THIRD', score: 70 }, { place: 'nyc', ip: ip() });
  say(p.status === 200, 'a score comes in another place meanwhile');
  pass(200000);
  for (const place of ['fra', 'nyc']) say((await S.tags('lantern_cross', 'main', { place, fresh: true })).join() === 'THIRD,HONEST,OLDIE', place + ': he does not come back, and the others are there');
  say((await S.post('lantern_cross', { tag: 'CHEAT', score: 20 }, { ip: ip() })).json.best_score === 20, 'a later score of that name starts again');
  // five seconds after the removal the real player of that name sends a lower score, where the old one is still listed; then somebody else sends one
  await S.post('lantern_cross', { tag: 'BOB', score: 2000000 }, { ip: ip(), place: 'nyc' });
  pass(20 * 60000);
  await S.get('lantern_cross', 'main', { place: 'syd' });
  await off('bob');
  pass(5000);
  const bob = await S.post('lantern_cross', { tag: 'BOB', score: 400 }, { ip: ip(), place: 'nyc' });
  pass(2000);
  await S.post('lantern_cross', { tag: 'EVE', score: 300 }, { ip: ip(), place: 'syd' });
  pass(600000);
  say(bob.status === 200 && (await S.get('lantern_cross', 'main', { place: 'fra', fresh: true })).some((e) => e.tag === 'BOB' && e.score === 400), 'a later score of a name that was taken off stays');
  say((await off('nobody')).json.removed === false, 'a name that is not there is not removed');
  // fifty invented names above everybody: when one goes, who stood below moves up
  const T = site(code, { env: Object.assign({}, K, { EMBER_LB_DAY_IP_MAX: '0', EMBER_LB_RATE_IP_MAX: '0' }) });
  for (let i = 0; i < 50; i++) await T.post('lantern_cross', { tag: name(i), score: 2000000 - i }, { ip: ip() });
  const low = await T.post('lantern_cross', { tag: 'HONEST', score: 1234 }, { ip: ip() });
  pass(200000);
  say(low.status === 200 && low.json.rank === 0 && !(await T.tags('lantern_cross')).includes('HONEST'), 'a score below the fiftieth place is not on the board');
  await code.route.onRequest({ request: request('DELETE', '/api/v1/admin/leaderboards/lantern_cross/' + name(3), { headers: await signIn(T) }), env: T.env('fra') });
  pass(200000);
  const up = await T.get('lantern_cross', 'main', { fresh: true });
  say(up.length === 50 && up[49].tag === 'HONEST' && up[49].score === 1234, 'and moves up when somebody above is taken off');
  const B = site(code, { env: Object.assign({}, K) });
  say((await B.get('lantern_cross')).length === 0, '(another site is not touched)');
}

// ---------------------------------------------------------------------------------------------------------------------
// a game that names its boards itself (board_words.js), as its entry is kept
const OWNS = { slug: 'owns', kind: 'game', version_code: 9, boards: [{ board: 'main', kind: 'time', label: 'TIME', from: 5 }, { board: 'lap', kind: 'fewest', label: 'SHOTS' }, { board: 'wild', kind: 'points', label: 'POINTS', to: 5000 }], boards_turned: { main: 4, sheep: 3 } };
async function broken(code, say) {
  const rec = oldBoard('star_hopper', 'main', 10, 1);
  let lost = 0;
  let lied = 0;
  let steps = 0;
  for (const mode of ['from', 'one', 'after']) {      // everything from the n-th call on fails; only that one does; it is done and then the program ends
    for (let n = 1; n < 60; n++) {
      const S = site(code);
      S.W.seed('lb:star_hopper:main', rec);
      await S.post('star_hopper', { tag: 'EARLIER', score: 77 }, { ip: ip() });
      await S.post('star_hopper', { tag: 'ANNA', score: 88 }, { ip: ip() });
      pass(200000);
      let i = 0;
      let hit = false;
      S.W.before = async () => { i++; if (mode === 'one' ? i === n : (mode === 'from' ? i >= n : i > n)) { hit = true; throw new Error('the store is gone'); } };
      let status = 0;
      try { status = (await S.post('star_hopper', { tag: 'ANNA', score: 300 }, { ip: ip(), fresh: true })).status; } catch (e) { status = -1; }
      try { await S.get('star_hopper', 'main', { fresh: true }); } catch (e) { /* the store is gone */ }
      S.W.before = null;
      steps = Math.max(steps, i);
      pass(11 * 60000);
      const b = await S.get('star_hopper', 'main', { fresh: true });
      const anna = b.find((e) => e.tag === 'ANNA');
      if (!b.some((e) => e.tag === 'EARLIER') || !anna || anna.score < 88 || !rec.entries.every((e) => b.some((x) => x.tag === e.tag && x.score === e.score))) lost++;
      if (status === 200 && anna.score !== 300) lied++;
      if (!hit) break;
    }
  }
  say(steps >= 8, '(setup) a score and a look make ' + steps + ' calls to the store');
  say(lost === 0, 'the store stops at any of them: no score that was there is lost (' + lost + ')');
  say(lied === 0, 'and a score that was answered as taken is on the board (' + lied + ')');
  // the first score of a board: the board may have no record at all when the program ends
  let hidden = 0;
  let stops = 0;
  for (const [slug, board] of [['kiln_stack', 'main'], ['comm', 'main'], ['comm', 'speed'], ['dyn', 'level-7'], ['owns', 'main'], ['owns', 'wild']]) {
    for (let n = 1; n < 40; n++) {
      const S = site(code);
      for (const [g, text] of [['comm', 'fn f() { lb_board("speed"); }'], ['dyn', 'fn f() { lb_board(buf[..]); }']]) { S.W.seed('meta:' + g, { slug: g, kind: 'game', version_code: 1 }); S.W.seed('cart:' + g, text); }
      S.W.seed('meta:owns', OWNS);
      let i = 0;
      S.W.before = async () => { i++; if (i >= n) throw new Error('the store is gone'); };
      try { await S.post(slug, { tag: 'FIRST', score: 7, board }, { ip: ip() }); } catch (e) { /* it ended */ }
      S.W.before = null;
      stops++;
      if (S.W.keys('lbe:').length && !(await S.tags(slug, board, { place: 'nyc' })).includes('FIRST')) hidden++;
      if (i < n) break;
    }
  }
  say(hidden === 0 && stops > 30, 'the first score of a board, stopped at each call: what is stored is shown (' + hidden + ' of ' + stops + ' are not)');
  // lists that are used up: the boards go on with the view
  const S = site(code, { world: { noList: true } });
  for (let i = 0; i < 5; i++) await S.post('star_hopper', { tag: name(i), score: 10 + i }, { ip: ip() });
  say((await S.tags('star_hopper')).length === 5, 'without lists the board is shown from its view');
  const D = site(code, { world: { daily: 0 } });
  D.W.seed('lb:star_hopper:main', rec);
  say((await D.get('star_hopper')).length === 10, 'on a day when the store takes no more writes and lists the board is still shown');
  const no = await D.post('star_hopper', { tag: 'ANNA', score: 5000 }, { ip: ip() }).catch(() => ({ status: -1 }));
  say(no.status === 503, 'and a score is told that it could not be kept (' + no.status + ')');
}

// ---------------------------------------------------------------------------------------------------------------------
// An ordinary day: 60 players in three places, 150 finished runs that beat the player's best (or not), 600 looks at a board; the program
// starts anew in a place every few minutes, as it does on a small site.
async function day(code, say) {
  const S = site(code, { world: { daily: 1000 } });
  let r = 12345;
  const rnd = (n) => { r = (r * 1103515245 + 12345) & 0x7fffffff; return (r >> 8) % n; };
  let taken = 0;
  let sent = 0;
  const mine = new Map();
  for (let i = 0; i < 750; i++) {
    pass(86400000 / 760);
    const g = GAMES[rnd(GAMES.length)].slug;
    const b = Object.keys(TABLE.games[g])[0];
    const place = ['fra', 'nyc', 'syd'][rnd(3)];
    if (i % 5 === 0) {
      const who = rnd(60);
      const max = TABLE.games[g][b].max || 100000;
      const score = 1 + rnd(max);
      sent++;
      const x = await S.post(g, { tag: name(who), board: b, score }, { place, ip: '203.0.113.' + who, fresh: true });
      if (x.status === 200) { taken++; const k = g + ' ' + b + ' ' + name(who); mine.set(k, Math.max(mine.get(k) || 0, score)); }
    } else {
      await S.get(g, b, { place, fresh: rnd(2) === 0 });
    }
  }
  say(taken === sent, 'every score is taken (' + taken + ' of ' + sent + ')');
  say(S.W.count.writes <= 500 && S.W.count.lists <= 600, 'the day took ' + JSON.stringify(S.W.count) + ' of 100000 reads and 1000 each of the others');
  console.log('(info) an ordinary day, ' + sent + ' scores and ' + (750 - sent) + ' looks: ' + JSON.stringify(S.W.count));
  pass(200000);
  let missing = 0;
  for (const [k, score] of mine) { const [g, b, t] = k.split(' '); if (!(await S.get(g, b, { fresh: true })).some((e) => e.tag === t && e.score === score)) missing++; }
  say(missing === 0, 'and every best score of the day is on its board (' + missing + ' are not)');
}

// the local server gives the same answers
async function twin() {
  console.log('-- twin');
  const S = site(await loadFunctions(ROOT), { env: { EMBER_LB_RATE_IP_MAX: '0', EMBER_LB_RATE_TAG_MAX: '0', EMBER_ANON_WRITES_PER_DAY: '0', EMBER_LB_DAY_IP_MAX: '0' } });
  const store = LB.createLeaderboardStore({ rateLimitIpMax: 0, rateLimitTagMax: 0 });
  const text = '@entry fn boot() -> i64 { return lb_board("lap"); }';
  S.W.seed('meta:comm', { slug: 'comm', kind: 'game', version_code: 1 });
  S.W.seed('cart:comm', text);
  S.W.seed('meta:owns', OWNS);
  let r = 99;
  const rnd = (n) => { r = (r * 1103515245 + 12345) & 0x7fffffff; return (r >> 8) % n; };
  let differ = 0;
  let first = '';
  const took = {};
  for (let i = 0; i < 700; i++) {
    const slug = ['ember_pong', 'homefire', 'comm', 'updraft', 'owns', 'owns'][rnd(6)];
    const body = { tag: ['ANNA', 'bert', 'C-3', 'DORA_9', 'x', 'EMIL'][rnd(6)], board: ['main', 'sheep', 'lap', slug === 'owns' ? 'wild' : 'nope', ''][rnd(5)], score: [rnd(6000), rnd(400), -5, 5045, 5046, 1.5][rnd(6)] };
    if (rnd(4) === 0) body.higher_is_better = rnd(2) === 0;
    if (rnd(3)) body.version_code = rnd(9);
    const a = await S.post(slug, body, { ip: ip() });
    const b = store.submitScore('1.1.1.1', slug, body, slug === 'comm' ? text : null, slug === 'owns' ? OWNS : null);
    if (b.ok) took[slug] = (took[slug] || 0) + 1;
    pass(1000);
    const view = (x) => x && x.ok ? [x.ok, x.board, x.tag, x.rank, x.best_score, x.improved, x.entries.map((e) => [e.rank, e.tag, e.score])] : (x && x.error);
    const va = JSON.stringify([a.status, view(a.json)]);
    const vb = JSON.stringify([b.ok ? 200 : b.status, view(b.ok ? b.body : b)]);
    if (va !== vb) { differ++; if (!first) first = JSON.stringify(body) + ' ' + va + ' against ' + vb; }
  }
  check(differ === 0, 'twin: 700 scores get the same answers from both servers (' + differ + ' differ) ' + first);
  check(took.owns > 50 && took.comm > 20, 'twin: and enough of them were taken (' + JSON.stringify(took) + ')');
  pass(300000);
  for (const b of ['main', 'lap', 'wild']) {
    const x = (await S.get('owns', b)).map((e) => e.tag + e.score).join();
    const y = store.getEntries('owns', b, 50, OWNS).map((e) => e.tag + e.score).join();
    check(x === y && x, 'twin: both show the same list of a game\'s own board ' + b + ' (' + x + ' | ' + y + ')');
  }
}

async function facts(code, say) {
  const S = site(code), local = LB.createLeaderboardStore({}), bad = [], apart = [];
  const plain = (o) => JSON.stringify([o.best, o.show]), list = (o) => JSON.stringify(o.boards);
  for (const [slug, g] of Object.entries(TABLE.games)) for (const [b, r] of Object.entries(g)) {
    const a = (await S.call('GET', slug + '?board=' + b)).json;
    const l = await local.handleRequest({ method: 'GET' }, null, new URL('http://x/api/v1/leaderboards/' + slug + '?board=' + b), { sendJson: (res, status, o) => o, gameOf: () => ({ slug }) });
    const want = JSON.stringify(Object.entries(g).filter(([, x]) => !x.earlier).map(([n, x]) => (x.label ? { board: n, label: x.label } : { board: n })));
    if (plain(a) !== plain(r) || list(a) !== want) bad.push(slug + ' ' + b + ' ' + plain(a) + ' ' + list(a));
    if (plain(a) !== plain(l) || list(a) !== list(l)) apart.push(slug + ' ' + b);
  }
  say(bad.length === 0, 'the answer for every board says what the table says (' + (bad[0] || 'all') + ')');
  say(apart.length === 0, 'and the local server says the same (' + (apart[0] || 'all') + ')');
  S.W.seed('meta:trial', { slug: 'trial', kind: 'game', version_code: 1 });
  S.W.seed('cart:trial', '@entry fn boot() -> i64 { lb_board("lap"); return 1; }');
  const t = (await S.call('GET', 'trial?board=lap')).json;
  const none = (await S.call('GET', 'room_404?board=main')).json;
  say(!none || none.ok === false || (Array.isArray(none.boards) && none.boards.length === 0), 'a game of the site without a board names none');
  say(t.ok && t.best === undefined && t.show === undefined && t.boards === undefined, 'a cart that is not in the table: nothing is said, its numbers are shown as they are');
}

async function main() {
  table();
  await group('facts', facts, [
    ['an answer without them', [[LBF, 'R.boardFacts(slug, board, game.entry), { entries }', '{ entries }']]],
    ['the display forgotten', [[RULES, 'r && r.show ? { show: r.show } : {}, ', '']]],
    ['the boards forgotten', [[RULES, ', boards ? { boards } : {});', ');']]],
    ['a board of older copies in the list', [[RULES, "Object.keys(g).filter((b) => !g[b].earlier)", 'Object.keys(g)']]],
  ]);
  await group('together', together, [
    ['a score without a key of its own', [[KVS, "    await kv.put(entryKey(slug, board, higher, score, tag, now), '1');", '']]],
    ['a visitor who writes where the players write', [[KVS, "await writeView(kv, 'lbq:', slug,", "await writeView(kv, 'lbv:', slug,"], [KVS, 'const right = isRight(view, found, now) && found.limits === R.limitsOf(rule);', 'const right = !!view && now - view.at > SETTLE_MS;']]],
    ['a view that is always believed', [[KVS, "const right = isRight(view, found, now) && found.limits === R.limitsOf(rule);", 'const right = !!(view || found);']]],
  ]);
  await group('best', best, [
    ['the last score of a name taken for its best', [[RULES, '      if (!cur || isBetter(e.score, cur.score, higherIsBetter) ||', '      if (true ||']]],
  ]);
  await group('old', old, [
    ['the old record left out', [[KVS, 'lists: [base, view, found].map(', 'lists: [view, found].map(']]],
  ]);
  await group('limits', limits, [
    ['a limiter that waits between looking and counting', [[LBF, '    const limited = takeRate(kv, env, sender, slug, sub.tag);', "    const seen = S.memoryOf(kv).rates.count('lb:ip:' + sender, 60000); await kv.get('x'); const limited = seen >= 30 ? 'rate limit exceeded (ip)' : ''; S.memoryOf(kv).rates.take('lb:ip:' + sender, 1e9, 60000);"]]],
    ['no limit of a day', [[KVS, '  const full = (d) => d.others + d.mine + writes > max * (share || 1);', '  const full = () => false;']]],
    ['copies that do not tell one another', [[KVS, '  if (all) for (const rec of all.values()) heard(d, rec, m.id);\n', ''], [KVS, '    heard(d, await getJson(kv, key), m.id);\n', '']]],
    ['a list for every look', [[KVS, "const right = isRight(view, found, now) && found.limits === R.limitsOf(rule);", 'const right = false;']]],
    ['each network of a home for itself', [[LBF, "R.homeOf(request.headers.get('cf-connecting-ip'))", 'sender']]],
    ['copies that end and told nobody', [[KVS, '  if (untold < DAY_TELL && !drawn) return;', '  if (untold < DAY_TELL) return;']]],
  ]);
  await group('places', places, [
    ['all copies in one record', [[KVS, 'const DAY_RECORDS = 16;', 'const DAY_RECORDS = 1;']]],
    ['each copy in the same record all day', [[KVS, '  const at = free.length ? free[Math.floor(Math.random() * free.length)] : d.wrote.indexOf(Math.min(...d.wrote));', '  const at = 3;']]],
    ['a telling that says its own number only', [[KVS, 'Object.assign({}, d.known, { [m.id]: d.told })', '{ [m.id]: d.told }']]],
    ['the record of earlier versions left out', [[KVS, "'day:' + name + (i ? ':' + i : '')", "'day:' + name + ':' + i"]]],
    ['a busy copy that tells without a pause', [[KVS, '  if (free.length <= DAY_RECORDS / 2 && untold < 4 * DAY_TELL) return;', '']]],
    ['a copy that goes on before it has heard', [[KVS, '  if (!first) d.readAt = Date.now();', '  d.readAt = Date.now();']]],
    ['one call for each record', [[KVS, 'all = await getMany(kv, Array.from({ length: DAY_RECORDS }, (_, i) => dayKey(name, i)));', 'all = new Map(); for (let i = 0; i < DAY_RECORDS; i++) all.set(i, await getJson(kv, dayKey(name, i)));']]],
  ]);
  await group('open', open, [
    ['any board taken', [[KVS, "  if (!open.ok) return { status: 400, error: 'this game has no such board' };", '']]],
    ['names without an end to a sender\'s day', [[KVS, "  if (open.names && m.rates.count('lb:names:' + home, DAY, now) >= R.BOARDS_OF_A_SENDER)", '  if (false)']]],
    ['a few names for a cart', [[RULES, 'const MAX_BOARDS_MADE = 2000;', 'const MAX_BOARDS_MADE = 16;']]],
    ['any page heard', [[LBF, '    if (!R.originMayPost(', '    if (false && !R.originMayPost(']]],
  ]);
  await group('remove', remove, [
    ['what was taken off counts when old scores are swept', [[KVS, 'after.filter((e) => e.at > goneAt)', 'after']]],
    ['the time of a removal forgotten', [[RULES, '      if (removed && has(removed, e.tag) && !(Date.parse(e.updated_at) > removed[e.tag])) continue;', '']]],
  ]);
  await group('break', broken, [
    ['the score first on a board without a record', [[KVS, '  if (!recs.base && !recs.view && !recs.found) {', '  if (false) {']]],
    ['a score that could not be stored and is called stored', [[KVS, "  try {\n    await kv.put(entryKey(slug, board, higher, score, tag, now), '1');\n  } catch (e) {\n    return { status: 503, error: 'the score could not be stored; try again later' };\n  }", "  try {\n    await kv.put(entryKey(slug, board, higher, score, tag, now), '1');\n  } catch (e) { /* said to be stored all the same */ }"]]],
  ]);
  await group('day', day, [
    ['a list for every look', [[KVS, "const right = isRight(view, found, now) && found.limits === R.limitsOf(rule);", 'const right = false;']]],
  ]);
  if (!process.env.MARKET_CODE) await twin();
  console.log(checks + ' checks, ' + failures + ' failed');
  console.log('market_boards_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
}
main().catch((e) => { console.error('FAIL exception: ' + (e && e.stack ? e.stack : String(e))); process.exit(1); });
