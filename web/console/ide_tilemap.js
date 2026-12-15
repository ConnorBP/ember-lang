/* EP.Tilemap (pure, no DOM): headless tilemap parser, 3-shape scanner, grid operations, lossless writer,
 * standalone Ember code generator and top-level insert planner.
 *
 * Conventions:
 *  - grid g = { w, h, cells: Array<string> } where cells has length w * h and every entry is a 1-char ASCII glyph;
 *  - grid operations return new grids and never mutate their input;
 *  - legend entry = { ch, id, col, spr, label } (spr = -1 when unset, col = 0..15 EP-16 palette index);
 *  - offsets are character indexes into cart text; lines are 1-based where named `line`.
 * Classic script, 7-bit ASCII only, zero DOM references. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});

  var MIN_DIM = 2;
  var MAX_DIM = 64;
  var MAX_CELLS = 2048;
  var MAX_SRC = 1048576;
  var MIN_TILE_PX = 4;
  var MAX_TILE_PX = 32;
  var DEFAULT_TILE_PX = 8;
  var NAME_RE = /^[a-z][a-z0-9_]{0,23}$/;

  var PALETTE_NAMES = [
    'VOID', 'NIGHT', 'DUSK', 'SLATE', 'STEEL', 'FOG', 'MIST', 'FROST',
    'CINDER', 'EMBER', 'FLAME', 'BLAZE', 'AMBER', 'GLOW', 'SPARK', 'TIDE'
  ];

  // Matches tm_col_lut in mosskeep/tilemap.ember for base-32 glyphs [0-9a-v]
  var TM_COL_LUT = [
    1, 2, 4, 5, 10, 6, 3, 2, 12, 15, 7, 11, 13, 14, 4, 3,
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0
  ];

  // High-contrast EP-16 defaults for common ASCII tile glyphs
  var ASCII_DEFAULTS = {
    ' ': { col: 0, label: 'empty' },
    '.': { col: 1, label: 'floor' },
    '#': { col: 4, label: 'wall' },
    'o': { col: 12, label: 'orb' },
    'O': { col: 13, label: 'orb' },
    'G': { col: 15, label: 'gate' },
    'F': { col: 10, label: 'fount' },
    '@': { col: 14, label: 'spawn' },
    '~': { col: 15, label: 'water' },
    '+': { col: 11, label: 'door' },
    '=': { col: 6, label: 'bridge' },
    '*': { col: 13, label: 'relic' },
    '^': { col: 9, label: 'spike' },
    'X': { col: 8, label: 'block' },
    '!': { col: 10, label: 'hazard' },
    'S': { col: 14, label: 'switch' },
    'K': { col: 12, label: 'key' },
    'E': { col: 11, label: 'enemy' },
    'P': { col: 7, label: 'pillar' }
  };

  var EXTRA_GLYPHS = '.#@~+=*^!oGFXSKEP0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ';

  // ---- small helpers -----------------------------------------------------------------------------------------
  function clampi(v, lo, hi) { return v < lo ? lo : (v > hi ? hi : v); }
  function isInt(v) { return typeof v === 'number' && isFinite(v) && Math.floor(v) === v; }
  function isPrintableGlyph(ch) {
    if (typeof ch !== 'string' || ch.length !== 1) return false;
    var c = ch.charCodeAt(0);
    return c >= 32 && c <= 126;
  }
  function cleanGlyph(ch, fallback) { return isPrintableGlyph(ch) ? ch : (fallback || '.'); }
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
  function bundleExtra(text) { return EP.Sym && EP.Sym.bundleExtra ? EP.Sym.bundleExtra(text) : 0; }
  function cartTooBig(text, removedLen, added) {
    var addLen = utf8Len(added);
    if ((text.length + addLen) * 3 + bundleExtra(text) <= MAX_SRC) return false;
    return utf8Len(text) + bundleExtra(text) - removedLen + addLen > MAX_SRC;
  }
  function lineStartsOf(text) {
    var a = [0];
    for (var i = text.indexOf('\n'); i >= 0; i = text.indexOf('\n', i + 1)) a.push(i + 1);
    return a;
  }
  function lineIdxOf(starts, off) {
    var lo = 0, hi = starts.length - 1;
    while (lo < hi) { var m = (lo + hi + 1) >> 1; if (starts[m] <= off) lo = m; else hi = m - 1; }
    return lo;
  }
  function leadOf(s) {
    var i = 0;
    while (i < s.length && (s.charCodeAt(i) === 32 || s.charCodeAt(i) === 9)) i++;
    return s.slice(0, i);
  }
  function validDims(w, h) {
    return isInt(w) && isInt(h) && w >= MIN_DIM && w <= MAX_DIM && h >= MIN_DIM && h <= MAX_DIM && w * h <= MAX_CELLS;
  }
  function cleanLabel(s) {
    if (!s) return '';
    return String(s).replace(/[^A-Za-z0-9_-]/g, '_').replace(/_+/g, '_').slice(0, 20);
  }
  function base32Val(ch) {
    var c = ch.charCodeAt(0);
    if (c >= 48 && c <= 57) return c - 48;
    if (c >= 97 && c <= 118) return 10 + (c - 97);
    if (c >= 65 && c <= 86) return 10 + (c - 65);
    return -1;
  }
  function fallbackColorFor(ch) {
    var def = ASCII_DEFAULTS[ch];
    if (def) return def.col;
    var c = ch.charCodeAt(0);
    return ((c * 7 + 3) % 14) + 2;
  }

  // ---- legend parsing, formatting and inference --------------------------------------------------------------
  function cloneLegend(leg) {
    var out = [], i;
    if (!Array.isArray(leg)) return out;
    for (i = 0; i < leg.length; i++) {
      var e = leg[i];
      if (!e || !isPrintableGlyph(e.ch)) continue;
      out.push({
        ch: e.ch,
        id: isInt(e.id) ? clampi(e.id, 0, 255) : i,
        col: isInt(e.col) ? clampi(e.col, 0, 15) : fallbackColorFor(e.ch),
        spr: isInt(e.spr) && e.spr >= 0 && e.spr < 64 ? e.spr : -1,
        label: cleanLabel(e.label || '')
      });
    }
    return out;
  }
  function legendEqual(a, b) {
    if (!a || !b || a.length !== b.length) return false;
    for (var i = 0; i < a.length; i++) {
      if (a[i].ch !== b[i].ch || a[i].id !== b[i].id || a[i].col !== b[i].col || a[i].spr !== b[i].spr || (a[i].label || '') !== (b[i].label || '')) return false;
    }
    return true;
  }
  // Format: <ch>=<id>:<col>[@<spr>][:<label>] (space glyph is encoded as SP)
  function parseLegendTokens(tokens) {
    var out = [], seen = Object.create(null), i;
    for (i = 0; i < tokens.length; i++) {
      var tok = tokens[i];
      if (!tok) continue;
      var ch, rest;
      if (tok.slice(0, 3) === 'SP=') { ch = ' '; rest = tok.slice(3); }
      else if (tok.length >= 3 && tok.charAt(1) === '=') { ch = tok.charAt(0); rest = tok.slice(2); }
      else continue;
      if (!isPrintableGlyph(ch) || seen[ch]) continue;
      var m = /^(\d+):(\d+)(?:@(\d+))?(?::([A-Za-z0-9_-]+))?$/.exec(rest);
      if (!m) continue;
      var id = Number(m[1]), col = Number(m[2]);
      var spr = m[3] !== undefined ? Number(m[3]) : -1;
      var label = m[4] ? cleanLabel(m[4]) : '';
      if (id < 0 || id > 255 || col < 0 || col > 15) continue;
      if (spr >= 64) spr = -1;
      seen[ch] = true;
      out.push({ ch: ch, id: id, col: col, spr: spr, label: label });
    }
    return out;
  }
  function formatLegend(legend) {
    var parts = [], i;
    for (i = 0; i < legend.length; i++) {
      var e = legend[i];
      var key = e.ch === ' ' ? 'SP' : e.ch;
      var s = key + '=' + clampi(e.id | 0, 0, 255) + ':' + clampi(e.col | 0, 0, 15);
      if (isInt(e.spr) && e.spr >= 0 && e.spr < 64) s += '@' + e.spr;
      var lbl = cleanLabel(e.label || '');
      if (lbl) s += ':' + lbl;
      parts.push(s);
    }
    return parts.join(' ');
  }
  function inferLegend(grid, loaderFn, existing) {
    var out = cloneLegend(existing);
    var seen = Object.create(null), usedId = Object.create(null), i;
    for (i = 0; i < out.length; i++) { seen[out[i].ch] = true; usedId[out[i].id] = true; }
    var glyphs = [];
    if (grid && grid.cells) {
      for (i = 0; i < grid.cells.length; i++) {
        var c = grid.cells[i];
        if (isPrintableGlyph(c) && !seen[c]) { seen[c] = true; glyphs.push(c); }
      }
    }
    var isBase32 = !!loaderFn && /^tm_/.test(loaderFn);
    if (!isBase32 && glyphs.length > 0 && out.length === 0) {
      var allB32 = true;
      for (i = 0; i < glyphs.length; i++) if (base32Val(glyphs[i]) < 0) { allB32 = false; break; }
      if (allB32 && glyphs.indexOf('0') >= 0) isBase32 = true;
    }
    if (isBase32) {
      glyphs.sort(function (a, b) { return base32Val(a) - base32Val(b); });
    } else {
      // Put floor/space first, wall second, then remaining in discovery order
      glyphs.sort(function (a, b) {
        var pa = a === ' ' ? 0 : a === '.' ? 1 : a === '#' ? 2 : 3;
        var pb = b === ' ' ? 0 : b === '.' ? 1 : b === '#' ? 2 : 3;
        return pa - pb;
      });
    }
    var nextId = 0;
    function takeId(pref) {
      if (pref >= 0 && pref <= 255 && !usedId[pref]) { usedId[pref] = true; return pref; }
      while (usedId[nextId] && nextId < 255) nextId++;
      usedId[nextId] = true;
      return nextId;
    }
    for (i = 0; i < glyphs.length; i++) {
      var ch = glyphs[i];
      if (isBase32 && base32Val(ch) >= 0) {
        var bv = base32Val(ch);
        out.push({ ch: ch, id: takeId(bv), col: TM_COL_LUT[bv % TM_COL_LUT.length], spr: -1, label: 'tile_' + ch });
      } else {
        var def = ASCII_DEFAULTS[ch];
        var pref = (ch === ' ' || ch === '.') ? 0 : (ch === '#' ? 1 : -1);
        out.push({ ch: ch, id: takeId(pref), col: def ? def.col : fallbackColorFor(ch), spr: -1, label: def ? def.label : '' });
      }
    }
    if (out.length === 0) {
      out.push({ ch: '.', id: 0, col: 1, spr: -1, label: 'floor' });
      out.push({ ch: '#', id: 1, col: 4, spr: -1, label: 'wall' });
    }
    return out;
  }
  function defaultLegend() {
    return [
      { ch: '.', id: 0, col: 1, spr: -1, label: 'floor' },
      { ch: '#', id: 1, col: 4, spr: -1, label: 'wall' },
      { ch: '~', id: 2, col: 15, spr: -1, label: 'water' },
      { ch: '*', id: 3, col: 12, spr: -1, label: 'item' }
    ];
  }
  function nextFreeGlyph(legend) {
    var used = Object.create(null), i;
    for (i = 0; i < legend.length; i++) used[legend[i].ch] = true;
    for (i = 0; i < EXTRA_GLYPHS.length; i++) {
      var ch = EXTRA_GLYPHS.charAt(i);
      if (!used[ch]) return ch;
    }
    for (var code = 33; code <= 126; code++) {
      var c = String.fromCharCode(code);
      if (c !== '"' && c !== '\\' && !used[c]) return c;
    }
    return '';
  }

  // ---- header line parsing -----------------------------------------------------------------------------------
  // // @map <name> [<W>x<H>] [tile=<px>] [gen=1] [legend ...]
  var MAP_HEAD_RE = /^([ \t]*)\/\/[ \t]*@map[ \t]+([A-Za-z_][A-Za-z0-9_]*)(.*)$/;
  var MAP_END_RE = /^[ \t]*\/\/[ \t]*@map[ \t]+([A-Za-z_][A-Za-z0-9_]*)[ \t]+end[ \t]*$/;
  var MAP_LEGEND_RE = /^([ \t]*)\/\/[ \t]*@map-legend(?:\s+(.*))?$/;

  function parseMapHeader(line) {
    if (MAP_END_RE.test(line)) return null;
    var m = MAP_HEAD_RE.exec(line);
    if (!m) return null;
    var indent = m[1], name = m[2], rest = m[3].trim();
    var w = 0, h = 0, tilePx = 0, gen = false, legend = [];
    if (rest) {
      var legIdx = rest.search(/(?:^|\s)legend(?:\s+|$)/);
      var metaPart = legIdx >= 0 ? rest.slice(0, legIdx).trim() : rest;
      var legPart = legIdx >= 0 ? rest.slice(legIdx).replace(/^\s*legend\s*/, '').trim() : '';
      var toks = metaPart ? metaPart.split(/\s+/) : [];
      for (var i = 0; i < toks.length; i++) {
        var tk = toks[i], dm;
        if ((dm = /^(\d+)[xX](\d+)$/.exec(tk))) { w = Number(dm[1]); h = Number(dm[2]); }
        else if ((dm = /^tile=(\d+)$/.exec(tk))) { tilePx = clampi(Number(dm[1]), MIN_TILE_PX, MAX_TILE_PX); }
        else if (tk === 'gen=1') { gen = true; }
      }
      if (legPart) legend = parseLegendTokens(legPart.split(/\s+/));
    }
    return { indent: indent, name: name, w: w, h: h, tilePx: tilePx, gen: gen, legend: legend };
  }
  function formatMapHeader(indent, name, w, h, tilePx, gen, legend) {
    var out = (indent || '') + '// @map ' + name + ' ' + w + 'x' + h;
    if (tilePx && tilePx >= MIN_TILE_PX && tilePx <= MAX_TILE_PX) out += ' tile=' + tilePx;
    if (gen) out += ' gen=1';
    if (legend && legend.length) out += ' legend ' + formatLegend(legend);
    return out;
  }
  function parseLegendComment(line) {
    var m = MAP_LEGEND_RE.exec(line);
    if (!m) return null;
    var indent = m[1], rest = (m[2] || '').trim(), tilePx = 0, legend = [];
    if (rest) {
      var legIdx = rest.search(/(?:^|\s)legend(?:\s+|$)/);
      var metaPart = legIdx >= 0 ? rest.slice(0, legIdx).trim() : rest;
      var legPart = legIdx >= 0 ? rest.slice(legIdx).replace(/^\s*legend\s*/, '').trim() : '';
      if (!legPart && metaPart && metaPart.indexOf('=') >= 0 && !/^tile=\d+$/.test(metaPart)) {
        // allow shorthand `// @map-legend #=1:4 .=0:1`
        var parts = metaPart.split(/\s+/), kept = [];
        for (var k = 0; k < parts.length; k++) {
          var tm = /^tile=(\d+)$/.exec(parts[k]);
          if (tm) tilePx = clampi(Number(tm[1]), MIN_TILE_PX, MAX_TILE_PX);
          else kept.push(parts[k]);
        }
        legend = parseLegendTokens(kept);
      } else {
        var mt = metaPart ? metaPart.split(/\s+/) : [];
        for (var i = 0; i < mt.length; i++) {
          var tm2 = /^tile=(\d+)$/.exec(mt[i]);
          if (tm2) tilePx = clampi(Number(tm2[1]), MIN_TILE_PX, MAX_TILE_PX);
        }
        if (legPart) legend = parseLegendTokens(legPart.split(/\s+/));
      }
    }
    return { indent: indent, tilePx: tilePx, legend: legend };
  }

  // ---- raw string grid parse & serialize ---------------------------------------------------------------------
  function parseRawBody(body) {
    var rawLines = body.replace(/\r\n/g, '\n').split('\n');
    var first = 0, last = rawLines.length - 1;
    while (first <= last && rawLines[first].trim() === '') first++;
    while (last >= first && rawLines[last].trim() === '') last--;
    if (first > last) return { ok: false, msg: 'empty map' };
    var slice = rawLines.slice(first, last + 1);
    var indent = leadOf(slice[0]), i;
    for (i = 1; i < slice.length; i++) {
      var l = leadOf(slice[i]);
      if (l.length < indent.length) indent = l;
    }
    // Check if rows can have common indent stripped cleanly without creating unequal widths
    var stripped = [], w = -1;
    for (i = 0; i < slice.length; i++) {
      var row = slice[i].slice(indent.length);
      if (row.length < MIN_DIM || row.length > MAX_DIM) return { ok: false, msg: 'row ' + (i + 1) + ' width out of range' };
      if (w < 0) w = row.length;
      else if (row.length !== w) return { ok: false, msg: 'row ' + (i + 1) + ' has ' + row.length + ' tiles, expected ' + w };
      for (var x = 0; x < row.length; x++) {
        var cc = row.charCodeAt(x);
        if (cc < 32 || cc > 126) return { ok: false, msg: 'non-ASCII character at row ' + (i + 1) };
      }
      stripped.push(row);
    }
    var h = stripped.length;
    if (!validDims(w, h)) return { ok: false, msg: 'dimensions ' + w + 'x' + h + ' out of bounds' };
    var closer = rawLines.length > 1 ? rawLines[rawLines.length - 1] : '';
    if (!/^[ \t]*$/.test(closer)) closer = '';
    return { ok: true, grid: fromRows(stripped), indent: indent, closer: closer };
  }
  function serializeRawBody(g, indent, closer) {
    indent = indent || '';
    closer = closer || '';
    var rows = rowsOf(g), out = '\n', i;
    for (i = 0; i < rows.length; i++) out += indent + rows[i] + '\n';
    return out + closer;
  }

  // ---- plain double-quoted string decode / encode for row-loader calls ---------------------------------------
  function decodeQuoted(raw) {
    if (raw.length < 2 || raw.charAt(0) !== '"' || raw.charAt(raw.length - 1) !== '"') return null;
    var inner = raw.slice(1, -1), out = '', i = 0;
    while (i < inner.length) {
      var c = inner.charAt(i);
      if (c === '\\') {
        if (i + 1 >= inner.length) return null;
        var nx = inner.charAt(i + 1);
        if (nx === '"' || nx === '\\') { out += nx; i += 2; }
        else return null;
      } else {
        var code = c.charCodeAt(0);
        if (code < 32 || code > 126) return null;
        out += c; i++;
      }
    }
    return out;
  }
  function encodeQuoted(str) {
    var out = '"', i = 0;
    for (; i < str.length; i++) {
      var c = str.charAt(i);
      if (c === '"' || c === '\\') out += '\\' + c;
      else out += c;
    }
    return out + '"';
  }

  // ---- pure grid ops -----------------------------------------------------------------------------------------
  function make(w, h, fillCh) {
    var ch = cleanGlyph(fillCh, '.');
    var cells = new Array(w * h);
    for (var i = 0; i < cells.length; i++) cells[i] = ch;
    return { w: w, h: h, cells: cells };
  }
  function fromRows(rows) {
    var h = rows.length, w = h ? rows[0].length : 0, cells = new Array(w * h), y, x;
    for (y = 0; y < h; y++) {
      for (x = 0; x < w; x++) cells[y * w + x] = rows[y].charAt(x);
    }
    return { w: w, h: h, cells: cells };
  }
  function rowsOf(g) {
    var rows = [], y;
    for (y = 0; y < g.h; y++) {
      rows.push(g.cells.slice(y * g.w, (y + 1) * g.w).join(''));
    }
    return rows;
  }
  function clone(g) { return { w: g.w, h: g.h, cells: g.cells.slice() }; }
  function equal(a, b) {
    if (!a || !b || a.w !== b.w || a.h !== b.h || a.cells.length !== b.cells.length) return false;
    for (var i = 0; i < a.cells.length; i++) if (a.cells[i] !== b.cells[i]) return false;
    return true;
  }
  function get(g, x, y) {
    if (!g || x < 0 || y < 0 || x >= g.w || y >= g.h) return '';
    return g.cells[y * g.w + x];
  }
  function paint(g, pts, ch) {
    var o = clone(g), c = cleanGlyph(ch, '.'), i;
    for (i = 0; i < pts.length; i++) {
      var x = pts[i][0], y = pts[i][1];
      if (x >= 0 && y >= 0 && x < o.w && y < o.h) o.cells[y * o.w + x] = c;
    }
    return o;
  }
  function line(x0, y0, x1, y1) {
    x0 = clampi(x0 | 0, -1024, 1024); y0 = clampi(y0 | 0, -1024, 1024);
    x1 = clampi(x1 | 0, -1024, 1024); y1 = clampi(y1 | 0, -1024, 1024);
    var dx = Math.abs(x1 - x0), dy = -Math.abs(y1 - y0);
    var sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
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
    var ax = Math.min(x0, x1), bx = Math.max(x0, x1), ay = Math.min(y0, y1), by = Math.max(y0, y1);
    var pts = [], x, y;
    for (y = ay; y <= by; y++) {
      for (x = ax; x <= bx; x++) {
        if (filled || y === ay || y === by || x === ax || x === bx) pts.push([x, y]);
      }
    }
    return pts;
  }
  function flood(g, x, y, ch, global) {
    var o = clone(g), c = cleanGlyph(ch, '.'), w = g.w, h = g.h, i;
    if (x < 0 || y < 0 || x >= w || y >= h) return o;
    var target = g.cells[y * w + x];
    if (target === c) return o;
    if (global) {
      for (i = 0; i < o.cells.length; i++) if (g.cells[i] === target) o.cells[i] = c;
      return o;
    }
    var stack = [y * w + x];
    o.cells[y * w + x] = c;
    while (stack.length) {
      var p = stack.pop(), px = p % w, py = (p - px) / w;
      if (px > 0 && o.cells[p - 1] === target) { o.cells[p - 1] = c; stack.push(p - 1); }
      if (px < w - 1 && o.cells[p + 1] === target) { o.cells[p + 1] = c; stack.push(p + 1); }
      if (py > 0 && o.cells[p - w] === target) { o.cells[p - w] = c; stack.push(p - w); }
      if (py < h - 1 && o.cells[p + w] === target) { o.cells[p + w] = c; stack.push(p + w); }
    }
    return o;
  }
  function flipH(g) {
    var o = make(g.w, g.h, '.'), x, y;
    for (y = 0; y < g.h; y++) for (x = 0; x < g.w; x++) o.cells[y * g.w + (g.w - 1 - x)] = g.cells[y * g.w + x];
    return o;
  }
  function flipV(g) {
    var o = make(g.w, g.h, '.'), x, y;
    for (y = 0; y < g.h; y++) for (x = 0; x < g.w; x++) o.cells[(g.h - 1 - y) * g.w + x] = g.cells[y * g.w + x];
    return o;
  }
  function shift(g, dx, dy) {
    var o = make(g.w, g.h, '.'), x, y;
    for (y = 0; y < g.h; y++) {
      var ny = (((y + dy) % g.h) + g.h) % g.h;
      for (x = 0; x < g.w; x++) o.cells[ny * g.w + (((x + dx) % g.w) + g.w) % g.w] = g.cells[y * g.w + x];
    }
    return o;
  }
  function resize(g, w, h, fillCh) {
    var o = make(w, h, fillCh || '.'), x, y;
    var mw = Math.min(w, g.w), mh = Math.min(h, g.h);
    for (y = 0; y < mh; y++) for (x = 0; x < mw; x++) o.cells[y * w + x] = g.cells[y * g.w + x];
    return o;
  }
  function replaceGlyph(g, fromCh, toCh) {
    var o = clone(g), f = cleanGlyph(fromCh, '.'), t = cleanGlyph(toCh, '.');
    if (f === t) return o;
    for (var i = 0; i < o.cells.length; i++) if (o.cells[i] === f) o.cells[i] = t;
    return o;
  }
  function makeUndo(limit) {
    var max = limit || 50, past = [], future = [];
    return {
      push: function (snap) { past.push(snap); if (past.length > max) past.shift(); future.length = 0; },
      undo: function (cur) { if (!past.length) return null; future.push(cur); return past.pop(); },
      redo: function (cur) { if (!future.length) return null; past.push(cur); return future.pop(); },
      canUndo: function () { return past.length > 0; },
      canRedo: function () { return future.length > 0; },
      clear: function () { past.length = 0; future.length = 0; }
    };
  }

  // ---- 3-shape scanner ---------------------------------------------------------------------------------------
  function isCodeAt(hl, src, off) {
    if (!EP.Lex || !EP.Lex.ctxAt) return true;
    return EP.Lex.ctxAt(hl, src, off) === 'code';
  }
  function makeHighlighter(src) {
    if (!EP.Lex || !EP.Lex.Highlighter) return null;
    var hl = new EP.Lex.Highlighter();
    hl.update(src);
    return hl;
  }
  // Scan row-loader calls in toks within [minOff, maxOff)
  function scanRowCalls(text, toks, minOff, maxOff) {
    var calls = [], n = toks.length, i = 0;
    for (; i < n; i++) {
      var t = toks[i];
      if (t.s < minOff) continue;
      if (t.s >= maxOff) break;
      if (t.k !== 'id') continue;
      if (i > 0 && toks[i - 1].k === 'p' && toks[i - 1].t === '.') continue;
      var lp = toks[i + 1], idxTok = toks[i + 2], cm = toks[i + 3], strTok = toks[i + 4];
      if (!lp || lp.t !== '(' || !idxTok || idxTok.k !== 'num' || !/^\d+$/.test(idxTok.t) || !cm || cm.t !== ',' || !strTok || strTok.k !== 'str') continue;
      if (text.substr(strTok.s, 4) === 'r"""') continue;
      var decoded = decodeQuoted(text.slice(strTok.s, strTok.e));
      if (decoded === null || decoded.length < MIN_DIM || decoded.length > MAX_DIM) continue;
      // Walk to closing ')' at depth 0
      var d = 0, j = i + 5;
      for (; j < n; j++) {
        var u = toks[j];
        if (u.k !== 'p') continue;
        if (u.t === '(' || u.t === '[' || u.t === '{') d++;
        else if (u.t === ')' || u.t === ']' || u.t === '}') { if (d === 0) break; d--; }
      }
      if (j >= n || toks[j].t !== ')') continue;
      if (j + 1 >= n || toks[j + 1].k !== 'p' || toks[j + 1].t !== ';') continue;
      var semi = toks[j + 1];
      if (semi.e > maxOff) continue;
      calls.push({
        fn: t.t,
        rowIdx: Number(idxTok.t),
        rowText: decoded,
        strRange: [strTok.s, strTok.e],
        idxRange: [idxTok.s, idxTok.e],
        callRange: [t.s, semi.e],
        extraText: text.slice(strTok.e, toks[j].s),
        tokStart: i,
        tokEnd: j + 1
      });
      i = j + 1;
    }
    return calls;
  }
  function groupRowRuns(calls) {
    var runs = [], i = 0;
    while (i < calls.length) {
      if (calls[i].rowIdx !== 0) { i++; continue; }
      var fn = calls[i].fn, w = calls[i].rowText.length;
      var run = [calls[i]], j = i + 1;
      while (j < calls.length) {
        var prev = run[run.length - 1], cur = calls[j];
        if (cur.fn === fn && cur.rowIdx === run.length && cur.rowText.length === w && cur.tokStart === prev.tokEnd + 1) {
          run.push(cur); j++;
        } else break;
      }
      if (run.length >= MIN_DIM && validDims(w, run.length)) {
        runs.push(run);
        i = j;
      } else {
        i++;
      }
    }
    return runs;
  }
  function excludedRawCall(toks, strTokIdx) {
    // Exclude sprite(r"""..."""), zsprite(r"""..."""), music(r"""...""")
    if (strTokIdx >= 2 && toks[strTokIdx - 1].t === '(' && toks[strTokIdx - 2].k === 'id') {
      var fn = toks[strTokIdx - 2].t;
      if (fn === 'sprite' || fn === 'zsprite' || fn === 'music') return true;
    }
    return false;
  }
  function findRawInRange(text, toks, minOff, maxOff) {
    for (var i = 0; i < toks.length; i++) {
      var t = toks[i];
      if (t.s < minOff) continue;
      if (t.e > maxOff) break;
      if (t.k === 'str' && t.e - t.s >= 7 && text.substr(t.s, 4) === 'r"""' && text.substr(t.e - 3, 3) === '"""') {
        if (excludedRawCall(toks, i)) continue;
        return { tokIdx: i, open: t.s, close: t.e, bodyRange: [t.s + 4, t.e - 3] };
      }
    }
    return null;
  }
  function inferTilePxFromSource(text, loaderFn) {
    var m = /\b(?:TILE_PX|TM_TILE)\s*:\s*i64\s*=\s*(\d+)/.exec(text);
    if (m) {
      var v = Number(m[1]);
      if (v >= MIN_TILE_PX && v <= MAX_TILE_PX) return v;
    }
    return (loaderFn && /^tm_/.test(loaderFn)) ? 12 : DEFAULT_TILE_PX;
  }

  function scanAll(text, toks) {
    if (typeof text !== 'string' || !text.length) return [];
    var ts = toks || (EP.Sym ? EP.Sym.scan(text) : []);
    var starts = lineStartsOf(text);
    var nLines = starts.length;
    var hl = null;
    function codeOk(off) {
      if (!hl) hl = makeHighlighter(text);
      return isCodeAt(hl, text, off);
    }
    var lineOf = function (i) {
      var s = starts[i], e = (i + 1 < nLines) ? starts[i + 1] - 1 : text.length;
      if (e > s && text.charCodeAt(e - 1) === 13) e--;
      return { s: s, e: e, text: text.slice(s, e) };
    };

    // Pass 1: find all // @map headers and // @map <name> end markers in code context
    var headers = [], ends = [], i, li;
    for (li = 0; li < nLines; li++) {
      var ln = lineOf(li);
      if (ln.text.indexOf('@map') < 0) continue;
      var em = MAP_END_RE.exec(ln.text);
      if (em && codeOk(ln.s)) {
        ends.push({ name: em[1], line: li + 1, s: ln.s, e: ln.e, after: (li + 1 < nLines) ? starts[li + 1] : text.length });
        continue;
      }
      var hm = parseMapHeader(ln.text);
      if (hm && codeOk(ln.s)) {
        headers.push({ h: hm, line: li + 1, li: li, s: ln.s, e: ln.e, after: (li + 1 < nLines) ? starts[li + 1] : text.length });
      }
    }

    var blocks = [];
    var covered = []; // [[start, end]] ranges owned by fenced or raw blocks

    // Match fenced (@map ... // @map <name> end) and raw (@map ... followed by r"""...""")
    for (i = 0; i < headers.length; i++) {
      var hd = headers[i];
      var nextHdrOff = (i + 1 < headers.length) ? headers[i + 1].s : text.length;
      var endMk = null;
      for (var j = 0; j < ends.length; j++) {
        if (ends[j].s > hd.s && ends[j].s < nextHdrOff && ends[j].name === hd.h.name) { endMk = ends[j]; break; }
      }
      if (endMk) {
        // Shape 1: kind === 'fenced'
        var rawHit = findRawInRange(text, ts, hd.after, endMk.s);
        var grid = null, innerKind = '', bodyRange = null, rowCalls = null, indent = '', closer = '', loaderFn = '';
        if (rawHit) {
          var pr = parseRawBody(text.slice(rawHit.bodyRange[0], rawHit.bodyRange[1]));
          if (pr.ok) {
            grid = pr.grid; innerKind = 'raw'; bodyRange = rawHit.bodyRange;
            indent = pr.indent; closer = pr.closer;
          }
        }
        if (!grid) {
          var rcalls = scanRowCalls(text, ts, hd.after, endMk.s);
          var rruns = groupRowRuns(rcalls);
          if (rruns.length) {
            var r0 = rruns[0];
            grid = fromRows(r0.map(function (c) { return c.rowText; }));
            innerKind = 'rows'; rowCalls = r0; loaderFn = r0[0].fn;
          }
        }
        if (grid && validDims(grid.w, grid.h)) {
          var tilePx = hd.h.tilePx || inferTilePxFromSource(text, loaderFn);
          var legend = inferLegend(grid, loaderFn, hd.h.legend);
          blocks.push({
            kind: 'fenced',
            innerKind: innerKind,
            name: hd.h.name,
            line: hd.line,
            range: [hd.s, endMk.after],
            headerRange: [hd.s, hd.e],
            headerIndent: hd.h.indent,
            bodyRange: bodyRange,
            bodyIndent: indent,
            bodyCloser: closer,
            rowCalls: rowCalls,
            loaderFn: loaderFn,
            gen: hd.h.gen,
            tilePx: tilePx,
            grid: grid,
            legend: legend
          });
          covered.push([hd.s, endMk.after]);
        }
        continue;
      }

      // Shape 3: kind === 'raw' (header directly above r"""...""" within 3 lines)
      var winEndLine = Math.min(nLines - 1, hd.li + 4);
      var winEnd = (winEndLine + 1 < nLines) ? starts[winEndLine + 1] : text.length;
      // Find first r""" token starting between hd.after and winEnd
      var rawTok = null;
      for (var ti = 0; ti < ts.length; ti++) {
        var tk = ts[ti];
        if (tk.s < hd.after) continue;
        if (tk.s >= winEnd) break;
        if (tk.k === 'str' && tk.e - tk.s >= 7 && text.substr(tk.s, 4) === 'r"""' && text.substr(tk.e - 3, 3) === '"""') {
          if (!excludedRawCall(ts, ti)) { rawTok = tk; break; }
        }
      }
      if (rawTok) {
        var pr3 = parseRawBody(text.slice(rawTok.s + 4, rawTok.e - 3));
        if (pr3.ok && validDims(pr3.grid.w, pr3.grid.h)) {
          var tilePx3 = hd.h.tilePx || inferTilePxFromSource(text, '');
          var legend3 = inferLegend(pr3.grid, '', hd.h.legend);
          var endOff3 = rawTok.e;
          blocks.push({
            kind: 'raw',
            innerKind: 'raw',
            name: hd.h.name,
            line: hd.line,
            range: [hd.s, endOff3],
            headerRange: [hd.s, hd.e],
            headerIndent: hd.h.indent,
            bodyRange: [rawTok.s + 4, rawTok.e - 3],
            bodyIndent: pr3.indent,
            bodyCloser: pr3.closer,
            rowCalls: null,
            loaderFn: '',
            gen: false,
            tilePx: tilePx3,
            grid: pr3.grid,
            legend: legend3
          });
          covered.push([hd.s, endOff3]);
        }
      }
    }

    function isCovered(s, e) {
      for (var k = 0; k < covered.length; k++) if (s < covered[k][1] && e > covered[k][0]) return true;
      return false;
    }

    // Pass 2: Shape 2: kind === 'rows' (contiguous row-loader calls outside fenced blocks)
    var allCalls = scanRowCalls(text, ts, 0, text.length).filter(function (c) { return !isCovered(c.callRange[0], c.callRange[1]); });
    var runs = groupRowRuns(allCalls);
    var symIdx = runs.length && EP.Sym ? EP.Sym.index(text) : null;
    var usedNames = Object.create(null);
    for (i = 0; i < blocks.length; i++) usedNames[blocks[i].name] = true;

    for (i = 0; i < runs.length; i++) {
      var run = runs[i];
      var firstCall = run[0], lastCall = run[run.length - 1];
      var firstLi = lineIdxOf(starts, firstCall.callRange[0]);
      var grid2 = fromRows(run.map(function (c) { return c.rowText; }));
      var fnSym = symIdx && EP.Sym.fnAt ? EP.Sym.fnAt(symIdx, firstCall.callRange[0]) : null;
      var baseName = fnSym ? fnSym.name : ('rows_L' + (firstLi + 1));
      var name2 = baseName, suffix = 2;
      while (usedNames[name2]) { name2 = baseName + '_' + suffix; suffix++; }
      usedNames[name2] = true;

      // Check for optional // @map-legend line right above firstCall
      var legComment = null, legRange = null, customLegend = null, legTilePx = 0;
      if (firstLi > 0) {
        var prevLn = lineOf(firstLi - 1);
        var lc = parseLegendComment(prevLn.text);
        if (lc && codeOk(prevLn.s)) {
          legComment = lc;
          legRange = [prevLn.s, prevLn.e];
          customLegend = lc.legend;
          legTilePx = lc.tilePx;
        }
      }
      var tilePx2 = legTilePx || inferTilePxFromSource(text, firstCall.fn);
      var legend2 = inferLegend(grid2, firstCall.fn, customLegend);
      var blockStart = legRange ? legRange[0] : starts[firstLi];
      var lastLi = lineIdxOf(starts, lastCall.callRange[1]);
      var blockEnd = (lastLi + 1 < nLines) ? starts[lastLi + 1] : text.length;

      blocks.push({
        kind: 'rows',
        innerKind: 'rows',
        name: name2,
        line: firstLi + 1,
        range: [blockStart, blockEnd],
        headerRange: legRange,
        headerIndent: leadOf(lineOf(firstLi).text),
        bodyRange: null,
        bodyIndent: '',
        bodyCloser: '',
        rowCalls: run,
        loaderFn: firstCall.fn,
        gen: false,
        tilePx: tilePx2,
        grid: grid2,
        legend: legend2,
        hasLegendComment: !!legComment
      });
    }

    blocks.sort(function (a, b) { return a.range[0] - b.range[0]; });
    return blocks;
  }

  function findAt(text, off, toks) {
    var blocks = scanAll(text, toks);
    for (var i = 0; i < blocks.length; i++) {
      if (off >= blocks[i].range[0] && off <= blocks[i].range[1]) return blocks[i];
    }
    return null;
  }

  function scanCart(activePath, activeText, otherFiles) {
    var active = scanAll(activeText);
    var others = [];
    var all = [];
    var i, j;
    for (i = 0; i < active.length; i++) all.push({ path: activePath || 'main.ember', block: active[i], active: true });
    if (Array.isArray(otherFiles)) {
      for (i = 0; i < otherFiles.length; i++) {
        var f = otherFiles[i];
        if (!f || typeof f.text !== 'string') continue;
        var bs = scanAll(f.text);
        others.push({ path: f.path, blocks: bs });
        for (j = 0; j < bs.length; j++) all.push({ path: f.path, block: bs[j], active: false });
      }
    }
    return { active: active, others: others, all: all };
  }

  // ---- standalone gen=1 Ember code generator -----------------------------------------------------------------
  function formatZeroArray(n) {
    var perLine = 16, lines = [], row = [], i;
    for (i = 0; i < n; i++) {
      row.push('0');
      if (row.length === perLine || i === n - 1) {
        lines.push('    ' + row.join(',') + (i === n - 1 ? '' : ','));
        row = [];
      }
    }
    return '[\n' + lines.join('\n') + '\n]';
  }
  function print(map) {
    var name = map.name;
    var g = map.grid;
    var w = g.w, h = g.h, n = w * h;
    var tilePx = clampi(map.tilePx || DEFAULT_TILE_PX, MIN_TILE_PX, MAX_TILE_PX);
    var legend = inferLegend(g, '', map.legend);
    var rows = rowsOf(g);
    var out = [];
    out.push(formatMapHeader('', name, w, h, tilePx, true, legend));
    out.push('global map_' + name + ': u8[' + n + '] = ' + formatZeroArray(n) + ';');
    out.push('fn map_' + name + '_load() {');
    out.push('    let raw: u8[] = r"""');
    for (var y = 0; y < h; y++) out.push(rows[y]);
    out.push('""";');
    out.push('    let mut tx: i64 = 0;');
    out.push('    let mut ty: i64 = 0;');
    out.push('    let mut idx: i64 = 0;');
    out.push('    while (ty < ' + h + ') {');
    out.push('        let ch: i64 = raw[idx] as i64;');
    out.push('        idx += 1;');
    out.push('        if (ch == 10 || ch == 13) {');
    out.push('            if (tx > 0) { ty += 1; tx = 0; }');
    out.push('        } else if (tx < ' + w + ') {');
    out.push('            let mut v: i64 = 0;');
    for (var k = 0; k < legend.length; k++) {
      var e = legend[k];
      var kw = k === 0 ? 'if' : 'else if';
      out.push('            ' + kw + ' (ch == ' + e.ch.charCodeAt(0) + ') { v = ' + e.id + '; }');
    }
    out.push('            map_' + name + '[ty * ' + w + ' + tx] = v as u8;');
    out.push('            tx += 1;');
    out.push('        }');
    out.push('    }');
    out.push('}');
    out.push('fn map_' + name + '_get(tx: i64, ty: i64) -> i64 {');
    out.push('    if (tx < 0 || tx >= ' + w + ' || ty < 0 || ty >= ' + h + ') { return -1; }');
    out.push('    return map_' + name + '[ty * ' + w + ' + tx] as i64;');
    out.push('}');
    out.push('fn map_' + name + '_set(tx: i64, ty: i64, v: i64) {');
    out.push('    if (tx < 0 || tx >= ' + w + ' || ty < 0 || ty >= ' + h + ') { return; }');
    out.push('    map_' + name + '[ty * ' + w + ' + tx] = v as u8;');
    out.push('}');
    out.push('fn map_' + name + '_draw(ox: i64, oy: i64) {');
    out.push('    for (let mut ty: i64 = 0; ty < ' + h + '; ty += 1) {');
    out.push('        let py: i64 = oy + ty * ' + tilePx + ';');
    out.push('        if (py + ' + tilePx + ' <= 0 || py >= 144) { continue; }');
    out.push('        let row: i64 = ty * ' + w + ';');
    out.push('        for (let mut tx: i64 = 0; tx < ' + w + '; tx += 1) {');
    out.push('            let px: i64 = ox + tx * ' + tilePx + ';');
    out.push('            if (px + ' + tilePx + ' <= 0 || px >= 160) { continue; }');
    out.push('            let t: i64 = map_' + name + '[row + tx] as i64;');
    // Deduplicate draw branches by tile id
    var seenId = Object.create(null), branchCount = 0;
    for (var d = 0; d < legend.length; d++) {
      var le = legend[d];
      if (seenId[le.id]) continue;
      seenId[le.id] = true;
      var dkw = branchCount === 0 ? 'if' : 'else if';
      branchCount++;
      if (le.spr >= 0) {
        out.push('            ' + dkw + ' (t == ' + le.id + ') { spr(' + le.spr + ', px, py, 0); }');
      } else {
        out.push('            ' + dkw + ' (t == ' + le.id + ') { color(' + le.col + '); rect(px, py, ' + tilePx + ', ' + tilePx + '); }');
      }
    }
    out.push('        }');
    out.push('    }');
    out.push('}');
    out.push('// @map ' + name + ' end');
    return out.join('\n') + '\n';
  }

  // ---- lossless writeBack across all 3 shapes ----------------------------------------------------------------
  function buildRowsReplacement(text, rowCalls, grid) {
    var rows = rowsOf(grid), oldN = rowCalls.length, newN = rows.length;
    var first = rowCalls[0], last = rowCalls[oldN - 1];
    // Preserve exact column alignment and inter-call whitespace/comments
    var starts = lineStartsOf(text);
    var firstLineIdx = lineIdxOf(starts, first.callRange[0]);
    var startOff = first.callRange[0];
    var endOff = last.callRange[1];
    var indent = leadOf(text.slice(starts[firstLineIdx], first.callRange[0]));
    var keep = Math.min(oldN, newN), out = '', i;

    // Determine column padding between comma and opening quote from existing rows
    var maxDigits = String(newN - 1).length;
    var sampleCommaToQuote = first.strRange[0] - first.idxRange[1]; // e.g. `,  ` (len 3 for 1-digit index)
    var padTarget = Math.max(2, sampleCommaToQuote + (first.idxRange[1] - first.idxRange[0]));

    for (i = 0; i < keep; i++) {
      var c = rowCalls[i];
      if (i > 0) out += text.slice(rowCalls[i - 1].callRange[1], c.callRange[0]);
      // Splice original text up to string literal, replace string, keep trailing args
      out += text.slice(c.callRange[0], c.strRange[0]) + encodeQuoted(rows[i]) + text.slice(c.strRange[1], c.callRange[1]);
    }
    if (newN > oldN) {
      var tmpl = rowCalls[oldN - 1];
      for (i = oldN; i < newN; i++) {
        var idxStr = String(i);
        var spaces = Math.max(1, padTarget - idxStr.length - 1);
        var pad = '';
        for (var sp = 0; sp < spaces; sp++) pad += ' ';
        out += '\n' + indent + tmpl.fn + '(' + idxStr + ',' + pad + encodeQuoted(rows[i]) + tmpl.extraText + ');';
      }
    } else if (newN < oldN) {
      // Truncate cleanly at end of row newN - 1; endOff remains last.callRange[1] so dropped rows disappear
      void maxDigits;
    }
    return { start: startOff, end: endOff, text: out };
  }

  function writeBack(text, block, g, opts) {
    opts = opts || {};
    if (!block || !g || !validDims(g.w, g.h)) return { error: 'dimensions must be 2..64 and W*H <= 2048' };
    var newTilePx = opts.tilePx !== undefined ? clampi(opts.tilePx | 0, MIN_TILE_PX, MAX_TILE_PX) : block.tilePx;
    var newLegend = opts.legend ? cloneLegend(opts.legend) : block.legend;
    var gridSame = equal(g, block.grid);
    var tileSame = newTilePx === block.tilePx;
    var legSame = legendEqual(newLegend, block.legend);
    if (gridSame && tileSame && legSame) return null;

    var start = 0, end = 0, repl = '';
    if (block.kind === 'fenced' && block.gen) {
      start = block.range[0];
      end = block.range[1];
      repl = print({ name: block.name, grid: g, tilePx: newTilePx, legend: newLegend });
    } else if (block.kind === 'fenced' || block.kind === 'raw') {
      var newHdr = formatMapHeader(block.headerIndent, block.name, g.w, g.h, newTilePx, false, newLegend);
      var hdrChanged = text.slice(block.headerRange[0], block.headerRange[1]) !== newHdr;
      if (block.innerKind === 'rows' && block.rowCalls) {
        var rEdit = buildRowsReplacement(text, block.rowCalls, g);
        if (hdrChanged) {
          start = block.headerRange[0];
          end = rEdit.end;
          repl = newHdr + text.slice(block.headerRange[1], rEdit.start) + rEdit.text;
        } else {
          start = rEdit.start;
          end = rEdit.end;
          repl = rEdit.text;
        }
      } else {
        var newBody = serializeRawBody(g, block.bodyIndent, block.bodyCloser);
        if (hdrChanged) {
          start = block.headerRange[0];
          end = block.bodyRange[1];
          repl = newHdr + text.slice(block.headerRange[1], block.bodyRange[0]) + newBody;
        } else {
          start = block.bodyRange[0];
          end = block.bodyRange[1];
          repl = newBody;
        }
      }
    } else if (block.kind === 'rows') {
      var edit = buildRowsReplacement(text, block.rowCalls, g);
      var wantLegendLine = block.hasLegendComment || !legSame || !tileSame;
      if (wantLegendLine) {
        var legLine = block.headerIndent + '// @map-legend tile=' + newTilePx + ' legend ' + formatLegend(newLegend);
        if (block.hasLegendComment && block.headerRange) {
          start = block.headerRange[0];
          end = edit.end;
          repl = legLine + text.slice(block.headerRange[1], edit.start) + edit.text;
        } else {
          var starts = lineStartsOf(text);
          var fli = lineIdxOf(starts, edit.start);
          var lineStart = starts[fli];
          start = lineStart;
          end = edit.end;
          repl = legLine + '\n' + text.slice(lineStart, edit.start) + edit.text;
        }
      } else {
        start = edit.start;
        end = edit.end;
        repl = edit.text;
      }
    } else {
      return { error: 'unknown map block kind' };
    }

    if (text.slice(start, end) === repl) return null;
    if (cartTooBig(text, utf8Len(text.slice(start, end)), repl)) {
      return { error: 'the cart would pass 1,048,576 bytes' };
    }
    return { start: start, end: end, text: repl };
  }

  // ---- top-level insert planner (mirrors music_kit.js) -------------------------------------------------------
  function topDecls(src, sym) {
    var toks = sym.toks, byOff = Object.create(null), decls = [], i;
    for (i = 0; i < toks.length; i++) if (toks[i].k === 'id') byOff[toks[i].s] = i;
    for (i = 0; i < sym.syms.length; i++) {
      var sy = sym.syms[i];
      if (sy.name.indexOf('::') >= 0) continue;
      var ti = byOff[sy.off];
      if (ti === undefined || ti < 1) continue;
      var start = toks[ti - 1].s, end = -1;
      if ((sy.kind === 'fn' || sy.kind === 'struct' || sy.kind === 'enum') && sy.body && sy.body[0] >= 0) end = sy.body[1];
      else {
        for (var j = ti + 1; j < toks.length; j++) if (toks[j].k === 'p' && toks[j].t === ';') { end = toks[j].e; break; }
        if (end < 0) end = src.length;
      }
      decls.push({ start: start, end: end });
    }
    decls.sort(function (a, b) { return a.start - b.start; });
    return decls;
  }
  function anchorBefore(src, starts, declStart) {
    var li = lineIdxOf(starts, declStart);
    var lineHead = src.slice(starts[li], declStart);
    var annM = /(?:@[A-Za-z_][A-Za-z0-9_]*(?:\([^)]*\))?\s*)+$/.exec(lineHead);
    var annAt = annM ? annM.index : lineHead.length;
    if (/\S/.test(lineHead.slice(0, annAt))) return starts[li] + annAt;
    while (li > 0) {
      var pt = src.slice(starts[li - 1], starts[li] - 1), tt = pt.replace(/^\s+/, '');
      if ((tt.charAt(0) === '@' || tt.slice(0, 2) === '//') && !MAP_END_RE.test(pt)) li--;
      else break;
    }
    return starts[li];
  }
  function planInsert(src, caret, map, opts) {
    opts = opts || {};
    function fail(msg) { return { ok: false, at: 0, del: '', ins: '', caret: caret || 0, msg: msg }; }
    if (!map || typeof map.name !== 'string' || !NAME_RE.test(map.name)) {
      return fail('Map name must be a lowercase letter followed by up to 23 lowercase letters, digits or _.');
    }
    var g = map.grid;
    if (!g || !validDims(g.w, g.h)) {
      return fail('W and H must be whole numbers from 2 to 64 with W * H <= 2048.');
    }
    var tilePx = clampi(map.tilePx || DEFAULT_TILE_PX, MIN_TILE_PX, MAX_TILE_PX);
    var name = map.name;
    var sym = opts.sym || (EP.Sym ? EP.Sym.index(src) : { syms: [], toks: [] });
    var every = sym.all || sym.syms || [];
    var needNames = Object.create(null);
    needNames['map_' + name] = true;
    needNames['map_' + name + '_load'] = true;
    needNames['map_' + name + '_get'] = true;
    needNames['map_' + name + '_set'] = true;
    needNames['map_' + name + '_draw'] = true;
    var i;
    for (i = 0; i < every.length; i++) {
      var sy = every[i];
      if (sy.name.indexOf('::') >= 0) continue;
      if (needNames[sy.name]) {
        return fail("The name '" + sy.name + "' is already used (line " + sy.line + '). Pick another map name.');
      }
    }
    var existing = scanAll(src, sym.toks);
    for (i = 0; i < existing.length; i++) {
      if (existing[i].name === name) {
        return fail("A map named '" + name + "' already exists at line " + existing[i].line + '. Pick another name.');
      }
    }
    var blockText = print({ name: name, grid: g, tilePx: tilePx, legend: map.legend || defaultLegend() });
    // Choose a safe top-level placement: right before the enclosing top-level decl (or end of file)
    var starts = lineStartsOf(src);
    var decls = topDecls(src, sym);
    var at = src.length;
    var c = clampi(caret || 0, 0, src.length);
    for (i = 0; i < decls.length; i++) {
      var d = decls[i], anc = anchorBefore(src, starts, d.start);
      if (c >= anc && c <= d.end) { at = anc; break; }
    }
    // Ensure clean newline boundaries around the inserted block
    var prefix = (at > 0 && src.charAt(at - 1) !== '\n') ? '\n\n' : (at > 0 && at < src.length && src.charAt(at - 1) === '\n' ? '\n' : '');
    if (at === src.length && src.length > 0) prefix = src.charAt(src.length - 1) === '\n' ? '\n' : '\n\n';
    var suffix = (at < src.length && src.charAt(at) !== '\n') ? '\n' : '';
    var ins = prefix + blockText + suffix;
    if (cartTooBig(src, 0, ins)) return fail('The cart would pass 1,048,576 bytes.');
    var newCaret = at + prefix.length;
    return {
      ok: true,
      at: at,
      del: '',
      ins: ins,
      caret: newCaret,
      msg: 'Added map_' + name + ' (' + g.w + 'x' + g.h + '). Call map_' + name + '_load(); and map_' + name + '_draw(0, 0); in your code.'
    };
  }

  EP.Tilemap = {
    MIN_DIM: MIN_DIM,
    MAX_DIM: MAX_DIM,
    MAX_CELLS: MAX_CELLS,
    MAX_SRC: MAX_SRC,
    MIN_TILE_PX: MIN_TILE_PX,
    MAX_TILE_PX: MAX_TILE_PX,
    DEFAULT_TILE_PX: DEFAULT_TILE_PX,
    NAME_RE: NAME_RE,
    PALETTE_NAMES: PALETTE_NAMES,
    make: make,
    fromRows: fromRows,
    rowsOf: rowsOf,
    clone: clone,
    equal: equal,
    get: get,
    paint: paint,
    line: line,
    rect: rect,
    flood: flood,
    flipH: flipH,
    flipV: flipV,
    shift: shift,
    resize: resize,
    replaceGlyph: replaceGlyph,
    makeUndo: makeUndo,
    parseLegendTokens: parseLegendTokens,
    formatLegend: formatLegend,
    inferLegend: inferLegend,
    defaultLegend: defaultLegend,
    nextFreeGlyph: nextFreeGlyph,
    cloneLegend: cloneLegend,
    legendEqual: legendEqual,
    scanAll: scanAll,
    findAt: findAt,
    scanCart: scanCart,
    writeBack: writeBack,
    print: print,
    planInsert: planInsert
  };
})();
