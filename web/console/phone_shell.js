/* EP.Phone: the phone shell (app mode, bar or float chrome, sheets). The rules above create() are tested in console/tests/phone_shell_test.cjs. */
(function () {
  'use strict';
  const EP = (window.EP = window.EP || {});

  const T = {
    PORTRAIT_MAX_W: 599,
    LANDSCAPE_MAX_H: 499,
    SHELL_RATIO: 1.5846,          // generated from console/shell/shell_spec.json (tools/shell/gen_shell_spec.cjs): shell height over width, measured at 288 to 418 px wide
    SHELL_MARGIN: 6,
    SELECT_BOTTOM: 0.9876,        // the lowest pad control (SELECT) ends at this fraction of the shell's height
    BAR_H: 58,
    SELECT_TAP_REACH: 16,         // SELECT's tap zone (.pill::after, rotated with the pill) reaches this far below its drawn edge
    EASE_TO_BAR: 0.25,            // at most this share of the spare height stays between SELECT and the bar instead of going above the shell (none at either end of the band)
    SHOW_CLEAR: 40,               // px of clear band between SELECT's tap zone and the bar needed to show the bar
    MIN_SHELL_W: 300,             // a narrower shell gives up the bar for the floating button
    KEEP_SHELL_W: 280,            // a bar already shown stays down to this width: a toolbar sliding in and out near the edge does not flip the chrome
    CHIP_H: 44,                   // the 'Shared: X . Save' chip of a shared preview
    CHIP_BAND: 52,                // in bar chrome the chip sits in a band of this height above the bar, and the shell centres above it
    FAB_H: 48,
    FAB_MARGIN: 12,
    FAB_GAP: 8,
    FAB_SIDE: 128,                // free width beside the shell that fits the floating button (landscape)
    TIGHT_VISIBLE: 300,           // a visual viewport shorter than this (a keyboard up) leaves the editor too little room for the file tabs and the status line
    KEYBOARD_MIN: 120,            // a visual viewport this much shorter than the layout viewport (unzoomed) is a soft keyboard
    VIEWPORT_NOISE: 3             // a visual viewport this much shorter or less is rounding or a few px of slack (WebKit 300523), not a lost strip of the screen
  };
  T.FRAME_SIDE = 14;              // at least this much shell and bezel on each side of the picture
  T.TALL_EDGES = 44;              // px over and under the picture and at the two ends of the shell
  T.TALL_MAX = 2.05;              // no longer than this, as a share of the width
  T.FAB_BAND = T.FAB_H + T.FAB_MARGIN + T.FAB_GAP;

  const NO_INSETS = { t: 0, r: 0, b: 0, l: 0 };

  function appMode(w, h, coarse) {
    return w <= T.PORTRAIT_MAX_W || (!!coarse && w > h && h <= T.LANDSCAPE_MAX_H);
  }

  function fit(areaW, areaH) {
    return Math.max(0, Math.min(areaW - 2 * T.SHELL_MARGIN, (areaH - 2 * T.SHELL_MARGIN) / T.SHELL_RATIO));
  }

  // Centred in availH, the shell's lowest tap zone (SELECT's) must not reach into the home indicator under it: a width for which it ends inside the area.
  function fitClearOfIndicator(areaH) {
    return Math.max(0, (areaH / 2 - T.SELECT_TAP_REACH) / (T.SELECT_BOTTOM - 0.5) / T.SHELL_RATIO);
  }

  // w x h: the layout viewport; ins: safe-area insets; prev: the chrome shown now (gives the bar its hysteresis).
  // sw: the shell's width. padBottom: height kept free under the shell inside the console area (the floating button's band).
  // The bar is centred above when SELECT's tap zone clears it by the show band. Below that height the shell hugs the top and shrinks only as far as the band needs;
  // while it is still full size the spare height eases it down from the margin to where centring takes over (its top offset is continuous there).
  function layout(w, h, ins, prev, reserve) {
    ins = ins || NO_INSETS;
    reserve = reserve || 0;
    const availW = w - ins.l - ins.r, availH = h - ins.t - ins.b;
    if (w <= h) {
      const areaH = availH - T.BAR_H - reserve, sw = fit(availW, areaH), shellH = sw * T.SHELL_RATIO;
      const need = T.SHOW_CLEAR + T.SELECT_TAP_REACH, minW = prev === 'bar' ? T.KEEP_SHELL_W : T.MIN_SHELL_W;
      const gap = (areaH - shellH) / 2 + (1 - T.SELECT_BOTTOM) * shellH;
      if (sw >= minW && gap >= need) return { chrome: 'bar', sw: sw, gap: gap, top: (areaH - shellH) / 2, barH: T.BAR_H, padBottom: reserve, place: 'above' };
      const swTop = Math.min(sw, (areaH - T.SHELL_MARGIN - need) / T.SELECT_BOTTOM / T.SHELL_RATIO);
      if (swTop >= minW) {
        const selectBottom = swTop * T.SHELL_RATIO * T.SELECT_BOTTOM;
        const spare = areaH - T.SHELL_MARGIN - need - selectBottom, band = need - (1 - T.SELECT_BOTTOM) * swTop * T.SHELL_RATIO - T.SHELL_MARGIN;
        const eased = spare <= 0 ? 0 : spare >= band ? band : spare - T.EASE_TO_BAR * spare * (band - spare) / band;
        const top = T.SHELL_MARGIN + eased;
        return { chrome: 'bar', sw: swTop, gap: areaH - top - selectBottom, top: top, barH: T.BAR_H, padBottom: reserve, place: 'above-top' };
      }
    }
    const swSide = Math.min(fit(availW, availH), ins.b > 0 ? fitClearOfIndicator(availH) : Infinity);
    if ((availW - swSide) / 2 >= T.FAB_SIDE) return { chrome: 'float', sw: swSide, gap: 0, barH: 0, padBottom: 0, place: 'side' };
    return { chrome: 'float', sw: fit(availW, availH - T.FAB_BAND), gap: 0, barH: 0, padBottom: T.FAB_BAND, place: 'below' };
  }

  // The classic handheld on a phone held upright takes the height there is: the picture gets the largest whole number of device pixels a cell that leaves a frame of
  // FRAME_SIDE beside it, and the pad has the rest. sw: the shell's width, areaH: the height over the bar. null: the shell in its own proportions is the better one.
  // All measures are those of console.css (html[data-ph-tall]): over and under the picture, the name, the pad (48 u) and the edges.
  function tallShell(sw, areaH, dpr) {
    const u = sw / 100, maxH = Math.min(areaH - 2 * T.SHELL_MARGIN, sw * T.TALL_MAX), rest = T.TALL_EDGES + 5.6 * u + 16.2 * u + 49 * u;
    for (let cells = Math.floor((sw - 2 * T.FRAME_SIDE) * dpr / 160 + 1e-9); cells > 0; cells--) {
      const pic = 160 * cells / dpr;
      if (pic <= 0.792 * sw * 1.02) return null;
      if (rest + pic * 0.9 <= maxH) return { pic: pic, h: maxH };
    }
    return null;
  }

  // The room a soft keyboard leaves: the sheets sit inside the visual viewport. vv: { offsetTop, height, scale } or null; innerH: the layout viewport's height.
  function keyboardInset(vv, innerH) {
    if (!vv) return null;
    const scale = vv.scale || 1;
    if (innerH - vv.height * scale < T.KEYBOARD_MIN) return null;
    const top = Math.max(0, Math.round(vv.offsetTop || 0));
    return { top: top, bottom: Math.max(0, Math.round(innerH - top - vv.height)) };
  }

  // The height the page can use. iOS 26 reports an innerHeight that includes the strip under the open floating toolbar while the visual viewport stops above it,
  // and 100dvh can stay taller than the screen after a toolbar collapses; the visual viewport's bottom edge is the safer figure. Under a keyboard or a pinch zoom
  // the visual viewport says nothing about the page, so innerH stands.
  function usableHeight(innerH, vv) {
    if (!vv) return innerH;
    const scale = vv.scale || 1;
    if (Math.abs(scale - 1) > 0.01 || innerH - vv.height >= T.KEYBOARD_MIN) return innerH;
    const bottom = Math.floor(vv.height + Math.max(0, vv.offsetTop || 0));
    return bottom > 0 && innerH - bottom > T.VIEWPORT_NOISE ? bottom : innerH;
  }

  // A landscape iPhone has its notch or island at a side and nothing at the top, but iOS 26.1 reported a 20 pt top inset there: it must not push the console down.
  function landscapeInsets(ins, w, h) {
    return w > h && ins.t ? { t: 0, r: ins.r, b: ins.b, l: ins.l } : ins;
  }

  EP.Phone = { T: T, appMode: appMode, layout: layout, tallShell: tallShell, keyboardInset: keyboardInset, usableHeight: usableHeight, landscapeInsets: landscapeInsets, create: create };

  const PANELS = {
    sprites: { id: 'spritesPanel', title: 'Sprites' },
    saves: { id: 'savesPanel', title: 'Saves' }, log: { id: 'logPanel', title: 'Log' },
    docs: { id: 'apiPanel', title: 'Docs' }, music: { id: 'musicPanel', title: 'Music' },
    map: { id: 'tilemapPanel', title: 'Map' }, palette: { id: 'palettePanel', title: 'Palette' }, files: { id: 'filesPanel', title: 'Files' }
  };

  function create(opts) {
    opts = opts || {};
    const doc = document, root = doc.documentElement, $ = function (id) { return doc.getElementById(id); };
    const mqCoarse = window.matchMedia('(pointer: coarse)');
    const moves = [];                 // [{ node, host }]: what build() moved, replayed on each later entry
    const homes = [];                 // [{ node, mark }]: where each moved node lives outside app mode
    const LOAD = Date.now().toString(36) + Math.random().toString(36).slice(2);   // history states of an earlier load of the page are stale
    let active = false, built = false, chrome = '', lastLayout = null, lastW = -1, pending = false;
    let lastStatus = { errors: 0, label: '' }, lastOtherFiles = { errors: 0, trap: false }, chipTitle = '', chipMore = null;
    let shownFile = '', shownGame = '';
    let stack = [], canHistory = true, afterClose = null, innerOpen = false, popsPending = 0, popTimer = 0;
    let ui = {}, viewportFrame = 0, keyboardKey = '', layoutKey = '';

    function make(tag, cls, parent, text) {
      const e = doc.createElement(tag);
      if (cls) e.className = cls;
      if (text != null) e.textContent = text;
      if (parent) parent.appendChild(e);
      return e;
    }
    function icon(name, parent) {
      const s = EP.Ui.icon(name);
      s.classList.add('ph-ico');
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
    function pageHeight() { return usableHeight(window.innerHeight, window.visualViewport); }
    function insets(w, h) {
      if (!ui.probe) return NO_INSETS;
      const cs = getComputedStyle(ui.probe);
      return landscapeInsets({ t: parseFloat(cs.paddingTop) || 0, r: parseFloat(cs.paddingRight) || 0, b: parseFloat(cs.paddingBottom) || 0, l: parseFloat(cs.paddingLeft) || 0 }, w, h);
    }
    function px(name, v) { root.style.setProperty(name, (Math.round(v * 100) / 100) + 'px'); }
    function applyInsets(ins) { px('--ph-t', ins.t); px('--ph-r', ins.r); px('--ph-b', ins.b); px('--ph-l', ins.l); }
    function applySize(L, ins, h) {
      px('--ph-h', h); px('--ph-vh', window.innerHeight);
      px('--ph-sw', L.sw); px('--ph-margin', T.SHELL_MARGIN); px('--ph-top', L.top == null ? T.SHELL_MARGIN : L.top); px('--ph-pad-bottom', L.padBottom + (L.chrome === 'float' ? ins.b : 0));
      applyInsets(ins);
      root.setAttribute('data-ph-place', L.place);
      const tall = L.place === 'above' && opts.tall && opts.tall() ? tallShell(L.sw, h - ins.t - ins.b - L.barH - L.padBottom, window.devicePixelRatio || 1) : null;
      root.toggleAttribute('data-ph-tall', !!tall);
      if (tall) { px('--ph-pic', tall.pic); px('--ph-tall', tall.h); }
    }
    function applyLayout(w, h, ins, key) {
      const L = layout(w, h, ins, chrome, chipTitle ? T.CHIP_BAND : 0);
      if (L.chrome !== chrome && isMenu(topSheet())) {   // the menu's controls live in the chrome: they stay put until the menu closes
        pending = true; lastW = -1;                         // the width the keyboard hold compares against is no longer the layout's
        applySize(L, ins, h);                               // the console under the scrim takes the new size; a bar that no longer fits is hidden
        root.toggleAttribute('data-ph-bar-gone', chrome === 'bar');
        if (opts.onLayout) opts.onLayout({ w: w, h: h, ins: ins });
        return;
      }
      lastLayout = L; lastW = w; pending = false; layoutKey = key;
      px('--ph-bar', L.barH);
      applySize(L, ins, h);
      fitChip();
      root.removeAttribute('data-ph-bar-gone');
      if (opts.onLayout) opts.onLayout({ w: w, h: h, ins: ins });
      if (L.chrome !== chrome) {
        chrome = L.chrome;
        root.classList.toggle('ph-bar', chrome === 'bar'); root.classList.toggle('ph-float', chrome === 'float');
        placeControls();
        render();
      }
    }
    function resize() { if (active) { layoutKey = ''; lastW = -1; evaluate(); } }   // another handheld (classic, Plus) is shown
    function typing() {
      const a = doc.activeElement;
      return !!a && (a.tagName === 'TEXTAREA' || (a.tagName === 'INPUT' && /^(text|search|number|url|email)$/.test(a.type)));
    }
    function evaluate() {
      const w = window.innerWidth, h = pageHeight();
      const want = appMode(w, h, mqCoarse.matches);
      if (want && !active) enter(); else if (!want && active) leave();
      if (!active) return;
      px('--ph-h', h);                                  // the page follows the viewport even while the layout waits for the keyboard
      const ins = insets(w, h);
      if (w === lastW && (stack.indexOf('code') >= 0 || typing())) { pending = true; applyInsets(ins); return; }   // the keyboard resizes the viewport: keep the layout until it is gone (a turn or a toolbar can still move the insets)
      const key = [w, h, ins.t, ins.r, ins.b, ins.l, chipTitle ? 1 : 0].join(',');
      if (key === layoutKey && !pending) return;
      applyLayout(w, h, ins, key);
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
        { key: 'docs', label: 'Docs', icon: 'docs', onTap: function () { open('docs'); } },
        { key: 'more', label: 'More', icon: 'more', onTap: function () { open('menu'); } }].forEach(function (tab) {
        const b = button('ph-tab', ui.bar, null, tab.icon, tab.label);
        b.addEventListener('click', tab.onTap); ui.tabs[tab.key] = b;
      });
      ui.tabBadge = make('span', 'ph-badge', ui.tabs.code);
      ui.fab = button('ph-fab', page, 'Code', 'code');         // where there is no bar: a round button like the small ones of the handheld, out of the thumbs' way
      ui.fab.title = 'Code';
      ui.fabBadge = make('span', 'ph-badge', ui.fab);
      ui.fab.addEventListener('click', function () { open('code'); });
      ui.chip = make('button', 'ph-chip', page); ui.chip.type = 'button';
      ui.chipPrefix = make('span', 'ph-chip-p', ui.chip);
      ui.chipTitle = make('span', 'ph-chip-t', ui.chip);
      ui.chipAct = make('span', 'ph-chip-s', ui.chip);
      ui.chip.addEventListener('click', function () { if (chipMore) chipMore.tap(); else if (opts.onPreviewChip) opts.onPreviewChip(); });
      showChip();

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
      ui.title = make('span', 'ph-title', ui.slot, shownGame || shownFile);
      ui.edLed = make('span', 'led st-off', ui.slot);
      ui.edLed.setAttribute('aria-hidden', 'true');
      ui.headErr = make('button', 'ph-herr', ui.head, 'Go to error');
      ui.headErr.type = 'button';
      ui.headErr.addEventListener('pointerdown', function (e) { e.preventDefault(); });
      ui.headErr.addEventListener('click', function () { if (opts.jumpToFirstError) opts.jumpToFirstError(); });
      const find = button('ph-ibtn', ui.head, 'Find and replace', 'find');
      find.addEventListener('click', function () { $('btnFind').click(); });
      ui.filesBtn = button('ph-ibtn ph-files-btn', ui.head, 'Files', 'file');
      ui.filesBtn.addEventListener('click', function () { open('files'); });
      ui.filesMark = make('span', 'ft-err ph-fmark', ui.filesBtn);
      ui.filesMark.setAttribute('aria-hidden', 'true');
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
      ui.panelUndo = button('ph-ibtn', head, 'Undo the last change of the game', 'undo');
      ui.panelUndo.addEventListener('click', function () { $('btnUndo').click(); });
      ui.panelBody = make('div', 'ph-pbody', ui.panel);
      ui.filesPanel = EP.Workspace.panel(make('section', 'panel', ui.panelBody));          // the file list of the game (the page docks its list in ui.filesHost)
      ui.filesPanel.id = PANELS.files.id;
      ui.filesHost = make('div', 'ph-files', ui.filesPanel);
    }
    function group(parent, title, cls) {
      const section = make('div', 'ph-sec', parent);
      make('h4', '', section, title);
      return make('div', 'ph-grp' + (cls ? ' ' + cls : ''), section);
    }
    // a button that opens a tool over the page
    function opener(parent, label, name, cls, iconName) {
      const b = button('tb-btn ph-opens' + (cls ? ' ' + cls : ''), parent, null, iconName, label);
      b.dataset.tool = name;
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
      ['btnFind', 'btnGoto', 'btnUndo', 'btnRedo'].forEach(function (id) { adopt($(id), list); });
      let replaying = false;
      list.addEventListener('click', function (e) {          // the action runs once the menu is gone: a field inside the covered editor cannot take focus
        const b = e.target.closest && e.target.closest('button.tb-btn');
        if (replaying || !b || topSheet() !== 'edmenu' || b.classList.contains('ph-opens')) return;
        e.stopPropagation(); e.preventDefault();
        closeTop(function () { replaying = true; b.click(); replaying = false; });
      }, true);
      [['Sprites', 'sprites', 'sprite'], ['Map', 'map', 'map'], ['Palette', 'palette', 'palette'], ['Music', 'music', 'music'], ['Docs', 'docs', 'docs']].forEach(function (t) { opener(list, t[0], t[1], 'ph-bar-only', t[2]); });
      const run = $('btnRun');
      ui.pause = button('tb-btn ph-bar-only ph-pause', list, null, 'pause', 'Pause');
      ui.pause.addEventListener('click', function () { run.click(); });
      new MutationObserver(function () {
        const word = run.getAttribute('aria-label');
        ui.pause.querySelector('span').textContent = word; EP.Ui.setIcon(ui.pause, word === 'Pause' ? 'pause' : 'play');
      }).observe(run, { attributes: true, attributeFilter: ['aria-label'] });

      // ---- More: the game, the tools, the handheld, what is rare ----
      ui.ctl = make('div', 'ph-ctl', ui.edBody);
      adopt($('previewBarMore'), ui.ctl);
      let grp = group(ui.ctl, 'Game', 'ph-game');
      ['btnGame', 'btnRun', 'btnReset', 'btnShare'].forEach(function (id) { adopt($(id), grp); });
      grp = group(ui.ctl, 'Tools', 'ph-tools');
      [['Sprites', 'sprites', 'sprite'], ['Map', 'map', 'map'], ['Palette', 'palette', 'palette'], ['Music', 'music', 'music'], ['Log', 'log', 'log']].forEach(function (t) { opener(grp, t[0], t[1], '', t[2]); });
      opener(grp, 'Saves', 'saves', 'ph-float-only', 'saves'); opener(grp, 'Docs', 'docs', 'ph-float-only', 'docs');
      grp = group(ui.ctl, 'Handheld');
      const scr = button('tb-btn', grp, null, 'tune', 'Screen and sound'); scr.id = 'phScreen';
      scr.addEventListener('click', function () { if (opts.openScreen) opts.openScreen(scr); });
      if ($('authBar')) adopt($('authBar'), group(ui.ctl, 'Market', 'ph-auth'));
      grp = group(ui.ctl, 'More', 'ph-rare');
      adopt($('morePop'), grp);

      Object.keys(PANELS).forEach(function (n) { if (n !== 'files') adopt($(PANELS[n].id), ui.panelBody); });
    }
    function placeControls() {
      (chrome === 'bar' ? ui.menuBody : ui.edBody).appendChild(ui.ctl);
    }

    // ---- sheets, history ----
    function topSheet() { return stack.length ? stack[stack.length - 1] : ''; }
    function isPanel(n) { return Object.prototype.hasOwnProperty.call(PANELS, n); }
    // what the page asks for by a tool's name (ui_workspace.js)
    function openTool(name) { if (name === 'code') showCode(); else openFromMenu(name); }
    function isMenu(n) { return n === 'menu' || n === 'edmenu'; }
    function sheetOf(n) { return n === 'code' ? ui.work : n === 'menu' ? ui.menu : n === 'edmenu' ? ui.edmenu : ui.panel; }
    function remember(replace) {
      if (!canHistory) return;
      const state = { epPhone: stack.slice(), epLoad: LOAD };
      const over = EP.Ui.back.take();                 // the entry of a dialog that closes as this sheet opens becomes the sheet's
      try { if (replace || over) history.replaceState(state, ''); else { EP.Ui.back.base(); history.pushState(state, ''); } } catch (e) { canHistory = false; }
    }
    function open(name, replace) {
      if (!active || !name) return false;
      // one sheet in place of another just as a window closed: the window's entry goes first, or the old sheet's would stay under the new one's
      if (replace && EP.Ui.back.leaving()) { setTimeout(function () { open(name, replace); }, 30); return true; }
      const at = stack.indexOf(name);
      if (at >= 0 && at === stack.length - 1) return true;
      if (at >= 0) { closeDown(stack.length - 1 - at, null); return true; }
      if (replace && stack.length) { stack[stack.length - 1] = name; remember(true); } else { stack.push(name); remember(false); }
      render(); focusTop();
      return true;
    }
    function openFromMenu(name) { return open(name, isMenu(topSheet()) || (isPanel(name) && isPanel(topSheet()))); }
    EP.Ui.back.busy = function () { return popsPending > 0; };
    function closeDown(n, then) {
      if (EP.Ui.back.pending()) { setTimeout(function () { closeDown(n, then); }, 30); return; }      // a dialog's entry is on its way out: one after the other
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
          history.go(-n - EP.Ui.back.take());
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
      if (EP.Ui.back.leaving()) { setTimeout(function () { showCode(then); }, 30); return true; }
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
        if (n === panelName) return;
        const d = $(PANELS[n].id);
        if (d.classList.contains('on')) { d.dispatchEvent(new Event('ep-panel-hide')); d.classList.remove('on'); }
        if (d.open) d.open = false;
      });
      if (panelName) {
        const d = $(PANELS[panelName].id), wasOn = d.classList.contains('on');
        d.classList.add('on');
        if (!d.open) d.open = true;
        if (!wasOn) d.dispatchEvent(new Event('ep-panel-show'));
      }
      if (panelName) { ui.panelTitle.textContent = PANELS[panelName].title; ui.panelUndo.hidden = ['sprites', 'map', 'palette', 'music'].indexOf(panelName) < 0; ui.panelUndo.disabled = $('btnUndo').disabled; }
      const topEl = t ? sheetOf(t) : null;
      [ui.work, ui.panel, ui.menu, ui.edmenu].forEach(function (n) { n.inert = n !== topEl; });
      [ui.consoleCol, ui.bar, ui.fab].forEach(function (n) { n.inert = stack.length > 0; });
      const cur = t === 'code' ? 'code' : t === 'saves' || t === 'docs' ? t : t === 'menu' ? 'more' : stack.length ? '' : 'play';
      Object.keys(ui.tabs).forEach(function (k) { ui.tabs[k].setAttribute('aria-current', k === cur ? 'true' : 'false'); });
    }
    function focusTop() {
      const t = topSheet();
      let f = null;
      if (!t) f = $('shell');
      else if (t === 'code') f = ui.head.querySelector('button');
      else if (t === 'sprites') f = doc.querySelector('.ide-spr:not([hidden]) button') || ui.panelBack;
      else f = sheetOf(t).querySelector('button');
      if (f) { try { f.focus({ preventScroll: true }); } catch (e) { /* ignore */ } }
    }
    function innerLayerOpen() {
      const spr = doc.querySelector('.ide-spr');
      return EP.Ui.depth() > 0 || !$('savesAsk').hidden || !$('keymap').hidden || !!(spr && !spr.hidden);
    }
    function onEscapeKey(e) {
      if (e.key !== 'Escape' || !active || !stack.length || e.defaultPrevented || innerOpen) return;
      closeTop();
    }

    // ---- the soft keyboard: sheets follow the visual viewport ----
    function fitKeyboard() {
      if (!active) return;
      const k = keyboardInset(window.visualViewport, window.innerHeight);
      const under = window.innerHeight - pageHeight();    // the strip of the layout viewport that lies under the browser's own toolbar: the sheets stop above it as above a keyboard
      if (k) { px('--ph-kb-t', k.top); px('--ph-kb-b', k.bottom); }
      else { root.style.removeProperty('--ph-kb-t'); if (under > 0) px('--ph-kb-b', under); else root.style.removeProperty('--ph-kb-b'); }
      root.toggleAttribute('data-ph-kb', !!k);
      const tight = !!k && window.innerHeight - k.top - k.bottom < T.TIGHT_VISIBLE;
      if (tight !== root.hasAttribute('data-ph-tight')) { root.toggleAttribute('data-ph-tight', tight); headTitle(shownFile, shownGame); }
      const key = (k ? k.top + ',' + k.bottom : under) + '/' + window.innerHeight;
      if (key !== keyboardKey && typing()) { if (topSheet() === 'code') { if (opts.revealCaret) opts.revealCaret(); } else revealField(); }
      keyboardKey = key;
    }
    // a field inside a panel or menu sheet, lower than the keyboard's top edge: the sheet's own scroller brings it up (the page itself is never scrolled)
    function revealField() {
      requestAnimationFrame(function () {
        const field = doc.activeElement, box = field && typing() && field.closest('.ph-pbody, .ph-mbody');
        if (!box) return;
        const f = field.getBoundingClientRect(), b = box.getBoundingClientRect();
        if (f.bottom > b.bottom - 8) box.scrollTop += f.bottom - b.bottom + 8;
        else if (f.top < b.top) box.scrollTop -= b.top - f.top + 8;
      });
    }
    function measure() { evaluate(); fitKeyboard(); }
    function scheduleMeasure() { if (!viewportFrame) viewportFrame = requestAnimationFrame(function () { viewportFrame = 0; measure(); }); }
    // iOS pans the page to show a focused field and has been seen leaving the visual viewport offset after the keyboard closes: back to the top, and measure again once the keyboard has gone
    function onFocusOut() {
      if (!active) return;
      setTimeout(function () {
        if (!active || typing()) return;
        if (window.scrollX || window.scrollY) window.scrollTo(0, 0);
        scheduleMeasure();
      }, 50);
      setTimeout(scheduleMeasure, 450);
    }

    // ---- state shown on the chrome ----
    function syncLed() { const c = $('led').className; ui.menuLed.className = c; ui.edLed.className = c; }
    function status(errors, label) {
      lastStatus = { errors: errors, label: label };
      if (!built) return;
      const n = errors > 99 ? '99+' : errors > 0 ? String(errors) : '';
      ui.tabBadge.textContent = n; ui.fabBadge.textContent = n;
      ui.menuTitle.textContent = $('gameTitle').textContent;
      ui.statusbar.classList.toggle('ph-has-errors', errors > 0);
      ui.headErr.classList.toggle('ph-on', errors > 0);
      ui.menuState.textContent = label || '';
      const word = errors === 1 ? '1 error' : errors + ' errors';
      ui.tabs.code.setAttribute('aria-label', errors > 0 ? 'Code, ' + word : 'Code');
      ui.fab.setAttribute('aria-label', errors > 0 ? 'Code, ' + word : 'Code');
    }

    // the errors (or the stop of the running build) in the files other than the open one, which the open file's tab row may not show
    function otherFiles(errors, trap) {
      lastOtherFiles = { errors: errors, trap: trap };
      if (!built) return;
      const shown = errors > 0 ? (errors > 99 ? '99+' : String(errors)) : trap ? '!' : '';
      ui.filesMark.textContent = shown;
      ui.filesMark.classList.toggle('ft-trap', errors <= 0 && trap);
      ui.filesBtn.setAttribute('aria-label', errors > 0 ? 'Files, ' + (errors === 1 ? '1 error' : errors + ' errors') + ' in other files' : trap ? 'Files, the running build stopped in another file' : 'Files');
    }

    function showChip() {
      if (!ui.chip) return;
      ui.chip.hidden = !chipTitle;
      root.classList.toggle('ph-chipped', !!chipTitle);
      ui.chipTitle.textContent = chipTitle;
      ui.chipPrefix.textContent = chipMore ? chipMore.before : 'Shared: ';
      ui.chipAct.textContent = '';
      make('span', 'ph-chip-d', ui.chipAct, '\u00b7 '); make('span', '', ui.chipAct, chipMore ? chipMore.after : 'Save');
      ui.chip.setAttribute('aria-label', chipTitle ? (chipMore ? chipMore.label : 'Shared game: ' + chipTitle + '. Save') : '');
      fitChip();
    }
    // the fixed word gives way before the cart's title does
    function fitChip() {
      if (!ui.chip || ui.chip.hidden) return;
      ui.chipPrefix.hidden = false;
      ui.chipPrefix.hidden = ui.chipTitle.scrollWidth > ui.chipTitle.clientWidth;
    }
    // the button over the bar: a shared game and Save, or what `more` says: { before, after, label, tap() }
    function setPreviewChip(title, more) {
      const was = chipTitle;
      chipTitle = title || ''; chipMore = more || null; showChip();
      if (active && !!was !== !!chipTitle) evaluate();
    }
    function undoable(canUndo) { if (built) ui.panelUndo.disabled = !canUndo; }
    function refreshTitle() { status(lastStatus.errors, lastStatus.label); }

    // the head of the editor: the game while the tabs under it name the file, the file when they do not (one file, or no room for the tabs)
    function headTitle(file, game) {
      shownFile = file; shownGame = game || '';
      if (built) ui.title.textContent = root.hasAttribute('data-ph-tight') ? shownFile : shownGame || shownFile;
    }

    function enter() {
      active = true;
      if (!built) build(); else moves.forEach(function (m) { adopt(m.node, m.host); });
      status(lastStatus.errors, lastStatus.label);
      otherFiles(lastOtherFiles.errors, lastOtherFiles.trap);
      root.classList.add('ph');
      $('morePop').hidden = false;                      // it stands in the sheet, open
      if (opts.onMode) opts.onMode(true, ui.filesHost);
      fitKeyboard();
      chrome = ''; layoutKey = ''; placeControls();
      render();
      if (doc.querySelector('.ide-spr:not([hidden])')) open('sprites');
    }
    function leave() {
      closeAll();
      stack = [];
      active = false; chrome = ''; layoutKey = ''; lastLayout = null;
      root.classList.remove('ph', 'ph-bar', 'ph-float', 'ph-sheet-open');
      root.removeAttribute('data-ph-place'); root.removeAttribute('data-ph-tall'); root.removeAttribute('data-ph-bar-gone'); root.removeAttribute('data-ph-kb'); root.removeAttribute('data-ph-tight');
      keyboardKey = '';
      ['--ph-kb-t', '--ph-kb-b', '--ph-h', '--ph-vh', '--ph-sw', '--ph-pic', '--ph-tall', '--ph-margin', '--ph-top', '--ph-bar', '--ph-pad-bottom', '--ph-t', '--ph-r', '--ph-b', '--ph-l'].forEach(function (n) { root.style.removeProperty(n); });
      [ui.work, ui.panel, ui.menu, ui.edmenu].forEach(function (n) { n.inert = false; n.classList.remove('ph-open'); });
      [ui.consoleCol, ui.bar, ui.fab].forEach(function (n) { n.inert = false; });
      Object.keys(PANELS).forEach(function (n) { const d = $(PANELS[n].id); d.classList.remove('on'); d.open = false; });
      restore();
      $('morePop').hidden = true;
      if (opts.onMode) opts.onMode(false, ui.filesHost);
    }

    const bornState = history.state;
    if (bornState && bornState.epPhone && bornState.epPhone.length) {
      try { history.replaceState(Object.assign({}, bornState, { epPhone: [], epLoad: LOAD }), ''); } catch (e) { /* ignore */ }
    }
    window.addEventListener('resize', evaluate);
    window.addEventListener('orientationchange', evaluate);
    if (window.visualViewport) { window.visualViewport.addEventListener('resize', scheduleMeasure); window.visualViewport.addEventListener('scroll', scheduleMeasure); }
    window.addEventListener('pageshow', scheduleMeasure);
    doc.addEventListener('focusout', onFocusOut);
    doc.addEventListener('focusin', function () { if (active && root.hasAttribute('data-ph-kb') && topSheet() !== 'code') revealField(); });
    const mqNarrow = window.matchMedia('(max-width: ' + T.PORTRAIT_MAX_W + 'px)');
    [mqNarrow, mqCoarse].forEach(function (m) { if (m.addEventListener) m.addEventListener('change', evaluate); });
    evaluate();

    return {
      active: function () { return active; },
      chrome: function () { return chrome; },
      layout: function () { return lastLayout; },
      stack: function () { return stack.slice(); },
      open: open, openFromMenu: openFromMenu, close: closeTop, closeAll: closeAll, showCode: showCode, openTool: openTool, status: status, otherFiles: otherFiles, refreshTitle: refreshTitle, history: undoable, setPreviewChip: setPreviewChip, headTitle: headTitle, evaluate: evaluate, resize: resize,
      headerSlot: function () { return ui.slot || null; }
    };
  }
})();
