// node tools/perf/web_load_bench.mjs [repo_root]   HS=/usr/bin/chromium OUT=<fresh empty folder>
//   [SITE=<staged site folder>] [SITE2=<the next one>] [CARTS=launcher,ridge_run,cairnlight] [LINKS=none,4g,3g] [CPUS=1,4,6] [VISITS=first,second] [RUNS=3] [PLAY=0] [PHONE=1]
//   [QUERY=worker=1] [TRACE=1] [PROF=1] [PORT=9811 DBG=9813] [JSON=<file for all numbers>]
// How long a player waits. It opens the STAGED site (SITE, or the repository staged into OUT) as a host like Cloudflare Pages serves it: HTTP/2 over TLS, brotli 4,
// the same Cache-Control, the service worker too. All connections of the browser, the page's and the worker's, go through ONE line: a proxy with one queue
// (Redirects and files that are not there are answered as the public host answers them, tools/pwa/pages_host.cjs: a worker that is never installed there is not installed here either,
// and the line of that visit says NO WORKER. STAY=<s>: stay that long after the 60th tick, and count what came over the line until then. AGED=1: who comes back does so more than
// four hours later, when the browser asks again about every script it kept.)
// that lets through LINKS' kbit/s and adds its round trip (the browser's own slowed network is given to each part alone, so a worker that fetches in the background would cost
// nothing). CPUS slows the page's main thread (Emulation.setCPUThrottlingRate); other threads (the browser compiles WebAssembly on them) stay as fast as this machine.
//   first    an empty browser;
//   second   the same browser again, once its worker has everything (the page left and opened anew);
//   updated  the same once more, after the site was published anew (SITE2: the same staged site with a small change in one script);
// For each: the time to the first picture of the game that was asked for (EP.App.state.loaded with it, and the picture after), to the end of its first tick (from then on it is
// the player's) and of its 60th (then it has found its pace), what came over the line until the picture and in all, the parts of the start, and with PLAY=<seconds> what playing is like: a tick, a picture (the page's frame), pictures a second, tasks over 50 ms and what they were.
// The middle one of RUNS is printed; JSON keeps all. TRACE=1: the browser's own record of the main thread's time until the first picture, by kind and by file; PROF=1: a profile
// of the page's functions from the address to the end of the play, for a viewer of .cpuprofile files (both lie in OUT).
// This machine is no phone and is shared: compare rows of one run, not of two days.
import http2 from 'node:http2';
import net from 'node:net';
import fs from 'node:fs';
import path from 'node:path';
import zlib from 'node:zlib';
import crypto from 'node:crypto';
import os from 'node:os';
import { execFileSync } from 'node:child_process';
import { launch, sleep } from '../display/gl/cdp.mjs';
import pagesHost from '../pwa/pages_host.cjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT to a fresh folder');
fs.mkdirSync(OUT, { recursive: true });
const PORT = +(process.env.PORT || 9811), DBG = +(process.env.DBG || 9813);
const list = (name, def) => (process.env[name] || def).split(',').filter(Boolean);
const CARTS = list('CARTS', 'launcher,ridge_run,cairnlight'), LINK_NAMES = list('LINKS', 'none,4g,3g'), CPUS = list('CPUS', '1,4,6').map(Number), VISITS = list('VISITS', 'first,second');
const RUNS = +(process.env.RUNS || 3), PLAY = +(process.env.PLAY || 0), PHONE = process.env.PHONE !== '0', QUERY = process.env.QUERY || '', TRACE = process.env.TRACE === '1', PROF = process.env.PROF === '1';
// WebPageTest's profiles: kbit/s down and up, round trip in ms
const LINKS = { none: null, '4g': { down: 9000, up: 9000, rtt: 170 }, '3g': { down: 1600, up: 768, rtt: 150 } };

// ---- the site ----
let site = process.env.SITE ? path.resolve(process.env.SITE) : '';
if (!site) {
  site = path.join(OUT, 'site');
  if (!fs.existsSync(site)) execFileSync('bash', [path.join(root, 'tools', 'stage_console_site.sh'), root, site], { stdio: ['ignore', 'ignore', 'ignore'] });
}
const MIME = { '.html': 'text/html; charset=utf-8', '.js': 'application/javascript', '.css': 'text/css; charset=utf-8', '.json': 'application/json', '.ember': 'text/plain; charset=utf-8', '.wasm': 'application/wasm', '.woff2': 'font/woff2', '.png': 'image/png', '.webmanifest': 'application/manifest+json', '.txt': 'text/plain; charset=utf-8', '.md': 'text/markdown' };
const PACKED = /\.(html|js|css|json|ember|wasm|webmanifest|txt|md)$/, files = new Map();
const AGED = process.env.AGED === '1', STAY = +(process.env.STAY || 0) * 1000;
const site1 = site, site2 = process.env.SITE2 ? path.resolve(process.env.SITE2) : '';
function file(rel) {
  let f = files.get(site + '\n' + rel);
  if (f === undefined) {
    const p = path.join(site, rel); f = null;
    if (p.startsWith(site + path.sep) && fs.existsSync(p) && fs.statSync(p).isFile()) {
      const raw = fs.readFileSync(p), ext = path.extname(p);
      const body = PACKED.test(p) ? zlib.brotliCompressSync(raw, { params: { [zlib.constants.BROTLI_PARAM_QUALITY]: 4, [zlib.constants.BROTLI_PARAM_SIZE_HINT]: raw.length } }) : raw;
      f = { raw: raw.length, body, headers: { 'content-type': MIME[ext] || 'application/octet-stream', etag: 'W/"' + zlib.crc32(raw).toString(16) + raw.length + '"', 'cache-control': /\.(js|css|png|woff2)$/.test(p) && !AGED ? 'public, max-age=14400, must-revalidate' : 'public, max-age=0, must-revalidate', ...(PACKED.test(p) ? { 'content-encoding': 'br' } : {}) } };
    }
    files.set(site + '\n' + rel, f);
  }
  return f;
}
for (const w of [site2, site1].filter(Boolean)) { site = w; for (const d of fs.readdirSync(site, { recursive: true })) file(String(d).split(path.sep).join('/')); }   // packed before anything is timed
let asked = [];
const key = path.join(OUT, 'key.pem'), cert = path.join(OUT, 'cert.pem');
if (!fs.existsSync(key)) execFileSync('openssl', ['req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:prime256v1', '-nodes', '-keyout', key, '-out', cert, '-days', '30', '-subj', '/CN=localhost', '-addext', 'subjectAltName=DNS:localhost'], { stdio: 'ignore' });
// The browser is told to trust this one key. (With --ignore-certificate-errors it keeps nothing of such a site in its own store, so a visit without the worker would fetch all of it again.)
const trust = '--ignore-certificate-errors-spki-list=' + crypto.createHash('sha256').update(crypto.createPublicKey(fs.readFileSync(cert)).export({ type: 'spki', format: 'der' })).digest('base64');
const srv = http2.createSecureServer({ key: fs.readFileSync(key), cert: fs.readFileSync(cert), allowHTTP1: true }, (q, r) => {
  const a = pagesHost(site, decodeURIComponent(q.url.split('?')[0]).slice(1)), rel = a.status === 308 ? '' : path.relative(site, a.file).split(path.sep).join('/');
  const f = a.status === 308 ? null : file(rel), by = q.headers['sec-fetch-dest'] === 'empty' && q.headers.referer && /sw\.js/.test(q.headers.referer) ? 'worker' : 'page';
  asked.push({ rel, by, bytes: f ? f.body.length : 0, at: Date.now() });
  if (!f) { r.writeHead(308, { location: '/' + a.to + (q.url.includes('?') ? q.url.slice(q.url.indexOf('?')) : '') }); r.end(); return; }
  if (q.headers['if-none-match'] === f.headers.etag) { asked[asked.length - 1].bytes = 0; r.writeHead(304, f.headers); r.end(); return; }
  r.writeHead(a.status, { ...f.headers, 'content-length': f.body.length }); r.end(f.body);
});
srv.on('sessionError', () => {}); srv.on('error', (e) => { throw e; });
await new Promise((ok) => srv.listen(PORT + 1, '127.0.0.1', ok));

// ---- the line: every connection of the browser waits in the same two queues ----
let link = null; const free = { down: 0, up: 0 }; let came = 0;
function pipe(from, to, way) {
  const wait = []; let inFlight = 0, timer = null, ended = false;   // (one queue and one timer: two timers that are due together may come in either order)
  const go = () => {
    timer = null; const now = performance.now();
    while (wait.length && wait[0].due <= now + 0.5) { const w = wait.shift(); inFlight -= w.part.length; if (!to.destroyed) to.write(w.part); }
    if (inFlight < 49152 && from.isPaused()) from.resume();
    if (wait.length) timer = setTimeout(go, Math.max(0, wait[0].due - now)); else if (ended) to.end();
  };
  from.on('data', (chunk) => {
    if (way === 'down') came += chunk.length;
    const L = link; if (!L && !wait.length) { if (!to.write(chunk)) { from.pause(); to.once('drain', () => from.resume()); } return; }
    for (let i = 0; i < chunk.length; i += 4380) {
      const part = chunk.subarray(i, i + 4380), now = performance.now();
      if (L) free[way] = Math.max(free[way], now) + part.length * 8 / L[way];
      inFlight += part.length; wait.push({ part, due: L ? free[way] + L.rtt / 2 : now });
    }
    if (inFlight >= 65536) from.pause();
    if (!timer) timer = setTimeout(go, Math.max(0, wait[0].due - performance.now()));
  });
  from.on('end', () => { ended = true; if (!wait.length) to.end(); });
  from.on('error', () => to.destroy()); from.on('close', () => setTimeout(() => to.destroy(), 1000));
}
const proxy = net.createServer({ noDelay: true }, (a) => {
  a.on('error', () => {});
  const open = () => { const b = net.connect({ port: PORT + 1, host: '127.0.0.1', noDelay: true, highWaterMark: 16384 }); pipe(a, b, 'up'); pipe(b, a, 'down'); };
  if (link) { a.pause(); setTimeout(() => { open(); a.resume(); }, link.rtt); } else open();   // (the handshake of the connection itself)
});
await new Promise((ok) => proxy.listen(PORT, '127.0.0.1', ok));
const ORIGIN = 'https://localhost:' + PORT;

// ---- what runs in the page before anything of it ----
const PROBE = `(function () {
  if (window.top !== window.self || location.protocol !== 'https:') return;
  var T = window.__t = { marks: {}, loads: [], wasm: [], tasks: [], frames: [], ticks: [], turns: [], steps: [], play: false, want: '' };
  var now = function () { return performance.now(); }, mark = function (n) { if (!(n in T.marks)) T.marks[n] = now(); };
  T.want = new URLSearchParams(location.search).get('cart') || 'launcher';
  try { new PerformanceObserver(function (l) { l.getEntries().forEach(function (e) { T.tasks.push({ at: e.startTime, ms: e.duration, what: (e.scripts || []).map(function (s) { return [s.invokerType, String(s.invoker).slice(-60), s.sourceURL.replace(/^.*\\//, '').replace(/\\?.*$/, ''), s.sourceFunctionName, Math.round(s.duration)]; }) }); }); }).observe({ type: 'long-animation-frame', buffered: true }); } catch (e) { T.noLoaf = true; }
  ['compile', 'instantiate', 'compileStreaming', 'instantiateStreaming'].forEach(function (k) { var o = WebAssembly[k]; if (!o) return;
    WebAssembly[k] = function (a) { var e = { k: k, at: now(), bytes: a && a.byteLength || 0 }; T.wasm.push(e); var p = o.apply(WebAssembly, arguments); p.then(function () { e.end = now(); }, function () { e.end = now(); e.bad = true; }); return p; }; });
  var timed = function (M, n, into) { var o = M[n]; if (typeof o !== 'function') return; M[n] = function () { var a = now(), r = o.apply(M, arguments), b = now(); into(a, b, arguments); return r; }; };
  var f; Object.defineProperty(window, 'createEmberConsole', { configurable: true, get: function () { return f; }, set: function (v) { mark('program read');
    f = function () { mark('program starts'); return v.apply(this, arguments).then(function (M) { mark('program ready');
      var n = 0;
      timed(M, '_ec_load', function (a, b, x) { T.loads.push({ at: a, ms: b - a, bytes: x[0] }); n = 0; });
      ['_ec_tick', '_ec_tick_ex'].forEach(function (k) { timed(M, k, function (a, b) { n++; if (!T.tick60) { if (n === 1) T.tick1 = b; if (n === 60) T.tick60 = b; } if (T.play) T.ticks.push(b - a); }); });
      timed(M, '_ec_wasm_step', function (a, b) { if (b - a > 1) T.steps.push({ at: a, ms: b - a }); });
      return M; }); }; Object.assign(f, v); } });
  var raf = window.requestAnimationFrame.bind(window), lastFrame = 0;
  window.requestAnimationFrame = function (cb) { return raf(function (t) { var a = now(); try { cb(t); } finally { if (T.play) T.turns.push(now() - a); } }); };
  var was = false, tick = function (t) {
    if (T.play) { if (lastFrame) T.frames.push(t - lastFrame); lastFrame = t; }
    if (!T.first) {
      var A = window.EP && window.EP.App, s = A && A.M && A.state;
      if (was) { T.first = now(); performance.mark('first picture'); } else if (s && s.loaded && s.cartId === T.want && document.getElementById('ovLoading').hidden) was = true;
    }
    raf(tick);
  };
  raf(tick);
  document.addEventListener('DOMContentLoaded', function () { mark('page read'); }); window.addEventListener('load', function () { mark('page loaded'); });
})();`;

const q = (a, p) => { if (!a.length) return 0; const s = [...a].sort((x, y) => x - y); return s[Math.min(s.length - 1, Math.floor(s.length * p))]; };
const r1 = (x) => Math.round(x * 10) / 10;
let dbg = DBG; const WAIT = +(process.env.WAIT || 180000);
// what was asked for, in KB as sent: the program, the game, the page's scripts ...
function groups_of(a) {
  const out = {};
  for (const x of a) { const k = x.by === 'worker' ? 'worker' : /^ember_console/.test(x.rel) ? 'program' : /^carts\//.test(x.rel) ? 'games' : /\.js$/.test(x.rel) ? 'scripts' : /\.css$/.test(x.rel) ? 'styles' : /\.woff2$/.test(x.rel) ? 'fonts' : 'other'; out[k] = (out[k] || 0) + x.bytes; }
  for (const k in out) out[k] = Math.round(out[k] / 1024);
  return out;
}
async function visit(g, cart, label, rate) {
  const from = asked.length, c0 = came, t0 = Date.now();
  const events0 = g.events.length;
  if (TRACE) await g.send('Tracing.start', { transferMode: 'ReportEvents', traceConfig: { includedCategories: ['devtools.timeline', 'v8', 'disabled-by-default-v8.compile', 'v8.wasm', 'blink.user_timing'] } });
  if (PROF) { await g.send('Profiler.enable'); await g.send('Profiler.setSamplingInterval', { interval: 500 }); await g.send('Profiler.start'); }
  const q2 = [cart === 'launcher' ? '' : 'cart=' + cart, QUERY].filter(Boolean).join('&');
  await g.send('Page.navigate', { url: ORIGIN + '/' + (q2 ? '?' + q2 : '') });
  let first = 0;
  for (let t = 0; t < WAIT && !first; t += 100) { await sleep(100); try { first = await g.ev('window.__t && window.__t.first || 0'); } catch (e) { /* between two pages */ } }
  if (!first) { console.error(cart + ' never came: ' + await g.ev('location.href + " " + document.readyState + " " + JSON.stringify(window.__t && window.__t.marks) + " " + (document.body ? document.body.innerText.slice(0, 300) : "")') + '\n' + g.logs().slice(-8).join('\n')); }
  const rec = { first, atFirst: came - c0, c0, asked: groups_of(asked.slice(from)) };
  let trace = null;
  if (TRACE) {
    await g.send('Tracing.end');
    for (let t = 0; t < 60000 && !g.events.slice(events0).some((e) => e.method === 'Tracing.tracingComplete'); t += 100) await sleep(100);
    trace = g.events.slice(events0).filter((e) => e.method === 'Tracing.dataCollected').flatMap((e) => e.params.value);
    fs.writeFileSync(path.join(OUT, 'trace_' + cart + '_' + label + '_' + rate + '.json'), JSON.stringify(trace));
  }
  for (let t = 0; t < WAIT && first && !(await g.ev('window.__t.tick60 || 0')); t += 100) await sleep(100);
  if (PLAY && first) {
    await g.ev('window.__t.play = true, 0');
    const end = Date.now() + PLAY * 1000, keys = ['a', 'start', 'right', 'a', 'up', 'a', 'right', 'down', 'b', 'left'];
    for (let i = 0; Date.now() < end; i++) { await g.key(keys[i % keys.length], 250); await sleep(250); }
    await g.ev('window.__t.play = false, 0');
  }
  if (STAY && first) { await sleep(STAY); rec.stayed = came - c0; }
  if (PROF) { const p = await g.send('Profiler.stop'); fs.writeFileSync(path.join(OUT, 'prof_' + cart + '_' + label + '_' + rate + '.json'), JSON.stringify({ first, profile: p.result.profile })); }
  rec.t = JSON.parse(await g.ev("(function () { var T = window.__t; T.res = performance.getEntriesByType('resource').map(function (e) { return { n: e.name.replace(/^.*?\\/\\/[^/]*\\//, '').replace(/\\?.*$/, ''), a: Math.round(e.startTime), b: Math.round(e.responseEnd), size: e.transferSize }; }); var p = performance.getEntriesByType('paint'); T.fcp = p.length ? p[p.length - 1].startTime : 0; return JSON.stringify(T); })()"));
  rec.image = await g.ev("(function () { var M = window.EP && EP.App && EP.App.M; return M && M._ec_image_used ? M._ec_image_used() : 0; })()");   // the game came from its kept form
  if (trace) rec.trace = summary(trace);
  return rec;
}
// the main thread's own time (without what it called) until the first picture, by kind and file
function summary(ev) {
  const mark = ev.find((e) => e.name === 'first picture'), nav = ev.filter((e) => e.name === 'navigationStart' && e.args && e.args.data && /localhost/.test(e.args.data.documentLoaderURL || '')).pop() || ev.find((e) => e.name === 'navigationStart');
  if (!mark) return [];
  const mine = ev.filter((e) => e.ph === 'X' && e.pid === mark.pid && e.tid === mark.tid && e.ts < mark.ts && (!nav || e.ts + (e.dur || 0) >= nav.ts)).sort((a, b) => a.ts - b.ts || (b.dur || 0) - (a.dur || 0));
  const sum = new Map(), stack = [];
  const close = (e) => { const d = e.args && (e.args.data || e.args) || {}, f = String(d.url || d.fileName || '').replace(/^.*\//, '').replace(/\?.*$/, ''); const k = e.name + (f ? ' ' + f : '') + (d.functionName ? ' ' + d.functionName : ''); sum.set(k, (sum.get(k) || 0) + ((e.dur || 0) - (e.inner || 0)) / 1000); };
  for (const e of mine) { while (stack.length && stack[stack.length - 1].ts + (stack[stack.length - 1].dur || 0) <= e.ts) close(stack.pop()); if (stack.length) stack[stack.length - 1].inner = (stack[stack.length - 1].inner || 0) + (e.dur || 0); stack.push(e); }
  while (stack.length) close(stack.pop());
  return [...sum].sort((a, b) => b[1] - a[1]).slice(0, 45).map(([k, v]) => [k, r1(v)]);
}

const all = [];
for (const linkName of LINK_NAMES) for (const rate of CPUS) for (const cart of CARTS) for (let run = 0; run < RUNS; run++) {
  link = null; free.down = free.up = 0;
  const g = await launch(path.join(OUT, '.profile'), dbg++, [trust, '--enable-features=LongAnimationFrameTiming']);
  try {
    if (PHONE) { await g.send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 3, mobile: true }); await g.send('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 5 }); }
    await g.send('Page.addScriptToEvaluateOnNewDocument', { source: PROBE });
    await g.send('Emulation.setCPUThrottlingRate', { rate });
    link = LINKS[linkName];
    site = site1;
    let had = true;
    for (const label of ['first', 'second', 'updated']) {
      if (label !== 'first' && !VISITS.includes('second') && !VISITS.includes('updated')) break;
      if (label === 'updated') { if (!VISITS.includes('updated')) break; site = site2; await g.send('Page.navigate', { url: 'about:blank' }); await sleep(500); link = LINKS[linkName]; free.down = free.up = 0; }
      if (label === 'second' && !VISITS.includes('second')) continue;
      const rec = await visit(g, cart, label, rate);
      if (VISITS.includes(label)) {
        const c = { link: linkName, cpu: rate, cart, visit: label, run, worker: had, load1: r1(os.loadavg()[0]), ...rec };
        if (label === 'first' && VISITS.length > 1) { link = null; }   // the worker takes the rest at once: how long it needs is not the question
        all.push(c); console.error([linkName, rate + 'x', cart, label, 'run ' + run, Math.round(rec.first) + ' ms', JSON.stringify(rec.asked)].join(' '));
      }
      if (label === 'first' && (VISITS.includes('second') || VISITS.includes('updated'))) {
        // who comes back has played for a while (what the page keeps of a game for the next visit is made after its first ten seconds)
        await g.send('Emulation.setCPUThrottlingRate', { rate: 1 }); await g.ev('EP.App.step(0, 620)');
        if (await g.ev("typeof EP.App.M._ec_image_step === 'function'")) for (let t = 0; t < 60000 && !(await g.ev("caches.match(new URL('made/" + cart + "', location.origin + location.pathname).href).then(function (r) { return !!r; })")); t += 200) await sleep(200);
        await g.send('Emulation.setCPUThrottlingRate', { rate });
        let worker = false;   // (its registration goes away again when it cannot be installed: ten seconds without one, and there will be none)
        for (let t = 0, none = 0; t < 120000 && none < 10000 && !worker; t += 200) { const r = await g.ev("navigator.serviceWorker.getRegistration().then(function (r) { return !r ? 0 : r.active && !r.installing ? 2 : 1; })"); worker = r === 2; none = r ? 0 : none + 200; if (!worker) await sleep(200); }
        had = worker;
        await sleep(1500);
        if (VISITS.includes('first')) all[all.length - 1].total = came - rec.c0;
        await g.send('Page.navigate', { url: 'about:blank' }); await sleep(500);
        link = LINKS[linkName]; free.down = free.up = 0;
      }
    }
  } finally { g.close(); await sleep(300); }
}
srv.close(); proxy.close();
if (process.env.JSON) fs.writeFileSync(process.env.JSON, JSON.stringify(all));

// ---- the table ----
const kb = (b) => Math.round(b / 1024);
const groups = new Map();
for (const c of all) { const k = [c.link, c.cpu, c.cart, c.visit].join(' '); if (!groups.has(k)) groups.set(k, []); groups.get(k).push(c); }
for (const [k, g] of groups) {
  g.sort((a, b) => (a.first || 1e9) - (b.first || 1e9)); const c = g[g.length >> 1], t = c.t, m = t.marks, p = t.wasm.find((w) => w.end) || { at: 0, end: 0 }, ld = t.loads.filter((l) => l.at < (c.first || 1e9)).pop() || { ms: 0 };
  const res = (n) => t.res.find((e) => e.n === n), mod = t.res.filter((e) => /^ember_console/.test(e.n)), cartRes = res('carts/' + c.cart + '.ember');
  console.log(k.padEnd(30) + ' first picture ' + String(Math.round(c.first)).padStart(6) + ' ms (' + g.map((x) => Math.round(x.first)).join(', ') + ')  first tick ' + Math.round(t.tick1 || 0) + '  tick 60 ' + Math.round(t.tick60 || 0) + '  line ' + kb(c.atFirst) + ' KB' + (c.total ? ' of ' + kb(c.total) : '') + (c.stayed ? ', until ' + STAY / 1000 + ' s later ' + kb(c.stayed) + ' KB' : '') + (c.worker ? '' : ' NO WORKER') +
    ' | page shown ' + Math.round(t.fcp) + ', scripts run ' + Math.round(m['page read'] || 0) + ', program fetched ' + mod.map((e) => e.a + '-' + e.b).join(' ') + ', compiled ' + Math.round(p.at) + '-' + Math.round(p.end) + ', ready ' + Math.round(m['program ready'] || 0) +
    (cartRes ? ', game fetched ' + cartRes.a + '-' + cartRes.b : '') + (c.image ? ', game from its kept form in ' : ', game compiled in ') + Math.round(ld.ms) + ' | KB ' + Object.entries(c.asked).map(([n, v]) => n + ' ' + v).join(', '));
  if (PLAY) {
    const inPlay = t.tasks.filter((x) => x.at > c.first), over = inPlay.filter((x) => x.ms > 50);
    console.log('   play: tick p50 ' + q(t.ticks, 0.5).toFixed(2) + ' p99 ' + q(t.ticks, 0.99).toFixed(2) + ' ms; page turn p50 ' + q(t.turns, 0.5).toFixed(1) + ' p99 ' + q(t.turns, 0.99).toFixed(1) + '; picture to picture p50 ' + q(t.frames, 0.5).toFixed(1) + ' p99 ' + q(t.frames, 0.99).toFixed(1) + ' max ' + q(t.frames, 1).toFixed(0) +
      '; ' + over.length + ' tasks over 50 ms, ' + Math.round(over.reduce((s, x) => s + x.ms, 0)) + ' ms; compiling the game: ' + t.steps.map((s) => Math.round(s.ms)).join(' '));
    for (const x of over.sort((a, b) => b.ms - a.ms).slice(0, 6)) console.log('      at +' + Math.round(x.at - c.first) + ' ms: ' + Math.round(x.ms) + ' ms ' + JSON.stringify(x.what).slice(0, 300));
  }
  if (c.trace) for (const [n, v] of c.trace.slice(0, 32)) console.log('      ' + String(v).padStart(8) + ' ms  ' + n);
}
process.exit(0);
