/* EP.SpriteWall: the Sprites tab. All sprites of the game as pictures with their numbers; a press on one opens the pixel editor (ide_sprite_ui.js) on it, and
 * "New sprite" asks for nothing but a size. Where a sprite stands in the code is found or made here, never asked.
 *   create(env) -> { show(), refresh(), choose() (opens the sizes) }
 * env: { body, ext, openFile(path) (the editor then holds that file), edit(offset) (opens the pixel editor on the sprite there), colours() -> RGBA bytes, readOnly() }
 *   plan(files, entry, w, h) -> { path, at, end, text, sprite } or { error }     pure: the change that puts a new sprite into the game (one undo step) */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});
  var SIZES = [[8, 8], [16, 16], [24, 24], [32, 32]], MORE = [[16, 8], [8, 16], [32, 16], [16, 32]];

  // ---- where a new sprite goes ---------------------------------------------------------------------------------------
  function indent(text, at) { var ls = text.lastIndexOf('\n', at - 1) + 1, m = /^[ \t]*/.exec(text.slice(ls)); return m[0]; }
  function rows(w, h, ind) { var r = '', i; for (i = 0; i < h; i++) r += ind + new Array(w + 1).join('.') + '\n'; return r; }
  function call(w, h, id, ind) { return ind + 'sprite(r"""\n' + rows(w, h, ind + '    ') + ind + '""", ' + id + ');\n'; }
  function lineAfter(text, at) { var n = text.indexOf('\n', at); return n < 0 ? text.length : n + 1; }
  // files: { path: text }, entry: the path of the main file. The sprites of a game are read by one function that runs at the start and after every change of the code;
  // a game that has sprites has it, and the new one goes behind its last sprite. A game without gets one.
  function plan(files, entry, w, h) {
    var S = EP.Sprite, all = [], used = {}, names = Object.keys(files), idx = {};
    names.forEach(function (p) {
      idx[p] = EP.Sym.index(files[p]);
      S.scanAll(files[p], idx[p].toks).forEach(function (b) { all.push({ path: p, block: b, fn: EP.Sym.fnAt(idx[p], b.open) }); });
    });
    var consts = new Map();
    names.forEach(function (p) { idx[p].syms.forEach(function (s) { if (s.kind === 'const') consts.set(s.name, s); }); });
    all.forEach(function (x) { var id = S.resolveId(x.block, { byName: consts }).id; if (id >= 0) used[id] = 1; });
    var id = 0; while (used[id]) id++;
    if (id >= S.MAX_IDS) return { error: 'This game has all 64 sprites a game can have. Draw over one it no longer needs.' };

    // the function with the most sprites, and its last one that is a statement of its own
    var by = {};
    all.forEach(function (x) { if (!x.fn) return; var k = x.path + '\n' + x.fn.name, r = by[k] = by[k] || { n: 0, last: null }; r.n++; var t = files[x.path]; if (/^\s*;/.test(t.slice(x.block.call[1]))) r.last = x; });
    var home = Object.keys(by).map(function (k) { return by[k]; }).filter(function (r) { return r.last; }).sort(function (a, b) { return b.n - a.n; })[0];
    if (home) {
      var t = files[home.last.path], semi = t.indexOf(';', home.last.block.call[1]), at = lineAfter(t, semi), ind = indent(t, home.last.block.call[0]);
      if (!t.slice(semi + 1, at).replace(/\/\/.*$/m, '').trim()) {
        var text = (t.charAt(at - 1) === '\n' ? '' : '\n') + call(w, h, id, ind);
        return { path: home.last.path, at: at, end: at, text: text, sprite: at + text.indexOf('sprite('), id: id };
      }
    }
    return fresh(files, entry, idx, w, h, id);
  }
  // a game without sprites: a function of its own for them, called when the game starts and when its code was changed
  function fresh(files, entry, idx, w, h, id) {
    var taken = {}, start = null, again = null, path = entry;
    Object.keys(files).forEach(function (p) {
      idx[p].syms.forEach(function (s) {
        taken[s.name] = 1;
        if (s.kind !== 'fn' || s.body[0] < 0) return;
        if (!start && s.anns && s.anns.indexOf('@entry') >= 0) { start = { path: p, s: s }; path = p; }
        if (!again && s.anns && s.anns.indexOf('@on_reload') >= 0) again = { path: p, s: s };
      });
    });
    function free(name) { var n = name, i = 2; while (taken[n]) n = name + i++; taken[n] = 1; return n; }
    if (again && again.path !== path) return { error: 'The parts of this game that start it stand in two files. Add one sprite by hand in the code, then New works here.' };
    var t = files[path], load = free('load_sprites'), edits = [], body = 'fn ' + load + '() {\n' + call(w, h, id, '    ') + '}\n\n';
    function first(s) {                               // as the first statement of a function
      var open = t.indexOf('{', s.body[0] - 1) >= 0 && t.charAt(s.body[0]) === '{' ? s.body[0] + 1 : s.body[0], rest = t.slice(open, lineAfter(t, open));
      if (rest.replace(/\/\/.*$/m, '').trim()) return { at: open, text: ' ' + load + '();' };
      return { at: open + rest.length, text: indent(t, s.body[0]) + '    ' + load + '();\n' };
    }
    var where = start ? head(t, start.s) : t.length;
    if (!start) body = (t && t.charAt(t.length - 1) !== '\n' ? '\n' : '') + '\n' + body + '@entry\nfn ' + free('start') + '() -> i64 {\n    ' + load + '();\n    return 1;\n}\n\n';
    if (!again) body += '@on_reload\nfn ' + free('reloaded') + '() {\n    ' + load + '();\n}\n\n';
    edits.push({ at: where, text: body, main: true });
    if (start) edits.push(first(start.s));
    if (again) edits.push(first(again.s));
    edits.sort(function (a, b) { return a.at - b.at; });
    var from = edits[0].at, to = edits[edits.length - 1].at, out = '', at = from, sprite = 0;
    edits.forEach(function (e) { out += t.slice(at, e.at); if (e.main) sprite = from + out.length + e.text.indexOf('sprite('); out += e.text; at = e.at; });
    return { path: path, at: from, end: to, text: out, sprite: sprite, id: id };
  }
  // where the lines of a function begin: its annotations and the comments right above them
  function head(t, s) {
    var at = t.lastIndexOf('\n', s.off) + 1;
    for (;;) {
      var up = at > 1 ? t.lastIndexOf('\n', at - 2) + 1 : 0, line = t.slice(up, at).trim();
      if (at === 0 || !/^(@|\/\/)/.test(line)) return at;
      at = up;
    }
  }

  function create(env) {
    var U = EP.Ui, h = U.h, body = env.body, ext = env.ext, shown = '', timer = 0;

    function list() {
      var S = EP.Sprite, text = ext.ta.value, idx = EP.Sym.indexFor(text), out = [];
      S.scanAll(text, idx.toks).forEach(function (b) { out.push({ path: '', text: text, block: b }); });
      S._x.otherBlocks(idx).forEach(function (o) { out.push({ path: o.path, text: o.text, block: o.block }); });
      return out.map(function (x) {
        var r = S.resolveId(x.block, idx), p = S.parse(x.text.slice(x.block.body[0], x.block.body[1]));
        return { path: x.path, off: x.block.open + 4, id: r.id, name: r.name, g: p.ok ? p : null };
      }).sort(function (a, b) { return (a.id < 0 ? 99 : a.id) - (b.id < 0 ? 99 : b.id); });
    }
    // what the code calls it, in words: S_COIN_A is "coin a" (the letters that all names of a game begin with say nothing)
    function words(name) { return name.toLowerCase().replace(/^(s|sp|spr|sprite|img|gfx)_/, '').replace(/_/g, ' '); }
    function picture(g, rgba) {
      var c = h('canvas', 'sw-pic'), x = c.getContext('2d'), k = Math.max(1, Math.floor(64 / Math.max(g.w, g.h)));
      c.width = g.w; c.height = g.h; c.style.width = g.w * k + 'px'; c.style.height = g.h * k + 'px';
      var d = x.createImageData(g.w, g.h);
      for (var i = 0; i < g.px.length; i++) { var v = g.px[i]; if (v > 15) continue; d.data.set(rgba ? rgba.subarray(v * 4, v * 4 + 3) : [200, 200, 200], i * 4); d.data[i * 4 + 3] = 255; }
      x.putImageData(d, 0, 0);
      return c;
    }
    // the sizes as pictures of their size
    function sizes() {
      var row = h('div', 'sw-sizes');
      SIZES.concat(MORE).forEach(function (s) {
        var b = U.btn(undefined, '', function () { make(s[0], s[1]); }), box = h('span', 'sw-box'), i = h('i');
        b.classList.add('sw-size'); b.dataset.size = s[0] + 'x' + s[1];
        i.style.width = s[0] * 1.5 + 'px'; i.style.height = s[1] * 1.5 + 'px';
        box.appendChild(i); b.appendChild(box); b.appendChild(h('span', '', s[0] + ' x ' + s[1]));
        b.setAttribute('aria-label', 'New sprite, ' + s[0] + ' wide and ' + s[1] + ' high');
        row.appendChild(b);
      });
      return row;
    }
    function render(force) {
      var all = list(), ro = env.readOnly(), pal = env.colours(), sig = JSON.stringify([ro, pal && Array.prototype.slice.call(pal), all.map(function (s) { return [s.path, s.off, s.id, s.name, s.g && [s.g.w, s.g.h, Array.prototype.join.call(s.g.px)]]; })]);
      if (!force && sig === shown) return;
      shown = sig;
      body.textContent = '';
      if (!all.length) {
        var e = h('div', 'empty');
        e.appendChild(U.icon('sprite')); e.appendChild(h('h3', '', 'No sprites yet'));
        e.appendChild(h('p', '', ro ? 'This game draws without them.' : 'A sprite is a small picture the game moves about: a hero, a coin, a door. Pick a size and draw the first one.'));
        if (!ro) e.appendChild(sizes());
        body.appendChild(e);
        return;
      }
      var wall = h('div', 'sw-wall');
      if (!ro) {
        var add = U.btn(undefined, '', function () { chooser.hidden = !chooser.hidden; add.setAttribute('aria-expanded', chooser.hidden ? 'false' : 'true'); if (!chooser.hidden) chooser.querySelector('button').focus(); });
        add.classList.add('sw-new'); add.dataset.act = 'new'; add.setAttribute('aria-expanded', 'false');
        add.appendChild(U.icon('plus')); add.appendChild(h('span', '', 'New sprite'));
        wall.appendChild(add);
      }
      var chooser = h('div', 'sw-choose'); chooser.hidden = true;
      chooser.appendChild(h('p', 'dlg-note', 'How big? (in pixels; the screen is 160 x 144)')); chooser.appendChild(sizes());
      body.appendChild(chooser);
      all.forEach(function (s) {
        var b = U.btn(undefined, '', function () { edit(s); });
        b.classList.add('sw-one'); b.dataset.id = s.id;
        var pic = h('span', 'sw-frame'); if (s.g) pic.appendChild(picture(s.g, pal)); else pic.appendChild(U.icon('warn'));
        b.appendChild(pic);
        var n = h('span', 'sw-n'); n.appendChild(h('b', '', s.id >= 0 ? String(s.id) : '?')); if (s.name) n.appendChild(h('span', '', words(s.name)));
        b.appendChild(n);
        b.setAttribute('aria-label', 'Sprite ' + (s.id >= 0 ? s.id : '') + (s.name ? ', ' + words(s.name) : '') + (s.g ? ', ' + s.g.w + ' by ' + s.g.h : ', cannot be read'));
        b.title = s.g ? s.g.w + ' x ' + s.g.h : 'This one has a mistake in its text. Press to see it.';
        wall.appendChild(b);
      });
      body.appendChild(wall);
    }
    function edit(s) { if (s.path) env.openFile(s.path); env.edit(s.off); }
    function make(w, hh) {
      var files = env.files(), p = plan(files.texts, files.entry, w, hh);
      if (p.error) { U.ask({ title: 'No room for a new sprite', text: p.error, notice: true }); return; }
      if (p.path !== files.active) env.openFile(p.path);
      ext.apply(p.at, p.end, p.text, p.sprite + 8, p.sprite + 8, 'sprite-new');
      env.edit(p.sprite + 12);
    }
    function soon() { clearTimeout(timer); if (env.visible()) timer = setTimeout(function () { render(); }, 120); }
    ext.on('edit', soon); ext.on('buffer', soon);
    return { show: function () { render(); }, refresh: soon, choose: function () { var n = body.querySelector('.sw-new'); if (n && n.getAttribute('aria-expanded') !== 'true') n.click(); } };
  }

  EP.SpriteWall = { create: create, plan: plan };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.SpriteWall;
})();
