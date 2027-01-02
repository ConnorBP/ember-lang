// node files_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP and checks
// the files of a cart: tab strip, file list, per-file diagnostics, storage, the hung-compile guard, Revert file and Revert cart.
//   HS=/path/to/chrome-headless-shell OUT=/some/dir [PORT=9561 DBG=9563] [SHOTS=/dir for the two pictures] node tools/page_check/files_check.mjs [repo_root]
// It starts its own node http server on PORT and a headless shell with remote debugging port DBG, keeps the shell's profile in
// OUT/.profile, prints one line per check (ok / FAIL) and exits 1 on a failure. Never the user's browser, never ports 8765-8768.
// Both modules run (the wasm EH one, then wasm2js under #js; ONLYEH=1 for the first only). Sections: strip (one file looks as before), make (a second file, imported), break (error badge on the
// tab, status counts, the Log link and the jump), trap (a trap never switches tabs; its link opens the file), rename (the import
// offer, the undo history follows), reload (tabs, active tab, caret), delete (with a confirm), revert (file and cart, the kept
// project is offered back), stuck (a hung two-file project is set aside and restored), older-stuck (an older two-file stuck draft a newer hang sets aside: held on Restore, its hung tag kept through Revert cart, an edit of it compiles it and the stuck copy stays), full (storage nearly full: a rename, the set-aside and the set-aside of an unreadable list are refused, nothing is deleted), full restore (a stuck restore whose backup does not fit changes nothing), crlf (a saved draft with CR reaches the compiler as stored), shipped (hello, last_ember, homefire, warmlings: one tab, no file keys, the bytes of the committed bundle), split (HOMEFIRE and LAST EMBER open as several files: the list, every file opens, an edit in a part hot-swaps and stores that part only, an error maps to its part and line, Revert file and Revert cart, main edited alone, an older one-file draft), shots (1280x900 and 980x800).
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { launch, sleep, endBrowser } from '../display/gl/cdp.mjs';
import { makePress } from './press.mjs';
import CT from '../../console/tests/cart_text.cjs';
import { openGame, tool } from './person.mjs';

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

const NS = 'ember-pocket:v1:';
const UTIL_OK = 'fn helper() {\n  color(9); rect(0, 100, 20, 10);\n}\n';
const UTIL_BAD = 'fn helper( {\n}\n';
const UTIL_TRAP = 'fn helper() {\n  let z: i64 = 0;\n  let a: i64 = 1 / z;\n}\n';
const mainWith = (orig, extra) => 'import "' + (extra || 'util.ember') + '";\n' + orig.replace('    cls(1);', '    cls(1);\n    helper();');

const g = await launch(path.join(OUT, '.profile'), DBG);
const ev = (e) => g.ev(e);
const evj = async (e) => JSON.parse(await g.ev('JSON.stringify(' + e + ')'));
const wait = async (expr, ms = 8000) => { const end = Date.now() + ms; while (Date.now() < end) { try { if (await ev('!!(' + expr + ')')) return true; } catch (e) { /* loading */ } await sleep(25); } return false; };
// one press on a thing that lies still, proved to have arrived (press.mjs); a press that is lost fails the check, it is never given again
const pressEl = makePress(g, { touch: () => false });
// a thing of the Log or of the row of files: its tab first, when another one is open
const tabOf = async (sel) => { const t = /^#logList/.test(sel) ? 'log' : /^#fileTabs/.test(sel) ? 'code' : ''; if (t && !(await ev(`document.getElementById('${t}Panel').open`))) await ev(tool(t)); };
const clickSel = async (sel, nth = 0) => { await tabOf(sel); return pressEl(`document.querySelectorAll(${JSON.stringify(sel)})[${nth}]`, sel + (nth ? ' (' + nth + ')' : '')); };
const byText = (sel, text) => `Array.prototype.filter.call(document.querySelectorAll(${JSON.stringify(sel)}), function (b) { return b.textContent === ${JSON.stringify(text)}; })[0]`;
const clickText = async (sel, text) => {
  await tabOf(sel);
  try { await pressEl(byText(sel, text), sel + ' with text ' + text); }
  catch (e) { throw new Error(e.message + ' (there: ' + (await ev(`Array.prototype.map.call(document.querySelectorAll(${JSON.stringify(sel)}), function (b) { return b.textContent; }).join('|')`)).slice(0, 200) + ')'); }
};
const clickThen = async (sel, text, done) => { await clickText(sel, text); return wait(done, 10000); };
const insert = async (t) => { await g.send('Input.insertText', { text: t }); await sleep(60); };
const key = async (name, code, vk) => {
  const base = { key: name, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk };
  await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'rawKeyDown' }, base)); await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'keyUp' }, base)); await sleep(80);
};
const tabs = () => evj(`Array.prototype.map.call(document.querySelectorAll('#fileTabs .ft-tab'), function (t) { return { name: t.querySelector('.ft-label').textContent, active: t.classList.contains('active'), err: (t.querySelector('.ft-err') || {}).textContent || '', trap: !!t.querySelector('.ft-trap'), dot: !!t.querySelector('.ft-dot'), close: !!t.querySelector('.ft-close') }; })`);
const activeName = async () => (await tabs()).filter((t) => t.active).map((t) => t.name)[0];
const names = async () => (await tabs()).map((t) => t.name);
// (who:<cart>, the record of who wrote a text last (two_windows.js), goes with every draft and is left out here)
const keys = () => evj(`Object.keys(localStorage).filter(function (k) { return k.indexOf(${JSON.stringify(NS)}) === 0 && k.indexOf('prefs') < 0 && k.indexOf('saves') < 0 && k.indexOf(${JSON.stringify(NS + 'who:')}) !== 0; }).map(function (k) { return k.slice(${NS.length}); }).sort()`);
const text = () => ev('EP.App.editor().getValue()');
const status = () => ev("document.getElementById('statusText').textContent");
const chip = () => ev("document.getElementById('statusChip').dataset.state");
const flush = () => ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
const loadCount = () => ev(`(function () { var M = EP.App.M; if (!M) return 0; if (!M.__w3Wrapped) { var orig = M._ec_load; M.__w3Loads = 0; M.__w3Wrapped = true; M._ec_load = function () { M.__w3Loads++; return orig.apply(this, arguments); }; } return M.__w3Loads; })()`);
const waitLoad = async (before, ms = 5000) => { await wait(`!!(EP.App.M && EP.App.M.__w3Loads > ${before})`, ms); await flush(); };
let lastLoad = 0;
const selectAllAndType = async (t) => { await tabOf('#fileTabs'); lastLoad = await loadCount(); await ev('(function () { const e = EP.App.editor(); e.focus(); e.selectAll(); })()'); await insert(t); };
// Waits for the 450ms edit debounce and compile (_ec_load) after selectAllAndType.
const settle = async () => { await waitLoad(lastLoad); };
const openList = async () => { if (!(await ev("!!document.querySelector('#fileTabs .ft-list:not([hidden])')"))) { await clickSel('#fileTabs .ft-files'); await wait("!!document.querySelector('#fileTabs .ft-list:not([hidden])')", 5000); } };
const closeList = async () => { if (await ev("!!document.querySelector('#fileTabs .ft-list:not([hidden])')")) { await key('Escape', 'Escape', 27); await wait("!document.querySelector('#fileTabs .ft-list:not([hidden])')", 5000); } };
const waitActive = (name, ms = 8000) => wait(`Array.prototype.some.call(document.querySelectorAll('#fileTabs .ft-tab.active .ft-label'), function (e) { return e.textContent === ${JSON.stringify(name)}; })`, ms);
const waitConfirm = (shown, ms = 5000) => wait(shown ? "document.querySelector('.dlg-ask')" : "!document.querySelector('.dlg-ask')", ms);
// "Put the original back" in the menu of the three dots; its question offers the file on screen, the whole game, or both
const openRevert = async () => { await clickSel('#btnMore'); await clickSel('#btnRevert'); };
const QUESTION = `{ text: document.querySelector('.dlg-ask .dlg-text').textContent, file: (document.querySelector('.dlg-ask [data-value=file]') || {}).textContent || '', game: !!document.querySelector('.dlg-ask [data-value=game]') }`;
const logLinks = () => evj(`Array.prototype.map.call(document.querySelectorAll('#logList button.link'), function (b) { return b.textContent; })`);
// the game that is open is only shown again by the Open panel: to have it begin anew one goes by way of the start menu
const pickCart = async (id) => { if ((await ev('EP.App.state.cartId')) === id) { await ev(openGame('launcher')); await wait("EP.App.state.cartId === 'launcher' && EP.App.state.loaded", 90000); } await ev(openGame(id)); await wait(`EP.App.state.cartId === ${JSON.stringify(id)} && EP.App.state.loaded`, 90000); };
const errs = () => g.logs().filter((l) => /^(error|EXC)/.test(l));
const sect = async (name, fn) => { try { await fn(); } catch (e) { check(false, name + ' threw ' + String(e && e.message).slice(0, 300)); } };
const shot = async (name) => { const r = await g.send('Page.captureScreenshot', { format: 'png' }); fs.writeFileSync(path.join(SHOTS, name + '.png'), Buffer.from(r.result.data, 'base64')); };

// a fragment-only navigation does not reload, so every load goes through a blank page first
// a reload comes back to the cart the page had open (the page keeps it in its prefs): the page boots the launcher unless ?cart= names a cart
const reload = async () => {
  let open = null; try { open = await ev(`(function () { try { return JSON.parse(localStorage.getItem(${JSON.stringify(NS)} + 'prefs') || '{}').cart || null; } catch (e) { return null; } })()`); } catch (e) { open = null; }
  await g.nav('about:blank');
  const u = new URL(URL0); if (typeof open === 'string' && open && open !== 'launcher') u.searchParams.set('cart', open);
  await g.nav(u.toString());
};
const fillStorage = (freeChars) => ev(`(function () {
  const filler = []; let n = 0;
  [100000, 10000, 1000].forEach(function (size) {
    for (;;) { const k = 'zfill:' + n++; try { localStorage.setItem(k, 'x'.repeat(size)); } catch (e) { break; } if (size === 1000) filler.push(k); }
  });
  filler.slice(-Math.ceil(${freeChars} / 1000)).forEach(function (k) { localStorage.removeItem(k); });
  return filler.length; })()`);
const unfillStorage = () => ev(`Object.keys(localStorage).filter(function (k) { return k.indexOf('zfill:') === 0; }).forEach(function (k) { localStorage.removeItem(k); })`);
const stageHung = (files, active) => ev(`(function () { const f = ${JSON.stringify(files)}, b = EP.CartFiles.bundleOf({ id: 'hello', entry: 'main.ember', files: f }), bytes = new TextEncoder().encode(b.text), ns = ${JSON.stringify(NS)};
  const order = Object.keys(f); localStorage.setItem(ns + 'draft:hello', f['main.ember']);
  order.forEach(function (p) { if (p !== 'main.ember') localStorage.setItem(ns + 'fdraft:hello:' + p, f[p]); });
  localStorage.setItem(ns + 'files:hello', JSON.stringify({ v: 1, entry: 'main.ember', files: order, tabs: order, active: ${JSON.stringify(active)}, view: {} }));
  localStorage.setItem(ns + 'compiling', JSON.stringify({ cart: 'hello', len: bytes.length, hash: EP.App.fnv1a(bytes) })); })()`);
const wipeKeys = () => ev(`(function () { const ns = ${JSON.stringify(NS)}; Object.keys(localStorage).filter(function (k) { return k.indexOf(ns) === 0 && k.indexOf('prefs') < 0 && k.indexOf('saves') < 0; }).forEach(function (k) { localStorage.removeItem(k); }); })()`);

// the page is left first: one that is still open writes its tabs to storage on its way out
const wipeAndReload = async () => { await g.nav('http://127.0.0.1:' + PORT + '/web/console/README.md'); await wipeKeys(); await g.nav(URL0); };

async function runModule(tag, hash) {
  console.log('== ' + tag);
  URL0 = BASE + '?cart=hello' + hash;   // the page boots the launcher unless ?cart= names a cart
  await g.send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  await reload();
  check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), tag + ' boot: the console loads (load ' + load() + ')');
  check((await ev('EP.App.state.usingJS')) === !!hash, tag + ' boot: the expected module runs');
  await wipeAndReload();
  check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), tag + ' boot: loads again with clean storage');
  await pickCart('hello');
  const orig = await text();

  await sect('strip', async () => {
    const t = await tabs();
    check(t.length === 1 && t[0].name === 'main.ember' && t[0].active && !t[0].close && !t[0].err && !t[0].dot, 'strip: a one-file cart shows one active tab, main.ember, with no close, badge or changed dot ' + JSON.stringify(t));
    check((await ev("document.querySelector('#fileTabs .ft-files').textContent")) === 'Files (1)', 'strip: the Files button is at the right end and counts the files');
    check(await ev("(function () { const s = document.querySelector('#fileTabs .ft-scroll').getBoundingClientRect(), f = document.querySelector('#fileTabs .ft-files').getBoundingClientRect(), e = document.getElementById('editorWrap').getBoundingClientRect(); return f.left >= s.right - 1 && s.bottom <= e.top + 1; })()"), 'strip: the tabs sit above the editor, the Files button to the right of them');
    check((await keys()).length === 0, 'strip: a cart nobody edited has no storage keys ' + JSON.stringify(await keys()));
    await openList();
    const rows = await evj(`Array.prototype.map.call(document.querySelectorAll('#fileTabs .ft-row'), function (r) { return { name: r.querySelector('.ft-pick').textContent, acts: Array.prototype.map.call(r.querySelectorAll('.ft-act'), function (a) { return a.textContent; }), tags: Array.prototype.map.call(r.querySelectorAll('.ft-tag'), function (a) { return a.textContent; }) }; })`);
    check(rows.length === 1 && rows[0].acts.join() === 'Duplicate' && rows[0].tags.join() === 'entry', 'strip: the entry is marked and cannot be renamed or deleted ' + JSON.stringify(rows));
    await closeList();
    await selectAllAndType(orig + '\n// edited\n'); await settle();
    check((await tabs())[0].dot, 'strip: an edited entry shows the changed dot');
    check((await keys()).join() === 'draft:hello', 'strip: an edited one-file cart writes only draft:hello ' + JSON.stringify(await keys()));
    await selectAllAndType(orig); await settle();
    check(!(await tabs())[0].dot, 'strip: back to the original, the dot goes');
  });

  await sect('make', async () => {
    await openList(); await clickText('#fileTabs .ft-new', 'New file'); await wait("!!document.querySelector('#fileTabs .ft-input')", 5000);
    await insert('Bad Name'); await key('Enter', 'Enter', 13); await wait("!!document.querySelector('#fileTabs .ft-msg')", 5000);
    const msg = await ev("(document.querySelector('#fileTabs .ft-msg') || {}).textContent || ''");
    check(/lowercase/.test(msg) && (await names()).length === 1, 'make: a name with a space or capitals is refused with a reason (' + msg.slice(0, 60) + ')');
    await ev("document.querySelector('#fileTabs .ft-input').select()");
    await insert('util'); await key('Enter', 'Enter', 13); await waitActive('util.ember');
    check(JSON.stringify(await names()) === '["main.ember","util.ember"]' && (await activeName()) === 'util.ember', 'make: New file "util" adds util.ember as the active tab ' + JSON.stringify(await names()));
    check(await ev("EP.App.editor().getValue().indexOf('util.ember') >= 0 && document.querySelectorAll('#fileTabs .ft-close').length === 1"), 'make: the new file has a starting comment; only the active tab has a close x');
    const k = await keys();
    check(k.join() === 'files:hello,fdraft:hello:util.ember'.split(',').sort().join(), 'make: storage has the manifest and the file text ' + JSON.stringify(k));
    await selectAllAndType(UTIL_OK); await settle();
    await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
    check((await activeName()) === 'main.ember' && (await text()) === orig, 'make: a click on the main.ember tab shows it');
    check(await ev("document.querySelector('#fileTabs .ft-tab.unused .ft-label').textContent") === 'util.ember', 'make: util.ember is dimmed while nothing imports it');
    await openList();
    check((await evj(`Array.prototype.map.call(document.querySelectorAll('#fileTabs .ft-tag'), function (t) { return t.textContent; })`)).indexOf('not imported') >= 0, 'make: the file list says "not imported"');
    await closeList();
    await selectAllAndType(mainWith(orig)); await settle();
    check(await wait("EP.App.state.loaded && EP.App.state.errCount === 0", 5000) && (await chip()) === 'LIVE', 'make: main.ember imports util.ember and the cart is LIVE (' + await status() + ')');
    check((await ev("document.querySelectorAll('#fileTabs .ft-tab.unused').length")) === 0, 'make: once imported, util.ember is no longer dimmed');
    check(await ev('(function () { const M = EP.App.M; return M._ec_stat(10) > 0; })()'), 'make: a build is installed');
  });

  await sect('break', async () => {
    await clickText('#fileTabs .ft-label', 'util.ember'); await waitActive('util.ember');
    await selectAllAndType(UTIL_BAD); await settle();
    const t = await tabs();
    check(t.find((x) => x.name === 'util.ember').err === '1' && t.find((x) => x.name === 'main.ember').err === '', 'break: the util.ember tab has an error badge, main.ember has none ' + JSON.stringify(t.map((x) => x.name + ':' + x.err)));
    check(/^util\.ember, line \d+: /.test(await status()) && (await chip()) === 'ERRORS', 'break: the status says the first error and names its file (' + await status() + ')');
    await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
    check(await ev("EP.App.editor().getValue().indexOf('helper(') >= 0 && !document.querySelector('.ed-squiggle')"), 'break: the other file shows no squiggle while util.ember holds the error');
    await ev(tool('log')); await wait("document.querySelectorAll('#logList button.link').length > 0", 5000);
    const links = await logLinks();
    check(links.some((l) => /^util\.ember:\d+$/.test(l)), 'break: the Log error carries the file: ' + JSON.stringify(links.filter((l) => /ember/.test(l))));
    await clickText('#logList button.link', links.filter((l) => /^util\.ember:/.test(l))[0]); await waitActive('util.ember');
    const caretLine = await ev("(function () { const e = EP.App.editor(), v = e.getValue(), o = e.getView().start; return v.slice(0, o).split('\\n').length; })()");
    check((await activeName()) === 'util.ember' && caretLine === 1 && await ev("!!document.querySelector('.ed-squiggle, .ed-hl .err')"), 'break: a click on the link opens util.ember with the caret on the error line (' + caretLine + ')');
    await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
    const goodMain = await text();
    await selectAllAndType(goodMain.replace('helper();', 'helper( ;')); await settle();
    check(/2 errors in 2 files/.test(await status()) && (await tabs()).every((x) => x.err === '1'), 'break: errors in two files are counted across files (' + await status() + ')');
    await selectAllAndType(goodMain); await clickText('#fileTabs .ft-label', 'util.ember'); await waitActive('util.ember');
    await selectAllAndType(UTIL_OK); await settle();
    check((await chip()) === 'LIVE' && (await tabs()).every((x) => !x.err), 'break: fixed, the badge goes and the cart is LIVE');
    const imp = mainWith(orig, 'gone.ember');
    await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
    await selectAllAndType(imp); await wait("/no such file/.test(document.getElementById('logList').textContent)", 5000); await flush();
    const t2 = await tabs();
    check(t2.find((x) => x.name === 'main.ember').err === '1' && /no such file/.test(await ev("document.getElementById('logList').textContent")), 'break: an import of a file that is not there is an error on the import line of main.ember');
    check(await ev("(function () { const e = EP.App.editor(), o = e.getView().start; return !!document.querySelector('.ed-squiggle, .ed-hl .err'); })()"), 'break: the squiggle shows on main.ember');
    await selectAllAndType(mainWith(orig)); await settle();
    check((await chip()) === 'LIVE', 'break: main.ember fixed, LIVE again');
  });

  await sect('trap', async () => {
    await clickText('#fileTabs .ft-label', 'util.ember'); await waitActive('util.ember');
    await selectAllAndType(UTIL_TRAP); await settle();
    await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
    check(await wait("EP.App.state.trapped", 5000), 'trap: the division by zero in util.ember traps the running cart');
    const t = await tabs();
    check((await activeName()) === 'main.ember', 'trap: a trap never switches tabs by itself');
    check(t.find((x) => x.name === 'util.ember').trap && !t.find((x) => x.name === 'main.ember').trap, 'trap: util.ember carries the trap mark ' + JSON.stringify(t.map((x) => x.name + ':' + x.trap)));
    const tl = await ev("document.getElementById('trapLine').textContent");
    check(/^util\.ember:\d+$/.test(tl), 'trap: the overlay names the file and line (' + tl + ')');
    check(await ev("!document.querySelector('.ed-tint-trap')"), 'trap: main.ember shows no trap line');
    await clickSel('#trapLine'); await waitActive('util.ember');
    check((await activeName()) === 'util.ember' && await ev("!!document.querySelector('.ed-tint-trap')"), 'trap: the line link opens util.ember with the trap marked');
    await selectAllAndType(UTIL_OK); await settle();
    check(await wait("!EP.App.state.trapped && EP.App.state.loaded", 5000), 'trap: fixed, the trap clears');
  });

  await sect('rename', async () => {
    await clickText('#fileTabs .ft-label', 'util.ember'); await waitActive('util.ember');
    check(await ev('EP.App.editor().canUndo()'), 'rename: util.ember has undo history before the rename');
    await openList();
    await clickText('#fileTabs .ft-act', 'Rename'); await wait("!!document.querySelector('#fileTabs .ft-input')", 5000);
    await ev("document.querySelector('#fileTabs .ft-input').select()");
    await insert('lib'); await key('Enter', 'Enter', 13); await wait("!!document.querySelector('#fileTabs .ft-ask')", 5000);
    const ask = await ev("(document.querySelector('#fileTabs .ft-ask') || {}).textContent || ''");
    check(/1 import line in main\.ember/.test(ask), 'rename: the list offers to update the import line (' + ask.slice(0, 90) + ')');
    await clickText('#fileTabs .ft-ask button', 'Update'); await wait("!document.querySelector('#fileTabs .ft-ask')", 5000); await flush();
    check(JSON.stringify(await names()) === '["main.ember","lib.ember"]' && (await activeName()) === 'lib.ember', 'rename: the tab is now lib.ember ' + JSON.stringify(await names()));
    await closeList();
    check(await ev('EP.App.editor().canUndo()'), 'rename: the undo history moved with the file');
    await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
    const m = await text();
    check(m.indexOf('import "lib.ember";') === 0 && m.indexOf('util.ember') < 0, 'rename: main.ember now imports lib.ember');
    check(await ev('EP.App.editor().canUndo()'), 'rename: the import edit is an undo step in main.ember');
    check((await chip()) === 'LIVE' && !(await tabs()).some((x) => x.err), 'rename: the cart is LIVE');
    check((await keys()).join() === ['files:hello', 'fdraft:hello:lib.ember', 'draft:hello'].sort().join(), 'rename: storage follows (' + JSON.stringify(await keys()) + ')');
    await openList();
    await clickText('#fileTabs .ft-act', 'Rename'); await wait("!!document.querySelector('#fileTabs .ft-input')", 5000);
    await ev("document.querySelector('#fileTabs .ft-input').select()");
    await insert('lib'); await key('Enter', 'Enter', 13); await wait("!document.querySelector('#fileTabs .ft-input')", 5000);
    await closeList();
    await openList(); await clickText('#fileTabs .ft-act', 'Rename'); await wait("!!document.querySelector('#fileTabs .ft-input')", 5000);
    await ev("document.querySelector('#fileTabs .ft-input').select()");
    await insert('main'); await key('Enter', 'Enter', 13); await wait("!!document.querySelector('#fileTabs .ft-msg')", 5000);
    check(/already exists/.test(await ev("(document.querySelector('#fileTabs .ft-msg') || {}).textContent || ''")), 'rename: a name that is taken is refused');
    await closeList();
  });

  await sect('reload', async () => {
    await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
    await ev("EP.App.editor().jumpTo(5, 4)");
    const mainCaret = await ev('EP.App.editor().getView().start');
    await clickText('#fileTabs .ft-label', 'lib.ember'); await waitActive('lib.ember');
    await ev("EP.App.editor().jumpTo(2, 6)");
    const libCaret = await ev('EP.App.editor().getView().start');
    await wait(`(function () { try { var m = JSON.parse(localStorage.getItem(${JSON.stringify(NS + 'files:hello')}) || '{}'); return !!(m.view && m.view['lib.ember'] && m.view['lib.ember'].sel && m.view['lib.ember'].sel[0] === ${libCaret}); } catch (e) { return false; } })()`, 5000);
    await reload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'reload: the page loads again');
    await wait("document.querySelectorAll('#fileTabs .ft-tab').length === 2", 10000);
    check(JSON.stringify(await names()) === '["main.ember","lib.ember"]' && (await activeName()) === 'lib.ember', 'reload: the tabs and the active tab come back ' + JSON.stringify(await tabs()));
    check((await ev('EP.App.editor().getView().start')) === libCaret, 'reload: the caret of the active file is where it was (' + libCaret + ')');
    await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
    check((await ev('EP.App.editor().getView().start')) === mainCaret, 'reload: the other file keeps its caret too (' + mainCaret + ')');
    check((await chip()) === 'LIVE', 'reload: LIVE with both files');
  });

  await sect('delete', async () => {
    await openList(); await clickText('#fileTabs .ft-new', 'New file'); await wait("!!document.querySelector('#fileTabs .ft-input')", 5000);
    await insert('extra'); await key('Enter', 'Enter', 13); await waitActive('extra.ember');
    check((await names()).length === 3 && (await activeName()) === 'extra.ember', 'delete: a third file, extra.ember');
    await openList();
    const rows = await evj(`Array.prototype.map.call(document.querySelectorAll('#fileTabs .ft-row'), function (r) { return [r.querySelector('.ft-pick').textContent, r.querySelectorAll('.ft-act').length]; })`);
    check(JSON.stringify(rows) === '[["main.ember",1],["lib.ember",3],["extra.ember",3]]', 'delete: only the files other than the entry can be renamed or deleted ' + JSON.stringify(rows));
    const delBtn = `Array.prototype.filter.call(document.querySelectorAll('#fileTabs .ft-act'), function (b) { return b.getAttribute('aria-label') === 'Delete extra.ember'; })[0]`;
    await pressEl(delBtn, 'Delete extra.ember'); await wait("!!document.querySelector('#fileTabs .ft-ask')", 5000);
    check(/Delete extra\.ember\?/.test(await ev("(document.querySelector('#fileTabs .ft-ask') || {}).textContent || ''")), 'delete: a confirm asks first');
    await clickText('#fileTabs .ft-ask button', 'Cancel'); await wait("!document.querySelector('#fileTabs .ft-ask')", 5000);
    check((await names()).length === 3, 'delete: Cancel keeps the file');
    await clickSel('#fileTabs .ft-act[aria-label="Delete extra.ember"]'); await wait("!!document.querySelector('#fileTabs .ft-ask')", 5000);
    await clickText('#fileTabs .ft-ask button', 'Delete'); await wait("!document.querySelector('#fileTabs .ft-ask')", 5000); await flush();
    check(JSON.stringify(await names()) === '["main.ember","lib.ember"]' && (await activeName()) !== 'extra.ember', 'delete: the file and its tab are gone; another tab is active ' + JSON.stringify(await names()));
    check(!(await keys()).some((k) => /extra/.test(k)), 'delete: its storage key is gone ' + JSON.stringify(await keys()));
    await closeList();
    await openList(); await clickSel('#fileTabs .ft-act[aria-label="Duplicate lib.ember"]'); await waitActive('lib-copy.ember');
    check(JSON.stringify(await names()) === '["main.ember","lib.ember","lib-copy.ember"]' && (await activeName()) === 'lib-copy.ember', 'delete: Duplicate makes lib-copy.ember and opens it ' + JSON.stringify(await names()));
    check((await text()) === (await ev('(function () { return EP.App.session().texts["lib.ember"]; })()')), 'delete: the copy has the same text');
    await closeList();
    await clickSel('#fileTabs .ft-close'); await wait("document.querySelectorAll('#fileTabs .ft-tab').length === 2", 5000);
    check(JSON.stringify(await names()) === '["main.ember","lib.ember","lib-copy.ember"]'.replace(',"lib-copy.ember"', '') && (await activeName()) !== undefined, 'delete: the close x closes the tab only; the file stays in the list');
    await openList();
    check((await ev("document.querySelectorAll('#fileTabs .ft-row').length")) === 3, 'delete: the closed file is still listed');
    await closeList();
  });

  await sect('revert', async () => {
    await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
    await openRevert(); await waitConfirm(true);
    const pop = await evj(QUESTION);
    check(pop.file === 'Only main.ember' && pop.game, 'revert: with several files the pop offers Revert file and Revert cart ' + JSON.stringify(pop));
    await clickSel('.dlg-ask [data-value=file]'); await waitConfirm(false); await flush();
    check((await text()) === orig && (await names()).length >= 2, 'revert: Revert file puts main.ember back and keeps the other files');
    check((await keys()).indexOf('draft:hello') < 0, 'revert: the entry draft is gone while it equals the original');
    await selectAllAndType(mainWith(orig, 'lib.ember')); await settle();
    await clickText('#fileTabs .ft-label', 'lib.ember'); await waitActive('lib.ember');
    await openRevert(); await waitConfirm(true);
    const pop2 = await evj(QUESTION);
    check(!pop2.file && pop2.game, 'revert: on a file with no original only Revert cart is offered');
    await ev(`(${byText('#fileTabs .ft-label', 'main.ember')}).click()`); await waitActive('main.ember');   // the question covers the strip, so no pointer click
    check((await activeName()) === 'main.ember' && await ev("!document.querySelector('.dlg-ask')"), 'revert: switching tabs closes the question, which was about the other file');
    await ev(`(${byText('#fileTabs .ft-label', 'lib.ember')}).click()`); await waitActive('lib.ember');
    await openRevert(); await waitConfirm(true);
    await clickSel('.dlg-ask [data-value=game]'); await waitConfirm(false); await flush();
    check(JSON.stringify(await names()) === '["main.ember"]' && (await text()) === orig, 'revert: Revert cart is the original one-file cart');
    const k = await keys();
    check(k.join() === 'prev:hello:cart', 'revert: the project it replaced is kept, nothing else is left ' + JSON.stringify(k));
    await ev(tool('log')); await wait("document.querySelectorAll('#logList button.link').length > 0", 5000);
    check((await logLinks()).indexOf('Restore the project') >= 0, 'revert: the Log offers the project back');
    await clickText('#logList button.link', 'Restore the project'); await flush();
    check(JSON.stringify(await names()) === '["main.ember","lib.ember","lib-copy.ember"]' && (await text()).indexOf('import "lib.ember";') === 0, 'revert: Restore the project brings the files back ' + JSON.stringify(await names()));
    check((await chip()) === 'LIVE', 'revert: and the cart runs');
    check((await keys()).indexOf('prev:hello:cart') < 0, 'revert: the project Restore replaced was the plain original, which is not kept (the cart has it)');
    const newFile = async (name, body) => {
      await openList(); await clickText('#fileTabs .ft-new', 'New file'); await wait("!!document.querySelector('#fileTabs .ft-input')", 5000);
      await insert(name); await key('Enter', 'Enter', 13); await waitActive(name + '.ember');
      await selectAllAndType(body); await settle();
    };
    const revertCart = async () => { await openRevert(); await waitConfirm(true); await clickSel('.dlg-ask [data-value=game]'); await waitConfirm(false); await flush(); };
    const stored = () => ev(`Object.keys(localStorage).map(function (k) { return k + '=' + localStorage.getItem(k); }).join('\\n')`);
    await revertCart();
    check((await keys()).join() === 'prev:hello:cart', 'revert: the first Revert cart keeps the three-file project ' + JSON.stringify(await keys()));
    await newFile('keepme', '// P1 PRECIOUS TEXT\n');
    await openRevert(); await waitConfirm(true);
    check(/has no original/.test(await ev("document.querySelector('.dlg-ask .dlg-text').textContent")), 'revert: keepme.ember has no original, so only Revert cart is asked');
    await clickSel('.dlg-ask [data-value=game]'); await waitConfirm(false); await flush();
    const two = await keys();
    const all = await stored();
    check(two.join() === 'prev:hello:cart,prev:hello:cart.2' && /P1 PRECIOUS TEXT/.test(all) && /lib-copy\.ember/.test(all), 'revert: a second Revert cart keeps both projects, the first one is not overwritten ' + JSON.stringify(two));
    const links = await logLinks();
    check(links.filter((l) => l === 'Restore the project').length >= 2, 'revert: the Log offers each kept project');
    await clickSel('#logList button.link', links.lastIndexOf('Restore the project')); await flush();
    check(JSON.stringify(await names()) === '["main.ember","lib.ember","lib-copy.ember"]', 'revert: the older kept project comes back as it was ' + JSON.stringify(await names()));
    check((await keys()).filter((k) => /^prev:/.test(k)).join() === 'prev:hello:cart' && /P1 PRECIOUS TEXT/.test(await stored()), 'revert: the other kept project is still there (what it replaced was the plain original) ' + JSON.stringify(await keys()));
    await revertCart();
    check((await keys()).filter((k) => /^prev:/.test(k)).join() === 'prev:hello:cart,prev:hello:cart.2' && /P1 PRECIOUS TEXT/.test(await stored()) && /lib-copy\.ember/.test(await stored()), 'revert: Revert cart again keeps both ' + JSON.stringify(await keys()));
  });

  await sect('stuck', async () => {
    await pickCart('hello');
    await ev(`Object.keys(localStorage).filter(function (k) { return /prev:/.test(k); }).forEach(function (k) { localStorage.removeItem(k); })`);
    const files = { 'main.ember': mainWith(orig, 'lib.ember'), 'lib.ember': UTIL_OK };
    await stageHung(files, 'lib.ember');
    await reload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'stuck: the page reloads with a hung two-file project staged');
    const k = await keys();
    check(JSON.stringify(await names()) === '["main.ember"]' && (await text()) === orig, 'stuck: the original runs as one file ' + JSON.stringify(await names()));
    check(k.join() === ['stuck:hello', 'fstuck:hello'].sort().join(), 'stuck: every draft key moved to stuck keys ' + JSON.stringify(k));
    await ev(tool('log')); await wait("document.querySelectorAll('#logList button.link').length > 0", 5000);
    await clickThen('#logList button.link', 'Restore stuck draft', "document.querySelectorAll('#fileTabs .ft-label').length >= 2");
    check(JSON.stringify(await names()) === '["main.ember","lib.ember"]' && (await text()) === files['main.ember'], 'stuck: Restore stuck draft brings both files back, not compiled yet ' + JSON.stringify(await names()));
    await clickText('#fileTabs .ft-label', 'lib.ember'); await waitActive('lib.ember');
    check((await text()) === UTIL_OK, 'stuck: lib.ember has its text');
    await openRevert(); await waitConfirm(true); await clickSel('.dlg-ask [data-value=game]'); await waitConfirm(false); await flush();
    await ev(`(function () { const ns = ${JSON.stringify(NS)}; Object.keys(localStorage).filter(function (k) { return k.indexOf(ns) === 0 && /stuck|prev/.test(k); }).forEach(function (k) { localStorage.removeItem(k); }); })()`);
  });

  await sect('older-stuck', async () => {
    await pickCart('hello');
    const older = orig + '// OLDER STUCK\n';
    await ev(`localStorage.setItem(${JSON.stringify(NS + 'stuck:hello')}, ${JSON.stringify(older)})`);
    await ev(`localStorage.setItem(${JSON.stringify(NS + 'fstuck:hello')}, ${JSON.stringify(JSON.stringify({ v: 1, files: { 'lib.ember': '// older lib\n' }, tabs: ['main.ember', 'lib.ember'], active: 'main.ember' }))})`);
    await stageHung({ 'main.ember': mainWith(orig, 'lib.ember'), 'lib.ember': UTIL_OK }, 'lib.ember');
    await reload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'older-stuck: the page loads with a hung project over an older stuck draft');
    await ev(tool('log')); await wait("document.querySelectorAll('#logList button.link').length > 0", 5000);
    check((await keys()).indexOf('prev:hello:cart') >= 0, 'older-stuck: the older draft is kept as a project ' + JSON.stringify(await keys()));
    check(/a draft that hung the compiler earlier is kept in browser storage \((lib\.ember, main\.ember|main\.ember, lib\.ember)\)/.test(await ev("document.getElementById('logList').textContent")), 'older-stuck: the Log says it hung the compiler');
    await clickText('#logList button.link', 'Restore the project'); await flush();
    check((await text()) === older && /restored project held/.test(await status()), 'older-stuck: Restore holds it, not compiled yet (' + (await status()).slice(0, 60) + ')');
    check((await keys()).indexOf('stuck:hello') >= 0, 'older-stuck: the new stuck draft stays while the held project is not compiled');
    await openRevert(); await waitConfirm(true); await clickSel('.dlg-ask [data-value=game]'); await waitConfirm(false); await flush();
    const keptHung = await ev(`(function () { const ns = ${JSON.stringify(NS + 'prev:hello:cart')}; return Object.keys(localStorage).filter(function (k) { return k.indexOf(ns) === 0; }).map(function (k) { return k.slice(${NS.length}) + ':' + JSON.parse(localStorage.getItem(k)).hung; }).join(' '); })()`);
    check(/prev:hello:cart:true/.test(keptHung), 'older-stuck: Revert cart keeps the held project tagged as hung (' + keptHung + ')');
    const stuckSet = () => ev(`localStorage.getItem(${JSON.stringify(NS + 'stuck:hello')}) + '|' + localStorage.getItem(${JSON.stringify(NS + 'fstuck:hello')})`);
    const stuckBefore = await stuckSet();
    const links = await logLinks();
    await clickSel('#logList button.link', links.lastIndexOf('Restore the project')); await flush();
    check((await text()) === older && /restored project held/.test(await status()), 'older-stuck: Restore of the tagged project holds it again (' + (await status()).slice(0, 60) + ')');
    await selectAllAndType(older + '// edited\n'); await settle();
    check(!/restored project held/.test(await status()) && (await stuckSet()) === stuckBefore, 'older-stuck: an edit compiles it, and the cart\'s own stuck copy stays (' + (await status()).slice(0, 60) + ')');
    await openRevert(); await waitConfirm(true); await clickSel('.dlg-ask [data-value=game]'); await waitConfirm(false); await flush();
    await ev(`(function () { const ns = ${JSON.stringify(NS)}; Object.keys(localStorage).filter(function (k) { return k.indexOf(ns) === 0 && /stuck|prev/.test(k); }).forEach(function (k) { localStorage.removeItem(k); }); })()`);
  });

  await sect('full', async () => {
    const big = '// BIG UTIL\n' + '// padding padding padding padding padding\n'.repeat(2500);
    await pickCart('hello');
    await openList(); await clickText('#fileTabs .ft-new', 'New file'); await wait("!!document.querySelector('#fileTabs .ft-input')", 5000);
    await insert('lib'); await key('Enter', 'Enter', 13); await waitActive('lib.ember');
    await ev(`(function () { const e = EP.App.editor(); e.focus(); e.selectAll(); })()`);
    const bigLoad = await loadCount();
    await ev(`document.execCommand('insertText', false, ${JSON.stringify(big)})`); await waitLoad(bigLoad);
    check((await ev(`localStorage.getItem(${JSON.stringify(NS + 'fdraft:hello:lib.ember')})`)) === big, 'full: the big file is stored');
    await fillStorage(40000);
    await openList(); await clickText('#fileTabs .ft-act', 'Rename'); await wait("!!document.querySelector('#fileTabs .ft-input')", 5000);
    await ev("document.querySelector('#fileTabs .ft-input').select()");
    await insert('util'); await key('Enter', 'Enter', 13); await wait("/did not take the renamed file/.test(document.getElementById('logList').textContent)", 5000); await flush();
    await closeList();
    check(/did not take the renamed file/.test(await ev("document.getElementById('logList').textContent")) && JSON.stringify(await names()) === '["main.ember","lib.ember"]', 'full: a rename storage cannot hold is refused and says why ' + JSON.stringify(await names()));
    const k = await keys();
    check(k.indexOf('fdraft:hello:lib.ember') >= 0 && k.indexOf('fdraft:hello:util.ember') < 0, 'full: the file keeps its stored text under its old name ' + JSON.stringify(k));
    await unfillStorage();
    await stageHung({ 'main.ember': mainWith(orig, 'lib.ember'), 'lib.ember': big }, 'main.ember');
    await ev(`localStorage.setItem(${JSON.stringify(NS + 'fdraft:hello:lib.ember')}, ${JSON.stringify(big)})`);
    await fillStorage(40000);
    await reload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'full: the page loads with a hung project and a nearly full storage');
    const k2 = await keys();
    check(k2.indexOf('fdraft:hello:lib.ember') >= 0 && k2.indexOf('files:hello') >= 0 && k2.indexOf('draft:hello') >= 0 && k2.indexOf('stuck:hello') < 0 && k2.indexOf('fstuck:hello') < 0, 'full: nothing is moved when the stuck copy does not fit ' + JSON.stringify(k2));
    check((await ev(`localStorage.getItem(${JSON.stringify(NS + 'fdraft:hello:lib.ember')})`)) === big, 'full: the big file is still in storage, whole');
    check(/no room to set it aside/.test(await ev("document.getElementById('logList').textContent")) && /original is running/.test(await status()), 'full: the page says so and runs the original (' + (await status()).slice(0, 80) + ')');
    check((await ev(`localStorage.getItem(${JSON.stringify(NS + 'compiling')})`)) !== null, 'full: the hung-compile marker is back for the next boot');
    check(((await status()).match(/free some browser storage/g) || []).length === 1, 'full: the advice to free storage is given once');
    await unfillStorage();
    await reload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'full: with room again the page loads');
    const k3 = await keys();
    check(k3.indexOf('stuck:hello') >= 0 && k3.indexOf('fstuck:hello') >= 0 && k3.indexOf('draft:hello') < 0 && k3.indexOf('fdraft:hello:lib.ember') < 0 && /BIG UTIL/.test(await ev(`localStorage.getItem(${JSON.stringify(NS + 'fstuck:hello')})`)), 'full: and the project moves to the stuck keys ' + JSON.stringify(k3));
    await wipeAndReload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'full: clean again');
    const badList = '{not json' + 'x'.repeat(4000), lsGet = (key) => ev(`localStorage.getItem(${JSON.stringify(NS + key)})`);
    await ev(`localStorage.setItem(${JSON.stringify(NS + 'files:hello')}, ${JSON.stringify(badList)}); localStorage.setItem(${JSON.stringify(NS + 'fdraft:hello:util.ember')}, ${JSON.stringify(UTIL_OK)})`);
    await fillStorage(1000);
    await reload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'full: the page loads with an unreadable list of files and no room to set it aside');
    check((await lsGet('files:hello')) === badList && (await lsGet('bad:files:hello')) === null, 'full: the unreadable list is left where it is, not replaced');
    check(/could not be read and browser storage has no room to set it aside/.test(await ev("document.getElementById('logList').textContent")), 'full: the Log says the list was left where it is');
    await unfillStorage();
    await reload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'full: with room the page loads again');
    check((await lsGet('bad:files:hello')) === badList && (await lsGet('files:hello')) !== badList, 'full: the unreadable list is then kept under bad:files and a new one is written');
    await wipeAndReload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'full: clean once more');
  });

  await sect('full restore', async () => {
    await pickCart('hello');
    const lsGet = (key) => ev(`localStorage.getItem(${JSON.stringify(NS + key)})`);
    const mine = orig + '\n// my edits\n', stuck = orig + '\n// stuck\n';
    await ev(`localStorage.setItem(${JSON.stringify(NS + 'draft:hello')}, ${JSON.stringify(mine)}); localStorage.setItem(${JSON.stringify(NS + 'stuck:hello')}, ${JSON.stringify(stuck)})`);
    await fillStorage(300);
    await ev(`(function () { for (let n = 0; ; n++) { try { localStorage.setItem('zfill:t' + n, 'x'.repeat(100)); } catch (e) { break; } } })()`);   // under 100 characters free, whatever the filler left
    await reload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'full restore: the page loads with a stuck draft, my edits and almost no room');
    await ev(tool('log')); await wait("document.querySelectorAll('#logList button.link').length > 0", 5000);
    await clickThen('#logList button.link', 'Restore stuck draft', "/did not take your edits/.test(document.getElementById('logList').textContent)");
    const after = { editor: (await text()) === mine, draft: (await lsGet('draft:hello')) === mine, stuck: (await lsGet('stuck:hello')) === stuck, prev: await lsGet('prev:hello') };
    check(after.editor && after.draft && after.stuck, 'full restore: a restore whose backup does not fit changes nothing ' + JSON.stringify(after));
    check(after.prev === null && /did not take your edits/.test(await ev("document.getElementById('logList').textContent")), 'full restore: no backup is claimed, and the Log says why');
    await unfillStorage();
    await clickThen('#logList button.link', 'Restore stuck draft', `!${byText('#logList button.link', 'Restore stuck draft')}`);
    check((await text()) === stuck && (await lsGet('prev:hello')) === mine, 'full restore: with room it restores and keeps my edits');
    await wipeAndReload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'full restore: clean again');
  });

  await sect('shipped', async () => {
    // what ec_load receives on a cold load, on Reset and on a hot swap: the cart's own text, indented as its author wrote it (the page is given it slim)
    const fnv1a = (b) => { let h = 0x811c9dc5; for (const c of b) h = Math.imul(h ^ c, 0x01000193) >>> 0; return h; };
    const PIN = {};
    for (const id of ['hello', 'last_ember', 'homefire', 'warmlings']) { const b = Buffer.from(CT.readCart(id, root), 'utf8'); PIN[id] = [b.length, fnv1a(b)]; }
    await ev(`(function () { const M = EP.App.M; window.__loads = []; let p = 0; const sb = M._ec_src_buffer, ld = M._ec_load;
      M._ec_src_buffer = function (n) { p = sb(n); return p; };
      M._ec_load = function (n, f) { window.__loads.push([n, EP.App.fnv1a(M.HEAPU8.subarray(p, p + n))]); return ld(n, f); }; })()`);
    for (const id of ['hello', 'last_ember', 'homefire', 'warmlings']) {
      if ((await ev('EP.App.state.cartId')) === id) { await ev(openGame('launcher')); await wait("EP.App.state.cartId === 'launcher' && EP.App.state.loaded", 90000); }
      await ev('window.__loads = []');
      await pickCart(id);
      const cold = await evj('window.__loads');
      await ev('EP.App.compile("reset")'); await wait('window.__loads.length >= 2', 10000);
      await ev('EP.App.compile("edit")'); await wait('window.__loads.length >= 3', 10000);
      const all = await evj('window.__loads');
      check(all.length === 3 && all.every((x) => x[0] === PIN[id][0] && x[1] === PIN[id][1]) && cold.length === 1, 'shipped: ' + id + ' sends ' + PIN[id][0] + ' bytes, FNV-1a ' + PIN[id][1] + ', on cold load, Reset and hot swap (' + JSON.stringify(all) + ')');
      const t = await tabs();
      const st = await evj('EP.App.state');
      check(t.length === 1 && t[0].name === 'main.ember' && st.loaded && st.errCount === 0, 'shipped: ' + id + ' opens on main.ember alone (one tab), loaded without errors');
      const k = (await keys()).filter((x) => new RegExp('^(files|fdraft|stuck|fstuck|bad)').test(x) && x.indexOf(id) >= 0 && x.indexOf('prev') < 0);
      check(k.length === 0, 'shipped: ' + id + ' leaves no file keys ' + JSON.stringify(k));
    }
    await pickCart('hello');
  });

  await sect('crlf', async () => {      // the load hook of the shipped section is still installed
    await pickCart('hello');
    const draft = orig.replace(/\n/g, '\r\n') + '// crlf';
    await ev(`localStorage.setItem(${JSON.stringify(NS + 'draft:hello')}, ${JSON.stringify(draft)})`);
    await pickCart('last_ember');
    await ev('window.__loads = []');
    await pickCart('hello');
    const sent = await evj('window.__loads');
    const bytes = await evj(`(function () { const b = new TextEncoder().encode(${JSON.stringify(draft)}); return [b.length, EP.App.fnv1a(b)]; })()`);
    check(sent.length === 1 && sent[0][0] === bytes[0] && sent[0][1] === bytes[1], 'crlf: a cold load sends a saved draft with CR as stored (' + JSON.stringify(sent) + ' against ' + JSON.stringify(bytes) + ')');
    await wipeAndReload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'crlf: clean again');
  });

  // HOMEFIRE, LAST EMBER and WARMLINGS ship as a directory of parts (console/carts/<id>/): the page opens them as a project of several files
  await sect('split', async () => {
    const dirOf = (id) => path.join(root, 'console', 'carts', id);
    const partText = (id, n) => fs.readFileSync(path.join(dirOf(id), n), 'utf8');
    const partsOf = (id) => ['main.ember'].concat(Array.from(partText(id, 'main.ember').matchAll(/^import "([^"]+)";$/gm), (m) => m[1]));
    const fileCount = () => ev("document.querySelector('#fileTabs .ft-files').textContent");
    const listNames = () => evj(`Array.prototype.map.call(document.querySelectorAll('#fileTabs .ft-row .ft-pick'), function (b) { return b.textContent; })`);
    const stat10 = () => ev('EP.App.M._ec_stat(10)');
    const waitCart = async (id) => { await pickCart(id); check(await wait('EP.App.state.loaded && EP.App.state.errCount === 0', 20000), 'split: ' + id + ' loads without errors'); };
    const sendsOf = () => evj('window.__sent || []');
    const hook = () => ev(`(function () { const M = EP.App.M; window.__sent = []; let p = 0; const sb = M._ec_src_buffer, ld = M._ec_load;
      M._ec_src_buffer = function (n) { p = sb(n); return p; };
      M._ec_load = function (n, f) { window.__sent.push(n); return ld(n, f); }; })()`);
    const bundleBytes = (id) => Buffer.byteLength(CT.readCart(id, root));

    for (const id of ['homefire', 'last_ember', 'warmlings']) {
      const want = partsOf(id);
      await waitCart(id);
      check(want.length > 4, 'split: ' + id + ' is main.ember and ' + (want.length - 1) + ' parts');
      check((await fileCount()) === 'Files (' + want.length + ')' && JSON.stringify(await names()) === '["main.ember"]', 'split: ' + id + ' opens main.ember, with ' + want.length + ' files in the list ' + await fileCount());
      await openList();
      const rows = await evj(`Array.prototype.map.call(document.querySelectorAll('#fileTabs .ft-row'), function (r) { return { name: r.querySelector('.ft-pick').textContent, tags: Array.prototype.map.call(r.querySelectorAll('.ft-tag'), function (t) { return t.textContent; }) }; })`);
      check(JSON.stringify(rows.map((r) => r.name)) === JSON.stringify(want), 'split: ' + id + ' lists the parts in import order ' + JSON.stringify(rows.map((r) => r.name)));
      check(rows[0].tags.join() === 'entry' && rows.slice(1).every((r) => r.tags.indexOf('not imported') < 0), 'split: main.ember is the entry and every part is imported');
      check(await ev("document.querySelectorAll('#fileTabs .ft-row .ft-dot').length") === 0, 'split: nothing shows the changed dot on the original');
      await shot('split_' + id + '_files');
      await closeList();
      let opened = 0;
      for (const n of want) {
        await openList(); await clickText('#fileTabs .ft-pick', n); await waitActive(n);
        if ((await activeName()) === n && (await text()) === partText(id, n)) opened++;
      }
      check(opened === want.length, 'split: ' + id + ': each of the ' + want.length + ' files opens, and holds the text of its file under console/carts/' + id + ' (' + opened + ')');
      await reload();
      check(await wait('EP.App.state.loaded', 90000), 'split: ' + id + ' reloads with its tabs open');
      check(JSON.stringify(await names()) === JSON.stringify(want.slice(0, 8)) || (await names()).length >= 8, 'split: the tabs opened come back (' + (await names()).length + ' tabs)');
      check((await keys()).join() === 'files:' + id, 'split: opening files stores only the list of tabs ' + JSON.stringify(await keys()));
      await wipeAndReload();
      check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'split: ' + id + ': clean again');
    }

    // an edit in a part rebuilds and hot-swaps; its error lands in that part, at that line
    await waitCart('homefire');
    await hook();
    const P = 'neighbours.ember', ptext = partText('homefire', P), build0 = await stat10();
    await openList(); await clickText('#fileTabs .ft-pick', P); await waitActive(P);
    await selectAllAndType(ptext + '// edited in a part\n'); await settle();
    const st1 = await evj('EP.App.state');
    check(st1.loaded && st1.errCount === 0 && (await chip()) === 'LIVE' && (await stat10()) > build0, 'split: an edit in ' + P + ' rebuilds the cart and hot-swaps it (' + await status() + ')');
    const sent = await sendsOf();
    check(sent.length >= 1 && sent[sent.length - 1] === bundleBytes('homefire') + '// edited in a part\n'.length, 'split: the compiler gets the whole cart with the edit (' + sent[sent.length - 1] + ' bytes against ' + (bundleBytes('homefire') + 20) + ')');
    check(JSON.stringify(await keys()) === JSON.stringify(['fdraft:homefire:' + P, 'files:homefire'].sort()), 'split: an edit of one part stores that part and the list only ' + JSON.stringify(await keys()));
    let t = await tabs();
    check(t.find((x) => x.name === P).dot && !t.find((x) => x.name === 'main.ember').dot, 'split: the edited part shows the changed dot, main.ember does not');
    await reload();
    check(await wait('EP.App.state.loaded', 90000), 'split: reload with an edited part');
    check((await activeName()) === P && (await text()) === ptext + '// edited in a part\n' && (await fileCount()) === 'Files (' + partsOf('homefire').length + ')', 'split: the edit, the open tab and all the files come back');
    check(!/named .* whose text is no longer/.test(await ev("document.getElementById('logList').textContent")), 'split: no file is reported missing');
    const bad = ptext + 'fn broken() { let x: i64 = ; }\n', badLine = ptext.split('\n').length;
    await selectAllAndType(bad); await settle();
    t = await tabs();
    check(t.find((x) => x.name === P).err !== '' && t.find((x) => x.name === 'main.ember').err === '' && /^neighbours\.ember, line \d+: /.test(await status()) && (await chip()) === 'ERRORS', 'split: an error in a part is counted on that part (' + await status() + ')');
    await ev(tool('log')); await wait("document.querySelectorAll('#logList button.link').length > 0", 5000);
    const links = (await logLinks()).filter((l) => /^neighbours\.ember:\d+$/.test(l));
    check(links.length >= 1 && Math.abs(+links[0].split(':')[1] - badLine) <= 1, 'split: the Log error is neighbours.ember at the line of the break: ' + JSON.stringify(links) + ' (expected about line ' + badLine + ')');
    await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
    await clickText('#logList button.link', links[0]); await waitActive(P);
    const caretLine = await ev("(function () { const e = EP.App.editor(), v = e.getValue(), o = e.getView().start; return v.slice(0, o).split('\\n').length; })()");
    check((await activeName()) === P && Math.abs(caretLine - badLine) <= 1, 'split: a click on the link opens neighbours.ember with the caret on that line (' + caretLine + ')');
    await ev("window.scrollTo(0, 0)");
    const page = (await g.send('Page.getLayoutMetrics')).result.cssContentSize || (await g.send('Page.getLayoutMetrics')).result.contentSize;
    const whole = await g.send('Page.captureScreenshot', { format: 'png', captureBeyondViewport: true, clip: { x: 0, y: 0, width: page.width, height: page.height, scale: 1 } });
    fs.writeFileSync(path.join(SHOTS, 'split_homefire_error.png'), Buffer.from(whole.result.data, 'base64'));   // the whole page: the Log is below the editor
    // Revert file puts one part back; Revert cart puts every file back
    await openRevert(); await waitConfirm(true);
    const pop = await evj(QUESTION);
    check(pop.file === 'Only ' + P && pop.game, 'split: a part has an original, so Revert file is offered with Revert cart ' + JSON.stringify(pop));
    await clickSel('.dlg-ask [data-value=file]'); await waitConfirm(false); await flush();
    check((await text()) === ptext && (await keys()).filter((k) => k.indexOf('fdraft') >= 0).length === 0 && (await chip()) === 'LIVE', 'split: Revert file puts the part back, drops its stored copy, and the cart is LIVE');
    await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
    const mtext = partText('homefire', 'main.ember');
    await selectAllAndType(mtext + '// a note in main\n'); await settle();
    await openList(); await clickText('#fileTabs .ft-new', 'New file'); await wait("!!document.querySelector('#fileTabs .ft-input')", 5000);
    await insert('extra'); await key('Enter', 'Enter', 13); await waitActive('extra.ember');
    await selectAllAndType('// mine\n'); await settle();
    await clickText('#fileTabs .ft-label', P); await waitActive(P);
    await selectAllAndType(ptext + '// and one in a part\n'); await settle();
    check((await names()).length >= 3 && (await fileCount()) === 'Files (' + (partsOf('homefire').length + 1) + ')', 'split: a file added to a shipped cart joins its files');
    await reload();
    check(await wait('EP.App.state.loaded', 90000) && (await fileCount()) === 'Files (' + (partsOf('homefire').length + 1) + ')', 'split: main edited, a part edited and a file added all survive a reload');
    await openRevert(); await waitConfirm(true); await clickSel('.dlg-ask [data-value=game]'); await waitConfirm(false); await flush();
    const after = await evj('EP.App.session()');
    check(JSON.stringify(after.order) === JSON.stringify(partsOf('homefire')) && after.order.every((n) => after.texts[n] === partText('homefire', n)), 'split: Revert cart restores every file, text and all, and drops the added one');
    check((await keys()).join() === 'prev:homefire:cart' && (await chip()) === 'LIVE', 'split: the replaced project is kept, nothing else is left ' + JSON.stringify(await keys()));
    await ev(tool('log')); await wait("document.querySelectorAll('#logList button.link').length > 0", 5000);
    check((await logLinks()).indexOf('Restore the project') >= 0, 'split: the Log offers the project back');
    await clickText('#logList button.link', 'Restore the project'); await flush();
    check((await text()) === mtext + '// a note in main\n' && JSON.stringify((await evj('EP.App.session()')).order) === JSON.stringify(partsOf('homefire').concat(['extra.ember'])), 'split: Restore the project brings all the files back, with the edits');
    await wipeAndReload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'split: clean again');

    // main.ember edited alone, with no list of files stored yet: every file is still there after a reload
    await waitCart('homefire');
    await selectAllAndType(partText('homefire', 'main.ember') + '// only main\n'); await settle();
    check((await keys()).join() === 'draft:homefire,files:homefire', 'split: the first edit of main.ember stores the list of files with it ' + JSON.stringify(await keys()));
    await reload();
    check(await wait('EP.App.state.loaded', 90000) && (await fileCount()) === 'Files (' + partsOf('homefire').length + ')' && (await text()).endsWith('// only main\n'), 'split: main.ember edited alone: reload keeps all the parts');
    await wipeAndReload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'split: clean again');

    // a draft an older page kept (the whole cart in one file, no list of files) still opens, as one file
    const one = CT.readCart('homefire', root).split('\n').filter((l) => !/^\/\/ --- (begin|end) import: /.test(l)).join('\n') + '// my old edit\n';
    await g.nav('http://127.0.0.1:' + PORT + '/web/console/README.md');   // the page that is open would write its own list of files on its way out
    await ev(`localStorage.setItem(${JSON.stringify(NS + 'draft:homefire')}, ${JSON.stringify(one)})`);
    await g.nav(URL0);
    check(await wait('EP.App.state.loaded', 90000), 'split: an older one-file draft of HOMEFIRE loads');
    await waitCart('homefire');
    check((await fileCount()) === 'Files (1)' && (await text()) === one && JSON.stringify(await keys()) === '["draft:homefire"]', 'split: it is one file, as it was saved, and nothing is written (' + await fileCount() + ')');
    // typed at the end: a paste of the whole 230 KB cart takes the page minutes on a busy machine, and the check is about the list of files
    const moreLoad = await loadCount();
    await ev('(function () { const e = EP.App.editor(); e.focus(); const ta = e.textarea; ta.setSelectionRange(ta.value.length, ta.value.length); })()'); await insert('// more\n'); await waitLoad(moreLoad);
    await reload();
    check(await wait('EP.App.state.loaded', 90000) && (await fileCount()) === 'Files (1)' && (await text()).endsWith('// more\n'), 'split: an edit of that draft keeps it one file');
    await openRevert(); await waitConfirm(true);
    const popOne = await evj(QUESTION);
    check(!popOne.file && popOne.game && /has several files/.test(popOne.text), 'split: a one-file project of a cart that ships as several files can only be reverted whole ' + JSON.stringify(popOne));
    await clickSel('.dlg-ask [data-value=game]'); await waitConfirm(false); await flush();
    const back = await evj('EP.App.session()');
    check(JSON.stringify(back.order) === JSON.stringify(partsOf('homefire')) && (await keys()).join() === 'prev:homefire:cart' && (await chip()) === 'LIVE', 'split: Revert cart gives the parts back and keeps the one-file draft ' + JSON.stringify(await keys()));
    await wipeAndReload();
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'split: clean again');
    await pickCart('hello');
  });

  await sect('shots', async () => {
    await openList(); await clickText('#fileTabs .ft-new', 'New file'); await wait("!!document.querySelector('#fileTabs .ft-input')", 5000);
    await insert('util'); await key('Enter', 'Enter', 13); await waitActive('util.ember');
    await selectAllAndType(UTIL_BAD); await settle();
    await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
    await selectAllAndType(mainWith(await text())); await settle();
    await openList();
    for (const [w, h] of [[1280, 900], [980, 800]]) {
      await g.send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 1, mobile: false });
      await wait('innerWidth === ' + w + ' && innerHeight === ' + h, 5000);
      await ev("document.getElementById('toolbar').scrollIntoView()");
      await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
      await shot('tabs_list_' + w + 'x' + h);
      await closeList();
      await shot('tabs_' + w + 'x' + h);
      await openList();
      check(await ev("document.documentElement.scrollWidth <= innerWidth"), 'shots: no sideways page scroll at ' + w + ' px');
    }
    await g.send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  });

  const e = errs();
  check(e.length === 0, tag + ': no console errors or exceptions' + (e.length ? ': ' + e[0] : ''));
}

try {
  await runModule('wasm EH', '');
  if (!process.env.ONLYEH) await runModule('wasm2js', '#js');
} catch (e) {
  check(false, 'threw ' + (e && e.stack));
} finally { g.close(); await stopShell(); }

console.log('files_check: ' + checks + ' checks, ' + fails + ' failed, load ' + load());
srv.close();
console.log(fails ? 'files_check: FAIL' : 'files_check: PASS');
process.exit(fails ? 1 : 0);
