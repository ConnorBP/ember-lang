/* EP.FilesUi: the tab strip and the file list of a multi-file cart. It owns no cart state: the page hands in a model and hooks,
 * so the same component can sit above the desktop editor or inside a phone editor sheet.
 *   create(host, hooks) -> { render(model), openList(), closeList(), listOpen(), dock(node), undock() }
 * dock(node) moves the file list out of the strip into `node` (the phone's Files sheet), where it stays open until undock().
 *   model = { files: [{ path, entry, imported, errors, trap, changed, recovered }], tabs: [path], active }
 *   hooks = { select(path), close(path), check(name, from) -> '' | message, create(name), importers(path) -> [{ path, count }],
 *             rename(from, to, updateImports), remove(path), duplicate(path) }
 * Every file name goes in with textContent. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});

  function el(tag, cls, text) {
    var e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
  }
  function button(cls, text, label, fn) {
    var b = el('button', cls, text);
    b.type = 'button';
    if (label) b.setAttribute('aria-label', label);
    b.addEventListener('click', fn);
    return b;
  }

  function create(host, hooks) {
    var model = { files: [], tabs: [], active: '' }, shown = '', shownActive = '';
    var mode = null;                       // null | { kind: 'new' } | { kind: 'rename', path } | { kind: 'delete', path } | { kind: 'offer', from, to, importers }
    var message = '';
    var strip = el('div', 'file-tabs');
    var scroll = el('div', 'ft-scroll');
    scroll.setAttribute('role', 'tablist');
    scroll.setAttribute('aria-label', 'Open files');
    var filesBtn = button('tb-btn ft-files', 'Files', null, function () { if (list.hidden) openList(); else closeList(true); });
    filesBtn.setAttribute('aria-haspopup', 'true');
    filesBtn.setAttribute('aria-expanded', 'false');
    var list = el('div', 'pop ft-list');
    list.hidden = true;
    list.setAttribute('role', 'group');
    list.setAttribute('aria-label', 'Files of this cart');
    var docked = null;
    var wrap = el('span', 'ft-files-wrap');
    wrap.appendChild(filesBtn); wrap.appendChild(list);
    strip.appendChild(scroll); strip.appendChild(wrap);
    host.appendChild(strip);

    function inside(node) { return wrap.contains(node) || (!!docked && docked.contains(node)); }
    function fileOf(path) { return model.files.filter(function (f) { return f.path === path; })[0]; }

    function revealTab(tab) {
      if (tab.offsetLeft < scroll.scrollLeft) scroll.scrollLeft = tab.offsetLeft;
      else if (tab.offsetLeft + tab.offsetWidth > scroll.scrollLeft + scroll.clientWidth) scroll.scrollLeft = tab.offsetLeft + tab.offsetWidth - scroll.clientWidth;
    }
    function renderTabs() {
      scroll.textContent = '';
      var activeTab = null;
      model.tabs.forEach(function (path) {
        var f = fileOf(path);
        if (!f) return;
        var on = path === model.active;
        var tab = el('span', 'ft-tab' + (on ? ' active' : '') + (f.imported ? '' : ' unused'));
        var b = el('button', 'ft-name');
        b.type = 'button';
        b.setAttribute('role', 'tab');
        b.setAttribute('aria-selected', on ? 'true' : 'false');
        b.tabIndex = on ? 0 : -1;
        b.appendChild(el('span', 'ft-label', path));
        if (f.changed) { var d = el('span', 'ft-dot'); d.title = 'changed from the original'; b.appendChild(d); }
        if (f.errors > 0) { var n = el('span', 'ft-err', String(f.errors)); n.title = f.errors + (f.errors === 1 ? ' error' : ' errors') + ' in ' + path; b.appendChild(n); }
        else if (f.trap) { var t = el('span', 'ft-err ft-trap', '!'); t.title = 'the running build stopped in ' + path; b.appendChild(t); }
        b.addEventListener('click', function () { hooks.select(path); });
        tab.appendChild(b);
        if (on && !f.entry && model.tabs.length > 1) tab.appendChild(button('ft-close', 'x', 'Close ' + path, function () { hooks.close(path); }));
        scroll.appendChild(tab);
        if (on) activeTab = tab;
      });
      if (activeTab && model.active !== shownActive) revealTab(activeTab);   // only the strip's own scroller moves, and only for a new active tab
      shownActive = model.active;
      var total = model.files.reduce(function (s, f) { return s + (f.errors > 0 ? f.errors : 0); }, 0);
      filesBtn.textContent = 'Files (' + model.files.length + ')' + (total > 0 ? ' !' : '');
    }

    function nameInput(initial, go, cancel) {
      var row = el('div', 'ft-edit');
      var inp = el('input', 'ft-input');
      inp.type = 'text'; inp.value = initial; inp.spellcheck = false;
      inp.setAttribute('autocomplete', 'off'); inp.setAttribute('autocapitalize', 'none');
      inp.setAttribute('aria-label', 'File name');
      inp.addEventListener('keydown', function (e) {
        if (e.key === 'Enter') { e.preventDefault(); go(inp.value); }
        else if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); cancel(); }
      });
      row.appendChild(inp);
      row.appendChild(button('tb-btn', 'OK', null, function () { go(inp.value); }));
      row.appendChild(button('tb-btn', 'Cancel', null, cancel));
      return { row: row, input: inp };
    }

    function normalise(raw) {
      var n = String(raw).trim();
      return /\.[^.]*$/.test(n) ? n : n + '.ember';
    }
    function endMode() { mode = null; message = ''; renderList(); }
    function fail(m) { message = m; renderList(); }

    function renderList() {
      var focusInput = null, focusCancel = null;
      list.textContent = '';
      model.files.forEach(function (f) {
        var row = el('div', 'ft-row' + (f.imported ? '' : ' unused'));
        var name = button('ft-pick', f.path, null, function () { closeList(false); hooks.select(f.path); });
        row.appendChild(name);
        var tags = el('span', 'ft-tags');
        if (f.entry) tags.appendChild(el('span', 'ft-tag', 'entry'));
        else if (!f.imported) tags.appendChild(el('span', 'ft-tag', 'not imported'));
        if (f.recovered) tags.appendChild(el('span', 'ft-tag', 'recovered'));
        if (f.errors > 0) tags.appendChild(el('span', 'ft-tag ft-tag-err', f.errors + (f.errors === 1 ? ' error' : ' errors')));
        row.appendChild(tags);
        var acts = el('span', 'ft-acts');
        if (!f.entry) acts.appendChild(button('ft-act', 'Rename', 'Rename ' + f.path, function () { mode = { kind: 'rename', path: f.path }; message = ''; renderList(); }));
        acts.appendChild(button('ft-act', 'Duplicate', 'Duplicate ' + f.path, function () { hooks.duplicate(f.path); }));
        if (!f.entry) acts.appendChild(button('ft-act', 'Delete', 'Delete ' + f.path, function () { mode = { kind: 'delete', path: f.path }; message = ''; renderList(); }));
        row.appendChild(acts);
        list.appendChild(row);
        if (mode && mode.path === f.path && mode.kind === 'rename') {
          var re = nameInput(f.path, function (v) {
            var to = normalise(v), bad = hooks.check(to, f.path);
            if (bad) { fail(bad); return; }
            if (to === f.path) { endMode(); return; }
            var who = hooks.importers(f.path);
            if (who.length) { mode = { kind: 'offer', from: f.path, to: to, importers: who }; message = ''; renderList(); }
            else { hooks.rename(f.path, to, false); endMode(); }
          }, endMode);
          list.appendChild(re.row); focusInput = re.input;
        } else if (mode && mode.path === f.path && mode.kind === 'delete') {
          var del = el('div', 'ft-ask');
          del.appendChild(el('p', null, 'Delete ' + f.path + '? Its text is removed from this browser and cannot be brought back.'));
          var da = el('div', 'pop-actions');
          focusCancel = button('tb-btn', 'Cancel', null, endMode);
          da.appendChild(focusCancel);
          da.appendChild(button('tb-btn tb-danger', 'Delete', null, function () { var p = f.path; mode = null; message = ''; hooks.remove(p); }));
          del.appendChild(da);
          list.appendChild(del);
        } else if (mode && mode.kind === 'offer' && mode.from === f.path) {
          var o = mode, count = o.importers.reduce(function (s, i) { return s + i.count; }, 0);
          var ask = el('div', 'ft-ask');
          ask.appendChild(el('p', null, 'Rename ' + o.from + ' to ' + o.to + '. ' + count + (count === 1 ? ' import line in ' : ' import lines in ') +
            o.importers.map(function (i) { return i.path; }).join(', ') + ' name it. Update them too?'));
          var oa = el('div', 'pop-actions');
          focusCancel = button('tb-btn', 'Cancel', null, endMode);
          oa.appendChild(focusCancel);
          oa.appendChild(button('tb-btn', 'Leave them', null, function () { mode = null; hooks.rename(o.from, o.to, false); renderList(); }));
          oa.appendChild(button('tb-btn tb-danger', 'Update', null, function () { mode = null; hooks.rename(o.from, o.to, true); renderList(); }));
          ask.appendChild(oa);
          list.appendChild(ask);
        }
      });
      if (mode && mode.kind === 'new') {
        var ne = nameInput('', function (v) {
          var name = normalise(v), bad = hooks.check(name, '');
          if (bad) { fail(bad); return; }
          mode = null; message = ''; hooks.create(name); renderList();
        }, endMode);
        list.appendChild(ne.row); focusInput = ne.input;
      } else if (!mode) {
        list.appendChild(button('tb-btn ft-new', 'New file', null, function () { mode = { kind: 'new' }; message = ''; renderList(); }));
      }
      if (message) { var m = el('p', 'ft-msg', message); m.setAttribute('role', 'alert'); list.appendChild(m); }
      if (focusInput) { focusInput.focus(); focusInput.select(); }
      else if (focusCancel) focusCancel.focus();
    }

    function openList() {
      if (docked) return;
      mode = null; message = '';
      list.hidden = false; filesBtn.setAttribute('aria-expanded', 'true');
      renderList();
      var first = list.querySelector('.ft-pick');
      if (first) first.focus();
    }
    function closeList(focus) {
      if (list.hidden || docked) return;
      list.hidden = true; filesBtn.setAttribute('aria-expanded', 'false'); mode = null; message = '';
      if (focus) filesBtn.focus();
    }
    wrap.addEventListener('keydown', function (e) { if (e.key === 'Escape' && !list.hidden) { e.stopPropagation(); closeList(true); } });
    wrap.addEventListener('focusout', function (e) {
      var to = e.relatedTarget;
      if (to && !inside(to)) closeList(false);
    });
    document.addEventListener('pointerdown', function (e) { if (!list.hidden && !inside(e.target)) closeList(false); });
    if (window.ResizeObserver) {                                            // a strip that was out of the layout (one file on a phone) shows its active tab once it is back
      var shownWidth = 0;
      new ResizeObserver(function () {
        var w = scroll.clientWidth, back = shownWidth === 0 && w > 0;
        shownWidth = w;
        var on = back && scroll.querySelector('.ft-tab.active');
        if (on) revealTab(on);
      }).observe(scroll);
    }

    // A compile that ends while a tab or a row is being pressed (an error count, the dot of a changed file) would draw them anew between the press and its
    // release, and the browser gives no click then: what comes meanwhile is drawn once the click has its target.
    var held = false, waiting = null, letGo = 0;
    function release() { clearTimeout(letGo); letGo = 0; held = false; if (waiting) setTimeout(function () { var m = waiting; waiting = null; if (m) api.render(m); }, 0); }
    [strip, list].forEach(function (n) { n.addEventListener('pointerdown', function (e) { if (e.button > 0) return; clearTimeout(letGo); held = true; }, true); });   // (a right button's menu can take the release)
    window.addEventListener('click', function () { if (held) release(); }, true);
    window.addEventListener('pointercancel', function () { if (held) release(); }, true);
    window.addEventListener('pointerup', function () { if (held) { clearTimeout(letGo); letGo = setTimeout(release, 400); } }, true);   // a finger that moved off gives no click

    var api = {
      render: function (m) {
        if (held) { waiting = m; return; }
        waiting = null;
        var sig = JSON.stringify(m);
        if (sig === shown) return;                                          // a compile that changed nothing here rebuilds no DOM
        shown = sig; model = m; renderTabs();
        if (!list.hidden && !(mode && (mode.kind === 'new' || mode.kind === 'rename'))) renderList();
      },
      openList: openList, closeList: closeList, listOpen: function () { return !list.hidden; },
      dock: function (node) {
        closeList(false);
        docked = node; node.appendChild(list); list.classList.add('ft-docked'); list.hidden = false; renderList();
      },
      undock: function () {
        if (!docked) return;
        docked = null; mode = null; message = ''; list.classList.remove('ft-docked'); list.hidden = true; wrap.appendChild(list);
      }
    };
    return api;
  }

  EP.FilesUi = { create: create };
})();
