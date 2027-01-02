// node pwa_check.mjs : drives the STAGED site (tools/stage_console_site.sh output: manifest, icons, sw.js, plan_RETRO_CONSOLE 4.B.19) in
// chrome-headless-shell over CDP and checks the Progressive Web App parts against a real service worker.
//   HS=/path/to/chrome-headless-shell OUT=/some/dir [PORT=9651 DBG=9653] [SHOTS=/dir for the pictures] [ONLY=<regex of section names>] node tools/page_check/pwa_check.mjs [repo_root]
// It stages the repo's web/console/ twice into OUT (site1, and site2 from a copy with one file changed, the "next deploy") and serves
// them on PORT as the public host does (tools/pwa/pages_host.cjs: redirects, clean addresses, the 404 page): the site at /app/ (a subpath, so the worker's scope is /app/ and it never controls the
// other pages), the repo's own web/console/ at /unstaged/, and a probe page at /probe.html that is outside every scope, so it can read the
// registrations and caches of the origin without being a client that keeps a waiting worker waiting. "Offline" is the server dropping every
// connection while counting what asks, and the page target is offline too (CDP Network.emulateNetworkConditions, which leaves the worker's
// own fetches alone, hence the dropped connections, and stops the cross-origin web font): during it only page navigations may reach the
// server, and the page, a cart link, the lazy parts and the fallback module must still come from the cache.
// Sections, in order (each needs the ones before it): unstaged, embed (a fresh profile, nothing may register), halves (the program in two halves, whole and broken, in
// an embed, so that no worker is registered yet), refused (a worker that cannot be installed, visit after visit), register, made, offline, js, clock (the first tick), oneversion (a page and the games of its version on a line that hangs), missing (an update that lacks a file), short (visits of a moment), update.
// Runs on node 20 (the WebSocket flag is added by a re-run) and later. Never the user's browser, ports 9651-9675 only.
if (typeof WebSocket === 'undefined') {
  const { spawnSync } = await import('node:child_process');
  const again = spawnSync(process.execPath, ['--experimental-websocket', ...process.argv.slice(1)], { stdio: 'inherit' });
  process.exit(again.status === null ? 1 : again.status);
}
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import crypto from 'node:crypto';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
import { launch, sleep, endBrowser } from '../display/gl/cdp.mjs';
import { openGame, tool } from './person.mjs';
import pagesHost from '../pwa/pages_host.cjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9651), DBG = +(process.env.DBG || 9653);
const SHOTS = process.env.SHOTS || path.join(OUT, 'shots');
fs.mkdirSync(SHOTS, { recursive: true });

// ---- the two builds of the site ----
process.env.EMBER_WORKER = 'on';   // (whatever tools/pwa/worker_mode says: this is about the worker; the section "off" is about the site without it)
const stage = (from, name) => {
  const out = path.join(OUT, name);
  fs.rmSync(out, { recursive: true, force: true });
  execFileSync('bash', [path.join(root, 'tools', 'stage_console_site.sh'), from, out], { stdio: ['ignore', 'ignore', 'inherit'] });
  fs.copyFileSync(path.join(root, 'tools', 'pages_404.html'), path.join(out, '404.html'));   // as tools/build_pages_site.sh does it, after the staging
  return out;
};
const site1 = stage(root, 'site1');
const next = path.join(OUT, 'next_root');
fs.rmSync(next, { recursive: true, force: true });
fs.cpSync(path.join(root, 'web', 'console'), path.join(next, 'web', 'console'), { recursive: true });
{ const f = path.join(next, 'web', 'console', 'display.js'); fs.writeFileSync(f, fs.readFileSync(f, 'utf8').replace("'use strict';", "'use strict';\n  void 'the next deploy';")); }
const site2 = stage(next, 'site2');
// a third deploy in which a game has changed: HELLO says so in a line of its own (section "oneversion")
const other = fs.mkdtempSync(path.join(OUT, 'other_root-'));
fs.cpSync(path.join(root, 'web', 'console'), path.join(other, 'web', 'console'), { recursive: true });
{
  const dir = path.join(other, 'web', 'console', 'carts'), list = JSON.parse(fs.readFileSync(path.join(dir, 'index.json'), 'utf8')), text = Buffer.concat([fs.readFileSync(path.join(dir, 'hello.ember')), Buffer.from('// the next version of this game\n')]), e = list.carts.find((c) => c.id === 'hello');
  e.len = text.length; e.sha256 = crypto.createHash('sha256').update(text).digest('hex');
  fs.writeFileSync(path.join(dir, 'hello.ember'), text); fs.writeFileSync(path.join(dir, 'index.json'), JSON.stringify(list));
}
const site3 = stage(other, 'site3');
const versionOf = (site) => /^const VERSION = '([0-9a-f]+)';$/m.exec(fs.readFileSync(path.join(site, 'sw.js'), 'utf8'))[1];
const V1 = versionOf(site1), V2 = versionOf(site2);

// ---- the host ----
const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.md': 'text/markdown', '.png': 'image/png', '.webmanifest': 'application/manifest+json', '.wasm': 'application/wasm' };
let wasmAs = null, half = 'ember_console.wasm';   // (bytes) -> { type, body, status }: what the server makes of that half of the program in the section "halves"
// What a host says for a file it does not have: an honest 404 with a page of its own (the site has one, tools/pages_404.html), or, without such a page, the start page with 200.
// The second answer may lie in a visitor's stores for a long time, so the page and its worker have to live with both.
const LOST = [['a 404', () => ({ status: 404, type: 'text/html', body: fs.readFileSync(path.join(root, 'tools', 'pages_404.html')) })], ['the start page and 200', () => ({ status: 200, type: 'text/html', body: fs.readFileSync(path.join(siteDir, 'index.html')) })]];
let lost = null;     // [the files the host does not have, its answer] (section "missing")
let siteDir = site1, offline = false;
let swDir = null;    // the site whose worker file is given; null: that of siteDir. The page and the browser ask for it whenever they get to it, on a slow machine long after the page that
                     // wanted it was left: a section that is not about installing the next version must not have that version's worker on the server, not even between two steps
const seen = [];   // every request that reached the server: { at: 'online' | 'offline', path, mode }
let slow = null;     // (path, mode) -> milliseconds the host takes before it answers (section "oneversion"), or -1: it has an error
// LATE_SW, LATE_FILES: milliseconds that the worker's file, and each file the worker asks for, come late: a slow machine or line on purpose. The request then finds the site as it is at that time.
const LATE_SW = +(process.env.LATE_SW || 0), LATE_FILES = +(process.env.LATE_FILES || 0);
const srv = http.createServer(async (q, r) => {
  const url = new URL(q.url, 'http://x');
  const behind = url.pathname === '/app/sw.js' ? LATE_SW : /\/app\/sw\.js$/.test(q.headers.referer || '') ? LATE_FILES : 0;
  if (behind) await sleep(behind);
  const late = slow ? slow(url.pathname, q.headers['sec-fetch-mode'] || '') : 0;
  if (late < 0) { r.writeHead(503); r.end(); return; }
  if (late) await sleep(late);
  const asked = { at: offline ? 'offline' : 'online', path: url.pathname + url.search, mode: q.headers['sec-fetch-mode'] || '', worker: /\/app\/sw\.js$/.test(q.headers.referer || ''), bytes: 0 };
  seen.push(asked);
  if (offline) { q.socket.destroy(); return; }
  if (url.pathname === '/__parent') {
    r.writeHead(200, { 'content-type': 'text/html' });
    r.end(`<!DOCTYPE html><html><body style="margin:0"><iframe id="f" src="${url.searchParams.get('src')}" style="border:0;width:900px;height:700px"></iframe></body></html>`);
    return;
  }
  if (url.pathname === '/probe.html') { r.writeHead(200, { 'content-type': 'text/html' }); r.end('<!DOCTYPE html><title>probe</title><p>probe'); return; }
  let base = null, rest = '';
  if (url.pathname.startsWith('/app/')) { base = siteDir; rest = url.pathname.slice(5); }
  else if (url.pathname.startsWith('/unstaged/')) { base = path.join(root, 'web', 'console'); rest = url.pathname.slice(10); }
  if (base === null) { r.writeHead(404); r.end(); return; }
  if (rest === 'sw.js' && swDir && base === siteDir) base = swDir;
  const a = pagesHost(base, rest), f = a.file;
  if (a.status === 308) { r.writeHead(308, { location: url.pathname.slice(0, url.pathname.length - rest.length) + a.to + url.search }); r.end(); return; }
  const as = lost && lost[0].includes(rest) ? lost[1]() : wasmAs && rest === half ? wasmAs(fs.readFileSync(f)) : null;
  const body = as && as.body ? as.body : fs.readFileSync(f), tag = 'W/"' + crypto.createHash('sha256').update(body).digest('hex').slice(0, 20) + '"';   // (a tag, as the public host gives one: what the browser has kept is not sent again)
  if (!as && a.status === 200 && q.headers['if-none-match'] === tag) { r.writeHead(304, { etag: tag, 'cache-control': 'public, max-age=0, must-revalidate' }); r.end(); return; }
  asked.bytes = body.length;
  r.writeHead((as && as.status) || a.status, { ...(as ? {} : { etag: tag }), 'content-type': (as && as.type) || MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': as ? 'no-store' : 'public, max-age=0, must-revalidate' });
  r.end(body);
}).listen(PORT, '127.0.0.1');
const ORIGIN = 'http://127.0.0.1:' + PORT, APP = ORIGIN + '/app/';

let fails = 0, checks = 0;
function check(cond, msg) { checks++; console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; }
const load = () => os.loadavg().map((x) => x.toFixed(1)).join(' ');
const stopShell = () => endBrowser(DBG);

const g = await launch(path.join(OUT, '.profile'), DBG);
const ev = (e) => g.ev(e);
const evp = async (e) => JSON.parse(await g.ev('(async function () { return JSON.stringify(await (' + e + ')); })()'));   // an expression that may be a promise
const wait = async (expr, ms = 60000) => { for (let t = 0; t < ms; t += 100) { if (await ev('!!(' + expr + ')')) return true; await sleep(100); } return false; };
const waitP = async (expr, ms = 30000) => { for (let t = 0; t < ms; t += 200) { if (await evp('(async function () { return !!(await (' + expr + ')); })()')) return true; await sleep(200); } return false; };   // expr may be a promise
let trial = 0;
const errs = () => g.logs().filter((l) => /^(error|EXC)/.test(l));
const booted = (ms) => wait('window.EP && EP.App && EP.App.state.loaded', ms);
const sect = async (name, fn) => { if (process.env.ONLY && !new RegExp(process.env.ONLY).test(name)) return; try { await fn(); } catch (e) { check(false, name + ' threw ' + String(e && e.stack || e).slice(0, 400)); } };

const regs = () => evp('navigator.serviceWorker.getRegistrations().then(function (rs) { return rs.map(function (r) { return { scope: r.scope, active: r.active && r.active.state, waiting: r.waiting && r.waiting.state, installing: r.installing && r.installing.state }; }); })');
const cacheKeys = () => evp('caches.keys()');
const workerKeys = async () => (await cacheKeys()).filter((k) => k.startsWith('ember-pocket-'));   // (the page keeps the compiled form of games in caches of its own, ember-made-*)
const cacheUrls = (name) => evp('caches.open(' + JSON.stringify(name) + ').then(function (c) { return c.keys(); }).then(function (ks) { return ks.map(function (k) { return k.url; }); })');
const stampOf = () => ev("(document.querySelector('meta[name=ember-build]') || {}).content");
const setOffline = async (on) => {   // the server drops every connection, and the page's own requests fail too: the worker answers from its cache
  offline = on;
  await g.send('Network.enable');
  await g.send('Network.setCacheDisabled', { cacheDisabled: on });   // else the browser's own cache still has the web font from the online sections
  await g.send('Network.emulateNetworkConditions', { offline: on, latency: 0, downloadThroughput: -1, uploadThroughput: -1 });
};
// the list of games (carts/index.json) has no stamp in its address, so the worker asks the network for it first, as it does for the page (a newer page must
// not get an older list), and answers from its cache only when the network gives nothing: it reaches the server on purpose, like a navigation
// (so it was until 2027-01: the list now carries the stamp of the page that asks, and this version's page has its list in the store. What is not in the store still asks.)
const LIST = '/app/carts/index.json';
// The Market's own requests (/api/: catalog, sign-in providers) are no files of the page: the launcher asks for them when it has been open for a moment, so a slow machine sees them here
const strayRequests = () => seen.filter((s) => s.mode !== 'navigate' && s.path !== '/app/sw.js' && s.path !== LIST && !s.path.startsWith('/api/'));   // the browser's own update check of the worker is not a cache miss
const precacheOf = (site) => JSON.parse(/^const PRECACHE = (\[[\s\S]*?\n\]);$/m.exec(fs.readFileSync(path.join(site, 'sw.js'), 'utf8'))[1]);
const probe = () => g.nav(ORIGIN + '/probe.html');

try {
  await g.send('Emulation.setDeviceMetricsOverride', { width: 1100, height: 900, deviceScaleFactor: 1, mobile: false });

  await sect('unstaged', async () => {
    console.log('== the page in web/console/ (served at /unstaged/) registers nothing (load ' + load() + ')');
    await g.nav(ORIGIN + '/unstaged/index.html?cart=hello');
    check(await booted(), 'the unstaged page loads');
    await sleep(1500); // negative control: confirm nothing registers or caches after load
    check((await regs()).length === 0 && (await cacheKeys()).length === 0, 'no registration and no cache after the load event');
    check(await ev("!document.querySelector('link[rel=manifest]') && !document.querySelector('meta[name=theme-color]') && navigator.serviceWorker.controller === null"), 'it has no manifest link, no theme colour and no controller');
  });

  await sect('embed', async () => {
    console.log('== embeds and frames of the staged page register nothing');
    await g.nav(APP + '?embed=1&cart=hello');
    check(await booted(), 'embed=1 at the top level: the staged page loads');
    await sleep(1500); // negative control: confirm embed=1 registers nothing after load
    check(await ev("document.documentElement.classList.contains('embed')"), 'it is in embed mode');
    await probe();
    check((await regs()).length === 0 && (await cacheKeys()).length === 0, 'embed=1 registered nothing and cached nothing');
    for (const [name, src] of [['an embed in an iframe', '/app/?embed=1&view=game&cart=hello'], ['the plain page in an iframe', '/app/?cart=hello']]) {
      await g.nav(ORIGIN + '/__parent?src=' + encodeURIComponent(src));
      check(await wait("(function () { const w = document.getElementById('f').contentWindow; return !!(w.EP && w.EP.App && w.EP.App.state.loaded); })()"), name + ': the frame loads');
      await sleep(1500); // negative control: confirm iframe registers nothing after load
      await probe();
      check((await regs()).length === 0 && (await cacheKeys()).length === 0, name + ' registered nothing');
    }
  });

  await sect('halves', async () => {
    console.log('== the program in two halves (tools/pwa/stage_program.py), and what the page does when one is not right (load ' + load() + ')');
    const asked = (n) => seen.some((s) => s.path.startsWith('/app/' + n + '?'));
    const open = async (as) => { wasmAs = as; seen.length = 0; await g.nav('about:blank'); await g.nav(APP + '?embed=1&cart=hello&t=' + seen.length + Math.random()); const ok = await booted(); wasmAs = null; return ok && await ev('EP.App.state.usingJS === false'); };
    const said = () => ev("Array.from(document.querySelectorAll('#logList li')).some(function (l) { return /two halves/.test(l.textContent); })");
    check(await open((b) => ({ body: b })) && asked('ember_console.wasm') && asked('ember_console_page.js') && !asked('ember_console.js') && !(await said()), 'the page runs on ember_console.wasm and never asks for the single file');
    check(await ev("(function () { const e = performance.getEntriesByType('resource'), at = (n) => e.filter((x) => x.name.includes(n))[0]; return at('ember_console.wasm').startTime < performance.getEntriesByType('navigation')[0].domInteractive && at('ember_console.wasm').initiatorType === 'fetch'; })()"), 'it is asked for while the page is still being read, not when the scripts have run');
    {   // a script file is read on a thread of the browser's pool, for which the page may have to wait (tools/pwa/join_scripts.py): beside app.js there is none
      const early = await ev("(function () { const e = performance.getEntriesByType('resource'), load = performance.getEntriesByType('navigation')[0].loadEventStart; return e.filter(function (x) { return x.initiatorType === 'script' || x.initiatorType === 'link' && /[.]js([?]|$)/.test(x.name); }).filter(function (x) { return !load || x.startTime < load; }).map(function (x) { return x.name.replace(/^.*[/]|[?].*$/g, ''); }).join(' '); })()");
      check(early === 'page_sign.js app.js', 'until the page is there it asks for two script files, the one in the head and app.js; the script around the program comes as text (' + early + ')');
    }
    {   // and what goes wrong in it is still told with its name and its line
      half = 'ember_console_page.js';
      const ok = await open((b) => ({ body: b.toString() + 'setTimeout(function () {\n  throw new Error("a trial");\n}, 0);\n' })), line = fs.readFileSync(path.join(site1, half), 'utf8').split('\n').length + 1;
      const told = g.events.slice(0).filter((x) => x.method === 'Runtime.exceptionThrown').map((x) => x.params.exceptionDetails).filter((d) => /a trial/.test(JSON.stringify(d))).map((d) => String(d.url || ((d.stackTrace || {}).callFrames || [{}])[0].url) + ':' + (d.lineNumber + 1));
      trial = told.length ? 1 : 0;
      check(ok && told.length === 1 && /ember_console_page\.js\?v=[0-9a-f]{16}:/.test(told[0]) && told[0].endsWith(':' + line), 'an error in it says its file and its line (' + told.join(' ') + ', line ' + line + ')');
      half = 'ember_console.wasm';
    }
    check(await open((b) => ({ body: b, type: 'application/octet-stream' })) && !asked('ember_console.js'), 'a host that does not know what a .wasm file is changes nothing');
    const other = (b) => { const c = Buffer.from(b), at = c.lastIndexOf('ember.build') + 11; c[at] = c[at] === 0x30 ? 0x31 : 0x30; return { body: c }; };
    check(await open(other) && asked('ember_console.js') && await said(), 'a program of another build than its script is not used: the page takes the single file, and the log says why');
    check(await open((b) => ({ body: b.subarray(0, b.length >> 1) })) && asked('ember_console.js'), 'the same for one that was cut short');
    check(await open(() => ({ status: 404, body: 'gone' })) && asked('ember_console.js'), 'and for one that is not there');
    for (half of ['ember_console.wasm', 'ember_console_page.js']) for (const [what, answer] of LOST) check(await open(answer) && asked(half) && asked('ember_console.js') && await said(), what + ' in the place of ' + half + ': the page runs from the single file');
    half = 'ember_console.wasm';
    await probe();
    check((await regs()).length === 0, 'no worker yet');
  });

  await sect('refused', async () => {
    console.log('== a worker that cannot be installed costs the next visits nothing (load ' + load() + ')');
    // One file of the list is not there, and it is none the page itself needs. What the page has fetched once stays in the browser's own store, and the worker asks for that one file only.
    // (From 2026-12-15 to 2027-01-02 every visit to the public site fetched its 3 MB again: the worker asked for its whole list past that store, and was then refused.)
    lost = [['llms.txt'], LOST[0][1]];
    const visit = async (n) => {
      seen.length = 0; await g.nav('about:blank'); await g.nav(APP + '?cart=hello&visit=' + n); const ok = await booted() && await wait('EP.App.shown', 60000);
      const end = async () => { for (let t = 0; t < 60000; t += 100) { if (seen.some((s) => s.path === '/app/llms.txt')) return true; await sleep(100); } return false; }, came = await end();
      await waitP('navigator.serviceWorker.getRegistration().then(function (r) { return !r; })', 30000); await probe();
      const own = seen.filter((s) => !s.worker && s.path.startsWith('/app/')), by = seen.filter((s) => s.worker);
      return { ok: ok && came, worker: by.map((s) => s.path), full: own.filter((s) => s.bytes > 0 && s.path !== '/app/sw.js').length, kb: Math.round(own.reduce((a, s) => a + s.bytes, 0) / 1024) };
    };
    const v1 = await visit(1), v2 = await visit(2), v3 = await visit(3);
    check(v1.ok && v1.worker.length > 10 && (await regs()).length === 0 && (await workerKeys()).length === 0, 'the first visit: the page runs, the worker asks for its list and is refused (' + v1.worker.length + ' files)');
    for (const [n, v] of [['second', v2], ['third', v3]]) {
      check(v.ok && v.worker.join() === '/app/llms.txt', 'the ' + n + ' visit: it asks for the file that stopped it and for nothing else (' + v.worker.length + ': ' + v.worker.slice(0, 3).join(' ') + ')');
      check(v.kb < 100, 'and the page has its files from the browser\'s own store (' + v.full + ' sent in full, ' + v.kb + ' KB)');
    }
    lost = null; await g.nav(APP + '?cart=hello&visit=4'); await booted();
    check(await waitP("navigator.serviceWorker.getRegistration('/app/').then(function (r) { return !!r && !!r.active && r.active.state === 'activated'; })", 60000) && (await cacheUrls('ember-pocket-' + V1)).length === precacheOf(site1).length, 'when the file is there the worker is installed, with its whole list');
    await probe(); await evp("navigator.serviceWorker.getRegistrations().then(function (l) { return Promise.all(l.map(function (r) { return r.unregister(); })); }).then(function () { return caches.keys(); }).then(function (k) { return Promise.all(k.map(function (n) { return caches.delete(n); })); })");
    check((await regs()).length === 0 && (await cacheKeys()).length === 0, 'and all of it is taken away again for what follows');
  });

  await sect('register', async () => {
    console.log('== the first visit installs the worker; the next load is controlled (load ' + load() + ')');
    await g.send('Network.clearBrowserCache');   // (the sections before have filled it: here the browser has nothing of the page)
    seen.length = 0;
    const spy = await g.send('Page.addScriptToEvaluateOnNewDocument', { source: "(function () { const P = window.ServiceWorkerRegistration && ServiceWorkerRegistration.prototype; window.__newer = 0; if (P) { const f = P.update; P.update = function () { window.__newer++; return f.apply(this, arguments); }; } })()" });
    await g.nav(APP);
    check(await booted(), 'the staged page loads');
    check(await ev("!!document.querySelector('link[rel=manifest]') && !!document.querySelector('link[rel=apple-touch-icon]') && document.querySelectorAll('meta[name=theme-color]').length === 2"), 'it links the manifest, the apple-touch-icon and two theme colours');
    check(await waitP("navigator.serviceWorker.getRegistration().then(function (r) { return !!r && !!r.active && r.active.state === 'activated'; })", 60000), 'the worker registers and activates');
    check(await ev('navigator.serviceWorker.controller === null'), 'the page that installed it is not taken over (no clients.claim)');
    check(await ev('window.__newer') === 0, 'a first visit does not ask for a newer one');
    {
      const at = (n) => seen.findIndex((s) => s.path.startsWith('/app/' + n)), worker = at('sw.js');
      check(worker > at('ember_console.wasm') && worker > at('app.js') && worker > at('ember_console_page.js') && await ev('EP.App.shown === true'), 'it was fetched after everything the first picture needs, and the picture was there');
    }
    {   // the worker's list is most of what the page has just loaded: for those files the server says "unchanged"
      const full = seen.filter((s) => s.bytes > 0 && s.path !== '/app/sw.js').map((s) => s.path), twice = full.filter((p, i) => full.indexOf(p) !== i), again = seen.filter((s) => !s.bytes).length;
      check(full.length > 60 && twice.length === 0 && again >= 10, 'at a first visit no file is sent twice, to the page and to the worker (' + full.length + ' files sent, ' + again + ' times "unchanged"; twice: ' + (twice.join(' ') || 'none') + ')');
    }
    const stamp = await stampOf();
    check(stamp === V1, 'the page carries the build stamp ' + V1);
    const reg = (await regs())[0] || {};
    check(reg.scope === APP, 'the scope is the subpath ' + APP + ' (' + reg.scope + ')');
    const man = await g.send('Page.getAppManifest');
    const m = man.result || {};
    check(/\/app\/manifest\.webmanifest$/.test(m.url || '') && (m.errors || []).length === 0, 'the browser finds and parses the manifest without errors ' + JSON.stringify((m.errors || []).slice(0, 2)));
    const data = (() => { try { return JSON.parse(m.data); } catch (e) { return {}; } })();
    check(data.name === 'Ember Pocket' && data.display === 'standalone' && (data.icons || []).length === 3, 'the manifest says Ember Pocket, standalone, three icons');
    const inst = await g.send('Page.getInstallabilityErrors');
    if (inst.result && Array.isArray(inst.result.installabilityErrors)) check(inst.result.installabilityErrors.length === 0, 'the browser lists no installability errors ' + JSON.stringify(inst.result.installabilityErrors.map((x) => x.errorId)));
    else console.log('note: Page.getInstallabilityErrors is not offered by this browser');
    check(JSON.stringify(await workerKeys()) === JSON.stringify(['ember-pocket-' + V1]), 'one cache, named for the version');
    const want = precacheOf(site1).map((e) => new URL(e, APP).href).sort();
    const have = (await cacheUrls('ember-pocket-' + V1)).sort();
    check(JSON.stringify(want) === JSON.stringify(have), 'the cache holds exactly what sw.js lists (' + have.length + ' files)');
    const served = (await evp("fetch('/app/sw.js').then(function (r) { return r.text(); })"));
    check(served.includes("'" + V1 + "'"), 'sw.js on the server is the same build');

    {   // the host of this check is no kinder than the public one: what that one redirects is redirected here, so a list with such a file in it fails above
      const ask = async (p) => { const r = await fetch(APP + p, { redirect: 'manual' }); return r.status + ' ' + (r.headers.get('location') || ''); };
      check(await ask('admin/index.html?x=1') === '308 /app/admin/?x=1' && await ask('index.html') === '308 /app/' && await ask('agent/login.html') === '308 /app/agent/login' && await ask('admin/') === '200 ' && await ask('nothing.js') === '404 ', 'control: this host redirects as the public one does');
      await g.nav(APP + 'admin/');
      check(await ev("navigator.serviceWorker.controller !== null && /admin/i.test(document.title) && !!document.querySelector('script[src*=\"v=" + V1 + "\"]')") && !have.some((u) => u.includes('/admin/')) && seen.some((s) => s.path === '/app/admin/'), 'the admin page comes from the server, with its scripts, and nothing of it lies in the store');
      await probe();
    }
    seen.length = 0;
    await g.nav(APP);
    check(await booted(), 'the next load boots');
    check(await ev("!!navigator.serviceWorker.controller && /\\/app\\/sw\\.js$/.test(navigator.serviceWorker.controller.scriptURL)"), 'it is controlled by the worker');
    const fromServer = seen.filter((s) => !/^\/app\/\?/.test(s.path) && s.path !== '/app/' && s.path !== LIST && !/^\/api\//.test(s.path) && !/^\/app\/carts\/\w+\.ember\?/.test(s.path));   // the Market's own requests (catalog, sign-in providers) go to the network on purpose, and so do the games the page fetches quietly 1.2 s after its start (on a slow machine that is before this line)
    check(fromServer.length === 0, 'only the page itself came from the server, every script, style and icon from the cache (' + fromServer.map((s) => s.path).join(' ') + ')');
    check((await regs()).length === 1, 'still one registration');
    await g.send('Page.removeScriptToEvaluateOnNewDocument', { identifier: spy.identifier });
  });

  await sect('made', async () => {
    console.log('== the compiled form of a game is kept for the next visit (EP.Load.made; load ' + load() + ')');
    const entry = (id) => "caches.keys().then(function (k) { return k.filter(function (n) { return n.startsWith('ember-made-'); }); }).then(function (k) { return k.length === 1 ? caches.open(k[0]) : null; }).then(function (c) { return c ? c.match('" + APP + 'made/' + id + "').then(function (r) { return { c: c, r: r }; }) : null; })";
    const open = async (q) => { await g.nav('about:blank'); await g.nav(APP + q); return await booted(); };
    const used = () => ev('EP.App.M._ec_image_used()');
    if (!(await ev("typeof EP.App.M._ec_image_used === 'function'"))) { console.log('note: this web module keeps no compiled games'); return; }
    await open(''); await ev('EP.App.step(0, 600)');
    check(await waitP(entry('launcher') + '.then(function (x) { return !!(x && x.r); })'), 'a launcher that has been on the screen for a while has its entry');
    check(await open('?cart=ember_pong') && await used() === 0, 'the first visit to a game makes it from its text');
    check(await ev('EP.App.M._ec_stat(0)') < 600 && !(await evp(entry('ember_pong') + '.then(function (x) { return !!(x && x.r); })')), 'nothing is kept while the game begins');
    await ev('EP.App.step(0, 600)');   // (the page waits until a game has run ten seconds: these are they)
    check(await waitP(entry('ember_pong') + '.then(function (x) { return !!(x && x.r); })'), 'and keeps what came of it, beside the running game');
    const whole = () => evp(entry('ember_pong') + ".then(function (x) { return x && x.r ? x.r.arrayBuffer().then(function (b) { return Array.from(new Uint8Array(b)); }) : []; })");
    const old = await whole(), same = (b) => b.length === old.length && b.every((v, i) => v === old[i]);
    check(old.length > 20000, 'the entry is the whole of it (' + old.length + ' bytes)');
    const renewed = async () => { await ev('EP.App.step(0, 600)'); for (let t = 0; t < 30000; t += 300) { if (same(await whole())) return true; await sleep(300); } return false; };
    await setOffline(true);
    check(await open('?cart=ember_pong') && await used() === 1 && await ev('EP.App.step(2, 60)') === 60 && await ev('!EP.App.state.trapped && EP.App.state.errCount === 0'), 'the next visit starts from it, offline too, and the game runs');
    await wait('EP.App.shown === true'); await sleep(3000);   // (the launcher's entry is read after the first picture; nothing on the page says when)
    await ev(openGame('launcher'));
    check(await wait("EP.App.state.cartId === 'launcher' && EP.App.state.loaded") && await used() === 1, 'and the way back to the launcher starts from its entry');
    await setOffline(false);
    const put = async (bytes) => { await probe(); await evp(entry('ember_pong') + ".then(function (x) { return x.c.put('" + APP + "made/ember_pong', new Response(new Uint8Array(" + JSON.stringify(bytes) + "))); }).then(function () { return 1; })"); };   // (from a page that writes none itself)
    for (const [what, bytes] of [['one byte of it is changed', old.map((v, i) => i === old.length >> 1 ? v ^ 4 : v)], ['it was cut short', old.slice(0, 5000)], ['it is of no form at all', Array.from(Buffer.from('<!DOCTYPE html>'))]]) {
      await put(bytes);
      check(await open('?cart=ember_pong') && await used() === 0 && await ev('EP.App.step(2, 60)') === 60 && await ev('!EP.App.state.trapped && EP.App.state.errCount === 0'), 'when ' + what + ' the game is made from its text and runs');
      check(await renewed(), 'and the entry is made anew');
    }
    // what the visitor types is kept by the page itself; then the entry of the old text is put back
    await ev("(function () { const ta = EP.App.editor().ext.ta; ta.focus(); ta.setSelectionRange(ta.value.length, ta.value.length); return document.execCommand('insertText', false, '\\n// mine\\n'); })()");
    check(await wait("Object.keys(localStorage).some(function (k) { return /draft:ember_pong/.test(k) && /mine/.test(localStorage.getItem(k)); })", 20000), 'the visitor writes a line into the game');
    await put(old);
    await open('?cart=ember_pong');
    const now = [await ev("/mine/.test(EP.App.editor().getValue())"), await ev('EP.App.state.errCount'), await used()].join();
    check(now === 'true,0,0', 'a game the visitor has changed since is not started from the entry of the old text (' + now + ')');
    await ev("localStorage.clear(); 1");
    await probe();
  });

  await sect('offline', async () => {
    console.log('== offline: the server drops every connection (load ' + load() + ')');
    await setOffline(true); seen.length = 0;
    await g.nav(APP + '?cart=homefire');
    check(await booted(), 'offline: the page boots from the cache');
    check(await ev("EP.App.state.cartId === 'homefire'"), 'offline: ?cart=homefire opens HOMEFIRE');
    const ticks = await ev('EP.App.step(0, 120)');
    check(ticks === 120 && await ev('!EP.App.state.trapped && !EP.App.state.crashed'), 'offline: the cart runs 120 ticks (' + ticks + ')');
    check(await ev("EP.App.state.usingJS === false"), 'offline: it runs on the wasm EH module');
    {
      // the faces of fonts.css are used by the text of the page and must be loaded from the cache: wait for the fonts, then count loaded faces of each family (check() alone is also true for an undeclared family)
      await ev("document.fonts.ready.then(() => true)");
      const loaded = await ev("(async () => { await Promise.all(['600 16px Archivo', '400 14px \"JetBrains Mono\"'].map((f) => document.fonts.load(f, 'Ember 1'))); const n = {}; for (const f of document.fonts) if (f.status === 'loaded') n[f.family.replace(/\"/g, '')] = (n[f.family.replace(/\"/g, '')] || 0) + 1; return JSON.stringify(n); })()");
      const n = JSON.parse(loaded);
      check((n.Archivo || 0) >= 1 && (n['JetBrains Mono'] || 0) >= 1, 'offline: the page fonts come from the cache (loaded faces ' + loaded + ')');
    }
    await g.send('Emulation.setDeviceMetricsOverride', { width: 1180, height: 940, deviceScaleFactor: 1, mobile: false });
    await wait('innerWidth === 1180 && innerHeight === 940', 5000);
    await g.send('Runtime.evaluate', { expression: 'new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))', awaitPromise: true });
    const shot = await g.send('Page.captureScreenshot', { format: 'png' });
    fs.writeFileSync(path.join(SHOTS, 'offline_page.png'), Buffer.from(shot.result.data, 'base64'));
    for (const [name, q, id] of [['a cart link in other letters', '?cart=LAST_EMBER', 'last_ember'], ['a cart link to WARMLINGS', '?cart=warmlings', 'warmlings'], ['index.html with a cart link', 'index.html?cart=hello', 'hello']]) {
      await g.nav(APP + q);
      check(await booted() && await ev('EP.App.state.cartId === ' + JSON.stringify(id)), 'offline: ' + name + ' opens ' + id);
    }
    await g.nav(APP + '?embed=1&cart=hello&view=code');
    check(await booted() && await ev("document.documentElement.classList.contains('embed')"), 'offline: an embed page loads');
    await g.nav(APP);
    check(await booted(), 'offline: the page boots');
    await ev(tool('docs')); await ev(tool('music'));
    check(await wait('EP.DocsUI && EP.DocsUI.create && EP.DOCS && EP.Md && EP.Music && EP.MusicUI', 30000), 'offline: the lazy Docs and Music parts load from the cache');
    const strays = strayRequests();
    check(strays.length === 0 && seen.length > 0, 'offline: only page navigations reached the server (' + seen.length + ' of them, ' + strays.length + ' others: ' + strays.slice(0, 3).map((s) => s.path).join(' ') + ')');
    check((await regs()).length === 1 && JSON.stringify(await workerKeys()) === JSON.stringify(['ember-pocket-' + V1]), 'offline: the registration and the cache are unchanged');
    await setOffline(false);
    await g.send('Emulation.setDeviceMetricsOverride', { width: 1100, height: 900, deviceScaleFactor: 1, mobile: false });
  });

  await sect('js', async () => {
    console.log('== the wasm2js fallback is cached the first time it is used (load ' + load() + ')');
    const before = await cacheUrls('ember-pocket-' + V1);
    check(!before.some((u) => u.includes('ember_console_js.js')), 'it is not in the precache');
    await g.nav(APP + '?js=1');
    check(await booted(120000) && await ev('EP.App.state.usingJS === true'), 'online with ?js=1: the page runs on the wasm2js module');
    check(await waitP("caches.open('ember-pocket-" + V1 + "').then(function (c) { return c.match('" + APP + "ember_console_js.js?v=" + V1 + "'); }).then(function (r) { return !!r; })"), 'the worker cached ember_console_js.js?v=' + V1 + ' on first use');
    await setOffline(true); seen.length = 0;
    await g.nav(APP + '?js=1');
    check(await booted(120000) && await ev('EP.App.state.usingJS === true'), 'offline with ?js=1: the page boots on the cached wasm2js module');
    check(await ev('EP.App.step(0, 20)') === 20, 'offline with ?js=1: the cart runs');
    const strays = strayRequests();
    check(strays.length === 0, 'offline with ?js=1: only navigations reached the server (' + strays.slice(0, 3).map((s) => s.path).join(' ') + ')');
    await setOffline(false);
  });

  await sect('clock', async () => {
    console.log('== a game begins when it can, not after the time its compile took once more (load ' + load() + ')');
    // The page sets its clock after the compile; the browser gives the next picture the time it was due, from before. The pictures are counted here, not the time: HELLO needs no store.
    const script = await g.send('Page.addScriptToEvaluateOnNewDocument', { source: `(function () { const real = window.requestAnimationFrame; let old = false; window.__after = 0; window.__first = -1;
      window.requestAnimationFrame = function (f) { return real.call(window, function (t) {
        if (f.name !== 'frame') { f(t); return; }
        const S = window.EP && EP.App ? EP.App.state : {}, ready = !!S.loaded && document.getElementById('ovLoading').hidden;
        if (ready) window.__after++;
        if (ready && !old) { old = true; t -= 5000; }
        f(t);
        if (ready && window.__first < 0 && EP.App.M._ec_stat(0) > 0) window.__first = window.__after;
      }); }; })();` });
    await g.nav(APP + '?cart=hello'); await booted();
    check(await wait('window.__first > 0 || window.__after > 200', 60000), 'pictures came');
    const first = await ev('window.__first');
    check(first > 0 && first <= 20, 'the first tick comes with one of the first pictures, also when the browser gives the first one an old time (picture ' + first + ')');
    await g.send('Page.removeScriptToEvaluateOnNewDocument', { identifier: script.identifier });
  });

  await sect('oneversion', async () => {
    console.log('== a page runs the games of its own version, whatever the line does (load ' + load() + ')');
    const MARK = 'the next version of this game', V3 = versionOf(site3), says = () => ev('EP.App.session().texts[EP.App.session().entry].includes(' + JSON.stringify(MARK) + ')');
    await g.nav(APP + '?cart=hello'); check(await booted() && await stampOf() === V1 && !(await says()), 'before the update: the first version and its HELLO');
    await probe(); swDir = site1; siteDir = site3;   // (the next version's worker stays away: this is about the one that is here)
    slow = (p, mode) => mode === 'navigate' && p === '/app/' ? 9000 : 0;
    await g.nav(APP + '?cart=hello');
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 60000) && await stampOf() === V1, 'the line hangs for the page and is fast for the rest: the page of the version before comes from the store');
    check(!(await says()) && await ev("EP.App.state.cartId === 'hello' && EP.App.state.errCount === 0 && !EP.App.state.trapped"), 'and it runs the game of its own version, not the new one');
    slow = null; await probe();
    slow = (p) => p === '/app/carts/index.json' ? 9000 : 0;
    await g.nav(APP + '?cart=hello&other=1');   // (another address: the browser lets a second request for the same one wait for the first, which still hangs)
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000) && await stampOf() === V3, 'the other way round, the page is fast and the list hangs: the page of the new version');
    check(await says() && await ev("EP.App.state.cartId === 'hello' && EP.App.state.errCount === 0"), 'waits for the list of its own version and runs the new game');
    slow = null; siteDir = site1; swDir = null; await probe();
    check((await workerKeys()).join() === 'ember-pocket-' + V1, 'and the worker is still the one of the version before (' + (await workerKeys()).join() + ')');
  });

  await sect('missing', async () => {
    console.log('== the next version is on the server and a file of it is not: both answers a host may give (load ' + load() + ')');
    // what becomes of the next worker that installs. Another request for it may be on its way already (the page's, the browser's): then it is that one, and when that has just failed it is asked
    // for again. 'none came' only when five requests brought none.
    const V3 = versionOf(site3), install = () => evp(`navigator.serviceWorker.getRegistration('/app/').then(function (r) { return new Promise(function (ok) {
      let over = false; const end = function (x) { over = true; ok(x); };
      const see = function () { const w = r.installing; if (!w) return; const look = function () { if (w.state !== 'installing') end(w.state); }; w.addEventListener('statechange', look); look(); };
      r.addEventListener('updatefound', see); see();
      (async function () { for (let i = 0; i < 5 && !over; i++) { try { await r.update(); } catch (e) { /* asked again */ } for (let t = 0; t < 20 && !over && !r.installing; t++) await new Promise(function (f) { setTimeout(f, 100); }); while (!over && r.installing) await new Promise(function (f) { setTimeout(f, 100); }); } if (!over) end('none came'); })();
    }); })`);
    for (const [what, answer] of LOST) for (const file of ['carts/hello.ember', 'app.js', 'carts/index.json']) {
      await probe(); siteDir = site3; lost = [[file], answer];
      const state = await install(), keys = (await workerKeys()).join();
      check(state === 'redundant' && keys === 'ember-pocket-' + V1, what + ' in the place of ' + file + ': the new worker is not installed and keeps nothing (' + state + ', ' + keys + ')');
      siteDir = site1; lost = null;   // (the browser looks for a new worker by itself, too: the next version is only there while something of it is missing)
      await setOffline(true); await g.nav(APP + '?cart=hello');
      check(await booted() && await stampOf() === V1 && await ev("EP.App.state.cartId === 'hello' && EP.App.state.errCount === 0"), 'and the version before goes on without a network');
      await setOffline(false);
    }
    for (const [what, answer] of LOST) {
      await probe(); siteDir = site3; lost = [['carts/hello.ember', 'sw.js'], answer]; await g.nav(APP + '?cart=hello');
      check(await booted() && await stampOf() === V3 && await ev("EP.App.state.cartId === 'launcher' && !EP.App.state.crashed"), what + ' for the game that was asked for: the launcher, and no page taken for a game');
      await probe(); lost = [['sw.js'], LOST[0][1]]; await g.nav(APP + '?cart=hello&again=1');
      check(await booted() && await stampOf() === V3 && await ev("EP.App.state.cartId === 'hello' && EP.App.state.errCount === 0"), 'and when the host has it, it runs: the wrong answer was not kept');
    }
    await probe(); siteDir = site1; lost = null;
    check((await workerKeys()).join() === 'ember-pocket-' + V1, 'the version before is still the only one kept');
    // a site that is being updated, or taken back: one file comes from another version, under the stamp of this one, and the page is this version's all the time
    for (const file of ['carts/index.json', 'app.js']) {
      await probe(); siteDir = site3; swDir = site3; lost = [[file], () => ({ status: 200, type: MIME[path.extname(file)], body: Buffer.concat([fs.readFileSync(path.join(site1, file)), Buffer.from(file === 'app.js' ? '\n' : '')]) })];
      const state = await install(), keys = (await workerKeys()).join();
      siteDir = site1; swDir = null; lost = null;
      check(state === 'redundant' && keys === 'ember-pocket-' + V1, file + ' of the version before among the files of the next one: the new worker is not installed and keeps nothing (' + state + ', ' + keys + ')');
    }
    // the site is updated once more while a worker installs, for good
    await probe(); siteDir = site3; swDir = site3; slow = (p) => { if (p === '/app/carts/index.json') siteDir = site2; return 0; };
    const state = await install(), keys = (await workerKeys()).join(), turned = siteDir === site2;
    siteDir = site1; swDir = null; slow = null;
    check(turned && state === 'redundant' && keys === 'ember-pocket-' + V1, 'the site is updated while the new worker installs: it is not installed and keeps nothing (' + state + ', ' + keys + ')');
  });

  await sect('short', async () => {
    console.log('== somebody who looks in for a moment each time gets the next version too (load ' + load() + ')');
    // The page asks for a newer worker as soon as the picture is there (pwa_register.js; pwa_site_test has that call). When the browser gets to it is its own affair: on a busy machine it puts
    // that work off while a game draws, and makes up for it when the page has been left. So what counts here is the version the visitor has in the end.
    const V3 = versionOf(site3), ready = (v) => waitP("caches.keys().then(function (k) { return k.filter(function (n) { return n.startsWith('ember-pocket-'); }).join() === 'ember-pocket-" + v + "'; })", 90000);
    await probe(); siteDir = site3;
    for (let i = 0; i < 3; i++) { await g.nav(APP + '?cart=hello&look=' + i); await wait('window.EP && EP.App && EP.App.shown'); await g.nav('about:blank'); }
    await probe(); check(await ready(V3), 'three short visits after an update: the next version is installed and the old one is gone (' + (await workerKeys()).join() + ')');
    await setOffline(true); await g.nav(APP + '?cart=hello');
    check(await booted() && await stampOf() === V3 && await ev("EP.App.session().texts[EP.App.session().entry].includes('the next version of this game') && EP.App.state.errCount === 0"), 'and without a network it is the next version with its own game');
    await setOffline(false); await probe(); siteDir = site1;
    await g.nav(APP + '?cart=hello'); await wait('window.EP && EP.App && EP.App.shown'); await probe();
    check(await ready(V1), 'one short visit after going back to the version before: that one again (' + (await workerKeys()).join() + ')');
  });

  await sect('update', async () => {
    console.log('== a new deploy waits until the app is next opened (load ' + load() + ')');
    check(V1 !== V2, 'the next deploy has another version (' + V1 + ' then ' + V2 + ')');
    await g.nav(APP);
    check(await booted() && await ev('!!navigator.serviceWorker.controller'), 'the open page is controlled by the first worker');
    check(await stampOf() === V1, 'the open page is build ' + V1);
    siteDir = site2; seen.length = 0;
    await evp('navigator.serviceWorker.getRegistration().then(function (r) { return r.update(); }).then(function () { return 1; })');
    check(await waitP("navigator.serviceWorker.getRegistration().then(function (r) { return !!r.waiting && r.waiting.state === 'installed'; })", 60000), 'the new worker installs and waits');
    const r1 = (await regs())[0];
    check(r1.active === 'activated' && r1.waiting === 'installed', 'the old worker is still the active one while the page is open ' + JSON.stringify(await regs()));
    check(JSON.stringify((await workerKeys()).sort()) === JSON.stringify(['ember-pocket-' + V1, 'ember-pocket-' + V2].sort()), 'both versions\' caches exist: the old one is kept for the open page');
    {
      const want2 = precacheOf(site2).map((e) => new URL(e, APP).href), have2 = await cacheUrls('ember-pocket-' + V2);
      check(want2.length === have2.length && want2.every((u) => have2.includes(u)), 'the new cache is complete (' + have2.length + ' of ' + want2.length + '; missing ' + want2.filter((u) => !have2.includes(u)).slice(0, 3).join(' ') + ')');
    }
    {
      const again = seen.filter((s) => /^\/app\/(ember_console\.wasm|ember_console_page\.js|carts\/\w+\.ember)/.test(s.path));
      check(again.length === 0 && seen.some((s) => s.path.startsWith('/app/app.js?')), 'an update that leaves the program and the games as they are fetches none of them again (' + seen.length + ' requests; ' + again.slice(0, 3).map((s) => s.path).join(' ') + ')');
    }
    seen.length = 0;
    await ev(tool('docs')); await ev(tool('music'));
    check(await wait('EP.DocsUI && EP.DocsUI.create && EP.Music && EP.MusicUI', 30000), 'the open page still lazy loads its parts');
    check(!seen.some((s) => s.path.includes('v=' + V1)), 'those loads came from the old cache, not from the new deploy');
    check(await stampOf() === V1, 'the open page was not swapped');

    await probe();
    check(await waitP("caches.keys().then(function (k) { k = k.filter(function (n) { return n.startsWith('ember-pocket-'); }); return k.length === 1 && k[0] === 'ember-pocket-" + V2 + "'; })", 90000), 'with the app closed the new worker activates and deletes the old cache');
    check(await waitP("navigator.serviceWorker.getRegistration('/app/').then(function (r) { return !!r && !!r.active && r.active.state === 'activated' && !r.waiting && !r.installing; })", 30000), 'one active worker, none waiting ' + JSON.stringify(await regs()));

    seen.length = 0;
    await g.nav(APP);
    check(await booted() && await stampOf() === V2, 'the next open runs the new build ' + V2);
    check(await ev('!!navigator.serviceWorker.controller'), 'and is controlled at once');
    // (the worker's own file is no part of that: it never comes from a cache, and the page asks for it at every visit, pwa_register.js)
    const fromServer = seen.filter((s) => s.path !== '/app/' && s.path !== '/app/sw.js' && s.path !== LIST && !/^\/app\/\?/.test(s.path) && !/^\/api\//.test(s.path));
    check(!seen.some((s) => s.path.startsWith(LIST)), 'and so did its list of games: it lies beside the page it belongs to');
    check(fromServer.length === 0, 'its files came from the new cache (' + fromServer.slice(0, 3).map((s) => s.path).join(' ') + ')');
    const oldLoad = await evp("fetch('ide_md.js?v=" + V1 + "').then(function (r) { return r.text().then(function (t) { return { ok: r.ok, status: r.status, size: t.length }; }); })");
    check(oldLoad.ok && oldLoad.size > 10000, 'a lazy load that an older open page makes (stamp ' + V1 + ') falls back to the network and gets the file, not a 404 (' + oldLoad.status + ')');
    check(!(await cacheUrls('ember-pocket-' + V2)).some((u) => u.includes('v=' + V1)), 'it is not written into the new cache');
    await setOffline(true);
    await g.nav(APP + '?cart=hello');
    check(await booted() && await stampOf() === V2, 'offline after the update: the new build boots from its cache');
    await setOffline(false);
  });

  await sect('off', async () => {
    // the site as it is published while tools/pwa/worker_mode says off: who has no worker never meets one. (Who has one is freed of it: section "back".)
    console.log('== the site without a worker (load ' + load() + ')');
    const off = path.join(fs.mkdtempSync(path.join(OUT, 'off-')), 'site');
    execFileSync('bash', [path.join(root, 'tools', 'stage_console_site.sh'), root, off], { stdio: ['ignore', 'ignore', 'inherit'], env: { ...process.env, EMBER_WORKER: 'off' } }); fs.copyFileSync(path.join(root, 'tools', 'pages_404.html'), path.join(off, '404.html'));
    const none = async () => (await regs()).length === 0 && (await workerKeys()).length === 0, pages = () => seen.filter((s) => s.mode === 'navigate').length;
    await probe(); await evp("navigator.serviceWorker.getRegistrations().then(function (l) { return Promise.all(l.map(function (r) { return r.unregister(); })); }).then(function () { return caches.keys(); }).then(function (k) { return Promise.all(k.filter(function (n) { return n.startsWith('ember-pocket-'); }).map(function (n) { return caches.delete(n); })); })");
    swDir = null; siteDir = off; await g.send('Network.clearBrowserCache'); seen.length = 0;
    await g.nav(APP + '?cart=hello'); check(await booted() && await stampOf() === versionOf(off), 'a first visit: the page works');
    check(await waitP("new Promise(function (ok) { ok(EP.App.shown === true && EP.App.M._ec_stat(0) > 120); })", 60000), 'the game runs'); await sleep(4000);
    const full = seen.filter((s) => s.bytes > 0).map((s) => s.path), twice = full.filter((p, i) => full.indexOf(p) !== i);
    check(await none() && !seen.some((s) => s.path === '/app/sw.js'), 'no worker is registered, and nobody asks for one');
    check(pages() === 1 && full.length > 10 && twice.length === 0, 'the page is loaded once and no file is sent twice (' + full.length + ' files; twice: ' + (twice.join(' ') || 'none') + ')');
    seen.length = 0; await g.nav('about:blank'); await g.nav(APP + '?cart=hello'); check(await booted(), 'the next visit: the page works'); await sleep(3000);
    check(await none() && pages() === 1 && seen.filter((s) => s.bytes > 0).length === 0, 'again no worker, one page, and every file comes from the browser\'s own store (' + seen.filter((s) => s.bytes > 0).map((s) => s.path).join(' ') + ')');
  });

  await sect('back', async () => {
    // A worker that is out is in the visitors' browsers, and the page of a broken one may never come: then nothing of ours runs there. What takes it back is another sw.js, which the
    // browser itself asks for at every visit. Without one the broken worker stays (tools/pwa/stage_pwa.py, check).
    console.log('== a broken worker is taken back, and the worker as a whole (load ' + load() + ')');
    const clean = async () => { await probe(); await evp("navigator.serviceWorker.getRegistrations().then(function (l) { return Promise.all(l.map(function (r) { return r.unregister(); })); }).then(function () { return caches.keys(); }).then(function (k) { return Promise.all(k.filter(function (n) { return n.startsWith('ember-pocket-'); }).map(function (n) { return caches.delete(n); })); })"); };
    const active = () => waitP("navigator.serviceWorker.getRegistration('/app/').then(function (r) { return !!r && !!r.active && r.active.state === 'activated' && !r.installing; })", 60000);
    const good = fs.readFileSync(path.join(site1, 'sw.js'), 'utf8'), put = (text) => { const d = fs.mkdtempSync(path.join(OUT, 'sw-')); fs.writeFileSync(path.join(d, '404.html'), 'not here'); if (text) fs.writeFileSync(path.join(d, 'sw.js'), text); return d; };
    const first = 'async function page(request) {'; if (good.split(first).length !== 2) throw new Error('the broken worker does not fit sw_template.js any more');
    const broken = put(good.replace(first, first + " throw new Error('broken');")), nothing = put(null);
    const list = 'const PRECACHE = ['; if (good.split(list).length !== 2) throw new Error('the refused worker does not fit sw_template.js any more');
    const refused = put(good.replace(list, list + '\n  "admin/index.html",')), out = put(fs.readFileSync(path.join(root, 'tools', 'pwa', 'sw_off.js'), 'utf8'));
    // one visit: is the page there? The browser asks for sw.js beside it; it has had that answer when the visit is over.
    const visit = async () => {
      await g.nav('about:blank'); await sleep(500); seen.length = 0; await g.send('Page.navigate', { url: APP + '?cart=hello&visit=' + Math.random() });
      for (let i = 0; i < 150 && !seen.some((s) => s.path === '/app/sw.js'); i++) await sleep(200);
      const there = await ev("!!document.querySelector('meta[name=\"ember-build\"]')") === true && await booted();
      await sleep(2500); return there;
    };
    const visits = async (most) => { let n = 1; while (n <= most && !(await visit())) n++; return n; };
    siteDir = site1;
    for (const [what, after, cured] of [['the version before is published again', null, true], ['the worker that takes itself out is published', out, true],
      ['control: sw.js is only taken away', nothing, false], ['control: the version before has a worker that the host refuses, as all had until 2027-01-02', refused, false]]) {
      await clean(); swDir = broken; await g.nav(APP + '?cart=hello'); check(await booted() && await active(), 'a visitor gets a worker that answers the page with an error');
      check(!(await visit()), 'and then no page comes any more'); swDir = after;
      const n = await visits(4); check(cured ? n <= 3 : n > 4, what + ': ' + (n > 4 ? 'the page does not come back in four visits' : 'the page is back at visit ' + n));
    }
    await clean(); swDir = null; await g.nav(APP + '?cart=hello'); check(await booted() && await active(), 'a visitor with the worker of today');
    await ev("localStorage.setItem('kept-by-the-visitor', 'yes')");
    const off = path.join(fs.mkdtempSync(path.join(OUT, 'off-')), 'site');
    execFileSync('bash', [path.join(root, 'tools', 'stage_console_site.sh'), root, off], { stdio: ['ignore', 'ignore', 'inherit'], env: { ...process.env, EMBER_WORKER: 'off' } }); fs.copyFileSync(path.join(root, 'tools', 'pages_404.html'), path.join(off, '404.html'));
    siteDir = off; const made = (await cacheKeys()).filter((k) => !k.startsWith('ember-pocket-')).length;
    check(await visit() && await stampOf() === versionOf(off), 'the worker is taken back (EMBER_WORKER=off): the page comes'); check(seen.filter((s) => s.mode === 'navigate').length === 1, 'once: nothing loads it anew');
    await probe(); const gone = () => waitP("Promise.all([navigator.serviceWorker.getRegistrations(), caches.keys()]).then(function (r) { return r[0].length === 0 && !r[1].some(function (k) { return k.startsWith('ember-pocket-'); }); })", 30000);
    check(await gone(), 'and the worker and its store are gone after that one visit');
    check(await visit() && await ev("navigator.serviceWorker.controller === null && localStorage.getItem('kept-by-the-visitor') === 'yes'") && (await cacheKeys()).filter((k) => !k.startsWith('ember-pocket-')).length >= made, 'the next visit has no worker; what the visitor and the page have kept is still there');
    await probe(); check(await gone(), 'and none stays afterwards');
    siteDir = site1; check(await visit() && await stampOf() === V1, 'the worker goes out again: the page comes'); await probe();
    check(await active() && (await cacheUrls('ember-pocket-' + V1)).length === precacheOf(site1).length, 'and the visitor has the worker again, with its whole list');
  });

  const e = errs().filter((l) => !(/^EXC .*ember_console_page\.js/.test(l) && trial-- > 0));   // (section "halves" puts an error into the program's script once)
  check(e.length === 0, 'no console errors or exceptions overall' + (e.length ? ': ' + e[0] : ''));
} catch (e) {
  check(false, 'threw ' + (e && e.stack));
} finally { g.close(); await stopShell(); }

if (!process.env.KEEP) for (const d of ['site1', 'site2', 'next_root']) fs.rmSync(path.join(OUT, d), { recursive: true, force: true });
console.log('pwa_check: ' + checks + ' checks, ' + fails + ' failed, load ' + load());
srv.close();
console.log(fails ? 'pwa_check: FAIL' : 'pwa_check: PASS');
process.exit(fails ? 1 : 0);
