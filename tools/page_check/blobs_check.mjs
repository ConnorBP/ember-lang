// blobs_check.mjs [repo]: big saves (blob_save) in the real page. Serves web/console on 127.0.0.1, opens the page in a headless Chromium (HS = the browser) in
// real time and checks that a cart which saves all the time writes about once a second for a slot, and that the newest save is there again whichever way the
// player leaves within that second: a reload, closing the tab, another cart and back, a restart of the same cart.
// Controls: without the pacing the same cart writes on nearly every tick; without the leave events the save of the last moment is lost on closing.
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

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT ? path.resolve(process.env.OUT) : fs.mkdtempSync(path.join(os.tmpdir(), 'ember_blobs_page.'));
fs.mkdirSync(OUT, { recursive: true });
const PORT = +(process.env.PORT || 9885), DBG = +(process.env.DBG || 9887);
const MODULE_DIR = process.env.EMBER_WEB_MODULE_DIR ? path.resolve(process.env.EMBER_WEB_MODULE_DIR) : '';
if (!process.env.HS) { console.log('SKIP: no browser (HS)'); process.exit(process.env.EMBER_REQUIRE_REGIONS === '1' ? 1 : 0); }
let fails = 0;
const check = (ok, what) => { if (!ok) fails++; console.log((ok ? 'ok   ' : 'FAIL ') + what); return ok; };
const control = (caught, what) => { if (!caught) fails++; console.log('control ' + what + ': ' + (caught ? 'caught' : 'NOT CAUGHT')); };

// the cart: B (bit 32) adds one and saves, A (bit 16) adds one and saves on every tick; slot 40 shows the number, slot 41 that the stored one was read
const MARK = 'blob page check cart';
const SRC = `// ${MARK}
global buf: u8[4];
global v: i64 = 0;
global up: i64 = 0;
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
    if (btn(4) || btnp(5)) { put(); }
    cls(1);
    save(40, v);
    save(41, up);
}
`;
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.png': 'image/png', '.svg': 'image/svg+xml', '.webmanifest': 'application/manifest+json' };
const site = path.join(OUT, 'site');   // the page as it is published
execFileSync('bash', [path.join(root, 'tools', 'stage_console_site.sh'), root, site], { stdio: 'ignore' });
if (MODULE_DIR) fs.copyFileSync(path.join(MODULE_DIR, 'ember_console.js'), path.join(site, 'ember_console.js'));
http.createServer((q, r) => {
  let u = '/'; try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }
  const f = path.join(site, u === '/' ? '/index.html' : u);
  if (!f.startsWith(site + path.sep) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end('not here'); return; }
  r.writeHead(200, { 'content-type': TYPES[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  r.end(fs.readFileSync(f));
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
const COUNT = '(function(){ window.__puts=0; window.__lastSaved=0; var p=IDBObjectStore.prototype.put; IDBObjectStore.prototype.put=function(v,k){ if(String(k).indexOf("blob:")>=0){ window.__puts++; var val=v&&v.bytes&&v.bytes.length>=3?v.bytes[0]+v.bytes[1]*256+v.bytes[2]*65536:-1; var req=p.apply(this,arguments); if(val>=0&&req&&req.transaction) req.transaction.addEventListener("complete",function(){ if(val>window.__lastSaved) window.__lastSaved=val; }); return req; } return p.apply(this,arguments); }; })();';
const NO_PACE = 'Object.defineProperty(window,"EmberBlobPacer",{get:function(){return undefined;},set:function(){}});';
const NO_LEAVE = '(function(){ var a=window.addEventListener, b=document.addEventListener; window.addEventListener=function(t){ if(t==="pagehide") return; return a.apply(window,arguments); }; document.addEventListener=function(t){ if(t==="visibilitychange") return; return b.apply(document,arguments); }; })();';
async function openTab(before) {
  const r = await A.send('Target.createTarget', { url: 'about:blank' });
  const id = r.result.targetId;
  let t = null;
  for (let i = 0; i < 50 && !t; i++) { const list = await (await fetch('http://127.0.0.1:' + DBG + '/json/list')).json(); t = list.find((x) => x.id === id); if (!t) await sleep(100); }
  const c = await attach(t.webSocketDebuggerUrl, id);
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
async function number(c) {
  await c.ev('(function(){var M=EP.App.M; M.HEAP32[(M._ec_saves()>>2)+41] = 0; M.HEAP32[(M._ec_saves()>>2)+40] = -1;})()');
  for (let i = 0; i < 600; i++) { await c.ev('EP.App.state.waitsForSaves ? 0 : EP.App.step(0, 2)'); await sleep(50); if ((await slot(c, 41)) === 1) return slot(c, 40); }
  return -1;
}
async function start(before, label) {
  const c = await openTab(before);
  check(await wait(c, PAGE_UP), 'the page is up (' + label + ')');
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
await closeTab(t);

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
console.log(fails ? 'blobs_check: FAIL (' + fails + ')' : 'blobs_check: PASS');
A.close();
process.exit(fails ? 1 : 0);
