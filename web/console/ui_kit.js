/* EP.Ui: the parts every control of the page is made of: one icon set, three weights of button, one dialog, one question, one menu.
 *   icon(name) / setIcon(button, name)        an inline drawing of our own set (ICONS below)
 *   btn(label, weight, fn)                    weight: 'main' | '' | 'quiet' | 'danger'
 *   iconBtn(name, label, fn)                  an icon whose word is its name and its tooltip
 *   open({ title, cls, build(body, close), node, back, onClose }) -> { close, body, card, foot }
 *   ask(spec) -> Promise                      a question with a field, choices or ticks (see ask below)
 *   menu(button, pop, { onOpen })             a list that drops from its button -> { open, close, isOpen }
 *   deviceWidth(room)                         how wide the handheld stands so that the picture fills its screen
 * A dialog never covers a game that runs beside it: on a wide window it stands over the work column and the handheld stays clear and playable. On a narrow
 * window it is in the middle, on a phone it comes up from below. Esc, the X and a press outside close it; the focus goes in and comes back. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};

  // ---- icons: 24 x 24, drawn with one pen ------------------------------------------------------------------------
  var ICONS = {
    down: 'M6 9.5l6 6 6-6',
    close: 'M6 6l12 12M18 6L6 18',
    more: 'M5 12h.01M12 12h.01M19 12h.01',
    play: 'M8 5l11 7-11 7z',
    pause: 'M8.5 5v14M15.5 5v14',
    stop: 'M7 7h10v10H7z',
    restart: 'M19.5 12a7.5 7.5 0 1 1-2.4-5.5M19.5 3.5v4.2h-4.2',
    share: 'M12 15V3.5M7.5 7.5L12 3l4.5 4.5M5 12.5V20h14v-7.5',
    undo: 'M8.5 5L4 9.5 8.5 14M4.5 9.5H14a5.5 5.5 0 0 1 0 11h-3',
    redo: 'M15.5 5L20 9.5 15.5 14M19.5 9.5H10a5.5 5.5 0 0 0 0 11h3',
    find: 'M10.5 4a6.5 6.5 0 1 0 0 13a6.5 6.5 0 0 0 0-13zM15.5 15.5L20.5 20.5',
    line: 'M4 6h16M4 18h16M4 12h7M15 9l3.5 3-3.5 3',
    link: 'M10 14a4.2 4.2 0 0 0 6 0l3.2-3.2a4.2 4.2 0 0 0-6-6L12 6M14 10a4.2 4.2 0 0 0-6 0l-3.2 3.2a4.2 4.2 0 0 0 6 6L12 18',
    market: 'M4 9.5L5.5 4h13L20 9.5M4 9.5a2.7 2.7 0 0 0 5.3 0a2.7 2.7 0 0 0 5.4 0a2.7 2.7 0 0 0 5.3 0M5.5 12.5V20h13v-7.5',
    download: 'M12 3.5V15M7.5 10.5L12 15l4.5-4.5M5 19.5h14',
    handheld: 'M7 3h10a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2zM8 6h8v6H8zM9.5 15v3M8 16.5h3M15 16.5h.01',
    embed: 'M8 7l-5 5 5 5M16 7l5 5-5 5',
    copy: 'M9 8h10v12H9zM15 8V4H5v12h4',
    plus: 'M12 5v14M5 12h14',
    file: 'M7 3h7l4 4v14H7zM14 3v4h4',
    paste: 'M8 5H5.5v15.5h13V5H16M9 3h6v4H9z',
    camera: 'M4 8h3.5L9 5.5h6L16.5 8H20v11H4zM12 10a3.2 3.2 0 1 0 0 6.4a3.2 3.2 0 0 0 0-6.4z',
    tune: 'M4 7h9M18 7h2M4 17h2M11 17h9M15.5 4.5a2.5 2.5 0 1 0 0 5a2.5 2.5 0 0 0 0-5zM8.500 14.500a2.500 2.500 0 1 0 0 5a2.500 2.500 0 0 0 0-5z',
    user: 'M12 4a4 4 0 1 0 0 8a4 4 0 0 0 0-8zM4.500 20.500a7.500 7.500 0 0 1 15 0',
    check: 'M5 12.500l4.500 4.500L19 7.500',
    warn: 'M12 4L2.800 20h18.400zM12 10v4.500M12 17.300h.01',
    code: 'M8 7l-5 5 5 5M16 7l5 5-5 5M14 4l-4 16',
    saves: 'M5 4h11l3 3v13H5zM8 4v5h7V4M8 20v-6h8v6',
    sprite: 'M5 5h5v5H5zM14 5h5v5h-5zM5 14h5v5H5zM14 14h5v5h-5z',
    map: 'M4 6.500l5-2 6 2 5-2v13l-5 2-6-2-5 2zM9 4.500v13M15 6.500v13',
    palette: 'M12 4a8 8 0 1 0 0 16c1.600 0 1.900-1.100 1.300-2.200c-.800-1.400.200-2.600 1.800-2.600H17a3 3 0 0 0 3-3.300C19.600 7.500 16.200 4 12 4zM7.800 11.500h.01M10.500 8h.01M15 8.300h.01',
    music: 'M9 17.500V6l10-2v11.500M9 17.500a2.500 2.500 0 1 1-5 0a2.500 2.500 0 0 1 5 0zM19 15.500a2.500 2.500 0 1 1-5 0a2.500 2.500 0 0 1 5 0z',
    log: 'M5 6h14M5 12h14M5 18h9',
    docs: 'M3 5h6a3 3 0 0 1 3 3v12a2 2 0 0 0-2-2H3zM21 5h-6a3 3 0 0 0-3 3v12a2 2 0 0 1 2-2h7z'
  };
  var SVGNS = 'http://www.w3.org/2000/svg';
  function icon(name) {
    var s = document.createElementNS(SVGNS, 'svg'), p = document.createElementNS(SVGNS, 'path');
    s.setAttribute('viewBox', '0 0 24 24'); s.setAttribute('class', 'ico'); s.setAttribute('aria-hidden', 'true');
    p.setAttribute('d', ICONS[name] || ''); s.appendChild(p);
    return s;
  }
  function setIcon(node, name) {
    var old = node.querySelector('svg.ico'), fresh = icon(name);
    if (old) old.replaceWith(fresh); else node.insertBefore(fresh, node.firstChild);
  }

  function h(tag, cls, text) {
    var e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
  }
  var WEIGHT = { main: ' tb-main', quiet: ' tb-quiet', danger: ' tb-danger' };
  function btn(label, weight, fn) {
    var b = h('button', 'tb-btn' + (WEIGHT[weight] || ''), label);
    b.type = 'button';
    if (fn) b.addEventListener('click', fn);
    return b;
  }
  function iconBtn(name, label, fn) {
    var b = btn(undefined, 'quiet', fn);
    b.classList.add('tb-icon');
    b.setAttribute('aria-label', label); b.title = label;
    b.appendChild(icon(name));
    return b;
  }

  // ---- where a dialog stands ---------------------------------------------------------------------------------------
  function onPhone() { return document.documentElement.classList.contains('ph'); }
  // the work column, when the handheld stands beside it: { left, top, width }, else null
  function besideGame() {
    if (onPhone() || document.documentElement.classList.contains('embed')) return null;
    var work = document.getElementById('workCol'), game = document.getElementById('consoleCol');
    if (!work || !game) return null;
    var w = work.getBoundingClientRect(), g = game.getBoundingClientRect();
    return w.width >= 420 && w.left >= g.right - 1 ? { left: w.left, top: Math.max(12, w.top), width: w.width } : null;
  }
  function place(d) {
    var at = besideGame();
    d.shade.classList.toggle('dlg-beside', !!at);
    d.card.setAttribute('aria-modal', at ? 'false' : 'true');
    var s = d.shade.style;
    s.setProperty('--dlg-x', at ? Math.max(0, at.left - 16) + 'px' : '0px');
    s.setProperty('--dlg-y', at ? at.top + 'px' : '0px');
  }

  // ---- the Back button ------------------------------------------------------------------------------------------------
  // While a dialog or a list is open the browser's history has ONE entry more, however many are open, so that Back (Android's button, a swipe, Alt+Left) closes what is on top and
  // does not leave the page. Closed in another way, the entry is taken out again. A phone's sheets have entries of their own (phone_shell.js), below this one: take() hands
  // it over when a sheet opens or closes in the same moment, and `busy` says that theirs are on the move.
  var layers = [], entry = false, ours = 0, later = 0, framed = false, spent = [], now = null;
  try { framed = window.top !== window; } catch (e) { framed = true; }
  // The address is written here and nowhere else: what is written while an entry of ours is open stands in that entry only, and going back would bring the older address again.
  // Our entries all carry a state; one without is an address the person typed, and that one stays.
  function address(path) {
    var was = location.href;
    try { history.replaceState(history.state || { epBase: true }, '', path); } catch (e) { return; }
    now = location.href;
    if (was !== now && spent.indexOf(was) < 0) spent.push(was);
  }
  window.addEventListener('popstate', function () {
    if (history.state && now && location.href !== now && spent.indexOf(location.href) >= 0) try { history.replaceState(history.state, '', now); } catch (e) { /* the address stays */ }
  });
  function marked() { return !!(history.state && history.state.epOpen); }
  function changed() { clearTimeout(later); if (!framed) later = setTimeout(sync, 0); }
  function sync() {
    if (ours > 0 || (back.busy && back.busy())) { later = setTimeout(sync, 40); return; }
    try {
      if (layers.length && !entry) { back.base(); history.pushState(Object.assign({}, history.state, { epOpen: true }), ''); entry = true; }
      else if (!layers.length && entry) { entry = false; if (marked()) { ours++; history.back(); } }
    } catch (e) { framed = true; }                    // a page that may not write its history does without
  }
  var back = {
    busy: null,                                       // phone_shell.js
    pending: function () { return ours > 0; },
    leaving: function () { return ours > 0 || (entry && !layers.length); },                     // all is closed, and our entry is about to go
    base: function () { if (!history.state) history.replaceState({ epBase: true }, ''); },      // the entry under ours carries a state too: see address()
    take: function () { if (!entry) return 0; entry = false; changed(); return marked() ? 1 : 0; }
  };
  window.addEventListener('popstate', function (e) {
    if (ours > 0) { ours--; e.stopImmediatePropagation(); changed(); return; }
    if (!entry) return;
    entry = false;
    e.stopImmediatePropagation();
    if (layers.length) layers[layers.length - 1].close('back');
    changed();
  });
  try { if (marked()) { entry = true; changed(); } } catch (e) { framed = true; }          // loaded anew with a dialog open: its entry goes (framed: no history to write)

  var stack = [];                                   // the open dialogs, the last one on top
  function top() { return stack.length ? stack[stack.length - 1] : null; }
  function stops(card) {
    return Array.prototype.filter.call(card.querySelectorAll('a[href], button, input, select, textarea, summary'), function (x) {
      return !x.disabled && x.tabIndex !== -1 && x.getClientRects().length > 0 && (x.type !== 'radio' || x.checked || !card.querySelector('input[type=radio][name="' + x.name + '"]:checked'));
    });
  }
  function onKey(e) {
    var d = top();
    if (!d) return;
    if (e.key === 'Escape' && !e.defaultPrevented) { e.preventDefault(); e.stopPropagation(); d.close('esc'); return; }
    if (e.key !== 'Tab') return;
    var all = stops(d.card), at = all.indexOf(document.activeElement);
    if (!all.length || (at < 0 && d.card.contains(document.activeElement))) return;
    if (at < 0 || at === (e.shiftKey ? 0 : all.length - 1)) { e.preventDefault(); all[e.shiftKey ? all.length - 1 : 0].focus(); }
  }

  // spec: { title, cls, build(body, close), node (an element of the page that is shown in the dialog and goes back afterwards), back (what gets the focus
  // afterwards, default: what had it), onClose(why), focus (selector of the first focus) }
  function open(spec) {
    var back = spec.back || document.activeElement;
    var shade = h('div', 'dlg-shade'), card = h('section', 'dlg' + (spec.cls ? ' ' + spec.cls : ''));
    card.setAttribute('role', 'dialog'); card.setAttribute('aria-label', spec.title);
    var head = h('header', 'dlg-head'), body = h('div', 'dlg-body');
    head.appendChild(h('h2', '', spec.title));
    var x = iconBtn('close', 'Close', function () { d.close('x'); });
    x.classList.add('dlg-x');
    head.appendChild(x);
    card.appendChild(head); card.appendChild(body); shade.appendChild(card);
    var mark = null, gone = false;
    var d = {
      shade: shade, card: card, body: body, head: head,
      title: function (t) { head.firstChild.textContent = t; card.setAttribute('aria-label', t); },
      foot: function () { var f = card.querySelector('.dlg-foot'); if (!f) { f = h('footer', 'dlg-foot'); card.appendChild(f); } return f; },
      close: function (why) {
        if (gone) return;
        gone = true;
        if (spec.node) { spec.node.hidden = true; mark.parentNode.insertBefore(spec.node, mark); mark.remove(); }
        shade.remove();
        stack.splice(stack.indexOf(d), 1); layers.splice(layers.indexOf(d), 1); changed();
        if (!stack.length) { document.removeEventListener('keydown', onKey, true); window.removeEventListener('resize', onResize); document.documentElement.classList.remove('dlg-open'); }
        if (spec.onClose) spec.onClose(why || '');
        var to = back && back.isConnected && back.getClientRects().length ? back : document.getElementById('shell');
        try { if (to && why !== 'quiet') to.focus({ preventScroll: true }); } catch (e) { /* ignore */ }
      }
    };
    var pressed = null;                              // a drag that began inside (text being selected) and ends on the shade does not close
    shade.addEventListener('pointerdown', function (e) { pressed = e.target; });
    shade.addEventListener('click', function (e) { if (e.target === shade && pressed === shade) d.close('outside'); });
    if (!stack.length) { document.addEventListener('keydown', onKey, true); window.addEventListener('resize', onResize); document.documentElement.classList.add('dlg-open'); }
    stack.push(d); layers.push(d); changed();
    place(d);
    document.body.appendChild(shade);
    if (spec.node) { mark = document.createComment('dlg'); spec.node.parentNode.insertBefore(mark, spec.node); body.appendChild(spec.node); spec.node.hidden = false; }
    if (spec.build) spec.build(body, function (why) { d.close(why); }, d);
    var first = (onPhone() && !spec.keys && x) || (spec.focus && card.querySelector(spec.focus)) || card.querySelector('.dlg-body [autofocus], .dlg-body .tb-main:not(:disabled), .dlg-body input:not([type=hidden]):not(:disabled), .dlg-body button:not(:disabled)') || x;
    try { first.focus({ preventScroll: true }); } catch (e) { /* ignore */ }
    return d;
  }
  function onResize() { stack.forEach(place); }
  function closeAll(why) { while (stack.length) top().close(why); }

  // ---- a question ---------------------------------------------------------------------------------------------------
  // spec: { title, text, input: { label, value, multiline, max }, choices: [{ value, label }], checks: [{ value, label, checked }] (requireCheck: a main button
  // waits for one), buttons: [{ label, value, kind: 'primary' | 'danger' | '' }], dismiss (the word of the last button, default Cancel), notice (one OK button) }
  // -> { value (the button), text (the field), choice, checked: [the values of the ticked boxes] }; { value: 'cancel' } for Esc, the X and a press outside.
  // A danger button never takes the first focus; a main button waits for text in the field.
  var openAsk = null;
  function ask(spec) {
    return new Promise(function (resolve) {
      var field = null, chosen = spec.choices && spec.choices.length ? spec.choices[0].value : null, boxes = [], mains = [], answer = 'cancel';
      var d = open({ title: spec.title, cls: 'dlg-ask', onClose: function () {
        openAsk = null;
        resolve({ value: answer, text: field ? field.value : '', choice: chosen, checked: boxes.filter(function (b) { return b.checked; }).map(function (b) { return b.value; }) });
      } });
      var body = d.body;
      if (spec.text) body.appendChild(h('p', 'dlg-text', spec.text));
      if (spec.input) {
        var lab = h('label', 'dlg-field', spec.input.label);
        field = h(spec.input.multiline ? 'textarea' : 'input', 'dlg-input');
        if (spec.input.multiline) field.rows = 6; else field.type = 'text';
        if (spec.input.max) field.maxLength = spec.input.max;
        field.value = spec.input.value || ''; field.spellcheck = false;
        lab.appendChild(field); body.appendChild(lab);
      }
      var pick = function (list, type, each) {
        if (!list || !list.length) return;
        var host = list.length > 6 ? h('div', 'dlg-list') : body;
        list.forEach(function (c, i) { var l = h('label', 'dlg-choice'), r = h('input'); r.type = type; r.value = c.value; each(r, c, i); l.appendChild(r); l.appendChild(h('span', '', c.label)); host.appendChild(l); });
        if (host !== body) body.appendChild(host);
      };
      pick(spec.checks, 'checkbox', function (r, c) { r.checked = !!c.checked; r.addEventListener('change', sync); boxes.push(r); });
      pick(spec.choices, 'radio', function (r, c, i) { r.name = 'dlgchoice'; r.checked = i === 0; r.addEventListener('change', function () { chosen = c.value; }); });
      var blank = function () { return (!!field && !field.value.trim()) || (!!spec.requireCheck && boxes.length > 0 && !boxes.some(function (b) { return b.checked; })); };
      function sync() { mains.forEach(function (b) { b.disabled = blank(); }); }
      var done = function (value) { answer = value; d.close('answer'); };
      var list = spec.notice ? [{ label: 'OK', value: 'ok', kind: 'primary' }] : [{ label: spec.dismiss || 'Cancel', value: 'cancel', kind: 'quiet' }].concat(spec.buttons.slice().reverse());
      var foot = d.foot();
      list.forEach(function (b) {
        var one = btn(b.label, b.kind === 'primary' ? 'main' : b.kind, function () { done(b.value); });
        one.dataset.value = b.value;
        if (b.kind === 'primary') mains.push(one);
        foot.appendChild(one);
      });
      if (field) {
        field.addEventListener('input', sync);
        field.addEventListener('keydown', function (e) { if (e.key === 'Enter' && !spec.input.multiline) { e.preventDefault(); if (!blank()) done(spec.notice ? 'ok' : spec.buttons[0].value); } });
      }
      sync();
      openAsk = done;
      var first = field || foot.querySelector('.tb-main:not(:disabled)') || foot.querySelector('button:not(.tb-danger)');
      if (first) first.focus();
      if (field) field.select();
    });
  }

  // ---- a list that drops from its button ------------------------------------------------------------------------------
  // On the phone the list stands in the menu sheet (phone_shell.js) and is simply there: inFlow() says so.
  function menu(button, pop, o) {
    o = o || {};
    var layer = { close: function () { close(true); } };
    function inFlow() { return getComputedStyle(pop).position === 'static'; }
    function isOpen() { return !pop.hidden; }
    function close(focus) {
      if (pop.hidden || inFlow()) return;
      pop.hidden = true; button.setAttribute('aria-expanded', 'false');
      if (layers.indexOf(layer) >= 0) { layers.splice(layers.indexOf(layer), 1); changed(); }
      if (focus) button.focus();
    }
    function openIt() {
      if (o.onOpen) o.onOpen();
      pop.hidden = false; button.setAttribute('aria-expanded', 'true');
      pop.classList.remove('pop-over');
      if (!inFlow()) {                                   // near the lower edge of the window or of the dialog it opens upward, when there is more room
        var box = pop.closest('.dlg-body'), edge = box ? box.getBoundingClientRect() : { top: 0, bottom: window.innerHeight }, b = button.getBoundingClientRect(), need = pop.offsetHeight + 8;
        if (Math.min(edge.bottom, window.innerHeight) - b.bottom < need && b.top - Math.max(edge.top, 0) >= need) pop.classList.add('pop-over');
      }
      if (!inFlow() && layers.indexOf(layer) < 0) { layers.push(layer); changed(); }
      var first = items()[0];
      if (first) first.focus({ preventScroll: true });
    }
    function items() { return Array.prototype.filter.call(pop.querySelectorAll('button, input, a[href]'), function (x) { return !x.disabled && x.getClientRects().length > 0; }); }
    button.setAttribute('aria-haspopup', 'true'); button.setAttribute('aria-expanded', 'false');
    button.addEventListener('click', function () { if (pop.hidden) openIt(); else close(true); });
    pop.addEventListener('keydown', function (e) {
      var d = e.key === 'ArrowDown' ? 1 : e.key === 'ArrowUp' ? -1 : 0, all = items();
      if (!d || !all.length) return;
      e.preventDefault();
      all[(all.indexOf(document.activeElement) + d + all.length) % all.length].focus();
    });
    pop.addEventListener('click', function (e) { if (e.target.closest('button, a[href]')) close(false); });   // a choice closes it, a tick does not
    document.addEventListener('pointerdown', function (e) { if (!pop.contains(e.target) && !button.contains(e.target)) close(false); }, true);
    document.addEventListener('focusin', function (e) { if (isOpen() && !pop.contains(e.target) && !button.contains(e.target)) close(false); });
    document.addEventListener('keydown', function (e) { if (e.key === 'Escape' && isOpen() && !inFlow()) { e.preventDefault(); e.stopPropagation(); close(true); } }, true);
    return { open: openIt, close: close, isOpen: isOpen };
  }

  // ---- the size of the handheld -----------------------------------------------------------------------------------------
  // The picture is drawn with a whole number of device pixels to a cell, so the handheld takes the width whose screen is such a picture exactly: nothing black
  // is left around it. room: { w, h: the space for it in CSS px, dpr, share: the screen's share of the width, ratio: height over width }. The largest picture that
  // fits; when the window is too low for a picture of MIN_PICTURE, that one all the same (the screen is at the top and stays in sight, the page scrolls for the rest).
  var MIN_PICTURE = 300;
  function deviceWidth(room) {
    var dpr = room.dpr > 0 ? room.dpr : 1, best = 0;
    for (var cells = 1; cells < 40; cells++) {
      var picture = Math.ceil(160 * cells / dpr - 1e-9), w = picture / room.share;
      if (w > room.w) break;
      if (w * room.ratio <= room.h || best === 0 || (picture >= MIN_PICTURE && best * room.share < MIN_PICTURE)) best = w;
    }
    return best;
  }

  EP.Ui = { ICONS: ICONS, icon: icon, setIcon: setIcon, h: h, btn: btn, iconBtn: iconBtn, open: open, ask: ask, closeAsk: function () { if (openAsk) openAsk('cancel'); },
    closeAll: closeAll, closeTop: function (why) { if (top()) top().close(why); }, depth: function () { return stack.length; }, menu: menu, deviceWidth: deviceWidth, onPhone: onPhone, back: back, address: address };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.Ui;
})();
