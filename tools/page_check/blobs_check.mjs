// blobs_check.mjs [repo]: big saves (blob_save) in the real page. Serves web/console on 127.0.0.1, opens the page in a headless Chromium (HS = the browser) in
// real time and checks that a cart which saves all the time writes about once a second for a slot, and that the newest save is there again whichever way the
// player leaves within that second: a reload, closing the tab, another cart and back, a restart of the same cart.
// Controls: without the pacing the same cart writes on nearly every tick; without the leave events the save of the last moment is lost on closing.
// The save of the last moment (web/console/blob_leave.js): the page is given a store whose write at the moment of leaving is dropped on purpose (the transaction is aborted, so no
// answer comes), and the newest save must still be there after a reload, after closing the tab, after changing the game and after a restart; an old entry in localStorage must
// not overtake a newer save, a deleted one or an imported one; a damaged entry is dropped; a full localStorage changes nothing. Controls: without blob_leave.js the dropped save is gone;
// by the number alone an old entry overtakes an imported save, and the save another tab made later; and a text typed last has room beside the entries. No verdict here depends on a waiting time: the page is asked for its state until it has it.
// Never the user's browser: its own profile in OUT. Nothing is deleted recursively. EMBER_WEB_MODULE_DIR: take the wasm modules from there.
if (typeof WebSocket === 'undefined') {
  const { spawnSync } = await import('node:child_process');
  const again = spawnSync(process.execPath, ['--experimental-websocket', ...process.argv.slice(1)], { stdio: 'inherit' });
  process.exit(again.status === null ? 1 : again.status);
}
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { execFileSync } from 'node:child_process';
import { launch, sleep } from '../display/gl/cdp.mjs';
import tidy from '../test_tmp/tidy.cjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT ? path.resolve(process.env.OUT) : tidy.mk('ember_blobs_page.');
fs.mkdirSync(OUT, { recursive: true });
const PORT = +(process.env.PORT || 9885), DBG = +(process.env.DBG || 9887);
const MODULE_DIR = process.env.EMBER_WEB_MODULE_DIR ? path.resolve(process.env.EMBER_WEB_MODULE_DIR) : '';
if (!process.env.HS) { console.log('SKIP: no browser (HS)'); process.exit(process.env.EMBER_REQUIRE_REGIONS === '1' ? 1 : 0); }
let fails = 0;
const T0 = Date.now(), STAMP = () => (process.env.PROGRESS ? '[' + Math.round((Date.now() - T0) / 1000) + ' s] ' : '');
let lastSaid = '';
const watchdog = setTimeout(() => { console.log('FAIL the check did not end in ' + (+process.env.WATCHDOG_S || 500) + ' seconds; the last thing it said: ' + lastSaid); process.exit(1); }, 1000 * (+process.env.WATCHDOG_S || 500));
watchdog.unref();
const check = (ok, what) => { lastSaid = what; if (!ok) fails++; console.log(STAMP() + (ok ? 'ok   ' : 'FAIL ') + what); return ok; };
const control = (caught, what) => { if (!caught) fails++; console.log(STAMP() + 'control ' + what + ': ' + (caught ? 'caught' : 'NOT CAUGHT')); };

// the cart: B (bit 32) adds one and saves, LEFT (bit 1) adds a hundred and saves, A (bit 16) adds one and saves on every tick, DOWN (bit 8) makes it save a thousand more as soon as it is asked to leave, and not before; slot 40 shows the number, slot 41 that the stored one was read
const MARK = 'blob page check cart';
const SRC = `// ${MARK}
global buf: u8[4];
global v: i64 = 0;
global up: i64 = 0;
global arm: i64 = 0;
fn put() {
    v += 1;
    buf[0] = (v & 255) as u8; buf[1] = ((v >> 8) & 255) as u8; buf[2] = ((v >> 16) & 255) as u8; buf[3] = 77;
    let a: u8[] = buf[..];
    blob_save(a, 4 * 16);
}
@on_tick
fn tick() {
    if (up == 0) {
        up = 1;
        let a: u8[] = buf[..];
        let n: i64 = blob_load(a, 0);
        if (n == 4) { v = (buf[0] as i64) + (buf[1] as i64) * 256 + (buf[2] as i64) * 65536; }
    }
    if (btnp(0)) { v += 99; put(); }
    if (btnp(3)) { arm = 1; }
    if (arm != 0 && leaving() != 0) { arm = 0; v += 999; put(); }
    if (btn(4) || btnp(5)) { put(); }
    cls(1);
    save(40, v);
    save(41, up);
}
`;
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.png': 'image/png', '.svg': 'image/svg+xml', '.webmanifest': 'application/manifest+json' };
let APP_PATCH = null;   // a control: [[from, to], ...] of the text of app.js as it is served
const BY_NUMBER = ['const d = BL.decide(x[1], got[x[0]].best);', "const d = x[1].counter > (got[x[0]].best ? got[x[0]].best.counter : 0) ? 'use' : 'drop';"];   // the rule without the line: the higher number is taken
const site = path.join(OUT, 'site');   // the page as it is published
execFileSync('bash', [path.join(root, 'tools', 'stage_console_site.sh'), root, site], { stdio: 'ignore' });
if (MODULE_DIR) fs.copyFileSync(path.join(MODULE_DIR, 'ember_console.js'), path.join(site, 'ember_console.js'));
http.createServer((q, r) => {
  let u = '/'; try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }
  const f = path.join(site, u === '/' ? '/index.html' : u);
  if (!f.startsWith(site + path.sep) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end('not here'); return; }
  r.writeHead(200, { 'content-type': TYPES[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  let body = fs.readFileSync(f);
  if (APP_PATCH && /\/app\.js$/.test(f)) { let t = body.toString('utf8'); for (const [from, to] of APP_PATCH) { if (t.split(from).length !== 2) { console.log('FAIL the control patch does not fit app.js: ' + from); process.exit(1); } t = t.replace(from, () => to); } body = Buffer.from(t); }
  r.end(body);
}).listen(PORT, '127.0.0.1');
const BASE = 'http://127.0.0.1:' + PORT + '/index.html';

const A = await launch(path.join(OUT, 'profile'), DBG, ['--headless=new', '--no-sandbox', '--disable-dev-shm-usage', '--disable-gpu']);
async function attach(wsUrl, id) {
  const ws = new WebSocket(wsUrl);
  await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
  let n = 0; const pend = new Map();
  ws.onmessage = (m) => { const d = JSON.parse(m.data); if (d.id && pend.has(d.id)) { pend.get(d.id)(d); pend.delete(d.id); } };
  const send = (method, params = {}) => new Promise((r, j) => { const i = ++n; const t = setTimeout(() => { pend.delete(i); j(new Error(method + ' got no answer')); }, 60000); pend.set(i, (d) => { clearTimeout(t); r(d); }); ws.send(JSON.stringify({ id: i, method, params })); }); // CDP RPC timeout guard
  const ev = async (expression) => { const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true }); if (r.result && r.result.exceptionDetails) throw new Error('eval: ' + JSON.stringify(r.result.exceptionDetails).slice(0, 300)); return r.result && r.result.result ? r.result.result.value : undefined; };
  await send('Page.enable'); await send('Runtime.enable');
  return { id, send, ev, close: () => { try { ws.close(); } catch (e) { /* gone */ } } };
}
const COUNT = '(function(){ window.__puts=0; window.__lastSaved=0; ["put","add"].forEach(function(n){ var p=IDBObjectStore.prototype[n]; IDBObjectStore.prototype[n]=function(v,k){ if(String(k).indexOf("blob:")>=0){ window.__puts++; var val=v&&v.bytes&&v.bytes.length>=3?v.bytes[0]+v.bytes[1]*256+v.bytes[2]*65536:-1; var req=p.apply(this,arguments); if(val>=0&&req&&req.transaction) req.transaction.addEventListener("complete",function(){ if(val>window.__lastSaved) window.__lastSaved=val; }); return req; } return p.apply(this,arguments); }; }); })();';
const NO_PACE = 'Object.defineProperty(window,"EmberBlobPacer",{get:function(){return undefined;},set:function(){}});';
const NO_LEAVE = '(function(){ var a=window.addEventListener, b=document.addEventListener; window.addEventListener=function(t){ if(t==="pagehide") return; return a.apply(window,arguments); }; document.addEventListener=function(t){ if(t==="visibilitychange") return; return b.apply(document,arguments); }; })();';
async function openTab(before) {
  const r = await A.send('Target.createTarget', { url: 'about:blank' });
  const id = r.result.targetId;
  let t = null;
  for (let i = 0; i < 50 && !t; i++) { const list = await (await fetch('http://127.0.0.1:' + DBG + '/json/list')).json(); t = list.find((x) => x.id === id); if (!t) await sleep(100); }
  const c = await attach(t.webSocketDebuggerUrl, id);
  if (APP_PATCH) { await c.send('Network.enable'); await c.send('Network.setBypassServiceWorker', { bypass: true }); }   // (a control serves a changed app.js: the worker's old copy must not answer; every other case drives the page as it is published)
  await c.send('Page.addScriptToEvaluateOnNewDocument', { source: COUNT + (before || '') });
  await c.send('Page.navigate', { url: BASE });
  return c;
}
async function closeTab(c) {
  c.close();
  await A.send('Target.closeTarget', { targetId: c.id });
  for (let i = 0; i < 50; i++) {
    const list = await (await fetch('http://127.0.0.1:' + DBG + '/json/list')).json();
    if (!list.some((x) => x.id === c.id)) break;
    await sleep(50);
  }
}
async function wait(c, expr, ms = 60000) { for (let t = 0; t < ms; t += 50) { try { if (await c.ev('!!(' + expr + ')')) return true; } catch (e) { /* loading */ } await sleep(50); } return false; }
const slot = (c, i) => c.ev('(function(){var M=EP.App.M; return M.HEAP32[(M._ec_saves()>>2)+' + i + '];})()');
const pick = (c, id) => c.ev('(function(){ var s=document.getElementById("cartPick"); s.value=' + JSON.stringify(id) + '; s.dispatchEvent(new Event("change",{bubbles:true})); })()');
const PAGE_UP = 'window.EP && EP.App && EP.App.state && EP.App.state.loaded && EP.App.M && typeof EP.App.M._ec_blob_pending === "function"';
// the cart's own number, read from the store by its first tick (EP.App.step ticks whatever happens; the page's own loop waits for the saves, so this does too)
// a reload of the page, and the cart in it again: waits for the new document (a page that is still the old one answers the same questions)
async function reload(c) {
  const prev = await c.ev('performance.timeOrigin');
  await c.send('Page.reload');
  await wait(c, 'performance.timeOrigin !== ' + JSON.stringify(prev) + ' && ' + PAGE_UP, 60000);
  await cartIn(c);
}
async function number(c) {
  await c.ev('(function(){var M=EP.App.M; M.HEAP32[(M._ec_saves()>>2)+41] = 0; M.HEAP32[(M._ec_saves()>>2)+40] = -1;})()');
  for (let i = 0; i < 600; i++) { await c.ev('EP.App.state.waitsForSaves ? 0 : EP.App.step(0, 2)'); await sleep(50); if ((await slot(c, 41)) === 1) return slot(c, 40); }
  return -1;
}
async function start(before, label) {
  const c = await openTab(before);
  const up = await wait(c, PAGE_UP);
  if (!up) console.log('  .. the page that did not come up: ' + await c.ev('JSON.stringify([location.href, document.readyState, typeof window.EP, window.EP && EP.App ? [!!EP.App.M, EP.App.state && [EP.App.state.loaded, EP.App.state.crashed, EP.App.state.cartId, EP.App.state.waitsForSaves]] : 0, !!(navigator.serviceWorker && navigator.serviceWorker.controller), document.body ? document.body.innerText.slice(0, 200) : 0, performance.getEntriesByType("resource").filter(function (r) { return !r.responseEnd; }).map(function (r) { return r.name; }).slice(0, 8)])').catch((e) => String(e)));
  check(up, 'the page is up (' + label + ')');
  await cartIn(c);
  return c;
}
async function cartIn(c) {
  if (!(await c.ev('EP.App.editor().getValue().indexOf(' + JSON.stringify(MARK) + ') >= 0'))) {
    await pick(c, 'hello');
    await wait(c, 'EP.App.state.loaded && EP.App.state.cartId === "hello"', 30000);
    if (!(await c.ev('EP.App.editor().getValue().indexOf(' + JSON.stringify(MARK) + ') >= 0'))) {
      await c.ev('(function(){ var e=EP.App.editor(); e.focus(); e.selectAll(); })()');
      await c.send('Input.insertText', { text: SRC });
      await wait(c, 'EP.App.editor().getValue().indexOf(' + JSON.stringify(MARK) + ') >= 0', 10000);
      await c.ev("EP.App.compile('reset')");
    }
  }
  await wait(c, 'EP.App.state.loaded && EP.App.editor().getValue().indexOf(' + JSON.stringify(MARK) + ') >= 0');
  check((await number(c)) >= 0, 'the small cart runs');
}
// Three saves in a few ticks and nothing after them: the first is written at once, the others have to wait for their second. Then away, at once.
async function saveThree(c) { await c.ev('(function(){ EP.App.step(32,1); EP.App.step(0,1); EP.App.step(32,1); EP.App.step(0,1); EP.App.step(32,1); EP.App.step(0,1); })()'); return slot(c, 40); }

// 1. the pace
let t = await start('', 'first visit');
let have = await number(t);
// 5 s real-time write-rate measurement window
const rate = async (c) => { const p0 = await c.ev('window.__puts'); const t0 = Date.now(); let n = 0; while (Date.now() - t0 < 5000) { await c.ev('EP.App.step(16, 1)'); n++; await sleep(12); } return { puts: (await c.ev('window.__puts')) - p0, ticks: n }; };
let r = await rate(t);
check(r.puts >= 3 && r.puts <= 8, 'a cart that saves on every tick: ' + r.puts + ' writes in 5 seconds (' + r.ticks + ' saves)');
have = await slot(t, 40);
await wait(t, 'EP.App.M._ec_blob_pending(0) === 0 && window.__lastSaved >= ' + have, 5000);
await closeTab(t);
t = await start('', 'second visit');
let now = await number(t);
check(now >= have, 'the last of them is there in a new tab (' + now + ' against ' + have + ')');

// 2. away within the second, each way
async function via(name, leave) {
  // Let EmberBlobPacer's 1 s slot cooldown expire so save 1 writes at once and saves 2-3 wait pending for the leave event
  await sleep(1300);
  const was = await slot(t, 40), want = await saveThree(t);
  check(want === was + 3, name + ': three saves were made');
  await leave();
  const got = await number(t);
  // The leaving page hands its last save over in its last moment; on a busy machine the new page can have asked the store before it is in. Late is not lost
  // (and the page never writes over a newer save it has not seen): so a page that is opened after that must have it.
  let then = got;
  for (let i = 0; i < 3 && then !== want; i++) { await closeTab(t); t = await start('', name + ', looked at again'); then = await number(t); }
  check(then === want, name + ': the newest save is there (' + got + ' against ' + want + (then === got ? '' : ', and ' + then + ' for the next page: it came in a moment after the new page had asked') + ')');
}
await via('a reload', async () => {
  const prevOrigin = await t.ev('performance.timeOrigin');
  await t.send('Page.reload');
  await wait(t, 'performance.timeOrigin !== ' + JSON.stringify(prevOrigin) + ' && ' + PAGE_UP, 60000);
  await cartIn(t);
});
await via('closing the tab', async () => { await closeTab(t); t = await start('', 'after closing'); });
await via('another cart and back', async () => {
  await t.ev('(function(){ var s=document.getElementById("cartPick"); s.value="launcher"; s.dispatchEvent(new Event("change",{bubbles:true})); })()');
  await wait(t, 'EP.App.state.loaded && EP.App.state.cartId === "launcher"', 30000);
  await cartIn(t);
});
await via('a restart of the same cart', async () => {
  const prevTicks = await t.ev('EP.App.M._ec_stat(0)');
  await t.ev("EP.App.compile('reset')");
  await wait(t, 'EP.App.state.loaded && EP.App.M._ec_stat(0) > 0 && EP.App.M._ec_stat(0) < ' + prevTicks, 30000);
});

// 2b. a game that saves only when it is asked (leaving()): another game picked from the list, and a restart, ask it as a closed tab does
const ASKED = ['    endOfGame();\n    cartId = c.id;', '    cartId = c.id;'], ASKED_RESET = ['if (flags & 1) endOfGame();', ''];   // (the controls: the page of before)
async function asked(name, leave) {
  await sleep(1300);
  const was = await slot(t, 40);
  await t.ev('(function(){ EP.App.step(8,1); EP.App.step(0,1); })()');
  const before = await slot(t, 40);
  await leave();
  let got = await number(t);
  for (let i = 0; i < 3 && got === was; i++) { await closeTab(t); t = await start('', name + ', looked at again'); got = await number(t); }   // (late is not lost, as above)
  return { ok: before === was && got === was + 1000, was, before, got };
}
const toLauncher = async () => { await pick(t, 'launcher'); await wait(t, 'EP.App.state.loaded && EP.App.state.cartId === "launcher"', 30000); await cartIn(t); };
const restart = async () => { const prevTicks = await t.ev('EP.App.M._ec_stat(0)'); await t.ev("EP.App.compile('reset')"); await wait(t, 'EP.App.state.loaded && EP.App.M._ec_stat(0) > 0 && EP.App.M._ec_stat(0) < ' + prevTicks, 30000); };
for (const [name, leave] of [['another game from the list', toLauncher], ['a restart', restart]]) {
  const a = await asked(name, leave);
  check(a.ok, name + ': the game on screen is asked to save first (' + a.was + ', then ' + a.got + ')');
}
await closeTab(t);
for (const [name, leave, patch] of [['another game from the list', toLauncher, ASKED], ['a restart', restart, ASKED_RESET]]) {
  APP_PATCH = [patch]; t = await start('', 'control: nobody is asked at ' + name); await number(t);
  const a = await asked(name, leave);
  control(!a.ok && a.got === a.was, 'a page that does not ask at ' + name + ' keeps the save of before (' + a.was + ', then ' + a.got + ')');
  APP_PATCH = null; await closeTab(t);
}

// 3. the controls
t = await start(NO_PACE, 'control: no pacing');
r = await rate(t);
control(r.puts > 20, 'without the pacing the cart writes far more often (' + r.puts + ' writes in 5 seconds, ' + r.ticks + ' saves)');
await closeTab(t);
t = await start(NO_LEAVE, 'control: no leave events');
// Let EmberBlobPacer's 1 s slot cooldown expire so save 1 writes at once and saves 2-3 are held pending
await number(t); await sleep(1300);
const lost = await saveThree(t);
await closeTab(t);
t = await start('', 'after the control');
now = await number(t);
control(now !== lost, 'without the leave events the save of the last moment is gone after closing the tab (' + now + ' against ' + lost + ')');
await closeTab(t);

// 4. the save of the last moment (localStorage): the store drops the write of the moment of leaving
const DROP = '(function(){ window.__drop=false; window.__dropped=0; ["put","add"].forEach(function(n){ var p=IDBObjectStore.prototype[n]; IDBObjectStore.prototype[n]=function(v,k){ if(window.__drop && String(k).indexOf("blob:")>=0 && String(k).indexOf(":reg:")<0){ window.__dropped++; try{ this.transaction.abort(); }catch(e){} return {}; } return p.apply(this,arguments); }; }); var on=function(){ window.__drop=true; }; window.addEventListener("pagehide",on,true); document.addEventListener("visibilitychange",function(){ if(document.visibilityState==="hidden") on(); },true); })();';
const NO_LS = 'Object.defineProperty(window,"EmberBlobLeave",{get:function(){return undefined;},set:function(){}});';
const FULL = '(function(){ var s=Storage.prototype.setItem; Storage.prototype.setItem=function(k,v){ if(String(k).indexOf(":ls:")>=0){ window.__refused=(window.__refused||0)+1; var e=new Error("full"); e.name="QuotaExceededError"; throw e; } return s.apply(this,arguments); }; })();';
const LSKEY = 'ember-pocket:v1:blob:hello:ls:0', IDBKEY = 'ember-pocket:v1:blob:hello:0';
const bytesOf = (n) => '[' + [n & 255, (n >> 8) & 255, (n >> 16) & 255, 77].join(',') + ']';
// the record of a copy in the store: { counter, n } (n: the cart's number in it), null when there is none
const IDBGET = (key) => 'new Promise(function(res){var r=indexedDB.open("ember-pocket-blobs",1);r.onsuccess=function(){var g=r.result.transaction("b","readonly").objectStore("b").get(' + JSON.stringify(key) + ');g.onsuccess=function(){var v=g.result;res(v?{counter:v.counter,len:v.bytes.length,n:v.bytes.length>=3?v.bytes[0]+v.bytes[1]*256+v.bytes[2]*65536:-1}:null);};g.onerror=function(){res("err");};};r.onerror=function(){res("err");};})';
async function newest(c) { const a = await c.ev(IDBGET(IDBKEY + 'a')), b = await c.ev(IDBGET(IDBKEY + 'b')); return [a, b].filter((x) => x && x !== 'err').sort((x, y) => y.counter - x.counter)[0] || null; }
// the store is set (both copies, or one) to what a test needs
const IDBSET = (key, counter, arr) => 'new Promise(function(res){var u=Uint8Array.from(' + arr + ');var r=indexedDB.open("ember-pocket-blobs",1);r.onsuccess=function(){var tx=r.result.transaction("b","readwrite");tx.objectStore("b").put({counter:' + counter + ',crc:EmberBlobLeave.crc32(u),bytes:u},' + JSON.stringify(key) + ');tx.oncomplete=function(){res(true);};tx.onerror=tx.onabort=function(){res(false);};};})';
const IDBDEL = (key) => 'new Promise(function(res){var r=indexedDB.open("ember-pocket-blobs",1);r.onsuccess=function(){var tx=r.result.transaction("b","readwrite");tx.objectStore("b").delete(' + JSON.stringify(key) + ');tx.oncomplete=function(){res(true);};};})';
// an entry of the last moment that follows what the store holds now (its line names that save), or the line given
const plant = (c, counter, arr, line) => c.ev('new Promise(function(res){var r=indexedDB.open("ember-pocket-blobs",1);r.onsuccess=function(){var os=r.result.transaction("b","readonly").objectStore("b"),got=[];["a","b"].forEach(function(k){os.get(' + JSON.stringify(IDBKEY) + '+k).onsuccess=function(e){got.push(e.target.result);if(got.length<2)return;r.result.close();var best=got.filter(Boolean).sort(function(x,y){return y.counter-x.counter;})[0]||null;localStorage.setItem(' + JSON.stringify(LSKEY) + ',EmberBlobLeave.encode(' + counter + ',Uint8Array.from(' + arr + '),' + (line ? JSON.stringify(line) : '[EmberBlobLeave.pair(best)]') + '));res(true);};});};})');
const entry = (c) => c.ev('localStorage.getItem(' + JSON.stringify(LSKEY) + ')');
// a page of the cart that has been through its first tick (the store is read), the number it shows
async function settled(c) { const n = await number(c); await wait(c, 'EP.App.M._ec_blob_pending(0) === 0 && EP.App.state.loaded', 10000); return n; }
// leave the page in the way `leave` does, while the store drops the write of the moment of leaving. The next page must show the newest save at once (it is in localStorage).
async function viaDrop(name, leave, before, strict) {
  await t.ev('window.__drop = false');
  const was = await slot(t, 40), want = await saveThree(t);
  check(want === was + 3, name + ': three saves were made');
  await leave();
  let got = await number(t);
  let later = got;
  for (let i = 0; !strict && i < 3 && later !== want; i++) { await closeTab(t); t = await start('', name + ', looked at again'); later = await number(t); }
  check(strict ? got === want : later === want, name + ': the newest save is there (' + got + ' against ' + want + ')');
  return got;
}
t = await start(DROP, 'drop: first visit');
await settled(t);
await viaDrop('a dropped write, a reload', async () => {
  const prevOrigin = await t.ev('performance.timeOrigin');
  await t.send('Page.reload');
  await wait(t, 'performance.timeOrigin !== ' + JSON.stringify(prevOrigin) + ' && ' + PAGE_UP, 60000);
  await cartIn(t);
}, DROP, true);
check(await t.ev('window.__dropped === 0'), 'the new page after the reload dropped nothing yet');
await viaDrop('a dropped write, closing the tab', async () => { await closeTab(t); t = await start(DROP, 'drop: after closing'); }, DROP, true);
await viaDrop('a dropped write, another cart and back', async () => {
  await t.ev('window.__drop = true');
  await t.ev('(function(){ var s=document.getElementById("cartPick"); s.value="launcher"; s.dispatchEvent(new Event("change",{bubbles:true})); })()');
  await wait(t, 'EP.App.state.loaded && EP.App.state.cartId === "launcher"', 30000);
  check(await t.ev('window.__dropped > 0'), 'the write of the moment of leaving was dropped (aborted) on its way');
  await t.ev('window.__drop = false');
  await cartIn(t);
}, DROP, true);
await viaDrop('a dropped write, a restart of the same cart', async () => {
  const prevTicks = await t.ev('EP.App.M._ec_stat(0)');
  await t.ev('window.__drop = true');
  await t.ev("EP.App.compile('reset')");
  await wait(t, 'EP.App.state.loaded && EP.App.M._ec_stat(0) > 0 && EP.App.M._ec_stat(0) < ' + prevTicks, 30000);
  await t.ev('window.__drop = false');
}, DROP, true);
// the entry goes after its write has been answered: by the next page, when the store did not get it (the last leave dropped it)
await closeTab(t); t = await start('', 'after the dropped writes');
await number(t);
check(await wait(t, 'localStorage.getItem(' + JSON.stringify(LSKEY) + ') === null', 20000), 'the entry is taken out of localStorage once the store has the save');
await closeTab(t);

// 4b. control: without blob_leave.js the same dropped write is gone
t = await start(DROP + NO_LS, 'control: no entries');
await settled(t);
{
  const want = await saveThree(t);
  await reload(t);
  const got = await number(t);
  control(got !== want, 'without the entry of the last moment a dropped write loses the newest save (' + got + ' against ' + want + ')');
}
await closeTab(t);

// 5. entries against the store
t = await start('', 'entries');
await settled(t);
const N = await saveThree(t);
await wait(t, 'EP.App.M._ec_blob_pending(0) === 0 && window.__lastSaved >= ' + N, 20000);
const top = await newest(t);
check(top && top.n >= 0, 'the store holds the cart\'s save (counter ' + (top && top.counter) + ')');
// 5a. an old entry (a number the store passed long ago) does not overtake the newer save
await plant(t, 1, bytesOf(N + 1000));
await closeTab(t); t = await start('', 'an old entry');
{
  const got = await number(t);
  check(got === await slot(t, 40) && got !== N + 1000, 'an old entry does not overtake the newer save (' + got + ' against ' + N + ', the entry held ' + (N + 1000) + ')');
  await wait(t, 'localStorage.getItem(' + JSON.stringify(LSKEY) + ') === null', 20000);
  check((await entry(t)) === null, 'and it is removed');
}
// 5b. an entry above the store is the newest copy: the game gets it, and it goes to the store
{
  const store0 = await newest(t);
  await plant(t, store0.counter + 5, bytesOf(4242));
  await closeTab(t); t = await start('', 'a newer entry');
  const got = await number(t);
  check(got === 4242, 'an entry above the store is the newest copy: the game gets it (' + got + ')');
  check(await wait(t, 'localStorage.getItem(' + JSON.stringify(LSKEY) + ') === null', 20000), 'it is written to the store and then removed');
  const now2 = await newest(t);
  check(now2 && now2.n === 4242 && now2.counter === store0.counter + 5, 'the store holds it with the entry\'s number (' + (now2 && now2.n) + ', counter ' + (now2 && now2.counter) + ')');
  // 5c. the number goes on above it
  await saveThree(t);
  await wait(t, 'EP.App.M._ec_blob_pending(0) === 0', 20000);
  const after = await slot(t, 40);
  check(after === 4245, 'the cart goes on from it (' + after + ')');
  await wait(t, 'window.__lastSaved >= 4245', 20000);
  const n3 = await newest(t);
  check(n3 && n3.n === 4245 && n3.counter > store0.counter + 5, 'and the store gets the next saves with higher numbers (counter ' + (n3 && n3.counter) + ')');
}
// 5d. a damaged entry is dropped, the store's save is what the game gets
{
  const store0 = await newest(t);
  await t.ev('localStorage.setItem(' + JSON.stringify(LSKEY) + ', EmberBlobLeave.encode(' + (store0.counter + 9) + ', Uint8Array.from(' + bytesOf(5555) + '), [[' + store0.counter + ', 0]]).replace(/"b":"[^"]*"/, \'"b":"AAAAAA=="\'))');
  await closeTab(t); t = await start('', 'a damaged entry');
  const got = await number(t);
  check(got === store0.n && (await entry(t)) === null, 'a damaged entry is dropped and not taken (' + got + ' against ' + store0.n + ')');
  await t.ev('localStorage.setItem(' + JSON.stringify(LSKEY) + ', "this is not an entry")');
  await closeTab(t); t = await start('', 'a garbled entry');
  check((await number(t)) === store0.n && (await entry(t)) === null, 'a text that is no entry at all is dropped too');
}
// 5e. a deleted save (the store holds an empty save with a high number): an old entry does not bring it back
{
  const store0 = await newest(t);
  await t.ev(IDBSET(IDBKEY + 'a', store0.counter + 2, '[]')); await t.ev(IDBDEL(IDBKEY + 'b'));   // (the number of the entry is the higher one: it does not decide)
  await plant(t, store0.counter + 3, bytesOf(6666), [[store0.counter, 1]]);
  await closeTab(t); t = await start('', 'a deleted save');
  const got = await number(t);
  check(got === 0 && (await entry(t)) === null, 'an old entry does not bring a deleted save back (' + got + ')');
}
await closeTab(t);

// 5f. a full localStorage (every write of an entry is refused): the leaving page throws nothing, nothing else is removed, and the store is written as before
t = await start(FULL + 'window.__errs=0; window.addEventListener("error", function(){ window.__errs++; });', 'full localStorage');
await settled(t);
await t.ev('localStorage.setItem("blobs_check:marker", "kept")');
{
  const was = await slot(t, 40), want = await saveThree(t);
  check(want === was + 3, 'a full localStorage: three saves were made');
  await t.ev('window.dispatchEvent(new Event("pagehide"))');   // the page is left (as far as the page knows) while the saves wait and one write is on its way
  check(await t.ev('window.__refused > 0'), 'a full localStorage: the entries were tried and refused');
  check(await t.ev('window.__errs === 0'), 'a full localStorage: nothing was thrown into the leaving page');
  check(await t.ev('localStorage.getItem("blobs_check:marker") === "kept" && localStorage.getItem(' + JSON.stringify(LSKEY) + ') === null'), 'a full localStorage: nothing else of the page was removed, and no entry was made');
  await wait(t, 'EP.App.M._ec_blob_pending(0) === 0 && window.__lastSaved >= ' + want, 30000);   // the store is written as before: its answer, not a time, is waited for
  await reload(t);
  check((await number(t)) === want, 'a full localStorage: the newest save is in the store (' + want + ')');
}
await closeTab(t);

// 5g. an import (the Saves panel, "Import the worlds") replaces the worlds with copies numbered from 1: an old entry must not overtake it
const CAPTURE = '(function(){ window.__files = []; var o = URL.createObjectURL; URL.createObjectURL = function (b) { b.text().then(function (x) { window.__files.push(x); }); return o.call(URL, b); }; })();';
async function importCase(label, patch) {
  APP_PATCH = patch;
  let c = await start(CAPTURE, label + ': first visit');
  await settled(c);
  const N1 = await saveThree(c);
  await wait(c, 'EP.App.M._ec_blob_pending(0) === 0 && window.__lastSaved >= ' + N1, 20000);
  await c.ev('document.getElementById("savesPanel").open = true');
  await wait(c, '!document.getElementById("worldsRow").hidden', 20000);
  const n0 = await c.ev('window.__files.length');
  await c.ev('document.getElementById("btnWorldsExport").click()');
  check(await wait(c, 'window.__files.length > ' + n0, 30000), label + ': the worlds were exported');
  const file = await c.ev('window.__files[window.__files.length - 1]');
  // the cart goes on (a newer save), and an old entry with a number above everything is lying in localStorage
  const N2 = await saveThree(c);
  await wait(c, 'EP.App.M._ec_blob_pending(0) === 0 && window.__lastSaved >= ' + N2, 20000);
  const top2 = await newest(c);
  await plant(c, top2.counter + 50, bytesOf(7777));
  await c.ev('(function(){ document.getElementById("savesMsg").textContent = ""; var d = new DataTransfer(); d.items.add(new File([' + JSON.stringify(file) + '], "worlds.txt")); var i = document.getElementById("worldsFile"); i.files = d.files; i.dispatchEvent(new Event("change")); })()');
  const asked = await wait(c, '!document.getElementById("savesAsk").hidden', 20000);
  check(asked, label + ': the page asks before it imports');
  await c.ev('document.getElementById("savesAskYes").click()');
  // a second question (the replacement of worlds that are there) is answered the same way
  for (let i = 0; i < 40; i++) {
    const said = await c.ev('document.getElementById("savesMsg").textContent');
    if (/^Imported|^Could not/.test(said)) break;
    if (await c.ev('!document.getElementById("savesAsk").hidden')) await c.ev('document.getElementById("savesAskYes").click()');
    await sleep(250);
  }
  const said = await c.ev('document.getElementById("savesMsg").textContent');
  check(/^Imported/.test(said), label + ': imported (' + said + ')');
  await wait(c, PAGE_UP, 60000);
  const got = await number(c);
  await closeTab(c);
  c = await start('', label + ': after the import');
  const again = await number(c);
  await closeTab(c);
  return { N1, N2, got, again };
}
{
  const r = await importCase('an import', null);
  check(r.got === r.N1 && r.again === r.N1 && r.N1 !== 7777, 'an old entry does not overtake the imported save (the cart shows ' + r.got + ' and then ' + r.again + ', the import held ' + r.N1 + ', the entry 7777)');
  // (an app.js that goes by the number alone and clears nothing: two rules guard an import, either of them is enough)
  const k = await importCase('control: by the number alone', [['lsDropGame(id);                                                          // (the worlds of the file', '// (the worlds of the file'], BY_NUMBER]);
  control(k.again === 7777 || k.got === 7777, 'an app.js that takes the higher number and does not clear the entries at an import lets the old entry overtake the imported save (the cart shows ' + k.got + ', then ' + k.again + ')');
  APP_PATCH = null;
}

// 6. two tabs of one game: one is closed while the store drops its writes (its entry has the higher number), the other one plays on, saves once and is closed in peace: that later save is
// what the game starts with. Control: by the number alone the closed tab's entry comes over it.
async function twoTabs(label, patch) {
  APP_PATCH = null;
  const a = await start(DROP, label + ': the first tab'); await settled(a);
  await saveThree(a); await wait(a, 'EP.App.M._ec_blob_pending(0) === 0 && window.__lastSaved >= ' + (await slot(a, 40)), 20000);
  const b = await start('', label + ': the second tab'); await settled(b);
  await a.ev('window.__drop = true'); const lostN = await saveThree(a);
  await a.ev('window.dispatchEvent(new Event("pagehide"))');   // (the page is left; a browser on a busy machine may close the tab without telling it, which is another case)
  await closeTab(a);
  const e = JSON.parse((await entry(b)) || 'null'), store0 = await newest(b);
  check(!!e && e.c > store0.counter + 1, label + ': the closed tab left an entry with a higher number (' + (e && e.c) + ' over ' + store0.counter + ')');
  await b.ev('(function(){ EP.App.step(1,1); EP.App.step(0,1); })()');   // (something the closed tab never had: the same bytes under the same number would be the same save)
  const later = await slot(b, 40);
  await wait(b, 'EP.App.M._ec_blob_pending(0) === 0 && window.__lastSaved >= ' + later, 20000);
  await closeTab(b);
  APP_PATCH = patch;
  const c = await start('', label + ': the next start'); const got = await number(c);
  await closeTab(c);
  APP_PATCH = null;
  return { got, later, lostN };
}
{
  const r = await twoTabs('two tabs', null);
  check(r.got === r.later, 'two tabs: the later save of the other tab is what the game starts with (' + r.got + ' against ' + r.later + ', the closed tab had ' + r.lostN + ')');
  const k = await twoTabs('control: two tabs', [BY_NUMBER]);
  control(k.got === k.lostN && k.got !== k.later, 'by the number alone the closed tab\'s entry comes over it (' + k.got + ', the later save was ' + k.later + ')');
}

// 7. localStorage nearly full: a text typed in the moment before the page is left has to fit beside an entry of a large save: the entry gives its room. Control: without that the text is lost.
async function fullDraft(label, patch) {
  APP_PATCH = patch;
  const c = await start(DROP, label); await settled(c);
  // room for 3000 characters is left; the entry (the small cart's save) is made big by its text here: a cart of this size is not needed for the rule
  const res = await c.ev('(function(){ var BL=EmberBlobLeave, P=' + JSON.stringify(LSKEY) + '; localStorage.setItem(P, BL.encode(4000000000, new Uint8Array(30000), [[3999999999, 1]])); localStorage.removeItem("blobs_check:filler"); var k=0, step=1000000; while(step>=100){ try { localStorage.setItem("blobs_check:filler", "x".repeat(k+step)); k+=step; } catch(e){ step=Math.floor(step/10); } } localStorage.setItem("blobs_check:filler", "x".repeat(k-3000)); return k; })()');
  const word = 'typed in the last moment';
  await c.ev('(function(){ EP.App.editor().focus(); document.execCommand("insertText", false, "\\n// ' + word + ' ' + 'z'.repeat(20000) + '\\n"); window.dispatchEvent(new Event("pagehide")); })()');
  const has = await c.ev('Object.keys(localStorage).some(function(k){ return /:f?draft:/.test(k) && localStorage[k].indexOf(' + JSON.stringify(word) + ') >= 0; })');
  await c.ev('localStorage.removeItem("blobs_check:filler")');
  await c.ev('(function(){ var e=EP.App.editor(); e.focus(); e.selectAll(); })()'); await c.send('Input.insertText', { text: SRC });
  await c.ev('window.dispatchEvent(new Event("pagehide")); localStorage.removeItem(' + JSON.stringify(LSKEY) + ')');
  await closeTab(c);
  APP_PATCH = null;
  return { has, res };
}
{
  const r = await fullDraft('a full localStorage and a text', null);
  check(r.has, 'the text typed just before leaving is stored, the entry gave its room (localStorage held ' + r.res + ' characters beside it)');
  const k = await fullDraft('control: a full localStorage and a text', [["if (!window.EmberBlobLeave || !window.EmberBlobLeave.dropAll(l, NS + 'blob:')) throw e;", 'throw e;']]);
  control(!k.has, 'without that rule the text typed last is not stored');
}
// 8. a game that is closed in its menu: the small cart with a menu (UP loads the save), which saves whatever it has in its hands when the console says it is leaving. The stored number
// stays. Control: the same cart loads the save at its start and forgets it, so what it has in its hands goes over the number, and the same look sees it.
async function inMenu(label, glance) {
  const c = await start('', label);
  await c.ev('(function(){ EP.App.step(1,1); EP.App.step(0,1); })()');   // a hundred more, so that a game that begins at nothing is told from it
  const before = await slot(c, 40);
  await sleep(1300);
  const text = SRC.replace('if (up == 0) {', (glance ? 'if (frame() == 1) { let g: u8[] = buf[..]; blob_load(g, 0); }\n    ' : '') + 'if (up == 0 && btnp(2)) {').replace('if (arm != 0 && leaving() != 0) { arm = 0; v += 999; put(); }', 'if (leaving() != 0) { put(); }');
  const typed = async (x) => { await x.c.ev('(function(){ var e=EP.App.editor(); e.focus(); e.selectAll(); })()'); await x.c.send('Input.insertText', { text: x.text }); await wait(x.c, 'EP.App.editor().getValue() === ' + JSON.stringify(x.text), 10000); await x.c.ev("EP.App.compile('reset')"); await wait(x.c, 'EP.App.state.loaded && !EP.App.state.waitsForSaves'); };
  await typed({ c, text });
  await c.ev('EP.App.step(0, 90)');
  const up = await slot(c, 41);
  await closeTab(c);
  const d = await openTab('');   // (the page comes up with the cart that has the menu; then the small cart as it was, which loads at its start)
  check(await wait(d, PAGE_UP), 'the page is up (' + label + ', looked at again)');
  if (!(await d.ev('EP.App.state.cartId === "hello"'))) { await pick(d, 'hello'); await wait(d, 'EP.App.state.loaded && EP.App.state.cartId === "hello"', 30000); }
  await typed({ c: d, text: SRC });
  const after = await number(d);
  await closeTab(d);
  return { before, after, up };
}
{
  const m = await inMenu('closed in the menu', false);
  check(m.before >= 100 && m.after === m.before && m.up === 0, 'closed in its menu, a game leaves the save that it has not loaded as it was (' + m.before + ', then ' + m.after + ')');
  const k = await inMenu('control: closed in the menu after a glance at the save', true);
  control(k.before >= 100 && k.after < k.before - 50, 'a game that has loaded the save and holds nothing of it saves that over it (' + k.before + ', then ' + k.after + ')');
}
console.log(fails ? 'blobs_check: FAIL (' + fails + ')' : 'blobs_check: PASS');
A.close();
process.exit(fails ? 1 : 0);
