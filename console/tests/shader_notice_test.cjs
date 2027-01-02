#!/usr/bin/env node
// shader_notice_test.cjs [REPO]: what web/console/shader.js says about the guard (EPS.Pace.notice, EPS.notices): one plain text for each cause, and none for a good run; and what it takes from a console
// module of another version (EPS.farAsk).
// The page shows them (tools/page_check/guard_check.mjs forces each cause in a browser).
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm');
const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
let checks = 0, fails = 0;
const check = (c, m) => { checks++; console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) fails++; };
const ctx = vm.createContext({ window: {}, console, Object, Math, Date, Array, JSON, String, Number, Error, Set, Map, Promise, performance: { now: () => 0 } });
ctx.window.window = ctx.window; ctx.self = ctx.window;
vm.runInContext(fs.readFileSync(path.join(REPO, 'web', 'console', 'shader.js'), 'utf8'), ctx, { filename: 'shader.js' });
const EPS = ctx.window.EPS || ctx.EPS;
check(!!EPS && !!EPS.Pace && !!EPS.notices, 'shader.js gives EPS.Pace and EPS.notices');
const N = EPS.notices;
check(['stopped', 'context', 'slow', 'refused'].every((k) => typeof N[k] === 'string' && N[k].length > 30 && N[k].length < 200 && /^[\x20-\x7e]*$/.test(N[k])), 'one plain text for each cause, short and ASCII');
check(new Set(Object.values(N)).size === 4, 'the four texts are different');
check(!/chip/.test(N.refused), 'a shader that could not be built: the text does not blame the chip (it can be our own doing; the Log has the reason)');
{ const p = EPS.Pace(); p.start(true, false); for (let i = 0; i < 200; i++) p.picture(5, i * 16); check(p.notice() === '', 'a good run says nothing'); }
{ const p = EPS.Pace(); p.start(false, true); check(p.notice() === 'stopped', 'a locked start (the record of a run that stopped the device) says stopped'); }
{ const p = EPS.Pace(); p.start(true, false); p.contextLost(); check(p.notice() === '', 'one lost context says nothing'); p.contextLost(); check(p.notice() === 'context', 'a second lost context says context'); }
{ const p = EPS.Pace(); p.start(false, false); for (let i = 0; i < 20; i++) p.picture(80, i * 80); check(p.notice() === 'slow', 'pictures that stay slow say slow'); }
{ const p = EPS.Pace(); p.start(false, false); p.picture(5000, 0); p.picture(5000, 10); check(p.off() && p.notice() === 'slow', 'a cart given up for taking seconds says slow'); }
{ const p = EPS.Pace(); p.start(false, false); for (let i = 0; i < 8; i++) p.picture(80, i * 80); const l = p.level(); check(l > 0 && p.notice() === 'slow', 'slow with a coarser level'); for (let i = 0; i < 400; i++) p.picture(5, 700 + i * 16); check(p.notice() === '', 'a run that recovers says nothing again'); }
{ // TRY AGAIN: the guard forgets the cart and the run starts new
  const store = {}, st = { getItem: (k) => (k in store ? store[k] : null), setItem: (k, v) => { store[k] = String(v); }, removeItem: (k) => { delete store[k]; } };
  const g = EPS.Guard(st, 't.'); g.lock('k1'); check(g.locked('k1'), 'a lock holds');
  g.tryAgain('k1'); check(!g.locked('k1'), 'TRY AGAIN lifts it');
}
{ // CARRY ON: the cause is not shown again over the same game (a note that came back would hide the screen of a slow device for ever), and it is logged once
  check(typeof EPS.NoticeGate === 'function', 'shader.js gives EPS.NoticeGate');
  const g = EPS.NoticeGate();
  const a = g.look('cart1', 'slow');
  check(a.show === true && a.log === true, 'a cause is shown and logged the first time');
  const b = g.look('cart1', 'slow');
  check(b.show === true && b.log === false, 'shown again while nobody answered (after TRY AGAIN, or pictures that went fast and slow again), logged once only');
  g.carryOn('cart1', 'slow');
  check(g.look('cart1', 'slow').show === false, 'after CARRY ON the same cause stays away from that game');
  const c = g.look('cart1', 'stopped');
  check(c.show === true && c.log === true, 'another cause is still told');
  check(g.look('cart1', '').show === false && g.look('cart1', 'nosuch').show === false && g.look('cart1', 'constructor').show === false, 'nothing to say: nothing shown');
  const d = g.look('cart2', 'slow');
  check(d.show === true && d.log === true, 'another game is told afresh');
  g.carryOn('cart2', '');
  check(g.look('cart2', 'slow').show === true, 'CARRY ON without a cause silences nothing');
}
{ // the far map from a module of this version and from an older one that a browser still holds (two bytes a cell, whole rows, no ec_far_rects): the page does without, and the browser's console is told once
  const W = 256, ROWS = 288, said = [];
  ctx.console = { log() {}, error() {}, warn: (m) => said.push(String(m)) };
  ctx.Int32Array = Int32Array; ctx.Uint8Array = Uint8Array;
  const mod = (cell, rects) => { const heap = new ArrayBuffer(4096 + W * ROWS * 4); const M = { HEAPU8: new Uint8Array(heap), HEAP32: new Int32Array(heap), _ec_far_data: () => 4096, _ec_far_info: (w) => (w === 1 ? 77 : W * ROWS * cell) };
    if (rects) { M._ec_far_rects = (seen) => (seen === 77 ? 0 : (seen === 5 ? -1 : 2)); M._ec_far_rect_data = () => { M.HEAP32.set([3, 4, 1, 256, 0, 9, 256, 1], 16); return 64; }; }
    else M._ec_far_rows = (seen, which) => (seen === 77 ? 0 : (which === 0 ? 12 : 5));
    return M; };
  check(typeof EPS.farAsk === 'function', 'shader.js gives EPS.farAsk');
  const now = mod(4, true), old = mod(2, false);
  let f = EPS.farAsk(now, 60);
  check(f.cell === 4 && f.data.length === W * ROWS * 4 && f.stamp === 77 && f.n === 2 && Array.from(f.rects).join() === '3,4,1,256,0,9,256,1', 'this version: four bytes a cell and the rectangles');
  check(EPS.farAsk(now, 5).n === -1 && EPS.farAsk(now, 77).n === 0, 'this version: the whole map for a stamp too old, nothing for the present one');
  check(said.length === 0, 'this version: nothing is said');
  f = EPS.farAsk(old, 60);
  check(f.cell === 2 && f.data.length === W * ROWS * 2 && f.n === 1 && Array.from(f.rects).join() === '0,12,256,5', 'an older module: two bytes a cell and its rows as one rectangle');
  check(EPS.farAsk(old, 77).n === 0, 'an older module: nothing for the present stamp');
  check(said.length === 1 && /older console module/.test(said[0]) && /^[\x20-\x7e]*$/.test(said[0]), 'an older module: the browser\'s console is told once, in plain words');
}
console.log(checks + ' checks, ' + fails + ' failed');
console.log('shader_notice_test: ' + (fails ? 'FAIL' : 'PASS'));
process.exit(fails ? 1 : 0);
