// node phone_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP with a phone
// emulated (mobile, touch, coarse pointer) and checks the phone shell (web/console/phone_shell.js, plan_RETRO_CONSOLE 4.B.3).
//   HS=/path/to/chrome-headless-shell OUT=/some/dir [PORT=9853 DBG=9855] [BASE=/path/to/a/tree/before/the/shell] node tools/page_check/phone_check.mjs [repo_root]
// It serves the repo on PORT (and BASE, when given, under /__base/) and prints one line per check (ok / FAIL); exit 1 on a failure.
// Screenshots go to OUT/shots. Sections:
//   modes     the app-mode class and the chrome (bar or float) at 360x640, 375x667, 390x844, 393x852, 412x915, 430x932, 844x390, 667x375
//   fit       at each size and in every state (console, each sheet, the editor, its menu) the page does not scroll: scrollHeight equals the
//             viewport, nothing sideways, scroll position 0
//   geometry  bar: the gap from SELECT's bottom edge to the bar, and the bar against the viewport (also with a 34 px safe-area inset);
//             float: the floating button against the shell, D-pad, A, B, START and SELECT (with their tap zones) and the viewport
//   controls  every bar and menu control: Play, Code, Saves, Log, More, Pause, Reset, Keep, Screen, Sound and volume, Docs, Music, Copy,
//             Revert, the cart picker, the editor menu; and the game keeps running under a sheet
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

const SIZES = [[360, 640, 'float'], [375, 667, 'float'], [390, 844, 'bar'], [393, 852, 'bar'], [412, 915, 'bar'], [430, 932, 'bar'], [844, 390, 'float'], [667, 375, 'float']];
const MIN_CLEAR = 32;                 // px under SELECT's tap zone (16 px below its drawn edge), whatever the history of the bar
const TAP_REACH = 16;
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
    await g.send('Network.enable');
    await g.send('Network.setBlockedURLs', { urls: ['*fonts.googleapis.com*', '*fonts.gstatic.com*'] });
    console.log('     load ' + load());

    const modeTable = [];
    for (const [w, h, want] of SIZES) {
      const T = (s) => w + 'x' + h + ': ' + s;
      const loaded = await boot(w, h, { mobile: true });
      if (!loaded) { check(false, T('the page loads' + (g.logs().length ? ' (' + g.logs().slice(0, 3).join(' | ').slice(0, 300) + ')' : ''))); continue; }
      await sect(T('section'), async () => {
        // ---- modes ----
        const m = await evj(`(function () { const c = document.documentElement.classList; return { app: c.contains('ph'), bar: c.contains('ph-bar'), flt: c.contains('ph-float'), place: document.documentElement.getAttribute('data-ph-place'), coarse: matchMedia('(pointer: coarse)').matches, L: EP.App.phone.layout(), vw: innerWidth, vh: innerHeight }; })()`);
        const got = m.bar ? 'bar' : m.flt ? 'float' : 'none';
        modeTable.push([w + 'x' + h, got, m.place, m.L && m.L.sw.toFixed(1), m.L && m.L.gap.toFixed(1)]);
        check(m.coarse && m.app && got === want && m.vw === w && m.vh === h, T('app mode, chrome ' + got + (got === want ? '' : ' (expected ' + want + ')') + ', pointer coarse ' + m.coarse));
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


    // ---- the controls, in a phone with a bar (390x844) and one without (375x667) ----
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
    for (const [w, h, kind] of [[390, 844, 'bar'], [375, 667, 'float']]) {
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
    if (await boot(375, 667, { mobile: true })) {
      await sect('inset float', async () => {
        await ev("document.documentElement.style.setProperty('--ph-inset-b', '34px'); window.dispatchEvent(new Event('resize'))"); await sleep(400);
        const fab = await rect('.ph-fab'), sh = await rect('#shell');
        check(await ev("document.documentElement.classList.contains('ph-float')") && fab.b <= 667 - 34 + 0.5 && fab.y >= sh.b, '375x667 with a 34 px inset: still no bar, the Code button sits above the indicator and under the shell');
        await noScroll('375x667 with an inset');
      });
    }

    // ---- the menu bodies fit without scrolling in landscape, with and without iPhone landscape insets ----
    for (const [w, h, ins] of [[844, 390, null], [844, 390, [0, 47, 21, 47]], [667, 375, null]]) {
      const T = (x) => w + 'x' + h + (ins ? ' with insets ' + ins.join('/') : '') + ': ' + x;
      if (!(await boot(w, h, { mobile: true }))) { check(false, T('the page loads')); continue; }
      await sect(T('menu fit'), async () => {
        if (ins) {
          await ev(`(function () { const s = document.documentElement.style; ['t', 'r', 'b', 'l'].forEach(function (k, i) { s.setProperty('--ph-inset-' + k, ${JSON.stringify(ins)}[i] + 'px'); }); window.dispatchEvent(new Event('resize')); })()`);
          await sleep(400);
        }
        await openSheet('code'); await openSheet('edmenu');
        const m = await evj(`(function () { const b = document.querySelector('.ph-edmenu .ph-mbody'); const k = document.getElementById('chkKeep').parentNode.getBoundingClientRect(), t = document.querySelector('#chkKeep ~ span').getBoundingClientRect(); return { sh: b.scrollHeight, ch: b.clientHeight, keepH: k.height, textH: t.height }; })()`);
        check(m.sh <= m.ch, T('the editor menu body does not scroll (' + m.sh + ' in ' + m.ch + ')'));
        check(m.textH < 20, T('Keep state stays on one line (' + m.textH.toFixed(0) + ' px high)'));
        await shot('menu_' + w + 'x' + h + (ins ? '_inset' : ''));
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
        await setViewport(390, 700, { mobile: true }); await sleep(600);
        check(JSON.stringify(await stack()) === '["menu"]' && (await holds('.ph-menu')), 'a same-width shrink to 390x700 with More open: the sheet keeps all its controls');
        await closeAll(); await sleep(500);
        check((await evj('EP.App.phone.chrome()')) === 'float', 'after More closes the shrink takes effect (no bar at 390x700)');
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
