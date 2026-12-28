/* EP.ShareUi: the Share menu, the dialogs of sharing and My carts, and the bar of a shared preview. It owns no cart state: app.js
 * hands in what is on screen and the actions. Every node is built with createElement and textContent: text from a shared link
 * or file (a title, a name) reaches the page as text and never as markup.
 *   create(env) -> { closePop, setPreview, ask, importPicked }
 * env: { button, pop, bar, fileInput, state(), copyOut, download(name, text, mime), act: { ... }, framed } (see app.js) */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};
  var Share = EP.CartShare;

  function h(tag, cls, text) {
    var e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
  }
  function btn(label, cls, fn) {
    var b = h('button', 'tb-btn ' + (cls || ''), label);
    b.type = 'button';
    if (fn) b.addEventListener('click', fn);
    return b;
  }
  function count(n) { return String(n).replace(/\B(?=(\d{3})+$)/g, ','); }

  // CompressionStream is feature-detected: where it is missing (Safari before 16.4) a link is made plain, and every browser still reads both
  function deflateFn() {
    try {
      if (typeof CompressionStream !== 'function' || typeof Response !== 'function') return null;
      void new CompressionStream('deflate-raw');
    } catch (e) { return null; }
    return function (bytes) {
      var cs = new CompressionStream('deflate-raw'), w = cs.writable.getWriter();
      w.write(bytes); w.close();
      return new Response(cs.readable).arrayBuffer().then(function (b) { return new Uint8Array(b); });
    };
  }

  function create(env) {
    var pop = env.pop, button = env.button, bar = env.bar;
    var deflate = deflateFn();
    var opts = { view: 'game', sound: true, shell: false, openLink: true };
    var linkNow = null, linkCache = { key: '', value: null }, gen = 0;
    var secLink, secEmbed;

    // ---- link ----
    function keyOf(p) { return p.title + '\n' + Object.keys(p.files).map(function (n) { return n + '\n' + p.files[n]; }).join('\n'); }
    function sizeInfo(chars, codec) { return { chars: chars, tier: Share.tier(chars), codec: codec }; }

    function makeLink(st, then) {
      var base = Share.shareBase(window.location, env.framed);
      if (st.stock) { then({ kind: 'stock', cart: st.stockId, title: st.title, url: Share.shippedLink(base, st.stockId), base: base, chars: Share.shippedLink(base, st.stockId).length, tier: 'fits' }); return; }
      var p = st.project(), key = keyOf(p), problem = Share.nameProblem(p);
      if (problem) { then({ kind: 'refused', reason: problem + ': rename it to share this cart.' }); return; }
      if (linkCache.key === key && linkCache.value) { then(linkCache.value); return; }
      Share.encode(p, deflate).then(function (e) {
        if (e.tooBig) { then({ kind: 'link', title: p.title, url: '', fragment: '', base: base, chars: Share.LINK_MAX + 1, tier: 'big', codec: e.codec, tooBig: true }); return; }
        var url = base + e.fragment, v = { kind: 'link', title: p.title, url: url, fragment: e.fragment, base: base, chars: url.length, tier: Share.tier(url.length), codec: e.codec };
        linkCache = { key: key, value: v };
        then(v);
      }, function () { then({ kind: 'error' }); });
    }

    function tierText(l) {
      if (l.kind === 'stock') return 'A link to the cart as it ships: whoever opens it sees their own copy.';
      if (l.tier === 'fits') return 'Fits anywhere.';
      if (l.tier === 'long') return 'A long link. Email and most messengers keep it whole; some chat apps cut links past ' + count(Share.FITS_ANYWHERE) + ' characters.';
      if (l.tooBig) return 'Too big for a link: written out for a link, this cart is larger than a cart can be (quotes and backslashes take extra room). Download the .ember or the project and send the file.';
      return 'Too big for a link: ' + count(l.chars) + ' characters, and a link holds ' + count(Share.LINK_MAX) + '.' +
        (l.codec === 'p' ? ' This browser cannot pack it (Safari before 16.4 has no compression), so a link here is about 3.6 times longer; the file always works.' : '') +
        ' Download the .ember or the project and send the file.';
    }

    function renderLink() {
      var was = pop.contains(document.activeElement) ? document.activeElement.getAttribute('data-k') : null;
      fillLink(); markScrollable();
      var again = was && pop.querySelector('[data-k="' + was + '"]');
      if (again) again.focus({ preventScroll: true });
    }
    function fillLink() {
      secLink.textContent = ''; secEmbed.textContent = '';
      secLink.appendChild(h('h3', '', 'Share a link'));
      secEmbed.appendChild(h('h3', '', 'Embed code'));
      var l = linkNow;
      if (!l) {
        secLink.appendChild(btn('packing...', '', null)).disabled = true;
        secEmbed.appendChild(h('p', 'share-note', 'Packing the cart...'));
        return;
      }
      if (l.kind === 'refused') {
        secLink.appendChild(btn('Copy link', 'share-primary', null)).disabled = true;
        secLink.appendChild(h('p', 'share-note share-warn', l.reason));
        secEmbed.appendChild(h('p', 'share-note share-warn', 'No embed code until the file is renamed.'));
        return;
      }
      if (l.kind === 'error') { secLink.appendChild(h('p', 'share-note', 'This cart could not be packed into a link here. Use a file instead.')); return; }
      var big = l.tier === 'big';
      var copy = btn('Copy link', 'share-primary', function () { env.copyOut(copy, 'Copy link', l.url, env.textFallback(l.url), 'Copy link'); });
      copy.disabled = big;
      secLink.appendChild(copy);
      var errors = env.state().errors;
      if (errors > 0) secLink.appendChild(h('p', 'share-note share-warn', 'This cart has ' + (errors === 1 ? '1 error' : errors + ' errors') + ': whoever opens the link sees that, not the game.'));
      var meter = h('div', 'share-meter');
      meter.setAttribute('aria-hidden', 'true');
      var fill = h('span', 'share-fill share-' + l.tier);
      fill.style.width = Math.max(2, Math.min(100, Math.round(100 * l.chars / Share.LINK_MAX))) + '%';
      meter.appendChild(fill);
      secLink.appendChild(meter);
      var scale = h('div', 'share-scale');
      scale.setAttribute('aria-hidden', 'true');
      ['0', count(Share.FITS_ANYWHERE) + ' fits anywhere', count(Share.LINK_MAX) + ' limit'].forEach(function (t) { scale.appendChild(h('span', '', t)); });
      secLink.appendChild(scale);
      secLink.appendChild(h('p', 'share-note' + (big ? ' share-warn' : ''), (l.kind === 'stock' || big ? '' : count(l.chars) + ' characters. ') + tierText(l)));

      if (big) { secEmbed.appendChild(h('p', 'share-note share-warn', 'A cart this big cannot be embedded: the embed code carries the cart in its address, and there is no server to fetch it from.')); return; }
      var opt = h('div', 'share-opts');
      var view = h('select', ''); view.setAttribute('aria-label', 'Embed view'); view.setAttribute('data-k', 'view');
      [['game', 'Game'], ['code', 'Game and code']].forEach(function (o) { var op = h('option', '', o[1]); op.value = o[0]; view.appendChild(op); });
      view.value = opts.view;
      view.addEventListener('change', function () { opts.view = view.value; renderLink(); });
      var sound = h('input'); sound.type = 'checkbox'; sound.setAttribute('data-k', 'sound'); sound.checked = opts.sound;
      sound.addEventListener('change', function () { opts.sound = sound.checked; renderLink(); });
      var shell = h('input'); shell.type = 'checkbox'; shell.setAttribute('data-k', 'shell'); shell.checked = opts.shell;
      shell.addEventListener('change', function () { opts.shell = shell.checked; renderLink(); });
      var open = h('input'); open.type = 'checkbox'; open.setAttribute('data-k', 'open'); open.checked = opts.openLink;
      open.addEventListener('change', function () { opts.openLink = open.checked; renderLink(); });
      var lab = function (input, text) { var x = h('label', 'share-opt'); x.appendChild(input); x.appendChild(document.createTextNode(' ' + text)); return x; };
      opt.appendChild(view); opt.appendChild(lab(sound, 'Sound on')); opt.appendChild(lab(shell, 'Whole console')); opt.appendChild(lab(open, 'Open link'));
      secEmbed.appendChild(opt);
      var url = Share.embedUrl(l.base, l.kind === 'stock' ? '' : l.fragment, { view: opts.view, sound: opts.sound, shell: opts.shell, openLink: opts.openLink, cart: l.kind === 'stock' ? l.cart : '' });
      if (url.length > Share.LINK_MAX) {
        secEmbed.appendChild(h('p', 'share-note share-warn', 'The embed address is over ' + count(Share.LINK_MAX) + ' characters, so it cannot be embedded.'));
        return;
      }
      var code = Share.embedSnippet(url, { view: opts.view, shell: opts.shell, title: l.title });
      var box = h('textarea', 'share-code'); box.readOnly = true; box.rows = 3; box.value = code; box.setAttribute('aria-label', 'Embed code');
      box.addEventListener('focus', function () { box.select(); });
      secEmbed.appendChild(box);
      var copyEmbed = btn('Copy embed code', '', function () { env.copyOut(copyEmbed, 'Copy embed code', code, env.textFallback(code)); });
      secEmbed.appendChild(copyEmbed);
    }

    // ---- the menu ----
    function row(label, line, fn, extra) {
      var r = h('div', 'share-row'), b = btn(label, extra || '', fn);
      r.appendChild(b);
      if (line) r.appendChild(h('span', 'share-line', line));
      return r;
    }
    function canSendFile() {
      try { return !!(navigator.canShare && navigator.share && navigator.canShare({ files: [new File(['x'], 'cart.ember', { type: 'text/plain' })] })); } catch (e) { return false; }
    }
    function build() {
      pop.textContent = '';
      var st = env.state();
      secLink = h('div', 'share-sec'); secEmbed = h('div', 'share-sec');
      var files = h('div', 'share-sec');
      files.appendChild(h('h3', '', 'Files'));
      files.appendChild(row('Download .ember', 'One source. Files nothing imports are left out; Download project keeps them.', function () { env.act.downloadEmber(); }));
      var nameProblem = Share.nameProblem(st.project());
      files.appendChild(row('Download project', nameProblem ? nameProblem + ': rename it to download the project.' : 'Every file, tabs and the cart name, as ' + (st.slug || 'cart') + '.cart.json.', function () { env.act.downloadProject(); }));
      if (nameProblem) files.lastChild.firstChild.disabled = true;
      if (canSendFile()) files.appendChild(row('Send the file', 'Opens the share sheet with the .ember file.', function () { env.act.sendFile(); }));
      if (env.act.exportHandheld) files.appendChild(row('Export for handheld', 'A zip for ArkOS and EmuELEC handhelds (R36S, RG36, ANS13 and the like): the player program and your games. Unzip it onto the SD card.', function () { close(false); env.act.exportHandheld(); }));
      var mine = h('div', 'share-sec');
      mine.appendChild(h('h3', '', 'This browser'));
      var r1 = h('div', 'share-row share-inline');
      r1.appendChild(btn('New cart', '', function () { close(false); env.act.newCart(); }));
      if (env.act.examples) r1.appendChild(btn('Examples', '', function () { close(false); env.act.examples(); }));
      r1.appendChild(btn('Import file', '', function () { close(false); env.fileInput.value = ''; env.fileInput.click(); }));
      r1.appendChild(btn('Paste a link or text', '', function () { close(false); env.act.pasteImport(); }));
      mine.appendChild(r1);
      if (st.user) {
        var r2 = h('div', 'share-row share-inline');
        r2.appendChild(btn('Rename', '', function () { close(false); env.act.renameCart(); }));
        r2.appendChild(btn('Delete', 'tb-danger', function () { close(false); env.act.deleteCart(); }));
        mine.appendChild(r2);
      }
      var copy = h('div', 'share-sec share-copy');
      copy.appendChild(h('h3', '', 'Copy'));
      var rc = h('div', 'share-row share-inline');
      var cc = btn('Copy code', '', function () { env.act.copyCode(cc); });
      rc.appendChild(cc);
      if (st.multi) { var cw = btn('Copy whole cart', '', function () { env.act.copyCart(cw); }); rc.appendChild(cw); }
      copy.appendChild(rc);
      pop.appendChild(copy); pop.appendChild(secLink); pop.appendChild(mine); pop.appendChild(secEmbed); pop.appendChild(files);
      renderLink();
    }
    function open() {
      closeOthers();
      build();
      pop.hidden = false; button.setAttribute('aria-expanded', 'true');
      var mine = ++gen, st = env.state();
      linkNow = null; renderLink(); revealMenu();
      makeLink(st, function (l) { if (mine === gen && !pop.hidden) { linkNow = l; renderLink(); revealMenu(); } });
    }
    // the page scrolls only when the capped menu still runs past the window, and never so far that Share leaves it
    function revealMenu() {
      fitHeight();
      var below = pop.getBoundingClientRect().bottom - window.innerHeight + 12;
      if (below > 0 && !pop.closest('.ph-grp')) { window.scrollBy(0, Math.min(below, button.getBoundingClientRect().top - 8)); fitHeight(); }
      markScrollable();
    }
    // the popover scrolls inside the window instead of running past its bottom edge
    function fitHeight() {
      pop.style.maxHeight = '';
      if (pop.closest('.ph-grp')) return;
      var room = window.innerHeight - pop.getBoundingClientRect().top - 12;
      if (room < 320) return;                       // the button is low on the page: let the page scroll instead of squeezing the menu
      pop.style.maxHeight = Math.max(160, Math.min(room, 0.78 * window.innerHeight)) + 'px';
    }
    function markScrollable() {
      pop.classList.toggle('share-more', pop.scrollHeight > pop.clientHeight + 1 && pop.scrollTop + pop.clientHeight < pop.scrollHeight - 1);
    }
    pop.addEventListener('scroll', markScrollable);
    function close(focus) {
      if (pop.hidden) return;
      pop.hidden = true; button.setAttribute('aria-expanded', 'false'); gen++;
      if (focus) button.focus();
    }
    function closeOthers() { if (env.closeOthers) env.closeOthers(); }
    button.addEventListener('click', function () { if (pop.hidden) open(); else close(true); });
    // over the page the menu closes as a press outside begins; in the phone's More sheet it stands between the other controls and closes with the click:
    // closed before, it took the pressed button away from under the finger
    function inFlow() { return getComputedStyle(pop).position === 'static'; }
    ['pointerdown', 'click'].forEach(function (n) {
      document.addEventListener(n, function (ev) {
        if (!pop.hidden && !ev.target.closest('.tb-share') && !ev.target.closest('.ep-modal') && ev.isTrusted && inFlow() === (n === 'click')) close(false);
      }, true);
    });
    document.addEventListener('focusin', function (e) {
      if (!pop.hidden && !inFlow() && !e.target.closest('.tb-share, .ep-modal') && e.target.getAttribute('aria-hidden') !== 'true') close(false);
    });
    document.addEventListener('keydown', function (e) { if (e.key === 'Escape' && !pop.hidden && !document.querySelector('.ep-modal')) close(true); });

    // ---- dialogs ----
    // spec: { title, text, input: { label, value, multiline, max }, choices: [{ value, label }], checks: [{ value, label, checked }] (checkboxes; requireCheck: a primary button waits for one),  buttons: [{ label, value, kind }], dismiss (the label of the last button, default Cancel), notice }
    // kind 'danger' buttons never take the first focus; a primary button waits for text in the field; notice: one OK button, no Cancel
    // resolves { value (the button), text (the field), choice, checked: [the values of the ticked boxes] } ; { value: 'cancel' } for Escape
    var openAsk = null;
    function ask(spec) {
      return new Promise(function (resolve) {
        var back = document.activeElement;
        var shade = h('div', 'ep-modal'), card = h('div', 'ep-modal-card');
        card.setAttribute('role', 'dialog'); card.setAttribute('aria-modal', 'true'); card.setAttribute('aria-label', spec.title);
        card.appendChild(h('h3', '', spec.title));
        if (spec.text) card.appendChild(h('p', 'ep-modal-text', spec.text));
        var field = null, chosen = spec.choices && spec.choices.length ? spec.choices[0].value : null;
        if (spec.input) {
          var lab = h('label', 'ep-modal-field', spec.input.label + ' ');
          field = h(spec.input.multiline ? 'textarea' : 'input', 'ep-modal-input');
          if (spec.input.multiline) field.rows = 6; else field.type = 'text';
          if (spec.input.max) field.maxLength = spec.input.max;
          field.value = spec.input.value || '';
          field.spellcheck = false;
          lab.appendChild(field); card.appendChild(lab);
        }
        var many = (spec.choices || []).length > 6, choiceBox = many ? h('div', 'ep-modal-list') : card;   // a long list scrolls inside the dialog
        if (many) card.appendChild(choiceBox);
        (spec.choices || []).forEach(function (c, i) {
          var l = h('label', 'ep-modal-choice'), r = h('input'); r.type = 'radio'; r.name = 'epchoice'; r.checked = i === 0;
          r.addEventListener('change', function () { chosen = c.value; });
          l.appendChild(r); l.appendChild(document.createTextNode(' ' + c.label)); choiceBox.appendChild(l);
        });
        var boxes = [];
        if (spec.checks && spec.checks.length) {
          var list = h('div', 'ep-modal-list');
          spec.checks.forEach(function (c) {
            var l = h('label', 'ep-modal-choice'), cb = h('input'); cb.type = 'checkbox'; cb.checked = !!c.checked; cb.value = c.value;
            cb.addEventListener('change', function () { syncPrimaries(); });
            boxes.push(cb); l.appendChild(cb); l.appendChild(document.createTextNode(' ' + c.label)); list.appendChild(l);
          });
          card.appendChild(list);
        }
        var acts = h('div', 'pop-actions');
        var primaries = [];
        var blank = function () { return (!!field && !field.value.trim()) || (!!spec.requireCheck && boxes.length > 0 && !boxes.some(function (b) { return b.checked; })); };
        var done = function (value) {
          shade.remove(); openAsk = null;
          document.removeEventListener('keydown', onKey, true);
          try { if (back && back.focus) back.focus(); } catch (e) { /* ignore */ }
          resolve({ value: value, text: field ? field.value : '', choice: chosen, checked: boxes.filter(function (b) { return b.checked; }).map(function (b) { return b.value; }) });
        };
        function onKey(e) {
          if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); done('cancel'); }
          else if (e.key === 'Enter' && field && !spec.input.multiline && e.target === field) { e.preventDefault(); if (!blank()) done(spec.buttons[0].value); }
          else if (e.key === 'Tab') {
            var stops = Array.prototype.filter.call(card.querySelectorAll('input, textarea, button'), function (x) { return !x.disabled && (x.type !== 'radio' || x.checked); });
            var at = stops.indexOf(document.activeElement);
            if (stops.length && (at < 0 || at === (e.shiftKey ? 0 : stops.length - 1))) { e.preventDefault(); stops[e.shiftKey ? stops.length - 1 : 0].focus(); }
          }
        }
        var buttons = spec.notice ? [{ label: 'OK', value: 'ok', kind: 'primary' }] : spec.buttons.concat([{ label: spec.dismiss || 'Cancel', value: 'cancel' }]);
        buttons.forEach(function (b) {
          var one = btn(b.label, b.kind === 'danger' ? 'tb-danger' : b.kind === 'primary' ? 'share-primary' : '', function () { done(b.value); });
          if (b.kind === 'primary') primaries.push(one);
          one.dataset.kind = b.kind || '';
          acts.appendChild(one);
        });
        var syncPrimaries = function () { primaries.forEach(function (one) { one.disabled = blank(); }); };
        if (field) field.addEventListener('input', syncPrimaries);
        syncPrimaries();
        card.appendChild(acts);
        shade.appendChild(card);
        document.body.appendChild(shade);
        document.addEventListener('keydown', onKey, true);
        openAsk = done;
        var first = field || acts.querySelector('button:not([data-kind=danger])');
        if (first) first.focus();
        if (field) field.select();
      });
    }

    // ---- the file input ----
    env.fileInput.addEventListener('change', function () {
      var f = env.fileInput.files && env.fileInput.files[0];
      if (!f) return;
      if (f.size > Share.MAX_IMPORT_BYTES) { env.act.importRefused('That file is ' + count(f.size) + ' bytes; a cart file is at most ' + count(Share.MAX_IMPORT_BYTES) + '.'); return; }
      var done = function (text) { env.act.importText(text, f.name); };
      var fail = function () { env.act.importRefused('That file could not be read.'); };
      if (f.text) f.text().then(done, fail);
      else { var r = new FileReader(); r.onload = function () { done(String(r.result)); }; r.onerror = fail; r.readAsText(f); }
    });

    // ---- the bar of a shared preview ----
    // info: null (hidden), { title }, or { title, held } for a link that hung the compiler
    function setPreview(info) {
      [bar].concat(env.moreBars || []).forEach(function (one) { fillBar(one, info); });
    }
    function fillBar(bar, info) {
      bar.textContent = '';
      bar.hidden = !info;
      if (!info) return;
      var msg = h('span', 'pv-msg');
      msg.appendChild(h('strong', '', 'Shared cart: ' + info.title + '. '));
      msg.appendChild(document.createTextNode('A read-only preview: its code is not kept in this browser. Save it to keep it and edit.'));
      bar.appendChild(msg);
      bar.appendChild(btn('Save as my cart', 'share-primary', function () { env.act.saveAs(); }));
      bar.appendChild(btn('Close preview', '', function () { env.act.closePreview(); }));
    }

    return { closePop: close, setPreview: setPreview, ask: ask, closeAsk: function () { if (openAsk) openAsk('cancel'); } };
  }

  EP.ShareUi = { create: create };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.ShareUi;
})();
