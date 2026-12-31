// node live_check.mjs : `node ember-kit.mjs live`, seen in a real browser: the real web app on 127.0.0.1 with a project's game open, the swap at every save, the line for a
// compile error, and the way back (a fault, or "Send to my agent") as a report that `play` repeats.
//   HS=/usr/bin/chromium OUT=/some/dir [PORT=9891 KPORT=9892 DBG=9893] [ONLY=basic,swap,error,fault,button,multi,saves] [SHOTS=/dir] node tools/page_check/live_check.mjs [repo_root]
// It stages the site (tools/stage_console_site.sh) into OUT, serves it on 127.0.0.1 as "the site", runs the kit's `live` (a child process, its own cache and project folder)
// against it, and drives the live address in a headless browser (never the user's browser):
//   basic    a game of one file loads and plays; the page is the web app (no service worker, no Market, no sign-in), every request goes to the live address and to a
//            file of the list, nothing is refused, the browser says nothing against its Content-Security-Policy
//   swap     a save swaps the page to the new version with the game's state kept (and with --restart the game starts again); the saves of the game stay in both
//   error    a version that does not compile: the old game keeps running, the page shows file:line and message, and the next good one takes over
//   fault    a game that faults on a button, found with the real keys: the report comes by itself; its key script, seed and saves make `play` fault at the SAME tick; the
//            controls (another seed, the keys one tick later) do not
//   button   "Send to my agent" without a fault: the kit's replay shows the same picture; a game with a light plane, several files (Cinder Run)
//   multi    a game of several files: a burst of saves of many files is ONE swap; a change in a part file swaps
// No check waits a fixed time: each waits for a state, with a generous limit. One line per check, exit 1 on a failure.
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { execFileSync, spawn } from 'node:child_process';
import { launch, sleep, endBrowser } from '../display/gl/cdp.mjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9891), DBG = +(process.env.DBG || 9893);
const SHOTS = process.env.SHOTS || path.join(OUT, 'shots');
fs.mkdirSync(SHOTS, { recursive: true });
const only = (n) => !process.env.ONLY || process.env.ONLY.split(',').includes(n);
let fails = 0, checks = 0;
const check = (c, m) => { checks++; console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) fails++; };
const KIT = path.join(root, 'web', 'console', 'agent', 'ember-kit.mjs');

const run = fs.mkdtempSync(path.join(OUT, 'run-'));
const site = path.join(run, 'site');
execFileSync('bash', [path.join(root, 'tools', 'stage_console_site.sh'), root, site], { stdio: ['ignore', 'ignore', 'inherit'] });
const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.mjs': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.png': 'image/png', '.md': 'text/markdown', '.txt': 'text/plain', '.woff2': 'font/woff2' };
const srv = http.createServer((q, r) => {   // "the site": what the kit fetches the web app's files from
  let f = path.join(site, decodeURIComponent(new URL(q.url, 'http://x').pathname));
  if (path.relative(site, f).startsWith('..')) { r.writeHead(404); r.end(); return; }
  if (fs.existsSync(f) && fs.statSync(f).isDirectory()) f = path.join(f, 'index.html');
  if (!fs.existsSync(f)) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream' });
  r.end(fs.readFileSync(f));
}).listen(PORT, '127.0.0.1');
const BASE = 'http://127.0.0.1:' + PORT + '/';
const listed = new Set(Object.keys(JSON.parse(fs.readFileSync(path.join(site, 'agent', 'live_manifest.json'), 'utf8')).files));
const cache = path.join(run, 'cache');

// ---- the kit's `live`, as a person's agent would run it ----
function kitEnv() { return { ...process.env, EMBER_KIT_CACHE: cache, EMBER_SITE: BASE }; }
/** Starts `live` in a project folder; resolves when it has said its address. Its own stderr is kept (one line for each compile, each report, each refusal). */
async function live(dir, args = []) {
  const p = spawn(process.execPath, [KIT, 'live', 'game', '--port', '0', ...args], { cwd: dir, env: kitEnv(), stdio: ['ignore', 'pipe', 'pipe'] });
  const L = { p, out: '', err: '', url: '', closed: false };
  p.stdout.on('data', (d) => { L.out += d; });
  p.stderr.on('data', (d) => { L.err += d; });
  p.on('close', () => { L.closed = true; });
  for (let i = 0; i < 1200 && !L.closed; i++) { const m = /live: (http:\/\/127\.0\.0\.1:\d+\/)/.exec(L.out); if (m) { L.url = m[1]; break; } await sleep(50); }
  L.compiled = () => [...L.err.matchAll(/live: version (\d+) compiled/g)].map((m) => +m[1]);
  L.stop = async () => { if (!L.closed) { p.kill('SIGINT'); for (let i = 0; i < 200 && !L.closed; i++) await sleep(50); } return L.closed; };
  return L;
}
/** The kit's command line in a project folder. */
const kit = (cwd, args) => new Promise((resolve) => {
  const p = spawn(process.execPath, [KIT, ...args], { cwd, env: kitEnv() });
  let out = '', err = '';
  p.stdout.on('data', (d) => { out += d; }); p.stderr.on('data', (d) => { err += d; });
  p.on('close', (code) => resolve({ code, out, err }));
});
const proj = (name) => { const d = path.join(run, name); fs.mkdirSync(path.join(d, 'game'), { recursive: true }); return d; };
const put = (dir, file, text) => fs.writeFileSync(path.join(dir, 'game', file), text);

// ---- the games ----
// (the web module has no ec_watch yet, so the game shows what a test wants to know in its save slots: 0 best, 1 n, 2 more)
const COUNTER = (colour, more = false) => `// @cart.title: Counter
global n: i64 = 0;
global best: i64 = 0;
${more ? 'global more: i64 = 5;' : ''}
@entry fn boot() -> i64 { best = load(0); return 1; }
@on_tick
fn tick() {
    n += 1;
    save(1, n);
    ${more ? 'save(2, more);' : ''}
    if (btnp(4)) { best += 10; save(0, best); }
    cls(${colour});
    color(15); rect(n % 150, 60, 8, 8);
    cursor(2, 2); text("N "); num(n);
    cursor(2, 12); text("B "); num(best);
}
`;
// faults when A is held and a random number says so: WHEN depends on the seed and on when the button was pressed
const FAULTY = `// @cart.title: Fault on A
global a: i64[4];
global n: i64 = 0;
global px: i64 = 76;
@entry fn boot() -> i64 { return 1; }
@on_tick
fn tick() {
    n += 1;
    if (btn(0)) { px -= 2; }
    if (btn(1)) { px += 2; }
    if (btn(4) && rnd(14) == 0) { a[n % 100 + 4] = 1; }
    cls(1); color(15); rect(px, 100, 8, 8); cursor(2, 2); num(n);
}
`;
const BROKEN = COUNTER(1).replace('cls(1);', 'rectt(1, 2, 3, 4);');

// ---- the browser ----
const B = await launch(path.join(run, 'profile'), DBG);
const ev = (e) => B.ev(e);
const evj = async (e) => JSON.parse(await B.ev('JSON.stringify(' + e + ')'));
const wait = async (expr, ms = 90000) => { for (let t = 0; t < ms; t += 50) { let v = false; try { v = await ev('!!(' + expr + ')'); } catch (e) { v = false; } if (v) return true; await sleep(50); } return false; };
await B.send('Network.enable'); await B.send('Log.enable');
const SLOT = { best: 0, n: 1, more: 2 };
const watch = (name) => ev(`(function () { var M = EP.App.M; return M.HEAP32[(M._ec_saves() >> 2) + ${SLOT[name]}]; })()`);
const frame = () => ev('EP.App.M._ec_stat(0)');
const bar = () => ev('(document.getElementById("liveBar") || {}).textContent || ""');
async function open(url, w = 1280, h = 900, mobile = false) {
  await B.send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: mobile ? 2 : 1, mobile });
  await B.send('Page.resetNavigationHistory');
  const from = B.events.length;
  await B.nav(url);
  const ok = await wait('window.EP && EP.App && EP.App.state.loaded && document.getElementById("liveBar") && EP.App.M._ec_stat(0) > 5', 90000);
  return { ok, from };
}
const urlsSince = (from) => B.events.slice(from).filter((e) => e.method === 'Network.requestWillBeSent').map((e) => e.params.request.url);
const wrongSince = (from) => B.events.slice(from).filter((e) => (e.method === 'Log.entryAdded' && /Content Security Policy|Refused to|blocked|Failed to load resource/i.test(e.params.entry.text)) || e.method === 'Runtime.exceptionThrown' ||
  (e.method === 'Runtime.consoleAPICalled' && e.params.type === 'error')).map((e) => JSON.stringify(e.params).slice(0, 200));
const sw = () => ev('navigator.serviceWorker ? navigator.serviceWorker.getRegistrations().then(function (r) { return r.length; }) : 0');
const planned = (dir) => path.join(dir, '.ember-kit', 'out', 'live');
const reportOf = (dir, n) => { try { return JSON.parse(fs.readFileSync(path.join(planned(dir), 'report-' + n, 'report.json'), 'utf8')); } catch (e) { return null; } };
const waitFor = async (fn, ms = 90000) => { for (let t = 0; t < ms; t += 50) { const v = await fn(); if (v) return v; await sleep(50); } return null; };

// ================================================================ basic ===============================================================
let dirBasic = null, LB = null;
if (only('basic') || only('swap') || only('error') || only('button')) {
  dirBasic = proj('basic');
  put(dirBasic, 'main.ember', COUNTER(1));
  LB = await live(dirBasic);
  check(/^http:\/\/127\.0\.0\.1:\d+\/$/.test(LB.url), 'live says its address, on 127.0.0.1 (' + LB.url + ')');
}
if (only('basic')) {
  const o = await open(LB.url);
  check(o.ok, 'the page opens and the game runs');
  const st = await evj('{ cart: EP.App.state.cartId, trapped: EP.App.state.trapped, backend: EP.App.M._ec_stat(16), text: document.getElementById("liveBar").textContent }');
  check(st.cart === '#link' && !st.trapped && /version 1/.test(st.text), 'the game is open as the page\'s one preview cart, version 1 (' + st.text.slice(0, 60) + ')');
  check(st.backend !== 3, 'the game runs on the interpreter, as `play` does (back end ' + st.backend + ')');
  check((await sw()) === 0 && !(await ev('!!navigator.serviceWorker && !!navigator.serviceWorker.controller')), 'no service worker is registered here, and none controls the page');
  check(await ev('!document.querySelector("link[rel=manifest]") && !document.querySelector("script[src*=pwa_install]")'), 'the page has no web manifest and no install script');
  const urls = urlsSince(o.from);
  const own = 'http://127.0.0.1:' + new URL(LB.url).port + '/';
  const outside = urls.filter((u) => !u.startsWith(own) && !/^(data|blob):/.test(u));
  const names = urls.filter((u) => u.startsWith(own)).map((u) => decodeURIComponent(new URL(u).pathname.slice(1)));
  const unlisted = names.filter((n) => n !== '' && !listed.has(n) && !/^__live\/(state|report)$/.test(n));
  check(urls.length > 20 && outside.length === 0, 'every request of the page (' + urls.length + ') goes to the live address; none to another one (' + outside.slice(0, 3).join(' ') + ')');
  check(unlisted.length === 0 && !names.some((n) => /^api\//.test(n)), 'and each is a file of the list or the kit\'s own two paths: no Market, no score server, no sign-in (' + unlisted.slice(0, 3).join(' ') + ')');
  check(!/live: (refused|a request failed)/.test(LB.err), 'the kit refused no request of the page');
  const bad = wrongSince(o.from);
  check(bad.length === 0, 'the browser has nothing to say against the page\'s Content-Security-Policy, and no error (' + bad.slice(0, 2).join(' ') + ')');
  const hdr = JSON.parse(await ev('(async function () { var r = await fetch("/", { cache: "no-store" }); return JSON.stringify({ csp: r.headers.get("content-security-policy"), nosniff: r.headers.get("x-content-type-options"), corp: r.headers.get("cross-origin-resource-policy"), xfo: r.headers.get("x-frame-options"), cors: r.headers.get("access-control-allow-origin") }); })()'));
  check(/frame-ancestors 'none'/.test(hdr.csp) && /connect-src 'self'/.test(hdr.csp) && hdr.nosniff === 'nosniff' && hdr.corp === 'same-origin' && hdr.xfo === 'DENY' && hdr.cors === null, 'the page comes with the Content-Security-Policy, nosniff, same-origin resource policy and a frame ban, and no CORS header');
  const f0 = await frame(); const f1 = await waitFor(async () => { const f = await frame(); return f > f0 + 30 ? f : 0; });
  check(f1 > f0, 'and it keeps running (' + f0 + ' to ' + f1 + ')');
  await ev('1');
  await B.shot(path.join(SHOTS, 'live_desktop_normal.png'));
  await open(LB.url, 390, 844, true);
  await B.shot(path.join(SHOTS, 'live_phone_normal.png'));
}

// ================================================================ swap ================================================================
if (only('swap')) {
  await open(LB.url);
  await ev('1');
  const n0 = await waitFor(async () => { const n = +(await watch('n')); return n > 60 ? n : 0; });
  await B.key('a', 80);
  const b0 = await waitFor(async () => { const b = +(await watch('best')); return b >= 10 ? b : 0; });
  check(n0 > 60 && b0 === 10, 'the game ran and saved (n ' + n0 + ', best ' + b0 + ')');
  const before = LB.compiled().length;
  put(dirBasic, 'main.ember', COUNTER(2, true));
  const swapped = await wait('/Version \\d+ loaded/.test(document.getElementById("liveBar").textContent) && !/version 1 /i.test(document.getElementById("liveBar").textContent)');
  const n1 = +(await watch('n')), b1 = +(await watch('best')), more = +(await watch('more'));
  check(swapped && LB.compiled().length === before + 1, 'a save makes the page swap to the new version (the kit compiled exactly one: ' + LB.compiled().join(',') + ')');
  check(n1 >= n0 && b1 === 10 && more === 5, 'the state was kept by the engine\'s hot swap: n went on (' + n0 + ' to ' + n1 + '), best stayed ' + b1 + ', the new global is there (' + more + ')');
  check(await ev('document.getElementById("liveBar").textContent.indexOf("kept going") > 0'), 'and the page says so');
  // the other mode: the game starts again at the swap, the saves stay
  const L2 = await live(dirBasic, ['--restart']);
  await open(L2.url);
  await waitFor(async () => (+(await watch('n')) > 90 ? 1 : 0));
  await B.key('a', 80);
  await waitFor(async () => (+(await watch('best')) >= 10 ? 1 : 0));
  const nBefore = +(await watch('n'));
  put(dirBasic, 'main.ember', COUNTER(3, true));
  const restarted = await wait('document.getElementById("liveBar").textContent.indexOf("started again") > 0');
  const nAfter = +(await watch('n')), bAfter = +(await watch('best'));
  check(restarted && nAfter < nBefore && bAfter === 10, 'with --restart the game starts again at a save (n ' + nBefore + ' to ' + nAfter + ') and its saves stay (best ' + bAfter + ')');
  check(await L2.stop(), 'live ends at Ctrl+C (SIGINT) and the process is gone');
  put(dirBasic, 'main.ember', COUNTER(1));
  await open(LB.url);
}

// ================================================================ error ===============================================================
if (only('error')) {
  await open(LB.url);
  const f0 = await frame();
  put(dirBasic, 'main.ember', BROKEN);
  const shown = await wait('(function () { var p = document.querySelector(".live-problem"); return p && !p.hidden && /main\\.ember:\\d+:\\d+/.test(p.textContent); })()');
  const line = await ev('document.querySelector(".live-problem").textContent');
  check(shown && /game\/main\.ember:\d+:\d+/.test(line), 'a version that does not compile: the page shows file:line:col and the message (' + line.slice(0, 80) + ')');
  const f1 = await waitFor(async () => { const f = await frame(); return f > f0 + 20 ? f : 0; });
  check(f1 > f0 && !(await ev('EP.App.state.trapped')), 'and the old game keeps running (frame ' + f0 + ' to ' + f1 + ')');
  check(/does not compile/.test(await bar()), 'the line says the last save does not compile');
  await B.shot(path.join(SHOTS, 'live_desktop_error.png'));
  await open(LB.url, 390, 844, true);
  await B.shot(path.join(SHOTS, 'live_phone_error.png'));
  await open(LB.url);
  put(dirBasic, 'main.ember', COUNTER(4));
  const healed = await wait('(function () { var p = document.querySelector(".live-problem"); return p && p.hidden && /Version \\d+ loaded/.test(document.getElementById("liveBar").textContent); })()');
  check(healed, 'the next version that compiles takes over and the problem line goes');
  put(dirBasic, 'main.ember', COUNTER(1));
  await wait('/Version \\d+ loaded/.test(document.getElementById("liveBar").textContent)');
}
if (LB && !only('button') && !only('multi')) await LB.stop();

// ================================================================ fault ===============================================================
if (only('fault')) {
  const dir = proj('fault');
  put(dir, 'main.ember', FAULTY);
  const L = await live(dir);
  const o = await open(L.url);
  check(o.ok, 'a game that faults on a button: the page opens it');
  // the real keys: walk to the right and hold A until the game stops
  await B.key('right', 200);
  for (let i = 0; i < 40 && !(await ev('EP.App.state.trapped')); i++) { await B.key('right', 70); await B.key('a', 200); }
  check(await wait('EP.App.state.trapped'), 'the game stopped with a fault while the keys were pressed');
  const got = await waitFor(() => reportOf(dir, 1));
  check(!!got && got.reason === 'fault', 'a report came by itself (report 1)');
  if (got) {
    check(got.fault && got.fault.tick > 0 && got.pageFault.tick === got.fault.tick, 'the kit\'s own replay stopped at the tick the page said (' + (got.fault && got.fault.tick) + ')');
    check(got.repeats === true && got.pictureSame === true, 'the kit says it repeats, and the screen it ends with is the page\'s, pixel for pixel');
    check(/main\.ember:\d+/.test(got.fault.file + ':' + got.fault.line) && got.fault.file === 'game/main.ember' && got.fault.line === 11, 'file and line are those of the file the person wrote (' + got.fault.file + ':' + got.fault.line + ')');
    const barText = await waitFor(async () => { const t = await bar(); return /sent to your agent/.test(t) ? t : ''; });
    check(!!barText && /repeats exactly/.test(barText), 'the page tells the person that it was sent (' + String(barText).slice(0, 70) + ')');
    // PROOF: `play`, from nothing but the report, faults at the same tick
    const sum = fs.readFileSync(path.join(planned(dir), 'report-1', 'summary.txt'), 'utf8');
    const cmd = (/repeat it:\n  (node ember-kit\.mjs play .+)/.exec(sum) || [])[1] || '';
    check(/--seed -?\d+ --keys-file \S+ --ticks \d+ --pad-caps \d+/.test(cmd), 'the report holds the command that repeats it');
    const args = cmd.replace(/^node ember-kit\.mjs /, '').split(' ');
    const again = await kit(dir, [...args, '--json']);
    const j = JSON.parse(again.out || '{}');
    check(again.code === 1 && j.fault && j.fault.tick === got.fault.tick && j.fault.message === got.fault.message, '`play` with that command faults at the SAME tick with the same message (tick ' + (j.fault && j.fault.tick) + ')');
    // CONTROLS: the proof must be able to fail. Another seed, or the same keys one tick later, give other results
    const seed = +args[args.indexOf('--seed') + 1];
    const tickOf = async (a) => { const r = await kit(dir, [...a, '--json']); const x = JSON.parse(r.out || '{}'); return x.fault ? x.fault.tick : -1; };
    const ticks = [];
    for (const k of [1, 2, 3, 4, 5, 6]) { const a = args.slice(); a[a.indexOf('--seed') + 1] = String(seed + k); ticks.push(await tickOf(a)); }
    check(ticks.some((t) => t !== got.fault.tick), 'control: with other seeds it does not always fault at that tick (' + ticks.join(', ') + ')');
    const keys = fs.readFileSync(path.join(planned(dir), 'report-1', 'keys.txt'), 'utf8').trim();
    const shifted = [];
    for (let k = 1; k <= 6; k++) {
      const a = args.slice(); const i = a.indexOf('--keys-file'); a.splice(i, 2, '--keys', 'wait ' + k + ', ' + keys);
      shifted.push(await tickOf(a));
    }
    check(shifted.some((t) => t !== got.fault.tick), 'control: with the keys later by 1 to 6 ticks it does not always fault at that tick (' + shifted.join(', ') + ')');
    const lines = (await kit(dir, ['live', '--report'])).out;
    check(/FAULT at tick \d+/.test(lines) && /come from the game/.test(lines) && /repeats: YES/.test(lines), '`live --report` gives the report with what happened, file and line, the tick, and that it repeats');
  }
  await B.shot(path.join(SHOTS, 'live_desktop_fault.png'));
  await open(L.url, 390, 844, true);
  await B.key('right', 100);
  for (let i = 0; i < 40 && !(await ev('EP.App.state.trapped')); i++) { await B.key('a', 250); }
  await wait('EP.App.state.trapped');
  await waitFor(async () => (/sent to your agent/.test(await bar()) ? 1 : 0));
  await ev('document.getElementById("liveBar").scrollIntoView()');
  await B.shot(path.join(SHOTS, 'live_phone_fault.png'));
  check(await L.stop(), 'live ends at Ctrl+C');
}

// ================================================================ button / multi =======================================================
if (only('button')) {
  await open(LB.url);
  const n0 = await waitFor(async () => (+(await watch('n')) > 40 ? 1 : 0));
  for (let i = 0; i < 3; i++) { await B.key('right', 80); await B.key('a', 80); }
  await ev('document.querySelector(".live-send").click()');
  const got = await waitFor(() => reportOf(dirBasic, 1));
  check(!!n0 && !!got && got.reason === 'button' && got.fault === null && got.ticks > 40, 'a game of one file: "Send to my agent" without a fault makes a report');
  check(got && got.repeats === true && got.pictureSame === true && got.exact === true, 'the kit\'s replay of the buttons ends with the same screen (picture and frame hash), exact (' + (got && got.ticks) + ' ticks)');
  await LB.stop();
}
if (only('button') || only('multi')) {
  // several files, a light plane: Cinder Run
  const dir = proj('multi');
  const src = path.join(root, 'console', 'carts', 'cinder_run');
  for (const f of fs.readdirSync(src)) if (/\.ember$/.test(f)) put(dir, f, fs.readFileSync(path.join(src, f), 'utf8'));
  const L = await live(dir);
  check(L.compiled().length === 1, 'Cinder Run (' + fs.readdirSync(path.join(dir, 'game')).length + ' files) compiles in the kit');
  const o = await open(L.url);
  check(o.ok && !(await ev('EP.App.state.trapped')), 'and runs in the page');
  for (const k of ['start', 'a']) { await B.key(k, 80); await sleep(200); }
  await waitFor(async () => (await frame()) > 200);
  await B.key('right', 400);
  await ev('document.querySelector(".live-send").click()');
  const got = await waitFor(() => reportOf(dir, 1));
  check(!!got && got.reason === 'button' && got.repeats === true && got.pictureSame === true, 'a game of several files with a light plane: the report repeats, the screen is the page\'s pixel for pixel (' + (got && got.ticks) + ' ticks; ' + (got ? got.notes.length : '?') + ' notes)');
  // a burst of saves of many files is one swap
  const v0 = L.compiled().length;
  const names = ['constants.ember', 'hud.ember', 'audio.ember', 'world.ember'];
  for (const n of names) put(dir, n, fs.readFileSync(path.join(dir, 'game', n), 'utf8') + '\n// burst ' + n + '\n');
  const swapped = await waitFor(() => (L.compiled().length > v0 ? 1 : 0));
  check(!!swapped && L.compiled().length === v0 + 1, 'four files saved at once: one version (' + L.compiled().join(',') + ')');
  put(dir, 'hud.ember', fs.readFileSync(path.join(dir, 'game', 'hud.ember'), 'utf8') + '\n// one more\n');
  await waitFor(() => (L.compiled().length > v0 + 1 ? 1 : 0));
  check(L.compiled().join() === '1,2,3', 'and the next save is the next version, so nothing came between: ' + L.compiled().join(','));
  check(await wait('/Version 3 loaded/.test(document.getElementById("liveBar").textContent)') && !(await ev('EP.App.state.trapped')), 'the page swapped to it, the game goes on');
  await L.stop();
}

// ================================================================ the end ==============================================================
if (LB && !LB.closed) await LB.stop();
endBrowser(DBG);
srv.close();
console.log(checks + ' checks, ' + fails + ' failed');
console.log('live_check: ' + (fails ? 'FAIL' : 'PASS'));
setTimeout(() => process.exit(fails ? 1 : 0), 300);
