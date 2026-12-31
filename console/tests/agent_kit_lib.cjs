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

const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const KIT = path.join(REPO, 'web', 'console', 'agent', 'ember-kit.mjs');
const KIT_TEXT = fs.readFileSync(KIT, 'utf8');
const scratch = fs.mkdtempSync(path.join(os.tmpdir(), 'agent_kit_test-'));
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

module.exports = { REPO, KIT, KIT_TEXT, SITE_DIR, START_PAGE, scratch, check, finish, sha, fresh, write, serve, run, mcpSession, mutant, pngInfo,
  LAMP, BAD, FAULT, OVER, MULTI_MAIN, MULTI_UTIL, MULTI_UTIL_OK, SHADER, VOXEL, DEAD, FROZEN, SAVER };
