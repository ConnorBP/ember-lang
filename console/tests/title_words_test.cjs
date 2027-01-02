#!/usr/bin/env node
'use strict';
// console/tests/title_words_test.cjs <repo root> [module.js]
// The first thing one sees of a game is its title, so every word on it can be read: no two words lie over each other and no plate lies over a word. Each title is
// looked at online and offline, before anybody has played and after (the widest numbers, all rows of the menu), for twelve seconds and with the choice moved down.
// Where a game has a scoreboard, the line that says so is there online, in plain words, and not there offline. title_words_lib.cjs follows the words.
// Controls: the line in its old places, and with its old words, is found. TITLES=<game,...> looks at some games only.
const fs = require('fs');
const path = require('path');
const L = require('./title_words_lib.cjs');

const ROOT = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const ONLY = (process.env.TITLES || '').split(',').filter(Boolean);
let checks = 0;
let failures = 0;
function check(ok, what) { checks++; if (!ok) { failures++; console.log('FAIL ' + what); } }

// Words that are painted on something that moves behind the title: they slide under its plates as the rest of the picture does.
const PAINTED = { ember_pinball: /^"(LOCK|SAVE|KB|FORGE|MULTI!|[EMBR]|\d+)" at / };
// How a title names its scoreboard, where it is not the shared line. A menu with a row for it needs no line.
const SAYS = { wildfire_karts: 'SELECT: TIMES', prism_break: 'SELECT: SCORES  B: MUSIC', romis_castle: 'SCORES', spire_flight: 'SCOREBOARD' };
const NO_BOARD = ['cairnlight', 'hello', 'room_404'];

const hitsOf = (game, r) => r.hits.filter((h) => !(PAINTED[game] && PAINTED[game].test(h)));

async function main() {
  const games = fs.readdirSync(path.join(ROOT, 'console', 'carts')).filter((f) => f.endsWith('.ember')).map((f) => f.slice(0, -6)).filter((g) => g !== 'launcher' && (!ONLY.length || ONLY.includes(g)));
  check(ONLY.length > 0 || games.length >= 28, 'the games are there (' + games.length + ')');
  for (const g of games) {
    const M = await L.open(ROOT, process.argv[3]);          // a fresh console for each: nothing of the game before is left
    check(NO_BOARD.includes(g) && g !== 'cairnlight' ? true : typeof L.PLAYED[g] === 'string', g + ': the test knows what its title shows after somebody has played');
    for (const [what, o] of [['online', { online: true }], ['online, played', { online: true, played: true }], ['offline', { online: false }], ['offline, played', { online: false, played: true }]]) {
      const r = L.look(M, ROOT, g, Object.assign({ ticks: 720, pictures: [] }, o)), hits = hitsOf(g, r), says = SAYS[g] || 'SELECT: SCORES';
      check(r.words.size >= 2, g + ', ' + what + ': (setup) its title has words (' + Array.from(r.words).slice(0, 4).join(' | ') + ')');
      check(hits.length === 0, g + ', ' + what + ': ' + hits.slice(0, 3).join('; '));
      check(r.lost.length === 0, g + ', ' + what + ': drawn and never to be seen: ' + r.lost.slice(0, 4).join(' | '));
      check(!Array.from(r.words).some((w) => /GLOBAL|SEL:/.test(w)), g + ', ' + what + ': no word is cut short or from the workshop (' + Array.from(r.words).filter((w) => /GLOBAL|SEL:/.test(w)).join(' | ') + ')');
      const there = Array.from(r.words).some((w) => w === says || (g === 'tidewatch' && /^SELECT: SCORE$/.test(w)));
      if (!NO_BOARD.includes(g) && o.online) check(there, g + ', ' + what + ': the title says how one sees the scores (' + says + ')');
      if (!NO_BOARD.includes(g) && !o.online && !/^SCORE/.test(says)) check(!there, g + ', ' + what + ': and does not when there are none');
    }
  }
  // controls: what was there before
  const M = await L.open(ROOT, process.argv[3]);
  const swap = (from, to) => (text) => { if (text.split(from).length !== 2) throw new Error('control: this text is there ' + (text.split(from).length - 1) + ' times: ' + from); return text.replace(from, () => to); };
  const both = (a, b) => (text) => b(a(text));
  const wide = (text) => { const i = text.indexOf('fn lb_ui_draw_hint(y: i64) {'), j = text.indexOf('\n}\n', i); return text.slice(0, i) + text.slice(i, j).replace(/47, y, 65, 9/g, '24, y, 112, 9') + text.slice(j); };
  for (const [what, g, patch, o] of [
    ['the line over the ghosts of Blaze Maze', 'blaze_maze', both(wide, swap('lb_ui_draw_hint(107);', 'lb_ui_draw_hint(90);')), {}],
    ['the line over the blinking words of Blaze Maze', 'blaze_maze', swap('lb_ui_draw_hint(107);', 'lb_ui_draw_hint(98);'), {}],
    ['the line over the buttons of Cinder Run', 'cinder_run', swap('lb_ui_draw_hint(g_best_m > 0 || g_best_score > 0 ? 49 : 38);', 'lb_ui_draw_hint(131);'), {}],
    ['the line over the best run of Cinder Run, which only who has played sees', 'cinder_run', swap('lb_ui_draw_hint(g_best_m > 0 || g_best_score > 0 ? 49 : 38);', 'lb_ui_draw_hint(38);'), { played: true }],
    ['the line over the buttons of Ridge Run', 'ridge_run', swap('lb_ui_draw_hint(113);', 'lb_ui_draw_hint(130);'), {}],
    ['the line over the words of Mosskeep', 'mosskeep', swap('{ lb_ui_draw_hint(134); }', '{ lb_ui_draw_hint(121); }'), {}],
    ['a word that flies through a title', 'ember_pong', swap('pp_act[i] == 0 || g_mode == M_TITLE', 'pp_act[i] == 0'), {}],
  ]) {
    if (ONLY.length && !ONLY.includes(g)) continue;
    const r = L.look(M, ROOT, g, Object.assign({ online: true, ticks: 720, pictures: [], patch }, o));
    const found = hitsOf(g, r).concat(r.lost.map((t) => JSON.stringify(t) + ' is never seen'));
    check(found.length > 0, 'control: ' + what + ' is found (' + (found[0] || 'nothing') + ')');
  }
  {
    const p = L.placesOf(['#C', '10', '20', '#T', 'ABC', '#N', '-12', '#C', '10', '24', '#T', 'X', '#S', '2', '#M', '4', '4', '#C', '50', '50', '#Z', '7', '3'], L.newPen());
    check(JSON.stringify(p.words.map((w) => [w.t, w.x, w.y, w.w, w.h])) === JSON.stringify([['ABC', 10, 20, 11, 5], ['-12', 22, 20, 11, 5], ['X', 10, 24, 3, 5], ['007', 46, 46, 22, 10]]), 'words are followed through cursor, size and camera: ' + JSON.stringify(p.words));
    check(L.covered(p).hits.length === 1 && /"ABC" at 10,20 and "X" at 10,24/.test(L.covered(p).hits[0]), 'and two that share a row of dots are told');
  }
  console.log(checks + ' checks, ' + failures + ' failed');
  console.log('title_words_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
}
main().catch((e) => { console.error('FAIL exception: ' + (e && e.stack ? e.stack : String(e))); process.exit(1); });
