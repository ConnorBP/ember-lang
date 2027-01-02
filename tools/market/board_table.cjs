#!/usr/bin/env node
// tools/market/board_table.cjs - the table of every scoreboard of the games that ship with the site.
//   node tools/market/board_table.cjs           writes tools/market/boards.json
//   node tools/market/board_table.cjs --check   exit 1 when boards.json is not what the sources give (run by market_boards_test)
// The names of the boards are read from the games' own sources (console/carts/*.ember and market/carts/*/cart.ember). What a program
// cannot read there stands in RULES below, one line a board: which score is the best one and the highest score the game can give,
// as a formula over the constants of the game, so a changed constant changes the table. A limit is generous: an honest run never
// reaches past it. `max: null` says that nobody can name a highest score, and why. Where the lowest value is the best one (`best: 'low'`, a time),
// `min` is the time nobody can beat, and `max` the longest the game keeps.
// `show` says how the game writes a value, for the pages of the site (cart_market.js, scoreWords); without it the bare number is shown:
// `label` is the name of a board as the player knows it from the game, for the list of boards on the site. A game with more than one board needs one for each, in
// the order of the game: the words must stand in the game's own text. (`earlier: true`: only older copies post there, it is in no list.)
//   { as: 'time', per_second: 60 }                                                                a time in ticks: 4457 is 1:14.28
//   { as: 'steps', step: 100000, word: 'WON', last: 5, last_word: 'KING', digits: 5 }             so many whole steps and the points above them: 304120 is 3 WON 04120
// A game with a board that has no line here is an error, and so is a line whose board no game has (but `earlier: true`).
'use strict';

const fs = require('fs');
const path = require('path');

const ENDLESS = 'the run goes on for as long as the player lasts';

// Wildfire Karts: the ticks of a race nobody can beat. The way is the laps (the grid stands behind the line, which only adds to it); in a tick a kart goes at most
// its speed, and that is never more than the top speed of the fastest driver with a push (kstep: every speed is held to its target), made longer by the
// inside of the sharpest bend at the wall: spd + spd * (x * bend / 1000) / 800. As if it drove like that from the first tick to the last.
function kartsStep(c, t) {
  let bend = 0, top = 0;
  for (let i = 0; i < c('RUN_ROW') / 2; i++) bend = Math.max(bend, Math.abs(c('TRK_RUN', t * c('RUN_ROW') + i * 2 + 1)));
  for (let d = 0; d < c('NDRV'); d++) top = Math.max(top, c('DRV_TOP', d));
  const spd = Math.floor(Math.floor(c('TOP') * top / 100) * c('BOOST_PCT') / 100);
  return spd + Math.floor(spd * Math.floor(c('WALL') * bend / 1000) / 800);
}
function kartsFastest(c, t) { return Math.ceil(c('LAPS') * c('TRK_N', t) * c('SEG') * 256 / kartsStep(c, t)); }
const KARTS_SHOW = { as: 'time', per_second: 60 };
const BRAWL_SHOW = (c) => ({ as: 'steps', step: c('EB_FIGHT'), word: 'WON', last: 5, last_word: 'KING', digits: 5 });
const KARTS_RACE = (t, label) => ({ label, show: KARTS_SHOW, best: 'low', min: (c) => kartsFastest(c, t), max: (c) => c('SV_TIME') - 1, why: 'a time in ticks: at least the way at the highest speed there is, at most what the save keeps' });
const KARTS_CUP = (heat) => ({ label: heat + ' CUP', show: KARTS_SHOW, best: 'low', min: (c) => [0, 1, 2, 3].reduce((s, t) => s + kartsFastest(c, t), 0), max: (c) => c('SV_TIME') - 1, why: 'a time in ticks: the four races of the ' + heat + ' cup, each at least the way at the highest speed there is' });

// c(NAME) is the value of `const NAME: i64 = ...;` in the game's source, c(NAME, i) the i-th number of a list
const RULES = {
  blaze_maze: { main: { max: null, why: ENDLESS } },
  cinder_run: { main: { max: null, why: ENDLESS } },
  ember_brawl: {
    // eb_win: EB_FIGHT for each of the five fights, and the points, which the save stops at SV_TOP; shown as lb_cart_value draws it
    main: { label: 'WARM', max: (c) => 5 * c('EB_FIGHT') + c('SV_TOP'), show: BRAWL_SHOW, why: 'all five fights of the WARM ladder and the most points the save keeps' },
    wild: { label: 'WILD', max: (c) => 5 * c('EB_FIGHT') + c('SV_TOP'), show: BRAWL_SHOW, why: 'all five fights of the WILD ladder and the most points the save keeps' },
  },
  drift_rock: { main: { max: null, why: ENDLESS } },
  ember_pinball: {
    main: { max: null, why: 'the board of the first table, which an older copy of the game still plays; a ball can stay in play without end', earlier: true },
    table2: { max: null, why: 'a ball can stay in play without end' },
  },
  ember_pong: { main: { max: (c) => 3000 + 7 * 150 + c('EP_SPEED_CAP'), why: 'the hardest tier, a shutout and the whole speed bonus' } },
  ember_spark: { main: { max: null, why: ENDLESS } },
  glacier_slide: { main: { max: (c) => c('NS') * 100, why: '100 points for each stage' } },
  glasskey_hall: {
    main: { label: 'CANDLESTEP', max: 13950, why: 'the perfect run, played by glasskey_hall_test' },
    song2: { label: 'INK AND GLASS', max: 29900, why: 'the perfect run, played by glasskey_hall_test' },
    song3: { label: 'TURRET REEL', max: 36550, why: 'the perfect run, played by glasskey_hall_test' },
    song4: { label: 'HUSH NOCTURNE', max: 46900, why: 'the perfect run, played by glasskey_hall_test' },
  },
  homefire: {
    // a star at least every STAR_GAP ticks, each counted as a big one (5), and the sheep (2) every 100 ticks
    main: { label: 'STARS', max: (c) => (Math.ceil(c('DREAM_TICKS') / c('STAR_GAP', 1)) + 1) * 5 + Math.ceil(c('DREAM_TICKS') / 100) * 2, why: 'every star of the dream is a big one and is caught' },
    sheep: { label: 'SHEEP', max: (c) => Math.ceil(c('DREAM_GAME_TICKS') / 20) * 6, why: 'a golden sheep every 20 ticks, each leapt at the mark' },
    fireflies: { label: 'FLIES', max: (c) => Math.ceil(c('DREAM_GAME_TICKS') / 12) * 9, why: 'all six fireflies in every swing of the jar' },
    pillows: { label: 'PILLOWS', max: (c) => Math.ceil(c('DREAM_GAME_TICKS') / 12) * 3, why: 'a pillow in the middle every 12 ticks' },
  },
  iron_crater: { main: { max: null, why: 'a battle has no limit of turns' } },
  kiln_stack: { main: { max: null, why: ENDLESS } },
  lantern_cross: { main: { max: null, why: ENDLESS } },
  lantern_wall: { main: { max: (c) => c('NIGHTS') * (c('GLOW_MAX') * 1000 + 999), why: 'the whole glow and every early point in each night' } },
  last_ember: { main: { max: null, why: ENDLESS } },
  mosskeep: {
    // mk_board_score: the one-time prizes of each room, relics, steles, the boss, the victory with full hearts and no time used
    main: { max: (c) => c('ROOM_COUNT') * (150 + 250 + 250 + 4 * 100 + 2 * 200 + 250 + 200 + 400) + c('TOTAL_RELICS') * 200 + c('ROOM_COUNT') * 75 + 1500 + 1000 + 6 * 150 + 5 * c('MK_PAR_SECS'), why: 'every prize of every room and a victory in no time' },
  },
  prism_break: { main: { max: null, why: ENDLESS } },
  ridge_run: { main: { max: null, why: ENDLESS } },
  romis_castle: {
    main: { label: 'CASTLE TOTAL', max: () => 60000 + 12 * 3000 + 4 * 4000, why: 'the castle lit in no time with every starmote and dew heart (pol_score)' },
    keys: { label: 'GLASSKEY HALL', max: (c) => c('SCORE_CAP'), why: 'the most the save keeps' },
    wall: { label: 'LANTERN WALL', max: (c) => c('SCORE_CAP'), why: 'the most the save keeps' },
    flight: { label: 'SPIRE FLIGHT', max: (c) => c('SCORE_CAP'), why: 'the most the save keeps' },
  },
  spire_flight: { main: { max: (c) => c('NSTAGES') * c('SCORE_CAP'), why: 'the most the save keeps for a stage, in every stage' } },
  star_hopper: { main: { max: null, why: ENDLESS } },
  steamworks: { main: { max: (c) => c('NUM_LEVELS') * 1000, why: '1000 points for each chamber' } },
  sunward: { main: { max: (c) => c('MAX_STAGES') * 99999, why: 'the most the save keeps for a stage, in every stage' } },
  tidewatch: { main: { max: (c) => 1000 + 10 * c('TW_PAR_SECS') + 250 * 16, why: 'the campaign in no time with every relic (tw_score_at)' } },
  updraft: { main: { max: null, why: ENDLESS } },
  warmlings: { main: { max: () => 10 * 655350, why: 'ten times what the save can hold of a house' } },
  wildfire_karts: {
    main: KARTS_CUP('WARM'),
    wild: KARTS_CUP('WILD'),
    track1: KARTS_RACE(0, 'HEARTH LANE'), track2: KARTS_RACE(1, 'LOTUS PIER'), track3: KARTS_RACE(2, 'FROSTBELL PASS'), track4: KARTS_RACE(3, 'WILDFIRE RIM'),
  },
  wyrm_grid: {
    main: { label: 'CLASSIC', max: null, why: ENDLESS },
    portals: { label: 'PORTALS', max: null, why: ENDLESS },
    duel: { label: 'DUEL', max: null, why: ENDLESS },
  },
};

// Names kept for games of the site that are not here yet: add one before the game is talked about in public.
const PLANNED = [];

// the source without comments (a quote inside a string does not start one)
function withoutComments(src) {
  let out = '';
  for (let i = 0; i < src.length;) {
    if (src.startsWith('"""', i)) { const e = src.indexOf('"""', i + 3); i = e < 0 ? src.length : e + 3; out += '""'; continue; }
    const ch = src[i];
    if (ch === '"') {
      let j = i + 1;
      while (j < src.length && src[j] !== '"' && src[j] !== '\n') j += src[j] === '\\' ? 2 : 1;
      out += src.slice(i, j + 1); i = j + 1; continue;
    }
    if (ch === '/' && src[i + 1] === '/') { while (i < src.length && src[i] !== '\n') i++; continue; }
    if (ch === '/' && src[i + 1] === '*') { const e = src.indexOf('*/', i + 2); i = e < 0 ? src.length : e + 2; out += ' '; continue; }
    out += ch; i++;
  }
  return out;
}

// the boards a source names: lb_board("x") and lb_fetch("x"); a game that submits and names none posts to "main"
function boardsOf(src) {
  const code = withoutComments(src);
  const names = new Set();
  for (const m of code.matchAll(/\blb_(?:board|fetch)\s*\(\s*"([^"]*)"/g)) if (m[1] !== '') names.add(m[1]);
  if (!names.size && /\blb_submit\s*\(/.test(code)) names.add('main');
  return Array.from(names).sort();
}

function constantsOf(src) {
  return (name, index) => {
    const list = index !== undefined;
    const m = new RegExp('\\bconst\\s+' + name + '\\s*:\\s*i64' + (list ? '\\[\\d+\\]\\s*=\\s*\\[([^\\]]*)\\]' : '\\s*=\\s*(\\d+)\\s*;')).exec(src);
    if (!m) throw new Error('the constant ' + name + ' is not in the source');
    return Number(list ? m[1].split(',')[index] : m[1]);
  };
}

function readGames(root) {
  const games = {};
  const shipped = path.join(root, 'console', 'carts');
  for (const f of fs.readdirSync(shipped).sort()) if (f.endsWith('.ember')) games[f.slice(0, -6)] = fs.readFileSync(path.join(shipped, f), 'utf8');
  const market = path.join(root, 'market', 'carts');
  if (fs.existsSync(market)) {
    for (const d of fs.readdirSync(market).sort()) {
      const p = path.join(market, d, 'cart.ember');
      if (!d.startsWith('.') && fs.existsSync(p)) games[d] = fs.readFileSync(p, 'utf8');
    }
  }
  return games;
}

// the kinds of display a board may name, each with what it needs; anything else is a mistake in the line
function showProblem(s) {
  const whole = (v, lo, hi) => Number.isInteger(v) && v >= lo && v <= hi, word = (w) => typeof w === 'string' && /^[A-Z0-9][A-Z0-9 ]{0,11}$/.test(w);
  const only = (keys) => Object.keys(s).every((k) => keys.includes(k));
  if (!s || typeof s !== 'object') return 'no display';
  if (s.as === 'time') return only(['as', 'per_second']) && whole(s.per_second, 1, 1000) ? '' : 'a time needs per_second, 1 to 1000, and nothing else';
  if (s.as === 'steps') return only(['as', 'step', 'word', 'last', 'last_word', 'digits']) && whole(s.step, 2, 1000000000) && word(s.word) && whole(s.last, 1, 1000000) && word(s.last_word) && whole(s.digits, 1, 9) ? '' : 'steps need step, word, last, last_word and digits, and nothing else';
  return 'there is no display "' + s.as + '"';
}

// { games, problems }: the table from the sources, and what is missing
function makeTable(games, rules) {
  const R = rules || RULES;
  const table = {};
  const problems = [];
  for (const slug of Object.keys(games).sort()) {
    const has = boardsOf(games[slug]);
    const rule = R[slug] || {};
    const c = constantsOf(games[slug]);
    const row = {};
    const code = withoutComments(games[slug]);
    const listed = new Set(Object.keys(rule).concat(has).filter((b) => !(rule[b] && rule[b].earlier)));      // the boards a player can choose from
    for (const b of new Set(Object.keys(rule).concat(has))) {
      const r = rule[b];
      if (!/^[a-z0-9_-]{1,16}$/.test(b)) { problems.push(slug + ': "' + b + '" is no board name'); continue; }
      if (!r) { problems.push(slug + ': the board "' + b + '" has no line in RULES'); continue; }
      if (!has.includes(b) && !r.earlier) { problems.push(slug + ': the game has no board "' + b + '" any more (mark the line earlier: true, old copies may still post)'); continue; }
      let max = null;
      try { max = typeof r.max === 'function' ? r.max(c) : r.max; } catch (e) { problems.push(slug + ' ' + b + ': ' + e.message); continue; }
      if (max !== null && !(Number.isInteger(max) && max > 0 && max <= 2000000000)) { problems.push(slug + ' ' + b + ': no usable highest score (' + max + ')'); continue; }
      row[b] = { best: r.best === 'low' ? 'low' : 'high', max, why: r.why };
      if (r.best === 'low') {
        let min = null;
        try { min = typeof r.min === 'function' ? r.min(c) : r.min; } catch (e) { problems.push(slug + ' ' + b + ': ' + e.message); continue; }
        if (!(Number.isInteger(min) && min > 0 && (max === null || min < max))) { problems.push(slug + ' ' + b + ': the lowest value is the best one, so the line needs a min above 0 (' + min + ')'); continue; }
        row[b] = { best: 'low', min, max, why: r.why };
      }
      if (r.show !== undefined) {
        let show = null;
        try { show = typeof r.show === 'function' ? r.show(c) : r.show; } catch (e) { problems.push(slug + ' ' + b + ': ' + e.message); continue; }
        const bad = showProblem(show);
        if (bad) { problems.push(slug + ' ' + b + ': ' + bad); continue; }
        row[b].show = show;
      }
      if (r.earlier) row[b].earlier = true;
      else if (listed.size > 1) {
        if (typeof r.label !== 'string' || !/^[A-Z0-9][A-Z0-9 '&-]{0,19}$/.test(r.label)) { problems.push(slug + ' ' + b + ': the game has more than one board, so the line needs the label a player knows it by'); continue; }
        if (!code.includes('"' + r.label + '"')) { problems.push(slug + ' ' + b + ': the label "' + r.label + '" does not stand in the game'); continue; }
        if (Object.keys(row).some((o) => row[o].label === r.label)) { problems.push(slug + ' ' + b + ': the label "' + r.label + '" stands twice'); continue; }
        row[b].label = r.label;
      }
    }
    if (Object.keys(row).length) table[slug] = row;      // (in the order of the lines above: the order of the game)
  }
  for (const slug of Object.keys(R)) if (!games[slug]) problems.push(slug + ': there is no such game');
  return { games: table, problems };
}

function build(root) {
  const games = readGames(root);
  const t = makeTable(games);
  const names = Array.from(new Set(Object.keys(games).concat(PLANNED))).sort();
  const lines = Object.keys(t.games).map((s) => '    ' + JSON.stringify(s) + ': {\n' +
    Object.keys(t.games[s]).map((b) => '      ' + JSON.stringify(b) + ': ' + JSON.stringify(t.games[s][b])).join(',\n') + '\n    }');
  const text = '{\n  "made_by": "node tools/market/board_table.cjs (from the sources of the games; do not edit)",\n  "games": {\n' + lines.join(',\n') +
    '\n  },\n  "names": ' + JSON.stringify(names) + '\n}\n';
  return { text, problems: t.problems, table: t.games, names };
}

module.exports = { kartsStep, kartsFastest, RULES, PLANNED, withoutComments, boardsOf, constantsOf, readGames, makeTable, build };

if (require.main === module) {
  const root = path.resolve(__dirname, '..', '..');
  const out = path.join(__dirname, 'boards.json');
  const r = build(root);
  for (const p of r.problems) console.error('board_table: ' + p);
  if (r.problems.length) process.exit(1);
  if (process.argv.includes('--check')) {
    const same = fs.existsSync(out) && fs.readFileSync(out, 'utf8') === r.text;
    console.log(same ? 'board_table: boards.json is up to date' : 'board_table: boards.json is not what the sources give: run node tools/market/board_table.cjs');
    process.exit(same ? 0 : 1);
  }
  fs.writeFileSync(out, r.text);
  const n = Object.values(r.table).reduce((a, g) => a + Object.keys(g).length, 0);
  console.log('board_table: ' + Object.keys(r.table).length + ' games, ' + n + ' boards');
}
