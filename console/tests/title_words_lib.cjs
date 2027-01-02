'use strict';
// Where the words of a screen stand: a game's text() and num() are followed through its cursor, its camera and its text size, tick by tick, and two words that lie
// over each other are told (console/tests/title_words_test.cjs, for the title of every game). Words are covered, too, when a plate (a filled rectangle) is drawn over a
// part of them or touches them. Words that a plate hides whole are gone, and what is written there then is over nothing; but words that are never to be seen are told.
// The same words a few pixels beside themselves are a shadow. Large letters that are pictures are not words here.
//   const M = await open(root);
//   look(M, root, 'cinder_run', { online: true, patch: (text) => text, ticks: 600 }) -> { hits: ['"A" at 1,2 and "B" at 3,4'], frames: [n], pictures: [Uint8Array], words: Set }
const fs = require('fs');
const path = require('path');
const H = require('./scoreboards/harness.cjs');

const CALLS = ['text', 'num', 'numz', 'cursor', 'textscale', 'camera', 'rect', 'cls'];
const FOLLOW = `
fn qw_text(s: u8[]) -> i64 { trace("#T"); trace(s); return text(s); }
fn qw_num(v: i64) -> i64 { trace("#N"); tracen(v); return num(v); }
fn qw_numz(v: i64, w: i64) -> i64 { trace("#Z"); tracen(v); tracen(w); return numz(v, w); }
fn qw_cursor(x: i64, y: i64) { trace("#C"); tracen(x); tracen(y); cursor(x, y); }
fn qw_textscale(s: i64) { trace("#S"); tracen(s); textscale(s); }
fn qw_camera(x: i64, y: i64) { trace("#M"); tracen(x); tracen(y); camera(x, y); }
fn qw_cls(c: i64) { trace("#X"); cls(c); }
fn qw_rect(x: i64, y: i64, w: i64, h: i64) { if (w >= 12 && h >= 5) { trace("#R"); tracen(x); tracen(y); tracen(w); tracen(h); } rect(x, y, w, h); }
`;
// The text of a game with every such call going through the lines above.
function followed(src) {
  return src.replace(new RegExp('(?<![\\w.])(' + CALLS.join('|') + ')\\(', 'g'), 'qw_$1(') + FOLLOW;
}

// the pen of the console as far as its place goes; it is the same from tick to tick
function newPen() { return { x: 0, y: 0, x0: 0, s: 1, cx: 0, cy: 0 }; }
// One tick's calls: { words: [{ t, x, y, w, h, n }], plates: [{ x, y, w, h, n }] } in screen pixels, n the order in which they were drawn.
function placesOf(lines, pen) {
  let words = [], plates = [];
  let n = 0;
  const put = (t) => {
    for (const [i, part] of t.split('\n').entries()) {
      if (i) { pen.x = pen.x0; pen.y += 6 * pen.s; }
      const lead = part.length - part.trimStart().length, body = part.trim();
      if (body) words.push({ t: body, x: pen.x + lead * 4 * pen.s - pen.cx, y: pen.y - pen.cy, w: (body.length * 4 - 1) * pen.s, h: 5 * pen.s, n: n++ });
      pen.x += part.length * 4 * pen.s;
    }
  };
  for (let i = 0; i < lines.length;) {
    const k = lines[i++], num = () => Number(lines[i++]);
    if (k === '#X') { words = []; plates = []; }          // the screen is made anew
    else if (k === '#T') put(lines[i++] || '');
    else if (k === '#N') put(String(num()));
    else if (k === '#Z') { const v = num(), w = num(); put((v < 0 ? '-' : '') + String(Math.abs(v)).padStart(w, '0')); }
    else if (k === '#C') { pen.x = pen.x0 = num(); pen.y = num(); }
    else if (k === '#S') pen.s = Math.max(1, Math.min(4, num()));
    else if (k === '#M') { pen.cx = num(); pen.cy = num(); }
    else if (k === '#R') { const x = num() - pen.cx, y = num() - pen.cy; plates.push({ x, y, w: num(), h: num(), n: n++ }); }
  }
  return { words, plates };
}
const meet = (a, b, gap) => Math.min(a.x + a.w, b.x + b.w) - Math.max(a.x, b.x) > -gap && Math.min(a.y + a.h, b.y + b.h) - Math.max(a.y, b.y) > -gap;
const onScreen = (b) => meet(b, { x: 0, y: 0, w: 160, h: 144 }, 0);
const inside = (a, r) => Math.max(a.x, 0) >= r.x && Math.max(a.y, 0) >= r.y && Math.min(a.x + a.w, 160) <= r.x + r.w && Math.min(a.y + a.h, 144) <= r.y + r.h;
// { hits, seen: the words of this tick that are there at its end }
function covered(p) {
  const hits = [], seen = [], say = (b) => JSON.stringify(b.t) + ' at ' + b.x + ',' + b.y;
  const words = p.words.filter(onScreen);
  words.forEach((a, i) => {
    const gone = Math.min(Infinity, ...p.plates.filter((r) => r.n > a.n && inside(a, r)).map((r) => r.n));
    if (gone === Infinity) seen.push(a);
    for (const b of words.slice(i + 1)) if (b.n < gone && meet(a, b, 0) && !(a.t === b.t && Math.abs(a.x - b.x) <= 3 && Math.abs(a.y - b.y) <= 3)) hits.push(say(a) + ' and ' + say(b));
    for (const r of p.plates) if (r.n > a.n && r.n < gone && meet(a, r, 1)) hits.push(say(a) + ' and a plate at ' + [r.x, r.y, r.w, r.h].join());
  });
  return { hits: Array.from(new Set(hits)), seen };
}

// The same titles after somebody has played: a saved game, the widest numbers, all that is there to be won (statements of the game, before each of its ticks).
const PLAYED = {
  blaze_maze: 'g_hi = 999999; g_best_stage = 99;',
  cairnlight: 'g_have_save = 1;',
  cinder_run: 'g_best_m = 99999; g_best_score = 999999;',
  drift_rock: 'g_best_score = 999999; g_best_wave = 99;',
  ember_brawl: 'g_sv[4] = 1; sv_setbit(0, true); g_lb_run_open = (frame() / 300) % 2 == 1;',
  ember_pinball: 'g_hi1 = 999999; g_old_best = 999999;',
  ember_pong: 'g_career_wins = 999;',
  glasskey_hall: 'g_sv_status = SV_VALID; g_sv[SAV_PROGRESS] = 1048575;',
  homefire: 'g_has_save = 1; g_day = 9999; g_level = 9;',
  iron_crater: 'g_hi = 999999;',
  kiln_stack: 'g_best_score = 999999;',
  lantern_cross: 'g_hi_score = 99999; g_hi_stage = 99;',
  lantern_wall: 'g_sv_status = SV_VALID; g_sv[SAV_PROGRESS] = 1048575;',
  last_ember: 'g_hi = 999999;',
  mosskeep: 'g_best = 999999; g_cleared = 1;',
  prism_break: 'g_best = 999999; g_best_stage = 99;',
  ridge_run: 'g_bank = 99999; g_stage_own = 3;',
  romis_castle: 'g_sv_status = SV_VALID; g_sv[SAV_PROGRESS] = 1048575;',
  spire_flight: 'g_sv_status = SV_VALID; g_sv[SAV_PROGRESS] = 1048575; g_sv[SAV_CLEARS] = 9;',
  steamworks: 'g_stars[0] = 3; g_stars[1] = 3; g_old_stars = 90;',
  sunward: 'g_best_score = 999999;',
  tidewatch: 'g_best_score = 999999; g_relic_mask = 65535; g_lb_run_score = 99999; g_wd_post = 99999;',
  updraft: 'g_best_h = 9999;',
  warmlings: 'g_has_save = true; g_friends = 63;',
  wildfire_karts: 'g_resume = true; sv_setbit(0); g_lb_run_open = (frame() / 300) % 2 == 1;',
  wyrm_grid: 'g_best_cls = 99999; g_best_prt = 99999; g_best_dul = 99999;',
};

const open = (root, mod) => H.openModule(mod || path.join(root, 'web', 'console', 'ember_console.js'));
const cache = new Map();
function sourceOf(root, game) { const k = root + '|' + game; if (!cache.has(k)) cache.set(k, H.readCart(root, game)); return cache.get(k); }

// A title, looked at for a while and with its lists moved through: each new pair of words that lie over each other once.
function look(M, root, game, o) {
  const src = followed(o.patch ? o.patch(sourceOf(root, game)) : sourceOf(root, game));
  const c = H.loadCart(M, { src, online: o.online !== false, seed: o.seed || 7, slug: 'ember_spark', withLb: false, inject: o.played ? PLAYED[game] : '' });
  const pen = newPen(), hits = new Map(), pictures = [], words = new Set(), drawn = new Set(), ticks = o.ticks || 600;
  const at = o.pictures || [40, 200, 330, 480];
  let n = 0;
  const step = (mask) => {
    const p = placesOf(c.lines(mask), pen);
    const r = covered(p);
    for (const w of p.words) if (onScreen(w)) drawn.add(w.t);
    for (const w of r.seen) words.add(w.t);
    for (const h of r.hits) if (!hits.has(h)) hits.set(h, n);
    if (at.includes(n)) pictures.push(c.fb());
    n++;
  };
  while (n < ticks) step(0);
  for (const mask of o.keys || [8, 8, 8, 8, 8]) { step(mask); for (let i = 0; i < 20; i++) step(0); }
  return { hits: Array.from(hits, ([h, t]) => h + ' (tick ' + t + ')'), ticks: n, pictures, words, lost: Array.from(drawn).filter((t) => !words.has(t)) };
}

module.exports = { PLAYED, open, look, followed, placesOf, newPen, covered, sourceOf };
