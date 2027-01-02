/* EP.Sprite (pure, no DOM): the engine of the sprite editor plus its editor hook part
 * (docs/planning/plan_SPRITE_EDITOR.md 2.1-2.7). The cart text stays the only truth: this file finds a
 * sprite(r"""...""", id) call, parses and writes its rows exactly like the device does, plans where a new block can
 * be inserted so that the cart still compiles, and offers the grid operations the panel needs.
 *
 * Conventions:
 *  - a grid is g = { w, h, px: Uint8Array(w * h) }; a pixel is 0..15 or 255 (clear, written as '.');
 *  - a point list is an array of [x, y] pairs; grid operations return new grids and never change their input;
 *  - offsets are indexes into the cart text; lines are 0-based unless a field says 1-based.
 * The hook part at the bottom registers through EP.IDE.register. At load this file touches no DOM; the chip button
 * is created the first time it is shown. ASCII only. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});

  var CLEAR = 255, MAX_DIM = 32, MAX_IDS = 64, MAX_BODY = 8192, MAX_SRC = 1048576, LIT_WARN = 28000, LIT_CAP = 32768;
  var NO_SPOT = 'Put the caret on a line inside a function (one that @entry and @on_reload both call), then try again.';

  // ---- text helpers ---------------------------------------------------------------------------------------------
  // the UTF-8 length of a string (a lone surrogate encodes as U+FFFD, 3 bytes); no TextEncoder in a bare vm context
  function utf8Len(s) {
    var n = 0, i = 0, len = s.length;
    for (; i < len; i++) {
      var c = s.charCodeAt(i);
      if (c < 0x80) n += 1;
      else if (c < 0x800) n += 2;
      else if (c >= 0xd800 && c <= 0xdbff && i + 1 < len && (s.charCodeAt(i + 1) & 0xfc00) === 0xdc00) { n += 4; i++; }
      else n += 3;
    }
    return n;
  }
  // the first UTF-8 byte of the non-ASCII character at s[i] (what the device reports as "bad byte")
  function firstByte(s, i) {
    var c = s.charCodeAt(i);
    if (c < 0x800) return 0xc0 | (c >> 6);
    if (c >= 0xd800 && c <= 0xdbff && i + 1 < s.length && (s.charCodeAt(i + 1) & 0xfc00) === 0xdc00) {
      var cp = 0x10000 + ((c - 0xd800) << 10) + (s.charCodeAt(i + 1) - 0xdc00);
      return 0xf0 | (cp >> 18);
    }
    if (c >= 0xd800 && c <= 0xdfff) return 0xef;      // a lone surrogate becomes U+FFFD = EF BF BD
    return 0xe0 | (c >> 12);
  }
  function hexval(c) {
    if (c >= 48 && c <= 57) return c - 48;
    if (c >= 97 && c <= 102) return c - 87;
    if (c >= 65 && c <= 70) return c - 55;
    if (c === 46) return CLEAR;
    return -1;
  }
  function badMsg(body, i) {
    var c = body.charCodeAt(i), b = c < 0x80 ? c : firstByte(body, i);
    if (b >= 32 && b <= 126) return "bad char '" + String.fromCharCode(b) + "' (use 0-9 a-f or .)";
    return 'bad byte 0x' + (b < 16 ? '0' : '') + b.toString(16) + ' (use 0-9 a-f or .)';
  }
  function lineIdx(starts, off) {
    var lo = 0, hi = starts.length - 1;
    while (lo < hi) { var m = (lo + hi + 1) >> 1; if (starts[m] <= off) lo = m; else hi = m - 1; }
    return lo;
  }
  function leadOf(s) { var i = 0; while (i < s.length && (s.charCodeAt(i) === 32 || s.charCodeAt(i) === 9)) i++; return s.slice(0, i); }
  function lineLead(text, off) { var ls = text.lastIndexOf('\n', off - 1) + 1; return leadOf(text.slice(ls, ls + 200)); }

  // ---- 2.3 parse: mirrors n_sprite in console/core/console_device.cpp ------------------------------------------
  function fail(msg) { return { ok: false, msg: msg }; }
  function lenCheck(body) {
    var len = utf8Len(body);
    if (len <= 0) return 'empty';
    if (len > MAX_BODY) return 'source too large (max 8192 bytes)';
    return '';
  }
  function parse(body) {
    var bad = lenCheck(body);
    if (bad) return fail(bad);
    var px = new Uint8Array(MAX_DIM * MAX_DIM), x = 0, rows = 0, width = 0, n = body.length, i = 0;
    for (; i < n; i++) {
      var c = body.charCodeAt(i);
      if (c === 10 || c === 13) {
        if (x === 0) continue;                                   // an empty row is skipped
        if (rows === 0) width = x;
        else if (x !== width) return fail('row ' + (rows + 1) + ' has ' + x + ' px, expected ' + width);
        rows++; x = 0; continue;
      }
      if (c === 32 || c === 9) continue;
      var v = c < 128 ? hexval(c) : -1;
      if (v < 0) return fail(badMsg(body, i));
      if (x >= MAX_DIM) return fail('row ' + (rows + 1) + ' is wider than 32 px');
      if (rows >= MAX_DIM) return fail('taller than 32 rows');
      px[rows * MAX_DIM + x] = v; x++;
    }
    if (x > 0) {
      if (rows === 0) width = x;
      else if (x !== width) return fail('row ' + (rows + 1) + ' has ' + x + ' px, expected ' + width);
      rows++;
    }
    if (rows === 0) return fail('empty');
    var g = new Uint8Array(width * rows), y = 0;
    for (; y < rows; y++) for (var xx = 0; xx < width; xx++) g[y * width + xx] = px[y * MAX_DIM + xx];
    var lay = layoutOf(body);
    return { ok: true, w: width, h: rows, px: g, canon: lay.canon, indent: lay.indent, closer: lay.closer };
  }
  // 2.1: is BODY exactly "\n" + I + P1 + "\n" + ... + I + Ph + "\n" + C ? (the body already parsed, so widths agree)
  function layoutOf(body) {
    var none = { canon: false, indent: '', closer: '' };
    if (body.charCodeAt(0) !== 10) return none;
    var last = body.lastIndexOf('\n');
    if (last < 1) return none;
    var closer = body.slice(last + 1);
    if (!/^[ \t]*$/.test(closer)) return none;
    var rows = body.slice(1, last).split('\n'), indent = leadOf(rows[0]), k = 0;
    for (; k < rows.length; k++) {
      var r = rows[k];
      if (r.slice(0, indent.length) !== indent || !/^[0-9a-f.]+$/.test(r.slice(indent.length))) return none;
    }
    return { canon: true, indent: indent, closer: closer };
  }
  function serialize(g, indent, closer) {
    indent = indent || ''; closer = closer || '';
    var out = '\n', x, y;
    for (y = 0; y < g.h; y++) {
      var r = '';
      for (x = 0; x < g.w; x++) { var v = g.px[y * g.w + x]; r += v === CLEAR ? '.' : v.toString(16); }
      out += indent + r + '\n';
    }
    return out + closer;
  }
  // the 2.1 non-canonical rule: the leading whitespace of the line holding the word sprite, plus four spaces for rows
  function relayout(text, block) {
    var lead = lineLead(text, block.call[0]);
    return { indent: lead + '    ', closer: lead };
  }

  // ---- 2.6 rowsLoose / padRows (the Pad rows repair) -----------------------------------------------------------
  function loose(body) {
    var bad = lenCheck(body);
    if (bad) return fail(bad);
    var rows = [], cur = '', cnt = 0, cropped = false, n = body.length, i = 0, w = 0;
    function endRow() { if (cnt > 0) { rows.push(cur); if (cur.length > w) w = cur.length; } cur = ''; cnt = 0; }
    for (; i < n; i++) {
      var c = body.charCodeAt(i);
      if (c === 10 || c === 13) { endRow(); continue; }
      if (c === 32 || c === 9) continue;
      var v = c < 128 ? hexval(c) : -1;
      if (v < 0) return fail(badMsg(body, i));
      if (rows.length >= MAX_DIM) return fail('taller than 32 rows');
      if (cnt >= MAX_DIM) { cropped = true; cnt++; continue; }
      cur += v === CLEAR ? '.' : v.toString(16); cnt++;
    }
    endRow();
    if (!rows.length) return fail('empty');
    return { ok: true, rows: rows, w: w, cropped: cropped };
  }
  function rowsLoose(body) {
    var r = loose(body);
    return r.ok ? { ok: true, rows: r.rows, w: r.w } : r;
  }
  function padRows(body) {
    var p = parse(body);
    if (p.ok) return null;
    if (!/^row \d+ has \d+ px, expected \d+$/.test(p.msg) && !/^row \d+ is wider than 32 px$/.test(p.msg)) return null;
    var r = loose(body);
    if (!r.ok) return null;
    var g = make(r.w, r.rows.length, CLEAR), y = 0, x;
    for (; y < r.rows.length; y++) {
      for (x = 0; x < r.rows[y].length; x++) { var ch = r.rows[y].charAt(x); g.px[y * r.w + x] = ch === '.' ? CLEAR : parseInt(ch, 16); }
    }
    g.cropped = r.cropped;           // extra: the panel labels the action "(crop to 32)" when true
    return g;
  }

  // ---- 2.2 recognising a sprite block --------------------------------------------------------------------------
  // block := ID("sprite") "(" RAW "," EXPR ")" over EP.Sym.scan tokens. toks may be a window of the text: base is
  // the offset of the window in the whole text and baseLine the 0-based line it starts on.
  function matchBlocks(text, toks, base, baseLine) {
    var out = [], nextNl = text.indexOf('\n'), ln = baseLine || 0, i = 0, n = toks.length;
    function lineAt(off) { while (nextNl >= 0 && nextNl < off) { ln++; nextNl = text.indexOf('\n', nextNl + 1); } return ln; }
    for (; i < n; i++) {
      var t = toks[i];
      if (t.k !== 'id' || t.t !== 'sprite') continue;
      if (i > 0 && toks[i - 1].k === 'p' && toks[i - 1].t === '.') continue;      // method sugar is not a block
      var op = toks[i + 1], raw = toks[i + 2], cm = toks[i + 3];
      if (!op || op.t !== '(' || !raw || raw.k !== 'str' || !cm || cm.t !== ',') continue;
      if (raw.e - raw.s < 7 || text.substr(raw.s, 4) !== 'r"""' || text.substr(raw.e - 3, 3) !== '"""') continue;
      var d = 0, j = i + 4;
      for (; j < n; j++) {
        var u = toks[j];
        if (u.k !== 'p') continue;
        if (u.t === '(' || u.t === '[' || u.t === '{') d++;
        else if (u.t === ')' || u.t === ']' || u.t === '}') { if (d === 0) break; d--; }
      }
      if (j >= n || toks[j].t !== ')' || j === i + 4) continue;                      // EXPR is one or more tokens
      var ex0 = toks[i + 4].s, ex1 = toks[j - 1].e;
      out.push({
        call: [t.s + base, toks[j].e + base], open: raw.s + base, body: [raw.s + 4 + base, raw.e - 3 + base],
        idText: text.slice(ex0, ex1).trim(), idRange: [ex0 + base, ex1 + base], line: lineAt(t.s) + 1
      });
    }
    return out;
  }
  function scanAll(text, toks) { return matchBlocks(text, toks || EP.Sym.scan(text), 0, 0); }

  var SPRITE_CALL = /\bsprite\s*\(/;
  // findAt(text, off, hl): the block whose call contains off, on a line from the line of `sprite` through the line of
  // the closing """ (the coverage pinned in 2.2), or null. hl is a highlighter current for text.
  function findAt(text, off, hl) {
    var st = hl.starts(), stIn = hl.stIn, L = lineIdx(st, off);
    if (stIn[L] === 0) {
      var line = hl.lines[L];
      if (!SPRITE_CALL.test(line) && line.indexOf('"""') < 0) return null;
    }
    var O = L;
    if (stIn[L] === 2 || stIn[L] === 3) { while (O > 0 && (stIn[O] === 2 || stIn[O] === 3)) O--; }
    if (stIn[O] !== 0) return null;
    var R = text.indexOf('r"""', st[O]);
    if (R < 0 || lineIdx(st, R) > O + 2) return null;
    var Z = text.indexOf('"""', R + 4);
    if (Z < 0) return null;
    var nLines = st.length;
    for (;;) {                                           // a closer sharing its line with the next opener
      var lz = lineIdx(st, Z), lineEnd = lz + 1 < nLines ? st[lz + 1] - 1 : text.length;
      var R2 = text.indexOf('r"""', Z + 3);
      if (R2 < 0 || R2 >= lineEnd) break;
      var Z2 = text.indexOf('"""', R2 + 4);
      if (Z2 < 0) break;
      Z = Z2;
    }
    var S = Math.max(0, O - 2);
    while (S < O && stIn[S] !== 0) S++;
    var endLine = Math.min(nLines - 1, lineIdx(st, Z) + 2);
    var ws = st[S], we = endLine + 1 < nLines ? st[endLine + 1] : text.length;
    if (we - ws > 12288) we = ws + 12288;
    var win = text.slice(ws, we), blocks = matchBlocks(win, EP.Sym.scan(win), ws, S), k = 0;
    for (; k < blocks.length; k++) {
      var b = blocks[k];
      if (b.call[0] > off || off > b.call[1]) continue;
      var cl = lineIdx(st, b.body[1]);                    // coverage: no later line than the closing """
      if (off <= (cl + 1 < nLines ? st[cl + 1] - 1 : text.length)) return b;
    }
    return null;
  }

  // ---- ids -------------------------------------------------------------------------------------------------------
  var RE_DEC = /^[0-9]+$/, RE_HEX = /^0[xX][0-9a-fA-F]+$/;
  function litNum(s) { return RE_DEC.test(s) || RE_HEX.test(s) ? Number(s) : -1; }
  function resolveId(block, idx) {
    var t = block.idText.trim(), n = litNum(t);
    if (n >= 0) return { id: n, name: '' };
    var sy = idx && idx.byName ? idx.byName.get(t) : null;
    if (sy && sy.kind === 'const') { n = litNum(String(sy.value).trim()); if (n >= 0) return { id: n, name: t }; }
    return { id: -1, name: '' };
  }
  // the sprite blocks of the cart's other files: [{ path, block }], found once per file text
  function otherBlocks(idx) {
    var out = [];
    ((idx && idx.others) || []).forEach(function (o) {
      if (!o.idx.spriteBlocks) o.idx.spriteBlocks = scanAll(o.text, o.idx.toks);
      o.idx.spriteBlocks.forEach(function (b) { out.push({ path: o.path, text: o.text, block: b }); });
    });
    return out;
  }
  // where the other files load their sprites: the function holding most of their sprite calls, { path, fn, line } or null
  function loaderRecord(idx) {
    var by = new Map(), best = null;
    ((idx && idx.others) || []).forEach(function (o) {
      otherBlocks({ others: [o] }).forEach(function (ob) {
        var fn = EP.Sym.fnAt(o.idx, ob.block.open);
        if (!fn) return;
        var key = o.path + '\n' + fn.name, rec = by.get(key) || { n: 0, path: o.path, fn: fn.name, line: fn.line };
        rec.n++; by.set(key, rec);
      });
    });
    by.forEach(function (rec) { if (!best || rec.n > best.n) best = rec; });
    return best;
  }
  function loaderElsewhere(idx) {
    var best = loaderRecord(idx);
    return best ? ' (your sprites are in ' + best.path + ', fn ' + best.fn + ')' : '';
  }
  // the caret has no function to stand in: the error says where the other files load their sprites, and names that place for the form to open
  function noSpot(idx) {
    var home = loaderRecord(idx);
    return home ? { error: NO_SPOT.replace(/[.]$/, '') + '; your sprites are in ' + home.path + ', fn ' + home.fn + '.', elsewhere: { path: home.path, fn: home.fn, line: home.line } } : { error: NO_SPOT };
  }
  function usedIds(blocks, idx) {
    var u = new Int32Array(MAX_IDS), i = 0;
    for (; i < blocks.length; i++) { var r = resolveId(blocks[i], idx); if (r.id >= 0 && r.id < MAX_IDS) u[r.id]++; }
    otherBlocks(idx).forEach(function (o) { var r2 = resolveId(o.block, idx); if (r2.id >= 0 && r2.id < MAX_IDS) u[r2.id]++; });
    return u;
  }
  // where `id` is defined besides `skip` (a block of this file, or null): { line, name, path? } for the last one in this file, else the first in another
  function whereId(id, blocks, idx, skip) {
    var at = null, i = 0, r;
    for (; i < blocks.length; i++) {
      if (skip && blocks[i].open === skip.open) continue;
      r = resolveId(blocks[i], idx);
      if (r.id === id) at = { line: blocks[i].line, name: r.name };
    }
    if (at) return at;
    var others = otherBlocks(idx);
    for (i = 0; i < others.length; i++) {
      r = resolveId(others[i].block, idx);
      if (r.id === id) return { line: others[i].block.line, name: r.name, path: others[i].path };
    }
    return null;
  }
  function lowestFreeId(used) { for (var i = 0; i < MAX_IDS; i++) if (!used[i]) return i; return -1; }

  // ---- literal bytes (2.4 step 4) ----------------------------------------------------------------------------------
  function firstTokAt(toks, off) {
    var lo = 0, hi = toks.length;
    while (lo < hi) { var m = (lo + hi) >> 1; if (toks[m].s < off) lo = m + 1; else hi = m; }
    return lo;
  }
  // the sum over str tokens that start in [range[0], range[1]): length - 7 for raw r"""...""", length - 2 otherwise.
  // toks (optional) is an existing EP.Sym.scan list of the whole text; without it the range is scanned.
  function litBytes(text, range, toks) {
    var sum = 0, i, t;
    if (!toks) {
      var sub = text.slice(range[0], range[1]), ts = EP.Sym.scan(sub);
      for (i = 0; i < ts.length; i++) { t = ts[i]; if (t.k === 'str') sum += strCost(sub, t); }
      return sum;
    }
    for (i = firstTokAt(toks, range[0]); i < toks.length && toks[i].s < range[1]; i++) {
      t = toks[i]; if (t.k === 'str') sum += strCost(text, t);
    }
    return sum;
  }
  function strCost(text, t) {
    var raw = text.substr(t.s, 4) === 'r"""', src = text.slice(t.s, t.e), len = t.e - t.s, c;
    for (var k = 0; k < src.length; k++) if (src.charCodeAt(k) >= 0x80) { len = utf8Len(src); break; }   // UTF-8 bytes, as the compiler counts
    c = raw ? len - 7 : len - 2;
    return c > 0 ? c : 0;
  }
  function litNote(fn, n) {
    if (n > LIT_CAP) return fn + ' will not compile: its string literals need ' + n + ' bytes (limit 32,768); move some sprites into another function';
    if (n >= LIT_WARN) return fn + ' holds ' + n + ' bytes of string literals (keep under 28,000)';
    return '';
  }

  // ---- 2.7 describe ---------------------------------------------------------------------------------------------------
  function describe(text, block, idx, blocks) {
    var r = resolveId(block, idx), fn = EP.Sym.fnAt(idx, block.open), dupLine = 0, dupPath = '', i = 0;
    if (r.id >= 0 && r.id < MAX_IDS) {
      for (; i < blocks.length; i++) {
        if (blocks[i].open === block.open) continue;
        if (resolveId(blocks[i], idx).id === r.id) { dupLine = blocks[i].line; break; }
      }
      if (!dupLine) { var far = whereId(r.id, [], idx, null); if (far) { dupLine = far.line; dupPath = far.path; } }
    }
    return {
      id: r.id, name: r.name, idText: block.idText, dupLine: dupLine, dupPath: dupPath,
      fn: fn ? fn.name : '', fnRange: fn ? [fn.body[0], fn.body[1]] : [0, 0], fnAnns: fn ? fn.anns.slice() : [],
      line: block.line, lit: fn ? litBytes(text, fn.body, idx.toks) : 0, stale: false
    };
  }

  // ---- 2.4 write-back --------------------------------------------------------------------------------------------------
  var srcMemo = { text: null, n: 0 };
  // the bytes of the whole cart: the text plus, in a cart of several files, the rest of the bundle
  function cartBytes(text) {
    if (srcMemo.text !== text) { srcMemo.text = text; srcMemo.n = utf8Len(text); }
    return srcMemo.n + bundleExtra(text);
  }
  function bundleExtra(text) { return EP.Sym && EP.Sym.bundleExtra ? EP.Sym.bundleExtra(text) : 0; }
  // would the cart pass MAX_SRC UTF-8 bytes once the body is replaced by `added`?
  function cartTooBig(text, removedLen, added) {
    var addLen = utf8Len(added);
    if ((text.length + addLen) * 3 + bundleExtra(text) <= MAX_SRC) return false;      // cannot pass the limit even at 3 bytes a char
    return cartBytes(text) - removedLen + addLen > MAX_SRC;
  }
  function writeBack(text, block, g) {
    var bs = block.body[0], be = block.body[1], body = text.slice(bs, be), p = parse(body), indent, closer, reformatted;
    if (p.ok && equal(g, p)) return null;
    if (p.ok && p.canon) { indent = p.indent; closer = p.closer; reformatted = false; }
    else { var lay = relayout(text, block); indent = lay.indent; closer = lay.closer; reformatted = true; }
    var nb = serialize(g, indent, closer);
    if (utf8Len(nb) > MAX_BODY) return { error: 'the sprite text would pass 8,192 bytes' };
    if (cartTooBig(text, utf8Len(body), nb)) return { error: 'the game would pass 1,048,576 bytes' };
    return { start: bs, end: be, text: nb, reformatted: reformatted };
  }

  // ---- 2.5 line test: clauseHead, okAfter ---------------------------------------------------------------------------
  var BLOCK_HEADS = set('struct enum namespace fn if else while for do try catch switch match {');
  var OPEN_OK = set('fn if else while for do try catch {');              // T is '{'
  var ENCL_OK = set('fn if else while for do try catch switch {');       // the block around a ; or } statement
  var CLOSE_OK = set('if while for switch match');                        // T is '}'
  var JUMPS = set('return break continue throw');
  function set(s) { var o = Object.create(null), a = s.split(' '), i = 0; for (; i < a.length; i++) o[a[i]] = true; return o; }

  var pairMemo = new WeakMap();               // toks -> Int32Array: the matching brace of every { and }, else -1
  function pairsFor(toks) {
    var p = pairMemo.get(toks);
    if (p) return p;
    p = new Int32Array(toks.length).fill(-1);
    var stk = [], i = 0;
    for (; i < toks.length; i++) {
      var t = toks[i];
      if (t.k !== 'p') continue;
      if (t.t === '{') stk.push(i);
      else if (t.t === '}' && stk.length) { var o = stk.pop(); p[o] = i; p[i] = o; }
    }
    pairMemo.set(toks, p);
    return p;
  }
  // clauseHead(toks, j): j indexes a ';' or '{' token. -> { H, S } (head text, index of the statement's first
  // token), or null when an unmatched ( or [ comes first (an argument list or a for header)
  var headMemo = new WeakMap();               // toks -> Map(j -> result): each '{' or ';' is walked once
  function clauseHead(toks, j) {
    var m = headMemo.get(toks), r;
    if (!m) { m = new Map(); headMemo.set(toks, m); }
    if (m.has(j)) return m.get(j);
    r = clauseHead0(toks, j);
    m.set(j, r);
    return r;
  }
  function clauseHead0(toks, j) {
    var pair = pairsFor(toks), d = 0, q = j - 1;
    for (; q >= 0; q--) {
      var u = toks[q];
      if (u.k !== 'p') continue;
      if (u.t === ')' || u.t === ']') d++;
      else if (u.t === '(' || u.t === '[') { d--; if (d < 0) return null; }
      else if (d === 0 && (u.t === ';' || u.t === '{')) break;
      else if (d === 0 && u.t === '}') {
        var o = pair[q];
        if (o < 0) break;
        var ch = clauseHead(toks, o);
        if (ch && BLOCK_HEADS[ch.H]) break;               // a block statement or a declaration ended here
        q = o;                                            // braces of this statement's own expression: keep walking
      }
    }
    var s = q + 1;
    // annotations and the fn modifiers priv / constexpr (either order) are part of the head
    while (s < j && (toks[s].k === 'ann' || (toks[s].k === 'id' && (toks[s].t === 'priv' || toks[s].t === 'constexpr') && s + 1 < j))) s++;
    if (s < j && toks[s].k === 'id' && (toks[s].t === 'case' || toks[s].t === 'default')) {
      var dd = 0, h = s + 1;
      for (; h < j; h++) {
        var v = toks[h];
        if (v.t === '(' || v.t === '[') dd++;
        else if (v.t === ')' || v.t === ']') dd--;
        else if (dd === 0 && v.t === ':') break;
      }
      s = h + 1;
    }
    if (s >= j) return { H: toks[j].t, S: j };            // a bare or case block '{', or an empty statement ';'
    return { H: toks[s].t, S: s };
  }
  // the innermost unmatched '{' before token ti, -1 when none, -2 when an unmatched ( or [ comes first
  function enclosing(toks, ti) {
    var d = 0, b = 0, q = ti - 1;
    for (; q >= 0; q--) {
      var u = toks[q];
      if (u.k !== 'p') continue;
      if (u.t === ')' || u.t === ']') d++;
      else if (u.t === '(' || u.t === '[') { d--; if (d < 0) return -2; }
      else if (u.t === '}') b++;
      else if (u.t === '{') { if (b === 0) return q; b--; }
    }
    return -1;
  }
  function lastTokBefore(toks, E) {                       // the last token with e <= E
    var lo = 0, hi = toks.length - 1, r = -1;
    while (lo <= hi) { var m = (lo + hi) >> 1; if (toks[m].e <= E) { r = m; lo = m + 1; } else hi = m - 1; }
    return r;
  }
  // the full verdict, with the token and head the callers reuse: { ok, why, ind, head, ti, T }
  function okAfterX(hl, idx, L) {
    var toks = idx.toks, pair = pairsFor(toks), st = hl.starts(), lines = hl.lines;
    if (L < 0 || L >= lines.length) return { ok: false, why: 'line' };
    var E = st[L] + lines[L].length;
    var f = EP.Sym.fnAt(idx, E);
    if (!f) return { ok: false, why: 'fn' };
    if (f.body[1] - 1 <= E) return { ok: false, why: 'fnclose' };
    var sEnd = L + 1 < lines.length ? hl.stIn[L + 1] : hl.stEnd;
    if (sEnd !== 0) return { ok: false, why: 'state' };
    var ti = lastTokBefore(toks, E);
    if (ti < 0) return { ok: false, why: 'T' };
    var T = toks[ti];
    if (T.k !== 'p' || !(T.t === ';' || T.t === '{' || T.t === '}')) return { ok: false, why: 'T' };
    var N = toks[ti + 1];
    if (N && N.k === 'id' && (N.t === 'else' || N.t === 'catch')) return { ok: false, why: 'next ' + N.t };
    var ch, S, o;
    if (T.t === ';' || T.t === '}') {
      var B = enclosing(toks, T.t === '}' ? pair[ti] : ti);
      if (B === -2) return { ok: false, why: 'paren' };
      if (B < 0) return { ok: false, why: 'noblock' };
      var hb = clauseHead(toks, B);
      if (!hb || !ENCL_OK[hb.H]) return { ok: false, why: 'encl ' + (hb ? hb.H : 'paren') };
    }
    if (T.t === ';') {
      ch = clauseHead(toks, ti);
      if (!ch) return { ok: false, why: 'paren' };
      if (JUMPS[ch.H]) return { ok: false, why: 'jump ' + ch.H };
    } else if (T.t === '{') {
      ch = clauseHead(toks, ti);
      if (!ch) return { ok: false, why: 'paren' };
      if (!OPEN_OK[ch.H]) return { ok: false, why: 'open ' + ch.H };
    } else {
      o = pair[ti];
      if (o < 0) return { ok: false, why: 'unmatched' };
      ch = clauseHead(toks, o);
      if (!ch) return { ok: false, why: 'paren' };
      if (!CLOSE_OK[ch.H]) return { ok: false, why: 'close ' + ch.H };
    }
    S = ch.S;
    var ind = leadOf(lines[lineIdx(st, toks[S].s)]);
    if (T.t === '{') {                                    // the body's own indent when the next line has one, else +4
      var k = L + 1;
      while (k < lines.length && lines[k].trim() === '') k++;
      var nx = k < lines.length ? leadOf(lines[k]) : '';
      ind = nx.length > ind.length ? nx : ind + '    ';
    }
    return { ok: true, ind: ind, head: ch.H, ti: ti, T: T.t };
  }
  function okAfter(text, hl, idx, L) {
    var r = okAfterX(hl, idx, L);
    return r.ok ? { ok: true, ind: r.ind, head: r.head } : { ok: false, why: r.why };
  }

  // ---- 2.5 reachability, anchors, newBlock, insertPlan ------------------------------------------------------------------
  function hasAnn(sym, a) { return sym.anns && sym.anns.indexOf(a) >= 0; }
  // the tokens a function's body offsets belong to: the active text, or the file the function was found in
  function tokensOf(idx, f) {
    if (!f.path || !idx.path || f.path === idx.path) return idx.toks;
    for (var i = 0; i < idx.others.length; i++) if (idx.others[i].path === f.path) return idx.others[i].idx.toks;
    return idx.toks;
  }
  // the names of the functions that @on_reload reaches, in every file of the cart
  function reachable(idx) {
    var seen = new Set(), work = [], all = idx.all || idx.syms, i = 0;
    for (; i < all.length; i++) { var sy = all[i]; if (sy.kind === 'fn' && hasAnn(sy, '@on_reload')) { seen.add(sy.name); work.push(sy); } }
    while (work.length) {
      var f = work.pop(), toks = tokensOf(idx, f);
      if (f.body[0] < 0) continue;
      for (var k = firstTokAt(toks, f.body[0]); k < toks.length && toks[k].s < f.body[1]; k++) {
        var t = toks[k];
        if (t.k !== 'id' || !toks[k + 1] || toks[k + 1].t !== '(') continue;
        var g = idx.byName.get(t.t);
        if (g && g.kind === 'fn' && !seen.has(g.name)) { seen.add(g.name); work.push(g); }
      }
    }
    return seen;
  }
  function newBlock(w, h, id, ind, I, C, fill) {
    var ch = fill === CLEAR || fill === undefined || fill === null ? '.' : Number(fill).toString(16), row = '', x = 0, y = 0, out;
    for (; x < w; x++) row += ch;
    out = ind + 'sprite(r"""\n';
    for (; y < h; y++) out += I + row + '\n';
    return out + C + '""", ' + id + ');\n';
  }
  function tokAtStart(toks, s) { var i = firstTokAt(toks, s); return i < toks.length && toks[i].s === s ? i : -1; }
  function tokAtEnd(toks, e) {                    // the token whose e === e
    var i = lastTokBefore(toks, e);
    return i >= 0 && toks[i].e === e ? i : -1;
  }
  // anchor blocks: the call is a whole statement ending in a ';' that is the last token of a line that passes okAfter
  // and that holds the closing triple quotes (so the id is not on a line of its own)
  function anchorOf(text, hl, idx, block) {
    var toks = idx.toks, i = tokAtStart(toks, block.call[0]), j = tokAtEnd(toks, block.call[1]);
    if (i < 0 || j < 0 || !toks[j + 1] || toks[j + 1].t !== ';') return null;
    var semi = j + 1, ch = clauseHead(toks, semi);
    if (!ch || ch.S !== i) return null;
    var st = hl.starts(), L = lineIdx(st, toks[semi].s), r = okAfterX(hl, idx, L);
    if (L !== lineIdx(st, block.body[1])) return null;       // the call must end on its closing-quotes line (findAt coverage)
    if (!r.ok || lastTokBefore(toks, st[L] + hl.lines[L].length) !== semi) return null;
    return { block: block, L: L, ind: r.ind, fn: EP.Sym.fnAt(idx, block.open) };
  }
  var WHERE_LABEL = { after: 'after this sprite', 'with': 'with the other sprites', caret: 'at the caret' };

  // insertPlan(text, off, hl, idx, blocks, openBlock, w, h, id, fill, opts): every placement that keeps the cart
  // compiling. id null/undefined means the lowest free id. opts.where forces 'after' | 'with' | 'caret'.
  // Each option: { where, label, at, text, end, line, fn, notes } where line is the 1-based line of the anchor (the
  // new block starts on the next line) and end is the offset just after the inserted ';'.
  function insertPlan(text, off, hl, idx, blocks, openBlock, w, h, id, fill, opts) {
    opts = opts || {};
    if (!(w >= 1 && w <= MAX_DIM && h >= 1 && h <= MAX_DIM && Math.floor(w) === w && Math.floor(h) === h)) return { error: 'W and H must be whole numbers from 1 to 32' };
    if (id === null || id === undefined) id = lowestFreeId(usedIds(blocks, idx));
    if (!(id >= 0 && id < MAX_IDS && Math.floor(id) === id)) return { error: 'pick a sprite id from 0 to 63' };
    var st = hl.starts(), nLines = st.length, anchors = [], k = 0, a;
    for (; k < blocks.length; k++) { a = anchorOf(text, hl, idx, blocks[k]); if (a) anchors.push(a); }
    var specs = [];                                        // { where, L, ind, anchor }
    if (openBlock) {
      for (k = 0; k < anchors.length; k++) if (anchors[k].block.open === openBlock.open) specs.push({ where: 'after', L: anchors[k].L, ind: anchors[k].ind, anchor: anchors[k] });
    }
    if (anchors.length) {                                  // the function with the most anchor blocks; a tie goes to the later fn
      var by = new Map(), best = null;
      for (k = 0; k < anchors.length; k++) {
        a = anchors[k];
        var key = a.fn ? a.fn.name : '';
        var rec = by.get(key);
        if (!rec) { rec = { n: 0, last: a, pos: a.fn ? a.fn.body[0] : -1 }; by.set(key, rec); }
        rec.n++; rec.last = a;
      }
      by.forEach(function (rec2) { if (!best || rec2.n > best.n || (rec2.n === best.n && rec2.pos > best.pos)) best = rec2; });
      specs.push({ where: 'with', L: best.last.L, ind: best.last.ind, anchor: best.last });
    }
    var cl = lineIdx(st, off), cr = okAfterX(hl, idx, cl);
    if (cr.ok) specs.push({ where: 'caret', L: cl, ind: cr.ind, anchor: null });
    if (opts.where) specs = specs.filter(function (sp) { return sp.where === opts.where; });
    if (!specs.length) return noSpot(idx);

    var home = loaderElsewhere(idx);
    var reach = null, hasReload = false, litMemo = new Map(), col0 = null;
    var everySym = idx.all || idx.syms;
    for (k = 0; k < everySym.length; k++) if (everySym[k].kind === 'fn' && hasAnn(everySym[k], '@on_reload')) { hasReload = true; break; }
    function allCol0() {                                   // every canonical block of the cart has its rows at column 0
      if (col0 === null) {
        var any = false, all = true, q = 0;
        for (; q < blocks.length; q++) {
          var p = parse(text.slice(blocks[q].body[0], blocks[q].body[1]));
          if (p.ok && p.canon) { any = true; if (p.indent !== '') { all = false; break; } }
        }
        col0 = any && all;
      }
      return col0;
    }
    var options = [], firstErr = '';
    for (k = 0; k < specs.length; k++) {
      var sp = specs[k], I, C;
      var ap = sp.anchor ? parse(text.slice(sp.anchor.block.body[0], sp.anchor.block.body[1])) : null;
      if (ap && ap.ok && ap.canon) { I = ap.indent; C = ap.closer; }
      else { I = allCol0() ? '' : sp.ind + '    '; C = sp.ind; }
      var blockText = newBlock(w, h, id, sp.ind, I, C, fill), at, ins, end;
      if (sp.L + 1 < nLines) { at = st[sp.L + 1]; ins = blockText; end = at + ins.length - 1; }
      else {
        at = text.length;
        if (at > 0 && text.charAt(at - 1) !== '\n') { ins = '\n' + blockText.slice(0, -1); end = at + ins.length; }
        else { ins = blockText; end = at + ins.length - 1; }
      }
      var bodyText = blockText.slice(blockText.indexOf('r"""') + 4, blockText.lastIndexOf('"""'));
      if (utf8Len(bodyText) > MAX_BODY) { firstErr = firstErr || 'the sprite text would pass 8,192 bytes'; continue; }
      if (cartTooBig(text, 0, ins)) { firstErr = firstErr || 'the game would pass 1,048,576 bytes'; continue; }
      var E = st[sp.L] + hl.lines[sp.L].length, fn = EP.Sym.fnAt(idx, E), notes = [];
      if (fn) {
        if (hasAnn(fn, '@on_tick')) notes.push(fn.name + ' runs every frame (@on_tick), so the sprite would be parsed 60 times a second; ' + (anchors.length || !home ? 'choose "with the other sprites" or ' : '') + 'move the call into your sprite loader' + (anchors.length ? '' : home));
        if (!hasReload) notes.push('this game has no @on_reload function, so sprite changes show only after Reset');
        else {
          if (!reach) reach = reachable(idx);
          if (!reach.has(fn.name)) notes.push(fn.name + ' does not run from @on_reload, so changes to this sprite show only after Reset');
        }
        var lit = litMemo.get(fn.name);
        if (lit === undefined) { lit = litBytes(text, fn.body, idx.toks); litMemo.set(fn.name, lit); }
        var ln = litNote(fn.name, lit + bodyText.length);
        if (ln) notes.push(ln);
      }
      options.push({ where: sp.where, label: WHERE_LABEL[sp.where], at: at, text: ins, end: end, line: sp.L + 1, fn: fn ? fn.name : '', notes: notes });
    }
    if (!options.length) return firstErr ? { error: firstErr } : noSpot(idx);
    return { options: options, pick: 0 };
  }

  // ---- 2.6 grids ---------------------------------------------------------------------------------------------------------
  function make(w, h, v) { var px = new Uint8Array(w * h); if (v === undefined) v = CLEAR; if (v) px.fill(v); return { w: w, h: h, px: px }; }
  function clone(g) { return { w: g.w, h: g.h, px: new Uint8Array(g.px) }; }
  function equal(a, b) {
    if (a.w !== b.w || a.h !== b.h) return false;
    for (var i = 0; i < a.px.length; i++) if (a.px[i] !== b.px[i]) return false;
    return true;
  }
  function get(g, x, y) { return x < 0 || y < 0 || x >= g.w || y >= g.h ? -1 : g.px[y * g.w + x]; }
  function paint(g, pts, v) {
    var o = clone(g), i = 0;
    for (; i < pts.length; i++) { var x = pts[i][0], y = pts[i][1]; if (x >= 0 && y >= 0 && x < o.w && y < o.h) o.px[y * o.w + x] = v; }
    return o;
  }
  function clampi(v, lo, hi) { return v < lo ? lo : v > hi ? hi : v; }
  // mirrors n_line in console/core/console_device.cpp: endpoints clamped to +-1024, err = dx + dy (dy negative),
  // e2 = 2 * err; both ends inclusive
  function line(x0, y0, x1, y1) {
    x0 = clampi(x0, -1024, 1024); y0 = clampi(y0, -1024, 1024); x1 = clampi(x1, -1024, 1024); y1 = clampi(y1, -1024, 1024);
    var dx = Math.abs(x1 - x0), dy = -Math.abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    var err = dx + dy, steps = 0, pts = [];
    for (;;) {
      pts.push([x0, y0]); steps++;
      if (x0 === x1 && y0 === y1) break;
      var e2 = 2 * err;
      if (e2 >= dy) { err += dy; x0 += sx; }
      if (e2 <= dx) { err += dx; y0 += sy; }
      if (steps > 4200) break;
    }
    return pts;
  }
  function rect(x0, y0, x1, y1, filled) {
    var ax = Math.min(x0, x1), bx = Math.max(x0, x1), ay = Math.min(y0, y1), by = Math.max(y0, y1), pts = [], x, y;
    for (y = ay; y <= by; y++) {
      for (x = ax; x <= bx; x++) if (filled || y === ay || y === by || x === ax || x === bx) pts.push([x, y]);
    }
    return pts;
  }
  function flood(g, x, y, v, global) {
    var o = clone(g), w = g.w, h = g.h, i;
    if (x < 0 || y < 0 || x >= w || y >= h) return o;
    var target = g.px[y * w + x];
    if (target === v) return o;
    if (global) { for (i = 0; i < o.px.length; i++) if (g.px[i] === target) o.px[i] = v; return o; }
    var stack = [y * w + x];
    o.px[y * w + x] = v;
    while (stack.length) {
      var p = stack.pop(), px = p % w, py = (p - px) / w;
      if (px > 0 && o.px[p - 1] === target && g.px[p - 1] === target) { o.px[p - 1] = v; stack.push(p - 1); }
      if (px < w - 1 && o.px[p + 1] === target && g.px[p + 1] === target) { o.px[p + 1] = v; stack.push(p + 1); }
      if (py > 0 && o.px[p - w] === target && g.px[p - w] === target) { o.px[p - w] = v; stack.push(p - w); }
      if (py < h - 1 && o.px[p + w] === target && g.px[p + w] === target) { o.px[p + w] = v; stack.push(p + w); }
    }
    return o;
  }
  function flipH(g) {
    var o = make(g.w, g.h, 0), x, y;
    for (y = 0; y < g.h; y++) for (x = 0; x < g.w; x++) o.px[y * g.w + (g.w - 1 - x)] = g.px[y * g.w + x];
    return o;
  }
  function flipV(g) {
    var o = make(g.w, g.h, 0), x, y;
    for (y = 0; y < g.h; y++) for (x = 0; x < g.w; x++) o.px[(g.h - 1 - y) * g.w + x] = g.px[y * g.w + x];
    return o;
  }
  function rot90(g) {                                // clockwise; the top-left pixel goes to the top-right
    if (g.w !== g.h) return null;
    var n = g.w, o = make(n, n, 0), x, y;
    for (y = 0; y < n; y++) for (x = 0; x < n; x++) o.px[x * n + (n - 1 - y)] = g.px[y * n + x];
    return o;
  }
  function shift(g, dx, dy) {                        // wraps around; positive dx moves pixels right, dy down
    var o = make(g.w, g.h, 0), x, y;
    for (y = 0; y < g.h; y++) {
      var ny = (((y + dy) % g.h) + g.h) % g.h;
      for (x = 0; x < g.w; x++) o.px[ny * g.w + (((x + dx) % g.w) + g.w) % g.w] = g.px[y * g.w + x];
    }
    return o;
  }
  function resize(g, w, h) {                         // anchored top-left; new pixels are clear
    var o = make(w, h, CLEAR), x, y;
    for (y = 0; y < Math.min(h, g.h); y++) for (x = 0; x < Math.min(w, g.w); x++) o.px[y * w + x] = g.px[y * g.w + x];
    return o;
  }
  function mirror(pts, w, h, mx, my) {               // the points plus their mirror images, without duplicates
    var seen = Object.create(null), out = [], i = 0;
    function add(x, y) { var k = x + ',' + y; if (!seen[k]) { seen[k] = true; out.push([x, y]); } }
    for (; i < pts.length; i++) add(pts[i][0], pts[i][1]);
    for (i = 0; i < pts.length; i++) {
      var x = pts[i][0], y = pts[i][1];
      if (mx) add(w - 1 - x, y);
      if (my) add(x, h - 1 - y);
      if (mx && my) add(w - 1 - x, h - 1 - y);
    }
    return out;
  }

  EP.Sprite = {
    CLEAR: CLEAR, MAX_DIM: MAX_DIM, MAX_IDS: MAX_IDS, MAX_BODY: MAX_BODY, MAX_SRC: MAX_SRC, LIT_WARN: LIT_WARN, LIT_CAP: LIT_CAP,
    parse: parse, rowsLoose: rowsLoose, padRows: padRows, serialize: serialize, relayout: relayout,
    findAt: findAt, scanAll: scanAll, resolveId: resolveId, usedIds: usedIds, whereId: whereId, describe: describe, writeBack: writeBack,
    newBlock: newBlock, okAfter: okAfter, clauseHead: clauseHead, reachable: reachable, insertPlan: insertPlan,
    litBytes: litBytes, utf8Len: utf8Len,
    make: make, clone: clone, equal: equal, get: get, paint: paint, line: line, rect: rect, flood: flood,
    flipH: flipH, flipV: flipV, rot90: rot90, shift: shift, resize: resize, mirror: mirror,
    // helpers for the panel and the tests that are not part of the pinned API
    _x: { otherBlocks: otherBlocks, lowestFreeId: lowestFreeId, litNote: litNote, NO_SPOT: NO_SPOT, WHERE_LABEL: WHERE_LABEL, cartBytes: cartBytes }
  };

  // ---- 2.7 the hook part ---------------------------------------------------------------------------------------------------
  // Caret in a block: show the Edit pixels chip. The chip, Alt+P and a picture of the Sprites tab (ui_sprites.js) open the panel; Alt+P outside a sprite shows that tab. No symbol index runs
  // on the caret path; findAt is called through EP.Sprite so it can be counted, and its last result is memoised per
  // ext.version.
  function attachSprite(ext, opts) {
    var chip = null, chipW = 0, remeasure = true, chipBlock = null, memo = null, btn = null, active = false;   // active: the caret is in a block
    function panelOpen() { return !!(EP.SpriteUI && EP.SpriteUI.isOpen && EP.SpriteUI.isOpen()); }
    function labelFor(b) {
      var t = b.idText.replace(/\s+/g, ' ').trim();
      if (t.length > 40) t = t.slice(0, 40);
      return 'Edit sprite ' + t + ' in the pixel editor (Alt+P)';
    }
    function hideChip() { active = false; if (chip) chip.hidden = true; chipBlock = null; }
    function place(m) {                              // m: the editor metrics of this frame
      var b = memo.block, top = ext.caretRect(memo.ls).y + m.sy, r = ext.caretRect(memo.lz), bot = r.y + m.sy + r.h;
      if (bot <= m.sy || top >= m.sy + m.ch) { chip.hidden = true; return; }
      chip.hidden = false;
      if (remeasure) { var cw = chip.getBoundingClientRect().width; if (cw > 0) { chipW = cw; remeasure = false; } }
      chip.style.left = Math.round(m.sx + m.cw - chipW - 8) + 'px';
      chip.style.top = Math.round(Math.max(top, m.sy + 4)) + 'px';
      if (chipBlock !== b.idText) { chip.setAttribute('aria-label', labelFor(b)); chipBlock = b.idText; }
    }
    function makeChip() {
      var doc = (ext.layer && ext.layer.ownerDocument) || ext.ta.ownerDocument;
      chip = doc.createElement('button');
      chip.type = 'button';
      chip.className = 'ide-spr-chip';
      chip.textContent = 'Edit pixels';
      chip.hidden = true;
      chip.addEventListener('pointerdown', function (ev) { ev.preventDefault(); });     // the textarea keeps focus
      chip.addEventListener('click', function () { open('chip'); });
      ext.layer.appendChild(chip);
    }
    function blockAt(off) {
      var ver = ext.version;
      if (memo && memo.version === ver && off >= memo.lo && off <= memo.hi) return memo.block;
      var text = ext.ta.value, b = EP.Sprite.findAt(text, off, ext.lex);
      if (!b) return null;
      var ls = text.lastIndexOf('\n', b.call[0] - 1) + 1, lz = text.lastIndexOf('\n', b.body[1] - 1) + 1;
      var hi = text.indexOf('\n', b.body[1]);
      if (hi < 0) hi = text.length;
      // the memo answers exactly the offsets findAt would: inside the call and no later than the closer line
      memo = { version: ver, block: b, lo: b.call[0], hi: Math.min(b.call[1], hi), ls: ls, lz: lz };
      return b;
    }
    function onCaret(c) {
      if (panelOpen()) { hideChip(); return; }
      var b = blockAt(c.start);
      if (!b) { hideChip(); return; }
      if (!chip) makeChip();
      active = true;
      place(ext.metrics());
    }
    function open(how) {
      hideChip();
      ext.flush();
      var b = EP.Sprite.findAt(ext.ta.value, ext.ta.selectionStart, ext.lex);
      var log = opts && opts.log ? opts.log : function () {};
      if (!b && opts && opts.showSprites) { opts.showSprites(); return; }
      if (!opts || !opts.loadSpriteUI) { log('sprite editor could not load: no loader'); return; }
      var opener = how === 'button' && btn ? btn : ext.ta;
      opts.loadSpriteUI().then(function () {
        if (!EP.SpriteUI || !EP.SpriteUI.open) throw new Error('EP.SpriteUI is missing');
        if (btn) btn.title = '';
        EP.SpriteUI.open({ ext: ext, opts: opts, block: b, how: how, opener: opener });
      }).catch(function (e) {
        var msg = 'sprite editor could not load: ' + String((e && e.message) || e);
        log(msg);
        if (btn) btn.title = msg;
      });
    }
    var doc = ext.ta && ext.ta.ownerDocument;
    btn = doc && doc.getElementById ? doc.getElementById('btnSprite') : null;
    EP.Sprite.openAt = function (off) { ext.ta.setSelectionRange(off, off); open('button'); };

    ext.on('caret', onCaret, 20);
    ext.on('scroll', function () { if (active && memo && memo.block && !panelOpen()) place(ext.metrics()); }, 20);
    ext.on('buffer', function () { memo = null; hideChip(); }, 20);
    ext.on('blur', function () { hideChip(); }, 20);
    ext.on('keydown', function (ev) {
      if (ev.isComposing) return false;
      if (ev.altKey && !ev.ctrlKey && !ev.metaKey && ev.code === 'KeyP') { open('key'); return true; }
      return false;
    }, 45);
    if (typeof window.addEventListener === 'function') window.addEventListener('resize', function () { remeasure = true; });
  }
  if (EP.IDE) EP.IDE.register({ name: 'sprite', attach: function (ext, opts) { attachSprite(ext, opts); } });
})();
