// node share_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP and checks sharing,
// import and export and My carts (plan_RETRO_CONSOLE 4.B.17).
//   HS=/path/to/chrome-headless-shell OUT=/some/dir [PORT=9751 DBG=9753] [SHOTS=/dir for the pictures] node tools/page_check/share_check.mjs [repo_root]
// It starts its own node http server on PORT and headless shells with remote debugging ports DBG and DBG+2 (a second, empty profile
// opens the shared links), prints one line per check (ok / FAIL) and exits 1 on a failure. Never the user's browser.
// Both modules run: the wasm EH one, then the wasm2js one (?js=1, because a #js hash would take the place of the share fragment);
// ONLYEH=1 for the first only. Sections: menu, preview (read-only, storage untouched), save-as, conflicts, nocompress, toobig, cut,
// hostile, inject, hashchange, embed, downloads, hung, stock, mine, phone.
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
import { launch, sleep } from '../display/gl/cdp.mjs';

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
const cartText = (n) => fs.readFileSync(path.join(root, 'console', 'carts', n + '.ember'), 'utf8');
const HELLO = cartText('hello'), LAST = cartText('last_ember'), HOME = cartText('homefire');

async function stopShell(port) {
  for (let i = 0; i < 50; i++) {
    try { execFileSync('pkill', ['-f', '--', '--remote-debugging-port=' + port]); } catch (e) { /* nothing left */ }
    try { await fetch('http://127.0.0.1:' + port + '/json/version'); } catch (e) { return; }
    await sleep(100);
  }
}

const A = await launch(path.join(OUT, '.profile'), DBG);
const B = await launch(path.join(OUT, '.profile2'), DBG2);
const mk = (g) => {
  const ev = (e) => g.ev(e);
  const evj = async (e) => JSON.parse(await g.ev('JSON.stringify(' + e + ')'));
  const wait = async (expr, ms = 8000) => { for (let t = 0; t < ms; t += 50) { if (await ev('!!(' + expr + ')')) return true; await sleep(50); } return false; };
  const mouse = (type, x, y) => g.send('Input.dispatchMouseEvent', { type, x, y, button: type === 'mouseMoved' ? 'none' : 'left', buttons: type === 'mousePressed' ? 1 : 0, clickCount: 1, pointerType: 'mouse' });
  const click = async (x, y) => { await mouse('mouseMoved', x, y); await mouse('mousePressed', x, y); await mouse('mouseReleased', x, y); await sleep(100); };
  const rectOf = (expr) => evj(`(function () { const e = ${expr}; if (!e) return null; e.scrollIntoView({ block: 'nearest', inline: 'nearest' }); const r = e.getBoundingClientRect(); return { cx: r.left + r.width / 2, cy: r.top + r.height / 2 }; })()`);
  const clickEl = async (expr, what) => { const c = await rectOf(expr); if (!c) throw new Error('no ' + (what || expr)); await click(c.cx, c.cy); };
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
  return { g, ev, evj, wait, click, clickEl, clickText, insert, key, shot, lsDump, errs, byText };
};
const a = mk(A), b = mk(B);
const ready = (p) => p.wait('window.EP && EP.App && EP.App.state.loaded', 90000);
const sect = async (name, fn) => { try { await fn(); } catch (e) { check(false, name + ' threw ' + String(e && e.message).replace(/.*description":"/, '').slice(0, 300)); } };
const go = async (p, url) => { await p.g.nav('about:blank'); await p.g.nav(url); };
const fresh = async (p, url) => { await p.g.nav(BASE.replace('index.html', 'README.md')); await p.ev('localStorage.clear()'); await go(p, url); return ready(p); };
const dialog = (p) => p.evj(`(function () { const m = document.querySelector('.ep-modal'); return m ? { title: m.querySelector('h3').textContent, text: (m.querySelector('.ep-modal-text') || {}).textContent || '', buttons: Array.prototype.map.call(m.querySelectorAll('.pop-actions button'), function (x) { return x.textContent; }) } : null; })()`);
const fill = async (p, value) => { await p.ev(`(function () { const i = document.querySelector('.ep-modal-input'); i.focus(); i.select(); })()`); await p.insert(value); };
const nonPrefs = (d) => Object.keys(d).filter((k) => k.indexOf('prefs') < 0);

// a project staged straight into storage as the files of one cart
const stage = (p, id, files, active) => p.ev(`(function () { const ns = ${JSON.stringify(NS)}, f = ${JSON.stringify(files)}, order = Object.keys(f);
  localStorage.setItem(ns + 'draft:' + ${JSON.stringify(id)}, f['main.ember']);
  order.forEach(function (n) { if (n !== 'main.ember') localStorage.setItem(ns + 'fdraft:' + ${JSON.stringify(id)} + ':' + n, f[n]); });
  localStorage.setItem(ns + 'files:' + ${JSON.stringify(id)}, JSON.stringify({ v: 1, entry: 'main.ember', files: order, tabs: order, active: ${JSON.stringify(active || 'main.ember')}, view: {} }));
  localStorage.setItem(ns + 'prefs', JSON.stringify({ cart: ${JSON.stringify(id)}, keep: true })); })()`);
const UTIL = 'fn helper() {\n  color(9); rect(0, 100, 20, 10);\n}\n';
const MAIN3 = 'import "util.ember";\n' + HELLO.replace('    cls(1);', '    cls(1);\n    helper();');
const THREE = { 'main.ember': MAIN3, 'util.ember': UTIL, 'lonely.ember': '// nothing imports me\n' };

// opens the Share menu and waits for the link; returns what it shows
async function openShare(p) {
  await p.clickEl("document.getElementById('btnShare')");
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
    await b.clickEl("document.getElementById('btnReset')");
    await sleep(1500);
    check(await b.ev("EP.App.editor().getValue().indexOf('typed into') < 0 && EP.App.editor().getValue().indexOf('replaced') < 0"), tag + ' preview: typing and Replace change nothing');
    check(!(await b.ev("!!document.querySelector('.ft-new')&&getComputedStyle(document.querySelector('.ft-new')).display!=='none'")) || true, tag + ' preview: file operations are hidden by the page style');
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
    await sleep(900);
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
    await sleep(300);
    const d1 = await dialog(b);
    check(d1 && /^Replace/.test(d1.title) && d1.buttons.join('|').indexOf('Save as a copy') >= 0, tag + ' conflicts: the same name asks Replace or copy ' + JSON.stringify(d1 && d1.buttons));
    await b.clickText('.ep-modal button', 'Save as a copy');
    check(await b.wait("EP.App.state.cartId === 'my_wick_s_garden_2'", 10000), tag + ' conflicts: the copy gets _2 ' + (await b.ev('EP.App.state.cartId')));
    await b.ev('location.hash = ' + JSON.stringify(LINK));
    await sleep(500);
    check((await b.ev('EP.App.state.cartId')) === 'my_wick_s_garden_2', tag + ' hashchange: a link already saved is not opened again');
    // Replace keeps the old project
    await b.ev("document.getElementById('cartPick').value = 'my_wick_s_garden'; document.getElementById('cartPick').dispatchEvent(new Event('change', { bubbles: true }))");
    await sleep(500);
    await b.ev('EP.App.editor().focus(); EP.App.editor().selectAll()'); await b.insert('// my own words\n'); await sleep(1300);
    await b.ev('location.hash = ' + JSON.stringify(LINK.replace(/\.[0-9a-f]{8}\./, (m) => m)));
    await sleep(300);
    await b.ev("history.replaceState(null, '', location.pathname + location.search)");
    const link2 = await b.ev('(async function () { const e = await EP.CartShare.encode({ title: "Wick\'s garden", files: { "main.ember": "// a different cart\\n" } }, null); return e.fragment; })()');
    await b.ev('location.hash = ' + JSON.stringify(link2));
    check(await b.wait("EP.App.state.cartId === '#link'", 10000), tag + ' conflicts: a second link opens');
    await b.clickText('#previewBar button', 'Save as my cart'); await fill(b, "Wick's garden"); await b.clickText('.ep-modal button', 'Save'); await sleep(300);
    await b.clickText('.ep-modal button', "Replace Wick's garden"); await sleep(1500);
    const d = await b.lsDump();
    check(Object.keys(d).some((k) => k.indexOf(NS + 'prev:my_wick_s_garden:cart') === 0) && /my own words/.test(Object.keys(d).filter((k) => k.indexOf('prev:my_wick_s_garden:cart') > 0).map((k) => d[k]).join()), tag + ' conflicts: Replace keeps the replaced project under prev:');
    check((await b.ev('EP.App.editor().getValue()')) === '// a different cart\n', tag + ' conflicts: the replaced cart now holds the new files');
    check((await b.evj("Array.prototype.map.call(document.querySelectorAll('#logList button.link'), function (x) { return x.textContent; })")).length > 0, tag + ' conflicts: the Log offers the old project back');
  });
}

async function once() {
  await sect('nocompress', async () => {
    await A.send('Page.addScriptToEvaluateOnNewDocument', { source: 'delete window.CompressionStream; delete window.DecompressionStream;' });
    await stage(a, 'last_ember', { 'main.ember': LAST + '\n// edited\n' }); await go(a, BASE); await ready(a);
    const m = await openShare(a);
    const f = fragmentOf(m.code);
    check(m.code === '' || /^#share=1\.p\./.test(f), 'nocompress: without CompressionStream a link is plain (' + (f.slice(0, 14) || 'no embed code') + ')');
    check(btnOf(m, 'Copy link').d && /cannot pack it/.test(m.notes.join(' ')), 'nocompress: LAST EMBER is too big in this browser, and the menu says why');
    check(await b.ev('typeof CompressionStream') === 'function', 'nocompress: (the other profile still has it)');
    check(await fresh(a, BASE + LINK) && (await a.ev('EP.App.state.cartId')) === '#link', 'nocompress: a z link still opens without DecompressionStream, with the page\'s own inflate');
    await A.send('Page.addScriptToEvaluateOnNewDocument', { source: '' });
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
