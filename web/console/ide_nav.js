/* EP.Nav: the engines for go to symbol / line / definition (F5), bracket matching and auto-closing pairs (F6) and line
 * operations (E3) (spec 2.13.2, 4.E.7, 4.E.8). Nothing here touches the DOM at load time; the UI part registered at the
 * bottom (one part, nav: brackets and pairs, the picker and definition jumps, line moves) builds its DOM in attach(). */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});

  // ---- go to ----------------------------------------------------------------------------------------------
  // ':123' or ':123:5' -> { line, col } (col 0 when absent), else null
  function parseGoto(q) {
    var m = /^\s*:\s*(\d{1,7})(?:\s*:\s*(\d{1,5}))?\s*$/.exec(String(q));
    return m ? { line: parseInt(m[1], 10), col: m[2] ? parseInt(m[2], 10) : 0 } : null;
  }
  // the offset of a 1-based line (clamped to the text) plus col - 1
  function offsetOfLine(starts, textLen, line, col) {
    var li = Math.max(1, Math.min(line, starts.length)) - 1, off = starts[li];
    var end = li + 1 < starts.length ? starts[li + 1] - 1 : textLen;
    return col > 1 ? Math.min(end, off + col - 1) : off;
  }
  // the picker rows for a query: [{ sym, score, match, tag }]. Empty query: every symbol of every file, in cart order.
  // A query starting with ':' is a line number (use parseGoto); no rows then.
  function pick(idx, q) {
    q = String(q || '');
    var rows = [];
    if (q.charAt(0) === ':') return rows;
    var A = EP.Assist;
    (idx.all || idx.syms).forEach(function (s, k) {
      var tag = s.anns && s.anns.length ? s.anns[0] : '';
      if (!q.trim()) { rows.push({ sym: s, score: 0, match: [], tag: tag, k: k }); return; }
      var sc = A && A.score ? A.score(q.trim(), s.name) : (s.name.toLowerCase().indexOf(q.trim().toLowerCase()) >= 0 ? { score: 50, match: [] } : null);
      if (sc) rows.push({ sym: s, score: sc.score, match: sc.match, tag: tag, k: k });
    });
    if (q.trim()) rows.sort(function (a, b) { return b.score - a.score || a.k - b.k; });
    return rows;
  }

  // ---- auto-closing pairs (fine pointers only; the caller decides that) -----------------------------------
  var PAIRS = { '(': ')', '[': ']', '{': '}', '"': '"' };
  // autoClose(before, after, ch, ctx) -> action | null
  //   before / after: the text just before and after the caret (a few characters are enough)
  //   ch: the typed character, or '\b' for Backspace, '\n' for Enter
  //   ctx: { cx: 'code'|'com'|'str'|'raw' (EP.Lex.ctxAt), sel: selected text, auto: true when the character after
  //        the caret is a closer this editor inserted itself, indent: the current line's leading whitespace }
  //   action: { a, b, text, caret, caretEnd?, kind }: replace [pos - a, pos + b) with text and put the caret at
  //   (pos - a) + caret (a selection when caretEnd is set); kind 'over' means only move the caret
  function autoClose(before, after, ch, ctx) {
    ctx = ctx || {};
    var cx = ctx.cx || 'code', sel = ctx.sel || '';
    var prev = before.charAt(before.length - 1), next = after.charAt(0);
    if (ch === '\b') {
      if (!sel && ctx.auto && prev && PAIRS[prev] === next && cx !== 'com') return { a: 1, b: 1, text: '', caret: 0, kind: 'delPair' };
      return null;
    }
    if (ch === '\n') {
      if (!sel && cx === 'code' && prev === '{' && next === '}') {
        var ind = ctx.indent || '';
        return { a: 0, b: 0, text: '\n' + ind + '    \n' + ind, caret: 1 + ind.length + 4, kind: 'block' };
      }
      return null;
    }
    if (ch.length !== 1 || cx === 'com' || cx === 'raw') return null;
    if (sel) {
      if ((ch === '(' || ch === '[' || ch === '"') && cx !== 'str') {
        return { a: 0, b: sel.length, text: ch + sel + PAIRS[ch], caret: 1, caretEnd: 1 + sel.length, kind: 'wrap' };
      }
      return null;
    }
    if ((ch === ')' || ch === ']' || ch === '}' || ch === '"') && next === ch && ctx.auto) return { a: 0, b: 0, text: '', caret: 1, kind: 'over' };
    if (cx === 'str') return null;
    if (ch === '(' || ch === '[' || ch === '{') {
      if (next === '' || next === '\n' || /\s/.test(next) || ')]};,'.indexOf(next) >= 0) return { a: 0, b: 0, text: ch + PAIRS[ch], caret: 1, kind: 'pair' };
      return null;
    }
    if (ch === '"') {
      if (/[A-Za-z0-9_"]/.test(prev)) return null;
      return { a: 0, b: 0, text: '""', caret: 1, kind: 'pair' };
    }
    return null;
  }

  // ---- bracket matching -----------------------------------------------------------------------------------
  var OPEN = { '(': ')', '[': ']', '{': '}' }, CLOSE = { ')': '(', ']': '[', '}': '{' };
  var MAX_BRACKETS = 20000;
  function lineIndex(starts, off) {
    var lo = 0, hi = starts.length - 1;
    while (lo < hi) { var m = (lo + hi + 1) >> 1; if (starts[m] <= off) lo = m; else hi = m - 1; }
    return lo;
  }
  // The bracket entry exactly at offset p in the highlighter's per-line `br` lists (code only): { li, k, ch } or null.
  function entryAt(hl, starts, p) {
    if (p < 0) return null;
    var li = lineIndex(starts, p), col = p - starts[li], br = hl.br[li] || [];
    for (var k = 0; k < br.length; k++) if (br[k][0] === col) return { li: li, k: k, ch: br[k][1] };
    return null;
  }
  // matchBracket(hl, off) -> { from, to } (offsets of the bracket next to the caret and its partner) or null.
  // The bracket just before the caret is tried first, then the one just after it.
  function matchBracket(hl, off) {
    var starts = hl.starts();
    if (!starts.length) return null;
    var e = entryAt(hl, starts, off - 1), at = off - 1;
    if (!e) { e = entryAt(hl, starts, off); at = off; }
    if (!e) return null;
    var ch = e.ch, depth = 0, seen = 0, li = e.li, k = e.k;
    if (OPEN[ch]) {
      for (; li < hl.br.length; li++, k = 0) {
        var br = hl.br[li];
        for (; k < br.length; k++) {
          if (++seen > MAX_BRACKETS) return null;
          var c = br[k][1];
          if (c === ch) depth++;
          else if (c === OPEN[ch]) { depth--; if (depth === 0) return { from: at, to: starts[li] + br[k][0] }; }
        }
      }
      return null;
    }
    var want = CLOSE[ch];
    for (; li >= 0; li--, k = li >= 0 ? hl.br[li].length - 1 : 0) {
      var bl = hl.br[li];
      for (; k >= 0; k--) {
        if (++seen > MAX_BRACKETS) return null;
        var d = bl[k][1];
        if (d === ch) depth++;
        else if (d === want) { depth--; if (depth === 0) return { from: at, to: starts[li] + bl[k][0] }; }
      }
    }
    return null;
  }

  // ---- line operations ------------------------------------------------------------------------------------
  function lineBlock(text, s, e) {
    var ls = text.lastIndexOf('\n', s - 1) + 1;
    var be = e > s && text.charAt(e - 1) === '\n' ? e - 1 : e;       // a selection ending right after a newline excludes that line
    var le = text.indexOf('\n', be);
    if (le < 0) le = text.length;
    return { ls: ls, le: le };
  }
  // moveLines(text, s, e, dir) -> { start, end, text, selStart, selEnd } | null (at the first or last line).
  // The edit replaces [start, end) of the text; the selection moves with the block.
  function moveLines(text, s, e, dir) {
    var b = lineBlock(text, s, e), block = text.slice(b.ls, b.le);
    if (dir < 0) {
      if (b.ls === 0) return null;
      var ps = text.lastIndexOf('\n', b.ls - 2) + 1, prev = text.slice(ps, b.ls - 1), sh = -(prev.length + 1);
      return { start: ps, end: b.le, text: block + '\n' + prev, selStart: s + sh, selEnd: e + sh };
    }
    if (b.le >= text.length) return null;
    var ne = text.indexOf('\n', b.le + 1);
    if (ne < 0) ne = text.length;
    var next = text.slice(b.le + 1, ne), sh2 = next.length + 1;
    return { start: b.ls, end: ne, text: next + '\n' + block, selStart: s + sh2, selEnd: e + sh2 };
  }
  // dupLines(text, s, e, dir): dir > 0 copies below and the selection moves to the copy; dir < 0 copies above and the
  // selection stays on the upper copy. -> { start, end, text, selStart, selEnd }
  function dupLines(text, s, e, dir) {
    var b = lineBlock(text, s, e), block = text.slice(b.ls, b.le);
    if (dir < 0) return { start: b.ls, end: b.ls, text: block + '\n', selStart: s, selEnd: e };
    return { start: b.le, end: b.le, text: '\n' + block, selStart: s + block.length + 1, selEnd: e + block.length + 1 };
  }

  // the file named by the import on the line of off ('' when the line holds no import the bundler honours)
  function importAt(text, off) {
    if (!EP.CartBundle) return '';
    var line = 1;
    for (var i = text.indexOf('\n'); i >= 0 && i < off; i = text.indexOf('\n', i + 1)) line++;
    var ref = EP.CartBundle.importRefs(text).filter(function (r) { return r.line === line; })[0];
    return ref ? ref.name : '';
  }
  EP.Nav = {
    importAt: importAt, autoClose: autoClose, matchBracket: matchBracket, moveLines: moveLines, dupLines: dupLines, parseGoto: parseGoto,
    offsetOfLine: offsetOfLine, pick: pick, MAX_BRACKETS: MAX_BRACKETS
  };

  // ---- UI part: bracket boxes, the jump key and auto-closing pairs (F6, step EC) ----
  function attachBrackets(ext) {
    var A = { fine: function () { return !!(window.matchMedia && window.matchMedia('(pointer: fine)').matches); } };
    var boxes = [document.createElement('div'), document.createElement('div')];
    boxes.forEach(function (b) { b.className = 'ed-br'; b.hidden = true; ext.layer.appendChild(b); });
    var autos = [];                       // offsets of closers this editor inserted itself (they shift with edits)

    function hideBoxes() { boxes[0].hidden = true; boxes[1].hidden = true; }
    // all measurements first, then all writes (a read after a write forces a layout of the whole editor)
    function placeBoth(o1, o2) {
      var M = ext.metrics(), sx = M.sx, sy = M.sy;
      var m = [o1, o2].map(function (o) { var a = ext.caretRect(o), b = ext.caretRect(o + 1); return { x: a.x + sx, y: a.y + sy, w: Math.max(4, b.x - a.x), h: a.h }; });
      m.forEach(function (r, i) {
        var box = boxes[i];
        box.style.left = r.x + 'px'; box.style.top = r.y + 'px'; box.style.width = r.w + 'px'; box.style.height = r.h + 'px';
        box.hidden = false;
      });
    }
    function ctxOf(text, off) { ext.flush(); return EP.Lex.ctxAt(ext.lex, text, off); }   // the highlighter may be a frame behind

    ext.on('caret', function (c) {
      var m = c.start === c.end ? EP.Nav.matchBracket(ext.lex, c.start) : null;
      if (!m) { hideBoxes(); } else placeBoth(m.from, m.to);
      if (autos.length) {                 // forget auto-inserted closers once the caret leaves their line
        var t = ext.ta.value, ls = t.lastIndexOf('\n', c.start - 1) + 1, le = t.indexOf('\n', c.start);
        if (le < 0) le = t.length;
        autos = autos.filter(function (o) { return o >= ls && o <= le; });
      }
    }, 50);
    ext.on('edit', function (e) {
      var delta = e.ins.length - e.del.length, end = e.at + e.del.length;
      autos = autos.filter(function (o) { return !(o >= e.at && o < end); }).map(function (o) { return o >= end ? o + delta : o; });
    }, 50);
    ext.on('buffer', function () { autos = []; hideBoxes(); }, 50);

    function lineIndentAt(text, pos) {
      var ls = text.lastIndexOf('\n', pos - 1) + 1, m = /^[ \t]*/.exec(text.slice(ls, pos));
      return m[0];
    }
    function run(act, pos, sel) {          // perform an autoClose() action at pos; the selection [pos, pos + sel.length)
      var t = ext.ta.value, from = pos - act.a, to = pos + act.b;
      if (act.kind === 'over') { ext.ta.setSelectionRange(pos + 1, pos + 1); autos = autos.filter(function (o) { return o !== pos; }); ext.reveal(pos + 1); return; }
      var kind = act.kind === 'block' ? 'newline' : 'pair';
      var s0 = from + act.caret, s1 = act.caretEnd !== undefined ? from + act.caretEnd : s0;
      ext.apply(from, to, act.text, s0, s1, kind);
      if (act.kind === 'pair') autos.push(from + 1);                       // the closer sits right after the caret
      else if (act.kind === 'wrap') autos.push(from + act.text.length - 1);
      return t;
    }

    ext.on('beforeinput', function (ev) {
      if (!A.fine() || ev.inputType !== 'insertText' || ev.isComposing || !ev.cancelable || ext.ta.readOnly) return false;
      var d = ev.data;
      if (!d || d.length !== 1) return false;               // paste, IME, automation: never
      var ta = ext.ta, t = ta.value, s = ta.selectionStart, e = ta.selectionEnd;
      var act = EP.Nav.autoClose(t.slice(Math.max(0, s - 3), s), t.slice(e, e + 3), d,
        { cx: ctxOf(t, s), sel: t.slice(s, e), auto: autos.indexOf(s) >= 0 && s === e, indent: lineIndentAt(t, s) });
      if (!act) return false;
      run(act, s);
      return true;
    }, 50);

    ext.on('keydown', function (ev) {
      if (ev.isComposing) return false;
      var mod = ev.ctrlKey || ev.metaKey, ta = ext.ta;
      if (mod && ev.shiftKey && !ev.altKey && (ev.key === '\\' || ev.key === '|')) {          // jump to the matching bracket
        ext.flush();
        var m = EP.Nav.matchBracket(ext.lex, ta.selectionStart);
        if (!m) return true;
        var after = ')]}'.indexOf(ta.value.charAt(m.to)) >= 0 ? m.to + 1 : m.to;
        ta.setSelectionRange(after, after); ext.reveal(after);
        return true;
      }
      if (mod || ev.altKey || !A.fine() || ta.readOnly) return false;
      var t = ta.value, s = ta.selectionStart, e = ta.selectionEnd;
      if (ev.key === '}' && s === e && t.charAt(s) === '}' && autos.indexOf(s) >= 0) {       // overtype runs before the RC dedent rule
        run({ a: 0, b: 0, text: '', caret: 1, kind: 'over' }, s);
        return true;
      }
      if (ev.key === 'Backspace' && !ev.shiftKey) {
        if (s !== e) return false;
        var act = EP.Nav.autoClose(t.slice(Math.max(0, s - 3), s), t.slice(s, s + 3), '\b', { cx: ctxOf(t, s), sel: '', auto: autos.indexOf(s) >= 0 });
        if (!act) return false;
        run(act, s);
        return true;
      }
      if (ev.key === 'Enter' && !ev.shiftKey && s === e) {
        var ac = EP.Nav.autoClose(t.slice(Math.max(0, s - 3), s), t.slice(s, s + 3), '\n', { cx: ctxOf(t, s), sel: '', indent: lineIndentAt(t, s) });
        if (!ac) return false;
        run(ac, s);
        return true;
      }
      return false;
    }, 50);
  }

  // ---- UI part: go to symbol / line, go to definition (F5, step ED) ----------------------------------------------
  var ROW_H = 22, VIS_ROWS = 8;                                // ROW_H is 44 on coarse pointers (set when the picker opens; the CSS matches)
  function attachGoto(ext, opts) {
    var ta = ext.ta, root = ext.view.parentNode;
    var mac = /Mac|iPhone|iPad/.test(String(navigator.platform || navigator.userAgent || ''));
    function mk(tag, cls, parent) { var e = document.createElement(tag); if (cls) e.className = cls; if (parent) parent.appendChild(e); return e; }
    function noFocus(el) {                       // taps on the rows and the Go to button never take focus away from the field
      el.addEventListener('pointerdown', function (ev) { ev.preventDefault(); });
      el.addEventListener('mousedown', function (ev) { ev.preventDefault(); });
    }

    // the symbol index, keyed on the editor's text version (EP.Sym.indexFor memoises on the text, so the suggestion part
    // and this part share one build); the first idle runs the scanner once so the first picker open is not a cold call
    var ix = { idx: null, v: -1, k: -1 };
    function index() {
      if (ix.idx && ix.v === ext.version && ix.k === EP.Sym.cartKey()) return ix.idx;
      ix.idx = EP.Sym.indexFor(ta.value); ix.v = ext.version; ix.k = EP.Sym.cartKey();
      return ix.idx;
    }
    if (window.requestIdleCallback) window.requestIdleCallback(function () { try { EP.Sym.prewarm(); } catch (e) { /* ignore */ } }, { timeout: 4000 });

    // ---- the jump, and the status line's Back link (through opts.onNavigate) ----
    function lineNo(starts, off) { return EP.Sym.lineOf(starts, off) + 1; }
    function jumpTo(off, label, fromOff) {
      ext.flush();
      var starts = ext.lineStarts(), fromLine = lineNo(starts, fromOff);
      off = Math.max(0, Math.min(ta.value.length, off));
      ta.focus({ preventScroll: true });
      ta.setSelectionRange(off, off);
      ext.reveal(off);
      (opts.onNavigate || ext.navigated)(fromLine, lineNo(starts, off), label, index().path, index().path);
    }
    // a target in another file: the page opens that tab and puts the caret on the line; Back returns to this file
    function jumpToFile(path, line, label, fromOff) {
      ext.flush();
      var fromLine = lineNo(ext.lineStarts(), fromOff), fromPath = index().path;
      if (opts.openFile(path, line, 0) === false) return;
      (opts.onNavigate || ext.navigated)(fromLine, line, label, fromPath, path);
    }
    function inOtherFile(path) { return !!path && !!opts.openFile && path !== index().path; }
    function jumpToSym(sym, fromOff) {
      if (inOtherFile(sym.path)) jumpToFile(sym.path, sym.line, sym.name, fromOff);
      else jumpTo(sym.off, sym.name, fromOff);
    }
    // F12 or Ctrl/Cmd+click on an import line opens the file it names
    function importTo(text, off) {
      var name = opts.openFile ? EP.Nav.importAt(text, off) : '';
      if (!name) return false;
      jumpToFile(name, 1, name, off);
      return true;
    }
    // F12 on a keyword, type or annotation that nothing in the cart defines: the app opens the guide section it names (4.E.7, optional)
    var ANNS = { entry: 1, on_tick: 1, on_reload: 1, event: 1 };
    function keywordDocs(text, off) {
      if (!opts.openDocs) return false;
      var wd = EP.Sym.wordAt(text, off);
      ext.flush();
      if (!wd || EP.Lex.ctxAt(ext.lex, text, off) !== 'code') return false;   // not in a comment or string
      var ann = text.charAt(wd.s - 1) === '@' && ANNS[wd.w] === 1;
      if (!ann && EP.Lex.KEYWORDS.indexOf(wd.w) < 0 && EP.Lex.DECLS.indexOf(wd.w) < 0 && EP.Lex.TYPES.indexOf(wd.w) < 0) return false;
      opts.openDocs(ann ? '@' + wd.w : wd.w);
      return true;
    }
    // go to definition of the identifier at off: true when something was resolved
    function defTo(off) {
      var text = ta.value;
      if (importTo(text, off)) return true;
      var d = EP.Sym.defAt(index(), text, off);
      if (!d) return keywordDocs(text, off);
      if (d.native) { if (opts.openDocs) opts.openDocs(d.native); return true; }
      var w = EP.Sym.wordAt(text, off);
      if (inOtherFile(d.path)) jumpToFile(d.path, d.line, w ? w.w : '', ta.selectionStart);
      else jumpTo(d.off, w ? w.w : '', ta.selectionStart);
      return true;
    }

    // ---- the picker (built on first use) ----
    var box = null, input = null, list = null, spacer = null, hint = null;
    var st = { rows: [], sel: 0, top: 0, from: 0, line: null, open: false };
    function build() {
      if (box) return;
      box = mk('div', 'ide-pick', root); box.hidden = true; box.setAttribute('role', 'dialog'); box.setAttribute('aria-label', 'Go to symbol');
      input = mk('input', 'ide-pick-in', box); input.type = 'text'; input.spellcheck = false;
      input.setAttribute('role', 'combobox'); input.setAttribute('aria-label', 'Symbol name, or : and a line number');
      input.setAttribute('aria-autocomplete', 'list'); input.setAttribute('aria-expanded', 'false'); input.setAttribute('aria-controls', 'ide-pick-list');
      input.setAttribute('autocomplete', 'off'); input.setAttribute('autocapitalize', 'off'); input.setAttribute('autocorrect', 'off');
      list = mk('div', 'ide-pick-list', box); list.id = 'ide-pick-list'; list.setAttribute('role', 'listbox'); list.setAttribute('aria-label', 'Symbols');
      spacer = mk('div', 'ide-pick-spacer', list);
      hint = mk('div', 'ide-pick-hint', box); hint.setAttribute('role', 'status'); hint.setAttribute('aria-live', 'polite');
      noFocus(list);
      list.addEventListener('scroll', function () { if (list.scrollTop !== st.top) { st.top = list.scrollTop; paint(); } });
      input.addEventListener('input', refilter);
      input.addEventListener('keydown', onKey);
      box.addEventListener('focusout', function (ev) { if (st.open && !(ev.relatedTarget && box.contains(ev.relatedTarget))) close(false); });
    }
    function labelParts(r) {                     // the visible text and the match positions inside it: kind, name (matched) and the rest of the label
      return { name: r.sym.name, rest: r.sym.label.indexOf(r.sym.name) >= 0 ? r.sym.label.slice(r.sym.label.indexOf(r.sym.name) + r.sym.name.length) : '' };
    }
    function addName(el, name, match) {
      var m = Object.create(null), i, run = '', bold = false;
      for (i = 0; i < match.length; i++) m[match[i]] = 1;
      function flush() { if (!run) return; mk(bold ? 'b' : 'span', '', el).textContent = run; run = ''; }
      for (i = 0; i < name.length; i++) { var b = !!m[i]; if (b !== bold) { flush(); bold = b; } run += name.charAt(i); }
      flush();
    }
    function paint() {                           // only the rows near the viewport exist (fixed row height, absolute rows)
      var n = st.rows.length, first = Math.max(0, Math.floor(st.top / ROW_H) - 2), last = Math.min(n, first + VIS_ROWS + 5);
      var frag = document.createDocumentFragment();
      for (var i = first; i < last; i++) {
        var r = st.rows[i], p = labelParts(r);
        var row = mk('div', 'ide-opt ide-pick-opt' + (i === st.sel ? ' sel' : ''), frag);
        row.id = 'ide-pick-opt-' + i; row.setAttribute('role', 'option'); row.setAttribute('aria-selected', i === st.sel ? 'true' : 'false');
        row.style.top = (i * ROW_H) + 'px';
        mk('span', 'ide-opt-k', row).textContent = r.sym.kind.charAt(0);
        var lab = mk('span', 'ide-opt-l', row); addName(lab, p.name, r.match || []);
        if (p.rest) mk('span', 'ide-pick-rest', lab).textContent = p.rest;
        mk('span', 'ide-opt-d', row).textContent = (r.tag ? r.tag + '  ' : '') + (inOtherFile(r.sym.path) ? r.sym.path + ':' : '') + r.sym.line;
        (function (rr) { row.addEventListener('click', function () { chooseRow(rr); }); })(r);
      }
      spacer.textContent = '';
      spacer.appendChild(frag);
      var cur = document.getElementById('ide-pick-opt-' + st.sel);
      if (cur) input.setAttribute('aria-activedescendant', cur.id); else input.removeAttribute('aria-activedescendant');
    }
    function setHint(text) { hint.textContent = text; }
    function refilter() {
      var q = input.value, lines = ext.lineStarts().length;
      st.line = null;
      if (q.charAt(0) === ':') {
        st.rows = [];
        var g = EP.Nav.parseGoto(q);
        if (g) { st.line = g; setHint('Enter goes to line ' + Math.max(1, Math.min(g.line, lines)) + (g.col ? ', column ' + g.col : '') + ' (the file has ' + lines + ' lines)'); }
        else setHint('type a line number, 1 to ' + lines + ' (for example :120 or :120:5)');
      } else {
        st.rows = EP.Nav.pick(index(), q);
        setHint(st.rows.length ? st.rows.length + (st.rows.length === 1 ? ' symbol' : ' symbols') : (q.trim() ? 'no symbol matches' : 'no symbols in this cart'));
      }
      var prevTop = st.top; st.sel = 0; st.top = 0;
      var n = st.rows.length;
      list.style.height = (Math.min(VIS_ROWS, n) * ROW_H) + 'px';
      list.hidden = n === 0;
      spacer.style.height = (n * ROW_H) + 'px';
      if (prevTop !== 0) list.scrollTop = 0;               // a scrollTop access forces a layout, so only when the list was scrolled
      input.setAttribute('aria-expanded', n ? 'true' : 'false');
      paint();
    }
    function select(i, scroll) {
      var n = st.rows.length;
      if (!n) return;
      st.sel = Math.max(0, Math.min(n - 1, i));
      if (scroll) {
        var top = st.sel * ROW_H, vis = Math.min(VIS_ROWS, n) * ROW_H;
        if (top < st.top) st.top = top; else if (top + ROW_H > st.top + vis) st.top = top + ROW_H - vis;
        if (list.scrollTop !== st.top) list.scrollTop = st.top;
      }
      paint();
    }
    function open(prefill) {
      build();
      ROW_H = window.matchMedia && window.matchMedia('(pointer: coarse)').matches ? 44 : 22;
      if (EP.Find && EP.Find.closeBar) EP.Find.closeBar(false);      // one overlay at a time (both sit at the top of the editor)
      ext.flush();
      st.from = ta.selectionStart; st.open = true;
      box.hidden = false;
      input.value = prefill || '';
      refilter();
      input.focus();
      var n = input.value.length; input.setSelectionRange(n, n);
    }
    function close(refocus) {
      if (!st.open) return;
      st.open = false; box.hidden = true;
      input.setAttribute('aria-expanded', 'false');
      if (refocus) ta.focus({ preventScroll: true });
    }
    function chooseRow(r) { var from = st.from; close(false); jumpToSym(r.sym, from); }
    function accept() {
      var from = st.from;
      if (st.line) {
        var text = ta.value, off = EP.Nav.offsetOfLine(ext.lineStarts(), text.length, st.line.line, st.line.col);
        close(false); jumpTo(off, '', from); return;
      }
      if (st.rows[st.sel]) chooseRow(st.rows[st.sel]);
    }
    function onKey(ev) {
      if (ev.isComposing) return;
      var k = ev.key;
      if (k === 'Escape') { ev.preventDefault(); ev.stopPropagation(); close(true); }
      else if (k === 'Enter') { ev.preventDefault(); accept(); }
      else if (k === 'ArrowDown') { ev.preventDefault(); select(st.sel + 1, true); }
      else if (k === 'ArrowUp') { ev.preventDefault(); select(st.sel - 1, true); }
      else if (k === 'PageDown') { ev.preventDefault(); select(st.sel + VIS_ROWS, true); }
      else if (k === 'PageUp') { ev.preventDefault(); select(st.sel - VIS_ROWS, true); }
      else if (k === 'Tab') { close(true); ev.preventDefault(); }
    }
    ext.on('buffer', function () { ix.idx = null; close(false); }, 50);

    // ---- keys: Ctrl/Cmd+Shift+O, Ctrl+G, F12; Cmd+click (macOS) or Ctrl+click elsewhere ----
    ext.on('keydown', function (ev) {
      if (ev.isComposing) return false;
      var mod = ev.ctrlKey || ev.metaKey, k = ev.key;
      if (mod && ev.shiftKey && !ev.altKey && (k === 'o' || k === 'O')) { open(''); return true; }
      if (ev.ctrlKey && !ev.metaKey && !ev.shiftKey && !ev.altKey && (k === 'g' || k === 'G')) { open(':'); return true; }
      if (k === 'F12' && !mod && !ev.altKey && !ev.shiftKey) return defTo(ta.selectionStart);     // unresolved: the browser's own F12 stays
      return false;
    }, 50);
    ta.addEventListener('click', function (ev) {
      if (ev.button !== 0 || ev.shiftKey || ev.altKey || !(mac ? ev.metaKey && !ev.ctrlKey : ev.ctrlKey && !ev.metaKey)) return;
      var off = ext.offAt(ev.clientX, ev.clientY);
      if (off >= 0 && defTo(off)) ev.preventDefault();
    });
    var btn = document.getElementById('btnGoto');            // the toolbar button (the main path on phones)
    if (btn) {
      noFocus(btn);
      btn.addEventListener('click', function () { if (st.open) close(true); else open(''); });
    }
    EP.Nav.closePicker = close;
    EP.Nav.openPicker = open;                                 // test and bench hook: the same call the keys make
  }

  // ---- UI part: line operations (E3: Alt+Up/Down move, Shift+Alt+Up/Down duplicate; not on phones) -----------------
  function attachLines(ext) {
    var ta = ext.ta;
    ext.on('keydown', function (ev) {
      if (ev.isComposing || !ev.altKey || ev.ctrlKey || ev.metaKey || (ev.key !== 'ArrowUp' && ev.key !== 'ArrowDown')) return false;
      if (window.matchMedia && window.matchMedia('(pointer: coarse)').matches) return false;
      if (ta.readOnly) return true;
      var dir = ev.key === 'ArrowUp' ? -1 : 1, t = ta.value, s = ta.selectionStart, e = ta.selectionEnd;
      var r = ev.shiftKey ? EP.Nav.dupLines(t, s, e, dir) : EP.Nav.moveLines(t, s, e, dir);
      if (r) ext.apply(r.start, r.end, r.text, r.selStart, r.selEnd, 'line');
      return true;
    }, 50);
  }

  // one part (2.13.2): brackets and pairs, then the picker and definition jumps, then line operations
  if (EP.IDE) EP.IDE.register({ name: 'nav', attach: function (ext, opts) {
    opts = opts || {};
    attachBrackets(ext, opts);
    attachGoto(ext, opts);
    attachLines(ext, opts);
  } });
})();
