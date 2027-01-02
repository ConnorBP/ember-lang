'use strict';
// The boards a page lets a player choose from (tools/market/board_table.cjs, `label`) are the boards of the game, in its order and under its own names: every game
// with more than one board is asked for each of them (the board it makes active) and draws its own name for it. A longer name in the table is allowed where
// the game has no room in its list (NAMES below); which words stand in the game's text at all is looked at by market_boards_test.
const path = require('path');
const { loadFont, readLine } = require('./best_stays.cjs');
const NAMES = {   // board -> the word in the game's list, where the page has the whole name
  wildfire_karts: { track3: 'FROSTBELL' },
  glasskey_hall: { main: 'SONG 1', song2: 'SONG 2', song3: 'SONG 3', song4: 'SONG 4' },
};
const SHARED = ['lb_cart_board(N); lb_fetch("");', 'lb_cart_board_label(N);'];
const OWN = { romis_castle: ['g_lb_board = N; lb_ui_fetch();', 'lb_ui_draw_board_name();'] };   // it has an overlay of its own

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const R = require(path.join(root, 'tools/market/rules.cjs')), font = loadFont(root);
  const games = Object.keys(R.BOARD_TABLE.games).filter((g) => R.boardList(g).length > 1);
  // what the game says of its i-th board: { board, name }
  function ask(src, slug, i) {
    const [pick, draw] = (OWN[slug] || SHARED).map((t) => t.replace('N', String(i)));
    const extra = 'fn sbx_name() -> i64 { ' + pick + ' camera(0, 0); textscale(1); palreset(); cls(0); color(7); cursor(10, 20); ' + draw + ' return 0; }';
    const c = H.loadCart(M, { src, online: true, seed: 3, slug, withLb: false, fields: { n: 'sbx_name()' }, extra });
    c.tick(0);
    return { board: c.takeRequest().board, name: readLine(c.fb(), font, 8, 20, 0) };
  }
  function boards(src, slug, list) { return list.map((_, i) => ask(src, slug, i)); }
  function problems(src, slug, list) {
    return boards(src, slug, list).map((b, i) => (b.board !== list[i].board ? 'board ' + (i + 1) + ' is ' + b.board + ', the table has ' + list[i].board :
      (b.name !== ((NAMES[slug] || {})[b.board] || list[i].label) ? b.board + ' is called ' + b.name + ' in the game, ' + list[i].label + ' in the table' : ''))).filter(Boolean);
  }
  check(games.length >= 6, games.length + ' games have more than one board (' + games.join(', ') + ')');
  for (const slug of games) {
    const src = H.readCart(root, slug), list = R.boardList(slug), bad = problems(src, slug, list);
    check(bad.length === 0, slug + ': ' + list.map((b) => b.label).join(', ') + (bad.length ? ' [' + bad.join('; ') + ']' : ''));
    const n = /^const LB_BOARDS: i64 = (\d+);/m.exec(src);
    if (n) check(+n[1] === list.length, slug + ': the game goes round ' + n[1] + ' boards, the table lists ' + list.length);
    // controls: the same list with two boards changed about, and with one name changed
    const turned = [list[1], list[0]].concat(list.slice(2)), other = list.map((b, i) => (i === 1 ? { board: b.board, label: 'SOMETHING' } : b));
    check(problems(src, slug, turned).length > 0, 'control: ' + slug + ' in another order is noticed');
    if (!NAMES[slug] || !NAMES[slug][list[1].board]) check(problems(src, slug, other).length === 1, 'control: ' + slug + ' with another name is noticed');
  }
};
