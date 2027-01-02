// node agent_kit_check.mjs : is what the agent kit reports the same as what the page does? And does its share address open, and does the kit's page stand?
//   HS=/usr/bin/chromium OUT=/some/dir [PORT=9871 DBG=9873] [ONLY=compare,link,page] [CARTS=a,b] [SHOTS=/dir] node tools/page_check/agent_kit_check.mjs [repo_root]
// It stages the site (tools/stage_console_site.sh) into OUT, serves it on 127.0.0.1, and drives the REAL page in a headless browser:
//   compare  five shipped games (a light plane, a shader, an endless block world, one of 41 files, one with music), same seed and same keys in the kit and
//            in the page's own loop with a clock that is moved by hand: the picture pixel for pixel (the page's screen look "off", on its WebGL canvas and
//            on its plain 2D canvas), the units of every tick, the number of sounds; and a game with a fault: the same message, file and line
//   link     the address of `link` opens the game in the page, and it plays
//   page     /agent/ at 390 and 1280 pixels: nothing is wider than the page, the commands are the site's own
// One line per check, exit 1 on a failure. Never the user's browser.
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { execFileSync, spawn } from 'node:child_process';
import { pathToFileURL } from 'node:url';
import { launch, sleep, endBrowser } from '../display/gl/cdp.mjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9871), DBG = +(process.env.DBG || 9873);
const SHOTS = process.env.SHOTS || path.join(OUT, 'shots');
fs.mkdirSync(SHOTS, { recursive: true });
const only = (n) => !process.env.ONLY || process.env.ONLY.split(',').includes(n);
let fails = 0, checks = 0;
const check = (c, m) => { checks++; console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) fails++; };

const run = fs.mkdtempSync(path.join(OUT, 'run-'));
const site = path.join(run, 'site');
execFileSync('bash', [path.join(root, 'tools', 'stage_console_site.sh'), root, site], { stdio: ['ignore', 'ignore', 'inherit'] });
const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.mjs': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.png': 'image/png', '.md': 'text/markdown', '.txt': 'text/plain', '.ember': 'text/plain', '.webmanifest': 'application/manifest+json', '.woff2': 'font/woff2' };
const srv = http.createServer((q, r) => {
  let f = path.join(site, decodeURIComponent(new URL(q.url, 'http://x').pathname));
  if (path.relative(site, f).startsWith('..')) { r.writeHead(404); r.end(); return; }
  if (fs.existsSync(f) && fs.statSync(f).isDirectory()) f = path.join(f, 'index.html');
  if (!fs.existsSync(f)) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  r.end(fs.readFileSync(f));
}).listen(PORT, '127.0.0.1');
const BASE = 'http://127.0.0.1:' + PORT + '/';

// ---- the kit's side, as a library ----
process.env.EMBER_KIT_CACHE = path.join(run, 'cache');
const K = await import(pathToFileURL(path.join(root, 'web', 'console', 'agent', 'ember-kit.mjs')).href);
const env = K.makeEnv({ siteUrl: BASE });
/** The kit command line in a folder of its own. */
const kit = (cwd, args) => new Promise((resolve) => {
  const p = spawn(process.execPath, [path.join(root, 'web', 'console', 'agent', 'ember-kit.mjs'), ...args], { cwd, env: { ...process.env, EMBER_SITE: BASE } });
  let out = '', err = '';
  p.stdout.on('data', (d) => { out += d; }); p.stderr.on('data', (d) => { err += d; });
  p.on('close', (code) => resolve({ code, out, err }));
});

const SEED = 43;   // the page makes its seeds odd
// the page's frames and its clock wait for __tick(); its random numbers give the seed above
const HOLD = `(function () {
  var q = [], t = 1000;
  window.requestAnimationFrame = function (f) { q.push(f); return q.length; };
  window.cancelAnimationFrame = function () {};
  Math.random = function () { return ${SEED}.5 / 0x7fffffff; };
  performance.now = function () { return t; };
  window.__frame = function (ms) { t += ms; var r = q; q = []; r.forEach(function (f) { f(t); }); };
})();`;

const B = await launch(path.join(run, 'profile'), DBG);
const ev = (e) => B.ev(e);
const evj = async (e) => JSON.parse(await B.ev('JSON.stringify(' + e + ')'));
const wait = async (expr, ms = 60000) => { for (let t = 0; t < ms; t += 50) { if (await ev('!!(' + expr + ')')) return true; await sleep(50); } return false; };

/** Plays the page's game for these frames ([{mask, n}]) in the page's own loop, one tick at a time; the units and sounds of each tick, and the picture after the last. */
async function playPage(segs, stores) {
  // a game whose worlds or big saves are read from the browser's store waits for them before its first tick
  for (let i = 0; i < 200 && await ev('EP.App.M._ec_stat(0)') === 0; i++) { await ev('__frame(1000 / 60 / 8)'); if (await ev('EP.App.M._ec_stat(0)') === 0) await sleep(20); }
  segs = segs.map((s, i) => (i ? s : { mask: s.mask, n: s.n - 1 }));   // (that was the first)
  return JSON.parse(await ev(`(async function () {
    var A = EP.App, M = A.M, CODE = { 1: ['ArrowLeft', 37], 2: ['ArrowRight', 39], 4: ['ArrowUp', 38], 8: ['ArrowDown', 40], 16: ['KeyZ', 90], 32: ['KeyX', 88], 64: ['Enter', 13] };
    var waits = 0, first = M._ec_stat(0), uneven = [], units = [M._ec_stat(1)], down = 0, stuck = 0, segs = ${JSON.stringify(segs)};
    function set(mask) { for (var b in CODE) { var on = (mask & b) !== 0, was = (down & b) !== 0; if (on !== was) { var e = new KeyboardEvent(on ? 'keydown' : 'keyup', { code: CODE[b][0], keyCode: CODE[b][1], bubbles: true, cancelable: true }); (document.getElementById('shell') || document.body).dispatchEvent(e); } } down = mask; }
    function tick() { var f = M._ec_stat(0); for (var i = 0; i < 40 && M._ec_stat(0) === f && !A.state.trapped; i++) __frame(1000 / 60 / 8); units.push(M._ec_stat(1)); if (M._ec_stat(0) !== f + 1) { stuck++; uneven.push(units.length + ':' + (M._ec_stat(0) - f)); } }
    // the browser's store answers in its own time, the kit's at once: after a tick that writes a save the next tick waits for the answer
    async function settled() { for (var i = 0; i < 400; i++) { var busy = M._ec_reg_busy ? M._ec_reg_busy() : 0; for (var s = 0; s < 16; s++) if (M._ec_blob_pending(s)) busy = 1; if (!busy && i) return; await new Promise(function (r) { setTimeout(r, 2); }); } waits++; }
    for (var j = 0; j < segs.length; j++) { set(segs[j].mask); for (var i = 0; i < segs[j].n; i++) { tick(); if (${stores}) await settled(); } }
    set(0);
    var r = A.renderer(), cs = Array.prototype.filter.call(document.querySelectorAll('canvas'), function (c) { return c.offsetParent && c.width >= 160 && c.width * 144 === c.height * 160; });
    r.invalidate(); __frame(0.001);
    var c = cs[0], k = c.width / 160, d = document.createElement('canvas'); d.width = c.width; d.height = c.height;
    var x = d.getContext('2d'); x.drawImage(c, 0, 0);
    var all = x.getImageData(0, 0, d.width, d.height).data, px = [];
    for (var y = 0; y < 144; y++) for (var q = 0; q < 160; q++) { var o = (Math.floor((y + 0.5) * k) * d.width + Math.floor((q + 0.5) * k)) * 4; px.push(all[o], all[o + 1], all[o + 2]); }
    return JSON.stringify({ waits: waits, first: first, uneven: uneven, units: units, stuck: stuck, frame: M._ec_stat(0), gl: r.isGL, scale: k, canvases: cs.length, px: btoa(String.fromCharCode.apply(null, px.slice(0, 60000))) + '|' + btoa(String.fromCharCode.apply(null, px.slice(60000))), shaders: M._ec_shader_count(), budget: M._ec_stat(5), state: { trapped: A.state.trapped, cart: A.state.cartId, errs: A.state.errCount } });
  })()`));
}
const pixels = (s) => Buffer.concat(s.split('|').map((x) => Buffer.from(x, 'base64')));

async function openPage(query, hash = '', plain2d = false) {
  await B.send('Page.resetNavigationHistory');
  const ids = [];
  const add = async (source) => { const r = await B.send('Page.addScriptToEvaluateOnNewDocument', { source }); ids.push(r.result.identifier); };
  await B.nav(BASE + 'agent/');
  await ev("localStorage.clear(); localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({ cart: 'hello', screen: 'off', floor: 0 }))");
  await add(HOLD);
  if (plain2d) await add("(function () { var g = HTMLCanvasElement.prototype.getContext; HTMLCanvasElement.prototype.getContext = function (k) { return /webgl/.test(k) ? null : g.apply(this, arguments); }; })();");
  await B.nav(BASE + 'index.html' + query + hash);
  const ok = await wait('window.EP && EP.App && EP.App.state.loaded', 90000);
  for (const identifier of ids) await B.send('Page.removeScriptToEvaluateOnNewDocument', { identifier });
  return ok;
}

/** How many values of `a` are found again in `b` in the same order (the longest common subsequence). */
function inOrder(a, b) {
  let row = new Array(b.length + 1).fill(0);
  for (const x of a) { const next = [0]; for (let j = 0; j < b.length; j++) next.push(x === b[j] ? row[j] + 1 : Math.max(row[j + 1], next[j])); row = next; }
  return row[b.length];
}

if (only('compare')) {
  const GAMES = [
    ['cinder_run', 'a light plane', 'wait 30, start 2, wait 60, a 2, wait 40, right 90, right+a 12, right 60'],
    ['kiln_stack', 'a shader', 'wait 30, a 2, wait 60, start 2, wait 60, left 20, a 2, right 40, down 30'],
    ['cairnlight', 'an endless block world', 'wait 60, a 2, wait 60, a 2, wait 120, up 60, right 20'],
    ['romis_castle', '41 files', 'wait 60, a 2, wait 60, start 2, wait 60, a 2, right 60, up 20'],
    ['sunward', 'music', 'wait 60, a 2, wait 30, start 2, wait 60, up+a 40, left 20, up 60'],
  ].filter((g) => !process.env.CARTS || process.env.CARTS.split(',').includes(g[0]));
  for (const [id, what, keys] of GAMES) {
    const dir = path.join(root, 'console', 'carts', id);
    const frames = K.keyFrames(K.parseKeys(keys));
    const segs = K.parseKeys(keys).map((s) => ({ mask: s.mask, n: s.n }));
    const g = await K.Game.boot(env, K.loadProject(dir), { seed: SEED });
    const units = [];
    for (const f of frames) { if (!g.step(f.mask, f.axes)) break; units.push(g.cost().last); }
    const mine = g.picture(1).rgb;
    for (const plain2d of id === 'cairnlight' ? [true] : [false, true]) {   // (Cairnlight asks gpu() and draws its world on the graphics chip where there is one: the kit shows what it draws without, and says so)
      const T = id + ' (' + what + (plain2d ? ', 2D canvas' : ', WebGL') + '): ';
      if (!(await openPage('?cart=' + id, '', plain2d))) { check(false, T + 'the page loads the game'); continue; }
      const p = await playPage(segs, id === 'cairnlight');
      const theirs = pixels(p.px);
      let differ = 0, most = 0;
      for (let i = 0; i < mine.length; i += 3) { const d = Math.max(Math.abs(mine[i] - theirs[i]), Math.abs(mine[i + 1] - theirs[i + 1]), Math.abs(mine[i + 2] - theirs[i + 2])); if (d) differ++; most = Math.max(most, d); }
      const colours = new Set(); for (let i = 0; i < mine.length; i += 3) colours.add(mine.slice(i, i + 3).join());
      fs.writeFileSync(path.join(SHOTS, 'units_' + id + (plain2d ? '_2d' : '') + '.json'), JSON.stringify({ kit: units, page: p.units }));
      const cost = units.findIndex((u, i) => u !== p.units[i]);
      await B.shot(path.join(SHOTS, 'page_' + id + (plain2d ? '_2d' : '') + '.png'));
      fs.writeFileSync(path.join(SHOTS, 'kit_' + id + '.png'), K.pngEncode(g.picture(3).rgb, 480, 432));
      check(p.stuck === 0 && p.state.cart === id && !p.state.trapped, T + frames.length + ' ticks one by one in the page\'s own loop (began at ' + p.first + '; ' + p.stuck + ' uneven ' + p.uneven.join(' ') + ', store ' + p.waits + '; gl ' + p.gl + ', scale ' + p.scale + ')');
      check(differ === 0 && colours.size > 3, T + 'the kit\'s picture is the page\'s, pixel for pixel (' + differ + ' of 23,040 differ, by ' + most + ' at most; ' + colours.size + ' colours)');
      // A game that saves worlds learns some ticks earlier or later that they are stored (the page's store is a real one), and what it does then moves
      // by those ticks, until both are in step again. So for Cairnlight: the same numbers in the same order, but for a few ticks; were the kit to
      // reckon differently, hardly a number would be found again. Every other game: the same number in every single tick.
      const same = cost < 0 ? units.length : inOrder(units, p.units);
      check((id === 'cairnlight' ? same >= 0.9 * units.length && Math.max(...units) === Math.max(...p.units) : cost < 0) && p.units.length === units.length && p.budget === g.budget,
        T + (cost < 0 ? 'the same units in every tick' : same + ' of ' + units.length + ' ticks cost the same number of units in the same order') + ', the same budget (' + p.budget + '; peak ' + Math.max(...units) + '; first difference at tick ' + (cost + 1) + ')');
    }
  }
}

// ---- the address of `link`, and a fault ----
const proj = path.join(run, 'game');
fs.mkdirSync(path.join(proj, 'game'), { recursive: true });
if (only('link')) {
  const made = await kit(proj, ['init']);
  check(made.code === 0, 'init makes a project');
  // a long address is not printed (nobody can copy it unharmed): it stands in a page that sends the person to the game, and --full prints it
  const plain = await kit(proj, ['link', 'game']), page = path.join(proj, '.ember-kit', 'out', 'play.html');
  const link = await kit(proj, ['link', 'game', '--full']);
  const url = (link.out.split('\n').find((l) => l.startsWith('http')) || '');
  check(url.length > 2000 && !plain.out.includes(url) && /play\.html/.test(plain.out) && fs.readFileSync(page, 'utf8').includes(url.slice(0, 200)), 'the long address (' + url.length + ' characters) is in play.html and not printed without --full');
  await B.send('Page.resetNavigationHistory');
  await B.nav(BASE + 'agent/');
  await ev('localStorage.clear()');
  await B.nav(url);
  const ok = await wait('window.EP && EP.App && EP.App.state.loaded && document.getElementById("previewBar") && !document.getElementById("previewBar").hidden', 60000);
  const st = ok ? await evj('{ errs: EP.App.state.errCount, trapped: EP.App.state.trapped, text: EP.App.session().texts, backend: EP.App.M._ec_stat(16) }') : {};
  check(ok && st.errs === 0 && !st.trapped && Object.values(st.text)[0] === fs.readFileSync(path.join(proj, 'game', 'main.ember'), 'utf8'), 'the address of `link` (' + url.length + ' characters) opens the game in the page as a preview, text unchanged, no error');
  const f0 = await ev('EP.App.M._ec_stat(0)'); await sleep(3000);
  const f1 = await ev('EP.App.M._ec_stat(0)'), kind = await ev('EP.App.M._ec_stat(16)');
  check(f1 > f0, 'and it runs there (' + (f1 - f0) + ' ticks in 3 s)');
  check(kind !== 3, 'a game opened by a link stays on the interpreter (back end ' + kind + '; 3 is compiled): the kit\'s milliseconds are reckoned for that');
  await B.shot(path.join(SHOTS, 'link.png'));

  // a fault in a part file: the same message, file and line on both sides
  fs.mkdirSync(path.join(proj, 'bad'));
  fs.writeFileSync(path.join(proj, 'bad', 'main.ember'), 'import "parts.ember";\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() { cls(1); go(); }\n');
  fs.writeFileSync(path.join(proj, 'bad', 'parts.ember'), 'global a: i64[4];\nglobal n: i64 = 0;\nfn go() {\n    n += 1;\n    if (n > 20) {\n        a[n] = 1;\n    }\n}\n');
  const play = await kit(proj, ['play', 'bad', '--ticks', '60', '--json']);
  const fault = JSON.parse(play.out).fault || {};
  const badUrl = (await kit(proj, ['link', 'bad'])).out.split('\n').find((l) => l.startsWith('http')) || '';
  await B.send('Page.resetNavigationHistory');
  await B.nav(BASE + 'agent/');
  await B.nav(badUrl);
  await wait('window.EP && EP.App && EP.App.state.trapped', 60000);
  const said = await evj('{ msg: document.getElementById("trapMsg").textContent, line: document.getElementById("trapLine").textContent, hint: document.getElementById("trapHint").textContent }');
  check(fault.message === said.msg && fault.file === 'bad/parts.ember' && /parts\.ember/.test(said.line) && new RegExp('\\b' + fault.line + '\\b').test(said.line) && fault.hint === said.hint, 'a fault in a part file: the same message, file, line and hint in the kit (' + fault.message + ' at ' + fault.file + ':' + fault.line + ') and on the page (' + said.msg + ', ' + said.line + ')');
}

// ---- the kit's own page ----
if (only('page')) {
  for (const [w, h, mobile] of [[1280, 900, false], [390, 844, true]]) {
    await B.send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: mobile ? 2 : 1, mobile });
    await B.nav(BASE + 'agent/');
    await sleep(500);
    const m = await evj('{ wide: document.documentElement.scrollWidth, high: document.documentElement.scrollHeight, small: Array.prototype.filter.call(document.querySelectorAll("p, li, label, a, button"), function (e) { return e.textContent.trim() && parseFloat(getComputedStyle(e).fontSize) < 13; }).length, cmd: document.getElementById("cmd-unix").textContent, img: Array.prototype.every.call(document.images, function (i) { return i.complete && i.naturalWidth > 0; }), taps: Array.prototype.filter.call(document.querySelectorAll("button"), function (b) { return b.getBoundingClientRect().height < 40; }).length }');
    check(m.wide <= w && m.small === 0 && m.img && (!mobile || m.taps === 0), '/agent/ at ' + w + ' pixels: nothing wider than the page (' + m.wide + '), no text under 13 pixels (' + m.small + '), pictures loaded, buttons big enough to tap');
    check(m.cmd === 'curl -fsSL ' + BASE + 'agent/ember-kit.mjs -o ember-kit.mjs && node ember-kit.mjs init --site ' + BASE, 'the command on a copy of the site names that copy (' + m.cmd.slice(0, 70) + '...)');
    await B.send('Emulation.setDeviceMetricsOverride', { width: w, height: m.high, deviceScaleFactor: mobile ? 2 : 1, mobile });
    await sleep(300);
    await B.shot(path.join(SHOTS, 'agent_page_' + w + '.png'));
  }
}

endBrowser(DBG);
srv.close();
console.log(checks + ' checks, ' + fails + ' failed');
console.log('agent_kit_check: ' + (fails ? 'FAIL' : 'PASS'));
setTimeout(() => process.exit(fails ? 1 : 0), 300);
