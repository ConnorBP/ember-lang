#!/usr/bin/env node
// agent_kit_test.cjs [REPO]: the agent kit (web/console/agent/ember-kit.mjs and what goes with it), against a real staged copy of the site served on
// 127.0.0.1 (a free port) by a small server of this test, which can also behave badly: answer the start page for a file that is not there (as the live
// site does), damage a download, lie in the manifest, go away. Every command is run as a person's agent would run it (a child process, its own cache and
// project folder). Then the whole MCP conversation as a client holds it.
//
// Each guard has a CONTROL: a copy of the kit with that guard cut out ("mutant") runs the same scenario, and the scenario must then FAIL, so that the
// check is shown to look at the guard. Needs node 18+, bash, python3 (the staging). Nothing here touches the network beyond 127.0.0.1. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const os = require('os');
const http = require('http');
const zlib = require('zlib');
const crypto = require('crypto');
const { spawn, execFileSync } = require('child_process');
const { pathToFileURL } = require('url');

const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const KIT = path.join(REPO, 'web', 'console', 'agent', 'ember-kit.mjs');
const KIT_TEXT = fs.readFileSync(KIT, 'utf8');
const scratch = fs.mkdtempSync(path.join(os.tmpdir(), 'agent_kit_test-'));
let fails = 0, checks = 0;
function check(c, m) { checks++; console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) fails++; }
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

(async () => {
  const kitMod = await import(pathToFileURL(KIT).href);
  const live = await serve(SITE_DIR);
  const SITE = live.url;
  const cache = fresh('cache');
  const baseOpts = (cwd) => ({ cwd, cache, site: SITE });

  // ============================ the staged site: manifest, skills, page ============================
  console.log('-- the staged site');
  const manifest = JSON.parse(fs.readFileSync(path.join(SITE_DIR, 'agent', 'manifest.json'), 'utf8'));
  check(manifest.format === 'ember-agent-kit' && Object.keys(manifest.files).length >= 10, 'the manifest lists ' + Object.keys(manifest.files).length + ' files');
  const wrong = Object.entries(manifest.files).filter(([rel, f]) => { try { const b = fs.readFileSync(path.join(SITE_DIR, rel)); return b.length !== f.bytes || sha(b) !== f.sha256; } catch (e) { return true; } });
  check(wrong.length === 0, 'every manifest entry matches its staged file by length and SHA-256 (' + wrong.map((w) => w[0]).join(', ') + ' do not)');
  check(['agent/ember-kit.mjs', 'ember_console.js', 'ember_console_js.js', 'cart_bundle.js', 'cart_share.js', 'ide_docs_data.js', 'editor.js', 'agent/skills/ember-game-maker/SKILL.md', 'agent/skills/ember-console/SKILL.md', 'agent/skills/ember-language/SKILL.md'].every((k) => manifest.files[k]),
    'the manifest has the kit, both engines, the page code the kit runs and all three skills');
  check(sha(fs.readFileSync(KIT)) === manifest.files['agent/ember-kit.mjs'].sha256, 'the kit the site serves is the kit of the repository');
  const sw = fs.readFileSync(path.join(SITE_DIR, 'sw.js'), 'utf8');
  check(fs.existsSync(path.join(SITE_DIR, 'agent', 'index.html')) && !/agent\//.test(sw), 'the offline store (sw.js) holds none of the kit files, though they are staged');
  check(!/agent\//.test(START_PAGE.toString().replace(/<footer class="foot">[^]*?<\/footer>/, '')), 'the start page mentions the kit only in its footer link (no script, no style)');
  check(/<a href="agent\/">Make games with your own AI agent<\/a>/.test(START_PAGE.toString()), 'the start page links to the agent page');
  const agentPage = fs.readFileSync(path.join(SITE_DIR, 'agent', 'index.html'), 'utf8');
  check(!/[^\x09\x0a\x20-\x7e]/.test(agentPage) && !/[^\x09\x0a\x20-\x7e]/.test(KIT_TEXT) && !/[^\x09\x0a\x20-\x7e]/.test(fs.readFileSync(path.join(REPO, 'ai-skills', 'ember-game-maker', 'SKILL.md'), 'utf8')), 'the page, the kit and the new skill are ASCII only');
  const refs = [...agentPage.matchAll(/(?:src|href)="([^"#]+)"/g)].map((m) => m[1]).filter((r) => !/^https?:/.test(r));
  const missingRefs = refs.filter((r) => !fs.existsSync(path.join(SITE_DIR, 'agent', r.replace(/\?.*$/, ''))) && !fs.existsSync(path.join(SITE_DIR, 'agent', r, 'index.html')));
  check(refs.length >= 4 && missingRefs.length === 0, 'the agent page refers only to files of the site (' + refs.length + ' references; missing: ' + missingRefs.join(', ') + ')');
  check(!/<script src=|https?:\/\/(?!ember\.segfault\.site|nodejs\.org|github\.com)/.test(agentPage), 'the agent page loads no outside script or style, and links only to nodejs.org and the repository besides the site');
  check(/ember-kit\.mjs -o ember-kit\.mjs &amp;&amp; node ember-kit\.mjs init/.test(agentPage), 'the agent page shows the one command (curl, then init)');
  const llms = fs.readFileSync(path.join(SITE_DIR, 'llms.txt'), 'utf8');
  check(/^# Ember Pocket/.test(llms) && /^> /m.test(llms) && !/<html/i.test(llms), 'llms.txt is real text (a title and a summary), not the start page');
  const llmsLinks = [...llms.matchAll(/\]\(https:\/\/ember\.segfault\.site\/([^)]*)\)/g)].map((m) => m[1]);
  const llmsMissing = llmsLinks.filter((r) => r && !fs.existsSync(path.join(SITE_DIR, r)) && !fs.existsSync(path.join(SITE_DIR, r, 'index.html')));
  check(llmsLinks.length >= 5 && llmsMissing.length === 0, 'every address in llms.txt is a staged file (' + llmsLinks.length + '; missing: ' + llmsMissing.join(', ') + ')');

  console.log('-- the skills, the plugin and the marketplace');
  for (const name of ['ember-game-maker', 'ember-console', 'ember-language']) {
    const t = fs.readFileSync(path.join(REPO, 'ai-skills', name, 'SKILL.md'), 'utf8');
    const fm = /^---\nname: ([a-z0-9-]+)\ndescription: ([^\n]+)\n---\n/.exec(t);
    check(!!fm && fm[1] === name && fm[2].length <= 1536 && t.split('\n').length < 500 + (name === 'ember-game-maker' ? 0 : 5000), name + ': frontmatter name and description (' + (fm ? fm[2].length : 0) + ' of 1,536 characters)');
  }
  const maker = fs.readFileSync(path.join(REPO, 'ai-skills', 'ember-game-maker', 'SKILL.md'), 'utf8');
  check(maker.split('\n').length < 500 && /^description: [^\n]{0,200}(make|Use)/i.test(maker.split('\n')[2]), 'ember-game-maker is under 500 lines (' + maker.split('\n').length + ') and its description starts with what it is for');
  try { execFileSync('python3', [path.join(REPO, 'tools', 'agent_kit', 'sync_plugin.py'), '--check', REPO], { stdio: 'pipe' }); check(true, 'plugins/ember-pocket holds current copies of the kit and the skills (sync_plugin.py --check)'); }
  catch (e) { check(false, 'plugins/ember-pocket is out of step: ' + (e.stdout || '').toString().slice(0, 200)); }
  const mk = JSON.parse(fs.readFileSync(path.join(REPO, '.claude-plugin', 'marketplace.json'), 'utf8'));
  const pj = JSON.parse(fs.readFileSync(path.join(REPO, 'plugins', 'ember-pocket', '.claude-plugin', 'plugin.json'), 'utf8'));
  const pm = JSON.parse(fs.readFileSync(path.join(REPO, 'plugins', 'ember-pocket', '.mcp.json'), 'utf8'));
  check(mk.name === 'ember-lang' && mk.owner && mk.owner.name && mk.plugins.length === 1 && mk.plugins[0].name === 'ember-pocket' && mk.plugins[0].source === './plugins/ember-pocket' && fs.existsSync(path.join(REPO, 'plugins', 'ember-pocket')), 'the marketplace file names the plugin and its folder');
  check(pj.name === 'ember-pocket' && /^[a-z0-9-]+$/.test(pj.name) && pm.mcpServers.ember.command === 'node' && pm.mcpServers.ember.args[0] === '${CLAUDE_PLUGIN_ROOT}/ember-kit.mjs' && pm.mcpServers.ember.args[1] === 'mcp', 'the plugin manifest and its MCP server (${CLAUDE_PLUGIN_ROOT}/ember-kit.mjs mcp)');
  check(!/\/home\/|C:\\Users|Co-Authored|Generated with/.test(JSON.stringify([mk, pj, pm]) + KIT_TEXT + maker + llms + agentPage), 'no local path or attribution line in what is published');

  // ============================ units of the kit's own code ============================
  console.log('-- keys, pictures, values (the kit as a library)');
  const K = kitMod;
  // the button numbers are the ones the page uses for its keys: read them out of app.js (found by trial 2: the first table was wrong)
  {
    const app = fs.readFileSync(path.join(REPO, 'web', 'console', 'app.js'), 'utf8');
    const km = /KeyZ: 4[^}]*}/.exec(app) && /const KEYMAP = \{([^}]*)\}/.exec(app)[1];
    const bit = (code) => Number(new RegExp(code + ': (\\d+)').exec(km)[1]);
    const want = { left: bit('ArrowLeft'), right: bit('ArrowRight'), up: bit('ArrowUp'), down: bit('ArrowDown'), a: bit('KeyZ'), b: bit('KeyX'), start: bit('Enter'), select: bit('ShiftLeft'), x: bit('KeyC'), y: bit('KeyV'), l: bit('KeyQ'), r: bit('KeyE') };
    const bad = Object.entries(want).filter(([n, b]) => K.BUTTON_BITS[n] !== b);
    check(bad.length === 0, 'buttons: the kit numbers every button as the page does (' + bad.map((b) => b[0]).join(', ') + ' differ)');
    const guide = fs.readFileSync(path.join(REPO, 'docs', 'guide', '40-console', '00-ember-pocket.md'), 'utf8');
    check(/\| LEFT \| RIGHT \| UP \| DOWN \| A \| B \| START \| SELECT \|/.test(guide), 'buttons: the guide still lists them in the same order (0 left, 1 right, 2 up, 3 down, 4 a, 5 b, 6 start, 7 select)');
    for (const f of ['ember-game-maker', 'ember-console']) {
      const t = fs.readFileSync(path.join(REPO, 'ai-skills', f, 'SKILL.md'), 'utf8');
      check(!/btn\(2\)[^\n]*(Left|px -= 2)/.test(t) && !/0 up 1 down/.test(t), 'buttons: the ' + f + ' skill does not say left is 2');
    }
    const mm = mutant('buttons', 'export const BUTTON_BITS = { left: 0, right: 1, up: 2, down: 3,', 'export const BUTTON_BITS = { up: 0, down: 1, left: 2, right: 3,');
    const MK = await import(pathToFileURL(mm).href + '?m=1');
    check(Object.entries(want).some(([n, b]) => MK.BUTTON_BITS[n] !== b), 'control: the old (wrong) numbering is noticed by the comparison above');
  }
  const segs = K.parseKeys('right 30, right+a 4, wait 20, (left 5, a 2) x3');
  const frames = K.keyFrames(segs);
  check(frames.length === 30 + 4 + 20 + 3 * 7 && frames[0].mask === 2 && frames[30].mask === (2 | 16) && frames[34].mask === 0 && frames[54].mask === 1, 'keys: holds, combinations, waits and repeated groups come out tick by tick (' + frames.length + ' ticks)');
  check(K.keysToText(frames) === 'right 30, right+a 4, wait 20, left 5, a 2, left 5, a 2, left 5, a 2', 'keys: a frame list becomes the same script again');
  check(K.keyFrames(K.parseKeys('ls=-100/50+a 2'))[0].axes[0] === -100 && K.keyFrames(K.parseKeys('ls=-100/50+a 2'))[0].mask === 16, 'keys: a stick position with a button');
  for (const bad of ['jump 3', 'right+fly 3', '(left 5', 'x 3 4', 'right 99999999', '((((((((((a))))))))))']) {
    let msg = '';
    try { K.parseKeys(bad); } catch (e) { msg = e.message; }
    check(/Cannot read the keys/.test(msg), 'keys: "' + bad + '" is refused with an example (' + msg.slice(0, 60) + ')');
  }
  check(K.parseKeys('').length === 0 && K.parseKeys('  ,  ').length === 0, 'keys: nothing is nothing');
  const lit = K.litFrame(new Uint8Array(160 * 144).fill(7), Uint8Array.from({ length: 64 }, (_, i) => (i % 4 === 3 ? 255 : 200)), null, 50, 160, 144, 1);
  const lit2 = K.litFrame(new Uint8Array(160 * 144).fill(7), Uint8Array.from({ length: 64 }, (_, i) => (i % 4 === 3 ? 255 : 200)), new Uint8Array(160 * 144).fill(25), 100, 160, 144, 1);
  check(lit[0] === 100 && lit2[0] === 50 && lit2[1] === 50, 'light: backlight 50 halves a colour, and the light plane (25 here) wins over the backlight where it is on');
  const img = K.pngEncode(new Uint8Array(30 * 20 * 3).fill(9), 30, 20);
  const info = pngInfo(img);
  check(info && info.w === 30 && info.h === 20, 'a PNG the kit writes decodes: size, chunk checks, pixel data');
  const sheet = K.contactSheet([{ tick: 0, rgb: new Uint8Array(30 * 20 * 3), w: 30, h: 20 }, { tick: 120, rgb: new Uint8Array(30 * 20 * 3).fill(200), w: 30, h: 20 }], 4);
  check(sheet.w > 60 && sheet.h > 20 + 14, 'a contact sheet leaves room for the tick under each picture (' + sheet.w + ' x ' + sheet.h + ')');
  const pw = K.parseWatch;
  check(pw('42') === 42 && pw('-7') === -7 && pw('1') === 1 && pw('0.25') === 0.25 && pw('none') === null && typeof pw('123456789012345678') === 'bigint', 'values: numbers, floats, none and numbers beyond 2^53');
  check(JSON.stringify(pw('4[0,11,0,-33]')) === '{"len":4,"items":[0,11,0,-33],"more":false}' && pw('11[0,10,20,30,40,50,60,70..]').more === true && pw('11[0,10,20,30,40,50,60,70..]').items.length === 8 && pw('2{7:70,9:90}').entries[9] === 90 && pw('1{"Romi":7}').entries.Romi === 7, 'values: lists (also cut after 8) and maps');
  const r1 = K.rng(5), r2 = K.rng(5), r3 = K.rng(6);
  const a1 = [r1(), r1(), r1()], a2 = [r2(), r2(), r2()], a3 = [r3(), r3(), r3()];
  check(a1.join() === a2.join() && a1.join() !== a3.join(), 'soak: the same seed gives the same players, another seed another');
  check(K.keysToText(K.randomPlayer(3, 200)) === K.keysToText(K.randomPlayer(3, 200)) && K.randomPlayer(3, 200).length === 200, 'soak: a random player is repeatable and as long as asked');
  let ee = '';
  try { K.expect(3).toBe(4); } catch (e) { ee = e.message; }
  check(ee === 'expected 3 to be 4', 'expect: a wrong value says what it saw and what it wanted');
  check((() => { try { K.expect(3).not.toBe(3); return false; } catch (e) { return true; } })() && (() => { K.expect([1, 2]).toContain(2); K.expect('abc').toContain('b'); K.expect(5).toBeGreaterThan(4); K.expect({ a: 1 }).toEqual({ a: 1 }); return true; })(), 'expect: not, toContain, toBeGreaterThan, toEqual');

  // ============================ the path guard (the MCP server and --root) ============================
  console.log('-- the path guard');
  async function guardScenario(kit) {
    const base = fresh('guard');
    const proj = path.join(base, 'proj'), outside = path.join(base, 'outside');
    write(path.join(proj, 'game', 'main.ember'), LAMP);
    write(path.join(outside, 'secret.ember'), LAMP.replace('Lamp Catcher', 'SECRET'));
    fs.symlinkSync(outside, path.join(proj, 'link'));
    const s = mcpSession(kit, { cwd: proj, cache, site: SITE });
    await s.call({ jsonrpc: '2.0', id: 1, method: 'initialize', params: { protocolVersion: '2025-06-18', capabilities: {}, clientInfo: { name: 't', version: '1' } } });
    const res = {};
    let id = 10;
    for (const [k, p] of [['inside', 'game/main.ember'], ['dotdot', '../outside/secret.ember'], ['absolute', path.join(outside, 'secret.ember')], ['symlink', 'link/secret.ember'], ['dotdot2', 'game/../../outside/secret.ember']]) {
      const r = await s.call({ jsonrpc: '2.0', id: ++id, method: 'tools/call', params: { name: 'ember_check', arguments: { path: p } } });
      res[k] = r.result;
    }
    // writing: a picture to a path outside through the sheet is not offered by the tools; the output folder is inside
    const w = await s.call({ jsonrpc: '2.0', id: ++id, method: 'tools/call', params: { name: 'ember_play', arguments: { path: 'game/main.ember', keys: 'right 3', shots: 'last' } } });
    await s.end();
    return {
      inside: res.inside && !res.inside.isError && /ok/.test(res.inside.content[0].text),
      refusedDotDot: res.dotdot.isError && /\.\.|outside/.test(res.dotdot.content[0].text) && !/SECRET/.test(JSON.stringify(res.dotdot)),
      refusedAbsolute: res.absolute.isError && /outside the project folder/.test(res.absolute.content[0].text),
      refusedLink: res.symlink.isError && /outside the project folder/.test(res.symlink.content[0].text),
      refusedDotDot2: res.dotdot2.isError,
      wroteInside: !w.result.isError && fs.existsSync(path.join(proj, '.ember-kit', 'out', 'shot-000003.png')) && !fs.existsSync(path.join(base, '.ember-kit')),
    };
  }
  const g = await guardScenario(KIT);
  check(g.inside, 'guard: a path inside the project works (the control that the others refuse for the right reason)');
  check(g.refusedDotDot && g.refusedDotDot2, 'guard: ".." is refused, also in the middle of a path, and the file outside is not read');
  check(g.refusedAbsolute, 'guard: an absolute path outside the project folder is refused');
  check(g.refusedLink, 'guard: a symbolic link out of the project folder is refused (the real path is checked)');
  check(g.wroteInside, 'guard: pictures go below the project folder only');
  const m1 = await guardScenario(mutant('guard-all', "if (rel.startsWith('..') || path.isAbsolute(rel)) throw new KitError('The path \"' + p + '\" is outside the project folder: only files inside it can be used.');", '') );
  const m1b = await guardScenario(mutant('guard-dots', "if (p.split(/[\\\\/]+/).includes('..')) throw", 'if (false) throw'));
  const m2 = await guardScenario(mutant('guard-real', 'const real = path.join(fs.realpathSync(probe), rest);', 'const real = path.join(probe, rest);'));
  check(!m1.refusedAbsolute && !m1.refusedLink, 'control: without the final check an absolute path and a link get through (the scenario notices)');
  check(m1b.refusedDotDot, 'control: without the ".." test alone the real-path check still refuses (two layers: the dots are caught a second way)');
  check(!m2.refusedLink, 'control: without resolving links a link out of the folder gets through (the scenario notices)');

  // --root on the command line, the same guard
  {
    const base = fresh('root');
    write(path.join(base, 'proj', 'game', 'main.ember'), LAMP);
    write(path.join(base, 'other', 'g.ember'), LAMP);
    const r = await run(KIT, ['check', '../other/g.ember', '--root', path.join(base, 'proj')], { ...baseOpts(path.join(base, 'proj')) });
    const ok = await run(KIT, ['check', 'game', '--root', path.join(base, 'proj')], { ...baseOpts(path.join(base, 'proj')) });
    check(r.code === 2 && /\.\./.test(r.err) && ok.code === 0, 'guard: --root DIR on the command line refuses a path outside it (exit 2) and takes one inside');
  }

  // ============================ init ============================
  console.log('-- init');
  const P = fresh('project');
  fs.copyFileSync(KIT, path.join(P, 'ember-kit.mjs'));
  const i1 = await run(path.join(P, 'ember-kit.mjs'), ['init'], baseOpts(P));
  check(i1.code === 0 && /written/.test(i1.out), 'init: exit 0 in an empty folder and says what it wrote');
  const expectFiles = ['game/main.ember', 'tests/first.test.mjs', '.mcp.json', '.agents/mcp_config.json', '.agents/plugins/ember-pocket/plugin.json', '.agents/plugins/ember-pocket/mcp_config.json', 'AGENTS.md', 'CLAUDE.md', '.ember-kit/.gitignore',
    '.claude/skills/ember-game-maker/SKILL.md', '.claude/skills/ember-console/SKILL.md', '.claude/skills/ember-language/SKILL.md', '.agents/skills/ember-game-maker/SKILL.md', '.agents/skills/ember-language/SKILL.md'];
  check(expectFiles.every((f) => fs.existsSync(path.join(P, f))), 'init: wrote the game, the test, the skills for both agents, the MCP settings for both, AGENTS.md and CLAUDE.md (missing: ' + expectFiles.filter((f) => !fs.existsSync(path.join(P, f))).join(', ') + ')');
  const mcpj = JSON.parse(fs.readFileSync(path.join(P, '.mcp.json'), 'utf8'));
  check(mcpj.mcpServers.ember.command === 'node' && mcpj.mcpServers.ember.args[0] === '${CLAUDE_PROJECT_DIR:-.}/ember-kit.mjs' && mcpj.mcpServers.ember.args[1] === 'mcp' && mcpj.mcpServers.ember.type === 'stdio', 'init: the Claude Code settings use ${CLAUDE_PROJECT_DIR:-.} and say stdio');
  const agj = JSON.parse(fs.readFileSync(path.join(P, '.agents', 'mcp_config.json'), 'utf8'));
  check(path.isAbsolute(agj.mcpServers.ember.args[0]) && agj.mcpServers.ember.args[0] === path.join(P, 'ember-kit.mjs'), 'init: the Antigravity settings carry an absolute path (it documents no variables)');
  check(fs.readFileSync(path.join(P, 'CLAUDE.md'), 'utf8').trim() === '@AGENTS.md', 'init: CLAUDE.md points to AGENTS.md');
  check(sha(fs.readFileSync(path.join(P, '.claude', 'skills', 'ember-game-maker', 'SKILL.md'))) === manifest.files['agent/skills/ember-game-maker/SKILL.md'].sha256, 'init: the skill written is the one the site serves');
  const snapshot = () => Object.fromEntries(expectFiles.map((f) => [f, sha(fs.readFileSync(path.join(P, f)))]));
  const before = snapshot();
  const i2 = await run(path.join(P, 'ember-kit.mjs'), ['init'], baseOpts(P));
  check(i2.code === 0 && JSON.stringify(snapshot()) === JSON.stringify(before) && /kept/.test(i2.out) && /0 written/.test(i2.out), 'init twice: nothing is overwritten or duplicated, and it says what it kept');

  async function existingScenario(kit) {
    const d = fresh('existing');
    fs.copyFileSync(kit, path.join(d, 'ember-kit.mjs'));
    write(path.join(d, 'game', 'main.ember'), '// MINE\n' + LAMP);
    write(path.join(d, 'AGENTS.md'), 'my own rules\n');
    write(path.join(d, '.mcp.json'), JSON.stringify({ mcpServers: { other: { command: 'x', args: [] } }, theme: 'dark' }, null, 2));
    write(path.join(d, '.agents', 'mcp_config.json'), '{ "mcpServers": { broken json here ');
    write(path.join(d, '.claude', 'skills', 'ember-game-maker', 'SKILL.md'), 'my edited skill\n');
    const r = await run(path.join(d, 'ember-kit.mjs'), ['init'], baseOpts(d));
    const mj = JSON.parse(fs.readFileSync(path.join(d, '.mcp.json'), 'utf8'));
    return {
      code: r.code,
      gameKept: fs.readFileSync(path.join(d, 'game', 'main.ember'), 'utf8').startsWith('// MINE\n'),
      agentsKept: fs.readFileSync(path.join(d, 'AGENTS.md'), 'utf8') === 'my own rules\n',
      skillKept: fs.readFileSync(path.join(d, '.claude', 'skills', 'ember-game-maker', 'SKILL.md'), 'utf8') === 'my edited skill\n',
      merged: !!mj.mcpServers.other && !!mj.mcpServers.ember && mj.theme === 'dark',
      brokenKept: fs.readFileSync(path.join(d, '.agents', 'mcp_config.json'), 'utf8') === '{ "mcpServers": { broken json here ' && /not valid JSON/.test(r.out),
    };
  }
  const ex = await existingScenario(KIT);
  check(ex.code === 0 && ex.gameKept && ex.agentsKept && ex.skillKept, 'init over existing files: the game, AGENTS.md and an edited skill are left as they are');
  check(ex.merged, 'init over existing settings: .mcp.json keeps its other servers and other keys and gains "ember"');
  check(ex.brokenKept, 'init over broken JSON: the file is left alone byte for byte and the report says it is not valid JSON, with the entry to add');
  const exM1 = await existingScenario(mutant('init-overwrite', "if (fs.existsSync(f)) { report.push({ file: rel, how: 'kept', why: 'it already exists' }); return false; }", ''));
  const exM2 = await existingScenario(mutant('init-json', "catch { report.push({ file: rel, how: 'left alone', why: 'it is not valid JSON; add the \"' + serverName + '\" server yourself: ' + JSON.stringify(entry) }); return; }", 'catch { obj = {}; }'));
  check(!(exM1.gameKept && exM1.agentsKept && exM1.skillKept), 'control: a kit that overwrites changes the files (the scenario notices)');
  check(!exM2.brokenKept, 'control: a kit that treats broken JSON as empty destroys it (the scenario notices)');
  {
    // a site other than the official one is remembered by init: the next command in the folder needs no --site (found by the trial)
    const d = fresh('remember');
    fs.copyFileSync(KIT, path.join(d, 'ember-kit.mjs'));
    await run(path.join(d, 'ember-kit.mjs'), ['init', '--site', SITE], { cwd: d, cache, site: '' });
    const r = await run(path.join(d, 'ember-kit.mjs'), ['check', 'game'], { cwd: d, cache, site: '' });
    check(r.code === 0 && /ok/.test(r.out), 'init remembers the site it was given: "check" in that folder needs no --site');
    const mm = mutant('remember', "if (env.site.base !== DEFAULT_SITE) installed.site = env.site.base;", '');
    const d2 = fresh('remember2');
    fs.copyFileSync(mm, path.join(d2, 'ember-kit.mjs'));
    await run(path.join(d2, 'ember-kit.mjs'), ['init', '--site', SITE], { cwd: d2, cache, site: '' });
    const r2 = await run(path.join(d2, 'ember-kit.mjs'), ['check', 'game', '--offline'], { cwd: d2, cache: fresh('cache'), site: '' });
    check(r2.code !== 0, 'control: a kit that does not remember the site does not find it again (the scenario notices)');
  }
  const di = await run(path.join(P, 'ember-kit.mjs'), ['init', path.join(P, 'sub', 'deeper')], baseOpts(P));
  check(di.code === 0 && fs.existsSync(path.join(P, 'sub', 'deeper', 'game', 'main.ember')) && fs.existsSync(path.join(P, 'sub', 'deeper', 'ember-kit.mjs')), 'init DIR: makes the folder and brings the kit file along');

  // ============================ check, play, test, soak, docs, link, version ============================
  console.log('-- the commands, on the first game of init');
  const T0 = Date.now();
  const c0 = await run(KIT, ['check', 'game'], baseOpts(P));
  check(c0.code === 0 && /^check game\/main\.ember: ok/.test(c0.out), 'check: the first game compiles (exit 0)');
  const p0 = await run(KIT, ['play', 'game', '--keys', 'right 30, up 10, a 2, wait 10', '--shots', '0,20,52', '--seed', '5'], baseOpts(P));
  check(p0.code === 0 && /result: ok/.test(p0.out) && /cost: peak/.test(p0.out) && /sound: 1 sound|sound: none/.test(p0.out) && /sheet: /.test(p0.out), 'play: runs the keys, says ok, the cost against the budget and where the sheet is');
  const sheetP = pngInfo(fs.readFileSync(path.join(P, '.ember-kit', 'out', 'sheet.png')));
  check(sheetP && sheetP.w === 3 * (480 + 6) + 6 && sheetP.colours >= 3, 'play: the contact sheet is a real PNG of the three pictures side by side with more than one colour in it (' + (sheetP && sheetP.w + 'x' + sheetP.h) + ')');
  check(fs.existsSync(path.join(P, '.ember-kit', 'out', 'shot-000020.png')) && pngInfo(fs.readFileSync(path.join(P, '.ember-kit', 'out', 'shot-000052.png'))).w === 480, 'play: single pictures are 480 x 432 (3 times the screen)');
  const w0 = await run(KIT, ['play', 'game', '--keys', 'right 10', '--watch', 'px,score', '--shots', '0,10'], baseOpts(P));
  check(/t0 px=76 score=0/.test(w0.out) && /t10 px=96 score=0/.test(w0.out), 'play --watch: reads globals at the shots (' + (w0.out.match(/t10 [^\n]*/) || [''])[0] + ')');
  const js0 = await run(KIT, ['check', 'game', '--json'], baseOpts(P));
  let jsOk = false;
  try { const j = JSON.parse(js0.out); jsOk = j.ok === true && j.code === 0 && typeof j.text === 'string'; } catch (e) { jsOk = false; }
  check(jsOk && js0.err === '', 'check --json: one JSON document on stdout, nothing on stderr');
  const t0 = await run(KIT, ['test'], baseOpts(P));
  check(t0.code === 0 && /2 tests passed/.test(t0.out), 'test: the two tests init wrote pass (' + (t0.out.split('\n')[0]) + ')');
  check(fs.existsSync(path.join(P, '.ember-kit', 'out', 'tests', 'the_dot_moves_right_when_right_is_held-moved.png')), 'test: game.shot() writes a picture');
  const so0 = await run(KIT, ['soak', 'game', '--runs', '4', '--ticks', '600'], baseOpts(P));
  check(so0.code === 0 && /no faults/.test(so0.out), 'soak: four random players on the first game find nothing (exit 0)');
  const d0 = await run(KIT, ['docs', 'spr_fit'], baseOpts(P));
  check(d0.code === 0 && /spr_fit\(id: i64, x: i64, y: i64, w: i64, h: i64, flags: i64\)/.test(d0.out), 'docs: a native is found with its signature');
  const d1 = await run(KIT, ['docs', 'light', 'plane'], baseOpts(P));
  check(d1.code === 0 && /light/i.test(d1.out) && d1.out.length < 6000, 'docs: words from the guide find a few short hits');
  const d2 = await run(KIT, ['docs', 'qqzzxxnothing'], baseOpts(P));
  check(d2.code === 0 && /nothing found/.test(d2.out), 'docs: nothing found says so');
  const l0 = await run(KIT, ['link', 'game'], baseOpts(P));
  const url = (l0.out.trim().split('\n').find((l) => l.startsWith('http')) || '');
  check(/This link opens on http:\/\/127\.0\.0\.1:\d+\/ /.test(l0.out), 'link: from a site that is not the public one, it says which site the link opens on');
  check(l0.code === 0 && url.startsWith(SITE + '#share=1.'), 'link: gives the address on the site it used (' + url.slice(0, 50) + '...)');
  {
    const Share = require(path.join(SITE_DIR, 'cart_share.js'));
    const dec = Share.decodeHash(url.slice(url.indexOf('#')));
    check(dec.ok && dec.project.files['main.ember'] === fs.readFileSync(path.join(P, 'game', 'main.ember'), 'utf8') && dec.project.title === 'First Game', 'link: the page\'s own decoder opens it and finds the game and its title unchanged');
  }
  const v0 = await run(KIT, ['version'], baseOpts(P));
  check(v0.code === 0 && /ember-kit 1\.0\.0/.test(v0.out) && /can read game values/.test(v0.out) && /WebAssembly build/.test(v0.out), 'version: kit, site, engine and whether it can read values');
  const h0 = await run(KIT, ['help'], baseOpts(P));
  const u0 = await run(KIT, ['frobnicate'], baseOpts(P));
  const u1 = await run(KIT, ['play'], baseOpts(P));
  const u2 = await run(KIT, ['play', 'game', '--bogus', '1'], baseOpts(P));
  const u3 = await run(KIT, ['play', 'nosuchfile.ember'], baseOpts(P));
  check(h0.code === 0 && /node ember-kit\.mjs check/.test(h0.out) && u0.code === 2 && u1.code === 2 && u2.code === 2 && u3.code === 2, 'wrong use: help is exit 0; an unknown command, a missing game, an unknown option and a missing file are exit 2 with a plain message');
  console.log('   (the commands above took ' + ((Date.now() - T0) / 1000).toFixed(1) + ' s)');

  // ============================ games that go wrong ============================
  console.log('-- a game with a compile error, one that faults, one over budget, several files, a shader, a block world');
  const G = fresh('games');
  write(path.join(G, 'bad.ember'), BAD);
  write(path.join(G, 'fault.ember'), FAULT);
  write(path.join(G, 'over.ember'), OVER);
  write(path.join(G, 'multi', 'main.ember'), MULTI_MAIN);
  write(path.join(G, 'multi', 'util.ember'), MULTI_UTIL);
  write(path.join(G, 'shader.ember'), SHADER);
  write(path.join(G, 'voxel.ember'), VOXEL);
  write(path.join(G, 'lamp.ember'), LAMP);
  const cb = await run(KIT, ['check', 'bad.ember'], baseOpts(G));
  check(cb.code === 1 && /^bad\.ember:4:5: unknown function 'rectt'/m.test(cb.out) && /did you mean 'rect'/.test(cb.out), 'compile error: exit 1, file:line:col and the message, which says what was meant (' + (cb.out.split('\n')[1] || '') + ')');
  const pb = await run(KIT, ['play', 'bad.ember'], baseOpts(G));
  check(pb.code === 1 && /does not compile/.test(pb.out), 'play of a game that does not compile: exit 1 and the problem, no picture');
  const pf = await run(KIT, ['play', 'fault.ember', '--ticks', '20'], baseOpts(G));
  check(pf.code === 1 && /FAULT at tick 4: .*index out of range\s+at fault\.ember:7/.test(pf.out) && /play fault\.ember: 4 ticks/.test(pf.out), 'fault: exit 1, the tick, the message and file:line (' + (pf.out.match(/FAULT[^\n]*/) || [''])[0] + ')');
  check(fs.existsSync(path.join(G, '.ember-kit', 'out', 'shot-000004.png')), 'fault: the picture at the fault is kept');
  const po = await run(KIT, ['play', 'over.ember', '--ticks', '10'], baseOpts(G));
  check(po.code === 1 && /FAULT at tick 3: .*budget exceeded/.test(po.out) && /cost: peak 100%/.test(po.out), 'over budget: exit 1, "budget exceeded" and the peak at 100%');
  const cm = await run(KIT, ['check', 'multi'], baseOpts(G));
  check(cm.code === 1 && /^multi\/util\.ember:4:5: unknown function 'nosuch'/m.test(cm.out), 'several files: the error is reported in the part file with ITS line (multi/util.ember:4), not the joined text\'s');
  write(path.join(G, 'multi', 'util.ember'), MULTI_UTIL_OK);
  const cm2 = await run(KIT, ['check', 'multi'], baseOpts(G));
  const pm2 = await run(KIT, ['play', 'multi', '--ticks', '3'], baseOpts(G));
  check(cm2.code === 0 && /2 files/.test(cm2.out) && pm2.code === 0, 'several files: the mended game compiles as 2 files and plays');
  const ps = await run(KIT, ['play', 'shader.ember', '--ticks', '20', '--sheet', 'shader.png'], baseOpts(G));
  const shaderPng = pngInfo(fs.readFileSync(path.join(G, 'shader.png')));
  check(ps.code === 0 && shaderPng && shaderPng.colours >= 3, 'shader: a game with an @shader plays and draws its picture (' + (shaderPng ? shaderPng.colours : 0) + ' colours seen)');
  const pv = await run(KIT, ['play', 'voxel.ember', '--ticks', '20', '--shots', '0,20', '--sheet', 'voxel.png'], baseOpts(G));
  const voxelPng = pngInfo(fs.readFileSync(path.join(G, 'voxel.png')));
  check(pv.code === 0 && voxelPng && voxelPng.colours >= 4 && /cost: peak [1-9]/.test(pv.out), 'block world: a vox_* game plays and draws (' + (voxelPng ? voxelPng.colours : 0) + ' colours seen, cost counted)');

  // ============================ determinism ============================
  console.log('-- determinism');
  async function determinism(kit) {
    const a = await run(kit, ['play', 'lamp.ember', '--keys', 'right 20, a 1, left 30, a 1, wait 10', '--seed', '7', '--shots', 'every:20', '--sheet', 'a.png'], baseOpts(G));
    const a2 = await run(kit, ['play', 'lamp.ember', '--keys', 'right 20, a 1, left 30, a 1, wait 10', '--seed', '7', '--shots', 'every:20', '--sheet', 'a2.png'], baseOpts(G));
    const b = await run(kit, ['play', 'lamp.ember', '--keys', 'right 20, a 1, left 30, a 1, wait 10', '--seed', '8', '--shots', 'every:20', '--sheet', 'b.png'], baseOpts(G));
    const same = a.out.replace(/a2?\.png/, 'X.png') === a2.out.replace(/a2?\.png/, 'X.png') && fs.readFileSync(path.join(G, 'a.png')).equals(fs.readFileSync(path.join(G, 'a2.png')));
    const differs = !fs.readFileSync(path.join(G, 'a.png')).equals(fs.readFileSync(path.join(G, 'b.png')));
    return { same, differs, ok: a.code === 0 };
  }
  const det = await determinism(KIT);
  check(det.ok && det.same, 'determinism: the same seed and keys give the same report and the same sheet, byte for byte');
  check(det.differs, 'determinism: another seed gives another game (the lamp is elsewhere): the check above looks at something');
  const detM = await determinism(mutant('seed', 'M._ec_set_seed(this.seed | 0);', 'M._ec_set_seed(42);'));
  check(!detM.differs, 'control: a kit that ignores --seed makes the two seeds the same (the scenario notices)');

  // ============================ test command: real failures ============================
  console.log('-- test: failing tests, faults, restarts, saves');
  async function testScenario(kit) {
    const d = fresh('tests');
    write(path.join(d, 'game', 'main.ember'), LAMP);
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = {
  'passes': async (game, expect) => { game.hold('right', 10); expect(game.get('px')).toBe(96); },
  'fails on purpose': async (game, expect) => { game.hold('right', 10); expect(game.get('px')).toBe(5); },
};`);
    const r = await run(kit, ['test'], baseOpts(d));
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = { 'only passes': async (game, expect) => { expect(game.get('px')).toBe(76); } };`);
    write(path.join(d, 'game', 'main.ember'), FAULT);
    const f = await run(kit, ['test'], baseOpts(d));
    return { failCode: r.code, failText: r.out, faultCode: f.code, faultText: f.out };
  }
  const ts = await testScenario(KIT);
  check(ts.failCode === 1 && /1 of 2 failed/.test(ts.failText) && /FAIL tests\/a\.test\.mjs > fails on purpose\s+expected 96 to be 5\s+\(tests\/a\.test\.mjs:3\)/.test(ts.failText) && /ok   tests\/a\.test\.mjs > passes/.test(ts.failText), 'test: a failing test is exit 1 and says what it saw, what it wanted and the line in the test file');
  const tsM = await testScenario(mutant('expect', "toBe: (x) => check(Object.is(value, x), 'to be ' + show(x)),", "toBe: (x) => check(true, 'to be ' + show(x)),"));
  check(tsM.failCode === 0, 'control: an expect that always agrees makes the failing test pass (the scenario notices)');
  {
    const d = fresh('tests-fault');
    write(path.join(d, 'game', 'main.ember'), FAULT);
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = { 'looks away': async (game, expect) => { game.wait(10); } };`);
    const r = await run(KIT, ['test'], baseOpts(d));
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = { 'asks': async (game, expect) => { game.wait(10); expect(game.fault.message).toContain('index out of range'); expect(game.fault.tick).toBe(4); } };`);
    const r2 = await run(KIT, ['test'], baseOpts(d));
    const mutantKit = mutant('faultfail', 'if (tg.g.fault && !tg.faultSeen) {', 'if (false) {');
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = { 'looks away': async (game, expect) => { game.wait(10); } };`);
    const r3 = await run(mutantKit, ['test'], baseOpts(d));
    check(r.code === 1 && /stopped with a fault at tick 4/.test(r.out) && /fault\.ember|main\.ember:7/.test(r.out), 'test: a fault the test never looked at fails it, with tick and line');
    check(r2.code === 0, 'test: a test that expects the fault and reads game.fault passes');
    check(r3.code === 0, 'control: without that rule a test that looked away passes over a fault (the scenario notices)');
  }
  {
    const d = fresh('tests-api');
    write(path.join(d, 'game', 'main.ember'), SAVER);
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = {
  'saves and keeps': async (game, expect) => {
    game.press('a'); game.press('a');
    expect(game.get('best')).toBe(20);
    expect(game.saves[0]).toBe(20);
    await game.restart({ keepSaves: true });
    expect(game.get('best')).toBe(20);
    await game.restart();
    expect(game.get('best')).toBe(0);
  },
  'until': async (game, expect) => {
    const n = game.until((g) => g.get('n') >= 25, 100);
    expect(n).toBe(25);
    expect(game.tick).toBe(25);
    let said = '';
    try { game.until((g) => g.get('n') > 999, 10); } catch (e) { said = e.message; }
    expect(said).toContain('not true after 10 ticks');
  },
  'unknown value': async (game, expect) => {
    let said = '';
    try { game.get('nosuchglobal'); } catch (e) { said = e.message; }
    expect(said).toContain('no readable global');
    game.wait(1);
    expect(game.pixel(0, 0)).toBe(1);
    let px = '';
    try { game.pixel(200, 5); } catch (e) { px = e.message; }
    expect(px).toContain('160 x 144');
    expect(game.cost().peakPct).toBeLessThan(5);
    expect(game.log().length).toBe(0);
  },
};`);
    const r = await run(KIT, ['test'], baseOpts(d));
    check(r.code === 0 && /3 tests passed/.test(r.out), 'test API: press, get, saves, restart with and without keepSaves, until (and its limit), unknown values, pixel, cost, log (' + r.out.split('\n').filter((l) => /FAIL|expected|not/.test(l)).join(' | ').slice(0, 200) + ')');
    const sv = fresh('saves');
    write(path.join(sv, 'g.ember'), SAVER);
    const s1 = await run(KIT, ['play', 'g.ember', '--keys', 'a 1, wait 2, a 1', '--saves', 'keep', '--watch', 'best'], baseOpts(sv));
    const s2 = await run(KIT, ['play', 'g.ember', '--keys', 'wait 2', '--saves', 'keep', '--watch', 'best'], baseOpts(sv));
    check(/best=20/.test(s1.out) && /best=20/.test(s2.out), 'play --saves DIR: the save slots of one run are there in the next');
  }

  // ============================ soak ============================
  console.log('-- soak');
  async function soakScenario(kit) {
    const d = fresh('soak');
    write(path.join(d, 'dead.ember'), DEAD);
    write(path.join(d, 'frozen.ember'), FROZEN);
    const s = await run(kit, ['soak', 'dead.ember', '--runs', '4', '--ticks', '1200', '--seed', '3'], baseOpts(d));
    const m = /repeat: (node ember-kit\.mjs play dead\.ember --seed (\d+) --ticks (\d+) --keys (random:\d+:\d+))/.exec(s.out);
    let repeated = false;
    if (m) {
      const r = await run(kit, ['play', 'dead.ember', '--seed', m[2], '--ticks', m[3], '--keys', m[4]], baseOpts(d));
      repeated = r.code === 1 && new RegExp('FAULT at tick ' + m[3] + ':').test(r.out);
    }
    const fz = await run(kit, ['soak', 'frozen.ember', '--runs', '2', '--ticks', '400'], baseOpts(d));
    return { code: s.code, text: s.out, repeated, frozenText: fz.out, frozenCode: fz.code };
  }
  const sk = await soakScenario(KIT);
  check(sk.code === 1 && /[1-4] faults?/.test(sk.text) && /seed \d: fault at tick \d+: .*index out of range\s+at dead\.ember:6/.test(sk.text), 'soak: random players find the fault in a game with a bug (exit 1), with seed, tick and line');
  check(sk.repeated, 'soak: the repeat command it prints reproduces the fault at the same tick');
  check(/frozen picture/.test(sk.frozenText) && sk.frozenCode === 0, 'soak: a picture that never changes is reported (and is not by itself a failure)');
  const skM = await soakScenario(mutant('soakfault', 'if (g.fault) findings.push(', 'if (false) findings.push('));
  check(skM.code === 0, 'control: a soak that does not count faults passes the buggy game (the scenario notices)');

  // ============================ the site and the network ============================
  console.log('-- the site misbehaving, damaged downloads, offline');
  async function startPageScenario(kit) {
    const s = await serve(SITE_DIR, { hide: ['agent/manifest.json'] });
    const d = fresh('startpage');
    const r = await run(kit, ['check', path.join(G, 'lamp.ember')], { cwd: d, cache: fresh('cache'), site: s.url });
    await s.close();
    return r.code === 3 && /web page, not the kit manifest/.test(r.err);
  }
  check(await startPageScenario(KIT), 'start page: the site answering 200 with its start page for the manifest is recognised ("a web page, not the kit manifest"), exit 3');
  check(!(await startPageScenario(mutant('startpage', "if (/^\\s*</.test(text)) throw new KitError('This address answered with a web page, not the kit manifest. Is it the Ember Pocket site, and is it a version that has the agent kit?', 3);", ''))), 'control: without that test the message is another one (the scenario notices)');
  async function missingFileScenario(kit) {
    const s = await serve(SITE_DIR, { hide: ['cart_share.js'] });
    const r = await run(kit, ['link', path.join(G, 'lamp.ember')], { cwd: G, cache: fresh('cache'), site: s.url });
    await s.close();
    return r.code === 3 && /damaged or is not the file the manifest lists/.test(r.err) && !/SyntaxError|unexpected problem/.test(r.err);
  }
  check(await missingFileScenario(KIT), 'start page: a listed file that is missing (the site sends the start page) does not match its SHA-256 and is not used');
  async function damagedScenario(kit) {
    const s = await serve(SITE_DIR, { corrupt: ['cart_bundle.js'] });
    const c = fresh('cache');
    const r = await run(kit, ['check', path.join(G, 'lamp.ember')], { cwd: G, cache: c, site: s.url });
    await s.close();
    return r.code === 3 && /damaged/.test(r.err) && !fs.existsSync(path.join(c, '127.0.0.1_' + new URL(s.url).port, 'cart_bundle.js'));
  }
  check(await damagedScenario(KIT), 'damaged download: a file with one changed byte is refused, exit 3, and it is not kept in the cache');
  check(!(await damagedScenario(mutant('sha', 'sha256(buf) === want.sha256', 'true'))), 'control: without the SHA-256 check the damaged file is used (the scenario notices)');
  async function liarScenario(kit) {
    const s = await serve(SITE_DIR, { manifest: (b) => { const m = JSON.parse(b); m.files['../evil.js'] = { bytes: 1, sha256: 'a'.repeat(64) }; return JSON.stringify(m); } });
    const r = await run(kit, ['check', path.join(G, 'lamp.ember')], { cwd: G, cache: fresh('cache'), site: s.url });
    await s.close();
    return r.code === 3 && /bad entry/.test(r.err);
  }
  check(await liarScenario(KIT), 'a manifest that names "../evil.js" is refused (nothing is written outside the cache)');
  check(!(await liarScenario(mutant('liar', " || rel.startsWith('/') || rel.split('/').includes('..')", ''))), 'control: without that test a path out of the cache is accepted (the scenario notices)');
  {
    const s = await serve(SITE_DIR, { manifest: '{"format":"other"}' });
    const r = await run(KIT, ['check', path.join(G, 'lamp.ember')], { cwd: G, cache: fresh('cache'), site: s.url });
    const s2 = await serve(SITE_DIR, { manifest: '{ not json' });
    const r2 = await run(KIT, ['check', path.join(G, 'lamp.ember')], { cwd: G, cache: fresh('cache'), site: s2.url });
    await s.close(); await s2.close();
    check(r.code === 3 && /not in the expected format/.test(r.err) && r2.code === 3 && /damaged/.test(r2.err), 'a manifest of another format or one that is not JSON is refused with a plain message');
  }
  // offline: the cache of the first online run, the server down, and --offline with the server up
  {
    const c = fresh('cache');
    const d = fresh('offline');
    write(path.join(d, 'lamp.ember'), LAMP);
    const online = await run(KIT, ['play', 'lamp.ember', '--keys', 'right 5'], { cwd: d, cache: c, site: SITE });
    const s = await serve(SITE_DIR, {});
    const c2 = fresh('cache');   // the cache is kept per site address: this one belongs to the server that is about to go away
    await run(KIT, ['play', 'lamp.ember', '--keys', 'right 5'], { cwd: d, cache: c2, site: s.url });
    await s.close();   // nothing listens there any more: the connection is refused
    const down = await run(KIT, ['play', 'lamp.ember', '--keys', 'right 5'], { cwd: d, cache: c2, site: s.url });
    const strip = (t) => t.replace(/\.ember-kit[^\s,]*/g, '');
    check(online.code === 0 && online.err.includes('downloading'), 'offline: the first run downloads the engine and says what it fetches (' + (online.err.match(/downloading/g) || []).length + ' downloads)');
    const mark = live.log.length;
    const offline = await run(KIT, ['play', 'lamp.ember', '--keys', 'right 5', '--offline'], { cwd: d, cache: c, site: SITE });
    check(offline.code === 0 && strip(offline.out) === strip(online.out) && live.log.length === mark, 'offline: --offline runs from the cache with the same result and without one request to the site');
    check(down.code === 0 && strip(down.out) === strip(online.out) && /kept from the last run/.test(down.err), 'offline: a site that is down: the cache is used, with the same result, and it says so');
    const empty = await run(KIT, ['play', 'lamp.ember', '--offline'], { cwd: d, cache: fresh('cache'), site: SITE });
    check(empty.code === 3 && /Offline and nothing is kept/.test(empty.err), 'offline: with nothing in the cache it says to connect once (exit 3)');
    const mutOff = mutant('offline', 'if (!this.offline) {', 'if (true) {');
    const mark2 = live.log.length;
    await run(mutOff, ['play', 'lamp.ember', '--keys', 'right 5', '--offline'], { cwd: d, cache: c, site: SITE });
    check(live.log.length > mark2, 'control: a kit that ignores --offline asks the site (the scenario notices)');
    const warm = await run(KIT, ['play', 'lamp.ember', '--keys', 'right 5'], { cwd: d, cache: c, site: SITE });
    check(warm.code === 0 && !/downloading/.test(warm.err), 'a second online run downloads nothing again (only the small manifest is asked)');
  }
  // an old engine without ec_watch
  async function oldEngineScenario(kit) {
    const copy = fresh('oldsite');
    const sd = path.join(copy, 'site');
    fs.cpSync(SITE_DIR, sd, { recursive: true });
    const real = path.join(SITE_DIR, 'ember_console.js');
    const stub = `module.exports = async function (o) { const M = await require(${JSON.stringify(real)})(o); delete M._ec_watch; delete M._ec_watch_buffer; return M; };\n`;
    fs.writeFileSync(path.join(sd, 'ember_console.js'), stub);
    const mf = JSON.parse(fs.readFileSync(path.join(sd, 'agent', 'manifest.json'), 'utf8'));
    mf.files['ember_console.js'] = { bytes: Buffer.byteLength(stub), sha256: sha(Buffer.from(stub)) };
    fs.writeFileSync(path.join(sd, 'agent', 'manifest.json'), JSON.stringify(mf));
    const s = await serve(sd);
    const d = fresh('oldeng');
    write(path.join(d, 'g.ember'), LAMP);
    const pl = await run(kit, ['play', 'g.ember', '--keys', 'right 3', '--watch', 'px'], { cwd: d, cache: fresh('cache'), site: s.url });
    const ck = await run(kit, ['check', 'g.ember'], { cwd: d, cache: fresh('cache'), site: s.url });
    await s.close();
    return { play: pl, check: ck };
  }
  const oe = await oldEngineScenario(KIT);
  check(oe.check.code === 0 && oe.play.code === 0 && /px=\? \(This engine is too old to read game values/.test(oe.play.out), 'old engine: a module without ec_watch still plays and checks; reading values says it is too old and what to run');
  {
    const d = fresh('oldeng2');
    write(path.join(d, 'game', 'main.ember'), LAMP);
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = { 'reads': async (game, expect) => { expect(game.get('px')).toBe(76); } };`);
    const copy = fresh('oldsite2');
    const sd = path.join(copy, 'site');
    fs.cpSync(SITE_DIR, sd, { recursive: true });
    const stub = `module.exports = async function (o) { const M = await require(${JSON.stringify(path.join(SITE_DIR, 'ember_console.js'))})(o); delete M._ec_watch; delete M._ec_watch_buffer; return M; };\n`;
    fs.writeFileSync(path.join(sd, 'ember_console.js'), stub);
    const mf = JSON.parse(fs.readFileSync(path.join(sd, 'agent', 'manifest.json'), 'utf8'));
    mf.files['ember_console.js'] = { bytes: Buffer.byteLength(stub), sha256: sha(Buffer.from(stub)) };
    fs.writeFileSync(path.join(sd, 'agent', 'manifest.json'), JSON.stringify(mf));
    const s = await serve(sd);
    const r = await run(KIT, ['test'], { cwd: d, cache: fresh('cache'), site: s.url });
    const mutOld = mutant('oldengine', "if (typeof M._ec_watch !== 'function') throw", 'if (false) throw');
    const r2 = await run(mutOld, ['test'], { cwd: d, cache: fresh('cache'), site: s.url });
    await s.close();
    check(r.code === 1 && /too old to read game values/.test(r.out) && /update/.test(r.out), 'old engine: a test that reads a value fails with "too old to read game values" and the command to run');
    check(!/too old to read game values/.test(r2.out), 'control: without that message the failure is something else (the scenario notices)');
  }
  // too long for a link
  async function bigLink(kit) {
    const d = fresh('biglink');
    let noise = '';
    const r = crypto.createHash('sha256');
    for (let i = 0; i < 1400; i++) { r.update(String(i)); noise += '// ' + r.copy().digest('hex') + r.copy().digest('hex').slice(0, 20) + '\n'; }
    write(path.join(d, 'g.ember'), LAMP + noise);
    const x = await run(kit, ['link', 'g.ember'], baseOpts(d));
    return x;
  }
  const bl = await bigLink(KIT);
  check(bl.code === 1 && /too long for the web app to open|too large for a link/.test(bl.out), 'link: a game too long for a link says so and what to do instead (exit 1)');
  const blM = await bigLink(mutant('biglink', "if (tier === 'big' || url.length > Share.READ_FRAGMENT_MAX) return", 'if (false) return'));
  check(blM.code === 0, 'control: without that test a link the page cannot open is handed out (the scenario notices)');

  // ============================ update ============================
  console.log('-- update');
  {
    const d = fresh('update');
    fs.copyFileSync(KIT, path.join(d, 'ember-kit.mjs'));
    const c = fresh('cache');
    await run(path.join(d, 'ember-kit.mjs'), ['init'], { cwd: d, cache: c, site: SITE });
    fs.writeFileSync(path.join(d, '.claude', 'skills', 'ember-language', 'SKILL.md'), 'edited by the person\n');
    fs.writeFileSync(path.join(d, '.agents', 'skills', 'ember-console', 'SKILL.md'), 'old copy of a skill\n');
    const installed = JSON.parse(fs.readFileSync(path.join(d, '.ember-kit', 'installed.json'), 'utf8'));
    installed.files['.agents/skills/ember-console/SKILL.md'] = sha(Buffer.from('old copy of a skill\n'));   // as if written by an older init
    fs.writeFileSync(path.join(d, '.ember-kit', 'installed.json'), JSON.stringify(installed));
    const u = await run(path.join(d, 'ember-kit.mjs'), ['update'], { cwd: d, cache: c, site: SITE });
    check(u.code === 0 && /update: \d+ files checked/.test(u.out) && /updated \.agents\/skills\/ember-console\/SKILL\.md/.test(u.out), 'update: a skill the kit wrote and nobody changed is brought up to date');
    check(/kept \.claude\/skills\/ember-language\/SKILL\.md \(you changed it\)/.test(u.out) && fs.readFileSync(path.join(d, '.claude', 'skills', 'ember-language', 'SKILL.md'), 'utf8') === 'edited by the person\n', 'update: a skill the person changed is kept as it is, and it says so');
  }

  // ============================ MCP: the whole conversation ============================
  console.log('-- the MCP conversation');
  {
    const d = fresh('mcp');
    fs.copyFileSync(KIT, path.join(d, 'ember-kit.mjs'));
    await run(path.join(d, 'ember-kit.mjs'), ['init'], { cwd: d, cache, site: SITE });
    write(path.join(d, 'game', 'bad.ember'), BAD);
    const s = mcpSession(path.join(d, 'ember-kit.mjs'), { cwd: d, cache, site: SITE });
    const init = await s.call({ jsonrpc: '2.0', id: 1, method: 'initialize', params: { protocolVersion: '2025-06-18', capabilities: { roots: {} }, clientInfo: { name: 'test-client', version: '0' } } });
    check(init.id === 1 && init.result.protocolVersion === '2025-06-18' && init.result.serverInfo.name === 'ember' && init.result.capabilities.tools && typeof init.result.instructions === 'string', 'mcp: initialize answers with the version asked for, the server name, tools capability and instructions');
    check(init.result.instructions.length < 4096 && /^Tools to make, run and test games for the Ember Pocket/.test(init.result.instructions), 'mcp: the instructions are under 4,096 characters and begin by saying what the server is for (' + init.result.instructions.length + ')');
    s.send({ jsonrpc: '2.0', method: 'notifications/initialized' });
    s.send({ jsonrpc: '2.0', method: 'notifications/cancelled', params: { requestId: 99 } });
    const list = await s.call({ jsonrpc: '2.0', id: 2, method: 'tools/list' });
    check(s.lines.length === 2, 'mcp: notifications get no answer (two lines so far: initialize and tools/list)');
    const names = list.result.tools.map((t) => t.name);
    check(JSON.stringify(names) === JSON.stringify(['ember_check', 'ember_play', 'ember_test', 'ember_soak', 'ember_docs', 'ember_link']) && list.result.tools.every((t) => t.inputSchema.type === 'object' && t.description.length > 30 && t.description.length < 600), 'mcp: tools/list has the six tools, each with a description and an object schema');
    const ping = await s.call({ jsonrpc: '2.0', id: 3, method: 'ping' });
    check(ping.id === 3 && JSON.stringify(ping.result) === '{}', 'mcp: ping answers {}');
    const chk = await s.call({ jsonrpc: '2.0', id: 4, method: 'tools/call', params: { name: 'ember_check', arguments: { path: 'game' } } });
    check(chk.result.isError === false && /ok/.test(chk.result.content[0].text), 'mcp: ember_check of the first game is not an error');
    const chkBad = await s.call({ jsonrpc: '2.0', id: 5, method: 'tools/call', params: { name: 'ember_check', arguments: { path: 'game/bad.ember' } } });
    check(chkBad.result.isError === true && /game\/bad\.ember:4:5: unknown function 'rectt'/.test(chkBad.result.content[0].text), 'mcp: a game that does not compile is a tool result with isError and the problem, not a protocol error');
    const play = await s.call({ jsonrpc: '2.0', id: 6, method: 'tools/call', params: { name: 'ember_play', arguments: { path: 'game', keys: 'right 30, up 10', shots: '0,20,40', watch: 'px,py' } } });
    const img = play.result.content.find((c) => c.type === 'image');
    check(play.result.isError === false && play.result.content[0].type === 'text' && /watch:/.test(play.result.content[0].text) && /t40 px=\d+ py=\d+/.test(play.result.content[0].text), 'mcp: ember_play gives the report as text, with the watched values');
    const decoded = img ? pngInfo(Buffer.from(img.data, 'base64')) : null;
    check(!!img && img.mimeType === 'image/png' && decoded && decoded.w > 1000 && decoded.colours >= 3, 'mcp: ember_play gives the contact sheet as image content (base64 PNG, image/png), which decodes (' + (decoded ? decoded.w + 'x' + decoded.h : 'none') + ')');
    check(play.result.content[0].text.length < 1500, 'mcp: the text of a result is short (' + play.result.content[0].text.length + ' characters)');
    const play2 = await s.call({ jsonrpc: '2.0', id: 7, method: 'tools/call', params: { name: 'ember_play', arguments: { path: 'game', keys: 'a 1', pictures: 'none' } } });
    check(play2.result.content.length === 1, 'mcp: pictures "none" sends text only');
    const test = await s.call({ jsonrpc: '2.0', id: 8, method: 'tools/call', params: { name: 'ember_test', arguments: {} } });
    check(test.result.isError === false && /2 tests passed/.test(test.result.content[0].text), 'mcp: ember_test runs tests/*.test.mjs');
    const soak = await s.call({ jsonrpc: '2.0', id: 9, method: 'tools/call', params: { name: 'ember_soak', arguments: { path: 'game', runs: 2, ticks: 300 } } });
    check(soak.result.isError === false && /soak game\/main\.ember: 2 runs/.test(soak.result.content[0].text), 'mcp: ember_soak');
    const docs = await s.call({ jsonrpc: '2.0', id: 10, method: 'tools/call', params: { name: 'ember_docs', arguments: { query: 'beep' } } });
    check(docs.result.isError === false && /beep\(/.test(docs.result.content[0].text), 'mcp: ember_docs');
    const link = await s.call({ jsonrpc: '2.0', id: 11, method: 'tools/call', params: { name: 'ember_link', arguments: {} } });
    check(link.result.isError === false && /#share=1\./.test(link.result.content[0].text), 'mcp: ember_link with no path finds game/main.ember');
    const unknown = await s.call({ jsonrpc: '2.0', id: 12, method: 'tools/call', params: { name: 'ember_nothing', arguments: {} } });
    check(unknown.error && unknown.error.code === -32602, 'mcp: an unknown tool is the error -32602');
    const nomethod = await s.call({ jsonrpc: '2.0', id: 13, method: 'resources/list' });
    check(nomethod.error && nomethod.error.code === -32601 && nomethod.id === 13, 'mcp: an unknown method is the error -32601 with the id of the request');
    s.send('this is not json');
    await new Promise((r) => setTimeout(r, 400));
    const parseErr = JSON.parse(s.lines[s.lines.length - 1]);
    check(parseErr.error && parseErr.error.code === -32700 && parseErr.id === null, 'mcp: a line that is not JSON is -32700 with id null, and the server goes on');
    const batch = [{ jsonrpc: '2.0', id: 20, method: 'ping' }, { jsonrpc: '2.0', id: 21, method: 'ping' }];
    const before = s.lines.length;
    s.send(batch);
    await new Promise((r) => setTimeout(r, 500));
    check(s.lines.length === before + 2 && JSON.parse(s.lines[before]).id === 20 && JSON.parse(s.lines[before + 1]).id === 21, 'mcp: a batch of two requests is answered in order');
    const badArgs = await s.call({ jsonrpc: '2.0', id: 22, method: 'tools/call', params: { name: 'ember_play', arguments: { path: 'game', keys: 'jump 3' } } });
    check(badArgs.result.isError === true && /Cannot read the keys/.test(badArgs.result.content[0].text), 'mcp: wrong use of a tool (bad keys) is a result with isError and a plain message');
    const old = await s.call({ jsonrpc: '2.0', id: 23, method: 'initialize', params: { protocolVersion: '2024-11-05', capabilities: {}, clientInfo: { name: 'old', version: '0' } } });
    const future = await s.call({ jsonrpc: '2.0', id: 24, method: 'initialize', params: { protocolVersion: '2031-01-01', capabilities: {}, clientInfo: { name: 'new', version: '0' } } });
    check(old.result.protocolVersion === '2024-11-05' && future.result.protocolVersion === '2025-11-25', 'mcp: version negotiation: an older version we know is answered as asked; an unknown one gets our newest');
    await s.end();
    const notJson = s.lines.filter((l) => { try { JSON.parse(l); return false; } catch (e) { return true; } });
    check(notJson.length === 0 && s.lines.length === 19, 'mcp: every line on stdout is one JSON message (' + s.lines.length + ' lines), nothing else' + (notJson.length ? ' (not JSON: ' + JSON.stringify(notJson[0]).slice(0, 120) + ')' : ''));
    check(!/at .*\.mjs:\d+/.test(s.stderr), 'mcp: no stack trace on stderr after the whole conversation');
    const noisy = mutant('stdout', "const send = (obj) => output.write(JSON.stringify(obj) + '\\n');", "output.write('hello world\\n'); const send = (obj) => output.write(JSON.stringify(obj) + '\\n');");
    const n = mcpSession(noisy, { cwd: d, cache, site: SITE });
    await n.call({ jsonrpc: '2.0', id: 1, method: 'ping' }).catch(() => null);
    await n.end();
    check(n.lines.some((l) => { try { JSON.parse(l); return false; } catch (e) { return true; } }), 'control: a server that prints anything else on stdout is caught by the line check above');
    // closing the input ends the server
    const e = mcpSession(path.join(d, 'ember-kit.mjs'), { cwd: d, cache, site: SITE });
    await e.end();
    check(e.p.exitCode === 0, 'mcp: the server ends cleanly when the client closes its input');
    // CLAUDE_PROJECT_DIR is the folder the server works in
    const cpd = mcpSession(path.join(d, 'ember-kit.mjs'), { cwd: scratch, cache, site: SITE });
    cpd.p.kill();
  }
  {
    // the project directory comes from CLAUDE_PROJECT_DIR when the client starts the server elsewhere
    const d = fresh('mcp-cpd');
    write(path.join(d, 'game', 'main.ember'), LAMP);
    const p = spawn(process.execPath, [KIT, 'mcp'], { cwd: scratch, env: { ...process.env, CLAUDE_PROJECT_DIR: d, EMBER_KIT_CACHE: cache, EMBER_SITE: SITE }, stdio: ['pipe', 'pipe', 'pipe'] });
    let out = '';
    p.stdout.on('data', (x) => { out += x; });
    p.stdin.write(JSON.stringify({ jsonrpc: '2.0', id: 1, method: 'tools/call', params: { name: 'ember_check', arguments: { path: 'game' } } }) + '\n');
    await new Promise((r) => { const t = setInterval(() => { if (out.includes('\n')) { clearInterval(t); r(); } }, 50); });
    p.stdin.end();
    check(/ok/.test(JSON.parse(out.split('\n')[0]).result.content[0].text), 'mcp: CLAUDE_PROJECT_DIR names the folder the tools work in');
  }

  await live.close();
  console.log('agent_kit_test: ' + checks + ' checks');
  if (fails) { console.log('agent_kit_test: FAIL (' + fails + ')'); process.exit(1); }
  console.log('agent_kit_test: PASS');
})().catch((e) => { console.log('agent_kit_test: FAIL ' + (e && e.stack || e)); process.exit(1); });
