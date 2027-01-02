/* EP.MusicFind (pure, no DOM, no other file): finds EVERY tune text of a game's source and changes one of them in place.
 *
 * A tune is the raw string r"""tune NAME ...""" that music(), music_queue() or music_cue() is given, in any file, in a function of any name, with or
 * without the `// @tune NAME begin` and `// @tune NAME end` lines that the Music tool writes (EP.Music.findBlocks only finds those). The scan reads the
 * source as the compiler does: a tune inside a comment or in an ordinary string is not a tune, a raw string that is not a tune (its first word is not
 * "tune") is left alone.
 *
 *   find(src)                 -> [{ name, call, line, start, end, text, inBlock, block, fn }]   in the order of the source
 *       name     the tune's name (the word after "tune"), '' when there is none
 *       call     'music' | 'music_queue' | 'music_cue' | '' (the raw string stands somewhere else: a variable, an argument of a function of yours)
 *       line     the line of the opening quotes (1 based)
 *       start/end  the offsets in src of the text between the quotes: src.slice(start, end) === text
 *       inBlock  true when the literal is in the body of a `// @tune NAME begin` ... `// @tune NAME end` block; block is that name
 *       fn       the name of the function it stands in ('' at the top level)
 *   replace(src, item, newText) -> { src, error }   the source with that tune's text replaced by newText; nothing else changes (not the indentation of the
 *       lines around it, not the call, not the block lines). Refuses a text that holds three quotes in a row (it would end the string) and an item whose
 *       offsets no longer fit the source (it changed since find): { src: null, error: 'why' }.
 *   nameOf(text)              -> the tune's name from its first line, '' when it is not a tune text
 *
 * ASCII only. Offsets are UTF-16 code units, as JavaScript counts them. */
(function (root) {
  'use strict';
  var EP = (root.EP = root.EP || {});

  var TUNE_RE = /^\s*tune\s+([A-Za-z_][A-Za-z0-9_]*)/;
  var BEGIN_RE = /^\/\/ @tune (\S+) begin(?:\s.*)?$/;
  var END_RE = /^\/\/ @tune (\S+) end\s*$/;
  var CALLS = { music: 1, music_queue: 1, music_cue: 1 };

  function nameOf(text) { var m = TUNE_RE.exec(String(text)); return m ? m[1] : ''; }
  function isIdStart(c) { return (c >= 65 && c <= 90) || (c >= 97 && c <= 122) || c === 95; }
  function isIdPart(c) { return isIdStart(c) || (c >= 48 && c <= 57); }

  // one pass over the source: comments, strings and raw strings are skipped as the compiler skips them; every raw string r"""...""" is reported
  // with the identifier before the `(` that leads to it, and the function it stands in (tracked by `fn NAME` and the braces)
  function scan(src) {
    var n = src.length, i = 0, out = [], line = 1, depth = 0, fnName = '', fnDepth = -1, pendingFn = '', lastId = '', lastIdEnd = -1, parenId = [], paren = 0;
    function nl(from, to) { for (var k = from; k < to; k++) if (src.charCodeAt(k) === 10) line++; }
    while (i < n) {
      var c = src.charCodeAt(i);
      if (c === 10) { line++; i++; continue; }
      if (c === 47 && src.charCodeAt(i + 1) === 47) { while (i < n && src.charCodeAt(i) !== 10) i++; continue; }            // // comment
      if (c === 47 && src.charCodeAt(i + 1) === 42) {                                                                       // /* comment */
        var e = src.indexOf('*/', i + 2); if (e < 0) e = n - 2;
        nl(i, e + 2); i = e + 2; continue;
      }
      if (c === 114 && src.substr(i, 4) === 'r"""' && (i === 0 || !isIdPart(src.charCodeAt(i - 1)))) {                   // r"""raw string"""
        var close = src.indexOf('"""', i + 4);
        if (close < 0) close = n;
        out.push({ line: line, start: i + 4, end: close, call: parenId.length && parenId[parenId.length - 1] && CALLS[parenId[parenId.length - 1]] ? parenId[parenId.length - 1] : '', fn: fnName });
        nl(i, close + 3); i = Math.min(n, close + 3); continue;
      }
      if (c === 34) {                                                                                                       // "string"
        i++;
        while (i < n && src.charCodeAt(i) !== 34) { if (src.charCodeAt(i) === 92) i++; if (src.charCodeAt(i) === 10) line++; i++; }
        i++; continue;
      }
      if (c === 39) {                                                                                                       // 'c'
        i++;
        while (i < n && src.charCodeAt(i) !== 39) { if (src.charCodeAt(i) === 92) i++; i++; }
        i++; continue;
      }
      if (isIdStart(c)) {
        var s = i; while (i < n && isIdPart(src.charCodeAt(i))) i++;
        var word = src.slice(s, i);
        if (lastId === 'fn' && lastIdEnd >= 0) pendingFn = word;
        lastId = word; lastIdEnd = i; continue;
      }
      if (c === 40) { paren++; parenId.push(lastId && lastIdEnd >= 0 && /^\s*$/.test(src.slice(lastIdEnd, i)) ? lastId : ''); }
      else if (c === 41) { if (paren > 0) paren--; parenId.pop(); }
      else if (c === 123) { depth++; if (pendingFn) { fnName = pendingFn; fnDepth = depth; pendingFn = ''; } }
      else if (c === 125) { if (depth === fnDepth) { fnName = ''; fnDepth = -1; } depth--; }
      i++;
    }
    return out;
  }

  // the `// @tune NAME begin` ... `// @tune NAME end` line pairs (a marker inside a string or a comment block does not count: the scan above only reports raw strings,
  // and these markers are read from lines that start with // at column 0 exactly as the Music tool reads them)
  function blockRanges(src) {
    var lines = src.split('\n'), off = 0, open = null, res = [];
    for (var i = 0; i < lines.length; i++) {
      var ln = lines[i].replace(/\r$/, ''), m;
      if (ln.charCodeAt(0) === 47) {
        if ((m = BEGIN_RE.exec(ln))) open = { name: m[1], from: off };
        else if ((m = END_RE.exec(ln)) && open && open.name === m[1]) { res.push({ name: open.name, from: open.from, to: off + lines[i].length }); open = null; }
      }
      off += lines[i].length + 1;
    }
    return res;
  }

  function find(src) {
    src = String(src);
    var lits = scan(src), blocks = blockRanges(src), out = [];
    for (var i = 0; i < lits.length; i++) {
      var l = lits[i], text = src.slice(l.start, l.end), name = nameOf(text);
      if (!name) continue;
      var blk = null;
      for (var b = 0; b < blocks.length; b++) if (l.start > blocks[b].from && l.end < blocks[b].to) { blk = blocks[b]; break; }
      out.push({ name: name, call: l.call, line: l.line, start: l.start, end: l.end, text: text, inBlock: !!blk, block: blk ? blk.name : '', fn: l.fn });
    }
    return out;
  }

  function replace(src, item, newText) {
    src = String(src); newText = String(newText);
    if (!item || typeof item.start !== 'number' || typeof item.end !== 'number') return { src: null, error: 'no tune given' };
    if (newText.indexOf('"""') >= 0) return { src: null, error: 'the tune text holds three quotes in a row, which would end the string' };
    if (item.start < 0 || item.end > src.length || item.end < item.start || src.slice(item.start, item.end) !== item.text) return { src: null, error: 'the source has changed since the tune was found: find it again' };
    return { src: src.slice(0, item.start) + newText + src.slice(item.end), error: null };
  }

  EP.MusicFind = { find: find, replace: replace, nameOf: nameOf };
})(typeof window !== 'undefined' ? window : globalThis);
