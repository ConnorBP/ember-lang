// node crossfile_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP and checks the
// editor's tools across the files of a cart (plan_RETRO_CONSOLE phase F3): go to symbol with the file beside each row, go to definition
// into another file and the Back link that returns to the file, F12 and Ctrl+click on an import line, completion and the did-you-mean
// hint with names of every file, the sprite form's ids and clash note over every file, the Music panel's tunes from every file,
// and Copy cart.
//   HS=/path/to/chrome-headless-shell OUT=/some/dir [PORT=9751 DBG=9753] [SHOTS=/dir for the pictures] node tools/page_check/crossfile_check.mjs [repo_root]
// It starts its own node http server on PORT and a headless shell with remote debugging port DBG, keeps the shell's profile in
// OUT/.profile, prints one line per check (ok / FAIL) and exits 1 on a failure. Never the user's browser, never ports 8765-8768.
// Runs on the wasm EH module (the page); JS=1 runs the wasm2js one too.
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
const PORT = +(process.env.PORT || 9751), DBG = +(process.env.DBG || 9753);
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
const g = await launch(path.join(OUT, '.profile'), DBG);
const ev = (e) => g.ev(e);
const evj = async (e) => JSON.parse(await g.ev('JSON.stringify(' + e + ')'));
const wait = async (expr, ms = 8000) => { for (let t = 0; t < ms; t += 50) { if (await ev('!!(' + expr + ')')) return true; await sleep(50); } return false; };
const musicTab = async (prefix) => {
  await wait('document.querySelector("#musicBody .mk-tab")', 8000);
  await ev(`(function () { const b = Array.prototype.filter.call(document.querySelectorAll('#musicBody .mk-tab'), function (x) { return x.textContent.indexOf(${JSON.stringify(prefix)}) === 0; })[0]; if (b) b.click(); })()`);
  await wait(`Array.prototype.some.call(document.querySelectorAll('#musicBody .mk-tab'), function (x) { return x.textContent.indexOf(${JSON.stringify(prefix)}) === 0 && (x.getAttribute('aria-selected') === 'true' || x.classList.contains('active')); })`, 5000);
};
const musicTextTab = () => ev("(function () { if (document.querySelector('#musicBody.mk-at-home')) return; const b = document.querySelector('#musicBody .mk-back'); if (b) b.click(); })()");   // the tunes of the game are the first page of the music tool
// one press on a thing that lies still, proved to have arrived (press.mjs); a press that is lost fails the check, it is never given again
const pressEl = makePress(g, { touch: () => false });
const clickSel = (sel, nth = 0) => pressEl(`document.querySelectorAll(${JSON.stringify(sel)})[${nth}]`, sel + (nth ? ' (' + nth + ')' : ''));
const byText = (sel, text) => `Array.prototype.filter.call(document.querySelectorAll(${JSON.stringify(sel)}), function (b) { return b.textContent === ${JSON.stringify(text)}; })[0]`;
const clickText = async (sel, text) => {
  try { await pressEl(byText(sel, text), sel + ' with text ' + text); }
  catch (e) { throw new Error(e.message + ' (there: ' + (await ev(`Array.prototype.map.call(document.querySelectorAll(${JSON.stringify(sel)}), function (b) { return b.textContent; }).join('|')`)).slice(0, 200) + ')'); }
};
const insert = async (t) => { await g.send('Input.insertText', { text: t }); await sleep(60); };
const key = async (name, code, vk) => {
  const base = { key: name, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk };
  await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'rawKeyDown' }, base)); await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'keyUp' }, base)); await sleep(80);
};
const tabs = () => evj(`Array.prototype.map.call(document.querySelectorAll('#fileTabs .ft-tab'), function (t) { return { name: t.querySelector('.ft-label').textContent, active: t.classList.contains('active'), err: (t.querySelector('.ft-err') || {}).textContent || '', trap: !!t.querySelector('.ft-trap'), dot: !!t.querySelector('.ft-dot'), close: !!t.querySelector('.ft-close') }; })`);
const activeName = async () => (await tabs()).filter((t) => t.active).map((t) => t.name)[0];
const names = async () => (await tabs()).map((t) => t.name);
const keys = () => evj(`Object.keys(localStorage).filter(function (k) { return k.indexOf(${JSON.stringify(NS)}) === 0 && k.indexOf('prefs') < 0 && k.indexOf('saves') < 0; }).map(function (k) { return k.slice(${NS.length}); }).sort()`);
const text = () => ev('EP.App.editor().getValue()');
const status = () => ev("document.getElementById('statusText').textContent");
const chip = () => ev("document.getElementById('statusChip').dataset.state");
const selectAllAndType = async (t) => { await ev('(function () { const e = EP.App.editor(); e.focus(); e.selectAll(); })()'); await insert(t); };
const openList = async () => { if (!(await ev("!!document.querySelector('#fileTabs .ft-list:not([hidden])')"))) { await clickSel('#fileTabs .ft-files'); await wait("!!document.querySelector('#fileTabs .ft-list:not([hidden])')", 5000); } };
const closeList = async () => { if (await ev("!!document.querySelector('#fileTabs .ft-list:not([hidden])')")) { await key('Escape', 'Escape', 27); await wait("!document.querySelector('#fileTabs .ft-list:not([hidden])')", 5000); } };
const waitActive = (name, ms = 8000) => wait(`Array.prototype.some.call(document.querySelectorAll('#fileTabs .ft-tab.active .ft-label'), function (e) { return e.textContent === ${JSON.stringify(name)}; })`, ms);
const logLinks = () => evj(`Array.prototype.map.call(document.querySelectorAll('#logList button.link'), function (b) { return b.textContent; })`);
const pickCart = async (id) => { await ev(openGame(id)); await wait(`EP.App.state.cartId === ${JSON.stringify(id)} && EP.App.state.loaded`, 90000); };
const errs = () => g.logs().filter((l) => /^(error|EXC)/.test(l));
const sect = async (name, fn) => { try { await fn(); } catch (e) { check(false, name + ' threw ' + String(e && e.message).slice(0, 300)); } };
const shot = async (name) => { const r = await g.send('Page.captureScreenshot', { format: 'png' }); fs.writeFileSync(path.join(SHOTS, name + '.png'), Buffer.from(r.result.data, 'base64')); };


// a reload comes back to the cart the page had open (the page keeps it in its prefs): the page boots the launcher unless ?cart= names a cart
const reload = async () => {
  let open = null; try { open = await ev(`(function () { try { return JSON.parse(localStorage.getItem(${JSON.stringify(NS)} + 'prefs') || '{}').cart || null; } catch (e) { return null; } })()`); } catch (e) { open = null; }
  await g.nav('about:blank');
  const u = new URL(URL0); if (typeof open === 'string' && open && open !== 'launcher') u.searchParams.set('cart', open);
  await g.nav(u.toString());
};
const wipeKeys = () => ev(`(function () { const ns = ${JSON.stringify(NS)}; Object.keys(localStorage).filter(function (k) { return k.indexOf(ns) === 0 && k.indexOf('prefs') < 0 && k.indexOf('saves') < 0; }).forEach(function (k) { localStorage.removeItem(k); }); })()`);
const stage = (files, active) => ev(`(function () { const f = ${JSON.stringify(files)}, ns = ${JSON.stringify(NS)}, order = Object.keys(f);
  localStorage.setItem(ns + 'draft:hello', f['main.ember']);
  order.forEach(function (p) { if (p !== 'main.ember') localStorage.setItem(ns + 'fdraft:hello:' + p, f[p]); });
  localStorage.setItem(ns + 'files:hello', JSON.stringify({ v: 1, entry: 'main.ember', files: order, tabs: order, active: ${JSON.stringify(active)}, view: {} })); })()`);
const restage = async (files, active) => { await g.nav('http://127.0.0.1:' + PORT + '/web/console/README.md'); await wipeKeys(); await g.nav(URL0); await stage(files, active); await reload(); await wait('window.EP && EP.App && EP.App.state.loaded', 90000); await pickCart('hello'); await wait("document.getElementById('statusChip') && document.getElementById('statusChip').dataset.state === 'LIVE'", 30000); };

const UTIL = `// helpers shared by the whole cart
const SPARK: i64 = 0;
const GEM: i64 = 1;

struct Pt { x: i64; y: i64; }

// keeps v between lo and hi
fn clamp(v: i64, lo: i64, hi: i64) -> i64 {
    if (v < lo) { return lo; }
    if (v > hi) { return hi; }
    return v;
}
`;
const ART = `fn load_sprites() {
    sprite(r"""
        ..dd..
        .dccd.
        dceecd
        dceecd
        .dccd.
        ..dd..
    """, SPARK);
    sprite(r"""
        ..77..
        .7ff7.
        7ffff7
        .7ff7.
        ..77..
    """, GEM);
}
`;
const MAIN = `import "util.ember";
import "art.ember";

global px: i64 = 76;

@entry
fn boot() -> i64 {
    load_sprites();
    return 1;
}

@on_reload
fn reloaded() {
    load_sprites();
}

@on_tick
fn tick() {
    if (btn(0)) { px -= 1; }
    if (btn(1)) { px += 1; }
    px = clamp(px, 0, 150);
    let q: Pt = Pt { x: px, y: 60 };
    cls(1);
    spr(SPARK, q.x, q.y, 0);
    spr(GEM, 20, 20, 0);
}
`;
const lineOf = (t, needle, nth = 0) => { let at = -1; for (let i = 0; i <= nth; i++) at = t.indexOf(needle, at + 1); return t.slice(0, at).split('\n').length; };
const placeCaret = (needle, delta = 0, nth = 0) => ev(`(function () { const e = EP.App.editor(), t = e.getValue(); let at = -1; for (let i = 0; i <= ${nth}; i++) at = t.indexOf(${JSON.stringify(needle)}, at + 1); e.focus(); e.textarea.setSelectionRange(at + ${delta}, at + ${delta}); return at; })()`);
const caretLine = () => ev('(function () { const e = EP.App.editor(); return e.getValue().slice(0, e.textarea.selectionStart).split("\\n").length; })()');
const statusLinks = () => evj(`Array.prototype.map.call(document.querySelectorAll('#statusText button.link'), function (b) { return b.textContent; })`);
const pickerRows = () => evj(`Array.prototype.map.call(document.querySelectorAll('.ide-pick-opt'), function (r) { return { k: r.querySelector('.ide-opt-k').textContent, name: r.querySelector('.ide-opt-l').textContent, at: r.querySelector('.ide-opt-d').textContent }; })`);
const popRows = () => evj(`Array.prototype.map.call(document.querySelectorAll('#ide-pop-list .ide-opt'), function (r) { return r.querySelector('.ide-opt-l').textContent; })`);
const popHas = (start) => wait(`Array.prototype.some.call(document.querySelectorAll('#ide-pop-list .ide-opt .ide-opt-l'), function (e) { return e.getClientRects().length && e.textContent.indexOf(${JSON.stringify(start)}) === 0; })`, 10000);   // the list is open and holds a name that starts so
const ctrlClickAt = (off) => ev(`(function () { const e = EP.App.editor(), ta = e.textarea, r = ta.getBoundingClientRect(), c = e.ext.caretRect(${off}), lh = c.h, mac = /Mac|iPhone|iPad/.test(String(navigator.platform || navigator.userAgent || ''));
  ta.dispatchEvent(new MouseEvent('click', { bubbles: true, cancelable: true, button: 0, ctrlKey: !mac, metaKey: mac, clientX: r.left + c.x + 6, clientY: r.top + c.y + lh / 2 })); })()`);
const keyMod = async (name, code, vk, modifiers) => {
  const base = { key: name, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk, modifiers };
  await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'rawKeyDown' }, base)); await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'keyUp' }, base)); await sleep(120);
};

console.log('== crossfile_check (load ' + load() + ')');
URL0 = BASE;
await g.send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
await reload();
check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'boot: the console loads');
await restage({ 'main.ember': MAIN, 'util.ember': UTIL, 'art.ember': ART }, 'main.ember');
check(await wait('EP.App.state.loaded', 60000), 'staged: a three-file cart opens');
check((await names()).join() === 'main.ember,util.ember,art.ember', 'staged: three tabs ' + (await names()).join());
check((await ev("document.getElementById('statusChip').dataset.state")) === 'LIVE', 'staged: the cart compiles and runs (chip ' + (await chip()) + ', ' + (await status()) + ' ' + (await ev("(function () { const l = document.getElementById('logList'); return Array.prototype.map.call(l.querySelectorAll('li, div, p'), function (n) { return n.textContent; }).slice(0, 8).join(' / ').slice(0, 600); })()")) + ')');

await sect('goto', async () => {
  await ev('EP.App.editor().focus()');
  await keyMod('O', 'KeyO', 79, 2 | 8);
  check(await wait("document.querySelector('.ide-pick:not([hidden])')", 2000), 'goto: Ctrl+Shift+O opens the symbol picker');
  const rows = await pickerRows();
  const want = ['boot', 'reloaded', 'tick', 'px', 'SPARK', 'GEM', 'Pt', 'clamp', 'load_sprites'];
  check(want.every((n) => rows.some((r) => r.name.indexOf(n) === 0)), 'goto: the picker lists the symbols of all three files: ' + rows.map((r) => r.name.split('(')[0]).join(' '));
  const clampRow = rows.find((r) => r.name.indexOf('clamp') === 0), bootRow = rows.find((r) => r.name.indexOf('boot') === 0);
  check(clampRow && /^util\.ember:\d+$/.test(clampRow.at), 'goto: a row of another file shows its file and line (' + (clampRow && clampRow.at) + ')');
  check(bootRow && /^(@entry\s+)?\d+$/.test(bootRow.at), 'goto: a row of this file shows only the line (' + (bootRow && bootRow.at) + ')');
  await shot('f3_goto_picker');
  await insert('clamp');
  check(await wait("document.querySelectorAll('.ide-pick-opt').length === 1", 5000), 'goto: typing filters across files');
  await key('Enter', 'Enter', 13); await waitActive('util.ember');
  check((await activeName()) === 'util.ember', 'goto: Enter on clamp opens util.ember (' + (await activeName()) + ')');
  check((await caretLine()) === lineOf(UTIL, 'fn clamp'), 'goto: the caret is on the definition line ' + (await caretLine()));
  const st = await status();
  check(/jumped to clamp \(util\.ember:8\) - Back to main\.ember:/.test(st), 'goto: the status line names both files: ' + st);
  await ev("document.getElementById('statusbar').scrollIntoView({ block: 'end' })");
  await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
  await shot('f3_goto_after');
  await ev('window.scrollTo(0, 0)');
  const fromLine = +/Back to main\.ember:(\d+)/.exec(st)[1];
  await clickText('#statusText button.link', (await statusLinks())[0]); await waitActive('main.ember');
  check((await activeName()) === 'main.ember' && (await caretLine()) === fromLine, 'goto: Back returns to main.ember line ' + fromLine + ' (' + (await activeName()) + ':' + (await caretLine()) + ')');
});

await sect('definition', async () => {
  await placeCaret('clamp(px', 2);
  await key('F12', 'F12', 123); await waitActive('util.ember');
  check((await activeName()) === 'util.ember' && (await caretLine()) === lineOf(UTIL, 'fn clamp'), 'definition: F12 on a call of clamp opens util.ember at its fn (' + (await activeName()) + ':' + (await caretLine()) + ')');
  await clickText('#statusText button.link', (await statusLinks())[0]); await waitActive('main.ember');
  check((await activeName()) === 'main.ember', 'definition: Back goes to main.ember');
  await placeCaret('Pt = Pt', 0); await ev("(function () { const e = EP.App.editor(); const t = e.getValue(); const at = t.indexOf('Pt { x'); e.textarea.setSelectionRange(at + 1, at + 1); })()");
  await key('F12', 'F12', 123); await waitActive('util.ember');
  check((await activeName()) === 'util.ember' && (await caretLine()) === lineOf(UTIL, 'struct Pt'), 'definition: F12 on a struct literal opens the struct in util.ember');
  await clickText('#statusText button.link', (await statusLinks())[0]); await waitActive('main.ember');
  const off = await ev(`(function () { const t = EP.App.editor().getValue(); return t.indexOf('q.x') + 2; })()`);
  await placeCaret('q.x', 2);
  await key('F12', 'F12', 123); await waitActive('util.ember');
  check((await activeName()) === 'util.ember' && (await caretLine()) === lineOf(UTIL, 'struct Pt'), 'definition: F12 on the field x of a Pt local opens its struct in util.ember');
  await clickText('#statusText button.link', (await statusLinks())[0]); await waitActive('main.ember');
  await ctrlClickAt(await ev("EP.App.editor().getValue().indexOf('SPARK, q.x') + 2"));
  await waitActive('util.ember');
  check((await activeName()) === 'util.ember' && (await caretLine()) === lineOf(UTIL, 'const SPARK'), 'definition: Ctrl+click on a const opens util.ember (' + (await activeName()) + ':' + (await caretLine()) + ')');
  await clickText('#statusText button.link', (await statusLinks())[0]); await waitActive('main.ember');
});

await sect('import', async () => {
  await placeCaret('import "art', 9);
  await key('F12', 'F12', 123); await waitActive('art.ember');
  check((await activeName()) === 'art.ember' && (await caretLine()) === 1, 'import: F12 on import "art.ember" opens art.ember (' + (await activeName()) + ')');
  check(/jumped to art\.ember \(art\.ember:1\) - Back to main\.ember:2/.test(await status()), 'import: the status line has a Back link to main.ember:2 (' + (await status()) + ')');
  await clickText('#statusText button.link', (await statusLinks())[0]); await waitActive('main.ember');
  check((await activeName()) === 'main.ember', 'import: Back returns');
  await ctrlClickAt(await ev("EP.App.editor().getValue().indexOf('util.ember') + 2"));
  await waitActive('util.ember');
  check((await activeName()) === 'util.ember', 'import: Ctrl+click on the name opens util.ember');
  await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
  check((await activeName()) === 'main.ember', 'import: back on main.ember by its tab');
  await placeCaret('global px', 2);
  const before = await activeName();
  await key('F12', 'F12', 123);
  await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
  check((await activeName()) === before, 'import: F12 on a line that is no import and no symbol stays put');
});

// Ctrl+Space until the list has `start`: on a busy machine the page has not read the text yet that was just put in, and the list it shows then stays as it is.
// (No Escape between two tries: with no list open it leads the focus out of the editor, and every later try goes to nobody. Ctrl+Space makes the list anew by itself.)
async function popAsk(start) { for (let i = 0; i < 12; i++) { await ev('EP.App.editor().focus()'); await keyMod(' ', 'Space', 32, 2); if (await popHas(start)) return true; } return false; }
await sect('completion', async () => {
  await ev(tool('code'));
  await placeCaret('    cls(1);', 0);
  await insert('    cla'); await wait("EP.App.editor().getValue().indexOf('    cla') >= 0", 5000);
  await popAsk('clamp');
  const rows = await popRows();
  check(rows.some((r) => r.indexOf('clamp') === 0), 'completion: typing cla offers clamp from util.ember (' + rows.join(', ') + ')');
  const detail = await ev("(document.querySelector('.ide-pop-detail') || {}).textContent || ''");
  check(/util\.ember/.test(detail), 'completion: the detail says where clamp comes from: ' + detail.slice(0, 100));
  await shot('f3_completion');
  await key('Escape', 'Escape', 27);
  // typed and asked within one frame: the caret of the edit is reported after the list is open, and must not close it (a space or a dot among the letters did)
  const fast = JSON.parse(await ev(`new Promise(function (done) {
    const e = EP.App.editor(), ta = e.textarea; e.focus();
    const typed = document.execCommand('insertText', false, ' + cla');
    ta.dispatchEvent(new KeyboardEvent('keydown', { key: ' ', code: 'Space', ctrlKey: true, bubbles: true, cancelable: true }));
    const n = function () { return document.querySelectorAll('#ide-pop-list .ide-opt').length; }, at = n();
    requestAnimationFrame(function () { requestAnimationFrame(function () { requestAnimationFrame(function () { done(JSON.stringify({ typed: typed, at: at, later: n() })); }); }); });
  })`));
  check(fast.typed && fast.at > 0 && fast.later > 0, 'completion: the list asked for in the same frame as the last letter stays open ' + JSON.stringify(fast));
  await key('Escape', 'Escape', 27);
  await ev("(function () { const e = EP.App.editor(); e.selectAll(); })()");
  await insert(MAIN);
  await placeCaret('    cls(1);', 0);
  await insert('    let w: Pt = Pt { x: 1, y: 2 };\n    w.'); await wait("EP.App.editor().getValue().indexOf('    w.') >= 0", 5000);
  await popAsk('x');
  const members = await popRows();
  check(members.indexOf('x') >= 0 && members.indexOf('y') >= 0, 'completion: w. offers the fields of Pt, a struct of util.ember (' + members.join(', ') + ')');
  await key('Escape', 'Escape', 27);
  await ev("(function () { const e = EP.App.editor(); e.selectAll(); })()");
  await insert(MAIN); await sleep(300);
});

await sect('hint', async () => {
  await placeCaret('    cls(1);', 0);
  await insert('    clmp(1, 2, 3);\n'); await wait("/did you mean .clamp/i.test((document.querySelector('.ed-bubble') || {}).textContent || '')", 30000);   // a build under load takes longer than a fixed wait
  const hint = await ev("(document.querySelector('.ed-bubble') || {}).textContent || ''");   // the compiler itself says "did you mean 'clamp'" now (editor.js hintFor stays silent then)
  const bad = await ev("(document.getElementById('statusText') || {}).textContent");
  check(/did you mean .clamp/i.test(hint), 'hint: an unknown clmp() suggests clamp from util.ember (' + hint + ' | ' + bad + ')');
  await ev("(function () { const e = EP.App.editor(); e.selectAll(); })()");
  await insert(MAIN);
  await wait("document.getElementById('statusChip') && document.getElementById('statusChip').dataset.state === 'LIVE'", 30000);
});

await sect('sprite', async () => {
  // the Sprites tab shows the sprites of every file, and a new one goes where the others are, whatever file is open and wherever the caret stands
  await placeCaret('global px', 0);
  await clickSel('#btnSprite'); await wait("document.querySelectorAll('#spritesBody .sw-one').length === 2", 5000);
  const wall = await evj("Array.prototype.map.call(document.querySelectorAll('#spritesBody .sw-one'), function (b) { return b.dataset.id + ' ' + b.querySelectorAll('canvas').length; })");
  check(wall.join() === '0 1,1 1', 'sprite: the two sprites of art.ember are shown as pictures with their numbers (' + wall.join() + ')');
  await clickSel('#spritesBody .sw-one', 1); await wait('EP.SpriteUI && EP.SpriteUI.isOpen()', 8000);
  check((await activeName()) === 'art.ember' && (await ev('EP.SpriteUI._state().info ? EP.SpriteUI._state().info.id : -1')) === 1, 'sprite: a press on the second one opens the pixel editor on it, in its file');
  await key('Escape', 'Escape', 27); await wait('!EP.SpriteUI.isOpen()', 5000);
  check(await ev("document.getElementById('btnSprite').getAttribute('aria-selected') === 'true'"), 'sprite: Esc goes back to the wall');
  await clickText('.ws-tab', 'Code'); await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
  await clickSel('#btnSprite'); await clickSel('#spritesBody .sw-new'); await clickSel('#spritesBody [data-size="16x16"]'); await wait('EP.SpriteUI.isOpen()', 8000);
  const made = await evj("(function () { const b = EP.Sprite.scanAll(EP.App.editor().getValue()), l = b[b.length - 1], p = EP.Sprite.parse(EP.App.editor().getValue().slice(l.body[0], l.body[1])); return { file: EP.App.session().active, n: b.length, id: l.idText, w: p.w, h: p.h }; })()");
  check(made.file === 'art.ember' && made.n === 3 && made.id === '2' && made.w === 16 && made.h === 16, 'sprite: New sprite, 16 x 16: it stands behind the others in art.ember, with the next number ' + JSON.stringify(made));
  await wait("document.getElementById('statusChip').dataset.state === 'LIVE'", 20000);
  check((await ev('EP.App.state.errCount')) === 0, 'sprite: and the game still compiles');
  await key('Escape', 'Escape', 27); await wait('!EP.SpriteUI.isOpen()', 5000);
  check((await ev("document.querySelectorAll('#spritesBody .sw-one').length")) === 3, 'sprite: the wall shows it');
  await clickText('.ws-tab', 'Code'); await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
  await restage({ 'main.ember': MAIN, 'util.ember': UTIL, 'art.ember': ART }, 'main.ember');
});

await sect('music', async () => {
  await ev(tool('music'));
  check(await wait('EP.MusicUI && document.querySelector("#musicBody .mk-item, #musicBody .mk-empty button")', 8000), 'music: the panel loads');
  const tune = await ev("(function () { const M = EP.Music; return M.print(M.generate({ name: 'dusk', key: 5, mode: 6, mood: 'calm', tps: 10, bars: 2, seed: 3, drums: false, arp: true, lw: 1, lv: 7 })); })()");
  await ev(tool('code'));
  await restage({ 'main.ember': MAIN, 'util.ember': UTIL + '\n' + tune, 'art.ember': ART }, 'main.ember');
  await ev(tool('music'));
  await musicTextTab();
  await wait('document.querySelector("#musicBody .mk-item")', 8000);
  const rows = await evj(`Array.prototype.map.call(document.querySelectorAll('#musicBody .mk-item'), function (li) { return li.textContent; })`);
  check(rows.length === 1 && /^dusk - 2 bars/.test(rows[0]) && /util\.ember/.test(rows[0]), 'music: the list shows the tune of util.ember with its file (' + rows.join(' | ').slice(0, 120) + ')');
  await shot('f3_music_list');
  await clickSel('#musicBody .mk-open'); await waitActive('util.ember', 10000);
  check((await activeName()) === 'util.ember', 'music: Open on it shows util.ember (' + (await activeName()) + ')');
  const mrows = await evj(`Array.prototype.map.call(document.querySelectorAll('#musicBody .mk-item'), function (li) { return li.textContent; })`);
  check(mrows.length === 1 && !/util\.ember/.test(mrows[0]), 'music: with util.ember on screen its tune carries no file name (' + mrows.join(' | ').slice(0, 100) + ')');
  check((await ev("document.querySelector('#musicBody .mk-result').textContent")).indexOf('Opened tune_dusk') === 0, 'music: and the tune is loaded in the tool');
  await ev(tool('code'));
  await clickText('#fileTabs .ft-label', 'main.ember'); await waitActive('main.ember');
});

await sect('music_same_name', async () => {
  await ev(tool('code'));
  const tune = await ev("(function () { const M = EP.Music; return M.print(M.generate({ name: 'dusk', key: 5, mode: 6, mood: 'calm', tps: 10, bars: 2, seed: 3, drums: false, arp: true, lw: 1, lv: 7 })); })()");
  await restage({ 'main.ember': MAIN + '\n' + tune, 'util.ember': UTIL, 'art.ember': ART, 'spare.ember': tune }, 'main.ember');
  await ev(tool('music'));
  await musicTextTab();
  await wait('document.querySelector("#musicBody .mk-item")', 8000);
  const here = await evj(`(function () { const lis = Array.prototype.filter.call(document.querySelectorAll('#musicBody .mk-item'), function (li) { return !li.querySelector('.mk-item-file'); }); return lis.length; })()`);
  check(here === 1, 'music: a tune of the open file and one of the same name in spare.ember are both listed (' + here + ' without a file name)');
  await ev(`(function () { const lis = Array.prototype.filter.call(document.querySelectorAll('#musicBody .mk-item'), function (li) { return !li.querySelector('.mk-item-file'); }); lis[0].querySelector('.mk-open').click(); })()`);
  await wait("Array.prototype.some.call(document.querySelectorAll('#musicBody button'), function (b) { return /Update in code/.test(b.textContent); })", 5000);
  const label = await ev("Array.prototype.filter.call(document.querySelectorAll('#musicBody button'), function (b) { return /code|Open /.test(b.textContent) && /Update|Insert|Open /.test(b.textContent); }).map(function (b) { return b.textContent; }).join('|')");
  check(/Update in code/.test(label), 'music: with the tune in the open file the button reads Update in code (' + label + ')');
  await musicTab('Compose'); await clickText('#musicBody button', 'New seed'); await musicTextTab();
  const before = await ev('EP.App.session().texts["main.ember"]');
  await ev("Array.prototype.filter.call(document.querySelectorAll('#musicBody button'), function (b) { return b.textContent === 'Update in code'; })[0].click()");
  await wait("EP.App.session().texts['main.ember'] !== " + JSON.stringify(before), 5000);
  check((await activeName()) === 'main.ember', 'music: Update in code stays in main.ember and does not open the tune of spare.ember (' + (await activeName()) + ')');
  const result = await ev("document.querySelector('#musicBody .mk-result').textContent");
  check(!/^Opened tune_dusk/.test(result), 'music: and it did not switch to the other tune (' + result.slice(0, 90) + ')');
  check(/^Updated tune_dusk/.test(result) && !/already used/.test(result) && (await ev('EP.App.session().texts["main.ember"]')) !== before, 'music: the update works and changes main.ember although spare.ember holds a tune of that name (' + result.slice(0, 90) + ')');
  await ev(tool('code'));
  await restage({ 'main.ember': MAIN, 'util.ember': UTIL + '\n' + tune, 'art.ember': ART }, 'main.ember');
});

await sect('copy', async () => {
  await ev("(function () { window.__copied = null; navigator.clipboard.writeText = function (t) { window.__copied = t; return Promise.resolve(); }; })()");
  const copy = async (act) => { await clickSel('.dlg-share [data-act=' + act + ']'); await wait('window.__copied !== null', 2000); };
  const word = (act) => ev("document.querySelector('.dlg-share [data-act=" + act + "]').textContent");
  await clickSel('#btnShare'); await wait("document.querySelector('.dlg-share [data-act=code]')", 5000);
  await copy('code');
  const copied = await ev('window.__copied');
  const same = await ev(`(function () { const s = EP.App.session(), want = EP.CartFiles.bundleOf({ id: 'hello', entry: 'main.ember', files: s.texts }).text; return window.__copied === want; })()`);
  check(same && /^\/\/ --- begin import: util\.ember ---$/m.test(copied) && /^\/\/ --- begin import: art\.ember ---$/m.test(copied), 'copy: Copy the code of a game of three files holds the bundle with both begin markers');
  const back = await ev(`(function () { const r = EP.CartBundle.split(window.__copied, 'main.ember'); const s = EP.App.session(); return r.split && Object.keys(s.texts).every(function (p) { return r.files[p] === s.texts[p]; }); })()`);
  check(back, 'copy: pasted back, the markers split it into the same three files');
  check((await word('code')) === 'Copied', 'copy: the button says Copied');
  await wait("document.querySelector('.dlg-share [data-act=code]').textContent === 'Copy'", 3000);
  check((await word('code')) === 'Copy', 'copy: and goes back to its word');
  await ev('window.__copied = null');
  await copy('onefile');
  check((await ev('window.__copied')) === (await text()) && (await word('onefile')) === 'Copied', 'copy: Copy one file copies only the file on screen, and says so');
  await key('Escape', 'Escape', 27); await wait("!document.querySelector('.dlg-share')", 5000);
  await openList();
  await shot('f3_files_open');
  await closeList();
});

// HOMEFIRE ships as main.ember and parts (console/carts/homefire/): the tools reach across them as they do across a visitor's files
await sect('shipped', async () => {
  const dir = path.join(root, 'console', 'carts', 'homefire');
  const part = (n) => fs.readFileSync(path.join(dir, n), 'utf8');
  await g.nav('http://127.0.0.1:' + PORT + '/web/console/README.md'); await wipeKeys(); await g.nav(URL0);
  await wait('window.EP && EP.App && EP.App.state.loaded', 90000);
  await pickCart('homefire');
  check((await names()).join() === 'main.ember' && await wait('EP.App.state.loaded && EP.App.state.errCount === 0', 20000), 'shipped: HOMEFIRE opens on main.ember, with no errors');
  await ev('EP.App.editor().focus()');
  await keyMod('O', 'KeyO', 79, 2 | 8);
  check(await wait("document.querySelector('.ide-pick:not([hidden])')", 2000), 'shipped: Ctrl+Shift+O opens the symbol picker');
  await insert('item_name');
  await wait("Array.prototype.some.call(document.querySelectorAll('.ide-pick-opt .ide-opt-l'), function (e) { return e.textContent.indexOf('item_name') === 0; })", 5000);
  const rows = await pickerRows();
  check(rows.some((r) => r.name.indexOf('item_name') === 0 && r.at === 'text.ember:' + lineOf(part('text.ember'), 'fn item_name')), 'shipped: the picker finds a function of a part and shows its file and line (' + JSON.stringify(rows.map((r) => r.name.split('(')[0] + ' ' + r.at)) + ')');
  await key('Enter', 'Enter', 13); await waitActive('text.ember');
  check((await activeName()) === 'text.ember' && (await caretLine()) === lineOf(part('text.ember'), 'fn item_name'), 'shipped: Enter on item_name opens text.ember on its fn (' + (await activeName()) + ':' + (await caretLine()) + ')');
  await clickText('#statusText button.link', (await statusLinks())[0]); await waitActive('main.ember');
  check((await activeName()) === 'main.ember', 'shipped: Back returns to main.ember');
  await placeCaret('import "saves.ember"', 9);
  await key('F12', 'F12', 123); await waitActive('saves.ember');
  check((await activeName()) === 'saves.ember' && (await caretLine()) === 1, 'shipped: F12 on import "saves.ember" opens that part (' + (await activeName()) + ')');
  await openList(); await clickText('#fileTabs .ft-pick', 'actions.ember'); await waitActive('actions.ember');
  await placeCaret('make_path(tx, ty)', 3);
  await key('F12', 'F12', 123); await waitActive('room.ember');
  check((await activeName()) === 'room.ember' && (await caretLine()) === lineOf(part('room.ember'), 'fn make_path'), 'shipped: F12 on a call in actions.ember opens its fn in room.ember (' + (await activeName()) + ':' + (await caretLine()) + ')');
  await shot('shipped_goto_room');
  await ev("(function () { window.__copied = null; navigator.clipboard.writeText = function (t) { window.__copied = t; return Promise.resolve(); }; })()");
  await clickSel('#btnShare'); await clickSel('.dlg-share [data-act=code]'); await wait('window.__copied !== null', 2000);
  check((await ev('window.__copied')) === CT.readCart('homefire', root), 'shipped: Copy whole game on the stock cart copies the files as their author wrote them, joined');
  await key('Escape', 'Escape', 27); await wait("!document.querySelector('.dlg-share')", 5000);
  await g.nav('http://127.0.0.1:' + PORT + '/web/console/README.md'); await wipeKeys(); await g.nav(URL0);
  await wait('window.EP && EP.App && EP.App.state.loaded', 90000);
});

await sect('phone', async () => {
  await g.send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
  await g.send('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 5 });
  await restage({ 'main.ember': MAIN, 'util.ember': UTIL, 'art.ember': ART }, 'main.ember');
  await clickSel('.ph-tab:nth-child(5)'); await wait("document.querySelector('.ph-menu.ph-open')", 5000); await sleep(400);
  await clickSel('#btnShare'); await wait("document.querySelector('.dlg-share [data-act=code]')", 5000); await sleep(300);
  const geo = (act) => evj(`(function () { const b = document.querySelector('.dlg-share [data-act=${act}]'); if (!b) return null; b.scrollIntoView({ block: 'nearest' }); const r = b.getBoundingClientRect(), m = document.querySelector('.dlg-share').getBoundingClientRect(); return { w: r.width, h: r.height, inside: r.left >= m.left - 1 && r.right <= m.right + 1 && r.top >= m.top - 1 && r.bottom <= m.bottom + 1 }; })()`);
  const three = [await geo('code'), await geo('onefile')];
  check(three.every((b) => b && b.inside && b.h >= 44), 'phone: both copies are in the Share sheet for three files, inside it and tap targets ' + JSON.stringify(three));
  await shot('f3_phone_more');
  await ev("(function () { window.__copied = null; navigator.clipboard.writeText = function (t) { window.__copied = t; return Promise.resolve(); }; })()");
  await clickSel('.dlg-share [data-act=code]'); await wait('window.__copied !== null', 2000);
  check((await ev('window.__copied || ""')).indexOf('// --- begin import: util.ember ---') >= 0, 'phone: a tap on Copy copies the bundle');
  await g.nav('http://127.0.0.1:' + PORT + '/web/console/README.md'); await wipeKeys(); await g.nav(URL0); await wait('window.EP && EP.App && EP.App.state.loaded', 90000);
  await pickCart('hello');
  await clickSel('.ph-tab:nth-child(5)'); await wait("document.querySelector('.ph-menu.ph-open')", 5000); await sleep(400);
  await clickSel('#btnShare'); await wait("document.querySelector('.dlg-share [data-act=code]')", 5000);
  check((await geo('code')) && !(await geo('onefile')), 'phone: a game of one file has one Copy');
  await g.send('Emulation.setTouchEmulationEnabled', { enabled: false });
  await g.send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
});

check(errs().length === 0, 'no console errors' + (errs().length ? ': ' + errs().slice(0, 3).join(' | ') : ''));
console.log('checks: ' + checks + ', failures: ' + fails + ', load ' + load());
g.close(); srv.close(); await stopShell();
process.exit(fails ? 1 : 0);
