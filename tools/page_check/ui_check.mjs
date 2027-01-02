// node ui_check.mjs [repo_root] : the page as a whole, the way a person meets it (web/console: ui_kit, ui_workspace, ui_open, share_ui, ui_publish).
//   HS=/path/to/chromium OUT=/some/dir [PORT=9481 DBG=9491] [ONLY=regexp of section names] node tools/page_check/ui_check.mjs [repo_root]
// Sections: rows (nothing in the rows over the editor and in the dialogs wraps, is cut off or lies outside the window, at 1920, 1440, 1280, 1024 and 390, 360, 320 px,
// and everything there is big enough for a mouse or a finger), keys (every control of every tool has a name and is reached with the keyboard; dialogs take the focus, give
// it back and close with Esc), publish (from a page with a game to that game in the Market in at most five presses besides typing; a brand new game in five when signed in;
// signing in, closing, a reload and a refusal lose nothing that was typed), market (a link to a game plays it and says whose it is; one that is gone says so; an update of a
// game without a picture gets one and says so), scores (the scoreboards in the Market: a list of a game's boards by the names of the game, nothing for a game with one board, a
// field where nobody knows them; times as times; with a mouse, a finger and the keyboard, light and dark).
// Controls: a row made too narrow, a button without a name and out of the keyboard's reach, a draft that was wiped: each is found.
// It runs the Market of tools/market/server.cjs on this computer, with a copy of its games and the sign-in for developers. Nothing reaches the real one.
import fs from 'node:fs';
import path from 'node:path';
import { createRequire } from 'node:module';
import { start, sleep } from './lib_author.mjs';
import { tool } from './person.mjs';

const S = start(9481, 9491), { check, root, OUT } = S;
const { createMarketServer } = createRequire(import.meta.url)(path.join(root, 'tools', 'market', 'server.cjs'));
const games = fs.mkdtempSync(path.join(OUT, 'games.'));
fs.cpSync(path.join(root, 'market', 'carts'), games, { recursive: true });
const market = createMarketServer({ cartsDir: games, staticWebDir: path.join(root, 'web', 'console'), allowDevAuth: true, rateLimitMax: 1000, env: { EMBER_NEW_AUTHOR_CARTS: '50' } });   // (a new account may have two games in its first week: here one account makes them all)
let refusal = null;                                   // what the Market says to the next games instead of taking them
{ const real = market.listeners('request'); market.removeAllListeners('request');
  market.on('request', (a, b) => { if (refusal && a.method === 'POST' && a.url.endsWith('/carts')) { a.resume(); b.writeHead(refusal.status, { 'content-type': 'application/json' }); b.end(JSON.stringify({ ok: false, error: refusal.error })); } else real.forEach((f) => f.call(market, a, b)); }); }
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
  check(/^Update Paper Kite \(version 2\)$/.test(await ev("document.querySelector('.dlg-publish h2').textContent")) && (await mainWord()) === 'Publish update', 'publish: the second time it is an update, version 2');
  await type('#pb-news', 'A longer tail.'); await type('#pb-line', 'Fly it as high as the thread goes.');
  await esc(); await wait("!document.querySelector('.dlg-publish')", 3000);
  await go('?cart=hello'); await press('#btnGame'); await press('.dlg-open-game [data-game=my_paper_kite]'); await wait("EP.App.state.cartId === 'my_paper_kite' && EP.App.state.loaded", 10000);
  const shown = () => ev("[EP.App.state.cartId].concat(Array.prototype.map.call(document.querySelectorAll('.dlg h2'), function (x) { return x.textContent; })).join(' | ')");
  const reopen = async () => { await press('#btnShare'); await wait("document.querySelector('.dlg-share #btnPublish')", 5000); await press('#btnPublish'); await publishOpen(); };
  await reopen();
  check((await field('pb-news')) === 'A longer tail.' && /as the thread goes/.test(await field('pb-line')), 'publish: closed and the page loaded anew, both sentences are still there (' + await shown() + ')');
  refusal = { status: 403, error: 'this name was used by another cart; ask an admin' };
  await press('.dlg-publish [data-act=publish]');
  check(await wait("!document.getElementById('pb-title-err').hidden && /Give yours another title/.test(document.getElementById('pb-title-err').textContent)", 8000), 'publish: a refusal about the name stands at the title, in a sentence (' + await ev("document.getElementById('pb-title-err').textContent") + ')');
  check((await field('pb-news')) === 'A longer tail.' && !/cart|admin/.test(await ev("document.getElementById('pb-title-err').textContent")), 'publish: and nothing typed is gone, nothing of the server\'s words is shown');
  refusal = null;
  await press('.dlg-publish [data-act=publish]'); await out();
  { const c = await inMarket('paper_kite'); check(!!c && c.version === '2.0.0' && c.changelog === 'A longer tail.', 'publish: the same button sends it after that: version 2 is out ' + JSON.stringify(c && [c.version, c.changelog])); }
  // the control: a draft that is wiped is missed
  await esc(); await reopen(); await type('#pb-line', 'Gone in a moment.'); await sleep(400); await esc();
  await ev("localStorage.removeItem('ember-pocket:v1:publish:my_paper_kite')"); await go('?cart=my_paper_kite'); await wait("EP.App.state.cartId === 'my_paper_kite'", 10000); await reopen();
  check((await field('pb-line')) !== 'Gone in a moment.', 'control: with the kept text taken away the sentence is gone (' + await field('pb-line') + ')');
  await esc();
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
  await press('.dlg-publish [data-act=publish]'); await out();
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
  const words = () => ev("(document.querySelector('.dlg .ep-mkt-lb-host') || {}).textContent || ''");
  for (const [w, h, phone] of [[1280, 800, false], [390, 844, true], [320, 568, true]]) for (const theme of ['light', 'dark']) {
    await fresh(w, h, phone, '?cart=hello'); await ev(`document.documentElement.setAttribute('data-theme', '${theme}')`);
    const at = `scores, ${w} px, ${theme}: `;
    // the way a person goes: the Market, the game, its scores
    const scores = async (title) => {
      if (await ev("!!document.querySelector('.ep-mkt-lb-host')")) await press('.dlg .ep-mkt-controls > button');        // back to the Market
      else { if (phone) { await press('.ph-tab:nth-child(5), .ph-fab'); if (await ev("!document.querySelector('.ph-menu.ph-open')")) await press('.ph-head > .ph-ibtn:last-child'); await still(); } await press('.auth-market-btn'); }
      await wait("document.querySelector('.ep-mkt-list .gm-card')", 10000); await type('.ep-mkt-search', title); await still();
      await S.pressEl(`Array.prototype.filter.call(document.querySelectorAll('.ep-mkt-list button'), function (b) { return b.textContent === 'Scores'; })[0]`, 'Scores of ' + title);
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
  await S.pressEl(`Array.prototype.filter.call(document.querySelectorAll('.ep-mkt-list button'), function (b) { return b.textContent === 'Scores'; })[0]`, 'Scores'); await wait("document.querySelector('.ep-pub-table')", 10000);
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

{ const e = S.errs().filter((l) => !/Failed to load resource|40[134]/.test(l)); check(e.length === 0, 'no errors in the page\'s console' + (e.length ? ': ' + e.slice(0, 3).join(' | ') : '')); }
market.close();
S.finish('ui_check');
