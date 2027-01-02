// node pwa_install_check.mjs REPO OUTDIR : the offer to install the app (tools/pwa/pwa_install.js) on the staged site in a real headless Chromium.
// Prints ok / FAIL lines, writes pictures into OUTDIR (a fresh folder), exits 1 on a failure. Needs /usr/bin/chromium (or CHROME) and node 22.
// Chromium offers its own install dialog for this page (that is one of the checks), so for the browsers without one the event is swallowed
// first (session flag t=block), and the installed app is played by the display-mode query (t=app). The page's one-second counter runs 20 times
// faster. Never the user's browser: a profile in a fresh temporary folder, ports 9841 and 9843.
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn, execFileSync } from 'node:child_process';
import tidy from '../test_tmp/tidy.cjs';

const root = path.resolve(process.argv[2] || '.'), out = path.resolve(process.argv[3] || tidy.mk('pwa-install-'));
fs.mkdirSync(out, { recursive: true });
const site = path.join(tidy.mk('pwa-site-'), 'site');
execFileSync('bash', [path.join(root, 'tools', 'stage_console_site.sh'), root, site], { stdio: ['ignore', 'ignore', 'pipe'] });
const PORT = 9841, DBG = 9843, sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.webmanifest': 'application/manifest+json', '.png': 'image/png' };
http.createServer((q, r) => {
  const f = path.join(site, decodeURIComponent(q.url.split('?')[0]).replace(/\/$/, '/index.html'));
  if (!f.startsWith(site + path.sep) || !fs.existsSync(f)) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream' }); r.end(fs.readFileSync(f));
}).listen(PORT, '127.0.0.1');
const chrome = spawn(process.env.CHROME || '/usr/bin/chromium', ['--headless=new', '--remote-debugging-port=' + DBG, '--user-data-dir=' + fs.mkdtempSync(path.join(os.tmpdir(), 'pwa-prof-')),
  '--no-first-run', '--no-sandbox', '--window-size=1280,860', '--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--mute-audio', 'about:blank'], { stdio: 'ignore' });
process.on('exit', () => { try { process.kill(chrome.pid, 'SIGKILL'); } catch (e) { /* gone */ } });
let tabs = null;
for (let i = 0; i < 150 && !tabs; i++) { await sleep(100); try { tabs = await (await fetch('http://127.0.0.1:' + DBG + '/json/list')).json(); } catch (e) { /* not yet */ } }
if (!tabs) throw new Error('chromium did not start');
const ws = new WebSocket(tabs.find((t) => t.type === 'page').webSocketDebuggerUrl); await new Promise((r) => { ws.onopen = r; });
let id = 0; const waiting = new Map(), errors = [];
ws.onmessage = (e) => {
  const m = JSON.parse(e.data);
  if (m.id) { waiting.get(m.id)(m.result || m.error); waiting.delete(m.id); } else if (m.method === 'Runtime.exceptionThrown') errors.push(String((m.params.exceptionDetails.exception || {}).description).slice(0, 200));
};
const cdp = (method, params = {}) => new Promise((r) => { waiting.set(++id, r); ws.send(JSON.stringify({ id, method, params })); });
const run = async (x) => { const r = await cdp('Runtime.evaluate', { expression: x, returnByValue: true, awaitPromise: true }); return r.result ? r.result.value : undefined; };
await cdp('Page.enable'); await cdp('Runtime.enable');
const inPage = function () {
  let flag = ''; try { flag = sessionStorage.getItem('t') || ''; } catch (e) { /* the blank page */ }
  if (flag === 'app') { const mm = window.matchMedia.bind(window); window.matchMedia = (q) => /display-mode: standalone/.test(q) ? { matches: true, addEventListener() {} } : mm(q); }
  window.addEventListener('beforeinstallprompt', (e) => { if (!e.mine && /^(block|early)$/.test(sessionStorage.getItem('t'))) { e.preventDefault(); e.stopImmediatePropagation(); } });
  if (flag === 'early') document.addEventListener('DOMContentLoaded', () => { window.before = !document.querySelector('script[src*="pwa_install"]'); window.offerDialog('accepted'); });
  const every = window.setInterval; window.setInterval = (f, t, ...a) => every(f, t === 1000 ? 50 : t, ...a);
  window.offerDialog = (outcome) => {
    const e = new Event('beforeinstallprompt', { cancelable: true }); e.mine = true; window.opened = 0;
    e.prompt = () => { window.opened++; return Promise.resolve(); }; e.userChoice = Promise.resolve({ outcome }); window.dispatchEvent(e);
  };
};
await cdp('Page.addScriptToEvaluateOnNewDocument', { source: '(' + inPage + ')()' });
const plain = (await cdp('Browser.getVersion')).userAgent.replace('Headless', '');
const UA = {
  iphone: 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_5 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.5 Mobile/15E148 Safari/604.1',
  mac: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.5 Safari/605.1.15',
  firefox: 'Mozilla/5.0 (Android 15; Mobile; rv:143.0) Gecko/143.0 Firefox/143.0'
};
let fails = 0;
const ok = (what, got, want) => { const same = JSON.stringify(got) === JSON.stringify(want); if (!same) fails++; console.log((same ? 'ok   ' : 'FAIL ') + what + (same ? '' : ': got ' + JSON.stringify(got))); };
const waitFor = async (expr, ms = 10000) => { for (let t = 0; t < ms; t += 50) { try { if (await run(`!!(${expr})`)) return true; } catch (e) {} await sleep(50); } return false; };
const card = () => run("(() => { const e = document.querySelector('.pwa-card'); return !!e && !e.hidden && e.getClientRects().length > 0; })()");
const button = () => run("(() => { const e = document.querySelector('.pwa-btn'); return !!e && !e.hidden; })()");
const click = async (q) => { await run("document.querySelector('" + q + "').click()"); await waitFor('true', 100); await run('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))'); };
const shot = async (name) => { const s = await cdp('Page.captureScreenshot', { format: 'png' }); fs.writeFileSync(path.join(out, name + '.png'), Buffer.from(s.data, 'base64')); };
// what the card covers: nothing of the game's screen, none of its buttons, nothing of the bar at the foot of a phone (its five places) nor the round Code button
const COVERS = `(() => { const c = document.querySelector('.pwa-card').getBoundingClientRect(); return ['#screen', '#dpad', '#btnA', '#btnB', '#btnStart', '#btnSelect', '#stickL', '#stickR', '#btnFx', '#btnMute', '#infoBtn', '.ph-bar-el', '.ph-tab', '.ph-fab', '.ph-chip'].filter((q) => Array.prototype.some.call(document.querySelectorAll(q), (e) => { const b = e.getBoundingClientRect(); return e.getClientRects().length && c.left < b.right && b.left < c.right && c.top < b.bottom && b.top < c.bottom; })); })()`;
const covers = () => run(COVERS);
async function open(w, h, mobile, who, keep) {
  await cdp('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: mobile ? 2 : 1, mobile });
  await cdp('Emulation.setTouchEmulationEnabled', { enabled: mobile, maxTouchPoints: mobile ? 5 : 1 });
  await cdp('Emulation.setUserAgentOverride', { userAgent: UA[who] || plain });
  await cdp('Page.navigate', { url: 'http://127.0.0.1:' + PORT + '/icons/icon-192.png' });
  await waitFor("location.pathname === '/icons/icon-192.png' && document.readyState === 'complete'", 5000);
  if (!keep) await run('localStorage.clear()');
  await run("sessionStorage.setItem('t', '" + (who === 'app' || who === 'early' ? who : who === 'chrome' ? '' : 'block') + "')");
  await cdp('Page.navigate', { url: 'http://127.0.0.1:' + PORT + '/?cart=glasskey_hall' });
  await waitFor("window.EP && EP.App && EP.App.state.loaded", 30000);
}
const cardShown = () => waitFor("(() => { const e = document.querySelector('.pwa-card'); return !!e && !e.hidden && e.getClientRects().length > 0; })()", 6000);
const WAIT = 4600;       // (a second of the page is a twentieth of one here: more than the first minute)

await open(1280, 860, false, 'none'); await sleep(WAIT); ok('a browser that cannot install the page: nothing is shown', [await card(), await button()], [false, false]);
for (const [name, w, h, mobile] of [['desktop', 1280, 860, false], ['phone', 412, 915, true], ['phone_390', 390, 844, true], ['small_phone', 320, 568, true], ['phone_on_its_side', 844, 390, true]]) {
  await open(w, h, mobile, 'chrome'); await cardShown(); ok(name + ": the browser's own event arrived and the card is there", [await card(), await button()], [true, true]);
  ok(name + ': it covers nothing of the game and nothing of the bar', await covers(), []); await sleep(400); await shot(name);
  ok(name + ': one sentence, and the x stands apart from Install', await run("(() => { const c = document.querySelector('.pwa-card'), t = c.querySelector('.pwa-text').textContent, a = c.querySelector('.pwa-go').getBoundingClientRect(), b = c.querySelector('.pwa-no').getBoundingClientRect(), d = c.getBoundingClientRect(); return [(t.match(/[.!?]/g) || []).length, b.width >= 44 && b.height >= 44, b.left >= a.right, Math.abs(b.right - d.right) < 6]; })()"), [1, true, true, true]);
}
// the control: over the bar, where the card stood until now, is seen
await open(390, 844, true, 'chrome'); await cardShown(); await run("document.querySelector('.pwa-card').style.bottom = '0px'"); ok('control: a card over the bar is seen', (await covers()).includes('.ph-tab'), true);
// a phone with a bar and no free room over it: no card, only the button in the menu
for (const [w, h] of [[375, 667], [360, 640]]) { await open(w, h, true, 'chrome'); await sleep(WAIT); ok(w + 'x' + h + ', a phone without room over the bar: no card, the button stays', [await run("document.documentElement.classList.contains('ph-bar')"), await card(), await button()], [true, false, true]); }
ok('the browser finds nothing that stops an installation', (await cdp('Page.getInstallabilityErrors')).installabilityErrors, []);
await open(390, 844, true, 'iphone'); await sleep(1800); ok('iPhone, half a minute of the first visit: only the button', [await card(), await button()], [false, true]);
await cardShown(); ok('iPhone after a while: the card', await card(), true); ok('it covers nothing of the game', await covers(), []);
await click('.pwa-go'); ok('Install shows the two steps', await run("document.querySelectorAll('.pwa-steps li').length"), 2); await shot('iphone_steps');
await click('.pwa-no'); ok('not now: it goes, for 30 days', [await card(), await run("(() => { const m = JSON.parse(localStorage.getItem('ember-pocket.install')); return [m.no, Math.round((m.until - Date.now()) / 86400000)]; })()")], [false, [1, 30]]);
await open(390, 844, true, 'iphone', true); await sleep(WAIT); ok('the next visit: no card, the button stays', [await card(), await button()], [false, true]);
await run("[...document.querySelectorAll('.ph-tab')].pop().click()"); await waitFor("(() => { const b = document.querySelector('.pwa-btn'); return !!b && !b.hidden && b.getClientRects().length > 0; })()", 5000); await shot('phone_menu'); await click('.pwa-btn');
await waitFor("document.querySelectorAll('.pwa-steps li').length > 0", 5000);
ok("the button in the phone's menu shows the steps, above the menu", await run("(() => { const b = document.querySelector('.pwa-steps li').getBoundingClientRect(), e = document.elementFromPoint(b.left + 20, b.top + 8); return !!e && !!e.closest('.pwa-card'); })()"), true); await shot('phone_menu_steps');
await click('.pwa-no'); ok('closing steps one asked for is not another no', await run("JSON.parse(localStorage.getItem('ember-pocket.install')).no"), 1);
await run("localStorage.setItem('ember-pocket.install', JSON.stringify({ no: 1, until: Date.now() - 1000, seen: true }))"); await open(390, 844, true, 'iphone', true); await cardShown(); ok('after the 30 days it asks again', await card(), true);
await open(412, 915, true, 'firefox'); await cardShown(); await click('.pwa-go'); await waitFor("document.querySelectorAll('.pwa-steps li').length > 0", 5000); ok('Firefox on Android: its steps', await run("document.querySelector('.pwa-steps li').textContent"), 'Open the browser menu, the three dots.');
await open(1280, 860, false, 'mac'); await cardShown(); await click('.pwa-go'); await waitFor("document.querySelectorAll('.pwa-steps li').length > 1", 5000); ok('Safari on a Mac: its steps', await run("document.querySelectorAll('.pwa-steps li')[1].textContent"), 'Choose "Add to Dock", then "Add".'); await shot('mac_steps');
await open(1280, 860, false, 'none'); await run("offerDialog('accepted')"); await cardShown(); await run("document.querySelector('.pwa-go').focus()");
for (const type of ['keyDown', 'keyUp']) await cdp('Input.dispatchKeyEvent', { type, key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13, text: type === 'keyDown' ? '\r' : '' });
await waitFor("window.opened === 1 && (!document.querySelector('.pwa-card') || document.querySelector('.pwa-card').hidden)", 5000); ok('Enter on Install opens the dialog once; once installed all of it is gone', [await run('opened'), await card(), await button()], [1, false, false]);
await open(1280, 860, false, 'early'); await cardShown(); ok('a dialog the browser offers before our script is here is kept for it', [await run('before'), await card(), await button()], [true, true, true]); await click('.pwa-go'); await waitFor('window.opened === 1', 5000); ok('and Install opens it', await run('opened'), 1);
await open(1280, 860, false, 'none'); await run("offerDialog('dismissed')"); await cardShown(); await click('.pwa-go'); await waitFor("!!localStorage.getItem('ember-pocket.install')", 5000); ok('declining in the dialog counts as not now', await run("JSON.parse(localStorage.getItem('ember-pocket.install')).no"), 1);
await open(1280, 860, false, 'chrome'); await cardShown(); await run("document.querySelector('.pwa-go').focus()"); await cdp('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 }); await waitFor("(() => { const e = document.querySelector('.pwa-card'); return !e || e.hidden || e.getClientRects().length === 0; })()", 5000); ok('Escape closes it', await card(), false);
await open(1280, 860, false, 'app'); await sleep(WAIT); ok('running as the installed app: nothing is shown', [await card(), await button()], [false, false]);
await run("sessionStorage.setItem('t', '')"); await cdp('Page.navigate', { url: 'http://127.0.0.1:' + PORT + '/?cart=glasskey_hall&embed=1' }); await waitFor("window.EP && EP.App && EP.App.state.loaded", 30000); await sleep(WAIT); ok('embedded in another page: nothing is shown', [await card(), await button()], [false, false]);
ok('no page errors', errors, []);
console.log(fails ? 'pwa_install_check: FAIL (' + fails + ')' : 'pwa_install_check: PASS'); console.log('pictures in ' + out);
chrome.kill(); process.exit(fails ? 1 : 0);
