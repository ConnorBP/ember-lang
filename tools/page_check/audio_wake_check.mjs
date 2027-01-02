// node audio_wake_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP and checks
// that sound comes back after the page sleeps (docs/planning/plan_RETRO_CONSOLE.md 4.B.12, risk 32). Not part of
// check_console_web.sh (it needs a browser), like music_check.mjs.
//   HS=/path/to/chrome-headless-shell OUT=/some/dir [PORT=9581 DBG=9583] node tools/page_check/audio_wake_check.mjs [repo_root]
// It starts its own node http server on PORT and, per scenario, its own headless shell on remote debugging port DBG (one
// scenario per browser process: CDP lifecycle calls leave a tab hidden), keeps the profile in OUT/.profile, and prints one line
// per check (ok / FAIL); it exits 1 on a FAIL. Never the user's browser, never ports 8765-8768.
// The shell is launched WITHOUT --autoplay-policy=no-user-gesture-required (the shared cdp.mjs launch() sets it, and it would
// mask the bug), so it uses its own launch. A script added to every new document wraps AudioContext (instances, state log,
// resume and suspend counts, source starts) and EP.Audio.create (play calls, and those dropped while not running). The page's
// sound is real (the shell runs with --mute-audio); a meter right before each context's destination says what is heard, and the starts and the states are told beside it.
// STRICT mode honours resume() only inside a trusted input event (a phone's policy; headless Chrome does not show it). The
// iOS mode honours it only in touchend, click and keydown, as WebKit does (a touch pointerdown is not user activation).
//   A1  baseline: a blank click, START: 1 context running, sound starts, none dropped
//   A2  the browser suspends the context while the page is visible; one blank click brings it back
//   A3  STRICT: hide and show, then one blank click
//   A4  STRICT: hide, an external suspend, show, then one blank click
//   A5  Sound three times while the note is up: it enables sound first, then mutes, then unmutes
//   A6  Play and Hear of the Music tab as the first press after a sleep, in the open, the strict and the iOS mode and with a new context: heard, from the first note
//   A7  the context is closed: one click builds a new one
//   A8  a frozen currentTime after a return (through hide/show and through focus): the first click 1 s on builds a new one
//   A9  interrupted (simulated state): note up, no resume while it lasts, running after it ends (open) / after one click (STRICT)
//   A10 8 hide/show cycles with play in between: one context, 8 suspends, no note
//   A11 no page exception in any scenario
//   A12 an iPhone user agent with touch (renewOnReturn), in the STRICT-like iOS mode and in the open mode that matches the report
//       (running after the return, no note): hide, show, one tap: 2 contexts, the new one running, sound starts
import { defaultFlags, adoptBrowser, endBrowser } from '../display/gl/cdp.mjs';
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const HS = process.env.HS; if (!HS) throw new Error('set HS');
const PORT = +(process.env.PORT || 9581), DBG = +(process.env.DBG || 9583);
fs.mkdirSync(OUT, { recursive: true });
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const load = () => os.loadavg().map((x) => x.toFixed(1)).join(' ');

const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.wasm': 'application/wasm', '.json': 'application/json', '.md': 'text/markdown', '.png': 'image/png' };
const srv = http.createServer((q, r) => {
  let u = '/';
  try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }
  const f = path.join(root, u);
  if (!(f === root || f.startsWith(root + path.sep)) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  r.end(fs.readFileSync(f));
}).listen(PORT, '127.0.0.1');
const URL0 = 'http://127.0.0.1:' + PORT + '/web/console/index.html';

let fails = 0;
function check(cond, msg) { console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; }
const show = (o) => JSON.stringify(o);

// stop whatever still holds OUR debugging port
const stopShell = () => endBrowser(DBG);

// mode: 'open' (resume works as in Chromium), 'strict' (resume only inside a trusted pointer, mouse, click, touch or key event)
// or 'ios' (resume only inside a trusted touchend, click or keydown)
const hook = (mode) => `(function () {
  var MODE = ${JSON.stringify(mode)}, T0 = performance.now();
  window.__a = { ctxs: [], log: [], osc: 0, buf: 0, resumeCalls: 0, suspendCalls: 0, playCalls: 0, dropped: 0 };
  var Orig = window.AudioContext;
  function lg(s) { window.__a.log.push((performance.now() - T0).toFixed(0) + 'ms ' + s); }
  function ok() {
    if (MODE === 'open') return true;
    var e = window.event; if (!(e && e.isTrusted)) return false;
    return MODE === 'ios' ? /^(touchend|click|keydown)$/.test(e.type) : /^(pointer|mouse|click|touch|key)/.test(e.type);
  }
  function W(opts) {
    var c = new Orig(opts), i = window.__a.ctxs.length; window.__a.ctxs.push(c); lg('ctx#' + i + ' created state=' + c.state);
    c.addEventListener('statechange', function () { lg('ctx#' + i + ' statechange -> ' + c.state); });
    var r = c.resume.bind(c);
    c.resume = function () { window.__a.resumeCalls++; lg('ctx#' + i + ' resume() (state ' + c.state + ')'); if (!ok()) { lg('  ' + MODE + ': resume() ignored'); return Promise.resolve(); } return r(); };
    var s = c.suspend.bind(c); c.suspend = function () { window.__a.suspendCalls++; lg('ctx#' + i + ' suspend()'); return s(); };
    return c;
  }
  W.prototype = Orig.prototype; Object.defineProperty(W, 'name', { value: 'AudioContext' }); window.AudioContext = W;
  // a meter right before the loudspeaker: whatever goes to a context's destination goes through an analyser too. __level(ms): the loudest moment of the next ms, over all contexts
  var con = AudioNode.prototype.connect; AudioNode.prototype.connect = function (to) {
    if (to instanceof AudioDestinationNode && !(this instanceof AnalyserNode && this.__meter)) { var c = to.context; if (!c.__meter) { c.__meter = c.createAnalyser(); c.__meter.fftSize = 2048; c.__meter.__meter = true; } con.call(this, c.__meter); }
    return con.apply(this, arguments);
  };
  window.__level = function (ms) { return new Promise(function (done) { var t0 = performance.now(), top = 0, loud = 0, n = 0, b = new Float32Array(2048);
    (function look() { window.__a.ctxs.forEach(function (c) { if (!c.__meter || c.state !== 'running') return; c.__meter.getFloatTimeDomainData(b); var m = 0; for (var i = 0; i < b.length; i++) m = Math.max(m, Math.abs(b[i])); top = Math.max(top, m); if (m > 0.005) loud++; n++; });
      if (performance.now() - t0 < ms) setTimeout(look, 25); else done({ top: Math.round(top * 1e4) / 1e4, loud: loud, of: n }); })(); }); };
  var os = OscillatorNode.prototype.start; OscillatorNode.prototype.start = function () { window.__a.osc++; return os.apply(this, arguments); };
  var bs = AudioBufferSourceNode.prototype.start; AudioBufferSourceNode.prototype.start = function () { window.__a.buf++; return bs.apply(this, arguments); };
  var _ep; Object.defineProperty(window, 'EP', { configurable: true, get: function () { return _ep; }, set: function (v) { if (_ep === v) return; _ep = v; var _au = v.Audio;
    Object.defineProperty(v, 'Audio', { configurable: true, get: function () { return _au; }, set: function (a) { _au = a && a.create ? Object.assign({}, a, { create: function (o) { var r = a.create(o); var p = r.play;
      r.play = function (ev) { if (ev && ev.length) { window.__a.playCalls++; if (!r.running()) window.__a.dropped++; } return p.apply(this, arguments); }; return r; } }) : a; } }); } });
})();`;

async function connect(wsUrl) {
  const ws = new WebSocket(wsUrl); await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
  let id = 0; const pend = new Map(); const events = [];
  ws.onmessage = (m) => { const d = JSON.parse(m.data); if (d.id && pend.has(d.id)) { pend.get(d.id)(d); pend.delete(d.id); } else if (d.method) events.push(d); };
  const send = (method, params = {}) => new Promise((r) => { const i = ++id; pend.set(i, r); ws.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (expr) => { const r = await send('Runtime.evaluate', { expression: expr, awaitPromise: true, returnByValue: true }); if (r.result && r.result.exceptionDetails) throw new Error('eval: ' + JSON.stringify(r.result.exceptionDetails).slice(0, 300)); return r.result && r.result.result ? r.result.result.value : undefined; };
  return { send, ev, events, ws };
}

const exceptions = [];
// one scenario, one browser process: fn(h) gets the helpers; a throw is a FAIL
async function scenario(id, opts, fn) {
  if (process.env.ONLY && !new RegExp(process.env.ONLY).test(id)) return;
  await stopShell();
  fs.mkdirSync(OUT, { recursive: true }); const prof = fs.mkdtempSync(path.join(OUT, '.profile-'));
  const proc = spawn(HS, ['--remote-debugging-port=' + DBG, '--user-data-dir=' + prof, '--no-first-run', '--window-size=900,1100', '--mute-audio', ...defaultFlags(), 'about:blank'], { stdio: 'ignore' });
  adoptBrowser(DBG, proc);
  process.once('exit', () => { try { process.kill(proc.pid, 'SIGKILL'); } catch (e) { /* gone */ } });
  let c = null;
  try {
    let tabs = null;
    for (let i = 0; i < 600 && !tabs; i++) { await sleep(100); try { tabs = await (await fetch('http://127.0.0.1:' + DBG + '/json/list')).json(); } catch (e) { /* not up yet */ } }
    c = await connect(tabs.find((t) => t.type === 'page').webSocketDebuggerUrl);
    await c.send('Page.enable'); await c.send('Runtime.enable');
    await c.send('Emulation.setDeviceMetricsOverride', { width: 900, height: 1100, deviceScaleFactor: 1, mobile: false });
    if (opts.ua) {
      await c.send('Emulation.setUserAgentOverride', { userAgent: opts.ua, platform: opts.platform || 'iPhone' });
      await c.send('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 5 });
    }
    await c.send('Page.addScriptToEvaluateOnNewDocument', { source: hook(opts.mode || 'open') });
    const nav = async () => {
      await c.send('Page.navigate', { url: URL0 });
      for (let i = 0; i < 150; i++) { try { if (await c.ev('document.readyState === "complete" && !!(window.EP && EP.App && EP.App.state && EP.App.state.loaded)')) break; } catch (e) { /* loading */ } await sleep(100); }
      await c.ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
    };
    const waitExpr = async (expr, ms = 5000) => {
      for (let t = 0; t < ms; t += 50) {
        try { if (await c.ev('!!(' + expr + ')')) return true; } catch (e) { /* loading */ }
        await sleep(50);
      }
      return false;
    };
    const waitSnap = async (pred, ms = 5000) => {
      let s = await snap();
      for (let t = 0; t < ms && !pred(s); t += 50) { await sleep(50); s = await snap(); }
      return s;
    };
    const flush = () => c.ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
    const snap = () => c.ev(`(function () { var a = window.__a; return { n: a.ctxs.length, st: a.ctxs.map(function (x) { return x.state; }).join(','), last: a.ctxs.length ? a.ctxs[a.ctxs.length - 1].state : 'none', note: !document.getElementById('soundNote').hidden, starts: a.osc + a.buf, playCalls: a.playCalls, dropped: a.dropped, suspends: a.suspendCalls, label: document.getElementById('btnSound').textContent, pressed: document.getElementById('btnSound').getAttribute('aria-pressed') }; })()`);
    const key = async (k, code) => { const base = { key: k, code: k, windowsVirtualKeyCode: code, nativeVirtualKeyCode: code }; await c.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', ...base }); await sleep(90); await c.send('Input.dispatchKeyEvent', { type: 'keyUp', ...base }); await sleep(100); };
    // LAST EMBER only makes sound on game events: for 2 s press the game keys as a player would; returns the deltas
    const PROBE = [['z', 90], ['x', 88], ['Enter', 13], ['ArrowLeft', 37], ['ArrowRight', 39]];
    const rate = async () => { const a = await snap(), level = c.ev('window.__level(2000)'); const t0 = Date.now(); let i = 0; while (Date.now() - t0 < 2000) { const [k, cd] = PROBE[i++ % PROBE.length]; await key(k, cd); await sleep(150); } const b = await snap(); const l = await level; return { heard: l.loud >= 3 && l.top > 0.01, top: l.top, st: b.st, n: b.n, note: b.note, starts: b.starts - a.starts, dropped: b.dropped - a.dropped }; };
    const click = async (x = 880, y = 6) => { await c.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y }); await c.send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 }); await c.send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 }); await sleep(300); };
    const tap = async (x = 880, y = 6) => { await c.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ x, y }] }); await sleep(60); await c.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] }); await sleep(300); };
    const clickEl = async (sel) => { const r = await c.ev(`(function () { var e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; e.scrollIntoView({ block: 'center' }); var b = e.getBoundingClientRect(); return { x: b.left + b.width / 2, y: b.top + b.height / 2 }; })()`); if (!r) throw new Error('no element ' + sel); await click(r.x, r.y); };
    const startGame = async () => {
      const t0 = await c.ev('EP.App.M._ec_stat(0)');
      await key('Enter', 13);
      await waitExpr('EP.App.state.loaded && EP.App.M._ec_stat(0) >= ' + (t0 + 4), 5000);
      await flush();
      const t1 = await c.ev('EP.App.M._ec_stat(0)');
      await key('Enter', 13);
      await waitExpr('EP.App.state.loaded && EP.App.M._ec_stat(0) >= ' + (t1 + 4), 5000);
      await flush();
    };
    const setHidden = (h) => c.ev(`Object.defineProperty(document, 'hidden', { configurable: true, get: function () { return ${h}; } }); Object.defineProperty(document, 'visibilityState', { configurable: true, get: function () { return ${h ? "'hidden'" : "'visible'"}; } }); document.dispatchEvent(new Event('visibilitychange')); 1`);
    // the browser suspends the context (not the page): the prototype's own suspend, so the page's wrapper counts nothing
    const suspendExt = async () => { await c.ev('Object.getPrototypeOf(window.__a.ctxs[0]).suspend.call(window.__a.ctxs[0]).then(function () { return 1; })'); await waitSnap((s) => s.last === 'suspended', 3000); };
    const logs = async () => (await c.ev('window.__a.log.join("\\n    ")'));
    const h = { c, nav, snap, waitSnap, waitExpr, flush, key, rate, click, tap, clickEl, startGame, setHidden, suspendExt, logs, sleep, ctx: (i) => `window.__a.ctxs[${i}]` };
    try { await fn(h); } catch (e) { check(false, id + ' threw ' + String(e && e.stack || e).slice(0, 300)); try { console.log('     log:\n    ' + await logs()); } catch (e2) { /* page gone */ } }
    for (const e of c.events) if (e.method === 'Runtime.exceptionThrown') exceptions.push(id + ': ' + JSON.stringify(e.params.exceptionDetails).slice(0, 200));
  } catch (e) {
    check(false, id + ' setup failed ' + String(e && e.message).slice(0, 200));
  } finally {
    try { if (c) c.ws.close(); } catch (e) { /* closed */ }
    try { proc.kill('SIGTERM'); } catch (e) { /* gone */ }
    await stopShell();
  }
}

console.log('audio_wake_check: load ' + load());
const IPHONE = 'Mozilla/5.0 (iPhone; CPU iPhone OS 17_6 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.6 Mobile/15E148 Safari/604.1';

await scenario('A1', {}, async (h) => {
  await h.nav(); await h.click(); await h.startGame(); const r = await h.rate(); const s = await h.snap();
  check(s.n === 1 && s.last === 'running' && !s.note && r.starts > 0 && r.heard && r.dropped === 0, 'A1 baseline: 1 context running, starts ' + r.starts + ', dropped ' + r.dropped + ' ' + show(s));
});

await scenario('A2', {}, async (h) => {
  await h.nav(); await h.click(); await h.startGame(); await h.suspendExt(); const a = await h.snap();
  check(a.last === 'suspended' && a.note, 'A2 the browser suspends it: suspended, note up ' + show({ st: a.st, note: a.note }));
  await h.click(); const b = await h.waitSnap((s) => s.last === 'running' && !s.note, 5000);
  check(b.last === 'running' && !b.note, 'A2 one blank click: running, note hidden ' + show({ st: b.st, note: b.note }));
  const r = await h.rate(); check(r.starts > 0 && r.heard && r.dropped === 0, 'A2 then sound starts ' + r.starts + ', dropped ' + r.dropped);
});

await scenario('A3', { mode: 'strict' }, async (h) => {
  await h.nav(); await h.click(); await h.startGame();
  await h.setHidden(true); await h.waitSnap((s) => s.last === 'suspended', 3000);
  const l0 = await h.c.ev('window.__a.log.length');
  await h.setHidden(false); await h.waitExpr('window.__a.log.length > ' + l0, 3000); await h.flush();
  const a = await h.waitSnap((s) => s.last === 'suspended' && s.note, 1000);
  check(a.last === 'suspended' && a.note, 'A3 STRICT hide and show: suspended, note up ' + show({ st: a.st, note: a.note }));
  await h.click(); const b = await h.waitSnap((s) => s.last === 'running' && !s.note, 5000);
  check(b.last === 'running' && !b.note, 'A3 one blank click: running, note hidden ' + show({ st: b.st, note: b.note }));
  const r = await h.rate(); check(r.starts > 0 && r.heard, 'A3 then sound starts ' + r.starts + ', dropped ' + r.dropped);
});

await scenario('A4', { mode: 'strict' }, async (h) => {
  await h.nav(); await h.click(); await h.startGame();
  await h.setHidden(true); await h.waitSnap((s) => s.last === 'suspended', 3000); await h.suspendExt();
  const l0 = await h.c.ev('window.__a.log.length');
  await h.setHidden(false); await h.waitExpr('window.__a.log.length > ' + l0, 3000); await h.flush();
  const a = await h.waitSnap((s) => s.last === 'suspended' && s.note, 1000);
  check(a.last === 'suspended' && a.note, 'A4 STRICT hide, external suspend, show: suspended, note up ' + show({ st: a.st, note: a.note }));
  await h.click(); const b = await h.waitSnap((s) => s.last === 'running' && !s.note, 5000);
  check(b.last === 'running' && !b.note, 'A4 one blank click: running, note hidden ' + show({ st: b.st, note: b.note }));
  const r = await h.rate(); check(r.starts > 0 && r.heard, 'A4 then sound starts ' + r.starts + ', dropped ' + r.dropped);
});

await scenario('A5', {}, async (h) => {
  await h.nav(); await h.click(); await h.startGame(); await h.clickEl('#btnFx'); await h.waitExpr("!!document.querySelector('.dlg-screen')", 3000); await h.suspendExt(); const a = await h.snap();   // Sound stands in the panel of the device's own button
  check(a.last === 'suspended' && a.note, 'A5 suspended, note up');
  const seen = [];
  await h.clickEl('#btnSound'); seen.push(await h.waitSnap((s) => s.last === 'running' && !s.note, 5000));
  await h.clickEl('#btnSound'); seen.push(await h.waitSnap((s) => s.label === 'Sound is off', 5000));
  await h.clickEl('#btnSound'); seen.push(await h.waitSnap((s) => s.label === 'Sound is on', 5000));
  const [s1, s2, s3] = seen;
  check(s1.last === 'running' && s1.label === 'Sound is on' && s1.pressed === 'false' && !s1.note, 'A5 Sound click 1 enables: running, "Sound is on" ' + show({ st: s1.st, label: s1.label, pressed: s1.pressed, note: s1.note }));
  check(s2.label === 'Sound is off' && s2.pressed === 'true' && !s2.note, 'A5 Sound click 2 mutes: "Sound is off", note hidden ' + show({ label: s2.label, pressed: s2.pressed, note: s2.note }));
  check(s3.label === 'Sound is on' && s3.pressed === 'false' && !s3.note, 'A5 Sound click 3 unmutes: "Sound is on" ' + show({ label: s3.label, pressed: s3.pressed, note: s3.note }));
});

// A tune of the Music tab as the first press after the page slept: what one HEARS is judged (the level before the loudspeaker), not what was started, and nothing of its
// beginning may be lost. 'Hear' in the list of a game's tunes, 'Play' in the desk of a new one. The game itself has no sound here, or its own would be taken for the tune's.
// renew: the iPhone's way, where the first press after the return builds a new context and the old one is silent.
const SILENT = '@on_tick fn tick() { cls(1); }\n', theirs = path.join(root, 'console', 'carts', 'ridge_run');
const TUNE = fs.readdirSync(theirs).sort().map((f) => (/r"""(tune [a-z][\s\S]*?)"""/.exec(f.endsWith('.ember') ? fs.readFileSync(path.join(theirs, f), 'utf8') : '') || [])[1]).filter(Boolean)[0];      // a tune as a game has it
const WITH_TUNE = SILENT + 'fn theirs() {\n    music(r"""' + TUNE + '""");\n}\n';
for (const [mode, renew] of [['open', false], ['strict', false], ['ios', false], ['ios', true], ['open', true]]) for (const word of ['Play', 'Hear']) {
  await scenario('A6', Object.assign({ mode }, renew ? { ua: IPHONE } : {}), async (h) => {
    const T = 'A6 ' + mode + (renew ? ', a new context' : '') + ', ' + word + ': ', go = (x, y) => (renew ? h.tap(x, y) : h.click(x, y));
    await h.nav(); await go(); await h.c.ev(`EP.App.editor().replaceAll(${JSON.stringify(word === 'Hear' ? WITH_TUNE : SILENT)}, { notify: true, kind: 'cmd' })`); await h.waitExpr("EP.App.state.errCount === 0 && document.getElementById('statusChip').dataset.state === 'LIVE'", 8000); await h.sleep(600); await h.c.ev("EP.App.compile('reset')");
    await h.clickEl('#tabMusic'); await h.waitExpr("!!document.querySelector('#musicBody button')", 20000);
    if (word === 'Play') await h.c.ev("Array.prototype.filter.call(document.querySelectorAll('#musicBody button'), function (x) { return x.textContent === 'Write a tune' && x.getClientRects().length; }).forEach(function (x) { x.click(); })");
    await h.sleep(300);
    if (renew) { await h.setHidden(true); await h.waitSnap((x) => x.last === 'suspended', 3000); await h.setHidden(false); await h.sleep(300); } else await h.suspendExt();
    const quiet = await h.c.ev('window.__level(500)');
    // the button as a person finds it: on the screen, with nothing over it
    const where = () => h.c.ev(`(function () { var b = Array.prototype.filter.call(document.querySelectorAll(${JSON.stringify(word === 'Hear' ? '#musicBody .mk-hear' : '#musicBody .mk-play')}), function (x) { return x.getClientRects().length; })[0]; if (!b) return null; b.scrollIntoView({ block: 'center' }); var r = b.getBoundingClientRect(), at = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2); return { x: r.left + r.width / 2, y: r.top + r.height / 2, on: !b.disabled && !!at && (at === b || b.contains(at)), t: ((b.textContent || '').trim() || b.getAttribute('aria-label') || '') }; })()`);
    const pb = await where(); check(!!pb && pb.on && pb.x > 0, T + 'the button is on the screen ' + show(pb));
    const s0 = await h.snap(); await go(pb.x, pb.y); await h.waitSnap((x) => x.last === 'running', 8000);
    let heard = { top: 0, loud: 0, of: 0 }; const t6 = Date.now(); for (let k = 0; k < 8 && heard.loud < 5; k++) heard = await h.c.ev('window.__level(1200)');
    const s1 = await h.snap(), panel = await h.c.ev("(document.querySelector('#musicBody .mk-sound') || {}).textContent || ''");
    console.log('     ' + T + 'heard after at most ' + (Date.now() - t6) + ' ms');
    check(s1.last === 'running' && panel === '' && quiet.loud === 0 && heard.loud >= 5 && heard.top > 0.02 && s1.dropped === s0.dropped, T + 'as the first press after the sleep it is heard, from its first note ' + show({ st: s1.st, panel, quiet, heard, starts: s1.starts - s0.starts, dropped: s1.dropped - s0.dropped }));
    // the control: pressed again, it stops, and the meter falls to nothing
    const sb = await where(); await go(sb.x, sb.y); await h.sleep(1200); const after = await h.c.ev('window.__level(500)'); check(after.top < heard.top / 10, T + 'control: stopped, the meter is down ' + show(after));
  });
}

await scenario('A7', {}, async (h) => {
  await h.nav(); await h.click(); await h.startGame(); await h.c.ev(h.ctx(0) + '.close().then(function () { return 1; })');
  const a = await h.waitSnap((s) => s.last === 'closed' && s.note, 5000);
  check(a.last === 'closed' && a.note, 'A7 closed: note up ' + show({ st: a.st, note: a.note }));
  await h.click(); const b = await h.waitSnap((s) => s.n === 2 && s.last === 'running' && !s.note, 5000); const r = await h.rate();
  check(b.n === 2 && b.last === 'running' && !b.note && r.starts > 0 && r.heard, 'A7 one click: 2 contexts, the new one running, starts ' + r.starts + ' ' + show({ n: b.n, st: b.st }));
});

for (const how of ['hide/show', 'focus']) {
  await scenario('A8', {}, async (h) => {
    await h.nav(); await h.click(); await h.startGame();
    await h.c.ev(`(function () { var x = ${h.ctx(0)}; var f = x.currentTime; Object.defineProperty(x, 'currentTime', { configurable: true, get: function () { return f; } }); return f; })()`);
    if (how === 'focus') await h.c.ev(`window.dispatchEvent(new Event('focus')); 1`); else { await h.setHidden(true); await h.sleep(300); await h.setHidden(false); }
    // app.js shouldRenewContext() requires dt >= 1000 ms before treating a frozen currentTime as stuck
    await h.sleep(1300); const a = await h.snap();
    check(a.n === 1 && a.last === 'running', 'A8 ' + how + ': back, frozen clock, running, no new context before a gesture ' + show({ n: a.n, st: a.st }));
    await h.click(); const b = await h.waitSnap((s) => s.n === 2 && s.last === 'running', 5000);
    check(b.n === 2 && b.last === 'running', 'A8 ' + how + ': one click 1 s on builds a new context, running ' + show({ n: b.n, st: b.st }));
  });
}

for (const mode of ['open', 'strict']) {
  await scenario('A9', { mode }, async (h) => {
    await h.nav(); await h.click(); await h.startGame();
    await h.c.ev(`(function () { var x = ${h.ctx(0)}; var g = Object.getOwnPropertyDescriptor(BaseAudioContext.prototype, 'state').get; window.__fake = 'interrupted';
      Object.defineProperty(x, 'state', { configurable: true, get: function () { return window.__fake || g.call(x); } });
      var r = x.resume; x.resume = function () { if (window.__fake === 'interrupted') return Promise.reject(new DOMException('interrupted', 'InvalidStateError')); return r.apply(x, arguments); };
      x.dispatchEvent(new Event('statechange')); return 1; })()`);
    await h.sleep(200); const a = await h.waitSnap((s) => s.last === 'interrupted' && s.note, 5000);
    check(a.last === 'interrupted' && a.note, 'A9 ' + mode + ': interrupted, note up ' + show({ st: a.st, note: a.note }));
    await h.click(); const b = await h.snap();
    check(b.last === 'interrupted' && b.note, 'A9 ' + mode + ': a click during the interruption changes nothing');
    await h.c.ev(`${h.ctx(0)}.suspend().then(function () { return 1; })`); await h.waitSnap((s) => s.last === 'interrupted', 1000);
    await h.c.ev(`window.__fake = null; ${h.ctx(0)}.dispatchEvent(new Event('statechange')); 1`);
    const d = await h.waitSnap((s) => mode === 'open' ? (s.last === 'running' && !s.note) : (s.last === 'suspended' && s.note), 5000);
    if (mode === 'open') check(d.last === 'running' && !d.note, 'A9 open: running after the interruption ends, no click ' + show({ st: d.st, note: d.note }));
    else {
      check(d.last === 'suspended' && d.note, 'A9 strict: still suspended after it ends, note up');
      await h.click(); const e = await h.waitSnap((s) => s.last === 'running' && !s.note, 5000);
      check(e.last === 'running' && !e.note, 'A9 strict: running after one click ' + show({ st: e.st, note: e.note }));
    }
  });
}

await scenario('A10', {}, async (h) => {
  await h.nav(); await h.click(); await h.startGame();
  for (let k = 0; k < 8; k++) { await h.setHidden(true); await h.sleep(250); await h.setHidden(false); await h.sleep(100); await h.rate(); }
  const s = await h.snap();
  check(s.n === 1 && s.suspends === 8 && !s.note && s.last === 'running' && s.starts > 0, 'A10 8 hide/show cycles: 1 context, suspends ' + s.suspends + ', note hidden, starts ' + s.starts + ' ' + show({ st: s.st }));
});

// the phone reports, in two shapes: STRICT-like ('ios': the context is left suspended, the note is up) and the one the user
// saw (open: the context says running after the return, no note, and only a new context helps)
for (const mode of ['ios', 'open']) {
  await scenario('A12', { mode, ua: IPHONE }, async (h) => {
    const T = 'A12 ' + mode + ' ';
    await h.nav();
    const ua = await h.c.ev('navigator.userAgent'); check(/iPhone/.test(ua), T + 'the page sees the iPhone user agent');
    await h.tap(); await h.startGame(); const a = await h.snap();
    check(a.n === 1 && a.last === 'running' && !a.note, T + 'first tap: 1 context running ' + show({ st: a.st, note: a.note }));
    await h.setHidden(true); await h.waitSnap((s) => s.last === 'suspended', 3000);
    const l0 = await h.c.ev('window.__a.log.length');
    await h.setHidden(false);
    let b;
    if (mode === 'ios') { await h.waitExpr('window.__a.log.length > ' + l0, 3000); await h.flush(); b = await h.waitSnap((s) => s.last === 'suspended', 1000); }
    else b = await h.waitSnap((s) => s.last === 'running' && !s.note, 3000);
    if (mode === 'ios') check(b.n === 1 && b.last === 'suspended', T + 'hide and show: still 1 context, suspended (resume outside a touch is refused) ' + show({ st: b.st, note: b.note }));
    else check(b.n === 1 && b.last === 'running' && !b.note, T + 'hide and show: 1 context, running, no note (the report) ' + show({ st: b.st, note: b.note }));
    await h.tap(); const c2 = await h.waitSnap((s) => s.n === 2 && s.last === 'running' && !s.note, 5000); const r = await h.rate();
    check(c2.n === 2 && c2.last === 'running' && !c2.note && r.starts > 0 && r.heard, T + 'one tap: 2 contexts, the new one running, starts ' + r.starts + ' ' + show({ n: c2.n, st: c2.st, note: c2.note }));
  });
}

check(exceptions.length === 0, 'A11 no page exceptions' + (exceptions.length ? ': ' + exceptions.slice(0, 3).join(' | ') : ''));
console.log('audio_wake_check: ' + (fails ? 'FAIL (' + fails + ')' : 'PASS') + ', load ' + load());
srv.close();
await stopShell();
process.exit(fails ? 1 : 0);
