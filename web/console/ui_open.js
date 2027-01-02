/* EP.OpenUi: the panel behind the game's name: a new game, the visitor's own games, the games that come with the page, the examples, and what comes in from
 * outside (a file, a link, text). It owns no game: app.js hands in the lists and the actions. Every name goes in with textContent.
 *   create(env) -> { open, close }
 * env: { button, fileInput, maxBytes, games() -> [{ id, title, mine, now }], preview() -> title or '', examples() -> Promise<[{ id, title }]> or null, embed,
 *        act: { openGame(id), newGame(), example(id), importText(text, name), importRefused(why), paste(), rename(), remove() } } */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};
  var U = EP.Ui, h = U.h;

  function create(env) {
    var dlg = null;

    function close(why) { if (dlg) dlg.close(why); }
    function act(fn) { return function () { close(); fn(); }; }
    function choice(ico, label, fn) {
      var b = U.btn(undefined, '', act(fn));
      b.appendChild(U.icon(ico)); b.appendChild(h('span', '', label));
      return b;
    }
    function row(title, attrs, fn, now) {
      var b = U.btn(undefined, 'quiet', act(fn));
      b.classList.add('og-game');
      Object.keys(attrs).forEach(function (k) { b.dataset[k] = attrs[k]; });
      b.appendChild(h('span', 'og-t', title));
      if (now) { b.setAttribute('aria-current', 'true'); b.appendChild(h('span', 'og-now', 'open')); }
      return b;
    }
    function section(body, title) {
      var s = h('section', 'og-sec'), list = h('div', 'og-list');
      s.appendChild(h('h3', '', title)); s.appendChild(list); body.appendChild(s);
      return { el: s, list: list };
    }

    function build(body) {
      var acts = h('div', 'og-acts');
      if (!env.embed) {
        var fresh = choice('plus', 'New game', env.act.newGame);
        fresh.classList.add('tb-main'); fresh.dataset.act = 'new';
        acts.appendChild(fresh);
        var file = choice('file', 'Import a file', function () { env.fileInput.value = ''; env.fileInput.click(); }); file.dataset.act = 'file';
        var paste = choice('paste', 'Paste a link or text', env.act.paste); paste.dataset.act = 'paste';
        acts.appendChild(file); acts.appendChild(paste);
        body.appendChild(acts);
      }
      var find = h('input', 'dlg-input og-find');
      find.type = 'search'; find.placeholder = 'Find a game'; find.setAttribute('aria-label', 'Find a game');
      body.appendChild(find);
      var none = h('p', 'dlg-note', 'No game of that name here. The Market may have it.'); none.hidden = true;

      var all = env.games(), mine = all.filter(function (g) { return g.mine; }), theirs = all.filter(function (g) { return !g.mine; });
      var shown = env.preview();
      if (shown) { var sh = section(body, 'From a link'); sh.list.appendChild(row(shown, { game: '' }, function () { /* it is open */ }, true)); }
      if (!env.embed) {
        var my = section(body, 'My games');
        if (!mine.length) my.el.appendChild(h('p', 'dlg-note', 'Nothing yet. New game makes the first one.'));
        mine.forEach(function (g) {
          var r = h('div', 'og-row');
          r.appendChild(row(g.title, { game: g.id }, function () { env.act.openGame(g.id); }, g.now));
          if (g.now) {
            var ren = U.btn('Rename', 'quiet', act(env.act.rename)), del = U.btn('Delete', 'quiet', act(env.act.remove));
            ren.dataset.act = 'rename'; del.dataset.act = 'delete';
            r.appendChild(ren); r.appendChild(del);
          }
          my.list.appendChild(r);
        });
      }
      var ready = section(body, 'Games that come with it');
      ready.list.classList.add('og-grid');
      theirs.forEach(function (g) { ready.list.appendChild(row(g.title, { game: g.id }, function () { env.act.openGame(g.id); }, g.now)); });

      var wait = env.embed ? null : env.examples();
      if (wait) {
        var ex = section(body, 'Examples');
        ex.list.classList.add('og-grid');
        var said = h('p', 'dlg-note', 'Small programs from the docs. Opening one makes a copy that is yours.');
        ex.el.insertBefore(said, ex.list);
        wait.then(function (list) {
          list.forEach(function (e) { ex.list.appendChild(row(e.title, { example: e.id }, function () { env.act.example(e.id); })); });
          filter();
        }, function () { said.textContent = 'The examples could not be loaded. Are you online? Close this and open it again to try once more.'; });
      }
      body.appendChild(none);

      function filter() {
        var q = find.value.trim().toLowerCase(), any = false;
        Array.prototype.forEach.call(body.querySelectorAll('.og-sec'), function (s) {
          var n = 0;
          Array.prototype.forEach.call(s.querySelectorAll('.og-game'), function (b) {
            var hit = !q || b.textContent.toLowerCase().indexOf(q) >= 0;
            (b.closest('.og-row') || b).hidden = !hit;
            if (hit) n++;
          });
          s.hidden = !!q && !n;
          any = any || n > 0;
        });
        none.hidden = !q || any;
      }
      find.addEventListener('input', filter);
      find.addEventListener('keydown', function (e) {
        if (e.key !== 'Enter' || !find.value.trim()) return;
        var first = Array.prototype.filter.call(body.querySelectorAll('.og-game'), function (b) { return b.getClientRects().length > 0; })[0];
        if (first) first.click();
      });
    }
    function open() {
      dlg = U.open({ title: 'Open a game', cls: 'dlg-open-game', build: build, back: env.button, focus: '[aria-current=true]', onClose: function () { dlg = null; } });
      var now = dlg.body.querySelector('[aria-current=true]');
      if (now) now.scrollIntoView({ block: 'center' });
    }
    env.button.addEventListener('click', open);

    // ---- a file that was picked ----
    env.fileInput.addEventListener('change', function () {
      var f = env.fileInput.files && env.fileInput.files[0];
      if (!f) return;
      if (f.size > env.maxBytes) { env.act.importRefused('That file is too big to be a game: it is ' + Math.round(f.size / 1024) + ' KB, and a game file is at most ' + Math.round(env.maxBytes / 1024) + ' KB.'); return; }
      var got = function (text) { env.act.importText(text, f.name); }, bad = function () { env.act.importRefused('That file could not be read. Is it still where it was? Choose it once more.'); };
      if (f.text) f.text().then(got, bad);
      else { var r = new FileReader(); r.onload = function () { got(String(r.result)); }; r.onerror = bad; r.readAsText(f); }
    });
    return { open: open, close: close };
  }

  EP.OpenUi = { create: create };
})();
