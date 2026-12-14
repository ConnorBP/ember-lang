/* EP.Find: the find / replace engine (F7), our own so it can work on ext.version-keyed results and make one edit
 * for replace-all (spec 2.13.2, 4.E.9). The engine is pure. On the page thread a user regex runs only in the Pike VM below (it cannot
 * backtrack); native RegExp runs a user pattern only in the Blob Web Worker (see jobAuto), and in matchArray() for Worker matches. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});
  var LIMIT = 10000;

  function isWord(c) { return (c >= 48 && c <= 57) || (c >= 65 && c <= 90) || (c >= 97 && c <= 122) || c === 95; }
  function wordOk(text, s, e) { return !(s > 0 && isWord(text.charCodeAt(s - 1))) && !(e < text.length && isWord(text.charCodeAt(e))); }
  function escapeRe(q) { return q.replace(/[.*+?^${}()|[\]\\\/-]/g, '\\$&'); }

  var lowerFor = null, lowerOf = '';
  function lowered(text) {
    if (lowerFor !== text) { lowerOf = text.toLowerCase(); lowerFor = text; }
    return lowerOf;
  }

  // ---- the page-thread regex engine: a Pike VM (no backtracking), used for every regex job on the page thread ------------
  // Native RegExp backtracks, and one exec cannot be interrupted, so a user pattern is never exec'd on the page thread. A strict
  // parser (JS non-unicode grammar) compiles it to a small program; the VM runs it with priority-ordered threads, so spans and
  // groups equal what leftmost-first backtracking gives. It runs per line in slices that can stop between input positions.
  // Not modelled, refused with a message that names a Web Worker: lookarounds, backreferences, odd escapes, unusual syntax,
  // and patterns whose program is over PROG_MAX. The Worker path keeps native RegExp (killed at DEADLINE_MS).
  var VM = { PROG_MAX: 3000, DEPTH_MAX: 3, GROUP_MAX: 99, NEST_MAX: 50, CHUNK: 4096, STEPS_MAX: 5e7, Q_MAX: 20000 };
  var E_LOOK = 'lookaround needs a Web Worker', E_BACK = 'backreference needs a Web Worker', E_ESC = 'this escape needs a Web Worker',
      E_SYN = 'this syntax needs a Web Worker', E_BIG = 'pattern too big without a Web Worker', E_SLOW = 'regex too slow: simplify it';
  var NOG = [];

  // sets are sorted, merged [lo, hi, lo, hi, ...] code unit ranges (inclusive)
  function normSet(r) {
    var p = [], out = [], i, n;
    for (i = 0; i < r.length; i += 2) p.push([r[i], r[i + 1]]);
    p.sort(function (a, b) { return a[0] - b[0]; });
    for (i = 0; i < p.length; i++) { n = out.length; if (n && p[i][0] <= out[n - 1] + 1) out[n - 1] = Math.max(out[n - 1], p[i][1]); else out.push(p[i][0], p[i][1]); }
    return out;
  }
  function complSet(r) {
    var out = [], lo = 0, i;
    r = normSet(r);
    for (i = 0; i < r.length; i += 2) { if (r[i] > lo) out.push(lo, r[i] - 1); lo = r[i + 1] + 1; }
    if (lo <= 0xffff) out.push(lo, 0xffff);
    return out;
  }
  var R_D = [48, 57], R_W = [48, 57, 65, 90, 95, 95, 97, 122],
      R_S = [9, 13, 32, 32, 0xa0, 0xa0, 0x1680, 0x1680, 0x2000, 0x200a, 0x2028, 0x2029, 0x202f, 0x202f, 0x205f, 0x205f, 0x3000, 0x3000, 0xfeff, 0xfeff];
  function setEsc(c) {                      // d D w W s S -> ranges, or null
    var k = 'dDwWsS'.indexOf(c), r = k < 2 ? R_D : k < 4 ? R_W : R_S;
    return c.length !== 1 || k < 0 ? null : k % 2 ? complSet(r) : r.slice();
  }

  // rxParse(q) -> { ast, ncap, names } or { err }. Nodes: char{c} set{r,neg} any bol eol wb nwb group{cap,body} seq{items} alt{alts} rep{min,max,greedy,body}
  function rxParse(q) {
    var i = 0, n = q.length, ncap = 0, nest = 0, names = null, err = '';
    function fail(m) { if (!err) err = m; return null; }
    function bad(m) { fail(m); return -1; }
    function hex(s, k) { return s.length === k && /^[0-9a-fA-F]+$/.test(s) ? parseInt(s, 16) : -1; }
    function charEsc(inClass) {             // a CharacterEscape after '\' at q[i]: a code unit, or -1 (err set)
      var c = q.charAt(i), v, k = 'fnrtv'.indexOf(c);
      if (c.length === 1 && k >= 0) { i++; return [12, 10, 13, 9, 11][k]; }
      switch (c) {
        case 'c': if (/[A-Za-z]/.test(q.charAt(i + 1))) { v = q.charCodeAt(i + 1) % 32; i += 2; return v; } return bad(E_ESC);
        case '0': if (/[0-9]/.test(q.charAt(i + 1))) return bad(E_ESC); i++; return 0;
        case 'x': v = hex(q.substr(i + 1, 2), 2); if (v < 0) return bad(E_ESC); i += 3; return v;
        case 'u': v = hex(q.substr(i + 1, 4), 4); if (v < 0) return bad(E_ESC); i += 5; return v;
      }
      if (inClass && (c === 'b' || c === '-')) { i++; return c === 'b' ? 8 : 45; }
      if (/[1-9]/.test(c) || c === 'k') return bad(inClass ? E_ESC : E_BACK);
      if (/[A-Za-z0-9]/.test(c)) return bad(E_ESC);
      if (i >= n) return bad(E_SYN);
      i++; return c.charCodeAt(0);          // identity escape of a non-alphanumeric
    }
    function cls() {                        // at q[i], just after '['
      var neg = q.charAt(i) === '^', r = [];
      if (neg) i++;
      function atom() {                     // { c } one code unit, { r } a set escape, or null
        if (i >= n) return fail(E_SYN);
        var ch = q.charAt(i), e, v;
        if (ch !== '\\') { i++; return { c: ch.charCodeAt(0) }; }
        i++;
        if ((e = setEsc(q.charAt(i)))) { i++; return { r: e }; }
        return (v = charEsc(true)) < 0 ? null : { c: v };
      }
      for (;;) {
        if (i >= n) return fail(E_SYN);
        if (q.charAt(i) === ']') { i++; break; }
        var a = atom(), b;
        if (!a) return null;
        if (q.charAt(i) === '-' && i + 1 < n && q.charAt(i + 1) !== ']') {
          i++;
          if (!(b = atom())) return null;
          if (a.r || b.r) {                                       // Annex B: [\w-.] is the escape, a literal '-' and the other atom
            for (var j = 0; j < 2; j++) { var t = j ? b : a; if (t.r) { for (var k2 = 0; k2 < t.r.length; k2++) r.push(t.r[k2]); } else r.push(t.c, t.c); if (!j) r.push(45, 45); }
          } else if (a.c > b.c) return fail(E_SYN);
          else r.push(a.c, b.c);
        } else if (a.r) { for (var k = 0; k < a.r.length; k++) r.push(a.r[k]); } else r.push(a.c, a.c);
      }
      return { t: 'set', r: normSet(r), neg: neg };
    }
    function quant(node) {
      var c = q.charAt(i), min, max, m, greedy = true;
      if (c === '*') { min = 0; max = Infinity; i++; }
      else if (c === '+') { min = 1; max = Infinity; i++; }
      else if (c === '?') { min = 0; max = 1; i++; }
      else if (c === '{' && (m = /^\{(\d+)(,(\d*))?\}/.exec(q.slice(i)))) {
        min = Math.min(+m[1], 1e9); max = m[2] === undefined ? min : m[3] === '' ? Infinity : Math.min(+m[3], 1e9); i += m[0].length;
        if (min > max) return fail(E_SYN);
      } else return node;
      if (q.charAt(i) === '?') { greedy = false; i++; }
      if (node.t === 'bol' || node.t === 'eol' || node.t === 'wb' || node.t === 'nwb') return fail(E_SYN);
      if (/^(?:[*+?]|\{\d+(,\d*)?\})/.test(q.slice(i))) return fail(E_SYN);      // a quantifier after a quantifier
      return { t: 'rep', min: min, max: max, greedy: greedy, body: node };
    }
    function term() {
      var c = q.charAt(i), node, e, v;
      if (c === '^' || c === '$') { i++; return { t: c === '^' ? 'bol' : 'eol' }; }
      if (c === '\\' && (q.charAt(i + 1) === 'b' || q.charAt(i + 1) === 'B')) {
        i += 2; node = { t: q.charAt(i - 1) === 'b' ? 'wb' : 'nwb' };
        return /[*+?]/.test(q.charAt(i)) || /^\{\d+(,\d*)?\}/.test(q.slice(i)) ? fail(E_SYN) : node;
      }
      if (c === '(') {
        var cap = 0, c2 = q.charAt(++i + 1), la = q.charAt(i + 2);
        if (q.charAt(i) === '?') {
          if (c2 === ':') i += 2;
          else if (c2 === '=' || c2 === '!' || (c2 === '<' && (la === '=' || la === '!'))) return fail(E_LOOK);
          else if (c2 === '<') {
            var mm = /^<([A-Za-z_$][A-Za-z0-9_$]*)>/.exec(q.slice(i + 1));
            if (!mm || (names && Object.prototype.hasOwnProperty.call(names, mm[1]))) return fail(E_SYN);
            i += 1 + mm[0].length; cap = ++ncap; (names = names || Object.create(null))[mm[1]] = cap;
          } else return fail(E_SYN);
        } else cap = ++ncap;
        if (ncap > VM.GROUP_MAX || ++nest > VM.NEST_MAX) return fail(E_BIG);
        var body = disj();
        nest--;
        if (!body) return null;
        if (q.charAt(i) !== ')') return fail(E_SYN);
        i++; node = { t: 'group', cap: cap, body: body };
      } else if (c === '.') { i++; node = { t: 'any' }; }
      else if (c === '[') { i++; if (!(node = cls())) return null; }
      else if (c === '\\') {
        i++;
        if ((e = setEsc(q.charAt(i)))) { i++; node = { t: 'set', r: normSet(e), neg: false }; }
        else { if ((v = charEsc(false)) < 0) return null; node = { t: 'char', c: v }; }
      } else if (c === '*' || c === '+' || c === '?' || c === ')' || c === '|') return fail(E_SYN);
      else if (c === '{' && /^\{\d+(,\d*)?\}/.test(q.slice(i))) return fail(E_SYN);
      else { i++; node = { t: 'char', c: c.charCodeAt(0) }; }      // includes ] { } and any other code unit
      return quant(node);
    }
    function alt() {
      var items = [], t;
      while (i < n && q.charAt(i) !== '|' && q.charAt(i) !== ')') { if (!(t = term())) return null; items.push(t); }
      return { t: 'seq', items: items };
    }
    function disj() {
      var alts = [], a = alt();
      if (!a) return null;
      alts.push(a);
      while (q.charAt(i) === '|') { i++; if (!(a = alt())) return null; alts.push(a); }
      return alts.length === 1 ? alts[0] : { t: 'alt', alts: alts };
    }
    var ast = disj();
    if (ast && i < n) fail(E_SYN);          // a stray ')'
    return err ? { err: err } : { ast: ast, ncap: ncap, names: names };
  }

  // node attributes, memoized on the node: nul (can match empty), cr (lowest and highest capture index inside), sz (instruction
  // count, saturating at PROG_MAX + 1; exactly what rxCompile emits). Group nesting is at most NEST_MAX, so the recursion is shallow.
  function kids(t) { return t.t === 'group' || t.t === 'rep' ? [t.body] : t.t === 'seq' ? t.items : t.t === 'alt' ? t.alts : []; }
  function nullable(t) {
    if (t.nul !== undefined) return t.nul;
    var k = kids(t), r = t.t === 'seq' ? true : false, i;
    if (t.t === 'seq') { for (i = 0; i < k.length; i++) if (!nullable(k[i])) { r = false; break; } }
    else if (t.t === 'alt') { for (i = 0; i < k.length; i++) if (nullable(k[i])) { r = true; break; } }
    else if (t.t === 'group') r = nullable(t.body);
    else if (t.t === 'rep') r = t.min === 0 || nullable(t.body);
    else r = t.t !== 'char' && t.t !== 'set' && t.t !== 'any';       // bol eol wb nwb match empty
    return (t.nul = r);
  }
  function capRange(t) {
    if (t.cr) return t.cr;
    var a = [Infinity, -1], k = kids(t), c, i;
    if (t.t === 'group' && t.cap) a[0] = a[1] = t.cap;
    for (i = 0; i < k.length; i++) { c = capRange(k[i]); a[0] = Math.min(a[0], c[0]); a[1] = Math.max(a[1], c[1]); }
    return (t.cr = a);
  }
  function size(t) {
    if (t.sz !== undefined) return t.sz;
    var s = 0, i, M = VM.PROG_MAX, k = kids(t);      // leaves are 1
    if (t.t === 'group') s = size(t.body) + (t.cap ? 2 : 0);
    else if (t.t === 'seq' || t.t === 'alt') for (i = 0; i < k.length && s <= M; i++) s += size(k[i]) + (t.t === 'alt' && i < k.length - 1 ? 2 : 0);
    else if (t.t === 'rep') {
      var b = size(t.body), rr = capRange(t.body)[1] >= 0 ? 1 : 0, nb = nullable(t.body) && t.max > t.min ? 2 : 0;
      if (b === 0) s = 0;                   // an empty body: the repeat matches empty one way only, so it emits nothing
      else if (b > M) s = M + 1;
      else { s = t.min * (b + rr); if (s <= M) s += t.max === Infinity ? b + rr + nb + 2 : (t.max - t.min) * (b + rr + nb + 1); }
    } else s = 1;
    return (t.sz = s > M ? M + 1 : s);
  }

  // case folding: the spec's non-unicode Canonicalize (ASCII is upper-cased; a non-ASCII unit maps to its upper-case form only when
  // that is one unit and not ASCII). ring() links every code unit to the next with the same canon, for case-insensitive sets.
  var CANON = null, RING = null;
  function canon(c) {
    if (c < 128) return c >= 97 && c <= 122 ? c - 32 : c;
    if (!CANON) CANON = new Int32Array(65536);
    var v = CANON[c];
    if (v) return v - 1;
    var s = String.fromCharCode(c).toUpperCase(), u = s.length === 1 ? s.charCodeAt(0) : c;
    if (u < 128) u = c;
    CANON[c] = u + 1;
    return u;
  }
  function ring() {
    if (RING) return RING;
    var r = new Uint16Array(65536), head = new Int32Array(65536).fill(-1), c, v;
    for (c = 0; c < 65536; c++) { v = canon(c); if (head[v] < 0) { head[v] = c; r[c] = c; } else { r[c] = r[head[v]]; r[head[v]] = c; } }
    return (RING = r);
  }
  function mkSet(r, neg, ic) {
    var a = new Uint8Array(128);
    for (var k = 0; k < r.length; k += 2) for (var c = r[k]; c <= r[k + 1] && c < 128; c++) a[c] = 1;
    return { r: r, neg: neg, ic: ic, a: a };
  }
  function inR(s, c) {
    if (c < 128) return s.a[c] === 1;
    var r = s.r, lo = 0, hi = (r.length >> 1) - 1;
    while (lo <= hi) { var mid = (lo + hi) >> 1; if (c < r[2 * mid]) hi = mid - 1; else if (c > r[2 * mid + 1]) lo = mid + 1; else return true; }
    return false;
  }
  function setHas(s, c) {
    var f;
    if (!s.ic) f = inR(s, c);
    else if (c < 128) f = inR(s, c) || (((c | 32) >= 97 && (c | 32) <= 122) && inR(s, c ^ 32));
    else { var rg = ring(), a = c; f = false; do { if (inR(s, a)) { f = true; break; } a = rg[a]; } while (a !== c); }
    return f !== s.neg;
  }

  // rxCompile(q, icase) -> { op, x, y, sets, n, ns, ncap, nreg, names, enc, base } or { err }.
  // ops: 0 CHAR x 1 CHARI canon(x) 2 SET sets[x] 3 ANY 4 SPLIT x (preferred) y 5 JMP x 6 SAVE slot x 7 RESET slots [x, y) 8 MARK reg x
  // 9 CHECK reg x (drop the thread if it is still at the position where the iteration began) 10 BOL 11 EOL 12 WB 13 NWB 14 MATCH
  function rxCompile(q, icase) {
    if (q.length > VM.Q_MAX) return { err: E_BIG };         // bounds the parse itself; no pattern a user types is this long
    var p = rxParse(q);
    if (p.err) return p;
    if (size(p.ast) + 1 > VM.PROG_MAX) return { err: E_BIG };
    var op = [], x = [], y = [], sets = [], nreg = 0, enc = [], encNow = [], deep = 0;
    function emit(o, a, b) { op.push(o); x.push(a === undefined ? 0 : a); y.push(b === undefined ? 0 : b); enc.push(encNow); return op.length - 1; }
    function branch(sp, greedy) { if (greedy) { x[sp] = sp + 1; y[sp] = op.length; } else { x[sp] = op.length; y[sp] = sp + 1; } }
    function gen(t) {
      var i, j;
      switch (t.t) {
        case 'char': if (icase && (t.c >= 128 || ((t.c | 32) >= 97 && (t.c | 32) <= 122))) emit(1, canon(t.c)); else emit(0, t.c); return;
        case 'set': if (t.k === undefined) t.k = sets.push(mkSet(t.r, t.neg, icase)) - 1; emit(2, t.k); return;
        case 'any': emit(3); return;
        case 'bol': emit(10); return; case 'eol': emit(11); return; case 'wb': emit(12); return; case 'nwb': emit(13); return;
        case 'group': if (t.cap) emit(6, 2 * (t.cap - 1)); gen(t.body); if (t.cap) emit(6, 2 * (t.cap - 1) + 1); return;
        case 'seq': for (i = 0; i < t.items.length; i++) gen(t.items[i]); return;
        case 'alt':
          var jumps = [];
          for (i = 0; i < t.alts.length; i++) {
            if (i < t.alts.length - 1) { var sp = emit(4, 0, 0); x[sp] = sp + 1; gen(t.alts[i]); jumps.push(emit(5, 0)); y[sp] = op.length; }
            else gen(t.alts[i]);
          }
          for (j = 0; j < jumps.length; j++) x[jumps[j]] = op.length;
          return;
        case 'rep':
          if (size(t.body) === 0) return;   // before any loop over min or max: (?:){1000000000} must cost nothing
          var cr = capRange(t.body), hasCap = cr[1] >= 0, reg = nullable(t.body) && t.max > t.min ? nreg++ : -1;
          var iter = function (opt) {       // one iteration: reset its captures; (optional and nullable) mark, body, check
            if (hasCap) emit(7, 2 * (cr[0] - 1), 2 * cr[1]);
            if (opt && reg >= 0) { emit(8, reg); encNow = encNow.concat([reg]); if (encNow.length > deep) deep = encNow.length; }
            gen(t.body);
            if (opt && reg >= 0) { emit(9, reg); encNow = encNow.slice(0, -1); }
          };
          for (i = 0; i < t.min; i++) iter(false);
          if (t.max === Infinity) {
            var L = emit(4, 0, 0);
            iter(true);
            emit(5, L);
            branch(L, t.greedy);
          } else {
            var splits = [];
            for (i = t.min; i < t.max; i++) { splits.push(emit(4, 0, 0)); iter(true); }
            for (j = 0; j < splits.length; j++) branch(splits[j], t.greedy);
          }
          return;
      }
    }
    gen(p.ast);
    emit(14);
    if (deep > VM.DEPTH_MAX || nreg > 2 * VM.GROUP_MAX) return { err: E_BIG };
    // thread states: (pc, freshness bits of the nullable repeats around pc); base[pc] is the first state of pc
    var base = new Int32Array(op.length + 1);
    for (var k = 0; k < op.length; k++) base[k + 1] = base[k] + (1 << enc[k].length);
    if (base[op.length] > VM.PROG_MAX) return { err: E_BIG };
    return { op: new Int32Array(op), x: new Int32Array(x), y: new Int32Array(y), sets: sets, n: op.length, ncap: p.ncap, nreg: nreg,
             names: p.names, enc: enc, base: base, ns: base[op.length] };
  }

  // rxVm(prog, text) -> the machine: begin(ls, le, from) starts a leftmost-first search in the line [ls, le) for a match starting at
  // or after from; advance(lim) runs input positions until the search is decided (true) or the step count reaches lim (false).
  // A thread is (pc, start, caps, regs); threads are deduplicated per position by STATE = pc plus the "fresh" bit of each enclosing
  // nullable iteration (regs[r] === pos), which keeps the JS empty-iteration rule exact: keyed by pc alone (?:.*?){1,} is wrong.
  // With that key the epsilon graph is acyclic, so a depth-first walk that keeps the first visit of a state is backtracking order.
  function rxVm(prog, text) {
    var N = prog.ns, OPS = prog.op, X = prog.x, Y = prog.y, SETS = prog.sets, NS = 2 * prog.ncap, NR = prog.nreg, ENC = prog.enc, BASE = prog.base;
    var vis = new Int32Array(N), gen = 0;
    function List() { return { pc: new Int32Array(N), st: new Int32Array(N), cp: new Array(N), rg: new Array(N), n: 0 }; }
    var cl = List(), nl = List(), stk = { pc: new Int32Array(N + 1), cp: new Array(N + 1), rg: new Array(N + 1) };
    var EMPTYC = new Array(NS).fill(-1), EMPTYR = new Array(NR).fill(-1);   // plain arrays: slice() of an Int32Array is much slower
    var S = { ls: 0, le: 0, p: 0, matched: false, ms: -1, me: -1, mc: null, steps: 0, done: true };
    function add(L, pc0, start, caps, regs, p) {          // the epsilon closure of pc0 at position p, in priority order
      var sp = 0, ls = S.ls, le = S.le;
      stk.pc[sp] = pc0; stk.cp[sp] = caps; stk.rg[sp] = regs; sp++;
      while (sp > 0) {
        sp--; var pc = stk.pc[sp]; caps = stk.cp[sp]; regs = stk.rg[sp];
        for (;;) {
          var en = ENC[pc], key = BASE[pc];
          for (var q = 0; q < en.length; q++) if (regs[en[q]] === p) key += 1 << q;
          if (vis[key] === gen) break;
          vis[key] = gen; S.steps++;
          var o = OPS[pc];
          if (o === 5) { pc = X[pc]; continue; }
          if (o === 4) { stk.pc[sp] = Y[pc]; stk.cp[sp] = caps; stk.rg[sp] = regs; sp++; pc = X[pc]; continue; }
          if (o === 6) { caps = caps.slice(); caps[X[pc]] = p; S.steps += 4 + (NS >> 4); pc++; continue; }
          if (o === 7) { var a = X[pc], b = Y[pc], k; for (k = a; k < b && caps[k] < 0; k++); if (k < b) { caps = caps.slice(); for (k = a; k < b; k++) caps[k] = -1; S.steps += 4 + (NS >> 4); } pc++; continue; }
          if (o === 8) { regs = regs.slice(); regs[X[pc]] = p; S.steps += 4 + (NR >> 4); pc++; continue; }
          if (o === 9) { if (regs[X[pc]] === p) break; pc++; continue; }
          if (o === 10) { if (p !== ls) break; pc++; continue; }
          if (o === 11) { if (p !== le) break; pc++; continue; }
          if (o === 12 || o === 13) {
            if (((p > ls && isWord(text.charCodeAt(p - 1))) !== (p < le && isWord(text.charCodeAt(p)))) !== (o === 12)) break;
            pc++; continue;
          }
          var i = L.n++; L.pc[i] = pc; L.st[i] = start; L.cp[i] = caps; L.rg[i] = regs;     // a consuming op or MATCH
          break;
        }
      }
    }
    S.begin = function (ls, le, from) { S.ls = ls; S.le = le; S.p = from; S.matched = false; S.ms = -1; S.done = false; cl.n = 0; gen++; };
    S.advance = function (lim) {
      var le = S.le;
      while (!S.done) {
        var p = S.p;
        if (!S.matched) add(cl, 0, p, EMPTYC, EMPTYR, p);     // the lowest-priority thread: a match starting here (same gen as cl)
        if (cl.n === 0) { if (S.matched || p >= le) { S.done = true; break; } S.p = p + 1; gen++; if (S.steps >= lim) return false; continue; }
        gen++; nl.n = 0;
        var c = p < le ? text.charCodeAt(p) : -1;
        for (var i = 0; i < cl.n; i++) {
          var pc = cl.pc[i], o = OPS[pc], ok;
          S.steps++;
          if (o === 14) { S.matched = true; S.ms = cl.st[i]; S.me = p; S.mc = cl.cp[i]; break; }    // cuts every lower-priority thread
          if (c < 0) continue;
          if (o === 0) ok = c === X[pc];
          else if (o === 1) ok = canon(c) === X[pc];
          else if (o === 2) ok = setHas(SETS[X[pc]], c);
          else ok = c !== 10 && c !== 13 && c !== 0x2028 && c !== 0x2029;
          if (ok) add(nl, pc + 1, cl.st[i], cl.cp[i], cl.rg[i], p + 1);
        }
        var t = cl; cl = nl; nl = t;
        if (p >= le) { cl.n = 0; S.done = true; break; }
        S.p = p + 1;
        if (cl.n === 0 && S.matched) { S.done = true; break; }
        if (S.steps >= lim) return false;
      }
      return true;
    };
    return S;
  }

  // vmJob(text, q, { cs, word }) -> the job() shape; mirrors scanLines per line (zero-length advance, whole word, LIMIT). Every pair
  // carries .g, the VM's captures as absolute offsets (NOG without groups), so replacement() never re-runs a VM match natively.
  // run(budgetMs) stops between input positions: after at most CHUNK steps plus one position (at most 35 * ns + CHUNK steps: two closures of 17 per state, one thread step), it reads
  // the clock. STEPS_MAX bounds the whole job and ends it with the Worker's too-slow verdict.
  function vmJob(text, q, o) {
    var res = { matches: [], error: '', truncated: false }, jb = { res: res, done: true, run: function () { return true; }, steps: 0, states: 0 };
    try { new RegExp(q, 'g' + (o.cs ? '' : 'i')); } catch (e) { res.error = 'invalid pattern'; return jb; }
    var prog = rxCompile(q, !o.cs);
    if (prog.err) { res.error = prog.err; return jb; }
    var vm = rxVm(prog, text), word = !!o.word, m = res.matches, start = 0, le = -1, inLine = false, CH = VM.CHUNK;
    jb.done = false; jb.states = prog.ns;
    function fin() { jb.steps = vm.steps; jb.done = true; return true; }
    jb.run = function (budgetMs) {
      if (jb.done) return true;
      var t0 = budgetMs === undefined || budgetMs === Infinity ? 0 : Date.now(), mark = vm.steps;
      for (;;) {
        if (!inLine) {
          if (start > text.length) return fin();
          le = text.indexOf('\n', start); if (le < 0) le = text.length;
          vm.begin(start, le, start); inLine = true;
        }
        var decided = vm.advance(mark + CH);
        if (vm.steps > VM.STEPS_MAX) { m.length = 0; res.truncated = false; res.error = E_SLOW; return fin(); }
        if (decided) {
          if (!vm.matched) { inLine = false; start = le + 1; }
          else {
            var s = vm.ms, e = vm.me, next = e === s ? s + 1 : e;
            if (!word || wordOk(text, s, e)) {
              if (m.length >= LIMIT) { res.truncated = true; return fin(); }
              var pr = [s, e]; pr.g = prog.ncap ? Array.prototype.slice.call(vm.mc) : NOG; m.push(pr);
            } else if (next > s + 1) next = s + 1;
            if (next > le) { inLine = false; start = le + 1; } else vm.begin(start, le, next);
          }
        }
        if (vm.steps - mark >= CH) { if (t0 && Date.now() - t0 >= budgetMs) { jb.steps = vm.steps; return false; } mark = vm.steps; }
      }
    };
    return jb;
  }
  // the native-shaped match array ([0], groups, index relative to the line, groups) of a VM pair, from its recorded captures
  function vmArray(text, pr, ls, names) {
    var a = [text.slice(pr[0], pr[1])], g = pr.g;
    for (var k = 0; k < g.length; k += 2) a.push(g[k] >= 0 ? text.slice(g[k], g[k + 1]) : undefined);
    a.index = pr[0] - ls; a.groups = undefined;
    if (names) { a.groups = Object.create(null); for (var nm in names) a.groups[nm] = a[names[nm]]; }
    return a;
  }
  function mtArray(pr, ls) {          // a Worker pair: the captures the Worker's own exec returned, as a native-shaped match array
    var a = pr.mt[0].slice(), g = pr.mt[1];
    a.index = pr[0] - ls; a.groups = undefined;
    if (g) { a.groups = Object.create(null); for (var k = 0; k < g.length; k++) a.groups[g[k][0]] = g[k][1]; }
    return a;
  }
  var namesFor = null, namesOf = null;
  function rxNames(q) { if (namesFor !== q) { var p = rxParse(q); namesOf = p.err ? null : p.names; namesFor = q; } return namesOf; }


  // scanLines(rx, text, from, word, m, limit, stop, caps): the one per-line regex loop, the worker's loop (whole file; the
  // page thread uses the VM instead). Pushes [s, e] pairs onto m (and, when caps is given, [captures, named groups] onto caps, so a
  // replace need not re-run the pattern on the page); stop() is asked before every line but the first of a call; returns
  // { start (where to resume), truncated, done }. caps is capped at 1e6 units of clone work per call (8 a value, 1 a character:
  // about 2 MB of strings): the page deserializes the Worker's message in one step, so many or long captures would stall it
  // (99 named groups on '.', or (?=(((.*)))) on a long line). Past the cap caps stops growing for good (also across resumed
  // calls: it grows only while it is as long as m), so caps[i] is always the captures of match i; a match without them is
  // re-run natively on its own line if a replace with $ needs its groups (matchArray). No outside names but isWord / wordOk:
  // the worker source is built from this function's own text (Function.prototype.toString), so both paths run identical code.
  function scanLines(rx, text, from, word, m, limit, stop, caps) {
    var start = from, lines = 0, cb = 1e6;
    while (start <= text.length) {
      if (stop && lines++ > 0 && stop()) return { start: start, truncated: false, done: false };
      var end = text.indexOf('\n', start);
      if (end < 0) end = text.length;
      var line = text.slice(start, end), mt;
      rx.lastIndex = 0;
      while ((mt = rx.exec(line))) {
        var s = start + mt.index, e2 = s + mt[0].length;
        if (mt[0].length === 0) rx.lastIndex = mt.index + 1;
        if (!word || wordOk(text, s, e2)) {
          if (m.length >= limit) return { start: start, truncated: true, done: true };
          m.push([s, e2]);
          if (caps && cb > 0 && caps.length === m.length - 1) {
            var cg = null, ce = Array.prototype.slice.call(mt), ci;
            for (ci = 0; ci < ce.length; ci++) cb -= 8 + (ce[ci] ? ce[ci].length : 0);
            if (mt.groups) { cg = []; for (var gk in mt.groups) { cg.push([gk, mt.groups[gk]]); cb -= 24 + gk.length + (mt.groups[gk] ? mt.groups[gk].length : 0); } }
            if (cb >= 0) caps.push(cg ? [ce, cg] : [ce]);
          }
        } else if (rx.lastIndex > mt.index + 1) rx.lastIndex = mt.index + 1;
        if (rx.lastIndex > line.length) break;
      }
      start = end + 1;
    }
    return { start: start, truncated: false, done: true };
  }

  // job(text, q, { cs, word, re }) -> { res: { matches, error, truncated }, done, run(budgetMs) -> done }
  // Literal: indexOf, always finished in the first run(). Regex: vmJob, line by line (no multi-line matches), zero-length matches
  // advance by one. run(budgetMs) works in slices of VM.CHUNK steps and reads the clock between them, so it returns within about
  // budgetMs and may stop between any two input positions, not only between lines; the next call resumes (the page calls it once
  // per frame). The whole job is capped at VM.STEPS_MAX steps ('regex too slow: simplify it', as the Worker deadline says). A
  // pattern the VM does not model is refused with a message that names a Web Worker (lookarounds, backreferences, odd escapes,
  // very large programs). Same spans and groups as native RegExp per line (the test compares them on random patterns).
  function job(text, q, o) {
    o = o || {};
    var res = { matches: [], error: '', truncated: false };
    var jb = { res: res, done: true, run: function () { return true; } };
    if (!q) return jb;
    var cs = !!o.cs, word = !!o.word, m = res.matches;
    var useRe = !!o.re;
    if (!useRe && !cs) {
      var low = lowered(text);
      if (low.length !== text.length) { useRe = true; q = escapeRe(q); }       // case mapping changed lengths: use the regex path
    }
    if (!useRe) {
      var step = 1, hay = cs ? text : lowered(text), needle = cs ? q : q.toLowerCase(), n = needle.length;
      for (var i = hay.indexOf(needle); i >= 0; i = hay.indexOf(needle, i + step)) {
        step = n;
        if (word && !wordOk(text, i, i + n)) { step = 1; continue; }     // a rejected candidate may overlap a valid one
        if (m.length >= LIMIT) { res.truncated = true; break; }
        m.push([i, i + n]);
      }
      return jb;
    }
    return vmJob(text, q, o);
  }
  // search(text, q, { cs, word, re }) -> { matches: [[s, e], ...], error: '', truncated: bool }  (at most 10,000)
  function search(text, q, o) { var j = job(text, q, o); j.run(Infinity); return j.res; }

  // ---- regex jobs in a Web Worker (spec R3) ------------------------------------------------------------------------------
  // A user regex can backtrack for minutes on one line and a line cannot be interrupted on the page thread, so regex
  // search runs in a Worker made from a Blob (no new file, no CSP in index.html or _headers). jobAuto(text, q, o, notify)
  // returns the same { res, done, run } shape as job(); a worker job has async = true (run() never blocks, it only reports
  // done) and calls notify() when it finishes, fails or times out. Deadline: DEADLINE_MS of worker time per job, counted
  // from the worker's own 'start' message (so thread start-up is not charged). 250 ms: ordinary patterns finish the 4801-line
  // HOMEFIRE in under 1 ms (the test prints it), the guarded classes need 286 ms per line and more, and a quarter second
  // is where a pause stops feeling like a search. On timeout the worker is terminated, recreated lazily by the next job, and
  // the job ends with no matches and the error 'regex too slow: simplify it'. If no Worker can be made (no Worker, a CSP or
  // sandbox refusing the blob URL, no 'start' within START_MS) the job runs on the page thread in the VM (job()), which cannot
  // hang. Matches, counts and replace output are the same on both paths (the VM equals native per line); the too-slow verdict
  // is the same text, counted in VM steps (VM.STEPS_MAX) instead of milliseconds.
  var DEADLINE_MS = 250, START_MS = 2000;
  var W = { w: null, bad: false, url: '', cur: null, seq: 0, sf: 0 };
  function workerSource() {
    return 'var LIMIT = ' + LIMIT + ';\n' + isWord.toString() + '\n' + wordOk.toString() + '\n' + scanLines.toString() + '\n' +
      'onmessage = function (e) {\n var d = e.data; postMessage({ t: "start", id: d.id });\n' +
      ' var out = { t: "done", id: d.id, error: "", truncated: false, flat: null };\n' +
      ' try {\n  var rx = new RegExp(d.q, "g" + (d.cs ? "" : "i")), m = [], caps = [];\n' +
      '  var r = scanLines(rx, d.text, 0, d.word, m, LIMIT, null, caps);\n  out.truncated = r.truncated; out.caps = caps;\n' +
      '  var flat = new Int32Array(m.length * 2);\n  for (var i = 0; i < m.length; i++) { flat[2 * i] = m[i][0]; flat[2 * i + 1] = m[i][1]; }\n' +
      '  out.flat = flat;\n } catch (err) { out.error = "invalid pattern"; out.flat = null; out.caps = null; }\n' +
      ' try { postMessage(out, out.flat ? [out.flat.buffer] : []); }\n' +       // a failed clone transfers nothing: retry without
      ' catch (err) {\n  out.caps = null;\n' +                                     // the captures, then as a plain error, so the
      '  try { postMessage(out, out.flat ? [out.flat.buffer] : []); }\n' +       // Worker is never marked bad for the session
      '  catch (err2) { postMessage({ t: "done", id: d.id, error: "too many matches to send: simplify it", truncated: false, flat: null }); }\n }\n};\n';
  }
  function killWorker() {
    var jb = W.cur;
    if (jb) { clearTimeout(jb.t1); clearTimeout(jb.t2); }
    if (W.w) { try { W.w.terminate(); } catch (e) { /* already gone */ } W.w = null; }
  }
  function getWorker() {
    if (W.bad) return null;
    if (typeof Worker === 'undefined' || typeof Blob === 'undefined' || typeof URL === 'undefined' || !URL.createObjectURL) { W.bad = true; return null; }
    if (W.w) return W.w;
    try {
      if (!W.url) W.url = URL.createObjectURL(new Blob([workerSource()], { type: 'text/javascript' }));
      var w = new Worker(W.url);
      w.onmessage = function (e) { onWorkerMsg(w, e.data); };
      w.onerror = function (e) { if (e && e.preventDefault) e.preventDefault(); if (W.w === w) onWorkerFail(); };
      W.w = w;
      return w;
    } catch (e) { W.bad = true; return null; }
  }
  function onWorkerFail(soft) {                   // the worker could not run (CSP, sandbox) or did not start in time: the job goes on the page thread
    if (!soft) W.bad = true;                      // one slow start condemns only that job; two in a row (W.sf) mark the Worker bad
    var jb = W.cur; killWorker(); W.cur = null;
    if (jb && !jb.done) jb.fallback();
  }
  function onWorkerMsg(w, d) {
    var jb = W.cur;
    if (!jb || W.w !== w || !d || d.id !== jb.id) return;
    if (d.t === 'start') {
      clearTimeout(jb.t1); W.sf = 0;
      jb.t2 = setTimeout(function () {
        if (W.cur !== jb || jb.done) return;
        killWorker(); W.cur = null;
        jb.res.matches = []; jb.res.truncated = false; jb.res.error = 'regex too slow: simplify it'; jb.done = true; jb.notify();
      }, DEADLINE_MS);
    } else if (d.t === 'done') {
      clearTimeout(jb.t2); W.cur = null;
      if (d.error) jb.res.error = d.error;
      else {
        var f = d.flat, mm = jb.res.matches;
        for (var i = 0; i < f.length; i += 2) { var pr = [f[i], f[i + 1]]; if (d.caps && d.caps[i >> 1]) pr.mt = d.caps[i >> 1]; mm.push(pr); }
        jb.res.truncated = !!d.truncated;
      }
      jb.done = true; jb.text = null; jb.notify();
    }
  }
  function cancelJob(jb) {
    if (jb && W.cur === jb) { killWorker(); W.cur = null; }
  }
  function jobAuto(text, q, o, notify) {
    o = o || {};
    if (W.cur) cancelJob(W.cur);                  // one worker, one job: a newer search supersedes the older
    if (!o.re || !q) return job(text, q, o);
    var res = { matches: [], error: '', truncated: false };
    try { new RegExp(q, 'g'); } catch (e) { res.error = 'invalid pattern'; return { res: res, done: true, run: function () { return true; }, cancel: function () {} }; }
    var w = getWorker();
    if (!w) return job(text, q, { cs: o.cs, word: o.word, re: true });
    var jb = { res: res, done: false, async: true, id: ++W.seq, text: text, t1: 0, t2: 0, notify: notify || function () {}, fb: null };
    jb.run = function (b) {
      if (jb.fb) { var d = jb.fb.run(b); if (d) jb.done = true; return d; }
      return jb.done;
    };
    jb.cancel = function () { cancelJob(jb); };
    jb.fallback = function () {
      jb.fb = job(jb.text, q, { cs: o.cs, word: o.word, re: true });
      jb.res = jb.fb.res; jb.async = false; jb.text = null;
      if (jb.fb.done) jb.done = true;
      jb.notify();
    };
    W.cur = jb;
    jb.t1 = setTimeout(function () { if (W.cur === jb && !jb.done) { if (++W.sf >= 2) W.bad = true; onWorkerFail(true); } }, START_MS);   // slow start: this job only
    try { w.postMessage({ id: jb.id, text: text, q: q, cs: !!o.cs, word: !!o.word }); } catch (e) { onWorkerFail(); }
    return jb;
  }
  function resetWorker() { killWorker(); W.cur = null; W.bad = false; W.sf = 0; W.url = ''; }      // test hook: forget what the page learned about workers
  // false once the page found it cannot use a worker: regex search then runs on the page thread in the VM
  function mainOnly() { return W.bad || typeof Worker === 'undefined'; }

  // standard replacement patterns: $$ $& $` $' $n $nn $<name>
  function expandRep(rep, m, line) {
    return rep.replace(m.groups ? /\$(\$|&|`|'|\d{1,2}|<[^>]*>)/g : /\$(\$|&|`|'|\d{1,2})/g, function (all, g) {
      if (g === '$') return '$';
      if (g === '&') return m[0];
      if (g === '`') return line.slice(0, m.index);
      if (g === "'") return line.slice(m.index + m[0].length);
      if (g.charAt(0) === '<') return m.groups[g.slice(1, -1)] !== undefined ? m.groups[g.slice(1, -1)] : '';
      var n = parseInt(g, 10);
      if (g.length === 2 && n > m.length - 1) { n = parseInt(g.charAt(0), 10); if (n >= 1 && n < m.length) return (m[n] || '') + g.charAt(1); return all; }
      if (n >= 1 && n < m.length) return m[n] || '';
      return all;
    });
  }

  // matchArray(text, match, q, o, rx) -> the native-shaped match array of one match pair (or null): a VM pair (it has .g) or a Worker
  // pair (it has .mt, the captures the Worker's own exec returned) is built from what it recorded, never by running the pattern on the
  // page. A bare [s, e] pair (a Worker match past the capture cap of scanLines, or a caller that did not get it from a search) is
  // re-run natively at the match position on its own line (sticky), so lookbehind, ^ and \b keep their context. That one exec can be
  // slow for a pathological pattern, so replacement() avoids it when the replacement has no $ (it needs no groups).
  function matchArray(text, match, q, o, rx) {
    var ls = match[0] > 0 ? text.lastIndexOf('\n', match[0] - 1) + 1 : 0;
    if (match.g) return vmArray(text, match, ls, rxNames(q));
    if (match.mt) return mtArray(match, ls);
    if (!rx) {
      try { rx = new RegExp(q, 'y' + (o.cs ? '' : 'i')); } catch (e) { return null; }
    }
    var le = text.indexOf('\n', match[0]);
    if (le < 0) le = text.length;
    rx.lastIndex = match[0] - ls;
    var mt = rx.exec(text.slice(ls, le));
    return mt && mt.index === match[0] - ls && mt[0].length === match[1] - match[0] ? mt : null;
  }

  // the replacement text for ONE match: literal text, or (regex) its groups expanded ($1, $<name>, $`, $')
  function replacement(text, match, q, rep, o, rx) {
    o = o || {};
    if (!o.re) return rep;
    if (rep.indexOf('$') < 0 && !match.g && !match.mt) return rep;   // no $: no groups needed, so a bare pair is not re-run
    var mt = matchArray(text, match, q, o, rx);
    if (!mt) return text.slice(match[0], match[1]);
    var ls = match[0] > 0 ? text.lastIndexOf('\n', match[0] - 1) + 1 : 0, le = text.indexOf('\n', match[0]);
    if (le < 0) le = text.length;
    return expandRep(rep, mt, text.slice(ls, le));
  }

  // replaceAllText(text, matches, q, rep, opts) -> the new text, built in one pass (one apply() call)
  function replaceAllText(text, matches, q, rep, o) {
    var parts = [], pos = 0, rx = null;
    o = o || {};
    if (o.re) { try { rx = new RegExp(q, 'y' + (o.cs ? '' : 'i')); } catch (e) { return text; } }
    for (var i = 0; i < matches.length; i++) {
      var mt = matches[i];
      parts.push(text.slice(pos, mt[0]));
      parts.push(replacement(text, mt, q, rep, o, rx));
      pos = mt[1];
    }
    parts.push(text.slice(pos));
    return parts.join('');
  }

  // index of the first match starting at or after off (wraps to 0; -1 when there are none)
  function nearest(matches, off) {
    if (!matches.length) return -1;
    var lo = 0, hi = matches.length;
    while (lo < hi) { var mid = (lo + hi) >> 1; if (matches[mid][0] < off) lo = mid + 1; else hi = mid; }
    return lo < matches.length ? lo : 0;
  }

  EP.Find = { search: search, matchArray: matchArray, VM: VM, job: job, jobAuto: jobAuto, mainOnly: mainOnly, resetWorker: resetWorker, DEADLINE_MS: DEADLINE_MS, replaceAllText: replaceAllText, replacement: replacement, nearest: nearest, LIMIT: LIMIT };

  // ---- UI part: the find bar, match boxes and keys (F7, step EE) ---------------------------------------------------
  // Regex search runs in a Web Worker (EP.Find.jobAuto): the page thread only receives the finished result, so a pattern that
  // backtracks cannot freeze the tab; a job past DEADLINE_MS (250 ms of worker time) is terminated and the bar says
  // 'regex too slow: simplify it'. The Enter / F3 / Replace paths cannot wait for a worker: they set a want ('searching') that
  // runs when the job ends, and drop it when the query, flags or text changed meanwhile. Without a Worker the search runs
  // through EP.Find.job in slices of FRAME_MS per animation frame, and the job runs in the VM, which stops between any two input
  // positions, so no pattern can stall the tab (the old static guard missed many spellings; one native exec cannot be interrupted).
  // Measured in node 20 on HOMEFIRE (159,230 chars): ordinary patterns take 2-44 ms in the VM; .{0,1000}zq is 15M steps (30% of
  // VM.STEPS_MAX), and (.{0,40}){20}zq ends with 'regex too slow' after about 0.9 s spread over frames, where native takes 14 s on
  // (?:.{0,99},){4}zq. Lookarounds, backreferences and very large patterns are refused (they need a Worker). Plain-text search stays
  // on the page thread: indexOf cannot backtrack.
  var FRAME_MS = 6, SYNC_MS = 30, MAX_BOXES = 100, SLOW_MS = 150;
  function attach(ext) {
    var ta = ext.ta, root = ext.view.parentNode;
    var mac = /Mac|iPhone|iPad/.test(String(navigator.platform || navigator.userAgent || ''));
    function mk(tag, cls, parent) { var e = document.createElement(tag); if (cls) e.className = cls; if (parent) parent.appendChild(e); return e; }
    function noFocus(el) {                       // taps on the bar's buttons never take focus away from the field or the textarea
      el.addEventListener('pointerdown', function (ev) { ev.preventDefault(); });
      el.addEventListener('mousedown', function (ev) { ev.preventDefault(); });
    }
    var st = { want: null, barH: 40, open: false, rep: false, cs: false, word: false, re: false, job: null, key: '', v: -1, from: 0, pending: false,
               cur: -1, afterOne: false, shown: null, slow: false, slowT: 0, note: '', raf: 0, drawRaf: 0, low: false, moved: false };
    var bar = null, input = null, repIn = null, count = null, tRep = null, bCs = null, bWord = null, bRe = null, bRepl = null, bAll = null, boxes = null, pool = [];

    function build() {
      if (bar) return;
      bar = mk('div', 'ide-find', root); bar.hidden = true; bar.setAttribute('role', 'search'); bar.setAttribute('aria-label', 'Find and replace');
      var r1 = mk('div', 'ide-find-row', bar);
      tRep = mk('button', 'ide-find-btn ide-find-tog', r1); tRep.type = 'button'; tRep.textContent = '\u203a'; tRep.setAttribute('aria-label', 'Show replace'); tRep.setAttribute('aria-expanded', 'false');
      input = mk('input', 'ide-find-in', r1); input.type = 'text'; input.spellcheck = false; input.setAttribute('aria-label', 'Find');
      input.setAttribute('autocomplete', 'off'); input.setAttribute('autocapitalize', 'off'); input.setAttribute('autocorrect', 'off'); input.setAttribute('aria-describedby', 'ide-find-count');
      function tog(label, text) { var b = mk('button', 'ide-find-btn ide-find-opt', r1); b.type = 'button'; b.textContent = text; b.setAttribute('aria-label', label); b.setAttribute('aria-pressed', 'false'); noFocus(b); return b; }
      bCs = tog('Match case', 'Aa'); bWord = tog('Whole word', 'ab'); bRe = tog('Regular expression', '.*');
      count = mk('span', 'ide-find-count', r1); count.id = 'ide-find-count'; count.setAttribute('aria-live', 'polite');
      var bPrev = mk('button', 'ide-find-btn', r1); bPrev.type = 'button'; bPrev.textContent = '\u2191'; bPrev.setAttribute('aria-label', 'Previous match');
      var bNext = mk('button', 'ide-find-btn', r1); bNext.type = 'button'; bNext.textContent = '\u2193'; bNext.setAttribute('aria-label', 'Next match');
      var bClose = mk('button', 'ide-find-btn', r1); bClose.type = 'button'; bClose.textContent = '\u00d7'; bClose.setAttribute('aria-label', 'Close find');
      var r2 = mk('div', 'ide-find-row ide-find-reprow', bar); r2.hidden = true;
      repIn = mk('input', 'ide-find-in', r2); repIn.type = 'text'; repIn.spellcheck = false; repIn.setAttribute('aria-label', 'Replace with');
      repIn.setAttribute('autocomplete', 'off'); repIn.setAttribute('autocapitalize', 'off'); repIn.setAttribute('autocorrect', 'off');
      bRepl = mk('button', 'ide-find-btn ide-find-act', r2); bRepl.type = 'button'; bRepl.textContent = 'Replace';
      bAll = mk('button', 'ide-find-btn ide-find-act', r2); bAll.type = 'button'; bAll.textContent = 'Replace all';
      [tRep, bPrev, bNext, bClose, bRepl, bAll].forEach(noFocus);
      bar._r2 = r2;
      // the match boxes live in the editor's second layer (content coordinates, scrolls with the text)
      boxes = mk('div', 'ide-find-boxes', ext.layer);
      for (var i = 0; i < MAX_BOXES; i++) { var bx = mk('div', 'ide-find-box', boxes); bx.hidden = true; pool.push(bx); }

      input.addEventListener('input', function () { st.want = null; st.afterOne = false; st.note = ''; st.pending = true; schedule(); });
      bCs.addEventListener('click', function () { flip('cs', bCs); });
      bWord.addEventListener('click', function () { flip('word', bWord); });
      bRe.addEventListener('click', function () { flip('re', bRe); });
      tRep.addEventListener('click', function () { showRep(!st.rep); revealCurrent(); });   // the taller or shorter bar must not hide the current match
      bPrev.addEventListener('click', function () { step(-1); });
      bNext.addEventListener('click', function () { step(1); });
      bClose.addEventListener('click', function () { close(true); });
      bRepl.addEventListener('click', replaceOne);
      bAll.addEventListener('click', replaceAll);
      input.addEventListener('keydown', onBarKey);
      repIn.addEventListener('keydown', onBarKey);
      window.addEventListener('resize', function () { if (st.open) drawSoon(); });
    }
    function flip(name, btn) { st[name] = !st[name]; btn.setAttribute('aria-pressed', st[name] ? 'true' : 'false'); st.want = null; st.afterOne = false; st.note = ''; st.pending = true; schedule(); }
    function showRep(on) {
      st.rep = on; bar._r2.hidden = !on;
      tRep.setAttribute('aria-expanded', on ? 'true' : 'false'); tRep.setAttribute('aria-label', on ? 'Hide replace' : 'Show replace');
      if (st.open) { st.barH = bar.offsetHeight; ext.topInset = st.low ? 0 : st.barH + 4; }
    }
    function revealCurrent() { var cur = st.job && st.cur >= 0 ? shownRes().matches[st.cur] : null; if (cur) ext.reveal(cur[0], cur[1]); }
    function opts() { return { cs: st.cs, word: st.word, re: st.re }; }

    // ---- searching: a job per (query, flags, version); regex jobs run in a worker (or resume once per frame without one) ----
    function keyNow() { return (st.cs ? 'c' : '-') + (st.word ? 'w' : '-') + (st.re ? 'r' : '-') + input.value; }
    function newJob() {
      if (st.job && st.job.cancel) st.job.cancel();
      st.job = EP.Find.jobAuto(ta.value, input.value, opts(), schedule); st.key = keyNow(); st.v = ext.version;
      clearTimeout(st.slowT); st.slow = false;
      if (st.job.async && !st.job.done) st.slowT = setTimeout(function () { st.slow = true; if (st.open && st.job && !st.job.done) { paintCount(false); draw(); } }, SLOW_MS);
    }
    // while a worker job is in flight the last finished result stays on screen (count and boxes), so typing in regex mode does not
    // flicker 'searching' (only a result for the same query and flags stands in, never another query's); after SLOW_MS without an answer, or with nothing earlier to show, the bar says 'searching'
    function shownRes() { var jb = st.job; return jb.async && !jb.done && st.shown && st.shownKey === st.key && !st.slow ? st.shown : jb.res; }
    function schedule() { if (st.open && !st.raf) st.raf = requestAnimationFrame(tick); }
    function tick() {
      st.raf = 0;
      if (!st.open) return;
      var f0 = performance.now();
      if (!st.job || keyNow() !== st.key || ext.version !== st.v) newJob();
      var done = st.job.run(FRAME_MS);
      settle(done);
      if (done && st.afterOne) {
        st.afterOne = false;
        var left = st.job.res.matches.length;
        if (st.note === 'Replaced 1' && left && !st.job.res.error) { st.note = 'Replaced 1, ' + left + ' left'; paintCount(true); }
      }
      if (done && st.want) runWant();
      else if (done && st.note === 'searching') { st.note = ''; paintCount(true); }
      EP.Find.lastTickMs = performance.now() - f0;          // the part's own time in the last frame (the bench prints it)
      if (!done && !st.job.async) schedule();               // a worker job wakes the tick itself when it ends
    }
    function ensureDone() {                      // replace and the key paths want the whole result now: true when it is complete
      if (!st.job || keyNow() !== st.key || ext.version !== st.v) newJob();
      var done = st.job.run(SYNC_MS);            // a bounded finish: a slow regex keeps slicing across frames (or finishes in the worker)
      settle(done);
      if (!done && !st.job.async) schedule();
      return done;
    }
    function setWant(act) { st.want = { act: act, key: st.key, v: ext.version }; st.note = 'searching'; paintCount(false); }
    function runWant() {                         // the key or button press that arrived while the job was running
      var w = st.want; st.want = null; if (st.note === 'searching') st.note = '';
      if (w.key !== st.key || w.v !== ext.version) { paintCount(true); return; }      // another query, other flags or other text: that press is void
      var a = w.act;
      if (a === 'next') step(1); else if (a === 'prev') step(-1); else if (a === 'one') replaceOne(); else if (a === 'all') replaceAll();
    }
    function selIndex(m) {                       // the match equal to the textarea selection, or -1
      var i = EP.Find.nearest(m, ta.selectionStart);
      return i >= 0 && m[i][0] === ta.selectionStart && m[i][1] === ta.selectionEnd ? i : -1;
    }
    function settle(done) {                      // after a slice: pick the current match, then paint the counts and the boxes
      var res = st.job.res, m = res.matches;
      input.setAttribute('aria-invalid', res.error ? 'true' : 'false');
      if (st.pending && m.length) {
        var ready = m[m.length - 1][0] >= st.from || done;      // matches ascend, so the first one at or after `from` is final
        if (ready) { st.pending = false; goTo(EP.Find.nearest(m, st.from), false); }
      } else if (st.pending && done) st.pending = false;
      if (!st.pending) st.cur = selIndex(m);
      if (done) { st.shown = res; st.shownKey = st.key; clearTimeout(st.slowT); }
      paintCount(done);
      if (st.moved) { st.moved = false; drawSoon(); } else draw();      // after a jump the scroll was just written: draw next frame
    }
    function paintCount(done) {
      var res = shownRes(), n = res.matches.length, t;
      if (res !== st.job.res) done = true;                 // an earlier result stands in while the worker answers
      if (st.note) t = st.note;
      else if (res.error) t = res.error;
      else if (!input.value) t = '';
      else if (!done) t = st.job.async && !st.slow && res === st.job.res ? '' : 'searching';      // a worker answer is due: say nothing until SLOW_MS
      else if (!n) t = 'No results';
      else t = (st.cur >= 0 ? (st.cur + 1) + ' of ' + n : n + ' found') + (res.truncated ? '+' : '');
      if (count.textContent !== t) count.textContent = t;
      var tip = st.re && EP.Find.mainOnly() ? 'No Web Worker here: regex search runs in a matcher on the page that cannot hang; lookarounds, backreferences and very large patterns are refused' : '';
      if (count.title !== tip) count.title = tip;
    }

    // ---- the current match ----
    function goTo(i, focusText) {
      var m = st.job.res.matches[i];
      if (!m) return;
      st.cur = i; st.from = m[0]; st.moved = true;
      ta.setSelectionRange(m[0], m[1]);
      ext.reveal(m[0], m[1]);                         // honours ext.topInset: one scroll write, no layout reads after it; the match end too when it fits
      drawSoon();                                     // the boxes are drawn in the next frame, after the browser's own layout
      if (focusText) ta.focus({ preventScroll: true });
    }
    function step(dir) {
      st.note = ''; st.pending = false;
      if (!ensureDone()) { setWant(dir > 0 ? 'next' : 'prev'); return; }
      var m = st.job.res.matches, n = m.length, i;
      if (!n) return;
      var at = selIndex(m);
      if (dir > 0) i = at >= 0 ? (at + 1) % n : EP.Find.nearest(m, ta.selectionStart);
      else if (at >= 0) i = (at - 1 + n) % n;
      else { i = n - 1; for (var k = 0; k < n; k++) if (m[k][0] >= ta.selectionStart) { i = k - 1 < 0 ? n - 1 : k - 1; break; } }
      goTo(i, false); paintCount(true);
    }

    // ---- replace ----
    function replaceOne() {
      if (ta.readOnly) return;
      if (!ensureDone()) { setWant('one'); return; }
      var m = st.job.res.matches, at = selIndex(m);
      if (at < 0) { step(1); return; }                       // first press lands on a match, the next replaces it
      var text = ta.value, mt = m[at], rep = EP.Find.replacement(text, mt, input.value, repIn.value, opts());
      st.from = mt[0] + rep.length; st.pending = true; st.shown = null; st.cur = -1;     // the old boxes belong to the text that was just replaced
      ext.apply(mt[0], mt[1], rep, mt[0] + rep.length, mt[0] + rep.length, 'replace');
      ext.flush();
      var done1 = ensureDone();                               // the text changed: search again, select the next match from here
      var n1 = st.job.res.matches.length;
      st.note = 'Replaced 1' + (done1 && n1 ? ', ' + n1 + ' left' : '');
      st.afterOne = !done1;                                  // a worker search lands later: tick() then adds ', N left' (same note on both paths)
      paintCount(done1); draw();
    }
    function replaceAll() {
      if (ta.readOnly) return;
      if (!ensureDone()) { setWant('all'); return; }
      var m = st.job.res.matches;
      if (!m.length) return;
      var text = ta.value, out = EP.Find.replaceAllText(text, m, input.value, repIn.value, opts());
      var a = m[0][0], tail = text.length - m[m.length - 1][1], mid = out.slice(a, out.length - tail);
      st.pending = false;
      ext.apply(a, m[m.length - 1][1], mid, a + mid.length, a + mid.length, 'replace');     // one apply(): one undo step, one compile
      ext.flush();
      st.shown = null;                                 // the old matches are gone with the text they matched
      var n = m.length, more = st.job.res.truncated;
      var done2 = ensureDone();
      st.note = 'Replaced ' + n + (more ? ' (more remain)' : '');
      paintCount(done2); draw();
    }

    // ---- match boxes: at most 100, only on the visible lines ----
    function setLow(on) {
      st.low = on; ext.topInset = on ? 0 : st.barH + 4; bar.style.top = on ? 'auto' : ''; bar.style.bottom = on ? (6 + (ext.bottomInset || 0)) + 'px' : '';
    }
    function drawSoon() { if (!st.drawRaf) st.drawRaf = requestAnimationFrame(function () { st.drawRaf = 0; if (st.open && st.job) draw(); }); }
    function hideBoxes() { for (var i = 0; i < pool.length; i++) pool[i].hidden = true; }
    function draw() {
      if (!st.open || !st.job) { if (pool.length) hideBoxes(); return; }
      var m = shownRes().matches, n = m.length;
      if (!n) { hideBoxes(); return; }
      ext.flush();
      var M = ext.metrics(), starts = ext.lineStarts(), r0 = ext.caretRect(0), lh = r0.h, pt = r0.y + M.sy;
      if (st.cur >= 0 && m[st.cur]) {            // the current match under the bar (line 1 cannot scroll clear of it): move the bar to the other edge
        var cy = ext.caretRect(m[st.cur][0]).y, bh = st.barH + 6;
        if (!st.low && cy < bh && cy + lh > 0) setLow(true);
        else if (st.low && cy + lh > M.ch - bh - (ext.bottomInset || 0) && cy < M.ch) setLow(false);
      }
      var first = Math.max(0, Math.floor((M.sy - pt) / lh)), last = Math.min(starts.length - 1, Math.floor((M.sy + M.ch - pt) / lh));
      var so = starts[first], eo = last + 1 < starts.length ? starts[last + 1] : ta.value.length + 1;
      var lo = 0, hi = n;
      while (lo < hi) { var mid = (lo + hi) >> 1; if (m[mid][0] < so) lo = mid + 1; else hi = mid; }
      var rects = [];
      for (var i = lo; i < n && m[i][0] < eo && rects.length < MAX_BOXES; i++) {
        var a = ext.caretRect(m[i][0]), b = ext.caretRect(m[i][1]);        // all reads first, then the writes
        rects.push({ x: a.x + M.sx, y: a.y + M.sy, w: Math.max(3, b.x - a.x), h: a.h, cur: i === st.cur });
      }
      for (var k = 0; k < pool.length; k++) {
        var bx = pool[k], r = rects[k];
        if (!r) { if (!bx.hidden) bx.hidden = true; continue; }
        bx.style.left = Math.round(r.x) + 'px'; bx.style.top = Math.round(r.y) + 'px'; bx.style.width = Math.round(r.w) + 'px'; bx.style.height = Math.round(r.h) + 'px';
        bx.className = 'ide-find-box' + (r.cur ? ' cur' : ''); bx.hidden = false;
      }
    }

    // ---- open and close ----
    function open(replaceMode) {
      build();
      if (EP.Nav && EP.Nav.closePicker) EP.Nav.closePicker(false);      // one overlay at a time
      var s = ta.selectionStart, e = ta.selectionEnd, sel = ta.value.slice(s, e);
      st.open = true; bar.hidden = false;
      if (e > s && sel.indexOf('\n') < 0 && sel.length <= 200) input.value = sel;       // seeded from a single-line selection
      st.from = s; st.note = ''; st.pending = false; st.want = null; st.afterOne = false;
      if (replaceMode) showRep(true);
      bRepl.disabled = bAll.disabled = !!ta.readOnly;
      input.focus(); input.select();
      if (st.job && st.job.cancel) st.job.cancel();
      st.job = null; st.shown = null; clearTimeout(st.slowT);
      st.barH = bar.offsetHeight;                              // read once, before any scroll write (a read after one forces a layout)
      ext.topInset = st.low ? 0 : st.barH + 4;
      schedule();
    }
    function close(refocus) {
      if (!st.open) return;
      st.open = false; bar.hidden = true; hideBoxes(); ext.topInset = 0; if (st.low) setLow(false);
      if (st.raf) { cancelAnimationFrame(st.raf); st.raf = 0; }
      st.want = null; st.afterOne = false; st.note = ''; st.pending = false;
      if (st.job && st.job.cancel) st.job.cancel();
      st.job = null; st.shown = null; clearTimeout(st.slowT);
      if (refocus) ta.focus({ preventScroll: true });          // the textarea selection already is the current match
    }
    function onBarKey(ev) {
      if (ev.isComposing) return;
      var k = ev.key, mod = ev.ctrlKey || ev.metaKey, lk = k.length === 1 ? k.toLowerCase() : k;
      if (k === 'Escape') { ev.preventDefault(); ev.stopPropagation(); close(true); return; }
      if (ev.currentTarget === repIn && k === 'Enter') { ev.preventDefault(); if (ev.ctrlKey && ev.altKey) replaceAll(); else replaceOne(); return; }
      if (k === 'Enter' && !mod && !ev.altKey) { ev.preventDefault(); step(ev.shiftKey ? -1 : 1); return; }
      if (k === 'F3' && !mod && !ev.altKey) { ev.preventDefault(); step(ev.shiftKey ? -1 : 1); return; }
      if (mac && ev.metaKey && !ev.ctrlKey && !ev.altKey && lk === 'g') { ev.preventDefault(); step(ev.shiftKey ? -1 : 1); return; }
      if (mod && !ev.altKey && !ev.shiftKey && lk === 'f' && (mac ? ev.metaKey && !ev.ctrlKey : ev.ctrlKey && !ev.metaKey)) { ev.preventDefault(); input.focus(); input.select(); return; }
      if ((!mac && ev.ctrlKey && !ev.metaKey && !ev.altKey && lk === 'h') || (mac && ev.metaKey && ev.altKey && ev.code === 'KeyF')) {
        ev.preventDefault(); showRep(true); repIn.focus(); repIn.select();
      }
    }

    // keys from the textarea (priority 40, after the popup and snippet mode, before the editor's own keys)
    ext.on('keydown', function (ev) {
      if (ev.isComposing) return false;
      var k = ev.key, lk = k.length === 1 ? k.toLowerCase() : k, mod = ev.ctrlKey || ev.metaKey;
      if (k === 'Escape' && st.open && !ev.ctrlKey && !ev.metaKey && !ev.altKey) { close(true); return true; }
      if (mod && !ev.altKey && !ev.shiftKey && lk === 'f' && (mac ? ev.metaKey && !ev.ctrlKey : ev.ctrlKey && !ev.metaKey)) { open(false); return true; }
      if ((!mac && ev.ctrlKey && !ev.metaKey && !ev.altKey && !ev.shiftKey && lk === 'h') || (mac && ev.metaKey && ev.altKey && !ev.ctrlKey && ev.code === 'KeyF')) { open(true); return true; }
      var next = (k === 'F3' && !mod && !ev.altKey) || (mac && ev.metaKey && !ev.ctrlKey && !ev.altKey && lk === 'g');
      if (next) {
        if (!st.open || !input.value) { open(false); return true; }
        step(ev.shiftKey ? -1 : 1);
        return true;
      }
      return false;
    }, 40);
    ext.on('edit', function () { if (st.open) schedule(); }, 40);
    ext.on('scroll', function () { if (st.open) drawSoon(); }, 40);
    ext.on('buffer', function () { close(false); }, 40);
    var btn = document.getElementById('btnFind');             // the toolbar button
    if (btn) {
      noFocus(btn);
      btn.addEventListener('click', function () { if (st.open) close(true); else open(false); });
    }
    EP.Find.closeBar = close;
    EP.Find.openBar = open;                                   // test and bench hook: the same call the keys make
  }

  if (EP.IDE) EP.IDE.register({ name: 'find', attach: attach });
})();
