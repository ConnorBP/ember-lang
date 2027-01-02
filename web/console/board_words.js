/* EP.BoardWords: the lines with which a game names its scoreboards. They stand at the top of its text, beside the `// @cart.` lines, and are comments to the language:
 *   // @board main time "BEST TIME" from 900
 *   // @board wild points "WILD CUP"
 *   // @board NAME KIND "LABEL" [from N] [to N]
 * NAME   what the game gives to lb_board() and lb_fetch(): 1 to 16 of a-z, 0-9, _ and -
 * KIND   points: the highest is the best. fewest: the lowest is the best. time: the lowest is the best, counted in ticks (60 a second) and shown as a time
 * LABEL  what a player reads, 1 to 16 plain letters, digits and signs
 * from, to   the lowest and the highest value the game can give (a time is 1 or more in any case)
 * The Market reads them when the game is published (tools/market/rules.cjs, for both servers), the page reads them for the practice board. A game without such lines has
 * the boards it had before: bare numbers, the highest first. A game with them has the boards it names and no others. No DOM, no storage. ASCII only. */
(function (root) {
  'use strict';
  var HEAD_LINES = 32, LINE_CHARS = 200;      // as far as the `// @cart.` lines are read
  var MAX_BOARDS = 12, MAX_LABEL = 16, LOWEST = -2000000000, HIGHEST = 2000000000;
  var KINDS = { points: { best: 'high' }, fewest: { best: 'low' }, time: { best: 'low', show: { as: 'time', per_second: 60 } } };
  var EXAMPLE = '// @board main time "BEST TIME"';
  var LINE = /^[ \t]*\/\/[ \t]*@board(?![A-Za-z0-9_])(.*)$/;
  var ENDS = /[\n\r\v\f\u0085\u2028\u2029]/, BLANK = /[ \t\u00a0\ufeff]/;      // what ends a line for some program or other; what is nothing to see
  function has(o, k) { return Object.prototype.hasOwnProperty.call(o, k); }

  // one line behind its `@board`: the row, or a sentence that says what is wrong with it
  function rowOf(rest) {
    var m = /^[ \t]+(\S+)(.*)$/.exec(rest);
    if (!m) return 'write it like ' + EXAMPLE;
    var row = { board: m[1] };
    if (!/^[a-z0-9_-]{1,16}$/.test(row.board)) return 'the name of a board is 1 to 16 small letters, digits, _ or -, as in ' + EXAMPLE;
    m = /^[ \t]+([a-z]+)(.*)$/.exec(m[2]);
    if (!m || !has(KINDS, m[1])) return 'after the name of the board comes points, fewest or time, as in ' + EXAMPLE;
    row.kind = m[1];
    m = /^[ \t]+"([^"]*)"(.*)$/.exec(m[2]);
    row.label = m ? m[1].trim() : '';
    if (!/^[\x20-\x7e]{1,16}$/.test(row.label)) return 'what a player reads stands in "quotes": 1 to ' + MAX_LABEL + ' plain letters, digits and signs, as in ' + EXAMPLE;
    m = /^(?:[ \t]+from[ \t]+(-?\d{1,10}))?(?:[ \t]+to[ \t]+(-?\d{1,10}))?[ \t]*$/.exec(m[2]);
    if (!m) return 'behind the quotes may stand from and to with a whole number each, as in ' + EXAMPLE + ' from 900 to 36000';
    if (m[1] !== undefined) row.from = Number(m[1]);
    if (m[2] !== undefined) row.to = Number(m[2]);
    var r = ruleOf(row);
    if (row.kind === 'time' && (row.from < 1 || row.to < 1)) return 'a time is 1 or more (ticks, 60 a second)';
    if (r.min < LOWEST || r.min > HIGHEST || (r.max !== null && (r.max < r.min || r.max > HIGHEST))) return 'from must not be above to, and both between ' + LOWEST + ' and ' + HIGHEST;
    return row;
  }

  // The boards a text names, in its order: { boards: [{ board, kind, label, from?, to? }], error }. With an error there are none: nothing is taken by halves.
  // Every comment line of the text that begins like such a line is looked at, in capitals, with three strokes or a hundred lines down, too: what is not a line for a
  // board is a mistake with a number, and never passed over. (One walk over the text; no expression in it goes over the same signs twice.)
  function boardsOf(text) {
    var boards = [], no = function (line, why) { return { boards: [], error: '@board in line ' + line + ': ' + why }; };
    if (typeof text !== 'string') return { boards: boards, error: '' };
    var mark = /@board/gi, hit, line = 1, start = 0, last = 0;      // start: where the line with the number `line` begins; last: the line that gave the board before
    while ((hit = mark.exec(text))) {
      var k = hit.index, strokes = 0, next = text.charAt(hit.index + 6);
      if (/s/i.test(next)) next = text.charAt(hit.index + 7);
      if (/[a-z0-9_]/i.test(next)) continue;                        // another word
      while (k > 0 && BLANK.test(text.charAt(k - 1))) k--;
      while (k > 0 && text.charAt(k - 1) === '/') { k--; strokes++; }
      while (k > 0 && BLANK.test(text.charAt(k - 1))) k--;
      if (strokes < 2 || (k > 0 && !ENDS.test(text.charAt(k - 1)))) continue;      // not the beginning of a comment line
      for (var n = text.indexOf('\n', start); n >= 0 && n < hit.index; n = text.indexOf('\n', start)) { line++; start = n + 1; }
      if (line > HEAD_LINES) return no(line, 'this is too far down to be read. The boards stand in the first ' + HEAD_LINES + ' lines, before any import');
      if (k !== start || line === last) return no(line, 'a sign before it ends a line for some programs and not for others. Write the line anew, on a line of its own');
      var end = text.indexOf('\n', start), whole = text.slice(start, end < 0 ? text.length : end).replace(/\r+$/, '');
      if (whole.length > LINE_CHARS) return no(line, 'the line is longer than ' + LINE_CHARS + ' signs');
      var m = LINE.exec(whole), row = m ? rowOf(m[1]) : 'write it like ' + EXAMPLE;
      if (typeof row === 'string') return no(line, row);
      for (var b = 0; b < boards.length; b++) {
        if (boards[b].board === row.board) return no(line, 'there is a board "' + row.board + '" already');
        if (boards[b].label.toUpperCase() === row.label.toUpperCase()) return no(line, 'two boards called "' + row.label + '" cannot be told apart');
      }
      if (boards.length === MAX_BOARDS) return no(line, 'a game has ' + MAX_BOARDS + ' boards at the most');
      boards.push(row);
      last = line;
    }
    return { boards: boards, error: '' };
  }

  // A row as the servers' table of boards has it (tools/market/board_table.cjs). own: it is the game's word, not the table's.
  function ruleOf(row) {
    var k = KINDS[row.kind], r = { own: true, kind: row.kind, best: k.best, min: row.from !== undefined ? row.from : (row.kind === 'time' ? 1 : LOWEST), max: row.to !== undefined ? row.to : null };
    if (k.show) r.show = k.show;
    return r;
  }
  // The rule of one board of a game that names its boards, or null: a board it does not name.
  function ruleFor(boards, board) {
    for (var i = 0; i < boards.length; i++) if (boards[i].board === board) return ruleOf(boards[i]);
    return null;
  }
  function listOf(boards) { return boards.map(function (b) { return { board: b.board, label: b.label }; }); }

  var api = { boardsOf: boardsOf, ruleFor: ruleFor, listOf: listOf, MAX_BOARDS: MAX_BOARDS, MAX_LABEL: MAX_LABEL, HEAD_LINES: HEAD_LINES };
  if (typeof module === 'object' && module && module.exports) module.exports = api;
  else { root.EP = root.EP || {}; root.EP.BoardWords = api; }
})(typeof window !== 'undefined' ? window : this);
