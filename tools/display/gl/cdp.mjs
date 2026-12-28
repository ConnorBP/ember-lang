// Minimal CDP driver for chrome-headless-shell: open a page, set localStorage, press keys, screenshot, evaluate.
// usage: node cdp.mjs <scenario.json>   (scenario: { origin, port, steps: [...] }, see run.mjs)
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

const HS = process.env.HS;

// Every browser this process started is ended by its process number when the process ends, however it ends (normal exit, an exception,
// Ctrl-C or a TERM): a check that fails or is stopped must not leave a browser running.
const started = new Set();
const byPort = new Map();   // the debugging port -> the browser this process started on it last
export function adoptBrowser(port, p) { byPort.set(port, p); }   // a browser a check started with a spawn of its own
// ends the browser this process started on that port, by its process number, and waits until it is gone (never by a name or a command line: other work runs the same program)
export async function endBrowser(port) {
  const p = byPort.get(port); if (!p) return;
  byPort.delete(port);
  const gone = () => p.exitCode !== null || p.signalCode !== null;
  for (const [sig, ms] of [['SIGTERM', 5000], ['SIGKILL', 5000]]) {
    if (gone()) return;
    try { process.kill(p.pid, sig); } catch (e) { return; }
    for (let t = 0; t < ms && !gone(); t += 50) await new Promise((r) => setTimeout(r, 50));
  }
}
function endBrowsers() { for (const pid of started) { try { process.kill(pid, 'SIGKILL'); } catch (e) { /* already gone */ } } started.clear(); }
process.on('exit', endBrowsers);
for (const sig of ['SIGINT', 'SIGTERM', 'SIGHUP']) process.on(sig, () => { endBrowsers(); process.exit(128); });
process.on('uncaughtException', (e) => { console.error(e); endBrowsers(); process.exit(1); });
process.on('unhandledRejection', (e) => { console.error(e); endBrowsers(); process.exit(1); });
// A full Chrome or Chromium (not chrome-headless-shell) is started headless, and on CI (CI=true) without the sandbox and the shared-memory
// folder a container runner lacks. Switches a caller passes in extra come after these and win.
// Switching touch emulation off (Emulation.setTouchEmulationEnabled enabled:false) takes the mouse away again in Chromium headless: hover: none and
// pointer: fine false although the browser was started with them (--blink-settings above), and Emulation.setEmulatedMedia cannot give them back
// (it knows no pointer or hover feature). A desktop page asks matchMedia('(hover: hover)') before it opens a card on hover, so after such a switch
// the plain queries of a mouse are answered true by a script that runs in every new document (and is removed when touch is switched on).
const MOUSE_SHIM = `(function () {
  var mm = window.matchMedia.bind(window), plain = /^\\s*\\((any-)?(hover: hover|pointer: fine)\\)\\s*$/;
  window.matchMedia = function (q) {
    if (!plain.test(String(q))) return mm(q);
    return { matches: true, media: String(q), onchange: null, addEventListener: function () {}, removeEventListener: function () {}, addListener: function () {}, removeListener: function () {}, dispatchEvent: function () { return false; } };
  };
})();`;
export function defaultFlags() {
  // (the checks that need a mouse, hover and a pointer: fine, run on chrome-headless-shell: headless=new loses the hover when touch emulation is switched off)
  const flags = ['--blink-settings=primaryHoverType=2,availableHoverTypes=2,primaryPointerType=4,availablePointerTypes=4'];
  if (!/headless-shell/.test(HS || '')) flags.push('--headless=new');
  // a page the browser takes for hidden or covered stops its frames and slows its timers (a game 'at frame 0', no presented frames to measure)
  flags.push('--disable-backgrounding-occluded-windows', '--disable-renderer-backgrounding', '--disable-background-timer-throttling');
  // (the software renderer is asked for by name: a newer Chrome gives a machine without a graphics chip no WebGL by itself, and the page's screen is then another canvas)
  if (process.env.CI === 'true') flags.push('--no-sandbox', '--disable-dev-shm-usage', '--disable-gpu-sandbox', '--use-angle=swiftshader', '--enable-unsafe-swiftshader');
  return flags;
}
// extra: more command-line switches, e.g. ['--force-device-scale-factor=3'] for a real (not emulated) device pixel ratio, or
// ['--autoplay-policy=user-gesture-required'] (it comes last, so it wins) for a page that must wait for a click before it can make sound
export async function launch(dir, port, extra = []) {
  // a fresh profile each time, beside the last one: the browser before may still be writing into its own (nothing is taken away here)
  fs.mkdirSync(path.dirname(dir), { recursive: true }); dir = fs.mkdtempSync(dir + '-');
  const p = spawn(HS, ['--remote-debugging-port=' + port, '--user-data-dir=' + dir, '--no-first-run', '--window-size=900,1100',
    '--autoplay-policy=no-user-gesture-required', '--mute-audio', ...defaultFlags(), ...extra, 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
  started.add(p.pid); byPort.set(port, p); p.on('exit', () => started.delete(p.pid));
  let said = ''; p.stderr.on('data', (d) => { said = (said + d).slice(-2000); });   // Chrome logs every console message to stderr; an unread pipe fills and blocks the browser (its last words are kept for the error below)
  let ver = null;
  // a minute: the first start of four browsers at once on a fresh machine takes longer than the ten seconds this waited before
  for (let i = 0; i < 600 && !ver && p.exitCode === null; i++) {
    await new Promise((r) => setTimeout(r, 100));
    try { ver = await (await fetch('http://127.0.0.1:' + port + '/json/version')).json(); } catch (e) { /* not yet */ }
  }
  if (!ver) throw new Error('the browser did not start (' + (p.exitCode === null ? 'no answer in 60 s' : 'it ended with ' + p.exitCode) + '): ' + said.trim().split('\n').slice(-4).join(' | '));
  const tabs = await (await fetch('http://127.0.0.1:' + port + '/json/list')).json();
  const page = tabs.find((t) => t.type === 'page');
  const ws = new WebSocket(page.webSocketDebuggerUrl);
  await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
  let id = 0; const pend = new Map(); const events = [];
  ws.onmessage = (m) => { const d = JSON.parse(m.data); if (d.id && pend.has(d.id)) { pend.get(d.id)(d); pend.delete(d.id); } else if (d.method) events.push(d); };
  const ANSWER_ENV = +process.env.CDP_ANSWER_MS;
  const ANSWER_MS = Number.isFinite(ANSWER_ENV) && ANSWER_ENV > 0 && ANSWER_ENV <= 2147483647 ? ANSWER_ENV : 300000;
  let send = (method, params = {}) => new Promise((r, j) => {
    const i = ++id, timer = setTimeout(() => { pend.delete(i); j(new Error(method + ' got no answer in ' + ANSWER_MS / 1000 + ' s (1-minute load ' + os.loadavg()[0].toFixed(1) + ')')); }, ANSWER_MS);
    pend.set(i, (d) => { clearTimeout(timer); r(d); });
    ws.send(JSON.stringify({ id: i, method, params }));
  });
  // a switch of touch emulation: off when it was never on does nothing; off after on (the mouse is gone, see MOUSE_SHIM) installs the shim; on removes it
  const rawSend = send; let touchOn = false, shimId = null;
  send = async (method, params = {}) => {
    if (method === 'Emulation.setTouchEmulationEnabled') {
      if (!params.enabled && !touchOn) return { id: 0, result: {} };
      touchOn = !!params.enabled;
      const r = await rawSend(method, params);
      if (touchOn && shimId) { await rawSend('Page.removeScriptToEvaluateOnNewDocument', { identifier: shimId }); shimId = null; }
      if (!touchOn && !shimId) { const x = await rawSend('Page.addScriptToEvaluateOnNewDocument', { source: MOUSE_SHIM }); shimId = x.result && x.result.identifier; }
      return r;
    }
    return rawSend(method, params);
  };
  await send('Page.enable'); await send('Runtime.enable');
  try { await send('Emulation.setFocusEmulationEnabled', { enabled: true }); } catch (e) { /* an older browser */ }   // a page that is taken for hidden or unfocused stops its frames: the checks drive a page that is meant to be in front
  await send('Emulation.setDeviceMetricsOverride', { width: 900, height: 1100, deviceScaleFactor: 1, mobile: false });
  const ev = async (expr) => { const r = await send('Runtime.evaluate', { expression: expr, awaitPromise: true, returnByValue: true }); if (r.result && r.result.exceptionDetails) { const d = r.result.exceptionDetails; throw new Error('eval: ' + ((d.exception && d.exception.description) || d.text || '').split('\n')[0] + ' ' + JSON.stringify({ line: d.lineNumber, col: d.columnNumber }) + ' in ' + String(expr).slice(Math.max(0, (d.columnNumber || 0) - 40), (d.columnNumber || 0) + 60).replace(/\s+/g, ' ')); } return r.result && r.result.result ? r.result.result.value : undefined; };
  const nav = async (url) => { await send('Page.navigate', { url }); await sleep(300); for (let i = 0; i < 100; i++) { if ((await ev('document.readyState')) === 'complete') break; await sleep(100); } };
  const KEYS = { up: ['ArrowUp', 38], down: ['ArrowDown', 40], left: ['ArrowLeft', 37], right: ['ArrowRight', 39], a: ['z', 90, 'KeyZ'], b: ['x', 88, 'KeyX'], start: ['Enter', 13], select: ['Shift', 16] };
  const key = async (k, holdMs = 90) => {
    const [kk, code, c] = KEYS[k]; const base = { key: kk, code: c || kk, windowsVirtualKeyCode: code, nativeVirtualKeyCode: code };
    await send('Input.dispatchKeyEvent', { type: 'rawKeyDown', ...base }); await sleep(holdMs); await send('Input.dispatchKeyEvent', { type: 'keyUp', ...base }); await sleep(60);
  };
  const shot = async (file, clip) => { const r = await send('Page.captureScreenshot', clip ? { format: 'png', clip: { ...clip, scale: 1 } } : { format: 'png' }); fs.writeFileSync(file, Buffer.from(r.result.data, 'base64')); };
  const logs = () => events.filter((e) => e.method === 'Runtime.consoleAPICalled' || e.method === 'Runtime.exceptionThrown').map((e) => e.method === 'Runtime.exceptionThrown' ? 'EXC ' + JSON.stringify(e.params.exceptionDetails).slice(0, 300) : e.params.type + ' ' + e.params.args.map((a) => a.value).join(' '));
  const close = () => { try { ws.close(); } catch (e) {} try { p.kill('SIGTERM'); } catch (e) { /* gone */ } };
  return { send, ev, nav, key, shot, logs, close, events };
}
export const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
