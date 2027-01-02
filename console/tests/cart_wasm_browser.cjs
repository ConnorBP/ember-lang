'use strict';
// cart_wasm_browser.cjs <repo root> [chromium|firefox ...]
// The page itself in a real browser (docs/planning/plan_WASM_BACKEND.md 12.10, J1d): web/console is served, a bundled cart is opened with
// ?cart=<name>, and after a few seconds the meter and the log are read. Each browser must show the cart on WebAssembly with the log line
// "backend: compiled to WebAssembly"; with ?backend=interp it must show the interpreter and no such line; with the Interpreter box
// checked (a stored preference) the same. Skips (exit 77) when no browser is installed. Takes about 20 s a browser.
const http = require('http');
const fs = require('fs');
const os = require('os');
const path = require('path');
const { spawn, spawnSync } = require('child_process');
const tidy = require('../../tools/test_tmp/tidy.cjs');

const root = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const site = path.join(root, 'web/console');
const wanted = process.argv.slice(3).length ? process.argv.slice(3) : ['chromium', 'firefox'];
const types = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.png': 'image/png', '.svg': 'image/svg+xml' };
const failures = [];
const check = (ok, what) => { if (!ok) { failures.push(what); console.log('  FAIL ' + what); } return ok; };
const have = (b) => spawnSync('sh', ['-c', 'command -v ' + b], { encoding: 'utf8' }).status === 0;

const reporter = (waitMs) => `<script>
setTimeout(function () {
  var out = {};
  try {
    out.perf = document.getElementById('perf').textContent;
    out.chip = document.getElementById('statusChip').textContent;
    out.log = Array.prototype.map.call(document.querySelectorAll('#logList li, #logList > *'), function (e) { return e.textContent; }).filter(function (t) { return /backend:/.test(t); });
    out.preview = !document.getElementById('previewBar').hidden;
    out.interpBox = document.getElementById('chkInterp').checked;
  } catch (e) { out.err = String(e); }
  fetch('/report', { method: 'POST', body: JSON.stringify(out) }).then(function () { fetch('/done', { method: 'POST', body: '' }); });
}, ${waitMs});
</script>`;

function runOnce(browser, query, waitMs, prefs) {
  return new Promise((resolve) => {
    const prof = tidy.mk('cwb-');
    let proc, report = null, done = false;
    const finish = (r) => { if (done) return; done = true; try { proc.kill('SIGKILL'); } catch (e) { /* gone */ } srv.close(); resolve(r); };
    const srv = http.createServer((q, r) => {
      const u = q.url.split('?')[0];
      if (q.method === 'POST') { let b = ''; q.on('data', (c) => { b += c; }); q.on('end', () => { r.end('ok'); if (u === '/report') report = JSON.parse(b); else finish(report); }); return; }
      const f = path.join(site, u === '/' ? 'index.html' : u);
      if (!f.startsWith(site) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
      let body = fs.readFileSync(f);
      if (u === '/') {
        let h = body.toString().replace('</body>', reporter(waitMs) + '</body>');
        if (prefs) h = h.replace('<head>', '<head><script>try { localStorage.setItem("ember-pocket:v1:prefs", ' + JSON.stringify(JSON.stringify(prefs)) + '); } catch (e) {}</script>');
        body = Buffer.from(h);
      }
      r.writeHead(200, { 'content-type': types[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
      r.end(body);
    });
    srv.listen(0, '127.0.0.1', () => {
      const url = 'http://127.0.0.1:' + srv.address().port + '/' + query;
      proc = browser === 'firefox' ? spawn('firefox', ['--headless', '--no-remote', '--profile', prof, url], { stdio: 'ignore' })
        : spawn('chromium', ['--headless=new', '--no-sandbox', '--disable-gpu', '--user-data-dir=' + prof, url], { stdio: 'ignore' });
    });
    setTimeout(() => finish(null), waitMs + 60000);
  });
}

(async () => {
  const browsers = wanted.filter(have);
  if (!browsers.length) { console.log('cart_wasm_browser: SKIP (no ' + wanted.join(' or ') + ' installed)'); process.exit(77); }
  const Share = require(path.join(site, 'cart_share.js'));
  const shareHash = (await Share.encode({ title: 'Linked', files: { 'main.ember': fs.readFileSync(path.join(root, 'console/carts/ember_pong.ember'), 'utf8') } }, (u8) => Promise.resolve(new Uint8Array(require('zlib').deflateRawSync(Buffer.from(u8)))))).fragment;
  check(shareHash.indexOf('#share=') === 0, 'the test link was made');
  for (const b of browsers) {
    let r = await runOnce(b, '?cart=steamworks', 9000);
    check(r && /WebAssembly/.test(r.perf) && r.log.some((l) => /compiled to WebAssembly/.test(l)), b + ': the cart runs compiled (meter "' + (r && r.perf) + '", log ' + JSON.stringify(r && r.log) + ')');
    r = await runOnce(b, '?cart=steamworks&backend=interp', 5000);
    check(r && /interpreter/.test(r.perf) && !/WebAssembly/.test(r.perf) && !r.log.some((l) => /compiled to WebAssembly/.test(l)), b + ': ?backend=interp keeps the interpreter (meter "' + (r && r.perf) + '")');
    r = await runOnce(b, '?cart=steamworks', 5000, { interp: true });
    check(r && r.interpBox === true && /interpreter/.test(r.perf) && !/WebAssembly/.test(r.perf), b + ': the stored Interpreter setting keeps the interpreter (meter "' + (r && r.perf) + '")');
    // the pure-JS module never compiles (the glue is built out of it)
    r = await runOnce(b, '?cart=steamworks#js', 12000);
    check(r && /interpreter/.test(r.perf) && !/WebAssembly/.test(r.perf) && !r.log.some((l) => /compiled to WebAssembly/.test(l)) && !r.err, b + ': the #js module stays on the interpreter (meter "' + (r && r.perf) + '")');
    // a shared link opens a preview of foreign code: it must stay on the interpreter (the origin rule)
    r = await runOnce(b, shareHash, 9000);
    check(r && r.preview === true && /interpreter/.test(r.perf) && !/WebAssembly/.test(r.perf) && !r.log.some((l) => /compiled to WebAssembly/.test(l)), b + ': a #share= preview stays on the interpreter (meter "' + (r && r.perf) + '", log ' + JSON.stringify(r && r.log) + ')');
    console.log('ok ' + b);
  }
  if (failures.length) { console.log('cart_wasm_browser: FAIL (' + failures.length + ')'); process.exit(1); }
  console.log('cart_wasm_browser: PASS (' + browsers.join(', ') + ')');
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
