/* EP.OpenUi: the panel behind the game's name: a new game, the visitor's own games, the games that come with the page, the examples, and what comes in from
 * outside (a file, a link, text). It owns no game: app.js hands in the lists and the actions. Every name goes in with textContent.
 *   create(env) -> { open, close }
 * env: { button, fileInput, maxBytes, games() -> [{ id, title, mine, now, at (the last change) }], preview() -> title or '', examples() -> Promise<[{ id, title }]> or null, embed,
 *        market: null, or { look() -> Promise of what one has in the Market (my_published.js), open(slug), picture(entry) -> Promise<bytes>, signIn() },
 *        faces() -> Promise<{ id: 576 digits }> (game_faces.js), face(id) -> the picture of an own game or null, startMenu() -> what opens the start menu, or null,
 *        act: { openGame(id), newGame(), example(id), importText(text, name), importRefused(why), paste(), rename(id), copy(id), remove(id) } } */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};
  var U = EP.Ui, h = U.h;

  function create(env) {
    var dlg = null, asked = false;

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
      if (now) { b.setAttribute('aria-current', 'true'); var on = h('span', 'og-now'); on.appendChild(U.icon('check')); on.title = 'It is open'; b.appendChild(on); }
      return b;
    }
    // the picture of a game: a letter until its picture is in
    function face(title) { var f = h('span', 'og-face', String(title).replace(/^The /, '').charAt(0).toUpperCase()); f.setAttribute('aria-hidden', 'true'); return f; }
    function paint(f, digits) {
      var c = h('canvas'), x = c.getContext('2d'), d = x.createImageData(24, 24);
      c.width = c.height = 24;
      for (var i = 0; i < 576; i++) {
        var v = parseInt(digits.charAt(i), 16);
        if (!(v >= 0)) continue;
        for (var k = 0; k < 3; k++) d.data[i * 4 + k] = env.colours[v] >> (16 - 8 * k) & 255;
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

    // Under My games also what one has in the Market. The games of this browser stand there at once; the others come after them when the Market has answered.
    var FIRST = 8;
    function published(my, line, rows, here, body, done) {
      var M = env.market;
      function none() { line.textContent = here ? '' : 'Nothing yet. New game makes the first one.'; line.hidden = !!here; }
      function button(label, fn) { var b = U.btn(label, 'link', fn); line.appendChild(document.createTextNode(' ')); line.appendChild(b); return b; }
      function paintFace(f, c) { if (!c.has_icon && !c.icon_url) return; M.picture(c).then(function (px) { var k = h('canvas'); EP.Publish.drawPicture(k, px); f.textContent = ''; f.appendChild(k); }, function () { /* the letter stays */ }); }
      if (!M) { none(); return; }
      (function look() {
        line.hidden = false; line.textContent = 'Looking in the Market...';
        M.look().then(function (r) {
          if (!line.isConnected) return;
          if (r.state === 'out') {
            if (!r.ways) { none(); return; }
            line.textContent = (here ? '' : 'Nothing in this browser yet. ') + 'Sign in to see the games you have published.';
            button('Sign in', function () { asked = true; M.signIn(); }).dataset.act = 'signin';
            return;
          }
          if (r.state !== 'in') { line.textContent = (r.text || 'The Market does not answer, so games that you have only there are missing here.'); button('Try again', look).dataset.act = 'again'; return; }
          var theirs = {}, more = 0;
          r.rows.forEach(function (g) {
            theirs[g.slug] = true;
            var mine = rows[g.id];
            if (mine) { if (mine.sub) mine.sub.textContent = g.say; if (mine.bare) paintFace(mine.face, g.entry); mine.slug = g.how === 'same' || g.how === 'changed' ? '' : g.slug; return; }
            var w = h('div', 'og-row'), f = face(g.title); paintFace(f, g.entry);
            w.appendChild(row(g.title, { market: g.slug }, function () { M.open(g.slug); }, false, f, g.say));
            if (++more > FIRST) w.classList.add('og-later');
            my.list.appendChild(w);
          });
          Array.prototype.forEach.call(body.querySelectorAll('[data-of]'), function (b) { if (theirs[b.dataset.of]) b.remove(); });      // (played from the Market here: it stands under My games now)
          here += more; none();
          if (more > FIRST + 1) { var all = U.btn('Show all ' + here, 'quiet', function () { my.list.classList.add('is-all'); all.remove(); }); all.classList.add('og-start'); all.dataset.act = 'all'; my.el.appendChild(all); } else my.list.classList.add('is-all');
          done();
        }, function () { line.textContent = 'The Market does not answer, so games that you have only there are missing here.'; button('Try again', look).dataset.act = 'again'; });
      })();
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
        var line = h('p', 'dlg-note og-say'), rows = {}; line.setAttribute('role', 'status');
        mine.forEach(function (g) {
          var r = h('div', 'og-row'), f = face(g.title), px = env.face(g.id);
          if (px && EP.Publish) { var c = h('canvas'); EP.Publish.drawPicture(c, px); f.textContent = ''; f.appendChild(c); }
          var b = row(g.title, { game: g.id }, function () { if (rows[g.id].slug) env.market.open(rows[g.id].slug); else env.act.openGame(g.id); }, g.now, f, when(g.at));
          rows[g.id] = { sub: b.querySelector('.og-sub'), face: f, bare: !px, slug: '' };
          r.appendChild(b);
          var box = h('span', 'og-more'), more = U.iconBtn('more', 'More for ' + g.title), pop = h('div', 'pop menu');
          pop.hidden = true; pop.setAttribute('role', 'group'); pop.setAttribute('aria-label', g.title);
          [['rename', 'Rename', env.act.rename], ['copy', 'Make a copy', env.act.copy], ['delete', 'Delete', env.act.remove]].forEach(function (m) {
            var b = U.btn(m[1], '', act(function () { m[2](g.id); })); b.classList.add('menu-i'); b.dataset.act = m[0]; pop.appendChild(b);
          });
          box.appendChild(more); box.appendChild(pop); r.appendChild(box); U.menu(more, pop);
          my.list.appendChild(r);
        });
        my.el.appendChild(line);
        published(my, line, rows, mine.length, body, function () { filter(); });
      }
      var ready = section(body, 'Games that come with it'), faces = {};
      ready.list.classList.add('og-grid');
      theirs.forEach(function (g) { faces[g.id] = face(g.title); ready.list.appendChild(row(g.title, g.slug ? { game: g.id, of: g.slug } : { game: g.id }, function () { env.act.openGame(g.id); }, g.now, faces[g.id])); });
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
        body.classList.toggle('og-seeks', !!q);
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
      asked = false;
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
    return { open: open, close: close, asked: function () { return asked; } };
  }

  EP.OpenUi = { create: create };
})();
