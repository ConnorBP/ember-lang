#!/usr/bin/env node
'use strict';
// showcase_carts_page.cjs <repo root>
// The page itself in a real headless browser, once for each of the five showcase games: web/console is served, the cart is opened with ?cart=<id>,
// and after a few seconds the page is read. For every game: no page error and no unhandled rejection, the meter shows WebAssembly and the log says
// "compiled to WebAssembly", no "needs a graphics chip" or shader error in the log, WebGL2 is there and the shader library (window.EPS) is loaded,
// and the canvas holds a real picture (more than 4 distinct colours, not one flat fill). Skips (exit 77) when chromium is not installed.
// About 15 s a game. Not part of the gate (it needs a browser); run it by hand or in CI next to cart_wasm_browser.cjs.
const http = require('http');
const fs = require('fs');
const os = require('os');
const path = require('path');
const { spawn, spawnSync } = require('child_process');
const tidy = require('../../tools/test_tmp/tidy.cjs');

const root = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const site = path.join(root, 'web/console');
const IDS = ['wyrm_grid', 'lantern_cross', 'kiln_stack', 'drift_rock', 'prism_break'];
const types = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.png': 'image/png', '.svg': 'image/svg+xml' };
const failures = [];
const check = (ok, what) => { if (!ok) { failures.push(what); console.log('  FAIL ' + what); } return ok; };
if (spawnSync('sh', ['-c', 'command -v chromium'], { encoding: 'utf8' }).status !== 0) { console.log('showcase_carts_page: SKIP (no chromium installed)'); process.exit(77); }

const head = '<script>window.__errs = []; window.addEventListener("error", function (e) { __errs.push(String(e.message)); }); window.addEventListener("unhandledrejection", function (e) { __errs.push("rejection: " + String(e.reason)); });</script>';
const reporter = (waitMs) => `<script>
setTimeout(function () {
  var out = { errs: window.__errs };
  try {
    out.perf = document.getElementById('perf').textContent;
    out.log = Array.prototype.map.call(document.querySelectorAll('#logList li, #logList > *'), function (e) { return e.textContent; });
    var c2 = document.createElement('canvas'); out.webgl2 = !!c2.getContext('webgl2'); out.eps = typeof window.EPS;
    requestAnimationFrame(function () {
      try {
        var s = document.getElementById('screen'), t = document.createElement('canvas'); t.width = s.width; t.height = s.height;
        var x = t.getContext('2d'); x.drawImage(s, 0, 0); var d = x.getImageData(0, 0, t.width, t.height).data, seen = {};
        for (var i = 0; i < d.length; i += 4) seen[d[i] + ',' + d[i + 1] + ',' + d[i + 2]] = 1;
        out.colours = Object.keys(seen).length;
      } catch (e) { out.err = String(e); }
      fetch('/report', { method: 'POST', body: JSON.stringify(out) }).then(function () { fetch('/done', { method: 'POST', body: '' }); });
    });
  } catch (e) { out.err = String(e); fetch('/report', { method: 'POST', body: JSON.stringify(out) }).then(function () { fetch('/done', { method: 'POST', body: '' }); }); }
}, ${waitMs});
</script>`;

function runOnce(query, waitMs) {
  return new Promise((resolve) => {
    const prof = tidy.mk('scp-');
    let proc, report = null, done = false;
    const finish = (r) => { if (done) return; done = true; try { proc.kill('SIGKILL'); } catch (e) { /* gone */ } srv.close(); resolve(r); };
    const srv = http.createServer((q, r) => {
      const u = q.url.split('?')[0];
      if (q.method === 'POST') { let b = ''; q.on('data', (c) => { b += c; }); q.on('end', () => { r.end('ok'); if (u === '/report') report = JSON.parse(b); else finish(report); }); return; }
      const f = path.join(site, u === '/' ? 'index.html' : u);
      if (!f.startsWith(site) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
      let body = fs.readFileSync(f);
      if (u === '/') body = Buffer.from(body.toString().replace('<head>', '<head>' + head).replace('</body>', reporter(waitMs) + '</body>'));
      r.writeHead(200, { 'content-type': types[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
      r.end(body);
    });
    srv.listen(0, '127.0.0.1', () => {
      proc = spawn('chromium', ['--headless=new', '--no-sandbox', '--disable-gpu', '--enable-unsafe-swiftshader', '--use-angle=swiftshader', '--user-data-dir=' + prof, 'http://127.0.0.1:' + srv.address().port + '/' + query], { stdio: 'ignore' });
    });
    setTimeout(() => finish(null), waitMs + 60000);
  });
}

(async () => {
  for (const id of IDS) {
    const r = await runOnce('?cart=' + id, 9000);
    if (!check(r, id + ': the page reported')) continue;
    check(!r.err, id + ': the report had no error (' + r.err + ')');
    check(r.errs.length === 0, id + ': no page error or unhandled rejection (' + JSON.stringify(r.errs) + ')');
    check(/WebAssembly/.test(r.perf) && r.log.some((l) => /compiled to WebAssembly/.test(l)), id + ': runs compiled (meter "' + r.perf + '")');
    check(!r.log.some((l) => /graphics chip|shader.*(error|fail)|trap|budget/i.test(l)), id + ': no shader, trap or budget line in the log (' + JSON.stringify(r.log.slice(-3)) + ')');
    check(r.webgl2 === true && r.eps === 'object', id + ': WebGL2 is available and the shader library is loaded (webgl2 ' + r.webgl2 + ', EPS ' + r.eps + ')');
    check(r.colours > 4, id + ': the canvas holds a picture (' + r.colours + ' colours)');
    console.log('ok ' + id + ' (' + r.perf + ', ' + r.colours + ' colours)');
  }
  if (failures.length) { console.log('showcase_carts_page: FAIL (' + failures.length + ')'); process.exit(1); }
  console.log('showcase_carts_page: PASS');
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
