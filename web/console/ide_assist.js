/* EP.Assist: the pure engines behind suggestions (F4), signature help and hover cards (F3), and snippets
 * (spec 2.13.2, 4.E.6). Pure: nothing here touches the DOM; the UI part registered at the bottom is filled in
 * by the page step that builds the popup, the card and the phone strip. Every string produced here is plain text
 * for textContent. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});

  var KIND_BONUS = { local: 40, member: 35, cart: 30, native: 25, snippet: 20, keyword: 10 };
  // keywords offered in function bodies / at top level (yield and the other unavailable ones are left out)
  var STMT_KW = 'if else while for switch case default break continue return let mut const defer as true false'.split(' ');
  var TOP_KW = 'fn struct enum global const namespace'.split(' ');
  var TYPE_NAMES = 'bool string i8 i16 i32 i64 u8 u16 u32 u64 f32 f64 void'.split(' ');
  var ANN_NAMES = ['@entry', '@on_tick', '@on_reload'];
  var MAX_ITEMS = 50;

  // ---- scoring (shared with the go-to picker) ---------------------------------------------------------------
  function isBoundary(label, j) {
    if (j === 0) return true;
    var p = label.charAt(j - 1), c = label.charAt(j);
    return p === '_' || (p >= 'a' && p <= 'z' && c >= 'A' && c <= 'Z') || p === ':' || p === '@' || p === ' ';
  }
  // score(query, label) -> { score, match: [indices] } | null.  exact-case prefix 300, case-insensitive prefix 200,
  // subsequence at word or '_' boundaries 100, plain subsequence 50.
  function score(query, label) {
    var q = String(query), n = q.length;
    if (!n) return { score: 0, match: [] };
    var m = [], i;
    if (label.length < n) return null;
    if (label.slice(0, n) === q) { for (i = 0; i < n; i++) m.push(i); return { score: 300, match: m }; }
    var ql = q.toLowerCase(), ll = label.toLowerCase();
    if (ll.slice(0, n) === ql) { for (i = 0; i < n; i++) m.push(i); return { score: 200, match: m }; }
    var pos = 0, ok = true;
    m = [];
    for (i = 0; i < n && ok; i++) {
      var f = -1;
      for (var j = pos; j < ll.length; j++) if (ll.charAt(j) === ql.charAt(i) && isBoundary(label, j)) { f = j; break; }
      if (f < 0) ok = false; else { m.push(f); pos = f + 1; }
    }
    if (ok) return { score: 100, match: m };
    pos = 0; m = [];
    for (i = 0; i < n; i++) {
      var g = ll.indexOf(ql.charAt(i), pos);
      if (g < 0) return null;
      m.push(g); pos = g + 1;
    }
    return { score: 50, match: m };
  }

  // ---- text helpers ---------------------------------------------------------------------------------------
  function isIdCh(c) { return (c >= 48 && c <= 57) || (c >= 65 && c <= 90) || (c >= 97 && c <= 122) || c === 95; }
  function prefixStart(text, off) {
    var s = off;
    while (s > 0 && isIdCh(text.charCodeAt(s - 1))) s--;
    return s;
  }
  // the previous significant thing before pos: { w } (a word), { p } (punctuation text: '->' ':' '::' '(' ...) or { start: true }
  function prevTok(text, pos) {
    var i = pos, lim = Math.max(0, pos - 400);
    while (i > lim && /\s/.test(text.charAt(i - 1))) i--;
    if (i <= lim) return { start: true, end: i };
    var c = text.charAt(i - 1);
    if (isIdCh(text.charCodeAt(i - 1))) {
      var e = i;
      while (i > lim && isIdCh(text.charCodeAt(i - 1))) i--;
      return { w: text.slice(i, e), s: i, end: e };
    }
    if (c === '>' && text.charAt(i - 2) === '-') return { p: '->', s: i - 2, end: i };
    if (c === ':' && text.charAt(i - 2) === ':') return { p: '::', s: i - 2, end: i };
    return { p: c, s: i - 1, end: i };
  }

  var natCache = null, natFor = null;
  function nativeRows() {
    var E = EP.Editor || {};
    if (natCache && natFor === E.NATIVES) return natCache;
    var out = [];
    [['NATIVES', E.NATIVES], ['MATH', E.MATH], ['SHADER', E.SHADER_FNS]].forEach(function (g) {
      (g[1] || []).forEach(function (r) { out.push({ name: r[0], sig: r[1], desc: r[2], group: g[0] }); });
    });
    natCache = out; natFor = E.NATIVES;
    return out;
  }

  // The help row of a word of the console. Ten names (sin, sqrt, abs, ...) have two: one for ordinary code and one for a shader; the function around
  // the caret decides which. Without a place (off undefined) ordinary code is meant. null: no such word.
  function inShader(idx, off) {
    var f = idx && off !== undefined ? inBody(idx, ['fn'], off) : null;
    return !!f && (f.anns || []).some(function (a) { return /^@shader\b/.test(a); });
  }
  var FOR_TICK = { shade: 1, fill: 1 };      // the two words of the shader list that stand in ordinary code
  function rowFor(idx, name, off) {
    var rows = nativeRows(), plain = null, shader = null;
    for (var i = 0; i < rows.length; i++) if (rows[i].name === name) { if (rows[i].group === 'SHADER') shader = shader || rows[i]; else plain = plain || rows[i]; }
    return inShader(idx, off) ? shader || plain : plain || shader;
  }

  // ---- signatures -------------------------------------------------------------------------------------------
  // 'rect(x: i64, y: i64) -> i64' -> { label, params: [{ name, type, def, start, end }], ret }
  var sigMemo = Object.create(null), sigMemoN = 0;      // signatures repeat on every caret move inside a call; results are read-only
  function parseSig(sig) {
    var hit = sigMemo[sig];
    if (hit) return hit;
    if (++sigMemoN > 2000) { sigMemo = Object.create(null); sigMemoN = 1; }
    return (sigMemo[sig] = parseSigRaw(sig));
  }
  function parseSigRaw(sig) {
    var op = sig.indexOf('(');
    if (op < 0) return { label: sig, params: [], ret: '' };
    var d = 0, cl = -1, i;
    for (i = op; i < sig.length; i++) {
      var ch = sig.charAt(i);
      if (ch === '(' || ch === '[') d++;
      else if (ch === ')' || ch === ']') { d--; if (d === 0) { cl = i; break; } }
    }
    if (cl < 0) return { label: sig, params: [], ret: '' };
    var params = [], segStart = op + 1;
    d = 0;
    for (i = op + 1; i <= cl; i++) {
      var c = sig.charAt(i);
      if (c === '(' || c === '[') d++;
      else if (c === ')' && i < cl) d--;
      else if (c === ']') d--;
      if ((c === ',' && d === 0) || i === cl) {
        var raw = sig.slice(segStart, i), lead = raw.length - raw.replace(/^\s+/, '').length, txt = raw.trim();
        if (txt) {
          var m = /^([A-Za-z_][A-Za-z0-9_]*)\s*(?::\s*([^=]+?))?\s*(?:=\s*(.+))?$/.exec(txt);
          params.push({ name: m ? m[1] : txt, type: m && m[2] ? m[2].trim() : '', def: m && m[3] ? m[3].trim() : '',
            start: segStart + lead, end: segStart + lead + txt.length });
        }
        segStart = i + 1;
      }
    }
    var rm = /->\s*(.+)$/.exec(sig.slice(cl + 1));
    return { label: sig, params: params, ret: rm ? rm[1].trim() : '' };
  }

  // the doc line of a symbol; one defined in another file of the cart says which
  function docOf(idx, s) {
    var d = s.doc || '';
    return idx && idx.path && s.path && s.path !== idx.path ? 'in ' + s.path + (d ? ': ' + d : '') : d;
  }

  function lookupCallee(idx, name, off) {
    var own = idx && idx.byName.get(name), r = rowFor(idx, name, off);
    if (r && !(r.group === 'SHADER' && own && own.kind === 'fn')) return { kind: 'native', name: name, sig: r.sig, doc: r.desc, group: r.group };   // a shader word of the console gives way to a function of the cart's own
    var s = idx && idx.byName.get(name);
    if (s && s.kind === 'fn') return { kind: 'fn', name: s.name, sig: s.sig.replace(/^fn /, ''), doc: docOf(idx, s), sym: s };
    return null;
  }

  function numberAt(text, off) {      // the integer literal touching off, or null
    var s = off, e = off;
    while (s > 0 && /[0-9]/.test(text.charAt(s - 1))) s--;
    while (e < text.length && /[0-9]/.test(text.charAt(e))) e++;
    if (s === e || (s > 0 && /[A-Za-z_]/.test(text.charAt(s - 1)))) return null;
    return parseInt(text.slice(s, e), 10);
  }

  // signatureAt({ hl, text, off, idx }) -> { name, kind, label, params, active, doc, chip, ret } | null
  //   active: index of the current parameter (+1 for method sugar on cart functions), -1 when there are none;
  //   chip: for parameters named c or to, the number under the caret (a palette index) or null
  function signatureAt(ctx) {
    var call = EP.Sym.callAt(ctx.hl, ctx.text, ctx.off);
    if (!call) return null;
    var ce = lookupCallee(ctx.idx, call.name, ctx.off);
    if (!ce) return null;
    var ps = parseSig(ce.sig), active = call.arg;
    if (call.dot && ce.kind === 'fn') active += 1;
    if (!ps.params.length) active = -1;
    else if (active >= ps.params.length) active = ps.params.length - 1;
    var chip = null;
    if (active >= 0 && (ps.params[active].name === 'c' || ps.params[active].name === 'to')) {
      var v = numberAt(ctx.text, ctx.off);
      if (v !== null && v >= 0 && v <= 15) chip = v;
    }
    return { name: ce.name, kind: ce.kind, label: ps.label, params: ps.params, active: active, doc: ce.doc || '', chip: chip,
      ret: ps.ret, open: call.open };
  }

  // ---- hover / info card ------------------------------------------------------------------------------------
  // infoAt({ text, off, idx, hl }) -> { name, kind, title, doc, lines: [] } | null. Nothing in comments or strings.
  function infoAt(ctx) {
    var text = ctx.text, off = ctx.off, idx = ctx.idx;
    if (ctx.hl && EP.Lex.ctxAt(ctx.hl, text, off) !== 'code') return null;
    var wd = EP.Sym.wordAt(text, off);
    if (!wd) return null;
    var w = wd.w, before = text.slice(Math.max(0, wd.s - 2), wd.s), i, lines = [];
    function cardFor(s) {
      var r = { name: s.name, kind: s.kind, title: s.sig, doc: docOf(idx, s), lines: [] };
      if (s.kind === 'global' || s.kind === 'const') {
        r.title = s.kind + ' ' + s.name + (s.type ? ': ' + s.type : '') + (s.value ? ' = ' + (s.value.length > 60 ? s.value.slice(0, 57) + '...' : s.value) : '');
      } else if (s.kind === 'struct') {
        r.title = 'struct ' + s.name;
        s.members.slice(0, 16).forEach(function (m) { r.lines.push(m.name + ': ' + m.type); });
        if (s.members.length > 16) r.lines.push('... ' + (s.members.length - 16) + ' more');
      } else if (s.kind === 'enum') {
        r.title = 'enum ' + s.name + (s.under ? ': ' + s.under : '');
        s.members.slice(0, 16).forEach(function (m) { r.lines.push(m.name + (m.value === null ? '' : ' = ' + m.value)); });
        if (s.members.length > 16) r.lines.push('... ' + (s.members.length - 16) + ' more');
      }
      return r;
    }
    if (before === '::') {
      var qe = EP.Sym.wordAt(text, wd.s - 3), en = qe && idx.byName.get(qe.w);
      if (en && en.kind === 'enum') {
        for (i = 0; i < en.members.length; i++) {
          if (en.members[i].name === w) return { name: w, kind: 'member', title: en.name + '::' + w + (en.members[i].value === null ? '' : ' = ' + en.members[i].value), doc: '', lines: [] };
        }
      }
      var nf = qe && idx.byName.get(qe.w + '::' + w);
      return nf ? cardFor(nf) : null;
    }
    if (text.charAt(wd.s - 1) === '.') {
      var rx = EP.Sym.recvExpr(text, wd.s - 1), ty = EP.Sym.typeOf(idx, text, off, rx), st = idx.byName.get(EP.Sym.baseType(ty));
      if (st && st.kind === 'struct' && !/\[/.test(ty)) {
        for (i = 0; i < st.members.length; i++) {
          if (st.members[i].name === w) return { name: w, kind: 'field', title: st.name + '.' + w + ': ' + st.members[i].type, doc: '', lines: [] };
        }
      }
      var mf = idx.byName.get(w);
      if (mf && mf.kind === 'fn') return cardFor(mf);
      return null;
    }
    var loc = EP.Sym.findLocal(EP.Sym.locals(idx, text, off), w);
    if (loc) return { name: w, kind: loc.kind, title: (loc.kind === 'param' ? 'param ' : 'let ') + w + (loc.type ? ': ' + loc.type : ''), doc: '', lines: lines };
    var s = idx.byName.get(w);
    if (!s) {
      var r = rowFor(idx, w, off);
      if (r && r.group === 'SHADER' && !FOR_TICK[w] && !inShader(idx, off)) lines.push('only in a function marked @shader, and in what it calls');
      return r ? { name: w, kind: 'native', title: r.sig, doc: r.desc, lines: lines } : null;
    }
    return cardFor(s);
  }

  // ---- snippets (every expanded form compiles on the console; see ide_logic_test) -----------------------------
  // scope: 'top' (outside function bodies), 'stmt' (at a statement start inside a function body)
  var SNIPPETS = [
    { name: 'cart', scope: 'top', desc: 'the frame of a game',
      body: '@entry\nfn boot() -> i64 {\n    return 1;\n}\n\n@on_reload\nfn reloaded() {\n}\n\n@on_tick\nfn tick() {\n    cls(${1:1});\n    $0\n}\n' },
    { name: 'fn', scope: 'top', desc: 'a function', body: 'fn ${1:name}(${2}) {\n    $0\n}\n' },
    { name: 'struct', scope: 'top', desc: 'a struct', body: 'struct ${1:Name} { ${2:x}: ${3:i64}; }\n$0' },
    { name: 'enum', scope: 'top', desc: 'an enum', body: 'enum ${1:Name} { ${2:A}, ${3:B} }\n$0' },
    { name: 'enumval', scope: 'top', desc: 'numbered constants (the games use these as enums)',
      body: 'const ${1:M_A}: i64 = ${2:0};\nconst ${3:M_B}: i64 = ${4:1};\n$0' },
    { name: 'global', scope: 'top', desc: 'a global variable (kept across hot swaps)', body: 'global ${1:name}: ${2:i64} = ${3:0};\n$0' },
    { name: 'const', scope: 'top', desc: 'a constant', body: 'const ${1:NAME}: ${2:i64} = ${3:0};\n$0' },
    { name: 'for', scope: 'stmt', desc: 'counted loop', body: 'for (let mut i: i64 = 0; i < ${1:8}; i += 1) {\n    $0\n}' },
    { name: 'if', scope: 'stmt', desc: 'if', body: 'if (${1:true}) {\n    $0\n}' },
    { name: 'ife', scope: 'stmt', desc: 'if / else', body: 'if (${1:true}) {\n    $0\n} else {\n}' },
    { name: 'while', scope: 'stmt', desc: 'while (false until you fill it in)', body: 'while (${1:false}) {\n    $0\n}' },
    { name: 'switch', scope: 'stmt', desc: 'switch', body: 'switch (${1:0}) {\n    case ${2:0}:\n        $0\n        break;\n    default:\n        break;\n}' },
    { name: 'btnp', scope: 'stmt', desc: 'when a button was just pressed', body: 'if (btnp(${1:4})) {\n    $0\n}' },
    { name: 'sfx', scope: 'stmt', desc: 'a sound effect', body: 'voice(${1:0}, ${2:8});\nbeep(${3:440}, ${4:80});\n$0' },
    { name: 'hiscore', scope: 'stmt', desc: 'read a saved number',
      body: '// load(slot) and save(slot, v): LAST EMBER keeps its best score in slot 0;\n// HOMEFIRE keeps its save header in slot 0 and leaves 48..56 free (57..62 hold its scoreboard tag).\nlet hi: i64 = load(${1:0});\n$0' },
    { name: 'center', scope: 'stmt', desc: 'centred text', body: 'let msg: u8[] = "${1:HELLO}";\ncursor((160 - textw(msg)) / 2, ${2:60});\ntext(msg);\n$0' },
    { name: 'blink', scope: 'stmt', desc: 'something that blinks', body: 'if ((frame() / ${1:30}) % 2 == 0) {\n    $0\n}' },
    { name: 'sprite', scope: 'stmt', desc: 'define a sprite from hex art',
      body: 'sprite(r"""\n    ..dd..\n    .dccd.\n    dceecd\n    dceecd\n    .dccd.\n    ..dd..\n""", ${1:0});\n$0' },
    { name: 'cartmeta', scope: 'top', desc: 'Cart Market @cart.* header comments',
      body: '// @cart.title: ${1:My Cart}\n// @cart.author: ${2:Author}\n// @cart.tag: ${3:ARCADE}\n// @cart.version: ${4:1.0.0}\n// @cart.version_code: ${5:10000}\n// @cart.shell: ${6:pocket}\n$0' },
    { name: 'scoreboard', scope: 'stmt', desc: 'draw top global leaderboard scores (lb_*)',
      body: 'if (lb_available() != 0 && lb_status() == 2) {\n    for (let mut i: i64 = 0; i < lb_count() && i < ${1:5}; i += 1) {\n        let y: i64 = ${2:24} + i * 10;\n        color(12); cursor(12, y); num(lb_rank(i));\n        color(14); lb_draw_name(i, 28, y);\n        color(13); cursor(84, y); num(lb_score(i));\n    }\n}\n$0' }
  ];

  // expand(snippet | bodyString, indent) -> { text, stops: [{ n, start, end }] } in tab order (1, 2, ... then 0).
  // Every newline in the body is followed by `indent`. `${n:default}`, `${n}` and `$n` are stops; `$0` is the final
  // caret (added at the end when the body has none). Repeated numbers are separate stops (no mirroring).
  function expand(snippet, indent) {
    var body = typeof snippet === 'string' ? snippet : snippet.body;
    indent = indent || '';
    var out = '', stops = [], i = 0, n = body.length;
    while (i < n) {
      var c = body.charAt(i);
      if (c === '\n') { out += '\n' + indent; i++; continue; }
      if (c === '$') {
        var m = /^\$\{(\d+)(?::([^}]*))?\}/.exec(body.slice(i, i + 80)) || /^\$(\d+)/.exec(body.slice(i, i + 8));
        if (m) {
          var def = m[2] || '';
          stops.push({ n: Number(m[1]), start: out.length, end: out.length + def.length });
          out += def; i += m[0].length; continue;
        }
      }
      out += c; i++;
    }
    var hasZero = stops.some(function (s) { return s.n === 0; });
    if (!hasZero) stops.push({ n: 0, start: out.length, end: out.length });
    var order = stops.map(function (s, k) { return { s: s, k: k }; });
    order.sort(function (a, b) { var an = a.s.n === 0 ? 1e9 : a.s.n, bn = b.s.n === 0 ? 1e9 : b.s.n; return an - bn || a.k - b.k; });
    return { text: out, stops: order.map(function (o) { return o.s; }) };
  }

  // ---- completion -------------------------------------------------------------------------------------------
  function structFor(idx, ty) {
    if (!ty || /\[/.test(ty)) return null;
    var s = idx.byName.get(EP.Sym.baseType(ty));
    return s && s.kind === 'struct' ? s : null;
  }

  // Is the ':' at colonPos a declaration colon (let x: , param x: , global x: , struct member x: )?
  function declColon(idx, text, colonPos) {
    var k = colonPos;
    while (k > 0 && /\s/.test(text.charAt(k - 1))) k--;
    var e = k;
    while (k > 0 && isIdCh(text.charCodeAt(k - 1))) k--;
    if (k === e) return false;
    var pt = prevTok(text, k);
    if (pt.w === 'let' || pt.w === 'mut' || pt.w === 'global' || pt.w === 'const') return true;
    if (pt.p === '(' || pt.p === ',') {
      for (var i = 0; i < idx.syms.length; i++) {
        var s = idx.syms[i];
        if (s.kind === 'fn' && colonPos > s.off && colonPos < (s.body[0] < 0 ? s.off + 400 : s.body[0])) return true;
      }
    }
    if (pt.p === '{' || pt.p === ';' || pt.p === ',') {
      for (var j = 0; j < idx.syms.length; j++) {
        var t = idx.syms[j];
        if (t.kind === 'struct' && colonPos > t.body[0] && colonPos < t.body[1]) return true;
      }
    }
    return false;
  }

  function inBody(idx, kinds, off) {
    for (var i = 0; i < idx.syms.length; i++) {
      var s = idx.syms[i];
      if (kinds.indexOf(s.kind) >= 0 && s.body && s.body[0] >= 0 && off > s.body[0] && off <= s.body[1]) return s;
    }
    return null;
  }

  // complete(ctx) -> items (an array; items.from is the offset where the typed prefix starts, items.prefix the prefix)
  //   ctx = { text, off, hl, idx, explicit, recent }   recent: { label: true } (accepted this session)
  //   item = { label, letter, cat, detail, doc, insert, caret, score, match, snippet? }
  function complete(ctx) {
    var text = ctx.text, off = ctx.off, idx = ctx.idx, items = [];
    function IX() { if (!idx && ctx.getIdx) idx = ctx.getIdx(); return idx; }     // the index is built only once a popup can open (2.14)
    items.from = off; items.prefix = '';
    if (ctx.hl && EP.Lex.ctxAt(ctx.hl, text, off) !== 'code') return items;
    var ps = prefixStart(text, off);
    if (ps < off && /[0-9]/.test(text.charAt(ps))) return items;                 // after digits (a number literal)
    var mode = 'normal', from = ps, pt = prevTok(text, ps), dotOff = -1;
    if (text.charAt(ps - 1) === '@') { mode = 'ann'; from = ps - 1; }
    else if (text.charAt(ps - 1) === '.') { mode = 'member'; dotOff = ps - 1; if (/[0-9]/.test(text.charAt(ps - 2))) return items; }
    else if (text.charAt(ps - 1) === ':' && text.charAt(ps - 2) === ':') mode = 'enum';
    else {
      if (pt.w === 'let' || pt.w === 'fn' || pt.w === 'struct' || pt.w === 'enum' || pt.w === 'global' || pt.w === 'const' ||
          pt.w === 'namespace' || (pt.w === 'mut' && prevTok(text, pt.s).w === 'let')) return items;      // name positions
      if (pt.p === '->' || pt.w === 'as') mode = 'type';
      else if (pt.p === ':' && (ctx.explicit || off - ps >= 2) && declColon(IX(), text, pt.s)) mode = 'type';
    }
    var prefix = text.slice(from, off), qtext = text.slice(ps, off);
    items.from = from; items.prefix = prefix;
    var minLen = (mode === 'member' || mode === 'enum' || mode === 'ann') ? 1 : 2;
    if (!ctx.explicit && qtext.length < minLen) return items;
    var recent = ctx.recent || {};
    var nextCh = text.charAt(off);
    var seen = Object.create(null);

    function add(label, letter, cat, detail, doc, extra) {
      var key = cat + ':' + label;
      if (seen[key]) return;
      var q = mode === 'ann' ? prefix : qtext, sc = score(q, label);
      if (!sc) return;
      seen[key] = true;
      var it = { label: label, letter: letter, cat: cat, detail: detail || '', doc: doc || '', insert: label, caret: label.length,
        score: sc.score + (KIND_BONUS[cat === 'member' ? 'member' : cat === 'local' ? 'local' : cat] || 0) + (recent[label] ? 15 : 0) - label.length / 100,
        match: sc.match };
      if (extra) for (var k in extra) it[k] = extra[k];
      if (it.fn) {
        var hasParen = nextCh === '(';
        if (!hasParen) { it.insert = label + '()'; it.caret = it.params > 0 ? label.length + 1 : label.length + 2; }
      }
      items.push(it);
    }
    function addNatives() {
      var shaderCart = text.indexOf('@shader') >= 0;      // the shader words exist in a cart that has a shader
      nativeRows().forEach(function (r) {
        if (r.group === 'SHADER' && (!shaderCart || (IX().byName.get(r.name) && IX().byName.get(r.name).kind === 'fn'))) return;
        var ps2 = parseSig(r.sig);
        add(r.name, 'n', 'native', r.sig, r.desc, { fn: true, params: ps2.params.length });
      });
    }
    function addSyms(kinds) {
      IX().all.forEach(function (s) {
        if (kinds.indexOf(s.kind) < 0) return;
        var letter = s.kind === 'fn' ? 'f' : s.kind === 'global' ? 'g' : s.kind === 'const' ? 'c' : s.kind === 'struct' ? 's' : 'e';
        add(s.name, letter, 'cart', s.sig, docOf(IX(), s), s.kind === 'fn' ? { fn: true, params: s.params.length } : null);
      });
    }

    var fnSym = inBody(IX(), ['fn'], off);
    var aggSym = inBody(IX(), ['struct', 'enum'], off);
    if (aggSym && mode === 'normal') return items;

    if (mode === 'ann') {
      ANN_NAMES.forEach(function (a) { add(a, 'k', 'keyword', 'annotation', ''); });
    } else if (mode === 'type') {
      TYPE_NAMES.forEach(function (t) { add(t, 'k', 'keyword', 'type', ''); });
      addSyms(['struct', 'enum']);
    } else if (mode === 'enum') {
      var qe = EP.Sym.wordAt(text, ps - 3), en = qe && IX().byName.get(qe.w);
      if (en && en.kind === 'enum') {
        en.members.forEach(function (m) { add(m.name, 'e', 'member', en.name + (m.value === null ? '' : ' = ' + m.value), ''); });
      }
    } else if (mode === 'member') {
      var rx = EP.Sym.recvExpr(text, dotOff), ty = EP.Sym.typeOf(IX(), text, off, rx), st = structFor(IX(), ty);
      if (st) {
        st.members.forEach(function (m) { add(m.name, 'g', 'member', st.name + '.' + m.name + ': ' + m.type, ''); });
      } else if (!ty) {
        IX().all.forEach(function (s) {
          if (s.kind !== 'struct') return;
          s.members.forEach(function (m) { add(m.name, 'g', 'member', s.name + '.' + m.name + ': ' + m.type, '', { lowRank: true }); });
        });
        items.forEach(function (it) { if (it.lowRank) it.score -= 30; });
      }
      if (ty) {                    // method sugar: functions whose first parameter has the receiver's type
        IX().all.forEach(function (s) {
          if (s.kind === 'fn' && s.params.length && s.params[0].type === ty) add(s.name, 'f', 'member', s.sig, docOf(IX(), s), { fn: true, params: s.params.length - 1 });
        });
      }
    } else if (!fnSym) {            // top level
      TOP_KW.forEach(function (k) { add(k, 'k', 'keyword', '', ''); });
    } else {
      EP.Sym.locals(IX(), text, off).forEach(function (l) {
        add(l.name, 'g', 'local', (l.kind === 'param' ? 'param ' : 'let ') + l.name + (l.type ? ': ' + l.type : ''), '');
      });
      addSyms(['global', 'const', 'fn', 'struct', 'enum']);
      addNatives();
      STMT_KW.forEach(function (k) { add(k, 'k', 'keyword', '', ''); });
      TYPE_NAMES.forEach(function (t) { add(t, 'k', 'keyword', 'type', ''); });
    }
    if (mode === 'normal') {          // snippets
      // a statement (or declaration) starts after ; { } else, or when the prefix is the first thing on its line
      var lead = /^[ \t]*$/.test(text.slice(text.lastIndexOf('\n', ps - 1) + 1, ps));
      var atStart = lead || pt.start || pt.p === ';' || pt.p === '{' || pt.p === '}' || pt.w === 'else';
      var stmt = !!fnSym && atStart;
      var top = !fnSym && !aggSym && atStart;
      SNIPPETS.forEach(function (sn) {
        if ((sn.scope === 'stmt' && !stmt) || (sn.scope === 'top' && !top)) return;
        add(sn.name, '>', 'snippet', sn.desc, '', { snippet: sn });
      });
    }
    items.sort(function (a, b) { return b.score - a.score || (a.label < b.label ? -1 : a.label > b.label ? 1 : 0); });
    if (items.length > MAX_ITEMS) items.length = MAX_ITEMS;
    return items;
  }

  EP.Assist = {
    complete: complete, SNIPPETS: SNIPPETS, expand: expand, score: score, signatureAt: signatureAt, infoAt: infoAt,
    parseSig: parseSig, numberAt: numberAt, lookupCallee: lookupCallee, MAX_ITEMS: MAX_ITEMS
  };

  // ---- UI part: suggestions popup, signature and info cards, snippet mode, the phone strip (step EC) -----------------
  // Nothing below runs at load time: attach() is called from EP.IDE.attach with the editor's ext object.
  var STRIP_KEYS = ['{', '}', '(', ')', '[', ']', ';', '=', '"', 'Tab'];
  var NONID = /[^A-Za-z0-9_]/;

  function attachAssist(ext, opts) {
    var ta = ext.ta, view = ext.view, root = view.parentNode;
    function mq(q) { return !!(window.matchMedia && window.matchMedia(q).matches); }
    function coarse() { return mq('(pointer: coarse)'); }
    function fine() { return mq('(pointer: fine)'); }
    function mkEl(tag, cls, parent) { var e = document.createElement(tag); if (cls) e.className = cls; if (parent) parent.appendChild(e); return e; }
    function now() { return performance.now(); }
    function noFocus(el) {                 // taps on the popup, the card and the strip never take focus from the textarea
      el.addEventListener('pointerdown', function (ev) { ev.preventDefault(); });
      el.addEventListener('mousedown', function (ev) { ev.preventDefault(); });
    }

    // ---- DOM (built here, never at load) ----
    var listTop = 0;
    var pop = mkEl('div', 'ide-pop', view); pop.hidden = true;
    var list = mkEl('div', 'ide-pop-list', pop); list.id = 'ide-pop-list'; list.setAttribute('role', 'listbox'); list.setAttribute('aria-label', 'Suggestions');
    var detail = mkEl('div', 'ide-pop-detail', pop);
    var card = mkEl('div', 'ide-card', view); card.id = 'ide-card'; card.setAttribute('role', 'tooltip'); card.hidden = true;
    list.addEventListener('scroll', function () { listTop = list.scrollTop; });
    noFocus(pop); noFocus(card);
    var stripKey = '', stripBuilt = false, stripMoved = false, stripSelf = false, revealNext = false, strip = null, stripScroll = null, stripUndo = null, stripRedo = null;
    ta.setAttribute('aria-autocomplete', 'list'); ta.setAttribute('aria-expanded', 'false'); ta.setAttribute('aria-controls', 'ide-pop-list');

    // ---- the symbol index: keyed on ext.version, rebuilt lazily (4.E.6; the wave-0 cost advice) ----
    var ix = { idx: null, version: -1, key: -1, structural: true, drift: 0 }, ixWanted = false, ixTimer = 0, prewarmed = false;
    function rebuild(text) { ix.idx = EP.Sym.indexFor(text); ix.version = ext.version; ix.key = EP.Sym.cartKey(); ix.structural = false; ix.drift = 0; return ix.idx; }
    // allowStale: reuse the index of an older text while only identifier characters changed (at most 64 of them, and not
    // within that distance of a closing brace, where the stale body ranges would be off by the typed length)
    // allowStale === 'any' (signature help: only names and signatures are read) reuses whatever index exists; the idle rebuild catches up
    function getIndex(text, off, allowStale) {
      ixWanted = true;
      var sameCart = ix.key === EP.Sym.cartKey();
      if (ix.idx && ix.version === ext.version && sameCart) return ix.idx;
      if (ix.idx && allowStale === 'any') { kickIdle(); return ix.idx; }
      if (ix.idx && allowStale && sameCart && !ix.structural && ix.drift <= 64 && text.slice(off, off + ix.drift + 1).indexOf('}') < 0) return ix.idx;
      return rebuild(text);
    }
    function idleRebuild() {
      ixTimer = 0;
      if (ixWanted && (ix.version !== ext.version || ix.key !== EP.Sym.cartKey())) rebuild(ta.value);
    }
    function kickIdle() {
      if (!ixWanted) return;
      clearTimeout(ixTimer);
      ixTimer = setTimeout(function () { if (window.requestIdleCallback) window.requestIdleCallback(idleRebuild, { timeout: 1500 }); else idleRebuild(); }, 300);
    }
    if (window.requestIdleCallback) {      // after the first idle: run the scanner once so the first real call is not a cold-JIT call
      window.requestIdleCallback(function () { if (!prewarmed) { prewarmed = true; try { EP.Sym.prewarm(); } catch (e) { /* ignore */ } } }, { timeout: 4000 });
    }

    // ---- edit and caret bookkeeping ----
    var recent = Object.create(null), pending = null, lastAct = 0, composing = false;
    var lastSY = 0, lastSX = 0, sigArmed = false, curSig = null, cardMode = '', cardKey = '', infoCaret = -1, dismissFrom = -2, dismissText = '';
    var popup = null, snip = null, snipVersion = -1, hoverTimer = 0, hoverX = 0, hoverY = 0;
    ['keydown', 'beforeinput', 'pointerdown'].forEach(function (n) { ta.addEventListener(n, function () { lastAct = now(); }, true); });
    ta.addEventListener('compositionstart', function () { composing = true; });
    ta.addEventListener('compositionend', function () { composing = false; });

    // ---- the card (signature help and the info card; 4.E.6) ----
    function setDescribed(on) {
      var cur = (ta.getAttribute('aria-describedby') || '').split(/\s+/).filter(function (s) { return s && s !== 'ide-card'; });
      if (on) cur.push('ide-card');
      if (cur.length) ta.setAttribute('aria-describedby', cur.join(' ')); else ta.removeAttribute('aria-describedby');
    }
    function hideCard() {
      if (card.hidden) { cardMode = ''; return; }
      card.hidden = true; cardMode = ''; cardKey = ''; infoCaret = -1; placedKey = '';
      setDescribed(false);
      if (ext.cardShown) { ext.cardShown = false; ext.rebubble(); }
      refreshStrip();
    }
    // The card is placed from numbers only (no layout reads after its content changes: the geometry is read first). Above the
    // caret line it hangs from `bottom`, so its height is never needed; with less than CARD_ROOM above it goes below the line.
    var CARD_ROOM = 96, placedKey = '';
    function geom(off) { var r = ext.caretRect(off), M = ext.metrics(); return { r: r, vw: M.cw, vh: M.ch, vo: M.oh || M.ch }; }
    function placeCard(g) {
      var r = g.r;
      if (r.y >= CARD_ROOM) { card.style.top = ''; card.style.bottom = Math.round(g.vo - r.y + 4) + 'px'; }   // `bottom` is measured from the view's edge, which is below a classic horizontal scrollbar
      else { card.style.bottom = ''; card.style.top = Math.round(r.y + r.h + 2) + 'px'; }      // no room above: below the line
      var cw = Math.min(460, g.vw - 8);                          // the card's max-width (console.css); clamp by it, not by a guess
      card.style.left = Math.round(Math.max(4, Math.min(r.x, g.vw - cw - 4))) + 'px';
      // the error bubble only re-places when the card's placement or content changed (a caret frame inside the same call does not)
      var pk = cardMode + '|' + cardKey + '|' + card.style.top + '|' + card.style.bottom + '|' + card.style.left;
      if (pk !== placedKey) { placedKey = pk; ext.rebubble(); }
    }
    ext.cardRect = function () {                              // read on demand (only when an error bubble has to avoid the card)
      if (card.hidden) return null;
      return { y: card.offsetTop, h: card.offsetHeight };
    };
    function showCard(mode, key, build, anchor) {
      var g = geom(anchor);
      if (cardMode !== mode || cardKey !== key) {
        card.textContent = '';
        build(card);
        cardMode = mode; cardKey = key;
      }
      var was = !card.hidden;
      card.hidden = false;
      ext.cardShown = true;                      // before placeCard, which re-places the error bubble around the card
      placeCard(g);
      if (!was) setDescribed(true);
    }
    function buildSig(s) {
      return function (c) {
        var head = mkEl('div', 'ide-card-sig', c);
        mkEl('span', '', head).textContent = s.name + '(';
        s.params.forEach(function (p, i) {
          if (i) mkEl('span', '', head).textContent = ', ';
          var t = p.name + (p.type ? ': ' + p.type : '') + (p.def ? ' = ' + p.def : '');
          var e = mkEl(i === s.active ? 'b' : 'span', i === s.active ? 'ide-card-cur' : '', head); e.textContent = t;
        });
        mkEl('span', '', head).textContent = ')' + (s.ret ? ' -> ' + s.ret : '');
        if (s.chip !== null && s.chip !== undefined) { var ch = mkEl('span', 'ide-chip sw-' + (s.chip & 15), head); ch.textContent = String(s.chip); }
        if (s.doc) mkEl('div', 'ide-card-doc', c).textContent = s.doc;
      };
    }
    function buildInfo(inf) {
      return function (c) {
        mkEl('div', 'ide-card-sig', c).textContent = inf.title;
        if (inf.lines) inf.lines.forEach(function (l) { mkEl('div', 'ide-card-line', c).textContent = l; });
        if (inf.doc) mkEl('div', 'ide-card-doc', c).textContent = inf.doc;
      };
    }
    function sigNow(text, off) {
      var call = EP.Sym.callAt(ext.lex, text, off);
      if (!call) return null;                                      // not inside a call: no card, and never a reason to rebuild the index
      var s = EP.Assist.signatureAt({ hl: ext.lex, text: text, off: off, idx: getIndex(text, off, 'any') });
      // a callee declared a moment ago is missing from a stale index: rebuild once for this text (never again until the next edit);
      // not for a native or a name the stale index already knows (its card would be the same after a rebuild)
      if (!s && ix.idx && ix.version !== ext.version && !lookupCallee(ix.idx, call.name)) s = EP.Assist.signatureAt({ hl: ext.lex, text: text, off: off, idx: rebuild(text) });
      return s;
    }
    function updateSig(text, off) {
      if (cardMode === 'info' || cardMode === 'hover') return;
      if (!sigArmed) { curSig = null; if (cardMode === 'sig') hideCard(); return; }
      var s = sigNow(text, off);
      if (!s) { sigArmed = false; curSig = null; hideCard(); refreshStrip(); return; }
      curSig = s;
      if (coarse()) { if (cardMode) hideCard(); refreshStrip(); return; }                    // on phones the signature lives in the strip
      showCard('sig', s.name + '|' + s.active + '|' + s.chip + '|' + s.params.length, buildSig(s), off);
    }
    function showInfoAt(off, mode, caretOff) {
      var text = ta.value;
      ext.flush();
      var inf = EP.Assist.infoAt({ hl: ext.lex, text: text, off: off, idx: getIndex(text, off, false) });
      if (!inf) return false;
      var wd = EP.Sym.wordAt(text, off);
      showCard(mode, 'i|' + inf.name + '|' + inf.title, buildInfo(inf), wd ? wd.s : off);
      infoCaret = caretOff;
      return true;
    }

    // ---- the popup ----
    function sameItems(a, b) {
      if (a.length !== b.length) return false;
      for (var i = 0; i < a.length; i++) if (a[i].label !== b[i].label || a[i].cat !== b[i].cat) return false;
      return true;
    }
    function closePopup() {
      if (!popup) return;
      popup = null; pop.hidden = true; list.textContent = ''; listTop = 0;
      ta.setAttribute('aria-expanded', 'false'); ta.removeAttribute('aria-activedescendant');
      refreshStrip();
    }
    function addLabel(el, label, match) {
      var m = Object.create(null), i, run = '', bold = false;
      for (i = 0; i < match.length; i++) m[match[i]] = 1;
      function flush() { if (!run) return; var s = mkEl(bold ? 'b' : 'span', '', el); s.textContent = run; run = ''; }
      for (i = 0; i < label.length; i++) {
        var b = !!m[i];
        if (b !== bold) { flush(); bold = b; }
        run += label.charAt(i);
      }
      flush();
    }
    function renderPopup() {
      list.textContent = ''; listTop = 0;
      popup.items.forEach(function (it, i) {
        var row = mkEl('div', 'ide-opt', list); row.id = 'ide-opt-' + i; row.setAttribute('role', 'option'); row.setAttribute('aria-selected', 'false');
        mkEl('span', 'ide-opt-k', row).textContent = it.letter;
        addLabel(mkEl('span', 'ide-opt-l', row), it.label, it.match || []);
        mkEl('span', 'ide-opt-d', row).textContent = it.detail;
        row.addEventListener('click', function () { accept(it); });
        row.addEventListener('pointermove', function () { if (popup && popup.sel !== i && coarse() === false) { selectRow(i, false); popup.moved = true; } });
      });
    }
    function selectRow(i, scroll) {
      var n = popup.items.length;
      i = Math.max(0, Math.min(n - 1, i));
      var prev = list.children[popup.sel], cur = list.children[i];
      if (prev) { prev.setAttribute('aria-selected', 'false'); prev.classList.remove('sel'); }
      popup.sel = i;
      if (cur) {
        cur.setAttribute('aria-selected', 'true'); cur.classList.add('sel');
        ta.setAttribute('aria-activedescendant', cur.id);
        if (scroll) {
          var top = i * 22, vis = Math.min(8, n) * 22;               // fixed row height and a tracked scroll position: no layout read
          if (top < listTop) list.scrollTop = listTop = top;
          else if (top + 22 > listTop + vis) list.scrollTop = listTop = top + 22 - vis;
        }
      }
      var it = popup.items[i];
      detail.textContent = '';
      if (it) {
        mkEl('div', 'ide-pop-sig', detail).textContent = it.detail || it.label;
        var doc = it.snippet ? it.detail : it.doc;
        if (doc && doc !== it.detail) mkEl('div', 'ide-pop-doc', detail).textContent = doc;
        if (it.snippet) { var pv = mkEl('div', 'ide-pop-doc ide-pop-code', detail); pv.textContent = EP.Assist.expand(it.snippet, '').text.replace(/\n+$/, ''); }
      }
    }
    // placed from numbers only: row height 22 px, detail pane 46 px, 2 px of border (console.css), so no layout read is needed
    function placePopup(g) {
      var r = g.r, vw = g.vw, vh = g.vh;
      var w = Math.min(400, vw - 8);
      pop.style.width = Math.round(w) + 'px';
      var h = Math.min(8, popup.items.length) * 22 + 46 + 2;
      var top = r.y + r.h + 2;
      if (top + h > vh - (ext.bottomInset || 0) && r.y - h - 2 >= 0) top = r.y - h - 2;     // no room below: above the line
      pop.style.top = Math.round(Math.max(0, top)) + 'px';
      pop.style.left = Math.round(Math.max(4, Math.min(r.x, vw - w - 4))) + 'px';
    }
    // compute the items for the caret; open or refresh the popup (explicit: on request)
    function refreshPopup(explicit, keepSel) {
      var text = ta.value, off = ta.selectionStart;
      ext.flush();
      var items = EP.Assist.complete({ text: text, off: off, hl: ext.lex, getIdx: function () { return getIndex(text, off, true); }, explicit: explicit, recent: recent });
      if (!items.length || (!explicit && dismissedAt(items.from, off))) { closePopup(); return false; }
      var g = coarse() ? null : geom(items.from);          // geometry first: no layout read follows the DOM changes below
      var same = popup && sameItems(popup.items, items);
      var keep = !!(popup && keepSel && same);
      var moved = popup ? popup.moved : false, request = popup ? popup.request : false, sel = popup ? popup.sel : 0;
      popup = { items: items, sel: keep ? sel : 0, moved: keep ? moved : false, request: explicit || request, from: items.from, end: off, version: ext.version };
      if (!keep && !coarse()) renderPopup();
      if (!coarse()) {
        pop.hidden = false;
        selectRow(popup.sel, true);
        placePopup(g);
      } else { pop.hidden = true; }
      if (coarse()) { ta.setAttribute('aria-expanded', 'false'); ta.removeAttribute('aria-activedescendant'); }      // the chips are the list there
      else ta.setAttribute('aria-expanded', 'true');
      refreshStrip();
      return true;
    }
    function lineIndent(text, pos) { var ls = text.lastIndexOf('\n', pos - 1) + 1; return /^[ \t]*/.exec(text.slice(ls, pos))[0]; }
    function accept(it) {
      if (!popup || ta.readOnly || ta.selectionStart !== ta.selectionEnd) return;
      var from = popup.from, off = ta.selectionStart, text = ta.value;
      recent[it.label] = true;
      closePopup();
      if (it.snippet) { insertSnippet(it.snippet, from, off, lineIndent(text, from)); return; }
      ext.apply(from, off, it.insert, from + it.caret, from + it.caret, 'complete');
    }

    // ---- snippets and snippet mode ----
    function endSnippet(silent) {
      if (!snip) return;
      snip = null;
      if (!silent) ext.holdCompile(false);    // compiles once if anything changed while held (a whole-text change already dropped the hold)
    }
    function selectStop(i) {
      snip.i = i;
      var s = snip.stops[i];
      ta.setSelectionRange(s.start, s.end);
      ext.reveal(s.end);
    }
    function insertSnippet(sn, from, off, indent) {
      var exp = EP.Assist.expand(sn, indent), first = exp.stops[0], hold = exp.stops.length > 1;   // one stop = only the final caret
      if (hold) ext.holdCompile(true);        // before the edit: the snippet's own edit must not schedule a compile either
      ext.apply(from, off, exp.text, from + first.start, from + first.end, 'snippet');
      if (!hold) return;
      snip = { stops: exp.stops.map(function (s) { return { n: s.n, start: from + s.start, end: from + s.end }; }), i: 0, lo: from, hi: from + exp.text.length };
      snipVersion = ext.version;
    }
    function shiftSnippet(e) {
      var e0 = e.at, e1 = e.at + e.del.length, d = e.ins.length - e.del.length;
      snip.stops.forEach(function (s) {
        if (s.start <= e0 && e1 <= s.end) s.end += d;
        else if (s.start >= e1) { s.start += d; s.end += d; }
        else if (s.end <= e0) { /* before the edit */ }
        else { s.start = Math.min(s.start, e0); s.end = e0 + e.ins.length; }
      });
      if (e0 >= snip.lo && e1 <= snip.hi) snip.hi += d;
      else if (e1 <= snip.lo) { snip.lo += d; snip.hi += d; }
      else { endSnippet(); }
    }

    // ---- events ----
    ext.on('edit', function (e) {
      lastAct = now();
      if (snip) {
        if (e.kind === 'undo' || e.kind === 'redo') endSnippet();            // the release replays this step's kind (restore rules)
        else { shiftSnippet(e); snipVersion = ext.version; }
      }
      pending = e;
      if (e.ins && (e.ins.indexOf('(') >= 0 || e.ins.indexOf(',') >= 0) && e.kind !== 'undo' && e.kind !== 'redo') sigArmed = true;
      if (cardMode === 'info' || cardMode === 'hover') hideCard();
      if (!ix.structural) { if (NONID.test(e.ins) || NONID.test(e.del)) ix.structural = true; else ix.drift += Math.max(e.ins.length, e.del.length); }
      kickIdle();
      refreshStrip();
    }, 60);
    ext.on('buffer', function () {
      pending = null; sigArmed = false; dismissFrom = -2; closePopup(); hideCard(); endSnippet(true);
      ix.structural = true;
      refreshStrip();
    }, 60);
    ext.on('blur', function () {
      closePopup(); sigArmed = false; hideCard(); endSnippet(); clearTimeout(hoverTimer);
      if (strip) hideStrip();
      return false;
    }, 60);
    ext.on('scroll', function () {
      clearTimeout(hoverTimer);
      if (now() - lastAct < 200 || (ta.scrollTop === lastSY && ta.scrollLeft === lastSX)) return false;   // the editor's own reveal after an edit or a key
      closePopup(); sigArmed = false; hideCard();
      return false;
    }, 60);

    ext.on('caret', function (c) {
      var e = pending; pending = null;
      var off = c.start, text;
      lastSY = ext.metrics().sy; lastSX = ext.metrics().sx;
      if ((e || revealNext) && strip && !strip.hidden) ext.reveal(c.end);                   // native typing does not know the strip covers the bottom rows
      revealNext = false;
      if (snip && !composing && ext.version !== snipVersion) endSnippet();     // the text moved without an edit we saw
      if (c.start !== c.end) { closePopup(); if (cardMode === 'sig') { sigArmed = false; hideCard(); } return; }
      if (snip && (off < snip.lo || off > snip.hi)) endSnippet();
      if (e) {
        var typedNonId = !!e.ins && NONID.test(e.ins);
        if (popup) {
          if (e.kind === 'type' || e.kind === 'del-back' || e.kind === 'del-fwd') { if (typedNonId) closePopup(); else refreshPopup(false, false); }
          else closePopup();
        } else if (e.kind === 'type' && !typedNonId && e.ins.length <= 2 && !ta.readOnly) {
          if (items0Dismissed(off)) { /* dismissed with Esc for this word */ } else refreshPopup(false, false);
        }
      } else if (popup && (off !== popup.end || ext.version !== popup.version)) closePopup();
      if (cardMode === 'info' && infoCaret !== off) hideCard();
      text = ta.value;
      updateSig(text, off);
      if (!(strip && !strip.hidden) && document.activeElement === ta && coarse()) showStrip();      // placeStrip runs from the viewport listeners and showStrip only: no layout read per caret move; the focus check covers a focus event the page never delivered
    }, 40);
    // Esc dismisses this word only: a word at the same offset that no longer extends the dismissed text opens the list again
    function dismissedAt(from, off) {
      if (dismissFrom < 0 || dismissFrom !== from) return false;
      if (ta.value.slice(from, off).indexOf(dismissText) === 0) return true;
      dismissFrom = -2; return false;
    }
    function items0Dismissed(off) { return dismissedAt(prefixStartAt(ta.value, off), off); }
    function prefixStartAt(text, off) { var s = off; while (s > 0 && !NONID.test(text.charAt(s - 1))) s--; return s; }

    ext.on('keydown', function (ev) {
      if (ev.isComposing || ta.readOnly) return false;
      var mod = ev.ctrlKey || ev.metaKey, k = ev.key;
      if (ev.ctrlKey && !ev.shiftKey && !ev.altKey && !ev.metaKey && (k === ' ' || k === 'i' || k === 'I' || ev.code === 'Space')) {
        if (ta.selectionStart !== ta.selectionEnd) return false;
        closePopup(); dismissFrom = -2;
        if (pending) { pending = null; revealNext = true; }              // an edit of this frame whose caret is not reported yet: the list knows it already, and the late report would close it
        refreshPopup(true, false);
        return true;
      }
      if (mod && ev.shiftKey && !ev.altKey && (k === ' ' || ev.code === 'Space')) {                     // the info card at the caret
        hideCard();
        showInfoAt(ta.selectionStart, 'info', ta.selectionStart);
        return true;
      }
      if (!popup) return false;
      if (popup.version !== ext.version) refreshPopup(popup.request, true);
      if (!popup) return false;
      if (mod || ev.altKey) { closePopup(); return false; }
      var n = popup.items.length;
      if (k === 'ArrowDown') { selectRow((popup.sel + 1) % n, true); popup.moved = true; return true; }
      if (k === 'ArrowUp') { selectRow((popup.sel + n - 1) % n, true); popup.moved = true; return true; }
      if (k === 'PageDown') { selectRow(Math.min(n - 1, popup.sel + 8), true); popup.moved = true; return true; }
      if (k === 'PageUp') { selectRow(Math.max(0, popup.sel - 8), true); popup.moved = true; return true; }
      if (k === 'Tab' && !ev.shiftKey) { accept(popup.items[popup.sel]); return true; }
      if (k === 'Enter' && !ev.shiftKey) {
        if (popup.moved || popup.request) { accept(popup.items[popup.sel]); return true; }
        closePopup(); return false;                                   // otherwise Enter just inserts the newline
      }
      if (k === 'Escape') { dismissFrom = popup.from; dismissText = ta.value.slice(popup.from, ta.selectionStart); closePopup(); return true; }
      if (k === 'Home' || k === 'End' || k === 'ArrowLeft' || k === 'ArrowRight') closePopup();
      return false;
    }, 100);

    ext.on('keydown', function (ev) {                                   // snippet mode (90)
      if (!snip || ev.isComposing) return false;
      var mod = ev.ctrlKey || ev.metaKey || ev.altKey, last = snip.stops.length - 1;
      if (ev.key === 'Escape') { endSnippet(); return true; }
      if (mod) return false;
      if (ev.key === 'Tab') {
        if (ev.shiftKey) { if (snip.i > 0) selectStop(snip.i - 1); return true; }
        if (snip.i < last) selectStop(snip.i + 1); else endSnippet();
        return true;
      }
      if (ev.key === 'Enter' && !ev.shiftKey && snip.i === last) { endSnippet(); return false; }
      return false;
    }, 90);

    ext.on('keydown', function (ev) {                                   // Esc: the card is last in the chain (30)
      if (ev.key === 'Escape' && !card.hidden) { sigArmed = false; hideCard(); return true; }
      if (!card.hidden && cardMode === 'hover') hideCard();
      return false;
    }, 30);

    // ---- hover (fine pointers only) ----
    view.addEventListener('pointermove', function (ev) {
      if (ev.pointerType === 'touch' || ev.buttons || !fine()) return;
      if (Math.abs(ev.clientX - hoverX) < 2 && Math.abs(ev.clientY - hoverY) < 2) return;
      hoverX = ev.clientX; hoverY = ev.clientY;
      if (cardMode === 'hover') hideCard();
      clearTimeout(hoverTimer);
      hoverTimer = setTimeout(function () {
        if (popup || cardMode === 'info') return;
        var off = ext.offAt(hoverX, hoverY);
        if (off < 0 || NONID.test(ta.value.charAt(off))) return;
        showInfoAt(off, 'hover', -1);
      }, 500);
    });
    view.addEventListener('pointerleave', function () {
      clearTimeout(hoverTimer);
      if (cardMode === 'hover') { hideCard(); if (sigArmed) updateSig(ta.value, ta.selectionStart); }
    });
    view.addEventListener('pointerdown', function () { clearTimeout(hoverTimer); if (cardMode === 'hover') hideCard(); }, true);

    // ---- the phone strip ----
    function placeStrip() {
      if (!strip || strip.hidden) return;
      var vv = window.visualViewport, h = 44, left, width, top;
      if (vv) { left = vv.offsetLeft; width = vv.width; top = vv.offsetTop + vv.height - h; }
      else { var r = root.getBoundingClientRect(); left = r.left; width = r.width; top = r.bottom - h; }
      strip.style.left = Math.round(left) + 'px'; strip.style.width = Math.round(width) + 'px'; strip.style.top = Math.round(top) + 'px';
    }
    function buildStrip() {
      strip = mkEl('div', 'ide-strip', document.body); strip.hidden = true; strip.setAttribute('role', 'toolbar'); strip.setAttribute('aria-label', 'Editing keys');
      stripScroll = mkEl('div', 'ide-strip-scroll', strip);
      stripScroll.addEventListener('scroll', function () { if (stripSelf) { stripSelf = false; return; } stripMoved = true; }, { passive: true });
      var pin = mkEl('div', 'ide-strip-pin', strip);
      function pb(label, text, fn) {
        var b = mkEl('button', 'ide-key', pin); b.type = 'button'; b.textContent = text; b.setAttribute('aria-label', label);
        b.addEventListener('click', fn);
        return b;
      }
      stripUndo = pb('Undo', '\u21b6', function () { ext.undo(); });
      stripRedo = pb('Redo', '\u21b7', function () { ext.redo(); });
      noFocus(strip);
      if (window.visualViewport) { window.visualViewport.addEventListener('resize', placeStrip); window.visualViewport.addEventListener('scroll', placeStrip); }
      window.addEventListener('scroll', placeStrip, { passive: true });
      window.addEventListener('resize', placeStrip);
    }
    function showStrip() {
      if (!coarse() || ta.readOnly) return;
      if (!strip) buildStrip();
      strip.hidden = false;
      ext.bottomInset = 44;
      placeStrip(); refreshStrip();
      revealNext = true;          // the tap has not moved the selection yet: reveal the caret it lands on, in the caret handler
    }
    function hideStrip() { revealNext = false; if (!strip) return; strip.hidden = true; ext.bottomInset = 0; }
    ta.addEventListener('focus', showStrip);
    if (document.activeElement === ta) showStrip();
    function keyButton(label, fn) {
      var b = mkEl('button', 'ide-key', stripScroll); b.type = 'button'; b.textContent = label;
      b.addEventListener('click', fn);
      return b;
    }
    function insertKey(ch) {
      if (ta.readOnly) return;
      if (ch === 'Tab') { ext.indent(false); return; }
      var s = ta.selectionStart, e = ta.selectionEnd;
      ext.apply(s, e, ch, s + 1, s + 1, 'cmd');
    }
    // one 44 px row: up to 6 suggestion chips, otherwise the signature (when a call is open) followed by the fixed keys
    function refreshStrip() {
      if (!strip || strip.hidden) return;
      var sig = sigArmed ? curSig : null;
      var cu = !ext.canUndo(), cr = !ext.canRedo();
      if (stripUndo.disabled !== cu) stripUndo.disabled = cu;
      if (stripRedo.disabled !== cr) stripRedo.disabled = cr;
      // rebuild only when what the strip shows changed: the first six suggestion labels, or the signature's name, active parameter and labels
      var sk = popup && popup.items.length ? 'p|' + popup.items.slice(0, 6).map(function (it) { return it.label; }).join('\u0001') : sig ? sig.name + '|' + sig.active + '|' + sig.params.map(function (p) { return p.name + ':' + (p.type || ''); }).join(',') : '';
      if (stripKey === sk && stripBuilt) return;
      stripKey = sk; stripBuilt = true;
      stripScroll.textContent = '';
      if (popup && popup.items.length) {
        popup.items.slice(0, 6).forEach(function (it, i) { keyButton(it.label, function () { var cur = popup && popup.items[i]; if (cur) accept(cur); }).classList.add('ide-chipbtn'); });   // the click reads the current popup: the strip is not rebuilt while the labels stay
        if (stripMoved) { stripMoved = false; if (stripScroll.scrollLeft) stripSelf = true; stripScroll.scrollLeft = 0; }      // only a strip the user scrolled needs the write: it forces layout inside the featMs window
        return;
      }
      if (sig) {
        var t = mkEl('span', 'ide-strip-sig', stripScroll);
        mkEl('span', '', t).textContent = sig.name + '(';
        sig.params.forEach(function (p, i) {
          if (i) mkEl('span', '', t).textContent = ', ';
          mkEl(i === sig.active ? 'b' : 'span', '', t).textContent = p.name + (p.type ? ': ' + p.type : '');
        });
        mkEl('span', '', t).textContent = ')';
      }
      STRIP_KEYS.forEach(function (k) { keyButton(k, function () { insertKey(k); }); });
    }
  }

  if (EP.IDE) EP.IDE.register({ name: 'assist', attach: function (ext, opts) { attachAssist(ext, opts); } });
})();
