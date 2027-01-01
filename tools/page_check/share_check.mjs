// node share_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP and checks sharing,
// import and export and My carts (plan_RETRO_CONSOLE 4.B.17).
//   HS=/path/to/chrome-headless-shell OUT=/some/dir [PORT=9751 DBG=9753] [ONLY=menu,review1 for some sections] [SHOTS=/dir for the pictures] node tools/page_check/share_check.mjs [repo_root]
// It starts its own node http server on PORT and headless shells with remote debugging ports DBG and DBG+2 (a second, empty profile
// opens the shared links), prints one line per check (ok / FAIL) and exits 1 on a failure. Never the user's browser.
// Both modules run: the wasm EH one, then the wasm2js one (?js=1, because a #js hash would take the place of the share fragment);
// ONLYEH=1 for the first only. Sections: menu, preview (read-only, storage untouched), save-as, conflicts, nocompress, toobig, cut,
// hostile, inject, hashchange, embed, embedcode, downloads, hung, stock, mine, review1, review2, round3, round31, phone.
if (typeof WebSocket === 'undefined') {   // node 20 has the WebSocket client behind a flag: run again with it
  const { spawnSync } = await import('node:child_process');
  const again = spawnSync(process.execPath, ['--experimental-websocket', ...process.argv.slice(1)], { stdio: 'inherit' });
  process.exit(again.status === null ? 1 : again.status);
}
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import zlib from 'node:zlib';
import { createRequire } from 'node:module';
import { launch, sleep, endBrowser } from '../display/gl/cdp.mjs';
import { makePress } from './press.mjs';
import CT from '../../console/tests/cart_text.cjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9751), DBG = +(process.env.DBG || 9753), DBG2 = DBG + 2;
const SHOTS = process.env.SHOTS || path.join(OUT, 'shots');
fs.mkdirSync(SHOTS, { recursive: true }); fs.mkdirSync(path.join(OUT, 'dl'), { recursive: true });

const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.md': 'text/markdown' };
const srv = http.createServer((q, r) => {
  let u = '/';
  try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }
  const f = path.join(root, u);
  if (!(f === root || f.startsWith(root + path.sep)) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  r.end(fs.readFileSync(f));
}).listen(PORT, '127.0.0.1');
const BASE = 'http://127.0.0.1:' + PORT + '/web/console/index.html';
const NS = 'ember-pocket:v1:';
let fails = 0, checks = 0;
function check(cond, msg) { checks++; console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; }
const load = () => os.loadavg()[0].toFixed(1);
const cartText = (n) => CT.readCartFile(path.join(root, 'console', 'carts', n + '.ember'));
const HELLO = cartText('hello'), LAST = cartText('last_ember'), HOME = cartText('homefire');

const stopShell = (port) => endBrowser(port);

const A = await launch(path.join(OUT, '.profile'), DBG);
const B = await launch(path.join(OUT, '.profile2'), DBG2);
const mk = (g) => {
  const ev = (e) => g.ev(e);
  const evj = async (e) => JSON.parse(await g.ev('JSON.stringify(' + e + ')'));
  const waitFor = async (fn, ms = 8000, step = 25) => {
    const end = Date.now() + ms;
    for (;;) {
      if (await fn()) return true;
      if (Date.now() >= end) return false;
      await sleep(step);
    }
  };
  const wait = (expr, ms = 8000) => waitFor(() => ev('!!(' + expr + ')'), ms, 25);
  const rectOf = (expr) => evj(`(function () { const e = ${expr}; if (!e) return null; e.scrollIntoView({ block: 'nearest', inline: 'nearest' }); const r = e.getBoundingClientRect(); return { cx: r.left + r.width / 2, cy: r.top + r.height / 2 }; })()`);
  // one press on a thing that is shown and lies still, a finger on a phone page, proved to have arrived (press.mjs). It is never given again: 2026-12 a press went
  // to a sheet that was still sliding, hit another button there, and three more went to a sheet that was closed by then
  const pressEl = makePress(g);
  const clickEl = async (expr, what) => { await pressEl(expr, what); await sleep(100); };
  const byText = (sel, text) => `Array.prototype.filter.call(document.querySelectorAll(${JSON.stringify(sel)}), function (b) { return b.textContent === ${JSON.stringify(text)} && b.getClientRects().length > 0; })[0]`;
  const clickText = (sel, text) => clickEl(byText(sel, text), sel + ' ' + text);
  const insert = async (t) => { await g.send('Input.insertText', { text: t }); await sleep(60); };
  const key = async (name, code, vk) => {
    const base = { key: name, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk };
    await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'rawKeyDown' }, base)); await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'keyUp' }, base)); await sleep(80);
  };
  const shot = async (name) => { const r = await g.send('Page.captureScreenshot', { format: 'png' }); fs.writeFileSync(path.join(SHOTS, name + '.png'), Buffer.from(r.result.data, 'base64')); };
  const lsDump = () => evj(`(function () { const o = {}; Object.keys(localStorage).sort().forEach(function (k) { o[k] = localStorage.getItem(k); }); return o; })()`);
  const errs = () => g.logs().filter((l) => /^(error|EXC)/.test(l));
  return { g, ev, evj, wait, waitFor, rectOf, clickEl, clickText, insert, key, shot, lsDump, errs, byText };
};
const a = mk(A), b = mk(B);
const A_send = A.send;
const ready = (p) => p.wait('window.EP && EP.App && EP.App.state.loaded', 90000);
const sect = async (name, fn) => { if (process.env.ONLY && process.env.ONLY.split(',').indexOf(name) < 0) return; try { await fn(); } catch (e) { check(false, name + ' threw ' + String(e && e.message).replace(/.*description":"/, '').slice(0, 300)); } };
// the page boots the launcher unless ?cart= names a cart (80f622e7): a boot goes to the cart the profile was staged for (default last_ember)
const go = async (p, url) => {
  const u = new URL(url);
  if (!u.searchParams.has('cart') && !u.searchParams.has('embed') && u.pathname.endsWith('index.html')) {
    // a reload goes to the cart the page had open (the page saves it in its prefs), else to the staged one, else last_ember
    let open = null; try { open = await p.ev(`(function () { try { return JSON.parse(localStorage.getItem(${JSON.stringify(NS)} + 'prefs') || '{}').cart || null; } catch (e) { return null; } })()`); } catch (e) { open = null; }
    u.searchParams.set('cart', (typeof open === 'string' && open !== 'launcher' && open) || p.cartId || 'last_ember');
  }
  await p.g.nav('about:blank'); await p.g.nav(u.toString());
};
const fresh = async (p, url) => { await p.g.nav(BASE.replace('index.html', 'README.md')); await p.ev('localStorage.clear()'); p.cartId = null; await go(p, url); return ready(p); };
const dialog = (p) => p.evj(`(function () { const m = document.querySelector('.ep-modal'); return m ? { title: m.querySelector('h3').textContent, text: (m.querySelector('.ep-modal-text') || {}).textContent || '', buttons: Array.prototype.map.call(m.querySelectorAll('.pop-actions button'), function (x) { return x.textContent; }) } : null; })()`);
const fill = async (p, value) => { await p.wait("document.querySelector('.ep-modal-input')", 10000); await p.ev(`(function () { const i = document.querySelector('.ep-modal-input'); i.focus(); i.select(); })()`); await p.insert(value); };
const nonPrefs = (d) => Object.keys(d).filter((k) => k.indexOf('prefs') < 0);

// a project staged straight into storage as the files of one cart
const stage = (p, id, files, active) => (p.cartId = id, p.ev(`(function () { const ns = ${JSON.stringify(NS)}, f = ${JSON.stringify(files)}, order = Object.keys(f);
  localStorage.setItem(ns + 'draft:' + ${JSON.stringify(id)}, f['main.ember']);
  order.forEach(function (n) { if (n !== 'main.ember') localStorage.setItem(ns + 'fdraft:' + ${JSON.stringify(id)} + ':' + n, f[n]); });
  localStorage.setItem(ns + 'files:' + ${JSON.stringify(id)}, JSON.stringify({ v: 1, entry: 'main.ember', files: order, tabs: order, active: ${JSON.stringify(active || 'main.ember')}, view: {} }));
  localStorage.setItem(ns + 'prefs', JSON.stringify({ cart: ${JSON.stringify(id)}, keep: true })); })()`));
const UTIL = 'fn helper() {\n  color(9); rect(0, 100, 20, 10);\n}\n';
const MAIN3 = 'import "util.ember";\n' + HELLO.replace('    cls(1);', '    cls(1);\n    helper();');
const THREE = { 'main.ember': MAIN3, 'util.ember': UTIL, 'lonely.ember': '// nothing imports me\n' };

// opens the Share menu and waits for the link; returns what it shows
async function openShare(p) {
  if (await p.ev("document.getElementById('sharePop').hidden")) await p.clickEl("document.getElementById('btnShare')");
  await p.wait("document.querySelector('#sharePop .share-meter') || document.querySelector('#sharePop .share-warn')", 15000);
  return p.evj(`(function () { const pop = document.getElementById('sharePop'); const code = pop.querySelector('.share-code'), btns = Array.prototype.map.call(pop.querySelectorAll('button'), function (b) { return { t: b.textContent, d: b.disabled }; });
    return { open: !pop.hidden, notes: Array.prototype.map.call(pop.querySelectorAll('.share-note'), function (n) { return n.textContent; }), code: code ? code.value : '', buttons: btns }; })()`);
}
const fragmentOf = (code) => { const m = /src="([^"]*)"/.exec(code.replace(/&amp;/g, '&')); return m ? m[1].slice(m[1].indexOf('#')) : ''; };
const btnOf = (menu, t) => menu.buttons.filter((x) => x.t === t)[0];

let LINK = '', TWO_FILE_LINK = '';

async function runModule(tag, q) {
  const U = BASE + q;
  console.log('== ' + tag + ' (load ' + load() + ')');
  await A.send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  await B.send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  check(await fresh(a, U), tag + ' boot: the console loads');
  check((await a.ev('EP.App.state.usingJS')) === (q !== ''), tag + ' boot: the expected module runs');

  await sect('menu', async () => {
    await stage(a, 'hello', THREE); await go(a, U); await ready(a);
    check((await a.evj("Array.prototype.map.call(document.querySelectorAll('#fileTabs .ft-tab .ft-label'), function (l) { return l.textContent; })")).length === 3, tag + ' menu: a three-file cart is staged');
    const m = await openShare(a);
    check(m.buttons.slice(0, 2).map((x) => x.t).join('|') === 'Copy code|Copy whole cart', tag + ' menu: Copy is the first section of the menu (' + m.buttons.slice(0, 3).map((x) => x.t).join('|') + ')');
    check(m.open && btnOf(m, 'Copy link') && !btnOf(m, 'Copy link').d, tag + ' menu: Copy link is ready ' + JSON.stringify(m.notes[0]));
    check(m.buttons.map((x) => x.t).join('|').indexOf('Download .ember|Download project') > 0 && !!btnOf(m, 'New cart') && !!btnOf(m, 'Import file') && !!btnOf(m, 'Paste a link or text'), tag + ' menu: downloads and the browser section are there');
    check(!btnOf(m, 'Rename') && !btnOf(m, 'Delete'), tag + ' menu: a shipped cart cannot be renamed or deleted');
    LINK = fragmentOf(m.code);
    check(/^#share=1\.[zp]\.\d+\.[0-9a-f]{8}\.[A-Za-z0-9_-]+$/.test(LINK), tag + ' menu: the embed code carries a #share= fragment (' + LINK.length + ' characters)');
    check(/^<iframe src="http:\/\/127\.0\.0\.1:\d+\/web\/console\/index\.html\?embed=1&amp;view=game#share=/.test(m.code) && /width="480" height="432"/.test(m.code), tag + ' menu: the iframe snippet is for this page and 480 x 432');
    check(/\d[\d,]* characters\./.test(m.notes.join(' ')), tag + ' menu: the size is shown: ' + m.notes.join(' ').slice(0, 90));
    await a.shot('final_share_menu_desktop_' + tag.replace(/\W/g, ''));
    await a.key('Escape', 'Escape', 27);
  });

  await sect('preview', async () => {
    check(await fresh(b, U + LINK), tag + ' preview: the link opens in a fresh profile');
    const st = await b.evj("({ cart: EP.App.state.cartId, ro: EP.App.editor().textarea.readOnly, bar: !document.getElementById('previewBar').hidden, barText: document.getElementById('previewBar').textContent, groups: Array.prototype.map.call(document.querySelectorAll('#cartPick optgroup'), function (g) { return g.label; }), chip: document.getElementById('statusChip').textContent, tabs: EP.App.session().order })");
    check(st.cart === '#link' && st.ro && st.bar && /Shared cart: HELLO\./.test(st.barText) && /read-only preview/.test(st.barText), tag + ' preview: opens read-only with the banner ' + JSON.stringify(st.barText.slice(0, 60)));
    check(st.groups.join() === 'Carts,Shared link', tag + ' preview: the picker has the Shared link group ' + st.groups.join());
    check(st.tabs.join() === 'main.ember,util.ember,lonely.ember', tag + ' preview: every file of the cart travelled ' + st.tabs.join());
    check(st.chip === 'LIVE', tag + ' preview: the shared cart runs (' + st.chip + ')');
    const before = await b.lsDump();
    await b.ev('EP.App.editor().focus(); EP.App.editor().selectAll()');
    await b.insert('// typed into a preview\n');
    await b.ev("EP.App.editor().replaceAll('// replaced', { kind: 'cmd' })");
    for (let i = 0; i < 4; i++) { await b.g.key('a'); await b.g.key('start'); }
    const keyStatus = await b.ev("document.getElementById('statusText').textContent");
    await b.clickEl("document.getElementById('btnReset')");
    await sleep(1500);   // negative control: past the 1000 ms draft debounce to prove preview Reset/typing leaves storage untouched
    check(await b.ev("EP.App.editor().getValue().indexOf('typed into') < 0 && EP.App.editor().getValue().indexOf('replaced') < 0"), tag + ' preview: typing and Replace change nothing');
    await b.clickEl("document.querySelector('#fileTabs .ft-files')", 'the Files button');
    await b.wait("!!document.querySelector('#fileTabs .ft-list:not([hidden])')", 5000);
    check(await b.ev("(function () { const ops = document.querySelectorAll('#fileTabs .ft-new, #fileTabs .ft-act'); return ops.length > 0 && Array.prototype.every.call(ops, function (o) { return getComputedStyle(o).display === 'none'; }); })()"), tag + ' preview: New file, Rename, Duplicate and Delete exist and the page style hides them');
    await b.clickEl("document.querySelector('#fileTabs .ft-files')", 'the Files button');
    await b.wait("!document.querySelector('#fileTabs .ft-list:not([hidden])')", 5000);
    check(keyStatus.indexOf('read-only shared preview') >= 0, tag + ' preview: a key in the read-only editor says why nothing happened');
    check((await b.ev("document.querySelectorAll('#fileTabs .ft-tab').length")) === 3, tag + ' preview: a link with no tab list opens a tab for every file');
    const after = await b.lsDump();
    check(JSON.stringify(after) === JSON.stringify(before), tag + ' preview: playing, typing and Reset leave browser storage byte for byte as it was (' + nonPrefs(after).length + ' keys)');
    check(!Object.keys(after).some((k) => k.indexOf('#link') >= 0), tag + ' preview: no stored key names the shared cart');
    check(b.errs().length === 0, tag + ' preview: no page error ' + b.errs().join('|').slice(0, 200));
    await b.shot('final_preview_desktop_' + tag.replace(/\W/g, ''));
  });

  await sect('save-as', async () => {
    await b.clickText('#previewBar button', 'Save as my cart');
    check(!!(await dialog(b)) && (await dialog(b)).title === 'Save as my cart', tag + ' save-as: a dialog asks for the name');
    await fill(b, 'Wick' + "'" + 's garden');
    await b.clickText('.ep-modal button', 'Save');
    check(await b.wait("EP.App.state.cartId === 'my_wick_s_garden'", 10000), tag + ' save-as: the page switches to the new cart ' + (await b.ev('EP.App.state.cartId')));
    await b.wait(`!!localStorage.getItem(${JSON.stringify(NS + 'mycarts')}) && !!localStorage.getItem(${JSON.stringify(NS + 'draft:my_wick_s_garden')}) && !!localStorage.getItem(${JSON.stringify(NS + 'fdraft:my_wick_s_garden:util.ember')}) && !!localStorage.getItem(${JSON.stringify(NS + 'files:my_wick_s_garden')}) && location.hash === '' && document.getElementById('previewBar').hidden`, 8000);
    const d = await b.lsDump(), reg = JSON.parse(d[NS + 'mycarts'] || 'null');
    check(reg && reg.carts.length === 1 && reg.carts[0].id === 'my_wick_s_garden' && reg.carts[0].title === "Wick's garden" && reg.carts[0].from === 'link', tag + ' save-as: the registry names the cart');
    check(!!d[NS + 'draft:my_wick_s_garden'] && !!d[NS + 'fdraft:my_wick_s_garden:util.ember'] && !!d[NS + 'files:my_wick_s_garden'], tag + ' save-as: the files are stored');
    check((await b.ev('location.hash')) === '' && !(await b.ev("document.getElementById('previewBar').hidden === false")), tag + ' save-as: the fragment is gone and the bar is closed');
    check(!(await b.ev("EP.App.editor().textarea.readOnly")), tag + ' save-as: the new cart is editable');
    check((await b.evj("Array.prototype.map.call(document.querySelectorAll('#cartPick optgroup'), function (g) { return g.label; })")).join() === 'Carts,My carts', tag + ' save-as: the picker has My carts');
    await go(b, U); await ready(b);
    check((await b.ev('EP.App.state.cartId')) === 'my_wick_s_garden' && (await b.ev('location.hash')) === '', tag + ' save-as: a reload opens the saved cart and not the link');
    { const t = await b.ev("document.querySelector('#cartPick').selectedOptions[0].textContent"); check(t === "Wick's garden", tag + ' save-as: the title is shown as text ' + t); }
  });

  await sect('conflicts', async () => {
    await b.ev('location.hash = ' + JSON.stringify(LINK)); // opened in an open tab
    check(await b.wait("EP.App.state.cartId === '#link'", 10000), tag + ' hashchange: a link pasted into an open tab opens a preview');
    await b.clickText('#previewBar button', 'Save as my cart');
    await fill(b, "Wick's garden");
    await b.clickText('.ep-modal button', 'Save');
    await b.wait("!!document.querySelector('.ep-modal')", 5000);
    const d1 = await dialog(b);
    check(d1 && /^Replace/.test(d1.title) && d1.buttons.join('|').indexOf('Save as a copy') >= 0, tag + ' conflicts: the same name asks Replace or copy ' + JSON.stringify(d1 && d1.buttons));
    await b.clickText('.ep-modal button', 'Save as a copy');
    check(await b.wait("EP.App.state.cartId === 'my_wick_s_garden_2'", 10000), tag + ' conflicts: the copy gets _2 ' + (await b.ev('EP.App.state.cartId')));
    await b.ev('location.hash = ' + JSON.stringify(LINK));
    await sleep(500);   // negative control: confirm hashchange does not reopen a link that is already saved
    check((await b.ev('EP.App.state.cartId')) === 'my_wick_s_garden_2', tag + ' hashchange: a link already saved is not opened again');
    // Replace keeps the old project
    await b.ev("document.getElementById('cartPick').value = 'my_wick_s_garden'; document.getElementById('cartPick').dispatchEvent(new Event('change', { bubbles: true }))");
    await b.wait("EP.App.state.cartId === 'my_wick_s_garden' && EP.App.state.loaded", 10000);
    await b.ev('EP.App.editor().focus(); EP.App.editor().selectAll()'); await b.insert('// my own words\n');
    await b.wait(`(localStorage.getItem(${JSON.stringify(NS + 'draft:my_wick_s_garden')}) || '').indexOf('my own words') >= 0`, 8000);
    await b.ev('location.hash = ' + JSON.stringify(LINK.replace(/\.[0-9a-f]{8}\./, (m) => m)));
    await b.wait("EP.App.state.cartId === '#link' || EP.App.state.cartId === 'my_wick_s_garden'", 2000);
    await b.ev("history.replaceState(null, '', location.pathname + location.search)");
    const link2 = await b.ev('(async function () { const e = await EP.CartShare.encode({ title: "Wick\'s garden", files: { "main.ember": "// a different cart\\n" } }, null); return e.fragment; })()');
    await b.ev('location.hash = ' + JSON.stringify(link2));
    check(await b.wait("EP.App.state.cartId === '#link'", 10000), tag + ' conflicts: a second link opens');
    await b.clickText('#previewBar button', 'Save as my cart'); await fill(b, "Wick's garden"); await b.clickText('.ep-modal button', 'Save'); await b.wait("!!document.querySelector('.ep-modal')", 5000);
    await b.clickText('.ep-modal button', "Replace Wick's garden"); await b.wait("EP.App.state.cartId === 'my_wick_s_garden' && EP.App.editor().getValue() === '// a different cart\\n'", 10000);
    const d = await b.lsDump();
    check(Object.keys(d).some((k) => k.indexOf(NS + 'prev:my_wick_s_garden:cart') === 0) && /my own words/.test(Object.keys(d).filter((k) => k.indexOf('prev:my_wick_s_garden:cart') > 0).map((k) => d[k]).join()), tag + ' conflicts: Replace keeps the replaced project under prev:');
    check((await b.ev('EP.App.editor().getValue()')) === '// a different cart\n', tag + ' conflicts: the replaced cart now holds the new files');
    check((await b.evj("Array.prototype.map.call(document.querySelectorAll('#logList button.link'), function (x) { return x.textContent; })")).length > 0, tag + ' conflicts: the Log offers the old project back');
  });
}

const require = createRequire(import.meta.url);
const Share = require(path.join(root, 'web', 'console', 'cart_share.js'));
const hostileLink = (project) => Share.encode(project, null).then((e) => e.fragment);

async function once() {
  await sect('toobig', async () => {
    await fresh(a, BASE);
    await stage(a, 'homefire', { 'main.ember': HOME + '\n// my copy\n' }); await go(a, BASE); await ready(a);
    const m = await openShare(a);
    check(btnOf(m, 'Copy link').d && /Too big for a link/.test(m.notes.join(' ')), 'toobig: a HOMEFIRE copy cannot be a link: ' + m.notes.join(' ').slice(0, 110));
    check(!btnOf(m, 'Copy embed code') && /cannot be embedded/.test(m.notes.join(' ')), 'toobig: nor embed code');
    check(!btnOf(m, 'Download .ember').d && !btnOf(m, 'Download project').d, 'toobig: the downloads are offered');
    await a.shot('final_share_toobig_desktop');
    await a.key('Escape', 'Escape', 27);
  });

  await sect('cut', async () => {
    await fresh(b, BASE + LINK.slice(0, -30));
    const st = await b.evj("({ cart: EP.App.state.cartId, bar: document.getElementById('previewBar').hidden, status: document.getElementById('statusText').textContent, chip: document.getElementById('statusChip').textContent })");
    check(st.cart !== '#link' && st.bar && /cut short or changed/.test(st.status) && st.chip === 'LIVE', 'cut: a cut link shows the reason and the visitor\'s own cart runs (' + st.cart + ', ' + st.chip + ')');
  });

  await sect('hostile', async () => {
    const bomb = Share.b64urlEncode(new Uint8Array(zlib.deflateRawSync(Buffer.alloc(10 * 1024 * 1024, 0), { level: 9 })));
    const links = {
      'bad base64': '#share=1.z.100.00000000.!!!!',
      'huge': '#share=1.p.5.00000000.' + 'A'.repeat(70000),
      'a version from the future': '#share=2.p.1.00000000.AA',
      'a bomb': '#share=1.z.1000.00000000.' + bomb,
      'a path out of the folder': await hostileLink({ title: 't', files: { 'main.ember': 'x', '../x.ember': 'y' } }),
      'a markup file name': await hostileLink({ title: 't', files: { 'main.ember': 'x', '"><b>.ember': 'y' } }),
      'no main.ember': await hostileLink({ title: 't', files: { 'a.ember': 'x' } }),
      'too many lines': (await Share.encode({ title: 't', files: { 'main.ember': HELLO + '\n'.repeat(400000) } }, (bytes) => Promise.resolve(new Uint8Array(zlib.deflateRawSync(bytes))))).fragment
    };
    for (const [name, link] of Object.entries(links)) {
      const t0 = Date.now();
      // a 70,000-character address is made inside the page: it is a long command to send, and the reader is what is being tested
      if (name === 'huge') {
        await go(b, BASE); await ready(b);
        const r = await b.evj("(function () { const r = EP.CartShare.decodeHash('#share=1.p.5.00000000.' + 'A'.repeat(70000)); return { ok: r.ok, reason: r.reason }; })()");
        check(!r.ok && /too long/.test(r.reason) && b.errs().length === 0, 'hostile: ' + name + ' is refused by the reader before it decodes (' + r.reason.slice(0, 70) + ')');
        continue;
      }
      await go(b, BASE + link); await ready(b);
      if (name === 'too many lines') check(Date.now() - t0 < 6000, 'hostile: a link of 400,000 newlines is refused before the editor sees it (' + (Date.now() - t0) + ' ms)');
      const st = await b.evj("({ cart: EP.App.state.cartId, bar: document.getElementById('previewBar').hidden, status: document.getElementById('statusText').textContent, groups: document.querySelectorAll('#cartPick optgroup').length })");
      check(st.cart !== '#link' && st.bar && st.groups === 0 && st.status.length > 20 && b.errs().length === 0, 'hostile: ' + name + ' is refused with a message and the page still runs (' + st.status.slice(0, 70) + ')');
    }
  });

  await sect('inject', async () => {
    const title = '<img src=x onerror="window.__x=1">';
    const link = await hostileLink({ title, files: { 'main.ember': '// <b>hi</b> <script>window.__x=2</script>\n' + HELLO } });
    const id = (await B.send('Page.addScriptToEvaluateOnNewDocument', { source: `window.__made = []; new MutationObserver(function (ms) { ms.forEach(function (m) { m.addedNodes.forEach(function (n) { if (n.nodeType === 1 && ((n.tagName === 'B' && n.textContent === 'hi') || (n.tagName === 'IMG' && n.getAttribute('src') === 'x') || n.tagName === 'IFRAME' || (n.tagName === 'SCRIPT' && /__x/.test(n.textContent)))) window.__made.push(n.tagName); }); }); }).observe(document, { childList: true, subtree: true });` })).result.identifier;
    await go(b, BASE + link); await ready(b);
    const st = await b.evj("({ made: window.__made, x: window.__x === undefined, banner: document.getElementById('previewBar').textContent, opt: document.querySelector('#cartPick').selectedOptions[0].textContent, imgs: document.querySelectorAll('img').length, cart: EP.App.state.cartId })");
    check(st.cart === '#link' && st.made.length === 0 && st.x && st.imgs === 0, 'inject: markup in a title and in the code creates no element and runs nothing ' + JSON.stringify(st.made));
    check(st.banner.indexOf(title) > 0 && st.opt.indexOf(title) === 0, 'inject: the title shows as text in the banner and the picker');
    await B.send('Page.removeScriptToEvaluateOnNewDocument', { identifier: id });
  });

  await sect('embed', async () => {
    check(await fresh(b, BASE + '?embed=1&view=code' + LINK), 'embed: a page at ?embed=1 with a fragment loads');
    const st = await b.evj("({ cart: EP.App.state.cartId, ro: EP.App.editor().textarea.readOnly, open: document.querySelector('.embed-open').href, bar: document.getElementById('previewBar').hidden, chip: document.getElementById('statusChip').textContent, files: EP.App.session().order })");
    check(st.cart === '#link' && !st.ro && st.chip === 'LIVE' && st.files.length === 3, 'embed: the shared cart runs, editable in memory (' + st.chip + ', ' + st.files.length + ' files)');
    check(/#share=1\./.test(st.open) && st.open.indexOf('embed') < 0, 'embed: Open in Ember Pocket carries the link ' + st.open.slice(0, 80));
    check(Object.keys(await b.lsDump()).length === 0, 'embed: storage is untouched');
    await b.g.send('Emulation.setDeviceMetricsOverride', { width: 640, height: 360, deviceScaleFactor: 1, mobile: false });
    await b.wait('innerWidth === 640 && innerHeight === 360', 5000);
    await b.ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
    const pick = await b.evj("(function () { const p = document.getElementById('cartPick').getBoundingClientRect(), f = document.getElementById('cartPick').closest('.tb-field').getBoundingClientRect(), run = document.getElementById('btnRun').getBoundingClientRect(); return { inField: p.right <= f.right + 0.5, clear: p.right <= run.left + 0.5 }; })()");
    check(pick.inField && pick.clear, 'round41: in the embed code view at 640 x 360 the cart picker stays inside its field and clear of Pause ' + JSON.stringify(pick));
    await b.g.send('Emulation.clearDeviceMetricsOverride');
    const longTitle = 'Long cart title '.padEnd(48, 'x');
    const longLink = await b.ev(`(async function () { const e = await EP.CartShare.encode({ title: ${JSON.stringify(longTitle)}, files: { 'main.ember': ${JSON.stringify(MAIN3)}, 'util.ember': ${JSON.stringify(UTIL)}, 'third_long_file_name.ember': '// c\\n' } }, null); return e.fragment; })()`);
    check(await fresh(b, BASE + '?embed=1&view=code' + longLink), 'round42: an embed with a long cart title loads');
    await b.g.send('Emulation.setDeviceMetricsOverride', { width: 640, height: 360, deviceScaleFactor: 1, mobile: false });
    await b.wait('innerWidth === 640 && innerHeight === 360', 5000);
    await b.ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
    const squeezed = await b.evj("(function () { const bad = Array.from(document.querySelectorAll('#toolbar .tb-btn')).filter((k) => k.offsetParent && k.scrollWidth > k.clientWidth + 1).map((k) => k.id); return { bad: bad, wide: document.body.scrollWidth > innerWidth }; })()");
    check(squeezed.bad.length === 0 && !squeezed.wide, 'round42: in the embed code view at 640 x 360 a long cart title does not squeeze the toolbar buttons ' + JSON.stringify(squeezed));
    await b.g.send('Emulation.clearDeviceMetricsOverride');
    await b.g.nav(BASE.replace('index.html', 'README.md'));
    await b.ev(`(function () { document.body.textContent = ''; const f = document.createElement('iframe'); f.id = 'fr'; f.width = 600; f.height = 500; f.src = ${JSON.stringify(BASE + '?embed=1&view=game' + LINK)}; document.body.appendChild(f); })()`);
    check(await b.wait("document.getElementById('fr').contentWindow.EP && document.getElementById('fr').contentWindow.EP.App && document.getElementById('fr').contentWindow.EP.App.state.loaded", 90000), 'embed: an iframe at ?embed=1 runs the shared cart');
    check((await b.ev("document.getElementById('fr').contentWindow.EP.App.state.cartId")) === '#link', 'embed: the iframe holds the shared cart');
    await b.ev("new Promise((r) => { const w = document.getElementById('fr').contentWindow; w.requestAnimationFrame(() => w.requestAnimationFrame(r)); })");
    await b.shot('final_embed_iframe');
  });

  await sect('embedcode', async () => {
    const stateOfBoxes = () => a.evj("Array.prototype.map.call(document.querySelectorAll('#sharePop .share-opt'), function (l) { return l.textContent.trim() + '=' + l.querySelector('input').checked; })");
    const snippet = () => a.ev("document.querySelector('#sharePop .share-code').value");
    const flip = async (label) => { await a.clickEl(`Array.prototype.filter.call(document.querySelectorAll('#sharePop .share-opt'), function (l) { return l.textContent.trim() === ${JSON.stringify(label)}; })[0].querySelector('input')`, label); await sleep(150); };
    const src = (code) => (/src="([^"]*)"/.exec(code) || [])[1].replace(/&amp;/g, '&');
    const sizeOf = (code) => (/width="(\d+)" height="(\d+)"/.exec(code) || []).slice(1).join('x');
    await stage(a, 'hello', THREE); await go(a, BASE); await ready(a);
    await openShare(a);
    check((await stateOfBoxes()).join() === 'Sound on=true,Whole console=false,Open link=true', 'embedcode: Sound on is checked, Whole console and the rest as before ' + (await stateOfBoxes()).join());
    let code = await snippet();
    check(/\?embed=1&view=game#share=/.test(src(code)) && sizeOf(code) === '480x432', 'embedcode: by default sound on writes nothing (' + src(code).slice(0, 70) + ', ' + sizeOf(code) + ')');
    await flip('Sound on'); code = await snippet();
    check(/\?embed=1&view=game&muted=1#share=/.test(src(code)) && src(code).indexOf('muted=0') < 0, 'embedcode: sound off writes muted=1');
    await flip('Sound on'); await flip('Whole console'); code = await snippet();
    check(/\?embed=1&view=game&shell=1#share=/.test(src(code)) && sizeOf(code) === '1280x720', 'embedcode: Whole console writes shell=1 and 1280x720 (' + sizeOf(code) + ')');
    const SHELL_CODE = code;
    await a.shot('final_embed_whole_console');
    await a.ev("document.querySelector('#sharePop select').value = 'code'; document.querySelector('#sharePop select').dispatchEvent(new Event('change'))"); await sleep(150); code = await snippet();
    check(/\?embed=1&view=code&shell=1#share=/.test(src(code)) && sizeOf(code) === '1280x720', 'embedcode: the code view with Whole console is 1280x720 too (' + sizeOf(code) + ')');
    await flip('Whole console'); code = await snippet();
    check(/\?embed=1&view=code#share=/.test(src(code)) && sizeOf(code) === '1000x600', 'embedcode: the code view without it keeps 1000x600');
    await flip('Open link'); await flip('Sound on'); await flip('Whole console'); code = await snippet();
    check(/\?embed=1&view=code&muted=1&shell=1&link=0#share=/.test(src(code)) && sizeOf(code) === '1280x720' && !/sandbox|tabindex/.test(code), 'embedcode: everything off or on together, and no sandbox or tabindex (' + src(code).slice(0, 80) + ')');
    await a.key('Escape', 'Escape', 27);

    const parentPort = PORT + 1;
    const parentSrv = http.createServer((q, r) => { r.writeHead(200, { 'content-type': 'text/html' }); r.end('<!DOCTYPE html><html><body style="margin:0;background:#ccd">' + decodeURIComponent(q.url.slice(q.url.indexOf('?') + 1)) + '</body></html>'); }).listen(parentPort, '127.0.0.1');
    try {
      await B.send('Emulation.setDeviceMetricsOverride', { width: 1300, height: 740, deviceScaleFactor: 1, mobile: false });
      await b.g.nav('http://127.0.0.1:' + parentPort + '/__parent?' + encodeURIComponent(SHELL_CODE));
      const frameId = (await B.send('Page.getFrameTree')).result.frameTree.childFrames[0].frame.id;
      const context = () => { const c = b.g.events.filter((e) => e.method === 'Runtime.executionContextCreated' && e.params.context.auxData && e.params.context.auxData.frameId === frameId && e.params.context.auxData.isDefault); return c.length ? c[c.length - 1].params.context.id : null; };
      const inside = async (expr) => { const r = await B.send('Runtime.evaluate', { expression: expr, contextId: context(), returnByValue: true }); return r.result && r.result.result ? r.result.result.value : undefined; };
      let up = false;
      for (let t = 0; t < 90000 && !up; t += 100) { up = context() !== null && (await inside('!!(window.EP && EP.App && EP.App.state.loaded)')) === true; if (!up) await sleep(100); }
      check(up, 'embedcode: the generated Whole console snippet loads in an iframe on another origin');
      if (up) {
        await b.waitFor(async () => (await inside("!!(document.querySelector('.shell-body') && document.querySelector('#screen'))")) === true, 5000);
        await B.send('Runtime.evaluate', { expression: 'new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))', contextId: context(), awaitPromise: true, returnByValue: true });
        const st = JSON.parse(await inside(`JSON.stringify((function () { const r = (s) => { const e = document.querySelector(s); if (!e) return null; const b = e.getBoundingClientRect(); return [Math.round(b.width), Math.round(b.height)]; };
          return { shell: document.documentElement.classList.contains('embed-shell'), body: r('.shell-body'), dpad: r('.dpad'), a: r('.btn-a'), screen: r('#screen'), top: (function () { try { return window.top.location.href; } catch (e) { return 'blocked'; } })(), keys: Object.keys(localStorage).length }; })())`));
        check(st.top === 'blocked' && st.shell && st.body && st.body[0] > 150 && st.dpad && st.dpad[0] > 20 && st.a && st.a[0] > 10 && st.screen && st.screen[0] >= 160, 'embedcode: the handheld shows in it: ' + JSON.stringify(st));
        check(st.keys === 0, 'embedcode: and the embed stores nothing');
        await b.shot('final_embed_whole_console_frame');
      }
    } finally { parentSrv.close(); }
  });

  await sect('downloads', async () => {
    await fresh(a, BASE);
    await stage(a, 'hello', THREE); await go(a, BASE); await ready(a);
    const dl = path.join(OUT, 'dl'); fs.rmSync(dl, { recursive: true, force: true }); fs.mkdirSync(dl, { recursive: true });
    await A.send('Browser.setDownloadBehavior', { behavior: 'allow', downloadPath: dl, eventsEnabled: false });
    await openShare(a); await a.clickText('#sharePop button', 'Download .ember');
    await a.waitFor(() => fs.readdirSync(dl).includes('hello.ember'), 8000);
    await openShare(a); await a.clickText('#sharePop button', 'Download project');
    await a.waitFor(() => fs.readdirSync(dl).includes('hello.cart.json'), 8000);
    const got = fs.readdirSync(dl).filter((n) => !/\.crdownload$/.test(n)).sort();
    check(got.join() === 'hello.cart.json,hello.ember', 'downloads: both files arrive ' + got.join());
    const em = fs.readFileSync(path.join(dl, 'hello.ember'), 'utf8'), pj = JSON.parse(fs.readFileSync(path.join(dl, 'hello.cart.json'), 'utf8'));
    check(/begin util\.ember|util\.ember/.test(em) && em.indexOf('nothing imports me') < 0, 'downloads: the .ember joins what main imports and leaves the rest');
    check(pj.format === 'ember-cart' && pj.id === 'hello' && Object.keys(pj.files).join() === 'main.ember,util.ember,lonely.ember', 'downloads: the project file keeps every file');
    await a.g.send('DOM.enable'); 
    const pick = async (file) => {
      const doc = await a.g.send('DOM.getDocument'); const n = await a.g.send('DOM.querySelector', { nodeId: doc.result.root.nodeId, selector: '#cartFile' });
      await a.g.send('DOM.setFileInputFiles', { files: [file], nodeId: n.result.nodeId });
    };
    const idBefore0 = await a.ev('EP.App.state.cartId');
    await pick(path.join(dl, 'hello.cart.json'));
    await a.wait("!!document.querySelector('.ep-modal') || (EP.App.state.cartId !== " + JSON.stringify(idBefore0) + " && EP.App.state.loaded)", 10000);
    const d1 = await dialog(a);
    check(d1 === null, 'downloads: a project file that names a shipped cart never offers to replace it ' + JSON.stringify(d1));
    await a.wait("/^my_hello/.test(EP.App.state.cartId) && EP.App.state.loaded", 10000);
    const s1 = await a.evj('({ id: EP.App.state.cartId, s: EP.App.session() })');
    check(/^my_hello/.test(s1.id) && Object.keys(s1.s.texts).join() === 'main.ember,util.ember,lonely.ember' && s1.s.texts['lonely.ember'] === THREE['lonely.ember'] && s1.s.texts['main.ember'] === MAIN3, 'downloads: the project imports back to the same files in a new cart ' + s1.id);
    await pick(path.join(dl, 'hello.ember'));
    await a.wait("!!document.querySelector('.ep-modal') || (EP.App.state.cartId !== " + JSON.stringify(s1.id) + " && EP.App.state.loaded)", 10000);
    const d2 = await dialog(a);
    if (d2) { await a.clickText('.ep-modal button', 'Import as a copy'); await a.wait("EP.App.state.cartId !== " + JSON.stringify(s1.id) + " && EP.App.state.loaded && !document.querySelector('.ep-modal')", 10000); }
    const s2 = await a.evj('({ id: EP.App.state.cartId, s: EP.App.session() })');
    check(s2.id !== s1.id && Object.keys(s2.s.texts).join() === 'main.ember,util.ember' && s2.s.texts['util.ember'] === UTIL, 'downloads: the .ember splits back into main and util ' + s2.id);
    await a.ev("window.__made = []; new MutationObserver(function (ms) { ms.forEach(function (m) { m.addedNodes.forEach(function (n) { if (n.nodeType === 1 && (/^(IMG|B|IFRAME|SCRIPT|STYLE|LINK)$/i.test(n.tagName))) window.__made.push(n.tagName); }); }); }).observe(document, { childList: true, subtree: true })");
    // the page's own markup, with the words that make text look like ember (the page's help says "global tile swap") taken out
    const html = fs.readFileSync(path.join(root, 'web', 'console', 'index.html'), 'utf8').replace(/\b(fn|struct|global|static_assert)\b/g, 'xx');
    const markup = path.join(OUT, 'markup.html'); fs.writeFileSync(markup, html);
    await pick(markup); await a.wait("!!document.querySelector('.ep-modal')", 8000);
    check((await dialog(a) || {}).title === 'Import this text?', 'downloads: a file with no fn, struct or global asks before it is imported');
    await a.clickText('.ep-modal button', 'Import anyway'); await a.wait("EP.App.state.cartId !== " + JSON.stringify(s2.id) + " && EP.App.state.loaded && !document.querySelector('.ep-modal')", 10000);
    const s3 = await a.evj('({ id: EP.App.state.cartId, main: EP.App.session().texts["main.ember"], made: window.__made })');
    check(s3.id !== s2.id && /^my_/.test(s3.id) && s3.main === html && s3.made.length === 0, 'downloads: a file of another kind is read as source into a new cart and creates no element ' + s3.id + ' ' + JSON.stringify(s3.made));
    const slow = path.join(OUT, 'slow.ember'); fs.writeFileSync(slow, 'http://' + '?'.repeat(48000) + '#a#share=');
    const t0 = Date.now(); await pick(slow); await a.wait("document.querySelector('.ep-modal')", 5000);
    check(Date.now() - t0 < 2500 && /web address/.test((await dialog(a) || {}).text || ''), 'downloads: text with 48,000 ? and a #share= marker is refused as a web address in ' + (Date.now() - t0) + ' ms, not seconds');
    await a.clickText('.ep-modal button', 'OK'); await a.wait("!document.querySelector('.ep-modal')", 5000);
    const bad = path.join(OUT, 'bad.cart.json'); fs.writeFileSync(bad, JSON.stringify({ format: 'ember-cart', v: 1, title: 'x', entry: 'main.ember', files: { 'main.ember': 'x', '../evil.ember': 'y' } }));
    await pick(bad); await a.wait("!!document.querySelector('.ep-modal')", 8000);
    const dn = await dialog(a);
    check(dn && dn.buttons.join() === 'OK' && /file name/.test(dn.text), 'downloads: a refused file is explained in a dialog with one OK button ' + JSON.stringify(dn && dn.buttons));
    await a.clickText('.ep-modal button', 'OK');
  });

  await sect('hung', async () => {
    await fresh(b, BASE);
    await b.ev(`(function () { const d = EP.CartShare.decodeHash(${JSON.stringify(LINK)}), bytes = new TextEncoder().encode(EP.CartFiles.bundleOf({ id: '#link', entry: 'main.ember', files: d.project.files }).text);
      localStorage.setItem(${JSON.stringify(NS)} + 'compiling', JSON.stringify({ cart: '#link', len: bytes.length, hash: EP.App.fnv1a(bytes) })); })()`);
    for (let round = 0; round < 2; round++) {
      await go(b, BASE + LINK); await ready(b);
      const st = await b.evj("({ cart: EP.App.state.cartId, status: document.getElementById('statusText').textContent, marker: localStorage.getItem(" + JSON.stringify(NS + 'compiling') + ") !== null, links: Array.prototype.map.call(document.querySelectorAll('#statusText button.link'), function (x) { return x.textContent; }) })");
      check(st.cart !== '#link' && /hung the console/.test(st.status) && st.marker && st.links.join() === 'Run it anyway,Close preview', 'hung: round ' + (round + 1) + ': the notice shows, nothing was compiled, the marker stays (' + st.links.join() + ')');
    }
    await b.clickText('#statusText button.link', 'Run it anyway');
    check(await b.wait("EP.App.state.cartId === '#link' && EP.App.state.loaded", 90000), 'hung: Run it anyway opens the preview');
    check(await b.wait(`localStorage.getItem(${JSON.stringify(NS + 'compiling')}) === null`, 20000), 'hung: and the marker is cleared once it compiled');
  });

  await sect('stock', async () => {
    await fresh(a, BASE);
    await a.ev(`localStorage.setItem(${JSON.stringify(NS)} + 'draft:homefire', ${JSON.stringify(HOME + '\n// mine\n')})`);
    await go(a, BASE + '?cart=homefire'); await ready(a);
    check((await a.ev('EP.App.state.cartId')) === 'homefire' && (await a.ev('EP.App.editor().getValue().endsWith("// mine\\n")')), 'stock: ?cart=homefire opens the visitor\'s own draft of HOMEFIRE');
    await fresh(a, BASE + '?cart=hello');
    const m = await openShare(a);
    check(/cart=hello/.test(m.code) && /as it ships/.test(m.notes.join(' ')) && !/#share/.test(m.code), 'stock: an unedited shipped cart shares as a short ?cart= link');
    await a.key('Escape', 'Escape', 27);
    // HOMEFIRE, LAST EMBER and WARMLINGS ship as several files (console/carts/<id>/): unedited they are still the stock cart, edited they share as a project
    for (const id of ['homefire', 'last_ember', 'warmlings']) {
      await fresh(a, BASE + '?cart=' + id);
      const n = await a.ev('EP.App.session().order.length');
      const sm = await openShare(a);
      check(n > 4 && /cart=/.test(sm.code) && new RegExp('cart=' + id).test(sm.code) && /as it ships/.test(sm.notes.join(' ')) && !/#share/.test(sm.code), 'stock: unedited ' + id + ' (' + n + ' files) shares as a short ?cart= link ' + sm.code.slice(0, 80));
      await a.key('Escape', 'Escape', 27);
    }
    const dir = path.join(root, 'console', 'carts', 'last_ember'), parts = { 'main.ember': fs.readFileSync(path.join(dir, 'main.ember'), 'utf8') };
    fs.readdirSync(dir).sort().filter((f) => f !== 'main.ember').forEach((f) => { parts[f] = fs.readFileSync(path.join(dir, f), 'utf8'); });
    parts['hazards.ember'] += '// edited\n';
    await fresh(a, BASE); await stage(a, 'last_ember', parts); await go(a, BASE); await ready(a);
    const em = await openShare(a);
    check(!/as it ships/.test(em.notes.join(' ')) && !/cart=last_ember/.test(em.code) && !!btnOf(em, 'Copy whole cart') && !btnOf(em, 'Download project').d, 'stock: LAST EMBER with one part edited is no longer the stock cart; it shares as its files (' + em.notes.join(' ').slice(0, 100) + ')');
    await a.key('Escape', 'Escape', 27);
  });

  await sect('mine', async () => {
    await fresh(a, BASE);
    await openShare(a); await a.clickText('#sharePop button', 'New cart'); await a.wait("!!document.querySelector('.ep-modal')", 5000);
    check((await dialog(a)).title === 'New cart', 'mine: New cart asks for a name');
    await fill(a, 'Garden'); await a.clickText('.ep-modal button', 'Create');
    check(await a.wait("EP.App.state.cartId === 'my_garden'", 10000), 'mine: the new cart opens ' + (await a.ev('EP.App.state.cartId')));
    check(await a.ev("EP.App.editor().getValue().length > 100 && !EP.App.editor().textarea.readOnly"), 'mine: it starts from HELLO\'s code and is editable');
    await a.ev('EP.App.editor().focus(); EP.App.editor().selectAll()'); await a.insert('// garden notes\n' + HELLO);
    await a.wait(`(localStorage.getItem(${JSON.stringify(NS + 'draft:my_garden')}) || '').indexOf('garden notes') >= 0`, 8000);
    await go(a, BASE); await ready(a);
    check((await a.ev('EP.App.state.cartId')) === 'my_garden' && (await a.ev('EP.App.editor().getValue().indexOf("garden notes") === 3')), 'mine: it survives a reload with its edits');
    let m = await openShare(a);
    check(!!btnOf(m, 'Rename') && !!btnOf(m, 'Delete'), 'mine: Rename and Delete show for one of My carts');
    await a.clickText('#sharePop button', 'Rename'); await fill(a, 'Garden two'); await a.clickText('.ep-modal button', 'Rename');
    await a.wait("document.querySelector('#cartPick').selectedOptions[0].textContent === 'Garden two'", 5000);
    check((await a.ev("document.querySelector('#cartPick').selectedOptions[0].textContent")) === 'Garden two' && (await a.ev('EP.App.state.cartId')) === 'my_garden', 'mine: Rename keeps the id');
    await openShare(a); await a.clickText('#sharePop button', 'Delete');
    const dd = await dialog(a);
    check(dd && /its saves from this browser/.test(dd.text) && dd.buttons.indexOf('Download project') === 0, 'mine: Delete asks and offers the download first');
    await a.clickText('.ep-modal button', 'Delete');
    await a.wait("EP.App.state.cartId !== 'my_garden' && EP.App.state.loaded", 10000);
    const d = await a.lsDump();
    check((await a.ev('EP.App.state.cartId')) !== 'my_garden' && !Object.keys(d).some((k) => k.indexOf('my_garden') > 0 && k.indexOf('trash') < 0 && k.indexOf('mycarts') < 0), 'mine: deleted, the cart and its keys are gone');
    await a.ev(a.byText('#logList button.link', 'Put back Garden two') + '.click()');
    await a.wait("Array.prototype.some.call(document.querySelectorAll('#cartPick option'), function (o) { return o.value === 'my_garden'; })", 5000);
    check((await a.evj("Array.prototype.map.call(document.querySelectorAll('#cartPick option'), function (o) { return o.value; })")).indexOf('my_garden') >= 0, 'mine: the Log put it back');
    await openShare(a); await a.clickText('#sharePop button', 'Paste a link or text'); await a.wait("!!document.querySelector('.ep-modal')", 5000);
    await fill(a, 'fn plain() {}\n'); await a.ev(`document.querySelector('.ep-modal-input').value = ${JSON.stringify(BASE + LINK)}`);
    await a.clickText('.ep-modal button', 'Import');
    await a.wait("/^my_hello/.test(EP.App.state.cartId) && EP.App.state.loaded", 10000);
    const st = await a.evj('({ id: EP.App.state.cartId, n: EP.App.session().order.length })');
    check(/^my_hello/.test(st.id) && st.n === 3, 'mine: a pasted link imports as one of My carts, editable ' + st.id);
    await go(a, BASE); await ready(a);
    check((await a.evj("Array.prototype.map.call(document.querySelectorAll('#cartPick optgroup[label=\"My carts\"] option'), function (o) { return o.value; })")).length === 2, 'mine: both carts survive a reload');
    await a.shot('final_my_carts_desktop');
  });

  await sect('review1', async () => {
    const desk = async (p, w, h) => { await p.g.send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 1, mobile: false }); await p.g.send('Emulation.setTouchEmulationEnabled', { enabled: false }); await p.g.send('Emulation.setEmulatedMedia', { features: [] }); };
    const ratioFn = `window.__ratio = function (el) { function rgb(c) { var cv = document.createElement('canvas'); cv.width = cv.height = 1; var x = cv.getContext('2d'); x.fillStyle = c; x.fillRect(0, 0, 1, 1); return Array.prototype.slice.call(x.getImageData(0, 0, 1, 1).data, 0, 3); }
      function lum(a) { return a.map(function (v) { v /= 255; return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4); }).reduce(function (s, v, i) { return s + v * [0.2126, 0.7152, 0.0722][i]; }, 0); }
      var cs = getComputedStyle(el), f = lum(rgb(cs.color)), b = lum(rgb(cs.backgroundColor)), hi = Math.max(f, b), lo = Math.min(f, b); return (hi + 0.05) / (lo + 0.05); }`;
    await desk(a, 1280, 900); await desk(b, 1280, 900);
    await fresh(a, BASE); await a.ev(ratioFn);
    for (const scheme of ['light', 'dark']) {
      await a.g.send('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-color-scheme', value: scheme }] });
      await openShare(a);
      const c = await a.rectOf("document.querySelector('#sharePop .share-primary')");
      await a.g.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: c.cx, y: c.cy, button: 'none' }); await sleep(250);
      const r = await a.ev("window.__ratio(document.querySelector('#sharePop .share-primary'))");
      check(r >= 4.5, 'review1: a hovered primary button reads at contrast ' + r.toFixed(1) + ' in ' + scheme);
      if (scheme === 'light') await a.shot('fix1_hover_primary_light');
      await a.key('Escape', 'Escape', 27);
    }
    await a.g.send('Emulation.setEmulatedMedia', { features: [] });
    for (const [w, h] of [[1280, 900], [980, 700]]) {
      await desk(a, w, h); await a.wait('innerWidth === ' + w + ' && innerHeight === ' + h, 5000);
      await a.ev('window.scrollTo(0, 0)');
      await a.ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
      await openShare(a);
      const scrolled = await a.ev('scrollY');
      check(scrolled === 0, 'round43: at ' + w + ' x ' + h + ' with the page at the top, opening Share leaves the page where it was (scrolled ' + scrolled + ' px)');
      await a.key('Escape', 'Escape', 27);
    }

    await desk(a, 980, 800);
    await openShare(a);
    check(await a.ev("document.getElementById('sharePop').getBoundingClientRect().bottom <= innerHeight + 1"), 'review1: at 980 x 800 the Share menu ends inside the window');
    await a.shot('fix1_share_980x800');
    await a.key('Escape', 'Escape', 27);
    for (const w of [700, 860]) {
      await desk(a, w, 800); await a.wait('innerWidth === ' + w + ' && innerHeight === 800', 5000);
      await a.ev("(function () { const r = document.getElementById('btnShare').getBoundingClientRect(); window.scrollBy(0, r.bottom - (innerHeight - 4)); })()");
      await a.ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
      await openShare(a);
      const shown = await a.evj("(function () { const r = document.getElementById('sharePop').getBoundingClientRect(), s = document.getElementById('btnShare').getBoundingClientRect(); return { top: r.top, bottom: r.bottom, ih: innerHeight, shareTop: s.top }; })()");
      check(shown.top >= 0 && shown.bottom <= shown.ih && shown.shareTop >= 0, 'round42: at ' + w + ' x 800 a click on Share with the button at the window\'s bottom edge shows the whole menu, no scrolling by hand ' + JSON.stringify(shown));
      const m = await a.evj("(function () { const r = document.getElementById('sharePop').getBoundingClientRect(), last = Array.from(document.querySelectorAll('#sharePop button')).pop(); last.scrollIntoView({ block: 'nearest' }); const c = last.getBoundingClientRect(), hit = document.elementFromPoint(c.left + c.width / 2, c.top + c.height / 2); return { w: r.width, l: r.left, r: r.right, b: r.bottom, ih: innerHeight, iw: innerWidth, hit: last.contains(hit) }; })()");
      check(m.w >= 280 && m.l >= 0 && m.r <= m.iw && m.hit, 'round41: at ' + w + ' x 800 the Share menu is ' + Math.round(m.w) + ' px wide, within the window width, and its last button can be clicked ' + JSON.stringify(m));
      if (w === 700) await a.shot('r41_share_700x800');
      await a.key('Escape', 'Escape', 27);
    }
    await desk(a, 1280, 900); await a.wait('innerWidth === 1280 && innerHeight === 900', 5000);
    await a.ev("Object.defineProperty(navigator, 'clipboard', { value: { writeText: () => Promise.reject(new Error('refused')) }, configurable: true })");
    await openShare(a);
    await a.ev("(function () { const b = Array.from(document.querySelectorAll('#sharePop button')).find((x) => x.textContent === 'Copy code'); b.focus(); b.click(); setTimeout(function () { const ed = document.querySelector('textarea.ed-in'); window.__cf = { active: document.activeElement === b, sel: ed.selectionEnd - ed.selectionStart, open: !document.getElementById('sharePop').hidden }; }, 300); })()");
    await a.wait('window.__cf !== undefined', 5000);
    const copyFocus = await a.evj('window.__cf');
    check(copyFocus.active && copyFocus.sel === 0 && copyFocus.open, 'round41: with the clipboard refused, Copy code leaves the focus on its button and the editor selection alone ' + JSON.stringify(copyFocus));
    await a.key('Escape', 'Escape', 27);

    await a.ev("Object.defineProperty(navigator, 'clipboard', { value: { writeText: () => Promise.reject(new Error('refused')) }, configurable: true }); document.execCommand = () => false");
    await openShare(a);
    await a.clickText('#sharePop button', 'Copy link');
    await a.wait("document.querySelector('#sharePop .share-primary').textContent === 'Not copied' && !!document.querySelector('.ep-modal textarea')", 5000);
    check((await a.ev("document.querySelector('#sharePop .share-primary').textContent")) === 'Not copied' && !!(await a.ev("document.querySelector('.ep-modal textarea')")), 'round42: with the clipboard and the fallback refused, Copy link says Not copied and shows the link to copy by hand');
    const manual = await a.evj("(function () { const t = document.activeElement; return { box: t.matches('.ep-modal textarea'), from: t.selectionStart, to: t.selectionEnd, n: (t.value || '').length }; })()");
    check(manual.box && manual.n > 0 && manual.from === 0 && manual.to === manual.n, 'round43: the focus is in that dialog\'s text, all of it selected ' + JSON.stringify(manual));
    const tab = async (modifiers) => {
      const k = { key: 'Tab', code: 'Tab', windowsVirtualKeyCode: 9, nativeVirtualKeyCode: 9, modifiers };
      await a.g.send('Input.dispatchKeyEvent', Object.assign({ type: 'rawKeyDown' }, k)); await a.g.send('Input.dispatchKeyEvent', Object.assign({ type: 'keyUp' }, k)); await sleep(80);
      return a.ev("(document.activeElement.closest('.ep-modal') ? '' : 'out:') + document.activeElement.tagName");
    };
    const tabbed = [];
    for (const shift of [0, 0, 0, 8, 8, 8]) tabbed.push(await tab(shift));
    check(tabbed.every((x) => !x.startsWith('out:')), 'round43: Tab and Shift+Tab stay in the dialog (' + tabbed.join(' ') + ')');
    await a.clickText('.ep-modal button', 'OK'); await sleep(200);
    await a.key('Escape', 'Escape', 27);

    // the menu follows the keyboard: focus stays on the choice just changed, leaving the menu closes it, a cart switch closes it
    await fresh(a, BASE + LINK); await desk(a, 1280, 900);
    await openShare(a);
    await a.ev("(function () { const c = document.querySelector('#sharePop [data-k=sound]'); c.focus(); c.click(); })()"); await sleep(150);
    check((await a.ev("document.activeElement.getAttribute('data-k')")) === 'sound', 'round42: toggling Sound on keeps the focus on that checkbox');
    await a.ev("document.getElementById('btnFind').focus()"); await sleep(100);
    check(await a.ev("document.getElementById('sharePop').hidden"), 'round42: moving the focus out of the menu closes it');
    await fresh(a, BASE); await desk(a, 1280, 900);
    await openShare(a);
    await a.ev("(function () { const p = document.getElementById('cartPick'); p.value = 'last_ember'; p.dispatchEvent(new Event('change')); })()");
    await a.wait("document.getElementById('sharePop').hidden && EP.App.state.cartId === 'last_ember'", 8000);
    check(await a.ev("document.getElementById('sharePop').hidden"), 'round42: switching the cart closes the menu');
    await fresh(a, BASE);
    // Share takes Copy's slot: every toolbar item sits on the row it sits on with Copy there, at every width
    const slotLayout = "(function () { const tb = document.getElementById('toolbar'), items = [], tops = []; Array.from(tb.querySelectorAll('.tb-btn, .tb-field, .tb-check, input[type=range]')).forEach((k) => { if (k.closest('.pop')) return; const b = k.getBoundingClientRect(); if (!(b.width > 0 && b.height > 0)) return; let row = tops.findIndex((t) => Math.abs(t - b.top) < 12); if (row < 0) { row = tops.length; tops.push(b.top); } items.push((k.id === 'btnShare' || k.id === 'btnCopy' ? 'slot' : k.id || k.className) + '@' + row); }); return items.join(' ') + ' h' + Math.round(tb.getBoundingClientRect().height); })()";
    const withCopy = "(function () { const st = document.createElement('style'); st.textContent = '.tb-share { display: none !important; } .toolbar > #btnCopy { display: inline-flex !important; }'; document.head.appendChild(st); const r = LAYOUT; st.remove(); return r; })()".replace('LAYOUT', slotLayout);
    for (const h of [800, 1000]) {
      const moved = [];
      for (let w = 600; w <= 1600; w++) {
        await desk(a, w, h); await sleep(30);
        const got = await a.ev(slotLayout), want = await a.ev(withCopy);
        if (got !== want) moved.push(w);
      }
      check(moved.length === 0, 'round4: at ' + h + ' high every toolbar item is on the row it is on with Copy in Share\'s slot, at every width from 600 to 1600 px (' + moved.slice(0, 8).join(', ') + ')');
    }
    await desk(a, 1280, 900);

    // the trash holds one cart: an older Put back says so and restores nothing
    await fresh(a, BASE);
    const newCart = async (name) => { await openShare(a); await a.clickText('#sharePop button', 'New cart'); await a.wait("document.querySelector('.ep-modal-input')", 5000); await fill(a, name); const prev = await a.ev('EP.App.state.cartId'); await a.clickText('.ep-modal button', 'Create'); await a.wait("!document.querySelector('.ep-modal') && EP.App.state.cartId !== " + JSON.stringify(prev) + " && EP.App.state.loaded", 8000); };
    const delCart = async () => { await openShare(a); await a.clickText('#sharePop button', 'Delete'); await a.wait("document.querySelector('.ep-modal')", 5000); await a.clickText('.ep-modal button', 'Delete'); await a.wait("/Deleted /.test((document.querySelector('.ep-modal h3') || {}).textContent || '')", 8000); await a.clickText('.ep-modal button', 'Keep it deleted'); await a.wait("!document.querySelector('.ep-modal')", 5000); };
    await newCart('First one'); await delCart();
    check(/Deleted First one/.test(await a.ev("document.getElementById('statusText').textContent")) && !!(await a.ev("document.querySelector('#statusText button.link')")), 'review1: Delete says what happened on the status line, with Put back');
    await newCart('Second one'); await delCart();
    await a.ev(a.byText('#logList button.link', 'no longer kept') + '.click()');
    const stale = await a.evj("Array.prototype.map.call(document.querySelectorAll('#logList button.link'), function (x) { return x.textContent + ':' + x.disabled; })");
    check(stale.indexOf('no longer kept:true') >= 0, 'review1: the older Put back is marked as no longer kept ' + stale.join('|'));
    check(!(await a.evj("Array.prototype.map.call(document.querySelectorAll('#cartPick option'), function (o) { return o.value; })")).some((v) => /my_(first|second)/.test(v)), 'review1: nothing came back by the older link');
    await a.ev(a.byText('#logList button.link', 'Put back Second one') + '.click()');
    await a.wait("Array.prototype.some.call(document.querySelectorAll('#cartPick option'), function (o) { return o.value === 'my_second_one'; })", 8000);
    check((await a.evj("Array.prototype.map.call(document.querySelectorAll('#cartPick option'), function (o) { return o.value; })")).indexOf('my_second_one') >= 0, 'review1: Put back of the last deleted cart works');

    // Replace: the safe choice has the focus and comes first; the saves are set aside
    await fresh(a, BASE); await a.ev(ratioFn);
    await newCart('Keeper');
    await a.ev(`localStorage.setItem(${JSON.stringify(NS + 'saves:local:my_keeper')}, '[11,22,33]'); localStorage.setItem(${JSON.stringify(NS + 'saves-stamp:local:my_keeper')}, 'other-tab.1')`);
    const keeper = (files, extra) => JSON.stringify(Object.assign({ format: 'ember-cart', v: 1, title: 'Keeper', id: 'my_keeper', entry: 'main.ember', files }, extra || {}));
    const pasteIn = async (text) => { await openShare(a); await a.clickText('#sharePop button', 'Paste a link or text'); await a.wait("document.querySelector('.ep-modal-input')", 5000); const prev = await a.ev('EP.App.state.cartId'); await a.ev(`(function () { const i = document.querySelector('.ep-modal-input'); i.value = ${JSON.stringify(text)}; i.dispatchEvent(new Event('input')); })()`); await a.clickText('.ep-modal button', 'Import'); await a.wait("!document.querySelector('.ep-modal-input') && (!!document.querySelector('.ep-modal') || (EP.App.state.cartId !== " + JSON.stringify(prev) + " && EP.App.state.loaded))", 8000); };
    await pasteIn(keeper({ 'main.ember': HELLO.replace('return 1;', 'save(0, 99); save(1, 99); return 1;') }));
    const dk = await dialog(a);
    check(dk && dk.buttons.join('|') === 'Import as a copy|Replace Keeper|Cancel', 'review1: the conflict lists the copy first ' + JSON.stringify(dk && dk.buttons));
    check(await a.ev("document.activeElement.textContent === 'Import as a copy'"), 'review1: and the copy has the focus, not Replace');
    check(/copy of its saves/.test(dk.text) && !/Saves are not touched/.test(dk.text), 'review1: the text says what happens to the saves');
    const danger = await a.evj("(function () { const d = document.querySelector('.ep-modal .tb-danger'), s = getComputedStyle(d); return { bg: s.backgroundColor, copy: getComputedStyle(document.querySelector('.ep-modal .share-primary')).backgroundColor }; })()");
    check(danger.bg === 'rgba(0, 0, 0, 0)' && danger.bg !== danger.copy, 'review1: Replace is an outline, the copy is the filled button ' + JSON.stringify(danger));
    await a.shot('fix1_import_conflict');
    await a.clickText('.ep-modal button', 'Replace Keeper');
    await a.wait(`!document.querySelector('.ep-modal') && !!localStorage.getItem(${JSON.stringify(NS + 'saves-prev')}) && /Restore the project/.test(document.getElementById('statusText').textContent || '')`, 10000);
    const prev = JSON.parse(await a.ev(`localStorage.getItem(${JSON.stringify(NS + 'saves-prev')})`) || 'null');
    check(prev && prev.change === 'replace' && prev.carts.some((c) => c.id === 'my_keeper' && c.slots.join() === '11,22,33'), 'review1: Replace set the saves aside for Put back previous saves ' + JSON.stringify(prev && prev.carts));
    check((await a.ev(`Array.prototype.filter.call(document.querySelectorAll('#logList li'), function (li) { return /Restore the project/.test(li.textContent); }).length`)) === 1, 'review1: the kept project is offered once in the Log');
    check(/Restore the project/.test(await a.ev("document.getElementById('statusText').textContent")), 'review1: and on the status line');
    await pasteIn(keeper({ 'main.ember': '// other\n' }, { title: 'Other', id: 'hello' }));
    check((await dialog(a)) === null && (await a.ev('EP.App.state.cartId')) === 'my_other', 'review1: a project naming a shipped id imports as a new cart, never as Replace ' + (await a.ev('EP.App.state.cartId')));
    await pasteIn(keeper({ 'main.ember': '// third\n' }, { title: 'hello', id: '' }));
    check((await a.ev('EP.App.state.cartId')) === 'my_hello_copy' && (await a.ev("document.querySelector('#cartPick').selectedOptions[0].textContent")) === 'hello copy', 'review1: a title that is a shipped cart\'s becomes "copy" ' + (await a.ev('EP.App.state.cartId')));

    // Clear in a shared preview leaves browser storage as it was
    await fresh(a, BASE);
    await a.ev(`localStorage.setItem(${JSON.stringify(NS + 'saves-prev')}, EP.Saves.build([{ id: 'hello', title: 'HELLO', slots: [7, 7, 7] }], { saved: '2026-01-01T00:00:00.000Z', change: 'import' }, { keepBlank: true }).text)`);
    const saver = (await Share.encode({ title: 'Saver', files: { 'main.ember': HELLO.replace('load_sprites();\n    return 1;', 'load_sprites();\n    save(0, 4242);\n    return 1;') } }, null)).fragment;
    await go(a, BASE + saver); await ready(a);
    await a.wait('EP.App.M.HEAP32[EP.App.M._ec_saves() >> 2] === 4242 && EP.App.M._ec_saves_dirty() === 0', 8000);
    await a.ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
    check((await a.ev('EP.App.state.cartId')) === '#link', 'review1: a saving cart opens as a preview');
    const beforeClear = await a.lsDump();
    await a.clickEl("document.getElementById('btnSaves')"); await sleep(300);
    await a.clickEl("document.getElementById('btnSavesClear')"); await sleep(300);
    await a.clickEl("document.getElementById('savesAskYes')");
    await a.wait("document.getElementById('savesAsk').hidden && (document.getElementById('savesMsg').textContent || '').length > 0", 5000);
    await a.ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
    check(JSON.stringify(await a.lsDump()) === JSON.stringify(beforeClear) && !!beforeClear[NS + 'saves-prev'], 'review1: Clear in a preview leaves browser storage byte for byte as it was');

    // Back from a link closes its preview; Forward does not bring it back silently
    await fresh(b, BASE);
    await b.ev('location.hash = ' + JSON.stringify(LINK)); await b.wait("EP.App.state.cartId === '#link'", 10000);
    await b.ev('history.back()');
    check(await b.wait("EP.App.state.cartId !== '#link' && document.getElementById('previewBar').hidden", 5000), 'review1: Back from a link closes the preview');
    await b.ev('history.forward()');
    await b.wait("location.hash === '' && /closed/.test(document.getElementById('statusText').textContent || '')", 5000);
    check((await b.ev('EP.App.state.cartId')) !== '#link' && (await b.ev('location.hash')) === '' && /closed/.test(await b.ev("document.getElementById('statusText').textContent")), 'review1: Forward says the shared cart was closed and clears the address');
  });

  await sect('review2', async () => {
    const desk = async (p, w, h) => { await p.g.send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 1, mobile: false }); await p.g.send('Emulation.setTouchEmulationEnabled', { enabled: false }); await p.g.send('Emulation.setEmulatedMedia', { features: [] }); };
    await desk(a, 1280, 900);
    const picker = () => a.evj("Array.prototype.map.call(document.querySelectorAll('#cartPick option'), function (o) { return o.value + '=' + o.textContent; })");
    const makeCart = async (name) => { await openShare(a); await a.clickText('#sharePop button', 'New cart'); await a.wait("document.querySelector('.ep-modal-input')", 5000); await fill(a, name); const prev = await a.ev('EP.App.state.cartId'); await a.clickText('.ep-modal button', 'Create'); await a.wait("!document.querySelector('.ep-modal') && EP.App.state.cartId !== " + JSON.stringify(prev), 8000); };
    const renameTo = async (name) => { await openShare(a); await a.clickText('#sharePop button', 'Rename'); await a.wait("document.querySelector('.ep-modal-input')", 5000); await fill(a, name); await a.clickText('.ep-modal button', 'Rename'); await a.wait("!document.querySelector('.ep-modal')", 8000); };
    const saveAs = async (name) => {
      await go(a, BASE + (LINK || await hostileLink({ title: 'HELLO', files: { 'main.ember': HELLO } }))); await ready(a);
      await a.clickText('#previewBar button', 'Save as my cart'); await a.wait("document.querySelector('.ep-modal-input')", 5000); await fill(a, name); await a.clickText('.ep-modal button', 'Save');
      await a.wait("document.querySelector('.ep-modal') || EP.App.state.cartId !== '#link'", 8000);
    };
    const status = () => a.ev("document.getElementById('statusText').textContent");
    await fresh(a, BASE);
    await makeCart('Second'); await renameTo('Racer');
    check((await picker()).indexOf('my_second=Racer') >= 0, 'review2: Rename keeps the id and shows the new name');
    check(/Renamed to Racer/.test(await status()), 'review2: Rename says what it did: ' + (await status()));
    await saveAs('Second');
    check(!(await dialog(a)) && (await a.ev('EP.App.state.cartId')) === 'my_second_2', 'review2: Save as the old name of a renamed cart makes a new cart without a dialog');
    await saveAs('Racer');
    const d1 = await dialog(a);
    check(d1 && d1.title === 'Replace Racer?', 'review2: Save as the new name of a renamed cart asks to replace it ' + JSON.stringify(d1 && d1.title));
    await a.clickText('.ep-modal button', 'Cancel'); await a.wait("!document.querySelector('.ep-modal')", 5000);
    await openShare(a); await a.clickText('#sharePop button', 'Paste a link or text'); await a.wait("document.querySelector('.ep-modal-input')", 5000);
    await fill(a, JSON.stringify({ format: 'ember-cart', v: 1, title: 'Racer', entry: 'main.ember', files: { 'main.ember': 'fn tick() {}\n' } }));
    await a.clickText('.ep-modal button', 'Import'); await a.wait("/Import Racer/.test((document.querySelector('.ep-modal h3') || {}).textContent || '')", 5000);
    const d2 = await dialog(a);
    check(d2 && d2.title === 'Import Racer' && /Racer/.test(d2.text), 'review2: importing a project with the new name asks too ' + JSON.stringify(d2 && d2.title));
    await a.clickText('.ep-modal button', 'Cancel'); await a.wait("!document.querySelector('.ep-modal')", 5000);
    await makeCart('Third'); await renameTo('racer');
    const names = (await picker()).filter((x) => /=(racer|racer 2)$/i.test(x));
    check(names.length === 2 && new Set(names.map((x) => x.split('=')[1].toLowerCase())).size === 2, 'review2: Rename onto an existing title never makes two of one name ' + names.join('|'));
    check(/was taken/.test(await status()), 'review2: Rename says the name was taken: ' + (await status()));

    await openShare(a); await a.clickText('#sharePop button', 'Paste a link or text'); await a.wait("document.querySelector('.ep-modal-input')", 5000);
    await fill(a, 'https://example.com/some/page');
    await a.clickText('.ep-modal button', 'Import'); await a.wait("/Cannot import this/.test((document.querySelector('.ep-modal h3') || {}).textContent || '')", 5000);
    const d3 = await dialog(a);
    check(d3 && d3.title === 'Cannot import this' && /web address/.test(d3.text), 'review2: a pasted web address is refused ' + JSON.stringify(d3 && d3.title));
    await a.clickText('.ep-modal button', 'OK'); await a.wait("!document.querySelector('.ep-modal')", 5000);
    await openShare(a); await a.clickText('#sharePop button', 'Paste a link or text'); await a.wait("document.querySelector('.ep-modal-input')", 5000);
    await fill(a, 'just some words');
    await a.clickText('.ep-modal button', 'Import'); await a.wait("/Import this text\\?/.test((document.querySelector('.ep-modal h3') || {}).textContent || '')", 5000);
    const d4 = await dialog(a);
    check(d4 && d4.title === 'Import this text?', 'review2: text with no fn, struct or global asks first ' + JSON.stringify(d4 && d4.title));
    await a.clickText('.ep-modal button', 'Cancel'); await a.wait("!document.querySelector('.ep-modal')", 5000);

    // the Share menu: This browser comes second and the last row of the menu is reachable at desktop heights
    for (const [w, h] of [[1280, 900], [980, 800]]) {
      await desk(a, w, h); await openShare(a);
      const m = await a.evj(`(function () { const pop = document.getElementById('sharePop'), pr = pop.getBoundingClientRect(), rn = Array.prototype.filter.call(pop.querySelectorAll('button'), function (b) { return b.textContent === 'Rename'; })[0].getBoundingClientRect();
        const withFade = pop.scrollHeight, wasMore = pop.classList.contains('share-more'); pop.classList.remove('share-more'); const fadeHeight = withFade - pop.scrollHeight; if (wasMore) pop.classList.add('share-more');
        pop.scrollTop = pop.scrollHeight; const last = pop.lastElementChild.getBoundingClientRect(); const more = pop.classList.contains('share-more');
        pop.scrollTop = 0; return { renameInside: rn.bottom <= pr.bottom + 1, lastInside: last.bottom <= pr.bottom + 1, fadeHeight: fadeHeight, scrolls: pop.scrollHeight > pop.clientHeight + 1, fadeAtTop: pop.classList.contains('share-more') || pop.scrollHeight <= pop.clientHeight + 1, more: more }; })()`);
      check(m.renameInside && m.lastInside && m.fadeAtTop && m.fadeHeight === 0, 'review2: at ' + w + ' x ' + h + ' a My cart sees Rename and Delete without scrolling and the last row by scrolling ' + JSON.stringify(m));
      if (h === 800) await a.shot('fix2_share_menu_mycart_980x800');
      await a.key('Escape', 'Escape', 27);
    }
    await desk(a, 1280, 900);

    // a long title does not widen the picker or the toolbar
    const bar = () => a.evj("({ w: Math.round(document.getElementById('cartPick').getBoundingClientRect().width), top: Math.round(document.getElementById('editorWrap').getBoundingClientRect().top + scrollY) })");
    const shortBar = await bar();
    await makeCart('W'.repeat(48));
    const longBar = await bar();
    check(longBar.w <= 14 * 16 + 40 && longBar.top === shortBar.top, 'review2: a 48 character title keeps the picker and the toolbar where they were ' + JSON.stringify([shortBar, longBar]));
    await a.shot('fix2_long_title_toolbar');
  });

  await sect('round3', async () => {
    await a.g.send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
    const picker = () => a.evj("Array.prototype.map.call(document.querySelectorAll('#cartPick option'), function (o) { return o.value + '=' + o.textContent; })");
    const makeCart = async (name) => { await openShare(a); await a.clickText('#sharePop button', 'New cart'); await a.wait("document.querySelector('.ep-modal-input')", 5000); await fill(a, name); const prev = await a.ev('EP.App.state.cartId'); await a.clickText('.ep-modal button', 'Create'); await a.wait("!document.querySelector('.ep-modal') && EP.App.state.cartId !== " + JSON.stringify(prev), 8000); };
    const deleteCart = async () => { await openShare(a); await a.clickText('#sharePop button', 'Delete'); await a.wait("document.querySelector('.ep-modal')", 5000); await a.clickText('.ep-modal button', 'Delete'); await a.wait("/Deleted /.test((document.querySelector('.ep-modal h3') || {}).textContent || '')", 8000); await a.clickText('.ep-modal button', 'Keep it deleted'); await a.wait("!document.querySelector('.ep-modal')", 5000); };
    const pasteText = async (text) => { await openShare(a); await a.clickText('#sharePop button', 'Paste a link or text'); await a.wait("document.querySelector('.ep-modal-input')", 5000); await fill(a, text); await a.clickText('.ep-modal button', 'Import'); await a.wait("!document.querySelector('.ep-modal-input')", 8000); };
    const status = () => a.ev("document.getElementById('statusText').textContent");
    await fresh(a, BASE);
    await makeCart('Trashy'); await deleteCart();
    await makeCart('Other');
    await openShare(a); await a.clickText('#sharePop button', 'Rename'); await a.wait("document.querySelector('.ep-modal-input')", 5000); await fill(a, 'Trashy'); await a.clickText('.ep-modal button', 'Rename'); await a.wait("!document.querySelector('.ep-modal')", 8000);
    await a.ev(a.byText('#logList button.link', 'Put back Trashy') + '.click()'); await a.wait("document.querySelectorAll('#cartPick option').length >= 2 && /back as Trashy 2/.test(document.getElementById('statusText').textContent || '')", 8000);
    const titles = (await picker()).filter((o) => /^my_/.test(o)).map((o) => o.split('=')[1]);
    check(titles.length === 2 && titles.indexOf('Trashy') >= 0 && titles.indexOf('Trashy 2') >= 0, 'round3: Put back under a name another cart took restores it as Trashy 2 ' + JSON.stringify(titles));
    check(/back as Trashy 2/.test(await status()), 'round3: and the status line says so (' + (await status()) + ')');

    await fresh(a, BASE);
    await makeCart('Alpha'); await deleteCart();
    await makeCart('Alpha');
    check((await a.ev('EP.App.state.cartId')) === 'my_alpha_2', 'round3: a new cart named like the trashed one does not take its id (' + await a.ev('EP.App.state.cartId') + ')');
    await a.ev(a.byText('#logList button.link', 'Put back Alpha') + '.click()'); await a.wait("Array.prototype.some.call(document.querySelectorAll('#cartPick option'), function (o) { return o.value === 'my_alpha'; })", 8000);
    const alphas = (await picker()).filter((o) => /^my_alpha/.test(o));
    check(alphas.length === 2 && /^my_alpha=Alpha 2$/.test(alphas.join('|').split('|').filter((o) => o.indexOf('my_alpha=') === 0)[0] || ''), 'round3: and Put back then works ' + JSON.stringify(alphas));

    await pasteText('https://ember.segfault.site/?cart=hello');
    check(!(await dialog(a)) && (await a.ev('EP.App.state.cartId')) === 'hello', 'round3: pasting the stock link of a shipped cart opens that cart (' + await a.ev('EP.App.state.cartId') + ')');
    await pasteText('http://example.com/?cart=nosuchcart');
    const refusal = await dialog(a);
    check(refusal && /web address/.test(refusal.text), 'round3: a stock link for a cart this page does not ship is still refused as a web address');
    await a.clickText('.ep-modal button', 'OK'); await a.wait("!document.querySelector('.ep-modal')", 5000);

    await fresh(a, BASE);
    await pasteText('fn tick() {}\n');
    check(!(await dialog(a)) && (await picker()).some((o) => o === 'my_imported_cart=Imported cart'), 'round3: a first untitled paste is Imported cart ' + JSON.stringify((await picker()).filter((o) => /^my_/.test(o))));
    await pasteText('fn tick() { cls(2); }\n');
    check(!(await dialog(a)) && (await picker()).some((o) => /=Imported cart 2$/.test(o)), 'round3: a second untitled paste is Imported cart 2 and asks nothing ' + JSON.stringify((await picker()).filter((o) => /^my_/.test(o))));
  });

  await sect('phone', async () => {
    const phone = async (p) => {
      await p.g.send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
      await p.g.send('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 5 });
      await p.g.send('Emulation.setEmulatedMedia', { features: [{ name: 'pointer', value: 'coarse' }, { name: 'hover', value: 'none' }] });
    };
    await phone(a); await phone(b);
    await fresh(a, BASE);
    await stage(a, 'last_ember', { 'main.ember': LAST + '\n// edited\n' }); await go(a, BASE); await ready(a);
    await a.ev("EP.App.phone.open('menu')"); await a.wait("EP.App.phone.stack().slice(-1)[0] === 'menu' && document.getElementById('btnShare').getBoundingClientRect().width > 40", 5000);
    check(await a.ev("(function () { const r = document.getElementById('btnShare').getBoundingClientRect(); return r.width > 40 && r.height > 30; })()"), 'phone: Share is a button of the More sheet (Cart actions)');
    if (await a.ev("document.getElementById('sharePop').hidden")) await a.clickEl("document.getElementById('btnShare')"); await a.wait("(function () { var m = document.querySelector('#sharePop .share-meter'); return !!m && m.getClientRects().length > 0; })()", 15000);
    await a.ev("document.getElementById('sharePop').scrollIntoView({ block: 'start' })");
    await a.ev("new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)))");
    await a.shot('final_share_phone_menu');
    check(await a.ev("(function () { const r = document.getElementById('sharePop').getBoundingClientRect(); return r.left >= 0 && r.right <= innerWidth + 1; })()"), 'phone: the Share menu fits the screen width');
    check(await a.ev("getComputedStyle(document.querySelector('#sharePop .share-copy')).display === 'none' && document.getElementById('btnCopy').getBoundingClientRect().height > 30"), 'phone: the sheet keeps its own Copy button and the menu has no Copy section');
    await a.ev('EP.App.phone.closeAll()'); await a.wait('EP.App.phone.stack().length === 0', 3000);
    await fresh(b, BASE + LINK);
    await b.wait("document.querySelector('.ph-chip') && !document.querySelector('.ph-chip').hidden", 5000); await b.shot('final_preview_phone');
    check(await b.ev("(function () { const c = document.querySelector('.ph-chip'); return !!c && !c.hidden && c.getBoundingClientRect().height > 20 && /^Shared: HELLO/.test(c.textContent); })()"), 'phone: the Play view carries a Shared chip');
    await b.shot('fix2_phone_preview_chip');
    const chipGeometry = (title) => b.evj(`(function () {
      EP.App.phone.setPreviewChip(${JSON.stringify(title)});
      const c = document.querySelector('.ph-chip').getBoundingClientRect(), s = document.querySelector('.ph-chip-s').getBoundingClientRect();
      const hit = ['dpad', 'btnA', 'btnB', 'btnStart', 'btnSelect', 'infoBtn'].filter(function (id) {
        const r = document.getElementById(id).getBoundingClientRect();
        return c.left < r.right + 16 && c.right > r.left - 16 && c.top < r.bottom + 16 && c.bottom > r.top - 16;
      });
      const bar = document.querySelector('.ph-bar-el'), fab = document.querySelector('.ph-fab');
      const barTop = bar && getComputedStyle(bar).display !== 'none' ? bar.getBoundingClientRect().top : innerHeight;
      const fabLeft = fab && getComputedStyle(fab).display !== 'none' ? fab.getBoundingClientRect().left : innerWidth;
      return { height: Math.round(c.height), hit: hit, saveShown: s.left >= c.left && s.right <= c.right + 0.5 && s.right <= innerWidth, clearOfBar: c.bottom <= barTop, clearOfFab: c.right <= fabLeft };
    })()`);
    for (const [w, h] of [[390, 844], [375, 667], [375, 548], [844, 390]]) {
      await b.g.send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 2, mobile: true });
      await b.wait("innerWidth === " + w + " && innerHeight === " + h, 5000);
      await b.ev("new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)))");
      for (const title of ['HELLO', 'A very long shared cart title that goes on and on for ever']) {
        const m = await chipGeometry(title);
        check(m.height === 44 && m.hit.length === 0 && m.saveShown && m.clearOfBar && m.clearOfFab, 'phone: at ' + w + 'x' + h + ' the chip (' + title.length + ' characters) is 44 px tall, shows Save and covers no control ' + JSON.stringify(m));
      }
    }
    await b.g.send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
    await b.wait("innerWidth === 390 && innerHeight === 844", 5000);
    await b.ev("EP.App.phone.setPreviewChip('HELLO')");
    await b.ev("EP.App.phone.open('menu')"); await b.wait("EP.App.phone.stack().slice(-1)[0] === 'menu' && !document.getElementById('previewBarMore').hidden", 5000);
    check(await b.ev("(function () { const e = document.getElementById('previewBarMore'); return !e.hidden && e.getBoundingClientRect().height > 20; })()"), 'phone: the More sheet carries the preview line');
    await b.shot('final_preview_phone_more');
    await b.ev('EP.App.phone.closeAll()'); await b.wait('EP.App.phone.stack().length === 0', 3000);
    await b.ev("EP.App.phone.open('code')"); await b.wait("EP.App.phone.stack().slice(-1)[0] === 'code' && !document.getElementById('previewBar').hidden", 5000);
    check(await b.ev("(function () { const e = document.getElementById('previewBar'); return !e.hidden && e.getBoundingClientRect().height > 20; })()"), 'phone: the Code sheet carries the preview banner');
    await b.clickText('#previewBar button', 'Save as my cart'); await b.wait("document.querySelector('.ep-modal-input')", 5000);
    await fill(b, 'Phone copy');
    await b.shot('final_save_as_phone');
    await b.clickText('.ep-modal button', 'Save');
    check(await b.wait("EP.App.state.cartId === 'my_phone_copy'", 10000), 'phone: Save as my cart works inside the code sheet');
    await b.ev('EP.App.phone.closeAll()'); await b.wait("EP.App.phone.stack().length === 0 && location.hash === ''", 5000);
    check((await b.ev('location.hash')) === '', 'phone: the fragment is gone after the sheets unwind');

    // a dialog opened from the More sheet sits above the sheet: its first button is what a tap reaches
    const unwind = async (p) => { await p.ev('EP.App.phone.closeAll()'); await p.wait('EP.App.phone.stack().length === 0', 4000); };
    const topmost = (p) => p.ev("(function () { const bs = document.querySelectorAll('.ep-modal button'); const first = Array.prototype.filter.call(bs, function (x) { return !x.disabled; })[0]; if (!first) return false; const r = first.getBoundingClientRect(); const hit = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2); return !!hit && !!hit.closest('.ep-modal'); })()");
    const moreAction = async (p, label) => {
      await unwind(p); await p.ev("EP.App.phone.open('menu')"); await p.wait("EP.App.phone.stack().slice(-1)[0] === 'menu'", 5000);
      if (await p.ev("document.getElementById('sharePop').hidden")) await p.clickEl("document.getElementById('btnShare')"); await p.wait("(function () { var m = document.querySelector('#sharePop .share-meter'); return !!m && m.getClientRects().length > 0; })()", 15000);
      if (!selectHeight) selectHeight = await p.ev("(function () { const o = document.querySelector('.share-opts select'); return o ? o.getBoundingClientRect().height : 0; })()");
      await p.clickText('#sharePop button', label); await p.wait("document.querySelector('.ep-modal button')", 10000);
      await p.ev("new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)))");
    };
    let selectHeight = 0;
    await fresh(a, BASE);
    await moreAction(a, 'Paste a link or text');
    check(await topmost(a), 'phone: Paste a link or text from the More sheet opens above the sheet');
    await a.shot('fix1_phone_paste_above_sheet');
    check(selectHeight >= 44, 'phone: the embed view select is ' + selectHeight + ' px tall (44 or more)');
    await a.clickText('.ep-modal button', 'Cancel');
    check(await a.ev("document.querySelectorAll('.ep-modal').length === 0"), 'phone: a tap on Cancel closes it');
    await moreAction(a, 'New cart');
    check(await topmost(a), 'phone: New cart from the More sheet opens above the sheet');
    await fill(a, 'Phone mine'); await a.clickText('.ep-modal button', 'Create');
    check(await a.wait("EP.App.state.cartId === 'my_phone_mine'", 8000), 'phone: a tap on Create in that dialog makes the cart');
    await moreAction(a, 'Rename');
    check(await topmost(a), 'phone: Rename from the More sheet opens above the sheet');
    await a.clickText('.ep-modal button', 'Cancel');
    await moreAction(a, 'Delete');
    check(await topmost(a), 'phone: Delete from the More sheet opens above the sheet');
    await a.clickText('.ep-modal button', 'Cancel');
    const sheetTitle = () => a.ev("document.querySelector('.ph-menu .ph-mtitle').textContent + '|' + document.querySelector('#cartPick').selectedOptions[0].textContent");
    await moreAction(a, 'Rename'); await fill(a, 'Phone racer'); await a.clickText('.ep-modal button', 'Rename'); await a.wait("!document.querySelector('.ep-modal')", 8000);
    await unwind(a); await a.ev("EP.App.phone.open('menu')"); await a.wait("EP.App.phone.stack().slice(-1)[0] === 'menu'", 5000);
    check(await sheetTitle() === 'Phone racer|Phone racer', 'phone: the More sheet title follows Rename ' + await sheetTitle());
    await moreAction(a, 'Delete'); await a.clickText('.ep-modal button', 'Delete'); await a.wait("/Deleted Phone racer/.test((document.querySelector('.ep-modal h3') || {}).textContent || '')", 8000);
    const gone = await dialog(a);
    check(gone && gone.title === 'Deleted Phone racer' && gone.buttons.join('|') === 'Put back Phone racer|Keep it deleted' && /Put back stays in the Log until you delete another cart/.test(gone.text), 'phone: Delete says so in a dialog with Put back and Keep it deleted ' + JSON.stringify(gone));
    await a.shot('fix2_phone_deleted_notice');
    await a.clickText('.ep-modal button', 'Put back Phone racer'); await a.wait("!document.querySelector('.ep-modal') && Array.prototype.some.call(document.querySelectorAll('#cartPick option'), function (o) { return o.value === 'my_phone_mine'; })", 8000);
    check((await a.evj("Array.prototype.map.call(document.querySelectorAll('#cartPick option'), function (o) { return o.value; })")).indexOf('my_phone_mine') >= 0, 'phone: Put back from that dialog brings the cart back');
    await unwind(a); await a.ev("EP.App.phone.open('menu')"); await a.wait("EP.App.phone.stack().slice(-1)[0] === 'menu'", 5000);
    const afterDelete = await sheetTitle();
    check(afterDelete.split('|')[0] === afterDelete.split('|')[1], 'phone: the More sheet title matches the picker after Put back ' + afterDelete);
    await unwind(a);
    await moreAction(a, 'Paste a link or text');
    await a.ev(`(function () { const i = document.querySelector('.ep-modal-input'); i.value = ${JSON.stringify(JSON.stringify({ format: 'ember-cart', v: 1, title: 'Phone racer', entry: 'main.ember', files: { 'main.ember': '// x\n' } }))}; i.dispatchEvent(new Event('input')); })()`);
    await a.clickText('.ep-modal button', 'Import'); await a.wait("/^Import/.test((document.querySelector('.ep-modal h3') || {}).textContent || '')", 8000);
    check((await dialog(a)) && /^Import/.test((await dialog(a)).title) && await topmost(a), 'phone: the import conflict opens above the sheet');
    await a.clickText('.ep-modal button', 'Cancel');
    await unwind(a);
    await fresh(b, BASE + LINK);
    await b.ev("EP.App.phone.open('menu')"); await b.wait("EP.App.phone.stack().slice(-1)[0] === 'menu'", 5000);
    await b.clickText('#previewBarMore button', 'Save as my cart'); await b.wait("document.querySelector('.ep-modal button')", 10000);
    await b.ev("new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)))");
    check(await topmost(b), 'phone: Save as my cart from the preview line of the More sheet opens above the sheet');
    check((await b.ev("document.querySelectorAll('.ep-modal').length")) === 1, 'phone: one tap makes one dialog');
    await b.clickText('.ep-modal button', 'Cancel');
    await unwind(b);
    for (const p of [a, b]) { await p.g.send('Emulation.setTouchEmulationEnabled', { enabled: false }); await p.g.send('Emulation.setEmulatedMedia', { features: [] }); await p.g.send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false }); }
  });

  await sect('round31', async () => {
    for (const p of [a, b]) { await p.g.send('Emulation.setTouchEmulationEnabled', { enabled: false }); await p.g.send('Emulation.setEmulatedMedia', { features: [] }); await p.g.send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false }); }   // the phone section may have ended on an error before its own reset
    const desk = { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false };
    const cutLink = LINK.slice(0, -30);
    const dialogSeen = (p) => p.evj(`(function () { const m = document.querySelector('.ep-modal'); if (!m) return null; const r = m.getBoundingClientRect();
      return { title: m.querySelector('h3').textContent, text: m.textContent, inView: r.width > 100 && r.top >= 0 && r.bottom <= innerHeight + 1 && r.left >= 0 && r.right <= innerWidth + 1, hash: location.hash }; })()`);
    for (const [label, metrics] of [['1280x900', desk], ['390x844', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true }]]) {
      await b.g.send('Emulation.setDeviceMetricsOverride', metrics);
      await fresh(b, BASE + cutLink); await b.wait("document.querySelector('.ep-modal h3')", 5000);
      const d = await dialogSeen(b);
      check(!!d && d.title === 'Cannot open this link' && /cut short or changed/.test(d.text) && d.inView, 'round31: a cut link opens a dialog in view at ' + label + ' ' + JSON.stringify(d && d.title));
      check(!!d && d.hash === '', 'round31: and the fragment is gone, so a reload does not repeat it at ' + label);
    }
    await b.g.send('Emulation.setDeviceMetricsOverride', desk);

    const timeOpen = async (hash, until) => { const t0 = Date.now(); await go(b, BASE + hash); await b.wait(until || 'EP.App.state.loaded', 90000); await b.ev('1'); return Date.now() - t0; };
    const link = (files, extra) => {
      const json = Buffer.from(JSON.stringify(Object.assign({ format: Share.FORMAT, v: 1, title: 't', entry: 'main.ember', files }, extra || {})));
      return '#share=1.z.' + json.length + '.' + ('00000000' + Share.fnv1a(json).toString(16)).slice(-8) + '.' + Share.b64urlEncode(new Uint8Array(zlib.deflateRawSync(json)));
    };
    const comments = (n) => '// x\n'.repeat(n);
    const control = link({ 'main.ember': 'import "a.ember";\n' + HELLO, 'a.ember': comments(19000) });
    const cycles = await link({ 'main.ember': 'import "a.ember";\n' + HELLO, 'a.ember': 'import "a.ember";\n'.repeat(19000) });
    const base = await timeOpen(control);
    const slow = await timeOpen(cycles);
    // the two times are told on CI (a shared small machine), judged where the machine is ours
    check(process.env.CI === 'true' || slow < base + 1000, 'round31: 19,000 import cycle lines open as fast as 19,000 comment lines (' + slow + ' ms against ' + base + ' ms' + (process.env.CI === 'true' ? ', told only on CI' : '') + ')');
    const logRows = await b.ev("document.querySelectorAll('#logList > *').length");
    check(logRows < 40, 'round31: the Log holds a few rows of them, not one per line (' + logRows + ')');
    const tabs = { tabs: ['main.ember', 'a.ember'], active: 'a.ember' };
    const bigControl = await link({ 'main.ember': 'import "a.ember";\n' + HELLO, 'a.ember': comments(55000) }, tabs);
    const broken = await link({ 'main.ember': 'import "a.ember";\n' + HELLO, 'a.ember': 'import "n.ember";\n'.repeat(55000) }, tabs);
    const fastest = async (n, run) => { let best = Infinity; for (let i = 0; i < n; i++) best = Math.min(best, await run()); return best; };
    const baseTab = await fastest(3, () => timeOpen(bigControl));
    const slowTab = await fastest(3, () => timeOpen(broken, 'EP.App.state.errCount > 0'));
    const marks = await b.ev("document.querySelectorAll('.ed-tint, .ed-dot, .ed-squiggle').length");
    check((process.env.CI === 'true' || slowTab < 1.6 * baseTab + 500) && marks > 0 && marks < 700, 'round31: 55,000 broken import lines in the open tab cost about what the plain file does (' + slowTab + ' ms against ' + baseTab + ' ms, ' + marks + ' marks, load ' + load() + ')');

    const LONG = 'a'.repeat(58) + '.ember', LEGACY = 'a'.repeat(63) + '.ember';
    await fresh(a, BASE);
    await stage(a, 'hello', { 'main.ember': 'import "' + LONG + '";\n' + HELLO, [LONG]: 'fn long_one() {}\n' }); await go(a, BASE); await ready(a);
    check(await a.wait('EP.App.session().order.length === 2', 20000), 'round31: the project opens with its two files (' + await a.ev('EP.App.session().order.length') + ')');
    if (!(await a.ev("!!document.querySelector('#fileTabs .ft-list:not([hidden])')"))) await a.clickEl("document.querySelector('#fileTabs .ft-files')"); await a.wait("document.querySelector('#fileTabs .ft-list:not([hidden])')", 10000);
    check(await a.wait(`document.querySelector('#fileTabs .ft-act[aria-label="Duplicate ${LONG}"]')`, 10000), 'round31: the list offers Duplicate for the long name (' + await a.ev("document.documentElement.className + ' | ' + Array.prototype.map.call(document.querySelectorAll('#fileTabs .ft-act'), function (b) { return b.getAttribute('aria-label').slice(0, 20); }).join(',') + ' | ' + document.getElementById('fileTabs').className") + ')');
    await a.clickEl(`document.querySelector('#fileTabs .ft-act[aria-label="Duplicate ${LONG}"]')`);
    await a.wait('EP.App.session().order.length === 3', 5000);
    const order = await a.evj('EP.App.session().order');
    check(order.length === 3 && order.every((n) => n.length <= 64), 'round31: Duplicate of a 64 character name stays within 64 characters ' + JSON.stringify(order.map((n) => n.length)));
    const m = await openShare(a);
    check(!btnOf(m, 'Copy link').d && !!btnOf(m, 'Copy embed code'), 'round31: so the copy can be shared');
    const dup = fragmentOf(m.code);
    await a.key('Escape', 'Escape', 27);
    check(await fresh(b, BASE + dup) && (await b.ev('EP.App.state.cartId')) === '#link', 'round31: and its link opens');

    await fresh(a, BASE);
    await stage(a, 'hello', { 'main.ember': 'import "' + LEGACY + '";\n' + HELLO, [LEGACY]: 'fn legacy() {}\n' }); await go(a, BASE); await ready(a);
    const legacy = await openShare(a);
    check(btnOf(legacy, 'Copy link').d && !btnOf(legacy, 'Copy embed code') && btnOf(legacy, 'Download project').d && /rename it/.test(legacy.notes.join(' ')), 'round31: a stored name over 64 characters gets no link, embed code or project download, and the menu says to rename ' + legacy.notes.join(' ').slice(0, 80));
    check(!btnOf(legacy, 'Download .ember').d, 'round31: Download .ember still works');
    await a.shot('r3_fix1_share_menu_long_name');
    await a.key('Escape', 'Escape', 27);

    await fresh(a, BASE);
    const clip = 'fn a() {}\n// --- begin import: ' + 'a'.repeat(59) + '.ember ---\nfn b() {}\n// --- end import: ' + 'a'.repeat(59) + '.ember ---\n';
    await openShare(a); await a.clickText('#sharePop button', 'Paste a link or text'); await a.wait("document.querySelector('.ep-modal-input')", 5000); await fill(a, clip); await a.clickText('.ep-modal button', 'Import'); await a.wait("/Cannot import this/.test((document.querySelector('.ep-modal h3') || {}).textContent || '')", 8000);
    const refused = await dialog(a);
    check(!!refused && refused.title === 'Cannot import this' && /at most 64 characters/.test(refused.text), 'round31: pasted source with a 65 character file name is refused ' + JSON.stringify(refused && refused.text.slice(0, 60)));

    // round 3.2: titles that never count up, a delete that cannot offer a download, Put back that shows the cart
    const importTwice = async (title) => {
      const text = Share.projectFileText({ title: title, files: { 'main.ember': HELLO } });
      for (let i = 0; i < 2; i++) {
        await openShare(a); await a.clickText('#sharePop button', 'Paste a link or text'); await a.wait("document.querySelector('.ep-modal-input')", 5000); await fill(a, text); await a.clickText('.ep-modal button', 'Import'); await a.wait("!document.querySelector('.ep-modal-input')", 8000);
      }
      await a.clickText('.ep-modal button', 'Import as a copy');
      const t0 = Date.now();
      const answered = await Promise.race([a.ev('1 + 1').then(() => true), sleep(8000).then(() => false)]);
      await a.wait("!document.querySelector('.ep-modal') && document.querySelectorAll('#cartPick option[value^=my_]').length >= 2", 8000);
      return { answered: answered, ms: Date.now() - t0, titles: (await a.evj("Array.prototype.map.call(document.querySelectorAll('#cartPick option'), function (o) { return o.value + '=' + o.textContent; })")).filter((o) => /^my_/.test(o)).map((o) => o.split('=')[1]) };
    };
    for (const title of ['Run 9007199254740992', 'Level 100000000000000000000', 'Num 99999999999999999999999']) {
      await fresh(a, BASE);
      const r = await importTwice(title);
      check(r.answered && r.ms < 3000 && r.titles.length === 2 && r.titles.every((t) => !/e\+/.test(t)) && r.titles[0] !== r.titles[1], 'round32: Import as a copy of "' + title + '" finishes with a free title ' + JSON.stringify(r));
    }
    await fresh(a, BASE);
    const run7 = await importTwice('Run 7');
    check(run7.titles.indexOf('Run 8') >= 0, 'round32: a short number still counts on: Run 7 -> Run 8 ' + JSON.stringify(run7.titles));

    await fresh(a, BASE);
    await stage(a, 'hello', { 'main.ember': 'import "' + LEGACY + '";\n' + HELLO, [LEGACY]: 'fn legacy() {}\n' }); await go(a, BASE); await ready(a);
    await openShare(a); await a.clickText('#sharePop button', 'New cart'); await a.wait("document.querySelector('.ep-modal-input')", 5000); await fill(a, 'Longy');
    await a.ev("document.querySelectorAll('.ep-modal input[type=radio]')[1].click()");
    await a.clickText('.ep-modal button', 'Create'); await a.wait("!document.querySelector('.ep-modal') && EP.App.state.cartId === 'my_longy'", 8000);
    const longy = await openShare(a);
    check(btnOf(longy, 'Download project').d, 'round32: the Longy cart has the long name and no project download');
    await a.key('Escape', 'Escape', 27);
    await openShare(a); await a.clickText('#sharePop button', 'Delete'); await a.wait("document.querySelector('.ep-modal h3')", 5000);
    const del = await dialog(a);
    check(!!del && /^Delete Longy/.test(del.title) && del.buttons.indexOf('Download project') < 0 && /rename it to download/.test(del.text) && (await a.ev("document.querySelectorAll('.ep-modal').length")) === 1, 'round32: Delete of a cart with a long file name offers no download and says why ' + JSON.stringify(del));
    await a.shot('r3_fix2_delete_long_name');
    await a.clickText('.ep-modal button', 'Cancel'); await a.wait("!document.querySelector('.ep-modal')", 5000);

    await fresh(a, BASE);
    await openShare(a); await a.clickText('#sharePop button', 'New cart'); await a.wait("document.querySelector('.ep-modal-input')", 5000); await fill(a, 'Trashy'); await a.clickText('.ep-modal button', 'Create'); await a.wait("!document.querySelector('.ep-modal') && EP.App.state.cartId === 'my_trashy'", 8000);
    await openShare(a); await a.clickText('#sharePop button', 'Delete'); await a.wait("document.querySelector('.ep-modal h3')", 5000); await a.clickText('.ep-modal button', 'Delete'); await a.wait("/Deleted Trashy/.test((document.querySelector('.ep-modal h3') || {}).textContent || '')", 8000);
    await a.clickText('.ep-modal button', 'Put back Trashy'); await a.wait("!document.querySelector('.ep-modal') && EP.App.state.cartId === 'my_trashy'", 8000);
    check((await a.ev('EP.App.state.cartId')) === 'my_trashy' && (await a.ev("document.getElementById('cartPick').value")) === 'my_trashy', 'round32: Put back from the notice opens the cart it restored (' + await a.ev('EP.App.state.cartId') + ')');

    await fresh(b, BASE + LINK.slice(0, -30));
    const boot = await b.evj("({ modal: !!document.querySelector('.ep-modal'), active: document.activeElement && document.activeElement.textContent })");
    await b.shot('r3_fix2_boot_cut_link_focus');
    check(boot.modal && boot.active === 'OK', 'round32: a link that cannot be read leaves the focus on the dialog\'s OK, not the game ' + JSON.stringify(boot));
  });

  await sect('nocompress', async () => {
    await A.send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
    await a.g.send('Emulation.setTouchEmulationEnabled', { enabled: false });
    const id = (await A.send('Page.addScriptToEvaluateOnNewDocument', { source: 'delete window.CompressionStream; delete window.DecompressionStream;' })).result.identifier;
    await fresh(a, BASE);
    await stage(a, 'last_ember', { 'main.ember': LAST + '\n// edited\n' }); await go(a, BASE); await ready(a);
    const m = await openShare(a);
    check(btnOf(m, 'Copy link').d && /cannot pack it/.test(m.notes.join(' ')), 'nocompress: LAST EMBER is too big in this browser, and the menu says why');
    await a.ev('localStorage.clear()'); await stage(a, 'hello', THREE); await go(a, BASE); await ready(a);
    const m2 = await openShare(a);
    check(/#share=1\.p\./.test(fragmentOf(m2.code)), 'nocompress: a link made without CompressionStream is plain');
    check(await fresh(a, BASE + LINK) && (await a.ev('EP.App.state.cartId')) === '#link', 'nocompress: a z link still opens without DecompressionStream, with the page\'s own inflate');
    await A.send('Page.removeScriptToEvaluateOnNewDocument', { identifier: id });
  });
}

try {
  await runModule('wasm', '');
  await once();
  if (!process.env.ONLYEH) await runModule('wasm2js', '?js=1');
} finally {
  console.log('== ' + checks + ' checks, ' + fails + ' failed (load ' + load() + ')');
  A.close(); B.close(); srv.close();
  await stopShell(DBG); await stopShell(DBG2);
}
process.exit(fails ? 1 : 0);
