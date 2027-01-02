/* EP.Palette: the cart's own 16 colours in the editor (docs/planning/plan_CART_PALETTES.md section 4).
 *
 * Two parts. EP.Palette.pure is the core and runs anywhere (console/tests/palette_test.cjs): it finds the text of a
 * palette(r"""...""") call in a cart, gives the span of every colour in it, changes ONE colour by replacing its six hex
 * digits only (a glow mark `*n`, a `:NAME`, the spacing and every other line stay byte for byte), makes the text for a cart
 * that has none, and judges the colours (two that can hardly be told apart, also to a colour-blind player; the pen on the
 * background). EP.Palette.mount(root, ext, host) is the lazy panel: it builds its DOM with textContent only, writes each
 * finished change with exactly one ext.apply(...) call (one undo step, the usual hot swap runs), and never touches the
 * text while nobody changes a colour. Classic script, ASCII only, nothing runs at load time. */
(function () {
  'use strict';
  var win = window;
  var EP = (win.EP = win.EP || {});

  // ---- the text --------------------------------------------------------------------------------------------------------
  var TOKEN = /^(#?)([0-9a-fA-F]{6})(\*[0-6])?(:[A-Z][A-Z0-9_]{0,9})?$/;

  // The body of one string literal that starts at src[at] (r"""..""", r"..", """..""" or ".."), or null.
  function literalAt(src, at) {
    var m = /^(r?)("""|")/.exec(src.slice(at, at + 4));
    if (!m) return null;
    var open = at + m[0].length, close = src.indexOf(m[2], open);
    if (close < 0) return null;
    return { start: open, end: close };
  }

  // Splits a palette body into its tokens with their offsets; null unless it is exactly 16 colours.
  function tokensOf(src, from, to) {
    var out = [], re = /\S+/g, body = src.slice(from, to), m;
    while ((m = re.exec(body))) {
      var t = TOKEN.exec(m[0]);
      if (!t) return null;
      var at = from + m.index, hexAt = at + t[1].length;
      out.push({ start: at, end: at + m[0].length, hexStart: hexAt, hexEnd: hexAt + 6, hex: t[2], glow: t[3] ? +t[3].slice(1) : -1, name: t[4] ? t[4].slice(1) : '' });
    }
    return out.length === 16 ? out : null;
  }

  // The first palette( call of the text whose literal is 16 colours: { call, start, end, tokens, fn } or null. `fn` is the name
  // of the function the call stands in ('' at the top level), found by a plain scan for the line of the nearest `fn`.
  function find(src) {
    src = String(src || '');
    var re = /(^|[^A-Za-z0-9_])palette\s*\(\s*/g, m, code = null;
    while ((m = re.exec(src))) {
      var at = m.index + m[0].length, lit = literalAt(src, at);
      if (!lit) continue;
      var toks = tokensOf(src, lit.start, lit.end);
      if (!toks) continue;
      if (code === null) code = mask(src);
      if (code.charCodeAt(m.index + m[1].length) !== 112) continue;       // the word stands in a comment or in a text: not a call
      var before = code.slice(0, m.index + m[1].length), fm = null, rf = /(^|\n)[ \t]*(?:@\w+\s+)*fn\s+([A-Za-z_]\w*)/g, x;
      while ((x = rf.exec(before))) fm = x[2];
      return { call: m.index + m[1].length, start: lit.start, end: lit.end, tokens: toks, fn: fm || '' };
    }
    return null;
  }

  function hex6(v) { v = Math.max(0, Math.min(0xffffff, v | 0)); return ('000000' + v.toString(16)).slice(-6); }
  function parseHex(s) { s = String(s || '').trim().replace(/^#/, ''); return /^[0-9a-fA-F]{6}$/.test(s) ? s.toLowerCase() : null; }

  // The edit that gives colour `i` the value `hex` (six hex digits): replaces the six digits of that token, nothing else. The
  // case of the digits follows the token's own (upper when it has an upper-case letter). Null when nothing changes.
  function setColour(src, found, i, hex) {
    var t = found && found.tokens[i], h = parseHex(hex);
    if (!t || !h) return null;
    h = /[A-F]/.test(t.hex) ? h.toUpperCase() : h;
    if (h === t.hex) return null;
    return { from: t.hexStart, to: t.hexEnd, text: h };
  }

  // The smallest single edit that turns text a into text b: { from, to, text } on a, or null when they are the same.
  function minimalEdit(a, b) {
    if (a === b) return null;
    var p = 0, n = Math.min(a.length, b.length);
    while (p < n && a.charCodeAt(p) === b.charCodeAt(p)) p++;
    var s = 0;
    while (s < n - p && a.charCodeAt(a.length - 1 - s) === b.charCodeAt(b.length - 1 - s)) s++;
    return { from: p, to: a.length - s, text: b.slice(p, b.length - s) };
  }

  // ---- a palette for a cart that has none --------------------------------------------------------------------------------
  // rgb: 16 numbers 0xRRGGBB, names: 16 names (capital letter, then up to 9 capitals, digits or _). The console's six lights
  // (slots 9 to 14) carry *1 to *6, so the game looks as it did.
  function nameOk(n) { return /^[A-Z][A-Z0-9_]{0,9}$/.test(n); }
  function defaultBody(rgb, names, indent) {
    var rows = [];
    for (var r = 0; r < 4; r++) {
      var row = [];
      for (var c = 0; c < 4; c++) {
        var i = r * 4 + c, nm = names && nameOk(names[i]) ? names[i] : 'C' + i;
        row.push(hex6(rgb[i]) + (i >= 9 && i <= 14 ? '*' + (i - 8) : '') + ':' + nm);
      }
      rows.push(indent + row.join('  '));
    }
    return rows.join('\n');
  }

  // The text with every comment and every string blanked (ide_lex.js, which every page loads first).
  function mask(src) { return EP.Lex.mask(src); }
  // an annotation that stands in the code at the start of a line, and the function it marks: index 2 is the opening `{` and all before it
  function annotated(masked, word) {
    var m = new RegExp('(^|\\n)([ \\t]*@' + word + '\\b[^{;]{0,400}?\\bfn\\s+[A-Za-z_]\\w*\\s*\\([^)]{0,2000}\\)[^{;]{0,200}\\{)').exec(masked);
    return m ? { at: m.index + m[1].length, bodyAt: m.index + m[0].length } : null;
  }

  // The text of a cart with a palette added: a `fn load_palette()` before the @entry function, called first in @entry and in
  // @on_reload (so the hot swap shows a change). A cart that has no @entry (a short example with @on_tick only) gets one, and an
  // @on_reload when it has none. Only annotations in the code count: `@entry` in a comment is a word. { text } or { error }.
  function addTo(src, rgb, names) {
    src = String(src || '');
    if (find(src)) return { error: 'This game already has a palette.' };
    var code = mask(src);
    if (/\bfn\s+load_palette\b/.test(code)) return { error: 'The game has a function called load_palette already: give its palette text 16 colours or rename it.' };
    var e = annotated(code, 'entry'), r = annotated(code, 'on_reload'), tick = /(^|\n)[ \t]*@on_tick\b/.exec(code);
    if (!e && !tick) return { error: 'The game has no @entry and no @on_tick function to set a palette beside (is this the main file?).' };
    var body = defaultBody(rgb, names, '        ');
    var fnText = 'fn load_palette() {\n    palette(r"""\n' + body + '\n    """);\n}\n\n';
    var call = '\n    load_palette();', edits = [];
    if (e) {
      edits.push({ at: e.at, text: fnText }, { at: e.bodyAt, text: call });
      if (r) edits.push({ at: r.bodyAt, text: call });
    } else {
      if (/\bfn\s+palette_(boot|reloaded)\b/.test(code)) return { error: 'The game has a function called palette_boot or palette_reloaded already: rename it.' };
      var at = tick.index + tick[1].length;
      fnText += '@entry\nfn palette_boot() -> i64 {\n    load_palette();\n    return 1;\n}\n\n';
      if (r) edits.push({ at: r.bodyAt, text: call });
      else fnText += '@on_reload\nfn palette_reloaded() {\n    load_palette();\n}\n\n';
      edits.push({ at: at, text: fnText });
    }
    var out = src;
    edits.sort(function (x, y) { return y.at - x.at; });
    edits.forEach(function (d) { out = out.slice(0, d.at) + d.text + out.slice(d.at); });
    return { text: out };
  }

  // A cart that sets its palette only in @entry shows a changed colour after Reset only. This adds the @on_reload that calls the palette's function at every
  // hot swap, right before the function marked @entry. { text }, or null when it cannot be done plainly: an @on_reload is there, no @entry is, the palette
  // stands in a function that takes something, or in the @entry function itself.
  function addReload(src) {
    src = String(src || '');
    var f = find(src), code = mask(src), e = annotated(code, 'entry');
    if (!f || !f.fn || !e || /(^|\n)[ \t]*@on_reload\b/.test(code) || /\bfn\s+palette_reloaded\b/.test(code)) return null;
    if (!new RegExp('\\bfn\\s+' + f.fn + '\\s*\\(\\s*\\)').test(code) || new RegExp('\\bfn\\s+' + f.fn + '\\b').test(code.slice(e.at, e.bodyAt))) return null;
    return { text: src.slice(0, e.at) + '@on_reload\nfn palette_reloaded() {\n    ' + f.fn + '();\n}\n\n' + src.slice(e.at) };
  }

  // ---- judging colours ---------------------------------------------------------------------------------------------------
  function srgb(c) { c /= 255; return c <= 0.04045 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4); }
  function lin(rgb) { return [srgb((rgb >> 16) & 255), srgb((rgb >> 8) & 255), srgb(rgb & 255)]; }
  function lab(l) {       // linear sRGB -> CIE Lab (D65)
    var x = (0.4124564 * l[0] + 0.3575761 * l[1] + 0.1804375 * l[2]) / 0.95047, y = 0.2126729 * l[0] + 0.7151522 * l[1] + 0.0721750 * l[2],
      z = (0.0193339 * l[0] + 0.1191920 * l[1] + 0.9503041 * l[2]) / 1.08883;
    var f = function (t) { return t > 0.008856 ? Math.cbrt(t) : 7.787 * t + 16 / 116; };
    var fx = f(x), fy = f(y), fz = f(z);
    return [116 * fy - 16, 500 * (fx - fy), 200 * (fy - fz)];
  }
  function dE(a, b) { return Math.sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2])); }
  // colour-blind views (Machado et al. 2009, severity 1.0, on linear sRGB)
  var SIM = {
    'red-blind': [[0.152286, 1.052583, -0.204868], [0.114503, 0.786281, 0.099216], [-0.003882, -0.048116, 1.051998]],
    'green-blind': [[0.367322, 0.860646, -0.227968], [0.280085, 0.672501, 0.047413], [-0.011820, 0.042940, 0.968881]],
    'blue-blind': [[1.255528, -0.076749, -0.178779], [-0.078411, 0.930809, 0.147602], [0.004733, 0.691367, 0.303900]]
  };
  function simulate(l, m) {
    return [0, 1, 2].map(function (r) { var v = m[r][0] * l[0] + m[r][1] * l[1] + m[r][2] * l[2]; return Math.max(0, Math.min(1, v)); });
  }
  function luminance(l) { return 0.2126 * l[0] + 0.7152 * l[1] + 0.0722 * l[2]; }
  function contrast(a, b) { var x = luminance(lin(a)), y = luminance(lin(b)); return (Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05); }

  var SAME = 12, SAME_CB = 8;
  // rgb: 16 numbers. -> [{ kind: 'same' | 'cb' | 'pen', a, b, how, text }]: colours (slots) that can hardly be told apart, those that
  // can for most players but not for a colour-blind one, and the pen (slot 7) on the background (slot 0) under 4.5:1.
  // own (optional): the console's own 16 colours. Two slots that still hold what the console gave them are not the author's doing (its dark colours 0 to 4
  // are steps of one shade, made to lie close together), so nothing is said of such a pair; change one of the two and it is judged.
  function judge(rgb, own) {
    var out = [], n = rgb.length, labs = [], i, j;
    for (i = 0; i < n; i++) labs.push(lab(lin(rgb[i])));
    var views = Object.keys(SIM).map(function (k) { return { how: k, labs: rgb.map(function (c) { return lab(simulate(lin(c), SIM[k])); }) }; });
    for (i = 0; i < n; i++) {
      for (j = i + 1; j < n; j++) {
        if (own && rgb[i] === own[i] && rgb[j] === own[j]) continue;
        var d = dE(labs[i], labs[j]);
        if (d < SAME) { out.push({ kind: 'same', a: i, b: j, how: '', text: 'colours ' + i + ' and ' + j + ' look almost the same' }); continue; }
        for (var v = 0; v < views.length; v++) {
          if (dE(views[v].labs[i], views[v].labs[j]) < SAME_CB) { out.push({ kind: 'cb', a: i, b: j, how: views[v].how, text: 'colours ' + i + ' and ' + j + ' look almost the same to a ' + views[v].how + ' player' }); break; }
        }
      }
    }
    if (n >= 8) {
      var c = contrast(rgb[7], rgb[0]);
      if (c < 4.5) out.push({ kind: 'pen', a: 7, b: 0, how: '', text: 'colour 7 (the pen) on colour 0 is hard to read (' + c.toFixed(1) + ' to 1; 4.5 is the aim)' });
    }
    return out;
  }

  var pure = { find: find, mask: mask, setColour: setColour, minimalEdit: minimalEdit, addTo: addTo, addReload: addReload, defaultBody: defaultBody, judge: judge, parseHex: parseHex, hex6: hex6,
    contrast: contrast, nameOk: nameOk, SAME: SAME, SAME_CB: SAME_CB };

  // ---- the panel -------------------------------------------------------------------------------------------------------
  // host: { text() -> the active file's text, path(), palette() -> { rgba, names, own }, consoleColours() -> { rgb, names },
  //         otherFiles() -> [{ path, text }], openFile(path, then), reset(), log(m), readOnly() }
  function mount(root, ext, host) {
    var doc = root.ownerDocument;
    var st = { found: null, where: '', rows: [], writing: false, timer: 0, note: '' };
    function el(tag, cls, parent, text) { var e = doc.createElement(tag); if (cls) e.className = cls; if (text !== undefined) e.textContent = text; if (parent) parent.appendChild(e); return e; }
    root.textContent = '';
    root.classList.add('pl');
    var head = el('p', 'pl-status', root); head.setAttribute('role', 'status');
    var list = el('ul', 'pl-list', root); list.setAttribute('aria-label', 'The 16 colours of the game');
    var warns = el('ul', 'pl-warn', root); warns.setAttribute('aria-label', 'Colours that are hard to tell apart');
    var acts = el('div', 'pl-acts', root);
    var addBtn = el('button', 'tb-btn tb-main pl-add', acts, 'Give it its own colours'); addBtn.type = 'button'; addBtn.hidden = true;
    var resetBtn = el('button', 'tb-btn pl-reset', acts, 'Reset the game to see it'); resetBtn.type = 'button'; resetBtn.hidden = true;
    var liveBtn = el('button', 'tb-btn pl-live', acts, 'Show changes at once'); liveBtn.type = 'button'; liveBtn.hidden = true;
    liveBtn.title = 'adds a function marked @on_reload that sets the palette after every change; Undo removes it';
    var other = el('button', 'tb-btn pl-open', acts, 'Open the file'); other.type = 'button'; other.hidden = true;

    function rgbOf(tok) { return parseInt(tok.hex, 16); }
    function cssOf(tok) { return '#' + tok.hex.toLowerCase(); }

    function locate() {
      var t = host.text(), f = find(t);
      if (f) { st.found = f; st.where = ''; return; }
      st.found = null; st.where = '';
      var o = host.otherFiles ? host.otherFiles() : [];
      for (var i = 0; i < o.length; i++) { if (find(o[i].text)) { st.where = o[i].path; return; } }
    }

    function makeRow(i) {
      var li = el('li', 'pl-row', list), r = { li: li, shown: '' };
      el('span', 'pl-i', li, String(i));
      r.pick = el('input', 'pl-pick', li); r.pick.type = 'color';
      r.hx = el('input', 'pl-hex', li); r.hx.type = 'text'; r.hx.maxLength = 7; r.hx.spellcheck = false;
      var tag = el('span', 'pl-tag', li);
      r.name = el('span', 'pl-name', tag);
      r.glow = el('span', 'pl-glow', tag); r.glow.title = 'a light: the screen glows round it';
      // a colour is written when it is finished: the picker's change (closing it), Enter or leaving the hex field. Never on each input.
      r.pick.addEventListener('change', function () { commit(i, r.pick.value, r.hx); });
      r.hx.addEventListener('change', function () { commit(i, r.hx.value, r.hx); });
      r.hx.addEventListener('keydown', function (e) {
        if (e.key === 'Enter') { e.preventDefault(); commit(i, r.hx.value, r.hx); }
        if (r.hx.value.toLowerCase() === r.shown) e.ofTheGame = true;              // nothing typed here: Ctrl+Z takes back the last change of the game (app.js)
      });
      return r;
    }
    function fillRow(r, i, tok, ro) {
      var hex = tok.hex.toLowerCase(), called = 'Colour ' + i + (tok.name ? ' ' + tok.name : '');
      r.pick.value = cssOf(tok); r.pick.disabled = ro; r.pick.setAttribute('aria-label', called + ' picker');
      if (!(doc.activeElement === r.hx && r.hx.value !== r.shown && hex === r.shown)) r.hx.value = hex;     // digits being typed stay while other text changes
      r.shown = hex;
      r.hx.disabled = ro; r.hx.setAttribute('aria-label', called + ' hex digits');
      r.name.textContent = tok.name || 'colour ' + i;
      r.glow.hidden = !(tok.glow >= 0); r.glow.textContent = tok.glow >= 0 ? 'glow ' + tok.glow : '';
    }

    function render() {
      locate();
      warns.textContent = '';
      addBtn.hidden = true; other.hidden = true; resetBtn.hidden = true;
      root.classList.toggle('pl-none', !st.found);
      var ro = host.readOnly && host.readOnly();
      if (!st.found) {
        list.textContent = ''; st.rows = [];
        if (st.where) {
          head.textContent = 'The palette is in ' + st.where + '. Open that file to change its colours.';
          other.hidden = false; other.textContent = 'Open ' + st.where;
        } else {
          head.textContent = 'This game uses the 16 colours of the console. Give it colours of its own, and you can change every one of them here.';
          addBtn.hidden = !!ro;
        }
        return;
      }
      head.textContent = (ro ? 'Read only. ' : '') + 'Pick a colour or type six hex digits; the game shows it at once. Each change is one Undo step.';
      // The rows stay while the panel shows a palette: they are filled again, never made anew. A typed colour is written when its field is left, and the
      // field is left by the press on the next control: rows made anew at that moment took that control away between the press and its release.
      while (st.rows.length > st.found.tokens.length) st.rows.pop().li.remove();
      while (st.rows.length < st.found.tokens.length) st.rows.push(makeRow(st.rows.length));
      st.found.tokens.forEach(function (tok, i) { fillRow(st.rows[i], i, tok, !!ro); });
      showWarnings();
    }

    function showWarnings() {
      warns.textContent = '';
      var rgb = st.found.tokens.map(rgbOf), cc = host.consoleColours && host.consoleColours(), w = judge(rgb, cc && cc.rgb);
      w.forEach(function (x) { el('li', 'pl-w pl-w-' + x.kind, warns, 'Warning: ' + x.text + '.'); });
      if (!w.length) el('li', 'pl-w pl-w-ok', warns, 'No two colours are hard to tell apart.');
    }

    function commit(i, value, hexField) {
      if (st.writing || !st.found) return;
      var h = parseHex(value);
      if (!h) { hexField.value = st.found.tokens[i].hex.toLowerCase(); head.textContent = 'Six hex digits, like 34503a.'; return; }
      var fresh = find(host.text());                  // the text may have moved on since the panel drew it
      if (!fresh) { render(); return; }
      var e = setColour(host.text(), fresh, i, h);
      if (!e) { hexField.value = h; return; }
      st.writing = true;
      try { ext.apply(e.from, e.to, e.text, e.from + e.text.length, e.from + e.text.length, 'palette'); } finally { st.writing = false; }
      var offered = !resetBtn.hidden, live = !liveBtn.hidden;      // the press that left the field may be the one on Reset: it stays (checkLive judges it below)
      render(); resetBtn.hidden = !offered; liveBtn.hidden = !live;
      head.textContent = 'Colour ' + i + ' is ' + h + '. Undo takes it back.';
      checkLive(i, h);
    }

    // the running game shows the new colour after the hot swap when its palette is set in @on_reload too; else it says so
    function checkLive(i, h) {
      if (!host.palette) return;
      win.clearTimeout(st.timer);
      st.timer = win.setTimeout(function () {
        var p = host.palette();
        if (!p || !p.rgba) return;
        var got = hex6((p.rgba[i * 4] << 16) | (p.rgba[i * 4 + 1] << 8) | p.rgba[i * 4 + 2]);
        liveBtn.hidden = got === h || !addReload(host.text());
        if (got !== h) { resetBtn.hidden = false; head.textContent = 'Colour ' + i + ' is ' + h + ' in the text. The game sets its palette only at start: Reset to see it' + (liveBtn.hidden ? '.' : ', or let it show changes at once. Both buttons are below the colours.'); }
        else resetBtn.hidden = true;
      }, 700);
    }

    addBtn.addEventListener('click', function () {
      var cc = host.consoleColours(), r = addTo(host.text(), cc.rgb, cc.names);
      if (r.error) { head.textContent = r.error; return; }
      var e = minimalEdit(host.text(), r.text);
      if (!e) return;
      st.writing = true;
      try { ext.apply(e.from, e.to, e.text, e.from, e.from, 'palette'); } finally { st.writing = false; }
      render();
      head.textContent = 'The game has a palette now: the console\'s own colours, named. Change any of them; Undo removes it.';
    });
    resetBtn.addEventListener('click', function () { resetBtn.hidden = liveBtn.hidden = true; if (host.reset) host.reset(); });
    liveBtn.addEventListener('click', function () {
      var r = addReload(host.text()), e = r && minimalEdit(host.text(), r.text);
      liveBtn.hidden = true;
      if (!e) return;
      st.writing = true;
      try { ext.apply(e.from, e.to, e.text, e.from, e.from, 'palette'); } finally { st.writing = false; }
      render(); resetBtn.hidden = true;
      head.textContent = 'The game sets its palette after every change now. Undo removes the function.';
    });
    other.addEventListener('click', function () { if (st.where && host.openFile) host.openFile(st.where, function () { render(); }); });

    // the text changes under the panel (typing, undo, another file): redraw, unless this panel is the one writing
    function onEdit() { if (!st.writing) refreshSoon(); }
    var raf = 0;
    function refreshSoon() { win.clearTimeout(raf); raf = win.setTimeout(render, 150); }
    ext.on('edit', onEdit, 5);
    ext.on('buffer', onEdit, 5);
    render();
    return { render: render, refresh: render, state: st };
  }

  EP.Palette = { pure: pure, mount: mount };
  if (typeof module !== 'undefined' && module.exports) module.exports = EP.Palette;
})();
