#!/usr/bin/env node
// console/shared/scoreboard_own.cjs - the scoreboard overlay of a game that draws its own values, made from overlay v3 (scoreboard_v3.ember).
//   node console/shared/scoreboard_own.cjs           writes console/carts/<game>/scoreboard.ember for every game of GAMES
//   node console/shared/scoreboard_own.cjs --check   exit 1 when a copy is not what the rule gives
// What differs from v3, and nothing else (scoreboards_test.cjs compares byte for byte):
//   - a value is drawn by the game (lb_cart_value): a time as 1:12.34, a ladder as KING 06355
//   - a board may have the lowest value as its best one (LB_LOW), so YOUR BEST STAYS is right for times too
//   - no colour 15: it is Romi's, and both games have Romi in them
//   - no light(): the games never call it, and its first call costs them a second plane for as long as they run
// Every replacement must be found as often as it says, so a changed v3 stops here and not in a game. Pure 7-bit ASCII.
'use strict';
const fs = require('fs');
const path = require('path');

const GAMES = ['ember_brawl', 'wildfire_karts'];
const RULES = [   // [what stands in v3, what stands here, how often]
  ['// One canonical file (console/shared/scoreboard_v3.ember). A cart that calls palette() carries a byte-identical copy as\n' +
   '// its scoreboard.ember; a cart that does not keeps overlay v2 (console/carts/last_ember/scoreboard.ember). Tests check both.\n',
   '// Made from console/shared/scoreboard_v3.ember by `node console/shared/scoreboard_own.cjs`; do not edit. The game draws its own\n' +
   '// values, colour 15 is left to Romi, and the light plane is never touched. Tests check it byte for byte.\n', 1],
  ['// The cart defines these four things in its own constants file, never here:\n', '// The cart defines these things in its own file, never here:\n', 1],
  ['// number of boards, 1..4 (board 0 is "main")\n', '// number of boards, 1..8 (board 0 is "main")\n', 1],
  ["//   fn lb_cart_board_label(i: i64) { text(\"MAIN\"); }               // draws board i's label at the cursor\n",
   "//   fn lb_cart_board_label(i: i64) { text(\"MAIN\"); }               // draws board i's label at the cursor\n" +
   '//   const LB_LOW: bool = false;     // true: the lowest value is the best one (a time)\n' +
   '//   fn lb_cart_value(v: i64)        // draws a value at the cursor in the colour that is set, and lb_cart_value_w(v) is its width\n' +
   '//   fn lb_cart_unit()               // draws what stands before the value in the initials entry\n', 1],
  ['lb_c(15)', 'lb_c(14)', 5],
  ['is_me ? 15 :', 'is_me ? 14 :', 1],
  ['palreset(); light(100); zmode(0);', 'palreset(); zmode(0);', 1],
  ['    light(-1);\n', '', 1],
  ['text("PTS ");', 'lb_cart_unit();', 1],
  ['num(g_lb_run_score);', 'lb_cart_value(g_lb_run_score);', 1],
  ['num(lb_score(i));', 'lb_cart_value(lb_score(i));', 1],
  ['if (best > g_lb_run_score) {\n' +
   '                let mut nd: i64 = 1;\n' +
   '                for (let mut t: i64 = best; t >= 10; t = t / 10) { nd += 1; }\n' +
   '                lb_c(14); cursor(48 - nd * 2, 28); text("YOUR BEST STAYS "); num(best);\n',
   'if (best >= 0 && (LB_LOW ? best < g_lb_run_score : best > g_lb_run_score)) {\n' +
   '                lb_c(14); cursor(48 - lb_cart_value_w(best) / 2, 28); text("YOUR BEST STAYS "); lb_cart_value(best);\n', 1],
];

function ownOverlay(v3) {
  let t = v3;
  for (const [from, to, n] of RULES) {
    const have = t.split(from).length - 1;
    if (have !== n) throw new Error('scoreboard_own: overlay v3 has changed: ' + JSON.stringify(from.slice(0, 70)) + ' stands there ' + have + ' times, not ' + n);
    t = t.split(from).join(to);
  }
  return t;
}

module.exports = { GAMES, RULES, ownOverlay };

if (require.main === module) {
  const made = ownOverlay(fs.readFileSync(path.join(__dirname, 'scoreboard_v3.ember'), 'utf8'));
  let bad = 0;
  for (const g of GAMES) {
    const f = path.join(__dirname, '..', 'carts', g, 'scoreboard.ember');
    const same = fs.existsSync(f) && fs.readFileSync(f, 'utf8') === made;
    if (process.argv.includes('--check')) { if (!same) { bad++; console.log('scoreboard_own: the copy of ' + g + ' is not what the rule gives'); } }
    else if (!same) { fs.writeFileSync(f, made); console.log('scoreboard_own: wrote the copy of ' + g); }
  }
  if (!bad && process.argv.includes('--check')) console.log('scoreboard_own: ' + GAMES.length + ' copies are up to date');
  process.exit(bad ? 1 : 0);
}
