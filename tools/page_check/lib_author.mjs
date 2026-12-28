// Shared parts of the page checks for the editor's author tools (examples_check.mjs, palette_check.mjs): a static server for the repository,
// a headless browser started through ../display/gl/cdp.mjs (which ends every browser it started when the process ends), and small helpers.
//   HS=/usr/bin/chromium OUT=/some/dir [PORT DBG] node tools/page_check/<check>.mjs [repo_root]
// Never the user's browser, never ports 8765-8768, and no browser is ended by name: only the one this process started.
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { launch, sleep } from '../display/gl/cdp.mjs';
import { makePress } from './press.mjs';

export { sleep };
export function start(defaultPort, defaultDbg, flags = []) {   // flags: more switches for the browser (launch in ../display/gl/cdp.mjs)
  const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
  const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
  const PORT = +(process.env.PORT || defaultPort), DBG = +(process.env.DBG || defaultDbg);
  const SHOTS = process.env.SHOTS || path.join(OUT, 'shots');
  fs.mkdirSync(SHOTS, { recursive: true });
  const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.md': 'text/markdown', '.ember': 'text/plain' };
  const srv = http.createServer((q, r) => {
    let u = '/';
    try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }
    const f = path.join(root, u);
    if (!(f === root || f.startsWith(root + path.sep)) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
    r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
    r.end(fs.readFileSync(f));
  }).listen(PORT, '127.0.0.1');
  const BASE = 'http://127.0.0.1:' + PORT + '/web/console/index.html';
  let fails = 0, checks = 0;
  const S = { root, OUT, SHOTS, BASE, srv, g: null, touch: false };
  S.check = (cond, msg) => { checks++; console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; };
  S.finish = (name) => { console.log(checks + ' checks, ' + fails + ' failed'); console.log(name + ': ' + (fails ? 'FAIL' : 'PASS')); try { S.g && S.g.close(); } catch (e) { /* gone */ } srv.close(); setTimeout(() => process.exit(fails ? 1 : 0), 300); };
  S.begin = async () => {
    const g = await launch(path.join(OUT, '.profile'), DBG, flags);
    S.g = g;
    S.ev = (e) => g.ev(e);
    S.evj = async (e) => JSON.parse(await g.ev('JSON.stringify(' + e + ')'));
    S.wait = async (expr, ms = 8000) => { for (let t = 0; t < ms; t += 50) { if (await g.ev('!!(' + expr + ')')) return true; await sleep(50); } return false; };
    S.errs = () => g.logs().filter((l) => /^(error|EXC)/.test(l));
    S.shot = async (name) => { try { await g.shot(path.join(SHOTS, name + '.png')); } catch (e) { /* a picture is information only */ } };
    S.mouse = (type, x, y) => g.send('Input.dispatchMouseEvent', { type, x, y, button: type === 'mouseMoved' ? 'none' : 'left', buttons: type === 'mousePressed' ? 1 : 0, clickCount: 1, pointerType: 'mouse' });
    S.tap = async (x, y) => { await g.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ x, y }] }); await g.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] }); await sleep(200); };
    S.press = async (x, y) => { if (S.touch) return S.tap(x, y); await S.mouse('mouseMoved', x, y); await S.mouse('mousePressed', x, y); await S.mouse('mouseReleased', x, y); await sleep(150); };
    S.centre = (sel, nth = 0) => S.evj(`(function () { const e = document.querySelectorAll(${JSON.stringify(sel)})[${nth}]; if (!e) return null; if (e.scrollIntoView) e.scrollIntoView({ block: 'center', inline: 'nearest', behavior: 'instant' }); const r = e.getBoundingClientRect(); return { cx: r.left + r.width / 2, cy: r.top + r.height / 2, w: r.width, h: r.height }; })()`);
    // one press on an element, when it is there, lies still and is not covered; an error when the press did not reach it (press.mjs)
    S.pressEl = makePress(g, { touch: () => S.touch });
    S.pressSel = (sel, nth = 0) => S.pressEl(`document.querySelectorAll(${JSON.stringify(sel)})[${nth}]`, sel + (nth ? ' (' + nth + ')' : ''));
    S.key = async (name, code, vk, mods = 0) => {
      const base = { key: name, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk, modifiers: mods };
      await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'rawKeyDown' }, base)); await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'keyUp' }, base)); await sleep(150);
    };
    S.section = async (name, fn) => { if (process.env.ONLY && !new RegExp(process.env.ONLY).test(name)) return; try { await fn(); } catch (e) { S.check(false, name + ': the section threw: ' + String(e && e.message).replace(/\s+/g, ' ').slice(0, 700)); } };
    S.setViewport = async (w, h, mobile) => {
      S.touch = !!mobile;
      await g.send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 2, mobile: !!mobile });
      await g.send('Emulation.setTouchEmulationEnabled', { enabled: !!mobile, maxTouchPoints: 5 });
      await g.send('Emulation.setEmulatedMedia', { features: [{ name: 'pointer', value: mobile ? 'coarse' : 'fine' }, { name: 'hover', value: mobile ? 'none' : 'hover' }, { name: 'prefers-reduced-motion', value: 'reduce' }] });
      await sleep(150);
    };
    // the page with a cart of the shipped list booted, a clean store; wasm2js fallback with hash '#js'
    S.boot = async (w, h, mobile, cart = 'hello', hash = '') => {
      await g.send('Page.resetNavigationHistory');
      await S.setViewport(w, h, mobile);
      await g.nav(S.BASE + '?first=1');
      await S.ev("localStorage.clear(); localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({ cart: '" + cart + "', screen: 'soft', floor: 0 }))");
      await g.nav(S.BASE + '?run=' + w + 'x' + h + '&cart=' + cart + hash);
      const ok = await S.wait('window.EP && EP.App && EP.App.state.loaded', 90000);
      await sleep(400);
      return ok;
    };
    return S;
  };
  return S;
}
