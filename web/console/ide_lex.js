/* EP.Lex (pure, no DOM): per-line tokenizer with entry states, and an incremental highlighter.
 * Spec 2.13.2 / 4.E.5 / 4.E.11. Output is escaped HTML meant for the page's one marked HTML sink (4.E.11):
 * every source character passes through esc() (& < >), the output is element content only, and class names come
 * from the fixed CLASSES list.
 * Line states: 0 code, 1 block comment, 2 raw string, 3 sprite raw string. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});

  var KW = new Set(('if else while do for switch case default break continue return match in as try catch throw yield ' +
    'sizeof offsetof static_assert assert link import true false').split(' '));
  var DECL = new Set('let mut const global struct enum fn defer auto constexpr namespace priv'.split(' '));
  var TYPES = new Set('bool string i8 i16 i32 i64 u8 u16 u32 u64 f32 f64 void vec2 vec3'.split(' '));
  // the functions of a cart with an @shader (shader.md): drawn like natives, but not in the NATIVES table (a cart that calls them needs a shader)
  var SHADERW = new Set('shade fill lit dither before before_light fract mix normalize cross dot length dist sin cos tan atan2 sqrt exp log pow abs min floor smoothstep clamp max noise perlin layers hash hills hills3 bits low_bit walk vox_see vox_behind vox_paint vox_skin vox_skin_light vox_kind vox_glow vox_glow_sky vox_glow_lamp vox_light3 vox_clear vox_sunlit vox_ray vox_pos vox_dist vox_eye vox_depth deep vox_top vox_run vox_home'.split(' '));
  // the builtins of lists and maps (typed containers): written like calls, worked out by the compiler, not natives, so they are not in the NATIVES table. Like a native they are drawn wherever the name is called, so a function of the cart that has one of these names is drawn the same way (decision 2026-12: no scope tracking in the line lexer)
  var LISTW = new Set('push pop insert remove remove_swap clear reserve resize has get keys values'.split(' '));
  var ANNS = new Set(['@entry', '@on_tick', '@on_reload', '@event', '@wake', '@far', '@shader', '@grid', '@realtime', '@noinline', '@inline', '@param', '@plugin', '@preset', '@sidechain', '@export', '@obf', '@obf_keyed']);
  // RC 2.5 console natives (the editor's NATIVES table names; the logic test checks they agree).
  var NATIVES = new Set(('cls color pset pget sget rect rectb line circ circb sprite spr spr_fit cursor textscale text textw num ' +
    'numz pal palreset camera btn btnp stick voice tone beep rnd seed frame save load trace tracen ' +
    'zmode zclear zdepth ztent zsprite zget zhidden backlight light palette palette_fade palette_set palette_ui music music_stop music_pause music_volume music_duck music_pos ' +
    'music_lane music_filter music_tempo music_transpose music_vary music_section music_queue music_cue ' +
    'runtime_version runtime_draw_version ' +
    'lb_available lb_status lb_board lb_fetch lb_submit lb_count lb_rank lb_score lb_draw_name lb_name_char lb_my_rank ' +
    'vox_new vox_get vox_set vox_box vox_ball vox_tex vox_block vox_cam vox_look vox_sky vox_mark vox_draw vox_pick vox_at vox_spr vox_icon ' +
    'body_set body_size body_vel body_step body_get vox_light vox_relight vox_base vox_tidy vox_pack vox_unpack vox_path vox_toward blob_save blob_load blob_info pad_caps leaving gpu away vox_view at vox_endless vox_ready vox_face vox_saved vox_unsaved vox_world vox_world_count vox_world_nth vox_model vox_body vox_flow vox_level vox_dip vox_land flow_next flow_was vox_world_erase vox_sun thing_put thing_get thing_set thing_del thing_near thing_nth far').split(' '));

  var CLASSES = ['kw', 'decl', 'type', 'str', 'num', 'com', 'nat', 'ann', 'const', 'def', 'err', 'sw', 'sw-dot'];
  for (var ci = 0; ci < 16; ci++) CLASSES.push('sw-' + ci);

  var RE_ID = /[A-Za-z_][A-Za-z0-9_]*/y;
  var RE_NUM = /(?:0[xX][0-9a-fA-F_]*|0[bB][01_]*|[0-9][0-9_]*(?:\.(?!\.)[0-9_]*)?(?:[eE][+-]?[0-9]+)?)[A-Za-z_0-9]*/y;
  // a character literal 'A' / '\n' / '\x41' (one ASCII character or escape; a u8 value) is drawn like a number
  var RE_CHAR = /'(?:\\x[0-9a-fA-F]{2}|\\[^x\n]|[^\\'\n])'/y;
  var RE_CONST = /^[A-Z][A-Z0-9_]+$/;
  var RE_AMP = /[&<>]/g;
  var ESC = { '&': '&amp;', '<': '&lt;', '>': '&gt;' };
  function esc(s) { return String(s).replace(RE_AMP, function (c) { return ESC[c]; }); }
  function sp(cls, s) { return '<span class="' + cls + '">' + esc(s) + '</span>'; }

  function isWordCode(c) { return (c >= 48 && c <= 57) || (c >= 65 && c <= 90) || (c >= 97 && c <= 122) || c === 95; }

  // Is text[from, to) a sprite body: only hex digits, '.' and whitespace, with at least one hex digit or '.'
  // (RC 2.6; whitespace anywhere is ignored)?
  function isSpriteBody(text, from, to) {
    var any = false;
    for (var i = from; i < to; i++) {
      var c = text.charCodeAt(i);
      if ((c >= 48 && c <= 57) || (c >= 97 && c <= 102) || (c >= 65 && c <= 70) || c === 46) any = true;
      else if (c !== 32 && c !== 9 && c !== 10 && c !== 13) return false;
    }
    return any;
  }

  function swatches(s) {
    var o = '';
    for (var i = 0; i < s.length; i++) {
      var c = s.charCodeAt(i);
      if (c === 46) o += '<span class="sw sw-dot">.</span>';
      else if ((c >= 48 && c <= 57) || (c >= 97 && c <= 102) || (c >= 65 && c <= 70)) {
        o += '<span class="sw sw-' + parseInt(s.charAt(i), 16) + '">' + s.charAt(i) + '</span>';
      } else o += esc(s.charAt(i));
    }
    return o;
  }

  // lexLine(line, stIn, look) -> { html, st, br, pu, cx, ut }
  //   st  : the entry state of the next line
  //   br  : [[col, ch], ...] for ( ) [ ] { } in code only
  //   pu  : [[col, ch], ...] for , ; in code only (used by EP.Sym.callAt)
  //   cx  : context at the END of the line text: 'code' | 'com' | 'str' | 'raw' (ctxAt lexes a prefix)
  //   ut  : '*/' or '"""' when this line holds an opener with no closer anywhere below (needs look), else ''
  // look = { text, lineStart } is optional (4.E.5): without it nothing is marked err and every r""" body is state 2.
  // the inside of a raw string: plain, but in a cart that names its colours, the names of a palette text (`34503a:MOSS`) are drawn in their colours
  var RE_PTOK = /^(#?[0-9a-fA-F]{6}(?:\*[0-6])?:)([A-Z][A-Z0-9_]{0,9})$/;
  function strBody(text, look) {
    if (PSLOT === null || !look || !look.pal || text.indexOf(':') < 0) return sp('str', text);
    var parts = text.split(/(\s+)/), o = '', buf = '', i, m;
    for (i = 0; i < parts.length; i++) {
      m = RE_PTOK.exec(parts[i]);
      if (m && Object.prototype.hasOwnProperty.call(PSLOT, m[2])) {
        o += sp('str', buf + m[1]) + sp('pn sw-' + PSLOT[m[2]], m[2]); buf = '';
      } else buf += parts[i];
    }
    return buf ? o + sp('str', buf) : o;
  }

  function lexLine(line, stIn, look) {
    var o = '', i = 0, n = line.length, st = stIn | 0;
    var br = [], pu = [], ut = '', cx = 'code';
    if (st === 1) {
      var k0 = line.indexOf('*/');
      if (k0 < 0) return { html: sp('com', line), st: 1, br: br, pu: pu, cx: 'com', ut: '' };
      o += sp('com', line.slice(0, k0 + 2)); i = k0 + 2; st = 0;
    } else if (st === 2 || st === 3) {
      var k1 = line.indexOf('"""');
      var body = k1 < 0 ? line : line.slice(0, k1);
      o += st === 3 ? swatches(body) : strBody(body, look);
      if (k1 < 0) return { html: o, st: st, br: br, pu: pu, cx: 'raw', ut: '' };
      o += sp('str', '"""'); i = k1 + 3; st = 0;
    }
    var plain = i;
    var prevFn = false;
    while (i < n) {
      var c = line.charCodeAt(i);
      if (c === 47) {
        var c1 = line.charCodeAt(i + 1);
        if (c1 === 47) {
          if (plain < i) o += esc(line.slice(plain, i));
          o += sp('com', line.slice(i)); plain = n; i = n; cx = 'com'; break;
        }
        if (c1 === 42) {
          if (plain < i) o += esc(line.slice(plain, i));
          var k = line.indexOf('*/', i + 2);
          if (k < 0) {
            if (look && look.text.indexOf('*/', look.lineStart + i + 2) < 0) {
              ut = '*/'; o += sp('err', line.slice(i)); plain = n; i = n; cx = 'com'; break;
            }
            o += sp('com', line.slice(i));
            return { html: o, st: 1, br: br, pu: pu, cx: 'com', ut: '' };
          }
          o += sp('com', line.slice(i, k + 2)); i = k + 2; plain = i; continue;
        }
      }
      if (c === 114 && line.charCodeAt(i + 1) === 34 && line.charCodeAt(i + 2) === 34 && line.charCodeAt(i + 3) === 34 &&
          (i === 0 || !isWordCode(line.charCodeAt(i - 1)))) {
        if (plain < i) o += esc(line.slice(plain, i));
        var sprite = false;
        if (look) {
          var from = look.lineStart + i + 4;
          var k2 = look.text.indexOf('"""', from);
          if (k2 < 0) {
            ut = '"""'; o += sp('err', line.slice(i)); plain = n; i = n; cx = 'raw'; break;
          }
          sprite = isSpriteBody(look.text, from, k2);
          // a zsprite( depth map uses the same digits, but they are depth offsets, not palette colours
          if (sprite && /\bzsprite\s*\(\s*$/.test(line.slice(0, i))) sprite = false;
        }
        o += sp('str', 'r"""'); i += 4;
        var k3 = line.indexOf('"""', i);
        var bd = k3 < 0 ? line.slice(i) : line.slice(i, k3);
        o += sprite ? swatches(bd) : strBody(bd, look);
        if (k3 < 0) return { html: o, st: sprite ? 3 : 2, br: br, pu: pu, cx: 'raw', ut: '' };
        o += sp('str', '"""'); i = k3 + 3; plain = i; continue;
      }
      if (c === 34) {
        if (plain < i) o += esc(line.slice(plain, i));
        var j = i + 1;
        while (j < n && line.charCodeAt(j) !== 34) { if (line.charCodeAt(j) === 92) j++; j++; }
        var closed = j < n;
        j = Math.min(n, j + 1);
        o += sp('str', line.slice(i, j)); i = j; plain = i;
        if (!closed) cx = 'str';
        prevFn = false;
        continue;
      }
      if (c === 64) {
        RE_ID.lastIndex = i + 1;
        var ma = RE_ID.exec(line);
        if (ma) {
          if (plain < i) o += esc(line.slice(plain, i));
          var w0 = '@' + ma[0];
          o += ANNS.has(w0) ? sp('ann', w0) : esc(w0);
          i += w0.length; plain = i; prevFn = false; continue;
        }
      }
      if (c === 39) {
        RE_CHAR.lastIndex = i;
        var mc = RE_CHAR.exec(line);
        if (mc) {
          if (plain < i) o += esc(line.slice(plain, i));
          o += sp('num', mc[0]); i += mc[0].length; plain = i; prevFn = false; continue;
        }
      }
      if (c >= 48 && c <= 57) {
        RE_NUM.lastIndex = i;
        var mn = RE_NUM.exec(line);
        if (plain < i) o += esc(line.slice(plain, i));
        o += sp('num', mn[0]); i += mn[0].length; plain = i; prevFn = false; continue;
      }
      if ((c >= 65 && c <= 90) || (c >= 97 && c <= 122) || c === 95) {
        RE_ID.lastIndex = i;
        var w = RE_ID.exec(line)[0];
        var cls = null;
        if (prevFn) cls = 'def';
        else if (PSLOT !== null && look && look.pal && PSLOT[w] !== undefined && Object.prototype.hasOwnProperty.call(PSLOT, w)) cls = 'pn sw-' + PSLOT[w];   // a name the cart gave one of its colours, drawn in that colour
        else if (KW.has(w)) cls = 'kw';
        else if (DECL.has(w)) cls = 'decl';
        else if (TYPES.has(w)) cls = 'type';
        else if (NATIVES.has(w) || SHADERW.has(w) || LISTW.has(w)) {
          var q = i + w.length;
          while (q < n && (line.charCodeAt(q) === 32 || line.charCodeAt(q) === 9)) q++;
          if (line.charCodeAt(q) === 40) cls = 'nat';
        } else if (w.length > 1 && c <= 90 && RE_CONST.test(w)) cls = 'const';
        prevFn = w === 'fn';
        if (cls) { if (plain < i) o += esc(line.slice(plain, i)); o += sp(cls, w); i += w.length; plain = i; }
        else i += w.length;
        continue;
      }
      if (c === 40 || c === 41 || c === 91 || c === 93 || c === 123 || c === 125) br.push([i, line.charAt(i)]);
      else if (c === 44 || c === 59) pu.push([i, line.charAt(i)]);
      if (c !== 32 && c !== 9) prevFn = false;
      i++;
    }
    if (plain < n) o += esc(line.slice(plain, n));
    return { html: o, st: 0, br: br, pu: pu, cx: cx, ut: ut };
  }

  // withLook: lex each line with the whole block as its look-ahead, so sprite art shows palette swatches as in the editor
  function lexBlock(text, withLook) {
    var src = String(text), lines = src.split('\n'), st = 0, off = 0, out = new Array(lines.length);
    for (var i = 0; i < lines.length; i++) {
      var r = lexLine(lines[i], st, withLook ? { text: src, lineStart: off } : null);
      out[i] = r.html; st = r.st; off += lines[i].length + 1;
    }
    return out.join('\n');
  }

  // tokens(line, stIn, look) -> { tokens: [[cls, text], ...], st }: the same scan as lexLine, as data instead of html.
  // cls is '' for plain text. The tokens joined are the line; empty spans are dropped.
  var RE_SPAN = /<span class="([^"]*)">([^<]*)<\/span>|([^<]+)/g;
  function unesc(s) { return s.replace(/&lt;|&gt;|&amp;/g, function (m) { return m === '&lt;' ? '<' : m === '&gt;' ? '>' : '&'; }); }
  function tokens(line, stIn, look) {
    var r = lexLine(line, stIn, look), out = [], m;
    RE_SPAN.lastIndex = 0;
    while ((m = RE_SPAN.exec(r.html))) {
      if (m[3] !== undefined) out.push(['', unesc(m[3])]);
      else if (m[2]) out.push([m[1], unesc(m[2])]);
    }
    return { tokens: out, st: r.st };
  }

  // ---- incremental highlighter ----------------------------------------------------------------------------
  function Highlighter() {
    if (!(this instanceof Highlighter)) return new Highlighter();
    this.lines = []; this.stIn = []; this.html = []; this.br = []; this.pu = [];
    this.stEnd = 0;
    this.utl = [];          // sorted line indices of every unterminated opener
    this.utk = [];          // the matching closers ('*/' or '"""')
    this.unterm = -1; this.untermCloser = '';
    this._starts = null;
  }

  Highlighter.prototype.starts = function () {
    if (this._starts) return this._starts;
    var a = new Array(this.lines.length), off = 0;
    for (var i = 0; i < a.length; i++) { a[i] = off; off += this.lines[i].length + 1; }
    this._starts = a;
    return a;
  };

  function anyHas(lines, from, to, needle) {
    for (var i = from; i < to; i++) if (lines[i].indexOf(needle) >= 0) return true;
    return false;
  }

  // update(text) -> { from, to, oldTo }: old lines [from, oldTo) were replaced by new lines [from, to).
  // An unchanged text returns { from: 0, to: 0, oldTo: 0 }.
  Highlighter.prototype.update = function (text) {
    var nl = text.split('\n');
    var ol = this.lines;
    var nn = nl.length, no = ol.length;
    var a = 0;
    while (a < nn && a < no && nl[a] === ol[a]) a++;
    var bo = no, bn = nn;
    while (bo > a && bn > a && nl[bn - 1] === ol[bo - 1]) { bo--; bn--; }
    if (a === nn && a === no) return { from: 0, to: 0, oldTo: 0 };
    var a0 = a;
    var self = this;
    function sIn(i) { return i < no ? self.stIn[i] : self.stEnd; }
    // 1) back up to the opener of a multi-line construct
    while (a > 0 && sIn(a) !== 0) a--;
    // 2) back up to an unterminated opener only if a changed line holds its closer (4.E.5); the first unterminated
    //    opener of each closer kind is enough, but all are checked because two kinds can be pending at once
    if (this.utl.length) {
      var hasC = anyHas(ol, a0, bo, '*/') || anyHas(nl, a0, bn, '*/');
      var hasR = anyHas(ol, a0, bo, '"""') || anyHas(nl, a0, bn, '"""');
      for (var u = 0; u < this.utl.length; u++) {
        var ul = this.utl[u];
        if (ul >= a) break;
        if ((this.utk[u] === '*/' && hasC) || (this.utk[u] === '"""' && hasR)) { a = ul; break; }
      }
      while (a > 0 && sIn(a) !== 0) a--;     // the opener may itself follow a closer on a continued line
    }
    var off = 0;
    for (var i0 = 0; i0 < a; i0++) off += nl[i0].length + 1;
    var st = a === 0 ? 0 : sIn(a);
    // after a back-up the entry state of `a` is already known (state 0 for an opener line); but when `a` is the
    // old end of text, the state is stEnd
    var newHtml = [], newSt = [], newBr = [], newPu = [], newUl = [], newUk = [];
    var j = a, k = a;
    for (; j < nn; j++) {
      if (j >= bn) {
        k = bo + (j - bn);
        if (k < no && this.stIn[k] === st) break;
      }
      newSt.push(st);
      var r = lexLine(nl[j], st, { text: text, lineStart: off, pal: true });
      if (r.ut) { newUl.push(j); newUk.push(r.ut); }
      newHtml.push(r.html); newBr.push(r.br); newPu.push(r.pu);
      st = r.st;
      off += nl[j].length + 1;
    }
    var oldEnd = j >= nn ? no : k;
    var delta = j - oldEnd;
    // unterminated list: keep < a, replace [a, oldEnd), shift >= oldEnd
    var ul2 = [], uk2 = [];
    for (var x = 0; x < this.utl.length; x++) if (this.utl[x] < a) { ul2.push(this.utl[x]); uk2.push(this.utk[x]); }
    for (var y = 0; y < newUl.length; y++) { ul2.push(newUl[y]); uk2.push(newUk[y]); }
    for (var z = 0; z < this.utl.length; z++) if (this.utl[z] >= oldEnd) { ul2.push(this.utl[z] + delta); uk2.push(this.utk[z]); }
    // non-variadic rebuild: splice.apply passes one argument per line and overflows the stack near 124k lines
    this.html = this.html.slice(0, a).concat(newHtml, this.html.slice(oldEnd));
    this.stIn = this.stIn.slice(0, a).concat(newSt, this.stIn.slice(oldEnd));
    this.br = this.br.slice(0, a).concat(newBr, this.br.slice(oldEnd));
    this.pu = this.pu.slice(0, a).concat(newPu, this.pu.slice(oldEnd));
    this.utl = ul2; this.utk = uk2;
    this.unterm = ul2.length ? ul2[0] : -1;
    this.untermCloser = ul2.length ? uk2[0] : '';
    if (j >= nn) this.stEnd = st;
    this.lines = nl;
    this._starts = null;
    return { from: a, to: j, oldTo: oldEnd };
  };

  // 'code' | 'com' | 'str' | 'raw' at offset off (lexes only the current line's prefix from its entry state)
  function ctxAt(hl, text, off) {
    var st = hl.starts(), lo = 0, hi = st.length - 1;
    if (!st.length) return 'code';
    while (lo < hi) { var m = (lo + hi + 1) >> 1; if (st[m] <= off) lo = m; else hi = m - 1; }
    var prefix = hl.lines[lo].slice(0, Math.max(0, off - st[lo]));
    return lexLine(prefix, hl.stIn[lo], { text: text, lineStart: st[lo] }).cx;
  }

  // ---- marks follow edits (E1) ---------------------------------------------------------------------------
  function countNl(s) { var c = 0; for (var i = s.indexOf('\n'); i >= 0; i = s.indexOf('\n', i + 1)) c++; return c; }
  function lineIdx(starts, off) {
    var lo = 0, hi = starts.length - 1;
    while (lo < hi) { var m = (lo + hi + 1) >> 1; if (starts[m] <= off) lo = m; else hi = m - 1; }
    return lo;
  }
  // marks: objects with a `line` (1-based; pass base 0 for 0-based). edit: { at, del, ins } (EP.History.diff shape),
  // oldLineStarts: the line starts of the text BEFORE the edit. Marks on the first edited line stay; marks on
  // lines that the edit removed are dropped; marks below move by the change in line count. Returns a new array.
  function shiftMarks(marks, edit, oldLineStarts, base) {
    base = base === undefined ? 1 : base;
    var first = lineIdx(oldLineStarts, edit.at);
    var endOff = edit.at + edit.del.length;
    var last = lineIdx(oldLineStarts, endOff);
    // Whole-line edits (rule recorded for ED): an edit that starts at column 0, whose deleted text is empty or
    // ends with a newline at column 0 of the next line, and whose inserted text is empty or ends with a newline,
    // works on whole lines: lines first..first+R-1 are replaced by A new lines, marks inside keep their position
    // while it exists and are dropped otherwise, every mark below moves by A-R, and the line after stays intact.
    var nlDel = edit.del.length > 0 && edit.del.charAt(edit.del.length - 1) === '\n' && endOff === oldLineStarts[last];
    var nlIns = edit.ins.length > 0 && edit.ins.charAt(edit.ins.length - 1) === '\n';
    if (edit.at === oldLineStarts[first] && (edit.del === '' || nlDel) && (edit.ins === '' || nlIns) && (edit.del !== '' || edit.ins !== '')) {
      var R = edit.del === '' ? 0 : last - first, A = edit.ins === '' ? 0 : countNl(edit.ins), outW = [];
      for (var j = 0; j < marks.length; j++) {
        var mw = marks[j], lw = mw.line - base;
        if (lw < first) { outW.push(mw); continue; }
        if (lw < first + R) { if (lw - first < A) outW.push(mw); continue; }
        if (A === R) { outW.push(mw); continue; }
        var cw = {}; for (var kw in mw) cw[kw] = mw[kw];
        cw.line = mw.line + A - R;
        outW.push(cw);
      }
      return outW;
    }
    var newCount = countNl(edit.ins) + 1;
    var delta = countNl(edit.ins) - countNl(edit.del);
    var out = [];
    for (var i = 0; i < marks.length; i++) {
      var m = marks[i], li = m.line - base;
      if (li <= first) { out.push(m); continue; }
      if (li <= last) {
        if (li - first >= newCount) continue;     // inside a deleted range
        out.push(m); continue;
      }
      if (delta === 0) { out.push(m); continue; }
      var c = {}; for (var key in m) c[key] = m[key];
      c.line = m.line + delta;
      out.push(c);
    }
    return out;
  }

  // The text with every comment and every string blanked (the same length, line ends kept), so that a word in a comment or in a text is not taken for code.
  function mask(src) {
    var out = [], i = 0, n = src.length, plain = 0, j, c;
    function blank(to) { out.push(src.slice(plain, i), src.slice(i, to).replace(/[^\n]/g, ' ')); i = plain = to; }
    while (i < n) {
      c = src.charCodeAt(i);
      if (c === 47 && src.charCodeAt(i + 1) === 47) { j = src.indexOf('\n', i); blank(j < 0 ? n : j); }
      else if (c === 47 && src.charCodeAt(i + 1) === 42) { j = src.indexOf('*/', i + 2); blank(j < 0 ? n : j + 2); }
      else if (c === 34) {
        if (src.substr(i, 3) === '"""') { j = src.indexOf('"""', i + 3); blank(j < 0 ? n : j + 3); }
        else {
          var raw = i > 0 && src[i - 1] === 'r' && !(i > 1 && /[A-Za-z0-9_]/.test(src[i - 2]));
          for (j = i + 1; j < n && src[j] !== '"' && src[j] !== '\n'; j++) if (src[j] === '\\' && !raw) j++;
          blank(Math.min(n, j + 1));
        }
      }
      else if (c === 39 && (src[i + 2] === "'" || (src[i + 1] === '\\' && src[i + 3] === "'"))) blank(i + (src[i + 2] === "'" ? 3 : 4));   // a character: '"' is no string
      else i++;
    }
    out.push(src.slice(plain));
    return out.join('');
  }

  // The names a cart gives its own colours in palette text ("34503a:MOSS ..."): { hex -> NAME } from every `[#]RRGGBB[*n]:NAME` token in
  // the cart's text (the first name wins). The editors label a swatch with it while the cart shows colours of its own.
  // { NAME -> slot } from the cart's palette text: the first palette( call whose literal is exactly 16 `RRGGBB[*n][:NAME]` tokens gives the slots in order.
  // A slot with no name has none; the first slot of a name wins. A call inside a comment or a text is no palette, as in the Palette panel.
  function isCode(s, at) {
    var head = s.slice(0, at);
    if (head.indexOf('/*') < 0 && head.lastIndexOf('//') <= head.lastIndexOf('\n') && head.indexOf('"') < 0) return true;      // the usual case, without a second look
    return mask(s.slice(0, at + 1)).charCodeAt(at) === 112;
  }
  function paletteSlots(src) {
    var s = String(src || ''), out = {}, rc = /(?:^|[^A-Za-z0-9_])palette\s*\(\s*r?("""|")/g, m;
    while ((m = rc.exec(s))) {
      var open = m.index + m[0].length, close = s.indexOf(m[1], open);
      if (close < 0) continue;
      var toks = s.slice(open, close).split(/\s+/).filter(function (x) { return x; }), ok = toks.length === 16, i;
      for (i = 0; ok && i < 16; i++) ok = /^#?[0-9a-fA-F]{6}(\*[0-6])?(:[A-Z][A-Z0-9_]{0,9})?$/.test(toks[i]);
      if (!ok || !isCode(s, rc.lastIndex - m[0].length + m[0].indexOf('palette'))) continue;      // (the whole text is looked through only for a real match)
      for (i = 0; i < 16; i++) {
        var nm = /:([A-Z][A-Z0-9_]{0,9})$/.exec(toks[i]);
        if (nm && !Object.prototype.hasOwnProperty.call(out, nm[1])) out[nm[1]] = i;
      }
      return out;
    }
    return out;
  }
  // The names the lexer draws in their colours (null for none). Returns true when the map changed: every cached line is then stale (Highlighter.invalidate).
  var PSLOT = null, PKEY = '';
  function setPaletteSlots(map) {
    var key = '', k, any = false;
    if (map) for (k in map) if (Object.prototype.hasOwnProperty.call(map, k)) { key += k + '=' + map[k] + ';'; any = true; }
    if (key === PKEY) return false;
    PKEY = key; PSLOT = any ? map : null;
    return true;
  }
  // every cached line is stale: update() will lex them all again and report the whole range as replaced (the view patches by it)
  Highlighter.prototype.invalidate = function () {
    this.lines = this.lines.map(function () { return null; }); this._starts = null;
  };

  function paletteNames(src) {
    var out = {}, re = /(?:^|[\s"'`])#?([0-9a-fA-F]{6})(?:\*[0-6])?:([A-Za-z0-9_]{1,12})(?![A-Za-z0-9_])/g, m;
    while ((m = re.exec(String(src || '')))) { var k = m[1].toLowerCase(); if (!(k in out)) out[k] = m[2].toUpperCase(); }
    return out;
  }

  EP.Lex = {
    paletteNames: paletteNames, paletteSlots: paletteSlots, mask: mask, setPaletteSlots: setPaletteSlots, lexLine: lexLine, lexBlock: lexBlock, tokens: tokens, Highlighter: Highlighter, ctxAt: ctxAt, esc: esc,
    shiftMarks: shiftMarks, CLASSES: CLASSES, isSpriteBody: isSpriteBody,
    KEYWORDS: Array.from(KW), DECLS: Array.from(DECL), TYPES: Array.from(TYPES), NATIVE_NAMES: Array.from(NATIVES), LIST_NAMES: Array.from(LISTW), SHADER_NAMES: Array.from(SHADERW)
  };
})();
