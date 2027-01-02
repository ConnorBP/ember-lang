// agent_kit_lib.cjs: what the tests of the agent kit share (agent_kit_test.cjs, agent_kit_safety_test.cjs, skill_samples_test.cjs): a real staged
// copy of the site, a small server for it on 127.0.0.1 that can also misbehave, the kit run as a child process, an MCP client, "mutants" (a copy
// of the kit with one guard cut out, for the controls) and sample games. Node and bash and python3 (the staging). ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const os = require('os');
const http = require('http');
const zlib = require('zlib');
const crypto = require('crypto');
const { spawn, execFileSync } = require('child_process');
const tidy = require('../../tools/test_tmp/tidy.cjs');

const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const KIT = path.join(REPO, 'web', 'console', 'agent', 'ember-kit.mjs');
const KIT_TEXT = fs.readFileSync(KIT, 'utf8');
const scratch = tidy.mk('agent_kit_test-');
const count = { fails: 0, checks: 0 };
function check(c, m) { count.checks++; console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) count.fails++; }
/** Prints the end of a test and gives its exit code. */
function finish(name) {
  console.log(name + ': ' + count.checks + ' checks');
  console.log(name + ': ' + (count.fails ? 'FAIL (' + count.fails + ')' : 'PASS'));
  return count.fails ? 1 : 0;
}
const sha = (b) => crypto.createHash('sha256').update(b).digest('hex');
let counter = 0;
const fresh = (name) => { const d = path.join(scratch, name + '-' + (++counter)); fs.mkdirSync(d, { recursive: true }); return d; };
const write = (file, text) => { fs.mkdirSync(path.dirname(file), { recursive: true }); fs.writeFileSync(file, text); };

// ---- the staged site and a server that can misbehave ------------------------------------------------------------------------------------------
const SITE_DIR = path.join(scratch, 'site');
execFileSync('bash', [path.join(REPO, 'tools', 'stage_console_site.sh'), REPO, SITE_DIR], { stdio: ['ignore', 'ignore', 'pipe'] });
const START_PAGE = fs.readFileSync(path.join(SITE_DIR, 'index.html'));
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.mjs': 'text/javascript', '.json': 'application/json', '.md': 'text/markdown', '.txt': 'text/plain', '.png': 'image/png' };

function serve(dir, mode = {}) {
  const log = [];
  const server = http.createServer((req, res) => {
    const u = new URL(req.url, 'http://x');
    const rel = decodeURIComponent(u.pathname).replace(/^\/+/, '');
    log.push(rel);
    if (mode.down) { req.socket.destroy(); return; }
    if (mode.redirect && mode.redirect.includes(rel)) { res.writeHead(302, { location: 'http://login.example/' }); res.end(); return; }
    if (mode.breakFirst && rel === mode.breakFirst.rel && mode.breakFirst.times-- > 0) { res.writeHead(200, { 'content-length': 1000000 }); res.write('half'); setTimeout(() => req.socket.destroy(), 30); return; }
    if (mode.stale && mode.stale[rel] && !u.searchParams.get('v')) { res.writeHead(200, { 'content-type': 'text/javascript' }); res.end(mode.stale[rel]); return; }   // a host's cache that keeps an older file under the plain address
    if (/(^|\/)index\.html$/.test(rel)) { res.writeHead(308, { location: '/' + rel.replace(/index\.html$/, '') + u.search }); res.end(); return; }   // as the live site's host does
    let file = path.join(dir, rel);
    const inside = path.relative(dir, file);
    if (mode.manifest && rel === 'agent/manifest.json') { res.writeHead(200, { 'content-type': 'application/json' }); res.end(typeof mode.manifest === 'function' ? mode.manifest(fs.readFileSync(file)) : mode.manifest); return; }
    if ((mode.hide && mode.hide.includes(rel)) || inside.startsWith('..') || !fs.existsSync(file) || fs.statSync(file).isDirectory()) {
      if (rel === '' || rel.endsWith('/')) file = path.join(dir, rel, 'index.html');
      if (!(rel === '' || rel.endsWith('/')) || !fs.existsSync(file)) { res.writeHead(200, { 'content-type': 'text/html' }); res.end(START_PAGE); return; }   // the live site: the start page, status 200
    }
    let body = fs.readFileSync(file);
    if (mode.corrupt && mode.corrupt.includes(rel)) { body = Buffer.from(body); body[Math.min(10, body.length - 1)] ^= 0x55; }
    res.writeHead(200, { 'content-type': TYPES[path.extname(file)] || 'application/octet-stream' });
    if (mode.slow && mode.slow.rel === rel) {   // a slow line: `parts` pieces, `wait` ms between them
      const n = Math.ceil(body.length / mode.slow.parts);
      let at = 0;
      const next = () => { if (at >= body.length) { res.end(); return; } res.write(body.subarray(at, at += n)); setTimeout(next, mode.slow.wait); };
      next();
      return;
    }
    res.end(body);
  });
  return new Promise((resolve) => server.listen(0, '127.0.0.1', () => resolve({ server, log, url: 'http://127.0.0.1:' + server.address().port + '/', close: () => new Promise((r) => server.close(r)) })));
}

// ---- running the kit like a person's agent ----------------------------------------------------------------------------------------------------
function run(kit, args, o = {}) {
  return new Promise((resolve) => {
    const env = { ...process.env, EMBER_KIT_CACHE: o.cache || path.join(scratch, 'cache-default'), EMBER_SITE: o.site || '' };
    delete env.EMBER_KIT_OFFLINE; delete env.CLAUDE_PROJECT_DIR; delete env.EMBER_KIT_ENGINE;
    Object.assign(env, o.env || {});
    if (!env.EMBER_SITE) delete env.EMBER_SITE;
    const p = spawn(process.execPath, [kit, ...args], { cwd: o.cwd || scratch, env, stdio: ['pipe', 'pipe', 'pipe'] });
    let out = '', err = '';
    p.stdout.on('data', (d) => { out += d; });
    p.stderr.on('data', (d) => { err += d; });
    const t = setTimeout(() => p.kill('SIGKILL'), o.timeout || 120000);
    p.on('close', (code) => { clearTimeout(t); resolve({ code, out, err }); });
    p.stdin.end(o.input || '');
  });
}

// the one-line MCP client
function mcpSession(kit, o = {}) {
  const env = { ...process.env, EMBER_KIT_CACHE: o.cache || path.join(scratch, 'cache-default'), EMBER_SITE: o.site || '' };
  if (!env.EMBER_SITE) delete env.EMBER_SITE;
  delete env.CLAUDE_PROJECT_DIR;
  const p = spawn(process.execPath, [kit, 'mcp'], { cwd: o.cwd, env, stdio: ['pipe', 'pipe', 'pipe'] });
  const lines = [], waiters = [];
  let buf = '', err = '';
  p.stdout.on('data', (d) => {
    buf += d;
    let i;
    while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i); buf = buf.slice(i + 1); lines.push(l); const w = waiters.shift(); if (w) w(); }
  });
  p.stderr.on('data', (d) => { err += d; });
  const waitLine = (n) => new Promise((resolve) => { const t = setTimeout(() => resolve(false), 90000); const tick = () => { if (lines.length >= n) { clearTimeout(t); resolve(true); } else waiters.push(tick); }; tick(); });
  let sent = 0;
  const api = {
    lines, p, get stderr() { return err; },
    send: (obj) => p.stdin.write((typeof obj === 'string' ? obj : JSON.stringify(obj)) + '\n'),
    async call(obj) {   // sends a request, waits for the next output line, and gives it parsed
      const before = lines.length;
      api.send(obj);
      await waitLine(before + 1);
      return JSON.parse(lines[before]);
    },
    async end() { p.stdin.end(); await new Promise((r) => p.on('close', r)); },
  };
  void sent;
  return api;
}


// ---- the live server (`ember-kit.mjs live`) ----------------------------------------------------------------------------------------------------------
/** One HTTP request to 127.0.0.1:port with any headers (the Host too: a library would not let us lie about it). Gives { status, headers, body } (body a string). */
function httpRaw(port, o = {}) {
  return new Promise((resolve, reject) => {
    const req = http.request({ host: '127.0.0.1', port, method: o.method || 'GET', path: o.path || '/', headers: { ...(o.body !== undefined && o.body !== null ? { 'content-length': Buffer.byteLength(o.body) } : {}), ...(o.headers || {}) }, agent: false }, (res) => {
      const parts = [];
      res.on('data', (d) => parts.push(d));
      res.on('end', () => resolve({ status: res.statusCode, headers: res.headers, body: Buffer.concat(parts).toString('utf8'), raw: Buffer.concat(parts) }));
    });
    req.on('error', reject);
    req.setTimeout(60000, () => req.destroy(new Error('no answer in 60 s')));
    if (o.body !== undefined && o.body !== null) req.write(o.body);
    req.end();
  });
}
/** Starts `live game --port 0` in `dir` as a person's agent would (a child process), resolves when it has said its address. */
async function liveStart(kit, dir, o = {}) {
  const env = { ...process.env, EMBER_KIT_CACHE: o.cache || path.join(scratch, 'cache-default'), EMBER_SITE: o.site || '' };
  delete env.EMBER_KIT_OFFLINE; delete env.CLAUDE_PROJECT_DIR; delete env.EMBER_KIT_ENGINE;
  if (!env.EMBER_SITE) delete env.EMBER_SITE;
  Object.assign(env, o.env || {});
  const p = spawn(process.execPath, [kit, 'live', ...(o.target === null ? [] : [o.target || 'game']), ...(o.noPort ? [] : ['--port', '0']), ...(o.args || [])], { cwd: dir, env, stdio: ['ignore', 'pipe', 'pipe'] });
  const L = { p, out: '', err: '', closed: false, code: null, url: '', port: 0, token: '', key: '', cookie: '' };
  p.stdout.on('data', (d) => { L.out += d; });
  p.stderr.on('data', (d) => { L.err += d; });
  const ended = new Promise((r) => p.on('close', (code) => { L.closed = true; L.code = code; r(); }));
  for (let i = 0; i < 1200 && !L.closed && !L.url; i++) { const m = /live: (http:\/\/127\.0\.0\.1:(\d+)\/)(?:k\/([0-9a-f]{32}))?/.exec(L.out); if (m) { L.url = m[1]; L.port = +m[2]; L.key = m[3] || ''; } else await new Promise((r) => setTimeout(r, 50)); }
  if (L.url) {
    if (L.key && !o.keepKey) {   // the one-time address: what the person's browser does with it (takes the cookie, goes to the page)
      const r = await httpRaw(L.port, { path: '/k/' + L.key, headers: { Host: '127.0.0.1:' + L.port } });
      L.cookie = String((r.headers['set-cookie'] || [''])[0]).split(';')[0];
    }
    const page = await httpRaw(L.port, { headers: { Host: '127.0.0.1:' + L.port, ...(L.cookie ? { cookie: L.cookie } : {}) } });
    L.token = (/<meta name="ember-live" content="([0-9a-f]+)"/.exec(page.body) || [])[1] || '';
    L.page = page;
  }
  const host = () => ({ Host: '127.0.0.1:' + L.port, ...(L.cookie ? { cookie: L.cookie } : {}) });   // (as a browser that has been through the one-time address)
  L.get = (path_, headers = {}) => httpRaw(L.port, { path: path_, headers: { ...host(), ...headers } });
  L.api = (path_, o2 = {}) => httpRaw(L.port, { path: path_, method: o2.method, body: o2.body, headers: { ...host(), 'x-ember-live': L.token, ...(o2.headers || {}) } });
  L.bare = (path_, headers = {}) => httpRaw(L.port, { path: path_, headers: { Host: '127.0.0.1:' + L.port, ...headers } });   // a request with no cookie
  L.state = async (since) => JSON.parse((await L.api('/__live/state' + (since ? '?since=' + since : ''))).body);
  /** The next state after `since` (the long poll goes on until the kit has one; no fixed waiting). */
  L.next = async (since) => { for (let i = 0; i < 200; i++) { const st = await L.state(since); if (!st.nochange && st.v > since) return st; } throw new Error('no new state'); };
  L.compiled = () => [...L.err.matchAll(/live: version (\d+) compiled/g)].map((m) => +m[1]);
  L.waitErr = async (re, ms = 60000) => { for (let t = 0; t < ms; t += 25) { if (re.test(L.err)) return true; if (L.closed) return false; await new Promise((r) => setTimeout(r, 25)); } return false; };
  L.stop = async () => { if (!L.closed) { p.kill('SIGINT'); await Promise.race([ended, new Promise((r) => setTimeout(r, 15000))]); if (!L.closed) p.kill('SIGKILL'); await ended; } return L.code; };
  L.ended = ended;
  return L;
}
/**
 * A report as the page would send it for a game text played with these runs ([mask, n] or [mask, n, lx, ly, rx, ry]) from this seed: the engine of the kit
 * plays it and its screen and fault fill the fields. `version` is one the live server issued.
 */
async function makeReportBody(K, env, text, o = {}) {
  const dir = fresh('rep-game');
  write(path.join(dir, 'game', 'main.ember'), text);
  const project = K.loadProject(path.join(dir, 'game'), null);
  const g = await K.Game.boot(env, project, { seed: o.seed === undefined ? 4242 : o.seed, caps: 384 });
  const runs = o.runs || [[0, 10], [16, 20], [0, 30]];
  let fault = null;
  for (const f of K.framesFromRuns(runs)) { if (!g.step(f.mask, f.axes, true)) break; }
  const M = g.M;
  if (g.fault) fault = { tick: g.fault.tick, phase: 'tick', line: M._ec_stat(11) };
  const SCREEN = 160 * 144;
  const fb = Buffer.from(M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + SCREEN)).toString('base64');
  const pal = Buffer.from(M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64)).toString('base64');
  return { v: 1, reason: fault ? 'fault' : 'button', start: o.start || o.version || 1, version: o.version || 1, seed: o.seed === undefined ? 4242 : o.seed, caps: 384, capsVary: false, ticks: g.tick, cut: false,
    runs: runs.slice(0, 1e9), swaps: [], saves: new Array(64).fill(0), blobs: false, resumed: false, fault, fb, pal, plane: '', backlight: 100, ...(o.more || {}) };
}

// ---- mutants: a copy of the kit with one guard cut out -----------------------------------------------------------------------------------------
function mutant(name, from, to) {
  if (KIT_TEXT.split(from).length !== 2) throw new Error('the control "' + name + '" cannot be made: the text must occur once: ' + from);
  const dir = fresh('mutant-' + name);
  const file = path.join(dir, 'ember-kit.mjs');
  fs.writeFileSync(file, KIT_TEXT.replace(from, () => to));
  return file;
}

// ---- sample games ---------------------------------------------------------------------------------------------------------------------------------
const LAMP = `// @cart.title: Lamp Catcher
global px: i64 = 76;
global lx: i64 = 100;
global score: i64 = 0;
global seeded: i64 = 0;
@entry fn boot() -> i64 { return 1; }
@on_tick
fn tick() {
    if (seeded == 0) { lx = 10 + rnd(140); seeded = 1; }
    if (btn(0)) { px -= 2; }
    if (btn(1)) { px += 2; }
    px = clamp_i64(px, 0, 154);
    if (btnp(4) && abs_i64(px - lx) < 8) { score += 1; beep(660, 40); trace("caught"); lx = 10 + rnd(140); }
    cls(1);
    color(12); rect(lx, 60, 6, 6);
    color(15); rect(px, 100, 6, 6);
    cursor(2, 2); text("S "); num(score);
}
`;
const BAD = `@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() {
    cls(1);
    rectt(1, 2, 3, 4);
}
`;
const FAULT = `global a: i64[4];
global n: i64 = 0;
@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() {
    n += 1;
    cls(2);
    if (n > 3) { a[n] = 1; }
}
`;
const OVER = `global n: i64 = 0;
@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() { n += 1; if (n > 2) { while (true) { n += 1; } } }
`;
const MULTI_MAIN = `import "util.ember";
@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() { cls(3); draw_it(); }
`;
const MULTI_UTIL = `fn draw_it() {
    color(8);
    rect(10, 10, 20, 20);
    nosuch(1);
}
`;
const MULTI_UTIL_OK = `fn draw_it() {
    color(8);
    rect(10, 10, 20, 20);
}
`;
const SHADER = `global t: f32 = 0.0;
@shader
fn plasma(x: f32, y: f32) -> i64 { return 11 + (sin(x * 0.08 + t) + sin(y * 0.1 + t) + sin((x + y) * 0.05 - t)) as i64; }
@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() { t += 0.05; shade(plasma); color(7); cursor(4, 4); text("PLASMA"); }
`;
const VOXEL = `global yaw: i64 = 0;
@entry
fn boot() -> i64 {
    vox_new(32, 16, 32);
    vox_tex(r"""
        66666665
        66666665
        66666665
        55555555
        66656666
        66656666
        66656666
        55555555
    """, 0);
    vox_block(1, 0, 0, 0);
    vox_box(0, 31 | (2 << 8) | (31 << 16), 1, 0 - 1);
    return 1;
}
@on_tick
fn tick() {
    yaw += 8;
    vox_cam(16 * 256, 6 * 256, 16 * 256);
    vox_look(yaw & 4095, 0 - 200, 12, 0);
    vox_draw();
    cursor(2, 2); text("YAW "); num(yaw);
}
`;
const DEAD = `global a: i64[4];
global held: i64 = 0;
@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() {
    if (btn(4)) { held += 1; }
    if (held > 100) { a[held] = 1; }
    cls(1);
    color(7); rect(held % 150, 40, 4, 4);
}
`;
const FROZEN = `@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() { cls(5); }
`;
const SAVER = `global best: i64 = 0;
global n: i64 = 0;
@entry fn boot() -> i64 { best = load(0); return 1; }
@on_tick fn tick() { n += 1; if (btnp(4)) { best += 10; save(0, best); } cls(1); cursor(2, 2); num(best); }
`;


// faults when A is held and a random number says so: when depends on the seed and on when the button went down
const FAULT_BTN = `global a: i64[4];
global n: i64 = 0;
@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() {
    n += 1;
    if (btn(4) && rnd(14) == 0) { a[n % 100 + 4] = 1; }
    cls(2); color(15); rect(n % 150, 60, 8, 8);
}
`;
const LIVE_COUNTER = (c) => `// @cart.title: Counter ${c}
global n: i64 = 0;
@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() { n += 1; cls(${c}); color(15); rect(n % 150, 60, 8, 8); cursor(2, 2); num(n); }
`;

function pngInfo(buf) {
  if (buf.length < 33 || buf.slice(0, 8).toString('hex') !== '89504e470d0a1a0a') return null;
  const w = buf.readUInt32BE(16), h = buf.readUInt32BE(20);
  // the IDAT inflates to h rows of (w * 3 + 1) bytes
  let pos = 8, idat = [];
  while (pos < buf.length) {
    const len = buf.readUInt32BE(pos), type = buf.toString('ascii', pos + 4, pos + 8);
    const crc = buf.readUInt32BE(pos + 8 + len);
    const calc = zlib.crc32 ? zlib.crc32(buf.subarray(pos + 4, pos + 8 + len)) : crc;
    if (crc !== calc) return null;
    if (type === 'IDAT') idat.push(buf.subarray(pos + 8, pos + 8 + len));
    pos += 12 + len;
  }
  const raw = zlib.inflateSync(Buffer.concat(idat));
  if (raw.length !== (w * 3 + 1) * h) return null;
  const colours = new Set();
  for (let y = 0; y < h; y += 7) for (let x = 0; x < w; x += 7) { const o = y * (w * 3 + 1) + 1 + x * 3; colours.add(raw[o] + ',' + raw[o + 1] + ',' + raw[o + 2]); }
  return { w, h, colours: colours.size, raw };
}

module.exports = { REPO, KIT, KIT_TEXT, SITE_DIR, START_PAGE, scratch, check, finish, sha, fresh, write, serve, run, mcpSession, mutant, pngInfo, httpRaw, liveStart, makeReportBody,
  LAMP, BAD, FAULT, OVER, FAULT_BTN, LIVE_COUNTER, MULTI_MAIN, MULTI_UTIL, MULTI_UTIL_OK, SHADER, VOXEL, DEAD, FROZEN, SAVER };
