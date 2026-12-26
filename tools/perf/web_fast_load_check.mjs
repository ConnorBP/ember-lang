// node tools/perf/web_fast_load_check.mjs [repo_root]   HS=/usr/bin/chromium OUT=<fresh empty folder> SITE=<staged site whose modules are the lazy ones> [PORT=9821 DBG=9823]
// The page with a web module that holds the launcher only (the games are carts/NAME.ember, checked against carts/index.json), in a real browser:
//   A  the launcher starts, the module is given the baseline hash of every game, and every game is fetched once, quietly, after the first picture;
//   B  a game is opened from the picker: it runs, and it is compiled to WebAssembly (a bundled game stays official);
//   C  with the network gone, another game opens from what the page holds;
//   D1 a game whose first copy is one byte off starts after one more request past the caches; D2 (control) a game that is off every time is refused, the page says
//      so and stays in the launcher, and the next try with the right file works;
//   E  ?cart=NAME opens a game that is not in the module at the start;
//   F  a list that does not match its files (a half-updated site): same as D2;
//   G  the same with the pure-JavaScript module (?js=1); H  the scoreboard of a fetched game (SITE_OLD: a staged site with a module that holds every text).
// Serves SITE, gzip is not needed here. Never the user's browser.
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { launch, sleep } from '../display/gl/cdp.mjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT to a fresh folder');
const SITE = process.env.SITE ? path.resolve(process.env.SITE) : null; if (!SITE) throw new Error('set SITE to a staged site (tools/stage_console_site.sh) with the web modules built from this tree');
const PORT = +(process.env.PORT || 9821), DBG = +(process.env.DBG || 9823);
const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.ember': 'text/plain', '.woff2': 'font/woff2', '.png': 'image/png', '.svg': 'image/svg+xml', '.webmanifest': 'application/manifest+json' };
let mutate = null;   // (pathname, bytes, search) -> bytes: a change to what the server sends, per phase
const hits = [];
const srv = http.createServer((q, r) => {
  const url = new URL(q.url, 'http://x'); let u = decodeURIComponent(url.pathname); if (u.endsWith('/')) u += 'index.html';
  const f = path.join(SITE, u);
  if (!f.startsWith(SITE + path.sep) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  hits.push(u);
  let body = fs.readFileSync(f); if (mutate) body = mutate(u, body, url.search);
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' }); r.end(body);
}).listen(PORT, '127.0.0.1');
const ORIGIN = 'http://127.0.0.1:' + PORT;
let fails = 0, checks = 0;
function check(c, m) { checks++; console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) fails++; }
const g = await launch(path.join(OUT, '.profile'), DBG);
const ev = (e) => g.ev(e);
const wait = async (expr, ms = 60000) => { for (let t = 0; t < ms; t += 100) { try { if (await ev('!!(' + expr + ')')) return true; } catch (e) { /* page not ready */ } await sleep(100); } return false; };
const logText = () => ev("Array.from(document.querySelectorAll('#logList li')).map(function (l) { return l.className + ': ' + l.textContent; }).join('\\n')");
const fresh = async (query) => {   // a new visit: empty storage, the server as it is now
  await g.send('Network.enable'); await g.send('Network.emulateNetworkConditions', { offline: false, latency: 0, downloadThroughput: -1, uploadThroughput: -1 });
  await g.send('Network.setBypassServiceWorker', { bypass: true });
  await g.send('Storage.clearDataForOrigin', { origin: ORIGIN, storageTypes: 'all' });
  await g.send('Page.navigate', { url: 'about:blank' }); await sleep(200);
  hits.length = 0;
  await g.send('Page.navigate', { url: ORIGIN + '/index.html' + (query || '') });
};
const state = () => ev('JSON.stringify(EP.App.state)').then(JSON.parse);
const pick = (id) => ev("(function () { var s = document.getElementById('cartPick'); s.value = '" + id + "'; s.dispatchEvent(new Event('change')); return s.value; })()");
const gamesFetched = () => hits.filter((u) => /^\/carts\/[a-z0-9_]+\.ember$/.test(u));
// counts the page's hand-over of the games' baseline hashes to the module (app.js giveBaselines): the module holds no text to hash
await g.send('Page.enable');
await g.send('Page.addScriptToEvaluateOnNewDocument', { source: `(function () { var f; Object.defineProperty(window, 'createEmberConsole', { configurable: true, get: function () { return f; },
  set: function (v) { f = function () { return v.apply(this, arguments).then(function (M) { var o = M._ec_catalog_baseline_sha; window.__baseCalls = [];
    if (o) M._ec_catalog_baseline_sha = function (a, b) { var r = o(a, b); window.__baseCalls.push(r); return r; }; return M; }); }; } }); })();` });
try {
  const idx = JSON.parse(fs.readFileSync(path.join(SITE, 'carts', 'index.json'), 'utf8')), N = idx.carts.length;
  // A
  await fresh();
  check(await wait('window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === "launcher"'), 'A: the launcher starts');
  check(await ev('EP.App.M._ec_cart_src_len(1)') === 0, 'A: the module holds no text of the second game (it is a lazy module)');
  check(gamesFetched().length === 0, 'A: no game was fetched before the first picture (' + gamesFetched().length + ' so far)');
  check(await wait('document.getElementById("cartPick").options.length >= ' + (N + 1)), 'A: the picker lists the launcher and all ' + N + ' games');
  for (let t = 0; t < 60 && gamesFetched().length < N; t++) await sleep(500);
  const names = gamesFetched().map((u) => u);
  check(names.length === N && new Set(names).size === N, 'A: every game was fetched once, quietly (' + names.length + ' of ' + N + ')');
  check(await wait('window.__baseCalls && window.__baseCalls.length === ' + N), 'A: the page handed the module the baseline hash of all ' + N + ' games');
  check((await ev('window.__baseCalls.every(function (r) { return r === 1; })')) === true, 'A: and the module took every one');
  // B
  await pick('ember_pong');
  check(await wait('EP.App.state.loaded && EP.App.state.cartId === "ember_pong"'), 'B: a game opened from the picker runs');
  check(await wait('EP.App.M._ec_wasm_stat(0) === 3', 30000), 'B: and it is compiled to WebAssembly (a bundled game is official: ' + (await ev('EP.App.M.UTF8ToString(EP.App.M._ec_backend_reason())')) + ')');
  await g.shot(path.join(OUT, 'b_ember_pong.png'));
  // C
  await g.send('Network.emulateNetworkConditions', { offline: true, latency: 0, downloadThroughput: 0, uploadThroughput: 0 });
  await pick('hello');
  check(await wait('EP.App.state.loaded && EP.App.state.cartId === "hello"'), 'C: with the network gone another game opens from what the page holds');
  check(!/err:/.test(await logText()), 'C: and the log holds no error');
  // D1: a bad copy once (a cache that holds one): the page asks again past the caches and the game runs
  let again = 0;
  // every copy under the first address is one byte off (a cache that holds a bad copy; the worker's own install may ask for it too); the second address (&again=1) is right
  mutate = (u, b, search) => { if (u === '/carts/ember_pong.ember' && /again=1/.test(search)) { again++; return b; } if (u === '/carts/ember_pong.ember') { const c = Buffer.from(b); c[100] ^= 1; return c; } return b; };
  await fresh('?cart=ember_pong');
  check(await wait('window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === "ember_pong"'), 'D1: a game whose first copy is one byte off still starts (asked again under another address)');
  check(again === 1, 'D1: the second try was made once (' + again + ')');
  // D2: the same byte off every time (control): refused, the launcher runs, the log says so, the next try with the right file runs the game
  mutate = (u, b) => { if (u === '/carts/ember_pong.ember') { const c = Buffer.from(b); c[100] ^= 1; return c; } return b; };
  await fresh('?cart=ember_pong');
  check(await wait('window.EP && EP.App && EP.App.state.loaded'), 'D2: the page starts although the asked-for game is changed by one byte every time');
  const sd = await state(), lg = await logText();
  check(sd.cartId === 'launcher', 'D2: it is the launcher that runs, not the changed game (' + sd.cartId + ')');
  check(/ember_pong/.test(lg) && /SHA-256/.test(lg) && /err/.test(lg), 'D2: the log says that the game was refused');
  mutate = null;
  await pick('ember_pong');
  check(await wait('EP.App.state.loaded && EP.App.state.cartId === "ember_pong"'), 'D2: the next try with the right file runs the game');
  // E
  await fresh('?cart=ember_pong');
  check(await wait('window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === "ember_pong"'), 'E: ?cart=NAME opens a game that the module does not hold');
  // G: the pure-JavaScript fallback module takes the same way
  await fresh('?js=1&cart=hello');
  check(await wait('window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === "hello" && EP.App.state.usingJS'), 'G: the pure-JavaScript module (?js=1) opens a game that it does not hold');
  // H: the scoreboard of a fetched game: the same answer as a module that holds every text (SITE_OLD)
  const lbProbe = async (site, label) => {
    await fresh('?cart=mosskeep');
    await wait('window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === "mosskeep"');
    return ev('JSON.stringify({ lb: EP.App.M._ec_lb_available(), bl: EP.App.M._ec_bootloader_mode(), vc: EP.App.M._ec_catalog_cart_version_code(0) })');
  };
  const lbNew = await lbProbe();
  if (process.env.SITE_OLD) {
    const srv2 = http.createServer((q, r) => { let u = decodeURIComponent(new URL(q.url, 'http://x').pathname); if (u.endsWith('/')) u += 'index.html'; const f = path.join(path.resolve(process.env.SITE_OLD), u); if (!fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; } r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream' }); r.end(fs.readFileSync(f)); }).listen(PORT + 1, '127.0.0.1');
    await g.send('Page.navigate', { url: 'about:blank' }); await sleep(200);
    await g.send('Page.navigate', { url: 'http://127.0.0.1:' + (PORT + 1) + '/index.html?cart=mosskeep' });
    await wait('window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === "mosskeep"');
    const lbOld = await ev('JSON.stringify({ lb: EP.App.M._ec_lb_available(), bl: EP.App.M._ec_bootloader_mode(), vc: EP.App.M._ec_catalog_cart_version_code(0) })');
    srv2.close();
    check(lbNew === lbOld, 'H: the scoreboard and catalog answers of a fetched game equal those of a module that holds the text (' + lbNew + ' / ' + lbOld + ')');
  } else console.log('note H: ' + lbNew + ' (set SITE_OLD to a site with the module that holds every text to compare)');
  // F
  mutate = (u, b) => { if (u === '/carts/index.json') { const j = JSON.parse(b.toString()); j.carts.find((c) => c.id === 'hello').sha256 = '0'.repeat(64); return Buffer.from(JSON.stringify(j)); } return b; };
  await fresh();
  check(await wait('window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === "launcher"'), 'F: a list that does not match its files: the launcher still starts');
  await pick('hello'); await sleep(1500);
  const sf = await state();
  check(sf.cartId === 'launcher' && /hello/.test(await logText()), 'F: the game that does not match is refused, the page stays in the launcher (' + sf.cartId + ')');
} finally { g.close(); srv.close(); }
console.log(checks + ' checks, ' + fails + ' failed');
console.log('web_fast_load_check: ' + (fails ? 'FAIL' : 'PASS'));
process.exit(fails ? 1 : 0);
