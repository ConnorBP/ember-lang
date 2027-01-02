/* EP.Workspace: the tools of the page, one tab each (Code, Sprites, Map, Palette, Music, Saves, Docs, Log), one shown at a time.
 *   panel(node)                     gives a <section class="panel"> what its tool listens to: .open (true, false) and the event 'toggle'
 *   create({ tabs, panels, phone() }) -> { show(name), active(), mark(name, text, label), sync() }
 * tabs: { name: button }, panels: { name: section }. Sprites has no panel of its own: it is the code panel with the pixel editor over it.
 * On a phone the same panels come up as sheets (phone_shell.js); show() hands over to it. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};

  function panel(node) {
    if (Object.prototype.hasOwnProperty.call(node, 'open')) return node;
    Object.defineProperty(node, 'open', {
      configurable: true,
      get: function () { return node.hasAttribute('open'); },
      set: function (on) {
        if (!!on === node.hasAttribute('open')) return;
        node.toggleAttribute('open', !!on);
        node.dispatchEvent(new Event('toggle'));
      }
    });
    return node;
  }

  function create(o) {
    var names = Object.keys(o.tabs), now = 'code', list = o.tabs.code.parentNode;
    Object.keys(o.panels).forEach(function (n) { panel(o.panels[n]); });

    function panelOf(name) { return o.panels[name] || o.panels.code; }
    // the tabs and the panels as `now` says; on a phone the panels belong to its sheets
    function sync() {
      names.forEach(function (n) {
        var on = n === now;
        o.tabs[n].setAttribute('aria-selected', on ? 'true' : 'false');
        o.tabs[n].tabIndex = on ? 0 : -1;
      });
      if (o.phone()) return;
      var shown = panelOf(now);
      Object.keys(o.panels).forEach(function (n) { if (o.panels[n] !== shown) o.panels[n].open = false; });
      shown.open = true;
    }
    function show(name) {
      var ph = o.phone();
      if (ph) { ph.openTool(name); return; }
      if (now === 'sprites' && name !== 'sprites' && o.closeSprites) o.closeSprites();
      now = name;
      sync();
    }
    function mark(name, text, label) {
      var m = o.tabs[name].querySelector('.ws-mark');
      if (!m) return;
      m.hidden = !text; m.textContent = text || '';
      if (label) o.tabs[name].setAttribute('aria-label', label); else o.tabs[name].removeAttribute('aria-label');
    }
    names.forEach(function (n) { o.tabs[n].addEventListener('click', function () { show(n); }); });
    list.addEventListener('keydown', function (e) {
      var at = names.indexOf(names.filter(function (n) { return o.tabs[n] === document.activeElement; })[0]);
      var to = e.key === 'ArrowRight' ? at + 1 : e.key === 'ArrowLeft' ? at - 1 : e.key === 'Home' ? 0 : e.key === 'End' ? names.length - 1 : -2;
      if (at < 0 || to === -2) return;
      e.preventDefault();
      o.tabs[names[(to + names.length) % names.length]].focus();
    });
    sync();
    // followed: a tool that opened or closed by itself (the pixel editor by its chip, its key or its Close button)
    return { show: show, active: function () { return now; }, follow: function (name) { if (now !== name) { now = name; sync(); } }, mark: mark, sync: sync };
  }

  EP.Workspace = { panel: panel, create: create };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.Workspace;
})();
