// node tools/perf/web_worker_try.mjs [repo_root]   HS=/usr/bin/chromium OUT=<fresh empty folder> [CARTS=ridge_run,mosskeep] [RUNS=3] [BUSY=0,150] [PORT=9831 DBG=9833]
// W-RUN-3 measured: the page in web/console/ as it is (the console on the page's own thread) against index.html?worker=1 (dev/worker_try.js: console and drawing in a worker).
// For each: the first picture, then eight seconds of play with real key presses: picture to picture (in the thread that draws), and from a press to the end of the picture that
// shows it. BUSY: milliseconds of work put on the page's thread twice a second, as an editor or a page around the console may do. The processor is not slowed: the browser slows
// a page's own thread only, which would flatter the worker. Both pages take the whole program from ember_console.js. The middle one of RUNS.
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { launch, sleep } from '../display/gl/cdp.mjs';
const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..')), OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9831), RUNS = +(process.env.RUNS || 3), CARTS = (process.env.CARTS || 'ridge_run,mosskeep').split(','), BUSY = (process.env.BUSY || '0,150').split(',').map(Number);
let dbg = +(process.env.DBG || 9833);
const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.ember': 'text/plain', '.woff2': 'font/woff2' }, site = path.join(root, 'web', 'console');
const srv = http.createServer((q, r) => { let u = decodeURIComponent(q.url.split('?')[0]); if (u === '/') u = '/index.html'; const f = path.join(site, u); if (!f.startsWith(site + path.sep) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; } r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' }); r.end(fs.readFileSync(f)); }).listen(PORT, '127.0.0.1');
const PROBE = `(function () {
  var T = window.__main = { first: 0, frames: [], lag: [], on: false }, raf = window.requestAnimationFrame.bind(window), before = 0, pressed = 0, was = false;
  document.addEventListener('keydown', function (e) { if (T.on && !pressed) pressed = e.timeStamp; }, true);
  window.requestAnimationFrame = function (cb) { return raf(function (t) { cb(t); if (T.on && /compileStep/.test(cb)) { if (before) T.frames.push(t - before); before = t; if (pressed) { T.lag.push(performance.now() - pressed); pressed = 0; } } }); };
  var look = function () { var A = window.EP && EP.App, s = A && A.M && A.state; if (was) { T.first = performance.now(); return; } if (s && s.loaded && s.cartId === new URLSearchParams(location.search).get('cart')) was = true; raf(look); }; raf(look);
  window.__busy = function (ms) { if (ms) setInterval(function () { var e = performance.now() + ms; while (performance.now() < e); }, 500); };
})();`;
const q = (a, p) => { if (!a || !a.length) return 0; const s = [...a].sort((x, y) => x - y); return s[Math.min(s.length - 1, Math.floor(s.length * p))]; };
const rows = new Map();
for (let run = 0; run < RUNS; run++) for (const cart of CARTS) for (const busy of BUSY) for (const worker of [false, true]) {
  const g = await launch(path.join(OUT, '.profile'), dbg++);
  try {
    await g.send('Page.addScriptToEvaluateOnNewDocument', { source: PROBE });
    await g.send('Page.navigate', { url: 'http://127.0.0.1:' + PORT + '/index.html?cart=' + cart + (worker ? '&worker=1' : '') });
    const T = worker ? 'window.__worker' : 'window.__main'; let first = 0;
    for (let t = 0; t < 60000 && !first; t += 50) { await sleep(50); try { first = await g.ev(T + ' && ' + T + '.first || 0'); if (worker && await g.ev(T + ' && ' + T + '.error || ""')) throw new Error(await g.ev(T + '.error')); } catch (e) { if (/worker|Error:/.test(String(e)) && worker && !/eval/.test(String(e))) throw e; } }
    await sleep(2500); await g.ev('window.__busy(' + busy + '), 0');
    await g.ev(worker ? 'window.__worker.ask(true), 0' : 'window.__main.on = true, 0');
    for (const end = Date.now() + 8000; Date.now() < end;) { await g.key('a', 60); await sleep(137); await g.key('right', 60); await sleep(91); }
    let n;
    if (worker) { await g.ev('window.__worker.ask(false), 0'); for (let t = 0; t < 5000 && !(await g.ev('!!window.__worker.frames')); t += 50) await sleep(50); n = JSON.parse(await g.ev('JSON.stringify(window.__worker.frames)')); } else n = JSON.parse(await g.ev('JSON.stringify(window.__main)'));
    const k = [cart, busy, worker ? 'worker' : 'page'].join(' '); if (!rows.has(k)) rows.set(k, []);
    rows.get(k).push({ first, p50: q(n.frames, 0.5), p99: q(n.frames, 0.99), max: q(n.frames, 1), lag: q(n.lag, 0.5), lag99: q(n.lag, 0.99), n: n.frames.length });
    if (process.env.SHOTS) await g.shot(path.join(OUT, k.replace(/ /g, '_') + '.png'));
  } finally { g.close(); await sleep(300); }
}
srv.close();
console.log('game, busy ms twice a second, where | first picture | picture to picture p50 p99 max | press to picture p50 p99 | pictures');
for (const [k, r] of rows) { const m = (f) => q(r.map((x) => x[f]), 0.5); console.log(k.padEnd(28) + [m('first').toFixed(0), m('p50').toFixed(1), m('p99').toFixed(1), m('max').toFixed(0), m('lag').toFixed(1), m('lag99').toFixed(1), m('n')].map((x) => String(x).padStart(8)).join('')); }
process.exit(0);
