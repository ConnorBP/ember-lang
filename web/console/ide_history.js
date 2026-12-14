/* EP.History (pure, no DOM): editor-owned undo/redo for one text buffer (spec 2.13.2, 4.E.4).
 * Every step is the smallest single replacement { at, del, ins } found by diffing against h.text, so the stack
 * can never diverge from the text. Typing, backspace and forward-delete runs coalesce. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});

  // The smallest single replacement turning a into b, or null when they are equal. The optional hint is the
  // selection start saved at beforeinput: the common prefix is checked up to hint - 64 and the common suffix beyond
  // hint + 64 + max(0, a.length - b.length) with native string compares, only the window between them is scanned,
  // and any failed check (or a scan that reaches the window edge) falls back to the full scan, so the result
  // always equals the full diff.
  function fullDiff(a, b) {
    var na = a.length, nb = b.length, m = Math.min(na, nb), p = 0;
    while (p < m && a.charCodeAt(p) === b.charCodeAt(p)) p++;
    if (p === na && p === nb) return null;
    var ms = m - p, s = 0;
    while (s < ms && a.charCodeAt(na - 1 - s) === b.charCodeAt(nb - 1 - s)) s++;
    return { at: p, del: a.slice(p, na - s), ins: b.slice(p, nb - s) };
  }

  function diff(a, b, hint) {
    var na = a.length, nb = b.length;
    if (hint === undefined || hint === null || hint < 0 || hint !== hint) return fullDiff(a, b);
    var d = nb - na;
    var lo = Math.max(0, hint - 64);
    var ea = Math.min(na, hint + 64 + Math.max(0, -d));       // window end in a
    var eb = ea + d;                                           // the same point in b
    if (lo > ea || eb < lo || eb > nb || eb < 0) return fullDiff(a, b);
    if (lo > 0 && a.slice(0, lo) !== b.slice(0, lo)) return fullDiff(a, b);
    if (ea < na && a.slice(ea) !== b.slice(eb)) return fullDiff(a, b);
    var pe = Math.min(ea, eb), p = lo;
    while (p < pe && a.charCodeAt(p) === b.charCodeAt(p)) p++;
    if (p === pe && pe < Math.min(na, nb)) return fullDiff(a, b);     // the prefix may continue past the window
    if (p === na && p === nb) return null;
    var ms = pe - p, s = 0;                                            // suffix inside the window, capped like the full scan
    while (s < ms && a.charCodeAt(ea - 1 - s) === b.charCodeAt(eb - 1 - s)) s++;
    var sTot = (na - ea) + s;
    return { at: p, del: a.slice(p, na - sTot), ins: b.slice(p, nb - sTot) };
  }

  function hasNl(s) { return s.indexOf('\n') >= 0; }

  function create(text, opts) {
    opts = opts || {};
    var maxSteps = opts.maxSteps || 1000, maxChars = opts.maxChars || 4000000, gapMs = opts.gapMs === undefined ? 700 : opts.gapMs;
    var h = { text: String(text), lastDiff: null };   // lastDiff: the { at, del, ins } the latest record() applied (not merged)
    var undoS = [], redoS = [], chars = 0, lastKind = '', lastAt = -1e12;

    // A deletion diff can sit anywhere inside a run of equal characters ("aaa" minus one 'a'); with a collapsed
    // caret in selBefore the real position is known, so move the step there when the result is the same text.
    function normalise(d, kind, selBefore) {
      if (!selBefore || selBefore.start !== selBefore.end || d.ins !== '') return d;
      var len = d.del.length, want = kind === 'del-back' ? selBefore.start - len : selBefore.start;
      if (kind !== 'del-back' && kind !== 'del-fwd') return d;
      if (want === d.at || want < 0 || Math.abs(want - d.at) > 64) return d;
      var t = h.text, lo = Math.min(want, d.at), hi = Math.max(want, d.at);
      for (var i = lo; i < hi; i++) if (t.charCodeAt(i) !== t.charCodeAt(i + len)) return d;
      return { at: want, del: t.slice(want, want + len), ins: '' };
    }

    function collapsed(sel) { return !sel || sel.start === sel.end; }   // a selection delete never merges into a run
    h.record = function (kind, newText, selBefore, selAfter, nowMs) {
      var hint = selBefore && typeof selBefore.start === 'number' ? selBefore.start : undefined;
      var d = diff(h.text, newText, hint);
      if (!d) return false;
      if (kind === 'del-back' || kind === 'del-fwd') d = normalise(d, kind, selBefore);
      redoS.length = 0;
      var top = undoS.length ? undoS[undoS.length - 1] : null;
      var merged = false;
      if (top && kind === lastKind && nowMs - lastAt < gapMs && !hasNl(d.ins) && !hasNl(top.ins)) {
        if (kind === 'type' && d.del === '' && top.del === '' && d.at === top.at + top.ins.length) {
          top.ins += d.ins; merged = true;
        } else if (kind === 'del-back' && collapsed(selBefore) && d.ins === '' && top.ins === '' && d.at + d.del.length === top.at) {
          top.del = d.del + top.del; top.at = d.at; merged = true;
        } else if (kind === 'del-fwd' && collapsed(selBefore) && d.ins === '' && top.ins === '' && d.at === top.at) {
          top.del += d.del; merged = true;
        }
      }
      if (merged) { top.selAfter = selAfter; chars += d.del.length + d.ins.length; }
      else {
        undoS.push({ kind: kind, at: d.at, del: d.del, ins: d.ins, selBefore: selBefore || null, selAfter: selAfter || null });
        chars += d.del.length + d.ins.length;
      }
      while (undoS.length > maxSteps || (chars > maxChars && undoS.length > 1)) {
        var x = undoS.shift(); chars -= x.del.length + x.ins.length;
      }
      h.text = String(newText); lastKind = kind; lastAt = nowMs; h.lastDiff = { at: d.at, del: d.del, ins: d.ins };
      return true;
    };

    // undo(): the step just undone ({ at, del, ins, selBefore, selAfter, kind }); the caller applies
    // setRangeText(step.del, step.at, step.at + step.ins.length) and selects step.selBefore. h.text is updated here.
    h.undo = function () {
      var s = undoS.pop(); if (!s) return null;
      h.text = h.text.slice(0, s.at) + s.del + h.text.slice(s.at + s.ins.length);
      redoS.push(s); lastKind = '';
      chars -= s.del.length + s.ins.length;
      return s;
    };
    // redo(): the caller applies setRangeText(step.ins, step.at, step.at + step.del.length) and selects step.selAfter.
    h.redo = function () {
      var s = redoS.pop(); if (!s) return null;
      h.text = h.text.slice(0, s.at) + s.ins + h.text.slice(s.at + s.del.length);
      undoS.push(s); lastKind = '';
      chars += s.del.length + s.ins.length;
      return s;
    };
    h.canUndo = function () { return undoS.length > 0; };
    h.canRedo = function () { return redoS.length > 0; };
    h.steps = function () { return undoS.length; };       // number of undoable steps
    // peek(redo): a copy of the top step of the undo stack (the redo stack when redo) without its text, or null.
    h.peek = function (redo) {
      var stack = redo ? redoS : undoS, s = stack[stack.length - 1];
      return s ? { kind: s.kind, at: s.at, delLen: s.del.length, insLen: s.ins.length } : null;
    };
    h.redoSteps = function () { return redoS.length; };
    h.chars = function () { return chars; };
    return h;
  }

  // The pure half of EP.Editor.setBuffer(key, src): reuse the buffer's history iff its text equals src, else start
  // a fresh one. bufs is a Map from cart id to history.
  function bufferFor(bufs, key, src, opts) {
    var h = bufs.get(key);
    if (h && h.text === src) return h;
    h = create(src, opts);
    bufs.set(key, h);
    return h;
  }

  EP.History = { diff: diff, fullDiff: fullDiff, create: create, bufferFor: bufferFor };
})();
