// node phone_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP with a phone
// emulated (mobile, touch, coarse pointer) and checks the phone shell (web/console/phone_shell.js, plan_RETRO_CONSOLE 4.B.3).
//   HS=/path/to/chrome-headless-shell OUT=/some/dir [PORT=9853 DBG=9855] [BASE=/path/to/a/tree/before/the/shell] node tools/page_check/phone_check.mjs [repo_root]
// It serves the repo on PORT (and BASE, when given, under /__base/) and prints one line per check (ok / FAIL); exit 1 on a failure.
// Screenshots go to OUT/shots. Sections:
//   modes     the app-mode class and the chrome (bar or float) at 360x560, 375x548, 360x640, 375x667, 390x664, 393x740, 412x780, 390x844, 393x852, 412x915, 430x932, 844x390, 667x375
//   fit       at each size and in every state (console, each sheet, the editor, its menu) the page does not scroll: scrollHeight equals the
//             viewport, nothing sideways, scroll position 0
//   geometry  bar: the gap from SELECT's bottom edge to the bar, and the bar against the viewport (also with a 34 px safe-area inset);
//             float: the floating button against the shell, D-pad, A, B, START and SELECT (with their tap zones) and the viewport
//   controls  every bar and menu control: Play, Code, Saves, Log, More, Pause, Reset, Keep, Screen, Sound and volume, Docs, Music, Copy,
//             Revert, the cart picker, the editor menu; and the game keeps running under a sheet
//   editor    the editor sheet: open and close from the bar and the button, header, overflow menu, typing, the key strip, undo, the error line and its tap,
//             a simulated soft keyboard (a visualViewport stub; a shrunk layout viewport): the sheet follows it and the caret line stays in view
//   history   back closes a sheet, Esc closes it and focus returns to the shell, inner layers (the Screen row) go first
//   links     a log link opens the editor on its line
//   resize    a sheet stays open across a rotation; leaving app mode puts every control back
//   desktop   1280x900, 980x800 and 700x900 are pixel-identical to BASE (the game screen, the readout and animations are hidden in both)
// Never the user's browser, never ports 8765-8768.
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
import { launch, sleep } from '../display/gl/cdp.mjs';
import { decodePng } from '../display/gl/png.mjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const BASE = process.env.BASE ? path.resolve(process.env.BASE) : '';
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9853), DBG = +(process.env.DBG || 9855);
const shots = path.join(OUT, 'shots');
fs.mkdirSync(shots, { recursive: true });

const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.md': 'text/markdown' };
const srv = http.createServer((q, r) => {
  let u = '/';
  try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }
  let base = root;
  if (BASE && u.startsWith('/__base/')) { base = BASE; u = u.slice(7); }
  const f = path.join(base, u);
  if (!(f === base || f.startsWith(base + path.sep)) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  r.end(fs.readFileSync(f));
}).listen(PORT, '127.0.0.1');
const URL0 = 'http://127.0.0.1:' + PORT + '/web/console/index.html';
const URL_BASE = 'http://127.0.0.1:' + PORT + '/__base/web/console/index.html';

let fails = 0, checks = 0;
function check(cond, msg) { checks++; console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; }
function info(msg) { console.log('     ' + msg); }
const load = () => os.loadavg().map((x) => x.toFixed(1)).join(' ');
async function stopShell() {
  for (let i = 0; i < 50; i++) {
    try { execFileSync('pkill', ['-f', '--', '--remote-debugging-port=' + DBG]); } catch (e) { /* nothing left to stop */ }
    try { await fetch('http://127.0.0.1:' + DBG + '/json/version'); } catch (e) { return; }
    await sleep(100);
  }
}

const SIZES = [[360, 560, 'float', 'below'], [375, 548, 'float', 'below'], [360, 640, 'bar', 'above-top'], [375, 667, 'bar', 'above-top'], [390, 664, 'bar', 'above-top'],
  [393, 740, 'bar', 'above-top'], [412, 780, 'bar', 'above-top'], [390, 844, 'bar', 'above'], [393, 852, 'bar', 'above'], [412, 915, 'bar', 'above'], [430, 932, 'bar', 'above'],
  [844, 390, 'float', 'side'], [667, 375, 'float', 'side']];
const MIN_CLEAR = 40;                 // px under SELECT's tap zone (16 px below its drawn edge): the show band, whatever the history of the bar
const TAP_REACH = 16;
const VV_STUB = `(function () { const real = window.visualViewport; if (!real) return;
  const ov = window.__vv = { h: null, top: null, scale: null }, ls = [];
  const fake = { get width() { return real.width; }, get height() { return ov.h != null ? ov.h : real.height; }, get offsetTop() { return ov.top != null ? ov.top : real.offsetTop; },
    get offsetLeft() { return real.offsetLeft; }, get pageTop() { return real.pageTop; }, get pageLeft() { return real.pageLeft; }, get scale() { return ov.scale != null ? ov.scale : real.scale; },
    addEventListener: function (t, f, o) { ls.push([t, f]); real.addEventListener(t, f, o); }, removeEventListener: function (t, f, o) { real.removeEventListener(t, f, o); } };
  window.__vvFire = function () { ['resize', 'scroll'].forEach(function (t) { ls.filter(function (x) { return x[0] === t; }).forEach(function (x) { x[1].call(fake, new Event(t)); }); }); };
  Object.defineProperty(window, 'visualViewport', { configurable: true, get: function () { return fake; } }); })();`;
const STUB = `(function () { window.__copied = null;
  try { Object.defineProperty(navigator, 'clipboard', { configurable: true, value: { writeText: function (t) { window.__copied = String(t); return Promise.resolve(); } } }); } catch (e) { /* keep the real one */ } })();`;

async function main() {
  const g = await launch(path.join(OUT, '.profile'), DBG);
  const ev = (e) => g.ev(e);
  const evj = async (e) => JSON.parse(await g.ev('JSON.stringify(' + e + ')'));
  const wait = async (expr, ms = 8000) => { for (let t = 0; t < ms; t += 50) { if (await ev('!!(' + expr + ')')) return true; await sleep(50); } return false; };
  const errs = () => g.logs().filter((l) => /^(error|EXC)/.test(l));
  const rect = (sel) => evj(`(function () { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; const r = e.getBoundingClientRect(); return { x: r.left, y: r.top, w: r.width, h: r.height, r: r.right, b: r.bottom, cx: r.left + r.width / 2, cy: r.top + r.height / 2 }; })()`);
  const tap = async (x, y) => {
    await g.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ x, y }] });
    await g.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] });
    await sleep(120);
  };
  const tapSel = async (sel) => { await still(); const r = await rect(sel); if (!r) throw new Error('no element ' + sel); await tap(r.cx, r.cy); };
  const keyPress = async (key, code, vk) => {
    const base = { key, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk };
    await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'rawKeyDown' }, base)); await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'keyUp' }, base)); await sleep(150);
  };
  const esc = () => keyPress('Escape', 'Escape', 27);
  const stack = () => evj('EP.App.phone.stack()');
  const root0 = () => evj(`(function () { const s = document.scrollingElement; return { sh: s.scrollHeight, sw: s.scrollWidth, st: s.scrollTop, sl: s.scrollLeft, ih: innerHeight, iw: innerWidth, y: scrollY, bh: document.body.scrollHeight }; })()`);
  const noScroll = async (label) => {
    const r = await root0();
    check(r.sh === r.ih && r.bh <= r.ih && r.sw === r.iw && r.st === 0 && r.sl === 0 && r.y === 0, label + ': no page scroll (height ' + r.sh + '/' + r.bh + ' of ' + r.ih + ', width ' + r.sw + ' of ' + r.iw + ', top ' + r.st + ')');
  };
  async function setViewport(w, h, opts = {}) {
    await g.send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: opts.dpr || 2, mobile: !!opts.mobile });
    await g.send('Emulation.setTouchEmulationEnabled', { enabled: !!opts.mobile, maxTouchPoints: 5 });
    await g.send('Emulation.setEmulatedMedia', { features: opts.mobile ? [{ name: 'pointer', value: 'coarse' }, { name: 'hover', value: 'none' }] : [{ name: 'pointer', value: 'fine' }, { name: 'hover', value: 'hover' }] });
    await sleep(150);
  }
  async function boot(w, h, opts = {}) {
    await g.send('Page.resetNavigationHistory');   // at the browser's 50-entry history cap, closing script-opened sheets (taps do not) goes back past the page
    await setViewport(w, h, opts);
    await g.nav(URL0 + '?first=1');
    await ev("localStorage.clear(); localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({ cart: 'last_ember', screen: 'soft', floor: 0 }))");
    await g.nav(URL0 + '?run=' + w + 'x' + h);
    const ok = await wait('window.EP && EP.App && EP.App.state.loaded', 90000);
    await sleep(400);
    return ok;
  }
  const shot = async (name) => { try { await g.shot(path.join(shots, name + '.png')); } catch (e) { /* a picture is information only */ } };
  const still = () => wait("document.getAnimations().filter(function (a) { return a instanceof CSSTransition && a.playState === 'running'; }).length === 0", 6000);   // a rect taken while a sheet slides is wrong
  const closeTopAndWait = async () => { await ev('EP.App.phone.close()'); await sleep(500); await still(); };
  const closeAll = async () => { await ev('EP.App.phone.closeAll()'); await wait('EP.App.phone.stack().length === 0', 3000); await sleep(300); await still(); };
  const openSheet = async (name) => { await ev(`EP.App.phone.open(${JSON.stringify(name)})`); await sleep(350); await still(); };
  const frame = () => ev('EP.App.M._ec_stat(0)');
  const sect = async (name, fn) => { try { await fn(); } catch (e) { const msg = String(e && e.message), why = msg.match(/"description":"([^"]*)"/); check(false, name + ' threw ' + (why ? why[1] : msg).slice(0, 240)); } };
  const vis = (sel) => evj(`(function () { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; const r = e.getBoundingClientRect(), cs = getComputedStyle(e); let n = e, hid = false; while (n && n !== document.body) { if (getComputedStyle(n).visibility === 'hidden' || getComputedStyle(n).display === 'none') hid = true; n = n.parentElement; } return { x: r.left, y: r.top, r: r.right, b: r.bottom, w: r.width, h: r.height, hid: hid, inView: r.left >= -0.5 && r.top >= -0.5 && r.right <= innerWidth + 0.5 && r.bottom <= innerHeight + 0.5, inert: !!e.closest('[inert]') }; })()`);

  try {
    await g.send('Page.addScriptToEvaluateOnNewDocument', { source: STUB });
    await g.send('Page.addScriptToEvaluateOnNewDocument', { source: VV_STUB });
    await g.send('Network.enable');
    await g.send('Network.setBlockedURLs', { urls: ['*fonts.googleapis.com*', '*fonts.gstatic.com*'] });
    console.log('     load ' + load());

    const modeTable = [];
    for (const [w, h, want, place] of SIZES) {
      const T = (s) => w + 'x' + h + ': ' + s;
      const loaded = await boot(w, h, { mobile: true });
      if (!loaded) { check(false, T('the page loads' + (g.logs().length ? ' (' + g.logs().slice(0, 3).join(' | ').slice(0, 300) + ')' : ''))); continue; }
      await sect(T('section'), async () => {
        // ---- modes ----
        const m = await evj(`(function () { const c = document.documentElement.classList; return { app: c.contains('ph'), bar: c.contains('ph-bar'), flt: c.contains('ph-float'), place: document.documentElement.getAttribute('data-ph-place'), coarse: matchMedia('(pointer: coarse)').matches, L: EP.App.phone.layout(), vw: innerWidth, vh: innerHeight }; })()`);
        const got = m.bar ? 'bar' : m.flt ? 'float' : 'none';
        modeTable.push([w + 'x' + h, got, m.place, m.L && m.L.sw.toFixed(1), m.L && m.L.gap.toFixed(1)]);
        check(m.coarse && m.app && got === want && m.place === place && m.vw === w && m.vh === h, T('app mode, chrome ' + got + ', placement ' + m.place + (got === want && m.place === place ? '' : ' (expected ' + want + ', ' + place + ')') + ', pointer coarse ' + m.coarse));
        // ---- fit: the console and every state ----
        await noScroll(T('console'));
        await shot('m_' + w + 'x' + h + '_console');
        const states = [['code'], ['code', 'edmenu'], ['saves'], ['log'], ['docs'], ['music'], ['menu']];
        for (const st of states) {
          await closeAll();
          for (const n of st) await openSheet(n);
          await sleep(300);
          const s = await stack();
          check(JSON.stringify(s) === JSON.stringify(st) || (st[0] === 'menu' && want === 'float' && s.length), T('opened ' + st.join('+') + ' (stack ' + s.join('+') + ')'));
          await noScroll(T(st.join('+')));
        }
        await closeAll();
        // ---- geometry ----
        const shellR = await rect('#shell');
        check(shellR.x >= 0 && shellR.r <= w && shellR.y >= 0 && shellR.b <= h, T('the shell is inside the viewport (' + Math.round(shellR.w) + 'x' + Math.round(shellR.h) + ')'));
        const pad = await evj(`(function () { const o = {}; ['dpad', 'btnA', 'btnB', 'btnStart', 'btnSelect'].forEach(function (id) { const r = document.getElementById(id).getBoundingClientRect(); const pill = id === 'btnStart' || id === 'btnSelect'; o[id] = { x: r.left - (pill ? 6 : 0), y: r.top - (pill ? ${TAP_REACH} : 0), r: r.right + (pill ? 6 : 0), b: r.bottom + (pill ? ${TAP_REACH} : 0) }; }); return o; })()`);
        if (got === 'bar') {
          const bar = await rect('.ph-bar-el'), sel = await rect('#btnSelect');
          const gap = bar.y - sel.b;
          check(gap - TAP_REACH >= MIN_CLEAR && Math.abs(bar.b - h) < 0.5 && shellR.b <= bar.y, T('bar: ' + gap.toFixed(1) + ' px from SELECT to the bar, ' + (gap - TAP_REACH).toFixed(1) + ' from its tap zone (at least ' + MIN_CLEAR + '), the bar ends at the bottom edge'));
          const SHELL_MARGIN = await ev('EP.Phone.T.SHELL_MARGIN');
          if (place === 'above-top') check(Math.abs(shellR.y - m.L.top) < 0.5 && shellR.y >= SHELL_MARGIN - 0.5 && m.L.top >= SHELL_MARGIN, T('the shell sits at the top offset the layout gives, never under ' + SHELL_MARGIN + ' px (at ' + shellR.y.toFixed(1) + ', layout ' + m.L.top.toFixed(1) + ')'));
          else check(shellR.y > SHELL_MARGIN + 0.5, T('the shell is centred above the bar (at ' + shellR.y.toFixed(1) + ')'));
          const tabs = await evj(`Array.prototype.map.call(document.querySelectorAll('.ph-tab'), function (b) { const r = b.getBoundingClientRect(); return [b.textContent, r.width, r.height]; })`);
          check(tabs.map((t) => t[0]).join(',') === 'Play,Code,Saves,Log,More' && tabs.every((t) => t[1] >= 44 && t[2] >= 44), T('bar: Play, Code, Saves, Log, More, each at least 44 px'));
        } else {
          const fab = await rect('.ph-fab');
          const hit = (a, b) => a.x < b.r && a.r > b.x && a.y < b.b && a.b > b.y;
          const fabBox = { x: fab.x, y: fab.y, r: fab.r, b: fab.b };
          const overlaps = Object.keys(pad).filter((k) => hit(fabBox, pad[k]));
          check(overlaps.length === 0, T('float: the Code button covers none of the pad, A, B, START, SELECT (their tap zones included)' + (overlaps.length ? ': ' + overlaps.join(',') : '')));
          check(!hit(fabBox, { x: shellR.x, y: shellR.y, r: shellR.r, b: shellR.b }), T('float: the Code button does not overlap the shell (' + Math.round(shellR.b) + ' bottom of shell, ' + Math.round(fab.y) + ' top of button, left ' + Math.round(fab.x) + ' of ' + Math.round(shellR.r) + ')'));
          check(fab.x >= 0 && fab.r <= w && fab.y >= 0 && fab.b <= h && fab.h >= 44, T('float: the Code button is on the screen and at least 44 px high'));
        }
      });
    }
    console.log('     chrome per size (size, chrome, placement, shell width, gap to the bar):');
    for (const r of modeTable) info(r.join('  '));


    // ---- the controls, in a phone with a bar (390x844) and one without (375x548) ----
    const tapText = async (containerSel, text) => {
      await still();
      const r = await evj(`(function () { const c = document.querySelector(${JSON.stringify(containerSel)}); const b = Array.prototype.filter.call(c.querySelectorAll('button'), function (x) { return x.textContent.trim() === ${JSON.stringify(text)} && x.offsetParent !== null; })[0]; if (!b) return null; b.scrollIntoView({ block: 'nearest' }); const r = b.getBoundingClientRect(); return { cx: r.left + r.width / 2, cy: r.top + r.height / 2 }; })()`);
      if (!r) throw new Error('no button "' + text + '" in ' + containerSel);
      await tap(r.cx, r.cy);
    };
    const openMenu = async (kind) => {                                  // the way a user gets to the menu: the More tab, or the editor's overflow button
      await closeAll();
      if (kind === 'bar') await tapSel('.ph-tab:nth-child(5)'); else { await tapSel('.ph-fab'); await sleep(350); await tapSel('.ph-head > .ph-ibtn:last-child'); }
      await sleep(350);
    };
    const menuSel = (kind) => kind === 'bar' ? '.ph-menu' : '.ph-edmenu';
    for (const [w, h, kind] of [[390, 844, 'bar'], [375, 548, 'float']]) {
      const T = (x) => w + 'x' + h + ' (' + kind + '): ' + x;
      if (!(await boot(w, h, { mobile: true }))) { check(false, T('the page loads')); continue; }
      const M = menuSel(kind);
      await sect(T('controls'), async () => {
        await ev('document.getElementById("btnRun").getAttribute("aria-label") === "Pause" || document.getElementById("btnRun").click()');
        await sleep(300);
        if (kind === 'bar') {
          await tapSel('.ph-tab:nth-child(1)');
          check(JSON.stringify(await stack()) === '[]' && (await ev("document.activeElement === document.getElementById('shell') && document.querySelector('.ph-tab:nth-child(1)').getAttribute('aria-current') === 'true'")), T('Play marks the console view and focuses the shell, with nothing open'));
        }
        // the bar, or the Code button, opens the editor; the chevron closes it
        if (kind === 'bar') await tapSel('.ph-tab:nth-child(2)'); else await tapSel('.ph-fab');
        await sleep(400);
        let v = await vis('#workCol');
        check(JSON.stringify(await stack()) === '["code"]' && v.inView && !v.hid && v.w === w && v.h === h, T('Code opens the editor sheet over the console (' + Math.round(v.w) + 'x' + Math.round(v.h) + ')'));
        const hv = await vis('.ph-head');
        check(hv.h >= 44 && !hv.hid && await ev("!!document.querySelector('#workCol > .ph-head > .ph-slot[data-slot=tabs]')"), T('the editor header has the close button, a slot for the file tabs and the menu button'));
        check(await ev("(function () { const e = document.getElementById('editor').getBoundingClientRect(), s = document.getElementById('statusbar').getBoundingClientRect(); return e.height > 200 && s.bottom <= innerHeight + 0.5; })()"), T('the code area and the status line fit the sheet'));
        const f0 = await frame(); await sleep(500); const f1 = await frame();
        check(f1 > f0, T('the game keeps running under the editor sheet (frame ' + f0 + ' to ' + f1 + ')'));
        await shot('c_' + w + 'x' + h + '_code');
        await tapSel('.ph-head > .ph-ibtn:first-child'); await wait('EP.App.phone.stack().length === 0', 3000);
        check(JSON.stringify(await stack()) === '[]', T('the close button returns to the console'));

        await openMenu(kind);
        check(JSON.stringify(await stack()) === (kind === 'bar' ? '["menu"]' : '["code","edmenu"]'), T('the menu opened (' + (kind === 'bar' ? 'More' : 'the editor overflow') + ')'));
        await shot('c_' + w + 'x' + h + '_menu');
        // every control of the menu
        const hidden = await evj(`['cartPick','btnRun','btnReset','chkKeep','btnFx','btnSound','vol','btnCopy','btnRevert'].filter(function (id) { const e = document.getElementById(id); const r = e.getBoundingClientRect(); let n = e, hid = false; while (n && n !== document.body) { if (getComputedStyle(n).display === 'none' || getComputedStyle(n).visibility === 'hidden') hid = true; n = n.parentElement; } return hid || !e.closest(${JSON.stringify(M)}); })`);
        check(hidden.length === 0, T('the cart picker, Pause, Reset, Keep, Screen, Sound, volume, Copy and Revert are in the menu' + (hidden.length ? ' (missing: ' + hidden.join(',') + ')' : '')));
        await tapSel('#btnRun'); await wait('EP.App.state.paused', 2000);
        const fp0 = await frame(); await sleep(400); const fp1 = await frame();
        check((await ev('document.getElementById("btnRun").textContent')) === 'Run' && fp1 === fp0, T('Pause pauses the game and the button says Run (frame ' + fp1 + ')'));
        await tapSel('#btnRun'); await wait('!EP.App.state.paused', 2000);
        const fr0 = await frame(); await sleep(600); const fr1 = await frame();
        check(fr1 > fr0 + 10, T('Run resumes it, and the game runs under the sheet (frame ' + fr0 + ' to ' + fr1 + ')'));
        await tapSel('#btnReset'); await sleep(250);
        const fz = await frame();
        check(fz < fr1, T('Reset restarts the cart (frame ' + fr1 + ' to ' + fz + ')'));
        const k0 = await ev('document.getElementById("chkKeep").checked'); await tapSel('#chkKeep'); await sleep(100);
        check((await ev('document.getElementById("chkKeep").checked')) !== k0, T('Keep state toggles'));
        await tapSel('#chkKeep'); await sleep(100);
        // Screen: a row in the sheet
        await tapSel('#btnFx'); await sleep(200);
        let sp = await vis('#screenPop');
        check(!(await ev('document.getElementById("screenPop").hidden')) && sp.inView && !sp.hid, T('Screen opens as a row inside the sheet (' + Math.round(sp.w) + ' px wide, in view)'));
        await tapText('#screenPop', 'x').catch(() => {});
        const crisp = await rect('#screenPop input[value=crisp]'); await tap(crisp.cx, crisp.cy); await sleep(200);
        check((await ev('document.getElementById("btnFx").getAttribute("aria-label")')).indexOf('Crisp') > 0, T('choosing Crisp changes the screen setting'));
        await esc();
        check((await ev('document.getElementById("screenPop").hidden')) && (await stack()).length === (kind === 'bar' ? 1 : 2), T('Esc closes the Screen row first and leaves the sheet'));
        // Sound and volume
        const s0 = await ev('document.getElementById("btnSound").getAttribute("aria-pressed")'); await tapSel('#btnSound'); await sleep(150);
        check((await ev('document.getElementById("btnSound").getAttribute("aria-pressed")')) !== s0, T('Sound toggles'));
        const vr = await rect('#vol'), v0 = await ev('document.getElementById("vol").value');
        await tap(vr.x + vr.w * 0.2, vr.cy); await sleep(150);
        check(vr.h >= 44 && (await ev('document.getElementById("vol").value')) !== v0, T('the volume slider is at least 44 px high and a tap moves it (' + v0 + ' to ' + (await ev('document.getElementById("vol").value')) + ')'));
        // Revert: a row with Cancel and Replace
        await tapSel('#btnRevert'); await sleep(200);
        const rp = await vis('#confirmPop');
        check(!(await ev('document.getElementById("confirmPop").hidden')) && rp.inView && !rp.hid, T('Revert opens its question as a row inside the sheet'));
        await tapSel('#confirmNo'); await sleep(150);
        check(await ev('document.getElementById("confirmPop").hidden'), T('Cancel closes it'));
        // Copy
        await ev('window.__copied = null'); await tapSel('#btnCopy'); await wait('window.__copied !== null', 2000);
        check((await ev('window.__copied')) === (await ev('EP.App.editor().getValue()')), T('Copy puts the code on the clipboard'));
        // the cart picker
        await ev(`(function () { const s = document.getElementById('cartPick'); s.value = s.options[1].value; s.dispatchEvent(new Event('change', { bubbles: true })); })()`);
        await wait("EP.App.state.cartId !== 'last_ember'", 8000);
        const title = await ev(`document.querySelector('${M} .ph-mtitle').textContent`);
        check((await ev('EP.App.state.cartId')) === (await ev("document.getElementById('cartPick').value")) && title.length > 0 && title !== 'LAST EMBER', T('the cart picker switches the cart (' + await ev('EP.App.state.cartId') + ')'));
        await ev(`(function () { const s = document.getElementById('cartPick'); s.value = 'last_ember'; s.dispatchEvent(new Event('change', { bubbles: true })); })()`);
        await wait("EP.App.state.cartId === 'last_ember'", 8000); await sleep(300);

        // panels: Docs and Music from the menu, Saves and Log from the bar (or the menu)
        const panelOpen = async (label, id, want) => {
          await openMenu(kind);
          if (kind === 'bar' && (label === 'Saves' || label === 'Log')) { await closeAll(); await tapSel(label === 'Saves' ? '.ph-tab:nth-child(3)' : '.ph-tab:nth-child(4)'); }
          else await tapText(M, label);
          await sleep(500);
          const s = await stack(), pv = await vis('#' + id);
          check(s[s.length - 1] === want && (await ev(`document.getElementById('${id}').open`)) && !pv.hid && pv.w > 100 && !pv.inert, T(label + ' opens as a sheet with its real panel (stack ' + s.join('+') + ')'));
          await noScroll(T(label + ' sheet'));
          return s;
        };
        await panelOpen('Saves', 'savesPanel', 'saves');
        check(await ev("(function () { const b = document.getElementById('btnSavesExport'); const r = b.getBoundingClientRect(); return r.width > 0 && r.bottom <= innerHeight; })()"), T('the Saves buttons are on the screen'));
        await ev(`(function () { document.getElementById('savesKeepText').textContent = "Browsers may clear a page's data when space runs low."; document.getElementById('btnSavesKeep').hidden = false; document.getElementById('savesKeep').hidden = false; })()`);
        check(await ev("(function () { const t = document.getElementById('savesKeepText').getBoundingClientRect(), b = document.getElementById('btnSavesKeep').getBoundingClientRect(); return b.top >= t.bottom - 0.5 && b.right <= innerWidth; })()"), T('the keep-saves button sits on its own line under its text'));
        check(await ev("(function () { const n = document.getElementById('savesKeepText').firstChild, r = document.createRange(), tops = []; const words = n.textContent.split(' '); let at = 0; words.forEach(function (x) { r.setStart(n, at); r.setEnd(n, at + x.length); tops.push(Math.round(r.getBoundingClientRect().top)); at += x.length + 1; }); return tops.filter(function (t) { return t === tops[tops.length - 1]; }).length > 1; })()"), T('the last line of the keep text holds more than one word'));
        await shot('c_' + w + 'x' + h + '_saves');
        await panelOpen('Log', 'logPanel', 'log');
        await panelOpen('Docs', 'apiPanel', 'docs');
        check(await wait("document.querySelector('#docsGuide .doc-content, #docsGuide h2, #docsGuide .doc-nav')", 20000), T('the Docs guide loads inside the sheet'));
        await noScroll(T('docs sheet, guide loaded'));
        await panelOpen('Music', 'musicPanel', 'music');
        check(await wait("document.querySelector('#musicBody .mk-canvas')", 30000), T('the Music panel mounts inside the sheet'));
        await sleep(300);
        await noScroll(T('music sheet, mounted'));
        await closeAll();
        check(!(await ev("document.getElementById('musicPanel').open")) && !(await ev("document.getElementById('apiPanel').open")), T('closing a sheet closes its panel (the Music audition would stop)'));
      });
      await sect(T('history'), async () => {
        await closeAll();
        if (kind === 'bar') await tapSel('.ph-tab:nth-child(3)'); else { await tapSel('.ph-fab'); await sleep(350); await tapSel('.ph-head > .ph-ibtn:last-child'); await sleep(350); await tapText('.ph-edmenu', 'Saves'); }
        await sleep(400);
        check(await ev("!!(history.state && history.state.epPhone && history.state.epPhone.indexOf('saves') >= 0)"), T('opening a sheet pushes a history entry (' + JSON.stringify(await ev('history.state')) + ')'));
        await ev('history.back()'); await wait('EP.App.phone.stack().indexOf("saves") < 0', 3000); await sleep(250);
        check(!(await stack()).includes('saves') && (await ev('document.activeElement && document.activeElement.id')) !== 'btnSavesExport', T('Back closes the sheet'));
        await closeAll();
        if (kind === 'bar') await tapSel('.ph-tab:nth-child(4)'); else { await tapSel('.ph-fab'); await sleep(350); await tapSel('.ph-head > .ph-ibtn:last-child'); await sleep(350); await tapText('.ph-edmenu', 'Log'); }
        await sleep(400);
        await esc();
        const s2 = await stack();
        check(!s2.includes('log') && s2.length === (kind === 'bar' ? 0 : 1), T('Esc closes the sheet (stack ' + s2.join('+') + ')'));
        await closeAll();
        check((await ev('document.activeElement && document.activeElement.id')) === 'shell', T('focus returns to the shell once every sheet is closed'));
        // the editor: Esc in the code closes the sheet
        if (kind === 'bar') await tapSel('.ph-tab:nth-child(2)'); else await tapSel('.ph-fab');
        await sleep(400);
        await ev('EP.App.editor().focus()'); await sleep(100);
        await esc();
        check((await stack()).length === 0 && (await ev('document.activeElement && document.activeElement.id')) === 'shell', T('Esc in the code returns to the console'));
        // nested: code, then its menu; Back twice
        if (kind === 'bar') await tapSel('.ph-tab:nth-child(2)'); else await tapSel('.ph-fab');
        await sleep(400); await tapSel('.ph-head > .ph-ibtn:last-child'); await sleep(400);
        check(JSON.stringify(await stack()) === '["code","edmenu"]', T('the editor menu opens over the editor'));
        await ev('history.back()'); await wait('EP.App.phone.stack().length === 1', 3000);
        check(JSON.stringify(await stack()) === '["code"]', T('Back closes the menu and leaves the editor'));
        await ev('history.back()'); await wait('EP.App.phone.stack().length === 0', 3000);
        check((await stack()).length === 0, T('Back closes the editor'));
        // an editor action runs once the menu is gone: Find opens its bar with focus in the input
        if (kind === 'bar') await tapSel('.ph-tab:nth-child(2)'); else await tapSel('.ph-fab');
        await sleep(400); await tapSel('.ph-head > .ph-ibtn:last-child'); await sleep(400);
        await tapText('.ph-edmenu', 'Find'); await sleep(600);
        check(JSON.stringify(await stack()) === '["code"]' && await ev("(function () { const a = document.activeElement; return !!a && a.tagName === 'INPUT' && !!a.closest('.ide-find'); })()"), T('Find in the editor menu closes the menu and opens the find bar with its input focused'));
        await esc(); await sleep(200);
        check(JSON.stringify(await stack()) === '["code"]', T('Esc closes the find bar first and leaves the editor'));
        await closeAll();
      });
      await sect(T('history after a reload'), async () => {
        const reload = async () => { await g.send('Page.reload'); await wait('window.EP && EP.App && EP.App.state.loaded', 90000); await sleep(500); };
        for (const [name, closeSel] of [['saves', '.ph-full .ph-head .ph-ibtn'], ['code', '#workCol .ph-head .ph-ibtn']]) {
          await openSheet(name); await reload();
          check(JSON.stringify(await stack()) === '[]', T('a reload starts with no sheet open (was ' + name + ')'));
          await openSheet(name);
          await tapSel(closeSel); await wait('EP.App.phone.stack().length === 0', 3000); await sleep(350); await still();
          const hidden = await ev("(function () { const s = document.querySelector(" + JSON.stringify(name === 'code' ? '#workCol' : '.ph-full') + "); return getComputedStyle(s).visibility === 'hidden'; })()");
          check(JSON.stringify(await stack()) === '[]' && hidden, T('after a reload the close chevron of ' + name + ' closes it at the first tap'));
        }
        await openSheet(kind === 'bar' ? 'menu' : 'edmenu'); await reload();
        await openSheet('log'); await esc(); await sleep(450); await still();
        check(JSON.stringify(await stack()) === '[]', T('after a reload, Esc closes the Log sheet and does not bring back the menu (' + JSON.stringify(await stack()) + ')'));
        await openSheet('saves');
        await ev("document.querySelector('.ph-full .ph-head .ph-ibtn').click(); document.querySelector('.ph-full .ph-head .ph-ibtn').click()"); await sleep(800);
        check(await ev('location.search.indexOf("run=") >= 0'), T('two quick closes do not step back past the page (' + await ev('location.search') + ')'));
        await closeAll();
      });
      await sect(T('links'), async () => {
        await ev(`(function () { const ed = EP.App.editor(); ed.replaceAll('@entry fn entry() -> i32 {\\n  let a: i32 = ;\\n  return 1;\\n}\\n@on_tick fn tick() { cls(0); }\\n', { notify: true, kind: 'cmd' }); })()`);
        check(await wait('EP.App.state.errCount > 0', 10000), T('a syntax error is reported (' + await ev('EP.App.state.errCount') + ')'));
        const badge = await ev(`document.querySelector('${kind === 'bar' ? '.ph-tab:nth-child(2) .ph-badge' : '.ph-fab .ph-badge'}').textContent`);
        check(badge === String(await ev('EP.App.state.errCount')), T('the Code button carries the error count (' + badge + ')'));
        await closeAll();
        if (kind === 'bar') await tapSel('.ph-tab:nth-child(4)'); else { await tapSel('.ph-fab'); await sleep(350); await tapSel('.ph-head > .ph-ibtn:last-child'); await sleep(350); await tapText('.ph-edmenu', 'Log'); }
        await sleep(500);
        const link = await rect('#logList li.err button.link, #logList button.link');
        if (!link) { check(false, T('the log has a line link')); return; }
        await tap(link.cx, link.cy); await sleep(600);
        const s = await stack();
        check(s[s.length - 1] === 'code' && (await ev("document.activeElement === EP.App.editor().textarea")), T('a log link opens the editor with the caret on its line (stack ' + s.join('+') + ')'));
        await closeAll();
      });
      await sect(T('docs links'), async () => {
        const docsOpened = async (what) => {
          await sleep(500); await still();
          const s = await stack();
          check(s[s.length - 1] === 'docs' && (await ev("document.getElementById('apiPanel').open")), T(what + ': the sheet stack ends in docs (' + s.join('+') + ')'));
          await noScroll(T(what));
        };
        const before = errs().length;
        await closeAll();
        await tapSel('#infoBtn'); await sleep(300);
        await tapSel('#kmMore');
        await docsOpened('More keys in the ? card');
        await closeAll();
        await ev(`(function () { const ed = EP.App.editor(); ed.replaceAll('@entry fn entry() { cls(0); }\\n@on_tick fn tick() { cls(0); }\\n', { notify: true, kind: 'cmd' }); })()`);
        await openSheet('code');
        await ev(`(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.setSelectionRange(ta.value.indexOf('cls') + 1, ta.value.indexOf('cls') + 1); })()`);
        await keyPress('F12', 'F12', 123);
        await docsOpened('F12 on a native in the editor');
        check(errs().length === before, T('the docs links raised no console errors' + (errs().length > before ? ': ' + errs().slice(before, before + 2).join(' | ') : '')));
        await closeAll();
      });
    }

    // ---- the editor sheet: open and close, header, menu, typing, the error line, the soft keyboard ----
    const CODE = '@entry fn entry() { cls(0); }\n@on_tick fn tick() { cls(0); }\n' + Array.from({ length: 150 }, (_, i) => '// line ' + (i + 3)).join('\n') + '\n';
    for (const [w, h, kind] of [[390, 844, 'bar'], [375, 548, 'float'], [844, 390, 'float']]) {
      const T = (x) => w + 'x' + h + ' (' + kind + '): ' + x;
      if (!(await boot(w, h, { mobile: true }))) { check(false, T('the page loads')); continue; }
      const openCode = async () => { await closeAll(); if (kind === 'bar') await tapSel('.ph-tab:nth-child(2)'); else await tapSel('.ph-fab'); await wait('EP.App.phone.stack().length === 1', 3000); await sleep(350); await still(); };
      const shake = async () => { await ev('window.__vvFire()'); await sleep(450); await still(); };
      const keyboard = async (kb, top = 0) => { await ev(`window.__vv.h = innerHeight - ${kb} - ${top}; window.__vv.top = ${top}`); await shake(); };
      const noKeyboard = async () => { await ev('window.__vv.h = null; window.__vv.top = null'); await shake(); };
      const caretLine = () => ev('(function () { const ta = EP.App.editor().textarea; return ta.value.slice(0, ta.selectionStart).split("\\n").length; })()');
      await sect(T('editor sheet'), async () => {
        await closeAll(); await shot('m3_' + w + 'x' + h + '_closed');
        await openCode();
        await shot('m3_' + w + 'x' + h + '_open');
        const v = await vis('#workCol');
        check(v.inView && v.w === w && v.h === h && !v.hid && (await evj('EP.App.phone.stack()'))[0] === 'code', T('Code opens a full-height sheet over the console (' + Math.round(v.w) + 'x' + Math.round(v.h) + ')'));
        check(await ev("getComputedStyle(document.getElementById('workCol')).position === 'fixed' && getComputedStyle(document.getElementById('consoleCol')).visibility !== 'hidden'"), T('the sheet is fixed and the console stays rendered under it'));
        await noScroll(T('editor sheet open'));
        const hd = await evj(`(function () { const h = document.querySelector('#workCol > .ph-head'); return Array.prototype.filter.call(h.children, function (c) { return getComputedStyle(c).display !== 'none'; }).map(function (c) { const r = c.getBoundingClientRect(); return [c.className.split(' ')[0], c.getAttribute('aria-label') || c.textContent, r.width, r.height]; }); })()`);
        check(hd.map((c) => c[0]).join(',') === 'ph-ibtn,ph-slot,ph-ibtn,ph-ibtn' && hd[0][1] === 'Close the editor' && hd[2][1] === 'Find and replace' && hd[3][1] === 'Editor menu' && hd.filter((c) => c[0] === 'ph-ibtn').every((c) => c[2] >= 44 && c[3] >= 44), T('header: close, tab slot, find, overflow, each button at least 44 px (' + JSON.stringify(hd.map((c) => c[1])) + ')'));
        check((await ev("document.querySelector('.ph-slot .ph-title').textContent")) === (await ev('EP.App.session().active')), T('the slot shows the name of the open file, the one file of the cart'));
        await tapSel('.ph-head > .ph-ibtn:first-child'); await wait('EP.App.phone.stack().length === 0', 3000); await sleep(350); await still();
        check(!(await vis('#workCol')).inView || (await ev("getComputedStyle(document.getElementById('workCol')).visibility")) === 'hidden', T('the chevron closes the sheet'));
        await openCode();
        await ev('history.back()'); await wait('EP.App.phone.stack().length === 0', 3000); await sleep(350); await still();
        check((await stack()).length === 0 && (await ev("getComputedStyle(document.getElementById('workCol')).visibility")) === 'hidden', T('Back closes the sheet'));
        await openCode();
        await tapSel('.ph-head > .ph-ibtn:nth-last-child(2)'); await sleep(500);
        check(await ev("(function () { const a = document.activeElement; return !!a && a.tagName === 'INPUT' && !!a.closest('.ide-find'); })()"), T('the header Find button opens the find bar with focus in its field'));
        await esc(); await sleep(250);
        await openCode(); await tapSel('.ph-head > .ph-ibtn:last-child'); await sleep(450); await still();
        const items = await evj(`Array.prototype.filter.call(document.querySelectorAll('.ph-edmenu button'), function (b) { return b.offsetParent !== null; }).map(function (b) { return b.textContent.trim(); })`);
        const want = ['Find', 'Go to', 'Sprite', 'Files', 'Music', 'Undo', 'Redo'].concat(kind === 'bar' ? ['Pause'] : ['Pause', 'Reset', 'Saves', 'Log', 'Docs']);
        check(want.every((t) => items.includes(t)), T('the overflow menu has ' + want.join(', ') + (kind === 'bar' ? '' : ' and the rest of the menu') + (want.every((t) => items.includes(t)) ? '' : ' (got ' + items.join(', ') + ')')));
        await tapText('.ph-edmenu', 'Pause'); await wait('EP.App.state.paused', 2000);
        check(await ev("(function () { return Array.prototype.some.call(document.querySelectorAll('.ph-edmenu button'), function (b) { return b.offsetParent !== null && b.textContent.trim() === 'Run'; }); })()"), T('Pause in the sheet menu pauses the cart and the item says Run'));
        await tapText('.ph-edmenu', 'Run'); await wait('!EP.App.state.paused', 2000);
        await shot('m3_' + w + 'x' + h + '_overflow');
        await closeAll();
        await openCode();
        await ev("EP.App.editor().replaceAll(" + JSON.stringify(CODE) + ", { notify: true, kind: 'cmd' })");
        await wait('EP.App.state.errCount === 0 && EP.App.state.loaded', 8000);
        await ev('(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.setSelectionRange(0, 0); })()'); await sleep(250);
        const before = await ev('EP.App.editor().getValue()');
        await g.send('Input.insertText', { text: 'let' }); await sleep(200);
        check((await ev('EP.App.editor().getValue()')) === 'let' + before, T('typing inserts text at the caret'));
        const strip = await vis('.ide-strip');
        check(strip && !strip.hid && strip.h === 44 && Math.abs(strip.b - h) < 1.5, T('the key strip is 44 px high and pinned to the bottom edge (' + (strip && Math.round(strip.b)) + ' of ' + h + ')'));
        await tapText('.ide-strip', '{'); await sleep(200);
        check((await ev('EP.App.editor().getValue()')).startsWith('let{'), T('a strip key inserts its character'));
        await tapSel('.ide-strip button[aria-label=Undo]'); await sleep(200);
        await tapSel('.ide-strip button[aria-label=Undo]'); await sleep(200);
        check((await ev('EP.App.editor().getValue()')) === before, T('undo on the strip takes back the key and the typing'));
        await tapSel('.ide-strip button[aria-label=Redo]'); await sleep(200);
        check((await ev('EP.App.editor().getValue()')).startsWith('let'), T('redo on the strip puts the typing back'));
        await noScroll(T('typing'));
        await ev('EP.App.editor().replaceAll(' + JSON.stringify(CODE) + ", { notify: true, kind: 'cmd' })");
        const kb = Math.round(h * 0.4);
        const caretVisible = async (label) => {
          const m = await evj(`(function () { const ta = EP.App.editor().textarea, cs = getComputedStyle(ta), r = ta.getBoundingClientRect(), lh = parseFloat(cs.lineHeight), pt = parseFloat(cs.paddingTop); const line = ta.value.slice(0, ta.selectionStart).split('\\n').length; const y = r.top + pt + (line - 1) * lh - ta.scrollTop; const st = document.querySelector('.ide-strip'); const top = st && !st.hidden ? st.getBoundingClientRect().top : r.bottom; return { y: y, lh: lh, line: line, floor: Math.min(top, r.bottom), ceil: r.top, sh: ta.scrollTop }; })()`);
          check(m.y >= m.ceil - 0.5 && m.y + m.lh <= m.floor + 0.5, T(label + ': caret line ' + m.line + ' is in view (' + Math.round(m.y) + ' to ' + Math.round(m.y + m.lh) + ' between ' + Math.round(m.ceil) + ' and ' + Math.round(m.floor) + ')'));
        };
        await ev(`(function () { const ta = EP.App.editor().textarea; ta.focus(); const at = ta.value.indexOf('// line 120'); ta.setSelectionRange(at, at); })()`); await sleep(300);
        await keyboard(kb);
        const sheet = await vis('#workCol'), sb = await vis('#statusbar'), st2 = await vis('.ide-strip');
        check(Math.abs(sheet.h - (h - kb)) < 1 && Math.abs(sheet.y) < 1 && sb.b <= sheet.b + 0.5 && Math.abs(st2.b - (h - kb)) < 1.5, T('with a ' + kb + ' px keyboard the sheet is ' + Math.round(sheet.h) + ' px high and ends at the keyboard; the status line and the strip end there too (strip ' + Math.round(st2.b) + ')'));
        check(await ev("document.documentElement.hasAttribute('data-ph-kb')"), T('the shell marks the keyboard'));
        await caretVisible('keyboard up');
        await noScroll(T('keyboard up'));
        const landscape = w > h;
        const sbk = await vis('#statusbar'), stk = await vis('.ide-strip');
        if (landscape) check(sbk.hid, T('landscape with the key strip: the status line gives its row to the code'));
        else {
          const at = await ev(`(function () { const r = document.getElementById('statusbar').getBoundingClientRect(); const e = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2); return !!e && !!e.closest('#statusbar'); })()`);
          check(!sbk.hid && at && sbk.b <= stk.y + 0.5 && stk.y - sbk.b < 1.5, T('portrait with the key strip: the status line sits right above it and is not covered (' + Math.round(sbk.y) + ' to ' + Math.round(sbk.b) + ', strip from ' + Math.round(stk.y) + ')'));
        }
        await ev(`(function () { const k = document.createElement('div'); k.id = 'fakeKb'; k.style.cssText = 'position:fixed;left:0;right:0;bottom:0;height:${kb}px;background:#c9ccd3;z-index:99;display:flex;align-items:center;justify-content:center;font:600 14px sans-serif;color:#555'; k.textContent = 'simulated keyboard'; document.body.appendChild(k); })()`);
        await shot('m3_' + w + 'x' + h + '_keyboard');
        await ev("document.getElementById('fakeKb').remove()");
        await ev(`(function () { const ta = EP.App.editor().textarea; const at = ta.value.indexOf('// line 30'); ta.setSelectionRange(at, at); })()`); await sleep(200);
        await g.send('Input.insertText', { text: 'x' }); await sleep(300);
        await caretVisible('typing at line 30 with the keyboard up');
        await ev(`(function () { const ta = EP.App.editor().textarea; const at = ta.value.indexOf('// line 140'); ta.setSelectionRange(at, at); })()`); await sleep(200);
        await g.send('Input.insertText', { text: 'y' }); await sleep(300);
        await caretVisible('typing at line 140 with the keyboard up');
        await keyboard(kb, 40);                                 // iOS pans the visual viewport down when the keyboard opens
        const pan = await vis('#workCol');
        check(Math.abs(pan.y - 40) < 1 && Math.abs(pan.b - (h - kb)) < 1, T('a panned visual viewport (40 px down): the sheet sits at ' + Math.round(pan.y) + ' to ' + Math.round(pan.b)));
        await noKeyboard();
        const full = await vis('#workCol');
        check(full.h === h && full.y === 0 && !(await ev("document.documentElement.hasAttribute('data-ph-kb')")) && !(await ev("document.documentElement.style.getPropertyValue('--ph-kb-b')")), T('the keyboard closing gives the sheet back its full height'));
        await ev('EP.App.editor().textarea.blur()'); await sleep(200);
        // the layout viewport shrinking (an engine that resizes the page for the keyboard, interactive-widget=resizes-content)
        await ev(`(function () { const ta = EP.App.editor().textarea; ta.focus(); const at = ta.value.indexOf('// line 150'); ta.setSelectionRange(at, at); ta.scrollTop = Math.max(0, ta.scrollHeight - ta.clientHeight); })()`); await sleep(250);
        const lowY = await ev(`(function () { const ta = EP.App.editor().textarea, cs = getComputedStyle(ta), lh = parseFloat(cs.lineHeight), line = ta.value.slice(0, ta.selectionStart).split('\\n').length; return ta.getBoundingClientRect().top + parseFloat(cs.paddingTop) + (line - 1) * lh - ta.scrollTop; })()`);
        check(lowY > h * 0.55, T('before the shrink the caret line sits low in the full-height sheet (y ' + Math.round(lowY) + ' of ' + h + ')'));
        await setViewport(w, h - kb, { mobile: true }); await sleep(700); await still();
        const rs = await vis('#workCol');
        check(JSON.stringify(await stack()) === '["code"]' && Math.abs(rs.h - (h - kb)) < 1 && rs.y === 0, T('a layout viewport shrunk by the keyboard: the sheet follows it and stays open (' + Math.round(rs.h) + ' px)'));
        await caretVisible('layout viewport shrunk');
        await noScroll(T('layout viewport shrunk'));
        await setViewport(w, h, { mobile: true }); await sleep(700); await still();
        const back = await vis('#workCol');
        check(back.h === h && JSON.stringify(await stack()) === '["code"]', T('restored: the sheet is full height again (' + Math.round(back.h) + ')'));
        await ev('EP.App.editor().textarea.blur()');
        await ev(`(function () { const ed = EP.App.editor(); ed.replaceAll('@entry fn entry() -> i32 {\\n  let a: i32 = ;\\n  return 1;\\n}\\n@on_tick fn tick() { cls(0); }\\n', { notify: true, kind: 'cmd' }); const ta = ed.textarea; ta.setSelectionRange(ta.value.length, ta.value.length); })()`);
        check(await wait('EP.App.state.errCount > 0', 10000), T('a syntax error is reported'));
        await sleep(300);
        await closeAll();
        const badgeSel = kind === 'bar' ? '.ph-tab:nth-child(2) .ph-badge' : '.ph-fab .ph-badge';
        check((await ev(`document.querySelector('${badgeSel}').textContent`)) === String(await ev('EP.App.state.errCount')) && (await vis(badgeSel)).w > 0, T('the Code button shows the error count'));
        await openCode();
        const status = await ev("document.getElementById('statusText').textContent");
        check(/error/.test(status) && /#\d+/.test(status) && await ev("document.getElementById('statusbar').classList.contains('ph-has-errors')") && (await vis('.ph-errjump')).w >= 60, T('the status line says the errors and the build number, and offers the jump (' + status + ')'));
        await ev("document.getElementById('statusText').textContent = '2 errors \u00b7 still running build #123'");
        const fit = await evj(`(function () { const t = document.getElementById('statusText'); return { sw: t.scrollWidth, cw: t.clientWidth, chip: getComputedStyle(document.getElementById('statusChip')).display }; })()`);
        check(fit.sw <= fit.cw && fit.chip === 'none', T('with errors the status line shows a three-digit build number whole (' + fit.sw + ' in ' + fit.cw + ', chip ' + fit.chip + ')'));
        await shot('m3_' + w + 'x' + h + '_error');
        if (landscape) {
          await ev('(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.setSelectionRange(ta.value.length, ta.value.length); })()'); await sleep(300);
          const pill = await vis('.ph-herr');
          check(pill && !pill.hid && pill.w > 40 && pill.inView && (await vis('#statusbar')).hid, T('landscape with the key strip: the header shows a Go to error pill (' + (pill ? Math.round(pill.w) : 0) + ' px wide)'));
          await tapSel('.ph-herr'); await sleep(400);
          check((await caretLine()) === 2 && (await ev('document.activeElement === EP.App.editor().textarea')), T('the pill puts the caret on the first error (line ' + await caretLine() + ')'));
        }
        const bubbleShown = () => ev("(function () { const b = document.querySelector('.ed-bubble'); const cs = b && getComputedStyle(b); return !!b && cs.display !== 'none' && cs.visibility !== 'hidden'; })()");
        const bubbleVsLine = (n) => evj(`(function () { const ta = EP.App.editor().textarea, cs = getComputedStyle(ta), r = ta.getBoundingClientRect(), lh = parseFloat(cs.lineHeight), top = r.top + parseFloat(cs.paddingTop) + lh * (${n} - 1) - ta.scrollTop; const b = document.querySelector('.ed-bubble'), m = document.querySelector('.ed-bubble-msg'), br = b.getBoundingClientRect(); return { shown: getComputedStyle(b).visibility === 'visible', text: m.textContent, bt: br.top, bb: br.bottom, lt: top, lb: top + lh }; })()`);
        if (w <= h) {
          await ev('(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.setSelectionRange(ta.value.length, ta.value.length); })()'); await sleep(300);
          await keyboard(kb);
          await tapSel('#statusbar'); await sleep(500);
          check((await caretLine()) === 2 && (await ev('document.activeElement === EP.App.editor().textarea')), T('typing with the keyboard up: a tap on the status line goes to the first error (line ' + await caretLine() + ')'));
          await ev(`EP.App.editor().replaceAll('@entry fn entry() -> i32 {\\n  let a: i32 = 1;\\n  return 1;\\n}\\n@on_tick fn tick() { cls(0); }\\n', { notify: true, kind: 'cmd' })`);
          check(await wait('EP.App.state.errCount === 0', 8000), T('the line is fixed: no errors'));
          await ev('(function () { const ta = EP.App.editor().textarea; ta.focus(); const at = ta.value.indexOf(";", ta.value.indexOf("\\n") + 1); ta.setSelectionRange(at, at); })()');
          await keyPress('Backspace', 'Backspace', 8);
          check((await ev('EP.App.editor().textarea.value')).includes('i32 = ;'), T('the Backspace key press deleted the 1'));
          check(await wait('EP.App.state.errCount > 0', 8000), T('the error is back'));
          await sleep(700);
          await tapSel('.ph-errjump'); await sleep(500);
          const cover = await bubbleVsLine(2);
          check(cover.shown && (cover.bt >= cover.lb - 0.5 || cover.bb <= cover.lt + 0.5), T('keyboard up, caret on the error line, tap Go to error: the message does not cover that line (message ' + Math.round(cover.bt) + ' to ' + Math.round(cover.bb) + ', line ' + Math.round(cover.lt) + ' to ' + Math.round(cover.lb) + ')'));
          await g.send('Input.insertText', { text: ' ' }); await sleep(700);
          check(!(await bubbleShown()), T('typing hid the message'));
          await tapSel('.ed-dot'); await sleep(500);
          const viaDot = await bubbleVsLine(2);
          check(viaDot.shown && (viaDot.bt >= viaDot.lb - 0.5 || viaDot.bb <= viaDot.lt + 0.5), T('keyboard up, the message hidden: a tap on the error dot shows it clear of that line (message ' + Math.round(viaDot.bt) + ' to ' + Math.round(viaDot.bb) + ', line ' + Math.round(viaDot.lt) + ' to ' + Math.round(viaDot.lb) + ')'));
          await noKeyboard();
        }
        await ev('(function () { const ta = EP.App.editor().textarea; ta.blur(); ta.setSelectionRange(ta.value.length, ta.value.length); })()'); await sleep(250);
        const sbv = await vis('#statusbar');
        check(sbv.inView && sbv.h >= 44, T('the status line is in view above the bottom edge, 44 px high at least (' + Math.round(sbv.h) + ' px high)'));
        await tapSel('#statusbar'); await sleep(500);
        check((await caretLine()) === 2 && (await ev('document.activeElement === EP.App.editor().textarea')), T('a tap on the status line puts the caret on the first error (line ' + await caretLine() + ')'));
        await noScroll(T('error jump'));
        check(await bubbleShown(), T('the jump to an error opens its message'));
        await g.send('Input.insertText', { text: ' ' }); await sleep(300);
        check(!(await bubbleShown()), T('typing closes the message so it does not cover the next lines'));
        await ev('EP.App.editor().jumpTo(2, 1)'); await sleep(200);
        check(await bubbleShown(), T('the message opens again at the error line'));
        await tapText('.ide-strip', '{'); await sleep(200);
        check(!(await bubbleShown()), T('a strip key closes the message too'));
        await ev('EP.App.editor().jumpTo(2, 1)'); await sleep(200);
        check(await bubbleShown(), T('the message opens again before the strip Undo'));
        await tapSel('.ide-strip button[aria-label=Undo]'); await sleep(200);
        check(!(await bubbleShown()), T('the strip Undo closes the message too'));
        await ev('EP.App.editor().replaceAll("@entry fn entry() {\\n  let a: i32 = true;\\n  cls(0);\\n  let b: i32 = true;\\n}\\n@on_tick fn tick() { cls(0); }\\n", { notify: true, kind: "cmd" })');
        await wait('EP.App.state.errCount >= 2', 10000); await sleep(500);
        await ev('EP.App.editor().jumpTo(2, 1)'); await sleep(200);
        await tapSel('.ed-bubble-nav button[aria-label="Next error"]'); await sleep(300);
        await ev('EP.App.editor().textarea.blur()'); await sleep(250);
        await tapSel('.ph-errjump'); await sleep(500);
        const again = await bubbleVsLine(2);
        check((await caretLine()) === 2 && again.shown && /^line 2/.test(again.text) && (again.bt >= again.lb - 0.5 || again.bb <= again.lt + 0.5), T('after Next, Go to error shows the first error\'s message clear of its line (' + again.text.slice(0, 12) + ', message ' + Math.round(again.bt) + ' to ' + Math.round(again.bb) + ', line ' + Math.round(again.lt) + ' to ' + Math.round(again.lb) + ')'));
        await g.send('Input.insertText', { text: ' ' }); await sleep(300);
        await ev('EP.App.editor().jumpTo(3, 1)'); await sleep(300);
        check(!(await bubbleShown()), T('a jump to a line without an error leaves the message closed'));
        await ev('EP.App.editor().textarea.focus()'); await g.send('Input.insertText', { text: ' ' });
        await wait('EP.App.state.errCount >= 2', 10000); await sleep(700);
        await openSheet('log');
        const logLinks = () => ev("Array.prototype.map.call(document.querySelectorAll('#logList button.link'), function (b) { return b.textContent; }).join(',')");
        check(/line 4/.test(await logLinks()), T('the Log lists the second error with a line 4 link (' + await logLinks() + ')'));
        await tapText('#logList', 'line 4'); await wait("EP.App.phone.stack().join() === 'code'", 3000); await sleep(500);
        const viaLog = await bubbleVsLine(4);
        check((await caretLine()) === 4 && viaLog.shown && /^line 4/.test(viaLog.text) && (viaLog.bt >= viaLog.lb - 0.5 || viaLog.bb <= viaLog.lt + 0.5), T('the Log link to line 4 shows that error\'s message clear of the line (' + viaLog.text.slice(0, 12) + ', message ' + Math.round(viaLog.bt) + ' to ' + Math.round(viaLog.bb) + ', line ' + Math.round(viaLog.lt) + ' to ' + Math.round(viaLog.lb) + ')'));
        await ev('EP.App.editor().replaceAll(' + JSON.stringify(Array.from({ length: 1200 }, (_, i) => 'let v' + i + ': i32 = 1;').join('\n')) + ", { notify: false, kind: 'cmd' })"); await sleep(400);
        const gut = await evj(`(function () { const g = document.querySelector('.ed-gutter'), n = document.querySelector('.ed-nums'), m = document.createElement('span'); m.style.cssText = 'font:inherit;white-space:pre;position:absolute;visibility:hidden'; m.textContent = '0000'; n.appendChild(m); const digit = m.getBoundingClientRect().width; m.remove(); return { w: g.clientWidth, digit: digit, pad: parseFloat(getComputedStyle(n).paddingRight), digits: g.style.getPropertyValue('--ed-digits') }; })()`);
        check(gut.digits === '4' && gut.w >= gut.digit + gut.pad + 10, T('a four-digit line number has room beside the error dot (gutter ' + gut.w + ' px, digits ' + gut.digit.toFixed(1) + ' px, padding ' + gut.pad + ' px)'));
        await ev('EP.App.editor().replaceAll(' + JSON.stringify(CODE) + ", { notify: true, kind: 'cmd' })");
        await wait('EP.App.state.errCount === 0', 8000);
        await closeAll();
      });
    }

    // ---- files: the tab row, the Files sheet, and the file-aware Log links and Go to error on a phone ----
    const UTIL_BAD3 = 'fn helper() {\n  color(9);\n  let a: i32 = true;\n}\n';
    for (const [w, h, kind, kb] of [[390, 844, 'bar', 300], [375, 548, 'float', 220], [844, 390, 'float', 150]]) {
      const T = (x) => w + 'x' + h + ' (' + kind + ', files): ' + x;
      if (!(await boot(w, h, { mobile: true }))) { check(false, T('the page loads')); continue; }
      await sect(T('files'), async () => {
        const openCode = async () => { await closeAll(); if (kind === 'bar') await tapSel('.ph-tab:nth-child(2)'); else await tapSel('.ph-fab'); await wait('EP.App.phone.stack().length === 1', 3000); await sleep(350); await still(); };
        const shake = async () => { await ev('window.__vvFire()'); await sleep(450); await still(); };
        const keyboard = async () => { await ev(`window.__vv.h = innerHeight - ${kb}; window.__vv.top = 0`); await shake(); };
        const noKeyboard = async () => { await ev('window.__vv.h = null; window.__vv.top = null'); await shake(); };
        const caretLine = () => ev('(function () { const ta = EP.App.editor().textarea; return ta.value.slice(0, ta.selectionStart).split("\\n").length; })()');
        const active = () => ev('EP.App.session().active');
        const stackIs = (s) => wait(`EP.App.phone.stack().join() === ${JSON.stringify(s)}`, 3000);
        const bubbleOn = (n) => evj(`(function () { const ta = EP.App.editor().textarea, cs = getComputedStyle(ta), r = ta.getBoundingClientRect(), lh = parseFloat(cs.lineHeight), top = r.top + parseFloat(cs.paddingTop) + lh * (${n} - 1) - ta.scrollTop; const b = document.querySelector('.ed-bubble'), m = document.querySelector('.ed-bubble-msg'), br = b.getBoundingClientRect(); return { shown: getComputedStyle(b).visibility === 'visible', text: m.textContent, clear: br.top >= top + lh - 0.5 || br.bottom <= top + 0.5 }; })()`);
        const tabs = () => evj(`Array.prototype.map.call(document.querySelectorAll('#fileTabs .ft-tab'), function (t) { const n = t.querySelector('.ft-name').getBoundingClientRect(), s = document.querySelector('#fileTabs .ft-scroll').getBoundingClientRect(); return { name: t.querySelector('.ft-label').textContent, h: n.height, on: t.classList.contains('active'), err: (t.querySelector('.ft-err') || {}).textContent || '', dot: !!t.querySelector('.ft-dot'), inStrip: n.left >= s.left - 0.5 && n.right <= s.right + 0.5 }; })`);
        const tapTab = async (name) => {
          await still();
          const r = await evj(`(function () { const b = Array.prototype.filter.call(document.querySelectorAll('#fileTabs .ft-name'), function (x) { return x.querySelector('.ft-label').textContent === ${JSON.stringify(name)}; })[0]; if (!b) return null; const r = b.getBoundingClientRect(); return { cx: r.left + r.width / 2, cy: r.top + r.height / 2 }; })()`);
          if (!r) throw new Error('no tab ' + name);
          await tap(r.cx, r.cy); await sleep(300);
        };
        const tapLabel = async (label) => {
          await still();
          const r = await evj(`(function () { const b = document.querySelector('button[aria-label=' + ${JSON.stringify(JSON.stringify(label))} + ']'); if (!b) return null; b.scrollIntoView({ block: 'nearest' }); const r = b.getBoundingClientRect(); return { cx: r.left + r.width / 2, cy: r.top + r.height / 2 }; })()`);
          if (!r) throw new Error('no button ' + label);
          await tap(r.cx, r.cy); await sleep(250);
        };
        const openFiles = async () => {
          await tapSel('.ph-head > .ph-ibtn:last-child'); await sleep(450); await still();
          await tapText('.ph-edmenu', 'Files'); await stackIs('code,files'); await sleep(350); await still();
        };
        const newFile = async (name, withKeyboard) => {
          await openFiles();
          await tapText('#filesPanel', 'New file');
          check(await wait("document.activeElement && document.activeElement.classList.contains('ft-input')", 2000), T('New file puts the focus in the name field'));
          if (withKeyboard) await keyboard();
          if (withKeyboard) { const i = await vis('#filesPanel .ft-input'); const fh = h - kb; check(i.inView && i.b <= fh + 0.5, T('with the soft keyboard up the name field is in view (bottom ' + Math.round(i.b) + ' of ' + fh + ')')); }
          await g.send('Input.insertText', { text: name }); await keyPress('Enter', 'Enter', 13);
          await stackIs('code'); if (withKeyboard) await noKeyboard(); await sleep(300); await still();
        };
        const entry = await ev('EP.App.session().entry');
        const orig = await ev('EP.App.session().texts[EP.App.session().entry]');
        await openCode();
        check(await ev("getComputedStyle(document.getElementById('fileTabs')).display === 'none'"), T('one file: the editor sheet spends no row on tabs'));
        await openFiles();
        await noScroll(T('Files sheet'));
        const fv = await vis('#filesPanel');
        const rows = await evj(`Array.prototype.map.call(document.querySelectorAll('#filesPanel .ft-row'), function (r) { return r.textContent; })`);
        check(fv.inView && !fv.hid && rows.length === 1 && /entry/.test(rows[0]) && rows[0].indexOf(entry) === 0, T('the Files sheet lists the one file, marked entry (' + JSON.stringify(rows) + ')'));
        await shot('f_' + w + 'x' + h + '_files');
        await esc(); await stackIs('code');
        check(JSON.stringify(await stack()) === '["code"]', T('Esc closes the Files sheet'));
        await newFile('util', true);
        check((await active()) === 'util.ember', T('New file util makes util.ember the open file and returns to the editor'));
        const titled = () => ev("document.querySelector('.ph-slot .ph-title').textContent");
        check((await titled()) === 'util.ember', T('the header names the open file after New file (' + (await titled()) + ')'));
        let t = await tabs();
        const row = await vis('#fileTabs');
        check(t.length === 2 && row.inView && !row.hid && t.every((x) => x.h >= 40), T('two files: a row of tabs under the header, each at least 40 px tall (' + t.map((x) => x.name + ' ' + Math.round(x.h)).join(', ') + ')'));
        await noScroll(T('tab row'));
        await ev(`EP.App.editor().replaceAll(${JSON.stringify(UTIL_BAD3)}, { notify: true, kind: 'cmd' })`);
        await tapTab(entry);
        check((await active()) === entry && !(await ev("document.activeElement === EP.App.editor().textarea")), T('a tap on a tab shows that file without raising the keyboard'));
        check((await titled()) === entry, T('the header follows the tap to ' + entry + ' (' + (await titled()) + ')'));
        await ev(`EP.App.editor().replaceAll(${JSON.stringify('import "util.ember";\n' + '')} + EP.App.editor().getValue(), { notify: true, kind: 'cmd' })`);
        check(await wait('EP.App.state.errCount >= 1', 10000), T('the import brings the error of util.ember into the cart'));
        await sleep(500);
        t = await tabs();
        check(t.find((x) => x.name === 'util.ember').err === '1' && t.find((x) => x.name === entry).dot && !t.find((x) => x.name === entry).err, T('the util.ember tab shows its error badge and the entry tab its changed dot (' + JSON.stringify(t.map((x) => x.name + ':' + x.err + (x.dot ? '.' : ''))) + ')'));
        await openSheet('log');
        const links = await ev("Array.prototype.map.call(document.querySelectorAll('#logList button.link'), function (b) { return b.textContent; }).join(',')");
        check(/util\.ember:3/.test(links), T('the Log names the file in its link (' + links + ')'));
        await tapText('#logList', 'util.ember:3'); await stackIs('code'); await sleep(500);
        let bub = await bubbleOn(3);
        check((await active()) === 'util.ember' && (await caretLine()) === 3 && bub.shown && /^line 3/.test(bub.text) && bub.clear, T('the Log link util.ember:3 switches to that tab and shows its line-3 message clear of the line (' + bub.text.slice(0, 14) + ')'));
        await ev('EP.App.editor().textarea.blur()'); await tapTab(entry);
        await ev('EP.App.editor().textarea.blur()'); await sleep(250);
        await tapSel('.ph-errjump'); await sleep(600);
        bub = await bubbleOn(3);
        check((await active()) === 'util.ember' && (await caretLine()) === 3 && bub.shown && bub.clear, T('Go to error from a file without errors opens the file that has one, at its line (' + (await active()) + ' line ' + (await caretLine()) + ')'));
        for (const n of ['aa', 'bb', 'cc', 'dd']) await newFile(n, false);
        t = await tabs();
        const over = await ev("(function () { const s = document.querySelector('#fileTabs .ft-scroll'); return s.scrollWidth > s.clientWidth + 1; })()");
        check(t.length === 6 && (over || w > 500) && t.find((x) => x.on).name === 'dd.ember' && t.find((x) => x.on).inStrip, T('six files ' + (over ? 'scroll sideways' : 'fit the row') + ', and the new active tab is in view'));
        await noScroll(T('six tabs'));
        await openFiles();
        await tapText('#filesPanel', entry); await stackIs('code'); await sleep(400);
        t = await tabs();
        check((await active()) === entry && t.find((x) => x.on).inStrip, T('picking ' + entry + ' in the Files list switches to it and scrolls its tab into view'));
        await openFiles();
        await noScroll(T('Files sheet with six files'));
        await tapLabel('Duplicate dd.ember'); await stackIs('code'); await sleep(300);
        check((await active()) === 'dd-copy.ember', T('Duplicate adds dd-copy.ember and opens it'));
        await openFiles();
        await tapLabel('Delete dd-copy.ember');
        const ask = await vis('#filesPanel .ft-ask');
        check(ask && ask.inView && !ask.hid, T('Delete asks inside the sheet, in view'));
        await tapText('#filesPanel .ft-ask', 'Delete'); await sleep(300);
        check(!(await ev("EP.App.session().order.indexOf('dd-copy.ember') >= 0")), T('Delete removes the file'));
        await tapLabel('Rename dd.ember'); await keyboard();
        await g.send('Input.insertText', { text: 'ee' }); await keyPress('Enter', 'Enter', 13); await noKeyboard();
        check((await ev('EP.App.session().order.join()')).indexOf('ee.ember') > 0 && !(await ev("EP.App.session().order.indexOf('dd.ember') >= 0")), T('Rename with the keyboard up renames the file (' + await ev('EP.App.session().order.join()') + ')'));
        await noScroll(T('after the file operations'));
        await closeAll();
      });
    }

    // ---- reduced motion: the sheets appear without sliding ----
    for (const [w, h, openers] of [[390, 844, ['.ph-tab:nth-child(2)', '.ph-tab:nth-child(5)']], [375, 548, ['.ph-fab']]]) {
      if (!(await boot(w, h, { mobile: true }))) { check(false, w + 'x' + h + ': the page loads'); continue; }
      await sect(w + 'x' + h + ' reduced motion', async () => {
        await g.send('Emulation.setEmulatedMedia', { features: [{ name: 'pointer', value: 'coarse' }, { name: 'hover', value: 'none' }, { name: 'prefers-reduced-motion', value: 'reduce' }] });
        await sleep(200);
        const running = () => ev("document.getAnimations().filter(function (a) { return a instanceof CSSTransition && a.playState === 'running'; }).length");
        for (const sel of openers) {
          await closeAll();
          await tapSel(sel); await wait('EP.App.phone.stack().length === 1', 3000);
          check((await running()) === 0, w + 'x' + h + ': opening ' + (await stack()).join('') + ' from ' + sel + ' starts no transition under reduced motion');
        }
        await closeAll();
      });
    }

    // ---- the safe-area inset: a 34 px home indicator under the bar ----
    if (await boot(390, 844, { mobile: true })) {
      await sect('inset', async () => {
        await ev("document.documentElement.style.setProperty('--ph-inset-b', '34px'); window.dispatchEvent(new Event('resize'))"); await sleep(400);
        const bar = await rect('.ph-bar-el'), sel = await rect('#btnSelect'), tab = await rect('.ph-tab');
        check(Math.abs(bar.h - 92) < 0.5 && Math.abs(bar.b - 844) < 0.5 && tab.b <= 844 - 34 + 0.5 && bar.y - sel.b - TAP_REACH >= MIN_CLEAR, '390x844 with a 34 px inset: the bar is 58 px plus the inset, its buttons clear the indicator, and there are ' + (bar.y - sel.b).toFixed(1) + ' px under SELECT');
        await noScroll('390x844 with an inset');
        await ev("document.documentElement.style.removeProperty('--ph-inset-b')");
      });
    }
    if (await boot(375, 548, { mobile: true })) {
      await sect('inset float', async () => {
        await ev("document.documentElement.style.setProperty('--ph-inset-b', '34px'); window.dispatchEvent(new Event('resize'))"); await sleep(400);
        const fab = await rect('.ph-fab'), sh = await rect('#shell');
        check(await ev("document.documentElement.classList.contains('ph-float')") && fab.b <= 548 - 34 + 0.5 && fab.y >= sh.b, '375x548 with a 34 px inset: still no bar, the Code button sits above the indicator and under the shell');
        await noScroll('375x548 with an inset');
      });
    }

    // ---- the browser's toolbar sliding in and out near the bar/float edge: the chrome holds (390 wide: a bar from 590 px, kept down to 559) ----
    if (await boot(390, 600, { mobile: true })) {
      await sect('edge hysteresis', async () => {
        await ev("window.__flips = 0; new MutationObserver(function () { window.__flips++; }).observe(document.documentElement, { attributes: true, attributeFilter: ['class'] })");
        const chrome = () => evj('EP.App.phone.chrome()');
        const at = async (h) => { await setViewport(390, h, { mobile: true }); await sleep(450); await still(); return chrome(); };
        check((await chrome()) === 'bar', '390x600: a bar');
        const seen = [];
        for (const h of [575, 600, 562, 595, 570]) seen.push(await at(h));
        const flips = await ev('window.__flips');
        check(seen.every((c) => c === 'bar') && flips === 0, 'toolbar sliding between 600 and 562 px tall keeps the bar and never touches the chrome classes (' + seen.join(',') + ', ' + flips + ' class changes)');
        await noScroll('390x570 kept bar');
        const sel = await rect('#btnSelect'), bar = await rect('.ph-bar-el');
        check(bar.y - sel.b - TAP_REACH >= MIN_CLEAR, '390x570 kept bar: SELECT\'s tap zone is ' + (bar.y - sel.b - TAP_REACH).toFixed(1) + ' px above the bar (the show band is ' + MIN_CLEAR + ')');
        check((await at(552)) === 'float', '390x552 is past the kept band: the floating button');
        const back = [await at(575), await at(585)];
        check(back.every((c) => c === 'float') && (await at(595)) === 'bar', 'back up, a float stays a float until 590 px (' + back.join(',') + ') and then becomes a bar');
      });
    }

    // ---- the menu bodies fit without scrolling in landscape, with and without iPhone landscape insets ----
    for (const [w, h, ins] of [[844, 390, null], [844, 390, [0, 47, 21, 47]], [667, 375, null], [640, 360, null], [740, 360, null], [568, 320, null], [320, 568, null], [360, 560, null], [360, 640, null]]) {
      const T = (x) => w + 'x' + h + (ins ? ' with insets ' + ins.join('/') : '') + ': ' + x;
      if (!(await boot(w, h, { mobile: true }))) { check(false, T('the page loads')); continue; }
      await sect(T('menu fit'), async () => {
        if (ins) {
          await ev(`(function () { const s = document.documentElement.style; ['t', 'r', 'b', 'l'].forEach(function (k, i) { s.setProperty('--ph-inset-' + k, ${JSON.stringify(ins)}[i] + 'px'); }); window.dispatchEvent(new Event('resize')); })()`);
          await sleep(400);
        }
        const bar = (await evj('EP.App.phone.chrome()')) === 'bar';
        if (bar) await openSheet('menu'); else { await openSheet('code'); await openSheet('edmenu'); }
        const m = await evj(`(function () { const b = document.querySelector('${bar ? '.ph-menu' : '.ph-edmenu'} .ph-mbody'); const lab = document.getElementById('chkKeep').parentNode, lcs = getComputedStyle(lab), k = lab.getBoundingClientRect(), t = document.querySelector('#chkKeep ~ span').getBoundingClientRect(); return { sh: b.scrollHeight, ch: b.clientHeight, keepH: k.height, textH: t.height, sw: lab.scrollWidth, cw: lab.clientWidth, textR: t.right, boxR: k.right - parseFloat(lcs.borderRightWidth) - parseFloat(lcs.paddingRight) }; })()`);
        if (w > h && h >= 360) check(m.sh <= m.ch, T('the editor menu body does not scroll (' + m.sh + ' in ' + m.ch + ')'));
        check(m.keepH > 20 && m.textH > 0 && m.textH < 20, T('Keep state is shown, on one line (' + m.textH.toFixed(0) + ' px high)'));
        check(m.sw <= m.cw && m.textR <= m.boxR + 0.5, T('Keep state fits its button across (' + m.sw + ' in ' + m.cw + ', text ends ' + (m.boxR - m.textR).toFixed(1) + ' px inside the padding box)'));
        await shot('menu_' + w + 'x' + h + (ins ? '_inset' : ''));
        await closeAll();
      });
    }

    // ---- the narrowest phone: the status line keeps a short Go to pill and the build number ----
    if (await boot(320, 568, { mobile: true })) {
      await sect('320x568 error pill', async () => {
        await openSheet('code');
        await ev(`EP.App.editor().replaceAll('@entry fn entry() -> i32 {\\n  let a: i32 = ;\\n  return 1;\\n}\\n@on_tick fn tick() { cls(0); }\\n', { notify: true, kind: 'cmd' })`);
        check(await wait('EP.App.state.errCount > 0', 10000), '320x568: a syntax error is reported');
        await sleep(300);
        await ev("document.getElementById('statusText').textContent = '2 errors \u00b7 still running build #123'");
        const n = await evj(`(function () { const p = document.querySelector('.ph-errjump'), t = document.getElementById('statusText'); return { w: p.getBoundingClientRect().width, label: p.getAttribute('aria-label'), fs: getComputedStyle(p).fontSize, sw: t.scrollWidth, cw: t.clientWidth }; })()`);
        check(n.w <= 70 && n.fs === '0px' && n.label === 'Go to error', '320x568: the pill reads Go to and is short (' + n.w.toFixed(0) + ' px wide, font ' + n.fs + ', label ' + n.label + ')');
        check(n.sw <= n.cw, '320x568: the status text shows whole beside the pill (' + n.sw + ' in ' + n.cw + ')');
        await shot('m3_320x568_error');
        await closeAll();
      });
    }

    // ---- a rotation with a sheet open; leaving app mode puts every control back ----
    if (await boot(390, 844, { mobile: true })) {
      await sect('resize', async () => {
        const sig = () => evj(`(function () { const kids = function (sel) { return Array.prototype.map.call(document.querySelector(sel).children, function (c) { return c.id || c.className || c.tagName; }); }; return { toolbar: kids('#toolbar'), work: kids('#workCol').filter(function (c) { return c.indexOf('ph-') < 0; }), sound: kids('.tb-sound'), screen: kids('.tb-screen'), revert: kids('.tb-revert'), field: kids('.tb-field') }; })()`);
        await tapSel('.ph-tab:nth-child(3)'); await sleep(400);
        await setViewport(844, 390, { mobile: true }); await sleep(600);
        const s1 = await stack(), c1 = await ev("document.documentElement.classList.contains('ph-float')");
        check(JSON.stringify(s1) === '["saves"]' && c1 && (await ev('document.getElementById("savesPanel").open')), 'rotating to landscape keeps the Saves sheet open and switches to the floating button');
        await noScroll('landscape with a sheet');
        const holds = (sel) => ev(`(function () { const s = document.querySelector(${JSON.stringify(sel)}); return !!s && s.classList.contains('ph-open') && ['btnRun', 'btnSound', 'cartPick'].every(function (id) { const e = document.getElementById(id); const r = e.getBoundingClientRect(); return s.contains(e) && r.width > 0 && r.height > 0; }); })()`);
        await closeAll(); await openMenu('float'); await sleep(300);
        check(await ev("!!document.getElementById('btnRun').closest('.ph-edmenu')"), 'in landscape the menu lives in the editor menu');
        await setViewport(390, 844, { mobile: true }); await sleep(500);
        check(JSON.stringify(await stack()) === '["code","edmenu"]' && (await holds('.ph-edmenu')) && (await evj('EP.App.phone.chrome()')) === 'float', 'rotating to portrait with the editor menu open: the menu keeps its controls and the chrome waits');
        await closeTopAndWait();
        check((await evj('EP.App.phone.chrome()')) === 'bar' && !!(await ev("document.getElementById('btnRun').closest('.ph-menu')")), 'once the editor menu is closed the bar and the More sheet take the controls');
        await closeAll(); await sleep(300);
        await openMenu('bar');
        await setViewport(844, 390, { mobile: true }); await sleep(600);
        check(JSON.stringify(await stack()) === '["menu"]' && (await holds('.ph-menu')) && (await evj('EP.App.phone.chrome()')) === 'bar', 'rotating to landscape with More open: the sheet keeps all its controls and the chrome waits');
        check(await ev("getComputedStyle(document.querySelector('.ph-bar-el')).display === 'none' && document.getElementById('shell').getBoundingClientRect().bottom <= innerHeight"), 'landscape with More open: the bar is hidden and the console under the scrim has the landscape size');
        await noScroll('landscape with More open');
        await closeAll(); await sleep(500);
        check((await evj('EP.App.phone.chrome()')) === 'float' && !!(await ev("document.getElementById('btnRun').closest('.ph-edmenu')")), 'once More is closed the floating button and the editor menu take the controls');
        await setViewport(390, 760, { mobile: true }); await sleep(600);
        check((await evj('EP.App.phone.chrome()')) === 'bar', '390x760 is a bar (setup for the shrink)');
        await openMenu('bar');
        await setViewport(390, 540, { mobile: true }); await sleep(600);
        check(JSON.stringify(await stack()) === '["menu"]' && (await holds('.ph-menu')), 'a same-width shrink to 390x540 with More open: the sheet keeps all its controls');
        await closeAll(); await sleep(500);
        check((await evj('EP.App.phone.chrome()')) === 'float', 'after More closes the shrink takes effect (no bar at 390x540)');
        await setViewport(390, 844, { mobile: true }); await sleep(600);
        await setViewport(1280, 900, { mobile: false }); await sleep(600);
        const off = await evj(`(function () { const c = document.documentElement.classList; return { ph: c.contains('ph') || c.contains('ph-bar') || c.contains('ph-float'), inert: document.querySelectorAll('[inert]').length, sh: document.scrollingElement.scrollHeight > innerHeight, style: document.documentElement.getAttribute('style') }; })()`);
        check(!off.ph && off.inert === 0, 'widening to 1280 leaves app mode (no class, nothing inert)');
        const sigOff = await sig();
        await boot(1280, 900, { mobile: false });
        const sigFresh = await sig();
        check(JSON.stringify(sigOff) === JSON.stringify(sigFresh), 'after a visit to app mode the toolbar, the work column and the popover rows hold the same nodes in the same order as a page that never left desktop');
        await setViewport(390, 844, { mobile: true }); await sleep(600);
        check(await ev("document.documentElement.classList.contains('ph-bar') && !!document.getElementById('btnRun').closest('.ph-menu') && !!document.getElementById('musicPanel').closest('.ph-sheet')"), 'coming back from desktop width, the controls and the panels are in the sheets again');
      });
    }


    // ---- the desktop is unchanged: pixel compare with the tree before the shell ----
    if (!BASE) info('desktop: BASE is not set, the pixel compare is skipped');
    else {
      const HIDE = `(function () { const st = document.createElement('style'); st.textContent = '*, *::before, *::after { animation: none !important; transition: none !important; caret-color: transparent !important; } #stack, #perf, .ov { visibility: hidden !important; } #statusText { visibility: hidden !important; }'; document.head.appendChild(st); })()`;
      const grab = async (url, w, h) => {
        await setViewport(w, h, { mobile: false, dpr: 1 });
        await g.nav(url + '?first=1');
        await ev("localStorage.clear(); localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({ cart: 'last_ember', screen: 'soft', floor: 0 }))");
        await g.nav(url + '?run=desktop');
        await wait('window.EP && EP.App && EP.App.state.loaded', 90000); await sleep(500);
        await ev(HIDE); await ev('document.activeElement && document.activeElement.blur()'); await sleep(300);
        const r = await g.send('Page.captureScreenshot', { format: 'png', captureBeyondViewport: true });
        return Buffer.from(r.result.data, 'base64');
      };
      for (const [w, h] of [[1280, 900], [980, 800], [700, 900]]) {
        await sect('desktop ' + w, async () => {
          const a = decodePng(await grab(URL_BASE, w, h)), bBuf = await grab(URL0, w, h), b = decodePng(bBuf);
          let diff = 0, first = '';
          if (a.w !== b.w || a.h !== b.h) diff = -1;
          else for (let i = 0; i < a.px.length; i += 3) if (a.px[i] !== b.px[i] || a.px[i + 1] !== b.px[i + 1] || a.px[i + 2] !== b.px[i + 2]) { if (!first) first = 'first at pixel ' + ((i / 3) % a.w) + ',' + Math.floor(i / 3 / a.w); diff++; }
          check(diff === 0, w + 'x' + h + ': the page is pixel-identical to the tree before the shell (' + (diff < 0 ? 'sizes differ ' + a.w + 'x' + a.h + ' and ' + b.w + 'x' + b.h : diff + ' pixels differ of ' + a.w * a.h + (first ? ', ' + first : '')) + ')');
          if (diff) fs.writeFileSync(path.join(shots, 'desktop_' + w + '_new.png'), bBuf);
        });
      }
    }

    if (BASE) {
      const typingRects = async (url, w, h) => {
        await g.send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 1, mobile: false });
        await g.send('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 5 });
        await g.send('Emulation.setEmulatedMedia', { features: [{ name: 'pointer', value: 'coarse' }, { name: 'hover', value: 'none' }] });
        await g.nav(url + '?first=1');
        await ev("localStorage.clear(); localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({ cart: 'last_ember', screen: 'soft', floor: 0 }))");
        await g.nav(url + '?run=coarse');
        await wait('window.EP && EP.App && EP.App.state.loaded', 90000); await sleep(500);
        await ev("EP.App.editor().textarea.focus()"); await sleep(500);
        return evj(`(function () { const r = function (s) { const e = document.querySelector(s); if (!e) return null; const b = e.getBoundingClientRect(); return [b.top, b.height, getComputedStyle(e).display, getComputedStyle(e).marginBottom]; }; const st = document.querySelector('.ide-strip'); return { strip: !!st && !st.hidden, bar: r('#statusbar'), saves: r('#savesPanel') }; })()`);
      };
      for (const [w, h] of [[1024, 768], [768, 1024]]) {
        await sect('desktop coarse ' + w, async () => {
          const a = await typingRects(URL_BASE, w, h), b = await typingRects(URL0, w, h);
          check(a.strip && JSON.stringify(a) === JSON.stringify(b), w + 'x' + h + ' desktop layout, coarse pointer, typing: the status bar and panels sit where they did before the shell (strip ' + a.strip + ', ' + JSON.stringify(b) + ')');
        });
      }
    }

    check(errs().length === 0, 'no console errors so far' + (errs().length ? ': ' + errs().slice(0, 3).join(' | ') : ''));
  } catch (e) {
    check(false, 'the check threw: ' + String(e && e.stack || e).slice(0, 400));
  }
  g.close();
}

try { await main(); } finally { await stopShell(); srv.close(); }
console.log('     load ' + load());
console.log(fails ? 'phone_check: ' + fails + ' of ' + checks + ' FAILED' : 'phone_check: PASS (' + checks + ' checks)');
process.exit(fails ? 1 : 0);
