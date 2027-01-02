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
const { World, pass, morning, copyWith, loadFunctions, request, answer, shipped } = require('./market_kv_model.cjs');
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
    ['', '', 'an empty text'], ['// @boardgame a b\n// the @board stands here\nlet x = "// @board";\nlet y = 1; // @board main\n/* @board */ / @board\n', '', 'words that are no such line'],
    ['// @board a time "A"\r\r\n// @board b time "B"\r\r\n', 'a:time:A b:time:B', 'line ends that a careless program has doubled'],
    ['\n'.repeat(31) + '// @board a time "A"', 'a:time:A', 'the last line that is read, the 32nd'],
  ];
  const bad = [
    ['// @board: main time "A"', 'no 1'], ['// @board main points from 3', 'no 1'], ['// @board a b to 9', 'no 1'], ['// @board\u0010 main time "A"', 'no 1'], ['// @board a time \u201cA\u201d', 'no 1'], ['// @board Main time "A"', 'no 1'], ['// @board ' + 'a'.repeat(17) + ' time "A"', 'no 1'], ['// @board a/b time "A"', 'no 1'],
    ['// @board a "A"', 'no 1'], ['// @board a TIME "A"', 'no 1'], ['// @board a constructor "A"', 'no 1'], ['// @board a time', 'no 1'], ['// @board a time A', 'no 1'], ['// @board a time ""', 'no 1'],
    ['// @board a time "   "', 'no 1'], ['// @board a time "' + 'x'.repeat(17) + '"', 'no 1'], ['// @board a time "caf\u00e9"', 'no 1'], ['// @board a time "A\u0007"', 'no 1'], ['// @board a time "A" 900', 'no 1'],
    ['// @board a time "A" to 9 from 3', 'no 1'], ['// @board a time "A" from 1.5', 'no 1'], ['// @board a time "A" from 0', 'no 1'], ['// @board a time "A" to 0', 'no 1'], ['// @board a points "A" from 9 to 3', 'no 1'],
    ['// @board a points "A" to 2000000001', 'no 1'], ['// @board a points "A" from -2000000001', 'no 1'], ['\n// @board a time "A"\n// @board a points "B"', 'no 3'], ['// @board a time "Lap"\n// @board b time "LAP"', 'no 2'],
    ['\n'.repeat(32) + '// @board a time "A"', 'no 33'], ['// @board a time "A"\n' + '\n'.repeat(60) + '  // @board b time "B"', 'no 62'],
    // what looks like such a line and is none is never passed over
    ['// @Board main time "A"', 'no 1'], ['//@BOARD main time "A"', 'no 1'], ['// @boards main time "A"', 'no 1'], ['/// @board main time "A"', 'no 1'], ['\n\n//// @board main time "A"', 'no 3'], ['\u00a0// @board main time "A"', 'no 1'],
    ['// a\u2028// @board main time "A"', 'no 1'], ['// @board main time "A"\u2028', 'no 1'], ['// @board a time "A"\u2029// @board b time "B"', 'no 1'], ['// a\r// @board main time "A"\r// b', 'no 1'], ['\n'.repeat(40) + '// @board main time A', 'no 41'],
    ['// @board main points "A"' + ' '.repeat(170) + 'to 90000', 'no 1'],
    [Array.from({ length: 13 }, (_, i) => '// @board b' + i + ' time "B ' + i + '"').join('\n'), 'no 13'],
  ];
  for (const [text, want, what] of good) eq(text, want, what);
  // a comment that only begins with the word stops nobody: it is a hint, and the boards beside it are read
  for (const [text, want, line] of [['// @board', '', 1], ['// @board main', '', 1], ['// a chess game\n' + '\n'.repeat(59) + '// @board is rebuilt here', '', 61], ['// @board is drawn from the left to the right', '', 1], ['// @Board: 8 x 8', '', 1],
    ['// @board main tim A', '', 1], ['// @boards are nice\n// @board a time "A"\n/// @board again', 'a:time:A', 1], ['// @board a time "A"\n// @board b is missing', 'a:time:A', 2]]) {
    eq(text, want, 'goes on: ' + J(text.trim().slice(0, 60)));
    say(new RegExp('^line ' + line + ' begins with @board ').test(W.boardsOf(text).hint), 'with a hint that names its line (' + W.boardsOf(text).hint.slice(0, 60) + ')');
  }
  say(W.boardsOf('// @board a time "A"').hint === '' && W.boardsOf('let a = 1;').hint === '', 'and no hint where there is nothing to say');
  for (const [text, want] of bad) eq(text, want, 'refused: ' + J(text.trim().slice(0, 60)));
  for (const [text] of bad) { const e = W.boardsOf(text).error; say(/^[\x20-\x7e]{20,240}$/.test(e), 'and why is one plain sentence: ' + J(e)); }
  eq(Array.from({ length: 12 }, (_, i) => '// @board b' + i + ' time "B ' + i + '"').join('\n'), Array.from({ length: 12 }, (_, i) => 'b' + i + ':time:B ' + i).join(' '), 'twelve boards');
  const r = (kind, more) => W.ruleFor(W.boardsOf('// @board a ' + kind + ' "A"' + (more || '')).boards, 'a');
  say(r('time').best === 'low' && r('time').min === 1 && J(r('time').show) === J({ as: 'time', per_second: 60 }), 'a time: the lowest first, 1 or more, shown as a time');
  say(r('fewest').best === 'low' && !r('fewest').show && r('points').best === 'high' && r('points').max === null && r('points', ' from 3 to 7').min === 3 && r('points', ' from 3 to 7').max === 7, 'the other two kinds, and the limits');
  say(W.ruleFor(W.boardsOf('// @board a time "A"').boards, 'b') === null, 'a board that is not named has no rule');
}

// ---- texts that were made to be slow --------------------------------------------------------------------------------------
// A text may come from a stranger, in a link or as a game. Every one of these is as long as a game may be, and reading it takes no more time than it has letters. Measured is the
// time of the processor, the best of five, so that a busy machine changes nothing; and a slow machine changes nothing either: what takes longer than 50 ms is measured against an
// eighth of itself. Eight times the letters are eight times the work; a reader that goes back over the text needs sixty-four times as much.
const MB = 1048576;
const slowTexts = (N, much = (s) => s.repeat(Math.ceil(N / s.length)).slice(0, N)) => [
  ['carriage returns behind the word', '// @board' + '\r'.repeat(N) + 'x'], ['carriage returns behind a good line', '// @board main time "A"' + '\r'.repeat(N)], ['carriage returns and the line again', much('// @board a time "A"\r')],
  ['blanks before it', ' '.repeat(N) + '// @board main time "A"'], ['blanks in it', '// @board a time' + ' '.repeat(N) + '"A"'], ['strokes', '/'.repeat(N) + '@board'], ['the word alone', much('@board')],
  ['a hundred thousand comments', much('// @board\n')], ['comments of one line for some programs', much('//@board\u2028')], ['quotes', '// @board a time ' + '"'.repeat(N)], ['a long name', '// @board ' + 'a'.repeat(N) + ' time "A"'],
  ['blanks between the words', much('//  @board' + ' '.repeat(190) + '\n')], ['lines and nothing else', '\n'.repeat(N - 30) + '// @board main time "A"'],
];
function timeOf(read, text) {
  let best = Infinity;
  for (let i = 0; i < 5; i++) { const a = process.cpuUsage(); read(text); const b = process.cpuUsage(a); best = Math.min(best, (b.user + b.system) / 1000); if (best > 2000) break; }
  return best;
}
function quick(read, name, say) {
  const small = slowTexts(MB / 8);
  slowTexts(MB).forEach(([what, text], i) => {
    const part = timeOf(read, small[i][1]);
    const whole = part > 1000 ? Infinity : timeOf(read, text);       // (an eighth that takes a second: the whole is not worth waiting for)
    say(whole < 50 || whole < 20 * part, name + ': ' + what + ', ' + text.length + ' letters in ' + whole.toFixed(1) + ' ms, an eighth of them in ' + part.toFixed(1) + ' ms');
  });
}
// the one reader as the page has it (a script), as the agent kit loads it (a module) and as both servers use it
function readers(root) {
  const win = {};
  require('vm').runInNewContext(fs.readFileSync(path.join(root, WORDS), 'utf8'), { window: win });
  return [['the page', win.EP.BoardWords.boardsOf], ['the kit', require(path.join(root, WORDS)).boardsOf], ['both servers', (t) => require(path.join(root, RULES)).checkBoards('some_game', t)]];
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

// what is played is sent with its number and the SHA-256 of its text, as the page and the handheld do it
const hash = (text) => require('crypto').createHash('sha256').update(text).digest('hex');
const TIMES = '// @board main time "TIME"\n', POINTS = '// @board main points "POINTS"\n';
function tools(S, anna) {
  const T = {
    put: async (slug, vc, head) => { const r = await S.call('POST', '/api/v1/carts', { as: anna, body: { slug, title: 'Trial ' + slug, version: '1.0.0', version_code: vc, source: HEAD + head + SRC } }); pass(300000); return r.status; },
    off: async (slug) => { const r = await S.call('DELETE', '/api/v1/my-carts/' + slug, { as: anna }); pass(300000); return r.status; },
    send: async (slug, tag, score, vc, head, more) => { pass(20000); const r = await S.call('POST', '/api/v1/leaderboards/' + slug, { body: Object.assign({ tag, board: 'main', score }, vc ? { version_code: vc } : {}, head === undefined ? {} : { cart_sha256: hash(HEAD + head + SRC) }, more || {}) }); return r.status === 200 ? 'yes' : r.status + ' ' + r.json.error.slice(0, 32); },
    on: async (slug, wait) => { pass(wait || 300000); return ((await S.call('GET', '/api/v1/leaderboards/' + slug + '?board=main')).json.entries || []).map((e) => e.tag + e.score).join(' '); },
  };
  return T;
}
const OLD_KIND = '400 this board counts something else';

// A game that is taken off and comes back begins at version_code 10000 once more: that is what the publish page gives it.
async function again(S, say) {
  const X = tools(S, await S.login('anna')), is = (got, want, what) => say(J(got) === J(want), what + (J(got) === J(want) ? '' : ': ' + J(got) + ', not ' + J(want)));
  await X.put('one', 10000, POINTS); await X.put('one', 20000, TIMES);
  is([await X.send('one', 'ANNA', 5400, 20000, TIMES), await X.off('one'), await X.put('one', 10000, TIMES)], ['yes', 200, 201], '(setup) points, then times, taken off and published again with the number it began with');
  is([await X.send('one', 'BERT', 5000, 10000, TIMES), await X.send('one', 'CARA', 5200, 10000), await X.on('one')], ['yes', 'yes', 'BERT5000 CARA5200 ANNA5400'], 'who plays the game as it is in the Market now is heard, whatever its number is');
  is([await X.send('one', 'OLLI', 12, 10000, POINTS), await X.on('one')], [OLD_KIND, 'BERT5000 CARA5200 ANNA5400'], 'the first text of the same number is another game: its points are no times');
  is([await X.put('one', 20000, TIMES + '// more\n'), await X.send('one', 'DORA', 4900, 20000, TIMES + '// more\n'), await X.send('one', 'OLLI', 12, 10000, POINTS)], [200, 'yes', OLD_KIND], 'and so it goes on after the next update');
  for (const [slug, head, what] of [['two', POINTS, 'named points'], ['three', '', 'not named']]) {
    await X.put(slug, 10000, head); await X.send(slug, 'OLLI', 12, 10000, head); await X.off(slug); await X.put(slug, 10000, TIMES);
    is([await X.send(slug, 'OLLI', 12, 10000, head), await X.send(slug, 'ANNA', 5400, 10000, TIMES), await X.on(slug)], [OLD_KIND, 'yes', 'ANNA5400'], 'a game whose board was ' + what + ' comes back with times under the same number: the old text is not heard');
  }
  await X.put('five', 10000, POINTS); await X.put('five', 20000, POINTS + '// more\n'); await X.off('five'); await X.put('five', 10000, TIMES);
  is([await X.send('five', 'OLLI', 12, 20000, POINTS + '// more\n'), await X.send('five', 'ANNA', 5400, 10000, TIMES), await X.on('five')], [OLD_KIND, 'yes', 'ANNA5400'], 'a text of before whose number is higher than the one of now is not heard either');
  // the highest number a name ever had counts, not the one of the last life
  await X.put('six', 30000, POINTS); await X.off('six'); await X.put('six', 10000, POINTS); await X.off('six'); await X.put('six', 10000, TIMES);
  is([await X.send('six', 'OLLI', 12, 30000, POINTS), await X.send('six', 'ANNA', 5400, 10000, TIMES), await X.on('six')], [OLD_KIND, 'yes', 'ANNA5400'], 'taken off twice: the text of the first life is not heard');
  for (const [vc, head] of [[10000, POINTS], [10005, POINTS]]) await X.put('seven', vc, head);
  await X.off('seven'); await X.put('seven', 10000, POINTS); await X.put('seven', 10001, TIMES);
  is([await X.send('seven', 'OLLI', 12, 10003, POINTS), await X.send('seven', 'ANNA', 5400, 10001, TIMES), await X.on('seven')], [OLD_KIND, 'yes', 'ANNA5400'], 'a number between the two lives is not heard');
  const all = ((await S.call('GET', '/api/v1/index.json')).json || {}).carts || [], one = ((await S.call('GET', '/api/v1/carts/seven')).json || {}).cart || {};
  say(all.length > 0 && !all.concat([one]).some((c) => c.version_top !== undefined || c.boards_turned !== undefined), 'what is remembered of earlier lives is told to nobody');
  // the handheld, with a file that was copied there by hand: it says the number of the Market and the hash of its own text
  await X.put('four', 10000, POINTS); await X.put('four', 20000, TIMES);
  is([await X.send('four', 'OLLI', 12, 20000, POINTS), await X.send('four', 'OLLI', 12), await X.send('four', 'ANNA', 5400, 20000, TIMES)], [OLD_KIND, OLD_KIND, 'yes'], 'an older text that is sent with the number of now is told by its hash');
}

// An author who writes 1000 for 100 and puts it right: nobody's score may be gone.
async function mistake(S, say) {
  const X = tools(S, await S.login('anna')), head = (n) => '// @board main time "BEST"' + n + '\n', is = (got, want, what) => say(got === want, what + (got === want ? '' : ': ' + got + ', not ' + want));
  await X.put('lap', 1, head(''));
  for (const [t, v] of [['ANNA', 500], ['BERT', 700], ['CARA', 1200]]) await X.send('lap', t, v, 1);
  is(await X.on('lap'), 'ANNA500 BERT700 CARA1200', '(setup) three times');
  await X.put('lap', 2, head(' from 1000'));
  is(await X.on('lap'), 'CARA1200', 'limits that are too narrow take two of them off what is shown');
  await X.send('lap', 'DORA', 1100, 2); await X.send('lap', 'ANNA', 1300, 2);
  is(await X.on('lap'), 'DORA1100 CARA1200 ANNA1300', 'and the board goes on');
  is(await X.on('lap', 3600000), 'DORA1100 CARA1200 ANNA1300', '(an hour later, when the list is kept as it was found)');
  await X.put('lap', 3, head(' from 100'));
  is(await X.on('lap', 1000), 'ANNA500 BERT700 DORA1100 CARA1200', 'put right, all of them are back at once, each name with its best');
  await X.put('lap', 4, head('')); is(await X.on('lap', 1000), 'ANNA500 BERT700 DORA1100 CARA1200', 'also without any limit');
  // a stranger who was first on a board without a name, and said that less is better
  await X.put('open', 1, '');
  await X.send('open', 'EVE', 1, 1, undefined, { higher_is_better: false }); await X.send('open', 'ANNA', 50, 1); await X.send('open', 'BERT', 70, 1);
  await X.put('open', 2, POINTS);
  is(await X.on('open'), 'BERT70 ANNA50 EVE1', 'a stranger who was first and said that less is better: named as points the board is the right way round, and nobody is missing');
  await X.send('open', 'CARA', 60, 2); is(await X.on('open'), 'BERT70 CARA60 ANNA50 EVE1', 'and stays so');
}

// What it costs to look, and a flood. Only the store of the Pages Functions has these questions.
async function cost(S, say) {
  const X = tools(S, await S.login('anna')), twelve = Array.from({ length: 12 }, (_, i) => '// @board b' + i + ' ' + ['points', 'time', 'fewest'][i % 3] + ' "B ' + i + '"').join('\n') + '\n';
  const K = require(path.join(ROOT, KVS)), look = (slug, b) => S.call('GET', '/api/v1/leaderboards/' + slug + '?board=' + b);
  await X.put('twelve', 1, twelve); morning(); pass(3600000);
  S.W.reset();
  for (let i = 0; i < 120; i++) { for (let b = 0; b < 12; b++) await look('twelve', 'b' + b); pass(60000); }
  say(S.W.count.lists === 0 && S.W.count.writes === 0, 'two hours of looking at twelve boards nobody has played: ' + J(S.W.count));
  pass(20000); const r = await S.call('POST', '/api/v1/leaderboards/twelve', { body: { tag: 'ANNA', board: 'b1', score: 777, version_code: 1 } }); pass(300000);
  say(r.status === 200 && ((await look('twelve', 'b1')).json.entries[0] || {}).score === 777, 'and the first score of one of them is there');
  await X.put('flood', 1, ''); const at = Date.now() - 3600000;
  for (let i = 0; i < 2300; i++) S.W.seed(K.entryKey('flood', 'main', true, 2000000000 - i, 'E' + String(i).padStart(5, '0'), at), '1');
  for (let i = 0; i < 5; i++) S.W.seed(K.entryKey('flood', 'main', true, 5000 + i, 'OK' + i + 'X', at), '1');
  S.W.seed('lbv:flood:main', { slug: 'flood', board: 'main', higher_is_better: true, entries: [], at });
  await X.put('flood', 2, '// @board main points "POINTS" to 9000\n');
  const on = await X.on('flood');
  say(on === 'OK4X5004 OK3X5003 OK2X5002 OK1X5001 OK0X5000', 'behind 2,300 impossible scores the five real ones are found (' + on.slice(0, 80) + ')');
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
  S.W = W;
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
    ['two boards of one name', 'if (boards[b].board === row.board)', 'if (false)'],
    ['two boards that read the same', 'if (boards[b].label.toUpperCase() === row.label.toUpperCase())', 'if (false)'],
    ['boards without end', 'if (boards.length === MAX_BOARDS)', 'if (false)'],
    ['a line too far down passed over in silence', 'if (line > HEAD_LINES) return', 'if (line > HEAD_LINES) continue; if (false) return'],
    ['a line less', 'if (line > HEAD_LINES)', 'if (line >= HEAD_LINES)'],
    ['capitals passed over', 'var mark = /@board/gi', 'var mark = /@board/g'],
    ['three strokes passed over', 'if (strokes < 2 ||', 'if (strokes !== 2 ||'],
    ['a line behind a sign that ends one for some programs', '!ENDS.test(text.charAt(k - 1))', "text.charAt(k - 1) !== '\\n'"],
    ['a line cut off in silence', 'if (end - start > LINE_CHARS) return', 'if (end - start > LINE_CHARS) end = start + LINE_CHARS; if (false) return'],
    ['every comment with the word refused', 'if (!isMeant(text.slice(after, to))) {', 'if (false) {'],
    ['a hint that is not given', 'if (!hint) hint =', 'if (false) hint ='],
    ['what follows the quotes passed over', "if (!m) return 'behind the quotes", "if (!m) m = []; if (false) return 'behind the quotes"],
    ['limits the wrong way round', '(r.max < r.min || ', '('],
  ]) {
    const bad = [];
    try { reading(require(path.join(copyWith(ROOT, [WORDS], [[WORDS, from, to]]), WORDS)), (ok, w) => { if (!ok) bad.push(w); }); } catch (e) { bad.push('stopped: ' + e); }
    noticed(what, bad);
  }

  console.log('-- texts made to be slow');
  for (const [name, read] of readers(ROOT)) quick(read, name, check);
  {
    const bad = [], from = "while (end > start && text.charAt(end - 1) === '\\r') end--;";
    const root = copyWith(ROOT, [WORDS], [[WORDS, from, "end = start + text.slice(start, end).replace(/\\r+$/, '').length;"]]), W = require(path.join(root, WORDS));
    const t = '// @board a time "A"' + '\r'.repeat(40000) + 'x', a = process.cpuUsage(); W.boardsOf(t); const b = process.cpuUsage(a);      // (a part of it: the whole would take an hour)
    if ((b.user + b.system) / 1000 > 50) bad.push('40,000 letters in ' + ((b.user + b.system) / 1000).toFixed(0) + ' ms');
    noticed('an expression that goes back over the text', bad);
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
    for (const story of [again, mistake].concat(name === 'pages' ? [cost] : [])) await told(story, make, null, false, (ok, what) => check(ok, name + ', ' + story.name + ': ' + what));
  }
  const on = (p, l) => ({ pages: p, local: l });
  const both = (...patch) => on([patch], [patch]);
  const WAY = [RULES, 'rec.entries.filter((e) => !!e && counts(rule, e.score))', "rec.entries.filter((e) => !!e && (!rule || !rule.own || (rec.higher_is_better !== false) === (rule.best !== 'low')) && counts(rule, e.score))"];
  for (const [what, patches, story] of [
    ['one list for all a board ever counted', both(RULES, "((rule && rule.own && SHELVES[rule.kind]) || '')", "''")],
    ['older versions heard', both(RULES, 'if (since && (other || !(now || vc >= since)))', 'if (false)')],
    ['a version that is not named heard', both(RULES, 'if (since && (other || !(now || vc >= since)))', 'if (since && vc < since)')],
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
    ['names nobody looks at', both(RULES, 'entry.boards.map((b) => String(b.label))', '[]'), reviewed],
    ['numbers compared and nothing else', both(RULES, 'if (since && (other || !(now || vc >= since)))', 'if (since && !(vc >= since))'), again],
    ['the hash of the text not looked at', both(RULES, 'if (since && (other || !(now || vc >= since)))', 'if (since && !(now || vc >= since))'), again],
    ['the number a game had forgotten', both(RULES, 'Math.max(entry.version_code, topOf(before) + 1)', 'entry.version_code'), again],
    ['only the number of the last life', both(RULES, 'return Math.max((e && e.version_top) || 0, (e && e.version_code) || 0);', 'return (e && e.version_code) || 0;'), again],
    ['what does not count thrown away', on(null, [[LLB, 'own ? up.entries.concat(R.restOf(rule, rec).slice(0, 4 * R.MAX_ENTRIES)) : up.entries', 'up.entries']]), mistake],
    ['a list believed that was seen under other limits', on([[KVS, ' && found.limits === R.limitsOf(rule)', '']], null), mistake],
    ['the way round of the first score asked', on([WAY, [KVS, 'filter((e) => e && R.counts(rule, e.score))', "filter((e) => e && (!rule || !rule.own || e.higher === (rule.best !== 'low')) && R.counts(rule, e.score))"]], [WAY]), mistake],
    ['a board nobody has played listed', on([[KVS, '((rule && !rule.own) || any)', '(rule || any)']], null), cost],
    ['one page of keys', on([[KVS, 'limited ? 5000 : 1000', '1000']], null), cost],
  ]) {
    for (const [name, make] of SERVERS) {
      if (!patches[name]) continue;
      const bad = [];
      await told(story || life, make, patches[name], story === reviewed, (ok, w) => { if (!ok) bad.push(w); });
      noticed(name + ', ' + what, bad);
    }
  }
  console.log(checks + ' checks, ' + failures + ' failed');
  console.log('market_board_words_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
}
main().catch((e) => { console.error('FAIL exception: ' + (e && e.stack ? e.stack : String(e))); process.exit(1); });
