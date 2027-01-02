/* The gentle "install the app" prompt of the staged site (tools/pwa/stage_pwa.py copies it there; the page in web/console/ never has it).
 *
 *   installed already       nothing is shown: the page runs as an app, or the browser says that the app is on this device
 *   Chrome, Edge, Samsung   the browser hands over its install dialog (beforeinstallprompt): one click on our button opens it
 *   iPhone, iPad            no web page can install itself there: the click shows the steps (Share, Add to Home Screen)
 *   Safari on a Mac,        the same, with that browser's steps
 *   Firefox on Android
 *   any other browser       it cannot install the page, so nothing is offered
 *
 * Gentle: a small card with one sentence, after WAIT_FIRST ms of looking at the page (WAIT_AGAIN on a later visit), never over the game, its buttons or the bar of a
 * phone (where nothing is free for it there is only the button in the menu), never taking the focus. "Not now" keeps it away for SNOOZE_DAYS[0] days, a second time for SNOOZE_DAYS[1], and a third time for good. The button "Install app"
 * (the menu of the three dots) stays for as long as the app can be installed. The rules above create() are tested in pwa_install_test.cjs.
 * ASCII only. */
(function () {
  'use strict';
  const KEY = 'ember-pocket.install';
  const DAY = 86400000;
  const RULES = { WAIT_FIRST: 60000, WAIT_AGAIN: 6000, SNOOZE_DAYS: [30, 90], ROOM: 74 };      // ROOM: the height the card takes over the bar, in CSS px

  // What the browser is, as far as installing goes: 'ios' | 'mac-safari' | 'android-firefox' | ''.
  function family(nav) {
    const ua = String(nav.userAgent || ''), touch = nav.maxTouchPoints || 0;
    if (/iPhone|iPad|iPod/.test(ua) || (/Macintosh/.test(ua) && touch > 1)) return 'ios';   // an iPad says it is a Mac
    if (/Android/.test(ua) && /Firefox\//.test(ua)) return 'android-firefox';
    const safari = /Macintosh/.test(ua) && /Version\/(\d+)[.\d]* Safari\//.exec(ua);
    if (safari && !/Chrom(e|ium)|Edg|OPR|Firefox/.test(ua) && +safari[1] >= 17) return 'mac-safari';   // Add to Dock came with Safari 17
    return '';
  }

  // Is the page running as the installed app? (display-mode fullscreen is left out: a page in a tab has it too while something is full screen.)
  function runsAsApp(win) {
    const mode = function (m) { try { return !!win.matchMedia('(display-mode: ' + m + ')').matches; } catch (e) { return false; } };
    return win.navigator.standalone === true || mode('standalone') || mode('minimal-ui') || mode('window-controls-overlay') ||
      /^android-app:\/\//.test(String(win.document.referrer || ''));
  }

  // How it can be installed here: 'dialog' (the browser gave us its dialog), 'steps', or '' (it cannot, or it is installed already).
  function way(s) {
    if (s.asApp || s.installed) return '';
    if (s.dialog) return 'dialog';
    return s.family ? 'steps' : '';
  }

  // What is remembered: { no: how often "not now" was chosen, until: when we may ask again, seen: an earlier visit }.
  function readMemory(text) {
    let m = null;
    try { m = JSON.parse(text); } catch (e) { /* nothing, or not ours */ }
    const n = function (v) { return typeof v === 'number' && isFinite(v) && v >= 0 ? v : 0; };
    return { no: n(m && m.no), until: n(m && m.until), seen: !!(m && m.seen) };
  }
  function mayAsk(m, now) {
    if (m.no > RULES.SNOOZE_DAYS.length) return false;
    return now >= m.until || m.until > now + 366 * DAY;           // a clock that was wrong once must not silence it for ever
  }
  function afterNo(m, now) {
    const days = RULES.SNOOZE_DAYS[m.no];
    return { no: m.no + 1, until: days ? now + days * DAY : 0, seen: true };
  }

  const STEPS = {
    'ios': ['Tap Share, the square with the arrow (it may be in the ... menu).', 'Choose "Add to Home Screen", then "Add".'],
    'mac-safari': ['Open the File menu, or Share in the toolbar.', 'Choose "Add to Dock", then "Add".'],
    'android-firefox': ['Open the browser menu, the three dots.', 'Choose "Install" or "Add to Home screen".']
  };

  const CSS = [
    '.pwa-card { position: fixed; z-index: 30; right: 16px; bottom: 16px; width: min(400px, calc(100vw - 32px)); min-height: 60px; box-sizing: border-box; padding: 8px 54px 8px 12px;',
    '  display: grid; grid-template-columns: 36px 1fr auto; gap: 4px 10px; align-items: center; border-radius: 14px; color: #e6e8ec; background: #161a22;',
    '  border: 1px solid rgba(255,255,255,.14); box-shadow: 0 8px 28px rgba(0,0,0,.35); font: 500 13px/1.35 var(--sans, system-ui, sans-serif); }',
    '.pwa-card[hidden], .pwa-btn[hidden], .pwa-steps[hidden] { display: none; }',
    '@media (prefers-reduced-motion: no-preference) { .pwa-card { animation: pwa-in .35s ease; } @keyframes pwa-in { from { opacity: 0; } } }',
    '.pwa-card img { width: 36px; height: 36px; border-radius: 9px; }',
    '.pwa-go { min-height: 44px; padding: 0 16px; border: 0; border-radius: 999px; background: #d4401c; color: #fff8e7; font: 800 13px var(--sans, system-ui, sans-serif); cursor: pointer; }',
    '.pwa-no { position: absolute; top: 0; right: 0; width: 44px; height: 44px; padding: 0; border: 0; background: none; color: #a5b2c4; font: 400 22px/1 var(--sans, system-ui, sans-serif); cursor: pointer; }',
    '.pwa-go:focus-visible, .pwa-no:focus-visible { outline: 2px solid #ffb53d; outline-offset: 2px; }',
    '.pwa-steps { grid-column: 1 / -1; margin: 6px 0 0; padding: 8px 0 0 20px; border-top: 1px solid rgba(255,255,255,.14); }',
    '.pwa-steps li { margin: 4px 0; }',
    /* a phone with the bar: over the bar, under the buttons (fits() below says whether there is room) */
    'html.ph-bar .pwa-card { left: 10px; right: 10px; bottom: calc(var(--ph-bar, 58px) + var(--ph-b, 0px) + 7px); width: auto; }',
    /* a phone with the floating Code button (small or lying on its side): only the button, in the free band beside it */
    'html.ph-float .pwa-card { display: flex; left: calc(12px + var(--ph-l, 0px)); right: auto; bottom: calc(12px + var(--ph-b, 0px)); width: auto; max-width: calc(100vw - 150px); min-height: 48px; padding: 0 2px 0 4px; border-radius: 24px; grid-template-columns: auto auto; gap: 0; }',
    'html.ph-float .pwa-card img, html.ph-float .pwa-card .pwa-text { display: none; }',
    'html.ph-float .pwa-card .pwa-go { min-height: 40px; padding: 0 12px; }',
    'html.ph-float .pwa-card .pwa-no { position: static; width: 44px; }',
    'html.ph-float .pwa-card.pwa-open { display: block; width: min(300px, calc(100vw - 24px)); max-width: none; padding: 8px 48px 8px 10px; border-radius: 14px; }',
    'html.ph-float .pwa-card.pwa-open .pwa-no { position: absolute; }',
    /* the line of a linked game stands at the same place */
    'html.ph-chipped.ph .pwa-card:not(.pwa-open) { display: none; }',
    /* asked for in the phone\'s menu: above that menu */
    'html.ph .pwa-card.pwa-top { z-index: 80; }',
    'html[data-ph-kb] .pwa-card { display: none; }'
  ].join('\n');

  function create(win) {
    const doc = win.document, nav = win.navigator;
    const s = { asApp: runsAsApp(win), installed: false, dialog: null, family: family(nav) };
    let memory = { no: 0, until: 0, seen: false }, card = null, btn = null, waited = 0, timer = 0, asked = false;

    function load() { try { memory = readMemory(win.localStorage.getItem(KEY)); } catch (e) { /* no storage: asks once a visit */ } }
    function save() { try { win.localStorage.setItem(KEY, JSON.stringify(memory)); } catch (e) { /* as above */ } }
    function make(tag, cls, parent, text) {
      const e = doc.createElement(tag);
      if (cls) e.className = cls;
      if (text) e.textContent = text;
      if (parent) parent.appendChild(e);
      return e;
    }

    // ---- the button that stays: in the menu of the three dots (on a phone that menu stands in the More sheet) ----
    function placeButton() {
      const home = doc.getElementById('menuApp');
      if (btn && home && btn.parentNode !== home) home.appendChild(btn);
    }

    function refresh() {
      const w = way(s);
      if (w && !btn) {
        const style = make('style', '', doc.head); style.textContent = CSS;
        btn = make('button', 'tb-btn menu-i pwa-btn', null, 'Install app'); btn.type = 'button';
        btn.addEventListener('click', function () { act(true); });
      }
      if (!btn) return;
      btn.hidden = !w;
      placeButton();
      if (!w) hide();
    }

    // ---- the card ----
    function build() {
      card = make('section', 'pwa-card'); card.setAttribute('aria-label', 'Install Ember Pocket'); card.hidden = true;
      const img = make('img', '', card); img.src = 'icons/icon-192.png'; img.alt = ''; img.width = 44; img.height = 44;
      const text = make('div', 'pwa-text', card);
      make('span', '', text, 'Ember Pocket as an app: its own icon, and it plays offline.');
      const go = make('button', 'pwa-go', card, 'Install'); go.type = 'button';
      go.addEventListener('click', function () { act(false); });
      const no = make('button', 'pwa-no', card, '\u00d7'); no.type = 'button'; no.setAttribute('aria-label', 'Not now');
      no.addEventListener('click', notNow);
      make('ol', 'pwa-steps', card).hidden = true;
      card.addEventListener('keydown', function (e) { if (e.key === 'Escape') { e.stopPropagation(); notNow(); } });
      doc.body.appendChild(card);
    }
    function show() { if (!card) build(); card.hidden = false; }
    function hide() {
      if (!card || card.hidden) return;
      card.hidden = true; card.classList.remove('pwa-open', 'pwa-top'); card.querySelector('.pwa-steps').hidden = true; card.querySelector('.pwa-go').hidden = false;
    }
    function notNow() {
      const open = card && card.classList.contains('pwa-open') && card.dataset.by === 'button';
      hide();
      if (open) return;                                            // closing the steps that were asked for is not a "no"
      memory = afterNo(memory, Date.now()); save();
    }
    function steps(byButton) {
      show();
      const list = card.querySelector('.pwa-steps');
      while (list.firstChild) list.removeChild(list.firstChild);
      STEPS[s.family].forEach(function (t) { make('li', '', list, t); });
      list.hidden = false; card.querySelector('.pwa-go').hidden = true;
      card.classList.add('pwa-open'); card.classList.toggle('pwa-top', !!byButton); card.dataset.by = byButton ? 'button' : 'card';
    }

    // A click on Install: the browser's own dialog where there is one, else the steps.
    function act(byButton) {
      const w = way(s);
      if (w === 'steps') { steps(byButton); return; }
      if (w !== 'dialog') return;
      const ev = s.dialog;
      s.dialog = null;                                             // it can be used once; the browser sends another when it may be asked again
      hide();
      Promise.resolve(ev.prompt()).then(function () { return ev.userChoice; }).then(function (c) {
        if (c && c.outcome === 'accepted') s.installed = true;
        else if (!byButton) { memory = afterNo(memory, Date.now()); save(); }
        refresh();
      }).catch(refresh);
      refresh();
    }

    // On a phone with a bar: is there room for the card between the lowest button and the bar? Elsewhere it has a place of its own.
    function fits() {
      const root = doc.documentElement, bar = root.classList.contains('ph-bar') && doc.querySelector('.ph-bar-el');
      if (root.classList.contains('ph-chipped')) return false;
      if (!bar) return true;
      let low = 0;
      ['dpad', 'btnA', 'btnB', 'btnSelect', 'btnStart', 'stickR'].forEach(function (id) { const e = doc.getElementById(id); if (e && e.getClientRects().length) low = Math.max(low, e.getBoundingClientRect().bottom); });
      return bar.getBoundingClientRect().top - low >= RULES.ROOM;
    }

    // ---- when: only seconds in which the page is looked at count ----
    function tick() {
      if (doc.visibilityState === 'visible') waited += 1000;
      if (waited < (memory.seen ? RULES.WAIT_AGAIN : RULES.WAIT_FIRST)) return;
      if (!memory.seen) { memory.seen = true; save(); }
      if (asked || !way(s) || !mayAsk(memory, Date.now())) return;
      if (doc.documentElement.classList.contains('ph-sheet-open') || !fits()) return;      // not on top of an open menu, nor where there is no room: next second
      asked = true; win.clearInterval(timer); show();
    }

    if (win.EmberInstall) s.dialog = win.EmberInstall;       // the browser offered its dialog before this file was here (pwa_register.js kept it)
    win.addEventListener('beforeinstallprompt', function (e) { e.preventDefault(); s.dialog = e; s.installed = false; refresh(); });
    win.addEventListener('appinstalled', function () { s.installed = true; s.dialog = null; refresh(); });
    if (s.asApp) {
      // the installed app: ask the browser to keep the saves when the disk gets full (no dialog in the browsers that install pages)
      try { if (nav.storage && nav.storage.persist) nav.storage.persist().catch(function () { /* it stays best effort */ }); } catch (e) { /* as above */ }
      return s;
    }
    load();
    if (nav.getInstalledRelatedApps) {
      nav.getInstalledRelatedApps().then(function (apps) { if (apps && apps.length && !s.dialog) { s.installed = true; refresh(); } }).catch(function () { /* unknown */ });
    }
    try { win.matchMedia('(display-mode: standalone)').addEventListener('change', function (e) { if (e.matches) { s.asApp = true; refresh(); } }); } catch (e) { /* an old browser */ }
    refresh();
    timer = win.setInterval(tick, 1000);
    win.addEventListener('resize', function () { if (card && !card.hidden && !card.classList.contains('pwa-open') && !fits()) hide(); });      // the phone was turned, or its room changed
    return s;
  }

  const api = { RULES: RULES, family: family, runsAsApp: runsAsApp, way: way, readMemory: readMemory, mayAsk: mayAsk, afterNo: afterNo, STEPS: STEPS, create: create };
  if (typeof module !== 'undefined' && module.exports) { module.exports = api; return; }
  try {
    if (window.top !== window.self) return;                        // a frame in another page offers nothing
    if (window.EP && EP.Embed && EP.Embed.parse(location.search)) return;
    create(window);
  } catch (e) { /* the page works the same without the offer */ }
})();
