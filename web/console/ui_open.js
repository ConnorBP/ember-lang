/* EP.OpenUi: the panel behind the game's name: a new game, the visitor's own games, the games that come with the page, the examples, and what comes in from
 * outside (a file, a link, text). It owns no game: app.js hands in the lists and the actions. Every name goes in with textContent.
 *   create(env) -> { open, close }
 * env: { button, fileInput, maxBytes, games() -> [{ id, title, mine, now, at (the last change) }], preview() -> title or '', examples() -> Promise<[{ id, title }]> or null, embed,
 *        faces() -> Promise<{ id: 576 digits }> (game_faces.js), face(id) -> the picture of an own game or null, startMenu() -> what opens the start menu, or null,
 *        act: { openGame(id), newGame(), example(id), importText(text, name), importRefused(why), paste(), rename(id), copy(id), remove(id) } } */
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
    function row(title, attrs, fn, now, face, sub) {
      var b = U.btn(undefined, 'quiet', act(fn)), t = h('span', 'og-t');
      b.classList.add('og-game');
      Object.keys(attrs).forEach(function (k) { b.dataset[k] = attrs[k]; });
      if (face) b.appendChild(face);
      t.appendChild(h('span', 'og-name', title));
      if (sub) t.appendChild(h('span', 'og-sub', sub));
      b.appendChild(t);
      if (now) { b.setAttribute('aria-current', 'true'); b.appendChild(h('span', 'og-now', 'open')); }
      return b;
    }
    // the picture of a game: a letter until its picture is in
    function face(title) { var f = h('span', 'og-face', String(title).replace(/^The /, '').charAt(0).toUpperCase()); f.setAttribute('aria-hidden', 'true'); return f; }
    var COLOURS = '0b0e14151b27212a3a323e534b5a7071819aa5b2c4dde5ee3e13168e1d19d4401cf47b1bffb53dffe38bfff8e74b9bc9';
    function paint(f, digits) {
      var c = h('canvas'), x = c.getContext('2d'), d = x.createImageData(24, 24);
      c.width = c.height = 24;
      for (var i = 0; i < 576; i++) {
        var v = parseInt(digits.charAt(i), 16);
        if (!(v >= 0)) continue;
        for (var k = 0; k < 3; k++) d.data[i * 4 + k] = parseInt(COLOURS.substr(v * 6 + k * 2, 2), 16);
        d.data[i * 4 + 3] = 255;
      }
      x.putImageData(d, 0, 0); f.textContent = ''; f.appendChild(c);
    }
    function when(at) {
      if (!at) return '';
      var s = (Date.now() - at) / 1000, n;
      if (s < 90) return 'changed just now';
      if (s < 5400) { n = Math.round(s / 60); return 'changed ' + n + ' minutes ago'; }
      if (s < 86400) { n = Math.round(s / 3600); return 'changed ' + (n === 1 ? 'an hour' : n + ' hours') + ' ago'; }
      if (s < 86400 * 14) { n = Math.round(s / 86400); return 'changed ' + (n === 1 ? 'yesterday' : n + ' days ago'); }
      return 'changed on ' + new Date(at).toLocaleDateString('en-GB', { day: 'numeric', month: 'long', year: 'numeric' });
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

      var all = env.games(), mine = all.filter(function (g) { return g.mine; }).sort(function (a, b) { return b.at - a.at; }), theirs = all.filter(function (g) { return !g.mine; });
      var shown = env.preview();
      if (shown) { var sh = section(body, 'From a link'); sh.list.appendChild(row(shown, { game: '' }, function () { /* it is open */ }, true)); }
      if (!env.embed) {
        var my = section(body, 'My games');
        if (!mine.length) my.el.appendChild(h('p', 'dlg-note', 'Nothing yet. New game makes the first one.'));
        mine.forEach(function (g) {
          var r = h('div', 'og-row'), f = face(g.title), px = env.face(g.id);
          if (px && EP.Publish) { var c = h('canvas'); EP.Publish.drawPicture(c, px); f.textContent = ''; f.appendChild(c); }
          r.appendChild(row(g.title, { game: g.id }, function () { env.act.openGame(g.id); }, g.now, f, when(g.at)));
          var box = h('span', 'og-more'), more = U.iconBtn('more', 'More for ' + g.title), pop = h('div', 'pop menu');
          pop.hidden = true; pop.setAttribute('role', 'group'); pop.setAttribute('aria-label', g.title);
          [['rename', 'Rename', env.act.rename], ['copy', 'Make a copy', env.act.copy], ['delete', 'Delete', env.act.remove]].forEach(function (m) {
            var b = U.btn(m[1], '', act(function () { m[2](g.id); })); b.classList.add('menu-i'); b.dataset.act = m[0]; pop.appendChild(b);
          });
          box.appendChild(more); box.appendChild(pop); r.appendChild(box); U.menu(more, pop);
          my.list.appendChild(r);
        });
      }
      var ready = section(body, 'Games that come with it'), faces = {};
      ready.list.classList.add('og-grid');
      theirs.forEach(function (g) { faces[g.id] = face(g.title); ready.list.appendChild(row(g.title, { game: g.id }, function () { env.act.openGame(g.id); }, g.now, faces[g.id])); });
      env.faces().then(function (all) { Object.keys(faces).forEach(function (id) { if (all && all[id]) paint(faces[id], all[id]); }); }, function () { /* the letters stay */ });
      var start = env.startMenu();
      if (start) { var sm = U.btn('Go to the start menu of the handheld', 'quiet', act(start)); sm.classList.add('og-start'); sm.dataset.act = 'start'; ready.el.appendChild(sm); }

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
      dlg = U.open({ title: 'Open a game', cls: 'dlg-open-game', build: build, back: env.button, focus: '.og-find', onClose: function () { dlg = null; } });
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
