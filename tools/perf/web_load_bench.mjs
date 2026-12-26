// node tools/perf/web_load_bench.mjs [repo_root]   HS=/usr/bin/chromium OUT=<fresh empty folder> [PORT=9811 DBG=9813] [CARTS=launcher,hello] [KBPS=1500] [RTT=60] [SITE=<staged site folder>]
// The page's first visit in a browser with an empty cache and a slowed line (default 1500 kbit/s down, 60 ms round trip, files sent gzip-compressed
// like the live site): for each cart the time from the start of the navigation until the console runs it (EP.App.state.loaded with that cart), the
// bytes that came over the line until then, and the bytes after one more second of quiet (the page's background fetches). A second visit with the
// cache kept is not measured here. Serves SITE (a staged site) or else the repository's web/console under /. Never the user's browser.
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import zlib from 'node:zlib';
import { launch, sleep } from '../display/gl/cdp.mjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT to a fresh folder');
const PORT = +(process.env.PORT || 9811), DBG = +(process.env.DBG || 9813);
const KBPS = +(process.env.KBPS || 1500), RTT = +(process.env.RTT || 60);
const CARTS = (process.env.CARTS || 'launcher,hello').split(',');
const site = process.env.SITE ? path.resolve(process.env.SITE) : path.join(root, 'web', 'console');
const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.ember': 'text/plain', '.woff2': 'font/woff2', '.png': 'image/png', '.svg': 'image/svg+xml', '.webmanifest': 'application/manifest+json' };
const srv = http.createServer((q, r) => {
  let u = decodeURIComponent(new URL(q.url, 'http://x').pathname); if (u.endsWith('/')) u += 'index.html';
  const f = path.join(site, u);
  if (!f.startsWith(site + path.sep) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  const body = fs.readFileSync(f), h = { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' };
  if (/gzip/.test(q.headers['accept-encoding'] || '') && /\.(js|html|css|json|ember)$/.test(f)) { h['content-encoding'] = 'gzip'; r.writeHead(200, h); r.end(zlib.gzipSync(body, { level: 6 })); } else { r.writeHead(200, h); r.end(body); }
}).listen(PORT, '127.0.0.1');
const g = await launch(path.join(OUT, '.profile'), DBG);
const rows = [];
try {
  for (const cart of CARTS) {
    await g.send('Network.enable'); await g.send('Network.setCacheDisabled', { cacheDisabled: true });
    await g.send('Network.emulateNetworkConditions', { offline: false, latency: RTT, downloadThroughput: KBPS * 1000 / 8, uploadThroughput: KBPS * 1000 / 8 });
    await g.send('Network.setBypassServiceWorker', { bypass: true });
    await g.send('Storage.clearDataForOrigin', { origin: 'http://127.0.0.1:' + PORT, storageTypes: 'all' });
    await g.send('Page.navigate', { url: 'about:blank' }); await sleep(300);
    g.events.length = 0;
    const t0 = Date.now();
    await g.send('Page.navigate', { url: 'http://127.0.0.1:' + PORT + '/index.html' + (cart === 'launcher' ? '' : '?cart=' + cart) });
    let ms = -1;
    for (let i = 0; i < 6000; i++) {
      let ok = false; try { ok = await g.ev("!!(window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === '" + cart + "')"); } catch (e) { /* page not ready */ }
      if (ok) { ms = Date.now() - t0; break; }
      await sleep(25);
    }
    const bytesNow = () => g.events.filter((e) => e.method === 'Network.loadingFinished').reduce((s, e) => s + (e.params.encodedDataLength || 0), 0);
    const at = bytesNow(); await sleep(4000);
    rows.push({ cart, ms, kb_until_running: Math.round(at / 1024), kb_after_4s: Math.round(bytesNow() / 1024), files: g.events.filter((e) => e.method === 'Network.loadingFinished').length });
  }
} finally { g.close(); srv.close(); }
console.log(JSON.stringify({ kbps: KBPS, rtt: RTT, rows }, null, 1));
