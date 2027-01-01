// node windows_check.mjs [repo_root] : the same cart open in two real tabs of the REAL console page (index.html, app.js, two_windows.js). Whatever is typed in one
// of them must stand in the cart or in a kept project afterwards, the user is told when a text was put aside, and somebody with one window is told nothing.
//   HS=/path/to/chromium OUT=/some/dir [PORT=9571 DBG=9573] [ONLY=regexp of section names] node tools/page_check/windows_check.mjs [repo_root]
// Sections: shown (what is typed in one is shown in the other and runs there; typing goes on in turns; nothing is put aside, no line comes), both (typed in both before either
// heard of the other: one text stays, the other is kept, each window says so, Bring it back swaps them), race (both tabs write in the same millisecond, which their two processes do not
// see of each other: every text is found afterwards), files (a new file, work in two files at once, a renamed and a deleted file, a deleted file that was typed in),
// mycarts (a new cart, a new name, a deleted cart: on screen it stays, typing brings it back whole), replace (Revert, an imported cart over the one that is open),
// asleep (a tab the browser froze, a page set aside by the browser and called back), full (a full storage: nothing is written over), stuck (a page that starts while
// the other compiles; a restored stuck draft), oldpage (a tab with the page as it was before), alone (one window: reloads, files, a second cart), cost (information only).
// Controls, which must LOSE the text: the page with a two_windows.js that looks at nothing (what the page did before), in both and in race.
// No verdict hangs on a waiting time: the page is asked until it has the state, a minute at most. Its own server, its own browser with a fresh profile in OUT.
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { launch, sleep } from '../display/gl/cdp.mjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9571), DBG = +(process.env.DBG || 9573), SHOTS = process.env.SHOTS || path.join(OUT, 'shots');
fs.mkdirSync(SHOTS, { recursive: true });
const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.ember': 'text/plain' };
// the page without the look at other windows: every write goes straight to the store, as before two_windows.js
const BLIND = `window.EP.TwoWindows = { create: function (o) { return { kv: o.kv, attach: function () {}, open: function () {}, close: function () {}, settle: function () { return true; }, event: function () { return false; }, gone: function () { return ''; }, owes: function () { return false; } }; } };`;
let blind = false;
const srv = http.createServer((q, r) => {
  let u = '/';
  try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }
  const f = path.join(root, u);
  if (!(f === root || f.startsWith(root + path.sep)) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-cache' });
  r.end(blind && f.endsWith('two_windows.js') ? BLIND : fs.readFileSync(f));
}).listen(PORT, '127.0.0.1');
const SITE = 'http://127.0.0.1:' + PORT + '/web/console/', PLAIN = SITE + 'fonts.css';

let fails = 0, checks = 0;
const check = (cond, msg) => { checks++; console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; };
const NS = 'ember-pocket:v1:';
const g = await launch(path.join(OUT, '.profile'), DBG);
const ver = await (await fetch('http://127.0.0.1:' + DBG + '/json/version')).json();
const ws = new WebSocket(ver.webSocketDebuggerUrl); await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
let id = 0; const pend = new Map(), faults = [];
ws.onmessage = (m) => { const o = JSON.parse(m.data); if (o.id && pend.has(o.id)) { pend.get(o.id)(o); pend.delete(o.id); } else if (o.method === 'Runtime.exceptionThrown') faults.push(JSON.stringify(o.params.exceptionDetails).slice(0, 400)); };
const send = (method, params, sessionId) => new Promise((r) => { const i = ++id; pend.set(i, r); ws.send(JSON.stringify({ id: i, method, params: params || {}, sessionId })); });

class Tab {
  static async open(url, front) {
    const t = new Tab();
    t.target = (await send('Target.createTarget', { url: 'about:blank' })).result.targetId;
    t.s = (await send('Target.attachToTarget', { targetId: t.target, flatten: true })).result.sessionId;
    await send('Runtime.enable', {}, t.s); await send('Page.enable', {}, t.s);
    await t.inFront(front !== false);
    await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false }, t.s);
    await t.go(url);
    return t;
  }
  inFront(on) { return send('Emulation.setFocusEmulationEnabled', { enabled: on }, this.s); }   // two windows side by side: both are seen. Off: the tab is hidden while another is in front
  async ev(e) { const r = await send('Runtime.evaluate', { expression: e, returnByValue: true, awaitPromise: true }, this.s); if (!r.result) throw new Error(JSON.stringify(r.error)); if (r.result.exceptionDetails) throw new Error('eval: ' + JSON.stringify(r.result.exceptionDetails).slice(0, 300)); return r.result.result.value; }
  async until(e, ms = 60000) { const end = Date.now() + ms; for (;;) { try { if (await this.ev('!!(' + e + ')')) return true; } catch (x) { /* loading */ } if (Date.now() > end) return false; await sleep(40); } }
  async go(url) { await send('Page.navigate', { url }, this.s); await this.until("document.readyState === 'complete' && location.href !== 'about:blank'"); if (/index\.html/.test(url)) { if (!(await this.until('window.EP && EP.App && EP.App.state.loaded'))) throw new Error('the page did not start: ' + url); } }
  text() { return this.ev('EP.App.editor().getValue()'); }
  // the text on screen becomes t (everything marked and written over), or t is typed at a place (an offset, or behind a word)
  async write(t) { await this.ev('(function () { const e = EP.App.editor(); e.focus(); e.selectAll(); })()'); await send('Input.insertText', { text: t }, this.s); }
  async typeAt(at, t) { await this.ev(`(function () { const e = EP.App.editor(), a = e.ext.ta; e.focus(); const p = ${typeof at === 'number' ? at : `a.value.indexOf(${JSON.stringify(at)}) + ${at.length}`}; a.setSelectionRange(p, p); })()`); await send('Input.insertText', { text: t }, this.s); }
  shows(word) { return this.until(`EP.App.editor().getValue().indexOf(${JSON.stringify(word)}) >= 0`); }
  line() { return this.ev("(function () { const b = document.getElementById('windowLine'); return b && !b.hidden ? b.firstChild.textContent : ''; })()"); }
  says(part) { return this.until(`(function () { const b = document.getElementById('windowLine'); return b && !b.hidden && b.firstChild.textContent.indexOf(${JSON.stringify(part)}) >= 0; })()`); }
  async press(label) { const ok = await this.ev(`(function () { const b = Array.prototype.find.call(document.querySelectorAll('#windowLine button, .share-ask button, [role=dialog] button, #fileTabs button, #confirmPop button'), function (x) { return x.textContent === ${JSON.stringify(label)} && x.getClientRects().length > 0; }); if (b) b.click(); return !!b; })()`); if (!ok) throw new Error('no button ' + label); }
  // the page's clocks stand still: what is typed is stored when the window is left (leave) and not by itself, and nothing of the other window is taken over before go.
  // So two windows have typed without hearing of each other on a slow machine as well
  async hold() { await this.ev('window.__setTimeout = window.__setTimeout || window.setTimeout; window.setTimeout = function () { return 0; }; 1'); }
  leave() { return this.ev("window.dispatchEvent(new Event('blur')); 1"); }
  async go_on() { await this.ev("window.setTimeout = window.__setTimeout; window.dispatchEvent(new Event('focus')); 1"); }
  async log() { return this.ev("Array.prototype.map.call(document.querySelectorAll('#logList li'), function (l) { return l.textContent; }).join(' | ')"); }
  async session() { return JSON.parse(await this.ev('JSON.stringify(EP.App.session())')); }
  async shot(name) { const r = await send('Page.captureScreenshot', { format: 'png' }, this.s); if (r.result) fs.writeFileSync(path.join(SHOTS, name + '.png'), Buffer.from(r.result.data, 'base64')); }
  async close() { await send('Target.closeTarget', { targetId: this.target }); }
}
let tabs = [], desk = null;                                   // desk: a tab of the same site that is not the page, to look into the storage and to clear it
const open = async (query, front) => { const t = await Tab.open(SITE + 'index.html' + (query || '?cart=hello'), front); tabs.push(t); return t; };
const before = async (fn) => { blind = true; try { return await fn(); } finally { blind = false; } };   // tabs that are opened in fn get the page as it was before
const fresh = async (n, query) => {
  for (const t of tabs.splice(0)) await t.close();
  if (!desk) desk = await Tab.open(PLAIN);
  await sleep(200); await desk.ev('localStorage.clear()');
  const out = []; for (let i = 0; i < n; i++) out.push(await open(query));
  return out;
};
const stored = (key) => desk.ev(`localStorage.getItem(${JSON.stringify(NS + key)})`);
const keys = (pre) => desk.ev(`Object.keys(localStorage).filter(function (k) { return k.indexOf(${JSON.stringify(NS + pre)}) === 0; }).length`);
const anywhere = (word) => desk.ev(`Object.keys(localStorage).some(function (k) { return k.indexOf(${JSON.stringify(NS)}) === 0 && localStorage.getItem(k).indexOf(${JSON.stringify(word)}) >= 0; })`);
const inStore = async (key, word) => desk.until(`(localStorage.getItem(${JSON.stringify(NS + key)}) || '').indexOf(${JSON.stringify(word)}) >= 0`);
const game = (w) => '// ' + w + '\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() { cls(1); }\n';
const build = (t) => t.ev('EP.App.M._ec_stat(10)');
const section = async (name, fn) => { if (process.env.ONLY && !new RegExp(process.env.ONLY).test(name)) return; console.log('== ' + name); try { await fn(); } catch (e) { check(false, name + ' threw ' + String(e && e.message).slice(0, 400)); } };

await section('shown', async () => {
  const [a, b] = await fresh(2);
  const before = await build(b);
  await a.write(game('WINDOW ONE WRITES'));
  check(await b.shows('WINDOW ONE WRITES'), 'what is typed in window one is shown in window two, which nobody touched');
  check(await b.until(`EP.App.M._ec_stat(10) > ${before}`), 'and runs there');
  await b.typeAt('WRITES', ' AND TWO');
  check(await a.shows('WRITES AND TWO'), 'typing goes on in window two, on top of it, and window one shows that');
  await b.ev("(function () { const a = EP.App.editor().ext.ta, p = a.value.indexOf('cls(1)'); a.setSelectionRange(p, p); })()");
  await a.typeAt(0, '// a line above\n');
  check(await b.shows('a line above') && await b.ev("(function () { const a = EP.App.editor().ext.ta; return a.value.slice(a.selectionStart, a.selectionStart + 6); })()") === 'cls(1)', 'the caret of window two stays at its words when a line comes in above them');
  await b.ev('EP.App.editor().undo()');
  check(await b.until("EP.App.editor().getValue().indexOf('a line above') < 0") && await a.until("EP.App.editor().getValue().indexOf('a line above') < 0"), 'Undo takes it back, in both');
  check((await keys('prev:')) === 0 && !(await a.line()) && !(await b.line()), 'nothing was put aside and no line came');
  await a.typeAt('AND TWO', ' AND A LONG EVENING IN ONE'); await b.shows('LONG EVENING');
  await b.write('// everything else\n'); await inStore('draft:hello', 'everything else');
  check(await anywhere('A LONG EVENING') && /replaced here/.test(await b.log()) && !(await b.line()), 'the whole text written over in window two: a copy is kept, with a word in the Log and no line over the page');
});

// both type, then one stores and the other, which has not heard of it
const bothTyped = async (a, b, one = game('TWO HOURS IN WINDOW ONE'), two = game('A MINUTE IN WINDOW TWO')) => {
  await a.hold(); await b.hold(); await a.write(one); await b.write(two);
  await a.leave(); await inStore('draft:hello', /.*/.exec(one)[0]); await b.leave();
  await a.go_on(); await b.go_on();
};
await section('both', async () => {
  const [a, b] = await fresh(2);
  await bothTyped(a, b);
  check(await desk.until(`Object.keys(localStorage).some(function (k) { return k.indexOf('${NS}prev:') === 0; })`), 'typed in both before either heard of the other: one text is put aside');
  check(await anywhere('TWO HOURS') && await anywhere('A MINUTE'), 'both texts are there');
  const aKept = await stored('draft:hello').then((t) => t.indexOf('A MINUTE') >= 0), winner = aKept ? b : a, other = aKept ? a : b, lost = aKept ? 'TWO HOURS' : 'A MINUTE', won = aKept ? 'A MINUTE' : 'TWO HOURS';
  check(await winner.says('was also changed in another window. What was typed there is kept.'), 'the window whose text stays says so in one sentence: ' + await winner.line());
  check(await other.says('now shows what was typed in another window. What stood here is kept.') && await other.shows(won), 'the other one shows that text and says so: ' + await other.line());
  check((await keys('prev:')) === 1, 'one copy, not two');
  await other.shot('both_line');
  await other.press('Bring it back');
  check(await other.shows(lost) && await winner.shows(lost) && await inStore('draft:hello', lost), 'Bring it back: both windows show the text that was put aside');
  check(await anywhere(won), 'and the one it replaced is kept in its place');
  check(/Restore the project/.test(await winner.log()), 'the Log offers it as well');
});
await section('both, control', async () => {
  const [a, b] = await before(() => fresh(2));
  await bothTyped(a, b); await inStore('draft:hello', 'A MINUTE');
  check(!(await anywhere('TWO HOURS')) || !(await anywhere('A MINUTE')), 'control: the page that does not look loses one of the two texts');
});

// both tabs store in the same millisecond: each waits for the same moment of the clock and is then left (blur stores)
const race = async (a, b, n) => {
  const at = Date.now() + 400, go = `(function () { while (Date.now() < ${at}); const k = '${NS}draft:hello', saw = localStorage.getItem(k) || ''; window.dispatchEvent(new Event('blur')); return saw.split('\\n')[0]; })()`;
  await a.ev('clearTimeout(0)'); const [x, y] = await Promise.all([a.ev(go), b.ev(go)]);
  return x === y ? 1 : 0;
};
const races = async (a, b, count) => {
  let together = 0; const missing = [];
  for (let i = 0; i < count; i++) {
    await Promise.all([a.write(game('ONE ' + i + '.')), b.write(game('TWO ' + i + '.'))]);
    together += await race(a, b, i);
    await sleep(700);
    for (const w of ['ONE ' + i + '.', 'TWO ' + i + '.']) if (!(await anywhere(w))) missing.push(w);
  }
  return { together, missing };
};
await section('race', async () => {
  const [a, b] = await fresh(2);
  const r = await races(a, b, 8);
  check(r.missing.length === 0, 'eight times both wrote at once (' + r.together + ' times neither saw the other): every text is found afterwards ' + r.missing.join(', '));
  check((await a.text()) === (await b.text()) && (await a.text()) === (await stored('draft:hello')), 'both windows show what is stored');
});
await section('race, control', async () => {
  const [a, b] = await before(() => fresh(2));
  const r = await races(a, b, 3);
  check(r.missing.length > 0, 'control: the page that does not look loses texts: ' + r.missing.join(', '));
});

const files = async (t) => (await t.session()).order.join(',');
const newFile = async (t, name) => {
  await t.ev(`(function () { document.querySelector('#fileTabs .ft-files').click(); })()`);
  await t.press('New file'); await t.ev(`(function () { const i = document.querySelector('#fileTabs .ft-list input[type=text], #fileTabs .ft-list input:not([type])'); i.value = ${JSON.stringify(name)}; i.dispatchEvent(new Event('input', { bubbles: true })); })()`);
  await t.press('OK');
};
const rowAct = (t, name, act) => t.ev(`(function () { if (document.querySelector('#fileTabs .ft-list').hidden) document.querySelector('#fileTabs .ft-files').click(); const r = Array.prototype.find.call(document.querySelectorAll('#fileTabs .ft-row'), function (x) { return x.querySelector('.ft-pick').textContent === ${JSON.stringify(name)}; }); const b = Array.prototype.find.call(r.querySelectorAll('button'), function (x) { return x.textContent === ${JSON.stringify(act)}; }); b.click(); })()`);
const remove = async (t, name) => { await rowAct(t, name, 'Delete'); await t.ev("document.querySelector('#fileTabs .ft-list .tb-danger').click()"); };
await section('files', async () => {
  const [a, b] = await fresh(2);
  await newFile(a, 'util.ember'); await a.write('fn helper() { color(3); }\n');
  check(await b.until("EP.App.session().order.join() === 'main.ember,util.ember'") && await b.until("(EP.App.session().texts['util.ember'] || '').indexOf('color(3)') >= 0"), 'a file made in window one is in the list of window two');
  await Promise.all([a.typeAt(0, '// util one\n'), b.typeAt(0, '// main two\n')]);
  check(await a.until("EP.App.session().texts['main.ember'].indexOf('main two') >= 0") && await b.until("EP.App.session().texts['util.ember'].indexOf('util one') >= 0"), 'two files written in two windows at once: both windows have both');
  check((await keys('prev:')) === 0 && !(await a.line()) && !(await b.line()), 'nothing had to be put aside');
  await b.ev("(function () { document.querySelector('#fileTabs .ft-files').click(); })()");
  await rowAct(b, 'util.ember', 'util.ember');
  check(await b.until("EP.App.session().active === 'util.ember'"), '(window two opens that file)');
  await rowAct(a, 'util.ember', 'Rename');
  await a.ev("(function () { const i = document.querySelector('#fileTabs .ft-list input'); i.value = 'tools.ember'; i.dispatchEvent(new Event('input', { bubbles: true })); })()"); await a.press('OK');
  check(await b.until("EP.App.session().active === 'tools.ember' && EP.App.session().order.join() === 'main.ember,tools.ember'"), 'renamed in window one: window two goes on in the same text under its new name ' + await files(b));
  await b.hold(); await b.typeAt(0, '// typed in the file that goes\n');
  await remove(a, 'tools.ember'); await desk.until(`localStorage.getItem('${NS}fdraft:hello:tools.ember') === null`); await b.leave(); await b.go_on();
  check(/deleted tools.ember/.test(await a.log()), '(window one deleted it)');
  check(await inStore('fdraft:hello:tools.ember', 'the file that goes') && await b.until("EP.App.session().order.join() === 'main.ember,tools.ember'") && await b.until("EP.App.session().texts['tools.ember'].indexOf('color(3)') >= 0"), 'deleted in window one while window two typed in it: nothing that was typed is gone ' + await files(b));
  check(await a.until("EP.App.session().order.join() === 'main.ember,tools.ember'"), 'and window one has it again');
  await sleep(1200);
  await remove(a, 'tools.ember');
  check(await b.until("EP.App.session().order.join() === 'main.ember'") && await b.until("EP.App.editor().getValue().indexOf('main two') >= 0"), 'deleted when nobody types in it: gone in both, window two shows main.ember');
});

const picker = (t) => t.ev("Array.prototype.map.call(document.querySelectorAll('#cartPick option'), function (o) { return o.textContent; }).join('|')");
const importFile = async (t, project) => { await t.ev(`(function () { const d = new DataTransfer(); d.items.add(new File([${JSON.stringify(JSON.stringify(project))}], 'x.cart.json', { type: 'application/json' })); const i = document.getElementById('cartFile'); i.files = d.files; i.dispatchEvent(new Event('change', { bubbles: true })); })()`); };
const cartFile = (title, texts) => ({ format: 'ember-cart', v: 1, title, entry: 'main.ember', files: texts });
await section('mycarts', async () => {
  const [a, b] = await fresh(2);
  await importFile(a, cartFile('Night Shop', { 'main.ember': 'import "shelf.ember";\n' + game('SHOP'), 'shelf.ember': 'fn shelf() {}\n' }));
  check(await a.until("EP.App.state.cartId === 'my_night_shop'"), 'window one has a cart of its own ' + await a.ev('EP.App.state.cartId') + ' ' + (await a.log()).slice(-200));
  check(await b.until("document.querySelector('#cartPick').textContent.indexOf('Night Shop') >= 0"), 'window two lists it');
  await b.ev("(function () { const s = document.getElementById('cartPick'); s.value = 'my_night_shop'; s.dispatchEvent(new Event('change', { bubbles: true })); })()");
  check(await b.until("EP.App.state.cartId === 'my_night_shop' && EP.App.state.loaded") && await b.shows('SHOP'), 'and opens it');
  await a.ev("(function () { const r = JSON.parse(localStorage.getItem('" + NS + "mycarts')); r.carts[0].title = 'Day Shop'; localStorage.setItem('" + NS + "mycarts', JSON.stringify(r)); })()");
  check(await b.until("document.querySelector('#cartPick').textContent.indexOf('Day Shop') >= 0"), 'a new name is shown there too: ' + await picker(b));
  await a.ev("(function () { const s = document.getElementById('cartPick'); s.value = 'hello'; s.dispatchEvent(new Event('change', { bubbles: true })); })()");
  await a.until("EP.App.state.cartId === 'hello' && EP.App.state.loaded");
  // what Delete does in the store (my_carts.js remove), from window one
  const gone = () => a.ev(`EP.MyCarts.create(EP.App.store, '${NS}').remove('my_night_shop')`);
  check(await gone(), '(deleted in window one)');
  check(await b.says('was deleted in another window'), 'window two says it: ' + await b.line());
  check((await files(b)) === 'main.ember,shelf.ember' && await b.shows('SHOP'), 'and still shows the whole cart');
  await b.ev("window.dispatchEvent(new Event('blur')); window.dispatchEvent(new Event('pagehide'))");
  check((await keys('draft:my_')) + (await keys('fdraft:my_')) + (await keys('files:my_')) + (await keys('saves:local:my_')) === 0, 'looking at it does not store it again');
  await b.typeAt(0, '// one more line\n');
  check(await inStore('draft:my_night_shop', 'one more line') && await inStore('fdraft:my_night_shop:shelf.ember', 'shelf'), 'typing in it brings it back whole');
  check(await inStore('mycarts', 'my_night_shop') && await a.until("document.querySelector('#cartPick').textContent.indexOf('Shop') >= 0"), 'into the list of both windows: ' + await picker(a));
  await gone(); await b.says('was deleted in another window'); await b.press('Keep it');
  check(await inStore('draft:my_night_shop', 'one more line') && await inStore('mycarts', 'my_night_shop'), 'Keep it does the same');
});
await section('replace', async () => {
  const [a, b] = await fresh(2);
  await a.write(game('MY HELLO')); await b.shows('MY HELLO');
  await a.ev("document.getElementById('btnRevert').click()"); await a.press('Replace');
  check(await b.until("EP.App.editor().getValue().indexOf('MY HELLO') < 0") && (await stored('draft:hello')) === null, 'Revert in window one: window two shows the original as well');
  check(!(await b.line()) && !(await a.line()), 'and no line comes');
  await importFile(a, cartFile('Shop', { 'main.ember': game('SHOP ONE') })); await a.until("EP.App.state.cartId === 'my_shop'");
  await b.until("document.querySelector('#cartPick').textContent.indexOf('Shop') >= 0");
  await b.ev("(function () { const s = document.getElementById('cartPick'); s.value = 'my_shop'; s.dispatchEvent(new Event('change', { bubbles: true })); })()"); await b.shows('SHOP ONE');
  await importFile(a, cartFile('Shop', { 'main.ember': 'import "more.ember";\n' + game('SHOP TWO'), 'more.ember': 'fn more() {}\n' }));
  await a.until("Array.prototype.some.call(document.querySelectorAll('button'), function (x) { return x.textContent === 'Replace Shop'; })");
  await b.typeAt('SHOP ONE', ' AND A WORD TYPED JUST NOW');
  await a.ev("Array.prototype.find.call(document.querySelectorAll('button'), function (x) { return x.textContent === 'Replace Shop'; }).click()");
  await sleep(1500);
  check(await anywhere('A WORD TYPED JUST NOW') && await anywhere('SHOP TWO'), 'an import over the cart that window two types in: both texts are there');
  check((await a.text()) === (await b.text()), 'and both windows show the same one');
});

await section('asleep', async () => {
  const [a, b] = await fresh(2);
  await b.write(game('BEFORE THE SLEEP')); await a.shows('BEFORE THE SLEEP');
  await b.inFront(false); await send('Target.activateTarget', { targetId: a.target }); await sleep(300);
  check(await b.ev('document.hidden'), '(window two is hidden)');
  await send('Page.setWebLifecycleState', { state: 'frozen' }, b.s);
  for (let i = 0; i < 4; i++) { await a.typeAt(0, '// day ' + i + '\n'); await inStore('draft:hello', 'day ' + i); }
  await send('Page.setWebLifecycleState', { state: 'active' }, b.s); await send('Target.activateTarget', { targetId: b.target });
  check(await b.shows('day 3'), 'a tab the browser froze shows the newest text when it is looked at again');
  await b.typeAt('BEFORE THE SLEEP', ' AND AFTER'); await a.inFront(true);
  check(await inStore('draft:hello', 'AND AFTER') && await anywhere('day 3') && (await keys('prev:')) === 0 && !(await b.line()), 'typing goes on there, nothing had to be put aside, no line');
  // the page is left for another one in the same tab and called back with Back: the browser may bring the very page back that was left
  await b.ev("window.addEventListener('pageshow', function (e) { window.__back = e.persisted; }); window.__same = 1"); await send('Page.navigate', { url: PLAIN }, b.s); await sleep(400);
  await a.typeAt(0, '// while away\n'); await inStore('draft:hello', 'while away');
  await b.ev('history.back()').catch(() => 0); await sleep(500);
  check(await b.shows('while away'), 'a page that is called back with Back shows what was typed meanwhile (the very page that was left: ' + await b.ev('!!window.__back') + ')');
  check((await keys('prev:')) === 0 && !(await b.line()), 'without a word');
});

const fill = (free) => desk.ev(`(function () { let n = 0; [100000, 10000, 1000, 100].forEach(function (size) { for (;;) { try { localStorage.setItem('zfill:' + n, 'x'.repeat(size)); n++; } catch (e) { break; } } }); const k = Object.keys(localStorage).filter(function (x) { return x.indexOf('zfill:') === 0 && localStorage.getItem(x).length === 1000; }); let freed = 0; k.forEach(function (x) { if (freed < ${free}) { localStorage.removeItem(x); freed += 1000; } }); return freed; })()`);
const unfill = () => desk.ev("Object.keys(localStorage).forEach(function (k) { if (k.indexOf('zfill:') === 0) localStorage.removeItem(k); })");
await section('full', async () => {
  const [a, b] = await fresh(2);
  const long = '// ' + 'y'.repeat(6000) + '\n';
  // each window types while the other cannot hear it yet: one tab is frozen over it
  await send('Page.setWebLifecycleState', { state: 'frozen' }, b.s);
  await a.write(game('ONE, LONG') + long); await inStore('draft:hello', 'ONE, LONG');
  await fill(2000);
  await send('Page.setWebLifecycleState', { state: 'active' }, b.s);
  await b.ev("window.dispatchEvent(new Event('focus'))");
  await b.shows('ONE, LONG');
  await bothTyped(a, b, game('ONE, NEXT') + long, game('TWO, NEXT') + long);
  check(await b.until("document.getElementById('windowLine') && !document.getElementById('windowLine').hidden") || await a.until("document.getElementById('windowLine') && !document.getElementById('windowLine').hidden"), 'a full storage: a line comes: ' + (await a.line()) + ' / ' + (await b.line()));
  const held = async (w) => (await anywhere(w)) || (await a.text()).indexOf(w) >= 0 || (await b.text()).indexOf(w) >= 0;
  check(await held('ONE, NEXT') && await held('TWO, NEXT'), 'both texts are in the storage or still on screen');
  await unfill(); await a.ev("window.dispatchEvent(new Event('blur'))"); await b.ev("window.dispatchEvent(new Event('blur'))"); await sleep(600);
  check(await anywhere('ONE, NEXT') && await anywhere('TWO, NEXT'), 'when there is room again both are stored');
  await unfill();
});

await section('stuck', async () => {
  const [a] = await fresh(1);
  await a.write(game('COMPILES FOR LONG')); await inStore('draft:hello', 'COMPILES FOR LONG');
  // as if window one were compiling this very text at the moment window two starts
  await desk.ev(`localStorage.setItem('${NS}compiling', ${JSON.stringify(await a.ev("(function () { const t = new TextEncoder().encode(EP.App.editor().getValue()); return JSON.stringify({ cart: 'hello', len: t.length, hash: EP.App.fnv1a(t) }); })()"))})`);
  const b = await open();
  check(await b.shows('COMPILES FOR LONG') && await inStore('draft:hello', 'COMPILES FOR LONG') && await a.shows('COMPILES FOR LONG'), 'a page that starts while the other compiles: the text stays the cart, in both');
  // window two takes up the draft that was set aside and holds it; window one types on
  await a.write(game('TYPED IN WINDOW ONE')); await b.shows('TYPED IN WINDOW ONE');
  await b.ev("Array.prototype.find.call(document.querySelectorAll('#logList button'), function (x) { return x.textContent === 'Restore stuck draft'; }).click()");
  check(await b.shows('COMPILES FOR LONG') && /not compiled yet/.test(await b.ev("document.getElementById('statusText').textContent")), 'a restored stuck draft is held in window two');
  await a.typeAt('WINDOW ONE', ', TWICE'); await inStore('draft:hello', 'TWICE'); await sleep(800);
  check((await b.text()).indexOf('COMPILES FOR LONG') >= 0, 'typing in window one does not take it off the screen');
  await b.ev('EP.App.compile("edit")');
  check(await inStore('draft:hello', 'COMPILES FOR LONG') && await anywhere('TWICE'), 'when it is compiled it is the draft, and the text of window one is put aside');
  check(await b.says('What was typed there is kept'), 'and window two says so');
});

await section('oldpage', async () => {
  const [a] = await fresh(1);
  const c = await before(() => open());
  await a.write(game('NEW PAGE, TWO HOURS')); await inStore('draft:hello', 'TWO HOURS');
  await c.write(game('OLD PAGE, ONE LETTER')); await inStore('draft:hello', 'ONE LETTER');
  check(await a.says('What stood here is kept') && await a.shows('ONE LETTER'), 'a page from before this writes over the text: this one shows that and says that its own is kept');
  check(await anywhere('TWO HOURS'), 'and it is');
  for (let i = 0; i < 3; i++) { await c.typeAt('ONE LETTER', ' ' + i); await inStore('draft:hello', 'ONE LETTER ' + i); await sleep(300); }
  check((await keys('prev:')) === 1, 'its next words do not make a copy each');
});

await section('alone', async () => {
  const [a] = await fresh(1);
  await a.write(game('ALONE')); await inStore('draft:hello', 'ALONE');
  await a.go(SITE + 'index.html?cart=hello'); await a.shows('ALONE'); await a.typeAt('ALONE', ' AGAIN'); await inStore('draft:hello', 'ALONE AGAIN');
  await newFile(a, 'util.ember'); await a.write('fn helper() {}\n'); await inStore('fdraft:hello:util.ember', 'helper');
  await a.go(SITE + 'index.html?cart=hello'); await a.until("EP.App.session().active === 'util.ember'"); await a.write('// all new\n'); await inStore('fdraft:hello:util.ember', 'all new');
  await a.ev("(function () { const s = document.getElementById('cartPick'); s.value = 'launcher'; s.dispatchEvent(new Event('change', { bubbles: true })); })()"); await a.until("EP.App.state.cartId === 'launcher'");
  await a.ev("(function () { const s = document.getElementById('cartPick'); s.value = 'hello'; s.dispatchEvent(new Event('change', { bubbles: true })); })()"); await a.until("EP.App.state.cartId === 'hello' && EP.App.state.loaded");
  await a.ev("window.dispatchEvent(new Event('blur')); window.dispatchEvent(new Event('focus'))"); await sleep(400);
  check((await keys('prev:')) === 0 && (await a.ev("!document.getElementById('windowLine')")) && !/another window/.test(await a.log()), 'one window, reloaded, with files and two carts: nothing is put aside and nothing is said');
});

await section('cost', async () => {
  const [a] = await fresh(1);
  const r = await a.ev(`(async function () {
    const big = '// ' + 'a line of a large cart, as the largest of the shipped ones\\n// '.repeat(15000), e = EP.App.editor(), t = [], u = [];
    e.replaceAll(big, { notify: false });
    for (let i = 0; i < 12; i++) { e.replaceAll(big + i, { notify: true }); const t0 = performance.now(); window.dispatchEvent(new Event('blur')); t.push(performance.now() - t0); const t1 = performance.now(); window.dispatchEvent(new Event('blur')); u.push(performance.now() - t1); const s0 = performance.now(); localStorage.setItem('${NS}draft:hello', big + i + 'x'); localStorage.setItem('${NS}draft:hello', big + i); (window.__s = window.__s || []).push((performance.now() - s0) / 2); }
    const mid = function (x) { return x.sort(function (p, q) { return p - q; })[x.length >> 1].toFixed(1); };
    return big.length + ' characters: storing what was typed ' + mid(t) + ' ms (the browser alone needs ' + mid(window.__s) + ' ms to take the text), a look with nothing to store ' + mid(u) + ' ms'; })()`);
  console.log('info ' + r);
  check(true, 'cost (information only)');
});

check(faults.length === 0, 'no page threw an error ' + faults.slice(0, 2).join(' '));
console.log(checks + ' checks, ' + fails + ' failed');
console.log('windows_check: ' + (fails ? 'FAIL' : 'PASS'));
try { ws.close(); g.close(); } catch (e) { /* gone */ }
srv.close(); setTimeout(() => process.exit(fails ? 1 : 0), 300);
