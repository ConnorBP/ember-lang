#!/usr/bin/env node
// page_sign_test.cjs <REPO>
// The sign of a game that is coming (web/console/page_sign.js): its letters are the console's own, its bar only goes up and never to the end by itself, and a link asks for the list, the
// picture and the game at once, while a page in a frame, a page for another Market and the start menu ask for nothing. ASCII only.
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm');
const ROOT = path.resolve(process.argv[2] || path.join(__dirname, '..', '..')), CODE = fs.readFileSync(path.join(ROOT, 'web', 'console', 'page_sign.js'), 'utf8');
let checks = 0, fails = 0;
const check = (ok, what) => { checks++; if (!ok) { fails++; console.log('FAIL ' + what); } };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const LIST = { carts: [{ kind: 'game', slug: 'big_one', title: 'Big One', author: 'somebody', version_code: 3, size_bytes: 1000, has_icon: true }, { kind: 'bootloader', slug: 'boot', title: 'Boot' }] };
function page(search, o) {
  o = o || {};
  const rects = { n: 0, laid: null }, asked = [], drawn = { letters: 0 }, clock = { now: 0 }, timers = [], ctx = new Proxy({}, { get: (t, k) => (k in t ? t[k] : () => undefined), set: (t, k, v) => { t[k] = v; return true; } });
  const node = (tag) => ({ tag, style: {}, classList: { add() {} }, children: [], hidden: false, textContent: '', width: 0, height: 0, setAttribute() {}, appendChild(c) { this.children.push(c); c.parentNode = this; }, insertBefore() {}, remove() {}, addEventListener() {}, getContext: () => ctx, getBoundingClientRect: () => { rects.n++; return { width: 320, height: 288 }; } });
  const over = node('div'), win = { ...(o.observes ? { ResizeObserver: function (f) { this.observe = (e) => { rects.laid = () => f([{ target: e }]); }; } } : {}), devicePixelRatio: 2, matchMedia: () => ({ matches: false }), addEventListener() {}, removeEventListener() {} };
  const answer = (b) => ({ ok: true, status: 200, body: null, arrayBuffer: async () => new TextEncoder().encode(b).buffer, blob: async () => ({}) });
  const fetch = async (u) => { asked.push(u); if (o.down) throw new Error('down'); return answer(/index\.json$/.test(u) ? JSON.stringify(LIST) : 'x'.repeat(1000)); };
  const env = { window: win, location: { search, hash: o.hash || '' }, URLSearchParams, document: { getElementById: (i) => (i === 'ovLoading' ? over : null), createElement: node }, performance: { now: () => clock.now, getEntriesByType: () => o.files || [] }, setInterval: (f) => { timers.push(f); return timers.length; }, clearInterval: () => { timers.length = 0; },
    fetch, localStorage: { getItem: () => o.store || null }, matchMedia: win.matchMedia, createImageBitmap: async () => ({}), TextDecoder, Response: function (b) { this.body = b; this.ok = true; }, Uint8Array, Promise, JSON, Math, Object, Array, String, Number, RegExp, parseInt, isFinite, Error };
  vm.runInNewContext(CODE, env);
  return { rects, Sign: win.EP.Sign, asked, drawn, over, clock, turn: (n, ms) => { const seen = []; for (let i = 0; i < n; i++) { clock.now += ms || 50; timers.slice().forEach((f) => f()); const s = win.EP.Sign.state(); if (s) seen.push(s.shown); } return seen; } };
}
(async () => {
  const inc = fs.readFileSync(path.join(ROOT, 'console', 'core', 'console_font.inc'), 'utf8').match(/0x[0-9a-fA-F]{4}/g).map((x) => x.slice(2).toLowerCase()).join('');
  const P = page('?market_cart=big_one');
  check(P.Sign.FONT === inc && inc.length === 380, 'the letters are those of the console (console/core/console_font.inc)');
  await sleep(20);
  check(P.asked.join() === '/api/v1/index.json,/api/v1/carts/big_one/icon.bmp?v=3,/api/v1/carts/big_one/cart.ember', 'a link asks for the list, then the picture and the game, before the program is there: ' + P.asked.join(' '));
  const st = P.Sign.state(); check(st.title === 'Big One' && st.by === 'somebody', 'the sign has the name and the author of the list ' + JSON.stringify(st));
  check(P.Sign.take('/api/v1/index.json') && !P.Sign.take('/api/v1/index.json') && P.Sign.take('/api/v1/carts/big_one/cart.ember') && P.Sign.take('/api/v1/carts/other/cart.ember') === null, 'each early answer is handed out once, and only for its own address');
  const up = P.turn(400); check(up.every((v, i) => i === 0 || v >= up[i - 1]) && up[up.length - 1] < 1, 'the bar only goes up and does not reach the end by itself (' + up[up.length - 1].toFixed(3) + ')');
  P.Sign.come(); const end = P.turn(3000); check(end[end.length - 1] > 0.94 && end[end.length - 1] < 1, 'with everything here it creeps on, and still not to the end (' + end[end.length - 1].toFixed(3) + ')');
  P.Sign.end(); check(P.Sign.state() === null, 'the game is there: the sign is gone');
  const Q = page('?cart=big_one'); await sleep(20); check(Q.asked.join() === '/api/v1/index.json,/api/v1/carts/big_one/icon.bmp?v=3', '?cart= may be a game of the page: its text is not asked for here: ' + Q.asked.join(' '));
  for (const [q, why] of [['', 'the page without a link'], ['?cart=launcher', 'the start menu'], ['?market_cart=big_one&embed=1', 'a frame'], ['?market_cart=big_one&market=https%3A%2F%2Felse.example', 'another Market'], ['?market_cart=Not%20One', 'a name that can be none']]) { const N = page(q); await sleep(10); check(N.asked.length === 0, why + ' asks for nothing here: ' + N.asked.join(' ')); }
  const H = page('?market_cart=big_one', { store: JSON.stringify({ big_one: { version_code: 3 } }) }); await sleep(20); check(!H.asked.some((u) => /cart\.ember/.test(u)), 'a game this browser has in this version does not come again');
  const old = page('?market_cart=big_one', { store: JSON.stringify({ big_one: { version_code: 2 } }) }); await sleep(20); check(old.asked.some((u) => /cart\.ember/.test(u)), 'control: an older one does');
  const D = page('?market_cart=big_one', { down: true }); await sleep(20); let said = ''; try { await D.Sign.take('/api/v1/index.json'); } catch (e) { said = String(e.message); } check(said === 'down' && D.Sign.state().title === 'Big One', 'without a Market the name comes from the address, and whoever takes the answer gets the failure');
  const B = page(''); B.Sign.show({ title: 'Own', size: 0 }); const slow = B.turn(200); check(slow[20] > 0 && slow.every((v, i) => i === 0 || v >= slow[i - 1]) && slow[slow.length - 1] < 0.9, 'where nothing tells how far it is, the bar goes on by time and stops short of the end (' + slow[slow.length - 1].toFixed(2) + ')');
  { // the sign never makes the browser lay out the page: while the scripts are being read that can stop the page for good. It takes its size when the browser has laid it out by itself
    const R = page('?market_cart=big_one', { observes: true }); R.turn(40); const sign = R.over.children[1].children[0];
    check(R.rects.n === 0 && typeof R.rects.laid === 'function' && !sign.style.width, 'forty turns of the sign ask for no layout (' + R.rects.n + ')');
    R.rects.laid(); check(R.rects.n === 1 && sign.style.width === '320px' && sign.style.height === '288px', 'when the page has been laid out the sign lies where the picture will be (' + sign.style.width + ')');
    R.over.hidden = true; R.rects.laid(); check(sign.style.width === '320px', 'and a sign that is put away keeps its size');
    const O = page('?market_cart=big_one'); O.turn(3); check(O.rects.n === 3 && O.over.children[1].children[0].style.width === '320px', 'control: a browser that cannot tell is asked at each turn, as before');
  }
  console.log(checks + ' checks, ' + fails + ' failed'); console.log('page_sign_test: ' + (fails ? 'FAIL' : 'PASS')); process.exit(fails ? 1 : 0);
})();
