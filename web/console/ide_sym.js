/* EP.Sym (pure, no DOM): a symbol index of one cart source plus call-context, locals and definition lookup
 * (spec 2.13.2, 4.E.6, 4.E.7). The index is rebuilt on demand from the text (about 2 to 6 ms at 4,000 lines, summed over the files; plan 4.B.16).
 * A cart of several files: setCartSource(fn) tells it the files (fn() -> { active, files: [{ path, text }] }, the active
 * file's text is the one indexFor() is given). The index of the active text then also carries
 *   all     the symbols of every file in cart order, each with its path (offsets and lines are in its own file)
 *   byName  names from every file, the active file first
 *   path    the active file, others: [{ path, text, idx }] the index of each other file (kept per path and text)
 * syms, bodies, toks and starts stay those of the active text, so everything that works on offsets is unchanged. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});

  var NOT_CALL = new Set(('if else while do for switch case default return match in as try catch throw yield sizeof ' +
    'offsetof static_assert assert link let mut const global struct enum fn defer').split(' '));

  // ---- tokens ---------------------------------------------------------------------------------------------
  // kinds: 'id' 'num' 'str' 'p' (punctuation) 'ann'. Comments are skipped; an unterminated /* runs to the end.
  var RE_ID = /[A-Za-z_][A-Za-z0-9_]*/y, RE_NUM = /[0-9][A-Za-z0-9_.]*/y;
  function scan(text) {
    var toks = [], n = text.length, i = 0;
    while (i < n) {
      var c = text.charCodeAt(i);
      if (c === 32 || c === 9 || c === 10 || c === 13) { i++; continue; }
      if (c === 47 && text.charCodeAt(i + 1) === 47) { var k = text.indexOf('\n', i); i = k < 0 ? n : k; continue; }
      if (c === 47 && text.charCodeAt(i + 1) === 42) {
        // an unterminated /* ends at its own line, as in EP.Lex (the lines below stay code)
        var k2 = text.indexOf('*/', i + 2);
        if (k2 < 0) { var e2 = text.indexOf('\n', i); i = e2 < 0 ? n : e2; } else i = k2 + 2;
        continue;
      }
      if (c === 114 && text.charCodeAt(i + 1) === 34 && text.startsWith('r"""', i) &&
          (i === 0 || !/[A-Za-z0-9_]/.test(text.charAt(i - 1)))) {
        var k3 = text.indexOf('"""', i + 4), e3;
        if (k3 >= 0) e3 = k3 + 3; else { e3 = text.indexOf('\n', i); if (e3 < 0) e3 = n; }
        toks.push({ k: 'str', s: i, e: e3, t: '' }); i = e3; continue;
      }
      if (c === 34) {
        var j = i + 1;
        while (j < n && text.charCodeAt(j) !== 34 && text.charCodeAt(j) !== 10) { if (text.charCodeAt(j) === 92) j++; j++; }
        j = Math.min(n, j + 1);
        toks.push({ k: 'str', s: i, e: j, t: '' }); i = j; continue;
      }
      if ((c >= 65 && c <= 90) || (c >= 97 && c <= 122) || c === 95) {
        RE_ID.lastIndex = i; var m = RE_ID.exec(text);
        toks.push({ k: 'id', s: i, e: i + m[0].length, t: m[0] }); i += m[0].length; continue;
      }
      if (c >= 48 && c <= 57) {
        RE_NUM.lastIndex = i; var mn = RE_NUM.exec(text);
        toks.push({ k: 'num', s: i, e: i + mn[0].length, t: mn[0] }); i += mn[0].length; continue;
      }
      if (c === 64) {
        RE_ID.lastIndex = i + 1; var ma = RE_ID.exec(text);
        var ea = i + 1 + (ma ? ma[0].length : 0);
        toks.push({ k: 'ann', s: i, e: ea, t: text.slice(i, ea) }); i = ea; continue;
      }
      if (c === 45 && text.charCodeAt(i + 1) === 62) { toks.push({ k: 'p', s: i, e: i + 2, t: '->' }); i += 2; continue; }
      if (c === 58 && text.charCodeAt(i + 1) === 58) { toks.push({ k: 'p', s: i, e: i + 2, t: '::' }); i += 2; continue; }
      toks.push({ k: 'p', s: i, e: i + 1, t: text.charAt(i) }); i++;
    }
    return toks;
  }

  function lineStarts(text) {
    var a = [0];
    for (var i = text.indexOf('\n'); i >= 0; i = text.indexOf('\n', i + 1)) a.push(i + 1);
    return a;
  }
  function lineOf(starts, off) {
    var lo = 0, hi = starts.length - 1;
    while (lo < hi) { var m = (lo + hi + 1) >> 1; if (starts[m] <= off) lo = m; else hi = m - 1; }
    return lo;
  }

  // type text from token i up to a stop punct at depth 0 -> { text, end }
  function typeText(text, toks, i, stops) {
    var s = i, d = 0;
    for (; i < toks.length; i++) {
      var t = toks[i];
      if (t.k !== 'p') continue;
      if (d === 0 && stops.indexOf(t.t) >= 0) break;
      if (t.t === '[' || t.t === '(' || t.t === '{') d++;
      else if (t.t === ']' || t.t === ')' || t.t === '}') { if (d === 0) break; d--; }
    }
    return { text: s < i ? text.slice(toks[s].s, toks[i - 1].e).replace(/\s+/g, ' ') : '', end: i };
  }

  function short(s, n) { return s.length > n ? s.slice(0, n - 3) + '...' : s; }

  // the // lines directly above `off`'s line, stopping at a blank line, a non-comment line or a banner;
  // at most 4 lines and 200 characters (4.E.7)
  function docAbove(text, starts, off) {
    var li = lineOf(starts, off) - 1, out = [];
    while (li >= 0 && out.length < 4) {
      var l = text.slice(starts[li], (starts[li + 1] === undefined ? text.length + 1 : starts[li + 1]) - 1).trim();
      if (l.slice(0, 2) !== '//' || /[-=*#~]{4,}/.test(l)) break;
      out.unshift(l.replace(/^\/\/\s?/, '')); li--;
    }
    return short(out.join(' '), 200);
  }
  function trailing(text, starts, off) {
    var li = lineOf(starts, off);
    var l = text.slice(starts[li], (starts[li + 1] === undefined ? text.length + 1 : starts[li + 1]) - 1);
    var k = l.indexOf('//');
    return k >= 0 ? short(l.slice(k + 2).trim(), 200) : '';
  }

  // ---- the index ------------------------------------------------------------------------------------------
  // indexFor(text): index(text) memoised on the last text (strings compare by identity first, so a hit is O(1)
  // when the caller passes the same string). Callers should key on the editor text version and rebuild lazily
  // (idle or on popup open), reusing the stale index while only the caret identifier changes; prewarm() runs
  // the scanner once on a small text so the first real call is not a cold-JIT call (measured 8-16 ms cold).
  var memoText = null, memoSnap = null, memoIdx = null, ownText = null, ownIdx = null;
  var cartSource = null, fileMemo = new Map();
  function setCartSource(fn) { cartSource = fn; memoIdx = null; }
  function snapshot() {
    var s = cartSource ? cartSource() : null;
    return s && s.files && s.files.length > 1 ? s : null;
  }
  function sameFiles(a, b) {
    if (!a || !b) return a === b;
    if (a.active !== b.active || a.files.length !== b.files.length) return false;
    for (var i = 0; i < a.files.length; i++) {
      if (a.files[i].path !== b.files[i].path) return false;
      if (a.files[i].path !== a.active && a.files[i].text !== b.files[i].text) return false;
    }
    return true;
  }
  function fileIndex(path, text) {
    var m = fileMemo.get(path);
    if (m && m.text === text) return m.idx;
    var idx = index(text);
    idx.syms.forEach(function (s) { s.path = path; });
    fileMemo.set(path, { text: text, idx: idx });
    return idx;
  }
  function mergeCart(own, snap) {
    var all = [], byName = new Map(own.byName), others = [], keep = new Set();
    snap.files.forEach(function (f) {
      keep.add(f.path);
      if (f.path === snap.active) { own.syms.forEach(function (s) { s.path = f.path; all.push(s); }); return; }
      var fi = fileIndex(f.path, f.text);
      fi.syms.forEach(function (s) { all.push(s); });
      fi.byName.forEach(function (s, k) { if (!byName.has(k)) byName.set(k, s); });
      others.push({ path: f.path, text: f.text, idx: fi });
    });
    fileMemo.forEach(function (v, k) { if (!keep.has(k)) fileMemo.delete(k); });
    var m = Object.assign({}, own);
    m.all = all; m.byName = byName; m.path = snap.active; m.others = others;
    return m;
  }
  // a number that changes when the set of files or the text of a file other than the active one changes; callers that
  // keep an index next to the editor's text version also compare it
  var stamp = 0, stampSnap = null;
  function cartKey() {
    var snap = snapshot();
    if (!sameFiles(stampSnap, snap)) { stampSnap = snap; stamp++; }
    return stamp;
  }
  var ownTagged = false;
  function indexFor(text) {
    var snap = snapshot();
    if (memoIdx && memoText === text && sameFiles(memoSnap, snap)) return memoIdx;
    if (!ownIdx || ownText !== text) { ownIdx = index(text); ownText = text; ownTagged = false; }
    if (!snap && ownTagged) { ownIdx.syms.forEach(function (s) { delete s.path; }); ownTagged = false; }   // back to one file
    if (snap) ownTagged = true;
    memoIdx = snap ? mergeCart(ownIdx, snap) : ownIdx;
    memoText = text; memoSnap = snap;
    return memoIdx;
  }
  // the bytes of the bundle that are not the active text: the other files and the import markers. Kept while the other
  // files stay the same (a change to the active file's own import lines is not followed until then).
  var extraMemo = null;
  function bundleExtra(activeText) {
    var snap = snapshot();
    if (!snap || !EP.CartBundle) return 0;
    if (extraMemo && sameFiles(extraMemo.snap, snap)) return extraMemo.n;
    var files = {};
    snap.files.forEach(function (f) { files[f.path] = f.path === snap.active ? activeText : f.text; });
    var b = EP.CartBundle.bundle({ files: files, entry: snap.entry }), n = b.bytes ? b.bytes - EP.CartBundle.utf8Len(activeText) : 0;
    extraMemo = { snap: snap, n: n };
    return n;
  }
  function shortName(name) { return name.slice(name.lastIndexOf('::') < 0 ? 0 : name.lastIndexOf('::') + 2); }
  // the names of one kind in the given symbols, without the namespace
  function namesOf(syms, kind) {
    var out = [];
    syms.forEach(function (s) { if (s.kind === kind) out.push(shortName(s.name)); });
    return out;
  }
  // ... and from the files other than the active one
  function otherNames(kind) {
    var snap = snapshot(), out = [];
    if (snap) snap.files.forEach(function (f) { if (f.path !== snap.active) out = out.concat(namesOf(fileIndex(f.path, f.text).syms, kind)); });
    return out;
  }
  function prewarm() {
    var w = 'const A: i64 = 1;\nstruct P { x: i64, y: i64 }\nfn f(a: i64) -> i64 { let b: i64 = a + 1; return b; }\nfn tick() { let mut i: i64 = 0; while (i < 3) { i = i + f(i); } }\n';
    for (var k = 0; k < 40; k++) index(w + w + w);
  }
  function index(text) {
    var toks = scan(text), starts = lineStarts(text);
    var syms = [], depth = 0, anns = [], annStart = -1, ns = [], nsDepth = [];
    for (var i = 0; i < toks.length; i++) {
      var t = toks[i];
      if (t.k === 'p') {
        if (t.t === '{') depth++;
        else if (t.t === '}') { depth--; if (nsDepth.length && nsDepth[nsDepth.length - 1] === depth) { nsDepth.pop(); ns.pop(); } }
        continue;
      }
      if (depth !== nsDepth.length) continue;           // only top level (or directly inside a namespace)
      if (t.k === 'ann') { if (!anns.length) annStart = t.s; anns.push(t.t); continue; }
      if (t.k !== 'id') continue;
      var nx = toks[i + 1];
      if (t.t === 'namespace' && nx && nx.k === 'id') { ns.push(nx.t); nsDepth.push(depth); i++; continue; }
      var q = ns.length ? ns.join('::') + '::' : '';
      var from = annStart >= 0 ? annStart : t.s;
      if (t.t === 'fn' && nx && nx.k === 'id') {
        var j = i + 2, params = [];
        if (toks[j] && toks[j].t === '(') {
          j++;
          while (j < toks.length && toks[j].t !== ')') {
            if (toks[j].k === 'id' && toks[j + 1] && toks[j + 1].t === ':') {
              var pty = typeText(text, toks, j + 2, [',', ')', '=']), prm = { name: toks[j].t, type: pty.text, def: '' };
              params.push(prm); j = pty.end;
              if (toks[j] && toks[j].t === '=') {
                var dv = typeText(text, toks, j + 1, [',']);
                prm.def = dv.text; j = dv.end;
              }
              if (toks[j] && toks[j].t === ',') j++;
            } else j++;
          }
        }
        var ret = '';
        if (toks[j + 1] && toks[j + 1].t === '->') { var rt = typeText(text, toks, j + 2, ['{', ';']); ret = rt.text; j = rt.end - 1; }
        var k = j + 1;
        while (k < toks.length && toks[k].t !== '{' && toks[k].t !== ';') k++;
        var bodyS = -1, bodyE = -1;
        if (toks[k] && toks[k].t === '{') {
          bodyS = toks[k].s;
          var d = 0;
          for (var m = k; m < toks.length; m++) {
            if (toks[m].t === '{') d++;
            else if (toks[m].t === '}') { d--; if (d === 0) { bodyE = toks[m].e; break; } }
          }
          if (bodyE < 0) bodyE = text.length;
        }
        syms.push({ kind: 'fn', name: q + nx.t, off: nx.s, line: lineOf(starts, nx.s) + 1, params: params, ret: ret,
          anns: anns, body: [bodyS, bodyE], doc: docAbove(text, starts, from) });
        anns = []; annStart = -1; i = k - 1; continue;
      }
      if ((t.t === 'global' || t.t === 'const') && nx && nx.k === 'id' && toks[i + 2] && (toks[i + 2].t === ':' || toks[i + 2].t === '=')) {
        var ty = { text: '', end: i + 2 };
        if (toks[i + 2].t === ':') ty = typeText(text, toks, i + 3, ['=', ';']);
        var val = '';
        if (toks[ty.end] && toks[ty.end].t === '=') val = typeText(text, toks, ty.end + 1, [';']).text;
        syms.push({ kind: t.t, name: q + nx.t, off: nx.s, line: lineOf(starts, nx.s) + 1, type: ty.text,
          value: short(val, 60), doc: docAbove(text, starts, from) || trailing(text, starts, t.s), anns: anns });
        anns = []; annStart = -1; continue;
      }
      if ((t.t === 'struct' || t.t === 'enum') && nx && nx.k === 'id') {
        var jj = i + 2, under = '';
        if (toks[jj] && toks[jj].t === ':') { var ut = typeText(text, toks, jj + 1, ['{', ';']); under = ut.text; jj = ut.end; }
        while (jj < toks.length && toks[jj].t !== '{' && toks[jj].t !== ';') jj++;
        var members = [], body = [-1, -1];
        if (toks[jj] && toks[jj].t === '{') {
          var dd = 0, nextVal = 0;
          body[0] = toks[jj].s;
          for (var mm = jj; mm < toks.length; mm++) {
            var u = toks[mm];
            if (u.t === '{') dd++;
            else if (u.t === '}') { dd--; if (dd === 0) { body[1] = u.e; break; } }
            else if (dd === 1 && u.k === 'id') {
              var prev = toks[mm - 1];
              if (t.t === 'struct' && toks[mm + 1] && toks[mm + 1].t === ':' && (prev.t === '{' || prev.t === ';' || prev.t === ',')) {
                var mty = typeText(text, toks, mm + 2, [';', ',', '}']);
                members.push({ name: u.t, type: mty.text, off: u.s, line: lineOf(starts, u.s) + 1 });
              } else if (t.t === 'enum' && (prev.t === '{' || prev.t === ',')) {
                var mem = { name: u.t, value: nextVal, text: '', off: u.s, line: lineOf(starts, u.s) + 1 };
                if (toks[mm + 1] && toks[mm + 1].t === '=') {
                  var ev = typeText(text, toks, mm + 2, [',', '}']);
                  mem.text = ev.text;
                  var num = /^-?(0[xX][0-9a-fA-F]+(_[0-9a-fA-F]+)*|0[bB][01]+(_[01]+)*|[0-9]+(_[0-9]+)*)$/.test(ev.text) ? Number(ev.text.replace(/_/g, '')) : NaN;
                  if (num === num) mem.value = num; else mem.value = null;
                }
                members.push(mem);
                nextVal = mem.value === null ? 0 : mem.value + 1;
              }
            }
          }
          if (body[1] < 0) body[1] = text.length;
        }
        syms.push({ kind: t.t, name: q + nx.t, off: nx.s, line: lineOf(starts, nx.s) + 1, members: members, under: under,
          body: body, doc: docAbove(text, starts, from), anns: anns });
        anns = []; annStart = -1; continue;
      }
    }
    var byName = new Map(), bodies = [];
    for (var x = 0; x < syms.length; x++) {
      var sy = syms[x];
      sy.label = labelOf(sy); sy.sig = sigOf(sy);
      if (!byName.has(sy.name)) byName.set(sy.name, sy);
      var sh = sy.name.lastIndexOf('::');
      if (sh >= 0 && !byName.has(sy.name.slice(sh + 2))) byName.set(sy.name.slice(sh + 2), sy);
      if (sy.kind === 'fn' && sy.body[0] >= 0) bodies.push({ s: sy.body[0], e: sy.body[1], sym: sy });
    }
    return { syms: syms, all: syms, byName: byName, bodies: bodies, toks: toks, starts: starts, text: text };
  }

  function labelOf(s) {      // the picker row: fn emit(x, y, vx, vy, life, col)  /  global hz: Haz[8]
    if (s.kind === 'fn') return 'fn ' + s.name + '(' + s.params.map(function (p) { return p.name; }).join(', ') + ')';
    if (s.kind === 'global' || s.kind === 'const') return s.kind + ' ' + s.name + (s.type ? ': ' + s.type : '');
    return s.kind + ' ' + s.name;
  }
  function sigOf(s) {        // the full signature for cards
    if (s.kind === 'fn') {
      return 'fn ' + s.name + '(' + s.params.map(function (p) { return p.name + ': ' + p.type + (p.def ? ' = ' + p.def : ''); }).join(', ') +
        ')' + (s.ret ? ' -> ' + s.ret : '');
    }
    return labelOf(s);
  }

  // the function whose body contains off, or null
  function fnAt(idx, off) {
    var b = idx.bodies;
    for (var i = 0; i < b.length; i++) if (off > b[i].s && off <= b[i].e) return b[i].sym;
    return null;
  }

  // ---- natives lookup (the RC 2.5 table and MATH, from editor.js) -------------------------------------------
  var natCache = null, natSrc = null;
  function natives() {
    var E = EP.Editor || {};
    if (natCache && natSrc === E.NATIVES) return natCache;
    var m = new Map();
    [E.NATIVES || [], E.MATH || [], E.SHADER_FNS || []].forEach(function (rows) {
      rows.forEach(function (r) {
        var rm = /->\s*(.+)$/.exec(r[1]);
        m.set(r[0], { name: r[0], sig: r[1], desc: r[2], ret: rm ? rm[1].trim() : '' });
      });
    });
    natCache = m; natSrc = E.NATIVES;
    return m;
  }

  // ---- types ----------------------------------------------------------------------------------------------
  function stripIndex(ty) {     // one [...] per index: Haz[8] -> Haz, i64[4][2] -> i64[4]
    var m = /^(.*)\[[^\[\]]*\]\s*$/.exec(ty || '');
    return m ? m[1].trim() : '';
  }
  function baseType(ty) { var m = /^[A-Za-z_][A-Za-z0-9_]*/.exec(ty || ''); return m ? m[0] : ''; }

  function inferType(idx, text, toks, i, loc) {
    // toks[i] is the first token after '='
    var t = toks[i]; if (!t) return '';
    var nx = toks[i + 1];
    var endTok = i;
    var depth = 0, lastAs = -1;
    for (var k = i; k < toks.length; k++) {
      var u = toks[k];
      if (u.k === 'p') {
        if (u.t === '(' || u.t === '[' || u.t === '{') depth++;
        else if (u.t === ')' || u.t === ']' || u.t === '}') { if (depth === 0) break; depth--; }
        else if (u.t === ';' && depth === 0) break;
      } else if (u.k === 'id' && u.t === 'as' && depth === 0) lastAs = k;
      endTok = k;
    }
    if (lastAs >= 0) return typeText(text, toks, lastAs + 1, [';', ',', ')', '}']).text;
    if (t.k === 'num') return /^0[xX]/.test(t.t) || !/[.eE]/.test(t.t) ? 'i64' : 'f64';
    if (t.k === 'str') return 'u8[]';
    if (t.k === 'id') {
      if (t.t === 'true' || t.t === 'false') return 'bool';
      if (nx && nx.t === '{' && idx.byName.get(t.t) && idx.byName.get(t.t).kind === 'struct') return t.t;
      if (nx && nx.t === '::') return t.t;
      if (nx && nx.t === '(' && endTok >= i) {
        var f = idx.byName.get(t.t);
        if (f && f.kind === 'fn') return f.ret;
        var nat = natives().get(t.t);
        if (nat) return nat.ret;
      }
      if (endTok === i) {
        for (var q = loc.length - 1; q >= 0; q--) if (loc[q].name === t.t) return loc[q].type;
        var g = idx.byName.get(t.t);
        if (g && (g.kind === 'global' || g.kind === 'const')) return g.type;
      }
    }
    return '';
  }

  function tokAt(toks, off) {     // index of the first token with e > off
    var lo = 0, hi = toks.length;
    while (lo < hi) { var m = (lo + hi) >> 1; if (toks[m].e <= off) lo = m + 1; else hi = m; }
    return lo;
  }

  // parameters and `let`s before off in the enclosing function: [{ name, type, off, kind }]
  function locals(idx, text, off) {
    var fn = fnAt(idx, off); if (!fn) return [];
    var toks = idx.toks, out = [];
    fn.params.forEach(function (p) { out.push({ name: p.name, type: p.type, off: -1, kind: 'param' }); });
    var i = tokAt(toks, fn.body[0]), scopes = [[]];
    for (; i < toks.length && toks[i].s < off; i++) {
      var t = toks[i];
      if (t.k === 'p') {
        if (t.t === '{') scopes.push([]);
        else if (t.t === '}') { if (scopes.length > 1) scopes.pop(); }
        continue;
      }
      if (t.k === 'id' && t.t === 'let') {
        var j = i + 1;
        if (toks[j] && toks[j].t === 'mut') j++;
        var nm = toks[j];
        if (!nm || nm.k !== 'id') continue;
        var ty = '';
        var scope = scopes[scopes.length - 1];
        if (toks[j + 1] && toks[j + 1].t === ':') {
          ty = typeText(text, toks, j + 2, ['=', ';']).text;
          scope.push({ name: nm.t, type: ty, off: nm.s, kind: 'let' });
        } else {
          var cur = out.concat.apply(out, scopes);
          var ty2 = '';
          for (var e = j + 1; e < toks.length && toks[e].t !== ';'; e++) {
            if (toks[e].t === '=') { ty2 = inferType(idx, text, toks, e + 1, cur); break; }
          }
          scope.push({ name: nm.t, type: ty2, off: nm.s, kind: 'let' });
        }
      }
    }
    scopes.forEach(function (s) { s.forEach(function (l) { out.push(l); }); });
    return out;
  }

  function findLocal(loc, name) {
    for (var i = loc.length - 1; i >= 0; i--) if (loc[i].name === name) return loc[i];
    return null;
  }

  // the type of an expression written as text (the receiver of a '.'), resolved at off: 'hz[i].life' -> 'i64'.
  // Returns '' when unknown.
  function typeOf(idx, text, off, expr) {
    var s = String(expr).trim(), i = 0, n = s.length, cur = '', first = true;
    var loc = null;
    function ident() { RE_ID.lastIndex = i; var m = RE_ID.exec(s); if (!m) return ''; i += m[0].length; return m[0]; }
    function skipBal() {      // at an opening ( or [ : skip to after the match
      var o = s.charAt(i), cl = o === '(' ? ')' : ']', d = 0;
      for (; i < n; i++) {
        var ch = s.charAt(i);
        if (ch === o) d++; else if (ch === cl) { d--; if (d === 0) { i++; return true; } }
      }
      return false;
    }
    while (i < n) {
      var ch = s.charAt(i);
      if (first) {
        first = false;
        var id = ident(); if (!id) return '';
        while (s.charAt(i) === ':' && s.charAt(i + 1) === ':') {   // Name::Member or ns::fn
          i += 2; var id2 = ident(); if (!id2) return '';
          var en = idx.byName.get(id);
          if (en && en.kind === 'enum') { cur = id; id = null; break; }
          id = id + '::' + id2;
        }
        if (id === null) continue;
        if (s.charAt(i) === '(') {
          var f = idx.byName.get(id);
          if (f && f.kind === 'fn') cur = f.ret; else { var nt = natives().get(id); cur = nt ? nt.ret : ''; }
          if (!skipBal()) return '';
        } else {
          loc = loc || locals(idx, text, off);
          var l = findLocal(loc, id);
          if (l) cur = l.type;
          else {
            var g = idx.byName.get(id);
            if (g && (g.kind === 'global' || g.kind === 'const')) cur = g.type;
            else if (g && (g.kind === 'struct' || g.kind === 'enum')) cur = g.name;
            else cur = '';
          }
        }
        continue;
      }
      if (ch === '.') {
        i++;
        var mem = ident(); if (!mem) return '';
        var st = idx.byName.get(baseType(cur));
        if (s.charAt(i) === '(') {          // method sugar: a function whose first parameter has the receiver's type
          var mf = idx.byName.get(mem);
          cur = mf && mf.kind === 'fn' ? mf.ret : '';
          if (!skipBal()) return '';
          continue;
        }
        if (!st || st.kind !== 'struct' || /\[/.test(cur)) return '';
        var fld = null;
        for (var q = 0; q < st.members.length; q++) if (st.members[q].name === mem) fld = st.members[q];
        cur = fld ? fld.type : '';
        continue;
      }
      if (ch === '[') { if (!skipBal()) return ''; cur = stripIndex(cur); continue; }
      if (ch === ' ' || ch === '\t' || ch === '\n') { i++; continue; }
      return '';
    }
    return cur;
  }

  // the receiver expression text before the '.' at dotOff ('hz[i]' for 'hz[i].x'), or ''
  function recvExpr(text, dotOff) {
    var i = dotOff, lim = Math.max(0, dotOff - 300);
    while (i > lim) {
      var c = text.charAt(i - 1);
      if (c === ')' || c === ']') {
        var cl = c, o = c === ')' ? '(' : '[', d = 0, k = i - 1;
        for (; k >= lim; k--) { var ch = text.charAt(k); if (ch === cl) d++; else if (ch === o) { d--; if (d === 0) break; } }
        if (k < lim) return '';
        i = k;
        continue;
      }
      if (/[A-Za-z0-9_]/.test(c)) { while (i > lim && /[A-Za-z0-9_]/.test(text.charAt(i - 1))) i--; }
      else if (c === ':' && text.charAt(i - 2) === ':') { i -= 2; continue; }
      else break;
      if (text.charAt(i - 1) === '.') { i--; continue; }
      if (text.charAt(i - 1) === ':' && text.charAt(i - 2) === ':') { i -= 2; continue; }
      break;
    }
    return text.slice(i, dotOff).trim();
  }

  // ---- call context -----------------------------------------------------------------------------------------
  // The call whose argument list holds off, using the highlighter's per-line bracket and comma lists (so strings
  // and comments are skipped). Looks back at most 2,000 characters. -> { name, arg, open, dot } or null
  function callAt(hl, text, off) {
    var starts = hl.starts(); if (!starts.length) return null;
    var li = lineOf(starts, off), minOff = Math.max(0, off - 2000), l0 = lineOf(starts, minOff);
    var stack = [];
    for (var l = l0; l <= li; l++) {
      var base = starts[l], br = hl.br[l] || [], pu = hl.pu[l] || [], a = 0, b = 0;
      while (a < br.length || b < pu.length) {
        var ev;
        if (b >= pu.length || (a < br.length && br[a][0] < pu[b][0])) ev = br[a++]; else ev = pu[b++];
        var pos = base + ev[0];
        if (pos < minOff) continue;
        if (pos >= off) break;
        var ch = ev[1];
        if (ch === '(' || ch === '[' || ch === '{') {
          var fr = { ch: ch, pos: pos, commas: 0, name: '', dot: false };
          if (ch === '(') readName(text, pos, fr);
          stack.push(fr);
        } else if (ch === ')' || ch === ']' || ch === '}') {
          var want = ch === ')' ? '(' : ch === ']' ? '[' : '{';
          for (var s = stack.length - 1; s >= 0; s--) if (stack[s].ch === want) { stack.length = s; break; }
        } else if (ch === ',') {
          if (stack.length) stack[stack.length - 1].commas++;
        } else if (ch === ';') {
          var top = stack[stack.length - 1];
          if (top && top.ch === '(' && top.name !== 'for') stack.length = 0;      // a broken statement
        }
      }
    }
    var f = stack[stack.length - 1];
    if (!f || f.ch !== '(' || !f.name || NOT_CALL.has(f.name)) return null;
    return { name: f.name, arg: f.commas, open: f.pos, dot: f.dot };
  }
  function readName(text, pos, fr) {
    var i = pos;
    while (i > 0 && (text.charCodeAt(i - 1) === 32 || text.charCodeAt(i - 1) === 9)) i--;
    var e = i;
    while (i > 0 && /[A-Za-z0-9_]/.test(text.charAt(i - 1))) i--;
    if (i === e || /[0-9]/.test(text.charAt(i))) return;
    fr.name = text.slice(i, e);
    if (text.charAt(i - 1) === '.') fr.dot = true;
    else if (text.charAt(i - 1) === ':' && text.charAt(i - 2) === ':') {
      var j = i - 2, k = j;
      while (k > 0 && /[A-Za-z0-9_]/.test(text.charAt(k - 1))) k--;
      if (k < j) fr.name = text.slice(k, j) + '::' + fr.name;
    }
  }

  // ---- go to definition -----------------------------------------------------------------------------------
  function wordAt(text, off) {
    var s = off, e = off;
    while (s > 0 && /[A-Za-z0-9_]/.test(text.charAt(s - 1))) s--;
    while (e < text.length && /[A-Za-z0-9_]/.test(text.charAt(e))) e++;
    if (s === e || /[0-9]/.test(text.charAt(s))) return null;
    return { s: s, e: e, w: text.slice(s, e) };
  }

  // -> { off, line, kind } | { native: name } | null.  Order: local, cart symbol, enum member, struct field.
  function defAt(idx, text, off) {
    var wd = wordAt(text, off); if (!wd) return null;
    var w = wd.w, starts = idx.starts;
    // a hit in another file carries that file's path and line; owner is the symbol (or struct, enum) it was found in
    function res(o, kind, owner, line) {
      if (owner && owner.path && idx.path && owner.path !== idx.path) return { off: o, line: line || owner.line, kind: kind, path: owner.path };
      return { off: o, line: lineOf(starts, o) + 1, kind: kind };
    }
    var before = text.slice(Math.max(0, wd.s - 2), wd.s);
    if (before === '::') {                                  // Enum::Member
      var qe = wordAt(text, wd.s - 3);
      var en = qe && idx.byName.get(qe.w);
      if (en && en.kind === 'enum') {
        for (var i = 0; i < en.members.length; i++) if (en.members[i].name === w) return res(en.members[i].off, 'member', en, en.members[i].line);
      }
      if (qe) { var nsf = idx.byName.get(qe.w + '::' + w); if (nsf) return res(nsf.off, nsf.kind, nsf); }
      return null;
    }
    if (text.charAt(wd.s - 1) === '.') {                    // receiver.field or receiver.method(...)
      var rx = recvExpr(text, wd.s - 1);
      var ty = baseType(typeOf(idx, text, off, rx));
      var st = idx.byName.get(ty);
      if (st && st.kind === 'struct') {
        for (var q = 0; q < st.members.length; q++) if (st.members[q].name === w) return res(st.members[q].off, 'field', st, st.members[q].line);
      }
      var mf = idx.byName.get(w);
      if (mf && mf.kind === 'fn') return res(mf.off, 'fn', mf);
      return null;
    }
    var loc = findLocal(locals(idx, text, off), w);
    if (loc) {
      if (loc.off >= 0) return res(loc.off, 'local');
      var fnc = fnAt(idx, off);
      if (fnc) {               // a parameter: find its name inside the function's parameter list
        var re = new RegExp('\\b' + w + '\\s*:', 'g');
        re.lastIndex = fnc.off;
        var mm = re.exec(text);
        if (mm && mm.index < (fnc.body[0] < 0 ? text.length : fnc.body[0])) return res(mm.index, 'param');
        return res(fnc.off, 'param');
      }
    }
    var sy = idx.byName.get(w);
    if (sy) return res(sy.off, sy.kind, sy);
    if (natives().has(w)) return { native: w };
    return null;
  }

  EP.Sym = {
    scan: scan, index: index, indexFor: indexFor, setCartSource: setCartSource, cartKey: cartKey, otherNames: otherNames, namesOf: namesOf, bundleExtra: bundleExtra, prewarm: prewarm, locals: locals, typeOf: typeOf, callAt: callAt, defAt: defAt, lineStarts: lineStarts,
    lineOf: lineOf, fnAt: fnAt, recvExpr: recvExpr, wordAt: wordAt, stripIndex: stripIndex, baseType: baseType,
    natives: natives, findLocal: findLocal
  };
})();
