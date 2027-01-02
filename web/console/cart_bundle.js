/* EP.CartBundle: joins a multi-file cart into the one source the core compiles, and splits it back.
 *   bundle({ files: {path: text}, entry }) -> { text, bytes, map, rows, ok, included, perFile }
 *   lookup(map, bundleLine) -> { path, line, shift? } | null    (shift: add it to a column)
 *   split(text, entry) -> { files, entry, split }
 * Import rules are src/import.cpp's: a line counts only when it starts in code. Inlined files sit between
 * begin/end marker lines; a repeat or a cycle leaves one skip line, so split() can rebuild the files (it writes
 * import lines back in the plain form `import "x.ember";`). One file without imports comes out unchanged.
 * rows are in file coordinates; kind 'import' blocks the load, 'warn' marks a cycle.
 * A cart whose entry file says `// @cart.bundle: bare` among its first lines is joined without its // comments (all but the entry's
 * leading comment block, and the lines the tools read: `// @tune ...`, `// @map ...`, `// @board ...`): its text counts toward the size limit without them. Every line stays, so a line number of an error is
 * the line of the file, and a bare text splits into bare files that join into the same text again.
 * A slim text (slim, unslim, below) is a joined text without the spaces its lines begin with. The shipped games are delivered so, and any cart whose joined text
 * would be over the console's limit otherwise. Its last line says so and holds what the rule cannot know: split() and unslim() give back the text byte for byte.
 * Nothing that starts inside a string or a comment is touched, no line is added before the last, and map.lost has the spaces each line lost: the column of a
 * message is the one in the file (shiftAt). */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};

  var MAX_BYTES = 1048576;         // kMaxSourceBytes (console/core/ember_console.hpp)
  var MAX_ROWS_PER_KIND = 50;      // the core stops at 50 errors too
  var MAX_DEPTH = 64;              // MAX_IMPORT_DEPTH (src/import.cpp)
  var NAME_RE = /^[a-z0-9_-]+\.ember$/;
  var MAX_NAME_CHARS = 64;         // the longest name a link, an import or a new file may carry; stored carts keep what they have
  // same class as the C++ regex's \s (ECMAScript std::regex: space, \t \n \v \f \r), not JS's wider \s
  var IMPORT_RE = /^[ \t\n\v\f\r]*import[ \t\n\v\f\r]+"([^"]+)"[ \t\n\v\f\r]*;[ \t\n\v\f\r]*$/;
  var BEGIN_RE = /^\/\/ --- begin import: (.+) ---$/;
  var END_RE = /^\/\/ --- end import: (.+) ---$/;
  var SKIP_RE = /^\/\/ --- import skipped \(already included\): (.+) ---$/;

  function validName(n) { return typeof n === 'string' && NAME_RE.test(n); }
  function shareableName(n) { return validName(n) && n.length <= MAX_NAME_CHARS; }
  function has(o, k) { return Object.prototype.hasOwnProperty.call(o, k); }

  // ---- the scanner (src/import.cpp ScanState / scan_line) ----
  var CODE = 0, BLOCK = 1, PLAIN = 2, RAW = 3, FSTR = 4;
  // rule: null, or the brackets that are open and the last sign of the code for the rule of the indentation (newRule, below)
  function newScan() { return { mode: CODE, fbrace: 0, fnested: false, rule: null }; }
  var CHAR_RE = /^'(?:\\x[0-9a-fA-F]{2}|\\[\x00-\x7f]|[^'\\\x80-\uffff])'/;   // 'A', '\n', '\x41': a quote in one opens no string
  function isAlnum(c) { return (c >= 48 && c <= 57) || (c >= 65 && c <= 90) || (c >= 97 && c <= 122) || c === 95; }
  function scanLine(line, st) {
    var n = line.length, i = 0, c, d, k, rule = st.rule, m;
    while (i < n) {
      if (st.mode === CODE) {
        c = line.charCodeAt(i);
        if (c === 32 || c === 9 || c === 13) { i++; continue; }
        if (c === 47) {                                                                       // /
          d = line.charCodeAt(i + 1);
          if (d === 47) return;
          if (d === 42) { st.mode = BLOCK; i += 2; continue; }
        }
        if (rule) { rule.last = c; rule.any = true; }
        if (isAlnum(c)) {
          if (c === 102 && line.charCodeAt(i + 1) === 34) { st.mode = FSTR; st.fbrace = 0; st.fnested = false; i += 2; continue; }    // f"
          if (c === 114 && line.charCodeAt(i + 1) === 34 && line.charCodeAt(i + 2) === 34 && line.charCodeAt(i + 3) === 34) { st.mode = RAW; i += 4; continue; }    // r"""
          do i++; while (i < n && isAlnum(line.charCodeAt(i)));
          continue;
        }
        if (c === 34) { st.mode = PLAIN; i++; continue; }                                     // "
        if (c === 39 && (m = CHAR_RE.exec(line.substr(i, 6)))) { i += m[0].length; continue; }  // '
        if (rule) {
          if (c === 40 || c === 91 || c === 123) rule.open.push({ at: rule.cur, inner: -1, curly: c === 123 });    // ( [ {
          else if (c === 41 || c === 93 || c === 125) rule.open.pop();                                             // ) ] }
        }
        i++;
        continue;
      }
      if (st.mode === BLOCK || st.mode === RAW) {
        d = st.mode === BLOCK ? '*/' : '"""';
        k = line.indexOf(d, i);
        if (k < 0) return;
        st.mode = CODE; i = k + d.length;
        continue;
      }
      c = line.charAt(i);
      if (st.mode === PLAIN) {
        if (c === '\\') { i += 2; continue; }
        if (c === '"') st.mode = CODE;
      } else if (st.fnested) {                                                                // FSTR, a string in its braces
        if (c === '\\') { i += 2; continue; }
        if (c === '"') st.fnested = false;
      } else if (st.fbrace === 0) {
        if (c === '"') st.mode = CODE;
        else if ((c === '{' || c === '}') && line.charAt(i + 1) === c) i++;
        else if (c === '{') st.fbrace = 1;
      } else if (c === '"') st.fnested = true;
      else if (c === '{') st.fbrace++;
      else if (c === '}') st.fbrace--;
      i++;
    }
  }

  // The lines of a text as std::getline sees them: split on LF, and a final LF does not start a new line.
  function splitLines(text) {
    if (text === '') return [];
    var a = text.split('\n');
    if (a[a.length - 1] === '') a.pop();
    return a;
  }

  function utf8Len(s) {
    var n = 0, c, d;
    for (var i = 0; i < s.length; i++) {
      c = s.charCodeAt(i);
      if (c < 0x80) n += 1;
      else if (c < 0x800) n += 2;
      else if (c >= 0xd800 && c <= 0xdbff && i + 1 < s.length && (d = s.charCodeAt(i + 1)) >= 0xdc00 && d <= 0xdfff) { n += 4; i++; }
      else n += 3;
    }
    return n;
  }

  // ---- bare lines: a cart that leaves its // comments out of the joined text ----
  var BARE_RE = /^[ \t]*\/\/[ \t]*@cart\.bundle[ \t]*:[ \t]*bare[ \t]*$/;
  function wantsBare(entryText) {
    var lines = splitLines(String(entryText).slice(0, 8192));
    for (var i = 0; i < lines.length && i < 32; i++) {
      if (BARE_RE.test(lines[i])) return true;
      if (lines[i] !== '' && !/^[ \t]*\/\//.test(lines[i])) return false;
    }
    return false;
  }
  // the line without its // comment (and without the blanks before it); st is the scan state the line starts in and is not moved
  var TOOL_RE = /^[ \t]*\/\/[ \t]*@(?:tune|map|board)\b/;   // the marks of a tune (music_kit.js) and of a tile map (ide_tilemap.js), and the names of the scoreboards (board_words.js): without them the Music and Map panels would find nothing in the joined text
  function bareLine(line, st) {
    for (var k = line.indexOf('//'); k >= 0; k = line.indexOf('//', k + 1)) {
      var p = { mode: st.mode, fbrace: st.fbrace, fnested: st.fnested };
      scanLine(line.slice(0, k), p);
      if (p.mode === CODE) return line.slice(0, k).replace(/[ \t]+$/, '');
    }
    return line;
  }
  // a whole file, for whoever compares a file with what came out of a bare bundle; head: keep its leading comment block (the entry file)
  function bareText(text, head) {
    var lines = splitLines(text), st = newScan(), lead = !!head;
    for (var i = 0; i < lines.length; i++) {
      var line = lines[i];
      if (lead && !/^[ \t]*\/\//.test(line)) lead = false;
      if (!lead && !(st.mode === CODE && (isMarker(line) || SLIM_RE.test(line) || TOOL_RE.test(line)))) lines[i] = bareLine(line, st);   // (a joined text joined again keeps its markers)
      scanLine(line, st);
    }
    return lines.length ? lines.join('\n') + (text.charAt(text.length - 1) === '\n' ? '\n' : '') : text;
  }

  // ---- slim: a text without the spaces its lines begin with, and back ----
  // Only a line that starts in code loses its spaces; a line that starts inside a string or a comment stays as it is, and so does one that begins with another blank,
  // one of blanks alone and one that would read as a marker without them. What is left never begins with a blank, so a line that does was left alone.
  // Coming back, rule 1 says how far each line goes in: by the brackets that are open, as its neighbours do, one step more when a statement goes on. Both ways follow the
  // rule line by line, 51 spaces at the most (a line further in keeps its own); where the text goes its own way, the last line of the slim text says so: (1:CHECK:LIST), LIST a row of [how many lines the rule is right for]
  // [the spaces: a to z are 0 to 25, A to Z 26 to 51], with a - before it when the text has no line end at its end. CHECK is over the slim text: when somebody
  // has changed it, the list does not fit any more and the rule stands alone.
  // Texts with this line are published and signed: rule 1 never changes. Another rule is a number 2 beside it.
  var SLIM_RE = /^\/\/ --- indentation left out \(1:([0-9a-f]{8}):(-?)((?:[0-9]*[a-zA-Z])*)\) ---$/;
  var LETTERS = 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ';
  function newRule() { return { open: [], last: 59, any: false, cur: 0, step: 4, more: false, on: 0, went: -1 }; }
  function isMarker(line) { return line.charAt(0) === '/' && (BEGIN_RE.test(line) || END_RE.test(line) || SKIP_RE.test(line)); }
  function isBlank(c) { return c === ' ' || c === '\t' || c === '\r' || c === '\v' || c === '\f'; }

  // walks over the lines: each(line number, line, guess or -1) gives the spaces the line has in the indented text, and for a line with guess -1 its answer is not asked for.
  // (body: the line without blanks at its start)
  function walk(lines, each) {
    var st = newScan(), r = st.rule = newRule();
    for (var i = 0; i < lines.length; i++) {
      var line = lines[i], code = st.mode === CODE, at = 0, body, k, n, c, top, going, guess, own, note;
      while (at < line.length && isBlank(line.charAt(at))) at++;
      r.cur = 0; r.any = false;
      if (!code || at === line.length || (at === 0 && isMarker(line))) { scanLine(line, st); each(i, line, -1); }
      else {
        body = at ? line.slice(at) : line;
        for (k = 0, n = 0; k < body.length; k++) {                 // how many brackets the line closes before anything else
          c = body.charAt(k);
          if (c === ')' || c === ']' || c === '}') n++;
          else if (c !== ' ') break;
        }
        note = body.charAt(0) === '/' && (body.charAt(1) === '/' || body.charAt(1) === '*');
        top = r.open.length ? r.open[r.open.length - 1] : null;
        going = false;
        if (n) guess = r.open.length >= n ? r.open[r.open.length - n].at : 0;
        else if (r.more && (!top || top.curly)) { going = true; guess = r.went >= 0 ? r.went : r.on + r.step; }
        else guess = !top ? 0 : top.inner >= 0 ? top.inner : top.at + r.step;
        if (guess >= LETTERS.length) guess = LETTERS.length - 1;          // no line goes in further: a text that opens ten thousand brackets stays small
        own = each(i, line, guess);
        if (!note) {
          if (going) r.went = own;
          else {
            r.went = -1; r.on = own;
            if (!n && top) {
              if (top.curly && top.inner < 0 && own > top.at) r.step = own - top.at;
              top.inner = own;
            }
          }
        }
        r.cur = own;
        scanLine(line, st);
      }
      if (r.any) {
        c = r.last;
        r.more = !(c === 59 || c === 123 || c === 125 || c === 44 || (code && body && body.charAt(0) === '@'));   // ; { } ,
        if (!r.more) r.went = -1;
      }
      body = '';
    }
  }

  // over the letters below 128 only, so that a program that reads bytes gets the same number
  function checkOf(text) {
    var h = 0x811c9dc5, c;
    for (var i = 0; i < text.length; i++) { c = text.charCodeAt(i); if (c < 128) h = Math.imul(h ^ c, 0x01000193); }
    return ('0000000' + (h >>> 0).toString(16)).slice(-8);
  }

  // the last line of a slim text, apart: { text, list, whole } or null
  function slimTail(text) {
    if (typeof text !== 'string') return null;
    var end = text.charAt(text.length - 1) === '\n' ? text.length - 1 : text.length, from = end > 0 ? text.lastIndexOf('\n', end - 1) + 1 : 0;
    if (text.charAt(from) !== '/') return null;
    var m = SLIM_RE.exec(text.slice(from, end));
    if (!m) return null;
    var rest = text.slice(0, from);
    return { text: m[2] ? rest.slice(0, -1) : rest, list: m[3], whole: m[1] === checkOf(rest) };
  }
  function isSlim(text) { return slimTail(text) !== null; }

  // { text, shift, lines }: shift[i] is the number of spaces line i + 1 lost. A slim text is made indented first
  function slimOf(text) {
    text = unslim(text);
    var open = text !== '' && text.charAt(text.length - 1) !== '\n', lines = splitLines(text), shift = new Uint8Array(lines.length), list = '', run = 0, out = new Array(lines.length);
    walk(lines, function (i, line, guess) {
      var at = 0;
      out[i] = line;
      if (guess < 0) return 0;
      while (isBlank(line.charAt(at))) at++;
      for (var k = 0; k < at; k++) if (line.charAt(k) !== ' ') return at;
      if (at) {
        var body = line.slice(at);
        if (at >= LETTERS.length || isMarker(body)) return at;
        out[i] = body; shift[i] = at;
      }
      if (guess === at) run++;
      else { list += (run ? String(run) : '') + LETTERS.charAt(at); run = 0; }
      return at;
    });
    var t = lines.length ? out.join('\n') + '\n' : '';
    return { text: t + '// --- indentation left out (1:' + checkOf(t) + ':' + (open ? '-' : '') + list + ') ---\n', shift: shift, lines: lines.length };
  }
  function slim(text) { return slimOf(text).text; }

  // the indented text of a slim one; any other text comes back as it is
  function unslim(text) {
    var tail = slimTail(text);
    if (!tail) return text;
    var lines = splitLines(tail.text), out = new Array(lines.length), list = tail.whole ? tail.list : '', p = 0, run = 0;
    function next() {                                       // how many lines the rule is right for; -1: to the end
      var from = p;
      while (p < list.length && list.charCodeAt(p) < 58) p++;
      run = p < list.length ? (p > from ? parseInt(list.slice(from, p), 10) : 0) : -1;
    }
    next();
    walk(lines, function (i, line, guess) {
      var at = 0;
      out[i] = line;
      if (guess < 0) return 0;
      if (isBlank(line.charAt(0))) { while (isBlank(line.charAt(at))) at++; return at; }
      if (run === 0) { at = LETTERS.indexOf(list.charAt(p++)); next(); }
      else { at = guess; if (run > 0) run--; }
      if (at) out[i] = ' '.repeat(at) + line;
      return at;
    });
    return lines.length ? out.join('\n') + (tail.text.charAt(tail.text.length - 1) === '\n' ? '\n' : '') : '';
  }

  // ---- the line map ----
  // the spaces a line of a slim text lost (0 in any other text): what is added to a column of the joined text
  function shiftAt(map, bundleLine) { return (map && map.lost && map.lost[bundleLine - 1]) || 0; }
  // lookup(map, bundleLine) -> { path, line } or null (line 0 and lines past the end have no file line); with shift where the line lost spaces
  function lookup(map, bundleLine) {
    if (!map || !(bundleLine >= 1)) return null;
    var lo = 0, hi = map.length - 1, best = -1, mid;
    while (lo <= hi) {
      mid = (lo + hi) >> 1;
      if (map[mid].bundleLine <= bundleLine) { best = mid; lo = mid + 1; } else hi = mid - 1;
    }
    if (best < 0) return null;
    var s = map[best];
    if (bundleLine >= s.bundleLine + s.count) return null;
    var at = { path: s.path, line: s.fileLine + (bundleLine - s.bundleLine) }, lost = shiftAt(map, bundleLine);
    if (lost) at.shift = lost;
    return at;
  }

  // ---- bundle ----
  // opts.slim: true makes the text slim (the shipped games), false never, and left out it is slim only when it would be over the limit otherwise
  // The last few results are kept: opening a game asks for the same one four times (its files, the text for the console, the files a tab list greys out), 50 ms each for the
  // largest game on a desktop. The same means: every file the same letter by letter, in the same order.
  var kept = [], KEEP = 3;
  function bundle(opts) {
    var files = (opts && opts.files) || {}, names = Object.keys(files), i, k, r = null;
    for (i = 0; i < kept.length && !r; i++) {
      k = kept[i];
      if (k.entry === (opts && opts.entry) && k.slim === (opts && opts.slim) && k.names.length === names.length && k.names.every(function (n, j) { return n === names[j] && k.texts[j] === files[n]; })) { r = k.result; kept.splice(i, 1); }
    }
    if (!r) { r = join(opts); k = { entry: opts && opts.entry, slim: opts && opts.slim, names: names, texts: names.map(function (n) { return files[n]; }), result: r }; }
    kept.unshift(k);
    if (kept.length > KEEP) kept.pop();
    var out = {}, f;
    for (f in r) out[f] = f !== 'map' && Array.isArray(r[f]) ? r[f].slice() : r[f];   // (what a caller does to his lists is his own; the map of lines is never changed)
    return out;
  }
  function join(opts) {
    var files = (opts && opts.files) || {};
    var entry = opts && opts.entry;
    var rows = [], out = [], map = [], perFile = {}, included = [], matches = 0;
    var seen = {}, onStack = {};
    var bare = !!entry && has(files, entry) && typeof files[entry] === 'string' && wantsBare(files[entry]);

    var shown = { import: 0, warn: 0 }, dropped = { import: 0, warn: 0 };
    function row(kind, path, line, col, msg) {
      if (shown[kind] >= MAX_ROWS_PER_KIND) { dropped[kind]++; return; }
      shown[kind]++;
      rows.push({ kind: kind, path: path, line: line, col: col, msg: msg });
    }
    function closingRows(entryPath) {
      if (dropped.import) rows.push({ kind: 'import', path: entryPath, line: 1, col: 1, msg: 'and ' + dropped.import + ' more import problems' });
      if (dropped.warn) rows.push({ kind: 'warn', path: entryPath, line: 1, col: 1, msg: 'and ' + dropped.warn + ' more import cycles' });
    }
    function emit(text, path, fileLine) {
      var bl = out.length + 1, last = map.length ? map[map.length - 1] : null;
      out.push(text);
      perFile[path] = (perFile[path] || 0) + utf8Len(text) + 1;
      if (last && last.path === path && last.fileLine + last.count === fileLine && last.bundleLine + last.count === bl) last.count++;
      else map.push({ bundleLine: bl, path: path, fileLine: fileLine, count: 1 });
    }

    function inline(path, depth, importer, importLine) {
      var text = files[path];
      if (depth > 0) text = text.replace(/\r\n/g, '\n');
      if (bare) text = bareText(text, depth === 0);
      var lines = splitLines(text), st = newScan(), i, line, m, name, startsInCode, col;
      for (i = 0; i < lines.length; i++) {
        line = lines[i];
        startsInCode = st.mode === CODE;
        m = startsInCode ? IMPORT_RE.exec(line) : null;
        if (!m) { scanLine(line, st); emit(line, path, i + 1); continue; }
        matches++;
        name = m[1];
        col = line.search(/[^ \t\n\v\f\r]/) + 1;
        if (!validName(name)) {
          row('import', path, i + 1, col, 'import "' + name + '": a cart file name is lowercase letters, digits, _ and - followed by .ember (no folders)');
          emit(line, path, i + 1);
        } else if (!has(files, name) || typeof files[name] !== 'string') {
          row('import', path, i + 1, col, 'import "' + name + '": no such file in the cart');
          emit(line, path, i + 1);
        } else if (onStack[name]) {
          row('warn', path, i + 1, col, 'import cycle: ' + name + ' is already being included, the import is skipped');
          emit('// --- import skipped (already included): ' + name + ' ---', path, i + 1);
        } else if (seen[name]) {
          emit('// --- import skipped (already included): ' + name + ' ---', path, i + 1);
        } else if (depth + 1 > MAX_DEPTH) {
          row('import', path, i + 1, col, 'import "' + name + '": imports are nested more than ' + MAX_DEPTH + ' levels deep');
          emit(line, path, i + 1);
        } else {
          seen[name] = true; onStack[name] = true; included.push(name);
          emit('// --- begin import: ' + name + ' ---', path, i + 1);
          inline(name, depth + 1, path, i + 1);
          emit('// --- end import: ' + name + ' ---', path, i + 1);
          onStack[name] = false;
        }
      }
      if (depth > 0 && (st.mode === BLOCK || st.mode === RAW)) {
        row('import', importer, importLine, 1, path + ' ends inside a block comment or raw string');
      }
    }

    var text, entryText;
    if (!validName(entry) || !has(files, entry) || typeof files[entry] !== 'string') {
      row('import', validName(entry) ? entry : 'main.ember', 1, 1, 'the entry file ' + String(entry) + ' is missing or its name is not valid');
      return { text: '', bytes: 0, map: [], rows: rows, ok: false, included: [], perFile: {} };
    }
    entryText = files[entry];
    seen[entry] = true; onStack[entry] = true; included.push(entry);
    inline(entry, 0, null, 0);
    if (matches === 0) {
      // identity: the one file, untouched (no markers, no added final newline)
      text = bare ? bareText(entryText, true) : entryText;
      perFile = {}; perFile[entry] = utf8Len(text);
    } else {
      text = out.length ? out.join('\n') + '\n' : '';
    }
    var bytes = utf8Len(text), without = '';
    if (opts.slim || (bytes > MAX_BYTES && opts.slim !== false)) {
      var thin = slimOf(text), less = utf8Len(thin.text);
      if (opts.slim || less < bytes) {
        text = thin.text; map.lost = thin.shift; map.lines = thin.lines;
        bytes = less; without = ' without its indentation';
      }
    }
    if (bytes > MAX_BYTES) {
      var parts = [], k;
      for (k in perFile) if (has(perFile, k)) parts.push(k + ' ' + perFile[k]);
      rows.push({ kind: 'import', path: entry, line: 1, col: 1, msg: 'the bundle is ' + bytes + ' bytes' + without + ', over the ' + MAX_BYTES + ' byte limit (' + parts.join(', ') + ')' });
    }
    closingRows(entry);
    var ok = true;
    for (var r = 0; r < rows.length; r++) if (rows[r].kind === 'import') ok = false;
    return { text: text, bytes: bytes, map: map, rows: rows, ok: ok, included: included, perFile: perFile };
  }

  // ---- split (2.8, D13): a marked bundle back into files, only when markers balance and names are valid ----
  function split(text, entry) {
    entry = entry || 'main.ember';
    text = unslim(text);
    var one = { files: {}, entry: entry, split: false };
    one.files[entry] = text;
    if (!validName(entry) || typeof text !== 'string') return one;
    var lines = splitLines(text), st = newScan(), stack = [{ name: entry, lines: [] }], files = {}, names = {}, any = false;
    names[entry] = true;
    for (var i = 0; i < lines.length; i++) {
      var line = lines[i], m = null, top = stack[stack.length - 1];
      if (st.mode === CODE && line.charAt(0) === '/') {
        if ((m = BEGIN_RE.exec(line))) {
          if (!validName(m[1]) || has(names, m[1])) return one;
          names[m[1]] = true; any = true;
          top.lines.push('import "' + m[1] + '";');
          stack.push({ name: m[1], lines: [] });
          continue;
        }
        if ((m = END_RE.exec(line))) {
          if (stack.length < 2 || top.name !== m[1]) return one;
          stack.pop();
          files[top.name] = top.lines.length ? top.lines.join('\n') + '\n' : '';
          continue;
        }
        if ((m = SKIP_RE.exec(line))) {
          if (!validName(m[1]) || !has(names, m[1])) return one;
          any = true;
          top.lines.push('import "' + m[1] + '";');
          continue;
        }
      }
      scanLine(line, st);
      top.lines.push(line);
    }
    if (stack.length !== 1 || !any) return one;
    files[entry] = stack[0].lines.length ? stack[0].lines.join('\n') + (text.charAt(text.length - 1) === '\n' ? '\n' : '') : '';
    return { files: files, entry: entry, split: true };
  }

  // the import lines the bundler honours in one file: [{ line, name }], line 1-based
  function importRefs(text) {
    var lines = splitLines(text), st = newScan(), out = [], m;
    for (var i = 0; i < lines.length; i++) {
      m = st.mode === CODE ? IMPORT_RE.exec(lines[i]) : null;
      if (m) out.push({ line: i + 1, name: m[1] });
      else scanLine(lines[i], st);
    }
    return out;
  }

  // text with every honoured import of `from` pointing at `to`; { text, count }
  function retarget(text, from, to) {
    var refs = importRefs(text), lines = text.split('\n'), count = 0;
    refs.forEach(function (r) {
      if (r.name !== from) return;
      lines[r.line - 1] = lines[r.line - 1].replace('"' + from + '"', function () { return '"' + to + '"'; });
      count++;
    });
    return { text: count ? lines.join('\n') : text, count: count };
  }

  EP.CartBundle = {
    MAX_BYTES: MAX_BYTES, MAX_DEPTH: MAX_DEPTH,
    bundle: bundle, lookup: lookup, split: split, validName: validName, shareableName: shareableName, MAX_NAME_CHARS: MAX_NAME_CHARS, importRefs: importRefs, retarget: retarget,
    wantsBare: wantsBare, bareText: bareText, slim: slim, unslim: unslim, isSlim: isSlim, shiftAt: shiftAt,
    newScan: newScan, scanLine: scanLine, splitLines: splitLines, utf8Len: utf8Len
  };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.CartBundle;
})();
