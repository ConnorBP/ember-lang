/* EP.Phone: the phone shell (app mode, bar or float chrome, sheets). The rules above create() are tested in console/tests/phone_shell_test.cjs. */
(function () {
  'use strict';
  const EP = (window.EP = window.EP || {});

  const T = {
    PORTRAIT_MAX_W: 599,
    LANDSCAPE_MAX_H: 499,
    SHELL_RATIO: 1.5846,          // shell height over width, measured at 288 to 418 px wide
    SHELL_MARGIN: 6,
    SELECT_BOTTOM: 0.9876,        // the lowest pad control (SELECT) ends at this fraction of the shell's height
    BAR_H: 58,
    SELECT_TAP_REACH: 16,         // SELECT's tap zone (.pill::after, rotated with the pill) reaches this far below its drawn edge
    EASE_TO_BAR: 0.25,            // at most this share of the spare height stays between SELECT and the bar instead of going above the shell (none at either end of the band)
    SHOW_CLEAR: 40,               // px of clear band between SELECT's tap zone and the bar needed to show the bar
    MIN_SHELL_W: 300,             // a narrower shell gives up the bar for the floating button
    KEEP_SHELL_W: 280,            // a bar already shown stays down to this width: a toolbar sliding in and out near the edge does not flip the chrome
    FAB_H: 48,
    FAB_MARGIN: 12,
    FAB_GAP: 8,
    FAB_SIDE: 128,                // free width beside the shell that fits the floating button (landscape)
    KEYBOARD_MIN: 120             // a visual viewport this much shorter than the layout viewport (unzoomed) is a soft keyboard
  };
  T.FAB_BAND = T.FAB_H + T.FAB_MARGIN + T.FAB_GAP;

  const NO_INSETS = { t: 0, r: 0, b: 0, l: 0 };

  function appMode(w, h, coarse) {
    return w <= T.PORTRAIT_MAX_W || (!!coarse && w > h && h <= T.LANDSCAPE_MAX_H);
  }

  function fit(areaW, areaH) {
    return Math.max(0, Math.min(areaW - 2 * T.SHELL_MARGIN, (areaH - 2 * T.SHELL_MARGIN) / T.SHELL_RATIO));
  }

  // w x h: the layout viewport; ins: safe-area insets; prev: the chrome shown now (gives the bar its hysteresis).
  // sw: the shell's width. padBottom: height kept free under the shell inside the console area (the floating button's band).
  // The bar is centred above when SELECT's tap zone clears it by the show band. Below that height the shell hugs the top and shrinks only as far as the band needs;
  // while it is still full size the spare height eases it down from the margin to where centring takes over (its top offset is continuous there).
  function layout(w, h, ins, prev) {
    ins = ins || NO_INSETS;
    const availW = w - ins.l - ins.r, availH = h - ins.t - ins.b;
    if (w <= h) {
      const areaH = availH - T.BAR_H, sw = fit(availW, areaH), shellH = sw * T.SHELL_RATIO;
      const need = T.SHOW_CLEAR + T.SELECT_TAP_REACH, minW = prev === 'bar' ? T.KEEP_SHELL_W : T.MIN_SHELL_W;
      const gap = (areaH - shellH) / 2 + (1 - T.SELECT_BOTTOM) * shellH;
      if (sw >= minW && gap >= need) return { chrome: 'bar', sw: sw, gap: gap, top: (areaH - shellH) / 2, barH: T.BAR_H, padBottom: 0, place: 'above' };
      const swTop = Math.min(sw, (areaH - T.SHELL_MARGIN - need) / T.SELECT_BOTTOM / T.SHELL_RATIO);
      if (swTop >= minW) {
        const selectBottom = swTop * T.SHELL_RATIO * T.SELECT_BOTTOM;
        const spare = areaH - T.SHELL_MARGIN - need - selectBottom, band = need - (1 - T.SELECT_BOTTOM) * swTop * T.SHELL_RATIO - T.SHELL_MARGIN;
        const eased = spare <= 0 ? 0 : spare >= band ? band : spare - T.EASE_TO_BAR * spare * (band - spare) / band;
        const top = T.SHELL_MARGIN + eased;
        return { chrome: 'bar', sw: swTop, gap: areaH - top - selectBottom, top: top, barH: T.BAR_H, padBottom: 0, place: 'above-top' };
      }
    }
    const swSide = fit(availW, availH);
    if ((availW - swSide) / 2 >= T.FAB_SIDE) return { chrome: 'float', sw: swSide, gap: 0, barH: 0, padBottom: 0, place: 'side' };
    return { chrome: 'float', sw: fit(availW, availH - T.FAB_BAND), gap: 0, barH: 0, padBottom: T.FAB_BAND, place: 'below' };
  }

  // The room a soft keyboard leaves: the sheets sit inside the visual viewport. vv: { offsetTop, height, scale } or null; innerH: the layout viewport's height.
  function keyboardInset(vv, innerH) {
    if (!vv) return null;
    const scale = vv.scale || 1;
    if (innerH - vv.height * scale < T.KEYBOARD_MIN) return null;
    const top = Math.max(0, Math.round(vv.offsetTop || 0));
    return { top: top, bottom: Math.max(0, Math.round(innerH - top - vv.height)) };
  }

  EP.Phone = { T: T, appMode: appMode, layout: layout, keyboardInset: keyboardInset, create: create };

  const SVGNS = 'http://www.w3.org/2000/svg';
  const ICONS = {
    down: 'M5 9l7 7 7-7',
    find: 'M11 4a7 7 0 1 0 0 14a7 7 0 0 0 0-14zM16 16l5 5',
    more: 'M5 12h.01M12 12h.01M19 12h.01',
    code: 'M8 7l-5 5 5 5M16 7l5 5-5 5M14 4l-4 16',
    play: 'M7 4l13 8-13 8z',
    saves: 'M5 4h11l3 3v13H5zM8 4v5h7V4M8 20v-6h8v6',
    log: 'M5 6h14M5 12h14M5 18h9'
  };
  const PANELS = {
    saves: { id: 'savesPanel', title: 'Saves' }, log: { id: 'logPanel', title: 'Log' },
    docs: { id: 'apiPanel', title: 'Docs' }, music: { id: 'musicPanel', title: 'Music' }, files: { id: 'filesPanel', title: 'Files' }
  };

  function create(opts) {
    opts = opts || {};
    const doc = document, root = doc.documentElement, $ = function (id) { return doc.getElementById(id); };
    const mqCoarse = window.matchMedia('(pointer: coarse)');
    const moves = [];                 // [{ node, host }]: what build() moved, replayed on each later entry
    const homes = [];                 // [{ node, mark }]: where each moved node lives outside app mode
    const LOAD = Date.now().toString(36) + Math.random().toString(36).slice(2);   // history states of an earlier load of the page are stale
    let active = false, built = false, chrome = '', lastLayout = null, lastW = -1, pending = false;
    let lastStatus = { errors: 0, label: '' };
    let shownFile = '';
    let stack = [], canHistory = true, afterClose = null, innerOpen = false, popsPending = 0, popTimer = 0;
    let ui = {}, viewportFrame = 0, keyboardKey = '';

    function make(tag, cls, parent, text) {
      const e = doc.createElement(tag);
      if (cls) e.className = cls;
      if (text != null) e.textContent = text;
      if (parent) parent.appendChild(e);
      return e;
    }
    function icon(name, parent) {
      const s = doc.createElementNS(SVGNS, 'svg'), p = doc.createElementNS(SVGNS, 'path');
      s.setAttribute('class', 'ph-ico'); s.setAttribute('viewBox', '0 0 24 24'); s.setAttribute('aria-hidden', 'true');
      p.setAttribute('d', ICONS[name]); s.appendChild(p);
      if (parent) parent.appendChild(s);
      return s;
    }
    function button(cls, parent, label, iconName, text) {
      const b = make('button', cls, parent);
      b.type = 'button';
      if (label) b.setAttribute('aria-label', label);
      if (iconName) icon(iconName, b);
      if (text) make('span', '', b, text);
      return b;
    }

    function adopt(node, host) {
      if (!node) return;
      if (!moves.some(function (m) { return m.node === node; })) moves.push({ node: node, host: host });
      const rec = homes.find(function (h) { return h.node === node; });
      if (!rec) {
        const mark = doc.createComment('ph');
        node.parentNode.insertBefore(mark, node);
        homes.push({ node: node, mark: mark });
      }
      host.appendChild(node);
    }
    function restore() {
      while (homes.length) {
        const h = homes.pop();
        h.mark.parentNode.insertBefore(h.node, h.mark);
        h.mark.parentNode.removeChild(h.mark);
      }
    }

    // ---- safe area and layout ----
    function insets() {
      if (!ui.probe) return NO_INSETS;
      const cs = getComputedStyle(ui.probe);
      return { t: parseFloat(cs.paddingTop) || 0, r: parseFloat(cs.paddingRight) || 0, b: parseFloat(cs.paddingBottom) || 0, l: parseFloat(cs.paddingLeft) || 0 };
    }
    function px(name, v) { root.style.setProperty(name, (Math.round(v * 100) / 100) + 'px'); }
    function applySize(L, ins) {
      px('--ph-sw', L.sw); px('--ph-margin', T.SHELL_MARGIN); px('--ph-top', L.top == null ? T.SHELL_MARGIN : L.top); px('--ph-pad-bottom', L.padBottom + (L.chrome === 'float' ? ins.b : 0));
      px('--ph-t', ins.t); px('--ph-r', ins.r); px('--ph-b', ins.b); px('--ph-l', ins.l);
      root.setAttribute('data-ph-place', L.place);
    }
    function applyLayout() {
      const w = window.innerWidth, h = window.innerHeight, ins = insets();
      const L = layout(w, h, ins, chrome);
      if (L.chrome !== chrome && isMenu(topSheet())) {   // the menu's controls live in the chrome: they stay put until the menu closes
        pending = true;
        applySize(L, ins);                               // the console under the scrim takes the new size; a bar that no longer fits is hidden
        root.toggleAttribute('data-ph-bar-gone', chrome === 'bar');
        return;
      }
      lastLayout = L; lastW = w; pending = false;
      px('--ph-bar', L.barH);
      applySize(L, ins);
      root.removeAttribute('data-ph-bar-gone');
      if (L.chrome !== chrome) {
        chrome = L.chrome;
        root.classList.toggle('ph-bar', chrome === 'bar'); root.classList.toggle('ph-float', chrome === 'float');
        placeControls();
        render();
      }
    }
    function typing() {
      const a = doc.activeElement;
      return !!a && (a.tagName === 'TEXTAREA' || (a.tagName === 'INPUT' && /^(text|search|number|url|email)$/.test(a.type)));
    }
    function evaluate() {
      const w = window.innerWidth, h = window.innerHeight;
      const want = appMode(w, h, mqCoarse.matches);
      if (want && !active) enter(); else if (!want && active) leave();
      if (!active) return;
      if (w === lastW && (stack.indexOf('code') >= 0 || typing())) { pending = true; return; }   // the keyboard resizes the viewport: keep the layout until it is gone
      applyLayout();
    }

    // ---- building ----
    function build() {
      const page = doc.querySelector('.page'), work = $('workCol');
      ui.page = page; ui.work = work; ui.consoleCol = $('consoleCol');
      ui.probe = make('div', 'ph-probe', doc.body);
      ui.scrim = make('div', 'ph-scrim', doc.body);
      ui.scrim.addEventListener('click', function () { closeTop(); });

      ui.bar = make('nav', 'ph-bar-el', page); ui.bar.setAttribute('aria-label', 'Console');
      ui.tabs = {};
      [{ key: 'play', label: 'Play', icon: 'play', onTap: function () { focusTop(); } },
        { key: 'code', label: 'Code', icon: 'code', onTap: function () { open('code'); } },
        { key: 'saves', label: 'Saves', icon: 'saves', onTap: function () { open('saves'); } },
        { key: 'log', label: 'Log', icon: 'log', onTap: function () { open('log'); } },
        { key: 'more', label: 'More', icon: 'more', onTap: function () { open('menu'); } }].forEach(function (tab) {
        const b = button('ph-tab', ui.bar, null, tab.icon, tab.label);
        b.addEventListener('click', tab.onTap); ui.tabs[tab.key] = b;
      });
      ui.tabBadge = make('span', 'ph-badge', ui.tabs.code);
      ui.fab = button('ph-fab', page, null, 'code', 'Code');
      ui.fabBadge = make('span', 'ph-badge', ui.fab);
      ui.fab.addEventListener('click', function () { open('code'); });

      buildHead(work);
      buildStatusLine();
      buildPanelSheet();
      buildMenus();
      doc.addEventListener('keydown', function (e) { if (e.key === 'Escape') innerOpen = innerLayerOpen(); }, true);
      doc.addEventListener('keydown', onEscapeKey);
      window.addEventListener('popstate', onPop);
      new MutationObserver(function () {                      // a panel inside the editor sheet closed and its opener is out of reach (inert menu)
        setTimeout(function () { if (active && topSheet() === 'code' && (!doc.activeElement || doc.activeElement === doc.body)) focusTop(); }, 60);   // the browser drops focus from a hidden node after the mutation
      }).observe(doc.body, { subtree: true, attributes: true, attributeFilter: ['hidden'] });
      const led = $('led');
      if (led && window.MutationObserver) new MutationObserver(syncLed).observe(led, { attributes: true, attributeFilter: ['class'] });
      syncLed();
      built = true;
    }
    function buildHead(work) {
      ui.head = make('div', 'ph-head');
      work.insertBefore(ui.head, work.firstChild);
      const back = button('ph-ibtn', ui.head, 'Close the editor', 'down');
      back.addEventListener('click', function () { closeTop(); });
      ui.slot = make('div', 'ph-slot', ui.head);
      ui.slot.setAttribute('data-slot', 'tabs');
      ui.title = make('span', 'ph-title', ui.slot, shownFile);
      ui.edLed = make('span', 'led st-off', ui.slot);
      ui.edLed.setAttribute('aria-hidden', 'true');
      ui.headErr = make('button', 'ph-herr', ui.head, 'Go to error');
      ui.headErr.type = 'button';
      ui.headErr.addEventListener('pointerdown', function (e) { e.preventDefault(); });
      ui.headErr.addEventListener('click', function () { if (opts.jumpToFirstError) opts.jumpToFirstError(); });
      const find = button('ph-ibtn', ui.head, 'Find and replace', 'find');
      find.addEventListener('click', function () { $('btnFind').click(); });
      const more = button('ph-ibtn', ui.head, 'Editor menu', 'more');
      more.addEventListener('click', function () { open('edmenu'); });
    }
    function buildStatusLine() {
      ui.statusbar = $('statusbar');
      ui.errJump = make('button', 'ph-errjump', ui.statusbar, 'Go to error');
      ui.errJump.type = 'button';
      ui.errJump.setAttribute('aria-label', 'Go to error');
      ['pointerdown', 'mousedown'].forEach(function (t) {                 // a tap here keeps the keyboard and the key strip (a blur would move the status line before the click lands)
        ui.statusbar.addEventListener(t, function (e) { if (active) e.preventDefault(); });
      });
      ui.statusbar.addEventListener('click', function (e) {
        const link = e.target.closest && e.target.closest('button');
        if (!active || lastStatus.errors <= 0 || (link && link !== ui.errJump) || !opts.jumpToFirstError) return;
        opts.jumpToFirstError();
      });
    }
    function buildPanelSheet() {
      ui.panel = make('section', 'ph-sheet ph-full', doc.body);
      ui.panel.setAttribute('role', 'dialog'); ui.panel.setAttribute('aria-modal', 'true');
      const head = make('div', 'ph-head', ui.panel);
      ui.panelBack = button('ph-ibtn', head, 'Close', 'down');
      ui.panelBack.addEventListener('click', function () { closeTop(); });
      ui.panelTitle = make('span', 'ph-ptitle', head);
      ui.panelBody = make('div', 'ph-pbody', ui.panel);
      ui.filesPanel = make('details', 'panel', ui.panelBody);          // the file list of the cart (the page docks its list in ui.filesHost)
      ui.filesPanel.id = PANELS.files.id;
      make('summary', '', ui.filesPanel, 'Files');
      ui.filesHost = make('div', 'ph-files', ui.filesPanel);
    }
    function group(parent, title, cls) {
      const section = make('div', 'ph-sec', parent);
      make('h4', '', section, title);
      return make('div', 'ph-grp' + (cls ? ' ' + cls : ''), section);
    }
    function opener(parent, label, name, cls) {
      const b = make('button', 'tb-btn ph-opens' + (cls ? ' ' + cls : ''), parent, label);
      b.type = 'button';
      b.addEventListener('click', function () { openFromMenu(name); });
      return b;
    }
    function sheetFrame(cls, label) {
      const s = make('section', 'ph-sheet ph-bottom ' + cls, doc.body);
      s.setAttribute('role', 'dialog'); s.setAttribute('aria-modal', 'true'); s.setAttribute('aria-label', label);
      make('div', 'ph-grab', s);
      return s;
    }
    function buildMenus() {
      ui.menu = sheetFrame('ph-menu', 'Menu');
      const menuHead = make('div', 'ph-mhead', ui.menu);
      ui.menuLed = make('span', 'led st-off', menuHead); ui.menuLed.setAttribute('aria-hidden', 'true');
      ui.menuTitle = make('span', 'ph-mtitle', menuHead);
      ui.menuState = make('span', 'ph-mstate', menuHead);
      const done = button('ph-ibtn', menuHead, 'Close the menu', 'down');
      done.addEventListener('click', function () { closeTop(); });
      ui.menuBody = make('div', 'ph-mbody', ui.menu);

      ui.edmenu = sheetFrame('ph-edmenu', 'Editor menu');
      const edHead = make('div', 'ph-mhead', ui.edmenu);
      make('span', 'ph-mtitle', edHead, 'Editor');
      const edone = button('ph-ibtn', edHead, 'Close the menu', 'down');
      edone.addEventListener('click', function () { closeTop(); });
      ui.edBody = make('div', 'ph-mbody', ui.edmenu);
      const list = make('div', 'ph-list', ui.edBody);
      ['btnFind', 'btnGoto', 'btnSprite', 'btnUndo', 'btnRedo'].forEach(function (id) { adopt($(id), list); });
      let replaying = false;
      list.addEventListener('click', function (e) {          // the action runs once the menu is gone: a field inside the covered editor cannot take focus
        const b = e.target.closest && e.target.closest('button.tb-btn');
        if (replaying || !b || topSheet() !== 'edmenu' || b.classList.contains('ph-opens')) return;
        e.stopPropagation(); e.preventDefault();
        closeTop(function () { replaying = true; b.click(); replaying = false; });
      }, true);
      opener(list, 'Files', 'files', 'ph-files-opener');
      opener(list, 'Docs', 'docs', 'ph-bar-only'); opener(list, 'Music', 'music', 'ph-bar-only');
      const run = $('btnRun');
      ui.pause = make('button', 'tb-btn ph-bar-only ph-pause', list, run.textContent);
      ui.pause.type = 'button';
      ui.pause.addEventListener('click', function () { run.click(); });
      new MutationObserver(function () { ui.pause.textContent = run.textContent; }).observe(run, { childList: true, characterData: true, subtree: true });

      ui.ctl = make('div', 'ph-ctl', ui.edBody);
      let grp = group(ui.ctl, 'Cart', 'ph-cart');
      adopt($('cartPick'), grp);
      grp = group(ui.ctl, 'Play', 'three');
      adopt($('btnRun'), grp); adopt($('btnReset'), grp); adopt($('chkKeep').parentNode, grp);
      grp = group(ui.ctl, 'Screen and sound');
      const screenRow = doc.querySelector('.tb-screen'), revertRow = doc.querySelector('.tb-revert');
      adopt(screenRow, grp); adopt(doc.querySelector('.tb-sound'), grp);
      grp = group(ui.ctl, 'Panels', 'four');
      opener(grp, 'Saves', 'saves', 'ph-float-only'); opener(grp, 'Log', 'log', 'ph-float-only');
      opener(grp, 'Docs', 'docs'); opener(grp, 'Music', 'music');
      grp = group(ui.ctl, 'Cart actions', 'two');
      adopt($('btnCopy'), grp); adopt(revertRow, grp);
      [{ row: screenRow, popId: 'screenPop' }, { row: revertRow, popId: 'confirmPop' }].forEach(function (p) {
        p.row.addEventListener('click', function () { if (!$(p.popId).hidden) $(p.popId).scrollIntoView({ block: 'nearest' }); });
      });

      Object.keys(PANELS).forEach(function (n) { if (n !== 'files') adopt($(PANELS[n].id), ui.panelBody); });
    }
    function placeControls() {
      (chrome === 'bar' ? ui.menuBody : ui.edBody).appendChild(ui.ctl);
    }

    // ---- sheets, history ----
    function topSheet() { return stack.length ? stack[stack.length - 1] : ''; }
    function isPanel(n) { return Object.prototype.hasOwnProperty.call(PANELS, n); }
    function isMenu(n) { return n === 'menu' || n === 'edmenu'; }
    function sheetOf(n) { return n === 'code' ? ui.work : n === 'menu' ? ui.menu : n === 'edmenu' ? ui.edmenu : ui.panel; }
    function remember(replace) {
      if (!canHistory) return;
      const state = { epPhone: stack.slice(), epLoad: LOAD };
      try { if (replace) history.replaceState(state, ''); else history.pushState(state, ''); } catch (e) { canHistory = false; }
    }
    function open(name, replace) {
      if (!active || !name) return false;
      const at = stack.indexOf(name);
      if (at >= 0 && at === stack.length - 1) return true;
      if (at >= 0) { closeDown(stack.length - 1 - at, null); return true; }
      if (replace && stack.length) { stack[stack.length - 1] = name; remember(true); } else { stack.push(name); remember(false); }
      render(); focusTop();
      return true;
    }
    function openFromMenu(name) { return open(name, isMenu(topSheet()) || (isPanel(name) && isPanel(topSheet()))); }
    function closeDown(n, then) {
      n = Math.min(n, stack.length - popsPending);
      if (n <= 0) {
        if (popsPending > 0) { if (then) afterClose = then; return; }
        if (then) then();
        return;
      }
      afterClose = then || null;
      if (canHistory) {
        try {
          popsPending = n;
          clearTimeout(popTimer); popTimer = setTimeout(function () { popsPending = 0; }, 1500);
          history.go(-n);
          return;
        } catch (e) { popsPending = 0; canHistory = false; }
      }
      stack.length -= n; render(); settle();
    }
    function closeTop(then) { closeDown(1, then); }
    function closeAll(then) { closeDown(stack.length, then); }
    function settle() {
      const f = afterClose; afterClose = null;
      if (f) f(); else focusTop();
      if (pending && !isMenu(topSheet())) evaluate();
    }
    function onPop(e) {
      popsPending = 0; clearTimeout(popTimer);
      if (!active) { stack = []; afterClose = null; return; }
      const own = e.state && e.state.epLoad === LOAD && Array.isArray(e.state.epPhone);
      stack = own ? e.state.epPhone.slice() : [];
      render(); settle();
    }
    function showCode(then) {
      if (!active) return false;
      const at = stack.indexOf('code');
      if (at >= 0) { closeDown(stack.length - 1 - at, then); return true; }
      open('code', isMenu(topSheet()) || isPanel(topSheet()));
      if (then) then();
      return true;
    }
    function render() {
      const t = topSheet();
      let panelName = '';
      stack.forEach(function (n) { if (isPanel(n)) panelName = n; });
      root.classList.toggle('ph-sheet-open', stack.length > 0);
      ui.work.classList.toggle('ph-open', stack.indexOf('code') >= 0);
      ui.menu.classList.toggle('ph-open', stack.indexOf('menu') >= 0);
      ui.edmenu.classList.toggle('ph-open', stack.indexOf('edmenu') >= 0);
      ui.panel.classList.toggle('ph-open', !!panelName);
      ui.scrim.classList.toggle('ph-open', isMenu(t));
      Object.keys(PANELS).forEach(function (n) {
        const d = $(PANELS[n].id), on = n === panelName;
        d.classList.toggle('on', on);
        if (d.open !== on) d.open = on;
      });
      if (panelName) ui.panelTitle.textContent = PANELS[panelName].title;
      const topEl = t ? sheetOf(t) : null;
      [ui.work, ui.panel, ui.menu, ui.edmenu].forEach(function (n) { n.inert = n !== topEl; });
      [ui.consoleCol, ui.bar, ui.fab].forEach(function (n) { n.inert = stack.length > 0; });
      const cur = t === 'code' ? 'code' : t === 'saves' || t === 'log' ? t : t === 'menu' ? 'more' : stack.length ? '' : 'play';
      Object.keys(ui.tabs).forEach(function (k) { ui.tabs[k].setAttribute('aria-current', k === cur ? 'true' : 'false'); });
    }
    function focusTop() {
      const t = topSheet();
      let f = null;
      if (!t) f = $('shell');
      else if (t === 'code') f = doc.querySelector('.ide-spr:not([hidden]) button') || ui.head.querySelector('button');
      else f = sheetOf(t).querySelector('button');
      if (f) { try { f.focus({ preventScroll: true }); } catch (e) { /* ignore */ } }
    }
    function innerLayerOpen() {
      const spr = doc.querySelector('.ide-spr');
      return !$('screenPop').hidden || !$('confirmPop').hidden || !$('savesAsk').hidden || !$('keymap').hidden || !!(spr && !spr.hidden);
    }
    function onEscapeKey(e) {
      if (e.key !== 'Escape' || !active || !stack.length || e.defaultPrevented || innerOpen) return;
      closeTop();
    }

    // ---- the soft keyboard: sheets follow the visual viewport ----
    function fitKeyboard() {
      viewportFrame = 0;
      if (!active) return;
      const k = keyboardInset(window.visualViewport, window.innerHeight);
      if (k) { px('--ph-kb-t', k.top); px('--ph-kb-b', k.bottom); } else { root.style.removeProperty('--ph-kb-t'); root.style.removeProperty('--ph-kb-b'); }
      root.toggleAttribute('data-ph-kb', !!k);
      const key = (k ? k.top + ',' + k.bottom : '') + '/' + window.innerHeight;
      if (key !== keyboardKey && opts.revealCaret && topSheet() === 'code' && typing()) opts.revealCaret();
      keyboardKey = key;
    }
    function scheduleKeyboardFit() { if (!viewportFrame) viewportFrame = requestAnimationFrame(fitKeyboard); }

    // ---- state shown on the chrome ----
    function syncLed() { const c = $('led').className; ui.menuLed.className = c; ui.edLed.className = c; }
    function status(errors, label) {
      lastStatus = { errors: errors, label: label };
      if (!built) return;
      const n = errors > 99 ? '99+' : errors > 0 ? String(errors) : '';
      ui.tabBadge.textContent = n; ui.fabBadge.textContent = n;
      const sel = $('cartPick'), o = sel.options[sel.selectedIndex], name = o ? o.textContent : '';
      ui.menuTitle.textContent = name;
      ui.statusbar.classList.toggle('ph-has-errors', errors > 0);
      ui.headErr.classList.toggle('ph-on', errors > 0);
      ui.menuState.textContent = label || '';
      const word = errors === 1 ? '1 error' : errors + ' errors';
      ui.tabs.code.setAttribute('aria-label', errors > 0 ? 'Code, ' + word : 'Code');
      ui.fab.setAttribute('aria-label', errors > 0 ? 'Code, ' + word : 'Code');
    }

    function fileName(path) {
      shownFile = path;
      if (built) ui.title.textContent = path;
    }

    function enter() {
      active = true;
      if (!built) build(); else moves.forEach(function (m) { adopt(m.node, m.host); });
      status(lastStatus.errors, lastStatus.label);
      root.classList.add('ph');
      if (opts.onMode) opts.onMode(true, ui.filesHost);
      fitKeyboard();
      chrome = ''; placeControls();
      render();
      if (doc.querySelector('.ide-spr:not([hidden])')) open('code');
    }
    function leave() {
      closeAll();
      stack = [];
      active = false; chrome = ''; lastLayout = null;
      root.classList.remove('ph', 'ph-bar', 'ph-float', 'ph-sheet-open');
      root.removeAttribute('data-ph-place'); root.removeAttribute('data-ph-bar-gone'); root.removeAttribute('data-ph-kb');
      keyboardKey = '';
      ['--ph-kb-t', '--ph-kb-b', '--ph-sw', '--ph-margin', '--ph-top', '--ph-bar', '--ph-pad-bottom', '--ph-t', '--ph-r', '--ph-b', '--ph-l'].forEach(function (n) { root.style.removeProperty(n); });
      [ui.work, ui.panel, ui.menu, ui.edmenu].forEach(function (n) { n.inert = false; n.classList.remove('ph-open'); });
      [ui.consoleCol, ui.bar, ui.fab].forEach(function (n) { n.inert = false; });
      Object.keys(PANELS).forEach(function (n) { const d = $(PANELS[n].id); d.classList.remove('on'); d.open = false; });
      restore();
      if (opts.onMode) opts.onMode(false, ui.filesHost);
    }

    const bornState = history.state;
    if (bornState && bornState.epPhone && bornState.epPhone.length) {
      try { history.replaceState(Object.assign({}, bornState, { epPhone: [], epLoad: LOAD }), ''); } catch (e) { /* ignore */ }
    }
    window.addEventListener('resize', evaluate);
    window.addEventListener('orientationchange', evaluate);
    if (window.visualViewport) { window.visualViewport.addEventListener('resize', scheduleKeyboardFit); window.visualViewport.addEventListener('scroll', scheduleKeyboardFit); }
    const mqNarrow = window.matchMedia('(max-width: ' + T.PORTRAIT_MAX_W + 'px)');
    [mqNarrow, mqCoarse].forEach(function (m) { if (m.addEventListener) m.addEventListener('change', evaluate); });
    evaluate();

    return {
      active: function () { return active; },
      chrome: function () { return chrome; },
      layout: function () { return lastLayout; },
      stack: function () { return stack.slice(); },
      open: open, openFromMenu: openFromMenu, close: closeTop, closeAll: closeAll, showCode: showCode, status: status, fileName: fileName, evaluate: evaluate,
      headerSlot: function () { return ui.slot || null; }
    };
  }
})();
