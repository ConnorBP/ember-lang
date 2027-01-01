#!/usr/bin/env node
'use strict';
// worklet_render.cjs - renders a filter_ref run through an Ember wasm module inside an AudioWorklet, in headless Chromium
// (OfflineAudioContext), and compares the f32 output with the native reference (bit for bit, or within --max-abs).
//
//   node worklet_render.cjs MODULE.wasm PREFIX [--chrome /usr/bin/chromium] [--port 9633] [--out DIR] [--max-abs N]
//
// PREFIX is a filter_ref prefix recorded with --block 128 (Chromium renders 128-frame quanta). Exit 0 when every sample is
// identical (or within --max-abs), 1 on a difference or a failed render. The page is worklet_test.html and the processor ember_worklet.js, served
// from this directory; a fresh browser profile is made under the output directory and left in place.
const fs = require('fs');
const http = require('http');
const path = require('path');
const { spawn } = require('child_process');
const tidy = require('../../../tools/test_tmp/tidy.cjs');

const argv = process.argv.slice(2);
const wasmPath = argv[0], prefix = argv[1];
function opt(name, dflt) { const i = argv.indexOf(name); return i >= 0 ? argv[i + 1] : dflt; }
if (!wasmPath || !prefix) { console.error('usage: worklet_render.cjs MODULE.wasm PREFIX [--chrome P] [--port N] [--out DIR]'); process.exit(2); }
const chrome = opt('--chrome', '/usr/bin/chromium');
const port = +opt('--port', '9633');
const outDir = opt('--out', tidy.mk('worklet-'));
fs.mkdirSync(outDir, { recursive: true });

const meta = JSON.parse(fs.readFileSync(prefix + '.json', 'utf8'));
if (meta.block !== 128) { console.error('the native reference must be recorded with --block 128'); process.exit(2); }
const files = {
  '/job.json': [JSON.stringify({ frames: meta.frames, rate: meta.rate, paramCount: meta.params }), 'application/json'],
  '/mod.wasm': [fs.readFileSync(wasmPath), 'application/wasm'],
  '/in.f32': [fs.readFileSync(prefix + '.in'), 'application/octet-stream'],
  '/params.f32': [fs.readFileSync(prefix + '.params'), 'application/octet-stream'],
  '/ember_worklet.js': [fs.readFileSync(path.join(__dirname, 'ember_worklet.js')), 'text/javascript'],
  '/worklet_test.html': [fs.readFileSync(path.join(__dirname, 'worklet_test.html')), 'text/html'],
};
let result = null, trap = '', ms = 0, failed = 0, finished = false, proc = null, timer = null;
const srv = http.createServer((q, r) => {
  const u = new URL(q.url, 'http://x');
  if (q.method === 'POST') {
    const chunks = [];
    q.on('data', (c) => chunks.push(c));
    q.on('end', () => {
      const body = Buffer.concat(chunks);
      if (u.pathname === '/result') { result = body; trap = u.searchParams.get('trap') || ''; ms = +u.searchParams.get('ms'); }
      else if (u.pathname === '/log') { failed++; console.log('  page: ' + body.toString('utf8')); }
      else if (u.pathname === '/done') { finished = true; if (body.toString('utf8') !== 'ok') failed++; setTimeout(stop, 50); }
      r.writeHead(200); r.end('ok');
    });
    return;
  }
  const f = files[u.pathname];
  if (!f) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': f[1], 'cache-control': 'no-store' });
  r.end(f[0]);
});
function stop() {
  if (timer) clearTimeout(timer);
  if (proc) { try { proc.kill('SIGTERM'); } catch (e) { /* gone */ } }
  srv.close();
  setTimeout(finish, 200);
}
function finish() {
  if (!finished || failed || !result) { console.log('worklet render FAILED'); process.exit(1); }
  const ref = fs.readFileSync(prefix + '.out');
  const a = new Uint32Array(result.buffer, result.byteOffset, result.length >> 2), b = new Uint32Array(ref.buffer, ref.byteOffset, ref.length >> 2);
  const fa = new Float32Array(result.buffer, result.byteOffset, result.length >> 2), fb = new Float32Array(ref.buffer, ref.byteOffset, ref.length >> 2);
  // The worklet's three libm functions are Math.tan/exp/log, the reference's are glibc's: they differ in the last bit of a double on
  // some arguments (docs/planning/plan_WASM_BACKEND.md 10.1), which moves a few f32 output samples by a few steps at small amplitudes. --max-abs N accepts
  // a difference of up to N in absolute value (default 0: bit for bit); the bit-exact comparison of the module itself is filter_wasm.cjs (replayed libm).
  const key = (u) => (u & 0x80000000) ? -(u & 0x7fffffff) : (u & 0x7fffffff);
  let diff = 0, maxAbs = 0, maxUlp = 0;
  for (let i = 0; i < b.length; ++i) if (a[i] !== b[i]) {
    ++diff; maxAbs = Math.max(maxAbs, Math.abs(fa[i] - fb[i]));
    const d = Math.abs(key(a[i]) - key(b[i]));
    maxUlp = Number.isNaN(fa[i]) || Number.isNaN(fb[i]) ? Infinity : Math.max(maxUlp, d);
  }
  const allowed = +opt('--max-abs', 0);
  console.log(`worklet: ${a.length} samples rendered (${ms} ms), reference ${b.length}, ${diff} differ, max |diff| ${maxAbs}, max ${maxUlp} f32 step(s)` + (trap ? ', TRAP ' + trap : ''));
  fs.writeFileSync(path.join(outDir, path.basename(prefix) + '.worklet.f32'), result);
  process.exit(maxAbs <= allowed && !Number.isNaN(maxAbs) && maxUlp !== Infinity && a.length === b.length && !trap ? 0 : 1);
}
srv.listen(port, '127.0.0.1', () => {
  const profile = fs.mkdtempSync(path.join(outDir, 'chrome-profile-'));
  const url = `http://127.0.0.1:${port}/worklet_test.html`;
  proc = spawn(chrome, ['--headless=new', '--no-first-run', '--no-default-browser-check', '--disable-gpu', '--mute-audio',
    '--autoplay-policy=no-user-gesture-required', '--user-data-dir=' + profile, '--remote-debugging-port=0', url], { stdio: ['ignore', 'ignore', 'pipe'] });
  proc.on('exit', (code) => { if (!finished) { console.log('  chromium exited early (' + code + ')'); failed++; stop(); } });
  timer = setTimeout(() => { console.log('  timed out'); failed++; stop(); }, 300000);
});
