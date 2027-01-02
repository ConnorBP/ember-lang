#!/usr/bin/env node
'use strict';
// console/tests/start_menu_test.cjs <repo root> [module.js]
// The start menu of the console (console/carts/launcher), on the web module and with the games of this repository:
//   - the first press of A starts a game: the mark begins on the game that was started from the menu last, else on the first one, and stays on its game when the tile of
//     the Market comes or goes and when the list grows; what stands in the save may be anything
//   - its words are for people: none from the workshop, none over another, none over the edge, in every state of both screens (title_words_lib.cjs follows them)
//   - the Market says OFFICIAL only of what the console has proved, and never PLAYER-MADE of what calls itself the team's; a long name ends in two dots before the plate
// Controls: the menu with one rule taken out.
const fs = require('fs');
const path = require('path');
const L = require('./title_words_lib.cjs');
const CT = require('./cart_text.cjs');

const ROOT = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const CM = require(path.join(ROOT, 'web', 'console', 'cart_market.js'));
const B = require(path.join(ROOT, 'tools', 'market', 'build_index.cjs'));
const SRC = CT.readCartFile(path.join(ROOT, 'console', 'carts', 'launcher.ember'));
const { loadFont, readLine } = require('./scoreboards/best_stays.cjs');
const LEFT = 1, RIGHT = 2, UP = 4, DOWN = 8, A = 16, BB = 32, SELECT = 128;
const WORKSHOP = /BOOTLOADER|\bLIB(RARY)?\b|MKT|FLT|FILTER|VERIFIED|\bKB\b|RUNTIME|\bCARTS?\b|INDEX|HASH|SYNC|\[|\]|SEL\b|DPAD|INSTALL/;

let checks = 0;
let failures = 0;
function check(ok, what) { checks++; if (!ok) { failures++; console.log('FAIL ' + what); } }
const swap = (from, to) => { if (SRC.split(from).length !== 2) throw new Error('control: this text is there ' + (SRC.split(from).length - 1) + ' times: ' + from); return SRC.replace(from, () => to); };

// A console with the menu in it. entries: what the Market lists (null: no Market).
async function pocket(src, o) {
  const x = Object.assign({ online: true, saves: [] }, o || {});
  const M = await L.open(ROOT, process.argv[3]);
  CT.giveBaselines(M, ROOT);
  const enc = new TextEncoder();
  const C = { M, words: [], hits: new Set(), all: new Set() };
  let pen = null;
  C.load = (saves) => {
    const at = M._ec_saves() >> 2;
    for (let i = 0; i < M._ec_save_count(); i++) M.HEAP32[at + i] = (saves && saves[i]) || 0;
    M._ec_saves_dirty();
    M._ec_set_bootloader_mode(1);
    M._ec_set_limits(50000000, 50000000, 256);
    M._ec_set_seed(5);
    const b = enc.encode(L.followed(src)), p = M._ec_src_buffer(b.length);
    M.HEAPU8.set(b, p);
    if (M._ec_load(b.length, 1) !== 0) throw new Error('the menu does not load: ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    M._ec_log_clear();
    pen = L.newPen();
  };
  C.tick = (mask, n) => {
    for (let i = 0; i < (n || 1); i++) {
      if (M._ec_tick(mask || 0) !== 0) throw new Error('the menu stops: ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
      const p = L.placesOf(M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()).split('\n').slice(0, -1), pen), r = L.covered(p);
      M._ec_log_clear();
      C.words = r.seen.map((w) => w.t);
      for (const w of r.seen) { C.all.add(w.t); if (w.x < 2 || w.x + w.w > 158 || w.y < 2 || w.y + w.h > 143) C.hits.add(JSON.stringify(w.t) + ' leaves the screen at ' + w.x + ',' + w.y); }
      for (const h of r.hits) C.hits.add(h);
    }
  };
  C.tap = (mask, n) => { C.tick(mask); C.tick(0, n || 3); };
  C.say = (re) => C.words.some((w) => re.test(w));
  C.fb = () => M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040);
  C.saves = () => Array.from(M.HEAP32.subarray(M._ec_saves() >> 2, (M._ec_saves() >> 2) + 64));
  C.count = () => M._ec_catalog_count();
  C.nameOf = (i) => M.UTF8ToString(M._ec_catalog_name_ptr(i), M._ec_catalog_name_len(i));
  // what A starts now: the name of a game, or '' (the Market, or nothing)
  C.start = () => { C.tap(A); if (M._ec_has_pending_launch() !== 1) return ''; const id = M.UTF8ToString(M._ec_pending_launch_ptr(), M._ec_pending_launch_len()); M._ec_take_pending_launch(0, 0); return id; };
  C.add = (id, title) => {
    const parts = [id + '\0', title + '\0', '@on_tick fn tick() { cls(1); }\n'].map((s) => enc.encode(s)), p = M._ec_market_buffer(parts.reduce((n, u) => n + u.length, 0)), at = [];
    parts.reduce((o, u) => { M.HEAPU8.set(u, p + o); at.push(p + o); return o + u.length; }, 0);
    if (M._ec_catalog_upsert_cart(at[0], at[1], at[2], parts[2].length, 1, 0, 0) !== 1) throw new Error('the game ' + id + ' was not taken');
  };
  M._ec_market_set_enabled(x.online ? 1 : 0);
  C.load(x.saves);
  return C;
}

// ---- where the mark begins ----
async function mark(src, say) {
  let C = await pocket(src, { online: false });
  const first = C.nameOf(0), n = C.count();
  C.tick(0, 30);
  say(C.start() === first, 'the first press starts the first game, offline');
  C = await pocket(src); C.tick(0, 30);
  say(C.start() === first, 'and online, where the Market has the first tile');
  C = await pocket(src, { online: false }); C.tick(0, 5); C.M._ec_market_set_enabled(1); C.tick(0, 5);
  say(C.start() === first, 'also when the Market comes after the menu has begun');
  C = await pocket(src); C.tick(0, 5); C.M._ec_market_set_enabled(0); C.tick(0, 5);
  say(C.start() === first, 'and when it goes');
  C = await pocket(src); C.tick(0, 5); C.tap(LEFT); C.tap(A);
  say(C.M._ec_has_pending_launch() === 0 && C.say(/^MARKET$/), 'the tile of the Market is where it was: one step to the left');
  // every game: started once, the menu begins on it, online or not
  C = await pocket(src);
  const keys = new Set(), wrong = [];
  for (let i = 0; i < n; i++) {
    C.load([]); C.tick(0, 2);
    for (let k = 0; k < i; k++) C.tap(RIGHT, 1);
    const id = C.start(), sv = C.saves();
    keys.add(sv[0]);
    if (id !== C.nameOf(i) || sv.slice(1).some((v) => v !== 0)) wrong.push('started ' + id);
    for (const online of [1, 0]) {
      C.M._ec_market_set_enabled(online);
      C.load(sv); C.tick(0, 2);
      const again = C.start();
      if (again !== id) wrong.push((online ? 'online ' : 'offline ') + id + ' -> ' + again);
    }
    C.M._ec_market_set_enabled(1);
  }
  say(n >= 28 && wrong.length === 0, 'after each of the ' + n + ' games the menu begins on it (' + (wrong[0] || 'all') + ')');
  say(keys.size === n && !keys.has(0), 'and no two of them are taken for one another (' + keys.size + ' marks)');
  // the list is another one the next time
  C = await pocket(src); C.tick(0, 2); C.tap(DOWN); const id = C.start(), sv = C.saves();
  C.load(sv); C.add('aaa_new', 'Aaa New'); C.add('zzz_new', 'Zzz New'); C.tick(0, 3);
  say(C.start() === id, 'when games have come, the mark is still on the game (' + id + ')');
  C.load(sv); C.tick(0, 3); C.add('aab_new', 'Aab New'); C.tick(0, 3);
  say(C.start() === id, 'also when they come while the menu stands there');
  C.load(sv); C.tick(0, 3); C.tap(RIGHT); const next = C.nameOf(Array.from({ length: C.count() }, (_, i) => i).find((i) => C.nameOf(i) === id) + 1); C.add('aac_new', 'Aac New'); C.tick(0, 3); C.tap(RIGHT); C.tap(LEFT);
  say(C.start() !== id && !!next, 'who has moved the mark keeps it where it is');
  const bad = [];
  for (const v of [1, -1, 1000004, 2147483647, -2147483648, 77]) { C.load([v]); C.tick(0, 3); const s = C.start(); if (s !== C.nameOf(0)) bad.push(v + ' -> ' + s); }
  say(bad.length === 0, 'a save that knows no game: the first one (' + (bad[0] || 'all') + ')');
}

// ---- the words, in every state ----
const entry = (slug, title, author, tag, more) => Object.assign({ kind: 'game', slug, title, author, tag, summary: '', changelog: '', version: '1.2.0', version_code: 10200, min_runtime_version: 10000, shell: 'pocket', size_bytes: 9000,
  sha256: 'a'.repeat(64), has_icon: false, icon_size_bytes: 0, icon_sha256: 'none', official: false, pubkey: '', signature: '', cart_url: '', icon_url: '' }, more || {});
async function market(C, extra) {
  const items = B.mergeCatalogEntries(B.loadCatalogFromDir(path.join(ROOT, 'market', 'carts')), B.loadShippedCartsFromDir(path.join(ROOT, 'console', 'carts')));
  const doc = B.buildEnvelope(items.map((i) => i.entry));
  doc.carts = doc.carts.concat(extra || []);
  const store = new Map();
  const net = { on: true };
  const mk = CM.create({ M: C.M, baseUrl: 'http://127.0.0.1:1/api/v1', store: { get: (k) => (store.has(k) ? store.get(k) : null), set: (k, v) => store.set(k, v), remove: (k) => store.delete(k) },
    fetchFn: async () => { if (!net.on) throw new Error('no network'); const b = Buffer.from(JSON.stringify(doc)); return { ok: true, status: 200, headers: { get: () => String(b.length) }, arrayBuffer: async () => b.buffer.slice(b.byteOffset, b.byteOffset + b.length), body: null }; } });
  return { mk, doc, net };
}
async function words(src, say) {
  const C = await pocket(src, { online: false });
  C.tick(0, 60); C.M._ec_market_set_enabled(1); C.tick(0, 60); C.tap(LEFT, 20); C.tap(SELECT, 5);
  const extra = [entry('comet_rider', 'Comet Rider', 'moss', 'ARCADE'), entry('claims_it', 'Says It Is Ours', 'Ember Team', 'PUZZLE'), entry('exact_fit', 'A Title That Just Fits', 'kit', 'ACTION'),
    entry('big_one', 'The Longest Title There Can Be 32', 'somebody-with-a-name', 'SIMULATION', { min_runtime_version: 990000 }), entry('launcher', 'Ember Pocket', 'Ember Team', 'SYSTEM', { kind: 'bootloader' })];
  const mkt = await market(C, extra);
  await mkt.mk.refresh(); C.tick(0, 5);
  const list = mkt.mk.entries(), at = (slug) => list.findIndex((e) => e.slug === slug), rows = {};
  say(list.length > 30 && C.say(/^ALL GAMES$/), '(setup) the Market is open with ' + list.length + ' games');
  for (let i = 0; i < list.length; i++) { C.tick(0, 20); rows[list[i].slug] = C.words.slice(); if (i < list.length - 1) C.tap(DOWN, 1); }
  // the card of one game alone: it is the lower one after a step down from the one before it
  const font = loadFont(ROOT);
  const nameIn = (slug) => { for (let i = 0; i < list.length + 2; i++) C.tap(UP, 1); for (let i = 0; i < at(slug); i++) C.tap(DOWN, 1); C.tick(0, 2); const fb = C.fb(), y = at(slug) === 0 ? 30 : 65; return { read: readLine(fb, font, 38, y, fb[y * 160 + 37]), fb, y, words: C.words.slice() }; };
  const far = nameIn('big_one');
  say(/^THE LONGEST TITLE ?\.\./.test(far.read) && far.words.includes('..') && far.words.includes('TOO NEW'), 'a title that is too long ends in two dots before the plate (' + far.read + ')');
  say(Array.from({ length: 9 }, (_, r) => Array.from({ length: 6 }, (_, c) => far.fb[(far.y - 2 + r) * 160 + 154 + c])).flat().every((v) => v !== 14 && v !== 7), 'and nothing of it is left beside the card');
  const fits = nameIn('exact_fit');
  say(/^A TITLE THAT JUST FITS/.test(fits.read) && !fits.words.includes('..'), 'one that fits is whole (' + fits.read + ')');
  const own = nameIn('blaze_maze'), claims = nameIn('claims_it'), other = nameIn('comet_rider');
  say(own.words.includes('OFFICIAL') && !own.words.includes('PLAYER-MADE'), 'our games say OFFICIAL (' + own.words.filter((w) => /OFFICIAL|MADE/.test(w)).join() + ')');
  say(other.words.filter((w) => w === 'PLAYER-MADE').length === 1, 'a game from a player says so (the other card is one of ours)');
  say(claims.words.filter((w) => w === 'PLAYER-MADE').length === 1 && !claims.words.includes('OFFICIAL'), 'one that only says it is ours gets neither word: the other card alone has one (' + claims.words.filter((w) => /OFFICIAL|MADE/.test(w)).join() + ')');
  // the other lists, a game that is coming, and all that can go wrong
  for (let f = 0; f < 4; f++) { C.tap(RIGHT, 190); }
  C.tap(RIGHT); C.M._ec_market_set_state(4, 0); C.tick(0, 20); C.M._ec_market_set_progress && C.M._ec_market_set_progress(34); C.tick(0, 20);
  for (let e = 1; e <= 9; e++) { C.M._ec_market_set_state(3, e); C.tick(0, 20); say(C.say(/^A: TRY AGAIN/), 'trouble ' + e + ' says what to do (' + C.words.filter((w) => w.length > 9).slice(-2).join(' / ') + ')'); }
  C.M._ec_market_clear_entries(); for (const [s, e] of [[1, 0], [2, 0], [3, 1]]) { C.M._ec_market_set_state(s, e); C.tick(0, 20); }
  C.M._ec_market_set_latest_runtime(990000); C.M._ec_market_set_state(2, 0); C.tick(0, 600);
  C.tap(BB, 5);
  say(C.say(/^CHOOSE A GAME$/), 'B goes back to the games');
  const shop = Array.from(C.all).filter((w) => WORKSHOP.test(w));
  say(C.all.size > 50 && shop.length === 0, 'no word of the ' + C.all.size + ' is from the workshop (' + shop.slice(0, 4).join(' | ') + ')');
  say(C.hits.size === 0, 'no word lies over another, under a plate or over the edge (' + Array.from(C.hits).slice(0, 3).join('; ') + ')');
}
// a game that is started from the Market is the last one, too
async function fromMarket(src, say) {
  const C = await pocket(src);
  C.tick(0, 3); C.tap(SELECT, 5);
  const mkt = await market(C); await mkt.mk.refresh(); C.tick(0, 5);
  const list = mkt.mk.entries(), i = list.findIndex((e) => e.slug === 'ridge_run');
  for (let k = 0; k < i; k++) C.tap(DOWN, 1);
  const id = C.start(), sv = C.saves();
  C.load(sv); C.tick(0, 3);
  const again = C.start();
  say(id === 'ridge_run' && again === id, 'a game started from the Market: the menu begins on it (' + id + ', ' + again + ')');
}

async function run(fn, src, say) { try { await fn(src, say); } catch (e) { say(false, 'stopped: ' + (e && e.stack ? e.stack.split('\n').slice(0, 3).join(' ') : e)); } }
async function main() {
  for (const fn of [mark, words, fromMarket]) await run(fn, SRC, (ok, what) => check(ok, fn.name + ': ' + what));
  for (const [what, fn, src] of [
    ['the mark on the Market, as it was', mark, swap('    if (mkt_on != 0 && count > 0) { g_sel += 1; }\n', '    if (mkt_on != 0 && count > 0) { g_sel += 0; }\n')],
    ['nothing kept of a game', mark, swap('            save(0, game_key(g_sel - offset));\n', '')],
    ['the place in the list kept instead of the game', mark, swap('        if (game_key(i) == want) { g_sel = i + offset; return; }', '        if (i == want % 31) { g_sel = i + offset; return; }')],
    ['a mark that is taken away from who moved it', mark, swap('    if (g_touched != 0 || count == g_known) { return; }', '    if (count == g_known) { return; }')],
    ['the Market keeps nothing', fromMarket, swap('            save(0, market_key(ridx));\n', '')],
    ['a word from the workshop', words, swap('text("CHOOSE A GAME");', 'text("BOOTLOADER");')],
    ['a long title under the plate', words, swap('    if (end - 1 - x > room) {', '    if (false) {')],
    ['a game of a player with our star', words, swap('    let mut official: i64 = market_info(idx, 4);', '    let mut official: i64 = 1;')],
    ['a game that says it is ours called a player\'s', words, swap('                if (who == read_key()) { g_team_is[r] = 1; }\n', '')],
    ['a line that is too long', words, swap('"A: GET IT   START: GET IT + PLAY"', '"A: GET IT   START: GET IT AND PLAY IT AT ONCE"')],
  ]) {
    const bad = [];
    await run(fn, src, (ok, w) => { if (!ok) bad.push(w); });
    check(bad.length > 0 && !/^stopped/.test(bad[0]), 'control: ' + what + ' is noticed (' + (bad[0] || 'nothing failed') + ')');
  }
  console.log(checks + ' checks, ' + failures + ' failed');
  console.log('start_menu_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
}
main().catch((e) => { console.error('FAIL exception: ' + (e && e.stack ? e.stack : String(e))); process.exit(1); });
