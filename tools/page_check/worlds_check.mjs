// node worlds_check.mjs [repo_root] : drives the REAL console page (index.html, app.js, world_file.js and a web module with the regions) in a headless Chromium in real time and
// checks that the worlds of a cart go into a file and come back out of it (Saves > Export the worlds / Import worlds):
//   HS=/path/to/chromium [OUT=dir] [EMBER_WEB_MODULE_DIR=dir with ember_console.js] [PORT=9891 DBG=9895] node tools/page_check/worlds_check.mjs [repo_root]
// The site is served at two addresses (PORT, PORT + 1, and PORT + 2 for the control): browser storage belongs to one address, so the second is another browser to the page.
// The cart is the one of regions_check.mjs (the endless example with a builder on the B key and a check number of its blocks in slot 40), and keeps a big save in slot 9 with the number
// of the pieces built, read back at its start into slot 43.
// Checked: a file made at one address gives the same blocks, the same big save and the same small slots at the other; over worlds that are there already the page asks, puts them into a
// file first, and that file brings them back; what was imported is still there after a reload; a file that is damaged, cut off, too large for the room there is or of another cart changes nothing.
// A world of CAIRNLIGHT that is added as ONE world to the worlds of another browser has its blocks, its crates and all that lies in them (section 3.6: a real world, the real game on the page).
// The save of the last moment comes with the blocks it speaks of, or not at all (section 5; the browser drops the last writes).
// Controls, which must FAIL: a page whose import leaves the regions out; a page that adds a world without writing its new number into its regions; a page that keeps the big save of the last moment without asking for its regions. Never the user's browser: its own profile in OUT. Nothing is deleted recursively.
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
import { createRequire } from 'node:module';
import { launch, sleep } from '../display/gl/cdp.mjs';
import tidy from '../test_tmp/tidy.cjs';
const require = createRequire(import.meta.url);

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT ? path.resolve(process.env.OUT) : tidy.mk('ember_worlds_page.');
fs.mkdirSync(OUT, { recursive: true });
const PORT = +(process.env.PORT || 9891), DBG = +(process.env.DBG || 9899);   // (PORT to PORT + 7 are the page's servers)
if (DBG >= PORT && DBG <= PORT + 7) throw new Error('DBG ' + DBG + ' is one of the ports of the page (' + PORT + ' to ' + (PORT + 7) + ')');
const MODULE_DIR = process.env.EMBER_WEB_MODULE_DIR ? path.resolve(process.env.EMBER_WEB_MODULE_DIR) : '';
let fails = 0;
function check(cond, msg) { console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; }
function control(caught, msg) { console.log((caught ? 'control ' + msg + ': caught' : 'FAIL control not caught: ' + msg)); if (!caught) fails++; }

// ---- the site: the staged web/console of this repository, with the module of MODULE_DIR over it
const site = path.join(OUT, 'site');
execFileSync('bash', [path.join(root, 'tools', 'stage_console_site.sh'), root, site], { stdio: 'ignore' });
if (MODULE_DIR) fs.copyFileSync(path.join(MODULE_DIR, 'ember_console.js'), path.join(site, 'ember_console.js'));
if (!fs.readFileSync(path.join(site, 'ember_console.js')).includes('_ec_reg_pull')) {
  const msg = 'worlds_check: the web module has no regions yet (_ec_reg_pull): ' + (MODULE_DIR ? 'the one in EMBER_WEB_MODULE_DIR' : 'the committed one; rebuild is due') + '; skipped';
  if (process.env.EMBER_REQUIRE_REGIONS === '1') { console.log('FAIL ' + msg); process.exit(1); }
  console.log(msg); process.exit(0);
}
const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.wasm': 'application/wasm', '.png': 'image/png', '.svg': 'image/svg+xml', '.webmanifest': 'application/manifest+json' };
let looseForgotten = false;                                // (the control of section 5: an app.js that does not ask for loose regions)
let brokenNumber = false;                                  // (the control of section 3.6: an import that leaves the old number of the world in its regions)
let brokenImport = false;                                  // (the control: the page is served with an import that forgets the regions)
const serve = (port) => http.createServer((q, r) => {
  let u = '/'; try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }
  if (u === '/') u = '/index.html';
  const f = path.join(site, u);
  if (!f.startsWith(site + path.sep) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404, { 'content-type': 'text/plain' }); r.end('not here'); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  let b = fs.readFileSync(f);
  if (brokenImport && u === '/world_file.js') { const t = b.toString(), m = 'for (const r of file.regions) os.put('; if (t.split(m).length !== 2) throw new Error('the control does not fit world_file.js any more'); b = Buffer.from(t.replace(m, 'for (const r of []) os.put(')); }
  if (brokenNumber && u === '/world_file.js') { const t = b.toString(), m = 'if (u.length >= 19 && '; if (t.split(m).length !== 2) throw new Error('the control does not fit world_file.js any more'); b = Buffer.from(t.replace(m, 'if (false && ')); }
  if (looseForgotten && u === '/app.js') { const t = b.toString(), m = 'if (Array.from(g.regions).some(function (d) { return d.loose(); })) { lsDropGame(id); return; }'; if (t.split(m).length !== 2) throw new Error('the control does not fit app.js any more'); b = Buffer.from(t.replace(m, '')); }
  r.end(b);
}).listen(port, '127.0.0.1');
for (const k of [0, 1, 2, 3, 4, 5, 6, 7]) serve(PORT + k);
const ADDR = [0, 1, 2, 3, 4, 5, 6, 7].map((k) => PORT + k).map((p) => 'http://127.0.0.1:' + p + '/index.html');

// ---- the cart: the endless example with a builder and a check number
const MARK = 'REGION_CHECK_MARK';
function cartSource() {
  let s = fs.readFileSync(path.join(root, 'console', 'examples', 'endless.ember'), 'utf8');
  s = s.replace('global yaw: i64 = 1500;', 'global yaw: i64 = 1500;\nglobal big: u8[8192];\nglobal held: i64 = 0;   // ' + MARK + '\nglobal tc: i64 = 0;');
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
            big[0] = (st + 1) as u8; big[8191] = 77; blob_save(big[..], 9 + 16 * 8192);
        }
    } else { held = 0; }
    tc += 1;
    if (tc < 400 && tc % 5 == 0) { let n: i64 = blob_load(big[..], 9); save(43, n == 8192 && big[8191] == 77 ? big[0] as i64 : 0); }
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
    save(44, blob_info(9, 2));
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
async function waitBlob(c, slotIdx, val, ms = 10000) {
  const end = Date.now() + ms;
  const expr = `(function(){
    if (EP.App.M._ec_blob_pending(${slotIdx}) !== 0) return false;
    return new Promise(function(resolve){
      var r = indexedDB.open('ember-pocket-blobs', 1);
      r.onerror = function(){ resolve(false); };
      r.onsuccess = function(){
        var db = r.result;
        try {
          var tx = db.transaction('b', 'readonly'), os = tx.objectStore('b'), seen = 0, ok = false;
          ['a', 'b'].forEach(function(copy){
            var g = os.get('ember-pocket:v1:blob:hello:${slotIdx}' + copy);
            g.onsuccess = function(){
              var v = g.result;
              if (v && v.bytes && v.bytes[0] === ${val}) ok = true;
              if (++seen === 2) { db.close(); resolve(ok); }
            };
            g.onerror = function(){ if (++seen === 2) { db.close(); resolve(ok); } };
          });
        } catch (e) { db.close(); resolve(false); }
      };
    });
  })()`;
  while (Date.now() < end) {
    try { if (await c.ev(expr)) return true; } catch (e) { /* loading */ }
    await sleep(25);
  }
  return false;
}
async function waitTicking(c, expr, ms = 20000) { for (let t = 0; t < ms; t += 300) { try { if (await c.ev('!!(' + expr + ')')) return true; await fast(c, 2); } catch (e) { /* loading */ } await sleep(100); } return false; }
async function wait(c, expr, ms = 120000) { for (let t = 0; t < ms; t += 200) { try { if (await c.ev('!!(' + expr + ')')) return true; } catch (e) { /* the page is loading */ } await sleep(200); } return false; }
const slot = (c, i) => c.ev('(function(){var M=EP.App.M; return M.HEAP32[(M._ec_saves()>>2)+' + i + '];})()');
const SRC = cartSource();
// the page with the cart in it, its blocks ready; returns the tab
async function startPage(opts = {}) {
  const c = await openTab(ADDR[opts.at || 0], opts.beforeLoad);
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

// ---- the Saves panel: its two buttons, a file taken from the download and one given to the picker
const CAPTURE = '(function(){ window.__files = []; var o = URL.createObjectURL; URL.createObjectURL = function (b) { b.text().then(function (t) { window.__files.push(t); }); return o.call(URL, b); }; })();';
const said = (c) => c.ev('document.getElementById("savesMsg").textContent');
async function saysSoon(c, re, ms = 30000) { let t = ''; for (let i = 0; i < ms; i += 200) { t = await said(c); if (re.test(t)) return t; await sleep(200); } return 'NOT SAID, but: ' + t; }
async function exported(c) {
  const n = await c.ev('window.__files.length');
  await c.ev('document.getElementById("savesPanel").open = true, document.getElementById("btnWorldsExport").click()');
  if (!(await wait(c, 'window.__files.length > ' + n, 30000))) return '';
  return c.ev('window.__files[window.__files.length - 1]');
}
async function give(c, text) {
  await c.ev('(function(){ document.getElementById("savesMsg").textContent = ""; var d = new DataTransfer(); d.items.add(new File([' + JSON.stringify(text) + '], "worlds.txt")); var i = document.getElementById("worldsFile"); i.files = d.files; i.dispatchEvent(new Event("change")); })()');
}
const asked = (c) => c.ev('document.getElementById("savesAsk").hidden ? "" : document.getElementById("savesAskText").textContent');
const yes = (c) => c.ev('document.getElementById("savesAskYes").click()');
async function state(c) { await ready(c); return { sum: await sum(c), stage: await stageNumber(c), big: await slot(c, 43) }; }
const same = (a, b) => a.sum === b.sum && a.stage === b.stage && a.big === b.big;

// 1. a world at the first address, in a file
let t = await startPage({ beforeLoad: CAPTURE, label: 'the first address' });
await build(t); await build(t); await build(t);
await waitTicking(t, 'EP.App.M._ec_reg_saved() === 0', 40000);
const one = { sum: await sum(t), stage: await stageNumber(t), big: 3 };
const file1 = await exported(t);
check(/^\{"format":"ember-pocket-worlds","version":1,/.test(file1) && /\nB 9 /.test(file1) && /\nR /.test(file1) && /\nEND \d+\n$/.test(file1), 'the file holds the big save and the regions (' + file1.length + ' characters, ' + (file1.match(/\nR /g) || []).length + ' regions)');

// 2. at the other address nothing is there: no backup, the same world
let u = await startPage({ beforeLoad: CAPTURE, at: 1, label: 'the other address' });
const fresh = await sum(u);
check(fresh !== one.sum, 'the other address has a land nobody has built in');
await give(u, file1.replace(/\nR (-?\d+) (-?\d+) (-?\d+) (\d+) (.{40})(.)/, (m, a, b, c2, d, e, f) => '\nR ' + a + ' ' + b + ' ' + c2 + ' ' + d + ' ' + e + (f === 'A' ? 'B' : 'A')));
check(/is damaged/.test(await saysSoon(u, /import/)) && !(await asked(u)), 'a file with one wrong letter is refused, nothing is asked: ' + (await said(u)));
await give(u, file1.slice(0, file1.length >> 1));
check(/^Could not import/.test(await saysSoon(u, /import/)) && !(await asked(u)), 'a file that is cut off is refused: ' + (await said(u)));
await give(u, file1.replace('"id":"hello"', '"id":"homefire"'));
check(/Open that cart/.test(await saysSoon(u, /Open/)) && !(await asked(u)), 'the worlds of another cart are not taken here: ' + (await said(u)));
check((await sum(u)) === fresh, 'and none of them changed a block');
await give(u, file1);
check(await wait(u, '!document.getElementById("savesAsk").hidden', 20000), 'the page asks before it imports');
await yes(u);
check(/^Imported/.test(await saysSoon(u, /^Imported|^Could not|reload/)), 'imported: ' + (await said(u)));
let got = await state(u);
check(same(got, one), 'the same blocks, the same big save and the same small slots at the other address (' + JSON.stringify(got) + ' for ' + JSON.stringify(one) + ')');
await closeTab(u);
u = await startPage({ beforeLoad: CAPTURE, at: 1, label: 'the other address again' });
got = await state(u);
check(same(got, one), 'and after the page is loaded again (' + JSON.stringify(got) + ')');

// 3. over worlds that are there: asked, put into a file first; that file brings them back
await build(t); await build(t);
await waitTicking(t, 'EP.App.M._ec_reg_saved() === 0', 40000);
const two = { sum: await sum(t), stage: await stageNumber(t), big: 5 };
await waitBlob(t, 9, two.big, 10000);
const n0 = await t.ev('window.__files.length');
await give(t, file1);
await wait(t, '!document.getElementById("savesAsk").hidden', 20000);
check(/go to a file first/.test(await asked(t)), 'over worlds that are there the question says what happens to them: ' + (await asked(t)));
await yes(t);
check(/The ones from before are in/.test(await saysSoon(t, /^Imported|^Could not|reload/)), 'replaced: ' + (await said(t)));
const backup = (await wait(t, 'window.__files.length > ' + n0, 5000)) ? await t.ev('window.__files[' + n0 + ']') : '';
got = await state(t);
check(same(got, one), 'the worlds of the file are in the place of the ones that were there (' + JSON.stringify(got) + ')');
await give(t, backup);
await wait(t, '!document.getElementById("savesAsk").hidden', 20000); await yes(t);
await saysSoon(t, /^Imported|^Could not|reload/);
got = await state(t);
check(same(got, two), 'the file made before the import brings the replaced worlds back (' + JSON.stringify(got) + ' for ' + JSON.stringify(two) + ')');
check(!t.logs.length && !u.logs.length, 'no exception in the pages (' + t.logs.concat(u.logs).slice(0, 2).join(' ') + ')');
await closeTab(t); await closeTab(u);

// 3.5. single-world LWD1 picker and merge UI into an existing world list (no replacement)
{
  const WF = require(path.join(root, 'web', 'console', 'world_file.js'));
  const RS = require(path.join(root, 'web', 'console', 'region_store.js'));
  const makeDir = (recs, opts) => {
    const o = opts || {};
    const b = new Uint8Array(832), dv = new DataView(b.buffer);
    dv.setInt32(0, 0x3144574C, true); dv.setInt32(4, o.ver || 1, true);
    dv.setInt32(8, recs.length, true); dv.setInt32(12, o.nextId || (4000 + recs.length), true);
    dv.setInt32(20, o.clock || 10, true);
    recs.forEach((rc, i) => {
      const base = 64 + i * 64, w = base >> 2;
      dv.setInt32((w + 0) * 4, rc.id, true); dv.setInt32((w + 1) * 4, rc.slot, true);
      dv.setInt32((w + 2) * 4, rc.ver || 1, true); dv.setInt32((w + 3) * 4, rc.seed, true);
      dv.setInt32((w + 4) * 4, rc.ord || 0, true); dv.setInt32((w + 5) * 4, rc.day || 0, true);
      const nb = Buffer.from(rc.name || ''), sb = Buffer.from(rc.text || '');
      dv.setInt32((w + 7) * 4, nb.length, true); dv.setInt32((w + 8) * 4, sb.length, true);
      nb.copy(b, base + 36); sb.copy(b, base + 48);
    });
    let h = 17;
    for (let i = 0; i < 208; i++) if (i !== 7) { h = (h * 31 + dv.getInt32(i * 4, true) + i) % 2147483648; if (h < 0) h += 2147483648; }
    dv.setInt32(28, h, true);
    return b;
  };
  const makeLL = (seed, ver, worldId, tag) => {
    const b = new Uint8Array(8460), dv = new DataView(b.buffer);
    dv.setInt32(0, 0x31474C43, true); dv.setInt32(4, 4, true);
    dv.setInt32(1899 * 4, 0x57444531, true); dv.setInt32(1900 * 4, 3, true);
    dv.setInt32(1913 * 4, seed, true); dv.setInt32(1914 * 4, ver, true); dv.setInt32(1917 * 4, worldId, true);
    b[8200] = tag;
    return b;
  };
  const makeReg = (len, fill) => { const b = new Uint8Array(len); b.fill(fill); return b; };
  const putIdb = (c, entries) => c.ev(`(function(){
    const entries = ${JSON.stringify(entries.map((e) => ({ k: e.k, counter: e.counter, crc: e.crc, extra: e.extra || {}, b64: Buffer.from(e.bytes).toString('base64') })))};
    const dec = (s) => { const r = atob(s), u = new Uint8Array(r.length); for (let i = 0; i < r.length; i++) u[i] = r.charCodeAt(i); return u; };
    return new Promise((resolve, reject) => {
      const open = indexedDB.open('ember-pocket-blobs', 1);
      open.onupgradeneeded = () => { if (!open.result.objectStoreNames.contains('b')) open.result.createObjectStore('b'); };
      open.onerror = () => reject(open.error || new Error('open failed'));
      open.onsuccess = () => {
        const db = open.result, tx = db.transaction('b', 'readwrite'), os = tx.objectStore('b');
        for (const e of entries) os.put(Object.assign({ counter: e.counter, crc: e.crc, bytes: dec(e.b64) }, e.extra), e.k);
        tx.oncomplete = () => { db.close(); resolve(true); };
        tx.onerror = tx.onabort = () => { db.close(); reject(tx.error || new Error('put failed')); };
      };
    });
  })()`);
  const dumpIdb = (c, prefix) => c.ev(`(function(){
    return new Promise((resolve, reject) => {
      const open = indexedDB.open('ember-pocket-blobs', 1);
      open.onerror = () => reject(open.error || new Error('open failed'));
      open.onsuccess = () => {
        const db = open.result, tx = db.transaction('b', 'readonly'), os = tx.objectStore('b'), out = {};
        const cur = os.openCursor(IDBKeyRange.bound(${JSON.stringify(prefix)}, ${JSON.stringify(prefix + '\uffff')}));
        cur.onsuccess = () => {
          const r = cur.result;
          if (!r) return;
          const u = r.value && r.value.bytes ? new Uint8Array(r.value.bytes) : new Uint8Array(0);
          let s = '';
          for (let i = 0; i < u.length; i += 4096) s += String.fromCharCode.apply(null, u.subarray(i, i + 4096));
          out[String(r.key)] = { counter: r.value.counter, b64: btoa(s) };
          r.continue();
        };
        tx.oncomplete = () => { db.close(); resolve(out); };
        tx.onerror = tx.onabort = () => { db.close(); reject(tx.error || new Error('read failed')); };
      };
    });
  })()`);
  const m = await openTab(ADDR[3], CAPTURE);
  check(await wait(m, 'window.EP && EP.App && EP.App.state && EP.App.state.loaded && EP.WorldFile && document.getElementById("savesAskOne")', 30000), 'single-world import tab is up');
  await m.ev('(function(){ var s=document.getElementById("cartPick"); s.value="hello"; s.dispatchEvent(new Event("change",{bubbles:true})); })()');
  check(await wait(m, 'EP.App.state.cartId === "hello" && EP.App.state.loaded', 30000), 'hello cart loaded for single-world import check');
  const P = 'ember-pocket:v1:blob:hello:';
  const exDir = makeDir([
    { id: 4000, slot: 3, ver: 1, seed: 100, ord: 1, name: 'HOME', text: '100' },
    { id: 4001, slot: 5, ver: 2, seed: 200, ord: 5, name: 'MINE', text: 'MINE' }
  ], { nextId: 4002, clock: 5 });
  const exMine = makeLL(200, 2, 4001, 2), exReg = makeReg(24, 0x55);
  await putIdb(m, [
    { k: P + '4a', counter: 2, crc: RS.crc32(exDir), bytes: exDir },
    { k: P + '3a', counter: 1, crc: RS.crc32(makeLL(100, 1, 4000, 1)), bytes: makeLL(100, 1, 4000, 1) },
    { k: P + '5a', counter: 1, crc: RS.crc32(exMine), bytes: exMine },
    { k: P + 'reg:4001:0:0:a', counter: 1, crc: RS.crc32(exReg), bytes: exReg, extra: { world: '4001', rx: 0, rz: 0 } }
  ]);
  const srcDir = makeDir([
    { id: 4000, slot: 3, ver: 1, seed: -1, ord: 1, day: 0, name: 'HOME', text: '' },
    { id: 4001, slot: 5, ver: 2, seed: 777, ord: 9, day: 12, name: 'COVE', text: 'LANTERN' },
    { id: 4002, slot: 6, ver: 2, seed: 888, ord: 4, day: 3, name: 'PEAK', text: 'PEAK' }
  ], { nextId: 4003, clock: 10 });
  const meta = { id: 'hello', origin: 'official', title: 'HELLO', slots: [] };
  const srcFile = WF.build(meta, {
    blobs: [
      { slot: 4, bytes: srcDir },
      { slot: 5, bytes: makeLL(777, 2, 4001, 22) },
      { slot: 6, bytes: makeLL(888, 2, 4002, 33) }
    ],
    regions: [
      { world: '4001', rx: 1, rz: -2, bytes: makeReg(32, 0x22) },
      { world: '4002', rx: -1, rz: 0, bytes: makeReg(24, 0x33) }
    ]
  }, '2026-12-31T00:00:00.000Z').join('');
  await m.ev('document.getElementById("savesPanel").open = true');
  await give(m, srcFile);
  check(await wait(m, '!document.getElementById("savesAsk").hidden && !document.getElementById("savesAskOne").hidden', 20000), 'LWD1 import shows the inline single-world picker (msg: ' + (await said(m)) + ')');
  const pickInfo = await m.ev(`(function(){
    var list = document.getElementById('savesAskList'), one = document.getElementById('savesAskOne'), y = document.getElementById('savesAskYes');
    var dead = list.querySelector('input[value="4000"]');
    return { text: list.textContent, oneText: one.textContent, yesText: y.textContent, unstartedDisabled: !!(dead && dead.disabled) };
  })()`);
  check(pickInfo.oneText === 'Import one world' && pickInfo.yesText === 'Replace all worlds' &&
    /COVE/.test(pickInfo.text) && /LANTERN/.test(pickInfo.text) && /777/.test(pickInfo.text) && /land 2/.test(pickInfo.text) &&
    /not started/.test(pickInfo.text) && pickInfo.unstartedDisabled, 'picker displays name, seed, version and disables unstarted world');
  // Replace all worlds chains into the existing replace confirmation flow
  await yes(m);
  check(await wait(m, 'document.getElementById("savesAskOne").hidden && document.getElementById("savesAskYes").textContent === "Replace"', 5000) &&
    /go to a file first/.test(await asked(m)), 'Replace all worlds chains into the existing replace confirmation prompt');
  await m.ev('document.getElementById("savesAskNo").click()');
  check(/Nothing changed/.test(await saysSoon(m, /Nothing changed/, 5000)), 'cancelling replace confirmation changes nothing');
  // Mismatched seed error via status line
  const badSeedFile = WF.build(meta, {
    blobs: [
      { slot: 4, bytes: srcDir },
      { slot: 5, bytes: makeLL(999, 2, 4001, 22) }
    ],
    regions: []
  }, '').join('');
  await give(m, badSeedFile);
  await wait(m, '!document.getElementById("savesAsk").hidden && !document.getElementById("savesAskOne").hidden', 20000);
  await m.ev('document.querySelector(\'#savesAskList input[value="4001"]\').click(); document.getElementById("savesAskOne").click();');
  check(/Could not import.*does not match.*Nothing changed/.test(await saysSoon(m, /Could not import/, 20000)), 'mismatched seed is refused cleanly via status line');
  // Newer LWD1 directory format error via status line
  const newerDir = makeDir([{ id: 4000, slot: 3, ver: 1, seed: 42, ord: 1, name: 'HOME', text: '42' }], { ver: 2 });
  await give(m, WF.build(meta, { blobs: [{ slot: 4, bytes: newerDir }], regions: [] }, '').join(''));
  check(/newer version/.test(await saysSoon(m, /Could not import/, 10000)) && !(await asked(m)), 'newer LWD1 world list format is refused cleanly via status line');
  // A file whose land has no room here (33 pieces of 1 MB, which are kept twice): one world of it and all of it are refused, both numbers are said, nothing is changed
  const land0 = JSON.stringify(Object.entries(await dumpIdb(m, P)).sort());
  const giveLarge = () => m.ev(`(function () {
    const W = EP.WorldFile, u8 = function (b) { return Uint8Array.from(atob(b), function (c) { return c.charCodeAt(0); }); }, regions = [];
    for (let i = 0; i < 33; i++) regions.push({ world: '4001', rx: i, rz: 0, bytes: new Uint8Array(1048576) });
    const parts = W.build(${JSON.stringify(meta)}, { blobs: [{ slot: 4, bytes: u8('${Buffer.from(srcDir).toString('base64')}') }, { slot: 5, bytes: u8('${Buffer.from(makeLL(777, 2, 4001, 22)).toString('base64')}') }], regions: regions }, '');
    const d = new DataTransfer(); d.items.add(new File(parts, 'large.txt', { type: 'text/plain' }));
    const i = document.getElementById('worldsFile'); i.files = d.files; i.dispatchEvent(new Event('change', { bubbles: true })); })()`);
  await giveLarge();
  await wait(m, '!document.getElementById("savesAsk").hidden && !document.getElementById("savesAskOne").hidden', 60000);
  await m.ev('document.querySelector(\'#savesAskList input[value="4001"]\').click(); document.getElementById("savesAskOne").click();');
  check(/Could not import large.txt: it does not fit. Together .* needs 67 MB, and there is room for 64 MB.*Nothing changed/.test(await saysSoon(m, /Could not import large/, 60000)), 'a world with no room here is refused with both numbers: ' + (await said(m)));
  await giveLarge();
  await wait(m, '!document.getElementById("savesAsk").hidden && !document.getElementById("savesAskOne").hidden', 60000);
  await yes(m);
  check(/it does not fit. It needs 66 MB, and there is room for 64 MB.*Nothing changed/.test(await saysSoon(m, /It needs/, 20000)) && !(await asked(m)), 'all worlds of that file as well, before anything is asked or downloaded: ' + (await said(m)));
  check(JSON.stringify(Object.entries(await dumpIdb(m, P)).sort()) === land0, 'and the worlds that are here stay as they were');
  // Successful single-world merge preserving existing worlds
  await give(m, srcFile);
  await wait(m, '!document.getElementById("savesAsk").hidden && !document.getElementById("savesAskOne").hidden', 20000);
  await m.ev('document.querySelector(\'#savesAskList input[value="4001"]\').click(); document.getElementById("savesAskOne").click();');
  check(/^Imported COVE from .*Existing worlds were kept/.test(await saysSoon(m, /^Imported COVE|^Could not/, 30000)), 'single-world merge reports success: ' + (await said(m)));
  const after = await dumpIdb(m, P);
  const dA = after[P + '4a'], dB = after[P + '4b'];
  const bestDir = (!dA || (dB && dB.counter > dA.counter)) ? dB : dA;
  const afterWorlds = WF.listWorlds({ blobs: [{ slot: 4, bytes: Buffer.from(bestDir.b64, 'base64') }], regions: [] });
  const slot6 = after[P + '6a'] ? Buffer.from(after[P + '6a'].b64, 'base64') : null;
  const slot5 = after[P + '5a'] ? Buffer.from(after[P + '5a'].b64, 'base64') : null;
  const regMine = after[P + 'reg:4001:0:0:a'] ? Buffer.from(after[P + 'reg:4001:0:0:a'].b64, 'base64') : null;
  const regCove = after[P + 'reg:4002:1:-2:a'] ? Buffer.from(after[P + 'reg:4002:1:-2:a'].b64, 'base64') : null;
  check(afterWorlds.length === 3 && afterWorlds[0].name === 'COVE' && afterWorlds[0].id === 4002 && afterWorlds[0].slot === 6 &&
    afterWorlds[0].text === 'LANTERN' && afterWorlds.some((w) => w.name === 'MINE' && w.id === 4001) && afterWorlds.some((w) => w.name === 'HOME' && w.id === 4000),
    'single-world merge adds COVE to existing HOME and MINE without replacing them');
  check(slot5 && slot5[8200] === 2 && regMine && regMine[0] === 0x55 &&
    slot6 && new DataView(slot6.buffer, slot6.byteOffset, slot6.byteLength).getInt32(1917 * 4, true) === 4002 && slot6[8200] === 22 &&
    regCove && regCove[0] === 0x22 && !after[P + 'reg:4002:-1:0:a'],
    'single-world merge patches new world id, remaps only its regions, and leaves existing data intact');
  // Full 12/12 error via status line
  const fullRecs = [{ id: 4000, slot: 3, ver: 1, seed: 1, ord: 1, name: 'HOME', text: '1' }];
  for (let i = 0; i < 11; i++) fullRecs.push({ id: 4001 + i, slot: 5 + i, ver: 2, seed: 10 + i, ord: 2 + i, name: 'W' + i, text: String(10 + i) });
  const fullDir = makeDir(fullRecs, { nextId: 4012, clock: 20 });
  await putIdb(m, [{ k: P + '4a', counter: 10, crc: RS.crc32(fullDir), bytes: fullDir }, { k: P + '4b', counter: 9, crc: RS.crc32(fullDir), bytes: fullDir }]);
  await give(m, srcFile);
  await wait(m, '!document.getElementById("savesAsk").hidden && !document.getElementById("savesAskOne").hidden', 20000);
  await m.ev('document.querySelector(\'#savesAskList input[value="4001"]\').click(); document.getElementById("savesAskOne").click();');
  check(/12 world slots.*Nothing changed/.test(await saysSoon(m, /Could not import/, 20000)), 'full 12/12 world list refuses single-world merge cleanly via status line');
  check(!m.logs.length, 'no exception in single-world import tab (' + m.logs.slice(0, 2).join(' ') + ')');
  await closeTab(m);

  // 3.6. a world that was really played: CAIRNLIGHT, four crates, two of them filled, a bundle on the ground, a tower. The game itself makes it (the driver of cairnlight_stores_test.cjs, the same module as
  // the page's), it goes into a file, and the page of another browser, which has a HOME of its own, adds it as one world. Then the game on that page plays it; and the driver reads that browser's store and counts
  process.argv[2] = root; process.argv[3] = MODULE_DIR ? path.join(MODULE_DIR, 'ember_console.js') : path.join(root, 'web', 'console', 'ember_console.js');
  const S = require(path.join(root, 'console', 'tests', 'cairnlight_stores_test.cjs')), K = S.K, F1 = S.FLOOR + 1;
  await S.open();
  const gather = (host) => {
    const blobs = [], regions = new Map();
    for (let i = 0; i < 16; i++) { const b = host.bs.best(i); if (b && b.bytes.length) blobs.push({ slot: i, bytes: Uint8Array.from(b.bytes) }); }
    for (const [k, v] of host.be.m) { const q = /reg:(-?\d+):(-?\d+):(-?\d+):[ab]$/.exec(k); if (!q) continue; const id = q.slice(1).join(':'), o = regions.get(id); if (!o || o.counter < v.counter) regions.set(id, { world: q[1], rx: +q[2], rz: +q[3], counter: v.counter, bytes: v.bytes }); }
    return { blobs, regions: [...regions.values()] };
  };
  const leave = async (q) => { await S.save(q.s); await S.run(q.s, 300, 0); await S.press(q.s, S.BTN.START, 3); await S.press(q.s, S.BTN.B, 3); await S.run(q.s, 300, 0); await S.kill(q.s, q.host); return gather(q.host); };
  const g = await S.fresh(), { s, bx, bz } = g, ids = [K.I_TIN, K.I_RESIN, K.I_BRONZE, K.I_SILK];
  await S.give(s, 0, K.B_CRATE, 4); for (let i = 0; i < 4; i++) await S.put(s, K.B_CRATE, bx - 6 + 3 * i, bz - 4);
  await S.give(s, 1, K.I_TIN, 50); await S.give(s, 2, K.I_RESIN, 44); for (const i of [1, 2]) { await S.cmd(s, 601, bx - 9 + 3 * i, F1, bz - 4); await S.cmd(s, 602, i, 1); await S.cmd(s, 603); }
  await S.settle(s); await S.give(s, 3, K.I_SILK, 21); await S.cmd(s, 601, bx, F1, bz - 4); await S.cmd(s, 602, 3, 1); await S.cmd(s, 603);          // (two crates lie in the land, one is still in the game's own block)
  await S.cmd(s, 609, K.I_BRONZE, 31, bx + 6, F1, bz + 6); for (let y = 0; y < 9; y++) await S.cmd(s, 16, bx + 9, F1 + y, bz - 9, K.B_SLATE);
  await S.cmd(s, 120, bx, F1, bz, 0, 0); const owned = await S.countHere(s), played = WF.build({ id: 'cairnlight', origin: 'official', title: 'CAIRNLIGHT', slots: [] }, await leave(g), '2027-01-01T00:00:00.000Z').join('');
  const own = await leave(await S.fresh()), CP = 'ember-pocket:v1:blob:cairnlight:';
  const addOne = async (at, label) => {
    const c = await openTab(ADDR[at], CAPTURE);
    await wait(c, 'window.EP && EP.App && EP.App.state && EP.App.state.loaded && EP.WorldFile', 30000);
    await putIdb(c, own.blobs.map((b) => ({ k: CP + b.slot + 'a', counter: 1, crc: RS.crc32(b.bytes), bytes: b.bytes })).concat(own.regions.map((q) => ({ k: CP + 'reg:' + q.world + ':' + q.rx + ':' + q.rz + ':a', counter: 1, crc: RS.crc32(q.bytes), bytes: q.bytes, extra: { world: q.world, rx: q.rx, rz: q.rz } }))));
    await c.ev('(function(){ var s=document.getElementById("cartPick"); s.value="cairnlight"; s.dispatchEvent(new Event("change",{bubbles:true})); })()');
    await wait(c, 'EP.App.state.cartId === "cairnlight" && EP.App.state.loaded', 60000);
    await c.ev('document.getElementById("savesPanel").open = true'); await give(c, played);
    await wait(c, '!document.getElementById("savesAsk").hidden && !document.getElementById("savesAskOne").hidden', 20000);
    const list = await c.ev('document.getElementById("savesAskList").textContent');
    await c.ev('document.querySelector(\'#savesAskList input[value="4000"]\').click(); document.getElementById("savesAskOne").click();');
    const told = await saysSoon(c, /^Imported HOME|^Could not/, 30000);
    await wait(c, 'EP.App.state.cartId === "cairnlight" && EP.App.state.loaded', 60000);
    // the game on the page plays the world that was added (the one played last stands on the title): A, and its land is made
    for (let i = 0; i < 40 && !(await c.ev('EP.App.M._ec_vox_info(9) >= 64')); i++) { await c.ev('EP.App.step(16, 2)'); await fast(c, 3); }
    await fast(c, 30); const bits = await saved(c), dump = await dumpIdb(c, CP), host = new S.Host();
    check(!c.logs.length, label + ': no exception (' + c.logs.slice(0, 2).join(' ') + ')'); await closeTab(c);
    for (const [k, v] of Object.entries(dump)) {
      const key = k.slice(CP.length), bytes = new Uint8Array(Buffer.from(v.b64, 'base64')), q = /^reg:(-?\d+):(-?\d+):(-?\d+):[ab]$/.exec(key), b = /^(\d+)([ab])$/.exec(key);
      if (q) host.be.m.set('h:' + key, { world: q[1], rx: +q[2], rz: +q[3], counter: v.counter, crc: RS.crc32(bytes), bytes }); else if (b) host.bs.slots[+b[1]][b[2]] = { counter: v.counter, bytes, torn: false };
    }
    const t = await S.boot(host); await S.toPlay(t); await S.go(t, bx, F1, bz); await S.settle(t); const now = await S.booksOf(t, [[bx, bz]]); let tower = 0;
    for (let y = 0; y < 9; y++) if ((await S.cmd(t, 14, bx + 9, F1 + y, bz - 9, 0))[0] === K.B_SLATE) tower++;
    host.drv.unbind(); return { list, told, bits, crates: now.crates, tower, have: S.show(now.t, ids), ok: now.crates === 4 && tower === 9 && S.same(now.t, owned, ids) };
  };
  const a = await addOne(6, 'a played world');
  check(/land 2,|land 2$|land 2[^0-9]/.test(a.list) && !/land 102/.test(a.list), 'the chooser says land 2 of a world whose number is 102 (' + a.list.slice(0, 80) + ')');
  check(/^Imported HOME/.test(a.told) && a.ok && (a.bits & 4) === 0, 'a world that was played is added as one world: its four crates, all that lies in them, the bundle and the tower are there (' + JSON.stringify([a.crates, a.tower, a.have, a.bits]) + ' of ' + S.show(owned, ids) + ')');
  brokenNumber = true; const b = await addOne(7, 'the control'); brokenNumber = false;
  control(!b.ok && (b.bits & 4) !== 0, 'an import that leaves the old number of the world in its regions: its land is damaged to the game (' + JSON.stringify([b.crates, b.tower, b.have, b.bits]) + ')');
}

// 4. the control
brokenImport = true;
u = await startPage({ beforeLoad: CAPTURE, at: 2, label: 'the control, a third address: the page keeps its scripts at an address it has seen' });
await give(u, backup); await wait(u, '!document.getElementById("savesAsk").hidden', 20000); await yes(u);
await saysSoon(u, /^Imported|^Could not|reload/);
got = await state(u);
control(!same(got, two), 'an import that forgets the regions');
await closeTab(u);
brokenImport = false;

// 5. the save of the last moment (web/console/blob_leave.js) and the blocks it speaks of. A piece is built in the very moment the page is left, the browser drops every write of that
// moment, and the region's journal is refused (no room for it): the big save must not come alone. Where the journal takes the region, both come.
// __dead: the page is gone; what it still does before its tab is closed reaches no storage.
const LAST = (refuse) => '(function(){ window.__drop = window.__dead = false; window.__open = 0; ["put", "add"].forEach(function (n) { var p = IDBObjectStore.prototype[n]; IDBObjectStore.prototype[n] = function (v, k) { var tx = this.transaction; if (String(k).indexOf("blob:") >= 0) { if (window.__drop) { try { tx.abort(); } catch (e) {} return {}; } window.__open++; var d = function () { window.__open--; }; tx.addEventListener("complete", d); tx.addEventListener("abort", d); } return p.apply(this, arguments); }; });' +
  ' var s = Storage.prototype.setItem, q = Storage.prototype.removeItem; Storage.prototype.removeItem = function () { if (!window.__dead) q.apply(this, arguments); }; Storage.prototype.setItem = function (k, v) { if (window.__dead) return; if (' + refuse + ' && window.__drop && String(k).indexOf(":regj:") >= 0) { var e = new Error("full"); e.name = "QuotaExceededError"; throw e; } return s.apply(this, arguments); }; })();';
async function lastMoment(at, refuse, label) {
  let c = await startPage({ beforeLoad: LAST(refuse), at, label });
  await build(c); await build(c);
  const stored = await waitTicking(c, 'EP.App.M._ec_reg_saved() === 0 && EP.App.M._ec_blob_pending(9) === 0 && window.__open === 0 && EP.App.M.HEAP32[(EP.App.M._ec_saves() >> 2) + 44] === EP.App.M._ec_blob_counter(9)', 40000);   // (the last: the store has answered for the newest save. Between the moment a save is taken and the moment its write begins nothing is pending and nothing is open)
  check(stored, label + ': two pieces are stored');
  const before = { sum: await sum(c), big: 2 };
  await c.ev('window.__drop = true; EP.App.step(32, 4); EP.App.step(0, 2); window.dispatchEvent(new Event("pagehide")); (async function () { for (var i = 0; i < 20; i++) await null; window.__dead = true; })()');
  await closeTab(c);
  c = await startPage({ at, label: label + ', the next start' });
  const now = await state(c);
  await closeTab(c);
  return { blocks: now.sum === before.sum ? 'old' : 'new', save: now.big === 3 ? 'new' : now.big === 2 ? 'old' : 'other ' + now.big };
}
{
  let r = await lastMoment(4, false, 'the last moment');
  check(r.blocks === 'new' && r.save === 'new', 'every write of the last moment was dropped: the next start has the blocks and the big save of that moment (blocks ' + r.blocks + ', save ' + r.save + ')');
  r = await lastMoment(3, true, 'the last moment, no room for the region');
  check(r.blocks === 'old' && r.save === 'old', 'the region could not be kept: the big save does not come alone (blocks ' + r.blocks + ', save ' + r.save + ')');
  looseForgotten = true;
  r = await lastMoment(5, true, 'the control of the last moment');
  control(r.blocks === 'old' && r.save === 'new', 'an app.js that does not ask whether the regions are kept: the save of one moment beside the blocks of another (blocks ' + r.blocks + ', save ' + r.save + ')');
}
console.log(fails ? 'worlds_check: FAIL (' + fails + ')' : 'worlds_check: PASS');
A.close();
process.exit(fails ? 1 : 0);
