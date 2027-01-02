// node regions_check.mjs [repo_root] : drives the REAL console page (index.html, app.js, region_store.js and a web module with the regions) in a headless Chromium in
// real time and checks that an endless block world remembers what the player built, whichever way the player leaves the page:
//   HS=/path/to/chromium [OUT=dir] [EMBER_WEB_MODULE_DIR=dir with ember_console.js] [PORT=9881 DBG=9883] node tools/page_check/regions_check.mjs [repo_root]
// The module comes from EMBER_WEB_MODULE_DIR (a fresh build; the repository's own is rebuilt when a branch lands). A module without the regions (no _ec_reg_pull)
// skips the check with exit code 0 and a line saying so (CI sets EMBER_REQUIRE_REGIONS=1: then it is a failure).
// The cart is the endless example (console/examples/endless.ember, which starts 100 million blocks from home) with a few lines added: the B key builds the next
// piece of a row (a tower, then a pit, then a tower ..., 5 blocks apart), and once in 20 ticks it puts a check number of every block of the row into save slot 40 (the blocks as the core has them).
// Checked, each in a real tab: the build is stored at once and again after a reload; a change that is only 1 second old (the 30 second timer has not run) survives a
// reload, closing the tab, the tab going to the background, and the back button; two tabs with the same world: the second one plays, is told that its changes are not
// stored and cannot destroy what the first stored; a browser without IndexedDB keeps playing and says nothing will be stored. Controls, which must LOSE the data: the
// leave events removed (a change one second old is lost on closing), and the two tabs without the lock (the second tab overwrites the first one's changes).
// Never the user's browser: its own profile in OUT. Nothing is deleted recursively.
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
const OUT = process.env.OUT ? path.resolve(process.env.OUT) : tidy.mk('ember_regions_page.');
fs.mkdirSync(OUT, { recursive: true });
const PORT = +(process.env.PORT || 9881), DBG = +(process.env.DBG || 9883);
const MODULE_DIR = process.env.EMBER_WEB_MODULE_DIR ? path.resolve(process.env.EMBER_WEB_MODULE_DIR) : '';
let fails = 0;
function check(cond, msg) { console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; }
function control(caught, msg) { console.log((caught ? 'control ' + msg + ': caught' : 'FAIL control not caught: ' + msg)); if (!caught) fails++; }

// ---- the site: the staged web/console of this repository, with the module of MODULE_DIR over it
const site = path.join(OUT, 'site');
execFileSync('bash', [path.join(root, 'tools', 'stage_console_site.sh'), root, site], { stdio: 'ignore' });
if (MODULE_DIR) fs.copyFileSync(path.join(MODULE_DIR, 'ember_console.js'), path.join(site, 'ember_console.js'));
if (!fs.readFileSync(path.join(site, 'ember_console.js')).includes('_ec_reg_pull')) {
  const msg = 'regions_check: the web module has no regions yet (_ec_reg_pull): ' + (MODULE_DIR ? 'the one in EMBER_WEB_MODULE_DIR' : 'the committed one; rebuild is due') + '; skipped';
  if (process.env.EMBER_REQUIRE_REGIONS === '1') { console.log('FAIL ' + msg); process.exit(1); }
  console.log(msg); process.exit(0);
}
const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.wasm': 'application/wasm', '.png': 'image/png', '.svg': 'image/svg+xml', '.webmanifest': 'application/manifest+json' };
http.createServer((q, r) => {
  let u = '/'; try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }
  if (u === '/') u = '/index.html';
  const f = path.join(site, u);
  if (!f.startsWith(site + path.sep) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404, { 'content-type': 'text/plain' }); r.end('not here'); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  r.end(fs.readFileSync(f));
}).listen(PORT, '127.0.0.1');
const BASE = 'http://127.0.0.1:' + PORT + '/index.html';

// ---- the cart: the endless example with a builder and a check number
const MARK = 'REGION_CHECK_MARK';
function cartSource() {
  let s = fs.readFileSync(path.join(root, 'console', 'examples', 'endless.ember'), 'utf8');
  s = s.replace('global yaw: i64 = 1500;', 'global yaw: i64 = 1500;\nglobal held: i64 = 0;   // ' + MARK + '\nglobal tc: i64 = 0;');
  const add = `
    let tbx: i64 = 100005130;
    let tbz: i64 = 0 - 50002331;
    if (btn(5)) {
        if (held == 0) {
            held = 1;
            let st: i64 = load(50);
            save(50, st + 1);
            let ax: i64 = tbx + 5 * st;
            let g: i64 = height(ax, tbz);
            if (st % 2 == 0) { vox_box(at(ax, g + 1, tbz), at(ax + 2, g + 12, tbz + 2), TOWER, -1); }
            else { vox_box(at(ax, g - 6, tbz), at(ax + 3, g, tbz + 3), 0, -1); }
        }
    } else { held = 0; }
    tc += 1;
    if (tc % 20 == 0) {
        let mut sum: i64 = 0;
        for (let mut k: i64 = 0; k < 28; k += 1) {
            let ax: i64 = tbx + 5 * k;
            let g: i64 = height(ax, tbz);
            for (let mut x: i64 = ax; x < ax + 4; x += 1) {
                for (let mut z: i64 = tbz; z < tbz + 4; z += 1) {
                    for (let mut y: i64 = g - 8; y < g + 14; y += 1) { sum = (sum * 31 + vox_get(x, y, z) + 1) % 1000003; }
                }
            }
        }
        save(40, sum);
    }
    save(41, vox_saved());
    save(42, vox_ready());`;
  s = s.replace('@on_tick\nfn tick() {', '@on_tick\nfn tick() {' + add);
  // the example builds with B and digs with SELECT itself: switched off here, so that only the builder above changes the world
  for (const k of ['if (btnp(5)) {', 'if (btnp(7)) {']) {
    if (s.split(k).length !== 2) throw new Error('the endless example changed: its own ' + k + ' is not there once');
    s = s.replace(k, k.replace('btnp(', '0 == 1 && btnp('));
  }
  if (!s.includes('save(42, vox_ready());')) throw new Error('the endless example changed: the check cannot add its builder');
  return s;
}

// ---- tabs: a small CDP client for each page (the first browser page stays blank)
const A = await launch(path.join(OUT, 'profile'), DBG, ['--headless=new', '--no-sandbox', '--disable-dev-shm-usage', '--disable-gpu']);
async function attach(wsUrl, id) {
  const ws = new WebSocket(wsUrl);
  await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
  let n = 0; const pend = new Map(); const logs = [];
  ws.onmessage = (m) => {
    const d = JSON.parse(m.data);
    if (d.id && pend.has(d.id)) { pend.get(d.id)(d); pend.delete(d.id); }
    else if (d.method === 'Runtime.exceptionThrown') logs.push('EXC ' + JSON.stringify(d.params.exceptionDetails).slice(0, 300));
  };
  const send = (method, params = {}) => new Promise((r, j) => { const i = ++n; const t = setTimeout(() => { pend.delete(i); j(new Error(method + ' got no answer')); }, 120000); pend.set(i, (d) => { clearTimeout(t); r(d); }); ws.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (expr) => { const r = await send('Runtime.evaluate', { expression: expr, awaitPromise: true, returnByValue: true }); if (r.result && r.result.exceptionDetails) throw new Error('eval: ' + JSON.stringify(r.result.exceptionDetails).slice(0, 300)); return r.result && r.result.result ? r.result.result.value : undefined; };
  await send('Page.enable'); await send('Runtime.enable');
  return { id, send, ev, logs, close: () => { try { ws.close(); } catch (e) { /* gone */ } } };
}
// beforeLoad: a script that runs before the page's own (to take things away from it)
async function openTab(url, beforeLoad) {
  const r = await A.send('Target.createTarget', { url: 'about:blank' });
  const id = r.result.targetId;
  let t = null;
  for (let i = 0; i < 50 && !t; i++) { const list = await (await fetch('http://127.0.0.1:' + DBG + '/json/list')).json(); t = list.find((x) => x.id === id); if (!t) await sleep(100); }
  const c = await attach(t.webSocketDebuggerUrl, id);
  if (beforeLoad) await c.send('Page.addScriptToEvaluateOnNewDocument', { source: beforeLoad });
  await c.send('Page.navigate', { url });
  return c;
}
async function closeTab(c) {
  c.close();
  await A.send('Target.closeTarget', { targetId: c.id });
  const end = Date.now() + 5000;
  while (Date.now() < end) {
    const list = await (await fetch('http://127.0.0.1:' + DBG + '/json/list')).json();
    if (!list.some((x) => x.id === c.id)) return;
    await sleep(25);
  }
}
async function waitTicking(c, expr, ms = 20000) { for (let t = 0; t < ms; t += 300) { try { if (await c.ev('!!(' + expr + ')')) return true; await fast(c, 2); } catch (e) { /* loading */ } await sleep(100); } return false; }
async function wait(c, expr, ms = 120000) { for (let t = 0; t < ms; t += 200) { try { if (await c.ev('!!(' + expr + ')')) return true; } catch (e) { /* the page is loading */ } await sleep(200); } return false; }
const slot = (c, i) => c.ev('(function(){var M=EP.App.M; return M.HEAP32[(M._ec_saves()>>2)+' + i + '];})()');
const SRC = cartSource();
// the page with the cart in it, its blocks ready; returns the tab
async function startPage(opts = {}) {
  const c = await openTab(BASE, opts.beforeLoad);
  check(await wait(c, 'window.EP && EP.App && EP.App.state && EP.App.state.loaded && EP.App.M && typeof EP.App.M._ec_reg_pull === "function"'), 'the page is up with a module that has the regions' + (opts.label ? ' (' + opts.label + ')' : ''));
  await putCart(c);
  return c;
}
async function putCart(c) {
  // the endless cart is typed into the editor of the page (a draft of the open cart; it comes back after a reload)
  const has = await c.ev('EP.App.editor().getValue().indexOf(' + JSON.stringify(MARK) + ') >= 0');
  if (!has) {
    await c.ev('(function(){ var s=document.getElementById("cartPick"); s.value="hello"; s.dispatchEvent(new Event("change",{bubbles:true})); })()');
    await wait(c, 'EP.App.state.cartId === "hello" && EP.App.state.loaded', 30000);
    await c.ev('(function(){ var e=EP.App.editor(); e.focus(); e.selectAll(); })()');
    await c.send('Input.insertText', { text: SRC });
    await wait(c, 'EP.App.editor().getValue().indexOf(' + JSON.stringify(MARK) + ') >= 0', 10000);
    await c.ev("EP.App.compile('reset')");   // a cold start (the cart's entry runs: vox_endless), not a hot swap that keeps the old cart's state
  }
  const up = await wait(c, 'EP.App.state.loaded && EP.App.editor().getValue().indexOf(' + JSON.stringify(MARK) + ') >= 0');
  check(up, 'the endless cart with the builder is the open cart');
  await ready(c);
}
// Ticks at the page's own pace are slow while a world is filled in the wasm interpreter, so the page's step() runs a few hundred at once (EP.App.step, in chunks of 20 with
// a turn of the event loop between them, so that the answers of the store, which are promises, come in while the ticks run).
const fast = (c, chunks) => c.ev('(async function(){ for (var i = 0; i < ' + chunks + '; i++) { EP.App.step(0, 20); await new Promise(function(r){ setTimeout(r, 0); }); } return 1; })()');
// the blocks round the camera are made, the check number has been computed
async function ready(c) {
  // (the page restores the cart's save slots when it starts, the old check number among them: it is cleared once the blocks are made and read again)
  const slotZero = (i) => c.ev('(function(){var M=EP.App.M; M.HEAP32[(M._ec_saves()>>2)+' + i + '] = 0;})()');
  const slotNow = (i) => slot(c, i);
  let ok = false;
  const t0 = Date.now();
  await slotZero(42);
  while (Date.now() - t0 < 240000) {
    await fast(c, 5);
    await sleep(40);
    if ((await slotNow(42)) >= 100) { ok = true; break; }
  }
  if (ok) {
    await slotZero(40);
    ok = false;
    for (let i = 0; i < 100 && !ok; i++) { await fast(c, 2); await sleep(40); ok = (await slotNow(40)) !== 0; }
  }
  check(ok, 'the world is ready (blocks round the camera made, the check number known)');
  return ok;
}
async function sum(c) { return slot(c, 40); }
// the core's own answer (the cart's slot 41 is only written by a tick, and a hidden tab has none)
async function saved(c) { return c.ev('EP.App.M._ec_reg_saved()'); }
async function press(c, viaKey) {   // the B key: by the page's key handling (a visible tab) or as the pad bits of the page's own tick (any tab)
  if (viaKey) {
    await c.ev('(function(){ if (document.activeElement && document.activeElement.blur) document.activeElement.blur(); })()');
    await c.ev('document.dispatchEvent(new KeyboardEvent("keydown",{code:"KeyX",key:"x",bubbles:true}))');
    await sleep(250);
    await c.ev('document.dispatchEvent(new KeyboardEvent("keyup",{code:"KeyX",key:"x",bubbles:true}))');
  } else {
    await c.ev('(function(){ EP.App.step(32, 4); EP.App.step(0, 2); })()');
  }
}
// builds the next piece and returns the check number once it shows it
async function build(c, viaKey) {
  const before = await sum(c);
  await press(c, viaKey);
  let now = before;
  for (let i = 0; i < 100 && now === before; i++) { await fast(c, 3); now = await sum(c); }
  return now;
}
async function stageNumber(c) { return slot(c, 50); }
async function logHas(c, text) { return c.ev('document.body.innerText.indexOf(' + JSON.stringify(text) + ') >= 0'); }
const NO_LEAVE = '(function(){ var a=window.addEventListener, b=document.addEventListener; window.addEventListener=function(t){ if(t==="pagehide") return; return a.apply(window,arguments); }; document.addEventListener=function(t){ if(t==="visibilitychange") return; return b.apply(document,arguments); }; })();';
const NO_LOCKS = 'Object.defineProperty(Navigator.prototype,"locks",{get:function(){return undefined;}});';
const NO_IDB = 'Object.defineProperty(window,"indexedDB",{get:function(){return undefined;}});';

// 1. the first build is stored at once; the page, started again, has it
let t = await startPage({ label: 'first visit' });
const s0 = await sum(t);
const s1 = await build(t, true);
check(s1 !== s0 && (await stageNumber(t)) === 1, 'the B key built a tower 100 million blocks from home (the check number changed)');
check(await waitTicking(t, 'EP.App.M._ec_reg_saved() === 0', 15000), 'the first change is stored at once: vox_saved() comes back to 0 (within seconds, not after 30)');
await closeTab(t);
t = await startPage({ label: 'second visit' });
check((await sum(t)) === s1, 'a new tab finds the tower: every block of the row as it was');
let want = s1;

// 2. a change one second old (the 30 second timer has not run), then each way of leaving
async function viaLeave(name, leave, optsAfter = {}) {
  // (the 30 seconds are counted in ticks, and the page has run many to fill the world: a piece built now would be stored at once. So one is built and stored first,
  // and the next one comes a moment after it: that one waits for the timer, and only the leaving can store it)
  await build(t);
  await waitTicking(t, 'EP.App.M._ec_reg_saved() === 0', 15000);
  const sNew = await build(t);
  check(sNew !== want, name + ': a new piece is built');
  const sv = await saved(t);
  check((sv & 1) === 1, name + ': it is not stored yet (vox_saved says changes are waiting), the leaving must store it');
  const kept = await leave();
  if (kept) {   // the same tab came back by itself (a reload): it loads the page again
    t = kept;
    check(await wait(t, 'window.EP && EP.App && EP.App.state && EP.App.state.loaded && EP.App.M && typeof EP.App.M._ec_reg_pull === "function"'), 'the page is up again after ' + name);
    await putCart(t);
  } else t = await startPage({ label: 'after ' + name });
  const back = await sum(t);
  check(back === sNew, name + ': every block is there when the page is opened again (check ' + back + ' against ' + sNew + ')');
  want = sNew;
}
await viaLeave('reload', async () => { await t.send('Page.reload'); await wait(t, 'document.readyState === "complete"', 30000); return t; });
await viaLeave('closing the tab', async () => { await closeTab(t); });
await viaLeave('the tab goes to the background', async () => {
  const other = await openTab('about:blank');
  await A.send('Target.activateTarget', { targetId: other.id });
  const hidden = await wait(t, 'document.hidden === true', 4000);
  if (!hidden) await t.ev('(function(){ Object.defineProperty(document, "hidden", { configurable: true, get: function(){ return true; } }); document.dispatchEvent(new Event("visibilitychange")); })()');
  console.log('note: the tab ' + (hidden ? 'really became hidden' : 'was hidden by a visibilitychange event (this headless browser does not hide tabs)'));
  check(await wait(t, 'EP.App.M._ec_reg_saved() === 0', 6000), 'the background switch stored the changes at once (vox_saved back to 0 within seconds)');
  await closeTab(other); await closeTab(t);
});
await viaLeave('the back button', async () => {
  await t.send('Page.navigate', { url: 'http://127.0.0.1:' + PORT + '/elsewhere.html' });
  await wait(t, 'location.pathname.indexOf("elsewhere.html") >= 0 && document.readyState === "complete"', 15000);
  const h = await t.send('Page.getNavigationHistory');
  const e = h.result.entries[h.result.currentIndex - 1];
  await t.send('Page.navigateToHistoryEntry', { entryId: e.id });
  await wait(t, 'location.pathname.indexOf("elsewhere.html") < 0 && document.readyState === "complete"', 15000);
  return t;
});

// 3. the leave events removed: a change one second old is lost (control)
await closeTab(t);
{
  const c = await startPage({ beforeLoad: NO_LEAVE, label: 'control: no leave events' });
  await build(c);
  await waitTicking(c, 'EP.App.M._ec_reg_saved() === 0', 15000);
  const sNew = await build(c);
  await closeTab(c);
  const d = await startPage({ label: 'after the control' });
  control((await sum(d)) !== sNew, 'without the leave events a change one second old is gone after closing the tab (the 30 second timer had not run)');
  await closeTab(d);
  t = await startPage({ label: 'again' });
  want = await sum(t);
}

// 4. two tabs with the same world: neither destroys what the other stored
{
  await closeTab(t);
  const T1 = await startPage({ label: 'tab 1' });
  const T2 = await startPage({ label: 'tab 2, same world' });
  const base = await sum(T1);
  check((await sum(T2)) === base, 'both tabs see the same stored blocks');
  const s2 = await build(T2);
  check(s2 !== base, 'tab 2 builds: it plays on');
  check(await waitTicking(T2, '(EP.App.M._ec_reg_saved() & 2) === 2', 10000), 'tab 2 is told: vox_saved() has bit 2 (the store refuses)');
  check(await waitTicking(T2, 'document.getElementById("logList").textContent.indexOf("open in another window") >= 0', 5000), 'tab 2 says in its log that the world is open in another window and not stored');
  const s3 = await build(T1);
  check(s3 !== base, 'tab 1 builds too');
  check(await waitTicking(T1, 'EP.App.M._ec_reg_saved() === 0', 15000), 'tab 1 stores (vox_saved() comes back to 0)');
  await closeTab(T2); await closeTab(T1);
  const T3 = await startPage({ label: 'tab 3, after both are closed' });
  const fin = await sum(T3);
  check(fin === s3, 'the world holds what tab 1 built and stored; tab 2 destroyed nothing (check ' + fin + ' against ' + s3 + ')');
  want = fin;
  await closeTab(T3);
}
// the control: the same two tabs without the lock: the second overwrites the first
{
  const T1 = await startPage({ beforeLoad: NO_LOCKS, label: 'control: tab 1 without locks' });
  const T2 = await startPage({ beforeLoad: NO_LOCKS, label: 'control: tab 2 without locks' });
  await build(T2);
  await waitTicking(T2, 'EP.App.M._ec_reg_saved() === 0', 15000);   // tab 2 stores its first build (number c + 1)
  const keep = await build(T1);
  await closeTab(T1);                                                  // tab 1 stores its build (number c + 1 as well: it knew the same records)
  await sleep(500); // negative control: let tab 1's unlocked store write land before tab 2 overwrites it
  await build(T2);
  await closeTab(T2);                                                  // tab 2 stores again (number c + 2, the newest): a region without tab 1's build
  const T3 = await startPage({ label: 'after the control' });
  control((await sum(T3)) !== keep, 'without the lock two tabs overwrite each other (tab 1\'s stored build is gone after tab 2 leaves)');
  await closeTab(T3);
}

// 5. a browser that refuses IndexedDB: the game goes on, the player is told, the core says so
{
  const c = await startPage({ beforeLoad: NO_IDB, label: 'no IndexedDB' });
  const b0 = await sum(c);
  const b1 = await build(c);
  check(b1 !== b0, 'without IndexedDB the world is still played and built in');
  check(await waitTicking(c, '(EP.App.M._ec_reg_saved() & 2) === 2', 15000), 'vox_saved() has bit 2: the cart can tell the player');
  check(await waitTicking(c, 'document.getElementById("logList").textContent.indexOf("keeps no data for this page") >= 0', 5000), 'the page says that nothing will be stored');
  check(await c.ev('EP.App.state.loaded && !EP.App.state.crashed && !EP.App.state.trapped'), 'the page is still running');
  await closeTab(c);
}
console.log(fails ? 'regions_check: FAIL (' + fails + ')' : 'regions_check: PASS');
A.close();
process.exit(fails ? 1 : 0);
