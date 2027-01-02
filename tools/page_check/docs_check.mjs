// node docs_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP and checks the Docs panel
// (web/console/ide_docs_ui.js, plan_RETRO_CONSOLE 4.E.10): its tabs, navigation, search, cards on terms, colour-coded code, example actions,
// the editor's go to definition, keyboard reach and the phone sheet. Both modules run (the wasm EH one, then wasm2js under #js; ONLYEH=1 for the first only).
//   HS=/path/to/chrome-headless-shell OUT=/some/dir [PORT=9561 DBG=9563] [SHOTS=/dir] [SCHEME=dark|light] node tools/page_check/docs_check.mjs [repo_root]
// It starts its own node http server on PORT and a headless shell on DBG (profile in OUT/.profile), prints one line per check (ok / FAIL) and
// exits 1 on a failure. Per module and per size (1280x900 with a mouse; 390x844 phone with touch) the sections are:
//   open      nothing is built until the panel opens; then four tabs, no console error, the bounded window scrolls inside itself
//   tabs      Start, Reference, Guide and Keys; the counts of the groups; every guide page; one row per action
//   guide     a page by its title, the outline follows the scroll, breadcrumbs, previous and next, the folded section, a link between pages
//   search    groups of results, the keyboard (/, Up, Down, Enter, Esc), a click, nothing found
//   cards     hover (desktop) or tap (phone) on a native, a keyword and an annotation: the card, its buttons, Esc and an outside tap close it
//   colour    coloured inline code, swatches in sprite art, hex chips, plain text staying plain, the h4 rule on the phone
//   actions   Insert on a native and on an example, none where a page is not for carts, the status line, Undo takes it back
//   insert check  a call that would not compile is refused with the reason, the game untouched; the message follows the panel closing; a match body is refused and the guide's match example inserts; the time of an Insert on HOMEFIRE
//   placement Insert with the caret in sprite art, on a closing brace and on an annotation; typing closes the message; the Reference rail follows the scroll
//   editor    F12 on a native and on a keyword, More keys in the ? card
//   keyboard  Tab reaches the tabs, the search field, the rail and the actions; arrows move between tabs
//   place     the last tab and page come back after a reload
//   phone     no page scroll in the sheet, 44 px targets, a 16 px search field, the card above the bar, Insert closing the sheet onto the code
// ONLY=<regex> runs just the sections whose names match (each still boots its page). Never the user's browser, never ports 8765-8768.
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { launch, sleep, endBrowser } from '../display/gl/cdp.mjs';
import { makePress } from './press.mjs';
import { tool } from './person.mjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9561), DBG = +(process.env.DBG || 9563);
const SHOTS = process.env.SHOTS || path.join(OUT, 'shots');
fs.mkdirSync(SHOTS, { recursive: true });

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
let URL0 = BASE;

let fails = 0, checks = 0;
function check(cond, msg) { checks++; console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; }
const load = () => os.loadavg().map((x) => x.toFixed(1)).join(' ');
const stopShell = () => endBrowser(DBG);

const g = await launch(path.join(OUT, '.profile'), DBG);
const ev = (e) => g.ev(e);
const evj = async (e) => JSON.parse(await g.ev('JSON.stringify(' + e + ')'));
const wait = async (expr, ms = 8000) => {
  const end = Date.now() + ms;
  for (;;) {
    if (await ev('!!(' + expr + ')')) return true;
    if (Date.now() >= end) return false;
    await sleep(25);
  }
};
const errs = () => g.logs().filter((l) => /^(error|EXC)/.test(l));
const centre = (sel, nth = 0) => evj(`(function () { const e = document.querySelectorAll(${JSON.stringify(sel)})[${nth}]; if (!e) return null; if (e.scrollIntoView) e.scrollIntoView({ block: 'center', inline: 'nearest' }); const r = e.getBoundingClientRect(); return { cx: r.left + r.width / 2, cy: r.top + r.height / 2, w: r.width, h: r.height, l: r.left, t: r.top, r: r.right, b: r.bottom }; })()`);
const mouse = (type, x, y) => g.send('Input.dispatchMouseEvent', { type, x, y, button: type === 'mouseMoved' ? 'none' : 'left', buttons: type === 'mousePressed' ? 1 : 0, clickCount: 1, pointerType: 'mouse' });
const hover = async (x, y) => { await mouse('mouseMoved', x, y); await sleep(450); };
const click = async (x, y) => { await mouse('mouseMoved', x, y); await mouse('mousePressed', x, y); await mouse('mouseReleased', x, y); await sleep(120); };
const tap = async (x, y) => {
  await g.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ x, y }] });
  await g.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] });
  await sleep(200);
};
let touch = false;
// one press on a thing that lies still and is not covered, proved to have arrived (press.mjs); a press that is lost fails the check, it is never given again
const pressEl = makePress(g, { touch: () => touch });
const pressSel = async (sel, nth = 0) => {
  if (/^(#dx|\.dx|\[data-probe)/.test(sel) && !(await ev("EP.App.phone.active() || document.getElementById('apiPanel').open"))) await ev(tool('docs'));   // a thing of the Docs: their tab first
  try { await pressEl(`document.querySelectorAll(${JSON.stringify(sel)})[${nth}]`, sel + (nth ? ' (' + nth + ')' : '')); }
  catch (e) { throw new Error(e.message + ' (' + (await ev(`document.querySelectorAll(${JSON.stringify(sel)}).length + ' found, first nat ' + (document.querySelector('.dx-nat') || {}).id + ', acts ' + document.querySelectorAll('.dx-act').length + ', tab ' + (document.querySelector('.dx-tab[aria-selected=true]') || {}).id`)) + ')'); }
};
const clickTimed = (sel) => ev(`(async function () { const b = document.querySelector(${JSON.stringify(sel)}); b.scrollIntoView({ block: 'center' }); await new Promise(function (r) { setTimeout(r, 150); }); const t = performance.now(); b.click(); while (document.querySelector('.dx-toast').hidden && performance.now() - t < 8000) await new Promise(function (r) { setTimeout(r, 0); }); return performance.now() - t; })()`);
const key = async (name, code, vk, mods = 0) => {
  const base = { key: name, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk, modifiers: mods };
  await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'rawKeyDown' }, base)); await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'keyUp' }, base)); await sleep(120);
};
const typeText = async (t) => { await g.send('Input.insertText', { text: t }); await sleep(120); };
const shot = async (name) => { try { await g.shot(path.join(SHOTS, name + '.png')); } catch (e) { /* a picture is information only */ } };
const section = async (name, fn) => { if (process.env.ONLY && !new RegExp(process.env.ONLY).test(name)) return; try { await fn(); } catch (e) { check(false, name + ': the section threw: ' + String(e && e.message).replace(/\s+/g, ' ').slice(0, 700)); } };

async function setViewport(w, h, mobile) {
  touch = !!mobile;
  await g.send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 2, mobile: !!mobile });
  await g.send('Emulation.setTouchEmulationEnabled', { enabled: !!mobile, maxTouchPoints: 5 });
  await g.send('Emulation.setEmulatedMedia', { features: [{ name: 'pointer', value: mobile ? 'coarse' : 'fine' }, { name: 'hover', value: mobile ? 'none' : 'hover' }, { name: 'prefers-reduced-motion', value: 'reduce' }, ...(process.env.SCHEME ? [{ name: 'prefers-color-scheme', value: process.env.SCHEME }] : [])] });
  await wait('innerWidth === ' + w + ' && innerHeight === ' + h, 5000);
}
async function boot(w, h, mobile, setup) {
  await g.send('Page.resetNavigationHistory');
  await setViewport(w, h, mobile);
  await g.nav(BASE + '?first=1');
  await ev("localStorage.clear(); localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({ cart: 'hello', screen: 'soft', floor: 0 }))" + (setup ? ';' + setup : ''));
  const bootCart = (/cart: '(\w+)'/.exec(setup || '') || [0, 'hello'])[1];   // the page boots the launcher unless ?cart= names a cart
  await g.nav(URL0.indexOf('#') < 0 ? URL0 + '?run=' + w + 'x' + h + '&cart=' + bootCart : URL0.replace('#', '?cart=' + bootCart + '#'));
  const ok = await wait('window.EP && EP.App && EP.App.state.loaded', 90000);
  await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
  return ok;
}
const openDocs = async (phoneMode) => {
  if (phoneMode) await ev("EP.App.phone.open('docs')"); else await ev(tool('docs'));
  const ok = await wait("document.querySelector('#docsRoot .dx-main')", 20000);
  await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
  return ok;
};
const openPage = async (title) => {
  const ok = await ev(`(function () { const b = Array.prototype.filter.call(document.querySelectorAll('.dx-prow'), function (x) { return x.querySelector('.dx-rtxt').textContent === ${JSON.stringify(title)}; })[0]; if (!b) return false; b.click(); return true; })()`);
  if (ok) await wait(`document.querySelector('.dx-doc h2') && document.querySelector('.dx-doc h2').textContent === ${JSON.stringify(title)}`, 8000);
  return ok;
};
const SHEET_RULES = "(function (re) { let n = 0; Array.prototype.forEach.call(document.styleSheets, function (ss) { try { Array.prototype.forEach.call(ss.cssRules, function (r) { if (re.test(r.cssText)) n++; }); } catch (e) { /* a sheet from another origin */ } }); return n; })";
const BELOW_RAIL = "(function () { const t = document.querySelector('.dx-hit'), r = document.querySelector('.dx-rail').getBoundingClientRect(); return !!t && t.getBoundingClientRect().top >= r.bottom - 1; })()";
const tabBtn = (name) => `#dxTab-${name}`;
const nPages = () => ev('EP.DOCS.pages.length');   // the guide's pages and the key table grow with the product: the expectations come from their sources
const nKeyRows = () => ev("Array.prototype.filter.call(document.querySelectorAll('#docsKeysTable tr'), function (tr) { return tr.children.length >= 2; }).length");
const nKeyGroups = () => ev("1 + Array.prototype.filter.call(document.querySelectorAll('#docsKeysTable tr'), function (tr) { return tr.children.length === 1; }).length");
const HOME_PARTS = fs.readdirSync(path.join(root, 'console', 'carts', 'homefire')).filter((n) => /\.ember$/.test(n)).length;
// (the insert message can lie over the tab for a few seconds: the press waits until it is gone)
const showTab = async (name) => { if (!(await ev("document.getElementById('apiPanel').open"))) { await ev(tool('docs')); await wait("document.getElementById('apiPanel').open", 5000); } await pressSel(tabBtn(name)); await wait(`document.querySelector(${JSON.stringify(tabBtn(name))}).getAttribute('aria-selected') === 'true'`, 10000); };
const attr = (sel, a) => ev(`(function () { const e = document.querySelector(${JSON.stringify(sel)}); return e ? e.getAttribute(${JSON.stringify(a)}) : null; })()`);
const count = (sel) => ev(`document.querySelectorAll(${JSON.stringify(sel)}).length`);
const text = (sel) => ev(`(function () { const e = document.querySelector(${JSON.stringify(sel)}); return e ? e.textContent : null; })()`);
const editorText = () => ev('EP.App.editor().getValue()');
const stackNow = () => evj('EP.App.phone.stack()');
const noPageScroll = async (label) => {
  const r = await evj(`(function () { const s = document.scrollingElement; return { sh: s.scrollHeight, ih: innerHeight, st: s.scrollTop, sw: s.scrollWidth, iw: innerWidth }; })()`);
  check(r.sh === r.ih && r.st === 0 && r.sw === r.iw, label + ': no page scroll (height ' + r.sh + ' of ' + r.ih + ', top ' + r.st + ', width ' + r.sw + ' of ' + r.iw + ')');
};

async function desktop(label) {
  const T = (s) => label + ' desktop: ' + s;
  check(await boot(1280, 900, false), T('the page loads'));
  const before = errs().length;
  await section(T('open'), async () => {
    check((await count('#docsRoot .dx')) === 0, T('nothing is built before the panel opens'));
    check((await count('link[href*="ide_docs.css"]')) === 0 && (await ev(SHEET_RULES + '(/\\.dx[-\\s.\\[:{]/)')) === 0, T('the Docs styles are not part of the first load'));
    check(await openDocs(false), T('opening the panel builds the Docs'));
    check((await count('link[href*="ide_docs.css"]')) === 1 && (await ev(SHEET_RULES + '(/\\.dx[-\\s.\\[:{]/)')) > 100, T('opening the panel loads the Docs styles'));
    check((await count('.dx-tab')) === 4 && (await ev("Array.prototype.map.call(document.querySelectorAll('.dx-tab'), function (b) { return b.textContent; }).join()")) === 'Start,Reference,Guide,Keys', T('four tabs: Start, Reference, Guide, Keys'));
    check((await attr('.dx-tab[aria-selected=true]', 'data-tab')) === 'start' && (await attr('.dx-tabs', 'role')) === 'tablist', T('Start is the first tab, in a tablist'));
    const h = await evj(`(function () { const r = document.querySelector('.dx').getBoundingClientRect(), v = document.querySelector('.dx-view'), rail = document.querySelector('.dx-rail'); return { h: r.height, vo: getComputedStyle(v).overflowY, vs: v.scrollHeight > v.clientHeight, ro: getComputedStyle(rail).overflowY, vh: innerHeight }; })()`);
    check(h.h <= 760 && h.h <= h.vh * 0.8 + 1 && h.vo === 'auto' && h.vs && h.ro === 'auto', T('a bounded window (' + Math.round(h.h) + ' px) with its own scroll for the page and the rail'));
    check((await count('#docsRoot a[href], #docsRoot [href]')) === 0, T('no element in the Docs has a link target'));
    check(await ev("!document.querySelector('.dx').classList.contains('dx-narrow') && getComputedStyle(document.querySelector('.dx-main')).display === 'grid'"), T('at 1280 px the rail sits beside the page'));
    await ev("document.querySelector('.dx').scrollIntoView({ block: 'start' })");
    await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
    await shot('desktop_start');
  });
  if (!(await count('#docsRoot .dx'))) await openDocs(false);   // ONLY skipped the open section
  await section(T('tabs'), async () => {
    await showTab('ref');
    const groups = await evj("Array.prototype.map.call(document.querySelectorAll('.dx-rail .dx-rrow'), function (b) { return b.textContent; })");
    const gsum = groups.filter((x) => /\d+$/.test(x)).reduce((a, x) => a + +/(\d+)$/.exec(x)[1], 0);
    check(groups.slice(0, 6).map((x) => x.replace(/\d+$/, '')).join() === 'Screen,Sprites,Depth,Text,Input,Sound' && groups.filter((x) => /\d+$/.test(x)).every((x) => +/(\d+)$/.exec(x)[1] > 0), T('the groups, in order, each with its count: ' + groups.join(' ')));
    check((await count('.dx-nat')) === gsum && gsum > 100, T('every native of the groups is listed (' + await count('.dx-nat') + ' of ' + gsum + ')'));
    check((await count('.dx-group .tk-nat')) >= 80 && (await count('.dx-sig .tk-type')) > 100, T('signatures are coloured'));
    check((await count('#dx-buttons .dx-pb')) === 14 && (await count('#dx-palette .dx-sw')) === 16, T('Buttons shows 14 buttons and Palette 16 colours'));
    check((await count('#dx-palette .dx-sw small')) === 16, T('each palette colour shows its hex'));
    const before2 = await ev("document.querySelector('.dx-view').scrollTop");
    await pressSel('.dx-rail .dx-rrow:nth-child(4)');
    await shot('desktop_ref');
    check((await ev("document.querySelector('.dx-view').scrollTop")) > before2 && (await attr('.dx-rail .dx-rrow.on', 'aria-current')) === 'true' && /Depth/.test(await text('.dx-rail .dx-rrow.on')), T('a group in the rail scrolls the list to it and marks it'));
    await showTab('guide');
    check((await count('.dx-prow')) === await nPages(), T('the guide rail lists every page (' + await count('.dx-prow') + ' of ' + await nPages() + ')'));
    const titles = await evj("Array.prototype.map.call(document.querySelectorAll('.dx-prow .dx-rtxt'), function (b) { return b.textContent; })");
    check(titles.indexOf('Expressions and Operators') >= 0 && titles.indexOf('Fibonacci') >= 0 && !titles.some((t) => /\.md|\d\d-/.test(t)), T('pages carry their titles, not file names'));
    await showTab('keys');
    check((await count('.dx-krow')) === await nKeyRows() && (await count('.dx-kk kbd')) > 60, T('Keys: one row per action with keycaps (' + await count('.dx-krow') + ' rows, ' + await count('.dx-kk kbd') + ' keys)'));
    check((await count('.dx-view h3')) === await nKeyGroups() && (await text('.dx-view .dx-group:nth-of-type(1) h3')) === 'Editor' && (await evj("Array.prototype.map.call(document.querySelectorAll('.dx-view h3'), function (h) { return h.textContent; })")).indexOf('Sprite editor') >= 0, T('Keys has the Editor and Sprite editor groups'));
    await showTab('start');
    check((await count('.dx-startsec')) === 2 && /shape of a cart/i.test(await text('.dx-startsec')), T('Start holds the shape of a cart and the first cart'));
  });
  await section(T('guide'), async () => {
    await showTab('guide');
    const rows = await evj("Array.prototype.map.call(document.querySelectorAll('.dx-rgroup .dx-rrow'), function (b) { return b.textContent; })");
    const typesIdx = rows.findIndex((r) => r === 'Types');
    await openPage('Types');
    check((await text('.dx-doc h2')) === 'Types' && typesIdx > 0, T('opening Types shows its page'));
    check((await text('.dx-crumbs')).replace(/\s+/g, '') === 'Guide/Language/Types', T('breadcrumbs: Guide / Language / Types'));
    check((await count('.dx-outline .dx-orow')) >= 5 && (await attr('.dx-prow[aria-current=page]', 'aria-current')) === 'page', T('the open page lists its sections in the rail and is marked'));
    check((await count('.dx-pn-prev')) === 1 && (await count('.dx-pn-next')) === 1 && /Next: Declarations/.test(await text('.dx-pn-next')), T('previous and next pages follow the guide order'));
    await pressSel('.dx-pn-next'); await wait("document.querySelector('.dx-doc h2') && document.querySelector('.dx-doc h2').textContent === 'Declarations'", 5000);
    check((await text('.dx-doc h2')) === 'Declarations', T('Next opens the next page'));
    check((await ev("document.querySelector('.dx-view').scrollTop")) < 5, T('a page opens at its top'));
    // the outline follows the scroll
    await ev("(function () { const v = document.querySelector('.dx-view'), hs = document.querySelectorAll('.dx-doc h3'); v.scrollTop += hs[hs.length - 1].getBoundingClientRect().top - v.getBoundingClientRect().top - 40; })()");
    const lastH = await ev("(function () { const hs = document.querySelectorAll('.dx-doc h3'); return hs[hs.length - 1].textContent.replace(/^\\d+\\.\\s*/, ''); })()");
    await wait(`document.querySelector('.dx-orow.on') && document.querySelector('.dx-orow.on').textContent === ${JSON.stringify(lastH)}`, 5000);
    const last = await text('.dx-orow.on');
    check(last === lastH, T('the outline follows the scroll (' + last + ')'));
    // a folded section opens on a click
    check(await ev("document.querySelector('.dx-rgroup:last-child').classList.contains('dx-folded')"), T('the section outside the console starts folded'));
    await pressSel('.dx-rgroup:last-child .dx-rhead-btn'); await wait("!document.querySelector('.dx-rgroup:last-child').classList.contains('dx-folded')", 5000);
    check(!(await ev("document.querySelector('.dx-rgroup:last-child').classList.contains('dx-folded')")) && (await ev("document.querySelectorAll('.dx-rgroup:last-child .dx-prow')[0].getBoundingClientRect().height")) > 10, T('clicking its head shows its pages'));
    check((await count('.dx-rgroup:last-child .dx-tag')) === 9 || (await count('.dx-rgroup:last-child .dx-tag')) >= 5, T('pages that are not for carts carry a tag'));
    // links between pages stay inside the Docs
    await openPage('Ember Pocket');
    check((await count('.dx-doc h2')) > 0 && (await count('.dx-doc p')) > 3, T('the home page renders'));
    check((await count('.dx-doc .doc-call')) >= 3, T('callouts are labelled (' + await count('.dx-doc .doc-call') + ' on the home page)'));
    check(await ev("location.hash === '' && location.href.indexOf('#') < 0 || location.hash === '#js'"), T('nothing changed the address'));
    await shot('desktop_guide');
  });
  await section(T('search'), async () => {
    await showTab('ref');
    await ev("document.getElementById('dxSearch').blur()");
    await ev("document.querySelector('.dx-view').focus()");
    await key('/', 'Slash', 191);
    check(await ev("document.activeElement && document.activeElement.id === 'dxSearch'"), T('/ focuses the search field'));
    await typeText('light');
    await wait("document.querySelectorAll('.dx-results:not([hidden]) .dx-res').length > 4", 5000);
    check((await count('.dx-results:not([hidden]) .dx-res')) > 4 && (await count('.dx-reshead')) >= 3, T('results come in groups (' + await count('.dx-res') + ' rows, ' + await count('.dx-reshead') + ' groups)'));
    check((await text('.dx-res.sel')).indexOf('light(level') === 0 || /^light/.test(await text('.dx-res.sel')), T('the best native is selected first (' + (await text('.dx-res.sel')).slice(0, 20) + ')'));
    await shot('desktop_search');
    await key('ArrowDown', 'ArrowDown', 40);
    check(/backlight/.test(await text('.dx-res.sel')), T('Down moves the selection'));
    await key('ArrowUp', 'ArrowUp', 38);
    await key('Enter', 'Enter', 13); await wait("document.querySelector('.dx-results').hidden && document.getElementById('dx-n-light') && document.getElementById('dx-n-light').classList.contains('dx-hit')", 5000);
    check((await ev("document.querySelector('.dx-results').hidden")) && (await attr('.dx-tab[aria-selected=true]', 'data-tab')) === 'ref', T('Enter opens the native in Reference and closes the results'));
    check(await ev("(function () { const a = document.getElementById('dx-n-light'); return !!a && a.classList.contains('dx-hit') && Math.abs(a.getBoundingClientRect().top - document.querySelector('.dx-view').getBoundingClientRect().top) < 120; })()"), T('the native is scrolled into view and highlighted'));
    await pressSel('#dxSearch'); await ev("document.getElementById('dxSearch').select()"); await typeText('hot swap'); await wait("/Guide text/.test((document.querySelector('.dx-results') || {}).textContent || '')", 5000);
    check((await count('.dx-reshead')) >= 1 && /Guide text/.test(await text('.dx-results')), T('guide text is searched'));
    await key('Escape', 'Escape', 27);
    check(await ev("document.querySelector('.dx-results').hidden"), T('Esc closes the results'));
    await ev("document.getElementById('dxSearch').select()"); await typeText('if'); await wait("document.querySelector('.dx-res.sel') && document.querySelector('.dx-res.sel').textContent.indexOf('if') === 0", 5000);
    check(/^Keywords/.test(await text('.dx-reshead')) && (await text('.dx-res.sel')).indexOf('if') === 0, T('an exact keyword is the first result'));
    check((await ev("Array.prototype.every.call(document.querySelectorAll('.dx-results .dx-rest-text'), function (e) { return /(^|[^a-z0-9_])if([^a-z0-9_]|$)/i.test(e.textContent); })")), T('a short query matches whole words in the guide text'));
    await ev("document.getElementById('dxSearch').select()"); await typeText('@on_reload'); await wait("document.querySelector('.dx-res.sel') && document.querySelector('.dx-res.sel').textContent.indexOf('@on_reload') === 0", 5000);
    check(/^Keywords/.test(await text('.dx-reshead')) && (await text('.dx-res.sel')).indexOf('@on_reload') === 0, T('an annotation is a keyword result'));
    await ev("document.getElementById('dxSearch').select()"); await typeText('while'); await wait("document.querySelector('.dx-res.sel') && /^while/.test(document.querySelector('.dx-res.sel').textContent)", 5000);
    await key('Enter', 'Enter', 13); await wait("document.querySelector('.dx-tab[aria-selected=true]').getAttribute('data-tab') === 'guide' && document.activeElement && document.activeElement.classList.contains('dx-hit')", 5000);
    check((await attr('.dx-tab[aria-selected=true]', 'data-tab')) === 'guide' && (await ev("(function () { const a = document.activeElement; return !!a && a.classList.contains('dx-hit'); })()")), T('choosing a result puts focus on its target'));
    await showTab('ref');
    await ev("document.getElementById('dxSearch').select()"); await typeText('ctrl+z'); await wait("/Keys \\(/.test((document.querySelector('.dx-results') || {}).textContent || '')", 5000);
    check(/Keys \(/.test(await text('.dx-results')), T('a key chord is found'));
    await ev("document.getElementById('dxSearch').select()"); await typeText('hot swap'); await wait("/Guide text/.test((document.querySelector('.dx-results') || {}).textContent || '')", 5000);
    check(!/^Natives/.test(await text('.dx-reshead')), T('a native matched only by its description does not come before the guide'));
    await ev("document.getElementById('dxSearch').select()"); await typeText('game keys'); await wait("/Keys \\(/.test((document.querySelector('.dx-results') || {}).textContent || '')", 5000);
    check(/Keys \(/.test(await text('.dx-results')), T('the note about the game keys is searched'));
    await ev("document.getElementById('dxSearch').select()"); await typeText('zzzzqq'); await wait("/Nothing found/.test((document.querySelector('.dx-results') || {}).textContent || '')", 5000);
    check(/Nothing found/.test(await text('.dx-results')), T('a query with no match says so'));
    await ev("document.getElementById('dxSearch').select()"); await typeText('undo'); await wait("/Keys \\(/.test((document.querySelector('.dx-results') || {}).textContent || '')", 5000);
    check(/Keys \(/.test(await text('.dx-results')), T('keys are searched'));
    await pressSel('.dx-res'); await wait("document.querySelector('.dx-tab[aria-selected=true]').getAttribute('data-tab') !== 'ref' && document.querySelector('.dx-results').hidden", 5000);
    check((await attr('.dx-tab[aria-selected=true]', 'data-tab')) !== 'ref' && (await ev("document.querySelector('.dx-results').hidden")), T('a click on a result opens it'));
    await ev("document.getElementById('dxSearch').value = ''");
  });
  await section(T('cards'), async () => {
    await showTab('ref');
    await pressSel('.dx-rail .dx-rrow:nth-child(3)'); await sleep(300);
    // a term from the middle of the list: it can be centred in the view, so the 70 px scroll below keeps it in view (the first one sits at the top of its group)
    const t = await centre('.dx-example .nat.dx-term', (await count('.dx-example .nat.dx-term')) >> 1);
    check(!!t, T('the example holds terms'));
    await hover(t.cx, t.cy);
    check(await ev("!document.querySelector('.dx-card').hidden"), T('hovering a term opens its card (at ' + Math.round(t.cx) + ',' + Math.round(t.cy) + ' is ' + await ev('(function () { const e = document.elementFromPoint(' + t.cx + ', ' + t.cy + '); return e && (e.className + " " + e.tagName) + " hover " + matchMedia("(hover: hover)").matches; })()') + ')'));
    await ev("document.querySelector('.dx-view').scrollTop += 70"); await sleep(200);
    check(await ev("(function () { const c = document.querySelector('.dx-card'), t = document.querySelector('.dx-term.open'); if (c.hidden) return true; const a = c.getBoundingClientRect(), b = t.getBoundingClientRect(); return Math.abs(a.top - (b.bottom + 6)) < 12 || Math.abs(a.bottom - (b.top - 6)) < 12; })()"), T('a card follows its term while the view scrolls, or closes when the term is gone'));
    await ev("document.querySelector('.dx-view').scrollTop -= 70"); await sleep(200);
    const card = await evj("(function () { const c = document.querySelector('.dx-card'); return { t: c.textContent, n: c.querySelectorAll('button').length }; })()");
    check(/native/i.test(card.t) && card.n >= 2, T('a native card has its group and buttons (' + card.t.slice(0, 60) + ')'));
    await shot('desktop_card');
    // the scroll above moved the page under the pointer and a timer may have opened another card: rest on the term again, wait for its card, then go to the card
    await hover(t.cx, t.cy); await wait("!document.querySelector('.dx-card').hidden", 3000); await sleep(300);
    const cc = await evj("(function () { const r = document.querySelector('.dx-card').getBoundingClientRect(); return { cx: r.left + r.width / 2, cy: r.top + r.height / 2 }; })()");
    await hover(cc.cx, cc.cy);
    check(await ev("!document.querySelector('.dx-card').hidden"), T('the card stays while the pointer is on it (card centre ' + Math.round(cc.cx) + ',' + Math.round(cc.cy) + ' is ' + await ev('(function () { const e = document.elementFromPoint(' + cc.cx + ', ' + cc.cy + '); return e && (e.className + " " + e.tagName) + "; card hidden " + document.querySelector(".dx-card").hidden + " rect " + JSON.stringify(document.querySelector(".dx-card").getBoundingClientRect()); })()') + ')'));
    await hover(5, 5); await wait("document.querySelector('.dx-card').hidden", 3000);
    check(await ev("document.querySelector('.dx-card').hidden"), T('moving away closes it'));
    const t2 = await centre('.dx-example .nat.dx-term');
    await hover(t2.cx, t2.cy);
    await key('Escape', 'Escape', 27);
    check(await ev("document.querySelector('.dx-card').hidden"), T('Esc closes the card'));
    const t3 = await centre('.dx-example .nat.dx-term');
    await click(t3.cx, t3.cy);
    check(await ev("!document.querySelector('.dx-card').hidden"), T('a click opens the card'));
    await click(5, 5);
    check(await ev("document.querySelector('.dx-card').hidden"), T('a click outside closes the card'));
    // a keyword in a fenced block, and an annotation
    await showTab('start'); await sleep(300);
    const kw = await centre('.doc-code .kw.dx-term, .doc-code .decl.dx-term');
    check(!!kw, T('keywords in code are terms'));
    await hover(kw.cx, kw.cy);
    check(/keyword/i.test(await text('.dx-card')) && (await count('.dx-card .dx-card-doc')) === 1, T('a keyword card shows its guide paragraph'));
    await hover(5, 5); await sleep(450);
    const an = await centre('.doc-code .ann.dx-term');
    await hover(an.cx, an.cy);
    check(/annotation/i.test(await text('.dx-card')), T('an annotation has a card'));
    await pressSel('.dx-card .dx-act'); await wait("document.querySelector('.dx-tab[aria-selected=true]').getAttribute('data-tab') === 'guide'", 3000);
    check((await attr('.dx-tab[aria-selected=true]', 'data-tab')) === 'guide', T('the card button opens the guide'));
    check((await count('.doc-code .dx-term')) > 10, T('terms in code blocks are marked (' + await count('.doc-code .dx-term') + ')'));
  });
  await section(T('colour'), async () => {
    check(await ev("['.dx-sig', '.doc-code pre', '.dx-ic'].every(function (q) { const e = document.querySelector(q); return !e || getComputedStyle(e).fontVariantLigatures === 'none'; })"), T('code in the docs shows <= and -> as typed, like the editor'));
    await showTab('guide');
    await openPage('Ember Pocket');
    const cols = await evj(`(function () { const body = getComputedStyle(document.querySelector('.dx-doc p')).color, out = {}; ['tk-nat', 'tk-kw', 'tk-type', 'tk-ann'].forEach(function (c) { const e = document.querySelector('.dx-doc .dx-ic .' + c); out[c] = e ? getComputedStyle(e).color : null; }); out.body = body; return out; })()`);
    check(cols['tk-nat'] && cols['tk-kw'] && cols['tk-type'] && cols['tk-ann'] && new Set([cols['tk-kw'], cols['tk-type'], cols['tk-ann']]).size === 3, T('inline code is coloured by kind: ' + JSON.stringify(cols)));
    check((await count('.doc-code .sw')) > 20, T('sprite art in code blocks shows palette swatches (' + await count('.doc-code .sw') + ')'));
    check(await ev(`(function () { const s = document.querySelector('.doc-code .sw-13'); return !!s && getComputedStyle(s).backgroundColor === 'rgb(255, 227, 139)'; })()`), T('a swatch has its palette colour'));
    await openPage('Ember Pocket');
    await ev("(function () { const h = Array.prototype.filter.call(document.querySelectorAll('.dx-doc h3'), function (x) { return /The screen and the palette/.test(x.textContent); })[0]; h.scrollIntoView(); })()"); await sleep(300);
    check((await count('.dx-doc .dx-chip')) >= 10, T('hex colours in the guide show a chip (' + await count('.dx-doc .dx-chip') + ')'));
    const plain = await ev(`(function () { const cs = Array.prototype.filter.call(document.querySelectorAll('.dx-doc code'), function (c) { return /^sprite \\d+: row/.test(c.textContent); }); return cs.length ? cs[0].querySelectorAll('span').length : -1; })()`);
    check(plain === 0, T('a log message in code stays plain text (' + plain + ' spans; -1 means the message is missing)'));
    check(await ev("(function () { const ics = document.querySelectorAll('.dx-doc .dx-ic'); return ics.length > 0 && Array.prototype.every.call(ics, function (c) { return Array.prototype.every.call(c.childNodes, function (n) { return n.nodeType === 3 || /^(SPAN|I)$/.test(n.tagName); }); }); })()"), T('inline code is built from spans and text, not markup'));
    await openPage('Statements');
    check(await ev("(function () { const c = function (k) { const e = document.querySelector('.dx-doc .doc-call-' + k); return e ? getComputedStyle(e).getPropertyValue('--cc').trim() : ''; }; const a = c('note'), b = c('warn'); return !!a && !!b && a !== b; })()"), T('a note and a warning callout have different colours'));
    await openPage('Types');
    check(await ev("(function () { const cs = Array.prototype.filter.call(document.querySelectorAll('.dx-doc td .dx-ic'), function (c) { return /^(bool|void)$/.test(c.textContent); }); return cs.length >= 2 && cs.every(function (c) { return c.getBoundingClientRect().height < 24; }); })()"), T('type names in a table cell stay on one line'));
    await openPage('Ember Pocket');
    check(await ev(`(function () { const h = document.querySelector('.dx-doc h4'); const cs = h && getComputedStyle(h); return !!h && (cs.textTransform === 'none' && (cs.letterSpacing === 'normal' || parseFloat(cs.letterSpacing) === 0)); })()`), T('guide headings are not styled as sheet labels'));
  });
  await section(T('actions'), async () => {
    const cart = '@entry fn entry() -> i64 { return 1; }\n@on_tick fn tick() {\n    cls(0);\n}\n';
    const caretAt = (word, extra) => ev("(function () { const ta = EP.App.editor().textarea; ta.focus(); const i = ta.value.indexOf(" + JSON.stringify(word) + ") + " + extra + "; ta.setSelectionRange(i, i); })()");
    const caretEnd = () => ev("(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.setSelectionRange(ta.value.length, ta.value.length); })()");
    const undo = async () => { const prev = await editorText(); await ev("document.getElementById('btnUndo').click()"); await wait('EP.App.editor().getValue() !== ' + JSON.stringify(prev), 5000); };
    const toast = () => text('.dx-toast:not([hidden])');
    await ev("EP.App.editor().replaceAll(" + JSON.stringify(cart) + ", { notify: true, kind: 'cmd' })");
    await caretAt('cls(0);', 7);
    await showTab('ref');
    const t0 = await editorText();
    const withRect = t0.replace('    cls(0);\n', '    cls(0);\n    rect(x, y, w, h);\n');
    await pressSel('#dx-n-rect .dx-act');
    const said = await text('#statusText');
    check((await editorText()) === withRect, T('Insert on a native puts its call on a line of its own, indented, with its semicolon'));
    check(/inserted at line 4/.test(said), T('the status line says where: ' + said.slice(0, 50)));
    check(/Inserted at line 4/.test((await toast()) || ''), T('the docs say it too, where the reader is looking'));
    await shot('desktop_insert_message');
    check(await ev("(function () { const ta = EP.App.editor().textarea; return ta.value.slice(ta.selectionStart, ta.selectionEnd); })()") === 'x', T('the first parameter is selected, ready to type over'));
    await pressSel('.dx-toast .dx-act'); await wait("document.querySelector('.dx-toast').hidden", 5000);
    check((await editorText()) === t0, T('Undo in the message takes the insert back'));
    check(await ev("document.querySelector('.dx-toast').hidden"), T('the message goes with it'));
    await ev("(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.setSelectionRange(ta.value.indexOf('cls'), ta.value.indexOf('cls') + 7); })()");
    await pressSel('#dx-n-rect .dx-act'); await wait(`EP.App.editor().getValue() === ${JSON.stringify(withRect)}`, 5000);
    check((await editorText()) === withRect, T('Insert goes after a selection and does not replace it'));
    await undo();
    await caretAt('cls(0);', 2);
    await pressSel('#dx-n-rect .dx-act'); await wait(`EP.App.editor().getValue() === ${JSON.stringify(withRect)}`, 5000);
    check((await editorText()) === withRect, T('the caret in the middle of a word does not split it'));
    await undo();
    await caretEnd();
    await pressSel('#dx-n-rect .dx-act'); await wait(`EP.App.editor().getValue() === ${JSON.stringify(withRect)}`, 5000);
    check((await editorText()) === withRect, T('outside every function a native joins the end of the @on_tick body'));
    await undo();
    await ev("EP.App.editor().replaceAll('fn helper() {\\n}\\n', { notify: true, kind: 'cmd' })");
    await wait("EP.App.editor().getValue() === 'fn helper() {\\n}\\n'", 5000);
    await caretEnd();
    await pressSel('#dx-n-rect .dx-act'); await wait("!document.querySelector('.dx-toast').hidden", 5000);
    check((await editorText()) === 'fn helper() {\n}\n' && /put the caret inside a function/.test((await toast()) || ''), T('with nowhere to put it, the docs say why and nothing changes'));
    check((await count('.dx-toast .dx-act')) >= 2 && /Go to code/.test(await text('.dx-toast')), T('the refusal offers Go to code'));
    await shot('desktop_insert_refused');
    await ev("EP.App.editor().replaceAll(" + JSON.stringify(cart) + ", { notify: true, kind: 'cmd' })");
    await wait(`EP.App.editor().getValue() === ${JSON.stringify(cart)}`, 5000);
    await caretAt('cls(0);', 7);
    await pressSel('#dx-palette .dx-sw', 12); await wait(`EP.App.editor().getValue() === ${JSON.stringify(t0.replace('cls(0);', 'cls(0);c'))}`, 5000);
    check((await editorText()) === t0.replace('cls(0);', 'cls(0);c'), T('a palette colour inserts its hex digit'));
    check(await ev("(function () { const a = document.querySelector('.dx-sw.pal-0'), b = document.querySelector('.dx-sw.pal-7'); const c = (e) => getComputedStyle(e).color; return c(a) !== c(b) && c(a).indexOf('255') >= 0 && c(b).indexOf('255') < 0; })()"), T('palette labels are readable on dark and on light colours'));
    await undo();
    await showTab('start');
    check((await count('.dx-doc .doc-code .dx-act')) >= 1, T('an example on the Start page has an Insert button'));
    check(await ev("Array.prototype.every.call(document.querySelectorAll('.dx-doc .doc-code'), function (b) { return !/@on_tick|@entry/.test(b.textContent) || !b.querySelector('.dx-act'); })"), T('a whole cart has Copy but no Insert'));
    await caretAt('cls(0);', 7);
    await pressSel('.dx-doc .doc-code .dx-act'); await wait("!document.querySelector('.dx-toast').hidden && /outside every function/.test(document.querySelector('.dx-toast').textContent)", 5000);
    check((await editorText()) === t0 && /outside every function/.test((await toast()) || ''), T('a declaration is not inserted inside a function'));
    await ev("document.querySelector('.dx-toast .dx-toast-x') && document.querySelector('.dx-toast .dx-toast-x').click()");
    await caretEnd();
    await pressSel('.dx-doc .doc-code .dx-act'); await wait(`EP.App.editor().getValue().length > ${t0.length + 20}`, 5000);
    const t2 = await editorText();
    check(t2.length > t0.length + 20 && /Inserted at line/.test((await toast()) || ''), T('Insert on an example puts it in the editor'));
    await undo();
    check((await editorText()) === t0, T('Undo takes the example back'));
    await ev("EP.App.editor().replaceAll(" + JSON.stringify(cart) + ", { notify: true, kind: 'cmd' })");
    await wait(`EP.App.editor().getValue() === ${JSON.stringify(cart)}`, 5000);
    await caretAt('cls(0);', 7);
    await ev("window.scrollTo(0, document.body.scrollHeight)");
    await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
    await showTab('ref');
    await pressSel('#dx-n-rect .dx-act'); await wait(`EP.App.editor().getValue() !== ${JSON.stringify(cart)}`, 5000);
    check(await ev("(function () { const r = EP.App.editor().textarea.getBoundingClientRect(); return r.bottom > 40 && r.top < innerHeight - 40 || (document.activeElement && !!document.activeElement.closest('.dx')); })()"), T('with the editor out of sight, the keys stay in the docs'));
    await undo();
    await ev("window.scrollTo(0, 0)");
    await showTab('guide');
    await openPage('Types');
    check((await ev("(function () { const bad = []; Array.prototype.forEach.call(document.querySelectorAll('.dx-doc .doc-code'), function (b) { if (b.querySelector('.dx-act') && /\\.\\.\\.\\s*[;)]|rettype/.test(b.textContent)) bad.push(b.textContent.slice(0, 30)); }); return bad.length; })()")) === 0, T('a grammar schematic offers Copy but no Insert'));
    await openPage('Declarations');
    check((await ev("(function () { return Array.prototype.every.call(document.querySelectorAll('.dx-doc .doc-code'), function (b) { return !/fn name\\(param/.test(b.textContent) || !b.querySelector('.dx-act'); }); })()")), T('the fn schematic offers no Insert'));
    await showTab('guide');
    await openPage('I/O and Debug');
    check((await count('.dx-doc .doc-code')) > 0 && (await count('.dx-doc .doc-code .dx-act')) === 0, T('a page that is not for carts offers Copy but no Insert'));
    check((await count('.dx-doc .doc-code .doc-copy')) > 0, T('Copy stays on every example'));
    await openPage('Fibonacci');
    check((await count('.dx-doc .doc-code .dx-act')) === 0, T('a page that runs only after swaps offers no Insert'));
  });
  await section(T('insert check'), async () => {
    const caretEnd = () => ev("(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.setSelectionRange(ta.value.length, ta.value.length); })()");
    const caretAt = (word, extra) => ev("(function () { const ta = EP.App.editor().textarea; ta.focus(); const i = ta.value.indexOf(" + JSON.stringify(word) + ") + " + extra + "; ta.setSelectionRange(i, i); })()");
    const toast = () => text('.dx-toast:not([hidden])');
    const setCart = async (src) => {
      const prevText = await editorText();
      const prevLog = await ev("document.querySelectorAll('#logList li').length");
      await ev("EP.App.editor().replaceAll(" + JSON.stringify(src) + ", { notify: true, kind: 'cmd' })");
      await wait("EP.App.editor().getValue() === " + JSON.stringify(src), 5000);
      if (src !== prevText) await wait("document.querySelectorAll('#logList li').length > " + prevLog, 10000);
    };
    const insertWait = async (sel, expectEdit) => {
      const prev = await editorText();
      await ev("var x = document.querySelector('.dx-toast .dx-toast-x'); if (x) x.click()");
      await wait("document.querySelector('.dx-toast').hidden", 3000);
      await pressSel(sel);
      const cond = expectEdit
        ? `EP.App.editor().getValue() !== ${JSON.stringify(prev)} && !document.querySelector('.dx-toast').hidden`
        : `!document.querySelector('.dx-toast').hidden`;
      await wait(cond, 8000);
    };
    const logNow = () => text('#logList');
    await showTab('ref'); await sleep(300);
    const markExample = (re, mark) => ev("(function () { const bs = Array.prototype.filter.call(document.querySelectorAll('.dx-doc .doc-code'), function (b) { return " + re + ".test(b.textContent) && b.querySelector('.dx-act'); }); if (!bs[0]) return false; bs[0].scrollIntoView({ block: 'center' }); bs[0].setAttribute('data-probe', '" + mark + "'); return true; })()");
    const oneLine = '@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() { cls(0); return; }\n';
    await setCart(oneLine);
    await caretEnd();
    await insertWait('#dx-n-rect .dx-act', true);
    check((await editorText()) === '@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() { cls(0);\n    rect(x, y, w, h);\n    return; }\n', T('a one-line tick that ends in a return takes the call above the return: ' + (await editorText()).replace(/\n/g, '/')));
    check(/Inserted at line 3/.test((await toast()) || ''), T('and the message says where: ' + String(await toast()).slice(0, 60)));
    const twoFns = 'fn helper() { cls(1); }\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() {\n    cls(0);\n}\n';
    await setCart(twoFns);
    await caretAt('cls(1)', 2);
    await insertWait('#dx-n-rect .dx-act', true);
    check((await editorText()) === 'fn helper() { cls(1);\n    rect(x, y, w, h);\n}\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() {\n    cls(0);\n}\n', T('a caret in a one-line function keeps the call in that function, not in the tick: ' + (await editorText()).replace(/\n/g, '/')));
    await shot('desktop_insert_oneline');
    const brokenCart = '@entry fn boot() -> i64 { return 1; }\nglobal mut n: i64 = 0;\n@on_tick fn tick() {\n    n = n + 1;\n    cls(0);\n}\n';
    await setCart(brokenCart);
    await caretEnd();
    await insertWait('#dx-n-rect .dx-act', true);
    check(/Inserted at line/.test((await toast()) || '') && /not compiled: the game has a syntax error/.test((await toast()) || ''), T('a cart that stops at a parse error says the placement was not checked: ' + String(await toast()).slice(0, 120)));
    const noteGone = "!/not compiled: the game has a syntax error/.test(document.getElementById('statusText').textContent)";
    check(await wait("!/inserted at line/.test(document.getElementById('statusText').textContent)", 15000), T('the compile status replaces the Inserted line'));
    check(/not compiled: the game has a syntax error/.test((await text('#statusText')) || ''), T('the note stays in the status line after the compile status: ' + String(await text('#statusText')).slice(0, 120)));
    await ev("EP.App.editor().textarea.focus(); EP.App.editor().insertAtCaret(' ')");
    check(await wait(noteGone, 15000), T('the note goes at the next edit'));
    const clash = 'fn other() {\n    let a: i64 = 1;\n    cls(1);\n}\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() {\n    cls(0);\n}\n';
    await setCart(clash);
    await showTab('guide'); await openPage('Types');
    check(await markExample('/let b: i64 = a;/', 'clash'), T('the guide has an example that declares a local'));
    await caretAt('cls(1)', 2);
    const logBefore = await logNow(), runBefore = await ev('EP.App.state.loaded && EP.App.state.errCount');
    await insertWait('[data-probe=clash] .dx-act', false);
    check((await editorText()) === clash, T('an example that would not compile at the caret is not inserted'));
    check(/does not fit at the caret/.test((await toast()) || '') && /redeclaration/.test((await toast()) || '') && /compile in a function of its own/.test((await toast()) || ''), T('the message says it does not fit and where it would: ' + String(await toast()).slice(0, 160)));
    check((await logNow()) === logBefore && (await ev('EP.App.state.loaded && EP.App.state.errCount')) === runBefore, T('the running game was not touched (no new log line, still running)'));
    await shot('desktop_insert_nofit');
    await setCart('@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() {\n    cls(0);\n}\n');
    await showTab('guide'); await openPage('Ember Pocket');
    check(await markExample('/spr\\(0, x, y, 0\\)/', 'unrelated'), T('the console page has an example that draws at x and y'));
    await caretAt('cls(0)', 2);
    await insertWait('[data-probe=unrelated] .dx-act', false);
    check((await editorText()).indexOf('spr(0, x, y, 0)') < 0 && /does not compile in this game/.test((await toast()) || '') && !/caret/.test((await toast()) || ''), T('an example that fails wherever it goes says so, without advice about the caret: ' + String(await toast()).slice(0, 160)));
    await shot('desktop_insert_unrelated');
    const tickLocal = '@entry fn boot() -> i64 { return 1; }\nfn retry() {\n    cls(1);\n}\n@on_tick fn tick() {\n    let mut tries: i64 = 0;\n    cls(0);\n}\n';
    await setCart(tickLocal);
    await showTab('guide'); await openPage('Statements');
    check(await markExample('/tries < 3/', 'dowhile'), T('the guide has the do-while example'));
    await caretAt('cls(0)', 2);
    await insertWait('[data-probe=dowhile] .dx-act', false);
    check((await editorText()) === tickLocal && /does not fit at the caret/.test((await toast()) || '') && /does compile in a function of its own/.test((await toast()) || ''), T('an example that clashes with a local of the tick compiles in a function of its own: ' + String(await toast()).slice(0, 200)));
    await shot('desktop_insert_tick_local');
    const allman = '@entry fn boot() -> i64 { return 1; }\nfn snd_low()\n{ voice(1, 3); beep(300, 20); }\n@on_tick fn tick() {\n    cls(0);\n}\n';
    await setCart(allman);
    await showTab('ref'); await sleep(300);
    await caretAt('voice', 5);
    await insertWait('#dx-n-rect .dx-act', true);
    check(/fn snd_low\(\)\n\{ voice\(1, 3\);\n    rect\(x, y, w, h\);\n/.test(await editorText()) && (await editorText()).indexOf('rect(') < (await editorText()).indexOf('@on_tick'), T('a caret in an Allman one-line body puts the call in that function: ' + (await editorText()).replace(/\n/g, '/')));
    await shot('desktop_insert_allman');
    const art = '@entry fn boot() -> i64 { return 1; }\nfn art() {\n    let m: u8[] = r"""\n##\n""";\n    text(m);\n}\n@on_tick fn tick() {\n    cls(0);\n}\n';
    await setCart(art);
    await caretAt('let m', 2);
    await insertWait('#dx-n-rect .dx-act', true);
    check((await editorText()).indexOf('r"""\n##\n""";\n    rect(x, y, w, h);') >= 0, T('a caret on a raw-string let leaves the art as it is: ' + (await editorText()).replace(/\n/g, '/')));
    await shot('desktop_insert_rawstring');
    const unclosed = '@entry fn boot() -> i64 { return 1; }\nfn f() {\n    x(); /* open\n}\n@on_tick fn tick() {\n    cls(0);\n}\n';
    await setCart(unclosed);
    await caretAt('x()', 1);
    await insertWait('#dx-n-rect .dx-act', false);
    check((await editorText()) === unclosed && /line 3 opens a comment that never closes/.test((await toast()) || ''), T('a comment that never closes is refused by name: ' + String(await toast()).slice(0, 120)));
    await shot('desktop_insert_unclosed');
    const onHeader = '@entry fn boot() -> i64 { return 1; }\nfn snd(n: i64)\n{\n    cls(n);\n}\n@on_tick fn tick() {\n    cls(0);\n}\n';
    await setCart(onHeader);
    await showTab('guide'); await openPage('Declarations');
    check(await markExample('/fn add\\(a: i64, b: i64\\) -> i64/', 'adddecl'), T('the guide has a function example'));
    await caretAt('fn snd', 3);
    await insertWait('[data-probe=adddecl] .dx-act', false);
    check((await editorText()) === onHeader && /move the caret to an empty line between two declarations/.test((await toast()) || ''), T('a declaration on an Allman header is refused with the line it needs: ' + String(await toast()).slice(0, 120)));
    await shot('desktop_insert_declaration_refused');
    await ev(tool('code')); await wait("document.querySelector('.dx-toast').hidden", 5000);
    check(await ev("document.querySelector('.dx-toast').hidden"), T('closing the Docs panel closes the message'));
    await ev(tool('docs')); await wait("document.getElementById('apiPanel').open", 5000);
    check(await ev("document.querySelector('.dx-toast').hidden"), T('reopening the panel does not show an old message'));
    const matchCart = '@entry fn boot() -> i64 { return 1; }\nfn size_word(n: i64) -> i64 {\n    match (n) {\n        0 => { return 10; },\n        _ => { return 12; }\n    }\n    return 0;\n}\n@on_tick fn tick() {\n    cls(0);\n}\n';
    await setCart(matchCart);
    await showTab('ref'); await sleep(300);
    await caretAt('0 =>', 1);
    await pressSel('#dx-n-rect .dx-act'); await sleep(300);
    check((await editorText()) === matchCart && /arm block or out of the match/.test((await toast()) || ''), T('a caret in a match body is refused: ' + String(await toast()).slice(0, 80)));
    await showTab('guide'); await openPage('Statements');
    const found = await ev("(function () { const bs = Array.prototype.filter.call(document.querySelectorAll('.dx-doc .doc-code'), function (b) { return /match \\(n\\)/.test(b.textContent) && b.querySelector('.dx-act'); }); if (!bs[0]) return false; bs[0].scrollIntoView({ block: 'center' }); bs[0].setAttribute('data-probe', 'match'); return true; })()");
    check(found, T('the guide match example has an Insert button'));
    if (found) {
      await setCart('@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() {\n    cls(0);\n}\n');
      await caretEnd();
      const prevMatch = await editorText();
      await ev("var x = document.querySelector('.dx-toast .dx-toast-x'); if (x) x.click()");
      await wait("document.querySelector('.dx-toast').hidden", 3000);
      await ev("document.getElementById('logClear').click()");
      await pressSel('[data-probe=match] .dx-act');
      await wait(`EP.App.editor().getValue() !== ${JSON.stringify(prevMatch)} && !document.querySelector('.dx-toast').hidden && document.querySelectorAll('#logList li').length > 0`, 10000);
      const after = await editorText();
      check(/fn size_word/.test(after) && /Inserted at line/.test((await toast()) || '') && !/error/.test(await logNow()), T('the match example inserts at the top level and compiles: ' + String(await toast()).slice(0, 60)));
    }
  });
  await section(T('placement'), async () => {
    const hello = await ev("fetch('/console/carts/hello.ember').then(function (r) { return r.text(); })");
    const reset = async () => { await ev("EP.App.editor().replaceAll(" + JSON.stringify(hello) + ", { notify: true, kind: 'cmd' })"); await wait("EP.App.editor().getValue() === " + JSON.stringify(hello), 5000); await ev("document.getElementById('logClear').click()"); };
    const caretAt = (word, extra) => ev("(function () { const ta = EP.App.editor().textarea; ta.focus(); const i = ta.value.indexOf(" + JSON.stringify(word) + ") + " + extra + "; ta.setSelectionRange(i, i); })()");
    const logText = () => text('#logList');
    const toast = () => text('.dx-toast:not([hidden])');
    await reset();
    await showTab('ref');
    await caretAt('dceecd', 2);
    await pressSel('#dx-n-rect .dx-act'); await wait("EP.App.editor().getValue().indexOf('rect(x, y, w, h);') >= 0 && !document.querySelector('.dx-toast').hidden", 8000);
    await wait("!/Compiling|Checking/i.test(document.getElementById('statusText').textContent || '')", 8000);
    check((await editorText()).indexOf('    """, 0);\n    rect(x, y, w, h);\n}') > 0 && !/bad char|parse error/.test(await logText()), T('a caret in the sprite art puts the call after the art, and the art still compiles: ' + (await logText()).slice(0, 120) + ' | ' + (await editorText()).slice(300, 420).replace(/\n/g, '/')));
    await caretAt('rect(x, y, w, h);', 0);
    await ev(tool('code')); await ev("EP.App.editor().textarea.focus()");
    await typeText('x');
    check(await ev("document.querySelector('.dx-toast').hidden"), T('typing in the editor closes the insert message'));
    await reset();
    await caretAt('load_sprites();', 3);
    await showTab('ref');
    await pressSel('#dx-n-circ .dx-act'); await wait("!document.querySelector('.dx-toast').hidden", 5000);
    check(!!(await toast()), T('Insert shows the message'));
    await ev(tool('code')); await ev("EP.App.editor().textarea.focus()");
    await key('Tab', 'Tab', 9); await wait("document.querySelector('.dx-toast').hidden", 5000);
    check(await ev("document.querySelector('.dx-toast').hidden"), T('a Tab in the editor, which fires no input event, closes the insert message too'));
    await reset();
    await caretAt('sprite(', 2);
    await pressSel('#dx-n-sprite .dx-act'); await wait("EP.App.editor().getValue().indexOf('sprite(data, id);') >= 0", 8000);
    check((await editorText()).indexOf('""", 0);\n    sprite(data, id);') > 0 && !/bad char/.test(await logText()), T('F12 on sprite and Insert sprite puts the call after the whole call'));
    await reset();
    await ev("(function () { const ta = EP.App.editor().textarea; ta.focus(); const i = ta.value.lastIndexOf('\\n}') + 1; ta.setSelectionRange(i, i); })()");
    await pressSel('#dx-n-rect .dx-act'); await wait("EP.App.editor().getValue().endsWith('    rect(x, y, w, h);\\n}\\n')", 8000);
    check((await editorText()).endsWith('    rect(x, y, w, h);\n}\n') && !/parse error/.test(await logText()), T('a caret on the closing brace of tick puts the call inside the function: ' + (await logText()).slice(0, 120) + ' | ' + (await editorText()).slice(-60).replace(/\n/g, '/')));
    await reset();
    await caretAt('@entry', 1);
    await ev("EP.App.editor().textarea.focus()");
    // a declaration example that is insertable: the jingle of the Ember Pocket page (the Sound group's own example is a snippet that needs a global now)
    await showTab('guide'); await openPage('Ember Pocket');
    check(await ev("(function () { const bs = Array.prototype.filter.call(document.querySelectorAll('.dx-doc .doc-code'), function (b) { return /fn jingle_start/.test(b.textContent) && b.querySelector('.dx-act'); }); if (!bs[0]) return false; bs[0].setAttribute('data-probe', 'jingle'); return true; })()"), T('the guide has the jingle example with an Insert button'));
    await caretAt('@entry', 1);
    await ev("EP.App.editor().textarea.focus()");
    await pressSel('[data-probe=jingle] .dx-act'); await wait("EP.App.editor().getValue().indexOf('fn jingle_start') >= 0 && !document.querySelector('.dx-toast').hidden", 8000);
    const placed = await editorText();
    check(placed.indexOf('fn jingle_start') > 0 && placed.indexOf('fn jingle_start') < placed.indexOf('@entry') && placed.indexOf('@entry\nfn boot') > 0 && !/cannot be called by the host/.test(await logText()), T('a caret on @entry and a declaration: it goes above the annotation, not between it and its function'));
    check(/Inserted at line/.test((await toast()) || ''), T('the message says where'));
    await showTab('ref');
    await reset();
    await showTab('start');
    await caretAt('global x', 3);
    const before = await editorText();
    await pressSel('.dx-doc .doc-code .dx-act'); await wait("!document.querySelector('.dx-toast').hidden", 5000);
    check((await editorText()) === before && /already declares x \(line 6\)/.test((await toast()) || ''), T('on a fresh cart the Start example, which declares what HELLO has, is refused with the line: ' + String(await toast()).slice(0, 60)));
  });
  await section(T('rail follows'), async () => {
    await showTab('ref');
    await ev("document.getElementById('dx-g-Sound').scrollIntoView({ block: 'start' }); document.querySelector('.dx-view').scrollTop = document.querySelector('.dx-view').scrollTop;");
    await ev("(function () { const v = document.querySelector('.dx-view'), s = document.getElementById('dx-g-Sound'); v.scrollTop += s.getBoundingClientRect().top - v.getBoundingClientRect().top - 10; })()");
    await wait("(document.querySelector('.dx-rrow.on .dx-rtxt') || {}).textContent === 'Sound'", 8000); await sleep(100);
    await shot('desktop_ref_rail_follows');
    check((await text('.dx-rrow.on .dx-rtxt')) === 'Sound', T('the Reference rail marks the group in view after a scroll: ' + await text('.dx-rrow.on .dx-rtxt')));
    await ev("document.querySelector('.dx-view').scrollTop = 0"); await wait("(document.querySelector('.dx-rrow.on .dx-rtxt') || {}).textContent === 'Screen'", 8000);
    check((await text('.dx-rrow.on .dx-rtxt')) === 'Screen', T('and back to Screen at the top'));
  });
  await section(T('keys and rails'), async () => {
    await showTab('keys');
    check(await ev("(function () { const rows = document.querySelectorAll('.dx-kk'); return rows.length > 10 && Array.prototype.every.call(rows, function (r) { return Array.prototype.every.call(r.querySelectorAll('.dx-combo'), function (c) { return c.getBoundingClientRect().height < 26; }); }); })()"), T('a key chord never breaks across lines'));
    await shot('desktop_keys');
    await showTab('guide'); await openPage('Types');
    check(await ev("(function () { const rows = document.querySelectorAll('.dx-orow'); return rows.length > 3 && Array.prototype.every.call(rows, function (r) { return r.getBoundingClientRect().height < 34; }); })()"), T('every outline row is one line in the rail'));
    await openPage('Expressions and Operators');
    check(await ev("(function () { const rows = document.querySelectorAll('.dx-orow'); return rows.length > 3 && Array.prototype.every.call(rows, function (r) { return r.getBoundingClientRect().height < 34 && (r.scrollWidth <= r.clientWidth || !!r.title); }); })()"), T('a long outline row is cut with an ellipsis and keeps its full title'));
    await shot('desktop_guide_outline');
    await setViewport(980, 800, false);
    await showTab('guide'); await openPage('Expressions and Operators');
    const straddling = await ev("(function () { const rail = document.querySelector('.dx-rail'), R = rail.getBoundingClientRect(); return Array.prototype.filter.call(rail.querySelectorAll('.dx-rrow, .dx-orow'), function (r) { const b = r.getBoundingClientRect(); return b.height > 0 && b.top < R.bottom - 1 && b.bottom > R.bottom + 1; }).map(function (r) { return r.textContent + ':' + Math.round(r.getBoundingClientRect().top - R.top) + '-' + Math.round(r.getBoundingClientRect().bottom - R.top) + ' of ' + Math.round(R.height); }).join(); })()");
    check(straddling === '', T('the narrow rail ends between rows, not through one ' + straddling));
    await ev("document.querySelector('.dx-toast .dx-toast-x') && document.querySelector('.dx-toast .dx-toast-x').click()");
    await shot('desktop_980_guide');
    await showTab('ref');
    check(await ev("(function () { const d = document.querySelector('.dx-dot.sw-7'), c = getComputedStyle(d); return c.boxShadow !== 'none'; })()"), T('the dot of the Text group has an outline, so it shows on a light rail'));
    await setViewport(1280, 900, false);
  });
  await section(T('editor'), async () => {
    await ev("EP.App.editor().replaceAll('@entry fn entry() -> i64 { return 1; }\\n@on_tick fn tick() { cls(0); if (true) { } }\\n', { notify: true, kind: 'cmd' })");
    await ev(tool('code'));
    await ev("(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.setSelectionRange(ta.value.indexOf('cls') + 1, ta.value.indexOf('cls') + 1); })()");
    await ev('window.scrollTo(0, 0)');
    await key('F12', 'F12', 123);
    check(await wait("document.getElementById('apiPanel').open && document.getElementById('dx-n-cls')", 8000), T('F12 on a native opens the Docs'));
    await wait("document.getElementById('dx-n-cls').classList.contains('dx-hit')", 5000);
    await wait("(function () { const r = document.getElementById('apiPanel').getBoundingClientRect(); return r.top >= -2 && r.top < innerHeight - 100; })()", 5000);
    check(await ev("(function () { const r = document.getElementById('apiPanel').getBoundingClientRect(); return r.top >= -2 && r.top < innerHeight - 100; })()"), T('the panel is scrolled into view after F12 (top ' + await ev("Math.round(document.getElementById('apiPanel').getBoundingClientRect().top) + ' of ' + innerHeight + ', scrollY ' + Math.round(scrollY)") + ')'));
    check((await attr('.dx-tab[aria-selected=true]', 'data-tab')) === 'ref' && (await ev("document.getElementById('dx-n-cls').classList.contains('dx-hit')")), T('F12 on cls lands on its Reference entry, highlighted'));
    await ev(tool('code'));
    await ev("(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.setSelectionRange(ta.value.indexOf('if (') + 1, ta.value.indexOf('if (') + 1); })()");
    await key('F12', 'F12', 123);
    await wait("document.querySelector('.dx-tab[aria-selected=true]').getAttribute('data-tab') === 'guide' && /Statements/.test((document.querySelector('.dx-crumb-now') || {}).textContent || '')", 5000);
    check((await attr('.dx-tab[aria-selected=true]', 'data-tab')) === 'guide' && /Statements/.test(await text('.dx-crumb-now')) && (await text('.dx-orow.on')).length > 0, T('F12 on a keyword opens its guide section: ' + await text('.dx-crumbs')));
    await ev(tool('code'));
    await ev('window.scrollTo(0, 0)');
    await pressSel('#infoBtn'); await wait("document.getElementById('kmMore') && !document.getElementById('keymap').hidden", 5000);
    await pressSel('#kmMore');
    await wait("document.getElementById('apiPanel').open && document.querySelector('.dx-tab[aria-selected=true]').getAttribute('data-tab') === 'keys'", 5000);
    await wait("(function () { const r = document.getElementById('apiPanel').getBoundingClientRect(); return r.top >= -2 && r.top < innerHeight - 100; })()", 5000);
    check(await ev("(function () { const r = document.getElementById('apiPanel').getBoundingClientRect(); return r.top >= -2 && r.top < innerHeight - 100; })()"), T('the panel is scrolled into view after More keys'));
    check((await attr('.dx-tab[aria-selected=true]', 'data-tab')) === 'keys' && (await ev("document.activeElement && document.activeElement.id === 'dxTab-keys'")), T('More keys opens the Keys tab and focuses it'));
  });
  await section(T('keyboard'), async () => {
    await showTab('ref');
    await ev("document.getElementById('dxTab-ref').focus()");
    await key('ArrowRight', 'ArrowRight', 39);
    check((await attr('.dx-tab[aria-selected=true]', 'data-tab')) === 'guide' && (await ev("document.activeElement.id")) === 'dxTab-guide', T('Right moves to the next tab'));
    await key('ArrowLeft', 'ArrowLeft', 37);
    check((await attr('.dx-tab[aria-selected=true]', 'data-tab')) === 'ref', T('Left moves to the previous tab'));
    const seen = new Set();
    await ev("document.getElementById('dxTab-ref').focus()");
    for (let i = 0; i < 40; i++) {
      await key('Tab', 'Tab', 9);
      seen.add(await ev("(function () { const a = document.activeElement; return a ? (a.className || a.tagName).toString().split(' ')[0] : ''; })()"));
    }
    check(seen.has('dx-q') && seen.has('dx-rrow') && seen.has('dx-act'), T('Tab reaches the search field, the rail and the entry actions (' + [...seen].join(' ') + ')'));
    check((await ev("(function () { const t = document.querySelectorAll('.dx-tab'); return Array.prototype.filter.call(t, function (b) { return b.tabIndex === 0; }).length; })()")) === 1, T('only the open tab is a Tab stop'));
    check(await ev("Array.prototype.every.call(document.querySelectorAll('.dx button'), function (b) { return b.type === 'button'; })"), T('every button in the Docs is a plain button'));
  });
  await section(T('place'), async () => {
    await showTab('guide');
    await openPage('Types');
    await g.nav(URL0 + (URL0.indexOf('#') < 0 ? '?again=1' : ''));
    await wait('window.EP && EP.App && EP.App.state.loaded', 90000);
    await openDocs(false);
    check((await attr('.dx-tab[aria-selected=true]', 'data-tab')) === 'guide' && (await text('.dx-doc h2')) === 'Types', T('the last tab and page come back after a reload'));
  });
  await section(T('width'), async () => {
    for (const [w, h, narrow] of [[980, 800, true], [700, 900, false], [600, 900, true], [1280, 900, false]]) {
      await setViewport(w, h, false);
      await wait("document.scrollingElement.scrollWidth <= innerWidth && document.querySelector('.dx').classList.contains('dx-narrow') === " + narrow, 15000);   // the screen's column and the Docs find their new size with the next pictures, late on a busy machine
      const r = await evj("(function () { const d = document.querySelector('.dx'); return { n: d.classList.contains('dx-narrow'), w: d.clientWidth, so: document.scrollingElement.scrollWidth, iw: innerWidth, rail: getComputedStyle(document.querySelector('.dx-rail')).flexDirection }; })()");
      check(r.n === narrow && r.so <= r.iw, T(w + ' px page: the Docs is ' + (r.n ? 'narrow (the rail is a row)' : 'wide') + ', ' + r.w + ' px, no sideways scroll'));
      if (!narrow) continue;
      await showTab('ref');
      check(await ev("(function () { const r = document.querySelector('.dx-rail'); return r.scrollWidth <= r.clientWidth + 1 && r.querySelectorAll('.dx-rrow').length >= 10; })()"), T(w + ' px: every chip of the row is reachable without sideways scrolling'));
      await ev("(function () { const q = document.getElementById('dxSearch'); q.value = 'spr'; q.dispatchEvent(new Event('input', { bubbles: true })); })()"); await wait("!document.querySelector('.dx-results').hidden", 5000);
      check(await ev("(function () { const r = document.querySelector('.dx-results').getBoundingClientRect(), q = document.getElementById('dxSearch').getBoundingClientRect(); return r.top >= q.bottom - 1; })()"), T(w + ' px: the results open below the search field'));
      await ev("(function () { const q = document.getElementById('dxSearch'); q.value = ''; q.dispatchEvent(new Event('input', { bubbles: true })); })()");
    }
  });
  await section(T('insert time'), async () => {
    check(await boot(1280, 900, false, "localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({ cart: 'homefire', screen: 'soft', floor: 0 }))"), T('HOMEFIRE loads'));
    // HOMEFIRE ships as main.ember and 19 parts: Insert goes into the file on screen, so show the one with @on_tick
    check(await ev("EP.App.session().order.length === " + HOME_PARTS + " && EP.App.session().active === 'main.ember'"), T('HOMEFIRE opens as main.ember and its ' + (HOME_PARTS - 1) + ' parts'));
    await ev("(function () { const f = document.querySelector('#fileTabs .ft-files'); f.click(); })()"); await wait("document.querySelectorAll('#fileTabs .ft-pick').length > 0", 5000);
    await ev("(function () { Array.prototype.filter.call(document.querySelectorAll('#fileTabs .ft-pick'), function (b) { return b.textContent === 'help_start.ember'; })[0].click(); })()"); await wait("EP.App.session().active === 'help_start.ember'", 5000);
    const homeBefore = await evj("(function () { const s = EP.App.session(), t = Object.assign({}, s.texts); t[s.active] = EP.App.editor().getValue(); return { active: s.active, texts: t }; })()");
    await openDocs(false); await showTab('ref'); await sleep(2500);   // let app.js's 1500 ms loadChecker()/warmScan() warm-up finish before timing Insert
    const times = [];
    for (let k = 0; k < 4; k++) {
      await ev("(function () { const ta = EP.App.editor().textarea, i = ta.value.indexOf('run_tick();') + 11; ta.focus(); ta.setSelectionRange(i, i); })()");
      times.push(Math.round(await clickTimed('#dx-n-rect .dx-act')));
      await ev("document.getElementById('btnUndo').click()"); await wait("EP.App.editor().getValue().indexOf('rect(x, y, w, h);') < 0", 5000);
    }
    check(times.every((t) => t < 8000), T('every Insert on HOMEFIRE showed its message; time in ms, information only (the check compiles the cart once): ' + times.join(', ')));
    await ev("(function () { const ta = EP.App.editor().textarea, i = ta.value.indexOf('run_tick();') + 11; ta.focus(); ta.setSelectionRange(i, i); })()");
    await clickTimed('#dx-n-rect .dx-act');
    const toast = () => text('.dx-toast:not([hidden])');
    const homeAfter = await evj("(function () { const s = EP.App.session(), t = Object.assign({}, s.texts); t[s.active] = EP.App.editor().getValue(); return { active: s.active, texts: t }; })()");
    const touched = Object.keys(homeAfter.texts).filter((p) => homeAfter.texts[p] !== homeBefore.texts[p]);
    check(touched.join() === 'help_start.ember' && homeAfter.active === 'help_start.ember' && /Inserted at line \d+/.test((await toast()) || ''), T('Insert on HOMEFIRE changes only the part on screen (' + touched.join() + '; ' + String(await toast()).slice(0, 120) + ')'));
    await ev("document.getElementById('btnUndo').click()"); await wait("EP.App.editor().getValue() === " + JSON.stringify(homeBefore.texts['help_start.ember']), 5000);
    check(await ev("(function () { const s = EP.App.session(); return Object.keys(s.texts).length === " + HOME_PARTS + " && EP.App.editor().getValue() === " + JSON.stringify(homeBefore.texts['help_start.ember']) + "; })()"), T('and Undo takes it back'));
    await showTab('guide');
    check(await openPage('Ember Pocket'), T('the Ember Pocket guide page opens'));
    const guide = (await text('.dx-doc')) || '';
    check(/6,000 lines in 20 files/.test(guide) && /main\.ember/.test(guide) && /project of six files/.test(guide), T('the Remix sections say HOMEFIRE is 20 files and LAST EMBER is a project of six'));
  });
  check(errs().length === before, T('no console errors' + (errs().length > before ? ': ' + errs().slice(before, before + 2).join(' | ') : '')));
}

async function phone(label) {
  const T = (s) => label + ' phone: ' + s;
  check(await boot(390, 844, true), T('the page loads'));
  const before = errs().length;
  await section(T('open'), async () => {
    check(await openDocs(true), T('the Docs open in the sheet'));
    await wait("document.documentElement.classList.contains('ph') && document.querySelector('.ph-sheet.ph-open')", 5000);
    await wait("document.querySelector('.ph-sheet.ph-open').getBoundingClientRect().top <= 10", 5000);
    await noPageScroll(T('Docs sheet'));
    check((await ev("document.documentElement.classList.contains('ph')")) && (await stackNow()).join() === 'docs', T('the sheet stack is docs'));
    const tabs = await evj("Array.prototype.map.call(document.querySelectorAll('.dx-tab, .dx-sbtn'), function (b) { const r = b.getBoundingClientRect(); return [b.textContent, Math.round(r.width), Math.round(r.height)]; })");
    check(tabs.length === 5 && tabs.every((t) => t[1] >= 44 && t[2] >= 44), T('four tabs and the search button are at least 44 px: ' + JSON.stringify(tabs)));
    check(await ev("getComputedStyle(document.querySelector('.dx-search')).display === 'none'"), T('the search field is closed until asked for'));
    const stuck = await evj("(function () { const s = document.querySelector('.ph-pbody'); s.scrollTop = 600; const r = document.querySelector('.dx-top').getBoundingClientRect(), p = s.getBoundingClientRect(); const o = { top: r.top - p.top, st: s.scrollTop }; s.scrollTop = 0; return o; })()");
    check(stuck.st > 100 && stuck.top < 4, T('the tab row stays at the top of the sheet while it scrolls'));
    await shot('phone_start');
  });
  if (!(await count('#docsRoot .dx'))) await openDocs(true);
  await section(T('navigation'), async () => {
    await showTab('ref');
    check((await count('.dx-rail .dx-rrow')) >= 8 && (await ev("getComputedStyle(document.querySelector('.dx-rail')).flexDirection")) === 'row', T('the groups are a row of chips'));
    await ev("Array.prototype.filter.call(document.querySelectorAll('.dx-rail .dx-rrow'), function (b) { return /^Sound/.test(b.textContent); })[0].setAttribute('data-t', 'sound')");
    await pressSel('.dx-rrow[data-t=sound]');
    await wait("(function () { const g = document.getElementById('dx-g-Sound').getBoundingClientRect(), t = document.querySelector('.dx-rail').getBoundingClientRect(); return g.top >= t.bottom - 4 && g.top < innerHeight / 2; })()", 5000);
    check((await ev("(function () { const g = document.getElementById('dx-g-Sound').getBoundingClientRect(), t = document.querySelector('.dx-rail').getBoundingClientRect(); return g.top >= t.bottom - 4 && g.top < innerHeight / 2; })()")), T('a chip scrolls the group to just under the chips'));
    await noPageScroll(T('Reference'));
    const acts = await evj("Array.prototype.slice.call(document.querySelectorAll('.dx-nat .dx-act'), 0, 6).map(function (b) { const r = b.getBoundingClientRect(); return [Math.round(r.width), Math.round(r.height)]; })");
    check(acts.every((a) => a[1] >= 44), T('the entry actions are at least 44 px tall'));
    await shot('phone_ref');
    await ev("document.querySelector('.dx-rail').scrollLeft = 200");
    await showTab('guide');
    check((await ev("document.querySelector('.dx-rail').scrollLeft")) === 0, T('a new tab starts with its chip row at the left'));
    const chips = await evj("Array.prototype.filter.call(document.querySelectorAll('.dx-rail .dx-rrow, .dx-rail .dx-orow'), function (b) { return b.getBoundingClientRect().height > 0; }).map(function (b) { return b.textContent; })");
    check(chips[0] === 'Pages' && chips.length >= 3 && chips.length <= 25, T('the guide shows Pages, the open page and its sections as chips: ' + chips.slice(0, 4).join(', ')));
    await pressSel('.dx-pages-btn'); await wait("document.querySelectorAll('.dx-rail.dx-pages-open').length === 1", 5000);
    check((await count('.dx-rail.dx-pages-open')) === 1 && (await ev("Array.prototype.filter.call(document.querySelectorAll('.dx-prow'), function (b) { return b.getBoundingClientRect().height > 0; }).length")) === await nPages(), T('Pages lists every page'));
    await ev("Array.prototype.filter.call(document.querySelectorAll('.dx-prow'), function (b) { return b.querySelector('.dx-rtxt').textContent === 'Statements'; })[0].click()");
    await wait("(document.querySelector('.dx-doc h2') || {}).textContent === 'Statements' && document.querySelectorAll('.dx-rail.dx-pages-open').length === 0", 5000);
    check((await text('.dx-doc h2')) === 'Statements' && (await count('.dx-rail.dx-pages-open')) === 0, T('choosing a page opens it and folds the list'));
    check(await ev(`(function () { const h = document.querySelector('.dx-doc h4'); if (!h) return true; const cs = getComputedStyle(h); return cs.textTransform === 'none' && (cs.letterSpacing === 'normal' || parseFloat(cs.letterSpacing) === 0) && cs.fontSize === '14px'; })()`), T('guide headings keep their own style inside the sheet (the h4 rule of the sheet does not leak)'));
    await noPageScroll(T('Guide'));
    await shot('phone_guide');
    await showTab('keys');
    check((await count('.dx-krow')) === await nKeyRows(), T('Keys on the phone'));
    await noPageScroll(T('Keys'));
  });
  await section(T('search'), async () => {
    await pressSel('.dx-sbtn'); await wait("getComputedStyle(document.querySelector('.dx-search')).display !== 'none'", 5000);
    const fs16 = await ev("parseFloat(getComputedStyle(document.getElementById('dxSearch')).fontSize)");
    check(fs16 >= 16, T('the search field is 16 px (' + fs16 + ') so the page does not zoom'));
    await pressSel('#dxSearch'); await typeText('light'); await wait("document.querySelectorAll('.dx-res').length > 4", 5000);
    check((await count('.dx-res')) > 4, T('results show'));
    const inside = await evj("(function () { const r = document.querySelector('.dx-results').getBoundingClientRect(), t = document.querySelector('.dx-top').getBoundingClientRect(); return { top: r.top, tb: t.bottom, b: r.bottom, ih: innerHeight }; })()");
    check(inside.top >= inside.tb - 1 && inside.b <= inside.ih, T('the results sit under the field and inside the screen'));
    await shot('phone_search');
    await pressSel('.dx-res'); await wait("document.querySelector('.dx-tab[aria-selected=true]').getAttribute('data-tab') === 'ref' && document.querySelector('.dx-results').hidden", 5000);
    await wait(BELOW_RAIL, 5000);
    check((await attr('.dx-tab[aria-selected=true]', 'data-tab')) === 'ref' && (await ev("document.querySelector('.dx-results').hidden")), T('tapping a result opens it'));
    check(await ev(BELOW_RAIL), T('the result it opened is not hidden under the chip rail'));
    await noPageScroll(T('after search'));
  });
  await section(T('cards'), async () => {
    await showTab('ref');
    await pressSel('.dx-rail .dx-rrow:nth-child(2)');
    await wait("document.querySelectorAll('.dx-example .nat.dx-term').length > 0", 5000);
    await pressSel('.dx-example .nat.dx-term'); await wait("!document.querySelector('.dx-card').hidden", 5000);
    check(await ev("!document.querySelector('.dx-card').hidden"), T('a tap opens the card'));
    const c = await evj("(function () { const r = document.querySelector('.dx-card').getBoundingClientRect(), p = document.querySelector('.ph-sheet.ph-open').getBoundingClientRect(); return { b: r.bottom, ih: innerHeight, l: r.left, r: r.right, pb: p.bottom, bs: Array.prototype.map.call(document.querySelectorAll('.dx-card button'), function (b) { return Math.round(b.getBoundingClientRect().height); }) }; })()");
    check(c.b <= c.pb && c.l >= 0 && c.r <= 390 && c.bs.length >= 2 && c.bs.every((h) => h >= 44), T('the card sits inside the sheet with 44 px buttons: ' + JSON.stringify(c)));
    await shot('phone_card');
    await tap(200, 120); await wait("document.querySelector('.dx-card').hidden", 5000);
    check(await ev("document.querySelector('.dx-card').hidden"), T('a tap outside closes the card'));
    await pressSel('.dx-example .nat.dx-term'); await wait("!document.querySelector('.dx-card').hidden", 5000);
    await pressSel('.dx-card .dx-act', 1);
    await wait("document.querySelector('.dx-tab[aria-selected=true]').getAttribute('data-tab') === 'guide'", 5000);
    await wait(BELOW_RAIL, 5000);
    check((await attr('.dx-tab[aria-selected=true]', 'data-tab')) === 'guide' && (await ev(BELOW_RAIL)), T('the Guide button of a card lands below the chip rail'));
    await noPageScroll(T('cards'));
  });
  await section(T('actions'), async () => {
    const cart = '@entry fn entry() -> i64 { return 1; }\n@on_tick fn tick() {\n    cls(0);\n}\n';
    await ev("EP.App.phone.closeAll()"); await wait("document.querySelectorAll('.ph-sheet.ph-open').length === 0", 5000);
    await ev("EP.App.phone.open('docs')"); await wait("EP.App.phone.stack().slice(-1)[0] === 'docs' && document.querySelector('.ph-sheet.ph-open')", 5000);
    await showTab('ref');
    await ev("document.querySelector('#dx-n-tone .dx-act').scrollIntoView({ block: 'center' })"); await wait("document.querySelector('.ph-pbody').scrollTop > 500", 5000);
    const t0 = await editorText();
    const placed = await ev("document.querySelector('.ph-pbody').scrollTop");
    check(placed > 500, T('the sheet is scrolled down the Reference (' + placed + ')'));
    await pressSel('#dx-n-tone .dx-act');
    const said1 = await text('#statusText');
    await wait("EP.App.phone.stack().slice(-1)[0] === 'code' && EP.App.editor().getValue().indexOf('tone(') >= 0", 5000);
    const after = await editorText();
    check(after.split('tone(').length === t0.split('tone(').length + 1 && (await stackNow()).slice(-1)[0] === 'code', T('on a fresh load, with the caret at the top, the first Insert still lands in the @on_tick body and shows the code'));
    check(/inserted at line/.test(said1), T('the status line says where'));
    await ev("document.getElementById('btnUndo').click()"); await wait("EP.App.editor().getValue() === " + JSON.stringify(t0), 5000);
    check((await editorText()) === t0, T('Undo takes it back'));
    await ev("EP.App.phone.open('docs')"); await wait("EP.App.phone.stack().slice(-1)[0] === 'docs' && Math.abs(document.querySelector('.ph-pbody').scrollTop - " + Math.round(placed) + ") < 40", 5000);
    const back = await ev("document.querySelector('.ph-pbody').scrollTop");
    check(Math.abs(back - placed) < 40, T('the Docs sheet comes back where it was (' + placed + ' then ' + back + ')'));
    // closed and opened again at once, in every way a thumb can: the scroll event of the closing comes a frame later and must not be taken for the reader's own
    const lost = [], ways = [['code', 'EP.App.phone.showCode()'], ['closed', 'EP.App.phone.closeAll()'], ['Back', 'history.back()'], ['Saves', "EP.App.phone.open('saves')"]];
    for (const [name, how] of ways) for (const gap of [0, 15, 40, 120]) {
      const at = await ev("document.querySelector('.ph-pbody').scrollTop"); await ev(how + ', 1'); await sleep(gap); await ev("EP.App.phone.open('docs'), 1");
      await wait("EP.App.phone.stack().slice(-1)[0] === 'docs' && document.querySelector('.dx').clientHeight > 0", 8000); await sleep(60); await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(() => setTimeout(r, 0))))');
      if (await ev("EP.App.phone.stack().slice(-1)[0] !== 'docs'")) { await ev("EP.App.phone.open('docs'), 1"); await wait("EP.App.phone.stack().slice(-1)[0] === 'docs' && document.querySelector('.dx').clientHeight > 0", 8000); await sleep(100); }      // (the Back of before had not arrived yet)
      const now = await ev("document.querySelector('.ph-pbody').scrollTop"); if (Math.abs(now - at) >= 40) lost.push(name + ' after ' + gap + ' ms: ' + at + ' then ' + now);
    }
    check(lost.length === 0, T('closed and opened again at once it keeps its place, in sixteen ways' + (lost.length ? ': ' + lost.join('; ') : '')));
    { const at = await ev("document.querySelector('.ph-pbody').scrollTop"); await ev("document.querySelector('.ph-pbody').scrollTop = 0"); await sleep(200); const now = await ev("document.querySelector('.ph-pbody').scrollTop"); check(at > 500 && now === 0, T('control: a place that is lost is seen (' + at + ' then ' + now + ')')); }
    await ev("EP.App.editor().replaceAll('fn helper() {\\n}\\n', { notify: true, kind: 'cmd' })"); await wait("EP.App.editor().getValue() === 'fn helper() {\\n}\\n'", 5000);
    await ev("(function () { const ta = EP.App.editor().textarea; ta.setSelectionRange(ta.value.length, ta.value.length); })()");
    await ev("document.querySelector('#dx-n-tone .dx-act').scrollIntoView({ block: 'center' })");
    await pressSel('#dx-n-tone .dx-act'); await wait("!document.querySelector('.dx-toast').hidden", 5000);
    const stack = await stackNow();
    check(stack[stack.length - 1] === 'docs' && (await editorText()) === 'fn helper() {\n}\n', T('a refused Insert keeps the Docs open and the code as it was (stack ' + stack.join('+') + ')'));
    check(/put the caret inside a function/.test((await text('.dx-toast:not([hidden])')) || ''), T('the reason shows in the Docs'));
    check(await ev("(function () { const b = document.querySelector('.dx-toast .dx-act'), r = b.getBoundingClientRect(); return r.height >= 44 && r.bottom <= innerHeight; })()"), T('its button is a 44 px target on screen'));
    await shot('phone_declined_insert');
    await pressSel('.dx-toast .dx-act'); await wait("EP.App.phone.stack().slice(-1)[0] === 'code'", 5000);
    check((await stackNow()).slice(-1)[0] === 'code', T('Go to code shows the code'));
    await ev("EP.App.editor().replaceAll(" + JSON.stringify(cart) + ", { notify: true, kind: 'cmd' })");
    await ev("EP.App.phone.open('docs')"); await wait("EP.App.phone.stack().slice(-1)[0] === 'docs'", 5000);
    await showTab('ref');
    await ev("(function () { const ta = EP.App.editor().textarea, i = ta.value.indexOf('cls(0);') + 7; ta.setSelectionRange(i, i); })()");
    const t1 = await editorText();
    await pressSel('#dx-n-circ .dx-act');
    const said = await text('#statusText');
    await wait("EP.App.phone.stack().slice(-1)[0] === 'code' && EP.App.editor().getValue().indexOf('circ(x, y, r);') >= 0", 5000);
    const t3 = await editorText(), st = await stackNow();
    check(t3 === t1.replace('    cls(0);\n', '    cls(0);\n    circ(x, y, r);\n'), T('Insert puts the call on its own line in the editor'));
    check(st[st.length - 1] === 'code', T('on a phone Insert closes the Docs onto the code (stack ' + st.join('+') + ')'));
    check(/inserted at line 4/.test(said), T('the status line says where: ' + said.slice(0, 40)));
    await shot('phone_insert_ok');
    const brokenCart = '@entry fn boot() -> i64 { return 1; }\nglobal mut n: i64 = 0;\n@on_tick fn tick() {\n    n = n + 1;\n    cls(0);\n}\n';
    const noteRe = /not compiled: the game has a syntax error/;
    const noteGone = "!/not compiled: the game has a syntax error/.test(document.getElementById('statusText').textContent)";
    await ev("EP.App.editor().replaceAll(" + JSON.stringify(brokenCart) + ", { notify: true, kind: 'cmd' })"); await wait("EP.App.editor().getValue() === " + JSON.stringify(brokenCart), 5000);
    await ev("EP.App.phone.open('docs')"); await wait("EP.App.phone.stack().slice(-1)[0] === 'docs'", 5000);
    await showTab('ref');
    await ev("(function () { const ta = EP.App.editor().textarea; ta.setSelectionRange(ta.value.length, ta.value.length); })()");
    await pressSel('#dx-n-circ .dx-act');
    check(await wait("!/inserted at line/.test(document.getElementById('statusText').textContent)", 15000), T('the compile status replaces the Inserted line'));
    const stNote = await stackNow();
    check(stNote[stNote.length - 1] === 'code' && noteRe.test((await text('#statusText')) || ''), T('on a phone the note is still in the status line after the compile status: ' + String(await text('#statusText')).slice(0, 120)));
    check(await ev("(function () { const e = document.getElementById('statusText'), box = e.getBoundingClientRect(), n = document.createRange(), t = Array.prototype.filter.call(e.childNodes, function (c) { return c.nodeType === 3 && c.data.indexOf('not compiled') >= 0; })[0]; if (!t) return false; const at = t.data.indexOf('not compiled'); n.setStart(t, at); n.setEnd(t, t.data.length); const rs = Array.prototype.slice.call(n.getClientRects()); return rs.length > 0 && e.scrollWidth <= e.clientWidth + 1 && rs.every(function (r) { return r.left >= box.left - 1 && r.right <= box.right + 1 && r.right <= innerWidth && r.left >= 0; }); })()"), T('on a phone every word of the note lies inside the visible status line'));
    await shot('phone_insert_note');
    await ev("document.getElementById('btnUndo').click()");
    check(await wait(noteGone, 15000), T('Undo takes the note away at the next status'));
    await ev("EP.App.phone.open('docs')"); await wait("EP.App.phone.stack().slice(-1)[0] === 'docs'", 5000);
    await showTab('ref');
    await ev("EP.App.editor().replaceAll(" + JSON.stringify('@entry fn boot() -> i64 { return 1; }\nfn snd_low()\n{ voice(1, 3); beep(300, 20); }\n@on_tick fn tick() {\n    cls(0);\n}\n') + ", { notify: true, kind: 'cmd' })"); await wait("EP.App.editor().getValue().indexOf('snd_low') >= 0", 5000);
    await ev("(function () { const ta = EP.App.editor().textarea, i = ta.value.indexOf('voice') + 5; ta.setSelectionRange(i, i); })()");
    await pressSel('#dx-n-rect .dx-act'); await wait("EP.App.editor().getValue().indexOf('rect(x, y, w, h);') >= 0", 5000);
    check(/fn snd_low\(\)\n\{ voice\(1, 3\);\n    rect\(x, y, w, h\);\n/.test(await editorText()), T('a caret in an Allman one-line body puts the call in that function: ' + (await editorText()).replace(/\n/g, '/')));
    await shot('phone_insert_allman');
    await ev("EP.App.phone.open('docs')"); await wait("EP.App.phone.stack().slice(-1)[0] === 'docs'", 5000);
    await showTab('ref');
    await ev("EP.App.editor().replaceAll(" + JSON.stringify('@entry fn boot() -> i64 { return 1; }\nfn art() {\n    let m: u8[] = r"""\n##\n""";\n    text(m);\n}\n@on_tick fn tick() {\n    cls(0);\n}\n') + ", { notify: true, kind: 'cmd' })"); await wait("EP.App.editor().getValue().indexOf('fn art()') >= 0", 5000);
    await ev("(function () { const ta = EP.App.editor().textarea, i = ta.value.indexOf('let m') + 2; ta.setSelectionRange(i, i); })()");
    await pressSel('#dx-n-rect .dx-act'); await wait("EP.App.editor().getValue().indexOf('rect(x, y, w, h);') >= 0", 5000);
    check((await editorText()).indexOf('r"""\n##\n""";\n    rect(x, y, w, h);') >= 0, T('a caret on a raw-string let leaves the art as it is: ' + (await editorText()).replace(/\n/g, '/')));
    await shot('phone_insert_rawstring');
    await ev("EP.App.phone.open('docs')"); await wait("EP.App.phone.stack().slice(-1)[0] === 'docs'", 5000);
    await showTab('ref');
    const unclosed = '@entry fn boot() -> i64 { return 1; }\nfn f() {\n    x(); /* open\n}\n@on_tick fn tick() {\n    cls(0);\n}\n';
    await ev("EP.App.editor().replaceAll(" + JSON.stringify(unclosed) + ", { notify: true, kind: 'cmd' })"); await wait("EP.App.editor().getValue() === " + JSON.stringify(unclosed), 5000);
    await ev("(function () { const ta = EP.App.editor().textarea, i = ta.value.indexOf('x()') + 1; ta.setSelectionRange(i, i); })()");
    await pressSel('#dx-n-rect .dx-act'); await wait("!document.querySelector('.dx-toast').hidden", 5000);
    const stUnclosed = await stackNow();
    check(stUnclosed[stUnclosed.length - 1] === 'docs' && (await editorText()) === unclosed && /line 3 opens a comment that never closes/.test((await text('.dx-toast:not([hidden])')) || ''), T('a comment that never closes is refused by name and the sheet stays open'));
    await shot('phone_insert_unclosed');
    const onHeader = '@entry fn boot() -> i64 { return 1; }\nfn snd(n: i64)\n{\n    cls(n);\n}\n@on_tick fn tick() {\n    cls(0);\n}\n';
    await ev("EP.App.editor().replaceAll(" + JSON.stringify(onHeader) + ", { notify: true, kind: 'cmd' })"); await wait("EP.App.editor().getValue() === " + JSON.stringify(onHeader), 5000);
    await showTab('guide'); await openPage('Declarations');
    check(await ev("(function () { const bs = Array.prototype.filter.call(document.querySelectorAll('.dx-doc .doc-code'), function (b) { return /fn add\\(a: i64, b: i64\\) -> i64/.test(b.textContent) && b.querySelector('.dx-act'); }); if (!bs[0]) return false; bs[0].setAttribute('data-probe', 'adddecl'); return true; })()"), T('the guide has a function example'));
    await ev("(function () { const ta = EP.App.editor().textarea, i = ta.value.indexOf('fn snd') + 3; ta.setSelectionRange(i, i); })()");
    await pressSel('[data-probe=adddecl] .dx-act'); await wait("!document.querySelector('.dx-toast').hidden", 5000);
    const stDecl = await stackNow();
    check(stDecl[stDecl.length - 1] === 'docs' && (await editorText()) === onHeader && /move the caret to an empty line between two declarations/.test((await text('.dx-toast:not([hidden])')) || ''), T('a declaration on an Allman header is refused with the line it needs'));
    await shot('phone_insert_declaration_refused');
    await ev("EP.App.phone.open('docs')"); await wait("EP.App.phone.stack().slice(-1)[0] === 'docs'", 5000);
    await showTab('ref');
    await ev("EP.App.editor().replaceAll(" + JSON.stringify(cart) + ", { notify: true, kind: 'cmd' })"); await wait("EP.App.editor().getValue() === " + JSON.stringify(cart), 5000);
    await ev("(function () { const ta = EP.App.editor().textarea, i = ta.value.indexOf('cls(0);') + 7; ta.setSelectionRange(i, i); })()");
    await pressSel('#dx-n-circ .dx-act'); await wait("EP.App.editor().getValue().indexOf('circ(x, y, r);') >= 0", 5000);
    await ev("document.getElementById('btnUndo').click()"); await wait("EP.App.editor().getValue() === " + JSON.stringify(cart), 5000);
    await ev("EP.App.phone.open('docs')"); await wait("EP.App.phone.stack().slice(-1)[0] === 'docs'", 5000);
    check((await count('.dx-toast:not([hidden])')) === 0, T('back in the Docs after an Insert, no stale message waits over the page'));
    await noPageScroll(T('after Insert'));
    const clash = 'fn other() {\n    let a: i64 = 1;\n    cls(1);\n}\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() {\n    cls(0);\n}\n';
    await ev("EP.App.editor().replaceAll(" + JSON.stringify(clash) + ", { notify: true, kind: 'cmd' })"); await wait("EP.App.editor().getValue() === " + JSON.stringify(clash), 5000);
    await showTab('guide'); await openPage('Types');
    check(await ev("(function () { const bs = Array.prototype.filter.call(document.querySelectorAll('.dx-doc .doc-code'), function (b) { return /let b: i64 = a;/.test(b.textContent) && b.querySelector('.dx-act'); }); if (!bs[0]) return false; bs[0].setAttribute('data-probe', 'clash'); return true; })()"), T('the guide has an example that declares a local'));
    await ev("(function () { const ta = EP.App.editor().textarea, i = ta.value.indexOf('cls(1)') + 2; ta.setSelectionRange(i, i); })()");
    await pressSel('[data-probe=clash] .dx-act'); await wait("!document.querySelector('.dx-toast').hidden", 5000);
    const noFit = await stackNow();
    check(noFit[noFit.length - 1] === 'docs' && /does not fit at the caret/.test((await text('.dx-toast:not([hidden])')) || '') && (await editorText()) === clash, T('an example that would not compile at the caret leaves the Docs open with the reason and the code as it was'));
    await shot('phone_insert_nofit');
    const twoFns = 'fn helper() { cls(1); }\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() {\n    cls(0);\n}\n';
    await ev("EP.App.editor().replaceAll(" + JSON.stringify(twoFns) + ", { notify: true, kind: 'cmd' })"); await wait("EP.App.editor().getValue() === " + JSON.stringify(twoFns), 5000);
    await showTab('ref');
    await ev("(function () { const ta = EP.App.editor().textarea, i = ta.value.indexOf('cls(1)') + 2; ta.setSelectionRange(i, i); })()");
    await pressSel('#dx-n-circ .dx-act'); await wait("EP.App.editor().getValue().indexOf('circ(x, y, r);') >= 0", 5000);
    check((await editorText()) === 'fn helper() { cls(1);\n    circ(x, y, r);\n}\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() {\n    cls(0);\n}\n', T('a caret in a one-line function keeps the call in that function: ' + (await editorText()).replace(/\n/g, '/')));
    await shot('phone_insert_oneline');
  });
  await section(T('editor'), async () => {
    await ev("EP.App.phone.closeAll()"); await wait("document.querySelectorAll('.ph-sheet.ph-open').length === 0", 5000);
    await ev("EP.App.editor().replaceAll('@entry fn entry() -> i64 { return 1; }\\n@on_tick fn tick() { cls(0); }\\n', { notify: true, kind: 'cmd' })");
    await ev("EP.App.phone.open('code')"); await wait("EP.App.phone.stack().slice(-1)[0] === 'code'", 5000);
    await ev("(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.setSelectionRange(ta.value.indexOf('cls') + 1, ta.value.indexOf('cls') + 1); })()");
    await key('F12', 'F12', 123); await wait("EP.App.phone.stack().slice(-1)[0] === 'docs' && document.getElementById('dx-n-cls') && document.getElementById('dx-n-cls').classList.contains('dx-hit')", 5000);
    await wait(BELOW_RAIL, 5000);
    const s = await stackNow();
    check(s[s.length - 1] === 'docs' && (await ev("document.getElementById('dx-n-cls') && document.getElementById('dx-n-cls').classList.contains('dx-hit')")), T('F12 on a native opens the Docs sheet on its entry'));
    check(await ev(BELOW_RAIL), T('the entry F12 opened is not hidden under the chip rail'));
    await noPageScroll(T('after F12'));
  });
  check(errs().length === before, T('no console errors' + (errs().length > before ? ': ' + errs().slice(before, before + 2).join(' | ') : '')));
}

async function failures(label) {
  const T = (x) => label + ' failures: ' + x;
  check(await boot(1280, 900, false), T('the page loads'));
  await section(T('load and render errors'), async () => {
    await ev(`(async function () {
      for (const f of ['ide_md.js', 'ide_docs_data.js']) await new Promise(function (ok, no) { const s = document.createElement('script'); s.src = f; s.onload = ok; s.onerror = no; document.head.appendChild(s); });
      EP.DOCS.version = 'stale'; EP.DocsUI = { create: function () { throw new Error('first build fails'); } };
    })()`);
    await ev(tool('docs'));
    check(await wait("/could not be shown/.test(document.getElementById('docsStatus').textContent)", 10000), T('a build that throws says so in the panel'));
    check(await ev("!document.getElementById('docsKeys').hidden && parseFloat(getComputedStyle(document.getElementById('docsKeys')).paddingLeft) >= 10"), T('the plain Keys table shows, padded like the status line'));
    await ev(tool('code'));
    await ev("window.__pages = EP.DOCS.pages; EP.DOCS.pages = []; delete EP.DocsUI; document.getElementById('apiPanel').open = true");
    check(await wait("/The guide has no pages/.test(document.getElementById('docsStatus').textContent)", 10000), T('a guide with no pages says so in the panel'));
    check(await ev("document.getElementById('logList') ? /docs: The guide has no pages/.test(document.getElementById('logList').textContent) : true"), T('and in the Log'));
    await ev("EP.DOCS.pages = window.__pages; EP.Md.stamp0 = EP.Md.stamp; EP.Md.stamp = function () { throw new Error('mid build'); }; document.getElementById('apiPanel').open = false; document.getElementById('apiPanel').open = true");
    check(await wait("/mid build/.test(document.getElementById('docsStatus').textContent)", 10000), T('a build that fails half way says so'));
    check((await count('.dx')) === 0 && await ev("!document.getElementById('docsKeys').hidden"), T('a failed build removes its half-built interface'));
    await ev("EP.Md.stamp = EP.Md.stamp0; delete EP.DocsUI; document.getElementById('apiPanel').open = false; document.getElementById('apiPanel').open = true");
    check(await wait("document.querySelector('#docsRoot .dx-main')", 15000), T('opening the panel again builds it'));
    check((await count('.dx')) === 1 && (await count('#dxSearch')) === 1 && await ev("document.getElementById('docsKeys').hidden"), T('one interface, and the plain Keys table is hidden again'));
    check((await count('.dx .doc-stale')) === 1, T('a guide that does not match its version stamp says so'));
    await ev("window.__lex = EP.Lex.lexBlock; EP.Lex.lexBlock = function () { throw new Error('page boom'); }");
    await showTab('guide'); await openPage('Fibonacci'); await wait("/could not be shown/.test((document.querySelector('.dx-view .doc-status') || {}).textContent || '')", 5000);
    check(/could not be shown/.test((await text('.dx-view .doc-status')) || '') && (await count('.dx-prow')) === await nPages(), T('a page that throws says so and the navigation stays'));
    check(await ev("document.getElementById('logList') ? /docs: 30-examples\\/10-fibonacci.md: page boom/.test(document.getElementById('logList').textContent) : /page boom/.test(document.body.textContent)"), T('the failure is written to the Log'));
    await ev("EP.Lex.lexBlock = window.__lex");
    await openPage('Types'); await wait("(document.querySelector('.dx-doc h2') || {}).textContent === 'Types'", 5000);
    check((await text('.dx-doc h2')) === 'Types', T('the next page shows normally'));
  });
}

async function runModule(label, hash) {
  URL0 = BASE + hash;
  console.log('== ' + label + ' (load ' + load() + ')');
  await desktop(label);
  await failures(label);
  await phone(label);
}

try {
  await g.send('Network.enable');
  await g.send('Page.addScriptToEvaluateOnNewDocument', { source: "try { Object.defineProperty(navigator, 'clipboard', { configurable: true, value: { writeText: function () { return Promise.resolve(); } } }); } catch (e) {}" });
  await runModule('wasm', '');
  if (!process.env.ONLYEH) await runModule('wasm2js', '#js');
} finally {
  g.close();
  srv.close();
  await stopShell();
}
console.log('docs_check: ' + (checks - fails) + ' of ' + checks + ' checks passed, load ' + load());
if (fails) { console.log('docs_check: FAIL'); process.exit(1); }
console.log('docs_check: PASS');
