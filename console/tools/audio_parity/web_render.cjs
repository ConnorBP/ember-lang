#!/usr/bin/env node
'use strict';
// web_render.cjs: renders audio record streams through the unmodified web/console/audio.js in headless Chromium
// (OfflineAudioContext), the reference side of docs/planning/plan_NATIVE_AUDIO_PARITY.md.
//
//   node web_render.cjs --job job.json --out DIR [--repo R] [--chrome /usr/bin/chromium] [--port 9611]
//
// job.json: { "renders": [ { "name": "storm_web44", "stream": "/abs/path/stream.json", "rate": 44100,
//              "fromTick": 600, "toTick": 1200, "evenTicks": false, "musicFirst": false, "bypassComp": false,
//              "volume": 0.7, "seed": 1161973074, "pad": 0.1, "tail": 2.0 },
//            (clockStep: 0.0107 plays each tick at the next step of a live page's clock, which moves by the browser's audio buffer: with evenTicks
//             false that is how the page's notes stand; stream.mixes, from console_run --audio-mix, sets the reverb, the glue and the ducking)
//            (every field but name, stream and rate is optional; seed defaults to 0x45424d52 = 1161973074, the seed
//             the native port's noise buffer uses)
//            { "name": "comp44", "type": "comp", "rate": 44100 } ] }
// Writes DIR/<name>.wav (32-bit float, 2 channels: 0 = output after the compressor, 1 = audio.js's master gain
// before the compressor) and DIR/<name>.json (start log, steals, compressor reduction per tick).
// A small HTTP server on 127.0.0.1 serves the repo read-only (the page and audio.js) and the stream files named in
// the job, and takes the POSTed results. Chromium runs headless with a fresh profile directory made under DIR
// (left in place; nothing is ever deleted). Exits 1 if a render failed or the page did not finish in time.
const fs = require('fs');
const http = require('http');
const path = require('path');
const { spawn } = require('child_process');

const argv = process.argv.slice(2);
function opt(name, dflt) { const i = argv.indexOf(name); return i >= 0 ? argv[i + 1] : dflt; }
const repo = path.resolve(opt('--repo', path.join(__dirname, '..', '..', '..')));
const jobFile = opt('--job', null);
const outDir = opt('--out', null);
const chrome = opt('--chrome', '/usr/bin/chromium');
const port = +opt('--port', '9611');
const timeoutMs = +opt('--timeout', '900000');
if (!jobFile || !outDir) { console.error('usage: web_render.cjs --job job.json --out DIR [--chrome PATH] [--port N]'); process.exit(2); }
fs.mkdirSync(outDir, { recursive: true });

const job = JSON.parse(fs.readFileSync(jobFile, 'utf8'));
const streams = new Map();   // served as /stream/<i>.json
job.renders.forEach((r, i) => {
  if (r.stream) { const id = '/stream/' + i + '.json'; streams.set(id, path.resolve(r.stream)); r.stream = id; }
});
const jobJson = JSON.stringify(job);

const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.json': 'application/json' };
let failed = 0, finished = false;
const srv = http.createServer((q, r) => {
  const url = q.url.split('?')[0];
  if (q.method === 'POST') {
    const chunks = [];
    q.on('data', (c) => chunks.push(c));
    q.on('end', () => {
      const body = Buffer.concat(chunks);
      if (url === '/result') {
        const name = path.basename(new URL(q.url, 'http://x').searchParams.get('name') || '');
        if (!name || name.startsWith('.')) { r.writeHead(400); r.end(); return; }
        fs.writeFileSync(path.join(outDir, name), body);
        console.log('  wrote ' + path.join(outDir, name) + ' (' + body.length + ' bytes)');
      } else if (url === '/log') {
        failed++;
        console.log('  page: ' + body.toString('utf8'));
      } else if (url === '/done') {
        finished = true;
        if (body.toString('utf8') !== 'ok') failed++;
        setTimeout(stop, 50);
      }
      r.writeHead(200); r.end('ok');
    });
    return;
  }
  if (url === '/job.json') { r.writeHead(200, { 'content-type': 'application/json' }); r.end(jobJson); return; }
  if (streams.has(url)) { r.writeHead(200, { 'content-type': 'application/json' }); r.end(fs.readFileSync(streams.get(url))); return; }
  let rel;
  try { rel = decodeURIComponent(url); } catch (e) { r.writeHead(400); r.end(); return; }
  const f = path.join(repo, rel);
  if (!(f.startsWith(repo + path.sep)) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  r.end(fs.readFileSync(f));
});

let proc = null, timer = null;
function stop() {
  if (timer) clearTimeout(timer);
  if (proc) { try { proc.kill('SIGTERM'); } catch (e) { /* gone */ } }
  srv.close();
  setTimeout(() => process.exit(failed || !finished ? 1 : 0), 200);
}

srv.listen(port, '127.0.0.1', () => {
  const profile = fs.mkdtempSync(path.join(outDir, 'chrome-profile-'));
  const url = 'http://127.0.0.1:' + port + '/console/tools/audio_parity/web_render.html?job=/job.json';
  proc = spawn(chrome, ['--headless=new', '--no-first-run', '--no-default-browser-check', '--disable-gpu', '--mute-audio',
    '--autoplay-policy=no-user-gesture-required', '--user-data-dir=' + profile, '--remote-debugging-port=0', url],
  { stdio: ['ignore', 'ignore', 'pipe'] });
  proc.stderr.on('data', (d) => { const s = d.toString(); if (/Uncaught|ERROR:.*(render|Audio)/i.test(s)) process.stderr.write(s); });
  proc.on('exit', (code) => { if (!finished) { console.log('  chromium exited early (' + code + ')'); failed++; stop(); } });
  timer = setTimeout(() => { console.log('  timed out'); failed++; stop(); }, timeoutMs);
  console.log('web_render: ' + job.renders.length + ' render(s) via ' + chrome);
});
