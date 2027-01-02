// node ui_check.mjs [repo_root] : the page as a whole, the way a person meets it (web/console: ui_kit, ui_workspace, ui_open, share_ui, ui_publish).
//   HS=/path/to/chromium OUT=/some/dir [PORT=9481 DBG=9491] [ONLY=regexp of section names] node tools/page_check/ui_check.mjs [repo_root]
// Sections: rows (nothing in the rows over the editor and in the dialogs wraps, is cut off or lies outside the window, at 1920, 1440, 1280, 1024 and 390, 360, 320 px,
// and everything there is big enough for a mouse or a finger), keys (every control of every tool has a name and is reached with the keyboard; dialogs take the focus, give
// it back and close with Esc), publish (from a page with a game to that game in the Market in at most five presses besides typing; a brand new game in five when signed in;
// signing in, closing, a reload and a refusal lose nothing that was typed), back (Android's Back closes what is on top, one thing at a time, and nothing is left in the history), market (a link to a game plays it and says whose it is; one that is gone says so; an update of a
// game without a picture gets one and says so), scores (the scoreboards in the Market: a list of a game's boards by the names of the game, nothing for a game with one board, a
// field where nobody knows them; times as times; with a mouse, a finger and the keyboard, light and dark).
// Controls: a row made too narrow, a button without a name and out of the keyboard's reach, a draft that was wiped: each is found.
// It runs the Market of tools/market/server.cjs on this computer, with a copy of its games and the sign-in for developers. Nothing reaches the real one.
import fs from 'node:fs';
import path from 'node:path';
import { createRequire } from 'node:module';
import { start, sleep } from './lib_author.mjs';
import { tool } from './person.mjs';
import { launch } from '../display/gl/cdp.mjs';

const S = start(9481, 9491), { check, root, OUT } = S;
const { createMarketServer } = createRequire(import.meta.url)(path.join(root, 'tools', 'market', 'server.cjs'));
const games = fs.mkdtempSync(path.join(OUT, 'games.'));
fs.cpSync(path.join(root, 'market', 'carts'), games, { recursive: true });
const market = createMarketServer({ cartsDir: games, staticWebDir: path.join(root, 'web', 'console'), allowDevAuth: true, rateLimitMax: 1000, env: { EMBER_NEW_AUTHOR_CARTS: '50' } });   // (a new account may have two games in its first week: here one account makes them all)
let slow = null;                                      // (url) => how this answer comes: { wait: ms } before it begins, { bits: n, gap: ms } in so many pieces, { dead: status }
let refusal = null;                                   // what the Market says to the next games instead of taking them
{ const real = market.listeners('request'); market.removeAllListeners('request');
  market.on('request', (a, b) => {
    const how = slow && slow(a.url);
    if (how && how.dead) { b.writeHead(how.dead); b.end(); return; }
    if (how) {
      if (how.bits) { const end = b.end.bind(b), write = b.write.bind(b), all = []; b.write = (x) => { all.push(Buffer.from(x)); return true; }; b.end = (x) => { if (x) all.push(Buffer.from(x)); const u = Buffer.concat(all), n = Math.ceil(u.length / how.bits); let k = 0; const next = () => { if (k >= u.length) { end(); return; } write(u.subarray(k, k + n)); k += n; setTimeout(next, how.gap); }; next(); }; }
      if (how.wait) { setTimeout(() => real.forEach((f) => f.call(market, a, b)), how.wait); return; }
    }
    if (/^\/two\/parts/.test(a.url)) { b.writeHead(404, { 'content-type': 'text/html; charset=utf-8' }); b.end(fs.readFileSync(path.join(root, 'tools', 'pages_404.html'))); return; }      // (as the site's host does)
    if (/^\/nothing-here(\?|$)/.test(a.url)) { b.writeHead(200, { 'content-type': 'text/html; charset=utf-8' }); b.end(fs.readFileSync(path.join(root, 'web', 'console', 'index.html'))); return; } if (refusal && a.method === 'POST' && a.url.endsWith('/carts')) { a.resume(); b.writeHead(refusal.status, { 'content-type': 'application/json' }); b.end(JSON.stringify({ ok: false, error: refusal.error })); } else real.forEach((f) => f.call(market, a, b)); }); }
await new Promise((ok) => market.listen(0, '127.0.0.1', ok));
const SITE = 'http://127.0.0.1:' + market.address().port + '/';
await S.begin();
const { ev, evj, wait } = S, q = (x) => JSON.stringify(x);

let presses = 0;
const press = async (sel, what) => { presses++; await S.pressEl(`Array.prototype.filter.call(document.querySelectorAll(${q(sel)}), function (e) { return e.getClientRects().length; })[0]`, what || sel); await sleep(60); };
const type = async (sel, text) => { await ev(`(function () { const e = document.querySelector(${q(sel)}); e.focus(); e.select(); })()`); await S.g.send('Input.insertText', { text }); await sleep(60); };
const esc = () => S.key('Escape', 'Escape', 27);
const loaded = () => wait("document.readyState === 'complete' && window.EP && EP.App && EP.App.state.loaded", 90000);
const go = async (query) => { await S.g.nav(SITE + (query || '')); return loaded(); };
const fresh = async (w, h, phone, query) => {
  await S.g.send('Network.clearBrowserCookies'); await S.setViewport(w, h, phone);
  await S.g.nav(SITE + '?first=1'); await ev('localStorage.clear()');
  return go(query || '?cart=hello');
};
const still = () => ev('new Promise(function (r) { requestAnimationFrame(function () { requestAnimationFrame(r); }); })');
const wideEnough = () => ev("!document.documentElement.classList.contains('ph')");

// what is wrong with the rows and the dialog on screen: [text]. A label broken over two lines, a label cut off, a thing outside the window, a thing over its neighbour, a row
// that became two, a target that is too small
const TROUBLE = (min) => `(function () {
  const bad = [], name = function (e) { return (e.id ? '#' + e.id : e.className) + ' "' + (e.getAttribute('aria-label') || e.textContent || e.value || '').trim().slice(0, 24) + '"'; };
  const seen = function (e) { return e.getClientRects().length > 0 && e.checkVisibility({ visibilityProperty: true }); };   // (what a closed <details> holds has a box, too)
  const rows = Array.prototype.filter.call(document.querySelectorAll('#toolbar, .ws-tabs, .codebar-tools, .topbar'), seen);
  rows.forEach(function (row) {
    const kids = Array.prototype.filter.call(row.querySelectorAll('button'), function (b) { return seen(b) && !b.closest('.pop'); }), box = kids.map(function (b) { return b.getBoundingClientRect(); });
    if (!kids.length) return;
    const mid = box.map(function (r) { return r.top + r.height / 2; });
    if (Math.max.apply(null, mid) - Math.min.apply(null, mid) > 6) bad.push('two rows: ' + (row.id || row.className));
    box.forEach(function (r, i) { if (i && r.left < box[i - 1].right - 0.5) bad.push(name(kids[i]) + ' lies over its neighbour'); });
  });
  const dlg = document.querySelector('.dlg-shade .dlg'), all = (dlg ? [dlg] : rows).concat(document.querySelector('.ph-bar-el') && !dlg ? [document.querySelector('.ph-bar-el')] : []);
  all.forEach(function (area) { Array.prototype.forEach.call(area.querySelectorAll('button, a.tb-btn, select, input:not([type=file])'), function (b) {
    if (!seen(b) || b.closest('.pop[hidden], .sr')) return;
    const r = b.getBoundingClientRect(), side = b.closest('.ws-tabs, .ft-scroll');          // (a strip that scrolls sideways may run on)
    if (!side && (r.left < -0.5 || r.right > innerWidth + 0.5)) bad.push(name(b) + ' is outside the window');
    if (b.tagName === 'BUTTON' && !b.matches('.og-game, .chip')) {
      const lines = [], w = document.createTreeWalker(b, NodeFilter.SHOW_TEXT);                 // where its words stand; what only a screen reader hears takes no room
      for (let n = w.nextNode(); n; n = w.nextNode()) { const t = document.createRange(); t.selectNodeContents(n); if (!n.data.trim() || n.parentNode.getBoundingClientRect().width < 2) continue;
        Array.prototype.forEach.call(t.getClientRects(), function (x) { if (x.width > 1) lines.push(x.top + x.height / 2); }); }
      if (lines.length && Math.max.apply(null, lines) - Math.min.apply(null, lines) > 9) bad.push(name(b) + ' is broken over two lines');
      if (b.scrollWidth > b.clientWidth + 1 && !b.matches('#btnGame')) bad.push(name(b) + ' is cut off');
    }
    const small = b.matches('input[type=checkbox], input[type=radio]') ? b.closest('label') || b : b, s = small.getBoundingClientRect();
    if (!small.matches('.link, .ft-close') && !small.closest('.sr') && s.width > 1 && (s.height < ${min} - 0.5)) bad.push(name(b) + ' is ' + Math.round(s.height) + ' px high');
  }); });
  if (document.documentElement.scrollWidth > innerWidth) bad.push('the page scrolls sideways');
  return Array.from(new Set(bad));
})()`;

await S.section('rows', async () => {
  for (const [w, h, phone] of [[1920, 1080], [1440, 900], [1280, 800], [1024, 768], [390, 844, true], [360, 740, true], [320, 568, true]]) {
    check(await fresh(w, h, phone), w + ' px: the page is there');
    check((await wideEnough()) === !phone, w + ' px: ' + (phone ? 'the phone\'s page' : 'the wide page'));
    const min = phone ? 44 : 32;
    const look = async (what) => { await still(); const bad = await evj(TROUBLE(min)); check(bad.length === 0, w + ' px, ' + what + ': one line each, whole, inside the window, ' + min + ' px or more' + (bad.length ? ': ' + bad.slice(0, 6).join('; ') : '')); };
    await look('the page');
    if (phone) { await press('.ph-tab:nth-child(2), .ph-fab'); await wait("EP.App.phone.stack()[0] === 'code'", 3000); await look('the code'); await ev('EP.App.phone.closeAll()'); await wait('EP.App.phone.stack().length === 0', 3000); }
    const open = async (sel, dlg) => {
      if (phone) { await press('.ph-tab:nth-child(5), .ph-fab'); if (await ev("!document.querySelector('.ph-menu.ph-open')")) await press('.ph-head > .ph-ibtn:last-child'); await still(); }
      await press(sel); check(await wait(`document.querySelector(${q(dlg)})`, 8000), w + ' px: ' + sel + ' opens ' + dlg);
    };
    const shut = async () => { await esc(); await wait("!document.querySelector('.dlg-shade')", 3000); if (phone) { await ev('EP.App.phone.closeAll()'); await wait('EP.App.phone.stack().length === 0', 3000); } };
    await open('#btnGame', '.dlg-open-game'); await look('Open'); await S.shot('open_' + w); await shut();
    await open('#btnShare', '.dlg-share'); await wait("!/Making the link/.test(document.querySelector('.dlg-share').textContent)", 10000); await look('Share'); await S.shot('share_' + w);
    await press('#btnPublish'); await wait("document.querySelector('.dlg-publish #pb-title')", 8000); await look('Publish'); await S.shot('publish_' + w); await shut();
    await open(phone ? '#phScreen' : '#btnFx', '.dlg-screen'); await look('Screen and sound'); await shut();
    if (w === 1280) {                                                     // the control: the same look at a row that has no room
      await ev("(function () { const s = document.createElement('style'); s.id = 'ctl'; s.textContent = '#toolbar { width: 260px; flex-wrap: wrap; }'; document.head.appendChild(s); })()"); await still();
      const bad = await evj(TROUBLE(min));
      check(bad.length > 0, 'control: a row that is too narrow is found (' + bad.slice(0, 2).join('; ') + ')');
      await ev("document.getElementById('ctl').remove()");
    }
  }
});

// every control on screen that can be used: a name, and a place in the keyboard's round. Of a group of radios one is in the round, of a list of tabs the one that is on
const CONTROLS = (area) => `(function () {
  const list = [], root = document.querySelector(${q(area)});
  Array.prototype.forEach.call(root.querySelectorAll('button, a[href], input, select, textarea, summary, [role=button], [role=slider], [role=tab], [contenteditable=true]'), function (e) {
    if (!e.getClientRects().length || !e.checkVisibility({ visibilityProperty: true }) || e.disabled || e.closest('[inert], [hidden], [aria-hidden=true]')) return;
    const lab = e.labels && e.labels.length ? e.labels[0].textContent : '', by = (e.getAttribute('aria-labelledby') || '').split(' ').map(function (i) { const n = document.getElementById(i); return n ? n.textContent : ''; }).join(' ');
    const name = (e.getAttribute('aria-label') || by.trim() || lab || e.textContent || e.getAttribute('title') || e.getAttribute('placeholder') || '').trim();
    if (!e.__ctl) e.__ctl = ++window.__ctls;
    const roving = e.matches('[role=tab], [role=radio], [role=option], [role=gridcell], [role=menuitem]') && e.tabIndex < 0, radio = e.type === 'radio' && !e.checked && root.querySelector('input[type=radio][name="' + e.name + '"]:checked');
    list.push({ id: e.__ctl, name: name, what: e.tagName.toLowerCase() + (e.id ? '#' + e.id : e.className ? '.' + String(e.className).split(' ')[0] : '') + ' "' + name.slice(0, 30) + '"', skip: !!(roving || radio) });
  });
  return list;
})()`;
const HERE = "(function () { const a = document.activeElement; if (a && !a.__ctl) a.__ctl = ++window.__ctls; return a && a !== document.body ? a.__ctl : 0; })()";
// Tab from the top of the page until the round is through; the code takes Tab for itself and gives it back after Esc
async function round(most = 400, back = 0) {                              // back: 8 (Shift) goes the other way round
  const met = new Set(); let none = 0;
  await ev("(function () { if (document.activeElement) document.activeElement.blur(); window.getSelection().removeAllRanges(); const a = document.body; a.tabIndex = -1; a.focus(); a.removeAttribute('tabindex'); })()");
  for (let i = 0; i < most; i++) {
    const edit = await ev("!!window.EP && !!EP.App.editor() && document.activeElement === EP.App.editor().textarea");
    if (edit) for (const t of ['rawKeyDown', 'keyUp']) await S.g.send('Input.dispatchKeyEvent', { type: t, key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 });
    for (const t of ['rawKeyDown', 'keyUp']) await S.g.send('Input.dispatchKeyEvent', { type: t, key: 'Tab', code: 'Tab', windowsVirtualKeyCode: 9, nativeVirtualKeyCode: 9, modifiers: back });
    const at = await ev(HERE);
    if (!at) { if (++none > 2) break; continue; }
    if (met.has(at) && i > 3 && none) break;
    met.add(at);
  }
  return met;
}
const judge = async (what, area, most) => {
  const list = await evj(CONTROLS(area)), met = await round(most);
  if (list.some((c) => !c.skip && !met.has(c.id))) (await round(20, 8)).forEach((i) => met.add(i));   // what stands behind the code: Esc leads from the code to the console, so it is reached from the end of the page
  const nameless = list.filter((c) => !c.name), missed = list.filter((c) => !c.skip && !met.has(c.id));
  return { n: list.length, nameless, missed, say: what + ' (' + list.length + ' controls)' + (nameless.length ? ', without a name: ' + nameless.slice(0, 5).map((c) => c.what).join(', ') : '') + (missed.length ? ', not reached: ' + missed.slice(0, 6).map((c) => c.what).join(', ') : '') };
};

await S.section('keys', async () => {
  await fresh(1440, 900, false);
  await ev('window.__ctls = 0');
  for (const t of ['code', 'sprites', 'map', 'palette', 'music', 'saves', 'docs', 'log']) {
    await ev(tool(t));
    if (t === 'music') await wait("document.querySelector('#musicBody button')", 20000); if (t === 'docs') await wait("document.querySelector('#docsRoot .dx-main')", 20000);
    await still();
    const r = await judge(t, 'body');
    check(r.n > 10 && !r.nameless.length && !r.missed.length, 'keys: in ' + r.say + ': each has a name and is reached with Tab');
  }
  // the last change of the game is taken back from every tab, with the keys and with the button a person sees; the control: a field that is being typed in keeps Ctrl+Z for itself
  for (const t of ['sprites', 'map', 'palette', 'music', 'saves', 'docs', 'log']) {
    await ev(tool('code')); const t0 = await ev('EP.App.editor().getValue()');
    await ev("(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.setSelectionRange(0, 0); document.execCommand('insertText', false, '// ' + Math.random() + '\\n'); })()"); const t1 = await ev('EP.App.editor().getValue()');
    await ev(tool(t)); await still(); await ev('document.activeElement && document.activeElement.blur()');
    await S.key('z', 'KeyZ', 90, 2); const a = (await ev('EP.App.editor().getValue()')) === t0;
    await press('#wsRedo'); const b = (await ev('EP.App.editor().getValue()')) === t1;
    await press('#wsUndo'); const c = (await ev('EP.App.editor().getValue()')) === t0;
    check(t0 !== t1 && a && b && c, 'keys: in ' + t + ' Ctrl+Z, Redo and Undo take the last change of the game back and bring it again ' + JSON.stringify([a, b, c]));
  }
  { const t0 = await ev('EP.App.editor().getValue()'); await ev(tool('docs')); await ev("document.querySelector('#docsRoot input').focus()"); await S.g.send('Input.insertText', { text: 'spr' }); await S.key('z', 'KeyZ', 90, 2);
    check((await ev('EP.App.editor().getValue()')) === t0, 'control: Ctrl+Z in a field that is typed in leaves the game alone'); await ev("(function () { const i = document.querySelector('#docsRoot input'); i.value = ''; i.dispatchEvent(new Event('input', { bubbles: true })); i.blur(); })()"); }
  // the tabs themselves: arrows go along them, Enter opens
  await ev("document.getElementById('tabLog').focus()"); await S.key('Home', 'Home', 36); await S.key('ArrowRight', 'ArrowRight', 39);
  check(await ev("document.activeElement.id === 'btnSprite'"), 'keys: the arrows go along the tabs (' + await ev('document.activeElement.id') + ')');
  await S.key('Enter', 'Enter', 13); await S.g.send('Input.dispatchKeyEvent', { type: 'char', text: '\r' }); await still();
  if (!(await ev("document.getElementById('spritesPanel').open"))) { await S.g.send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13, text: '\r' }); await S.g.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13 }); await still(); }
  check(await ev("document.getElementById('spritesPanel').open"), 'keys: Enter opens the tab');
  // the dialogs: focus goes in, each control is named and reached, Esc closes and the focus is back where it came from
  for (const [btn, dlg] of [['btnGame', '.dlg-open-game'], ['btnShare', '.dlg-share'], ['btnFx', '.dlg-screen']]) {
    await ev(`document.getElementById('${btn}').focus()`);
    await S.g.send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13, text: '\r' }); await S.g.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13 });
    await wait(`document.querySelector(${q(dlg)})`, 5000); await sleep(200);
    check(await ev(`!!document.activeElement.closest(${q(dlg)})`), 'keys: ' + btn + ' opens its dialog with Enter and the focus is in it');
    const r = await judge(dlg, dlg, 120);
    check(r.n > 2 && !r.nameless.length && !r.missed.length, 'keys: ' + r.say + ': each has a name and is reached with Tab');
    await ev(`document.querySelector('${dlg} button').focus()`); await esc();
    check(await ev(`!document.querySelector(${q(dlg)}) && document.activeElement.id === '${btn}'`), 'keys: Esc closes it and the focus is back on ' + btn + ' (' + await ev('document.activeElement.id || document.activeElement.className') + ')');
  }
  // the control: a button nobody named, out of the round
  await ev(tool('log')); await ev("(function () { const b = document.createElement('button'); b.tabIndex = -1; b.id = 'ctlButton'; b.style.cssText = 'width:30px;height:30px'; document.getElementById('logPanel').appendChild(b); })()");
  const c = await judge('the control', 'body');
  check(c.nameless.length === 1 && c.missed.length === 1, 'control: a button without a name that Tab does not reach is found (' + c.say + ')');
  await ev("document.getElementById('ctlButton').remove()");
});

const inMarket = async (slug) => (await (await fetch(SITE + 'api/v1/index.json')).json()).carts.filter((c) => c.slug === slug)[0] || null;
const EDIT = (t) => `(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.setSelectionRange(0, 0); document.execCommand('insertText', false, ${q(t)}); })()`;
const publishOpen = () => wait("document.querySelector('.dlg-publish #pb-title') && document.querySelector('.dlg-publish [data-act=publish]')", 20000);
const field = (id) => ev(`(document.getElementById('${id}') || {}).value`);
const mainWord = () => ev("document.querySelector('.dlg-publish [data-act=publish]').textContent");
// the button of the publish page, and the question an update asks after it: -> what was asked, or ''
const send = async (yes = true) => { await press('.dlg-publish [data-act=publish]'); await wait("document.querySelector('.dlg-ask, .pb-done, .pb-err:not([hidden])')", 12000); const t = await ev("(document.querySelector('.dlg-ask .dlg-text') || { textContent: '' }).textContent"); if (t && yes) await press('.dlg-ask [data-value=yes]'); return t; };
const out = () => wait("document.querySelector('.dlg-publish .pb-done, .dlg-publish.pb-done, .pb-done')", 20000);

await S.section('publish', async () => {
  for (const [w, h, phone, title, slug] of [[1280, 800, false, 'Comet Rider', 'comet_rider'], [390, 844, true, 'Moon Rider', 'moon_rider']]) {
    const T = (x) => 'publish, ' + w + ' px: ' + x;
    await fresh(w, h, phone); await ev(EDIT('// my own\n'));
    presses = 0;
    if (phone) { await press('.ph-tab:nth-child(5)'); await wait("document.querySelector('.ph-menu.ph-open')", 3000); }
    await press('#btnShare'); await wait("document.querySelector('.dlg-share #btnPublish')", 5000); await press('#btnPublish');
    check(await publishOpen(), T('Share, then Publish, opens the page for it'));
    check((await mainWord()) === 'Sign in to publish', T('signed out, the button says so (' + await mainWord() + ')'));
    await type('#pb-title', title); await type('#pb-line', 'Hop from star to star and do not look down.');
    await press('.dlg-publish [data-act=publish]');                       // the way to the sign-in and back
    await wait('document.readyState !== "complete" || !document.querySelector(".dlg-publish")', 5000); await loaded();
    check(await publishOpen(), T('after signing in the same page is open again'));
    check((await field('pb-title')) === title && /Hop from star/.test(await field('pb-line')), T('and what was typed is there (' + await field('pb-title') + ')'));
    await wait("document.querySelector('.dlg-publish [data-act=publish]').textContent === 'Publish'", 10000);
    await press('.dlg-publish [data-act=publish]');
    check(await out(), T('it is out: the page says so'));
    const c = await inMarket(slug);
    check(!!c && c.title === title && c.version === '1.0.0' && c.has_icon === true, T('the Market has it, with its picture ' + JSON.stringify(c && [c.slug, c.title, c.version, c.has_icon])));
    check(presses <= 5, T('from a page with a game to that game in the Market: ' + presses + ' presses besides typing'));
    check(/market_cart=/.test(await ev("document.querySelector('.pb-link').value")), T('its link is there to copy'));
    await S.shot('published_' + w);
  }
  // signed in, a brand new game: five
  await S.setViewport(1280, 800, false); await go('?cart=hello'); presses = 0;
  await press('#btnGame'); await press('.dlg-open-game [data-act=new]'); await wait("document.querySelector('.dlg-ask .dlg-input')", 5000);
  await type('.dlg-ask .dlg-input', 'Paper Kite');
  await S.g.send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13, text: '\r' }); await S.g.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13 });
  check(await wait("EP.App.state.cartId === 'my_paper_kite' && EP.App.state.loaded", 10000), 'publish: a new game, named and opened');
  await press('#btnShare'); await wait("document.querySelector('.dlg-share #btnPublish')", 5000); await press('#btnPublish'); await publishOpen();
  check((await field('pb-title')) === 'Paper Kite', 'publish: its name is its title');
  await press('.dlg-publish [data-act=publish]');
  check((await out()) && !!(await inMarket('paper_kite')) && presses <= 5, 'publish: a brand new game is in the Market after ' + presses + ' presses besides typing its name');

  // the next version: it says so, nothing typed is lost by closing, by a reload or by a refusal
  await esc(); await press('#btnShare'); await wait("document.querySelector('.dlg-share #btnPublish')", 5000); await press('#btnPublish'); await publishOpen();
  check((await ev("document.querySelector('.dlg-publish h2').textContent")) === 'Update Paper Kite' && /^Version 1 is in the Market\. This will be version 2\.$/.test(await ev("document.querySelector('.pb-now').textContent")) && (await mainWord()) === 'Publish update', 'publish: the second time it is an update, version 2');
  await type('#pb-news', 'A longer tail.'); await type('#pb-line', 'Fly it as high as the thread goes.');
  await esc(); await wait("!document.querySelector('.dlg-publish')", 3000);
  await go('?cart=hello'); await press('#btnGame'); await press('.dlg-open-game [data-game=my_paper_kite]'); await wait("EP.App.state.cartId === 'my_paper_kite' && EP.App.state.loaded", 10000);
  const shown = () => ev("[EP.App.state.cartId].concat(Array.prototype.map.call(document.querySelectorAll('.dlg h2'), function (x) { return x.textContent; })).join(' | ')");
  const reopen = async () => { await press('#btnShare'); await wait("document.querySelector('.dlg-share #btnPublish')", 5000); await press('#btnPublish'); await publishOpen(); };
  await reopen();
  check((await field('pb-news')) === 'A longer tail.' && /as the thread goes/.test(await field('pb-line')), 'publish: closed and the page loaded anew, both sentences are still there (' + await shown() + ')');
  refusal = { status: 403, error: 'this name was used by another cart; ask an admin' };
  await send();
  check(await wait("!document.getElementById('pb-title-err').hidden && /Give yours another title/.test(document.getElementById('pb-title-err').textContent)", 8000), 'publish: a refusal about the name stands at the title, in a sentence (' + await ev("document.getElementById('pb-title-err').textContent") + ')');
  check((await field('pb-news')) === 'A longer tail.' && !/cart|admin/.test(await ev("document.getElementById('pb-title-err').textContent")), 'publish: and nothing typed is gone, nothing of the server\'s words is shown');
  refusal = null;
  await send(); await out();
  { const c = await inMarket('paper_kite'); check(!!c && c.version === '2.0.0' && c.changelog === 'A longer tail.', 'publish: the same button sends it after that: version 2 is out ' + JSON.stringify(c && [c.version, c.changelog])); }
  // the control: a draft that is wiped is missed
  await esc(); await reopen(); await type('#pb-line', 'Gone in a moment.'); await sleep(400); await esc();
  await ev("localStorage.removeItem('ember-pocket:v1:publish:my_paper_kite')"); await go('?cart=my_paper_kite'); await wait("EP.App.state.cartId === 'my_paper_kite'", 10000); await reopen();
  check((await field('pb-line')) !== 'Gone in a moment.', 'control: with the kept text taken away the sentence is gone (' + await field('pb-line') + ')');
  await esc();
});

await S.section('back', async () => {
  const AWAY = SITE + 'api/v1/index.json', url = () => ev('location.pathname'), gone = () => wait(`document.contentType !== 'text/html' || !window.EP`, 8000), back = async () => { await ev('setTimeout(function () { history.back(); }, 0)'); await sleep(250); };
  const open = () => evj("Array.prototype.map.call(document.querySelectorAll('.dlg'), function (d) { return d.className.replace('dlg ', ''); })"), settled = () => wait('!(history.state && history.state.epOpen)', 5000);
  for (const [w, h, phone] of [[1280, 800, false], [390, 844, true]]) {
    const T = (x) => 'back, ' + w + ' px: ' + x;
    await fresh(w, h, phone); await S.g.nav(AWAY); await go('?cart=hello'); await S.press(5, 5);
    const more = async () => { if (phone) { await press('.ph-tab:nth-child(5)'); await wait("document.querySelector('.ph-menu.ph-open')", 3000); } };
    await more(); await press('#btnShare'); await wait("document.querySelector('.dlg-share')", 5000); await sleep(150);
    await back(); check((await open()).length === 0 && (await url()) === '/' && (!phone || await ev("EP.App.phone.stack().join() === 'menu'")), T('Back closes the dialog and nothing else'));
    check(await settled(), T('and leaves no entry behind'));
    if (phone) { await back(); check(await ev('EP.App.phone.stack().length === 0') && (await url()) === '/', T('Back closes the sheet under it')); }
    // the address that is written while something is open is the one that stays when it is closed (by a button and by Back)
    { const q = (x) => ev("EP.Ui.address(location.pathname + '?" + x + "')"), at = []; await more(); if (phone) await settled(); await press('#btnGame'); await wait("document.querySelector('.dlg-open-game')", 5000); await sleep(150);
      await q('kept=1'); await esc(); if (phone) { await ev('EP.App.phone.closeAll()'); await wait('EP.App.phone.stack().length === 0', 4000); } await settled(); await sleep(300); at.push(await ev('location.search'));
      await more(); await press('#btnGame'); await wait("document.querySelector('.dlg-open-game')", 5000); await sleep(150); await q('kept=2'); await back(); if (phone) await back(); await sleep(200); at.push(await ev('location.search')); await q('first=1');
      check(at.join() === '?kept=1,?kept=2', T('the address written while something is open stays when it is closed ' + JSON.stringify(at))); }
    // a game of one's own, and its small list over the Open panel: one at a time
    await more(); await press('#btnGame'); await wait("document.querySelector('.dlg-open-game')", 5000); await press('.dlg-open-game [data-act=new]'); await wait("document.querySelector('.dlg-ask .dlg-input')", 5000); await type('.dlg-ask .dlg-input', 'Back and Forth'); await press('.dlg-ask .tb-main');
    await wait("EP.App.state.cartId === 'my_back_and_forth' && EP.App.state.loaded", 10000); if (phone) { await ev('EP.App.phone.closeAll()'); await wait('EP.App.phone.stack().length === 0', 4000); }
    await settled(); await more(); await press('#btnGame'); await wait("document.querySelector('.dlg-open-game')", 5000); await press('.dlg-open-game .og-more > .tb-btn'); await sleep(200);
    const list = () => ev("!!document.querySelector('.dlg-open-game .og-more .menu:not([hidden])')"), was = await list(); await back(); const then = [await list(), (await open()).length]; await back();
    check(was && !then[0] && then[1] === 1 && (await open()).length === 0 && (await url()) === '/', T('a list over a dialog: Back closes the list, the next one the dialog ' + JSON.stringify([was, then, await open()])));
    if (phone) { await ev('EP.App.phone.closeAll()'); await wait('EP.App.phone.stack().length === 0', 4000); }
    // closed in other ways, again and again: the X, Esc, a choice that opens a game
    for (let i = 0; i < 3; i++) { await more(); await press('#btnShare'); await wait("document.querySelector('.dlg-share')", 5000); await sleep(120); if (i % 2) await esc(); else await press('.dlg-share .dlg-x'); await settled(); if (phone) { await ev('EP.App.phone.closeAll()'); await wait('EP.App.phone.stack().length === 0', 4000); } }
    await more(); await press('#btnGame'); await wait("document.querySelector('.dlg-open-game [data-game=mosskeep]')", 5000); await sleep(150); await press('.dlg-open-game [data-game=mosskeep]'); await wait("EP.App.state.cartId === 'mosskeep' && EP.App.state.loaded", 20000); await settled(); await sleep(300);
    if (!phone) { await press('#btnMore'); await sleep(150); await back(); check(await ev("document.getElementById('morePop').hidden") && (await url()) === '/', T('Back closes the list of the three dots')); await settled(); }
    check(await ev("EP.App.state.cartId === 'mosskeep' && !document.querySelector('.dlg') && EP.App.phone.stack().length === 0"), T('a game chosen in the list is open, and every sheet is closed'));
    await back(); check(await gone() && (await ev('location.href')) === AWAY, T('after all that one more Back leaves the page: nothing was left in the history (' + await ev('location.href') + ')'));
  }
  // the control: without the entry Back leaves the page with the dialog open
  await S.g.nav(AWAY); await S.setViewport(1280, 800, false); await go('?cart=hello'); await S.press(5, 5); await ev('history.pushState = function () {}; 1');
  await press('#btnShare'); await wait("document.querySelector('.dlg-share')", 5000); await sleep(150); await back(); check(await gone(), 'control: a page that adds no entry is left by Back');
});

await S.section('market', async () => {
  // a game put there without a picture, as an older page did
  await fresh(1280, 800, false); await ev(EDIT('// bare\n'));
  await S.g.nav(SITE + 'api/v1/auth/login?provider=dev&return_to=%2F'); await loaded();
  const sent = await ev(`(async function () { const me = await (await fetch('/api/v1/auth/me')).json(); const r = await fetch('/api/v1/carts', { method: 'POST', credentials: 'same-origin', headers: { 'Content-Type': 'application/json', 'X-CSRF-Token': me.csrf_token || (me.user && me.user.csrf_token) || '' },
    body: JSON.stringify({ kind: 'game', slug: 'bare_bones', title: 'Bare Bones', author: me.user.handle, tag: 'GAME', version: '1.0.0', version_code: 10000, min_runtime_version: 10000, summary: 'No picture yet.', changelog: '', source: '@entry fn entry() { cls(3); }\\n@on_tick fn tick() { cls(3); }\\n' }) }); return r.status + ' ' + await r.text(); })()`);
  const bare = await inMarket('bare_bones');
  check(!!bare && !bare.has_icon, 'market: a game without a picture is there (' + String(sent).slice(0, 90) + ')');

  // its link plays it at once, in a browser that never saw it, and says whose it is
  await fresh(1280, 800, false, '?market_cart=bare_bones');
  check(await wait("!document.getElementById('previewBar').hidden && /^Bare Bones by .+, from the Market\\./.test(document.getElementById('previewBar').textContent)", 20000), 'market: its link opens the game and says its name and its author (' + await ev("document.getElementById('previewBar').textContent") + ')');
  const id = await ev('EP.App.state.cartId'), f0 = await ev('EP.App.M._ec_stat(0)');
  check(/bare_bones/.test(id) && !(await ev("!!document.querySelector('.dlg-shade')")) && await wait('EP.App.M._ec_stat(0) > ' + f0, 10000), 'market: it runs, and no window lies over it (' + id + ')');
  await S.shot('market_link');
  await press('#previewBar button'); check(await wait("document.querySelector('.ep-mkt-list .gm-focus')", 8000), 'market: More in the Market opens the Market at that game'); await esc();
  await press('#btnGame'); await press('.dlg-open-game [data-game=hello]'); await wait("EP.App.state.cartId === 'hello' && EP.App.state.loaded", 10000);
  check((await ev("document.getElementById('previewBar').hidden")) && !/market_cart/.test(await ev('location.search')), 'market: with another game open the line is gone, and so is the game from the address (' + await ev('location.search') + ')');
  // on a phone the same, as the button over the bar
  await fresh(390, 844, true, '?market_cart=bare_bones');
  check(await wait("document.querySelector('.ph-chip') && !document.querySelector('.ph-chip').hidden && /^Bare Bones by .+ Market$/.test(document.querySelector('.ph-chip').textContent)", 20000), 'market: on a phone the name and the author stand over the bar (' + await ev("(document.querySelector('.ph-chip') || {}).textContent") + ')');
  await S.shot('market_link_phone');
  // one that is not there
  await fresh(1280, 800, false, '?market_cart=no_such_game');
  check(await wait("/not there any more/.test((document.querySelector('.dlg-ask h2') || {}).textContent || '')", 20000), 'market: a link to a game that is gone says so in a sentence');
  await S.shot('market_gone'); await press('.dlg-ask .tb-main'); check(await wait("document.querySelector('.ep-mkt-list .gm-card, .ep-mkt-list [data-slug]')", 8000), 'market: and shows the Market instead'); await esc();

  // the update of that game: the page takes a picture and says so
  await S.g.nav(SITE + 'api/v1/auth/login?provider=dev&return_to=%2F%3Fcart%3Dhello'); await loaded(); await ev(EDIT('// bare, again\n'));
  await ev(`(function () { localStorage.setItem('ember-pocket:v1:publish:hello', JSON.stringify({ title: 'Bare Bones', line: 'Now with one.', kind: 'GAME', live: 'bare_bones' })); })()`);   // what this browser keeps of a game it published
  await press('#btnShare'); await wait("document.querySelector('.dlg-share #btnPublish')", 5000); await press('#btnPublish'); await publishOpen();
  check(await wait("/has no picture in the Market yet/.test(document.querySelector('.dlg-publish').textContent)", 8000), 'market: an update of a game without a picture says that it gets this one');
  await send(); await out();
  { const c = await inMarket('bare_bones'); check(!!c && c.has_icon === true && c.version === '2.0.0', 'market: and then it has one ' + JSON.stringify(c && [c.version, c.has_icon])); }
});

await S.section('scores', async () => {
  // the two games of the site whose values are no plain numbers, beside the Market's own (one board each) and two games from the community: one whose boards nobody can name, and one that
  // names them at the top of its text
  const crypto = await import('node:crypto');
  const put = (slug, title, text) => { const dir = path.join(games, slug); fs.mkdirSync(dir, { recursive: true }); fs.writeFileSync(path.join(dir, 'cart.ember'), text);
    fs.writeFileSync(path.join(dir, 'meta.json'), JSON.stringify({ kind: 'game', slug, title, author: 'check', tag: 'GAME', summary: 'For the scores.', version: '1.0.0', version_code: 10000, min_runtime_version: 10000, size_bytes: Buffer.byteLength(text), sha256: crypto.createHash('sha256').update(text).digest('hex') })); };
  for (const [slug, title] of [['wildfire_karts', 'Wildfire Karts'], ['ember_brawl', 'Ember Brawl']]) put(slug, title, fs.readFileSync(path.join(root, 'console', 'carts', slug + '.ember'), 'utf8'));
  put('lap_trial', 'Lap Trial', '// @board main time "ONE LAP" from 600\n// @board wild points "WILD CUP"\n@on_tick fn tick() { cls(1); }\n');
  put('plain_trial', 'Plain Trial', '@on_tick fn tick() { cls(1); if (btnp(4)) { lb_board("lap"); lb_submit("AAA", 1); } }\n');
  const post = async (slug, board, tag, score) => { const r = await fetch(SITE + 'api/v1/leaderboards/' + slug, { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ tag, board, score }) }); if (!r.ok) throw new Error(slug + ' ' + board + ': ' + await r.text()); };
  for (const [tag, v] of [['OWL', 22608], ['ACE', 20715], ['MOSS', 20823], ['KIT', 21073], ['TUX', 21222]]) await post('wildfire_karts', 'main', tag, v);
  for (const [tag, v] of [['ACE', 4398], ['EMB', 4457], ['ZED', 4801]]) await post('wildfire_karts', 'track1', tag, v);
  for (const [tag, v] of [['PIX', 304120], ['ACE', 507355], ['MOSS', 506355], ['ZED', 405010], ['IVY', 101085]]) await post('ember_brawl', 'main', tag, v);
  await post('star_hopper', 'main', 'ACE', 4210);
  for (const [tag, v] of [['ACE', 1234], ['ZED', 987], ['EMB', 1100]]) await post('lap_trial', 'main', tag, v);
  const said = () => ev("Array.prototype.map.call(document.querySelectorAll('.dlg .ep-pub-table tr'), function (r) { return Array.prototype.map.call(r.children, function (c) { return c.textContent; }).join(' '); }).join(' | ')");
  // Scores of the first game in the list: beside Play on a wide page, behind the three dots of the game on a phone
  const pressScores = async (of) => {
    if (await ev("(function () { const d = document.querySelector('.ep-mkt-list .gm-card .gm-rest > .tb-icon'); return !!d && d.getClientRects().length > 0; })()")) { await S.pressEl("document.querySelector('.ep-mkt-list .gm-card .gm-rest > .tb-icon')", 'the three dots of ' + of); await still(); }
    await S.pressEl(`Array.prototype.filter.call(document.querySelectorAll('.ep-mkt-list .gm-card button'), function (b) { return b.textContent === 'Scores'; })[0]`, 'Scores of ' + of);
  };
  const words = () => ev("(document.querySelector('.dlg .ep-mkt-lb-host') || {}).textContent || ''");
  for (const [w, h, phone] of [[1280, 800, false], [390, 844, true], [320, 568, true]]) for (const theme of ['light', 'dark']) {
    await fresh(w, h, phone, '?cart=hello'); await ev(`document.documentElement.setAttribute('data-theme', '${theme}')`);
    const at = `scores, ${w} px, ${theme}: `;
    // the way a person goes: the Market, the game, its scores
    const scores = async (title) => {
      if (await ev("!!document.querySelector('.ep-mkt-lb-host')")) await press('.dlg .ep-mkt-controls > button');        // back to the Market
      else { if (phone) { await press('.ph-tab:nth-child(5), .ph-fab'); if (await ev("!document.querySelector('.ph-menu.ph-open')")) await press('.ph-head > .ph-ibtn:last-child'); await still(); } await press('.auth-market-btn'); }
      await wait("document.querySelector('.ep-mkt-list .gm-card')", 10000); await type('.ep-mkt-search', title); await still();
      await pressScores(title);
      return wait("document.querySelector('.ep-pub-table') || /No scores/.test((document.querySelector('.ep-mkt-lb-host') || {}).textContent || '')", 10000);
    };
    check(await scores('Wildfire Karts') && (await said()) === '# Player Time | #1 ACE 5:45.25 | #2 MOSS 5:47.05 | #3 KIT 5:51.21 | #4 TUX 5:53.70 | #5 OWL 6:16.80', at + 'the cup, the fastest first, as times (' + await said() + ')');
    check((await ev("Array.prototype.map.call(document.querySelectorAll('.dlg .ep-mkt-controls select option'), function (o) { return o.textContent; }).join()")) === 'WARM CUP,WILD CUP,HEARTH LANE,LOTUS PIER,FROSTBELL PASS,WILDFIRE RIM' && !(await ev("!!document.querySelector('.dlg .ep-mkt-controls input')")), at + 'a list of its boards with the names of the game, nothing to type');
    await still(); { const bad = await evj(TROUBLE(phone ? 44 : 32)); check(bad.length === 0, at + 'everything in one piece, inside the window, large enough' + (bad.length ? ': ' + bad.slice(0, 5).join('; ') : '')); }
    await S.shot('scores_karts_' + w + '_' + theme);
    // by keyboard: the list takes the arrows, the focus stays, the board follows
    await ev("document.querySelector('.dlg .ep-mkt-controls select').focus()"); await S.key('ArrowDown', 'ArrowDown', 40); check(await wait("/No scores on WILD CUP yet/.test(document.querySelector('.ep-mkt-lb-host').textContent)", 5000), at + 'an arrow down: the WILD cup, which nobody has driven (' + await words() + ')');
    await S.key('ArrowDown', 'ArrowDown', 40); check(await wait("document.querySelectorAll('.ep-pub-table tr').length === 4", 5000) && /1:13\.30/.test(await said()) && (await ev("document.activeElement.tagName === 'SELECT'")), at + 'another: HEARTH LANE, and the list keeps the focus (' + await said() + ')');
    await scores('Ember Brawl'); check(/KING 07355 \| #2 MOSS KING 06355 \| #3 ZED 4 WON 05010/.test(await said()) && (await ev("document.querySelectorAll('.dlg .ep-mkt-controls option').length")) === 2, at + 'a ladder as far as it came (' + await said() + ')'); await S.shot('scores_brawl_' + w + '_' + theme);
    await scores('Star Hopper'); check(/ACE 4210/.test(await said()) && !(await ev("!!document.querySelector('.dlg .ep-mkt-controls select, .dlg .ep-mkt-controls input')")), at + 'a game with one board: nothing to choose'); 
    await scores('Lap Trial'); check((await said()) === '# Player Time | #1 ZED 0:16.45 | #2 EMB 0:18.33 | #3 ACE 0:20.56' && (await ev("Array.prototype.map.call(document.querySelectorAll('.dlg .ep-mkt-controls select option'), function (o) { return o.textContent; }).join()")) === 'ONE LAP,WILD CUP', at + 'a game from the community that names its boards: its times, the fastest first, and its names (' + await said() + ')'); await S.shot('scores_own_' + w + '_' + theme);
    await scores('Plain Trial'); check((await ev("(document.querySelector('.dlg .ep-mkt-controls input') || {}).value")) === 'main' && !(await ev("!!document.querySelector('.dlg .ep-mkt-controls select')")), at + 'a game whose boards nobody knows: the field');
    await still(); { const bad = await evj(TROUBLE(phone ? 44 : 32)); check(bad.length === 0, at + 'the field and its button too' + (bad.length ? ': ' + bad.slice(0, 5).join('; ') : '')); }
  }
  // the control: a page that does not write the values as the game does is seen
  await ev("(function () { const c = EP.CartMarket.scoreWords; EP.CartMarket.scoreWords = function (v) { return String(v); }; window.__words = c; })()");
  await ev(`Array.prototype.filter.call(document.querySelectorAll('.dlg .ep-mkt-controls > button'), function (b) { return /Back/.test(b.textContent); })[0].click()`); await wait("document.querySelector('.ep-mkt-list .gm-card')", 10000); await type('.ep-mkt-search', 'Wildfire Karts'); await still();
  await pressScores('Wildfire Karts'); await wait("document.querySelector('.ep-pub-table')", 10000);
  check(/#1 ACE 20715/.test(await said()), 'control: bare numbers are seen (' + (await said()).slice(0, 60) + ')');
  // trying a scoreboard with made-up scores (Publish, Details): the game's own list stands as the real board would, times with the fastest first
  const { loadFont, readLine } = createRequire(import.meta.url)(path.join(root, 'console', 'tests', 'scoreboards', 'best_stays.cjs')), font = loadFont(root);
  for (const [game, want] of [['wildfire_karts', 'ACE 1:23.33 | EMB 2:46.66 | PKT 4:10.00'], ['drift_rock', 'ACE 15000 | EMB 10000 | PKT 5000']]) {
    await fresh(1280, 900, false, '?cart=' + game); await press('#btnShare'); await wait("document.querySelector('.dlg-share #btnPublish')", 8000); await press('#btnPublish'); await publishOpen();
    await ev("document.querySelector('.dlg-publish details').open = true"); await still();
    await S.pressEl("Array.prototype.filter.call(document.querySelectorAll('.dlg-publish label'), function (l) { return /made-up scores/.test(l.textContent); })[0]", 'made-up scores'); await esc(); await wait("!document.querySelector('.dlg-shade')", 3000);
    await S.pressSel('#screen');
    const rows = async () => { const fb = await evj('(function () { const M = EP.App.M, p = M._ec_framebuffer(); return Array.from(M.HEAPU8.slice(p, p + 23040)); })()');
      return [27, 37, 47].map((y) => readLine(fb, font, 36, y, fb[y * 160 + 35]).slice(0, 3) + ' ' + readLine(fb, font, 94, y, fb[y * 160 + 93])).join(' | '); };
    await S.key('Shift', 'ShiftLeft', 16); let got = ''; for (let i = 0; i < 20 && got !== want; i++) { await sleep(150); got = await rows(); }
    check(got === want, 'scores: ' + game + ' with made-up scores (' + got + ')');
  }
  // the same with a game a person writes here: its boards are those its text names, before it was ever published
  {
    await fresh(1280, 900, false, '?cart=hello');
    const mine = '// @board main time "BEST TIME" from 900\nglobal n: i64 = 0;\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() { cls(1); n = n + 1; if (n % 240 == 60) { lb_board("main"); lb_submit("ANA", 5400); } if (n % 240 == 120) { lb_board("main"); lb_submit("BEA", 5); } if (n % 240 == 180) { lb_board("nope"); lb_submit("CAT", 50); } }\n';
    await ev(`(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.select(); document.execCommand('insertText', false, ${q(mine)}); })()`);
    await press('#btnShare'); await wait("document.querySelector('.dlg-share #btnPublish')", 8000); await press('#btnPublish'); await publishOpen();
    check(/Scoreboards: BEST TIME\./.test(await ev("document.querySelector('.dlg-publish').textContent")), 'scores: the publish page says which boards it read');
    await ev("document.querySelector('.dlg-publish details').open = true"); await still(); await S.shot('scores_publish');
    await S.pressEl("Array.prototype.filter.call(document.querySelectorAll('.dlg-publish label'), function (l) { return /made-up scores/.test(l.textContent); })[0]", 'made-up scores'); await esc(); await wait("!document.querySelector('.dlg-shade')", 3000);
    const log = () => ev("document.getElementById('logList').textContent"), seen = await wait("['board nope: 50 is refused', 'board main: 5 is refused', 'board main: ANA'].every(function (t) { return document.getElementById('logList').textContent.includes(t); })", 30000), text = await log();
    check(seen && /board main: ANA 1:30\.00, place 1/.test(text) && /board main: 5 is refused, as the Market would: the lowest it can be is 900/.test(text), 'scores: made-up scores of a game of one\'s own: a time is a time, and what the Market would refuse is refused (' + (/Made-up scores.{0,160}/.exec(text) || [''])[0] + ')');
    // a line the Market could not read is said before anything is sent
    await ev(`(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.select(); document.execCommand('insertText', false, ${q(mine.replace('main time', 'main tim'))}); })()`);
    check(await wait("/@board in line 1: after the name of the board comes points, fewest or time/.test(document.getElementById('logList').textContent)", 10000), 'scores: a line that is not right is told in the log');
    // a comment that only begins with the word: a hint in the publish page, and nothing is stopped
    await ev(`(function () { const ta = EP.App.editor().textarea; ta.focus(); ta.select(); document.execCommand('insertText', false, ${q('// my game\n// @board is rebuilt here\n' + mine)}); })()`);
    await press('#btnShare'); await wait("document.querySelector('.dlg-share #btnPublish')", 8000); await press('#btnPublish'); await publishOpen();
    const page = await ev("document.querySelector('.dlg-publish').textContent");
    check(/A hint: line 2 begins with @board and names no scoreboard/.test(page) && /Scoreboards: BEST TIME\./.test(page), 'scores: a note that begins with @board is a hint there, and the board beside it is read'); await S.shot('scores_hint'); await esc();
  }
});

// a phone held sideways: the picture in the middle, the buttons beside it, the editor behind one button
await S.section('side', async () => {
  const IDS = ['dpad', 'btnA', 'btnB', 'btnStart', 'btnSelect', 'btnMute', 'btnFx', 'infoBtn'];
  const LOOK = `(function () { const box = function (e) { const r = e.getBoundingClientRect(); return { x: r.x, y: r.y, r: r.right, b: r.bottom, w: r.width, h: r.height }; }, bad = [], all = {};
    const pic = box(document.querySelector('.bezel')), fab = box(document.querySelector('.ph-fab')), hit = function (a, b) { return a.x < b.r && b.x < a.r && a.y < b.b && b.y < a.b; };
    ${JSON.stringify(IDS)}.forEach(function (id) { const e = document.getElementById(id), b = all[id] = box(e);
      if (b.x < 0 || b.y < 0 || b.r > innerWidth || b.b > innerHeight) bad.push(id + ' is cut'); if (b.w < 44 || b.h < 44) bad.push(id + ' is small');
      if (hit(b, pic)) bad.push(id + ' lies over the picture'); if (hit(b, fab)) bad.push(id + ' lies under the Code button');
      Object.keys(all).forEach(function (o) { if (o !== id && hit(b, all[o])) bad.push(id + ' lies over ' + o); });
      const at = document.elementFromPoint(b.x + b.w / 2, b.y + b.h / 2); if (!at || !(e === at || e.contains(at))) bad.push(id + ' cannot be touched'); });
    Object.keys(all).forEach(function (id) { if (id !== 'btnStart' && all[id].x > innerWidth / 2 && all[id].y > all.btnB.b) bad.push(id + ' stands under A and B'); });
    if (fab.b > all.btnA.y || fab.w < 44 || fab.h < 44 || fab.x < pic.r || fab.r > innerWidth) bad.push('the Code button is not in the corner over A');
    const c = document.getElementById('screen').getBoundingClientRect(); if (Math.abs(c.x + c.width / 2 - innerWidth / 2) > 2) bad.push('the picture is not in the middle');
    if (document.documentElement.scrollWidth > innerWidth || document.documentElement.scrollHeight > innerHeight) bad.push('the page scrolls');
    return { bad: bad, pic: [Math.round(c.width), Math.round(c.height)], left: all.dpad.r < pic.x, right: all.btnB.x > pic.r }; })()`;
  const touch = (type, pts) => S.g.send('Input.dispatchTouchEvent', { type, touchPoints: pts });
  for (const [w, h, least] of [[844, 390, 320], [740, 360, 320], [932, 430, 320], [667, 375, 320], [568, 320, 240]]) {
    const T = (x) => 'side, ' + w + 'x' + h + ': ' + x;
    await fresh(w, h, true); await still();
    const v = await evj(LOOK); await S.shot('side_' + w + 'x' + h);
    check(v.bad.length === 0 && v.left && v.right && v.pic[0] >= least, T('picture in the middle (' + v.pic.join('x') + '), the D-pad left of it, A and B right of it, nothing cut, small or over another ' + JSON.stringify(v.bad)));
    // the line about saves (app.js storeLine) comes over the lower edge of the picture: it covers no button
    const line = await evj(`(function () { const b = document.createElement('div'); b.className = 'newer-build store-line'; b.innerHTML = '<span>The saves of this game came late. Load them now, or keep what you have and replace them?</span><button type="button">Load my saves</button><button type="button">Replace my old saves</button>';
      document.body.appendChild(b); const l = b.getBoundingClientRect(), over = ${JSON.stringify(IDS)}.filter(function (id) { const r = document.getElementById(id).getBoundingClientRect(); return l.left < r.right && l.right > r.left && l.top < r.bottom && l.bottom > r.top; }); b.remove(); return { over: over, inside: l.left >= 0 && l.top >= 0 && l.right <= innerWidth && l.bottom <= innerHeight, w: Math.round(l.width) }; })()`);
    check(line.over.length === 0 && line.inside && line.w > 100, T('the line about saves covers no button ' + JSON.stringify(line)));
    check(await ev("!document.getElementById('editor') || !document.getElementById('editor').checkVisibility() || document.getElementById('editor').getBoundingClientRect().top >= innerHeight"), T('the editor is not on the screen'));
  }
  // two thumbs at once, as the game gets them
  await fresh(844, 390, true); await still();
  await ev(`(function () { const M = EP.App.M; window.__bits = 0; ['_ec_tick', '_ec_tick_ex'].forEach(function (k) { const f = M[k]; if (f) M[k] = function (b) { window.__bits |= b; return f.apply(M, arguments); }; }); })()`);
  const mid = async (id, dx) => evj(`(function () { const r = document.getElementById(${q(id)}).getBoundingClientRect(); return { x: r.x + r.width * ${dx || 0.5}, y: r.y + r.height / 2 }; })()`);
  const right = Object.assign({ id: 1 }, await mid('dpad', 0.85)), a = Object.assign({ id: 2 }, await mid('btnA'));
  await touch('touchStart', [right]); await touch('touchStart', [right, a]); await wait('window.__bits !== 0', 4000); await sleep(200); const both = await ev('window.__bits'); await touch('touchEnd', []); await sleep(200);
  await ev('window.__bits = 0'); await sleep(200);
  check(both === (2 | 16) && (await ev('window.__bits')) === 0, 'side: right on the D-pad and A at the same time reach the game, and nothing stays pressed (' + both + ')');
  // the one button for the editor, and back
  await press('.ph-fab'); check(await wait("EP.App.phone.stack().indexOf('code') >= 0 && document.getElementById('editor').checkVisibility()", 5000), 'side: the Code button brings the editor'); await sleep(400); await S.shot('side_code');
  await ev('setTimeout(function () { history.back(); }, 0)'); check(await wait('EP.App.phone.stack().length === 0', 5000), 'side: Back brings the handheld again');
  // turned upright: nothing of the sideways layout is left
  await S.setViewport(390, 844, true); await wait("!document.documentElement.classList.contains('plus-wide')", 5000); await still();
  const left = await ev(`${JSON.stringify(IDS)}.concat(['shell']).filter(function (id) { const e = document.getElementById(id); return e.style.left || e.style.top || e.style.height; }).concat(document.getElementById('shell').classList.contains('pw') ? ['pw'] : []).join()`);
  check(left === '' && await ev("document.getElementById('btnA').getBoundingClientRect().top > document.querySelector('.bezel').getBoundingClientRect().bottom"), 'side: turned upright the buttons are under the picture again (' + left + ')');
  // the control: a button moved over the picture, and one moved off the screen, are found
  await S.setViewport(844, 390, true); await wait("document.documentElement.classList.contains('plus-wide')", 5000); await still();
  await ev("document.getElementById('btnB').style.left = '400px'; document.getElementById('btnSelect').style.top = '380px'");
  { const v = await evj(LOOK); check(v.bad.some((x) => /^btnB lies over the picture/.test(x)) && v.bad.some((x) => /^btnSelect is cut/.test(x)), 'control: a button over the picture and one that is cut are found ' + JSON.stringify(v.bad)); }
});

// every way to open a game ends at the handheld with the game in sight (a new one, a copy to change: at its code), and nothing lies over it
await S.section('arrive', async () => {
  const AWAY = SITE + 'api/v1/index.json', NOW = `(function () { const c = document.getElementById('screenWell').getBoundingClientRect(), e = document.elementFromPoint(c.x + c.width / 2, c.y + c.height / 2), t = EP.App.editor().textarea, r = document.getElementById('editor').getBoundingClientRect(), at = document.elementFromPoint(r.x + r.width / 2, r.y + 40);
    return { game: EP.App.state.cartId, play: !!e && document.getElementById('screenWell').contains(e), code: !!at && document.getElementById('editor').contains(at), over: [].concat(document.documentElement.classList.contains('ph') ? EP.App.phone.stack() : [], Array.prototype.map.call(document.querySelectorAll('.dlg'), function (d) { return d.className; })).join() }; })()`;
  for (const [w, h] of [[390, 844], [320, 568], [1280, 800]]) {
    const phone = w < 600, T = (x) => 'arrive, ' + w + 'x' + h + ': ' + x;
    await fresh(w, h, phone);
    const more = async () => { if (!phone) return; await press('.ph-tab:nth-child(5), .ph-fab'); if (await ev("!document.querySelector('.ph-menu.ph-open')")) await press('.ph-head > .ph-ibtn:last-child'); await sleep(350); };
    const shop = async () => { await more(); await press('.auth-market-btn'); await wait("document.querySelector('.ep-mkt-list [data-slug=star_hopper]')", 10000); await sleep(250); };
    const panel = async () => { await more(); await press('#btnGame'); await wait("document.querySelector('.dlg-open-game')", 5000); await sleep(250); };
    const arrived = async (what, where, game) => { await wait(`EP.App.state.loaded && ${game}.test(EP.App.state.cartId)`, 15000); await wait(phone ? 'EP.App.phone.stack().length ' + (where === 'code' ? '=== 1' : '=== 0') : 'true', 4000); await sleep(450);
      const n = await evj(NOW), ok = game.test(n.game) && (phone && where === 'code' ? n.code && n.over === 'code' : n.play && n.over === '');
      check(ok, T(what + ': ' + (phone && where === 'code' ? 'the code is there, nothing over it ' : 'the game is in sight, nothing over it ') + JSON.stringify(n))); };
    const inList = (slug) => `.ep-mkt-list [data-slug=${slug}]`;
    await shop(); await S.shot('shop_' + w); await press(inList('star_hopper') + ' .tb-main'); await arrived('Play in the Market', 'play', /star_hopper/); await S.shot('arrive_play_' + w);
    check(/[?&]market_cart=star_hopper(&|$)/.test(await ev('location.search')) && !/[?&]cart=/.test(await ev('location.search')), T('the address is the link to that game (' + await ev('location.search') + ')'));
    await shop(); if (phone) { await press(inList('ember_spark') + ' .gm-rest .tb-icon'); await sleep(150); } await press(inList('ember_spark') + ' .gm-rest .menu-i:nth-child(2)', 'Remix'); await arrived('Remix in the Market', 'code', /^my_ember_spark/);
    check(!/market_cart/.test(await ev('location.search')), T('and a copy of one\'s own has not the address of the other (' + await ev('location.search') + ')'));
    if (phone) await ev('EP.App.phone.closeAll()'); await sleep(300);
    await panel(); await press('.dlg-open-game [data-game=sunward]'); await arrived('Open, a game of the console', 'play', /^sunward$/);
    await panel(); await press('.dlg-open-game [data-game^=my_ember_spark]'); await arrived('Open, a game of one\'s own', 'play', /^my_ember_spark/);
    await panel(); await press('.dlg-open-game [data-act=new]'); await wait("document.querySelector('.dlg-ask .dlg-input')", 5000); await type('.dlg-ask .dlg-input', 'Arrival'); await press('.dlg-ask .tb-main'); await arrived('New game', 'code', /^my_arrival$/);
    if (phone) await ev('EP.App.phone.closeAll()'); await sleep(300);
    await panel(); await wait("document.querySelector('.dlg-open-game [data-example]')", 10000); await press('.dlg-open-game [data-example]'); await arrived('Open, an example', 'play', /^my_(?!arrival|ember_spark)/);
    const link = '// @cart.title: Pasted\n@entry fn entry() { cls(3); }\n@on_tick fn tick() { cls(3); }\n';
    await panel(); await press('.dlg-open-game [data-act=paste]'); await wait("document.querySelector('.dlg-ask textarea.dlg-input, .dlg-ask .dlg-input')", 5000); await type('.dlg-ask .dlg-input', link); await press('.dlg-ask .tb-main'); await arrived('a text that was pasted', 'play', /^my_(imported|pasted)/);
    await panel(); await press('.dlg-open-game [data-act=start]'); await arrived('the start menu', 'play', /^launcher$/);
    // Back after Play: as before it, the page is left
    await S.g.nav(AWAY); await go(''); await S.press(5, 5); await shop(); await press(inList('star_hopper') + ' .tb-main'); await arrived('Play once more', 'play', /star_hopper/);
    await ev('setTimeout(function () { history.back(); }, 0)'); check(await wait("document.contentType !== 'text/html' || !window.EP", 8000), T('Back leaves the page as before Play'));
    // the control: a sheet or a window left open over the game is seen
    await go('?cart=hello'); await more(); if (!phone) await press('#btnShare'); await sleep(300);
    const n = await evj(NOW); check(n.over !== '', T('control: what is left open over the game is seen (' + n.over + ')'));
  }
});

// the Market on a phone: what there is before the first game, one spelling of the kinds, the buttons of a game in one row
await S.section('shop', async () => {
  await fresh(1280, 800, false); await S.g.nav(SITE + 'api/v1/auth/login?provider=dev&return_to=%2F'); await loaded();
  for (const [slug, title, tag] of [['fist_fight', 'Fist Fight', 'FIGHTING'], ['plain_one', 'Plain One', 'ARCADE']]) await ev(`(async function () { const me = await (await fetch('/api/v1/auth/me')).json(); const r = await fetch('/api/v1/carts', { method: 'POST', credentials: 'same-origin', headers: { 'Content-Type': 'application/json', 'X-CSRF-Token': me.csrf_token || (me.user && me.user.csrf_token) || '' },
    body: JSON.stringify({ kind: 'game', slug: ${q(slug)}, title: ${q(title)}, author: me.user.handle, tag: ${q(tag)}, version: '1.0.0', version_code: 10000, min_runtime_version: 10000, summary: 'A short line.', changelog: '', source: '@entry fn entry() { cls(3); }\\n@on_tick fn tick() { cls(3); }\\n' }) }); return r.status; })()`);
  for (const [w, h] of [[390, 844], [320, 568], [1280, 800]]) {
    const phone = w < 600, T = (x) => 'shop, ' + w + 'x' + h + ': ' + x;
    await S.setViewport(w, h, phone); await go('?cart=hello'); await ev('EP.App.authUi ? 1 : 0'); await ev("document.querySelector('.auth-market-btn').click()"); await wait("document.querySelector('.ep-mkt-list [data-slug=fist_fight]')", 10000); await sleep(300);
    const look = await evj(`(function () { const r = function (s) { const e = document.querySelector(s), b = e && e.getClientRects().length ? e.getBoundingClientRect() : null; return b && { y: Math.round(b.top), b: Math.round(b.bottom), x: Math.round(b.left), r: Math.round(b.right) }; };
      const cards = Array.prototype.map.call(document.querySelectorAll('.ep-mkt-list .gm-card'), function (c) { const t = []; Array.prototype.forEach.call(c.querySelectorAll('.ep-pub-row-acts button'), function (b) { if (b.getClientRects().length) t.push(Math.round(b.getBoundingClientRect().top + b.getBoundingClientRect().height / 2)); }); return Math.max.apply(null, t) - Math.min.apply(null, t); });
      return { search: r('.ep-mkt-search'), kind: r('.ep-mkt-kind'), filter: r('.mk-filter-btn'), rest: r('.mk-filters'), first: r('.ep-mkt-list .gm-card'), rows: Math.max.apply(null, cards), tags: Array.from(new Set(Array.prototype.map.call(document.querySelectorAll('.gm-tag:not(.is-official)'), function (x) { return x.textContent; }))), kinds: Array.prototype.map.call(document.querySelectorAll('.ep-mkt-kind option'), function (o) { return o.textContent; }) }; })()`);
    check(!look.rest && look.search && look.kind && look.filter && look.kind.y === look.filter.y && (phone ? look.search.b <= look.kind.y : look.search.y === look.kind.y) && look.first.y - look.search.y <= (phone ? 140 : 100), T('the search, one row, then the games (' + (look.first.y - look.search.y) + ' px from the search to the first game) ' + JSON.stringify([look.search, look.kind, look.filter])));
    check(look.rows <= 2, T('the buttons of every game stand in one row (' + look.rows + ')'));
    check(look.tags.indexOf('Fighting') >= 0 && look.kinds.indexOf('Fighting') >= 0 && look.tags.concat(look.kinds).every((x) => !/^[A-Z]{2,}$/.test(x)), T('the kinds are written one way ' + JSON.stringify(look.tags)));
    await S.shot('market_' + w);
    await press('.mk-filter-btn'); await ev("(function () { const s = document.querySelector('.ep-mkt-sort'); s.value = 'title'; s.dispatchEvent(new Event('change')); })()"); await sleep(100); await S.shot('market_filter_' + w);
    check(await ev("document.querySelector('.mk-filters').getClientRects().length > 0 && document.querySelector('.mk-dot').getClientRects().length > 0 && /something is set/.test(document.querySelector('.mk-filter-btn').getAttribute('aria-label'))"), T('the Filter button opens the rest and wears a dot while something is set'));
    const bad = await evj(`(function () { const d = document.querySelector('.dlg').getBoundingClientRect(); return Array.prototype.filter.call(document.querySelectorAll('.mk-find button, .mk-find select, .mk-find input'), function (e) { const r = e.getBoundingClientRect(); return e.getClientRects().length && (r.left < d.left || r.right > d.right || r.height < ${phone ? 44 : 28}); }).map(function (e) { return e.className; }); })()`);
    check(bad.length === 0, T('nothing of it is cut or too small to press ' + JSON.stringify(bad)));
    // what else one can do with a game: in the row on a wide page, behind three dots on a phone; the list of a game at the lower edge opens upward and is whole
    const rest = (slug) => ev(`Array.prototype.map.call(document.querySelectorAll('.ep-mkt-list [data-slug=${slug}] .gm-rest .menu-i'), function (b) { const r = b.getBoundingClientRect(), d = document.querySelector('.dlg-market .dlg-body').getBoundingClientRect(); return b.getClientRects().length && r.top >= d.top - 1 && r.bottom <= Math.min(d.bottom, innerHeight) + 1 ? b.textContent : '-'; }).join()`);
    const last = await ev("(function () { const l = document.querySelectorAll('.ep-mkt-list .gm-card'), e = l[l.length - 1]; e.scrollIntoView({ block: 'end' }); return e.getAttribute('data-slug'); })()"); await sleep(150);
    if (phone) { const shut = await rest(last); await press(`.ep-mkt-list [data-slug=${last}] .gm-rest .tb-icon`); await sleep(150); const words = await rest(last); check(shut === '-,-,-' && words === 'Copy link,Remix,Scores', T('the rest of a game is behind its three dots, also of the last one at the lower edge (' + shut + ' | ' + words + ')')); await S.shot('market_rest_' + w); }
    else { const words = await rest(last); check(words === 'Copy link,Remix,Scores', T('the rest of a game stands beside Play (' + words + ')')); }
    await esc(); await esc(); await sleep(200);
  }
  // My games: a game without a picture says so, and the button leads to where it gets one
  await S.setViewport(390, 844, true); await go('?cart=hello'); await ev("Array.prototype.filter.call(document.querySelectorAll('.acc-menu .menu-i'), function (b) { return b.textContent === 'My games in the Market'; })[0].click()");
  check(await wait("document.querySelector('.dlg-market [data-slug=fist_fight] .gm-bare')", 8000) && /^It has no picture yet\. Take one$/.test(await ev("document.querySelector('.dlg-market [data-slug=fist_fight] .gm-bare').textContent")), 'shop: My games says that a game has no picture yet, with a button'); await sleep(200); await S.shot('my_games_bare');
  await press('.dlg-market [data-slug=fist_fight] .gm-bare button'); check(await wait("/Fist Fight/.test((document.querySelector('.dlg-ask h2, .dlg-publish h2') || {}).textContent || '')", 8000), 'shop: and the button leads to the update of that game (' + await ev("(document.querySelector('.dlg h2') || {}).textContent") + ')');
  await esc();
});

// the games one has in the Market, on another browser than the one they came from: in the list, opened as one's own, and sent as an update
await S.section('mine', async () => {
  const two = await launch(path.join(OUT, '.profile2'), +(process.env.DBG || 9491) + 57);                    // the other computer: a browser of its own, the same account
  const there = { ev: (e) => two.ev(e), wait: async (e, ms = 15000) => { for (let t = 0; t < ms; t += 100) { try { if (await two.ev('!!(' + e + ')')) return true; } catch (x) { /* between two pages */ } await sleep(100); } return false; } };
  const LOGIN = SITE + 'api/v1/auth/login?provider=dev&return_to=%2F', SRC = (t, head = '') => head + '// ' + t + '\n@entry fn entry() -> i64 { cls(3); return 1; }\n@on_tick fn tick() { cls(3); }\n';
  // what an agent does with its pass: no page at all
  const agent = (slug, title, v, source, more) => there.ev(`(async function () { const me = await (await fetch('/api/v1/auth/me')).json(); const r = await fetch('/api/v1/carts', { method: 'POST', credentials: 'same-origin', headers: { 'Content-Type': 'application/json', 'X-CSRF-Token': me.csrf_token || (me.user && me.user.csrf_token) || '' },
    body: JSON.stringify(Object.assign({ kind: 'game', slug: ${q(slug)}, title: ${q(title)}, author: me.user.handle, tag: 'PUZZLE', version: '${v}.0.0', version_code: ${v}0000, min_runtime_version: 10000, summary: 'It floats.', changelog: '', source: ${q(source)} }, ${q(more || {})})) }); return r.status; })()`);
  const icon = fs.readFileSync(path.join(root, 'market', 'carts', 'star_hopper', 'icon.bmp')).toString('base64');
  await two.nav(LOGIN); await there.wait('window.EP && EP.App && EP.App.state.loaded');
  // one goes out from that browser's own page
  await two.nav(SITE + '?cart=hello'); await there.wait("window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === 'hello'"); await there.ev(EDIT('// over there\n')); await there.ev("document.getElementById('btnShare').click(), document.getElementById('btnPublish').click(), 1"); await there.wait("document.getElementById('pb-title')");
  await there.ev("(function () { [['pb-title', 'Sky Ferry'], ['pb-line', 'Carry them over.']].forEach(function (x) { const e = document.getElementById(x[0]); e.value = x[1]; e.dispatchEvent(new Event('input')); }); document.querySelector('.dlg-publish [data-act=publish]').click(); })()");
  check(await there.wait("document.querySelector('.pb-done')"), 'mine: a game is published from another browser');
  const PARTS = await there.ev("EP.CartBundle.bundle({ entry: 'main.ember', files: { 'main.ember': '// a boat\\nimport \"hull.ember\";\\n@entry fn entry() -> i64 { cls(3); return 1; }\\n@on_tick fn tick() { hull(); }\\n', 'hull.ember': '// the hull\\nfn hull() {\\n    cls(5);\\n}\\n' } }).text");
  check((await agent('tin_boat', 'Tin Boat', 1, PARTS, { icon_bmp_base64: icon })) === 201, 'mine: and one by an agent, in no browser at all');
  const LINES = "Array.prototype.map.call(document.querySelectorAll('.dlg-open-game .og-sec')[0].querySelectorAll('.og-game, .og-say:not([hidden])'), function (x) { return x.classList.contains('og-say') ? x.textContent : x.querySelector('.og-name').textContent + ': ' + (x.querySelector('.og-sub') || { textContent: '' }).textContent; })";
  let n = 1; const WRITE = (t) => `(function () { const e = EP.App.editor(); e.setValue(${q(t)} + e.getValue()); })()`;      // (on a phone the code is not in sight, so it takes no keys)
  for (const [w, h, phone] of [[1280, 800, false], [390, 844, true]]) {
    const T = (x) => 'mine, ' + w + ' px: ' + x;
    const list = async (until = "!/^Looking/.test((document.querySelector('.og-say') || { textContent: 'Looking' }).textContent)") => { if (phone) { await press('.ph-tab:nth-child(5), .ph-fab'); await sleep(350); } await press('#btnGame'); await wait("document.querySelector('.dlg-open-game')", 5000); await wait(until, 15000); await sleep(150); return evj(LINES); };
    const away = async () => { await ev("EP.Ui.closeAll('quiet')"); if (phone) await ev('EP.App.phone.closeAll()'); await sleep(200); };
    const toPublish = async () => { if (phone) { await press('.ph-tab:nth-child(5), .ph-fab'); await sleep(350); } await press('#btnShare'); await wait("document.querySelector('.dlg-share #btnPublish')", 5000); await press('#btnPublish'); await publishOpen(); await sleep(500); };
    const here = () => evj("{ id: EP.App.state.cartId, name: document.getElementById('gameTitle').textContent, files: EP.App.session().order, text: EP.App.session().texts['main.ember'] }");
    const page = () => evj("{ head: document.querySelector('.dlg-publish h2').textContent, now: document.querySelector('.pb-now').textContent, title: document.getElementById('pb-title').value, line: document.getElementById('pb-line').value, kind: (document.querySelector('.pb-kinds input:checked') || {}).value, slug: document.getElementById('pb-slug').value, fixed: document.getElementById('pb-slug').readOnly, news: document.getElementById('pb-news').getClientRects().length > 0, hint: document.querySelector('.pb-pics + .pb-hint').textContent }");

    // nobody is signed in: one line says what would be there, and the way back leads to the list
    await fresh(w, h, phone); let l = await list();
    check(l.length === 1 && l[0] === 'Nothing in this browser yet. Sign in to see the games you have published. Sign in', T('signed out, the list says where the others are ' + JSON.stringify(l)));
    await S.shot('mine_out_' + w); await press('.og-say [data-act=signin]'); await wait("document.querySelector('.auth-provider-btn')", 5000); await press('.auth-provider-btn'); await sleep(600); await loaded();
    check(await wait("document.querySelector('.dlg-open-game [data-market=tin_boat]')", 15000), T('after signing in the list is open again, with the games in it')); l = await evj(LINES);
    check(['Sky Ferry: In the Market, version ' + (phone ? '\\d' : '1') + '$', 'Tin Boat: In the Market, version ' + (phone ? '\\d' : '1') + '$'].every((x) => l.some((y) => new RegExp('^' + x).test(y))) && !l.some((x) => /Nothing/.test(x)), T('a browser that never saw them lists both ' + JSON.stringify(l)));
    check(await wait("document.querySelector('[data-market=tin_boat] .og-face canvas')", 5000) && !(await evj(TROUBLE(phone ? 44 : 32))).length, T('with the picture, and nothing of it is cut or too small ' + JSON.stringify(await evj(TROUBLE(phone ? 44 : 32))))); await S.shot('mine_' + w);
    // opened: the real files, one's own, the address with it
    await press('[data-market=tin_boat]'); await wait("EP.App.state.cartId === 'my_tin_boat' && EP.App.state.loaded", 15000); await sleep(300); let g = await here();
    check(g.name === 'Tin Boat' && g.files.join() === 'main.ember,hull.ember' && /^\/\/ a boat/.test(g.text) && !/remix/.test(g.text) && !(await ev("!!document.querySelector('.dlg')")), T('it opens as a game of one\'s own, with its files and its name ' + JSON.stringify([g.id, g.name, g.files])));
    l = await list(); check(l.filter((x) => /^Tin Boat/.test(x)).length === 1 && /In the Market/.test(l.filter((x) => /^Tin Boat/.test(x))[0]), T('and stands in the list once')); await away();
    // Publish is the update, and asks
    await ev(WRITE('// ' + w + '\n')); await sleep(900); const was = await inMarket('tin_boat'), v = was.version_code / 10000; l = await list(); check(l.some((x) => x === 'Tin Boat: Changed here since version ' + v), T('a change is said: ' + l.filter((x) => /^Tin Boat/.test(x)))); await away();
    await toPublish(); let p = await page();
    check(p.head === 'Update Tin Boat' && p.now === 'Version ' + v + ' is in the Market. This will be version ' + (v + 1) + '.' && p.title === 'Tin Boat' && p.line === 'It floats.' && p.kind === 'PUZZLE' && p.slug === 'tin_boat' && p.fixed && p.news && await wait("/^The one it has in the Market/.test(document.querySelector('.pb-pics + .pb-hint').textContent)", 5000), T('Publish opens the update, with what the Market has ' + JSON.stringify(p))); await S.shot('mine_update_' + w);
    let asked = await send(false); check(new RegExp('^Everybody who opens it gets version ' + (v + 1) + ' from now on\\. Its link, scores and stars stay\\.$').test(asked), T('the last press asks: ' + asked)); await S.shot('mine_sure_' + w);
    await press('.dlg-ask [data-value=cancel]'); check((await inMarket('tin_boat')).version_code === was.version_code && await ev("!!document.querySelector('.dlg-publish')"), T('Not yet sends nothing and leaves the page open'));
    await send(); await out(); { const c = await inMarket('tin_boat'); check(c.version_code === (v + 1) * 10000 && c.sha256 !== was.sha256 && c.has_icon && c.icon_sha256 === was.icon_sha256, T('Publish update sends it to the same place, with the picture it had (version ' + c.version + ')')); } await away();
    await toPublish(); asked = await send(false); check(new RegExp('Nothing has changed in the game since version ' + (v + 1)).test(asked), T('the same text again: that is said')); await away();
    // the other browser sends a newer one; here it was changed too: nothing is lost
    await ev(WRITE('// kept\n')); await sleep(900); await agent('tin_boat', 'Tin Boat', v + 2, SRC('a new boat ' + w, '// @board main time "FASTEST"\n'), { icon_bmp_base64: icon });
    await toPublish(); asked = await send(false); check(/sent from somewhere else/.test(asked) && /scoreboard FASTEST is gone/.test(asked), T('publishing over a version from somewhere else is said before it happens: ' + asked.slice(90))); await away();
    l = await list(); check(l.some((x) => x === 'Tin Boat: Changed here, and the Market has version ' + (v + 2)), T('the list says so too')); await S.shot('mine_both_' + w); await press('[data-game=my_tin_boat]'); await wait("document.querySelector('.dlg-ask [data-value=market]')", 5000); await S.shot('mine_ask_' + w);
    await press('.dlg-ask [data-value=market]'); await wait("/a new boat/.test(EP.App.session().texts['main.ember'])", 15000); await sleep(300); g = await here(); const keptText = await ev("(function () { const k = Object.keys(localStorage).filter(function (x) { return /my_tin_boat_2/.test(x) && /kept/.test(localStorage[x]); }); return k.join(); })()");
    check(g.id === 'my_tin_boat' && /draft:my_tin_boat_2/.test(keptText), T('the newer one is opened, and what was here stays as a game of its own (' + keptText + ')'));
    l = await list(); check(l.some((x) => /^Tin Boat 2: changed/.test(x)) && l.some((x) => x === 'Tin Boat: In the Market, version ' + (v + 2)), T('both are in the list ' + JSON.stringify(l))); await away();
    await agent('tin_boat', 'Tin Boat', v + 3, PARTS, { icon_bmp_base64: icon }); l = await list(); check(l.some((x) => x === 'Tin Boat: The Market has a newer version: ' + (v + 3)), T('only the Market has something newer: that is said')); await press('[data-game=my_tin_boat]'); await wait("document.querySelector('.dlg-ask [data-value=here]')", 5000); await press('.dlg-ask [data-value=here]'); await sleep(300); check(/a new boat/.test((await here()).text), T('the one here stays when one wants it')); await away();
    // no answer: the games of this browser stand at once, and the line says what is missing
    slow = (u) => (/my-carts/.test(u) ? { wait: 3500 } : null); l = await list('document.querySelector(".og-say")'); check(l.length >= 3 && l[l.length - 1] === 'Looking in the Market...' && l.some((x) => /^Tin Boat/.test(x)), T('while the Market is asked the games of this browser stand there ' + JSON.stringify(l))); await away();
    slow = (u) => (/my-carts|auth\/|index\.json/.test(u) ? { dead: 503 } : null); l = await list(); check(/^The Market does not answer, so games that you have only there are missing here\. Try again$/.test(l[l.length - 1]) && l.some((x) => /^Tin Boat/.test(x)), T('no answer is said, with a button ' + JSON.stringify(l[l.length - 1]))); slow = null;
    await press('.og-say [data-act=again]'); check(await wait("document.querySelector('.dlg-open-game [data-market=sky_ferry]')", 15000), T('and Try again brings them')); await away();
    // the same name only: asked; a new game gets a name of its own; a remix of somebody else's is never an update
    await list(); await press('.dlg-open-game [data-act=new]'); await wait("document.querySelector('.dlg-ask .dlg-input')", 5000); await type('.dlg-ask .dlg-input', 'Sky Ferry'); await press('.dlg-ask .tb-main'); await wait("EP.App.state.cartId === 'my_sky_ferry' && EP.App.state.loaded", 10000); if (phone) await ev('EP.App.phone.closeAll()'); await sleep(400);
    await toPublish(); await wait("document.querySelector('.dlg-ask')", 8000); check(/^Is it Sky Ferry\?$/.test(await ev("(document.querySelector('.dlg-ask h2') || {}).textContent")), T('a game that is only called the same: asked which is meant')); await S.shot('mine_which_' + w);
    await press('.dlg-ask [data-value=new]'); await sleep(200); check(/^You have Sky Ferry in the Market/.test(await ev("document.getElementById('pb-title-err').textContent")) && (await page()).head === 'Publish Sky Ferry', T('a new game: it is asked for a title of its own'));
    await type('#pb-title', 'Cloud Ferry ' + n); await send(); await out(); { const a = await inMarket('sky_ferry'), b = await inMarket('cloud_ferry_' + n); check(!!b && b.version === '1.0.0' && a.version === '1.0.0', T('and it goes to an address of its own, the other game is as it was')); } n++; await away();
    await go('?cart=hello'); await ev("document.querySelector('.auth-market-btn').click()"); await wait("document.querySelector('.ep-mkt-list [data-slug=ember_spark]')", 10000); await sleep(200);
    const words = await ev("['tin_boat', 'ember_spark'].map(function (s) { return Array.prototype.map.call(document.querySelectorAll('.ep-mkt-list [data-slug=' + s + '] .gm-rest .menu-i'), function (b) { return b.textContent; }).join(); }).join(' | ')"); check(words === 'Copy link,Open it to change it,Scores | Copy link,Remix,Scores', T('in the Market one\'s own game is opened, not remixed (' + words + ')'));
    await ev("Array.prototype.filter.call(document.querySelectorAll('.ep-mkt-list [data-slug=ember_spark] .gm-rest .menu-i'), function (b) { return b.textContent === 'Remix'; })[0].click()"); await wait('/^my_ember_spark/.test(EP.App.state.cartId) && EP.App.state.loaded', 15000); await sleep(600); if (phone) await ev('EP.App.phone.closeAll()'); await sleep(300); await toPublish(); p = await page(); check(/^Publish /.test(p.head) && !/^(Update|ember_spark$)/.test(p.slug), T('a remix of somebody else\'s is a new game with an address of its own (' + p.head + ', ' + p.slug + ')')); await away();
    await ev("Array.prototype.filter.call(document.querySelectorAll('.acc-menu .menu-i'), function (b) { return b.textContent === 'My games in the Market'; })[0].click()"); await wait("document.querySelector('.dlg-market [data-slug=sky_ferry]')", 8000); await sleep(200); await press('.dlg-market [data-slug=sky_ferry] .ep-pub-row-acts button', 'Open'); check(await wait("/over there/.test(EP.App.session().texts['main.ember'])", 15000), T('My games in the Market opens one as well')); await away();
  }
  two.close();
});

// the card behind the ?: inside the window, beside the picture, what this game reads; U and I; it closes
await S.section('keyscard', async () => {
  const LOOK = `(function () { const k = document.getElementById('keymap'), r = k.getBoundingClientRect(), s = document.getElementById('screen').getBoundingClientRect(), b = function (e) { return e.innerText.replace(/\\s+/g, ' ').trim(); }, mid = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2), e2 = document.elementFromPoint(r.right - 6, r.bottom - 6);
    return { open: !k.hidden, h: Math.round(r.height), w: Math.round(r.width), inside: r.left >= 0 && r.top >= 0 && r.right <= innerWidth && r.bottom <= innerHeight, over: !(r.right <= s.left || r.left >= s.right || r.bottom <= s.top || r.top >= s.bottom), whole: k.scrollHeight <= k.clientHeight + 1 && k.scrollWidth <= k.clientWidth + 1, top: k.contains(mid) && k.contains(e2), keys: Array.prototype.map.call(k.querySelectorAll('.km-key'), function (x) { return x.querySelector('kbd').textContent + x.querySelector('b').textContent; }).join(' '), text: b(k) }; })()`;
  const PAD = "navigator.getGamepads = function () { return [window.__pad ? { connected: true, mapping: 'standard', id: window.__pad, axes: [0, 0, 0, 0], buttons: Array.from({ length: 17 }, function () { return { pressed: false, value: 0 }; }) } : null]; };";
  for (const [w, h, phone, game, most] of [[1366, 768, false, 'ridge_run', 200], [1280, 600, false, 'cairnlight', 230], [1280, 600, false, 'ridge_run', 200], [1920, 1080, false, 'cairnlight', 230], [820, 700, false, 'ridge_run', 230], [390, 844, true, 'ridge_run', 120], [844, 390, true, 'cairnlight', 150]]) {
    const T = (x) => 'keyscard, ' + w + 'x' + h + ', ' + game + ': ' + x;
    await fresh(w, h, phone, '?cart=' + game); await sleep(700); await S.pressSel('#infoBtn'); await wait("!document.getElementById('keymap').hidden", 3000); await sleep(200); let l = await evj(LOOK);
    check(l.open && l.inside && !l.over && l.whole && l.top && l.h <= most, T('the card is whole inside the window, beside the picture, in front of everything (' + l.w + ' x ' + l.h + ')')); await S.shot('keys_' + w + '_' + game);
    if (!phone) check(game === 'cairnlight' ? /UX IY JA KB/.test(l.keys) && /QL1/.test(l.keys) && /CX VY/.test(l.keys) && /right stick/.test(l.text) : /JA KB/.test(l.keys) && !/[XY]$| (U|C|Q)\w/.test(l.keys) && !/stick/.test(l.text), T('it shows what this game reads (' + l.keys + ')'));
    else check(!l.keys && /The buttons on the handheld play/.test(l.text), T('a finger is told about the buttons, not about keys'));
    check(!/Undo|Find|editor/i.test(l.text), T('nothing of the editor is on it'));
    await S.pressSel('#infoBtn'); check(await wait("document.getElementById('keymap').hidden", 2000), T('the same button closes it'));
    await S.pressSel('#infoBtn'); await wait("!document.getElementById('keymap').hidden", 2000); const s = await evj("(function () { const r = document.getElementById('screen').getBoundingClientRect(); return [r.left + r.width / 2, r.top + 12]; })()"); await S.press(s[0], s[1]); check(await wait("document.getElementById('keymap').hidden", 2000), T('a press beside it closes it'));
    if (phone) continue;
    await S.pressSel('#infoBtn'); await wait("!document.getElementById('keymap').hidden", 2000); await esc(); check(await wait("document.getElementById('keymap').hidden", 2000), T('Esc closes it'));
  }
  // U and I are X and Y, for the game as well; the letters go into the code when one writes there
  await fresh(1280, 800, false, '?cart=hello'); await ev("(function () { EP.App.editor().setValue('global g: i64 = 0;\\n@entry fn entry() -> i64 { return 1; }\\n@on_tick fn tick() { cls(1); for (let mut b: i64 = 0; b < 10; b += 1) { if (btnp(b)) { g = g * 10 + b; } } num(g); }\\n'); })()"); await sleep(1500);
  await S.pressSel('#screen'); await ev('EP.App.__b = []'); const seen = [];
  for (const [k, code, vk] of [['j', 'KeyJ', 74], ['k', 'KeyK', 75], ['u', 'KeyU', 85], ['i', 'KeyI', 73], ['c', 'KeyC', 67], ['v', 'KeyV', 86]]) { await S.g.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: k, code, windowsVirtualKeyCode: vk }); await sleep(60); seen.push(k + ((await ev('EP.App.state.buttons')) | 0)); await S.g.send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code, windowsVirtualKeyCode: vk }); await sleep(40); }
  check(seen.join() === 'j16,k32,u256,i512,c256,v512', 'keyscard: J K U I are A B X Y, and C V too (' + seen.join() + ')');
  await S.pressSel('#infoBtn'); await wait("!document.getElementById('keymap').hidden", 2000); check(/UX IY JA KB/.test((await evj(LOOK)).keys), 'keyscard: a game that reads them has X and Y on its card'); await esc();
  // a gamepad: its buttons instead; away again: the keys
  await ev(PAD + "window.__pad = 'Xbox Controller'; window.dispatchEvent(new Event('gamepadconnected')); 1"); await S.pressSel('#infoBtn'); await wait("!document.getElementById('keymap').hidden", 2000); let p = await evj(LOOK);
  check(/Your gamepad is connected/.test(p.text) && /AA BB XX YY/.test(p.keys) && p.inside && !p.over, 'keyscard: with a gamepad its buttons stand there (' + p.keys + ')'); await S.shot('keys_pad');
  await ev("window.__pad = ''; window.dispatchEvent(new Event('gamepaddisconnected')); 1"); check(/JA KB/.test((await evj(LOOK)).keys), 'keyscard: and the keys again when it is gone'); await esc();
  // the code's own keys: in the menu of the three dots
  await S.pressSel('#btnMore'); await sleep(150); check(/Undo\s*Ctrl Z/.test(await ev("document.querySelector('.menu-keys').innerText")), 'keyscard: the keys of the code stand in the menu'); await S.shot('keys_menu'); await press('.menu-keys [data-for=btnFind]'); check(await wait("document.querySelector('.ide-find') && document.querySelector('.ide-find').getClientRects().length", 4000), 'keyscard: and Find there finds'); await esc();
  // the control: a card pushed out of the window is seen
  await S.pressSel('#infoBtn'); await wait("!document.getElementById('keymap').hidden", 2000); await ev("document.getElementById('keymap').style.top = '-40px'"); check(!(await evj(LOOK)).inside, 'control: a card that sticks out is found'); await esc();
});

// what a stranger meets on the live page: a name that is not there, a mistake, the first game, the first seconds on a slow line
await S.section('stranger', async () => {
  const box = (sel) => evj(`(function () { const e = document.querySelector(${q(sel)}), r = e && e.getClientRects().length ? e.getBoundingClientRect() : null; return r && { x: r.left, y: r.top, r: r.right, b: r.bottom, w: r.width, h: r.height }; })()`);
  for (const [w, h] of [[390, 844], [1280, 800]]) {
    const phone = w < 600, T = (x) => 'stranger, ' + w + ' px: ' + x, said = () => ev("(document.querySelector('.dlg-ask h2') || {}).textContent || ''");
    for (const [at, words] of [['?cart=no_such_game', 'There is no game called no_such_game here'], ['?cart=Not%20A%20Name!', 'There is no game called Not A Name! here'], ['nothing-here', 'There is nothing at /nothing-here'], ['two/parts', 'There is nothing at /two/parts'], ['?nothing=Send%20us%20your%20password', 'There is nothing at that address']]) {
      await fresh(w, h, phone, at); check(await wait(`((document.querySelector('.dlg-ask h2') || {}).textContent || '') === ${q(words)}`, 20000), T(at + ' says so (' + await said() + ')'));
      check((await ev('location.pathname + location.search')) === '/' && (await ev('EP.App.state.cartId')) === 'launcher', T('the start menu is behind it, and the address that led nowhere is gone (' + await ev('location.pathname + location.search') + ')'));
      if (at === '?cart=no_such_game') { await sleep(300); await S.shot('missing_' + w); }
      await press('.dlg-ask .tb-main', 'Look in the Market'); check(await wait("document.querySelector('.ep-mkt-list .gm-card')", 10000), T('and its button opens the Market')); await esc();
    }
    await fresh(w, h, phone, '?cart=hello'); await sleep(800); check((await said()) === '', T('control: a game that is there says nothing'));
    // Sign in: first a small window that says what comes, and its button goes there and back again
    if (phone) { await press('.ph-tab:nth-child(5)'); await wait("document.querySelector('.ph-menu.ph-open')", 3000); await sleep(300); }
    await press('.auth-signin', 'Sign in'); await sleep(300);
    { const t = await ev("(document.querySelector('.dlg-ask .auth-how') || {}).textContent || ''"), b = await ev("Array.prototype.map.call(document.querySelectorAll('.dlg-ask .auth-provider-btn'), function (x) { return x.textContent; }).join()");
      check(/^You sign in with .+ and come back here\.$/.test(t) && /^Sign in with .+/.test(b) && (await ev('location.pathname')) === '/', T('Sign in says first what comes, with one button for each way in (' + t + ' | ' + b + ')')); await S.shot('sign_in_window_' + w); }
    await press('.dlg-ask .auth-provider-btn'); await sleep(500); await loaded(); check(await wait("!!document.querySelector('.acc-name')", 10000) && (await ev('location.pathname')) === '/', T('its button signs in, and one is back on the page'));
    await fresh(w, h, phone, '?cart=hello'); await sleep(500);
    // the publish page tells what the button does to somebody who is not signed in
    if (phone) { await press('.ph-tab:nth-child(5)'); await wait("document.querySelector('.ph-menu.ph-open')", 3000); }
    await press('#btnShare'); await wait("document.querySelector('.dlg-share #btnPublish')", 8000); await press('#btnPublish'); await publishOpen();
    { const l = await box('.pb-how'), b = await box('.dlg-publish [data-act=publish]'), t = await ev("document.querySelector('.pb-how').textContent"); check(l && b && l.b <= b.b && /^You sign in with .+\. What you wrote here stays\.$/.test(t), T('before signing in one sentence says what comes (' + t + ')')); await S.shot('sign_in_' + w); }
    await esc(); await esc(); if (phone) { await ev('EP.App.phone.closeAll()'); await wait('EP.App.phone.stack().length === 0', 4000); }
    // a mistake: read whole, the help on a line of its own on a phone; put right, nothing is marked any more
    const write = (from, to) => ev(`(function () { const e = EP.App.editor(); e.replaceAll(e.getValue().replace(${q(from)}, ${q(to)}), { notify: true, kind: 'cmd' }); })()`), mark = () => ev("(document.querySelector('#tabLog .ws-mark') || {}).textContent || ''");
    await write('cls(', 'clss('); await wait('EP.App.state.errCount > 0', 10000); if (phone) await ev('EP.App.phone.showCode()'); await sleep(500);
    const line = await evj("(function () { const t = document.getElementById('statusText'), h = t.querySelector('.st-help'), a = t.getBoundingClientRect(), b = h && h.getBoundingClientRect(); return { text: t.textContent, help: h && h.textContent, whole: t.scrollWidth <= t.clientWidth + 1 && t.scrollHeight <= t.clientHeight + 1, own: !!b && b.top > a.top + 8 && b.left <= a.left + 1 }; })()");
    check(/^Line \d+: unknown function 'clss'\. Did you mean 'cls'\?/.test(line.text) && line.help === "Did you mean 'cls'?" && line.whole && line.own === phone, T('a mistake is read whole' + (phone ? ', the help on a line of its own' : '') + ' ' + JSON.stringify(line)));
    await S.shot('mistake_' + w); if (phone) { const j = await box('.ph-errjump'); check(j && j.w >= 44 && j.h >= 44 && j.r <= w, T('the way to it is an arrow beside it')); }
    const marked = await mark(); await write('clss(', 'cls('); await wait('EP.App.state.errCount === 0', 10000); await sleep(300);
    check(marked === '1' && (await mark()) === '', T('put right, the Log has no mark any more (' + marked + ' then "' + await mark() + '")'));
    // the control: something that went wrong while the game ran stays marked until somebody looks
    await write('cls(1);', 'cls(1 / (frame() * 0));'); await wait("document.getElementById('statusChip').dataset.state !== 'LIVE'", 10000); await sleep(300); await write('cls(1 / (frame() * 0));', 'cls(1);'); await wait("document.getElementById('statusChip').dataset.state === 'LIVE'", 10000); await sleep(300);
    check((await mark()) === '!', T('control: a game that stopped while it ran stays marked ("' + await mark() + '")'));
    // a new game: no copy of the start menu, a copy of a real game by its name
    const choices = async () => { if (phone) { await ev('EP.App.phone.closeAll()'); await wait('EP.App.phone.stack().length === 0', 4000); await press('.ph-tab:nth-child(5)'); await wait("document.querySelector('.ph-menu.ph-open')", 3000); await sleep(300); } await press('#btnGame'); await wait("document.querySelector('.dlg-open-game')", 5000); await press('.dlg-open-game [data-act=new]'); await wait("document.querySelector('.dlg-ask .dlg-input')", 5000); const t = await ev("Array.prototype.map.call(document.querySelectorAll('.dlg-ask input[type=radio]'), function (r) { return r.parentNode.textContent.trim(); }).join(' | ')"); await esc(); await esc(); return t; };
    const c1 = await choices(); await fresh(w, h, phone, '?first=1'); await wait("EP.App.state.cartId === 'launcher'", 10000); const c2 = await choices();
    check(/Start from a copy of Hello$/.test(c1) && c2 === '', T('New game offers a copy of the game that is open, and never one of the start menu (' + c1 + ' ; ' + c2 + ')'));
  }
  // the Docs begin with the first step; at a laptop's size one scrollbar
  await fresh(1366, 768, false, '?cart=hello'); await ev(tool('docs')); await wait("document.querySelector('.dx-view h2')", 20000); await sleep(500);
  const docs = await evj("(function () { const v = document.querySelector('.dx-view'), t = v.innerText, o = v.querySelector('ol li'); return { first: o && o.textContent.slice(0, 8), near: o && o.getBoundingClientRect().top < innerHeight, hard: [t.indexOf('native'), t.indexOf('ext_math')].filter(function (i) { return i >= 0; }).every(function (i) { return i > t.indexOf('Share it.'); }), bars: [document.documentElement.scrollHeight > innerHeight ? 'the page' : ''].concat(Array.prototype.filter.call(document.querySelectorAll('#apiPanel, #apiPanel *'), function (e) { return e.getClientRects().length && e.scrollHeight > e.clientHeight + 2 && /auto|scroll/.test(getComputedStyle(e).overflowY); }).map(function (e) { return e.className; })).filter(Boolean) }; })()");
  check(docs.first === 'Make it.' && docs.near && docs.hard && docs.bars.length === 1, 'stranger: the Docs begin with the first step, the hard words come later, and one bar scrolls ' + JSON.stringify(docs)); await S.shot('docs_first');
  // a slow line: a phone has its own page from the first picture on, and after two seconds it says how far it is
  await S.setViewport(390, 844, true); await S.g.nav('about:blank'); await S.g.send('Network.enable'); await S.g.send('Network.setCacheDisabled', { cacheDisabled: true }); await S.g.send('Network.emulateNetworkConditions', { offline: false, latency: 200, downloadThroughput: 400000, uploadThroughput: 40000 });
  S.g.send('Page.navigate', { url: SITE + '?cart=hello' });
  const seen = []; let first = null; for (let i = 0; i < 400; i++) { await sleep(60); let v = null; try { v = await evj("({ on: !!document.getElementById('ovLoading'), t: (document.getElementById('ovLoading') || {}).textContent || '', hid: (document.getElementById('ovLoading') || {}).hidden, desk: !!document.getElementById('workCol') && !document.querySelector('.ph-open') && document.getElementById('workCol').checkVisibility() && document.getElementById('workCol').getBoundingClientRect().top < innerHeight && getComputedStyle(document.getElementById('workCol')).position !== 'fixed', top: !!document.querySelector('.top') && document.querySelector('.top').getClientRects().length > 0, ran: !!(window.EP && EP.App), css: Array.prototype.filter.call(document.styleSheets, function (c) { return /(console|ui_kit|fonts)\\.css/.test(c.href || ''); }).length })"); } catch (e) { continue; } if (!v.on || v.css < 3) continue;      // (before its style sheets are there the browser paints nothing)
    if (!first) first = v; if (v.desk || v.top) { first = v; break; } const m = /LOADING(\d+)%/.exec(v.t); if (m) seen.push(+m[1]); if (seen.length && seen[seen.length - 1] > seen[0] && v.ran) break; }
  await S.g.send('Network.emulateNetworkConditions', { offline: false, latency: 0, downloadThroughput: -1, uploadThroughput: -1 }); await S.g.send('Network.setCacheDisabled', { cacheDisabled: false });
  check(first && !first.desk && !first.top, 'stranger: on a slow line a phone never shows the page of a desktop ' + JSON.stringify(first));
  check(seen.length > 1 && seen.every((x, i) => i === 0 || x >= seen[i - 1]) && seen[seen.length - 1] > seen[0] && seen[seen.length - 1] <= 95, 'stranger: LOADING says how far it is, and only goes up (' + Array.from(new Set(seen)).join(', ') + ')');
  await loaded(); await ev("document.documentElement.classList.remove('ph', 'ph-bar', 'ph-soon')"); check(await ev("document.querySelector('.top').getClientRects().length > 0"), 'control: without what the head decides the page of a desktop is there'); await ev("document.documentElement.classList.add('ph', 'ph-bar', 'ph-soon')");
  check(await wait("document.getElementById('ovLoading').hidden && document.getElementById('ovLoading').textContent === 'LOADING'", 10000), 'stranger: and then the game runs');   // (page_first.js takes its line away when it looks the next time)
});

// a link to a game on a slow line: from the first picture on the console's screen shows what is coming, then the game; nobody sees the start menu on the way
await S.section('coming', async () => {
  const put = (slug, title, from) => { const dir = path.join(games, slug), text = fs.readFileSync(path.join(root, 'console', 'carts', from + '.ember')), icon = fs.readFileSync(path.join(root, 'market', 'carts', 'star_hopper', 'icon.bmp')); fs.mkdirSync(dir, { recursive: true }); fs.writeFileSync(path.join(dir, 'cart.ember'), text); fs.writeFileSync(path.join(dir, 'icon.bmp'), icon);
    const sum = (b) => createRequire(import.meta.url)('node:crypto').createHash('sha256').update(b).digest('hex'); fs.writeFileSync(path.join(dir, 'meta.json'), JSON.stringify({ kind: 'game', slug, title, author: 'somebody', tag: 'GAME', summary: 'Comes slowly.', version: '1.0.0', version_code: 10000, min_runtime_version: 10000, size_bytes: text.length, sha256: sum(text), has_icon: true, icon_size_bytes: icon.length, icon_sha256: sum(icon) })); };
  put('dragon_hill', 'Dragon Hill', 'warmlings'); put('far_shore', 'Far Shore', 'last_ember');
  const LATE = (u) => (/api\/v1\/index\.json/.test(u) ? { wait: 2500 } : /dragon_hill\/cart\.ember|far_shore\/cart\.ember/.test(u) ? { wait: 200, bits: 24, gap: 120 } : /icon\.bmp/.test(u) && !/v=/.test(u) ? { wait: 400 } : null);
  const LOOK = "({ sign: window.EP && EP.Sign && EP.Sign.state(), hid: (document.getElementById('ovLoading') || { hidden: true }).hidden, drawn: !!document.querySelector('.ov-sign'), cart: window.EP && EP.App ? EP.App.state.cartId : '', ran: !!(window.EP && EP.App && EP.App.state.loaded && EP.App.M._ec_stat(0) > 0), dlg: !!document.querySelector('.dlg'), at: location.search, tick: window.EP && EP.App && EP.App.M ? EP.App.M._ec_stat(0) : 0, css: Array.prototype.filter.call(document.styleSheets, function (c) { return /(console|ui_kit|fonts)\\.css/.test(c.href || ''); }).length })";
  // every 40 ms what is on the screen, until the game runs (or the sign asks)
  const watch = async (until, ms = 30000) => { const seen = []; for (const t0 = Date.now(); Date.now() - t0 < ms;) { let v = null; try { v = await evj(LOOK); } catch (e) { /* between two pages */ } if (v && v.css >= 3) { seen.push(v); if (until(v)) break; } await sleep(40); } return seen; };
  const up = (l) => l.map((v) => v.sign && v.sign.shown).filter((x) => typeof x === 'number').every((x, i, a) => i === 0 || x >= a[i - 1] - 1e-9);
  for (const [w, h, phone] of [[390, 844, true], [844, 390, true], [1280, 800, false]]) {
    const T = (x) => 'coming, ' + w + 'x' + h + ': ' + x;
    await fresh(w, h, phone); await ev('localStorage.clear()'); await S.g.nav('about:blank'); slow = LATE;
    S.g.send('Page.navigate', { url: SITE + '?market_cart=dragon_hill' });
    const l = await watch((v) => v.hid && v.ran), before = l.filter((v) => !v.hid), named = l.filter((v) => v.sign && v.sign.by), last = l[l.length - 1];
    check(before.length > 20 && l.every((v) => !v.hid || v.cart === 'dragon_hill') && last.cart === 'dragon_hill' && last.hid, T('the sign from the first picture on, then the game, and nothing else between (' + before.length + ' looks at the sign, then ' + last.cart + ')'));
    check(before.every((v) => v.sign && v.sign.title === 'Dragon Hill') && named.length > 5 && named.every((v) => v.sign.by === 'somebody') && named.some((v) => v.sign.face), T('it has the name at once, then who made it and its picture'));
    check(up(l) && new Set(before.map((v) => Math.round(v.sign.shown * 50))).size > 8, T('one bar for all of it, which only goes up (' + before.filter((v, i) => i % 12 === 0).map((v) => Math.round(v.sign.shown * 100)).join(', ') + ')'));
    check(/market_cart=dragon_hill/.test(last.at) && !last.dlg, T('the address stays, and no window lies over the game'));
    // the picture lies exactly where the game's will be
    await S.g.nav('about:blank'); await ev('1'); S.g.send('Page.navigate', { url: SITE + '?market_cart=far_shore' }); await watch((v) => v.sign && v.sign.face && v.ran === false && v.cart !== '', 15000); await S.shot('coming_' + w);
    const spot = () => evj("['.ov-sign', '#screen'].map(function (q) { const r = document.querySelector(q).getBoundingClientRect(); return [r.left, r.top, r.width, r.height].map(Math.round); })"), at = await spot(); await watch((v) => v.hid && v.ran); const then = await evj("(function () { const r = document.getElementById('screen').getBoundingClientRect(); return [r.left, r.top, r.width, r.height].map(Math.round); })()");
    check(w === 390 || at[0].every((x, i) => Math.abs(x - then[i]) <= 1), T('the sign stands where the game will stand ' + JSON.stringify([at[0], then])));      // (upright the line of the linked game comes under the handheld, and the handheld gives it room)
    // it does not arrive: what happened, and two ways on, by the finger and by the buttons of the handheld
    await ev('localStorage.clear()'); slow = (u) => (/dragon_hill\/cart\.ember/.test(u) ? { dead: 503 } : null); await go('?market_cart=dragon_hill&x=1').catch(() => 0); await watch((v) => v.sign && v.sign.failed, 15000);
    const bad = await evj("({ s: EP.Sign.state(), b: Array.prototype.map.call(document.querySelectorAll('.ov-press'), function (x) { const r = x.getBoundingClientRect(), e = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2); return [x.getAttribute('aria-label'), Math.round(r.height), e === x]; }) })");
    check(/^The game did not arrive\. Are you online\?$/.test(bad.s && bad.s.failed) && bad.b.map((x) => x[0]).join() === 'Try again,Look in the Market' && bad.b.every((x) => x[2] && x[1] >= (phone ? 38 : 30)), T('it did not arrive: the sign says so, with two buttons that can be pressed ' + JSON.stringify(bad.b))); await S.shot('coming_failed_' + w);
    slow = null; await S.pressEl("document.getElementById('btnA')", 'A', { key: true }); const again = await watch((v) => v.hid && v.ran, 15000); check(again[again.length - 1].cart === 'dragon_hill', T('A tries again, and the game comes'));
    await ev('localStorage.clear()'); slow = (u) => (/dragon_hill\/cart\.ember/.test(u) ? { dead: 503 } : null); await go('?market_cart=dragon_hill&x=2').catch(() => 0); await watch((v) => v.sign && v.sign.failed, 15000); await S.pressEl("document.querySelectorAll('.ov-press')[1]", 'Look in the Market');
    check(await wait("!!document.querySelector('.ep-mkt-list .gm-card')", 10000) && (await ev('EP.App.state.cartId')) === 'launcher' && !/market_cart/.test(await ev('location.search')), T('the other button leads to the Market, with the start menu behind it')); slow = null; await esc();
    // Play in the Market: its window goes at once, the game that was there stands still, and the sign shows what comes
    await go('?cart=last_ember'); await ev("localStorage.removeItem('ember-pocket:v1:mcarts')"); await go('?cart=last_ember'); await ev("document.querySelector('.auth-market-btn').click(), 1"); await wait("!!document.querySelector('.ep-mkt-list [data-slug=dragon_hill]')", 10000); await sleep(300); slow = LATE;
    await S.pressEl("document.querySelector('.ep-mkt-list [data-slug=dragon_hill] .tb-main')", 'Play'); const p = await watch((v) => v.hid && v.cart === 'dragon_hill' && v.ran, 20000), under = p.filter((v) => !v.hid && v.cart === 'last_ember');
    check(under.length > 10 && under.every((v) => v.sign && v.sign.title === 'Dragon Hill' && !v.dlg) && new Set(under.map((v) => v.tick)).size === 1 && up(under) && p[p.length - 1].cart === 'dragon_hill', T('Play in the Market: the window is gone, the sign is there, the game under it stands still (' + under.length + ' looks, ticks ' + Array.from(new Set(under.map((v) => v.tick))).join() + ')')); slow = null;
  }
  // the console's own Market, in the start menu: it has a bar of its own, which moves with what has come (SELECT shows the Market, A takes the first game)
  await fresh(1280, 800, false, '?first=1'); await ev('localStorage.clear()'); await go(''); await wait("EP.App.state.cartId === 'launcher' && EP.App.state.loaded", 10000); await sleep(2500);
  await ev(`(function () { const M = EP.App.M, f = M._ec_market_set_progress; window.__pct = []; M._ec_market_set_progress = function (p) { window.__pct.push(p); return f.apply(M, arguments); }; })()`);
  slow = (u) => (/cart\.ember/.test(u) ? { wait: 200, bits: 12, gap: 250 } : null);
  await S.pressSel('#screen'); await S.key('Shift', 'ShiftLeft', 16); await sleep(1500); await ev('window.__pct.length = 0'); await S.key('z', 'KeyZ', 90); await sleep(1500); await S.shot('coming_menu'); await wait('window.__pct.indexOf(100) >= 0', 20000);
  const pct = await evj('window.__pct'), steps = pct.filter((x) => x > 10 && x < 76); check(new Set(steps).size > 4 && steps.every((x, i) => i === 0 || x >= steps[i - 1]), 'coming: the bar of the start menu\'s own Market moves with what has come (' + pct.slice(0, 16).join(', ') + ')'); slow = null;
});

{ const e = S.errs().filter((l) => !/Failed to load resource|40[134]/.test(l)); check(e.length === 0, 'no errors in the page\'s console' + (e.length ? ': ' + e.slice(0, 3).join(' | ') : '')); }
market.close();
S.finish('ui_check');
